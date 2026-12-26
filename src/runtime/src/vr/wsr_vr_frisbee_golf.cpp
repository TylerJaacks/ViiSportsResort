// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frisbee Golf (scene 15, DglScene): holding and throwing the disc by hand, and the aim lines on the ground.
// Addresses: NOTES.md.

#include "vr/mkw_vr_policy.h"
#include "vr/mkw_vr_culling.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/openxr_driving.h"
#include "vr/openxr_wii_remote.h"
#include "vr/wsr_vr_scene.h"
#include "wsr_vr_frisbee_dog.h"
#include "wsr_vr_frisbee_golf.h"
#include "wsr_vr_policy_internal.h"

#include <aurora/aurora.h>
#include <aurora/gfx.h>

#include "guest_function_imports.h"
#include "hle_stubs.h"
#include "guest_interrupt_context.h"
#include "memory.h"
#include "runtime_config.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace mkw::vr {

DglState g_dgl{};

void DglUpdateGroundProfile() noexcept {
    detail::Vec3 origin{};
    float aimYaw = 0.0f;
    float upm = 0.0f;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        const auto& dr = g_dgl;
        if (!g_policy.session_active || SelectPresentation(g_policy) != VRPresentationMode::ImmersiveRace ||
            g_policy.camera_mode != CameraMode::FirstPerson || !dr.hasRigPose || !dr.hasStance || dr.inFlight ||
            dr.upm <= 0.1f) {
            return;
        }
        origin = dr.stancePos;
        aimYaw = dr.aimYaw;
        upm = dr.upm;
        const auto& gp = dr.groundCache;
        if (gp.valid && std::fabs(gp.upm - upm) < 0.01f) {
            const float dx = origin.x - gp.origin.x, dy = origin.y - gp.origin.y, dz = origin.z - gp.origin.z;
            if (dx * dx + dy * dy + dz * dz < 0.05f * 0.05f && std::fabs(aimYaw - gp.aimYaw) < 0.005f) {
                return;
            }
        }
    }
    const uint32_t terrainMgr = Memory::Read32(0x806F5B18u);
    if (!Memory::Contains(terrainMgr, 0x70u)) {
        return;
    }
    using GC = DglState::GroundCorridor;
    GC next{};
    next.valid = true;
    next.origin = origin;
    next.aimYaw = aimYaw;
    next.upm = upm;
    const float fallbackY = origin.y;
    {
        GuestInterruptCallbackContext interrupt;
        CpuContext* cpu = interrupt.get();
        const uint32_t savedSp = cpu->gpr[1];
        const uint32_t sp = savedSp - 64u;
        cpu->gpr[1] = sp;
        const uint32_t inXZ = sp + 16u;
        const uint32_t outHit = sp + 24u;
        const uint32_t maxYAddr = sp + 36u;
        Memory::WriteFloat32(maxYAddr, origin.y + 40.0f);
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
                if (std::isfinite(hy) && std::fabs(hy - origin.y) < 40.0f) {
                    return hy;
                }
            }
            return fallbackY;
        };
        const float leftYaw = aimYaw + GC::kHalfAngleRad;
        const float rightYaw = aimYaw - GC::kHalfAngleRad;
        const float lFx = -std::sin(leftYaw), lFz = -std::cos(leftYaw);
        const float rFx = -std::sin(rightYaw), rFz = -std::cos(rightYaw);
        for (int i = 0; i < GC::kSamples; ++i) {
            const float s = GC::kS0 + static_cast<float>(i) * GC::kStepM;
            next.leftY[i] = queryXZ(origin.x + lFx * s * upm, origin.z + lFz * s * upm);
            next.rightY[i] = queryXZ(origin.x + rFx * s * upm, origin.z + rFz * s * upm);
        }
        cpu->gpr[1] = savedSp;
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    g_dgl.groundCache = next;
}

float DglCorridorGroundYLocked(const DglState& dr, bool leftSide, float s, float fallbackY) noexcept {
    using GC = DglState::GroundCorridor;
    const auto& gp = dr.groundCache;
    if (!gp.valid) {
        return fallbackY;
    }
    const float u = std::clamp((s - GC::kS0) / GC::kStepM, 0.0f, static_cast<float>(GC::kSamples - 1));
    const int i0 = std::min(static_cast<int>(u), GC::kSamples - 2);
    const float f = u - static_cast<float>(i0);
    const float* arr = leftSide ? gp.leftY : gp.rightY;
    return arr[i0] + (arr[i0 + 1] - arr[i0]) * f;
}

