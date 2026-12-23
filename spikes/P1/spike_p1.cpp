// Axiom P1 - Phase 1 Roblox loader harness (TITLE_ID AXIS00004).
//
// Loads /data/axiom/lib/libroblox.so (Roblox APK 2.750.2046, x86_64 split)
// through the console-validated loader in src/loader.cpp, recursively loading
// any DT_NEEDED library that exists in /data/axiom/lib/. Every module, NEEDED
// entry, relocation summary, unresolved symbol and .init_array constructor call
// is logged to /data/axiom/logs/P1.log, then the probe exits cleanly.
//
// Since Phase 2 the Bionic shims come from src/shims/ (the same registry the
// real app uses), not from a private copy in this probe.

#define AXIOM_LOG_MAX_LINES 6000

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "axiom_log.h"
#include "loader.h"
#include "shim.h"

static const char *LIBDIR = "/data/axiom/lib";
static const char *ASSETDIR = "/data/axiom/assets";

// ======================================================================
// Loaded modules (filled in dependency-first order)
// ======================================================================
static axiom::Module *g_loaded[32];
static char g_loaded_names[32][128];
static size_t g_loaded_count = 0;

static char g_loading[8][128];
static size_t g_loading_count = 0;

static bool file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool already_loaded(const char *name)
{
    for (size_t i = 0; i < g_loaded_count; ++i)
        if (strcmp(g_loaded_names[i], name) == 0) return true;
    return false;
}

static bool is_loading(const char *name)
{
    for (size_t i = 0; i < g_loading_count; ++i)
        if (strcmp(g_loading[i], name) == 0) return true;
    return false;
}

static bool read_file(const char *path, unsigned char **out, size_t *out_size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        axiom_log("P1 could not open %s errno=%d (%s)", path, errno, strerror(errno));
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long n = ftell(f);
    if (n < 0) { fclose(f); return false; }
    rewind(f);
    unsigned char *buf = (unsigned char *)malloc((size_t)n);
    if (!buf) { fclose(f); return false; }
    size_t r = fread(buf, 1, (size_t)n, f);
    fclose(f);
    if (r != (size_t)n) {
        axiom_log("P1 short read on %s (%zu/%ld)", path, r, n);
        free(buf);
        return false;
    }
    *out = buf;
    *out_size = (size_t)n;
    return true;
}

static axiom::Module *load_one(const char *path, const char *soname);

static bool needed_resolver(const char *soname, void *user)
{
    (void)user;
    if (already_loaded(soname) || is_loading(soname)) return true;
    char path[320];
    snprintf(path, sizeof(path), "%s/%s", LIBDIR, soname);
    if (file_exists(path)) {
        axiom_log("P1 NEEDED %s -> %s (loading)", soname, path);
        return load_one(path, soname) != NULL;
    }
    if (axiom::shim::provides_soname(soname)) {
        axiom_log("P1 NEEDED %s -> built-in Bionic shim", soname);
        return true;
    }
    axiom_log("P1 NEEDED %s -> MISSING (no file, no shim)", soname);
    return false;
}

static void loader_log(const char *line, void *user)
{
    (void)user;
    axiom_log("%s", line);
}

static axiom::Module *load_one(const char *path, const char *soname)
{
    for (size_t i = 0; i < g_loaded_count; ++i)
        if (strcmp(g_loaded_names[i], soname) == 0) return g_loaded[i];

    unsigned char *data = NULL;
    size_t size = 0;
    if (!read_file(path, &data, &size)) return NULL;
    axiom_log("P1 loading %s (%zu bytes)", path, size);

    if (g_loading_count < sizeof(g_loading) / sizeof(g_loading[0]))
        snprintf(g_loading[g_loading_count++], sizeof(g_loading[0]), "%s", soname);

    axiom::LoadOptions opts;
    opts.name = soname;
    opts.resolve_symbol = axiom::shim::resolve_symbol;
    opts.resolve_needed = needed_resolver;
    opts.log = loader_log;
    opts.run_initializers = false;
    opts.protect_relro = false;
    opts.trace_relocations = access("/data/axiom/trace_relocs", F_OK) == 0;

    axiom::Module *m = axiom::load_module(data, size, opts);
    free(data);
    if (g_loading_count) --g_loading_count;

    if (!m) {
        axiom_log("P1 FAILED to load %s", soname);
        return NULL;
    }
    if (g_loaded_count < sizeof(g_loaded) / sizeof(g_loaded[0])) {
        g_loaded[g_loaded_count] = m;
        snprintf(g_loaded_names[g_loaded_count], sizeof(g_loaded_names[0]), "%s", soname);
        ++g_loaded_count;
    }
    return m;
}

