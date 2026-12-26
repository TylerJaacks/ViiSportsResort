// SPDX-License-Identifier: GPL-3.0-or-later
//
// Skydiving (scene 17, OmkScene): first person in the plane and the fall, steering by the controller's lean or the left
// stick, and no skydive at the start of a new save. Addresses: NOTES.md "Skydiving".

#include "vr/mkw_vr_policy.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/openxr_driving.h"
#include "vr/openxr_wii_remote.h"
#include "vr/wsr_vr_scene.h"
#include "wsr_vr_policy_internal.h"
#include "wsr_vr_skydiving.h"

#include "guest_function_imports.h"
#include "hle_stubs.h"
#include "guest_interrupt_context.h"
#include "memory.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace mkw::vr {

OmkRig g_omk{};
std::atomic<bool> g_omkFirstPerson{false};

// ---- Skydiving (scene 17, OmkScene). NOTES.md "Skydiving" has the addresses and how they were found. ----
namespace {
constexpr uint32_t kOmkGraphics = 0x806F5158u;  // singleton; +0x3C = main camera, its world matrix at +0x30
constexpr uint32_t kOmkActors = 0x806F5168u;    // singleton; +0x18 = the game camera, +0x38 = the player, +0x44 = other Miis
constexpr uint32_t kOmkConfig = 0x806F5160u;    // singleton; +0x44 mode (1 = the first-boot opening)
// The player's seat from the plane's origin (flow +0x1C, position at +4), looking at the cockpit. The plane stands at
// (3000, 14000, 2500) in the opening and over a drop zone of the game's choice in Air Sports.
constexpr detail::Vec3 kOmkSeat{3.35f, 10.0f, -5.3f};
// The game's own drift follows the Mii's lean with a 1.4 s lag (0x801DB0D8: +0.0008 lean, x0.997 a substep, 4 a frame) and
// stays under 0.07 u a substep (2.3 m/s): sliding on ice, hardly visible. In first person the drift is set directly from
// the controller's lean or the left stick, slower near other Miis so linking up stays precise.
constexpr float kOmkSteerFast = 0.30f;  // u a substep = 10 m/s; the game itself scales the drift by 0.3 (0x801DBD00)
constexpr float kOmkSteerSlow = 0.10f;
constexpr float kOmkSteerNear = 15.0f;
constexpr float kOmkSteerFar = 60.0f;
constexpr float kOmkSteerEase = 0.12f;      // a frame: about a tenth of a second
constexpr float kOmkLeanDead = 0.10f;       // sine of the lean: 6 degrees
constexpr float kOmkLeanFull = 0.57f;       // 35 degrees
constexpr uint32_t kOmkNeutralAfter = 30u;  // frames into the fall
constexpr float kOmkNeutralMax = 0.61f;     // 35 degrees
constexpr float kOmkHeadUp = 5.0f;  // the head from the Mii's position along its body (measured 4.6 to 5.6)
constexpr float kOmkPlaneYaw = 0.0f;
// The heading of the game's own camera when the player takes over (30 degrees, every run of the opening).
constexpr float kOmkDiveYaw = 0.5236f;

uint32_t OmkPtr(uint32_t a, uint32_t size = 4u) noexcept {
    const uint32_t p = Memory::Contains(a, 4u) ? Memory::Read32(a) : 0u;
    return p != 0u && Memory::Contains(p, size) ? p : 0u;
}

}  // namespace

bool OmkRigFreshLocked() noexcept {
    return g_omk.hasRigPose && g_policy.guest_frame_counter - g_omk.frame <= 30u;
}

