// SPDX-License-Identifier: GPL-3.0-or-later
//
// Wakeboarding (scene 12, WkbScene): first person on the board, the tow handle in both hands. Tilting the handle steers
// and flicking it up makes a trick jump. Addresses: NOTES.md "Wakeboarding".

#include "vr/mkw_vr_policy.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/openxr_driving.h"
#include "vr/openxr_wii_remote.h"
#include "vr/wsr_vr_scene.h"
#include "wsr_vr_policy_internal.h"
#include "wsr_vr_vehicles.h"
#include "wsr_vr_wakeboarding.h"

#include "guest_function_imports.h"
#include "hle_stubs.h"
#include "guest_interrupt_context.h"
#include "memory.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace mkw::vr {

WkbRig g_wkb{};
std::atomic<bool> g_wkbFirstPerson{false};

namespace {
using detail::Vec3;

constexpr float kStandEye = 12.8f;     // riding: a Mii's eyes are 12 u over its feet, the deck is 0.8 u over the body
constexpr float kWaterEye = 4.5f;      // lying in the water before the start, or fallen
constexpr float kEyeBack = 1.5f;       // behind the body: the rider leans away from the pull
constexpr float kStandEase = 0.05f;    // a frame
constexpr float kHeightEase = 0.35f;   // a frame: takes the chop out of the view, not the jumps
constexpr float kHeadingEase = 0.03f;  // a frame
constexpr float kHeadingMax = 0.0105f; // a frame: 36 degrees a second
constexpr float kFlickSpeed = 1.1f;    // m/s up, both hands together
constexpr float kFlickRearm = 0.3f;
constexpr uint32_t kFlickFrames = 15u;  // the game wants the flick on the very frame of the take-off: 3 mostly missed it
constexpr float kAirSteer = 0.4f;       // of the steering while in the air, up to kAirFree
constexpr float kAirFree = 0.85f;
constexpr float kAirEase = 0.1f;        // a frame
constexpr uint32_t kRopePoints = 40u;  // after the first, which is the boat's end
constexpr float kFullStick = 0.95f;
constexpr uint32_t kGameView = 0x807CF5F8u;      // the view matrix 0x805B0A40 loads
constexpr uint32_t kRiderVtable = 0x806E5E98u;   // its step +0x30 is 0x80589984
bool g_wkbPagePose = false;            // the riders are being posed for a page (guest thread only)
constexpr float kHandleScale = 0.5f;   // the game's bar would be 0.9 m wide in the player's hands
constexpr float kRopeAhead = 3.5f;     // the rope's end in the handle bone's own axes (+Z)

uint32_t WkbPtr(uint32_t a, uint32_t size = 4u) noexcept {
    const uint32_t p = Memory::Contains(a, 4u) ? Memory::Read32(a) : 0u;
    return p != 0u && Memory::Contains(p, size) ? p : 0u;
}

bool Finite(const Vec3& v) noexcept {
    return detail::IsFiniteFloat(&v.x) && detail::IsFiniteFloat(&v.y) && detail::IsFiniteFloat(&v.z);
}

// The rope and boat object of the vessel (+0x8B0): the boat's matrix is at +0x14, its bow along +Z.
bool BoatHeading(uint32_t vessel, float& yaw) noexcept {
    const uint32_t rope = WkbPtr(vessel + 0x8B0u, 0x44u);
    if (rope == 0u) {
        return false;
    }
    const float fx = Memory::ReadFloat32(rope + 0x14u + 8u), fz = Memory::ReadFloat32(rope + 0x14u + 40u);
    if (!detail::IsFiniteFloat(&fx) || !detail::IsFiniteFloat(&fz) || std::hypot(fx, fz) < 0.5f) {
        return false;
    }
    yaw = std::atan2(-fx, -fz);
    return true;
}

// The handle between the two controllers, and how far its right end is raised (sine).
bool HandleInSeat(const DrivingSnapshot& d, Vec3& mid, Vec3& right, float& raised) noexcept {
    if (!d.hands[0].grip_valid || !d.hands[1].grip_valid) {
        return false;
    }
    const auto& l = d.hands[0].seat_from_grip;
    const auto& r = d.hands[1].seat_from_grip;
    mid = {(l[3] + r[3]) * 0.5f, (l[7] + r[7]) * 0.5f, (l[11] + r[11]) * 0.5f};
    const Vec3 span{r[3] - l[3], r[7] - l[7], r[11] - l[11]};
    if (!Finite(mid) || !Finite(span)) {
        return false;
    }
    // Hands close together would turn every millimetre into steering.
    raised = std::clamp(span.y / std::max(std::sqrt(detail::Dot(span, span)), 0.15f), -1.0f, 1.0f);
    const float flat = std::hypot(span.x, span.z);
    const float level = std::sqrt(std::max(0.0f, 1.0f - raised * raised));
    right = flat > 0.03f ? Vec3{span.x / flat * level, raised, span.z / flat * level} : Vec3{level, raised, 0.0f};
    return true;
}

void HandsStepLocked(const DrivingSnapshot& d) noexcept {
    auto& w = g_wkb;
    Vec3 mid{}, right{};
    float raised = 0.0f;
    if (!HandleInSeat(d, mid, right, raised)) {
        w.handSample = 0u;
        return;
    }
    const float c = std::cos(w.yaw), s = std::sin(w.yaw);
    w.handlePos = {w.lastEyePos.x + (c * mid.x + s * mid.z) * w.upm, w.lastEyePos.y + mid.y * w.upm,
                   w.lastEyePos.z + (-s * mid.x + c * mid.z) * w.upm};
    w.handleRight = {c * right.x + s * right.z, right.y, -s * right.x + c * right.z};
    w.handleFrame = g_policy.guest_frame_counter;

    const std::array<float, 2> y{d.hands[0].seat_from_grip[7], d.hands[1].seat_from_grip[7]};
    if (d.sample_ns == w.handSample) {
        return;
    }
    const float dt = w.handSample != 0u && d.sample_ns > w.handSample ? static_cast<float>(d.sample_ns - w.handSample) * 1.0e-9f : 0.0f;
    for (size_t i = 0; i < y.size(); ++i) {
        const float v = dt > 0.001f && dt < 0.1f ? (y[i] - w.handY[i]) / dt : 0.0f;
        w.handUp[i] = dt > 0.001f && dt < 0.1f ? w.handUp[i] + (v - w.handUp[i]) * 0.5f : 0.0f;
        w.handY[i] = y[i];
    }
    w.handSample = d.sample_ns;
    // Both hands: steering raises one and lowers the other.
    const float up = std::min(w.handUp[0], w.handUp[1]);
    if (w.flickArmed && up > kFlickSpeed) {
        w.flickArmed = false;
        w.flickFrames = kFlickFrames;
    } else if (up < kFlickRearm) {
        w.flickArmed = true;
    }
}

// The vessel's jump object (+0x8AC). Its flags at +4: 1 = in the air, 8 = landed, 0x80 = the landing counts,
// 0x1000 = flicked on the take-off frame.
void JumpStepLocked(uint32_t vessel) noexcept {
    auto& w = g_wkb;
    const uint32_t jump = WkbPtr(vessel + 0x8ACu, 0x20C0u);
    const uint32_t flags = jump != 0u ? Memory::Read16(jump + 4u) : 0u;
    w.airborne = (flags & 1u) != 0u;
    if ((flags & 8u) != 0u && (w.jumpFlags & 8u) == 0u && w.jumpLogs < 200u) {
        ++w.jumpLogs;
        std::fprintf(stderr, "[wsr-vr] wkb landing good=%d level=%.2f height=%.2f trick=%d flick=%d\n",
                     (flags & 0x80u) != 0u, Memory::ReadFloat32(jump + 0x20A4u), Memory::ReadFloat32(jump + 0x20ACu),
                     static_cast<int32_t>(Memory::Read32(jump + 0x2028u)), (flags & 0x1000u) != 0u);
    }
    w.jumpFlags = flags;
}

// After each update of the player element 0x80589984.
void WkbPlayerStep(uint32_t element) noexcept {
    if (WsrVRCurrentSceneId() != 12 || !Memory::Contains(element, 0x60u) || Memory::Read8(element + 0x28u) != 0u) {
        return;  // (+0x28: 0 = driven by the player)
    }
    const uint32_t vessel = WkbPtr(element + 0x3Cu, 0x8C0u);
    if (vessel == 0u || Memory::Read32(vessel + 0x358u) != 1u) {
        return;  // Power Cruising shares the class: 1 = wakeboard
    }
    const DrivingSnapshot driving = OpenXRReadDriving();
    OpenXRWiiRemoteSample xr{};
    const bool hasXr = OpenXRReadWiiRemote(xr);
    const int32_t state = Memory::Read8(element + 0x18u);
    const Vec3 body{Memory::ReadFloat32(vessel + 0x64u), Memory::ReadFloat32(vessel + 0x74u), Memory::ReadFloat32(vessel + 0x84u)};
    float heading = 0.0f;
    const bool hasHeading = BoatHeading(vessel, heading);
    const bool fallen = (Memory::Read16(vessel + 0x368u) & 0x18u) != 0u;

    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& w = g_wkb;
    const bool entered = state != w.state;
    w.state = state;
    if (state == 0 || !Finite(body) || (!hasHeading && !w.hasRigPose)) {
        w.hasRigPose = false;  // the introduction: the game's own camera
        return;
    }
    if (driving.head_tracked && driving.head_floor_valid && !w.hasPlayerEye) {
        const float eyeM = driving.head_floor_height - driving.seat_from_head[7];
        if (std::isfinite(eyeM) && eyeM > 0.3f && eyeM < 3.5f) {
            w.hasPlayerEye = true;
            w.playerEyeM = eyeM >= 1.20f && eyeM <= 2.05f ? eyeM : w.playerEyeM;
        }
    }
    w.upm = 12.0f / w.playerEyeM;  // a Mii's eyes are 12 u up, as in the other sports
    const bool riding = state >= 3;  // 5 = after the finish: still on the board
    const bool placed = !w.hasRigPose || std::hypot(body.x - w.bodyPos.x, body.z - w.bodyPos.z) > 20.0f;
    w.bodyPos = body;
    const float eyeUp = riding && !fallen ? kStandEye : kWaterEye;
    if (placed) {
        w.bodyY = body.y;
        w.eyeUp = eyeUp;
    }
    w.bodyY += (body.y - w.bodyY) * kHeightEase;
    w.eyeUp += (eyeUp - w.eyeUp) * kStandEase;
    if (hasHeading) {
        const float off = std::remainder(heading - w.heading, 6.2831853f);
        w.heading = placed ? heading
                           : std::remainder(w.heading + std::clamp(off * kHeadingEase, -kHeadingMax, kHeadingMax), 6.2831853f);
    }
    if (hasXr) {
        const bool turn = std::fabs(xr.right_stick[0]) > 0.7f;
        if (turn && !w.turnHeld) {
            w.turn = std::remainder(w.turn + (xr.right_stick[0] > 0.0f ? -0.5236f : 0.5236f), 6.2831853f);
        }
        w.turnHeld = turn || (w.turnHeld && std::fabs(xr.right_stick[0]) > 0.4f);
        if (xr.right_b && !w.recenterHeld) {
            w.turn = 0.0f;
        }
        w.recenterHeld = xr.right_b;
    }
    w.yaw = std::remainder(w.heading + w.turn, 6.2831853f);
    w.lastEyePos = {body.x + std::sin(w.heading) * kEyeBack, std::max(w.bodyY + w.eyeUp, 2.0f),
                    body.z + std::cos(w.heading) * kEyeBack};
    w.hasRigPose = true;
    HandsStepLocked(driving);
    JumpStepLocked(vessel);
    if (entered && w.logs < 60u) {
        ++w.logs;
        std::fprintf(stderr, "[wsr-vr] wkb state %d eye=(%.1f,%.1f,%.1f) yaw=%.2f upm=%.2f\n", state, w.lastEyePos.x,
                     w.lastEyePos.y, w.lastEyePos.z, w.yaw, w.upm);
    }
}

// After the input step 0x80596C30(controller, out). The game steers by the remote's tilt, which is the handle's
// (WsrVRWkbRemotePose); the left stick steers too, and a flick is the handle's upward speed.
void WkbInputStep(uint32_t controller, uint32_t out) noexcept {
    if (WsrVRCurrentSceneId() != 12 || !g_wkbFirstPerson.load(std::memory_order_relaxed) ||
        !Memory::Contains(controller, 0x60u) || !Memory::Contains(out, 0x40u) || Memory::Read32(controller + 0x0Cu) != 1u) {
        return;
    }
    const uint32_t mask = Memory::Read16(controller + 0x5Eu);  // what the state lets through: 1 = steering, 4 = flicks
    OpenXRWiiRemoteSample xr{};
    if ((mask & 1u) != 0u && OpenXRReadWiiRemote(xr) && std::isfinite(xr.stick[0])) {
        const float stick = std::clamp((std::fabs(xr.stick[0]) - 0.15f) / (kFullStick - 0.15f), 0.0f, 1.0f);
        if (stick > std::fabs(Memory::ReadFloat32(out + 4u))) {
            Memory::WriteFloat32(out + 4u, std::copysign(stick, xr.stick[0]));
        }
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    // The board leans as far as the game steers, and a landing only counts when it lies nearly level (0x805A1E74:
    // side lean up to 0.6). In the air the handle steers less, so that only a handle held on edge spoils it.
    g_wkb.airSteer += std::clamp((g_wkb.airborne ? 1.0f : 0.0f) - g_wkb.airSteer, -kAirEase, kAirEase);
    if ((mask & 1u) != 0u && g_wkb.airSteer > 0.0f) {
        const float steer = Memory::ReadFloat32(out + 4u);
        const float edge = std::clamp((std::fabs(steer) - kAirFree) / (1.0f - kAirFree), 0.0f, 1.0f);
        const float scale = kAirSteer + (1.0f - kAirSteer) * edge;
        Memory::WriteFloat32(out + 4u, steer * (1.0f + (scale - 1.0f) * g_wkb.airSteer));
    }
    if (g_wkb.flickFrames > 0u) {
        --g_wkb.flickFrames;
        if ((mask & 4u) != 0u) {
            Memory::WriteFloat32(out + 0x28u, 1.0f);
            if (g_wkb.flickFrames == 0u && g_wkb.logs < 60u) {
                ++g_wkb.logs;
                std::fprintf(stderr, "[wsr-vr] wkb flick steer=%.2f\n", Memory::ReadFloat32(out + 4u));
            }
        }
    }
}

bool HandleLiveLocked() noexcept {
    return g_wkbFirstPerson.load(std::memory_order_relaxed) && g_wkb.hasRigPose && g_wkb.handleFrame != 0u &&
           g_policy.guest_frame_counter - g_wkb.handleFrame <= 3u;
}

// Level, away from the player: the rope's side of the handle.
Vec3 HandleAheadLocked() noexcept {
    Vec3 z = detail::Cross(Vec3{0.0f, 1.0f, 0.0f}, g_wkb.handleRight);
    detail::Normalize(z);
    return z;
}

// The scenes whose pages (practice, hints) keep the world in VR: Wakeboarding and the vehicle sports.
bool PageScene() noexcept {
    const int32_t scene = WsrVRCurrentSceneId();
    return (scene == 12 && g_wkbFirstPerson.load(std::memory_order_relaxed)) ||
           (IsVehScene(scene) && g_vehFirstPerson.load(std::memory_order_relaxed));
}

// After the scene's update 0x80361CEC(scene). A practice page asks for a pause (+0x618 bit 4); the update then sets bit 2
// and bit 0x2000 of the object manager's +0x66, which stops the 3D world: the game shows a grey still picture instead,
// which VR does not draw. Without 0x2000 the game stays paused and the world stands still around the player.
void WkbSceneStep(uint32_t scene, uint32_t objects) noexcept {
    if (!PageScene() || !Memory::Contains(scene, 0x61Cu) || (Memory::Read16(scene + 0x618u) & 4u) == 0u || !Memory::Contains(objects, 0x68u)) {
        return;
    }
    const uint16_t flags = Memory::Read16(objects + 0x66u);
    if ((flags & 0x2000u) != 0u) {
        Memory::Write16(objects + 0x66u, static_cast<uint16_t>(flags & ~0x2000u));
        std::fprintf(stderr, "[wsr-vr] page: world kept (VR), scene=%d\n", WsrVRCurrentSceneId());
    }
    if (WsrVRCurrentSceneId() != 12) {
        return;
    }
    // The player's element is not updated during a pause, the handle still follows the hands.
    const DrivingSnapshot driving = OpenXRReadDriving();
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (g_wkb.hasRigPose) {
        HandsStepLocked(driving);
        g_wkb.flickFrames = 0u;
    }
}

// The scene's draw step 0x80361A48(scene) first poses (vtable +0x30) the elements the update picked, then picks the ones
// to draw (0x803625A8: +0xC count, +0xE picked, +0x10 elements, +0x14 their indices; element +8 bit 1 = in use). With
// +0x618 bit 2 (paused) both are only the few with a pause flag, so no water, boat, board or rope. During a practice page
// all are drawn, and the riders (in the vehicle sports every element: a vehicle is only drawn when posed) are posed so the
// handle stays in the hands. Posing puts their models on the water's two lists (0x8028A2A0, 0x8028A2AC), which only the
// paused update of the water empties: g_wkbPagePose skips that, or a list grows over the water's own buffers. They keep the
// models of the last live frame.
void WkbSceneDraw(CpuContext* ctx, void (*original)(CpuContext*)) {
    const uint32_t flags = ctx->gpr[3] + 0x618u;
    const bool wakeboarding = WsrVRCurrentSceneId() == 12;
    const bool page = PageScene() && Memory::Contains(flags, 2u) && (Memory::Read16(flags) & 6u) == 6u;
    if (page) {
        Memory::Write16(flags, static_cast<uint16_t>(Memory::Read16(flags) & ~2u));
        const uint32_t list = ctx->gpr[3] + 0xCu, count = Memory::Read16(list);
        const uint32_t elements = WkbPtr(list + 4u, count * 4u), picked = WkbPtr(list + 8u, count * 2u);
        if (elements != 0u && picked != 0u) {
            uint32_t n = Memory::Read16(list + 2u);
            const auto listed = [&](uint32_t i) {
                for (uint32_t k = 0; k < n; ++k) {
                    if (Memory::Read16(picked + k * 2u) == i) {
                        return true;
                    }
                }
                return false;
            };
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t element = WkbPtr(elements + i * 4u, 0x14u);
                if (element != 0u && (Memory::Read8(element + 8u) & 1u) != 0u &&
                    (wakeboarding ? Memory::Read32(element + 0x10u) == kRiderVtable : !listed(i)) && n < count) {
                    Memory::Write16(picked + n * 2u, static_cast<uint16_t>(i));
                    ++n;
                }
            }
            Memory::Write16(list + 2u, static_cast<uint16_t>(n));
        }
    }
    if (wakeboarding) {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        g_wkb.hasDrawn = g_wkb.hasRigPose;
        g_wkb.drawnEye = g_wkb.lastEyePos;
        g_wkb.drawnYaw = g_wkb.yaw;
    }
    g_wkbPagePose = page;
    original(ctx);
    g_wkbPagePose = false;
    if (page) {
        Memory::Write16(flags, static_cast<uint16_t>(Memory::Read16(flags) | 2u));
    }
}

// The rope 0x805B0A40(rope): a line strip from +8 (the boat) over 40 points from +0x22C to the handle, in world space
// with the view 0x807CF5F8. For the draw it is bent to end at the handle in the player's hands, more the nearer a point
// is to it. It is also drawn relative to that end, whose position goes into the matrix: VR frame interpolation moves
// draws by their matrices, and a rope in world space stayed a frame ahead of the handle.
void WkbRopeDraw(CpuContext* ctx, void (*original)(CpuContext*)) {
    const uint32_t boatEnd = ctx->gpr[3] + 8u, points = ctx->gpr[3] + 0x22Cu;
    Vec3 to{};
    bool live = false;
    if (WsrVRCurrentSceneId() == 12) {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        live = HandleLiveLocked();
        const Vec3 ahead = HandleAheadLocked();
        const Vec3& at = g_wkb.handlePos;
        const float reach = kRopeAhead * kHandleScale;
        to = {at.x + ahead.x * reach, at.y + ahead.y * reach, at.z + ahead.z * reach};
    }
    const uint32_t last = points + (kRopePoints - 1u) * 12u;
    if (!live || !Memory::Contains(boatEnd, 12u) || !Memory::Contains(points, kRopePoints * 12u) ||
        !Memory::Contains(kGameView, 48u)) {
        original(ctx);
        return;
    }
    const float end[3]{to.x, to.y, to.z};
    float off[3]{};
    for (uint32_t k = 0; k < 3u; ++k) {
        off[k] = end[k] - Memory::ReadFloat32(last + k * 4u);
    }
    if (!(std::sqrt(off[0] * off[0] + off[1] * off[1] + off[2] * off[2]) < 40.0f)) {  // (also for NaN)
        original(ctx);  // another rider's rope
        return;
    }
    std::array<uint32_t, 3u + kRopePoints * 3u + 12u> saved{};
    const auto address = [&](uint32_t i) {
        return i < 3u ? boatEnd + i * 4u : i < 3u + kRopePoints * 3u ? points + (i - 3u) * 4u : kGameView + (i - 3u - kRopePoints * 3u) * 4u;
    };
    for (uint32_t i = 0; i < saved.size(); ++i) {
        saved[i] = Memory::Read32(address(i));
    }
    for (uint32_t i = 0; i < 3u + kRopePoints * 3u; ++i) {  // (the boat's end is number 0 and stays)
        const float t = static_cast<float>(i / 3u) / static_cast<float>(kRopePoints);
        Memory::WriteFloat32(address(i), Memory::ReadFloat32(address(i)) + off[i % 3u] * t - end[i % 3u]);
    }
    for (uint32_t row = 0; row < 3u; ++row) {
        const uint32_t m = kGameView + row * 16u;
        Memory::WriteFloat32(m + 12u, Memory::ReadFloat32(m) * end[0] + Memory::ReadFloat32(m + 4u) * end[1] +
                                          Memory::ReadFloat32(m + 8u) * end[2] + Memory::ReadFloat32(m + 12u));
    }
    original(ctx);
    for (uint32_t i = 0; i < saved.size(); ++i) {
        Memory::Write32(address(i), saved[i]);
    }
}

// The matrix of each bone of a model: calls f(name, address) with ScnMdl +0xEC by ResNode mtxID (+0x10).
template <typename F>
void ForBones(uint32_t scnMdlAddr, F&& f) noexcept {
    const uint32_t resMdl = Memory::Read32(scnMdlAddr + 0xE8u), world = Memory::Read32(scnMdlAddr + 0xECu);
    if (!Memory::Contains(resMdl, 0x4Cu) || Memory::Read32(resMdl) != 0x4D444C30u || Memory::Read32(resMdl + 0x14u) == 0u) {
        return;
    }
    const uint32_t dic = resMdl + Memory::Read32(resMdl + 0x14u);
    const uint32_t count = Memory::Contains(dic, 8u) ? std::min(Memory::Read32(dic + 4u), 64u) : 0u;
    for (uint32_t i = 1u; i <= count && Memory::Contains(dic + 8u + i * 16u, 16u); ++i) {
        const uint32_t entry = dic + 8u + i * 16u, nameAddr = dic + Memory::Read32(entry + 8u);
        const uint32_t node = dic + Memory::Read32(entry + 12u);
        char name[20]{};
        for (uint32_t k = 0; k < sizeof(name) - 1u && Memory::Contains(nameAddr + k, 1u); ++k) {
            name[k] = static_cast<char>(Memory::Read8(nameAddr + k));
            if (name[k] == 0) {
                break;
            }
        }
        const uint32_t mtx = Memory::Contains(node, 0x14u) ? world + Memory::Read32(node + 0x10u) * 48u : 0u;
        if (mtx != 0u && Memory::Contains(mtx, 48u)) {
            f(static_cast<const char*>(name), mtx);
        }
    }
}

Vec3 MtxPos(uint32_t mtx) noexcept {
    return {Memory::ReadFloat32(mtx + 12u), Memory::ReadFloat32(mtx + 28u), Memory::ReadFloat32(mtx + 44u)};
}
}  // namespace

