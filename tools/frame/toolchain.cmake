# Clang on x86-64 compiling for Linux arm64, with the files of Valve's Sniper SDK in /sysroot as the
# target (tools/frame/Dockerfile).
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_SYSROOT /sysroot)

set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_ASM_COMPILER clang)
set(CMAKE_C_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_CXX_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_ASM_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_AR llvm-ar)
set(CMAKE_RANLIB llvm-ranlib)
set(CMAKE_STRIP llvm-strip)
set(CMAKE_LIBRARY_ARCHITECTURE aarch64-linux-gnu)

# The runtime's own compiler is GCC 10, whose C++ library is too old for this code. The SDK also has
# GCC 14's, which is linked into the game (-static-libstdc++) so the headset need not have it.
set(VS_FRAME_GCC "${CMAKE_SYSROOT}/usr/lib/gcc-14/lib/gcc/aarch64-linux-gnu/14")
foreach(lang C CXX ASM)
    set(CMAKE_${lang}_FLAGS_INIT "--gcc-install-dir=${VS_FRAME_GCC}")
endforeach()
foreach(kind EXE SHARED MODULE)
    set(CMAKE_${kind}_LINKER_FLAGS_INIT "-fuse-ld=lld -static-libstdc++")
endforeach()

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
