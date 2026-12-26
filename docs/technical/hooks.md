# Hooks and scene IDs

PAL `RZTP01`. These are the main hooks; each sport has many more, recorded in `NOTES.md` under its section.
Handlers are in `src/runtime/src/vr/wsr_vr_policy.cpp` unless stated; Basketball's are in `wsr_vr_basketball.cpp`, Frisbee Dog's in
`wsr_vr_frisbee_dog.cpp`, Frisbee Golf's in `wsr_vr_frisbee_golf.cpp`,
Table Tennis's in `wsr_vr_table_tennis.cpp`, Bowling's in `wsr_vr_bowling.cpp`,
Skydiving's in `wsr_vr_skydiving.cpp`, Golf's in `wsr_vr_golf.cpp`,
Swordplay's in `wsr_vr_swordplay.cpp`, Wakeboarding's in `wsr_vr_wakeboarding.cpp`,
those of the vehicles (Power Cruising, Canoeing, planes, Cycling) in `wsr_vr_vehicles.cpp`.

## Active `entry_observer` Entry Points (`projects/wsr/recomp.yml`)
| Guest Addr | Symbol / Role | Handler |
|---|---|---|
| `0x801C373C` | `EGG::SceneManager::createScene` | `WsrVRObserveSceneCreate(gpr[4])` |
| `0x8018F6C0` | `nw4r::g3d::ScnMdlSimple::ScnMdlSmpl_CalcPosture` | `WsrVRObserveScnMdlPosture(gpr[3], gpr[5])` |
| `0x805F4290` | `Sp2::Swf::Fighter::calc` | `WsrVRObserveSwfFighterCalc(gpr[3])` |
| `0x80605000` | `Sp2::Swf::FighterStagePos::getWorldPos` | `WsrVRObserveSwfStagePos(gpr[3])` |
| `0x80643F08` | Swordplay-only 12-float matrix copy `*(X+12)+36 ← mtx` (called only from `0x805F7FE4`; not a general `SetMtx`, Golf never calls it) | `WsrVRObserveModelSetMtx(gpr[3], gpr[4])` |
| `0x80602768` | `Sp2::Swf::FighterSwordCol::update` | `WsrVRObserveSwfSwordColUpdate(gpr[3])` |
| `0x805F2FC8` | `Sp2::Swf::Fighter::onHit` | `WsrVRObserveSwfFighterHit(gpr[3])` |
| `0x803F8558` | Golf address-state calc (club-face shot: writes the current ball `*(*(0x806F5B80) + 4804)` flight fields) | `WsrVRObserveGolfShotState(address, gpr[3])` |
| `0x803F7E48` / `0x803F7FB8` | Golf shot-state calcs (vtables `0x806D4F08` / `0x806D4F18`), the only callers of shot commit `0x803FA4F0` + ball launch `0x80410CAC` | `WsrVRObserveGolfShotState(address, gpr[3])` (club-face launch) |

## Native Culling Overrides (`src/runtime/src/vr/wsr_vr_culling.cpp`, active when `vr.object_culling = false`)
- `0x8013DAA0` `nw4r::math::FRUSTUM::IntersectAABB_Ex` — `PPC_NATIVE_OVERRIDE`, returns Partial.
- `0x801CFB80` RP view sphere visibility (`RPGrpView::Clipper::Clip` equivalent) — raw wrapper, returns visible; falls through to the base translation when culling is on.

## Skipped safety pages (`src/runtime/src/vr/wsr_vr_culling.cpp`)
- `0x802C5C10` / `0x802C5B98` boot strap scene calculate / draw: `WsrBootSceneCalc_802c5c10`, `WsrBootSceneDraw_802c5b98`.
- `0x802315E8` waits for a scene load (r3 = scene): `WsrSceneLoadWait_802315e8` clears byte `+0x64` for background loads (`+0x54` bit 0) in phase 3 (`+0x6C`), so the page before a sport is never shown.

## Swordplay round start (`src/runtime/src/vr/wsr_vr_culling.cpp`)
- `0x805FC268` sets two fighters against each other (r3 = manager, r4 and r5 = fighters), once in each duel round start: `WsrSwfFightersPaired_805fc268` puts the player back on the start mark and locks walking.
- `0x8060D4BC` shows the "Fight" message (r3 = message object, layout `65000_swf_start` at `+0xA8`): `WsrSwfShowFight_8060d4bc` opens walking.
- `0x806048B0` changes the phase (r3 = state, r4 = phase, stored at `+0x174`): `WsrSwfSetPhase_806048b0` keeps walking open in 2 (practice), 6 (duel fight) and 23 (Showdown fight), and ends the fight in any other phase.

