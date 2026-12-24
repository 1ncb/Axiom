// Axiom - fatal-signal guard. See signal_guard.h.
//
// Everything the handler touches is preallocated: a log descriptor, a fixed
// module table and a fixed breadcrumb ring. Formatting is hand-written hex
// because snprintf is not guaranteed async-signal-safe.

#include "signal_guard.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stddef.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>

#if defined(__x86_64__)
#include <sys/ucontext.h>
#endif

namespace axiom {
namespace {

constexpr int kMaxModules = 64;
constexpr int kNoteCount = 32;
constexpr int kNoteLen = 160;

struct ModuleRange {
    uintptr_t base;
    uintptr_t end;
    char name[96];
};

ModuleRange g_modules[kMaxModules];
volatile int g_module_count = 0;

char g_notes[kNoteCount][kNoteLen];
volatile unsigned g_note_next = 0;

int g_fd = -1;
char g_tag[48] = "axiom";
volatile sig_atomic_t g_in_handler = 0;
volatile sig_atomic_t g_fired = 0;
volatile sig_atomic_t g_probe = 0;
volatile sig_atomic_t g_samples = 0;

const int kSignals[] = {SIGILL, SIGSEGV, SIGBUS, SIGFPE, SIGABRT};
constexpr int kSignalCount = (int)(sizeof(kSignals) / sizeof(kSignals[0]));

// ---- async-signal-safe output ------------------------------------------------

void write_all(const char *s, size_t n)
{
    if (g_fd < 0) return;
    while (n) {
        ssize_t r = write(g_fd, s, n);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) continue;
            return;
        }
        s += r;
        n -= (size_t)r;
    }
}

void write_str(const char *s)
{
    size_t n = 0;
    while (s[n]) ++n;
    write_all(s, n);
}

char *put_hex(char *p, char *end, uint64_t v)
{
    static const char digits[] = "0123456789abcdef";
    char tmp[16];
    int n = 0;
    if (v == 0) {
        if (p < end) *p++ = '0';
        return p;
    }
    while (v && n < (int)sizeof(tmp)) {
        tmp[n++] = digits[v & 0xf];
        v >>= 4;
    }
    while (n-- > 0 && p < end) *p++ = tmp[n];
    return p;
}

char *put_str(char *p, char *end, const char *s)
{
    while (*s && p < end) *p++ = *s++;
    return p;
}

void emit(const char *a, const char *b = nullptr, const char *c = nullptr,
          uint64_t hex = 0, const char *d = nullptr, uint64_t hex2 = 0)
{
    char buf[512];
    char *p = buf;
    char *end = buf + sizeof(buf) - 2;
    p = put_str(p, end, a ? a : "");
    if (b) p = put_str(p, end, b);
    if (c) p = put_str(p, end, c);
    if (hex) {
        p = put_str(p, end, "0x");
        p = put_hex(p, end, hex);
    }
    if (d) p = put_str(p, end, d);
    if (hex2) {
        p = put_str(p, end, "0x");
        p = put_hex(p, end, hex2);
    }
    *p++ = '\n';
    write_all(buf, (size_t)(p - buf));
}

const char *signal_name(int sig)
{
    switch (sig) {
    case SIGILL: return "SIGILL";
    case SIGSEGV: return "SIGSEGV";
    case SIGBUS: return "SIGBUS";
    case SIGFPE: return "SIGFPE";
    case SIGABRT: return "SIGABRT";
    default: return "SIGNAL";
    }
}

void resolve(uintptr_t addr, const char **name, uintptr_t *offset)
{
    *name = "unknown";
    *offset = 0;
    int n = g_module_count;
    for (int i = 0; i < n; ++i) {
        if (addr >= g_modules[i].base && addr < g_modules[i].end) {
            *name = g_modules[i].name;
            *offset = addr - g_modules[i].base;
            return;
        }
    }
}

#if defined(__x86_64__) && defined(REG_RIP)
bool regs_from(ucontext_t *uc, uintptr_t *rip, uintptr_t *rsp, uintptr_t *rbp,
               uintptr_t *rax, uintptr_t *rdi, uintptr_t *rsi)
{
    greg_t *g = uc->uc_mcontext.gregs;
    *rip = (uintptr_t)g[REG_RIP];
    *rsp = (uintptr_t)g[REG_RSP];
    *rbp = (uintptr_t)g[REG_RBP];
    *rax = (uintptr_t)g[REG_RAX];
    *rdi = (uintptr_t)g[REG_RDI];
    *rsi = (uintptr_t)g[REG_RSI];
    return true;
}
#else
bool regs_from(ucontext_t *, uintptr_t *, uintptr_t *, uintptr_t *, uintptr_t *,
               uintptr_t *, uintptr_t *)
{
    return false;
}
#endif

