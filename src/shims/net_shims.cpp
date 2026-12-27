// Axiom - Bionic socket/network shims (Phase 2, batch 2).
//
// The guest speaks Linux/Android: sockaddr structures without sin_len,
// Linux socket families/levels/option names and Linux addrinfo layout.  The
// Orbis host is FreeBSD-shaped: sockaddr has a leading length byte, different
// option numbers and a different addrinfo order.  Every address that crosses
// the boundary is converted; control messages (SCM_RIGHTS etc.) are passed
// through unchanged for now (their cmsg levels are documented as deferred).
#include "internal.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#ifdef AXIOM_ORBIS
#include <orbis/Net.h>
#include <orbis/Sysmodule.h>
#endif

namespace axiom {
namespace shim {

namespace {

// ----------------------------------------------------------------------
// Guest sockaddr layouts (Bionic x86_64)
// ----------------------------------------------------------------------
struct GuestIn {
    uint16_t family;
    uint16_t port;
    uint32_t addr;
    uint8_t zero[8];
};
struct GuestIn6 {
    uint16_t family;
    uint16_t port;
    uint32_t flowinfo;
    uint8_t addr[16];
    uint32_t scope_id;
};
struct GuestUn {
    uint16_t family;
    char path[108];
};
struct GuestSockAddr {
    uint16_t family;
    uint8_t data[14];
};
static_assert(sizeof(GuestIn) == 16, "guest sockaddr_in");
static_assert(sizeof(GuestIn6) == 28, "guest sockaddr_in6");
static_assert(sizeof(GuestUn) == 110, "guest sockaddr_un");

static void set_host_len(struct sockaddr *sa, socklen_t len)
{
#ifdef AXIOM_ORBIS
    ((struct sockaddr *)sa)->sa_len = (unsigned char)len;
#else
    (void)sa;
    (void)len;
#endif
}

static bool guest_to_host_addr(const void *g, socklen_t glen,
                               struct sockaddr_storage *out, socklen_t *outlen)
{
    memset(out, 0, sizeof(*out));
    if (!g || glen < sizeof(uint16_t)) {
        if (outlen) *outlen = 0;
        return true;
    }
    uint16_t fam;
    memcpy(&fam, g, sizeof(fam));
    if (fam == AX_AF_INET && glen >= sizeof(GuestIn)) {
        const GuestIn *gi = (const GuestIn *)g;
        struct sockaddr_in *h = (struct sockaddr_in *)out;
        h->sin_family = AF_INET;
        h->sin_port = gi->port;
        memcpy(&h->sin_addr, &gi->addr, 4);
        set_host_len((struct sockaddr *)h, sizeof(*h));
        if (outlen) *outlen = sizeof(*h);
        return true;
    }
    if (fam == AX_AF_INET6 && glen >= sizeof(GuestIn6)) {
        const GuestIn6 *gi = (const GuestIn6 *)g;
        struct sockaddr_in6 *h = (struct sockaddr_in6 *)out;
        h->sin6_family = AF_INET6;
        h->sin6_port = gi->port;
        h->sin6_flowinfo = gi->flowinfo;
        memcpy(&h->sin6_addr, gi->addr, 16);
        h->sin6_scope_id = gi->scope_id;
        set_host_len((struct sockaddr *)h, sizeof(*h));
        if (outlen) *outlen = sizeof(*h);
        return true;
    }
    if (fam == AX_AF_UNIX && glen >= 2) {
        const GuestUn *gi = (const GuestUn *)g;
        struct sockaddr_un *h = (struct sockaddr_un *)out;
        h->sun_family = AF_UNIX;
        size_t n = glen - 2;
        if (n > sizeof(h->sun_path)) n = sizeof(h->sun_path);
        memcpy(h->sun_path, gi->path, n);
        socklen_t hl = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + n);
        set_host_len((struct sockaddr *)h, hl);
        if (outlen) *outlen = hl;
        return true;
    }
    // Unknown family: copy what fits and, on the FreeBSD-shaped host, fix
    // the leading length/family bytes.
    size_t n = glen < sizeof(*out) ? glen : sizeof(*out);
    memcpy(out, g, n);
#ifdef AXIOM_ORBIS
    unsigned char *b = (unsigned char *)out;
    b[1] = b[0];
    b[0] = (unsigned char)n;
#endif
    if (outlen) *outlen = (socklen_t)n;
    return true;
}

static void host_to_guest_addr(const struct sockaddr *h, socklen_t hlen,
                               void *g, socklen_t *glen)
{
    if (!g || !glen) return;
    socklen_t cap = *glen;
    memset(g, 0, cap);
    if (!h || hlen < sizeof(uint16_t)) {
        *glen = 0;
        return;
    }
    if (h->sa_family == AF_INET && cap >= sizeof(GuestIn)) {
        const struct sockaddr_in *hi = (const struct sockaddr_in *)h;
        GuestIn *gi = (GuestIn *)g;
        gi->family = AX_AF_INET;
        gi->port = hi->sin_port;
        memcpy(&gi->addr, &hi->sin_addr, 4);
        *glen = sizeof(GuestIn);
        return;
    }
    if (h->sa_family == AF_INET6 && cap >= sizeof(GuestIn6)) {
        const struct sockaddr_in6 *hi = (const struct sockaddr_in6 *)h;
        GuestIn6 *gi = (GuestIn6 *)g;
        gi->family = AX_AF_INET6;
        gi->port = hi->sin6_port;
        gi->flowinfo = hi->sin6_flowinfo;
        memcpy(gi->addr, &hi->sin6_addr, 16);
        gi->scope_id = hi->sin6_scope_id;
        *glen = sizeof(GuestIn6);
        return;
    }
    if (h->sa_family == AF_UNIX && cap >= 2) {
        const struct sockaddr_un *hu = (const struct sockaddr_un *)h;
        GuestUn *gu = (GuestUn *)g;
        gu->family = AX_AF_UNIX;
        size_t n = hlen > offsetof(struct sockaddr_un, sun_path)
                       ? hlen - offsetof(struct sockaddr_un, sun_path)
                       : 0;
        size_t maxn = cap - 2;
        if (maxn > sizeof(gu->path)) maxn = sizeof(gu->path);
        if (n > maxn) n = maxn;
        memcpy(gu->path, hu->sun_path, n);
        *glen = (socklen_t)(2 + n);
        return;
    }
    socklen_t n = hlen < cap ? hlen : cap;
    memcpy(g, h, n);
    ((uint16_t *)g)[0] = (uint16_t)h->sa_family;
    *glen = n;
}

// ----------------------------------------------------------------------
// socket(2) wrappers
// ----------------------------------------------------------------------
int host_socket(int domain, int type, int protocol)
{
    return ::socket(detail::socket_family_to_host(domain),
                    detail::socket_type_to_host(type), protocol);
}

int axiom_socket(int domain, int type, int protocol)
{
    int r = host_socket(domain, type, protocol);
    if (r < 0) detail::capture_errno();
    return r;
}

int axiom_socketpair(int domain, int type, int protocol, int sv[2])
{
    int r = ::socketpair(detail::socket_family_to_host(domain),
                         detail::socket_type_to_host(type), protocol, sv);
    if (r < 0) detail::capture_errno();
    return r;
}

int axiom_bind(int fd, const struct sockaddr *addr, socklen_t len)
{
    struct sockaddr_storage ss;
    socklen_t sl = 0;
    guest_to_host_addr(addr, len, &ss, &sl);
    int r = ::bind(fd, (struct sockaddr *)&ss, sl);
    if (r < 0) detail::capture_errno();
    return r;
}

int axiom_connect(int fd, const struct sockaddr *addr, socklen_t len)
{
    struct sockaddr_storage ss;
    socklen_t sl = 0;
    guest_to_host_addr(addr, len, &ss, &sl);
    int r = ::connect(fd, (struct sockaddr *)&ss, sl);
    if (r < 0) detail::capture_errno();
    return r;
}

int axiom_listen(int fd, int backlog)
{
    int r = ::listen(fd, backlog);
    if (r < 0) detail::capture_errno();
    return r;
}

int axiom_accept(int fd, struct sockaddr *addr, socklen_t *len)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    int r = ::accept(fd, (struct sockaddr *)&ss, addr ? &sl : nullptr);
    if (r < 0) {
        detail::capture_errno();
        return r;
    }
    if (addr && len) host_to_guest_addr((struct sockaddr *)&ss, sl, addr, len);
    return r;
}

int axiom_accept4(int fd, struct sockaddr *addr, socklen_t *len, int flags)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    int hflags = detail::socket_type_to_host(flags) & ~0xf;
    int r = ::accept4(fd, (struct sockaddr *)&ss, addr ? &sl : nullptr, hflags);
    if (r < 0) {
        detail::capture_errno();
        return r;
    }
    if (addr && len) host_to_guest_addr((struct sockaddr *)&ss, sl, addr, len);
    return r;
}

