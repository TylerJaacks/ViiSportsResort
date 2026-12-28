# Steam Frame

::: danger Written entirely by AI, and never run on a Steam Frame
This version compiles and links, and that is all that has been checked (2026-12-28). Nobody has started it on a
headset. Expect it not to work the first time.
:::

The Steam Frame version is a native SteamOS program (Linux arm64, Vulkan, OpenXR) from the same code as the PC
version. It is not the Quest app: see [Why not the Android app](#why-not-the-android-app).

## What is checked and what is not

| | State |
| --- | --- |
| Dawn with Aurora's patches, for Linux arm64 | Built |
| Runtime, Aurora, SDL3, OpenXR loader: compiled and linked for Linux arm64 without the game | Built: `tools\frame_build.ps1 -WithoutGame` |
| That program in Valve's arm64 Sniper image, emulated on a PC | All its libraries are found; it starts and stops at the first symbol of the missing game |
| Compiling and linking the translated game | Built: `tools\frame_build.ps1`. Under emulation it starts and stops where it needs a display |
| Starting on a Steam Frame, a picture in the headset, controllers, sound, frame rate | **Not done** |
| The Windows and Quest builds after the shared files changed | Windows: built, and the smoke test reached the first scene. Quest: **not done** |

## Building it

On Windows, you need:

- [Docker Desktop](https://www.docker.com/products/docker-desktop/), running, with Linux containers. The build happens in
  a Linux container, so no Linux tools go on the PC
- the translated game in `build/generated`, the extracted disc in `build/extracted` and the two font files in
  `build/out`, from the [manual PC build](/guide/building). Compiling the PC version is not needed

```powershell
powershell -ExecutionPolicy Bypass -File tools\frame_build.ps1
```

The first run downloads Valve's SDK image (about 900 MB) and builds Dawn, which took under ten minutes on a 32-thread PC. The result is
`build\frame-out`: the program `ViiSportsResort`, its resources, the fonts, the disc in `disc` and `UserData` with a
`Config.toml` from `tools\frame_config.toml`. It is a personal build with your game data in it; do not share it.

`-WithoutGame` compiles and links everything except the game, against an empty stand-in, and needs no disc. Its program
cannot run a game; it is a check that the code still builds for the headset. `-Jobs` sets how many translated files
compile at once (8 by default, each needs gigabytes of memory; give Docker Desktop enough).

### How the build machine is made

`tools/frame/Dockerfile` is Debian 13 with Clang 19 on x86-64. As the target's files it takes `/usr/include`, `/usr/lib` and `/lib`
out of Valve's Steam Linux Runtime 3.0 "Sniper" SDK image for arm64
(`registry.gitlab.steamos.cloud/steamrt/sniper/sdk/arm64`), pinned by digest. Nothing of that image runs, so nothing is emulated and the compile is as fast as
for the PC.

- The program needs glibc 2.30 or older; Sniper has 2.31.
- Sniper's own C++ library is GCC 10's, too old for this code. The SDK also has GCC 14's, which is linked into the
  program (`-static-libstdc++`).
- From the runtime it loads `libpng16`, `libz`, `libfreetype`, `libgcc_s` and the C library, and at run time what SDL3
  and Dawn open themselves: Vulkan, X11, audio.
- SDL3 is built without Wayland: Steam shows a game as an X11 window, and Sniper's Wayland library is older than the
  code a current `wayland-scanner` writes.
- The processor target is `cortex-a77`, as on the Quest. The Steam Frame's processor is newer.

## Putting it on the headset

These steps are [Valve's](https://partner.steamgames.com/doc/steamhardware/steamframe/loadgames), not tried here.

1. On the headset: **Settings > System > Developer Mode**, then **Settings > Developer > Pair new host**.
2. On the PC, start Valve's **Devkit Client**, register the headset on the **Devkits** tab and confirm on the headset.
3. Under **Title Upload**: a name, **Local Folder** `build\frame-out`, **Start Command** `ViiSportsResort`, **Runtime**
   *Steam Linux Runtime 3.0 ARM64 (Sniper)*.
4. **Upload**, then **Start**. The game is also in the headset's library under **Non-Steam** as *Devkit Game: (the name)*.

Saves and settings are in `UserData` inside the uploaded folder. An upload sends `build\frame-out` again, with its
`Config.toml`; whether it leaves saves made on the headset alone has not been tried, so copy `UserData` off the headset first.

The log is `UserData/Logs/base_*/console.log` in the uploaded folder. The first lines to look for are
`OpenXR Vulkan requirements` and `OpenXR Vulkan swapchains ready`.

## As one file (AppImage)

```powershell
powershell -ExecutionPolicy Bypass -File tools\frame_build.ps1 -AppImage
```

also writes `build\ViiSportsResort-aarch64.AppImage`: the program, its resources, the fonts and the disc in one file of
about 1 GB. `-NoBuild -AppImage` packs an existing `build\frame-out` again without compiling. Like the folder, it has
your game data in it and is not something to share.

Copy it to the headset, make it executable (`chmod +x`; a Windows drive keeps no such mark) and start it from Desktop
Mode, or add it to Steam as a non-Steam game. SteamVR has to be running. It differs from the folder in one way: an
AppImage cannot be written to, so saves, settings and logs are in `~/.local/share/ViiSportsResort`, where the first
start puts a `Config.toml`.

For the Devkit Client the folder is the better form. An AppImage mounts itself with FUSE, which a Steam Linux Runtime
container may not allow; `--appimage-extract-and-run` works without it but unpacks the whole file at every start.

Checked: an AppImage of the build without the game unpacks and starts in Valve's arm64 Sniper image under emulation
(with `--appimage-extract-and-run`, and three marker bytes of its header cleared, which the emulator trips over and a
real arm64 processor does not). A real one with the game has been made (813 MB) but not run. Not checked: anything on a headset.

## What is different from the PC version

| | |
| --- | --- |
| Graphics binding | The PC's: OpenXR creates Dawn's Vulkan device (`XR_KHR_vulkan_enable2`), and the eyes are copied on that device into the headset's images. `openxr_vulkan_win32.cpp` and `vulkan_win32_interop.cpp` keep their names but are not Windows-only any more |
| Dawn | Linked statically, as on the Quest, so its entry points are called directly instead of being looked up in a DLL |
| Clock | `XR_KHR_convert_timespec_time` instead of the Windows performance counter |
| Controllers | The Touch bindings. SteamVR presents the Steam Frame's controllers as Touch controllers unless a program asks for `XR_VALVE_frame_controller_interaction`, which this one does not, so the buttons are where they are on a Quest |
| Settings | `tools/frame_config.toml`: the Quest's values, with 72 Hz and no desktop mirror. None is measured |

Not there yet: foveated rendering (the Quest's fragment density maps are compiled for Android only; the Steam Frame's eye
tracking would allow it to follow the gaze), the Steam Frame's own buttons, and a way to build without Docker or from the desktop builder.

## Why not the Android app

The Steam Frame also runs Android apps, in a container Valve calls Lepton. But [Wiicompiled_VR_Frame](https://github.com/mitch030504/Wiicompiled_VR_Frame), a port of the same
runtime to the Steam Frame, reports that its Android build starts in VR and shows no picture: Lepton's Vulkan driver
has no `AHardwareBuffer` or file-descriptor sharing of images, which the Quest's eye hand-over between two Vulkan devices
needs. Its native SteamOS build is the one that works, with the same-device binding used here. None of its code is in
this repository.

The Quest app's direct presentation (`[vr] direct_presentation`) does not share images and might work in Lepton. It
has not been tried.
