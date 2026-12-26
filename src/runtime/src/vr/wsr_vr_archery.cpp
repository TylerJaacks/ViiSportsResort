// SPDX-License-Identifier: GPL-3.0-or-later
//
// Archery (scene 6, ArcScene): the bow in the left hand, the string and arrow in the right.
// Addresses: NOTES.md.
//
// The game's own shot sequence stays in charge. It wants A held (bow up), then Z held as well (string drawn), and
// shoots when Z is let go. The bridge presses those from what the hands do (WsrVRArcButtons), and the held arrow's
// pose, from which the game takes its aim point and the shot's direction, is built from the two hands.

#include "vr/mkw_vr_policy.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/openxr_driving.h"
#include "vr/wsr_vr_scene.h"
#include "wsr_vr_archery.h"
#include "wsr_vr_policy_internal.h"

#include <aurora/aurora.h>
#include <aurora/gfx.h>

#include "guest_function_imports.h"
#include "hle_stubs.h"
#include "memory.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>

namespace mkw::vr {

ArcState g_arc{};

namespace {

using detail::Vec3;
using Clock = std::chrono::steady_clock;

constexpr uint32_t kSequenceMgr = 0x806F621Cu;  // ArcScene's SequenceMgr*
constexpr uint32_t kAvatarMgr = 0x806F6210u;    // AvatarMgr*, +0x54 the archer whose turn it is
constexpr uint32_t kTargetMgr = 0x806F61FCu;    // TargetMgr*
constexpr uint32_t kPhysics = 0x806F61F0u;      // its +0xBC: the world position of the physics origin
constexpr uint32_t kNockOffset = 0x807D5630u;   // 3x4 matrix: the arrow's tail in the right finger bone
constexpr uint32_t kRestOffset = 0x807D55D8u;   // 3 floats: the bow point in the left wrist bone
constexpr uint32_t kBoneFingerR = 16u, kBoneWristL = 6u;
constexpr int32_t kSeqWait = 2, kSeqDraw = 4;
// A 10 is replayed: in state 7, or in 8 when it is the third 10 of the stage (0x8056C3E8).
constexpr bool IsReplay(int32_t seq) { return seq == 7 || seq == 8; }

// The bow model (WS2_arc_archery) in its skl_root frame: units of the model, +Z to the target, +Y the upper limb.
constexpr Mtx34 kRootInModel{-0.421f, -0.199f, 0.885f, 0.9f, -0.041f, 0.979f, 0.201f, 0.86f, -0.906f, 0.048f, -0.42f, 0.21f};
constexpr Vec3 kGrip{-0.03f, -0.6f, -0.4f};     // middle of the handle (mesh mt_remocon)
constexpr Vec3 kLimbTop{0.0f, 7.79f, -1.87f}, kLimbBottom{0.0f, -7.79f, -1.87f};
constexpr Vec3 kArrowRest{0.0f, 0.42f, 0.0f};  // on the shelf above the handle (y 0.33), left of the riser (x < -0.16)
constexpr float kStringRestZ = -1.87f;
constexpr float kArrowLength = 7.2f;      // tail to tip, as the game's update has it
constexpr float kMaxDraw = 4.6f;          // the arrow (7.18 long) still reaches past the bow
constexpr float kGrabM = 0.28f;           // string hand to the string
constexpr float kMinDrawM = 0.15f;        // let go before this: no shot
constexpr float kBowPitchRad = 0.26f;     // a fist's grip leans forward of upright by about this much
constexpr float kSteadyTau = 0.14f;       // seconds: aim steadying for a hand that holds still ...
constexpr float kSteadyRad = 0.06f;       // ... fading to none for an aim this far off
constexpr float kReleaseBackS = 0.07f;    // opening the fingers moves the hand: the shot uses the aim from before

Vec3 Add(const Vec3& a, const Vec3& b, float k = 1.0f) { return {a.x + b.x * k, a.y + b.y * k, a.z + b.z * k}; }
float Dist(const Vec3& a, const Vec3& b) {
    const Vec3 d = Add(a, b, -1.0f);
    return std::sqrt(detail::Dot(d, d));
}
bool Finite(const Vec3& v) {
    return detail::IsFiniteFloat(&v.x) && detail::IsFiniteFloat(&v.y) && detail::IsFiniteFloat(&v.z);
}
Vec3 ReadVec(uint32_t a) {
    return {Memory::ReadFloat32(a), Memory::ReadFloat32(a + 4u), Memory::ReadFloat32(a + 8u)};
}
void WriteVec(uint32_t a, const Vec3& v) {
    Memory::WriteFloat32(a, v.x);
    Memory::WriteFloat32(a + 4u, v.y);
    Memory::WriteFloat32(a + 8u, v.z);
}
// Columns x, y, z and a translation.
Mtx34 FromAxes(const Vec3& x, const Vec3& y, const Vec3& z, const Vec3& t) {
    return {x.x, y.x, z.x, t.x, x.y, y.y, z.y, t.y, x.z, y.z, z.z, t.z};
}
Vec3 Column(const Mtx34& m, int c) { return {m[c], m[4 + c], m[8 + c]}; }

bool FirstPersonLocked() {
    return g_wsrSceneId.load(std::memory_order_acquire) == 6 && g_arc.hasRigPose &&
           g_policy.camera_mode == CameraMode::FirstPerson &&
           SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace;
}

int32_t SequenceState() {
    const uint32_t seq = Memory::Read32(kSequenceMgr);
    // State machine at +0x128; its current state is at +4 (0x80345A38).
    return seq != 0u && Memory::Contains(seq, 0x130u) ? static_cast<int32_t>(Memory::Read32(seq + 0x12Cu)) : -1;
}

// The state machine's frame counter (+0x128 + 0x10), zero on a new state and counted up by its update 0x80568E44.
uint32_t SequenceTick() {
    const uint32_t seq = Memory::Read32(kSequenceMgr);
    return seq != 0u && Memory::Contains(seq, 0x13Cu) ? Memory::Read32(seq + 0x138u) : 0u;
}

bool PhysicsOrigin(Vec3& out) {
    const uint32_t physics = Memory::Read32(kPhysics);
    if (physics == 0u || !Memory::Contains(physics, 0xC8u)) {
        return false;
    }
    out = ReadVec(physics + 0xBCu);
    return Finite(out);
}

// The current target in the world: 0x8055F67C's position (as the launch and the arrow read it, relative to the
// physics origin) of TargetMgr's current entry.
bool TargetWorld(Vec3& out) {
    const uint32_t mgr = Memory::Read32(kTargetMgr);
    if (mgr == 0u || !Memory::Contains(mgr, 0x30u)) {
        return false;
    }
    const uint32_t target = Memory::Read32(mgr + 0x18u) + Memory::Read32(mgr + 0x2Cu) * 0x338u;
    if (!Memory::Contains(target, 0x1ECu)) {
        return false;
    }
    const uint32_t body = Memory::Read32(target + 0x1E8u);
    Vec3 origin{};
    if (body == 0u || !Memory::Contains(body, 0x14u) || !PhysicsOrigin(origin)) {
        return false;
    }
    out = Add(ReadVec(body + 8u), origin);
    return Finite(out);
}

// Places the bow and the arrow from the controllers.
bool PoseFromHandsLocked(const DrivingSnapshot& driving) {
    auto& ar = g_arc;
    if (!driving.hands[0].grip_valid || !driving.hands[1].grip_valid || ar.upm <= 0.1f) {
        return false;
    }
    const float c = std::cos(ar.stanceYaw), s = std::sin(ar.stanceYaw);
    const Mtx34 worldFromSeat{c, 0.0f, s, ar.lastEyePos.x, 0.0f, 1.0f, 0.0f, ar.lastEyePos.y, -s, 0.0f, c, ar.lastEyePos.z};
    const auto hand = [&](int i) {
        Mtx34 seat = driving.hands[i].seat_from_grip;
        seat[3] *= ar.upm;
        seat[7] *= ar.upm;
        seat[11] *= ar.upm;
        return MulMtx34(worldFromSeat, seat);
    };
    const Mtx34 bowHand = hand(0), stringHand = hand(1);
    const Vec3 bowPos = Column(bowHand, 3), stringPos = Column(stringHand, 3);
    // Around an upright grip the thumb side (-Z) is up and the knuckles' side (-Y) is forward.
    const Vec3 gripUp = Add({}, Column(bowHand, 2), -1.0f), gripFwd = Add({}, Column(bowHand, 1), -1.0f);
    const float cp = std::cos(kBowPitchRad), sp = std::sin(kBowPitchRad);
    Vec3 fwd = Add(Add({}, gripFwd, cp), gripUp, sp);
    const Vec3 upHint = Add(Add({}, gripUp, cp), gripFwd, -sp);
    const float k = std::clamp(ar.bowScale, 0.3f, 3.0f);
    Mtx34 root{};
    const auto build = [&]() {
        if (!detail::Normalize(fwd)) {
            return false;
        }
        Vec3 x = detail::Cross(upHint, fwd);
        if (!detail::Normalize(x)) {
            return false;
        }
        const Vec3 y = detail::Cross(fwd, x);
        root = FromAxes(x, y, fwd, {});
        const Vec3 g = detail::TransformDirection(root, kGrip);
        root[3] = bowPos.x - g.x * k;
        root[7] = bowPos.y - g.y * k;
        root[11] = bowPos.z - g.z * k;
        return true;
    };
    if (!build()) {
        return false;
    }
    const auto at = [&](const Vec3& p) { return detail::TransformPoint(root, p.x * k, p.y * k, p.z * k); };
    if (ar.stringHeld) {
        // The arrow lies from the string hand over the bow; the bow turns with it about the bow hand.
        for (int i = 0; i < 4; ++i) {
            Vec3 along = Add(at(kArrowRest), stringPos, -1.0f);
            const float len = std::sqrt(detail::Dot(along, along));
            if (len < 0.5f * k || detail::Dot(along, fwd) <= 0.0f) {
                break;  // hand level with or ahead of the bow: keep the bow's own direction
            }
            fwd = along;
            if (!build()) {
                return false;
            }
        }
    }
    const auto now = Clock::now();
    if (ar.stringHeld) {
        const Vec3 off = Add(fwd, ar.fwd, -1.0f);
        const float tau = kSteadyTau * std::clamp(1.0f - std::sqrt(detail::Dot(off, off)) / kSteadyRad, 0.0f, 1.0f);
        if (ar.aimValid && tau > 0.001f) {
            const float dt = std::chrono::duration<float>(now - ar.aimAt).count();
            fwd = Add(ar.fwd, off, 1.0f - std::exp(-dt / tau));
            if (!build()) {
                return false;
            }
        }
    }
    ar.aimValid = ar.stringHeld;
    ar.aimAt = now;
    const Vec3 rest = at(kArrowRest);
    float back = -kStringRestZ;
    if (ar.stringHeld) {
        back = std::clamp(detail::Dot(Add(rest, stringPos, -1.0f), fwd) / k, -kStringRestZ, -kStringRestZ + kMaxDraw);
    }
    ar.bowRoot = root;
    ar.bowX = Column(root, 0);
    ar.fwd = fwd;
    ar.nock = Add(rest, fwd, -back * k);
    ar.drawM = (back + kStringRestZ) * k / ar.upm;
    ar.poseValid = true;
    ar.poseFrame = g_policy.guest_frame_counter;
    if (ar.stringHeld) {
        ar.aims[ar.aimCount++ % std::size(ar.aims)] = {now, ar.bowRoot, ar.bowX, ar.fwd, ar.nock, ar.drawM};
    } else {
        ar.aimCount = 0u;
    }
    return Finite(ar.nock) && Finite(fwd);
}

// Goes back to the aim from kReleaseBackS ago.
void TakeReleaseAimLocked(Clock::time_point now) {
    auto& ar = g_arc;
    const uint32_t kept = std::min<uint32_t>(ar.aimCount, static_cast<uint32_t>(std::size(ar.aims)));
    for (uint32_t i = 1u; i <= kept; ++i) {
        const ArcState::Aim& a = ar.aims[(ar.aimCount - i) % std::size(ar.aims)];
        if (std::chrono::duration<float>(now - a.at).count() >= kReleaseBackS) {
            if (a.drawM >= kMinDrawM) {
                ar.bowRoot = a.root;
                ar.bowX = a.x;
                ar.fwd = a.fwd;
                ar.nock = a.nock;
                ar.drawM = a.drawM;
            }
            return;
        }
    }
}

// A for the bow, held up as long as there is an arrow to shoot. In state 2 the game may want a new press, so A is let go
// for 6 frames in every 40 there. The clock is not the state's: the game sees A a frame late, so letting go on each new
// state made it jump between 2 and 3.
bool AutoRaiseLocked(int32_t seq) {
    auto& ar = g_arc;
    const uint64_t frame = g_policy.guest_frame_counter;
    const uint64_t since = frame - ar.autoAFrame;
    if (seq == kSeqWait ? since >= (ar.autoA ? 34u : 6u) : ar.autoA != (seq > kSeqWait && seq <= kSeqDraw)) {
        ar.autoA = !ar.autoA;
        ar.autoAFrame = frame;
    }
    return ar.autoA;
}

bool PoseLiveLocked() { return g_arc.poseValid && g_policy.guest_frame_counter - g_arc.poseFrame <= 3u; }

}  // namespace

bool WsrVRArcFirstPersonActive() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    return FirstPersonLocked();
}

