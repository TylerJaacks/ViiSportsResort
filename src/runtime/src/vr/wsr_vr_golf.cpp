// SPDX-License-Identifier: GPL-3.0-or-later
//
// Golf (scene 14, GlfScene): the held club, ball contact and launch, the step-up, aim line, power meter, trail, shot
// window and wrist panel, and the hooks of the game's own Golf HUD. Addresses: NOTES.md.

#include "vr/mkw_vr_policy.h"
#include "vr/mkw_vr_culling.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/openxr_driving.h"
#include "vr/openxr_wii_remote.h"
#include "vr/wsr_vr_scene.h"
#include "wsr_vr_frisbee_golf.h"
#include "wsr_vr_golf.h"
#include "wsr_vr_policy_internal.h"
#include "wsr_vr_swordplay.h"

#include <aurora/aurora.h>
#include <aurora/gfx.h>

#include "guest_function_imports.h"
#include "hle_stubs.h"
#include "guest_interrupt_context.h"
#include "memory.h"
#include "runtime_config.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

namespace mkw::vr {

GolfRig g_golf;

// The game's HUD power bar textures are swapped for a transparent placeholder while this is set
// (WsrVRSuppressGolfHudBarTexture, called from GXLoadTexObj): immersive first-person Golf only.
std::atomic<bool> g_golfHideHudBar{false};

namespace {

// ---------------------------------------------------------------- Golf club (scene 14)
// Club model frame (glf_club.brres VTX0 bounds, NOTES.md): origin at the grip end, shaft +Y to
// the head (WD1 ~8.1 u), head (toe) offset -X for _R / +X for _L; face normal = model -Z (target
// side at address for both). Grip points in real metres from the grip end: the lead hand at 7 cm,
// the trail-hand socket 11 cm further down the shaft.
constexpr float kGolfMiiEyeUnits = 12.0f;  // Mii eye above the feet (same as the Swordplay rig)
constexpr float kGolfLeadGripM = 0.07f;
constexpr float kGolfTrailGripM = 0.18f;
constexpr float kGolfGrabRadiusM = 0.25f;
constexpr detail::Vec3 kGolfShaftAxis{0.0f, 0.0f, -1.0f};  // aim -Z: the controller's pointing direction
constexpr float kGolfSqueezeOn = 0.6f;
constexpr float kGolfSqueezeOff = 0.4f;
constexpr float kGolfLooseRate = 9.0f;     // 1/s: how fast a one-handed (loose) club catches up

detail::Vec3 MtxPoint(const Mtx34& m, float x, float y, float z) noexcept {
    return {m[0] * x + m[1] * y + m[2] * z + m[3], m[4] * x + m[5] * y + m[6] * z + m[7],
            m[8] * x + m[9] * y + m[10] * z + m[11]};
}

detail::Vec3 MtxAxisY(const Mtx34& m) noexcept { return {m[1], m[5], m[9]}; }

// Rotation taking unit a onto unit b (Rodrigues); identity when they are (anti)parallel.
Mtx34 MinimalRotation(const detail::Vec3& a, const detail::Vec3& b) noexcept {
    const detail::Vec3 v = detail::Cross(a, b);
    const float c = a.x * b.x + a.y * b.y + a.z * b.z;
    if (c < -0.999f || c > 0.99999f) {
        return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    }
    const float k = 1.0f / (1.0f + c);
    return {
        1.0f - (v.y * v.y + v.z * v.z) * k, -v.z + v.x * v.y * k,              v.y + v.x * v.z * k,              0.0f,
        v.z + v.x * v.y * k,                1.0f - (v.x * v.x + v.z * v.z) * k, -v.x + v.y * v.z * k,             0.0f,
        -v.y + v.x * v.z * k,               v.x + v.y * v.z * k,               1.0f - (v.x * v.x + v.y * v.y) * k, 0.0f,
    };
}

// Rotates pose m by q about world point p.
Mtx34 RotateAbout(const Mtx34& m, const Mtx34& q, const detail::Vec3& p) noexcept {
    Mtx34 t = m;
    t[3] -= p.x;
    t[7] -= p.y;
    t[11] -= p.z;
    Mtx34 r = MulMtx34(q, t);
    r[3] += p.x;
    r[7] += p.y;
    r[11] += p.z;
    return r;
}

// Fixed golf grip in a hand frame (GolfHandWorld: aim rotation, -Z the controller's pointing
// direction, +X to the player's right for both hands held normally; "grip" below means that frame). The shaft (model +Y)
// runs along grip -Z; the face (model -Z) faces the target, i.e. the back of the lead hand:
//   right-handed (_R, target on the left):  model X = -grip Y, Y = -grip Z, Z = +grip X
//   left-handed  (_L, target on the right): model X = +grip Y, Y = -grip Z, Z = -grip X
// The model point (0, gripY, 0) sits at the hand origin (translation = (0, 0, gripY) in grip space).
// Generalised to any handle axis `a` (grip-local, unit, from the grip end toward the club head):
// model Y = a, model Z = +/-grip X made perpendicular to a, model X = Y x Z. With a = -grip Z this
// is exactly the fixed grip above.
Mtx34 GolfHandFromClub(bool rightHanded, float gripY, detail::Vec3 a) noexcept {
    if (!detail::Normalize(a)) {
        a = {0.0f, 0.0f, -1.0f};
    }
    const float sx = rightHanded ? 1.0f : -1.0f;
    detail::Vec3 z{sx * (1.0f - a.x * a.x), sx * (-a.x * a.y), sx * (-a.x * a.z)};
    if (!detail::Normalize(z)) {
        z = {0.0f, 1.0f, 0.0f};
    }
    const detail::Vec3 x = detail::Cross(a, z);
    return {x.x, a.x, z.x, -gripY * a.x, x.y, a.y, z.y, -gripY * a.y, x.z, a.z, z.z, -gripY * a.z};
}

// Held-club size: a standard men's club length (metres) for each club, fitted to the player
// (x player eye height / 1.65 m), over the model's shaft length (VTX0 max Y in glf_club.brres,
// NOTES.md "Census run base_1797278232"). Unknown names keep the model size.
struct GolfClubLen {
    const char* tag;
    float modelUnits;
    float realM;
};
constexpr GolfClubLen kGolfClubLens[] = {
    {"WD1", 8.13f, 1.156f}, {"WD3", 7.99f, 1.092f}, {"IR3", 7.88f, 0.991f}, {"IR5", 7.58f, 0.965f},
    {"IR7", 7.38f, 0.940f}, {"IR9", 7.25f, 0.914f}, {"SW", 7.05f, 0.902f},  {"PT", 6.50f, 0.889f},
};

// Ball speed / club head speed (typical smash factors), same order as kGolfClubLens.
constexpr float kGolfSmash[] = {1.45f, 1.42f, 1.38f, 1.33f, 1.30f, 1.25f, 1.15f, 1.0f};
// Real ball speed (m/s) -> Golf ball velocity per physics substep (4 per frame at 60 Hz, ball object
// +0x88). A 35 m/s driver head (50.8 m/s ball) gives 1.6 u/substep; the game's own drive in run
// base_1797303578 launched at 1.25 u/substep. Tuning value, to be set in playtest.
// Run base_1797369591: the user's full real-life driver swing reads 56-58 m/s at the drawn club head and
// hit the old 2.2 cap ("a little too well"). Now a 55 m/s driver swing (x smash 1.45) gives 1.6 u/substep,
// between the game's own drives (1.25 and 1.53 in runs base_1797303578 / base_1797363971).
// Run base_1797371214: full controller swings read 77-96 m/s at the drawn club head; with the 1.6 gain
// every shot hit the 1.8 cap (no difference between swings). Now 1:1 speed, a 75 m/s swing reaches the
// cap, and the cap is 2.0 (the game's own fairway shots launched at 1.92-1.93).
// Run base_1797373402 (user: "still way too short"): a 3-iron read 52.1 m/s (inflated by the frame
// timing, fixed now) and launched 1.32 u/substep, carrying ~530 u. Now a 50 m/s driver swing gives
// 2.0 u/substep (above the game's own fairway shots, 1.92-1.93), cap 2.4.
// Run base_1797374775 (user: "the power is just not there"): with pose timing the user's full controller
// swings read 37-46 m/s; a 40.1 m/s drive launched 1.605, carried 784 u and rested 1031 u out. Now a
// 40 m/s driver swing gives 2.0 u/substep, cap 2.8.
// Run base_1797375079 (user: "still not quite to the distance they should be"): a 44.6 m/s drive
// (|v| 2.232) went 1536 u (~204 m at 7.51 u/m); a 32.3 m/s 3-iron 868 u, a 34.3 m/s 5-iron 951 u. About
// 15 % more: a 35 m/s driver swing gives 2.0 u/substep, cap 3.0.
// Run base_1797375971 (user: "you still cannot hit the ball with enough power"): a 49.8 m/s drive
// (|v| 2.843) went 2086 u, but the 23.8 m/s driver and 3-iron swings launched only 1.29-1.36 and went
// ~774 u: in a VR swing (no ball to hit, a light controller) head speed varies a lot, and ball speed
// followed it linearly. Now, for the full-swing clubs (WD1..IR7), a swing at kGolfFullSwingMps gives full
// power (2.0 u/substep x smash / 1.45), slower swings keep more of it ((s / full)^0.6: 24 m/s -> 87 %
// instead of 68 %), faster ones scale linearly up to the new 3.4 cap (was 3.0). IR9, SW and the putter
// keep the old linear scale so chips and putts are unchanged.
// Run base_1797383434 (user: shots "land too short"): a straight 32.2 m/s drive launched 2.150, carried
// 1216 u into water past the fairway and was dropped at the hazard line 780 u out; a 39.0 m/s second
// shot went 1651 u. Full power now at 25 m/s (was 30), cap 4.0 (was 3.4): ~19 % faster at equal swing.
// User (2026-12-15, hole 1 map): in the original game a driver easily clears the pond. The drop spot
// (780 u out) is the pond's near edge; on the map the pond spans ~0.21-0.44 of the tee-to-pin length and
// the game's yellow target marker sits at ~0.58, so a full drive carries roughly 2000-2300 u.
// The game's flight (func_80413E88 per substep: v += up-perpendicular x 0.0012 (SDA2 -52) x speed (+0x94,
// recomputed as |v| by func_804147D8) x backspin (+0x98); backspin x 0.9985 (SDA2 -48)) fitted to run
// base_1797383434's drive (|v| 2.14) within 2.5 u over 200 frames with gravity 0.002 and drag 0.001 per
// substep. With that model, the full-power launch per club (same order as kGolfClubLens) is set for a
// carry ladder to tee level of WD1 2300, WD3 2070, IR3 1840, IR5 1656, IR7 1426, IR9 1196, SW 874 u
// (apex ~0.1 of carry). A swing at kGolfFullSwingMps gives that; slower swings (s / full)^0.6 for
// WD1..IR7 and linear for IR9 / SW (soft chips stay soft); faster ones linear up to 1.15x. The putter
// keeps the linear kGolfBallScale.
// Run base_1797388119 (user: "a tiny bit too far, but almost exactly right"): a 38.6 m/s drive launched
// 3.834 (1.10x over full) and went 2943 u. Table x 0.96, over-power cap 1.15 -> 1.08.
// Run base_1797389986 (user: "clubs still hit a bit far"): a 36.9 m/s drive launched 3.518 (over-power
// cap). Table x 0.94, over-power cap 1.08 -> 1.05.
// Run base_1797392796 (user: distance was good, now "make shots about 10% more power-wise"): table x 1.10.
// User (2026-12-16, WSR club ranges): driver < 250 yd, 3-wood < 200, 3-iron < 175, 5-iron < 155, 7-iron
// < 135, 9-iron < 100, wedge < 80, putter < 35. The game's world is 10 u/m (SDA2 0x806FE250 = 9.144 u per
// yard, used by func_80409368 / func_80408440). Each full launch below carries that far to tee level in
// the flight model (scratchpad flight2.py), aimed 2 % short because the model read 1.7-3.4 % short of the
// real carries in run base_1797403584 (drive 2560 vs 2646 u, 16 deg club 943 vs 959 u, SW 323 vs 329 u).
// Was {3.45, 3.25, 3.03, 2.83, 2.50, 2.19, 1.76}: carries 252 / 228 / 202 / 183 / 156 / 131 / 97 yd.
constexpr float kGolfFullLaunch[] = {3.43f, 3.03f, 2.81f, 2.59f, 2.31f, 1.88f, 1.57f, 0.0f};
constexpr float kGolfMaxSubstepSpeed = 4.0f;
constexpr float kGolfBallScale = 2.0f / (35.0f * 1.45f);  // putter, unknown club
// Run base_1797397633 (user: "decrease swing speed for maximum ball speed"): swings read 17-26 m/s, so
// full power now comes at 27 m/s (was 35). The putter keeps its own scale (kGolfBallScale, unchanged).
// Run base_1797475676 (user: "a little too easy to get overspeed"): full power 27 -> 30 m/s. Over-power now
// needs a swing above 30 m/s (cap at 31.5); a 27 m/s swing gives 94 % (woods, long irons) / 90 % (IR9, SW).
constexpr float kGolfFullSwingMps = 30.0f;
// Putt roll friction (user, run base_1797397633: putts stop too soon, "the friction was too high"). The
// game's green slows our putts about 3x faster than a real green: a 4.2 m putt started at ~4.9 m/s and
// stopped in 2.2 s (glf-putt #1: |v| 0.1525 -> 0 u/substep in 129 frames). Once per guest frame of a
// putter flight that rolls (|vy| < 0.004 u/substep, not dropping into the cup), kPuttGlideKeep of the speed
// the game took off since the last frame is given back along the ball's own direction (+0x88..+0x90, |v|
// at +0x94; GolfPuttGlideLocked). Every deceleration is scaled by 1 - kPuttGlideKeep, so a putt rolls
// 1 / (1 - k) as far and as long from the same speed; slopes act on the ball through the same scaled loss.
constexpr float kPuttGlideKeep = 0.5f;
// Flat-green roll per (head m/s)^2 (run base_1797391110: 5.7 m/s -> 70.0 u, 7.4 m/s -> 119.8 u, before
// the glide), lengthened by the glide.
constexpr float kPuttRollU = 2.15f / (1.0f - kPuttGlideKeep);
// Putter cap (user: putter < 35 yd): the head speed is capped where a flat roll reaches 35 yd (320 u at
// 9.144 u/yd), ~8.6 m/s. The putt meter is full at this speed.
constexpr float kPuttMaxU = 35.0f * 9.144f;
const float kPuttMaxMps = std::sqrt(kPuttMaxU / kPuttRollU);
// Soft putts (user, run base_1797458809: "putting is still a bit fast at low speeds"): below the cap the
// head speed is bent down, e = cap x (h / cap)^kPuttSoftExp, so a full stroke still rolls 35 yd while
// soft ones roll less. Flat rolls (kPuttRollU e^2): 1.6 m/s 11 -> 2.9 u, 2.7 m/s 31 -> 12 u, 4.2 m/s
// 76 -> 43 u, 6 m/s 155 -> 116 u, 8.6 m/s 320 u.
// Run base_1797475676 (user: "putter hits too soft"): strokes of 2.9 / 3.1 / 3.5 / 4.3 / 6.0 m/s rolled only
// 22-26 / 28 / 27 / 19 / 45 u. Exponent 1.4 -> 1.2: rolls from the same stroke grow by (h / cap)^-0.4, about
// 1.55x at 3 m/s and 1.15x at 6 m/s; a full 8.6 m/s stroke still rolls 35 yd. (1.0 was "a bit fast at low
// speeds", run base_1797458809.)
constexpr float kPuttSoftExp = 1.2f;
float GolfPuttEffectiveMps(float headMps) noexcept {
    const float h = std::clamp(headMps, 0.0f, kPuttMaxMps);
    return kPuttMaxMps * std::pow(h / kPuttMaxMps, kPuttSoftExp);
}
float GolfPuttHeadMps(float effectiveMps) noexcept {  // inverse of GolfPuttEffectiveMps
    const float e = std::clamp(effectiveMps, 0.0f, kPuttMaxMps);
    return kPuttMaxMps * std::pow(e / kPuttMaxMps, 1.0f / kPuttSoftExp);
}
// Swing power (user, 2026-12-21: "It is near impossible to hit it moderate power, only low power and high
// power. Base the power on backswing height, speed at bottom ... full speed should not exceed vanilla
// distance"). Design values, not read from the game:
//   backswing b (0..1): how far the hands (minus the head, seat frame) rose from their lowest to their highest
//     point in the last kBackswingWindowS; kBackswingFullRiseM = 1 (see the run base_1797904264 note below);
//   speed s = head speed at the ball / kGolfFullSwingMps;
//   power at most 1 (the WSR carry table kGolfFullLaunch; the old 1.05x over-power is gone).
// Run base_1797904264 (user: "Its hard to do small swings like with a wedge"): the fixed address height read
// ~0.4 backswing on near-still putts (hands sat ~0.65 m under the head, not 1.0), and small speeds counted
// too much (sqrt). Now the backswing is self-calibrating: the rise of the hands from their lowest to their
// highest point in the last kBackswingWindowS (address / impact -> top), kBackswingFullRiseM = full; and
// power = min(s, 1)^kSwingSpeedExp x (kBackswingBase + (1 - kBackswingBase) b).
constexpr float kBackswingFullRiseM = 0.55f;
constexpr float kBackswingBase = 0.15f;
constexpr float kSwingSpeedExp = 0.75f;
constexpr float kBackswingWindowS = 2.5f;
float GolfBackswingFactor(float riseM) noexcept {
    return std::clamp(riseM / kBackswingFullRiseM, 0.0f, 1.0f);
}
float GolfSwingPower(float headMps, float backswing) noexcept {
    const float sp = std::clamp(std::max(0.0f, headMps) / kGolfFullSwingMps, 0.0f, 1.0f);
    return std::pow(sp, kSwingSpeedExp) * (kBackswingBase + (1.0f - kBackswingBase) * std::clamp(backswing, 0.0f, 1.0f));
}
// Overspeed (same message: "Overspeed should screw with both distance and angle. In vanilla, overspeed makes
// your ball go way off to a side. Overspeed is also too common to get"): from kOverspeedRatio x full speed
// (was anything past 1.0). Severity k = 0..1 over the next kOverspeedSpan. Effects at launch (GolfLaunch...):
// distance x (kOverspeedKeep - kOverspeedLoss k), start direction pushed kOverspeedSideDeg + kOverspeedSideExtraDeg k
// to one side (the face's side, else the path's), launch angle up by kOverspeedLoft k.
// Run base_1797903110 (user: "its too easy to hit overspeed when swinging like an irl golf club"): real-style
// swings read 50.2 and 60.4 m/s (1.67x / 2.01x). Threshold 1.35x -> 2.2x (66 m/s), head speed cap 70 -> 85.
constexpr float kOverspeedRatio = 2.2f;
constexpr float kOverspeedSpan = 0.40f;
constexpr float kOverspeedKeep = 0.88f;
constexpr float kOverspeedLoss = 0.20f;
constexpr float kOverspeedSideDeg = 12.0f;
constexpr float kOverspeedSideExtraDeg = 18.0f;
constexpr float kOverspeedLoft = 0.30f;
float GolfOverspeed(float headMps, float thresholdRatio = kOverspeedRatio) noexcept {
    const float sp = std::max(0.0f, headMps) / kGolfFullSwingMps;
    return sp < thresholdRatio ? -1.0f : std::clamp((sp - thresholdRatio) / kOverspeedSpan, 0.0f, 1.0f);
}
// Divot (same message: "if you swing too low, it should divot like in vanilla wsr"): the club head crossed the
// ball more than kDivotDepthM below the ground (there is no floor to feel; normal swings read 0.1-0.3 m
// under, glf-hit near). Logged only (see below).
// Run base_1797904264: a hard 37.6 m/s driver read 0.40 m under and was cut to 37 %; fast swings dip lower
// (normal ones 0.05-0.30 m). Depth 0.30 -> 0.50 m.
constexpr float kDivotDepthM = 0.50f;
constexpr float kDivotSpanM = 0.20f;
// User, 2026-12-21: vanilla divots are purely cosmetic (turf / sand particles, no gameplay change), so the
// divot no longer changes distance or loft; GolfDivot only feeds the logs.
float GolfDivot(float headHeightM) noexcept {
    return headHeightM > -kDivotDepthM ? -1.0f : std::clamp((-headHeightM - kDivotDepthM) / kDivotSpanM, 0.0f, 1.0f);
}
float GolfBallSpeed(float headMps, float smash, int club, float backswing) noexcept {
    if (club >= 0 && club <= 6) {
        return std::clamp(kGolfFullLaunch[club] * GolfSwingPower(headMps, backswing), 0.0f, kGolfMaxSubstepSpeed);
    }
    if (club == 7) {
        headMps = GolfPuttEffectiveMps(headMps);  // capped at kPuttMaxMps, soft strokes bent down
    }
    return std::clamp(headMps * smash * kGolfBallScale, 0.0f, kGolfMaxSubstepSpeed);
}
// A club shot's speed is the swing's peak on the live meter, from kGolfPeakBackS before the contact until
// kGolfPeakAfter past it (the launch waits that long), because a practice swing shows its peak too. Run
// base_1797997385 (user: "Still different"): a 9-iron counted 12.5 m/s (its mean on the way into the ball) with the
// head at 15.6 there and 17.6 a pose later; practice swings showed 14.6 and 20.7.
constexpr float kGolfPeakBackS = 0.20f;
constexpr auto kGolfPeakAfter = std::chrono::milliseconds(40);
constexpr float kGolfMaxHeadSpeedMps = 85.0f;  // contact speed cap (tracking jump), real m/s
// Controller swing gain (user, run base_1797370301: near-max controller swings read ~35 m/s; a light
// controller lacks a club's inertia). 35 m/s x 1.6 = 56 m/s = a full drive; the cap is ~62 m/s.
constexpr float kGolfControllerSpeedGain = 1.0f;  // was 1.6 (run base_1797370301); see kGolfBallScale
// Vanilla backspin port (NOTES.md "Run base_1797649982"). The game reads backspin in the ~14 frames after
// impact (shot +124 froze ~14 frames after launch) from how still the remote gets, capped by the swing's
// strength. Here: the club head's speed over its contact speed, r; a frame with r <= kGolfSpinStillLow is
// fully still, r >= kGolfSpinStillHigh (a follow-through) not at all; stillness fills u in kGolfSpinFillS of
// full stillness. Tuning values, matched to the run (stopped dead: 0.81; slowed down: 0.58).
constexpr float kGolfSpinWindowS = 14.0f / 60.0f;
constexpr float kGolfSpinStillLow = 0.05f;
constexpr float kGolfSpinStillHigh = 0.35f;
constexpr float kGolfSpinFillS = 0.20f;  // was 0.25: sharp stops read u 0.39-0.55 (run base_1797652525), vanilla dead stop ~0.665
// Lateral velocity added every frame until the first bounce (per rad of face-to-path, per u/substep of
// launch speed). It accumulates: with 0.012, the 8 deg face-to-path clamp and a 3.48 drive (~295 frames)
// the ball would drift ~1000 u sideways (run base_1797375971's -0.0081/frame drive went out of bounds).
// 0.0027 gives ~230 u (10 % of carry) at the clamp.
constexpr float kGolfCurvePerRadFrame = 0.0027f;
// Shot stabilization (user, 2026-12-15): face and path errors below the dead zone count as square, the
// rest is scaled by kGolfAimAssist; start direction and curve are clamped.
// Run base_1797375971 (user: "more directional stabilization"): faces read -28.1 and -21.4 deg (start
// -9.0 / -7.0 deg; the first went out of bounds). Dead zone 3 -> 6 deg, assist 0.5 -> 0.3, start clamp
// 12 -> 6 deg, face-to-path clamp 15 -> 8 deg. A -28 deg face now starts ~-5 deg.
constexpr float kGolfAngleDeadZoneRad = 6.0f * 0.0174533f;
constexpr float kGolfAimAssist = 0.3f;
constexpr float kGolfMaxStartRad = 6.0f * 0.0174533f;
constexpr float kGolfMaxFacePathRad = 8.0f * 0.0174533f;
// Taps (user): a club other than the putter ignores contacts slower than this head speed.
// Run base_1797375079 (user: "wedge should have low minimum speed"): greenside chips at 7.4 and 7.9 m/s
// were ignored as taps, so the next try was too hard and rolled off the green. Per club now (same order
// as kGolfClubLens): woods and long/mid irons 8, IR9 4, SW 2, putter 0.5 m/s (0.3 since run base_1797911541:
// "impossible to hit the ball with low speed"; 0.6 since run base_1797995006: brushes read at 0.4 and 0.5 m/s
// rolled the ball 1-2 cm and cost a stroke; 0.6 rolls it about 6 cm. A slower putter contact is not a contact at
// all, see GolfClubStepLocked).
constexpr float kGolfMinSpeedMps[] = {8.0f, 8.0f, 8.0f, 8.0f, 8.0f, 4.0f, 2.0f, 0.6f};
constexpr float kGolfMinShotSpeedMps = 8.0f;  // unknown club
float GolfStabilizeAngle(float rad) noexcept {
    const float mag = std::max(0.0f, std::fabs(rad) - kGolfAngleDeadZoneRad) * kGolfAimAssist;
    return std::copysign(mag, rad);
}
// Run base_1797397633 (user: "increase club face hitbox"): 28.1 and 31.2 m/s swings passed 0.18-0.26 m
// from the ball and did not count. Radius 0.12 -> 0.20 m, above the ball 0.10 -> 0.15 m.
constexpr float kGolfHitRadiusM = 0.20f;  // contact cylinder around the ball (see GolfClubStepLocked)
constexpr float kGolfHitAboveM = 0.15f;
constexpr float kGolfHitBelowM = 0.60f;  // lateral gain per frame per rad of face-to-path
// The game is still finishing the last shot (address step 11 = ball under way, 13 = settling, and the state's calc
// stops for ~2-4 s): it takes no new shot. Every launch so far was at step 9 or 10 (GolfRig::addressStep).
bool GolfShotFinishing(const GolfRig& gr) noexcept { return gr.addressStep == 11u || gr.addressStep == 13u; }

}  // namespace

// Horizontal target line: perpendicular to f = the golfer's facing (= golfer -> ball at address),
// (fz, -fx) for a right-handed golfer, mirrored for left. Verified in run base_1797363971 against both game launches: golfer
// (-504.64, 1982.06) -> ball (-493.20, 1986.00): f = (0.946, 0.326), t = (0.326, -0.946), launched
// along (0.329, -0.944); golfer (-234.80, 1243.06) -> ball (-222.99, 1245.59): t = (0.209, -0.978),
// launched along (0.209, -0.978). (The earlier (-fz, fx) from the avatar +Z was reversed: avatar +Z
// points at the ball, so forward swings through the ball were rejected as backward.)
// The game's aim. The golfer faces the ball at address, side-on to the target, and the game turns the
// golfer when the player aims (left stick = D-pad left/right), so the target line is perpendicular to the
// golfer's live facing (avatar root +Z, horizontal). At lock it matched the stance-to-ball direction
// (yaw -1.90 both, run base_1797371942), and that line matched the game's own launch direction within
// 0.3 deg. The drawn aim line (GolfPublishAimLineLocked) uses this same function.
detail::Vec3 GolfTargetLine(const GolfRig& gr) noexcept {
    detail::Vec3 f{gr.avatarFwd.x, 0.0f, gr.avatarFwd.z};
    if (!gr.hasAvatar || !detail::Normalize(f)) {
        f = {0.0f, 0.0f, 1.0f};
        if (gr.hasStance && gr.hasBall) {
            detail::Vec3 g{gr.ballPos.x - gr.stancePos.x, 0.0f, gr.ballPos.z - gr.stancePos.z};
            if (detail::Normalize(g)) {
                f = g;
            }
        }
    }
    detail::Vec3 t = gr.clubIsRight ? detail::Vec3{f.z, 0.0f, -f.x} : detail::Vec3{-f.z, 0.0f, f.x};
    if (!detail::Normalize(t)) {
        t = {0.0f, 0.0f, -1.0f};
    }
    return t;
}

namespace {

// Signed horizontal angle of v from the target line t, + = to the right of t (y up).
float GolfAngleFromTarget(const detail::Vec3& t, const detail::Vec3& v) noexcept {
    const float fwd = v.x * t.x + v.z * t.z;
    const float right = v.x * -t.z + v.z * t.x;
    return std::atan2(right, fwd);
}

float GolfClubScale(const GolfRig& gr) noexcept {
    if (gr.clubLenIndex < 0) {
        return 1.0f;
    }
    const auto& c = kGolfClubLens[gr.clubLenIndex];
    const float s = c.realM * (gr.playerEyeM / 1.65f) * gr.upm / c.modelUnits;
    return std::isfinite(s) ? std::clamp(s, 0.5f, 2.0f) : 1.0f;
}

// One club step. gameClub = the game's own (rest) pose this frame. Returns true and fills out
// with the pose to draw while a hand holds the club. Caller holds g_policy_mutex.
// The backswing factor of the highest hands-minus-head sample in the last kBackswingWindowS (1 when none:
// no hand tracking keeps the old speed-only power).
float GolfBackswingPeakLocked(const GolfRig& gr, std::chrono::steady_clock::time_point now) noexcept {
    bool any = false;
    float best = -10.0f, low = 10.0f;
    for (uint32_t i = 0; i < GolfRig::kBackswingRing; ++i) {
        const auto at = gr.backswingAt[i];
        if (at == std::chrono::steady_clock::time_point{} ||
            std::chrono::duration<float>(now - at).count() > kBackswingWindowS) {
            continue;
        }
        best = std::max(best, gr.backswingRel[i]);
        low = std::min(low, gr.backswingRel[i]);
        any = true;
    }
    return any ? GolfBackswingFactor(best - low) : 1.0f;
}

// Putt from the backswing (user, 2026-12-21: "Putts still don't feel great. Use their backswing."). The
// putt's strength is how far the putter head was drawn back behind the ball along the target line before the
// stroke, not the head speed at the ball. Design values, not read from the game:
//   L = the farthest the head got behind the ball (m, horizontal, along the target line) in the current
//       stroke: walking back through the pose ring from the contact, the lowest along-line offset, stopping
//       once the head had come forward again from it by max(3 cm, 60 % of L) (the address before the
//       backstroke) or after kPuttBackWindowS;
//   flat roll = 35 yd x (L / kPuttFullBackM)^kPuttBackExp, so 10 cm -> ~2.2 m, 20 cm -> ~6 m, 30 cm -> ~11 m,
//       60 cm -> 35 yd (roughly real putting: longer putts need a longer stroke);
//   effective speed e = kPuttMaxMps x (L / full)^(kPuttBackExp / 2) (roll = kPuttRollU e^2); the launch and the
//       meter take the head speed whose GolfPuttEffectiveMps is e (GolfPuttHeadMps), so neither changes.
// Run base_1797911541 (user: "the backswing should not be the most important factor, hit speed should.
// currently it is impossible to hit the ball with low speed"): 1.1-3.5 m/s strokes read 17-82 cm of backswing
// (140 cm once) and rolled 5-35 yd. The putt is head speed again (windowed, GolfPuttEffectiveMps); the
// backswing only scales it by 1 + kPuttBackWeight x (clamp(L / kPuttBackRefM, 0, 2) - 1), i.e. x0.85 with no
// backswing, x1 at 40 cm, x1.15 at 80 cm and more (capped at kPuttMaxMps). The backswing-only model (above:
// kPuttFullBackM 0.60, kPuttBackExp 1.5) is gone.
constexpr float kPuttBackWeight = 0.15f;
constexpr float kPuttBackRefM = 0.40f;
constexpr float kPuttBackWindowS = 3.0f;
float GolfPuttBackswingLocked(const GolfRig& gr, const detail::Vec3& t, uint64_t poseNs, float upm) noexcept {
    float minS = 0.0f;
    for (uint32_t i = 0; i < gr.headRingCount; ++i) {
        const uint32_t idx = (gr.headRingPos + GolfRig::kHeadRing - 1u - i) % GolfRig::kHeadRing;
        const uint64_t ns = gr.headRingNs[idx];
        if (ns == 0u || ns > poseNs) {
            continue;
        }
        if (static_cast<float>(poseNs - ns) * 1e-9f > kPuttBackWindowS) {
            break;
        }
        const detail::Vec3& p = gr.headRing[idx];
        const float s = ((p.x - gr.ballPos.x) * t.x + (p.z - gr.ballPos.z) * t.z) / upm;
        if (s < minS) {
            minS = s;
        } else if (minS < 0.0f && s - minS > std::max(0.03f, -0.6f * minS)) {
            break;  // came forward from the top: this is the address before the backstroke
        }
    }
    return -minS;
}

// Lie penalty (user, 2026-12-21: "add the shot distance penalty in the rough and bunker ... Look at the code at
// the actual penalty amount"). The game's max power on the current lie is the club's virtual +0x40
// (0x80409FD0, in every club vtable 0x806D56E0 / 0x806D5728 / 0x806D5770 / 0x806D5AE0 ...): lie 2 (rough) ->
// *(param + 0x48), lie 3 (bunker) -> *(param + 0x50), else 1.0 (SDA2 r2 - 0x480), param = *(club + 0x18);
// 0x80408028 compares the swing power against it (0x80407FE8 is the current club's getter). The club tables
// in main.dol (ctors 0x804077C4 / 0x80409E58 / 0x804078E0 / 0x804079DC, 0xA0 bytes per club):
//   WD1 / WD3 0x806D55A0 / 0x806D5640: rough 0.75, bunker 0.25;
//   IR3 / IR5 / IR7 / IR9 0x806D5860 + 0xA0 k: rough 0.75, bunker 0.50;
//   SW 0x8067C008: rough 0.75, bunker 0.75;   PT 0x8067C0A8: 1.0 everywhere.
// Read live from the current club: clubMgr = *(0x806F5B40), club = *(clubMgr + 12 + 4 * *(clubMgr + 44));
// lie = *(u16)(cur + 176), cur = *(*(0x806F5B08) + 1636). Our power is capped at it (launch and meter).
float GolfLieMaxPower(int club, uint32_t* lieOut = nullptr) noexcept {
    if (lieOut != nullptr) {
        *lieOut = 0u;
    }
    const uint32_t clubMgr = Memory::Read32(0x806F5B40u);
    const uint32_t playerMgr = Memory::Read32(0x806F5B08u);
    if (!Memory::Contains(clubMgr, 48u) || !Memory::Contains(playerMgr + 1636u, 4u)) {
        return 1.0f;
    }
    const uint32_t cur = Memory::Read32(playerMgr + 1636u);
    if (!Memory::Contains(cur, 180u)) {
        return 1.0f;
    }
    const uint32_t lie = Memory::Read16(cur + 176u);
    if (lieOut != nullptr) {
        *lieOut = lie;
    }
    if (club < 0 || club > 6 || (lie != 2u && lie != 3u)) {
        return 1.0f;
    }
    const uint32_t clubSlot = clubMgr + 12u + 4u * Memory::Read32(clubMgr + 44u);
    const uint32_t clubObj = Memory::Contains(clubSlot, 4u) ? Memory::Read32(clubSlot) : 0u;
    const uint32_t param = Memory::Contains(clubObj, 0x1Cu) ? Memory::Read32(clubObj + 0x18u) : 0u;
    if (!Memory::Contains(param, 0x58u)) {
        return 1.0f;
    }
    const float v = Memory::ReadFloat32(param + (lie == 2u ? 0x48u : 0x50u));
    // User, 2026-12-21 (run base_1797912967): "the overspeed is 3/4 in rough, 2/4 in bunker. So what would be
    // a 3/4 swing in regular game would be overspeed in bunker." Rough 0.75 and bunker 0.50 for every club
    // (the table's woods 0.25 / SW 0.75 in bunkers are not used); the table value is only logged.
    static float s_loggedV = -1.0f;
    if (std::isfinite(v) && v != s_loggedV) {
        s_loggedV = v;
        std::fprintf(stderr, "[wsr-vr] golf lie %u: club table value %.2f (using %.2f)\n", lie, v, lie == 2u ? 0.75f : 0.50f);
    }
    return lie == 2u ? 0.75f : 0.50f;
}
// Run base_1797911541 (user, with a photo of the vanilla gauge: "currently bunker is 1/4 and rough is 2/4. Should
// be bunker 2/4 and rough 3/4 ... the bar is just shrunk to the correct amount and the original bar is grayed
// out"): the game's value is the fraction of the gauge, and our gauge reads distance (carry ~ power^1.9,
// kGolfCarryExp), so 0.75 as power showed at 0.58. The cap is now that fraction of full distance: power cap =
// GolfLieMaxPower^(1 / kGolfCarryExp) (0.75 -> 0.86, 0.50 -> 0.69, 0.25 -> 0.48).
constexpr float kGolfCarryExp = 1.9f;
float GolfLiePowerCap(int club, uint32_t* lieOut = nullptr) noexcept {
    const float bar = GolfLieMaxPower(club, lieOut);
    return bar < 1.0f ? std::pow(bar, 1.0f / kGolfCarryExp) : 1.0f;
}
// Run base_1797912556 (user: "the swing speed is not correct when in a penalty. All the bunkers do normally is
// lower the overspeed threshold. Let's do that."). main.dol agrees: the gauge (0x8041EAB4) shows power x the
// lie value (the bar's end moves to it), and the over-power curve (0x8040A324) starts at 1.0 instead of the
// club's 1.1 (*(param + 0x40)) when the lie value is below 1. So no distance cap any more: a swing keeps its
// normal power, and one whose power passes the lie's cap (GolfLiePowerCap, the shrunk bar's end) is an
// overspeed. Threshold as a head-speed ratio for GolfOverspeed: the speed whose power reaches the cap with
// this backswing, (cap / (kBackswingBase + (1 - kBackswingBase) b))^(1 / kSwingSpeedExp), when that is below
// full speed (a short backswing that cannot reach the cap keeps the normal kOverspeedRatio).
// Grace range (user, after run base_1797995800: "if the boundry is 75%, 82.5ish% will still be 75% and not hit the
// overspeed"): the overspeed starts kLieGraceBar of the gauge past the bar's end (rough 0.90, bunker 0.65); a
// swing between the two plays as the bar's end (GolfLieGracePower, launch and meter).
constexpr float kLieGraceBar = 0.15f;  // was 0.075 (user: "increase the grace range more")
float GolfLieGracePower(float power, float liePow) noexcept { return liePow < 1.0f ? std::min(power, liePow) : power; }
float GolfOverspeedThreshold(float liePow, float backswing) noexcept {
    if (liePow >= 1.0f) {
        return kOverspeedRatio;
    }
    liePow = std::pow(std::pow(liePow, kGolfCarryExp) + kLieGraceBar, 1.0f / kGolfCarryExp);
    const float bf = kBackswingBase + (1.0f - kBackswingBase) * std::clamp(backswing, 0.0f, 1.0f);
    if (bf <= liePow) {
        return kOverspeedRatio;
    }
    return std::min(kOverspeedRatio, std::pow(liePow / bf, 1.0f / kSwingSpeedExp));
}

bool GolfClubStepLocked(const Mtx34& gameClub, Mtx34& out, const char** stateName) noexcept {
    auto& gr = g_golf;
    *stateName = "rest";
    if (!gr.hasRigPose) {
        return false;
    }
    const DrivingSnapshot driving = OpenXRReadDriving();
    if (!driving.cockpit_active) {
        return false;
    }
    const float upm = gr.upm;
    const float leadGripY = kGolfLeadGripM * upm;
    const float trailGripY = kGolfTrailGripM * upm;
    const float grabRadius = kGolfGrabRadiusM * upm;
    const int lead = gr.clubIsRight ? 0 : 1;
    const int trail = 1 - lead;
    Mtx34 wHand[2]{};
    bool handOk[2]{};
    bool squeezed[2]{};
    for (int h = 0; h < 2; ++h) {
        handOk[h] = GolfHandWorld(driving, h, gr.lastEyePos, GolfActiveYaw(gr), upm, wHand[h]);
        const float sq = driving.hands[h].squeeze;
        squeezed[h] = handOk[h] && (gr.prevSqueeze[h] ? sq > kGolfSqueezeOff : sq > kGolfSqueezeOn);
    }
    const Mtx34 current = gr.hasShownClub && (gr.leadHeld || gr.trailHeld) ? gr.shownClub : gameClub;

    const auto tryGrab = [&](int h, float gripY, bool& held, Mtx34& handFromClub, const char* who) {
        if (squeezed[h] && !gr.prevSqueeze[h] && !held) {
            const detail::Vec3 gp = MtxPoint(current, 0.0f, gripY, 0.0f);
            const float dx = wHand[h][3] - gp.x, dy = wHand[h][7] - gp.y, dz = wHand[h][11] - gp.z;
            const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d <= grabRadius) {
                held = true;
                handFromClub = GolfHandFromClub(gr.clubIsRight, gripY, kGolfShaftAxis);
                std::fprintf(stderr, "[wsr-vr] golf club grab %s hand=%d dist=%.2fu (%.2f m)\n", who, h, d, d / upm);
            } else {
                std::fprintf(stderr, "[wsr-vr] golf club grab missed %s hand=%d dist=%.2fu (%.2f m, max %.2f m)\n", who,
                             h, d, d / upm, kGolfGrabRadiusM);
            }
        }
        if (!squeezed[h] && held) {
            held = false;
            std::fprintf(stderr, "[wsr-vr] golf club release %s hand=%d\n", who, h);
        }
    };
    tryGrab(lead, leadGripY, gr.leadHeld, gr.leadFromClub, "lead");
    tryGrab(trail, trailGripY, gr.trailHeld, gr.trailFromClub, "trail");
    gr.prevSqueeze[0] = squeezed[0];
    gr.prevSqueeze[1] = squeezed[1];