// ======================================================================
// Initializer observer
// ======================================================================
static size_t g_init_total = 0;
static size_t g_init_nonnull = 0;

static void init_observer(axiom::Module *m, size_t index, size_t count, void *fn,
                          void *user)
{
    (void)user;
    ++g_init_total;
    if (fn) ++g_init_nonnull;
    char step[192];
    snprintf(step, sizeof(step), "init %s %zu/%zu fn=%p", axiom::module_name(m),
             index + 1, count, fn);
    axiom_log_step(step);
}

// ======================================================================
// main
// ======================================================================
static void list_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        axiom_log("P1 %s: cannot open (errno=%d %s)", dir, errno, strerror(errno));
        return;
    }
    struct dirent *e;
    unsigned files = 0;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char path[320];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
            axiom_log("P1 file: %s (%lld bytes)", path, (long long)st.st_size);
            ++files;
        }
    }
    closedir(d);
    axiom_log("P1 %s: %u files", dir, files);
}

static void shim_log(const char *line) { axiom_log("%s", line); }

int main(void)
{
    axiom_log_init("P1");
    axiom::shim::set_logger(shim_log);
    axiom::shim::set_asset_directory(ASSETDIR);
    axiom::shim::thread_init();

    axiom_log("P1 Roblox loader harness (Phase 1/2) - APK 2.750.2046 x86_64 split");
    list_dir(LIBDIR);
    list_dir(ASSETDIR);

    axiom_log_step("1 load libroblox.so");
    char path[320];
    snprintf(path, sizeof(path), "%s/libroblox.so", LIBDIR);
    if (!file_exists(path)) {
        axiom_log("P1 FATAL: %s is missing - upload the APK libraries first", path);
        axiom_log_result("FAIL", "libroblox.so not found", NULL);
        axiom_log_shutdown();
        return 0;
    }
    if (!load_one(path, "libroblox.so")) {
        char kv[256];
        snprintf(kv, sizeof(kv), "modules=%zu unresolved_names=%zu",
                 g_loaded_count, axiom::shim::unresolved_count());
        axiom_log_result("FAIL", kv, NULL);
        axiom_log_shutdown();
        return 0;
    }

    size_t unresolved = axiom::shim::unresolved_count();
    axiom_log("P1 loaded modules=%zu unresolved_names=%zu", g_loaded_count, unresolved);
    for (size_t i = 0; i < unresolved; ++i)
        axiom_log("P1 unresolved[%zu]: %s", i, axiom::shim::unresolved_name(i));

    axiom_log_step("2 run initializers");
    for (size_t i = 0; i < g_loaded_count; ++i) {
        axiom_log("P1 initializers for %s", g_loaded_names[i]);
        axiom::run_initializers(g_loaded[i], init_observer, NULL);
        bool relro = axiom::protect_relro(g_loaded[i]);
        axiom_log("P1 %s: RELRO %s", g_loaded_names[i],
                  relro ? "protected" : "not protected");
    }

    axiom_log("P1 initializers: entries=%zu non-null=%zu", g_init_total,
              g_init_nonnull);
    if (g_init_nonnull == 0)
        axiom_log("P1 NOTE: .init_array entries are all NULL - Roblox's real init "
                  "runs from its ls_rbx_dyninit* sections at runtime (not reached yet)");

    axiom_log_step("3 done");
    char kv[320];
    snprintf(kv, sizeof(kv),
             "modules=%zu unresolved_names=%zu apk=2.750.2046",
             g_loaded_count, unresolved);
    const char *verdict = unresolved ? "INCONCLUSIVE" : "PASS";
    axiom_log_result(verdict, kv, NULL);

    axiom::shim::thread_fini();
    axiom_log_shutdown();
    return 0;
}