// Once per read of the remote (guest thread): follows the hands and says which of A and Z the shot needs now.
// `grab` is the string hand's trigger or grip. False when the bow is not in the player's hands.
bool WsrVRArcButtons(bool grab, bool& pressA, bool& pressZ) noexcept {
    const DrivingSnapshot driving = OpenXRReadDriving();
    const int32_t seq = SequenceState();
    const uint32_t tick = SequenceTick();
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& ar = g_arc;
    pressA = pressZ = false;
    if (!FirstPersonLocked()) {
        ar.stringHeld = ar.loosing = ar.zDropped = ar.launched = false;
        ar.poseValid = false;
        return false;
    }
    if (seq != ar.loggedSeqState) {
        if (IsReplay(seq) || IsReplay(ar.loggedSeqState)) {
            ar.launched = false;
        }
        std::fprintf(stderr, "[wsr-vr] arc sequence state %d -> %d (string=%d loosing=%d draw=%.2f m)\n", ar.loggedSeqState,
                     seq, ar.stringHeld ? 1 : 0, ar.loosing ? 1 : 0, ar.drawM);
        ar.loggedSeqState = seq;
    }
    if (tick != ar.seqTick) {
        ar.seqTick = tick;
        ar.seqTickFrame = g_policy.guest_frame_counter;
    }
    const bool running = g_policy.guest_frame_counter - ar.seqTickFrame <= 5u;
    if (running != ar.seqRunning) {
        ar.seqRunning = running;
        std::fprintf(stderr, "[wsr-vr] arc sequence %s in state %d\n", running ? "runs" : "stands still (paused)", seq);
    }
    if (!running) {
        // Paused: every button is the player's own again.
        ar.stringHeld = ar.loosing = ar.zDropped = ar.launched = false;
        PoseFromHandsLocked(driving);
        return false;
    }
    const auto now = Clock::now();
    if (IsReplay(seq) && ar.shotValid) {
        // The replay flies the recorded arrow again: the bow is where it was for that shot. The player's A skips it.
        ar.stringHeld = ar.loosing = ar.zDropped = false;
        ar.bowRoot = ar.shot.root;
        ar.bowX = ar.shot.x;
        ar.fwd = ar.shot.fwd;
        ar.nock = ar.shot.nock;
        ar.drawM = ar.shot.drawM;
        ar.poseValid = true;
        ar.poseFrame = g_policy.guest_frame_counter;
        return true;
    }
    const bool arrowHeld = ar.heldArrow != 0u && g_policy.guest_frame_counter - ar.heldFrame <= 10u;
    if (ar.loosing) {
        // The arrow keeps its aim while the game catches up: it only draws about 0.6 s after A.
        const float waited = std::chrono::duration<float>(now - ar.loosedAt).count();
        if (!ar.zDropped && (seq == kSeqDraw || waited > 2.5f)) {
            ar.zDropped = true;
            ar.zDroppedAt = now;
        }
        pressA = seq != kSeqWait || AutoRaiseLocked(seq);
        pressZ = !ar.zDropped;
        ar.poseFrame = g_policy.guest_frame_counter;
        if (ar.launched) {
            PoseFromHandsLocked(driving);
        }
        if (ar.zDropped && std::chrono::duration<float>(now - ar.zDroppedAt).count() > 0.5f) {
            ar.loosing = ar.zDropped = ar.launched = false;
            pressA = false;
        }
        return true;
    }
    const bool wasHeld = ar.stringHeld;
    if (!PoseFromHandsLocked(driving)) {
        ar.stringHeld = false;
        return false;
    }
    if (!arrowHeld) {
        ar.stringHeld = false;
        return false;
    }
    const Vec3 stringRest = detail::TransformPoint(ar.bowRoot, 0.0f, kArrowRest.y * ar.bowScale, kStringRestZ * ar.bowScale);
    const auto& g = driving.hands[1].seat_from_grip;
    const float c = std::cos(ar.stanceYaw), s = std::sin(ar.stanceYaw);
    const Vec3 stringHand{ar.lastEyePos.x + (c * g[3] + s * g[11]) * ar.upm, ar.lastEyePos.y + g[7] * ar.upm,
                          ar.lastEyePos.z + (c * g[11] - s * g[3]) * ar.upm};
    const float reach = Dist(stringHand, stringRest) / ar.upm;
    static bool s_grabPrev = false;
    if (!wasHeld && grab && !s_grabPrev && reach < kGrabM) {
        ar.stringHeld = true;
        std::fprintf(stderr, "[wsr-vr] arc string taken at %.2f m, sequence state %d\n", reach, seq);
    } else if (wasHeld && !grab) {
        ar.stringHeld = false;
        if (ar.drawM >= kMinDrawM) {
            TakeReleaseAimLocked(now);
            ar.loosing = true;
            ar.zDropped = ar.launched = false;
            ar.loosedAt = now;
        }
        std::fprintf(stderr, "[wsr-vr] arc string let go, draw %.2f m, sequence state %d, fwd=(%.3f,%.3f,%.3f)%s\n", ar.drawM,
                     seq, ar.fwd.x, ar.fwd.y, ar.fwd.z, ar.loosing ? "" : " -- too short, no shot");
    }
    s_grabPrev = grab;
    pressA = AutoRaiseLocked(seq);
    pressZ = (ar.stringHeld && ar.drawM >= 0.5f * kMinDrawM) || ar.loosing;
    return true;
}

