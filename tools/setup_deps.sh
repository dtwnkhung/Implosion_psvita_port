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
make -C third_party/vitaGL SOFTFP_ABI=1 NO_DEBUG=1 -j8
echo "[OK] Dependencies built: build_third_party/kubridge/stubs/libkubridge_stub.a & third_party/vitaGL/libvitaGL.a"
