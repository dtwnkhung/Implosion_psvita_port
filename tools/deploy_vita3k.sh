#!/usr/bin/env bash
# Stage Implosion v1.5.6 assets & deploy build_vita/implosion_vita.vpk to Vita3K IMPL00001 ONLY.
set -euo pipefail

VITA3K_FS="$HOME/Library/Application Support/Vita3K/Vita3K/fs/ux0"
APP_DIR="$VITA3K_FS/app/IMPL00001"
DATA_DIR="$VITA3K_FS/data/implosion"
EXTRACTED="../Implosion_never_lost_hope/extracted"

mkdir -p "$APP_DIR" "$DATA_DIR"

# 1. Deploy eboot.bin & sce_sys/param.sfo from current build_vita/implosion_vita.vpk
unzip -qo build_vita/implosion_vita.vpk -d "$APP_DIR"
echo "[OK] Installed IMPL00001 eboot.bin & param.sfo -> $APP_DIR"

# 2. Stage native .so + decrypted metadata (idempotent)
if [ ! -f "$DATA_DIR/libmain.so" ]; then
  cp "$EXTRACTED/apk/lib/armeabi-v7a/libmain.so" "$DATA_DIR/libmain.so"
fi
if [ ! -f "$DATA_DIR/libunity.so" ]; then
  cp "$EXTRACTED/apk/lib/armeabi-v7a/libunity.so" "$DATA_DIR/libunity.so"
fi
if [ ! -f "$DATA_DIR/libil2cpp.so" ] || [ ! -f "$DATA_DIR/global-metadata.dat" ]; then
  python3 tools/unpack_appguard.py --apk-dir "$EXTRACTED/apk" --out-dir "$DATA_DIR"
fi

# 3. Symlink APK & OBB (prefer repacked STORED Vita OBB if generated via tools/repack_obb.py)
ABS_EXTRACTED="$(cd "$EXTRACTED" && pwd)"
ln -sf "$ABS_EXTRACTED/com.rayark.implosion.apk" "$DATA_DIR/com.rayark.implosion.apk"
VITA_OBB="../Implosion_never_lost_hope/vita_obb/main.200463000.com.rayark.implosion.obb"
if [ -f "$VITA_OBB" ]; then
  ABS_VITA_OBB="$(cd "$(dirname "$VITA_OBB")" && pwd)/$(basename "$VITA_OBB")"
  ln -sf "$ABS_VITA_OBB" "$DATA_DIR/main.200463000.com.rayark.implosion.obb"
  echo "[OK] Linked repacked STORED OBB -> $ABS_VITA_OBB"
else
  ln -sf "$ABS_EXTRACTED/Android/obb/com.rayark.implosion/main.200463000.com.rayark.implosion.obb" \
         "$DATA_DIR/main.200463000.com.rayark.implosion.obb"
fi

# Also copy APK assets/bin/Data/ for direct filesystem fallback
mkdir -p "$DATA_DIR/assets"
if [ ! -d "$DATA_DIR/assets/bin" ]; then
  cp -R "$EXTRACTED/apk/assets/bin" "$DATA_DIR/assets/bin"
  cp "$DATA_DIR/global-metadata.dat" "$DATA_DIR/assets/bin/Data/Managed/Metadata/global-metadata.dat"
fi

ls -lh "$APP_DIR/eboot.bin" "$DATA_DIR/libmain.so" "$DATA_DIR/libunity.so" "$DATA_DIR/libil2cpp.so" "$DATA_DIR/global-metadata.dat"
