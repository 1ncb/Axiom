// Axiom - Bionic compatibility shim registry (Phase 2).
//
// One place decides how an Android/Bionic import is satisfied on Orbis:
//   * a native Orbis/FreeBSD symbol with an identical ABI,
//   * an Axiom translation shim (struct layout, errno, flags, FILE*, ...),
//   * or a logging trap for imports that are not implemented yet.
//
// The loader calls resolve_symbol() through LoadOptions::resolve_symbol, and
// dlopen/dlsym in the guest are served from the same table.
#ifndef AXIOM_SHIMS_SHIM_H
#define AXIOM_SHIMS_SHIM_H

#include <stddef.h>

namespace axiom {
namespace shim {

struct Symbol {
    const char *name;
    void *addr;
};

// ---- resolver ----------------------------------------------------------
// Matches the loader's resolve_symbol signature.  Returns the shim address,
// nullptr for an unresolved *weak* import (ELF rule), or a per-symbol trap
// stub for an unresolved strong import (never null, per the Phase 2 rules).
void *resolve_symbol(const char *name, bool weak, void *user);

// DT_NEEDED sonames implemented by the shim layer (libc.so, libm.so, ...).
bool provides_soname(const char *soname);

// ---- table access (dlsym, diagnostics, tests) --------------------------
const Symbol *find_symbol(const char *name);
size_t symbol_count();
const Symbol *symbol_at(size_t index);

// ---- unresolved imports ------------------------------------------------
size_t unresolved_count();
const char *unresolved_name(size_t index);
unsigned unresolved_hits(size_t index);

// Asset directory used by the libandroid AAssetManager shim (default
// /data/axiom/assets).
void set_asset_directory(const char *path);

// ---- logging -----------------------------------------------------------
// The shim layer never includes axiom_log.h (it is header-only and would
// give every TU its own logger state); the application installs a sink.
void set_logger(void (*logger)(const char *line));
void log(const char *fmt, ...);

// ---- per-thread runtime -------------------------------------------------
// Called by the thread entry trampoline (and by main) to set up the guest
// stack canary and the thread-local destructor list; thread_fini() runs the
// guest thread_local destructors.  Safe to call more than once per thread.
void thread_init();
void thread_fini();

// Runs the guest-facing pthread-key destructors for the calling thread (the
// POSIX 4 destructor rounds). thread_fini() calls it; exposed separately so
// the test suite can exercise the key table without a guest trampoline.
void pthread_keys_thread_fini();

}  // namespace shim
}  // namespace axiom

#endif  // AXIOM_SHIMS_SHIM_H
