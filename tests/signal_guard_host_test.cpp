// Axiom - host test for the fatal-signal guard log formatter.
//
// Run 10's crash log had blank hex fields because the formatter omitted a
// value when it was zero (fault address 0, rax/rdi/rsi 0, module offset 0).
// Each case runs in a forked child, because the guard re-raises the signal
// with the default action after logging.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "signal_guard.h"

static int g_fail = 0;

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } \
} while (0)

static bool contains(const char *hay, const char *needle)
{
    return hay && needle && strstr(hay, needle) != nullptr;
}

static size_t count_substr(const char *hay, const char *needle)
{
    if (!hay || !needle || !*needle) return 0;
    size_t n = 0, len = strlen(needle);
    const char *p = hay;
    while ((p = strstr(p, needle)) != nullptr) {
        ++n;
        p += len;
    }
    return n;
}

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return nullptr;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return nullptr; }
    long n = ftell(f);
    if (n < 0) { fclose(f); return nullptr; }
    rewind(f);
    char *buf = (char *)calloc((size_t)n + 1, 1);
    if (!buf) { fclose(f); return nullptr; }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return nullptr;
    }
    fclose(f);
    return buf;
}

// Register the executable mapping containing `fn` so backtrace frames resolve
// as hosttest+offset in the host test (mirrors the guest's add_module call).
static bool register_host_text_module(const void *fn, const char *name)
{
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return false;
    char line[512];
    uintptr_t addr = (uintptr_t)fn;
    bool ok = false;
    while (fgets(line, sizeof(line), f)) {
        unsigned long lo = 0, hi = 0;
        char perms[8] = {};
        if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) != 3) continue;
        if (!strchr(perms, 'x')) continue;
        if (addr >= (uintptr_t)lo && addr < (uintptr_t)hi) {
            axiom::signal_guard_add_module((uintptr_t)lo, (uintptr_t)hi, name);
            ok = true;
            break;
        }
    }
    fclose(f);
    return ok;
}

__attribute__((noinline)) static void fault_null(void)
{
    // A volatile local forces a real stack frame so GCC still emits the rbp
    // chain for this leaf function under -fno-omit-frame-pointer; otherwise
    // the second walk frame would be the libc caller of main, not hosttest.
    volatile unsigned char stack_marker[8];
    stack_marker[0] = 1;
#if defined(__x86_64__)
    uint64_t v;
    // Make rax/rdi/rsi zero so the log proves zero registers are still printed.
    __asm__ __volatile__(
        "xorl %%edi, %%edi\n\t"
        "xorl %%esi, %%esi\n\t"
        "xorl %%eax, %%eax\n\t"
        "movq (%%rax), %%rax\n\t"
        : "=a"(v)
        :
        : "rdi", "rsi", "memory");
    (void)v;
#else
    volatile int *volatile p = nullptr;
    (void)*p;
#endif
    if (stack_marker[0] == 0x7f) _exit(99);
}

static void *g_fault_page = nullptr;

__attribute__((noinline)) static void fault_in_registered_module(void)
{
    volatile unsigned char c = *(volatile unsigned char *)g_fault_page;
    (void)c;
}

#if defined(__x86_64__)
extern "C" void fault_with_rbp(uintptr_t rbp_value);
__asm__(
    ".text\n"
    ".p2align 4\n"
    ".type fault_with_rbp,@function\n"
    "fault_with_rbp:\n"
    "    movq %rdi, %rbp\n"
    "    xorl %eax, %eax\n"
    "    movq (%rax), %rax\n"
    ".size fault_with_rbp, .-fault_with_rbp\n");
#elif defined(__aarch64__)
extern "C" void fault_with_rbp(uintptr_t rbp_value);
__asm__(
    ".text\n"
    ".p2align 2\n"
    ".type fault_with_rbp,%function\n"
    "fault_with_rbp:\n"
    "    mov x29, x0\n"
    "    mov x0, #0\n"
    "    ldr x0, [x0]\n"
    ".size fault_with_rbp, .-fault_with_rbp\n");
#endif

#if defined(__x86_64__) || defined(__aarch64__)
// rbp is deliberately outside every valid stack window: the handler must not
// dereference it.
static void fault_bad_rbp(void)
{
    fault_with_rbp((uintptr_t)0x10);
}

