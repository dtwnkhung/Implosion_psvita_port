#!/usr/bin/env bash
# Rule-7 compliant background end-to-end M5 Chapter 1 test for IMPL00001.
# - Launches Vita3K hidden (open -g -j -n), never steals focus, never sends real mouse/key events
# - Drives Menu -> CAMPAIGN -> Chapter 1-1 intro -> tutorial -> 3D HUD & movement via replay.txt
# - Dumps native 960x544 framebuffers via glReadPixels -> PPM -> PNG and validates distinct MD5s
set -euo pipefail

OUT_PREFIX="${1:-analysis/verify/m5_final}"
FILES_DIR="${HOME}/Library/Application Support/Vita3K/Vita3K/fs/ux0/data/implosion/files"

TMP_REPLAY=$(mktemp /tmp/impl_replay_ch1.XXXXXX)
trap 'rm -f "${TMP_REPLAY}"' EXIT

cat > "${TMP_REPLAY}" <<'EOF'
# Fallback cancel if Google Play timeout flyout ever appears (should NOT happen with M5 GPG stub)
touch T+30 T+36 389 307

# 1. Capture instant Main Menu (no Google Play timeout dialog)
cap M+50 menu_notimeout

# 2. Tap CAMPAIGN at (480, 380) in 960x544 screen coords
touch M+65 M+72 480 380

# 3. Wait ~18s (1080 frames at 60fps, fewer during loading) -> capture Chapter 1-1 intro radio
cap M+420 intro

# 4. Skip intro radio dialogue lines with CROSS presses
btn M+440 M+446 CROSS
btn M+470 M+476 CROSS
btn M+500 M+506 CROSS
btn M+530 M+536 CROSS
btn M+560 M+566 CROSS
btn M+590 M+596 CROSS
btn M+620 M+626 CROSS
btn M+650 M+656 CROSS
btn M+680 M+686 CROSS
btn M+710 M+716 CROSS
btn M+740 M+746 CROSS
btn M+770 M+776 CROSS
btn M+800 M+806 CROSS
btn M+830 M+836 CROSS
btn M+860 M+866 CROSS

# 5. Capture movement tutorial popup, then dismiss CONFIRM (778, 424) + CROSS
cap M+920 tutorial
touch M+940 M+948 778 424
btn M+970 M+976 CROSS

# 6. Capture live 3D Chapter 1-1 HUD (1P JAKE LV 1 + Warmech Avalon)
cap M+1040 hud

# 7. Move Avalon diagonally (UP+RIGHT D-Pad + analog stick) and perform melee combo (SQUARE/CROSS)
btn M+1060 M+1115 UP+RIGHT
stick M+1060 M+1115 240 20 128 128
btn M+1125 M+1131 SQUARE
btn M+1140 M+1146 SQUARE
btn M+1155 M+1161 SQUARE
btn M+1170 M+1176 CROSS

# 8. Capture post-movement / combat 3D frame and exit cleanly
cap M+1190 combat
quit M+1200
EOF

./tools/vita3k_bg_run.sh "${TMP_REPLAY}" "${OUT_PREFIX}" 140

LOG_TO_CHECK="${OUT_PREFIX}.eboot.log"
[ -s "${LOG_TO_CHECK}" ] || LOG_TO_CHECK="${OUT_PREFIX}.log"

echo "=== Key events ([GPG] / [MEM-TEX] / [PERF] / [AUDIO] / [CAP] / [REPLAY]) ==="
grep -E '\[GPG\]|\[MEM-TEX\]|\[PERF\]|\[AUDIO\]|\[CAP\]|\[REPLAY\]|\[INPUT\]|\[SAVE\]|SocialManager|Start Menu|Could not allocate|FAILED' "${LOG_TO_CHECK}" | grep -v "Timer =" | tail -n 80 || true
echo "=== Files in ux0:data/implosion/files ==="
find "${FILES_DIR}" -maxdepth 3 -ls 2>/dev/null || true
