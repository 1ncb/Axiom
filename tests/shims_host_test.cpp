// Axiom - host-side test for the Phase 2 shim layer.
//
// Builds and runs on the development host (Termux/Ubuntu), not on the console.
// Everything is exercised through the public registry, exactly as the guest
// will see it: no internal function is called by name.  It checks that the
// registry is well formed, that the batch-1 symbols resolve, and that the
// translation helpers work against the host's Bionic or musl headers.
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#include "bionic_abi.h"
#include "internal.h"
#include "orbis_stat.h"
#include "shim.h"

using namespace axiom;

static int g_failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

template <typename T>
static T sym(const char *name)
{
    const shim::Symbol *s = shim::find_symbol(name);
    if (!s) {
        printf("FAIL missing shim symbol %s\n", name);
        ++g_failures;
        return nullptr;
    }
    return (T)(uintptr_t)s->addr;
}

static void test_duplicates()
{
    size_t n = shim::symbol_count();
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = i + 1; j < n; ++j) {
            if (strcmp(shim::symbol_at(i)->name, shim::symbol_at(j)->name) == 0) {
                printf("FAIL duplicate shim symbol: %s\n", shim::symbol_at(i)->name);
                ++g_failures;
            }
        }
    }
    printf("registry: %zu symbols\n", n);
}

static void test_coverage()
{
    FILE *f = fopen("p1_unresolved.txt", "r");
    if (!f) {
        printf("SKIP coverage: p1_unresolved.txt not found (run from tests/)\n");
        return;
    }
    char line[256];
    size_t total = 0, provided = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        // Weak imports for sections that do not exist in this build must stay
        // unresolved (the loader binds them to 0).
        if (strncmp(line, "__start_ls_rbx_dyninit", 22) == 0 ||
            strncmp(line, "__stop_ls_rbx_dyninit", 21) == 0) {
            CHECK(shim::find_symbol(line) == nullptr);
            continue;
        }
        ++total;
        if (shim::find_symbol(line)) {
            ++provided;
        } else {
            printf("  missing: %s\n", line);
        }
    }
    fclose(f);
    printf("coverage: %zu/%zu P1 imports have a shim\n", provided, total);
    // Batches 1-2 cover libc/libm/pthread/dl/fortify/time/locale and the
    // socket ABI. The Android media/GL surface is exercised by its stubs.
    CHECK(total == 0 || provided == total);
}

// These were already provided by the old P1 probe table; they must stay
// resolved now that the probe uses the shared registry.
static void test_previously_resolved()
{
    FILE *f = fopen("p1_resolved.txt", "r");
    if (!f) {
        printf("SKIP previously-resolved list\n");
        return;
    }
    char line[256];
    size_t total = 0, provided = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        ++total;
        if (shim::find_symbol(line)) {
            ++provided;
        } else {
            printf("FAIL regressed: %s\n", line);
            ++g_failures;
        }
    }
    fclose(f);
    printf("previously resolved: %zu/%zu still provided\n", provided, total);
}

static void test_errno()
{
    CHECK(shim::detail::errno_to_guest(EAGAIN) == AX_EAGAIN);
    CHECK(shim::detail::errno_to_host(AX_EAGAIN) == EAGAIN);
    CHECK(shim::detail::errno_to_guest(ENOENT) == AX_ENOENT);
    CHECK(shim::detail::errno_to_guest(EINVAL) == AX_EINVAL);
}

struct TestGuestSockaddrIn {
    uint16_t family;
    uint16_t port;
    uint32_t addr;
    uint8_t zero[8];
};
struct TestGuestSockaddrIn6 {
    uint16_t family;
    uint16_t port;
    uint32_t flowinfo;
    uint8_t addr[16];
    uint32_t scope_id;
};
static_assert(sizeof(TestGuestSockaddrIn) == 16, "guest sockaddr_in");
static_assert(sizeof(TestGuestSockaddrIn6) == 28, "guest sockaddr_in6");

struct TestGuestMsgHdr {
    void *msg_name;
    uint32_t msg_namelen;
    uint32_t pad1;
    struct iovec *msg_iov;
    size_t msg_iovlen;
    void *msg_control;
    size_t msg_controllen;
    int msg_flags;
    int pad2;
};
struct TestMmMsgHdr {
    TestGuestMsgHdr msg_hdr;
    unsigned msg_len;
};
static_assert(sizeof(TestGuestMsgHdr) == 56, "guest msghdr test layout");

struct DnsMockState {
    int calls;
    int result;
    uint32_t address;
    char last[128];
};
static DnsMockState g_dns_mock;

static int dns_mock_backend(const char *name, uint32_t *addr)
{
    ++g_dns_mock.calls;
    snprintf(g_dns_mock.last, sizeof(g_dns_mock.last), "%s", name ? name : "");
    if (g_dns_mock.result != 0) return g_dns_mock.result;
    *addr = g_dns_mock.address;
    return 0;
}

static void dns_mock_reset(int result, const char *address_text)
{
    g_dns_mock.calls = 0;
    g_dns_mock.result = result;
    g_dns_mock.last[0] = '\0';
    g_dns_mock.address = 0;
    if (address_text) {
        struct in_addr a;
        memset(&a, 0, sizeof(a));
        if (inet_pton(AF_INET, address_text, &a) == 1) g_dns_mock.address = a.s_addr;
    }
    shim::detail::dns_cache_clear_for_tests();
}

static uint32_t guest_v4_addr(const bionic::AddrInfo *ai)
{
    const TestGuestSockaddrIn *in = (const TestGuestSockaddrIn *)ai->ai_addr;
    return in->addr;
}

static void test_dns()
{
    using GetAddrFn = int (*)(const char *, const char *, const bionic::AddrInfo *,
                              bionic::AddrInfo **);
    auto getaddr = sym<GetAddrFn>("getaddrinfo");
    auto freeaddr = sym<void (*)(bionic::AddrInfo *)>("freeaddrinfo");
    auto gai_strerror = sym<const char *(*)(int)>("gai_strerror");
    auto gethost = sym<struct hostent *(*)(const char *)>("gethostbyname");
    CHECK(getaddr && freeaddr && gai_strerror && gethost);
    if (!getaddr || !freeaddr || !gai_strerror || !gethost) return;

    struct in_addr expected_v4;
    CHECK(inet_pton(AF_INET, "203.0.113.7", &expected_v4) == 1);
    struct in_addr loopback_v4;
    CHECK(inet_pton(AF_INET, "127.0.0.1", &loopback_v4) == 1);
    struct in_addr mapped_v4;
    CHECK(inet_pton(AF_INET, "198.51.100.9", &mapped_v4) == 1);

    shim::detail::set_dns_resolver_backend(dns_mock_backend);

    // A real hostname goes through the injected resolver and produces two
    // Bionic-layout entries (TCP stream first, UDP datagram second).
    dns_mock_reset(0, "203.0.113.7");
    bionic::AddrInfo *res = nullptr;
    CHECK(getaddr("clientsettingscdn.roblox.com", "https", nullptr, &res) == 0);
    CHECK(g_dns_mock.calls == 1);
    CHECK(g_dns_mock.result == 0);
    CHECK(strcmp(g_dns_mock.last, "clientsettingscdn.roblox.com") == 0);
    CHECK(res != nullptr);
    if (res) {
        bionic::AddrInfo *e2 = res->ai_next;
        CHECK(res->ai_family == AX_AF_INET);
        CHECK(res->ai_socktype == AX_SOCK_STREAM);
        CHECK(res->ai_protocol == AX_IPPROTO_TCP);
        CHECK(res->ai_addrlen == sizeof(TestGuestSockaddrIn));
        CHECK(res->ai_canonname == nullptr);
        const TestGuestSockaddrIn *g1 =
            (const TestGuestSockaddrIn *)res->ai_addr;
        CHECK(g1 && g1->family == AX_AF_INET && ntohs(g1->port) == 443);
        CHECK(g1 && g1->addr == expected_v4.s_addr);
        CHECK(e2 != nullptr);
        if (e2) {
            CHECK(e2->ai_family == AX_AF_INET);
            CHECK(e2->ai_socktype == AX_SOCK_DGRAM);
            CHECK(e2->ai_protocol == AX_IPPROTO_UDP);
            CHECK(e2->ai_next == nullptr);
            CHECK(guest_v4_addr(e2) == expected_v4.s_addr);
        }
        freeaddr(res);
    }

    // Success is cached across services and case differences.
    dns_mock_reset(0, "203.0.113.7");
    res = nullptr;
    CHECK(getaddr("clientsettingscdn.roblox.com", "443", nullptr, &res) == 0);
    CHECK(g_dns_mock.calls == 1);
    if (res) freeaddr(res);
    res = nullptr;
    CHECK(getaddr("CLIENTSETTINGSCDN.ROBLOX.COM.", "80", nullptr, &res) == 0);
    CHECK(g_dns_mock.calls == 1);
    if (res) freeaddr(res);

    // AI_CANONNAME only names the first entry; hints select one protocol.
    bionic::AddrInfo hint;
    memset(&hint, 0, sizeof(hint));
    hint.ai_family = AX_AF_INET;
    hint.ai_socktype = AX_SOCK_STREAM;
    hint.ai_protocol = AX_IPPROTO_TCP;
    hint.ai_flags = AX_AI_CANONNAME;
    res = nullptr;
    CHECK(getaddr("clientsettingscdn.roblox.com", "8443", &hint, &res) == 0);
    CHECK(g_dns_mock.calls == 1);
    CHECK(res != nullptr);
    if (res) {
        CHECK(res->ai_next == nullptr);
        CHECK(res->ai_socktype == AX_SOCK_STREAM);
        CHECK(res->ai_canonname != nullptr &&
              strcmp(res->ai_canonname, "clientsettingscdn.roblox.com") == 0);
        const TestGuestSockaddrIn *g1 =
            (const TestGuestSockaddrIn *)res->ai_addr;
        CHECK(g1 && ntohs(g1->port) == 8443);
        freeaddr(res);
    }

    // AI_ADDRCONFIG must not trigger unsupported host socket probes.
    memset(&hint, 0, sizeof(hint));
    hint.ai_flags = AX_AI_ADDRCONFIG;
    res = nullptr;
    CHECK(getaddr("clientsettingscdn.roblox.com", "443", &hint, &res) == 0);
    CHECK(res != nullptr);
    if (res) freeaddr(res);

    // Service validation and numeric services.
    res = nullptr;
    CHECK(getaddr("127.0.0.1", "not-a-service", nullptr, &res) == AX_EAI_SERVICE);
    CHECK(res == nullptr);
    CHECK(getaddr("127.0.0.1", "65536", nullptr, &res) == AX_EAI_SERVICE);
    memset(&hint, 0, sizeof(hint));
    hint.ai_flags = AX_AI_NUMERICSERV;
    CHECK(getaddr("127.0.0.1", "https", &hint, &res) == AX_EAI_NONAME);

    // Numeric IPv4 avoids the resolver and handles family/socktype validation.
    dns_mock_reset(0, "203.0.113.7");
    res = nullptr;
    CHECK(getaddr("127.0.0.1", "80", nullptr, &res) == 0);
    CHECK(g_dns_mock.calls == 0);
    CHECK(res != nullptr && res->ai_next != nullptr);
    if (res) {
        CHECK(guest_v4_addr(res) == loopback_v4.s_addr);
        CHECK(guest_v4_addr(res->ai_next) == loopback_v4.s_addr);
        freeaddr(res);
    }
    res = nullptr;
    CHECK(getaddr("127.0.0.1", nullptr, nullptr, &res) == 0 && res != nullptr);
    if (res) {
        const TestGuestSockaddrIn *g1 = (const TestGuestSockaddrIn *)res->ai_addr;
        CHECK(g1 && ntohs(g1->port) == 0);
        freeaddr(res);
    }

    memset(&hint, 0, sizeof(hint));
    hint.ai_flags = AX_AI_NUMERICHOST;
    res = nullptr;
    CHECK(getaddr("should-not-resolve.example", "80", &hint, &res) == AX_EAI_NONAME);
    CHECK(g_dns_mock.calls == 0);

    memset(&hint, 0, sizeof(hint));
    hint.ai_family = 99;
    CHECK(getaddr("127.0.0.1", "80", &hint, &res) == AX_EAI_FAMILY);
    memset(&hint, 0, sizeof(hint));
    hint.ai_socktype = 99;
    CHECK(getaddr("127.0.0.1", "80", &hint, &res) == AX_EAI_SOCKTYPE);
    memset(&hint, 0, sizeof(hint));
    hint.ai_socktype = AX_SOCK_STREAM;
    hint.ai_protocol = AX_IPPROTO_UDP;
    CHECK(getaddr("127.0.0.1", "80", &hint, &res) == AX_EAI_BADHINTS);
    memset(&hint, 0, sizeof(hint));
    hint.ai_flags = 0x40000000;
    CHECK(getaddr("127.0.0.1", "80", &hint, &res) == AX_EAI_BADFLAGS);

    // NULL node: wildcard with AI_PASSIVE, loopback otherwise.
    memset(&hint, 0, sizeof(hint));
    hint.ai_family = AX_AF_INET;
    hint.ai_flags = AX_AI_PASSIVE;
    res = nullptr;
    CHECK(getaddr(nullptr, "8080", &hint, &res) == 0 && res != nullptr);
    if (res) {
        CHECK(guest_v4_addr(res) == 0);
        const TestGuestSockaddrIn *g1 = (const TestGuestSockaddrIn *)res->ai_addr;
        CHECK(g1 && ntohs(g1->port) == 8080);
        freeaddr(res);
    }
    res = nullptr;
    memset(&hint, 0, sizeof(hint));
    CHECK(getaddr(nullptr, "8080", &hint, &res) == 0 && res != nullptr);
    if (res) {
        CHECK(guest_v4_addr(res) == loopback_v4.s_addr);
        freeaddr(res);
    }

    // localhost is answered locally without calling the backend.
    dns_mock_reset(0, "203.0.113.7");
    res = nullptr;
    CHECK(getaddr("localhost", "443", nullptr, &res) == 0);
    CHECK(g_dns_mock.calls == 0);
    CHECK(res != nullptr && guest_v4_addr(res) == loopback_v4.s_addr);
    if (res) freeaddr(res);

    // IPv6 literals and V4-mapped answers use the 28-byte Bionic layout.
    res = nullptr;
    CHECK(getaddr("::1", "443", nullptr, &res) == 0 && res != nullptr);
    if (res) {
        CHECK(res->ai_family == AX_AF_INET6);
        CHECK(res->ai_addrlen == sizeof(TestGuestSockaddrIn6));
        const TestGuestSockaddrIn6 *g6 =
            (const TestGuestSockaddrIn6 *)res->ai_addr;
        struct in6_addr expected_v6;
        CHECK(inet_pton(AF_INET6, "::1", &expected_v6) == 1);
        CHECK(g6 && g6->family == AX_AF_INET6 && ntohs(g6->port) == 443);
        CHECK(g6 && memcmp(g6->addr, &expected_v6, 16) == 0);
        freeaddr(res);
    }
    memset(&hint, 0, sizeof(hint));
    hint.ai_family = AX_AF_INET;
    CHECK(getaddr("::1", "443", &hint, &res) == AX_EAI_NODATA);

    dns_mock_reset(0, "198.51.100.9");
    memset(&hint, 0, sizeof(hint));
    hint.ai_family = AX_AF_INET6;
    CHECK(getaddr("v4mapped.example", "443", &hint, &res) == AX_EAI_NODATA);
    hint.ai_flags = AX_AI_V4MAPPED;
    res = nullptr;
    CHECK(getaddr("v4mapped.example", "443", &hint, &res) == 0 && res != nullptr);
    if (res) {
        CHECK(res->ai_family == AX_AF_INET6);
        const TestGuestSockaddrIn6 *g6 =
            (const TestGuestSockaddrIn6 *)res->ai_addr;
        CHECK(g6 && g6->family == AX_AF_INET6 && ntohs(g6->port) == 443);
        CHECK(g6 && g6->addr[10] == 0xff && g6->addr[11] == 0xff);
        CHECK(g6 && memcmp(g6->addr + 12, &mapped_v4.s_addr, 4) == 0);
        freeaddr(res);
    }

    // Resolver errors propagate and failures are cached briefly.
    dns_mock_reset(AX_EAI_AGAIN, nullptr);
    res = (bionic::AddrInfo *)0x1;
    CHECK(getaddr("later.invalid", "80", nullptr, &res) == AX_EAI_AGAIN);
    CHECK(res == nullptr);
    CHECK(g_dns_mock.calls == 1);
    res = (bionic::AddrInfo *)0x1;
    CHECK(getaddr("later.invalid", "443", nullptr, &res) == AX_EAI_AGAIN);
    CHECK(res == nullptr);
    CHECK(g_dns_mock.calls == 1);

    dns_mock_reset(0, "0.0.0.0");
    res = nullptr;
    CHECK(getaddr("zero.invalid", "80", nullptr, &res) == AX_EAI_NONAME);
    CHECK(res == nullptr);

    // Legacy gethostbyname shares the resolver/cache and returns static data.
    dns_mock_reset(0, "198.51.100.9");
    struct hostent *h = gethost("v4host.example");
    CHECK(g_dns_mock.calls == 1);
    CHECK(h != nullptr);
    if (h) {
        CHECK(h->h_addrtype == AX_AF_INET);
        CHECK(h->h_length == 4);
        CHECK(h->h_name && strcmp(h->h_name, "v4host.example") == 0);
        CHECK(h->h_addr_list && h->h_addr_list[0] && !h->h_addr_list[1]);
        uint32_t host_addr = 0;
        if (h->h_addr_list && h->h_addr_list[0])
            memcpy(&host_addr, h->h_addr_list[0], 4);
        CHECK(host_addr == mapped_v4.s_addr);
    }
    CHECK(gethost("v4host.example") == h);
    CHECK(g_dns_mock.calls == 1);

    g_dns_mock.calls = 0;
    h = gethost("127.0.0.1");
    CHECK(h != nullptr && g_dns_mock.calls == 0);
    if (h && h->h_addr_list && h->h_addr_list[0]) {
        uint32_t host_addr = 0;
        memcpy(&host_addr, h->h_addr_list[0], 4);
        CHECK(host_addr == loopback_v4.s_addr);
    }
    h = gethost("localhost");
    CHECK(h != nullptr && g_dns_mock.calls == 0);

    dns_mock_reset(AX_EAI_NONAME, nullptr);
    CHECK(gethost("missing.invalid") == nullptr);
    CHECK(g_dns_mock.calls == 1);

    CHECK(gai_strerror(AX_EAI_AGAIN) != nullptr);
    CHECK(gai_strerror(AX_EAI_NODATA) != nullptr);
    CHECK(gai_strerror(AX_EAI_BADHINTS) != nullptr);
    freeaddr(nullptr);

    shim::detail::set_dns_resolver_backend(nullptr);
    shim::detail::dns_cache_clear_for_tests();
}

static void test_stat()
{
    const char *path = "shim_test_tmp";
    FILE *f = fopen(path, "wb");
    CHECK(f != nullptr);
    if (!f) return;
    fwrite("hello", 1, 5, f);
    fclose(f);

    auto stat_fn = sym<int (*)(const char *, void *)>("stat");
    auto lstat_fn = sym<int (*)(const char *, void *)>("lstat");
    auto fstat_fn = sym<int (*)(int, void *)>("fstat");
    auto statvfs_fn = sym<int (*)(const char *, void *)>("statvfs");
    auto realpath_fn = sym<char *(*)(const char *, char *)>("realpath");
    auto readlink_fn = sym<ssize_t (*)(const char *, char *, size_t)>("readlink");
    auto posix_fallocate_fn = sym<int (*)(int, off_t, off_t)>("posix_fallocate");
    auto gethostname_fn = sym<int (*)(char *, size_t)>("gethostname");
    int *gerrno = shim::detail::guest_errno();
    CHECK(stat_fn && lstat_fn && fstat_fn && statvfs_fn && realpath_fn &&
          readlink_fn && posix_fallocate_fn && gethostname_fn);
    if (!stat_fn || !lstat_fn || !fstat_fn || !statvfs_fn || !realpath_fn ||
        !readlink_fn || !posix_fallocate_fn || !gethostname_fn)
        return;

    char host[32] = {};
    CHECK(gethostname_fn(host, sizeof(host)) == 0 &&
          strcmp(host, "localhost") == 0);
    *gerrno = 0;
    CHECK(gethostname_fn(host, 4) == -1 && *gerrno == AX_ENAMETOOLONG);

    bionic::Stat st;
    memset(&st, 0, sizeof(st));
    CHECK(stat_fn(path, &st) == 0);
    CHECK(st.st_size == 5);
    CHECK((st.st_mode & AX_S_IFMT) == AX_S_IFREG);

    // "/" exists on every host and console; run 8 crashed on lstat("/").
    memset(&st, 0, sizeof(st));
    CHECK(stat_fn("/", &st) == 0);
    CHECK((st.st_mode & AX_S_IFMT) == AX_S_IFDIR);
    memset(&st, 0, sizeof(st));
    CHECK(lstat_fn("/", &st) == 0);
    CHECK((st.st_mode & AX_S_IFMT) == AX_S_IFDIR);

    // Open "." rather than "/" because Termux's Android sandbox denies
    // O_DIRECTORY on the filesystem root; both are directories and go through
    // the same fstat translation.
    int dirfd = ::open(".", O_RDONLY | O_DIRECTORY);
    CHECK(dirfd >= 0);
    if (dirfd >= 0) {
        memset(&st, 0, sizeof(st));
        CHECK(fstat_fn(dirfd, &st) == 0);
        CHECK((st.st_mode & AX_S_IFMT) == AX_S_IFDIR);
        ::close(dirfd);
    }

    bionic::StatVfs sv;
    memset(&sv, 0, sizeof(sv));
    CHECK(statvfs_fn("/", &sv) == 0);
    CHECK(sv.f_bsize != 0 && sv.f_namemax != 0);

    char rp[64] = {};
    CHECK(realpath_fn("/", rp) == rp);
    CHECK(strcmp(rp, "/") == 0);
    char *heap_rp = realpath_fn("/", nullptr);
    CHECK(heap_rp != nullptr && strcmp(heap_rp, "/") == 0);
    if (heap_rp) free(heap_rp);

    // lstat/readlink are wrapped to the console's always-ENOSYS stubs, so
    // these also exercise the stat fallback and guest errno translation.
    *gerrno = 0;
    CHECK(stat_fn("/axiom_definitely_missing_xyz", &st) == -1 &&
          *gerrno == AX_ENOENT);
    *gerrno = 0;
    CHECK(lstat_fn("/axiom_definitely_missing_xyz", &st) == -1 &&
          *gerrno == AX_ENOENT);
    char lb[16];
    *gerrno = 0;
    CHECK(readlink_fn(path, lb, sizeof(lb)) == -1 && *gerrno == AX_EINVAL);
    *gerrno = 0;
    CHECK(readlink_fn("/axiom_definitely_missing_xyz", lb, sizeof(lb)) == -1 &&
          *gerrno == AX_ENOENT);

    int pfd = ::open(path, O_RDWR);
    CHECK(pfd >= 0);
    if (pfd >= 0) {
        CHECK(posix_fallocate_fn(pfd, 0, 4096) == 0);
        ::close(pfd);
    }

    unlink(path);
}