void DglPublishAimCorridorLocked(bool immersive) noexcept {
    auto& dr = g_dgl;
    static bool s_wasShown = false;
    bool shown = false;
    if (immersive && g_policy.camera_mode == CameraMode::FirstPerson && dr.hasRigPose && dr.hasStance &&
        !dr.inFlight && dr.upm > 0.1f) {
        using GC = DglState::GroundCorridor;
        const float upm = dr.upm;
        const float fallbackY = dr.stancePos.y;
        constexpr float kAheadM = 15.0f;
        constexpr float kDashM = 0.45f;
        constexpr float kGapM = 0.35f;
        const float cr = std::cos(dr.stanceYaw), sr = std::sin(dr.stanceYaw);
        const detail::Vec3& eye = dr.lastEyePos;
        const auto toSeat = [&](float wx, float wy, float wz, float* out) {
            const float dx = wx - eye.x, dy = wy - eye.y, dz = wz - eye.z;
            out[0] = (cr * dx - sr * dz) / upm;
            out[1] = dy / upm;
            out[2] = (sr * dx + cr * dz) / upm;
        };
        float pts[64 * 6];
        float cols[64 * 4];
        uint32_t n = 0u;
        for (int side = 0; side < 2; ++side) {
            const bool isLeft = (side == 0);
            const float rayYaw = dr.aimYaw + (isLeft ? GC::kHalfAngleRad : -GC::kHalfAngleRad);
            const float fx = -std::sin(rayYaw), fz = -std::cos(rayYaw);
            for (float s = GC::kS0; s < kAheadM && n < 64u; s += kDashM + kGapM) {
                const float s1 = std::min(s + kDashM, kAheadM);
                if (s1 <= s + 0.01f) {
                    continue;
                }
                const float y0 = DglCorridorGroundYLocked(dr, isLeft, s, fallbackY) + 0.18f;
                const float y1 = DglCorridorGroundYLocked(dr, isLeft, s1, fallbackY) + 0.18f;
                toSeat(dr.stancePos.x + fx * s * upm, y0, dr.stancePos.z + fz * s * upm, &pts[n * 6u]);
                toSeat(dr.stancePos.x + fx * s1 * upm, y1, dr.stancePos.z + fz * s1 * upm, &pts[n * 6u + 3u]);
                const float fade = std::clamp(1.0f - std::max(0.0f, (s - 10.0f) / (kAheadM - 10.0f)), 0.0f, 1.0f);
                cols[n * 4u + 0u] = 0.78f;
                cols[n * 4u + 1u] = 0.94f;
                cols[n * 4u + 2u] = 1.0f;
                cols[n * 4u + 3u] = 0.48f * fade;
                ++n;
            }
        }
        if (n > 0u) {
            aurora_set_stereo_guide_ribbons(0u, pts, cols, n, 0.010f, 0u);
            shown = true;
            s_wasShown = true;
        }
    }
    if (!shown && s_wasShown) {
        aurora_set_stereo_guide_ribbons(0u, nullptr, nullptr, 0u, 0.0f, 0u);
        s_wasShown = false;
    }
}

// The fixed HUD turns with the aim. The view itself turns only once the aim has stood still 8 degrees away from it
// (the stance lock), which brings the HUD back to straight ahead. During a flight it stays where it was at the throw.
void DglPublishHudYawLocked() noexcept {
    const auto& dr = g_dgl;
    if (dr.inFlight) {
        return;
    }
    aurora_set_stereo_hud_locked_yaw(dr.hasStance ? std::remainder(dr.aimYaw - dr.stanceYaw, 6.2831853f) : 0.0f);
}