void ArcObservePosture(uint32_t scnMdlAddr, uint32_t resMdl, uint32_t parentMtxAddr) noexcept {
    if (!Memory::Contains(scnMdlAddr, 0xECu) || !Memory::Contains(resMdl, 0x8Cu)) {
        return;
    }
    char name[48]{};
    ReadResMdlName(resMdl, name, sizeof(name));
    Mtx34 m{};
    for (uint32_t i = 0; i < 12u; ++i) {
        m[i] = Memory::ReadFloat32(scnMdlAddr + 0x3Cu + i * 4u);
        if (!detail::IsFiniteFloat(&m[i])) {
            return;
        }
    }
    const Vec3 pos = Column(m, 3);
    const float scale = std::sqrt(m[0] * m[0] + m[4] * m[4] + m[8] * m[8]);
    int hide = 0;  // 1 hide, -1 show
    bool poseBow = false;
    Mtx34 bowWorld{};
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& ar = g_arc;
        const bool firstPerson = FirstPersonLocked();
        bool known = false;
        for (uint32_t i = 0; i < ar.seenCount && !known; ++i) {
            known = std::strncmp(ar.seenNames[i], name, sizeof(name)) == 0;
        }
        if (!known && ar.seenCount < 60u) {
            std::memcpy(ar.seenNames[ar.seenCount++], name, sizeof(name));
            std::fprintf(stderr, "[wsr-vr] arc-census mdl=0x%08X name=%s pos=(%.2f,%.2f,%.2f) scale=%.2f flags=0x%08X\n",
                         scnMdlAddr, name[0] ? name : "?", pos.x, pos.y, pos.z, scale, Memory::Read32(scnMdlAddr + 0xCCu));
        }
        const auto nearArcher = [&](float radius) {
            const Vec3& ref = ar.avatarPos;
            return ar.hasAvatar && (pos.x - ref.x) * (pos.x - ref.x) + (pos.z - ref.z) * (pos.z - ref.z) < radius * radius;
        };
        if (std::strncmp(name, "WS2_ava", 7) == 0) {
            const uint32_t serial = g_blinkSceneSerial.load(std::memory_order_acquire);
            bool take = !ar.hasAvatar || ar.avatarMdl == scnMdlAddr || ar.avatarSerial != serial;
            if (ar.hasWrist) {
                const auto away = [&](const Vec3& p) {
                    return (p.x - ar.wristPos.x) * (p.x - ar.wristPos.x) + (p.z - ar.wristPos.z) * (p.z - ar.wristPos.z);
                };
                take = ar.avatarMdl == scnMdlAddr || !ar.hasAvatar || ar.avatarSerial != serial ||
                       away(pos) + 1.0f < away(ar.avatarPos);
            }
            // As in Frisbee Golf, a Mii at the map's centre has not been placed yet.
            if (std::fabs(pos.x) < 0.1f && std::fabs(pos.z) < 0.1f && !ar.hasWrist) {
                take = false;
            }
            if (take) {
                ar.hasAvatar = true;
                ar.avatarSerial = serial;
                ar.avatarMdl = scnMdlAddr;
                ar.avatarPos = pos;
                if (scale > 0.2f && scale < 5.0f) {
                    ar.avatarScale = scale;
                }
                hide = firstPerson ? 1 : -1;
            }
        } else if (std::strncmp(name, "WS2_arc_quiver", 14) == 0) {
            if (nearArcher(10.0f)) {
                hide = firstPerson ? 1 : -1;
            }
        } else if (std::strncmp(name, "WS2_arc_archery", 15) == 0) {
            if (scale > 0.2f && scale < 5.0f && !(firstPerson && PoseLiveLocked())) {
                ar.bowScale = scale;
            }
            if (firstPerson && PoseLiveLocked() && nearArcher(25.0f)) {
                poseBow = true;
                Mtx34 root = ar.bowRoot;
                for (int r = 0; r < 3; ++r) {
                    for (int col = 0; col < 3; ++col) {
                        root[r * 4 + col] *= ar.bowScale;
                    }
                }
                bowWorld = MulMtx34(root, InvertRigidMtx34(kRootInModel));
            }
        }
    }
    if (poseBow) {
        Mtx34 local = bowWorld;
        if (parentMtxAddr != 0u && Memory::Contains(parentMtxAddr, 48u)) {
            Mtx34 parent{}, inv{};
            for (uint32_t i = 0; i < 12u; ++i) {
                parent[i] = Memory::ReadFloat32(parentMtxAddr + i * 4u);
            }
            if (InvertAffineMtx34(parent, inv)) {
                local = MulMtx34(inv, bowWorld);
            }
        }
        for (uint32_t i = 0; i < 12u; ++i) {
            Memory::WriteFloat32(scnMdlAddr + 0x0Cu + i * 4u, local[i]);
            Memory::WriteFloat32(scnMdlAddr + 0x3Cu + i * 4u, bowWorld[i]);
        }
    }
    if (hide != 0) {
        constexpr uint32_t kDisableDrawMask = (1u << 5) | (1u << 6);
        const uint32_t f = Memory::Read32(scnMdlAddr + 0xCCu);
        Memory::Write32(scnMdlAddr + 0xCCu, hide > 0 ? (f | kDisableDrawMask) : (f & ~kDisableDrawMask));
    }
}

