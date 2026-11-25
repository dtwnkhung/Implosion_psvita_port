#!/usr/bin/env bash
# Rule-7 compliant background interactive Menu + Input + Save verification for IMPL00001.
# Injects replay.txt touch/gamepad input inside eboot & dumps framebuffer via glReadPixels.
set -euo pipefail

OUT_PREFIX="${1:-analysis/verify/m4_interactive}"
FILES_DIR="${HOME}/Library/Application Support/Vita3K/Vita3K/fs/ux0/data/implosion/files"

TMP_REPLAY=$(mktemp /tmp/impl_replay_menu.XXXXXX)
trap 'rm -f "${TMP_REPLAY}"' EXIT

cat > "${TMP_REPLAY}" <<'EOF'
# If timeout flyout ever appears, tap CANCEL (389, 307); with M5 GPG stub, M fires instantly!
touch T+30 T+36 389 307
# Capture Main Menu immediately after Presenter On (no Google Play timeout dialog)
cap M+45 menu_notimeout
# Press D-Pad Down / Cross to activate gamepad focus on Main Menu
btn M+60 M+66 DOWN
cap M+85 menu_gamepad_focus
quit M+95
EOF

./tools/vita3k_bg_run.sh "${TMP_REPLAY}" "${OUT_PREFIX}" 75

LOG_TO_CHECK="${OUT_PREFIX}.eboot.log"
[ -s "${LOG_TO_CHECK}" ] || LOG_TO_CHECK="${OUT_PREFIX}.log"

echo "=== [GPG] / [INPUT] / [SAVE] / [PERF] / [AUDIO] summary ==="
grep -E '\[GPG\]|\[INPUT\]|\[SAVE\]|\[PERF\]|\[AUDIO\]|\[CAP\]|Start Menu|SocialManager' "${LOG_TO_CHECK}" | grep -v "Timer =" | tail -n 45 || true
echo "=== Persistent files in ux0:data/implosion/files ==="
ls -la "${FILES_DIR}" || true
[ -f "${FILES_DIR}/playerprefs.ini" ] && cat "${FILES_DIR}/playerprefs.ini" || true
