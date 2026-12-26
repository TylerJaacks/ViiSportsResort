# Plan: Quest builds in the desktop builder and on the headset

::: danger Written entirely by AI
This is a plan, written 2026-12-25. Phase 0 works, and phases 1 and 3 were built on 2026-12-26 in a simpler form. "Measured" marks what was actually run; numbers
from the reference port were measured with *Mario Kart Wii*, not with this game.
:::

## Goal

1. **Desktop builder:** the *released* builder makes and installs the Quest version, with no clone, Android Studio,
   Gradle, Java, Python or Dawn build on the user's PC.
2. **Quest app:** the same APK builds the game on the headset from the user's own disc image, with no PC.

Done means a person with only the release, a disc image and the two font files gets to the main menu by either route.

Not in this plan: the store, frame rate work, Quest-only VR features, Mii editing in the app (the desktop builder
already does it over USB).

## The design: one APK, no game in it

Today `libmain.so` (runtime and translated game together) is packed inside a debug APK, with the user's fonts. That
APK is personal, and making it needs the whole Android toolchain. Instead:

| Part | Contains | Made by | Can be shared |
| --- | --- | --- | --- |
| **APK** | Launcher, SDL3, runtime resources, the *game kit*, the headset toolchain | us, once per release | yes |
| **Game kit** (`assets/game_kit`) | Runtime, aurora and Dawn as compiled Android objects, headers, and `kit.json`: the exact compile and link commands | us, exported from the CMake build | yes |
| **Game** (`libmain.so`) | The translated game, linked with the kit | the user, on PC or headset | **never** |
| **Game data** | Extracted disc and the two fonts | the user | **never** |

Both routes run the same steps from the same kit, so there is one recipe to maintain:

```text
disc image -> extract -> translate -> shards + data init -> compile (kit flags) -> link (kit objects) -> libmain.so
```

The app loads `libmain.so` from its private storage. A fingerprint in the kit says whether an existing game still
fits the installed app; if not, the launcher asks for a rebuild.

This is how the reference port (`refs/Wiicompiled_VR`, GPL-3) works, on a Quest 3. We adapt its code and credit it.

## What is known

**Measured on this PC (2026-12-25), one translated shard compiled for Android arm64:**

| Compiler | Time | Object |
| --- | --- | --- |
| NDK r29 clang | 35.8 s | 2.82 MB |
| The builder's own LLVM-MinGW clang 22.1.8, with the NDK's headers | 31.1 s | 2.84 MB |

So the compiler the builder already downloads can probably replace the NDK's, leaving only the NDK's headers and
libraries to fetch instead of an 834 MB archive. Only one file was compiled: linking and running are untested
(phase 1 settles it).

**In our tree already:** the `mkw_quest_kit_probe` target and `WITHOUT_GAME` option in `PublicProducts.cmake`; the
translator options `--target-os`, `--no-function-files`, `--production-source-bundle` and `--prune-stale`; only
`main.dol` to verify and translate (`recomp.yml` lists no other input).

**From the reference, on Quest 3:** a full on-headset build took about 28 minutes (11 translating, 16 compiling four
files at a time). Translating peaked at 2.1 GB of memory with a heap limit. It asks for 2.5 GB of free space. This
game has 33,879 functions against 29,995, so expect somewhat more of each.

**In the way today:**

- The Quest build was last made on 2026-12-23. Archery, Wakeboarding, the Frisbee changes and the Mario Kart Wii
  cleanup have never been compiled for it.
- It silently depends on an earlier PC build: `data_sections_init.cpp`, `build/win-vulkan/_deps` and the fonts.
- `quest_available()` in `pipeline.rs` switches Quest off in releases, and `package_builder.py` leaves out `src/android`.
- This PC lacks the .NET 10 SDK and Rust's `aarch64-linux-android` target. Only whoever makes the APK needs them.

## Phases

Order: 0, 1, 2, then 3 and 4 in either order or side by side, then 5 and 6.

### Phase 0: a working Quest build again

**State (2026-12-25):** the build works, stands alone and runs on a Quest 3. Baseline: Table Tennis 57 fps, Swordplay 54,
Bowling 46, Archery 40, Basketball 25 with two long freezes. Still open: Golf.

