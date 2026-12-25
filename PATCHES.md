# PATCHES.md — Version Lock & Guest Binary Hooks Registry

> **Rule**: Never rewrite or fabricate game logic. Only platform shims (bionic, JNI, EGL/GLES, OpenSL/FMOD, I/O, input) are permitted. Any patch/hook into `libunity.so` or `libil2cpp.so` MUST be documented below with exact version-locked binary hash, method name (Il2CppDumper / REA), file/virtual offset, preimage bytes, reason, and original behavior.

## Target Version Lock (Android v1.5.6, versionCode `200463000`)

| Artifact | Size (bytes) | SHA-256 |
|---|---:|---|
| `libmain.so` (armeabi-v7a) | 22,476 | `b40170e1d29e3e2a020acbdf2d4a6ecb801e53962a79ec93de24d8ca996ebf87` |
| `libunity.so` (armeabi-v7a) | 13,923,948 | `7fc3e4ae6b0e7f0a9568b4dbf8aa512dd1d18a84f688fca6dd5bd9506bac889d` |
| `libil2cpp.so` (armeabi-v7a, packed) | 28,234,912 | `4e3276789ea4315bc865a036e4160093e148aa73aed01ad75717b475a1b794db` |
| `libil2cpp.so` (armeabi-v7a, unpacked) | 28,234,912 | `a0dde0adc78d914e2397f0091a354b8694080d40c6b2b4a516ab88e05b474d2a` |
| `global-metadata.dat` (encrypted) | 7,647,076 | `42e6bc2d3f5633127b74cd7ddfdc6cf7fe06b6c208b3987391a7b6be1e471a7c` |
| `global-metadata.dat` (decrypted) | 7,647,076 | `c801fb54186503c71f1ce5a3ca118bb535d0569f66baace1c11fbec76432bdb9` |

## Loader-Level Unpacking (Non-Gameplay)

### P0: AppGuard Static Unpack of `libil2cpp.so` and `global-metadata.dat`
- **Target**: `libil2cpp.so` (packed SHA-256 `4e327678...`), `global-metadata.dat` (encrypted SHA-256 `42e6bc2d...`)
- **Offset / Mechanism**:
  - `libil2cpp.so`: AppGuard `DT_INIT` stub at `0x01b9663c` (file `0x1aec63c`) performs UCL NRV2E decompression (`0x25a6e0`, `0x19491a` → `0x500000`), 32-bit XOR `0x01221b20` over `0x75a6e0..0x197c200`, restores 626 relocated words and 445 `.rel.plt` entries, and restores `PT_DYNAMIC` to vaddr `0x01a59eec` (file `0x01a58eec`).
  - `global-metadata.dat`: `libAppGuard.so` @ `0x66efc..0x67134` decrypts bytes `0..0x1FFFF` with RC4 (16-byte static key `85f792591090f66ce10cb6acb79dde2c` from `0xa06a0`/`0xa06b0`) and bytes `0x20000..EOF` with `XOR 0xAA`.
- **Reason**: `libAppGuard.so` uses raw Linux ARM `svc` syscalls (`open`/`mmap2`/`mprotect`/`cacheflush`) and Dalvik/ART hooks incompatible with PS Vita. Replicating the exact AppGuard unpack algorithm statically reproduces the byte-identical original Unity `libil2cpp.so` and `global-metadata.dat` without touching any game code.
- **Original behavior**: Performed at Android runtime by `libil2cpp.so` `DT_INIT` and `libAppGuard.so` `read/mmap` hooks.
- **Tool**: [tools/unpack_appguard.py](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/tools/unpack_appguard.py)

## Game / Engine Runtime Hooks

**M0–M10 had 0 guest binary hooks. The 25 version-locked, preimage-verified runtime hooks in [src/loader/unlock_hooks.c](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/src/loader/unlock_hooks.c) (in-memory only via `so_util` `hook_addr`; on-disk `libil2cpp.so` remains unmodified) are opt-in via `ux0:data/implosion/config.ini` and all three groups are disabled (`0`) by default:**
- `unlock_full_version=1` enables the 3 `IAPManager*` offline Full Version hooks (`0x004b34e0`, `0x004b3690`, `0x004b3ea0`).
- `unlock_all_progress=1` enables the 12 progression & Warmech hooks (`GameDataManager`, `UIMissionPresenter`, `UIExtraPresenter`, `UserProfile`, `UITitleScreenPresenter`).
- `unlock_all_skills_stats=1` enables the 2 shared `UserProfile` hooks and 10 stats/Credits/ARK Shop hooks (`UserProfile.GetWarmech`/`get_Money` maxing all unlocked Warmechs to Level 30 / max base stats + 9,999,999 Credits, plus 8 `UIStatusEnhancementHybridPresenter` / `EnhancementInventory` hooks unlocking all ARK skills & stat modules in the ARK Shop with 999 inventory slots).

