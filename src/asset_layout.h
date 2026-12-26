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

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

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

}  // namespace axiom

#endif  // AXIOM_ASSET_LAYOUT_H
