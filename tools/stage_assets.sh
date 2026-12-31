#!/bin/sh
# Axiom - stage extracted Roblox APK assets for the console (uid=1).
#
# Termux/Android app-private directories are often mode 0700, and an FTP or
# archive extraction can leave /data/axiom/assets/ssl mode 0700 as well.  The
# console harness runs as uid=1, so directories must be traversable (0755) and
# files readable (0644).  This script copies the extracted assets into a
# staging tree and normalizes those permissions without touching the source.
#
# Usage:
#   tools/stage_assets.sh <extracted-assets-dir> <staging-dir> [tar-output]
#
# If tar-output is given, a tar archive of the staging tree is written with
# the normalized modes.  Never commit staged APK assets.
set -eu

if [ "$#" -lt 2 ]; then
    echo "usage: $0 <extracted-assets-dir> <staging-dir> [tar-output]" >&2
    exit 2
fi

src=$1
dst=$2
tarball=${3:-}

if [ ! -d "$src" ]; then
    echo "stage_assets: source assets directory not found: $src" >&2
    exit 1
fi

# cp -R would recurse forever if the staging directory is inside the source.
case "$(cd "$src" && pwd -P)/" in
    "$(mkdir -p "$dst" && cd "$dst" && pwd -P)/"*)
        echo "stage_assets: staging dir must not be inside source assets: $dst" >&2
        exit 1
        ;;
esac

mkdir -p "$dst"
cp -R "$src/." "$dst/"

# Directories 0755 (stat mode 0x41ed), regular files 0644 (0x81a4).
find "$dst" -type d -exec chmod 0755 {} +
find "$dst" -type f -exec chmod 0644 {} +

if [ -f "$dst/ssl/cacert.pem" ]; then
    ca_mode=$(stat -c '%a' "$dst/ssl/cacert.pem" 2>/dev/null || stat -f '%Lp' "$dst/ssl/cacert.pem")
    ssl_mode=$(stat -c '%a' "$dst/ssl" 2>/dev/null || stat -f '%Lp' "$dst/ssl")
    if [ "$ca_mode" != "644" ] || [ "$ssl_mode" != "755" ]; then
        echo "stage_assets: unexpected CA modes: ssl=$ssl_mode cacert.pem=$ca_mode" >&2
        exit 1
    fi
fi

if [ -n "$tarball" ]; then
    (cd "$dst" && tar -cf "$tarball" .)
    echo "stage_assets: wrote $tarball (dirs 0755, files 0644)"
fi

echo "stage_assets: staged $src -> $dst (dirs 0755, files 0644)"
