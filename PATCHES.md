# PATCHES.md — Version Lock & Guest Binary Hooks Registry

> **Rule**: Never rewrite or fabricate game logic. Only platform shims (bionic, JNI, EGL/GLES, OpenSL, I/O, input) are permitted. Any patch/hook into `libunity.so` or `libil2cpp.so` MUST be documented below with exact version-locked binary hash, method name (Il2CppDumper / REA), file/virtual offset, preimage bytes, reason, and original behavior.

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

*(None yet — will be populated starting M1 if any engine/SDK hook is required, with REA/Ghidra evidence in `analysis/rea/`.)*
