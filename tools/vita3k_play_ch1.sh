#!/usr/bin/env bash
# Interactive Vita3K M5 test: navigate from Menu -> CAMPAIGN -> Chapter 1,
# capturing step screenshots and full Unity/GL/RAM/FPS/Audio logs.
set -euo pipefail

OUT_PREFIX="${1:-analysis/verify/m5_ch1}"
VITA3K_BIN="/Applications/Vita3K.app/Contents/MacOS/Vita3K"
VITA_LOG="${OUT_PREFIX}.log"
FILES_DIR="/Users/qn249_mac_mini/Library/Application Support/Vita3K/Vita3K/fs/ux0/data/implosion/files"

./tools/deploy_vita3k.sh
mkdir -p "$(dirname "${OUT_PREFIX}")"
rm -f "${OUT_PREFIX}"*.png "${VITA_LOG}"

perl -e 'alarm 180; exec @ARGV' "${VITA3K_BIN}" --frontend sdl -r IMPL00001 >"${VITA_LOG}" 2>&1 &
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

send_click() {
  local fx="$1"
  local fy="$2"
  local label="$3"
  swift - "${VITA_PID}" "${fx}" "${fy}" "${label}" <<'SWIFT'
import AppKit
import CoreGraphics
import Foundation

let targetPid = Int32(CommandLine.arguments[1]) ?? -1
let fx = Double(CommandLine.arguments[2]) ?? 0.5
let fy = Double(CommandLine.arguments[3]) ?? 0.5
let label = CommandLine.arguments[4]

if let app = NSRunningApplication(processIdentifier: targetPid) {
    app.activate()
}
usleep(450_000)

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
            if width >= 400 && height >= 250 && width * height > bestArea {
                bestArea = width * height
                bestRect = CGRect(x: x, y: y, width: width, height: height)
            }
        }
    }
    if bestArea > 10000 {
        let titleBar = 28.0
        let cx = bestRect.origin.x + bestRect.width * fx
        let cy = bestRect.origin.y + titleBar + (bestRect.height - titleBar) * fy
        let pt = CGPoint(x: cx, y: cy)
        print(String(format: "Click [%@] at (%.1f, %.1f)", label, cx, cy))
        CGEvent(mouseEventSource: nil, mouseType: .mouseMoved, mouseCursorPosition: pt, mouseButton: .left)?.post(tap: .cghidEventTap)
        usleep(80_000)
        CGEvent(mouseEventSource: nil, mouseType: .leftMouseDown, mouseCursorPosition: pt, mouseButton: .left)?.post(tap: .cghidEventTap)
        usleep(140_000)
        CGEvent(mouseEventSource: nil, mouseType: .leftMouseUp, mouseCursorPosition: pt, mouseButton: .left)?.post(tap: .cghidEventTap)
    }
}
SWIFT
}

capture_win() {
  local out_png="$1"
  local win_id
  win_id=$(swift - "${VITA_PID}" <<'SWIFT'
import AppKit
import CoreGraphics
import Foundation
let targetPid = Int32(CommandLine.arguments[1]) ?? -1
if let app = NSRunningApplication(processIdentifier: targetPid) {
    app.activate()
}
usleep(150_000)
let opts: CGWindowListOption = [.optionAll, .excludeDesktopElements]
if let list = CGWindowListCopyWindowInfo(opts, kCGNullWindowID) as? [[String: Any]] {
    var bestArea = 0.0
    var bestId = -1
    for w in list {
        let pid = (w[kCGWindowOwnerPID as String] as? Int) ?? -1
        let b = (w[kCGWindowBounds as String] as? [String: Any]) ?? [:]
        let width = (b["Width"] as? Double) ?? 0
        let height = (b["Height"] as? Double) ?? 0
        let area = width * height
        if pid == targetPid && width >= 400 && height >= 250 && area > bestArea {
            bestArea = area
            bestId = (w[kCGWindowNumber as String] as? Int) ?? -1
        }
    }
    if bestId >= 0 { print(bestId) }
}
SWIFT
  )
  if [ -n "${win_id}" ]; then
    screencapture -x -l "${win_id}" "${out_png}"
    echo "Captured ${out_png} ($(stat -f%z "${out_png}") bytes)"
  fi
}

echo "Launched Vita3K PID=${VITA_PID}, waiting for instant Main Menu (Presenter On) or timeout flyout..."
GOT_INSTANT_MENU=0
for i in $(seq 1 45); do
  if ! kill -0 "${VITA_PID}" 2>/dev/null; then
    echo "ERROR: Vita3K exited early at ${i}s!" >&2
    tail -n 40 "${VITA_LOG}" >&2 || true
    exit 2
  fi
  if grep -q "Presenter On" "${VITA_LOG}" 2>/dev/null; then
    echo "INSTANT Main Menu reached at ${i}s (NO Google Play timeout dialog!)"
    GOT_INSTANT_MENU=1
    break
  fi
  if grep -q "Show timeout confirm flyout" "${VITA_LOG}" 2>/dev/null; then
    echo "Timeout flyout appeared at ${i}s (fallback)"
    break
  fi
  sleep 1