bool ArcAnchorLocked(Mtx34& viewFromWorld, float& unitsPerMeter) noexcept {
    auto& ar = g_arc;
    if (!ar.hasAvatar) {
        return false;
    }
    constexpr float kRelockDist = 0.5f, kSettleDist = 0.1f, kEyeHeight = 12.0f;
    constexpr uint64_t kPlaceFrames = 6;
    const auto wrap = [](float a) { return std::remainder(a, 6.2831853f); };
    const auto now = Clock::now();
    Vec3 target{};
    bool fromTarget = false;
    if (TargetWorld(target)) {
        const float dx = target.x - ar.avatarPos.x, dz = target.z - ar.avatarPos.z;
        if (dx * dx + dz * dz > 20.0f * 20.0f) {
            ar.targetYaw = std::atan2(-dx, -dz);
            ar.hasTargetYaw = fromTarget = true;
        }
    }
    if (!fromTarget && !ar.hasTargetYaw) {
        // No target yet: as the game's camera looks.
        const auto& v = g_policy.last_scene_view;
        ar.targetYaw = std::atan2(v[8], v[10]);
    }
    const uint32_t serial = g_blinkSceneSerial.load(std::memory_order_acquire);
    if (ar.stableSerial != ar.avatarSerial || Dist(ar.avatarPos, ar.stableRef) > kSettleDist ||
        std::fabs(wrap(ar.targetYaw - ar.stableYawRef)) > 0.03f) {
        ar.stableRef = ar.avatarPos;
        ar.stableYawRef = ar.targetYaw;
        ar.stableSince = now;
        ar.stableFrame = g_policy.guest_frame_counter;
        ar.stableSerial = ar.avatarSerial;
    }
    const bool settled = now - ar.stableSince >= std::chrono::milliseconds(400);
    const bool placed = ar.placedSerial == serial;
    const bool place = !placed && ar.avatarSerial == serial && g_policy.guest_frame_counter - ar.stableFrame >= kPlaceFrames;
    // Moving targets: the player only turns when the archer has moved to a new spot or the target is somewhere else.
    if (place || (placed && settled && !ar.stringHeld && !ar.loosing &&
                  (Dist(ar.avatarPos, ar.stancePos) > kRelockDist || std::fabs(wrap(ar.targetYaw - ar.stanceYaw)) > 0.35f))) {
        ar.stancePos = ar.avatarPos;
        ar.stanceYaw = ar.targetYaw;
        ar.placedSerial = serial;
        ar.hasStance = true;
        g_blinkStanceSerial.fetch_add(1u, std::memory_order_acq_rel);
        const auto& v = g_policy.last_scene_view;
        std::fprintf(stderr,
                     "[wsr-vr] arc stance lock pos=(%.2f,%.2f,%.2f) yaw=%.2f (game camera %.2f, target %s (%.1f,%.1f,%.1f)) "
                     "scale=%.2f\n",
                     ar.stancePos.x, ar.stancePos.y, ar.stancePos.z, ar.stanceYaw, std::atan2(v[8], v[10]),
                     fromTarget ? "at" : "none", target.x, target.y, target.z, ar.avatarScale);
    }
    if (!ar.hasStance) {
        return false;
    }
    const DrivingSnapshot hs = OpenXRReadDriving();
    if (hs.head_tracked && hs.head_floor_valid) {
        const float originM = hs.head_floor_height - hs.seat_from_head[7];
        if (detail::IsFiniteFloat(&originM) && originM > 0.3f && originM < 3.5f) {
            if (!ar.hasPlayerEye) {
                ar.hasPlayerEye = true;
                if (originM >= 1.20f && originM <= 2.05f) {
                    ar.playerEyeM = originM;
                }
            }
            if (!ar.hasOriginRef || std::fabs(originM - ar.originRefM) > 0.8f) {
                ar.originRefM = originM;
                ar.hasOriginRef = true;
                ar.eyeDropM = 0.0f;
            }
            const float drop = originM - ar.originRefM;
            ar.eyeDropM = std::fabs(drop - ar.eyeDropM) > 0.05f ? drop : ar.eyeDropM + (drop - ar.eyeDropM) * 0.1f;
        }
    }
    const float eyeH = kEyeHeight * std::clamp(ar.avatarScale, 0.5f, 5.0f);
    ar.upm = eyeH / ar.playerEyeM;
    ar.lastEyePos = {ar.stancePos.x, ar.stancePos.y + eyeH + ar.eyeDropM * ar.upm, ar.stancePos.z};
    ar.hasRigPose = true;
    const Vec3& e = ar.lastEyePos;
    const float c = std::cos(ar.stanceYaw), s = std::sin(ar.stanceYaw);
    viewFromWorld = {c, 0.0f, -s, -(c * e.x - s * e.z), 0.0f, 1.0f, 0.0f, -e.y, s, 0.0f, c, -(s * e.x + c * e.z)};
    unitsPerMeter = ar.upm;
    return true;
}

