# Playing: setup and controls

::: danger Written entirely by AI
AI-written software that moves the view and asks you to swing your arms. Clear your play space, wear the wrist
straps, and stop if the motion makes you unwell.
:::

If you do not have the game yet, make it with the [desktop builder](/guide/builder).

Start your OpenXR runtime (SteamVR, Meta Quest Link, ...), put the headset on and start
`ViiSportsResort.exe`. The game only runs in VR: without a headset it shows a message and closes. Menus appear as a floating screen; sports put you in first person. The desktop window
mirrors the left eye; to film it, see [Recording the game](/guide/recording). The builder's [Play page](/guide/builder#play) can start it too.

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

With `controller_mode = "gamepad"` (**VR** tab), the settings panel opens with a click of both thumbsticks instead of **Y**, and the
game's rumble is off.

Every teleport, snap turn and recenter blinks the view black for a moment.

## Settings (`UserData\Config.toml`)

| Key | Meaning |
| --- | --- |
| `[paths] dvd_root` | Another extracted disc; without it the game uses the `disc` folder next to it |
| `[vr] frame_interpolation_fps` | `1` draws a new image for every headset refresh, between the game's 60 frames a second; `0` turns that off. On by default on the PC, off on the Quest. |
| `[vr] refresh_rate` | The headset's refresh rate in Hz; `0` leaves it to the headset |
| `[vr] render_scale` | Headset resolution, `0.25` to `2.0` |
| `[vr] antialiasing` | `true` smooths edges in the headset (4 samples per pixel), so thin things far away shimmer less; `false` saves graphics card time. On by default on the PC |
| `[vr] mirror_view` | What the desktop window shows: `left`, `right`, `both`, `normal` or `none` |
| `[vr] recording_mode` | `true` sets the desktop window up for [recording](/guide/recording#recording-mode): one eye's view in 16:9, and less work for the graphics card. PC only |
| `[vr] recording_height` | Which part of the view the recording shows, `-1.0` (lower) to `1.0` (higher) |
| `[vr] recording_steady` | `true` evens out small head movements in the recording |
| `[audio] volume`, `muted` | Volume from `0.0` to `1.0`, and mute |
| `[video] show_fps` | Frame rate in the desktop window |
| `[game] us_text` | American text, if you [added it](/guide/builder#american-english-text) |

All but `dvd_root`, `antialiasing` and `recording_height` can also be changed on the builder's [Play page](/guide/builder#play).

There is no in-game menu for the [opinionated changes](/sports/) yet; they are always on in VR.

## Comfort

Some sports move the view a lot. **Skydiving**, **Pickup Game** and **Island Flyover** can cause strong nausea. If you are new to VR,
start with Archery, Bowling, Golf or Table Tennis, where you mostly stand still.

## Reporting a problem

[Open an issue](https://github.com/meponderR/ViiSportsResort/issues/new/choose) and say which sport and mode, which headset, PC or Quest, and which version (the builder
shows it at the bottom left). On a PC, add the newest `UserData\Logs\base_*\console.log`, after checking it for file paths you would
rather not share. Never attach your disc image, fonts, the finished game or `ViiSportsQuest.apk`.