Target binary: `libil2cpp.so` (unpacked v1.5.6, SHA-256 `a0dde0adc78d914e2397f0091a354b8694080d40c6b2b4a516ab88e05b474d2a`, `PT_LOAD[0]` `vaddr == file_offset`). Each hook verifies the exact 8-byte ARM preimage before patching.

| Symbol (global-metadata v24) | VA / File Offset | Preimage (8B LE) | Hook Behavior | Original Behavior & Reason |
|---|---:|---|---|---|
| `IAPManager.get_IsFullVersion` | `0x004b34e0` | `704c2de9 10b08de2` | Return `1` (`true`) | Reads `IIAPManagerImpl.get_IsFullVersion`; offline Vita port has no Google Play Billing so Trial chapters/stages must not be paywalled. |
| `IAPManagerTrial.Awake` | `0x004b3690` | `30482de9 08b08de2` | Set `[self+21]=1`, return | Starts `_Initialize` -> `UM_AndroidInAppClient.ConnectToService` (Google Play Billing JNI, causing boot `NullReferenceException` offline). |
| `IAPManagerTrial.get_IsFullVersion` | `0x004b3ea0` | `1500d0e5 1eff2fe1` | Set `[self+21]=1`, return `1` | `ldrb r0, [r0, #21]; bx lr`; unlocks Trial-gated stages (`L01S07+`, Chapters 2–4, Expert difficulty toggle). |
| `GameDataManager.IsChapterUnlocked` | `0x00473c90` | `f04b2de9 18b08de2` | Return `1` (`true`) | Only Ch1 is unlocked until prior chapter's final stage has a rank (`HasAnyRank`); ensures all Chapters 1–4 & J are directly accessible. |
| `GameDataManager._CheckJonathanUnlocked` | `0x00473ea0` | `104c2de9 08b08de2` | Return `1` (`true`) | Requires `GetMissionRecord(prev).HasAnyRank()`; ensures Chapter J is never progression-locked. |
| `UIMissionPresenter._GetFirstLockedMissionID` | `0x00561fc4` | `f04d2de9 18b08de2` | Return `last_mission.id + 1` (or `len + 1`) | Loops `records` stopping at first `!HasAnyRank()`; returning `last.id + 1` matches the all-stages-cleared state without forging fake save ranks. |
| `UIExtraPresenter.CheckExpertLocked` | `0x00553b34` | `104c2de9 08b08de2` | Return `0` (`false`) | Locks Expert mode until Normal story clear (`HasAnyRank`); ensures Expert missions are unrestricted. |
| `UIExtraPresenter.CheckPilotLocked` | `0x00553bd4` | `104c2de9 08b08de2` | Return `0` (`false`) | Locks Pilot Program VR (`P01..P03`) until `L01S08` clear; ensures Pilot VR stages are unrestricted. |
| `UserProfile.IsJonathanUnlocked` (trampoline) | `0x0099c174` | `104c2de9 08b08de2` | If `!orig(p)` call `InjectJonathan(p)` (`0x0099c1e0`); return `1` | Checks `GetWarmech("jonathan") != null`; safely injects playable Jonathan Warmech once if absent so selecting him/Ch J never NPEs. |
| `UserProfile.IsCrimsonUnlocked` (trampoline) | `0x0099cafc` | `104c2de9 08b08de2` | If `!orig(p)` call `InjectCrimson(p)` (`0x0099ccc4`); return `1` | Checks `GetWarmech("crimson") != null`; safely injects playable Crimson Warmech once if absent so selecting it never NPEs. |
| `UserProfile.IsWarmechUnlocked` (trampoline) | `0x0099cae4` | `00482de9 0db0a0e1` | If `!orig(p,id)` ensure Jonathan/Crimson injected & retry | Checks `GetWarmech(id) != null`; ensures bonus Warmechs exist before `UIWarmechSelectionPage` / `UIWarmechTogglePage` queries them. |
| `UserProfile.CreateInitialProfile` (trampoline) | `0x0099b8e8` | `f04d2de9 18b08de2` | Call `orig(m)`, inject Jonathan & Crimson if missing, return profile | Fresh profiles only seed Avalon into `WarmechRecords`; injects Crimson & Jonathan immediately so `UIWarmechSelectionPresenter.ComputeViewModels` (`FindIndex`) sees all 3 Warmechs unlocked even before entering Campaign. |
| `UserProfile.OnDeserializedMethod` (trampoline) | `0x0099bf00` | `30482de9 08b08de2` | Call `orig(p,...)`, inject Jonathan & Crimson if missing | On existing saves without Ch3/Badge Warmech records, only injects Jonathan after `L01S01`; ensures Crimson & Jonathan are also injected upon save load. |
| `UserProfile.get_IsExpertModeOn` | `0x0099d4a4` | `104c2de9 08b08de2` | Return `1` (`true`) | Requires `GetMissionRecord("L04S10").HasAnyRank()`; ensures Campaign Expert difficulty toggle works without clearing Chapter 4 first. |
| `UITitleScreenPresenter._PasssedFirstMission` | `0x0045a008` | `f04b2de9 18b08de2` | Return `1` (`true`) | Checks `GetMissionRecord("L01S01").HasAnyRank()`; returning `1` lets `CAMPAIGN` open World Map (Chapters 1–4) immediately on fresh saves instead of forcing `L01S01` first. |
| `UserProfile.GetWarmech` (trampoline) | `0x0099c8f4` | `704c2de9 10b08de2` | Once per profile, max all Warmechs to Lv30 & Credits to `9,999,999`, then call `orig` | Ensures existing saves loaded via XML/binary deserialization immediately receive Lv30 base stats & max Credits on first Warmech query. |
| `UserProfile.get_Money` (trampoline) | `0x0099d16c` | `104c2de9 08b08de2` | Once per profile, max all Warmechs to Lv30 & Credits to `9,999,999`, then call `orig` | Ensures Credits and Warmech Lv30 stats are applied on first currency query too. |
| `UIStatusEnhancementHybridPresenter.<_DisplayShopOnSelectionListView>m__2` | `0x004e38f8` | `30482de9 08b08de2` | Return `1` (`true`) | Checks `entry.ShopQuota > 0`; returning `1` exposes every ARK skill (Lambda) and stat module (Alpha/Beta/Gamma) in `EnhancementAtlas` in the ARK Shop (including drop-only / badge-only items). |
| `UIStatusEnhancementHybridPresenter._FilterEnhancementEntryListByLevel` | `0x004e2cb0` | `f0482de9 10b08de2` | Return `arg1` (`list`) unmodified | Filters out shop ARKs above current Warmech level; returning `list` removes level gating in the ARK Shop. |
| `UIStatusEnhancementHybridPresenter._IsWarmechLevelSufficientToEquipEnhancement` | `0x004e281c` | `704c2de9 10b08de2` | Return `1` (`true`) | Checks Warmech level against `entry.requiredLevel`; returning `1` allows equipping any unlocked skill or stat module. |
| `UIStatusEnhancementHybridPresenter._IsUserCurrencySufficientToBuyEnhancement` | `0x004e2ec8` | `f04d2de9 18b08de2` | Return `1` (`true`) | Checks user Credits against ARK cost; returning `1` ensures all shop items remain purchasable. |
| `EnhancementInventory.GetMaxInventorySpaceByType` | `0x005bbf24` | `0010a0e3 050050e3` | Return `999` (`slot < 5`), else `0` | Hardcoded `64` slots per ARK type; raising to `999` allows owning every skill and stat module without hitting the cap. |
| `EnhancementInventory.IsAnyInventoryOverflowed()` | `0x005bb904` | `30482de9 08b08de2` | Return `0` (`false`) | Blocks mission launch if any ARK inventory slot type exceeds cap; returning `0` prevents overflow lockouts. |
| `EnhancementInventory.IsAnyInventoryOverflowed(WarmechSlotType)` | `0x005bb990` | `f04d2de9 18b08de2` | Return `0` (`false`) | Per-slot overload of `IsAnyInventoryOverflowed`. |
| `EnhancementInventory.IsInventoryOverflowedByType` | `0x005bb960` | `104c2de9 08b08de2` | Return `0` (`false`) | Per-type overflow check used by ARK UI warnings. |

