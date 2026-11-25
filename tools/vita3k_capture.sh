#!/usr/bin/env bash
# Deploy build_vita/implosion_vita.self into Vita3K (IMPL00001 ONLY), launch Vita3K,
# capture a macOS Quartz window screenshot after WAIT_SECS, cleanly terminate ONLY
# this child Vita3K process, and save its log next to the PNG.
# NEVER touches CHLG00001 / CHLG00002 / MMX800001 or uses global pkill.
set -euo pipefail

OUT_PNG="${1:-analysis/verify/m2_capture.png}"
WAIT_SECS="${2:-6}"
VITA3K_BIN="/Applications/Vita3K.app/Contents/MacOS/Vita3K"
VITA_LOG="${OUT_PNG%.png}.log"

./tools/deploy_vita3k.sh
mkdir -p "$(dirname "${OUT_PNG}")"
rm -f "${OUT_PNG}" "${VITA_LOG}"

perl -e 'alarm 45; exec @ARGV' "${VITA3K_BIN}" --frontend sdl -r IMPL00001 >"${VITA_LOG}" 2>&1 &
VITA_PID=$!

cleanup() {
  if kill -0 "${VITA_PID}" 2>/dev/null; then
    kill -TERM "${VITA_PID}" 2>/dev/null || true
    sleep 1
    kill -KILL "${VITA_PID}" 2>/dev/null || true
  fi
  wait "${VITA_PID}" 2>/dev/null || true
}
trap cleanup EXIT

echo "Launched Vita3K PID=${VITA_PID} for IMPL00001, waiting ${WAIT_SECS}s..."
sleep "${WAIT_SECS}"

if ! kill -0 "${VITA_PID}" 2>/dev/null; then
  echo "WARNING: Vita3K exited early (check ${VITA_LOG})" >&2
  tail -n 40 "${VITA_LOG}" >&2 || true
  exit 2
fi

WIN_ID=$(swift - "${VITA_PID}" <<'SWIFT'
import CoreGraphics
import Foundation
let targetPid = Int(CommandLine.arguments[1]) ?? -1
let opts: CGWindowListOption = [.optionOnScreenOnly, .excludeDesktopElements]
if let list = CGWindowListCopyWindowInfo(opts, kCGNullWindowID) as? [[String: Any]] {
    var bestArea = 0.0
    var bestId = -1
    for w in list {
        let pid = (w[kCGWindowOwnerPID as String] as? Int) ?? -1
        let b = (w[kCGWindowBounds as String] as? [String: Any]) ?? [:]
        let width = (b["Width"] as? Double) ?? 0.0
        let height = (b["Height"] as? Double) ?? 0.0
        let area = width * height
        if pid == targetPid && area >= 10000.0 {
            if area > bestArea {
                bestArea = area
                bestId = (w[kCGWindowNumber as String] as? Int) ?? -1
            }
        }
    }
    if bestId >= 0 { print(bestId) }
}
SWIFT
)

if [ -n "${WIN_ID}" ]; then
  echo "Capturing Vita3K window id=${WIN_ID} -> ${OUT_PNG}"
  screencapture -x -l "${WIN_ID}" "${OUT_PNG}"
else
  echo "WARNING: Could not find Vita3K CGWindowID; capturing main display fallback" >&2
  screencapture -x "${OUT_PNG}"
fi

cleanup
trap - EXIT

ls -lh "${OUT_PNG}"
echo "=== [PERF] / [GL] summary ==="
grep -E '\[PERF\]|\[GL\]|\[EGL\] eglSwapBuffers #1|Exception' "${VITA_LOG}" | tail -n 30 || true
