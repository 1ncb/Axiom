// Axiom - Bionic socket/network shims (Phase 2, batch 2).
//
// The guest speaks Linux/Android: sockaddr structures without sin_len,
// Linux socket families/levels/option names and Linux addrinfo layout.  The
// Orbis host is FreeBSD-shaped: sockaddr has a leading length byte, different
// option numbers and a different addrinfo order.  Every address that crosses
// the boundary is converted, including guest-left/Orbis-right control
// messages (cmsghdr field layout and SOL_SOCKET/SO_TIMESTAMP numbers).
#include "internal.h"

#include <fcntl.h>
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
#include <sys/ioctl.h>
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

uint64_t monotonic_ms();

static void set_host_len(struct sockaddr *sa, socklen_t len)
{
#ifdef AXIOM_ORBIS
    ((struct sockaddr *)sa)->sa_len = (unsigned char)len;
#else
    (void)sa;
    (void)len;
#endif
}

// ----------------------------------------------------------------------
// cmsg control message layout translation
// ----------------------------------------------------------------------
struct GuestCmsgHdr {
    size_t cmsg_len;
    int cmsg_level;
    int cmsg_type;
};
struct KernelCmsgHdr {
    uint32_t cmsg_len;
    int cmsg_level;
    int cmsg_type;
    int pad;
};
static_assert(sizeof(GuestCmsgHdr) == 16, "guest cmsghdr layout");
static_assert(sizeof(KernelCmsgHdr) == 16, "PS4 kernel cmsghdr layout");

constexpr int kKernelSolSocket = 0xffff;
constexpr int kKernelScmRights = 1;
constexpr int kKernelSoTimestamp = 0x400;
constexpr int kGuestScmRights = 1;
constexpr int kGuestIpv6Tclass = 67;

size_t cmsg_align8(size_t n) { return (n + 7u) & ~(size_t)7u; }

bool cmsg_to_kernel(int gl, int gt, int *kl, int *kt)
{
    if (gl == AX_SOL_SOCKET) {
        if (gt == kGuestScmRights) {
            *kl = kKernelSolSocket;
            *kt = kKernelScmRights;
            return true;
        }
        if (gt == AX_SO_TIMESTAMP) {
            *kl = kKernelSolSocket;
            *kt = kKernelSoTimestamp;
            return true;
        }
        return false;
    }
    if (gl == AX_IPPROTO_IP && gt == AX_IP_TOS) {
        *kl = AX_IPPROTO_IP;
        *kt = AX_IP_TOS;
        return true;
    }
    if (gl == AX_IPPROTO_IPV6 && gt == kGuestIpv6Tclass) {
        *kl = AX_IPPROTO_IPV6;
        *kt = kGuestIpv6Tclass;
        return true;
    }
    return false;
}

