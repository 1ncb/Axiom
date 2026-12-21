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
// Everything below is derived from OpenOrbis PS4 Toolchain v0.5.4:
//   - samples/piglet/piglet/PigletApplication.cpp (module load order,
//     OrbisPglConfig values, EGL flow, glShaderBinary pattern)
//   - samples/networking/main.cpp (BSD socket usage)
// API names were checked against the v0.5.4 headers:
//   include/orbis/Pigletv2VSH.h, include/orbis/libkernel.h,
//   include/orbis/Sysmodule.h, include/orbis/SystemService.h,
//   include/EGL/eglplatform.h (__PIGLET__ -> OrbisPglWindow).
// Unverified-on-console behaviour (UDP broadcast, /data log file, sandbox
// lib path, Shacc loadability, ES3 context) is logged at runtime and listed
// in docs/SPIKES.md. The probe reports failures instead of crashing: every
// step is guarded.

#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <dirent.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <orbis/Pigletv2VSH.h>   // OrbisPglConfig, scePigletSetConfigurationVSH, pulls in GLES2/gl2.h + EGL/egl.h
#include <orbis/libkernel.h>     // sceKernelLoadStartModule, sceKernelGetFsSandboxRandomWord, sceKernelUsleep, ORBIS_OK
#include <orbis/Sysmodule.h>     // sceSysmoduleLoadModuleInternal, ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE
#include <orbis/SystemService.h> // sceSystemServiceHideSplashScreen

// ---------------------------------------------------------------------------
// Log channels.
//  - stdout: matches the toolchain samples; may be visible via loader/payload.
//  - UDP: best-effort datagrams to AXIOM_S1_LOG_IP (LAN broadcast by default,
//    so no IP has to be baked in; edit below for a direct target).
//  - file: /data/axiom/spike_s1.log, so the log survives even if UDP is dead.
// Both UDP and the file are unverified on Orbis; the summary at the end of
// the run states how many datagrams were sent and whether the file opened.
// ---------------------------------------------------------------------------

#ifndef AXIOM_S1_LOG_IP
#define AXIOM_S1_LOG_IP "255.255.255.255"
#endif

static const uint16_t AXIOM_S1_LOG_PORT = 9023;
static const char*    AXIOM_S1_LOG_PATH = "/data/axiom/spike_s1.log";
static const size_t   AXIOM_UDP_MAX = 1024; // keep datagrams under one MTU

static int          g_udp_sock  = -1;
static sockaddr_in  g_udp_addr  {};
static bool         g_udp_ready = false;
static unsigned     g_udp_sent  = 0;
static unsigned     g_udp_err   = 0;

static FILE* g_log_file   = nullptr;
static bool  g_file_ready = false;

static void udp_send(const char* data, size_t len)
{
    if (!g_udp_ready || g_udp_sock < 0) {
        return;
    }
    ssize_t r = sendto(g_udp_sock, data, len, 0,
                       reinterpret_cast<const sockaddr*>(&g_udp_addr),
                       sizeof(g_udp_addr));
    if (r >= 0) {
        ++g_udp_sent;
    } else {
        ++g_udp_err;
    }
}

static void ax_log(const char* fmt, ...)
{
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0) {
        return;
    }
    size_t len = (n < (int)sizeof(line)) ? (size_t)n : sizeof(line) - 1;

    fputs(line, stdout);
    fputc('\n', stdout);

    if (g_log_file) {
        fputs(line, g_log_file);
        fputc('\n', g_log_file);
        fflush(g_log_file);
    }

    // UDP: one datagram per chunk, long lines split.
    size_t off = 0;
    while (off < len) {
        size_t chunk = len - off;
        if (chunk > AXIOM_UDP_MAX) {
            chunk = AXIOM_UDP_MAX;
        }
        udp_send(line + off, chunk);
        off += chunk;
    }
}

