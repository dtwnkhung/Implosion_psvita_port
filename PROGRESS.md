# Implosion: Never Lose Hope → PS Vita — Progress

## Milestone Status

| Milestone | Status | Notes |
|---|---|---|
| **M0 – Feasibility Gate** | **DONE (`GO`)** | AppGuard statically reversed (`libil2cpp.so` + `global-metadata.dat` 100% unpacked/decrypted), 406 unique imports inventoried, ARMv7 soft-float ABI confirmed, GLES3-only shaders & ASTC fallback characterized, Vita3K `kubridge` + `libshacccg.suprx` verified. Report: [analysis/M0_FEASIBILITY.md](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/M0_FEASIBILITY.md). Tag: `m0-done`. |
| **M1 – Loader Boot** | **DONE** | CMake VitaSDK loader (`implosion_vita.self` / `IMPL00001`), `so_util` + `kubridge`, `FalsoJNI` (softfp `pcs("aapcs")` + `fjni_cur_this` + `HandlerThread` Choreographer dispatch), full Bionic/pthread/futex/dlfcn/POSIX I/O/EGL/GLES3/NDK shims. Boots Unity 2018.4.14f1 + IL2CPP (44 assemblies, 8,121 types) + `level0` + `sharedassets0.assets` + OBB open, compiles & links 4 `#version 300 es` shaders, renders 600+ frames at 60 FPS with 0 crashes in Vita3K (`IMPL00001`). Evidence: [analysis/verify/m1_vita3k_boot.log](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m1_vita3k_boot.log). Tag: `m1-done`. |
| **M2 – Render** | **IN PROGRESS** | Verify actual framebuffer output (960×544 Rayark splash / title screen), audit & fix `#version 300 es` GLSL→Cg translation edge cases, add FPS/RAM telemetry overlay & shader cache, capture Vita3K screenshots + logs in `analysis/verify/m2_*`. |
| **M3 – Data & Audio** | PENDING | Verify OBB zip streaming across scenes, implement FMOD/OpenSLES → `sceAudioOut`, handle VideoPlayer/cutscenes cleanly. |
| **M4 – Input & Save** | PENDING | Map PS Vita dual-stick + buttons + touch to Unity `nativeInjectEvent` (or documented hook), verify persistent save in `ux0:data/implosion/files/`. |
| **M5 – Polish & VPK** | PENDING | Play through Chapter 1 on Vita3K, tune RAM/FPS/shader cache/resolution scale, package final VPK + `README.md`. |

## Verification Log

- **M0** (`m0-done`):
  - [analysis/M0_FEASIBILITY.md](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/M0_FEASIBILITY.md)
  - [analysis/rea/m0_evidence.json](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/rea/m0_evidence.json)
  - [tools/unpack_appguard.py](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/tools/unpack_appguard.py) verified exact SHA-256 round-trip on `libil2cpp.so` (`a0dde0adc78d914e2397f0091a354b8694080d40c6b2b4a516ab88e05b474d2a`) and `global-metadata.dat`.
- **M1** (`m1-done`):
  - [analysis/verify/m1_vita3k_boot.log](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m1_vita3k_boot.log): Unity 2018.4.14f1 IL2CPP boots cleanly in Vita3K (`IMPL00001`), opens `main.200463000.com.rayark.implosion.obb`, compiles 4 shaders, runs 600+ `nativeRender` frames at 60 FPS with 0 unresolved symbols, 0 invalid accesses, and 0 crashes. Free RAM before render loop: `lpddr=117 MB, cdram=12 MB, phycont=10 MB`.

## Trạng thái tạm dừng

*(Đang tiếp tục sang M2 — sẽ cập nhật chi tiết trước khi kết thúc lượt.)*
