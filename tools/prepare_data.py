#!/usr/bin/env python3
"""
All-in-one PC data preparation helper for Implosion: Never Lose Hope -> PS Vita (IMPL00001).

Takes a legally owned Android v1.5.6 APK + OBB (or XAPK) and produces a ready-to-copy
`ux0:data/implosion/` directory in one command:
  1. Verifies & extracts libmain.so and libunity.so (armeabi-v7a)
  2. Statically unpacks/decrypts AppGuard-protected libil2cpp.so and global-metadata.dat
  3. Extracts APK assets/bin/ (with decrypted metadata) and copies com.rayark.implosion.apk
  4. Repacks the OBB into 100% STORED 4 KB-aligned ZIP32 (`main.200463000.com.rayark.implosion.obb`)
  5. Optionally extracts titlescreen_bg.vbg / Vita MP4s and writes a default config.ini
"""

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import repack_obb  # noqa: E402
import unpack_appguard  # noqa: E402

EXPECTED_LIBMAIN_SHA256 = "b40170e1d29e3e2a020acbdf2d4a6ecb801e53962a79ec93de24d8ca996ebf87"
EXPECTED_LIBUNITY_SHA256 = "7fc3e4ae6b0e7f0a9568b4dbf8aa512dd1d18a84f688fca6dd5bd9506bac889d"

OBB_FILENAME = "main.200463000.com.rayark.implosion.obb"
APK_FILENAME = "com.rayark.implosion.apk"
CHUNK_SIZE = 4 * 1024 * 1024

DEFAULT_CONFIG_INI = """\
# Implosion: Never Lose Hope PS Vita runtime config (ux0:data/implosion/config.ini)
# All keys are optional; defaults shown below.

show_fps=0            # 1 to show live FPS/RAM HUD at launch (or toggle in-game with L+R+SELECT)
render_scale=100      # 100 = 960x544 native (default), 75 = 720x408 Vita HW scaler, 67 = 640x368
fps_cap=0             # 0 = unlocked/60Hz vsync, 30 = 30 FPS frame pacer
max_tex_dim=512       # 256..1024 max 2D UI/HUD texture dimension
max_3d_tex_dim=512    # 128..512 max mipmapped 3D scene texture dimension
video_enabled=1       # 0 to force static menu fallback instead of SceAvPlayer
loading_overlay=1     # 0 = hide the port's in-game loading / shader-compile banners
boot_screen=1         # 0 = plain black screen while the port boots

# Optional runtime hooks into libil2cpp.so (all disabled by default -> 0 guest binary hooks):
# unlock_full_version is on by default (no Google Play Billing on Vita); set 0 to keep the Trial wall.
# Set unlock_all_progress=1 to unlock all Chapters, stages, Expert/Pilot VR & Warmechs immediately.
# Set unlock_all_skills_stats=1 to max Warmech Lv30 stats + 9,999,999 Credits & unlock all ARK skills/chips in shop.
# Set no_skill_cooldown=1 to cast active skills with zero cooldown (no OVERHEAT wait).
# Set no_skill_energy_cost=1 to cast active skills without spending Rage energy (works even at 0 Rage).
# Set one_hit_kill=1 to kill enemies in a single hit (Player & Allies are protected).
unlock_full_version=1
unlock_all_progress=0
unlock_all_skills_stats=0
no_skill_cooldown=0
no_skill_energy_cost=0
one_hit_kill=0
"""


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(CHUNK_SIZE)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def safe_copy_file(src: str, dst: str) -> None:
    os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
    if os.path.exists(dst) and os.path.samefile(src, dst):
        return
    shutil.copy2(src, dst)


def extract_zip_entry_stream(zf: zipfile.ZipFile, member_name: str, dst_path: str) -> None:
    os.makedirs(os.path.dirname(os.path.abspath(dst_path)), exist_ok=True)
    with zf.open(member_name, "r") as src_f, open(dst_path, "wb") as dst_f:
        shutil.copyfileobj(src_f, dst_f, CHUNK_SIZE)


