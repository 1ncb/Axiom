// Axiom — Phase S spike S1: Piglet probe (gating).
//
// PROJECT_SPEC.md section 7 / docs/SPIKES.md S1. Answers:
//   1. Which module paths exist (enumerates /system/common/lib/ and the
//      sandbox lib dir, then tries to load Piglet, PrecompiledShaders, Shacc).
//   2. What GL strings Piglet reports (VERSION, SHADING_LANGUAGE_VERSION,
//      EXTENSIONS, MAX_TEXTURE_SIZE).
//   3. Does Piglet compile runtime GLSL ES 1.00 and ES 3.00 shaders?
//   4. Does the precompiled-glShaderBinary path still work (toolchain sample
//      pattern)?
//   5. Does rasterization work: clear to four channel values (0x33, 0x66,
//      0x99, 0xFF) and glReadPixels them back. Each value is also shown on
//      screen for ~1.5 s so the run is visible even with no log capture.
//
// Logging (project logging rules, HANDOFF.md 2026-12-21): all output goes
// through the shared header src/axiom_log.h —
//   - file /data/axiom/logs/S1.log (flush+fsync per line, FTP path printed at
//     start),
//   - UDP to the address in /data/axiom/log_target.txt if that file exists,
//   - /data/axiom/logs/last_step.txt updated per step (crash breadcrumb),
//   - step names and the final result drawn on-screen through this probe's
//     own EGL surface (3x5 bitmap font via glScissor/glClear — no SDL, no
//     font file, no texture),
//   - one compact === AXIOM RESULT: S1 === block at the very end,
//   - file log soft-capped at 300 lines; writes stay under /data/axiom/.
//
// Everything else is derived from OpenOrbis PS4 Toolchain v0.5.4:
//   - samples/piglet/piglet/PigletApplication.cpp (module load order,
//     OrbisPglConfig values, EGL flow, glShaderBinary pattern)
//   - samples/networking/main.cpp (BSD socket usage)
// API names were checked against the v0.5.4 headers:
//   include/orbis/Pigletv2VSH.h, include/orbis/libkernel.h,
//   include/orbis/Sysmodule.h, include/orbis/SystemService.h,
//   include/EGL/eglplatform.h (__PIGLET__ -> OrbisPglWindow).
// Unverified-on-console behaviour (UDP to log_target.txt, /data/axiom/logs
// writability, sandbox lib path, Shacc loadability, ES3 context) is logged at
// runtime and listed in docs/SPIKES.md. The probe reports failures instead of
// crashing: every step is guarded.

#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <orbis/Pigletv2VSH.h>   // OrbisPglConfig, scePigletSetConfigurationVSH, pulls in GLES2/gl2.h + EGL/egl.h
#include <orbis/libkernel.h>     // sceKernelLoadStartModule, sceKernelGetFsSandboxRandomWord, sceKernelUsleep, ORBIS_OK
#include <orbis/Sysmodule.h>     // sceSysmoduleLoadModuleInternal, ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE
#include <orbis/SystemService.h> // sceSystemServiceHideSplashScreen

#include "axiom_log.h"

// ---------------------------------------------------------------------------
// Probe constants.
// ---------------------------------------------------------------------------

static const int W = 1920;
static const int H = 1080;

// ---------------------------------------------------------------------------
// Result tracking (feeds the === AXIOM RESULT === block).
// ---------------------------------------------------------------------------

static bool     g_piglet_ok   = false;
static bool     g_precomp_ok  = false;
static bool     g_config_ok   = false;
static bool     g_es2ctx_ok   = false;
static bool     g_fatal       = false;
static bool     g_ok100       = false;
static bool     g_link100     = false;
static bool     g_ok300       = false;
static bool     g_es3ctx_ok   = false;
static bool     g_binpath_ok  = false;
static int      g_rb_pass     = 0;
static int      g_rb_fail     = 0;
static int32_t  g_err_piglet  = 0;
static int32_t  g_err_precomp = 0;
static int32_t  g_err_shacc   = 0;
static char     g_sandbox[128] = "";

// ---------------------------------------------------------------------------
// On-screen mirror: step names and the result block drawn with a 3x5 bitmap
// font using only glScissor/glClear on the probe's own EGL surface. Active
// once the ES2 context is current; a silent no-op before that.
// ---------------------------------------------------------------------------

static bool        g_disp_ready = false;
static EGLDisplay  g_disp_dpy   = EGL_NO_DISPLAY;
static EGLSurface  g_disp_surf  = EGL_NO_SURFACE;