    const auto now = std::chrono::steady_clock::now();
    const float dt = std::clamp(std::chrono::duration<float>(now - gr.lastClubStep).count(), 0.0f, 0.05f);
    gr.lastClubStep = now;

    const bool bothHeld = gr.leadHeld && gr.trailHeld;
    if (bothHeld && !gr.bothHeldPrev) {
        gr.addressArmed = true;
        gr.addressRecenterSent = false;
        gr.addressStart = now;
        std::fprintf(stderr, "[wsr-vr] golf address: both hands on the club -> B + recenter (A only in the contact zone)\n");
    }
    gr.bothHeldPrev = bothHeld;

    if (!gr.leadHeld && !gr.trailHeld) {
        gr.hasLooseDir = false;
        gr.hasShownClub = false;
        gr.remoteCorrValid = false;
        gr.hasPrevHead = false;
        gr.contactUntil = {};
        return false;
    }
    gr.leadFromClub = GolfHandFromClub(gr.clubIsRight, leadGripY, kGolfShaftAxis);
    gr.trailFromClub = GolfHandFromClub(gr.clubIsRight, trailGripY, kGolfShaftAxis);
    Mtx34 club{};
    if (bothHeld) {
        // Two hands: rigid on the lead controller, shaft along its aim -Z (the trail hand only has to
        // be on the club).
        *stateName = "two-hand";
        club = MulMtx34(wHand[lead], gr.leadFromClub);
        gr.hasLooseDir = false;
    } else {
        // One hand: loose. The shaft lags behind the hand's own direction, so a fast swing lets the
        // head trail out to the side.
        const int h = gr.leadHeld ? lead : trail;
        *stateName = gr.leadHeld ? "lead-loose" : "trail-loose";
        club = MulMtx34(wHand[h], gr.leadHeld ? gr.leadFromClub : gr.trailFromClub);
        detail::Vec3 target = MtxAxisY(club);
        if (detail::Normalize(target)) {
            if (!gr.hasLooseDir) {
                gr.looseDir = target;
                gr.hasLooseDir = true;
            }
            const float a = 1.0f - std::exp(-kGolfLooseRate * dt);
            detail::Vec3 d{gr.looseDir.x + (target.x - gr.looseDir.x) * a,
                           gr.looseDir.y + (target.y - gr.looseDir.y) * a,
                           gr.looseDir.z + (target.z - gr.looseDir.z) * a};
            if (detail::Normalize(d)) {
                gr.looseDir = d;
                const detail::Vec3 pivot{wHand[h][3], wHand[h][7], wHand[h][11]};
                club = RotateAbout(club, MinimalRotation(target, d), pivot);
            }
        }
    }
    gr.shownClub = club;
    gr.hasShownClub = true;
    // Real club length for the player: scale the model about its grip end (columns only, so the
    // rigid grip placement above still puts the grip points in the hands).
    const float s = GolfClubScale(gr);
    out = club;
    for (int r = 0; r < 3; ++r) {
        out[r * 4 + 0] *= s;
        out[r * 4 + 1] *= s;
        out[r * 4 + 2] *= s;
    }

    // Contact-gated swing (user, 2026-12-14: "just do the contact gated swing to make it more accurate
    // to the original game"). The game's own swing logic decides the shot; we only make its remote
    // the drawn club and hold A while the club head is at the ball.
    gr.remoteCorrValid = false;
    if (bothHeld) {
        // (1) Virtual remote: the right controller as if rigidly fixed on the drawn club. In seat space,
        //     Both hand frames are aim frames, so the virtual right aim is
        //     Av = R(lead aim) R(lead<-club) R(right<-club)^T, and StepOpenXR's raw orientation (the
        //     right AIM pose A) is right-multiplied by C = A^T Av (seat space; the seat->app rotation
        //     cancels).
        const auto& rh = driving.hands[1];
        const auto& lh = driving.hands[lead];
        if (rh.aim_valid && lh.aim_valid) {
            const auto rot = [](const std::array<float, 12>& m) {
                return Mtx34{m[0], m[1], m[2], 0.0f, m[4], m[5], m[6], 0.0f, m[8], m[9], m[10], 0.0f};
            };
            const auto rotOf = [](const Mtx34& m) {
                return Mtx34{m[0], m[1], m[2], 0.0f, m[4], m[5], m[6], 0.0f, m[8], m[9], m[10], 0.0f};
            };
            const auto transpose = [](const Mtx34& m) {
                return Mtx34{m[0], m[4], m[8], 0.0f, m[1], m[5], m[9], 0.0f, m[2], m[6], m[10], 0.0f};
            };
            const Mtx34& rightFromClub = lead == 1 ? gr.leadFromClub : gr.trailFromClub;
            const Mtx34 av = MulMtx34(MulMtx34(rot(lh.seat_from_aim), rotOf(gr.leadFromClub)), transpose(rotOf(rightFromClub)));
            const Mtx34 c = MulMtx34(transpose(rot(rh.seat_from_aim)), av);
            for (int i = 0; i < 3; ++i) {
                for (int j = 0; j < 3; ++j) {
                    gr.remoteCorr[i * 3 + j] = c[i * 4 + j];
                }
            }
            gr.remoteCorrValid = true;
        }

        // (2) Contact zone: the club head (model (0, shaft top, 0) on the drawn, scaled club) within
        //     20 cm of the ball horizontally and from 50 cm below to 15 cm above its centre.
        const float topY = gr.clubLenIndex >= 0 ? kGolfClubLens[gr.clubLenIndex].modelUnits : 8.0f;
        const detail::Vec3 head = MtxPoint(out, 0.0f, topY, 0.0f);
        const float hx = head.x - gr.ballPos.x, hz = head.z - gr.ballPos.z, hy = head.y - gr.ballPos.y;
        const float horiz = std::sqrt(hx * hx + hz * hz) / upm;
        const bool inZone = gr.hasBall && horiz < 0.20f && hy / upm < 0.15f && hy / upm > -0.50f;
        // Head speed over the time between the two hand poses, not the guest frame time. Run
        // base_1797373402: the poses (published by the XR thread at 90 Hz, with skipped slots) repeat on
        // some guest frames and advance two slots on others, so distance / guest dt read 0, then double:
        // a drive read 21.2 then 67.7 m/s, and the 1.5x spike guard cut it to 31.8. A guest frame with
        // no new pose is skipped (prevHead kept); the next one measures across the real interval.
        const uint64_t poseNs = driving.published_ns;
        if (gr.hasPrevHead && poseNs != 0u && poseNs == gr.prevHeadNs) {
            (void)inZone;
            return true;  // same pose as last frame: nothing moved
        }
        // Run base_1797995800 (user: "regular shots sometimes go either too powerful or too short"): the poses are
        // located for the display time (sample_ns) but were divided by the gaps between publications, which jitter:
        // a drive read 19.1 m/s at the ball and 59.7 one pose later; other swings 44.6 / 12.8 / 40.3. Now the
        // sample times are used (published_ns only when there is none).
        const uint64_t poseT = driving.sample_ns;
        if (gr.hasPrevHead && poseT != 0u && poseT == gr.prevHeadT) {
            return true;  // published again for the same instant
        }
        const float publishDt = gr.hasPrevHead && poseNs > gr.prevHeadNs && gr.prevHeadNs != 0u
                                    ? std::clamp(static_cast<float>(poseNs - gr.prevHeadNs) * 1e-9f, 0.004f, 0.06f)
                                    : dt;
        const float poseDt = gr.hasPrevHead && poseT > gr.prevHeadT && gr.prevHeadT != 0u
                                 ? std::clamp(static_cast<float>(poseT - gr.prevHeadT) * 1e-9f, 0.004f, 0.06f)
                                 : publishDt;
        if (driving.head_tracked) {  // backswing sample: mean grip height minus head height (seat, m)
            float sum = 0.0f;
            int n = 0;
            for (int hnd = 0; hnd < 2; ++hnd) {
                if (driving.hands[hnd].grip_valid) {
                    sum += driving.hands[hnd].seat_from_grip[7];
                    ++n;
                }
            }
            if (n > 0) {
                gr.backswingRel[gr.backswingHead] = sum / static_cast<float>(n) - driving.seat_from_head[7];
                gr.backswingAt[gr.backswingHead] = now;
                gr.backswingHead = (gr.backswingHead + 1u) % GolfRig::kBackswingRing;
            }
        }
        float speed = 0.0f;
        if (gr.hasPrevHead && poseDt > 1e-4f) {
            const float vx = head.x - gr.prevHead.x, vy = head.y - gr.prevHead.y, vz = head.z - gr.prevHead.z;
            speed = std::sqrt(vx * vx + vy * vy + vz * vz) / upm / poseDt;
        }
        // Face angle of this pose (face normal = model -Z of the drawn club, vs the target line).
        const detail::Vec3 faceTarget = GolfTargetLine(gr);
        const float faceNow = GolfAngleFromTarget(faceTarget, detail::Vec3{-out[2], -out[6], -out[10]});
        // Address face (run base_1797383434: faces read -6 to -32 deg, mostly closed, and every
        // off-line shot started left). While the club is held still at the ball with A held (step-up),
        // the face angle is averaged; the contact face is measured from it, so the way the player holds
        // the controller does not aim the shot.
        if (gr.stepUpActive && gr.hasPrevHead && speed < 0.5f && horiz < 0.15f) {
            const float f = std::clamp(faceNow, -0.5236f, 0.5236f);  // at most 30 deg
            gr.addressFaceRad = gr.addressFaceValid ? gr.addressFaceRad + 0.1f * (f - gr.addressFaceRad) : f;
            gr.addressFaceValid = true;
        }
        // (3) Own contact: the head's path this frame crosses a vertical cylinder around the ball:
        //     within kGolfHitRadiusM horizontally, from the ball's top (+ kGolfHitAboveM) down into the
        //     ground (kGolfHitBelowM; no floor to feel in VR), moving forward along the target line.
        //     Run base_1797348066: the old 3D sphere test missed a 27 m/s swing that passed 1 cm from the
        //     ball horizontally and 13 cm below its origin.
        // The shot's own speed readings, used by a contact and by the live meter (user: "my pratice swings read
        // different than my actual swings on shot meter": the live meter smoothed the one-pose speed over 50 ms,
        // which read 80-93 % of the shot's speed for the same swing).
        // Clubs: the head's path length over the last poses, at least 2 and at least 30 ms, so one bad pose does
        // not decide the shot (run base_1797996916: 4 of 11 club contacts still rested on one 42-44 ms step, e.g.
        // 16.9 m/s right after a step of 39.5). Short, because the club speeds up into the ball. -1 = no reading.
        const auto clubRead = [&](int& poses, float& span) -> float {
            constexpr float kSpanMinS = 0.030f, kSpanMaxS = 0.090f;
            detail::Vec3 q = head;
            float path = 0.0f;
            poses = 0;
            span = 0.0f;
            for (uint32_t i = 0; poseT != 0u && gr.hasPrevHead && i < gr.headRingCount && (poses < 2 || span < kSpanMinS); ++i) {
                const uint32_t idx = (gr.headRingPos + GolfRig::kHeadRing - 1u - i) % GolfRig::kHeadRing;
                const uint64_t at = gr.headRingT[idx];
                if (at == 0u || at >= poseT || static_cast<float>(poseT - at) * 1e-9f > kSpanMaxS) {
                    break;
                }
                const detail::Vec3& p = gr.headRing[idx];
                path += std::sqrt((q.x - p.x) * (q.x - p.x) + (q.y - p.y) * (q.y - p.y) + (q.z - p.z) * (q.z - p.z));
                span = static_cast<float>(poseT - at) * 1e-9f;
                q = p;
                ++poses;
            }
            return poses > 0 ? std::min(path / upm / span, kGolfMaxHeadSpeedMps) : -1.0f;
        };
        // Putter: travel along this frame's stroke direction over the last 80 ms (at least 30 ms), bent and scaled
        // by the backswing (GolfPuttEffectiveMps, kPuttBackWeight); mps is the head speed the launch and meter take.
        struct PuttRead {
            float mps, headMps, spanMs, back, scale, eff;
        };
        const auto puttRead = [&](const detail::Vec3& d, const detail::Vec3& t) -> PuttRead {
            constexpr float kPuttSpeedWindowS = 0.080f, kPuttSpeedMinS = 0.030f;
            const float len = std::sqrt(d.x * d.x + d.z * d.z);
            float best = -1.0f, bestSpan = 0.0f;
            for (uint32_t i = 0; poseNs != 0u && i < gr.headRingCount; ++i) {
                const uint32_t idx = (gr.headRingPos + GolfRig::kHeadRing - 1u - i) % GolfRig::kHeadRing;
                if (gr.headRingNs[idx] == 0u || gr.headRingNs[idx] >= poseNs) {
                    continue;
                }
                const float span = static_cast<float>(poseNs - gr.headRingNs[idx]) * 1e-9f;
                if (span > kPuttSpeedWindowS) {
                    break;
                }
                if (span >= kPuttSpeedMinS && len > 1e-6f) {
                    const detail::Vec3& p = gr.headRing[idx];
                    const float along = ((head.x - p.x) * d.x + (head.z - p.z) * d.z) / len;
                    best = std::max(0.0f, along) / upm / span;
                    bestSpan = span;
                }
            }
            PuttRead out{};
            out.spanMs = bestSpan * 1000.0f;
            out.back = GolfPuttBackswingLocked(gr, t, poseNs, upm);
            out.headMps = std::min(best >= 0.0f ? best : speed, kGolfMaxHeadSpeedMps);
            out.scale = 1.0f + kPuttBackWeight * (std::clamp(out.back / kPuttBackRefM, 0.0f, 2.0f) - 1.0f);
            out.eff = std::min(GolfPuttEffectiveMps(out.headMps) * out.scale, kPuttMaxMps);
            out.mps = GolfPuttHeadMps(out.eff);
            return out;
        };
        // Live meter reading of this pose, taken before the pose enters the ring.
        float meterRead = speed;
        if (gr.hasPrevHead && gr.clubLenIndex != 7) {
            int poses = 0;
            float span = 0.0f;
            const float read = clubRead(poses, span);
            meterRead = read >= 0.0f ? read : speed;
        } else if (gr.hasPrevHead && gr.hasBall) {
            // Forward strokes only, as a contact: the backstroke is no shot.
            const detail::Vec3 d{head.x - gr.prevHead.x, 0.0f, head.z - gr.prevHead.z};
            const detail::Vec3 t = GolfTargetLine(gr);
            meterRead = d.x * t.x + d.z * t.z > 0.5f * std::sqrt(d.x * d.x + d.z * d.z) ? puttRead(d, t).mps : 0.0f;
        }
        // Step-up guard (GolfRig::stepGuard). The first 60 ms are skipped: a pose may still use the old view.
        if (gr.stepGuard && gr.hasBall) {
            constexpr float kGuardBackM = 0.15f, kGuardRestM = 0.30f, kGuardRestMps = 0.35f, kGuardRestS = 0.10f;
            if (now - gr.stepGuardAt < std::chrono::milliseconds(60)) {
                gr.headRingCount = 0u;  // the backswing and speed windows start after the jump
                gr.stepGuardFrontM = -1e9f;
                gr.stepGuardStillS = 0.0f;
            } else {
                const float along =
                    ((head.x - gr.ballPos.x) * faceTarget.x + (head.z - gr.ballPos.z) * faceTarget.z) / upm;
                gr.stepGuardFrontM = std::max(gr.stepGuardFrontM, along);
                const bool rest = gr.hasPrevHead && speed < kGuardRestMps && horiz < kGuardRestM;
                gr.stepGuardStillS = rest ? gr.stepGuardStillS + poseDt : 0.0f;
                const bool drawnBack = gr.stepGuardFrontM - along >= kGuardBackM;
                // A club (not the putter) at 6 m/s or more is a swing, wherever it started.
                if (drawnBack || gr.stepGuardStillS >= kGuardRestS || (gr.clubLenIndex != 7 && speed >= 6.0f)) {
                    gr.stepGuard = false;
                    std::fprintf(stderr, "[wsr-vr] golf step-up: strokes count from now (%s) after %.2f s\n",
                                 drawnBack ? "drawn back" : gr.stepGuardStillS >= kGuardRestS ? "at rest" : "swing",
                                 std::chrono::duration<float>(now - gr.stepGuardAt).count());
                }
            }
        }
        bool spinContactFrame = false;
        // Putter gate 0.4 m/s (run base_1797911541: "impossible to hit the ball with low speed"; was 1.0).
        if (gr.hasPrevHead && gr.hasBall && speed > (gr.clubLenIndex == 7 ? 0.4f : 1.0f)) {
            const detail::Vec3 d{head.x - gr.prevHead.x, head.y - gr.prevHead.y, head.z - gr.prevHead.z};
            const float dh = d.x * d.x + d.z * d.z;
            float u = dh > 1e-8f ? ((gr.ballPos.x - gr.prevHead.x) * d.x + (gr.ballPos.z - gr.prevHead.z) * d.z) / dh
                                 : 0.0f;
            u = std::clamp(u, 0.0f, 1.0f);
            const float qx = gr.prevHead.x + d.x * u - gr.ballPos.x, qz = gr.prevHead.z + d.z * u - gr.ballPos.z;
            const float qy = gr.prevHead.y + d.y * u - gr.ballPos.y;  // head height at the crossing
            const float missM = std::sqrt(qx * qx + qz * qz) / upm;
            const bool heightOk = qy <= 1.0f + kGolfHitAboveM * upm && qy >= -kGolfHitBelowM * upm;
            const detail::Vec3 t = GolfTargetLine(gr);
            // Forward and along the line: within 60 deg of the target line (cos 60 = 0.5 of the horizontal
            // path). Run base_1797451898: 12 frames after a step-up, a 1.1 m/s putter move at 79 deg to
            // the line (a sideways bump, no stroke) counted as a putt and rolled the ball 8.5 u.
            const bool forward = d.x * t.x + d.z * t.z > 0.5f * std::sqrt(dh);
            // One contact per 1.5 s, launched or not. Run base_1797375079: the launch cleared contactValid,
            // so the follow-through one frame later counted as a new contact, and a putt launched twice
            // (f 13012 and 13013).
            const bool fresh = gr.contactAt == std::chrono::steady_clock::time_point{} ||
                               now - gr.contactAt > std::chrono::milliseconds(1500);
            static uint32_t s_nearLogs = 0u;
            if (missM < 0.40f && speed > 3.0f && s_nearLogs < 80u) {  // TEMP glf-hit
                ++s_nearLogs;
                std::fprintf(stderr,
                             "[wsr-vr] glf-hit near: miss=%.3f m height=%.2f m speed=%.1f m/s forward=%d fresh=%d u=%.2f\n",
                             missM, qy / upm, speed, forward ? 1 : 0, fresh ? 1 : 0, u);
            }
            const float miss = missM;
            if (gr.stepGuard && missM <= kGolfHitRadiusM && heightOk && forward && fresh) {
                static uint32_t s_guardLogs = 0u;
                if (s_guardLogs < 60u) {
                    ++s_guardLogs;
                    std::fprintf(stderr, "[wsr-vr] golf step-up: club moved into place at %.2f m/s, not a stroke\n", speed);
                }
            }
            if (missM <= kGolfHitRadiusM && heightOk && forward && fresh && !gr.stepGuard) {
                // Putter (user, 2026-12-21: putting "just feels bad", picked "distance unpredictable"): the
                // one-pose speed swings with the pose interval (published_ns, 90 Hz with skipped slots) and
                // counts vertical motion. Similar strokes read 4.6-9.5 m/s (run base_1797908991). A putt now
                // uses the head's horizontal travel along this frame's stroke direction over the poses of the
                // last kPuttSpeedWindowS (at least kPuttSpeedMinS of history), falling back to the one-pose speed.
                // Run base_1797909871 (user: "Putts still don't feel great. Use their backswing."): the putt's
                // strength is now the backswing length (GolfPuttBackswingLocked); the windowed speed is logged only.
                // Run base_1797995006 (user: "some of my putts were just completely missed"): this is now worked out
                // before the contact is taken. The putter brushing the edge of the contact cylinder at 0.0-0.3 m/s
                // took the contact, was then ignored as a tap, and blocked the next 1.5 s: a real stroke 0.3 s later
                // went through the ball unseen. A brush below kGolfMinSpeedMps, or more than 40 deg off the line
                // (-56 and 54 deg brushes rolled the ball 1-2 cm), or while the game still finishes the last shot
                // (address step 11 / 13), leaves everything as it was, so the next pose is tested again.
                float puttMps = 0.0f;
                bool puttOk = true;
                if (gr.clubLenIndex == 7) {
                    const PuttRead pr = puttRead(d, t);
                    puttMps = pr.mps;
                    const float pathDeg = GolfAngleFromTarget(t, d) * 57.2958f;
                    if (puttMps < kGolfMinSpeedMps[7] || std::fabs(pathDeg) > 40.0f || GolfShotFinishing(gr)) {
                        static uint32_t s_brushLogs = 0u;
                        if (s_brushLogs < 60u) {
                            ++s_brushLogs;
                            std::fprintf(stderr, "[wsr-vr] golf putter brush, not a stroke: %.2f m/s path %.0f deg address step %u\n",
                                         puttMps, pathDeg, gr.addressStep);
                        }
                        puttOk = false;
                    } else {
                    std::fprintf(stderr,
                                 "[wsr-vr] golf putt: %.0f ms window, head %.2f m/s (one pose %.2f), backswing %.1f cm x%.2f -> effective "
                                 "%.2f m/s, flat roll %.1f yd\n",
                                 pr.spanMs, pr.headMps, speed, pr.back * 100.0f, pr.scale, pr.eff, kPuttRollU * pr.eff * pr.eff / 9.144f);
                    }
                }
                if (puttOk) {
                // Face at the crossing (fraction u of the way from the previous pose), not at this pose:
                // at 40 m/s the face turns tens of degrees between two poses near impact. Then measured
                // from the address face when one was taken.
                float dFace = faceNow - gr.prevFaceRad;
                dFace = std::remainder(dFace, 6.2831853f);
                const float faceAtBall = gr.prevFaceRad + u * dFace;
                const float faceRel = gr.addressFaceValid ? faceAtBall - gr.addressFaceRad : faceAtBall;
                gr.contactValid = true;
                gr.contactAt = now;
                // Run base_1797370301: a 3-frame mean cut the contact speed by ~40 % (35.2 -> 21.7 m/s),
                // because the club is still accelerating into the ball. Now: this frame's speed, limited to
                // 1.5x the frame before (a single-frame tracking spike, e.g. 85.5 m/s, cannot launch a rocket),
                // times the controller gain (a controller has no club inertia, so real swings read slow).
                // Run base_1797374775: even with pose timing, the 1.5x guard cut a 46.2 m/s iron swing to
                // 18.0 m/s (previous interval ~12 m/s). The guard is gone; only an absolute cap of 70 m/s
                // remains against a tracking jump (the user's real swings read 37-46 m/s).
                // Putts keep 1:1 speed (slow strokes, no inertia problem).
                gr.contactSpeedMps =
                    std::min(speed, kGolfMaxHeadSpeedMps) * (gr.clubLenIndex == 7 ? 1.0f : kGolfControllerSpeedGain);
                if (gr.clubLenIndex == 7) {
                    gr.contactSpeedMps = puttMps;
                } else if (poseT != 0u) {
                    int poses = 0;
                    float span = 0.0f;
                    const float read = clubRead(poses, span);
                    if (read >= 0.0f) {
                        gr.contactSpeedMps = read * kGolfControllerSpeedGain;
                    }
                    const float atBall = gr.contactSpeedMps;
                    for (uint32_t i = 0; i < GolfRig::kMeterRing; ++i) {
                        if (gr.meterRingAt[i] != std::chrono::steady_clock::time_point{} &&
                            std::chrono::duration<float>(now - gr.meterRingAt[i]).count() <= kGolfPeakBackS) {
                            gr.contactSpeedMps = std::max(gr.contactSpeedMps, gr.meterRing[i]);
                        }
                    }
                    std::fprintf(stderr,
                                 "[wsr-vr] golf club speed: peak so far %.1f, at the ball %.1f m/s over %d poses / %.0f ms (one pose: %.1f by sample time, %.1f by "
                                 "delivery time; before it %.1f, %.1f)\n",
                                 gr.contactSpeedMps, atBall, poses, span * 1000.0f, speed, speed * poseDt / publishDt, gr.speedHist[0],
                                 gr.speedHist[1]);
                }
                gr.contactFaceRad = faceRel;
                gr.contactPathRad = GolfAngleFromTarget(t, d);
                gr.contactBackswing = GolfBackswingPeakLocked(gr, now);
                gr.contactHeightM = qy / upm;
                gr.meterHitBackswing = gr.contactBackswing;
                std::fprintf(stderr,
                             "[wsr-vr] golf contact face: pose %.1f deg, previous %.1f deg, at ball (u=%.2f) %.1f deg, "
                             "address %s%.1f deg -> %.1f deg\n",
                             faceNow * 57.2958f, gr.prevFaceRad * 57.2958f, u, faceAtBall * 57.2958f,
                             gr.addressFaceValid ? "" : "(none) ", gr.addressFaceRad * 57.2958f, faceRel * 57.2958f);
                gr.contactTarget = t;
                gr.meterHitMps = gr.contactSpeedMps;
                gr.meterHitLieMax = GolfLieMaxPower(gr.clubLenIndex);
                gr.meterHitClub = gr.clubLenIndex;
                gr.meterHitAt = now;
                gr.meterHitBall = gr.ballPos;
                gr.meterHitTarget = t;
                gr.launchRequested = true;  // WsrVRObserveGolfShotState launches the ball
                gr.launchRequestAt = now;
                // Backspin window (putts have none). Strength as the game's (clamp(+72, 0.125, 0.75) -
                // 0.125) / 0.625 (0x80420890 loc 0x80420EBC, r2+560 / r2+556), with +72 = our power.
                gr.spinPending = false;
                gr.spinWindow = gr.clubLenIndex >= 0 && gr.clubLenIndex != 7;
                gr.spinStart = now;
                gr.spinContactMps = std::max(speed, 1.0f);
                gr.spinStrength =
                    (std::clamp(gr.contactSpeedMps / kGolfFullSwingMps, 0.125f, 0.75f) - 0.125f) / 0.625f;
                gr.spinU = 0.0f;
                gr.spinMinRatio = 1.0f;
                spinContactFrame = true;
                std::fprintf(stderr,
                             "[wsr-vr] golf contact f=%llu speed=%.1f m/s path=%.1f deg face=%.1f deg miss=%.3f m target=(%.3f,%.3f) "
                             "backswing=%.2f height=%.2f m power=%.2f overspeed=%.2f divot=%.2f -> launch requested\n",
                             static_cast<unsigned long long>(g_policy.guest_frame_counter), speed,
                             gr.contactPathRad * 57.2958f, gr.contactFaceRad * 57.2958f, miss, t.x, t.z, gr.contactBackswing,
                             gr.contactHeightM, GolfSwingPower(gr.contactSpeedMps, gr.contactBackswing),
                             GolfOverspeed(gr.contactSpeedMps), GolfDivot(gr.contactHeightM));
                }
            }
        }
        if (gr.spinWindow && !spinContactFrame && gr.hasPrevHead &&
            std::chrono::duration<float>(now - gr.spinStart).count() <= kGolfSpinWindowS) {
            const float r = speed / gr.spinContactMps;
            const float q = std::clamp((kGolfSpinStillHigh - r) / (kGolfSpinStillHigh - kGolfSpinStillLow), 0.0f, 1.0f);
            gr.spinU = std::min(1.0f, gr.spinU + q * poseDt / kGolfSpinFillS);
            gr.spinMinRatio = std::min(gr.spinMinRatio, r);
        }
        if (!gr.hasPrevHead) {  // the view or the club jumped: the club-speed window must not reach across it
            gr.headRingT[(gr.headRingPos + GolfRig::kHeadRing - 1u) % GolfRig::kHeadRing] = 0u;
        }
        gr.prevHead = head;
        gr.hasPrevHead = true;
        gr.prevHeadNs = poseNs;
        gr.prevHeadT = poseT;
        gr.headRing[gr.headRingPos] = head;
        gr.headRingNs[gr.headRingPos] = poseNs;
        gr.headRingT[gr.headRingPos] = poseT;
        gr.headRingPos = (gr.headRingPos + 1u) % GolfRig::kHeadRing;
        gr.headRingCount = std::min(gr.headRingCount + 1u, GolfRig::kHeadRing);
        gr.prevFaceRad = faceNow;
        gr.speedHist[1] = gr.speedHist[0];
        gr.speedHist[0] = speed;
        // Meter feed (user, run base_1797393586: "the shot meter needs filtering"): the per-pose head speed
        // jumps with tracking noise. A median of the last 3 removes single spikes, and a held club's jitter below
        // 1.0 m/s (putter 0.3) reads as 0. The reading is the shot's own (meterRead); the old 50 ms smoothing on
        // top made practice swings read low and is gone.
        {
            float* h = gr.meterRawHist;
            h[2] = h[1];
            h[1] = h[0];
            h[0] = std::min(meterRead, kGolfMaxHeadSpeedMps);
            const float med = std::max(std::min(h[0], h[1]), std::min(std::max(h[0], h[1]), h[2]));
            gr.meterLiveMps = med;
            const float gate = gr.clubLenIndex == 7 ? 0.3f : 1.0f;
            if (med < gate && gr.meterLiveMps < gate) {
                gr.meterLiveMps = 0.0f;
            }
            // (Run base_1797911541: the putter meter shows head speed again, as the putt does.)
            gr.meterRing[gr.meterRingPos] = gr.meterLiveMps;
            gr.meterRingAt[gr.meterRingPos] = now;
            gr.meterRingPos = (gr.meterRingPos + 1u) % GolfRig::kMeterRing;
            // A club shot waiting for its launch follows the swing's peak (kGolfPeakAfter).
            if (gr.launchRequested && gr.clubLenIndex != 7 && now - gr.launchRequestAt <= kGolfPeakAfter &&
                gr.meterLiveMps > gr.contactSpeedMps) {
                gr.contactSpeedMps = gr.meterLiveMps;
                gr.meterHitMps = gr.meterLiveMps;
                gr.spinStrength = (std::clamp(gr.contactSpeedMps / kGolfFullSwingMps, 0.125f, 0.75f) - 0.125f) / 0.625f;
            }
        }
        gr.meterLiveAt = now;
        if (gr.meterLiveMps >= gr.meterPeakMps) {
            gr.meterPeakMps = gr.meterLiveMps;
            gr.meterPeakAt = now;
        }
        // A is no longer held in the zone: a backswing starts at the ball, so the zone's A window made
        // the game fire on backswings (user, run base_1797364560). A is pressed only by a contact (3).
        (void)inZone;
    } else {
        gr.hasPrevHead = false;
        gr.contactUntil = {};
    }
    return true;
}

}  // namespace