// Where the arrow points at the target's distance, without the drop.
bool AimPointLocked(const Vec3& target, Vec3& out) {
    const auto& ar = g_arc;
    Vec3 toward = Add(target, ar.nock, -1.0f);
    toward.y = 0.0f;
    if (!detail::Normalize(toward)) {
        return false;
    }
    const float along = detail::Dot(ar.fwd, toward);
    if (along < 0.1f) {
        return false;
    }
    out = Add(ar.nock, ar.fwd, detail::Dot(Add(target, ar.nock, -1.0f), toward) / along);
    return Finite(out);
}

// While the bow is drawn, a ring at the target's distance shows where the arrow points; the arrow comes down below it.
void ArcPublishAimRingLocked(bool immersive) noexcept {
    constexpr uint32_t kChannel = 2u;
    constexpr uint32_t kSegments = 24u;
    static bool s_shown = false;
    const auto& ar = g_arc;
    Vec3 target{}, aim{};
    if (immersive && FirstPersonLocked() && PoseLiveLocked() && ar.upm > 0.1f && ar.stringHeld && ar.drawM >= kMinDrawM &&
        TargetWorld(target) && AimPointLocked(target, aim)) {
        const float c = std::cos(ar.stanceYaw), s = std::sin(ar.stanceYaw);
        const auto seat = [&](const Vec3& w, float* out) {
            const Vec3 d = Add(w, ar.lastEyePos, -1.0f);
            out[0] = (c * d.x - s * d.z) / ar.upm;
            out[1] = d.y / ar.upm;
            out[2] = (s * d.x + c * d.z) / ar.upm;
        };
        Vec3 sight = Add(aim, ar.lastEyePos, -1.0f);
        const float dist = std::sqrt(detail::Dot(sight, sight));
        Vec3 side = detail::Cross(sight, {0.0f, 1.0f, 0.0f});
        if (dist > 10.0f && detail::Normalize(sight) && detail::Normalize(side)) {
            // A little in front of the board, on the same line of sight.
            const float at = dist * 0.94f, radius = 0.012f * at;
            const Vec3 middle = Add(ar.lastEyePos, sight, at), up = detail::Cross(side, sight);
            float ring[kSegments * 6u], cols[kSegments * 4u];
            for (uint32_t i = 0; i < kSegments; ++i) {
                for (uint32_t end = 0; end < 2u; ++end) {
                    const float a = 6.2831853f * static_cast<float>(i + end) / static_cast<float>(kSegments);
                    seat(Add(Add(middle, side, radius * std::cos(a)), up, radius * std::sin(a)), &ring[i * 6u + end * 3u]);
                }
                const float col[4] = {1.0f, 1.0f, 1.0f, 0.95f};
                std::memcpy(&cols[i * 4u], col, sizeof(col));
            }
            aurora_set_stereo_guide_ribbons(kChannel, ring, cols, kSegments, 0.0012f * at / ar.upm,
                                            AURORA_GUIDE_TUBE | AURORA_GUIDE_TRANSLUCENT);
            s_shown = true;
            return;
        }
    }
    if (s_shown) {
        aurora_set_stereo_guide_ribbons(kChannel, nullptr, nullptr, 0u, 0.0f, 0u);
        s_shown = false;
    }
}