int axiom_shutdown(int fd, int how)
{
    int r = ::shutdown(fd, how);
    if (r < 0) detail::capture_errno();
    return r;
}

int axiom_getsockname(int fd, struct sockaddr *addr, socklen_t *len)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    int r = ::getsockname(fd, (struct sockaddr *)&ss, &sl);
    if (r < 0) {
        detail::capture_errno();
        return r;
    }
    host_to_guest_addr((struct sockaddr *)&ss, sl, addr, len);
    return r;
}

int axiom_getpeername(int fd, struct sockaddr *addr, socklen_t *len)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    int r = ::getpeername(fd, (struct sockaddr *)&ss, &sl);
    if (r < 0) {
        detail::capture_errno();
        return r;
    }
    host_to_guest_addr((struct sockaddr *)&ss, sl, addr, len);
    return r;
}

int axiom_getsockopt(int fd, int level, int opt, void *val, socklen_t *len)
{
    int hl = detail::socket_level_to_host(level);
    int ho = detail::socket_optname_to_host(level, opt);
    int r = ::getsockopt(fd, hl, ho, val, len);
    if (r < 0) detail::capture_errno();
    return r;
}

int axiom_setsockopt(int fd, int level, int opt, const void *val, socklen_t len)
{
    int hl = detail::socket_level_to_host(level);
    int ho = detail::socket_optname_to_host(level, opt);
    int r = ::setsockopt(fd, hl, ho, val, len);
    if (r < 0) detail::capture_errno();
    return r;
}

ssize_t axiom_sendto(int fd, const void *buf, size_t n, int flags,
                     const struct sockaddr *addr, socklen_t len)
{
    struct sockaddr_storage ss;
    socklen_t sl = 0;
    if (addr) guest_to_host_addr(addr, len, &ss, &sl);
    ssize_t r = ::sendto(fd, buf, n, flags, addr ? (struct sockaddr *)&ss : nullptr, sl);
    if (r < 0) detail::capture_errno();
    return r;
}

