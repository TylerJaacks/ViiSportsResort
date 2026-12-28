#!/bin/sh
# Packs a folder made by build_game.sh into one AppImage for Linux arm64. Runs in the container of
# tools/frame/Dockerfile; tools/frame_build.ps1 -AppImage starts it:
#
#   make_appimage.sh <repository> <work folder> <game folder> <AppImage to write>
#
# The game folder keeps the user's data beside the program (portable.txt). An AppImage cannot be
# written to, so there the data is in $XDG_DATA_HOME/ViiSportsResort (~/.local/share), where AppRun
# puts the first Config.toml. The program finds the disc in the folder next to itself, inside the image.
set -eu

repo=$1
work=$2
game=$3
out=$4

# The part of an AppImage that mounts it: https://github.com/AppImage/type2-runtime (MIT).
runtime_tag=20251108
runtime_hash=00cbdfcf917cc6c0ff6d3347d59e0ca1f7f45a6df1a428a0d6d8a78664d87444
runtime=$work/appimage-runtime-aarch64-$runtime_tag
if [ ! -f "$runtime" ]; then
    curl -fL --retry 3 -o "$runtime.part" \
        "https://github.com/AppImage/type2-runtime/releases/download/$runtime_tag/runtime-aarch64"
    mv "$runtime.part" "$runtime"
fi
echo "$runtime_hash  $runtime" | sha256sum -c - >/dev/null || {
    echo "The AppImage runtime is not the expected file" >&2
    exit 1
}

app=$work/appdir
rm -rf "$app"
mkdir -p "$app/data-template"
# Without the user's data, which stays where it is.
tar -C "$game" --exclude=./UserData --exclude=./portable.txt -cf - . | tar -C "$app" -xf -
cp -r "$game/UserData/vr_callouts" "$app/data-template/vr_callouts"
# The first settings, without the disc's place: that is a path beside the game folder's Config.toml.
grep -v '^dvd_root' "$repo/tools/frame_config.toml" > "$app/data-template/Config.toml"

cat > "$app/AppRun" <<'EOF'
#!/bin/sh
here=$(dirname "$(readlink -f "$0")")
data=${XDG_DATA_HOME:-$HOME/.local/share}/ViiSportsResort
mkdir -p "$data/vr_callouts"
[ -f "$data/Config.toml" ] || cp "$here/data-template/Config.toml" "$data/Config.toml"
cp -u "$here"/data-template/vr_callouts/*.png "$data/vr_callouts/"
cd "$here" || exit 1
exec "$here/ViiSportsResort" "$@"
EOF
cat > "$app/viisports-resort.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=ViiSports Resort
Exec=ViiSportsResort
Icon=viisports-resort
Categories=Game;
Terminal=false
EOF
cp "$repo/src/runtime/resources/ViiSportsResort.png" "$app/viisports-resort.png"
ln -s viisports-resort.png "$app/.DirIcon"

# The game folder is on a Windows drive, which keeps no permissions.
find "$app" -type d -exec chmod 755 {} +
find "$app" -type f -exec chmod 644 {} +
chmod 755 "$app/AppRun" "$app/ViiSportsResort"

rm -f "$work/app.squashfs"
mksquashfs "$app" "$work/app.squashfs" -root-owned -noappend -no-progress -comp zstd -Xcompression-level 6 >/dev/null
cat "$runtime" "$work/app.squashfs" > "$out"
chmod +x "$out"
rm -rf "$app" "$work/app.squashfs"
echo "FRAME_APPIMAGE_DONE $out $(du -h "$out" | cut -f1)"