bool WkbAnchorLocked(Mtx34& vVr, float& upm) noexcept {
    const auto& w = g_wkb;
    if (!w.hasRigPose) {
        return false;
    }
    const float yaw = w.hasDrawn ? w.drawnYaw : w.yaw;
    const float c = std::cos(yaw), s = std::sin(yaw);
    const Vec3& e = w.hasDrawn ? w.drawnEye : w.lastEyePos;
    vVr = {c, 0.0f, -s, -(c * e.x - s * e.z), 0.0f, 1.0f, 0.0f, -e.y, s, 0.0f, c, -(s * e.x + c * e.z)};
    upm = w.upm;
    return true;
}

bool WkbOwnHeadLocked(const Vec3& p) noexcept {
    const auto& w = g_wkb;
    return g_wkbFirstPerson.load(std::memory_order_relaxed) && w.hasRigPose &&
           std::hypot(p.x - w.bodyPos.x, p.z - w.bodyPos.z) < 14.0f && std::fabs(p.y - w.bodyPos.y) < 18.0f;
}

// Before a model's CALC_VIEW (0x8018FCD0 / 0x801930C0, task 4), first person: the rider keeps only the legs, which stand
// on the board under the player, and the handle goes into the player's hands. The game computes both again every frame.
void WsrVRWkbPoseModel(uint32_t scnMdlAddr) noexcept {
    if (!g_wkbFirstPerson.load(std::memory_order_relaxed) || !Memory::Contains(scnMdlAddr, 0xF0u)) {
        return;
    }
    const uint32_t resMdl = Memory::Read32(scnMdlAddr + 0xE8u);
    if (!Memory::Contains(resMdl, 0x4Cu) || Memory::Read32(resMdl) != 0x4D444C30u) {
        return;
    }
    char model[32]{};
    ReadResMdlName(resMdl, model, sizeof(model));
    const bool rider = std::strncmp(model, "WS2_ava", 7) == 0;
    if (!rider && std::strcmp(model, "WS2_wkb_wakeboard") != 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    const auto& w = g_wkb;
    if (!w.hasRigPose) {
        return;
    }
    const auto own = [&](const Vec3& p) { return std::hypot(p.x - w.bodyPos.x, p.z - w.bodyPos.z) < 14.0f; };
    if (rider) {
        std::array<uint32_t, 64> trunk{};
        uint32_t count = 0u, hip = 0u;
        ForBones(scnMdlAddr, [&](const char* name, uint32_t mtx) {
            hip = std::strcmp(name, "hip") == 0 ? mtx : hip;
            if (std::strncmp(name, "leg_", 4) != 0 && std::strncmp(name, "ankle_", 6) != 0 && count < trunk.size()) {
                trunk[count++] = mtx;
            }
        });
        if (hip == 0u || !own(MtxPos(hip))) {
            return;
        }
        const Vec3 at = MtxPos(hip);
        const float p[3]{at.x, at.y, at.z};
        for (uint32_t n = 0; n < count; ++n) {
            for (uint32_t i = 0; i < 12u; ++i) {
                Memory::WriteFloat32(trunk[n] + i * 4u, i % 4u == 3u ? p[i / 4u] : 0.0f);
            }
        }
        return;
    }
    uint32_t handle = 0u, left = 0u, right = 0u;
    ForBones(scnMdlAddr, [&](const char* name, uint32_t mtx) {
        handle = std::strcmp(name, "handle_model") == 0 ? mtx : handle;
        left = std::strcmp(name, "loc_handle_L") == 0 ? mtx : left;
        right = std::strcmp(name, "loc_handle_R") == 0 ? mtx : right;
    });
    if (handle == 0u || left == 0u || right == 0u || !own(MtxPos(handle)) || !HandleLiveLocked()) {
        return;
    }
    // Which way the bar lies in the bone's own axes.
    const Vec3 l = MtxPos(left), r = MtxPos(right);
    const float bar = (r.x - l.x) * Memory::ReadFloat32(handle) + (r.y - l.y) * Memory::ReadFloat32(handle + 16u) +
                      (r.z - l.z) * Memory::ReadFloat32(handle + 32u);
    const float sign = bar < 0.0f ? -1.0f : 1.0f;
    const Vec3 x{w.handleRight.x * sign, w.handleRight.y * sign, w.handleRight.z * sign};
    Vec3 z = detail::Cross(x, Vec3{0.0f, 1.0f, 0.0f});
    detail::Normalize(z);
    const Vec3 y = detail::Cross(z, x);
    const Vec3& at = w.handlePos;
    const float m[12]{x.x, y.x, z.x, at.x, x.y, y.y, z.y, at.y, x.z, y.z, z.z, at.z};
    for (uint32_t i = 0; i < 12u; ++i) {
        Memory::WriteFloat32(handle + i * 4u, i % 4u == 3u ? m[i] : m[i] * kHandleScale);
    }
}

// The game's remote, held sideways with + to the left as it asks: its tip is the handle's left end. The game reads the
// MotionPlus directions relative to that hold (0x805968C4: neutral = tip along -Z, buttons up), so the handle's tilt is
// the remote's pitch and which way the player faces is left out. `out` = its orientation (KPAD world from remote).
bool WsrVRWkbRemotePose(float out[9]) noexcept {
    if (WsrVRCurrentSceneId() != 12 || !g_wkbFirstPerson.load(std::memory_order_relaxed)) {
        return false;
    }
    Vec3 mid{}, right{};
    float raised = 0.0f;
    if (!HandleInSeat(OpenXRReadDriving(), mid, right, raised)) {
        return false;
    }
    const float s = raised, c = std::sqrt(std::max(0.0f, 1.0f - raised * raised));
    const float m[9]{1.0f, 0.0f, 0.0f, 0.0f, c, s, 0.0f, -s, c};
    std::copy(m, m + 9, out);
    return true;
}


bool WkbPagePosing() noexcept { return g_wkbPagePose; }
}  // namespace mkw::vr