// Golf address and contact gate (user, 2026-12-14). When both hands take the club: B ("Reset
// stance") and one remote recenter for 100 ms. A (WSR Golf: a swing with A held is a shot, without A
// a practice swing) is held for 400 ms from a club-face contact (GolfClubStepLocked (3)) only, so
// backswings and waggles never shoot (2026-12-15). Polled by StepOpenXR in scene 14.
uint32_t WsrVRGolfAddressPulse() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& gr = g_golf;
    const auto now = std::chrono::steady_clock::now();
    const bool fresh = now - gr.lastClubStep < std::chrono::milliseconds(100);
    uint32_t bits = 0u;
    (void)fresh;  // bit 0 (A) is never set any more: shots come only from WsrVRObserveGolfShotState
    // The game still at step 5 (not ready for a shot) with both hands on the club and the address calc running:
    // send the pulse again (B + recenter), at most every 1.5 s. Run base_1797995006: the club was taken just before
    // step 5, so the first pulse was lost and a putt 1.2 s later was refused; a pulse older than step 5 is now
    // repeated after 0.3 s.
    if (!gr.addressArmed && gr.leadHeld && gr.trailHeld && gr.addressStep == 5u &&
        now - gr.addressStepAt < std::chrono::milliseconds(200) &&
        now - gr.addressStepSince > std::chrono::milliseconds(300) &&
        now - gr.addressStart > std::chrono::milliseconds(gr.addressStart < gr.addressStepSince ? 300 : 1500)) {
        gr.addressArmed = true;
        gr.addressRecenterSent = false;
        gr.addressStart = now;
        std::fprintf(stderr, "[wsr-vr] golf address re-sent: the address state is still at step 5\n");
    }
    if (gr.addressArmed) {
        if (!(gr.leadHeld && gr.trailHeld)) {
            gr.addressArmed = false;
        } else if (std::chrono::duration<float>(now - gr.addressStart).count() < 0.10f) {
            bits |= 2u;
            if (!gr.addressRecenterSent) {
                gr.addressRecenterSent = true;
                bits |= 4u;
            }
        } else {
            gr.addressArmed = false;
        }
    }
    return bits;
}

// Own club-face launch (user, 2026-12-15). Entry observer on the Golf shot-state calcs 0x803F7E48 /
// 0x803F7FB8, the only callers of the game's shot commit func_803FA4F0(playerMgr) and ball launch
// func_80410CAC(ballMgr) (NOTES "Hit trigger rewrite"). When GolfClubStepLocked recorded a club-face
// contact in the last 250 ms and the ball is at rest (ball +0x60 == 0x00010000), this calls those two
// functions here, in the same context the game uses: the power the commit reads
// (*(entry + 136), entry = *(cur + 232 + 4 * *(u8)(cur + 80)), cur = *(playerMgr + 1636)) is set from
// the head speed first. The launch frame then gets our velocity, direction and curve
// (GolfLaunchApplyLocked). The game's own swing detection gets no remote motion and no A
// (StepOpenXR, scene 14). Globals: playerMgr = *(0x806F5B08), ballMgr = *(0x806F5B80), ball = ballMgr + 4816.
// Vanilla backspin, ported (user 2026-12-18; NOTES.md "Run base_1797649982"). Once our contact's
// stillness window has closed: f24 = 0x8035B28C(FLog(0.7), u) (the game's power curve, 0x80420890 loc
// 0x80420E34..0x80420EB8, called as the game calls it), reading = min(f24, strength) (loc 0x80420F08..
// 0x80420F60; the running maximum is this, as u only grows), then ball +0xA0 = 0x80407CA8(reading), the
// game's per-club conversion (course vfunc +20, as 0x80414B74 applies shot +124). Guest calls are made
// outside g_policy_mutex, like the hit sound.
void GolfSpinApply() noexcept {
    float u = 0.0f, strength = 0.0f, minRatio = 1.0f;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& gr = g_golf;
        if (gr.spinWindow &&
            std::chrono::duration<float>(std::chrono::steady_clock::now() - gr.spinStart).count() > kGolfSpinWindowS) {
            gr.spinWindow = false;
            gr.spinPending = true;
        }
        if (!gr.spinPending) {
            return;
        }
        gr.spinPending = false;
        u = gr.spinU;
        strength = gr.spinStrength;
        minRatio = gr.spinMinRatio;
    }
    const uint32_t ballMgr = Memory::Read32(0x806F5B80u);
    const uint32_t ball = Memory::Contains(ballMgr + 4804u, 4u) ? Memory::Read32(ballMgr + 4804u) : 0u;
    if (!Memory::Contains(ball, 0x100u) || !Memory::Contains(Memory::Read32(0x806F5B40u), 0x40u)) {
        std::fprintf(stderr, "[wsr-vr] golf backspin: no ball or course (ball %08X), u=%.3f not applied\n", ball, u);
        return;
    }
    if (Memory::Read8(ball + 96u) != 1u || Memory::Read8(ball + 97u) != 0u) {
        std::fprintf(stderr, "[wsr-vr] golf backspin: ball not in flight, u=%.3f not applied\n", u);
        return;
    }
    GuestInterruptCallbackContext interrupt;
    CpuContext* cpu = interrupt.get();
    cpu->fpr[1].d = 0.7;  // r2+296
    MKW_GUEST_FUNC(8013B9B0)(cpu);  // nw4r::math::detail::FLog
    const double k = cpu->fpr[1].d;
    cpu->fpr[1].d = k;
    cpu->fpr[2].d = u;
    MKW_GUEST_FUNC(8035B28C)(cpu);
    float f24 = static_cast<float>(cpu->fpr[1].d);
    if (!std::isfinite(f24)) f24 = 0.0f;
    const float reading = std::max(0.0f, std::min(f24, strength));
    cpu->fpr[1].d = reading;
    MKW_GUEST_FUNC(80407CA8)(cpu);
    float spin = static_cast<float>(cpu->fpr[1].d);
    if (!std::isfinite(spin)) spin = 0.0f;
    Memory::WriteFloat32(ball + 0xA0u, spin);
    std::fprintf(stderr,
                 "[wsr-vr] golf backspin: stillness u=%.3f (lowest head/contact speed %.2f) -> curve %.3f, strength %.3f "
                 "-> reading %.3f -> ball +0xA0=%.4f\n",
                 u, minRatio, f24, strength, reading, spin);
}

// Landing prediction for our own launch (user 2026-12-21, shot window: the vanilla camera should show where the
// ball lands). The game's flight camera (manager *(0x806F5B58), selector func_8040F1B8) leaves its tee view
// (M+28) for the landing view (M+36) only when 0x8040CCC4 finds the flight frame (+92) near the predicted
// landing frame (+316, with +328 >= 0), and 0x8040D85C places that camera from the predicted landing point
// (+252 / +276). The predictor 0x80414DB4 is first run by the game's launch 0x80415344 through 0x80414D64
// (when ball +364 == 0: 0x804159CC(*(r13 - 11320), ball, 0), +349 = 1, 0x80414DB4(ball, -1, 0)); the
// per-frame 0x80410E98 → 0x80414D28 only refreshes an existing prediction (+328 >= 0). Our launch writes the
// ball directly, so +316 / +328 stayed -1 for whole flights (run base_1797899621) and the camera never left
// the tee. Here, on the first flight frame after our launch, the same 0x80414D64(ball) runs.
void GolfPredictApply() noexcept {
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (!g_golf.predictPending) {
            return;
        }
    }
    const uint32_t ballMgr = Memory::Read32(0x806F5B80u);
    const uint32_t ball = Memory::Contains(ballMgr + 4804u, 4u) ? Memory::Read32(ballMgr + 4804u) : 0u;
    if (!Memory::Contains(ball, 368u) || Memory::Read8(ball + 96u) != 1u || Memory::Read8(ball + 97u) != 0u ||
        Memory::Read32(ball + 0x5Cu) < 1u) {
        return;  // not flying yet: wait for the game's first flight frame
    }
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        g_golf.predictPending = false;
    }
    if (Memory::Read32(ball + 364u) != 0u || static_cast<int32_t>(Memory::Read32(ball + 328u)) >= 0) {
        std::fprintf(stderr, "[wsr-vr] golf landing prediction: skipped (+364=%08X, +328=%d)\n", Memory::Read32(ball + 364u),
                     static_cast<int32_t>(Memory::Read32(ball + 328u)));
        return;
    }
    GuestInterruptCallbackContext interrupt;
    CpuContext* cpu = interrupt.get();
    cpu->gpr[3] = ball;
    MKW_GUEST_FUNC(80414D64)(cpu);
    std::fprintf(stderr, "[wsr-vr] golf landing prediction: frame %u -> lands at frame %d (%.1f, %.1f, %.1f), +328=%d +344=%d\n",
                 Memory::Read32(ball + 0x5Cu), static_cast<int32_t>(Memory::Read32(ball + 316u)),
                 Memory::ReadFloat32(ball + 252u), Memory::ReadFloat32(ball + 256u), Memory::ReadFloat32(ball + 260u),
                 static_cast<int32_t>(Memory::Read32(ball + 328u)), static_cast<int32_t>(Memory::Read32(ball + 344u)));
}

// Shot particles (user, 2026-12-21: "Port the particles", after "vanilla divots ... are purely cosmetic"):
// turf / sand / tee sprays. The game's shot setup func_80408B74 spawns them (loc 0x80408D58..0x804091B0, on
// the real shot only); our launch never runs it, so this repeats those calls. Inputs, as there:
//   club category c = *(club + 4), club = *(m + 12 + 4 * *(m + 44)), m = *(0x806F5B40) (r13 - 11392);
//     c == 3 (putter) spawns nothing;
//   lie = *(u16)(cur + 176), cur = *(*(0x806F5B08) + 1636): 1 fairway, 2 rough, 3 bunker;
//   on the tee = *(u16)(ball + 180) == 15 (inlined 0x80411DC4), ball = *(*(0x806F5B80) + 4804);
//   ball position = *(ball + 76) -> vec3; aim direction = (cur + 132, 0, cur + 136);
//   power p = the shot power (the game's f1; ours = launch speed / the club's full launch), f31 = clamp(p, 0, 1).
// Tee: 0x803F2528(h, "WS2_glf_tee_shot", &pos, &dir); 0x8023E9B8(h, 3, clamp(0.35 p + 0.35, 0.35, 0.7));
//   0x8023E9E0(h, (u16)(int)clamp(27 p + 20, 20, 47), 3); 0x803F2294(h, -1). Nothing else on the tee.
// Ground: 0x803EF93C(*(0x806F5B18), &(x, z), out a, out b, 0, 0, &(y + 10)); 0x803F2D1C(mtx, b, &dir);
//   mtx translation (+36) = a - 0.5 b (SDA2 r2 - 196 = 0.5); mtx is 4 vec3 columns (x, y, z, pos).
//   Fairway: "WS2_glf_fairway_shot" 0x803F22F8(h, name, mtx); 0x8023E9E0(h, (u16)(int)(15 f + 30), 3);
//     0x8023E9D8(h, 3, 15 f + 5); 0x8023E9B8(h, 3, 0.2 f + 0.3); 0x8023E9C0(h, 3, 0.3 f + 0.3).
//   Rough, irons / SW (c != 0; the divot): the persistent emitter *(m + 8) moved to mtx (0x8023EC3C, 0x8023E79C
//     with the row-major 3x4, 0x8023E5AC), then "WS2_glf_rough_shot_waraji" + "_soil"; every club then
//     "WS2_glf_rough_shot_leaf" (woods only that).
//   Bunker (woods use f = 0.5): "WS2_glf_bunker_shot01" 0x8023E9D8(12 f + 1), 0x8023E9B8(0.9 f + 0.4),
//     0x8023E9C0(0.5 f); "_shot02" 0x8023E9D8(50 f + 30), 0x8023E9B8(0.8 f + 0.5), 0x8023E9C0(0.2 f + 0.3).
//   Every handle is a stack temporary (0x803F22F8 builds it, vtable 0x806D4DC0) dropped with 0x803F2294(h, -1);
//   the emitters play on. Names: string block 0x8067C148 (0x80680000 - 16056) + 349 / 373 / 394 / 420 / 444 /
//   468 / 490. Called outside g_policy_mutex, on a scratch frame 0x400 below the interrupted r1.
void GolfShotEffectsSpawn(float power) noexcept {
    const uint32_t clubMgr = Memory::Read32(0x806F5B40u);
    const uint32_t playerMgr = Memory::Read32(0x806F5B08u);
    const uint32_t ballMgr = Memory::Read32(0x806F5B80u);
    if (!Memory::Contains(clubMgr, 48u) || !Memory::Contains(playerMgr + 1636u, 4u) || !Memory::Contains(ballMgr + 4804u, 4u)) {
        return;
    }
    const uint32_t clubSlot = clubMgr + 12u + 4u * Memory::Read32(clubMgr + 44u);
    const uint32_t clubObj = Memory::Contains(clubSlot, 4u) ? Memory::Read32(clubSlot) : 0u;
    const uint32_t cur = Memory::Read32(playerMgr + 1636u);
    const uint32_t ball = Memory::Read32(ballMgr + 4804u);
    if (!Memory::Contains(clubObj, 8u) || !Memory::Contains(cur, 180u) || !Memory::Contains(ball, 184u)) {
        return;
    }
    const uint32_t category = Memory::Read32(clubObj + 4u);
    const uint32_t lie = Memory::Read16(cur + 176u);
    const bool onTee = Memory::Read16(ball + 180u) == 15u;
    const uint32_t posPtr = Memory::Read32(ball + 76u);
    if (category == 3u || !Memory::Contains(posPtr, 12u)) {
        return;
    }
    const float px = Memory::ReadFloat32(posPtr), py = Memory::ReadFloat32(posPtr + 4u), pz = Memory::ReadFloat32(posPtr + 8u);
    const float dx = Memory::ReadFloat32(cur + 132u), dz = Memory::ReadFloat32(cur + 136u);
    constexpr uint32_t kNames = 0x80680000u - 16056u;

    GuestInterruptCallbackContext interrupt;
    CpuContext* cpu = interrupt.get();
    const uint32_t oldSp = cpu->gpr[1];
    const uint32_t sp = (oldSp - 0x400u) & ~0xFu;
    if (!Memory::Contains(sp, 0x400u)) {
        return;
    }
    const uint32_t xz = sp + 0x20u, yv = sp + 0x30u, outA = sp + 0x40u, outB = sp + 0x50u, dir = sp + 0x60u,
                   pos = sp + 0x70u, mtx = sp + 0x80u, rowMtx = sp + 0xB0u, hA = sp + 0x100u, hB = sp + 0x240u;
    for (uint32_t o = 0x20u; o < 0x380u; o += 4u) {
        Memory::Write32(sp + o, 0u);
    }
    Memory::Write32(sp, oldSp);  // back chain
    Memory::WriteFloat32(dir, dx);
    Memory::WriteFloat32(dir + 4u, 0.0f);
    Memory::WriteFloat32(dir + 8u, dz);
    Memory::WriteFloat32(pos, px);
    Memory::WriteFloat32(pos + 4u, py);
    Memory::WriteFloat32(pos + 8u, pz);
    const auto call = [&](auto fn, uint32_t r3, uint32_t r4, uint32_t r5 = 0u, uint32_t r6 = 0u) {
        cpu->gpr[1] = sp;
        cpu->gpr[3] = r3;
        cpu->gpr[4] = r4;
        cpu->gpr[5] = r5;
        cpu->gpr[6] = r6;
        fn(cpu);
    };
    const auto callF = [&](auto fn, uint32_t h, float v) {  // (h, 3, f1)
        cpu->gpr[1] = sp;
        cpu->gpr[3] = h;
        cpu->gpr[4] = 3u;
        cpu->fpr[1].d = v;
        fn(cpu);
    };
    const auto callCount = [&](uint32_t h, float v) {  // 0x8023E9E0(h, (u16)(int)v, 3)
        call(MKW_GUEST_FUNC(8023E9E0), h, static_cast<uint32_t>(static_cast<int32_t>(v)) & 0xFFFFu, 3u);
    };
    const auto release = [&](uint32_t h) { call(MKW_GUEST_FUNC(803F2294), h, 0xFFFFFFFFu); };
    const auto create = [&](uint32_t h, uint32_t nameOff) { call(MKW_GUEST_FUNC(803F22F8), h, kNames + nameOff, mtx); };
    const char* what = "none";
    if (onTee) {
        call(MKW_GUEST_FUNC(803F2528), hA, kNames + 349u, pos, dir);
        callF(MKW_GUEST_FUNC(8023E9B8), hA, std::clamp(0.35f * power + 0.35f, 0.35f, 0.7f));
        callCount(hA, std::clamp(27.0f * power + 20.0f, 20.0f, 47.0f));
        release(hA);
        what = "tee";
    } else if (lie >= 1u && lie <= 3u) {
        Memory::WriteFloat32(xz, px);
        Memory::WriteFloat32(xz + 4u, pz);
        Memory::WriteFloat32(yv, py + 10.0f);
        cpu->gpr[1] = sp;
        cpu->gpr[3] = Memory::Read32(0x806F5B18u);
        cpu->gpr[4] = xz;
        cpu->gpr[5] = outA;
        cpu->gpr[6] = outB;
        cpu->gpr[7] = 0u;
        cpu->gpr[8] = 0u;
        cpu->gpr[9] = yv;
        MKW_GUEST_FUNC(803EF93C)(cpu);
        call(MKW_GUEST_FUNC(803F2D1C), mtx, outB, dir);
        for (uint32_t k = 0; k < 3u; ++k) {
            Memory::WriteFloat32(mtx + 36u + 4u * k,
                                 Memory::ReadFloat32(outA + 4u * k) - 0.5f * Memory::ReadFloat32(outB + 4u * k));
        }
        const float f = std::clamp(power, 0.0f, 1.0f);
        if (lie == 1u) {
            create(hA, 373u);
            callCount(hA, 15.0f * f + 30.0f);
            callF(MKW_GUEST_FUNC(8023E9D8), hA, 15.0f * f + 5.0f);
            callF(MKW_GUEST_FUNC(8023E9B8), hA, 0.2f * f + 0.3f);
            callF(MKW_GUEST_FUNC(8023E9C0), hA, 0.3f * f + 0.3f);
            release(hA);
            what = "fairway";
        } else if (lie == 2u) {
            // Rough (0x80408FF8): category != 0 (irons, SW) first gets the divot: the persistent emitter
            // *(m + 8) moved to the spot plus "waraji" (the turf piece) and "_soil"; then every club the "_leaf"
            // spray (0x804090A4). Run base_1797909871 (user: "add the dirt divot when hitting when it normally
            // would in vanilla"): this had the test the wrong way round (woods got the divot, irons only leaves).
            if (category != 0u) {
            const uint32_t holeFx = Memory::Read32(clubMgr + 8u);
            if (Memory::Contains(holeFx, 8u)) {
                for (uint32_t r = 0; r < 3u; ++r) {  // column-major 4x vec3 -> row-major 3x4
                    for (uint32_t c = 0; c < 4u; ++c) {
                        Memory::WriteFloat32(rowMtx + 16u * r + 4u * c, Memory::ReadFloat32(mtx + 12u * c + 4u * r));
                    }
                }
                call(MKW_GUEST_FUNC(8023EC3C), holeFx, 0u);
                call(MKW_GUEST_FUNC(8023E79C), holeFx, rowMtx);
                call(MKW_GUEST_FUNC(8023E5AC), holeFx, 0u);
            }
            create(hB, 394u);
            create(hA, 420u);
            release(hA);
            release(hB);
            }
            create(hA, 444u);
            release(hA);
            what = category != 0u ? "rough (iron: divot + leaf)" : "rough (wood: leaf)";
        } else {
            const float fb = category == 0u ? 0.5f : f;
            create(hB, 468u);
            callF(MKW_GUEST_FUNC(8023E9D8), hB, 12.0f * fb + 1.0f);
            callF(MKW_GUEST_FUNC(8023E9B8), hB, 0.9f * fb + 0.4f);
            callF(MKW_GUEST_FUNC(8023E9C0), hB, 0.5f * fb);
            create(hA, 490u);
            callF(MKW_GUEST_FUNC(8023E9D8), hA, 50.0f * fb + 30.0f);
            callF(MKW_GUEST_FUNC(8023E9B8), hA, 0.8f * fb + 0.5f);
            callF(MKW_GUEST_FUNC(8023E9C0), hA, 0.2f * fb + 0.3f);
            release(hA);
            release(hB);
            what = "bunker";
        }
        std::fprintf(stderr, "[wsr-vr] golf shot particles: ground a=(%.2f,%.2f,%.2f) b=(%.2f,%.2f,%.2f)\n",
                     Memory::ReadFloat32(outA), Memory::ReadFloat32(outA + 4u), Memory::ReadFloat32(outA + 8u),
                     Memory::ReadFloat32(outB), Memory::ReadFloat32(outB + 4u), Memory::ReadFloat32(outB + 8u));
    }
    std::fprintf(stderr, "[wsr-vr] golf shot particles: %s (lie %u, club category %u, power %.2f) at (%.1f, %.1f, %.1f)\n", what,
                 lie, category, power, px, py, pz);
}

// Overspeed sound (user, 2026-12-21: "play the vanilla wsr sound when overspeed"). The game's own overswing
// path in 0x80422A1C (0x80422C74..) plays, back to back, sound 1464 then 1463 through 0x802B767C(id, mask),
// mask = 1 << *(p + 4 * *(u8*)(p + 80) + 200) for the current player p = *(*(0x806F5B08) + 1636).
// Sp2Snd.brsar names them SE_GLF_TR_SwingOver_TVSP (1464) and SE_GLF_TR_SwingOver (1463).
void GolfOverspeedSoundApply() noexcept {
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (!g_golf.overspeedSoundPending) {
            return;
        }
        g_golf.overspeedSoundPending = false;
    }
    const uint32_t playerMgr = Memory::Read32(0x806F5B08u);
    const uint32_t player = Memory::Contains(playerMgr + 1636u, 4u) ? Memory::Read32(playerMgr + 1636u) : 0u;
    if (!Memory::Contains(player, 264u)) {
        return;
    }
    const uint32_t chan = Memory::Read32(player + 4u * Memory::Read8(player + 80u) + 200u);
    const uint32_t mask = chan < 32u ? (1u << chan) : 1u;
    for (const uint32_t id : {1464u, 1463u}) {
        GuestInterruptCallbackContext interrupt;
        CpuContext* cpu = interrupt.get();
        cpu->gpr[3] = id;
        cpu->gpr[4] = mask;
        MKW_GUEST_FUNC(802B767C)(cpu);
    }
    std::fprintf(stderr, "[wsr-vr] golf overspeed sound: SE_GLF_TR_SwingOver (mask %u)\n", mask);
}

