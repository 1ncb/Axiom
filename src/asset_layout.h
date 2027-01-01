// Axiom - Roblox APK asset directory layout.
//
// The extracted APK has two sibling folders under <assets>/:
//   <assets>/content/  - main content assets
//   <assets>/android/  - Android platform assets
// libroblox.so's nativeSetAssetPath expects <assets>/content: its internal
// setAssetFolder logs that path, takes its parent (<assets>) and derives the
// sibling <assets>/android folder from it. AAssetManager's root, on the other
// hand, is <assets> itself because guest asset names are "content/..." or
// "android/...".
#ifndef AXIOM_ASSET_LAYOUT_H
#define AXIOM_ASSET_LAYOUT_H

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace axiom {

struct AssetPaths {
    char root[256];
    char content[320];
    char android_dir[320];
};

// Derive all asset paths from the extracted APK assets root. A trailing slash
// on the root is removed so the derived paths have a single separator.
inline void derive_asset_paths(AssetPaths *out, const char *assets_root)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    snprintf(out->root, sizeof(out->root), "%s", assets_root ? assets_root : "");
    size_t n = strlen(out->root);
    while (n > 1 && out->root[n - 1] == '/') out->root[--n] = '\0';
    snprintf(out->content, sizeof(out->content), "%s/content", out->root);
    snprintf(out->android_dir, sizeof(out->android_dir), "%s/android", out->root);
}

inline bool asset_dir_exists(const char *path)
{
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

// Collect required asset folders that are missing. Returns the total number
// missing; up to max_missing paths are stored in missing[]. Never creates
// directories: a missing upload must stay visible as an error.
inline int missing_asset_dirs(const AssetPaths &paths, const char **missing,
                              int max_missing)
{
    const char *required[2] = { paths.content, paths.android_dir };
    int count = 0;
    for (int i = 0; i < 2; ++i) {
        if (asset_dir_exists(required[i])) continue;
        if (missing && count < max_missing) missing[count] = required[i];
        ++count;
    }
    return count;
}

// ---------------------------------------------------------------------------
// TLS CA bundle install.
//
// The APK's Java/Kotlin startup copies assets/ssl/cacert.pem to
// <filesDir>/exe/ssl/cacert.pem (classes.dex Lfi/f -> Lzj/d.c, using
// Context.getFilesDir().resolve("exe/ssl/cacert.pem") with REPLACE_EXISTING).
// Axiom does not run the ART/Java layer, so the native engine would otherwise
// look for a missing file: its PathService code builds
// <nativeSetFilesDirectory>/exe/ssl/cacert.pem, falls back to
// <filesDir>/exe/cacert.pem when the first stat fails, and passes the result
// to CURLOPT_CAINFO.  Reproduce the Java copy here; never skip verification.
// ---------------------------------------------------------------------------
inline void set_ca_error(char *err, size_t err_size, const char *fmt, ...)
{
    if (!err || err_size == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, err_size, fmt, ap);
    va_end(ap);
}

inline void append_ca_error(char *err, size_t err_size, size_t *off,
                             const char *fmt, ...)
{
    if (!err || err_size == 0 || !off || *off >= err_size - 1) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(err + *off, err_size - *off, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    size_t left = err_size - *off;
    *off += (size_t)n < left ? (size_t)n : left - 1;
}

// One concise command to repair source permissions when Axiom itself cannot
// chmod them (for example a uid-0 upload read by the uid-1 P4 process).
inline void format_ca_fix_command(const char *src, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", src ? src : "");
    char *slash = strrchr(dir, '/');
    if (slash) {
        if (slash == dir) slash[1] = '\0';
        else *slash = '\0';
    } else {
        snprintf(dir, sizeof(dir), ".");
    }
    snprintf(out, cap, "chmod 755 %s; chmod 644 %s", dir, src ? src : "");
}

inline bool ca_error_is_permission_denied(const char *err)
{
    if (!err) return false;
    return strstr(err, "errno=13") != nullptr ||
           strstr(err, "EACCES") != nullptr;
}

// Best-effort permission repair for the uploaded CA source.  PS4 console
// uploads arrive with FTP modes such as 0700/0600; unlike the old code we try
// to fix them in-process (chmod succeeds when the file is owned by the Axiom
// uid) before giving up with a diagnostic.  Failures are intentionally
// ignored here: the subsequent open() remains the authority and fails loudly
// with the real errno plus the one-line fix instruction.
inline void ensure_ca_source_modes(const char *assets_root, const char *src)
{
    struct stat st;
    if (assets_root && assets_root[0] && strcmp(assets_root, "/") != 0) {
        if (stat(assets_root, &st) == 0 && S_ISDIR(st.st_mode) &&
            (st.st_mode & 07777) != 0755)
            (void)chmod(assets_root, 0755);
    }
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", src ? src : "");
    char *slash = strrchr(dir, '/');
    if (slash) {
        if (slash == dir) slash[1] = '\0';
        else *slash = '\0';
        if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode) &&
            (st.st_mode & 07777) != 0755)
            (void)chmod(dir, 0755);
    }
    if (src && src[0] && stat(src, &st) == 0 && S_ISREG(st.st_mode) &&
        (st.st_mode & 07777) != 0644)
        (void)chmod(src, 0644);
}