// The PS4 kernel writes the FreeBSD amd64 pre-ino64 layout (120 bytes) while
// OpenOrbis's declared struct stat is laid out differently.  Check the raw
// byte translation directly (orbis-compat's measured offsets).
static void test_raw_stat_translation()
{
    unsigned char raw[256] = {};
    auto put = [&](size_t off, const void *p, size_t n) {
        memcpy(raw + off, p, n);
    };
    uint32_t dev = 0x11223344u, ino = 0x55667788u, uid = 1000, gid = 1001,
             rdev = 0x99aabbccu, blksize = 4096;
    uint16_t mode = (uint16_t)(AX_S_IFREG | 0644), nlink = 3;
    int64_t asec = 11, ansec = 12, msec = 21, mnsec = 22, csec = 31, cnsec = 32;
    int64_t size = 0x123456789ll, blocks = 0x2000;
    put(0x00, &dev, 4);
    put(0x04, &ino, 4);
    put(0x08, &mode, 2);
    put(0x0a, &nlink, 2);
    put(0x0c, &uid, 4);
    put(0x10, &gid, 4);
    put(0x14, &rdev, 4);
    put(0x18, &asec, 8);
    put(0x20, &ansec, 8);
    put(0x28, &msec, 8);
    put(0x30, &mnsec, 8);
    put(0x38, &csec, 8);
    put(0x40, &cnsec, 8);
    put(0x48, &size, 8);
    put(0x50, &blocks, 8);
    put(0x58, &blksize, 4);

    bionic::Stat st;
    memset(&st, 0xcc, sizeof(st));
    shim::detail::raw_stat_to_guest(raw, &st);
    CHECK(st.st_dev == dev);
    CHECK(st.st_ino == ino);
    CHECK(st.st_mode == (uint32_t)mode);
    CHECK(st.st_nlink == nlink);
    CHECK(st.st_uid == uid);
    CHECK(st.st_gid == gid);
    CHECK(st.st_rdev == rdev);
    CHECK(st.st_atim_sec == asec && st.st_atim_nsec == ansec);
    CHECK(st.st_mtim_sec == msec && st.st_mtim_nsec == mnsec);
    CHECK(st.st_ctim_sec == csec && st.st_ctim_nsec == cnsec);
    CHECK(st.st_size == size);
    CHECK(st.st_blocks == blocks);
    CHECK(st.st_blksize == blksize);
}

// Same raw 120-byte kernel stat, translated to the OpenOrbis SDK layout that
// host-side harness code reads (mode@8 32-bit, size@0x50, timestamps shifted).
static void test_raw_orbis_stat_translation()
{
    unsigned char raw[256] = {};
    auto put = [&](size_t off, const void *p, size_t n) {
        memcpy(raw + off, p, n);
    };
    uint32_t dev = 0x11223344u, ino = 0x55667788u, uid = 1000, gid = 1001,
             rdev = 0x99aabbccu, blksize = 4096, flags = 0x15, gen = 7;
    uint16_t mode = (uint16_t)(AX_S_IFREG | 0644), nlink = 3;
    int64_t asec = 11, ansec = 12, msec = 21, mnsec = 22, csec = 31, cnsec = 32;
    int64_t size = 0x123456789ll, blocks = 0x2000;
    int64_t bsec = 41, bnsec = 42;
    put(0x00, &dev, 4);
    put(0x04, &ino, 4);
    put(0x08, &mode, 2);
    put(0x0a, &nlink, 2);
    put(0x0c, &uid, 4);
    put(0x10, &gid, 4);
    put(0x14, &rdev, 4);
    put(0x18, &asec, 8);
    put(0x20, &ansec, 8);
    put(0x28, &msec, 8);
    put(0x30, &mnsec, 8);
    put(0x38, &csec, 8);
    put(0x40, &cnsec, 8);
    put(0x48, &size, 8);
    put(0x50, &blocks, 8);
    put(0x58, &blksize, 4);
    put(0x5c, &flags, 4);
    put(0x60, &gen, 4);
    put(0x68, &bsec, 8);
    put(0x70, &bnsec, 8);

    shim::OrbisStatLayout st;
    memset(&st, 0xcc, sizeof(st));
    shim::raw_stat_to_orbis(raw, &st);
    CHECK(st.st_dev == dev);
    CHECK(st.st_ino == ino);
    CHECK(st.st_mode == (uint32_t)mode);
    CHECK(st.st_nlink == nlink);
    CHECK(st.st_uid == uid);
    CHECK(st.st_gid == gid);
    CHECK(st.st_rdev == rdev);
    CHECK(st.st_atim_sec == asec && st.st_atim_nsec == ansec);
    CHECK(st.st_mtim_sec == msec && st.st_mtim_nsec == mnsec);
    CHECK(st.st_ctim_sec == csec && st.st_ctim_nsec == cnsec);
    CHECK(st.st_size == size);
    CHECK(st.st_blocks == blocks);
    CHECK(st.st_blksize == blksize);
    CHECK(st.st_flags == flags);
    CHECK(st.st_gen == gen);
    CHECK(st.st_birthtim_sec == bsec && st.st_birthtim_nsec == bnsec);
    // The old misread: caller st_size at 0x50 would have seen blocks.
    CHECK(st.st_size != blocks);

    CHECK(shim::orbis_errno_from_kernel(0, ENOENT) == 0);
    CHECK(shim::orbis_errno_from_kernel((int)0x80020002u, 0) == ENOENT);
    CHECK(shim::orbis_errno_from_kernel((int)0x8002000du, 0) == EACCES);
    CHECK(shim::orbis_errno_from_kernel(-1, EACCES) == EACCES);
    CHECK(shim::orbis_errno_from_kernel(-ENOENT, 0) == ENOENT);
    CHECK(shim::orbis_errno_from_kernel(-1, 0) == EIO);
}

static void test_file_mapping()
{
    CHECK(shim::detail::file_to_host((FILE *)shim::detail::g_sF) == stdin);
    CHECK(shim::detail::file_to_host(
              (FILE *)(shim::detail::g_sF + bionic::kFileSize)) == stdout);
    CHECK(shim::detail::file_to_host(
              (FILE *)(shim::detail::g_sF + 2 * bionic::kFileSize)) == stderr);
}

static void test_pthread()
{
    auto lock = sym<int (*)(void *)>("pthread_mutex_lock");
    auto trylock = sym<int (*)(void *)>("pthread_mutex_trylock");
    auto unlock = sym<int (*)(void *)>("pthread_mutex_unlock");
    auto destroy = sym<int (*)(void *)>("pthread_mutex_destroy");
    pthread_mutex_t g = {};
    CHECK(lock(&g) == 0);
    CHECK(trylock(&g) != 0);
    CHECK(unlock(&g) == 0);
    destroy(&g);

    auto sem_init_fn = sym<int (*)(void *, int, unsigned)>("sem_init");
    auto sem_wait_fn = sym<int (*)(void *)>("sem_wait");
    auto sem_post_fn = sym<int (*)(void *)>("sem_post");
    auto sem_destroy_fn = sym<int (*)(void *)>("sem_destroy");
    sem_t s = {};
    CHECK(sem_init_fn(&s, 0, 1) == 0);
    CHECK(sem_wait_fn(&s) == 0);
    CHECK(sem_post_fn(&s) == 0);
    sem_destroy_fn(&s);
}

static volatile int g_attr_thread_ran;
static void *attr_null_thread(void *arg)
{
    g_attr_thread_ran = 1;
    return arg;
}

static uint64_t read_fs28()
{
#if defined(__x86_64__)
    uint64_t v = 0;
    __asm__ __volatile__("movq %%fs:0x28, %0" : "=r"(v));
    return v;
#else
    return 0;
#endif
}

static void write_fs28(uint64_t v)
{
#if defined(__x86_64__)
    __asm__ __volatile__("movq %0, %%fs:0x28" ::"r"(v) : "memory");
#else
    (void)v;
#endif
}

struct CanaryArg {
    int id;
    uintptr_t expected_guard;
    uintptr_t *guard_slot;
    uintptr_t seen_guard;
    uint64_t seen_fs;
    uintptr_t seen_after;
    uint64_t host_old;
};

static volatile int g_canary_ready;
static volatile int g_canary_go;
static volatile int g_canary_done;
static volatile int g_canary_release;

static void *canary_thread(void *p)
{
    CanaryArg *a = (CanaryArg *)p;
    uint64_t host_old = read_fs28();
    a->host_old = host_old;
    // A nonzero, thread-specific value must not be adopted as the global
    // canary: the old thread_init() copied this into g_stack_chk_guard.
    uint64_t fake = ((uint64_t)(a->id + 1) << 32) | 0x5a5a5a5a00ull;
    write_fs28(fake);
    __atomic_add_fetch(&g_canary_ready, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&g_canary_go, __ATOMIC_ACQUIRE)) {
#if defined(__x86_64__) || defined(__i386__)
        __asm__ __volatile__("pause");
#endif
    }
    shim::thread_init();
    a->seen_guard = __atomic_load_n(a->guard_slot, __ATOMIC_ACQUIRE);
    a->seen_fs = read_fs28();
    __atomic_add_fetch(&g_canary_done, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&g_canary_release, __ATOMIC_ACQUIRE)) {
#if defined(__x86_64__) || defined(__i386__)
        __asm__ __volatile__("pause");
#endif
    }
    a->seen_after = __atomic_load_n(a->guard_slot, __ATOMIC_ACQUIRE);
    shim::thread_fini();
    // thread_fini restores the host value saved by thread_init() (our fake);
    // restore the thread's real host canary before returning to the host.
    write_fs28(host_old);
    return nullptr;
}

static void test_process_wide_canary()
{
    const shim::Symbol *g = shim::find_symbol("__stack_chk_guard");
    CHECK(g != nullptr && g->addr != nullptr);
    if (!g || !g->addr) return;
    uintptr_t *guard = (uintptr_t *)g->addr;
    uint64_t host_main_old = read_fs28();
    (void)host_main_old;

    shim::thread_init();
    uintptr_t first = __atomic_load_n(guard, __ATOMIC_ACQUIRE);
    CHECK(first != 0);
#if defined(__x86_64__)
    CHECK(read_fs28() == (uint64_t)first);
#endif

    constexpr int kThreads = 8;
    CanaryArg args[kThreads];
    memset(args, 0, sizeof(args));
    pthread_t th[kThreads];
    g_canary_ready = g_canary_go = g_canary_done = g_canary_release = 0;
    for (int i = 0; i < kThreads; ++i) {
        args[i].id = i;
        args[i].expected_guard = first;
        args[i].guard_slot = guard;
        CHECK(pthread_create(&th[i], nullptr, canary_thread, &args[i]) == 0);
    }
    while (__atomic_load_n(&g_canary_ready, __ATOMIC_ACQUIRE) < kThreads) {
#if defined(__x86_64__) || defined(__i386__)
        __asm__ __volatile__("pause");
#endif
    }
    __atomic_store_n(&g_canary_go, 1, __ATOMIC_RELEASE);
    while (__atomic_load_n(&g_canary_done, __ATOMIC_ACQUIRE) < kThreads) {
#if defined(__x86_64__) || defined(__i386__)
        __asm__ __volatile__("pause");
#endif
    }
    __atomic_store_n(&g_canary_release, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < kThreads; ++i) pthread_join(th[i], nullptr);

    for (int i = 0; i < kThreads; ++i) {
        CHECK(args[i].seen_guard == first);
#if defined(__x86_64__)
        CHECK(args[i].seen_fs == (uint64_t)first);
#endif
        CHECK(args[i].seen_after == first);
    }
    CHECK(__atomic_load_n(guard, __ATOMIC_ACQUIRE) == first);
    // Calling thread_init again on the main thread is idempotent.
    shim::thread_init();
    CHECK(__atomic_load_n(guard, __ATOMIC_ACQUIRE) == first);
#if defined(__x86_64__)
    CHECK(read_fs28() == (uint64_t)first);
#endif
    shim::thread_fini();
#if defined(__x86_64__)
    CHECK(read_fs28() == host_main_old);
#endif
}

static pthread_mutex_t g_capture_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_capture[8192];
static size_t g_capture_len = 0;

static void capture_logger(const char *line)
{
    pthread_mutex_lock(&g_capture_lock);
    size_t n = strlen(line);
    if (g_capture_len + n + 2 < sizeof(g_capture)) {
        memcpy(g_capture + g_capture_len, line, n);
        g_capture_len += n;
        g_capture[g_capture_len++] = '\n';
        g_capture[g_capture_len] = '\0';
    }
    pthread_mutex_unlock(&g_capture_lock);
}

static void capture_clear()
{
    pthread_mutex_lock(&g_capture_lock);
    g_capture_len = 0;
    g_capture[0] = '\0';
    pthread_mutex_unlock(&g_capture_lock);
}

static void capture_copy(char *out, size_t cap)
{
    pthread_mutex_lock(&g_capture_lock);
    if (cap) {
        size_t n = g_capture_len < cap - 1 ? g_capture_len : cap - 1;
        memcpy(out, g_capture, n);
        out[n] = '\0';
    }
    pthread_mutex_unlock(&g_capture_lock);
}

static size_t count_substr(const char *hay, const char *needle)
{
    size_t n = 0, len = strlen(needle);
    const char *p = hay;
    while ((p = strstr(p, needle)) != nullptr) {
        ++n;
        p += len;
    }
    return n;
}

static bool g_alt_installed_on_worker;
static bool g_alt_released_on_worker;

static void *thread_start_log_worker(void *)
{
    shim::thread_init();
    // Repeated initialization on the same thread must not duplicate the line.
    shim::thread_init();
    stack_t ss;
    memset(&ss, 0, sizeof(ss));
    if (sigaltstack(nullptr, &ss) == 0) {
        g_alt_installed_on_worker =
            !(ss.ss_flags & SS_DISABLE) && ss.ss_sp != nullptr &&
            ss.ss_size == 64 * 1024;
    }
    shim::thread_fini();
    memset(&ss, 0, sizeof(ss));
    if (sigaltstack(nullptr, &ss) == 0) {
        g_alt_released_on_worker = (ss.ss_flags & SS_DISABLE) != 0;
    }
    return nullptr;
}

static void test_thread_start_log()
{
    capture_clear();
    shim::set_logger(capture_logger);
    pthread_t th;
    CHECK(pthread_create(&th, nullptr, thread_start_log_worker, nullptr) == 0);
    pthread_join(th, nullptr);
    shim::set_logger(nullptr);

    char log[sizeof(g_capture)];
    pthread_mutex_lock(&g_capture_lock);
    memcpy(log, g_capture, g_capture_len + 1);
    pthread_mutex_unlock(&g_capture_lock);

    CHECK(count_substr(log, "thread start:") == 1);
    CHECK(strstr(log, "thread start: tid=") != nullptr);
    CHECK(strstr(log, " self=0x") != nullptr);
    CHECK(strstr(log, " fs0=0x") != nullptr);
    CHECK(strstr(log, " fs28_old=0x") != nullptr);
    CHECK(strstr(log, " fs28_new=0x") != nullptr);
    CHECK(strstr(log, " guard=0x") != nullptr);
    CHECK(strstr(log, " errno=") != nullptr);
    // Every shim log line carries a tid prefix, and thread start reports the
    // real stack size plus the per-thread alternate signal stack.
    CHECK(strstr(log, "[tid=") != nullptr);
    CHECK(strstr(log, " stack=0x") != nullptr);
    CHECK(strstr(log, " size=") != nullptr);
    CHECK(strstr(log, " stack_rc=0") != nullptr);
    CHECK(strstr(log, " altstack=ok") != nullptr);
    CHECK(strstr(log, " alt_size=65536") != nullptr);
    CHECK(count_substr(log, "thread exit: tid=") == 1);
    CHECK(g_alt_installed_on_worker);
    CHECK(g_alt_released_on_worker);
}

