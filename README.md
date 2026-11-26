# Implosion: Never Lose Hope — PS Vita Port (`IMPL00001`)

An Android → PS Vita loader port of **Implosion: Never Lose Hope** (Rayark, Android v1.5.6, `versionCode 200463000`, Unity `2018.4.14f1` IL2CPP) using `so_loader` + `vitaGL` + `FalsoJNI` + `kubridge`.

> **Legal Notice**: This repository contains **zero copyrighted game assets, binaries, or rewritten game logic**. It consists solely of platform shims (Bionic/POSIX, EGL/GLES3 + GLSL ES 3.00→1.00 translator, FMOD→`sceAudioOut`, PS Vita input→Android `InputEvent`, persistent `PlayerPrefs`, and offline Android/Google Play/Firebase/IAP/video JNI shims) plus a static unpack tool for legally owned v1.5.6 Android game files.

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

2. **Extract & Statically Unpack Android v1.5.6 Assets**:
   Implosion Android v1.5.6 uses AppGuard runtime packing on `libil2cpp.so` and `global-metadata.dat`. Run the included static unpacker against your extracted APK contents:
   ```bash
   python3 tools/unpack_appguard.py \
     --libil2cpp path/to/extracted/lib/armeabi-v7a/libil2cpp.so \
     --metadata  path/to/extracted/assets/bin/Data/Managed/Metadata/global-metadata.dat \
     --out-dir   out_unpacked/
   ```
   Expected SHA-256 checksums of unpacked files are documented in [PATCHES.md](PATCHES.md).

3. **Copy Game Data to `ux0:data/implosion/`**:
   ```text
   ux0:data/implosion/
   ├── libmain.so                                   (from APK lib/armeabi-v7a/)
   ├── libunity.so                                  (from APK lib/armeabi-v7a/)
   ├── libil2cpp.so                                 (UNPACKED via tools/unpack_appguard.py)
   ├── global-metadata.dat                          (DECRYPTED via tools/unpack_appguard.py)
   └── main.200463000.com.rayark.implosion.obb      (from Android/obb/com.rayark.implosion/)
   ```

4. **Save Data, Cache & Optional Performance Config (`config.ini`)**:
   - Persistent `PlayerPrefs`: `ux0:data/implosion/files/playerprefs.ini` (on a fresh install with no saved `QUALITY_SETTINGS` key, the shim seeds `i|QUALITY_SETTINGS=0` so **OPTIONS → Quality** defaults to **Low** (`628×356` via Implosion's `MatchDpi` at `285 DPI`); switching to **Medium** (`1`, `720×408` native Vita hardware scaling) in OPTIONS is persisted and never overwritten)
   - Compiled GXP shader cache: `ux0:data/implosion/shader_cache/` (auto-populated on first launch; subsequent launches achieve ~100% cache hit rate with ~200× faster shader loading; a boot/shader progress overlay is shown while loading/compiling)
   - Boot/runtime log: `ux0:data/implosion/boot.log` (includes 2-second `[PERF]` FPS/frame-time/RAM/VRAM telemetry)
   - Optional runtime tuning file `ux0:data/implosion/config.ini` (all keys optional):
     ```ini
     show_fps=0         # 1 to show live FPS/RAM HUD at launch (or toggle in-game with L+R+SELECT)
     render_scale=75    # 100 = 960x544 native, 75 = 720x408 Vita HW scaler (default, -44% pixels), 67 = 640x368
     fps_cap=0          # 0 = unlocked/60Hz vsync, 30 = 30 FPS frame pacer
     max_tex_dim=512    # 256..1024 max 2D UI/HUD texture dimension
     max_3d_tex_dim=256 # 128..512 max mipmapped 3D scene texture dimension (default 256 cuts VRAM ~50%)
     video_enabled=1    # 0 to force static menu fallback instead of SceAvPlayer
     ```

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

## Credits & Third-Party Licenses

- **`so_loader` / `vitaGL`** by [Rinnegatamante](https://github.com/Rinnegatamante/vitaGL) — MIT License.
- **`FalsoJNI`** by [v-atamanenko](https://github.com/v-atamanenko/FalsoJNI) — MIT License (`third_party/falso_jni/`).
- **`kubridge`** by TheOfficialFloW & [bythos14](https://github.com/bythos14/kubridge) — GPL-3.0 License.
- **Implosion: Never Lose Hope** © Rayark Inc. All rights reserved.