namespace {
// The main camera's rotation (world from camera).
bool OmkCameraRotation(float out[9]) noexcept {
    const uint32_t cam = OmkPtr(OmkPtr(kOmkGraphics, 0x40u) + 0x3Cu, 0x60u);
    if (cam == 0u) {
        return false;
    }
    float norm = 0.0f;
    for (uint32_t r = 0; r < 3u; ++r) {
        for (uint32_t c = 0; c < 3u; ++c) {
            out[r * 3u + c] = Memory::ReadFloat32(cam + 0x30u + r * 16u + c * 4u);
            norm += out[r * 3u + c] * out[r * 3u + c];
        }
    }
    return norm > 2.9f && norm < 3.1f;
}

// The Mii follows the remote's MotionPlus orientation: with MotionPlus off (KPAD state 0x8076A718 +0x659, requested mode)
// it hangs still whatever the controller does.
bool OmkNeedsMotionPlus(uint32_t flow) noexcept {
    if (WsrVRCurrentSceneId() != 17 || !g_omkFirstPerson.load(std::memory_order_relaxed) ||
        !Memory::Contains(flow, 0x38u) || Memory::Read32(flow + 0x30u) != 1u || Memory::Read32(flow + 0x34u) % 60u != 0u ||
        OmkPtr(0x806F5178u) == 0u || Memory::Read8(0x8076A718u + 0x659u) != 0u) {
        return false;
    }
    std::fprintf(stderr, "[wsr-vr] omk MotionPlus was off in the fall: turned on\n");
    return true;
}

// Before each step of the flow, in first person: control from the start of the fall, and a drift that can be seen.
void OmkBeforeFlowStep(uint32_t flow) noexcept {
    if (WsrVRCurrentSceneId() != 17 || !g_omkFirstPerson.load(std::memory_order_relaxed) ||
        !Memory::Contains(flow, 0x38u) || Memory::Read32(flow + 0x30u) != 1u) {
        return;
    }
    const uint32_t dive = OmkPtr(OmkPtr(flow + 0x18u, 0x130u) + 0x12Cu, 0x120u);
    const uint32_t shot = OmkPtr(OmkPtr(OmkPtr(kOmkActors, 0x48u) + 0x18u, 0x1FCu) + 0x1F8u, 0x84u);
    if (dive == 0u || shot == 0u) {
        return;
    }
    const DrivingSnapshot head = OpenXRReadDriving();
    OpenXRWiiRemoteSample xr{};
    const bool hasXr = OpenXRReadWiiRemote(xr);
    // The fall starts with a 570-frame shot of the plane, and the dive 0x801DB568 takes no steering while it runs
    // (counter at +0x80). The game ends it early by writing 999999 (0x801D95A4); so do we.
    const int32_t counter = static_cast<int32_t>(Memory::Read32(shot + 0x80u));
    if (counter > 0) {
        if (counter < 999999) {
            Memory::Write32(shot + 0x80u, 999999u);
            std::fprintf(stderr, "[wsr-vr] omk opening shot of the fall ended at %d\n", counter);
        }
        return;
    }
    // Not while the game holds the player (+0xB8), under the parachute (+0xD0, +0xD1), leaving the plane (+0x110) or done (+0x100).
    if (Memory::Read32(dive + 0xB8u) != 0u || Memory::Read8(dive + 0xD0u) != 0u || Memory::Read8(dive + 0xD1u) != 0u ||
        Memory::Read8(dive + 0x110u) != 0u || Memory::Read8(dive + 0x100u) != 0u) {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        g_omk.steering = false;
        return;
    }
    const float x = Memory::ReadFloat32(dive + 0x34u), y = Memory::ReadFloat32(dive + 0x38u),
                z = Memory::ReadFloat32(dive + 0x3Cu);
    float nearest = 1.0e9f;
    const uint32_t others = OmkPtr(OmkPtr(kOmkActors, 0x48u) + 0x44u, 0x68u);
    for (uint32_t i = 0; others != 0u && i < 24u; ++i) {  // 24 slots at +8 (0x801DBD80); state 0 = empty
        const uint32_t m = OmkPtr(others + 8u + i * 4u, 0x17C4u);
        if (m != 0u && Memory::Read32(m + 0x1790u) != 0u) {
            nearest = std::min(nearest, std::hypot(Memory::ReadFloat32(m + 0x1794u) - x,
                                                   Memory::ReadFloat32(m + 0x1798u) - y,
                                                   Memory::ReadFloat32(m + 0x179Cu) - z));
        }
    }
    const float top = kOmkSteerSlow + (kOmkSteerFast - kOmkSteerSlow) *
                                          std::clamp((nearest - kOmkSteerNear) / (kOmkSteerFar - kOmkSteerNear), 0.0f, 1.0f);
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& o = g_omk;
    float wx = 0.0f, wz = 0.0f, strength = 0.0f;
    if (o.leanFrame != 0u && g_policy.guest_frame_counter - o.leanFrame <= 10u) {
        const float h = std::hypot(o.lean[0], o.lean[2]);
        // Past a right angle (a steep dive) the lean's sine falls again: that is still a full lean.
        strength = o.lean[1] < 0.0f ? 1.0f : std::clamp((h - kOmkLeanDead) / (kOmkLeanFull - kOmkLeanDead), 0.0f, 1.0f);
        if (h > 1.0e-3f) {
            wx = o.lean[0] / h * strength;
            wz = o.lean[2] / h * strength;
        }
    }
    // The left stick drifts where the player looks; it wins over the hand while it asks for more.
    const float sx = hasXr ? xr.stick[0] : 0.0f, sy = hasXr ? xr.stick[1] : 0.0f, sl = std::hypot(sx, sy);
    const float stick = std::clamp((sl - 0.15f) / 0.8f, 0.0f, 1.0f);
    if (std::isfinite(sl) && stick > strength) {
        float fx = head.head_tracked ? -head.seat_from_head[2] : 0.0f, fz = head.head_tracked ? -head.seat_from_head[10] : -1.0f;
        const float fl = std::hypot(fx, fz);
        fx = fl > 0.1f ? fx / fl : 0.0f;
        fz = fl > 0.1f ? fz / fl : -1.0f;
        const float ax = (fx * sy - fz * sx) / sl * stick, az = (fz * sy + fx * sx) / sl * stick;
        const float c = std::cos(o.yaw), s = std::sin(o.yaw);
        wx = c * ax + s * az;
        wz = -s * ax + c * az;
    }
    // The game's own drift counts when we take over, and when it has just cut ours: it brakes to 0.15 when a Mii is caught
    // (0x801DB954) and at the edge of the drop zone.
    const float gx = Memory::ReadFloat32(dive + 0x40u), gz = Memory::ReadFloat32(dive + 0x48u);
    if (std::isfinite(gx) && std::isfinite(gz) && std::hypot(gx, gz) < 1.0f) {
        if (!o.steering || std::hypot(gx, gz) < 0.5f * std::hypot(o.vx, o.vz)) {
            o.vx = gx;
            o.vz = gz;
        }
    } else {
        o.vx = o.vz = 0.0f;
    }
    o.steering = true;
    o.vx += (wx * top - o.vx) * kOmkSteerEase;
    o.vz += (wz * top - o.vz) * kOmkSteerEase;
    Memory::WriteFloat32(dive + 0x40u, o.vx);
    Memory::WriteFloat32(dive + 0x48u, o.vz);
    if (o.fallFrames % 180u == 60u && o.steerLogs < 60u) {
        ++o.steerLogs;
        std::fprintf(stderr, "[wsr-vr] omk steer lean=(%.2f,%.2f,%.2f) stick=(%.2f,%.2f) drift=(%.3f,%.3f) near=%.0f\n",
                     o.lean[0], o.lean[1], o.lean[2], sx, sy, o.vx, o.vz, std::min(nearest, 9999.0f));
    }
}

// After each step of the scene's flow 0x801D7B7C (r3 = flow object).
void OmkFlowStep(uint32_t flow) noexcept {
    if (WsrVRCurrentSceneId() != 17 || !Memory::Contains(flow, 0x38u)) {
        return;
    }
    const DrivingSnapshot head = OpenXRReadDriving();
    OpenXRWiiRemoteSample xr{};
    const bool hasXr = OpenXRReadWiiRemote(xr);
    const int32_t phase = static_cast<int32_t>(Memory::Read32(flow + 0x30u));
    const uint32_t mii = OmkPtr(OmkPtr(OmkPtr(kOmkActors, 0x3Cu) + 0x38u, 0x10u) + 0x0Cu, 0x18Cu);
    const uint32_t dive = OmkPtr(OmkPtr(flow + 0x18u, 0x130u) + 0x12Cu, 0x4Cu);

    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& o = g_omk;
    o.frame = g_policy.guest_frame_counter;
    if (head.head_tracked && head.head_floor_valid && !o.hasPlayerEye) {
        const float eyeM = head.head_floor_height - head.seat_from_head[7];
        if (std::isfinite(eyeM) && eyeM > 0.3f && eyeM < 3.5f) {
            o.hasPlayerEye = true;
            o.playerEyeM = eyeM >= 1.20f && eyeM <= 2.05f ? eyeM : o.playerEyeM;
        }
    }
    o.upm = 12.0f / o.playerEyeM;  // a Mii's eyes are 12 u up, as in the other sports
    o.ownBody = mii != 0u ? OmkPtr(OmkPtr(mii + 0xB0u, 0x6Cu) + 0x68u) : 0u;
    o.ownHead = mii != 0u ? OmkPtr(mii + 0x188u) : 0u;
    const bool entered = phase != o.phase;
    o.phase = phase;
    if (phase == 0) {
        const uint32_t plane = OmkPtr(flow + 0x1Cu, 0x10u);
        o.hasRigPose = plane != 0u;
        if (plane != 0u) {
            o.lastEyePos = {Memory::ReadFloat32(plane + 4u) + kOmkSeat.x, Memory::ReadFloat32(plane + 8u) + kOmkSeat.y,
                            Memory::ReadFloat32(plane + 0xCu) + kOmkSeat.z};
        }
        o.yaw = entered ? kOmkPlaneYaw : o.yaw;
    } else if (phase == 1 && dive != 0u) {
        detail::Vec3 pos{Memory::ReadFloat32(dive + 0x34u), Memory::ReadFloat32(dive + 0x38u),
                         Memory::ReadFloat32(dive + 0x3Cu)};
        // The eyes sit at the Mii's head: its body tilts below them as it steers. For the first two seconds the Mii is
        // up to 26 u from the dive's position, so its own matrix (+0x16FC) counts.
        const uint32_t player = OmkPtr(OmkPtr(kOmkActors, 0x3Cu) + 0x38u, 0x172Cu);
        if (player != 0u) {
            const detail::Vec3 up{Memory::ReadFloat32(player + 0x1700u), Memory::ReadFloat32(player + 0x1710u),
                                  Memory::ReadFloat32(player + 0x1720u)};
            const float n = std::sqrt(up.x * up.x + up.y * up.y + up.z * up.z);
            const detail::Vec3 body{Memory::ReadFloat32(player + 0x1708u), Memory::ReadFloat32(player + 0x1718u),
                                    Memory::ReadFloat32(player + 0x1728u)};
            if (std::hypot(body.x - pos.x, body.y - pos.y, body.z - pos.z) < 60.0f) {
                pos = body;
            }
            if (std::isfinite(n) && n > 0.5f && n < 1.5f) {
                const float k = entered ? 1.0f : 0.1f;
                o.up = {o.up.x + (up.x / n - o.up.x) * k, o.up.y + (up.y / n - o.up.y) * k,
                        o.up.z + (up.z / n - o.up.z) * k};
            }
        }
        if (std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z)) {
            o.lastEyePos = {pos.x + o.up.x * kOmkHeadUp, pos.y + o.up.y * kOmkHeadUp, pos.z + o.up.z * kOmkHeadUp};
            o.hasRigPose = true;
        }
        o.fallFrames = entered ? 0u : o.fallFrames + 1u;
        if (entered) {
            o.yaw = kOmkDiveYaw;
            o.neutralPitch = o.neutralRoll = 0.0f;
            o.leanFrame = 0u;
            o.steering = false;
            o.steerLogs = 0u;
        }
        if (o.fallFrames == kOmkNeutralAfter) {
            o.neutralWanted = true;
        }
    } else {
        o.hasRigPose = false;  // photos and results: the game's own camera
    }
    if (hasXr && o.hasRigPose) {
        const bool turn = std::fabs(xr.right_stick[0]) > 0.7f;
        if (turn && !o.turnHeld) {
            o.yaw = std::remainder(o.yaw + (xr.right_stick[0] > 0.0f ? -0.5236f : 0.5236f), 6.2831853f);
        }
        o.turnHeld = turn || (o.turnHeld && std::fabs(xr.right_stick[0]) > 0.4f);
        if (xr.right_b && !o.recenterHeld && phase == 1) {
            o.neutralWanted = true;  // the way the controller is held now means "no drift"
        }
        o.recenterHeld = xr.right_b;
    }
    if (entered) {
        std::fprintf(stderr,
                     "[wsr-vr] omk phase %d mode=%u body=0x%08X head=0x%08X eye=(%.1f,%.1f,%.1f) yaw=%.2f upm=%.2f\n", phase,
                     OmkPtr(kOmkConfig, 0x48u) != 0u ? Memory::Read32(OmkPtr(kOmkConfig, 0x48u) + 0x44u) : 0u,
                     o.ownBody, o.ownHead, o.lastEyePos.x, o.lastEyePos.y, o.lastEyePos.z, o.yaw, o.upm);
    }
}

}  // namespace