void handler(int sig, siginfo_t *info, void *uctx)
{
    // Deliberate self-test (signal_guard_selftest): a raise()-generated SIGSEGV
    // has a valid return context, so logging and returning is safe.
    if (g_probe && sig == SIGSEGV) {
        g_probe = 0;
        emit("GUARD: self-test SIGSEGV delivered to the handler (returning)");
        return;
    }
    if (g_in_handler) {
        // A fault inside the handler: give up quietly, the default action follows.
        signal(sig, SIG_DFL);
        kill(getpid(), sig);
        _exit(128 + sig);
    }
    g_in_handler = 1;
    g_fired = 1;

    uintptr_t addr = (uintptr_t)(info ? info->si_addr : 0);
    emit("SIGNAL: caught ", signal_name(sig), " tag=", 0, g_tag);
    emit("SIGNAL: fault address=", nullptr, nullptr, addr);
    emit("SIGNAL: si_code=", nullptr, nullptr, (uint64_t)(info ? info->si_code : 0));

    const char *mod = "unknown";
    uintptr_t off = 0;
    resolve(addr, &mod, &off);
    emit("SIGNAL: module=", mod, " offset=", off);

    if (uctx) {
        uintptr_t rip = 0, rsp = 0, rbp = 0, rax = 0, rdi = 0, rsi = 0;
        if (regs_from((ucontext_t *)uctx, &rip, &rsp, &rbp, &rax, &rdi, &rsi)) {
            const char *m2 = "unknown";
            uintptr_t o2 = 0;
            resolve(rip, &m2, &o2);
            emit("SIGNAL: rip=", nullptr, nullptr, rip, " (", 0);
            write_str(m2);
            write_str("+0x");
            char tmp[32];
            char *p = put_hex(tmp, tmp + sizeof(tmp) - 1, o2);
            write_all(tmp, (size_t)(p - tmp));
            write_str(")\n");
            emit("SIGNAL: rsp=", nullptr, nullptr, rsp, " rbp=", rbp);
            emit("SIGNAL: rax=", nullptr, nullptr, rax, " rdi=", rdi);
            emit("SIGNAL: rsi=", nullptr, nullptr, rsi);
        }
    }

    emit("SIGNAL: last steps (oldest first):");
    unsigned next = g_note_next;
    for (int i = 0; i < kNoteCount; ++i) {
        unsigned idx = (next + (unsigned)i) % kNoteCount;
        if (g_notes[idx][0]) emit("SIGNAL:   ", g_notes[idx]);
    }
    emit("SIGNAL: end - re-raising with the default action");

    signal(sig, SIG_DFL);
    kill(getpid(), sig);
    _exit(128 + sig);
}

// ---- sampling handler -------------------------------------------------------
// Sent by the P4 watchdog thread while another thread is stuck. It logs the
// interrupted context and returns; it never re-raises. Everything it touches is
// preallocated, like the fatal handler.
void sample_handler(int sig, siginfo_t *info, void *uctx)
{
    (void)sig;
    (void)info;
    ++g_samples;
    emit("SAMPLE: watchdog signal delivered");

    if (uctx) {
        uintptr_t rip = 0, rsp = 0, rbp = 0, rax = 0, rdi = 0, rsi = 0;
        if (regs_from((ucontext_t *)uctx, &rip, &rsp, &rbp, &rax, &rdi, &rsi)) {
            const char *mod = "unknown";
            uintptr_t off = 0;
            resolve(rip, &mod, &off);
            emit("SAMPLE: rip=", nullptr, nullptr, rip);
            emit("SAMPLE: module=", mod, " offset=", off);
            emit("SAMPLE: rsp=", nullptr, nullptr, rsp, " rbp=", rbp);
            emit("SAMPLE: rax=", nullptr, nullptr, rax, " rdi=", rdi);
            emit("SAMPLE: rsi=", nullptr, nullptr, rsi);
        }
    }

    emit("SAMPLE: last steps (oldest first):");
    unsigned next = g_note_next;
    for (int i = 0; i < kNoteCount; ++i) {
        unsigned idx = (next + (unsigned)i) % kNoteCount;
        if (g_notes[idx][0]) emit("SAMPLE:   ", g_notes[idx]);
    }
    emit("SAMPLE: end");
}

}  // namespace

static bool handler_is_ours(int sig)
{
    struct sigaction old;
    memset(&old, 0, sizeof(old));
    if (sigaction(sig, nullptr, &old) != 0) return false;
#if defined(AXIOM_ORBIS)
    return old.sa_handler == (void (*)(int))handler;
#else
    return old.sa_sigaction == handler;
#endif
}