void WsrVRObserveGolfShotState(uint32_t calcAddr, uint32_t stateAddr) noexcept {
    bool launch = false;
    float speedMps = 0.0f;
    long long ageMs = 0;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& gr = g_golf;
        const auto now = std::chrono::steady_clock::now();
        const uint32_t addrStep = Memory::Contains(stateAddr, 16u) ? Memory::Read32(stateAddr + 8u) : 0u;
        if (calcAddr == 0x803F8558u) {
            gr.addressCalcAt = now;  // the player has control: A may be ours (step-up)
            if (addrStep != gr.addressStep) {
                gr.addressStep = addrStep;
                gr.addressStepSince = now;
            }
            gr.addressStepAt = now;
            // Practice (see WsrGolfPracticeFlag_803fa648): playerMgr+2216 = practice on, X+417 = practice
            // set up; X = *(*(0x806F5B00) + 4) (state container, func_803F9D84), cur = *(*(0x806F5B08) + 1636).
            uint32_t x417 = 0xFFu, pbyte = 0xFFu, pobj = 0u, pm2216 = 0xFFu;
            const uint32_t seq = Memory::Read32(0x806F5B00u);
            const uint32_t pmP = Memory::Read32(0x806F5B08u);
            if (Memory::Contains(seq, 16u) && Memory::Contains(pmP + 1636u, 4u)) {
                if (Memory::Contains(pmP + 2216u, 1u)) pm2216 = Memory::Read8(pmP + 2216u);
                const uint32_t X = Memory::Read32(seq + 4u);
                const uint32_t cur = Memory::Read32(pmP + 1636u);
                if (Memory::Contains(X + 417u, 1u)) x417 = Memory::Read8(X + 417u);
                if (Memory::Contains(cur, 0x100u)) {
                    const uint32_t entry = Memory::Read32(cur + 232u + 4u * Memory::Read8(cur + 80u));
                    if (Memory::Contains(entry + 12u, 4u)) {
                        pobj = Memory::Read32(entry + 12u);
                        if (Memory::Contains(pobj + 96u, 1u)) pbyte = Memory::Read8(pobj + 96u);
                    }
                }
            }
            // TEMP glf-practice: the practice inputs, on change.
            static uint32_t s_pLogs = 0u, s_pPrev = 0xFFFFFFFFu;
            const uint32_t key = (addrStep << 24) | (pm2216 << 16) | (x417 << 8) | pbyte;
            if (key != s_pPrev && s_pLogs < 60u) {
                ++s_pLogs;
                std::fprintf(stderr, "[wsr-vr] glf-practice f=%llu step=%u x417=%u pm2216=%u byte=%u obj=%08X\n",
                             static_cast<unsigned long long>(g_policy.guest_frame_counter), addrStep, x417, pm2216,
                             pbyte, pobj);
            }
            s_pPrev = key;
        }
        // A putt hit while the game is not ready yet waits up to 1.2 s for step 9 / 10 instead of being lost.
        // A club shot waits kGolfPeakAfter for the swing's peak.
        if (gr.launchRequested && calcAddr == 0x803F8558u &&
            !(gr.clubLenIndex != 7 && now - gr.launchRequestAt < kGolfPeakAfter) &&
            !(gr.clubLenIndex == 7 && addrStep != 9u && addrStep != 10u &&
              now - gr.launchRequestAt < std::chrono::milliseconds(1200))) {
            gr.launchRequested = false;
            ageMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - gr.launchRequestAt).count();
            launch = ageMs <= (gr.clubLenIndex == 7 ? 1300 : 250);
            if (!launch) {  // too late: free the meter and the next contact
                std::fprintf(stderr, "[wsr-vr] golf launch dropped: contact %lld ms ago, address step %u\n", ageMs, addrStep);
                gr.contactValid = false;
                gr.contactAt = {};
                gr.meterHitAt = {};
                gr.spinWindow = false;
            }
            speedMps = gr.contactSpeedMps;
            // Only at step 9 (a lie) or 10 (a tee), where the state waits for the ball to fly (see
            // GolfRig::addressStep). Run base_1797394829: every tee contact was at step 10 and the 9-only
            // gate refused them all; runs base_1797391110 / 392796 / 393586 launched tee shots at 10.
            if (launch && addrStep != 9u && addrStep != 10u) {
                launch = false;
                gr.contactValid = false;
                gr.meterHitAt = {};
                gr.spinWindow = false;
                std::fprintf(stderr, "[wsr-vr] golf launch refused: address step %u, not 9 or 10 (the game is not ready for a shot)\n",
                             addrStep);
            }
        }
        // TEMP glf-state: which shot state runs, and its step, on change.
        static uint32_t s_logs = 0u, s_prevCalc = 0u, s_prevState = 0u, s_prevStep = 0u, s_prevBall = 0u;
        const uint32_t step = Memory::Contains(stateAddr, 16u) ? Memory::Read32(stateAddr + 8u) : 0u;
        const uint32_t ballMgrT = Memory::Read32(0x806F5B80u);
        const uint32_t ballT = ballMgrT + 4816u;
        const uint32_t ball60 = Memory::Contains(ballT, 0x100u) ? Memory::Read32(ballT + 0x60u) : 0u;
        if (s_logs < 400u && (calcAddr != s_prevCalc || stateAddr != s_prevState || step != s_prevStep || ball60 != s_prevBall)) {
            ++s_logs;
            std::fprintf(stderr, "[wsr-vr] glf-state f=%llu calc=%08X state=%08X vt=%08X step=%u done=%u ball=%08X(+60=%08X)\n",
                         static_cast<unsigned long long>(g_policy.guest_frame_counter), calcAddr, stateAddr,
                         Memory::Contains(stateAddr, 16u) ? Memory::Read32(stateAddr) : 0u, step,
                         Memory::Contains(stateAddr, 16u) ? Memory::Read8(stateAddr + 12u) : 0u, ballT, ball60);
        }
        s_prevCalc = calcAddr;
        s_prevState = stateAddr;
        s_prevStep = step;
        s_prevBall = ball60;
    }
    GolfSpinApply();
    GolfPredictApply();
    GolfOverspeedSoundApply();
    if (!launch) {
        return;
    }
    // Only from the address state (calc 0x803F8558): run base_1797368493 showed the game sits there at
    // address and never enters 0x803F7E48 / 0x803F7FB8 before its own launch. That state waits for the
    // ball to fly (ball +96 != 0 and +188 == 0, loc 0x803F89BC..0x803F89DC) and then moves on itself.
    if (calcAddr != 0x803F8558u) {
        return;  // the launch request waits for the address state's calc
    }
    // The visible ball is the ball manager's current ball *(ballMgr + 4804) (slot 0 = ballMgr + 4 =
    // 0x80CFE070, vtable 0x806D5DE0, the ball GolfLaunchWatchLocked finds). ballMgr + 4816 is a separate
    // shot ball that the game's own launch 0x80410CAC flags; calling it in run base_1797368882 only hid
    // the tee. So the visible ball is launched by writing what the game's own launch writes into it
    // (run base_1797303578, frame before vs launch frame): +0x60 = 0x01000000 (byte +96 = 1, +97 = 0),
    // launch velocity +0x7C..+0x84, velocity +0x88..+0x90 (per physics substep, 4 a frame), speed +0x94,
    // backspin +0x98 (0.19 x speed there). The ball update (func_80410FDC -> 0x80414A54 -> 0x804125AC)
    // then flies it, and the address state (0x803F8558, loc 0x803F89BC) sees +96 != 0 with +188 == 0
    // and moves on to the shot.
    const uint32_t ballMgr = Memory::Read32(0x806F5B80u);
    if (!Memory::Contains(ballMgr + 4804u, 4u)) {
        return;
    }
    const uint32_t ball = Memory::Read32(ballMgr + 4804u);
    if (!Memory::Contains(ball, 0x1C0u)) {
        return;
    }
    // Not in flight = byte +96 == 0. After a short tap the game returns to address with +60 = 0
    // (not 0x00010000), run base_1797369591 f 8936.
    const uint32_t ballState = Memory::Read32(ball + 0x60u);
    if (Memory::Read8(ball + 96u) != 0u) {
        std::fprintf(stderr, "[wsr-vr] golf launch skipped: ball %08X in flight (+60=%08X)\n", ball, ballState);
        return;
    }
    uint32_t hitSoundId = 0u;
    float hitSoundPower = 0.0f;
    float fxPower = -1.0f;  // shot power 0..1 for GolfShotEffectsSpawn (clubs only)
    {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& gr = g_golf;
    const int club = gr.clubLenIndex;
    const bool putter = club == 7;
    const float minSpeed = club >= 0 ? kGolfMinSpeedMps[club] : kGolfMinShotSpeedMps;
    if (speedMps < minSpeed) {
        std::fprintf(stderr, "[wsr-vr] golf tap ignored: head %.1f m/s < %.1f m/s (club %d)\n", speedMps, minSpeed,
                     club);
        return;
    }
    // Launch elevation per club (WD1 matches the game's own drive in run base_1797303578: 10.1 deg).
    // Run base_1797373402 (user: the 3-iron "looked more like a 9 iron" at 15 deg): now typical real
    // launch angles (tuning values, not read from the game): WD1 10, WD3 10.5, IR3 11, IR5 12.5,
    // IR7 16, IR9 20, SW 27, PT 0.
    constexpr float kElevDeg[] = {10.0f, 10.5f, 11.0f, 12.5f, 16.0f, 20.0f, 27.0f, 0.0f};
    float elev = (club >= 0 ? kElevDeg[club] : 15.0f) * 0.0174533f;
    const float smash = club >= 0 ? kGolfSmash[club] : 1.3f;
    float speed = GolfBallSpeed(speedMps, smash, club, gr.contactBackswing);
    float overspeedThr = kOverspeedRatio;  // lowered on a rough / bunker lie (GolfOverspeedThreshold)
    if (club >= 0 && club <= 6) {
        uint32_t lie = 0u;
        const float liePow = GolfLiePowerCap(club, &lie);
        overspeedThr = GolfOverspeedThreshold(liePow, gr.contactBackswing);
        if (liePow < 1.0f) {
            std::fprintf(stderr, "[wsr-vr] golf lie: lie %u gauge %.2f (power %.2f) -> overspeed from %.1f m/s (head %.1f m/s)\n",
                         lie, GolfLieMaxPower(club), liePow, overspeedThr * kGolfFullSwingMps, speedMps);
            if (GolfOverspeed(speedMps, overspeedThr) < 0.0f) {
                speed = kGolfFullLaunch[club] * GolfLieGracePower(GolfSwingPower(speedMps, gr.contactBackswing), liePow);
            }
        }
    }
    const float face = GolfStabilizeAngle(gr.contactFaceRad), path = GolfStabilizeAngle(gr.contactPathRad);
    float startRad = std::clamp(0.75f * face + 0.25f * path, -kGolfMaxStartRad, kGolfMaxStartRad);
    // Overspeed and divot (see kOverspeedRatio / kDivotDepthM; not the putter).
    const float overspeed = putter ? -1.0f : GolfOverspeed(speedMps, overspeedThr);
    const float divot = putter ? -1.0f : GolfDivot(gr.contactHeightM);
    if (overspeed >= 0.0f) {
        const float side = gr.contactFaceRad > 0.0087f    ? 1.0f
                           : gr.contactFaceRad < -0.0087f ? -1.0f
                           : gr.contactPathRad >= 0.0f    ? 1.0f
                                                          : -1.0f;
        speed *= kOverspeedKeep - kOverspeedLoss * overspeed;
        gr.overspeedSoundPending = true;
        startRad += side * (kOverspeedSideDeg + kOverspeedSideExtraDeg * overspeed) * 0.0174533f;
        elev *= 1.0f + kOverspeedLoft * overspeed;
        std::fprintf(stderr, "[wsr-vr] golf overspeed: head %.1f m/s (%.2fx full) severity %.2f -> distance x%.2f, %s %.1f deg\n",
                     speedMps, speedMps / kGolfFullSwingMps, overspeed, kOverspeedKeep - kOverspeedLoss * overspeed,
                     side > 0.0f ? "right" : "left", (kOverspeedSideDeg + kOverspeedSideExtraDeg * overspeed));
    }
    if (divot >= 0.0f) {  // cosmetic only, like vanilla (user, 2026-12-21): no distance or loft change
        std::fprintf(stderr, "[wsr-vr] golf divot: head %.2f m under the ball (no gameplay effect)\n", -gr.contactHeightM);
    }
    const detail::Vec3& t = gr.contactTarget;
    const detail::Vec3 right{-t.z, 0.0f, t.x};
    const float cs = std::cos(startRad), sn = std::sin(startRad);
    const float hx = t.x * cs + right.x * sn, hz = t.z * cs + right.z * sn;
    gr.launchDir = {hx, 0.0f, hz};
    const float vx = speed * std::cos(elev) * hx, vy = speed * std::sin(elev), vz = speed * std::cos(elev) * hz;
    for (uint32_t base : {0x7Cu, 0x88u}) {
        Memory::WriteFloat32(ball + base, vx);
        Memory::WriteFloat32(ball + base + 4u, vy);
        Memory::WriteFloat32(ball + base + 8u, vz);
    }
    Memory::WriteFloat32(ball + 0x94u, speed);
    Memory::WriteFloat32(ball + 0x98u, putter ? 0.0f : 0.19f * speed);
    Memory::Write8(ball + 96u, 1u);
    Memory::Write8(ball + 97u, 0u);
    // The ball's motion counters start again (user, run base_1797455755: "sometimes the ball just does
    // not move"). func_80413E88 (per substep, r3 = ball) adds 1 to +0x54 (substeps) and stores +0x54 / 4
    // in +0x5C (frames). At 0x80414704 it stops the ball (0x80413E24) once +0x54 > 7200 (30 s).
    // func_804125AC (loc 0x80412E6C) also branches on +0x5C < 15 (the first frames of a flight). Both read
    // 0 before the first shot of a hole (glf-ball dump f-1, run base_1797451898), but our launch never reset
    // them, so they ran on across the hole's shots. Once a hole's balls had moved for 30 s in all (+5C
    // reached 1800), every later launch stopped in the same frame: in runs base_1797454759 f 26946 /
    // 27145 and base_1797455755 f 26834 / 28096, the address state went step 11 -> 13 in one frame and the
    // putt never rolled.
    Memory::Write32(ball + 0x54u, 0u);
    Memory::Write32(ball + 0x5Cu, 0u);
    const float facePath = putter ? 0.0f : std::clamp(face - path, -kGolfMaxFacePathRad, kGolfMaxFacePathRad);
    gr.curvePerFrame = kGolfCurvePerRadFrame * facePath * speed;
    gr.curveRight = right;
    gr.curvePrevVy = vy;
    gr.curveFrames = 0u;
    gr.curveActive = std::fabs(gr.curvePerFrame) > 1e-5f;
    gr.contactValid = false;  // launched here; GolfLaunchApplyLocked must not replace it
    gr.ownLaunch = true;
    gr.predictPending = true;
    gr.stepUpShotTaken = true;  // the view stays put until the next lie (see GolfRig::stepUpShotTaken)
    std::fprintf(stderr,
                 "[wsr-vr] golf launch: ball %08X, contact %lld ms ago, head %.1f m/s x smash %.2f -> |v|=%.3f u/substep, "
                 "elev %.1f deg, start %.1f deg (face %.1f, path %.1f raw), curve %.4f/frame -> v=(%.3f,%.3f,%.3f)\n",
                 ball, ageMs, speedMps, smash, speed, elev * 57.2958f, startRad * 57.2958f, gr.contactFaceRad * 57.2958f,
                 gr.contactPathRad * 57.2958f, gr.curvePerFrame, vx, vy, vz);
    // Hit sound by club family, as the game's shot setup picks it (func_80408B74, loc 0x80408BEC:
    // category 0 -> 1425/1426, 1-2 -> 1427/1428, 3 -> 1429/1430). Names from Sp2Snd.brsar:
    // SE_GLF_TR_DRIVER_HIT(_TVSP), SE_GLF_TR_IRON_HIT(_TVSP), SE_GLF_TR_PUTTER_HIT(_TVSP).
    hitSoundId = club == 0 || club == 1 ? 1425u : putter ? 1429u : 1427u;
    hitSoundPower = std::clamp(speed / 2.0f, 0.0f, 1.0f);
    if (club >= 0 && club <= 6) {
        fxPower = std::clamp(speed / kGolfFullLaunch[club], 0.0f, 1.0f);
    }
    }
    // Our launch writes the ball directly, so the game's shot setup (func_80408B74, which plays the hit
    // sound) never runs (user, 2026-12-15: "hitting the ball no longer makes a sound"). Play it here the
    // way that function does: func_80407AD8(r3 = *(r13 - 11392) = *(0x806F5B40), r4 = id, f1 = power),
    // for the controller-speaker id and then the TV-speaker id (id + 1). 0x80407AD8 returns early when
    // power < 0.002 (SDA2 0x806FE1E0), sets volume 0.25 + 0.75 p and pitch 0.9 + 0.1 p, and plays through
    // func_802B75F0(*(r3 + 4), id, 1 << player channel, vol, pitch). Called outside g_policy_mutex, on a
    // copy of the guest registers (GuestInterruptCallbackContext), from the address calc's entry.
    const uint32_t soundObj = Memory::Read32(0x806F5B40u);
    if (hitSoundId != 0u && Memory::Contains(soundObj, 8u) && Memory::Read32(soundObj + 4u) != 0u) {
        GuestInterruptCallbackContext interrupt;
        CpuContext* cpu = interrupt.get();
        for (uint32_t id : {hitSoundId, hitSoundId + 1u}) {
            cpu->gpr[3] = soundObj;
            cpu->gpr[4] = id;
            cpu->fpr[1].d = hitSoundPower;
            MKW_GUEST_FUNC(80407AD8)(cpu);
        }
        // Run base_1797388119 (user: "sound still does not work"): the calls above ran on every shot
        // but nothing was heard. 0x80407AD8 plays through 0x802B75F0 -> 0x802BAA80 -> 0x802BA5D8 with
        // the mask 1 << player channel, which returns early when 0x802B9EDC(obj, id) refuses the sound.
        // Also play the TV-speaker id through the plain TV sound helper func_802B76DC(r3 = id), which
        // calls 0x802BB724(*(*(r13 - 12440) + 1512), id); its r3 result is logged as a handle.
        // Run base_1797389493: the helper returned 1 for each id and the user heard the hit "very faint":
        // the _TVSP id is the quiet TV-side layer of a hit meant mainly for the remote speaker, which
        // this port does not output. The main id is now played through the TV helper too.
        uint32_t tvResult = 0u, tvMain = 0u;
        if (Memory::Contains(Memory::Read32(0x806F87C0u - 12440u), 0x600u)) {
            cpu->gpr[3] = hitSoundId;
            MKW_GUEST_FUNC(802B76DC)(cpu);
            tvMain = cpu->gpr[3];
            cpu->gpr[3] = hitSoundId + 1u;
            MKW_GUEST_FUNC(802B76DC)(cpu);
            tvResult = cpu->gpr[3];
        }
        std::fprintf(stderr, "[wsr-vr] golf hit sound %u/%u power %.2f, TV helper 0x802B76DC: %u -> r3=0x%08X, %u -> r3=0x%08X\n",
                     hitSoundId, hitSoundId + 1u, hitSoundPower, hitSoundId, tvMain, hitSoundId + 1u, tvResult);
    }
    if (fxPower >= 0.0f) {
        GolfShotEffectsSpawn(fxPower);
    }
    // Backspin: the game gives the ball none at launch (+0xA0 = 0, run base_1797649982); ours comes from
    // GolfSpinApply once the post-impact window closes.
    Memory::WriteFloat32(ball + 0xA0u, 0.0f);
}

bool WsrVRGolfOwnsAButton() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    const auto& gr = g_golf;
    // Fresh only while the first-person anchor runs (it stops on the virtual screen, menus, pause).
    return gr.ownsA && std::chrono::steady_clock::now() - gr.ownsAAt < std::chrono::milliseconds(100);
}

// Golf virtual remote: the row-major 3x3 rotation to right-multiply onto the right controller's raw
// aim orientation so the game's remote is the drawn club (valid only while both hands hold it).
bool WsrVRGolfRemoteCorrection(float out[9]) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    const auto& gr = g_golf;
    if (!gr.remoteCorrValid || std::chrono::steady_clock::now() - gr.lastClubStep > std::chrono::milliseconds(100)) {
        return false;
    }
    std::memcpy(out, gr.remoteCorr, sizeof(gr.remoteCorr));
    return true;
}

namespace {

// TEMP (Golf bring-up, scene 14): logging-only census of the models posed by
// ScnMdlSmpl_CalcPosture (0x8018F6C0). Logs each new model name once, then the club
// (WS2_glf_club_*), ball (glf_ball1) and Mii-sized models at most every 2 s. Two candidate
// matrices are printed: +0x24 (target of the Swf copy helper 0x80643F08: *(X+12)+36, 12 floats)
// and +0x54 (the next 48-byte block). Club manager for cross-checking: *(r13-11392) =
// *(0x806F5B40) (func_80417764 -> 0x80409850; entries *(mgr+12+4i), L/R wrappers +16/+20).
struct GolfCensusName {
    char name[40];
    std::chrono::steady_clock::time_point last;
};
std::mutex g_golf_census_mutex;
std::array<GolfCensusName, 160> g_golf_census{};
size_t g_golf_census_count = 0;
uint32_t g_golf_census_lines = 0;

}  // namespace

void GolfPostureCensus(uint32_t scnMdlAddr, uint32_t resMdl) noexcept {
    if (!Memory::Contains(scnMdlAddr + 0x24u, 0x60u) || !Memory::Contains(scnMdlAddr + 0xCCu, 4u)) {
        return;
    }
    char name[40];
    ReadResMdlName(resMdl, name, sizeof(name));
    if (name[0] == '\0') {
        return;
    }
    const float bMinY = Memory::ReadFloat32(resMdl + 0x6Cu);
    const float bMaxY = Memory::ReadFloat32(resMdl + 0x78u);
    const float bboxH = std::fabs(bMaxY - bMinY);
    const bool isClub = std::strncmp(name, "WS2_glf_club_", 13) == 0;
    const bool isBall = std::strcmp(name, "glf_ball1") == 0;
    const bool isMii = bboxH >= 1.55f && bboxH <= 1.75f;
    const auto now = std::chrono::steady_clock::now();
    // TEMP glf-pin (run base_1797454759, user: "randomly deletes ball after putting"): both such putts
    // dropped 2.9 u into the cup and the next hole loaded, so the question is whether the hole is visible.
    // Every 3 s per model: glf_pin1 / glf_pin1b / glf_cup / glf_cup_side / glf_matoPIN world position
    // (+0x54 row-major translation), the ScnObj flags word +0xCC (draw-disable bits 0x60, as the golfer
    // hide) and the horizontal distance to the current ball. 80 lines.
    if (std::strncmp(name, "glf_pin", 7) == 0 || std::strncmp(name, "glf_cup", 7) == 0 ||
        std::strcmp(name, "glf_matoPIN") == 0) {
        static std::array<std::chrono::steady_clock::time_point, 8> s_pinLast{};
        static std::array<uint32_t, 8> s_pinMdl{};
        static uint32_t s_pinLines = 0u;
        size_t slot = s_pinMdl.size();
        for (size_t i = 0; i < s_pinMdl.size(); ++i) {
            if (s_pinMdl[i] == scnMdlAddr || s_pinMdl[i] == 0u) {
                s_pinMdl[i] = scnMdlAddr;
                slot = i;
                break;
            }
        }
        if (slot < s_pinMdl.size() && s_pinLines < 80u && now - s_pinLast[slot] >= std::chrono::seconds(3)) {
            s_pinLast[slot] = now;
            ++s_pinLines;
            const float px = Memory::ReadFloat32(scnMdlAddr + 0x54u + 3u * 4u);
            const float py = Memory::ReadFloat32(scnMdlAddr + 0x54u + 7u * 4u);
            const float pz = Memory::ReadFloat32(scnMdlAddr + 0x54u + 11u * 4u);
            const uint32_t mgr = Memory::Read32(0x806F5B80u);
            const uint32_t b = Memory::Contains(mgr + 4804u, 4u) ? Memory::Read32(mgr + 4804u) : 0u;
            float dist = -1.0f, by = 0.0f;
            if (b != 0u && Memory::Contains(b, 0x40u)) {
                const float dx = Memory::ReadFloat32(b + 0x30u) - px, dz = Memory::ReadFloat32(b + 0x38u) - pz;
                dist = std::sqrt(dx * dx + dz * dz);
                by = Memory::ReadFloat32(b + 0x34u);
            }
            const uint32_t flags = Memory::Read32(scnMdlAddr + 0xCCu);
            std::fprintf(stderr,
                         "[wsr-vr] glf-pin %s mdl=0x%08X pos=(%.1f,%.1f,%.1f) flags=0x%08X hidden=%d ball dist=%.1f u ball y=%.1f\n",
                         name, scnMdlAddr, px, py, pz, flags, (flags & 0x60u) != 0u ? 1 : 0, dist, by);
        }
    }
    const char* why = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_golf_census_mutex);
        if (g_golf_census_lines >= 400u) {
            return;
        }
        GolfCensusName* rec = nullptr;
        for (size_t i = 0; i < g_golf_census_count; ++i) {
            if (std::strcmp(g_golf_census[i].name, name) == 0) {
                rec = &g_golf_census[i];
                break;
            }
        }
        if (rec == nullptr) {
            if (g_golf_census_count >= g_golf_census.size()) {
                return;
            }
            rec = &g_golf_census[g_golf_census_count++];
            std::snprintf(rec->name, sizeof(rec->name), "%s", name);
            rec->last = now;
            why = "new";
        } else if ((isClub || isBall || isMii) && now - rec->last >= std::chrono::seconds(2)) {
            rec->last = now;
            why = "track";
        }
        if (why == nullptr) {
            return;
        }
        ++g_golf_census_lines;
    }
    float a[12];
    float b[12];
    for (uint32_t i = 0; i < 12u; ++i) {
        a[i] = Memory::ReadFloat32(scnMdlAddr + 0x24u + i * 4u);
        b[i] = Memory::ReadFloat32(scnMdlAddr + 0x54u + i * 4u);
    }
    uint32_t clubMgr = 0u;
    if (isClub && Memory::Contains(0x806F5B40u, 4u)) {
        clubMgr = Memory::Read32(0x806F5B40u);
    }
    std::fprintf(stderr,
                 "[wsr-vr] glf-census %s mdl=0x%08X name=%s bboxH=%.2f flags=0x%08X clubMgr=0x%08X "
                 "m24=[%.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f] "
                 "m54=[%.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f]\n",
                 why, scnMdlAddr, name, bboxH, Memory::Read32(scnMdlAddr + 0xCCu), clubMgr,
                 a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11],
                 b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11]);
}

namespace {

// Golf (scene 14) club: only the held club is live (its LOCAL translation lies within 40 u of the
// golfer; the other 15 keep stale or identity matrices). The game's pose is read from the ScnObj
// LOCAL matrix (+0x0C; the club has no parent, local == world in run base_1797278232); while a
// hand holds the club, the hand pose is written to LOCAL and WORLD (+0x3C).
void GolfObserveClub(uint32_t scnMdlAddr, const char* name) noexcept {
    if (!Memory::Contains(scnMdlAddr + 0x0Cu, 0x60u)) {
        return;
    }
    Mtx34 game{};
    for (uint32_t i = 0; i < 12u; ++i) {
        game[i] = Memory::ReadFloat32(scnMdlAddr + 0x0Cu + i * 4u);
    }
    Mtx34 out{};
    bool write = false;
    const char* state = "rest";
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& gr = g_golf;
        if (!gr.hasAvatar) {
            return;
        }
        const float dx = game[3] - gr.avatarPos.x, dy = game[7] - gr.avatarPos.y, dz = game[11] - gr.avatarPos.z;
        if (dx * dx + dy * dy + dz * dz > 40.0f * 40.0f) {
            return;  // a club that is not in the golfer's hands
        }
        const size_t n = std::strlen(name);
        const bool isRight = n > 0 && name[n - 1] == 'R';
        if (gr.clubMdl != scnMdlAddr) {
            std::fprintf(stderr, "[wsr-vr] golf club live mdl=0x%08X name=%s right=%d\n", scnMdlAddr, name, isRight ? 1 : 0);
            gr.clubMdl = scnMdlAddr;
            gr.clubIsRight = isRight;
            gr.clubLenIndex = -1;
            for (int i = 0; i < static_cast<int>(sizeof(kGolfClubLens) / sizeof(kGolfClubLens[0])); ++i) {
                const size_t tl = std::strlen(kGolfClubLens[i].tag);
                if (std::strncmp(name + 13, kGolfClubLens[i].tag, tl) == 0 && name[13 + tl] == '_') {
                    gr.clubLenIndex = i;
                }
            }
            std::fprintf(stderr, "[wsr-vr] golf club size index=%d scale=%.3f (upm %.2f, player eye %.2f m)\n",
                         gr.clubLenIndex, GolfClubScale(gr), gr.upm, gr.playerEyeM);
        }
        if (g_policy.camera_mode == CameraMode::FirstPerson &&
            SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace) {
            write = GolfClubStepLocked(game, out, &state);
        }
    }

    {
        // TEMP glf-club-vis (run base_1797388119: the putter could not be seen, though its contacts
        // worked). Every 0.5 s for each live club (cap 60 lines): ScnObj flags +0xCC (draw-disable bits
        // 5|6), the game's LOCAL (+0x0C) translation and column scale, WORLD (+0x3C) translation, and
        // whether we wrote the hand pose this call.
        static uint32_t s_visLines = 0;
        static auto s_visLast = std::chrono::steady_clock::time_point{};
        static uint32_t s_visMdl = 0u;
        static uint32_t s_visPerMdl = 0u;
        const auto nowV = std::chrono::steady_clock::now();
        if (s_visMdl != scnMdlAddr) {
            s_visMdl = scnMdlAddr;
            s_visPerMdl = 0u;
        }
        if (s_visLines < 60u && s_visPerMdl < 12u && nowV - s_visLast >= std::chrono::milliseconds(500)) {
            s_visLast = nowV;
            ++s_visLines;
            ++s_visPerMdl;
            const float sx = std::sqrt(game[0] * game[0] + game[4] * game[4] + game[8] * game[8]);
            const float sy = std::sqrt(game[1] * game[1] + game[5] * game[5] + game[9] * game[9]);
            std::fprintf(stderr,
                         "[wsr-vr] glf-club-vis %s mdl=0x%08X flags=0x%08X local=(%.2f,%.2f,%.2f) scale=(%.3f,%.3f) "
                         "world=(%.2f,%.2f,%.2f) write=%d state=%s\n",
                         name, scnMdlAddr, Memory::Read32(scnMdlAddr + 0xCCu), game[3], game[7], game[11], sx, sy,
                         Memory::ReadFloat32(scnMdlAddr + 0x3Cu + 12u), Memory::ReadFloat32(scnMdlAddr + 0x3Cu + 28u),
                         Memory::ReadFloat32(scnMdlAddr + 0x3Cu + 44u), write ? 1 : 0, state);
        }
    }
    // TEMP putter test (run base_1797389986's glf-club-dump): the putter's ScnMdl (+0xC0..+0x240) matched
    // the visible WD1 / IR9 / SW ones except for its matrices, pointers and the opaque draw priority
    // (+0xD0, nw4r ScnObj mPriorityDrawOpa): 0x08 for PT_R, 0x21 for every other club. Its materials
    // (glf_club.brres) differ only in TEV setup and an I4 reflection texture. Give the putter the other
    // clubs' priority to see whether its draw slot is what hides it in VR.
    if (std::strstr(name, "_PT_") != nullptr && Memory::Contains(scnMdlAddr + 0xD0u, 2u)) {
        const uint8_t prio = Memory::Read8(scnMdlAddr + 0xD0u);
        if (prio == 0x08u) {
            Memory::Write8(scnMdlAddr + 0xD0u, 0x21u);
            static uint32_t s_prioLogs = 0u;
            if (s_prioLogs < 8u) {
                ++s_prioLogs;
                std::fprintf(stderr, "[wsr-vr] golf putter draw priority 0x08 -> 0x21 (%s mdl=0x%08X)\n", name,
                             scnMdlAddr);
            }
        }
    }

    {
        // TEMP (Golf calibration): the game's own club rotation next to the raw right controller aim
        // orientation and the remote buttons, every 0.2 s, capped at 300 lines.
        static uint32_t s_calLines = 0;
        static auto s_last = std::chrono::steady_clock::time_point{};
        const auto now = std::chrono::steady_clock::now();
        if (s_calLines < 300u && now - s_last >= std::chrono::milliseconds(200)) {
            OpenXRWiiRemoteSample xr{};
            if (OpenXRReadWiiRemote(xr)) {
                s_last = now;
                ++s_calLines;
                std::fprintf(stderr,
                             "[wsr-vr] glf-cal t=%lld state=%s hold=0x%04X q=(%.3f,%.3f,%.3f,%.3f) "
                             "game=[%.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f]\n",
                             static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                        now.time_since_epoch()).count()),
                             state, xr.hold, xr.orientation[0], xr.orientation[1], xr.orientation[2],
                             xr.orientation[3], game[0], game[1], game[2], game[3], game[4], game[5], game[6],
                             game[7], game[8], game[9], game[10], game[11]);
            }
        }
    }

    {
        // TEMP (Golf club shake): every posture call while held (cap 400 lines): the guest frame, the
        // call index in that frame, how far the LOCAL matrix found at entry is from what we wrote last
        // call (game overwrite?), the new head point and the raw lead grip position in seat space.
        static uint32_t s_lines = 0;
        static Mtx34 s_lastOut{};
        static bool s_hasLast = false;
        static uint64_t s_frame = 0;
        static uint32_t s_call = 0;
        uint64_t frame = 0;
        detail::Vec3 grip{};
        {
            std::lock_guard<std::mutex> lock(g_policy_mutex);
            frame = g_policy.guest_frame_counter;
        }
        s_call = frame == s_frame ? s_call + 1u : 0u;
        s_frame = frame;
        if (write && s_lines < 400u) {
            ++s_lines;
            float dT = -1.0f, dR = -1.0f;
            if (s_hasLast) {
                const float ax = game[3] - s_lastOut[3], ay = game[7] - s_lastOut[7], az = game[11] - s_lastOut[11];
                dT = std::sqrt(ax * ax + ay * ay + az * az);
                dR = 0.0f;
                for (int i = 0; i < 12; ++i) {
                    if (i % 4 != 3) {
                        dR = std::max(dR, std::fabs(game[i] - s_lastOut[i]));
                    }
                }
            }
            const DrivingSnapshot d = OpenXRReadDriving();
            grip = {d.hands[0].seat_from_grip[3], d.hands[0].seat_from_grip[7], d.hands[0].seat_from_grip[11]};
            std::fprintf(stderr,
                         "[wsr-vr] glf-shake f=%llu call=%u state=%s entry-vs-last dT=%.3f dR=%.4f out=(%.3f,%.3f,%.3f) "
                         "gripL=(%.4f,%.4f,%.4f)\n",
                         static_cast<unsigned long long>(frame), s_call, state, dT, dR, out[3], out[7], out[11], grip.x,
                         grip.y, grip.z);
        }
        if (write) {
            s_lastOut = out;
            s_hasLast = true;
        } else {
            s_hasLast = false;
        }
    }

    if (write) {
        for (uint32_t i = 0; i < 12u; ++i) {
            Memory::WriteFloat32(scnMdlAddr + 0x0Cu + i * 4u, out[i]);
            Memory::WriteFloat32(scnMdlAddr + 0x3Cu + i * 4u, out[i]);
        }
    }
}