## Air Sports: Skydiving (`OmkScene`, scene 17)
- `0x801D7B7C` flow step (r3 = flow object, reached through vtable data `0x806B5BAC`): `WsrOmkFlow_801d7b7c`. Phase at `+0x30`: 0 plane, 1 falling, 2 photos. Before the original step it ends the opening shot, sets the drift and switches MotionPlus on if it is off (`0x800CC980`, `0x801D3428`). Offsets are in `NOTES.md`.
- `0x8022F074` scene request (r4 = scene ID): `WsrSceneRequest_8022f074` turns the boot scene's request for scene 17 into scene 2, so a new save does not open with the skydive.
- `0x8018FCD0` / `0x801930C0` G3dProc, task 4 (`CALC_VIEW`): `WsrVROmkKeepArms` collapses every bone of the own body but the arms and hands.
- `aurora_set_stereo_layered_world(true)` in this scene: the game clears the depth with a full-screen quad between its far and near layers; what follows is still world, not HUD.

## Archery (`ArcScene`, scene 6)

In `src/runtime/src/vr/wsr_vr_archery.cpp`:

- `0x80550EC8` arrow update (r3 = arrow): `WsrArcArrowUpdate_80550ec8` puts the player's hands in the archer's right finger and left wrist bones for that call, so the held arrow and the aim point follow the hands. Not in a replay (sequence state 7 or 8), where the arrow has its recorded pose.
- `0x80550B70` arrow launch (r3 = arrow, r4 = replay): `WsrArcLaunch_80550b70` sets the arrow's axis and place from the hands before the game launches it along that axis. With r4 = 1 (replay) it changes nothing.
- `0x80566EB4` bowstring draw (r3 = archer, through the vtable slot `0x806E42BC`): `WsrArcStringDraw_80566eb4` puts the string's three world points (`+0x240`, `+0x24C`, `+0x258`) on the bow in the hands for that call.
- `0x80570614` aiming circle draw (vtable `0x806E482C` +0x3C): `WsrArcAimCircleDraw_80570614` leaves the circle out and keeps the beep (sound `0x235`) for a bow held drawn too long.
- `0x80571048` aiming circle update (vtable `0x806E482C` +0x24): `WsrArcAimCircleUpdate_80571048` calls the original, then sets the strength of the full-screen blur, `[[[0x806F54A4]+0x20]+0x18]+0x10`, to 0.
- `0x803157F0` controller check (all scenes; r3 +8 = 1: a Nunchuk is wanted): `WsrControllerCheck_803157f0` tells the virtual Wii Remote whether to report a Nunchuk.

## Wakeboarding (scene 12)

In `src/runtime/src/vr/wsr_vr_wakeboarding.cpp`. Offsets are in `NOTES.md`.

- `0x80589984` player element update (vtable `0x806E5E98` +0x30): `WsrWkbPlayer_80589984` places the eye on the board, follows the boat's direction and puts the handle between the hands. Power Cruising shares the class (vessel `+0x358`: 1 = wakeboard).
- `0x80596C30` input step (r3 = controller, r4 = result): `WsrWkbInput_80596c30` adds the left stick to the steering (`+4`), eases it in the air so a jump lands level, and sets the flick (`+0x28`).
- `0x80361CEC` scene update: `WsrWkbScene_80361cec` keeps the 3D world on during a practice page (clears bit `0x2000` of `+0x66` in the object manager).
- `0x80361A48` scene draw: `WsrWkbSceneDraw_80361a48` has every element drawn and the riders posed during a practice page, and records the eye the frame is drawn for.
- `0x8028A2AC` adds a model to the water's reflections: `WsrWkbReflect_8028a2ac` skips it while a page is posed; the list would grow without end.
- `0x805B0A40` rope draw (40 points at `+0x22C`): `WsrWkbRopeDraw_805b0a40` bends the rope to the handle for that call and draws it relative to its end.
- `0x8018FCD0` / `0x801930C0` G3dProc, task 4 (`CALC_VIEW`): `WsrVRWkbPoseModel` hides the rider but the legs and puts the handle in the hands.

## Vehicles (scenes 5, 10, 13 and 16)