ssize_t axiom_recvfrom(int fd, void *buf, size_t n, int flags,
                       struct sockaddr *addr, socklen_t *len)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    ssize_t r = ::recvfrom(fd, buf, n, flags, addr ? (struct sockaddr *)&ss : nullptr,
                          addr ? &sl : nullptr);
    if (r < 0) {
        detail::capture_errno();
        return r;
    }
    if (addr && len) host_to_guest_addr((struct sockaddr *)&ss, sl, addr, len);
    return r;
}

// ----------------------------------------------------------------------
// msghdr / mmsghdr
// ----------------------------------------------------------------------
struct GuestMsgHdr {
    void *msg_name;
    uint32_t msg_namelen;
    uint32_t __pad1;
    struct iovec *msg_iov;
    size_t msg_iovlen;
    void *msg_control;
    size_t msg_controllen;
    int msg_flags;
    int __pad2;
};
static_assert(sizeof(GuestMsgHdr) == sizeof(struct msghdr), "msghdr ABI");

struct GuestMmMsgHdr {
    GuestMsgHdr msg_hdr;
    unsigned msg_len;
};

void guest_msg_to_host(const GuestMsgHdr *g, struct msghdr *h,
                       struct sockaddr_storage *ss, socklen_t *sslen)
{
    memset(h, 0, sizeof(*h));
    if (g->msg_name && g->msg_namelen) {
        guest_to_host_addr(g->msg_name, g->msg_namelen, ss, sslen);
        h->msg_name = ss;
        h->msg_namelen = *sslen;
    }
    h->msg_iov = g->msg_iov;
    h->msg_iovlen = (int)g->msg_iovlen;
    h->msg_control = g->msg_control;
    h->msg_controllen = (socklen_t)g->msg_controllen;
    h->msg_flags = g->msg_flags;
}

void host_msg_to_guest(const struct msghdr *h, GuestMsgHdr *g)
{
    if (g->msg_name && g->msg_namelen)
        host_to_guest_addr((struct sockaddr *)h->msg_name, h->msg_namelen,
                           g->msg_name, &g->msg_namelen);
    else
        g->msg_namelen = h->msg_namelen;
    g->msg_flags = h->msg_flags;
}

ssize_t axiom_sendmsg(int fd, const GuestMsgHdr *g, int flags)
{
    struct msghdr h;
    struct sockaddr_storage ss;
    socklen_t sl = 0;
    guest_msg_to_host(g, &h, &ss, &sl);
    ssize_t r = ::sendmsg(fd, &h, flags);
    if (r < 0) detail::capture_errno();
    return r;
}

ssize_t axiom_recvmsg(int fd, GuestMsgHdr *g, int flags)
{
    struct msghdr h;
    struct sockaddr_storage ss;
    socklen_t sl = 0;
    guest_msg_to_host(g, &h, &ss, &sl);
    ssize_t r = ::recvmsg(fd, &h, flags);
    if (r < 0) {
        detail::capture_errno();
        return r;
    }
    host_msg_to_guest(&h, g);
    return r;
}

int axiom_sendmmsg(int fd, GuestMmMsgHdr *vec, unsigned vlen, unsigned flags)
{
    if (vlen > 64) vlen = 64;
    struct mmsghdr host[64];
    struct sockaddr_storage ss[64];
    socklen_t sl[64];
    memset(host, 0, sizeof(host));
    for (unsigned i = 0; i < vlen; ++i)
        guest_msg_to_host(&vec[i].msg_hdr, &host[i].msg_hdr, &ss[i], &sl[i]);
    int r = ::sendmmsg(fd, host, vlen, flags);
    if (r < 0) {
        detail::capture_errno();
        return r;
    }
    for (int i = 0; i < r; ++i) vec[i].msg_len = host[i].msg_len;
    return r;
}

int axiom_recvmmsg(int fd, GuestMmMsgHdr *vec, unsigned vlen, unsigned flags,
                   struct timespec *timeout)
{
    if (vlen > 64) vlen = 64;
    struct mmsghdr host[64];
    struct sockaddr_storage ss[64];
    socklen_t sl[64];
    memset(host, 0, sizeof(host));
    for (unsigned i = 0; i < vlen; ++i)
        guest_msg_to_host(&vec[i].msg_hdr, &host[i].msg_hdr, &ss[i], &sl[i]);
    int r = ::recvmmsg(fd, host, vlen, flags, timeout);
    if (r < 0) {
        detail::capture_errno();
        return r;
    }
    for (int i = 0; i < r; ++i) {
        vec[i].msg_len = host[i].msg_len;
        host_msg_to_guest(&host[i].msg_hdr, &vec[i].msg_hdr);
    }
    return r;
}

// ----------------------------------------------------------------------
// DNS / getaddrinfo / gethostbyname
//
// The Orbis libc resolver pulls in sceNetGetDnsInfo, which the OpenOrbis
// stubs do not provide.  Hostnames are resolved through libSceNet's
// resolver after loading the internal Net module and creating a net pool
// (the same sequence as ps4-kit and OrbisWeb).  Results are synthesised in
// the guest's Bionic addrinfo/sockaddr layout.  Host tests inject a resolver
// backend so they stay deterministic and offline.
// ----------------------------------------------------------------------
#ifdef AXIOM_ORBIS
constexpr uint32_t kDnsSysmoduleNet = 0x8000001C;  // ORBIS_SYSMODULE_INTERNAL_NET
#endif
constexpr uint64_t kDnsFoundMs = 60 * 1000;
constexpr uint64_t kDnsMissingMs = 5 * 1000;
constexpr size_t kDnsCacheSize = 32;

