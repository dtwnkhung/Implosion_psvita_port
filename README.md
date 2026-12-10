# Implosion: Never Lose Hope — PS Vita Port (`IMPL00001`)

An Android → PS Vita loader port of **Implosion: Never Lose Hope** (Rayark, Android v1.5.6, `versionCode 200463000`, Unity `2018.4.14f1` IL2CPP) using `so_loader` + `vitaGL` + `FalsoJNI` + `kubridge`.

> **Legal Notice**: This repository contains **zero copyrighted game assets, binaries, or rewritten game logic**. It consists solely of platform shims (Bionic/POSIX, EGL/GLES3 + GLSL ES 3.00→1.00 translator, FMOD→`sceAudioOut`, PS Vita input→Android `InputEvent`, persistent `PlayerPrefs`, and offline Android/Google Play/Firebase/IAP/video JNI shims) plus a static unpack tool for legally owned v1.5.6 Android game files.

---

## Screenshots

| Title Screen | Campaign Select |
|---|---|
| ![Title Screen](docs/screenshots/title_screen.png) | ![Campaign Select](docs/screenshots/campaign_select.png) |

| PS Vita Hardware — Chapter 1 Boss (`L01S08`) | PS Vita Hardware — Chapter 4 Lava (`L04S09`, 57 FPS) |
|---|---|
| ![PS Vita Chapter 1 Boss](docs/screenshots/vita_hw_L01S08_boss.png) | ![PS Vita Chapter 4 Lava](docs/screenshots/vita_hw_L04S09_lava.png) |

| PS Vita Hardware — Pilot VR Arena (`P02S04`) | PS Vita Hardware — Chapter J Jonathan & K-10 (`J01S06`) |
|---|---|
| ![PS Vita Pilot VR Arena](docs/screenshots/vita_hw_P02S04_arena.png) | ![PS Vita Chapter J Jonathan](docs/screenshots/vita_hw_J01S06_01_jonathan.png) |

| In-Game PS Vita Menu (`L + R + START`) | Warmech Combat & Active Skills (`Avalon`) |
|---|---|
| ![PS Vita Trainer Menu](docs/screenshots/trainer_vita_menu_ohk_on.png) | ![Avalon Active Skill](docs/screenshots/trainer_avalon_skill3_cast.png) |

| Avalon Lv30 Status & Skills | Crimson Lv30 Status & Skills |
|---|---|
| ![Avalon Status](docs/screenshots/trainer_avalon_status.png) | ![Crimson Status](docs/screenshots/trainer_crimson_status.png) |

*(Additional hardware & Trainer verification captures are available in [`docs/screenshots/`](docs/screenshots/).)*

---

## Verified Status & Performance (Vita3K `IMPL00001`)

| Metric | Pre-M5 Baseline (`1888c38`) | M5 Optimized (HEAD) |
|---|---:|---:|
| **OS Free LPDDR (`sys_lpddr`)** | `25 MB` | **`77 MB`** (+52 MB, 3.1×) |
| **OS Free CDRAM (`sys_cdram`)** | `4 MB` | **`48 MB`** (+44 MB, 12×) |
| **Newlib Heap Reservation / Peak Used** | `264 MB` | `224 MB` / **`98 MB` (Menu), `162 MB` (Ch 1-1)** |
| **Texture VRAM Saved (`>512px` downscale)** | `0 KB` | **`206,512 KB` (~201.7 MB)** across 63 textures (FBO `RenderTexture` preserved at 1× `960×544`) |
| **Main Menu Boot (Google Play Games)** | 8s timeout dialog + manual `CANCEL` | **Instant offline `SIGN_IN_REQUIRED` (~18s, 0 timeout, `60.4 FPS` release)** |
| **Chapter 1-1 (`L01S01.unity`) FPS** | 46–59 FPS | **51.6–56.8 FPS** (`42/42` shaders, `21/21` programs, 0 black bands / 0 corrupt geometry) |
| **Audio (`FMOD` → `sceAudioOut`)** | `24 kHz` stereo S16LE, live PCM | **`24 kHz` stereo S16LE, `nonzero=1635/2500`, `peak=14719`, `rms=6616`, `rc=0`** |
| **Guest Crashes / `invalid_access` / OOM** | Shadow-pass `active_write_fb->tex` NULL faults | **0 crashes, 0 `invalid_access`, 0 OOM** |

---

## Controls

Full PS Vita hardware controls and front touchscreen are mapped into Unity's native Android `InputDevice` (`"PS Vita Controller"`, 8 axes matching Implosion's `SHIELD 1P` profile) / `KeyEvent` / `MotionEvent` pipeline:

| PS Vita Input | Android Mapping (`SHIELD 1P`) | In-Game Action |
|---|---|---|
| **Left Stick** | `AXIS_X`, `AXIS_Y` (Unity axes `0, 1`) | Move Warmech |
| **Right Stick** | `AXIS_RX`, `AXIS_RY` (Unity axes `2, 3`) | Aim & fire ranged weapon |
| **D-Pad** | `AXIS_HAT_X/Y` (axes `4, 5`) + `DPAD_*` | Move / Menu navigation |
| **Square (`□`)** | `KEYCODE_BUTTON_X` (`joystick 1 button 2`) | Melee attack / `R + □` Skill 3 |
| **Cross (`×`)** | `KEYCODE_BUTTON_A` (`joystick 1 button 0`) | Dash / Dodge (gameplay) · Confirm (UI) |
| **Circle (`○`)** | `KEYCODE_BUTTON_B` (`joystick 1 button 1`) | Cancel / Back (UI) · `R + ○` Skill 1 |
| **Triangle (`△`)** | `KEYCODE_BUTTON_Y` (`joystick 1 button 3`) | `R + △` Skill 2 / UI `Y` |
| **L** | `KEYCODE_BUTTON_L1` (`joystick 1 button 4`) | Previous UI tab |
| **R** | `KEYCODE_BUTTON_R1` (`joystick 1 button 5`) | Hold for ARK Skills (`R + ○/△/□`) · Next UI tab |
| **START** | `KEYCODE_BUTTON_START` (`joystick 1 button 10`) | Pause menu |
| **SELECT** | `KEYCODE_BUTTON_SELECT` (`joystick 1 button 11`) | Back / Pause menu |
| **L + R + SELECT** | Loader shortcut (does not trigger Pause) | Toggle live FPS / Frame-Time / RAM HUD |
| **L + R + START** | Loader shortcut (cleanly releases held keys) | Open/close in-game **PS Vita Menu** (live toggle Unlock Full Version, Unlock All Stages/Warmechs, Unlock All Skills & Max Stats, No Skill Cooldown, No Skill Energy Cost, One Hit Kill, FPS HUD, 30/60 FPS cap — auto-saved to `config.ini`) |
| **Front Touchscreen** | Multi-touch `MotionEvent` (up to 4 pointers, 960×544) | Full touch UI & virtual controls |

---

## Prerequisites

### On PS Vita Hardware
1. **HENkaku / Ensō** custom firmware.
2. **`kubridge.skprx`** installed under `*KERNEL` in `ur0:tai/config.txt`.
3. **`libshacccg.suprx`** extracted to `ur0:data/libshacccg.suprx` (e.g., via ShaRKBR33D).
4. Legally owned Android **v1.5.6** (`versionCode 200463000`, `armeabi-v7a`) of `com.rayark.implosion` (APK + `main.200463000.com.rayark.implosion.obb`).

### On Vita3K (macOS / Linux / Windows)
- Vita3K with `libshacccg.suprx` installed in `ur0:/data/libshacccg.suprx` (Vita3K provides HLE `kubridge` automatically).

---

## Installation

1. **Install the VPK**:
   Install `build_vita/implosion_vita.vpk` (`Title ID: IMPL00001`) via VitaShell (PS Vita) or Vita3K (`File → Install .vpk`).

2. **Prepare Game Data in One Command (`tools/prepare_data.py`)**:
   Implosion Android v1.5.6 uses AppGuard runtime packing on `libil2cpp.so` and `global-metadata.dat`, and benefits greatly from converting the compressed OBB to a **100% STORED, 4 KB-aligned** ZIP32 archive. Run the all-in-one helper against your legally owned v1.5.6 Android files (pure Python 3 standard library):
   ```bash
   # From separate APK + OBB files:
   python3 tools/prepare_data.py \
     --apk     path/to/com.rayark.implosion.apk \
     --obb     path/to/main.200463000.com.rayark.implosion.obb \
     --out-dir out_vita_data/ \
     --write-config

   # Or directly from an .xapk archive:
   python3 tools/prepare_data.py --xapk path/to/implosion_1.5.6.xapk --out-dir out_vita_data/ --write-config
   ```
   The script verifies `v1.5.6` SHA-256 checksums, unpacks `libil2cpp.so` & `global-metadata.dat`, extracts `libmain.so` / `libunity.so` / `assets/bin/`, copies `com.rayark.implosion.apk`, and repacks the OBB to 100% STORED 4 KB-aligned (~6–7 s). Check the summary (and `repack_report.txt`) for `Clean OBB (0 omitted)` / `Entries omitted: 0` to confirm your OBB is intact (see [PATCHES.md](PATCHES.md) for SHA-256 checksums).
   *(Advanced users can still invoke `tools/unpack_appguard.py --apk-dir ... --out-dir ...` and `tools/repack_obb.py` individually.)*

