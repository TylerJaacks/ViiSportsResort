# Recompilation and runtime

## Built on other people's work

Full list on the [Credits](/about/credits) page.

| Project | What it provides |
|---|---|
| [WiiCompiled](https://github.com/patchzyy/wiicompiled) / [WiiCompiled VR](https://github.com/iChris4/Wiicompiled_VR) | PowerPC-to-C++ translator, Wii runtime, OpenXR layer |
| [ResortCompiled](https://github.com/redluigi323/ResortCompiled) | The *Wii Sports Resort* port and its HLE adaptations |
| [aurora](https://github.com/encounter/aurora) on [Dawn](https://dawn.googlesource.com/dawn) | GameCube / Wii GX rendering on Vulkan |
| [doldecomp/ogws](https://github.com/doldecomp/ogws) | *Wii Sports* decompilation, used for structure only |

## Static recompilation

A .NET translator reads `main.dol` from your disc and emits C++ for every reachable function, starting at
`0x80006310`. The C++ is split into shards and compiled with Clang. Guest memory, the Wii OS, disc, audio and
input are provided by a native runtime.

Two translator changes matter for this game: call targets outside the image (such as `bla 0x60`,
`__OSDBJump`) are skipped, and jump-table detection bounds its indices.

The runtime was inherited from a *Mario Kart Wii* port. Its hook addresses were re-keyed to `RZTP01` with a
verified address map, and unmapped hooks were disabled rather than guessed.

## Hooking the game

- **Native override** (`PPC_NATIVE_OVERRIDE`): replace a guest function.
- **Wrapper**: run native code around the translated original.
- **Entry observer** (`entry_observer` in `projects/wsr/recomp.yml`): be told when a function runs. Adding one
  needs a re-translation.

One trap: the translator inlines small leaf functions into their callers, so a wrapper on one of them never
runs. Check how the caller's generated file reaches the address before hooking it.

## The virtual Wii Remote

`resort_wiimote_kbm.cpp` builds Wii Remote + MotionPlus samples (the KPAD level) from the OpenXR controller
pose and velocity, or from keyboard, mouse and gamepad.
