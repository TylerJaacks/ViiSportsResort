<p align="center"><img src="docs/public/branding/banner.svg" alt="ViiSports Resort" width="720"></p>

# ViiSports Resort

> [!WARNING]
> **This project is entirely written by AI.** The code and documentation were written by AI coding agents, directed
> and headset-tested by one person, **meponder**. No human has reviewed the code. Expect bugs and rough edges.

An unofficial, native, pure-Vulkan PC port of **Wii Sports Resort** (PAL `RZTP01`, Rev 0) built by static
recompilation, with OpenXR VR: stereo rendering, a first-person view and tracked motion controls in place of the
Wii Remote.

**You need your own copy of the game.** This repository contains no disc image, `main.dol`, assets, fonts or
translated game code. Not affiliated with or endorsed by Nintendo.

| Sport                                     | State                                            |
| ----------------------------------------- | ------------------------------------------------ |
| Swordplay (Duel, Speed Slice, Showdown)   | Signed off; newer changes partly untested        |
| Golf                                      | Signed off; newer changes partly untested        |
| Table Tennis (Match, Return Challenge)    | Playable; shadow glitch open                     |
| Frisbee (Dog, Golf)                       | Playable, still being tuned                      |
| Basketball (3-Point Contest, Pickup Game) | Playable; latest fixes untested                  |
| Bowling (10-Pin, 100-Pin)                 | 10-Pin works well; latest 100-Pin fixes untested |
| Archery                                   | Playable; good in the last headset run           |
| Wakeboarding                              | Playable                                         |
| Power Cruising, Cycling                   | New; felt good in a headset, whole races not checked |
| Canoeing                                  | New; played in a headset, one ride stuttered     |
| Air Sports (Skydiving, Island Flyover)    | Skydiving parked, can cause strong nausea; Island Flyover new, felt good |

## Documentation

The docs are at **<https://meponderr.github.io/ViiSportsResort/>**. They are a [VitePress](https://vitepress.dev) site in
[`docs/`](docs/), which you can also run yourself:

```powershell
npm install --prefix docs
```

```powershell
npm run dev --prefix docs
```

- [Goal of the project](docs/about/goal.md)
- [How to build](docs/guide/building.md)
- [The desktop builder, launcher and Mii manager](docs/guide/builder.md)
- [Playing: setup and controls](docs/guide/playing.md)
- [Sports: changes from vanilla, controls, opinionated changes](docs/sports/index.md)
- [Technical writeup](docs/technical/index.md)

[NOTES.md](NOTES.md) is the engineering log and [AGENTS.md](AGENTS.md) the guide for AI agents.

## Credits

- **[mii-creator](https://github.com/AnonymousUser98/mii-creator)** and its authors: the Mii editor the desktop
  builder downloads and embeds. It is not part of this repository.
- **[Tauri](https://tauri.app)**: the desktop builder's window (MIT or Apache-2.0).
- **[WiiCompiled](https://github.com/patchzyy/wiicompiled)** and **[WiiCompiled VR](https://github.com/iChris4/Wiicompiled_VR)**:
  the static recompiler, the Wii runtime and the OpenXR layer this project is built on (GPL-3.0).
- **[ResortCompiled](https://github.com/redluigi323/ResortCompiled)**: the Wii Sports Resort port and HLE
  adaptations (GPL-3.0).
- **[mario-kart-wii-VR-port](https://github.com/heurazy/mario-kart-wii-VR-port)** and
  **[Wiicompiled VR PLUS](https://github.com/heurazy/Wiicompiled_VR-PLUS)** by heurazy: hand meshes, the cockpit overlay
  renderer and camera modes (GPL-3.0).
- **[aurora](https://github.com/encounter/aurora)**: the GX rendering backend (MIT), on
  **[Dawn](https://dawn.googlesource.com/dawn)** (Vulkan).
- **[Dolphin Emulator](https://github.com/dolphin-emu/dolphin)**: the free DSP coefficient ROM and the default
  WiiConnect24 bootstrap tree bundled with the runtime.
- **[doldecomp/ogws](https://github.com/doldecomp/ogws)**: Wii Sports decompilation, used as a structural reference.
- Everything else, with its license: [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

## License

GPL-3.0, see [LICENSE](LICENSE), as required by the GPL-3.0 projects it is derived from. aurora and the bundled
third-party libraries keep their own licenses.
