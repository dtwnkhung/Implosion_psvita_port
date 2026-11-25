#!/usr/bin/env bash
# macOS-safe timeout wrapper using perl alarm (macOS lacks GNU `timeout`).
# Usage: tools/run_with_timeout.sh <seconds> <command> [args...]
set -euo pipefail
if [ $# -lt 2 ]; then
  echo "Usage: $0 <seconds> <command> [args...]" >&2
  exit 2
fi
SECS="$1"
shift
exec perl -e 'alarm shift @ARGV; exec @ARGV or die "exec failed: $!\n"' "$SECS" "$@"
