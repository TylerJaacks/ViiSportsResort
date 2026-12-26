# Credits

ViiSports Resort exists because of other people's work. None of the projects below are affiliated with it or
endorse it, and its mistakes are its own.

## WiiCompiled

**[WiiCompiled](https://github.com/patchzyy/wiicompiled)**, by patchzyy and its contributors, is the foundation:
the static recompiler that turns the game's PowerPC code into C++, and the Wii runtime that code runs on. It was
made for *Mario Kart Wii*.

**[WiiCompiled VR](https://github.com/iChris4/Wiicompiled_VR)**, by iChris4 and its contributors, adds the OpenXR
stereo rendering that ViiSports' VR layer is built on.

## heurazy's VR ports

**[mario-kart-wii-VR-port](https://github.com/heurazy/mario-kart-wii-VR-port)** and
**[Wiicompiled VR PLUS](https://github.com/heurazy/Wiicompiled_VR-PLUS)**, by heurazy, are where the hand meshes, the
cockpit overlay renderer and the camera modes come from.

## ResortCompiled

**[ResortCompiled](https://github.com/redluigi323/ResortCompiled)**, by redluigi323 and its contributors, brought
WiiCompiled to *Wii Sports Resort*: the porting pipeline and the adaptations of the Wii system functions to this
game. ViiSports' port starts from that work.

## Also used

| Project | What it provides |
|---|---|
| [aurora](https://github.com/encounter/aurora) (MIT) | The GX rendering backend |
| [Dawn](https://dawn.googlesource.com/dawn) | The Vulkan layer under aurora |
| [decomp-toolkit](https://github.com/encounter/decomp-toolkit) | Disc extraction and analysis |
| [Dolphin Emulator](https://github.com/dolphin-emu/dolphin) | The free DSP coefficient ROM and the default WiiConnect24 bootstrap files |
| [doldecomp/ogws](https://github.com/doldecomp/ogws) | *Wii Sports* decompilation, used as a structural reference |
| [mii-creator](https://github.com/AnonymousUser98/mii-creator) | The Mii editor the [desktop builder](/guide/builder) downloads and embeds; not part of this repository |

Everything else, with its licence, is listed in
[THIRD-PARTY-NOTICES.md](https://github.com/meponderR/ViiSportsResort/blob/main/THIRD-PARTY-NOTICES.md).

## Licence

ViiSports Resort is GPL-3.0, as the GPL-3.0 projects it is derived from require, WiiCompiled and ResortCompiled
among them.