// TEMP (Golf ball trace). 0x80CFF7E0 (vtable 0x806BF020) is the ball's nw4r::snd 3D sound actor:
// +0x74 position, +0x80 per-frame velocity; its velocity going non-zero marks the launch frame
// (run base_1797289882). The Golf ball methods func_80411FDC / 80413340 / 80413670 / 80413BC0 call
// the actor's position wrapper func_802BA7FC (-> Sound3DActor::SetPosition 0x80153590) with
// r3 = *(B + 376), r4 = *(B + 76) (build/generated/functions), so the ball object B holds the actor
// pointer at +376 and a pointer to its position vector at +76. Find B by scanning MEM1/MEM2 for the
// actor pointer (kept when *(B + 76) points near the ball model), then dump B +0..+0x1C0 and the
// position block (-0x20..+0x60) on launch frames -1, 0, +1, +2 and +20 (3 shots max, glf-ball).
// Caller holds g_policy_mutex.
namespace {
constexpr uint32_t kGolfBallDumpLen = 0x1C0u;
constexpr uint32_t kGolfPosDumpLen = 0x80u;
void GolfBallDumpBytes(const char* tag, const char* when, uint32_t base, const uint8_t* bytes, uint32_t len) noexcept {
    for (uint32_t row = 0; row < len / 32u; ++row) {
        char line[8 * 24 + 1];
        size_t o = 0;
        for (uint32_t w = 0; w < 8u; ++w) {
            const uint8_t* q = bytes + row * 32u + w * 4u;
            const uint32_t bits = (uint32_t(q[0]) << 24) | (uint32_t(q[1]) << 16) | (uint32_t(q[2]) << 8) | q[3];
            float f;
            std::memcpy(&f, &bits, 4);
            const bool ptrLike = bits >= 0x80000000u && bits < 0x94000000u;
            const bool niceFloat = (bits & 0x7F800000u) != 0x7F800000u && std::fabs(f) > 1e-6f && std::fabs(f) < 1e7f;
            o += static_cast<size_t>(ptrLike || !niceFloat ? std::snprintf(line + o, sizeof(line) - o, " %08X", bits)
                                                           : std::snprintf(line + o, sizeof(line) - o, " %.6g", f));
        }
        std::fprintf(stderr, "[wsr-vr] glf-ball %s %s +0x%03X:%s\n", tag, when, row * 32u, line);
    }
    (void)base;
}
void GolfBallRead(uint32_t addr, uint8_t* out, uint32_t len) noexcept {
    for (uint32_t i = 0; i < len; i += 4u) {
        const uint32_t w = Memory::Contains(addr + i, 4u) ? Memory::Read32(addr + i) : 0u;
        out[i] = uint8_t(w >> 24);
        out[i + 1] = uint8_t(w >> 16);
        out[i + 2] = uint8_t(w >> 8);
        out[i + 3] = uint8_t(w);
    }
}
}  // namespace

// Own swing -> launch. Ball object B (found by GolfLaunchWatchLocked; NOTES "Run base_1797303578"):
// +0x5C flight frame counter, +0x60 0x01000000 in flight, +0x7C..+0x84 launch velocity (the game copies
// +0x88 there at 0x80412C24 in func_804125AC), +0x88..+0x90 the velocity the flight integrates (per
// substep, 4 substeps a frame; drag at 0x80412D74), +0x94 its speed. On the first flight frame, if the
// club hit the ball within the last 0.7 s, the game's launch velocity is replaced: speed from the head
// speed (x smash x kGolfBallScale), the game's own elevation (its club loft), and a start direction of
// 0.75 face + 0.25 path off the target line. During that flight, until the first bounce, the face-to-path
// difference adds a sideways velocity each frame (slice / hook). Wind, flight, bounce and scoring stay
// the game's. Caller holds g_policy_mutex.
// TEMP glf-fly: whole-flight trace of the ball (run base_1797369591: a 2.2 u/substep drive came to rest
// 795 u from the tee, the game's own 1.25 drive 785 u, yet our flight led both for the first 20 frames).
// Every 10 frames while byte +96 != 0, plus every frame where vy jumps up (bounce) or +60 changes:
// pos +0x30, v +0x88, |v| +0x94, spin +0x98, +0x9C, +0x60, flight counter +0x5C, horizontal distance.
void GolfFlightTraceLocked(uint32_t ball) noexcept {
    static bool s_flying = false;
    static uint32_t s_flights = 0, s_lines = 0, s_frames = 0, s_prevState = 0;
    static float s_x0 = 0, s_y0 = 0, s_z0 = 0, s_prevVy = 0, s_maxY = 0, s_prevA0 = 0;
    const bool flying = Memory::Read8(ball + 96u) != 0u;
    const uint32_t state = Memory::Read32(ball + 0x60u);
    const float x = Memory::ReadFloat32(ball + 0x30u), y = Memory::ReadFloat32(ball + 0x34u), z = Memory::ReadFloat32(ball + 0x38u);
    const float vx = Memory::ReadFloat32(ball + 0x88u), vy = Memory::ReadFloat32(ball + 0x8Cu), vz = Memory::ReadFloat32(ball + 0x90u);
    if (flying && !s_flying) {
        s_flying = true;
        ++s_flights;
        s_lines = 0;
        s_frames = 0;
        s_x0 = x; s_y0 = y; s_z0 = z; s_maxY = y;
        s_prevVy = vy;
        s_prevState = state;
    }
    if (!s_flying || s_flights > 6u) {
        return;
    }
    const float d = std::sqrt((x - s_x0) * (x - s_x0) + (z - s_z0) * (z - s_z0));
    s_maxY = std::max(s_maxY, y);
    const bool bounce = vy > s_prevVy + 0.02f;
    const bool stateChange = state != s_prevState;
    const float a0 = Memory::ReadFloat32(ball + 0xA0u);  // ground spin (backspin port, GolfSpinApply)
    const bool a0Change = a0 != s_prevA0;
    s_prevA0 = a0;
    if ((s_frames % 10u == 0u || bounce || stateChange || a0Change || !flying) && s_lines < 120u) {
        ++s_lines;
        std::fprintf(stderr,
                     "[wsr-vr] glf-fly #%u t=%u%s%s%s d=%.1f h=%.1f (apex %.1f) pos=(%.1f,%.1f,%.1f) v=(%.3f,%.3f,%.3f) "
                     "|v|=%.3f spin=%.4f +9C=%.4f +A0=%.4f +60=%08X +5C=%u\n",
                     s_flights, s_frames, bounce ? " BOUNCE" : "", stateChange ? " STATE" : "", flying ? "" : " END", d,
                     y - s_y0, s_maxY - s_y0, x, y, z, vx, vy, vz, Memory::ReadFloat32(ball + 0x94u),
                     Memory::ReadFloat32(ball + 0x98u), Memory::ReadFloat32(ball + 0x9Cu), a0, state, Memory::Read32(ball + 0x5Cu));
    }
    s_prevVy = vy;
    s_prevState = state;
    ++s_frames;
    if (!flying) {
        s_flying = false;
    }
}

// Ball trail sampling (user 2026-12-15: "add trails to the ball ONLY WHEN IN AIR"), once per guest frame.
// In the air the game's vertical velocity (+0x8C, per substep) drops by gravity every frame (0.004 to
// 0.006 u per frame in run base_1797391110); rolling keeps it nearly constant and a bounce makes it jump up
// for one frame.
// Run base_1797398096 (user: "the trail is very finicky"): the old trail started 3 frames after the
// launch, ended at every bounce and restarted from nothing (the 90-point arc vanished at once, then 6- to
// 25-point stubs flickered on each hop), and 90 frames showed only the last 1.5 s.
// Now one trail per shot: it starts on the launch frame (flight byte +96 rising), carries on through the
// bounces, and ends once the ball rolls (6 frames in a row within 1.5 u of the ground under it), then
// shrinks from its tail. A ball that goes airborne again after rolling (3 frames more than 3 u above
// the ground, e.g. off a ledge) starts a new one from the positions that led up to it. Flight byte 0 clears it.
// Run base_1797451898 (user: "trails still intermittent"): both drives logged one unbroken trail, but
//  - 90 points at one per 2 frames held only the last 3 s of a 5.8 s drive, so the tail ran off the tee
//    and chased the ball;
//  - every putt drew a 4-point trail along the green that ended 6 frames later (a flash on each putt).
// Now a launch along the ground (vy below kTrailLaunchVy: putts, bump-and-runs) starts no trail (the
// airborne-again rule still catches a hop), and the trail keeps the whole flight: a point per frame,
// and each time the buffer is full every second point is dropped and the spacing doubles (96 frames,
// 192, 384, ...). The newest point always follows the ball.
void GolfTrailSampleLocked(uint32_t ball) noexcept {
    auto& gr = g_golf;
    static uint64_t s_lastFrame = ~0ull;
    static float s_prevVy = 0.0f;
    static uint32_t s_fallFrames = 0u, s_quietFrames = 0u, s_frameIdx = 0u, s_stride = 1u;
    constexpr float kTrailLaunchVy = 0.05f;  // u/substep; putts launch at |vy| < 0.004, a wedge at ~0.5
    static bool s_wasFlying = false;
    static std::array<detail::Vec3, 4> s_recent{};
    static uint32_t s_recentCount = 0u;
    static uint32_t s_logs = 0u;
    if (g_policy.guest_frame_counter == s_lastFrame) {
        return;
    }
    s_lastFrame = g_policy.guest_frame_counter;
    const bool flying = Memory::Read8(ball + 96u) != 0u;
    const detail::Vec3 p{Memory::ReadFloat32(ball + 0x30u), Memory::ReadFloat32(ball + 0x34u),
                         Memory::ReadFloat32(ball + 0x38u)};
    const float vy = Memory::ReadFloat32(ball + 0x8Cu);
    const auto now = std::chrono::steady_clock::now();
    const bool valid = std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::isfinite(vy);
    if (!flying || !valid) {
        if (gr.trailLive) {
            gr.trailLive = false;
            gr.trailEndAt = now;
        }
        s_prevVy = 0.0f;
        s_fallFrames = 0u;
        s_quietFrames = 0u;
        s_recentCount = 0u;
        s_wasFlying = flying;
        if (!flying) {
            gr.trailCount = 0u;
        }
        return;
    }
    const auto push = [&](const detail::Vec3& q) {
        if (gr.trailCount == GolfRig::kTrailMax) {
            // Full: keep the even points (the tee end stays), drop the odd ones, double the spacing.
            uint32_t n = 0u;
            for (uint32_t i = 0; i < gr.trailCount; i += 2u) {
                gr.trail[n++] = gr.trail[i];
            }
            gr.trailCount = n;
            s_stride *= 2u;
        }
        gr.trail[gr.trailCount++] = q;
    };
    const auto restart = [&]() {
        gr.trailLive = true;
        gr.trailCount = 0u;
        s_frameIdx = 0u;
        s_stride = 1u;
    };
    // Run base_1797403584 (user: "the trail stops, starts and stops again"): backspin lift keeps vy rising
    // for the first ~30 frames of a drive, so the vy test read the climb as rolling (trail end after 4
    // points, restart at frame 30). Now the ball's own ground probe decides: func_804125AC (ball update,
    // r15 = ball) passes the ball XZ from *(ball+76) to the ground query 0x803EF93C and stores the hit point
    // at ball +208/+212/+216 (0xD0..0xD8; skipped on surface types 7 and 12, so it can go stale over
    // water/OB). Height above ground = +0x34 - +0xD4. Grounded = 0 to 1.5 u above it (1.5 u = 15 cm at
    // the game's 10 u/m); below -1 u the probe is stale and the ball counts as airborne.
    const float groundY = Memory::ReadFloat32(ball + 0xD4u);
    const float aboveGround = std::isfinite(groundY) ? p.y - groundY : 99.0f;
    const bool grounded = aboveGround < 1.5f && aboveGround > -1.0f;
    const bool launched = !s_wasFlying;
    s_wasFlying = true;
    const bool falling = !launched && !grounded && aboveGround > 3.0f;  // clearly airborne again
    s_prevVy = vy;
    s_fallFrames = falling ? s_fallFrames + 1u : 0u;
    s_quietFrames = !grounded || launched ? 0u : s_quietFrames + 1u;
    if (launched) {
        gr.trailLive = false;
        gr.trailCount = 0u;
        if (vy >= kTrailLaunchVy) {
            restart();
            push(p);
        }
        if (s_logs < 60u) {
            ++s_logs;
            std::fprintf(stderr, "[wsr-vr] golf trail %s (launch): ball at (%.1f,%.1f,%.1f) vy=%.3f\n",
                         gr.trailLive ? "start" : "none, along the ground", p.x, p.y, p.z, vy);
        }
    } else if (gr.trailLive && s_quietFrames >= 6u) {
        gr.trailLive = false;  // rolling: the trail shrinks away from its tail
        gr.trailEndAt = now;
        if (s_logs < 60u) {
            ++s_logs;
            std::fprintf(stderr, "[wsr-vr] golf trail end: %u points, ball at (%.1f,%.1f,%.1f) vy=%.3f above ground %.2f u\n",
                         gr.trailCount, p.x, p.y, p.z, vy, aboveGround);
        }
    } else if (!gr.trailLive && s_fallFrames >= 3u) {
        restart();
        for (uint32_t i = 0; i < s_recentCount; ++i) {
            push(s_recent[i]);
        }
        if (s_logs < 60u) {
            ++s_logs;
            std::fprintf(stderr, "[wsr-vr] golf trail start (airborne again): ball at (%.1f,%.1f,%.1f) vy=%.3f above ground %.2f u\n",
                         p.x, p.y, p.z, vy, aboveGround);
        }
    }
    if (gr.trailLive && !launched) {
        if (++s_frameIdx >= s_stride || gr.trailCount < 2u) {
            s_frameIdx = 0u;
            push(p);
        } else {
            gr.trail[gr.trailCount - 1u] = p;  // the head follows the ball between kept points
        }
    }
    // The last positions before an airborne-again test passes.
    if (s_fallFrames == 0u) {
        s_recentCount = 0u;
    }
    if (s_recentCount == s_recent.size()) {
        std::copy(s_recent.begin() + 1, s_recent.end(), s_recent.begin());
        --s_recentCount;
    }
    s_recent[s_recentCount++] = p;
}

// TEMP glf-putt (user 2026-12-15: short putts "either stop or fall through", maybe from topping the ball
// into the ground): every putter flight (club index 7 at contact), every frame for the first 20 frames,
// then every 5 frames, plus any frame where the ball drops more than 0.3 u below its start height or +60
// changes: pos +0x30, v +0x88, |v| +0x94, +0x60, +0x5C. 16 putts, 80 lines each.
void GolfPuttTraceLocked(uint32_t ball) noexcept {
    auto& gr = g_golf;
    static bool s_active = false;
    static uint32_t s_putts = 0u, s_lines = 0u, s_frames = 0u, s_prevState = 0u;
    static float s_x0 = 0, s_y0 = 0, s_z0 = 0, s_minY = 0;
    static uint64_t s_lastFrame = ~0ull;
    if (g_policy.guest_frame_counter == s_lastFrame) {
        return;
    }
    s_lastFrame = g_policy.guest_frame_counter;
    const bool flying = Memory::Read8(ball + 96u) != 0u;
    const uint32_t state = Memory::Read32(ball + 0x60u);
    const float x = Memory::ReadFloat32(ball + 0x30u), y = Memory::ReadFloat32(ball + 0x34u), z = Memory::ReadFloat32(ball + 0x38u);
    if (flying && !s_active) {
        if (gr.meterHitClub != 7 || s_putts >= 16u) {
            return;
        }
        s_active = true;
        ++s_putts;
        s_lines = 0u;
        s_frames = 0u;
        s_x0 = x; s_y0 = y; s_z0 = z; s_minY = y;
        s_prevState = state;
        std::fprintf(stderr, "[wsr-vr] glf-putt #%u start head %.1f m/s pos=(%.2f,%.2f,%.2f)\n", s_putts, gr.meterHitMps, x, y, z);
    }
    if (!s_active) {
        return;
    }
    const bool drop = y < s_minY - 0.3f;
    s_minY = std::min(s_minY, y);
    const bool stateChange = state != s_prevState;
    if ((s_frames < 20u || s_frames % 5u == 0u || drop || stateChange || !flying) && s_lines < 80u) {
        ++s_lines;
        const float d = std::sqrt((x - s_x0) * (x - s_x0) + (z - s_z0) * (z - s_z0));
        std::fprintf(stderr,
                     "[wsr-vr] glf-putt #%u t=%u%s%s%s d=%.2f dy=%.2f pos=(%.2f,%.2f,%.2f) v=(%.4f,%.4f,%.4f) |v|=%.4f +60=%08X +5C=%u\n",
                     s_putts, s_frames, drop ? " DROP" : "", stateChange ? " STATE" : "", flying ? "" : " END", d, y - s_y0, x,
                     y, z, Memory::ReadFloat32(ball + 0x88u), Memory::ReadFloat32(ball + 0x8Cu), Memory::ReadFloat32(ball + 0x90u),
                     Memory::ReadFloat32(ball + 0x94u), state, Memory::Read32(ball + 0x5Cu));
    }
    s_prevState = state;
    ++s_frames;
    if (!flying) {
        s_active = false;
    }
}

// Putt roll glide: see kPuttGlideKeep (next to GolfBallSpeed).
void GolfPuttGlideLocked(uint32_t ball) noexcept {
    auto& gr = g_golf;
    static uint64_t s_lastFrame = ~0ull;
    static float s_prevSpeed = 0.0f, s_minY = 0.0f;
    static bool s_rolling = false;
    if (g_policy.guest_frame_counter == s_lastFrame) {
        return;
    }
    s_lastFrame = g_policy.guest_frame_counter;
    // Flight bytes only (+96 = 1, +97 = 0). Run base_1797458809: from shot 3 on, +60 read 0x01000001
    // (byte +99 set once the ball reached the green, never cleared by our launch), so the old whole-word
    // test (== 0x01000000) turned the glide off and putts slowed ~2.3x faster (|v| -0.00116/frame).
    const bool flying = Memory::Read8(ball + 96u) == 1u && Memory::Read8(ball + 97u) == 0u;
    if (!flying || gr.meterHitClub != 7) {
        s_rolling = false;
        return;
    }
    const float vx = Memory::ReadFloat32(ball + 0x88u), vy = Memory::ReadFloat32(ball + 0x8Cu),
                vz = Memory::ReadFloat32(ball + 0x90u), y = Memory::ReadFloat32(ball + 0x34u);
    const float speed = std::sqrt(vx * vx + vy * vy + vz * vz);
    if (!s_rolling) {
        s_rolling = true;
        s_prevSpeed = speed;
        s_minY = y;
        return;
    }
    s_minY = std::min(s_minY, y);
    const float loss = s_prevSpeed - speed;
    float out = speed;
    if (std::fabs(vy) < 0.004f && y > s_minY - 0.05f && speed > 1e-4f && loss > 0.0f && loss < 0.01f) {
        out = speed + kPuttGlideKeep * loss;
        const float k = out / speed;
        Memory::WriteFloat32(ball + 0x88u, vx * k);
        Memory::WriteFloat32(ball + 0x8Cu, vy * k);
        Memory::WriteFloat32(ball + 0x90u, vz * k);
        Memory::WriteFloat32(ball + 0x94u, out);
    }
    s_prevSpeed = out;
}

void GolfLaunchApplyLocked(uint32_t ball) noexcept {
    auto& gr = g_golf;
    if (!Memory::Contains(ball, 0x100u)) {
        return;
    }
    GolfFlightTraceLocked(ball);
    GolfTrailSampleLocked(ball);
    GolfPuttTraceLocked(ball);
    GolfPuttGlideLocked(ball);
    const bool inFlight = Memory::Read8(ball + 96u) == 1u && Memory::Read8(ball + 97u) == 0u;  // see GolfPuttGlideLocked
    const uint32_t flightFrame = Memory::Read32(ball + 0x5Cu);
    const auto now = std::chrono::steady_clock::now();
    static bool s_launchHandled = false;  // this flight's first frame was seen (a skipped frame can show 2)
    if (!inFlight) {
        s_launchHandled = false;
    }
    if (inFlight && !s_launchHandled && flightFrame >= 1u && flightFrame <= 2u) {
        s_launchHandled = true;
        if (gr.ownLaunch) {
            gr.ownLaunch = false;  // our launch: velocity and curve are already set
            std::fprintf(stderr, "[wsr-vr] golf flight started (own launch) v=(%.3f,%.3f,%.3f)\n", Memory::ReadFloat32(ball + 0x88u),
                         Memory::ReadFloat32(ball + 0x8Cu), Memory::ReadFloat32(ball + 0x90u));
            return;
        }
        gr.curveActive = false;
        const float gx = Memory::ReadFloat32(ball + 0x88u), gy = Memory::ReadFloat32(ball + 0x8Cu),
                    gz = Memory::ReadFloat32(ball + 0x90u);
        const float gs = std::sqrt(gx * gx + gy * gy + gz * gz);
        const long long sinceMs =
            gr.contactValid ? std::chrono::duration_cast<std::chrono::milliseconds>(now - gr.contactAt).count() : -1;
        if (!gr.contactValid || now - gr.contactAt > std::chrono::milliseconds(1500)) {
            std::fprintf(stderr, "[wsr-vr] golf launch f=%llu kept (no club contact; last %lld ms ago) game v=(%.3f,%.3f,%.3f) |v|=%.3f lift +98=%.4f side +9C=%.4f spin +A0=%.4f\n",
                         static_cast<unsigned long long>(g_policy.guest_frame_counter), sinceMs, gx, gy, gz, gs,
                         Memory::ReadFloat32(ball + 0x98u), Memory::ReadFloat32(ball + 0x9Cu), Memory::ReadFloat32(ball + 0xA0u));
            return;
        }
        std::fprintf(stderr, "[wsr-vr] golf launch f=%llu %lld ms after contact\n",
                     static_cast<unsigned long long>(g_policy.guest_frame_counter), sinceMs);
        gr.contactValid = false;
        if (!std::isfinite(gs) || gs < 1e-4f) {
            return;
        }
        const float smash = gr.clubLenIndex >= 0 ? kGolfSmash[gr.clubLenIndex] : 1.3f;
        float speed = GolfBallSpeed(gr.contactSpeedMps, smash, gr.clubLenIndex, gr.contactBackswing);
        const float elev = std::asin(std::clamp(gy / gs, -1.0f, 1.0f));
        const float startRad =
            std::clamp(0.75f * gr.contactFaceRad + 0.25f * gr.contactPathRad, -0.45f, 0.45f);
        const detail::Vec3& t = gr.contactTarget;
        const detail::Vec3 right{-t.z, 0.0f, t.x};
        const float cs = std::cos(startRad), sn = std::sin(startRad);
        const float hx = t.x * cs + right.x * sn, hz = t.z * cs + right.z * sn;
        gr.launchDir = {hx, 0.0f, hz};
        const float vx = speed * std::cos(elev) * hx, vy = speed * std::sin(elev), vz = speed * std::cos(elev) * hz;
        for (uint32_t base : {0x7Cu, 0x88u}) {
            Memory::WriteFloat32(ball + base, vx);
            Memory::WriteFloat32(ball + base + 4u, vy);
            Memory::WriteFloat32(ball + base + 8u, vz);
        }
        Memory::WriteFloat32(ball + 0x94u, speed);
        const float facePath = std::clamp(gr.contactFaceRad - gr.contactPathRad, -0.5f, 0.5f);
        gr.curvePerFrame = kGolfCurvePerRadFrame * facePath * speed;
        gr.curveRight = right;
        gr.curvePrevVy = vy;
        gr.curveFrames = 0u;
        gr.curveActive = std::fabs(gr.curvePerFrame) > 1e-5f;
        std::fprintf(stderr,
                     "[wsr-vr] golf launch from swing: head %.1f m/s x smash %.2f -> |v|=%.3f u/substep (game %.3f), "
                     "elev %.1f deg, start %.1f deg (face %.1f, path %.1f), curve %.4f/frame -> v=(%.3f,%.3f,%.3f)\n",
                     gr.contactSpeedMps, smash, speed, gs, elev * 57.2958f, startRad * 57.2958f,
                     gr.contactFaceRad * 57.2958f, gr.contactPathRad * 57.2958f, gr.curvePerFrame, vx, vy, vz);
        return;
    }
    if (gr.curveActive) {
        const float vy = Memory::ReadFloat32(ball + 0x8Cu);
        // Stop at the first bounce (the vertical velocity jumps up), on landing, or after 6 s.
        if (!inFlight || vy > gr.curvePrevVy + 0.02f || ++gr.curveFrames > 360u) {
            gr.curveActive = false;
            return;
        }
        gr.curvePrevVy = vy;
        Memory::WriteFloat32(ball + 0x88u, Memory::ReadFloat32(ball + 0x88u) + gr.curveRight.x * gr.curvePerFrame);
        Memory::WriteFloat32(ball + 0x90u, Memory::ReadFloat32(ball + 0x90u) + gr.curveRight.z * gr.curvePerFrame);
    }
}

void GolfShotTraceLocked(uint32_t ball) noexcept;  // TEMP glf-shot, defined below

void GolfLaunchWatchLocked(const detail::Vec3& pos) noexcept {
    constexpr uint32_t kActor = 0x80CFF7E0u;
    static uint64_t s_lastFrame = 0;
    static bool s_wasMoving = false;
    static uint32_t s_shots = 0;
    static uint32_t s_ball = 0;          // B
    static uint32_t s_scanned = 0;       // scans done (cap 20)
    static uint64_t s_nextScan = 0;
    static uint64_t s_launchFrame = 0;   // 0 = no shot being followed
    static uint8_t s_prevB[kGolfBallDumpLen]{};
    static uint8_t s_prevP[kGolfPosDumpLen]{};
    static uint32_t s_prevPosBase = 0;
    static uint64_t s_prevFrame = 0;
    const uint64_t frame = g_policy.guest_frame_counter;
    if (frame == s_lastFrame || !Memory::Contains(kActor, 0x100u) || Memory::Read32(kActor) != 0x806BF020u) {
        return;
    }
    s_lastFrame = frame;

    // Find B (once; re-scan every 2 s while not found, at most 20 scans).
    if (s_ball != 0u && (!Memory::Contains(s_ball, kGolfBallDumpLen) || Memory::Read32(s_ball + 376u) != kActor)) {
        std::fprintf(stderr, "[wsr-vr] glf-ball lost B=0x%08X\n", s_ball);
        s_ball = 0;
    }
    if (s_ball == 0u && s_scanned < 20u && frame >= s_nextScan) {
        ++s_scanned;
        s_nextScan = frame + 120u;
        const uint32_t ranges[2][2] = {{0x80000000u, 0x81800000u}, {0x90000000u, 0x94000000u}};
        uint32_t found = 0;
        for (const auto& r : ranges) {
            if (!Memory::Contains(r[0], r[1] - r[0])) {
                continue;
            }
            for (uint32_t a = r[0] + 376u; a + 4u <= r[1]; a += 4u) {
                if (Memory::Read32(a) != kActor) {
                    continue;
                }
                const uint32_t b = a - 376u;
                const uint32_t pp = Memory::Read32(b + 76u);
                float px = 0, py = 0, pz = 0;
                const bool ppOk = Memory::Contains(pp, 12u);
                if (ppOk) {
                    px = Memory::ReadFloat32(pp);
                    py = Memory::ReadFloat32(pp + 4u);
                    pz = Memory::ReadFloat32(pp + 8u);
                }
                const float d = ppOk ? std::sqrt((px - pos.x) * (px - pos.x) + (py - pos.y) * (py - pos.y) +
                                                 (pz - pos.z) * (pz - pos.z))
                                     : -1.0f;
                const bool closeToBall = ppOk && std::isfinite(d) && d < 2.0f;
                std::fprintf(stderr,
                             "[wsr-vr] glf-ball cand B=0x%08X word0=0x%08X +76=0x%08X pos=(%.3f,%.3f,%.3f) ball=(%.3f,%.3f,%.3f) "
                             "d=%.3f %s\n",
                             b, Memory::Read32(b), pp, px, py, pz, pos.x, pos.y, pos.z, d, closeToBall ? "KEEP" : "skip");
                if (closeToBall && s_ball == 0u && Memory::Contains(b, kGolfBallDumpLen)) {
                    s_ball = b;
                }
                if (++found >= 8u) {
                    break;
                }
            }
        }
        std::fprintf(stderr, "[wsr-vr] glf-ball scan %u f=%llu cands=%u B=0x%08X\n", s_scanned,
                     static_cast<unsigned long long>(frame), found, s_ball);
    }

    const float vx = Memory::ReadFloat32(kActor + 0x80u), vy = Memory::ReadFloat32(kActor + 0x84u),
                vz = Memory::ReadFloat32(kActor + 0x88u);
    const float v2 = vx * vx + vy * vy + vz * vz;
    const bool moving = std::isfinite(v2) && v2 > 1e-6f;
    if (s_ball == 0u) {
        s_wasMoving = moving;
        return;
    }
    GolfLaunchApplyLocked(s_ball);
    GolfShotTraceLocked(s_ball);
    uint8_t curB[kGolfBallDumpLen];
    uint8_t curP[kGolfPosDumpLen];
    const uint32_t posBase = Memory::Read32(s_ball + 76u) - 0x20u;
    GolfBallRead(s_ball, curB, kGolfBallDumpLen);
    GolfBallRead(posBase, curP, kGolfPosDumpLen);
    const auto dumpNow = [&](const char* when) {
        std::fprintf(stderr,
                     "[wsr-vr] glf-ball %s shot %u f=%llu B=0x%08X posBlock=0x%08X actorVel=(%.4f,%.4f,%.4f) "
                     "ball=(%.3f,%.3f,%.3f)\n",
                     when, s_shots, static_cast<unsigned long long>(frame), s_ball, posBase + 0x20u, vx, vy, vz, pos.x,
                     pos.y, pos.z);
        GolfBallDumpBytes("B", when, s_ball, curB, kGolfBallDumpLen);
        GolfBallDumpBytes("P", when, posBase, curP, kGolfPosDumpLen);
    };
    if (moving && !s_wasMoving && s_shots < 3u) {
        ++s_shots;
        s_launchFrame = frame;
        if (s_prevFrame + 1u == frame) {
            std::fprintf(stderr, "[wsr-vr] glf-ball f-1 shot %u f=%llu B=0x%08X posBlock=0x%08X\n", s_shots,
                         static_cast<unsigned long long>(s_prevFrame), s_ball, s_prevPosBase + 0x20u);
            GolfBallDumpBytes("B", "f-1", s_ball, s_prevB, kGolfBallDumpLen);
            GolfBallDumpBytes("P", "f-1", s_prevPosBase, s_prevP, kGolfPosDumpLen);
        }
        dumpNow("f0");
    } else if (s_launchFrame != 0u) {
        const uint64_t k = frame - s_launchFrame;
        if (k == 1u) {
            dumpNow("f+1");
        } else if (k == 2u) {
            dumpNow("f+2");
        } else if (k >= 20u) {
            dumpNow("f+20");
            s_launchFrame = 0;
        }
    }
    std::memcpy(s_prevB, curB, kGolfBallDumpLen);
    std::memcpy(s_prevP, curP, kGolfPosDumpLen);
    s_prevPosBase = posBase;
    s_prevFrame = frame;
    s_wasMoving = moving;
}

