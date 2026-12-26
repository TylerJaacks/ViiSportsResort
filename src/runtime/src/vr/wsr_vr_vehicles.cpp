// SPDX-License-Identifier: GPL-3.0-or-later
//
// The vehicle sports in first person: Power Cruising (scene 5, JskScene), Canoeing (10, CanScene), the planes of Air
// Sports (13, PlnScene) and Cycling (16, BicScene). One rig sits in the seat of the player's vehicle; the controllers
// become the handlebar, the paddle, the paper plane and the pedals. Addresses: NOTES.md "Vehicle sports".

#include "vr/mkw_vr_policy.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/openxr_driving.h"
#include "vr/openxr_wii_remote.h"
#include "vr/wsr_vr_scene.h"
#include "wsr_vr_policy_internal.h"
#include "wsr_vr_vehicles.h"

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

VehRig g_veh{};
std::atomic<bool> g_vehFirstPerson{false};

namespace {
using detail::Vec3;

constexpr float kTwoPi = 6.2831853f;

// Where the rider sits, in the vehicle's axes (units; a Mii's eyes are 12 u over its feet).
struct Seat {
    float eyeUp, eyeAhead;
    float hipRight, hipUp, hipAhead;
    float heightEase;   // a frame
    float headingEase, headingMax;
    bool level;         // the seat stays upright when the vehicle leans
};

constexpr Seat SeatOf(int32_t scene) noexcept {
    switch (scene) {
    case kSceneJetSki: return {6.3f, -5.5f, -0.2f, 1.1f, -7.8f, 0.35f, 0.25f, 0.06f, true};
    case kSceneCanoe: return {7.0f, 0.0f, 0.0f, 1.9f, 0.0f, 0.35f, 0.25f, 0.06f, true};
    case kScenePlane: return {5.0f, -8.5f, 0.0f, -5.8f, -8.7f, 1.0f, 0.25f, 0.06f, false};
    default: return {9.2f, 0.9f, 1.3f, 6.5f, -2.0f, 0.5f, 0.25f, 0.06f, true};
    }
}

struct Pose {
    Vec3 pos{}, x{}, y{}, z{};
};

std::atomic<uint32_t> g_vehElement{0u};  // the player element of the scenes 5 and 13
uint32_t g_planeModel = 0u;              // the own plane's ScnMdl (guest thread only)
std::array<uint32_t, 2> g_bikeWheels{};  // the matrices of the own bike's front and rear wheel (guest thread only)
uint32_t g_ownRider = 0u;                // the own rider's ScnMdl (guest thread only)
uint32_t g_ownPaddle = 0u;               // the own paddle's ScnMdl (guest thread only)

uint32_t Ptr(uint32_t a, uint32_t size, uint32_t vtable = 0u) noexcept {
    const uint32_t p = Memory::Contains(a, 4u) ? Memory::Read32(a) : 0u;
    return p != 0u && Memory::Contains(p, size) && (vtable == 0u || Memory::Read32(p) == vtable) ? p : 0u;
}

Vec3 ReadVec(uint32_t a, uint32_t stride = 4u) noexcept {
    return {Memory::ReadFloat32(a), Memory::ReadFloat32(a + stride), Memory::ReadFloat32(a + 2u * stride)};
}

bool Finite(const Vec3& v) noexcept {
    return detail::IsFiniteFloat(&v.x) && detail::IsFiniteFloat(&v.y) && detail::IsFiniteFloat(&v.z);
}

float Length(const Vec3& v) noexcept { return std::sqrt(detail::Dot(v, v)); }

bool ReadVehicle(int32_t scene, Pose& p) noexcept {
    if (scene == kSceneJetSki || scene == kScenePlane) {
        const uint32_t element = g_vehElement.load(std::memory_order_relaxed);
        if (element == 0u || !Memory::Contains(element, 0x60u)) {
            return false;
        }
        const uint32_t body = scene == kSceneJetSki ? Ptr(element + 0x3Cu, 0x370u, 0x806E5CDCu) : Ptr(element + 0x48u, 0x90u, 0x806D76E8u);
        if (body == 0u) {
            return false;
        }
        p.x = ReadVec(body + 0x58u, 16u);
        p.y = ReadVec(body + 0x5Cu, 16u);
        p.z = ReadVec(body + 0x60u, 16u);
        p.pos = ReadVec(body + 0x64u, 16u);
        if (scene == kScenePlane) {
            // The drawn plane rides 4 to 12 u over the body, so the seat is in the model.
            const uint32_t world = g_planeModel != 0u && Memory::Contains(g_planeModel, 0xF0u) ? Ptr(g_planeModel + 0xECu, 48u) : 0u;
            const Vec3 at = world != 0u ? ReadVec(world + 12u, 16u) : Vec3{};
            if (world == 0u || !Finite(at) || Length({at.x - p.pos.x, at.y - p.pos.y, at.z - p.pos.z}) > 25.0f) {
                g_planeModel = 0u;
                return false;
            }
            p = {at, ReadVec(world, 16u), ReadVec(world + 4u, 16u), ReadVec(world + 8u, 16u)};
        }
    } else if (scene == kSceneCanoe) {
        const uint32_t game = Ptr(0x806F5F38u, 0x28u, 0x806DC590u);
        const uint32_t player = game != 0u ? Ptr(game + 0x10u, 0x2F8u) : 0u;
        const uint32_t canoe = player != 0u ? Ptr(player + 0x2F4u, 0x34u, 0x806DC42Cu) : 0u;
        const uint32_t body = canoe != 0u ? Ptr(canoe + 0x30u, 0x38u, 0x806CDFE0u) : 0u;
        if (body == 0u) {
            return false;
        }
        p.x = ReadVec(body + 8u);
        p.y = ReadVec(body + 0x14u);
        p.z = ReadVec(body + 0x20u);
        p.pos = ReadVec(body + 0x2Cu);
    } else {
        const uint32_t game = Ptr(0x806F5A60u, 0x24u, 0x806D1800u);
        const uint32_t player = game != 0u ? Ptr(game + 0x20u, 0x100u, 0x806D25C8u) : 0u;
        const uint32_t body = player != 0u ? Ptr(player + 0xF8u, 0x98u, 0x806D26E8u) : 0u;
        if (body == 0u) {
            return false;
        }
        // +0x74 only holds the direction at the start, and +0x50 is a frame old: the wheels show where the bike is.
        const Vec3 at = ReadVec(body + 0x50u);
        if (!Memory::Contains(g_bikeWheels[0], 48u) || !Memory::Contains(g_bikeWheels[1], 48u)) {
            return false;
        }
        const Vec3 f = ReadVec(g_bikeWheels[0] + 12u, 16u), b = ReadVec(g_bikeWheels[1] + 12u, 16u);
        p.pos = {(f.x + b.x) * 0.5f, (f.y + b.y) * 0.5f, (f.z + b.z) * 0.5f};
        const float dx = f.x - b.x, dz = f.z - b.z, base = std::hypot(dx, dz);
        if (!Finite(p.pos) || !(base > 5.0f && base < 16.0f) || Length({at.x - p.pos.x, at.y - p.pos.y, at.z - p.pos.z}) > 20.0f) {
            g_bikeWheels = {};
            return false;
        }
        // The view looks along the way it goes (the same but in a skid): the matrix +0x4C of the part +0x18.
        const uint32_t way = Ptr(body + 0x18u, 0x7Cu, 0x806CE7C8u);
        const Vec3 along = way != 0u ? ReadVec(way + 0x54u, 16u) : Vec3{};
        const float flat = std::hypot(along.x, along.z);
        p.y = {0.0f, 1.0f, 0.0f};
        p.z = Finite(along) && flat > 0.3f ? Vec3{along.x / flat, 0.0f, along.z / flat} : Vec3{dx / base, 0.0f, dz / base};
        p.x = {p.z.z, 0.0f, -p.z.x};
    }
    return Finite(p.pos) && Finite(p.x) && Finite(p.y) && Finite(p.z) && std::fabs(Length(p.y) - 1.0f) < 0.2f &&
           std::fabs(Length(p.z) - 1.0f) < 0.2f;
}

// Where a point lies in the vehicle's axes: right, up, ahead.
Vec3 InVehicleLocked(const Vec3& p) noexcept {
    const Vec3 d{p.x - g_veh.pos.x, p.y - g_veh.pos.y, p.z - g_veh.pos.z};
    return {detail::Dot(d, g_veh.right), detail::Dot(d, g_veh.up), detail::Dot(d, g_veh.ahead)};
}

// Once a guest frame, before the first model of it is drawn: the vehicle still stands where the frame shows it.
void SampleLocked(int32_t scene, const DrivingSnapshot& driving, const OpenXRWiiRemoteSample& xr, bool hasXr) noexcept {
    auto& v = g_veh;
    Pose p{};
    if (!ReadVehicle(scene, p)) {
        v.hasRigPose = false;
        return;
    }
    const Seat seat = SeatOf(scene);
    if (driving.head_tracked && driving.head_floor_valid && !v.hasPlayerEye) {
        const float eyeM = driving.head_floor_height - driving.seat_from_head[7];
        if (std::isfinite(eyeM) && eyeM > 0.3f && eyeM < 3.5f) {
            v.hasPlayerEye = true;
            v.playerEyeM = eyeM >= 1.20f && eyeM <= 2.05f ? eyeM : v.playerEyeM;
        }
    }
    v.upm = 12.0f / v.playerEyeM;
    const Vec3 step{p.pos.x - v.pos.x, p.pos.y - v.pos.y, p.pos.z - v.pos.z};
    const bool placed = !v.hasRigPose || Length(step) > 40.0f;
    if (v.hasRigPose && v.logs < 120u && g_policy.guest_frame_counter % 240u == 0u) {
        ++v.logs;
        std::fprintf(stderr, "[wsr-vr] veh scene=%d pos=(%.1f,%.1f,%.1f) step=(%.2f right,%.2f up,%.2f ahead) up.y=%.2f yaw=%.2f away=%d\n",
                     scene, p.pos.x, p.pos.y, p.pos.z, detail::Dot(step, v.right), detail::Dot(step, v.up),
                     detail::Dot(step, v.ahead), p.y.y, v.yaw, v.away);
    }
    v.pos = p.pos;
    v.up = p.y;
    v.ahead = p.z;
    v.right = {-p.x.x, -p.x.y, -p.x.z};
    if (placed) {
        v.away = false;
        v.awayFrames = 0u;
    }

    // Off the vehicle (the parachute jump of the planes): the eyes go with the Mii.
    const bool riderSeen = g_policy.guest_frame_counter - v.hipFrame <= 2u && v.hipFrame != 0u;
    const Vec3 in = InVehicleLocked(v.hip);
    v.awayFrames = scene == kScenePlane && riderSeen && Length({in.x - seat.hipRight, in.y - seat.hipUp, in.z - seat.hipAhead}) > 9.0f ? v.awayFrames + 1u : 0u;
    v.away = v.awayFrames > 5u;

    float heading = v.heading;
    if (std::hypot(v.ahead.x, v.ahead.z) > 0.35f && !v.away) {  // (not while a plane points straight up or down)
        heading = std::atan2(-v.ahead.x, -v.ahead.z);
    }
    const float turnBy = std::remainder(heading - v.heading, kTwoPi);
    v.heading = placed ? heading
                       : std::remainder(v.heading + std::clamp(turnBy * seat.headingEase, -seat.headingMax, seat.headingMax), kTwoPi);
    if (hasXr) {
        const bool turn = std::fabs(xr.right_stick[0]) > 0.7f;
        if (turn && !v.turnHeld) {
            v.turn = std::remainder(v.turn + (xr.right_stick[0] > 0.0f ? -0.5236f : 0.5236f), kTwoPi);
        }
        v.turnHeld = turn || (v.turnHeld && std::fabs(xr.right_stick[0]) > 0.4f);
        if (xr.right_b && !v.recenterHeld) {
            v.turn = 0.0f;
        }
        v.recenterHeld = xr.right_b;
    }
    v.yaw = std::remainder(v.heading + v.turn, kTwoPi);

    v.bodyY = placed ? p.pos.y : v.bodyY + (p.pos.y - v.bodyY) * seat.heightEase;
    // At speed the game's rider stands up (hip 1.1 to 4.4 u over the jet ski, further out when leaning): the eyes rise too.
    if (scene == kSceneJetSki && riderSeen) {
        const float risen = std::clamp(std::hypot(in.x, in.y) - seat.hipUp, 0.0f, 3.5f);
        v.risen = placed ? risen : v.risen + std::clamp((risen - v.risen) * 0.08f, -0.08f, 0.08f);
    }
    const float eyeUp = seat.eyeUp + v.risen;
    const Vec3 up = seat.level ? Vec3{0.0f, 1.0f, 0.0f} : v.up;
    const Vec3 ahead = seat.level ? Vec3{-std::sin(heading), 0.0f, -std::cos(heading)} : v.ahead;
    v.lastEyePos = v.away ? Vec3{v.hip.x, v.hip.y + 5.0f, v.hip.z}
                          : Vec3{p.pos.x + up.x * eyeUp + ahead.x * seat.eyeAhead + v.right.x * v.sideways,
                                 v.bodyY + up.y * eyeUp + ahead.y * seat.eyeAhead + v.right.y * v.sideways,
                                 p.pos.z + up.z * eyeUp + ahead.z * seat.eyeAhead + v.right.z * v.sideways};
    if (!v.hasRigPose && v.logs < 120u) {
        ++v.logs;
        std::fprintf(stderr, "[wsr-vr] veh scene=%d seated eye=(%.1f,%.1f,%.1f) yaw=%.2f upm=%.2f\n", scene, v.lastEyePos.x,
                     v.lastEyePos.y, v.lastEyePos.z, v.yaw, v.upm);
    }
    v.hasRigPose = true;
}

// The matrix of each bone of a model (as in wsr_vr_wakeboarding.cpp): f(name, address).
template <typename F>
void ForBones(uint32_t scnMdlAddr, F&& f) noexcept {
    const uint32_t resMdl = Memory::Read32(scnMdlAddr + 0xE8u), world = Memory::Read32(scnMdlAddr + 0xECu);
    if (Memory::Read32(resMdl + 0x14u) == 0u) {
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

// The own rider keeps only the legs.
void PoseRiderLocked(int32_t scene, uint32_t scnMdlAddr) noexcept {
    std::array<uint32_t, 64> trunk{};
    uint32_t count = 0u, hip = 0u, head = 0u;
    const uint32_t world = Memory::Read32(scnMdlAddr + 0xECu);
    uint64_t owned = 0u;  // matrices of bones; the others are blends of a wrist and a thumb (NodeMix)
    ForBones(scnMdlAddr, [&](const char* name, uint32_t mtx) {
        owned |= (mtx - world) / 48u < 64u ? 1ull << ((mtx - world) / 48u) : 0u;
        hip = std::strcmp(name, scene == kSceneCanoe ? "skl_root" : "hip") == 0 ? mtx : hip;
        head = std::strcmp(name, "head") == 0 ? mtx : head;
        if (std::strncmp(name, "leg_", 4) != 0 && std::strncmp(name, "ankle_", 6) != 0 && count < trunk.size()) {
            trunk[count++] = mtx;
        }
    });
    const Vec3 at = hip != 0u ? ReadVec(hip + 12u, 16u) : Vec3{};
    if (hip == 0u || !Finite(at)) {
        return;
    }
    const Seat seat = SeatOf(scene);
    const Vec3 in = InVehicleLocked(at);
    const float miss = Length({in.x - seat.hipRight, in.y - seat.hipUp, in.z - seat.hipAhead});
    if (scnMdlAddr != g_ownRider) {
        // (a Mii in the water below is the canoe rider's mirror image, not another rider)
        if (miss > 4.0f || (scene == kSceneCanoe && in.y < 0.0f)) {
            return;
        }
        g_ownRider = scnMdlAddr;
        const Vec3 h = head != 0u ? InVehicleLocked(ReadVec(head + 12u, 16u)) : Vec3{};
        std::fprintf(stderr, "[wsr-vr] veh own rider %08X hip=(%.2f,%.2f,%.2f) head=(%.2f,%.2f,%.2f) in the vehicle\n", scnMdlAddr,
                     in.x, in.y, in.z, h.x, h.y, h.z);
    } else if (miss > 12.0f && scene != kScenePlane) {
        g_ownRider = 0u;
        return;
    }
    g_veh.hip = at;
    g_veh.sideways = scene == kSceneBike ? g_veh.sideways + (in.x - g_veh.sideways) * 0.05f : 0.0f;
    g_veh.hipFrame = g_policy.guest_frame_counter;
    const uint32_t views = std::min(Memory::Read32(Memory::Read32(scnMdlAddr + 0xE8u) + 0x68u), 64u);  // ResMdlInfo numViewMtx
    for (uint32_t i = 0; i < views && count < trunk.size(); ++i) {
        if ((owned >> i & 1u) == 0u && Memory::Contains(world + i * 48u, 48u)) {
            trunk[count++] = world + i * 48u;
        }
    }
    const float p[3]{at.x, at.y, at.z};
    for (uint32_t n = 0; n < count; ++n) {
        for (uint32_t i = 0; i < 12u; ++i) {
            Memory::WriteFloat32(trunk[n] + i * 4u, i % 4u == 3u ? p[i / 4u] : 0.0f);
        }
    }
}

// The plane model nearest to the player's plane body is the player's.
void NotePlaneModel(uint32_t scnMdlAddr) noexcept {
    const uint32_t element = g_vehElement.load(std::memory_order_relaxed);
    const uint32_t body = element != 0u ? Ptr(element + 0x48u, 0x90u, 0x806D76E8u) : 0u;
    const uint32_t world = Ptr(scnMdlAddr + 0xECu, 48u);
    if (g_planeModel != 0u || body == 0u || world == 0u) {
        return;
    }
    const Vec3 a = ReadVec(body + 0x64u, 16u), b = ReadVec(world + 12u, 16u);
    if (Finite(a) && Finite(b) && Length({a.x - b.x, a.y - b.y, a.z - b.z}) < 16.0f) {
        g_planeModel = scnMdlAddr;
    }
}

void NoteBikeModel(uint32_t scnMdlAddr) noexcept {
    const uint32_t game = Ptr(0x806F5A60u, 0x24u, 0x806D1800u);
    const uint32_t player = game != 0u ? Ptr(game + 0x20u, 0x100u, 0x806D25C8u) : 0u;
    const uint32_t body = player != 0u ? Ptr(player + 0xF8u, 0x98u, 0x806D26E8u) : 0u;
    if (g_bikeWheels[0] != 0u || body == 0u) {
        return;
    }
    std::array<uint32_t, 2> wheels{};
    ForBones(scnMdlAddr, [&](const char* name, uint32_t mtx) {
        if (std::strcmp(name, "tire_f") == 0) wheels[0] = mtx;
        if (std::strcmp(name, "tire_r") == 0) wheels[1] = mtx;
    });
    if (wheels[0] == 0u || wheels[1] == 0u) {
        return;
    }
    const Vec3 a = ReadVec(body + 0x50u), f = ReadVec(wheels[0] + 12u, 16u), b = ReadVec(wheels[1] + 12u, 16u);
    if (Length({(f.x + b.x) * 0.5f - a.x, (f.y + b.y) * 0.5f - a.y, (f.z + b.z) * 0.5f - a.z}) < 8.0f) {
        g_bikeWheels = wheels;
    }
}

Vec3 GripPos(const DrivingHand& h) noexcept { return {h.seat_from_grip[3], h.seat_from_grip[7], h.seat_from_grip[11]}; }

// How far the right end of the bar between the hands is raised (sine), and how far it is turned to the left.
bool BarTilt(const DrivingSnapshot& d, float& raised) noexcept {
    if (!d.hands[0].grip_valid || !d.hands[1].grip_valid) {
        return false;
    }
    const Vec3 l = GripPos(d.hands[0]), r = GripPos(d.hands[1]);
    const Vec3 span{r.x - l.x, r.y - l.y, r.z - l.z};
    if (!Finite(span)) {
        return false;
    }
    raised = std::clamp(span.y / std::max(Length(span), 0.15f), -1.0f, 1.0f);
    return true;
}

float Axis(float value, float dead, float full) noexcept {
    return std::copysign(std::clamp((std::fabs(value) - dead) / (full - dead), 0.0f, 1.0f), value);
}

// The accelerometer of a remote held still in the orientation m.
void Accelerometer(const float m[9], float out[3]) noexcept {
    for (int c = 0; c < 3; ++c) {
        out[c] = -m[3 + c];
    }
}

void GripRotation(const DrivingHand& h, float m[9]) noexcept {
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            m[r * 3 + c] = h.seat_from_grip[static_cast<size_t>(r * 4 + c)];
        }
    }
}

// The paddle between both hands: its grip in the upper hand (`top`), its blade (-Z) past the lower one, the blade's face
// (+Y) towards the player. m = its axes in the columns.
bool PaddleInSeat(const DrivingSnapshot& d, float m[9], Vec3& top) noexcept {
    if (!d.hands[0].grip_valid || !d.hands[1].grip_valid) {
        return false;
    }
    const Vec3 l = GripPos(d.hands[0]), r = GripPos(d.hands[1]);
    const bool rightLow = r.y < l.y;
    top = rightLow ? l : r;
    const Vec3& low = rightLow ? r : l;
    Vec3 z{top.x - low.x, top.y - low.y, top.z - low.z};
    if (!Finite(z) || Length(z) < 0.08f) {
        return false;
    }
    detail::Normalize(z);
    Vec3 x = detail::Cross(Vec3{0.0f, 0.0f, 1.0f}, z);
    if (Length(x) < 0.05f) {
        return false;
    }
    detail::Normalize(x);
    const Vec3 y = detail::Cross(z, x);
    const float axes[9]{x.x, y.x, z.x, x.y, y.y, z.y, x.z, y.z, z.z};
    std::copy(axes, axes + 9, m);
    return true;
}

// Canoeing: the paddle (WS2_can_paddle: grip at z 6.96, blade to z -6.6) goes into the player's hands. The Mii's hand on it
// and the mirror images of both in the water are left out.
void PosePaddleLocked(uint32_t scnMdlAddr, bool paddle, const DrivingSnapshot& d) noexcept {
    constexpr float kScale = 0.8f, kGrip = 6.6f;
    const uint32_t world = Ptr(scnMdlAddr + 0xECu, 48u);
    float m[9];
    Vec3 top{};
    if (world == 0u || !PaddleInSeat(d, m, top)) {
        return;
    }
    const Vec3 at = ReadVec(world + 12u, 16u);
    const Vec3 in = Finite(at) ? InVehicleLocked(at) : Vec3{99.0f, 99.0f, 99.0f};
    if (scnMdlAddr != g_ownPaddle && (Length(in) > 20.0f || (paddle && g_ownPaddle != 0u && in.y > 0.0f))) {
        return;  // another canoe's
    }
    const bool own = paddle && (scnMdlAddr == g_ownPaddle || in.y > 0.0f);
    if (!own) {
        for (uint32_t i = 0; i < 12u; ++i) {
            if (i % 4u != 3u) {
                Memory::WriteFloat32(world + i * 4u, 0.0f);
            }
        }
        return;
    }
    g_ownPaddle = scnMdlAddr;
    const auto& v = g_veh;
    const float c = std::cos(v.yaw), s = std::sin(v.yaw);
    const auto turn = [&](const Vec3& p) { return Vec3{c * p.x + s * p.z, p.y, -s * p.x + c * p.z}; };
    const Vec3 x = turn({m[0], m[3], m[6]}), y = turn({m[1], m[4], m[7]}), z = turn({m[2], m[5], m[8]}), hand = turn(top);
    const float back = kGrip * kScale;
    const float out[12]{x.x * kScale, y.x * kScale, z.x * kScale, v.lastEyePos.x + hand.x * v.upm - z.x * back,
                        x.y * kScale, y.y * kScale, z.y * kScale, v.lastEyePos.y + hand.y * v.upm - z.y * back,
                        x.z * kScale, y.z * kScale, z.z * kScale, v.lastEyePos.z + hand.z * v.upm - z.z * back};
    for (uint32_t i = 0; i < 12u; ++i) {
        Memory::WriteFloat32(world + i * 4u, out[i]);
    }
}
// Cycling: the fists pump up and down in turn, as on a pedal each. A stroke is the right fist coming down against the left
// one, or the left against the right, by a few centimeters: at any speed, in any place.
struct Pedals {
    uint64_t sample = 0u;
    float extreme = 0.0f;       // of the right fist's height over the left's (m), since the last stroke
    float steer = 0.0f;
    bool has = false;
    bool rightUp = false;       // the right fist rises, so its stroke comes next
    std::array<uint32_t, 2> pending{};  // left, right: samples a stroke still waits for the game to take it
    uint32_t strokes = 0u;
    uint32_t logs = 0u;
};
Pedals g_pedals{};  // guest thread only

void PedalStep(const DrivingSnapshot& d) noexcept {
    constexpr float kTravel = 0.045f;
    auto& p = g_pedals;
    if (d.sample_ns == p.sample) {
        return;
    }
    p.sample = d.sample_ns;
    if (!d.hands[0].grip_valid || !d.hands[1].grip_valid) {
        p.has = false;
        return;
    }
    const float over = GripPos(d.hands[1]).y - GripPos(d.hands[0]).y;
    if (!std::isfinite(over)) {
        return;
    }
    if (!p.has) {
        p.has = true;
        p.extreme = over;
    }
    p.extreme = p.rightUp ? std::max(p.extreme, over) : std::min(p.extreme, over);
    if (std::fabs(over - p.extreme) > kTravel) {
        p.pending[p.rightUp ? 1u : 0u] = 15u;
        p.pending[p.rightUp ? 0u : 1u] = 0u;
        p.rightUp = !p.rightUp;
        p.extreme = over;
        ++p.strokes;
    }
}

// Canoeing: a point on the paddle, `reach` units below the upper hand, from the player's head in the rig's axes.
Vec3 OnPaddleLocked(const float m[9], const Vec3& top, float reach) noexcept {
    const float upm = g_veh.upm;
    return {top.x * upm - m[2] * reach, top.y * upm - m[5] * reach, top.z * upm - m[8] * reach};
}

Vec3 RigInVehicleLocked(const Vec3& p) noexcept {
    const auto& v = g_veh;
    const float c = std::cos(v.yaw), s = std::sin(v.yaw);
    return InVehicleLocked({v.lastEyePos.x + c * p.x + s * p.z, v.lastEyePos.y + p.y, v.lastEyePos.z - s * p.x + c * p.z});
}

// Canoeing: a blade held in one place in the water at one side drags there, so the canoe turns to that side. The game only
// knows strokes, which turn it away from the paddle. A stroke is slow at both ends and may be slow all along, so only a blade
// that has stayed within a hand's breadth for longer than those ends take is a drag. Body: +0x50 velocity, +0x5C turning speed
// (units and radians a step). Once a guest frame, after SampleLocked.
struct Drag {
    Vec3 pos{};
    Vec3 rest{};         // where the blade is held, from the player's head
    float speed = 0.0f;
    bool has = false;
    uint32_t held = 0u;  // guest frames the blade has been held
    uint32_t logs = 0u;
};
Drag g_drag{};  // guest thread only

void CanoeDragLocked(const DrivingSnapshot& d) noexcept {
    auto& g = g_drag;
    const auto& v = g_veh;
    const uint32_t game = Ptr(0x806F5F38u, 0x28u, 0x806DC590u);
    const uint32_t player = game != 0u ? Ptr(game + 0x10u, 0x2F8u) : 0u;
    const uint32_t canoe = player != 0u ? Ptr(player + 0x2F4u, 0x34u, 0x806DC42Cu) : 0u;
    const uint32_t body = canoe != 0u ? Ptr(canoe + 0x30u, 0x68u, 0x806CDFE0u) : 0u;
    float m[9];
    Vec3 top{};
    if (body == 0u || !v.hasRigPose || !PaddleInSeat(d, m, top)) {
        g.has = false;
        return;
    }
    const Vec3 at = OnPaddleLocked(m, top, 9.7f);  // the middle of the blade
    const Vec3 blade = RigInVehicleLocked(at);
    const Vec3 vel = ReadVec(body + 0x50u);
    const float speed = detail::Dot(vel, v.ahead);
    const Vec3 moved{v.pos.x - g.pos.x, v.pos.y - g.pos.y, v.pos.z - g.pos.z};
    const bool live = g.has && Length(moved) > 1.0e-5f && Finite(vel) && Finite(blade) && Finite(at);
    const float before = g.speed;
    g.pos = v.pos;
    g.speed = speed;
    g.has = true;
    const float depth = std::clamp(-blade.y / 1.5f, 0.0f, 1.0f), side = std::clamp(blade.x / 3.0f, -1.0f, 1.0f);
    constexpr uint32_t kHold = 36u;   // guest frames (0.6 s)
    constexpr float kPlace = 0.6f;    // 8 cm
    const bool still = Length({at.x - g.rest.x, at.y - g.rest.y, at.z - g.rest.z}) < kPlace;
    if (!live || depth < 0.2f || !still) {
        g.rest = at;
        g.held = 0u;
        return;
    }
    if (++g.held < kHold) {
        return;
    }
    // Once it drags, the blade may drift: up to 0.5 m/s.
    g.rest = {g.rest.x + (at.x - g.rest.x) * 0.1f, g.rest.y + (at.y - g.rest.y) * 0.1f, g.rest.z + (at.z - g.rest.z) * 0.1f};
    if (speed < 0.03f) {
        return;
    }
    const float ramp = std::min(static_cast<float>(g.held - kHold + 1u) / 12.0f, 1.0f);
    const float rate = std::min(0.028f * speed, 0.014f) * depth * side * ramp;
    const float turning = Memory::ReadFloat32(body + 0x60u);
    const float next = turning + (-rate - turning) * 0.15f * depth;
    if (!std::isfinite(next)) {
        return;
    }
    Memory::WriteFloat32(body + 0x60u, next);
    // A blade that is dragged never drives the canoe on.
    const float limit = std::max(before, 0.0f) * (1.0f - 0.006f * depth);
    if (speed > limit) {
        for (uint32_t i = 0; i < 3u; ++i) {
            const float axis = i == 0u ? v.ahead.x : i == 1u ? v.ahead.y : v.ahead.z;
            Memory::WriteFloat32(body + 0x50u + i * 4u, Memory::ReadFloat32(body + 0x50u + i * 4u) - axis * (speed - limit));
        }
        g.speed = limit;
    }
    if (g.logs < 40u && (g.held == kHold || g.held % 60u == 0u)) {
        ++g.logs;
        std::fprintf(stderr, "[wsr-vr] can drag held=%u blade=(%.1f,%.1f,%.1f) speed=%.2f turning=%.4f\n", g.held, blade.x,
                     blade.y, blade.z, speed, next);
    }
}

// Canoeing: the player's own blade, for the canoe step.
struct Blade {
    Vec3 last{};          // its tip from the player's head, rig axes
    Vec3 speed{};         // units a guest frame in the canoe's axes (right, up, ahead)
    uint64_t sample = 0u;
    int side = 0;         // 1 right, -1 left
    uint32_t logs = 0u, steps = 0u;
};
Blade g_blade{};  // guest thread only
constexpr std::array<uint32_t, 10> kBladeAt{0x0Cu, 0x64u, 0x68u, 0x6Cu, 0x70u, 0x74u, 0x78u, 0x94u, 0x98u, 0x9Cu};  // in the paddle
}  // namespace

