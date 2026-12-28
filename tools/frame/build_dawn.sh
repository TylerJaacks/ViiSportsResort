#!/bin/sh
# Builds the pinned Dawn with Aurora's patches for Linux arm64, as a static library, into
# tools/dawn-frame. Pure Vulkan. Runs in the container of tools/frame/Dockerfile:
#
#   build_dawn.sh <repository> <work folder> [jobs] [--force]
set -eu

repo=$1
work=$2
jobs=${3:-$(nproc)}
force=${4:-}

revision=13abc3bc8ea2d3c2050f9e77a12d012108ceee24
archive_hash=713bea5b92d4f6c5175752fd7cbf1c3c5ce36598ff5dd98685d8a1216614ebba
package=$repo/tools/dawn-frame
library=$package/lib/libwebgpu_dawn.a
source=$work/dawn-$revision
build=$work/dawn-build

if [ "$force" != --force ] && [ -f "$library" ] && [ -f "$package/aurora-dawn.json" ]; then
    echo "Steam Frame Dawn already built: $package (--force to rebuild)"
    exit 0
fi

mkdir -p "$work"
archive=$work/dawn-source.tar.gz
if [ ! -f "$archive" ]; then
    echo "Downloading Dawn $revision"
    curl -fL --retry 3 -o "$archive.part" "https://github.com/google/dawn/archive/$revision.tar.gz"
    mv "$archive.part" "$archive"
fi
echo "$archive_hash  $archive" | sha256sum -c - >/dev/null || {
    echo "The Dawn source archive is not the expected file" >&2
    exit 1
}
if [ ! -f "$source/CMakeLists.txt" ]; then
    tar -xzf "$archive" -C "$work"
fi

python3 "$repo/src/aurora-main/patches/dawn/apply.py" "$source"

flags="-DCMAKE_BUILD_TYPE=Release
-DCMAKE_POSITION_INDEPENDENT_CODE=ON
-DDAWN_FETCH_DEPENDENCIES=ON
-DDAWN_BUILD_MONOLITHIC_LIBRARY=STATIC
-DBUILD_SHARED_LIBS=OFF
-DDAWN_ENABLE_INSTALL=ON
-DDAWN_BUILD_SAMPLES=OFF
-DDAWN_BUILD_TESTS=OFF
-DDAWN_BUILD_BENCHMARKS=OFF
-DDAWN_USE_GLFW=OFF
-DDAWN_USE_X11=ON
-DDAWN_USE_WAYLAND=ON
-DDAWN_ENABLE_VULKAN=ON
-DDAWN_ENABLE_OPENGLES=OFF
-DDAWN_ENABLE_DESKTOP_GL=OFF
-DDAWN_ENABLE_NULL=OFF
-DTINT_BUILD_TESTS=OFF
-DTINT_BUILD_CMD_TOOLS=OFF
-DTINT_BUILD_IR_BINARY=OFF
-DTINT_BUILD_HLSL_WRITER=OFF
-DDAWN_BUILD_PROTOBUF=OFF"

# shellcheck disable=SC2086
cmake -S "$source" -B "$build" -G Ninja \
    "-DCMAKE_TOOLCHAIN_FILE=$repo/tools/frame/toolchain.cmake" \
    $flags "-DCMAKE_INSTALL_PREFIX=$work/dawn-package"
cmake --build "$build" --parallel "$jobs"
rm -rf "$work/dawn-package"
cmake --install "$build" >/dev/null
llvm-strip --strip-debug "$work/dawn-package/lib/libwebgpu_dawn.a"

rm -rf "$package"
mkdir -p "$package"
cp -r "$work/dawn-package/." "$package/"
hash=$(sha256sum "$library" | cut -d' ' -f1)
cat > "$package/aurora-dawn.json" <<EOF
{
  "SourceRevision": "$revision",
  "AuroraVulkanAbi": 1,
  "AuroraFdmAbi": 2,
  "Target": "aarch64-linux-gnu",
  "Flags": "$(echo $flags)",
  "ArchiveSha256": "$hash"
}
EOF
echo "Steam Frame Dawn ready: $package"
