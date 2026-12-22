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

---

## Controls

Full PS Vita controls and front touchscreen are supported:

| PS Vita Input | In-Game Action |
|---|---|
| **Left Stick** | Move Warmech |
| **Right Stick** | Aim & fire ranged weapon |
| **D-Pad** | Move / Menu navigation |
| **Square (`□`)** | Melee attack / `R + □` Skill 3 |
| **Cross (`×`)** | Dash / Dodge (gameplay) · Confirm (UI) |
| **Circle (`○`)** | Cancel / Back (UI) · `R + ○` Skill 1 |
| **Triangle (`△`)** | `R + △` Skill 2 |
| **L** | Previous UI tab |
| **R** | Hold for ARK Skills (`R + ○/△/□`) · Next UI tab |
| **START** | Pause menu |
| **SELECT** | Back / Pause menu |
| **L + R + SELECT** | Toggle live FPS / Frame-Time / RAM HUD |
| **L + R + START** | Open/close in-game **PS Vita Menu** (Trainer options, FPS HUD, 30/60 FPS cap, port loading screens — auto-saved to `config.ini`) |
| **Front Touchscreen** | Full multi-touch UI & virtual controls |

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
   Download `implosion_vita.vpk` (`Title ID: IMPL00001`) from [Releases](https://github.com/dtwnkhung/Implosion_psvita_port/releases) (or use `build_vita/implosion_vita.vpk` if building from source) and install it via VitaShell (PS Vita) or Vita3K (`File → Install .vpk`).

2. **Prepare Game Data in One Command (`tools/prepare_data.py`)**:
   Implosion Android v1.5.6 uses AppGuard runtime packing on `libil2cpp.so` and `global-metadata.dat`, and benefits greatly from converting the compressed OBB to a **100% STORED, 4 KB-aligned** ZIP32 archive. Run the all-in-one helper against your legally owned v1.5.6 Android files. Install FFmpeg (with libx264) and Python Pillow first; the movie step needs them, the rest is pure Python 3 standard library:
   ```bash
   # From separate APK + OBB files:
   python3 tools/prepare_data.py \
     --apk     path/to/com.rayark.implosion.apk \
     --obb     path/to/main.200463000.com.rayark.implosion.obb \
     --out-dir out_vita_data/ \
     --transcode-movies all \
     --write-config

   # Or directly from an .xapk archive:
   python3 tools/prepare_data.py --xapk path/to/implosion_1.5.6.xapk --out-dir out_vita_data/ --transcode-movies all --write-config
   ```
   The script verifies `v1.5.6` SHA-256 checksums, unpacks `libil2cpp.so` & `global-metadata.dat`, extracts `libmain.so` / `libunity.so` / `assets/bin/`, copies `com.rayark.implosion.apk`, and repacks the OBB to 100% STORED 4 KB-aligned (~6–7 s, not counting movie transcoding). Check the summary for `Clean OBB (0 omitted)` to confirm your OBB is intact.
   *(Advanced users can still invoke `tools/unpack_appguard.py --apk-dir ... --out-dir ...` and `tools/repack_obb.py` individually.)*

   **Cutscenes** require transcoded MP4s, which `--transcode-movies all` writes to `out_vita_data/movie_vita/`. If FFmpeg or Pillow is missing, the script only prints a warning and finishes without them. To create or redo the movies on their own, run the following; without `--all` it prepares only the title and its static fallback.
   ```bash
   python3 tools/transcode_movies.py --obb out_vita_data/main.200463000.com.rayark.implosion.obb --out-dir out_vita_data/movie_vita --all
   ```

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
   ├── movie_vita/movie/                            (titlescreen.mp4, english/L01S01.mp4, etc.)
   ├── movie_vita/titlescreen_bg.vbg                (static fallback)
   └── config.ini                                   (optional; created if --write-config used)
   ```

4. **Save Data, Cache & Optional Performance Config (`config.ini`)**:
   - Persistent `PlayerPrefs`: `ux0:data/implosion/files/playerprefs.ini` (on a fresh install with no saved `QUALITY_SETTINGS` key, the shim seeds `i|QUALITY_SETTINGS=0` so **OPTIONS → Quality** defaults to **Low** (`840×476` 3D RT on the `960×544` display via `MatchDpi`) for higher PS Vita FPS; you can switch to **Medium** (`960×544`) in OPTIONS and your choice is persisted)
   - Compiled GXP shader cache: `ux0:data/implosion/shader_cache/` (auto-populated on first launch for much faster subsequent loads)
   - Optional runtime tuning file `ux0:data/implosion/config.ini` (all keys optional):
     ```ini
     show_fps=0                # 1 to show live FPS/RAM HUD at launch (or toggle in-game with L+R+SELECT)
     render_scale=100          # 100 = 960x544 native (default), 75 = 720x408 Vita HW scaler, 67 = 640x368
     fps_cap=0                 # 0 = unlocked/60Hz vsync, 30 = 30 FPS frame pacer
     max_tex_dim=512           # 256..1024 max 2D UI/HUD texture dimension
     max_3d_tex_dim=512        # 128..512 max mipmapped 3D scene texture dimension
     video_enabled=1           # 0 to force static menu fallback instead of SceAvPlayer
     loading_overlay=1         # 0 to hide the port's in-game loading / shader-compile banners
     boot_screen=1             # 0 to show a plain black screen while the port boots
     unlock_all_progress=0     # 1 to unlock all Chapters, stages, Expert/Pilot VR & Warmechs
     unlock_all_skills_stats=0 # 1 to max Warmech Lv30 stats + 9,999,999 Credits & unlock/equip all ARK skills
     no_skill_cooldown=0       # 1 to cast active skills with zero cooldown
     no_skill_energy_cost=0    # 1 to cast active skills without spending Rage energy (works at 0 Rage)
     one_hit_kill=0            # 1 to kill enemies in one hit (Player & Allies protected)
     ```
     The Trainer options can be toggled live in-game via `L + R + START`.
     The same menu has **Port Loading Banner** and **Port Boot Screen** switches (both ON by default); the boot screen change applies from the next launch.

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

---

## Known Limitations

- **Offline-Only Mode**: Google Play Games, Firebase, and In-App Purchases are stubbed offline, so cloud saves, leaderboards, and online store purchases are unavailable.
- **Video Playback** uses SceAvPlayer. Without `movie_vita/` the original 720p title movie usually fails to decode on real hardware (the menu shows a static background with music only) and cutscenes are skipped. Keep the language subdirectories under `ux0:data/implosion/movie_vita/movie/`. For playback reports, save `ux0:data/implosion/boot.log` before relaunching.
- **Real-Time Shadows**: Dynamic shadow-map lookups are disabled due to `vitaGL` shader/FBO limitations.
- **OBB Integrity**: Always use a clean, official v1.5.6 OBB — some unofficial `.xapk` mirrors contain re-compressed or corrupted OBB entries.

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