### Compatibility hooks (always on)

The 2 version-locked, preimage-verified runtime hooks in [src/loader/compat_hooks.c](src/loader/compat_hooks.c) are always installed at boot (independent of Trainer/`config.ini` toggles; on-disk `libil2cpp.so` remains unmodified).

| Symbol (global-metadata v24) | VA / File Offset | Preimage (8B LE) | Hook Behavior | Original Behavior & Reason |
|---|---:|---|---|---|
| `Screen.get_safeArea_Injected` (trampoline) | `0x00ecbdb4` | `30482de9 08b08de2` | Call `orig(rect, method)`; only if any component is non-finite (`!isfinite`) or `width <= 0` or `height <= 0`, overwrite with `(0, 0, Screen.width, Screen.height)` via `Screen.get_width` (`0x00ecba10`) / `Screen.get_height` (`0x00ecba94`) | Returns `(NaN, NaN, NaN, NaN)` on Vita; `SideDialogNotchAvoidance.OnEnable` (`0x0060a6c8`) shifts `sidedialog` by `(Screen.width - safeArea.width) / 2`, pushing in-mission radio dialogue pop-ups off-screen with `anchoredPosition.x = NaN`. |
| `SubtitleBean.get_Array` | `0x006af398` | `0c0090e5 1eff2fe1` | Return `*(void **)(self + 0x0c)`; only when `len == 63`, element 54 is non-NULL, `start` bits == `0x44034e14` (`525.22f`), and `end` is `256.84f ± 0.01f`, patch `start` to `0x437c3852` (`252.22f`) | `ldr r0, [r0, #0xc]; bx lr`; upstream data typo in `subtitles/japanese/l01s01.*` (9 non-Japanese text languages) sets entry 54 `start = 525.22` instead of `252.22` (`end = 256.84`), stalling `SubtitlePlayer` from 251.66 s through the end of the opening cutscene. |