// Append the diagnostic context needed to tell why stat/open failed on the
// console: effective uid, the mode/stat result of every parent directory,
// and an independent open() attempt.  This never changes certificate policy;
// install_ca_bundle() still fails loudly if the bundle cannot be read.
inline void append_ca_source_context(char *err, size_t err_size, size_t *off,
                                     const char *src, int open_rc,
                                     int open_errno)
{
    append_ca_error(err, err_size, off,
                    " uid=%u euid=%u gid=%u egid=%u open_rc=%d open_errno=%d",
                    (unsigned)getuid(), (unsigned)geteuid(),
                    (unsigned)getgid(), (unsigned)getegid(), open_rc,
                    open_errno);

    char parent[512];
    snprintf(parent, sizeof(parent), "%s", src ? src : "");
    const char *last_slash = strrchr(parent, '/');
    if (!last_slash) return;
    size_t last = (size_t)(last_slash - parent);

    // Put the actionable permission fix before the potentially long parent
    // list so it survives truncation of a 512-byte diagnostic buffer.
    char fix_dir[512];
    snprintf(fix_dir, sizeof(fix_dir), "%.*s", (int)last, parent);
    if (fix_dir[0] == '\0') snprintf(fix_dir, sizeof(fix_dir), "/");
    append_ca_error(err, err_size, off,
                    " fix=chmod 755 %s; chmod 644 %s", fix_dir,
                    src ? src : "");
    append_ca_error(err, err_size, off, " parents=[");

    char prev[512];
    prev[0] = '\0';
    bool first = true;
    auto add_dir = [&](const char *path, size_t len) {
        char dir[512];
        if (len >= sizeof(dir)) len = sizeof(dir) - 1;
        memcpy(dir, path, len);
        dir[len] = '\0';
        if (strcmp(dir, prev) == 0) return;
        snprintf(prev, sizeof(prev), "%s", dir);
        struct stat pst;
        memset(&pst, 0, sizeof(pst));
        errno = 0;
        int rc = stat(dir, &pst);
        int perr = errno;
        append_ca_error(err, err_size, off,
                        "%s%s mode=0x%08x uid=%u gid=%u rc=%d errno=%d",
                        first ? "" : "; ", dir, (unsigned int)pst.st_mode,
                        (unsigned)pst.st_uid, (unsigned)pst.st_gid, rc, perr);
        first = false;
    };

    if (parent[0] == '/') {
        add_dir("/", 1);
        for (size_t i = 1; i <= last; ++i)
            if (parent[i] == '/') add_dir(parent, i);
    } else {
        add_dir(".", 1);
        for (size_t i = 0; i <= last; ++i)
            if (parent[i] == '/') add_dir(parent, i);
    }
    append_ca_error(err, err_size, off, "]");
}

// Destination directories/bundle are created by the Axiom process (uid=1 on
// console).  Set modes explicitly because the FTP/console umask may be 077;
// source asset permissions are prepared with tools/stage_assets.sh or the
// chmod command shown in the CA diagnostic.
constexpr mode_t kCaDirMode = 0755;
constexpr mode_t kCaFileMode = 0644;

inline bool ensure_dir(const char *path, char *err, size_t err_size)
{
    struct stat st;
    if (stat(path, &st) == 0) {
        if (!S_ISDIR(st.st_mode)) {
            set_ca_error(err, err_size, "%s exists but is not a directory",
                         path);
            return false;
        }
        if ((st.st_mode & 07777) != kCaDirMode) {
            if (chmod(path, kCaDirMode) != 0) {
                int saved = errno;
                if (access(path, R_OK | X_OK) != 0) {
                    set_ca_error(err, err_size,
                                 "chmod %s 0755 failed errno=%d", path, saved);
                    return false;
                }
            }
        }
        return true;
    }
    if (mkdir(path, kCaDirMode) == 0) {
        if (chmod(path, kCaDirMode) != 0) {
            int saved = errno;
            set_ca_error(err, err_size, "chmod %s 0755 failed errno=%d",
                         path, saved);
            return false;
        }
        return true;
    }
    int saved = errno;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        if ((st.st_mode & 07777) != kCaDirMode) {
            if (chmod(path, kCaDirMode) != 0) {
                int chmod_errno = errno;
                if (access(path, R_OK | X_OK) != 0) {
                    set_ca_error(err, err_size,
                                 "chmod %s 0755 failed errno=%d", path,
                                 chmod_errno);
                    return false;
                }
            }
        }
        return true;
    }
    set_ca_error(err, err_size, "mkdir %s failed errno=%d", path, saved);
    return false;
}