void OmkObservePosture(uint32_t scnMdlAddr, uint32_t resMdl) noexcept {
    char name[48]{};
    const uint32_t nameAddr = resMdl + Memory::Read32(resMdl + 0x48u);
    for (uint32_t i = 0; i < sizeof(name) - 1u && Memory::Contains(nameAddr + i, 1u); ++i) {
        name[i] = static_cast<char>(Memory::Read8(nameAddr + i));
        if (name[i] == 0) {
            break;
        }
    }
    // The remote that shows how to hold it is drawn around the Mii: in first person it would surround the eyes.
    const bool guide = std::strcmp(name, "WS2_omk_wii_remote") == 0;
    // The lens flare is made for the game's flat picture: in the eyes it would hang in front of the face.
    const bool flare = std::strcmp(name, "WS2_common_sun_lensfx") == 0;
    constexpr uint32_t kDisableDrawMask = (1u << 5) | (1u << 6);
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& o = g_omk;
    const bool hide = g_omkFirstPerson.load(std::memory_order_relaxed) && o.hasRigPose &&
                      ((scnMdlAddr == o.ownBody && o.phase != 1) || (guide && o.phase == 1) || flare);
    uint32_t* slot = nullptr;
    uint32_t* freeSlot = nullptr;
    for (auto& h : o.hidden) {
        if (h == scnMdlAddr) {
            slot = &h;
        } else if (h == 0u) {
            freeSlot = &h;
        }
    }
    const uint32_t flags = Memory::Read32(scnMdlAddr + 0xCCu);
    if (hide && (slot != nullptr || freeSlot != nullptr)) {
        if (slot == nullptr) {
            std::fprintf(stderr, "[wsr-vr] omk own model hidden: %s mdl=0x%08X\n", name, scnMdlAddr);
        }
        *(slot != nullptr ? slot : freeSlot) = scnMdlAddr;
        Memory::Write32(scnMdlAddr + 0xCCu, flags | kDisableDrawMask);
    } else if (!hide && slot != nullptr) {
        *slot = 0u;
        Memory::Write32(scnMdlAddr + 0xCCu, flags & ~kDisableDrawMask);
    }
}