bool VehAnchorLocked(Mtx34& vVr, float& upm) noexcept {
    const auto& v = g_veh;
    if (!v.hasRigPose) {
        return false;
    }
    const Vec3& e = v.lastEyePos;
    upm = v.upm;
    if (WsrVRCurrentSceneId() == kScenePlane && !v.away) {
        // In the cockpit: a plane climbs, banks and loops, and the player's seat with it.
        const float c = std::cos(v.turn), s = std::sin(v.turn);
        const Vec3 back{-v.ahead.x, -v.ahead.y, -v.ahead.z};
        const Vec3 x{c * v.right.x - s * back.x, c * v.right.y - s * back.y, c * v.right.z - s * back.z};
        const Vec3 z{s * v.right.x + c * back.x, s * v.right.y + c * back.y, s * v.right.z + c * back.z};
        vVr = {x.x, x.y, x.z, -detail::Dot(x, e), v.up.x, v.up.y, v.up.z, -detail::Dot(v.up, e), z.x, z.y, z.z, -detail::Dot(z, e)};
        return true;
    }
    const float c = std::cos(v.yaw), s = std::sin(v.yaw);
    vVr = {c, 0.0f, -s, -(c * e.x - s * e.z), 0.0f, 1.0f, 0.0f, -e.y, s, 0.0f, c, -(s * e.x + c * e.z)};
    return true;
}