One always-on, preimage-verified hook in the same file targets `libunity.so` (2018.4.14f1, SHA-256 `7fc3e4ae6b0e7f0a9568b4dbf8aa512dd1d18a84f688fca6dd5bd9506bac889d`):

| Function (no symbol) | VA / File Offset | Preimage (8B LE) | Hook Behavior | Original Behavior & Reason |
|---|---:|---|---|---|
| CPU-relax helper used by the job-group wait loop (`0x007eb71c`) and spinlock slow paths | `0x007e8b74` | `01f020e3 1eff2fe1` | Every 64th call: `sceKernelDelayThread(50)` | `yield; bx lr`. The hint never enters the kernel and the Vita does not time-slice equal-priority threads, so a waiting job worker could hold core 1 and starve the GL thread pinned there while it owned the malloc lock; stage loading then hung (3 cores, `thread_affinity=1`). |

`sched_yield` (`src/reimpl/bionic_sys.c`) now delays 1 µs instead of 0, because a delay of 0 does not give up the core on a real Vita.

Aside from the three always-on compatibility hooks above, all rendering, audio, input, save, memory optimization, quality defaults, and offline service integration are implemented strictly in platform shims:
- **Bionic / POSIX / Allocator / OBB I/O** (`src/reimpl/bionic_*.c`, `src/reimpl/dynlib.c`, `src/main.c`): Bionic errno/pthread (256 KB default thread stack, min 128 KB)/futex/I/O/dlfcn, zero-initialized `bionic_malloc`/`bionic_memalign` via Sony NEON `sceClibMemset`, `-Wl,--wrap=memcpy,--wrap=memmove,--wrap=memset` + guest `memcpy`/`memmove`/`memset`/`memchr`/`__aeabi_mem*`/`str*` mapped to NEON `sceClib*` (and arg-swapped `bionic_aeabi_memset`/`bionic_aeabi_memclr`), C99 `%zu/%zd/%zx` `vsnprintf`/`snprintf`/`vsprintf`/`sprintf` formatter wrapper (`rewrite_z_fmt`), Boehm GC `MAP_FIXED` preservation + `sceKernelAllocMemBlock` LPDDR OOM fallback (`bionic_mmap`/`bionic_munmap`), persistent 64-bit OBB handle + `128×64 KB` (`8 MB`) MemBlock LRU block cache with O(1) 256-slot hash & `256 KB` sequential read-ahead + persistent ZIP Central Directory (`717 KB`) / RAM Local Header (`280 KB`) + disk `ux0:data/implosion/obb_lh_cache.bin` (`241 KB`, 7,972 entries) + CD incomplete-`.split*` fast-fail (`vita_overlay_draw_obb_error_banner` notification), and offline `libFirebase`/`libBlueDoveMediaRender` `dlsym` stubs.
- **EGL / GLES3 / GLSL / ASTC** (`src/reimpl/egl_shim.c`, `src/reimpl/astc_decode.{h,cpp}`, `src/reimpl/glsl3_to_100.c`, `src/reimpl/android_ndk.c`, `third_party/astc_decode/`): `#version 300 es` → GLSL ES 1.00 translator (including `sampler2DShadow` → `1.0`), `GL_COPY_WRITE_BUFFER`/`glCopyBufferSubData`, persistent `glBindAttribLocation` replay, EBO rebase cache (`4096` EBO gen slots with tombstone reclamation & streaming separation), `GL_KHR_texture_compression_astc_ldr` (`GL_NUM_EXTENSIONS=12`) advertising + zero-temp-alloc streaming ASTC LDR decoder (`0x93B0..0x93BD` linear + `0x93D0..0x93DD` sRGB, O(1) void-extent fast path, mip-skip, full 32-bit `RGBA8` for single-level UI/portraits/alpha textures + 4x4 Bayer ordered-dithered `RGB565` for opaque 3D mipmapped world textures, persistent `ux0:data/implosion/tex_cache/v5/*.vtex` cache), GLES3 texture swizzle & FP16→RGBA8 upload conversion, narrow-UI-strip-safe area-based downscaling (`max_tex_dim=512`, `max_3d_tex_dim=512`, preserving `min<=128px` and `<=512×512` area banners), mipmap suppression (`want_mips=0`, saving ~13.6 MB CDRAM/transfer overhead on Vita), `SAFE_ETC1=1` + `GL_TEXTURE_COMPRESSION_HINT=GL_NICEST`, depth-only FBO 64×64 dummy color attachment + 16×16 depth texture dummy, native `960×544` framebuffer (`render_scale=100`), defensive `shader_cache/v5/{v,f}` dir setup + `80 ms` cache-miss threshold + loading-only shader progress banner (never `glFinish()` or mid-gameplay swaps), and Android NDK-compliant `ANativeWindow_setBuffersGeometry(win, 0, 0, fmt)` window-size restoration.
- **Audio** (`src/reimpl/fmod_vita.c`): `org/fmod/FMODAudioDevice` → PS Vita `sceAudioOut` (`24000 Hz`, stereo S16LE, `grain=512`).
- **Input, Save & Default Vita Quality** (`src/reimpl/input_vita.c`, `src/reimpl/prefs_store.c`, `src/jni/unity_jni.c`): PS Vita dual sticks + buttons + front touchscreen → Android `InputDevice`/`MotionRange`/`MotionEvent`/`KeyEvent`; `SharedPreferences`/`PlayerPrefs` → `ux0:data/implosion/files/playerprefs.ini`. `prefs_store_load()` seeds `i|QUALITY_SETTINGS=0` (`Low`, `840×476` 3D RT via `MatchDpi` on `960×544` display) when absent, performs one-time `IMPL_M13_QUALITY_LOW_RESET=1` migration from `1 -> 0` while keeping subsequent Options edits, and syncs `Screenmanager Resolution Width/Height` to `egl_shim`'s active display dimensions (`960×544`). `DisplayMetrics` reports `xdpi = ydpi = 285.0f` (`densityDpi = 285`).
- **Android / Google Play Games / IAP / Video JNI** (`src/jni/unity_jni.c`, `src/reimpl/video_vita.c`): `FalsoJNI` Android lifecycle + `UnityPlayer` + `ReflectionHelper` proxy table (`JniProxyObj`) returning `CommonStatusCodes.SIGN_IN_REQUIRED` (`4`) immediately on `HelperFragment.fetchToken` → `PendingResult.setResultCallback` for instant offline boot, offline `com/coresdk/iapnative/*` and `android/view/KeyCharacterMap` stubs, and `EasyMovieTexture` → `SceAvPlayer` (ARMv7 NEON 16px/iter NV12→RGBA + `timeStamp` frame deduplication + `glTexSubImage2D` texture updates) with graceful `VIDEO_STATE_END` fallback for missing cutscenes.


