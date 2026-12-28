# The build machine for the Steam Frame version: a current Clang on x86-64, compiling for Linux arm64
# against Valve's "Steam Linux Runtime 3.0 ARM64 (Sniper)" SDK, the runtime the Devkit Client starts a
# Linux arm64 title in. tools/frame_build.ps1 builds and runs it. Nothing of the game is in the image.

# Only files are taken from this arm64 image, so nothing of it has to run here.
FROM --platform=linux/arm64 registry.gitlab.steamos.cloud/steamrt/sniper/sdk/arm64@sha256:966ad3ef70751b98253f031d22c5b75798ceb9c49612b0a3489fc5f8f58858fc AS target

FROM debian:trixie-slim
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      ca-certificates curl git python3 pkg-config cmake ninja-build clang lld llvm \
      # wayland-scanner runs on the build machine.
      libwayland-bin \
      # For tools/frame/make_appimage.sh.
      squashfs-tools \
 && rm -rf /var/lib/apt/lists/*

COPY --from=target /lib /sysroot/lib
COPY --from=target /usr/lib /sysroot/usr/lib
COPY --from=target /usr/include /sysroot/usr/include
COPY --from=target /usr/share/pkgconfig /sysroot/usr/share/pkgconfig
COPY --from=target /usr/share/wayland /sysroot/usr/share/wayland
COPY --from=target /usr/share/wayland-protocols /sysroot/usr/share/wayland-protocols
# Links that name their target from / would point out of the copy (libpthread.so does, and the linker
# then quietly takes the static library instead). And GCC 14 in the SDK has no libgcc_s of its own to
# link against: the runtime's is the one that is used.
RUN find /sysroot -type l -lname '/*' -exec sh -c 'ln -snf "/sysroot$(readlink "$0")" "$0"' {} \; \
 && ln -s /sysroot/lib/aarch64-linux-gnu/libgcc_s.so.1 \
      /sysroot/usr/lib/gcc-14/lib/gcc/aarch64-linux-gnu/14/libgcc_s.so

ENV PKG_CONFIG_SYSROOT_DIR=/sysroot \
    PKG_CONFIG_LIBDIR=/sysroot/usr/lib/aarch64-linux-gnu/pkgconfig:/sysroot/usr/share/pkgconfig
# The checkout belongs to another user than the container's.
RUN git config --system --add safe.directory '*'
WORKDIR /repo
