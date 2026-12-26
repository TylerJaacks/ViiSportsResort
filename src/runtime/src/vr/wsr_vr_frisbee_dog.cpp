// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frisbee Dog (scene 7, FldScene): first person, picking the disc up at the dog, holding and throwing it by hand.
// Addresses: NOTES.md.

#include "vr/mkw_vr_policy.h"
#include "vr/mkw_vr_culling.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/openxr_driving.h"
#include "vr/openxr_wii_remote.h"
#include "vr/wsr_vr_scene.h"
#include "vr/wsr_vr_throw.h"
#include "wsr_vr_frisbee_dog.h"
#include "wsr_vr_policy_internal.h"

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
#include <mutex>
#include <string>
#include <vector>

namespace mkw::vr {

FldRig g_fld;
// Gates 0x805D56AC (FldPlayer throw launch) in VR scene 7 so MotionPlus auto-throws are blocked.
std::atomic<bool> g_fldAllowThrow{false};
// Gates B/Trigger pickup in VR scene 7 until the right hand reaches near the dog.
std::atomic<bool> g_fldBlockPickupB{false};
// Forces centered valid KPAD IR pointer in VR scene 7 while waiting for pickup and pointing at the dog.
std::atomic<bool> g_fldForceCenterPtr{false};
// Frisbee Dog's hand pointer: cursor updates left to hide it for (set while the player's part runs, so it runs out
// on the pause screen), and whether a menu rather than the round turned it on.
std::atomic<int> g_fldHidePointer{0};
std::atomic<bool> g_fldMenuPointer{false};

bool WsrVRFldBlockPickupB() noexcept {
    return g_fldBlockPickupB.load(std::memory_order_acquire);
}

bool WsrVRFldPickupAimOverride() noexcept {
    return g_fldForceCenterPtr.load(std::memory_order_acquire);
}

void FldPublishDogCalloutLocked(bool immersive) noexcept {
    auto& fr = g_fld;
    static bool s_wasShown = false;
    const bool show = immersive && g_policy.camera_mode == CameraMode::FirstPerson && fr.hasRigPose &&
                      (fr.hasDisc || fr.hasDog) && fr.waitingPickup &&
                      (g_policy.guest_frame_counter - fr.waitingPickupFrame <= 2u) && fr.upm > 0.1f;
    if (!show) {
        fr.waitingPickup = false;
        fr.handNearDog = false;
        mkw::vr::g_fldBlockPickupB.store(false, std::memory_order_release);
        mkw::vr::g_fldForceCenterPtr.store(false, std::memory_order_release);
        if (s_wasShown) {
            aurora_set_stereo_callout_quad(nullptr, 0.0f, 0.0f, nullptr);
            s_wasShown = false;
        }
        return;
    }
    const float upm = fr.upm;
    const float yaw = fr.stanceYaw;
    const float cr = std::cos(yaw), sr = std::sin(yaw);
    const detail::Vec3& eye = fr.lastEyePos;
    const auto worldVecToSeat = [&](float vx, float vy, float vz) -> detail::Vec3 {
        return {(cr * vx - sr * vz) / upm, vy / upm, (sr * vx + cr * vz) / upm};
    };
    const float tSec = std::chrono::duration<float>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const float bob = std::sin(tSec * 3.5f) * 0.025f;
    const detail::Vec3 center{fr.pickupTargetPos.x, fr.pickupTargetPos.y + (0.38f + bob) * upm, fr.pickupTargetPos.z};
    detail::Vec3 toEye{eye.x - center.x, 0.0f, eye.z - center.z};
    if (!detail::Normalize(toEye)) {
        toEye = {0.0f, 0.0f, -1.0f};
    }
    const detail::Vec3 right{toEye.z, 0.0f, -toEye.x};
    const detail::Vec3 sPos = worldVecToSeat(center.x - eye.x, center.y - eye.y, center.z - eye.z);
    const detail::Vec3 sX = worldVecToSeat(right.x * upm, 0.0f, right.z * upm);
    const detail::Vec3 sZ = worldVecToSeat(toEye.x * upm, 0.0f, toEye.z * upm);
    const float seatFromQuad[12]{
        sX.x, 0.0f, sZ.x, sPos.x,
        sX.y, 1.0f, sZ.y, sPos.y,
        sX.z, 0.0f, sZ.z, sPos.z,
    };
    const char* pngPath = fr.handNearDog ? "vr_callouts/fld_pickup_rt_active.png" : "vr_callouts/fld_pickup_rt.png";
    aurora_set_stereo_callout_quad(seatFromQuad, 0.14f, 0.14f, pngPath);
    s_wasShown = true;
}

bool FldComputeHandDiscWorld(const DrivingSnapshot& driving, const detail::Vec3& eyePos, float yaw, float upm,
                             Mtx34& outDiscWorld, detail::Vec3* outHandPos) noexcept {
    Mtx34 wHand{};
    if (!GolfHandWorld(driving, 1, eyePos, yaw, upm, wHand)) {
        return false;
    }
    if (outHandPos != nullptr) {
        *outHandPos = {wHand[3], wHand[7], wHand[11]};
    }
    const Mtx34 handFromDisc{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, -0.11f * upm};
    outDiscWorld = MulMtx34(wHand, handFromDisc);
    return true;
}

void FldObservePosture(uint32_t scnMdlAddr, uint32_t resMdl, uint32_t parentMtxAddr) noexcept {
    if (!Memory::Contains(scnMdlAddr, 0xECu) || !Memory::Contains(resMdl, 0x8Cu)) {
        return;
    }
    char name[48]{};
    const int32_t nameOff = static_cast<int32_t>(Memory::Read32(resMdl + 0x48u));
    const uint32_t nameAddr = static_cast<uint32_t>(static_cast<int32_t>(resMdl) + nameOff);
    if (nameOff > 0 && Memory::Contains(nameAddr, 48u)) {
        for (size_t i = 0; i < sizeof(name) - 1u; ++i) {
            const uint8_t ch = Memory::Read8(nameAddr + static_cast<uint32_t>(i));
            name[i] = static_cast<char>(ch);
            if (ch == 0u) {
                break;
            }
        }
    }
    float m[12]{};
    for (uint32_t i = 0; i < 12u; ++i) {
        m[i] = Memory::ReadFloat32(scnMdlAddr + 0x3Cu + i * 4u);
        if (!detail::IsFiniteFloat(&m[i])) {
            return;
        }
    }
    const detail::Vec3 pos{m[3], m[7], m[11]};
    const float sx = std::sqrt(m[0] * m[0] + m[4] * m[4] + m[8] * m[8]);
    const float bMinY = Memory::ReadFloat32(resMdl + 0x6Cu);
    const float bMaxY = Memory::ReadFloat32(resMdl + 0x78u);
    const float bboxH = std::fabs(bMaxY - bMinY);
    const uint32_t flags = Memory::Read32(scnMdlAddr + 0xCCu);

    bool hideBody = false;
    bool unhideBody = false;
    bool writeHeldDisc = false;
    Mtx34 heldDiscWorld{};
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& fr = g_fld;
        bool known = false;
        for (uint32_t i = 0; i < fr.seenCount; ++i) {
            if (std::strncmp(fr.seenNames[i], name, sizeof(name)) == 0) {
                known = true;
                break;
            }
        }
        if (!known && fr.seenCount < 60u) {
            std::strncpy(fr.seenNames[fr.seenCount], name, sizeof(name) - 1u);
            fr.seenNames[fr.seenCount][sizeof(name) - 1u] = '\0';
            ++fr.seenCount;
            detail::Vec3 cam{};
            if (g_policy.last_scene_view_valid) {
                const auto& v = g_policy.last_scene_view;
                cam = {-(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]), -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]),
                       -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11])};
            }
            std::fprintf(stderr,
                         "[wsr-vr] fld-census mdl=0x%08X name=%s pos=(%.2f,%.2f,%.2f) bboxH=%.2f scale=%.2f "
                         "flags=0x%08X cam=(%.1f,%.1f,%.1f)\n",
                         scnMdlAddr, name[0] ? name : "?", pos.x, pos.y, pos.z, bboxH, sx, flags, cam.x, cam.y, cam.z);
        }
        if (std::strncmp(name, "WS2_ava", 7) == 0) {
            bool take = !fr.hasAvatar || fr.avatarMdl == scnMdlAddr;
            if (!take && g_policy.last_scene_view_valid) {
                const auto& v = g_policy.last_scene_view;
                const detail::Vec3 cam{-(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]),
                                       -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]),
                                       -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11])};
                const float dNew = (pos.x - cam.x) * (pos.x - cam.x) + (pos.z - cam.z) * (pos.z - cam.z);
                const float dOld = (fr.avatarPos.x - cam.x) * (fr.avatarPos.x - cam.x) +
                                   (fr.avatarPos.z - cam.z) * (fr.avatarPos.z - cam.z);
                take = dNew < dOld;
            }
            if (take) {
                fr.hasAvatar = true;
                fr.avatarMdl = scnMdlAddr;
                fr.avatarPos = pos;
                detail::Vec3 fwd{m[2], 0.0f, m[10]};
                if (detail::Normalize(fwd)) {
                    fr.avatarFwd = fwd;
                }
                if (sx > 0.2f && sx < 5.0f) {
                    fr.avatarScale = sx;
                }
                if (fr.hasRigPose && g_policy.camera_mode == CameraMode::FirstPerson &&
                    SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace) {
                    hideBody = true;
                } else {
                    unhideBody = true;
                }
            }
        } else if (std::strncmp(name, "WS2_fld_dog_model", 17) == 0) {
            fr.hasDog = true;
            fr.dogPos = pos;
        } else if (std::strncmp(name, "WS2_fld_disk", 12) == 0) {
            if (std::strcmp(name, "WS2_fld_disk") == 0) {
                if (!fr.hasDisc) {
                    std::fprintf(stderr,
                                 "[wsr-vr] fld disc mdl=0x%08X name=%s pos=(%.2f,%.2f,%.2f) bboxH=%.2f scale=%.2f\n",
                                 scnMdlAddr, name, pos.x, pos.y, pos.z, bboxH, sx);
                }
                fr.hasDisc = true;
                fr.discMdl = scnMdlAddr;
                fr.discPos = pos;
            }
            if (fr.diskHeld && g_policy.guest_frame_counter - fr.diskHeldFrame <= 2u && fr.hasRigPose &&
                g_policy.camera_mode == CameraMode::FirstPerson &&
                SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace) {
                writeHeldDisc = true;
                heldDiscWorld = fr.handDiscWorld;
            } else if (!fr.diskHeld && fr.flightTraceThrows > 0u && fr.flightTraceThrows <= 3u) {
                ++fr.flightTraceTicks;
                if (fr.flightTraceTicks <= 180u && (fr.flightTraceTicks % 15u) == 0u) {
                    std::fprintf(stderr, "[wsr-vr] fld fly t=%u f=%u pos=(%.2f,%.2f,%.2f)\n",
                                 fr.flightTraceThrows, fr.flightTraceTicks, pos.x, pos.y, pos.z);
                }
            }
        }
    }
    if (writeHeldDisc) {
        Mtx34 local = heldDiscWorld;
        if (parentMtxAddr != 0u && Memory::Contains(parentMtxAddr, 48u)) {
            Mtx34 parent{};
            for (uint32_t i = 0; i < 12u; ++i) {
                parent[i] = Memory::ReadFloat32(parentMtxAddr + i * 4u);
            }
            Mtx34 inv{};
            if (InvertAffineMtx34(parent, inv)) {
                local = MulMtx34(inv, heldDiscWorld);
            }
        }
        for (uint32_t i = 0; i < 12u; ++i) {
            Memory::WriteFloat32(scnMdlAddr + 0x0Cu + i * 4u, local[i]);
            Memory::WriteFloat32(scnMdlAddr + 0x3Cu + i * 4u, heldDiscWorld[i]);
        }
    }
    if (hideBody || unhideBody) {
        constexpr uint32_t kDisableDrawMask = (1u << 5) | (1u << 6);
        uint32_t f = Memory::Read32(scnMdlAddr + 0xCCu);
        f = hideBody ? (f | kDisableDrawMask) : (f & ~kDisableDrawMask);
        Memory::Write32(scnMdlAddr + 0xCCu, f);
    }
}

}  // namespace mkw::vr

