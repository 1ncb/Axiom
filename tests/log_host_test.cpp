// Axiom - host regression test for concurrent console logging.
//
// Run 16 crashed in musl fputc because the engine's main thread and worker
// threads wrote to the same unlocked FILE* through axiom_log(). This test
// hammers axiom_log()/axiom_log_soft() from many threads, then verifies that
// every line is intact, every expected line is present exactly once, the
// logger's counters match the file, first-error tracking is race-safe, and a
// re-entrant screen callback does not deadlock.

#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <atomic>
#include <string>
#include <vector>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#define AXIOM_LOG_MAX_LINES 200000
#include "axiom_log.h"
#pragma clang diagnostic pop

static int g_fail = 0;

#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } \
} while (0)

static const char kTail[] =
    "abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";

static const int kThreads = 8;
static const int kItersA = 1200;
static const int kItersB = 50;

static std::atomic<int> g_start(0);
static std::atomic<int> g_screen_calls(0);

struct WorkerArg {
    int id;
    int iters;
    int mode;
};

static void *worker(void *p)
{
    WorkerArg *a = (WorkerArg *)p;
    while (g_start.load(std::memory_order_acquire) == 0) {
        sched_yield();
    }
    for (int seq = 0; seq < a->iters; ++seq) {
        if (a->mode == 0) {
            if (seq % 3 == 0) {
                axiom_log_soft("FAIL soft worker=%02d seq=%04d tail=%s",
                               a->id, seq, kTail);
            } else {
                axiom_log("LOG worker=%02d seq=%04d tail=%s", a->id, seq,
                          kTail);
            }
        } else {
            if (seq == 0) {
                axiom_log("FATAL race worker=%02d seq=%04d tail=%s", a->id,
                          seq, kTail);
            } else {
                axiom_log("LOG2 worker=%02d seq=%04d tail=%s", a->id, seq,
                          kTail);
            }
        }
    }
    return nullptr;
}

// Intentionally logs from inside the screen callback: axiom_log must invoke
// callbacks with axlog_mutex unlocked.
static void screen_cb(const char *line)
{
    (void)line;
    g_screen_calls.fetch_add(1, std::memory_order_relaxed);
    axiom_log_soft("screen callback reentry");
}

static bool build_expected(const char *prefix, int worker, int seq,
                          char *out, size_t cap)
{
    snprintf(out, cap, "%s worker=%02d seq=%04d tail=%s", prefix, worker, seq,
             kTail);
    return true;
}

static bool validate_worker_line(const char *line, bool phase_b,
                                 std::vector<int> *seen)
{
    const char *prefixes_a[] = {"LOG", "FAIL soft"};
    const char *prefixes_b[] = {"FATAL race", "LOG2"};
    const char **prefixes = phase_b ? prefixes_b : prefixes_a;
    for (int k = 0; k < 2; ++k) {
        char pattern[96];
        snprintf(pattern, sizeof(pattern), "%s worker=%%d seq=%%d tail=%%127s",
                 prefixes[k]);
        int w = -1, s = -1;
        char tail[128] = {0};
        if (sscanf(line, pattern, &w, &s, tail) != 3) continue;
        char expected[512];
        build_expected(prefixes[k], w, s, expected, sizeof(expected));
        if (strcmp(line, expected) != 0) return false;
        if (w < 0 || w >= kThreads || s < 0) return false;
        int iters = phase_b ? kItersB : kItersA;
        if (s >= iters) return false;
        if (!phase_b) {
            bool should_be_soft = (s % 3 == 0);
            if (should_be_soft != (k == 1)) return false;
        } else if ((s == 0) != (k == 0)) {
            return false;
        }
        int idx = w * iters + s;
        if ((*seen)[idx]) return false;
        (*seen)[idx] = 1;
        return true;
    }
    return false;
}

