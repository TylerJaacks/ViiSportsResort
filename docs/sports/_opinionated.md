| Change | Vanilla behaviour | Why | Toggle candidate |
|---|---|---|---|
| **The view blinks black on every teleport**, small ones, snap turns and recenters too | No headset; the camera cuts or moves | User request, comfort | No |
| **Scene and hole changes in the sports go through black; no white-outs and no picture wipes** | White or black fades, and wipes made from a copy of the screen | User request. The copy showed the flat game camera on a plane in front of the player. | No |
| **No replays in VR** (Golf, Table Tennis, Swordplay, Basketball) | Replays after shots, points and ring-outs | Replays are buggy in VR in every sport: Golf softlocked, and Table Tennis replays showed the player's own Mii and broken overlays. A replay from a fixed camera also makes less sense when you are standing in the scene. | Yes |
| **No end-of-point screen wipe in VR** (Table Tennis, Swordplay) | At the end of a point or round, the game copies the picture on screen and fades it out | In VR that copy lands on the flat overlay plane as a fading picture from the game camera, with your own Mii in it. The view now cuts straight to the next serve or round. | No |
| **No safety page before a sport** (every sport) | While a sport loads, a page tells you to watch out for people and objects around you and waits for A | User request. In Golf it had become a black screen that still waited for A. | No |
| **World scaled to the player** (Mii eye height = your real eye height) | Fixed Mii-sized world | Your eyes sit at the Mii's eyes, so the table, ring and lane are at a natural height for you. | Maybe |
| **Thumbstick walking and snap turning** | The game moves your Mii, or it stands still | Room-scale play plus a thumbstick for longer moves. | Speed: yes |
| **American English text and units**: ft., yd. and mph; both golf games convert, other sports show the same number under the American label, as the American game does | PAL English text, metres and m/s | User: "the PAL english ones use some weird naming"; "use the American ft" | Yes: `[game] us_text` |
| **Smooth edges in the headset**: 4 samples per pixel (PC) | One sample per pixel | Without it, thin things far away shimmer as your head moves | Yes: `[vr] antialiasing` |
| **The desktop window takes the headset view's shape** while VR runs, for capture without black bars | None (no VR) | User request | Yes |
| **The remote lies still while the game calibrates the MotionPlus** (every sport) | You put the Wii Remote on a level surface | A hand can never hold still enough, so the calibration never finished | No |
