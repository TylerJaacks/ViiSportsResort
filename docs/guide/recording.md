# Recording the game

On a PC, record the desktop window with [OBS Studio](https://obsproject.com/) or a similar program. On a standalone Quest, use the
headset's own recorder. VR already keeps the graphics card busy, so most of this page is about leaving it some room.

## Quick setup with OBS

1. Close OBS, right-click it and choose **Run as administrator**. It can then ask Windows for priority on the graphics card.
   To do this every time, open the properties of the OBS shortcut and tick **Run this program as an administrator** under **Compatibility**.
   To check it, open **Help → Log Files → View Current Log**: near the top it must say `Running as administrator: true`.
2. Put your headset on, start the game and wait for the menu.
3. Turn on [**Recording mode**](#recording-mode): press left **Y** in the headset, or **F10** on the keyboard, and open the **VR** tab.
4. In OBS, add a **Game Capture** source, set its mode to **Capture specific window** and pick `ViiSportsResort.exe`.
5. Use the [settings below](#obs-settings), then record a minute **in a sport**, not in the menus, and
   [check it for skipped frames](#check-for-skipped-frames).

Run one capture of the game at a time, and remove or disable Display Capture in that scene.

## Recording mode

One switch that sets the game up for a recorder. It is on the **VR** tab of the game's settings panel, on the builder's
[Play page](/guide/builder#play), and in [`Config.toml`](/guide/playing#settings-userdata-config-toml) as `[vr] recording_mode`.

- **The window becomes 16:9**, 1920x1080 if your display has room for it, and is filled with one eye's view. In OBS it fits a
  1080p canvas without cropping.
- **The extras stay out:** the headset's settings panel and the frame rate do not show in the window.
- **The graphics card gets less to do**, so that OBS gets its turn: the headset's resolution drops to 80% of your setting and at most 72
  new frames a second are drawn. The picture in the headset is a little softer until you turn it off.

Two more settings appear below it in the panel:

| Setting | What it does |
| --- | --- |
| **Picture height** | Your view is taller than a video. 0% records straight ahead; lower shows more of your hands. `[vr] recording_height`, from `-1.0` to `1.0` |
| **Steady picture** | Evens out small head movements in the video and shows a little less at the edges. The headset is not affected. `[vr] recording_steady` |

Turn it on before you start recording, because the window changes size. It stays on until you turn it off, also the next time you play.

## Choose what the window shows

With Recording mode on, the window shows the left eye, or the right one if you chose `right` here. The rest of this section is for
recording without it.

Set it with **Desktop view** in the game (**F10** on the keyboard), on the builder's [Play page](/guide/builder#play), or with
`[vr] mirror_view` in [`Config.toml`](/guide/playing#settings-userdata-config-toml).

| Setting | The window shows | Good for |
| --- | --- | --- |
| `left` (default) or `right` | What that eye sees in the headset | Most videos |
| `both` | Both eyes side by side | 3D videos |
| `normal` | The game's own flat view, without your first-person view | Comparing with the original; costs extra graphics card time |
| `none` | Black | Playing without recording |

The menus always show the game's flat picture.

### Shape and size

An eye's picture is close to square, and in VR the window keeps that shape. The recording is only as sharp as the window, which
starts small, so drag it larger. For a 16:9 video, make the source fill the width of the
OBS canvas and let the top and bottom fall outside it. Scores and hands low in your view can be cut off, so check the framing in the sport
you will record.

Resize the window before you start recording: OBS has to restart its capture at each new size.

## OBS settings

Starting values for an NVIDIA card. In **Settings → Output**, first set **Output Mode** to **Advanced** and open the **Recording** tab:
Simple mode does not show look-ahead or multipass, and its recording presets can turn both on. Resolution and frame rate are in
**Settings → Video**. Raise the values one at a time once a test recording is clean.

| Setting | Start with | Why |
| --- | --- | --- |
| Output resolution | 1920x1080 | 1440p has 78% more pixels to encode |
| Frame rate | 60, or 30 if frames are still skipped | The game runs at 60 |
| Encoder | NVIDIA NVENC, or your card's own hardware encoder | Leaves the processor to the game |
| Preset | P3 or lower | Higher presets need more of the card |
| Look-ahead | Off | Uses the part of the card that draws the game |
| Multipass | Off | Encodes each frame in one go |
| Rate control | CQP, with CQ level 20 | Keeps the quality even. Lower numbers look better and make larger files |
| Recording format | Hybrid MP4 | Survives a crash like MKV, and video editors open it |

In Simple mode, do not leave **Recording Quality** on **Same as stream**: that records at the low bitrate meant for streaming, which turns
grass, sand and fast turns blocky. **High Quality, Medium File Size** is a good start.

If your editor cannot open an MKV recording (Premiere Pro says "We were unable to open the file on disk"), the recording is usually fine:
**File → Remux Recordings** in OBS makes an MP4 of it in seconds, without losing quality.

Virtual Desktop, Quest Link and Steam Link also encode video for the headset, on the same card as your recording.

## If the recording stutters

A recording can drop to a few frames a second in sports while the headset still looks fine. The menus are one flat picture, but
a sport draws two large pictures for every headset frame and can leave nothing for the recorder.

### Check for skipped frames

In OBS, open **View → Stats** while you play a sport:

| Rising number | Meaning | Try |
| --- | --- | --- |
| Skipped frames due to encoding lag | The encoder cannot keep up | Run OBS as administrator, then the lighter OBS settings above |
| Frames missed due to rendering lag | OBS gets too little graphics card time | Run OBS as administrator, then the lighter game settings below |

OBS also writes the totals at the end of each recording to its log (**Help → Log Files**).

### Make the game lighter

Turn on [Recording mode](#recording-mode) first. If that is not enough, change one thing at a time, in this order:

1. **Lower the headset's refresh rate** to 72 Hz. With Virtual Desktop or SteamVR, set it there; `[vr] refresh_rate` works only with Meta's own runtime.
2. **Lower the headset resolution** with **Render resolution** in the game's settings panel, or `[vr] render_scale`. 80% (`0.8`) draws
   about a third fewer pixels. The panel changes it at once.
3. **Turn off smooth edges** with `[vr] antialiasing = false`, then restart. Thin things far away shimmer more.
4. **Turn off frame interpolation** with `[vr] frame_interpolation_fps = 0`. This saves a lot, but movement in the headset is less smooth, so
   keep it for last.

Close other programs that use the graphics card too, such as a browser playing video. If recording still costs too much, a capture
card in a second PC, showing the game window full screen, takes the encoding off the gaming PC.

## Sound and microphone

The game plays through the device your headset software selects, which can change when the headset connects. In OBS, turn on
**Capture Audio** in the Game Capture source to follow the game itself, and then mute **Desktop Audio**, or the game is recorded
twice. Record your microphone on its own track so you can adjust it later.

## Recording on a Quest

The standalone app has no desktop window. Use the headset's **Camera** app or its recording shortcut; its settings offer other shapes, frame rates and
qualities. Recording costs speed, and [several sports already run below 60 fps on Quest](/technical/quest), so the PC version is the better choice for videos.

## Tips for a good video

- **Move your head slowly.** Viewers see every small turn, and quick ones are tiring to watch. **Steady picture** helps with the small ones.
- **Recenter before you start** (**B** in a sport), so the horizon and your position are right from the first second.
- **Hide the extras:** without Recording mode, leave `[video] show_fps` off and close the settings panel, or they end up in the picture.
- **Pick calm sports for a first video.** Archery, Bowling, Golf and Table Tennis keep the view steady.
- **Say what it is.** Viewers should know this is an unofficial, AI-written port, and that they need their own disc.
- **Mind the rights.** The game, its pictures and its music belong to Nintendo, and a video site can apply its own rules to them.