bool VehOwnHeadLocked(const Vec3& p) noexcept {
    const auto& v = g_veh;
    return g_vehFirstPerson.load(std::memory_order_relaxed) && v.hasRigPose &&
           Length({p.x - v.lastEyePos.x, p.y - v.lastEyePos.y, p.z - v.lastEyePos.z}) < 5.0f;
}

void VehNotePlayer(int32_t scene, uint32_t element) noexcept {
    if (WsrVRCurrentSceneId() == scene && Memory::Contains(element, 0x60u) && Memory::Read8(element + 0x28u) == 0u) {
        g_vehElement.store(element, std::memory_order_relaxed);
    }
}

void VehSceneReset() noexcept {
    g_veh = {};
    g_vehElement.store(0u, std::memory_order_relaxed);
    g_vehFirstPerson.store(false, std::memory_order_relaxed);
    g_ownRider = 0u;
    g_ownPaddle = 0u;
    g_planeModel = 0u;
    g_bikeWheels = {};
    g_drag = {};
    g_blade = {};
    g_pedals = {};
}

void WsrVRVehPoseModel(uint32_t scnMdlAddr) noexcept {
    const int32_t scene = WsrVRCurrentSceneId();
    if (!IsVehScene(scene) || !Memory::Contains(scnMdlAddr, 0xF0u)) {
        return;
    }
    static uint64_t s_frame = 0u;
    uint64_t frame = 0u;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        frame = g_policy.guest_frame_counter;
    }
    if (frame != s_frame) {
        s_frame = frame;
        const DrivingSnapshot driving = OpenXRReadDriving();
        OpenXRWiiRemoteSample xr{};
        const bool hasXr = OpenXRReadWiiRemote(xr);
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        SampleLocked(scene, driving, xr, hasXr);
        if (scene == kSceneCanoe && g_vehFirstPerson.load(std::memory_order_relaxed)) {
            CanoeDragLocked(driving);
        }
    }
    if (!g_vehFirstPerson.load(std::memory_order_relaxed)) {
        return;
    }
    const uint32_t resMdl = Memory::Read32(scnMdlAddr + 0xE8u);
    if (!Memory::Contains(resMdl, 0x4Cu) || Memory::Read32(resMdl) != 0x4D444C30u) {
        return;
    }
    char model[32]{};
    ReadResMdlName(resMdl, model, sizeof(model));
    if (scene == kScenePlane && std::strcmp(model, "WS2_pln_plane") == 0) {
        NotePlaneModel(scnMdlAddr);
        return;
    }
    if (scene == kSceneBike && std::strcmp(model, "WS2_bic_model_nomal") == 0) {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        NoteBikeModel(scnMdlAddr);
        return;
    }
    const bool paddle = std::strcmp(model, "WS2_can_paddle") == 0;
    if (scene == kSceneCanoe && (paddle || std::strcmp(model, "WS2_ava_hand4") == 0)) {
        const DrivingSnapshot driving = OpenXRReadDriving();
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (g_veh.hasRigPose) {
            PosePaddleLocked(scnMdlAddr, paddle, driving);
        }
        return;
    }
    if (std::strncmp(model, "WS2_avaA", 8) != 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (g_veh.hasRigPose) {
        PoseRiderLocked(scene, scnMdlAddr);
    }
}

