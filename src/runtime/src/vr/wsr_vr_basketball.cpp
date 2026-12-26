// SPDX-License-Identifier: GPL-3.0-or-later
//
// Basketball (scene 8, BskScene): first person, hand-held ball, teleport between the 3-Point Contest racks, free
// movement and direction-aimed passes in the Pickup Game. Addresses: NOTES.md "Phase 3 · Basketball".

#include "vr/mkw_vr_policy.h"
#include "vr/mkw_vr_culling.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/openxr_driving.h"
#include "vr/openxr_wii_remote.h"
#include "vr/wsr_vr_scene.h"
#include "vr/wsr_vr_throw.h"
#include "wsr_vr_basketball.h"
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

BskRig g_bsk;
std::atomic<bool> g_bskFirstPerson{false};
std::atomic<bool> g_bskHoldsBall{false};
std::atomic<bool> g_bskLeftHanded{false};

// Basketball: hide the controlled Mii's own models (the ones standing on its body), show the others again.
// Its hands (WS2_ava_hand2L / 2R, already in the Mii's skin colour) go onto the controllers instead.
void BskObservePosture(uint32_t scnMdlAddr, uint32_t resMdl, uint32_t parentMtxAddr) noexcept {
    char name[48]{};
    const int32_t nameOff = static_cast<int32_t>(Memory::Read32(resMdl + 0x48u));
    const uint32_t nameAddr = resMdl + static_cast<uint32_t>(nameOff);
    if (nameOff > 0 && Memory::Contains(nameAddr, 48u)) {
        for (size_t i = 0; i < sizeof(name) - 1u; ++i) {
            name[i] = static_cast<char>(Memory::Read8(nameAddr + static_cast<uint32_t>(i)));
            if (name[i] == 0) {
                break;
            }
        }
    }
    const detail::Vec3 pos{Memory::ReadFloat32(scnMdlAddr + 0x48u), Memory::ReadFloat32(scnMdlAddr + 0x58u),
                           Memory::ReadFloat32(scnMdlAddr + 0x68u)};
    constexpr uint32_t kDisableDrawMask = (1u << 5) | (1u << 6);
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& b = g_bsk;
    bool known = false;
    for (uint32_t i = 0; i < b.seenCount && !known; ++i) {
        known = std::strncmp(b.seenNames[i], name, sizeof(name)) == 0;
    }
    if (!known && b.seenCount < 60u) {
        std::memcpy(b.seenNames[b.seenCount++], name, sizeof(name));
        std::fprintf(stderr, "[wsr-vr] bsk-census mdl=0x%08X name=%s pos=(%.2f,%.2f,%.2f) bboxY=%.2f..%.2f scale=%.2f\n",
                     scnMdlAddr, name, pos.x, pos.y, pos.z, Memory::ReadFloat32(resMdl + 0x6Cu),
                     Memory::ReadFloat32(resMdl + 0x78u),
                     std::sqrt(Memory::ReadFloat32(scnMdlAddr + 0x3Cu) * Memory::ReadFloat32(scnMdlAddr + 0x3Cu) +
                               Memory::ReadFloat32(scnMdlAddr + 0x4Cu) * Memory::ReadFloat32(scnMdlAddr + 0x4Cu) +
                               Memory::ReadFloat32(scnMdlAddr + 0x5Cu) * Memory::ReadFloat32(scnMdlAddr + 0x5Cu)));
    }
    if (std::strncmp(name, "WS2_ava", 7) != 0) {
        return;
    }
    const float dx = pos.x - b.bodyPos.x, dz = pos.z - b.bodyPos.z;
    const bool firstPerson = b.hasPlayer && b.hasRigPose && g_bskFirstPerson.load(std::memory_order_relaxed);
    bool hide = firstPerson && dx * dx + dz * dz < 2.0f * 2.0f;
    const bool isHand = std::strncmp(name, "WS2_ava_hand", 12) == 0;
    if (hide && !isHand) {
        const float sc = std::sqrt(Memory::ReadFloat32(scnMdlAddr + 0x3Cu) * Memory::ReadFloat32(scnMdlAddr + 0x3Cu) +
                                   Memory::ReadFloat32(scnMdlAddr + 0x4Cu) * Memory::ReadFloat32(scnMdlAddr + 0x4Cu) +
                                   Memory::ReadFloat32(scnMdlAddr + 0x5Cu) * Memory::ReadFloat32(scnMdlAddr + 0x5Cu));
        if (std::strncmp(name, "WS2_avaA", 8) == 0 && sc > 0.5f && sc < 2.0f && std::fabs(sc - b.avatarScale) > 0.01f) {
            b.avatarScale = sc;
            std::fprintf(stderr, "[wsr-vr] bsk avatar scale %.3f (%s)\n", sc, name);
        }
    }
    if (isHand) {
        const size_t len = std::strlen(name);
        const char last = len > 0u ? name[len - 1u] : 0;
        hide = false;
        if (firstPerson && (last == 'L' || last == 'R')) {
            // Where the game wants this hand now: parent x local (+0x0C); +0x3C is still last frame's.
            Mtx34 local{}, parent{}, gameWorld{};
            for (uint32_t i = 0; i < 12u; ++i) {
                local[i] = Memory::ReadFloat32(scnMdlAddr + 0x0Cu + i * 4u);
            }
            const bool hasParent = parentMtxAddr != 0u && Memory::Contains(parentMtxAddr, 48u);
            if (hasParent) {
                for (uint32_t i = 0; i < 12u; ++i) {
                    parent[i] = Memory::ReadFloat32(parentMtxAddr + i * 4u);
                }
                gameWorld = MulMtx34(parent, local);
            } else {
                gameWorld = local;
            }
            const float hx = gameWorld[3] - b.bodyPos.x, hy = gameWorld[7] - b.bodyPos.y - 8.0f,
                        hz = gameWorld[11] - b.bodyPos.z;
            const float dist = std::sqrt(hx * hx + hy * hy + hz * hz);
            const uint64_t frame = g_policy.guest_frame_counter;
            const int side = last == 'R' ? 1 : 0;
            BskRig::HandModel* self = nullptr;
            BskRig::HandModel* spare = nullptr;
            for (auto& h : b.handModels) {
                if (h.mdl == scnMdlAddr) {
                    self = &h;
                } else if (h.mdl == 0u || h.frame + 60u < frame) {
                    spare = &h;
                }
            }
            if (self == nullptr && spare != nullptr) {
                self = spare;
                *self = {scnMdlAddr, side, dist, frame, false};
            }
            if (self != nullptr && std::isfinite(dist)) {
                self->dist += (dist - self->dist) * 0.05f;
                self->frame = frame;
                bool ours = self->dist < 14.0f;
                for (const auto& h : b.handModels) {
                    if (&h != self && h.mdl != 0u && h.side == side && h.frame + 10u >= frame && h.dist < self->dist) {
                        ours = false;
                    }
                }
                if (ours && !b.handTracked[side]) {
                    hide = true;
                } else if (ours) {
                    float sc = std::sqrt(gameWorld[0] * gameWorld[0] + gameWorld[4] * gameWorld[4] +
                                         gameWorld[8] * gameWorld[8]);
                    constexpr float kHandSize = 0.6f;  // the game's fists are 22 cm long at the player's scale
                    sc = (std::isfinite(sc) && sc > 0.3f && sc < 3.0f ? sc : 1.0f) * kHandSize;
                    if (!self->logged) {
                        self->logged = true;
                        std::fprintf(stderr, "[wsr-vr] bsk hand %s mdl=0x%08X dist=%.1f scale=%.2f game=(%.1f,%.1f,%.1f)\n",
                                     name, scnMdlAddr, self->dist, sc, gameWorld[3], gameWorld[7], gameWorld[11]);
                    }
                    // Model: wrist at the origin, fingers +X, thumb +Y, palm -Z on the right hand and +Z on the
                    // left. Controller held upright: fingers -Z, thumb +Y, palms facing each other.
                    const Mtx34& c = b.handWorld[side];
                    constexpr float kPalm = 0.75f;  // wrist to palm centre, model u
                    Mtx34 world{};
                    for (uint32_t row = 0; row < 3u; ++row) {
                        world[row * 4u] = -c[row * 4u + 2u] * sc;
                        world[row * 4u + 1u] = c[row * 4u + 1u] * sc;
                        world[row * 4u + 2u] = c[row * 4u] * sc;
                        world[row * 4u + 3u] = c[row * 4u + 3u] + c[row * 4u + 2u] * kPalm * sc;
                    }
                    Mtx34 out = world, inv{};
                    if (hasParent && InvertAffineMtx34(parent, inv)) {
                        out = MulMtx34(inv, world);
                    }
                    for (uint32_t i = 0; i < 12u; ++i) {
                        Memory::WriteFloat32(scnMdlAddr + 0x0Cu + i * 4u, out[i]);
                        Memory::WriteFloat32(scnMdlAddr + 0x3Cu + i * 4u, world[i]);
                    }
                }
            }
        }
    }
    uint32_t* slot = nullptr;
    uint32_t* freeSlot = nullptr;
    for (auto& h : b.hidden) {
        if (h == scnMdlAddr) {
            slot = &h;
        } else if (h == 0u) {
            freeSlot = &h;
        }
    }
    const uint32_t flags = Memory::Read32(scnMdlAddr + 0xCCu);
    if (hide && (slot != nullptr || freeSlot != nullptr)) {
        *(slot != nullptr ? slot : freeSlot) = scnMdlAddr;
        Memory::Write32(scnMdlAddr + 0xCCu, flags | kDisableDrawMask);
    } else if (!hide && slot != nullptr) {
        *slot = 0u;
        Memory::Write32(scnMdlAddr + 0xCCu, flags & ~kDisableDrawMask);
    }
}