done

if [ "${GOT_INSTANT_MENU}" -eq 0 ]; then
  sleep 1.5
  send_click 0.405 0.565 "CANCEL"
  for i in $(seq 1 15); do
    if grep -q "Presenter On" "${VITA_LOG}" 2>/dev/null; then
      echo "Main menu ready at +${i}s"
      break
    fi
    sleep 1
  done
fi

sleep 2.5
capture_win "${OUT_PREFIX}_menu_notimeout.png"
# Click CAMPAIGN at (0.50, 0.700) once (send_click activates window first)
send_click 0.50 0.700 "CAMPAIGN"

# Wait for Chapter 1-1 fade-in & radio dialogue (20s after clicking CAMPAIGN)
sleep 20
if kill -0 "${VITA_PID}" 2>/dev/null; then
  capture_win "${OUT_PREFIX}_intro.png"
fi

# Skip through all intro radio lines with Cross ('X' keyCode 7 = Android BUTTON_A)
swift - "${VITA_PID}" <<'SWIFT'
import AppKit
import CoreGraphics
import Foundation
let targetPid = Int32(CommandLine.arguments[1]) ?? -1
if let app = NSRunningApplication(processIdentifier: targetPid) { app.activate() }
usleep(200_000)
for _ in 0..<15 {
    CGEvent(keyboardEventSource: nil, virtualKey: 7, keyDown: true)?.post(tap: .cghidEventTap)
    usleep(110_000)
    CGEvent(keyboardEventSource: nil, virtualKey: 7, keyDown: false)?.post(tap: .cghidEventTap)
    usleep(480_000)
}
SWIFT

sleep 2.0
# Capture the INFO: MOVEMENT tutorial popup if visible, then click CONFIRM (0.81, 0.78)
if kill -0 "${VITA_PID}" 2>/dev/null; then
  capture_win "${OUT_PREFIX}_tutorial.png"
fi
send_click 0.81 0.78 "CONFIRM_INFO"
sleep 1.5
# Also tap Cross once to confirm if gamepad focus is active
swift - "${VITA_PID}" <<'SWIFT'
import CoreGraphics
import Foundation
CGEvent(keyboardEventSource: nil, virtualKey: 7, keyDown: true)?.post(tap: .cghidEventTap)
usleep(120_000)
CGEvent(keyboardEventSource: nil, virtualKey: 7, keyDown: false)?.post(tap: .cghidEventTap)
SWIFT

sleep 2.0
if kill -0 "${VITA_PID}" 2>/dev/null; then
  capture_win "${OUT_PREFIX}_hud.png"
fi

# Perform melee sword combo (Square = 'Z' keyCode 6, Cross = 'X' keyCode 7) in live 3D combat!
swift - "${VITA_PID}" <<'SWIFT'
import AppKit
import CoreGraphics
import Foundation
let targetPid = Int32(CommandLine.arguments[1]) ?? -1
if let app = NSRunningApplication(processIdentifier: targetPid) { app.activate() }
usleep(150_000)
// Hold Right Arrow (124) + Up Arrow (126) (Vita D-Pad) + perform sword slashes ('Z' = 6)
CGEvent(keyboardEventSource: nil, virtualKey: 124, keyDown: true)?.post(tap: .cghidEventTap)
CGEvent(keyboardEventSource: nil, virtualKey: 126, keyDown: true)?.post(tap: .cghidEventTap)
usleep(800_000)
CGEvent(keyboardEventSource: nil, virtualKey: 124, keyDown: false)?.post(tap: .cghidEventTap)
CGEvent(keyboardEventSource: nil, virtualKey: 126, keyDown: false)?.post(tap: .cghidEventTap)
usleep(100_000)
for vk: CGKeyCode in [6, 6, 6, 7] {
    CGEvent(keyboardEventSource: nil, virtualKey: vk, keyDown: true)?.post(tap: .cghidEventTap)
    usleep(100_000)
    CGEvent(keyboardEventSource: nil, virtualKey: vk, keyDown: false)?.post(tap: .cghidEventTap)
    usleep(140_000)
}
SWIFT

sleep 0.5
if kill -0 "${VITA_PID}" 2>/dev/null; then
  capture_win "${OUT_PREFIX}_combat.png"
fi

cleanup
trap - EXIT

echo "=== Log tail & key events ==="
grep -E '\[GPG\]|\[MEM-TEX\]|\[PERF\]|\[AUDIO\]|\[INPUT\]|\[SAVE\]|Play Games|SocialManager|Start Menu|FAILED|UNMAPPED|Exception' "${VITA_LOG}" | grep -v "Timer =" | tail -n 80 || true
echo "=== Files in ux0:data/implosion/files ==="
find "${FILES_DIR}" -maxdepth 3 -ls 2>/dev/null || true
