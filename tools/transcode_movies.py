#!/usr/bin/env python3
"""
Transcode Implosion OBB MP4 videos to PS Vita SceAvPlayer-friendly 512x288 H.264 Baseline L3.0
and extract the static titlescreen fallback background (titlescreen_bg.vbg).

Usage:
  python3 tools/transcode_movies.py \
      --obb ../Implosion_never_lost_hope/extracted/Android/obb/com.rayark.implosion/main.200463000.com.rayark.implosion.obb \
      --out-dir "$HOME/Library/Application Support/Vita3K/Vita3K/fs/ux0/data/implosion/movie_vita"

Add --all to transcode all 31 OBB movies (otherwise transcodes titlescreen.mp4 + titlescreen_bg.vbg).
"""

import argparse
import os
import struct
import subprocess
import tempfile
import zipfile
from PIL import Image


def extract_vbg(mp4_path: str, out_vbg: str, width: int = 512, height: int = 288, timestamp: str = "12.0"):
    with tempfile.NamedTemporaryFile(suffix=".png", delete=False) as tf:
        tmp_png = tf.name
    try:
        subprocess.run(
            ["ffmpeg", "-y", "-ss", timestamp, "-i", mp4_path, "-vframes", "1", tmp_png],
            check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        img = Image.open(tmp_png).convert("RGBA").resize((width, height), Image.Resampling.LANCZOS)
        os.makedirs(os.path.dirname(out_vbg), exist_ok=True)
        with open(out_vbg, "wb") as f:
            f.write(struct.pack("<4I", 0x31474256, width, height, 0))  # 'VBG1'
            f.write(img.tobytes())
        print(f"  [OK] {out_vbg} ({width}x{height} RGBA VBG1, {os.path.getsize(out_vbg)} bytes)")
    finally:
        if os.path.exists(tmp_png):
            os.unlink(tmp_png)


def transcode_mp4(in_mp4: str, out_mp4: str, width: int = 512, height: int = 288):
    os.makedirs(os.path.dirname(out_mp4), exist_ok=True)
    cmd = [
        "ffmpeg", "-y", "-i", in_mp4,
        "-vf", f"scale={width}:{height}:flags=lanczos",
        "-c:v", "libx264", "-profile:v", "baseline", "-level", "3.0",
        "-pix_fmt", "yuv420p", "-b:v", "1200k", "-maxrate", "1600k", "-bufsize", "2400k",
        "-r", "30",
        "-c:a", "aac", "-b:a", "128k", "-ar", "48000", "-ac", "2",
        "-movflags", "+faststart",
        out_mp4,
    ]
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print(f"  [OK] {out_mp4} ({os.path.getsize(out_mp4) / (1024*1024):.2f} MB)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--obb", required=True, help="Path to main.200463000.com.rayark.implosion.obb")
    ap.add_argument("--out-dir", required=True, help="Target ux0:data/implosion/movie_vita directory")
    ap.add_argument("--all", action="store_true", help="Transcode all 31 OBB .mp4 files")
    ap.add_argument("--width", type=int, default=512)
    ap.add_argument("--height", type=int, default=288)
    args = ap.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)
    with zipfile.ZipFile(args.obb, "r") as zf:
        entries = [i for i in zf.infolist() if i.filename.lower().endswith(".mp4")]
        if not args.all:
            entries = [i for i in entries if "titlescreen.mp4" in i.filename.lower()]
        print(f"Processing {len(entries)} movie(s) from OBB -> {args.out_dir}")
        for info in entries:
            rel = info.filename
            if rel.lower().startswith("assets/"):
                rel = rel[7:]
            out_mp4 = os.path.join(args.out_dir, rel)
            with tempfile.NamedTemporaryFile(suffix=".mp4", delete=False) as tf:
                tmp_in = tf.name
            try:
                with zf.open(info, "r") as src, open(tmp_in, "wb") as dst:
                    while True:
                        chunk = src.read(1024 * 1024)
                        if not chunk:
                            break
                        dst.write(chunk)
                if "titlescreen.mp4" in rel.lower():
                    extract_vbg(tmp_in, os.path.join(args.out_dir, "titlescreen_bg.vbg"), args.width, args.height)
                transcode_mp4(tmp_in, out_mp4, args.width, args.height)
            finally:
                if os.path.exists(tmp_in):
                    os.unlink(tmp_in)


if __name__ == "__main__":
    main()
