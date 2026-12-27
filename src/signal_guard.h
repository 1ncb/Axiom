// Axiom - fatal-signal guard (Phase 4 Step 0).
//
// Installs SIGILL/SIGSEGV/SIGBUS/SIGFPE/SIGABRT handlers that log, in an
// async-signal-safe way, the fault address, the register state and the guest
// module + offset the fault belongs to. This is the AVX2 gate's runtime half:
// the static analysis (docs/S4-avx2-dispatch-20261223.md) could not prove the
// AVX2 clusters are CPUID-dispatched, so every later engine run keeps this
// guard installed and a SIGILL on Jaguar is reported with the exact library
// and offset instead of an anonymous crash.
//
// The handler writes with write(2) to a descriptor opened at install time; it
// never calls malloc, fopen or the axiom_log header. A small breadcrumb ring
// (signal_guard_note) records the last steps, so the log shows what was about
// to run.
#ifndef AXIOM_SIGNAL_GUARD_H
#define AXIOM_SIGNAL_GUARD_H

#include <stddef.h>
#include <stdint.h>

namespace axiom {

// Five handlers are installed, in this order: SIGILL, SIGSEGV, SIGBUS,
// SIGFPE, SIGABRT. GuardStatus reports what actually happened to each one.
struct GuardStatus {
    bool altstack_ok;
    int altstack_errno;   // errno from sigaltstack() when it failed (0 = ok)
    int count;
    int sig[5];
    int install_rc[5];     // sigaction() return code (0 = accepted)
    bool handler_ours[5];  // read back: the installed handler is still ours
};

// Opens `log_path` (append) and installs the handlers on an alternate signal
// stack. Returns false only if the handlers could not be installed. `status`,
// when non-null, receives the per-signal result so the caller can log it.
bool signal_guard_install(const char *log_path, const char *tag,
                          GuardStatus *status = nullptr);

// Per-thread alternate signal stack. sigaltstack() is per-thread, so every
// guest thread needs one or a stack overrun on a worker dies without entering
// the handler at all. The stack is runtime-allocated (64 KiB, rounded up to a
// 16 KiB boundary by hand - deliberately no large aligned static array, see
// signal_guard.cpp) and is idempotent per thread.
struct ThreadAltStackStatus {
    bool ok;
    bool installed_now;
    int err;
    void *sp;
    size_t size;
};
bool signal_guard_ensure_thread_altstack(ThreadAltStackStatus *status = nullptr);
void signal_guard_release_thread_altstack();

// Stack window used by the bounded rbp backtrace in the fatal-signal and
// sampler handlers. ensure_thread_altstack() registers the current thread's
// readable stack automatically; these explicit entry points let a thread
// replace or clear that window (the host tests use them for synthetic stacks).
// The window must be readable memory only (no guard page).
bool signal_guard_set_thread_stack(const void *base, size_t size);
void signal_guard_clear_thread_stack();
bool signal_guard_get_thread_stack(uintptr_t *base, uintptr_t *end);

// True when `sig` is still handled by the guard (the guest may replace it).
bool signal_guard_owns(int sig);

// Sampler for a hung thread: installs a SIGUSR1 handler that logs RIP/RSP/RBP
// (module + offset) and the breadcrumb ring with write(2), then returns.
// A watchdog thread sends SIGUSR1 to the thread it wants to inspect. This is
// how a silent hang (no signal, no exit, heartbeat alive) is localized without
// guessing. Returns false if sigaction() rejected it.
bool signal_guard_install_sampler();

// True while SIGUSR1 is still ours (the guest may replace it later).
bool signal_guard_sampler_owns();

// Number of samples delivered so far (0 after the watchdog fired = the target
// thread never took the signal, e.g. it blocks SIGUSR1 or is gone).
int signal_guard_sample_count();

// Deliberate, recoverable fault: raises SIGSEGV once; the handler logs it and
// returns instead of re-raising. Only call when signal_guard_owns(SIGSEGV) is
// true (otherwise the default action kills the process). Returns true when the
// handler was entered.
bool signal_guard_selftest();

// Guest module range for address -> module + offset resolution. Call once per
// loaded module (base .. base+span). Safe to call before or after install.
void signal_guard_add_module(uintptr_t base, uintptr_t end, const char *name);

// Breadcrumb: copied into a fixed ring buffer, async-signal-safe, truncated.
void signal_guard_note(const char *line);

// True once a fatal signal was handled (the process is about to die).
bool signal_guard_fired();

}  // namespace axiom

#endif  // AXIOM_SIGNAL_GUARD_H