// The remote the game sees. Cycling: each controller stands in the fist as the game's remote and Nunchuk do. Canoeing: the
// paddle between both hands, its tip (the blade) at the lower hand and the buttons towards the player.
bool WsrVRVehRemotePose(float out[9], float acc[3], float nunchukAcc[3]) noexcept {
    const int32_t scene = WsrVRCurrentSceneId();
    if ((scene != kSceneBike && scene != kSceneCanoe) || !g_vehFirstPerson.load(std::memory_order_relaxed)) {
        return false;
    }
    const DrivingSnapshot d = OpenXRReadDriving();
    if (!d.hands[0].grip_valid || !d.hands[1].grip_valid) {
        return false;
    }
    if (scene == kSceneBike) {
        // Held still: the pedal strokes come from the hands' positions (VehBikePedals), not from swings.
        float left[9];
        GripRotation(d.hands[1], out);
        GripRotation(d.hands[0], left);
        Accelerometer(out, acc);
        Accelerometer(left, nunchukAcc);
        return true;
    }
    Vec3 top{};
    if (!PaddleInSeat(d, out, top)) {
        return false;
    }
    Accelerometer(out, acc);
    Accelerometer(out, nunchukAcc);
    return true;
}

// Before the canoe step 0x8048CCAC(canoe, paddler, parameters, strength). It takes the stroke from the paddler's paddle
// (vtable 0x806DC398): +0x64 a point on the shaft, +0x70 the blade's tip, +0x94 how far the tip moved in this step, all in the
// seat's axes (left, up, ahead), and the sign of the lean +0x0C as the side (left +). The game makes that paddle up from the
// remote's tilt alone: a nearly upright paddle changes its side with the slightest lean, and then turns the canoe the wrong way,
// and a blade lifted out of the water without a new tilt can still count as in it. So the step gets the blade that the player
// holds. Returns the paddle to put back after the step, 0 for none; `own` = its values.
uint32_t VehCanoeBlade(uint32_t canoe, uint32_t paddler, std::array<uint32_t, 10>& own) noexcept {
    if (WsrVRCurrentSceneId() != kSceneCanoe || !g_vehFirstPerson.load(std::memory_order_relaxed) || paddler >= 4u ||
        !Memory::Contains(canoe, 0x198u) || Memory::Read32(canoe + 0x10u + paddler * 4u) != 0u) {
        return 0u;  // (another player's paddle)
    }
    const uint32_t game = Ptr(0x806F5F38u, 0x28u, 0x806DC590u);
    const uint32_t player = game != 0u ? Ptr(game + 0x10u, 0x2F8u) : 0u;
    const uint32_t element = game != 0u ? Ptr(game + 0x18u, 0x34u) : 0u;
    const uint32_t hands = element != 0u ? Ptr(element + 0x30u, 0x0Cu) : 0u;
    const uint32_t paddle = hands != 0u ? Ptr(hands + 8u, 0xA0u, 0x806DC398u) : 0u;
    const uint32_t seats = Ptr(canoe + 0x194u, (paddler + 1u) * 0x30u);
    if (paddle == 0u || seats == 0u || player == 0u || Memory::Read32(player + 0x2F4u) != canoe) {
        return 0u;
    }
    const DrivingSnapshot d = OpenXRReadDriving();
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    const auto& v = g_veh;
    auto& b = g_blade;
    float m[9];
    Vec3 top{};
    Pose now{};
    if (!v.hasRigPose || !ReadVehicle(kSceneCanoe, now) || !PaddleInSeat(d, m, top)) {
        b.sample = 0u;
        return 0u;
    }
    constexpr float kTip = 10.6f;    // from the upper hand to the blade's tip
    constexpr float kBlade = 2.3f;   // the step pulls with all its strength at 65% of this under water: 1.5 u, 20 cm
    const Vec3 tip = OnPaddleLocked(m, top, kTip);
    const Vec3 in = RigInVehicleLocked(tip), over = RigInVehicleLocked(OnPaddleLocked(m, top, kTip - kBlade));
    if (!Finite(tip) || !Finite(in) || !Finite(over)) {
        return 0u;
    }
    // Its speed from the player, so that neither the waves nor the turning canoe count as strokes.
    if (d.sample_ns != b.sample) {
        const float dt = b.sample != 0u && d.sample_ns > b.sample ? static_cast<float>(d.sample_ns - b.sample) * 1.0e-9f : 0.0f;
        if (dt > 0.001f && dt < 0.2f) {
            const float k = 1.0f / (60.0f * dt), c = std::cos(v.yaw), s = std::sin(v.yaw);
            const Vec3 r{(tip.x - b.last.x) * k, (tip.y - b.last.y) * k, (tip.z - b.last.z) * k};
            const Vec3 w{c * r.x + s * r.z, r.y, -s * r.x + c * r.z};
            const Vec3 to{detail::Dot(w, v.right), detail::Dot(w, v.up), detail::Dot(w, v.ahead)};
            b.speed = {b.speed.x + (to.x - b.speed.x) * 0.5f, b.speed.y + (to.y - b.speed.y) * 0.5f, b.speed.z + (to.z - b.speed.z) * 0.5f};
        } else {
            b.speed = {};
        }
        b.last = tip;
        b.sample = d.sample_ns;
    }
    if (std::fabs(in.x) > 0.7f || b.side == 0) {
        b.side = in.x > 0.0f ? 1 : -1;
    }
    // A blade that only skims the water on its way forward does not count.
    const float lift = 0.5f * std::clamp(b.speed.z / 0.05f, 0.0f, 1.0f);
    const auto seat = [&](const Vec3& p) {  // canoe -> world -> the paddler's seat
        const uint32_t at = seats + paddler * 0x30u;
        const Vec3 t = ReadVec(at + 0x24u);
        const Vec3 w{now.pos.x - now.x.x * p.x + now.y.x * p.y + now.z.x * p.z - t.x,
                     now.pos.y - now.x.y * p.x + now.y.y * p.y + now.z.y * p.z + lift - t.y,
                     now.pos.z - now.x.z * p.x + now.y.z * p.y + now.z.z * p.z - t.z};
        return Vec3{detail::Dot(w, ReadVec(at)), detail::Dot(w, ReadVec(at + 0x0Cu)), detail::Dot(w, ReadVec(at + 0x18u))};
    };
    const Vec3 shaft = seat(over), end = seat(in);
    if (!Finite(shaft) || !Finite(end)) {
        return 0u;
    }
    const float lean = Memory::ReadFloat32(paddle + 0x0Cu);
    const std::array<float, 10> ours{std::copysign(lean, static_cast<float>(-b.side)), shaft.x, shaft.y, shaft.z, end.x, end.y, end.z,
                                     -b.speed.x, b.speed.y, b.speed.z};
    ++b.steps;
    if (b.logs < 60u && b.steps % 90u == 0u) {
        ++b.logs;
        std::fprintf(stderr, "[wsr-vr] can blade=(%.1f,%.1f,%.1f) speed=%.2f side=%d; game tip=(%.1f,%.1f,%.1f) speed=%.2f lean=%.2f\n",
                     end.x, end.y, end.z, b.speed.z, b.side, Memory::ReadFloat32(paddle + 0x70u), Memory::ReadFloat32(paddle + 0x74u),
                     Memory::ReadFloat32(paddle + 0x78u), Memory::ReadFloat32(paddle + 0x9Cu), lean);
    }
    for (size_t i = 0; i < kBladeAt.size(); ++i) {
        own[i] = Memory::Read32(paddle + kBladeAt[i]);
        Memory::WriteFloat32(paddle + kBladeAt[i], ours[i]);
    }
    return paddle;
}

