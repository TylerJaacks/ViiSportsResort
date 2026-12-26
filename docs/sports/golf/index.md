# Golf

A two-handed club in your hands, on the game's own courses. ViiSports detects the contact with the club face and
launches the ball; the game keeps the flight, wind and scoring.

**State:** signed off after headset play, then heavily tuned. Some of the latest tuning is untested.

## Changes from vanilla

- You stand at the tee at your own height and swing a tracked club.
- Power comes from how high you take the club back and how fast you bring it down. Face angle and swing path give
  direction and curve, with stabilization.
- A power meter and an aim line are drawn on the ground, following the slope.
- A wrist panel on your left arm shows the hole, shot number, distance and map, replacing the flat HUD map.
- After a shot, a floating window shows the game's own landing camera.
- The practice swing at each hole and the shot replays are skipped.

## Controls

| Action | Input |
|---|---|
| Take the club | Hold **both** grips |
| Swing | Swing with both hands; the ball leaves when the face meets it |
| Aim | Left stick left / right |
| Change club | The game's D-pad control, on the left stick |
| Step up to the ball | **A** at address: squares you to the target line and places you beside the ball |
| Hole information | Look at your left wrist |
| Recenter | **B** |

## Screenshots

<Screenshot name="golf-address.png" caption="Addressing the ball, with the aim line" />
<Screenshot name="golf-wrist-panel.png" caption="The wrist panel" />
<Screenshot name="golf-shot-window.png" caption="The floating landing window" />

## Opinionated changes

<!--@include: ./_opinionated.md-->

## Known issues

- Temporary diagnostic logging is still in the code.
- Shading problems on Quest standalone.