int main()
{
    // Silence the per-line stdout mirror while keeping the public API path.
    int saved_stdout = dup(STDOUT_FILENO);
    int devnull_fd = open("/dev/null", O_WRONLY);
    CHECK(saved_stdout >= 0 && devnull_fd >= 0);
    if (saved_stdout >= 0 && devnull_fd >= 0)
        CHECK(dup2(devnull_fd, STDOUT_FILENO) >= 0);

    char path[] = "./axiom_log_test_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) {
        if (saved_stdout >= 0)
            dup2(saved_stdout, STDOUT_FILENO);
        return 1;
    }
    FILE *f = fdopen(fd, "w+");
    CHECK(f != nullptr);
    if (!f) {
        close(fd);
        unlink(path);
        return 1;
    }

    // Wire the header's static state to the temp file (no /data writes).
    axlog_file = f;
    axlog_sock = -1;
    axlog_udp_ready = 0;
    axlog_udp_sent = 0;
    axlog_udp_err = 0;
    axlog_lines = 0;
    axlog_dropped = 0;
    snprintf(axlog_spike, sizeof(axlog_spike), "TEST");
    axlog_first_error[0] = '\0';
    axiom_log_set_screen(nullptr);

    // Phase A: concurrent ordinary + soft lines. Soft lines contain FAIL and
    // must never populate first_error.
    {
        WorkerArg args[kThreads];
        pthread_t th[kThreads];
        g_start.store(0, std::memory_order_release);
        for (int i = 0; i < kThreads; ++i) {
            args[i] = {i, kItersA, 0};
            CHECK(pthread_create(&th[i], nullptr, worker, &args[i]) == 0);
        }
        g_start.store(1, std::memory_order_release);
        for (int i = 0; i < kThreads; ++i) CHECK(pthread_join(th[i], nullptr) == 0);
        CHECK(axlog_first_error[0] == '\0');
        CHECK(axlog_lines == (unsigned)(kThreads * kItersA));
    }

    // Phase B: every thread races to record the first FATAL line.
    char first_before[512];
    first_before[0] = '\0';
    {
        WorkerArg args[kThreads];
        pthread_t th[kThreads];
        g_start.store(0, std::memory_order_release);
        for (int i = 0; i < kThreads; ++i) {
            args[i] = {i, kItersB, 1};
            CHECK(pthread_create(&th[i], nullptr, worker, &args[i]) == 0);
        }
        g_start.store(1, std::memory_order_release);
        for (int i = 0; i < kThreads; ++i) CHECK(pthread_join(th[i], nullptr) == 0);
        CHECK(axlog_lines == (unsigned)(kThreads * (kItersA + kItersB)));
        snprintf(first_before, sizeof(first_before), "%s", axlog_first_error);
        CHECK(first_before[0] != '\0');
        int w = -1, s = -1;
        char tail[128] = {0};
        if (sscanf(first_before, "FATAL race worker=%d seq=%d tail=%127s",
                   &w, &s, tail) == 3) {
            char expected[512];
            build_expected("FATAL race", w, s, expected, sizeof(expected));
            CHECK(strcmp(first_before, expected) == 0);
            CHECK(s == 0);
            CHECK(w >= 0 && w < kThreads);
            CHECK(strcmp(tail, kTail) == 0);
        } else {
            CHECK(false);
        }
    }

    // Phase C: screen callbacks re-enter the logger after unlock.
    g_screen_calls.store(0, std::memory_order_relaxed);
    axiom_log_set_screen(screen_cb);
    axiom_log_step("host step");
    // Quiet breadcrumb updates last_step.txt only: no log line, no screen
    // callback, no line counter change (used per constructor).
    axiom_log_breadcrumb("quiet breadcrumb");
    CHECK(axlog_lines == (unsigned)(kThreads * (kItersA + kItersB)) + 2);
    CHECK(g_screen_calls.load() == 1);
    axiom_log_result("PASS", "key=value", nullptr);
    CHECK(g_screen_calls.load() == 6);

    const unsigned expected_emits =
        (unsigned)(kThreads * (kItersA + kItersB)) + 1 + 1 + 5 + 5;
    // +1 STEP, +1 reentry from step, +5 result block, +5 result callbacks
    // (the six callback invocations include the one from axiom_log_step).
    CHECK(axlog_lines == expected_emits);
    axiom_log_shutdown();
    CHECK(axlog_lines == expected_emits + 1);
    CHECK(axlog_file == nullptr);
    CHECK(axlog_dropped == 0);

    // Read the whole log back and verify every line.
    FILE *rf = fopen(path, "rb");
    CHECK(rf != nullptr);
    if (!rf) {
        unlink(path);
        return 1;
    }

    std::vector<int> seenA(kThreads * kItersA, 0);
    std::vector<int> seenB(kThreads * kItersB, 0);
    int total_lines = 0;
    int step_lines = 0;
    int result_hdr = 0;
    int verdict_lines = 0;
    int key_lines = 0;
    int err_lines = 0;
    int end_lines = 0;
    int reentry_lines = 0;
    int done_lines = 0;
    bool saw_a = false, saw_b = false;

    char *line = nullptr;
    size_t cap = 0;
    ssize_t got;
    while ((got = getline(&line, &cap, rf)) >= 0) {
        ++total_lines;
        if (got == 0 || line[got - 1] != '\n') {
            CHECK(false);
            continue;
        }
        line[got - 1] = '\0';
        if (strcmp(line, "STEP: host step") == 0) {
            ++step_lines;
        } else if (strcmp(line, "=== AXIOM RESULT: TEST ===") == 0) {
            ++result_hdr;
        } else if (strcmp(line, "PASS") == 0) {
            ++verdict_lines;
        } else if (strcmp(line, "key=value") == 0) {
            ++key_lines;
        } else if (strcmp(line, "=== END ===") == 0) {
            ++end_lines;
        } else if (strcmp(line, "screen callback reentry") == 0) {
            ++reentry_lines;
        } else if (strncmp(line, "first error: ", 13) == 0) {
            ++err_lines;
            char expected_err[600];
            snprintf(expected_err, sizeof(expected_err), "first error: %s",
                     first_before);
            CHECK(strcmp(line, expected_err) == 0);
        } else if (strncmp(line, "axiom_log: done. ", 17) == 0) {
            ++done_lines;
            char expected_done[320];
            snprintf(expected_done, sizeof(expected_done),
                     "axiom_log: done. lines=%u dropped=0 file=ok udp=off "
                     "sent=0 err=0",
                     expected_emits);
            CHECK(strcmp(line, expected_done) == 0);
        } else if (strncmp(line, "LOG ", 4) == 0 ||
                   strncmp(line, "FAIL soft ", 10) == 0) {
            if (!validate_worker_line(line, false, &seenA)) CHECK(false);
            saw_a = true;
        } else if (strncmp(line, "FATAL race ", 11) == 0 ||
                   strncmp(line, "LOG2 ", 5) == 0) {
            if (!validate_worker_line(line, true, &seenB)) CHECK(false);
            saw_b = true;
        } else {
            fprintf(stderr, "unexpected log line: %s\n", line);
            CHECK(false);
        }
    }
    free(line);
    fclose(rf);
    unlink(path);

    CHECK(saw_a && saw_b);
    for (int v : seenA) CHECK(v == 1);
    for (int v : seenB) CHECK(v == 1);
    CHECK(total_lines == (int)(expected_emits + 1));
    CHECK(step_lines == 1);
    CHECK(result_hdr == 1);
    CHECK(verdict_lines == 1);
    CHECK(key_lines == 1);
    CHECK(err_lines == 1);
    CHECK(end_lines == 1);
    CHECK(reentry_lines == 6);
    CHECK(done_lines == 1);

    fflush(stdout);
    if (saved_stdout >= 0) {
        dup2(saved_stdout, STDOUT_FILENO);
        close(saved_stdout);
    }
    if (devnull_fd >= 0) close(devnull_fd);

    printf("log_host_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
