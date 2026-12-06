#!/usr/bin/env python3
"""
Real PS Vita Hardware 58-Stage Automated Verification Runner (via VitaCompanion).

Follows PS_VITA_HW_LOOP_TEST_WORKFLOW.md strictly:
- Acquires VitaDeviceGuard before touching the Vita (192.168.1.234).
- Deploys build_vita_test/implosion_vita.self (IMPL_TEST_HARNESS=ON) once for testing.
- Runs all 58 playable stages in clean batches (or --smoke / --batches / --stages).
- Monitors live heartbeat.txt and detects new psp2core-*.psp2dmp crash dumps immediately.
- Pulls boot.log, hang.log, and real hardware glReadPixels screenshots (480x272 PPM -> PNG),
  then removes remote PPMs so SD space stays clean.
- Supports --restore-release to remove test artifacts, restore backed-up user saves,
  and flash clean build_vita/implosion_vita.self with SHA-256 readback verification.
"""
from __future__ import annotations

import argparse
import ftplib
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

ROOT = Path(__file__).resolve().parents[1]
FRAMEWORK_DIR = ROOT.parent / "vita_hw_test_framework" / "framework"
sys.path.insert(0, str(FRAMEWORK_DIR))

from vitahwtest.device_guard import VitaDeviceGuard
from vitahwtest.transports.vitacompanion import VitaCompanionClient, VitaCompanionError, VitaFtpClient

TITLE_ID = "IMPL00001"
VITA_DATA_DIR = "ux0:data/implosion"
VITA_APP_EBOOT = f"ux0:app/{TITLE_ID}/eboot.bin"
VITA_REPLAY = f"{VITA_DATA_DIR}/replay.txt"
VITA_HEARTBEAT = f"{VITA_DATA_DIR}/heartbeat.txt"
VITA_BOOT_LOG = f"{VITA_DATA_DIR}/boot.log"
VITA_HANG_LOG = f"{VITA_DATA_DIR}/hang.log"
VITA_CAP_DIR = f"{VITA_DATA_DIR}/cap"

OUT_ROOT = ROOT / "analysis" / "hw_stage_tour"
BACKUP_DIR = OUT_ROOT / "backup"
TEST_SELF = ROOT / "build_vita_test" / "implosion_vita.self"
RELEASE_SELF = ROOT / "build_vita" / "implosion_vita.self"

APK_CANDIDATES = [
    Path.home() / "Library/Application Support/Vita3K/Vita3K/fs/ux0/data/implosion/com.rayark.implosion.apk",
    ROOT / "analysis/com.rayark.implosion.apk",
]

NON_PLAYABLE = {
    "intro", "trailer", "menu", "credits", "rank", "loading",
    "after_loading", "blank", "rank_bp", "rank_boss_rush",
}

BATCH_ORDER = [
    ("batch1_L01", "Chapter 1 (L01)", lambda n: n.startswith("L01")),
    ("batch2_L02", "Chapter 2 (L02)", lambda n: n.startswith("L02")),
    ("batch3_L03", "Chapter 3 (L03)", lambda n: n.startswith("L03")),
    ("batch4_L04", "Chapter 4 (L04)", lambda n: n.startswith("L04")),
    ("batch5a_P01_P02", "Pilot Program (P01-P02)", lambda n: n.startswith(("P01", "P02"))),
    ("batch5b_P03", "Pilot Program (P03)", lambda n: n.startswith("P03")),
    ("batch6_J01", "Jonathan Side Story (J01)", lambda n: n.startswith("J01")),
]

# Cutscene / fade-in stages that need extra settle frames before 3D world fades in
EXTRA_SETTLE = {
    "P02S04": 340,
    "J01S06_02": 460,
}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    return sha256_bytes(path.read_bytes())


def extract_scenes_from_apk() -> List[Tuple[int, str, str]]:
    apk_path = next((p for p in APK_CANDIDATES if p.exists()), None)
    if not apk_path:
        raise FileNotFoundError(f"Could not locate com.rayark.implosion.apk in {APK_CANDIDATES}")
    with zipfile.ZipFile(apk_path, "r") as zf:
        data = zf.read("assets/bin/Data/globalgamemanagers")
    pat = re.compile(rb"Assets/[^\x00]{1,120}\.unity")
    scenes = []
    for m in pat.finditer(data):
        path = m.group(0).decode("ascii", "replace")
        name = os.path.splitext(os.path.basename(path))[0]
        scenes.append((len(scenes), name, path))
    return scenes