// The Mii heads are drawn on their own (RFL::DrawOpaCore / DrawXluCore).
bool OmkHideHead(uint32_t charModelAddr) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    return g_omkFirstPerson.load(std::memory_order_relaxed) && g_omk.hasRigPose && charModelAddr == g_omk.ownHead;
}

// Skydiving, first person: the Mii's trunk, straps and goggles are one mesh around the eyes, seen from inside. Called
// before the own body's CALC_VIEW (0x8018FCD0 / 0x801930C0, task 4): every bone but the arms and hands is collapsed onto
// the chest. World matrices at ScnMdl +0xEC, by ResNode mtxID (+0x10); the game computes them again every frame.
void WsrVROmkKeepArms(uint32_t scnMdlAddr) noexcept {
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (g_omk.phase != 1 || scnMdlAddr != g_omk.ownBody || !OmkRigFreshLocked() ||
            !g_omkFirstPerson.load(std::memory_order_relaxed)) {
            return;
        }
    }
    if (!Memory::Contains(scnMdlAddr, 0xF0u)) {
        return;
    }
    const uint32_t resMdl = Memory::Read32(scnMdlAddr + 0xE8u), world = Memory::Read32(scnMdlAddr + 0xECu);
    if (!Memory::Contains(resMdl, 0x4Cu) || Memory::Read32(resMdl) != 0x4D444C30u || Memory::Read32(resMdl + 0x14u) == 0u) {
        return;
    }
    const uint32_t dic = resMdl + Memory::Read32(resMdl + 0x14u);  // ResNode dictionary
    const uint32_t count = Memory::Contains(dic, 8u) ? std::min(Memory::Read32(dic + 4u), 64u) : 0u;
    std::array<uint32_t, 64> trunk{};
    uint32_t trunkCount = 0u, chest = 0u;
    for (uint32_t i = 1u; i <= count && Memory::Contains(dic + 8u + i * 16u, 16u); ++i) {
        const uint32_t entry = dic + 8u + i * 16u, nameAddr = dic + Memory::Read32(entry + 8u);
        const uint32_t node = dic + Memory::Read32(entry + 12u);
        char name[16]{};
        for (uint32_t k = 0; k < sizeof(name) - 1u && Memory::Contains(nameAddr + k, 1u); ++k) {
            name[k] = static_cast<char>(Memory::Read8(nameAddr + k));
            if (name[k] == 0) {
                break;
            }
        }
        const uint32_t mtx = Memory::Contains(node, 0x14u) ? world + Memory::Read32(node + 0x10u) * 48u : 0u;
        if (mtx == 0u || !Memory::Contains(mtx, 48u)) {
            return;
        }
        chest = std::strcmp(name, "chest") == 0 ? mtx : chest;
        if (std::strncmp(name, "arm_", 4) != 0 && std::strncmp(name, "wrist_", 6) != 0) {
            trunk[trunkCount++] = mtx;
        }
    }
    if (chest == 0u) {
        return;
    }
    const float at[3]{Memory::ReadFloat32(chest + 12u), Memory::ReadFloat32(chest + 28u), Memory::ReadFloat32(chest + 44u)};
    for (uint32_t n = 0; n < trunkCount; ++n) {
        for (uint32_t i = 0; i < 12u; ++i) {
            Memory::WriteFloat32(trunk[n] + i * 4u, i % 4u == 3u ? at[i / 4u] : 0.0f);
        }
    }
}

