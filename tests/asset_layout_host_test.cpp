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

    printf("asset_layout_host_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