extern "C" void WsrWkbPlayer_80589984(CpuContext* ctx) {
    const uint32_t element = ctx->gpr[3];
    MKW_GUEST_FUNC(80589984)(ctx);
    mkw::vr::WkbPlayerStep(element);
    mkw::vr::VehNotePlayer(5, element);  // Power Cruising shares the class
}
REGISTER_NATIVE_FUNCTION_AS(0x80589984, WsrWkbPlayer_80589984, "WsrWkbPlayer_80589984");

extern "C" void WsrWkbScene_80361cec(CpuContext* ctx) {
    const uint32_t scene = ctx->gpr[3], manager = ctx->gpr[13] - 0x326Cu;
    MKW_GUEST_FUNC(80361CEC)(ctx);
    if (Memory::Contains(manager, 4u)) {
        mkw::vr::WkbSceneStep(scene, Memory::Read32(manager));
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x80361CEC, WsrWkbScene_80361cec, "WsrWkbScene_80361cec");

extern "C" void WsrWkbSceneDraw_80361a48(CpuContext* ctx) {
    mkw::vr::WkbSceneDraw(ctx, [](CpuContext* c) { MKW_GUEST_FUNC(80361A48)(c); });
}
REGISTER_NATIVE_FUNCTION_AS(0x80361A48, WsrWkbSceneDraw_80361a48, "WsrWkbSceneDraw_80361a48");

// The water's two lists of models 0x8028A2A0(water, model) and 0x8028A2AC(water, model).
extern "C" void WsrWkbReflect_8028a2a0(CpuContext* ctx) {
    if (!mkw::vr::WkbPagePosing()) {
        MKW_GUEST_FUNC(8028A2A0)(ctx);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8028A2A0, WsrWkbReflect_8028a2a0, "WsrWkbReflect_8028a2a0");

extern "C" void WsrWkbReflect_8028a2ac(CpuContext* ctx) {
    if (!mkw::vr::WkbPagePosing()) {
        MKW_GUEST_FUNC(8028A2AC)(ctx);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8028A2AC, WsrWkbReflect_8028a2ac, "WsrWkbReflect_8028a2ac");

extern "C" void WsrWkbInput_80596c30(CpuContext* ctx) {
    const uint32_t controller = ctx->gpr[3], out = ctx->gpr[4];
    MKW_GUEST_FUNC(80596C30)(ctx);
    mkw::vr::WkbInputStep(controller, out);
    mkw::vr::VehJetSkiInput(controller, out);
}
REGISTER_NATIVE_FUNCTION_AS(0x80596C30, WsrWkbInput_80596c30, "WsrWkbInput_80596c30");

extern "C" void WsrWkbRopeDraw_805b0a40(CpuContext* ctx) {
    mkw::vr::WkbRopeDraw(ctx, [](CpuContext* c) { MKW_GUEST_FUNC(805B0A40)(c); });
}
REGISTER_NATIVE_FUNCTION_AS(0x805B0A40, WsrWkbRopeDraw_805b0a40, "WsrWkbRopeDraw_805b0a40");