def find_xapk_member(zf: zipfile.ZipFile, preferred_name: str, suffix: str) -> str:
    names = [zi.filename for zi in zf.infolist() if not zi.is_dir()]
    for name in names:
        if os.path.basename(name) == preferred_name:
            return name
    for name in names:
        if name.lower().endswith(suffix):
            return name
    raise RuntimeError(f"Could not locate any '*{suffix}' entry inside XAPK archive")


def safe_extract_apk_assets_bin(zf: zipfile.ZipFile, out_dir: str) -> int:
    count = 0
    out_dir_abs = os.path.abspath(out_dir)
    for zi in zf.infolist():
        if zi.is_dir() or not zi.filename.startswith("assets/bin/"):
            continue
        rel = zi.filename
        if rel.startswith("/") or "\\" in rel or ".." in rel.split("/"):
            raise RuntimeError(f"Unsafe path in APK archive: {rel!r}")
        dst_path = os.path.abspath(os.path.join(out_dir_abs, rel))
        if not dst_path.startswith(out_dir_abs + os.sep):
            raise RuntimeError(f"Escaping target path rejected: {rel!r}")
        extract_zip_entry_stream(zf, zi.filename, dst_path)
        count += 1
    return count


def prepare_from_apk(apk_path: str, out_dir: str, tmp_dir: str) -> None:
    print(f"[prepare_data] Reading APK: {apk_path}")
    required = [
        "lib/armeabi-v7a/libmain.so",
        "lib/armeabi-v7a/libunity.so",
        "lib/armeabi-v7a/libil2cpp.so",
        "assets/bin/Data/Managed/Metadata/global-metadata.dat",
    ]
    with zipfile.ZipFile(apk_path, "r") as zf:
        names = {zi.filename for zi in zf.infolist()}
        missing = [r for r in required if r not in names]
        if missing:
            raise RuntimeError(
                "APK is missing required Android v1.5.6 (versionCode 200463000, armeabi-v7a) entries: "
                + ", ".join(missing)
            )

        out_libmain = os.path.join(out_dir, "libmain.so")
        extract_zip_entry_stream(zf, "lib/armeabi-v7a/libmain.so", out_libmain)
        got_main = sha256_file(out_libmain)
        if got_main != EXPECTED_LIBMAIN_SHA256:
            raise RuntimeError(
                f"libmain.so SHA-256 mismatch (Android v1.5.6 required): got {got_main}, expected {EXPECTED_LIBMAIN_SHA256}"
            )
        print(f"[OK] Verified libmain.so -> {out_libmain} ({os.path.getsize(out_libmain):,} B, sha256={got_main[:16]}...)")

        out_libunity = os.path.join(out_dir, "libunity.so")
        extract_zip_entry_stream(zf, "lib/armeabi-v7a/libunity.so", out_libunity)
        got_unity = sha256_file(out_libunity)
        if got_unity != EXPECTED_LIBUNITY_SHA256:
            raise RuntimeError(
                f"libunity.so SHA-256 mismatch (Android v1.5.6 required): got {got_unity}, expected {EXPECTED_LIBUNITY_SHA256}"
            )
        print(f"[OK] Verified libunity.so -> {out_libunity} ({os.path.getsize(out_libunity):,} B, sha256={got_unity[:16]}...)")

        packed_il2cpp = os.path.join(tmp_dir, "libil2cpp.packed.so")
        enc_metadata = os.path.join(tmp_dir, "global-metadata.enc.dat")
        extract_zip_entry_stream(zf, "lib/armeabi-v7a/libil2cpp.so", packed_il2cpp)
        extract_zip_entry_stream(zf, "assets/bin/Data/Managed/Metadata/global-metadata.dat", enc_metadata)

        out_il2cpp = os.path.join(out_dir, "libil2cpp.so")
        out_metadata = os.path.join(out_dir, "global-metadata.dat")
        unpack_appguard.unpack_libil2cpp(packed_il2cpp, out_il2cpp)
        unpack_appguard.decrypt_metadata(enc_metadata, out_metadata)

        n_assets = safe_extract_apk_assets_bin(zf, out_dir)
        dst_meta_bin = os.path.join(out_dir, "assets", "bin", "Data", "Managed", "Metadata", "global-metadata.dat")
        safe_copy_file(out_metadata, dst_meta_bin)
        print(f"[OK] Extracted {n_assets} files under {os.path.join(out_dir, 'assets', 'bin')} (with decrypted metadata)")

    out_apk = os.path.join(out_dir, APK_FILENAME)
    safe_copy_file(apk_path, out_apk)
    print(f"[OK] Copied APK -> {out_apk} ({os.path.getsize(out_apk):,} B)")