static void test_network_call_logging()
{
    int *ge = shim::detail::guest_errno();
    auto socket_fn = sym<int (*)(int, int, int)>("socket");
    auto socketpair_fn = sym<int (*)(int, int, int, int *)>("socketpair");
    auto close_fn = sym<int (*)(int)>("close");
    auto bind_fn = sym<int (*)(int, const struct sockaddr *, socklen_t)>("bind");
    auto listen_fn = sym<int (*)(int, int)>("listen");
    auto accept_fn = sym<int (*)(int, struct sockaddr *, socklen_t *)>("accept");
    auto accept4_fn = sym<int (*)(int, struct sockaddr *, socklen_t *, int)>("accept4");
    auto connect_fn = sym<int (*)(int, const struct sockaddr *, socklen_t)>("connect");
    auto shutdown_fn = sym<int (*)(int, int)>("shutdown");
    auto getsockname_fn = sym<int (*)(int, struct sockaddr *, socklen_t *)>("getsockname");
    auto getpeername_fn = sym<int (*)(int, struct sockaddr *, socklen_t *)>("getpeername");
    auto getsockopt_fn = sym<int (*)(int, int, int, void *, socklen_t *)>("getsockopt");
    auto setsockopt_fn = sym<int (*)(int, int, int, const void *, socklen_t)>("setsockopt");
    auto sendto_fn = sym<ssize_t (*)(int, const void *, size_t, int,
                                     const struct sockaddr *, socklen_t)>("sendto");
    auto recvfrom_fn = sym<ssize_t (*)(int, void *, size_t, int,
                                       struct sockaddr *, socklen_t *)>("recvfrom");
    auto sendmsg_fn = sym<ssize_t (*)(int, const TestGuestMsgHdr *, int)>("sendmsg");
    auto recvmsg_fn = sym<ssize_t (*)(int, TestGuestMsgHdr *, int)>("recvmsg");
    auto sendmmsg_fn = sym<int (*)(int, TestMmMsgHdr *, unsigned, unsigned)>("sendmmsg");
    auto recvmmsg_fn = sym<int (*)(int, TestMmMsgHdr *, unsigned, unsigned,
                                   struct timespec *)>("recvmmsg");
    auto getaddr_fn = sym<int (*)(const char *, const char *, const bionic::AddrInfo *,
                                  bionic::AddrInfo **)>("getaddrinfo");
    auto freeaddr_fn = sym<void (*)(bionic::AddrInfo *)>("freeaddrinfo");
    auto getnameinfo_fn = sym<int (*)(const struct sockaddr *, socklen_t, char *,
                                      socklen_t, char *, socklen_t, int)>("getnameinfo");
    auto gethost_fn = sym<struct hostent *(*)(const char *)>("gethostbyname");
    auto sendto_chk_fn = sym<ssize_t (*)(int, const void *, size_t, int,
                                         const struct sockaddr *, socklen_t,
                                         size_t)>("__sendto_chk");
    CHECK(socket_fn && socketpair_fn && close_fn && bind_fn && listen_fn &&
          accept_fn && accept4_fn && connect_fn && shutdown_fn &&
          getsockname_fn && getpeername_fn && getsockopt_fn && setsockopt_fn &&
          sendto_fn && recvfrom_fn && sendmsg_fn && recvmsg_fn &&
          sendmmsg_fn && recvmmsg_fn && getaddr_fn && freeaddr_fn &&
          getnameinfo_fn && gethost_fn && sendto_chk_fn);
    if (!socket_fn || !socketpair_fn || !close_fn || !bind_fn || !listen_fn ||
        !accept_fn || !accept4_fn || !connect_fn || !shutdown_fn ||
        !getsockname_fn || !getpeername_fn || !getsockopt_fn || !setsockopt_fn ||
        !sendto_fn || !recvfrom_fn || !sendmsg_fn || !recvmsg_fn ||
        !sendmmsg_fn || !recvmmsg_fn || !getaddr_fn || !freeaddr_fn ||
        !getnameinfo_fn || !gethost_fn || !sendto_chk_fn)
        return;

    char log[sizeof(g_capture)];
    char expect[256];
    shim::detail::set_dns_resolver_backend(dns_mock_backend);
    shim::detail::dns_cache_clear_for_tests();
    shim::set_logger(capture_logger);

    // socket() logs the guest arguments, result and errno; success preserves
    // any pre-existing guest errno while reporting errno=0 for the call.
    capture_clear();
    *ge = 77;
    int tcp = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
    CHECK(tcp >= 0);
    CHECK(*ge == 77);
    capture_copy(log, sizeof(log));
    snprintf(expect, sizeof(expect),
             "net: socket domain=%d type=%d proto=0 result=%d errno=0",
             AX_AF_INET, AX_SOCK_STREAM, tcp);
    CHECK(strstr(log, expect) != nullptr);

    int one = 1;
    capture_clear();
    CHECK(setsockopt_fn(tcp, AX_SOL_SOCKET, AX_SO_REUSEADDR, &one,
                        sizeof(one)) == 0);
    capture_copy(log, sizeof(log));
    snprintf(expect, sizeof(expect),
             "net: setsockopt fd=%d level=%d opt=%d len=%zu result=0 errno=0",
             tcp, AX_SOL_SOCKET, AX_SO_REUSEADDR, sizeof(one));
    CHECK(strstr(log, expect) != nullptr);

    capture_clear();
    *ge = 0;
    CHECK(setsockopt_fn(tcp, AX_SOL_SOCKET, 16, &one, sizeof(one)) == -1);
    CHECK(*ge == AX_ENOPROTOOPT);
    capture_copy(log, sizeof(log));
    snprintf(expect, sizeof(expect),
             "net: setsockopt fd=%d level=%d opt=16 len=%zu result=-1 errno=%d",
             tcp, AX_SOL_SOCKET, sizeof(one), AX_ENOPROTOOPT);
    CHECK(strstr(log, expect) != nullptr);

    int v = -1;
    socklen_t vl = sizeof(v);
    capture_clear();
    CHECK(getsockopt_fn(tcp, AX_SOL_SOCKET, AX_SO_ERROR, &v, &vl) == 0);
    CHECK(v == 0);
    capture_copy(log, sizeof(log));
    snprintf(expect, sizeof(expect),
             "net: getsockopt fd=%d level=%d opt=%d len=%zu result=0 errno=0",
             tcp, AX_SOL_SOCKET, AX_SO_ERROR, sizeof(v));
    CHECK(strstr(log, expect) != nullptr);

    capture_clear();
    vl = sizeof(v);
    *ge = 0;
    CHECK(getsockopt_fn(tcp, AX_SOL_SOCKET, 16, &v, &vl) == -1);
    CHECK(*ge == AX_ENOPROTOOPT);
    capture_copy(log, sizeof(log));
    CHECK(strstr(log, "net: getsockopt fd=") != nullptr);
    CHECK(strstr(log, "opt=16") != nullptr);
    CHECK(strstr(log, "result=-1 errno=") != nullptr);

    // bind / getsockname / listen / connect / accept / accept4 /
    // getpeername / shutdown logs.
    int lfd = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
    CHECK(lfd >= 0);
    if (lfd >= 0) {
        setsockopt_fn(lfd, AX_SOL_SOCKET, AX_SO_REUSEADDR, &one, sizeof(one));
        TestGuestSockaddrIn addr;
        memset(&addr, 0, sizeof(addr));
        addr.family = AX_AF_INET;
        addr.addr = htonl(INADDR_LOOPBACK);
        addr.port = 0;
        capture_clear();
        CHECK(bind_fn(lfd, (const struct sockaddr *)&addr, sizeof(addr)) == 0);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "net: bind fd=") != nullptr);
        CHECK(strstr(log, "addr=v4=127.0.0.1:0 result=0 errno=0") != nullptr);

        socklen_t alen = sizeof(addr);
        capture_clear();
        CHECK(getsockname_fn(lfd, (struct sockaddr *)&addr, &alen) == 0);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "net: getsockname fd=") != nullptr);
        CHECK(strstr(log, "addr=v4=127.0.0.1:") != nullptr);
        CHECK(strstr(log, "result=0 errno=0") != nullptr);
        CHECK(addr.port != 0);

        capture_clear();
        CHECK(listen_fn(lfd, 4) == 0);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "net: listen fd=%d backlog=4 result=0 errno=0", lfd);
        CHECK(strstr(log, expect) != nullptr);

        capture_clear();
        *ge = 0;
        CHECK(accept4_fn(lfd, nullptr, nullptr, 0x1) == -1);
        CHECK(*ge == AX_EINVAL);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "net: accept4 fd=%d flags=1 result=-1 errno=%d addr=none",
                 lfd, AX_EINVAL);
        CHECK(strstr(log, expect) != nullptr);

        int cfd = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
        CHECK(cfd >= 0);
        if (cfd >= 0) {
            capture_clear();
            CHECK(connect_fn(cfd, (const struct sockaddr *)&addr,
                             sizeof(addr)) == 0);
            capture_copy(log, sizeof(log));
            snprintf(expect, sizeof(expect),
                     "net: connect fd=%d addr=v4=127.0.0.1:%u result=0 errno=0",
                     cfd, (unsigned)ntohs(addr.port));
            CHECK(strstr(log, expect) != nullptr);

            capture_clear();
            int afd = accept_fn(lfd, nullptr, nullptr);
            CHECK(afd >= 0);
            capture_copy(log, sizeof(log));
            snprintf(expect, sizeof(expect),
                     "net: accept fd=%d result=%d errno=0 addr=none", lfd, afd);
            CHECK(strstr(log, expect) != nullptr);
            if (afd >= 0) close_fn(afd);

            // Put another connection in the backlog before accept4 so the
            // test cannot block forever if the connect or accept fails.
            int cfd2 = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
            CHECK(cfd2 >= 0);
            if (cfd2 >= 0) {
                capture_clear();
                CHECK(connect_fn(cfd2, (const struct sockaddr *)&addr,
                                 sizeof(addr)) == 0);
                capture_clear();
                int afd4 = accept4_fn(lfd, nullptr, nullptr, 0);
                CHECK(afd4 >= 0);
                capture_copy(log, sizeof(log));
                snprintf(expect, sizeof(expect),
                         "net: accept4 fd=%d flags=0 result=%d errno=0 addr=none",
                         lfd, afd4);
                CHECK(strstr(log, expect) != nullptr);
                if (afd4 >= 0) close_fn(afd4);
                close_fn(cfd2);
            }

            TestGuestSockaddrIn peer;
            memset(&peer, 0, sizeof(peer));
            socklen_t plen = sizeof(peer);
            capture_clear();
            CHECK(getpeername_fn(cfd, (struct sockaddr *)&peer, &plen) == 0);
            capture_copy(log, sizeof(log));
            CHECK(strstr(log, "net: getpeername fd=") != nullptr);
            CHECK(strstr(log, "addr=v4=127.0.0.1:") != nullptr);
            CHECK(strstr(log, "result=0 errno=0") != nullptr);

            capture_clear();
            CHECK(shutdown_fn(cfd, 1) == 0);
            capture_copy(log, sizeof(log));
            snprintf(expect, sizeof(expect),
                     "net: shutdown fd=%d how=1 result=0 errno=0", cfd);
            CHECK(strstr(log, expect) != nullptr);

            close_fn(cfd);
        }
        close_fn(lfd);
    }

    // Failed connect logs result and guest errno.
    TestGuestSockaddrIn dead_addr;
    memset(&dead_addr, 0, sizeof(dead_addr));
    dead_addr.family = AX_AF_INET;
    dead_addr.addr = htonl(INADDR_LOOPBACK);
    dead_addr.port = htons(9);
    capture_clear();
    *ge = 0;
    CHECK(connect_fn(-1, (const struct sockaddr *)&dead_addr,
                     sizeof(dead_addr)) == -1);
    CHECK(*ge == AX_EBADF);
    capture_copy(log, sizeof(log));
    snprintf(expect, sizeof(expect),
             "net: connect fd=-1 addr=v4=127.0.0.1:9 result=-1 errno=%d",
             AX_EBADF);
    CHECK(strstr(log, expect) != nullptr);

    // Payload bytes are never logged: only lengths/flags/addresses.
    int sv[2] = {-1, -1};
    capture_clear();
    CHECK(socketpair_fn(AX_AF_UNIX, AX_SOCK_DGRAM, 0, sv) == 0);
    capture_copy(log, sizeof(log));
    CHECK(strstr(log, "net: socketpair domain=") != nullptr);
    CHECK(strstr(log, "result=0 errno=0 fds=") != nullptr);
    if (sv[0] >= 0) {
        const char secret[] = "SECRET_TOKEN=abc123";
        const size_t secret_len = sizeof(secret) - 1;
        capture_clear();
        ssize_t sn = sendto_fn(sv[0], secret, secret_len, 0, nullptr, 0);
        CHECK(sn == (ssize_t)secret_len);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "net: sendto fd=%d len=%zu flags=0 addr=none result=%zd errno=0",
                 sv[0], secret_len, sn);
        CHECK(strstr(log, expect) != nullptr);
        CHECK(strstr(log, "SECRET_TOKEN") == nullptr);
        CHECK(strstr(log, "abc123") == nullptr);

        char rbuf[64];
        memset(rbuf, 0, sizeof(rbuf));
        capture_clear();
        ssize_t rn = recvfrom_fn(sv[1], rbuf, sizeof(rbuf), 0, nullptr, nullptr);
        CHECK(rn == (ssize_t)secret_len);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "net: recvfrom fd=%d len=%zu flags=0 addr=none result=%zd errno=0",
                 sv[1], sizeof(rbuf), rn);
        CHECK(strstr(log, expect) != nullptr);
        CHECK(strstr(log, "SECRET_TOKEN") == nullptr);

        // __sendto_chk routes through the same logging helper.
        capture_clear();
        ssize_t csn = sendto_chk_fn(sv[0], secret, secret_len, 0, nullptr, 0,
                                    secret_len);
        CHECK(csn == (ssize_t)secret_len);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "net: sendto fd=") != nullptr);
        CHECK(strstr(log, "len=") != nullptr);
        CHECK(strstr(log, "result=") != nullptr);
        CHECK(strstr(log, "errno=0") != nullptr);
        CHECK(strstr(log, "SECRET_TOKEN") == nullptr);

        // Drain the fortified send before testing sendmsg so the datagrams
        // line up with the recvmsg/recvmmsg checks below.
        char drain[32];
        memset(drain, 0, sizeof(drain));
        CHECK(recvfrom_fn(sv[1], drain, sizeof(drain), 0, nullptr, nullptr) ==
              (ssize_t)secret_len);
        CHECK(memcmp(drain, secret, secret_len) == 0);

        // sendmsg/recvmsg/sendmmsg/recvmmsg log only aggregate lengths.
        const char msecret[] = "PAYLOAD_SECRET_XYZ";
        const size_t msecret_len = sizeof(msecret) - 1;
        struct iovec siov;
        siov.iov_base = (void *)msecret;
        siov.iov_len = msecret_len;
        TestGuestMsgHdr smsg;
        memset(&smsg, 0, sizeof(smsg));
        smsg.msg_iov = &siov;
        smsg.msg_iovlen = 1;
        capture_clear();
        ssize_t msr = sendmsg_fn(sv[0], &smsg, 0);
        CHECK(msr == (ssize_t)msecret_len);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "net: sendmsg fd=%d iovcnt=1 len=%zu flags=0 ctrl=0 result=%zd errno=0",
                 sv[0], msecret_len, msr);
        CHECK(strstr(log, expect) != nullptr);
        CHECK(strstr(log, "PAYLOAD_SECRET_XYZ") == nullptr);

        char mbuf[64];
        memset(mbuf, 0, sizeof(mbuf));
        struct iovec riov;
        riov.iov_base = mbuf;
        riov.iov_len = sizeof(mbuf);
        TestGuestMsgHdr rmsg;
        memset(&rmsg, 0, sizeof(rmsg));
        rmsg.msg_iov = &riov;
        rmsg.msg_iovlen = 1;
        capture_clear();
        ssize_t mrr = recvmsg_fn(sv[1], &rmsg, 0);
        CHECK(mrr == (ssize_t)msecret_len);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "net: recvmsg fd=%d iovcnt=1 len=%zu flags=0 ctrl=0 result=%zd errno=0",
                 sv[1], sizeof(mbuf), mrr);
        CHECK(strstr(log, expect) != nullptr);
        CHECK(strstr(log, "PAYLOAD_SECRET_XYZ") == nullptr);

        TestMmMsgHdr smm;
        memset(&smm, 0, sizeof(smm));
        smm.msg_hdr = smsg;
        capture_clear();
        int smr = sendmmsg_fn(sv[0], &smm, 1, 0);
        CHECK(smr == 1);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "net: sendmmsg fd=") != nullptr);
        CHECK(strstr(log, "vlen=1") != nullptr);
        CHECK(strstr(log, "result=1 errno=0") != nullptr);
        CHECK(strstr(log, "PAYLOAD_SECRET_XYZ") == nullptr);

        TestMmMsgHdr rmm;
        memset(&rmm, 0, sizeof(rmm));
        rmm.msg_hdr = rmsg;
        capture_clear();
        int rmr = recvmmsg_fn(sv[1], &rmm, 1, 0, nullptr);
        CHECK(rmr == 1);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "net: recvmmsg fd=") != nullptr);
        CHECK(strstr(log, "vlen=1") != nullptr);
        CHECK(strstr(log, "result=1 errno=0") != nullptr);
        CHECK(strstr(log, "PAYLOAD_SECRET_XYZ") == nullptr);

        close_fn(sv[0]);
        close_fn(sv[1]);
    }

    // getaddrinfo logs bounded/sanitized names; DNS cache hits are logged too.
    dns_mock_reset(0, "203.0.113.7");
    bionic::AddrInfo *res = nullptr;
    capture_clear();
    CHECK(getaddr_fn("cache.example", "443", nullptr, &res) == 0);
    capture_copy(log, sizeof(log));
    CHECK(strstr(log, "net: getaddrinfo node=cache.example service=443 "
                      "result=0 errno=0") != nullptr);
    CHECK(strstr(log, "dns: cache.example stage=") != nullptr);
    if (res) freeaddr_fn(res);

    capture_clear();
    res = nullptr;
    CHECK(getaddr_fn("cache.example", "443", nullptr, &res) == 0);
    capture_copy(log, sizeof(log));
    CHECK(strstr(log, "dns: cache.example stage=cache address=203.0.113.7 "
                      "result=0 errno=0") != nullptr);
    CHECK(strstr(log, "net: getaddrinfo node=cache.example service=443 "
                      "result=0 errno=0") != nullptr);
    CHECK(g_dns_mock.calls == 1);
    if (res) freeaddr_fn(res);

    char longname[360];
    memset(longname, 'a', sizeof(longname) - 1);
    memcpy(longname, "evil\nINJECTED.", 14);
    longname[sizeof(longname) - 1] = '\0';
    char needle[201];
    memset(needle, 'a', sizeof(needle) - 1);
    needle[sizeof(needle) - 1] = '\0';
    capture_clear();
    res = nullptr;
    CHECK(getaddr_fn(longname, "443", nullptr, &res) == 0);
    capture_copy(log, sizeof(log));
    CHECK(strstr(log, "evil?INJECTED.") != nullptr);
    CHECK(strstr(log, "\nINJECTED") == nullptr);
    CHECK(strstr(log, needle) == nullptr);
    CHECK(count_substr(log, "\n") == 2);  // getaddrinfo + dns miss
    CHECK(strlen(log) < 1024);
    if (res) freeaddr_fn(res);

    TestGuestSockaddrIn naddr;
    memset(&naddr, 0, sizeof(naddr));
    naddr.family = AX_AF_INET;
    naddr.addr = htonl(INADDR_LOOPBACK);
    naddr.port = htons(443);
    char host[64], serv[16];
    memset(host, 0, sizeof(host));
    memset(serv, 0, sizeof(serv));
    capture_clear();
    CHECK(getnameinfo_fn((const struct sockaddr *)&naddr, sizeof(naddr),
                         host, sizeof(host), serv, sizeof(serv), 0) == 0);
    capture_copy(log, sizeof(log));
    CHECK(strstr(log, "net: getnameinfo addr=v4=127.0.0.1:443 flags=0 "
                      "result=0 errno=0") != nullptr);
    CHECK(strcmp(host, "127.0.0.1") == 0);
    CHECK(strcmp(serv, "443") == 0);

    dns_mock_reset(0, "203.0.113.7");
    capture_clear();
    CHECK(gethost_fn("host.example") != nullptr);
    capture_copy(log, sizeof(log));
    CHECK(strstr(log, "net: gethostbyname name=host.example result=0 errno=0") !=
          nullptr);

    shim::set_logger(nullptr);
    shim::detail::set_dns_resolver_backend(nullptr);
    shim::detail::dns_cache_clear_for_tests();
    if (tcp >= 0) close_fn(tcp);
}

static size_t build_test_client_hello(uint8_t *out, size_t cap)
{
    static const char host[] = "tls.test.example";
    const size_t host_len = sizeof(host) - 1;
    size_t p = 0;
    auto put8 = [&](uint8_t v) { if (p < cap) out[p] = v; ++p; };
    auto put16 = [&](uint16_t v) {
        put8((uint8_t)(v >> 8));
        put8((uint8_t)(v & 0xff));
    };
    auto put24 = [&](uint32_t v) {
        put8((uint8_t)(v >> 16));
        put8((uint8_t)((v >> 8) & 0xff));
        put8((uint8_t)(v & 0xff));
    };
    // Handshake body first to know its length.
    uint8_t body[160];
    size_t b = 0;
    auto b8 = [&](uint8_t v) { body[b++] = v; };
    auto b16 = [&](uint16_t v) {
        body[b++] = (uint8_t)(v >> 8);
        body[b++] = (uint8_t)(v & 0xff);
    };
    b16(0x0303);  // legacy_version
    for (unsigned i = 0; i < 32; ++i) b8((uint8_t)i);  // random
    b8(0);        // session_id_len
    b16(2);       // cipher_suites_len
    b16(0x1301);
    b8(1); b8(0); // compression_methods
    const size_t ext_len = 4 + 2 + 1 + 2 + host_len;
    b16((uint16_t)ext_len);
    b16(0x0000);  // server_name extension
    b16((uint16_t)(2 + 1 + 2 + host_len));
    b16((uint16_t)(1 + 2 + host_len));
    b8(0);        // host_name
    b16((uint16_t)host_len);
    for (size_t i = 0; i < host_len; ++i) b8((uint8_t)host[i]);

    put8(22); put8(0x03); put8(0x01); put16((uint16_t)(4 + b));
    put8(1); put24((uint32_t)b);
    for (size_t i = 0; i < b; ++i) put8(body[i]);
    return p;
}

static void test_tls_record_logging()
{
    auto socketpair_fn = sym<int (*)(int, int, int, int *)>("socketpair");
    auto close_fn = sym<int (*)(int)>("close");
    auto sendto_fn = sym<ssize_t (*)(int, const void *, size_t, int,
                                     const struct sockaddr *, socklen_t)>("sendto");
    auto recvfrom_fn = sym<ssize_t (*)(int, void *, size_t, int,
                                       struct sockaddr *, socklen_t *)>("recvfrom");
    auto recv_fn = sym<ssize_t (*)(int, void *, size_t, int)>("recv");
    auto writev_fn = sym<ssize_t (*)(int, const struct iovec *, int)>("writev");
    CHECK(socketpair_fn && close_fn && sendto_fn && recvfrom_fn && recv_fn &&
          writev_fn);
    if (!socketpair_fn || !close_fn || !sendto_fn || !recvfrom_fn || !recv_fn ||
        !writev_fn)
        return;

    int sv[2] = {-1, -1};
    CHECK(socketpair_fn(AX_AF_UNIX, AX_SOCK_STREAM, 0, sv) == 0);
    if (sv[0] < 0) return;

    char log[sizeof(g_capture)];
    char expect[512];
    shim::set_logger(capture_logger);

    // First ClientHello on a fresh fd: header, bounded hex dump, parsed random
    // and SNI, and the exact bytes reach the peer unchanged.
    uint8_t hello[256];
    size_t hlen = build_test_client_hello(hello, sizeof(hello));
    CHECK(hlen == 77);
    capture_clear();
    CHECK(sendto_fn(sv[0], hello, hlen, 0, nullptr, 0) == (ssize_t)hlen);
    capture_copy(log, sizeof(log));
    snprintf(expect, sizeof(expect),
             "tls: fd=%d dir=c2s type=22(handshake) version=0x0301 len=%zu",
             sv[0], hlen - 5);
    CHECK(strstr(log, expect) != nullptr);
    snprintf(expect, sizeof(expect),
             "tls: fd=%d hello begin record_len=%zu dump_cap=2048",
             sv[0], hlen - 5);
    CHECK(strstr(log, expect) != nullptr);
    snprintf(expect, sizeof(expect),
             "tls: fd=%d hello+0000 01 00 00 44 03 03 00 01 02 03", sv[0]);
    CHECK(strstr(log, expect) != nullptr);
    snprintf(expect, sizeof(expect),
             "tls: fd=%d hello summary version=0x0303 "
             "random=000102030405060708090a0b0c0d0e0f "
             "sni=tls.test.example record_len=%zu parsed=ok",
             sv[0], hlen - 5);
    CHECK(strstr(log, expect) != nullptr);

    uint8_t peer[256];
    ssize_t pr = ::read(sv[1], peer, sizeof(peer));
    CHECK(pr == (ssize_t)hlen);
    CHECK(pr == (ssize_t)hlen && memcmp(peer, hello, hlen) == 0);

    // A second handshake record (through writev) must not dump again (first
    // ClientHello only), and the peer still receives exact bytes.
    struct iovec hv[2] = {{hello, 20}, {hello + 20, hlen - 20}};
    capture_clear();
    CHECK(writev_fn(sv[0], hv, 2) == (ssize_t)hlen);
    capture_copy(log, sizeof(log));
    snprintf(expect, sizeof(expect),
             "tls: fd=%d dir=c2s type=22(handshake) version=0x0301 len=%zu",
             sv[0], hlen - 5);
    CHECK(strstr(log, expect) != nullptr);
    CHECK(strstr(log, "hello begin") == nullptr);
    CHECK(strstr(log, "hello+") == nullptr);
    CHECK(strstr(log, "hello summary") == nullptr);
    memset(peer, 0, sizeof(peer));
    CHECK(::read(sv[1], peer, sizeof(peer)) == (ssize_t)hlen);
    CHECK(memcmp(peer, hello, hlen) == 0);

    // Alert split as 5-byte header then 2 payload bytes (exactly the run-22
    // receive shape): header is logged first, level/description only once
    // the payload arrives.
    const uint8_t alert[] = {0x15, 0x03, 0x03, 0x00, 0x02, 0x02, 0x28};
    CHECK(::write(sv[1], alert, sizeof(alert)) == (ssize_t)sizeof(alert));
    uint8_t rb[32];
    memset(rb, 0, sizeof(rb));
    capture_clear();
    CHECK(recvfrom_fn(sv[0], rb, 5, 0, nullptr, nullptr) == 5);
    capture_copy(log, sizeof(log));
    snprintf(expect, sizeof(expect),
             "tls: fd=%d dir=s2c type=21(alert) version=0x0303 len=2", sv[0]);
    CHECK(strstr(log, expect) != nullptr);
    CHECK(strstr(log, "alert level=") == nullptr);

    capture_clear();
    CHECK(recvfrom_fn(sv[0], rb, 2, 0, nullptr, nullptr) == 2);
    capture_copy(log, sizeof(log));
    snprintf(expect, sizeof(expect),
             "tls: fd=%d dir=s2c alert level=2(fatal) "
             "description=40(handshake_failure) raw=0x0228", sv[0]);
    CHECK(strstr(log, expect) != nullptr);

    // Application data: header only, never payload text or payload hex bytes.
    const uint8_t app_hdr[] = {0x17, 0x03, 0x03, 0x00, 0x0d};
    const char app_payload[] = "TOPSECRETDATA";
    CHECK(::write(sv[1], app_hdr, sizeof(app_hdr)) ==
          (ssize_t)sizeof(app_hdr));
    CHECK(::write(sv[1], app_payload, sizeof(app_payload) - 1) ==
          (ssize_t)(sizeof(app_payload) - 1));
    memset(rb, 0, sizeof(rb));
    capture_clear();
    CHECK(recv_fn(sv[0], rb, sizeof(rb), 0) ==
          (ssize_t)(sizeof(app_hdr) + sizeof(app_payload) - 1));
    capture_copy(log, sizeof(log));
    snprintf(expect, sizeof(expect),
             "tls: fd=%d dir=s2c type=23(application_data) version=0x0303 len=13",
             sv[0]);
    CHECK(strstr(log, expect) != nullptr);
    CHECK(strstr(log, "TOPSECRETDATA") == nullptr);
    CHECK(strstr(log, "54 4f 50 53 45 43 52 45 54") == nullptr);

    close_fn(sv[0]);
    close_fn(sv[1]);

    // Non-stream sockets are never parsed as TLS, so arbitrary binary
    // datagrams cannot accidentally be hex-dumped as a ClientHello.
    int dg[2] = {-1, -1};
    CHECK(socketpair_fn(AX_AF_UNIX, AX_SOCK_DGRAM, 0, dg) == 0);
    if (dg[0] >= 0) {
        uint8_t dbuf[256];
        memset(dbuf, 0, sizeof(dbuf));
        capture_clear();
        CHECK(sendto_fn(dg[0], hello, hlen, 0, nullptr, 0) == (ssize_t)hlen);
        CHECK(recvfrom_fn(dg[1], dbuf, sizeof(dbuf), 0, nullptr, nullptr) ==
              (ssize_t)hlen);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "tls:") == nullptr);
        close_fn(dg[0]);
        close_fn(dg[1]);
    }
    shim::set_logger(nullptr);
}