void VehCanoeBladeBack(uint32_t paddle, const std::array<uint32_t, 10>& own) noexcept {
    for (size_t i = 0; i < kBladeAt.size(); ++i) {
        Memory::Write32(paddle + kBladeAt[i], own[i]);
    }
}

// After the input step 0x80596C30(controller, out) of Power Cruising: the bar between the hands steers, the left stick too.
void VehJetSkiInput(uint32_t controller, uint32_t out) noexcept {
    if (WsrVRCurrentSceneId() != kSceneJetSki || !g_vehFirstPerson.load(std::memory_order_relaxed) ||
        !Memory::Contains(controller, 0x60u) || !Memory::Contains(out, 0x40u) || Memory::Read32(controller + 0x0Cu) != 0u ||
        (Memory::Read16(controller + 0x5Eu) & 1u) == 0u) {
        return;
    }
    float raised = 0.0f;
    if (!BarTilt(OpenXRReadDriving(), raised)) {
        return;
    }
    static uint32_t s_logs = 0u;
    const float game = Memory::ReadFloat32(out + 4u);
    float steer = -Axis(raised, 0.05f, 0.55f), lean = 0.0f;
    OpenXRWiiRemoteSample xr{};
    if (OpenXRReadWiiRemote(xr) && std::isfinite(xr.stick[0]) && std::isfinite(xr.stick[1])) {
        const float stick = Axis(xr.stick[0], 0.15f, 0.95f);
        steer = std::fabs(stick) > std::fabs(steer) ? stick : steer;
        lean = Axis(xr.stick[1], 0.25f, 0.95f);
    }
    if (s_logs < 5u && (s_logs == 0u || g_policy.guest_frame_counter % 600u == 0u)) {
        ++s_logs;
        std::fprintf(stderr, "[wsr-vr] jsk input game=(%.2f,%.2f) ours=(%.2f,%.2f) raised=%.2f\n", game,
                     Memory::ReadFloat32(out + 8u), steer, lean, raised);
    }
    Memory::WriteFloat32(out + 4u, steer);
    Memory::WriteFloat32(out + 8u, lean);
}