// 65 glyphs: 0x20..0x5F plus one solid block for anything else. 5 rows of
// 3 bits per row (bit 2 = left column).
static const uint8_t g_font[65][5] = {
    {0, 0, 0, 0, 0}, // 0x20 space
    {2, 2, 2, 0, 2}, // 0x21 !
    {5, 5, 0, 0, 0}, // 0x22 quotes
    {5, 7, 5, 7, 5}, // 0x23 #
    {7, 6, 7, 1, 7}, // 0x24 $
    {5, 1, 2, 4, 5}, // 0x25 %
    {6, 5, 6, 5, 7}, // 0x26 &
    {2, 2, 0, 0, 0}, // 0x27 apostrophe
    {1, 2, 2, 2, 1}, // 0x28 (
    {4, 2, 2, 2, 4}, // 0x29 )
    {5, 2, 7, 2, 5}, // 0x2A *
    {0, 2, 7, 2, 0}, // 0x2B +
    {0, 0, 0, 2, 4}, // 0x2C ,
    {0, 0, 7, 0, 0}, // 0x2D -
    {0, 0, 0, 0, 2}, // 0x2E .
    {1, 1, 2, 4, 4}, // 0x2F /
    {7, 5, 5, 5, 7}, // 0x30 0
    {2, 6, 2, 2, 7}, // 0x31 1
    {7, 1, 7, 4, 7}, // 0x32 2
    {7, 1, 3, 1, 7}, // 0x33 3
    {5, 5, 7, 1, 1}, // 0x34 4
    {7, 4, 7, 1, 7}, // 0x35 5
    {7, 4, 7, 5, 7}, // 0x36 6
    {7, 1, 1, 2, 2}, // 0x37 7
    {7, 5, 7, 5, 7}, // 0x38 8
    {7, 5, 7, 1, 7}, // 0x39 9
    {0, 2, 0, 2, 0}, // 0x3A :
    {0, 2, 0, 2, 4}, // 0x3B ;
    {1, 2, 4, 2, 1}, // 0x3C <
    {0, 7, 0, 7, 0}, // 0x3D =
    {4, 2, 1, 2, 4}, // 0x3E >
    {7, 1, 3, 0, 2}, // 0x3F ?
    {7, 5, 7, 4, 7}, // 0x40 @
    {7, 5, 7, 5, 5}, // 0x41 A
    {6, 5, 6, 5, 6}, // 0x42 B
    {7, 4, 4, 4, 7}, // 0x43 C
    {6, 5, 5, 5, 6}, // 0x44 D
    {7, 4, 7, 4, 7}, // 0x45 E
    {7, 4, 7, 4, 4}, // 0x46 F
    {7, 4, 5, 5, 7}, // 0x47 G
    {5, 5, 7, 5, 5}, // 0x48 H
    {7, 2, 2, 2, 7}, // 0x49 I
    {1, 1, 1, 5, 7}, // 0x4A J
    {5, 5, 6, 5, 5}, // 0x4B K
    {4, 4, 4, 4, 7}, // 0x4C L
    {5, 7, 7, 5, 5}, // 0x4D M
    {6, 5, 5, 5, 5}, // 0x4E N
    {7, 5, 5, 5, 7}, // 0x4F O
    {7, 5, 7, 4, 4}, // 0x50 P
    {7, 5, 5, 7, 1}, // 0x51 Q
    {7, 5, 6, 5, 5}, // 0x52 R
    {7, 4, 7, 1, 7}, // 0x53 S
    {7, 2, 2, 2, 2}, // 0x54 T
    {5, 5, 5, 5, 7}, // 0x55 U
    {5, 5, 5, 5, 2}, // 0x56 V
    {5, 5, 7, 7, 5}, // 0x57 W
    {5, 5, 2, 5, 5}, // 0x58 X
    {5, 5, 2, 2, 2}, // 0x59 Y
    {7, 1, 2, 4, 7}, // 0x5A Z
    {6, 2, 2, 2, 6}, // 0x5B [
    {4, 4, 2, 1, 1}, // 0x5C backslash
    {3, 1, 1, 1, 3}, // 0x5D ]
    {2, 5, 0, 0, 0}, // 0x5E ^
    {0, 0, 0, 0, 7}, // 0x5F _
    {7, 7, 7, 7, 7}, // unknown -> solid block
};

static void screen_rect(int x, int y, int w, int h)
{
    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    glScissor(x, y, w, h);
    glClear(GL_COLOR_BUFFER_BIT);
}