## M13 performance experiments (PENDING_HW_TEST)

No new game-code hooks. `egl_shim.c` optionally avoids repeating identical rebased vertex attribute state (`rebase_state_cache=1`); `bionic_io.c` optionally starts its existing four-block OBB prefetch one sequential miss earlier (`obb_readahead=1`). Both default to 0. `thread_affinity=1` experimentally assigns main/GL to user core 0 and bionic workers and native audio/JNI handler threads to user cores 1/2; it defaults to 0 and does not change priorities. Config saves preserve all three keys. See `analysis/hw_run_11_plan.md` for test isolation and rollback.

## M15 platform import wrappers (PENDING_HW_TEST)

No guest instruction patches were added. The loader's existing imported `malloc`, `calloc`, `realloc`, `memalign`, and `mmap` symbol mappings now route through diagnostic platform wrappers in `src/reimpl/dynlib.c`; allocation behavior is retained and failed or >256 MiB requests emit `[ALLOC-FAIL]`. The verified libunity SHA-256 above imports all five symbols. These are import-table shims, not version-locked in-place guest hooks.

### M16 — memory pressure diagnostics and conservative ring overflow (pending hardware)
- `egl_shim.c`: optional `[POOL]` reports pool and system PHYCONT free in KB (`pool_telemetry=1`; external is reported by vitaGL as zero). The 2-second window runs on the render thread; it is not a hang watchdog.
- `egl_shim.c`: `ring_safe_overflow=1` returns no tracking record when the 16-probe table is full instead of overwriting another live buffer's high-water mark. Existing no-record handling invalidates on writes; this may increase copying and allocation pressure. `ring_safe_overflow=0` restores prior behavior.
- `egl_shim.c`: `cache_trim_kb=512` discards shim-owned rebase entries at a completed frame boundary when each of RAM, VRAM, and PHYCONT has less than the threshold free; at most once per 10 seconds. Zero disables. vitaGL defers GPU frees; trim does not guarantee immediate usable memory and may increase rebase work.
- `bionic_io.c`: `scene_trace=1` records intersections with level/sharedassets compressed payload ranges only after a completed swap; changes in name are logged. Local ZIP headers are read during the existing central-directory pass. This is an I/O breadcrumb, not proof of a gameplay transition. Zero disables it. Keys survive menu config saves.
- No game-code hooks or gameplay changes. Watchdog, thread CPU attribution, allocator log routing and pool enlargement remain incomplete; see `analysis/hw_run_13_plan.md`.

