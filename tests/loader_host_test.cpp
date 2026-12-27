// Axiom - loader host test: .init_array accounting and packed relocations.
//
// Builds a minimal ELF64 x86-64 ET_DYN in memory (one PT_LOAD, one PT_DYNAMIC,
// a .dynsym/.dynstr/.hash so the loader can size the symbol table, and a
// DT_INIT_ARRAY). The init-array slots hold host function pointers, so the
// test runs on any host architecture - the loader just calls the values.
//
// Regression A: run_initializers used to report every slot to the observer and
// count it as processed, even when the slot was null. The test fails on that
// old behaviour.
//
// Regression B: apply_android_rela added a group's offset/addend DELTA once per
// group instead of once per relocation, so every element after the first of a
// group wrote to the same address. On libroblox.so that left all 2378
// .init_array slots null (their R_X86_64_RELATIVE entries were mis-applied).
// Test C encodes one group of several relocations and requires every slot to be
// filled and run.

#include <stdio.h>
#include <string.h>

#include <vector>

#include <elf.h>

#include "loader.h"

// Older glibc <elf.h> does not name the Android packed-relocation tags.
#ifndef DT_ANDROID_RELA
#define DT_ANDROID_RELA 0x60000011
#endif
#ifndef DT_ANDROID_RELASZ
#define DT_ANDROID_RELASZ 0x60000012
#endif