// Skydiving: the right controller as the game's remote. The game turns the Mii by camera x remote (0x801D72D0) and its
// camera wanders, so the controller's own pose in the world is given to it relative to that camera: the Mii's head
// points where the controller points. `out` = remote orientation, `seat` = the same controller in the seat's frame.
bool WsrVROmkRemotePose(float out[9], float seat[9]) noexcept {
    if (WsrVRCurrentSceneId() != 17 || !g_omkFirstPerson.load(std::memory_order_relaxed)) {
        return false;
    }
    const DrivingSnapshot d = OpenXRReadDriving();
    const auto& hand = d.hands[WsrVRRemoteHand()];
    float cam[9]{};
    if (!hand.aim_valid || !OmkCameraRotation(cam)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (g_omk.phase != 1 || !OmkRigFreshLocked()) {
        return false;
    }
    const float c = std::cos(g_omk.yaw), s = std::sin(g_omk.yaw);
    const float yaw[9]{c, 0.0f, s, 0.0f, 1.0f, 0.0f, -s, 0.0f, c};
    float world[9]{};
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k) {
            seat[r * 3 + k] = hand.seat_from_aim[r * 4 + k];
        }
    }
    // The neutral pose: how the hand was held shortly after the jump, or when B was last pressed (heading left out).
    if (g_omk.neutralWanted) {
        g_omk.neutralWanted = false;
        g_omk.neutralPitch = std::clamp(std::asin(std::clamp(-seat[5], -1.0f, 1.0f)), -kOmkNeutralMax, kOmkNeutralMax);
        g_omk.neutralRoll = std::clamp(std::atan2(seat[3], seat[4]), -kOmkNeutralMax, kOmkNeutralMax);
        std::fprintf(stderr, "[wsr-vr] omk neutral hand pitch=%.0f roll=%.0f\n", g_omk.neutralPitch * 57.2958f,
                     g_omk.neutralRoll * 57.2958f);
    }
    const float cp = std::cos(g_omk.neutralPitch), sp = std::sin(g_omk.neutralPitch);
    const float cr = std::cos(g_omk.neutralRoll), sr = std::sin(g_omk.neutralRoll);
    const float back[9]{cr, sr * cp, sr * sp, -sr, cr * cp, cr * sp, 0.0f, -sp, cp};  // Rz(-roll) Rx(-pitch)
    float held[9]{};
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k) {
            held[r * 3 + k] = seat[r * 3] * back[k] + seat[r * 3 + 1] * back[3 + k] + seat[r * 3 + 2] * back[6 + k];
        }
    }
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k) {
            world[r * 3 + k] = yaw[r * 3] * held[k] + yaw[r * 3 + 1] * held[3 + k] + yaw[r * 3 + 2] * held[6 + k];
        }
    }
    for (int r = 0; r < 3; ++r) {
        g_omk.lean[r] = world[r * 3 + 1];
    }
    g_omk.leanFrame = g_policy.guest_frame_counter;
    float rel[9]{};
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k) {
            rel[r * 3 + k] = cam[r] * world[k] + cam[3 + r] * world[3 + k] + cam[6 + r] * world[6 + k];
        }
    }
    // This scene takes the remote in axes turned a quarter about X (measured: its yaw banks the Mii, its roll turns it).
    constexpr int kAxis[3]{0, 2, 1};
    constexpr float kSign[3]{1.0f, -1.0f, 1.0f};
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k) {
            out[r * 3 + k] = kSign[r] * kSign[k] * rel[kAxis[r] * 3 + kAxis[k]];
        }
    }
    return true;
}

}  // namespace mkw::vr