// rbp itself points at the guard page below the stack mapping: the handler
// must reject the starting frame without touching that address.
static void fault_guard_rbp(void)
{
    uintptr_t base = 0, end = 0;
    if (!axiom::signal_guard_get_thread_stack(&base, &end) || base < 16) {
        fault_null();
        return;
    }
    fault_with_rbp(base - 8);
}

// rbp points at two valid fake frames; the second frame's saved caller rbp
// points above the registered stack mapping. The walk must print both safe
// return addresses and then stop without dereferencing the out-of-window
// address (which would fault and log "nested fault").
static void fault_fake_chain(void)
{
    uintptr_t base = 0, end = 0;
    if (!axiom::signal_guard_get_thread_stack(&base, &end)) {
        fault_null();
        return;
    }
    uintptr_t fake[4];
    fake[0] = (uintptr_t)&fake[2];
    fake[1] = (uintptr_t)&fault_null;
    fake[2] = end + 8;  // beyond the readable stack mapping
    fake[3] = (uintptr_t)&fault_null;
    fault_with_rbp((uintptr_t)&fake[0]);
}
#endif

static volatile int g_overflow_stop;
__attribute__((noinline)) static int overflow_recurse(int depth)
{
    if (g_overflow_stop) return depth;
    volatile unsigned char pad[64];
    pad[0] = (unsigned char)depth;
    pad[63] = (unsigned char)(depth * 3);
    int r = overflow_recurse(depth + 1);
    // Keep the call live (no tail call) and use the buffer after the call.
    if (pad[0] == 0xff && pad[63] == 0xaa) return r + 1;
    return r;
}

static void *overflow_worker(void *p)
{
    (void)p;
    axiom::ThreadAltStackStatus st;
    memset(&st, 0, sizeof(st));
    if (!axiom::signal_guard_ensure_thread_altstack(&st)) return (void *)1;
    overflow_recurse(0);
    return nullptr;
}

static int run_fault_child(const char *log_path, void (*fault_fn)(void),
                           void (*before)(void))
{
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        axiom::GuardStatus st;
        if (!axiom::signal_guard_install(log_path, "guardtest", &st)) _exit(101);
        if (before) before();
        fault_fn();
        _exit(102);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) != pid) return -1;
    return status;
}

static bool died_from_sigsegv(int status)
{
    if (WIFSIGNALED(status)) return WTERMSIG(status) == SIGSEGV;
    // The handler resets SIGSEGV to SIG_DFL, kills itself and calls _exit;
    // while the handled signal is blocked, _exit wins with 128 + signo.
    return WIFEXITED(status) && WEXITSTATUS(status) == 128 + SIGSEGV;
}

static void test_stack_window_registry()
{
    axiom::ThreadAltStackStatus alt;
    memset(&alt, 0, sizeof(alt));
    CHECK(axiom::signal_guard_ensure_thread_altstack(&alt));
    uintptr_t base = 0, end = 0;
    CHECK(axiom::signal_guard_get_thread_stack(&base, &end));
    int marker = 0;
    CHECK(base != 0 && end > base);
    CHECK((uintptr_t)&marker >= base && (uintptr_t)&marker < end);
    uintptr_t saved_base = base, saved_end = end;

    axiom::signal_guard_clear_thread_stack();
    base = end = 0;
    CHECK(!axiom::signal_guard_get_thread_stack(&base, &end));
    CHECK(!axiom::signal_guard_get_thread_stack(nullptr, nullptr));
    CHECK(!axiom::signal_guard_set_thread_stack(nullptr, 4096));
    CHECK(!axiom::signal_guard_set_thread_stack((const void *)0x1000, 0));
    CHECK(axiom::signal_guard_set_thread_stack((const void *)saved_base,
                                               (size_t)(saved_end - saved_base)));
    CHECK(axiom::signal_guard_get_thread_stack(&base, &end));
    CHECK(base == saved_base && end == saved_end);
    axiom::signal_guard_clear_thread_stack();
    // Re-register through the normal ensure path for subsequent tests.
    CHECK(axiom::signal_guard_ensure_thread_altstack(&alt));
    CHECK(axiom::signal_guard_get_thread_stack(&base, &end));
    CHECK(base != 0 && end > base);
}

struct AltStackCheck {
    bool ok;
    bool installed_now;
    bool idempotent;
    bool query_matches;
    bool released_disabled;
    void *sp;
    size_t size;
};