3. **Copy Prepared Game Data (`out_vita_data/*`) to `ux0:data/implosion/`**:
   ```text
   ux0:data/implosion/
   ├── libmain.so                                   (verified from APK lib/armeabi-v7a/)
   ├── libunity.so                                  (verified from APK lib/armeabi-v7a/)
   ├── libil2cpp.so                                 (UNPACKED via AppGuard unpacker)
   ├── global-metadata.dat                          (DECRYPTED via AppGuard unpacker)
   ├── com.rayark.implosion.apk                     (APK copy)
   ├── assets/bin/                                  (extracted APK assets + decrypted metadata)
   ├── main.200463000.com.rayark.implosion.obb      (100% STORED, 4 KB-aligned OBB)
   └── config.ini                                   (optional; created if --write-config used)
   ```

4. **Save Data, Cache & Optional Performance Config (`config.ini`)**:
   - Persistent `PlayerPrefs`: `ux0:data/implosion/files/playerprefs.ini` (on a fresh install with no saved `QUALITY_SETTINGS` key, the shim seeds `i|QUALITY_SETTINGS=0` so **OPTIONS → Quality** defaults to **Low** (`840×476` 3D RT on the `960×544` display via `MatchDpi`) for higher PS Vita FPS; you can switch to **Medium** (`960×544`) in OPTIONS and your choice is persisted)
   - Compiled GXP shader cache: `ux0:data/implosion/shader_cache/` (auto-populated on first launch; subsequent launches achieve ~100% cache hit rate with ~200× faster shader loading; a boot/shader progress overlay is shown only during boot or loading transitions and never interrupts active gameplay)
   - Boot/runtime log: `ux0:data/implosion/boot.log` (includes 2-second `[PERF]` FPS/frame-time/RAM/VRAM telemetry)
   - Optional runtime tuning file `ux0:data/implosion/config.ini` (all keys optional):
     ```ini
     show_fps=0            # 1 to show live FPS/RAM HUD at launch (or toggle in-game with L+R+SELECT)
     render_scale=100      # 100 = 960x544 native (default), 75 = 720x408 Vita HW scaler, 67 = 640x368
     fps_cap=0             # 0 = unlocked/60Hz vsync, 30 = 30 FPS frame pacer
     max_tex_dim=512       # 256..1024 max 2D UI/HUD texture dimension
     max_3d_tex_dim=512    # 128..512 max mipmapped 3D scene texture dimension
     video_enabled=1       # 0 to force static menu fallback instead of SceAvPlayer
     unlock_full_version=0     # 0 = off by default (0 guest hooks); 1 = enable 3 offline IAPManager* hooks for L01S07+ without Google Play Billing
     unlock_all_progress=0     # 0 = off by default; 1 = unlock all Chapters, stages, Expert/Pilot VR & Warmechs immediately (testing/sandbox)
     unlock_all_skills_stats=0 # 0 = off by default; 1 = max Warmech Lv30 stats + 9,999,999 Credits & unlock all ARK skills/stat chips in ARK Shop
     no_skill_cooldown=0       # 0 = off by default; 1 = cast active skills with zero cooldown (no OVERHEAT wait)
     no_skill_energy_cost=0    # 0 = off by default; 1 = cast active skills without spending Rage energy (works even at 0 Rage)
     one_hit_kill=0            # 0 = off by default; 1 = kill enemies in one hit (Player & Allies strictly protected via LayerInfo)
     ```
     All six Trainer keys (`unlock_full_version`, `unlock_all_progress`, `unlock_all_skills_stats`, `no_skill_cooldown`, `no_skill_energy_cost`, `one_hit_kill`) default to `0`, so zero guest binary hooks are installed out of the box. Because PS Vita has no Google Play Billing service to purchase or restore the full campaign offline, setting `unlock_full_version=1` unlocks the Android Trial wall past `L01S06`; `unlock_all_progress=1` opens all Chapters (`1–4`, `J`), Extra Pilot VR missions, difficulty toggles, and `Avalon`/`Crimson`/`Jonathan` immediately; `unlock_all_skills_stats=1` maxes all unlocked Warmechs to Level 30 (max base stats) with 9,999,999 Credits and grants/equips top-tier ARK & Lv3 Retrofit skills; `no_skill_cooldown=1` and `no_skill_energy_cost=1` remove skill cooldown and Rage cost; and `one_hit_kill=1` enables one-hit enemy kills while strictly protecting the Player and Allies. All options can also be toggled live in-game via `L + R + START`.