def inspect_repack_omitted(report_path: str) -> int:
    if not os.path.isfile(report_path):
        return -1
    with open(report_path, "r", encoding="utf-8") as rf:
        text = rf.read()
    m = re.search(r"Entries omitted[^:]*:\s*(\d+)", text)
    return int(m.group(1)) if m else -1


def parse_args():
    ap = argparse.ArgumentParser(
        description="Prepare a complete PS Vita `ux0:data/implosion/` folder from Android v1.5.6 APK + OBB (or XAPK)."
    )
    ap.add_argument("--xapk", default=None, help="Path to Android v1.5.6 .xapk archive")
    ap.add_argument("--apk", default=None, help="Path to Android v1.5.6 com.rayark.implosion.apk")
    ap.add_argument("--obb", default=None, help="Path to Android v1.5.6 OBB (main.200463000.com.rayark.implosion.obb)")
    ap.add_argument("-o", "--out-dir", required=True, help="Output directory ready to copy to ux0:data/implosion/")
    ap.add_argument("--donor", default=None, help="Optional clean donor APK/OBB for recovering corrupt mirror OBB entries")
    ap.add_argument("--align", type=int, default=4096, help="OBB STORED alignment in bytes (default: 4096)")
    ap.add_argument("--skip-repack", action="store_true", help="Copy OBB as-is without Deflate->STORED repacking (slower load on Vita)")
    ap.add_argument("--skip-obb", action="store_true", help="Skip OBB processing (extract/unpack APK files only)")
    ap.add_argument(
        "--transcode-movies",
        choices=("none", "title", "all"),
        default="none",
        help="Optional ffmpeg+Pillow transcoding into <out-dir>/movie_vita (default: none)",
    )
    ap.add_argument(
        "--write-config",
        action="store_true",
        help="Write a default commented config.ini (all runtime hooks off) if not already present",
    )
    return ap.parse_args()


