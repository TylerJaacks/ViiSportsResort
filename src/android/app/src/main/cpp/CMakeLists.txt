cmake_minimum_required(VERSION 3.25)
project(viisports_quest LANGUAGES C CXX ASM)

# Gradle drives this file. It adds the repository's src/runtime tree with the Android choices the
# desktop build never needs:
#   * SDL3 comes from the AAR's prefab module (SDLActivity must load the same libSDL3.so the Java
#     classes were built against);
#   * the product is the shared library libmain.so (src/runtime/cmake/PublicProducts.cmake);
#   * the translated game in build/generated is the one the PC build uses; PublicProducts.cmake
#     rewrites its Windows blob assembly for ELF;
#   * Dawn is our patched Android build (tools/build_dawn_quest.ps1): direct presentation into the
#     OpenXR swapchain, foveation, multiview. Pure Vulkan.

if(NOT ANDROID OR NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "The Quest build supports Android arm64-v8a only")
endif()
if(NOT DEFINED VS_REPO_ROOT OR NOT EXISTS "${VS_REPO_ROOT}/src/runtime/CMakeLists.txt")
    message(FATAL_ERROR "VS_REPO_ROOT must name the ViiSports checkout")
endif()

# Translated PowerPC is Release-only; a debug-signed APK still carries a release-compiled game.
set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)

# The dependency sources are downloaded here, once, and not into Gradle's .cxx folder, whose name changes with
# every setting. The PC build (build/win-vulkan) keeps its own copy: neither build needs the other.
set(FETCHCONTENT_BASE_DIR "${VS_REPO_ROOT}/build/quest-deps/cmake" CACHE PATH "" FORCE)

if(NOT EXISTS "${VS_QUEST_DAWN_PACKAGE_DIR}/aurora-dawn.json")
    message(FATAL_ERROR "No patched Quest Dawn at ${VS_QUEST_DAWN_PACKAGE_DIR}; run tools/build_dawn_quest.ps1")
endif()
set(FETCHCONTENT_SOURCE_DIR_DAWN_PREBUILT "${VS_QUEST_DAWN_PACKAGE_DIR}" CACHE PATH "" FORCE)
set(AURORA_DAWN_PROVIDER package CACHE STRING "" FORCE)

find_package(SDL3 REQUIRED CONFIG)
set(AURORA_SDL3_PROVIDER system CACHE STRING "" FORCE)
set(AURORA_SDL3_LINKAGE shared CACHE STRING "" FORCE)
set(MKW_ENABLE_OPENXR ON CACHE BOOL "" FORCE)
set(MKW_BUILD_PRODUCTS ON CACHE BOOL "" FORCE)
set(MKW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MKW_TRANSLATED_SHARD_MANIFEST "${MKW_GENERATED_DIR}/build_shards/shards.cmake" CACHE FILEPATH "" FORCE)

add_subdirectory("${VS_REPO_ROOT}/src/runtime" viisports-runtime)

target_sources(WiiCompiled PRIVATE "${CMAKE_CURRENT_LIST_DIR}/quest_surface_jni.cpp")
target_include_directories(WiiCompiled PRIVATE "${VS_REPO_ROOT}/src/aurora-main/include")
if(VS_WITHOUT_GAME)
    # tools/quest_kit.py only takes the parts out of this build; its libmain.so is never used.
    target_link_options(WiiCompiled PRIVATE "-Wl,--unresolved-symbols=ignore-all")
endif()