bool cmsg_to_guest(int kl, int kt, int *gl, int *gt)
{
    if (kl == kKernelSolSocket) {
        if (kt == kKernelScmRights) {
            *gl = AX_SOL_SOCKET;
            *gt = kGuestScmRights;
            return true;
        }
        if (kt == kKernelSoTimestamp) {
            *gl = AX_SOL_SOCKET;
            *gt = AX_SO_TIMESTAMP;
            return true;
        }
        return false;
    }
    if (kl == AX_IPPROTO_IP && kt == AX_IP_TOS) {
        *gl = AX_IPPROTO_IP;
        *gt = AX_IP_TOS;
        return true;
    }
    if (kl == AX_IPPROTO_IPV6 && kt == kGuestIpv6Tclass) {
        *gl = AX_IPPROTO_IPV6;
        *gt = kGuestIpv6Tclass;
        return true;
    }
    return false;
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
// Bounded, payload-free call logging
// ----------------------------------------------------------------------
constexpr size_t kLogNameMax = 96;
constexpr size_t kLogServiceMax = 32;

void sanitize_log_text(char *out, size_t cap, const char *in, size_t max_chars)
{
    if (!out || cap == 0) return;
    if (!in) {
        snprintf(out, cap, "none");
        return;
    }
    size_t limit = cap - 1;
    if (limit > max_chars) limit = max_chars;
    size_t i = 0;
    for (; i < limit && in[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)in[i];
        out[i] = (c >= 0x20 && c <= 0x7e) ? (char)c : '?';
    }
    out[i] = '\0';
}

void format_guest_addr(char *out, size_t cap, const void *addr, socklen_t len)
{
    if (!out || cap == 0) return;
    if (!addr || len < (socklen_t)sizeof(uint16_t)) {
        snprintf(out, cap, "none");
        return;
    }
    uint16_t fam = 0;
    memcpy(&fam, addr, sizeof(fam));
    if (fam == AX_AF_INET && len >= (socklen_t)sizeof(GuestIn)) {
        const GuestIn *in = (const GuestIn *)addr;
        char ip[INET_ADDRSTRLEN];
        if (::inet_ntop(AF_INET, &in->addr, ip, sizeof(ip)))
            snprintf(out, cap, "v4=%s:%u", ip, (unsigned)ntohs(in->port));
        else
            snprintf(out, cap, "v4=?");
        return;
    }
    if (fam == AX_AF_INET6 && len >= (socklen_t)sizeof(GuestIn6)) {
        const GuestIn6 *in = (const GuestIn6 *)addr;
        char ip[INET6_ADDRSTRLEN];
        if (::inet_ntop(AF_INET6, in->addr, ip, sizeof(ip)))
            snprintf(out, cap, "v6=[%s]:%u", ip, (unsigned)ntohs(in->port));
        else
            snprintf(out, cap, "v6=[?]");
        return;
    }
    if (fam == AX_AF_UNIX && len >= 2) {
        const GuestUn *un = (const GuestUn *)addr;
        size_t n = (size_t)(len - 2);
        if (n > sizeof(un->path)) n = sizeof(un->path);
        char path[sizeof(un->path) + 1];
        memcpy(path, un->path, n);
        path[n] = '\0';
        char safe[97];
        sanitize_log_text(safe, sizeof(safe), path, 96);
        snprintf(out, cap, "unix=%s", safe);
        return;
    }
    snprintf(out, cap, "family=%u", (unsigned)fam);
}

size_t iov_total_len(const struct iovec *iov, size_t cnt)
{
    if (!iov) return 0;
    size_t limit = cnt > 1024 ? 1024 : cnt;
    size_t total = 0;
    for (size_t i = 0; i < limit; ++i) {
        size_t n = iov[i].iov_len;
        if (total > (size_t)-1 - n) return (size_t)-1;
        total += n;
    }
    return total;
}

// ----------------------------------------------------------------------
// Per-fd non-blocking state and background non-blocking connect
//
// Console evidence (ProsperoBlox net_shim.c, GPL-3.0, behavioral reference
// only): PS4 denies fcntl(F_SETFL) on sockets with EACCES, F_GETFL/F_SETFL
// pairs lose O_NONBLOCK, and FIONBIO is refused on some socket types.  The
// working emulation keeps a per-fd shadow state, tries the kernel's
// FreeBSD-shaped FIONBIO (0x8004667e, ps4-kit/orbis-compat), then adds
// MSG_DONTWAIT (0x80 on Orbis) to every send/recv when the kernel refuses.
// ----------------------------------------------------------------------
constexpr int kNetFdMax = 4096;
#ifndef AXIOM_ORBIS
#ifndef FIONBIO
#define FIONBIO 0x5421
#endif
#endif

struct NetFdSlot {
    bool is_socket;
    bool nonblock;
    int connect_state;  // 0 none, 1 in progress, 2 completed pending
    int connect_err;    // guest errno from the background connect
    unsigned connect_gen;
};

NetFdSlot g_net_fds[kNetFdMax];
pthread_mutex_t g_net_fd_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_net_fd_cond = PTHREAD_COND_INITIALIZER;

bool net_fd_in_range(int fd)
{
    return fd >= 0 && fd < kNetFdMax;
}

// ----------------------------------------------------------------------
// Bounded TLS record observability
//
// Run 22 reached TCP/TLS: Roblox sent a 1539-byte ClientHello and received a
// 5-byte record header plus 2 payload bytes (the shape of a TLS alert), but
// the shim logged only lengths.  Parse record framing in both directions,
// log headers and alert level/description, and hex-dump only the first
// ClientHello per connection.  Never dump application_data or any payload
// after that ClientHello.  Parsing is fail-safe: a stream whose first bytes
// are not a plausible TLS record is ignored permanently in that direction.
// ----------------------------------------------------------------------
constexpr size_t kTlsHelloCap = 2048;
constexpr size_t kTlsHelloLine = 32;
constexpr unsigned kTlsMaxHeaderLogs = 128;

struct TlsDirState {
    uint8_t hdr[5];
    uint8_t hdr_len;
    uint8_t rec_type;
    uint8_t rec_major;
    uint8_t rec_minor;
    uint16_t rec_len;
    uint32_t payload_rem;
    uint32_t payload_off;
    bool disabled;
    bool alert_pending;
    bool alert_logged;
    uint8_t alert_got;
    uint8_t alert[2];
    bool hello_active;
    bool hello_done;
    uint8_t *hello_buf;
    size_t hello_buf_len;
    bool hello_buf_truncated;
    uint32_t hello_dumped;
    bool hello_trunc_logged;
    uint8_t hello_line[kTlsHelloLine];
    uint8_t hello_line_len;
    uint16_t hello_line_start;
    unsigned records_logged;
    bool headers_suppressed;
};

struct TlsFdState {
    bool type_known;
    bool is_stream;
    TlsDirState dir[2];  // 0: guest send (client->server), 1: guest recv
};

TlsFdState g_tls_fds[kNetFdMax];
pthread_mutex_t g_tls_lock = PTHREAD_MUTEX_INITIALIZER;

const char *tls_type_name(uint8_t t)
{
    switch (t) {
    case 20: return "change_cipher_spec";
    case 21: return "alert";
    case 22: return "handshake";
    case 23: return "application_data";
    case 24: return "heartbeat";
    default: return "unknown";
    }
}

const char *tls_alert_level_name(uint8_t l)
{
    if (l == 1) return "warning";
    if (l == 2) return "fatal";
    return "unknown";
}

const char *tls_alert_desc_name(uint8_t d)
{
    switch (d) {
    case 0: return "close_notify";
    case 10: return "unexpected_message";
    case 20: return "bad_record_mac";
    case 21: return "decryption_failed";
    case 22: return "record_overflow";
    case 30: return "decompression_failure";
    case 40: return "handshake_failure";
    case 41: return "no_certificate";
    case 42: return "bad_certificate";
    case 43: return "unsupported_certificate";
    case 44: return "certificate_revoked";
    case 45: return "certificate_expired";
    case 46: return "certificate_unknown";
    case 47: return "illegal_parameter";
    case 48: return "unknown_ca";
    case 49: return "access_denied";
    case 50: return "decode_error";
    case 51: return "decrypt_error";
    case 60: return "export_restriction";
    case 70: return "protocol_version";
    case 71: return "insufficient_security";
    case 80: return "internal_error";
    case 86: return "inappropriate_fallback";
    case 90: return "user_canceled";
    case 100: return "no_renegotiation";
    case 109: return "missing_extension";
    case 110: return "unsupported_extension";
    case 112: return "unrecognized_name";
    case 116: return "certificate_required";
    case 120: return "no_application_protocol";
    default: return "unknown";
    }
}

void tls_clear_dir(TlsDirState *d)
{
    if (!d) return;
    if (d->hello_buf) free(d->hello_buf);
    memset(d, 0, sizeof(*d));
}

void tls_reset_fd(int fd)
{
    if (!net_fd_in_range(fd)) return;
    pthread_mutex_lock(&g_tls_lock);
    tls_clear_dir(&g_tls_fds[fd].dir[0]);
    tls_clear_dir(&g_tls_fds[fd].dir[1]);
    g_tls_fds[fd].type_known = false;
    g_tls_fds[fd].is_stream = false;
    pthread_mutex_unlock(&g_tls_lock);
}

void tls_hex(const uint8_t *p, size_t n, char *out)
{
    static const char digits[] = "0123456789abcdef";
    size_t o = 0;
    for (size_t i = 0; i < n; ++i) {
        if (i) out[o++] = ' ';
        out[o++] = digits[p[i] >> 4];
        out[o++] = digits[p[i] & 0xf];
    }
    out[o] = '\0';
}

void tls_hello_flush_line(int fd, TlsDirState *st)
{
    if (!st->hello_line_len) return;
    char hex[kTlsHelloLine * 3 + 1];
    tls_hex(st->hello_line, st->hello_line_len, hex);
    detail::logf("tls: fd=%d hello+%04u %s", fd,
                 (unsigned)st->hello_line_start, hex);
    st->hello_line_len = 0;
    st->hello_line_start = 0;
}

bool tls_parse_sni(const uint8_t *b, size_t n, char *out, size_t cap)
{
    if (!out || cap == 0) return false;
    out[0] = '\0';
    if (!b || n < 4 || b[0] != 1) return false;
    size_t hs_len = ((size_t)b[1] << 16) | ((size_t)b[2] << 8) | b[3];
    size_t end = 4 + hs_len;
    if (end > n) end = n;
    size_t off = 4;
    if (off + 2 + 32 + 1 > end) return false;
    off += 2 + 32;  // legacy_version + random
    uint8_t sid_len = b[off++];
    if (off + sid_len + 2 > end) return false;
    off += sid_len;
    uint16_t cs_len = (uint16_t)(((uint16_t)b[off] << 8) | b[off + 1]);
    off += 2;
    if (off + cs_len + 1 > end) return false;
    off += cs_len;
    uint8_t cm_len = b[off++];
    if (off + cm_len + 2 > end) return false;
    off += cm_len;
    uint16_t ext_total = (uint16_t)(((uint16_t)b[off] << 8) | b[off + 1]);
    off += 2;
    size_t ext_end = off + ext_total;
    if (ext_end > end) ext_end = end;
    while (off + 4 <= ext_end) {
        uint16_t etype = (uint16_t)(((uint16_t)b[off] << 8) | b[off + 1]);
        uint16_t elen = (uint16_t)(((uint16_t)b[off + 2] << 8) | b[off + 3]);
        off += 4;
        if (off + elen > ext_end) break;
        if (etype == 0) {
            size_t p = off;
            size_t e = off + elen;
            if (p + 2 > e) return false;
            uint16_t list_len = (uint16_t)(((uint16_t)b[p] << 8) | b[p + 1]);
            p += 2;
            size_t le = p + list_len;
            if (le > e) le = e;
            while (p + 3 <= le) {
                uint8_t name_type = b[p];
                uint16_t name_len =
                    (uint16_t)(((uint16_t)b[p + 1] << 8) | b[p + 2]);
                p += 3;
                if (p + name_len > le) break;
                if (name_type == 0 && name_len > 0) {
                    size_t copy = name_len;
                    if (copy >= cap) copy = cap - 1;
                    for (size_t i = 0; i < copy; ++i) {
                        unsigned char c = b[p + i];
                        out[i] = (c >= 0x21 && c <= 0x7e) ? (char)c : '?';
                    }
                    out[copy] = '\0';
                    return true;
                }
                p += name_len;
            }
        }
        off += elen;
    }
    return false;
}

void tls_hello_finish(int fd, TlsDirState *st)
{
    tls_hello_flush_line(fd, st);
    if (!st->hello_trunc_logged && st->hello_dumped < st->rec_len) {
        st->hello_trunc_logged = true;
        detail::logf("tls: fd=%d hello dump truncated at %u of %u bytes",
                     fd, (unsigned)st->hello_dumped, (unsigned)st->rec_len);
    }
    char sni[256];
    bool have_sni = st->hello_buf &&
                    tls_parse_sni(st->hello_buf, st->hello_buf_len, sni,
                                  sizeof(sni));
    char random_hex[33];
    random_hex[0] = '\0';
    unsigned version = 0;
    if (st->hello_buf && st->hello_buf_len >= 38) {
        version = ((unsigned)st->hello_buf[4] << 8) | st->hello_buf[5];
        char full[65];
        tls_hex(st->hello_buf + 6, 16, full);
        // tls_hex separates bytes with spaces; compact the 16 random bytes.
        size_t o = 0;
        for (size_t i = 0; full[i] && o < sizeof(random_hex) - 1; ++i)
            if (full[i] != ' ') random_hex[o++] = full[i];
        random_hex[o] = '\0';
    }
    detail::logf("tls: fd=%d hello summary version=0x%04x random=%s sni=%s "
                 "record_len=%u parsed=%s",
                 fd, version, random_hex[0] ? random_hex : "unknown",
                 have_sni ? sni : "none", (unsigned)st->rec_len,
                 st->hello_buf_truncated ? "truncated" : "ok");
    if (st->hello_buf) {
        free(st->hello_buf);
        st->hello_buf = nullptr;
    }
    st->hello_buf_len = 0;
    st->hello_active = false;
    st->hello_done = true;
}

void tls_handle_payload(int fd, int dir_idx, TlsDirState *st,
                        const uint8_t *data, size_t n)
{
    if (!n) return;
    if (st->alert_pending && !st->alert_logged) {
        size_t used = 0;
        while (used < n && st->alert_got < 2) {
            st->alert[st->alert_got++] = data[used++];
            if (st->alert_got == 2) {
                st->alert_logged = true;
                detail::logf("tls: fd=%d dir=%s alert level=%u(%s) "
                             "description=%u(%s) raw=0x%02x%02x",
                             fd, dir_idx == 0 ? "c2s" : "s2c",
                             (unsigned)st->alert[0],
                             tls_alert_level_name(st->alert[0]),
                             (unsigned)st->alert[1],
                             tls_alert_desc_name(st->alert[1]),
                             (unsigned)st->alert[0],
                             (unsigned)st->alert[1]);
            }
        }
    }
    if (dir_idx != 0 || st->rec_type != 22 || st->hello_done) return;
    if (!st->hello_active) {
        if (st->payload_off != 0 || data[0] != 1) {
            st->hello_done = true;
            return;
        }
        st->hello_active = true;
        st->hello_buf = (uint8_t *)malloc(kTlsHelloCap);
        st->hello_buf_len = 0;
        st->hello_buf_truncated = false;
        if (st->hello_buf)
            detail::logf("tls: fd=%d hello begin record_len=%u dump_cap=%zu",
                         fd, (unsigned)st->rec_len, kTlsHelloCap);
        else
            detail::logf("tls: fd=%d hello begin record_len=%u dump_cap=%zu "
                         "parse_buf=oom",
                         fd, (unsigned)st->rec_len, kTlsHelloCap);
    }
    if (st->hello_buf && st->hello_buf_len < kTlsHelloCap) {
        size_t room = kTlsHelloCap - st->hello_buf_len;
        size_t cp = n < room ? n : room;
        memcpy(st->hello_buf + st->hello_buf_len, data, cp);
        st->hello_buf_len += cp;
        if (cp < n) st->hello_buf_truncated = true;
    } else if (st->hello_buf && n > 0) {
        st->hello_buf_truncated = true;
    }
    for (size_t i = 0; i < n; ++i) {
        if (st->hello_dumped < kTlsHelloCap) {
            if (st->hello_line_len == 0)
                st->hello_line_start =
                    (uint16_t)(st->payload_off + (uint32_t)i);
            st->hello_line[st->hello_line_len++] = data[i];
            st->hello_dumped++;
            if (st->hello_line_len == kTlsHelloLine)
                tls_hello_flush_line(fd, st);
        } else if (!st->hello_trunc_logged) {
            st->hello_trunc_logged = true;
            detail::logf("tls: fd=%d hello dump truncated at %u of %u bytes",
                         fd, (unsigned)st->hello_dumped, (unsigned)st->rec_len);
        }
    }
}

void tls_record_end(int fd, int dir_idx, TlsDirState *st)
{
    if (dir_idx == 0 && st->hello_active) tls_hello_finish(fd, st);
    if (st->alert_pending && !st->alert_logged && st->alert_got > 0) {
        detail::logf("tls: fd=%d dir=%s alert truncated bytes=%u",
                     fd, dir_idx == 0 ? "c2s" : "s2c",
                     (unsigned)st->alert_got);
    }
    st->alert_pending = false;
    st->alert_logged = false;
    st->payload_off = 0;
}

void tls_feed_locked(int fd, int dir_idx, const uint8_t *data, size_t n)
{
    TlsDirState &st = g_tls_fds[fd].dir[dir_idx];
    if (st.disabled || !data || n == 0) return;
    size_t i = 0;
    while (i < n) {
        if (st.hdr_len < 5) {
            while (st.hdr_len < 5 && i < n) st.hdr[st.hdr_len++] = data[i++];
            if (st.hdr_len < 5) break;
            uint8_t type = st.hdr[0];
            uint8_t vmaj = st.hdr[1];
            uint8_t vmin = st.hdr[2];
            uint16_t len = (uint16_t)(((uint16_t)st.hdr[3] << 8) | st.hdr[4]);
            bool plausible = type >= 20 && type <= 24 && vmaj == 3 &&
                             vmin <= 4 && len <= 18432;
            if (!plausible) {
                st.disabled = true;
                return;
            }
            st.rec_type = type;
            st.rec_major = vmaj;
            st.rec_minor = vmin;
            st.rec_len = len;
            st.payload_rem = len;
            st.payload_off = 0;
            st.alert_pending = (type == 21);
            st.alert_logged = false;
            st.alert_got = 0;
            if (st.records_logged < kTlsMaxHeaderLogs) {
                ++st.records_logged;
                detail::logf("tls: fd=%d dir=%s type=%u(%s) version=0x%02x%02x "
                             "len=%u",
                             fd, dir_idx == 0 ? "c2s" : "s2c",
                             (unsigned)type, tls_type_name(type),
                             (unsigned)vmaj, (unsigned)vmin,
                             (unsigned)len);
            } else if (!st.headers_suppressed) {
                st.headers_suppressed = true;
                detail::logf("tls: fd=%d dir=%s headers suppressed after %u "
                             "records",
                             fd, dir_idx == 0 ? "c2s" : "s2c",
                             kTlsMaxHeaderLogs);
            }
            if (len == 0) {
                st.hdr_len = 0;
                tls_record_end(fd, dir_idx, &st);
                continue;
            }
        }
        if (st.payload_rem == 0) {
            st.hdr_len = 0;
            continue;
        }
        size_t take = n - i;
        if (take > st.payload_rem) take = st.payload_rem;
        tls_handle_payload(fd, dir_idx, &st, data + i, take);
        i += take;
        st.payload_off += (uint32_t)take;
        st.payload_rem -= (uint32_t)take;
        if (st.payload_rem == 0) {
            tls_record_end(fd, dir_idx, &st);
            st.hdr_len = 0;
        }
    }
}

void tls_observe_fd(int fd, int dir_idx, const void *buf, size_t n)
{
    if (!net_fd_in_range(fd) || !buf || n == 0) return;
    pthread_mutex_lock(&g_tls_lock);
    TlsFdState &fs = g_tls_fds[fd];
    if (!fs.type_known) {
        fs.type_known = true;
        int type = 0;
        socklen_t tlen = sizeof(type);
        fs.is_stream = ::getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &tlen) == 0 &&
                       type == SOCK_STREAM;
        if (!fs.is_stream) {
            fs.dir[0].disabled = true;
            fs.dir[1].disabled = true;
        }
    }
    if (fs.is_stream) tls_feed_locked(fd, dir_idx, (const uint8_t *)buf, n);
    pthread_mutex_unlock(&g_tls_lock);
}

