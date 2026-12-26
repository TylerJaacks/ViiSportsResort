# How the VR layer works

## Stereo from one game frame

The game runs its normal 60 Hz tick and issues one set of GX draw calls. Aurora replays the perspective draws
once per eye with the headset's pose and asymmetric projection, into an OpenXR Vulkan swapchain
(`XR_KHR_vulkan_enable2`). Menus, intros and versus cards are shown on a flat virtual screen instead. 2D HUD
draws go on a floating quad.

## Becoming first person

For each sport an **anchor** maps the game's world into your seated space: a stance position and yaw, and a scale
from your eye height. The game's camera keeps moving underneath, and the anchor cancels it out.

Lessons that cost several headset runs each:

- Invert the game's view matrix **properly**. It is not quite orthonormal, and the transpose shortcut moved
  Golf's world by up to half a unit per frame, which looked like jitter while aiming.
- Publish the anchor with the frame's own draw calls, through the same queue, so they cannot drift apart.
- The same shortcut was in frame interpolation (`lib/scene_camera.hpp` in Aurora), where it moved the whole scene by up to
  2 cm, differently for each blended image. It now inverts exactly, and a still eye gets the frame's own anchor.
- Frame interpolation pairs many copies of one mesh (bowling pins) by place. Copies at rest or barely moving are paired before any
  motion prediction is used (`matchPlainSteps` in Aurora's `frame_interpolation.cpp`): one wrong pair in an even grid used to predict
  its way onto the next copy, frame after frame, and the pins jittered.

## Motion controls

Two approaches, chosen per sport:

1. **Pose the game's object, let the game judge.** Swordplay writes your hand pose into the sword model and its
   hit collider.
2. **Detect contact ourselves, write the result.** Golf, Table Tennis, the frisbees, Basketball and Bowling
   work out the launch from your tracked motion and write it into the game's ball or disc. The game still does
   flight, wind and scoring.

Raw hand motion alone proved too unforgiving almost everywhere, hence the
[opinionated changes](/sports/).

## Comfort

Teleports, snap turns, recenters and scene changes blink to black. Replays and screen wipes that would paste the
flat picture into your view are removed.
