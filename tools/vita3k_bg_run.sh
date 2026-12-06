#!/usr/bin/env bash
# Shared Rule-7 compliant background Vita3K runner for IMPL00001 ONLY.
# - Builds test eboot with -DIMPL_TEST_HARNESS=ON into build_vita_test/ (keeps release build_vita/ clean)
# - Drives input strictly via ux0:data/implosion/replay.txt inside eboot (zero host mouse/keyboard events)
# - Launches Vita3K hidden via `open -g -j -n` first; if hidden window yields blank/no-window capture,
#   automatically falls back to `open -g -n` (background behind other apps, never steals focus)
# - Tracks ONLY the newly spawned IMPL00001 PID via pgrep, terminates ONLY that PID
# - Uses in-eboot glReadPixels PPM when non-black; when Vita3K MoltenVK returns all-zero readback,
#   captures ONLY the IMPL00001 CGWindowID via `screencapture -x -o -l <WIN_ID>` (never full-screen)
# - Validates every PNG is non-monochrome (real decoded pixels) and has distinct MD5
set -euo pipefail

REPLAY_SRC="${1:?Usage: vita3k_bg_run.sh <replay_file> <out_prefix> [timeout_secs]}"
OUT_PREFIX="${2:?Usage: vita3k_bg_run.sh <replay_file> <out_prefix> [timeout_secs]}"
TIMEOUT_SECS="${3:-90}"

VITA_APP_DIR="${HOME}/Library/Application Support/Vita3K/Vita3K/fs/ux0/app/IMPL00001"
VITA_DATA_DIR="${HOME}/Library/Application Support/Vita3K/Vita3K/fs/ux0/data/implosion"
CAP_DIR="${VITA_DATA_DIR}/cap"
REPLAY_DST="${VITA_DATA_DIR}/replay.txt"
VITA_LOG="${OUT_PREFIX%.png}.log"

export VITASDK="${VITASDK:-${HOME}/vitasdk}"

# 1. Build test-harness eboot in isolated build_vita_test/ directory
if [ ! -f build_vita_test/CMakeCache.txt ]; then
  cmake -B build_vita_test \
    -DCMAKE_TOOLCHAIN_FILE="${VITASDK}/share/vita.toolchain.cmake" \
    -DIMPL_TEST_HARNESS=ON
fi
cmake --build build_vita_test -j8

# Deploy test eboot ONLY to IMPL00001
mkdir -p "${VITA_APP_DIR}/sce_sys" "${VITA_DATA_DIR}" "${CAP_DIR}" "$(dirname "${OUT_PREFIX}")"
cp -f build_vita_test/implosion_vita.self "${VITA_APP_DIR}/eboot.bin"
cp -f build_vita_test/implosion_vita.vpk_param.sfo "${VITA_APP_DIR}/sce_sys/param.sfo"

find_window_id() {
  local target_pid="$1"
  swift - "${target_pid}" <<'SWIFT'
import CoreGraphics
import Foundation
let targetPid = Int(CommandLine.arguments[1]) ?? -1
let opts: CGWindowListOption = [.optionAll, .excludeDesktopElements]
if let list = CGWindowListCopyWindowInfo(opts, kCGNullWindowID) as? [[String: Any]] {
    var bestArea = 0.0
    var bestId = -1
    for w in list {
        let pid = (w[kCGWindowOwnerPID as String] as? Int) ?? -1
        let layer = (w[kCGWindowLayer as String] as? Int) ?? -1
        let b = (w[kCGWindowBounds as String] as? [String: Any]) ?? [:]
        let width = (b["Width"] as? Double) ?? 0.0
        let height = (b["Height"] as? Double) ?? 0.0
        let area = width * height
        if pid == targetPid && layer == 0 && width >= 400 && height >= 250 && area > bestArea {
            bestArea = area
            bestId = (w[kCGWindowNumber as String] as? Int) ?? -1
        }
    }
    if bestId >= 0 { print(bestId) }
}
SWIFT
}