struct DnsCacheEntry {
    char name[256];
    uint32_t address;
    int error;
    uint64_t expires_ms;
    bool used;
};

DnsCacheEntry g_dns_cache[kDnsCacheSize];
size_t g_dns_next_cache = 0;
pthread_mutex_t g_dns_lock = PTHREAD_MUTEX_INITIALIZER;
detail::DnsResolverFn g_dns_backend = nullptr;
thread_local char g_dns_stage[96];
thread_local uint32_t g_dns_native_error = 0;

uint64_t monotonic_ms()
{
    struct timespec ts;
    memset(&ts, 0, sizeof(ts));
    if (::clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

bool make_dns_key(const char *name, char *key, size_t cap)
{
    if (!name || !*name) return false;
    size_t n = strlen(name);
    if (n >= cap) return false;
    for (size_t i = 0; i < n; ++i)
        key[i] = (char)tolower((unsigned char)name[i]);
    while (n > 0 && key[n - 1] == '.') --n;
    if (n == 0) return false;
    key[n] = '\0';
    return true;
}

const char *eai_name(int e)
{
    switch (e) {
    case AX_EAI_ADDRFAMILY: return "ADDRFAMILY";
    case AX_EAI_AGAIN: return "AGAIN";
    case AX_EAI_BADFLAGS: return "BADFLAGS";
    case AX_EAI_BADHINTS: return "BADHINTS";
    case AX_EAI_FAIL: return "FAIL";
    case AX_EAI_FAMILY: return "FAMILY";
    case AX_EAI_MEMORY: return "MEMORY";
    case AX_EAI_NODATA: return "NODATA";
    case AX_EAI_NONAME: return "NONAME";
    case AX_EAI_OVERFLOW: return "OVERFLOW";
    case AX_EAI_PROTOCOL: return "PROTOCOL";
    case AX_EAI_SERVICE: return "SERVICE";
    case AX_EAI_SOCKTYPE: return "SOCKTYPE";
    case AX_EAI_SYSTEM: return "SYSTEM";
    default: return "UNKNOWN";
    }
}

#ifndef AXIOM_ORBIS
int host_eai_to_guest(int e)
{
#ifdef EAI_ADDRFAMILY
    if (e == EAI_ADDRFAMILY) return AX_EAI_ADDRFAMILY;
#endif
#ifdef EAI_AGAIN
    if (e == EAI_AGAIN) return AX_EAI_AGAIN;
#endif
#ifdef EAI_BADFLAGS
    if (e == EAI_BADFLAGS) return AX_EAI_BADFLAGS;
#endif
#ifdef EAI_BADHINTS
    if (e == EAI_BADHINTS) return AX_EAI_BADHINTS;
#endif
#ifdef EAI_FAIL
    if (e == EAI_FAIL) return AX_EAI_FAIL;
#endif
#ifdef EAI_FAMILY
    if (e == EAI_FAMILY) return AX_EAI_FAMILY;
#endif
#ifdef EAI_MEMORY
    if (e == EAI_MEMORY) return AX_EAI_MEMORY;
#endif
#ifdef EAI_NODATA
    if (e == EAI_NODATA) return AX_EAI_NODATA;
#endif
#ifdef EAI_NONAME
    if (e == EAI_NONAME) return AX_EAI_NONAME;
#endif
#ifdef EAI_OVERFLOW
    if (e == EAI_OVERFLOW) return AX_EAI_OVERFLOW;
#endif
#ifdef EAI_PROTOCOL
    if (e == EAI_PROTOCOL) return AX_EAI_PROTOCOL;
#endif
#ifdef EAI_SERVICE
    if (e == EAI_SERVICE) return AX_EAI_SERVICE;
#endif
#ifdef EAI_SOCKTYPE
    if (e == EAI_SOCKTYPE) return AX_EAI_SOCKTYPE;
#endif
#ifdef EAI_SYSTEM
    if (e == EAI_SYSTEM) return AX_EAI_SYSTEM;
#endif
    return AX_EAI_FAIL;
}

int host_resolve_ipv4(const char *name, uint32_t *address)
{
    snprintf(g_dns_stage, sizeof(g_dns_stage), "host-getaddrinfo");
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = nullptr;
    int rc = ::getaddrinfo(name, nullptr, &hints, &res);
    if (rc != 0) {
        g_dns_native_error = (uint32_t)rc;
        return host_eai_to_guest(rc);
    }
    int out = AX_EAI_NONAME;
    for (struct addrinfo *p = res; p; p = p->ai_next) {
        if (p->ai_family == AF_INET && p->ai_addr &&
            p->ai_addrlen >= sizeof(struct sockaddr_in)) {
            const struct sockaddr_in *in = (const struct sockaddr_in *)p->ai_addr;
            *address = in->sin_addr.s_addr;
            out = 0;
            break;
        }
    }
    if (res) ::freeaddrinfo(res);
    return out;
}
#endif

#ifdef AXIOM_ORBIS
pthread_mutex_t g_net_init_lock = PTHREAD_MUTEX_INITIALIZER;
bool g_net_init_tried = false;
int32_t g_net_pool = -1;
char g_net_init_failure[96];

int orbis_resolve_ipv4(const char *name, uint32_t *address)
{
    pthread_mutex_lock(&g_net_init_lock);
    if (!g_net_init_tried) {
        g_net_init_tried = true;
        int32_t load = (int32_t)sceSysmoduleLoadModuleInternal(
            (OrbisSysModuleInternal)kDnsSysmoduleNet);
        int32_t init = sceNetInit();
        int32_t pool = sceNetPoolCreate("AxiomDns", 64 * 1024, 0);
        if (pool >= 0) {
            g_net_pool = pool;
        } else {
            snprintf(g_net_init_failure, sizeof(g_net_init_failure),
                     "net-init(load=0x%x,init=0x%x,pool=0x%x)",
                     (unsigned)load, (unsigned)init, (unsigned)pool);
        }
    }
    int32_t pool = g_net_pool;
    if (pool < 0)
        snprintf(g_dns_stage, sizeof(g_dns_stage), "%s",
                 g_net_init_failure[0] ? g_net_init_failure : "net-init");
    pthread_mutex_unlock(&g_net_init_lock);
    if (pool < 0) return AX_EAI_FAIL;

    int32_t rid = sceNetResolverCreate("AxiomDns", pool, 0);
    if (rid < 0) {
        snprintf(g_dns_stage, sizeof(g_dns_stage), "resolver-create");
        g_dns_native_error = (uint32_t)rid;
        return AX_EAI_FAIL;
    }
    OrbisNetInAddr in;
    memset(&in, 0, sizeof(in));
    int32_t rc = sceNetResolverStartNtoa(rid, name, &in,
                                         5 * 1000 * 1000, 2, 0);
    sceNetResolverDestroy(rid);
    if (rc < 0) {
        snprintf(g_dns_stage, sizeof(g_dns_stage), "resolver-ntoa");
        g_dns_native_error = (uint32_t)rc;
        return AX_EAI_NONAME;
    }
    if (in.s_addr == 0) {
        snprintf(g_dns_stage, sizeof(g_dns_stage), "resolver-empty");
        return AX_EAI_NONAME;
    }
    snprintf(g_dns_stage, sizeof(g_dns_stage), "sce-resolver");
    *address = in.s_addr;
    return 0;
}
#endif

int resolve_ipv4(const char *name, uint32_t *address)
{
    char key[256];
    bool cacheable = make_dns_key(name, key, sizeof(key));
    uint64_t now = monotonic_ms();
    if (cacheable) {
        pthread_mutex_lock(&g_dns_lock);
        for (size_t i = 0; i < kDnsCacheSize; ++i) {
            const DnsCacheEntry &e = g_dns_cache[i];
            if (e.used && e.expires_ms > now && strcmp(e.name, key) == 0) {
                int err = e.error;
                uint32_t addr = e.address;
                pthread_mutex_unlock(&g_dns_lock);
                if (err == 0 && address) *address = addr;
                return err;
            }
        }
        pthread_mutex_unlock(&g_dns_lock);
    }

    g_dns_stage[0] = '\0';
    g_dns_native_error = 0;
    pthread_mutex_lock(&g_dns_lock);
    detail::DnsResolverFn backend = g_dns_backend;
    pthread_mutex_unlock(&g_dns_lock);

    uint32_t addr = 0;
    int err;
    if (backend) {
        err = backend(name, &addr);
    } else {
#ifdef AXIOM_ORBIS
        err = orbis_resolve_ipv4(name, &addr);
#else
        err = host_resolve_ipv4(name, &addr);
#endif
    }
    if (err == 0 && addr == 0) err = AX_EAI_NONAME;

    const char *stage = g_dns_stage[0] ? g_dns_stage : "resolve";
    if (err == 0) {
        detail::logf("dns: %.255s stage=%s address=%u.%u.%u.%u",
                     name, stage, addr & 0xff, (addr >> 8) & 0xff,
                     (addr >> 16) & 0xff, (addr >> 24) & 0xff);
    } else {
        char native[40];
        native[0] = '\0';
        if (g_dns_native_error)
            snprintf(native, sizeof(native), " native=0x%08x",
                     g_dns_native_error);
        detail::logf("dns: %.255s stage=%s error=%s(%d)%s",
                     name, stage, eai_name(err), err, native);
    }

    if (err == 0 && address) *address = addr;
    if (cacheable) {
        uint64_t expires = now + (err == 0 ? kDnsFoundMs : kDnsMissingMs);
        pthread_mutex_lock(&g_dns_lock);
        DnsCacheEntry *slot = nullptr;
        for (size_t i = 0; i < kDnsCacheSize; ++i) {
            if (g_dns_cache[i].used && strcmp(g_dns_cache[i].name, key) == 0) {
                slot = &g_dns_cache[i];
                break;
            }
        }
        if (!slot) {
            slot = &g_dns_cache[g_dns_next_cache];
            g_dns_next_cache = (g_dns_next_cache + 1) % kDnsCacheSize;
        }
        snprintf(slot->name, sizeof(slot->name), "%s", key);
        slot->address = err == 0 ? addr : 0;
        slot->error = err;
        slot->expires_ms = expires;
        slot->used = true;
        pthread_mutex_unlock(&g_dns_lock);
    }
    return err;
}

void dns_set_backend(detail::DnsResolverFn fn)
{
    pthread_mutex_lock(&g_dns_lock);
    g_dns_backend = fn;
    pthread_mutex_unlock(&g_dns_lock);
}

void dns_clear_cache()
{
    pthread_mutex_lock(&g_dns_lock);
    memset(g_dns_cache, 0, sizeof(g_dns_cache));
    g_dns_next_cache = 0;
    pthread_mutex_unlock(&g_dns_lock);
}

bool parse_numeric_port(const char *service, uint16_t *port)
{
    if (!service || !*service) return false;
    unsigned long v = 0;
    for (const char *p = service; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        v = v * 10 + (unsigned long)(*p - '0');
        if (v > 65535) return false;
    }
    *port = htons((uint16_t)v);
    return true;
}

bool lookup_service(const char *service, uint16_t *port)
{
    struct Service {
        const char *name;
        uint16_t port;
    };
    static const Service kServices[] = {
        {"ftp-data", 20}, {"ftp", 21}, {"ssh", 22}, {"telnet", 23},
        {"smtp", 25}, {"domain", 53}, {"bootps", 67}, {"bootpc", 68},
        {"tftp", 69}, {"gopher", 70}, {"finger", 79}, {"http", 80},
        {"kerberos", 88}, {"pop3", 110}, {"sunrpc", 111}, {"auth", 113},
        {"nntp", 119}, {"ntp", 123}, {"imap2", 143}, {"snmp", 161},
        {"snmptrap", 162}, {"bgp", 179}, {"irc", 194}, {"ldap", 389},
        {"https", 443}, {"ws", 80}, {"wss", 443}, {"microsoft-ds", 445},
        {"kpasswd", 464}, {"isakmp", 500}, {"syslog", 514}, {"ldaps", 636},
        {"domain-s", 853}, {"ftps-data", 989}, {"ftps", 990},
        {"telnets", 992}, {"imaps", 993}, {"pop3s", 995}, {"socks", 1080},
        {"openvpn", 1194}, {"ms-sql-s", 1433}, {"pptp", 1723},
        {"radius", 1812}, {"radius-acct", 1813}, {"nfs", 2049},
        {"mysql", 3306}, {"ms-wbt-server", 3389}, {"sip", 5060},
        {"sips", 5061}, {"postgresql", 5432}, {"redis", 6379},
        {"http-alt", 8080},
    };
    for (size_t i = 0; i < sizeof(kServices) / sizeof(kServices[0]); ++i) {
        if (strcasecmp(service, kServices[i].name) == 0) {
            *port = htons(kServices[i].port);
            return true;
        }
    }
    return false;
}

bionic::AddrInfo *new_guest_ai(int family, int socktype, int protocol,
                               const void *addr, uint16_t port, const char *canon)
{
    bionic::AddrInfo *n = (bionic::AddrInfo *)calloc(1, sizeof(*n));
    if (!n) return nullptr;
    n->ai_family = family;
    n->ai_socktype = socktype;
    n->ai_protocol = protocol;
    if (family == AX_AF_INET) {
        GuestIn *g = (GuestIn *)calloc(1, sizeof(GuestIn));
        if (!g) {
            free(n);
            return nullptr;
        }
        g->family = AX_AF_INET;
        g->port = port;
        memcpy(&g->addr, addr, 4);
        n->ai_addr = (struct sockaddr *)g;
        n->ai_addrlen = sizeof(GuestIn);
    } else if (family == AX_AF_INET6) {
        GuestIn6 *g = (GuestIn6 *)calloc(1, sizeof(GuestIn6));
        if (!g) {
            free(n);
            return nullptr;
        }
        g->family = AX_AF_INET6;
        g->port = port;
        memcpy(g->addr, addr, 16);
        n->ai_addr = (struct sockaddr *)g;
        n->ai_addrlen = sizeof(GuestIn6);
    } else {
        free(n);
        return nullptr;
    }
    if (canon) {
        n->ai_canonname = strdup(canon);
        if (!n->ai_canonname) {
            free(n->ai_addr);
            free(n);
            return nullptr;
        }
    }
    return n;
}

int axiom_getaddrinfo(const char *node, const char *service,
                      const bionic::AddrInfo *ghints, bionic::AddrInfo **res)
{
    if (!res) return AX_EAI_FAIL;
    *res = nullptr;
    int family = ghints ? ghints->ai_family : AX_AF_UNSPEC;
    int socktype = ghints ? ghints->ai_socktype : 0;
    int protocol = ghints ? ghints->ai_protocol : 0;
    int flags = ghints ? ghints->ai_flags : 0;

    const int allowed_flags = AX_AI_PASSIVE | AX_AI_CANONNAME |
                              AX_AI_NUMERICHOST | AX_AI_NUMERICSERV |
                              AX_AI_ADDRCONFIG | AX_AI_V4MAPPED |
                              AX_AI_V4MAPPED_CFG | AX_AI_ALL;
    if (flags & ~allowed_flags) return AX_EAI_BADFLAGS;
    if (family != AX_AF_UNSPEC && family != AX_AF_INET &&
        family != AX_AF_INET6)
        return AX_EAI_FAMILY;
    if (socktype != 0 && socktype != AX_SOCK_STREAM &&
        socktype != AX_SOCK_DGRAM && socktype != AX_SOCK_RAW)
        return AX_EAI_SOCKTYPE;

    int combos_type[2] = {0, 0};
    int combos_proto[2] = {0, 0};
    int ncombos = 0;
    if (socktype == 0) {
        if (protocol == 0) {
            combos_type[0] = AX_SOCK_STREAM;
            combos_proto[0] = AX_IPPROTO_TCP;
            combos_type[1] = AX_SOCK_DGRAM;
            combos_proto[1] = AX_IPPROTO_UDP;
            ncombos = 2;
        } else if (protocol == AX_IPPROTO_TCP) {
            combos_type[0] = AX_SOCK_STREAM;
            combos_proto[0] = AX_IPPROTO_TCP;
            ncombos = 1;
        } else if (protocol == AX_IPPROTO_UDP) {
            combos_type[0] = AX_SOCK_DGRAM;
            combos_proto[0] = AX_IPPROTO_UDP;
            ncombos = 1;
        } else {
            return AX_EAI_SOCKTYPE;
        }
    } else if (socktype == AX_SOCK_STREAM) {
        if (protocol != 0 && protocol != AX_IPPROTO_TCP) return AX_EAI_BADHINTS;
        combos_type[0] = AX_SOCK_STREAM;
        combos_proto[0] = AX_IPPROTO_TCP;
        ncombos = 1;
    } else if (socktype == AX_SOCK_DGRAM) {
        if (protocol != 0 && protocol != AX_IPPROTO_UDP) return AX_EAI_BADHINTS;
        combos_type[0] = AX_SOCK_DGRAM;
        combos_proto[0] = AX_IPPROTO_UDP;
        ncombos = 1;
    } else {  // SOCK_RAW
        combos_type[0] = AX_SOCK_RAW;
        combos_proto[0] = protocol;
        ncombos = 1;
    }

    uint16_t port = 0;
    if (service) {
        if (!parse_numeric_port(service, &port)) {
            if (flags & AX_AI_NUMERICSERV) return AX_EAI_NONAME;
            if (!lookup_service(service, &port)) return AX_EAI_SERVICE;
        }
    }

    if (node && !*node) return AX_EAI_NONAME;  // empty hostname is invalid

    struct in_addr a4;
    struct in6_addr a6;
    bool is_v4 = false;
    bool is_v6 = false;
    uint32_t v4 = 0;
    uint8_t v6[16];
    memset(v6, 0, sizeof(v6));
    memset(&a4, 0, sizeof(a4));
    memset(&a6, 0, sizeof(a6));
    const char *canon_source = node;

    if (!node) {
        // Wildcard/listen address or loopback when no host is supplied.
        if (family == AX_AF_INET6) {
            is_v6 = true;
            if (flags & AX_AI_PASSIVE) {
                memcpy(v6, &in6addr_any, sizeof(v6));
            } else {
                memcpy(v6, &in6addr_loopback, sizeof(v6));
            }
        } else {
            is_v4 = true;
            v4 = (flags & AX_AI_PASSIVE) ? htonl(INADDR_ANY)
                                         : htonl(INADDR_LOOPBACK);
        }
        canon_source = nullptr;
    } else if (inet_pton(AF_INET, node, &a4) == 1) {
        is_v4 = true;
        v4 = a4.s_addr;
    } else if (inet_pton(AF_INET6, node, &a6) == 1) {
        is_v6 = true;
        memcpy(v6, &a6, sizeof(v6));
    } else if (flags & AX_AI_NUMERICHOST) {
        return AX_EAI_NONAME;
    } else if (strcasecmp(node, "localhost") == 0 ||
               strcasecmp(node, "localhost.") == 0) {
        if (family == AX_AF_INET6) {
            is_v6 = true;
            memcpy(v6, &in6addr_loopback, sizeof(v6));
        } else {
            is_v4 = true;
            v4 = htonl(INADDR_LOOPBACK);
        }
    } else {
        uint32_t addr = 0;
        int err = resolve_ipv4(node, &addr);
        if (err != 0) return err;
        is_v4 = true;
        v4 = addr;
    }

    int out_family = 0;
    const uint8_t *out_bytes = nullptr;
    uint8_t mapped_v6[16];
    memset(mapped_v6, 0, sizeof(mapped_v6));

    if (is_v4) {
        if (family == AX_AF_INET || family == AX_AF_UNSPEC) {
            out_family = AX_AF_INET;
            out_bytes = (const uint8_t *)&v4;
        } else {  // AF_INET6 with an IPv4-only answer
            if (flags & AX_AI_V4MAPPED) {
                mapped_v6[10] = 0xff;
                mapped_v6[11] = 0xff;
                memcpy(mapped_v6 + 12, &v4, 4);
                out_family = AX_AF_INET6;
                out_bytes = mapped_v6;
            } else {
                return AX_EAI_NODATA;
            }
        }
    } else if (is_v6) {
        if (family == AX_AF_INET) return AX_EAI_NODATA;
        out_family = AX_AF_INET6;
        out_bytes = v6;
    } else {
        return AX_EAI_NONAME;
    }

    bionic::AddrInfo *head = nullptr;
    bionic::AddrInfo **tail = &head;
    bool first = true;
    for (int i = 0; i < ncombos; ++i) {
        const char *canon = nullptr;
        if (first && (flags & AX_AI_CANONNAME) && canon_source)
            canon = canon_source;
        bionic::AddrInfo *n = new_guest_ai(out_family, combos_type[i],
                                           combos_proto[i], out_bytes, port,
                                           canon);
        if (!n) {
            detail::free_guest_addrinfo(head);
            return AX_EAI_MEMORY;
        }
        *tail = n;
        tail = &n->ai_next;
        first = false;
    }
    *res = head;
    return 0;
}

void axiom_freeaddrinfo(bionic::AddrInfo *p) { detail::free_guest_addrinfo(p); }

const char *axiom_gai_strerror(int e)
{
    switch (e) {
    case AX_EAI_ADDRFAMILY: return "Address family for hostname not supported";
    case AX_EAI_BADFLAGS: return "Invalid value for ai_flags";
    case AX_EAI_NONAME: return "Name or service not known";
    case AX_EAI_AGAIN: return "Temporary failure in name resolution";
    case AX_EAI_FAIL: return "Non-recoverable failure in name resolution";
    case AX_EAI_FAMILY: return "ai_family not supported";
    case AX_EAI_SOCKTYPE: return "ai_socktype not supported";
    case AX_EAI_SERVICE: return "Servname not supported for ai_socktype";
    case AX_EAI_MEMORY: return "Memory allocation failure";
    case AX_EAI_SYSTEM: return "System error";
    case AX_EAI_NODATA: return "No address associated with hostname";
    case AX_EAI_BADHINTS: return "Invalid value for hints";
    case AX_EAI_OVERFLOW: return "Argument buffer overflow";
    case AX_EAI_PROTOCOL: return "Resolved protocol is unknown";
    default: return "Unknown error";
    }
}

int axiom_getnameinfo(const struct sockaddr *addr, socklen_t len, char *host,
                      socklen_t hostlen, char *serv, socklen_t servlen, int flags)
{
    struct sockaddr_storage ss;
    socklen_t sl = 0;
    guest_to_host_addr(addr, len, &ss, &sl);
    if (flags & AX_NI_NAMEREQD) return AX_EAI_NONAME;
    uint16_t port = 0;
    if (ss.ss_family == AF_INET) {
        struct sockaddr_in *h = (struct sockaddr_in *)&ss;
        port = h->sin_port;
        if (host && hostlen)
            inet_ntop(AF_INET, &h->sin_addr, host, hostlen);
    } else if (ss.ss_family == AF_INET6) {
        struct sockaddr_in6 *h = (struct sockaddr_in6 *)&ss;
        port = h->sin6_port;
        if (host && hostlen)
            inet_ntop(AF_INET6, &h->sin6_addr, host, hostlen);
    } else {
        return AX_EAI_FAMILY;
    }
    if (serv && servlen) snprintf(serv, servlen, "%u", (unsigned)ntohs(port));
    return 0;
}

struct hostent *axiom_gethostbyname(const char *name)
{
    static char s_name[256];
    static uint32_t s_address;
    static char *s_addresses[2];
    static char *s_aliases[1];
    static struct hostent s_host;
    if (!name || !*name) return nullptr;

    struct in_addr a4;
    uint32_t address = 0;
    if (inet_pton(AF_INET, name, &a4) == 1) {
        address = a4.s_addr;
    } else if (strcasecmp(name, "localhost") == 0 ||
               strcasecmp(name, "localhost.") == 0) {
        address = htonl(INADDR_LOOPBACK);
    } else if (resolve_ipv4(name, &address) != 0) {
        return nullptr;
    }
    if (!address) return nullptr;

    snprintf(s_name, sizeof(s_name), "%s", name);
    s_address = address;
    s_addresses[0] = (char *)&s_address;
    s_addresses[1] = nullptr;
    s_aliases[0] = nullptr;
    s_host.h_name = s_name;
    s_host.h_aliases = s_aliases;
    s_host.h_addrtype = AX_AF_INET;
    s_host.h_length = sizeof(s_address);
    s_host.h_addr_list = s_addresses;
    return &s_host;
}

const Symbol kNetSymbols[] = {
    AXIOM_SHIM("socket", axiom_socket),
    AXIOM_SHIM("socketpair", axiom_socketpair),
    AXIOM_SHIM("bind", axiom_bind),
    AXIOM_SHIM("connect", axiom_connect),
    AXIOM_SHIM("listen", axiom_listen),
    AXIOM_SHIM("accept", axiom_accept),
    AXIOM_SHIM("accept4", axiom_accept4),
    AXIOM_SHIM("shutdown", axiom_shutdown),
    AXIOM_SHIM("getsockname", axiom_getsockname),
    AXIOM_SHIM("getpeername", axiom_getpeername),
    AXIOM_SHIM("getsockopt", axiom_getsockopt),
    AXIOM_SHIM("setsockopt", axiom_setsockopt),
    AXIOM_SHIM("sendto", axiom_sendto),
    AXIOM_SHIM("recvfrom", axiom_recvfrom),
    AXIOM_SHIM("sendmsg", axiom_sendmsg),
    AXIOM_SHIM("recvmsg", axiom_recvmsg),
    AXIOM_SHIM("sendmmsg", axiom_sendmmsg),
    AXIOM_SHIM("recvmmsg", axiom_recvmmsg),
    AXIOM_SHIM("getaddrinfo", axiom_getaddrinfo),
    AXIOM_SHIM("freeaddrinfo", axiom_freeaddrinfo),
    AXIOM_SHIM("gai_strerror", axiom_gai_strerror),
    AXIOM_SHIM("getnameinfo", axiom_getnameinfo),
    AXIOM_SHIM("gethostbyname", axiom_gethostbyname),
};

}  // namespace

namespace detail {
void set_dns_resolver_backend(DnsResolverFn fn) { dns_set_backend(fn); }
void dns_cache_clear_for_tests() { dns_clear_cache(); }
}  // namespace detail

const Symbol *net_symbols() { return kNetSymbols; }
size_t net_symbol_count()
{
    return sizeof(kNetSymbols) / sizeof(kNetSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