namespace {
constexpr uint32_t kBskGameInfoPtr = 0x806F6160u;   // r13-0x2660; info +0x14: 0 Pickup, 1 3-Point Contest
constexpr uint32_t kBskHumanCtlVtbl = 0x806E0F60u;  // human controller (0x8050C180); CPU: 0x806E34E8
constexpr float kBskGravity = 0.002f;               // u per 1/240 s step, per step (0x80500BC0)

uint32_t BskPtr(uint32_t addr, uint32_t need = 4u) noexcept {
    if (addr == 0u || !Memory::Contains(addr, 4u)) {
        return 0u;
    }
    const uint32_t p = Memory::Read32(addr);
    return p >= 0x80000000u && Memory::Contains(p, need) ? p : 0u;
}
// State offset of a PTMF state machine (word 0 = current state object, 0x803574DC).
uint32_t BskState(uint32_t machine) noexcept {
    return machine == 0u ? 0u : Memory::Read32(machine) - machine;
}
detail::Vec3 BskReadVec(uint32_t a) noexcept {
    return {Memory::ReadFloat32(a), Memory::ReadFloat32(a + 4u), Memory::ReadFloat32(a + 8u)};
}
void BskWriteVec(uint32_t a, const detail::Vec3& v) noexcept {
    Memory::WriteFloat32(a, v.x);
    Memory::WriteFloat32(a + 4u, v.y);
    Memory::WriteFloat32(a + 8u, v.z);
}
void BskWriteBallPos(uint32_t phys, const detail::Vec3& p) noexcept {
    Memory::WriteFloat32(phys + 0x10u, p.x);
    Memory::WriteFloat32(phys + 0x20u, p.y);
    Memory::WriteFloat32(phys + 0x30u, p.z);
}
bool BskIsHuman(uint32_t player) noexcept {
    const uint32_t ctl = BskPtr(player + 0x158u, 0xD0u);
    return ctl != 0u && Memory::Read32(ctl) == kBskHumanCtlVtbl;
}
uint32_t BskHeldBall(uint32_t player) noexcept {
    const uint32_t fsm = BskPtr(player + 0x160u, 0x288u);
    return fsm == 0u ? 0u : BskPtr(fsm + 0x25Cu, 0x5Cu);
}
// The hand set for the player in the game: 0x80526FD0 stores 2 for a left-handed Mii (0x8027B578(character, 0) == 2),
// else 1, at game info (*0x806F6160) +0x2C + 4 * index. Index: Pickup the team (game +0x320, its first player in the
// list at team +0x118; 0x80508068), contest the controller's +4 (0x80523D70). -1 when it is not set yet.
int BskGameHand(uint32_t game, bool contest, uint32_t firstHuman) noexcept {
    uint32_t index = 0xFFFFFFFFu;
    if (contest) {
        const uint32_t ctl = BskPtr(firstHuman + 0x158u, 0xD0u);
        index = ctl != 0u ? Memory::Read32(ctl + 4u) : index;
    } else {
        for (uint32_t i = 0; i < 2u && index > 3u; ++i) {
            const uint32_t team = BskPtr(game + 0x320u + i * 4u, 0x16Cu);
            const uint32_t slot = team != 0u ? BskPtr(team + 0x118u, 4u) : 0u;
            const uint32_t captain = slot != 0u ? BskPtr(slot, 0x16Cu) : 0u;
            if (captain != 0u && BskIsHuman(captain)) {
                index = i;
            }
        }
    }
    const uint32_t info = BskPtr(0x806F6160u, 0x3Cu);
    if (index > 3u || info == 0u) {
        return -1;
    }
    const uint32_t v = Memory::Read32(info + 0x2Cu + index * 4u);
    return v == 2u ? 0 : (v == 1u ? 1 : -1);
}
bool BskImmersive() noexcept {
    return g_policy.camera_mode == CameraMode::FirstPerson &&
           SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace;
}
float BskWrap(float a) noexcept {
    return std::remainder(a, 6.2831853f);
}
float BskYawTo(const detail::Vec3& from, const detail::Vec3& to) noexcept {
    return std::atan2(-(to.x - from.x), -(to.z - from.z));
}
// Seat-space vector to world, for the rig yaw (right = (cos,0,-sin), back = (sin,0,cos)).
detail::Vec3 BskSeatToWorld(float yaw, float x, float y, float z) noexcept {
    const float c = std::cos(yaw), s = std::sin(yaw);
    return {c * x + s * z, y, -s * x + c * z};
}

// Puts the rig over the player's body, the headset straight above it and looking at `target`.
void BskFace(BskRig& b, const DrivingSnapshot& d, const detail::Vec3& target) noexcept {
    const float headYaw = d.head_tracked ? std::atan2(d.seat_from_head[2], d.seat_from_head[10]) : 0.0f;
    b.yaw = BskWrap(BskYawTo(b.bodyPos, target) - headYaw);
    const detail::Vec3 h = d.head_tracked
                               ? BskSeatToWorld(b.yaw, d.seat_from_head[3] * b.upm, 0.0f, d.seat_from_head[11] * b.upm)
                               : detail::Vec3{};
    b.offX = -h.x;
    b.offZ = -h.z;
}

// Value of one of the game's own shot curves, x in 0..1 (sampled from the human controller by BskSampleCurves).
float BskCurveAt(const std::array<float, 65>& c, float x) noexcept {
    const float u = std::clamp(x, 0.0f, 1.0f) * 64.0f;
    const size_t i = std::min<size_t>(static_cast<size_t>(u), 63u);
    return c[i] + (c[i + 1u] - c[i]) * (u - static_cast<float>(i));
}

// Launch velocity (u per 1/240 s) of a shot, rated the way the original does it (0x8051B304):
//  - strength (0x8051AD68): the speed is scaled by the controller's curve +0xD8, 0.42 at none, 1.0 from 0.3 to 0.75
//    of the full strength, 1.1 at full. So a soft throw falls short and a wild one goes long.
//  - sideways (0x8051B1F0): the error runs through a mix of the curves +0xCC (gentle) and +0xD4 (steep) and turns the
//    shot by up to 4 degrees; the mix is the game's shot difficulty (+0xB4 plus +0xB8). The original's error is the
//    flick's timing, here it is the throw's direction. The guide hand takes the gentle curve alone.
//    That help is only for a throw meant for the ring: from 8 to 16 degrees off (11 to 20 with the guide hand) it fades
//    out, and past that the ball goes where it was thrown (user 2026-12-22: "aim off to the side, it still flies off
//    to the hoop").
detail::Vec3 BskShotVelocity(const detail::Vec3& p, const detail::Vec3& v, const detail::Vec3& goal, bool guide,
                             const BskCurves& curves, float difficulty) noexcept {
    constexpr float kDeg = 0.0174533f, kDrag = 0.9999f;  // 0x80500BC0: v = 0.9999 v - 0.002, then p += v
    constexpr float kDropTan = 1.15f;                    // falls through the ring at 49 degrees
    const float gx = goal.x - p.x, gz = goal.z - p.z, h = goal.y - p.y;
    const float d = std::sqrt(gx * gx + gz * gz);
    const float speed = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (d < 1.0f || speed < 1e-4f) {
        return v;
    }
    const float goalAz = std::atan2(gx, gz);
    float err = BskWrap(std::atan2(v.x, v.z) - goalAz);
    {
        // A hand going almost straight up (or down, let go late) has no reliable compass direction: 5 cm of sway turned
        // such a shot by 100 degrees. From 45 to 70 degrees of slope the error becomes the sideways lean instead.
        const float flat = std::sqrt(v.x * v.x + v.z * v.z);
        const float slope = std::atan2(std::fabs(v.y), flat);
        const float w0 = std::clamp((slope - 45.0f * kDeg) / (25.0f * kDeg), 0.0f, 1.0f);
        const float w = w0 * w0 * (3.0f - 2.0f * w0);
        const float ahead = flat * std::cos(err);
        const float lean = std::atan2(flat * std::sin(err), std::sqrt(ahead * ahead + v.y * v.y));
        err += (lean - err) * w;
    }
    if (std::fabs(err) > 75.0f * kDeg) {
        return v;  // not at the ring at all
    }
    constexpr float kFullErr = 30.0f * kDeg;  // direction error that counts as the original's full timing error
    constexpr float kFullStrength = 3.33f;    // so the good band 0.3..0.75 is 1.0..2.5 x the needed speed
    const float mix = guide ? 0.0f : std::clamp(difficulty, 0.0f, 1.0f);
    const float x = 0.5f + 0.5f * std::clamp(err / kFullErr, -1.0f, 1.0f);
    const float gentle = BskCurveAt(curves.gentle, x), steep = BskCurveAt(curves.steep, x);
    const float side = 2.0f * (gentle + (steep - gentle) * mix) - 1.0f;
    const float helpEnd = (guide ? 11.0f : 8.0f) * kDeg, freeFrom = (guide ? 20.0f : 16.0f) * kDeg;
    const float u = std::clamp((std::fabs(err) - helpEnd) / (freeFrom - helpEnd), 0.0f, 1.0f);
    const float own = u * u * (3.0f - 2.0f * u);  // share of the throw's own direction
    const float helped = side * 4.0f * kDeg;
    const float az = goalAz + helped + (err - helped) * own;
    // Flight time of the arc that comes down at that angle, then the exact start velocity for it with the drag.
    const float tanEl = std::max(0.6f, kDropTan + 2.0f * h / d);
    const float t = std::sqrt(std::max(1.0f, 2.0f * (d * tanEl - h) / kBskGravity));
    const int steps = std::clamp(static_cast<int>(std::lround(t)), 30, 600);
    float k = 1.0f, sumK = 0.0f, fallV = 0.0f, fall = 0.0f;
    for (int i = 0; i < steps; ++i) {
        k *= kDrag;
        sumK += k;
        fallV = fallV * kDrag - kBskGravity;
        fall += fallV;
    }
    float vh = d / sumK, vy = (h - fall) / sumK;
    const float ratio = speed / std::sqrt(vh * vh + vy * vy);
    float power = BskCurveAt(curves.power, ratio / kFullStrength);
    power = guide ? 1.0f + (power - 1.0f) * 0.5f : power;
    vh *= power;
    vy *= power;
    std::fprintf(stderr, "[wsr-vr] bsk shot aim err=%.0f->%.1f deg strength=%.2f->%.2f guide=%d difficulty=%.2f dist=%.1f steps=%d\n",
                 err / kDeg, BskWrap(az - goalAz) / kDeg, ratio, power, guide ? 1 : 0, difficulty, d, steps);
    return {std::sin(az) * vh, vy, std::cos(az) * vh};
}

// Launch velocity of a pass that reaches `to`, at the thrown speed kept between 12 and 22 m/s along the floor.
detail::Vec3 BskPassVelocity(const detail::Vec3& p, const detail::Vec3& to, float speed, float upm) noexcept {
    const float dx = to.x - p.x, dz = to.z - p.z;
    const float d = std::max(1.0f, std::sqrt(dx * dx + dz * dz));
    const float vh = std::clamp(speed, 12.0f * upm / 240.0f, 22.0f * upm / 240.0f);
    const float t = d / vh;
    return {dx / t, (to.y - p.y) / t + 0.5f * kBskGravity * t, dz / t};
}

detail::Vec3 BskChest(uint32_t player, float upm) noexcept {
    const uint32_t body = BskPtr(player + 0x15Cu, 0x11Cu);
    detail::Vec3 p = body != 0u ? BskReadVec(body + 0xCu) : detail::Vec3{};
    p.y += 1.1f * upm;
    return p;
}

void BskCancelRelease(BskRig& b, const char* why) noexcept {
    std::fprintf(stderr, "[wsr-vr] bsk release cancelled (%s) shot=%d pass=%d\n", why, b.shotPending ? 1 : 0, b.passIdx);
    b.shotPending = false;
    b.passIdx = -1;
    b.sim = false;
    b.dunk = false;
}

// Where a dunked ball is let go: just above the ring's centre.
detail::Vec3 BskDunkPoint(const BskRig& b) noexcept {
    return {b.goal.x, b.goal.y + b.ballRadius + 0.6f, b.goal.z};
}

// Starts and moves the player's jump. The height goes into b.bodyPos.y, so the view and the hands go up with it.
// Take-off: the A button, or the head going up faster than 1 m/s from 5 cm above standing height.
// block: where the opponents' ball will be, while one of them shoots; the jump then goes to it, as the original's
// defender jumps towards the shooter (0x8052F5C4), and is quicker than a plain one.
void BskJump(BskRig& b, const DrivingSnapshot& d, bool pressA, bool allowed, bool dunkable,
             const detail::Vec3* block) noexcept {
    constexpr float kDt = 1.0f / 60.0f, kG = 9.81f;
    // The painted (blue) area in front of the ring: the original's own dunk zone (r13-0x5B84 / -0x5B80, 0x80502224).
    constexpr float kPaintX = 70.0f, kPaintZ = 20.7f;
    bool real = false;
    if (d.head_tracked && d.sample_ns > b.headNs) {
        const float y = d.seat_from_head[7], dt = static_cast<float>(d.sample_ns - b.headNs) * 1e-9f;
        const float v = dt > 0.004f && dt < 0.10f ? (y - b.headY) / dt : 0.0f;
        const float over = b.originM + y - b.playerEyeM;
        b.headRising = v > 1.0f && v < 6.0f ? b.headRising + 1u : 0u;
        b.jumpArmed = b.jumpArmed || over < 0.04f;
        real = b.jumpArmed && b.headRising >= 2u && over > 0.05f;
        b.headY = y;
        b.headNs = d.sample_ns;
    }
    const bool a = pressA && !b.jumpAWas;
    b.jumpAWas = pressA;
    if (!b.jumping && allowed && (a || real)) {
        b.jumping = true;
        b.leap = b.lunge = false;
        b.jumpTime = 0.0f;
        b.jumpArmed = false;
        const float apex = a ? 0.60f : 0.40f;  // m; a real jump adds its own height
        b.jumpSpeed = std::sqrt(2.0f * kG * apex);
        const detail::Vec3 h = d.head_tracked
                                   ? BskSeatToWorld(b.yaw, d.seat_from_head[3] * b.upm, 0.0f, d.seat_from_head[11] * b.upm)
                                   : detail::Vec3{};
        const detail::Vec3 head{b.bodyPos.x + b.offX + h.x, 0.0f, b.bodyPos.z + b.offZ + h.z};
        float dx = head.x - b.goal.x, dz = head.z - b.goal.z;
        const float dist = std::sqrt(dx * dx + dz * dz);
        const detail::Vec3 look = d.head_tracked ? BskSeatToWorld(b.yaw, -d.seat_from_head[2], 0.0f, -d.seat_from_head[10])
                                                 : BskSeatToWorld(b.yaw, 0.0f, 0.0f, -1.0f);
        const float away = std::fabs(BskWrap(std::atan2(look.x, look.z) - std::atan2(-dx, -dz)));
        const float side = b.goal.x > 0.0f ? 1.0f : -1.0f;
        if (block != nullptr) {
            const float bx = block->x - head.x, bz = block->z - head.z, far1 = std::sqrt(bx * bx + bz * bz);
            const float turned = std::fabs(BskWrap(std::atan2(look.x, look.z) - std::atan2(bx, bz)));
            const float go = turned < 1.75f ? std::clamp(far1 - 0.45f * b.upm, 0.0f, 3.2f * b.upm) / std::max(far1, 1e-3f) : 0.0f;
            b.leap = b.lunge = true;
            b.leapFrom = b.bodyPos;
            b.leapTo = {b.bodyPos.x + bx * go, 0.0f, b.bodyPos.z + bz * go};
            b.leapRise = 0.25f;
            b.leapHang = 0.35f;
            b.leapFall = 0.40f;
            // So that a raised hand, 0.35 m over the eyes, is at the ball.
            b.leapHeight = std::clamp(block->y / b.upm - b.playerEyeM - 0.35f, a ? 0.60f : 0.40f, 1.50f) * b.upm;
            std::fprintf(stderr, "[wsr-vr] bsk block jump: ball %.2f m away and %.2f m high, %.0f deg off, going %.2f m\n",
                         far1 / b.upm, block->y / b.upm, turned * 57.29578f, far1 * go / b.upm);
        } else if (dunkable && head.x * side > kPaintX && std::fabs(head.z) < kPaintZ && (away < 1.57f || dist < 0.8f * b.upm)) {
            // Up to the ring: the head level with it and 0.6 m from its centre, on the court's side.
            b.leapRise = std::clamp(0.55f + 0.1f * (dist / b.upm - 3.0f), 0.55f, 0.75f);
            b.leapHang = 0.50f;
            b.leapFall = 0.45f;
            const float n = std::max(dist, 1e-3f);
            dx = side * std::min(dx * side / n, -0.5f);
            dz /= n;
            const float m = std::max(1e-3f, std::sqrt(dx * dx + dz * dz));
            const float gap = 0.62f * b.upm;
            b.leap = true;
            b.leapFrom = b.bodyPos;
            b.leapTo = {b.bodyPos.x + b.goal.x + dx / m * gap - head.x, 0.0f, b.bodyPos.z + b.goal.z + dz / m * gap - head.z};
            const float headM = b.originM + (d.head_tracked ? std::clamp(d.seat_from_head[7], -0.4f, 0.1f) : 0.0f);
            b.leapHeight = std::clamp(b.goal.y - headM * b.upm, 0.0f, 30.0f);
            if (!b.raised) {
                b.raiseAsk = 30u;  // the game's shot state, as raising the ball does
            }
        }
        std::fprintf(stderr, "[wsr-vr] bsk jump %s%s ring %.1f m away, %.0f deg off, up %.1f u f=%llu\n", a ? "A" : "real",
                     b.lunge ? " BLOCK" : b.leap ? " LEAP" : "", dist / b.upm, away * 57.29578f,
                     b.leap ? b.leapHeight : apex * b.upm, static_cast<unsigned long long>(g_policy.guest_frame_counter));
    }
    if (!b.jumping) {
        return;
    }
    b.jumpTime += kDt;
    float y = 0.0f;
    if (b.leap) {
        const float t = std::min(1.0f, b.jumpTime / b.leapRise), up = 1.0f - (1.0f - t) * (1.0f - t);
        const float f = std::clamp((b.jumpTime - b.leapRise - b.leapHang) / b.leapFall, 0.0f, 1.0f);
        y = b.leapHeight * up * (1.0f - f * f);
        b.bodyPos.x = b.leapFrom.x + (b.leapTo.x - b.leapFrom.x) * up;
        b.bodyPos.z = b.leapFrom.z + (b.leapTo.z - b.leapFrom.z) * up;
        b.jumping = f < 1.0f;
    } else {
        y = (b.jumpSpeed - 0.5f * kG * b.jumpTime) * b.jumpTime * b.upm;
        b.jumping = y > 0.0f;
    }
    b.bodyPos.y = b.jumping ? y : 0.0f;
}

// Either hand against the opponents' shot in the air: the ball bounces off the hand, never on towards the ring.
// Original: the ball bounces off the Mii's joints (0x8050FBD4); these are the tracked hands instead.
bool BskBlock(BskRig& b) noexcept {
    detail::Vec3 vel[2]{};
    for (int side = 0; side < 2; ++side) {
        const Mtx34& h = b.handWorld[side];
        const detail::Vec3 p{h[3], h[7], h[11]};
        if (b.handTracked[side] && b.handPrevValid[side]) {
            vel[side] = {(p.x - b.handPrev[side].x) / 4.0f, (p.y - b.handPrev[side].y) / 4.0f,
                         (p.z - b.handPrev[side].z) / 4.0f};  // u per 1/240 s
        }
        b.handPrev[side] = p;
        b.handPrevValid[side] = b.handTracked[side];
    }
    b.blockWait -= b.blockWait > 0u ? 1u : 0u;
    const uint32_t def = BskPtr(b.player + 0x154u, 0x208u);
    const uint32_t ball = BskPtr(b.game + 0xF4u, 0x5Cu);
    const uint32_t phys = ball != 0u ? BskPtr(ball + 0xCu, 0x60u) : 0u;
    const uint32_t off = BskPtr(b.player + 0x150u, 0x2B4u);
    const uint32_t step = Memory::Read32(b.game + 0x110u);
    // Offence idle (+0x3C) = the other team attacks: the defence state alone also let the player's own shot through.
    const bool theirs = !b.contest && def != 0u && off != 0u && phys != 0u && BskState(off) == 0x3Cu &&
                        BskState(def) != 0x3Cu && BskState(b.game) == 0x1ECu;
    bool flying = theirs && (step == 0xAu || step == 0x14u) && (Memory::Read32(ball + 0x44u) & 0x10u) == 0u;
    bool shooterHolds = false;
    const uint32_t count = std::min(Memory::Read32(b.game + 0x40u), 6u);
    for (uint32_t i = 0; flying && i < count; ++i) {
        const uint32_t p = BskPtr(b.game + 0x58u + i * 4u, 0x16Cu);
        if (p != 0u && BskHeldBall(p) != 0u) {
            flying = false;
        }
    }
    for (uint32_t i = 0; theirs && i < count; ++i) {
        const uint32_t p = BskPtr(b.game + 0x58u + i * 4u, 0x16Cu);
        shooterHolds = shooterHolds || (p != 0u && !BskIsHuman(p) && BskHeldBall(p) != 0u);
    }
    b.shotFrames = theirs ? b.shotFrames + 1u : 0u;
    b.earlyBlock -= b.earlyBlock > 0u ? 1u : 0u;
    if (!flying && !shooterHolds) {
        b.blockBallValid = false;
        b.earlyBlock = 0u;
        if (b.shotGap < 1e8f) {
            std::fprintf(stderr, "[wsr-vr] bsk opponents' shot over, a hand came within %.2f m of the ball's surface\n",
                         b.shotGap / b.upm);
            b.shotGap = 1e9f;
        }
        return false;
    }
    const float reach = std::clamp(Memory::ReadFloat32(ball + 0x48u), 0.5f, 5.0f);
    const detail::Vec3 p{Memory::ReadFloat32(phys + 0x10u), Memory::ReadFloat32(phys + 0x20u), Memory::ReadFloat32(phys + 0x30u)};
    detail::Vec3 v = BskReadVec(phys + 0x34u);
    const detail::Vec3 last = b.blockBallValid ? b.blockBall : p;
    b.blockBall = p;
    b.blockBallValid = true;
    if (flying && b.shotGap > 1e8f) {
        std::fprintf(stderr, "[wsr-vr] bsk opponents' shot left %u frames after it began, at (%.1f,%.1f,%.1f) vel=(%.3f,%.3f,%.3f), "
                     "player (%.1f,%.1f,%.1f)%s f=%llu\n", b.shotFrames, p.x, p.y, p.z, v.x, v.y, v.z, b.bodyPos.x, b.bodyPos.y,
                     b.bodyPos.z, b.earlyBlock > 0u ? " hand on the ball" : "",
                     static_cast<unsigned long long>(g_policy.guest_frame_counter));
    }
    for (int side = 0; side < 2; ++side) {
        if (!b.handTracked[side]) {
            continue;
        }
        const Mtx34& h = b.handWorld[side];
        detail::Vec3 n{p.x - h[3], p.y - h[7], p.z - h[11]};
        // Closest the two came during the frame: both move more than the ball's size in one.
        const detail::Vec3 rel{p.x - last.x - vel[side].x * 4.0f, p.y - last.y - vel[side].y * 4.0f,
                               p.z - last.z - vel[side].z * 4.0f};
        const float rr = rel.x * rel.x + rel.y * rel.y + rel.z * rel.z;
        const float back = rr > 1e-6f ? std::clamp((n.x * rel.x + n.y * rel.y + n.z * rel.z) / rr, 0.0f, 1.0f) : 0.0f;
        n = {n.x - rel.x * back, n.y - rel.y * back, n.z - rel.z * back};
        const float dist = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        const bool touch = dist <= reach + 0.35f * b.upm;  // the hand reaches 0.2 m from the grip; the rest is help
        if (!flying) {
            // On the ball while the shooter still has it: the shot is knocked away as it leaves.
            if (touch) {
                if (b.earlyBlock == 0u) {
                    std::fprintf(stderr, "[wsr-vr] bsk hand on the shooter's ball after %u frames\n", b.shotFrames);
                }
                b.earlyBlock = 30u;
            }
            continue;
        }
        b.shotGap = std::min(b.shotGap, dist - reach);
        if ((!touch && b.earlyBlock == 0u) || b.blockWait > 0u) {
            continue;
        }
        n = dist > 1e-3f ? detail::Vec3{n.x / dist, n.y / dist, n.z / dist} : detail::Vec3{0.0f, 1.0f, 0.0f};
        const detail::Vec3 hv = vel[side];
        const float into = (v.x - hv.x) * n.x + (v.y - hv.y) * n.y + (v.z - hv.z) * n.z;
        const float k = into < 0.0f ? 1.6f * into : 0.0f;
        v = {v.x - k * n.x + 0.3f * hv.x, v.y - k * n.y + 0.3f * hv.y, v.z - k * n.z + 0.3f * hv.z};
        // Away from the ring, at 2.5 m/s or more, and not lobbed up again.
        float gx = b.goal.x - p.x, gz = b.goal.z - p.z;
        const float g = std::max(1e-3f, std::sqrt(gx * gx + gz * gz));
        gx /= g;
        gz /= g;
        const float least = 2.5f * b.upm / 240.0f, most = 9.0f * b.upm / 240.0f;
        const float to = v.x * gx + v.z * gz;
        if (to > -least) {
            v.x -= (to + least) * gx;
            v.z -= (to + least) * gz;
        }
        v.y = std::min(v.y, 1.5f * b.upm / 240.0f);
        const float speed = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        if (speed > most) {
            v = {v.x * most / speed, v.y * most / speed, v.z * most / speed};
        }
        BskWriteVec(phys + 0x34u, v);
        BskWriteVec(phys + 0x4Cu, {0.0f, 0.0f, 0.0f});  // the shot's curve (0x80500BC0), which runs for +0x5C steps
        Memory::WriteFloat32(phys + 0x5Cu, 0.0f);
        b.blockWait = 30u;
        std::fprintf(stderr, "[wsr-vr] bsk BLOCK %s hand %.1f m/s at (%.1f,%.1f,%.1f) dist=%.1f u, ball now (%.3f,%.3f,%.3f)\n",
                     side == 0 ? "left" : "right", std::sqrt(hv.x * hv.x + hv.y * hv.y + hv.z * hv.z) * 240.0f / b.upm,
                     p.x, p.y, p.z, dist, v.x, v.y, v.z);
        return true;
    }
    return false;
}

// Velocity of the throw (m/s, seat frame) from the tracked samples; false without enough of them.
//  - speed: the ball centre's fastest 3-sample stretch, wrist flick included, as before.
//  - direction: the hand's own path over the whole stroke around its fastest moment, plus a third of the ball's. The
//    ball sits 0.3 m from the wrist, so its velocity alone follows the wrist's twist at the end of the flick, and that
//    sent straight shots 20 to 30 degrees to the side.
bool BskThrowVelocity(BskRig& b, detail::Vec3& out) noexcept {
    const auto between = [&b](uint32_t i, uint32_t span, bool hand, detail::Vec3& v) {
        if (i + span >= b.histCount) {
            return false;
        }
        const float dt = static_cast<float>(b.hist[i].ns - b.hist[i + span].ns) * 1e-9f;
        if (dt < 0.005f || dt > 0.15f) {
            return false;
        }
        const detail::Vec3& p = hand ? b.hist[i].hand : b.hist[i].pos;
        const detail::Vec3& q = hand ? b.hist[i + span].hand : b.hist[i + span].pos;
        v = {(p.x - q.x) / dt, (p.y - q.y) / dt, (p.z - q.z) / dt};
        return true;
    };
    const auto dot = [](const detail::Vec3& a, const detail::Vec3& c) { return a.x * c.x + a.y * c.y + a.z * c.z; };
    detail::Vec3 ball{};
    float ballSq = 0.0f;
    for (uint32_t i = 0; i < 4u; ++i) {
        detail::Vec3 v{};
        if (!between(i, 3u, false, v)) {
            continue;
        }
        const float sq = dot(v, v);
        if (sq > ballSq) {
            ballSq = sq;
            ball = v;
        }
    }
    if (ballSq < 1e-6f) {
        return false;
    }
    detail::Vec3 seg[10]{};
    bool ok[10]{};
    uint32_t peak = 0u;
    float peakSq = 0.0f;
    for (uint32_t i = 0; i < 10u; ++i) {
        ok[i] = between(i, 2u, true, seg[i]);
        if (ok[i] && i < 6u && dot(seg[i], seg[i]) > peakSq) {
            peakSq = dot(seg[i], seg[i]);
            peak = i;
        }
    }
    detail::Vec3 dir{ball.x * 0.35f, ball.y * 0.35f, ball.z * 0.35f};
    if (peakSq > 0.0f) {
        detail::Vec3 sum{};
        const auto add = [&](uint32_t i) {
            const float along = ok[i] ? dot(seg[i], seg[peak]) : 0.0f;
            if (along < 0.4f * peakSq) {  // slower than that, or another way: not this stroke any more
                return false;
            }
            sum = {sum.x + seg[i].x, sum.y + seg[i].y, sum.z + seg[i].z};
            return true;
        };
        for (uint32_t i = peak; i < 10u && add(i); ++i) {
        }
        for (uint32_t i = peak; i > 0u && add(i - 1u); --i) {
        }
        const float n = std::sqrt(std::max(1e-9f, dot(sum, sum))), len = std::sqrt(peakSq);
        dir = {dir.x + sum.x / n * len, dir.y + sum.y / n * len, dir.z + sum.z / n * len};
    }
    const float n = std::sqrt(dot(dir, dir));
    if (n < 1e-3f) {
        dir = ball;
    }
    const float k = std::sqrt(ballSq) / (n < 1e-3f ? std::sqrt(ballSq) : n);
    out = {dir.x * k, dir.y * k, dir.z * k};
    b.rawThrow = ball;
    return true;
}

// The hand lets go of the gripped ball: a shot at the ring or a pass to the teammate it was thrown towards.
// Returns whether it was thrown.
bool BskRelease(BskRig& b, uint32_t offState, uint32_t off, detail::Vec3 vel) noexcept {
    // The ring is 35.7 u up, 4.8 m at the Mii scale: a 3-point shot needs about 17 m/s, a hand gives 5 to 6.
    constexpr float kGain = 3.0f, kDeg = 0.0174533f;
    const float handMps = std::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
    const float handFlat = std::sqrt(vel.x * vel.x + vel.z * vel.z);
    if (handMps < 1.2f) {
        std::fprintf(stderr, "[wsr-vr] bsk release too slow hand=%.2f m/s off=0x%X\n", handMps, offState);
        return false;
    }
    const float k = b.upm * kGain / 240.0f;
    vel = {vel.x * k, vel.y * k, vel.z * k};
    const float vh = std::sqrt(vel.x * vel.x + vel.z * vel.z);
    const float az = std::atan2(vel.x, vel.z);
    const float elev = std::atan2(vel.y, vh);
    const float goalErr = std::fabs(BskWrap(az - std::atan2(b.goal.x - b.ballPos.x, b.goal.z - b.ballPos.z)));
    uint32_t mate = 0u;
    float mateErr = 9.0f;
    if (!b.contest) {
        for (uint32_t i = 0; i < 2u; ++i) {
            const uint32_t m = BskPtr(off + 0x27Cu + i * 4u, 0x16Cu);
            if (m == 0u) {
                continue;
            }
            const detail::Vec3 c = BskChest(m, b.upm);
            const float e = std::fabs(BskWrap(az - std::atan2(c.x - b.ballPos.x, c.z - b.ballPos.z)));
            if (e < mateErr) {
                mateErr = e;
                mate = m;
            }
        }
    }
    const detail::Vec3 raw = BskSeatToWorld(b.yaw, b.rawThrow.x, b.rawThrow.y, b.rawThrow.z);
    const float rawErr = BskWrap(std::atan2(raw.x, raw.z) - std::atan2(b.goal.x - b.ballPos.x, b.goal.z - b.ballPos.z));
    const float rawElev = std::atan2(raw.y, std::sqrt(raw.x * raw.x + raw.z * raw.z));
    const bool inbound = offState == 0x68u;
    bool pass = false, shot = false;
    if (b.contest || b.raised) {
        shot = true;
    } else {
        // A pass is a throw at a teammate: towards them, not at the floor or the ceiling, and with some speed forward.
        const bool passOk = mate != 0u && mateErr < 35.0f * kDeg && elev > -45.0f * kDeg && elev < 55.0f * kDeg &&
                            handFlat > 1.0f;
        const bool shotOk = !inbound && goalErr < 60.0f * kDeg && elev > 5.0f * kDeg && handMps > 1.5f;
        if (passOk && shotOk) {
            shot = (elev > 35.0f * kDeg && goalErr < 25.0f * kDeg) || goalErr + 10.0f * kDeg < mateErr;
            pass = !shot;
        } else {
            pass = passOk;
            shot = shotOk;
        }
    }
    std::fprintf(stderr,
                 "[wsr-vr] bsk release %s hand=%.2f m/s ball-only az=%.0f elev=%.0f elev=%.0f goalErr=%.0f mateErr=%.0f "
                 "pos=(%.1f,%.1f,%.1f) goal=(%.1f,%.1f,%.1f) off=0x%X\n",
                 shot ? "SHOT" : (pass ? "PASS" : "none"), handMps, rawErr / kDeg, rawElev / kDeg, elev / kDeg, goalErr / kDeg, mateErr / kDeg,
                 b.ballPos.x, b.ballPos.y, b.ballPos.z, b.goal.x, b.goal.y, b.goal.z, offState);
    if (!shot && !pass) {
        return false;
    }
    b.sim = true;
    b.pendingFrames = 0u;
    b.simPos = b.ballPos;
    b.throwSpeed = std::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
    if (shot) {
        b.shotPending = true;
        const uint32_t ctl = BskPtr(b.player + 0x158u, 0xE0u);
        const float difficulty = ctl != 0u ? Memory::ReadFloat32(ctl + 0xB4u) + Memory::ReadFloat32(ctl + 0xB8u) : 0.3f;
        b.simVel = BskShotVelocity(b.simPos, vel, b.goal, b.guideFrames > 0u, b.curves, difficulty);
    } else {
        const uint32_t mateOff = BskPtr(mate + 0x150u, 0x2B4u);
        b.passIdx = mateOff != 0u ? static_cast<int32_t>(Memory::Read32(mateOff + 0x2A0u)) : -1;
        b.simVel = BskPassVelocity(b.simPos, BskChest(mate, b.upm), b.throwSpeed, b.upm);
        if (b.passIdx < 0) {
            b.sim = false;
        }
    }
    return b.sim;
}

// Lifting the gripped ball to eye height while facing the ring starts the game's own shot, as lifting the remote does:
// the opponents then have the whole aim to come up and guard. When the hand starts the throw, the CPU defender paired
// with the shooter (game +0x8C) is told to jump: the original's cue is the shooter's own jump (offence flag 2, read by
// 0x805408C4), and a VR shooter never jumps by button. A faked throw draws the jump too.
void BskRaise(BskRig& b, const DrivingSnapshot& d, bool held, bool carrying, uint32_t off) noexcept {
    b.raiseAsk -= b.raiseAsk > 0u ? 1u : 0u;
    b.cueWait -= b.cueWait > 0u ? 1u : 0u;
    if (b.contest || !b.handValid) {
        b.raiseFrames = 0u;
        return;
    }
    if (!b.raised) {
        bool up = held && carrying && d.head_tracked && b.ballPos.y > b.lastEyePos.y + (d.seat_from_head[7] - 0.10f) * b.upm;
        if (up) {
            const detail::Vec3 look = BskSeatToWorld(b.yaw, -d.seat_from_head[2], 0.0f, -d.seat_from_head[10]);
            const float gaze = std::atan2(look.x, look.z);
            const auto away = [&](const detail::Vec3& t) {
                return std::fabs(BskWrap(gaze - std::atan2(t.x - b.bodyPos.x, t.z - b.bodyPos.z)));
            };
            const float ring = away(b.goal);
            up = ring < 0.87f;  // 50 degrees
            for (uint32_t i = 0; up && i < 2u; ++i) {
                const uint32_t m = BskPtr(off + 0x27Cu + i * 4u, 0x16Cu);
                up = m == 0u || away(BskChest(m, b.upm)) + 0.09f > ring;  // looking at a teammate: an overhead pass
            }
        }
        b.raiseFrames = up ? b.raiseFrames + 1u : 0u;
        if (b.raiseFrames == 6u) {
            b.raiseAsk = 30u;
        }
        return;
    }
    detail::Vec3 v{};
    if (b.histCount >= 4u) {
        const float dt = static_cast<float>(b.hist[0].ns - b.hist[3].ns) * 1e-9f;
        if (dt > 0.005f && dt < 0.15f) {
            v = {(b.hist[0].pos.x - b.hist[3].pos.x) / dt, (b.hist[0].pos.y - b.hist[3].pos.y) / dt,
                 (b.hist[0].pos.z - b.hist[3].pos.z) / dt};
        }
    }
    const float speed = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    b.raiseSettled = b.raiseSettled || speed < 0.6f;
    const bool throwing = b.shotPending || (b.raiseSettled && speed > 1.6f && v.y > 0.3f) || (b.jumping && b.jumpTime < 0.25f);
    if (!throwing || b.cueWait > 0u) {
        return;
    }
    const uint32_t guard = BskPtr(b.game + 0x8Cu, 0x16Cu);
    const uint32_t ctl = guard != 0u ? BskPtr(guard + 0x158u, 0x190u) : 0u;
    if (ctl == 0u || Memory::Read32(ctl) != 0x806E34E8u) {  // a CPU controller
        return;
    }
    const uint32_t phase = Memory::Read32(ctl + 0x108u), step = Memory::Read32(ctl + 0x10Cu);
    const uint32_t cfg = BskPtr(Memory::Read32(ctl + 0x104u) + 8u, 0x80u);
    if (phase != 1u || step == 1u || cfg == 0u) {
        return;
    }
    // The game's own pause between two jumps: once it has jumped (+0x170), a CPU player waits for +0x178 (240 per
    // second, set at the jump from its settings +0x78: 2.0 s for the weakest down to 0.2 s for the best).
    const float rest = Memory::ReadFloat32(ctl + 0x178u);
    if (Memory::Read8(ctl + 0x170u) != 0u && rest > 0.0f) {
        return;
    }
    b.cueWait = 75u;  // a fake draws the jump, and the shot after it is free until the defender is down again
    // The defender's own reaction time is about 1 s, written for a shot that leaves after a jump. A thrown ball leaves
    // 0.1 to 0.4 s after the cue: a fifth to a half of that time, different for every shot, so a quick throw gets away
    // and a slow one can be blocked. (0.12 s at most, as before, blocked nearly every shot: run base_1798011740.)
    const float own = Memory::ReadFloat32(cfg + 0x1Cu);
    static uint32_t s_dice = 0x2545F491u;
    s_dice = s_dice * 1664525u + 1013904223u + static_cast<uint32_t>(g_policy.guest_frame_counter);
    const float dice = static_cast<float>(s_dice >> 16) / 65535.0f;
    const float wait = (std::isfinite(own) ? std::clamp(own, 0.6f, 1.4f) : 1.0f) * (0.2f + 0.3f * dice);
    Memory::WriteFloat32(ctl + 0x118u, wait * 240.0f);
    Memory::Write32(ctl + 0x10Cu, 1u);
    const detail::Vec3 g = BskChest(guard, b.upm);
    std::fprintf(stderr, "[wsr-vr] bsk defender cued hand=%.1f m/s wait=%.2f dist=%.1f u cfg=(%.2f %.2f %.2f %.2f) rest=%.2f f=%llu\n",
                 speed, wait, std::sqrt((g.x - b.bodyPos.x) * (g.x - b.bodyPos.x) + (g.z - b.bodyPos.z) * (g.z - b.bodyPos.z)),
                 own, Memory::ReadFloat32(cfg + 0x20u), Memory::ReadFloat32(cfg + 0x24u), Memory::ReadFloat32(cfg + 0x28u),
                 Memory::ReadFloat32(cfg + 0x78u), static_cast<unsigned long long>(g_policy.guest_frame_counter));
}

// Before the game's physics step (0x8050416C). Returns the player whose walk must be stopped, or 0.
uint32_t BskPreStep(uint32_t game) noexcept {
    const DrivingSnapshot d = OpenXRReadDriving();
    OpenXRWiiRemoteSample xr{};
    const bool hasXr = OpenXRReadWiiRemote(xr);
    const uint32_t info = BskPtr(kBskGameInfoPtr, 0x4Cu);
    const uint32_t court = BskPtr(game + 0x3Cu, 0xACu);
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& b = g_bsk;
    if (info == 0u || court == 0u) {
        return 0u;
    }
    b.contest = Memory::Read32(info + 0x14u) == 1u;
    b.game = game;
    if (!b.contest) {
        const bool card = BskState(game) == 0x168u;
        if (card != (b.vsCard != 0u)) {
            std::fprintf(stderr, "[wsr-vr] bsk versus card %s f=%llu\n", card ? "on (flat screen)" : "off",
                         static_cast<unsigned long long>(g_policy.guest_frame_counter));
        }
        b.vsCard = card ? 3u : 0u;
    } else {
        b.vsCard = 0u;
    }

    // Ring (0x804FE474: court goal +0x84[+0x78], its +0x50 object's matrix translation).
    const uint32_t goalIdx = Memory::Read32(court + 0x78u);
    const uint32_t goal = goalIdx < 2u ? BskPtr(court + 0x84u + goalIdx * 4u, 0x54u) : 0u;
    const uint32_t ring = goal != 0u ? BskPtr(goal + 0x50u, 0x64u) : 0u;
    if (ring != 0u) {
        b.goal = {Memory::ReadFloat32(ring + 0x40u), Memory::ReadFloat32(ring + 0x50u), Memory::ReadFloat32(ring + 0x60u)};
    }

    // Scale as in the other sports: the player's standing eyes are the Mii's eyes, 12 u above its feet.
    if (d.head_tracked && d.head_floor_valid) {
        const float originM = d.head_floor_height - d.seat_from_head[7];
        if (std::isfinite(originM) && originM > 0.3f && originM < 2.5f) {
            if (!b.hasPlayerEye) {
                b.hasPlayerEye = true;
                b.originM = originM;
                if (originM >= 1.20f && originM <= 2.05f) {
                    b.playerEyeM = originM;
                }
                std::fprintf(stderr, "[wsr-vr] bsk player eye %.2f m\n", b.playerEyeM);
            }
            b.originM = std::fabs(originM - b.originM) > 0.3f ? originM : b.originM + (originM - b.originM) * 0.2f;
        }
    }
    b.upm = 12.0f * b.avatarScale / b.playerEyeM;

    // Who the player is: the human-team player with the ball, else the main defender, else as before.
    const uint32_t count = std::min(Memory::Read32(game + 0x40u), 6u);
    uint32_t firstHuman = 0u, holder = 0u, defender = 0u, opponent = 0u;
    bool still = false, opponentHolds = false;
    detail::Vec3 opponentPos{};
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t p = BskPtr(game + 0x58u + i * 4u, 0x16Cu);
        if (p == 0u) {
            continue;
        }
        const bool human = BskIsHuman(p);
        const bool holds = BskHeldBall(p) != 0u;
        if (!human) {
            if (holds) {
                opponentHolds = true;
                opponent = p;
                opponentPos = BskChest(p, b.upm);
            }
            continue;
        }
        if (firstHuman == 0u) {
            firstHuman = p;
        }
        still = still || p == b.player;
        if (holds) {
            holder = p;
        }
        const uint32_t def = BskPtr(p + 0x154u, 0x208u);
        if (def != 0u && BskState(def) != 0x3Cu && Memory::Read8(def + 0x1E8u) != 0u) {
            defender = p;
        }
    }
    uint32_t want = holder != 0u ? holder : (still ? b.player : firstHuman);
    // Our pass is in the air: we are its receiver already.
    if (b.passTo != 0u) {
        ++b.passToFrames;
        if (b.contest || opponentHolds || b.passToFrames > 120u || (holder != 0u && b.passToFrames > 3u) ||
            !BskIsHuman(b.passTo)) {
            b.passTo = 0u;
        } else {
            want = b.passTo;
        }
    }
    if (b.oppPassTo != 0u && (++b.oppPassFrames > 120u || holder != 0u || (opponentHolds && b.oppPassFrames > 3u))) {
        b.oppPassTo = 0u;
    }
    if (b.contest || (BskState(game) == 0x194u && Memory::Read32(game + 0x110u) == 0u && holder == 0u &&
                      b.passTo == 0u && b.oppPassTo == 0u)) {
        want = firstHuman;  // also at the start of a possession: one cut to its first Mii, not two
    } else if (holder == 0u && b.passTo == 0u && (opponentHolds || b.oppPassTo != 0u)) {
        // Whom to guard: the opponent the ball flies to, else the one who has it. A new one means the nearest of our
        // team at once (the game's own rule, 0x8051EDA4 / 0x8051F620); while it stays the same one, the game's choice
        // must hold for 15 frames, so that two Miis at the same distance do not take turns.
        const uint32_t guard = b.oppPassTo != 0u ? b.oppPassTo : opponent;
        const bool fresh = guard != b.guardOf;
        uint32_t next = defender;
        if (fresh && b.oppPassTo != 0u) {
            next = 0u;
            const detail::Vec3 to = BskChest(guard, b.upm);
            float best = 1e12f;
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t p = BskPtr(game + 0x58u + i * 4u, 0x16Cu);
                const uint32_t def = p != 0u && BskIsHuman(p) ? BskPtr(p + 0x154u, 0x208u) : 0u;
                if (def == 0u || BskState(def) == 0x3Cu) {
                    continue;
                }
                const detail::Vec3 at = BskChest(p, b.upm);
                const float d2 = (at.x - to.x) * (at.x - to.x) + (at.z - to.z) * (at.z - to.z);
                if (d2 < best) {
                    best = d2;
                    next = p;
                }
            }
        }
        if (fresh && next != 0u) {
            b.guardOf = guard;
            b.defenderFrames = 0u;
            want = next;
        } else if (!fresh && b.oppPassTo == 0u && next != 0u && next != b.player) {
            b.defenderFrames = b.defenderFrames + 1u;
            if (b.defenderFrames > (BskState(game) == 0x1ECu ? 1u : 15u)) {  // at once when the shot begins
                want = next;
            }
        } else {
            b.defenderFrames = 0u;
        }
        if (b.oppPassTo != 0u) {
            opponentPos = BskChest(guard, b.upm);  // look at the one who gets it
            opponentHolds = true;
        }
    } else {
        b.defenderFrames = 0u;
        b.guardOf = holder != 0u ? 0u : b.guardOf;
    }
    if (want == 0u) {
        b.hasPlayer = false;
        return 0u;
    }
    const uint32_t body = BskPtr(want + 0x15Cu, 0x11Cu);
    const uint32_t off = BskPtr(want + 0x150u, 0x2B4u);
    const uint32_t def = BskPtr(want + 0x154u, 0x208u);
    const uint32_t fsm = BskPtr(want + 0x160u, 0x288u);
    if (body == 0u || off == 0u || def == 0u || fsm == 0u) {
        b.hasPlayer = false;
        return 0u;
    }
    const detail::Vec3 gamePos = BskReadVec(body + 0xCu);
    const bool switched = !b.hasPlayer || want != b.player;
    const float jx = gamePos.x - b.bodyPos.x, jz = gamePos.z - b.bodyPos.z;
    const bool teleported = !switched && jx * jx + jz * jz > 8.0f * 8.0f;
    b.player = want;
    b.hasPlayer = true;
    // Pickup, from the opening pass on (manager +0x194 and later): only the player moves their Mii. The game still walks
    // it in many states (receiving, after a shot, the shooter's jump, defence), which slid the view along (user
    // 2026-12-23: "There's still some involuntary movement"). Its waits are on timers and flags, not on arrival
    // (0x8050609C, 0x80505E60, 0x805059AC). A jump of over 8 u is a new place and is followed.
    b.pinned = !b.contest && !switched && !teleported && BskState(game) >= 0x194u && BskImmersive();
    if (!b.pinned) {
        b.bodyPos = gamePos;
    }
    if (!b.contest) {
        b.bodyPos.y = 0.0f;  // the view does not go up with the game's own jump
    }
    if (switched || teleported) {
        b.jumping = false;
        b.handPrevValid[0] = b.handPrevValid[1] = false;
    } else if (b.jumping) {
        b.bodyPos.y = 0.0f;  // ours, set again by BskJump
    }
    // What the view turns to: the ring with the ball, else the opponent who has it, else the ball itself.
    detail::Vec3 target = b.goal;
    if (!b.contest && holder != want && b.passTo != want) {
        const uint32_t loose = BskPtr(game + 0xF4u, 0x5Cu);
        const uint32_t lp = loose != 0u ? BskPtr(loose + 0xCu, 0x60u) : 0u;
        if (opponentHolds) {
            target = opponentPos;
        } else if (lp != 0u) {
            target = {Memory::ReadFloat32(lp + 0x10u), Memory::ReadFloat32(lp + 0x20u), Memory::ReadFloat32(lp + 0x30u)};
        }
        const float tx = target.x - gamePos.x, tz = target.z - gamePos.z;
        if (!std::isfinite(tx) || !std::isfinite(tz) || tx * tx + tz * tz < 4.0f) {
            target = b.goal;
        }
    }
    if (switched || teleported) {
        if (switched && b.sim) {
            b.sim = b.shotPending = b.dunk = false;
            b.passIdx = -1;
        }
        BskFace(b, d, target);
        std::fprintf(stderr, "[wsr-vr] bsk %s player=0x%08X pos=(%.1f,%.1f,%.1f) yaw=%.2f upm=%.2f contest=%d holds=%d facing=(%.1f,%.1f)\n",
                     switched ? "control" : "teleport", want, gamePos.x, gamePos.y, gamePos.z, b.yaw, b.upm,
                     b.contest ? 1 : 0, holder == want ? 1 : 0, target.x, target.z);
        b.gripWas = false;
        b.histCount = 0u;
        if (switched) {
            for (auto& h : b.handModels) {
                h = {};
            }
        }
    }

    const uint32_t offState = BskState(off), defState = BskState(def), mgrState = BskState(game);
    const bool active = BskImmersive();
    g_bskFirstPerson.store(active, std::memory_order_relaxed);
    if (!active) {
        g_bskHoldsBall.store(false, std::memory_order_relaxed);
        b.free = b.jumping = false;
        return 0u;
    }

    if (hasXr) {
        const bool recentre = xr.right_b;
        if (recentre && !b.recentreWas) {
            BskFace(b, d, target);
        }
        b.recentreWas = recentre;
        // Snap turn about the head.
        float turn = 0.0f;
        if (std::fabs(xr.right_stick[0]) > 0.65f && !b.turnLatched) {
            b.turnLatched = true;
            turn = xr.right_stick[0] > 0.0f ? -0.7853982f : 0.7853982f;
        } else if (std::fabs(xr.right_stick[0]) < 0.30f) {
            b.turnLatched = false;
        }
        if (turn != 0.0f) {
            const float hx = d.seat_from_head[3] * b.upm, hz = d.seat_from_head[11] * b.upm;
            const detail::Vec3 h0 = BskSeatToWorld(b.yaw, hx, 0.0f, hz);
            b.yaw = BskWrap(b.yaw + turn);
            const detail::Vec3 h1 = BskSeatToWorld(b.yaw, hx, 0.0f, hz);
            b.offX += h0.x - h1.x;
            b.offZ += h0.z - h1.z;
        }
    }

    // Free movement in normal play (Pickup manager state +0x1C0): the left stick walks the Mii.
    // Also while an opponent shoots (manager +0x1EC, defence +0x118 on the shooter, +0x144 the others, +0x170 a dunk),
    // and before the opening pass (manager +0x194, offence +0x68 with flag 0x80), there within 2.5 m of its spot.
    const bool opening = !b.contest && mgrState == 0x194u && offState == 0x68u && (Memory::Read32(off + 0x24Cu) & 0x80u) != 0u;
    const bool guarding = mgrState == 0x1ECu && offState == 0x3Cu &&
                          (defState == 0x118u || defState == 0x144u || defState == 0x170u);
    b.free = !b.contest && !b.sim && b.passTo != want &&  // the game brings the receiver to the ball
             (opening || guarding ||
              (mgrState == 0x1C0u && (offState == 0xC0u || offState == 0x94u || defState == 0x68u || defState == 0x94u)));
    if (opening && !b.inboundSet) {
        b.inboundPos = b.bodyPos;
    }
    b.inboundSet = opening;
    if (b.free && hasXr && !(b.jumping && b.leap)) {
        const float sx = std::fabs(xr.stick[0]) > 0.15f ? xr.stick[0] : 0.0f;
        const float sy = std::fabs(xr.stick[1]) > 0.15f ? xr.stick[1] : 0.0f;
        const float headYaw = b.yaw + (d.head_tracked ? std::atan2(d.seat_from_head[2], d.seat_from_head[10]) : 0.0f);
        const float step = 5.5f * b.upm / 60.0f;
        const detail::Vec3 mv = BskSeatToWorld(headYaw, sx * step, 0.0f, -sy * step);
        detail::Vec3 p{b.bodyPos.x + mv.x, b.bodyPos.y, b.bodyPos.z + mv.z};
        // Court area: the bounding box of the game's 8 player nodes (court +0x8C, position +4) plus 2 m.
        float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
        for (uint32_t i = 0; i < 8u; ++i) {
            const uint32_t n = BskPtr(court + 0x8Cu + i * 4u, 0x10u);
            if (n == 0u) {
                continue;
            }
            const detail::Vec3 q = BskReadVec(n + 4u);
            x0 = std::min(x0, q.x);
            x1 = std::max(x1, q.x);
            z0 = std::min(z0, q.z);
            z1 = std::max(z1, q.z);
        }
        if (x0 < x1 && z0 < z1) {
            const float m = 2.0f * b.upm;
            if (!b.boundsLogged) {
                b.boundsLogged = true;
                std::fprintf(stderr, "[wsr-vr] bsk court nodes x %.1f..%.1f z %.1f..%.1f\n", x0, x1, z0, z1);
            }
            // The limits never pull a player who is already outside back in.
            p.x = std::clamp(p.x, std::min(x0 - m, b.bodyPos.x), std::max(x1 + m, b.bodyPos.x));
            p.z = std::clamp(p.z, std::min(z0 - m, b.bodyPos.z), std::max(z1 + m, b.bodyPos.z));
        }
        if (opening) {
            const float ix = p.x - b.inboundPos.x, iz = p.z - b.inboundPos.z, most = 2.5f * b.upm;
            const float far2 = std::sqrt(ix * ix + iz * iz);
            if (far2 > most) {
                p.x = b.inboundPos.x + ix * most / far2;
                p.z = b.inboundPos.z + iz * most / far2;
            }
        }
        b.bodyPos = p;
        BskWriteVec(body + 0xCu, p);
    }
    detail::Vec3 shotBall{};
    bool shotNear = false;
    const uint32_t looseBall = guarding && !b.contest ? BskPtr(game + 0xF4u, 0x5Cu) : 0u;
    const uint32_t loosePhys = looseBall != 0u ? BskPtr(looseBall + 0xCu, 0x60u) : 0u;
    if (loosePhys != 0u && (Memory::Read32(looseBall + 0x44u) & 0x10u) == 0u) {
        shotBall = {Memory::ReadFloat32(loosePhys + 0x10u), Memory::ReadFloat32(loosePhys + 0x20u),
                    Memory::ReadFloat32(loosePhys + 0x30u)};
        if (opponentHolds) {
            shotBall.y = std::max(shotBall.y, b.playerEyeM * b.upm) + 0.45f * b.upm;  // the shooter jumps too
        } else {
            constexpr float kAhead = 36.0f;  // steps (0.15 s)
            const detail::Vec3 v = BskReadVec(loosePhys + 0x34u);
            shotBall = {shotBall.x + v.x * kAhead, shotBall.y + (v.y - 0.5f * kBskGravity * kAhead) * kAhead,
                        shotBall.z + v.z * kAhead};
        }
        const float sx = shotBall.x - b.bodyPos.x, sz = shotBall.z - b.bodyPos.z;
        shotNear = std::isfinite(shotBall.y) && sx * sx + sz * sz < 36.0f * b.upm * b.upm;
    }
    BskJump(b, d, hasXr && ((xr.hold & wii_remote::kButtonA) != 0u || xr.left_x),
            b.contest ? offState == 0x1C8u : (b.free || b.raised),
            !b.contest && !b.sim && holder == want && (b.raised || (mgrState == 0x1C0u && offState == 0xC0u)),
            shotNear ? &shotBall : nullptr);

    // The ball in the hand.
    const uint32_t ball = BskHeldBall(want);
    const bool ownsBall = ball != 0u;
    if (ownsBall) {
        b.ballRadius = std::clamp(Memory::ReadFloat32(ball + 0x48u), 0.5f, 5.0f);
    }
    g_bskHoldsBall.store(ownsBall, std::memory_order_relaxed);
    const detail::Vec3 eye{b.bodyPos.x + b.offX, b.bodyPos.y + b.originM * b.upm, b.bodyPos.z + b.offZ};
    b.lastEyePos = eye;
    b.hasRigPose = true;
    for (int side = 0; side < 2; ++side) {
        b.handTracked[side] = GolfHandWorld(d, side, eye, b.yaw, b.upm, b.handWorld[side]);
    }
    // Which hand has the ball. A squeeze takes it: any squeeze without a ball, and with one that is not gripped a
    // squeeze of the other hand at the ball (a change of hands). A ball that comes with both hands open goes to the
    // hand set in the game.
    const bool side0 = hasXr && (xr.left_grip || (xr.hold & wii_remote::kButtonZ) != 0u);
    const bool side1 = hasXr && (xr.right_grip || (xr.hold & wii_remote::kButtonB) != 0u);
    const bool sides[2] = {side0, side1};
    {
        const int set = BskGameHand(game, b.contest, firstHuman);
        const int usual = set >= 0 ? set : (b.gameHand >= 0 ? b.gameHand : 1);
        if (set >= 0 && set != b.gameHand) {
            std::fprintf(stderr, "[wsr-vr] bsk the game's hand for this player: %s\n", set == 0 ? "LEFT" : "right");
            b.gameHand = set;
            b.ballHand = set;
        }
        g_bskLeftHanded.store(usual == 0, std::memory_order_relaxed);
        int next = b.ballHand;
        const char* why = "";
        for (int side = 0; side < 2 && !b.sim; ++side) {
            if (!sides[side] || b.gripSide[side] || sides[1 - side] || side == b.ballHand || !b.handTracked[side]) {
                continue;
            }
            const Mtx34& h = b.handWorld[side];
            const float gx = h[3] - b.ballPos.x, gy = h[7] - b.ballPos.y, gz = h[11] - b.ballPos.z;
            float gap = std::sqrt(gx * gx + gy * gy + gz * gz);
            if (b.dribbleValid) {  // in a bounce the ball is away from the hand
                const float qx = h[3] - b.bodyPos.x - b.dribblePos.x, qy = h[7] - b.dribblePos.y,
                            qz = h[11] - b.bodyPos.z - b.dribblePos.z;
                gap = std::min(gap, std::sqrt(qx * qx + qy * qy + qz * qz));
            }
            // Not before play begins (menus, versus card), where a squeeze is no choice of hand.
            const bool playing = b.contest || mgrState >= 0x194u;
            if (ownsBall ? gap < b.ballRadius + 0.35f * b.upm : playing) {
                next = side;
                why = ownsBall ? "took the ball over" : "squeezed first";
            }
        }
        if (ownsBall && !b.ownedBall && !b.contest) {
            b.usualPending = true;
        }
        if (!ownsBall || sides[0] || sides[1]) {
            b.usualPending = false;
        }
        if (b.usualPending && b.handTracked[usual]) {  // at the first possession the hands are tracked a frame later
            b.usualPending = false;
            next = usual;
            why = "the game's hand";
        }
        if (next != b.ballHand && b.handTracked[next]) {
            b.ballHand = next;
            b.gripWas = false;
            b.histCount = 0u;
            b.handDown = 0.0f;
            b.guideFrames = 0u;
            if (b.handLogs < 60u) {
                ++b.handLogs;
                std::fprintf(stderr, "[wsr-vr] bsk ball hand now %s (%s) ball=%d f=%llu\n", next == 0 ? "LEFT" : "right", why,
                             ownsBall ? 1 : 0, static_cast<unsigned long long>(g_policy.guest_frame_counter));
            }
        }
        b.gripSide[0] = side0;
        b.gripSide[1] = side1;
        b.ownedBall = ownsBall;
    }
    const int handNo = b.ballHand;
    const bool gripHeld = sides[handNo];
    b.handValid = b.handTracked[handNo];
    if (b.handValid) {
        const Mtx34& hand = b.handWorld[handNo];
        // The ball rests against the palm (-X of the right hand, +X of the left) and the fingers (-Z), its surface at
        // the hand.
        const float kPalmDir = handNo == 1 ? 0.86f : -0.86f;
        constexpr float kFingerDir = 0.51f;
        const float reach = b.ballRadius + 0.3f, reachM = reach / b.upm;
        b.handBasis = hand;
        b.ballPos = {hand[3] - (hand[0] * kPalmDir + hand[2] * kFingerDir) * reach,
                     hand[7] - (hand[4] * kPalmDir + hand[6] * kFingerDir) * reach,
                     hand[11] - (hand[8] * kPalmDir + hand[10] * kFingerDir) * reach};
        // Hand speed in the seat frame (m/s), so walking and turning do not add to a throw.
        const auto& g = d.hands[handNo].seat_from_grip;
        const auto& a = d.hands[handNo].aim_valid ? d.hands[handNo].seat_from_aim : d.hands[handNo].seat_from_grip;
        const detail::Vec3 seat{g[3] - (a[0] * kPalmDir + a[2] * kFingerDir) * reachM,
                                g[7] - (a[4] * kPalmDir + a[6] * kFingerDir) * reachM,
                                g[11] - (a[8] * kPalmDir + a[10] * kFingerDir) * reachM};
        if (d.sample_ns != 0u && (b.histCount == 0u || d.sample_ns > b.hist[0].ns)) {
            for (uint32_t i = 11u; i > 0u; --i) {
                b.hist[i] = b.hist[i - 1u];
            }
            b.hist[0] = {seat, {g[3], g[7], g[11]}, d.sample_ns};
            b.histCount = std::min(b.histCount + 1u, 12u);
            if (b.histCount >= 3u) {
                const float dt = static_cast<float>(b.hist[0].ns - b.hist[2].ns) * 1e-9f;
                b.handDown = dt > 0.005f && dt < 0.15f ? (b.hist[2].hand.y - b.hist[0].hand.y) / dt : 0.0f;
            }
        }
    }
    // Guide hand: the other hand at the ball's surface, no button; it counts for 0.15 s after leaving it.
    if (b.handTracked[1 - handNo] && b.handValid && ownsBall && !b.sim) {
        const Mtx34& l = b.handWorld[1 - handNo];
        const float lx = l[3] - b.ballPos.x, ly = l[7] - b.ballPos.y, lz = l[11] - b.ballPos.z;
        const float touch = b.ballRadius + 0.75f;  // the palm within 10 cm of the ball's surface
        if (lx * lx + ly * ly + lz * lz < touch * touch) {
            b.guideFrames = 10u;
        }
    }
    b.guideFrames -= b.guideFrames > 0u ? 1u : 0u;
    const bool grip = gripHeld;
    const uint32_t offFlags = Memory::Read32(off + 0x24Cu);
    if (b.raised && (mgrState != 0x1ECu || !ownsBall)) {
        b.raised = false;
    }
    if (!b.contest && b.raiseAsk > 0u && mgrState == 0x1ECu && ownsBall) {
        b.raiseAsk = 0u;
        b.raised = true;
        b.raiseSettled = false;
        b.cueWait = 0u;
        std::fprintf(stderr, "[wsr-vr] bsk shot raised, aim starts f=%llu\n",
                     static_cast<unsigned long long>(g_policy.guest_frame_counter));
    }
    const bool canThrow = b.contest ? (offState == 0x1C8u && (offFlags & 0x20u) != 0u && Memory::Read32(off + 0x250u) >= 1u)
                                    : ((mgrState == 0x1C0u && offState == 0xC0u) || (b.raised && offState == 0x118u) ||
                                       (offState == 0x68u && (offFlags & 0x80u) != 0u));
    if (!b.contest && b.stateLogs < 300u) {
        const uint32_t key = (offState << 16) ^ (mgrState << 4) ^ (grip ? 1u : 0u) ^ (canThrow ? 2u : 0u) ^ (ownsBall ? 4u : 0u);
        if (key != b.loggedState) {
            b.loggedState = key;
            ++b.stateLogs;
            std::fprintf(stderr, "[wsr-vr] bsk pickup state game=0x%X step=%u off=0x%X flags=0x%X def=0x%X fsm=0x%X ball=%d grip=%d "
                         "can-throw=%d hand=%d samples=%u\n", mgrState, Memory::Read32(game + 0x110u), offState, offFlags,
                         defState, BskState(fsm), ownsBall ? 1 : 0, grip ? 1 : 0, canThrow ? 1 : 0, b.handValid ? 1 : 0,
                         b.histCount);
        }
    }
    // Dunk: at the ring in a leap, the ball over it, and the hand slams down or lets go.
    if (ownsBall && !b.sim && b.handValid && canThrow && b.jumping && b.leap && !b.lunge && b.jumpTime > 0.3f) {
        const float rx = b.ballPos.x - b.goal.x, rz = b.ballPos.z - b.goal.z, ry = b.ballPos.y - b.goal.y;
        if (std::sqrt(rx * rx + rz * rz) < 0.6f * b.upm && ry > -0.15f * b.upm && ((b.gripWas && !grip) || b.handDown > 0.9f)) {
            b.sim = b.shotPending = b.dunk = true;
            b.pendingFrames = 0u;
            b.simPos = b.ballPos;
            const float down = std::clamp(std::max(b.handDown, 0.0f) * 1.5f, 3.0f, 6.0f) * b.upm / 240.0f;
            b.simVel = {0.0f, -down, 0.0f};
            b.throwSpeed = down;
            b.jumpTime = std::max(b.jumpTime, b.leapRise + 0.2f);  // hangs 0.3 s longer, then drops
            std::fprintf(stderr, "[wsr-vr] bsk DUNK %s hand down %.1f m/s, ball %.2f m from the ring's centre, %.2f m over it\n",
                         grip ? "slam" : "let go", b.handDown, std::sqrt(rx * rx + rz * rz) / b.upm, ry / b.upm);
        }
    }
    if (ownsBall && !b.sim && b.gripWas && !grip && b.handValid && canThrow && b.histCount >= 4u) {
        detail::Vec3 v{};
        if (BskThrowVelocity(b, v)) {
            BskRelease(b, offState, off, BskSeatToWorld(b.yaw, v.x, v.y, v.z));
        }
    }
    BskRaise(b, d, grip && ownsBall && !b.sim, mgrState == 0x1C0u && offState == 0xC0u, off);
    if (ownsBall && !b.sim && b.gripWas && !grip && !canThrow) {
        std::fprintf(stderr, "[wsr-vr] bsk release not possible now off=0x%X step=%u flags=0x%X fsm=0x%X\n", offState,
                     Memory::Read32(off + 0x250u), offFlags, BskState(fsm));
    }
    b.gripWas = grip;
    b.gripNow = grip;

    if (b.sim) {
        if (!ownsBall || ++b.pendingFrames > 90u) {
            BskCancelRelease(b, ownsBall ? "timeout" : "ball gone");
        }
    }
    // Skip the wind-ups that the hand has already done. In the contest the game's raise of a new ball goes too.
    if (b.shotPending || (b.contest && ownsBall)) {
        const uint32_t aim = BskPtr(fsm + 0x264u, 0x18u);
        if (BskState(fsm) == 0xC0u && aim != 0u) {
            Memory::Write32(aim + 8u, 0x7Fu);  // aim-hold 0x80519C24: step 0 needs > 0x50, step 1 > 0x78
        }
        const uint32_t shot = BskPtr(fsm + 0x268u, 0x24u);
        if (BskState(fsm) == 0xECu && shot != 0u && Memory::Read32(shot + 4u) == 0u) {
            Memory::Write32(shot + 8u, 0x20u);  // shoot 0x8051B52C step 0 launches above 12 (contest 2)
        }
        if (!b.contest && mgrState == 0x1ECu && Memory::Read32(game + 0x110u) == 0u) {
            Memory::Write32(game + 0x10Cu, 0x7Fu);  // shoot state 0x805059AC step 0 wait
        }
    }
    if (b.passIdx >= 0 && BskState(fsm) == 0x170u) {
        const uint32_t pass = BskPtr(fsm + 0x278u, 0x40u);
        if (pass != 0u && Memory::Read32(pass + 0x34u) < 2u) {
            Memory::WriteFloat32(pass + 0x38u, 100.0f);  // pass 0x8052568C steps 0 and 1
        }
    }
    return b.pinned || b.free || b.raised || (b.jumping && !b.contest) ? body : 0u;
}