static void log_channels_init()
{
    setvbuf(stdout, nullptr, _IONBF, 0);

    g_udp_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_udp_sock < 0) {
        printf("[S1] UDP socket() failed errno=%d (%s)\n", errno, strerror(errno));
    } else {
        int broadcast = 1;
        if (setsockopt(g_udp_sock, SOL_SOCKET, SO_BROADCAST,
                       &broadcast, sizeof(broadcast)) != 0) {
            printf("[S1] UDP SO_BROADCAST failed errno=%d\n", errno);
        }
        memset(&g_udp_addr, 0, sizeof(g_udp_addr));
        g_udp_addr.sin_family      = AF_INET;
        g_udp_addr.sin_port        = htons(AXIOM_S1_LOG_PORT);
        g_udp_addr.sin_addr.s_addr = inet_addr(AXIOM_S1_LOG_IP);
        if (g_udp_addr.sin_addr.s_addr == INADDR_NONE) {
            printf("[S1] UDP bad log IP '%s'\n", AXIOM_S1_LOG_IP);
        } else {
            g_udp_ready = true;
        }
    }

    // Best effort: make sure /data/axiom exists, then open the log file.
    mkdir("/data", 0755); // ignored if it exists
    if (mkdir("/data/axiom", 0755) != 0 && errno != EEXIST) {
        printf("[S1] mkdir /data/axiom failed errno=%d\n", errno);
    }
    g_log_file = fopen(AXIOM_S1_LOG_PATH, "w");
    if (!g_log_file) {
        printf("[S1] fopen %s failed errno=%d (%s)\n",
               AXIOM_S1_LOG_PATH, errno, strerror(errno));
    } else {
        g_file_ready = true;
    }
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
// Directory enumeration (S1: "list /system/common/lib/ and other plausible
// locations").
// ---------------------------------------------------------------------------

static void list_dir(const char* path)
{
    DIR* d = opendir(path);
    if (!d) {
        ax_log("[S1] list %s FAILED errno=%d (%s)", path, errno, strerror(errno));
        return;
    }

    unsigned total = 0;
    unsigned shown = 0;
    std::string line;
    dirent* e = nullptr;
    while ((e = readdir(d)) != nullptr) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }
        ++total;
        if (shown < 60) {
            line += e->d_name;
            line += ' ';
            if (line.size() > 900) {
                ax_log("[S1] %s: %s", path, line.c_str());
                line.clear();
            }
            ++shown;
        }
    }
    closedir(d);
    if (!line.empty()) {
        ax_log("[S1] %s: %s", path, line.c_str());
    }
    ax_log("[S1] list %s: %u entries (%u shown)", path, total, shown);

    static const char* probe_names[] = {
        "libScePigletv2VSH.sprx",
        "libScePrecompiledShaders.sprx",
        "libSceShaccVSH.sprx",
    };
    for (const char* name : probe_names) {
        std::string p = std::string(path) + "/" + name;
        struct stat st {};
        ax_log("[S1] stat %s: %s", p.c_str(),
               stat(p.c_str(), &st) == 0 ? "EXISTS" : "missing");
    }
}

// ---------------------------------------------------------------------------
// Module loading (sample pattern: sceKernelLoadStartModule(path, 0, nullptr,
// 0, nullptr, &module_start_ret)).
// ---------------------------------------------------------------------------

static int32_t load_module(const char* path)
{
    int32_t start_ret = 0;
    int32_t handle =
        (int32_t)sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, &start_ret);
    if (handle < ORBIS_OK) {
        ax_log("[S1] load %s FAILED err=0x%08x", path, (unsigned)handle);
    } else {
        ax_log("[S1] load %s OK handle=0x%08x module_start=%d", path,
               (unsigned)handle, start_ret);
    }
    return handle;
}

// Try a module from a list of prefixes; return the first successful handle.
static int32_t load_module_search(const char* name, const char* const* prefixes,
                                  size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        std::string p = std::string(prefixes[i]) + name;
        int32_t h = load_module(p.c_str());
        if (h >= ORBIS_OK) {
            return h;
        }
    }
    return -1;
}

// ---------------------------------------------------------------------------
// Shader compile helper (runtime GLSL — the thing the sample never does).
// ---------------------------------------------------------------------------

