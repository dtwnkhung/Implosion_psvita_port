#!/usr/bin/env python3
"""
Repack Implosion Android OBB into a 100% STORED (uncompressed), 4 KB-aligned
32-bit ZIP archive for fast direct reads on PS Vita (fixes L1).

Why:
- Unity's Android OBB streaming reader expects STORED entries; mirror .xapk OBBs
  re-compressed 7,851/8,034 entries with Deflate, forcing slow CPU decompression
  on PS Vita's Cortex-A9 and triggering 'Unknown compression method' retries on
  corrupted local headers.
- Never fabricates missing/corrupted data: entries whose local header or Deflate
  stream cannot be decompressed cleanly are omitted and listed in the report.
  Already-STORED entries with bit-level CRC-32 mismatch (e.g. MP4s) are copied
  raw as-is with their actual CRC-32 recomputed and reported transparently.
"""

import argparse
import os
import struct
import sys
import time
import zipfile
import zlib

LOCAL_FILE_HEADER_SIG = 0x04034B50
CENTRAL_DIR_SIG       = 0x02014B50
EOCD_SIG              = 0x06054B50
ZIP32_MAX             = 0xFFFFFFFF


def dos_time_date(dt):
    y, mo, d, h, mi, s = dt
    if y < 1980:
        y, mo, d, h, mi, s = (1980, 1, 1, 0, 0, 0)
    dos_time = (h << 11) | (mi << 5) | (s // 2)
    dos_date = ((y - 1980) << 9) | (mo << 5) | d
    return dos_time, dos_date


def repack_obb(src_path: str, dst_path: str, align: int = 4096, report_path: str = None) -> int:
    t0 = time.time()
    os.makedirs(os.path.dirname(os.path.abspath(dst_path)), exist_ok=True)
    tmp_path = dst_path + ".tmp"

    ok_defl = 0
    ok_stor = 0
    raw_crc_mismatch = []
    skipped_corrupt = []
    cd_records = []

    with open(src_path, "rb") as raw_in, zipfile.ZipFile(src_path, "r") as zf_in, open(tmp_path, "wb", buffering=4 * 1024 * 1024) as out:
        infos = zf_in.infolist()
        total = len(infos)
        print(f"[repack_obb] Reading {src_path} ({total} entries, align={align}B)...")

        cur_off = 0
        for idx, info in enumerate(infos):
            name_bytes = info.filename.encode("utf-8")
            flag_bits = 0x0800 if (info.flag_bits & 0x0800) else 0  # UTF-8 flag only, no data descriptor
            dos_t, dos_d = dos_time_date(info.date_time)

            # Inspect local header directly to avoid failing silently or silently fabricating data
            raw_in.seek(info.header_offset)
            lh = raw_in.read(30)
            if len(lh) < 30:
                skipped_corrupt.append((info.filename, "truncated local header"))
                continue
            lsig, _, _, lmethod, _, _, _, _, _, lnlen, lelen = struct.unpack("<IHHHHHIIIHH", lh)
            if lsig != LOCAL_FILE_HEADER_SIG:
                skipped_corrupt.append((info.filename, f"corrupt local header sig=0x{lsig:08x} (method={lmethod})"))
                continue

            data_off = info.header_offset + 30 + lnlen + lelen
            payload_size = 0
            actual_crc = 0

            # Compute alignment extra padding for local header so file payload starts on `align` boundary
            base_hdr_len = 30 + len(name_bytes)
            if align > 1:
                rem = (cur_off + base_hdr_len) % align
                pad_len = (align - rem) % align
            else:
                pad_len = 0
            local_extra = b"\x00" * pad_len

            if info.compress_type == zipfile.ZIP_STORED:
                # Stream large STORED entries (e.g. 133 MB MP4s) in chunks to stay low-memory
                payload_size = info.file_size
                if cur_off + base_hdr_len + pad_len + payload_size > ZIP32_MAX:
                    raise RuntimeError(f"Output exceeds 4 GiB ZIP32 limit at entry {info.filename}")

                # Pre-scan CRC while streaming? Write header with placeholder CRC, patch CRC after copy
                lh_pos = cur_off
                out.write(struct.pack(
                    "<IHHHHHIIIHH",
                    LOCAL_FILE_HEADER_SIG, 20, flag_bits, 0, dos_t, dos_d,
                    info.CRC, payload_size, payload_size, len(name_bytes), pad_len
                ))
                out.write(name_bytes)
                if pad_len:
                    out.write(local_extra)

                raw_in.seek(data_off)
                rem_bytes = payload_size
                crc_acc = 0
                while rem_bytes > 0:
                    chunk = raw_in.read(min(rem_bytes, 4 * 1024 * 1024))
                    if not chunk:
                        raise RuntimeError(f"Unexpected EOF reading stored entry {info.filename}")
                    crc_acc = zlib.crc32(chunk, crc_acc)
                    out.write(chunk)
                    rem_bytes -= len(chunk)
                actual_crc = crc_acc & 0xFFFFFFFF

                if actual_crc != info.CRC:
                    raw_crc_mismatch.append((info.filename, f"STORED CRC mismatch (src=0x{info.CRC:08x}, actual=0x{actual_crc:08x}, sz={payload_size})"))
                    # Patch local header CRC so archive is self-consistent for unzip -t
                    end_pos = out.tell()
                    out.seek(lh_pos + 14)
                    out.write(struct.pack("<I", actual_crc))
                    out.seek(end_pos)
                else:
                    ok_stor += 1

            elif info.compress_type == zipfile.ZIP_DEFLATED:
                raw_in.seek(data_off)
                comp = raw_in.read(info.compress_size)
                try:
                    decomp = zlib.decompress(comp, -15)
                except zlib.error as e:
                    skipped_corrupt.append((info.filename, f"zlib decompress failed: {e}"))
                    continue

                actual_crc = zlib.crc32(decomp) & 0xFFFFFFFF
                if len(decomp) != info.file_size or actual_crc != info.CRC:
                    skipped_corrupt.append((
                        info.filename,
                        f"Deflate CRC/size mismatch (len={len(decomp)}/{info.file_size}, crc=0x{actual_crc:08x}/0x{info.CRC:08x})"
                    ))
                    continue

                payload_size = len(decomp)
                if cur_off + base_hdr_len + pad_len + payload_size > ZIP32_MAX:
                    raise RuntimeError(f"Output exceeds 4 GiB ZIP32 limit at entry {info.filename}")

                lh_pos = cur_off
                out.write(struct.pack(
                    "<IHHHHHIIIHH",
                    LOCAL_FILE_HEADER_SIG, 20, flag_bits, 0, dos_t, dos_d,
                    actual_crc, payload_size, payload_size, len(name_bytes), pad_len
                ))
                out.write(name_bytes)
                if pad_len:
                    out.write(local_extra)
                out.write(decomp)
                ok_defl += 1
            else:
                skipped_corrupt.append((info.filename, f"unsupported compression method {info.compress_type}"))
                continue

            cd_records.append((
                flag_bits, dos_t, dos_d, actual_crc, payload_size,
                name_bytes, info.internal_attr, info.external_attr, lh_pos
            ))
            cur_off = out.tell()

            if (idx + 1) % 1000 == 0 or (idx + 1) == total:
                print(f"  [{idx + 1}/{total}] written={len(cd_records)} skipped={len(skipped_corrupt)} out={cur_off / 1e9:.2f} GB")

        # Write Central Directory (standard 32-bit ZIP, zero extra fields in CD)
        cd_offset = out.tell()
        if cd_offset > ZIP32_MAX:
            raise RuntimeError("Central Directory offset exceeds ZIP32 limit")
        for (flag_bits, dos_t, dos_d, crc, sz, name_bytes, iattr, eattr, lh_pos) in cd_records:
            out.write(struct.pack(
                "<IHHHHHHIIIHHHHHII",
                CENTRAL_DIR_SIG, 20, 20, flag_bits, 0, dos_t, dos_d,
                crc, sz, sz, len(name_bytes), 0, 0, 0, iattr, eattr, lh_pos
            ))
            out.write(name_bytes)
        cd_size = out.tell() - cd_offset

        # Write End of Central Directory
        n_entries = len(cd_records)
        out.write(struct.pack(
            "<IHHHHIIH",
            EOCD_SIG, 0, 0, n_entries, n_entries, cd_size, cd_offset, 0
        ))
        final_size = out.tell()

    os.replace(tmp_path, dst_path)
    elapsed = time.time() - t0

    summary_lines = [
        f"Repack complete in {elapsed:.1f}s",
        f"  Source : {src_path} ({os.path.getsize(src_path):,} bytes)",
        f"  Output : {dst_path} ({final_size:,} bytes = {final_size / (1024**3):.3f} GiB)",
        f"  Alignment : {align} bytes (all entries STORED, ZIP32 standard)",
        f"  Entries written : {len(cd_records)} (Deflate->Stored: {ok_defl}, Stored->Stored: {ok_stor}, Stored raw w/ CRC mismatch: {len(raw_crc_mismatch)})",
        f"  Entries omitted (corrupt/unrecoverable, NOT fabricated): {len(skipped_corrupt)}",
    ]
    print("\n".join(summary_lines))

    if raw_crc_mismatch:
        print("\n[WARN] Stored entries with source CRC mismatch (copied raw verbatim; requires clean Google Play OBB to fix):")
        for fn, reason in raw_crc_mismatch:
            print(f"  - {fn}: {reason}")
    if skipped_corrupt:
        print(f"\n[WARN] {len(skipped_corrupt)} corrupt entries omitted (requires clean Google Play OBB to restore):")
        for fn, reason in skipped_corrupt[:15]:
            print(f"  - {fn}: {reason}")
        if len(skipped_corrupt) > 15:
            print(f"  ... and {len(skipped_corrupt) - 15} more (see report)")

    if report_path:
        os.makedirs(os.path.dirname(os.path.abspath(report_path)), exist_ok=True)
        with open(report_path, "w", encoding="utf-8") as rf:
            rf.write("\n".join(summary_lines) + "\n\n")
            rf.write("## Stored entries with source CRC-32 mismatch (copied raw)\n")
            for fn, reason in raw_crc_mismatch:
                rf.write(f"- `{fn}`: {reason}\n")
            rf.write("\n## Corrupt/unrecoverable entries omitted (not fabricated)\n")
            for fn, reason in skipped_corrupt:
                rf.write(f"- `{fn}`: {reason}\n")
        print(f"[repack_obb] Wrote report -> {report_path}")

    return 0


def main():
    ap = argparse.ArgumentParser(description="Repack Implosion OBB into 100% STORED 4KB-aligned ZIP32")
    ap.add_argument("--src", required=True, help="Source Android .obb file")
    ap.add_argument("--dst", required=True, help="Destination repacked .obb file")
    ap.add_argument("--align", type=int, default=4096, help="Data alignment in bytes (default: 4096)")
    ap.add_argument("--report", default=None, help="Optional markdown/text report path for corrupt entries")
    args = ap.parse_args()
    sys.exit(repack_obb(args.src, args.dst, args.align, args.report))


if __name__ == "__main__":
    main()
