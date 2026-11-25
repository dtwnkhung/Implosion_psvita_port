# Implosion: Never Lose Hope → PS Vita — Progress

## Milestone Status

| Milestone | Status | Notes |
|---|---|---|
| **M0 – Feasibility Gate** | **DONE (`GO`)** | AppGuard statically reversed (`libil2cpp.so` + `global-metadata.dat` 100% unpacked/decrypted), 406 unique imports inventoried, ARMv7 soft-float ABI confirmed, GLES3-only shaders & ASTC fallback characterized, Vita3K `kubridge` + `libshacccg.suprx` verified. Report: [analysis/M0_FEASIBILITY.md](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/M0_FEASIBILITY.md). Tag: `m0-done`. |
| **M1 – Loader Boot** | **DONE** | CMake VitaSDK loader (`implosion_vita.self` / `IMPL00001`), `so_util` + `kubridge`, `FalsoJNI` (softfp `pcs("aapcs")` + `fjni_cur_this` + `HandlerThread` Choreographer dispatch), full Bionic/pthread/futex/dlfcn/POSIX I/O/EGL/GLES3/NDK shims. Boots Unity 2018.4.14f1 + IL2CPP (44 assemblies, 8,121 types) + `level0` + `sharedassets0.assets` + OBB open, compiles & links 4 `#version 300 es` shaders, renders 600+ frames at 60 FPS with 0 crashes in Vita3K (`IMPL00001`). Evidence: [analysis/verify/m1_vita3k_boot.log](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m1_vita3k_boot.log). Tag: `m1-done`. |
| **M2 – Render** | **DONE** | Built `#version 300 es` → GLSL ES 1.00 translator (`src/reimpl/glsl3_to_100.{h,c}`), `GL_COPY_WRITE_BUFFER`/`GL_COPY_READ_BUFFER` VBO/IBO emulation, deferred `glBindAttribLocation` replay before `glLinkProgram`, GLES3 `GL_TEXTURE_SWIZZLE_R/G/B/A` + 1/2/3-channel → RGBA8 upload conversion for crisp fonts, `HAVE_SHADER_CACHE=1` (`ux0:data/implosion/shader_cache`, <1 ms warm shader link), 264 MB newlib heap + tuned vitaGL pools (`circular=8MB, legacy=1MB, ram=32MB, cdram=108MB, phycont=24MB`), `Bundle.getString("unity.build-id")` OBB verification + `Class.forName`/`ReflectionHelper` + offline `libFirebase` SDK shim. Verified 960×544 crisp rendering of Rayark splash & `menu.unity` UI at locked 60.0–60.4 FPS (`10 shaders / 5 progs`, `free_lpddr=25MB, free_cdram=4MB`, 0 crashes). Evidence: [analysis/verify/m2_splash.png](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m2_splash.png), [analysis/verify/m2_menu_dialog.png](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m2_menu_dialog.png). Tag: `m2-done`. |
| **M3 – Data & Audio** | **IN PROGRESS** | Verify OBB zip streaming across scenes, implement FMOD/OpenSLES → `sceAudioOut`, handle `BlueDoveMediaRender`/VideoPlayer cutscenes cleanly. |
| **M4 – Input & Save** | PENDING | Map PS Vita dual-stick + buttons + touch to Unity `nativeInjectEvent` (or documented hook), verify persistent save in `ux0:data/implosion/files/`. |
| **M5 – Polish & VPK** | PENDING | Play through Chapter 1 on Vita3K, tune RAM/FPS/shader cache/resolution scale, package final VPK + `README.md`. |

## Verification Log

- **M0** (`m0-done`):
  - [analysis/M0_FEASIBILITY.md](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/M0_FEASIBILITY.md)
  - [analysis/rea/m0_evidence.json](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/rea/m0_evidence.json)
  - [tools/unpack_appguard.py](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/tools/unpack_appguard.py) verified exact SHA-256 round-trip on `libil2cpp.so` (`a0dde0adc78d914e2397f0091a354b8694080d40c6b2b4a516ab88e05b474d2a`) and `global-metadata.dat`.
- **M1** (`m1-done`):
  - [analysis/verify/m1_vita3k_boot.log](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m1_vita3k_boot.log): Unity 2018.4.14f1 IL2CPP boots cleanly in Vita3K (`IMPL00001`), opens `main.200463000.com.rayark.implosion.obb`, compiles 4 shaders, runs 600+ `nativeRender` frames at 60 FPS with 0 unresolved symbols, 0 invalid accesses, and 0 crashes. Free RAM before render loop: `lpddr=117 MB, cdram=12 MB, phycont=10 MB`.

- **M2** (`m2-done`):
  - [analysis/verify/m2_splash.png](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m2_splash.png) + [analysis/verify/m2_splash.log](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m2_splash.log): Crisp 960×544 Rayark Games splash rendered by Unity 2018.4.14f1 IL2CPP via `vitaGL` + `SceShaccCg` (`prog=1..2`, `compile_status=1`, 60+ FPS).
  - [analysis/verify/m2_menu_dialog.png](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m2_menu_dialog.png) + [analysis/verify/m2_menu_dialog.log](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m2_menu_dialog.log): Automatic scene progression `intro.unity` → `trailer.unity` → `menu.unity` streaming from the 2 GB OBB; renders Implosion sci-fi dialog with anti-aliased fonts (`GL_TEXTURE_SWIZZLE` emulation), warm shader cache (<1 ms link for `prog=3..5`), locked `60.0–60.4 FPS` across 960 swaps (`free_lpddr=25MB, free_cdram=4MB`), 0 crashes.

## Trạng thái tạm dừng

*(Đang tiếp tục sang M3 — sẽ cập nhật chi tiết trước khi kết thúc lượt.)*