namespace {

struct Recorder {
    int calls;
    int nulls;
    void *seen[8];
};

void record(axiom::Module *, size_t, size_t, void *fn, void *user)
{
    Recorder *r = (Recorder *)user;
    if (r->calls < 8) r->seen[r->calls] = fn;
    ++r->calls;
    if (!fn) ++r->nulls;
}

int g_ctor_a = 0;
int g_ctor_b = 0;
void ctor_a() { ++g_ctor_a; }
void ctor_b() { ++g_ctor_b; }

// A minimal loadable module: one RWX PT_LOAD covering everything, a
// PT_DYNAMIC with HASH/SYMTAB/STRTAB/INIT_ARRAY/INIT_ARRAYSZ. No relocations.
std::vector<unsigned char> make_module(size_t init_count, void *const *slots)
{
    const size_t ehdr = sizeof(Elf64_Ehdr);
    const size_t phdrs = 2 * sizeof(Elf64_Phdr);
    const size_t sym_off = ehdr + phdrs;
    const size_t sym_size = 2 * sizeof(Elf64_Sym);
    const size_t str_off = sym_off + sym_size;
    const size_t str_size = 8;  // "\0" padded
    const size_t hash_off = str_off + str_size;
    const size_t hash_size = 2 * sizeof(uint32_t);
    const size_t dyn_off = hash_off + hash_size;
    const size_t dyn_count = 6;
    const size_t dyn_size = dyn_count * sizeof(Elf64_Dyn);
    const size_t init_off = dyn_off + dyn_size;
    const size_t total = init_off + init_count * sizeof(void *);

    std::vector<unsigned char> buf(total, 0);
    unsigned char *p = buf.data();

    Elf64_Ehdr *eh = (Elf64_Ehdr *)p;
    eh->e_ident[EI_MAG0] = ELFMAG0;
    eh->e_ident[EI_MAG1] = ELFMAG1;
    eh->e_ident[EI_MAG2] = ELFMAG2;
    eh->e_ident[EI_MAG3] = ELFMAG3;
    eh->e_ident[EI_CLASS] = ELFCLASS64;
    eh->e_ident[EI_DATA] = ELFDATA2LSB;
    eh->e_ident[EI_VERSION] = EV_CURRENT;
    eh->e_type = ET_DYN;
    eh->e_machine = EM_X86_64;
    eh->e_version = EV_CURRENT;
    eh->e_phoff = ehdr;
    eh->e_ehsize = sizeof(Elf64_Ehdr);
    eh->e_phentsize = sizeof(Elf64_Phdr);
    eh->e_phnum = 2;

    Elf64_Phdr *ph = (Elf64_Phdr *)(p + ehdr);
    ph[0].p_type = PT_LOAD;
    ph[0].p_flags = PF_R | PF_W | PF_X;
    ph[0].p_offset = 0;
    ph[0].p_vaddr = 0;
    ph[0].p_filesz = total;
    ph[0].p_memsz = total;
    ph[0].p_align = 0x1000;
    ph[1].p_type = PT_DYNAMIC;
    ph[1].p_flags = PF_R | PF_W;
    ph[1].p_offset = dyn_off;
    ph[1].p_vaddr = dyn_off;
    ph[1].p_filesz = dyn_size;
    ph[1].p_memsz = dyn_size;
    ph[1].p_align = 8;

    // .dynsym: the null symbol plus one named symbol (never looked up).
    Elf64_Sym *sym = (Elf64_Sym *)(p + sym_off);
    sym[1].st_name = 1;
    sym[1].st_info = ELF64_ST_INFO(STB_GLOBAL, STT_NOTYPE);
    sym[1].st_shndx = SHN_ABS;
    // .dynstr
    p[str_off] = 0;
    memcpy(p + str_off + 1, "x", 2);
    // .hash: nbucket=1, nchain=nsyms=2
    uint32_t *hash = (uint32_t *)(p + hash_off);
    hash[0] = 1;
    hash[1] = 2;

    Elf64_Dyn *dyn = (Elf64_Dyn *)(p + dyn_off);
    int d = 0;
    dyn[d].d_tag = DT_HASH;       dyn[d++].d_un.d_ptr = hash_off;
    dyn[d].d_tag = DT_SYMTAB;     dyn[d++].d_un.d_ptr = sym_off;
    dyn[d].d_tag = DT_STRTAB;     dyn[d++].d_un.d_ptr = str_off;
    dyn[d].d_tag = DT_INIT_ARRAY; dyn[d++].d_un.d_ptr = init_off;
    dyn[d].d_tag = DT_INIT_ARRAYSZ; dyn[d++].d_un.d_val = init_count * sizeof(void *);
    dyn[d].d_tag = DT_NULL;

    void **arr = (void **)(p + init_off);
    for (size_t i = 0; i < init_count; ++i) arr[i] = slots[i];
    return buf;
}

// SLEB128, as bionic's packed-relocation stream uses it.
void put_sleb(std::vector<unsigned char> &v, int64_t x)
{
    bool more = true;
    while (more) {
        unsigned char b = (unsigned char)(x & 0x7f);
        x >>= 7;  // arithmetic shift keeps the sign
        if ((x == 0 && !(b & 0x40)) || (x == -1 && (b & 0x40)))
            more = false;
        else
            b |= 0x80;
        v.push_back(b);
    }
}

// A module whose .init_array is filled by an APS2 (DT_ANDROID_RELA) stream:
// one relocation at the array start, then a group of count-1 relocations
// spaced 8 bytes apart, all R_X86_64_GLOB_DAT for the symbol "x". The loader
// resolves "x" to ctor_a.
std::vector<unsigned char> make_android_module(size_t count)
{
    const size_t ehdr = sizeof(Elf64_Ehdr);
    const size_t phdrs = 2 * sizeof(Elf64_Phdr);
    const size_t sym_off = ehdr + phdrs;
    const size_t sym_size = 2 * sizeof(Elf64_Sym);
    const size_t str_off = sym_off + sym_size;
    const size_t str_size = 8;
    const size_t hash_off = str_off + str_size;
    const size_t hash_size = 2 * sizeof(uint32_t);
    const size_t dyn_off = hash_off + hash_size;
    const size_t dyn_count = 8;
    const size_t dyn_size = dyn_count * sizeof(Elf64_Dyn);
    const size_t init_off = dyn_off + dyn_size;
    const size_t init_size = count * sizeof(void *);
    const size_t rel_off = init_off + init_size;

    std::vector<unsigned char> aps = {'A', 'P', 'S', '2'};
    put_sleb(aps, (int64_t)count);          // relocation count
    const int64_t info = ((int64_t)1 << 32) | R_X86_64_GLOB_DAT;  // GLOB_DAT, sym 1
    put_sleb(aps, 1);                      // group 1: one relocation
    put_sleb(aps, 1);                      //   flags: GROUPED_BY_INFO
    put_sleb(aps, info);                  //   info (group header)
    put_sleb(aps, (int64_t)init_off);      //   offset delta (per element)
    put_sleb(aps, (int64_t)count - 1);     // group 2: the remaining slots
    put_sleb(aps, 2 | 1);                  //   flags: OFFSET_DELTA|GROUPED_BY_INFO
    put_sleb(aps, 8);                     //   offset delta, per element
    put_sleb(aps, info);                  //   info (group header)

    const size_t total = rel_off + aps.size();
    std::vector<unsigned char> buf(total, 0);
    unsigned char *p = buf.data();

    Elf64_Ehdr *eh = (Elf64_Ehdr *)p;
    eh->e_ident[EI_MAG0] = ELFMAG0;
    eh->e_ident[EI_MAG1] = ELFMAG1;
    eh->e_ident[EI_MAG2] = ELFMAG2;
    eh->e_ident[EI_MAG3] = ELFMAG3;
    eh->e_ident[EI_CLASS] = ELFCLASS64;
    eh->e_ident[EI_DATA] = ELFDATA2LSB;
    eh->e_ident[EI_VERSION] = EV_CURRENT;
    eh->e_type = ET_DYN;
    eh->e_machine = EM_X86_64;
    eh->e_version = EV_CURRENT;
    eh->e_phoff = ehdr;
    eh->e_ehsize = sizeof(Elf64_Ehdr);
    eh->e_phentsize = sizeof(Elf64_Phdr);
    eh->e_phnum = 2;

    Elf64_Phdr *ph = (Elf64_Phdr *)(p + ehdr);
    ph[0].p_type = PT_LOAD;
    ph[0].p_flags = PF_R | PF_W | PF_X;
    ph[0].p_offset = 0;
    ph[0].p_vaddr = 0;
    ph[0].p_filesz = total;
    ph[0].p_memsz = total;
    ph[0].p_align = 0x1000;
    ph[1].p_type = PT_DYNAMIC;
    ph[1].p_flags = PF_R | PF_W;
    ph[1].p_offset = dyn_off;
    ph[1].p_vaddr = dyn_off;
    ph[1].p_filesz = dyn_size;
    ph[1].p_memsz = dyn_size;
    ph[1].p_align = 8;

    Elf64_Sym *sym = (Elf64_Sym *)(p + sym_off);
    sym[1].st_name = 1;
    sym[1].st_info = ELF64_ST_INFO(STB_GLOBAL, STT_NOTYPE);
    sym[1].st_shndx = SHN_UNDEF;  // resolved through resolve_symbol
    p[str_off] = 0;
    memcpy(p + str_off + 1, "x", 2);
    uint32_t *hash = (uint32_t *)(p + hash_off);
    hash[0] = 1;
    hash[1] = 2;

    Elf64_Dyn *dyn = (Elf64_Dyn *)(p + dyn_off);
    int d = 0;
    dyn[d].d_tag = DT_HASH;          dyn[d++].d_un.d_ptr = hash_off;
    dyn[d].d_tag = DT_SYMTAB;        dyn[d++].d_un.d_ptr = sym_off;
    dyn[d].d_tag = DT_STRTAB;        dyn[d++].d_un.d_ptr = str_off;
    dyn[d].d_tag = DT_INIT_ARRAY;    dyn[d++].d_un.d_ptr = init_off;
    dyn[d].d_tag = DT_INIT_ARRAYSZ;  dyn[d++].d_un.d_val = init_size;
    dyn[d].d_tag = DT_ANDROID_RELA;  dyn[d++].d_un.d_ptr = rel_off;
    dyn[d].d_tag = DT_ANDROID_RELASZ; dyn[d++].d_un.d_val = aps.size();
    dyn[d].d_tag = DT_NULL;

    memcpy(p + rel_off, aps.data(), aps.size());
    return buf;
}

void *resolve_x(const char *name, bool, void *)
{
    if (name && strcmp(name, "x") == 0) return (void *)&ctor_a;
    return nullptr;
}

void log_loader(const char *line, void *) { printf("loader: %s\n", line); }

int failures = 0;

void check(bool ok, const char *what)
{
    printf("loader_host_test: %s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

}  // namespace

int main(void)
{
    // ---- Test A: all-null array (the libroblox shape) ----
    {
        void *slots[3] = {nullptr, nullptr, nullptr};
        std::vector<unsigned char> img = make_module(3, slots);
        axiom::LoadOptions opts;
        opts.name = "test-all-null.so";
        opts.run_initializers = false;
        axiom::Module *m = axiom::load_module(img.data(), img.size(), opts);
        check(m != nullptr, "load a module with 3 null init slots");
        if (m) {
            const Elf64_Phdr *ph = nullptr;
            uint16_t phnum = 0;
            uintptr_t base = 0;
            size_t modid = 0;
            void *tls_data = nullptr;
            bool ok = axiom::module_phdr(m, &ph, &phnum, &base, &modid, &tls_data);
            check(ok && ph != nullptr && phnum >= 1 && base != 0,
                  "module base is known for address resolution");
            const char *rname = nullptr;
            uintptr_t roff = 99;
            check(axiom::module_resolve_address(base, &rname, &roff) &&
                      rname && strcmp(rname, "test-all-null.so") == 0 && roff == 0,
                  "module_resolve_address resolves base to name+0");
            check(axiom::module_resolve_address(base + 1, &rname, &roff) &&
                      rname && strcmp(rname, "test-all-null.so") == 0 && roff == 1,
                  "module_resolve_address reports bias-relative offset");
            check(!axiom::module_resolve_address((uintptr_t)&rname, &rname, &roff) &&
                      strcmp(rname, "unknown") == 0 && roff == 0,
                  "module_resolve_address rejects addresses outside modules");

            Recorder r = {0, 0, {nullptr}};
            axiom::InitStats st = {99, 99, 99};
            axiom::run_initializers(m, record, &r, &st);
            check(r.calls == 0, "observer is not told a null slot ran");
            check(r.nulls == 0, "observer never receives a null function");
            check(st.entries == 3, "stats.entries counts all 3 slots");
            check(st.called == 0, "stats.called is 0");
            check(st.skipped == 3, "stats.skipped is 3");
            axiom::unload_module(m);
            const char *uname = nullptr;
            uintptr_t uoff = 77;
            check(!axiom::module_resolve_address(base, &uname, &uoff) &&
                      strcmp(uname, "unknown") == 0 && uoff == 0,
                  "module_resolve_address forgets unloaded modules");
        }
    }

    // ---- Test B: mixed array ----
    {
        g_ctor_a = g_ctor_b = 0;
        void *slots[4] = {(void *)&ctor_a, nullptr, (void *)&ctor_b, nullptr};
        std::vector<unsigned char> img = make_module(4, slots);
        axiom::LoadOptions opts;
        opts.name = "test-mixed.so";
        opts.run_initializers = false;
        axiom::Module *m = axiom::load_module(img.data(), img.size(), opts);
        check(m != nullptr, "load a module with 2 real and 2 null init slots");
        if (m) {
            Recorder r = {0, 0, {nullptr}};
            axiom::InitStats st = {99, 99, 99};
            axiom::run_initializers(m, record, &r, &st);
            check(g_ctor_a == 1 && g_ctor_b == 1, "both real constructors ran once");
            check(r.calls == 2, "observer saw exactly the 2 real constructors");
            check(r.nulls == 0, "observer never receives a null function");
            check(st.entries == 4 && st.called == 2 && st.skipped == 2,
                  "stats: entries=4 called=2 skipped=2");
            axiom::unload_module(m);
        }
    }

    // ---- Test C: APS2 group deltas apply to every element ----
    {
        g_ctor_a = 0;
        const size_t n = 5;
        std::vector<unsigned char> img = make_android_module(n);
        axiom::LoadOptions opts;
        opts.name = "test-android-rela.so";
        opts.resolve_symbol = resolve_x;
        opts.log = log_loader;
        opts.run_initializers = false;
        axiom::Module *m = axiom::load_module(img.data(), img.size(), opts);
        check(m != nullptr, "load a module with an APS2 relocation group");
        if (m) {
            axiom::InitStats st = {99, 99, 99};
            axiom::run_initializers(m, nullptr, nullptr, &st);
            check(st.entries == n, "APS2: all slots are entries");
            check(st.called == n, "APS2: every group element filled its own slot");
            check(st.skipped == 0, "APS2: no slot left null");
            check(g_ctor_a == (int)n, "APS2: each relocated slot ran once");
            axiom::unload_module(m);
        }
    }

    printf("loader_host_test: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
