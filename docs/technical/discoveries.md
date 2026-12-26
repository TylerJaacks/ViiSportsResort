# Discoveries

The things that were not obvious. Fuller accounts are in `NOTES.md`.

## Culling comes in layers

In VR you look where the game camera does not. Turning off culling took several separate fixes:

- NW4R frustum tests (`0x8013DAA0`) and the RP sphere test (`0x801CFB80`).
- An **RP part culler** (`0x802A7E10`) that hides stadium, crowd and island parts by setting the invisible flag
  on each shape through stored pointers, which is why searching for writes to that field found nothing.
- Per-object camera tests: bowling pins are given an all-zero matrix when the camera looks away (`0x804D02D8`).
- Sport code that hides spectators and players behind the camera.

## The audio stutter was a graphics call

Guest threads are fibres on one host thread. The HLE `GXDrawDone` blocked that thread, so the sound thread
could not run for about 10 ms a frame. Making `DrawDone` sleep the guest thread, as the SDK does, fixed it.

## Cache flushes meant something else

Crowd Miis had no faces. The game renders each face icon into a texture, then flushes the CPU cache for that
buffer. The runtime read a flush as "the CPU rewrote this" and threw away the GPU copy.

## Offscreen passes are not for your eyes

Shadow bakes, silhouettes, versus-card halves and reflection passes at the framebuffer origin showed up as black
or red boxes when replayed per eye. Each had to be recognised and left out.

## Table Tennis

- The game re-aims your shot for about 30 frames after contact, overriding any correction until that is turned
  off.
- The net was invisible because a shadow filter looked at the texture left over from the previous draw.

## Golf

- The launch goes through the game's own shot commit, so scoring and wind come free.
- The terrain can be queried (`0x803EF93C`), which is how the aim line follows slopes.

## Basketball

- A shot bends toward the ring through a sideways acceleration solved for an error-free throw; timing and flick
  errors are read through curves and left in. VR shooting feeds hand direction and speed into those same curves.
- The CPU defender only jumps when the shooter's aim state is set, so VR shots that skipped it were never
  contested.

## Bowling

- The hall has no side walls at all.
- The swing analyser cancels a throw if B is released just before the release point it computes itself, which
  is why most early VR swings were ignored.
