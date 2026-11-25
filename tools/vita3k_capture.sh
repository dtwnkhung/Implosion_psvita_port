#!/usr/bin/env bash
# Rule-7 compliant background screenshot capture for IMPL00001.
# Uses hidden Vita3K (open -g -j -n) + in-eboot glReadPixels PPM dump (background-only).
set -euo pipefail

OUT_PNG="${1:-analysis/verify/m2_capture.png}"
CAP_FRAME="${2:-300}"
TIMEOUT_SECS="${3:-60}"

TMP_REPLAY=$(mktemp /tmp/impl_replay_cap.XXXXXX)
trap 'rm -f "${TMP_REPLAY}"' EXIT

cat > "${TMP_REPLAY}" <<EOF
# Single-frame background framebuffer capture
cap ${CAP_FRAME} frame
quit $((CAP_FRAME + 5))
EOF

./tools/vita3k_bg_run.sh "${TMP_REPLAY}" "${OUT_PNG}" "${TIMEOUT_SECS}"

VITA_LOG="${OUT_PNG%.png}.log"
EBOOT_LOG="${OUT_PNG%.png}.eboot.log"
LOG_TO_CHECK="${EBOOT_LOG}"
[ -s "${LOG_TO_CHECK}" ] || LOG_TO_CHECK="${VITA_LOG}"

echo "=== [PERF] / [CAP] / [AUDIO] summary ==="
grep -E '\[PERF\]|\[CAP\]|\[AUDIO\]|\[GPG\]|\[EGL\] eglSwapBuffers #1|Exception' "${LOG_TO_CHECK}" | tail -n 30 || true
