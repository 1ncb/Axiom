// Axiom - Bionic stdio shims (Phase 2).
//
// Bionic's FILE is an opaque object and stdin/stdout/stderr are macros over
// the __sF array, so a guest FILE* is not a host FILE*.  Every entry point
// that takes a FILE* goes through detail::file_to_host(); the three standard
// streams are recognised by their offset inside __sF (Bionic FILE is 152
// bytes on LP64, verified by tools/gen_abi.py).
#include "internal.h"

#include <stdarg.h>
#include <wchar.h>
#include <stdlib.h>

namespace axiom {
namespace shim {

namespace detail {
unsigned char g_sF[bionic::kFileSize * bionic::kFileCount] = {};
}  // namespace detail

namespace {

FILE *axiom_stdin = stdin;
FILE *axiom_stdout = stdout;
FILE *axiom_stderr = stderr;

int axiom_fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(detail::file_to_host(f), fmt, ap);
    va_end(ap);
    if (r < 0) detail::capture_errno();
    return r;
}

int axiom_vfprintf(FILE *f, const char *fmt, va_list ap)
{
    int r = vfprintf(detail::file_to_host(f), fmt, ap);
    if (r < 0) detail::capture_errno();
    return r;
}

size_t axiom_fwrite(const void *p, size_t sz, size_t n, FILE *f)
{
    size_t r = fwrite(p, sz, n, detail::file_to_host(f));
    if (r != n) detail::capture_errno();
    return r;
}

size_t axiom_fread(void *p, size_t sz, size_t n, FILE *f)
{
    size_t r = fread(p, sz, n, detail::file_to_host(f));
    if (r != n) detail::capture_errno();
    return r;
}

int axiom_fputc(int c, FILE *f)
{
    int r = fputc(c, detail::file_to_host(f));
    if (r == EOF) detail::capture_errno();
    return r;
}

int axiom_fgetc(FILE *f)
{
    int r = fgetc(detail::file_to_host(f));
    if (r == EOF) detail::capture_errno();
    return r;
}

int axiom_getc(FILE *f) { return axiom_fgetc(f); }

int axiom_ungetc(int c, FILE *f) { return ungetc(c, detail::file_to_host(f)); }

char *axiom_fgets(char *s, int n, FILE *f)
{
    char *r = fgets(s, n, detail::file_to_host(f));
    if (!r) detail::capture_errno();
    return r;
}

int axiom_fflush(FILE *f)
{
    int r = fflush(detail::file_to_host(f));
    if (r != 0) detail::capture_errno();
    return r;
}

int axiom_feof(FILE *f) { return feof(detail::file_to_host(f)); }
int axiom_ferror(FILE *f) { return ferror(detail::file_to_host(f)); }
void axiom_clearerr(FILE *f) { clearerr(detail::file_to_host(f)); }

int axiom_fileno(FILE *f)
{
    int r = fileno(detail::file_to_host(f));
    if (r < 0) detail::capture_errno();
    return r;
}

int axiom_fseek(FILE *f, long off, int whence)
{
    int r = fseek(detail::file_to_host(f), off, whence);
    if (r != 0) detail::capture_errno();
    return r;
}

long axiom_ftell(FILE *f)
{
    long r = ftell(detail::file_to_host(f));
    if (r < 0) detail::capture_errno();
    return r;
}

int axiom_fseeko(FILE *f, off_t off, int whence)
{
    int r = fseeko(detail::file_to_host(f), off, whence);
    if (r != 0) detail::capture_errno();
    return r;
}

off_t axiom_ftello(FILE *f)
{
    off_t r = ftello(detail::file_to_host(f));
    if (r < 0) detail::capture_errno();
    return r;
}

int axiom_setvbuf(FILE *f, char *buf, int mode, size_t size)
{
    return setvbuf(detail::file_to_host(f), buf, mode, size);
}

FILE *axiom_fdopen(int fd, const char *mode)
{
    FILE *r = fdopen(fd, mode);
    if (!r) detail::capture_errno();
    return r;
}

FILE *axiom_fopen(const char *path, const char *mode)
{
    char resolved[detail::kPathMax];
    if (!detail::resolve_path(path, resolved, sizeof(resolved))) return nullptr;
    FILE *f = fopen(resolved, mode);
    if (!f) detail::capture_errno();
    return f;
}

int axiom_fclose(FILE *f)
{
    int r = fclose(detail::file_to_host(f));
    if (r != 0) detail::capture_errno();
    return r;
}

int axiom_fputs(const char *s, FILE *f)
{
    int r = fputs(s, detail::file_to_host(f));
    if (r == EOF) detail::capture_errno();
    return r;
}

int axiom_fscanf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfscanf(detail::file_to_host(f), fmt, ap);
    va_end(ap);
    if (r < 0) detail::capture_errno();
    return r;
}

int axiom_vasprintf(char **out, const char *fmt, va_list ap)
{
    va_list aq;
    va_copy(aq, ap);
    int n = vsnprintf(nullptr, 0, fmt, aq);
    va_end(aq);
    if (n < 0) {
        detail::capture_errno();
        return n;
    }
    char *buf = (char *)malloc((size_t)n + 1);
    if (!buf) {
        detail::capture_errno();
        return -1;
    }
    int r = vsnprintf(buf, (size_t)n + 1, fmt, ap);
    *out = buf;
    return r;
}

int axiom_fputwc(wchar_t c, FILE *f) { return fputwc(c, detail::file_to_host(f)); }
wint_t axiom_getwc(FILE *f) { return getwc(detail::file_to_host(f)); }
wint_t axiom_ungetwc(wint_t c, FILE *f) { return ungetwc(c, detail::file_to_host(f)); }

size_t axiom_fread_chk(void *p, size_t plen, size_t sz, size_t n, FILE *f)
{
    if (sz && n > plen / sz) {
        detail::logf("__fread_chk: %zu*%zu overflows %zu", sz, n, plen);
        abort();
    }
    return axiom_fread(p, sz, n, f);
}

size_t axiom_fwrite_chk(const void *p, size_t plen, size_t sz, size_t n, FILE *f)
{
    if (sz && n > plen / sz) {
        detail::logf("__fwrite_chk: %zu*%zu overflows %zu", sz, n, plen);
        abort();
    }
    return axiom_fwrite(p, sz, n, f);
}

int axiom_vsnprintf_chk(char *dst, size_t maxlen, int flags, size_t dstlen,
                        const char *fmt, va_list ap)
{
    (void)flags;
    if (maxlen > dstlen) {
        detail::logf("__vsnprintf_chk: maxlen %zu > buffer %zu", maxlen, dstlen);
        abort();
    }
    return vsnprintf(dst, maxlen, fmt, ap);
}

int axiom_vsprintf_chk(char *dst, int flags, size_t dstlen, const char *fmt,
                       va_list ap)
{
    (void)flags;
    return vsnprintf(dst, dstlen, fmt, ap);
}

const Symbol kStdioSymbols[] = {
    {"__sF", reinterpret_cast<void *>(detail::g_sF)},
    {"stdin", reinterpret_cast<void *>(&axiom_stdin)},
    {"stdout", reinterpret_cast<void *>(&axiom_stdout)},
    {"stderr", reinterpret_cast<void *>(&axiom_stderr)},

    AXIOM_SHIM("fprintf", axiom_fprintf),
    AXIOM_SHIM("vfprintf", axiom_vfprintf),
    AXIOM_SHIM("fwrite", axiom_fwrite),
    AXIOM_SHIM("fread", axiom_fread),
    AXIOM_SHIM("fputc", axiom_fputc),
    AXIOM_SHIM("fgetc", axiom_fgetc),
    AXIOM_SHIM("getc", axiom_getc),
    AXIOM_SHIM("ungetc", axiom_ungetc),
    AXIOM_SHIM("fgets", axiom_fgets),
    AXIOM_SHIM("fflush", axiom_fflush),
    AXIOM_SHIM("feof", axiom_feof),
    AXIOM_SHIM("ferror", axiom_ferror),
    AXIOM_SHIM("clearerr", axiom_clearerr),
    AXIOM_SHIM("fileno", axiom_fileno),
    AXIOM_SHIM("fseek", axiom_fseek),
    AXIOM_SHIM("ftell", axiom_ftell),
    AXIOM_SHIM("fseeko", axiom_fseeko),
    AXIOM_SHIM("ftello", axiom_ftello),
    AXIOM_SHIM("setvbuf", axiom_setvbuf),
    AXIOM_SHIM("fdopen", axiom_fdopen),
    AXIOM_SHIM("fopen", axiom_fopen),
    AXIOM_SHIM("fclose", axiom_fclose),
    AXIOM_SHIM("fputs", axiom_fputs),
    AXIOM_SHIM("printf", printf),
    AXIOM_SHIM("snprintf", snprintf),
    AXIOM_SHIM("vsnprintf", vsnprintf),
    AXIOM_SHIM("fscanf", axiom_fscanf),
    AXIOM_SHIM("sscanf", sscanf),
    AXIOM_SHIM("vsscanf", vsscanf),
    AXIOM_SHIM("puts", puts),
    AXIOM_SHIM("vasprintf", axiom_vasprintf),
    AXIOM_SHIM("fputwc", axiom_fputwc),
    AXIOM_SHIM("getwc", axiom_getwc),
    AXIOM_SHIM("ungetwc", axiom_ungetwc),

    AXIOM_SHIM("__fread_chk", axiom_fread_chk),
    AXIOM_SHIM("__fwrite_chk", axiom_fwrite_chk),
    AXIOM_SHIM("__vsnprintf_chk", axiom_vsnprintf_chk),
    AXIOM_SHIM("__vsprintf_chk", axiom_vsprintf_chk),
};

}  // namespace

const Symbol *stdio_symbols() { return kStdioSymbols; }
size_t stdio_symbol_count()
{
    return sizeof(kStdioSymbols) / sizeof(kStdioSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
