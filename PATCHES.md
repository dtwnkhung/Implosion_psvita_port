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

**None (0 hooks / 0 binary patches into `libmain.so`, `libunity.so`, or `libil2cpp.so` across M0–M9).**

All compatibility, rendering, audio, input, save, memory optimization, quality defaults, and offline service integration are implemented strictly in platform shims:
- **Bionic / POSIX / Allocator / OBB I/O** (`src/reimpl/bionic_*.c`, `src/reimpl/dynlib.c`): Bionic errno/pthread/futex/I/O/dlfcn, zero-initialized `bionic_malloc`/`bionic_memalign` (matching Android Scudo `ZeroContents`), Boehm GC `MAP_FIXED` preservation (`bionic_mmap`/`bionic_munmap`), persistent 64-bit OBB handle + `32×64 KB` LRU block cache + persistent ZIP Central Directory (`~717 KB`) & sorted Local Header (`~280 KB`) boot scan cache + one-time CD incomplete-`.split*` fast-fail (`vita_overlay_draw_obb_error_banner` notification), and offline `libFirebase`/`libBlueDoveMediaRender` `dlsym` stubs.
- **EGL / GLES3 / GLSL** (`src/reimpl/egl_shim.c`, `src/reimpl/glsl3_to_100.c`, `src/reimpl/android_ndk.c`): `#version 300 es` → GLSL ES 1.00 translator (including `sampler2DShadow` → `1.0`), `GL_COPY_WRITE_BUFFER`/`glCopyBufferSubData`, persistent `glBindAttribLocation` replay, EBO rebase cache (`4096` EBO gen slots with tombstone reclamation & streaming separation), GLES3 texture swizzle & FP16→RGBA8 upload conversion, native `GL_RGB565` / single-level 2D storage / NEON + mip-skip texture downscaling (`max_tex_dim=512`, `max_3d_tex_dim=256`), `SAFE_ETC1=1` + `GL_TEXTURE_COMPRESSION_HINT=GL_NICEST` ETC1/ETC2 → hardware DXT1/DXT5 (`UBC1`/`UBC3`) recompression, depth-only FBO 64×64 dummy color attachment + 16×16 depth texture dummy, `sceDisplay` hardware display scaling (`render_scale=75` → `720×408`), and Android NDK-compliant `ANativeWindow_setBuffersGeometry(win, 0, 0, fmt)` window-size restoration so Unity's `SetTouchScale` maps touchscreen coordinates 1:1 under software resolution scaling.
- **Audio** (`src/reimpl/fmod_vita.c`): `org/fmod/FMODAudioDevice` → PS Vita `sceAudioOut` (`24000 Hz`, stereo S16LE, `grain=512`).
- **Input, Save & Default Vita Quality (P5)** (`src/reimpl/input_vita.c`, `src/reimpl/prefs_store.c`, `src/jni/unity_jni.c`): PS Vita dual sticks + buttons + front touchscreen → Android `InputDevice`/`MotionRange`/`MotionEvent`/`KeyEvent`; `SharedPreferences`/`PlayerPrefs` → `ux0:data/implosion/files/playerprefs.ini`. Because `Rayark.Implosion.Quality.QualityManager::Awake` (`libil2cpp.so` `0x63db8c`, Android v1.5.6) hardcodes `PlayerPrefs.GetInt("QUALITY_SETTINGS", 1)` with no `SystemInfo`/RAM/GPU auto-detection (and `globalgamemanagers` contains only 1 Unity `QualitySettings` entry while `DeactivateWithQualityLevel::Start` at `0x5b2770` and `EmptyParticle::GetOptimizedParticle` at `0x1085bc4` are empty `bx lr`), `prefs_store_load()` seeds `i|QUALITY_SETTINGS=0` (`Low`) **only when the key is absent** (fresh install), never overwriting a player's saved choice in `OPTIONS`. `DisplayMetrics` reports `xdpi = ydpi = 285.0f` (`densityDpi = 285`) so Implosion's `ApplyLowResolutionSetting` (`Resolution::MatchDpi`, target `250.0`) scales down ~24% (`720×408 → 628×356`) while `Medium` (`1`) retains 1:1 native `720×408` hardware scaling.
- **Android / Google Play Games / IAP / Video JNI** (`src/jni/unity_jni.c`, `src/reimpl/video_vita.c`): `FalsoJNI` Android lifecycle + `UnityPlayer` + `ReflectionHelper` proxy table (`JniProxyObj`) returning `CommonStatusCodes.SIGN_IN_REQUIRED` (`4`) immediately on `HelperFragment.fetchToken` → `PendingResult.setResultCallback` for instant offline boot, offline `com/coresdk/iapnative/*` and `android/view/KeyCharacterMap` stubs, and `EasyMovieTexture` → `SceAvPlayer` (ARMv7 NEON 16px/iter NV12→RGBA + `timeStamp` frame deduplication + `glTexSubImage2D` texture updates) with graceful `VIDEO_STATE_END` fallback for missing cutscenes.