void tls_observe_iov_fd(int fd, int dir_idx, const struct iovec *iov,
                        size_t cnt, size_t n)
{
    if (!iov || n == 0) return;
    if (cnt > 1024) cnt = 1024;
    size_t left = n;
    for (size_t i = 0; i < cnt && left > 0; ++i) {
        size_t take = iov[i].iov_len < left ? iov[i].iov_len : left;
        if (take && iov[i].iov_base)
            tls_observe_fd(fd, dir_idx, iov[i].iov_base, take);
        left -= take;
    }
}

unsigned long kernel_fionbio_request()
{
#ifdef AXIOM_ORBIS
    return 0x8004667eUL;  // FreeBSD/PS4 _IOW('f', 126, int)
#else
    return (unsigned long)FIONBIO;
#endif
}

bool host_fd_is_socket(int fd)
{
    int type = 0;
    socklen_t len = sizeof(type);
    return ::getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len) == 0;
}

void nb_register_socket(int fd)
{
    if (!net_fd_in_range(fd)) return;
    tls_reset_fd(fd);
    pthread_mutex_lock(&g_net_fd_lock);
    NetFdSlot &s = g_net_fds[fd];
    unsigned gen = s.connect_gen + 1;
    s = NetFdSlot();
    s.is_socket = true;
    s.connect_gen = gen;
    pthread_mutex_unlock(&g_net_fd_lock);
}

void nb_forget_fd(int fd)
{
    if (!net_fd_in_range(fd)) return;
    tls_reset_fd(fd);
    pthread_mutex_lock(&g_net_fd_lock);
    NetFdSlot &s = g_net_fds[fd];
    unsigned gen = s.connect_gen + 1;
    s = NetFdSlot();
    s.connect_gen = gen;
    pthread_mutex_unlock(&g_net_fd_lock);
}

bool nb_is_socket(int fd)
{
    if (!net_fd_in_range(fd)) return false;
    pthread_mutex_lock(&g_net_fd_lock);
    bool v = g_net_fds[fd].is_socket;
    pthread_mutex_unlock(&g_net_fd_lock);
    return v;
}

bool nb_is_nonblock(int fd)
{
    if (!net_fd_in_range(fd)) return false;
    pthread_mutex_lock(&g_net_fd_lock);
    const NetFdSlot &s = g_net_fds[fd];
    bool v = s.is_socket && s.nonblock;
    pthread_mutex_unlock(&g_net_fd_lock);
    return v;
}

void nb_note_nonblock(int fd, bool on)
{
    if (!net_fd_in_range(fd)) return;
    pthread_mutex_lock(&g_net_fd_lock);
    NetFdSlot &s = g_net_fds[fd];
    if (s.is_socket) s.nonblock = on;
    pthread_mutex_unlock(&g_net_fd_lock);
}

int nb_effective_msg_flags(int fd, int guest_flags)
{
    if (nb_is_nonblock(fd)) return guest_flags | AX_MSG_DONTWAIT;
    return guest_flags;
}

int nb_set_nonblock_fd(int fd, bool on, const char **method,
                       int *fallback_guest_errno)
{
    if (method) *method = "none";
    if (fallback_guest_errno) *fallback_guest_errno = 0;

    bool tracked_socket = nb_is_socket(fd);
    int fcntl_err = 0;

    int fl = ::fcntl(fd, F_GETFL, 0);
    if (fl >= 0) {
        // F_SETFL changes status flags only.  Strip access-mode bits and
        // rebuild the requested non-blocking bit so FreeBSD/PS4 does not
        // reject the call with EACCES.
        int hset = (fl & ~3 & ~O_NONBLOCK) | (on ? O_NONBLOCK : 0);
        if (::fcntl(fd, F_SETFL, hset) == 0) {
            if (tracked_socket) nb_note_nonblock(fd, on);
            if (method) *method = "fcntl";
            return 0;
        }
        fcntl_err = errno;
    } else {
        fcntl_err = errno;
    }

    bool is_sock = tracked_socket || host_fd_is_socket(fd);
    if (is_sock) {
        int v = on ? 1 : 0;
        if (::ioctl(fd, kernel_fionbio_request(), &v) == 0) {
            if (!net_fd_in_range(fd)) {
                // Out-of-range fd cannot be tracked; treat as failure.
            } else {
                pthread_mutex_lock(&g_net_fd_lock);
                g_net_fds[fd].is_socket = true;
                g_net_fds[fd].nonblock = on;
                pthread_mutex_unlock(&g_net_fd_lock);
            }
            if (method) *method = "fionbio";
            if (fallback_guest_errno && fcntl_err)
                *fallback_guest_errno = detail::errno_to_guest(fcntl_err);
            return 0;
        }
        int ioctl_err = errno;
        if (net_fd_in_range(fd)) {
            pthread_mutex_lock(&g_net_fd_lock);
            g_net_fds[fd].is_socket = true;
            g_net_fds[fd].nonblock = on;
            pthread_mutex_unlock(&g_net_fd_lock);
            if (method) *method = "shadow";
            if (fallback_guest_errno) {
                int e = ioctl_err ? ioctl_err : fcntl_err;
                *fallback_guest_errno = detail::errno_to_guest(e);
            }
            return 0;
        }
        if (fallback_guest_errno)
            *fallback_guest_errno = detail::errno_to_guest(ioctl_err);
    }

    int e = fcntl_err ? fcntl_err : errno;
    *detail::guest_errno() = detail::errno_to_guest(e);
    if (fallback_guest_errno)
        *fallback_guest_errno = detail::errno_to_guest(e);
    return -1;
}