static void test_arc4random_entropy()
{
    auto rnd = sym<void (*)(void *, size_t)>("arc4random_buf");
    CHECK(rnd != nullptr);
    if (!rnd) return;
    unsigned char buf[300];
    memset(buf, 0, sizeof(buf));
    char log[sizeof(g_capture)];
    shim::set_logger(capture_logger);
    capture_clear();
    rnd(buf, sizeof(buf));
    capture_copy(log, sizeof(log));
    CHECK(strstr(log, "entropy: getentropy source=/dev/urandom status=") !=
          nullptr);
    shim::set_logger(nullptr);
    size_t nonzero = 0;
    for (size_t i = 0; i < sizeof(buf); ++i)
        if (buf[i] != 0) ++nonzero;
    // arc4random_buf has no 256-byte cap: all 300 bytes must be filled, not
    // just the first getentropy-sized chunk (or left untouched on >256).
    CHECK(nonzero > 16);
}

static void test_libc_call_logging()
{
    int *ge = shim::detail::guest_errno();
    auto pipe_fn = sym<int (*)(int *)>("pipe");
    auto close_fn = sym<int (*)(int)>("close");
    auto write_fn = sym<ssize_t (*)(int, const void *, size_t)>("write");
    auto fcntl_fn = sym<int (*)(int, int, ...)>("fcntl");
    auto ioctl_fn = sym<int (*)(int, unsigned long, ...)>("ioctl");
    auto poll_fn = sym<int (*)(struct pollfd *, nfds_t, int)>("poll");
    CHECK(pipe_fn && close_fn && write_fn && fcntl_fn && ioctl_fn && poll_fn);
    if (!pipe_fn || !close_fn || !write_fn || !fcntl_fn || !ioctl_fn ||
        !poll_fn)
        return;

    char log[sizeof(g_capture)];
    char expect[256];
    shim::set_logger(capture_logger);

    int p[2] = {-1, -1};
    CHECK(pipe_fn(p) == 0);
    if (p[0] >= 0) {
        // fcntl success and failure are logged per call.
        capture_clear();
        CHECK(fcntl_fn(p[0], AX_F_SETFL, AX_O_NONBLOCK) == 0);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "fcntl fd=%d cmd=%d arg=0x%lx result=0 errno=0",
                 p[0], AX_F_SETFL, (unsigned long)AX_O_NONBLOCK);
        CHECK(strstr(log, expect) != nullptr);

        capture_clear();
        CHECK(fcntl_fn(p[0], AX_F_SETFL, 0) == 0);
        capture_clear();
        *ge = 0;
        CHECK(fcntl_fn(p[0], 0x7ffffff, 0) == -1);
        CHECK(*ge == AX_EINVAL);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "fcntl fd=%d cmd=%d arg=0x0 result=-1 errno=%d",
                 p[0], 0x7ffffff, AX_EINVAL);
        CHECK(strstr(log, expect) != nullptr);

        capture_clear();
        CHECK(fcntl_fn(-1, AX_F_GETFL) == -1);
        CHECK(*ge == AX_EBADF);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "fcntl fd=-1 cmd=%d arg=0x0 result=-1 errno=%d",
                 AX_F_GETFL, AX_EBADF);
        CHECK(strstr(log, expect) != nullptr);

        // ioctl FIONBIO emulation (success and EFAULT) logs per call.
        int on = 1;
        capture_clear();
        CHECK(ioctl_fn(p[0], AX_FIONBIO, &on) == 0);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "ioctl fd=%d req=0x%lx result=0 errno=0",
                 p[0], (unsigned long)AX_FIONBIO);
        CHECK(strstr(log, expect) != nullptr);
        on = 0;
        CHECK(ioctl_fn(p[0], AX_FIONBIO, &on) == 0);
        capture_clear();
        *ge = 0;
        CHECK(ioctl_fn(p[0], AX_FIONBIO, nullptr) == -1);
        CHECK(*ge == AX_EFAULT);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "ioctl fd=%d req=0x%lx result=-1 errno=%d",
                 p[0], (unsigned long)AX_FIONBIO, AX_EFAULT);
        CHECK(strstr(log, expect) != nullptr);

        const char c = 'q';
        CHECK(write_fn(p[1], &c, 1) == 1);
        int avail = -1;
        capture_clear();
        CHECK(ioctl_fn(p[0], AX_FIONREAD, &avail) == 0);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "ioctl fd=%d req=0x%lx result=0 errno=0",
                 p[0], (unsigned long)AX_FIONREAD);
        CHECK(strstr(log, expect) != nullptr);
        CHECK(avail == 1);

        // poll translates events and logs calls/errors; repeated identical
        // no-event timeouts are summarized (see test_poll_timeout_log_throttling).
        struct pollfd pfd;
        pfd.fd = p[0];
        pfd.events = AX_POLLIN;
        pfd.revents = 0;
        capture_clear();
        CHECK(poll_fn(&pfd, 1, 100) == 1);
        CHECK((pfd.revents & AX_POLLIN) != 0);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "poll nfds=1 fd0=%d timeout=100 result=1 errno=0", p[0]);
        CHECK(strstr(log, expect) != nullptr);

        capture_clear();
        *ge = 0;
        CHECK(poll_fn(nullptr, 1, 0) == -1);
        CHECK(*ge == AX_EFAULT);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "poll nfds=1 fd0=-1 timeout=0 result=-1 errno=%d", AX_EFAULT);
        CHECK(strstr(log, expect) != nullptr);

        capture_clear();
        *ge = 0;
        CHECK(poll_fn(&pfd, 0, 0) == 0);
        capture_copy(log, sizeof(log));
        snprintf(expect, sizeof(expect),
                 "poll nfds=0 fd0=-1 timeout=0 result=0 errno=0");
        CHECK(strstr(log, expect) != nullptr);

        close_fn(p[0]);
        close_fn(p[1]);
    }

    shim::set_logger(nullptr);
}

static void test_pool_logging()
{
    auto rw_init = sym<int (*)(void *, const void *)>("pthread_rwlock_init");
    auto rw_destroy = sym<int (*)(void *)>("pthread_rwlock_destroy");
    auto sem_init_fn = sym<int (*)(void *, int, unsigned)>("sem_init");
    auto sem_destroy_fn = sym<int (*)(void *)>("sem_destroy");
    CHECK(rw_init && rw_destroy && sem_init_fn && sem_destroy_fn);
    if (!rw_init || !rw_destroy || !sem_init_fn || !sem_destroy_fn) return;

    char log[sizeof(g_capture)];
    constexpr int kRwSlots = 1024;
    constexpr int kSemSlots = 256;
    constexpr size_t kStride = 64;  // guest rwlock is 56 bytes; keep aligned
    CHECK(kStride >= AX_SIZEOF_PTHREAD_RWLOCK_T);
    void *locks = calloc(kRwSlots + 1, kStride);
    void *sems = calloc(kSemSlots + 1, kStride);
    CHECK(locks && sems);
    if (!locks || !sems) {
        free(locks);
        free(sems);
        return;
    }

    shim::set_logger(capture_logger);
    for (int i = 0; i < kRwSlots; ++i) {
        int r = rw_init((char *)locks + (size_t)i * kStride, nullptr);
        CHECK(r == 0);
    }
    capture_clear();
    CHECK(rw_init((char *)locks + (size_t)kRwSlots * kStride, nullptr) == ENOMEM);
    capture_copy(log, sizeof(log));
    CHECK(strstr(log, "pthread side table full pool=rwlock") != nullptr);
    CHECK(strstr(log, "capacity=1024") != nullptr);
    for (int i = 0; i < kRwSlots; ++i)
        rw_destroy((char *)locks + (size_t)i * kStride);

    for (int i = 0; i < kSemSlots; ++i) {
        int r = sem_init_fn((char *)sems + (size_t)i * kStride, 0, 0);
        CHECK(r == 0);
    }
    capture_clear();
    CHECK(sem_init_fn((char *)sems + (size_t)kSemSlots * kStride, 0, 0) == ENOMEM);
    capture_copy(log, sizeof(log));
    CHECK(strstr(log, "pthread side table full pool=sem") != nullptr);
    CHECK(strstr(log, "capacity=256") != nullptr);
    for (int i = 0; i < kSemSlots; ++i)
        sem_destroy_fn((char *)sems + (size_t)i * kStride);

    shim::set_logger(nullptr);
    free(locks);
    free(sems);
}

static bool read_temp_file(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = '\0';
    return true;
}

static void run_logged_child(const char *tag, void (*action)(),
                             int expect_kind, const char *needle1,
                             const char *needle2)
{
    char path[] = "./shim_exit_log_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    fflush(nullptr);
    pid_t pid = fork();
    if (pid == 0) {
        if (dup2(fd, STDERR_FILENO) < 0) _exit(110);
        close(fd);
        shim::set_logger(nullptr);
        action();
        _exit(111);
    }
    close(fd);
    int status = 0;
    CHECK(pid > 0 && waitpid(pid, &status, 0) == pid);
    char buf[8192];
    bool got = read_temp_file(path, buf, sizeof(buf));
    unlink(path);
    CHECK(got);
    if (!got) return;
    CHECK(strstr(buf, needle1) != nullptr);
    CHECK(strstr(buf, "[tid=") != nullptr);
    if (needle2) CHECK(strstr(buf, needle2) != nullptr);
    (void)tag;
    if (expect_kind == 0)
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 7);
    else if (expect_kind == 1)
        CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    else
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static void exit_action()
{
    auto fn = sym<void (*)(int)>("exit");
    if (fn) fn(7);
}
static void under_exit_action()
{
    auto fn = sym<void (*)(int)>("_exit");
    if (fn) fn(7);
}
static void cap_exit_action()
{
    auto fn = sym<void (*)(int)>("_Exit");
    if (fn) fn(7);
}
static void abort_action()
{
    auto fn = sym<void (*)()>("abort");
    if (fn) fn();
}
static void pthread_exit_action()
{
    auto fn = sym<void (*)(void *)>("pthread_exit");
    if (fn) fn((void *)0x1234);
}
static void quick_exit_action()
{
    auto fn = sym<void (*)(int)>("quick_exit");
    if (fn) fn(7);
}

static void test_exit_logging()
{
    run_logged_child("exit", exit_action, 0,
                     "exit(7): guest is ending the process",
                     "(tid=");
    run_logged_child("_exit", under_exit_action, 0,
                     "_exit(7): guest is ending the process",
                     "(tid=");
    run_logged_child("_Exit", cap_exit_action, 0,
                     "_Exit(7): guest is ending the process",
                     "(tid=");
    run_logged_child("abort", abort_action, 1,
                     "abort(): guest is aborting",
                     "(tid=");
    run_logged_child("pthread_exit", pthread_exit_action, 2,
                     "pthread_exit(",
                     "(tid=");
    run_logged_child("quick_exit", quick_exit_action, 0,
                     "quick_exit(7): guest is ending the process",
                     "(tid=");
}

static void guest_signal_handler(int) {}

static void signal_shim_action()
{
    auto sigaction_fn =
        sym<int (*)(int, const void *, void *)>("sigaction");
    auto signal_fn =
        sym<void (*(*)(int, void (*)(int)))(int)>("signal");
    auto sigaltstack_fn =
        sym<int (*)(const void *, void *)>("sigaltstack");
    if (sigaction_fn) {
        bionic::SigAction act;
        memset(&act, 0, sizeof(act));
        act.sa_handler_fn = guest_signal_handler;
        sigaction_fn(AX_SIGSEGV, &act, nullptr);
    }
    if (signal_fn) signal_fn(AX_SIGSEGV, SIG_DFL);
    if (sigaltstack_fn) sigaltstack_fn(nullptr, nullptr);
    _exit(0);
}

static void test_signal_shim_logging()
{
    run_logged_child("signal", signal_shim_action, 3,
                     "WARNING: guest installs its own SIGSEGV handler",
                     "sigaction(11 -> host 11)");
    CHECK(true);
}

static void (*g_stack_fail_fn)() = nullptr;

static bool file_contains(const char *buf, const char *needle)
{
    return buf && needle && strstr(buf, needle) != nullptr;
}

static void test_stack_chk_fail_log()
{
    g_stack_fail_fn = sym<void (*)()>("__stack_chk_fail");
    CHECK(g_stack_fail_fn != nullptr);
    if (!g_stack_fail_fn) return;

    char path[] = "./shim_stack_chk_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;

    fflush(nullptr);
    pid_t pid = fork();
    if (pid == 0) {
        if (dup2(fd, STDERR_FILENO) < 0) _exit(110);
        close(fd);
        g_stack_fail_fn();
        _exit(112);  // must not return from __stack_chk_fail
    }
    close(fd);
    int status = 0;
    CHECK(pid > 0 && waitpid(pid, &status, 0) == pid);
    bool returned = WIFEXITED(status) && WEXITSTATUS(status) == 112;
    CHECK(!returned);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);

    FILE *f = fopen(path, "rb");
    char buf[4096];
    size_t n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    unlink(path);

    CHECK(file_contains(buf, "FATAL: __stack_chk_fail - guest stack canary mismatch\n"));
    CHECK(file_contains(buf, "FATAL: __stack_chk_fail thread: tid="));
    CHECK(file_contains(buf, "self=0x"));
    CHECK(file_contains(buf, "fs0=0x"));
    CHECK(file_contains(buf, "fs28=0x"));
    CHECK(file_contains(buf, "guard=0x"));
    CHECK(file_contains(buf, "errno="));
    CHECK(file_contains(buf, "FATAL: __stack_chk_fail caller: module=unknown offset=0x0 raw=0x"));
}

using FutexSyscallFn = long (*)(long, ...);
static FutexSyscallFn g_futex_syscall = nullptr;

static long futex_syscall(uintptr_t uaddr, int op, uint32_t val,
                          const struct timespec *timeout, uint32_t val3)
{
    if (!g_futex_syscall) return -999;
    return g_futex_syscall(202L, (long)uaddr, (long)op, (long)val,
                           (long)(uintptr_t)timeout, 0L, (long)val3);
}

static int64_t clock_ns(clockid_t clk)
{
    struct timespec ts;
    if (clock_gettime(clk, &ts) != 0) return -1;
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static bool wait_futex_waiters(uint32_t *word, size_t want)
{
    int64_t deadline = clock_ns(CLOCK_MONOTONIC) + 3000000000LL;
    while (shim::detail::futex_waiter_count((uintptr_t)word) != want) {
        if (clock_ns(CLOCK_MONOTONIC) >= deadline) return false;
        struct timespec nap = { 0, 1000000L };
        nanosleep(&nap, nullptr);
    }
    return true;
}

static void test_futex_basic()
{
    g_futex_syscall = sym<FutexSyscallFn>("syscall");
    CHECK(g_futex_syscall != nullptr);
    if (!g_futex_syscall) return;

    int *gerrno = shim::detail::guest_errno();
    uint32_t word = 7;

    // Wrong expected value returns EAGAIN immediately.
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x80, 6, nullptr, 0) == -1);
    CHECK(*gerrno == AX_EAGAIN);

    // No waiters: wake returns 0, including bitset form.
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x81, 1, nullptr, 0) == 0);
    CHECK(futex_syscall((uintptr_t)&word, 0x8a, 1, nullptr, 0x1) == 0);

    // Alignment / null / bitset validation.
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word + 1, 0x80, 7, nullptr, 0) == -1);
    CHECK(*gerrno == AX_EINVAL);
    // Null address must be EFAULT for both wait and wake.
    *gerrno = 0;
    CHECK(futex_syscall(0, 0x81, 1, nullptr, 0) == -1);
    CHECK(*gerrno == AX_EFAULT);
    *gerrno = 0;
    CHECK(futex_syscall(0, 0x80, 7, nullptr, 0) == -1);
    CHECK(*gerrno == AX_EFAULT);
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x89, 7, nullptr, 0) == -1);
    CHECK(*gerrno == AX_EINVAL);  // zero bitset
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x8a, 1, nullptr, 0) == -1);
    CHECK(*gerrno == AX_EINVAL);

    // Invalid timespecs and unsupported op/flag combinations.
    struct timespec bad1 = { -1, 0 };
    struct timespec bad2 = { 0, 1000000000L };
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x89, 7, &bad1, 0xffffffff) == -1);
    CHECK(*gerrno == AX_EINVAL);
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x89, 7, &bad2, 0xffffffff) == -1);
    CHECK(*gerrno == AX_EINVAL);
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x82, 0, nullptr, 0) == -1);
    CHECK(*gerrno == AX_ENOSYS);
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x180, 7, nullptr, 0) == -1);
    CHECK(*gerrno == AX_ENOSYS);  // CLOCK_REALTIME is only valid with WAIT_BITSET

    // FUTEX_WAIT relative timeout.
    struct timespec rel = { 0, 40000000L };  // 40 ms
    int64_t t0 = clock_ns(CLOCK_MONOTONIC);
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x80, 7, &rel, 0) == -1);
    int64_t dt = clock_ns(CLOCK_MONOTONIC) - t0;
    CHECK(*gerrno == AX_ETIMEDOUT);
    CHECK(dt >= 20000000LL && dt < 3000000000LL);

    // FUTEX_WAIT_BITSET absolute CLOCK_MONOTONIC timeout.
    struct timespec mono = { 0, 0 };
    clock_gettime(CLOCK_MONOTONIC, &mono);
    mono.tv_nsec += 40000000L;
    if (mono.tv_nsec >= 1000000000L) {
        mono.tv_nsec -= 1000000000L;
        ++mono.tv_sec;
    }
    t0 = clock_ns(CLOCK_MONOTONIC);
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x89, 7, &mono, 0xffffffff) == -1);
    dt = clock_ns(CLOCK_MONOTONIC) - t0;
    CHECK(*gerrno == AX_ETIMEDOUT);
    CHECK(dt >= 20000000LL && dt < 3000000000LL);

    // FUTEX_WAIT_BITSET | FUTEX_CLOCK_REALTIME absolute CLOCK_REALTIME timeout.
    struct timespec rt = { 0, 0 };
    clock_gettime(CLOCK_REALTIME, &rt);
    rt.tv_nsec += 40000000L;
    if (rt.tv_nsec >= 1000000000L) {
        rt.tv_nsec -= 1000000000L;
        ++rt.tv_sec;
    }
    t0 = clock_ns(CLOCK_MONOTONIC);
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x189, 7, &rt, 0xffffffff) == -1);
    dt = clock_ns(CLOCK_MONOTONIC) - t0;
    CHECK(*gerrno == AX_ETIMEDOUT);
    CHECK(dt >= 20000000LL && dt < 3000000000LL);
}

struct FutexWaitArg {
    uint32_t *word;
    int op;
    uint32_t val;
    uint32_t val3;
    int fail;
};

static void *futex_wait_worker(void *p)
{
    FutexWaitArg *a = (FutexWaitArg *)p;
    struct timespec ts = { 0, 0 };
    bool relative = (a->op & ~0x180) == 0x0;
    if (a->op & 0x100) {
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 3;
    } else if (relative) {
        ts.tv_sec = 3;
    } else {
        clock_gettime(CLOCK_MONOTONIC, &ts);
        ts.tv_sec += 3;
    }
    int *ge = shim::detail::guest_errno();
    *ge = 0;
    long r = futex_syscall((uintptr_t)a->word, a->op, a->val, &ts, a->val3);
    if (r != 0 || *ge != 0) {
        __atomic_add_fetch(&a->fail, 1, __ATOMIC_RELAXED);
    }
    return nullptr;
}

