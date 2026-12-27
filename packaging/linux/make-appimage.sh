#!/usr/bin/env bash
# Usage: make-appimage.sh <build folder> <AppImage type 2 runtime> <mksquashfs> <output file>
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; repo="$(cd "$here/../.." && pwd)"
build="$1/GeneralsMD"; runtime="$2"; mksquashfs="$3"; out="$4"
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
app="$work/AppDir"; mkdir -p "$app/usr/bin/data" "$app/usr/share/licenses"
install -m755 "$build/genonline_zerohour" "$app/usr/bin/"
strip --strip-debug "$app/usr/bin/genonline_zerohour"
install -m755 "$build/libSDL3.so.0" "$app/usr/bin/"
strip --strip-unneeded "$app/usr/bin/libSDL3.so.0"
cp "$build"/*.txt "$app/usr/share/licenses/"
compat="$(git -C "$repo" show -s --format=%cd --date=format:%Y.%-m HEAD).0"
python3 "$repo/GenOnline/tools/pack_genonline_data.py" zerohour "$compat" "$app/usr/bin/data"
install -m755 "$here/AppRun" "$app/AppRun"
cp "$here/zero-hour-remastered.desktop" "$here/zero-hour-remastered.svg" "$app/"
ln -s zero-hour-remastered.svg "$app/.DirIcon"
"$mksquashfs" "$app" "$work/fs" -root-owned -noappend -comp zstd -quiet -no-progress
cat "$runtime" "$work/fs" > "$out"; chmod +x "$out"