struct ConnectJob {
    int orig_fd;
    int io_fd;
    unsigned gen;
    struct sockaddr_storage addr;
    socklen_t len;
};

void *connect_bg_thread(void *arg)
{
    ConnectJob *j = (ConnectJob *)arg;
    struct timespec t0, t1;
    ::clock_gettime(CLOCK_MONOTONIC, &t0);
    int rc = ::connect(j->io_fd, (struct sockaddr *)&j->addr, j->len);
    int e = rc == 0 ? 0 : errno;
    if (rc < 0 && (e == EINTR || e == EINPROGRESS || e == EALREADY)) {
        struct pollfd w;
        w.fd = j->io_fd;
        w.events = POLLOUT;
        w.revents = 0;
        bool done = false;
        for (int k = 0; k < 750; ++k) {  // ~75 s, matching console connect
            w.revents = 0;
            int pr = ::poll(&w, 1, 100);
            if (pr > 0) {
                done = true;
                break;
            }
            if (pr < 0 && errno != EINTR) break;
        }
        if (!done) {
            e = ETIMEDOUT;
        } else {
            int soerr = 0;
            socklen_t el = sizeof(soerr);
            if (::getsockopt(j->io_fd, SOL_SOCKET, SO_ERROR, &soerr, &el) != 0)
                e = errno;
            else if (soerr)
                e = soerr;
            else if (!(w.revents & POLLOUT))
                e = ETIMEDOUT;
            else
                e = 0;
        }
    }
    if (e == EISCONN) e = 0;
    int guest_err = e ? detail::errno_to_guest(e) : 0;

    pthread_mutex_lock(&g_net_fd_lock);
    if (net_fd_in_range(j->orig_fd) &&
        g_net_fds[j->orig_fd].connect_gen == j->gen) {
        g_net_fds[j->orig_fd].connect_state = 2;
        g_net_fds[j->orig_fd].connect_err = guest_err;
        pthread_cond_broadcast(&g_net_fd_cond);
    }
    pthread_mutex_unlock(&g_net_fd_lock);

    ::clock_gettime(CLOCK_MONOTONIC, &t1);
    long long ms = (long long)(t1.tv_sec - t0.tv_sec) * 1000 +
                   (long long)(t1.tv_nsec - t0.tv_nsec) / 1000000;
    static int s_bg_connect_told;
    int n = __atomic_fetch_add(&s_bg_connect_told, 1, __ATOMIC_RELAXED);
    if (guest_err || ms >= 100 || n < 16) {
        detail::logf("net: connect-bg fd=%d result=%d errno=%d elapsed_ms=%lld",
                     j->orig_fd, guest_err ? -1 : 0, guest_err, ms);
    }
    ::close(j->io_fd);
    free(j);
    return nullptr;
}

bool async_connect_try(int fd, const struct sockaddr_storage *sa,
                       socklen_t sl, int *out_rc, int *out_guest_err,
                       const char **out_method)
{
    pthread_mutex_lock(&g_net_fd_lock);
    if (!net_fd_in_range(fd) || !g_net_fds[fd].is_socket ||
        !g_net_fds[fd].nonblock) {
        pthread_mutex_unlock(&g_net_fd_lock);
        return false;
    }
    NetFdSlot &s = g_net_fds[fd];
    if (s.connect_state == 1) {
        pthread_mutex_unlock(&g_net_fd_lock);
        *out_rc = -1;
        *out_guest_err = AX_EALREADY;
        *out_method = "background-in-progress";
        return true;
    }
    if (s.connect_state == 2) {
        int e = s.connect_err;
        s.connect_state = 0;
        s.connect_err = 0;
        pthread_mutex_unlock(&g_net_fd_lock);
        *out_rc = -1;
        *out_guest_err = e ? e : AX_EISCONN;
        *out_method = "background-completed";
        return true;
    }
    int dupfd = ::dup(fd);
    if (dupfd < 0) {
        pthread_mutex_unlock(&g_net_fd_lock);
        return false;
    }
    ConnectJob *j = (ConnectJob *)calloc(1, sizeof(*j));
    if (!j) {
        pthread_mutex_unlock(&g_net_fd_lock);
        ::close(dupfd);
        return false;
    }
    j->orig_fd = fd;
    j->io_fd = dupfd;
    j->gen = ++s.connect_gen;
    j->addr = *sa;
    j->len = sl;
    s.connect_state = 1;
    s.connect_err = 0;
    unsigned gen = j->gen;
    pthread_mutex_unlock(&g_net_fd_lock);

    pthread_t t;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 64 << 10);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    int pe = pthread_create(&t, &at, connect_bg_thread, j);
    pthread_attr_destroy(&at);
    if (pe != 0) {
        ::close(dupfd);
        free(j);
        pthread_mutex_lock(&g_net_fd_lock);
        if (net_fd_in_range(fd) && g_net_fds[fd].connect_gen == gen) {
            g_net_fds[fd].connect_state = 0;
            g_net_fds[fd].connect_err = 0;
        }
        pthread_mutex_unlock(&g_net_fd_lock);
        return false;
    }
    *out_rc = -1;
    *out_guest_err = AX_EINPROGRESS;
    *out_method = "background";
    return true;
}

int async_connect_take_error(int fd, int *guest_err)
{
    if (!net_fd_in_range(fd)) return 0;
    pthread_mutex_lock(&g_net_fd_lock);
    NetFdSlot &s = g_net_fds[fd];
    int had = 0;
    if (s.connect_state == 2) {
        *guest_err = s.connect_err;
        s.connect_state = 0;
        s.connect_err = 0;
        had = 1;
    }
    pthread_mutex_unlock(&g_net_fd_lock);
    return had;
}

int async_connect_poll_state(int fd, int *guest_err)
{
    if (!net_fd_in_range(fd)) return 0;
    pthread_mutex_lock(&g_net_fd_lock);
    const NetFdSlot &s = g_net_fds[fd];
    int ready = 0;
    if (s.is_socket && s.connect_state == 2) {
        if (guest_err) *guest_err = s.connect_err;
        ready = 1;
    }
    pthread_mutex_unlock(&g_net_fd_lock);
    return ready;
}

bool async_connect_pending(int fd)
{
    if (!net_fd_in_range(fd)) return false;
    pthread_mutex_lock(&g_net_fd_lock);
    bool pending = g_net_fds[fd].is_socket &&
                   g_net_fds[fd].connect_state == 1;
    pthread_mutex_unlock(&g_net_fd_lock);
    return pending;
}

void async_connect_wait_pending(int fd, int timeout_ms)
{
    if (!net_fd_in_range(fd)) return;
    struct timespec ts;
    ::clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&g_net_fd_lock);
    while (g_net_fds[fd].is_socket && g_net_fds[fd].connect_state == 1) {
        if (pthread_cond_timedwait(&g_net_fd_cond, &g_net_fd_lock, &ts) != 0)
            break;
    }
    pthread_mutex_unlock(&g_net_fd_lock);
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
    int saved = *detail::guest_errno();
    bool want_nb = (type & AX_SOCK_NONBLOCK) != 0;
    int r = host_socket(domain, type, protocol);
    if (r < 0) {
        detail::capture_errno();
        int err = *detail::guest_errno();
        detail::logf("net: socket domain=%d type=%d proto=%d result=%d errno=%d",
                     domain, type, protocol, r, err);
        *detail::guest_errno() = err;
        return r;
    }
    nb_register_socket(r);
    if (want_nb) {
        const char *method = "none";
        int fallback = 0;
        if (nb_set_nonblock_fd(r, true, &method, &fallback) != 0) {
            int err = *detail::guest_errno();
            ::close(r);
            nb_forget_fd(r);
            detail::logf("net: socket domain=%d type=%d proto=%d result=-1 "
                         "errno=%d method=%s",
                         domain, type, protocol, err, method);
            *detail::guest_errno() = err;
            return -1;
        }
        detail::logf("net: socket domain=%d type=%d proto=%d result=%d errno=0 "
                     "method=%s fallback_errno=%d",
                     domain, type, protocol, r, method, fallback);
    } else {
        detail::logf("net: socket domain=%d type=%d proto=%d result=%d errno=0",
                     domain, type, protocol, r);
    }
    *detail::guest_errno() = saved;
    return r;
}

int axiom_socketpair(int domain, int type, int protocol, int sv[2])
{
    int saved = *detail::guest_errno();
    bool want_nb = (type & AX_SOCK_NONBLOCK) != 0;
    int r = ::socketpair(detail::socket_family_to_host(domain),
                         detail::socket_type_to_host(type), protocol, sv);
    if (r < 0) {
        detail::capture_errno();
        int err = *detail::guest_errno();
        detail::logf("net: socketpair domain=%d type=%d proto=%d result=%d "
                     "errno=%d fds=none",
                     domain, type, protocol, r, err);
        *detail::guest_errno() = err;
        return r;
    }
    nb_register_socket(sv[0]);
    nb_register_socket(sv[1]);
    const char *method0 = "none";
    const char *method1 = "none";
    int fallback0 = 0, fallback1 = 0;
    if (want_nb) {
        if (nb_set_nonblock_fd(sv[0], true, &method0, &fallback0) != 0 ||
            nb_set_nonblock_fd(sv[1], true, &method1, &fallback1) != 0) {
            int err = *detail::guest_errno();
            ::close(sv[0]);
            ::close(sv[1]);
            nb_forget_fd(sv[0]);
            nb_forget_fd(sv[1]);
            sv[0] = sv[1] = -1;
            detail::logf("net: socketpair domain=%d type=%d proto=%d result=-1 "
                         "errno=%d fds=none",
                         domain, type, protocol, err);
            *detail::guest_errno() = err;
            return -1;
        }
    }
    char fds[48];
    snprintf(fds, sizeof(fds), "%d,%d", sv[0], sv[1]);
    if (want_nb) {
        detail::logf("net: socketpair domain=%d type=%d proto=%d result=0 "
                     "errno=0 fds=%s method=%s/%s fallback_errno=%d/%d",
                     domain, type, protocol, fds, method0, method1,
                     fallback0, fallback1);
    } else {
        detail::logf("net: socketpair domain=%d type=%d proto=%d result=0 "
                     "errno=0 fds=%s",
                     domain, type, protocol, fds);
    }
    *detail::guest_errno() = saved;
    return r;
}