void DglObservePosture(uint32_t scnMdlAddr, uint32_t resMdl, uint32_t parentMtxAddr) noexcept {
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
    bool handFallback = false;
    detail::Vec3 fbEye{};
    float fbYaw = 0.0f;
    float fbUpm = 10.0f;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& dr = g_dgl;
        bool known = false;
        for (uint32_t i = 0; i < dr.seenCount; ++i) {
            if (std::strncmp(dr.seenNames[i], name, sizeof(name)) == 0) {
                known = true;
                break;
            }
        }
        if (!known && dr.seenCount < 60u) {
            std::strncpy(dr.seenNames[dr.seenCount], name, sizeof(name) - 1u);
            dr.seenNames[dr.seenCount][sizeof(name) - 1u] = '\0';
            ++dr.seenCount;
            detail::Vec3 cam{};
            if (g_policy.last_scene_view_valid) {
                const auto& v = g_policy.last_scene_view;
                cam = {-(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]), -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]),
                       -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11])};
            }
            std::fprintf(stderr,
                         "[wsr-vr] dgl-census mdl=0x%08X name=%s pos=(%.2f,%.2f,%.2f) bboxH=%.2f scale=%.2f "
                         "flags=0x%08X cam=(%.1f,%.1f,%.1f)\n",
                         scnMdlAddr, name[0] ? name : "?", pos.x, pos.y, pos.z, bboxH, sx, flags, cam.x, cam.y, cam.z);
        }
        if (std::strncmp(name, "WS2_ava", 7) == 0) {
            const uint32_t sceneSerial = g_blinkSceneSerial.load(std::memory_order_acquire);
            bool take = !dr.hasAvatar || dr.avatarMdl == scnMdlAddr || dr.avatarSerial != sceneSerial;
            if (!take && g_policy.last_scene_view_valid) {
                const auto& v = g_policy.last_scene_view;
                const detail::Vec3 cam{-(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]),
                                       -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]),
                                       -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11])};
                const float dNew = (pos.x - cam.x) * (pos.x - cam.x) + (pos.z - cam.z) * (pos.z - cam.z);
                const float dOld = (dr.avatarPos.x - cam.x) * (dr.avatarPos.x - cam.x) +
                                   (dr.avatarPos.z - cam.z) * (dr.avatarPos.z - cam.z);
                take = dNew < dOld;
            }
            // For its first frames the scene has the Mii at the map's centre: at (0,0,0), then on the ground there,
            // (0.02,-19.39,0.01) in run base_1798107464. Not a place to stand: never track it (user 2026-12-24).
            if (std::fabs(pos.x) < 0.1f && std::fabs(pos.z) < 0.1f) {
                take = false;
            }
            if (take) {
                dr.hasAvatar = true;
                dr.avatarSerial = sceneSerial;
                dr.avatarMdl = scnMdlAddr;
                dr.avatarPos = pos;
                detail::Vec3 fwd{m[2], 0.0f, m[10]};
                if (detail::Normalize(fwd)) {
                    dr.avatarFwd = fwd;
                }
                if (sx > 0.2f && sx < 5.0f) {
                    dr.avatarScale = sx;
                }
                if (dr.hasRigPose && g_policy.camera_mode == CameraMode::FirstPerson &&
                    SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace) {
                    hideBody = true;
                } else {
                    unhideBody = true;
                }
            }
        } else if (std::strncmp(name, "WS2_dgl_disk", 12) == 0 || std::strncmp(name, "WS2_fld_disk", 12) == 0) {
            if (dr.diskHeld && g_policy.guest_frame_counter - dr.diskHeldFrame <= 2u && dr.hasRigPose &&
                g_policy.camera_mode == CameraMode::FirstPerson &&
                SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace) {
                writeHeldDisc = true;
                heldDiscWorld = dr.handDiscWorld;
            } else if (!dr.inFlight && dr.hasRigPose && g_policy.camera_mode == CameraMode::FirstPerson &&
                       SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace) {
                // User, 2026-12-22: "When you select a frisbee, it is a weird angle for just a second". Before the
                // disc's state-1 update (0x80207EE4) runs again after Disc Select, nothing posed the drawn disc, so
                // the game's own hand pose showed. Pose it in the tracked hand here too until state 1 takes over.
                handFallback = true;
                fbEye = dr.lastEyePos;
                fbYaw = dr.stanceYaw;
                fbUpm = dr.upm;
            }
        }
    }
    if (handFallback) {
        const DrivingSnapshot driving = OpenXRReadDriving();
        if (FldComputeHandDiscWorld(driving, fbEye, fbYaw, fbUpm, heldDiscWorld)) {
            writeHeldDisc = true;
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

// Frisbee Golf (scene 15, DglScene): skip starting practice in VR (verified in func_80200A78.cpp,
// func_80200AC0.cpp, and func_80224C94.cpp: 0x80200A78 writes playerMgr + 1636 = (r4 != 0) ||
// func_80200AC0(playerMgr) != 0).
extern "C" void WsrDglPracticeFlag_80200a78(CpuContext* ctx) {
    const uint32_t pm = ctx->gpr[3];
    MKW_GUEST_FUNC(80200A78)(ctx);
    if (mkw::vr::WsrVRCurrentSceneId() == 15 &&
        mkw::vr::MkwVRPolicySessionActive() &&
        Memory::Contains(pm + 1636u, 1u) && Memory::Read8(pm + 1636u) != 0u) {
        Memory::Write8(pm + 1636u, 0u);
        static std::atomic<uint32_t> s_logs{0};
        if (s_logs.fetch_add(1u) < 8u) {
            std::fprintf(stderr, "[wsr-vr] dgl practice skipped (playerMgr 0x%08X +1636 1 -> 0)\n", pm);
        }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x80200A78, WsrDglPracticeFlag_80200a78, "WsrDglPracticeFlag_80200a78");

// Frisbee Golf (scene 15, DglScene): 0x8021C640 returns 1 when the 3D hole map should be hidden
// (including during Disc Select because hudMgr+266 == 0). In VR, return 0 while Disc Select is open
// (*(DglPlayerMgr + 1479) != 0) so the live 3D hole map renders onto the Holo GPS watch.
extern "C" void WsrDglMapHidden_8021c640(CpuContext* ctx) {
    MKW_GUEST_FUNC(8021C640)(ctx);
    if (mkw::vr::WsrVRCurrentSceneId() == 15 && mkw::vr::MkwVRPolicySessionActive() && ctx->gpr[3] != 0u) {
        const uint32_t pmAddr = ctx->gpr[13] - 13712u;
        const uint32_t pm = Memory::Contains(pmAddr, 4u) ? Memory::Read32(pmAddr) : 0u;
        if (pm != 0u && Memory::Contains(pm + 1479u, 1u) && Memory::Read8(pm + 1479u) != 0u) {
            ctx->gpr[3] = 0u;
        }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8021C640, WsrDglMapHidden_8021c640, "WsrDglMapHidden_8021c640");

// Frisbee Golf (scene 15, DglScene): compute forward-clamped (±20 deg around dr.aimYaw) and vanilla-ish
// per-disc-type release velocity from grip-center handHist.
bool DglComputeReleaseFromHistoryLocked(const mkw::vr::DglState& dr, float upm, uint32_t diskType,
                                        std::chrono::steady_clock::time_point now,
                                        mkw::vr::detail::Vec3& outVel, mkw::vr::Mtx34& outBasis,
                                        float& outSpinY, float& outSwingMps, bool forceForward) noexcept {
    const mkw::vr::detail::Vec3 aimFwd{-std::sin(dr.aimYaw), 0.0f, -std::cos(dr.aimYaw)};
    float minSp = 0.36f, maxSp = 0.96f, baseSp = 0.34f;
    if (diskType == 0u) {
        minSp = 0.38f;
        maxSp = 0.96f;
        baseSp = 0.36f;
    } else if (diskType == 1u) {
        minSp = 0.30f;
        maxSp = 0.74f;
        baseSp = 0.28f;
    } else if (diskType == 2u) {
        minSp = 0.22f;
        maxSp = 0.60f;
        baseSp = 0.20f;
    }
    // Full power at kDglFullPowerMps of hand speed (user, 2026-12-21: "are our discs going too far?"). The old
    // slopes (0.080 / 0.062 / 0.050 per m/s) reached every disc's top speed at ~7.5 m/s, and the hand speed was
    // capped at 120 u/s (8.1 m/s at the run's scale), so runs base_1797915004 / 915606 threw most discs at their
    // maximum.
    // Run base_1797916719 (user: "too many shots fall short. Some are correct, but some are not"): driver hand
    // speeds were 6-12.5 m/s, i.e. a linear 14 m/s ramp gave 0.62-0.90 of top speed. Now a concave curve
    // fraction = (speed / 10)^0.6, so 6 m/s -> 74 %, 8 -> 87 %, 10+ -> 100 % of the disc's range.
    constexpr float kDglFullPowerMps = 10.0f; // user, 2026-12-21: "decrease that from 12m/s to 10m/s"
    // Run base_1797917398 (user: "Make it closer to original game"): the game's own speeds for the same throws were
    // 0.93-1.08 even at 4.8 m/s, so the curve is flatter: ^0.35 gives 5 m/s -> 78 %, 7 m/s -> 88 %, 9 m/s -> 96 %.
    constexpr float kDglPowerCurve = 0.35f;
    if (dr.handHistCount == 0u) {
        if (!forceForward) {
            return false;
        }
        outVel = {aimFwd.x * minSp, 0.04f * minSp, aimFwd.z * minSp};
        outBasis = dr.handDiscWorld;
        outSpinY = 1.0f;
        outSwingMps = 0.0f;
        return true;
    }
    int bestFwdIdx = -1;
    float bestFwdProj = 0.0f;
    int bestAnyIdx = 0;
    float bestAnySp = 0.0f;
    for (uint32_t i = 0; i < dr.handHistCount; ++i) {
        const float age = std::chrono::duration<float>(now - dr.handHist[i].time).count();
        if (age > 0.16f) {
            break;
        }
        const auto& v = dr.handHist[i].vel;
        const float sp = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        if (sp > bestAnySp) {
            bestAnySp = sp;
            bestAnyIdx = static_cast<int>(i);
        }
        const float vFwd = v.x * aimFwd.x + v.z * aimFwd.z;
        if (vFwd >= 0.35f * upm && vFwd > bestFwdProj) {
            bestFwdProj = vFwd;
            bestFwdIdx = static_cast<int>(i);
        }
    }
    const int bestIdx = (bestFwdIdx >= 0) ? bestFwdIdx : bestAnyIdx;
    mkw::vr::detail::Vec3 bestVel = dr.handHist[bestIdx].vel;
    if (bestIdx > 0 && static_cast<uint32_t>(bestIdx + 1) < dr.handHistCount &&
        std::chrono::duration<float>(now - dr.handHist[bestIdx + 1].time).count() <= 0.16f) {
        const auto& vPrev = dr.handHist[bestIdx - 1].vel;
        const auto& vNext = dr.handHist[bestIdx + 1].vel;
        bestVel = {
            vPrev.x * 0.25f + bestVel.x * 0.50f + vNext.x * 0.25f,
            vPrev.y * 0.25f + bestVel.y * 0.50f + vNext.y * 0.25f,
            vPrev.z * 0.25f + bestVel.z * 0.50f + vNext.z * 0.25f,
        };
    } else if (static_cast<uint32_t>(bestIdx + 1) < dr.handHistCount &&
               std::chrono::duration<float>(now - dr.handHist[bestIdx + 1].time).count() <= 0.16f) {
        const auto& v2 = dr.handHist[bestIdx + 1].vel;
        bestVel = {bestVel.x * 0.65f + v2.x * 0.35f, bestVel.y * 0.65f + v2.y * 0.35f,
                   bestVel.z * 0.65f + v2.z * 0.35f};
    }
    const float sp = std::sqrt(bestVel.x * bestVel.x + bestVel.y * bestVel.y + bestVel.z * bestVel.z);
    if (!forceForward && sp < 0.65f * upm) {
        return false;
    }
    int chordIdx = bestIdx;
    float bestDiff = 1.0e9f;
    for (uint32_t i = static_cast<uint32_t>(bestIdx + 1); i < dr.handHistCount; ++i) {
        const float dtC =
            std::chrono::duration<float>(dr.handHist[bestIdx].time - dr.handHist[i].time).count();
        const float diff = std::fabs(dtC - 0.055f);
        if (diff < bestDiff) {
            bestDiff = diff;
            chordIdx = static_cast<int>(i);
        }
    }
    const float dtChord =
        std::chrono::duration<float>(dr.handHist[bestIdx].time - dr.handHist[chordIdx].time).count();
    mkw::vr::detail::Vec3 chord = bestVel;
    if (chordIdx != bestIdx && dtChord >= 0.025f) {
        chord = {dr.handHist[bestIdx].pos.x - dr.handHist[chordIdx].pos.x,
                 dr.handHist[bestIdx].pos.y - dr.handHist[chordIdx].pos.y,
                 dr.handHist[bestIdx].pos.z - dr.handHist[chordIdx].pos.z};
    }
    mkw::vr::detail::Vec3 chordH{chord.x, 0.0f, chord.z};
    mkw::vr::detail::Vec3 horizDir = aimFwd;
    if (mkw::vr::detail::Normalize(chordH)) {
        const float deltaYaw = std::atan2(aimFwd.z * chordH.x - aimFwd.x * chordH.z,
                                          aimFwd.x * chordH.x + aimFwd.z * chordH.z);
        constexpr float kMaxYaw = mkw::vr::DglState::GroundCorridor::kHalfAngleRad;
        const float outYaw = std::clamp(deltaYaw * 0.45f, -kMaxYaw, kMaxYaw);
        const float cOut = std::cos(outYaw);
        const float sOut = std::sin(outYaw);
        horizDir = {aimFwd.x * cOut + aimFwd.z * sOut, 0.0f, -aimFwd.x * sOut + aimFwd.z * cOut};
    }
    const float horizLen = std::sqrt(chord.x * chord.x + chord.z * chord.z);
    const float pitch =
        std::clamp(std::atan2(chord.y, std::max(horizLen, 1.0e-4f)) * 0.38f + 0.02f, -0.04f, 0.14f);
    const mkw::vr::detail::Vec3 dir{horizDir.x * std::cos(pitch), std::sin(pitch),
                                    horizDir.z * std::cos(pitch)};
    outSwingMps = sp / std::max(upm, 1.0f);
    const float powerFrac =
        std::pow(std::clamp(outSwingMps / kDglFullPowerMps, 0.0f, 1.0f), kDglPowerCurve);
    const float launchSp = std::clamp(baseSp + (maxSp - baseSp) * powerFrac, minSp, maxSp);
    float avgYawRate = dr.handHist[bestIdx].yawRate;
    if (static_cast<uint32_t>(bestIdx + 1) < dr.handHistCount) {
        avgYawRate = 0.5f * (avgYawRate + dr.handHist[bestIdx + 1].yawRate);
    }
    outVel = {dir.x * launchSp, dir.y * launchSp, dir.z * launchSp};
    outBasis = dr.handHist[bestIdx].basis;
    outSpinY = (std::fabs(avgYawRate) >= 1.5f && avgYawRate < 0.0f) ? -1.0f : 1.0f;
    return true;
}

// Frisbee Golf (scene 15, DglScene): 1:1 6DoF disc holding & velocity tracking in DglDisk State 1 update
// (func_80207EE4). Verified in func_80207EE4.cpp lines 76-120: writes Disk +84..92 (pos) and +96..128
// (transposed 3x3 rotation), while DglObservePosture poses WS2_dgl_disk* directly.
extern "C" void WsrDglDiskHeld_80207ee4(CpuContext* ctx) {
    const uint32_t disk = ctx->gpr[3];
    MKW_GUEST_FUNC(80207EE4)(ctx);
    if (mkw::vr::WsrVRCurrentSceneId() != 15 || !mkw::vr::MkwVRPolicySessionActive() || disk == 0u) {
        return;
    }
    {
        const uint32_t pmAddr = ctx->gpr[13] - 13712u;
        const uint32_t pm = Memory::Contains(pmAddr, 4u) ? Memory::Read32(pmAddr) : 0u;
        if (pm != 0u && Memory::Contains(pm + 1479u, 1u) && Memory::Read8(pm + 1479u) != 0u) {
            std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
            auto& dr = mkw::vr::g_dgl;
            dr.releasePending = false;
            dr.releaseFramesLeft = 0u;
            dr.handHistCount = 0u;
            dr.prevGripHeld = false;
            dr.diskHeld = false;
            return;
        }
    }
    bool hasRigPose = false;
    mkw::vr::detail::Vec3 eyePos{};
    float yaw = 0.0f;
    float upm = 10.0f;
    uint64_t frame = 0u;
    {
        std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
        hasRigPose = mkw::vr::g_dgl.hasRigPose;
        eyePos = mkw::vr::g_dgl.lastEyePos;
        yaw = mkw::vr::g_dgl.stanceYaw;
        upm = mkw::vr::g_dgl.upm;
        frame = mkw::vr::g_policy.guest_frame_counter;
    }
    if (!hasRigPose) {
        return;
    }
    const mkw::vr::DrivingSnapshot driving = mkw::vr::OpenXRReadDriving();
    mkw::vr::Mtx34 discWorld{};
    mkw::vr::detail::Vec3 handPos{};
    if (!mkw::vr::FldComputeHandDiscWorld(driving, eyePos, yaw, upm, discWorld, &handPos)) {
        return;
    }
    mkw::vr::OpenXRWiiRemoteSample xr{};
    const bool hasXr = mkw::vr::OpenXRReadWiiRemote(xr);
    const bool gripHeld = driving.hands[1].squeeze > 0.5f ||
                          (hasXr && (xr.right_grip || (xr.hold & mkw::vr::wii_remote::kButtonB) != 0u));
    const mkw::vr::detail::Vec3 discPos{discWorld[3], discWorld[7], discWorld[11]};
    const auto now = std::chrono::steady_clock::now();
    bool triggerState2 = false;
    {
        std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
        auto& dr = mkw::vr::g_dgl;
        mkw::vr::detail::Vec3 instVel{};
        if (dr.handHistCount >= 1u) {
            const float dt = std::chrono::duration<float>(now - dr.handHist[0].time).count();
            if (dt > 1.0e-4f && dt < 0.25f) {
                instVel = {
                    (handPos.x - dr.handHist[0].pos.x) / dt,
                    (handPos.y - dr.handHist[0].pos.y) / dt,
                    (handPos.z - dr.handHist[0].pos.z) / dt,
                };
                const float sp = std::sqrt(instVel.x * instVel.x + instVel.y * instVel.y + instVel.z * instVel.z);
                const float capU = 25.0f * std::max(upm, 1.0f);  // 25 m/s (was 120 u/s, ~8 m/s)
                if (sp > capU) {
                    const float s = capU / sp;
                    instVel.x *= s;
                    instVel.y *= s;
                    instVel.z *= s;
                }
            }
        }
        const float handYaw = std::atan2(discWorld[8], discWorld[0]);
        if (dr.hasHandYawPrev) {
            float dy = handYaw - dr.handYawPrev;
            while (dy > 3.14159265f) {
                dy -= 6.2831853f;
            }
            while (dy < -3.14159265f) {
                dy += 6.2831853f;
            }
            dr.handYawRate = dy * 60.0f;
        }
        dr.handYawPrev = handYaw;
        dr.hasHandYawPrev = true;

        if (!dr.prevGripHeld && gripHeld) {
            dr.handHistCount = 0u;
        }
        for (int i = 11; i > 0; --i) {
            dr.handHist[i] = dr.handHist[i - 1];
        }
        dr.handHist[0] = {handPos, instVel, discWorld, dr.handYawRate, now};
        if (dr.handHistCount < 12u) {
            ++dr.handHistCount;
        }
        dr.handVelWorld = instVel;
        dr.handDiscWorld = discWorld;
        dr.diskHeld = true;
        dr.inFlight = false;
        dr.diskHeldFrame = frame;

        if (dr.prevGripHeld && !gripHeld) {
            const uint32_t diskType = Memory::Contains(disk + 8u, 4u) ? Memory::Read32(disk + 8u) : 0u;
            mkw::vr::detail::Vec3 relVel{};
            mkw::vr::Mtx34 relBasis{};
            float relSpinY = 1.0f;
            float relSwingMps = 0.0f;
            if (DglComputeReleaseFromHistoryLocked(dr, upm, diskType, now, relVel, relBasis, relSpinY,
                                                   relSwingMps, false)) {
                dr.releasePending = true;
                dr.releaseFramesLeft = 3u;
                dr.releasePos = discPos;
                dr.releaseVel = relVel;
                dr.releaseBasis = relBasis;
                dr.releaseSpinY = relSpinY;
                dr.releaseSwingMps = relSwingMps;
            }
        }
        if (dr.releasePending && dr.releaseFramesLeft > 0u) {
            --dr.releaseFramesLeft;
            if (dr.releaseFramesLeft == 0u) {
                triggerState2 = true;
            }
        }
        dr.prevGripHeld = gripHeld;
    }

    if (triggerState2 && Memory::Contains(disk + 16u, 4u) && Memory::Read32(disk + 16u) == 1u &&
        Memory::Contains(disk + 24u, 12u)) {
        // Verified 0x80345AD8 inline ChangeState(disk + 12, 2) pattern (func_80209714.cpp lines 1392-1445).
        Memory::Write32(disk + 24u, 2u);
        Memory::Write8(disk + 33u, 1u);
        Memory::Write8(disk + 34u, 1u);
    }

    if (Memory::Contains(disk + 84u, 12u)) {
        Memory::WriteFloat32(disk + 84u, discPos.x);
        Memory::WriteFloat32(disk + 88u, discPos.y);
        Memory::WriteFloat32(disk + 92u, discPos.z);
    }
    if (Memory::Contains(disk + 96u, 36u)) {
        Memory::WriteFloat32(disk + 96u, -discWorld[0]);
        Memory::WriteFloat32(disk + 100u, -discWorld[4]);
        Memory::WriteFloat32(disk + 104u, -discWorld[8]);
        Memory::WriteFloat32(disk + 108u, -discWorld[1]);
        Memory::WriteFloat32(disk + 112u, -discWorld[5]);
        Memory::WriteFloat32(disk + 116u, -discWorld[9]);
        Memory::WriteFloat32(disk + 120u, discWorld[2]);
        Memory::WriteFloat32(disk + 124u, discWorld[6]);
        Memory::WriteFloat32(disk + 128u, discWorld[10]);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x80207EE4, WsrDglDiskHeld_80207ee4, "WsrDglDiskHeld_80207ee4");

// Frisbee Golf (scene 15, DglScene): one-shot State 2 launch (func_80208260).
// Verified in func_80208260.cpp lines 3763-4120: disk +476 -> phys, phys +16 -> body, disk +8 -> diskType,
// 0x806B7338 + diskType * 140 + 76 -> spinPerSpeed, and disk +292..324 stores (-bodyZ, -bodyY, -bodyX).
extern "C" void WsrDglDiskLaunch_80208260(CpuContext* ctx) {
    const uint32_t disk = ctx->gpr[3];
    MKW_GUEST_FUNC(80208260)(ctx);
    if (mkw::vr::WsrVRCurrentSceneId() != 15 || !mkw::vr::MkwVRPolicySessionActive() ||
        disk == 0u || !Memory::Contains(disk + 476u, 4u)) {
        return;
    }
    {
        const uint32_t pmAddr = ctx->gpr[13] - 13712u;
        const uint32_t pm = Memory::Contains(pmAddr, 4u) ? Memory::Read32(pmAddr) : 0u;
        if (pm != 0u && Memory::Contains(pm + 1479u, 1u) && Memory::Read8(pm + 1479u) != 0u) {
            return;
        }
    }
    const uint32_t diskType = Memory::Contains(disk + 8u, 4u) ? Memory::Read32(disk + 8u) : 0u;
    bool hasRig = false;
    bool pending = false;
    mkw::vr::detail::Vec3 pos{}, vel{};
    mkw::vr::Mtx34 basis{};
    float spinY = 1.0f;
    float swingMps = 0.0f;
    float aimYaw = 0.0f;
    {
        std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
        auto& dr = mkw::vr::g_dgl;
        hasRig = dr.hasRigPose;
        aimYaw = dr.aimYaw;
        pending = dr.releasePending;
        pos = pending ? dr.releasePos
                      : mkw::vr::detail::Vec3{dr.handDiscWorld[3], dr.handDiscWorld[7], dr.handDiscWorld[11]};
        if (pending) {
            vel = dr.releaseVel;
            basis = dr.releaseBasis;
            spinY = dr.releaseSpinY;
            swingMps = dr.releaseSwingMps;
        } else {
            DglComputeReleaseFromHistoryLocked(dr, dr.upm, diskType, std::chrono::steady_clock::now(),
                                               vel, basis, spinY, swingMps, true);
        }
        dr.releasePending = false;
        dr.releaseFramesLeft = 0u;
        dr.diskHeld = false;
        dr.inFlight = true;
        dr.flightDir = vel;
        dr.flightDisk = disk;
    }
    const uint32_t phys = Memory::Read32(disk + 476u);
    if (hasRig && phys != 0u && Memory::Contains(phys + 16u, 4u)) {
        const uint32_t body = Memory::Read32(phys + 16u);
        if (body != 0u && Memory::Contains(body + 4u, 72u)) {
            const float gvx = Memory::ReadFloat32(body + 16u);
            const float gvy = Memory::ReadFloat32(body + 20u);
            const float gvz = Memory::ReadFloat32(body + 24u);

            float minSp = 0.36f, maxSp = 0.96f;
            if (diskType == 0u) {
                minSp = 0.38f;
                maxSp = 0.96f;
            } else if (diskType == 1u) {
                minSp = 0.30f;
                maxSp = 0.74f;
            } else if (diskType == 2u) {
                minSp = 0.22f;
                maxSp = 0.60f;
            }
            float sp = std::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
            if (sp < 1.0e-4f) {
                vel = {-std::sin(aimYaw), 0.05f, -std::cos(aimYaw)};
                sp = std::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
            }
            const float targetSp = std::clamp(sp, minSp, maxSp);
            const float scale = targetSp / std::max(sp, 1.0e-4f);
            const mkw::vr::detail::Vec3 launchVel{vel.x * scale, vel.y * scale, vel.z * scale};

            float spinPerSpeed = 0.50f;
            if (diskType < 4u) {
                const uint32_t paramAddr = 0x806B7338u + diskType * 140u + 76u;
                if (Memory::Contains(paramAddr, 4u)) {
                    const float raw = Memory::ReadFloat32(paramAddr);
                    if (std::isfinite(raw) && raw >= 0.1f && raw <= 1.5f) {
                        spinPerSpeed = raw;
                    }
                }
            }
            const float spinSign = (spinY < 0.0f) ? -1.0f : 1.0f;
            const float spinMag = std::clamp(targetSp * spinPerSpeed * 1.10f, 0.22f, 0.62f);
            spinY = spinSign * spinMag;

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
            const float absBank = std::fabs(rawBank);
            const float bankSign = (rawBank < 0.0f) ? -1.0f : 1.0f;
            float bank = 0.0f;
            if (absBank > 0.25f) {
                if (absBank <= 0.70f) {
                    bank = bankSign * (absBank - 0.25f) * 0.18f;
                } else {
                    const float t = std::clamp((absBank - 0.70f) / (1.57f - 0.70f), 0.0f, 1.0f);
                    bank = bankSign * (0.081f + t * t * (1.45f - 0.081f));
                }
            }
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

            const uint8_t gameMiss = Memory::Contains(disk + 80u, 1u) ? Memory::Read8(disk + 80u) : 0u;
            if (Memory::Contains(disk + 80u, 1u)) {
                Memory::Write8(disk + 80u, 0u);
            }

            static std::atomic<uint32_t> s_dglLaunchLogs{0};
            if (s_dglLaunchLogs.fetch_add(1u) < 24u) {
                std::fprintf(stderr,
                             "[wsr-vr] dgl launch diskType=%u gameVel=(%.2f,%.2f,%.2f) gameMiss=%u -> swingMps=%.1f "
                             "rawBank=%.2f bank=%.2f vrPos=(%.2f,%.2f,%.2f) vrVel=(%.2f,%.2f,%.2f) vrSpinY=%.2f "
                             "discY=(%.2f,%.2f,%.2f) pending=%d\n",
                             diskType, gvx, gvy, gvz, static_cast<unsigned>(gameMiss), swingMps, rawBank, bank,
                             pos.x, pos.y, pos.z, launchVel.x, launchVel.y, launchVel.z, spinY, discY.x, discY.y,
                             discY.z, pending ? 1 : 0);
            }

            const mkw::vr::detail::Vec3 bodyX{-discX.x, -discX.y, -discX.z};
            const mkw::vr::detail::Vec3 bodyY{-discY.x, -discY.y, -discY.z};
            const mkw::vr::detail::Vec3 bodyZ{discZ.x, discZ.y, discZ.z};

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

            // Flight camera from our throw (user, 2026-12-21: "The framing feels wrong"). The launch's last call
            // (0x80209608, listener *(disk + 0x1E4) slot +8 = 0x80203AF4 -> 0x8020221C -> 0x801FF874 ->
            // 0x80201038) handed the game's own throw velocity (getter 0x8020784C) to the flight camera through
            // 0x80213A80(cam, &vel, f1, f2), cam = *(*(r13 - 0x35A0) + 0x4B4), f1 = f2 = SDA2 r2 - 0x5274; it
            // stores vel at cam + 0x6C, f1 / f2 at + 0x7C / + 0x80, resets its counters and restarts it (vtable
            // + 0x24). Run base_1797915606 showed the camera parked ~230 u left of the game's path, not ours.
            // Repeat that one call with our velocity (0x80201038 itself also calls 0x80220DF0, not repeated).
            {
                const uint32_t camMgr = Memory::Contains(0x806F87C0u - 0x35A0u, 4u) ? Memory::Read32(0x806F87C0u - 0x35A0u) : 0u;
                const uint32_t cam = Memory::Contains(camMgr + 0x4B4u, 4u) ? Memory::Read32(camMgr + 0x4B4u) : 0u;
                if (cam != 0u && Memory::Contains(cam, 0xA4u) && Memory::Contains(Memory::Read32(cam), 0x28u)) {
                    const float k = Memory::ReadFloat32(0x806FE720u - 0x5274u);
                    GuestInterruptCallbackContext interrupt;
                    CpuContext* cpu = interrupt.get();
                    const uint32_t oldSp = cpu->gpr[1];
                    const uint32_t sp = (oldSp - 0x100u) & ~0xFu;
                    if (Memory::Contains(sp, 0x100u)) {
                        Memory::Write32(sp, oldSp);
                        Memory::WriteFloat32(sp + 0x20u, launchVel.x);
                        Memory::WriteFloat32(sp + 0x24u, launchVel.y);
                        Memory::WriteFloat32(sp + 0x28u, launchVel.z);
                        cpu->gpr[1] = sp;
                        cpu->gpr[3] = cam;
                        cpu->gpr[4] = sp + 0x20u;
                        cpu->fpr[1].d = k;
                        cpu->fpr[2].d = k;
                        MKW_GUEST_FUNC(80213A80)(cpu);
                        cpu->gpr[1] = oldSp;
                        std::fprintf(stderr, "[wsr-vr] dgl flight camera re-aimed: cam %08X vel (%.2f, %.2f, %.2f) (game's was (%.2f, %.2f, %.2f)), k %.2f\n",
                                     cam, launchVel.x, launchVel.y, launchVel.z, gvx, gvy, gvz, k);
                    }
                }
            }

            if (Memory::Contains(disk + 292u, 36u)) {
                Memory::WriteFloat32(disk + 292u, -bodyZ.x);
                Memory::WriteFloat32(disk + 296u, -bodyZ.y);
                Memory::WriteFloat32(disk + 300u, -bodyZ.z);
                Memory::WriteFloat32(disk + 304u, -bodyY.x);
                Memory::WriteFloat32(disk + 308u, -bodyY.y);
                Memory::WriteFloat32(disk + 312u, -bodyY.z);
                Memory::WriteFloat32(disk + 316u, -bodyX.x);
                Memory::WriteFloat32(disk + 320u, -bodyX.y);
                Memory::WriteFloat32(disk + 324u, -bodyX.z);
            }
        }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x80208260, WsrDglDiskLaunch_80208260, "WsrDglDiskLaunch_80208260");
