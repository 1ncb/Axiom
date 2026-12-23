// Axiom - Bionic libdl shims (Phase 2).
//
// dlopen() currently serves the built-in shim modules (libc.so, libm.so,
// libEGL.so, ...) and returns a pseudo handle.  Loading arbitrary guest ELFs
// by name is the loader's job and lands with the multi-module work; until
// then an unsupported name fails with a clear dlerror() instead of crashing.
// dlsym() searches the loaded guest modules first, then the shim registry.
#include "internal.h"

#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

#include "loader.h"

namespace axiom {
namespace shim {

namespace {

struct DlHandle {
    char name[128];
    int refs;
};

DlHandle g_libc_handle = {"libc.so", 1};
DlHandle g_main_handle = {"<main>", 1};

thread_local char g_dlerror[256];
thread_local bool g_dlerror_set = false;

void set_error(const char *msg)
{
    snprintf(g_dlerror, sizeof(g_dlerror), "%s", msg ? msg : "unknown dl error");
    g_dlerror_set = true;
}

DlHandle *handle_for(const char *name)
{
    if (!name) return &g_main_handle;
    if (strstr(name, "libc.so")) return &g_libc_handle;
    if (strstr(name, "libm.so") || strstr(name, "libdl.so") ||
        strstr(name, "liblog.so") || strstr(name, "libandroid.so") ||
        strstr(name, "libmediandk.so") || strstr(name, "libEGL.so") ||
        strstr(name, "libGLESv2.so") || strstr(name, "libOpenSLES.so") ||
        strstr(name, "libOpenMAXAL.so") || strstr(name, "libvulkan.so"))
        return &g_libc_handle;
    return nullptr;
}

void *axiom_dlopen(const char *name, int flags)
{
    (void)flags;
    DlHandle *h = handle_for(name);
    if (!h) {
        char msg[256];
        snprintf(msg, sizeof(msg), "dlopen(%s): only built-in shims are available",
                 name ? name : "(null)");
        detail::logf("%s", msg);
        set_error(msg);
        return nullptr;
    }
    ++h->refs;
    return h;
}

void *axiom_dlsym(void *handle, const char *name)
{
    if (!name) {
        set_error("dlsym: null symbol name");
        return nullptr;
    }
    // Loaded guest modules first (RTLD_DEFAULT has handle 0).
    for (size_t i = 0; i < axiom::module_count(); ++i) {
        void *p = axiom::find_symbol(axiom::module_at(i), name);
        if (p) return p;
    }
    const Symbol *s = find_symbol(name);
    if (s) return s->addr;
    (void)handle;
    char msg[256];
    snprintf(msg, sizeof(msg), "dlsym(%s): symbol not found", name);
    set_error(msg);
    return nullptr;
}

int axiom_dlclose(void *handle)
{
    if (!handle) return 0;
    DlHandle *h = (DlHandle *)handle;
    if (h->refs > 0) --h->refs;
    return 0;
}

char *axiom_dlerror()
{
    if (!g_dlerror_set) return nullptr;
    g_dlerror_set = false;
    return g_dlerror;
}

int axiom_dladdr(const void *addr, void *info_out)
{
    struct DlInfo {
        const char *dli_fname;
        void *dli_fbase;
        const char *dli_sname;
        void *dli_saddr;
    };
    DlInfo *info = (DlInfo *)info_out;
    if (!info) return 0;
    memset(info, 0, sizeof(*info));
    uintptr_t a = (uintptr_t)addr;
    uintptr_t best = 0;
    const char *name = nullptr;
    for (size_t i = 0; i < axiom::module_count(); ++i) {
        axiom::Module *m = axiom::module_at(i);
        uintptr_t base = axiom::module_base(m);
        if (base && base <= a && base >= best) {
            best = base;
            name = axiom::module_name(m);
        }
    }
    if (!name) return 0;
    info->dli_fname = name;
    info->dli_fbase = (void *)best;
    return 1;
}

// Bionic's dl_phdr_info (LP64): identical field order to the one the P1
// harness used; the additions after dlpi_phnum are Bionic 64-bit fields.
struct BionicPhdrInfo {
    uintptr_t dlpi_addr;
    const char *dlpi_name;
    const Elf64_Phdr *dlpi_phdr;
    uint16_t dlpi_phnum;
    uint64_t dlpi_adds;
    uint64_t dlpi_subs;
    size_t dlpi_tls_modid;
    void *dlpi_tls_data;
};

int axiom_dl_iterate_phdr(int (*cb)(BionicPhdrInfo *, size_t, void *), void *data)
{
    int r = 0;
    for (size_t i = 0; i < axiom::module_count(); ++i) {
        axiom::Module *m = axiom::module_at(i);
        const Elf64_Phdr *phdr = nullptr;
        uint16_t phnum = 0;
        uintptr_t base = 0;
        size_t tls_modid = 0;
        void *tls_data = nullptr;
        if (!axiom::module_phdr(m, &phdr, &phnum, &base, &tls_modid, &tls_data))
            continue;
        BionicPhdrInfo info;
        memset(&info, 0, sizeof(info));
        info.dlpi_addr = base;
        info.dlpi_name = axiom::module_name(m);
        info.dlpi_phdr = phdr;
        info.dlpi_phnum = phnum;
        info.dlpi_tls_modid = tls_modid;
        info.dlpi_tls_data = tls_data;
        r = cb(&info, sizeof(info), data);
        if (r) break;
    }
    return r;
}

const Symbol kDlSymbols[] = {
    AXIOM_SHIM("dlopen", axiom_dlopen),
    AXIOM_SHIM("dlsym", axiom_dlsym),
    AXIOM_SHIM("dlclose", axiom_dlclose),
    AXIOM_SHIM("dlerror", axiom_dlerror),
    AXIOM_SHIM("dladdr", axiom_dladdr),
    AXIOM_SHIM("dl_iterate_phdr", axiom_dl_iterate_phdr),
};

}  // namespace

const Symbol *dl_symbols() { return kDlSymbols; }
size_t dl_symbol_count()
{
    return sizeof(kDlSymbols) / sizeof(kDlSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