// After the physics step: our position for the Mii, and the ball in the hand, bouncing under it, or in flight.
// Returns the player whose hand just blocked a shot, or 0.
uint32_t BskPostStep() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& b = g_bsk;
    if (!b.hasPlayer) {
        return 0u;
    }
    const uint32_t body = BskPtr(b.player + 0x15Cu, 0x11Cu);
    if (body == 0u) {
        return 0u;
    }
    if (b.pinned || b.free || b.raised || (b.jumping && !b.contest)) {
        const float mx = Memory::ReadFloat32(body + 0xCu) - b.bodyPos.x, mz = Memory::ReadFloat32(body + 0x14u) - b.bodyPos.z;
        const float moved = std::sqrt(mx * mx + mz * mz);
        if (b.jumping || !(moved > 8.0f)) {  // further: placed somewhere new, BskPreStep follows
            Memory::WriteFloat32(body + 0xCu, b.bodyPos.x);
            Memory::WriteFloat32(body + 0x14u, b.bodyPos.z);
            // Its speed too (body +0x24): held in place it kept building up on defence (run base_1798010031: 3 to 8 u a
            // frame), until one step passed for a new place and moved the player.
            Memory::WriteFloat32(body + 0x24u, 0.0f);
            Memory::WriteFloat32(body + 0x2Cu, 0.0f);
            if (!b.jumping && std::isfinite(moved)) {
                b.slid += moved;
            }
        }
        if (b.slid > 3.0f && b.slidLogs < 60u) {
            ++b.slidLogs;
            const uint32_t o = BskPtr(b.player + 0x150u, 4u), e = BskPtr(b.player + 0x154u, 4u);
            std::fprintf(stderr, "[wsr-vr] bsk game's own walk held back, %.1f u: game=0x%X off=0x%X def=0x%X free=%d\n", b.slid,
                         BskState(b.game), o != 0u ? BskState(o) : 0u, e != 0u ? BskState(e) : 0u, b.free ? 1 : 0);
            b.slid = 0.0f;
        }
    }
    // The height is ours while the player is in control: the game's own jump, read from the remote's motion, stays out.
    if (!b.contest && (b.jumping || b.jumpWritten || b.free || b.raised)) {
        Memory::WriteFloat32(body + 0x10u, b.jumping ? b.bodyPos.y : 0.0f);
        Memory::WriteFloat32(body + 0x28u, 0.0f);  // its own fall speed
        b.jumpWritten = b.jumping;
    }
    if (!g_bskFirstPerson.load(std::memory_order_relaxed)) {
        return 0u;
    }
    if (BskBlock(b)) {
        return b.player;
    }
    if (const uint32_t tp = b.trackBall != 0u ? BskPtr(b.trackBall + 0xCu, 0x60u) : 0u; tp != 0u) {
        const detail::Vec3 q{Memory::ReadFloat32(tp + 0x10u), Memory::ReadFloat32(tp + 0x20u),
                             Memory::ReadFloat32(tp + 0x30u)};
        const bool passed = b.trackPos.y > b.goal.y && q.y <= b.goal.y;
        if (passed || ++b.trackFrames > 240u) {
            const float f = passed ? (b.trackPos.y - b.goal.y) / std::max(1e-3f, b.trackPos.y - q.y) : 1.0f;
            const float mx = b.trackPos.x + (q.x - b.trackPos.x) * f - b.goal.x;
            const float mz = b.trackPos.z + (q.z - b.trackPos.z) * f - b.goal.z;
            std::fprintf(stderr, "[wsr-vr] bsk shot %s after %u frames, %.2f u from the ring's centre (%.2f, %.2f)\n",
                         passed ? "at ring height" : "lost", b.trackFrames, std::sqrt(mx * mx + mz * mz), mx, mz);
            b.trackBall = 0u;
            b.madeBall = passed ? tp : 0u;
            b.madeFrames = 0u;
        }
        b.trackPos = q;
    }
    if (b.madeBall != 0u) {  // the ball drops 6 u below the ring close to its axis: it went in
        const detail::Vec3 q{Memory::ReadFloat32(b.madeBall + 0x10u), Memory::ReadFloat32(b.madeBall + 0x20u),
                             Memory::ReadFloat32(b.madeBall + 0x30u)};
        const bool below = q.y < b.goal.y - 6.0f;
        if (below || ++b.madeFrames > 180u) {
            const float off = std::sqrt((q.x - b.goal.x) * (q.x - b.goal.x) + (q.z - b.goal.z) * (q.z - b.goal.z));
            std::fprintf(stderr, "[wsr-vr] bsk shot result %s, %.1f u from the ring's axis below it, %u frames later\n",
                         below && off < 4.5f ? "IN" : "MISS", off, b.madeFrames);
            b.madeBall = 0u;
        }
    }
    const uint32_t ball = BskHeldBall(b.player);
    const uint32_t phys = ball != 0u ? BskPtr(ball + 0xCu, 0x60u) : 0u;
    if (phys == 0u) {
        b.dribbleValid = false;
        return 0u;
    }
    if (b.sim) {
        b.dribbleValid = false;
        if (b.dunk) {  // into the ring, where the game's launch takes over
            const detail::Vec3 t = BskDunkPoint(b);
            b.simPos = {b.simPos.x + (t.x - b.simPos.x) * 0.5f, b.simPos.y + (t.y - b.simPos.y) * 0.5f,
                        b.simPos.z + (t.z - b.simPos.z) * 0.5f};
        }
        for (int i = 0; i < 4 && !b.dunk; ++i) {
            b.simPos = {b.simPos.x + b.simVel.x, b.simPos.y + b.simVel.y, b.simPos.z + b.simVel.z};
            b.simVel.y -= kBskGravity;
        }
        BskWriteBallPos(phys, b.simPos);
        return 0u;
    }
    if (!b.handValid) {
        return 0u;
    }
    detail::Vec3 p = b.ballPos;
    bool held = true;
    if (!b.contest) {
        using Dribble = BskRig::Dribble;
        constexpr float kDt = 1.0f / 60.0f, kG = 9.81f;
        const float r = std::clamp(Memory::ReadFloat32(ball + 0x48u), 0.5f, 5.0f);
        const detail::Vec3 from{b.bodyPos.x, 0.0f, b.bodyPos.z};  // on the floor, also in a jump
        held = b.gripNow || b.raised;
        // Held: against the palm. Dribbling: straight under the hand, however the hand is turned.
        detail::Vec3 want{p.x - from.x, p.y - from.y, p.z - from.z};
        if (!held) {
            const Mtx34& h = b.handWorld[b.ballHand];
            want = {h[3] - from.x, h[7] - (r + 0.3f) - from.y, h[11] - from.z};
        }
        want.y = std::max(want.y, r);
        detail::Vec3& q = b.dribblePos;
        if (!b.dribbleValid) {
            q = want;
            b.dribble = Dribble::Hand;
            b.dribbleTime = b.pushPeak = 0.0f;
        }
        b.dribbleTime += kDt;
        b.pumpAge = std::fabs(b.handDown) > 0.5f ? 0.0f : b.pumpAge + kDt;
        if (held) {
            // Closes on the palm in a few frames, so a catch in the middle of a bounce does not jump.
            const float dx = want.x - q.x, dy = want.y - q.y, dz = want.z - q.z;
            const float gap = std::sqrt(dx * dx + dy * dy + dz * dz);
            const float f = gap > 0.12f * b.upm ? std::max(0.5f, 1.0f - 2.0f * b.upm / gap) : 1.0f;
            q = {q.x + dx * f, q.y + dy * f, q.z + dz * f};
            b.dribble = Dribble::Hand;
            b.dribbleTime = b.pushPeak = 0.0f;
        } else {
            // Sideways the ball follows the hand all the time, so it always comes back to it.
            const float side = 1.0f - std::exp(-kDt / (b.dribble == Dribble::Down ? 0.12f : 0.06f));
            q.x += (want.x - q.x) * side;
            q.z += (want.z - q.z) * side;
            const float height = want.y - r;  // hand's ball height above the floor
            const auto drop = [&](float mps) {
                if (b.dribbleLogs < 60u) {
                    ++b.dribbleLogs;
                    std::fprintf(stderr, "[wsr-vr] bsk dribble down %.2f m/s after %.2f s in %s, height %.2f m, hand %.2f m/s\n",
                                 mps, b.dribbleTime, b.dribble == Dribble::Hand ? "hand" : "flight", height / b.upm, b.handDown);
                }
                b.dribble = Dribble::Down;
                b.dribbleSpeed = mps;
                b.dribbleTime = b.pushPeak = 0.0f;
            };
            if (b.dribble == Dribble::Hand) {
                const float step = 0.08f * b.upm;  // 5 m/s
                q.y += std::clamp(want.y - q.y, -step, step);
                const bool pushing = b.handDown > 0.35f;
                if (pushing || b.pushPeak > 0.0f) {
                    // Stays on the hand while it pushes, and leaves at the push's fastest moment.
                    b.pushPeak = std::max(b.pushPeak, b.handDown);
                    if (b.handDown < 0.85f * b.pushPeak || b.pushPeak > 1.6f) {
                        drop(std::clamp(1.3f * b.pushPeak, 1.2f, 5.0f));
                    }
                } else if (height > 0.08f * b.upm && b.dribbleTime > (b.pumpAge < 0.7f ? 0.40f : 0.06f)) {
                    drop(1.2f);  // a still hand: it bounces by itself
                }
            } else if (b.dribble == Dribble::Down) {
                q.y -= (b.dribbleSpeed * kDt + 0.5f * kG * kDt * kDt) * b.upm;
                b.dribbleSpeed += kG * kDt;
                if (q.y <= r) {
                    q.y = r;
                    b.dribble = Dribble::Up;
                    b.dribbleUp = 0.0f;
                }
            } else {
                // Rises to wherever the hand is by now, slowing as it gets there.
                const float time = std::clamp(0.9f * std::sqrt(2.0f * std::max(0.0f, height) / b.upm / kG), 0.10f, 0.45f);
                b.dribbleUp = std::min(1.0f, b.dribbleUp + kDt / time);
                const float left = 1.0f - b.dribbleUp;
                q.y = r + std::max(0.0f, height) * (1.0f - left * left);
                if (b.dribbleUp >= 1.0f) {
                    b.dribble = Dribble::Hand;
                    b.dribbleTime = b.pushPeak = 0.0f;
                }
            }
        }
        p = {from.x + q.x, from.y + q.y, from.z + q.z};
        b.dribbleValid = true;
    }
    if (held) {  // a dribbled ball keeps its own turn
        for (uint32_t row = 0; row < 3u; ++row) {
            for (uint32_t col = 0; col < 3u; ++col) {
                Memory::WriteFloat32(phys + 4u + row * 16u + col * 4u, b.handBasis[row * 4u + col]);
            }
        }
    }
    BskWriteBallPos(phys, p);
    return 0u;
}