int axiom_bind(int fd, const struct sockaddr *addr, socklen_t len)
{
    char a[128];
    format_guest_addr(a, sizeof(a), addr, len);
    int saved = *detail::guest_errno();
    struct sockaddr_storage ss;
    socklen_t sl = 0;
    guest_to_host_addr(addr, len, &ss, &sl);
    int r = ::bind(fd, (struct sockaddr *)&ss, sl);
    if (r < 0) detail::capture_errno();
    int err = r < 0 ? *detail::guest_errno() : 0;
    detail::logf("net: bind fd=%d addr=%s result=%d errno=%d", fd, a, r, err);
    *detail::guest_errno() = r < 0 ? err : saved;
    return r;
}

int axiom_connect(int fd, const struct sockaddr *addr, socklen_t len)
{
    char a[128];
    format_guest_addr(a, sizeof(a), addr, len);
    int saved = *detail::guest_errno();
    struct sockaddr_storage ss;
    socklen_t sl = 0;
    guest_to_host_addr(addr, len, &ss, &sl);

    if (nb_is_nonblock(fd)) {
        int stype = 0;
        socklen_t tl = sizeof(stype);
        if (::getsockopt(fd, SOL_SOCKET, SO_TYPE, &stype, &tl) == 0 &&
            stype == SOCK_STREAM) {
            int out_rc = -1;
            int out_err = 0;
            const char *method = "background";
            if (async_connect_try(fd, &ss, sl, &out_rc, &out_err, &method)) {
                detail::logf("net: connect fd=%d addr=%s result=%d errno=%d "
                             "method=%s",
                             fd, a, out_rc, out_rc < 0 ? out_err : 0, method);
                *detail::guest_errno() = out_rc < 0 ? out_err : saved;
                return out_rc;
            }
        }
    }

    int r = ::connect(fd, (struct sockaddr *)&ss, sl);
    if (r < 0) detail::capture_errno();
    int err = r < 0 ? *detail::guest_errno() : 0;
    detail::logf("net: connect fd=%d addr=%s result=%d errno=%d method=sync",
                 fd, a, r, err);
    *detail::guest_errno() = r < 0 ? err : saved;
    return r;
}

int axiom_listen(int fd, int backlog)
{
    int saved = *detail::guest_errno();
    int r = ::listen(fd, backlog);
    if (r < 0) detail::capture_errno();
    int err = r < 0 ? *detail::guest_errno() : 0;
    detail::logf("net: listen fd=%d backlog=%d result=%d errno=%d",
                 fd, backlog, r, err);
    *detail::guest_errno() = r < 0 ? err : saved;
    return r;
}

int axiom_accept(int fd, struct sockaddr *addr, socklen_t *len)
{
    int saved = *detail::guest_errno();
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    int r = ::accept(fd, addr ? (struct sockaddr *)&ss : nullptr,
                     addr ? &sl : nullptr);
    if (r < 0) detail::capture_errno();
    int err = r < 0 ? *detail::guest_errno() : 0;
    if (r >= 0) nb_register_socket(r);
    if (r >= 0 && addr && len) host_to_guest_addr((struct sockaddr *)&ss, sl, addr, len);
    char a[128];
    if (r >= 0 && addr && len)
        format_guest_addr(a, sizeof(a), addr, *len);
    else
        snprintf(a, sizeof(a), "none");
    detail::logf("net: accept fd=%d result=%d errno=%d addr=%s", fd, r, err, a);
    *detail::guest_errno() = r < 0 ? err : saved;
    return r;
}

int axiom_accept4(int fd, struct sockaddr *addr, socklen_t *len, int flags)
{
    const int allowed = AX_SOCK_NONBLOCK | AX_SOCK_CLOEXEC;
    int saved = *detail::guest_errno();
    if (flags & ~allowed) {
        if (detail::log_once("accept4-flags"))
            detail::logf("accept4: unsupported guest flags 0x%x",
                         (unsigned)(flags & ~allowed));
        *detail::guest_errno() = AX_EINVAL;
        detail::logf("net: accept4 fd=%d flags=%d result=-1 errno=%d addr=none",
                     fd, flags, AX_EINVAL);
        *detail::guest_errno() = AX_EINVAL;
        return -1;
    }
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    // OpenOrbis's accept4 is an ENOSYS stub; accept and apply the guest
    // flags through fcntl so nonblocking/close-on-exec semantics survive.
    int r = ::accept(fd, addr ? (struct sockaddr *)&ss : nullptr,
                     addr ? &sl : nullptr);
    if (r < 0) {
        detail::capture_errno();
        int err = *detail::guest_errno();
        detail::logf("net: accept4 fd=%d flags=%d result=-1 errno=%d addr=none",
                     fd, flags, err);
        *detail::guest_errno() = err;
        return -1;
    }
    nb_register_socket(r);
    const char *method = "none";
    int fallback = 0;
    if (flags & AX_SOCK_NONBLOCK) {
        if (nb_set_nonblock_fd(r, true, &method, &fallback) != 0) {
            int err = *detail::guest_errno();
            ::close(r);
            nb_forget_fd(r);
            *detail::guest_errno() = err;
            detail::logf("net: accept4 fd=%d flags=%d result=-1 errno=%d "
                         "addr=none method=%s",
                         fd, flags, err, method);
            return -1;
        }
    }
    if (flags & AX_SOCK_CLOEXEC) {
        if (::fcntl(r, F_SETFD, FD_CLOEXEC) < 0) {
            int saved_host = errno;
            ::close(r);
            nb_forget_fd(r);
            int err = detail::errno_to_guest(saved_host);
            *detail::guest_errno() = err;
            detail::logf("net: accept4 fd=%d flags=%d result=-1 errno=%d addr=none",
                         fd, flags, err);
            *detail::guest_errno() = err;
            return -1;
        }
    }
    if (addr && len) host_to_guest_addr((struct sockaddr *)&ss, sl, addr, len);
    char a[128];
    if (addr && len)
        format_guest_addr(a, sizeof(a), addr, *len);
    else
        snprintf(a, sizeof(a), "none");
    if (flags & AX_SOCK_NONBLOCK) {
        detail::logf("net: accept4 fd=%d flags=%d result=%d errno=0 addr=%s "
                     "method=%s fallback_errno=%d",
                     fd, flags, r, a, method, fallback);
    } else {
        detail::logf("net: accept4 fd=%d flags=%d result=%d errno=0 addr=%s",
                     fd, flags, r, a);
    }
    *detail::guest_errno() = saved;
    return r;
}

int axiom_shutdown(int fd, int how)
{
    int saved = *detail::guest_errno();
    int r = ::shutdown(fd, how);
    if (r < 0) detail::capture_errno();
    int err = r < 0 ? *detail::guest_errno() : 0;
    detail::logf("net: shutdown fd=%d how=%d result=%d errno=%d",
                 fd, how, r, err);
    *detail::guest_errno() = r < 0 ? err : saved;
    return r;
}

int axiom_getsockname(int fd, struct sockaddr *addr, socklen_t *len)
{
    int saved = *detail::guest_errno();
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    int r = ::getsockname(fd, (struct sockaddr *)&ss, &sl);
    if (r < 0) detail::capture_errno();
    int err = r < 0 ? *detail::guest_errno() : 0;
    if (r >= 0) host_to_guest_addr((struct sockaddr *)&ss, sl, addr, len);
    char a[128];
    if (r >= 0 && addr && len)
        format_guest_addr(a, sizeof(a), addr, *len);
    else
        snprintf(a, sizeof(a), "none");
    detail::logf("net: getsockname fd=%d addr=%s result=%d errno=%d",
                 fd, a, r, err);
    *detail::guest_errno() = r < 0 ? err : saved;
    return r;
}

int axiom_getpeername(int fd, struct sockaddr *addr, socklen_t *len)
{
    int saved = *detail::guest_errno();
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    int r = ::getpeername(fd, (struct sockaddr *)&ss, &sl);
    if (r < 0) detail::capture_errno();
    int err = r < 0 ? *detail::guest_errno() : 0;
    if (r >= 0) host_to_guest_addr((struct sockaddr *)&ss, sl, addr, len);
    char a[128];
    if (r >= 0 && addr && len)
        format_guest_addr(a, sizeof(a), addr, *len);
    else
        snprintf(a, sizeof(a), "none");
    detail::logf("net: getpeername fd=%d addr=%s result=%d errno=%d",
                 fd, a, r, err);
    *detail::guest_errno() = r < 0 ? err : saved;
    return r;
}

void log_unmapped_sockopt(const char *fn, int level, int opt)
{
    char key[96];
    snprintf(key, sizeof(key), "sockopt:%s:%d:%d", fn, level, opt);
    if (detail::log_once(key))
        detail::logf("net: %s level=%d opt=%d stage=unsupported error=ENOPROTOOPT",
                     fn, level, opt);
}