// Frisbee Dog (scene 7, FldScene): skip starting practice in VR (verified in func_805DC66C.cpp & func_805DD670.cpp:
// 0x805DC66C checks Minus 0x1000, sets *(obj + 156) = 1, and returns 1 when *(obj + 156) != 0).
extern "C" void WsrFldPracticeSkip_805dc66c(CpuContext* ctx) {
    const uint32_t obj = ctx->gpr[3];
    if (mkw::vr::WsrVRCurrentSceneId() == 7 && mkw::vr::MkwVRPolicySessionActive() &&
        Memory::Contains(obj + 156u, 1u) && Memory::Read8(obj + 156u) == 0u) {
        Memory::Write8(obj + 156u, 1u);
        static std::atomic<uint32_t> s_logs{0};
        if (s_logs.fetch_add(1u) < 8u) {
            std::fprintf(stderr, "[wsr-vr] fld practice skipped (obj 0x%08X +156 0 -> 1)\n", obj);
        }
    }
    MKW_GUEST_FUNC(805DC66C)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x805DC66C, WsrFldPracticeSkip_805dc66c, "WsrFldPracticeSkip_805dc66c");

// Frisbee Dog (scene 7, FldScene): skip "Point the Wii Remote at the middle of the screen." banner in VR
// (verified in func_805D9184.cpp lines 140-159: sets *(ui + 256) |= 16 on ui = *(*(*(r13 - 12968) + 348) + 156)
// and immediately checks (*(ui + 256) & 2) != 0 before closing the banner via 0x805C8D94 / 0x805C8EAC).
extern "C" void WsrFldPointSkip_805d9184(CpuContext* ctx) {
    if (mkw::vr::WsrVRCurrentSceneId() == 7 && mkw::vr::MkwVRPolicySessionActive()) {
        const uint32_t p1Addr = ctx->gpr[13] - 12968u;
        if (Memory::Contains(p1Addr, 4u)) {
            const uint32_t p1 = Memory::Read32(p1Addr);
            if (p1 != 0u && Memory::Contains(p1 + 348u, 4u)) {
                const uint32_t p2 = Memory::Read32(p1 + 348u);
                if (p2 != 0u && Memory::Contains(p2 + 156u, 4u)) {
                    const uint32_t ui = Memory::Read32(p2 + 156u);
                    if (ui != 0u && Memory::Contains(ui + 256u, 1u)) {
                        const uint8_t flags = Memory::Read8(ui + 256u);
                        if ((flags & 2u) == 0u) {
                            Memory::Write8(ui + 256u, static_cast<uint8_t>(flags | 2u));
                            static std::atomic<uint32_t> s_logs{0};
                            if (s_logs.fetch_add(1u) < 8u) {
                                std::fprintf(stderr, "[wsr-vr] fld point-at-screen skipped (ui 0x%08X +256 0x%02X -> 0x%02X)\n",
                                             ui, flags, static_cast<unsigned>(flags | 2u));
                            }
                        }
                    }
                }
            }
        }
    }
    MKW_GUEST_FUNC(805D9184)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x805D9184, WsrFldPointSkip_805d9184, "WsrFldPointSkip_805d9184");

