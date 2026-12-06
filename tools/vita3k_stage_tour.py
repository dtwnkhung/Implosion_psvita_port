#!/usr/bin/env python3
"""
Automated Vita3K stage-tour runner & verifier for all 58 playable stages of
Implosion: Never Lose Hope (IMPL00001).

Generates per-chapter replay scripts, runs tools/vita3k_bg_run.sh for each
batch, parses boot logs + PNG metrics, and writes summary.json + summary.md.
"""
import argparse
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VITA_DATA_DIR = os.path.expanduser(
    "~/Library/Application Support/Vita3K/Vita3K/fs/ux0/data/implosion"
)
APK_PATH = os.path.join(VITA_DATA_DIR, "com.rayark.implosion.apk")
OUT_ROOT = os.path.join(ROOT, "analysis", "verify", "stage_tour")

NON_PLAYABLE = {
    "intro", "trailer", "menu", "credits", "rank", "loading",
    "after_loading", "blank", "rank_bp", "rank_boss_rush",
}

BATCH_ORDER = [
    ("batch1_L01", "Chapter 1 (L01)", lambda n: n.startswith("L01")),
    ("batch2_L02", "Chapter 2 (L02)", lambda n: n.startswith("L02")),
    ("batch3_L03", "Chapter 3 (L03)", lambda n: n.startswith("L03")),
    ("batch4_L04", "Chapter 4 (L04)", lambda n: n.startswith("L04")),
    ("batch5_P01_P03", "Pilot Program / VR (P01-P03)", lambda n: n.startswith("P0")),
    ("batch6_J01", "Jonathan Side Story (J01)", lambda n: n.startswith("J01")),
]


def extract_scenes_from_apk(apk_path):
    with zipfile.ZipFile(apk_path, "r") as zf:
        data = zf.read("assets/bin/Data/globalgamemanagers")
    # Extract ordered Unity scene list (Assets/Scenes/.../<name>.unity)
    pat = re.compile(rb"Assets/[^\x00]{1,120}\.unity")
    scenes = []
    for m in pat.finditer(data):
        path = m.group(0).decode("ascii", "replace")
        name = os.path.splitext(os.path.basename(path))[0]
        scenes.append((len(scenes), name, path))
    return scenes


def generate_replay(batch_key, stages, replay_path):
    lines = [
        f"# Auto-generated stage tour for {batch_key} ({len(stages)} stages)",
        "# Boot via CAMPAIGN tap to initialize GameConfig / Warmech / Audio / Services",
        "touch M+20 M+30 480 380",
    ]
    cur = 300
    first_is_l01s01 = (len(stages) > 0 and stages[0][0] == 8 and stages[0][1] == "L01S01")
    if first_is_l01s01:
        lines.append(f"cap M+{cur} L01S01")
        remaining = stages[1:]
    else:
        cur = 270
        remaining = stages

    # Cutscene / fade-in stages that need extra frames before 3D scene fades in
    EXTRA_SETTLE = {
        "P02S04": 350,
        "J01S06_02": 480,
    }
    for idx, name, _path in remaining:
        lines.append("")
        lines.append(f"loadscene M+{cur + 5} 7 blank")
        lines.append(f"unload M+{cur + 15}")
        lines.append(f"loadscene M+{cur + 35} {idx} {name}")
        settle = EXTRA_SETTLE.get(name, 130)
        cur = cur + 35 + settle
        lines.append(f"cap M+{cur} {name}")

    lines.append("")
    lines.append(f"quit M+{cur + 15}")
    os.makedirs(os.path.dirname(replay_path), exist_ok=True)
    with open(replay_path, "w") as f:
        f.write("\n".join(lines) + "\n")