int axiom_getsockopt(int fd, int level, int opt, void *val, socklen_t *len)
{
    int saved = *detail::guest_errno();
    socklen_t inlen = len ? *len : 0;
    int hl = detail::socket_level_to_host(level);
    int ho = detail::socket_optname_to_host(level, opt);
    if (ho < 0) {
        log_unmapped_sockopt("getsockopt", level, opt);
        *detail::guest_errno() = AX_ENOPROTOOPT;
        detail::logf("net: getsockopt fd=%d level=%d opt=%d len=%zu "
                     "result=-1 errno=%d",
                     fd, level, opt, (size_t)inlen, AX_ENOPROTOOPT);
        *detail::guest_errno() = AX_ENOPROTOOPT;
        return -1;
    }
    bool want_so_error = (level == AX_SOL_SOCKET && opt == AX_SO_ERROR &&
                          val && len && *len >= (socklen_t)sizeof(int));
    if (want_so_error) {
        int async_err = 0;
        if (async_connect_take_error(fd, &async_err)) {
            if (len) *len = sizeof(int);
            memcpy(val, &async_err, sizeof(async_err));
            detail::logf("net: getsockopt fd=%d level=%d opt=%d len=%zu "
                         "result=0 errno=0 so_error=%d method=background",
                         fd, level, opt, (size_t)inlen, async_err);
            *detail::guest_errno() = saved;
            return 0;
        }
    }
    int r = ::getsockopt(fd, hl, ho, val, len);
    if (r < 0) detail::capture_errno();
    int err = r < 0 ? *detail::guest_errno() : 0;
    int so_error = 0;
    if (r >= 0 && want_so_error) {
        int h_err = 0;
        memcpy(&h_err, val, sizeof(h_err));
        int guest_err = detail::errno_to_guest(h_err);
        memcpy(val, &guest_err, sizeof(guest_err));
        so_error = guest_err;
    }
    if (r >= 0 && want_so_error) {
        detail::logf("net: getsockopt fd=%d level=%d opt=%d len=%zu "
                     "result=%d errno=%d so_error=%d",
                     fd, level, opt, (size_t)inlen, r, err, so_error);
    } else {
        detail::logf("net: getsockopt fd=%d level=%d opt=%d len=%zu "
                     "result=%d errno=%d",
                     fd, level, opt, (size_t)inlen, r, err);
    }
    *detail::guest_errno() = r < 0 ? err : saved;
    return r;
}

int axiom_setsockopt(int fd, int level, int opt, const void *val, socklen_t len)
{
    int saved = *detail::guest_errno();
    int hl = detail::socket_level_to_host(level);
    int ho = detail::socket_optname_to_host(level, opt);
    if (ho < 0) {
        log_unmapped_sockopt("setsockopt", level, opt);
        *detail::guest_errno() = AX_ENOPROTOOPT;
        detail::logf("net: setsockopt fd=%d level=%d opt=%d len=%zu "
                     "result=-1 errno=%d",
                     fd, level, opt, (size_t)len, AX_ENOPROTOOPT);
        *detail::guest_errno() = AX_ENOPROTOOPT;
        return -1;
    }
    int r = ::setsockopt(fd, hl, ho, val, len);
    if (r < 0) detail::capture_errno();
    int err = r < 0 ? *detail::guest_errno() : 0;
    detail::logf("net: setsockopt fd=%d level=%d opt=%d len=%zu result=%d errno=%d",
                 fd, level, opt, (size_t)len, r, err);
    *detail::guest_errno() = r < 0 ? err : saved;
    return r;
}

ssize_t send_guest_impl(int fd, const void *buf, size_t n, int flags,
                        const struct sockaddr *addr, socklen_t len,
                        const char *op)
{
    int saved_ge = *detail::guest_errno();
    char a[128];
    format_guest_addr(a, sizeof(a), addr, len);
    struct sockaddr_storage ss;
    socklen_t sl = 0;
    if (addr) guest_to_host_addr(addr, len, &ss, &sl);
    int guest_flags = nb_effective_msg_flags(fd, flags);
    int hflags = detail::msg_flags_to_host(guest_flags);
    ssize_t r = ::sendto(fd, buf, n, hflags,
                         addr ? (struct sockaddr *)&ss : nullptr, sl);
    if (r < 0) detail::capture_errno();
    int err = r < 0 ? *detail::guest_errno() : 0;
    if (strcmp(op, "sendto") == 0) {
        detail::logf("net: sendto fd=%d len=%zu flags=%d addr=%s "
                     "result=%zd errno=%d hflags=0x%x",
                     fd, n, flags, a, r, err, hflags);
    } else {
        detail::logf("net: send fd=%d len=%zu flags=%d result=%zd "
                     "errno=%d hflags=0x%x",
                     fd, n, flags, r, err, hflags);
    }
    if (r > 0) tls_observe_fd(fd, 0, buf, (size_t)r);
    *detail::guest_errno() = r < 0 ? err : saved_ge;
    return r;
}

ssize_t recv_guest_impl(int fd, void *buf, size_t n, int flags,
                        struct sockaddr *addr, socklen_t *len,
                        const char *op)
{
    int saved = *detail::guest_errno();
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    int guest_flags = nb_effective_msg_flags(fd, flags);
    int hflags = detail::msg_flags_to_host(guest_flags);
    ssize_t r = ::recvfrom(fd, buf, n, hflags,
                          addr ? (struct sockaddr *)&ss : nullptr,
                          addr ? &sl : nullptr);
    if (r < 0) detail::capture_errno();
    int err = r < 0 ? *detail::guest_errno() : 0;
    if (r >= 0 && addr && len) host_to_guest_addr((struct sockaddr *)&ss, sl, addr, len);
    char a[128];
    if (r >= 0 && addr && len)
        format_guest_addr(a, sizeof(a), addr, *len);
    else
        snprintf(a, sizeof(a), "none");
    if (strcmp(op, "recvfrom") == 0) {
        detail::logf("net: recvfrom fd=%d len=%zu flags=%d addr=%s "
                     "result=%zd errno=%d hflags=0x%x",
                     fd, n, flags, a, r, err, hflags);
    } else {
        detail::logf("net: recv fd=%d len=%zu flags=%d result=%zd "
                     "errno=%d hflags=0x%x",
                     fd, n, flags, r, err, hflags);
    }
    if (r > 0) tls_observe_fd(fd, 1, buf, (size_t)r);
    *detail::guest_errno() = r < 0 ? err : saved;
    return r;
}

ssize_t axiom_sendto(int fd, const void *buf, size_t n, int flags,
                     const struct sockaddr *addr, socklen_t len)
{
    return send_guest_impl(fd, buf, n, flags, addr, len, "sendto");
}

ssize_t axiom_send(int fd, const void *buf, size_t n, int flags)
{
    return send_guest_impl(fd, buf, n, flags, nullptr, 0, "send");
}

ssize_t axiom_recvfrom(int fd, void *buf, size_t n, int flags,
                       struct sockaddr *addr, socklen_t *len)
{
    return recv_guest_impl(fd, buf, n, flags, addr, len, "recvfrom");
}

ssize_t axiom_recv(int fd, void *buf, size_t n, int flags)
{
    return recv_guest_impl(fd, buf, n, flags, nullptr, nullptr, "recv");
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
    g->msg_controllen = (size_t)h->msg_controllen;
    g->msg_flags = detail::msg_flags_to_guest(h->msg_flags);
}

ssize_t axiom_sendmsg(int fd, const GuestMsgHdr *g, int flags)
{
    int saved_ge = *detail::guest_errno();
    if (!g) {
        *detail::guest_errno() = AX_EFAULT;
        detail::logf("net: sendmsg fd=%d iovcnt=0 len=0 flags=%d ctrl=0 "
                     "result=-1 errno=%d",
                     fd, flags, AX_EFAULT);
        return -1;
    }
    size_t iovcnt = (size_t)g->msg_iovlen;
    size_t iovlen = iov_total_len(g->msg_iov, iovcnt);
    size_t ctrl = (size_t)g->msg_controllen;
    struct msghdr h;
    struct sockaddr_storage ss;
    socklen_t sl = 0;
    guest_msg_to_host(g, &h, &ss, &sl);
    void *kctrl = nullptr;
    if (g->msg_controllen) {
        if (!g->msg_control || g->msg_controllen > 0x7fffffff) {
            *detail::guest_errno() = AX_EINVAL;
            detail::logf("net: sendmsg fd=%d iovcnt=%zu len=%zu flags=%d "
                         "ctrl=%zu result=-1 errno=%d",
                         fd, iovcnt, iovlen, flags, ctrl, AX_EINVAL);
            return -1;
        }
#ifdef AXIOM_ORBIS
        size_t cap = (size_t)g->msg_controllen;
        kctrl = malloc(cap);
        if (!kctrl) {
            *detail::guest_errno() = AX_ENOMEM;
            detail::logf("net: sendmsg fd=%d iovcnt=%zu len=%zu flags=%d "
                         "ctrl=%zu result=-1 errno=%d",
                         fd, iovcnt, iovlen, flags, ctrl, AX_ENOMEM);
            return -1;
        }
        ssize_t conv = detail::guest_cmsgs_to_kernel(g->msg_control, cap,
                                                     kctrl, cap);
        if (conv < 0) {
            free(kctrl);
            if (detail::log_once("cmsg-send-unsupported"))
                detail::logf("net: sendmsg stage=cmsg error=unsupported");
            *detail::guest_errno() = AX_EINVAL;
            detail::logf("net: sendmsg fd=%d iovcnt=%zu len=%zu flags=%d "
                         "ctrl=%zu result=-1 errno=%d",
                         fd, iovcnt, iovlen, flags, ctrl, AX_EINVAL);
            return -1;
        }
        h.msg_control = kctrl;
        h.msg_controllen = (socklen_t)conv;
#endif
    }
    int guest_flags = detail::net_effective_msg_flags(fd, flags);
    int hflags = detail::msg_flags_to_host(guest_flags);
    ssize_t r = ::sendmsg(fd, &h, hflags);
    int saved = r < 0 ? errno : 0;
    free(kctrl);
    int err = r < 0 ? detail::errno_to_guest(saved) : 0;
    if (r < 0) *detail::guest_errno() = err;
    detail::logf("net: sendmsg fd=%d iovcnt=%zu len=%zu flags=%d ctrl=%zu "
                 "result=%zd errno=%d hflags=0x%x",
                 fd, iovcnt, iovlen, flags, ctrl, r, err, hflags);
    if (r > 0) tls_observe_iov_fd(fd, 0, g->msg_iov, iovcnt, (size_t)r);
    *detail::guest_errno() = r < 0 ? err : saved_ge;
    return r;
}