- Commit the current work, then branch.
- Build the existing way with `tools/quest_build.ps1` and fix what broke since 2026-12-23.
- Make it stand alone: run `generate-data-init` in the Quest path, and fetch the CMake dependencies itself instead of
  borrowing them from `build/win-vulkan`.
- Record frame rate and memory in Golf, Swordplay, Bowling and Archery as the baseline.

**Accept:** builds with an empty `build/win-vulkan`; the four sports start in the headset.

### Phase 1: the game kit

**State (2026-12-26):** built as `tools/quest_kit.py`, and different from the text below: it takes a Gradle build
with an empty stand-in for the game apart instead of using `mkw_quest_kit_probe`. The builder's own clang and `ld.lld` compile and link the whole library (about 3
minutes with 8 jobs). Not yet played in a headset.

- New `tools/quest_kit.py`: reads CMake's `compile_commands.json` and ninja files for `mkw_quest_kit_probe`, copies the
  objects, libraries and headers, and writes `kit.json` with placeholders for every path. Ported from
  `Export-QuestGameKit` in `QuestGameKit.psm1`, without its Retro Rewind product and mod slots.
- The kit also carries what the translator needs: `recomp.yml`, `MAP.txt` and `src/runtime/src`, which it scans for our
  native overrides.
- The exporter refuses to finish if it finds translated code, fonts, disc files or an absolute local path.
- Build `libmain.so` from the kit twice, with the NDK's clang and with the builder's.

**Accept:** both libraries link and play in the headset like the phase 0 build. If the builder's clang fails, phase 3
downloads the Windows NDK instead (834 MB down, about 230 MB kept); nothing else changes.

### Phase 2: the app shell

- `src/android` gains Kotlin and a flat launcher panel that opens first. Play starts `QuestActivity` in its own `:game`
  process, as now.
- Port `GameLibrary` (missing, stale or ready), `GameStorage`, `GamePackageImport` and the loading of `libmain.so` from
  private storage.
- Stop packing fonts into the APK. The app imports them from a file picker or a game package and copies them to the
  data folder, where `resort_ipl_rom.cpp` already looks. That code aborts when they are missing, so the launcher
  checks before Play.
- Define the game package, `.vsgame`: a zip with `game.json` (kit fingerprint, disc hash, version), `libmain.so` and,
  optionally, the data and fonts. Imports are unpacked beside the old game and swapped in only when complete.

**Accept:** the APK contains no game code, fonts or disc files (scripted check); a `.vsgame` made in phase 1 imports and
plays; a package from another kit is refused with a clear message.

### Phase 3: the desktop builder

**State (2026-12-26):** built without phase 2. The builder puts the game inside a prepared app and signs it, so the game starts
exactly as in a Gradle build, and there is no `.vsgame`, **Save package** or fingerprint in the app. Those are only needed to build on
the headset (phases 2 and 4). `remote_zip.rs` became `ndk.rs`, and `apk.rs` is new. Not yet installed on a headset.

In `src/builder/core`:

| File | Work |
| --- | --- |
| `quest_kit.rs` (new) | Read `kit.json`, fill in paths, check fingerprints |
| `quest_build.rs` (new) | Compile in parallel (existing job limit), resume after a stop, link, write the `.vsgame` |
| `remote_zip.rs` (new) | Fetch only the needed files out of the NDK archive on Google's server, each checked by hash |
| `tools.rs` | Pinned entries for the ViiSports APK, NDK files and adb (a versioned archive, since "latest" cannot be pinned) |
| `quest.rs` | General adb support: find the headset, explain *unauthorized*, *none* or *several*; install, send, launch |
| `pipeline.rs` | New Quest steps, no PowerShell or Gradle; remove the `is_kit` gate |

Steps the user sees: tools, extract disc, translate, compile for Quest, link, package, then optionally install app, send
game, start. The extracted disc and translated code are shared with the desktop build.

In `src/builder/app`: Quest becomes selectable in releases, a headset status line, and **Save package** for people
without a USB connection. Sending data keeps today's tar method, because sending a folder fails on Quest 3.

In a clone, a developer can point the builder at a locally made APK.

**Accept:** `cargo test -p viisports-core` passes with new tests for the recipe, fingerprints, resume and adb output;
on a Windows account with no Android tools, the release builds, installs and starts the game. Linux should follow from the
same code but is not promised until tried.

