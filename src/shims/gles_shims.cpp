// Axiom - Bionic GLES/EGL shims (Phase 2).
//
// The graphics plan is Vulkan through RADV (Phase 3).  In batch 1 these imports
// only need to exist so the loader can bind them; every entry logs its name
// once on first use and returns a failure value.  The EGL surface shim over
// the Vulkan swapchain is the Phase 3 contingency path described in
// PROJECT_SPEC section 9.
#include "internal.h"

namespace axiom {
namespace shim {

namespace {

void gl_stub_log(const char *name)
{
    char key[96];
    snprintf(key, sizeof(key), "gl:%s", name);
    if (detail::log_once(key))
        detail::logf("GLES stub %s called (graphics is Phase 3)", name);
}

// X-macro lists keep every stub's name paired with its exported symbol, so a
// deferred GLES/EGL call identifies the exact function once instead of
// spamming a generic line on every call.
#define AXIOM_GL_VOID_FUNCTIONS(X) \
    X(glBindRenderbuffer) \
    X(glTexParameteri) \
    X(glVertexAttribPointer) \
    X(glDrawArrays) \
    X(glRenderbufferStorage) \
    X(glBindFramebuffer) \
    X(glBufferData) \
    X(glLinkProgram) \
    X(glBlendFuncSeparate) \
    X(glClearDepthf) \
    X(glGetActiveUniform) \
    X(glClearStencil) \
    X(glFramebufferTexture2D) \
    X(glViewport) \
    X(glDeleteProgram) \
    X(glDisableVertexAttribArray) \
    X(glAttachShader) \
    X(glEnableVertexAttribArray) \
    X(glShaderSource) \
    X(glCopyTexSubImage2D) \
    X(glBindTexture) \
    X(glUniform1i) \
    X(glCompressedTexImage2D) \
    X(glEnable) \
    X(glBindBuffer) \
    X(glColorMask) \
    X(glGenerateMipmap) \
    X(glBufferSubData) \
    X(glCompileShader) \
    X(glScissor) \
    X(glTexImage2D) \
    X(glDeleteFramebuffers) \
    X(glBindAttribLocation) \
    X(glTexParameterfv) \
    X(glActiveTexture) \
    X(glTexSubImage2D) \
    X(glDeleteTextures) \
    X(glReleaseShaderCompiler) \
    X(glBlendFunc) \
    X(glDepthFunc) \
    X(glDrawElements) \
    X(glReadPixels) \
    X(glDeleteShader) \
    X(glCompressedTexSubImage2D) \
    X(glDepthMask) \
    X(glDeleteBuffers) \
    X(glDisable) \
    X(glPixelStorei) \
    X(glStencilFunc) \
    X(glUseProgram) \
    X(glDeleteRenderbuffers) \
    X(glStencilMask) \
    X(glPolygonOffset) \
    X(glClearColor) \
    X(glTexParameterf) \
    X(glClear) \
    X(glCullFace) \
    X(glFramebufferRenderbuffer) \
    X(glStencilOp)

#define AXIOM_GL_GEN_FUNCTIONS(X) \
    X(glGenFramebuffers) \
    X(glGenRenderbuffers) \
    X(glGenBuffers) \
    X(glGenTextures)

#define AXIOM_EGL_NULL_FUNCTIONS(X) \
    X(eglCreateContext) \
    X(eglGetProcAddress) \
    X(eglCreateWindowSurface) \
    X(eglGetDisplay) \
    X(eglGetCurrentContext) \
    X(eglCreatePbufferSurface)

#define AXIOM_EGL_FALSE_FUNCTIONS(X) \
    X(eglDestroyContext) \
    X(eglSwapBuffers) \
    X(eglDestroySurface) \
    X(eglChooseConfig) \
    X(eglQuerySurface) \
    X(eglMakeCurrent) \
    X(eglTerminate) \
    X(eglInitialize) \
    X(eglSwapInterval) \
    X(eglGetConfigAttrib)

#define DEFINE_GL_VOID(n) \
    void axiom_gl_void_##n() { gl_stub_log(#n); }
AXIOM_GL_VOID_FUNCTIONS(DEFINE_GL_VOID)
#undef DEFINE_GL_VOID

#define DEFINE_GL_GEN(n) \
    void axiom_gl_gen_##n(unsigned *out) \
    { \
        gl_stub_log(#n); \
        if (out) *out = 0; \
    }
AXIOM_GL_GEN_FUNCTIONS(DEFINE_GL_GEN)
#undef DEFINE_GL_GEN

#define DEFINE_EGL_NULL(n) \
    void *axiom_egl_null_##n() \
    { \
        gl_stub_log(#n); \
        return nullptr; \
    }
AXIOM_EGL_NULL_FUNCTIONS(DEFINE_EGL_NULL)
#undef DEFINE_EGL_NULL

#define DEFINE_EGL_FALSE(n) \
    int axiom_egl_false_##n() \
    { \
        gl_stub_log(#n); \
        return 0; \
    }
AXIOM_EGL_FALSE_FUNCTIONS(DEFINE_EGL_FALSE)
#undef DEFINE_EGL_FALSE

const char *axiom_gl_get_string(unsigned)
{
    return "OpenGL ES 3.0 Axiom (stub)";
}
int axiom_gl_get_error() { return 0; }
int axiom_gl_check_fb() { return 0; }
unsigned axiom_gl_create_shader(unsigned) { return 0; }
unsigned axiom_gl_create_program() { return 0; }
int axiom_gl_get_uniform_location(unsigned, const char *) { return -1; }

void axiom_gl_get_iv(unsigned, int *out) { if (out) *out = 0; }
void axiom_gl_get_shader_iv(unsigned, unsigned, int *out) { if (out) *out = 0; }
void axiom_gl_get_program_iv(unsigned, unsigned, int *out) { if (out) *out = 0; }
void axiom_gl_get_info_log(unsigned, int len, int *written, char *log)
{
    if (written) *written = 0;
    if (log && len > 0) log[0] = '\0';
}

int axiom_egl_success() { return 0x3000; }

#define GL_VOID(n) AXIOM_SHIM(#n, axiom_gl_void_##n),
#define GL_GEN(n) AXIOM_SHIM(#n, axiom_gl_gen_##n),
#define EGL_NULL(n) AXIOM_SHIM(#n, axiom_egl_null_##n),
#define EGL_FALSE(n) AXIOM_SHIM(#n, axiom_egl_false_##n),

const Symbol kGlesSymbols[] = {
    AXIOM_GL_VOID_FUNCTIONS(GL_VOID)

    AXIOM_GL_GEN_FUNCTIONS(GL_GEN)

    AXIOM_SHIM("glGetString", axiom_gl_get_string),
    AXIOM_SHIM("glGetError", axiom_gl_get_error),
    AXIOM_SHIM("glCheckFramebufferStatus", axiom_gl_check_fb),
    AXIOM_SHIM("glCreateShader", axiom_gl_create_shader),
    AXIOM_SHIM("glCreateProgram", axiom_gl_create_program),
    AXIOM_SHIM("glGetUniformLocation", axiom_gl_get_uniform_location),
    AXIOM_SHIM("glGetIntegerv", axiom_gl_get_iv),
    AXIOM_SHIM("glGetShaderiv", axiom_gl_get_shader_iv),
    AXIOM_SHIM("glGetProgramiv", axiom_gl_get_program_iv),
    AXIOM_SHIM("glGetProgramInfoLog", axiom_gl_get_info_log),
    AXIOM_SHIM("glGetShaderInfoLog", axiom_gl_get_info_log),

    AXIOM_EGL_NULL_FUNCTIONS(EGL_NULL)
    AXIOM_EGL_FALSE_FUNCTIONS(EGL_FALSE)
    AXIOM_SHIM("eglGetError", axiom_egl_success),
};

#undef GL_VOID
#undef GL_GEN
#undef EGL_NULL
#undef EGL_FALSE

}  // namespace

const Symbol *gles_symbols() { return kGlesSymbols; }
size_t gles_symbol_count()
{
    return sizeof(kGlesSymbols) / sizeof(kGlesSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