// TEMP glf-shot trace (rewrite of the hit trigger, 2026-12-15). The game's shot commit is
// func_803FA4F0(player mgr) -> func_80408B74(club mgr, power, ..., r7=1), then func_80410CAC(ball mgr)
// (sets ball +0x60 = 1). The Golf state machine (*(r13-11456) = 0x806F5B00) calls them from the state
// calcs 0x803F7E48 / 0x803F7FB8 when the current player (*(*(0x806F5B08) + 1636)) has +392 == +400.
// Logs every change of those fields so one swing shows which ids mean address / backswing / impact.
void GolfShotTraceLocked(uint32_t ball) noexcept {
    static uint32_t s_lines = 0u;
    static uint32_t s_prev[32]{};
    static bool s_hasPrev = false;
    const uint32_t seq = Memory::Read32(0x806F5B00u);
    const uint32_t pm = Memory::Read32(0x806F5B08u);
    if (!Memory::Contains(seq, 0x40u) || !Memory::Contains(pm, 0x900u)) {
        return;
    }
    const uint32_t cur = Memory::Read32(pm + 1636u);
    if (!Memory::Contains(cur, 0x1B0u)) {
        return;
    }
    uint32_t v[32]{};
    int n = 0;
    for (uint32_t o = 0; o < 0x24u; o += 4u) {
        v[n++] = Memory::Read32(seq + o);  // 0..8: state machine words
    }
    const uint32_t seqState = Memory::Read32(seq + 8u);  // current state object (0x80CFC8B4 + 20k)
    v[n++] = Memory::Contains(seqState, 16u) ? Memory::Read32(seqState) : 0u;  // 9: its vtable
    v[n++] = Memory::Read8(cur + 80u);                               // 10
    v[n++] = Memory::Read16(cur + 176u);                             // 11
    for (uint32_t o = 384u; o <= 408u; o += 4u) {
        v[n++] = Memory::Read32(cur + o);                            // 12..18: +384..+408
    }
    v[n++] = Memory::Read32(cur + 412u);                             // 19: bytes +412..415
    v[n++] = Memory::Read32(cur + 416u);                             // 20
    v[n++] = Memory::Read32(cur + 424u);                             // 21
    v[n++] = Memory::Read8(pm + 1688u) | (Memory::Read8(pm + 2218u) << 8) |
             (Memory::Read8(pm + 1652u) << 16) | (Memory::Read8(pm + 1653u) << 24);  // 22
    const uint32_t entry = Memory::Read32(cur + 232u + 4u * (v[10] & 0xFFu));
    float power = 0.0f;
    if (Memory::Contains(entry, 0x90u)) {
        power = Memory::ReadFloat32(entry + 136u);
    }
    uint32_t pbits = 0u;
    std::memcpy(&pbits, &power, 4);
    v[n++] = pbits;                                                  // 23
    const uint32_t ballMgr = Memory::Read32(0x806F5B80u);
    v[n++] = Memory::Contains(ball, 0x100u) ? Memory::Read32(ball + 0x60u) : 0u;  // 24
    v[n++] = ballMgr;                                                // 25 (ball should be ballMgr + 4816)
    v[n++] = Memory::Contains(seqState, 16u) ? Memory::Read32(seqState + 8u) : 0u;  // 26: state step
    v[n++] = Memory::Contains(seqState, 16u) ? Memory::Read8(seqState + 12u) : 0u;  // 27: step done flag
    // Ring of the last 180 frames, dumped when the ball goes into flight (3 shots max).
    struct Snap {
        uint64_t frame;
        uint32_t v[32];
        float power;
    };
    static Snap s_ring[180]{};
    static uint32_t s_ringPos = 0u, s_ringCount = 0u, s_dumps = 0u;
    static uint32_t s_prevBall = 0u;
    s_ring[s_ringPos] = Snap{g_policy.guest_frame_counter, {}, power};
    std::memcpy(s_ring[s_ringPos].v, v, sizeof(v));
    s_ringPos = (s_ringPos + 1u) % 180u;
    s_ringCount = std::min(s_ringCount + 1u, 180u);
    if (v[24] == 0x01000000u && s_prevBall != 0x01000000u && s_dumps < 3u) {
        ++s_dumps;
        std::fprintf(stderr, "[wsr-vr] glf-shot RING launch #%u (last %u frames)\n", s_dumps, s_ringCount);
        for (uint32_t k = 0; k < s_ringCount; ++k) {
            const Snap& sn = s_ring[(s_ringPos + 180u - s_ringCount + k) % 180u];
            std::fprintf(stderr,
                         "[wsr-vr] glf-ring f=%llu s=[%08X %08X %08X %08X %08X %08X] vt=%08X i80=%u h176=%u "
                         "a=[%d %d %d %d %d %d %d] b=[%08X %08X %08X] pm=%08X pw=%.3f ball=%08X mgr=%08X step=%u/%u\n",
                         static_cast<unsigned long long>(sn.frame), sn.v[0], sn.v[2], sn.v[3], sn.v[4], sn.v[5], sn.v[6],
                         sn.v[9], sn.v[10], sn.v[11], static_cast<int32_t>(sn.v[12]), static_cast<int32_t>(sn.v[13]),
                         static_cast<int32_t>(sn.v[14]), static_cast<int32_t>(sn.v[15]), static_cast<int32_t>(sn.v[16]),
                         static_cast<int32_t>(sn.v[17]), static_cast<int32_t>(sn.v[18]), sn.v[19], sn.v[20], sn.v[21],
                         sn.v[22], static_cast<double>(sn.power), sn.v[24], sn.v[25], sn.v[26], sn.v[27]);
        }
    }
    s_prevBall = v[24];
    // Live change log ignores the frame counters (state machine +16, player +384, +388).
    uint32_t key[32];
    std::memcpy(key, v, sizeof(v));
    key[4] = 0u;   // state machine +16 (frame counter)
    key[12] = 0u;  // player +384 (counts, wraps at 240)
    key[6] = 0u;   // state machine +24 (counts)
    key[13] = 0u;  // player +388 (counts)
    if (s_hasPrev && std::memcmp(key, s_prev, sizeof(key)) == 0) {
        return;
    }
    std::memcpy(s_prev, key, sizeof(key));
    s_hasPrev = true;
    if (s_lines >= 600u) {
        return;
    }
    ++s_lines;
    std::fprintf(stderr,
                 "[wsr-vr] glf-shot f=%llu seq=%08X [%08X %08X %08X %08X %08X %08X %08X %08X %08X] st.vt=%08X cur=%08X "
                 "i80=%u h176=%u a384=%d a388=%d a392=%d a396=%d a400=%d a404=%d a408=%d b412=%08X b416=%08X "
                 "b424=%08X pm=%08X power=%.3f ball60=%08X step=%u/%u\n",
                 static_cast<unsigned long long>(g_policy.guest_frame_counter), seq, v[0], v[1],
                 v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], cur, v[10], v[11], static_cast<int32_t>(v[12]),
                 static_cast<int32_t>(v[13]), static_cast<int32_t>(v[14]), static_cast<int32_t>(v[15]),
                 static_cast<int32_t>(v[16]), static_cast<int32_t>(v[17]), static_cast<int32_t>(v[18]), v[19], v[20],
                 v[21], v[22], static_cast<double>(power), v[24], v[26], v[27]);
}

// Floating shot window (user, 2026-12-21: "show a view window in front of the player with wii light blue
// border ... with the vanilla WSR camera shown to show the flight of the ball. This window should only pop
// up after hitting"). Golf (14) and Frisbee Golf (15). Aurora replays the frame's full-screen perspective
// draws through the game's own camera (its vanilla follow camera; no HUD, no inset map) onto a seat-space
// quad: the picture with rounded corners, a small gap, then a rounded Wii light blue border (user: "round the
// corners of the view and add a small gap before the light blue border with rounded corners"). It stays put in
// the room while open. Caller holds g_policy_mutex.
// When (user, 2026-12-21: "Only make the window shown once the camera change happens, showing a window from
// the player perspective makes no sense"): Golf opens it when the game's flight camera switches to its
// landing view (active mode *(M+8) == *(M+36), manager M = *(0x806F5B58); see GolfPredictApply) and shows it
// while that view lasts. Frisbee Golf (camera not traced) opens it once the game camera is more than
// kShotWindowMoveM from where it was at the release, and keeps it until the next throw spot.
// Where (same message: "toward the direction the ball travels but down at a 45deg angle as to not block the
// view"): latched when it opens, kShotWindowDistM from the head along the shot's horizontal direction tilted
// kShotWindowDownRad below the horizon, facing the head (tilted back by the same angle).
constexpr float kShotWindowDistM = 1.8f;
constexpr float kShotWindowDownRad = 0.5235988f;  // 30 deg (user: "move it higher something like 30deg"; was 45)
constexpr float kShotWindowHalfWidthM = 0.55f;
constexpr float kShotWindowMoveM = 5.0f;
constexpr float kShotWindowRestS = 2.0f;

}  // namespace

void ShotWindowPublishLocked(int sport, float dirX, float dirZ, float upm) noexcept {
    static bool s_on = false;
    static int s_sport = 0;
    static float s_pose[12]{};
    static bool s_camRefValid = false;
    static detail::Vec3 s_camRef{};
    const auto close = [&](const char* why) {
        if (s_on) {
            aurora_set_stereo_shot_window(nullptr, 0.0f);
            std::fprintf(stderr, "[wsr-vr] shot window closed (%s)\n", why);
            s_on = false;
        }
    };
    static bool s_restValid = false, s_restDone = false;
    static detail::Vec3 s_restPos{};
    static std::chrono::steady_clock::time_point s_restAt{};
    static float s_maxMoveM = 0.0f;  // TEMP dgl-shotwin: furthest the Frisbee Golf camera got this flight
    if (sport != s_sport) {
        if (s_sport == 15 && !s_on) {
            std::fprintf(stderr, "[wsr-vr] dgl-shotwin: flight ended, window never opened (camera moved at most %.1f m, needs %.1f)\n",
                         s_maxMoveM, kShotWindowMoveM);
        }
        close("shot over");
        s_sport = sport;
        s_camRefValid = false;
        s_maxMoveM = 0.0f;
        s_restValid = false;
        s_restDone = false;
    }
    if (sport == 0) {
        return;
    }
    // Closed for the rest of the shot once the ball or disc has lain still for kShotWindowRestS (user, 2026-12-23:
    // "if the last thing you do has the shot view window open, it is still displayed on the results screen"): after
    // the last shot there is no next lie or throw spot to end it. Golf ball position +0x30..+0x38 (as glf-pin),
    // disc body +4 (as dgl-camtrace).
    if (s_restDone) {
        return;
    }
    {
        uint32_t posAddr = 0u;
        if (sport == 14) {
            const uint32_t ballMgr = Memory::Contains(0x806F5B80u, 4u) ? Memory::Read32(0x806F5B80u) : 0u;
            const uint32_t ball = ballMgr != 0u && Memory::Contains(ballMgr + 4804u, 4u) ? Memory::Read32(ballMgr + 4804u) : 0u;
            posAddr = ball != 0u ? ball + 0x30u : 0u;
        } else {
            const uint32_t disk = g_dgl.flightDisk;
            const uint32_t phys = disk != 0u && Memory::Contains(disk + 476u, 4u) ? Memory::Read32(disk + 476u) : 0u;
            const uint32_t body = phys != 0u && Memory::Contains(phys + 16u, 4u) ? Memory::Read32(phys + 16u) : 0u;
            posAddr = body != 0u ? body + 4u : 0u;
        }
        if (posAddr != 0u && Memory::Contains(posAddr, 12u) && upm > 0.1f) {
            const detail::Vec3 p{Memory::ReadFloat32(posAddr), Memory::ReadFloat32(posAddr + 4u), Memory::ReadFloat32(posAddr + 8u)};
            const float mx = p.x - s_restPos.x, my = p.y - s_restPos.y, mz = p.z - s_restPos.z;
            const auto now = std::chrono::steady_clock::now();
            if (!s_restValid || !(mx * mx + my * my + mz * mz < (0.03f * upm) * (0.03f * upm))) {
                s_restValid = true;
                s_restPos = p;
                s_restAt = now;
            } else if (std::chrono::duration<float>(now - s_restAt).count() > kShotWindowRestS) {
                s_restDone = true;
                close("ball or disc at rest");
                return;
            }
        }
    }
    const auto camPos = [](const Mtx34& m) {
        return detail::Vec3{-(m[0] * m[3] + m[4] * m[7] + m[8] * m[11]), -(m[1] * m[3] + m[5] * m[7] + m[9] * m[11]),
                            -(m[2] * m[3] + m[6] * m[7] + m[10] * m[11])};
    };
    bool want = false;
    if (sport == 14) {
        const uint32_t mgr = Memory::Contains(0x806F5B58u, 4u) ? Memory::Read32(0x806F5B58u) : 0u;
        want = mgr != 0u && Memory::Contains(mgr, 60u) && Memory::Read32(mgr + 36u) != 0u &&
               Memory::Read32(mgr + 8u) == Memory::Read32(mgr + 36u);
        if (!want) {
            close("game camera left its landing view");
            return;
        }
    } else {
        if (!g_policy.last_scene_view_valid || !(upm > 0.1f)) {
            return;
        }
        const detail::Vec3 c = camPos(g_policy.last_scene_view);
        if (!s_camRefValid) {
            s_camRef = c;
            s_camRefValid = true;
        }
        const float dx = c.x - s_camRef.x, dy = c.y - s_camRef.y, dz = c.z - s_camRef.z;
        const float moveU = std::sqrt(dx * dx + dy * dy + dz * dz);
        // TEMP dgl-camtrace (2026-12-21, user: "The framing feels wrong. Is the predicted spot just wrong?"): every
        // 15th frame of a flight (up to 24 lines), the disc (body +4), the game camera and the angle between the
        // camera's forward and the direction to the disc.
        {
            static uint32_t s_tick = 0u, s_lines = 0u, s_disk = 0u;
            const uint32_t disk = g_dgl.flightDisk;
            if (disk != s_disk) {
                s_disk = disk;
                s_tick = 0u;
                s_lines = 0u;
            }
            const uint32_t phys = Memory::Contains(disk + 476u, 4u) ? Memory::Read32(disk + 476u) : 0u;
            const uint32_t body = phys != 0u && Memory::Contains(phys + 16u, 4u) ? Memory::Read32(phys + 16u) : 0u;
            if (body != 0u && Memory::Contains(body + 4u, 24u) && (s_tick++ % 15u) == 0u && s_lines < 24u) {
                ++s_lines;
                const Mtx34& v = g_policy.last_scene_view;
                const detail::Vec3 dp{Memory::ReadFloat32(body + 4u), Memory::ReadFloat32(body + 8u), Memory::ReadFloat32(body + 12u)};
                const detail::Vec3 fw{-v[8], -v[9], -v[10]};
                detail::Vec3 to{dp.x - c.x, dp.y - c.y, dp.z - c.z};
                const float dist = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
                float ang = 0.0f;
                if (dist > 1e-3f) {
                    const float dot = (to.x * fw.x + to.y * fw.y + to.z * fw.z) / dist;
                    ang = std::acos(std::clamp(dot, -1.0f, 1.0f)) * 57.29578f;
                }
                std::fprintf(stderr, "[wsr-vr] dgl-camtrace t=%u disc=(%.1f,%.1f,%.1f) vel=(%.2f,%.2f,%.2f) cam=(%.1f,%.1f,%.1f) fwd=(%.2f,%.2f,%.2f) disc %.1f m away, %.1f deg off centre, window %s\n",
                             s_tick - 1u, dp.x, dp.y, dp.z, Memory::ReadFloat32(body + 16u), Memory::ReadFloat32(body + 20u),
                             Memory::ReadFloat32(body + 24u), c.x, c.y, c.z, fw.x, fw.y, fw.z, dist / upm, ang, s_on ? "open" : "closed");
            }
        }
        s_maxMoveM = std::max(s_maxMoveM, moveU / upm);
        want = s_on || moveU > kShotWindowMoveM * upm;
        if (!want) {
            return;
        }
    }
    if (!s_on) {
        const DrivingSnapshot d = OpenXRReadDriving();
        if (!d.head_tracked) {
            return;
        }
        const float* m = d.seat_from_head.data();
        float fx = dirX, fz = dirZ;
        float fl = std::sqrt(fx * fx + fz * fz);
        if (!(fl > 1e-4f)) {  // no shot direction: where the head faces
            fx = -m[2];
            fz = -m[10];
            fl = std::sqrt(fx * fx + fz * fz);
        }
        if (fl > 1e-4f) {
            fx /= fl;
            fz /= fl;
        } else {
            fx = 0.0f;
            fz = -1.0f;
        }
        const float c = std::cos(kShotWindowDownRad), sn = std::sin(kShotWindowDownRad);
        const float cx = m[3] + fx * c * kShotWindowDistM, cy = m[7] - sn * kShotWindowDistM,
                    cz = m[11] + fz * c * kShotWindowDistM;
        // Z toward the head, X to the right, Y = Z x X (up and away).
        const float zx = -c * fx, zy = sn, zz = -c * fz;
        const float xx = -fz, xz = fx;
        const float yx = sn * fx, yy = c, yz = sn * fz;
        const float pose[12]{
            xx, yx, zx, cx,
            0.0f, yy, zy, cy,
            xz, yz, zz, cz,
        };
        std::copy(std::begin(pose), std::end(pose), std::begin(s_pose));
        s_on = true;
        std::fprintf(stderr, "[wsr-vr] shot window opened (%s) at seat (%.2f, %.2f, %.2f) m, shot direction (%.2f, %.2f)\n",
                     sport == 14 ? "golf landing camera" : "frisbee golf camera moved", cx, cy, cz, fx, fz);
    }
    aurora_set_stereo_shot_window(s_pose, kShotWindowHalfWidthM);
}

// The wrist panel (aurora_set_stereo_watch_quad): Aurora draws the layout's tagged hole line, distance
// line and map (WsrGolfLytPaneDraw_801976b0) on a quad 10 cm above the left grip, facing the head,
// shown while the grip is within 45 cm below the head. The map's own viewport stays out of the eyes
// (WsrVRObserveViewport). Caller holds g_policy_mutex (MkwVRFirstPersonCommit).
bool WristPanelPose(const DrivingSnapshot& d, int hand, float out[12]) noexcept {
    const auto& g = d.hands[hand].seat_from_grip;
    const auto& h = d.seat_from_head;
    const float c[3] = {g[3], g[7] + 0.10f, g[11]};
    float n[3] = {h[3] - c[0], h[7] - c[1], h[11] - c[2]};
    const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    // right = up x n (horizontal), up' = n x right.
    float x[3] = {n[2], 0.0f, -n[0]};
    const float xl = std::sqrt(x[0] * x[0] + x[2] * x[2]);
    if (!(nl > 0.05f && xl > 1e-3f)) {
        return false;
    }
    for (float& v : n) {
        v /= nl;
    }
    x[0] /= xl;
    x[2] /= xl;
    const float y[3] = {n[1] * x[2] - n[2] * x[1], n[2] * x[0] - n[0] * x[2], n[0] * x[1] - n[1] * x[0]};
    const float pose[12] = {x[0], y[0], n[0], c[0], x[1], y[1], n[1], c[1], x[2], y[2], n[2], c[2]};
    std::copy(std::begin(pose), std::end(pose), out);
    return true;
}

void GolfPublishWatchLocked(bool immersive) noexcept {
    static bool s_wasShown = false;
    bool shown = false;
    if (immersive && g_policy.camera_mode == CameraMode::FirstPerson) {
        const DrivingSnapshot d = OpenXRReadDriving();
        const auto& g = d.hands[0].seat_from_grip;
        const auto& h = d.seat_from_head;
        const float dropLimit = (g_wsrSceneId.load(std::memory_order_acquire) == 15) ? 0.55f : 0.45f;
        if (d.cockpit_active && d.hands[0].grip_valid && g[7] > h[7] - dropLimit) {
            float seatFromQuad[12];
            if (WristPanelPose(d, 0, seatFromQuad)) {
                aurora_set_stereo_watch_quad(seatFromQuad, 0.05f);  // 10 cm across; height from its content
                shown = true;
            }
        }
    }
    if (!shown && s_wasShown) {
        aurora_set_stereo_watch_quad(nullptr, 0.0f);
    }
    if (shown != s_wasShown) {
        std::fprintf(stderr, "[wsr-vr] golf watch %s\n", shown ? "shown (left hand raised)" : "hidden");
    }
    s_wasShown = shown;
    // Shot view (user, 2026-12-18: "add a golf shot view like what is normally shown on screen in vanilla WSR
    // on a little panel above the map panel when you look at your left hand, this should only be shown after
    // you hit it"): the flat frame on top of the panel, from our contact (GolfRig::meterHitAt) until the stance
    // re-locks at the next lie, which clears it. Off while the panel is down, so the extra replay only runs
    // when it can be seen.
    // DISABLED 2026-12-18 (user: "It still contains menu elements and doesn't really show where the ball lies").
    // The Aurora section-3 path is kept; set kGolfShotViewEnabled to bring it back.
    constexpr bool kGolfShotViewEnabled = false;
    static bool s_shotViewOn = false;
    const bool shotView = kGolfShotViewEnabled && shown &&
                          g_golf.meterHitAt != std::chrono::steady_clock::time_point{};
    if (shotView != s_shotViewOn) {
        aurora_set_stereo_watch_shot_view(shotView);
        std::fprintf(stderr, "[wsr-vr] golf shot view %s\n", shotView ? "on" : "off");
        s_shotViewOn = shotView;
    }
}

// Golf aim line (user, 2026-12-15): a faint dashed line on the ground through the ball along the game's
// aim (GolfTargetLine, the same line the shot is measured against), drawn with the cockpit gloves
// (aurora_set_stereo_guide_ribbons channel 0, depth-tested, lifted toward the eye). Shown at address only: first person, ball at rest
// (current ball *(*(0x806F5B80) + 4804), flight byte +96 == 0, as in WsrVRObserveGolfShotState) and
// the golfer within address distance of it.
void GolfUpdateGroundProfile() noexcept {
    detail::Vec3 origin{};
    detail::Vec3 target{};
    float upm = 0.0f;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        const auto& gr = g_golf;
        if (!g_policy.session_active || SelectPresentation(g_policy) != VRPresentationMode::ImmersiveRace ||
            g_policy.camera_mode != CameraMode::FirstPerson || !gr.hasRigPose || !gr.hasStance || !gr.hasBall ||
            !gr.hasAvatar || gr.upm <= 0.1f) {
            return;
        }
        const uint32_t ballMgr = Memory::Read32(0x806F5B80u);
        const uint32_t ball = Memory::Contains(ballMgr + 4804u, 4u) ? Memory::Read32(ballMgr + 4804u) : 0u;
        const bool atRest = ball != 0u && Memory::Contains(ball, 0x1C0u) && Memory::Read8(ball + 96u) == 0u;
        const bool hitLatched = gr.meterHitAt != std::chrono::steady_clock::time_point{};
        const float hdx = gr.ballPos.x - gr.meterHitBall.x, hdz = gr.ballPos.z - gr.meterHitBall.z;
        const bool backAtHitSpot = atRest && hdx * hdx + hdz * hdz < 1.0f;
        const bool holding =
            hitLatched &&
            (!backAtHitSpot ||
             std::chrono::duration<float>(std::chrono::steady_clock::now() - gr.meterHitAt).count() < 3.0f);
        const float ax = gr.ballPos.x - gr.avatarPos.x, az = gr.ballPos.z - gr.avatarPos.z;
        const bool atAddress = ax * ax + az * az < 25.0f * 25.0f;
        if (!holding && !(atRest && atAddress)) {
            return;
        }
        origin = holding ? gr.meterHitBall : gr.ballPos;
        target = holding ? gr.meterHitTarget : GolfTargetLine(gr);
        upm = gr.upm;
        const auto& gp = gr.groundCache;
        if (gp.valid && std::fabs(gp.upm - upm) < 0.01f) {
            const float dx = origin.x - gp.origin.x, dy = origin.y - gp.origin.y, dz = origin.z - gp.origin.z;
            const float dot = target.x * gp.target.x + target.z * gp.target.z;
            if (dx * dx + dy * dy + dz * dz < 0.01f * 0.01f && dot > 0.99995f) {
                return;
            }
        }
    }
    const uint32_t terrainMgr = Memory::Read32(0x806F5B18u);  // r13 - 11432 (func_804125AC.cpp:281)
    if (!Memory::Contains(terrainMgr, 0x70u)) {
        return;
    }
    using GP = GolfRig::GroundProfile;
    GP next{};
    next.valid = true;
    next.origin = origin;
    next.target = target;
    next.upm = upm;
    const float fallbackY = origin.y - 0.50f;
    int hits = 0;
    {
        GuestInterruptCallbackContext interrupt;
        CpuContext* cpu = interrupt.get();
        const uint32_t savedSp = cpu->gpr[1];
        const uint32_t sp = savedSp - 64u;
        cpu->gpr[1] = sp;
        const uint32_t inXZ = sp + 16u;
        const uint32_t outHit = sp + 24u;
        const uint32_t maxYAddr = sp + 36u;
        Memory::WriteFloat32(maxYAddr, origin.y + 15.0f);
        const auto queryXZ = [&](float wx, float wz) -> float {
            Memory::WriteFloat32(inXZ, wx);
            Memory::WriteFloat32(inXZ + 4u, wz);
            cpu->gpr[3] = terrainMgr;
            cpu->gpr[4] = inXZ;
            cpu->gpr[5] = outHit;
            cpu->gpr[6] = 0u;
            cpu->gpr[7] = 0u;
            cpu->gpr[8] = 0u;
            cpu->gpr[9] = maxYAddr;
            MKW_GUEST_FUNC(803EF93C)(cpu);
            if (cpu->gpr[3] != 0u) {
                const float hy = Memory::ReadFloat32(outHit + 4u);
                if (std::isfinite(hy) && std::fabs(hy - origin.y) < 30.0f) {
                    ++hits;
                    return hy;
                }
            }
            return fallbackY;
        };
        for (int i = 0; i < GP::kAimSamples; ++i) {
            const float s = GP::kAimS0 + static_cast<float>(i) * GP::kStepM;
            next.centerY[i] = queryXZ(origin.x + target.x * s * upm, origin.z + target.z * s * upm);
        }
        const detail::Vec3 right{-target.z, 0.0f, target.x};
        for (int j = 0; j < GP::kMeterSamples; ++j) {
            const float s = GP::kMeterS0 + static_cast<float>(j) * GP::kStepM;
            const float cx = origin.x + target.x * s * upm;
            const float cz = origin.z + target.z * s * upm;
            next.leftY[j] = queryXZ(cx - right.x * GP::kLatHalfM * upm, cz - right.z * GP::kLatHalfM * upm);
            next.rightY[j] = queryXZ(cx + right.x * GP::kLatHalfM * upm, cz + right.z * GP::kLatHalfM * upm);
        }
        cpu->gpr[1] = savedSp;
    }
    float minY = next.centerY[0], maxY = next.centerY[0];
    for (int i = 1; i < GP::kAimSamples; ++i) {
        minY = std::min(minY, next.centerY[i]);
        maxY = std::max(maxY, next.centerY[i]);
    }
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        g_golf.groundCache = next;
    }
    static uint32_t s_groundLogs = 0u;
    if (s_groundLogs < 16u) {
        ++s_groundLogs;
        std::fprintf(stderr,
                     "[wsr-vr] golf ground profile: ballY=%.2f centerY(0)=%.2f min=%.2f max=%.2f hits=%d/97\n",
                     origin.y, next.centerY[6], minY, maxY, hits);
    }
}

namespace {

float GolfGroundYLocked(const GolfRig& gr, float s, float lat, float fallbackY) noexcept {
    using GP = GolfRig::GroundProfile;
    const auto& gp = gr.groundCache;
    if (!gp.valid) {
        return fallbackY;
    }
    const float u = std::clamp((s - GP::kAimS0) / GP::kStepM, 0.0f, static_cast<float>(GP::kAimSamples - 1));
    const int i0 = std::min(static_cast<int>(u), GP::kAimSamples - 2);
    const float f = u - static_cast<float>(i0);
    const float yc = gp.centerY[i0] + (gp.centerY[i0 + 1] - gp.centerY[i0]) * f;
    if (std::fabs(lat) <= 1e-4f) {
        return yc;
    }
    const float um = std::clamp((s - GP::kMeterS0) / GP::kStepM, 0.0f, static_cast<float>(GP::kMeterSamples - 1));
    const int j0 = std::min(static_cast<int>(um), GP::kMeterSamples - 2);
    const float fm = um - static_cast<float>(j0);
    const float edgeY = lat >= 0.0f ? gp.rightY[j0] + (gp.rightY[j0 + 1] - gp.rightY[j0]) * fm
                                    : gp.leftY[j0] + (gp.leftY[j0 + 1] - gp.leftY[j0]) * fm;
    return yc + (edgeY - yc) * (std::fabs(lat) / GP::kLatHalfM);
}

}  // namespace

void GolfPublishAimLineLocked(bool immersive) noexcept {
    auto& gr = g_golf;
    static bool s_wasShown = false;
    bool shown = false;
    if (immersive && g_policy.camera_mode == CameraMode::FirstPerson && gr.hasRigPose && gr.hasStance &&
        gr.hasBall && gr.hasAvatar && gr.upm > 0.1f) {
        const uint32_t ballMgr = Memory::Read32(0x806F5B80u);
        const uint32_t ball = Memory::Contains(ballMgr + 4804u, 4u) ? Memory::Read32(ballMgr + 4804u) : 0u;
        const bool atRest = ball != 0u && Memory::Contains(ball, 0x1C0u) && Memory::Read8(ball + 96u) == 0u;
        const float ax = gr.ballPos.x - gr.avatarPos.x, az = gr.ballPos.z - gr.avatarPos.z;
        const bool atAddress = ax * ax + az * az < 25.0f * 25.0f;
        // Hidden until the game has finished the last shot, so it never invites a stroke that cannot count.
        if (atRest && atAddress && !GolfShotFinishing(gr)) {
            const detail::Vec3 t = GolfTargetLine(gr);
            const float upm = gr.upm;
            // Height: terrain-projected from 0x803EF93C (fallback: ball centre less 0.5 u) + 0.14 u (~2 cm).
            const float fallbackY = gr.ballPos.y - 0.50f;
            constexpr float kBehindM = 0.30f, kAheadM = 3.00f, kDashM = 0.12f, kGapM = 0.08f;
            const float yaw = GolfActiveYaw(gr);
            const float cr = std::cos(yaw), sr = std::sin(yaw);
            const detail::Vec3& eye = gr.lastEyePos;
            const auto toSeat = [&](float wx, float wy, float wz, float* out) {
                const float dx = wx - eye.x, dy = wy - eye.y, dz = wz - eye.z;
                out[0] = (cr * dx - sr * dz) / upm;  // right = (cos, 0, -sin)
                out[1] = dy / upm;
                out[2] = (sr * dx + cr * dz) / upm;  // back = (sin, 0, cos)
            };
            float pts[64 * 6];
            uint32_t n = 0u;
            const auto emitDash = [&](float sa, float sb) {
                if (n >= 64u || sb - sa <= 0.02f) {
                    return;
                }
                const float y0 = GolfGroundYLocked(gr, sa, 0.0f, fallbackY) + 0.14f;
                const float y1 = GolfGroundYLocked(gr, sb, 0.0f, fallbackY) + 0.14f;
                toSeat(gr.ballPos.x + t.x * sa * upm, y0, gr.ballPos.z + t.z * sa * upm, &pts[n * 6u]);
                toSeat(gr.ballPos.x + t.x * sb * upm, y1, gr.ballPos.z + t.z * sb * upm, &pts[n * 6u + 3u]);
                ++n;
            };
            // Leave a clean gap over the shot meter ([0.10, 0.654/0.696] m) so the aim line never z-fights with it.
            const float gapStart = 0.06f;
            const float gapEnd = 0.74f;
            for (float s = -kBehindM; s < kAheadM && n < 64u; s += kDashM + kGapM) {
                const float a = s;
                const float b = std::min(s + kDashM, kAheadM);
                if (b <= gapStart || a >= gapEnd) {
                    emitDash(a, b);
                } else {
                    if (a < gapStart) {
                        emitDash(a, gapStart);
                    }
                    if (b > gapEnd) {
                        emitDash(gapEnd, b);
                    }
                }
            }
            // Pale, so it reads as a faint guide on the grass, draped directly onto the 3D terrain.
            float cols[64 * 3];
            for (uint32_t i = 0; i < n; ++i) {
                cols[i * 3u + 0u] = 0.80f;
                cols[i * 3u + 1u] = 0.85f;
                cols[i * 3u + 2u] = 0.78f;
            }
            aurora_set_stereo_guide_ribbons(0u, pts, cols, n, 0.006f, 0u);
            shown = true;
            // TEMP glf-aim: the aim's heading whenever it turns by > 0.5 deg at address (cap 80 lines), to
            // confirm how the game's aim moves the golfer (orbit about the ball, or a turn in place).
            static float s_lastHeading = 1000.0f;
            static uint32_t s_aimLogs = 0u;
            const float heading = std::atan2(t.x, -t.z) * 57.2958f;
            if (std::fabs(heading - s_lastHeading) > 0.5f && s_aimLogs < 80u) {
                ++s_aimLogs;
                s_lastHeading = heading;
                std::fprintf(stderr,
                             "[wsr-vr] glf-aim heading=%.1f deg t=(%.3f,%.3f) golfer=(%.2f,%.2f,%.2f) ball=(%.2f,%.2f,%.2f) dist=%.2f stance=(%.2f,%.2f)\n",
                             heading, t.x, t.z, gr.avatarPos.x, gr.avatarPos.y, gr.avatarPos.z, gr.ballPos.x,
                             gr.ballPos.y, gr.ballPos.z, std::sqrt(ax * ax + az * az), gr.stancePos.x, gr.stancePos.z);
            }
        }
    }
    if (!shown && s_wasShown) {
        aurora_set_stereo_guide_ribbons(0u, nullptr, nullptr, 0u, 0.0f, 0u);
    }
    if (shown != s_wasShown) {
        std::fprintf(stderr, "[wsr-vr] golf aim line %s\n", shown ? "shown" : "hidden");
    }
    s_wasShown = shown;
}

