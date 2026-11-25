#!/usr/bin/env python3
"""Generate 8-bit indexed PS Vita LiveArea & icon assets into build_vita/sce_sys/.

Reads original artwork from a legally owned Implosion Android v1.5.6 extraction
(APK + optional OBB) at build time so no copyrighted assets are committed to git.
All output PNGs are 8-bit indexed (color type 3, palette mode 'P'), required by
PS Vita Shell / LiveArea.
"""
import argparse
import os
import subprocess
import sys
import tempfile
import zipfile
from PIL import Image, ImageOps


TEMPLATE_XML = """<?xml version="1.0" encoding="utf-8"?>
<livearea style="a1" format-ver="01.00" content-rev="1">
  <livearea-background>
    <image>bg.png</image>
  </livearea-background>
  <gate>
    <startup-image>startup.png</startup-image>
  </gate>
</livearea>
"""


def save_indexed_png(im: Image.Image, out_path: str, size: tuple[int, int], keep_alpha: bool = False) -> None:
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    if keep_alpha:
        im = im.convert("RGBA")
        fitted = ImageOps.fit(im, size, method=Image.Resampling.LANCZOS)
        # FASTOCTREE supports RGBA quantization into 8-bit indexed PNG with tRNS chunk
        q = fitted.quantize(colors=256, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.FLOYDSTEINBERG)
    else:
        im = im.convert("RGB")
        fitted = ImageOps.fit(im, size, method=Image.Resampling.LANCZOS)
        q = fitted.quantize(colors=256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.FLOYDSTEINBERG)
    q.save(out_path, format="PNG", optimize=True)


def extract_title_frame(obb_path: str, timestamp_sec: float = 12.0) -> Image.Image | None:
    if not obb_path or not os.path.isfile(obb_path):
        return None
    try:
        with zipfile.ZipFile(obb_path, "r") as z:
            if "assets/movie/titlescreen.mp4" not in z.namelist():
                return None
            mp4_bytes = z.read("assets/movie/titlescreen.mp4")
    except Exception as e:
        print(f"[make_livearea] WARN: cannot read OBB {obb_path}: {e}", file=sys.stderr)
        return None

    mp4_tmp = None
    png_tmp = None
    try:
        with tempfile.NamedTemporaryFile(suffix=".mp4", delete=False) as tf:
            tf.write(mp4_bytes)
            mp4_tmp = tf.name
        png_tmp = mp4_tmp + ".png"
        subprocess.run(
            ["ffmpeg", "-y", "-v", "error", "-ss", str(timestamp_sec), "-i", mp4_tmp, "-frames:v", "1", png_tmp],
            check=True,
        )
        with Image.open(png_tmp) as frame:
            return frame.convert("RGB").copy()
    except Exception as e:
        print(f"[make_livearea] WARN: ffmpeg frame extract failed: {e}", file=sys.stderr)
        return None
    finally:
        for p in (mp4_tmp, png_tmp):
            if p and os.path.exists(p):
                os.remove(p)


def find_first(paths: list[str]) -> str | None:
    for p in paths:
        if p and os.path.isfile(p):
            return p
    return None


def main() -> int:
    ap = argparse.ArgumentParser(description="Build PS Vita 8-bit indexed LiveArea assets for IMPL00001")
    ap.add_argument("--apk-dir", default="../Implosion_never_lost_hope/extracted/apk",
                    help="Extracted APK directory containing res/mipmap-*/app_icon.png and res/drawable*/app_logo.png")
    ap.add_argument("--obb", default="../Implosion_never_lost_hope/extracted/Android/obb/com.rayark.implosion/main.200463000.com.rayark.implosion.obb",
                    help="Optional OBB path for extracting 1280x720 titlescreen.mp4 key art")
    ap.add_argument("--out-dir", default="build_vita/sce_sys", help="Output sce_sys directory")
    args = ap.parse_args()

    icon_src = find_first([
        os.path.join(args.apk_dir, "res/mipmap-xxxhdpi-v4/app_icon.png"),
        os.path.join(args.apk_dir, "res/mipmap-xxhdpi-v4/app_icon.png"),
        os.path.join(os.path.dirname(args.apk_dir), "icon.png"),
    ])
    logo_src = find_first([
        os.path.join(args.apk_dir, "res/drawable-xhdpi-v4/app_logo.png"),
        os.path.join(args.apk_dir, "res/drawable-hdpi-v4/app_logo.png"),
        os.path.join(args.apk_dir, "res/drawable/app_logo.png"),
    ])

    if not icon_src:
        print(f"[make_livearea] WARN: app_icon.png not found under {args.apk_dir}; using fallback dark tile", file=sys.stderr)
        icon_im = Image.new("RGBA", (128, 128), (12, 24, 42, 255))
    else:
        icon_im = Image.open(icon_src)

    if logo_src:
        logo_im = Image.open(logo_src)
    else:
        logo_im = icon_im.convert("RGB")

    hero_im = extract_title_frame(args.obb, timestamp_sec=12.0) or logo_im

    out_icon0 = os.path.join(args.out_dir, "icon0.png")
    out_pic0 = os.path.join(args.out_dir, "pic0.png")
    out_bg = os.path.join(args.out_dir, "livearea", "contents", "bg.png")
    out_startup = os.path.join(args.out_dir, "livearea", "contents", "startup.png")
    out_xml = os.path.join(args.out_dir, "livearea", "contents", "template.xml")

    save_indexed_png(icon_im, out_icon0, (128, 128), keep_alpha=True)
    save_indexed_png(hero_im, out_pic0, (960, 544), keep_alpha=False)
    save_indexed_png(hero_im, out_bg, (840, 500), keep_alpha=False)
    save_indexed_png(logo_im, out_startup, (280, 158), keep_alpha=False)

    os.makedirs(os.path.dirname(out_xml), exist_ok=True)
    with open(out_xml, "w", encoding="utf-8", newline="\n") as f:
        f.write(TEMPLATE_XML)

    # Verify all generated PNGs are strictly 8-bit indexed ('P') with exact dimensions
    expected = [
        (out_icon0, (128, 128)),
        (out_pic0, (960, 544)),
        (out_bg, (840, 500)),
        (out_startup, (280, 158)),
    ]
    for path, exp_sz in expected:
        with Image.open(path) as chk:
            assert chk.size == exp_sz, f"{path}: size {chk.size} != {exp_sz}"
            assert chk.mode == "P", f"{path}: mode {chk.mode} != 'P' (8-bit indexed)"
            print(f"[make_livearea] OK {path} ({chk.size[0]}x{chk.size[1]}, mode={chk.mode}, {os.path.getsize(path)} B)")
    print(f"[make_livearea] OK {out_xml}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
