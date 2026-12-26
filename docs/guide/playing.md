# Playing: setup and controls

::: danger Written entirely by AI
AI-written software that moves the view and asks you to swing your arms. Clear your play space, wear the wrist
straps, and stop if the motion makes you unwell.
:::

If you do not have the game yet, make it with the [desktop builder](/guide/builder).

Start your OpenXR runtime (SteamVR, Meta Quest Link, ...), put the headset on and start
`ViiSportsResort.exe`. The game only runs in VR: without a headset it shows a message and closes. Menus appear as a floating screen; sports put you in first person. The desktop window
mirrors the left eye. The builder's [Play page](/guide/builder#play) can start it too.

## Controls common to every sport

Button names are for Meta Touch controllers.

| Controller            | Wii Remote                     | Notes                                             |
| --------------------- | ------------------------------ | ------------------------------------------------- |
| Right controller pose | Wii Remote position and motion |                                                   |
| Right controller aim  | Pointer                        | For menus                                         |
| **A**                 | A                              |                                                   |
| Right trigger         | B                              |                                                   |
| Right grip            | B                              | In some sports only; see each page                |
| **B**                 | Recenter                       | Inside sports                                     |
| **X**                 | −                              |                                                   |
| Left **Menu**         | +                              | Pause                                             |
| **Y**                 | Settings panel                 | ViiSports' own panel                              |
| Left trigger          | Z                              |                                                   |
| Left grip             | −                              | Not in Golf, Basketball or first-person Swordplay |
| Left stick            | Nunchuk stick / D-pad          | Walking in several sports                         |
| Right stick           | 1 / 2                          | Snap turn in several sports; see each page |

Every teleport, snap turn and recenter blinks the view black for a moment.

## Settings (`UserData\Config.toml`)

| Key                            | Meaning                                                                                                                                                                                                                                                             |
| ------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `[paths] dvd_root`             | Another extracted disc; without it the game uses the `disc` folder next to it                                                                                                                                                                                       |
| `[vr] frame_interpolation_fps` | `1` draws a new image for every headset refresh, between the game's 60 frames a second; `0` turns that off. On by default on the PC. A game from builder 0.2.1 or older jitters with `1`: rebuild it. A `Config.toml` made by 0.2.2 has `0`: set it to `1` yourself |
| `[vr] refresh_rate`            | The headset's refresh rate in Hz; `0` leaves it to the headset                                                                                                                                                                                                      |
| `[vr] render_scale`            | Headset resolution, `0.25` to `2.0`                                                                                                                                                                                                                                 |
| `[vr] antialiasing`            | `true` smooths edges in the headset (4 samples per pixel), so thin things far away shimmer less; `false` saves graphics card time. On by default on the PC                                                                                                          |
| `[vr] mirror_view`             | What the desktop window shows: `left`, `right`, `both`, `normal` or `none`                                                                                                                                                                                          |
| `[audio] volume`, `muted`      | Volume from `0.0` to `1.0`, and mute                                                                                                                                                                                                                                |
| `[video] show_fps`             | Frame rate in the desktop window                                                                                                                                                                                                                                    |
| `[game] us_text`               | American text, if you [built it](/guide/building#optional-american-english-text) manually                                                                                                                                                                                    |

All but `dvd_root` and `antialiasing` can also be changed on the builder's [Play page](/guide/builder#play).

There is no in-game menu for the [opinionated changes](/sports/) yet; they are always on in VR.

## Logs

`UserData\Logs\base_*\console.log`. Include the newest one in a bug report, after checking it for file paths
you would rather not share.
