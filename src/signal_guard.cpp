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
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>

#if defined(__x86_64__)
#include <sys/ucontext.h>
#endif
#include <pthread.h>
#if defined(SYS_gettid) || defined(__linux__)
#include <sys/syscall.h>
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

// ---- per-thread stack windows for bounded frame-pointer walks -----------
//
// A fatal SIGSEGV is often a stack overflow, so the handler runs on the
// thread's alternate signal stack and must never touch memory below the real
// stack mapping (the guard page is exactly what just faulted) or above it.
// Each guest thread registers the readable stack window while it is starting.
// The fixed slot table is atomic and lock-free so the signal handler can look
// up the current thread without allocating or taking a mutex. Slots are keyed
// by thread_key() and cleared when the thread releases its altstack.
constexpr int kMaxStackWindows = 256;
constexpr int kMaxWalkFrames = 32;
constexpr uintptr_t kStackSlotBusy = ~(uintptr_t)0;

struct StackWindowSlot {
    uintptr_t key;
    uintptr_t base;
    uintptr_t end;
};

StackWindowSlot g_stack_windows[kMaxStackWindows];

uintptr_t thread_key();

bool stack_window_set(uintptr_t base, uintptr_t end)
{
    uintptr_t key = thread_key();
    if (!key || key == kStackSlotBusy || !base || end <= base) return false;
    for (int i = 0; i < kMaxStackWindows; ++i) {
        uintptr_t k = __atomic_load_n(&g_stack_windows[i].key, __ATOMIC_ACQUIRE);
        if (k != 0 && k != key) continue;
        uintptr_t expected = k;
        if (!__atomic_compare_exchange_n(&g_stack_windows[i].key, &expected,
                                         kStackSlotBusy, false,
                                         __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            --i;  // slot changed under us; retry from this index
            continue;
        }
        __atomic_store_n(&g_stack_windows[i].base, base, __ATOMIC_RELAXED);
        __atomic_store_n(&g_stack_windows[i].end, end, __ATOMIC_RELAXED);
        __atomic_store_n(&g_stack_windows[i].key, key, __ATOMIC_RELEASE);
        return true;
    }
    return false;
}

void stack_window_clear()
{
    uintptr_t key = thread_key();
    if (!key || key == kStackSlotBusy) return;
    for (int i = 0; i < kMaxStackWindows; ++i) {
        if (__atomic_load_n(&g_stack_windows[i].key, __ATOMIC_ACQUIRE) != key)
            continue;
        uintptr_t expected = key;
        if (!__atomic_compare_exchange_n(&g_stack_windows[i].key, &expected,
                                         kStackSlotBusy, false,
                                         __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            --i;
            continue;
        }
        __atomic_store_n(&g_stack_windows[i].base, (uintptr_t)0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_stack_windows[i].end, (uintptr_t)0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_stack_windows[i].key, (uintptr_t)0, __ATOMIC_RELEASE);
        return;
    }
}

bool stack_window_for_current(uintptr_t *base, uintptr_t *end)
{
    uintptr_t key = thread_key();
    if (!key || key == kStackSlotBusy) return false;
    for (int i = 0; i < kMaxStackWindows; ++i) {
        if (__atomic_load_n(&g_stack_windows[i].key, __ATOMIC_ACQUIRE) != key)
            continue;
        uintptr_t b = __atomic_load_n(&g_stack_windows[i].base, __ATOMIC_RELAXED);
        uintptr_t e = __atomic_load_n(&g_stack_windows[i].end, __ATOMIC_RELAXED);
        if (b && e > b) {
            *base = b;
            *end = e;
            return true;
        }
        return false;
    }
    return false;
}

#if !defined(AXIOM_ORBIS)
// On Linux/Bionic pthread_attr_getstack() may return the guard page as the
// low end of the stack mapping. Reading /proc/self/maps while registering
// gives the actually readable mapping containing this thread's stack pointer
// and keeps the signal handler away from the guard page.
int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool parse_maps_line(const char *line, uintptr_t here, uintptr_t *base,
                     uintptr_t *end)
{
    uintptr_t lo = 0, hi = 0;
    const char *p = line;
    int d = hex_digit(*p);
    if (d < 0) return false;
    while (d >= 0) {
        lo = (lo << 4) | (uintptr_t)d;
        ++p;
        d = hex_digit(*p);
    }
    if (*p != '-') return false;
    ++p;
    d = hex_digit(*p);
    if (d < 0) return false;
    while (d >= 0) {
        hi = (hi << 4) | (uintptr_t)d;
        ++p;
        d = hex_digit(*p);
    }
    if (*p != ' ' || p[1] != 'r' || p[2] != 'w') return false;
    if (here < lo || here >= hi) return false;
    *base = lo;
    *end = hi;
    return true;
}

bool query_proc_stack_window(uintptr_t *base, uintptr_t *end)
{
    char marker;
    uintptr_t here = (uintptr_t)&marker;
    int fd = open("/proc/self/maps", O_RDONLY);
    if (fd < 0) return false;
    char buf[4096];
    size_t used = 0;
    bool found = false;
    for (;;) {
        ssize_t n = read(fd, buf + used, sizeof(buf) - 1 - used);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        used += (size_t)n;
        buf[used] = 0;
        char *line = buf;
        while (line < buf + used) {
            char *nl = strchr(line, '\n');
            if (!nl && n != 0) break;
            if (nl) *nl = 0;
            if (parse_maps_line(line, here, base, end)) {
                found = true;
                break;
            }
            if (!nl) break;
            line = nl + 1;
        }
        if (found || n == 0) break;
        size_t keep = (size_t)((buf + used) - line);
        if (keep >= sizeof(buf) - 1) keep = 0;  // absurdly long line
        if (keep) memmove(buf, line, keep);
        used = keep;
    }
    close(fd);
    return found;
}
#endif

bool query_pthread_stack_window(uintptr_t *base, uintptr_t *end)
{
    pthread_attr_t attr;
    memset(&attr, 0, sizeof(attr));
#if defined(AXIOM_ORBIS)
    if (pthread_attr_init(&attr) != 0) return false;
#endif
    int rc = pthread_getattr_np(pthread_self(), &attr);
    if (rc != 0) {
#if defined(AXIOM_ORBIS)
        pthread_attr_destroy(&attr);
#endif
        return false;
    }
    void *sa = nullptr;
    size_t sz = 0;
    bool ok = pthread_attr_getstack(&attr, &sa, &sz) == 0 && sa && sz;
#if !defined(AXIOM_ORBIS)
    if (ok) {
        size_t guard = 0;
        if (pthread_attr_getguardsize(&attr, &guard) == 0 && guard < sz) {
            sa = (void *)((uintptr_t)sa + guard);
            sz -= guard;
        }
    }
#endif
    pthread_attr_destroy(&attr);
    if (!ok) return false;
    uintptr_t b = (uintptr_t)sa;
    if (b > UINTPTR_MAX - sz) return false;
    *base = b;
    *end = b + sz;
    return true;
}

bool query_current_stack_window(uintptr_t *base, uintptr_t *end)
{
#if !defined(AXIOM_ORBIS)
    if (query_proc_stack_window(base, end)) return true;
#endif
    return query_pthread_stack_window(base, end);
}

void emit_frame_line(const char *tag, uint64_t index, uintptr_t addr)
{
    const char *mod = "unknown";
    uintptr_t off = 0;
    resolve(addr, &mod, &off);
    char buf[256];
    char *p = buf;
    char *end = buf + sizeof(buf) - 4;
    p = put_str(p, end, tag);
    p = put_str(p, end, ": frame 0x");
    p = put_hex(p, end, index);
    p = put_str(p, end, ": ");
    p = put_str(p, end, mod);
    p = put_str(p, end, "+0x");
    p = put_hex(p, end, off);
    *p++ = '\n';
    write_all(buf, (size_t)(p - buf));
}

// Bounded rbp walk shared by the fatal and sampler handlers. Every candidate
// slot is validated against the thread's registered readable stack window and
// the chain must climb strictly; no read can cross a guard page and an
// exhausted stack still reports the frames that remain readable.
void walk_rbp_frames(const char *tag, uintptr_t rsp, uintptr_t rbp)
{
    char lead[96];
    char *p = put_str(lead, lead + sizeof(lead) - 1, tag);
    p = put_str(p, lead + sizeof(lead) - 1, ": frames (rbp walk, innermost first):");
    *p = 0;
    emit(lead);
    uintptr_t base = 0, end = 0;
    if (!stack_window_for_current(&base, &end)) {
        char msg[128];
        char *q = put_str(msg, msg + sizeof(msg) - 1, tag);
        q = put_str(q, msg + sizeof(msg) - 1,
                    ": frames skipped: no stack window for this thread");
        *q = 0;
        emit(msg);
        return;
    }
    uintptr_t floor = base;
    if (rsp >= base && rsp < end) floor = rsp;
    uintptr_t frame = rbp;
    if (frame < floor || frame > end || end - frame < 16 || (frame & 7)) {
        char msg[128];
        char *q = put_str(msg, msg + sizeof(msg) - 1, tag);
        q = put_str(q, msg + sizeof(msg) - 1,
                    ": frames skipped: rbp outside stack window");
        *q = 0;
        emit(msg);
        return;
    }
    for (int i = 0; i < kMaxWalkFrames; ++i) {
        if (frame < floor || frame > end || end - frame < 16 || (frame & 7))
            break;
        uint64_t next = 0, ret = 0;
        memcpy(&next, (const void *)frame, sizeof(next));
        memcpy(&ret, (const void *)(frame + 8), sizeof(ret));
        if (!ret) break;
        emit_frame_line(tag, (uint64_t)i, (uintptr_t)ret);
        if (next <= frame || next > end || end - (uintptr_t)next < 16 ||
            ((uintptr_t)next & 7))
            break;
        frame = (uintptr_t)next;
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
#elif defined(__aarch64__)
    // Host tests on arm64 (Termux) use the Linux/Android sigcontext layout.
    // x0..x30 are the general registers, x29 is the frame pointer.
    *rip = (uintptr_t)uc->uc_mcontext.pc;
    *rsp = (uintptr_t)uc->uc_mcontext.sp;
    *rbp = (uintptr_t)uc->uc_mcontext.regs[29];
    *rax = (uintptr_t)uc->uc_mcontext.regs[0];
    *rdi = (uintptr_t)uc->uc_mcontext.regs[0];
    *rsi = (uintptr_t)uc->uc_mcontext.regs[1];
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
        // A fault inside the handler: mark it, then restore the default action.
        emit("SIGNAL: nested fault inside the guard handler; default action follows");
        signal(sig, SIG_DFL);
        kill(getpid(), sig);
        emit_hex("SIGNAL: default re-raise returned; calling _exit(128+sig) sig=",
                 nullptr, nullptr, (uint64_t)sig);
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
            walk_rbp_frames("SIGNAL", rsp, rbp);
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
    // If the re-raise did not terminate us (for example the signal is blocked
    // while the handler runs), leave a distinct final breadcrumb before exit.
    emit_hex("SIGNAL: default re-raise returned; calling _exit(128+sig) sig=",
             nullptr, nullptr, (uint64_t)sig);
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

            // Bounded frame-pointer walk over the thread's registered stack
            // window. The previous rsp+8 MiB ceiling could walk past a small
            // mapping into an unmapped/guard page while sampling.
            walk_rbp_frames("SAMPLE", rsp, rbp);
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

bool signal_guard_set_thread_stack(const void *base, size_t size)
{
    uintptr_t b = (uintptr_t)base;
    if (!b || !size || b > UINTPTR_MAX - size) return false;
    return stack_window_set(b, b + size);
}

void signal_guard_clear_thread_stack()
{
    stack_window_clear();
}

bool signal_guard_get_thread_stack(uintptr_t *base, uintptr_t *end)
{
    if (!base || !end) return false;
    return stack_window_for_current(base, end);
}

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

namespace {

constexpr size_t kAltStackSize = 64 * 1024;
constexpr size_t kAltStackAlign = 16 * 1024;

struct AltStackSlot {
    AltStackSlot *next;
    uintptr_t key;
    void *base;
    void *sp;
    size_t size;
};

AltStackSlot *g_alt_slots = nullptr;
volatile int g_alt_lock = 0;

void alt_lock()
{
    while (__atomic_exchange_n(&g_alt_lock, 1, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&g_alt_lock, __ATOMIC_RELAXED)) {
        }
    }
}

void alt_unlock()
{
    __atomic_store_n(&g_alt_lock, 0, __ATOMIC_RELEASE);
}

uintptr_t thread_key()
{
#if defined(AXIOM_ORBIS)
    return (uintptr_t)pthread_self();
#elif defined(SYS_gettid)
    return (uintptr_t)syscall(SYS_gettid);
#else
    return (uintptr_t)pthread_self();
#endif
}

bool query_altstack(void **sp, size_t *size, int *flags)
{
#if defined(AXIOM_ORBIS)
    OrbisSigStack cur;
    memset(&cur, 0, sizeof(cur));
    if (sigaltstack(nullptr, (stack_t *)&cur) != 0) return false;
    *sp = cur.ss_sp;
    *size = cur.ss_size;
    *flags = cur.ss_flags;
#else
    stack_t cur;
    memset(&cur, 0, sizeof(cur));
    if (sigaltstack(nullptr, &cur) != 0) return false;
    *sp = cur.ss_sp;
    *size = cur.ss_size;
    *flags = cur.ss_flags;
#endif
    return true;
}

bool install_altstack(void *sp, size_t size, int *err_out)
{
#if defined(AXIOM_ORBIS)
    OrbisSigStack ss;
    memset(&ss, 0, sizeof(ss));
    ss.ss_sp = sp;
    ss.ss_size = size;
    ss.ss_flags = 0;
    errno = 0;
    int rc = sigaltstack((const stack_t *)&ss, nullptr);
#else
    stack_t ss;
    memset(&ss, 0, sizeof(ss));
    ss.ss_sp = sp;
    ss.ss_size = size;
    ss.ss_flags = 0;
    errno = 0;
    int rc = sigaltstack(&ss, nullptr);
#endif
    if (rc != 0) {
        if (err_out) *err_out = errno;
        return false;
    }
    if (err_out) *err_out = 0;
    return true;
}

AltStackSlot *find_slot_locked(uintptr_t key)
{
    for (AltStackSlot *s = g_alt_slots; s; s = s->next)
        if (s->key == key) return s;
    return nullptr;
}

}  // namespace

bool signal_guard_ensure_thread_altstack(ThreadAltStackStatus *status)
{
    if (status) memset(status, 0, sizeof(*status));
    uintptr_t key = thread_key();

    // Register the readable stack window once per thread. Fatal SIGSEGV often
    // arrives after an overflow, so this must happen before the guest runs.
    uintptr_t stack_base = 0, stack_end = 0;
    if (!stack_window_for_current(&stack_base, &stack_end) &&
        query_current_stack_window(&stack_base, &stack_end)) {
        stack_window_set(stack_base, stack_end);
    }

    alt_lock();
    AltStackSlot *slot = find_slot_locked(key);
    void *sp = nullptr;
    size_t size = 0;
    if (slot) {
        sp = slot->sp;
        size = slot->size;
    }
    alt_unlock();

    if (slot) {
        // Verify the kernel still points at our stack; the guest can call
        // sigaltstack() itself. Re-install ours if it was replaced/disabled.
        void *cur_sp = nullptr;
        size_t cur_size = 0;
        int cur_flags = 0;
        bool cur_ok = query_altstack(&cur_sp, &cur_size, &cur_flags);
        if (cur_ok && !(cur_flags & SS_DISABLE) && cur_sp == sp &&
            cur_size >= size) {
            if (status) {
                status->ok = true;
                status->installed_now = false;
                status->sp = sp;
                status->size = size;
            }
            return true;
        }
        int err = 0;
        if (!install_altstack(sp, size, &err)) {
            if (status) status->err = err;
            return false;
        }
        if (status) {
            status->ok = true;
            status->installed_now = true;
            status->sp = sp;
            status->size = size;
        }
        return true;
    }

    // Runtime allocation with manual 16 KiB round-up. A large alignas on
    // static storage would raise .bss alignment, which OpenOrbis create-fself
    // under-maps (P4 run 4 died in .init_array before main).
    void *raw = malloc(kAltStackSize + kAltStackAlign);
    if (!raw) {
        if (status) status->err = ENOMEM;
        return false;
    }
    void *aligned = (void *)(((uintptr_t)raw + (kAltStackAlign - 1)) &
                             ~(uintptr_t)(kAltStackAlign - 1));
    // Touch one byte per 4 KiB page so the kernel never faults in the
    // alternate stack while delivering a signal.
    volatile unsigned char *touch = (volatile unsigned char *)aligned;
    for (size_t i = 0; i < kAltStackSize; i += 4096) touch[i] = 0;
    touch[kAltStackSize - 1] = 0;

    int err = 0;
    if (!install_altstack(aligned, kAltStackSize, &err)) {
        free(raw);
        if (status) status->err = err;
        return false;
    }

    AltStackSlot *ns = (AltStackSlot *)malloc(sizeof(*ns));
    if (!ns) {
        // The stack is installed but cannot be tracked for freeing. Leave it
        // installed so the guard is still usable; report ok.
        if (status) {
            status->ok = true;
            status->installed_now = true;
            status->sp = aligned;
            status->size = kAltStackSize;
        }
        return true;
    }
    ns->key = key;
    ns->base = raw;
    ns->sp = aligned;
    ns->size = kAltStackSize;
    alt_lock();
    ns->next = g_alt_slots;
    g_alt_slots = ns;
    alt_unlock();

    if (status) {
        status->ok = true;
        status->installed_now = true;
        status->sp = aligned;
        status->size = kAltStackSize;
    }
    return true;
}

void signal_guard_release_thread_altstack()
{
    uintptr_t key = thread_key();
    alt_lock();
    AltStackSlot **pp = &g_alt_slots;
    AltStackSlot *slot = nullptr;
    while (*pp) {
        if ((*pp)->key == key) {
            slot = *pp;
            *pp = slot->next;
            break;
        }
        pp = &(*pp)->next;
    }
    alt_unlock();
    if (!slot) {
        stack_window_clear();
        return;
    }

    void *cur_sp = nullptr;
    size_t cur_size = 0;
    int cur_flags = 0;
    bool ours = query_altstack(&cur_sp, &cur_size, &cur_flags) &&
                !(cur_flags & SS_DISABLE) && cur_sp == slot->sp;
    bool disabled = false;
    if (ours) {
#if defined(AXIOM_ORBIS)
        OrbisSigStack off;
        memset(&off, 0, sizeof(off));
        off.ss_flags = SS_DISABLE;
        disabled = sigaltstack((const stack_t *)&off, nullptr) == 0;
#else
        stack_t off;
        memset(&off, 0, sizeof(off));
        off.ss_flags = SS_DISABLE;
        disabled = sigaltstack(&off, nullptr) == 0;
#endif
    } else {
        disabled = true;  // kernel already points elsewhere
    }
    // Only free when the kernel no longer references this memory.
    if (disabled) free(slot->base);
    free(slot);
    stack_window_clear();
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

    // Alternate stack so a stack overflow still gets a log line. This is
    // per-thread: the calling thread gets its own now, and every later guest
    // thread installs one in thread_init().
    ThreadAltStackStatus alt;
    bool alt_ok = signal_guard_ensure_thread_altstack(&alt);
    int alt_errno = alt_ok ? 0 : alt.err;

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
    sa.sa_flags = kSaSigInfo | (alt_ok ? kSaOnStack : 0);
    sigemptyset(&sa.sa_mask);

    bool ok = true;
    if (status) memset(status, 0, sizeof(*status));
    if (status) {
        status->altstack_ok = alt_ok;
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