// Before the stroke step 0x803B1060(state, remote sample, Nunchuk sample) of Cycling. Its state +0x1C waits for a swing of one
// hand (1: sample +0x78 = 1, then 2, then 0), then of the other (4, 5, 6): it gets the strokes of the player's fists. Returns
// the samples' own values, to be put back.
std::array<uint32_t, 2> VehBikeStroke(uint32_t state, uint32_t remote, uint32_t nunchuk) noexcept {
    const std::array<uint32_t, 2> own{Memory::Read32(remote + 0x78u), Memory::Read32(nunchuk + 0x78u)};
    PedalStep(OpenXRReadDriving());
    auto& wait = g_pedals.pending;
    const uint32_t phase = Memory::Read32(state + 0x1Cu);
    uint32_t right = 0u, left = 0u;
    switch (phase) {
    case 0u: right = wait[1] != 0u ? 1u : 0u; left = right == 0u && wait[0] != 0u ? 1u : 0u; break;
    case 1u: right = 2u; wait[1] = 0u; break;
    case 3u: left = wait[0] != 0u ? 1u : 0u; break;
    case 4u: left = 2u; wait[0] = 0u; break;
    case 6u: right = wait[1] != 0u ? 1u : 0u; break;
    default: break;
    }
    for (uint32_t& w : wait) {
        w -= w != 0u ? 1u : 0u;
    }
    Memory::Write32(remote + 0x78u, right);
    Memory::Write32(nunchuk + 0x78u, left);
    return own;
}