inline bool install_ca_bundle(const char *assets_root, const char *files_dir,
                              char *src_out, size_t src_out_size,
                              char *dst_out, size_t dst_out_size,
                              char *err_out, size_t err_out_size)
{
    if (src_out && src_out_size) src_out[0] = '\0';
    if (dst_out && dst_out_size) dst_out[0] = '\0';
    if (err_out && err_out_size) err_out[0] = '\0';

    char src[512];
    char dst[512];
    char dir[512];
    char tmp[512];
    snprintf(src, sizeof(src), "%s/ssl/cacert.pem",
             assets_root ? assets_root : "");
    snprintf(dst, sizeof(dst), "%s/exe/ssl/cacert.pem",
             files_dir ? files_dir : "");
    if (src_out && src_out_size) snprintf(src_out, src_out_size, "%s", src);
    if (dst_out && dst_out_size) snprintf(dst_out, dst_out_size, "%s", dst);

    ensure_ca_source_modes(assets_root, src);

    struct stat st;
    memset(&st, 0, sizeof(st));
    errno = 0;
    int src_stat_rc = stat(src, &st);
    int src_stat_errno = errno;
    bool src_is_regular = src_stat_rc == 0 && S_ISREG(st.st_mode);
    if (!src_is_regular) {
        set_ca_error(err_out, err_out_size,
                     "source %s missing or not a regular file "
                     "(stat_rc=%d errno=%d st_mode=0x%08x st_size=%lld "
                     "isreg=%d",
                     src, src_stat_rc, src_stat_errno,
                     (unsigned int)st.st_mode, (long long)st.st_size,
                     src_is_regular ? 1 : 0);
        errno = 0;
        int open_rc = open(src, O_RDONLY);
        int open_errno = open_rc < 0 ? errno : 0;
        if (open_rc >= 0) close(open_rc);
        size_t off = err_out ? strlen(err_out) : 0;
        if (off > 0 && off < err_out_size - 1 && err_out[off - 1] == ')') {
            err_out[off - 1] = '\0';
            --off;
        }
        append_ca_source_context(err_out, err_out_size, &off, src, open_rc,
                                 open_errno);
        append_ca_error(err_out, err_out_size, &off, ")");
        return false;
    }

    snprintf(dir, sizeof(dir), "%s", files_dir ? files_dir : "");
    if (!ensure_dir(dir, err_out, err_out_size)) return false;
    snprintf(dir, sizeof(dir), "%s/exe", files_dir ? files_dir : "");
    if (!ensure_dir(dir, err_out, err_out_size)) return false;
    snprintf(dir, sizeof(dir), "%s/exe/ssl", files_dir ? files_dir : "");
    if (!ensure_dir(dir, err_out, err_out_size)) return false;

    int n = snprintf(tmp, sizeof(tmp), "%s.tmp", dst);
    if (n < 0 || (size_t)n >= sizeof(tmp)) {
        set_ca_error(err_out, err_out_size, "temporary path too long");
        return false;
    }

    FILE *in = fopen(src, "rb");
    if (!in) {
        int saved = errno;
        char fix[640];
        format_ca_fix_command(src, fix, sizeof(fix));
        set_ca_error(err_out, err_out_size,
                     "open %s failed errno=%d fix=%s", src, saved, fix);
        return false;
    }
    FILE *out = fopen(tmp, "wb");
    if (!out) {
        int saved = errno;
        fclose(in);
        set_ca_error(err_out, err_out_size, "create %s failed errno=%d", tmp,
                     saved);
        return false;
    }

    char buf[4096];
    bool ok = true;
    int copy_errno = 0;
    for (;;) {
        size_t got = fread(buf, 1, sizeof(buf), in);
        if (got > 0 && fwrite(buf, 1, got, out) != got) {
            ok = false;
            copy_errno = errno;
            break;
        }
        if (got < sizeof(buf)) {
            if (ferror(in)) {
                ok = false;
                copy_errno = errno;
            }
            break;
        }
    }
    if (ok && fchmod(fileno(out), kCaFileMode) != 0) {
        ok = false;
        copy_errno = errno;
    }
    if (fclose(out) != 0 && ok) {
        ok = false;
        copy_errno = errno;
    }
    fclose(in);
    if (!ok) {
        remove(tmp);
        set_ca_error(err_out, err_out_size, "copy %s -> %s failed errno=%d",
                     src, dst, copy_errno);
        return false;
    }
    if (rename(tmp, dst) != 0) {
        int saved = errno;
        remove(tmp);
        set_ca_error(err_out, err_out_size, "rename %s -> %s failed errno=%d",
                     tmp, dst, saved);
        return false;
    }
    return true;
}

}  // namespace axiom

#endif  // AXIOM_ASSET_LAYOUT_H
