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

# 1. Capture instant Main Menu (no Google Play timeout dialog; M+90 ensures full fade-in & window resize)
cap M+90 menu_notimeout

# 2. Tap CAMPAIGN at (480, 380) in 960x544 screen coords
touch M+110 M+118 480 380

# 3. Wait for Chapter 1-1 fade-in & radio dialogue portrait -> capture intro
cap M+605 intro

# 4. Skip the 12 intro radio dialogue lines with CROSS presses (stop before extra press opens Pause)
btn M+630 M+636 CROSS
btn M+660 M+666 CROSS
btn M+690 M+696 CROSS
btn M+720 M+726 CROSS
btn M+750 M+756 CROSS
btn M+780 M+786 CROSS
btn M+810 M+816 CROSS
btn M+840 M+846 CROSS
btn M+870 M+876 CROSS
btn M+900 M+906 CROSS
btn M+930 M+936 CROSS
btn M+960 M+966 CROSS

# 5. Capture movement tutorial popup, then dismiss CONFIRM (EventSystem target=button_ok -> CROSS)
cap M+1030 tutorial
btn M+1055 M+1063 CROSS
touch M+1075 M+1083 810 465

# 6. Capture live 3D Chapter 1-1 HUD (1P JAKE LV 1 + Warmech Avalon)
cap M+1130 hud

# 7. Move Avalon diagonally (UP+RIGHT D-Pad + analog stick) and perform melee combo via touch attack button
btn M+1150 M+1235 UP+RIGHT
stick M+1150 M+1235 240 20 128 128
touch M+1245 M+1253 860 440
touch M+1260 M+1268 860 440
touch M+1275 M+1283 860 440

# 8. Capture post-movement / combat 3D frame and exit cleanly (leave 50 frames for window capture)
cap M+1285 combat
quit M+1335
EOF

./tools/vita3k_bg_run.sh "${TMP_REPLAY}" "${OUT_PREFIX}" 140

LOG_TO_CHECK="${OUT_PREFIX}.eboot.log"
[ -s "${LOG_TO_CHECK}" ] || LOG_TO_CHECK="${OUT_PREFIX}.log"

echo "=== Key events ([GPG] / [MEM-TEX] / [PERF] / [AUDIO] / [CAP] / [REPLAY]) ==="
grep -E '\[GPG\]|\[MEM-TEX\]|\[PERF\]|\[AUDIO\]|\[CAP\]|\[REPLAY\]|\[INPUT\]|\[SAVE\]|SocialManager|Start Menu|Could not allocate|FAILED' "${LOG_TO_CHECK}" | grep -v "Timer =" | tail -n 80 || true
echo "=== Files in ux0:data/implosion/files ==="
find "${FILES_DIR}" -maxdepth 3 -ls 2>/dev/null || true