bool BskIsOurs(uint32_t player) noexcept {
    return WsrVRCurrentSceneId() == 8 && g_bskFirstPerson.load(std::memory_order_relaxed) && g_bsk.hasPlayer &&
           g_bsk.player == player;
}
}  // namespace

bool WsrVRBskFirstPersonActive() noexcept {
    return g_wsrSceneId.load(std::memory_order_acquire) == 8 && g_bskFirstPerson.load(std::memory_order_relaxed);
}
bool WsrVRBskHoldsBall() noexcept {
    return WsrVRBskFirstPersonActive() && g_bskHoldsBall.load(std::memory_order_relaxed);
}
}  // namespace mkw::vr

// Pickup, start of a possession, 0x804FDFB8(player r3, spot r4, r5 = 1: the ball carrier), called at 0x80520768 after
// 0x804FE5DC has put the carrier at the centre (0x807D1C58): it starts a walk to the spot (court +0x6C), which drags
// the player's view along for a second (user 2026-12-22: "The player does get moved at the start"). In VR the carrier
// is put on the spot at once: body position +0xC/+0x14 and last position +0x54/+0x5C, then the game's own stop
// 0x8050A17C and look target (flag 0x10, +0xE8) off. The game leaves this state after 60 frames, not on arrival.
extern "C" void WsrBskStartWalk_804fdfb8(CpuContext* ctx) {
    const uint32_t player = ctx->gpr[3], spot = ctx->gpr[4], carrier = ctx->gpr[5];
    const bool ours = carrier == 1u && mkw::vr::WsrVRCurrentSceneId() == 8 && mkw::vr::MkwVRPolicySessionActive() &&
                      mkw::vr::BskIsHuman(player) && Memory::Contains(spot, 12u);
    const mkw::vr::detail::Vec3 to = ours ? mkw::vr::BskReadVec(spot) : mkw::vr::detail::Vec3{};
    MKW_GUEST_FUNC(804FDFB8)(ctx);
    const uint32_t body = ours ? mkw::vr::BskPtr(player + 0x15Cu, 0x11Cu) : 0u;
    if (body == 0u || !std::isfinite(to.x) || !std::isfinite(to.z) || std::fabs(to.x) > 200.0f || std::fabs(to.z) > 200.0f) {
        return;
    }
    const float y = Memory::ReadFloat32(body + 0x10u);
    mkw::vr::BskWriteVec(body + 0xCu, {to.x, y, to.z});
    mkw::vr::BskWriteVec(body + 0x54u, {to.x, y, to.z});
    GuestInterruptCallbackContext stop;
    stop.get()->gpr[3] = body;
    MKW_GUEST_FUNC(8050A17C)(stop.get());
    Memory::Write32(body + 0x6Cu, Memory::Read32(body + 0x6Cu) & ~0x10u);
    std::fprintf(stderr, "[wsr-vr] bsk start walk skipped, player at (%.1f,%.1f)\n", to.x, to.z);
}
REGISTER_NATIVE_FUNCTION_AS(0x804FDFB8, WsrBskStartWalk_804fdfb8, "WsrBskStartWalk_804fdfb8");