In `src/runtime/src/vr/wsr_vr_vehicles.cpp`. Offsets are in `NOTES.md` under "Vehicle sports".

- `0x80589984` player element update, shared with Wakeboarding: also notes Power Cruising's player element (`VehNotePlayer`).
- `0x80596C30` input step (r3 = controller, r4 = result), shared with Wakeboarding: `VehJetSkiInput` sets the steering (`+4`) and the lean (`+8`).
- `0x8036A980` fills one motion sample (r4): `WsrRemoteSample_8036a980` puts a boost twist in `+0x58` in Power Cruising only.
- `0x8042D328` plane element (r3): `WsrPlnPlayer_8042d328` notes the player's.
- `0x8018FCD0` / `0x801930C0` G3dProc, task 4 (`CALC_VIEW`): `WsrVRVehPoseModel` samples the vehicle once a frame, leaves the rider's legs, and puts the canoe's paddle in the hands.
- `0x80433AE0` plane input step (r3 state): `WsrPlnInput_80433ae0` sets the boost bit `0x20` of `+0x120` when the left trigger is pressed.
- `0x803B1060` stroke step of Cycling (r3 state, r4 and r5 motion samples): `WsrBicStroke_803b1060` gives both samples' `+0x78` the strokes of the player's hands for the call.
- `0x803B0D60` side shake and `0x803B0A94` flick up (wheelie) of Cycling (r3 state): `WsrBicShake_803b0d60` and `WsrBicFlick_803b0a94` leave them out in first person.
- Cycling's stage map has no hook: `VehBikeMapOpen` reads the flag that `0x803E73C0` returns.
- `0x803B17B8` steering of Cycling (r3 state): `WsrBicSteer_803b17b8` replaces `+0x18` (positive = right).
- `0x80361CEC` / `0x80361A48` (see Wakeboarding) also keep the world visible behind the hint pages of the vehicle scenes.
- `0x8048CCAC` stroke step of a canoe (r3 canoe, r4 paddler): `WsrCanStep_8048ccac` puts the blade the player holds into the paddler's paddle (`+0x0C`, `+0x64` to `+0x78`, `+0x94` to `+0x9C`) for the call.
- The canoe is read through `0x806F5F38`, and a dragged paddle writes its turning speed (`+0x60`) and speed (`+0x50`). The bike is read through `0x806F5A60` and the wheels of `WS2_bic_model_nomal`.

## Mii icons (`src/runtime/src/vr/wsr_vr_culling.cpp`)
- `0x801A5A38` capture texture flush: `WsrCapTextureFlush_801a5a38` waits for the GX thread when it returns to `0x80248B7C` (icon maker `0x80248038`), because the icon's display lists are freed right after.
- `0x801065F0` `RFLiCapture` (caller `0x80104990`): `WsrRflCapture_801065f0` waits for the GX thread after each face mask, because the eye, brow and mouth textures are freed right after.
- `0x800397A0` / `0x80039860` `GXBeginDisplayList` / `GXEndDisplayList` (`gx_init.cpp`): the returned size comes from the game thread's recording state, never from the guest FIFO object at `0x8070CDE0`. A size of 0 makes the game skip that list, for example part of a Mii's head.

## Showdown enemies (Swordplay, `src/runtime/src/vr/wsr_vr_culling.cpp`)
- `0x805F2750` fighter draw level, size and camera depth per view (`+0x11C`, `+0x120`, `+0x124`, 12 bytes apart): `WsrSwfFighterLevel_805f2750` puts the game camera's depth back, which an enemy needs before it may attack.
- `0x80638AFC` enemy update (`+8` fighter, `+0x170` may attack; reached through vtable slot `0x806EEAC8`): `WsrSwfShowdownEnemy_80638afc` gives the focused enemy a goal at sword range, permission and a paced swing, and takes the target from the others.
- `0x80634CD0` kumite manager update (`+0x24` focused enemy; vtable slot `0x806EE8AC`): `WsrSwfShowdownUpdate_80634cd0` moves the focus to the nearest enemy.
- `0x80635370` kumite manager draw (`+0x50` bit 0 = pointers; vtable slot `0x806EE8F0`): `WsrSwfShowdownDraw_80635370` hides the pointers to the focused enemy.
- `0x801976B0` `Pane::Draw` (shared with Golf): in Showdown leaves out `N_nameText*` and sends `N_life_00` and `N_number_00` to the hand panel.

## Scene IDs

See the [scene table](./#scenes-and-sports).
