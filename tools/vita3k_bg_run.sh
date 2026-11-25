#!/usr/bin/env bash
# Shared Rule-7 compliant background Vita3K runner for IMPL00001 ONLY.
# - Builds test eboot with -DIMPL_TEST_HARNESS=ON into build_vita_test/ (keeps release build_vita/ clean)
# - Launches Vita3K hidden & without focus: open -g -j -n -a /Applications/Vita3K.app --args ...
# - Tracks ONLY the newly spawned IMPL00001 PID via pgrep, terminates ONLY that PID
# - Strictly headless/background: no focus stealing, no host input events, no screen capture, no global pkill
# - Converts ux0:data/implosion/cap/*.ppm -> PNG and verifies distinct MD5 + non-monochrome pixels
set -euo pipefail

REPLAY_SRC="${1:?Usage: vita3k_bg_run.sh <replay_file> <out_prefix> [timeout_secs]}"
OUT_PREFIX="${2:?Usage: vita3k_bg_run.sh <replay_file> <out_prefix> [timeout_secs]}"
TIMEOUT_SECS="${3:-90}"

VITA_APP_DIR="${HOME}/Library/Application Support/Vita3K/Vita3K/fs/ux0/app/IMPL00001"
VITA_DATA_DIR="${HOME}/Library/Application Support/Vita3K/Vita3K/fs/ux0/data/implosion"
CAP_DIR="${VITA_DATA_DIR}/cap"
REPLAY_DST="${VITA_DATA_DIR}/replay.txt"
EBOOT_LOG="${VITA_DATA_DIR}/implosion.log"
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