// Frisbee Dog (scene 7, FldScene): 1:1 6DoF disc holding & velocity tracking in Disk State 1 update (func_805E77D4).
// Verified in func_805E98D4.cpp (0x806EB2E8) & func_805E77D4.cpp: State 1 update writes Disk +72..80 (pos) and
// +84..116 (transposed 3x3 rotation), while FldObservePosture poses WS2_fld_disk* directly.
// The swing behind a release: ms before the newest pose, then the hand in metres, so the throw can be tuned from the log.
static void FldLogSwing(const mkw::vr::throwing::Sample* s, uint32_t count, const mkw::vr::throwing::Swing& swing,
                        float mps, const float aim[3]) {
    static uint32_t s_logs = 0u;
    if (s_logs >= 40u) {
        return;
    }
    ++s_logs;
    std::string line;
    char part[64];
    for (uint32_t i = 0u; i < count; ++i) {
        std::snprintf(part, sizeof(part), " %.0f:%.2f,%.2f,%.2f", static_cast<double>(s[0].ns - s[i].ns) * 1e-6, s[i].pos[0],
                      s[i].pos[1], s[i].pos[2]);
        line += part;
    }
    std::fprintf(stderr,
                 "[wsr-vr] fld swing valid=%d mps=%.2f vel=(%.2f,%.2f,%.2f) turn=%.1f rad/s span=%.0f ms ends %.0f ms "
                 "before aim=(%.2f,%.2f) poses%s\n",
                 swing.valid ? 1 : 0, mps, swing.vel[0], swing.vel[1], swing.vel[2], swing.yawRate, swing.spanMs,
                 count != 0u ? static_cast<double>(s[0].ns - s[swing.end].ns) * 1e-6 : 0.0, aim[0], aim[2], line.c_str());
}

