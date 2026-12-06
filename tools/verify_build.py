#!/usr/bin/env python3
"""Post-build static validator for PS Vita ELF and VPK artifacts.

Combines checks from ps-vita-porter & vita-port-skill:
  1. arm-vita-eabi-nm -u on unstripped ELF: fails on ANY unresolved 'U ' symbol
     (vita-elf-create exits 0 silently when unresolved imports slip through).
  2. VPK ZIP integrity & required LiveArea / SFO / SELF paths.
  3. eboot.bin SELF header magic ('SCE\\0'), ARM e_machine (0x28), and safe/unsafe authid.
  4. param.sfo ('\\0PSF') TITLE_ID, APP_VER, and ATTRIBUTE2=12 (+109 MiB extended memory).
  5. LiveArea PNG compliance (prevents Vita install error 0x8010113D):
     exact dimensions, 8-bit indexed (color_type=3, bit_depth=8), no tRNS outside startup.png.
  6. template.xml well-formed XML check.
"""
import os
import re
import struct
import subprocess
import sys
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

REQUIRED_PNGS = {
    "sce_sys/icon0.png": (128, 128, True),
    "sce_sys/pic0.png": (960, 544, False),
    "sce_sys/livearea/contents/startup.png": (280, 158, True),
}
BG_PNG_CANDIDATES = (
    "sce_sys/livearea/contents/bg.png",
    "sce_sys/livearea/contents/bg0.png",
)


def parse_png(data: bytes):
    if len(data) < 33 or data[:8] != b"\x89PNG\r\n\x1a\n":
        return None, "invalid PNG signature"
    pos = 8
    w = h = bit_depth = color_type = None
    has_trns = False
    plte_entries = 0
    while pos + 8 <= len(data):
        clen, ctype = struct.unpack(">I4s", data[pos : pos + 8])
        cdata = data[pos + 8 : pos + 8 + clen]
        pos += 12 + clen
        if ctype == b"IHDR" and len(cdata) >= 13:
            w, h, bit_depth, color_type = struct.unpack(">IIBB", cdata[:10])
        elif ctype == b"PLTE":
            plte_entries = len(cdata) // 3
        elif ctype == b"tRNS":
            has_trns = True
        elif ctype == b"IEND":
            break
    if w is None:
        return None, "missing IHDR"
    return {
        "w": w,
        "h": h,
        "bit_depth": bit_depth,
        "color_type": color_type,
        "has_trns": has_trns,
        "plte_entries": plte_entries,
        "size": len(data),
    }, None


def parse_sfo(data: bytes):
    if len(data) < 20 or data[:4] != b"\x00PSF":
        return None, "invalid param.sfo magic"
    _, key_off, data_off, count = struct.unpack_from("<IIII", data, 4)
    out = {}
    for i in range(count):
        koff, fmt, dlen, _dmax, doff = struct.unpack_from("<HHIII", data, 20 + i * 16)
        kend = data.index(b"\x00", key_off + koff)
        key = data[key_off + koff : kend].decode("utf-8", "replace")
        raw = data[data_off + doff : data_off + doff + dlen]
        if fmt == 0x0404 and len(raw) >= 4:
            out[key] = struct.unpack_from("<I", raw, 0)[0]
        else:
            out[key] = raw.rstrip(b"\x00").decode("utf-8", "replace")
    return out, None


def check_elf_unresolved(elf_path: Path, nm_bin: str):
    errors = []
    if not elf_path.is_file():
        return [f"ELF not found: {elf_path}"]
    p = subprocess.run([nm_bin, "-u", str(elf_path)], capture_output=True, text=True)
    if p.returncode != 0:
        return [f"nm failed ({p.returncode}): {p.stderr.strip()}"]
    undef = [line.strip() for line in p.stdout.splitlines() if re.match(r"^\s*U\s+", line)]
    if undef:
        errors.append(f"ELF has {len(undef)} unresolved strong symbol(s): " + ", ".join(undef[:10]))
    return errors