// The bowstring 0x80566EB4(archer), through the archer's vtable: drawn in world space from +0x240 (upper limb) over +0x24C
// (the nock) to +0x258 (lower limb), which follow the Mii. For the draw they are those of the bow in the hands.
void ArcStringDraw(CpuContext* ctx, void (*original)(CpuContext*)) {
    const uint32_t archer = ctx->gpr[3];
    Vec3 points[3]{};
    bool ours = false;
    if (WsrVRCurrentSceneId() == 6 && MkwVRPolicySessionActive() && Memory::Contains(archer, 0x264u)) {
        const uint32_t mgr = Memory::Read32(kAvatarMgr);
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        const auto& ar = g_arc;
        if (mgr != 0u && Memory::Contains(mgr, 0x58u) && Memory::Read32(archer + 0x10u) == Memory::Read32(mgr + 0x54u) &&
            FirstPersonLocked() && PoseLiveLocked()) {
            const float k = ar.bowScale;
            points[0] = detail::TransformPoint(ar.bowRoot, kLimbTop.x * k, kLimbTop.y * k, kLimbTop.z * k);
            points[2] = detail::TransformPoint(ar.bowRoot, kLimbBottom.x * k, kLimbBottom.y * k, kLimbBottom.z * k);
            // Once the arrow is gone the string is straight again.
            const bool arrowOn = g_policy.guest_frame_counter - ar.heldFrame <= 10u && !ar.launched;
            points[1] = arrowOn ? ar.nock : Add(Add({}, points[0], 0.5f), points[2], 0.5f);
            ours = Finite(points[0]) && Finite(points[1]) && Finite(points[2]);
        }
    }
    if (!ours) {
        original(ctx);
        return;
    }
    uint32_t saved[9];
    for (uint32_t i = 0; i < 9u; ++i) {
        saved[i] = Memory::Read32(archer + 0x240u + i * 4u);
    }
    for (uint32_t i = 0; i < 3u; ++i) {
        WriteVec(archer + 0x240u + i * 12u, points[i]);
    }
    original(ctx);
    for (uint32_t i = 0; i < 9u; ++i) {
        Memory::Write32(archer + 0x240u + i * 4u, saved[i]);
    }
}