def main() -> int:
    args = parse_args()

    if not args.xapk and not args.apk:
        print("[ERROR] Must provide --apk <path> or --xapk <path>.", file=sys.stderr)
        return 2
    if not args.xapk and not args.skip_obb and not args.obb:
        print("[ERROR] Must provide --obb <path> (or --xapk <path>, or pass --skip-obb).", file=sys.stderr)
        return 2
    if args.xapk and not os.path.isfile(args.xapk):
        print(f"[ERROR] XAPK not found: {args.xapk}", file=sys.stderr)
        return 2
    if args.apk and not os.path.isfile(args.apk):
        print(f"[ERROR] APK not found: {args.apk}", file=sys.stderr)
        return 2
    if args.obb and not args.skip_obb and not os.path.isfile(args.obb):
        print(f"[ERROR] OBB not found: {args.obb}", file=sys.stderr)
        return 2
    if args.donor and not os.path.isfile(args.donor):
        print(f"[ERROR] Donor archive not found: {args.donor}", file=sys.stderr)
        return 2

    out_dir = os.path.abspath(args.out_dir)
    os.makedirs(out_dir, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="implosion_prep_") as tmp_dir:
        apk_path = args.apk
        obb_path = args.obb

        if args.xapk:
            print(f"[prepare_data] Inspecting XAPK: {args.xapk}")
            with zipfile.ZipFile(args.xapk, "r") as zf_xapk:
                if not apk_path:
                    member_apk = find_xapk_member(zf_xapk, APK_FILENAME, ".apk")
                    apk_path = os.path.join(tmp_dir, APK_FILENAME)
                    print(f"[prepare_data] Extracting APK entry '{member_apk}' from XAPK...")
                    extract_zip_entry_stream(zf_xapk, member_apk, apk_path)
                if not args.skip_obb and not obb_path:
                    member_obb = find_xapk_member(zf_xapk, OBB_FILENAME, ".obb")
                    obb_path = os.path.join(tmp_dir, OBB_FILENAME)
                    print(f"[prepare_data] Extracting OBB entry '{member_obb}' from XAPK...")
                    extract_zip_entry_stream(zf_xapk, member_obb, obb_path)

        prepare_from_apk(apk_path, out_dir, tmp_dir)

        dst_obb = os.path.join(out_dir, OBB_FILENAME)
        obb_status = "skipped (--skip-obb)"
        if not args.skip_obb:
            if args.skip_repack:
                safe_copy_file(obb_path, dst_obb)
                obb_status = f"copied raw (--skip-repack, {os.path.getsize(dst_obb):,} B)"
                print(
                    "[WARN] OBB copied without Deflate->STORED repacking; PS Vita CPU decompression will cause slower load times."
                )
            else:
                report_path = os.path.join(out_dir, "repack_report.txt")
                rc = repack_obb.repack_obb(
                    obb_path,
                    dst_obb,
                    align=args.align,
                    report_path=report_path,
                    donor_path=args.donor,
                )
                if rc != 0:
                    raise RuntimeError(f"repack_obb exited with code {rc}")
                omitted = inspect_repack_omitted(report_path)
                if omitted == 0:
                    print(f"[OK] Clean OBB (0 omitted) -> {dst_obb} ({os.path.getsize(dst_obb):,} B)")
                    obb_status = f"clean STORED 4KB-aligned (0 omitted, {os.path.getsize(dst_obb):,} B)"
                else:
                    print(
                        f"[WARN] {omitted} corrupt entries omitted — obtain a clean Google Play v1.5.6 OBB "
                        "for full 69/69 scene integrity (see repack_report.txt)."
                    )
                    obb_status = f"repacked with {omitted} omitted corrupt entries ({os.path.getsize(dst_obb):,} B)"

        if args.transcode_movies != "none" and not args.skip_obb:
            movie_out = os.path.join(out_dir, "movie_vita")
            transcode_py = os.path.join(TOOLS_DIR, "transcode_movies.py")
            cmd = [sys.executable, transcode_py, "--obb", dst_obb, "--out-dir", movie_out]
            if args.transcode_movies == "all":
                cmd.append("--all")
            print(f"[prepare_data] Running optional movie transcoding ({args.transcode_movies})...")
            try:
                subprocess.run(cmd, check=True)
            except (FileNotFoundError, subprocess.CalledProcessError) as exc:
                print(
                    f"[WARN] Movie transcoding failed ({exc}); skipping movie_vita "
                    "(requires ffmpeg + Pillow; core data preparation succeeded)."
                )
        elif args.transcode_movies != "none" and args.skip_obb:
            print("[WARN] --transcode-movies ignored because --skip-obb was specified.")

        if args.write_config:
            cfg_path = os.path.join(out_dir, "config.ini")
            if os.path.exists(cfg_path):
                print(f"[OK] Preserved existing config.ini (not overwritten): {cfg_path}")
            else:
                with open(cfg_path, "w", encoding="utf-8") as cf:
                    cf.write(DEFAULT_CONFIG_INI)
                print(f"[OK] Wrote default config.ini (all hooks off) -> {cfg_path}")

    print("\n=== PS Vita Data Preparation Summary ===")
    print(f"  Output dir  : {out_dir}")
    print(f"  libmain.so  : {os.path.getsize(os.path.join(out_dir, 'libmain.so')):,} B")
    print(f"  libunity.so : {os.path.getsize(os.path.join(out_dir, 'libunity.so')):,} B")
    print(f"  libil2cpp   : {os.path.getsize(os.path.join(out_dir, 'libil2cpp.so')):,} B")
    print(f"  metadata    : {os.path.getsize(os.path.join(out_dir, 'global-metadata.dat')):,} B")
    print(f"  APK copy    : {os.path.getsize(os.path.join(out_dir, APK_FILENAME)):,} B")
    print(f"  OBB status  : {obb_status}")
    print("\nNext steps:")
    print(f"  1. Copy all contents of '{out_dir}' into 'ux0:data/implosion/' on your PS Vita (or Vita3K fs).")
    print("  2. Install 'implosion_vita.vpk' via VitaShell (PS Vita) or File -> Install .vpk (Vita3K).")
    print("  3. Optional: edit 'ux0:data/implosion/config.ini' (both unlock hooks are off by default).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
