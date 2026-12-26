# Swordplay

You hold the sword. It follows your controller one to one, and the hit box is the blade you see.

**State:** signed off after headset play. The blade-contact blocking, sword-hand swapping, Speed Slice grip and
recent Showdown fixes came later and are only partly tested.

## Changes from vanilla

- First person, from your own fighter's eyes, at your height.
- The sword is placed from your tracked hand; how hard the game thinks you swung comes from the speed of the
  blade tip. A fast swing reaches the game's strongest level.
- Holding the sword still blocks at whatever angle you hold it. When blade meets blade, the hit is blocked.
- You can walk and snap turn, and moving in your room moves your fighter.
- Knock-back and ring-outs carry your view with your fighter.
- Replays and end-of-round screen wipes are skipped.

## Controls

| Action | Input |
|---|---|
| Sword | Move your sword hand (right by default) |
| Move the sword to the other hand | Tap the **empty** hand's grip |
| Guard | Hold the sword in the way, or hold the sword hand's trigger |
| Walk | Left stick, from the "Fight" message on |
| Snap turn 45° | Right stick |
| Recenter | **B** |

## Modes

- [Duel](./duel)
- [Speed Slice](./speed-slice)
- [Showdown](./showdown)

## Screenshots

<Screenshot name="swordplay-overview.png" caption="First person, sword raised" />

## Opinionated changes

<!--@include: ./_opinionated.md-->

## Known issues

- Car paint sometimes loses its colour in VR.
- Showdown frame pacing is uneven.