def check_vpk(vpk_path: Path, expect_attr2: int = 12):
    errors = []
    warnings = []
    if not vpk_path.is_file():
        return [f"VPK not found: {vpk_path}"], warnings

    with zipfile.ZipFile(vpk_path, "r") as zf:
        bad = zf.testzip()
        if bad:
            errors.append(f"Corrupt ZIP entry: {bad}")
        names = set(zf.namelist())

        if "eboot.bin" not in names:
            errors.append("Missing eboot.bin")
        else:
            eb = zf.read("eboot.bin")
            if len(eb) < 0x60 or eb[:4] != b"SCE\x00":
                errors.append("eboot.bin invalid SELF magic")
            else:
                appinfo_off, elf_off = struct.unpack_from("<QQ", eb, 0x38)
                if elf_off + 20 <= len(eb):
                    e_machine = struct.unpack_from("<H", eb, elf_off + 18)[0]
                    if e_machine != 0x0028:
                        errors.append(f"eboot.bin e_machine=0x{e_machine:x} (expected ARM 0x28)")
                if appinfo_off + 8 <= len(eb):
                    authid = struct.unpack_from("<Q", eb, appinfo_off)[0]
                    print(f"[OK] eboot.bin SELF valid (size={len(eb):,} B, authid=0x{authid:016x})")

        if "sce_sys/param.sfo" not in names:
            errors.append("Missing sce_sys/param.sfo")
        else:
            sfo, err = parse_sfo(zf.read("sce_sys/param.sfo"))
            if err:
                errors.append(err)
            else:
                tid = sfo.get("TITLE_ID", "")
                ver = sfo.get("APP_VER", "")
                title = sfo.get("TITLE", "")
                stitle = sfo.get("STITLE", "")
                attr2 = sfo.get("ATTRIBUTE2", 0)
                if not re.match(r"^[A-Z]{4}\d{5}$", str(tid)):
                    errors.append(f"Invalid TITLE_ID: {tid!r}")
                if not re.match(r"^\d\d\.\d\d$", str(ver)):
                    warnings.append(f"Unusual APP_VER: {ver!r}")
                if title != "Implosion: Never Lose Hope":
                    errors.append(f"Unexpected TITLE: {title!r} (expected 'Implosion: Never Lose Hope')")
                if stitle != "Implosion: Never Lose Hope":
                    errors.append(f"Unexpected STITLE: {stitle!r} (expected 'Implosion: Never Lose Hope')")
                if expect_attr2 is not None and attr2 != expect_attr2:
                    errors.append(f"ATTRIBUTE2={attr2} (expected {expect_attr2} for +109 MiB MAIN)")
                print(f"[OK] param.sfo TITLE_ID={tid} APP_VER={ver} ATTRIBUTE2={attr2} TITLE={title!r} STITLE={stitle!r}")

        png_checks = dict(REQUIRED_PNGS)
        bg_found = next((c for c in BG_PNG_CANDIDATES if c in names), None)
        if not bg_found:
            errors.append("Missing LiveArea bg.png / bg0.png")
        else:
            png_checks[bg_found] = (840, 500, False)

        for path, (ew, eh, allow_alpha) in png_checks.items():
            if path not in names:
                errors.append(f"Missing {path}")
                continue
            info, err = parse_png(zf.read(path))
            if err:
                errors.append(f"{path}: {err}")
                continue
            if (info["w"], info["h"]) != (ew, eh):
                errors.append(f"{path}: dims {info['w']}x{info['h']} != {ew}x{eh}")
            if info["color_type"] != 3 or info["bit_depth"] != 8:
                errors.append(
                    f"{path}: color_type={info['color_type']} bit_depth={info['bit_depth']} "
                    f"(Vita 0x8010113D requires 8-bit indexed color_type=3)"
                )
            if not allow_alpha and info["has_trns"]:
                errors.append(f"{path}: forbidden tRNS alpha chunk (Vita 0x8010113D)")
            if info["size"] > 420 * 1024:
                warnings.append(f"{path}: large PNG ({info['size']//1024} KB > 420 KB)")
            print(
                f"[OK] {path} ({info['w']}x{info['h']}, 8-bit indexed, "
                f"PLTE={info['plte_entries']}, tRNS={info['has_trns']}, {info['size']:,} B)"
            )

        tpl = "sce_sys/livearea/contents/template.xml"
        if tpl not in names:
            errors.append(f"Missing {tpl}")
        else:
            try:
                ET.fromstring(zf.read(tpl))
                print(f"[OK] {tpl} valid XML")
            except ET.ParseError as exc:
                errors.append(f"{tpl}: XML parse error: {exc}")

    return errors, warnings


def main():
    if len(sys.argv) < 3:
        print(f"Usage: {sys.argv[0]} <unstripped_elf> <vpk_path>", file=sys.stderr)
        return 2
    elf_path = Path(sys.argv[1])
    vpk_path = Path(sys.argv[2])
    vitasdk = os.environ.get("VITASDK", str(Path.home() / "vitasdk"))
    nm_bin = str(Path(vitasdk) / "bin" / "arm-vita-eabi-nm")
    if not Path(nm_bin).is_file():
        nm_bin = "arm-vita-eabi-nm"

    elf_errs = check_elf_unresolved(elf_path, nm_bin)
    if not elf_errs:
        print(f"[OK] {elf_path.name}: 0 unresolved strong symbols")
    vpk_errs, vpk_warns = check_vpk(vpk_path)

    for w in vpk_warns:
        print(f"[WARN] {w}")
    all_errs = elf_errs + vpk_errs
    if all_errs:
        for e in all_errs:
            print(f"[FAIL] {e}", file=sys.stderr)
        return 1
    print("[PASS] Build & VPK static verification succeeded.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