def generate_replay(batch_key: str, stages: List[Tuple[int, str, str]], replay_path: Path, settle_default: int = 120) -> str:
    lines = [
        f"# Auto-generated real-Vita stage tour: {batch_key} ({len(stages)} stages)",
        "# Direct IL2CPP GameConfig (SelectedWarmech + Mission) sync from Title Menu",
    ]
    cur = 25
    for idx, name, _path in stages:
        lines.append("")
        lines.append(f"loadscene M+{cur} 7 blank")
        lines.append(f"unload M+{cur + 10}")
        lines.append(f"loadscene M+{cur + 25} {idx} {name}")
        settle = EXTRA_SETTLE.get(name, settle_default)
        cur = cur + 25 + settle
        lines.append(f"cap M+{cur} {name}")
        cur += 10

    lines.append("")
    lines.append(f"quit M+{cur + 15}")
    content = "\n".join(lines) + "\n"
    replay_path.parent.mkdir(parents=True, exist_ok=True)
    replay_path.write_text(content, encoding="utf-8")
    return content


def ftp_delete_if_exists(ftp: VitaFtpClient, remote_vita_path: str) -> None:
    remote_ftp = "/" + remote_vita_path.replace(":", ":/", 1).replace("://", ":/")
    try:
        with ftp._connect() as conn:  # noqa: SLF001
            conn.delete(remote_ftp)
    except Exception:
        pass


def ftp_read_bytes(ftp: VitaFtpClient, remote_vita_path: str) -> Optional[bytes]:
    remote_ftp = "/" + remote_vita_path.replace(":", ":/", 1).replace("://", ":/")
    try:
        buf = bytearray()
        with ftp._connect() as conn:  # noqa: SLF001
            conn.retrbinary(f"RETR {remote_ftp}", buf.extend)
        return bytes(buf)
    except Exception:
        return None


def ftp_file_size(ftp: VitaFtpClient, remote_vita_path: str) -> int:
    parent, fname = remote_vita_path.rsplit("/", 1)
    remote_dir = "/" + parent.replace(":", ":/", 1).replace("://", ":/")
    try:
        lines: List[str] = []
        with ftp._connect() as conn:  # noqa: SLF001
            conn.retrlines(f"LIST {remote_dir}", lines.append)
        for ln in lines:
            parts = ln.split()
            if len(parts) >= 9 and " ".join(parts[8:]) == fname:
                return int(parts[4])
    except Exception:
        pass
    return -1


def upload_and_verify_sha256(ftp: VitaFtpClient, local_path: Path, remote_vita_path: str) -> str:
    expected = sha256_file(local_path)
    last_err: Optional[Exception] = None
    for attempt in range(1, 4):
        try:
            ftp.upload_file(local_path, remote_vita_path)
            rb = ftp_read_bytes(ftp, remote_vita_path)
            if rb is not None and sha256_bytes(rb) == expected:
                print(f"[DEPLOY] Verified {local_path.name} -> {remote_vita_path} ({len(rb)} B, sha256={expected[:16]}...)", flush=True)
                return expected
            raise RuntimeError(f"SHA-256 mismatch on readback (got {sha256_bytes(rb)[:16] if rb else 'None'})")
        except Exception as exc:
            last_err = exc
            print(f"[DEPLOY] Attempt {attempt}/3 failed: {exc}", flush=True)
            time.sleep(2.0)
    raise RuntimeError(f"Failed to deploy {local_path} -> {remote_vita_path}: {last_err}")


def clear_remote_caps(ftp: VitaFtpClient) -> None:
    entries = ftp.list_dir(VITA_CAP_DIR)
    if not entries:
        return
    try:
        with ftp._connect() as conn:  # noqa: SLF001
            for name in entries:
                if name.endswith((".ppm", ".png", ".bmp")):
                    try:
                        conn.delete(f"/ux0:/data/implosion/cap/{name}")
                    except Exception:
                        pass
    except Exception:
        pass


def parse_heartbeat(raw: bytes) -> Dict[str, Any]:
    txt = raw.decode("utf-8", errors="replace").strip()
    out: Dict[str, Any] = {"raw": txt}
    for tok in txt.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            if k in ("swap", "menu", "done"):
                try:
                    out[k] = int(v)
                except ValueError:
                    out[k] = v
            else:
                out[k] = v
    return out