// Reads the original's shot curves out of the player's controller with the game's own evaluator 0x80356390
// (r3 = curve, f1 = x). Guest code runs here, so the policy lock is only held around the copies.
static void WsrBskSampleCurves() {
    using namespace mkw::vr;
    uint32_t ctl = 0u;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (g_bsk.curves.sampled || !g_bsk.hasPlayer || !BskIsHuman(g_bsk.player)) {
            return;
        }
        ctl = BskPtr(g_bsk.player + 0x158u, 0xE0u);
    }
    if (ctl == 0u) {
        return;
    }
    BskCurves c;
    const std::pair<uint32_t, std::array<float, 65>*> list[] = {{0xCCu, &c.gentle}, {0xD4u, &c.steep}, {0xD8u, &c.power}};
    bool good = true;
    for (const auto& [offset, out] : list) {
        const uint32_t curve = BskPtr(ctl + offset, 0xCu);
        if (curve == 0u || Memory::Read32(curve) != 0x806CDEC8u) {
            good = false;
            break;
        }
        for (size_t i = 0; i < 65u; ++i) {
            GuestInterruptCallbackContext call;
            call.get()->gpr[3] = curve;
            call.get()->fpr[1].d = static_cast<double>(i) / 64.0;
            MKW_GUEST_FUNC(80356390)(call.get());
            (*out)[i] = static_cast<float>(call.get()->fpr[1].d);
            good = good && std::isfinite((*out)[i]) && (*out)[i] > -0.5f && (*out)[i] < 2.0f;
        }
    }
    if (!good) {
        c = BskCurves{};
    }
    c.sampled = true;
    std::fprintf(stderr, "[wsr-vr] bsk shot curves %s", good ? "read" : "NOT read, using straight lines");
    for (const auto& [offset, out] : list) {
        std::fprintf(stderr, " | +0x%X", offset);
        for (size_t i = 0; i < 65u; i += 8u) {
            std::fprintf(stderr, " %.3f", (*out)[i]);
        }
    }
    std::fprintf(stderr, "\n");
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    g_bsk.curves = c;
}