// Golf VR power meter (user, 2026-12-15: first "a vr-native way of doing a shot power meter", then "make
// the bar look more like original WSR's ... the design from Wii Sports Club where it's in front of the
// ball"). The game's own bar is a yellow-framed gauge with dots and a diamond (textures WS2_glf_bar,
// WS2_glf_bar_dot, WS2_glf_bar_diamond in Common/GlfScene/common.carc G3D/WS2_glf_bar.brres), hidden on the
// HUD by WsrVRSuppressGolfHudBarTexture. This draws that gauge flat on the ground in front of the ball,
// along the target line, with the cockpit gloves (aurora_set_stereo_guide_ribbons, depth-tested):
//   channel 1: yellow frame, kBarLenM long from kBarStartM ahead of the ball centre, kBarHalfW wide;
//   channel 2: the fill from the ball end toward the target;
//   channel 3: white dots and the swing's peak tick;
//   channel 4: the diamond just past the far end (full power).
// Clubs: the fill is the shot power the current head speed would give (GolfBallSpeed / the club's full
// launch), teal -> green -> yellow up to full, red past it (overspeed, GolfOverspeed), grey
// while below the club's minimum (kGolfMinSpeedMps); dots at 1/4, 1/2, 3/4. Putter: the fill is the flat
// roll over 35 yd, (GolfPuttEffectiveMps / kPuttMaxMps)^2, capped at full; dots at quarter distances too.
// After a contact it holds that shot's power at the ball it was hit from until the stance re-locks at the next
// lie (or kMeterHoldS after the ball comes back to rest at the spot it was hit from).
// Shown at address (as the aim line) and during the hold.
void GolfPublishMeterLocked(bool immersive) noexcept {
    auto& gr = g_golf;
    static bool s_wasShown = false;
    static float s_fill = 0.0f;
    static auto s_last = std::chrono::steady_clock::time_point{};
    static auto s_loggedHit = std::chrono::steady_clock::time_point{};
    constexpr float kBarStartM = 0.10f, kBarLenM = 0.55f, kBarHalfW = 0.035f;
    constexpr float kFrameHalf = 0.004f, kFillHalf = 0.027f, kDotHalf = 0.007f, kDiamondHalf = 0.014f;
    constexpr float kMeterHoldS = 3.0f;
    constexpr float kFillMax = 1.08f;  // display cap past full (an overspeed reads 1.06)
    constexpr float kMeterDistExp = kGolfCarryExp;  // carry ~ power^1.9 (see asDistance)
    const auto now = std::chrono::steady_clock::now();
    const float dt = s_last == std::chrono::steady_clock::time_point{}
                         ? 0.0f
                         : std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
    s_last = now;
    const float upm = gr.upm;
    // Clubs: the swing power from the backswing (live: the current window; held: the shot's) and head speed;
    // an overspeed reads past full (red).
    const float liveBackswing = GolfBackswingPeakLocked(gr, now);
    // Rough / bunker: the game's max power on the lie (GolfLieMaxPower) is where the shrunk bar ends; past it
    // is an overspeed (GolfOverspeedThreshold; the held shot keeps its own lie's value).
    float lieMax = 1.0f;  // gauge fraction (distance)
    float liePow = 1.0f;  // the same cap in power (GolfLiePowerCap)
    const auto powerOfB = [&](float mps, int club, float backswing) {
        if (club >= 0 && club <= 6) {
            return GolfOverspeed(mps, GolfOverspeedThreshold(liePow, backswing)) >= 0.0f
                       ? 1.06f
                       : GolfLieGracePower(GolfSwingPower(mps, backswing), liePow);
        }
        // Putter: the same bent, capped speed the launch uses (GolfBallSpeed -> GolfPuttEffectiveMps). Run
        // base_1797908355 (user: "the meter is off too"): the raw head speed was shown, so a 14.3 m/s stroke read
        // 1.66 (the launch caps at 1.00) and a 6.2 m/s stroke read 0.52 where the launch used 0.45.
        return GolfPuttEffectiveMps(mps) / kPuttMaxMps;
    };
    const auto powerOf = [&](float mps, int club) { return powerOfB(mps, club, liveBackswing); };
    bool shown = false;
    if (immersive && g_policy.camera_mode == CameraMode::FirstPerson && gr.hasRigPose && gr.hasStance &&
        gr.hasBall && gr.hasAvatar && upm > 0.1f) {
        const uint32_t ballMgr = Memory::Read32(0x806F5B80u);
        const uint32_t ball = Memory::Contains(ballMgr + 4804u, 4u) ? Memory::Read32(ballMgr + 4804u) : 0u;
        const bool atRest = ball != 0u && Memory::Contains(ball, 0x1C0u) && Memory::Read8(ball + 96u) == 0u;
        // Hold the hit until the next shot (user, 2026-12-18: "keep the shot meter on the ground until you
        // move to the next shot, do not remove it immediately after you hit"): the stance re-lock at the
        // next lie clears meterHitAt. A ball that came back to rest where it was hit from (a miss or a tiny
        // roll, < 1 u) lets the live meter return after kMeterHoldS, since no re-lock follows.
        const bool hitLatched = gr.meterHitAt != std::chrono::steady_clock::time_point{};
        const float hdx = gr.ballPos.x - gr.meterHitBall.x, hdz = gr.ballPos.z - gr.meterHitBall.z;
        const bool backAtHitSpot = atRest && hdx * hdx + hdz * hdz < 1.0f;
        const bool holding = hitLatched && (!backAtHitSpot || std::chrono::duration<float>(now - gr.meterHitAt).count() < kMeterHoldS);
        const float ax = gr.ballPos.x - gr.avatarPos.x, az = gr.ballPos.z - gr.avatarPos.z;
        const bool atAddress = ax * ax + az * az < 25.0f * 25.0f;
        if (holding || (atRest && atAddress && !GolfShotFinishing(gr))) {
            const detail::Vec3 c = holding ? gr.meterHitBall : gr.ballPos;
            const detail::Vec3 t = holding ? gr.meterHitTarget : GolfTargetLine(gr);
            const int club = holding ? gr.meterHitClub : gr.clubLenIndex;
            const bool putter = club < 0 || club > 6;
            lieMax = putter ? 1.0f : (holding ? gr.meterHitLieMax : GolfLieMaxPower(club));
            liePow = lieMax < 1.0f ? std::pow(lieMax, 1.0f / kGolfCarryExp) : 1.0f;
            // Power to show: the held shot, or the live swing (falls back at 2 power units / s so a
            // swing's top reads before it drops; stale speed after 100 ms counts as 0).
            const bool liveFresh = gr.meterLiveAt != std::chrono::steady_clock::time_point{} &&
                                   now - gr.meterLiveAt < std::chrono::milliseconds(100);
            const float liveMps = liveFresh ? gr.meterLiveMps : 0.0f;
            if (!holding && now - gr.meterPeakAt > std::chrono::milliseconds(1500)) {
                gr.meterPeakMps = std::max(liveMps, gr.meterPeakMps - 20.0f * dt);
            }
            // Practice-swing overspeed sound (user, 2026-12-21: "make it where the overspeed sound is played even
            // on practice swings"). A live swing past the overspeed point arms a timer; if no club-face contact
            // latches the meter within 250 ms (a real shot plays the sound from the launch, GolfLaunch...), the
            // same SE_GLF_TR_SwingOver is queued (GolfOverspeedSoundApply). Re-armed once the live power drops
            // back under full for 0.5 s, so one swing plays it once.
            {
                static auto s_overAt = std::chrono::steady_clock::time_point{};
                static auto s_underAt = std::chrono::steady_clock::time_point{};
                static bool s_played = false;
                const bool clubOver = !putter && !holding && powerOf(liveMps, club) > 1.0f;
                if (hitLatched) {
                    s_overAt = {};
                    s_played = true;  // this swing was a shot
                } else if (clubOver) {
                    s_underAt = {};
                    if (!s_played && s_overAt == std::chrono::steady_clock::time_point{}) {
                        s_overAt = now;
                    }
                } else if (s_underAt == std::chrono::steady_clock::time_point{}) {
                    s_underAt = now;
                } else if (now - s_underAt > std::chrono::milliseconds(500)) {
                    s_played = false;
                }
                if (!hitLatched && !s_played && s_overAt != std::chrono::steady_clock::time_point{} &&
                    now - s_overAt > std::chrono::milliseconds(250)) {
                    s_overAt = {};
                    s_played = true;
                    gr.overspeedSoundPending = true;
                    std::fprintf(stderr, "[wsr-vr] golf practice swing overspeed: club %d head %.1f m/s -> sound\n", club,
                                 liveMps);
                }
            }
            float fill;
            if (holding) {
                fill = powerOfB(gr.meterHitMps, club, gr.meterHitBackswing);
                s_fill = 0.0f;
            } else {
                // Hold a practice swing's top (user, 2026-12-21: "Pause the shot meter after a practice swing for a
                // short bit of time so that you can look at it"): the fill stays at its highest for 2 s after the
                // last rise, then falls at 2 power units / s as before.
                static auto s_fillTopAt = std::chrono::steady_clock::time_point{};
                static float s_topMps = 0.0f;
                static bool s_topLogged = true;
                const float livePow = powerOf(liveMps, club);
                if (livePow >= s_fill) {
                    s_fill = livePow;
                    s_fillTopAt = now;
                    s_topMps = liveMps;
                    s_topLogged = livePow < 0.10f;
                } else if (!s_topLogged && now - s_fillTopAt > std::chrono::milliseconds(1000)) {
                    s_topLogged = true;
                    std::fprintf(stderr, "[wsr-vr] golf practice swing top: club %d head %.1f m/s backswing %.2f power %.2f\n", club,
                                 s_topMps, liveBackswing, s_fill);
                } else if (now - s_fillTopAt > std::chrono::milliseconds(2000)) {
                    s_fill = std::max(livePow, s_fill - 2.0f * dt);
                }
                fill = s_fill;
            }
            const float minMps = club >= 0 ? kGolfMinSpeedMps[club] : kGolfMinShotSpeedMps;
            const bool tooSoft = !holding && fill < powerOf(minMps, club);  // compared before asDistance
            // The bar reads distance, linear like the game's gauge and its map dots (user, 2026-12-21: "Make the
            // shot meter look linear ... the spots on the shot meter don't line up with what the vanilla game
            // shows on the map"): the power p is a launch-speed fraction and carry grows about as p^1.9
            // (runs base_1797904264 and earlier: SW carries 18 / 45 / 79 / 190 / 499 u at |v| 0.26 / 0.35 /
            // 0.44 / 0.67 / 1.30; woods ~p^2.2), so the fill is p^kMeterDistExp and the dots at 1/4, 1/2, 3/4
            // are quarter distances. The putter rolls ~v^2. Past full (overspeed) is left as is.
            const auto asDistance = [&](float p) {
                return p > 1.0f ? p : std::pow(std::clamp(p, 0.0f, 1.0f), putter ? 2.0f : kMeterDistExp);
            };
            fill = asDistance(fill);
            const float peak = holding ? 0.0f : asDistance(powerOf(gr.meterPeakMps, club));
            const float shownFill = std::clamp(fill, 0.0f, kFillMax);
            const detail::Vec3 right{-t.z, 0.0f, t.x};
            const float y0 = c.y - 0.50f;  // fallback terrain height if groundCache not yet populated
            const float yaw = GolfActiveYaw(gr);
            const float cr = std::cos(yaw), sr = std::sin(yaw);
            const detail::Vec3& eye = gr.lastEyePos;
            // Ground point s metres ahead of the ball along the target line, lat metres to its right,
            // dy world units above the terrain-draped base (layers: fill 0.00, frame/diamond 0.03, dots 0.06), into the seat frame.
            const auto at = [&](float s, float lat, float dy, float* out) {
                const float wx = c.x + (t.x * s + right.x * lat) * upm, wz = c.z + (t.z * s + right.z * lat) * upm;
                const float wy = GolfGroundYLocked(gr, s, lat, y0) + 0.14f + dy;
                const float dx = wx - eye.x, ddy = wy - eye.y, dz = wz - eye.z;
                out[0] = (cr * dx - sr * dz) / upm;
                out[1] = ddy / upm;
                out[2] = (sr * dx + cr * dz) / upm;
            };
            const auto lerp3 = [](const float* a, const float* b, float k, float* out) {
                for (int i = 0; i < 3; ++i) {
                    out[i] = a[i] + (b[i] - a[i]) * k;
                }
            };
            static const float kTeal[3] = {0.20f, 0.75f, 0.95f}, kGreen[3] = {0.35f, 0.95f, 0.35f},
                               kYellow[3] = {1.00f, 0.85f, 0.20f}, kRed[3] = {1.00f, 0.28f, 0.18f},
                               kGrey[3] = {0.55f, 0.57f, 0.60f}, kWhite[3] = {0.96f, 0.96f, 0.92f},
                               kFrame[3] = {1.00f, 0.84f, 0.10f}, kFrameHot[3] = {1.00f, 0.97f, 0.65f},
                               kPutt[3] = {0.45f, 0.85f, 0.95f}, kPeak[3] = {1.00f, 1.00f, 0.70f};
            const float s0 = kBarStartM, s1 = kBarStartM + kBarLenM;
            const float fullAt = lieMax;  // full power, or the lie's cap (a gauge fraction, like the fill)
            const bool reachedFull = fill >= fullAt - 1e-4f;
            // Channel 1: frame (long sides subdivided so it drapes over curved ground; corners closed). On a
            // capped lie (rough / bunker) the yellow frame is shrunk to the cap and closed there, and the rest
            // of the bar is drawn grey, like the vanilla gauge (user photo, run base_1797911541).
            const bool capped = !putter && lieMax < 1.0f;
            const float sCap = capped ? s0 + fullAt * kBarLenM : s1;
            static const float kGreyFrame[3] = {0.50f, 0.52f, 0.55f}, kGreyArea[3] = {0.30f, 0.31f, 0.33f};
            {
                constexpr int kFrameSegs = 12;
                constexpr uint32_t kTotalSegs = kFrameSegs * 2 + 3;
                float pts[kTotalSegs * 6];
                float cols[kTotalSegs * 3];
                const float wl = kBarHalfW;
                const float f0 = s0 - kFrameHalf, f1 = s1 + kFrameHalf;
                uint32_t n = 0u;
                const auto run = [&](float a, float b, int segs, const float* col) {
                    for (int i = 0; i < segs; ++i) {
                        const float sa = a + (b - a) * (static_cast<float>(i) / segs);
                        const float sb = a + (b - a) * (static_cast<float>(i + 1) / segs);
                        for (float side : {-wl, wl}) {
                            at(sa, side, 0.03f, &pts[n * 6u]);
                            at(sb, side, 0.03f, &pts[n * 6u + 3u]);
                            std::copy(col, col + 3, &cols[n * 3u]);
                            ++n;
                        }
                    }
                };
                const auto bar = [&](float sAt, const float* col) {
                    at(sAt, -wl - kFrameHalf, 0.03f, &pts[n * 6u]);
                    at(sAt, wl + kFrameHalf, 0.03f, &pts[n * 6u + 3u]);
                    std::copy(col, col + 3, &cols[n * 3u]);
                    ++n;
                };
                if (capped) {
                    const int segsIn = std::clamp(static_cast<int>(std::lround(kFrameSegs * fullAt)), 1, kFrameSegs - 1);
                    run(f0, sCap, segsIn, kFrame);
                    run(sCap, f1, kFrameSegs - segsIn, kGreyFrame);
                    bar(s1, kGreyFrame);
                    bar(s0, kFrame);
                    bar(sCap, kFrame);
                } else {
                    run(f0, f1, kFrameSegs, kFrame);
                    bar(s0, kFrame);
                    bar(s1, kFrame);
                }
                aurora_set_stereo_guide_ribbons(1u, pts, cols, n, kFrameHalf, 0u);
            }
            // Channel 2: fill, in up to 24 pieces each coloured by the power at its middle.
            {
                constexpr int kPieces = 24;
                float pts[(kPieces + 1) * 6];
                float cols[(kPieces + 1) * 3];
                uint32_t n = 0u;
                const float step = kFillMax / kPieces;
                for (int i = 0; i < kPieces; ++i) {
                    const float p0 = i * step;
                    if (p0 >= shownFill) {
                        break;
                    }
                    const float p1 = std::min(shownFill, p0 + step);
                    at(s0 + p0 * kBarLenM, 0.0f, 0.00f, &pts[n * 6u]);
                    at(s0 + p1 * kBarLenM, 0.0f, 0.00f, &pts[n * 6u + 3u]);
                    const float pMid = 0.5f * (p0 + p1);
                    float* col = &cols[n * 3u];
                    if (tooSoft) {
                        std::copy(kGrey, kGrey + 3, col);
                    } else if (putter) {
                        std::copy(kPutt, kPutt + 3, col);
                    } else if (fill > 1.0f || pMid > 1.0f) {  // overspeed: the whole bar red (user, 2026-12-21)
                        std::copy(kRed, kRed + 3, col);
                    } else {
                        const float pr = pMid / fullAt;  // colours run to yellow at the (lie's) full power
                        if (pr < 0.6f) {
                            lerp3(kTeal, kGreen, pr / 0.6f, col);
                        } else {
                            lerp3(kGreen, kYellow, std::min(1.0f, (pr - 0.6f) / 0.4f), col);
                        }
                    }
                    ++n;
                }
                if (capped && shownFill < 1.0f) {  // the greyed-out part of the bar past the lie's cap
                    at(s0 + std::max(fullAt, shownFill) * kBarLenM, 0.0f, 0.00f, &pts[n * 6u]);
                    at(s1, 0.0f, 0.00f, &pts[n * 6u + 3u]);
                    std::copy(kGreyArea, kGreyArea + 3, &cols[n * 3u]);
                    ++n;
                }
                if (n > 0u) {
                    aurora_set_stereo_guide_ribbons(2u, pts, cols, n, kFillHalf, 0u);
                } else {
                    aurora_set_stereo_guide_ribbons(2u, nullptr, nullptr, 0u, 0.0f, 0u);
                }
            }
            // Channel 3: dots on the centre line, and the swing's peak as a tick across the bar.
            {
                float marks[4];
                int nm = 0;
                // Quarter distances for every club (user, run base_1797995006: the putt meter "doesnt have the new
                // design with evenly spaced dots"; it had dots at 5, 10, 20 and 30 of 35 yd and no diamond).
                marks[nm++] = 0.25f;
                marks[nm++] = 0.50f;
                marks[nm++] = 0.75f;
                float pts[6 * 6];
                float cols[6 * 3];
                uint32_t n = 0u;
                for (int i = 0; i < nm; ++i) {
                    const float s = s0 + marks[i] * kBarLenM;
                    at(s - kDotHalf, 0.0f, 0.06f, &pts[n * 6u]);
                    at(s + kDotHalf, 0.0f, 0.06f, &pts[n * 6u + 3u]);
                    std::copy(kWhite, kWhite + 3, &cols[n * 3u]);
                    ++n;
                }
                if (peak > 0.03f) {
                    const float s = s0 + std::min(peak, kFillMax) * kBarLenM;
                    at(s, -kBarHalfW + 0.006f, 0.06f, &pts[n * 6u]);
                    at(s, kBarHalfW - 0.006f, 0.06f, &pts[n * 6u + 3u]);
                    std::copy(kPeak, kPeak + 3, &cols[n * 3u]);
                    ++n;
                }
                aurora_set_stereo_guide_ribbons(3u, pts, cols, n, kDotHalf, 0u);
            }
            // Channel 4: the diamond (a square turned 45 deg) just past the far end: full power. It
            // lights up once the fill reaches it.
            if (!capped) {  // a capped lie shows the shrunk frame instead (channel 1)
                const float sc = s1 + kFrameHalf + 2.0f * kDiamondHalf;  // near tip on the frame end
                const float k = kDiamondHalf;  // half the square's side
                float pts[6];
                at(sc - k, -k, 0.03f, &pts[0]);  // along the diagonal (target + right) / sqrt2
                at(sc + k, k, 0.03f, &pts[3]);
                const float* col = reachedFull ? kFrameHot : kFrame;
                aurora_set_stereo_guide_ribbons(4u, pts, col, 1u, k * 1.41421f, 0u);
            } else {
                aurora_set_stereo_guide_ribbons(4u, nullptr, nullptr, 0u, 0.0f, 0u);
            }
            shown = true;
            if (holding && s_loggedHit != gr.meterHitAt && now - gr.meterHitAt > std::chrono::milliseconds(80)) {
                s_loggedHit = gr.meterHitAt;
                std::fprintf(stderr, "[wsr-vr] golf meter hit: head %.1f m/s club %d -> fill %.2f (%s)\n", gr.meterHitMps,
                             club, fill, putter ? "putter: 1.00 = 35 yd flat roll" : "full = 1.00");
            }
        }
    }
    if (!shown && s_wasShown) {
        for (uint32_t ch = 1u; ch <= 4u; ++ch) {
            aurora_set_stereo_guide_ribbons(ch, nullptr, nullptr, 0u, 0.0f, 0u);
        }
        s_fill = 0.0f;
    }
    if (shown != s_wasShown) {
        std::fprintf(stderr, "[wsr-vr] golf power meter %s\n", shown ? "shown" : "hidden");
    }
    s_wasShown = shown;
}

// Golf ball trail (user 2026-12-15: "Add trails to the ball ONLY WHEN IN AIR as it is impossible to follow
// with eyes"): the positions GolfTrailSampleLocked kept while the ball is airborne, drawn as thin tubes
// (guide channel 5, AURORA_GUIDE_TUBE: radius 1.5 mrad x distance, so it reads at any range), white at
// the ball fading to sky blue at the tail. When the airborne phase ends the trail shrinks from its tail
// and is gone kTrailFadeS later. First person in immersive Golf only.
void GolfPublishTrailLocked(bool immersive) noexcept {
    auto& gr = g_golf;
    static bool s_wasShown = false;
    constexpr float kTrailFadeS = 0.6f;
    constexpr float kTrailRadiusRad = 0.0025f;  // was 0.0015: thinner tubes shimmered far away
    bool shown = false;
    if (immersive && g_policy.camera_mode == CameraMode::FirstPerson && gr.hasRigPose && gr.hasStance &&
        gr.upm > 0.1f && gr.trailCount >= 2u) {
        const auto now = std::chrono::steady_clock::now();
        uint32_t first = 0u;
        float firstFrac = 0.0f;  // the tail end moves along its segment, not from point to point
        if (!gr.trailLive) {
            const float k = std::chrono::duration<float>(now - gr.trailEndAt).count() / kTrailFadeS;
            const float at = std::clamp(k, 0.0f, 1.0f) * static_cast<float>(gr.trailCount);
            first = static_cast<uint32_t>(at);
            firstFrac = at - static_cast<float>(first);
        }
        if (first + 2u <= gr.trailCount) {
            const float upm = gr.upm;
            const float yaw = GolfActiveYaw(gr);
            const float cr = std::cos(yaw), sr = std::sin(yaw);
            const detail::Vec3& eye = gr.lastEyePos;
            const auto toSeat = [&](const detail::Vec3& w, float* out) {
                const float dx = w.x - eye.x, dy = w.y - eye.y, dz = w.z - eye.z;
                out[0] = (cr * dx - sr * dz) / upm;
                out[1] = dy / upm;
                out[2] = (sr * dx + cr * dz) / upm;
            };
            static const float kHead[3] = {1.00f, 1.00f, 1.00f}, kTail[3] = {0.35f, 0.60f, 0.95f};
            float pts[GolfRig::kTrailMax * 6];
            float cols[GolfRig::kTrailMax * 3];
            uint32_t n = 0u;
            const uint32_t segs = gr.trailCount - 1u - first;
            for (uint32_t i = first; i + 1u < gr.trailCount; ++i) {
                detail::Vec3 from = gr.trail[i];
                if (i == first) {
                    const detail::Vec3& to = gr.trail[i + 1u];
                    from = {from.x + (to.x - from.x) * firstFrac, from.y + (to.y - from.y) * firstFrac,
                            from.z + (to.z - from.z) * firstFrac};
                }
                toSeat(from, &pts[n * 6u]);
                toSeat(gr.trail[i + 1u], &pts[n * 6u + 3u]);
                const float k = segs > 1u ? static_cast<float>(n) / static_cast<float>(segs - 1u) : 1.0f;  // 0 tail, 1 head
                for (int j = 0; j < 3; ++j) {
                    cols[n * 3u + j] = kTail[j] + (kHead[j] - kTail[j]) * k;
                }
                ++n;
            }
            aurora_set_stereo_guide_ribbons(5u, pts, cols, n, kTrailRadiusRad,
                                            AURORA_GUIDE_TUBE | AURORA_GUIDE_ON_TOP | AURORA_GUIDE_SMOOTH);
            shown = true;
        }
    }
    if (!shown && s_wasShown) {
        aurora_set_stereo_guide_ribbons(5u, nullptr, nullptr, 0u, 0.0f, 0u);
    }
    s_wasShown = shown;
}

// Golf (scene 14): record the golfer avatar and ball world positions, and hide the golfer's own
// body (avatar root WS2_ava* and its hand WS2_ava_hand*) while the first-person stance is shown.
// Hiding uses the same ScnObj draw-disable bits (+0xCC, bits 5|6) as the Swordplay P1 body.
void GolfObservePosture(uint32_t scnMdlAddr, uint32_t resMdl) noexcept {
    char name[40];
    ReadResMdlName(resMdl, name, sizeof(name));
    const bool isAvatarRoot = std::strncmp(name, "WS2_ava", 7) == 0 && name[7] != '_' && name[7] != '\0';
    const bool isAvatarPart = std::strncmp(name, "WS2_ava_hand", 12) == 0;
    const bool isBall = std::strcmp(name, "glf_ball1") == 0;
    const bool isClub = std::strncmp(name, "WS2_glf_club_", 13) == 0;
    if (isClub) {
        GolfObserveClub(scnMdlAddr, name);
        return;
    }
    if (!isAvatarRoot && !isAvatarPart && !isBall) {
        return;
    }
    if (!Memory::Contains(scnMdlAddr + 0x3Cu, 0x94u)) {
        return;
    }
    float m[12];
    for (uint32_t i = 0; i < 12u; ++i) {
        m[i] = Memory::ReadFloat32(scnMdlAddr + 0x3Cu + i * 4u);
    }
    const detail::Vec3 pos{m[3], m[7], m[11]};
    if (!detail::IsFiniteFloat(&pos.x) || !detail::IsFiniteFloat(&pos.y) || !detail::IsFiniteFloat(&pos.z) ||
        (pos.x * pos.x + pos.y * pos.y + pos.z * pos.z) < 1.0e-4f) {
        return;  // not posed yet (identity / zero world)
    }

    bool hide = false;
    bool unhide = false;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (isBall) {
            GolfLaunchWatchLocked(pos);
            g_golf.ballPos = pos;
            g_golf.ballFrame = g_policy.guest_frame_counter;
            g_golf.hasBall = true;
            // TEMP (Golf jitter): the ball's ScnObj VIEW matrix (+0x6C, from the game's last CalcView)
            // against last_scene_view x WORLD. A difference while the camera moves means the anchor
            // pairs with a different camera than the draws (cap 120 lines).
            static uint32_t s_viewChk = 0;
            if (s_viewChk < 120u && g_policy.last_scene_view_valid && Memory::Contains(scnMdlAddr + 0x6Cu, 0x30u)) {
                const Mtx34& v = g_policy.last_scene_view;
                const float px = v[0] * pos.x + v[1] * pos.y + v[2] * pos.z + v[3];
                const float py = v[4] * pos.x + v[5] * pos.y + v[6] * pos.z + v[7];
                const float pz = v[8] * pos.x + v[9] * pos.y + v[10] * pos.z + v[11];
                const float gx = Memory::ReadFloat32(scnMdlAddr + 0x6Cu + 12u);
                const float gy = Memory::ReadFloat32(scnMdlAddr + 0x6Cu + 28u);
                const float gz = Memory::ReadFloat32(scnMdlAddr + 0x6Cu + 44u);
                const float d = std::sqrt((px - gx) * (px - gx) + (py - gy) * (py - gy) + (pz - gz) * (pz - gz));
                static float s_lastD = -1.0f;
                if (d > 0.02f || (s_lastD > 0.02f && d <= 0.02f) || (g_policy.guest_frame_counter % 600u) == 0u) {
                    ++s_viewChk;
                    std::fprintf(stderr, "[wsr-vr] glf-viewchk f=%llu diff=%.3fu ours=(%.2f,%.2f,%.2f) game=(%.2f,%.2f,%.2f)\n",
                                 static_cast<unsigned long long>(g_policy.guest_frame_counter), d, px, py, pz, gx, gy, gz);
                }
                s_lastD = d;
            }
            return;
        }
        if (isAvatarPart) {
            // TEMP (Golf M5a): each glove instance and its world pose, every 3 s (cap 40 lines).
            static uint32_t s_handLines = 0;
            static uint32_t s_seen[4]{};
            static uint64_t s_lastLog[4]{};
            int slot = -1;
            for (int k = 0; k < 4; ++k) {
                if (s_seen[k] == scnMdlAddr || s_seen[k] == 0u) {
                    s_seen[k] = scnMdlAddr;
                    slot = k;
                    break;
                }
            }
            if (slot >= 0 && s_handLines < 40u && g_policy.guest_frame_counter - s_lastLog[slot] >= 180u) {
                s_lastLog[slot] = g_policy.guest_frame_counter;
                ++s_handLines;
                std::fprintf(stderr, "[wsr-vr] glf-hand slot=%d mdl=0x%08X name=%s world=[%.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f]\n",
                             slot, scnMdlAddr, name, m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10],
                             m[11]);
            }
        }
        if (isAvatarRoot) {
            const float sy = std::sqrt(m[1] * m[1] + m[5] * m[5] + m[9] * m[9]);
            detail::Vec3 fwd{m[2], 0.0f, m[10]};
            if (!g_golf.hasAvatar || g_golf.avatarMdl != scnMdlAddr) {
                std::fprintf(stderr, "[wsr-vr] golf avatar mdl=0x%08X name=%s pos=(%.2f,%.2f,%.2f) scale=%.2f\n",
                             scnMdlAddr, name, pos.x, pos.y, pos.z, sy);
            }
            g_golf.avatarMdl = scnMdlAddr;
            g_golf.avatarPos = pos;
            g_golf.avatarScale = (detail::IsFiniteFloat(&sy) && sy > 0.1f && sy < 10.0f) ? sy : 1.0f;
            if (detail::Normalize(fwd)) {
                g_golf.avatarFwd = fwd;
            }
            g_golf.avatarFrame = g_policy.guest_frame_counter;
            g_golf.hasAvatar = true;
        }
        if (g_policy.camera_mode == CameraMode::FirstPerson &&
            SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace && g_golf.hasRigPose) {
            hide = true;
        } else {
            unhide = true;
        }
    }
    constexpr uint32_t kDisableDrawMask = (1u << 5) | (1u << 6);
    const uint32_t flags = Memory::Read32(scnMdlAddr + 0xCCu);
    const uint32_t want = hide ? (flags | kDisableDrawMask) : (unhide ? (flags & ~kDisableDrawMask) : flags);
    if (want != flags) {
        Memory::Write32(scnMdlAddr + 0xCCu, want);
    }
}

}  // namespace mkw::vr