### M16 pass 2 diagnostics and RAM pool (PENDING_HW_TEST)

- `egl_shim.c` chooses RAM pool 36–52 MiB (`vgl_ram_mb`, default 48), only granting extra when pre-init LPDDR covers the observed run-12 101 MiB startup-to-gameplay consumption, extra and 14 MiB reserve. Logs `[VGL-POOL]`; CDRAM/PHYCONT and heap cap unchanged. The reserve is an estimate and video playback must be tested.
- Project-local `--wrap=sceClibPrintf` in `vgl_diagnostics.c` forwards calls to `sceClibVprintf`, counts allocator forced-GC attempts/failures and rate-limits `[VGL]` messages; installed archive contains those LOG_ERRORS strings. `vgl_diagnostics=0` disables extra logging/counters.
- `hang_diag.c` uses a fixed atomic thread registry and a separate `hang.log`; `hang_log_s=20`, `hang_dump_s=60` (zero disables either). It samples published memory values and kernel thread info and deliberately faults after a timeout. `threads_telemetry=0` suppresses `[THREADS]`. This is partial coverage: process-wide breadcrumbs can be overwritten, pthread names remain generic, and OS-created internal threads are not registered. Hardware testing including suspend/resume and core capture is pending.
- Config saves preserve all added keys. Existing pass-1 changes remain in the working tree.