bool VehBikeLive() noexcept {
    return WsrVRCurrentSceneId() == kSceneBike && g_vehFirstPerson.load(std::memory_order_relaxed) && [] {
        const DrivingSnapshot d = OpenXRReadDriving();
        return d.hands[0].grip_valid && d.hands[1].grip_valid;
    }();
}

// The gesture steps 0x803B0D60 and 0x803B0A94 of Cycling (a shake to a side, a flick up) read how fast the fists turn, which
// pedalling does all the time: they are left out. Their results, state +0x3D and +0x44, are cleared by the caller.
bool VehBikeGesturesOff() noexcept {
    return WsrVRCurrentSceneId() == kSceneBike && g_vehFirstPerson.load(std::memory_order_relaxed);
}

// Cycling's stage map: the visible flag (+0xD0) of its grid background ("GridBGLyt", +0x9C of the layouts at +0x15C of the
// scene object *0x806F5970), read as 0x803E73C0 does.
bool VehBikeMapOpen() noexcept {
    const auto next = [](uint32_t at) noexcept { return at >= 0x80000000u && Memory::Contains(at, 4u) ? Memory::Read32(at) : 0u; };
    const uint32_t scene = next(0x806F5970u);
    const uint32_t layouts = scene != 0u ? next(scene + 0x15Cu) : 0u;
    const uint32_t grid = layouts != 0u ? next(layouts + 0x9Cu) : 0u;
    const bool open = grid >= 0x80000000u && Memory::Contains(grid + 0xD0u, 1u) && Memory::Read8(grid + 0xD0u) != 0u;
    static bool s_open = false;
    if (open != s_open) {
        s_open = open;
        std::fprintf(stderr, "[wsr-vr] bic stage map %s\n", open ? "open" : "closed");
    }
    return open;
}

// After the steering step 0x803B17B8(state) of Cycling (+0x18, -1 to 1): both fists lean to a side, or the left stick.
void VehBikeSteer(uint32_t state) noexcept {
    const float game = Memory::ReadFloat32(state + 0x18u);
    if (game == 0.0f) {  // (the game holds the steering)
        g_pedals.steer = 0.0f;
        return;
    }
    const DrivingSnapshot d = OpenXRReadDriving();
    // The top of a fist is the grip's -Z axis.
    float lean = -0.5f * (d.hands[0].seat_from_grip[2] + d.hands[1].seat_from_grip[2]);
    lean = std::isfinite(lean) ? Axis(lean, 0.07f, 0.55f) : 0.0f;
    OpenXRWiiRemoteSample xr{};
    if (OpenXRReadWiiRemote(xr) && std::isfinite(xr.stick[0])) {
        const float stick = Axis(xr.stick[0], 0.15f, 0.95f);
        lean = std::fabs(stick) > std::fabs(lean) ? stick : lean;
    }
    auto& p = g_pedals;
    p.steer += (lean - p.steer) * 0.15f;
    if (p.logs < 40u && g_policy.guest_frame_counter % 120u == 0u) {
        ++p.logs;
        std::fprintf(stderr, "[wsr-vr] bic steer game=%.2f ours=%.2f strokes=%u\n", game, p.steer, p.strokes);
    }
    Memory::WriteFloat32(state + 0x18u, p.steer);
}

