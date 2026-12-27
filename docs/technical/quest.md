# Quest standalone

The Quest version (`org.viisports.quest`) is an Android arm64 Vulkan build from the same code as the PC version. It runs on
Quest 3, but often below 60 fps, and Golf has shading problems. Measured on 2026-12-25: Table Tennis and Swordplay ran close to 60 fps, Bowling and Archery between 40 and 50, Basketball below 40 with
freezes of several seconds. What is planned next is in the [Quest plan](./quest-plan).

## Building it

The released desktop builder [makes the app](/guide/builder#for-quest) without any of what follows. From a clone, on Windows,
you need:

- the extracted disc and translated code from the [manual PC build](/guide/building), and the two font files in
  `build/out`. Compiling the PC version is not needed; the libraries are downloaded to `build/quest-deps`
- [Android Studio](https://developer.android.com/studio), whose Java is used, and in its SDK Manager **NDK 29.0.14206865**
  and **CMake 4.1.2** (tick *Show Package Details*)
- `SDL3-3.4.4.aar` in `src/android/app/libs`; it is inside `SDL3-devel-3.4.4-android.zip` from
  [SDL's 3.4.4 release](https://github.com/libsdl-org/SDL/releases/tag/release-3.4.4)
- to install it, a headset in developer mode, connected over USB, with USB debugging allowed in the headset

In the [desktop builder](/guide/builder), choose **Quest** on the Build page, tick what to do on the headset and press
**Build**. Or by hand, first Dawn (once):

```powershell
powershell -ExecutionPolicy Bypass -File tools\build_dawn_quest.ps1
```

then the APK, installed and with the game data copied:

```powershell
powershell -ExecutionPolicy Bypass -File tools\quest_build.ps1 -Install -PushData
```

Afterwards start **ViiSports Resort** from the headset's *Unknown sources*. Later builds only need `-Install`. The first start after an install compiles the shaders
and counts them down on the screen in front of you; the controllers work when it is done. The APK is
`src/android/app/build/outputs/apk/debug/app-debug.apk`.

`-PushData` copies your extracted disc and save data to your headset. It is a personal sideload build; an APK
you build is not something to share.

## The Quest kit in the released builder

`python tools/quest_kit.py` runs the build above with an empty stand-in for the game, in `build/quest-kit`, and takes it
apart into `tools/quest-kit` (126 MB, not in the repository),
which `tools/package_builder.py` puts in the release:

- `o/`: our own code and all libraries as compiled objects, without debug information
- `kit.json`: the flags for the translated game, the link order, and a hash of the sources it was made from. The packager
  refuses a kit from other sources
- `ViiSportsQuest.apk`: the app without `libmain.so` and fonts, not signed
- `licenses/`

This needs no disc, translated code or fonts, so [GitHub Actions](/guide/building#with-github-actions) can do it.

It stops if translated code, fonts or a path of this computer would be in it. The builder (`quest_build.rs`, `ndk.rs`, `apk.rs`
in `src/builder/core/src`) then compiles the game with the same LLVM-MinGW clang that makes the Windows version, against NDK
headers and libraries that it cuts out of Google's archive, links with `ld.lld`, and packs and signs the app itself.

## What was learned

- Aurora encoding on the GX thread is the bottleneck: the game thread waits on `GXDrawDone`.
- A static texture cache that never pruned ran the headset out of memory over several scenes.
- Golf's wrist map is redrawn every fourth frame on Quest to save draw calls.