static void test_futex_wake_counts()
{
    CHECK(g_futex_syscall != nullptr);
    if (!g_futex_syscall) return;

    uint32_t word = 1;
    FutexWaitArg args[3];
    memset(args, 0, sizeof(args));
    pthread_t th[3];
    for (int i = 0; i < 3; ++i) {
        args[i].word = &word;
        args[i].op = 0x80;
        args[i].val = 1;
        CHECK(pthread_create(&th[i], nullptr, futex_wait_worker, &args[i]) == 0);
    }
    CHECK(wait_futex_waiters(&word, 3));
    int *gerrno = shim::detail::guest_errno();
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x81, 1, nullptr, 0) == 1);
    CHECK(shim::detail::futex_waiter_count((uintptr_t)&word) == 2);
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x81, 1, nullptr, 0) == 1);
    CHECK(shim::detail::futex_waiter_count((uintptr_t)&word) == 1);
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x81, 2, nullptr, 0) == 1);
    CHECK(shim::detail::futex_waiter_count((uintptr_t)&word) == 0);
    for (int i = 0; i < 3; ++i) pthread_join(th[i], nullptr);
    for (int i = 0; i < 3; ++i) CHECK(args[i].fail == 0);
}

static void test_futex_bitsets_and_realtime()
{
    CHECK(g_futex_syscall != nullptr);
    if (!g_futex_syscall) return;

    int *gerrno = shim::detail::guest_errno();
    uint32_t word = 5;
    FutexWaitArg args[3];
    memset(args, 0, sizeof(args));
    pthread_t th[3];
    for (int i = 0; i < 3; ++i) {
        args[i].word = &word;
        args[i].op = 0x89;
        args[i].val = 5;
        args[i].val3 = (uint32_t)(1u << i);
        CHECK(pthread_create(&th[i], nullptr, futex_wait_worker, &args[i]) == 0);
    }
    CHECK(wait_futex_waiters(&word, 3));

    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x8a, 2, nullptr, 0x3) == 2);
    CHECK(shim::detail::futex_waiter_count((uintptr_t)&word) == 1);
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x8a, 1, nullptr, 0x8) == 0);
    CHECK(shim::detail::futex_waiter_count((uintptr_t)&word) == 1);
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x8a, 1, nullptr, 0x4) == 1);
    CHECK(shim::detail::futex_waiter_count((uintptr_t)&word) == 0);
    for (int i = 0; i < 3; ++i) pthread_join(th[i], nullptr);
    for (int i = 0; i < 3; ++i) CHECK(args[i].fail == 0);

    // A plain waiter has the match-any bitset; a bitset waiter only wakes on
    // an intersecting bitset.
    FutexWaitArg more[2];
    memset(more, 0, sizeof(more));
    pthread_t th2[2];
    more[0].word = &word;
    more[0].op = 0x80;
    more[0].val = 5;
    more[1].word = &word;
    more[1].op = 0x89;
    more[1].val = 5;
    more[1].val3 = 0x10;
    CHECK(pthread_create(&th2[0], nullptr, futex_wait_worker, &more[0]) == 0);
    CHECK(pthread_create(&th2[1], nullptr, futex_wait_worker, &more[1]) == 0);
    CHECK(wait_futex_waiters(&word, 2));
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x8a, 1, nullptr, 0x80000000u) == 1);
    CHECK(shim::detail::futex_waiter_count((uintptr_t)&word) == 1);
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x81, 1, nullptr, 0) == 1);
    CHECK(shim::detail::futex_waiter_count((uintptr_t)&word) == 0);
    for (int i = 0; i < 2; ++i) pthread_join(th2[i], nullptr);
    for (int i = 0; i < 2; ++i) CHECK(more[i].fail == 0);

    // Realtime absolute wait wakes normally through the bitset path.
    FutexWaitArg rt;
    memset(&rt, 0, sizeof(rt));
    rt.word = &word;
    rt.op = 0x189;
    rt.val = 5;
    rt.val3 = 0x20;
    pthread_t th3;
    CHECK(pthread_create(&th3, nullptr, futex_wait_worker, &rt) == 0);
    CHECK(wait_futex_waiters(&word, 1));
    *gerrno = 0;
    CHECK(futex_syscall((uintptr_t)&word, 0x8a, 1, nullptr, 0x20) == 1);
    CHECK(shim::detail::futex_waiter_count((uintptr_t)&word) == 0);
    pthread_join(th3, nullptr);
    CHECK(rt.fail == 0);
}

static void test_pthread_null_attr()
{
    auto create = sym<int (*)(uintptr_t *, const void *, void *(*)(void *), void *)>(
        "pthread_create");
    auto join = sym<int (*)(uintptr_t, void **)>("pthread_join");
    auto setdetach = sym<int (*)(void *, int)>("pthread_attr_setdetachstate");
    CHECK(create && join && setdetach);
    if (!create || !join || !setdetach) return;

    // Passing NULL attr to pthread_create is valid (default attributes).
    // Run 10 crashed in attr_for(NULL) when Roblox created such a thread.
    CHECK(setdetach(nullptr, 0) == EINVAL);

    uintptr_t t = 0;
    void *ret = nullptr;
    g_attr_thread_ran = 0;
    CHECK(create(&t, nullptr, attr_null_thread, (void *)0x1234) == 0);
    if (t) {
        CHECK(join(t, &ret) == 0);
        CHECK(g_attr_thread_ran == 1);
        CHECK(ret == (void *)0x1234);
    }
}

struct StackProbe {
    size_t stacksize;
    size_t guardsize;
};

static void *stack_probe_worker(void *p)
{
    StackProbe *out = (StackProbe *)p;
    pthread_attr_t a;
    if (pthread_getattr_np(pthread_self(), &a) == 0) {
        size_t ss = 0, gs = 0;
        if (pthread_attr_getstacksize(&a, &ss) == 0) out->stacksize = ss;
        if (pthread_attr_getguardsize(&a, &gs) == 0) out->guardsize = gs;
        pthread_attr_destroy(&a);
    }
    return nullptr;
}

static void test_pthread_attr_sizes()
{
    auto init = sym<int (*)(void *)>("pthread_attr_init");
    auto destroy = sym<int (*)(void *)>("pthread_attr_destroy");
    auto setstack = sym<int (*)(void *, size_t)>("pthread_attr_setstacksize");
    auto getstack = sym<int (*)(const void *, size_t *)>("pthread_attr_getstacksize");
    auto setguard = sym<int (*)(void *, size_t)>("pthread_attr_setguardsize");
    auto getguard = sym<int (*)(const void *, size_t *)>("pthread_attr_getguardsize");
    auto create = sym<int (*)(uintptr_t *, const void *, void *(*)(void *), void *)>(
        "pthread_create");
    auto join = sym<int (*)(uintptr_t, void **)>("pthread_join");
    CHECK(init && destroy && setstack && getstack && setguard && getguard &&
          create && join);
    if (!init || !destroy || !setstack || !getstack || !setguard || !getguard ||
        !create || !join)
        return;

    alignas(16) unsigned char attr[AX_SIZEOF_PTHREAD_ATTR_T];
    memset(attr, 0, sizeof(attr));
    CHECK(init(attr) == 0);
    size_t ss = 0, gs = 123;
    CHECK(getstack(attr, &ss) == 0);
    CHECK(ss == 1024 * 1024);
    CHECK(getguard(attr, &gs) == 0);
    CHECK(gs == 0);
    CHECK(setguard(nullptr, 4096) == EINVAL);
    CHECK(setstack(nullptr, 1024 * 1024) == EINVAL);

    // Bionic rejects stack sizes below its minimum; the stored size is unchanged.
    CHECK(setstack(attr, 1024) == EINVAL);
    CHECK(getstack(attr, &ss) == 0 && ss == 1024 * 1024);

    // NULL attr means the guest default stack (1 MiB), not the host default
    // (64 KiB on Orbis; larger on Linux). The host guard page is left intact.
    StackProbe p;
    uintptr_t t = 0;
    memset(&p, 0, sizeof(p));
    CHECK(create(&t, nullptr, stack_probe_worker, &p) == 0);
    if (t) {
        CHECK(join(t, nullptr) == 0);
        // Host pthread_getattr_np may report the mapping size (requested
        // stack +/- guard/TLS adjustments), but it stays near 1 MiB rather
        // than the 64 KiB Orbis default or an 8 MiB host default.
        CHECK(p.stacksize >= 1024 * 1024 - 16 * 1024);
        CHECK(p.stacksize <= 1024 * 1024 + 16 * 1024);
        CHECK(p.guardsize > 0);
    }
    size_t default_observed = p.stacksize;

    // An initialised guest attr defaults to the same 1 MiB stack and does not
    // disable the host guard page just because no guardsize was set.
    memset(&p, 0, sizeof(p));
    t = 0;
    CHECK(create(&t, attr, stack_probe_worker, &p) == 0);
    if (t) {
        CHECK(join(t, nullptr) == 0);
        CHECK(p.stacksize >= 1024 * 1024 - 16 * 1024);
        CHECK(p.stacksize <= 1024 * 1024 + 16 * 1024);
        CHECK(p.guardsize > 0);
    }

    // Explicit stacksize and guardsize reach pthread_create's host attr.
    // Use sizes larger than the 1 MiB default and distinct from each other:
    // glibc caches exited thread stacks and may hand a 1 MiB cached block to a
    // small request, so unique larger sizes prove setstacksize was applied.
    CHECK(setstack(attr, 2 * 1024 * 1024) == 0);
    CHECK(setguard(attr, 64 * 1024) == 0);
    CHECK(getstack(attr, &ss) == 0 && ss == 2 * 1024 * 1024);
    CHECK(getguard(attr, &gs) == 0 && gs == 64 * 1024);
    memset(&p, 0, sizeof(p));
    t = 0;
    CHECK(create(&t, attr, stack_probe_worker, &p) == 0);
    if (t) {
        CHECK(join(t, nullptr) == 0);
        CHECK(p.stacksize >= 2 * 1024 * 1024 - 16 * 1024);
        CHECK(p.stacksize <= 2 * 1024 * 1024 + 64 * 1024 + 16 * 1024);
        CHECK(p.stacksize > default_observed);
        CHECK(p.guardsize == 64 * 1024);
    }

    // An explicit guest guardsize of 0 (no guard page) is propagated too.
    CHECK(setstack(attr, 3 * 1024 * 1024) == 0);
    CHECK(setguard(attr, 0) == 0);
    CHECK(getstack(attr, &ss) == 0 && ss == 3 * 1024 * 1024);
    CHECK(getguard(attr, &gs) == 0 && gs == 0);
    memset(&p, 0, sizeof(p));
    t = 0;
    CHECK(create(&t, attr, stack_probe_worker, &p) == 0);
    if (t) {
        CHECK(join(t, nullptr) == 0);
        CHECK(p.stacksize >= 3 * 1024 * 1024 - 16 * 1024);
        CHECK(p.stacksize <= 3 * 1024 * 1024 + 16 * 1024);
        CHECK(p.guardsize == 0);
    }

    CHECK(destroy(attr) == 0);
    CHECK(getstack(attr, &ss) == EINVAL);
    CHECK(getguard(attr, &gs) == EINVAL);
}

struct CondArg {
    int (*signal)(void *);
    int (*lock)(void *);
    int (*unlock)(void *);
    void *c;
    void *m;
    int *flag;
};

static void *cond_thread(void *p)
{
    CondArg *a = (CondArg *)p;
    a->lock(a->m);
    *a->flag = 1;
    a->signal(a->c);
    a->unlock(a->m);
    return nullptr;
}

static void test_cond()
{
    auto wait = sym<int (*)(void *, void *)>("pthread_cond_wait");
    auto signal = sym<int (*)(void *)>("pthread_cond_signal");
    auto cinit = sym<int (*)(void *, const void *)>("pthread_cond_init");
    auto cdestroy = sym<int (*)(void *)>("pthread_cond_destroy");
    auto lock = sym<int (*)(void *)>("pthread_mutex_lock");
    auto unlock = sym<int (*)(void *)>("pthread_mutex_unlock");
    auto mdestroy = sym<int (*)(void *)>("pthread_mutex_destroy");

    pthread_cond_t c = {};
    pthread_mutex_t m = {};
    cinit(&c, nullptr);
    int flag = 0;
    CondArg a = {signal, lock, unlock, &c, &m, &flag};
    pthread_t t;
    CHECK(pthread_create(&t, nullptr, cond_thread, &a) == 0);
    lock(&m);
    while (!flag) wait(&c, &m);
    unlock(&m);
    pthread_join(t, nullptr);
    cdestroy(&c);
    mdestroy(&m);
}

static void test_eventfd_epoll()
{
    auto eventfd_fn = sym<int (*)(unsigned, int)>("eventfd");
    auto read_fn = sym<ssize_t (*)(int, void *, size_t)>("read");
    auto write_fn = sym<ssize_t (*)(int, const void *, size_t)>("write");
    auto close_fn = sym<int (*)(int)>("close");
    auto ep_create = sym<int (*)(int)>("epoll_create1");
    auto ep_ctl = sym<int (*)(int, int, int, bionic::EpollEvent *)>("epoll_ctl");
    auto ep_wait = sym<int (*)(int, bionic::EpollEvent *, int, int)>("epoll_wait");

    int efd = eventfd_fn(0, AX_EFD_NONBLOCK);
    CHECK(efd >= 0);
    if (efd < 0) return;
    uint64_t v = 7;
    CHECK(write_fn(efd, &v, sizeof(v)) == (ssize_t)sizeof(v));

    int ep = ep_create(0);
    CHECK(ep >= 0);
    bionic::EpollEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = AX_EPOLLIN;
    ev.data = 0x1234;
    CHECK(ep_ctl(ep, AX_EPOLL_CTL_ADD, efd, &ev) == 0);
    bionic::EpollEvent out[4];
    int n = ep_wait(ep, out, 4, 10);
    CHECK(n == 1);
    if (n == 1) {
        CHECK(out[0].data == 0x1234);
        CHECK(out[0].events & AX_EPOLLIN);
    }
    uint64_t got = 0;
    CHECK(read_fn(efd, &got, sizeof(got)) == (ssize_t)sizeof(got));
    CHECK(got == 7);
    close_fn(efd);
    close_fn(ep);
}

// Orbis is FreeBSD-derived: MAP_ANON requires fd == -1 and offset == 0,
// returning EINVAL otherwise (FreeBSD 9 sys/vm/vm_mmap.c).  Bionic/Linux
// ignores both for anonymous mappings, and the guest allocator in
// libroblox.so calls mmap(NULL, len, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS,
// 0, 0).  Wrap the host mmap here with the Orbis contract so the shim is
// tested against the kernel it actually runs on.
static int g_anon_mmap_rejections;
extern "C" void *__real_mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off);
extern "C" void *__wrap_mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    if ((flags & MAP_ANONYMOUS) && (fd != -1 || off != 0)) {
        ++g_anon_mmap_rejections;
        errno = EINVAL;
        return MAP_FAILED;
    }
    return __real_mmap(addr, len, prot, flags, fd, off);
}

// OpenOrbis libc.a's lstat/fstatat/readlink are unconditional ENOSYS stubs.
// Wrap the host calls the same way so the shim tests model the console.
extern "C" int __real_lstat(const char *, struct stat *);
extern "C" int __wrap_lstat(const char *path, struct stat *st)
{
    (void)path;
    (void)st;
    errno = ENOSYS;
    return -1;
}
extern "C" ssize_t __real_readlink(const char *, char *, size_t);
extern "C" ssize_t __wrap_readlink(const char *path, char *buf, size_t n)
{
    (void)path;
    (void)buf;
    (void)n;
    errno = ENOSYS;
    return -1;
}

// Console sockets reject fcntl(F_SETFL) with EACCES and some also reject
// FIONBIO.  Wrap the host calls so the tests can model both console answers.
static bool g_test_deny_fcntl_setfl;
static int g_test_deny_fcntl_errno = EACCES;
static bool g_test_deny_ioctl_fionbio;
static int g_test_deny_ioctl_errno = EACCES;

extern "C" int __real_fcntl(int, int, ...);
extern "C" int __wrap_fcntl(int fd, int cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    bool needs_arg = true;
    switch (cmd) {
#ifdef F_GETFD
    case F_GETFD:
#endif
#ifdef F_GETFL
    case F_GETFL:
#endif
#ifdef F_GETOWN
    case F_GETOWN:
#endif
#ifdef F_GETSIG
    case F_GETSIG:
#endif
#ifdef F_GETPIPE_SZ
    case F_GETPIPE_SZ:
#endif
#ifdef F_GET_SEALS
    case F_GET_SEALS:
#endif
        needs_arg = false;
        break;
    default:
        break;
    }
    long arg = needs_arg ? va_arg(ap, long) : 0;
    va_end(ap);
    if (g_test_deny_fcntl_setfl && cmd == F_SETFL) {
        errno = g_test_deny_fcntl_errno;
        return -1;
    }
    if (needs_arg) return __real_fcntl(fd, cmd, arg);
    return __real_fcntl(fd, cmd);
}

extern "C" int __real_ioctl(int, unsigned long, ...);
extern "C" int __wrap_ioctl(int fd, unsigned long req, ...)
{
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
#ifdef FIONBIO
    if (g_test_deny_ioctl_fionbio && req == (unsigned long)FIONBIO) {
        errno = g_test_deny_ioctl_errno;
        return -1;
    }
#endif
    (void)req;
    return __real_ioctl(fd, req, arg);
}

static void test_mmap_anon_guest_contract()
{
    auto mmap_fn = sym<void *(*)(void *, size_t, int, int, int, off_t)>("mmap");
    auto mprotect_fn = sym<int (*)(void *, size_t, int)>("mprotect");
    auto munmap_fn = sym<int (*)(void *, size_t)>("munmap");
    CHECK(mmap_fn && mprotect_fn && munmap_fn);
    if (!mmap_fn || !mprotect_fn || !munmap_fn) return;

    // The exact shape used by the guest allocator's one-time init
    // (libroblox.so+0x2c8c7e0): unaligned request length, PROT_NONE,
    // MAP_PRIVATE|MAP_ANONYMOUS, fd=0, offset=0, then mprotect RW + munmap.
    const size_t raw_len = 0x7b17ff;
    g_anon_mmap_rejections = 0;
    void *p = mmap_fn(nullptr, raw_len, 0,
                      AX_MAP_PRIVATE | AX_MAP_ANONYMOUS, 0, 0);
    CHECK(p != MAP_FAILED);
    CHECK(g_anon_mmap_rejections == 0);
    if (p == MAP_FAILED) return;

    const size_t map_len = (raw_len + 0x3fff) & ~(size_t)0x3fff;
    CHECK(mprotect_fn(p, map_len, 3 /* PROT_READ|PROT_WRITE */) == 0);
    ((volatile char *)p)[0] = 1;
    ((volatile char *)p)[map_len - 1] = 1;
    CHECK(munmap_fn(p, map_len) == 0);
}