ssize_t axiom_recvmsg(int fd, GuestMsgHdr *g, int flags)
{
    int saved_ge = *detail::guest_errno();
    if (!g) {
        *detail::guest_errno() = AX_EFAULT;
        detail::logf("net: recvmsg fd=%d iovcnt=0 len=0 flags=%d ctrl=0 "
                     "result=-1 errno=%d",
                     fd, flags, AX_EFAULT);
        return -1;
    }
    size_t iovcnt = (size_t)g->msg_iovlen;
    size_t iovlen = iov_total_len(g->msg_iov, iovcnt);
    size_t ctrl = (size_t)g->msg_controllen;
    struct msghdr h;
    struct sockaddr_storage ss;
    socklen_t sl = 0;
    guest_msg_to_host(g, &h, &ss, &sl);
    void *kctrl = nullptr;
#ifdef AXIOM_ORBIS
    size_t gcap = 0;
    void *gbuf = nullptr;
#endif
    if (g->msg_controllen) {
        if (!g->msg_control || g->msg_controllen > 0x7fffffff) {
            *detail::guest_errno() = AX_EINVAL;
            detail::logf("net: recvmsg fd=%d iovcnt=%zu len=%zu flags=%d "
                         "ctrl=%zu result=-1 errno=%d",
                         fd, iovcnt, iovlen, flags, ctrl, AX_EINVAL);
            return -1;
        }
#ifdef AXIOM_ORBIS
        gbuf = g->msg_control;
        gcap = (size_t)g->msg_controllen;
        kctrl = malloc(gcap);
        if (!kctrl) {
            *detail::guest_errno() = AX_ENOMEM;
            detail::logf("net: recvmsg fd=%d iovcnt=%zu len=%zu flags=%d "
                         "ctrl=%zu result=-1 errno=%d",
                         fd, iovcnt, iovlen, flags, ctrl, AX_ENOMEM);
            return -1;
        }
        memset(kctrl, 0, gcap);
        h.msg_control = kctrl;
        h.msg_controllen = (socklen_t)gcap;
#endif
    }
    int guest_flags = detail::net_effective_msg_flags(fd, flags);
    int hflags = detail::msg_flags_to_host(guest_flags);
    ssize_t r = ::recvmsg(fd, &h, hflags);
    int saved = r < 0 ? errno : 0;
    if (r < 0) {
        free(kctrl);
        int err = detail::errno_to_guest(saved);
        *detail::guest_errno() = err;
        detail::logf("net: recvmsg fd=%d iovcnt=%zu len=%zu flags=%d ctrl=%zu "
                     "result=%zd errno=%d hflags=0x%x",
                     fd, iovcnt, iovlen, flags, ctrl, r, err, hflags);
        *detail::guest_errno() = err;
        return r;
    }
    host_msg_to_guest(&h, g);
#ifdef AXIOM_ORBIS
    if (gbuf && gcap) {
        bool truncated = false;
        ssize_t conv = detail::kernel_cmsgs_to_guest(
            kctrl, (size_t)h.msg_controllen, gbuf, gcap, &truncated);
        if (conv < 0) {
            g->msg_controllen = 0;
            g->msg_flags |= AX_MSG_CTRUNC;
            if (detail::log_once("cmsg-recv-malformed"))
                detail::logf("net: recvmsg stage=cmsg error=malformed");
        } else {
            g->msg_controllen = (size_t)conv;
            if (truncated) g->msg_flags |= AX_MSG_CTRUNC;
            if (flags & AX_MSG_CMSG_CLOEXEC) {
                // FreeBSD has no MSG_CMSG_CLOEXEC; apply FD_CLOEXEC to each
                // received SCM_RIGHTS descriptor ourselves.
                size_t off = 0;
                while (off + sizeof(GuestCmsgHdr) <= (size_t)conv) {
                    GuestCmsgHdr gh;
                    memcpy(&gh, (char *)gbuf + off, sizeof(gh));
                    if (gh.cmsg_len < 16 || gh.cmsg_len > (size_t)conv - off)
                        break;
                    if (gh.cmsg_level == AX_SOL_SOCKET &&
                        gh.cmsg_type == kGuestScmRights) {
                        size_t nfd = (gh.cmsg_len - 16) / sizeof(int);
                        for (size_t i = 0; i < nfd; ++i) {
                            int rfd = -1;
                            memcpy(&rfd, (char *)gbuf + off + 16 + i * sizeof(int),
                                   sizeof(rfd));
                            if (rfd >= 0 && ::fcntl(rfd, F_SETFD, FD_CLOEXEC) < 0) {
                                if (detail::log_once("cmsg-cloexec"))
                                    detail::logf("net: recvmsg stage=cmsg "
                                                 "error=cloexec");
                            }
                        }
                    }
                    off += cmsg_align8((size_t)gh.cmsg_len);
                }
            }
        }
    }
#endif
    free(kctrl);
    detail::logf("net: recvmsg fd=%d iovcnt=%zu len=%zu flags=%d ctrl=%zu "
                 "result=%zd errno=0 hflags=0x%x",
                 fd, iovcnt, iovlen, flags, ctrl, r, hflags);
    if (r > 0) tls_observe_iov_fd(fd, 1, g->msg_iov, iovcnt, (size_t)r);
    *detail::guest_errno() = saved_ge;
    return r;
}

int sendmmsg_guest(int fd, GuestMmMsgHdr *vec, unsigned vlen, unsigned flags)
{
    if (vlen == 0) return 0;
    if (!vec) {
        *detail::guest_errno() = AX_EFAULT;
        return -1;
    }
    if (vlen > 1024) vlen = 1024;
    unsigned sent = 0;
    for (; sent < vlen; ++sent) {
        ssize_t r = axiom_sendmsg(fd, &vec[sent].msg_hdr, (int)flags);
        if (r < 0) {
            if (sent > 0) return (int)sent;
            return -1;
        }
        vec[sent].msg_len = (unsigned)r;
    }
    return (int)sent;
}

int axiom_sendmmsg(int fd, GuestMmMsgHdr *vec, unsigned vlen, unsigned flags)
{
    int saved_ge = *detail::guest_errno();
    int r = sendmmsg_guest(fd, vec, vlen, flags);
    int err = r < 0 ? *detail::guest_errno() : 0;
    detail::logf("net: sendmmsg fd=%d vlen=%u flags=%u result=%d errno=%d",
                 fd, vlen, flags, r, err);
    *detail::guest_errno() = r < 0 ? err : saved_ge;
    return r;
}

int recvmmsg_guest(int fd, GuestMmMsgHdr *vec, unsigned vlen, unsigned flags,
                   struct timespec *timeout)
{
    if (vlen == 0) return 0;
    if (!vec) {
        *detail::guest_errno() = AX_EFAULT;
        return -1;
    }
    if (vlen > 1024) vlen = 1024;

    bool wait_for_one = (flags & AX_MSG_WAITFORONE) != 0;
    int base_flags = detail::net_effective_msg_flags(
        fd, (int)(flags & ~(unsigned)AX_MSG_WAITFORONE));
    uint64_t deadline_ms = 0;
    bool have_deadline = false;
    if (timeout) {
        if (timeout->tv_sec < 0 || timeout->tv_nsec < 0 ||
            timeout->tv_nsec >= 1000000000L) {
            *detail::guest_errno() = AX_EINVAL;
            return -1;
        }
        uint64_t ms = (uint64_t)timeout->tv_sec * 1000u +
                      ((uint64_t)timeout->tv_nsec + 999999u) / 1000000u;
        deadline_ms = monotonic_ms() + ms;
        have_deadline = (base_flags & AX_MSG_DONTWAIT) == 0;
    }

    int received = 0;
    for (unsigned i = 0; i < vlen; ++i) {
        int this_flags = base_flags;
        if (wait_for_one && received > 0) this_flags |= AX_MSG_DONTWAIT;
        if (have_deadline) {
            uint64_t now = monotonic_ms();
            int wait_ms = 0;
            if (now < deadline_ms) wait_ms = (int)(deadline_ms - now);
            else if (received > 0) return received;
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            int pr = ::poll(&pfd, 1, wait_ms);
            if (pr < 0) {
                if (errno == EINTR) {
                    if (received > 0) return received;
                    detail::capture_errno();
                    return -1;
                }
                if (received > 0) return received;
                detail::capture_errno();
                return -1;
            }
            if (pr == 0) {
                if (received > 0) return received;
                *detail::guest_errno() = AX_EAGAIN;
                return -1;
            }
            this_flags |= AX_MSG_DONTWAIT;
        }
        ssize_t r = axiom_recvmsg(fd, &vec[i].msg_hdr, this_flags);
        if (r < 0) {
            if (received > 0) return received;
            return -1;
        }
        vec[i].msg_len = (unsigned)r;
        ++received;
    }
    return received;
}

