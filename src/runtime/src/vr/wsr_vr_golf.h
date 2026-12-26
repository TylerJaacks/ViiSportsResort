// SPDX-License-Identifier: GPL-3.0-or-later
//
// Golf's rig, as the shared view code in wsr_vr_policy.cpp sees it. The code is in wsr_vr_golf.cpp.

#pragma once

#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace mkw::vr {

// Golf (scene 14) first-person tee stance. Guarded by g_policy_mutex.
// Golfer = the ScnMdl named WS2_ava* (not WS2_ava_*), ball = glf_ball1; both read from the
// ScnObj WORLD matrix at ScnMdl + 0x3C (nw4r mMtxArray[MTX_WORLD]; verified in run base_1797278232).
struct GolfRig {
    uint32_t avatarMdl = 0u;
    detail::Vec3 avatarPos{};
    float avatarScale = 1.0f;
    detail::Vec3 avatarFwd{0.0f, 0.0f, 1.0f};  // world +Z column of the avatar root
    uint64_t avatarFrame = 0u;
    bool hasAvatar = false;
    detail::Vec3 ballPos{};
    uint64_t ballFrame = 0u;
    bool hasBall = false;
    // Locked stance: re-locked when the golfer is moved to a new lie (> kRelockDist, 0.3 u, settled),
    // never by an aim turn about the ball (lockBall / lockBallDist).
    bool hasStance = false;
    detail::Vec3 stableRef{};  // avatar position the settle timer measures from
    std::chrono::steady_clock::time_point stableSince{};
    detail::Vec3 stancePos{};
    detail::Vec3 lockBall{};     // ball position when the stance locked
    float lockBallDist = -1.0f;  // horizontal stance-to-ball distance then, -1 = no ball yet
    float stanceYaw = 0.0f;
    bool yawFromBall = false;
    detail::Vec3 lastEyePos{};
    bool hasRigPose = false;
    // World scale: the Mii's eye height (kGolfMiiEyeUnits) is mapped onto the player's real eye
    // height above the floor (OpenXR STAGE), taken once from the first plausible reading and then
    // frozen (run base_1797371942: a 2.28 m reading after a pause shrank the world mid-hole).
    float playerEyeM = 1.65f;
    bool hasPlayerEye = false;
    // Seat-origin height above the STAGE floor at the first reading; later readings differ only when
    // the immersive base re-latches (pause, recenter), and the eye moves by that difference.
    float originRefM = 0.0f;
    bool hasOriginRef = false;
    float eyeDropM = 0.0f;  // (origin - originRef), smoothed
    float upm = 10.0f;
    int clubLenIndex = -1;  // kGolfClubLens entry of the live club, -1 = unknown
    // Address pulse (WsrVRGolfAddressPulse): armed when both hands take the club.
    // Handle axis of each controller (grip-local), learned while both hands hold the club.
    bool bothHeldPrev = false;
    // Contact-gated swing: the virtual-remote correction (row-major 3x3, right-multiplied onto the
    // right aim orientation) and the time until which A stays held after the head was at the ball.
    float remoteCorr[9]{1, 0, 0, 0, 1, 0, 0, 0, 1};
    bool remoteCorrValid = false;
    detail::Vec3 prevHead{};
    bool hasPrevHead = false;
    uint64_t prevHeadNs = 0u;  // DrivingSnapshot::published_ns of the pose prevHead came from
    float speedHist[3]{};  // head speed (m/s) of the last pose intervals (newest first)
    // Recent club-head poses (world u) and their published_ns, for the putter's windowed stroke speed.
    static constexpr uint32_t kHeadRing = 320u;  // ~3.5 s of poses at 90 Hz (putt backswing, GolfPuttBackswingLocked)
    detail::Vec3 headRing[kHeadRing]{};
    uint64_t headRingNs[kHeadRing]{};
    uint64_t headRingT[kHeadRing]{};  // sample_ns of the same poses (club speed)
    uint64_t prevHeadT = 0u;
    uint32_t headRingPos = 0u, headRingCount = 0u;
    // Hold-A step-up (user, 2026-12-15): while right A is held at address, the view is moved so the
    // player's head is at a real address distance from the ball. Latched on the press.
    bool prevAHeld = false;
    bool stepUpActive = false;
    // Set by a launch, cleared by the next stance lock or step-up: the step-up view stays put after the
    // hit even when A is released (user, run base_1797451898: "if you press A after you hit it can be a
    // little wack"; releasing A mid-flight snapped the view back ~1 m).
    bool stepUpShotTaken = false;
    detail::Vec3 stepUpOffset{};
    float stepUpYaw = 0.0f;
    // Run base_1797998169 (user: "a putt that hit from pressing A to square up"): the view jump puts the club next
    // to the ball, and moving it into place counted as a stroke (2.4 m/s, 9.9 cm back). After a step-up nothing
    // counts until the club has rested at the ball or was drawn back (GolfClubStepLocked).
    bool stepGuard = false;
    std::chrono::steady_clock::time_point stepGuardAt{};
    float stepGuardFrontM = -1e9f;  // furthest forward along the target line since the step-up
    float stepGuardStillS = 0.0f;   // time at rest at the ball
    bool ownsA = false;                               // set by the anchor each frame
    std::chrono::steady_clock::time_point ownsAAt{};  // when ownsA was last set
    // Last entry of the address state's calc 0x803F8558 (WsrVRObserveGolfShotState). The hole start
    // ("press A" before the player has control) runs a different state, so A must reach the game there.
    std::chrono::steady_clock::time_point addressCalcAt{};
    std::chrono::steady_clock::time_point contactUntil{};
    bool addressArmed = false;
    bool addressRecenterSent = false;
    std::chrono::steady_clock::time_point addressStart{};
    // The address state's step (*(state + 8) of calc 0x803F8558, WsrVRObserveGolfShotState) and when it
    // was last seen. Run base_1797393586: every shot that played on launched at step 9 at a lie (0 -> 5 ->
    // 9, 9 following our address pulse; 11 -> 13 after the launch) or step 10 at a tee (0 -> 1 -> 3 -> 5 ->
    // 10). One contact at step 5 (the
    // pulse had not moved it to 9) flew the ball but the state never advanced: no new lie, no move.
    uint32_t addressStep = 0u;
    std::chrono::steady_clock::time_point addressStepAt{};
    std::chrono::steady_clock::time_point addressStepSince{};
    // Grip-to-attach club (user design 2026-12-14). Hand index 0 = left, 1 = right.
    uint32_t clubMdl = 0u;
    bool clubIsRight = true;       // live model WS2_glf_club_*_R -> right-handed: lead = left hand
    bool leadHeld = false;
    bool trailHeld = false;
    bool prevSqueeze[2] = {false, false};
    Mtx34 leadFromClub{};
    struct GroundProfile {
        static constexpr int kAimSamples = 67;    // s in [-0.30, +3.00] m, step 0.05 m
        static constexpr int kMeterSamples = 15;  // s in [0.05, 0.75] m, step 0.05 m
        static constexpr float kAimS0 = -0.30f;
        static constexpr float kMeterS0 = 0.05f;
        static constexpr float kStepM = 0.05f;
        static constexpr float kLatHalfM = 0.035f;
        bool valid = false;
        detail::Vec3 origin{};
        detail::Vec3 target{};
        float upm = 0.0f;
        float centerY[kAimSamples]{};
        float leftY[kMeterSamples]{};
        float rightY[kMeterSamples]{};
    } groundCache{};
    Mtx34 trailFromClub{};
    Mtx34 shownClub{};             // the club pose drawn last frame (game rest pose when detached)
    bool hasShownClub = false;
    detail::Vec3 looseDir{0.0f, -1.0f, 0.0f};
    bool hasLooseDir = false;
    std::chrono::steady_clock::time_point lastClubStep{};
    // Own swing -> launch (user, 2026-12-14): the last club-ball contact, consumed by the ball's
    // launch frame (GolfLaunchWatchLocked), and the curve applied during that flight.
    bool contactValid = false;
    std::chrono::steady_clock::time_point contactAt{};
    float contactSpeedMps = 0.0f;   // club head speed, real m/s
    float contactBackswing = 1.0f;  // backswing height factor at contact, 0..1 (GolfBackswingFactor)
    float contactHeightM = 0.0f;    // club head height at the ball crossing, m above the ball's origin (ground)
    // Backswing: hands-minus-head height (m, seat frame) per new pose over the last ~1.4 s (GolfBackswingPeak).
    static constexpr uint32_t kBackswingRing = 128u;
    float backswingRel[kBackswingRing]{};
    std::chrono::steady_clock::time_point backswingAt[kBackswingRing]{};
    uint32_t backswingHead = 0u;
    float meterHitBackswing = 1.0f;
    float contactFaceRad = 0.0f;    // face normal vs target line, + = right of target
    float prevFaceRad = 0.0f;       // face angle at the pose prevHead came from
    float addressFaceRad = 0.0f;    // mean face angle while held still at the ball (step-up)
    bool addressFaceValid = false;
    float contactPathRad = 0.0f;    // head path vs target line, + = right of target
    detail::Vec3 contactTarget{};   // horizontal unit target line at contact
    bool curveActive = false;
    float curvePerFrame = 0.0f;     // lateral velocity added per frame, u per substep
    detail::Vec3 curveRight{};
    float curvePrevVy = 0.0f;
    uint32_t curveFrames = 0u;
    // Own launch (user, 2026-12-15: no remote motion, no A): a contact requests the launch, which the
    // next Golf shot-state calc (WsrVRObserveGolfShotState) performs with the game's own functions.
    bool launchRequested = false;
    // Vanilla backspin, ported onto our tracking (user 2026-12-18, NOTES.md "Run base_1797649982"): after
    // our contact the club's stillness is measured for kGolfSpinWindowS (GolfClubStepLocked), then the
    // game's own formula and per-club conversion give ball +0xA0 (GolfSpinApply).
    bool spinWindow = false;
    bool spinPending = false;
    // Our launch wants the game's landing prediction once the ball is in flight (GolfPredictApply).
    bool predictPending = false;
    bool overspeedSoundPending = false;  // play SE_GLF_TR_SwingOver (GolfOverspeedSoundApply)
    // Horizontal world direction of the last launch (ours), for the shot window's placement.
    detail::Vec3 launchDir{0.0f, 0.0f, 0.0f};
    std::chrono::steady_clock::time_point spinStart{};
    float spinContactMps = 0.0f;  // raw head speed at contact, real m/s
    float spinStrength = 0.0f;    // the game's normalized swing strength (from shot +72)
    float spinU = 0.0f;           // stillness progress 0..1 (the game's u)
    float spinMinRatio = 1.0f;    // lowest head speed / contact speed seen in the window (log)
    bool ownLaunch = false;  // the current flight was launched by WsrVRObserveGolfShotState
    std::chrono::steady_clock::time_point launchRequestAt{};
    // VR power meter (GolfPublishMeterLocked, user 2026-12-15): live club-head speed, the swing's peak,
    // and the contact speed held for a few seconds after a hit (with the ball and line it was hit at).
    float meterLiveMps = 0.0f;  // the shot's speed reading, median of 3 (GolfClubStepLocked)
    // The live meter's last values and their times: a club shot takes the swing's peak from them (kGolfPeakBackS).
    static constexpr uint32_t kMeterRing = 32u;
    float meterRing[kMeterRing]{};
    std::chrono::steady_clock::time_point meterRingAt[kMeterRing]{};
    uint32_t meterRingPos = 0u;
    float meterRawHist[3]{};    // raw head speeds, newest first
    std::chrono::steady_clock::time_point meterLiveAt{};
    float meterPeakMps = 0.0f;
    std::chrono::steady_clock::time_point meterPeakAt{};
    float meterHitMps = 0.0f;
    float meterHitLieMax = 1.0f;  // the shot's lie cap as a gauge fraction (GolfLieMaxPower)
    int meterHitClub = -1;
    std::chrono::steady_clock::time_point meterHitAt{};
    detail::Vec3 meterHitBall{};
    detail::Vec3 meterHitTarget{};
    // Ball trail (GolfTrailSampleLocked / GolfPublishTrailLocked, user 2026-12-15): world positions of the
    // ball while it is in the air, oldest first; trailEndAt is set when the airborne phase ends (the trail
    // then shrinks from its tail and is gone kGolfTrailFadeS later). 96 points = 95 segments, inside
    // Aurora's kMaxGuideSegments (96); GolfTrailSampleLocked thins them to keep the whole flight.
    static constexpr uint32_t kTrailMax = 96u;
    std::array<detail::Vec3, kTrailMax> trail{};
    uint32_t trailCount = 0u;
    bool trailLive = false;
    std::chrono::steady_clock::time_point trailEndAt{};
};
extern GolfRig g_golf;
extern std::atomic<bool> g_golfHideHudBar;