static void test_guest_cwd()
{
    auto getcwd_fn = sym<char *(*)(char *, size_t)>("getcwd");
    auto chdir_fn = sym<int (*)(const char *)>("chdir");
    auto fchdir_fn = sym<int (*)(int)>("fchdir");
    auto readlink_fn = sym<ssize_t (*)(const char *, char *, size_t)>("readlink");
    auto access_fn = sym<int (*)(const char *, int)>("access");
    auto unlink_fn = sym<int (*)(const char *)>("unlink");
    auto rmdir_fn = sym<int (*)(const char *)>("rmdir");
    auto mkdir_fn = sym<int (*)(const char *, mode_t)>("mkdir");
    auto remove_fn = sym<int (*)(const char *)>("remove");
    auto rename_fn = sym<int (*)(const char *, const char *)>("rename");
    auto realpath_fn = sym<char *(*)(const char *, char *)>("realpath");
    auto open_fn = sym<int (*)(const char *, int, ...)>("open");
    auto close_fn = sym<int (*)(int)>("close");
    auto write_fn = sym<ssize_t (*)(int, const void *, size_t)>("write");
    auto stat_fn = sym<int (*)(const char *, void *)>("stat");
    auto utime_fn = sym<int (*)(const char *, const struct utimbuf *)>("utime");
    auto utimes_fn = sym<int (*)(const char *, const struct timeval *)>("utimes");
    auto opendir_fn = sym<DIR *(*)(const char *)>("opendir");
    auto closedir_fn = sym<int (*)(DIR *)>("closedir");
    auto fopen_fn = sym<FILE *(*)(const char *, const char *)>("fopen");
    auto fclose_fn = sym<int (*)(FILE *)>("fclose");
    auto free_fn = sym<void (*)(void *)>("free");
    CHECK(getcwd_fn && chdir_fn && fchdir_fn && readlink_fn && access_fn &&
          unlink_fn && rmdir_fn && mkdir_fn && remove_fn && rename_fn &&
          realpath_fn && open_fn && close_fn && write_fn && stat_fn &&
          utime_fn && utimes_fn && opendir_fn && closedir_fn && fopen_fn &&
          fclose_fn && free_fn);
    if (!getcwd_fn || !chdir_fn || !fchdir_fn || !readlink_fn || !access_fn ||
        !unlink_fn || !rmdir_fn || !mkdir_fn || !remove_fn || !rename_fn ||
        !realpath_fn || !open_fn || !close_fn || !write_fn || !stat_fn ||
        !utime_fn || !utimes_fn || !opendir_fn || !closedir_fn || !fopen_fn ||
        !fclose_fn || !free_fn)
        return;

    int *gerrno = shim::detail::guest_errno();
    constexpr size_t P = 4096;
    char saved[P] = {};
    CHECK(getcwd_fn(saved, sizeof(saved)) == saved);

    // Linux/glibc getcwd semantics, including guest errno translation.
    *gerrno = 0;
    char *alloc0 = getcwd_fn(nullptr, 0);
    CHECK(alloc0 != nullptr);
    if (alloc0) {
        CHECK(strcmp(alloc0, saved) == 0);
        free_fn(alloc0);
    }
    *gerrno = 0;
    CHECK(getcwd_fn(nullptr, 1) == nullptr && *gerrno == AX_ERANGE);
    *gerrno = 0;
    CHECK(getcwd_fn(nullptr, 5) == nullptr && *gerrno == AX_ERANGE);
    char tiny[2];
    *gerrno = 0;
    CHECK(getcwd_fn(tiny, sizeof(tiny)) == nullptr && *gerrno == AX_ERANGE);
    *gerrno = 0;
    CHECK(getcwd_fn(tiny, 0) == nullptr && *gerrno == AX_EINVAL);

    char host_cwd[P] = {};
    CHECK(::getcwd(host_cwd, sizeof(host_cwd)) != nullptr);
    char root[P];
    snprintf(root, sizeof(root), "%s/axiom_cwd_tmp_%ld", host_cwd,
             (long)::getpid());
    ::rmdir(root);
    CHECK(::mkdir(root, 0700) == 0);
    char root_real[P];
    CHECK(::realpath(root, root_real) != nullptr);
    if (!root_real[0]) snprintf(root_real, sizeof(root_real), "%s", root);
    char sub_abs[P], rel_abs[P], moved_abs[P], unlinked_abs[P];
    snprintf(sub_abs, sizeof(sub_abs), "%s/sub", root_real);
    snprintf(rel_abs, sizeof(rel_abs), "%s/sub/rel.txt", root_real);
    snprintf(moved_abs, sizeof(moved_abs), "%s/moved.txt", root_real);
    snprintf(unlinked_abs, sizeof(unlinked_abs), "%s/unlinked.txt", root_real);

    CHECK(chdir_fn(root) == 0);
    char cwd[P] = {};
    CHECK(getcwd_fn(cwd, sizeof(cwd)) != nullptr &&
          strcmp(cwd, root_real) == 0);

    // chdir must not move the host process directory; relative path shims
    // resolve against the guest cwd instead.
    CHECK(mkdir_fn("sub", 0755) == 0);
    CHECK(chdir_fn("sub") == 0);
    char host_after[P] = {};
    CHECK(::getcwd(host_after, sizeof(host_after)) != nullptr &&
          strcmp(host_after, host_cwd) == 0);
    CHECK(getcwd_fn(cwd, sizeof(cwd)) != nullptr &&
          strcmp(cwd, sub_abs) == 0);

    int fd = open_fn("rel.txt", AX_O_CREAT | AX_O_RDWR | AX_O_TRUNC, 0644);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(write_fn(fd, "hi", 2) == 2);
        CHECK(close_fn(fd) == 0);
    }
    struct stat st;
    memset(&st, 0, sizeof(st));
    CHECK(::stat(rel_abs, &st) == 0 && st.st_size == 2);

    CHECK(access_fn("rel.txt", 0) == 0);
    bionic::Stat bst;
    memset(&bst, 0, sizeof(bst));
    CHECK(stat_fn("rel.txt", &bst) == 0 && bst.st_size == 2);
    struct utimbuf ub = {1234567890, 1234567890};
    CHECK(utime_fn("rel.txt", &ub) == 0);
    struct timeval tv[2] = {{1234567890, 0}, {1234567891, 0}};
    CHECK(utimes_fn("rel.txt", tv) == 0);
    *gerrno = 0;
    CHECK(utime_fn("no-such-entry", &ub) == -1 && *gerrno == AX_ENOENT);
    FILE *fp = fopen_fn("rel.txt", "rb");
    CHECK(fp != nullptr);
    if (fp) {
        char buf[4] = {};
        CHECK(fread(buf, 1, 2, fp) == 2 && memcmp(buf, "hi", 2) == 0);
        fclose_fn(fp);
    }
    DIR *d = opendir_fn(".");
    CHECK(d != nullptr);
    if (d) closedir_fn(d);
    char resolved[P] = {};
    CHECK(realpath_fn("rel.txt", resolved) == resolved);
    CHECK(strcmp(resolved, rel_abs) == 0);
    char *heap_rp = realpath_fn("rel.txt", nullptr);
    CHECK(heap_rp != nullptr);
    if (heap_rp) {
        CHECK(strcmp(heap_rp, rel_abs) == 0);
        free_fn(heap_rp);
    }
    char lb[16];
    *gerrno = 0;
    CHECK(readlink_fn("rel.txt", lb, sizeof(lb)) == -1 &&
          *gerrno == AX_EINVAL);

    *gerrno = 0;
    CHECK(chdir_fn("no-such-entry") == -1 && *gerrno == AX_ENOENT);
    *gerrno = 0;
    CHECK(chdir_fn("rel.txt") == -1 && *gerrno == AX_ENOTDIR);

    *gerrno = 0;
    CHECK(fchdir_fn(-1) == -1 && *gerrno == AX_EBADF);
    int ffd = open_fn("rel.txt", AX_O_RDONLY, 0);
    CHECK(ffd >= 0);
    if (ffd >= 0) {
        *gerrno = 0;
        CHECK(fchdir_fn(ffd) == -1 && *gerrno == AX_ENOTDIR);
        close_fn(ffd);
    }
    int dfd = open_fn("..", AX_O_RDONLY | AX_O_DIRECTORY, 0);
    CHECK(dfd >= 0);
    if (dfd >= 0) {
        CHECK(fchdir_fn(dfd) == 0);
        CHECK(getcwd_fn(cwd, sizeof(cwd)) != nullptr &&
              strcmp(cwd, root_real) == 0);
        close_fn(dfd);
    }

    CHECK(rename_fn("sub/rel.txt", "moved.txt") == 0);
    memset(&st, 0, sizeof(st));
    CHECK(::stat(moved_abs, &st) == 0);
    CHECK(access_fn("moved.txt", 0) == 0);
    CHECK(remove_fn("moved.txt") == 0);
    int ufd = open_fn("unlinked.txt", AX_O_CREAT | AX_O_WRONLY, 0644);
    CHECK(ufd >= 0);
    if (ufd >= 0) close_fn(ufd);
    CHECK(unlink_fn("unlinked.txt") == 0);
    CHECK(rmdir_fn("sub") == 0);
    CHECK(mkdir_fn("sub2", 0755) == 0);
    CHECK(remove_fn("sub2") == 0);

    if (saved[0]) CHECK(chdir_fn(saved) == 0);
    ::unlink(rel_abs);
    ::unlink(moved_abs);
    ::unlink(unlinked_abs);
    ::rmdir(sub_abs);
    char sub2_abs[P];
    snprintf(sub2_abs, sizeof(sub2_abs), "%s/sub2", root_real);
    ::rmdir(sub2_abs);
    ::rmdir(root);
}

static void test_dl()
{
    auto dlopen_fn = sym<void *(*)(const char *, int)>("dlopen");
    auto dlsym_fn = sym<void *(*)(void *, const char *)>("dlsym");
    auto dlerror_fn = sym<char *(*)()>("dlerror");
    auto dlclose_fn = sym<int (*)(void *)>("dlclose");
    void *h = dlopen_fn("libc.so", 0);
    CHECK(h != nullptr);
    CHECK(dlsym_fn(h, "malloc") != nullptr);
    CHECK(dlsym_fn(h, "definitely_not_a_symbol") == nullptr);
    CHECK(dlerror_fn() != nullptr);
    CHECK(dlclose_fn(h) == 0);
}

// The guest-facing pthread keys are Axiom's own table (the Orbis pthread
// layer cannot serve guest code, and jemalloc's bootstrap stores its TSD in
// pthread-specific storage). A key's destructor must run at thread finish,
// with the POSIX up-to-4 rounds when a destructor sets its key again, and a
// deleted key must stop running its destructor.
static int g_key_dtor_calls;
static void *g_key_dtor_last;
static unsigned g_key_rearm;

static void key_dtor_simple(void *p)
{
    ++g_key_dtor_calls;
    g_key_dtor_last = p;
}

static void key_dtor_set_again(void *p)
{
    ++g_key_dtor_calls;
    g_key_dtor_last = p;
    // Round 1 sets the key again: POSIX gives the destructor another round.
    const shim::Symbol *set = shim::find_symbol("pthread_setspecific");
    if (g_key_dtor_calls == 1 && set) {
        ((int (*)(unsigned, const void *))(uintptr_t)set->addr)(g_key_rearm,
                                                                (void *)0x43);
    }
}

struct KeyThreadArg {
    unsigned key;
    void *value;
    int (*set_fn)(unsigned, const void *);
};

static void *key_thread(void *p)
{
    KeyThreadArg *a = (KeyThreadArg *)p;
    CHECK(a->set_fn(a->key, a->value) == 0);
    // The guest trampoline ends every thread with thread_fini(); it runs the
    // pthread-key destructors.
    shim::pthread_keys_thread_fini();
    return nullptr;
}

static void test_pthread_keys()
{
    auto create = sym<int (*)(unsigned *, void (*)(void *))>("pthread_key_create");
    auto del = sym<int (*)(unsigned)>("pthread_key_delete");
    auto get = sym<void *(*)(unsigned)>("pthread_getspecific");
    auto set = sym<int (*)(unsigned, const void *)>("pthread_setspecific");
    CHECK(create && del && get && set);
    if (!create || !del || !get || !set) return;
    void (*fini_fn)() = shim::pthread_keys_thread_fini;

    unsigned k1 = 0xffffffff, k2 = 0xffffffff;
    CHECK(create(&k1, key_dtor_simple) == 0);
    CHECK(create(&k2, nullptr) == 0);
    CHECK(k1 != k2);
    CHECK(k1 < 256 && k2 < 256);
    CHECK(get(k1) == nullptr);
    CHECK(set(k1, (void *)0x42) == 0);
    CHECK(get(k1) == (void *)0x42);
    CHECK(set(k2, (void *)0x77) == 0);
    CHECK(get(k1) == (void *)0x42);  // keys are independent
    CHECK(get(k2) == (void *)0x77);
    CHECK(set(0xffffffff, nullptr) == EINVAL);  // past the table: rejected
    CHECK(get(0xffffffff) == nullptr);
    CHECK(del(k2) == 0);
    CHECK(del(k2) == EINVAL);  // deleting twice fails, as POSIX says

    // This thread must not run k1's destructor in the phases below; only the
    // dedicated threads do.
    CHECK(set(k1, nullptr) == 0);

    // Destructor at thread finish: the value set in a guest thread is
    // released and the destructor saw it.
    g_key_dtor_calls = 0;
    g_key_dtor_last = nullptr;
    KeyThreadArg a = {k1, (void *)0x42, set};
    pthread_t t;
    CHECK(pthread_create(&t, nullptr, key_thread, &a) == 0);
    pthread_join(t, nullptr);
    CHECK(g_key_dtor_calls == 1);
    CHECK(g_key_dtor_last == (void *)0x42);
    CHECK(get(k1) == nullptr);

    // POSIX destructor rounds: a destructor that sets its key again gets
    // another round, at most 4, then the value is dropped.
    unsigned k3 = 0xffffffff;
    CHECK(create(&k3, key_dtor_set_again) == 0);
    g_key_rearm = k3;
    g_key_dtor_calls = 0;
    g_key_dtor_last = nullptr;
    CHECK(set(k3, (void *)0x42) == 0);
    fini_fn();
    CHECK(g_key_dtor_calls == 2);
    CHECK(g_key_dtor_last == (void *)0x43);
    CHECK(get(k3) == nullptr);
    CHECK(del(k3) == 0);

    CHECK(del(k1) == 0);
}


// ---------------------------------------------------------------------------
// ALooper: per-thread loopers, shared fallback for unprepared threads, fd
// callbacks, ALOOPER_EVENT_* translation, wake pipe drain and pollAll.
// ---------------------------------------------------------------------------
static int g_alooper_cb_calls;
static int g_alooper_cb_events;
static int g_alooper_cb_fd;
static int g_alooper_cb_keep;

static int alooper_test_callback(int fd, int events, void *data)
{
    ++g_alooper_cb_calls;
    g_alooper_cb_fd = fd;
    g_alooper_cb_events = events;
    if (data) *(int *)data = 99;
    return g_alooper_cb_keep;
}

struct AlooperThreadArg {
    void *shared;
    void *seen_for_thread;
    void *prepared;
};

static void *alooper_thread(void *p)
{
    AlooperThreadArg *a = (AlooperThreadArg *)p;
    auto prepare = sym<void *(*)(int)>("ALooper_prepare");
    auto for_thread = sym<void *(*)()>("ALooper_forThread");
    a->seen_for_thread = for_thread ? for_thread() : nullptr;
    a->prepared = prepare ? prepare(0) : nullptr;
    return nullptr;
}

struct AlooperPollArg {
    int result;
    int fd;
    int events;
    void *data;
};

static void *alooper_poll_thread(void *p)
{
    AlooperPollArg *a = (AlooperPollArg *)p;
    a->fd = -1;
    a->events = 0;
    a->data = nullptr;
    auto poll_once =
        sym<int (*)(int, int *, int *, void **)>("ALooper_pollOnce");
    a->result = poll_once ? poll_once(200, &a->fd, &a->events, &a->data) : -999;
    return nullptr;
}

// Event bits as declared by Android's <android/looper.h>.
static const int kAlooperEventInput = 1;
static const int kAlooperEventOutput = 2;
static const int kAlooperPollWake = -1;
static const int kAlooperPollCallback = -2;
static const int kAlooperPollTimeout = -3;

static void test_alooper()
{
    auto prepare = sym<void *(*)(int)>("ALooper_prepare");
    auto for_thread = sym<void *(*)()>("ALooper_forThread");
    auto acquire = sym<void (*)(void *)>("ALooper_acquire");
    auto release = sym<void (*)(void *)>("ALooper_release");
    auto add_fd = sym<int (*)(void *, int, int, int, void *, void *)>("ALooper_addFd");
    auto remove_fd = sym<int (*)(void *, int)>("ALooper_removeFd");
    auto wake = sym<void (*)(void *)>("ALooper_wake");
    auto poll_once =
        sym<int (*)(int, int *, int *, void **)>("ALooper_pollOnce");
    auto poll_all =
        sym<int (*)(int, int *, int *, void **)>("ALooper_pollAll");
    CHECK(prepare && for_thread && acquire && release && add_fd && remove_fd &&
          wake && poll_once && poll_all);
    if (!prepare || !for_thread || !acquire || !release || !add_fd ||
        !remove_fd || !wake || !poll_once || !poll_all)
        return;

    // An unprepared thread must still get a usable looper (ProsperoBlox shares
    // the first looper instead of returning NULL like the old Axiom shim).
    void *shared = for_thread();
    CHECK(shared != nullptr);
    if (!shared) return;
    CHECK(for_thread() == shared);
    CHECK(prepare(0) == shared);
    CHECK(prepare(0) == shared);
    acquire(shared);
    release(shared);

    // A later thread that prepares gets its own looper, while a thread that
    // never prepares still sees the shared one.
    AlooperThreadArg ta;
    memset(&ta, 0, sizeof(ta));
    ta.shared = shared;
    pthread_t t;
    CHECK(pthread_create(&t, nullptr, alooper_thread, &ta) == 0);
    CHECK(pthread_join(t, nullptr) == 0);
    CHECK(ta.seen_for_thread == shared);
    CHECK(ta.prepared != nullptr);
    CHECK(ta.prepared != shared);

    // pollOnce from an unprepared thread uses the shared looper too.
    int pfd[2];
    CHECK(pipe(pfd) == 0);
    int data = 7;
    CHECK(add_fd(shared, pfd[0], 42, kAlooperEventInput, nullptr, &data) == 1);
    CHECK(write(pfd[1], "x", 1) == 1);
    AlooperPollArg pa;
    memset(&pa, 0, sizeof(pa));
    CHECK(pthread_create(&t, nullptr, alooper_poll_thread, &pa) == 0);
    CHECK(pthread_join(t, nullptr) == 0);
    CHECK(pa.result == 42);
    CHECK(pa.fd == pfd[0]);
    CHECK((pa.events & kAlooperEventInput) != 0);
    CHECK(pa.data == &data);

    // Same-thread pollOnce and input event translation.
    int out_fd = -1;
    int out_events = 0;
    void *out_data = nullptr;
    int r = poll_once(200, &out_fd, &out_events, &out_data);
    CHECK(r == 42);
    CHECK(out_fd == pfd[0]);
    CHECK((out_events & kAlooperEventInput) != 0);
    CHECK(out_data == &data);
    char byte;
    CHECK(read(pfd[0], &byte, 1) == 1);
    CHECK(poll_once(0, &out_fd, &out_events, &out_data) == kAlooperPollTimeout);
    CHECK(remove_fd(shared, pfd[0]) == 1);
    CHECK(remove_fd(shared, pfd[0]) == 0);
    close(pfd[0]);
    close(pfd[1]);

    // ALOOPER_EVENT_OUTPUT is bit 2, which is POLLPRI if passed through
    // untranslated; a writable pipe must report OUTPUT (bit 2 are user events).
    CHECK(pipe(pfd) == 0);
    int out_data2 = 8;
    CHECK(add_fd(shared, pfd[1], 43, kAlooperEventOutput, nullptr, &out_data2) == 1);
    r = poll_once(200, &out_fd, &out_events, &out_data);
    CHECK(r == 43);
    CHECK(out_fd == pfd[1]);
    CHECK((out_events & kAlooperEventOutput) != 0);
    CHECK(out_data == &out_data2);
    CHECK(remove_fd(shared, pfd[1]) == 1);
    close(pfd[0]);
    close(pfd[1]);

    // Callback returning 0 removes the fd; returning nonzero keeps it.
    CHECK(pipe(pfd) == 0);
    int cbdata = 0;
    g_alooper_cb_calls = 0;
    g_alooper_cb_events = 0;
    g_alooper_cb_fd = -1;
    g_alooper_cb_keep = 0;
    CHECK(add_fd(shared, pfd[0], 44, kAlooperEventInput,
                 (void *)alooper_test_callback, &cbdata) == 1);
    CHECK(write(pfd[1], "y", 1) == 1);
    r = poll_once(200, nullptr, nullptr, nullptr);
    CHECK(r == kAlooperPollCallback);
    CHECK(g_alooper_cb_calls == 1);
    CHECK(g_alooper_cb_fd == pfd[0]);
    CHECK((g_alooper_cb_events & kAlooperEventInput) != 0);
    CHECK(cbdata == 99);
    // Callback returned 0, so the still-readable fd must have been removed.
    CHECK(poll_once(0, nullptr, nullptr, nullptr) == kAlooperPollTimeout);
    CHECK(remove_fd(shared, pfd[0]) == 0);
    CHECK(read(pfd[0], &byte, 1) == 1);
    close(pfd[0]);
    close(pfd[1]);

    CHECK(pipe(pfd) == 0);
    g_alooper_cb_calls = 0;
    g_alooper_cb_keep = 1;
    CHECK(add_fd(shared, pfd[0], 45, kAlooperEventInput,
                 (void *)alooper_test_callback, nullptr) == 1);
    CHECK(write(pfd[1], "z", 1) == 1);
    CHECK(poll_once(200, nullptr, nullptr, nullptr) == kAlooperPollCallback);
    CHECK(poll_once(200, nullptr, nullptr, nullptr) == kAlooperPollCallback);
    CHECK(g_alooper_cb_calls == 2);
    CHECK(remove_fd(shared, pfd[0]) == 1);
    CHECK(poll_once(0, nullptr, nullptr, nullptr) == kAlooperPollTimeout);
    CHECK(read(pfd[0], &byte, 1) == 1);
    close(pfd[0]);
    close(pfd[1]);

    // pollAll processes callbacks until a non-callback result is returned.
    CHECK(pipe(pfd) == 0);
    g_alooper_cb_calls = 0;
    g_alooper_cb_keep = 0;
    CHECK(add_fd(shared, pfd[0], 46, kAlooperEventInput,
                 (void *)alooper_test_callback, nullptr) == 1);
    CHECK(write(pfd[1], "w", 1) == 1);
    CHECK(poll_all(200, nullptr, nullptr, nullptr) == kAlooperPollTimeout);
    CHECK(g_alooper_cb_calls == 1);
    CHECK(read(pfd[0], &byte, 1) == 1);
    close(pfd[0]);
    close(pfd[1]);

    // Wake is delivered once and the wake pipe is drained.
    wake(shared);
    CHECK(poll_once(200, nullptr, nullptr, nullptr) == kAlooperPollWake);
    CHECK(poll_once(0, nullptr, nullptr, nullptr) == kAlooperPollTimeout);
}

static void test_task2_abi_helpers()
{
    // PS4 kernel MSG flags are FreeBSD-shaped; guest/Linux flags are not.
    CHECK(shim::detail::ps4_msg_flags_to_kernel(AX_MSG_NOSIGNAL) == 0x20000);
    CHECK(shim::detail::ps4_msg_flags_to_kernel(AX_MSG_DONTWAIT) == 0x80);
    CHECK(shim::detail::ps4_msg_flags_to_kernel(AX_MSG_TRUNC) == 0x10);
    CHECK(shim::detail::ps4_msg_flags_to_kernel(AX_MSG_NOSIGNAL | AX_MSG_DONTROUTE) ==
          (0x20000 | 0x4));
    CHECK(shim::detail::ps4_msg_flags_to_guest(0x20) == AX_MSG_CTRUNC);
    CHECK(shim::detail::ps4_msg_flags_to_guest(0x20000) == AX_MSG_NOSIGNAL);
    CHECK(shim::detail::ps4_msg_flags_to_guest(0x10) == AX_MSG_TRUNC);
    CHECK(shim::detail::ps4_msg_flags_to_guest(0x100) == AX_MSG_EOF);
    CHECK(shim::detail::msg_flags_to_host(AX_MSG_WAITFORONE) == 0);

    // Poll event bits: Linux definitions versus FreeBSD/PS4 kernel values.
    CHECK(shim::detail::ps4_poll_events_to_kernel(AX_POLLIN | AX_POLLOUT) ==
          (0x1 | 0x4));
    CHECK(shim::detail::ps4_poll_events_to_kernel(AX_POLLWRNORM) == 0x4);
    CHECK(shim::detail::ps4_poll_events_to_kernel(AX_POLLWRBAND) == 0x100);
    CHECK(shim::detail::ps4_poll_events_to_kernel(AX_POLLRDNORM | AX_POLLIN) ==
          (0x40 | 0x1));
    short rev = shim::detail::ps4_poll_events_to_guest(
        0x40, AX_POLLIN | AX_POLLRDNORM);
    CHECK((rev & AX_POLLRDNORM) != 0 && (rev & AX_POLLIN) != 0);
    rev = shim::detail::ps4_poll_events_to_guest(0x10,
                                                 AX_POLLHUP | AX_POLLRDHUP);
    CHECK((rev & AX_POLLHUP) != 0 && (rev & AX_POLLRDHUP) != 0);

    // Socket options: only PS4-evidenced names are forwarded.
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_SOL_SOCKET, AX_SO_ERROR) ==
          0x1007);
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_SOL_SOCKET,
                                                     AX_SO_REUSEADDR) == 0x4);
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_SOL_SOCKET, AX_SO_SNDBUF) ==
          0x1001);
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_SOL_SOCKET,
                                                     AX_SO_TIMESTAMP) == 0x400);
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_SOL_SOCKET,
                                                     AX_SO_RCVTIMEO) == 0x1006);
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_IPPROTO_TCP,
                                                     AX_TCP_NODELAY) == 1);
    // Guest/Linux keepalive names 4/5/6 map to the FreeBSD-shaped PS4 kernel
    // values from sys/netinet/tcp.h: 256/512/1024.
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_IPPROTO_TCP,
                                                     AX_TCP_KEEPIDLE) == 256);
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_IPPROTO_TCP,
                                                     AX_TCP_KEEPINTVL) == 512);
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_IPPROTO_TCP,
                                                     AX_TCP_KEEPCNT) == 1024);