// The game's per-frame physics step (r3 = game object): players, controllers and balls all move inside it.
extern "C" void WsrBskPhysics_8050416c(CpuContext* ctx) {
    const uint32_t game = ctx->gpr[3];
    if (mkw::vr::WsrVRCurrentSceneId() != 8 || !mkw::vr::MkwVRPolicySessionActive()) {
        MKW_GUEST_FUNC(8050416C)(ctx);
        return;
    }
    WsrBskSampleCurves();
    const uint32_t body = mkw::vr::BskPreStep(game);
    if (body != 0u) {
        GuestInterruptCallbackContext call;
        call.get()->gpr[3] = body;
        MKW_GUEST_FUNC(8050A17C)(call.get());  // stop the game's own walk
    }
    MKW_GUEST_FUNC(8050416C)(ctx);
    const uint32_t blocker = mkw::vr::BskPostStep();
    const uint32_t voice = blocker != 0u ? mkw::vr::BskPtr(blocker + 0x40u) : 0u;
    if (voice != 0u) {  // the slap of the game's own steal (0x80530304)
        GuestInterruptCallbackContext call;
        call.get()->gpr[3] = voice;
        call.get()->gpr[4] = 0x356u;
        MKW_GUEST_FUNC(802B75FC)(call.get());
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8050416C, WsrBskPhysics_8050416c, "WsrBskPhysics_8050416c");

// Pickup Game HUD (r3; its state at +0xF8). After a shot it waits in state 0x1F for the replay (+0x218 / +0x244) before
// it stops the aim timer, clears the shot display and goes back to state 0, where the next possession resets the shot
// clock (0x805355BC, 20 s) and the next shot the aim timer (0x80534B80, 5 s). With the replays skipped it stayed there:
// the shot clock kept its old value and the aim timer ran out, which also ended dunks. The end of the possession
// (+0x2C8) now moves it on as the replay did.
extern "C" void WsrBskHud_8053f1c0(CpuContext* ctx) {
    const uint32_t hud = ctx->gpr[3];
    if (mkw::vr::WsrVRCurrentSceneId() == 8 && mkw::vr::MkwVRPolicySessionActive() && Memory::Contains(hud, 0x100u)) {
        const uint32_t mgr = mkw::vr::BskPtr(0x806F60C8u, 0x350u);  // r13-0x26F8
        const uint32_t state = Memory::Read32(hud + 0xF8u);
        if (mgr != 0u && (state == 0x1Eu || state == 0x1Fu) && mkw::vr::BskState(mgr) == 0x2C8u) {
            Memory::Write32(hud + 0xF8u, 0x28u);
            static std::atomic<uint32_t> s_logs{0};
            if (s_logs.fetch_add(1u) < 24u) {
                std::fprintf(stderr, "[wsr-vr] bsk HUD moved on after the shot (was 0x%X), shot clock resets next\n", state);
            }
        }
    }
    MKW_GUEST_FUNC(8053F1C0)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8053F1C0, WsrBskHud_8053f1c0, "WsrBskHud_8053f1c0");

// Shows the "Replay" caption (HUD widget +0xA4). The HUD asks for it on its way back to state 0 after a shot; there is no
// replay in VR, so there is no caption either.
extern "C" void WsrBskReplayCaption_80534070(CpuContext* ctx) {
    if (mkw::vr::WsrVRCurrentSceneId() == 8 && mkw::vr::MkwVRPolicySessionActive()) {
        static std::atomic<uint32_t> s_logs{0};
        if (s_logs.fetch_add(1u) < 24u) {
            std::fprintf(stderr, "[wsr-vr] bsk replay caption skipped (VR)\n");
        }
        return;
    }
    MKW_GUEST_FUNC(80534070)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80534070, WsrBskReplayCaption_80534070, "WsrBskReplayCaption_80534070");

// Ball against a Mii's body spheres (r3 = the Mii's collision part, its player at +0xB4; r4 = ball). Four radii at
// 0x806E1020 (1.6, 1.3, 2.2, 1.8 u; the last sits between the raised hands). For our own thrown shot they are smaller,
// so the ball has to really meet the defender, and our own hidden Mii is left out.
extern "C" void WsrBskBodyHit_8050fbd4(CpuContext* ctx) {
    constexpr uint32_t kRadii = 0x806E1020u;
    constexpr float kScale = 0.55f;
    const uint32_t part = ctx->gpr[3], ball = ctx->gpr[4];
    bool ourShot = false, ourMii = false;
    uint32_t frames = 0u;
    if (mkw::vr::WsrVRBskFirstPersonActive()) {
        std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
        const auto& b = mkw::vr::g_bsk;
        ourShot = !b.contest && b.trackBall != 0u && b.trackBall == ball;
        ourMii = ourShot && mkw::vr::BskIsOurs(Memory::Read32(part + 0xB4u));
        frames = b.trackFrames;
    }
    if (!ourShot) {
        MKW_GUEST_FUNC(8050FBD4)(ctx);
        return;
    }
    if (ourMii) {
        ctx->gpr[3] = 0u;
        return;
    }
    uint32_t saved[4];
    for (uint32_t i = 0; i < 4u; ++i) {
        saved[i] = Memory::Read32(kRadii + i * 4u);
        Memory::WriteFloat32(kRadii + i * 4u, Memory::ReadFloat32(kRadii + i * 4u) * kScale);
    }
    MKW_GUEST_FUNC(8050FBD4)(ctx);
    for (uint32_t i = 0; i < 4u; ++i) {
        Memory::Write32(kRadii + i * 4u, saved[i]);
    }
    if (ctx->gpr[3] != 0u) {
        const uint32_t phys = mkw::vr::BskPtr(ball + 0xCu, 0x60u);
        const uint32_t body = mkw::vr::BskPtr(Memory::Read32(part + 0xB4u) + 0x15Cu, 0x11Cu);
        std::fprintf(stderr, "[wsr-vr] bsk shot BLOCKED by a defender %u frames after launch, ball at (%.1f,%.1f,%.1f), "
                     "defender (%.1f,%.1f,%.1f)\n", frames,
                     phys != 0u ? Memory::ReadFloat32(phys + 0x10u) : 0.0f, phys != 0u ? Memory::ReadFloat32(phys + 0x20u) : 0.0f,
                     phys != 0u ? Memory::ReadFloat32(phys + 0x30u) : 0.0f, body != 0u ? Memory::ReadFloat32(body + 0xCu) : 0.0f,
                     body != 0u ? Memory::ReadFloat32(body + 0x10u) : 0.0f, body != 0u ? Memory::ReadFloat32(body + 0x14u) : 0.0f);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8050FBD4, WsrBskBodyHit_8050fbd4, "WsrBskBodyHit_8050fbd4");

// Human controller, ball carrier (r3 = controller): A / D-pad choose the pass, B starts the shot. The thrown ball
// chooses both here.
extern "C" void WsrBskCarrierInput_8050b4d4(CpuContext* ctx) {
    const uint32_t ctl = ctx->gpr[3];
    MKW_GUEST_FUNC(8050B4D4)(ctx);
    if (!mkw::vr::WsrVRBskFirstPersonActive()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
    const auto& b = mkw::vr::g_bsk;
    const bool ours = b.hasPlayer && Memory::Read32(b.player + 0x158u) == ctl;
    Memory::Write32(ctl + 0xA0u, ours && b.passIdx >= 0 ? static_cast<uint32_t>(b.passIdx) : 0xFFFFFFFFu);
    Memory::Write8(ctl + 0x8Cu, ours && (b.shotPending || b.raiseAsk > 0u) ? 1u : 0u);
}
REGISTER_NATIVE_FUNCTION_AS(0x8050B4D4, WsrBskCarrierInput_8050b4d4, "WsrBskCarrierInput_8050b4d4");

// 3-Point Contest rack pick-up (r3 = pick-up action, r4 = next ball). The game waits for B (controller +0x88) with
// the remote pointed down (action +0x64 above 0.6), then lifts the ball for a second. Here a squeeze with the hand at
// the ball opens that gate, and the lift is over at once: the ball is already in the hand.
extern "C" void WsrBskRackPickup_80532c58(CpuContext* ctx) {
    const uint32_t action = ctx->gpr[3], ball = ctx->gpr[4];
    if (mkw::vr::WsrVRBskFirstPersonActive()) {
        std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
        auto& b = mkw::vr::g_bsk;
        const uint32_t player = Memory::Read32(action + 0x20u);
        const uint32_t ctl = Memory::Read32(player + 0x158u);
        const uint32_t phys = mkw::vr::BskPtr(ball + 0xCu, 0x60u);
        if (mkw::vr::BskIsOurs(player) && phys != 0u) {
            const uint32_t step = Memory::Read32(action + 4u);
            if (step == 0u) {
                const mkw::vr::detail::Vec3 p{Memory::ReadFloat32(phys + 0x10u), Memory::ReadFloat32(phys + 0x20u),
                                              Memory::ReadFloat32(phys + 0x30u)};
                const float radius = std::clamp(Memory::ReadFloat32(ball + 0x48u), 0.5f, 5.0f);
                const auto gap = [&p](float x, float y, float z) {
                    return std::sqrt((x - p.x) * (x - p.x) + (y - p.y) * (y - p.y) + (z - p.z) * (z - p.z));
                };
                const auto& h = b.handWorld[b.ballHand];
                const float d = std::min(gap(h[3], h[7], h[11]), gap(b.ballPos.x, b.ballPos.y, b.ballPos.z));
                // A ball further from the body than an arm (6 u, 0.8 m) may be taken from that much further.
                const float bx = p.x - b.bodyPos.x, bz = p.z - b.bodyPos.z;
                const float extra = std::max(0.0f, std::sqrt(bx * bx + bz * bz) - 6.0f);
                const bool grab = b.handValid && b.gripNow && d < radius + 1.5f + extra;
                Memory::Write8(ctl + 0x88u, grab ? 1u : 0u);
                Memory::WriteFloat32(action + 0x64u, grab ? 1.0f : 0.0f);
                if (b.pickPhase != 1u || grab) {
                    std::fprintf(stderr, "[wsr-vr] bsk rack ball %s ball=(%.1f,%.1f,%.1f) r=%.1f body=(%.1f,%.1f,%.1f) "
                                 "hand=(%.1f,%.1f,%.1f) dist=%.1f extra=%.1f\n",
                                 grab ? "GRABBED" : "waiting", p.x, p.y, p.z, radius, b.bodyPos.x, b.bodyPos.y,
                                 b.bodyPos.z, h[3], h[7], h[11], d, extra);
                }
                b.pickPhase = 1u;
            } else {
                b.pickPhase = 2u;
                Memory::WriteFloat32(action + 0x18u, 60.0f);  // 0x805322BC waits for 20, then lifts until 60
            }
        }
    }
    MKW_GUEST_FUNC(80532C58)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80532C58, WsrBskRackPickup_80532c58, "WsrBskRackPickup_80532c58");

// Shoot trigger (r3 = offence): fires only when the hand has thrown the ball.
extern "C" void WsrBskShootTrigger_8052c260(CpuContext* ctx) {
    const uint32_t off = ctx->gpr[3];
    if (mkw::vr::WsrVRBskFirstPersonActive()) {
        std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
        if (mkw::vr::BskIsOurs(Memory::Read32(off + 0x278u))) {
            const uint32_t ctl = Memory::Read32(off + 0x284u);
            const bool fire = mkw::vr::g_bsk.shotPending;
            Memory::Write8(ctl + 0x89u, 0u);
            Memory::Write8(ctl + 0x8Bu, fire ? 1u : 0u);
            if (fire) {
                Memory::Write32(off + 0x24Cu, Memory::Read32(off + 0x24Cu) | 0x40u);
            }
        }
    }
    MKW_GUEST_FUNC(8052C260)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8052C260, WsrBskShootTrigger_8052c260, "WsrBskShootTrigger_8052c260");

// Dunk / lay-up node of a shot (r3 = offence, -1 = plain shot): always a plain shot for a thrown ball.
extern "C" void WsrBskDunkNode_8052def4(CpuContext* ctx) {
    const uint32_t off = ctx->gpr[3];
    MKW_GUEST_FUNC(8052DEF4)(ctx);
    if (mkw::vr::WsrVRBskFirstPersonActive()) {
        std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
        if (mkw::vr::BskIsOurs(Memory::Read32(off + 0x278u))) {
            ctx->gpr[3] = 0xFFFFFFFFu;
        }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8052DEF4, WsrBskDunkNode_8052def4, "WsrBskDunkNode_8052def4");

// Shot launch (r3 = shoot action, r5/r6/r7 = out velocity, spin, curve): our throw's velocity from its own position.
extern "C" void WsrBskShotLaunch_8051b304(CpuContext* ctx) {
    const uint32_t action = ctx->gpr[3], outVel = ctx->gpr[5], outAccel = ctx->gpr[7];
    MKW_GUEST_FUNC(8051B304)(ctx);
    if (!mkw::vr::WsrVRBskFirstPersonActive()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
    auto& b = mkw::vr::g_bsk;
    const uint32_t player = Memory::Read32(action + 0xCu);
    if (!mkw::vr::BskIsOurs(player) || !b.shotPending) {
        return;
    }
    const uint32_t ball = mkw::vr::BskHeldBall(player);
    const uint32_t phys = ball != 0u ? mkw::vr::BskPtr(ball + 0xCu, 0x60u) : 0u;
    if (b.dunk) {
        b.simPos = mkw::vr::BskDunkPoint(b);
        b.dunk = false;
    }
    if (phys != 0u) {
        mkw::vr::BskWriteBallPos(phys, b.simPos);
    }
    std::fprintf(stderr, "[wsr-vr] bsk shot launch after %u frames pos=(%.1f,%.1f,%.1f) vel=(%.3f,%.3f,%.3f) game=(%.3f,%.3f,%.3f)\n",
                 b.pendingFrames, b.simPos.x, b.simPos.y, b.simPos.z, b.simVel.x, b.simVel.y, b.simVel.z,
                 Memory::ReadFloat32(outVel), Memory::ReadFloat32(outVel + 4u), Memory::ReadFloat32(outVel + 8u));
    mkw::vr::BskWriteVec(outVel, b.simVel);
    mkw::vr::BskWriteVec(outAccel, {0.0f, 0.0f, 0.0f});
    b.trackBall = ball;
    b.madeBall = 0u;
    b.trackFrames = 0u;
    b.trackPos = b.simPos;
    Memory::WriteFloat32(action + 0x20u, 100.0f);  // under 10 = the game's "perfect wrist" shot
    b.shotPending = false;
    b.sim = false;
}
REGISTER_NATIVE_FUNCTION_AS(0x8051B304, WsrBskShotLaunch_8051b304, "WsrBskShotLaunch_8051b304");

// Pass launch (r3 = pass action, r4 = ball, r5 = target position): from the thrown ball's position to the teammate.
extern "C" void WsrBskPassLaunch_80525244(CpuContext* ctx) {
    const uint32_t action = ctx->gpr[3], ball = ctx->gpr[4], target = ctx->gpr[5];
    MKW_GUEST_FUNC(80525244)(ctx);
    if (!mkw::vr::WsrVRBskFirstPersonActive()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mkw::vr::g_policy_mutex);
    auto& b = mkw::vr::g_bsk;
    // The action's +4 is the passer, +8 the receiver (0x8052568C: +8's body position is the r5 target).
    const uint32_t passer = Memory::Read32(action + 4u), receiver = mkw::vr::BskPtr(action + 8u, 0x16Cu);
    if (!b.contest && receiver != 0u) {
        if (mkw::vr::BskIsHuman(receiver)) {
            b.passTo = receiver;
            b.passToFrames = 0u;
        } else {
            b.oppPassTo = receiver;
            b.oppPassFrames = 0u;
        }
    }
    if (!mkw::vr::BskIsOurs(passer) || b.passIdx < 0) {
        return;
    }
    const uint32_t phys = mkw::vr::BskPtr(ball + 0xCu, 0x60u);
    if (phys != 0u) {
        mkw::vr::detail::Vec3 to = mkw::vr::BskReadVec(target);
        to.y += 1.1f * b.upm;
        const auto v = mkw::vr::BskPassVelocity(b.simPos, to, b.throwSpeed, b.upm);
        mkw::vr::BskWriteBallPos(phys, b.simPos);
        mkw::vr::BskWriteVec(phys + 0x34u, v);
        std::fprintf(stderr, "[wsr-vr] bsk pass launch idx=%d after %u frames to=(%.1f,%.1f,%.1f) vel=(%.3f,%.3f,%.3f)\n",
                     b.passIdx, b.pendingFrames, to.x, to.y, to.z, v.x, v.y, v.z);
    }
    b.passIdx = -1;
    b.sim = false;
}
REGISTER_NATIVE_FUNCTION_AS(0x80525244, WsrBskPassLaunch_80525244, "WsrBskPassLaunch_80525244");

// 3-Point Contest play (r3 = contest manager): step 3 is the walk to the next rack. Teleport there instead with the
// game's own placement 0x80523130(manager, shooter), and end the walk so the step finishes on its next call.
extern "C" void WsrBskContestPlay_80521bd4(CpuContext* ctx) {
    const uint32_t mgr = ctx->gpr[3];
    const uint32_t before = Memory::Read32(mgr + 0x110u);
    MKW_GUEST_FUNC(80521BD4)(ctx);
    if (!mkw::vr::WsrVRBskFirstPersonActive() || before == 3u || Memory::Read32(mgr + 0x110u) != 3u) {
        return;
    }
    const uint32_t shooter = mkw::vr::BskPtr(mgr + 0x88u, 0x16Cu);
    const uint32_t body = shooter != 0u ? mkw::vr::BskPtr(shooter + 0x15Cu, 0x11Cu) : 0u;
    if (body == 0u) {
        return;
    }
    GuestInterruptCallbackContext place;
    place.get()->gpr[3] = mgr;
    place.get()->gpr[4] = shooter;
    MKW_GUEST_FUNC(80523130)(place.get());
    GuestInterruptCallbackContext stop;
    stop.get()->gpr[3] = body;
    MKW_GUEST_FUNC(8050A17C)(stop.get());
    std::fprintf(stderr, "[wsr-vr] bsk contest teleport to rack %u\n", Memory::Read32(mgr + 0x274u));
}
REGISTER_NATIVE_FUNCTION_AS(0x80521BD4, WsrBskContestPlay_80521bd4, "WsrBskContestPlay_80521bd4");

// No tutorial boxes in VR Basketball (user 2026-12-22: "a message that pops up on the flat view that also freezes the
// game"). They dim the picture, stop the game (0x8053ECE4(hints, 1) and the manager's vtable +0x50 with 1) and wait for
// a button, and the headset does not show them.
// 3-Point Contest, 0x8053E634(hints r3, close r4): two state words, +0x108 (0 waits to show "grab a ball", 1 shows it,
// 10..12 the box after the first grab, which stops the game, 0x14/0x15 and 0x32/0x33 reminders) and +0x10C (0 waits
// for rack 2, 1..2 the "high arc" box, which stops the game). 0x64 is the game's own "finished" value of both. Only
// states with nothing on screen are ended here; an open plain hint is closed with the function's own r4 = 1.
extern "C" void WsrBskContestHints_8053e634(CpuContext* ctx) {
    const uint32_t hints = ctx->gpr[3];
    if (mkw::vr::WsrVRCurrentSceneId() == 8 && mkw::vr::MkwVRPolicySessionActive() && Memory::Contains(hints, 0x11Cu)) {
        const uint32_t a = Memory::Read32(hints + 0x108u);
        if (a == 0u || a == 0x14u || a == 0x32u) {
            Memory::Write32(hints + 0x108u, 0x64u);
            std::fprintf(stderr, "[wsr-vr] bsk contest hints off (VR), state was %u\n", a);
        } else if (a == 1u || a == 0x15u || a == 0x33u) {
            ctx->gpr[4] = 1u;
        }
        if (Memory::Read32(hints + 0x10Cu) == 0u) {
            Memory::Write32(hints + 0x10Cu, 0x64u);
        }
    }
    MKW_GUEST_FUNC(8053E634)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8053E634, WsrBskContestHints_8053e634, "WsrBskContestHints_8053e634");

// Pickup Game, 0x8053E160(hints r3): runs five first-time boxes ("How to Play Offense" ...) while the byte +9 is set
// (0x8053E1DC sets it when the player has no finished game); their state words are +0xC..+0x1C, 0 = not shown yet,
// 10 = done, 1 and 2 = on screen. The byte is cleared while none is on screen.
extern "C" void WsrBskPickupHints_8053e160(CpuContext* ctx) {
    const uint32_t hints = ctx->gpr[3];
    if (mkw::vr::WsrVRCurrentSceneId() == 8 && mkw::vr::MkwVRPolicySessionActive() && Memory::Contains(hints, 0x20u) &&
        Memory::Read8(hints + 9u) != 0u) {
        bool open = false;
        for (uint32_t i = 0; i < 5u; ++i) {
            const uint32_t st = Memory::Read32(hints + 0xCu + i * 4u);
            open = open || st == 1u || st == 2u;
        }
        if (!open) {
            Memory::Write8(hints + 9u, 0u);
            std::fprintf(stderr, "[wsr-vr] bsk pickup hints off (VR)\n");
        }
    }
    MKW_GUEST_FUNC(8053E160)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8053E160, WsrBskPickupHints_8053e160, "WsrBskPickupHints_8053e160");

// Pickup Game: no pass button pictures in VR, the pass is thrown.
// 0x8051F1F8(team r3), once per frame for a human team on offence: places WS2_bsk_button_icon_A / _plus / _B (team
// +0x154 / +0x158 / +0x15C) over the teammates while the team's byte +0x138 is set, and hides A and + when it is not.
extern "C" void WsrBskPassIcons_8051f1f8(CpuContext* ctx) {
    const uint32_t team = ctx->gpr[3];
    if (mkw::vr::WsrVRCurrentSceneId() != 8 || !mkw::vr::MkwVRPolicySessionActive() || !Memory::Contains(team, 0x16Cu)) {
        MKW_GUEST_FUNC(8051F1F8)(ctx);
        return;
    }
    const uint8_t shown = Memory::Read8(team + 0x138u);
    Memory::Write8(team + 0x138u, 0u);
    // Also WS2_bsk_indicator_icon_1P / _2P (team +0x160 / +0x164), the remote's four player lights over the Mii who
    // makes the opening pass: shown while the offence (player +0x150) of the first player in the team's list +0x118 is
    // in its state +0x68. For the call only, that state reads as +0x94, and the function hides both icons itself.
    const uint32_t entry = mkw::vr::BskPtr(team + 0x118u, 4u);
    const uint32_t first = entry != 0u ? mkw::vr::BskPtr(entry, 0x16Cu) : 0u;
    const uint32_t offence = first != 0u ? mkw::vr::BskPtr(first + 0x150u, 0x2B4u) : 0u;
    const bool lights = offence != 0u && Memory::Read32(offence) == offence + 0x68u;
    if (lights) {
        Memory::Write32(offence, offence + 0x94u);
    }
    MKW_GUEST_FUNC(8051F1F8)(ctx);
    if (lights) {
        Memory::Write32(offence, offence + 0x68u);
    }
    Memory::Write8(team + 0x138u, shown);
}
REGISTER_NATIVE_FUNCTION_AS(0x8051F1F8, WsrBskPassIcons_8051f1f8, "WsrBskPassIcons_8051f1f8");

// 0x8053607C(HUD r3) opens the layout 65408_bsk_startAdvice ("Press A or + to pass.") ten seconds into the opening pass.
extern "C" void WsrBskPassAdvice_8053607c(CpuContext* ctx) {
    if (!mkw::vr::WsrVRBskFirstPersonActive()) {
        MKW_GUEST_FUNC(8053607C)(ctx);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8053607C, WsrBskPassAdvice_8053607c, "WsrBskPassAdvice_8053607c");

// No replays in VR Basketball (user, 2026-12-23: "Disable replays on basketball."). Pickup Game manager states are
// switched by 0x803574B4(mgr, mgr + state), which stores the wanted state at +4 and clears +8. The shot state's update
// 0x805059AC (PTMF 0x806E0EB8) ends in the replay +0x218, the two-angle dunk replay +0x244 or straight in the end of
// possession +0x2C8, where both replays also end (0x805057C4, 0x80505708). In VR a wanted replay becomes +0x2C8.
extern "C" void WsrBskShotState_805059ac(CpuContext* ctx) {
    const uint32_t mgr = ctx->gpr[3];
    MKW_GUEST_FUNC(805059AC)(ctx);
    if (mkw::vr::WsrVRCurrentSceneId() != 8 || !mkw::vr::MkwVRPolicySessionActive() ||
        !Memory::Contains(mgr, 0x350u)) {
        return;
    }
    const uint32_t want = Memory::Read32(mgr + 4u);
    if (want == mgr + 0x218u || want == mgr + 0x244u) {
        Memory::Write32(mgr + 4u, mgr + 0x2C8u);
        static std::atomic<uint32_t> s_logs{0};
        if (s_logs.fetch_add(1u) < 24u) {
            std::fprintf(stderr, "[wsr-vr] bsk replay skipped (VR) state=+0x%X\n", want - mgr);
        }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x805059AC, WsrBskShotState_805059ac, "WsrBskShotState_805059ac");

// The last shot's replay at the end of the game: state +0x2F4 (0x80505024, step 1) asks 0x80506D54 (its only caller)
// whether to play it; 0 takes the game's own way on without it (0x80505100: step 0x14).
extern "C" void WsrBskFinalReplay_80506d54(CpuContext* ctx) {
    MKW_GUEST_FUNC(80506D54)(ctx);
    if (ctx->gpr[3] != 0u && mkw::vr::WsrVRCurrentSceneId() == 8 && mkw::vr::MkwVRPolicySessionActive()) {
        std::fprintf(stderr, "[wsr-vr] bsk final replay skipped (VR)\n");
        ctx->gpr[3] = 0u;
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x80506D54, WsrBskFinalReplay_80506d54, "WsrBskFinalReplay_80506d54");