def inspect_png_stats(png_path):
    if not os.path.exists(png_path):
        return None
    with tempfile.NamedTemporaryFile(suffix=".bmp", delete=False) as tf:
        bmp_path = tf.name
    try:
        subprocess.run(
            ["sips", "-s", "format", "bmp", png_path, "--out", bmp_path],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=True,
        )
        with open(bmp_path, "rb") as f:
            data = f.read()
        pix_off = struct.unpack_from("<I", data, 10)[0]
        w, h = struct.unpack_from("<ii", data, 18)
        bpp = struct.unpack_from("<H", data, 28)[0]
        h = abs(h)
        step = bpp // 8
        pix = data[pix_off:]
        row_stride = ((w * step + 3) // 4) * 4
        client_rows = max(1, h - 45) if h > 100 else h
        samples = []
        for y in range(0, client_rows, 4):
            base = y * row_stride
            for x in range(0, w, 4):
                off = base + x * step
                if off + 3 <= len(pix):
                    samples.append(pix[off : off + 3])
        uniq = len(set(samples))
        nb = sum(1 for p in samples if p != b"\x00\x00\x00")
        return {
            "width": w,
            "height": h,
            "uniq_colors": uniq,
            "nonblack_pct": round(100.0 * nb / max(1, len(samples)), 1),
        }
    finally:
        if os.path.exists(bmp_path):
            os.remove(bmp_path)


def parse_batch_log(log_path, stages, png_prefix):
    with open(log_path, "r", errors="replace") as f:
        lines = f.readlines()

    # Segment log lines per stage using [SCENE] payload levelN / [TOUR] >>> Loading / [CAP]
    stage_by_idx = {idx: name for idx, name, _ in stages}
    stage_lines = {name: [] for _, name, _ in stages}
    cur_stage = None
    global_errors = {
        "alloc_fail": 0,
        "obb_err": 0,
        "gl_invalid": 0,
        "invalid_access": 0,
        "oom": 0,
    }

    re_scene = re.compile(r"\[SCENE\] payload level(\d+)")
    re_tour_load = re.compile(r"\[TOUR\] >>> Loading scene idx=(\d+) \(([^)]+)\)")
    re_sync_ok = re.compile(r"\[TOUR\] Synced GameConfig\.Mission=(0x[0-9a-fA-F]+) for (\S+)")
    re_sync_null = re.compile(r"\[TOUR\] Mission lookup returned NULL for (\S+)")

    synced_map = {}
    scene_loaded_set = set()

    for line in lines:
        if "[ALLOC-FAIL]" in line:
            global_errors["alloc_fail"] += 1
        if "[OBB-ERR]" in line:
            global_errors["obb_err"] += 1
        if "GL_INVALID" in line:
            global_errors["gl_invalid"] += 1
        if "[invalid_access]" in line:
            global_errors["invalid_access"] += 1
        if "Could not allocate memory" in line:
            global_errors["oom"] += 1

        m_sync = re_sync_ok.search(line)
        if m_sync:
            synced_map[m_sync.group(2)] = m_sync.group(1)
        m_snull = re_sync_null.search(line)
        if m_snull:
            synced_map[m_snull.group(1)] = "NULL"

        m_tl = re_tour_load.search(line)
        if m_tl:
            sidx = int(m_tl.group(1))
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
        r"\[PERF\] swap=(\d+).*?fps=([0-9.]+).*?drw/f=(\d+).*?shd_miss=(\d+).*?heap_used=(\d+)MB heap_free=(\d+)MB"
    )
    re_res = re.compile(
        r"\[RES\] swap=(\d+).*?mb=(\d+)\((\d+)KB,pk=(\d+)KB,fb=(\d+)\).*?vbuf=(\d+)/(\d+)"
    )
    re_vram_named = re.compile(
        r"\[VRAM\] (\S+) vgl_vram=\d+MB vgl_ram=\d+MB \| tracked=([0-9.]+)MB \(2d=([0-9.]+)MB/(\d+) ds=([0-9.]+)MB/(\d+) mip=[0-9.]+MB/\d+ cube=[0-9.]+MB/\d+ comp=([0-9.]+)MB/(\d+) rt=([0-9.]+)MB/(\d+) vid=[0-9.]+MB/\d+ buf=([0-9.]+)MB\)"
    )
    re_cap = re.compile(r"\[CAP\] Saved .*/([A-Za-z0-9_.-]+)\.ppm \(frame=(\d+)")

    results = []
    for idx, name, _path in stages:
        sl = stage_lines[name]
        max_drw = 0
        last_drw = 0
        fps_list = []
        heap_used = 0
        mb_live_kb = 0
        mb_pk_kb = 0
        mb_fb = 0
        max_vbuf = 0
        vram = None
        cap_frame = None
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
                drw = int(mp.group(3))
                last_drw = drw
                if drw > max_drw:
                    max_drw = drw
                fps_list.append(float(mp.group(2)))
                heap_used = int(mp.group(5))
            mr = re_res.search(line)
            if mr:
                mb_live_kb = int(mr.group(3))
                mb_pk_kb = int(mr.group(4))
                mb_fb = max(mb_fb, int(mr.group(5)))
                max_vbuf = max(max_vbuf, int(mr.group(6)))
            mv = re_vram_named.search(line)
            if mv and mv.group(1) == name:
                vram = {
                    "tracked_mb": float(mv.group(2)),
                    "tex2d_mb": float(mv.group(3)),
                    "comp_mb": float(mv.group(7)),
                    "comp_cnt": int(mv.group(8)),
                    "rt_mb": float(mv.group(9)),
                    "buf_mb": float(mv.group(11)),
                }
            mc = re_cap.search(line)
            if mc and mc.group(1) == name:
                cap_frame = int(mc.group(2))

        png_path = f"{png_prefix}_{name}.png"
        png = inspect_png_stats(png_path)

        issues = []
        if name not in scene_loaded_set:
            issues.append("scene_not_loaded")
        if cap_frame is None:
            issues.append("cap_missing")
        if png is None:
            issues.append("png_missing")
        else:
            if png["width"] != 1920 or png["height"] != 1152:
                issues.append(f"png_dim_{png['width']}x{png['height']}")
            if png["uniq_colors"] < 500 or png["nonblack_pct"] < 15.0:
                issues.append(f"low_visual(uniq={png['uniq_colors']},nb={png['nonblack_pct']}%)")
        if max_drw < 15:
            issues.append(f"low_drw({max_drw})")
        if alloc_fail > 0:
            issues.append(f"alloc_fail={alloc_fail}")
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
            x.startswith(("scene_not_loaded", "cap_missing", "png_missing", "alloc_fail", "obb_err", "gl_invalid", "low_visual"))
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
            "mission_synced": synced_map.get(name, "CAMPAIGN" if name == "L01S01" else "NONE"),
            "mission_enter": mission_enter,
            "cap_frame": cap_frame,
            "max_drw": max_drw,
            "last_drw": last_drw,
            "vram": vram,
            "mb_live_mb": round(mb_live_kb / 1024.0, 1),
            "mb_peak_mb": round(mb_pk_kb / 1024.0, 1),
            "mb_fb": mb_fb,
            "heap_used_mb": heap_used,
            "max_vbuf": max_vbuf,
            "alloc_fail": alloc_fail,
            "obb_err": obb_err,
            "gl_invalid": gl_inv,
            "nre_cnt": nre_cnt,
            "unity_errs": unity_errs,
            "png": png,
            "png_path": png_path,
        })

    return results, global_errors


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--batches", nargs="*", help="Subset of batch keys to run (default: all 6)")
    ap.add_argument("--parse-only", action="store_true", help="Only re-parse existing logs/PNGs")
    args = ap.parse_args()

    all_scenes = extract_scenes_from_apk(APK_PATH)
    playable = [(idx, name, path) for idx, name, path in all_scenes if name not in NON_PLAYABLE]
    print(f"Total Unity scenes: {len(all_scenes)} | Playable stages: {len(playable)}")
    if len(playable) != 58:
        print(f"WARNING: Expected 58 playable stages, found {len(playable)}", file=sys.stderr)

    os.makedirs(OUT_ROOT, exist_ok=True)
    selected = set(args.batches) if args.batches else None
    all_summaries = {}

    for batch_key, label, pred in BATCH_ORDER:
        stages = [s for s in playable if pred(s[1])]
        if selected and batch_key not in selected:
            # Load prior summary if exists
            sfile = os.path.join(OUT_ROOT, batch_key, "summary.json")
            if os.path.exists(sfile):
                with open(sfile) as f:
                    all_summaries[batch_key] = json.load(f)
            continue

        bdir = os.path.join(OUT_ROOT, batch_key)
        os.makedirs(bdir, exist_ok=True)
        replay_path = os.path.join(bdir, f"{batch_key}.replay")
        out_prefix = os.path.join(bdir, batch_key)
        log_path = f"{out_prefix}.log"

        generate_replay(batch_key, stages, replay_path)
        timeout = 420 if len(stages) >= 12 else 300
        rc = 0
        if not args.parse_only:
            print(f"\n=== Running {batch_key}: {label} ({len(stages)} stages, timeout={timeout}s) ===", flush=True)
            cmd = [os.path.join(ROOT, "tools", "vita3k_bg_run.sh"), replay_path, out_prefix, str(timeout)]
            proc = subprocess.run(cmd, cwd=ROOT)
            rc = proc.returncode
            print(f"=== Finished {batch_key}: rc={rc} ===", flush=True)

        if os.path.exists(log_path):
            stage_res, gerr = parse_batch_log(log_path, stages, out_prefix)
            summary = {
                "batch": batch_key,
                "label": label,
                "rc": rc,
                "stage_count": len(stages),
                "pass_count": sum(1 for r in stage_res if r["status"] == "PASS"),
                "warn_count": sum(1 for r in stage_res if r["status"] == "WARN"),
                "fail_count": sum(1 for r in stage_res if r["status"] == "FAIL"),
                "global_errors": gerr,
                "stages": stage_res,
            }
            with open(os.path.join(bdir, "summary.json"), "w") as f:
                json.dump(summary, f, indent=2)
            all_summaries[batch_key] = summary
            for r in stage_res:
                vt = r["vram"]["tracked_mb"] if r["vram"] else -1
                vc = r["vram"]["comp_mb"] if r["vram"] else -1
                vb = r["vram"]["buf_mb"] if r["vram"] else -1
                uc = r["png"]["uniq_colors"] if r["png"] else -1
                nb = r["png"]["nonblack_pct"] if r["png"] else -1
                print(
                    f"  [{r['status']:4s}] idx={r['idx']:2d} {r['name']:10s} "
                    f"drw={r['max_drw']:3d} vram={vt:4.1f}MB(comp={vc:4.1f},buf={vb:4.1f}) "
                    f"mb={r['mb_live_mb']:4.1f}MB uniq={uc:5d} nb={nb:5.1f}% "
                    f"issues={','.join(r['issues']) or '-'}",
                    flush=True,
                )
        else:
            print(f"ERROR: Missing log {log_path}", file=sys.stderr)

    # Save combined report
    combined_path = os.path.join(OUT_ROOT, "all_58_summary.json")
    with open(combined_path, "w") as f:
        json.dump(all_summaries, f, indent=2)
    tot = sum(s["stage_count"] for s in all_summaries.values())
    tp = sum(s["pass_count"] for s in all_summaries.values())
    tw = sum(s["warn_count"] for s in all_summaries.values())
    tf = sum(s["fail_count"] for s in all_summaries.values())
    print(f"\n=== OVERALL: {tot} stages | PASS={tp} WARN={tw} FAIL={tf} | Saved {combined_path} ===")


if __name__ == "__main__":
    main()