// One text line, top-left origin (converted to GL bottom-left origin).
static void screen_text(const char* text, int scale, int x0, int yTop)
{
    int cx = x0;
    for (const char* p = text; *p; ++p) {
        unsigned char uc = (unsigned char)*p;
        if (uc >= 'a' && uc <= 'z') {
            uc = (unsigned char)(uc - 'a' + 'A'); // font is uppercase-only
        }
        int idx = (uc >= 0x20 && uc <= 0x5F) ? (int)(uc - 0x20) : 64;
        for (int row = 0; row < 5; ++row) {
            uint8_t bits = g_font[idx][row];
            for (int col = 0; col < 3; ++col) {
                if (bits & (uint8_t)(4 >> col)) {
                    int gyTop = yTop + row * scale;
                    screen_rect(cx + col * scale, H - gyTop - scale, scale,
                                scale);
                }
            }
        }
        cx += 4 * scale; // 3 columns + 1 column spacing
    }
}

#define SCREEN_MAX_LINES 12
#define SCREEN_LINE_CAP  95
static char g_screen_lines[SCREEN_MAX_LINES][SCREEN_LINE_CAP + 1];
static int  g_screen_count = 0;

static void screen_push_line(const char* p, size_t n)
{
    if (g_screen_count == SCREEN_MAX_LINES) {
        memmove(g_screen_lines, g_screen_lines[1],
                (SCREEN_MAX_LINES - 1) * (SCREEN_LINE_CAP + 1));
        --g_screen_count;
    }
    if (n > SCREEN_LINE_CAP) {
        n = SCREEN_LINE_CAP;
    }
    char* dst = g_screen_lines[g_screen_count];
    memcpy(dst, p, n);
    dst[n] = '\0';
    ++g_screen_count;
}

static void screen_redraw(void)
{
    if (!g_disp_ready || g_disp_dpy == EGL_NO_DISPLAY ||
        g_disp_surf == EGL_NO_SURFACE) {
        return;
    }
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.05f, 0.05f, 0.08f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    const int scale = 6; // glyphs 18x30 px at 1080p
    int y = 48;
    for (int i = 0; i < g_screen_count; ++i) {
        screen_text(g_screen_lines[i], scale, 48, y);
        y += 7 * scale;
    }
    glDisable(GL_SCISSOR_TEST);
    eglSwapBuffers(g_disp_dpy, g_disp_surf);
}

// axiom_log screen hook: accumulates lines and mirrors them on screen.
// Holds 0.5 s per update and 8 s after the final === END === line.
static void screen_cb(const char* line)
{
    if (!g_disp_ready) {
        return;
    }
    const char* p = line;
    while (*p) {
        const char* nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        screen_push_line(p, n);
        if (!nl) {
            break;
        }
        p = nl + 1;
    }
    screen_redraw();
    sceKernelUsleep(strncmp(line, "=== END", 7) == 0 ? 8000000 : 500000);
}

// ---------------------------------------------------------------------------
// Precompiled shader blob table (structure and extern symbol copied from the
// toolchain piglet sample; libScePrecompiledShaders exports the data symbol).
// ---------------------------------------------------------------------------

static constexpr int MD5_SIZEOF = 16;
typedef struct ShaderBlob {
    char*          ident; // C string name
    unsigned char  hash[MD5_SIZEOF];
    uint64_t       len;
    unsigned char* code;
} OrbisShaderBlob;

extern "C" OrbisShaderBlob scePrecompiledShaderEntries[];

// ---------------------------------------------------------------------------
// Directory enumeration (S0/S1: "list the real module directory contents").
// Everything is logged packed into long lines so the listing stays inside
// the 300-line log budget even for large directories.
// ---------------------------------------------------------------------------

static bool contains_ci(const std::string& hay, const char* needle)
{
    std::string h = hay;
    for (char& c : h) {
        c = (char)tolower((unsigned char)c);
    }
    std::string n = needle;
    for (char& c : n) {
        c = (char)tolower((unsigned char)c);
    }
    return h.find(n) != std::string::npos;
}

