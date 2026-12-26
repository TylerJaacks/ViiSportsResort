// SPDX-License-Identifier: GPL-3.0-or-later
//
// Basketball's rig, as the shared view code in wsr_vr_policy.cpp sees it. The code is in wsr_vr_basketball.cpp.

#pragma once

#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace mkw::vr {

// The original's shot curves (human controller +0xCC, +0xD4, +0xD8), 65 samples over 0..1. The values here are the
// curves' points joined by straight lines, until BskSampleCurves has read the real ones.
struct BskCurves {
    std::array<float, 65> gentle{}, steep{}, power{};
    bool sampled = false;
    BskCurves() noexcept {
        const auto line = [](float x, float x0, float y0, float x1, float y1) { return y0 + (y1 - y0) * (x - x0) / (x1 - x0); };
        for (size_t i = 0; i < 65u; ++i) {
            const float x = static_cast<float>(i) / 64.0f;
            gentle[i] = x < 0.1f ? line(x, 0.0f, 0.0f, 0.1f, 0.4f)
                                 : (x < 0.9f ? line(x, 0.1f, 0.4f, 0.9f, 0.6f) : line(x, 0.9f, 0.6f, 1.0f, 1.0f));
            steep[i] = x < 0.34f ? line(x, 0.0f, 0.0f, 0.34f, 0.1f)
                                 : (x < 0.66f ? line(x, 0.34f, 0.1f, 0.66f, 0.9f) : line(x, 0.66f, 0.9f, 1.0f, 1.0f));
            power[i] = x < 0.3f ? line(x, 0.0f, 0.42f, 0.3f, 1.0f) : (x < 0.75f ? 1.0f : line(x, 0.75f, 1.0f, 1.0f, 1.1f));
        }
    }
};

// Basketball (scene 8, BskScene): the player's Mii, rig, hand-held ball and pending throw.
struct BskRig {
    bool contest = false;
    uint32_t game = 0u;
    uint32_t player = 0u;
    bool hasPlayer = false;
    uint32_t defenderFrames = 0u;
    detail::Vec3 bodyPos{};
    detail::Vec3 goal{0.0f, 35.7f, 0.0f};
    float yaw = 0.0f;
    float upm = 7.5f;       // u per metre: the Mii's eye height / the player's
    float originM = 1.6f;   // headset origin above the floor
    bool hasPlayerEye = false;
    float playerEyeM = 1.6f;   // first height read, standing
    float avatarScale = 1.0f;  // of the controlled Mii's body model
    uint32_t headLogs = 0u;
    float offX = 0.0f;      // rig origin minus body, world u
    float offZ = 0.0f;
    bool turnLatched = false;
    bool recentreWas = false;
    bool free = false;
    bool boundsLogged = false;
    bool hasRigPose = false;
    detail::Vec3 lastEyePos{};

    // The hand that holds, dribbles and throws (0 left, 1 right); the other one guides. Starts as the hand set for the
    // Mii in the game and follows the grip: the hand that takes the ball has it.
    int ballHand = 1;
    int gameHand = -1;         // the game's own setting, -1 before it is read
    bool gripSide[2]{};
    bool ownedBall = false;
    uint32_t handLogs = 0u;

