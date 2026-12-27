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

__attribute__((noinline)) static void fault_null(void)
{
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
}

static void *g_fault_page = nullptr;

__attribute__((noinline)) static void fault_in_registered_module(void)
{
    volatile unsigned char c = *(volatile unsigned char *)g_fault_page;
    (void)c;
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
#if defined(__x86_64__)
        CHECK(contains(log1, "SIGNAL: rip=0x"));
        CHECK(contains(log1, "SIGNAL: rax=0x0 rdi=0x0\n"));
        CHECK(contains(log1, "SIGNAL: rsi=0x0\n"));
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

    if (g_fail) {
        printf("RESULT: FAIL (%d checks)\n", g_fail);
        return 1;
    }
    printf("RESULT: PASS\n");
    return 0;
}
