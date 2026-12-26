<p align="center"><img src="docs/public/branding/banner.svg" alt="ViiSports Resort" width="720"></p>

# ViiSports Resort

> [!WARNING]
> **This project is entirely written by AI**, directed and headset-tested by one person, **meponder**. No human has reviewed
> the code. Expect bugs and rough edges.

An unofficial VR port of **Wii Sports Resort** for PC VR and Quest. You play in first person, and your controllers are the
sword, club, paddle or ball. It is a native Vulkan and OpenXR program made by static recompilation, not an emulator.

**You need your own copy of the game** (PAL `RZTP01`, Rev 0). No game files are included.

**[Documentation](https://meponderr.github.io/ViiSportsResort/)** · **[Controls](https://meponderr.github.io/ViiSportsResort/guide/playing)** · **[Status of every sport](https://meponderr.github.io/ViiSportsResort/sports/)**

## Quick start

The **desktop builder** is a Windows app that makes the game from your disc image and starts it.

1. Get the builder. There is no [release](https://github.com/meponderR/ViiSportsResort/releases) yet; until then, sign in to GitHub
   and take an untested [dev build](https://github.com/meponderR/ViiSportsResort/actions/workflows/release.yml?query=branch%3Amain+is%3Asuccess):
   open the newest run and look under **Artifacts**.
2. Unpack it to a short path such as `C:\ViiSports` and start `ViiSportsBuilder.exe`.
3. On **Build**, choose your disc image, add your Wii's two font files and press **Build**. To play without a PC, choose
   **Quest** at the top first.
4. On **Miis**, make your own Mii.
5. Start your headset's OpenXR runtime and press **Play**.

The [full quick start](https://meponderr.github.io/ViiSportsResort/guide/builder#quick-start) lists everything you need. To work on the code, see
[Manual building](https://meponderr.github.io/ViiSportsResort/guide/building).

## What works

Swordplay, Golf, Table Tennis, Frisbee, Basketball, Bowling, Archery, Wakeboarding, Power Cruising, Canoeing, Cycling and Air
Sports can all be played in VR, some better than others. Skydiving can cause strong nausea.
[See the state of each](https://meponderr.github.io/ViiSportsResort/sports/).

## Credits

Built on [WiiCompiled](https://github.com/patchzyy/wiicompiled), [WiiCompiled VR](https://github.com/iChris4/Wiicompiled_VR),
[ResortCompiled](https://github.com/redluigi323/ResortCompiled), [heurazy's VR ports](https://github.com/heurazy/Wiicompiled_VR-PLUS)
and [aurora](https://github.com/encounter/aurora). See the [credits](https://meponderr.github.io/ViiSportsResort/about/credits) and
[third-party notices](THIRD-PARTY-NOTICES.md) for everyone whose work is used.

## License

[GPL-3.0](LICENSE). Third-party parts keep their own licenses. Not affiliated with or endorsed by Nintendo.