namespace {

struct ShotPose {
    Vec3 x, fwd, nock;
};
bool ShotPoseFor(ShotPose& out) {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (!FirstPersonLocked() || !PoseLiveLocked()) {
        return false;
    }
    out = {g_arc.bowX, g_arc.fwd, g_arc.nock};
    return true;
}

// The bone's matrix in the avatar's model (0x80564FC0).
uint32_t BoneMtx(CpuContext* ctx, uint32_t avatar, uint32_t bone) {
    const CpuContext saved = *ctx;
    ctx->gpr[3] = avatar;
    ctx->gpr[4] = bone;
    MKW_GUEST_FUNC(80564FC0)(ctx);
    const uint32_t mtx = ctx->gpr[3];
    *ctx = saved;
    return mtx != 0u && Memory::Contains(mtx, 48u) ? mtx : 0u;
}

}  // namespace

// Arrow update 0x80550EC8(arrow). While the arrow is held (+0xC4 bit 0) and posed (bit 1), the game takes its tail
// from the right finger bone and its direction from there to a point at the left wrist bone, and works out the aim
// point from both. The two bones hold the player's hands for that call.
void ArcArrowUpdate(CpuContext* ctx, void (*original)(CpuContext*)) {
    const uint32_t arrow = ctx->gpr[3];
    if (WsrVRCurrentSceneId() != 6 || !MkwVRPolicySessionActive() || !Memory::Contains(arrow, 0x130u) ||
        (Memory::Read32(arrow + 0xC4u) & 1u) == 0u) {
        original(ctx);
        return;
    }
    const uint32_t avatar = Memory::Read32(arrow + 8u);
    const uint32_t finger = avatar != 0u ? BoneMtx(ctx, avatar, kBoneFingerR) : 0u;
    const uint32_t wrist = avatar != 0u ? BoneMtx(ctx, avatar, kBoneWristL) : 0u;
    if (finger == 0u || wrist == 0u) {
        original(ctx);
        return;
    }
    const uint32_t flags = Memory::Read32(arrow + 0xC4u);
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (g_arc.heldArrow != arrow) {
            std::fprintf(stderr, "[wsr-vr] arc held arrow 0x%08X avatar 0x%08X flags=0x%X\n", arrow, avatar, flags);
        }
        g_arc.heldArrow = arrow;
        g_arc.heldFrame = g_policy.guest_frame_counter;
        g_arc.wristPos = {Memory::ReadFloat32(wrist + 12u), Memory::ReadFloat32(wrist + 28u), Memory::ReadFloat32(wrist + 44u)};
        g_arc.hasWrist = Finite(g_arc.wristPos);
    }
    // In a replay the arrow already has the recorded pose (0x8054B15C) and must keep it.
    ShotPose pose;
    if (IsReplay(SequenceState()) || !ShotPoseFor(pose)) {
        original(ctx);
        return;
    }
    uint32_t savedFinger[12], savedWrist[12];
    for (uint32_t i = 0; i < 12u; ++i) {
        savedFinger[i] = Memory::Read32(finger + i * 4u);
        savedWrist[i] = Memory::Read32(wrist + i * 4u);
    }
    const Vec3 y = detail::Cross(pose.fwd, pose.x);
    const Vec3 nockOffset{Memory::ReadFloat32(kNockOffset + 12u), Memory::ReadFloat32(kNockOffset + 28u),
                          Memory::ReadFloat32(kNockOffset + 44u)};
    const Mtx34 fingerMtx = FromAxes({1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, Add(pose.nock, nockOffset, -1.0f));
    Mtx34 wristMtx = FromAxes(pose.x, y, pose.fwd, {});
    const Vec3 wristPos = Add(Add(pose.nock, pose.fwd, 4.0f), detail::TransformDirection(wristMtx, ReadVec(kRestOffset)), -1.0f);
    wristMtx[3] = wristPos.x;
    wristMtx[7] = wristPos.y;
    wristMtx[11] = wristPos.z;
    for (uint32_t i = 0; i < 12u; ++i) {
        Memory::WriteFloat32(finger + i * 4u, fingerMtx[i]);
        Memory::WriteFloat32(wrist + i * 4u, wristMtx[i]);
    }
    Memory::Write32(arrow + 0xC4u, flags | 2u);
    original(ctx);
    if ((flags & 2u) == 0u) {
        Memory::Write32(arrow + 0xC4u, Memory::Read32(arrow + 0xC4u) & ~2u);
    }
    for (uint32_t i = 0; i < 12u; ++i) {
        Memory::Write32(finger + i * 4u, savedFinger[i]);
        Memory::Write32(wrist + i * 4u, savedWrist[i]);
    }
}

// Launch 0x80550B70(arrow, replay): the speed is 1.2 along the arrow's own axis. Sets that axis from the hands as they
// were when the string was let go.
void ArcLaunch(CpuContext* ctx) {
    const uint32_t arrow = ctx->gpr[3];
    if (WsrVRCurrentSceneId() != 6 || !MkwVRPolicySessionActive() || !Memory::Contains(arrow, 0x130u)) {
        return;
    }
    if (ctx->gpr[4] != 0u) {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        g_arc.launched = true;  // the replay's arrow leaves the string with its recorded pose and speed
        return;
    }
    const uint32_t body = Memory::Read32(arrow + 0x38u);
    ShotPose pose;
    Vec3 origin{};
    if (body == 0u || !Memory::Contains(body, 0x44u) || !ShotPoseFor(pose) || !PhysicsOrigin(origin)) {
        std::fprintf(stderr, "[wsr-vr] arc launch with the game's own aim\n");
        return;
    }
    WriteVec(body + 0x20u, pose.x);
    WriteVec(body + 0x2Cu, detail::Cross(pose.fwd, pose.x));
    WriteVec(body + 0x38u, pose.fwd);
    WriteVec(body + 8u, Add(Add(pose.nock, pose.fwd, kArrowLength), origin, -1.0f));
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        g_arc.launched = true;
        g_arc.shot = {Clock::now(), g_arc.bowRoot, g_arc.bowX, g_arc.fwd, g_arc.nock, g_arc.drawM};
        g_arc.shotValid = true;
    }
    std::fprintf(stderr, "[wsr-vr] arc launch fwd=(%.3f,%.3f,%.3f) nock=(%.2f,%.2f,%.2f)\n", pose.fwd.x, pose.fwd.y,
                 pose.fwd.z, pose.nock.x, pose.nock.y, pose.nock.z);
}

}  // namespace mkw::vr