// Called by GXLoadTexObj (gx_texture.cpp) for every texture the game binds: true when it is one of the
// game's Golf HUD power bar textures and immersive first-person Golf is shown (g_golfHideHudBar); the
// caller then binds the transparent placeholder instead, so the bar draws nothing. The bar's object
// (constructor func_804233BC, vtable 0x806D6D98) loads its four textures in func_80423508 by name from
// G3D/WS2_glf_bar.brres (strings at 0x8067D254..0x8067D29A in main.dol): WS2_glf_bar_dot,
// WS2_glf_bar_diamond, WS2_glf_bar, WS2_glf_arrow. A texture is recognised by its nw4r TEX0 header
// (refs/ogws g3d_restex.h ResTexData: +0x10 toTexData, +0x14 name offset; the name's length is the
// word before it), which in that file sits 0x40 bytes before the image data for all four.
extern "C" bool WsrVRSuppressGolfHudBarTexture(uint32_t dataAddr) noexcept {
    if (!mkw::vr::g_golfHideHudBar.load(std::memory_order_relaxed) || dataAddr < 0x40u) {
        return false;
    }
    const uint32_t hdr = dataAddr - 0x40u;
    if (!Memory::Contains(hdr, 0x40u) || Memory::Read32(hdr) != 0x54455830u /* 'TEX0' */ ||
        Memory::Read32(hdr + 0x10u) != 0x40u) {
        return false;
    }
    const uint32_t nameAddr = hdr + Memory::Read32(hdr + 0x14u);
    if (!Memory::Contains(nameAddr - 4u, 4u + 20u)) {
        return false;
    }
    const uint32_t len = Memory::Read32(nameAddr - 4u);
    if (len < 11u || len > 19u) {
        return false;
    }
    char name[20] = {};
    for (uint32_t i = 0; i < len; ++i) {
        name[i] = static_cast<char>(Memory::Read8(nameAddr + i));
    }
    const bool bar = std::strcmp(name, "WS2_glf_bar") == 0 || std::strcmp(name, "WS2_glf_bar_dot") == 0 ||
                     std::strcmp(name, "WS2_glf_bar_diamond") == 0 || std::strcmp(name, "WS2_glf_arrow") == 0;
    if (bar) {
        static std::atomic<uint32_t> s_logs{0};
        if (s_logs.fetch_add(1u) < 8u) {
            std::fprintf(stderr, "[wsr-vr] golf HUD bar texture hidden: %s data=0x%08X\n", name, dataAddr);
        }
    }
    return bar;
}

// The HUD power bar's whole draw (user 2026-12-15, after the texture hide above: "still a bit of gray
// left on the hud" = the bar's dark see-through inside and its fill strip, drawn untextured).
// func_8041EB2C(r3 = bar object) is the only routine that reads the four bar textures (+236 / +240 / +244
// / +248, passed to the RP draw helpers 0x801A68F4 / 0x801A7A4C / 0x801A8810 / 0x801A89D4); its only
// caller func_80420854 runs it unless func_803FAD94 returns non-zero. While g_golfHideHudBar is set the
// wrapper returns without drawing; otherwise the base translation runs.
extern "C" void WsrGolfHudBarDraw_8041eb2c(CpuContext* ctx) {
    if (mkw::vr::g_golfHideHudBar.load(std::memory_order_relaxed)) {
        static std::atomic<uint32_t> s_logs{0};
        if (s_logs.fetch_add(1u) < 2u) {
            std::fprintf(stderr, "[wsr-vr] golf HUD bar draw skipped (func_8041EB2C bar=0x%08X)\n", ctx->gpr[3]);
        }
        return;
    }
    MKW_GUEST_FUNC(8041EB2C)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8041EB2C, WsrGolfHudBarDraw_8041eb2c, "WsrGolfHudBarDraw_8041eb2c");

// Golf's info layout (LayoutCommon/GlfScene/common.carc → WS2_game_glf.arc blyt/65805_glf_info_layout.brlyt)
// moved onto the wrist panel (user 2026-12-16: wind gauge off the HUD, "Hole 1: Par 4" and the distance
// on the hologram, both always shown, above the map).
// nw4r::lyt::Pane::Draw 0x801976B0 (MAP.txt; r3 = pane, r4 = DrawInfo): returns unless the visible bit
// (+187 bit 0) is set, calls DrawSelf (vtable +24), then each child's Draw (vtable +20) from the child
// list at +20 (node − 4 = child, *(node) = next, until node == pane + 20). The pane's name is char[16]
// at +188 (FindPaneByName 0x80197240 compares r3 + 188); +185 is the global alpha Pane::CalculateMtx
// 0x801973B0 computes and TextBox 0x8019A150 / Picture 0x80199940 / Window 0x8019BA40 DrawSelf read.
// While g_golfHideHudBar is set:
//   N_wind_00 (top-left wind gauge) and N_AButton_00 (A-button prompt) are not drawn.
//   N_holePin_00 is drawn twice, tagged AURORA_WATCH_TAG_LINE1 with T_hole_00 alone (+185 = 255,
//   T_pin_00 = 0), then LINE2 with T_pin_00 alone: the layout's changeText animation only cross-fades
//   them by pane alpha (N_tHole_00 / N_tPin_00), so both lines show at once. Its underline pictures
//   P_holeBg_s_* are hidden for both (visible bit cleared and restored).
//   Every hole-map piece (GolfLytIsMapPiece: N_mapWiPoAd_0x, N_mapWindow_0x, W_mapWiFrame_0x, P_mapWiBg_0x,
//   N_windIcon2D_0x) is tagged AURORA_WATCH_TAG_MAP, in Pane::Draw and in Window / Picture DrawSelf.
// Tagged draws are left out of the eyes and drawn by Aurora into the wrist panel (gfx::render_watch).
namespace {
bool GolfLytPaneName(uint32_t pane, char (&name)[17]) noexcept {
    if (pane == 0u || !Memory::Contains(pane + 188u, 16u)) {
        return false;
    }
    for (uint32_t i = 0; i < 16u; ++i) {
        name[i] = static_cast<char>(Memory::Read8(pane + 188u + i));
    }
    name[16] = '\0';
    return true;
}

// Visits the direct children of a pane (the nw4r::ut::List at +20); f returns false to stop.
template <typename F> void GolfLytForEachChild(uint32_t pane, F&& f) noexcept {
    if (pane == 0u || !Memory::Contains(pane + 20u, 4u)) {
        return;
    }
    const uint32_t sentinel = pane + 20u;
    uint32_t node = Memory::Read32(sentinel);
    for (int guard = 0; node != sentinel && node != 0u && guard < 64; ++guard) {
        if (!Memory::Contains(node, 4u) || !f(node - 4u)) {
            return;
        }
        node = Memory::Read32(node);
    }
}

uint32_t GolfLytChild(uint32_t pane, const char* wanted) noexcept {
    uint32_t found = 0u;
    GolfLytForEachChild(pane, [&](uint32_t child) {
        char name[17];
        if (GolfLytPaneName(child, name) && std::strcmp(name, wanted) == 0) {
            found = child;
            return false;
        }
        return true;
    });
    return found;
}

void GolfEmitDrawTag(uint8_t tag) noexcept {
    // GX_LOAD_AURORA (0x50) + GX_LOAD_AURORA_DRAW_TAG (0x0040) + tag; forwarded in stream order by
    // HleFifoWrite (gx_fifo.cpp).
    GX_HLE_FIFO_Write8(0x50u);
    GX_HLE_FIFO_Write16(0x0040u);
    GX_HLE_FIFO_Write8(tag);
}
} // namespace

namespace {
// Hides the direct children whose names start with one of two prefixes, until it goes out of scope.
struct ScopedGolfLytHide {
    std::array<uint32_t, 8> panes{};
    std::array<uint8_t, 8> flags{};
    uint32_t count = 0;
    ScopedGolfLytHide(uint32_t parent, const char* prefixA, const char* prefixB) noexcept {
        GolfLytForEachChild(parent, [&](uint32_t child) {
            char name[17];
            if (count < panes.size() && GolfLytPaneName(child, name) &&
                (std::strncmp(name, prefixA, std::strlen(prefixA)) == 0 ||
                 std::strncmp(name, prefixB, std::strlen(prefixB)) == 0)) {
                panes[count] = child;
                flags[count] = Memory::Read8(child + 187u);
                Memory::Write8(child + 187u, static_cast<uint8_t>(flags[count] & ~1u));
                ++count;
            }
            return true;
        });
    }
    ~ScopedGolfLytHide() {
        for (uint32_t i = 0; i < count; ++i) {
            Memory::Write8(panes[i] + 187u, flags[i]);
        }
    }
    ScopedGolfLytHide(const ScopedGolfLytHide&) = delete;
    ScopedGolfLytHide& operator=(const ScopedGolfLytHide&) = delete;
};

// The tag the GX stream is in (draws run on the guest thread only). ScopedGolfDrawTag switches to a tag
// and back to the one before it, so a map piece drawn inside an already tagged parent keeps the tag for
// the parent's remaining children.
uint8_t g_golfLytTag = 0u;
struct ScopedGolfDrawTag {
    uint8_t previous;
    explicit ScopedGolfDrawTag(uint8_t tag) noexcept : previous(g_golfLytTag) {
        if (tag != g_golfLytTag) {
            GolfEmitDrawTag(tag);
            g_golfLytTag = tag;
        }
    }
    void Switch(uint8_t tag) noexcept {
        if (tag != g_golfLytTag) {
            GolfEmitDrawTag(tag);
            g_golfLytTag = tag;
        }
    }
    ~ScopedGolfDrawTag() { Switch(previous); }
    ScopedGolfDrawTag(const ScopedGolfDrawTag&) = delete;
    ScopedGolfDrawTag& operator=(const ScopedGolfDrawTag&) = delete;
};

// Every piece of the hole map (65805_glf_info_layout.brlyt): position panes, window panes, background
// pictures, frames and the 2D wind arrow. Run base_1797476557 (user, screenshot: the map's white rounded
// frame stayed in the HUD with N_mapWiPoAd_* tagged), so each piece is matched by its own name too: the
// game looks up N_mapWindow_0x, W_mapWiFrame_0x and P_mapWiBg_0x by name (strings at 0x8067CE9F..0x8067CF7A
// in main.dol) and may draw them apart from their parent.
bool GolfLytIsMapPiece(const char* name) noexcept {
    static constexpr const char* kPieces[] = {"N_mapWiPoAd_00", "N_mapWiPoAd_01", "N_mapWindow_00", "N_mapWindow_01",
                                              "W_mapWiFrame_00", "W_mapWiFrame_01", "P_mapWiBg_00", "P_mapWiBg_01",
                                              "N_windIcon2D_00", "N_windIcon2D_01"};
    for (const char* piece : kPieces) {
        if (std::strcmp(name, piece) == 0) {
            return true;
        }
    }
    return false;
}

// Quest performance (2026-12-18): the hole map is about 470 of Golf's ~1400 draws a frame and only feeds the wrist
// panel (the eyes leave its rect out). The panel keeps its last map image on frames without map draws
// (render_watch draws a section only when it has draws), so on Android the map is drawn every 4th game frame
// (15 Hz). The GX thread (84-87 % busy at the ball, run base_1797639790) was what held the game below 60 fps.
bool GolfMapDrawThrottled() noexcept {
#if defined(__ANDROID__)
    return (mkw::vr::g_policy.guest_frame_counter & 3u) != 0u;
#else
    return false;
#endif
}

// Window::DrawSelf 0x8019BA40 / Picture::DrawSelf 0x80199940 (MAP.txt; r3 = pane, r4 = DrawInfo): a map
// frame or background drawn without its parent's Pane::Draw is tagged MAP here.
void GolfLytDrawSelf(CpuContext* ctx, void (*base)(CpuContext*), const char* kind) noexcept {
    char name[17];
    const uint32_t pane = ctx->gpr[3];
    if (!mkw::vr::g_golfHideHudBar.load(std::memory_order_relaxed) || !GolfLytPaneName(pane, name) ||
        !GolfLytIsMapPiece(name)) {
        base(ctx);
        return;
    }
    static std::atomic<uint32_t> s_logs{0};
    if (s_logs.fetch_add(1u) < 8u) {
        // TEMP: whether the parent's tag was already active (0 = drawn apart from N_mapWiPoAd_*).
        std::fprintf(stderr, "[wsr-vr] golf lyt: %s::DrawSelf %s (0x%08X) tag before=%u\n", kind, name, pane,
                     g_golfLytTag);
    }
    if (GolfMapDrawThrottled()) {
        return;
    }
    ScopedGolfDrawTag tag(static_cast<uint8_t>(AURORA_WATCH_TAG_MAP));
    base(ctx);
}
} // namespace

extern "C" void WsrGolfLytPaneDraw_801976b0(CpuContext* ctx) {
    char name[17];
    const uint32_t pane = ctx->gpr[3];
    // Frisbee Dog: the "Press B to take the Frisbee" banner (65201_diskSetBtn, messages 0xFEB101 / 0xFEB102; its
    // N_btn_00 holds the window, N_remo_00 and N_disk_00), 65205_fldBbtnText, and "B: Take stance"
    // (65212_fld_BtnAdvicet, message 0xFEBC00; its N_TextR_00 holds N_lineR_00 and T_TextR_00).
    if (mkw::vr::WsrVRCurrentSceneId() == 7 && mkw::vr::MkwVRPolicySessionActive() && GolfLytPaneName(pane, name) &&
        (std::strcmp(name, "N_BbtnText_00") == 0 ||
         (std::strcmp(name, "N_btn_00") == 0 && GolfLytChild(pane, "N_disk_00") != 0u) ||
         (std::strcmp(name, "N_TextR_00") == 0 && GolfLytChild(pane, "N_lineR_00") != 0u))) {
        static std::atomic<uint32_t> s_fldLogged{0};
        const uint32_t bit = name[2] == 'T' ? 1u : (name[2] == 'b' ? 2u : 4u);
        if ((s_fldLogged.fetch_or(bit) & bit) == 0u) {
            std::fprintf(stderr, "[wsr-vr] fld lyt: %s (pane 0x%08X) not drawn\n", name, pane);
        }
        return;
    }
    // Showdown (user, 2026-12-24: "remove the focused mii from the hud and add the hearts to your hands or something else
    // physical along with the completion percent"): the focused Mii's name, hearts and line (65021_swf_kumite_enemyName,
    // N_nameText*) are not drawn; the player's hearts (65022_swf_kumite_life) and the completion percent
    // (65020_swf_kumite_enemyNumber) go to the panel over the empty hand, without their backgrounds.
    if (mkw::vr::g_swfShowdown.load(std::memory_order_relaxed) && GolfLytPaneName(pane, name)) {
        static uint32_t s_sdLogged = 0u;
        const auto log = [&](uint32_t bit, const char* what) {
            if ((s_sdLogged & bit) == 0u) {
                s_sdLogged |= bit;
                std::fprintf(stderr, "[wsr-vr] showdown lyt: %s (pane 0x%08X) %s\n", name, pane, what);
            }
        };
        if (std::strncmp(name, "N_nameText", 10) == 0) {
            log(1u, "not drawn");
            return;
        }
        if (std::strcmp(name, "N_Base_00") == 0 && GolfLytChild(pane, "P_BaseR_01") != 0u) {
            return;
        }
        const bool hearts = std::strcmp(name, "N_life_00") == 0 && GolfLytChild(pane, "P_life_Base_00") != 0u;
        const bool percent = std::strcmp(name, "N_number_00") == 0 && GolfLytChild(pane, "T_number_sh_02") != 0u;
        if (hearts || percent) {
            log(hearts ? 2u : 4u, "on the hand panel");
            ScopedGolfLytHide hide(pane, hearts ? "P_Base" : "T_number_sh", hearts ? "P_shadow" : "T_number_sh");
            ScopedGolfDrawTag tag(static_cast<uint8_t>(hearts ? AURORA_WATCH_TAG_LINE1 : AURORA_WATCH_TAG_LINE2));
            MKW_GUEST_FUNC(801976B0)(ctx);
            return;
        }
        MKW_GUEST_FUNC(801976B0)(ctx);
        return;
    }
    if (!mkw::vr::g_golfHideHudBar.load(std::memory_order_relaxed) || !GolfLytPaneName(pane, name)) {
        MKW_GUEST_FUNC(801976B0)(ctx);
        return;
    }
    static std::atomic<uint32_t> s_logs{0};
    // N_wind_00: the top-left wind gauge (the wind is on the wrist map). N_AButton_00: the layout's A-button
    // prompt (P_AButton_00, a 58x58 button icon at the bottom centre); the VR swing needs no A press
    // (holding A teleports to the ball), so it is not drawn either.
    if (std::strcmp(name, "N_wind_00") == 0 || std::strcmp(name, "N_AButton_00") == 0) {
        if (s_logs.fetch_add(1u) < 6u) {
            std::fprintf(stderr, "[wsr-vr] golf lyt: %s (pane 0x%08X) not drawn\n", name, pane);
        }
        return;
    }
    if (GolfLytIsMapPiece(name)) {
        if (GolfMapDrawThrottled()) {
            return;
        }
        ScopedGolfDrawTag tag(static_cast<uint8_t>(AURORA_WATCH_TAG_MAP));
        MKW_GUEST_FUNC(801976B0)(ctx);
        return;
    }
    if (std::strcmp(name, "N_holePin_00") != 0) {
        MKW_GUEST_FUNC(801976B0)(ctx);
        return;
    }
    const uint32_t info = ctx->gpr[4];
    const uint32_t hole = GolfLytChild(GolfLytChild(pane, "N_tHole_00"), "T_hole_00");
    const uint32_t pin = GolfLytChild(GolfLytChild(pane, "N_tPin_00"), "T_pin_00");
    if (s_logs.fetch_add(1u) < 6u) {
        std::fprintf(stderr, "[wsr-vr] golf lyt: N_holePin_00 0x%08X T_hole_00 0x%08X T_pin_00 0x%08X\n", pane, hole,
                     pin);
    }
    if (hole == 0u || pin == 0u) {
        MKW_GUEST_FUNC(801976B0)(ctx);
        return;
    }
    std::array<uint32_t, 4> underline{};
    std::array<uint8_t, 4> underlineFlags{};
    uint32_t underlineCount = 0;
    GolfLytForEachChild(pane, [&](uint32_t child) {
        char childName[17];
        if (underlineCount < underline.size() && GolfLytPaneName(child, childName) &&
            std::strncmp(childName, "P_holeBg_s_", 11) == 0) {
            underline[underlineCount] = child;
            underlineFlags[underlineCount] = Memory::Read8(child + 187u);
            Memory::Write8(child + 187u, static_cast<uint8_t>(underlineFlags[underlineCount] & ~1u));
            ++underlineCount;
        }
        return true;
    });
    const uint8_t holeAlpha = Memory::Read8(hole + 185u);
    const uint8_t pinAlpha = Memory::Read8(pin + 185u);
    {
        ScopedGolfDrawTag tag(static_cast<uint8_t>(AURORA_WATCH_TAG_LINE1));
        Memory::Write8(hole + 185u, 255u);
        Memory::Write8(pin + 185u, 0u);
        MKW_GUEST_FUNC(801976B0)(ctx);
        tag.Switch(static_cast<uint8_t>(AURORA_WATCH_TAG_LINE2));
        Memory::Write8(hole + 185u, 0u);
        Memory::Write8(pin + 185u, 255u);
        ctx->gpr[3] = pane;
        ctx->gpr[4] = info;
        const int32_t sceneId = mkw::vr::WsrVRCurrentSceneId();
        uint32_t shotNum = 0u;
        const char* label = nullptr;
        if (sceneId == 14) {
            const uint32_t pm = Memory::Read32(0x806F5B08u);
            const uint32_t cur = Memory::Contains(pm + 1636u, 4u) ? Memory::Read32(pm + 1636u) : 0u;
            if (cur != 0u && Memory::Contains(cur + 192u, 4u)) {
                shotNum = Memory::Read32(cur + 192u);
                label = "Shot ";
            }
        } else if (sceneId == 15) {
            const uint32_t pmAddr = ctx->gpr[13] - 13712u;
            const uint32_t pm = Memory::Contains(pmAddr, 4u) ? Memory::Read32(pmAddr) : 0u;
            const uint32_t cur = (pm != 0u && Memory::Contains(pm + 1460u, 4u)) ? Memory::Read32(pm + 1460u) : 0u;
            if (cur != 0u && Memory::Contains(cur + 164u, 4u)) {
                shotNum = Memory::Read32(cur + 164u);
                label = "Throw ";
            }
        }
        bool patchedPin = false;
        uint32_t textBuf = 0u;
        uint16_t origLen = 0u;
        std::array<uint16_t, 64> savedChars{};
        if (label != nullptr && shotNum >= 1u && shotNum <= 99u && Memory::Contains(pin + 216u, 4u) &&
            Memory::Contains(pin + 252u, 4u)) {
            textBuf = Memory::Read32(pin + 216u);
            const uint16_t bufBytes = Memory::Read16(pin + 252u);
            origLen = Memory::Read16(pin + 254u);
            const uint16_t maxChars = (bufBytes >= 4u) ? static_cast<uint16_t>(bufBytes / 2u - 1u) : 0u;
            if (textBuf != 0u && maxChars > 0u && origLen < savedChars.size() &&
                Memory::Contains(textBuf, static_cast<uint32_t>(bufBytes))) {
                for (uint16_t i = 0; i <= origLen; ++i) {
                    savedChars[i] = Memory::Read16(textBuf + static_cast<uint32_t>(i) * 2u);
                }
                char prefix[24]{};
                const int prefixLen = std::snprintf(prefix, sizeof(prefix), "%s%u", label, shotNum);
                if (prefixLen > 0) {
                    uint16_t newLen = 0u;
                    for (int i = 0; i < prefixLen && newLen < maxChars; ++i) {
                        Memory::Write16(textBuf + static_cast<uint32_t>(newLen) * 2u,
                                        static_cast<uint16_t>(static_cast<uint8_t>(prefix[i])));
                        ++newLen;
                    }
                    Memory::Write16(textBuf + static_cast<uint32_t>(newLen) * 2u, 0u);
                    Memory::Write16(pin + 254u, newLen);
                    patchedPin = true;
                }
            }
        }
        MKW_GUEST_FUNC(801976B0)(ctx);
        if (patchedPin) {
            for (uint16_t i = 0; i <= origLen; ++i) {
                Memory::Write16(textBuf + static_cast<uint32_t>(i) * 2u, savedChars[i]);
            }
            Memory::Write16(pin + 254u, origLen);
        }
        tag.Switch(static_cast<uint8_t>(AURORA_WATCH_TAG_LINE3));
        ctx->gpr[3] = pane;
        ctx->gpr[4] = info;
        MKW_GUEST_FUNC(801976B0)(ctx);
    }
    Memory::Write8(hole + 185u, holeAlpha);
    Memory::Write8(pin + 185u, pinAlpha);
    for (uint32_t i = 0; i < underlineCount; ++i) {
        Memory::Write8(underline[i] + 187u, underlineFlags[i]);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x801976B0, WsrGolfLytPaneDraw_801976b0, "WsrGolfLytPaneDraw_801976b0");

extern "C" void WsrGolfLytWindowDrawSelf_8019ba40(CpuContext* ctx) {
    GolfLytDrawSelf(ctx, MKW_GUEST_FUNC(8019BA40), "Window");
}
REGISTER_NATIVE_FUNCTION_AS(0x8019BA40, WsrGolfLytWindowDrawSelf_8019ba40, "WsrGolfLytWindowDrawSelf_8019ba40");

extern "C" void WsrGolfLytPictureDrawSelf_80199940(CpuContext* ctx) {
    GolfLytDrawSelf(ctx, MKW_GUEST_FUNC(80199940), "Picture");
}
REGISTER_NATIVE_FUNCTION_AS(0x80199940, WsrGolfLytPictureDrawSelf_80199940, "WsrGolfLytPictureDrawSelf_80199940");

// No shot replays in VR Golf (user 2026-12-16, run base_1797463948: "when a replay is triggered, it does a
// softlock until you leave to menu"). The Golf state container X = *(*(0x806F5B00) + 4) (built by
// func_803F9D84: 19 states at X + 4 + 20k; address state X + 104, vtable 0x806D4F58, calc 0x803F8558) has
// the replay at X + 184 (vtable 0x806D4F18, calc 0x803F7FB8): fade out, reset players and ball
// (0x803FA534 / 0x80410CB4), then at step 3 wait for the recorded swing to reach impact (current player
// +392 == +400) before calling the shot commit 0x803FA4F0 and ball launch 0x80410CAC. Our shots launch the
// ball directly with no game swing, so that never happens and the replay sits at step 3 for good.
// The only two ways in, func_803F81B0 (loc_803F82E4) and func_803F83EC (loc_803F84FC), both go to the
// replay only when func_803FC5C4(current player) returns non-zero, and otherwise to the game's own
// no-replay states (X + 244 / X + 144). func_803FC5C4 has no other caller and writes only its stack
// frame, so in a VR Golf session this wrapper returns 0 without running it; otherwise the base
// translation runs (flat play keeps its replays).
extern "C" void WsrGolfReplayWanted_803fc5c4(CpuContext* ctx) {
    if (mkw::vr::WsrVRCurrentSceneId() == 14 && mkw::vr::MkwVRPolicySessionActive()) {
        static std::atomic<uint32_t> s_logs{0};
        if (s_logs.fetch_add(1u) < 8u) {
            std::fprintf(stderr, "[wsr-vr] golf replay skipped (func_803FC5C4 player=0x%08X -> 0)\n", ctx->gpr[3]);
        }
        ctx->gpr[3] = 0u;
        return;
    }
    MKW_GUEST_FUNC(803FC5C4)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x803FC5C4, WsrGolfReplayWanted_803fc5c4, "WsrGolfReplayWanted_803fc5c4");

// American units in both golf games (user 2026-12-22: "use the American ft instrad of pal meters"). The game keeps its
// region in *(*(r13-0x3480) + 8): 0 Japan, 1 America, 2 Europe, 3 Korea. These six functions hold the American branch
// (near distances x 0.328084 = feet, wind x 2 = mph); the NTSC-U main.dol has the same code. The region reads 1 only
// while they run, and only with the American text, whose unit labels go with it.
// Frisbee Golf: 0x8022C250 store distance, 0x8022C2A0 shown distance, 0x8022C328 wind. Golf: 0x8041E430, 0x8041E480,
// 0x8041E4F8.
bool DvdUsTextActive();
namespace {
template <typename F>
void WsrWithUsUnits(CpuContext* ctx, F&& base) {
    const uint32_t region = DvdUsTextActive() ? Memory::Read32(ctx->gpr[13] - 0x3480u) : 0u;
    if (region == 0u || !Memory::Contains(region, 0xCu)) {
        base(ctx);
        return;
    }
    const uint32_t old = Memory::Read32(region + 8u);
    Memory::Write32(region + 8u, 1u);
    base(ctx);
    Memory::Write32(region + 8u, old);
    static std::atomic<bool> s_logged{false};
    if (!s_logged.exchange(true)) {
        std::fprintf(stderr, "[wsr-vr] golf units: American (region %u)\n", old);
    }
}
}  // namespace
extern "C" void WsrDglSetDistance_8022c250(CpuContext* ctx) { WsrWithUsUnits(ctx, MKW_GUEST_FUNC(8022C250)); }
REGISTER_NATIVE_FUNCTION_AS(0x8022C250, WsrDglSetDistance_8022c250, "WsrDglSetDistance_8022c250");
extern "C" void WsrDglShownDistance_8022c2a0(CpuContext* ctx) { WsrWithUsUnits(ctx, MKW_GUEST_FUNC(8022C2A0)); }
REGISTER_NATIVE_FUNCTION_AS(0x8022C2A0, WsrDglShownDistance_8022c2a0, "WsrDglShownDistance_8022c2a0");
extern "C" void WsrDglWind_8022c328(CpuContext* ctx) { WsrWithUsUnits(ctx, MKW_GUEST_FUNC(8022C328)); }
REGISTER_NATIVE_FUNCTION_AS(0x8022C328, WsrDglWind_8022c328, "WsrDglWind_8022c328");
extern "C" void WsrGolfSetDistance_8041e430(CpuContext* ctx) { WsrWithUsUnits(ctx, MKW_GUEST_FUNC(8041E430)); }
REGISTER_NATIVE_FUNCTION_AS(0x8041E430, WsrGolfSetDistance_8041e430, "WsrGolfSetDistance_8041e430");
extern "C" void WsrGolfShownDistance_8041e480(CpuContext* ctx) { WsrWithUsUnits(ctx, MKW_GUEST_FUNC(8041E480)); }
REGISTER_NATIVE_FUNCTION_AS(0x8041E480, WsrGolfShownDistance_8041e480, "WsrGolfShownDistance_8041e480");
extern "C" void WsrGolfWind_8041e4f8(CpuContext* ctx) { WsrWithUsUnits(ctx, MKW_GUEST_FUNC(8041E4F8)); }
REGISTER_NATIVE_FUNCTION_AS(0x8041E4F8, WsrGolfWind_8041e4f8, "WsrGolfWind_8041e4f8");

// Clubs in a bunker (user, 2026-12-22: "you're limited to the wedge and irons (no woods or putter)"). The game's
// automatic choice (0x804093CC) skips category 0 (woods) and 3 (putter) on lie 3, but its manual change
// 0x80409610 (r3 = clubMgr, r4 = 0 / 1: index +0x2C down / up) refuses only on lies 6, 10 and 11 (0x80409630).
// A change to a wood or the putter in a bunker now takes that same refusal (sounds 0x5D2 / 0x5D1, no change):
// the lie reads as 10 during the call; the refusal path does not use it otherwise. From a club that is itself
// not allowed every change goes through, so the player cannot get stuck.
extern "C" void WsrGolfClubChange_80409610(CpuContext* ctx) {
    const uint32_t mgr = ctx->gpr[3];
    const uint32_t playerMgr = Memory::Read32(0x806F5B08u);
    const uint32_t cur = Memory::Contains(playerMgr + 1636u, 4u) ? Memory::Read32(playerMgr + 1636u) : 0u;
    if (cur != 0u && Memory::Contains(cur, 180u) && Memory::Contains(mgr, 48u) && Memory::Read16(cur + 176u) == 3u) {
        const auto allowed = [mgr](int32_t i) {
            const uint32_t club = i >= 0 && i <= 7 ? Memory::Read32(mgr + 12u + 4u * static_cast<uint32_t>(i)) : 0u;
            if (club == 0u || !Memory::Contains(club, 8u)) {
                return true;  // end of the list: the game refuses it itself
            }
            const uint32_t category = Memory::Read32(club + 4u);
            return category != 0u && category != 3u;
        };
        const int32_t from = static_cast<int32_t>(Memory::Read32(mgr + 44u));
        const int32_t to = ctx->gpr[4] != 0u ? from + 1 : from - 1;
        if (allowed(from) && !allowed(to)) {
            std::fprintf(stderr, "[wsr-vr] golf bunker: club %d -> %d refused (irons and wedge only)\n", from, to);
            Memory::Write16(cur + 176u, 10u);
            MKW_GUEST_FUNC(80409610)(ctx);
            Memory::Write16(cur + 176u, 3u);
            return;
        }
    }
    MKW_GUEST_FUNC(80409610)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80409610, WsrGolfClubChange_80409610, "WsrGolfClubChange_80409610");

// No practice phase in VR Golf (user 2026-12-16: "whenever I start golf, it wants to do practice. We need
// to disable practice"; "you shouldn't auto press button"). func_803FA648(playerMgr, r4) writes the
// practice-on byte playerMgr+2216 = (r4 != 0) || func_803FA690(playerMgr) != 0. Its only caller is
// address step 0 (0x803F85C0), with r4 = (cur+192 == 1 && X+420 == 2). Right after it, func_803F5D24(X)
// sets up practice (X+417 = 1) when +2216 != 0, else takes the game's own no-practice path at loc_803F5E28
// (X+388 = 38, X+417 = 0, X+424 = 0). Step 1 runs the practice handler func_803F49F0 while +2216 != 0 and
// waits via 0x80400ABC(state, +2216), which advances when it is 0 (0x80400A30: cond == 0 -> step + 1).
// Run base_1797471871: step 1 with x417 = 1, pm2216 = 1 for the whole practice. The base runs first
// (func_803FA690's side effects stay), then in a VR Golf session the byte is cleared as the game's own
// clear func_803FA62C does.
extern "C" void WsrGolfPracticeFlag_803fa648(CpuContext* ctx) {
    const uint32_t pm = ctx->gpr[3];
    MKW_GUEST_FUNC(803FA648)(ctx);
    if (mkw::vr::WsrVRCurrentSceneId() == 14 &&
        mkw::vr::MkwVRPolicySessionActive() &&
        Memory::Contains(pm + 2216u, 1u) && Memory::Read8(pm + 2216u) != 0u) {
        Memory::Write8(pm + 2216u, 0u);
        static std::atomic<uint32_t> s_logs{0};
        if (s_logs.fetch_add(1u) < 8u) {
            std::fprintf(stderr, "[wsr-vr] golf practice skipped (playerMgr 0x%08X +2216 1 -> 0)\n", pm);
        }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x803FA648, WsrGolfPracticeFlag_803fa648, "WsrGolfPracticeFlag_803fa648");