extern "C" void WsrFldDiskHeld_805e77d4(CpuContext* ctx) {
    const uint32_t disk = ctx->gpr[3];
    MKW_GUEST_FUNC(805E77D4)(ctx);
    if (mkw::vr::WsrVRCurrentSceneId() != 7 || !mkw::vr::MkwVRPolicySessionActive() || disk == 0u) {
        return;
    }
    bool hasRigPose = false;
    mkw::vr::detail::Vec3 eyePos{};
    float yaw = 0.0f;
    float upm = 10.0f;
    uint64_t frame = 0u;
    {
        std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
        hasRigPose = mkw::vr::g_fld.hasRigPose;
        eyePos = mkw::vr::g_fld.lastEyePos;
        yaw = mkw::vr::g_fld.stanceYaw;
        upm = mkw::vr::g_fld.upm;
        frame = mkw::vr::g_policy.guest_frame_counter;
    }
    if (!hasRigPose) {
        return;
    }
    const mkw::vr::DrivingSnapshot driving = mkw::vr::OpenXRReadDriving();
    mkw::vr::Mtx34 discWorld{};
    mkw::vr::detail::Vec3 handPos{};
    const bool tracked = mkw::vr::FldComputeHandDiscWorld(driving, eyePos, yaw, upm, discWorld, &handPos);
    if (!tracked) {
        // Controller out of sight: a held disc stays where the hand last was, not at the game's MotionPlus pose.
        std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
        auto& fr = mkw::vr::g_fld;
        if (!fr.diskHeld || (fr.state2Ticks != 0u && frame - fr.state2Frame <= 2u)) {
            return;
        }
        fr.diskHeldFrame = frame;
        fr.throwHistCount = 0u;
        discWorld = fr.handDiscWorld;
    }
    mkw::vr::OpenXRWiiRemoteSample xr{};
    const bool hasXr = mkw::vr::OpenXRReadWiiRemote(xr);
    const bool gripHeld = driving.hands[1].squeeze > 0.5f ||
                          (hasXr && (xr.right_grip || (xr.hold & mkw::vr::wii_remote::kButtonB) != 0u));
    const mkw::vr::detail::Vec3 discPos{discWorld[3], discWorld[7], discWorld[11]};
    bool logHeldSession = false;
    if (tracked) {
        std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
        auto& fr = mkw::vr::g_fld;
        if (fr.state2Ticks != 0u && frame - fr.state2Frame <= 2u) {
            // The game still waits for the pick-up. Taking the disc here cleared State 2's centred pointer, so the game
            // never left it: the disc looked held, no throw counted and the round never went on (user 2026-12-23, run
            // base_1798014575: 50 s without a launch).
            fr.diskHeld = false;
            fr.prevGripHeld = false;
            fr.throwHistCount = 0u;
            return;
        }
        // Once the player aims, the disc is in the hand and follows the controller, with the grip held or not.
        const bool aiming = fr.aimFrame != 0u && frame - fr.aimFrame <= 2u;
        if (!gripHeld && !fr.diskHeld && !aiming) {
            // Round 2+ (and Round 7 if Disk State 1 runs without FldPlayer State 2):
            // leave the disc with the dog and keep the RT callout visible until grip is pressed.
            fr.diskHeld = false;
            fr.prevGripHeld = false;
            fr.throwHistCount = 0u;
            if (fr.hasDog || fr.hasDisc) {
                fr.waitingPickup = true;
                fr.waitingPickupFrame = frame;
                fr.handNearDog = true;
                fr.pickupTargetPos = fr.hasDog
                                         ? mkw::vr::detail::Vec3{fr.dogPos.x, fr.dogPos.y + 0.35f * upm, fr.dogPos.z}
                                         : fr.discPos;
            }
            return;
        }
        logHeldSession = !fr.diskHeld;
        if (!fr.prevGripHeld && gripHeld) {
            fr.throwHistCount = 0u;
        }
        // One sample per located pose: a tick can run twice on the same pose, or skip some.
        const uint64_t poseNs = driving.sample_ns != 0u ? driving.sample_ns : driving.published_ns;
        const float perUnit = 1.0f / std::max(upm, 1.0f);
        if (fr.throwHistCount != 0u && poseNs + 500'000'000u < fr.throwHist[0].ns) {
            fr.throwHistCount = 0u;  // the clock restarted; a pose only slightly older is skipped below
        }
        if (fr.throwHistCount == 0u || poseNs > fr.throwHist[0].ns) {
            for (uint32_t i = mkw::vr::FldRig::kThrowHist - 1u; i > 0u; --i) {
                fr.throwHist[i] = fr.throwHist[i - 1u];
                fr.throwBasis[i] = fr.throwBasis[i - 1u];
            }
            fr.throwHist[0] = {{(handPos.x - eyePos.x) * perUnit, (handPos.y - eyePos.y) * perUnit,
                                (handPos.z - eyePos.z) * perUnit},
                               std::atan2(discWorld[8], discWorld[0]),
                               poseNs};
            fr.throwBasis[0] = discWorld;
            fr.throwHistCount = std::min(fr.throwHistCount + 1u, mkw::vr::FldRig::kThrowHist);
        }
        fr.handDiscWorld = discWorld;
        fr.diskHeld = true;
        fr.diskHeldFrame = frame;
        fr.waitingPickup = false;
        fr.handNearDog = false;
        mkw::vr::g_fldBlockPickupB.store(false, std::memory_order_release);
        mkw::vr::g_fldForceCenterPtr.store(false, std::memory_order_release);

        if (fr.prevGripHeld && !gripHeld) {
            const mkw::vr::detail::Vec3 fwd{-std::sin(fr.stanceYaw), 0.0f, -std::cos(fr.stanceYaw)};
            mkw::vr::detail::Vec3 aimFwd = fwd;
            if (driving.head_tracked) {
                const float cY = std::cos(fr.stanceYaw);
                const float sY = std::sin(fr.stanceYaw);
                mkw::vr::detail::Vec3 hf{cY * (-driving.seat_from_head[2]) + sY * (-driving.seat_from_head[10]),
                                         0.0f,
                                         -sY * (-driving.seat_from_head[2]) + cY * (-driving.seat_from_head[10])};
                if (mkw::vr::detail::Normalize(hf)) {
                    aimFwd = hf;
                }
            }
            const float aim[3] = {aimFwd.x, 0.0f, aimFwd.z};
            const mkw::vr::throwing::Swing swing =
                mkw::vr::throwing::MeasureSwing(fr.throwHist, fr.throwHistCount, aim);
            const mkw::vr::detail::Vec3 chord{swing.vel[0], swing.vel[1], swing.vel[2]};
            const float swingMps = std::sqrt(chord.x * chord.x + chord.y * chord.y + chord.z * chord.z);
            FldLogSwing(fr.throwHist, fr.throwHistCount, swing, swingMps, aim);
            if (swing.valid && swingMps >= 0.5f) {
                mkw::vr::detail::Vec3 chordH{chord.x, 0.0f, chord.z};
                mkw::vr::detail::Vec3 horizDir = aimFwd;
                if (mkw::vr::detail::Normalize(chordH)) {
                    const float deltaYaw = std::atan2(aimFwd.z * chordH.x - aimFwd.x * chordH.z,
                                                      aimFwd.x * chordH.x + aimFwd.z * chordH.z);
                    const float outYaw = std::clamp(deltaYaw * 0.42f, -0.42f, 0.42f);
                    const float cOut = std::cos(outYaw);
                    const float sOut = std::sin(outYaw);
                    horizDir = {aimFwd.x * cOut + aimFwd.z * sOut, 0.0f, -aimFwd.x * sOut + aimFwd.z * cOut};
                }
                const float horizLen = std::sqrt(chord.x * chord.x + chord.z * chord.z);
                const float pitch =
                    std::clamp(std::atan2(chord.y, std::max(horizLen, 1.0e-4f)) * 0.40f + 0.02f, -0.06f, 0.16f);
                const mkw::vr::detail::Vec3 dir{horizDir.x * std::cos(pitch), std::sin(pitch),
                                                horizDir.z * std::cos(pitch)};
                // Matched to the game's own launch speed for the same swings: 0.68-0.80 at 6.4-8.1 m/s of hand speed
                // (run base_1798086606, user: "now throws too hard" with 0.34 + 0.080 per m/s up to 0.96).
                const float launchSp = std::clamp(0.36f + swingMps * 0.050f, 0.36f, 0.86f);
                fr.releasePending = true;
                fr.releaseFrame = frame;
                fr.releasePos = discPos;
                fr.releaseVel = {dir.x * launchSp, dir.y * launchSp, dir.z * launchSp};
                fr.releaseBasis = fr.throwBasis[swing.end];
                fr.releaseSpinY = swing.yawRate <= -1.5f ? -1.0f : 1.0f;
                fr.releaseSwingMps = swingMps;
            }
            // Let go without a swing: the disc stays in the hand and keeps following the controller. Giving it back to
            // the game here showed its MotionPlus pose (user 2026-12-23).
        }
        fr.prevGripHeld = gripHeld;
    }
    if (logHeldSession) {
        static std::atomic<uint32_t> s_heldLogs{0};
        if (s_heldLogs.fetch_add(1u) < 16u) {
            std::fprintf(stderr, "[wsr-vr] fld held-tick disk=0x%08X pos=(%.2f,%.2f,%.2f) grip=%d\n",
                         disk, discPos.x, discPos.y, discPos.z, gripHeld ? 1 : 0);
        }
    }

    if (Memory::Contains(disk + 72u, 12u)) {
        Memory::WriteFloat32(disk + 72u, discPos.x);
        Memory::WriteFloat32(disk + 76u, discPos.y);
        Memory::WriteFloat32(disk + 80u, discPos.z);
    }
    if (Memory::Contains(disk + 84u, 36u)) {
        // Disk +84..116 stores transposed 3x3 rotation with RotZ(180 deg) (-col0, -col1, +col2)
        // so DiskPhysics (+Y down) matches func_805E77D4.cpp lines 84-172 (128.0 FIdx = 180 deg).
        Memory::WriteFloat32(disk + 84u, -discWorld[0]);
        Memory::WriteFloat32(disk + 88u, -discWorld[4]);
        Memory::WriteFloat32(disk + 92u, -discWorld[8]);
        Memory::WriteFloat32(disk + 96u, -discWorld[1]);
        Memory::WriteFloat32(disk + 100u, -discWorld[5]);
        Memory::WriteFloat32(disk + 104u, -discWorld[9]);
        Memory::WriteFloat32(disk + 108u, discWorld[2]);
        Memory::WriteFloat32(disk + 112u, discWorld[6]);
        Memory::WriteFloat32(disk + 116u, discWorld[10]);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x805E77D4, WsrFldDiskHeld_805e77d4, "WsrFldDiskHeld_805e77d4");

// Frisbee Dog (scene 7, FldScene): diagnostic wrapper on dog-chase trigger (0x805D55A0) to verify
// the dog receives our 6DoF launch position & velocity.
extern "C" void WsrFldDogChase_805d55a0(CpuContext* ctx) {
    const uint32_t player = ctx->gpr[3];
    MKW_GUEST_FUNC(805D55A0)(ctx);
    if (mkw::vr::WsrVRCurrentSceneId() == 7 && mkw::vr::MkwVRPolicySessionActive() &&
        player != 0u && Memory::Contains(player + 476u, 4u)) {
        const uint32_t disk = Memory::Read32(player + 476u);
        if (disk != 0u && Memory::Contains(disk + 412u, 4u)) {
            const uint32_t phys = Memory::Read32(disk + 412u);
            if (phys != 0u && Memory::Contains(phys + 16u, 4u)) {
                const uint32_t body = Memory::Read32(phys + 16u);
                if (body != 0u && Memory::Contains(body + 4u, 24u)) {
                    static std::atomic<uint32_t> s_chaseLogs{0};
                    if (s_chaseLogs.fetch_add(1u) < 16u) {
                        std::fprintf(stderr,
                                     "[wsr-vr] fld dog-chase player=0x%08X pos=(%.2f,%.2f,%.2f) vel=(%.2f,%.2f,%.2f)\n",
                                     player, Memory::ReadFloat32(body + 4u), Memory::ReadFloat32(body + 8u),
                                     Memory::ReadFloat32(body + 12u), Memory::ReadFloat32(body + 16u),
                                     Memory::ReadFloat32(body + 20u), Memory::ReadFloat32(body + 24u));
                    }
                }
            }
        }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x805D55A0, WsrFldDogChase_805d55a0, "WsrFldDogChase_805d55a0");

// Frisbee Dog (scene 7, FldScene): the game's own swing detector, on the player's swing part (player +152), called from
// 0x805D7CD4 each frame. On a flick it sets flag +92 (player +0xF4) bit 1 and the swing machine +44 (player +196) to 3
// (thrown), then calls the throw 0x805D56AC, which we block. Aim then left for the after-throw wait (state 5) with the
// disc still in the hand, and nothing could throw it any more. With bit 1 already set the detector still reads the
// motion but stops at 0x805B7144, before it marks a throw.
extern "C" void WsrFldSwingDetect_805b7028(CpuContext* ctx) {
    const uint32_t swing = ctx->gpr[3];
    if (mkw::vr::WsrVRCurrentSceneId() != 7 || !mkw::vr::MkwVRPolicySessionActive() || swing == 0u ||
        !Memory::Contains(swing + 92u, 2u)) {
        MKW_GUEST_FUNC(805B7028)(ctx);
        return;
    }
    mkw::vr::g_fldHidePointer.store(40, std::memory_order_relaxed);  // 4 cursors, 10 frames
    const uint16_t before = Memory::Read16(swing + 92u);
    Memory::Write16(swing + 92u, static_cast<uint16_t>(before | 2u));
    MKW_GUEST_FUNC(805B7028)(ctx);
    const uint16_t after = Memory::Read16(swing + 92u);
    Memory::Write16(swing + 92u, static_cast<uint16_t>((after & ~2u) | (before & 2u)));
}
REGISTER_NATIVE_FUNCTION_AS(0x805B7028, WsrFldSwingDetect_805b7028, "WsrFldSwingDetect_805b7028");

// CursorMgr: turn a player's pointer on or off (r3 = CursorMgr, r4 = player or -1, r5 = on). Frisbee Dog's round turns
// it on at 0x805DA3C8 and never off; the pause screen does it at 0x80220F88. Any other caller is a menu that needs it.
extern "C" void WsrCursorEnable_80264058(CpuContext* ctx) {
    if (mkw::vr::WsrVRCurrentSceneId() == 7 && ctx->gpr[5] != 0u && ctx->lr != 0x80220F8Cu) {
        const bool menu = ctx->lr != 0x805DA3CCu;
        if (mkw::vr::g_fldMenuPointer.exchange(menu, std::memory_order_relaxed) != menu) {
            std::fprintf(stderr, "[wsr-vr] fld pointer turned on by %s (lr=0x%08X)\n", menu ? "a menu" : "the round",
                         ctx->lr);
        }
    }
    MKW_GUEST_FUNC(80264058)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80264058, WsrCursorEnable_80264058, "WsrCursorEnable_80264058");

// The hand pointer of one player (4 of them, updated each frame by 0x80241DD4): effects placed at +36 while +52 is set,
// else at the game's own off-screen spot. During a Frisbee Dog round it is drawn there; the pointer itself still works,
// the pick-up needs it.
extern "C" void WsrCursorUpdate_8024c754(CpuContext* ctx) {
    const uint32_t cursor = ctx->gpr[3];
    if (mkw::vr::WsrVRCurrentSceneId() != 7 || mkw::vr::g_fldHidePointer.load(std::memory_order_relaxed) <= 0) {
        MKW_GUEST_FUNC(8024C754)(ctx);
        return;
    }
    mkw::vr::g_fldHidePointer.fetch_sub(1, std::memory_order_relaxed);
    bool hide = !mkw::vr::g_fldMenuPointer.load(std::memory_order_relaxed) && mkw::vr::MkwVRPolicySessionActive() &&
                cursor != 0u && Memory::Contains(cursor + 52u, 1u);
    if (hide) {
        std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
        hide = mkw::vr::SelectPresentation(mkw::vr::g_policy) == mkw::vr::VRPresentationMode::ImmersiveRace;
    }
    if (!hide) {
        MKW_GUEST_FUNC(8024C754)(ctx);
        return;
    }
    const uint8_t shown = Memory::Read8(cursor + 52u);
    Memory::Write8(cursor + 52u, 0u);
    MKW_GUEST_FUNC(8024C754)(ctx);
    Memory::Write8(cursor + 52u, shown);
    static std::atomic<uint32_t> s_logs{0};
    if (shown != 0u && s_logs.fetch_add(1u) == 0u) {
        std::fprintf(stderr, "[wsr-vr] fld pointer 0x%08X hidden\n", cursor);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8024C754, WsrCursorUpdate_8024c754, "WsrCursorUpdate_8024c754");

// The bookkeeping of the game's own throw (0x805B7190..0x805B71B4): flag bit 1, and "thrown" (3) requested on the
// machines at *(player +276) +8 and player +196. Aim leaves for the after-throw wait on the latter.
static void FldMarkThrown(uint32_t player) {
    if (!Memory::Contains(player + 0xF4u, 2u) || !Memory::Contains(player + 196u, 24u) ||
        !Memory::Contains(player + 276u, 4u)) {
        return;
    }
    Memory::Write16(player + 0xF4u, static_cast<uint16_t>(Memory::Read16(player + 0xF4u) | 2u));
    const auto request = [](uint32_t machine) {  // 0x80345AD8
        Memory::Write32(machine + 12u, 3u);
        Memory::Write8(machine + 21u, 1u);
        Memory::Write8(machine + 22u, 1u);
    };
    const uint32_t model = Memory::Read32(player + 276u);
    if (model != 0u && Memory::Contains(model + 8u, 24u)) {
        request(model + 8u);
    }
    request(player + 196u);
}

// Frisbee Dog (scene 7, FldScene): block MotionPlus auto-throws in VR unless triggered by 6DoF release.
extern "C" void WsrFldPlayerThrow_805d56ac(CpuContext* ctx) {
    if (mkw::vr::WsrVRCurrentSceneId() == 7 && mkw::vr::MkwVRPolicySessionActive() &&
        !mkw::vr::g_fldAllowThrow.load(std::memory_order_acquire)) {
        return;
    }
    MKW_GUEST_FUNC(805D56AC)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x805D56AC, WsrFldPlayerThrow_805d56ac, "WsrFldPlayerThrow_805d56ac");

// Frisbee Dog (scene 7, FldScene): drive the 3D "RT" dog callout, B/Trigger pickup gate, and centered KPAD IR
// override directly from FldPlayer State 2 (0x805D62B0), which only runs while waiting for the player to pick up.
extern "C" void WsrFldPlayerWaitPickup_805d62b0(CpuContext* ctx) {
    if (mkw::vr::WsrVRCurrentSceneId() == 7 && mkw::vr::MkwVRPolicySessionActive()) {
        bool hasRig = false;
        bool hasDog = false;
        bool hasDisc = false;
        bool wasWaiting = false;
        mkw::vr::detail::Vec3 eyePos{}, dogPos{}, discPos{};
        float yaw = 0.0f;
        float upm = 10.0f;
        uint64_t frame = 0u;
        {
            std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
            const auto& fr = mkw::vr::g_fld;
            hasRig = fr.hasRigPose;
            hasDog = fr.hasDog;
            hasDisc = fr.hasDisc;
            wasWaiting = fr.waitingPickup;
            eyePos = fr.lastEyePos;
            dogPos = fr.dogPos;
            discPos = fr.discPos;
            yaw = fr.stanceYaw;
            upm = fr.upm;
            frame = mkw::vr::g_policy.guest_frame_counter;
        }
        if (hasRig) {
            const bool validDisc = hasDisc && (std::fabs(discPos.x) > 0.01f || std::fabs(discPos.y) > 0.01f ||
                                               std::fabs(discPos.z) > 0.01f);
            const mkw::vr::detail::Vec3 targetPos =
                hasDog ? mkw::vr::detail::Vec3{dogPos.x, dogPos.y + 0.35f * upm, dogPos.z}
                       : (validDisc ? discPos : mkw::vr::detail::Vec3{0.0f, 5.0f, 0.0f});
            bool pointingAtDog = false;
            const mkw::vr::DrivingSnapshot driving = mkw::vr::OpenXRReadDriving();
            mkw::vr::Mtx34 wHand{};
            if (mkw::vr::GolfHandWorld(driving, 1, eyePos, yaw, upm, wHand)) {
                const mkw::vr::detail::Vec3 handPos{wHand[3], wHand[7], wHand[11]};
                mkw::vr::detail::Vec3 handFwd{-wHand[2], -wHand[6], -wHand[10]};
                mkw::vr::detail::Vec3 toDog{targetPos.x - handPos.x, targetPos.y - handPos.y,
                                            targetPos.z - handPos.z};
                const float dist = std::sqrt(toDog.x * toDog.x + toDog.y * toDog.y + toDog.z * toDog.z);
                if (dist <= 0.65f * upm) {
                    pointingAtDog = true;
                } else if (mkw::vr::detail::Normalize(handFwd) && mkw::vr::detail::Normalize(toDog)) {
                    const float dot = handFwd.x * toDog.x + handFwd.y * toDog.y + handFwd.z * toDog.z;
                    pointingAtDog = (dot >= 0.45f);
                }
            }
            mkw::vr::OpenXRWiiRemoteSample xr{};
            const bool grab = driving.hands[1].squeeze > 0.5f ||
                              (mkw::vr::OpenXRReadWiiRemote(xr) &&
                               (xr.right_grip || (xr.hold & mkw::vr::wii_remote::kButtonB) != 0u));
            uint32_t ticks = 0u;
            {
                std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
                auto& fr = mkw::vr::g_fld;
                if (fr.state2Ticks == 0u || frame - fr.state2Frame > 2u) {
                    fr.state2Ticks = 0u;
                    fr.releasePending = false;  // left over from the round before
                    fr.prevGripHeld = false;
                    fr.throwHistCount = 0u;
                }
                fr.state2Frame = frame;
                ticks = ++fr.state2Ticks;
                fr.waitingPickup = true;
                fr.diskHeld = false;
                fr.handNearDog = pointingAtDog;
                fr.waitingPickupFrame = frame;
                fr.pickupTargetPos = targetPos;
            }
            mkw::vr::g_fldMenuPointer.store(false, std::memory_order_relaxed);
            // After half a second a grab counts wherever the hand points. B is let go for 4 of 24 frames while it is
            // held, so the game gets a fresh press if the first one came before it was listening.
            const bool allow = pointingAtDog || (grab && ticks > 30u);
            const bool repress = grab && ticks > 30u && ticks % 24u < 4u;
            mkw::vr::g_fldBlockPickupB.store(!allow || repress, std::memory_order_release);
            mkw::vr::g_fldForceCenterPtr.store(allow, std::memory_order_release);
            static uint32_t s_stateLogs = 0u;
            if (ticks % 60u == 0u && s_stateLogs < 120u) {
                ++s_stateLogs;
                std::fprintf(stderr, "[wsr-vr] fld waiting for pick-up %u s grab=%d pointing=%d\n", ticks / 60u, grab ? 1 : 0,
                             pointingAtDog ? 1 : 0);
            }
            if (!wasWaiting) {
                static std::atomic<uint32_t> s_waitLogs{0};
                if (s_waitLogs.fetch_add(1u) < 16u) {
                    std::fprintf(stderr,
                                 "[wsr-vr] fld wait-pickup target=(%.2f,%.2f,%.2f) dog=(%.2f,%.2f,%.2f) pointing=%d\n",
                                 targetPos.x, targetPos.y, targetPos.z, dogPos.x, dogPos.y, dogPos.z,
                                 pointingAtDog ? 1 : 0);
                }
            }
        }
    }
    MKW_GUEST_FUNC(805D62B0)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x805D62B0, WsrFldPlayerWaitPickup_805d62b0, "WsrFldPlayerWaitPickup_805d62b0");

// Frisbee Dog (scene 7, FldScene): trigger throw launch (func_805D56AC) when player releases grip with speed.
// Verified in func_805D5F90.cpp & func_805D56AC.cpp: player +476 = Disk*, disk +16 = state (1 = held).
extern "C" void WsrFldPlayerAim_805d5f90(CpuContext* ctx) {
    const uint32_t player = ctx->gpr[3];
    MKW_GUEST_FUNC(805D5F90)(ctx);
    if (mkw::vr::WsrVRCurrentSceneId() != 7 || !mkw::vr::MkwVRPolicySessionActive() || player == 0u) {
        return;
    }
    bool pending = false;
    mkw::vr::detail::Vec3 relVel{};
    bool expired = false;
    {
        std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
        auto& fr = mkw::vr::g_fld;
        fr.aimFrame = mkw::vr::g_policy.guest_frame_counter;
        // A release waits up to 10 frames for the throw to open. An older one (let go in the course view, or while the
        // balloons came up) must not throw the disc later on.
        expired = fr.releasePending && mkw::vr::g_policy.guest_frame_counter - fr.releaseFrame > 10u;
        if (expired) {
            fr.releasePending = false;
        }
        pending = fr.releasePending;
        relVel = fr.releaseVel;
    }
    if (!Memory::Contains(player + 476u, 4u)) {
        return;
    }
    const uint32_t disk = Memory::Read32(player + 476u);
    {
        static uint32_t s_ticks = 0u, s_logs = 0u;
        if (++s_ticks % 120u == 0u && s_logs < 120u) {
            ++s_logs;
            std::fprintf(stderr, "[wsr-vr] fld aiming: disk=0x%08X state=%u release pending=%d\n", disk,
                         disk != 0u && Memory::Contains(disk + 16u, 4u) ? Memory::Read32(disk + 16u) : 0xFFFFu,
                         pending ? 1 : 0);
        }
    }
    const bool open = !Memory::Contains(player + 0xF4u, 2u) || (Memory::Read16(player + 0xF4u) & 1u) != 0u;
    {
        static int s_open = -1;
        static uint32_t s_openLogs = 0u;
        if ((s_open != (open ? 1 : 0) || expired) && s_openLogs < 120u) {
            ++s_openLogs;
            std::fprintf(stderr, "[wsr-vr] fld throw %s%s\n", open ? "open" : "closed",
                         expired ? ", release dropped, disc kept in the hand" : "");
        }
        s_open = open ? 1 : 0;
    }
    if (!pending) {
        return;
    }
    // The game's own throw lock: player +0xF4 bit 0, set by the base each frame (0x805D60A0..60B8, 0x805D61E0) only while
    // the round flow takes a throw, not while the balloons are still coming up. A disc thrown then flew without the
    // round knowing, and the round never ended (user 2026-12-23). Let go too early, the disc stays in the hand.
    if (!open) {
        return;
    }
    if (disk != 0u && Memory::Contains(disk + 16u, 4u) && Memory::Read32(disk + 16u) == 1u) {
        // Populate player +280 (+64..72 dir, +124 speed, +128 spin) so 0x805D56AC -> 0x805E8D8C -> 0x805E7A38
        // initializes internal flight/bounce/dog-AI state. (Do NOT write player +288..296: that is the Mii's pos!)
        const float launchSp = std::sqrt(relVel.x * relVel.x + relVel.y * relVel.y + relVel.z * relVel.z);
        mkw::vr::detail::Vec3 dir = relVel;
        if (!mkw::vr::detail::Normalize(dir)) {
            dir = {0.0f, 0.05f, 1.0f};
        }
        if (Memory::Contains(player + 280u, 4u)) {
            const uint32_t throwCtrl = Memory::Read32(player + 280u);
            if (throwCtrl != 0u && Memory::Contains(throwCtrl + 64u, 68u)) {
                Memory::WriteFloat32(throwCtrl + 64u, dir.x);
                Memory::WriteFloat32(throwCtrl + 68u, dir.y);
                Memory::WriteFloat32(throwCtrl + 72u, dir.z);
                Memory::WriteFloat32(throwCtrl + 124u, launchSp * 60.0f);
                Memory::WriteFloat32(throwCtrl + 128u, 0.5f);
            }
        }
        const uint32_t savedR3 = ctx->gpr[3];
        const uint32_t savedR4 = ctx->gpr[4];
        const uint32_t savedLr = ctx->lr;
        ctx->gpr[3] = player;
        ctx->gpr[4] = 0u;
        FldMarkThrown(player);
        mkw::vr::g_fldAllowThrow.store(true, std::memory_order_release);
        MKW_GUEST_FUNC(805D56AC)(ctx);
        mkw::vr::g_fldAllowThrow.store(false, std::memory_order_release);
        ctx->gpr[3] = savedR3;
        ctx->gpr[4] = savedR4;
        ctx->lr = savedLr;
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x805D5F90, WsrFldPlayerAim_805d5f90, "WsrFldPlayerAim_805d5f90");

// Frisbee Dog (scene 7, FldScene): one-shot State 2 launch (func_805E7A38, entered once per throw from 0x805E8C78).
// Injects 1:1 6DoF release pose, velocity (u/frame), basis, and Y spin (rad/frame) into body (+4..72) after
// 0x805E7A38 initializes flight. State 2 per-frame update (0x805E75B8) stays unhooked.
extern "C" void WsrFldDiskLaunch_805e7a38(CpuContext* ctx) {
    const uint32_t disk = ctx->gpr[3];
    MKW_GUEST_FUNC(805E7A38)(ctx);
    if (mkw::vr::WsrVRCurrentSceneId() == 7 && mkw::vr::MkwVRPolicySessionActive() &&
        disk != 0u && Memory::Contains(disk + 412u, 4u)) {
        bool hasRig = false;
        bool pending = false;
        mkw::vr::detail::Vec3 pos{}, vel{};
        mkw::vr::Mtx34 basis{};
        float spinY = 0.45f;
        float swingMps = 0.0f;
        {
            std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
            auto& fr = mkw::vr::g_fld;
            hasRig = fr.hasRigPose;
            pending = fr.releasePending;
            pos = pending ? fr.releasePos
                          : mkw::vr::detail::Vec3{fr.handDiscWorld[3], fr.handDiscWorld[7], fr.handDiscWorld[11]};
            vel = pending ? fr.releaseVel : mkw::vr::detail::Vec3{};
            basis = pending ? fr.releaseBasis : fr.handDiscWorld;
            spinY = pending ? fr.releaseSpinY : 0.45f;
            swingMps = pending ? fr.releaseSwingMps : 0.0f;
            fr.releasePending = false;
            fr.diskHeld = false;
            fr.flightTraceTicks = 0u;
            ++fr.flightTraceThrows;
        }
        const uint32_t phys = Memory::Read32(disk + 412u);
        if (hasRig && phys != 0u && Memory::Contains(phys + 16u, 4u)) {
            const uint32_t body = Memory::Read32(phys + 16u);
            if (body != 0u && Memory::Contains(body + 4u, 72u)) {
                const float gvx = Memory::ReadFloat32(body + 16u);
                const float gvy = Memory::ReadFloat32(body + 20u);
                const float gvz = Memory::ReadFloat32(body + 24u);
                const float gdx = Memory::ReadFloat32(body + 40u);
                const float gdy = Memory::ReadFloat32(body + 44u);
                const float gdz = Memory::ReadFloat32(body + 48u);
                const float gwy = Memory::ReadFloat32(body + 68u);

                float sp = std::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
                if (sp < 1.0e-4f) {
                    vel = {-basis[2], 0.08f, -basis[10]};
                    sp = std::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
                }
                const float targetSp = std::clamp(sp, 0.36f, 0.86f);
                const float scale = targetSp / std::max(sp, 1.0e-4f);
                const mkw::vr::detail::Vec3 launchVel{vel.x * scale, vel.y * scale, vel.z * scale};

                // Read Nintendo's spin-per-speed factor from params +68 (func_805E7A38 lines 3452-3465).
                float spinPerSpeed = 0.50f;
                if (Memory::Contains(disk + 8u, 4u) && Memory::Contains(disk + 408u, 4u)) {
                    const uint32_t diskType = Memory::Read32(disk + 8u);
                    const uint32_t table = Memory::Read32(disk + 408u);
                    if (table != 0u && diskType < 16u && Memory::Contains(table + diskType * 4u + 204u, 4u)) {
                        const uint32_t params = Memory::Read32(table + diskType * 4u + 204u);
                        if (params != 0u && Memory::Contains(params + 68u, 4u)) {
                            const float raw = Memory::ReadFloat32(params + 68u);
                            if (std::isfinite(raw) && raw >= 0.1f && raw <= 1.5f) {
                                spinPerSpeed = raw;
                            }
                        }
                    }
                }
                const float spinSign = (pending && spinY < 0.0f) ? -1.0f : 1.0f;
                const float spinMag = std::clamp(targetSp * spinPerSpeed * 1.10f, 0.22f, 0.62f);
                spinY = spinSign * spinMag;

                // Construct orthonormal disc basis aligned to launchVel (zero AoA pitch from controller grip)
                // while preserving damped roll/bank so curved throws still curve naturally without skyrocketing.
                mkw::vr::detail::Vec3 discZ = launchVel;
                if (!mkw::vr::detail::Normalize(discZ)) {
                    discZ = {0.0f, 0.0f, 1.0f};
                }
                mkw::vr::detail::Vec3 right = mkw::vr::detail::Cross(discZ, {0.0f, 1.0f, 0.0f});
                if (!mkw::vr::detail::Normalize(right)) {
                    right = {1.0f, 0.0f, 0.0f};
                }
                mkw::vr::detail::Vec3 upPerp = mkw::vr::detail::Cross(right, discZ);
                if (!mkw::vr::detail::Normalize(upPerp)) {
                    upPerp = {0.0f, 1.0f, 0.0f};
                }
                mkw::vr::detail::Vec3 rawY{basis[1], basis[5], basis[9]};
                if (rawY.y < 0.0f) {
                    rawY = {-rawY.x, -rawY.y, -rawY.z};
                }
                if (!mkw::vr::detail::Normalize(rawY)) {
                    rawY = {0.0f, 1.0f, 0.0f};
                }
                const float rawBank = std::atan2(rawY.x * right.x + rawY.y * right.y + rawY.z * right.z,
                                                 rawY.x * upPerp.x + rawY.y * upPerp.y + rawY.z * upPerp.z);
                const float bank = std::clamp(rawBank * 0.35f, -0.26f, 0.26f);
                const float cBank = std::cos(bank);
                const float sBank = std::sin(bank);
                mkw::vr::detail::Vec3 discY{cBank * upPerp.x + sBank * right.x,
                                            cBank * upPerp.y + sBank * right.y,
                                            cBank * upPerp.z + sBank * right.z};
                mkw::vr::detail::Vec3 discX = mkw::vr::detail::Cross(discY, discZ);
                if (!mkw::vr::detail::Normalize(discX)) {
                    discX = {1.0f, 0.0f, 0.0f};
                }
                discZ = mkw::vr::detail::Cross(discX, discY);

                const uint8_t gameMiss = Memory::Contains(disk + 69u, 1u) ? Memory::Read8(disk + 69u) : 0u;
                if (Memory::Contains(disk + 69u, 1u)) {
                    Memory::Write8(disk + 69u, 0u);
                }

                static std::atomic<uint32_t> s_launchLogs{0};
                if (s_launchLogs.fetch_add(1u) < 24u) {
                    std::fprintf(stderr,
                                 "[wsr-vr] fld launch gameVel=(%.2f,%.2f,%.2f) gameDiscY=(%.2f,%.2f,%.2f) "
                                 "gameSpinY=%.2f gameMiss=%u -> swingMps=%.1f rawBank=%.2f "
                                 "vrPos=(%.2f,%.2f,%.2f) vrVel=(%.2f,%.2f,%.2f) vrSpinY=%.2f "
                                 "spinPerSpeed=%.2f discY=(%.2f,%.2f,%.2f) pending=%d\n",
                                 gvx, gvy, gvz, gdx, gdy, gdz, gwy, static_cast<unsigned>(gameMiss), swingMps,
                                 rawBank, pos.x, pos.y, pos.z, launchVel.x, launchVel.y, launchVel.z, spinY,
                                 spinPerSpeed, discY.x, discY.y, discY.z, pending ? 1 : 0);
                }

                // Convert upright (discX, discY, discZ) to DiskPhysics's RotZ(180 deg) convention:
                // row0 = -discX, row1 = -discY (points down), row2 = +discZ (fwd).
                // func_805E8E98 applies RotX(180 deg) in State 2 for rendering, and func_805E66D4
                // applies lift along -bodyY (= +up).
                const mkw::vr::detail::Vec3 bodyX{-discX.x, -discX.y, -discX.z};
                const mkw::vr::detail::Vec3 bodyY{-discY.x, -discY.y, -discY.z};
                const mkw::vr::detail::Vec3 bodyZ{discZ.x, discZ.y, discZ.z};

                // body +28..60 stores rows (row0=bodyX, row1=bodyY, row2=bodyZ), verified in func_80331228.
                // body +64..72 stores world-space angular velocity along bodyY.
                Memory::WriteFloat32(body + 4u, pos.x);
                Memory::WriteFloat32(body + 8u, pos.y);
                Memory::WriteFloat32(body + 12u, pos.z);
                Memory::WriteFloat32(body + 16u, launchVel.x);
                Memory::WriteFloat32(body + 20u, launchVel.y);
                Memory::WriteFloat32(body + 24u, launchVel.z);
                Memory::WriteFloat32(body + 28u, bodyX.x);
                Memory::WriteFloat32(body + 32u, bodyX.y);
                Memory::WriteFloat32(body + 36u, bodyX.z);
                Memory::WriteFloat32(body + 40u, bodyY.x);
                Memory::WriteFloat32(body + 44u, bodyY.y);
                Memory::WriteFloat32(body + 48u, bodyY.z);
                Memory::WriteFloat32(body + 52u, bodyZ.x);
                Memory::WriteFloat32(body + 56u, bodyZ.y);
                Memory::WriteFloat32(body + 60u, bodyZ.z);
                Memory::WriteFloat32(body + 64u, bodyY.x * spinY);
                Memory::WriteFloat32(body + 68u, bodyY.y * spinY);
                Memory::WriteFloat32(body + 72u, bodyY.z * spinY);
                // Sync collision/sweep transform *(phys + 20) + 0..44 (func_805E7008.cpp lines 88-149).
                if (Memory::Contains(phys + 20u, 4u)) {
                    const uint32_t colMtx = Memory::Read32(phys + 20u);
                    if (colMtx != 0u && Memory::Contains(colMtx, 48u)) {
                        Memory::WriteFloat32(colMtx + 0u, pos.x);
                        Memory::WriteFloat32(colMtx + 4u, pos.y);
                        Memory::WriteFloat32(colMtx + 8u, pos.z);
                        Memory::WriteFloat32(colMtx + 12u, bodyX.x);
                        Memory::WriteFloat32(colMtx + 16u, bodyX.y);
                        Memory::WriteFloat32(colMtx + 20u, bodyX.z);
                        Memory::WriteFloat32(colMtx + 24u, bodyY.x);
                        Memory::WriteFloat32(colMtx + 28u, bodyY.y);
                        Memory::WriteFloat32(colMtx + 32u, bodyY.z);
                        Memory::WriteFloat32(colMtx + 36u, bodyZ.x);
                        Memory::WriteFloat32(colMtx + 40u, bodyZ.y);
                        Memory::WriteFloat32(colMtx + 44u, bodyZ.z);
                    }
                }
                if (Memory::Contains(disk + 320u, 36u)) {
                    Memory::WriteFloat32(disk + 320u, bodyX.x);
                    Memory::WriteFloat32(disk + 324u, bodyX.y);
                    Memory::WriteFloat32(disk + 328u, bodyX.z);
                    Memory::WriteFloat32(disk + 332u, bodyY.x);
                    Memory::WriteFloat32(disk + 336u, bodyY.y);
                    Memory::WriteFloat32(disk + 340u, bodyY.z);
                    Memory::WriteFloat32(disk + 344u, bodyZ.x);
                    Memory::WriteFloat32(disk + 348u, bodyZ.y);
                    Memory::WriteFloat32(disk + 352u, bodyZ.z);
                }
                if (Memory::Contains(disk + 272u, 36u)) {
                    Memory::WriteFloat32(disk + 272u, -bodyZ.x);
                    Memory::WriteFloat32(disk + 276u, -bodyZ.y);
                    Memory::WriteFloat32(disk + 280u, -bodyZ.z);
                    Memory::WriteFloat32(disk + 284u, -bodyY.x);
                    Memory::WriteFloat32(disk + 288u, -bodyY.y);
                    Memory::WriteFloat32(disk + 292u, -bodyY.z);
                    Memory::WriteFloat32(disk + 296u, -bodyX.x);
                    Memory::WriteFloat32(disk + 300u, -bodyX.y);
                    Memory::WriteFloat32(disk + 304u, -bodyX.z);
                }
            }
        }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x805E7A38, WsrFldDiskLaunch_805e7a38, "WsrFldDiskLaunch_805e7a38");