// After the input step 0x80433AE0(state, pad, ...) of the planes: the left trigger boosts. +0x120 bit 0x20 is the boost a
// thrust of the remote gives, set for one step.
void VehPlaneInput(uint32_t state) noexcept {
    static bool s_held = false;
    if (WsrVRCurrentSceneId() != kScenePlane || !g_vehFirstPerson.load(std::memory_order_relaxed) || !Memory::Contains(state, 0x13Cu)) {
        return;
    }
    OpenXRWiiRemoteSample xr{};
    const bool held = OpenXRReadWiiRemote(xr) && (xr.hold & wii_remote::kButtonZ) != 0u;
    if (held && !s_held) {
        Memory::Write8(state + 0x120u, static_cast<uint8_t>((Memory::Read8(state + 0x120u) | 0x20u) & ~0x40u));
        std::fprintf(stderr, "[wsr-vr] pln boost (left trigger)\n");
    }
    s_held = held;
}

namespace {
// A twist of the right hand on the bar, or the left trigger, asks for a boost. The game wants to see the remote turn one way
// (sample +0x58 below 0x806F3884) and back, so it sees exactly that.
struct Boost {
    std::array<float, 9> last{};
    uint64_t sample = 0u;
    float speed = 0.0f;
    bool armed = true;
};
Boost g_boost{};

bool BoostWanted() noexcept {
    const DrivingSnapshot d = OpenXRReadDriving();
    OpenXRWiiRemoteSample xr{};
    const bool button = OpenXRReadWiiRemote(xr) && (xr.hold & wii_remote::kButtonZ) != 0u;
    auto& b = g_boost;
    if (d.hands[1].grip_valid && d.sample_ns != b.sample) {
        std::array<float, 9> m{};
        GripRotation(d.hands[1], m.data());
        const float dt = b.sample != 0u && d.sample_ns > b.sample ? static_cast<float>(d.sample_ns - b.sample) * 1.0e-9f : 0.0f;
        if (dt > 0.001f && dt < 0.1f) {
            // Turn about the fist's own axis (+Z to the little finger): how far the last X axis moved along the last Y.
            const float turned = m[0] * b.last[1] + m[3] * b.last[4] + m[6] * b.last[7];
            b.speed += (turned / dt - b.speed) * 0.5f;
        }
        b.last = m;
        b.sample = d.sample_ns;
    }
    const bool on = button || std::fabs(b.speed) > 5.0f;
    const bool fire = on && b.armed;
    b.armed = on ? false : (std::fabs(b.speed) < 2.0f ? true : b.armed);
    return fire;
}
}  // namespace

// After 0x8036A980(object, sample, ...), which fills one sample of the remote for the steering code.
void VehJetSkiSample(uint32_t sample) noexcept {
    if (WsrVRCurrentSceneId() != kSceneJetSki || !g_vehFirstPerson.load(std::memory_order_relaxed) ||
        !Memory::Contains(sample, 0x64u)) {
        return;
    }
    static uint32_t s_back = 0u;  // steps of turning back
    const bool boost = BoostWanted();
    Memory::WriteFloat32(sample + 0x58u, boost ? -0.5f : s_back > 0u ? 0.02f : 0.0f);
    s_back = boost ? 10u : s_back > 0u ? s_back - 1u : 0u;
    Memory::WriteFloat32(sample + 0x5Cu, 0.0f);
}
}  // namespace mkw::vr

extern "C" void WsrPlnPlayer_8042d328(CpuContext* ctx) {
    const uint32_t element = ctx->gpr[3];
    MKW_GUEST_FUNC(8042D328)(ctx);
    mkw::vr::VehNotePlayer(mkw::vr::kScenePlane, element);
}
REGISTER_NATIVE_FUNCTION_AS(0x8042D328, WsrPlnPlayer_8042d328, "WsrPlnPlayer_8042d328");

extern "C" void WsrRemoteSample_8036a980(CpuContext* ctx) {
    const uint32_t sample = ctx->gpr[4];
    MKW_GUEST_FUNC(8036A980)(ctx);
    mkw::vr::VehJetSkiSample(sample);
}
REGISTER_NATIVE_FUNCTION_AS(0x8036A980, WsrRemoteSample_8036a980, "WsrRemoteSample_8036a980");

extern "C" void WsrCanStep_8048ccac(CpuContext* ctx) {
    std::array<uint32_t, 10> own{};
    const uint32_t paddle = mkw::vr::VehCanoeBlade(ctx->gpr[3], ctx->gpr[4], own);
    MKW_GUEST_FUNC(8048CCAC)(ctx);
    if (paddle != 0u) {
        mkw::vr::VehCanoeBladeBack(paddle, own);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8048CCAC, WsrCanStep_8048ccac, "WsrCanStep_8048ccac");

extern "C" void WsrBicStroke_803b1060(CpuContext* ctx) {
    const uint32_t state = ctx->gpr[3], remote = ctx->gpr[4], nunchuk = ctx->gpr[5];
    if (!mkw::vr::VehBikeLive() || !Memory::Contains(state, 0x60u) || !Memory::Contains(remote, 0x80u) || !Memory::Contains(nunchuk, 0x80u)) {
        MKW_GUEST_FUNC(803B1060)(ctx);
        return;
    }
    const std::array<uint32_t, 2> own = mkw::vr::VehBikeStroke(state, remote, nunchuk);
    MKW_GUEST_FUNC(803B1060)(ctx);
    Memory::Write32(remote + 0x78u, own[0]);
    Memory::Write32(nunchuk + 0x78u, own[1]);
}
REGISTER_NATIVE_FUNCTION_AS(0x803B1060, WsrBicStroke_803b1060, "WsrBicStroke_803b1060");

extern "C" void WsrBicSteer_803b17b8(CpuContext* ctx) {
    const uint32_t state = ctx->gpr[3];
    MKW_GUEST_FUNC(803B17B8)(ctx);
    if (mkw::vr::VehBikeLive() && Memory::Contains(state, 0x60u)) {
        mkw::vr::VehBikeSteer(state);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x803B17B8, WsrBicSteer_803b17b8, "WsrBicSteer_803b17b8");

extern "C" void WsrBicShake_803b0d60(CpuContext* ctx) {
    if (!mkw::vr::VehBikeGesturesOff()) {
        MKW_GUEST_FUNC(803B0D60)(ctx);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x803B0D60, WsrBicShake_803b0d60, "WsrBicShake_803b0d60");

extern "C" void WsrBicFlick_803b0a94(CpuContext* ctx) {
    if (!mkw::vr::VehBikeGesturesOff()) {
        MKW_GUEST_FUNC(803B0A94)(ctx);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x803B0A94, WsrBicFlick_803b0a94, "WsrBicFlick_803b0a94");

extern "C" void WsrPlnInput_80433ae0(CpuContext* ctx) {
    const uint32_t state = ctx->gpr[3];
    MKW_GUEST_FUNC(80433AE0)(ctx);
    mkw::vr::VehPlaneInput(state);
}
REGISTER_NATIVE_FUNCTION_AS(0x80433AE0, WsrPlnInput_80433ae0, "WsrPlnInput_80433ae0");
