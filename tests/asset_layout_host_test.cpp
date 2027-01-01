// Axiom - host test for the Roblox APK asset path layout.
//
// nativeSetAssetPath must receive <assets>/content (the engine derives the
// sibling <assets>/android folder from its parent); AAssetManager's root is
// <assets>. The startup check must report missing required folders without
// creating them.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "asset_layout.h"

static int g_fail = 0;

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } \
} while (0)

static bool is_dir(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    size_t n = strlen(text);
    bool ok = fwrite(text, 1, n, f) == n && fclose(f) == 0;
    return ok;
}

static bool read_text(const char *path, char *out, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(out, 1, cap - 1, f);
    bool ok = !ferror(f);
    fclose(f);
    out[n] = '\0';
    return ok;
}

int main()
{
    using namespace axiom;

    AssetPaths p;
    derive_asset_paths(&p, "/data/axiom/assets");
    CHECK(strcmp(p.root, "/data/axiom/assets") == 0);
    CHECK(strcmp(p.content, "/data/axiom/assets/content") == 0);
    CHECK(strcmp(p.android_dir, "/data/axiom/assets/android") == 0);

    // A trailing slash must not produce double separators.
    derive_asset_paths(&p, "/data/axiom/assets/");
    CHECK(strcmp(p.root, "/data/axiom/assets") == 0);
    CHECK(strcmp(p.content, "/data/axiom/assets/content") == 0);
    CHECK(strcmp(p.android_dir, "/data/axiom/assets/android") == 0);

    // The sibling folder the guest derives from the parent of nativeSetAssetPath.
    char native_arg[512];
    snprintf(native_arg, sizeof(native_arg), "%s", p.content);
    char *slash = strrchr(native_arg, '/');
    CHECK(slash != nullptr);
    if (slash) {
        *slash = '\0';
        char derived[512];
        snprintf(derived, sizeof(derived), "%s/android", native_arg);
        CHECK(strcmp(derived, p.android_dir) == 0);
    }

    // One-line permission fix helper and error classifier.
    {
        char fix[640];
        format_ca_fix_command("/data/axiom/assets/ssl/cacert.pem", fix,
                              sizeof(fix));
        CHECK(strcmp(fix, "chmod 755 /data/axiom/assets/ssl; "
                          "chmod 644 /data/axiom/assets/ssl/cacert.pem") == 0);
        CHECK(ca_error_is_permission_denied("stat_rc=-1 errno=13"));
        CHECK(!ca_error_is_permission_denied("stat_rc=-1 errno=2"));
        CHECK(!ca_error_is_permission_denied(nullptr));
    }

    // Missing-folder detection must not create anything.
    char tmpl[] = "./axiom_asset_layout_XXXXXX";
    char *tmp = mkdtemp(tmpl);
    CHECK(tmp != nullptr);
    if (tmp) {
        AssetPaths q;
        derive_asset_paths(&q, tmp);
        CHECK(!asset_dir_exists(q.content));
        CHECK(!asset_dir_exists(q.android_dir));

        const char *missing[2] = { nullptr, nullptr };
        CHECK(missing_asset_dirs(q, missing, 2) == 2);
        CHECK(missing[0] && strcmp(missing[0], q.content) == 0);
        CHECK(missing[1] && strcmp(missing[1], q.android_dir) == 0);
        CHECK(!is_dir(q.content));
        CHECK(!is_dir(q.android_dir));

        CHECK(mkdir(q.content, 0700) == 0);
        CHECK(missing_asset_dirs(q, missing, 2) == 1);
        CHECK(missing[0] && strcmp(missing[0], q.android_dir) == 0);
        CHECK(!is_dir(q.android_dir));  // still not created by the check

        CHECK(mkdir(q.android_dir, 0700) == 0);
        CHECK(missing_asset_dirs(q, missing, 2) == 0);

        rmdir(q.android_dir);
        rmdir(q.content);
        rmdir(tmp);
    }

    // TLS CA bundle: the engine expects
    // <filesDir>/exe/ssl/cacert.pem, copied from assets/ssl/cacert.pem.
    {
        char ca_tmpl[] = "./axiom_asset_ca_XXXXXX";
        char *root = mkdtemp(ca_tmpl);
        CHECK(root != nullptr);
        if (root) {
            char assets[512], ssl[512], src[512], files[512], dst[512];
            char dst_dir[512], dst_ssl[512];
            snprintf(assets, sizeof(assets), "%s/assets", root);
            snprintf(ssl, sizeof(ssl), "%s/ssl", assets);
            snprintf(src, sizeof(src), "%s/cacert.pem", ssl);
            snprintf(files, sizeof(files), "%s/files", root);
            snprintf(dst_dir, sizeof(dst_dir), "%s/exe", files);
            snprintf(dst_ssl, sizeof(dst_ssl), "%s/ssl", dst_dir);
            snprintf(dst, sizeof(dst), "%s/cacert.pem", dst_ssl);

            CHECK(mkdir(assets, 0700) == 0);
            CHECK(mkdir(ssl, 0700) == 0);
            CHECK(write_text(src, "-----BEGIN CERTIFICATE-----\nABC\n"));

            char out_src[512], out_dst[512], err[512], content[128];
            // Console/FTP umasks can be 077; destination dirs must still be
            // traversable (0755/0x41ed) and the CA file readable (0644).
            mode_t old_umask = umask(0077);
            bool installed = install_ca_bundle(
                assets, files, out_src, sizeof(out_src),
                out_dst, sizeof(out_dst), err, sizeof(err));
            umask(old_umask);
            CHECK(installed);
            CHECK(strcmp(out_src, src) == 0);
            CHECK(strcmp(out_dst, dst) == 0);
            struct stat dst_st;
            CHECK(stat(dst_dir, &dst_st) == 0 &&
                  (dst_st.st_mode & 07777) == 0755);
            CHECK(stat(dst_ssl, &dst_st) == 0 &&
                  (dst_st.st_mode & 07777) == 0755);
            CHECK(stat(dst, &dst_st) == 0 &&
                  (dst_st.st_mode & 07777) == 0644);
            CHECK(is_dir(dst_ssl));
            CHECK(read_text(dst, content, sizeof(content)));
            CHECK(strcmp(content, "-----BEGIN CERTIFICATE-----\nABC\n") == 0);

            // Re-running replaces an old copy, as Java's REPLACE_EXISTING does,
            // and repairs permissive-umask modes on already-existing dirs.
            CHECK(write_text(dst, "STALE"));
            CHECK(chmod(dst_dir, 0700) == 0);
            CHECK(chmod(dst_ssl, 0700) == 0);
            CHECK(install_ca_bundle(assets, files, nullptr, 0, nullptr, 0,
                                    err, sizeof(err)));
            CHECK(stat(dst_dir, &dst_st) == 0 &&
                  (dst_st.st_mode & 07777) == 0755);
            CHECK(stat(dst_ssl, &dst_st) == 0 &&
                  (dst_st.st_mode & 07777) == 0755);
            CHECK(stat(dst, &dst_st) == 0 &&
                  (dst_st.st_mode & 07777) == 0644);
            CHECK(read_text(dst, content, sizeof(content)));
            CHECK(strcmp(content, "-----BEGIN CERTIFICATE-----\nABC\n") == 0);

            // A missing asset must fail loudly and leave the destination alone.
            char missing_assets[512], missing_src[512];
            snprintf(missing_assets, sizeof(missing_assets), "%s/no-assets", root);
            snprintf(missing_src, sizeof(missing_src), "%s/ssl/cacert.pem", missing_assets);
            CHECK(mkdir(missing_assets, 0700) == 0);
            CHECK(write_text(dst, "KEEP"));
            err[0] = '\0';
            CHECK(!install_ca_bundle(missing_assets, files,
                                     out_src, sizeof(out_src),
                                     out_dst, sizeof(out_dst),
                                     err, sizeof(err)));
            CHECK(strcmp(out_src, missing_src) == 0);
            CHECK(err[0] != '\0');
            CHECK(strstr(err, missing_src) != nullptr);
            CHECK(strstr(err, "stat_rc=-1") != nullptr);
            CHECK(strstr(err, "errno=") != nullptr);
            CHECK(strstr(err, "st_mode=0x") != nullptr);
            CHECK(strstr(err, "st_size=") != nullptr);
            CHECK(strstr(err, "isreg=0") != nullptr);
            // Console diagnostics: ids, independent open() result, and each
            // parent directory's stat/mode.  Never changes the failure policy.
            CHECK(strstr(err, "uid=") != nullptr);
            CHECK(strstr(err, "euid=") != nullptr);
            CHECK(strstr(err, "gid=") != nullptr);
            CHECK(strstr(err, "egid=") != nullptr);
            CHECK(strstr(err, "open_rc=-1") != nullptr);
            CHECK(strstr(err, "open_errno=") != nullptr);
            CHECK(strstr(err, "parents=[.") != nullptr);
            CHECK(strstr(err, "mode=0x") != nullptr);
            CHECK(strstr(err, missing_assets) != nullptr);
            CHECK(strstr(err, "; ") != nullptr);
            CHECK(strstr(err, "fix=chmod 755 ") != nullptr);
            CHECK(strstr(err, "chmod 644 ") != nullptr);
            CHECK(read_text(dst, content, sizeof(content)));
            CHECK(strcmp(content, "KEEP") == 0);
            char tmp_path[560];
            snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", dst);
            struct stat st;
            CHECK(stat(tmp_path, &st) != 0);

            // A directory at the source path is stat-able but not a regular
            // file: the diagnostic must show stat_rc=0, mode/size and isreg=0.
            char bad_assets[512], bad_ssl[512], bad_src[512];
            snprintf(bad_assets, sizeof(bad_assets), "%s/bad-assets", root);
            snprintf(bad_ssl, sizeof(bad_ssl), "%s/ssl", bad_assets);
            snprintf(bad_src, sizeof(bad_src), "%s/cacert.pem", bad_ssl);
            CHECK(mkdir(bad_assets, 0700) == 0);
            CHECK(mkdir(bad_ssl, 0700) == 0);
            CHECK(mkdir(bad_src, 0700) == 0);
            err[0] = '\0';
            CHECK(!install_ca_bundle(bad_assets, files,
                                     out_src, sizeof(out_src),
                                     out_dst, sizeof(out_dst),
                                     err, sizeof(err)));
            CHECK(strstr(err, bad_src) != nullptr);
            CHECK(strstr(err, "stat_rc=0") != nullptr);
            CHECK(strstr(err, "errno=0") != nullptr);
            CHECK(strstr(err, "st_mode=0x") != nullptr);
            CHECK(strstr(err, "st_size=") != nullptr);
            CHECK(strstr(err, "isreg=0") != nullptr);
            CHECK(read_text(dst, content, sizeof(content)));
            CHECK(strcmp(content, "KEEP") == 0);

            // Console uploads often arrive 0700/0600: Axiom itself repairs
            // source dirs/file to 0755/0644 when it owns them, then installs.
            if (geteuid() != 0) {
                char deny_assets[512], deny_ssl[512], deny_src[512];
                snprintf(deny_assets, sizeof(deny_assets), "%s/deny-assets",
                         root);
                snprintf(deny_ssl, sizeof(deny_ssl), "%s/ssl", deny_assets);
                snprintf(deny_src, sizeof(deny_src), "%s/cacert.pem",
                         deny_ssl);
                CHECK(mkdir(deny_assets, 0700) == 0);
                CHECK(mkdir(deny_ssl, 0700) == 0);
                CHECK(write_text(deny_src, "CERT\n"));
                CHECK(chmod(deny_src, 0600) == 0);
                CHECK(chmod(deny_ssl, 0000) == 0);
                err[0] = '\0';
                CHECK(install_ca_bundle(deny_assets, files,
                                        out_src, sizeof(out_src),
                                        out_dst, sizeof(out_dst),
                                        err, sizeof(err)));
                CHECK(stat(deny_ssl, &dst_st) == 0 &&
                      (dst_st.st_mode & 07777) == 0755);
                CHECK(stat(deny_src, &dst_st) == 0 &&
                      (dst_st.st_mode & 07777) == 0644);
                CHECK(read_text(dst, content, sizeof(content)));
                CHECK(strcmp(content, "CERT\n") == 0);
                unlink(deny_src);
                rmdir(deny_ssl);
                rmdir(deny_assets);
            }

            unlink(dst);
            rmdir(dst_ssl);
            rmdir(dst_dir);
            rmdir(files);
            unlink(src);
            rmdir(ssl);
            rmdir(assets);
            rmdir(missing_assets);
            rmdir(bad_src);
            rmdir(bad_ssl);
            rmdir(bad_assets);
            rmdir(root);
        }
    }

    printf("asset_layout_host_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