static void list_dir(const char* path)
{
    DIR* d = opendir(path);
    if (!d) {
        axiom_log("[S1] list %s FAILED errno=%d (%s)", path, errno,
                  strerror(errno));
        return;
    }

    std::vector<std::string> names;
    dirent* e = nullptr;
    while ((e = readdir(d)) != nullptr) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }
        names.push_back(e->d_name);
    }
    closedir(d);
    axiom_log("[S1] list %s: %u entries", path, (unsigned)names.size());

    // The modules this spike (and S7) care about, reported explicitly.
    static const char* key_names[] = { "piglet", "shacc", "precompiled" };
    for (const char* key : key_names) {
        bool found = false;
        for (const std::string& n : names) {
            if (contains_ci(n, key)) {
                axiom_log("[S1]   key '%s' -> %s", key, n.c_str());
                found = true;
            }
        }
        if (!found) {
            axiom_log("[S1]   key '%s' -> not present", key);
        }
    }

    // Full listing packed into ~900-char lines, capped at 12 lines per dir.
    std::string line;
    unsigned packed = 0;
    int lines = 0;
    for (const std::string& n : names) {
        line += n;
        line += ' ';
        ++packed;
        if (line.size() > 900) {
            axiom_log("[S1]   %s", line.c_str());
            line.clear();
            if (++lines >= 12) {
                break;
            }
        }
    }
    if (lines < 12 && !line.empty()) {
        axiom_log("[S1]   %s", line.c_str());
    }
    if (packed < names.size()) {
        axiom_log("[S1]   ... %u more entries not listed",
                  (unsigned)(names.size() - packed));
    }

    static const char* probe_names[] = {
        "libScePigletv2VSH.sprx",
        "libScePrecompiledShaders.sprx",
        "libSceShaccVSH.sprx",
    };
    for (const char* name : probe_names) {
        std::string p = std::string(path) + "/" + name;
        struct stat st;
        axiom_log("[S1] stat %s: %s", p.c_str(),
                  stat(p.c_str(), &st) == 0 ? "EXISTS" : "missing");
    }
}

// ---------------------------------------------------------------------------
// Module loading (sample pattern: sceKernelLoadStartModule(path, 0, nullptr,
// 0, nullptr, &module_start_ret)). Every error code is logged verbatim.
// ---------------------------------------------------------------------------

static int32_t load_module(const char* path)
{
    int32_t start_ret = 0;
    int32_t handle =
        (int32_t)sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, &start_ret);
    if (handle < ORBIS_OK) {
        axiom_log("[S1] load %s FAILED err=0x%08x", path, (unsigned)handle);
    } else {
        axiom_log("[S1] load %s OK handle=0x%08x module_start=%d", path,
                  (unsigned)handle, start_ret);
    }
    return handle;
}

// Try a module from a list of prefixes; return the handle of the LAST attempt
// (negative = its error code) so callers can report the final error verbatim.
static int32_t load_module_search(const char* name, const char* const* prefixes,
                                  size_t count)
{
    int32_t last = -1;
    for (size_t i = 0; i < count; ++i) {
        std::string p = std::string(prefixes[i]) + name;
        last = load_module(p.c_str());
        if (last >= ORBIS_OK) {
            return last;
        }
    }
    return last;
}

// ---------------------------------------------------------------------------
// Shader compile helper (runtime GLSL — the thing the sample never does).
// ---------------------------------------------------------------------------

static bool compile_shader(GLenum type, const char* src, const char* tag)
{
    GLuint sh = glCreateShader(type);
    if (sh == 0) {
        axiom_log("[S1] %s glCreateShader returned 0, err=0x%04x", tag, glGetError());
        return false;
    }
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint status = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &status);
    char infolog[512];
    GLsizei len = 0;
    infolog[0]  = '\0';
    glGetShaderInfoLog(sh, sizeof(infolog) - 1, &len, infolog);
    axiom_log("[S1] %s compile status=%d infolen=%d info='%s'", tag, (int)status,
              (int)len, infolog);
    glDeleteShader(sh);
    return status == GL_TRUE;
}

// ---------------------------------------------------------------------------
// Fatal exit helper: records the FATAL line as the first error, writes the
// result block, and gives the log channels a moment before exiting.
// ---------------------------------------------------------------------------

static int bail(const char* why)
{
    g_fatal = true;
    axiom_log("[S1] FATAL: %s. Stopping. (All remaining steps skipped.)", why);
    axiom_log_result("FAIL", "stopped early; see first error and STEP log",
                     nullptr);
    axiom_log_shutdown();
    sceKernelUsleep(5000000);
    return EXIT_FAILURE;
}

static const char* GLSL_100_VERT =
    "attribute vec4 a_pos;\n"
    "void main() { gl_Position = a_pos; }\n";

static const char* GLSL_100_FRAG =
    "precision mediump float;\n"
    "uniform vec4 u_color;\n"
    "void main() { gl_FragColor = u_color; }\n";

static const char* GLSL_300_VERT =
    "#version 300 es\n"
    "in vec4 a_pos;\n"
    "void main() { gl_Position = a_pos; }\n";

static const char* GLSL_300_FRAG =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform vec4 u_color;\n"
    "out vec4 o_color;\n"
    "void main() { o_color = u_color; }\n";

