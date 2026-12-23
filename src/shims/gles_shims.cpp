// Axiom - Bionic GLES/EGL shims (Phase 2).
//
// The graphics plan is Vulkan through RADV (Phase 3).  In batch 1 these imports
// only need to exist so the loader can bind them; every entry logs once and
// returns a failure value.  The EGL surface shim over the Vulkan swapchain is
// the Phase 3 contingency path described in PROJECT_SPEC section 9.
#include "internal.h"

#include <string.h>

namespace axiom {
namespace shim {

namespace {

unsigned g_gl_stub_logs = 0;

void axiom_gl_void_stub()
{
    if (g_gl_stub_logs++ < 8) detail::logf("GLES stub called (graphics is Phase 3)");
}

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
void axiom_gl_gen(unsigned *out) { if (out) *out = 0; }
void axiom_gl_get_info_log(unsigned, int len, int *written, char *log)
{
    if (written) *written = 0;
    if (log && len > 0) log[0] = '\0';
}

void *axiom_egl_null() { return nullptr; }
int axiom_egl_false() { return 0; }
int axiom_egl_success() { return 0x3000; }

#define GL_VOID(n) AXIOM_SHIM(#n, axiom_gl_void_stub),
#define GL_GEN(n) AXIOM_SHIM(#n, axiom_gl_gen),

const Symbol kGlesSymbols[] = {
    GL_VOID(glBindRenderbuffer)
    GL_VOID(glTexParameteri)
    GL_VOID(glVertexAttribPointer)
    GL_VOID(glDrawArrays)
    GL_VOID(glRenderbufferStorage)
    GL_VOID(glBindFramebuffer)
    GL_VOID(glBufferData)
    GL_VOID(glLinkProgram)
    GL_VOID(glBlendFuncSeparate)
    GL_VOID(glClearDepthf)
    GL_VOID(glGetActiveUniform)
    GL_VOID(glClearStencil)
    GL_VOID(glFramebufferTexture2D)
    GL_VOID(glViewport)
    GL_VOID(glDeleteProgram)
    GL_VOID(glDisableVertexAttribArray)
    GL_VOID(glAttachShader)
    GL_VOID(glEnableVertexAttribArray)
    GL_VOID(glShaderSource)
    GL_VOID(glCopyTexSubImage2D)
    GL_VOID(glBindTexture)
    GL_VOID(glUniform1i)
    GL_VOID(glCompressedTexImage2D)
    GL_VOID(glEnable)
    GL_VOID(glBindBuffer)
    GL_VOID(glColorMask)
    GL_VOID(glGenerateMipmap)
    GL_VOID(glBufferSubData)
    GL_VOID(glCompileShader)
    GL_VOID(glScissor)
    GL_VOID(glTexImage2D)
    GL_VOID(glDeleteFramebuffers)
    GL_VOID(glBindAttribLocation)
    GL_VOID(glTexParameterfv)
    GL_VOID(glActiveTexture)
    GL_VOID(glTexSubImage2D)
    GL_VOID(glDeleteTextures)
    GL_VOID(glReleaseShaderCompiler)
    GL_VOID(glBlendFunc)
    GL_VOID(glDepthFunc)
    GL_VOID(glDrawElements)
    GL_VOID(glReadPixels)
    GL_VOID(glDeleteShader)
    GL_VOID(glCompressedTexSubImage2D)
    GL_VOID(glDepthMask)
    GL_VOID(glDeleteBuffers)
    GL_VOID(glDisable)
    GL_VOID(glPixelStorei)
    GL_VOID(glStencilFunc)
    GL_VOID(glUseProgram)
    GL_VOID(glDeleteRenderbuffers)
    GL_VOID(glStencilMask)
    GL_VOID(glPolygonOffset)
    GL_VOID(glClearColor)
    GL_VOID(glTexParameterf)
    GL_VOID(glClear)
    GL_VOID(glCullFace)
    GL_VOID(glFramebufferRenderbuffer)
    GL_VOID(glStencilOp)

    GL_GEN(glGenFramebuffers)
    GL_GEN(glGenRenderbuffers)
    GL_GEN(glGenBuffers)
    GL_GEN(glGenTextures)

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

    AXIOM_SHIM("eglCreateContext", axiom_egl_null),
    AXIOM_SHIM("eglGetProcAddress", axiom_egl_null),
    AXIOM_SHIM("eglCreateWindowSurface", axiom_egl_null),
    AXIOM_SHIM("eglGetDisplay", axiom_egl_null),
    AXIOM_SHIM("eglGetCurrentContext", axiom_egl_null),
    AXIOM_SHIM("eglCreatePbufferSurface", axiom_egl_null),
    AXIOM_SHIM("eglDestroyContext", axiom_egl_false),
    AXIOM_SHIM("eglSwapBuffers", axiom_egl_false),
    AXIOM_SHIM("eglDestroySurface", axiom_egl_false),
    AXIOM_SHIM("eglChooseConfig", axiom_egl_false),
    AXIOM_SHIM("eglQuerySurface", axiom_egl_false),
    AXIOM_SHIM("eglMakeCurrent", axiom_egl_false),
    AXIOM_SHIM("eglTerminate", axiom_egl_false),
    AXIOM_SHIM("eglInitialize", axiom_egl_false),
    AXIOM_SHIM("eglSwapInterval", axiom_egl_false),
    AXIOM_SHIM("eglGetConfigAttrib", axiom_egl_false),
    AXIOM_SHIM("eglGetError", axiom_egl_success),
};

#undef GL_VOID
#undef GL_GEN

}  // namespace

const Symbol *gles_symbols() { return kGlesSymbols; }
size_t gles_symbol_count()
{
    return sizeof(kGlesSymbols) / sizeof(kGlesSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