# 2. Stage replay script and clear previous captures/logs
rm -f "${CAP_DIR}"/*.ppm "${OUT_PREFIX}"*.png "${VITA_LOG}" "${EBOOT_LOG}"
cp -f "${REPLAY_SRC}" "${REPLAY_DST}"

# Snapshot any pre-existing Vita3K IMPL00001 PIDs (never touch them)
BEFORE_PIDS=$(pgrep -f "Vita3K.*IMPL00001" 2>/dev/null | sort || true)
VITA_PID=""

# Create a temporary Vita3K config copy with surface sync enabled so glReadPixels reads real GPU pixels
# without modifying the user's global Vita3K config.yml.
TMP_CFG=$(mktemp /tmp/vita3k_impl_cfg.XXXXXX.yml)
USER_CFG="${HOME}/Library/Application Support/Vita3K/Vita3K/config.yml"
if [ -f "${USER_CFG}" ]; then
  sed -e 's/^disable-surface-sync: true/disable-surface-sync: false/' \
      "${USER_CFG}" > "${TMP_CFG}"
else
  printf "disable-surface-sync: false\n" > "${TMP_CFG}"
fi

cleanup() {
  rm -f "${REPLAY_DST}" "${TMP_CFG}"
  if [ -n "${VITA_PID}" ] && kill -0 "${VITA_PID}" 2>/dev/null; then
    kill -TERM "${VITA_PID}" 2>/dev/null || true
    sleep 1
    kill -KILL "${VITA_PID}" 2>/dev/null || true
  fi
}
trap cleanup EXIT

# 3. Launch Vita3K hidden & in background (NEVER steals focus)
open -g -j -n -o "${VITA_LOG}" --stderr "${VITA_LOG}" \
  -a /Applications/Vita3K.app --args -f -w -c "${TMP_CFG}" --frontend sdl -r IMPL00001

# Discover the newly spawned PID for IMPL00001
for _ in $(seq 1 30); do
  AFTER_PIDS=$(pgrep -f "Vita3K.*IMPL00001" 2>/dev/null | sort || true)
  NEW_PID=$(comm -13 <(printf "%s\n" "${BEFORE_PIDS}" | sed '/^$/d') \
                     <(printf "%s\n" "${AFTER_PIDS}" | sed '/^$/d') | head -n 1 || true)
  if [ -n "${NEW_PID}" ]; then
    VITA_PID="${NEW_PID}"
    break
  fi
  sleep 0.2
done

if [ -z "${VITA_PID}" ]; then
  echo "ERROR: Could not locate newly launched Vita3K PID for IMPL00001" >&2
  exit 2
fi
echo "Launched hidden background Vita3K PID=${VITA_PID} (timeout=${TIMEOUT_SECS}s)"

# 4. Wait for replay quit or timeout (guarded by perl alarm per Rule 4)
set +e
perl -e '
  my ($pid, $limit, $log) = @ARGV;
  alarm($limit);
  $SIG{ALRM} = sub { exit 124; };
  while (kill(0, $pid)) {
    if (-f $log) {
      open(my $fh, "<", $log);
      if ($fh) {
        seek($fh, -8192, 2) if (-s $log > 8192);
        local $/;
        my $tail = <$fh>;
        close($fh);
        if (defined $tail && ($tail =~ /\[REPLAY\] Reached quit frame/ || $tail =~ /The app exited with code/)) {
          select(undef, undef, undef, 0.8);
          exit 0;
        }
        if (defined $tail && ($tail =~ /\[invalid_access\]/ || $tail =~ /Could not allocate memory/)) {
          print STDERR "EARLY ABORT: detected guest crash/OOM in log\n";
          exit 125;
        }
      }
    }
    select(undef, undef, undef, 0.25);
  }
  exit 0;
' "${VITA_PID}" "${TIMEOUT_SECS}" "${VITA_LOG}"
WAIT_RC=$?
set -e

if [ "${WAIT_RC}" -eq 124 ]; then
  echo "Reached timeout (${TIMEOUT_SECS}s) for PID=${VITA_PID}; stopping cleanly."
elif [ "${WAIT_RC}" -eq 125 ]; then
  echo "Aborted PID=${VITA_PID} early due to guest crash/OOM in ${VITA_LOG}."
fi

cleanup
trap - EXIT

# If stdout redirection was empty or truncated, ensure full eboot log is saved next to captures
if [ ! -s "${VITA_LOG}" ] && [ -s "${EBOOT_LOG}" ]; then
  cp -f "${EBOOT_LOG}" "${VITA_LOG}"
elif [ -s "${EBOOT_LOG}" ]; then
  cp -f "${EBOOT_LOG}" "${OUT_PREFIX}.eboot.log"
fi

# 5. Convert captured PPMs -> PNGs and validate distinct MD5 + non-monochrome content
python3 - "${CAP_DIR}" "${OUT_PREFIX}" <<'PY'
import glob, hashlib, os, struct, sys, zlib

cap_dir, out_prefix = sys.argv[1], sys.argv[2]
ppms = sorted(glob.glob(os.path.join(cap_dir, "*.ppm")))
if not ppms:
    print(f"ERROR: No PPM captures found in {cap_dir}", file=sys.stderr)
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

seen_md5 = {}
errors = []
for ppm in ppms:
    stem = os.path.splitext(os.path.basename(ppm))[0]
    out_png = f"{out_prefix}_{stem}.png" if not out_prefix.endswith(".png") else out_prefix
    with open(ppm, "rb") as f:
        magic = f.readline().strip()
        if magic != b"P6":
            errors.append(f"{ppm}: invalid magic {magic!r}")
            continue
        line = f.readline()
        while line.startswith(b"#"):
            line = f.readline()
        w, h = map(int, line.split())
        maxv = int(f.readline().strip())
        rgb = f.read()
    if len(rgb) != w * h * 3 or maxv != 255:
        errors.append(f"{ppm}: truncated/bad size {len(rgb)} != {w*h*3}")
        continue
    write_png_rgb(out_png, w, h, rgb)
    md5 = hashlib.md5(rgb).hexdigest()
    # Check monochrome / blank (sample stride 17 pixels for speed + full range check)
    sample = [rgb[i:i+3] for i in range(0, len(rgb), 3 * 17)]
    uniq = len(set(sample))
    nonblack = sum(1 for p in sample if p != b"\x00\x00\x00")
    nonwhite = sum(1 for p in sample if p != b"\xff\xff\xff")
    pct_nb = 100.0 * nonblack / max(1, len(sample))
    print(f"[PNG] {out_png} ({w}x{h}) md5={md5} uniq_colors={uniq} nonblack={pct_nb:.1f}%")
    if uniq <= 1 or nonblack == 0 or nonwhite == 0:
        errors.append(f"{out_png}: monochrome/blank frame (uniq={uniq}, nonblack={nonblack}, nonwhite={nonwhite})")
    if md5 in seen_md5:
        errors.append(f"{out_png}: duplicate MD5 {md5} (same as {seen_md5[md5]})")
    seen_md5[md5] = out_png

if errors:
    for e in errors:
        print("VALIDATION FAIL:", e, file=sys.stderr)
    sys.exit(4)
print(f"[OK] Validated {len(seen_md5)} unique non-monochrome PNG(s).")
PY
