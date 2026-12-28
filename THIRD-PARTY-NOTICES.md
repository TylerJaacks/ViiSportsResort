# Third-party notices

ViiSports Resort is written by AI on top of other people's work. It is licensed under the GNU General Public
License v3.0 ([LICENSE](LICENSE)). The parts below keep their own copyright and licence. This list is based on the
notices of WiiCompiled VR.

No game code or assets are included. See [Nintendo's names and formats](#nintendos-names-and-formats) for what does
come from studying the game.

## Projects this one is made from

| Project | Licence | What is used |
|---|---|---|
| [WiiCompiled](https://github.com/patchzyy/wiicompiled), patchzyy and contributors | GPL-3.0 | The static recompiler (`src/translator`) and the Wii runtime (`src/runtime`) |
| [WiiCompiled VR](https://github.com/iChris4/Wiicompiled_VR), iChris4 and contributors | GPL-3.0 | The OpenXR stereo rendering, `src/runtime/assets/pipeline/initial_pipeline_cache.db` and the WiiCompiled icons |
| [ResortCompiled](https://github.com/redluigi323/ResortCompiled), redluigi323 and contributors | GPL-3.0 | The port to *Wii Sports Resort*, and `projects/wsr` with its symbol map `MAP.txt` |
| [mario-kart-wii-VR-port](https://github.com/heurazy/mario-kart-wii-VR-port), heurazy | GPL-3.0-or-later | `src/aurora-main/lib/gfx/cockpit.hpp` and its test, `src/runtime/include/vr/openxr_hand_mesh.h`, and the rigid transforms in `src/runtime/include/vr/mkw_vr_first_person.h` |
| [Wiicompiled VR PLUS](https://github.com/heurazy/Wiicompiled_VR-PLUS), heurazy | GPL-3.0-or-later | The camera modes in `src/runtime/include/vr/vr_controls.h` |
| [aurora](https://github.com/encounter/aurora), Luke Street | MIT | `src/aurora-main`, licence in its folder |

All of these were changed for this project, mostly in December 2026.

Early commits also hold parts that were removed since: the steering wheel and character body from heurazy's two
projects, and voice chat from [MKW-VoiceChat](https://github.com/zurasaaa/MKW-VoiceChat) by zurasaaa (GPL-3.0).

## Dolphin Emulator

Copyright (c) 2003 and later, [Dolphin Emulator Project](https://github.com/dolphin-emu/dolphin), GPL-2.0-or-later.

- `src/runtime/assets/dsp/dsp_coef.bin`: the free DSP coefficient ROM (`Data/Sys/GC/dsp_coef.bin`), unchanged.
- `src/runtime/assets/wii/shared2/wc24`: the default WiiConnect24 files (`Data/Sys/Wii/shared2/wc24`), unchanged.
- `src/runtime/include/hle/riivolution_contract.h` and `src/runtime/src/hle/storage/riivolution.cpp`: from its
  Riivolution code.
- `src/runtime/src/wiimote/wiimote_ext_crypto.cpp`: the Wii Remote extension encryption, based on Hector Martin's
  reverse engineering.
- `src/runtime/include/wii_es_crypto.h`: the console identity and its signatures.

## Libraries in this repository

| Library | Licence | Where |
|---|---|---|
| [Crypto++](https://github.com/weidai11/cryptopp) 8.9.0, Wei Dai and contributors | Boost Software License 1.0, public domain | `src/runtime/third_party/cryptopp` |
| [libco](https://github.com/higan-emu/libco), byuu and the higan team | ISC (`valgrind.h`: BSD-style) | `src/runtime/third_party/libco` |
| [pugixml](https://github.com/zeux/pugixml) 1.15, Arseny Kapoulkine | MIT | `src/runtime/third_party/pugixml` |
| [toml11](https://github.com/ToruNiina/toml11) 4.4.0, Toru Niina | MIT | `src/runtime/third_party/toml11` |
| [magic_enum](https://github.com/Neargye/magic_enum) 0.7.2, Daniil Goncharov | MIT | `src/aurora-main/include/magic_enum.hpp` |
| [libogc](https://github.com/devkitPro/libogc) SRAM structures, Michael Wiedenbauer and Dave Murphy | zlib-style | `src/aurora-main/lib/card/SRAM.hpp` |
| [Mozilla's root certificates](https://curl.se/docs/caextract.html) | MPL-2.0 | `src/runtime/assets/certs/cacert.pem` |
| [Gradle wrapper](https://github.com/gradle/gradle) | Apache-2.0 | `src/android/gradle/wrapper` |

## Libraries downloaded by the build

These end up in the game or in the Quest app. Their versions are pinned in `src/aurora-main` and
`src/runtime/CMakeLists.txt`.

| Library | Licence |
|---|---|
| [Dawn and Tint](https://dawn.googlesource.com/dawn) | BSD-3-Clause |
| [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools), [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers), [Vulkan-Utility-Libraries](https://github.com/KhronosGroup/Vulkan-Utility-Libraries) | Apache-2.0 (Vulkan-Headers: Apache-2.0 OR MIT) |
| [SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers) | MIT |
| [SDL](https://github.com/libsdl-org/SDL) | zlib |
| [libusb](https://github.com/libusb/libusb), in SDL on Windows | LGPL-2.1-or-later |
| [Abseil](https://github.com/abseil/abseil-cpp) | Apache-2.0 |
| [Dear ImGui](https://github.com/ocornut/imgui) | MIT |
| [{fmt}](https://github.com/fmtlib/fmt) | MIT |
| [xxHash](https://github.com/Cyan4973/xxHash) | BSD-2-Clause |
| [zlib](https://github.com/madler/zlib) | zlib |
| [libpng](https://github.com/pnggroup/libpng) | PNG Reference Library License v2 |
| [FreeType](https://freetype.org) | FreeType License (chosen over GPL-2.0) |
| [Zstandard](https://github.com/facebook/zstd) | BSD-3-Clause (chosen over GPL-2.0) |
| [SQLite](https://sqlite.org) | Public domain |
| [Tracy](https://github.com/wolfpld/tracy) | BSD-3-Clause |
| [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) | Apache-2.0 OR GPL-2.0-or-later |
| [OpenXR SDK](https://github.com/KhronosGroup/OpenXR-SDK) | Apache-2.0 |
| LLVM's libc++ and libunwind | Apache-2.0 WITH LLVM-exception |
| [YamlDotNet](https://github.com/aaubry/YamlDotNet) and [.NET](https://github.com/dotnet/runtime), in the translator | MIT |

Portions of this software are copyright © 2026 The FreeType Project (www.freetype.org). All rights reserved.

A release of the desktop builder has the licence texts of what it contains: `THIRD-PARTY.txt` for the builder's Rust
libraries, and the `licenses` folders in `kit/tools`.

## Not in this repository

The desktop builder downloads these to the user's computer:

- [mii-creator](https://github.com/AnonymousUser98/mii-creator), the Mii editor. It has no licence file.
- LLVM-MinGW, Ninja, CMake and decomp-toolkit, under their own licences.
- Parts of the Android NDK and platform tools, under the
  [Android SDK licence](https://developer.android.com/studio/terms).

The Steam Frame build (`tools/frame_build.ps1`) downloads Valve's Steam Linux Runtime 3.0 "Sniper" SDK image and Debian
packages to the user's computer and compiles against them. The game then loads the runtime's libraries on the headset; GCC's
C++ library is linked into it (GPL-3.0-or-later with the GCC Runtime Library Exception). With `-AppImage` the file starts with the
[AppImage type 2 runtime](https://github.com/AppImage/type2-runtime) (MIT), downloaded at its release `20251108`.

[Wiicompiled_VR_Frame](https://github.com/mitch030504/Wiicompiled_VR_Frame) by mitch030504 (GPL-3.0) showed which way to the
Steam Frame works. Its findings are in `docs/technical/steam-frame.md`; none of its code is here.

[doldecomp/ogws](https://github.com/doldecomp/ogws) (CC0-1.0), the *Wii Sports* decompilation, was used as a reference.

## Nintendo's names and formats

ViiSports Resort is not affiliated with or endorsed by Nintendo. *Wii*, *Wii Sports Resort* and *Mii* are Nintendo's
trademarks. To work with a disc that the user supplies, this project holds facts about the game: addresses, function
names, file formats, graphics settings recorded while it ran, and short tables that Wii hardware needs.

If something is missing or credited wrongly, please open an issue.