def convert_ppm_to_png_and_stats(ppm_path: Path, png_path: Path) -> Optional[Dict[str, Any]]:
    if not ppm_path.exists() or ppm_path.stat().st_size < 16:
        return None
    data = ppm_path.read_bytes()
    # Parse P6 header
    m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+(\d+)\s", data)
    if not m:
        return None
    w, h, maxv = int(m.group(1)), int(m.group(2)), int(m.group(3))
    pix = data[m.end():]
    expected = w * h * 3
    if len(pix) < expected:
        return None

    # Convert PPM -> PNG via sips (macOS) or Pillow fallback
    png_path.parent.mkdir(parents=True, exist_ok=True)
    conv_ok = False
    try:
        subprocess.run(
            ["sips", "-s", "format", "png", str(ppm_path), "--out", str(png_path)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=True,
        )
        conv_ok = png_path.exists() and png_path.stat().st_size > 100
    except Exception:
        conv_ok = False

    if not conv_ok:
        # Pure-python fallback using PIL if installed
        try:
            from PIL import Image
            img = Image.frombytes("RGB", (w, h), pix[:expected])
            img.save(png_path)
            conv_ok = True
        except Exception:
            pass

    # Sample pixels (stride 2x2) for unique color count & non-black %
    samples = []
    luma_sum = 0
    for y in range(0, h, 2):
        row_off = y * w * 3
        for x in range(0, w, 2):
            off = row_off + x * 3
            r, g, b = pix[off], pix[off + 1], pix[off + 2]
            samples.append((r, g, b))
            luma_sum += r + g + b
    uniq = len(set(samples))
    nb = sum(1 for px in samples if px != (0, 0, 0))
    return {
        "width": w,
        "height": h,
        "uniq_colors": uniq,
        "nonblack_pct": round(100.0 * nb / max(1, len(samples)), 1),
        "avg_luma": round(luma_sum / max(1, len(samples) * 3), 1),
        "png_ok": conv_ok,
    }


def parse_hw_batch_log(
    log_path: Path,
    stages: List[Tuple[int, str, str]],
    cap_stats: Dict[str, Optional[Dict[str, Any]]],
    new_dumps: List[str],
    hang_log_text: str,
) -> Tuple[List[Dict[str, Any]], Dict[str, int]]:
    lines = log_path.read_text(encoding="utf-8", errors="replace").splitlines()
    stage_by_idx = {idx: name for idx, name, _ in stages}
    stage_lines: Dict[str, List[str]] = {name: [] for _, name, _ in stages}
    cur_stage: Optional[str] = None
    global_errors = {
        "alloc_fail": 0,
        "obb_err": 0,
        "gl_invalid": 0,
        "oom": 0,
        "crash_dumps": len(new_dumps),
        "hang_events": hang_log_text.count("[HANG] swap="),
        "forced_core": hang_log_text.count("[HANG] forcing core"),
    }

    re_scene = re.compile(r"\[SCENE\] payload level(\d+)")
    re_tour_load = re.compile(r"\[TOUR\] >>> Loading scene idx=(\d+) \(([^)]+)\)")
    re_sync_ok = re.compile(r"\[TOUR\] Synced GameConfig\.Mission=(0x[0-9a-fA-F]+) wm=(\S+) for (\S+)")
    re_sync_null = re.compile(r"\[TOUR\] Mission lookup returned NULL for (\S+)")

    synced_map: Dict[str, str] = {}
    scene_loaded_set = set()

    for line in lines:
        if "[ALLOC-FAIL]" in line:
            global_errors["alloc_fail"] += 1
        if "[OBB-ERR]" in line:
            global_errors["obb_err"] += 1
        if "GL_INVALID" in line:
            global_errors["gl_invalid"] += 1
        if "Could not allocate memory" in line:
            global_errors["oom"] += 1

        m_sync = re_sync_ok.search(line)
        if m_sync:
            synced_map[m_sync.group(3)] = f"{m_sync.group(2)}@{m_sync.group(1)}"
        m_snull = re_sync_null.search(line)
        if m_snull:
            synced_map[m_snull.group(1)] = "NULL"

        m_tl = re_tour_load.search(line)
        if m_tl:
            sname = m_tl.group(2)
            cur_stage = sname if sname in stage_lines else None
        else:
            m_sc = re_scene.search(line)
            if m_sc:
                sidx = int(m_sc.group(1))
                if sidx in stage_by_idx:
                    cur_stage = stage_by_idx[sidx]
                    scene_loaded_set.add(cur_stage)
                elif sidx == 7:
                    cur_stage = None

        if cur_stage is not None:
            stage_lines[cur_stage].append(line)

    re_perf = re.compile(
        r"\[PERF\] swap=(\d+) res=(\d+x\d+) fps=([0-9.]+) avg=([0-9.]+)ms max=([0-9.]+)ms "
        r"drw/f=(\d+) .*?shd_miss=(\d+) .*?sys_lpddr=(\d+)MB sys_cdram=(\d+)MB "
        r"vgl_ram=(\d+)MB vgl_vram=(\d+)MB heap_used=(\d+)MB heap_free=(\d+)MB"
    )
    re_res = re.compile(
        r"\[RES\] swap=(\d+).*?mb=(\d+)\((\d+)KB,pk=(\d+)KB,fb=(\d+)\).*?vbuf=(\d+)/(\d+)"
    )
    re_vgl = re.compile(r"\[VGL\] swap=(\d+) forced_gc=(\d+) alloc_fail=(\d+)")
    re_vram = re.compile(
        r"\[VRAM\] (\S+) vgl_vram=(\d+)MB vgl_ram=(\d+)MB \| tracked=([0-9.]+)MB "
        r"\(2d=([0-9.]+)MB/(\d+) ds=([0-9.]+)MB/(\d+) mip=[0-9.]+MB/\d+ cube=[0-9.]+MB/\d+ "
        r"comp=([0-9.]+)MB/(\d+) rt=([0-9.]+)MB/(\d+) vid=[0-9.]+MB/\d+ buf=([0-9.]+)MB\)"
    )
    re_cap = re.compile(r"\[CAP\] Saved .*/([A-Za-z0-9_.-]+)\.ppm \((\d+x\d+), frame=(\d+), nonblack=(\d+)/(\d+), avg_luma=([0-9.]+)\)")

    results = []
    for idx, name, _path in stages:
        sl = stage_lines[name]
        perf_samples = []
        mb_live_kb = 0
        mb_pk_kb = 0
        mb_fb = 0
        max_vbuf = 0
        forced_gc = 0
        vgl_af = 0
        vram = None
        cap_info = None
        mission_enter = False
        nre_cnt = 0
        alloc_fail = 0
        obb_err = 0
        gl_inv = 0
        unity_errs = []

        for line in sl:
            if "mission_enter" in line:
                mission_enter = True
            if "[ALLOC-FAIL]" in line:
                alloc_fail += 1
            if "[OBB-ERR]" in line:
                obb_err += 1
            if "GL_INVALID" in line:
                gl_inv += 1
            if "[AND-E]" in line and "GLSL: unsupported array parameter" not in line:
                if "NullReferenceException" in line:
                    nre_cnt += 1
                msg = line.split("[Unity]", 1)[-1].strip() if "[Unity]" in line else line.strip()
                if len(unity_errs) < 6:
                    unity_errs.append(msg[:140])

            mp = re_perf.search(line)
            if mp:
                perf_samples.append({
                    "swap": int(mp.group(1)),
                    "fps": float(mp.group(3)),
                    "avg_ms": float(mp.group(4)),
                    "max_ms": float(mp.group(5)),
                    "drw": int(mp.group(6)),
                    "shd_miss": int(mp.group(7)),
                    "sys_lpddr_mb": int(mp.group(8)),
                    "sys_cdram_mb": int(mp.group(9)),
                    "vgl_ram_mb": int(mp.group(10)),
                    "vgl_vram_mb": int(mp.group(11)),
                    "heap_used_mb": int(mp.group(12)),
                    "heap_free_mb": int(mp.group(13)),
                })
            mr = re_res.search(line)
            if mr:
                mb_live_kb = int(mr.group(3))
                mb_pk_kb = int(mr.group(4))
                mb_fb = max(mb_fb, int(mr.group(5)))
                max_vbuf = max(max_vbuf, int(mr.group(6)))
            mvg = re_vgl.search(line)
            if mvg:
                forced_gc += int(mvg.group(2))
                vgl_af += int(mvg.group(3))
            mv = re_vram.search(line)
            if mv and mv.group(1) == name:
                vram = {
                    "vgl_vram_free_mb": int(mv.group(2)),
                    "vgl_ram_free_mb": int(mv.group(3)),
                    "tracked_mb": float(mv.group(4)),
                    "tex2d_mb": float(mv.group(5)),
                    "comp_mb": float(mv.group(9)),
                    "comp_cnt": int(mv.group(10)),
                    "rt_mb": float(mv.group(11)),
                    "buf_mb": float(mv.group(13)),
                }
            mc = re_cap.search(line)
            if mc and mc.group(1) == name:
                cap_info = {
                    "dim": mc.group(2),
                    "frame": int(mc.group(3)),
                    "nonblack": int(mc.group(4)),
                    "total_px": int(mc.group(5)),
                    "avg_luma": float(mc.group(6)),
                }

        # Steady-state PERF sample = last sample BEFORE [CAP] (avoids both initial scene-load spike
        # and post-CAP glReadPixels stall), falling back to highest-FPS post-load sample.
        cap_frame = cap_info["frame"] if cap_info else None
        pre_cap = [p for p in perf_samples if cap_frame is None or p["swap"] <= cap_frame]
        if len(pre_cap) >= 2:
            steady = pre_cap[-1]
        elif pre_cap:
            steady = pre_cap[-1]
        elif perf_samples:
            steady = max(perf_samples, key=lambda p: p["fps"])
        else:
            steady = None
        max_drw = max((p["drw"] for p in perf_samples), default=0)
        png = cap_stats.get(name)

        issues = []
        if name not in scene_loaded_set:
            issues.append("scene_not_loaded")
        if cap_info is None:
            issues.append("cap_missing")
        if png is None:
            issues.append("png_missing")
        else:
            if png["uniq_colors"] < 250 or png["nonblack_pct"] < 15.0:
                issues.append(f"low_visual(uniq={png['uniq_colors']},nb={png['nonblack_pct']}%)")
        if max_drw < 15:
            issues.append(f"low_drw({max_drw})")
        if alloc_fail > 0:
            issues.append(f"alloc_fail={alloc_fail}")
        if vgl_af > 0:
            issues.append(f"vgl_alloc_fail={vgl_af}")
        if obb_err > 0:
            issues.append(f"obb_err={obb_err}")
        if gl_inv > 0:
            issues.append(f"gl_invalid={gl_inv}")
        if nre_cnt > 0:
            issues.append(f"nre={nre_cnt}")
        if synced_map.get(name) == "NULL":
            issues.append("mission_lookup_null")

        status = "PASS"
        if any(
            x.startswith(("scene_not_loaded", "cap_missing", "png_missing", "alloc_fail", "vgl_alloc_fail", "obb_err", "gl_invalid", "low_visual"))
            for x in issues
        ):
            status = "FAIL"
        elif issues:
            status = "WARN"

        results.append({
            "idx": idx,
            "name": name,
            "status": status,
            "issues": issues,
            "scene_loaded": name in scene_loaded_set,
            "mission_synced": synced_map.get(name, "NONE"),
            "mission_enter": mission_enter,
            "cap_info": cap_info,
            "steady_fps": steady["fps"] if steady else 0.0,
            "steady_avg_ms": steady["avg_ms"] if steady else 0.0,
            "steady_max_ms": steady["max_ms"] if steady else 0.0,
            "max_drw": max_drw,
            "sys_lpddr_mb": steady["sys_lpddr_mb"] if steady else -1,
            "sys_cdram_mb": steady["sys_cdram_mb"] if steady else -1,
            "vgl_ram_mb": steady["vgl_ram_mb"] if steady else -1,
            "vgl_vram_mb": steady["vgl_vram_mb"] if steady else -1,
            "heap_used_mb": steady["heap_used_mb"] if steady else -1,
            "heap_free_mb": steady["heap_free_mb"] if steady else -1,
            "vram": vram,
            "mb_live_mb": round(mb_live_kb / 1024.0, 1),
            "mb_peak_mb": round(mb_pk_kb / 1024.0, 1),
            "mb_fb": mb_fb,
            "max_vbuf": max_vbuf,
            "forced_gc": forced_gc,
            "vgl_alloc_fail": vgl_af,
            "alloc_fail": alloc_fail,
            "obb_err": obb_err,
            "gl_invalid": gl_inv,
            "nre_cnt": nre_cnt,
            "unity_errs": unity_errs,
            "png": png,
        })

    return results, global_errors


def run_batch_on_vita(
    cmd: VitaCompanionClient,
    ftp: VitaFtpClient,
    batch_key: str,
    label: str,
    stages: List[Tuple[int, str, str]],
    timeout_sec: int,
    settle_default: int = 120,
) -> Dict[str, Any]:
    bdir = OUT_ROOT / batch_key
    bdir.mkdir(parents=True, exist_ok=True)
    replay_local = bdir / f"{batch_key}.replay"
    replay_txt = generate_replay(batch_key, stages, replay_local, settle_default=settle_default)

    print(f"\n=== [{batch_key}] {label} ({len(stages)} stages, timeout={timeout_sec}s) ===", flush=True)

    # Ensure previous game instance is closed cleanly
    try:
        cmd.quit(TITLE_ID)
    except VitaCompanionError:
        pass
    time.sleep(2.0)

    # Snapshot pre-batch crash dumps
    pre_dumps = set(ftp.list_crash_dumps("ux0:data"))

    # Clean remote runtime logs & captures
    for fpath in (VITA_BOOT_LOG, VITA_HEARTBEAT, VITA_HANG_LOG, VITA_REPLAY):
        ftp_delete_if_exists(ftp, fpath)
    clear_remote_caps(ftp)

    # Upload replay.txt
    ftp.upload_bytes(replay_txt.encode("utf-8"), VITA_REPLAY)

    # Wake Vita & launch IMPL00001
    for action in (lambda: cmd.nosleep("on"), lambda: cmd.screen("on"), lambda: cmd.launch(TITLE_ID)):
        try:
            resp = action()
            if resp:
                print(f"  [VC] {resp}", flush=True)
        except VitaCompanionError as exc:
            print(f"  [VC-WARN] {exc}", flush=True)
        time.sleep(0.5)

    t0 = time.monotonic()
    last_progress_t = t0
    last_swap = -1
    last_log_sz = -1
    last_printed_state = ""
    crashed = False
    stalled = False
    clean_done = False
    new_dumps: List[str] = []

    time.sleep(6.0)
    while True:
        elapsed = time.monotonic() - t0

        # 1. Check for new crash dumps
        cur_dumps = set(ftp.list_crash_dumps("ux0:data"))
        diff = sorted(cur_dumps - pre_dumps)
        if diff:
            new_dumps = diff
            crashed = True
            print(f"  [CRASH] New psp2core dump detected at {elapsed:.0f}s: {new_dumps}", flush=True)
            time.sleep(4.0)
            break

        # 2. Poll heartbeat.txt
        hb_raw = ftp_read_bytes(ftp, VITA_HEARTBEAT)
        hb = parse_heartbeat(hb_raw) if hb_raw else {}
        cur_swap = hb.get("swap", -1) if isinstance(hb.get("swap"), int) else -1
        phase = str(hb.get("phase", "?"))
        stage = str(hb.get("stage", "?"))
        done_flag = hb.get("done", 0)

        if cur_swap != last_swap and cur_swap >= 0:
            last_swap = cur_swap
            last_progress_t = time.monotonic()

        state_key = f"{phase}:{stage}"
        if state_key != last_printed_state or int(elapsed) % 30 < 6:
            if state_key != last_printed_state:
                print(f"  [{elapsed:5.0f}s] swap={cur_swap} menu={hb.get('menu', '?')} phase={phase} stage={stage}", flush=True)
                last_printed_state = state_key

        if done_flag == 1:
            clean_done = True
            print(f"  [{elapsed:5.0f}s] Clean quit heartbeat received (swap={cur_swap})!", flush=True)
            time.sleep(3.5)
            break

        # 3. Stall detection (only if swap frozen >180s AND boot.log size also unchanged >120s)
        idle_s = time.monotonic() - last_progress_t
        if idle_s >= 90.0:
            lsz = ftp_file_size(ftp, VITA_BOOT_LOG)
            if lsz > last_log_sz:
                last_log_sz = lsz
                last_progress_t = time.monotonic() - 45.0  # log still growing (e.g. cold ASTC decode)
                print(f"  [{elapsed:5.0f}s] Loading stage={stage} (boot.log={lsz} B growing...)", flush=True)
            elif idle_s >= 180.0:
                stalled = True
                print(f"  [STALL] Frozen for {idle_s:.0f}s at swap={cur_swap} stage={stage} (boot.log={lsz} B)", flush=True)
                break

        if elapsed >= timeout_sec:
            stalled = True
            print(f"  [TIMEOUT] Batch exceeded {timeout_sec}s at swap={cur_swap} stage={stage}", flush=True)
            break

        time.sleep(6.0)

    # Ensure app is stopped before pulling logs/captures
    try:
        cmd.quit(TITLE_ID)
    except VitaCompanionError:
        pass
    time.sleep(2.5)

    # Check once more for any late crash dump
    final_dumps = sorted(set(ftp.list_crash_dumps("ux0:data")) - pre_dumps)
    if final_dumps:
        new_dumps = final_dumps
        crashed = True

    # Pull boot.log & hang.log
    log_local = bdir / "boot.log"
    hang_local = bdir / "hang.log"
    ftp.download_file(VITA_BOOT_LOG, log_local)
    hang_text = ""
    if ftp.download_file(VITA_HANG_LOG, hang_local):
        hang_text = hang_local.read_text(encoding="utf-8", errors="replace")

    # Pull any new crash dumps
    for dname in new_dumps:
        ftp.download_file(f"ux0:data/{dname}", bdir / dname)
        print(f"  [PULL] Saved crash dump {bdir / dname}", flush=True)

    # Pull & convert screenshots, then clean remote cap/
    cap_dir_local = bdir / "cap"
    cap_dir_local.mkdir(parents=True, exist_ok=True)
    remote_caps = ftp.list_dir(VITA_CAP_DIR)
    cap_stats: Dict[str, Optional[Dict[str, Any]]] = {}
    for cname in sorted(remote_caps):
        if not cname.endswith(".ppm"):
            continue
        sname = cname[:-4]
        ppm_local = cap_dir_local / cname
        png_local = cap_dir_local / f"{sname}.png"
        if ftp.download_file(f"{VITA_CAP_DIR}/{cname}", ppm_local):
            cap_stats[sname] = convert_ppm_to_png_and_stats(ppm_local, png_local)
            # Remove local PPM once PNG exists to save disk
            if png_local.exists() and png_local.stat().st_size > 100:
                ppm_local.unlink(missing_ok=True)
    clear_remote_caps(ftp)

    # Parse telemetry
    if not log_local.exists():
        raise RuntimeError(f"Failed to download {VITA_BOOT_LOG} for {batch_key}")

    stage_res, gerr = parse_hw_batch_log(log_local, stages, cap_stats, new_dumps, hang_text)
    wall_s = round(time.monotonic() - t0, 1)
    summary = {
        "batch": batch_key,
        "label": label,
        "wall_sec": wall_s,
        "clean_done": clean_done,
        "crashed": crashed,
        "stalled": stalled,
        "new_dumps": new_dumps,
        "stage_count": len(stages),
        "pass_count": sum(1 for r in stage_res if r["status"] == "PASS"),
        "warn_count": sum(1 for r in stage_res if r["status"] == "WARN"),
        "fail_count": sum(1 for r in stage_res if r["status"] == "FAIL"),
        "global_errors": gerr,
        "stages": stage_res,
    }
    (bdir / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")

    print(f"\n  --- {batch_key} Results ({wall_s}s, clean={clean_done}, crashed={crashed}, stalled={stalled}) ---", flush=True)
    for r in stage_res:
        vt = r["vram"]["tracked_mb"] if r["vram"] else -1.0
        vv = r["vram"]["vgl_vram_free_mb"] if r["vram"] else r["vgl_vram_mb"]
        vr = r["vram"]["vgl_ram_free_mb"] if r["vram"] else r["vgl_ram_mb"]
        uc = r["png"]["uniq_colors"] if r["png"] else -1
        nb = r["png"]["nonblack_pct"] if r["png"] else -1.0
        print(
            f"  [{r['status']:4s}] idx={r['idx']:2d} {r['name']:10s} "
            f"fps={r['steady_fps']:4.1f} drw={r['max_drw']:3d} "
            f"vram_trk={vt:4.1f}M free(V={vv:2d}M,R={vr:2d}M,LP={r['sys_lpddr_mb']:3d}M) "
            f"mb={r['mb_live_mb']:4.1f}M(fb={r['mb_fb']}) uniq={uc:5d} nb={nb:5.1f}% "
            f"issues={','.join(r['issues']) or '-'}",
            flush=True,
        )
    return summary


def restore_release_and_saves(cmd: VitaCompanionClient, ftp: VitaFtpClient) -> None:
    print("\n=== Restoring Vita saves, cleaning test artifacts, and deploying clean release eboot.bin ===", flush=True)
    try:
        cmd.quit(TITLE_ID)
    except VitaCompanionError:
        pass
    time.sleep(2.0)

    for fpath in (VITA_REPLAY, VITA_HEARTBEAT):
        ftp_delete_if_exists(ftp, fpath)
    clear_remote_caps(ftp)

    # Restore backed-up user saves
    for fname, remote in [
        ("user_profile.json", f"{VITA_DATA_DIR}/files/user_profile.json"),
        ("playerprefs.ini", f"{VITA_DATA_DIR}/files/playerprefs.ini"),
        ("config.ini", f"{VITA_DATA_DIR}/config.ini"),
    ]:
        local = BACKUP_DIR / fname
        if local.exists():
            upload_and_verify_sha256(ftp, local, remote)
        else:
            print(f"[RESTORE-WARN] Backup missing: {local}", flush=True)

    # Flash clean release eboot.bin
    if not RELEASE_SELF.exists():
        raise FileNotFoundError(f"Missing release SELF: {RELEASE_SELF}")
    upload_and_verify_sha256(ftp, RELEASE_SELF, VITA_APP_EBOOT)

    try:
        cmd.quit(TITLE_ID)
    except VitaCompanionError:
        pass
    print("=== PS Vita restored to clean release state ===", flush=True)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="192.168.1.234")
    ap.add_argument("--deploy-test", action="store_true", help="Deploy build_vita_test SELF before running")
    ap.add_argument("--smoke", action="store_true", help="Run 2-stage smoke test (L01S01, P01S01)")
    ap.add_argument("--batches", nargs="*", help="Subset of batch keys to run")
    ap.add_argument("--stages", nargs="*", help="Custom list of stage names to run as one batch")
    ap.add_argument("--timeout", type=int, default=900, help="Per-batch timeout in seconds")
    ap.add_argument("--settle", type=int, default=120, help="Default settle frames per stage")
    ap.add_argument("--restore-release", action="store_true", help="Clean test files, restore saves, flash clean release eboot.bin")
    ap.add_argument("--combine-only", action="store_true", help="Only combine existing batch summaries into all_58_hw_summary.json")
    args = ap.parse_args()

    all_scenes = extract_scenes_from_apk()
    playable = [(idx, name, path) for idx, name, path in all_scenes if name not in NON_PLAYABLE]
    print(f"Total Unity scenes: {len(all_scenes)} | Playable stages: {len(playable)}", flush=True)
    OUT_ROOT.mkdir(parents=True, exist_ok=True)

    if args.combine_only:
        combined = {}
        for bk, _lbl, _pred in BATCH_ORDER:
            sf = OUT_ROOT / bk / "summary.json"
            if sf.exists():
                combined[bk] = json.loads(sf.read_text(encoding="utf-8"))
        out_p = OUT_ROOT / "all_58_hw_summary.json"
        out_p.write_text(json.dumps(combined, indent=2), encoding="utf-8")
        tot = sum(s["stage_count"] for s in combined.values())
        tp = sum(s["pass_count"] for s in combined.values())
        tw = sum(s["warn_count"] for s in combined.values())
        tf = sum(s["fail_count"] for s in combined.values())
        print(f"Combined {len(combined)} batches ({tot} stages): PASS={tp} WARN={tw} FAIL={tf} -> {out_p}")
        return

    cmd = VitaCompanionClient(args.host, 1338, timeout=15.0)
    ftp = VitaFtpClient(args.host, 1337, timeout=25.0)
    guard = VitaDeviceGuard(args.host, cmd_port=1338, ftp_port=1337)

    with guard.acquire_exclusive_session(
        project_name="implosion",
        title_id=TITLE_ID,
        vita_data_dir=VITA_DATA_DIR,
        cmd=cmd,
        ftp=ftp,
        wait_for_idle=True,
        timeout_sec=300.0,
        log_cb=lambda m: print(f"[GUARD] {m}", flush=True),
    ):
        if args.restore_release:
            restore_release_and_saves(cmd, ftp)
            return

        if args.deploy_test:
            if not TEST_SELF.exists():
                raise FileNotFoundError(f"Missing test SELF: {TEST_SELF}")
            try:
                cmd.quit(TITLE_ID)
            except VitaCompanionError:
                pass
            time.sleep(1.5)
            upload_and_verify_sha256(ftp, TEST_SELF, VITA_APP_EBOOT)

        if args.smoke:
            smoke_stages = [s for s in playable if s[1] in ("L01S01", "P01S01")]
            run_batch_on_vita(cmd, ftp, "smoke_2stages", "Smoke Test (L01S01 + P01S01)", smoke_stages, timeout_sec=300, settle_default=args.settle)
            return

        if args.stages:
            wanted = set(args.stages)
            custom = [s for s in playable if s[1] in wanted]
            if not custom:
                raise SystemExit(f"No matching stages found for {args.stages}")
            run_batch_on_vita(cmd, ftp, "custom_rerun", f"Custom Rerun ({len(custom)} stages)", custom, timeout_sec=args.timeout, settle_default=args.settle)
            return

        selected = set(args.batches) if args.batches else None
        combined: Dict[str, Any] = {}
        for batch_key, label, pred in BATCH_ORDER:
            stages = [s for s in playable if pred(s[1])]
            if selected and batch_key not in selected:
                sf = OUT_ROOT / batch_key / "summary.json"
                if sf.exists():
                    combined[batch_key] = json.loads(sf.read_text(encoding="utf-8"))
                continue
            combined[batch_key] = run_batch_on_vita(
                cmd, ftp, batch_key, label, stages, timeout_sec=args.timeout, settle_default=args.settle
            )

        out_p = OUT_ROOT / "all_58_hw_summary.json"
        out_p.write_text(json.dumps(combined, indent=2), encoding="utf-8")
        tot = sum(s["stage_count"] for s in combined.values())
        tp = sum(s["pass_count"] for s in combined.values())
        tw = sum(s["warn_count"] for s in combined.values())
        tf = sum(s["fail_count"] for s in combined.values())
        print(f"\n=== OVERALL REAL VITA: {tot} stages | PASS={tp} WARN={tw} FAIL={tf} | {out_p} ===", flush=True)


if __name__ == "__main__":
    main()
