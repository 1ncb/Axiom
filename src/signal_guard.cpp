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

// ---- Orbis runtime ABI vs OpenOrbis musl compile-time headers ---------------
//
// OpenOrbis v0.5.4 ships Linux-style signal/time headers, but the console's
// libkernel implements the FreeBSD-derived Orbis ABI. These layouts were
// confirmed against shadPS4, RPCSX and fpPS4 and by P4 run 5's console log:
//
//   * ucontext_t: Sigset sigmask (16 bytes), 48 reserved bytes, Mcontext at
//     offset 0x40 (size 0x500). Linux/OpenOrbis's ucontext_t starts its
//     gregs[23] at offset 0x28 and places rip at +0xa8, so reading through it
//     turned constructor-2's r13/r12/rax/r8/r9 into bogus RIP/RSP/RBP/RAX/RDI.
//   * stack_t: sp@0, size@8, flags@16 (24 bytes). OpenOrbis's stack_t puts
//     flags@8 and size@16, so sigaltstack saw size=0, flags=0x10000 -> EINVAL.
//   * struct sigaction: handler@0, flags@8, mask@12 matches Orbis, but the
//     flag bits differ: Orbis SA_ONSTACK=1, SA_RESTART=2, SA_SIGINFO=0x40
//     (OpenOrbis's Linux-style SA_SIGINFO=4 is Orbis SA_RESETHAND; it reset
//     the sampled disposition to SIG_DFL after the first sample, stopping
//     the watchdog).
//   * signal numbers are FreeBSD-derived, not Linux: SIGBUS=10 (not 7) and
//     SIGUSR1=30 (not 10). Run 5's sampler installed and sent number 10,
//     which is SIGBUS on Orbis, so it sampled once and reset that handler;
//     the guard's SIGBUS installation also targeted SIGEMT (7) instead.
#if defined(AXIOM_ORBIS)
constexpr int kSaOnStack = 0x0001;
constexpr int kSaRestart = 0x0002;
constexpr int kSaSigInfo = 0x0040;
constexpr int kSigIll = 4;
constexpr int kSigAbrt = 6;
constexpr int kSigFpe = 8;
constexpr int kSigBus = 10;
constexpr int kSigSegv = 11;
constexpr int kSigUsr1 = 30;

struct OrbisSigStack {
    void *ss_sp;
    size_t ss_size;
    int ss_flags;
    int ss_align;
};
static_assert(sizeof(OrbisSigStack) == 24, "Orbis stack_t size");
static_assert(offsetof(OrbisSigStack, ss_size) == 8, "Orbis stack_t size offset");
static_assert(offsetof(OrbisSigStack, ss_flags) == 16, "Orbis stack_t flags offset");

// Absolute byte offsets in the Orbis Ucontext (Ucontext + Mcontext at 0x40).
constexpr size_t kUcRdi = 0x48;
constexpr size_t kUcRsi = 0x50;
constexpr size_t kUcRax = 0x78;
constexpr size_t kUcRbp = 0x88;
constexpr size_t kUcRip = 0xe0;
constexpr size_t kUcRsp = 0xf8;

uint64_t read_u64(const void *base, size_t off)
{
    uint64_t v = 0;
    memcpy(&v, (const char *)base + off, sizeof(v));
    return v;
}
#else
constexpr int kSaOnStack = SA_ONSTACK;
constexpr int kSaRestart = SA_RESTART;
constexpr int kSaSigInfo = SA_SIGINFO;
constexpr int kSigIll = SIGILL;
constexpr int kSigAbrt = SIGABRT;
constexpr int kSigFpe = SIGFPE;
constexpr int kSigBus = SIGBUS;
constexpr int kSigSegv = SIGSEGV;
constexpr int kSigUsr1 = SIGUSR1;
#endif

const int kSignals[] = {kSigIll, kSigSegv, kSigBus, kSigFpe, kSigAbrt};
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