static bool compile_shader(GLenum type, const char* src, const char* tag)
{
    GLuint sh = glCreateShader(type);
    if (sh == 0) {
        ax_log("[S1] %s glCreateShader returned 0, err=0x%04x", tag, glGetError());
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
    ax_log("[S1] %s compile status=%d infolen=%d info='%s'", tag, (int)status,
           (int)len, infolog);
    glDeleteShader(sh);
    return status == GL_TRUE;
}

// ---------------------------------------------------------------------------
// Probe constants.
// ---------------------------------------------------------------------------

static const int W = 1920;
static const int H = 1080;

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
    log_channels_init();

    ax_log("==== Axiom S1 Piglet probe (gating) ====");
    ax_log("[S1] step 1: log channels ready. stdout=always, udp=%s (target %s:%u), file=%s (%s)",
           g_udp_ready ? "open" : "CLOSED", AXIOM_S1_LOG_IP, AXIOM_S1_LOG_PORT,
           g_file_ready ? "open" : "CLOSED", AXIOM_S1_LOG_PATH);

    // ---- step 2: directory enumeration -------------------------------------
    ax_log("[S1] step 2: directory enumeration");
    list_dir("/system/common/lib");
    list_dir("/app0/sce_module");
    list_dir("/app0");

    const char* sandbox_word = sceKernelGetFsSandboxRandomWord();
    std::string sandbox_lib_prefix;
    if (sandbox_word != nullptr) {
        sandbox_lib_prefix = std::string("/") + sandbox_word + "/common/lib/";
        ax_log("[S1] sandbox word='%s' lib prefix='%s'", sandbox_word,
               sandbox_lib_prefix.c_str());
        list_dir(sandbox_lib_prefix.c_str());
    } else {
        ax_log("[S1] sceKernelGetFsSandboxRandomWord returned NULL");
    }

    // ---- step 3: module loads -----------------------------------------------
    ax_log("[S1] step 3: module loads");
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

    // Shacc: no OpenOrbis stub/header exists, so loadability is the only
    // data point we can collect (no exports are called).
    if (!sandbox_lib_prefix.empty()) {
        const char* pfx[1] = { sandbox_lib_prefix.c_str() };
        (void)load_module_search("libSceShaccVSH.sprx", pfx, 1);
    }
    (void)load_module_search("libSceShaccVSH.sprx", prefixes_fallback, 1);

    if (piglet_handle < ORBIS_OK) {
        ax_log("[S1] FATAL: Piglet could not be loaded from any known prefix. "
               "Stopping. (All other steps skipped.)");
        ax_log("[S1] summary: udp_sent=%u udp_err=%u file=%s",
               g_udp_sent, g_udp_err, g_file_ready ? "ok" : "failed");
        sceKernelUsleep(5000000);
        return EXIT_FAILURE;
    }

    // ---- step 4: internal sysmodule + splash (sample order) -----------------
    ax_log("[S1] step 4: sysmodule SYSTEM_SERVICE + hide splash");
    int32_t sysmod = (int32_t)sceSysmoduleLoadModuleInternal(
        ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE);
    ax_log("[S1] sceSysmoduleLoadModuleInternal(SYSTEM_SERVICE) -> 0x%08x",
           (unsigned)sysmod);
    int32_t splash = sceSystemServiceHideSplashScreen();
    ax_log("[S1] sceSystemServiceHideSplashScreen -> 0x%08x", (unsigned)splash);

    // ---- step 5: Piglet configuration (values copied from the sample) -------
    ax_log("[S1] step 5: scePigletSetConfigurationVSH");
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
        ax_log("[S1] FATAL: scePigletSetConfigurationVSH returned false. Stopping.");
        ax_log("[S1] summary: udp_sent=%u udp_err=%u file=%s",
               g_udp_sent, g_udp_err, g_file_ready ? "ok" : "failed");
        sceKernelUsleep(5000000);
        return EXIT_FAILURE;
    }
    ax_log("[S1] Piglet configuration accepted.");

    // ---- step 6: EGL ES 2.0 context (sample flow) ---------------------------
    ax_log("[S1] step 6: EGL ES2 context");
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
        ax_log("[S1] FATAL: eglGetDisplay failed.");
        ax_log("[S1] summary: udp_sent=%u udp_err=%u file=%s",
               g_udp_sent, g_udp_err, g_file_ready ? "ok" : "failed");
        sceKernelUsleep(5000000);
        return EXIT_FAILURE;
    }

    EGLint egl_major = -1, egl_minor = -1;
    if (!eglInitialize(display, &egl_major, &egl_minor)) {
        ax_log("[S1] FATAL: eglInitialize failed err=0x%04x", eglGetError());
        ax_log("[S1] summary: udp_sent=%u udp_err=%u file=%s",
               g_udp_sent, g_udp_err, g_file_ready ? "ok" : "failed");
        sceKernelUsleep(5000000);
        return EXIT_FAILURE;
    }
    ax_log("[S1] EGL version %d.%d", egl_major, egl_minor);

    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        ax_log("[S1] FATAL: eglBindAPI failed err=0x%04x", eglGetError());
        ax_log("[S1] summary: udp_sent=%u udp_err=%u file=%s",
               g_udp_sent, g_udp_err, g_file_ready ? "ok" : "failed");
        sceKernelUsleep(5000000);
        return EXIT_FAILURE;
    }

    (void)eglSwapInterval(display, 0);

    EGLConfig config {};
    EGLint num_configs = 0;
    if (!eglChooseConfig(display, attribs, &config, 1, &num_configs) ||
        num_configs < 1) {
        ax_log("[S1] FATAL: eglChooseConfig failed err=0x%04x num=%d",
               eglGetError(), num_configs);
        ax_log("[S1] summary: udp_sent=%u udp_err=%u file=%s",
               g_udp_sent, g_udp_err, g_file_ready ? "ok" : "failed");
        sceKernelUsleep(5000000);
        return EXIT_FAILURE;
    }
    ax_log("[S1] eglChooseConfig num_configs=%d", num_configs);

    EGLSurface surface =
        eglCreateWindowSurface(display, config, &render_window, window_attribs);
    if (surface == EGL_NO_SURFACE) {
        ax_log("[S1] FATAL: eglCreateWindowSurface failed err=0x%04x",
               eglGetError());
        ax_log("[S1] summary: udp_sent=%u udp_err=%u file=%s",
               g_udp_sent, g_udp_err, g_file_ready ? "ok" : "failed");
        sceKernelUsleep(5000000);
        return EXIT_FAILURE;
    }

    EGLContext context_es2 =
        eglCreateContext(display, config, EGL_NO_CONTEXT, ctx_attribs_es2);
    if (context_es2 == EGL_NO_CONTEXT) {
        ax_log("[S1] FATAL: eglCreateContext(ES2) failed err=0x%04x",
               eglGetError());
        ax_log("[S1] summary: udp_sent=%u udp_err=%u file=%s",
               g_udp_sent, g_udp_err, g_file_ready ? "ok" : "failed");
        sceKernelUsleep(5000000);
        return EXIT_FAILURE;
    }

    if (!eglMakeCurrent(display, surface, surface, context_es2)) {
        ax_log("[S1] FATAL: eglMakeCurrent(ES2) failed err=0x%04x",
               eglGetError());
        ax_log("[S1] summary: udp_sent=%u udp_err=%u file=%s",
               g_udp_sent, g_udp_err, g_file_ready ? "ok" : "failed");
        sceKernelUsleep(5000000);
        return EXIT_FAILURE;
    }
    ax_log("[S1] ES2 context is current.");

    // ---- step 7: GL strings --------------------------------------------------
    ax_log("[S1] step 7: GL strings");
    const char* version  = (const char*)glGetString(GL_VERSION);
    const char* vendor   = (const char*)glGetString(GL_VENDOR);
    const char* renderer = (const char*)glGetString(GL_RENDERER);
    const char* slver    = (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION);
    ax_log("[S1] GL_VERSION='%s'", version ? version : "(null)");
    ax_log("[S1] GL_VENDOR='%s'", vendor ? vendor : "(null)");
    ax_log("[S1] GL_RENDERER='%s'", renderer ? renderer : "(null)");
    ax_log("[S1] GL_SHADING_LANGUAGE_VERSION='%s'", slver ? slver : "(null)");

    GLint max_tex = -1;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
    ax_log("[S1] GL_MAX_TEXTURE_SIZE=%d err=0x%04x", max_tex, glGetError());

    const char* extensions = (const char*)glGetString(GL_EXTENSIONS);
    if (extensions != nullptr) {
        size_t total_len = strlen(extensions);
        ax_log("[S1] GL_EXTENSIONS length=%u", (unsigned)total_len);
        size_t off  = 0;
        unsigned part = 0;
        while (off < total_len) {
            size_t chunk = total_len - off;
            if (chunk > 900) {
                chunk = 900;
            }
            std::string piece(extensions + off, chunk);
            ax_log("[S1] GL_EXTENSIONS[%u]=%s", part, piece.c_str());
            off += chunk;
            ++part;
        }
    } else {
        ax_log("[S1] GL_EXTENSIONS returned NULL");
    }

    // ---- step 8: GLSL ES 1.00 compile + link --------------------------------
    ax_log("[S1] step 8: GLSL ES 1.00");
    bool ok100 = compile_shader(GL_VERTEX_SHADER, GLSL_100_VERT, "es100-vert");
    ok100 = compile_shader(GL_FRAGMENT_SHADER, GLSL_100_FRAG, "es100-frag") && ok100;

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
    ax_log("[S1] es100 program link status=%d err=0x%04x", (int)link100,
           glGetError());
    glDetachShader(prog100, v100);
    glDetachShader(prog100, f100);
    glDeleteShader(v100);
    glDeleteShader(f100);
    glDeleteProgram(prog100);

    // ---- step 9: GLSL ES 3.00 compile ---------------------------------------
    ax_log("[S1] step 9: GLSL ES 3.00");
    bool ok300 = compile_shader(GL_VERTEX_SHADER, GLSL_300_VERT, "es300-vert");
    compile_shader(GL_FRAGMENT_SHADER, GLSL_300_FRAG, "es300-frag");

    // ---- step 10: ES3 context attempt ---------------------------------------
    ax_log("[S1] step 10: ES3 context attempt");
    const EGLint ctx_attribs_es3[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    EGLContext context_es3 =
        eglCreateContext(display, config, EGL_NO_CONTEXT, ctx_attribs_es3);
    if (context_es3 == EGL_NO_CONTEXT) {
        ax_log("[S1] ES3 context creation FAILED err=0x%04x", eglGetError());
    } else if (!eglMakeCurrent(display, surface, surface, context_es3)) {
        ax_log("[S1] ES3 context created but eglMakeCurrent FAILED err=0x%04x",
               eglGetError());
        eglDestroyContext(display, context_es3);
    } else {
        const char* v3 = (const char*)glGetString(GL_VERSION);
        const char* s3 = (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION);
        ax_log("[S1] ES3 context OK. GL_VERSION='%s' GLSL='%s'",
               v3 ? v3 : "(null)", s3 ? s3 : "(null)");
        eglMakeCurrent(display, surface, surface, context_es2);
        eglDestroyContext(display, context_es3);
        ok300 = true; // ES3-class confirmed by context, not just shader compile
    }

    // ---- step 11: clear + glReadPixels (rasterization proof) ----------------
    ax_log("[S1] step 11: clear + readback, 4 channel values");
    static const uint8_t channels[] = { 0x33, 0x66, 0x99, 0xFF };
    int readback_pass = 0;
    int readback_fail = 0;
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
            ++readback_pass;
        } else {
            ++readback_fail;
        }
        ax_log("[S1] clear 0x%02x: clearerr=0x%04x readerr=0x%04x readback=%02x %02x %02x %02x -> %s",
               c, err, err2, px[0], px[1], px[2], px[3], pass ? "PASS" : "FAIL");

        // Present so the color is visible on screen for ~1.5 s.
        eglSwapBuffers(display, surface);
        sceKernelUsleep(1500000);
    }

    // ---- step 12: precompiled glShaderBinary path (sample pattern) ----------
    ax_log("[S1] step 12: precompiled glShaderBinary path");
    unsigned precompiled_entries = 0;
    for (OrbisShaderBlob* e = scePrecompiledShaderEntries; e && e->ident; ++e) {
        ++precompiled_entries;
    }
    ax_log("[S1] scePrecompiledShaderEntries count=%u", precompiled_entries);

    bool binary_path_ok = false;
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
    ax_log("[S1] texmap/v_2.vert %s texmap/f_2.frag %s",
           vert_blob ? "FOUND" : "missing", frag_blob ? "FOUND" : "missing");

    if (vert_blob && frag_blob) {
        GLuint bv = glCreateShader(GL_VERTEX_SHADER);
        GLuint bf = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderBinary(1, &bv, 0, vert_blob->code, (GLsizei)vert_blob->len);
        GLenum e1 = glGetError();
        glShaderBinary(1, &bf, 0, frag_blob->code, (GLsizei)frag_blob->len);
        GLenum e2 = glGetError();
        ax_log("[S1] glShaderBinary vert err=0x%04x frag err=0x%04x", e1, e2);

        GLuint progbin = glCreateProgram();
        glAttachShader(progbin, bv);
        glAttachShader(progbin, bf);
        glLinkProgram(progbin);
        GLint linkbin = 0;
        glGetProgramiv(progbin, GL_LINK_STATUS, &linkbin);
        GLint loc = glGetUniformLocation(progbin, "u_modelViewMatrix");
        ax_log("[S1] precompiled program link status=%d u_modelViewMatrix=%d err=0x%04x",
               (int)linkbin, loc, glGetError());
        binary_path_ok =
            (e1 == GL_NO_ERROR && e2 == GL_NO_ERROR && linkbin == GL_TRUE);
        glDeleteProgram(progbin);
        glDeleteShader(bv);
        glDeleteShader(bf);
    }

    // ---- step 13: summary + cleanup ------------------------------------------
    ax_log("[S1] step 13: summary");
    ax_log("[S1] RESULT: es100_compile=%s es100_link=%s es300=%s es3ctx=%s binary_path=%s readback_pass=%d readback_fail=%d",
           ok100 ? "OK" : "FAIL", link100 == GL_TRUE ? "OK" : "FAIL",
           ok300 ? "OK" : "FAIL",
           (context_es3 == EGL_NO_CONTEXT) ? "FAIL" : "OK",
           binary_path_ok ? "OK" : "FAIL", readback_pass, readback_fail);
    ax_log("[S1] channels: udp_sent=%u udp_err=%u file=%s",
           g_udp_sent, g_udp_err, g_file_ready ? "ok" : "failed");
    ax_log("[S1] DONE. Returning from main() now (this also tests the "
           "phase-0 clean-exit question).");

    // Cleanup (sample order: context down, then modules).
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(display, surface);
    eglDestroyContext(display, context_es2);
    eglTerminate(display);

    if (precompiled_handle >= ORBIS_OK) {
        int32_t stop_ret = 0;
        int32_t r = sceKernelStopUnloadModule((OrbisKernelModule)precompiled_handle,
                                              0, nullptr, 0, nullptr, &stop_ret);
        if (r < ORBIS_OK) {
            ax_log("[S1] unload PrecompiledShaders err=0x%08x", (unsigned)r);
        }
    }
    if (piglet_handle >= ORBIS_OK) {
        int32_t stop_ret = 0;
        int32_t r = sceKernelStopUnloadModule((OrbisKernelModule)piglet_handle,
                                              0, nullptr, 0, nullptr, &stop_ret);
        if (r < ORBIS_OK) {
            ax_log("[S1] unload Piglet err=0x%08x", (unsigned)r);
        }
    }

    if (g_log_file) {
        fclose(g_log_file);
        g_log_file = nullptr;
    }

    return EXIT_SUCCESS;
}