---

## Building from Source

Requires [VitaSDK](https://vitasdk.org/) (`VITASDK=~/vitasdk`), CMake ≥ 3.16, and Python 3.

```bash
export VITASDK="$HOME/vitasdk"

# 1. Clone & build kubridge stubs + vitaGL (with SAFE_DRAW=1 SAFE_UNIFORMS=1 HAVE_SHADER_CACHE=1)
./tools/setup_deps.sh

# 2. Configure & build release VPK (IMPL_TEST_HARNESS=OFF by default)
cmake -B build_vita -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake"
cmake --build build_vita -j8
# Outputs: build_vita/implosion_vita.self and build_vita/implosion_vita.vpk
```

### Headless Test Harness (Test Builds Only)
Test builds compiled with `-DIMPL_TEST_HARNESS=ON` (isolated in `build_vita_test/`) enable `ux0:data/implosion/replay.txt` input scripting and in-eboot `glReadPixels` → PPM framebuffer capture (`ux0:data/implosion/cap/*.ppm`, with background window-only `screencapture -x -o -l <CGWindowID>` fallback on macOS Vita3K MoltenVK), driven by `tools/vita3k_capture.sh`, `tools/vita3k_interactive.sh`, and `tools/vita3k_play_ch1.sh` using background-only hidden Vita3K (`open -g -j -n`). Release builds (`build_vita/`, `IMPL_TEST_HARNESS=OFF`) compile out all test harness code.

---

## Known Limitations

- **Offline-Only Mode**: Google Play Games (`HelperFragment.fetchToken` / `PendingResult.setResultCallback`), Firebase, and In-App Purchase (`com.coresdk.iapnative`) are stubbed offline (`CommonStatusCodes.SIGN_IN_REQUIRED = 4`), so cloud saves, leaderboards, and IAP are disabled.
- **Video Playback (`EasyMovieTexture` → `SceAvPlayer`)**: Menu background (`titlescreen.mp4`) and cutscenes decode via PS Vita hardware `SceAvPlayer` directly from the uncompressed (STORED) entries inside the OBB, or from optional Vita-optimized `512×288` H.264 Baseline L3.0 MP4s generated into `ux0:data/implosion/movie_vita/` using `python3 tools/transcode_movies.py --obb <obb> --out-dir <movie_vita> [--all]`. A static fallback frame (`titlescreen_bg.vbg`) prevents a black menu if `SceAvPlayer` is unavailable.
- **Real-Time Shadows**: GLSL ES 3.00 `sampler2DShadow` lookups are translated to `1.0` (unshadowed) and depth-only shadow-map FBOs receive a shared 64×64 dummy color attachment to satisfy `vitaGL`'s color-attachment requirement.
- **Corrupted / Re-compressed Upstream `.xapk` OBB Warning**: Some unofficial `.xapk` mirrors of v1.5.6 ship a `main.200463000.com.rayark.implosion.obb` whose entries were re-compressed with **Deflate** (7,851/8,034 entries, causing very slow CPU decompression on PS Vita) and contain corrupted entries (66 unrecoverable Deflate entries + 3 MP4s with CRC mismatch). Run the included repacker to convert the OBB to a **100% STORED, 4 KB-aligned** ZIP32 archive (`~2.88 GiB`) before copying to `ux0:data/implosion/`:
  ```bash
  python3 tools/repack_obb.py \
    --src path/to/main.200463000.com.rayark.implosion.obb \
    --dst out_vita_obb/main.200463000.com.rayark.implosion.obb \
    --align 4096 --report out_vita_obb/repack_report.txt
  ```
  `tools/repack_obb.py` omits unrecoverable corrupted entries transparently (never fabricates data); corrupted entries can **only** be restored by starting from a clean, intact official Google Play OBB.

---

## ❤️ Support the Project

If you enjoy my work and would like to support future game ports,
consider buying me a coffee. Donations are completely optional
and greatly appreciated!

[![Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/quangnhat99905)

## Credits & Third-Party Licenses

- **`so_loader` / `vitaGL`** by [Rinnegatamante](https://github.com/Rinnegatamante/vitaGL) — MIT License.
- **`FalsoJNI`** by [v-atamanenko](https://github.com/v-atamanenko/FalsoJNI) — MIT License (`third_party/falso_jni/`).
- **`kubridge`** by TheOfficialFloW & [bythos14](https://github.com/bythos14/kubridge) — GPL-3.0 License.
- **Implosion: Never Lose Hope** © Rayark Inc. All rights reserved.