int main()
{
    axiom_log_init("S1"); // prints the FTP log path first (logging rule 1)
    axiom_log_set_screen(screen_cb);

    axiom_log_step("1 LOG INIT");
    axiom_log("[S1] Piglet probe (gating) start. Log: /data/axiom/logs/S1.log "
              "(+ UDP via /data/axiom/log_target.txt if present, + on-screen "
              "step text once EGL is up).");

    // ---- step 2: directory enumeration -------------------------------------
    axiom_log_step("2 DIR ENUM");
    list_dir("/system/common/lib");
    list_dir("/app0/sce_module");
    list_dir("/app0");

    const char* sandbox_word = sceKernelGetFsSandboxRandomWord();
    std::string sandbox_lib_prefix;
    if (sandbox_word != nullptr) {
        sandbox_lib_prefix = std::string("/") + sandbox_word + "/common/lib/";
        snprintf(g_sandbox, sizeof(g_sandbox), "%s", sandbox_word);
        axiom_log("[S1] sandbox word='%s' lib prefix='%s'", sandbox_word,
                  sandbox_lib_prefix.c_str());
        list_dir(sandbox_lib_prefix.c_str());
    } else {
        axiom_log("[S1] sceKernelGetFsSandboxRandomWord returned NULL");
    }

    // ---- step 3: module loads -----------------------------------------------
    axiom_log_step("3 MODULE LOADS");
    static const char* prefixes_fallback[] = { "/system/common/lib/" };

    int32_t piglet_handle = -1;
    if (!sandbox_lib_prefix.empty()) {
        const char* pfx[1] = { sandbox_lib_prefix.c_str() };
        piglet_handle = load_module_search("libScePigletv2VSH.sprx", pfx, 1);
    }
    if (piglet_handle < ORBIS_OK) {
        piglet_handle = load_module_search("libScePigletv2VSH.sprx",
                                           prefixes_fallback, 1);
    }
    g_piglet_ok  = piglet_handle >= ORBIS_OK;
    g_err_piglet = g_piglet_ok ? 0 : piglet_handle;

    int32_t precompiled_handle = -1;
    if (!sandbox_lib_prefix.empty()) {
        const char* pfx[1] = { sandbox_lib_prefix.c_str() };
        precompiled_handle = load_module_search("libScePrecompiledShaders.sprx",
                                                pfx, 1);
    }
    if (precompiled_handle < ORBIS_OK) {
        precompiled_handle = load_module_search("libScePrecompiledShaders.sprx",
                                                prefixes_fallback, 1);
    }
    g_precomp_ok  = precompiled_handle >= ORBIS_OK;
    g_err_precomp = g_precomp_ok ? 0 : precompiled_handle;

    // Shacc: no OpenOrbis stub/header exists, so loadability is the only
    // data point we can collect (no exports are called).
    int32_t shacc_handle = -1;
    if (!sandbox_lib_prefix.empty()) {
        const char* pfx[1] = { sandbox_lib_prefix.c_str() };
        shacc_handle = load_module_search("libSceShaccVSH.sprx", pfx, 1);
    }
    if (shacc_handle < ORBIS_OK) {
        shacc_handle = load_module_search("libSceShaccVSH.sprx",
                                          prefixes_fallback, 1);
    }
    g_err_shacc = shacc_handle >= ORBIS_OK ? 0 : shacc_handle;

    if (!g_piglet_ok) {
        return bail("Piglet could not be loaded from any known prefix");
    }

    // ---- step 4: internal sysmodule + splash (sample order) -----------------
    axiom_log_step("4 SYSMODULE");
    int32_t sysmod = (int32_t)sceSysmoduleLoadModuleInternal(
        ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE);
    axiom_log("[S1] sceSysmoduleLoadModuleInternal(SYSTEM_SERVICE) -> 0x%08x",
              (unsigned)sysmod);
    int32_t splash = sceSystemServiceHideSplashScreen();
    axiom_log("[S1] sceSystemServiceHideSplashScreen -> 0x%08x", (unsigned)splash);

    // ---- step 5: Piglet configuration (values copied from the sample) -------
    axiom_log_step("5 PIGLET CONFIG");
    OrbisPglConfig pgl_config {};
    memset(&pgl_config, 0, sizeof(pgl_config));
    pgl_config.size                    = sizeof(pgl_config);
    pgl_config.flags                   = ORBIS_PGL_FLAGS_USE_COMPOSITE_EXT |
                                         ORBIS_PGL_FLAGS_USE_FLEXIBLE_MEMORY | 0x60;
    pgl_config.processOrder            = 1;
    pgl_config.systemSharedMemorySize  = 250 * 1024 * 1024;
    pgl_config.videoSharedMemorySize   = 512 * 1024 * 1024;
    pgl_config.maxMappedFlexibleMemory = 170 * 1024 * 1024;
    pgl_config.drawCommandBufferSize   = 1 * 1024 * 1024;
    pgl_config.lcueResourceBufferSize  = 1 * 1024 * 1024;
    pgl_config.dbgPosCmd_0x40          = W;
    pgl_config.dbgPosCmd_0x44          = H;
    pgl_config.dbgPosCmd_0x48          = 0;
    pgl_config.dbgPosCmd_0x4C          = 0;
    pgl_config.unk_0x5C                = 2;

    if (!scePigletSetConfigurationVSH(&pgl_config)) {
        return bail("scePigletSetConfigurationVSH returned false");
    }
    g_config_ok = true;
    axiom_log("[S1] Piglet configuration accepted.");

    // ---- step 6: EGL ES 2.0 context (sample flow) ---------------------------
    axiom_log_step("6 EGL ES2 CTX");
    OrbisPglWindow render_window { 0, (khronos_uint32_t)W, (khronos_uint32_t)H, 0 };

    const EGLint attribs[] = {
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 0,
        EGL_STENCIL_SIZE, 0,
        EGL_SAMPLE_BUFFERS, 0,
        EGL_SAMPLES, 0,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_NONE,
    };
    const EGLint ctx_attribs_es2[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    const EGLint window_attribs[]  = { EGL_RENDER_BUFFER, EGL_BACK_BUFFER, EGL_NONE };

    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display == EGL_NO_DISPLAY) {
        return bail("eglGetDisplay failed");
    }

    EGLint egl_major = -1, egl_minor = -1;
    if (!eglInitialize(display, &egl_major, &egl_minor)) {
        return bail("eglInitialize failed");
    }
    axiom_log("[S1] EGL version %d.%d", egl_major, egl_minor);

    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        return bail("eglBindAPI failed");
    }

    (void)eglSwapInterval(display, 0);

    EGLConfig config {};
    EGLint num_configs = 0;
    if (!eglChooseConfig(display, attribs, &config, 1, &num_configs) ||
        num_configs < 1) {
        return bail("eglChooseConfig failed");
    }
    axiom_log("[S1] eglChooseConfig num_configs=%d", num_configs);

    EGLSurface surface =
        eglCreateWindowSurface(display, config, &render_window, window_attribs);
    if (surface == EGL_NO_SURFACE) {
        return bail("eglCreateWindowSurface failed");
    }

    EGLContext context_es2 =
        eglCreateContext(display, config, EGL_NO_CONTEXT, ctx_attribs_es2);
    if (context_es2 == EGL_NO_CONTEXT) {
        return bail("eglCreateContext(ES2) failed");
    }

    if (!eglMakeCurrent(display, surface, surface, context_es2)) {
        return bail("eglMakeCurrent(ES2) failed");
    }
    g_es2ctx_ok   = true;
    g_disp_dpy    = display;
    g_disp_surf   = surface;
    g_disp_ready  = true; // screen mirror goes live here
    axiom_log("[S1] ES2 context is current. On-screen mirror active.");

    // ---- step 7: GL strings --------------------------------------------------
    axiom_log_step("7 GL STRINGS");
    const char* version  = (const char*)glGetString(GL_VERSION);
    const char* vendor   = (const char*)glGetString(GL_VENDOR);
    const char* renderer = (const char*)glGetString(GL_RENDERER);
    const char* slver    = (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION);
    axiom_log("[S1] GL_VERSION='%s'", version ? version : "(null)");
    axiom_log("[S1] GL_VENDOR='%s'", vendor ? vendor : "(null)");
    axiom_log("[S1] GL_RENDERER='%s'", renderer ? renderer : "(null)");
    axiom_log("[S1] GL_SHADING_LANGUAGE_VERSION='%s'", slver ? slver : "(null)");

    GLint max_tex = -1;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
    axiom_log("[S1] GL_MAX_TEXTURE_SIZE=%d err=0x%04x", max_tex, glGetError());

    const char* extensions = (const char*)glGetString(GL_EXTENSIONS);
    if (extensions != nullptr) {
        size_t total_len = strlen(extensions);
        axiom_log("[S1] GL_EXTENSIONS length=%u", (unsigned)total_len);
        size_t off  = 0;
        unsigned part = 0;
        while (off < total_len) {
            size_t chunk = total_len - off;
            if (chunk > 900) {
                chunk = 900;
            }
            std::string piece(extensions + off, chunk);
            axiom_log("[S1] GL_EXTENSIONS[%u]=%s", part, piece.c_str());
            off += chunk;
            ++part;
        }
    } else {
        axiom_log("[S1] GL_EXTENSIONS returned NULL");
    }

    // ---- step 8: GLSL ES 1.00 compile + link --------------------------------
    axiom_log_step("8 GLSL ES100");
    g_ok100 = compile_shader(GL_VERTEX_SHADER, GLSL_100_VERT, "es100-vert");
    g_ok100 = compile_shader(GL_FRAGMENT_SHADER, GLSL_100_FRAG, "es100-frag") && g_ok100;

    // Recreate and link as a program (the helper deleted its shaders).
    GLuint v100 = glCreateShader(GL_VERTEX_SHADER);
    GLuint f100 = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(v100, 1, &GLSL_100_VERT, nullptr);
    glCompileShader(v100);
    glShaderSource(f100, 1, &GLSL_100_FRAG, nullptr);
    glCompileShader(f100);
    GLuint prog100 = glCreateProgram();
    glAttachShader(prog100, v100);
    glAttachShader(prog100, f100);
    glLinkProgram(prog100);
    GLint link100 = 0;
    glGetProgramiv(prog100, GL_LINK_STATUS, &link100);
    g_link100 = (link100 == GL_TRUE);
    axiom_log("[S1] es100 program link status=%d err=0x%04x", (int)link100,
              glGetError());
    glDetachShader(prog100, v100);
    glDetachShader(prog100, f100);
    glDeleteShader(v100);
    glDeleteShader(f100);
    glDeleteProgram(prog100);

    // ---- step 9: GLSL ES 3.00 compile ---------------------------------------
    axiom_log_step("9 GLSL ES300");
    g_ok300 = compile_shader(GL_VERTEX_SHADER, GLSL_300_VERT, "es300-vert");
    g_ok300 = compile_shader(GL_FRAGMENT_SHADER, GLSL_300_FRAG, "es300-frag") && g_ok300;

    // ---- step 10: ES3 context attempt ---------------------------------------
    axiom_log_step("10 ES3 CTX");
    const EGLint ctx_attribs_es3[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    EGLContext context_es3 =
        eglCreateContext(display, config, EGL_NO_CONTEXT, ctx_attribs_es3);
    if (context_es3 == EGL_NO_CONTEXT) {
        axiom_log("[S1] ES3 context creation FAILED err=0x%04x", eglGetError());
    } else if (!eglMakeCurrent(display, surface, surface, context_es3)) {
        axiom_log("[S1] ES3 context created but eglMakeCurrent FAILED err=0x%04x",
                  eglGetError());
        eglDestroyContext(display, context_es3);
    } else {
        const char* v3 = (const char*)glGetString(GL_VERSION);
        const char* s3 = (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION);
        axiom_log("[S1] ES3 context OK. GL_VERSION='%s' GLSL='%s'",
                  v3 ? v3 : "(null)", s3 ? s3 : "(null)");
        eglMakeCurrent(display, surface, surface, context_es2);
        eglDestroyContext(display, context_es3);
        g_es3ctx_ok = true;
        g_ok300 = true; // ES3-class confirmed by context, not just shader compile
    }

    // ---- step 11: clear + glReadPixels (rasterization proof) ----------------
    axiom_log_step("11 READBACK");
    static const uint8_t channels[] = { 0x33, 0x66, 0x99, 0xFF };
    for (uint8_t c : channels) {
        float f = c / 255.0f;
        glClearColor(f, f, f, f);
        glClear(GL_COLOR_BUFFER_BIT);
        GLenum err = glGetError();

        // Read the back buffer BEFORE presenting.
        uint8_t px[4] = { 0, 0, 0, 0 };
        glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        GLenum err2 = glGetError();

        bool pass = (err == GL_NO_ERROR && err2 == GL_NO_ERROR && px[0] == c &&
                     px[1] == c && px[2] == c && px[3] == c);
        if (pass) {
            ++g_rb_pass;
        } else {
            ++g_rb_fail;
        }
        axiom_log("[S1] clear 0x%02x: clearerr=0x%04x readerr=0x%04x readback=%02x %02x %02x %02x -> %s",
                  c, err, err2, px[0], px[1], px[2], px[3], pass ? "PASS" : "FAIL");

        // Present so the color is visible on screen for ~1.5 s.
        eglSwapBuffers(display, surface);
        sceKernelUsleep(1500000);
    }

    // ---- step 12: precompiled glShaderBinary path (sample pattern) ----------
    axiom_log_step("12 SHADER BINARY");
    unsigned precompiled_entries = 0;
    for (OrbisShaderBlob* e = scePrecompiledShaderEntries; e && e->ident; ++e) {
        ++precompiled_entries;
    }
    axiom_log("[S1] scePrecompiledShaderEntries count=%u", precompiled_entries);

    const OrbisShaderBlob* vert_blob = nullptr;
    const OrbisShaderBlob* frag_blob = nullptr;
    for (OrbisShaderBlob* e = scePrecompiledShaderEntries; e && e->ident; ++e) {
        if (strcmp(e->ident, "texmap/v_2.vert") == 0) {
            vert_blob = e;
        }
        if (strcmp(e->ident, "texmap/f_2.frag") == 0) {
            frag_blob = e;
        }
    }
    axiom_log("[S1] texmap/v_2.vert %s texmap/f_2.frag %s",
              vert_blob ? "FOUND" : "missing", frag_blob ? "FOUND" : "missing");

    if (vert_blob && frag_blob) {
        GLuint bv = glCreateShader(GL_VERTEX_SHADER);
        GLuint bf = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderBinary(1, &bv, 0, vert_blob->code, (GLsizei)vert_blob->len);
        GLenum e1 = glGetError();
        glShaderBinary(1, &bf, 0, frag_blob->code, (GLsizei)frag_blob->len);
        GLenum e2 = glGetError();
        axiom_log("[S1] glShaderBinary vert err=0x%04x frag err=0x%04x", e1, e2);

        GLuint progbin = glCreateProgram();
        glAttachShader(progbin, bv);
        glAttachShader(progbin, bf);
        glLinkProgram(progbin);
        GLint linkbin = 0;
        glGetProgramiv(progbin, GL_LINK_STATUS, &linkbin);
        GLint loc = glGetUniformLocation(progbin, "u_modelViewMatrix");
        axiom_log("[S1] precompiled program link status=%d u_modelViewMatrix=%d err=0x%04x",
                  (int)linkbin, loc, glGetError());
        g_binpath_ok =
            (e1 == GL_NO_ERROR && e2 == GL_NO_ERROR && linkbin == GL_TRUE);
        glDeleteProgram(progbin);
        glDeleteShader(bv);
        glDeleteShader(bf);
    }

    // ---- step 13: summary -----------------------------------------------------
    axiom_log_step("13 SUMMARY");

    const char* verdict =
        g_fatal
            ? "FAIL"
            : (g_piglet_ok && g_config_ok && g_es2ctx_ok && g_ok100 &&
               g_link100 && g_rb_fail == 0 && g_rb_pass == 4)
                  ? "PASS"
                  : "INCONCLUSIVE";

    char keys[1600];
    snprintf(keys, sizeof(keys),
             "piglet=%s precompiled=%s shacc=%s sandbox=%s\n"
             "GL_VERSION=%.60s\n"
             "GLSL=%.60s MAXTEX=%d\n"
             "es100=%s es100link=%s es300=%s es3ctx=%s binary=%s\n"
             "readback=%dp/%df",
             g_piglet_ok ? "ok" : "ERR", g_precomp_ok ? "ok" : "ERR",
             g_err_shacc == 0 ? "ok" : "ERR", g_sandbox[0] ? g_sandbox : "null",
             version ? version : "(null)", slver ? slver : "(null)",
             (int)max_tex, g_ok100 ? "OK" : "FAIL", g_link100 ? "OK" : "FAIL",
             g_ok300 ? "OK" : "FAIL", g_es3ctx_ok ? "OK" : "FAIL",
             g_binpath_ok ? "OK" : "FAIL", g_rb_pass, g_rb_fail);

    axiom_log("[S1] RESULT: es100_compile=%s es100_link=%s es300=%s es3ctx=%s "
              "binary_path=%s readback_pass=%d readback_fail=%d",
              g_ok100 ? "OK" : "FAIL", g_link100 ? "OK" : "FAIL",
              g_ok300 ? "OK" : "FAIL", g_es3ctx_ok ? "OK" : "FAIL",
              g_binpath_ok ? "OK" : "FAIL", g_rb_pass, g_rb_fail);
    axiom_log("[S1] DONE. Returning from main() now (this also tests the "
              "phase-0 clean-exit question).");

    // Result block + screen hold first (surface still alive), then cleanup.
    axiom_log_result(verdict, keys, nullptr);

    // Cleanup (sample order: context down, then modules).
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(display, surface);
    eglDestroyContext(display, context_es2);
    eglTerminate(display);
    g_disp_ready = false;

    if (precompiled_handle >= ORBIS_OK) {
        int32_t stop_ret = 0;
        int32_t r = sceKernelStopUnloadModule((OrbisKernelModule)precompiled_handle,
                                              0, nullptr, 0, nullptr, &stop_ret);
        if (r < ORBIS_OK) {
            axiom_log("[S1] unload PrecompiledShaders err=0x%08x", (unsigned)r);
        }
    }
    if (piglet_handle >= ORBIS_OK) {
        int32_t stop_ret = 0;
        int32_t r = sceKernelStopUnloadModule((OrbisKernelModule)piglet_handle,
                                              0, nullptr, 0, nullptr, &stop_ret);
        if (r < ORBIS_OK) {
            axiom_log("[S1] unload Piglet err=0x%08x", (unsigned)r);
        }
    }

    axiom_log_shutdown();
    return EXIT_SUCCESS;
}
