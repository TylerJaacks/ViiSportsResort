// SPDX-License-Identifier: GPL-3.0-or-later
//
// Bowling (scene 9, BwlScene): the ball in the tracked hand and its throw, and the hall's side walls. The hooks that
// call it are in wsr_vr_culling.cpp. Addresses: NOTES.md.

#include "vr/mkw_vr_policy.h"
#include "vr/mkw_vr_culling.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/openxr_driving.h"
#include "vr/openxr_wii_remote.h"
#include "vr/wsr_vr_scene.h"
#include "wsr_vr_bowling.h"
#include "wsr_vr_policy_internal.h"

#include <aurora/aurora.h>
#include <aurora/gfx.h>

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

namespace mkw::vr {

BowlRig g_bowl;

// Set by BowlObservePosture: immersive first-person Bowling with the stance rig posed (the bowler's body
// is hidden). Read lock-free by the hall-model show-all wrapper (wsr_vr_culling.cpp, 0x8024E174).
std::atomic<bool> g_bowlFirstPerson{false};
namespace {
// Our launch is flying but the game has not let go yet: keep B pressed for it (WsrVRBowlHoldB).
std::atomic<bool> g_bowlHoldB{false};
// The hand launched the ball and the game must throw now (WsrVRBowlSwingAfter).
std::atomic<bool> g_bowlForceThrow{false};
// That throw goes backwards (the grip opened in the backswing).
std::atomic<bool> g_bowlForceBack{false};
// The game's swing analyser (0x804E874C): guest frame of its last call and its state (0 waiting for B,
// 1 swinging, 2 thrown, 3 cancelled).
std::atomic<uint64_t> g_bowlSwingFrame{0};
std::atomic<uint32_t> g_bowlSwingState{0};
}  // namespace
// 100-pin game: half the width of its single wide lane, from the game's aiming call (WsrVRBowlAim); 0 in 10-pin.
std::atomic<float> g_bowlWideHalf{0.0f};
// Angle of the game's aiming line in rad (throw controller +0x4DC): its direction is (sin, 0, -cos) (0x804E9D64), so
// positive points to +x and 0 straight down the lane.
std::atomic<float> g_bowlLineAngle{0.0f};

bool WsrVRBowlFirstPersonActive() noexcept {
    return g_wsrSceneId.load(std::memory_order_acquire) == 9 && g_bowlFirstPerson.load(std::memory_order_relaxed);
}

bool WsrVRBowlHoldB() noexcept {
    return WsrVRBowlFirstPersonActive() && g_bowlHoldB.load(std::memory_order_relaxed);
}

// Bowling aiming 0x804EA754 (called every frame of the aiming state 0x804F3DD4 until the throw): r4 = 1 and
// f1 = half the lane width (*(0x807D4768 + 0x14) / 2) in the 100-pin game, r4 = 0 and f1 = -1 in 10-pin.
void WsrVRBowlAim(uint32_t wideLane, double halfWidth) noexcept {
    const float half = wideLane != 0u && halfWidth > 6.0 && halfWidth < 60.0 ? static_cast<float>(halfWidth) : 0.0f;
    if (g_bowlWideHalf.exchange(half, std::memory_order_relaxed) != half) {
        std::fprintf(stderr, "[wsr-vr] bwl-lane %s, half width %.2f u\n", half > 0.0f ? "100-pin" : "10-pin", half);
    }
}

// After 0x804EA754: the line's angle as the player left it. Every frame until the throw.
void WsrVRBowlAimed(uint32_t controller) noexcept {
    if (!Memory::Contains(controller, 0x4F4u)) {
        return;
    }
    const float a = Memory::ReadFloat32(controller + 0x4DCu);
    g_bowlLineAngle.store(std::isfinite(a) ? std::clamp(a, -0.6f, 0.6f) : 0.0f, std::memory_order_relaxed);
}

// How far from x = 0 the player's own bowler and ball can be: neighbour lanes start at 17 u in 10-pin, the 100-pin
// hall has no other lane.
float BowlOwnLaneX(float tenPin) noexcept {
    const float half = g_bowlWideHalf.load(std::memory_order_relaxed);
    return half > 0.0f ? half + 10.0f : tenPin;
}

// Bowling swing analyser 0x804E874C (swing r3, samples r4, count r5, B held r6; only caller: the player's throw
// controller 0x804E9D20). Run base_1797984926: 3 of 5 throws were lost, because with its auto-release flag
// (swing+0xB99C) set the analyser decides the release point itself, and B let go before that point (or within 11
// frames after it) cancels: state 3, swing+0xA138 = 1, the turn goes to its failed phase and restarts.
// In first person the tracked hand decides: the flag is off and B counts as held for the whole swing.
// The game stops all aiming (controller+0x4E8) as soon as the analyser leaves state 0, which it does when B goes down.
// User, 2026-12-22: "if trigger is pressed and then released at the bottom, you cannot readjust the shot". So the
// analyser only sees B once our own launch asks for the throw; until then the player can take the ball, let go and aim.
uint32_t g_bowlStateBefore = 0u;
void WsrVRBowlSwingBefore(uint32_t swing, uint32_t& heldArg) noexcept {
    if (!WsrVRBowlFirstPersonActive() || !Memory::Contains(swing, 0xB9A0u)) {
        return;
    }
    Memory::Write8(swing + 0xB99Cu, 0u);
    const uint32_t state = Memory::Read32(swing + 0x1Cu);
    g_bowlStateBefore = state;
    if (state == 0u) {
        Memory::Write32(swing + 0x68u, 0u);  // B only starts a swing within 120 samples of holding still
        if (!g_bowlForceThrow.load(std::memory_order_acquire)) {
            heldArg = 0u;
        }
    } else if (state == 1u) {
        heldArg = 1u;
    }
}

void WsrVRBowlSwingAfter(uint32_t swing) noexcept {
    if (!WsrVRBowlFirstPersonActive() || !Memory::Contains(swing, 0xB9A0u)) {
        return;
    }
    // One full game tick in state 1 first, so the controller starts its bowler's swing before the throw.
    if (Memory::Read32(swing + 0x1Cu) == 1u && g_bowlStateBefore == 1u && g_bowlForceThrow.exchange(false, std::memory_order_acq_rel)) {
        // The writes of the analyser's own forced release (0x804E9150..0x804E9174), with a fixed forward release
        // angle and full speed: the controller throws backwards below its minimum speed (+0x474) or for angles
        // under -90 degrees, and adds speed later if the analyser's peak still grows. Our launch replaces the
        // velocity when the body is freed.
        constexpr float kReleaseAngle = 3.05f;  // rad; the controller's own default is 3.054 (r2+0x30AC)
        constexpr float kFullSpeed = 14.0f;     // the controller's full scale (r2+0x3080)
        Memory::WriteFloat32(swing + 0x28u, kReleaseAngle);
        Memory::Write8(swing + 0x10u, 1u);
        Memory::Write32(swing + 0x1Cu, 2u);
        Memory::Write32(swing + 0x20u, 0xFFFFFFFFu);
        Memory::WriteFloat32(swing + 0x58u, kFullSpeed);
        Memory::WriteFloat32(swing + 0xA134u, kFullSpeed);
        // Non-zero turns the throw round (0x804EA100..0x804EA168: velocity negated, speed at most 4, controller+0x4EA
        // = 1): the game's own backward throw, with its bystanders' reaction and the turn starting again.
        const bool back = g_bowlForceBack.load(std::memory_order_relaxed);
        Memory::Write8(swing + 0x18u, back ? 1u : 0u);
        Memory::WriteFloat32(swing + 0x3930u, 0.0f);
        Memory::Write8(swing + 0xA138u, 0u);
        std::fprintf(stderr, "[wsr-vr] bwl-throw game told to throw%s\n", back ? " backwards" : "");
    }
    // After the throw the analyser reports the remote's twist: +0x11 makes the controller give the ball a spin and a
    // sideways push (0x804DADC0), +0xA154 a second spin (0x804DAB48). They curve the ball, most when it rolls slowly.
    Memory::Write8(swing + 0x11u, 0u);
    Memory::Write8(swing + 0xA154u, 0u);
    const uint32_t state = Memory::Read32(swing + 0x1Cu);
    const uint32_t old = g_bowlSwingState.exchange(state, std::memory_order_relaxed);
    g_bowlSwingFrame.store(g_policy.guest_frame_counter, std::memory_order_relaxed);
    if (state != old) {
        std::fprintf(stderr, "[wsr-vr] bwl-throw analyser state %u -> %u (cancelled=%u)\n", old, state,
                     static_cast<unsigned>(Memory::Read8(swing + 0xA138u)));
    }
}

namespace {
// Bowling (scene 9) 1:1 throw (user, 2026-12-22: "The bowling ball throw is quite bad"). The game still runs the
// throw (Right Grip = B, resort_wiimote_kbm.cpp) and frees the ball into its rigid body (run base_1797928017:
// heap object, vtables 0x806CFE10 / +4 0x806CFE1C / +0xC 0x806CFE2C, position +0x10, velocity per physics
// substep +0x1C, 4 substeps a frame, ball radius 1.075 u = 10.75 cm, so the lane is 10 u/m; rolling at -0.21 per
// substep = 5 m/s). Run base_1797928847: the game frees the ball by itself at the bottom of the swing, while the
// player opens the hand later, at the top of the follow-through (hand 0.3 m above the head, moving up and back).
// Run base_1797979172: so the ball lives in the tracked hand until the grip opens (BowlDriveBall).
struct BowlThrow {
    struct Sample {
        uint64_t ns = 0;
        detail::Vec3 p{};
        float r[9]{};
    };
    std::array<Sample, 48> hist{};
    uint32_t histCount = 0u, histHead = 0u;
    bool gripHeld = false;
    bool handValid = false;
    detail::Vec3 handWorld{};      // tracked right hand in the world, this frame
    bool released = false;         // grip opened with a swing (or with the body already freed): launch pending
    uint64_t releaseNs = 0;
    detail::Vec3 releaseVelMps{};  // seat frame (= world axes, Bowling yaw 0), m/s
    detail::Vec3 releaseHand{};    // world
    bool backward = false;         // let go in the backswing: thrown behind the bowler
    float releaseTwistDeg = 0.0f;  // twist about the arm around peak hand speed; + = clockwise seen by the bowler
    float curve = 0.0f;            // sideways offset at the pins from the twist, u
    float laneZ0 = 0.0f;           // launch z, where the curve starts
    // Ball ownership (2026-12-22, "it still feels like I'm throwing the ball using wii motion plus not 1:1"):
    //   InHand: the drawn ball sits in the tracked hand (a body the game already freed is pinned there too);
    //   Flight: the grip opened but the game has not freed its body yet: we fly the ball from the hand;
    //   Lane:   the game's body carries the ball; only its sideways line is held until the pins.
    enum class State { InHand, Flight, Lane } state = State::InHand;
    bool bodyHeld = false;         // the game freed the body while the ball was in the hand
    uint64_t holdStartNs = 0;
    uint64_t stateNs = 0;
    uint64_t simFrame = 0;
    detail::Vec3 simPos{};
    detail::Vec3 simVel{};         // u per physics substep
    float slope = 0.0f;            // x per unit of -z on the lane
    float railX = 0.0f;            // 100-pin: x of the side rail's middle while the ball is thrown along its top, else 0
    bool steer = false;
    float handRot[9]{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    float ballRot[9]{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    // The game's own ball position (ScnObj LOCAL +0x0C); our writes are recognised and not read back.
    detail::Vec3 gamePos{};
    detail::Vec3 written{};
    bool hasWritten = false;
    uint64_t drawnFrame = 0;       // last guest frame with the drawn ball overridden
    bool drawn = false;
    std::array<uint32_t, 16> bodies{};
    uint32_t bodyCount = 0u;
    bool rescan = true;
    uint32_t body = 0u;
};
BowlThrow g_bowlThrow;
}  // namespace

void BowlThrowSampleLocked() noexcept {
    auto& bt = g_bowlThrow;
    const DrivingSnapshot d = OpenXRReadDriving();
    const DrivingHand& h = d.hands[1];
    // Run base_1797928561: hands[1].tracked / squeeze stay unset outside the driving cockpit. As Frisbee: grip pose
    // validity, and the grip from the Wii Remote sample (right grip or B).
    if (!WsrVRBowlFirstPersonActive() || !g_bowl.hasRigPose || !h.grip_valid || d.published_ns == 0u) {
        bt.histCount = 0u;
        bt.gripHeld = false;
        bt.handValid = false;
        if (!WsrVRBowlFirstPersonActive()) {
            bt = BowlThrow{};
            g_bowlHoldB.store(false, std::memory_order_relaxed);
            g_bowlForceThrow.store(false, std::memory_order_relaxed);
        }
        return;
    }
    const auto& g = h.seat_from_grip;
    const float upm = g_bowl.upm;
    const detail::Vec3 eye = g_bowl.lastEyePos;
    bt.handWorld = {eye.x + g[3] * upm, eye.y + g[7] * upm, eye.z + g[11] * upm};
    bt.handValid = true;
    const uint32_t size = static_cast<uint32_t>(bt.hist.size());
    const auto at = [&](uint32_t back) -> const BowlThrow::Sample& {
        return bt.hist[(bt.histHead + size - 1u - back) % size];
    };
    if (bt.histCount == 0u || at(0).ns != d.published_ns) {
        BowlThrow::Sample& s = bt.hist[bt.histHead];
        s.ns = d.published_ns;
        s.p = {g[3], g[7], g[11]};
        const float r[9] = {g[0], g[1], g[2], g[4], g[5], g[6], g[8], g[9], g[10]};
        std::memcpy(s.r, r, sizeof(r));
        std::memcpy(bt.handRot, r, sizeof(r));
        bt.histHead = (bt.histHead + 1u) % size;
        bt.histCount = std::min(bt.histCount + 1u, size);
    }
    OpenXRWiiRemoteSample xr{};
    const bool hasXr = OpenXRReadWiiRemote(xr);
    const bool held = h.squeeze > (bt.gripHeld ? 0.4f : 0.6f) ||
                      (hasXr && (xr.right_grip || (xr.hold & wii_remote::kButtonB) != 0u));
    if (held && !bt.gripHeld) {
        bt.released = false;  // a new throw
        bt.backward = false;
        bt.rescan = true;
    }
    if (bt.gripHeld && !held && bt.histCount >= 4u) {
        const BowlThrow::Sample& n = at(0);
        // Peak down-lane speed over the last 0.4 s, each velocity over a >= 40 ms span.
        float bestFwd = 0.0f;
        uint64_t bestNs = n.ns;
        detail::Vec3 bestV{};
        // Let go in the backswing (user, 2026-12-24: "You cannot throw the ball backwards"): the hand still moves away
        // from the pins, and did so faster in the last 0.15 s than it moved towards them in the last 0.4 s. A hand
        // rebounding at the end of a forward swing is slower than that swing.
        float bestBack = 0.0f, nowVz = 0.0f;
        uint64_t backNs = n.ns;
        detail::Vec3 backV{};
        for (uint32_t i = 0; i + 1u < bt.histCount; ++i) {
            const BowlThrow::Sample& a = at(i);
            if (n.ns - a.ns > 400000000ull) {
                break;
            }
            for (uint32_t j = i + 1u; j < bt.histCount; ++j) {
                const BowlThrow::Sample& b = at(j);
                const uint64_t span = a.ns - b.ns;
                if (span < 40000000ull) {
                    continue;
                }
                const float dt = static_cast<float>(span) * 1e-9f;
                if (dt < 0.2f) {
                    const detail::Vec3 v{(a.p.x - b.p.x) / dt, (a.p.y - b.p.y) / dt, (a.p.z - b.p.z) / dt};
                    if (i == 0u) {
                        nowVz = v.z;
                    }
                    if (v.z > bestBack && n.ns - a.ns <= 150000000ull) {
                        bestBack = v.z;
                        backV = v;
                        backNs = a.ns;
                    }
                    if (-v.z > bestFwd) {
                        bestFwd = -v.z;
                        bestV = v;
                        bestNs = a.ns;
                    }
                }
                break;
            }
        }
        const bool backward = nowVz > 0.3f && bestBack >= 1.0f && bestBack > bestFwd;
        if (backward) {
            bestV = backV;
            bestNs = backNs;
        }
        bt.releaseVelMps = bestV;
        // Wrist twist (user, 2026-12-22: "when twist wrist during throw, ball curves"): the hand's turn about the arm,
        // summed sample by sample. Run base_1797989173 ("It curves even when I throw straight"): measured about the
        // grip pose's -Y over the last 0.35 s, straight throws read 12..74 degrees. The controller is not held square
        // to the forearm, so part of the arm swing counted as twist, and so did the follow-through. Now the axis is the
        // line from the shoulder to the hand (a straight arm swinging about the shoulder turns at right angles to it)
        // and the window is 0.25 s before to 0.10 s after the moment of peak hand speed.
        const auto& hd = d.seat_from_head;
        const detail::Vec3 shoulder{hd[3] + 0.17f, hd[7] - 0.22f, hd[11]};  // right shoulder, head frame yaw 0
        float twist = 0.0f, gripTwist = 0.0f;
        for (uint32_t i = 0; i + 1u < bt.histCount && n.ns - at(i + 1u).ns <= 700000000ull; ++i) {
            const float* a = at(i).r;
            const float* b = at(i + 1u).r;
            const auto rel = [&](int r, int c) { return a[r * 3] * b[c * 3] + a[r * 3 + 1] * b[c * 3 + 1] + a[r * 3 + 2] * b[c * 3 + 2]; };
            const detail::Vec3 w{0.5f * (rel(2, 1) - rel(1, 2)), 0.5f * (rel(0, 2) - rel(2, 0)), 0.5f * (rel(1, 0) - rel(0, 1))};
            if (n.ns - at(i + 1u).ns <= 350000000ull) {
                gripTwist -= w.x * a[1] + w.y * a[4] + w.z * a[7];
            }
            if (at(i).ns <= bestNs + 100000000ull && at(i + 1u).ns + 250000000ull >= bestNs) {
                const detail::Vec3 arm{at(i).p.x - shoulder.x, at(i).p.y - shoulder.y, at(i).p.z - shoulder.z};
                const float len = std::sqrt(arm.x * arm.x + arm.y * arm.y + arm.z * arm.z);
                if (len > 0.15f) {
                    twist += (w.x * arm.x + w.y * arm.y + w.z * arm.z) / len;
                }
            }
        }
        bt.releaseTwistDeg = twist * 57.2957795f;
        {
            // TEMP bwl-twist: both measures and the swing itself (ms before the grip opened, hand, grip X and Y axes; seat
            // frame, m), so the measure can be tuned from the log.
            std::string line;
            char part[128];
            for (uint32_t i = 0; i < bt.histCount && n.ns - at(i).ns <= 600000000ull; i += 2u) {
                const BowlThrow::Sample& q = at(i);
                std::snprintf(part, sizeof(part), " %.0f:%.2f,%.2f,%.2f/%.2f,%.2f,%.2f/%.2f,%.2f,%.2f",
                              static_cast<double>(n.ns - q.ns) * 1e-6, q.p.x, q.p.y, q.p.z, q.r[0], q.r[3], q.r[6], q.r[1],
                              q.r[4], q.r[7]);
                line += part;
            }
            std::fprintf(stderr,
                         "[wsr-vr] bwl-twist arm=%.0f deg grip=%.0f deg peak %.0f ms before release head=(%.2f,%.2f,%.2f) "
                         "swing%s\n",
                         bt.releaseTwistDeg, gripTwist * 57.2957795f, static_cast<double>(n.ns - bestNs) * 1e-6, hd[3], hd[7],
                         hd[11], line.c_str());
        }
        bt.releaseHand = bt.handWorld;
        bt.releaseNs = n.ns;
        // Under 1 m/s the grip was just let go, not swung: the ball stays in the hand.
        // The game must be in its throwing phase (analyser running, not thrown yet), or the launch would be lost.
        const uint64_t swingFrame = g_bowlSwingFrame.load(std::memory_order_relaxed);
        const uint32_t swingState = g_bowlSwingState.load(std::memory_order_relaxed);
        const bool ready = swingFrame != 0u && g_policy.guest_frame_counter <= swingFrame + 10u && swingState <= 1u;
        bt.released = bt.state == BowlThrow::State::InHand && (((bestFwd >= 1.0f || backward) && ready) || bt.bodyHeld);
        bt.backward = bt.released && backward;
        std::fprintf(stderr,
                     "[wsr-vr] bwl-throw grip opened%s: peak hand vel=(%.2f,%.2f,%.2f) m/s hand=(%.2f,%.2f,%.2f) u "
                     "state=%d bodyHeld=%d launch=%d ready=%d swingState=%u\n",
                     bt.backward ? " in the backswing" : "", bestV.x, bestV.y, bestV.z, bt.handWorld.x, bt.handWorld.y, bt.handWorld.z,
                     static_cast<int>(bt.state), bt.bodyHeld ? 1 : 0, bt.released ? 1 : 0, ready ? 1 : 0, swingState);
    }
    bt.gripHeld = held;
}

// Bowling (scene 9): the hall has no side walls (user, 2026-12-22: "the bowling alley does not have sides").
// Shapes of Stage/BwlScene/Normal.carc bwg_field / bwg_field_front (vertex bounds, model units = world units,
// hall drawn at the world origin): floors and lanes x -194.3..194.5; front roof x -209.9..193.8, y up to 46.69;
// back roof x -230..210; pin-end back wall z -222.8; hall back wall z 160. Nothing stands along x at either
// side, so the eyes saw the clear colour there. Solid two-sided quads (AURORA_GUIDE_QUAD) close both sides:
// a wainscot, a wall with alternating panels and a dark top band, plus the floor strip left of the floor.
void BowlPublishHallWallsLocked(bool immersive) noexcept {
    auto& br = g_bowl;
    static bool s_wasShown = false;
    // Channel 6 is the menu pointer beam (openxr_input.cpp); run base_1797925164 showed it fresh, not the walls.
    constexpr uint32_t kChannel = 7u;
    if (immersive && g_policy.camera_mode == CameraMode::FirstPerson && br.hasRigPose && br.upm > 0.1f) {
        constexpr float kLeftX = -210.0f, kRightX = 194.5f;
        constexpr float kFrontZ = -223.0f, kBackZ = 160.0f;
        constexpr float kFloorY = -1.0f, kTopY = 46.7f;
        const float upm = br.upm;
        const detail::Vec3 eye = br.lastEyePos;
        // Bowling's seat frame has yaw 0 (HeadRigLocked): seat = (world - eye) / upm.
        const auto toSeat = [&](float wx, float wy, float wz, float* out) {
            out[0] = (wx - eye.x) / upm;
            out[1] = (wy - eye.y) / upm;
            out[2] = (wz - eye.z) / upm;
        };
        float pts[3 * 6];
        float cols[3 * 3]{};
        uint32_t n = 0u;
        const auto quad = [&](float x0, float y0, float z0, float x1, float y1, float z1) {
            toSeat(x0, y0, z0, &pts[n * 6u]);
            toSeat(x1, y1, z1, &pts[n * 6u + 3u]);
            ++n;
        };
        // User, 2026-12-22: "I suggest using the striped ceiling texture as the wall texture": AURORA_GUIDE_WOOD
        // shades the quads with a procedural striped wood pattern in the ceiling's colours.
        quad(kLeftX, kFloorY, kFrontZ, kLeftX, kTopY, kBackZ);
        quad(kRightX, kFloorY, kFrontZ, kRightX, kTopY, kBackZ);
        quad(kLeftX, -0.5f, kFrontZ, -194.3f, -0.5f, kBackZ);
        aurora_set_stereo_guide_ribbons(kChannel, pts, cols, n, 0.0f, AURORA_GUIDE_QUAD | AURORA_GUIDE_WOOD);
        {
            // TEMP: what the walls publish (with Aurora's bwl-walls diag).
            static auto s_at = std::chrono::steady_clock::time_point{};
            const auto now = std::chrono::steady_clock::now();
            if (now - s_at > std::chrono::seconds(3)) {
                s_at = now;
                std::fprintf(stderr,
                             "[wsr-vr] bwl-walls publish n=%u eye=(%.1f,%.1f,%.1f) upm=%.2f first quad seat "
                             "(%.2f,%.2f,%.2f)-(%.2f,%.2f,%.2f)\n",
                             n, eye.x, eye.y, eye.z, upm, pts[0], pts[1], pts[2], pts[3], pts[4], pts[5]);
            }
        }
        s_wasShown = true;
        return;
    }
    if (s_wasShown) {
        aurora_set_stereo_guide_ribbons(kChannel, nullptr, nullptr, 0u, 0.0f, 0u);
        s_wasShown = false;
    }
}

namespace {
// TEMP (Bowling bring-up, scene 9): logging-only census of the models posed by
// ScnMdlSmpl_CalcPosture (0x8018F6C0). Nothing is written. Logs:
//  - each new ResMdl name once (WORLD matrix +0x3C, row norms = model scale, bbox height);
//  - each distinct pin ScnMdl (bwg_pin_*) once, up to 24, for the pin-deck position;
//  - Mii-sized models (ResMdl bbox height 1.55..1.75) every 2 s, with world height = bbox * scale;
//  - the ball (bwg_ball_*, not *_mirror) every 2 s at rest, and every posture while it moves
//    (> 0.05 u per posture), with the per-frame delta, up to 360 lines: release speed and spin.
// Asset sizes (disc, Common/BwlScene/common.carc): ball 2.18 u, pin 3.82 u tall, 10 u/m.
struct BowlCensusName {
    char name[40];
    std::chrono::steady_clock::time_point last;
};
std::mutex g_bwl_census_mutex;
std::array<BowlCensusName, 160> g_bwl_census{};
size_t g_bwl_census_count = 0;
uint32_t g_bwl_census_lines = 0;
std::array<uint32_t, 24> g_bwl_census_pins{};
uint32_t g_bwl_ball_lines = 0;
// Per-ball history (run base_1797482211: several ScnMdls share a ball name, e.g. the player's ball and
// an NPC's bwg_ball_red, so one shared "last" never matched and no move was logged).
struct BowlCensusBall {
    uint32_t mdl = 0u;
    float last[3] = {0.0f, 0.0f, 0.0f};
    float lastFwd[3] = {0.0f, 0.0f, 0.0f};
};
std::array<BowlCensusBall, 16> g_bwl_balls{};
std::array<std::chrono::steady_clock::time_point, 24> g_bwl_pin_last{};
uint32_t g_bwl_pin_lines = 0;

}  // namespace

void BowlingPostureCensus(uint32_t scnMdlAddr, uint32_t resMdl) noexcept {
    if (!Memory::Contains(scnMdlAddr + 0x3Cu, 0x30u) || !Memory::Contains(scnMdlAddr + 0xCCu, 4u)) {
        return;
    }
    char name[40];
    ReadResMdlName(resMdl, name, sizeof(name));
    if (name[0] == '\0') {
        return;
    }
    float w[12];
    for (uint32_t i = 0; i < 12u; ++i) {
        w[i] = Memory::ReadFloat32(scnMdlAddr + 0x3Cu + i * 4u);
    }
    const float sx = std::sqrt(w[0] * w[0] + w[4] * w[4] + w[8] * w[8]);
    const float sy = std::sqrt(w[1] * w[1] + w[5] * w[5] + w[9] * w[9]);
    const float sz = std::sqrt(w[2] * w[2] + w[6] * w[6] + w[10] * w[10]);
    const float bMinY = Memory::ReadFloat32(resMdl + 0x6Cu);
    const float bMaxY = Memory::ReadFloat32(resMdl + 0x78u);
    const float bboxH = std::fabs(bMaxY - bMinY);
    const bool isMii = bboxH >= 1.55f && bboxH <= 1.75f;
    const bool isPin = std::strncmp(name, "bwg_pin_", 8) == 0;
    const bool isBall = std::strncmp(name, "bwg_ball_", 9) == 0 && std::strstr(name, "_mirror") == nullptr;
    const auto now = std::chrono::steady_clock::now();
    const char* why = nullptr;
    std::lock_guard<std::mutex> lock(g_bwl_census_mutex);
    if (isPin) {
        // TEMP bwl-pinlanes (user, 2026-12-22: "Many pins off to the side are still culled"): which lanes get pin
        // postures, by world x (lane pitch ~16.5 u, lane 0 = the player's), every 2 s for 60 s of postures.
        static uint32_t s_laneCounts[25]{};
        static auto s_since = now;
        static uint32_t s_lines = 0u;
        const int lane = static_cast<int>(std::lround(w[3] / 16.5f));
        if (lane >= -12 && lane <= 12 && std::fabs(w[3]) + std::fabs(w[11]) > 1.0f) {
            ++s_laneCounts[lane + 12];
        }
        if (now - s_since >= std::chrono::seconds(2) && s_lines < 30u) {
            ++s_lines;
            char line[400];
            int used = std::snprintf(line, sizeof(line), "[wsr-vr] bwl-pinlanes 2s postures by lane:");
            for (int i = 0; i < 25 && used < 380; ++i) {
                if (s_laneCounts[i] != 0u) {
                    used += std::snprintf(line + used, sizeof(line) - used, " %+d:%u", i - 12, s_laneCounts[i]);
                }
            }
            std::fprintf(stderr, "%s\n", line);
            std::fill(std::begin(s_laneCounts), std::end(s_laneCounts), 0u);
            s_since = now;
        }
    }
    if (isBall) {
        BowlCensusBall* hist = nullptr;
        for (auto& b : g_bwl_balls) {
            if (b.mdl == scnMdlAddr || b.mdl == 0u) {
                hist = &b;
                break;
            }
        }
        const bool sameBall = hist != nullptr && hist->mdl == scnMdlAddr;
        const float* last = hist != nullptr ? hist->last : w;
        const float dx = sameBall ? w[3] - last[0] : 0.0f, dy = sameBall ? w[7] - last[1] : 0.0f,
                    dz = sameBall ? w[11] - last[2] : 0.0f;
        const float step = std::sqrt(dx * dx + dy * dy + dz * dz);
        // Spin: angle between this and the last posture's model +Z column.
        const float fx = w[2] / (sz > 1e-6f ? sz : 1.0f), fy = w[6] / (sz > 1e-6f ? sz : 1.0f),
                    fz = w[10] / (sz > 1e-6f ? sz : 1.0f);
        const float dotF = sameBall ? std::clamp(fx * hist->lastFwd[0] + fy * hist->lastFwd[1] + fz * hist->lastFwd[2],
                                                 -1.0f, 1.0f)
                                    : 1.0f;
        if (hist != nullptr) {
            hist->mdl = scnMdlAddr;
            hist->last[0] = w[3];
            hist->last[1] = w[7];
            hist->last[2] = w[11];
            hist->lastFwd[0] = fx;
            hist->lastFwd[1] = fy;
            hist->lastFwd[2] = fz;
        }
        // Player's lane only (|x| < 12; neighbour lanes are at +-17 and beyond).
        const bool playerLane = std::fabs(w[3]) < 12.0f;
        // TEMP bwl-owner (2026-12-22, user: "The bowling ball throw is quite bad"): at each throw's first fast
        // down-lane posture (step > 0.4 u, dz < 0), find the physics body (three big-endian floats equal to the
        // ball's LOCAL translation), dump 32 words around it, then every pointer into it (struct start up to
        // 0x60 before the position) with 8 words before/after the pointer, so the owner's vtable shows. Re-armed
        // once the ball is back behind z = 20. 4 throws.
        {
            static bool s_armed = true;
            static uint32_t s_throws = 0u;
            if (sameBall && playerLane && w[11] > 20.0f) {
                s_armed = true;
            }
            // Run base_1797926698: step > 0.4 fired during the in-hand swing (z 12..21). Now only once the ball
            // rolls past the foul line (z < -5).
            if (false && sameBall && playerLane && s_armed && s_throws < 4u && step > 0.3f && step < 30.0f && dz < 0.0f &&
                w[11] < -5.0f) {
                s_armed = false;
                ++s_throws;
                const uint32_t lx = Memory::Read32(scnMdlAddr + 0x0Cu + 3u * 4u);
                const uint32_t ly = Memory::Read32(scnMdlAddr + 0x0Cu + 7u * 4u);
                const uint32_t lz = Memory::Read32(scnMdlAddr + 0x0Cu + 11u * 4u);
                const uint32_t mem2Size = Memory::Contains(0x90000000u, 0x08000000u) ? 0x08000000u : 0x04000000u;
                const uint32_t bases[2] = {0x80000000u, 0x90000000u};
                const uint32_t sizes[2] = {0x01800000u, mem2Size};
                uint32_t bodies[6]{};
                uint32_t nb = 0u;
                for (int r = 0; r < 2; ++r) {
                    const uint8_t* p = Memory::Contains(bases[r], sizes[r]) ? Memory::GetPointer(bases[r], sizes[r]) : nullptr;
                    if (p == nullptr) {
                        continue;
                    }
                    for (uint32_t off = 0; off + 12u <= sizes[r] && nb < 6u; off += 4u) {
                        const uint32_t a = (uint32_t(p[off]) << 24) | (uint32_t(p[off + 1]) << 16) |
                                           (uint32_t(p[off + 2]) << 8) | uint32_t(p[off + 3]);
                        const uint32_t addr = bases[r] + off;
                        if (a != lx || (addr >= scnMdlAddr && addr < scnMdlAddr + 0xECu) ||
                            Memory::Read32(addr + 4u) != ly || Memory::Read32(addr + 8u) != lz) {
                            continue;
                        }
                        // Skip the main thread stack (0x807E0000..0x807F0000: posture call frames) and the ball's
                        // 3D sound actor (vtable 0x806BF048 at -0x10, seen in run base_1797926698).
                        if ((addr >= 0x807E0000u && addr < 0x807F0000u) ||
                            (Memory::Contains(addr - 0x10u, 4u) && Memory::Read32(addr - 0x10u) == 0x806BF048u)) {
                            continue;
                        }
                        bodies[nb++] = addr;
                    }
                }
                std::fprintf(stderr, "[wsr-vr] bwl-owner throw %u ball=0x%08X pos=(%.2f,%.2f,%.2f) step=%.3f hits=%u\n",
                             s_throws, scnMdlAddr, w[3], w[7], w[11], step, nb);
                for (uint32_t b = 0; b < nb; ++b) {
                    const uint32_t A = bodies[b];
                    char line[1024];
                    int used = std::snprintf(line, sizeof(line), "[wsr-vr] bwl-owner body 0x%08X words[-0x20..+0x5C]:", A);
                    for (uint32_t k = 0; k < 32u && used < 1000; ++k) {
                        const uint32_t a = A - 0x20u + k * 4u;
                        const uint32_t v = Memory::Contains(a, 4u) ? Memory::Read32(a) : 0u;
                        float f;
                        std::memcpy(&f, &v, 4);
                        if ((v & 0xFF000000u) == 0x80000000u || (v & 0xFF000000u) == 0x90000000u ||
                            !std::isfinite(f) || std::fabs(f) > 1.0e6f || (std::fabs(f) < 1.0e-6f && v != 0u)) {
                            used += std::snprintf(line + used, sizeof(line) - used, " %08X", v);
                        } else {
                            used += std::snprintf(line + used, sizeof(line) - used, " %.3f", f);
                        }
                    }
                    std::fprintf(stderr, "%s\n", line);
                    uint32_t ptrHits = 0u;
                    for (int r = 0; r < 2 && ptrHits < 10u; ++r) {
                        const uint8_t* p = Memory::Contains(bases[r], sizes[r]) ? Memory::GetPointer(bases[r], sizes[r]) : nullptr;
                        if (p == nullptr) {
                            continue;
                        }
                        for (uint32_t off = 0; off + 4u <= sizes[r] && ptrHits < 10u; off += 4u) {
                            const uint32_t v = (uint32_t(p[off]) << 24) | (uint32_t(p[off + 1]) << 16) |
                                               (uint32_t(p[off + 2]) << 8) | uint32_t(p[off + 3]);
                            if (v > A || A - v > 0x60u) {
                                continue;
                            }
                            const uint32_t at = bases[r] + off;
                            if ((at >= A - 0x60u && at < A + 0x60u) || (at >= 0x807E0000u && at < 0x807F0000u)) {
                                continue;  // inside the body itself, or a stack frame
                            }
                            ++ptrHits;
                            int u2 = std::snprintf(line, sizeof(line),
                                                   "[wsr-vr] bwl-owner   ptr at 0x%08X -> 0x%08X (pos-0x%X) words[-0x20..+0x1C]:",
                                                   at, v, A - v);
                            for (uint32_t k = 0; k < 16u && u2 < 1000; ++k) {
                                const uint32_t a = at - 0x20u + k * 4u;
                                u2 += std::snprintf(line + u2, sizeof(line) - u2, " %08X",
                                                    Memory::Contains(a, 4u) ? Memory::Read32(a) : 0u);
                            }
                            std::fprintf(stderr, "%s\n", line);
                        }
                    }
                }
            }
        }
        if (sameBall && playerLane && step > 0.05f && step < 30.0f && g_bwl_ball_lines < 360u) {
            ++g_bwl_ball_lines;
            // TEMP bwl-scan: on the first 3 moving postures, find every 4-aligned copy of the ball's LOCAL
            // translation (ScnObj +0x0C rows, set by the game this frame) as three consecutive big-endian
            // floats in MEM1/MEM2, outside this ScnMdl. A hit 0x0C..0x30 bytes before the velocity is the
            // ball physics body (ogws PhysicsBody: position +0x04, linearVelocity +0x10, structure only).
            static uint32_t s_scans = 0u;
            if (s_scans < 3u) {
                ++s_scans;
                const uint32_t lx = Memory::Read32(scnMdlAddr + 0x0Cu + 3u * 4u);
                const uint32_t ly = Memory::Read32(scnMdlAddr + 0x0Cu + 7u * 4u);
                const uint32_t lz = Memory::Read32(scnMdlAddr + 0x0Cu + 11u * 4u);
                struct Region {
                    uint32_t base, size;
                };
                // MEM2 is 128 MB on the NDEV layout (memory.cpp), else 64 MB (system_bridge.cpp).
                const uint32_t mem2Size = Memory::Contains(0x90000000u, 0x08000000u) ? 0x08000000u : 0x04000000u;
                const Region regions[2] = {{0x80000000u, 0x01800000u}, {0x90000000u, mem2Size}};
                uint32_t hits = 0u;
                for (const Region& r : regions) {
                    if (!Memory::Contains(r.base, r.size)) {
                        continue;
                    }
                    const uint8_t* p = Memory::GetPointer(r.base, r.size);
                    if (p == nullptr) {
                        continue;
                    }
                    for (uint32_t off = 0; off + 12u <= r.size && hits < 12u; off += 4u) {
                        const uint32_t a = (uint32_t(p[off]) << 24) | (uint32_t(p[off + 1]) << 16) |
                                           (uint32_t(p[off + 2]) << 8) | uint32_t(p[off + 3]);
                        if (a != lx) {
                            continue;
                        }
                        const uint32_t addr = r.base + off;
                        if (addr >= scnMdlAddr && addr < scnMdlAddr + 0xECu) {
                            continue;
                        }
                        if (Memory::Read32(addr + 4u) != ly || Memory::Read32(addr + 8u) != lz) {
                            continue;
                        }
                        ++hits;
                        float ctx[16];
                        for (uint32_t k = 0; k < 16u; ++k) {
                            ctx[k] = Memory::Contains(addr - 0x10u + k * 4u, 4u)
                                         ? Memory::ReadFloat32(addr - 0x10u + k * 4u)
                                         : 0.0f;
                        }
                        std::fprintf(stderr,
                                     "[wsr-vr] bwl-scan %u hit=0x%08X pos=(%.3f,%.3f,%.3f) "
                                     "ctx[-0x10..+0x30]=[%.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f "
                                     "%.3f | %.3f %.3f %.3f %.3f]\n",
                                     s_scans, addr, Memory::ReadFloat32(addr), Memory::ReadFloat32(addr + 4u),
                                     Memory::ReadFloat32(addr + 8u), ctx[0], ctx[1], ctx[2], ctx[3], ctx[4], ctx[5],
                                     ctx[6], ctx[7], ctx[8], ctx[9], ctx[10], ctx[11], ctx[12], ctx[13], ctx[14],
                                     ctx[15]);
                    }
                }
                std::fprintf(stderr, "[wsr-vr] bwl-scan %u done hits=%u ball=0x%08X\n", s_scans, hits, scnMdlAddr);
            }
            std::fprintf(stderr,
                         "[wsr-vr] bwl-ball move mdl=0x%08X name=%s pos=(%.2f,%.2f,%.2f) d=(%.3f,%.3f,%.3f) "
                         "step=%.3f u spinDeg=%.2f scale=%.3f\n",
                         scnMdlAddr, name, w[3], w[7], w[11], dx, dy, dz, step,
                         std::acos(dotF) * 57.2957795f, sy);
            return;
        }
    }
    // TEMP (run base_1797483505: pins invisible, hall sides black; Bowling never called the RP cull
    // frustum builder or the RP shape-visible setter): which shapes of the hall and pin models carry
    // ResShpData FLAG_INVISIBLE (flag +0x34 bit 1, the bit the RP part culler writes; shape ResDic at
    // ResMdl +0x38, entries 16 B from dic+8+16, name/data offsets +8/+12 relative to the dic). Logged
    // per model whenever the hidden set changes, 150 lines.
    if (isPin || std::strncmp(name, "bwg_field", 9) == 0 || std::strncmp(name, "lane_alpha", 10) == 0) {
        static std::array<uint32_t, 32> s_mdl{};
        static std::array<uint64_t, 32> s_mask{};
        static uint32_t s_lines = 0u;
        const int32_t shpSec = static_cast<int32_t>(Memory::Read32(resMdl + 0x38u));
        const uint32_t dic = shpSec > 0 ? resMdl + static_cast<uint32_t>(shpSec) : 0u;
        const uint32_t count = dic != 0u && Memory::Contains(dic, 8u) ? Memory::Read32(dic + 4u) : 0u;
        uint64_t mask = 0u;
        char hiddenNames[200];
        size_t used = 0;
        hiddenNames[0] = 0;
        for (uint32_t i = 0; i < count && i < 64u; ++i) {
            const uint32_t entry = dic + 8u + (i + 1u) * 16u;
            if (!Memory::Contains(entry, 16u)) {
                break;
            }
            const uint32_t shp = dic + Memory::Read32(entry + 12u);
            if (!Memory::Contains(shp + 0x34u, 4u) || (Memory::Read32(shp + 0x34u) & 2u) == 0u) {
                continue;
            }
            mask |= 1ull << i;
            const uint32_t nm = dic + Memory::Read32(entry + 8u);
            char sn[24];
            size_t k = 0;
            for (; k + 1 < sizeof(sn) && Memory::Contains(nm + k, 1u); ++k) {
                sn[k] = static_cast<char>(Memory::Read8(nm + k));
                if (sn[k] == 0) {
                    break;
                }
            }
            sn[std::min(k, sizeof(sn) - 1)] = 0;
            if (used + std::strlen(sn) + 2 < sizeof(hiddenNames)) {
                used += static_cast<size_t>(std::snprintf(hiddenNames + used, sizeof(hiddenNames) - used, "%s ", sn));
            }
        }
        for (size_t k = 0; k < s_mdl.size(); ++k) {
            if (s_mdl[k] != scnMdlAddr && s_mdl[k] != 0u) {
                continue;
            }
            const bool first = s_mdl[k] == 0u;
            s_mdl[k] = scnMdlAddr;
            if ((first || s_mask[k] != mask) && s_lines < 150u) {
                ++s_lines;
                std::fprintf(stderr, "[wsr-vr] bwl-shpflag mdl=0x%08X name=%s shapes=%u hidden=%d [%s] flags=0x%08X\n",
                             scnMdlAddr, name, count, __builtin_popcountll(mask), hiddenNames,
                             Memory::Read32(scnMdlAddr + 0xCCu));
            }
            s_mask[k] = mask;
            break;
        }
    }
    if (isPin) {
        // TEMP (user, run base_1797482211: "the pins were not visible when I was preparing to and throwing
        // the ball"): every pin ScnMdl every 3 s (120 lines), with its ScnObj flags (+0xCC: bit 31
        // MTX_LOCAL_IDENTITY, 30/29 NOT_GATHER_DRAW_XLU/OPA, 6/5 DISABLE_DRAW_XLU/OPA, 4 DISABLE_GATHER)
        // and the LOCAL (+0x0C) and WORLD (+0x3C) translations.
        for (size_t k = 0; k < g_bwl_census_pins.size(); ++k) {
            auto& p = g_bwl_census_pins[k];
            if (p != scnMdlAddr && p != 0u) {
                continue;
            }
            p = scnMdlAddr;
            if (g_bwl_pin_lines < 200u && now - g_bwl_pin_last[k] >= std::chrono::seconds(3)) {
                g_bwl_pin_last[k] = now;
                ++g_bwl_pin_lines;
                // Run base_1797482978: LOCAL and WORLD read 0 for almost every pin (two had z -186.84), so
                // also the VIEW matrix (+0x6C, written by the game's last CalcView: what is drawn), the
                // raw header words +0x04 / +0x08 and the ScnObj callback pointer +0xD4.
                std::fprintf(stderr,
                             "[wsr-vr] bwl-pin %zu mdl=0x%08X name=%s flags=0x%08X local=(%.2f,%.2f,%.2f) world=(%.2f,%.2f,%.2f) "
                             "view=(%.2f,%.2f,%.2f) +04=0x%08X +08=0x%08X cb=0x%08X\n",
                             k, scnMdlAddr, name, Memory::Read32(scnMdlAddr + 0xCCu),
                             Memory::ReadFloat32(scnMdlAddr + 0x0Cu + 12u), Memory::ReadFloat32(scnMdlAddr + 0x0Cu + 28u),
                             Memory::ReadFloat32(scnMdlAddr + 0x0Cu + 44u), w[3], w[7], w[11],
                             Memory::ReadFloat32(scnMdlAddr + 0x6Cu + 12u), Memory::ReadFloat32(scnMdlAddr + 0x6Cu + 28u),
                             Memory::ReadFloat32(scnMdlAddr + 0x6Cu + 44u), Memory::Read32(scnMdlAddr + 0x04u),
                             Memory::Read32(scnMdlAddr + 0x08u), Memory::Read32(scnMdlAddr + 0xD4u));
            }
            return;
        }
        return;
    }
    // TEMP: the pin deck stand-in (all lanes' pins in one model) and the bowler avatars, every 3 s.
    if ((std::strcmp(name, "bwg_field_pin") == 0 || (std::strncmp(name, "WS2_ava", 7) == 0 && name[7] != '_')) &&
        g_bwl_pin_lines < 120u) {
        static std::array<uint32_t, 16> s_mdl{};
        static std::array<std::chrono::steady_clock::time_point, 16> s_last{};
        for (size_t k = 0; k < s_mdl.size(); ++k) {
            if (s_mdl[k] != scnMdlAddr && s_mdl[k] != 0u) {
                continue;
            }
            s_mdl[k] = scnMdlAddr;
            if (now - s_last[k] >= std::chrono::seconds(3)) {
                s_last[k] = now;
                ++g_bwl_pin_lines;
                std::fprintf(stderr, "[wsr-vr] bwl-obj mdl=0x%08X name=%s flags=0x%08X world=(%.2f,%.2f,%.2f) fwd=(%.2f,%.2f) scale=%.3f\n",
                             scnMdlAddr, name, Memory::Read32(scnMdlAddr + 0xCCu), w[3], w[7], w[11], w[2], w[10], sy);
            }
            break;
        }
    }
    if (g_bwl_census_lines >= 400u) {
        return;
    }
    if (why == nullptr) {
        BowlCensusName* rec = nullptr;
        for (size_t i = 0; i < g_bwl_census_count; ++i) {
            if (std::strcmp(g_bwl_census[i].name, name) == 0) {
                rec = &g_bwl_census[i];
                break;
            }
        }
        if (rec == nullptr) {
            if (g_bwl_census_count >= g_bwl_census.size()) {
                return;
            }
            rec = &g_bwl_census[g_bwl_census_count++];
            std::snprintf(rec->name, sizeof(rec->name), "%s", name);
            rec->last = now;
            why = "new";
        } else if (((isBall && std::fabs(w[3]) < 12.0f) || isMii) && now - rec->last >= std::chrono::seconds(2)) {
            rec->last = now;
            why = "track";
        }
    }
    if (why == nullptr) {
        return;
    }
    ++g_bwl_census_lines;
    std::fprintf(stderr,
                 "[wsr-vr] bwl-census %s mdl=0x%08X name=%s bboxH=%.2f worldH=%.2f scale=(%.3f,%.3f,%.3f) "
                 "flags=0x%08X pos=(%.2f,%.2f,%.2f) rows=[%.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f]\n",
                 why, scnMdlAddr, name, bboxH, bboxH * sy, sx, sy, sz, Memory::Read32(scnMdlAddr + 0xCCu), w[3],
                 w[7], w[11], w[0], w[1], w[2], w[4], w[5], w[6], w[8], w[9], w[10]);
}

// Bowling (scene 9): record the bowler (WS2_ava* root on the player's lane, |x| < 10) and the
// player's-lane ball (bwg_ball_*, not *_mirror, |x| < 12), and hide the bowler's own body (root and
// the WS2_ava_hand* within 10 u of it) while the first-person stance is shown, with the same ScnObj
// draw-disable bits (+0xCC, bits 5|6) as Golf and Swordplay. World matrix = ScnMdl + 0x3C.
void BowlObservePosture(uint32_t scnMdlAddr, uint32_t resMdl) noexcept {
    char name[40];
    ReadResMdlName(resMdl, name, sizeof(name));
    const bool isAvatarRoot = std::strncmp(name, "WS2_ava", 7) == 0 && name[7] != '_' && name[7] != '\0';
    const bool isAvatarHand = std::strncmp(name, "WS2_ava_hand", 12) == 0;
    const bool isBall = std::strncmp(name, "bwg_ball_", 9) == 0 && std::strstr(name, "_mirror") == nullptr;
    if (!isAvatarRoot && !isAvatarHand && !isBall) {
        return;
    }
    if (!Memory::Contains(scnMdlAddr + 0x3Cu, 0x94u)) {
        return;
    }
    const detail::Vec3 pos{Memory::ReadFloat32(scnMdlAddr + 0x3Cu + 12u), Memory::ReadFloat32(scnMdlAddr + 0x3Cu + 28u),
                           Memory::ReadFloat32(scnMdlAddr + 0x3Cu + 44u)};
    if (!detail::IsFiniteFloat(&pos.x) || !detail::IsFiniteFloat(&pos.y) || !detail::IsFiniteFloat(&pos.z) ||
        (pos.x * pos.x + pos.y * pos.y + pos.z * pos.z) < 1.0e-4f) {
        return;  // not posed yet
    }
    bool hide = false;
    bool unhide = false;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& br = g_bowl;
        if (isBall) {
            if (std::fabs(pos.x) >= BowlOwnLaneX(12.0f)) {
                return;
            }
            const auto now = std::chrono::steady_clock::now();
            const float dx = pos.x - br.ballPrev.x, dz = pos.z - br.ballPrev.z;
            const bool moved = br.ballMdl == scnMdlAddr && dx * dx + dz * dz > 0.05f * 0.05f;
            if (moved && pos.z < 10.0f) {
                br.ballMovedAt = now;
            }
            br.ballPrev = pos;
            br.ballMdl = scnMdlAddr;
            br.ballPos = pos;
            br.ballFrame = g_policy.guest_frame_counter;
            // Rolling: moved down-lane of z = +10 within the last 0.5 s (covers the roll, the pit and the
            // game's pin-cam cut; the ball comes back to the rack behind the bowler).
            br.ballRolling = now - br.ballMovedAt < std::chrono::milliseconds(500);
            return;
        }
        if (isAvatarRoot) {
            // Run base_1797482978: besides the bowler (WS2_avaA6 at (0, 0, 20)) two WS2_avaC2 stood on
            // the lane axis far behind at (-3, +-0.5, 55); the bowler addresses at z ~ 20.
            if (std::fabs(pos.x) >= BowlOwnLaneX(10.0f) || pos.z < -20.0f || pos.z > 40.0f) {
                return;  // a neighbour-lane bowler or someone waiting behind
            }
            if (br.avatarMdl != scnMdlAddr) {
                std::fprintf(stderr, "[wsr-vr] bowl avatar mdl=0x%08X name=%s pos=(%.2f,%.2f,%.2f)\n", scnMdlAddr, name,
                             pos.x, pos.y, pos.z);
            }
            br.avatarMdl = scnMdlAddr;
            br.avatarPos = pos;
            br.avatarFrame = g_policy.guest_frame_counter;
            br.hasAvatar = true;
        } else {
            // A hand: only the bowler's own.
            if (!br.hasAvatar) {
                return;
            }
            const float hx = pos.x - br.avatarPos.x, hz = pos.z - br.avatarPos.z;
            if (hx * hx + hz * hz > 10.0f * 10.0f) {
                return;
            }
        }
        if (g_policy.camera_mode == CameraMode::FirstPerson &&
            SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace && br.hasRigPose) {
            hide = true;
        } else {
            unhide = true;
        }
        g_bowlFirstPerson.store(hide, std::memory_order_relaxed);
    }
    constexpr uint32_t kDisableDrawMask = (1u << 5) | (1u << 6);
    const uint32_t flags = Memory::Read32(scnMdlAddr + 0xCCu);
    const uint32_t want = hide ? (flags | kDisableDrawMask) : (unhide ? (flags & ~kDisableDrawMask) : flags);
    if (want != flags) {
        Memory::Write32(scnMdlAddr + 0xCCu, want);
    }
}

// Bowling (scene 9): the tracked hand carries and launches the ball. Called at the ball's CalcPosture entry, after
// the game wrote its LOCAL matrix (ScnObj +0x0C) this frame. See BowlThrow for the states and the body layout.
void BowlDriveBall(uint32_t scnMdlAddr, uint32_t resMdl, uint32_t parentMtxAddr) noexcept {
    char name[40];
    ReadResMdlName(resMdl, name, sizeof(name));
    if (std::strncmp(name, "bwg_ball_", 9) != 0) {
        return;
    }
    using State = BowlThrow::State;
    auto& bt = g_bowlThrow;
    const bool active = WsrVRBowlFirstPersonActive();
    const uint64_t frame = g_policy.guest_frame_counter;
    const float gx = Memory::ReadFloat32(scnMdlAddr + 0x0Cu + 12u);
    const float gy = Memory::ReadFloat32(scnMdlAddr + 0x0Cu + 28u);
    const float gz = Memory::ReadFloat32(scnMdlAddr + 0x0Cu + 44u);
    if (std::strstr(name, "_mirror") != nullptr) {
        // The floor reflection follows the game's ball: not drawn while ours is somewhere else.
        static uint32_t s_hidden = 0u;
        constexpr uint32_t kDisableDrawMask = (1u << 5) | (1u << 6);
        const bool hide = active && std::fabs(gx) < BowlOwnLaneX(12.0f) && bt.drawn && frame - bt.drawnFrame <= 2u;
        const uint32_t flags = Memory::Read32(scnMdlAddr + 0xCCu);
        if (hide && (flags & kDisableDrawMask) == 0u) {
            Memory::Write32(scnMdlAddr + 0xCCu, flags | kDisableDrawMask);
            s_hidden = scnMdlAddr;
        } else if (!hide && s_hidden == scnMdlAddr) {
            Memory::Write32(scnMdlAddr + 0xCCu, flags & ~kDisableDrawMask);
            s_hidden = 0u;
        }
        return;
    }
    if (!active) {
        return;
    }
    if (!(bt.hasWritten && gx == bt.written.x && gy == bt.written.y && gz == bt.written.z)) {
        if (std::fabs(gx) >= BowlOwnLaneX(12.0f) || std::fabs(gx) + std::fabs(gy) + std::fabs(gz) < 0.01f || gz > 35.0f) {
            return;  // a neighbour-lane ball, not posed yet, or a spare on the ball rack (z 42.9)
        }
        // Run base_1797985683: a rack ball taken for the player's was read back at the bowler while the real one
        // rolled, which ended the Lane state (and its line hold) right past the foul line.
        if (bt.state == BowlThrow::State::Lane &&
            std::fabs(gx - Memory::ReadFloat32(bt.body + 0x10u)) + std::fabs(gz - Memory::ReadFloat32(bt.body + 0x18u)) > 12.0f &&
            g_bowlSwingState.load(std::memory_order_relaxed) != 0u) {
            return;
        }
        bt.gamePos = {gx, gy, gz};
    }
    constexpr float kLaneUpm = 10.0f;
    constexpr float kPerSubstep = 1.0f / 240.0f;  // 60 Hz x 4 substeps
    constexpr float kBallR = 1.075f;
    constexpr float kPinsZ = -186.8f;
    // Run base_1797990160 (100-pin): the bowler walks to x = +-10 and beyond, but the launch was held to the 10-pin
    // lane (x 11.74 became 4.40) and the ball was not found at all past x 12, so those throws never started.
    const float wideHalf = g_bowlWideHalf.load(std::memory_order_relaxed);
    const bool wide = wideHalf > 0.0f;
    const float laneHalf = wide ? wideHalf : 5.2f;
    // 100-pin side rails (panels built by 0x804F16E4): x from half to half + 1, flat top y 2.8 from z -8 to the far end,
    // rounded front from z 0 to -8. A ball still above y 3 past z -326 presses the hidden button (0x804F0334). The game
    // counts a ball beyond half + 2.7 as out (0x804F0098), so the hand may carry it up to half + 2.5.
    // (User, 2026-12-22: "you cannot throw too far to the sides to be able to hit the secret button".)
    constexpr float kRailTop = 2.8f;
    const float handX = wide ? laneHalf + 2.5f : laneHalf - 0.8f;
    // Sideways speed that brings the ball to the middle of the rail and keeps it there (the top is only 1 u wide).
    const auto railVx = [&](float x) { return std::clamp((bt.railX - x) * 0.05f, -0.06f, 0.06f); };
    const uint64_t nowNs = OpenXRReadDriving().published_ns;
    const auto rf = [](uint32_t a) { return Memory::ReadFloat32(a); };
    const auto isBody = [](uint32_t a) {
        return Memory::Read32(a) == 0x806CFE10u && Memory::Read32(a + 4u) == 0x806CFE1Cu &&
               Memory::Read32(a + 0x0Cu) == 0x806CFE2Cu;
    };
    const auto writeBody = [&](const detail::Vec3& p, const detail::Vec3& v) {
        const float f[6] = {p.x, p.y, p.z, v.x, v.y, v.z};
        for (uint32_t i = 0; i < 6u; ++i) {
            Memory::WriteFloat32(bt.body + 0x10u + i * 4u, f[i]);
        }
    };
    // Every rigid body with the ball's vtables. The first throw of run base_1797979172 was missed because the
    // body was looked up near the ball while the game still swung it; now all candidates are kept.
    if (bt.rescan) {
        bt.rescan = false;
        bt.bodyCount = 0u;
        for (uint32_t a = 0x80700000u; a + 0x108u < 0x81800000u && bt.bodyCount < bt.bodies.size(); a += 4u) {
            if (isBody(a)) {
                bt.bodies[bt.bodyCount++] = a;
            }
        }
    }
    // The body the game freed this throw: moving next to the game's ball. Run base_1797979711: in two of four throws
    // the game let go during its own Mii's backswing and flung the ball behind the bowler (game ball at z 36, camera
    // turned round, throw not counted), so during a throw a body moving backwards is taken over too.
    const bool throwing = bt.state == State::Flight || bt.released || bt.gripHeld;
    const auto findFreed = [&]() -> uint32_t {
        for (uint32_t i = 0; i < bt.bodyCount; ++i) {
            const uint32_t a = bt.bodies[i];
            if (!isBody(a)) {
                bt.rescan = true;
                continue;
            }
            const float x = rf(a + 0x10u), y = rf(a + 0x14u), z = rf(a + 0x18u);
            const float vz = rf(a + 0x24u);
            if ((vz < -0.02f || (throwing && vz > 0.02f)) && z > -6.0f && z < 32.0f &&
                std::fabs(x - bt.gamePos.x) + std::fabs(y - bt.gamePos.y) + std::fabs(z - bt.gamePos.z) < 6.0f) {
                return a;
            }
        }
        return 0u;
    };
    const auto enterLane = [&](const char* how) {
        const float gameVz = rf(bt.body + 0x24u);
        writeBody(bt.simPos, bt.simVel);
        bt.state = State::Lane;
        bt.stateNs = nowNs;
        bt.steer = !bt.backward;  // a ball going backwards is the game's from here
        bt.bodyHeld = false;
        std::fprintf(stderr, "[wsr-vr] bwl-throw body 0x%08X takes the ball (%s): game ball=(%.2f,%.2f,%.2f) ours=(%.2f,%.2f,%.2f) "
                             "vel=(%.3f,%.3f,%.3f) u/substep, game vz=%.3f, %.0f ms after launch\n",
                     bt.body, how, bt.gamePos.x, bt.gamePos.y, bt.gamePos.z, bt.simPos.x, bt.simPos.y, bt.simPos.z,
                     bt.simVel.x, bt.simVel.y, bt.simVel.z, gameVz,
                     static_cast<double>(nowNs - std::min(nowNs, bt.releaseNs)) * 1e-6);
    };
    const auto launchBack = [&]() {
        // The hand's own direction and speed, up to 6 m/s: the Miis wait about 5 m behind the foul line.
        const detail::Vec3 v = bt.releaseVelMps;
        const float speed = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        const float k = std::min(1.0f, 6.0f / std::max(speed, 0.1f)) * kLaneUpm * kPerSubstep;
        bt.simPos = {std::clamp(bt.releaseHand.x, -handX, handX), std::clamp(bt.releaseHand.y, kBallR, 20.0f),
                     std::clamp(bt.releaseHand.z, -8.0f, 30.0f)};
        bt.simVel = {v.x * k, v.y * k, v.z * k};
        bt.slope = 0.0f;
        bt.curve = 0.0f;
        bt.railX = 0.0f;
        std::memcpy(bt.ballRot, bt.handRot, sizeof(bt.ballRot));
        bt.simFrame = frame;
        bt.state = State::Flight;
        bt.stateNs = nowNs;
        bt.released = false;
        std::fprintf(stderr, "[wsr-vr] bwl-throw launched backwards from (%.2f,%.2f,%.2f), hand (%.2f,%.2f,%.2f) m/s\n",
                     bt.simPos.x, bt.simPos.y, bt.simPos.z, v.x, v.y, v.z);
    };
    const auto launch = [&]() {
        // Full hand speed (user: "Revert the power decrease"), 2..10.8 m/s.
        const float fwd = std::max(0.0f, -bt.releaseVelMps.z);
        float mps = std::clamp(fwd, 2.0f, 10.8f);
        bt.simPos = {std::clamp(bt.releaseHand.x, -handX, handX), std::clamp(bt.releaseHand.y, kBallR, 14.0f),
                     std::clamp(bt.releaseHand.z, -8.0f, 30.0f)};
        // Aim: the lane is only +-1.6 degrees wide from the foul line, a natural swing is 0..20 off. Straight
        // swings (within 5 degrees) end near the middle; 30 degrees off ends 6 u to the side (gutter at 5.2).
        const float deg = std::atan2(bt.releaseVelMps.x, std::max(fwd, 0.5f)) * 57.2957795f;
        // The aiming line can be turned (user, 2026-12-22: "it ignores the rotation of the line"): the ball runs parallel
        // to it. The headset always faces straight down the lane, so a swing anywhere between straight ahead and along
        // the line counts as on the line; only what goes beyond that turns the ball further.
        const float line = g_bowlLineAngle.load(std::memory_order_relaxed);
        const float lineDeg = line * 57.2957795f;
        const float swingOff = deg - std::clamp(deg, std::min(0.0f, lineDeg), std::max(0.0f, lineDeg));
        const float side = std::copysign(std::clamp((std::fabs(swingOff) - 5.0f) / 25.0f, 0.0f, 1.0f), swingOff);
        // On the 100-pin lane the ball rolls straight down from where it was let go; 30 degrees off = half the half width.
        const float targetX = (wide ? bt.simPos.x + 0.5f * laneHalf * side : 0.35f * bt.simPos.x + 6.0f * side) +
                              std::tan(line) * (bt.simPos.z - kPinsZ);
        bt.slope = (targetX - bt.simPos.x) / (bt.simPos.z - kPinsZ);
        // Curve: nothing under 25 degrees of twist, up to 9 u (90 cm) at the pins from 75 degrees on, at any speed.
        // (Was from 10 degrees; user, run base_1797989173: "It curves even when I throw straight".)
        const float twist = bt.releaseTwistDeg;
        bt.curve = std::copysign(9.0f * std::clamp((std::fabs(twist) - 25.0f) / 50.0f, 0.0f, 1.0f), twist);
        bt.laneZ0 = bt.simPos.z;
        // Let go over a side rail and roughly straight: the ball runs along its top. Slower than about 5.6 m/s it would
        // stop before the far end (v^2 drops 0.028 per 178 u in run base_1797990972).
        const float off = std::fabs(bt.simPos.x) - laneHalf;
        bt.railX = wide && off > -0.9f && off < 2.2f && std::fabs(deg) < 15.0f && std::fabs(lineDeg) < 1.5f
                       ? std::copysign(laneHalf + 0.5f, bt.simPos.x) : 0.0f;
        if (bt.railX != 0.0f) {
            mps = std::max(mps, 6.5f);
            bt.slope = 0.0f;
            bt.curve = 0.0f;
        }
        const float sp = mps * kLaneUpm * kPerSubstep;
        bt.simVel = {sp * bt.slope, std::clamp(bt.releaseVelMps.y, -2.0f, 0.5f) * kLaneUpm * kPerSubstep, -sp};
        if (bt.railX != 0.0f) {
            // Clear the rail's rounded front: at least 0.3 u above its top when passing z -9.
            const float t = std::max((bt.simPos.z + 9.0f) / sp, 4.0f);
            bt.simVel.y = std::max(bt.simVel.y, (kRailTop + kBallR + 0.3f - bt.simPos.y + 0.002f * t * t) / t);
            std::fprintf(stderr, "[wsr-vr] bwl-rail throw along the side rail x %.2f from x %.2f, %.2f m/s\n", bt.railX,
                         bt.simPos.x, mps);
        }
        std::memcpy(bt.ballRot, bt.handRot, sizeof(bt.ballRot));
        bt.simFrame = frame;
        bt.state = State::Flight;
        bt.stateNs = nowNs;
        bt.released = false;
        std::fprintf(stderr, "[wsr-vr] bwl-throw launched from (%.2f,%.2f,%.2f): hand fwd %.2f -> ball %.2f m/s, swing %.1f deg, line %.2f deg, "
                             "x at pins %.2f, twist %.0f deg -> curve %.2f u\n",
                     bt.simPos.x, bt.simPos.y, bt.simPos.z, fwd, mps, deg, lineDeg, targetX, twist, bt.curve);
    };

    if (bt.state == State::Lane) {
        // The analyser is reset (state 2 -> 0) when the next turn starts.
        if (g_bowlSwingState.load(std::memory_order_relaxed) == 0u && nowNs > bt.stateNs + 500000000ull) {
            bt.state = State::InHand;  // the ball is back at the bowler
            bt.released = false;
            bt.bodyHeld = false;
            bt.rescan = true;
        } else if (bt.steer && bt.railX != 0.0f) {
            const float x = rf(bt.body + 0x10u), y = rf(bt.body + 0x14u), z = rf(bt.body + 0x18u);
            const bool fell = z < -12.0f && y < kRailTop + 0.6f;
            if (!isBody(bt.body) || z < -330.0f || fell) {
                bt.steer = false;
                std::fprintf(stderr, "[wsr-vr] bwl-rail end: x=%.2f y=%.2f z=%.2f vz=%.3f (%s)\n", x, y, z,
                             rf(bt.body + 0x24u), fell ? "fell off" : y > 3.0f ? "button height" : "too low for the button");
            } else if (rf(bt.body + 0x24u) < -0.02f) {
                Memory::WriteFloat32(bt.body + 0x1Cu, railVx(x));
            }
        } else if (bt.steer) {
            // The game curves the ball itself: its own throw of run base_1797979172 went from x +2.6 to the left
            // gutter. Hold the line it left the hand on until the pins.
            const float x = rf(bt.body + 0x10u), z = rf(bt.body + 0x18u), vz = rf(bt.body + 0x24u);
            if (!isBody(bt.body) || z < -178.0f || std::fabs(x) > laneHalf) {
                bt.steer = false;
                std::fprintf(stderr, "[wsr-vr] bwl-throw end of the line: x=%.2f z=%.2f vz=%.3f (%.2f m/s)\n", x, z, vz,
                             -vz * 240.0f / kLaneUpm);
            } else if (vz < -0.02f) {
                // Offset from the line = curve * s^2 (s = 0 at the launch, 1 at the pins): bends most near the pins.
                const float len = bt.laneZ0 - kPinsZ;
                const float s = std::clamp((bt.laneZ0 - z) / len, 0.0f, 1.0f);
                Memory::WriteFloat32(bt.body + 0x1Cu, -vz * (bt.slope + 2.0f * bt.curve * s / len));
            }
        }
    }
    if (bt.state == State::InHand) {
        if (!bt.bodyHeld) {
            const uint32_t freed = findFreed();
            if (freed != 0u) {
                bt.body = freed;
                if (bt.gripHeld || bt.released) {
                    bt.bodyHeld = true;
                    bt.holdStartNs = nowNs;
                } else if (bt.releaseNs != 0u && nowNs < bt.releaseNs + 2000000000ull) {
                    bt.bodyHeld = true;  // the game threw on a slow release: launch it from the hand too
                    bt.holdStartNs = nowNs;
                    bt.releaseHand = bt.handWorld;
                    bt.released = true;
                } else {
                    bt.state = State::Lane;  // not our throw
                    bt.stateNs = nowNs;
                    bt.steer = false;
                }
            }
        }
        if (bt.bodyHeld && !bt.released && (!bt.handValid || nowNs > bt.holdStartNs + 3000000000ull)) {
            std::fprintf(stderr, "[wsr-vr] bwl-throw held over 3 s or hand lost: released at 5 m/s\n");
            bt.releaseVelMps = {0.0f, 0.0f, -5.0f};
            bt.backward = false;
            bt.releaseTwistDeg = 0.0f;
            bt.releaseHand = bt.handWorld;
            bt.released = true;
        }
        if (bt.released) {
            if (bt.backward) {
                launchBack();
            } else {
                launch();
            }
            if (bt.bodyHeld) {
                enterLane("held");
            } else {
                g_bowlForceBack.store(bt.backward, std::memory_order_relaxed);
                g_bowlForceThrow.store(true, std::memory_order_release);
            }
        } else if (bt.bodyHeld) {
            writeBody({std::clamp(bt.handWorld.x, -handX, handX), std::clamp(bt.handWorld.y, kBallR, 14.0f),
                       std::clamp(bt.handWorld.z, -8.0f, 30.0f)},
                      {});
        }
    } else if (bt.state == State::Flight) {
        const uint64_t steps = std::min<uint64_t>(frame - bt.simFrame, 6u) * 4u;
        bt.simFrame = frame;
        for (uint64_t i = 0; i < steps; ++i) {
            bt.simVel.y -= 0.004f;  // the game's gravity per substep, from its own ball's fall in the same run
            if (bt.railX != 0.0f) {
                bt.simVel.x = railVx(bt.simPos.x);
            }
            bt.simPos.x += bt.simVel.x;
            bt.simPos.y += bt.simVel.y;
            bt.simPos.z += bt.simVel.z;
            const float floorY = bt.railX != 0.0f && bt.simPos.z < -8.0f ? kRailTop + kBallR : kBallR;
            if (bt.simPos.y < floorY) {
                bt.simPos.y = floorY;
                bt.simVel.y = std::fabs(bt.simVel.y) * 0.18f;
            }
        }
        const uint32_t freed = findFreed();
        if (freed != 0u) {
            bt.body = freed;
            enterLane("flight");
        } else if (nowNs > bt.stateNs + 1500000000ull) {
            std::fprintf(stderr, "[wsr-vr] bwl-throw the game never freed the ball (game ball=(%.2f,%.2f,%.2f)): back in the hand\n",
                         bt.gamePos.x, bt.gamePos.y, bt.gamePos.z);
            bt.state = State::InHand;
        }
    }

    // Keep B pressed for the game after our launch until its analyser has thrown (a quick swing can end before it
    // even started: it needs B to leave state 0).
    g_bowlHoldB.store(bt.state == State::Flight && g_bowlForceThrow.load(std::memory_order_relaxed),
                      std::memory_order_relaxed);
    if (bt.state != State::Flight) {
        g_bowlForceThrow.store(false, std::memory_order_relaxed);
    }

    // Draw: in the hand (while the game's ball is at the bowler), in our flight, and on the frame the body takes
    // over (the model shows the body one frame late).
    detail::Vec3 p{};
    const float* r = bt.ballRot;
    bool draw = false;
    if (bt.state == State::InHand && bt.handValid && bt.gamePos.z > -6.0f) {
        p = bt.handWorld;
        p.y = std::max(p.y, kBallR);
        r = bt.handRot;
        draw = true;
    } else if (bt.state == State::Flight || (bt.state == State::Lane && (bt.steer || bt.backward) && bt.stateNs == nowNs)) {
        p = bt.simPos;
        draw = true;
    }
    bt.drawn = draw;
    bt.hasWritten = draw;
    if (!draw) {
        return;
    }
    bt.drawnFrame = frame;
    const Mtx34 world{r[0], r[1], r[2], p.x, r[3], r[4], r[5], p.y, r[6], r[7], r[8], p.z};
    Mtx34 local = world;
    if (parentMtxAddr != 0u && Memory::Contains(parentMtxAddr, 48u)) {
        Mtx34 parent{};
        for (uint32_t i = 0; i < 12u; ++i) {
            parent[i] = Memory::ReadFloat32(parentMtxAddr + i * 4u);
        }
        Mtx34 inv{};
        if (InvertAffineMtx34(parent, inv)) {
            local = MulMtx34(inv, world);
        }
    }
    for (uint32_t i = 0; i < 12u; ++i) {
        Memory::WriteFloat32(scnMdlAddr + 0x0Cu + i * 4u, local[i]);
        Memory::WriteFloat32(scnMdlAddr + 0x3Cu + i * 4u, world[i]);
    }
    bt.written = {local[3], local[7], local[11]};
}

}  // namespace mkw::vr