run_once() {
  local launch_mode="$1" # "hidden" (-g -j -n) or "bg" (-g -n)
  rm -f "${CAP_DIR}"/*.ppm "${OUT_PREFIX}"*.png "${VITA_LOG}"
  cp -f "${REPLAY_SRC}" "${REPLAY_DST}"

  local before_pids
  before_pids=$(pgrep -f "Vita3K.*IMPL00001" 2>/dev/null | sort || true)
  local vita_pid=""

  cleanup_run() {
    rm -f "${REPLAY_DST}"
    if [ -n "${vita_pid}" ] && kill -0 "${vita_pid}" 2>/dev/null; then
      kill -TERM "${vita_pid}" 2>/dev/null || true
      sleep 1
      kill -KILL "${vita_pid}" 2>/dev/null || true
    fi
  }
  trap cleanup_run RETURN

  if [ "${launch_mode}" = "hidden" ]; then
    open -g -j -n -o "${VITA_LOG}" --stderr "${VITA_LOG}" \
      -a /Applications/Vita3K.app --args --frontend sdl -r IMPL00001
  else
    open -g -n -o "${VITA_LOG}" --stderr "${VITA_LOG}" \
      -a /Applications/Vita3K.app --args --frontend sdl -r IMPL00001
  fi

  for _ in $(seq 1 30); do
    local after_pids new_pid
    after_pids=$(pgrep -f "Vita3K.*IMPL00001" 2>/dev/null | sort || true)
    new_pid=$(comm -13 <(printf "%s\n" "${before_pids}" | sed '/^$/d') \
                       <(printf "%s\n" "${after_pids}" | sed '/^$/d') | head -n 1 || true)
    if [ -n "${new_pid}" ]; then
      vita_pid="${new_pid}"
      break
    fi
    sleep 0.2
  done

  if [ -z "${vita_pid}" ]; then
    echo "ERROR: Could not locate newly launched Vita3K PID (${launch_mode})" >&2
    return 2
  fi
  echo "Launched Vita3K [${launch_mode}] PID=${vita_pid} (timeout=${TIMEOUT_SECS}s)"

  # Discover CGWindowID for THIS PID only (no activate, no focus)
  local win_id=""
  for _ in $(seq 1 25); do
    win_id=$(find_window_id "${vita_pid}" || true)
    [ -n "${win_id}" ] && break
    sleep 0.2
  done
  echo "Vita3K [${launch_mode}] PID=${vita_pid} CGWindowID=${win_id:-NONE}"

  # Monitor log: whenever eboot logs `[CAP] Saved .../cap/<name>.ppm ... nonblack=0/`,
  # capture ONLY that specific window via `screencapture -x -o -l <win_id>`.
  set +e
  perl -e '
    my ($pid, $limit, $log, $win_id, $out_prefix) = @ARGV;
    alarm($limit);
    $SIG{ALRM} = sub { exit 124; };
    my %captured;
    my $pos = 0;
    while (kill(0, $pid)) {
      if (-f $log) {
        open(my $fh, "<", $log);
        if ($fh) {
          seek($fh, $pos, 0);
          while (my $line = <$fh>) {
            if ($line =~ /\[CAP\] Saved .*\/cap\/([A-Za-z0-9_.-]+)\.ppm .*nonblack=(\d+)\//) {
              my ($stem, $nb) = ($1, $2);
              if (!$captured{$stem}) {
                $captured{$stem} = 1;
                if ($win_id ne "" && $win_id =~ /^\d+$/) {
                  my $out_png = ($out_prefix =~ /\.png$/) ? $out_prefix : "${out_prefix}_${stem}.png";
                  system("screencapture", "-x", "-o", "-l", $win_id, $out_png);
                  print "[WIN-CAP] Captured ${out_png} via -x -o -l ${win_id} (stem=${stem})\n";
                }
              }
            }
            if ($line =~ /\[REPLAY\] Reached quit frame/ || $line =~ /The app exited with code/) {
              close($fh);
              select(undef, undef, undef, 0.5);
              exit 0;
            }
            if ($line =~ /\[invalid_access\]/ || $line =~ /Could not allocate memory/) {
              print STDERR "EARLY ABORT: detected guest crash/OOM in log\n";
              close($fh);
              exit 125;
            }
          }
          $pos = tell($fh);
          close($fh);
        }
      }
      select(undef, undef, undef, 0.05);
    }
    exit 0;
  ' "${vita_pid}" "${TIMEOUT_SECS}" "${VITA_LOG}" "${win_id}" "${OUT_PREFIX}"
  local wait_rc=$?
  set -e

  if [ "${wait_rc}" -eq 124 ]; then
    echo "Reached timeout (${TIMEOUT_SECS}s) for PID=${vita_pid}; stopping cleanly."
  elif [ "${wait_rc}" -eq 125 ]; then
    echo "Aborted PID=${vita_pid} early due to guest crash/OOM in ${VITA_LOG}."
    return 5
  fi

  cleanup_run
  trap - RETURN

  # Convert any non-black PPMs to PNG (if not already captured cleanly via -l) and validate ALL PNGs
  python3 - "${CAP_DIR}" "${OUT_PREFIX}" <<'PY'
import glob, hashlib, os, struct, subprocess, sys, tempfile, zlib

cap_dir, out_prefix = sys.argv[1], sys.argv[2]
ppms = sorted(glob.glob(os.path.join(cap_dir, "*.ppm")))
if not ppms:
    print(f"ERROR: No PPM captures triggered in {cap_dir}", file=sys.stderr)
    sys.exit(3)

def write_png_rgb(path, w, h, rgb_bytes):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)
    stride = w * 3
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        raw.extend(rgb_bytes[y * stride : (y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)

def inspect_png_pixels(png_path):
    # Decode PNG to raw 24-bit BMP via built-in macOS sips so we validate true rendered pixels
    with tempfile.NamedTemporaryFile(suffix=".bmp", delete=False) as tf:
        bmp_path = tf.name
    try:
        subprocess.run(["sips", "-s", "format", "bmp", png_path, "--out", bmp_path],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        with open(bmp_path, "rb") as f:
            data = f.read()
        pix_off = struct.unpack_from("<I", data, 10)[0]
        w, h = struct.unpack_from("<ii", data, 18)
        bpp = struct.unpack_from("<H", data, 28)[0]
        h = abs(h)
        step = bpp // 8
        pix = data[pix_off:]
        # Skip top 40px window title bar if present so monochrome check inspects actual game viewport
        row_stride = ((w * step + 3) // 4) * 4
        # BMP is bottom-up, so rows 0..h-45 are the client game area
        client_rows = max(1, h - 45) if h > 100 else h
        samples = []
        for y in range(0, client_rows, 4):
            base = y * row_stride
            for x in range(0, w, 4):
                off = base + x * step
                if off + 3 <= len(pix):
                    samples.append(pix[off:off+3])
        uniq = len(set(samples))
        nonblack = sum(1 for p in samples if p != b"\x00\x00\x00")
        nonwhite = sum(1 for p in samples if p != b"\xff\xff\xff")
        md5 = hashlib.md5(pix[:client_rows * row_stride]).hexdigest()
        return w, h, md5, uniq, nonblack, nonwhite, len(samples)
    finally:
        if os.path.exists(bmp_path):
            os.remove(bmp_path)

seen_md5 = {}
errors = []
for ppm in ppms:
    stem = os.path.splitext(os.path.basename(ppm))[0]
    out_png = f"{out_prefix}_{stem}.png" if not out_prefix.endswith(".png") else out_prefix
    with open(ppm, "rb") as f:
        magic = f.readline().strip()
        line = f.readline()
        while line.startswith(b"#"):
            line = f.readline()
        w, h = map(int, line.split())
        f.readline()
        rgb = f.read()
    ppm_nonblack = sum(1 for i in range(0, len(rgb), 3) if rgb[i] or rgb[i+1] or rgb[i+2]) >= 50000
    if not os.path.exists(out_png) and ppm_nonblack:
        write_png_rgb(out_png, w, h, rgb)
    if not os.path.exists(out_png):
        errors.append(f"{out_png}: missing (PPM was blank and window capture unavailable)")
        continue
    pw, ph, md5, uniq, nb, nw, total = inspect_png_pixels(out_png)
    pct_nb = 100.0 * nb / max(1, total)
    pct_nw = 100.0 * nw / max(1, total)
    print(f"[PNG] {out_png} ({pw}x{ph}) client_md5={md5} uniq_colors={uniq} nonblack={pct_nb:.1f}% nonwhite={pct_nw:.1f}%")
    if uniq <= 2 or nb == 0 or nw == 0:
        errors.append(f"{out_png}: monochrome/blank frame (uniq={uniq}, nonblack={nb}, nonwhite={nw})")
    if md5 in seen_md5:
        errors.append(f"{out_png}: duplicate client MD5 {md5} (same as {seen_md5[md5]})")
    seen_md5[md5] = out_png

if errors:
    for e in errors:
        print("VALIDATION FAIL:", e, file=sys.stderr)
    sys.exit(4)
print(f"[OK] Validated {len(seen_md5)} unique non-monochrome PNG(s).")
PY
}

# Rule 7: Try hidden `open -g -j -n` first; if hidden window yields blank/no-window capture,
# fall back to `open -g -n` (background behind other apps, never steals focus).
if run_once "hidden"; then
  exit 0
else
  RC=$?
  if [ "${RC}" -eq 5 ]; then
    exit 5
  fi
  echo "Hidden mode (-g -j -n) yielded blank/unavailable capture (rc=${RC}); retrying in background mode (open -g -n, no focus)..."
  run_once "bg"
fi