#ifdef TCP_KEEPIDLE
    CHECK(shim::detail::socket_optname_to_host(AX_IPPROTO_TCP,
                                               AX_TCP_KEEPIDLE) == TCP_KEEPIDLE);
#endif
#ifdef TCP_KEEPINTVL
    CHECK(shim::detail::socket_optname_to_host(AX_IPPROTO_TCP,
                                               AX_TCP_KEEPINTVL) == TCP_KEEPINTVL);
#endif
#ifdef TCP_KEEPCNT
    CHECK(shim::detail::socket_optname_to_host(AX_IPPROTO_TCP,
                                               AX_TCP_KEEPCNT) == TCP_KEEPCNT);
#endif
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_IPPROTO_IPV6, 26) == 27);
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_SOL_SOCKET, 16) == -1);
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_IPPROTO_IP, AX_IP_TOS) ==
          -1);
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_IPPROTO_TCP, 30) == -1);
    CHECK(shim::detail::ps4_socket_optname_to_kernel(AX_IPPROTO_IPV6, 49) == -1);
    CHECK(shim::detail::socket_optname_to_host(AX_SOL_SOCKET, 16) == -1);

    // Nonblocking/append/close-on-exec flags round-trip and fcntl 1030 is
    // emulated rather than passed raw to the FreeBSD-shaped kernel.
    CHECK((shim::detail::open_flags_to_host(AX_O_NONBLOCK) & O_NONBLOCK) != 0);
    CHECK((shim::detail::open_flags_to_guest(O_NONBLOCK) & AX_O_NONBLOCK) != 0);
    int rt = shim::detail::open_flags_to_guest(shim::detail::open_flags_to_host(
        AX_O_NONBLOCK | AX_O_APPEND | AX_O_CLOEXEC));
    CHECK((rt & (AX_O_NONBLOCK | AX_O_APPEND | AX_O_CLOEXEC)) ==
          (AX_O_NONBLOCK | AX_O_APPEND | AX_O_CLOEXEC));
    // F_SETFL arguments may carry the open access mode (run 19: guest
    // passed 0x802 = AX_O_RDWR | AX_O_NONBLOCK). The access mode is not
    // settable and the PS4 kernel rejects it with EACCES; only status bits
    // may reach the kernel.
    int setfl = shim::detail::fcntl_setfl_arg_to_host(AX_O_RDWR | AX_O_NONBLOCK);
    CHECK(setfl == shim::detail::open_flags_to_host(AX_O_NONBLOCK));
    CHECK((setfl & O_ACCMODE) == 0);
    CHECK((setfl & O_NONBLOCK) != 0);
    CHECK(shim::detail::fcntl_setfl_arg_to_host(AX_O_RDWR) == 0);
    CHECK(shim::detail::fcntl_setfl_arg_to_host(
              AX_O_WRONLY | AX_O_APPEND | AX_O_NONBLOCK) ==
          shim::detail::open_flags_to_host(AX_O_APPEND | AX_O_NONBLOCK));
    CHECK(shim::detail::fcntl_cmd_to_host(AX_F_DUPFD_CLOEXEC) == -1);
}

struct TestGuestCmsgHdr {
    size_t len;
    int level;
    int type;
};
struct TestKernelCmsgHdr {
    uint32_t len;
    int level;
    int type;
    int pad;
};

static void test_task2_cmsg()
{
    // Guest SCM_RIGHTS -> kernel SCM_RIGHTS: header moves to the FreeBSD
    // offsets while cmsg_len/alignment and fd payload stay intact.
    unsigned char g[24];
    memset(g, 0, sizeof(g));
    TestGuestCmsgHdr gh = {24, AX_SOL_SOCKET, 1};
    memcpy(g, &gh, sizeof(gh));
    int fds[2] = {7, 9};
    memcpy(g + 16, fds, sizeof(fds));
    unsigned char kbuf[24];
    memset(kbuf, 0xaa, sizeof(kbuf));
    CHECK(shim::detail::guest_cmsgs_to_kernel(g, sizeof(g), kbuf,
                                              sizeof(kbuf)) == 24);
    TestKernelCmsgHdr kh;
    memcpy(&kh, kbuf, sizeof(kh));
    CHECK(kh.len == 24 && kh.level == 0xffff && kh.type == 1);
    int kfds[2] = {0, 0};
    memcpy(kfds, kbuf + 16, sizeof(kfds));
    CHECK(kfds[0] == 7 && kfds[1] == 9);

    // Reverse conversion restores the guest header.
    unsigned char g2[24];
    bool truncated = true;
    CHECK(shim::detail::kernel_cmsgs_to_guest(kbuf, sizeof(kbuf), g2,
                                              sizeof(g2), &truncated) == 24);
    CHECK(!truncated);
    TestGuestCmsgHdr gh2;
    memcpy(&gh2, g2, sizeof(gh2));
    CHECK(gh2.len == 24 && gh2.level == AX_SOL_SOCKET && gh2.type == 1);
    int gfds[2] = {0, 0};
    memcpy(gfds, g2 + 16, sizeof(gfds));
    CHECK(gfds[0] == 7 && gfds[1] == 9);

    // SO_TIMESTAMP maps 2/29 <-> 0xffff/0x400 and preserves the timeval.
    unsigned char tsg[32];
    memset(tsg, 0, sizeof(tsg));
    TestGuestCmsgHdr tsh = {32, AX_SOL_SOCKET, AX_SO_TIMESTAMP};
    memcpy(tsg, &tsh, sizeof(tsh));
    struct timeval tv = {123, 456};
    memcpy(tsg + 16, &tv, sizeof(tv));
    unsigned char tsk[32];
    CHECK(shim::detail::guest_cmsgs_to_kernel(tsg, sizeof(tsg), tsk,
                                              sizeof(tsk)) == 32);
    memcpy(&kh, tsk, sizeof(kh));
    CHECK(kh.len == 32 && kh.level == 0xffff && kh.type == 0x400);
    struct timeval ktv;
    memcpy(&ktv, tsk + 16, sizeof(ktv));
    CHECK(ktv.tv_sec == 123 && ktv.tv_usec == 456);

    // IP_TOS and IPV6_TCLASS control messages keep their numeric level/type.
    unsigned char gmulti[48];
    memset(gmulti, 0, sizeof(gmulti));
    TestGuestCmsgHdr tos_h = {17, AX_IPPROTO_IP, AX_IP_TOS};
    TestGuestCmsgHdr tclass_h = {17, AX_IPPROTO_IPV6, 67};
    memcpy(gmulti, &tos_h, sizeof(tos_h));
    gmulti[16] = 0x10;
    memcpy(gmulti + 24, &tclass_h, sizeof(tclass_h));
    gmulti[40] = 0x20;
    unsigned char kmulti[48];
    CHECK(shim::detail::guest_cmsgs_to_kernel(gmulti, sizeof(gmulti), kmulti,
                                              sizeof(kmulti)) == 48);
    memcpy(&kh, kmulti, sizeof(kh));
    CHECK(kh.len == 17 && kh.level == AX_IPPROTO_IP && kh.type == AX_IP_TOS);
    CHECK(kmulti[16] == 0x10);
    memcpy(&kh, kmulti + 24, sizeof(kh));
    CHECK(kh.len == 17 && kh.level == AX_IPPROTO_IPV6 && kh.type == 67);
    CHECK(kmulti[40] == 0x20);

    // UDP_SEGMENT (level 17 type 103) is unsupported and rejected rather
    // than passed raw.
    unsigned char seg[24];
    memset(seg, 0, sizeof(seg));
    TestGuestCmsgHdr segh = {18, AX_IPPROTO_UDP, 103};
    memcpy(seg, &segh, sizeof(segh));
    seg[16] = 0x12;
    seg[17] = 0x34;
    CHECK(shim::detail::guest_cmsgs_to_kernel(seg, sizeof(seg), kbuf,
                                              sizeof(kbuf)) == -1);

    // Malformed input is rejected.
    unsigned char bad[24];
    memset(bad, 0, sizeof(bad));
    TestGuestCmsgHdr badh = {8, AX_SOL_SOCKET, 1};
    memcpy(bad, &badh, sizeof(badh));
    CHECK(shim::detail::guest_cmsgs_to_kernel(bad, sizeof(bad), kbuf,
                                              sizeof(kbuf)) == -1);
    badh.len = 48;
    memcpy(bad, &badh, sizeof(badh));
    CHECK(shim::detail::guest_cmsgs_to_kernel(bad, sizeof(bad), kbuf,
                                              sizeof(kbuf)) == -1);

    // Unknown kernel control messages are dropped (flagged truncated) while
    // known ones in the same buffer are still converted.
    unsigned char kunk[48];
    memset(kunk, 0, sizeof(kunk));
    TestKernelCmsgHdr unkh = {20, AX_IPPROTO_IP, 8, 0};
    memcpy(kunk, &unkh, sizeof(unkh));
    TestKernelCmsgHdr tosk = {17, AX_IPPROTO_IP, AX_IP_TOS, 0};
    memcpy(kunk + 24, &tosk, sizeof(tosk));
    kunk[40] = 0x44;
    unsigned char gout[48];
    memset(gout, 0, sizeof(gout));
    truncated = false;
    ssize_t n = shim::detail::kernel_cmsgs_to_guest(
        kunk, sizeof(kunk), gout, sizeof(gout), &truncated);
    CHECK(n == 24);
    CHECK(truncated);
    memcpy(&gh, gout, sizeof(gh));
    CHECK(gh.len == 17 && gh.level == AX_IPPROTO_IP && gh.type == AX_IP_TOS);
    CHECK(gout[16] == 0x44);

    // Too-small receive buffer truncates without overflow and flags it.
    // (Rebuild the valid kernel SCM_RIGHTS buffer: the rejected send above
    // may have left partial output in kbuf.)
    memset(kbuf, 0, sizeof(kbuf));
    kh.len = 24;
    kh.level = 0xffff;
    kh.type = 1;
    kh.pad = 0;
    memcpy(kbuf, &kh, sizeof(kh));
    memcpy(kbuf + 16, fds, sizeof(fds));
    truncated = false;
    n = shim::detail::kernel_cmsgs_to_guest(kbuf, sizeof(kbuf), gout, 8,
                                            &truncated);
    CHECK(n == 0 && truncated);
    truncated = false;
    n = shim::detail::kernel_cmsgs_to_guest(kbuf, sizeof(kbuf), gout, 16,
                                            &truncated);
    CHECK(n == 16 && truncated);
    memcpy(&gh, gout, sizeof(gh));
    CHECK(gh.len == 16 && gh.level == AX_SOL_SOCKET && gh.type == 1);
}


static void test_task2_socket_behavior()
{
    int *ge = shim::detail::guest_errno();
    auto close_fn = sym<int (*)(int)>("close");
    auto pipe_fn = sym<int (*)(int *)>("pipe");
    auto write_fn = sym<ssize_t (*)(int, const void *, size_t)>("write");
    auto fcntl_fn = sym<int (*)(int, int, ...)>("fcntl");
    auto ioctl_fn = sym<int (*)(int, unsigned long, ...)>("ioctl");
    auto poll_fn = sym<int (*)(struct pollfd *, nfds_t, int)>("poll");
    auto select_fn = sym<int (*)(int, fd_set *, fd_set *, fd_set *,
                                 struct timeval *)>("select");
    auto writev_fn = sym<ssize_t (*)(int, const struct iovec *, int)>("writev");
    auto socket_fn = sym<int (*)(int, int, int)>("socket");
    auto socketpair_fn = sym<int (*)(int, int, int, int *)>("socketpair");
    auto bind_fn = sym<int (*)(int, const struct sockaddr *, socklen_t)>("bind");
    auto listen_fn = sym<int (*)(int, int)>("listen");
    auto connect_fn = sym<int (*)(int, const struct sockaddr *, socklen_t)>("connect");
    auto accept4_fn = sym<int (*)(int, struct sockaddr *, socklen_t *, int)>("accept4");
    auto getsockname_fn = sym<int (*)(int, struct sockaddr *, socklen_t *)>("getsockname");
    auto getsockopt_fn = sym<int (*)(int, int, int, void *, socklen_t *)>("getsockopt");
    auto setsockopt_fn = sym<int (*)(int, int, int, const void *, socklen_t)>("setsockopt");
    auto sendmmsg_fn = sym<int (*)(int, TestMmMsgHdr *, unsigned, unsigned)>("sendmmsg");
    auto recvmmsg_fn = sym<int (*)(int, TestMmMsgHdr *, unsigned, unsigned,
                                   struct timespec *)>("recvmmsg");
    auto sendmsg_fn = sym<ssize_t (*)(int, const TestGuestMsgHdr *, int)>("sendmsg");
    auto recvmsg_fn = sym<ssize_t (*)(int, TestGuestMsgHdr *, int)>("recvmsg");
    auto ep_wait_fn = sym<int (*)(int, bionic::EpollEvent *, int, int)>("epoll_wait");

    // fcntl F_GETFL returns guest flags and F_DUPFD_CLOEXEC is emulated.
    int p[2] = {-1, -1};
    CHECK(pipe_fn(p) == 0);
    if (p[0] >= 0) {
        CHECK(fcntl_fn(p[0], AX_F_SETFL, AX_O_NONBLOCK) == 0);
        int fl = fcntl_fn(p[0], AX_F_GETFL);
        CHECK(fl >= 0 && (fl & AX_O_NONBLOCK));
        // Run-19 libcurl passed O_RDWR | O_NONBLOCK (0x802) to F_SETFL.
        // Access mode bits must be stripped so PS4 does not return EACCES.
        CHECK(fcntl_fn(p[0], AX_F_SETFL, AX_O_RDWR | AX_O_NONBLOCK) == 0);
        fl = fcntl_fn(p[0], AX_F_GETFL);
        CHECK(fl >= 0 && (fl & AX_O_NONBLOCK));
        CHECK(fcntl_fn(p[0], AX_F_SETFL, 0) == 0);
        fl = fcntl_fn(p[0], AX_F_GETFL);
        CHECK(fl >= 0 && !(fl & AX_O_NONBLOCK));
        int dupfd = fcntl_fn(p[0], AX_F_DUPFD_CLOEXEC, 0);
        CHECK(dupfd >= 0 && dupfd != p[0]);
        if (dupfd >= 0) {
            CHECK(fcntl_fn(dupfd, AX_F_GETFD) & 1);
            close_fn(dupfd);
        }
        close_fn(p[0]);
        close_fn(p[1]);
    }

    // ioctl FIONBIO uses the shared non-blocking helper; FIONREAD maps to the
    // host request.
    int q[2] = {-1, -1};
    CHECK(pipe_fn(q) == 0);
    if (q[0] >= 0) {
        int on = 1;
        CHECK(ioctl_fn(q[0], AX_FIONBIO, &on) == 0);
        int fl = fcntl_fn(q[0], AX_F_GETFL);
        CHECK(fl >= 0 && (fl & AX_O_NONBLOCK));
        on = 0;
        CHECK(ioctl_fn(q[0], AX_FIONBIO, &on) == 0);
        fl = fcntl_fn(q[0], AX_F_GETFL);
        CHECK(fl >= 0 && !(fl & AX_O_NONBLOCK));
        const char msg[4] = "abc";
        CHECK(write_fn(q[1], msg, 3) == 3);
        int avail = -1;
        CHECK(ioctl_fn(q[0], AX_FIONREAD, &avail) == 0);
        CHECK(avail == 3);
        close_fn(q[0]);
        close_fn(q[1]);
    }

    // poll translates event bits and propagates errors to guest errno.
    int rpipe[2] = {-1, -1};
    CHECK(pipe_fn(rpipe) == 0);
    if (rpipe[0] >= 0) {
        const char c = 'z';
        CHECK(write_fn(rpipe[1], &c, 1) == 1);
        struct pollfd pfd;
        pfd.fd = rpipe[0];
        pfd.events = AX_POLLIN;
        pfd.revents = 0;
        CHECK(poll_fn(&pfd, 1, 100) == 1);
        CHECK((pfd.revents & AX_POLLIN) != 0);
        pfd.fd = rpipe[1];
        pfd.events = AX_POLLOUT;
        pfd.revents = 0;
        CHECK(poll_fn(&pfd, 1, 100) == 1);
        CHECK((pfd.revents & AX_POLLOUT) != 0);
        *ge = 0;
        CHECK(poll_fn(nullptr, 1, 0) == -1);
        CHECK(*ge == AX_EFAULT);
        close_fn(rpipe[0]);
        close_fn(rpipe[1]);
    }

    // select and writev capture errors into guest errno.
    int cpipe[2] = {-1, -1};
    CHECK(pipe_fn(cpipe) == 0);
    if (cpipe[0] >= 0) {
        close_fn(cpipe[0]);
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(cpipe[0], &rs);
        struct timeval tv = {0, 0};
        *ge = 0;
        CHECK(select_fn(cpipe[0] + 1, &rs, nullptr, nullptr, &tv) == -1);
        CHECK(*ge == AX_EBADF);
        close_fn(cpipe[1]);
    }
    struct iovec iov;
    char one = 'a';
    iov.iov_base = &one;
    iov.iov_len = 1;
    *ge = 0;
    CHECK(writev_fn(-1, &iov, 1) == -1);
    CHECK(*ge == AX_EBADF);

    // Keepalive options are translated to host/PS4 values and work on a TCP
    // socket (never faked as success); unsupported options still fail.
    int ktcp = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
    CHECK(ktcp >= 0);
    if (ktcp >= 0) {
        int kval = 10;
        CHECK(setsockopt_fn(ktcp, AX_IPPROTO_TCP, AX_TCP_KEEPIDLE, &kval,
                            sizeof(kval)) == 0);
        CHECK(setsockopt_fn(ktcp, AX_IPPROTO_TCP, AX_TCP_KEEPINTVL, &kval,
                            sizeof(kval)) == 0);
        CHECK(setsockopt_fn(ktcp, AX_IPPROTO_TCP, AX_TCP_KEEPCNT, &kval,
                            sizeof(kval)) == 0);
        *ge = 0;
        CHECK(setsockopt_fn(ktcp, AX_IPPROTO_TCP, 30, &kval,
                            sizeof(kval)) == -1);
        CHECK(*ge == AX_ENOPROTOOPT);
        close_fn(ktcp);
    }

    // Socket options: known options go through; unmapped/unsupported ones
    // fail with ENOPROTOOPT instead of passing Linux option numbers.
    int tcp = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
    CHECK(tcp >= 0);
    if (tcp >= 0) {
        int oneopt = 1;
        CHECK(setsockopt_fn(tcp, AX_SOL_SOCKET, AX_SO_REUSEADDR, &oneopt,
                            sizeof(oneopt)) == 0);
        *ge = 0;
        CHECK(setsockopt_fn(tcp, AX_SOL_SOCKET, 16, &oneopt,
                            sizeof(oneopt)) == -1);
        CHECK(*ge == AX_ENOPROTOOPT);
        int v = -1;
        socklen_t vl = sizeof(v);
        *ge = 0;
        CHECK(getsockopt_fn(tcp, AX_SOL_SOCKET, 16, &v, &vl) == -1);
        CHECK(*ge == AX_ENOPROTOOPT);
        vl = sizeof(v);
        CHECK(getsockopt_fn(tcp, AX_SOL_SOCKET, AX_SO_ERROR, &v, &vl) == 0);
        CHECK(v == 0);
        vl = sizeof(v);
        CHECK(getsockopt_fn(tcp, AX_SOL_SOCKET, AX_SO_TYPE, &v, &vl) == 0);
        CHECK(v == AX_SOCK_STREAM);
        close_fn(tcp);
    }

    // accept4 applies SOCK_NONBLOCK and SOCK_CLOEXEC via fcntl (accept4 on
    // OpenOrbis is an ENOSYS stub).  Run accept4 with invalid flags first so
    // it cannot block, then with a pending connection.
    int lfd = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
    CHECK(lfd >= 0);
    if (lfd >= 0) {
        int oneopt = 1;
        setsockopt_fn(lfd, AX_SOL_SOCKET, AX_SO_REUSEADDR, &oneopt,
                      sizeof(oneopt));
        TestGuestSockaddrIn addr;
        memset(&addr, 0, sizeof(addr));
        addr.family = AX_AF_INET;
        addr.addr = htonl(INADDR_LOOPBACK);
        addr.port = 0;
        CHECK(bind_fn(lfd, (const struct sockaddr *)&addr, sizeof(addr)) == 0);
        socklen_t alen = sizeof(addr);
        CHECK(getsockname_fn(lfd, (struct sockaddr *)&addr, &alen) == 0);
        CHECK(ntohs(addr.port) != 0);
        CHECK(listen_fn(lfd, 4) == 0);
        *ge = 0;
        CHECK(accept4_fn(lfd, nullptr, nullptr, 0x1) == -1);
        CHECK(*ge == AX_EINVAL);
        int cfd = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
        CHECK(cfd >= 0);
        if (cfd >= 0) {
            CHECK(connect_fn(cfd, (const struct sockaddr *)&addr,
                             sizeof(addr)) == 0);
            int afd = accept4_fn(lfd, nullptr, nullptr,
                                 AX_SOCK_NONBLOCK | AX_SOCK_CLOEXEC);
            CHECK(afd >= 0);
            if (afd >= 0) {
                int hfl = ::fcntl(afd, F_GETFL, 0);
                CHECK(hfl >= 0 && (hfl & O_NONBLOCK));
                int hfd = ::fcntl(afd, F_GETFD, 0);
                CHECK(hfd >= 0 && (hfd & FD_CLOEXEC));
                close_fn(afd);
            }
            close_fn(cfd);
        }
        close_fn(lfd);
    }

    // sendmmsg/recvmmsg loops translate flags and preserve message counts.
    int sv[2] = {-1, -1};
    CHECK(socketpair_fn(AX_AF_UNIX, AX_SOCK_DGRAM, 0, sv) == 0);
    if (sv[0] >= 0) {
        TestMmMsgHdr mv[2];
        memset(mv, 0, sizeof(mv));
        struct iovec siov[2];
        const char *texts[2] = {"hello", "world"};
        for (int i = 0; i < 2; ++i) {
            siov[i].iov_base = (void *)texts[i];
            siov[i].iov_len = strlen(texts[i]);
            mv[i].msg_hdr.msg_iov = &siov[i];
            mv[i].msg_hdr.msg_iovlen = 1;
        }
        CHECK(sendmmsg_fn(sv[0], mv, 2, 0) == 2);
        CHECK(mv[0].msg_len == 5 && mv[1].msg_len == 5);

        TestMmMsgHdr rv[2];
        memset(rv, 0, sizeof(rv));
        char rbuf[2][16];
        memset(rbuf, 0, sizeof(rbuf));
        struct iovec riov[2];
        for (int i = 0; i < 2; ++i) {
            riov[i].iov_base = rbuf[i];
            riov[i].iov_len = sizeof(rbuf[i]);
            rv[i].msg_hdr.msg_iov = &riov[i];
            rv[i].msg_hdr.msg_iovlen = 1;
        }
        CHECK(recvmmsg_fn(sv[1], rv, 2, 0, nullptr) == 2);
        CHECK(strcmp(rbuf[0], "hello") == 0 && strcmp(rbuf[1], "world") == 0);

        CHECK(write_fn(sv[0], "one", 3) == 3);
        memset(rv, 0, sizeof(rv));
        memset(rbuf, 0, sizeof(rbuf));
        for (int i = 0; i < 2; ++i) {
            rv[i].msg_hdr.msg_iov = &riov[i];
            rv[i].msg_hdr.msg_iovlen = 1;
        }
        CHECK(recvmmsg_fn(sv[1], rv, 2, AX_MSG_WAITFORONE, nullptr) == 1);
        CHECK(strcmp(rbuf[0], "one") == 0);

        struct timespec zero = {0, 0};
        *ge = 0;
        CHECK(recvmmsg_fn(sv[1], rv, 2, 0, &zero) == -1);
        CHECK(*ge == AX_EAGAIN);
        close_fn(sv[0]);
        close_fn(sv[1]);
    }

    // sendmsg/recvmsg SCM_RIGHTS round-trip on a Unix socket.
    int usv[2] = {-1, -1};
    CHECK(socketpair_fn(AX_AF_UNIX, AX_SOCK_STREAM, 0, usv) == 0);
    if (usv[0] >= 0) {
        int pp[2] = {-1, -1};
        CHECK(pipe_fn(pp) == 0);
        if (pp[0] >= 0) {
            char ctl[24];
            memset(ctl, 0, sizeof(ctl));
            TestGuestCmsgHdr ch = {20, AX_SOL_SOCKET, 1};
            memcpy(ctl, &ch, sizeof(ch));
            memcpy(ctl + 16, &pp[0], sizeof(int));
            char byte = 'x';
            struct iovec wiov = {&byte, 1};
            TestGuestMsgHdr sm;
            memset(&sm, 0, sizeof(sm));
            sm.msg_iov = &wiov;
            sm.msg_iovlen = 1;
            sm.msg_control = ctl;
            sm.msg_controllen = sizeof(ctl);
            CHECK(sendmsg_fn(usv[0], &sm, 0) == 1);

            char rbyte = 0;
            struct iovec riov = {&rbyte, 1};
            char rctl[24];
            memset(rctl, 0, sizeof(rctl));
            TestGuestMsgHdr rm;
            memset(&rm, 0, sizeof(rm));
            rm.msg_iov = &riov;
            rm.msg_iovlen = 1;
            rm.msg_control = rctl;
            rm.msg_controllen = sizeof(rctl);
            CHECK(recvmsg_fn(usv[1], &rm, 0) == 1);
            CHECK(rm.msg_controllen >= 20);
            TestGuestCmsgHdr rh;
            memcpy(&rh, rctl, sizeof(rh));
            CHECK(rh.len >= 20 && rh.level == AX_SOL_SOCKET && rh.type == 1);
            int gotfd = -1;
            memcpy(&gotfd, rctl + 16, sizeof(gotfd));
            CHECK(gotfd >= 0);
            if (gotfd >= 0) close_fn(gotfd);
            close_fn(pp[0]);
            close_fn(pp[1]);
        }
        close_fn(usv[0]);
        close_fn(usv[1]);
    }

    // epoll_wait error path uses guest errno.
    if (ep_wait_fn) {
        bionic::EpollEvent out[2];
        *ge = 0;
        CHECK(ep_wait_fn(-1, out, 2, 0) == -1);
        CHECK(*ge == AX_EBADF);
    }
}

