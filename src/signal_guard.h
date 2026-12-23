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

#include <stdint.h>

namespace axiom {

// Five handlers are installed, in this order: SIGILL, SIGSEGV, SIGBUS,
// SIGFPE, SIGABRT. GuardStatus reports what actually happened to each one.
struct GuardStatus {
    bool altstack_ok;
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

// True when `sig` is still handled by the guard (the guest may replace it).
bool signal_guard_owns(int sig);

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