int axiom_recvmmsg(int fd, GuestMmMsgHdr *vec, unsigned vlen, unsigned flags,
                   struct timespec *timeout)
{
    int saved_ge = *detail::guest_errno();
    int r = recvmmsg_guest(fd, vec, vlen, flags, timeout);
    int err = r < 0 ? *detail::guest_errno() : 0;
    detail::logf("net: recvmmsg fd=%d vlen=%u flags=%u result=%d errno=%d",
                 fd, vlen, flags, r, err);
    *detail::guest_errno() = r < 0 ? err : saved_ge;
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
    int saved_ge = *detail::guest_errno();
    char safe_name[kLogNameMax + 1];
    sanitize_log_text(safe_name, sizeof(safe_name), name, kLogNameMax);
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
                if (err == 0) {
                    detail::logf("dns: %s stage=cache address=%u.%u.%u.%u "
                                 "result=0 errno=0",
                                 safe_name, addr & 0xff, (addr >> 8) & 0xff,
                                 (addr >> 16) & 0xff, (addr >> 24) & 0xff);
                    if (address) *address = addr;
                } else {
                    detail::logf("dns: %s stage=cache error=%s(%d) "
                                 "result=%d errno=0",
                                 safe_name, eai_name(err), err, err);
                }
                *detail::guest_errno() = saved_ge;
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
        detail::logf("dns: %s stage=%s address=%u.%u.%u.%u result=0 errno=0",
                     safe_name, stage, addr & 0xff, (addr >> 8) & 0xff,
                     (addr >> 16) & 0xff, (addr >> 24) & 0xff);
    } else {
        char native[40];
        native[0] = '\0';
        if (g_dns_native_error)
            snprintf(native, sizeof(native), " native=0x%08x",
                     g_dns_native_error);
        detail::logf("dns: %s stage=%s error=%s(%d) result=%d errno=0%s",
                     safe_name, stage, eai_name(err), err, err, native);
    }
    *detail::guest_errno() = saved_ge;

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

int getaddrinfo_guest(const char *node, const char *service,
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

int axiom_getaddrinfo(const char *node, const char *service,
                      const bionic::AddrInfo *ghints, bionic::AddrInfo **res)
{
    int saved_ge = *detail::guest_errno();
    char node_s[kLogNameMax + 1];
    char service_s[kLogServiceMax + 1];
    sanitize_log_text(node_s, sizeof(node_s), node, kLogNameMax);
    sanitize_log_text(service_s, sizeof(service_s), service, kLogServiceMax);
    int r = getaddrinfo_guest(node, service, ghints, res);
    int err = r == 0 ? 0 : *detail::guest_errno();
    detail::logf("net: getaddrinfo node=%s service=%s result=%d errno=%d",
                 node_s, service_s, r, err);
    *detail::guest_errno() = saved_ge;
    return r;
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

int getnameinfo_guest(const struct sockaddr *addr, socklen_t len, char *host,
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

int axiom_getnameinfo(const struct sockaddr *addr, socklen_t len, char *host,
                      socklen_t hostlen, char *serv, socklen_t servlen, int flags)
{
    int saved_ge = *detail::guest_errno();
    char a[128];
    format_guest_addr(a, sizeof(a), addr, len);
    int r = getnameinfo_guest(addr, len, host, hostlen, serv, servlen, flags);
    int err = r == 0 ? 0 : *detail::guest_errno();
    detail::logf("net: getnameinfo addr=%s flags=%d result=%d errno=%d",
                 a, flags, r, err);
    *detail::guest_errno() = saved_ge;
    return r;
}

struct hostent *gethostbyname_guest(const char *name)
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

struct hostent *axiom_gethostbyname(const char *name)
{
    int saved_ge = *detail::guest_errno();
    char name_s[kLogNameMax + 1];
    sanitize_log_text(name_s, sizeof(name_s), name, kLogNameMax);
    struct hostent *h = gethostbyname_guest(name);
    int result = h ? 0 : -1;
    int err = h ? 0 : *detail::guest_errno();
    detail::logf("net: gethostbyname name=%s result=%d errno=%d",
                 name_s, result, err);
    *detail::guest_errno() = h ? saved_ge : err;
    return h;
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
    AXIOM_SHIM("send", axiom_send),
    AXIOM_SHIM("recv", axiom_recv),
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
void net_register_socket(int fd) { nb_register_socket(fd); }
void net_forget_fd(int fd) { nb_forget_fd(fd); }
void net_tls_observe_out(int fd, const void *buf, size_t n)
{
    tls_observe_fd(fd, 0, buf, n);
}
void net_tls_observe_in(int fd, const void *buf, size_t n)
{
    tls_observe_fd(fd, 1, buf, n);
}
bool net_is_socket(int fd) { return nb_is_socket(fd); }
bool net_is_nonblock(int fd) { return nb_is_nonblock(fd); }
void net_note_nonblock(int fd, bool on) { nb_note_nonblock(fd, on); }
int net_effective_msg_flags(int fd, int guest_flags)
{
    return nb_effective_msg_flags(fd, guest_flags);
}
int net_set_nonblock_fd(int fd, bool on, const char **method,
                        int *fallback_guest_errno)
{
    return nb_set_nonblock_fd(fd, on, method, fallback_guest_errno);
}
int net_async_connect_poll_state(int fd, int *guest_error)
{
    return async_connect_poll_state(fd, guest_error);
}
bool net_async_connect_pending(int fd)
{
    return async_connect_pending(fd);
}
void net_async_connect_wait_pending(int fd, int timeout_ms)
{
    async_connect_wait_pending(fd, timeout_ms);
}

ssize_t sendto_guest(int fd, const void *buf, size_t n, int flags,
                     const struct sockaddr *addr, socklen_t len)
{
    return send_guest_impl(fd, buf, n, flags, addr, len, "sendto");
}

ssize_t guest_cmsgs_to_kernel(const void *src, size_t srclen,
                              void *dst, size_t dstcap)
{
    if (srclen == 0) return 0;
    if (!src || !dst || dstcap < srclen) return -1;
    memcpy(dst, src, srclen);
    size_t off = 0;
    while (off + sizeof(GuestCmsgHdr) <= srclen) {
        GuestCmsgHdr gh;
        memcpy(&gh, (const char *)src + off, sizeof(gh));
        if (gh.cmsg_len < 16 || gh.cmsg_len > srclen - off) return -1;
        int kl = 0, kt = 0;
        if (!cmsg_to_kernel(gh.cmsg_level, gh.cmsg_type, &kl, &kt)) {
            char key[96];
            snprintf(key, sizeof(key), "cmsg-send-unsupported:%d:%d",
                     gh.cmsg_level, gh.cmsg_type);
            if (log_once(key))
                logf("net: sendmsg stage=cmsg level=%d type=%d error=unsupported",
                     gh.cmsg_level, gh.cmsg_type);
            return -1;
        }
        if (gh.cmsg_len > UINT32_MAX) return -1;
        KernelCmsgHdr kh;
        kh.cmsg_len = (uint32_t)gh.cmsg_len;
        kh.cmsg_level = kl;
        kh.cmsg_type = kt;
        kh.pad = 0;
        memcpy((char *)dst + off, &kh, sizeof(kh));
        size_t space = cmsg_align8((size_t)gh.cmsg_len);
        if (space < gh.cmsg_len) return -1;
        if (off + space >= srclen) break;
        off += space;
    }
    return (ssize_t)srclen;
}

ssize_t kernel_cmsgs_to_guest(const void *src, size_t srclen,
                              void *dst, size_t dstcap, bool *truncated)
{
    if (truncated) *truncated = false;
    if (srclen == 0) return 0;
    if (!src || !dst) return -1;
    size_t off = 0, out = 0;
    bool trunc = false;
    while (off + sizeof(KernelCmsgHdr) <= srclen) {
        KernelCmsgHdr kh;
        memcpy(&kh, (const char *)src + off, sizeof(kh));
        size_t klen = kh.cmsg_len;
        if (klen < 16 || klen > srclen - off) {
            trunc = true;
            break;
        }
        size_t payload = klen - 16;
        int gl = 0, gt = 0;
        if (!cmsg_to_guest(kh.cmsg_level, kh.cmsg_type, &gl, &gt)) {
            char key[96];
            snprintf(key, sizeof(key), "cmsg-recv-unsupported:%d:%d",
                     kh.cmsg_level, kh.cmsg_type);
            if (log_once(key))
                logf("net: recvmsg stage=cmsg level=%d type=%d error=unsupported",
                     kh.cmsg_level, kh.cmsg_type);
            trunc = true;
            size_t step = cmsg_align8(klen);
            if (step < klen || step > srclen - off) break;
            off += step;
            continue;
        }
        size_t space = cmsg_align8(klen);
        if (space < klen) {
            trunc = true;
            break;
        }
        if (out + klen <= dstcap) {
            GuestCmsgHdr gh;
            gh.cmsg_len = klen;
            gh.cmsg_level = gl;
            gh.cmsg_type = gt;
            memcpy((char *)dst + out, &gh, sizeof(gh));
            if (payload)
                memcpy((char *)dst + out + 16,
                       (const char *)src + off + 16, payload);
            size_t adv = klen;
            if (out + space <= dstcap) {
                for (size_t i = 16 + payload; i < space; ++i)
                    ((char *)dst)[out + i] = 0;
                adv = space;
            }
            out += adv;
        } else if (out + 16 <= dstcap) {
            size_t avail = dstcap - (out + 16);
            size_t copyp = payload < avail ? payload : avail;
            GuestCmsgHdr gh;
            gh.cmsg_len = 16 + copyp;
            gh.cmsg_level = gl;
            gh.cmsg_type = gt;
            memcpy((char *)dst + out, &gh, sizeof(gh));
            if (copyp)
                memcpy((char *)dst + out + 16,
                       (const char *)src + off + 16, copyp);
            out += 16 + copyp;
            trunc = true;
            break;
        } else {
            trunc = true;
            break;
        }
        if (off + space >= srclen) break;
        off += space;
    }
    if (truncated) *truncated = trunc;
    return (ssize_t)out;
}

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
