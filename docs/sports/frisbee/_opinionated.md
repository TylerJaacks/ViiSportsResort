### Frisbee Dog: opinionated changes

| Change | Vanilla behaviour | Why | Toggle candidate |
|---|---|---|---|
| **Practice phase and point-at-screen banner skipped** | A practice throw and Wii Remote pointing prompt before the round | Gets in the way in VR with 1:1 6DoF throwing | Yes |
| **No intro flyover camera movement** | The camera flies around the beach before settling behind your Mii | Camera flyovers are uncomfortable in VR; the view starts locked at your beach stance | Yes |
| **Point-at-dog frisbee pickup with flat `RT` speech-bubble quad** | Floating `"Press B to hold the Frisbee"` 2D prompt lets you press B from anywhere | Pointing your right controller in the general direction of the dog and pulling Trigger/Grip feels physical in VR and replaces the flat floating prompt with a crisp PNG callout above the dog | Yes |
| **No hand pointer and no "Press B to take the Frisbee" or "Take stance" prompts during a round** | The Wii Remote pointer stays on screen and prompts ask for `B` before each throw | You pick the disc up by pointing at the dog and hold it in your hand, so neither has a use; both come back where a menu needs the pointer | Yes |
| **HUD fixed in place** | — | It no longer drifts after your head | No |
| **1:1 6DoF Frisbee holding and throwing**: the disc tracks your right controller 1:1 from the pick-up until the throw, also with the grip let go (letting go without a swing keeps it in your hand), Wii Remote MotionPlus auto-throws are disabled (a flick with the disc still held does nothing), a release before the round takes a throw (balloons still coming up) leaves the disc in your hand, and releasing grip/trigger during a swing (hand speed `>= 0.5 m/s`) launches the disc. Speed and direction come from the fastest forward stretch of at least `40 ms` in the last `140 ms`, timed by the poses themselves; `42%` of the sideways angle from where you look is kept (at most `0.42 rad`), pitch is limited to `-0.06..+0.16 rad`, launch speed is `0.36 + 0.05 per m/s` within `[0.36, 0.86] u/frame` (close to the game's own speed for the same swings), `35%` of the wrist's bank is kept, and the spin follows the hand's turn with Nintendo's `params + 68` ratio (`0.22–0.60 rad/frame`) into the game's flight aerodynamics | MotionPlus wrist-flick gesture throw | Direct 1:1 6DoF VR throwing preserves natural wrist aim, pitch, and curve aerodynamics like vanilla WSR while smoothing out small VR controller jitter | Yes |

### Frisbee Golf: opinionated changes

| Change | Vanilla behaviour | Why | Toggle candidate |
|---|---|---|---|
| **HUD fixed in place, turning with the throw direction** | — | It no longer drifts after your head, and it stays where you aim | No |
| **Throw power from hand speed, full power at 10 m/s on a flat curve (5 m/s gives 78 %, 7 m/s 88 %)**: launch speed rises from the disc's base speed to its top speed (driver 0.36→0.96, midrange 0.28→0.74, putter 0.20→0.60) as (hand speed / 10 m/s)^0.35 at release; hand speed counts up to 25 m/s | The game reads the Wii Remote throw | Real throws are much faster than Wii Remote flicks; the earlier mapping reached top speed at ~7.5 m/s, so almost every throw went full distance | Yes |