    bool handValid = false;
    Mtx34 handBasis{};
    detail::Vec3 ballPos{};
    float ballRadius = 2.1f;
    struct Sample {
        detail::Vec3 pos{};   // ball centre, seat frame, m
        detail::Vec3 hand{};  // controller grip, seat frame, m
        uint64_t ns = 0u;
    };
    Sample hist[12]{};
    uint32_t histCount = 0u;
    detail::Vec3 rawThrow{};  // last throw as the ball centre alone moved, m/s, seat frame (log only)
    bool gripWas = false;
    bool gripNow = false;
    // Pickup dribble: the ball stays under the hand and goes hand -> floor -> hand; a push sends it down.
    enum class Dribble : uint8_t { Hand, Down, Up };
    Dribble dribble = Dribble::Hand;
    float dribbleTime = 0.0f;    // s in this phase
    float dribbleSpeed = 0.0f;   // m/s downwards
    float dribbleUp = 0.0f;      // 0..1 of the way up
    float pushPeak = 0.0f;       // m/s, this contact's fastest push
    float pumpAge = 9.0f;        // s since the hand last moved up or down
    detail::Vec3 dribblePos{};   // ball centre relative to the body, as last written
    bool dribbleValid = false;
    uint32_t dribbleLogs = 0u;
    float handDown = 0.0f;     // m/s, controller moving down
    // Pickup shot, raised: the game is in its own aim (manager +0x1EC), so the opponents guard and jump.
    uint32_t raiseFrames = 0u;  // gripped at eye height, facing the ring
    uint32_t raiseAsk = 0u;     // frames left to ask the game for its shot state
    bool raised = false;
    bool raiseSettled = false;  // the hand came to rest since
    uint32_t cueWait = 0u;      // frames until the defender may be cued again
    uint32_t vsCard = 0u;      // frames left to treat as the Pickup Game's versus card (manager state +0x168)
    detail::Vec3 inboundPos{};  // where the opening pass is made from (offence state +0x68)
    bool inboundSet = false;
    // Jump: A or a real one. Near the ring with the ball it is a leap up to the ring, for a dunk.
    bool jumping = false;
    bool leap = false;
    float jumpTime = 0.0f;   // s
    float jumpSpeed = 0.0f;  // m/s at the take-off (plain jump)
    float leapHeight = 0.0f; // u
    detail::Vec3 leapFrom{}, leapTo{};
    float leapRise = 0.55f, leapHang = 0.50f, leapFall = 0.45f;  // s
    bool lunge = false;      // the leap is a defender's, towards the ball
    bool jumpAWas = false;
    bool jumpArmed = true;   // the head was back at standing height since the last jump
    float headY = 0.0f;      // m, last sample
    uint64_t headNs = 0u;
    uint32_t headRising = 0u;
    bool jumpWritten = false;  // the Mii's height is ours and must come back to the floor
    bool dunk = false;       // the pending shot is a dunk: straight down through the ring
    // Blocks: either hand against the opponents' shot.
    detail::Vec3 handPrev[2]{};
    bool handPrevValid[2]{};
    uint32_t blockWait = 0u;
    float shotGap = 1e9f;    // closest a hand came to this shot (log)
    detail::Vec3 blockBall{};     // the ball at the last frame
    bool blockBallValid = false;
    uint32_t earlyBlock = 0u;     // frames left: a hand was on the ball just before the shot left
    uint32_t shotFrames = 0u;     // since the opponent began the shot
    uint32_t loggedState = 0u;
    uint32_t stateLogs = 0u;
    BskCurves curves{};
    uint32_t guideFrames = 0u;  // > 0: the left hand is or was just on the held ball

    // The launched shot, followed until it passes the ring's height on the way down (log only).
    uint32_t trackBall = 0u;
    uint32_t trackFrames = 0u;
    uint32_t madeBall = 0u;  // its physics object, from the ring's height to 6 u below
    uint32_t madeFrames = 0u;
    detail::Vec3 trackPos{};

    // Thrown, but the game has not let go of the ball yet: we fly it until its launch.
    bool sim = false;
    bool shotPending = false;
    int32_t passIdx = -1;
    // A pass in the air: control goes to its receiver at once (our team), or to the receiver's defender (opponents).
    uint32_t passTo = 0u, passToFrames = 0u;
    uint32_t oppPassTo = 0u, oppPassFrames = 0u;
    uint32_t guardOf = 0u;  // the opponent our defender was last chosen for
    bool pinned = false;    // the game may not walk our Mii now: it stays where the player left it
    bool usualPending = false;  // a ball came with both hands open: it goes to the usual hand once that is tracked
    float slid = 0.0f;      // u, what the game tried to move the Mii since the last log
    uint32_t slidLogs = 0u;
    float throwSpeed = 0.0f;
    uint32_t pendingFrames = 0u;
    detail::Vec3 simPos{};
    detail::Vec3 simVel{};  // u per 1/240 s

    uint32_t hidden[8]{};
    // The game's own hand models (one pair per Mii); ours are the pair that stays closest to our body.
    struct HandModel {
        uint32_t mdl = 0u;
        int side = 0;  // 0 left, 1 right
        float dist = 0.0f;
        uint64_t frame = 0u;
        bool logged = false;
    };
    HandModel handModels[16]{};
    bool handTracked[2]{};
    Mtx34 handWorld[2]{};  // GolfHandWorld of each controller, this frame
    uint32_t pickPhase = 0u;
    uint32_t seenCount = 0u;
    char seenNames[60][48]{};
};
extern BskRig g_bsk;  // guarded by g_policy_mutex
extern std::atomic<bool> g_bskFirstPerson;
extern std::atomic<bool> g_bskHoldsBall;
extern std::atomic<bool> g_bskLeftHanded;

void BskObservePosture(uint32_t scnMdlAddr, uint32_t resMdl, uint32_t parentMtxAddr) noexcept;

}  // namespace mkw::vr
