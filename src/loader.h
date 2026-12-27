// Axiom - guest ELF loader (Phase 1).
//
// Loads an Android x86-64 ELF (ET_DYN) shared object from memory into the
// Orbis process, applies its relocations, registers its TLS image and runs its
// initializers. The caller supplies the symbol resolver (the bionic-to-Orbis
// shim table) and, optionally, a DT_NEEDED resolver.
//
// The implementation is deliberately C++-free at the API boundary (no std::)
// so it can also be built and unit-tested on a Linux host.
#ifndef AXIOM_LOADER_H
#define AXIOM_LOADER_H

#include <stddef.h>
#include <stdint.h>

#include <elf.h>

namespace axiom {

struct Module;

struct LoadOptions {
    const char *name;  // for logs / dl_iterate_phdr, e.g. "libaxiom_s3_guest.so"

    // Resolve an undefined guest symbol. Return the address, or nullptr if the
    // symbol is genuinely unavailable (a weak relocation then binds to 0; a
    // strong one fails the load). `weak` is true for STB_WEAK references.
    void *(*resolve_symbol)(const char *name, bool weak, void *user);

    // Resolve a DT_NEEDED soname to a built-in shim module. Return true when it
    // is provided. When null, NEEDED entries are logged and treated as
    // satisfied (the app links all shims itself).
    bool (*resolve_needed)(const char *soname, void *user);

    // Optional line logger (already formatted, no newline). The loader never
    // touches /data/axiom itself.
    void (*log)(const char *line, void *user);

    void *user;
    bool run_initializers;  // run DT_INIT and .init_array before returning
    bool protect_relro;     // mprotect PT_GNU_RELRO once initializers are done
    bool trace_relocations; // log every applied relocation (very verbose)

    LoadOptions();
};

// Returns nullptr on failure (the reason is logged). The mapping is kept until
// unload_module(); modules are tracked in a global list for dl_iterate_phdr.
Module *load_module(const unsigned char *data, size_t len, const LoadOptions &opts);

// Look up an exported (defined) symbol by name, GNU hash first, then SysV.
void *find_symbol(Module *m, const char *name);

// Called before each initializer that will actually run, with its index in
// the array, the total count and the function pointer (DT_INIT is index 0 when
// present). Null .init_array slots (this build has 2378 of them) are counted as
// skipped and are NOT reported as if they ran.
typedef void (*InitObserver)(Module *m, size_t index, size_t count, void *fn,
                             void *user);

// What run_initializers did: entries = called + skipped.
struct InitStats {
    size_t entries;
    size_t called;
    size_t skipped;  // null .init_array slots
};

// Run DT_INIT then .init_array (load_module does this when asked). `stats`,
// when non-null, receives the called/skipped counts.
bool run_initializers(Module *m, InitObserver observer = NULL, void *user = NULL,
                      InitStats *stats = NULL);

// mprotect PT_GNU_RELRO read-only (only when the module is BIND_NOW).
bool protect_relro(Module *m);

void unload_module(Module *m);

// ---- module list (for the guest's dl_iterate_phdr shim) ----
size_t module_count();
Module *module_at(size_t index);
uintptr_t module_base(Module *m);
const char *module_name(Module *m);
// Resolve an address inside a loaded guest module to its name and bias-relative
// offset. Returns false (name "unknown", offset 0) when no module covers it.
bool module_resolve_address(uintptr_t addr, const char **name, uintptr_t *offset);
// Fills the program-header view of a module. phdr points at the loader's host
// copy; tls_data is this thread's TLS image for the module (may be null until
// the guest first touches its TLS).
bool module_phdr(Module *m, const Elf64_Phdr **phdr, uint16_t *phnum,
                 uintptr_t *base, size_t *tls_modid, void **tls_data);

// ---- general-dynamic TLS ----
// The guest's __tls_get_addr shim calls this with the module id and offset
// from its tls_index. A per-thread block is allocated on first use.
void *tls_get_addr(uint64_t module_id, uint64_t offset);
size_t module_tls_modid(Module *m);
// Optional early cleanup for the calling thread (the pthread key destructor
// also frees the block at thread exit).
void tls_thread_fini();

}  // namespace axiom

#endif  // AXIOM_LOADER_H
