#!/bin/sh
# Compiles the game for the Steam Frame (Linux arm64) and puts it, with what it needs beside it,
# in build/frame-out. Runs in the container of tools/frame/Dockerfile; tools/frame_build.ps1
# starts it:
#
#   build_game.sh <repository> <work folder> <jobs> <the repository's folder on the PC | --without-game>
#
# --without-game links against an empty stand-in for the game: a check that everything of ours
# compiles and links for the headset, on a machine with no disc. Its output cannot run.
set -eu

repo=$1
work=$2
jobs=$3
host_repo=$4

if [ ! -f "$repo/tools/dawn-frame/aurora-dawn.json" ]; then
    echo "No Dawn for the Steam Frame in tools/dawn-frame; run tools/frame/build_dawn.sh" >&2
    exit 1
fi

if [ "$host_repo" = --without-game ]; then
    build=$work/check-build
    generated=$work/check/generated
    manifest=$generated/build_shards/shards.cmake
    # The stand-in the Quest kit is made with (tools/quest_kit.py).
    python3 - "$repo" "$work/check" <<'EOF'
import sys
from pathlib import Path
sys.path.insert(0, sys.argv[1] + "/tools")
import quest_kit
quest_kit.WORK = Path(sys.argv[2])
quest_kit.stand_in()
EOF
    without_game=ON
    host_generated=
    out=$work/check-out
else
    build=$work/game-build
    generated=$repo/build/generated
    if [ ! -f "$generated/build_shards/shards.cmake" ]; then
        echo "No translated game in build/generated; see docs/guide/building.md" >&2
        exit 1
    fi
    # The translator wrote the list of shards on Windows, with that machine's paths.
    mkdir -p "$build"
    manifest=$build/shards.cmake
    sed "s|$host_repo|$repo|gI" "$generated/build_shards/shards.cmake" > "$manifest.new"
    if grep -q '"[A-Za-z]:/' "$manifest.new"; then
        echo "build/generated/build_shards/shards.cmake names files outside $host_repo" >&2
        exit 1
    fi
    cmp -s "$manifest.new" "$manifest" 2>/dev/null && rm "$manifest.new" || mv "$manifest.new" "$manifest"
    without_game=OFF
    host_generated=$host_repo/build/generated
    out=$repo/build/frame-out
fi

cmake -S "$repo/src/runtime" -B "$build" -G Ninja \
    "-DCMAKE_TOOLCHAIN_FILE=$repo/tools/frame/toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DMKW_LINUX_CPU=cortex-a77 \
    -DMKW_ENABLE_OPENXR=ON \
    -DMKW_BUILD_TESTS=OFF \
    `# Steam shows a game through gamescope, as an X11 window. The runtime's Wayland library is` \
    `# also older than what a current wayland-scanner writes code for.` \
    -DSDL_WAYLAND=OFF \
    -DAURORA_DAWN_PROVIDER=package \
    "-DFETCHCONTENT_SOURCE_DIR_DAWN_PREBUILT=$repo/tools/dawn-frame" \
    "-DFETCHCONTENT_BASE_DIR=$work/deps" \
    "-DMKW_GENERATED_DIR=$generated" \
    "-DMKW_TRANSLATED_SHARD_MANIFEST=$manifest" \
    "-DMKW_TRANSLATED_COMPILE_JOBS=$jobs" \
    "-DMKW_LINK_WITHOUT_GAME=$without_game" \
    "-DMKW_GENERATED_HOST_DIR=$host_generated"
cmake --build "$build" --target WiiCompiled --parallel "$(nproc)"

mkdir -p "$out/UserData/vr_callouts"
cp "$build/ViiSportsResort" "$build/dsp_coef.bin" "$build/initial_pipeline_cache.db" "$build/cacert.pem" "$out/"
rm -rf "$out/wii_bootstrap"
cp -r "$build/wii_bootstrap" "$out/wii_bootstrap"
cp "$repo"/src/runtime/assets/vr_callouts/*.png "$out/UserData/vr_callouts/"
# The user's data stays in this folder, beside the game (UserData), wherever it is copied to.
[ -f "$out/portable.txt" ] || : > "$out/portable.txt"
[ -f "$out/UserData/Config.toml" ] || cp "$repo/tools/frame_config.toml" "$out/UserData/Config.toml"
llvm-strip --strip-debug "$out/ViiSportsResort"
chmod +x "$out/ViiSportsResort"

llvm-readelf -h "$out/ViiSportsResort" | grep -E 'Class|Machine'
echo "Needs from the headset:"
llvm-readelf -d "$out/ViiSportsResort" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/  \1/p'
echo "FRAME_BUILD_DONE $out"