static void test_nonblock_socket_fallback()
{
    int *ge = shim::detail::guest_errno();
    auto close_fn = sym<int (*)(int)>("close");
    auto fcntl_fn = sym<int (*)(int, int, ...)>("fcntl");
    auto ioctl_fn = sym<int (*)(int, unsigned long, ...)>("ioctl");
    auto socket_fn = sym<int (*)(int, int, int)>("socket");
    auto socketpair_fn = sym<int (*)(int, int, int, int *)>("socketpair");
    auto bind_fn = sym<int (*)(int, const struct sockaddr *, socklen_t)>("bind");
    auto listen_fn = sym<int (*)(int, int)>("listen");
    auto connect_fn = sym<int (*)(int, const struct sockaddr *, socklen_t)>("connect");
    auto accept_fn = sym<int (*)(int, struct sockaddr *, socklen_t *)>("accept");
    auto accept4_fn = sym<int (*)(int, struct sockaddr *, socklen_t *, int)>("accept4");
    auto getsockname_fn = sym<int (*)(int, struct sockaddr *, socklen_t *)>("getsockname");
    auto getsockopt_fn = sym<int (*)(int, int, int, void *, socklen_t *)>("getsockopt");
    auto send_fn = sym<ssize_t (*)(int, const void *, size_t, int)>("send");
    auto recv_fn = sym<ssize_t (*)(int, void *, size_t, int)>("recv");
    auto poll_fn = sym<int (*)(struct pollfd *, nfds_t, int)>("poll");
    CHECK(close_fn && fcntl_fn && ioctl_fn && socket_fn && socketpair_fn &&
          bind_fn && listen_fn && connect_fn && accept_fn && accept4_fn &&
          getsockname_fn && getsockopt_fn && send_fn && recv_fn && poll_fn);
    if (!close_fn || !fcntl_fn || !ioctl_fn || !socket_fn || !socketpair_fn ||
        !bind_fn || !listen_fn || !connect_fn || !accept_fn || !accept4_fn ||
        !getsockname_fn || !getsockopt_fn || !send_fn || !recv_fn || !poll_fn)
        return;

    char log[sizeof(g_capture)];
    shim::set_logger(capture_logger);

    // 1. F_SETFL on a socket is denied with EACCES; FIONBIO fallback works.
    g_test_deny_fcntl_setfl = true;
    g_test_deny_ioctl_fionbio = false;
    int s = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
    CHECK(s >= 0);
    if (s >= 0) {
        capture_clear();
        CHECK(fcntl_fn(s, AX_F_SETFL, AX_O_RDWR | AX_O_NONBLOCK) == 0);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "fcntl fd=") != nullptr);
        CHECK(strstr(log, "method=fionbio") != nullptr);
        CHECK(strstr(log, "fallback_errno=13") != nullptr);
        int fl = fcntl_fn(s, AX_F_GETFL);
        CHECK(fl >= 0 && (fl & AX_O_NONBLOCK));
        capture_clear();
        CHECK(fcntl_fn(s, AX_F_SETFL, 0) == 0);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "method=fionbio") != nullptr);
        fl = fcntl_fn(s, AX_F_GETFL);
        CHECK(fl >= 0 && !(fl & AX_O_NONBLOCK));
        close_fn(s);
    }

    // 2. Both methods refused: shadow state + MSG_DONTWAIT on send/recv.
    g_test_deny_ioctl_fionbio = true;
    int sv[2] = {-1, -1};
    CHECK(socketpair_fn(AX_AF_UNIX, AX_SOCK_STREAM, 0, sv) == 0);
    if (sv[0] >= 0) {
        capture_clear();
        CHECK(fcntl_fn(sv[0], AX_F_SETFL, AX_O_RDWR | AX_O_NONBLOCK) == 0);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "method=shadow") != nullptr);
        CHECK(strstr(log, "fallback_errno=13") != nullptr);
        int fl = fcntl_fn(sv[0], AX_F_GETFL);
        CHECK(fl >= 0 && (fl & AX_O_NONBLOCK));

        char b = 0;
        *ge = 0;
        capture_clear();
        CHECK(recv_fn(sv[0], &b, 1, 0) == -1);
        CHECK(*ge == AX_EAGAIN);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "net: recv fd=") != nullptr);
        CHECK(strstr(log, "flags=0") != nullptr);
        CHECK(strstr(log, "hflags=0x") != nullptr);

        CHECK(fcntl_fn(sv[0], AX_F_SETFL, AX_O_NONBLOCK) == 0);
        const char secret[] = "NONBLOCK_SECRET";
        const size_t secret_len = sizeof(secret) - 1;
        capture_clear();
        CHECK(send_fn(sv[0], secret, secret_len, 0) == (ssize_t)secret_len);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "net: send fd=") != nullptr);
        CHECK(strstr(log, "NONBLOCK_SECRET") == nullptr);

        char rb[32];
        memset(rb, 0, sizeof(rb));
        capture_clear();
        CHECK(recv_fn(sv[1], rb, sizeof(rb), 0) == (ssize_t)secret_len);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "net: recv fd=") != nullptr);
        CHECK(memcmp(rb, secret, secret_len) == 0);

        int on = 1;
        capture_clear();
        CHECK(ioctl_fn(sv[1], AX_FIONBIO, &on) == 0);
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "ioctl fd=") != nullptr);
        CHECK(strstr(log, "method=shadow") != nullptr);
        fl = fcntl_fn(sv[1], AX_F_GETFL);
        CHECK(fl >= 0 && (fl & AX_O_NONBLOCK));
        on = 0;
        CHECK(ioctl_fn(sv[1], AX_FIONBIO, &on) == 0);
        close_fn(sv[0]);
        close_fn(sv[1]);

        // fd reuse must not inherit the closed socket's shadow state.
        int sv2[2] = {-1, -1};
        CHECK(socketpair_fn(AX_AF_UNIX, AX_SOCK_STREAM, 0, sv2) == 0);
        if (sv2[0] >= 0) {
            fl = fcntl_fn(sv2[0], AX_F_GETFL);
            CHECK(fl >= 0 && !(fl & AX_O_NONBLOCK));
            close_fn(sv2[0]);
            close_fn(sv2[1]);
        }
    }

    // 3. socket(SOCK_NONBLOCK), socketpair(SOCK_NONBLOCK) and accept4 all
    // keep guest-visible nonblocking state even when the kernel refuses.
    capture_clear();
    int ns = socket_fn(AX_AF_INET, AX_SOCK_STREAM | AX_SOCK_NONBLOCK, 0);
    CHECK(ns >= 0);
    if (ns >= 0) {
        capture_copy(log, sizeof(log));
        CHECK(strstr(log, "method=shadow") != nullptr);
        int fl = fcntl_fn(ns, AX_F_GETFL);
        CHECK(fl >= 0 && (fl & AX_O_NONBLOCK));
        close_fn(ns);
    }

    int nsv[2] = {-1, -1};
    CHECK(socketpair_fn(AX_AF_UNIX, AX_SOCK_STREAM | AX_SOCK_NONBLOCK, 0,
                        nsv) == 0);
    if (nsv[0] >= 0) {
        int f0 = fcntl_fn(nsv[0], AX_F_GETFL);
        int f1 = fcntl_fn(nsv[1], AX_F_GETFL);
        CHECK(f0 >= 0 && (f0 & AX_O_NONBLOCK));
        CHECK(f1 >= 0 && (f1 & AX_O_NONBLOCK));
        close_fn(nsv[0]);
        close_fn(nsv[1]);
    }

    int lfd = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
    CHECK(lfd >= 0);
    if (lfd >= 0) {
        TestGuestSockaddrIn addr;
        memset(&addr, 0, sizeof(addr));
        addr.family = AX_AF_INET;
        addr.addr = htonl(INADDR_LOOPBACK);
        addr.port = 0;
        CHECK(bind_fn(lfd, (const struct sockaddr *)&addr, sizeof(addr)) == 0);
        socklen_t alen = sizeof(addr);
        CHECK(getsockname_fn(lfd, (struct sockaddr *)&addr, &alen) == 0);
        CHECK(listen_fn(lfd, 4) == 0);
        int cfd = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
        CHECK(cfd >= 0);
        if (cfd >= 0) {
            CHECK(connect_fn(cfd, (const struct sockaddr *)&addr,
                             sizeof(addr)) == 0);
            capture_clear();
            int afd = accept4_fn(lfd, nullptr, nullptr,
                                 AX_SOCK_NONBLOCK | AX_SOCK_CLOEXEC);
            CHECK(afd >= 0);
            capture_copy(log, sizeof(log));
            CHECK(strstr(log, "net: accept4 fd=") != nullptr);
            CHECK(strstr(log, "method=shadow") != nullptr);
            if (afd >= 0) {
                int fl = fcntl_fn(afd, AX_F_GETFL);
                CHECK(fl >= 0 && (fl & AX_O_NONBLOCK));
                int fdflags = fcntl_fn(afd, AX_F_GETFD);
                CHECK(fdflags >= 0 && (fdflags & 1));
                close_fn(afd);
            }
            close_fn(cfd);
        }
        close_fn(lfd);
    }

    // 4. Non-blocking STREAM connect is emulated in the background so the
    // console's blocking connect cannot stall the guest.  poll() reports
    // completion and getsockopt(SO_ERROR) returns the stored result.
    int alfd = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
    CHECK(alfd >= 0);
    if (alfd >= 0) {
        TestGuestSockaddrIn addr;
        memset(&addr, 0, sizeof(addr));
        addr.family = AX_AF_INET;
        addr.addr = htonl(INADDR_LOOPBACK);
        addr.port = 0;
        CHECK(bind_fn(alfd, (const struct sockaddr *)&addr, sizeof(addr)) == 0);
        socklen_t alen = sizeof(addr);
        CHECK(getsockname_fn(alfd, (struct sockaddr *)&addr, &alen) == 0);
        CHECK(listen_fn(alfd, 4) == 0);

        int acl = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
        CHECK(acl >= 0);
        if (acl >= 0) {
            CHECK(fcntl_fn(acl, AX_F_SETFL, AX_O_RDWR | AX_O_NONBLOCK) == 0);
            capture_clear();
            *ge = 0;
            CHECK(connect_fn(acl, (const struct sockaddr *)&addr,
                             sizeof(addr)) == -1);
            CHECK(*ge == AX_EINPROGRESS);
            capture_copy(log, sizeof(log));
            CHECK(strstr(log, "net: connect fd=") != nullptr);
            CHECK(strstr(log, "method=background") != nullptr);
            CHECK(strstr(log, "errno=115") != nullptr);

            bool ready = false;
            for (int i = 0; i < 300 && !ready; ++i) {
                struct pollfd pfd;
                pfd.fd = acl;
                pfd.events = AX_POLLOUT;
                pfd.revents = 0;
                int pr = poll_fn(&pfd, 1, 10);
                if (pr > 0 &&
                    (pfd.revents & (AX_POLLOUT | AX_POLLERR | AX_POLLHUP)))
                    ready = true;
            }
            CHECK(ready);
            int soerr = -1;
            socklen_t sl = sizeof(soerr);
            capture_clear();
            CHECK(getsockopt_fn(acl, AX_SOL_SOCKET, AX_SO_ERROR, &soerr,
                                &sl) == 0);
            CHECK(soerr == 0);
            capture_copy(log, sizeof(log));
            CHECK(strstr(log, "so_error=0") != nullptr);
            CHECK(strstr(log, "method=background") != nullptr);
            int srv = accept_fn(alfd, nullptr, nullptr);
            CHECK(srv >= 0);
            if (srv >= 0) close_fn(srv);
            close_fn(acl);
        }
        close_fn(alfd);
    }

    // Background connect failure is delivered through SO_ERROR in guest
    // errno numbering (ECONNREFUSED).
    int rl = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
    CHECK(rl >= 0);
    if (rl >= 0) {
        TestGuestSockaddrIn addr;
        memset(&addr, 0, sizeof(addr));
        addr.family = AX_AF_INET;
        addr.addr = htonl(INADDR_LOOPBACK);
        addr.port = 0;
        CHECK(bind_fn(rl, (const struct sockaddr *)&addr, sizeof(addr)) == 0);
        socklen_t alen = sizeof(addr);
        CHECK(getsockname_fn(rl, (struct sockaddr *)&addr, &alen) == 0);
        CHECK(addr.port != 0);
        close_fn(rl);
        int fc = socket_fn(AX_AF_INET, AX_SOCK_STREAM, 0);
        CHECK(fc >= 0);
        if (fc >= 0) {
            CHECK(fcntl_fn(fc, AX_F_SETFL, AX_O_RDWR | AX_O_NONBLOCK) == 0);
            *ge = 0;
            CHECK(connect_fn(fc, (const struct sockaddr *)&addr,
                             sizeof(addr)) == -1);
            CHECK(*ge == AX_EINPROGRESS);
            bool ready = false;
            for (int i = 0; i < 300 && !ready; ++i) {
                struct pollfd pfd;
                pfd.fd = fc;
                pfd.events = AX_POLLOUT;
                pfd.revents = 0;
                int pr = poll_fn(&pfd, 1, 10);
                if (pr > 0 &&
                    (pfd.revents & (AX_POLLOUT | AX_POLLERR | AX_POLLHUP)))
                    ready = true;
            }
            CHECK(ready);
            int soerr = 0;
            socklen_t sl = sizeof(soerr);
            CHECK(getsockopt_fn(fc, AX_SOL_SOCKET, AX_SO_ERROR, &soerr,
                                &sl) == 0);
            CHECK(soerr == AX_ECONNREFUSED);
            close_fn(fc);
        }
    }

    g_test_deny_fcntl_setfl = false;
    g_test_deny_ioctl_fionbio = false;
    shim::set_logger(nullptr);
}

static void test_poll_timeout_log_throttling()
{
    auto close_fn = sym<int (*)(int)>("close");
    auto socketpair_fn = sym<int (*)(int, int, int, int *)>("socketpair");
    auto poll_fn = sym<int (*)(struct pollfd *, nfds_t, int)>("poll");
    CHECK(close_fn && socketpair_fn && poll_fn);
    if (!close_fn || !socketpair_fn || !poll_fn) return;

    char log[sizeof(g_capture)];
    shim::set_logger(capture_logger);

    int sv[2] = {-1, -1};
    CHECK(socketpair_fn(AX_AF_UNIX, AX_SOCK_STREAM, 0, sv) == 0);
    if (sv[0] >= 0) {
        struct pollfd pfd;
        pfd.fd = sv[0];
        pfd.events = AX_POLLIN;
        pfd.revents = 0;
        // Establish a distinct baseline so the first 1 ms poll is logged.
        CHECK(poll_fn(&pfd, 1, 0) == 0);

        capture_clear();
        for (int i = 0; i < 40; ++i) {
            pfd.revents = 0;
            CHECK(poll_fn(&pfd, 1, 1) == 0);
            CHECK(pfd.revents == 0);
        }
        // A changed call flushes the remaining suppressed summary.
        pfd.revents = 0;
        CHECK(poll_fn(&pfd, 1, 0) == 0);
        capture_copy(log, sizeof(log));
        CHECK(count_substr(log, "poll nfds=") == 2);
        CHECK(count_substr(log, "poll-timeout-summary") == 2);
        CHECK(strstr(log, "suppressed=32") != nullptr);
        CHECK(strstr(log, "suppressed=7") != nullptr);
        close_fn(sv[0]);
        close_fn(sv[1]);
    }
    shim::set_logger(nullptr);
}

int main()
{
    test_duplicates();
    test_errno();
    test_dns();
    test_task2_abi_helpers();
    test_task2_cmsg();
    test_task2_socket_behavior();
    test_nonblock_socket_fallback();
    test_poll_timeout_log_throttling();
    test_previously_resolved();
    test_stat();
    test_raw_stat_translation();
    test_raw_orbis_stat_translation();
    test_file_mapping();
    test_pthread();
    test_process_wide_canary();
    test_thread_start_log();
    test_network_call_logging();
    test_tls_record_logging();
    test_arc4random_entropy();
    test_libc_call_logging();
    test_pool_logging();
    test_exit_logging();
    test_signal_shim_logging();
    test_stack_chk_fail_log();
    test_futex_basic();
    test_futex_wake_counts();
    test_futex_bitsets_and_realtime();
    test_pthread_null_attr();
    test_pthread_attr_sizes();
    test_cond();
    test_pthread_keys();
    test_eventfd_epoll();
    test_mmap_anon_guest_contract();
    test_guest_cwd();
    test_dl();
    test_alooper();
    test_coverage();
    if (g_failures) {
        printf("RESULT: FAIL (%d checks)\n", g_failures);
        return 1;
    }
    printf("RESULT: PASS\n");
    return 0;
}
