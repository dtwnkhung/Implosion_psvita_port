# Third-Party Dependencies & Licenses

| Component | Upstream | License | Usage |
|---|---|---|---|
| **FalsoJNI** | `https://github.com/v-atamanenko/FalsoJNI` (Volodymyr Atamanenko) | MIT | Fake `JavaVM` / `JNIEnv` runtime (`third_party/falso_jni/`) |
| **so_util** | `https://github.com/Rinnegatamante/so_util` (Andy Nguyen / Rinnegatamante) | MIT | ELF32 `.so` loader, relocator, symbol resolver (`src/loader/so_util.*`) |
| **soloader-boilerplate** | `https://github.com/v-atamanenko/soloader-boilerplate` (Volodymyr Atamanenko) | MIT | Reference bionic errno / io / pthread / sys / egl reimplementations |
| **kubridge** | `https://github.com/bythos14/kubridge` (TheOfficialFloW / bythos14) | GPLv3 | Kernel userland bridge header & stub library for RWX memory (`kuKernelMemReserve`/`Commit`/`Protect`) |
| **vitaGL** | `https://github.com/Rinnegatamante/vitaGL` (Rinnegatamante) | LGPLv3 / GPLv3 | OpenGL ES → SceGxm renderer, built locally with `SOFTFP_ABI=1 NO_DEBUG=1` |