// Step-up height band (u, ball centre above the golfer's feet) read as level ground: no height change.
inline constexpr float kStepUpLevelLoU = -0.5f;
inline constexpr float kStepUpLevelHiU = 1.0f;

inline float GolfActiveYaw(const GolfRig& gr) noexcept {
    return gr.stepUpActive ? gr.stepUpYaw : gr.stanceYaw;
}
detail::Vec3 GolfTargetLine(const GolfRig& gr) noexcept;

// Called from the model posture observer, for every model of scene 14.
void GolfPostureCensus(uint32_t scnMdlAddr, uint32_t resMdl) noexcept;
void GolfObservePosture(uint32_t scnMdlAddr, uint32_t resMdl) noexcept;

void GolfUpdateGroundProfile() noexcept;

// The wrist panel's pose (row-major 3x4, seat frame): 10 cm above the grip of `hand`, facing the head. Also Showdown.
bool WristPanelPose(const DrivingSnapshot& d, int hand, float out[12]) noexcept;

// Called every frame with g_policy_mutex held.
void GolfPublishWatchLocked(bool immersive) noexcept;
void GolfPublishAimLineLocked(bool immersive) noexcept;
void GolfPublishMeterLocked(bool immersive) noexcept;
void GolfPublishTrailLocked(bool immersive) noexcept;
// Golf (14) and Frisbee Golf (15).
void ShotWindowPublishLocked(int sport, float dirX, float dirZ, float upm) noexcept;

}  // namespace mkw::vr
