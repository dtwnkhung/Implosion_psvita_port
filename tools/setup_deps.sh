#!/usr/bin/env bash
# Reproducible third-party setup: clones & builds kubridge stubs + SOFTFP_ABI=1 vitaGL.
set -euo pipefail
export VITASDK="${VITASDK:-$HOME/vitasdk}"
export PATH="$VITASDK/bin:$PATH"

mkdir -p third_party build_third_party/kubridge
[ -d third_party/kubridge ] || git clone --depth 1 https://github.com/bythos14/kubridge.git third_party/kubridge
[ -d third_party/vitaGL ]   || git clone --depth 1 https://github.com/Rinnegatamante/vitaGL.git third_party/vitaGL

cmake -S third_party/kubridge -B build_third_party/kubridge
cmake --build build_third_party/kubridge --target kubridge_all -j8
make -C third_party/vitaGL NO_SPLASHSCREEN=1 NO_DEBUG=1 CIRCULAR_POOL_SPEEDHACK=1 MATH_SPEEDHACK=1 SAFE_ETC1=1 HAVE_SHADER_CACHE=1 HAVE_SHARK_LOG=1 HAVE_GLSL_TEXTURE_SIZE=1 HAVE_GLSL_UBOS=1 SAFE_DRAW=1 SAFE_UNIFORMS=1 SINGLE_THREADED_GC=1 LOG_ERRORS=1 -j8 install
echo "[OK] Dependencies built: build_third_party/kubridge/stubs/libkubridge_stub.a & libvitaGL.a (installed to VITASDK)"
