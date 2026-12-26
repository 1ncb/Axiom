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
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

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
// getaddrinfo family
//
// The Orbis libc resolver pulls in sceNetGetDnsInfo, which the OpenOrbis
// stubs do not provide.  Until Phase 5 brings up the real network stack, the
// shims resolve numeric hosts (and the common service names) themselves and
// report EAI_NONAME for DNS.  No host resolver code is linked.
// ----------------------------------------------------------------------
uint16_t service_port(const char *service)
{
    if (!service) return 0;
    char *end = nullptr;
    long v = strtol(service, &end, 10);
    if (end && *end == 0 && v >= 0 && v <= 65535) return htons((uint16_t)v);
    struct Service {
        const char *name;
        uint16_t port;
    };
    static const Service kServices[] = {
        {"http", 80}, {"https", 443}, {"ftp", 21}, {"ssh", 22},
        {"domain", 53}, {"ntp", 123}, {"ws", 80}, {"wss", 443},
    };
    for (size_t i = 0; i < sizeof(kServices) / sizeof(kServices[0]); ++i)
        if (strcmp(service, kServices[i].name) == 0)
            return htons(kServices[i].port);
    return 0;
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
        if (g) {
            g->family = AX_AF_INET;
            g->port = port;
            memcpy(&g->addr, addr, 4);
            n->ai_addr = (struct sockaddr *)g;
            n->ai_addrlen = sizeof(GuestIn);
        }
    } else if (family == AX_AF_INET6) {
        GuestIn6 *g = (GuestIn6 *)calloc(1, sizeof(GuestIn6));
        if (g) {
            g->family = AX_AF_INET6;
            g->port = port;
            memcpy(g->addr, addr, 16);
            n->ai_addr = (struct sockaddr *)g;
            n->ai_addrlen = sizeof(GuestIn6);
        }
    }
    if (canon) {
        n->ai_canonname = strdup(canon);
    }
    return n;
}

int axiom_getaddrinfo(const char *node, const char *service,
                      const bionic::AddrInfo *ghints, bionic::AddrInfo **res)
{
    if (!res) return AX_EAI_FAIL;
    *res = nullptr;
    int family = ghints ? ghints->ai_family : 0;
    int socktype = ghints ? ghints->ai_socktype : 0;
    int protocol = ghints ? ghints->ai_protocol : 0;
    int flags = ghints ? ghints->ai_flags : 0;
    if (!socktype) socktype = AX_SOCK_STREAM;
    uint16_t port = service_port(service);

    struct sockaddr_storage ss;
    const void *addr = nullptr;
    int out_family = 0;
    memset(&ss, 0, sizeof(ss));
    if (!node) {
        if (family == 0 || family == AX_AF_INET) {
            out_family = AX_AF_INET;
            addr = &((struct sockaddr_in *)&ss)->sin_addr;
            if (!(flags & AX_AI_PASSIVE))
                ((struct sockaddr_in *)&ss)->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        } else {
            out_family = AX_AF_INET6;
            addr = &((struct sockaddr_in6 *)&ss)->sin6_addr;
            if (!(flags & AX_AI_PASSIVE))
                ((struct sockaddr_in6 *)&ss)->sin6_addr = in6addr_loopback;
        }
    } else {
        struct in_addr a4;
        struct in6_addr a6;
        if ((family == 0 || family == AX_AF_INET) &&
            inet_pton(AF_INET, node, &a4) == 1) {
            out_family = AX_AF_INET;
            addr = &a4;
        } else if ((family == 0 || family == AX_AF_INET6) &&
                   inet_pton(AF_INET6, node, &a6) == 1) {
            out_family = AX_AF_INET6;
            addr = &a6;
        } else {
            char key[160];
            snprintf(key, sizeof(key), "getaddrinfo:%s", node ? node : "");
            if (detail::log_once(key))
                detail::logf("getaddrinfo(%s): DNS resolution deferred to Phase 5",
                             node);
            return AX_EAI_NONAME;
        }
    }

    bionic::AddrInfo *head =
        new_guest_ai(out_family, socktype, protocol, addr, port,
                     (flags & AX_AI_CANONNAME) && node ? node : nullptr);
    if (!head) return AX_EAI_MEMORY;
    *res = head;
    return 0;
}

void axiom_freeaddrinfo(bionic::AddrInfo *p) { detail::free_guest_addrinfo(p); }

const char *axiom_gai_strerror(int e)
{
    switch (e) {
    case AX_EAI_BADFLAGS: return "Invalid value for ai_flags";
    case AX_EAI_NONAME: return "Name or service not known";
    case AX_EAI_AGAIN: return "Temporary failure in name resolution";
    case AX_EAI_FAIL: return "Non-recoverable failure in name resolution";
    case AX_EAI_FAMILY: return "ai_family not supported";
    case AX_EAI_SOCKTYPE: return "ai_socktype not supported";
    case AX_EAI_SERVICE: return "Servname not supported for ai_socktype";
    case AX_EAI_MEMORY: return "Memory allocation failure";
    case AX_EAI_SYSTEM: return "System error";
    case AX_EAI_OVERFLOW: return "Argument buffer overflow";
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
    if (detail::log_once("gethostbyname"))
        detail::logf("gethostbyname(%s): DNS resolution deferred to Phase 5",
                     name ? name : "(null)");
    return nullptr;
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

const Symbol *net_symbols() { return kNetSymbols; }
size_t net_symbol_count()
{
    return sizeof(kNetSymbols) / sizeof(kNetSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