static void *altstack_worker(void *p)
{
    AltStackCheck *c = (AltStackCheck *)p;
    axiom::ThreadAltStackStatus st;
    memset(&st, 0, sizeof(st));
    c->ok = axiom::signal_guard_ensure_thread_altstack(&st);
    c->installed_now = st.installed_now;
    c->sp = st.sp;
    c->size = st.size;

    axiom::ThreadAltStackStatus st2;
    memset(&st2, 0, sizeof(st2));
    bool ok2 = axiom::signal_guard_ensure_thread_altstack(&st2);
    c->idempotent = ok2 && !st2.installed_now && st2.sp == st.sp &&
                    st2.size == st.size;

    stack_t cur;
    memset(&cur, 0, sizeof(cur));
    if (sigaltstack(nullptr, &cur) == 0) {
        c->query_matches = !(cur.ss_flags & SS_DISABLE) &&
                           cur.ss_sp == st.sp && cur.ss_size == st.size;
    }
    axiom::signal_guard_release_thread_altstack();
    memset(&cur, 0, sizeof(cur));
    if (sigaltstack(nullptr, &cur) == 0) {
        c->released_disabled = (cur.ss_flags & SS_DISABLE) != 0;
    }
    return nullptr;
}

static void *fault_worker(void *p)
{
    (void)p;
    axiom::ThreadAltStackStatus st;
    axiom::signal_guard_ensure_thread_altstack(&st);
    fault_null();
    return nullptr;
}

static void test_worker_altstack()
{
    AltStackCheck c;
    memset(&c, 0, sizeof(c));
    pthread_t th;
    CHECK(pthread_create(&th, nullptr, altstack_worker, &c) == 0);
    pthread_join(th, nullptr);
    CHECK(c.ok);
    CHECK(c.installed_now);
    CHECK(c.idempotent);
    CHECK(c.query_matches);
    CHECK(c.released_disabled);
    CHECK(c.sp != nullptr && c.size == 64 * 1024);
}

static void setup_registered_fault_page()
{
    g_fault_page = mmap(nullptr, 4096, PROT_NONE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_fault_page == MAP_FAILED) {
        g_fault_page = nullptr;
        return;
    }
    axiom::signal_guard_add_module((uintptr_t)g_fault_page,
                                   (uintptr_t)g_fault_page + 4096,
                                   "fakemod");
}