// Skydiving (scene 17): one step of the scene's flow, r3 = flow object (reached through its vtable, 0x806B5BAC).
extern "C" void WsrOmkFlow_801d7b7c(CpuContext* ctx) {
    const uint32_t flow = ctx->gpr[3];
    if (mkw::vr::OmkNeedsMotionPlus(flow)) {  // the scene's own switch (it calls it at 0x801D2B98)
        const CpuContext saved = *ctx;
        ctx->gpr[3] = 0u;  // KPADEnableMpls(channel 0, mode 5), as the menu's MotionPlus check does at 0x80285118
        ctx->gpr[4] = 5u;
        MKW_GUEST_FUNC(800CC980)(ctx);
        *ctx = saved;
        ctx->gpr[3] = Memory::Read32(0x806F5178u);  // then the scene's own switch
        ctx->gpr[4] = 1u;
        MKW_GUEST_FUNC(801D3428)(ctx);
        *ctx = saved;
    }
    mkw::vr::OmkBeforeFlowStep(flow);
    MKW_GUEST_FUNC(801D7B7C)(ctx);
    mkw::vr::OmkFlowStep(flow);
}
REGISTER_NATIVE_FUNCTION_AS(0x801D7B7C, WsrOmkFlow_801d7b7c, "WsrOmkFlow_801d7b7c");

