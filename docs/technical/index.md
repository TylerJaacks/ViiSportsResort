# Wii Sports Resort, from the inside

::: danger Written entirely by AI
These findings were worked out by AI agents from the binary, the translated code and headset logs, and written
up by one. Addresses were checked before being hooked; the *explanations* can still be wrong. All apply to PAL
`RZTP01` Rev 0.
:::

What this project learned about the game while putting it in VR.

## Shape of the game

*Wii Sports Resort* is one `main.dol` built on Nintendo's usual libraries: **NW4R** (`g3d` models, `lyt`
layouts, `snd`, `ef` effects), **EGG** (scene management, capture textures, effects), an **RP** layer shared
with *Wii Sports*, and per-sport code under `Sp2`. Each sport is a scene, created by ID through one factory.

The symbol map in `projects/wsr/MAP.txt` names library code well and game code patchily: around 34,000
functions translate, but several sports' ranges have no names at all. Those were found from vtables, asset path
strings and jump tables.

## Scenes and sports

| ID  | Directory  | Sport                                            | VR                     |
| --- | ---------- | ------------------------------------------------ | ---------------------- |
| 0–3 | —          | Boot, save data, title, Mii select               | [Menus](/sports/menus) |
| 4   | `SwfScene` | [Swordplay](/sports/swordplay/)                  | Yes                    |
| 5   | `JskScene` | [Power Cruising](/sports/power-cruising/) | New; felt good in a headset |
| 6   | `ArcScene` | [Archery](/sports/archery/)                      | Yes |
| 7   | `FldScene` | [Frisbee Dog](/sports/frisbee/dog)               | Yes                    |
| 8   | `BskScene` | [Basketball](/sports/basketball/)                | Yes                    |
| 9   | `BwlScene` | [Bowling](/sports/bowling/)                      | Yes                    |
| 10  | `CanScene` | [Canoeing](/sports/canoeing/) | New; felt good in a headset |
| 11  | `PngScene` | [Table Tennis](/sports/table-tennis/)            | Yes                    |
| 12  | `JskScene` | [Wakeboarding](/sports/wakeboarding/) (shares Power Cruising's directory) | Playable |
| 13  | `PlnScene` | [Air Sports: Island Flyover](/sports/air-sports/island-flyover) | New; felt good in a headset |
| 14  | `GlfScene` | [Golf](/sports/golf/)                            | Yes                    |
| 15  | `DglScene` | [Frisbee Golf](/sports/frisbee/golf)             | Yes                    |
| 16  | `BicScene` | [Cycling](/sports/cycling/) | New; felt good in a headset |
| 17  | `OmkScene` | [Air Sports: Skydiving](/sports/air-sports/skydiving) (the opening is skipped) | Playable, parked; can cause strong nausea |

The table lives at `0x80665AF0` (28 entries of 28 bytes); IDs 18–27 are debug and test scenes. The
construct-by-ID switch is `0x8022E6B0`, through the jump table at `0x806B8900`.

## Scale is not constant

| Sport                    | World units per metre    | How it was found                                                |
| ------------------------ | ------------------------ | --------------------------------------------------------------- |
| Swordplay, Golf, Bowling | 10                       | Sword and ball model sizes, lane length                         |
| Basketball               | about 11.5 from the ring | The VR view is scaled to the Mii's eye height instead           |
| Table Tennis             | 12 in plan               | The table is only 5.95 units tall, so it is squashed vertically |

ViiSports scales each sport so the Mii's eye height (about 12 units) equals your real eye height.

## How sports are written

The sports share a scene base and then go their own way, but a few patterns repeat:

- **State machines** as tables of enter / update / exit member pointers. Skipping a phase (a replay, a practice
  swing) usually means changing the wanted state, not patching code.
- **Waits on presentation.** Wipes and HUD animations gate gameplay. Removing Basketball replays stopped the
  shot clock resetting, because the HUD was waiting for the replay state to happen.
- **Gesture analysers.** MotionPlus input goes through sport-specific recognisers (Bowling's can cancel a throw
  if B is released too early). Feeding them a plausible remote is harder than bypassing them.
- **Camera-driven culling**, in several independent layers. See [discoveries](./discoveries).

## Where to go next

- [Recompilation and runtime](./recompilation)
- [How the VR layer works](./vr)
- [Discoveries](./discoveries)
- [Hooks and scene IDs](./hooks)
- The full run-by-run log, `NOTES.md`, at the root of the repository
