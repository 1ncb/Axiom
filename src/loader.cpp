// Axiom - guest ELF loader (Phase 1). See loader.h for the contract.
//
// The console-proven core comes from the S3 spike (spikes/S3/spike_s3.cpp):
// one RWX mapping via mmap (sceKernelMmap fallback on Orbis), PT_LOAD copy,
// PT_DYNAMIC parse, RELATIVE/GLOB_DAT/JUMP_SLOT/64/IRELATIVE/DTPMOD64/DTPOFF64
// relocations, per-thread general-dynamic TLS and .init_array. This version
// adds DT_HASH + DT_GNU_HASH lookup, DT_RELR, DT_NEEDED resolution,
// PT_GNU_RELRO, a module registry for dl_iterate_phdr, and explicit failures
// for the relocation formats the probe does not cover yet (TPOFF64 and
// Android packed RELA).

#include "loader.h"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifdef AXIOM_ORBIS
#include <orbis/libkernel.h>
#endif

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS 0x1000
#endif
#ifndef MAP_PRIVATE
#define MAP_PRIVATE 0x2
#endif

#ifndef R_X86_64_DTPMOD64
#define R_X86_64_DTPMOD64 16
#endif
#ifndef R_X86_64_DTPOFF64
#define R_X86_64_DTPOFF64 17
#endif
#ifndef R_X86_64_TPOFF64
#define R_X86_64_TPOFF64 18
#endif
#ifndef R_X86_64_TLSDESC
#define R_X86_64_TLSDESC 36
#endif
#ifndef R_X86_64_IRELATIVE
#define R_X86_64_IRELATIVE 37
#endif
#ifndef PT_GNU_EH_FRAME
#define PT_GNU_EH_FRAME 0x6474e550
#endif
#ifndef DT_GNU_HASH
#define DT_GNU_HASH 0x6ffffef5
#endif
#ifndef DT_RELR
#define DT_RELR 36
#endif
#ifndef DT_RELRSZ
#define DT_RELRSZ 35
#endif
#ifndef DT_RELRENT
#define DT_RELRENT 37
#endif
#ifndef DT_ANDROID_RELA
#define DT_ANDROID_RELA 0x60000011
#endif
#ifndef DT_ANDROID_RELASZ
#define DT_ANDROID_RELASZ 0x60000012
#endif
#ifndef DT_BIND_NOW
#define DT_BIND_NOW 24
#endif
#ifndef DT_FLAGS_1
#define DT_FLAGS_1 0x6ffffffb
#endif
#ifndef DF_BIND_NOW
#define DF_BIND_NOW 0x8
#endif
#ifndef DF_1_NOW
#define DF_1_NOW 0x1
#endif

namespace axiom {

// ======================================================================
// Module
// ======================================================================
struct Module {
    char name[96];
    uintptr_t bias;
    uintptr_t map_base;
    size_t map_size;

    const Elf64_Ehdr *eh;
    Elf64_Phdr phdr_copy[16];
    uint16_t phnum;
    const Elf64_Dyn *dyn;

    Elf64_Sym *symtab;
    const char *strtab;
    size_t syment;
    size_t nsyms;
    const uint32_t *hash;
    const uint32_t *gnu_hash;

    Elf64_Rela *rela;
    size_t rela_count;
    Elf64_Rela *jmprel;
    size_t jmprel_count;
    const uint64_t *relr;
    size_t relr_count;
    const unsigned char *android_rela;
    size_t android_rela_size;

    void (**init_array)();
    size_t init_count;
    void (*init_fn)();

    const unsigned char *tls_init;
    size_t tls_filesz;
    size_t tls_memsz;
    size_t tls_align;
    size_t tls_modid;
    size_t tls_offset;