void emit_fields(const char *a, const char *b, const char *c,
                 bool has_hex, uint64_t hex, const char *d,
                 bool has_hex2, uint64_t hex2)
{
    char buf[512];
    char *p = buf;
    char *end = buf + sizeof(buf) - 2;
    p = put_str(p, end, a ? a : "");
    if (b) p = put_str(p, end, b);
    if (c) p = put_str(p, end, c);
    // Presence is explicit: a zero value (fault address 0, rax/rdi/rsi 0,
    // module offset 0) must still print as 0x0 instead of looking blank.
    if (has_hex) {
        p = put_str(p, end, "0x");
        p = put_hex(p, end, hex);
    }
    if (d) p = put_str(p, end, d);
    if (has_hex2) {
        p = put_str(p, end, "0x");
        p = put_hex(p, end, hex2);
    }
    *p++ = '\n';
    write_all(buf, (size_t)(p - buf));
}

void emit(const char *a, const char *b = nullptr, const char *c = nullptr,
          const char *d = nullptr)
{
    emit_fields(a, b, c, false, 0, d, false, 0);
}

void emit_hex(const char *a, const char *b, const char *c, uint64_t hex,
              const char *d = nullptr)
{
    emit_fields(a, b, c, true, hex, d, false, 0);
}

void emit_hex2(const char *a, const char *b, const char *c, uint64_t hex,
               const char *d, uint64_t hex2)
{
    emit_fields(a, b, c, true, hex, d, true, hex2);
}