// Scene request (r4 = scene, -1 = the stored next one). User, 2026-12-24: "make it so that it does not start with
// skydiving". While the save's "opening seen" byte is 0, the boot scene (1) asks for 17, the skydive opening. It goes to
// 2 (Sport Select) instead, and what the end of the opening stores (0x801CF154, 0x801D1298) is stored here, so the game
// goes on as if it had played. A skydive picked in Sport Select is asked for by scene 3 and is left alone.
extern "C" void WsrSceneRequest_8022f074(CpuContext* ctx) {
    const uint32_t sda = ctx->gpr[13];
    const auto ptr = [](uint32_t a) { return Memory::Contains(a, 4u) ? Memory::Read32(a) : 0u; };
    if (ctx->gpr[4] == 17u && ptr(ptr(sda - 13448u) + 24u) == 1u) {
        const uint32_t save = ptr(ptr(ptr(sda - 13408u) + 40u) + 8u) + 16u;
        const uint32_t sports = ptr(sda - 12936u);
        if (Memory::Contains(save + 19780u, 1u) && Memory::Contains(sports, 2720u)) {
            Memory::Write32(sports + 20u, 14u);  // no sport picked yet
            Memory::Write8(sports + 2718u, 1u);
            Memory::Write8(sports + 2716u, 0u);
            Memory::Write8(save + 19780u, 1u);
            ctx->gpr[4] = 2u;
            std::fprintf(stderr, "[wsr-vr] skydive opening skipped\n");
        } else {
            std::fprintf(stderr, "[wsr-vr] skydive opening not skipped: save=0x%08X sports=0x%08X\n", save, sports);
        }
    }
    MKW_GUEST_FUNC(8022F074)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8022F074, WsrSceneRequest_8022f074, "WsrSceneRequest_8022f074");
