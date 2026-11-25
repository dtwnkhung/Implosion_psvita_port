#!/usr/bin/env bash
# Launch Vita3K (IMPL00001 ONLY), wait for Google Play timeout dialog, send real
# macOS window mouse click (CANCEL -> Vita3K sceTouchPeek) and gamepad keypress
# (Vita3K sceCtrlPeekBufferPositive), capture screenshot + log, and verify save files.
set -euo pipefail

OUT_PNG="${1:-analysis/verify/m4_title_screen.png}"
VITA3K_BIN="/Applications/Vita3K.app/Contents/MacOS/Vita3K"
VITA_LOG="${OUT_PNG%.png}.log"
FILES_DIR="/Users/qn249_mac_mini/Library/Application Support/Vita3K/Vita3K/fs/ux0/data/implosion/files"

./tools/deploy_vita3k.sh
mkdir -p "$(dirname "${OUT_PNG}")"
rm -f "${OUT_PNG}" "${VITA_LOG}"

perl -e 'alarm 75; exec @ARGV' "${VITA3K_BIN}" --frontend sdl -r IMPL00001 >"${VITA_LOG}" 2>&1 &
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

echo "Launched Vita3K PID=${VITA_PID}, waiting for menu timeout dialog..."
for i in $(seq 1 40); do
  if ! kill -0 "${VITA_PID}" 2>/dev/null; then
    echo "ERROR: Vita3K exited early!" >&2
    tail -n 40 "${VITA_LOG}" >&2 || true
    exit 2
  fi
  if grep -q "Show timeout confirm flyout" "${VITA_LOG}" 2>/dev/null; then
    echo "Timeout dialog appeared at ${i}s!"
    break
  fi
  sleep 1
done

sleep 2

# Bring Vita3K to front and click CANCEL button (fx=0.405, fy=0.565 of client area) + press gamepad key
swift - "${VITA_PID}" <<'SWIFT'
import AppKit
import CoreGraphics
import Foundation

let targetPid = Int32(CommandLine.arguments[1]) ?? -1
if let app = NSRunningApplication(processIdentifier: targetPid) {
    app.activate(options: [.activateIgnoringOtherApps])
}
usleep(400_000)

let opts: CGWindowListOption = [.optionOnScreenOnly, .excludeDesktopElements]
if let list = CGWindowListCopyWindowInfo(opts, kCGNullWindowID) as? [[String: Any]] {
    var bestRect = CGRect.zero
    var bestArea = 0.0
    for w in list {
        let pid = Int32((w[kCGWindowOwnerPID as String] as? Int) ?? -1)
        if pid == targetPid, let b = w[kCGWindowBounds as String] as? [String: Any] {
            let x = (b["X"] as? Double) ?? 0
            let y = (b["Y"] as? Double) ?? 0
            let width = (b["Width"] as? Double) ?? 0
            let height = (b["Height"] as? Double) ?? 0
            if width * height > bestArea {
                bestArea = width * height
                bestRect = CGRect(x: x, y: y, width: width, height: height)
            }
        }
    }
    if bestArea > 10000 {
        let titleBar = 28.0
        let cx = bestRect.origin.x + bestRect.width * 0.405
        let cy = bestRect.origin.y + titleBar + (bestRect.height - titleBar) * 0.565
        let pt = CGPoint(x: cx, y: cy)
        print(String(format: "Clicking CANCEL at (%.1f, %.1f) in window (%.0f,%.0f %.0fx%.0f)",
                     cx, cy, bestRect.origin.x, bestRect.origin.y, bestRect.width, bestRect.height))
        // Move -> Down -> Hold 120ms -> Up (so Vita3K touch sampler sees touch down & up across frames)
        if let mv = CGEvent(mouseEventSource: nil, mouseType: .mouseMoved, mouseCursorPosition: pt, mouseButton: .left) {
            mv.post(tap: .cghidEventTap)
        }
        usleep(100_000)
        if let dn = CGEvent(mouseEventSource: nil, mouseType: .leftMouseDown, mouseCursorPosition: pt, mouseButton: .left) {
            dn.post(tap: .cghidEventTap)
        }
        usleep(150_000)
        if let up = CGEvent(mouseEventSource: nil, mouseType: .leftMouseUp, mouseCursorPosition: pt, mouseButton: .left) {
            up.post(tap: .cghidEventTap)
        }
        usleep(500_000)
        // Also tap 'Z' key (Vita3K default Cross button = keycode 6 on macOS) to verify physical gamepad KeyEvent path
        if let kd = CGEvent(keyboardEventSource: nil, virtualKey: 6, keyDown: true) {
            kd.post(tap: .cghidEventTap)
        }
        usleep(120_000)
        if let ku = CGEvent(keyboardEventSource: nil, virtualKey: 6, keyDown: false) {
            ku.post(tap: .cghidEventTap)
        }
    } else {
        print("WARNING: Vita3K window not found for click")
    }
}
SWIFT

echo "Waiting 5s after input for Title Screen / Menu..."
sleep 5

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
        let area = ((b["Width"] as? Double) ?? 0) * ((b["Height"] as? Double) ?? 0)
        if pid == targetPid && area > bestArea {
            bestArea = area
            bestId = (w[kCGWindowNumber as String] as? Int) ?? -1
        }
    }
    if bestId >= 0 { print(bestId) }
}
SWIFT
)

if [ -n "${WIN_ID}" ]; then
  echo "Capturing Vita3K window id=${WIN_ID} -> ${OUT_PNG}"
  screencapture -x -l "${WIN_ID}" "${OUT_PNG}"
fi

cleanup
trap - EXIT

ls -lh "${OUT_PNG}"
echo "=== [INPUT] / [SAVE] / [PERF] / [AUDIO] summary ==="
grep -E '\[INPUT\]|\[SAVE\]|\[PERF\]|\[AUDIO\]|UNMAPPED|Exception|Title|Start Menu|Joystick' "${VITA_LOG}" | tail -n 50 || true
echo "=== Persistent files in ux0:data/implosion/files ==="
ls -la "${FILES_DIR}" || true
[ -f "${FILES_DIR}/playerprefs.ini" ] && cat "${FILES_DIR}/playerprefs.ini" || true