    const Elf64_Phdr *eh_frame_phdr;
    uintptr_t relro_start;
    size_t relro_size;
    bool bind_now;
    unsigned reloc_counts[64];
};

static Module *g_modules[16];
static size_t g_modules_count;
static size_t g_tls_size;
static size_t g_next_tls_modid = 1;
static uint32_t g_tls_generation = 1;
static pthread_mutex_t g_registry_lock = PTHREAD_MUTEX_INITIALIZER;

LoadOptions::LoadOptions()
    : name("<guest>"),
      resolve_symbol(nullptr),
      resolve_needed(nullptr),
      log(nullptr),
      user(nullptr),
      run_initializers(true),
      protect_relro(true),
      trace_relocations(false) {}

// ======================================================================
// Helpers
// ======================================================================
static uintptr_t align_up(uintptr_t v, uintptr_t a) { return (v + a - 1) & ~(a - 1); }

static void logf(const LoadOptions &o, const char *fmt, ...)
{
    if (!o.log) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    o.log(buf, o.user);
}

static bool protect_relro_impl(Module *m, const LoadOptions *o);

static void logm(const LoadOptions &o, Module *m, const char *fmt, ...)
{
    if (!o.log) return;
    char msg[448];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    char buf[512];
    snprintf(buf, sizeof(buf), "%s: %s", m && m->name[0] ? m->name : "loader", msg);
    o.log(buf, o.user);
}

// ======================================================================
// Per-thread TLS block
// ======================================================================
struct TlsBlock {
    unsigned char *mem;
    size_t size;
    size_t initialized;
    uint32_t generation;
};

static pthread_key_t g_tls_key;
static pthread_once_t g_tls_once = PTHREAD_ONCE_INIT;

static void tls_block_destroy(void *p)
{
    TlsBlock *b = (TlsBlock *)p;
    if (!b) return;
    free(b->mem);
    free(b);
}

static void tls_key_init(void) { pthread_key_create(&g_tls_key, tls_block_destroy); }

static Module *module_by_tls_modid(size_t modid)
{
    for (size_t i = 0; i < g_modules_count; ++i)
        if (g_modules[i]->tls_modid == modid) return g_modules[i];
    return NULL;
}

static void tls_block_init_modules(TlsBlock *b)
{
    for (size_t i = 0; i < g_modules_count; ++i) {
        Module *m = g_modules[i];
        if (!m->tls_modid || m->tls_offset < b->initialized) continue;
        unsigned char *p = b->mem + m->tls_offset;
        if (m->tls_init && m->tls_filesz) memcpy(p, m->tls_init, m->tls_filesz);
        if (m->tls_memsz > m->tls_filesz)
            memset(p + m->tls_filesz, 0, m->tls_memsz - m->tls_filesz);
    }
    b->initialized = b->size;
}

static TlsBlock *tls_block_get(void)
{
    pthread_once(&g_tls_once, tls_key_init);
    TlsBlock *b = (TlsBlock *)pthread_getspecific(g_tls_key);
    if (!b) {
        b = (TlsBlock *)calloc(1, sizeof(*b));
        if (!b) return NULL;
        pthread_setspecific(g_tls_key, b);
    }

    pthread_mutex_lock(&g_registry_lock);
    if (g_tls_size > b->size) {
        if (b->size != 0) {
            // A TLS module loaded after this thread already used TLS. Growing
            // in place would move addresses the guest may hold; refuse instead
            // of corrupting them.
            pthread_mutex_unlock(&g_registry_lock);
            return b;
        }
        b->mem = (unsigned char *)calloc(1, g_tls_size ? g_tls_size : 1);
        if (!b->mem) {
            pthread_mutex_unlock(&g_registry_lock);
            return b;
        }
        b->size = g_tls_size;
    }
    if (b->generation != g_tls_generation && b->mem) {
        tls_block_init_modules(b);
        b->generation = g_tls_generation;
    }
    pthread_mutex_unlock(&g_registry_lock);
    return b;
}

void *tls_get_addr(uint64_t module_id, uint64_t offset)
{
    pthread_mutex_lock(&g_registry_lock);
    Module *m = module_by_tls_modid((size_t)module_id);
    size_t base = m ? m->tls_offset : 0;
    pthread_mutex_unlock(&g_registry_lock);
    if (!m) return NULL;

    TlsBlock *b = tls_block_get();
    if (!b || !b->mem) return NULL;
    return b->mem + base + (size_t)offset;
}

size_t module_tls_modid(Module *m) { return m ? m->tls_modid : 0; }

void tls_thread_fini(void)
{
    pthread_once(&g_tls_once, tls_key_init);
    TlsBlock *b = (TlsBlock *)pthread_getspecific(g_tls_key);
    if (b) {
        pthread_setspecific(g_tls_key, NULL);
        tls_block_destroy(b);
    }
}

// ======================================================================
// Symbol lookup
// ======================================================================
static uint32_t elf_hash(const char *name)
{
    uint32_t h = 0;
    while (*name) {
        h = (h << 4) + (unsigned char)*name++;
        uint32_t g = h & 0xf0000000u;
        if (g) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

static uint32_t gnu_hash_name(const char *name)
{
    uint32_t h = 5381;
    while (*name) h = h * 33 + (unsigned char)*name++;
    return h;
}

static const Elf64_Sym *lookup_sysv(Module *m, const char *name)
{
    const uint32_t *h = m->hash;
    uint32_t nbucket = h[0];
    uint32_t nchain = h[1];
    const uint32_t *bucket = h + 2;
    const uint32_t *chain = bucket + nbucket;
    uint32_t i = bucket[elf_hash(name) % nbucket];
    while (i != 0 && i != 0xffffffffu && i < nchain) {
        const Elf64_Sym *s = &m->symtab[i];
        if (s->st_shndx != SHN_UNDEF && s->st_name &&
            strcmp(name, m->strtab + s->st_name) == 0)
            return s;
        i = chain[i];
    }
    return NULL;
}

static const Elf64_Sym *lookup_gnu(Module *m, const char *name)
{
    const uint32_t *h = m->gnu_hash;
    uint32_t nbuckets = h[0], symoffset = h[1], bloom_size = h[2], bloom_shift = h[3];
    const Elf64_Xword *bloom = (const Elf64_Xword *)(h + 4);
    const uint32_t *buckets = (const uint32_t *)(bloom + bloom_size);
    const uint32_t *chain = buckets + nbuckets;
    uint32_t hv = gnu_hash_name(name);

    Elf64_Xword word = bloom[(hv / 64) % bloom_size];
    if ((word & (1ull << (hv % 64))) == 0) return NULL;
    if ((word & (1ull << ((hv >> bloom_shift) % 64))) == 0) return NULL;

    uint32_t i = buckets[hv % nbuckets];
    if (i < symoffset) return NULL;
    for (;;) {
        uint32_t ch = chain[i - symoffset];
        if ((ch | 1u) == (hv | 1u)) {
            const Elf64_Sym *s = &m->symtab[i];
            if (s->st_shndx != SHN_UNDEF && s->st_name &&
                strcmp(name, m->strtab + s->st_name) == 0)
                return s;
        }
        if (ch & 1u) break;
        ++i;
    }
    return NULL;
}

void *find_symbol(Module *m, const char *name)
{
    if (!m || !name) return NULL;
    const Elf64_Sym *s = NULL;
    if (m->gnu_hash) s = lookup_gnu(m, name);
    if (!s && m->hash) s = lookup_sysv(m, name);
    if (!s) {
        for (size_t i = 0; i < m->nsyms; ++i) {
            const Elf64_Sym *c = &m->symtab[i];
            if (c->st_shndx != SHN_UNDEF && c->st_name &&
                strcmp(name, m->strtab + c->st_name) == 0) {
                s = c;
                break;
            }
        }
    }
    return s ? (void *)(m->bias + s->st_value) : NULL;
}

// ======================================================================
// Relocations
// ======================================================================
static bool apply_one(Module *m, const LoadOptions &o, uint64_t offset, uint32_t type,
                      uint32_t symi, int64_t addend)
{
    uintptr_t *where = (uintptr_t *)(m->bias + offset);
    if (type < 64) ++m->reloc_counts[type];
    if (o.trace_relocations)
        logm(o, m, "reloc type=%u off=0x%llx sym=%u addend=%lld", type,
             (unsigned long long)offset, symi, (long long)addend);

    switch (type) {
    case R_X86_64_NONE:
        return true;
    case R_X86_64_RELATIVE:
        *where = m->bias + (uintptr_t)addend;
        return true;
    case R_X86_64_GLOB_DAT:
    case R_X86_64_JUMP_SLOT:
    case R_X86_64_64: {
        const Elf64_Sym *s = &m->symtab[symi];
        const char *name = m->strtab + s->st_name;
        uintptr_t val;
        if (s->st_shndx != SHN_UNDEF) {
            val = m->bias + s->st_value;
        } else {
            bool weak = ELF64_ST_BIND(s->st_info) == STB_WEAK;
            void *r = o.resolve_symbol ? o.resolve_symbol(name, weak, o.user) : NULL;
            if (!r && !weak) {
                logm(o, m, "unresolved strong symbol %s", name);
                return false;
            }
            val = (uintptr_t)r;  // unresolved weak binds to 0, as ELF requires
        }
        *where = val + (uintptr_t)addend;
        return true;
    }
    case R_X86_64_DTPMOD64:
        *where = m->tls_modid;
        return true;
    case R_X86_64_DTPOFF64: {
        const Elf64_Sym *s = &m->symtab[symi];
        if (s->st_shndx == SHN_UNDEF) {
            logm(o, m, "DTPOFF64 for undefined TLS symbol %s", m->strtab + s->st_name);
            return false;
        }
        *where = s->st_value + addend;
        return true;
    }
    case R_X86_64_TPOFF64:
        logm(o, m, "unsupported relocation R_X86_64_TPOFF64 (initial-exec TLS) at 0x%llx",
             (unsigned long long)offset);
        return false;
    case R_X86_64_TLSDESC:
        logm(o, m, "unsupported relocation R_X86_64_TLSDESC at 0x%llx",
             (unsigned long long)offset);
        return false;
    case R_X86_64_IRELATIVE: {
        uintptr_t (*resolver)() = (uintptr_t (*)())(m->bias + (uintptr_t)addend);
        *where = resolver();
        return true;
    }
    default:
        logm(o, m, "unknown relocation type %u at 0x%llx", type,
             (unsigned long long)offset);
        return false;
    }
}

static bool apply_rela_table(Module *m, const LoadOptions &o, Elf64_Rela *r, size_t n)
{
    bool ok = true;
    for (size_t i = 0; i < n; ++i) {
        if (!apply_one(m, o, r[i].r_offset, (uint32_t)ELF64_R_TYPE(r[i].r_info),
                       (uint32_t)ELF64_R_SYM(r[i].r_info), r[i].r_addend))
            ok = false;
    }
    return ok;
}

static bool apply_relr(Module *m, const LoadOptions &o)
{
    uintptr_t where = 0;
    for (size_t i = 0; i < m->relr_count; ++i) {
        uint64_t entry = m->relr[i];
        if ((entry & 1) == 0) {
            where = (uintptr_t)entry;
            *(uintptr_t *)(m->bias + where) += m->bias;
            ++where;
        } else {
            uint64_t bitmap = entry >> 1;
            for (int k = 0; k < 63; ++k, ++where) {
                if ((bitmap >> k) & 1) *(uintptr_t *)(m->bias + where) += m->bias;
            }
        }
    }
    (void)o;
    return true;
}

// Android packed relocations ("APS2"): a sleb128 stream of relocation groups
// (see bionic's linker_reloc_iterators.cpp). The group flags say which fields
// are constant for the group and which are deltas per relocation.
#define RELOC_GROUPED_BY_INFO 1
#define RELOC_GROUPED_BY_OFFSET_DELTA 2
#define RELOC_GROUPED_BY_ADDEND 4
#define RELOC_GROUP_HAS_ADDEND 8

static bool read_sleb128(const unsigned char **pp, const unsigned char *end, int64_t *out)
{
    const unsigned char *p = *pp;
    int64_t result = 0;
    unsigned shift = 0;
    unsigned char byte;
    do {
        if (p >= end) return false;
        byte = *p++;
        result |= (int64_t)(byte & 0x7f) << shift;
        shift += 7;
    } while (byte & 0x80);
    if (shift < 64 && (byte & 0x40)) result |= -((int64_t)1 << shift);
    *pp = p;
    *out = result;
    return true;
}

static bool apply_android_rela(Module *m, const LoadOptions &o)
{
    const unsigned char *p = m->android_rela;
    const unsigned char *end = p + m->android_rela_size;
    if (m->android_rela_size < 8 || memcmp(p, "APS2", 4) != 0) {
        logm(o, m, "DT_ANDROID_RELA: bad magic");
        return false;
    }
    p += 4;
    int64_t reloc_count = 0;
    if (!read_sleb128(&p, end, &reloc_count)) {
        logm(o, m, "DT_ANDROID_RELA: truncated count");
        return false;
    }

    uint64_t r_offset = 0, r_info = 0;
    int64_t r_addend = 0;
    int64_t applied = 0;
    bool ok = true;
    while (p < end) {
        int64_t group_size = 0, group_flags = 0;
        if (!read_sleb128(&p, end, &group_size)) {
            logm(o, m, "DT_ANDROID_RELA: truncated group size");
            return false;
        }
        // A zero-sized group carries no flags field in the stream (the
        // linker's encoder emits one as padding); reading flags here
        // desynchronizes everything after it.
        if (group_size == 0) continue;
        if (!read_sleb128(&p, end, &group_flags)) {
            logm(o, m, "DT_ANDROID_RELA: truncated group flags");
            return false;
        }
        if (group_size < 0 || group_flags < 0) {
            logm(o, m, "DT_ANDROID_RELA: negative group size/flags");
            return false;
        }

        // Grouped offset/addend values are per-relocation DELTAS: bionic adds
        // them for every element of the group, not once per group. Adding the
        // offset delta once made every element after the first write to the
        // same address (this left libroblox's 2378 .init_array slots null).
        int64_t group_offset_delta = 0, group_addend_delta = 0;
        if (group_flags & RELOC_GROUPED_BY_OFFSET_DELTA) {
            if (!read_sleb128(&p, end, &group_offset_delta)) return false;
        }
        if (group_flags & RELOC_GROUPED_BY_INFO) {
            int64_t v;
            if (!read_sleb128(&p, end, &v)) return false;
            r_info = (uint64_t)v;
        }
        if ((group_flags & RELOC_GROUP_HAS_ADDEND) &&
            (group_flags & RELOC_GROUPED_BY_ADDEND)) {
            if (!read_sleb128(&p, end, &group_addend_delta)) return false;
        }

        for (int64_t i = 0; i < group_size; ++i) {
            if (group_flags & RELOC_GROUPED_BY_OFFSET_DELTA) {
                r_offset += (uint64_t)group_offset_delta;
            } else {
                int64_t d;
                if (!read_sleb128(&p, end, &d)) return false;
                r_offset += (uint64_t)d;
            }
            if (!(group_flags & RELOC_GROUPED_BY_INFO)) {
                int64_t v;
                if (!read_sleb128(&p, end, &v)) return false;
                r_info = (uint64_t)v;
            }
            if (group_flags & RELOC_GROUP_HAS_ADDEND) {
                if (group_flags & RELOC_GROUPED_BY_ADDEND) {
                    r_addend += group_addend_delta;
                } else {
                    int64_t v;
                    if (!read_sleb128(&p, end, &v)) return false;
                    r_addend += v;
                }
            }
            if (!apply_one(m, o, r_offset, (uint32_t)(r_info & 0xffffffffu),
                           (uint32_t)(r_info >> 32), r_addend))
                ok = false;
            ++applied;
        }
    }
    logm(o, m, "DT_ANDROID_RELA: %lld relocations decoded (header count %lld)%s",
         (long long)applied, (long long)reloc_count,
         applied == reloc_count ? "" : " - MISMATCH, stream desynchronized");
    return ok && applied == reloc_count;
}

// ======================================================================
// Mapping
// ======================================================================
static void *map_image(size_t size, const LoadOptions &o)
{
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p != MAP_FAILED) return p;

    logf(o, "mmap(%zu) failed errno=%d (%s)", size, errno, strerror(errno));
#ifdef AXIOM_ORBIS
    void *q = NULL;
    int rc = sceKernelMmap(NULL, size, ORBIS_KERNEL_PROT_CPU_ALL,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0, &q);
    if (rc == 0 && q) return q;
    logf(o, "sceKernelMmap(%zu) rc=0x%08x", size, (unsigned)rc);
#endif
    return NULL;
}

// ======================================================================
// Loading
// ======================================================================
static size_t count_dynsym(const Elf64_Dyn *dyn, const uint32_t *hash,
                           const uint32_t *gnu_hash)
{
    if (hash) return hash[1];
    if (gnu_hash) {
        uint32_t nbuckets = gnu_hash[0], symoffset = gnu_hash[1], bloom_size = gnu_hash[2];
        const uint32_t *buckets = gnu_hash + 4 + bloom_size * 2;
        uint32_t max_sym = symoffset;
        for (uint32_t i = 0; i < nbuckets; ++i)
            if (buckets[i] > max_sym) max_sym = buckets[i];
        const uint32_t *chain = buckets + nbuckets;
        uint32_t n = max_sym;
        if (nbuckets && max_sym) {
            while (!(chain[n - symoffset] & 1)) ++n;
            ++n;
        }
        return n;
    }
    (void)dyn;
    return 0;
}

Module *load_module(const unsigned char *data, size_t len, const LoadOptions &o)
{
    if (!data || len < sizeof(Elf64_Ehdr)) {
        logf(o, "guest blob too small");
        return NULL;
    }
    const Elf64_Ehdr *eh = (const Elf64_Ehdr *)data;
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_ident[EI_CLASS] != ELFCLASS64 ||
        eh->e_machine != EM_X86_64 || eh->e_type != ET_DYN) {
        logf(o, "guest blob is not an ELF64 x86-64 ET_DYN");
        return NULL;
    }
    if (eh->e_phnum > 16) {
        logf(o, "guest has %u program headers (max 16)", (unsigned)eh->e_phnum);
        return NULL;
    }

    Module *m = (Module *)calloc(1, sizeof(*m));
    if (!m) return NULL;
    snprintf(m->name, sizeof(m->name), "%s", o.name ? o.name : "<guest>");
    m->eh = eh;
    m->phnum = eh->e_phnum;
    const Elf64_Phdr *ph = (const Elf64_Phdr *)(data + eh->e_phoff);
    memcpy(m->phdr_copy, ph, sizeof(Elf64_Phdr) * m->phnum);

    uintptr_t min_v = ~(uintptr_t)0, max_v = 0;
    for (uint16_t i = 0; i < m->phnum; ++i) {
        if (ph[i].p_type == PT_LOAD) {
            if (ph[i].p_vaddr < min_v) min_v = ph[i].p_vaddr;
            if (ph[i].p_vaddr + ph[i].p_memsz > max_v) max_v = ph[i].p_vaddr + ph[i].p_memsz;
        }
    }
    if (max_v <= min_v) {
        logm(o, m, "no PT_LOAD segments");
        return NULL;
    }
    size_t span = (size_t)(max_v - min_v);
    size_t map_size = align_up(span + 0x4000, 0x4000);
    void *map = map_image(map_size, o);
    if (!map) {
        logm(o, m, "could not map 0x%zx bytes", map_size);
        return NULL;
    }
    m->map_base = (uintptr_t)map;
    m->map_size = map_size;
    m->bias = (uintptr_t)map + ((0x4000 - (min_v & 0x3fff)) & 0x3fff) - min_v;

    for (uint16_t i = 0; i < m->phnum; ++i) {
        if (ph[i].p_type != PT_LOAD) continue;
        unsigned char *dst = (unsigned char *)(m->bias + ph[i].p_vaddr);
        if (ph[i].p_filesz) memcpy(dst, data + ph[i].p_offset, ph[i].p_filesz);
        if (ph[i].p_memsz > ph[i].p_filesz)
            memset(dst + ph[i].p_filesz, 0, ph[i].p_memsz - ph[i].p_filesz);
    }
    logm(o, m, "mapped at 0x%llx size=0x%zx bias=0x%llx span=0x%zx",
         (unsigned long long)m->map_base, map_size, (unsigned long long)m->bias, span);

    // ---- dynamic
    for (uint16_t i = 0; i < m->phnum; ++i)
        if (ph[i].p_type == PT_DYNAMIC)
            m->dyn = (const Elf64_Dyn *)(m->bias + ph[i].p_vaddr);
    if (!m->dyn) {
        logm(o, m, "no PT_DYNAMIC");
        return NULL;
    }

    Elf64_Addr d_symtab = 0, d_strtab = 0, d_hash = 0, d_gnu_hash = 0, d_rela = 0;
    Elf64_Addr d_jmprel = 0, d_init_array = 0, d_init = 0, d_relr = 0;
    Elf64_Addr d_android_rela = 0;
    size_t d_relasz = 0, d_jmprelsz = 0, d_init_arraysz = 0, d_pltrel = 0;
    size_t d_relrsz = 0, d_android_relasz = 0;
    for (const Elf64_Dyn *d = m->dyn; d->d_tag != DT_NULL; ++d) {
        switch (d->d_tag) {
        case DT_SYMTAB: d_symtab = d->d_un.d_ptr; break;
        case DT_STRTAB: d_strtab = d->d_un.d_ptr; break;
        case DT_SYMENT: m->syment = d->d_un.d_val; break;
        case DT_HASH: d_hash = d->d_un.d_ptr; break;
        case DT_GNU_HASH: d_gnu_hash = d->d_un.d_ptr; break;
        case DT_RELA: d_rela = d->d_un.d_ptr; break;
        case DT_RELASZ: d_relasz = d->d_un.d_val; break;
        case DT_RELR: d_relr = d->d_un.d_ptr; break;
        case DT_RELRSZ: d_relrsz = d->d_un.d_val; break;
        case DT_ANDROID_RELA: d_android_rela = d->d_un.d_ptr; break;
        case DT_ANDROID_RELASZ: d_android_relasz = d->d_un.d_val; break;
        case DT_JMPREL: d_jmprel = d->d_un.d_ptr; break;
        case DT_PLTRELSZ: d_jmprelsz = d->d_un.d_val; break;
        case DT_PLTREL: d_pltrel = d->d_un.d_val; break;
        case DT_INIT_ARRAY: d_init_array = d->d_un.d_ptr; break;
        case DT_INIT_ARRAYSZ: d_init_arraysz = d->d_un.d_val; break;
        case DT_INIT: d_init = d->d_un.d_ptr; break;
        case DT_BIND_NOW: m->bind_now = true; break;
        case DT_FLAGS: if (d->d_un.d_val & DF_BIND_NOW) m->bind_now = true; break;
        case DT_FLAGS_1: if (d->d_un.d_val & DF_1_NOW) m->bind_now = true; break;
        default: break;
        }
    }
    if (!d_symtab || !d_strtab) {
        logm(o, m, "no DT_SYMTAB/DT_STRTAB");
        return NULL;
    }
    m->symtab = (Elf64_Sym *)(m->bias + d_symtab);
    m->strtab = (const char *)(m->bias + d_strtab);
    if (!m->syment) m->syment = sizeof(Elf64_Sym);
    m->hash = d_hash ? (const uint32_t *)(m->bias + d_hash) : NULL;
    m->gnu_hash = d_gnu_hash ? (const uint32_t *)(m->bias + d_gnu_hash) : NULL;
    m->nsyms = count_dynsym(m->dyn, m->hash, m->gnu_hash);
    if (!m->nsyms) {
        logm(o, m, "cannot size .dynsym (no DT_HASH/DT_GNU_HASH)");
        return NULL;
    }

    if (d_rela && d_relasz) {
        m->rela = (Elf64_Rela *)(m->bias + d_rela);
        m->rela_count = d_relasz / sizeof(Elf64_Rela);
    }
    if (d_jmprel && d_jmprelsz) {
        if (d_pltrel != DT_RELA) {
            logm(o, m, "DT_JMPREL is not RELA (DT_PLTREL=%zu)", d_pltrel);
            return NULL;
        }
        m->jmprel = (Elf64_Rela *)(m->bias + d_jmprel);
        m->jmprel_count = d_jmprelsz / sizeof(Elf64_Rela);
    }
    if (d_relr && d_relrsz) {
        m->relr = (const uint64_t *)(m->bias + d_relr);
        m->relr_count = d_relrsz / sizeof(uint64_t);
    }
    if (d_android_rela && d_android_relasz) {
        m->android_rela = (const unsigned char *)(m->bias + d_android_rela);
        m->android_rela_size = d_android_relasz;
    }
    if (d_init_array && d_init_arraysz) {
        m->init_array = (void (**)())(m->bias + d_init_array);
        m->init_count = d_init_arraysz / sizeof(void *);
    }
    if (d_init) m->init_fn = (void (*)())(m->bias + d_init);

    // ---- program headers we keep
    for (uint16_t i = 0; i < m->phnum; ++i) {
        if (ph[i].p_type == PT_TLS) {
            m->tls_init = (const unsigned char *)(m->bias + ph[i].p_vaddr);
            m->tls_filesz = ph[i].p_filesz;
            m->tls_memsz = ph[i].p_memsz;
            m->tls_align = ph[i].p_align ? ph[i].p_align : 16;
        } else if (ph[i].p_type == PT_GNU_EH_FRAME) {
            m->eh_frame_phdr = &ph[i];
        } else if (ph[i].p_type == PT_GNU_RELRO) {
            m->relro_start = m->bias + ph[i].p_vaddr;
            m->relro_size = ph[i].p_memsz;
        }
    }
    logm(o, m, "dynsym=%zu PT_TLS: filesz=%zu memsz=%zu align=%zu; PT_GNU_EH_FRAME=%s",
         m->nsyms, m->tls_filesz, m->tls_memsz, m->tls_align,
         m->eh_frame_phdr ? "yes" : "NO");

    // ---- DT_NEEDED
    for (const Elf64_Dyn *d = m->dyn; d->d_tag != DT_NULL; ++d) {
        if (d->d_tag != DT_NEEDED) continue;
        const char *soname = m->strtab + d->d_un.d_val;
        bool ok = o.resolve_needed ? o.resolve_needed(soname, o.user) : true;
        logm(o, m, "DT_NEEDED %s (%s)", soname,
             ok ? "provided" : "MISSING");
        if (!ok) return NULL;
    }

    // ---- TLS registration (modid and offset are needed by relocations)
    if (m->tls_memsz) {
        pthread_mutex_lock(&g_registry_lock);
        m->tls_modid = g_next_tls_modid++;
        size_t align = m->tls_align ? m->tls_align : 16;
        m->tls_offset = align_up(g_tls_size, align);
        g_tls_size = m->tls_offset + m->tls_memsz;
        ++g_tls_generation;
        pthread_mutex_unlock(&g_registry_lock);
        logm(o, m, "TLS: modid=%zu offset=0x%zx size=0x%zx",
             m->tls_modid, m->tls_offset, g_tls_size);
    }

    // ---- relocations
    bool reloc_ok = true;
    if (m->rela) reloc_ok &= apply_rela_table(m, o, m->rela, m->rela_count);
    if (m->jmprel) reloc_ok &= apply_rela_table(m, o, m->jmprel, m->jmprel_count);
    if (m->relr) reloc_ok &= apply_relr(m, o);
    if (m->android_rela) reloc_ok &= apply_android_rela(m, o);
    logm(o, m, "relocations: RELA=%zu JMPREL=%zu RELR=%zu android=%zu unsupported=%s",
         m->rela_count, m->jmprel_count, m->relr_count, m->android_rela_size,
         reloc_ok ? "0" : "yes");
    logm(o, m, "relocations by type: RELATIVE=%u GLOB_DAT=%u JUMP_SLOT=%u 64=%u "
         "DTPMOD64=%u DTPOFF64=%u IRELATIVE=%u",
         m->reloc_counts[R_X86_64_RELATIVE], m->reloc_counts[R_X86_64_GLOB_DAT],
         m->reloc_counts[R_X86_64_JUMP_SLOT], m->reloc_counts[R_X86_64_64],
         m->reloc_counts[R_X86_64_DTPMOD64], m->reloc_counts[R_X86_64_DTPOFF64],
         m->reloc_counts[R_X86_64_IRELATIVE]);
    if (!reloc_ok) return NULL;

    // ---- what the initializer array looks like AFTER relocations ----
    if (m->init_count || m->init_fn) {
        size_t nonnull = 0;
        for (size_t i = 0; i < m->init_count; ++i)
            if (m->init_array[i]) ++nonnull;
        logm(o, m, "DT_INIT_ARRAY vaddr=0x%llx entries=%zu non-null=%zu "
             "DT_INIT=%s bias=0x%llx", (unsigned long long)d_init_array,
             m->init_count, nonnull, m->init_fn ? "yes" : "no",
             (unsigned long long)m->bias);
    }

    // ---- registry (dl_iterate_phdr) before initializers
    pthread_mutex_lock(&g_registry_lock);
    if (g_modules_count < sizeof(g_modules) / sizeof(g_modules[0]))
        g_modules[g_modules_count++] = m;
    pthread_mutex_unlock(&g_registry_lock);

    if (o.run_initializers && !run_initializers(m)) return NULL;

    // ---- RELRO (after initializers: they may still write .data.rel.ro)
    if (o.protect_relro) protect_relro_impl(m, &o);
    return m;
}

bool run_initializers(Module *m, InitObserver observer, void *user, InitStats *stats)
{
    InitStats st = {0, 0, 0};
    if (m) {
        size_t total = m->init_count + (m->init_fn ? 1 : 0);
        size_t index = 0;
        if (m->init_fn) {
            if (observer) observer(m, index, total, (void *)m->init_fn, user);
            m->init_fn();
            ++index;
            ++st.entries;
            ++st.called;
        }
        for (size_t i = 0; i < m->init_count; ++i, ++index) {
            void (*fn)() = m->init_array[i];
            ++st.entries;
            if (!fn) {
                // A null slot is not a constructor: skip it and count it, do not
                // report it to the observer as if it had run.
                ++st.skipped;
                continue;
            }
            if (observer) observer(m, index, total, (void *)fn, user);
            fn();
            ++st.called;
        }
    }
    if (stats) *stats = st;
    return m != NULL;
}

static bool protect_relro_impl(Module *m, const LoadOptions *o)
{
    if (!m || !m->relro_start || !m->relro_size) return false;
    if (!m->bind_now) {
        if (o) logm(*o, m, "PT_GNU_RELRO skipped (module is not BIND_NOW)");
        return false;
    }
    long ps = sysconf(_SC_PAGESIZE);
    uintptr_t start = m->relro_start & ~((uintptr_t)ps - 1);
    uintptr_t end = align_up(m->relro_start + m->relro_size, (uintptr_t)ps);
    if (mprotect((void *)start, end - start, PROT_READ) != 0) {
        if (o) logm(*o, m, "mprotect(RELRO) failed errno=%d (%s)", errno, strerror(errno));
        return false;
    }
    if (o) logm(*o, m, "PT_GNU_RELRO protected (0x%zx bytes)", end - start);
    return true;
}

bool protect_relro(Module *m) { return protect_relro_impl(m, NULL); }

void unload_module(Module *m)
{
    if (!m) return;
    pthread_mutex_lock(&g_registry_lock);
    for (size_t i = 0; i < g_modules_count; ++i) {
        if (g_modules[i] == m) {
            for (size_t j = i; j + 1 < g_modules_count; ++j) g_modules[j] = g_modules[j + 1];
            --g_modules_count;
            break;
        }
    }
    pthread_mutex_unlock(&g_registry_lock);
    if (m->map_base && m->map_size)
        munmap((void *)m->map_base, m->map_size);
    free(m);
}

// ======================================================================
// Module list accessors
// ======================================================================
size_t module_count() { return g_modules_count; }

Module *module_at(size_t index)
{
    return index < g_modules_count ? g_modules[index] : NULL;
}

uintptr_t module_base(Module *m) { return m ? m->bias : 0; }
const char *module_name(Module *m) { return m ? m->name : ""; }

bool module_resolve_address(uintptr_t addr, const char **name, uintptr_t *offset)
{
    if (name) *name = "unknown";
    if (offset) *offset = 0;
    if (!addr) return false;
    bool found = false;
    pthread_mutex_lock(&g_registry_lock);
    for (size_t i = 0; i < g_modules_count && !found; ++i) {
        Module *m = g_modules[i];
        if (!m) continue;
        for (uint16_t j = 0; j < m->phnum; ++j) {
            const Elf64_Phdr &ph = m->phdr_copy[j];
            if (ph.p_type != PT_LOAD) continue;
            uintptr_t start = m->bias + (uintptr_t)ph.p_vaddr;
            uintptr_t end = start + (uintptr_t)ph.p_memsz;
            if (addr >= start && addr < end) {
                if (name) *name = m->name;
                if (offset) *offset = addr - m->bias;
                found = true;
                break;
            }
        }
    }
    pthread_mutex_unlock(&g_registry_lock);
    return found;
}

bool module_phdr(Module *m, const Elf64_Phdr **phdr, uint16_t *phnum, uintptr_t *base,
                 size_t *tls_modid, void **tls_data)
{
    if (!m) return false;
    if (phdr) *phdr = m->phdr_copy;
    if (phnum) *phnum = m->phnum;
    if (base) *base = m->bias;
    if (tls_modid) *tls_modid = m->tls_modid;
    if (tls_data) {
        void *p = NULL;
        if (m->tls_modid) {
            TlsBlock *b = tls_block_get();
            if (b && b->mem) p = b->mem + m->tls_offset;
        }
        *tls_data = p;
    }
    return true;
}

}  // namespace axiom