const char *signal_name(int sig)
{
    switch (sig) {
    case kSigIll: return "SIGILL";
    case kSigSegv: return "SIGSEGV";
    case kSigBus: return "SIGBUS";
    case kSigFpe: return "SIGFPE";
    case kSigAbrt: return "SIGABRT";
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

bool regs_from(ucontext_t *uc, uintptr_t *rip, uintptr_t *rsp, uintptr_t *rbp,
               uintptr_t *rax, uintptr_t *rdi, uintptr_t *rsi)
{
    if (!uc) return false;
#if defined(AXIOM_ORBIS)
    const void *p = (const void *)uc;
    *rip = (uintptr_t)read_u64(p, kUcRip);
    *rsp = (uintptr_t)read_u64(p, kUcRsp);
    *rbp = (uintptr_t)read_u64(p, kUcRbp);
    *rax = (uintptr_t)read_u64(p, kUcRax);
    *rdi = (uintptr_t)read_u64(p, kUcRdi);
    *rsi = (uintptr_t)read_u64(p, kUcRsi);
    return true;
#elif defined(__x86_64__) && defined(REG_RIP)
    greg_t *g = uc->uc_mcontext.gregs;
    *rip = (uintptr_t)g[REG_RIP];
    *rsp = (uintptr_t)g[REG_RSP];
    *rbp = (uintptr_t)g[REG_RBP];
    *rax = (uintptr_t)g[REG_RAX];
    *rdi = (uintptr_t)g[REG_RDI];
    *rsi = (uintptr_t)g[REG_RSI];
    return true;
#else
    (void)rip;
    (void)rsp;
    (void)rbp;
    (void)rax;
    (void)rdi;
    (void)rsi;
    return false;
#endif
}

void handler(int sig, siginfo_t *info, void *uctx)
{
    // Deliberate self-test (signal_guard_selftest): a raise()-generated SIGSEGV
    // has a valid return context, so logging and returning is safe.
    if (g_probe && sig == kSigSegv) {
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
    emit("SIGNAL: caught ", signal_name(sig), " tag=", g_tag);
    emit_hex("SIGNAL: fault address=", nullptr, nullptr, addr);
    emit_hex("SIGNAL: si_code=", nullptr, nullptr, (uint64_t)(info ? info->si_code : 0));

    const char *mod = "unknown";
    uintptr_t off = 0;
    resolve(addr, &mod, &off);
    emit_hex("SIGNAL: module=", mod, " offset=", off);

    if (uctx) {
        uintptr_t rip = 0, rsp = 0, rbp = 0, rax = 0, rdi = 0, rsi = 0;
        if (regs_from((ucontext_t *)uctx, &rip, &rsp, &rbp, &rax, &rdi, &rsi)) {
            const char *m2 = "unknown";
            uintptr_t o2 = 0;
            resolve(rip, &m2, &o2);
            emit_hex("SIGNAL: rip=", nullptr, nullptr, rip, " (");
            write_str(m2);
            write_str("+0x");
            char tmp[32];
            char *p = put_hex(tmp, tmp + sizeof(tmp) - 1, o2);
            write_all(tmp, (size_t)(p - tmp));
            write_str(")\n");
            emit_hex2("SIGNAL: rsp=", nullptr, nullptr, rsp, " rbp=", rbp);
            emit_hex2("SIGNAL: rax=", nullptr, nullptr, rax, " rdi=", rdi);
            emit_hex("SIGNAL: rsi=", nullptr, nullptr, rsi);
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
            emit_hex("SAMPLE: rip=", nullptr, nullptr, rip);
            emit_hex("SAMPLE: module=", mod, " offset=", off);
            emit_hex2("SAMPLE: rsp=", nullptr, nullptr, rsp, " rbp=", rbp);
            emit_hex2("SAMPLE: rax=", nullptr, nullptr, rax, " rdi=", rdi);
            emit_hex("SAMPLE: rsi=", nullptr, nullptr, rsi);

            // Frame-pointer walk: [rbp] is the caller's rbp, [rbp + 8] its
            // return address (Roblox keeps frame pointers). The run-5 samples
            // named only the spin loop itself; the frames above it are what
            // name the exact call inside the constructor's init helpers
            // (malloc_init_hard's helpers at libroblox.so+0x2c8c7e0/0x2c8cae0/
            // 0x2c8cce0) and, when a shim is in the chain, its return address
            // in the Axiom binary. Every step is bounds-checked: a chain that
            // stops climbing, doubles back or climbs out of the sampled
            // thread's stack window ends the walk instead of faulting inside
            // the handler.
            emit("SAMPLE: frames (rbp walk, innermost first):");
            uintptr_t frame = rbp;
            const uintptr_t floor = rsp;
            const uintptr_t ceiling = rsp + (8u << 20);
            for (int i = 0; i < 10; ++i) {
                if (frame < floor || frame + 16 > ceiling || (frame & 7)) break;
                uint64_t next = 0, ret = 0;
                memcpy(&next, (const void *)frame, sizeof(next));
                memcpy(&ret, (const void *)(frame + 8), sizeof(ret));
                if (!ret) break;
                const char *fm = "unknown";
                uintptr_t fo = 0;
                resolve((uintptr_t)ret, &fm, &fo);
                emit_hex("SAMPLE: frame ", nullptr, nullptr, (uint64_t)i, ": ");
                write_str(fm);
                write_str("+0x");
                char tmp[32];
                char *p = put_hex(tmp, tmp + sizeof(tmp) - 1, fo);
                write_all(tmp, (size_t)(p - tmp));
                write_str("\n");
                // The chain must climb strictly inside the window.
                if (next <= frame || next >= ceiling) break;
                frame = (uintptr_t)next;
            }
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
#if defined(AXIOM_ORBIS)
    OrbisSigStack ss;
    memset(&ss, 0, sizeof(ss));
    ss.ss_sp = (void *)alt_stack_addr;
    ss.ss_size = 64 * 1024;
    ss.ss_flags = 0;
    errno = 0;
    int alt_rc = sigaltstack((const stack_t *)&ss, nullptr);
#else
    stack_t ss;
    memset(&ss, 0, sizeof(ss));
    ss.ss_sp = (void *)alt_stack_addr;
    ss.ss_size = 64 * 1024;
    ss.ss_flags = 0;
    errno = 0;
    int alt_rc = sigaltstack(&ss, nullptr);
#endif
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
    sa.sa_flags = kSaSigInfo | (alt_rc == 0 ? kSaOnStack : 0);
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
    if (sigaction(kSigUsr1, nullptr, &old) != 0) return false;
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
    sa.sa_flags = kSaSigInfo | kSaRestart;
    sigemptyset(&sa.sa_mask);
    if (sigaction(kSigUsr1, &sa, nullptr) != 0) return false;
    return sampler_is_ours();
}

bool signal_guard_sampler_owns() { return sampler_is_ours(); }

int signal_guard_sample_count() { return (int)g_samples; }

bool signal_guard_selftest()
{
    if (!signal_guard_owns(kSigSegv)) return false;
    g_probe = 1;
    raise(kSigSegv);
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
