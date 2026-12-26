| Change | Vanilla behaviour | Why | Toggle candidate |
|---|---|---|---|
| **Buttonless blocking**: holding the sword still blocks at its angle | Hold B to guard | Holding a sword up to parry is natural in VR. The sword hand's trigger still guards by hand. | Yes |
| **Blade meets blade, the hit is blocked**: any angle, still or swinging, any attacker (within 25 cm) | A guard blocks only the current target's swings, with the blades about crossed | User: "blocking is quite bad ... we should redo how hit detection works" | Distance: yes |
| **Tap the empty hand's grip to take the sword in it** | The hand holding the Wii Remote | User request | No |
| **Speed Slice cuts only while the sword hand's grip is held** | Every swing cuts | User request, against mis-hits | Yes |
| **Duel starts on the ring, Showdown facing the way the stage sets you down** | Aerial camera before a duel; the camera follows your Mii in Showdown | User request | No |
| **Showdown: only the nearest enemy attacks** (within 2.6 m, at least every 1.5 to 3 s); it changes as you move | One singled-out enemy attacks until it is beaten, near or not, and only while the game camera sees it well | User: every enemy in range was too difficult, "only the closest mii can attack" | **Yes**: "every Mii in range attacks" as a harder option (built and played once, code in commit `d5e5e8f`). Distance and pace: yes |
| **Showdown: enemies walk all the way to sword range** | Your Mii walks half of the way itself | In VR your Mii moves only when you do, so they stopped out of reach | No |
| **Showdown: hearts and completion percent over the empty hand; no name, hearts or arrows for the singled-out Mii** | All of it on the flat HUD | User request | No |
| **Your own Mii and its round hands are not drawn; far Miis keep their heads** | Your Mii is in view; far Miis lose their heads | User request | No |
| **Swing power from blade-tip speed** (energizes the game's swing to Level 3 at 13.0) | MotionPlus swing reading | 1:1 sword: a fast real swing is a strong in-game swing. | No |
| **Hit latch cleared after 10 frames** (167 ms) | One hit per swing as the game decides | Rapid real swings register every time. | Maybe |
| **Thumbstick walking** (3.5 m/s), limited to a 90° cone toward the opponent, locked each round until the "Fight" message, in Showdown too; every new round, also after a draw, starts from your mark | The Mii moves as the game decides | Movement without leaving the ring by accident, and no walking during intros. | Speed / cone: yes |
| **Room-scale movement moves your fighter freely**, even before "Fight" | — | Your real body is your fighter. | No |