### Phase 4: building on the headset

- **Toolchain** (`tools/prepare_quest_toolchain.ps1`): our translator published for Android (.NET 10), plus clang and
  lld 21.1.8 from Termux, pinned by hash. About 80 MB packed in the reference. The clang, lld and LLVM packages were
  still online on 2026-12-25, but Termux removes old versions, so keep our own copy.
- **Disc** (`src/android/nod-jni`, Rust): pick an image, check it is `RZTP01` Rev 0, extract, check `main.dol` against
  the hash in `recomp.yml`. Drop the reference's 7z and RAR code.
- **Build** (`GameBuild`, `BuildRecipe`, `ToolProcess`, `RemoteZip`): prepare, download NDK files, translate, compile,
  link, install. Tools start through `/system/bin/linker64`, since Android will not run programs from app storage.
- **Service:** a foreground service with a wake lock, so taking the headset off does not stop it. Progress in the
  panel and a notification; Cancel; continue where it stopped.
- **Limits:** a translator heap limit, compile jobs chosen from free memory, and one retry with fewer jobs when Android
  kills a compiler. Check free space first and say how much is missing.

**Accept:** on a Quest 3 with no PC, disc image to main menu; the same after cancelling halfway, after a restart, and with
the headset off the head. Log time, peak memory, space used and battery. The extracted files match the PC's by hash.

### Phase 5: finishing the app

- First-run page: disc, fonts, build or import, Play, each with its state.
- Settings for the `Config.toml` values that matter on Quest, using the names and ranges in `settings.rs`.
- Back up and restore saves (the desktop builder's Saves page does this over USB); share logs; delete the game, build files or everything, with sizes shown.
- After an app update with a new kit: *Rebuild needed*, reusing the disc and saves.

**Accept:** a headset playtest by a person who has not seen the app, from install to a finished game of one sport.

### Phase 6: release

- A permanent signing key. Android only updates an app signed with the same key, and uninstalling deletes the saves.
  Moving from today's debug-signed app therefore needs one uninstall, so back up the saves first.
- `tools/package_quest.py` makes the APK and records its hash and kit fingerprint. `package_builder.py` puts those in the
  builder and refuses to run if the builder's runtime headers differ from the kit's. The APK is its own download,
  not part of the 47 MB builder zip.
- Licence texts for everything in the APK (LLVM, .NET, Termux libraries, SDL3, Dawn, OpenXR loader, nod) and the
  matching source, as GPL-3 requires. NDK files and adb always come from Google and are never repackaged.
- Update `docs/guide/builder.md`, `docs/technical/quest.md`, `code-map.md`, `docs/sports/index.md`, `NOTES.md`,
  `AGENTS.md` and Credits. Delete the old Gradle route for users and keep it for developers.

**Accept:** both routes repeated from the published files, not from the working tree.

## Risks

| Risk | What we do |
| --- | --- |
| Translating runs out of memory on the headset; this game is larger than the reference's | Try the translator alone on a Quest 3 at the start of phase 4. Fallback: build on the PC and import |
| A later Horizon OS blocks code loaded from app storage | Port the reference's test for it; keep `targetSdk` 34; the PC route would need the game inside the APK again |
| Builder and APK from different versions | Fingerprint check before compiling, not after |
| Quest 2, Pro and 3S have never been tried | Support Quest 3 first; label the rest untested |
| It builds but plays too slowly (Golf was about 55 fps) | Separate work; release notes state the phase 0 baseline |
| Game data ends up in something shared | Automatic content checks on the kit, APK and builder zip, each able to stop the release |

## Decisions

Recommended choices, used unless changed:

1. **Fonts:** the user supplies both files, as on PC. The app does not download them.
2. **APK delivery:** a separate download the builder fetches and checks, rather than a larger builder zip.
3. **App name on the headset:** keep `org.viisports.quest`.
4. **Signing key:** made and kept by the project owner, outside the repository, with a backup. Losing it means every user
   must uninstall.
5. **First headset:** Quest 3 only.

## Time

Known machine time: about 5 minutes to compile the 72 shards on this PC (estimated from the one measured shard, eight at a time),
and 30 minutes or more for each complete on-headset build. Every phase ends with a check in the
headset, which will set the pace more than writing the code.