extern "C" void WsrArcArrowUpdate_80550ec8(CpuContext* ctx) {
    mkw::vr::ArcArrowUpdate(ctx, [](CpuContext* c) { MKW_GUEST_FUNC(80550EC8)(c); });
}
REGISTER_NATIVE_FUNCTION_AS(0x80550EC8, WsrArcArrowUpdate_80550ec8, "WsrArcArrowUpdate_80550ec8");

extern "C" void WsrArcStringDraw_80566eb4(CpuContext* ctx) {
    mkw::vr::ArcStringDraw(ctx, [](CpuContext* c) { MKW_GUEST_FUNC(80566EB4)(c); });
}
REGISTER_NATIVE_FUNCTION_AS(0x80566EB4, WsrArcStringDraw_80566eb4, "WsrArcStringDraw_80566eb4");

// The game's aiming circle: "Wipe" (0x806F6230, vtable 0x806E482C), updated by 0x80571048 (+0x24) and drawn by 0x80570614
// (+0x3C). The ring at the target takes its place in first person.
static bool ArcHideAimCircle(uint32_t wipe) {
    if (mkw::vr::WsrVRCurrentSceneId() != 6 || !mkw::vr::MkwVRPolicySessionActive() || !Memory::Contains(wipe, 0x110u)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
    return mkw::vr::FirstPersonLocked();
}

// The update also blurs the whole picture while the string is drawn; the draw then puts the sharp picture back inside the
// circle. The blur's strength is one byte (0 = off) in the scene's screen filter: [[[0x806F54A4]+0x20]+0x18]+0x10, which
// the update writes from its own copy (+0xA1) only when that changes, so the copy is put back once when we stop.
extern "C" void WsrArcAimCircleUpdate_80571048(CpuContext* ctx) {
    static bool s_off = false;
    const uint32_t wipe = ctx->gpr[3];
    MKW_GUEST_FUNC(80571048)(ctx);
    const bool hide = ArcHideAimCircle(wipe);
    if (!hide && !s_off) {
        return;
    }
    s_off = hide;
    uint32_t filter = 0x806F54A4u;
    for (const uint32_t offset : {0u, 0x20u, 0x18u}) {
        filter = Memory::Contains(filter + offset, 4u) ? Memory::Read32(filter + offset) : 0u;
        if (filter == 0u) {
            return;
        }
    }
    if (Memory::Contains(filter, 0x14u) && Memory::Contains(wipe, 0x110u)) {
        Memory::Write8(filter + 0x10u, hide ? uint8_t{0} : Memory::Read8(wipe + 0xA1u));
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x80571048, WsrArcAimCircleUpdate_80571048, "WsrArcAimCircleUpdate_80571048");

// Held too long (state flag 4, its frame counter +0x94 over 380), the draw also blinks the circle and beeps on every
// blink (0x802B76DC(0x235)); the beep is kept.
extern "C" void WsrArcAimCircleDraw_80570614(CpuContext* ctx) {
    const uint32_t wipe = ctx->gpr[3];
    const bool hide = ArcHideAimCircle(wipe);
    if (!hide) {
        MKW_GUEST_FUNC(80570614)(ctx);
        return;
    }
    const uint32_t flags = Memory::Read32(wipe + 0x78u);
    if (Memory::Read8(wipe + 0x85u) == 0u || (flags & 2u) != 0u || (flags & 4u) == 0u || Memory::Read32(wipe + 0x94u) <= 380u) {
        return;
    }
    const auto blink = static_cast<int8_t>(static_cast<int8_t>(Memory::Read8(wipe + 0xA0u)) + 1);
    Memory::Write8(wipe + 0xA0u, static_cast<uint8_t>(blink > 4 ? -4 : blink));
    if (blink == 0 && (flags & 0x60u) == 0u) {
        ctx->gpr[3] = 0x235u;
        MKW_GUEST_FUNC(802B76DC)(ctx);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x80570614, WsrArcAimCircleDraw_80570614, "WsrArcAimCircleDraw_80570614");

extern "C" void WsrArcLaunch_80550b70(CpuContext* ctx) {
    mkw::vr::ArcLaunch(ctx);
    MKW_GUEST_FUNC(80550B70)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80550B70, WsrArcLaunch_80550b70, "WsrArcLaunch_80550b70");

// Which extension the game asks for: 0x803157F0(check) compares the connected controllers with check+8, where 1 wants a
// Nunchuk on the MotionPlus (0x80315428), 2 takes either and anything else wants none (0x8031556C). The virtual remote
// has a Nunchuk while the game asks for one (resort_wiimote_kbm.cpp).
static std::atomic<bool> g_wantsNunchuk{false};
bool mkw::vr::WsrVRGameWantsNunchuk() noexcept { return g_wantsNunchuk.load(std::memory_order_relaxed); }

extern "C" void WsrControllerCheck_803157f0(CpuContext* ctx) {
    const uint32_t check = ctx->gpr[3];
    if (Memory::Contains(check, 0x20u)) {
        const uint32_t kind = Memory::Read32(check + 8u);
        if (kind != 2u && g_wantsNunchuk.exchange(kind == 1u) != (kind == 1u)) {
            std::fprintf(stderr, "[wiimote] the game asks for %s Nunchuk\n", kind == 1u ? "a" : "no");
        }
    }
    MKW_GUEST_FUNC(803157F0)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x803157F0, WsrControllerCheck_803157f0, "WsrControllerCheck_803157f0");