int main()
{
    CHECK(register_host_text_module((const void *)&fault_null, "hosttest"));
    test_stack_window_registry();

    char tmpl1[] = "./signal_guard_test_null_XXXXXX";
    int fd1 = mkstemp(tmpl1);
    CHECK(fd1 >= 0);
    if (fd1 >= 0) close(fd1);
    if (fd1 < 0) return 1;

    int st1 = run_fault_child(tmpl1, fault_null, nullptr);
    CHECK(st1 >= 0);
    CHECK(died_from_sigsegv(st1));
    char *log1 = read_file(tmpl1);
    CHECK(log1 != nullptr);
    if (log1) {
        CHECK(contains(log1, "SIGNAL: caught SIGSEGV tag=guardtest\n"));
        CHECK(contains(log1, "SIGNAL: fault address=0x0\n"));
        CHECK(contains(log1, "SIGNAL: si_code=0x1\n"));
        CHECK(contains(log1, "SIGNAL: module=unknown offset=0x0\n"));
        CHECK(!contains(log1, "fault address=\n"));
        CHECK(!contains(log1, "offset=\n"));
        CHECK(!contains(log1, "rip=\n"));
        CHECK(contains(log1, "SIGNAL: frames (rbp walk, innermost first):\n"));
#if defined(__x86_64__)
        CHECK(contains(log1, "SIGNAL: rip=0x"));
        CHECK(contains(log1, "SIGNAL: rax=0x0 rdi=0x0\n"));
        CHECK(contains(log1, "SIGNAL: rsi=0x0\n"));
        CHECK(contains(log1, "SIGNAL: frame 0x0: hosttest+0x"));
        CHECK(contains(log1, "SIGNAL: frame 0x1: hosttest+0x"));
        CHECK(count_substr(log1, "SIGNAL: frame ") <= 32);
#endif
        free(log1);
    }
    unlink(tmpl1);

    char tmpl2[] = "./signal_guard_test_mod_XXXXXX";
    int fd2 = mkstemp(tmpl2);
    CHECK(fd2 >= 0);
    if (fd2 >= 0) close(fd2);
    if (fd2 < 0) return 1;

    setup_registered_fault_page();
    int st2 = run_fault_child(tmpl2, fault_in_registered_module, nullptr);
    CHECK(st2 >= 0);
    CHECK(died_from_sigsegv(st2));
    CHECK(g_fault_page != nullptr);
    char *log2 = read_file(tmpl2);
    CHECK(log2 != nullptr);
    if (log2) {
        CHECK(contains(log2, "SIGNAL: module=fakemod offset=0x0\n"));
        if (g_fault_page) {
            char line[128];
            snprintf(line, sizeof(line), "SIGNAL: fault address=0x%llx\n",
                     (unsigned long long)(uintptr_t)g_fault_page);
            CHECK(contains(log2, line));
        }
        free(log2);
    }
    unlink(tmpl2);

    if (g_fault_page) munmap(g_fault_page, 4096);

    test_worker_altstack();

    char tmpl3[] = "./signal_guard_test_worker_XXXXXX";
    int fd3 = mkstemp(tmpl3);
    CHECK(fd3 >= 0);
    if (fd3 >= 0) close(fd3);
    if (fd3 < 0) return 1;
    pid_t pid3 = fork();
    if (pid3 == 0) {
        axiom::GuardStatus st;
        if (!axiom::signal_guard_install(tmpl3, "guardworker", &st)) _exit(101);
        pthread_t w;
        if (pthread_create(&w, nullptr, fault_worker, nullptr) != 0) _exit(103);
        pthread_join(w, nullptr);
        _exit(104);
    }
    int status3 = 0;
    CHECK(pid3 > 0 && waitpid(pid3, &status3, 0) == pid3);
    CHECK(died_from_sigsegv(status3));
    char *log3 = read_file(tmpl3);
    CHECK(log3 != nullptr);
    if (log3) {
        CHECK(contains(log3, "SIGNAL: caught SIGSEGV tag=guardworker\n"));
        free(log3);
    }
    unlink(tmpl3);

#if defined(__x86_64__) || defined(__aarch64__)
    // Invalid rbp: skip the walk without dereferencing it.
    char tmpl4[] = "./signal_guard_test_badrbp_XXXXXX";
    int fd4 = mkstemp(tmpl4);
    CHECK(fd4 >= 0);
    if (fd4 >= 0) close(fd4);
    if (fd4 < 0) return 1;
    int st4 = run_fault_child(tmpl4, fault_bad_rbp, nullptr);
    CHECK(st4 >= 0);
    CHECK(died_from_sigsegv(st4));
    char *log4 = read_file(tmpl4);
    CHECK(log4 != nullptr);
    if (log4) {
        CHECK(contains(log4, "SIGNAL: frames (rbp walk, innermost first):\n"));
        CHECK(contains(log4, "SIGNAL: frames skipped: rbp outside stack window\n"));
        CHECK(!contains(log4, "SIGNAL: frame 0x0:"));
        CHECK(!contains(log4, "nested fault"));
        free(log4);
    }
    unlink(tmpl4);

    // Starting rbp inside the guard page: reject before touching it.
    char tmpl5[] = "./signal_guard_test_guardrbp_XXXXXX";
    int fd5 = mkstemp(tmpl5);
    CHECK(fd5 >= 0);
    if (fd5 >= 0) close(fd5);
    if (fd5 < 0) return 1;
    int st5 = run_fault_child(tmpl5, fault_guard_rbp, nullptr);
    CHECK(st5 >= 0);
    CHECK(died_from_sigsegv(st5));
    char *log5 = read_file(tmpl5);
    CHECK(log5 != nullptr);
    if (log5) {
        CHECK(contains(log5, "SIGNAL: frames (rbp walk, innermost first):\n"));
        CHECK(contains(log5, "SIGNAL: frames skipped: rbp outside stack window\n"));
        CHECK(!contains(log5, "SIGNAL: frame 0x0:"));
        CHECK(!contains(log5, "nested fault"));
        free(log5);
    }
    unlink(tmpl5);

    // Valid nested fake frames whose next saved rbp points above the stack
    // window: both safe frames print, the out-of-window address is not read.
    char tmpl5b[] = "./signal_guard_test_chain_XXXXXX";
    int fd5b = mkstemp(tmpl5b);
    CHECK(fd5b >= 0);
    if (fd5b >= 0) close(fd5b);
    if (fd5b < 0) return 1;
    int st5b = run_fault_child(tmpl5b, fault_fake_chain, nullptr);
    CHECK(st5b >= 0);
    CHECK(died_from_sigsegv(st5b));
    char *log5b = read_file(tmpl5b);
    CHECK(log5b != nullptr);
    if (log5b) {
        CHECK(contains(log5b, "SIGNAL: frames (rbp walk, innermost first):\n"));
        CHECK(contains(log5b, "SIGNAL: frame 0x0: hosttest+0x"));
        CHECK(contains(log5b, "SIGNAL: frame 0x1: hosttest+0x"));
        CHECK(!contains(log5b, "SIGNAL: frame 0x2:"));
        CHECK(count_substr(log5b, "SIGNAL: frame ") == 2);
        CHECK(!contains(log5b, "nested fault"));
        free(log5b);
    }
    unlink(tmpl5b);
#endif

    // Real stack exhaustion on a 64 KiB worker stack: the handler runs on
    // the thread's alternate stack and the bounded walk reads only within the
    // registered readable mapping, then the default action terminates.
    char tmpl6[] = "./signal_guard_test_overflow_XXXXXX";
    int fd6 = mkstemp(tmpl6);
    CHECK(fd6 >= 0);
    if (fd6 >= 0) close(fd6);
    if (fd6 < 0) return 1;
    pid_t pid6 = fork();
    if (pid6 == 0) {
        axiom::GuardStatus st;
        if (!axiom::signal_guard_install(tmpl6, "overflowtest", &st)) _exit(101);
        pthread_attr_t ha;
        if (pthread_attr_init(&ha) != 0) _exit(102);
        if (pthread_attr_setstacksize(&ha, 64 * 1024) != 0) _exit(103);
        pthread_t w;
        if (pthread_create(&w, &ha, overflow_worker, nullptr) != 0) _exit(104);
        pthread_attr_destroy(&ha);
        pthread_join(w, nullptr);
        _exit(105);
    }
    int status6 = 0;
    CHECK(pid6 > 0 && waitpid(pid6, &status6, 0) == pid6);
    CHECK(died_from_sigsegv(status6));
    char *log6 = read_file(tmpl6);
    CHECK(log6 != nullptr);
    if (log6) {
        CHECK(contains(log6, "SIGNAL: caught SIGSEGV tag=overflowtest\n"));
        CHECK(contains(log6, "SIGNAL: frames (rbp walk, innermost first):\n"));
        CHECK(!contains(log6, "nested fault"));
        CHECK(contains(log6, "SIGNAL: frame 0x0: hosttest+0x"));
        CHECK(count_substr(log6, "SIGNAL: frame ") >= 2);
        CHECK(count_substr(log6, "SIGNAL: frame ") <= 32);
        free(log6);
    }
    unlink(tmpl6);

    // Sampler walk uses the same registered stack window instead of the old
    // rsp+8 MiB ceiling, and returns normally.
    char tmpl7[] = "./signal_guard_test_sample_XXXXXX";
    int fd7 = mkstemp(tmpl7);
    CHECK(fd7 >= 0);
    if (fd7 >= 0) close(fd7);
    if (fd7 < 0) return 1;
    axiom::GuardStatus st7;
    CHECK(axiom::signal_guard_install(tmpl7, "sampletest", &st7));
    CHECK(axiom::signal_guard_install_sampler());
    CHECK(axiom::signal_guard_sampler_owns());
    int before_samples = axiom::signal_guard_sample_count();
    raise(SIGUSR1);
    CHECK(axiom::signal_guard_sample_count() == before_samples + 1);
    char *log7 = read_file(tmpl7);
    CHECK(log7 != nullptr);
    if (log7) {
        CHECK(contains(log7, "SAMPLE: watchdog signal delivered\n"));
        CHECK(contains(log7, "SAMPLE: frames (rbp walk, innermost first):\n"));
        CHECK(count_substr(log7, "SAMPLE: frame ") <= 32);
        free(log7);
    }
    unlink(tmpl7);

    if (g_fail) {
        printf("RESULT: FAIL (%d checks)\n", g_fail);
        return 1;
    }
    printf("RESULT: PASS\n");
    return 0;
}