bool signal_guard_install(const char *log_path, const char *tag,
                          GuardStatus *status)
{
    if (tag) {
        size_t n = strlen(tag);
        if (n >= sizeof(g_tag)) n = sizeof(g_tag) - 1;
        memcpy(g_tag, tag, n);
        g_tag[n] = 0;
    }
    if (log_path && g_fd < 0) {
        g_fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    }

    // Alternate stack so a stack overflow still gets a log line.
    //
    // Do not add a large alignas to this array. A 16 KiB-aligned .bss symbol
    // raises the whole section's alignment, and OpenOrbis create-fself
    // computes the read-write PT_LOAD Memsz as
    //   (last .data addr - first .data addr) + last .data size
    //     + aligned .bss size
    // without the alignment gap before .bss. That left the tail of .bss
    // outside the mapped segment (P4 run 4 faulted in .init_array before
    // main, so no log was opened). Keep the storage naturally aligned and
    // round ss_sp up by hand instead.
    static char alt_stack_storage[64 * 1024 + 16384];
    uintptr_t alt_stack_addr =
        ((uintptr_t)alt_stack_storage + 16383) & ~(uintptr_t)16383;
    stack_t ss;
    memset(&ss, 0, sizeof(ss));
    ss.ss_sp = (void *)alt_stack_addr;
    ss.ss_size = 64 * 1024;
    ss.ss_flags = 0;
    errno = 0;
    int alt_rc = sigaltstack(&ss, nullptr);
    int alt_errno = (alt_rc == 0) ? 0 : errno;

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
#if defined(AXIOM_ORBIS)
    // OpenOrbis's musl-derived <signal.h> exposes the handler union through
    // its own member macros. The storage is shared, so store the 3-argument
    // handler through sa_handler; SA_SIGINFO still delivers siginfo/ucontext.
    sa.sa_handler = (void (*)(int))handler;
#else
    sa.sa_sigaction = handler;
#endif
    // SA_ONSTACK is only meaningful once the alternate stack is installed;
    // requesting it after a failed sigaltstack hides the failure.
    sa.sa_flags = SA_SIGINFO | (alt_rc == 0 ? SA_ONSTACK : 0);
    sigemptyset(&sa.sa_mask);

    bool ok = true;
    if (status) memset(status, 0, sizeof(*status));
    if (status) {
        status->altstack_ok = (alt_rc == 0);
        status->altstack_errno = alt_errno;
        status->count = kSignalCount;
    }
    for (int i = 0; i < kSignalCount; ++i) {
        int sig = kSignals[i];
        int rc = sigaction(sig, &sa, nullptr);
        if (rc != 0) ok = false;
        if (status) {
            status->sig[i] = sig;
            status->install_rc[i] = rc;
            status->handler_ours[i] = handler_is_ours(sig);
        }
    }
    return ok;
}

bool signal_guard_owns(int sig)
{
    for (int i = 0; i < kSignalCount; ++i)
        if (kSignals[i] == sig) return handler_is_ours(sig);
    return false;
}

static bool sampler_is_ours()
{
    struct sigaction old;
    memset(&old, 0, sizeof(old));
    if (sigaction(SIGUSR1, nullptr, &old) != 0) return false;
#if defined(AXIOM_ORBIS)
    return old.sa_handler == (void (*)(int))sample_handler;
#else
    return old.sa_sigaction == sample_handler;
#endif
}

bool signal_guard_install_sampler()
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
#if defined(AXIOM_ORBIS)
    sa.sa_handler = (void (*)(int))sample_handler;
#else
    sa.sa_sigaction = sample_handler;
#endif
    // No SA_ONSTACK: the sampler must also work when the alternate stack could
    // not be installed, and it is not handling a stack overflow.
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGUSR1, &sa, nullptr) != 0) return false;
    return sampler_is_ours();
}

bool signal_guard_sampler_owns() { return sampler_is_ours(); }

int signal_guard_sample_count() { return (int)g_samples; }

bool signal_guard_selftest()
{
    if (!signal_guard_owns(SIGSEGV)) return false;
    g_probe = 1;
    raise(SIGSEGV);
    // The handler clears the flag when it was entered.
    return g_probe == 0;
}

void signal_guard_add_module(uintptr_t base, uintptr_t end, const char *name)
{
    int n = g_module_count;
    if (n >= kMaxModules || !base) return;
    g_modules[n].base = base;
    g_modules[n].end = end;
    size_t len = name ? strlen(name) : 0;
    if (len >= sizeof(g_modules[n].name)) len = sizeof(g_modules[n].name) - 1;
    if (len) memcpy(g_modules[n].name, name, len);
    g_modules[n].name[len] = 0;
    g_module_count = n + 1;
}

void signal_guard_note(const char *line)
{
    if (!line) return;
    unsigned idx = g_note_next % kNoteCount;
    size_t n = strlen(line);
    if (n >= kNoteLen) n = kNoteLen - 1;
    memcpy(g_notes[idx], line, n);
    g_notes[idx][n] = 0;
    g_note_next = (idx + 1) % kNoteCount;
}

bool signal_guard_fired()
{
    return g_fired != 0;
}

}  // namespace axiom
