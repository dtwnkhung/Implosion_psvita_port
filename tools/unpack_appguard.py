#!/usr/bin/env python3
"""
Static AppGuard unpacker / decryptor for Implosion: Never Lose Hope (Android v1.5.6, armeabi-v7a).
Strictly verifies SHA-256 preimages before unpacking:
  - libil2cpp.so: UCL NRV2E decompression + 32-bit XOR (0x01221b20) + relocation & PT_DYNAMIC restoration
  - global-metadata.dat: RC4 (first 128 KB, key derived from libAppGuard.so @ 0xa06a0/0xa06b0) + XOR 0xAA remainder
"""
import argparse
import hashlib
import os
import struct
import sys

EXPECTED_LIBIL2CPP_SHA256 = "4e3276789ea4315bc865a036e4160093e148aa73aed01ad75717b475a1b794db"
EXPECTED_METADATA_SHA256 = "42e6bc2d3f5633127b74cd7ddfdc6cf7fe06b6c208b3987391a7b6be1e471a7c"
EXPECTED_UNPACKED_IL2CPP_SHA256 = "a0dde0adc78d914e2397f0091a354b8694080d40c6b2b4a516ab88e05b474d2a"
EXPECTED_DECRYPTED_METADATA_SHA256 = "c801fb54186503c71f1ce5a3ca118bb535d0569f66baace1c11fbec76432bdb9"

# Derived from libAppGuard_unpacked.so @ 0x69286..0x692e8 (pool @ 0xa06a0, indices @ 0xa06b0)
METADATA_RC4_KEY = bytes.fromhex("85f792591090f66ce10cb6acb79dde2c")


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def nrv2e_decompress(src: bytes) -> tuple[bytes, int]:
    out = bytearray()
    ip = 0
    bb = 0
    last_m_off = 1

    def getbit() -> int:
        nonlocal bb, ip
        if (bb & 0x7F) == 0:
            bb = ((src[ip] << 1) + 1) & 0xFFFFFFFF
            ip += 1
        else:
            bb = (bb << 1) & 0xFFFFFFFF
        return (bb >> 8) & 1

    while True:
        while getbit():
            out.append(src[ip])
            ip += 1
        m_off = 1
        while True:
            b1 = getbit()
            b2 = getbit()
            m_off = (m_off * 2 + b1) & 0xFFFFFFFF
            if b2:
                break
            b3 = getbit()
            m_off = (m_off - 0x80000001) & 0xFFFFFFFF
            m_off = (m_off * 2 + b3) & 0xFFFFFFFF
        if m_off == 2:
            m_off = last_m_off
            m_len = getbit()
        else:
            r7 = (((m_off + 0x1000000 - 3) << 8) + src[ip]) & 0xFFFFFFFF
            ip += 1
            if r7 == 0xFFFFFFFF:
                break
            m_len = (r7 & 1) ^ 1
            m_off = (r7 >> 1) + 1
            last_m_off = m_off
        m_len = m_len * 2 + getbit()
        if m_len == 0:
            m_len = 1
            while True:
                b1 = getbit()
                b2 = getbit()
                m_len = m_len * 2 + b1
                if b2:
                    break
            m_len += 2
        if m_off > 0x500:
            m_len += 1
        pos = len(out) - m_off
        for _ in range(m_len + 1):
            out.append(out[pos])
            pos += 1
    return bytes(out), ip


def unpack_libil2cpp(in_path: str, out_path: str) -> None:
    raw = open(in_path, "rb").read()
    digest = sha256_bytes(raw)
    if digest != EXPECTED_LIBIL2CPP_SHA256:
        raise RuntimeError(
            f"libil2cpp.so SHA-256 mismatch: got {digest}, expected {EXPECTED_LIBIL2CPP_SHA256}"
        )
    buf = bytearray(raw)
    phoff = struct.unpack_from("<I", buf, 28)[0]
    phentsize = struct.unpack_from("<H", buf, 42)[0]
    phnum = struct.unpack_from("<H", buf, 44)[0]
    phs = [struct.unpack_from("<8I", buf, phoff + i * phentsize) for i in range(phnum)]

    def v2f(va: int) -> int:
        for p_type, p_off, p_vaddr, _, p_filesz, _, _, _ in phs:
            if p_type == 1 and p_vaddr <= va < p_vaddr + p_filesz:
                return p_off + (va - p_vaddr)
        raise ValueError(f"Unmapped vaddr {hex(va)}")

    stub_off = phs[-1][1]
    data_rel = struct.unpack_from("<I", buf, stub_off)[0]
    meta = struct.unpack_from("<11I", buf, stub_off + data_rel)
    _, _, _, _, rel_vals_va, rel_cnt, rel_offs_va, decomp_sz, xor_sz, dest_off, comp_sz = meta

    out, consumed = nrv2e_decompress(bytes(buf[dest_off : dest_off + comp_sz]))
    if len(out) != decomp_sz or consumed != comp_sz:
        raise RuntimeError(f"NRV2E mismatch: {len(out)}!={decomp_sz} or {consumed}!={comp_sz}")
    buf[dest_off : dest_off + decomp_sz] = out

    if xor_sz > 0:
        key = struct.pack("<I", xor_sz)
        xor_start = dest_off + decomp_sz
        for i in range(xor_sz):
            buf[xor_start + i] ^= key[i & 3]

    rel_offs = []
    if rel_cnt > 0:
        offs_f = v2f(rel_offs_va)
        vals_f = v2f(rel_vals_va)
        rel_offs = [struct.unpack_from("<I", buf, offs_f + i * 4)[0] for i in range(rel_cnt)]
        rel_vals = [struct.unpack_from("<I", buf, vals_f + i * 4)[0] for i in range(rel_cnt)]
        for i in range(rel_cnt):
            struct.pack_into("<I", buf, offs_f + i * 4, 0)
        for i in range(rel_cnt):
            struct.pack_into("<I", buf, v2f(rel_offs[i]), rel_vals[i])

    dyn_reldyn_va = dyn_reldyn_sz = dyn_relplt_va = dyn_relplt_sz = 0
    for i, ph in enumerate(phs):
        if ph[0] == 2:  # PT_DYNAMIC
            dyn_va = ph[2]
            dyn_f = v2f(dyn_va)
            n_ent = 0
            while True:
                t, v = struct.unpack_from("<II", buf, dyn_f + n_ent * 8)
                if t == 17: dyn_reldyn_va = v
                elif t == 18: dyn_reldyn_sz = v
                elif t == 23: dyn_relplt_va = v
                elif t == 2: dyn_relplt_sz = v
                n_ent += 1
                if t == 0:
                    break
            dyn_sz = n_ent * 8
            struct.pack_into("<I", buf, phoff + i * phentsize + 4, dyn_f)
            struct.pack_into("<I", buf, phoff + i * phentsize + 16, dyn_sz)
            struct.pack_into("<I", buf, phoff + i * phentsize + 20, dyn_sz)
            for k in range(n_ent):
                t, _ = struct.unpack_from("<II", buf, dyn_f + k * 8)
                if t == 0x0C:  # DT_INIT (AppGuard stub)
                    for j in range(k, n_ent - 1):
                        nt, nv = struct.unpack_from("<II", buf, dyn_f + (j + 1) * 8)
                        struct.pack_into("<II", buf, dyn_f + j * 8, nt, nv)
                    struct.pack_into("<II", buf, dyn_f + (n_ent - 1) * 8, 0, 0)
                    break
            struct.pack_into("<I", buf, 32, 0)
            struct.pack_into("<H", buf, 48, 0)
            struct.pack_into("<H", buf, 50, 0)

    # Restore original r_offset for all 626 AppGuard-redirected .rel.dyn + .rel.plt entries
    if rel_cnt > 0:
        restored_rels = 0
        for tab_va, tab_sz in [(dyn_reldyn_va, dyn_reldyn_sz), (dyn_relplt_va, dyn_relplt_sz)]:
            if not tab_va or not tab_sz:
                continue
            tab_f = v2f(tab_va)
            for idx_r in range(tab_sz // 8):
                r_off = struct.unpack_from("<I", buf, tab_f + idx_r * 8)[0]
                if rel_vals_va <= r_off < rel_vals_va + rel_cnt * 4:
                    slot = (r_off - rel_vals_va) // 4
                    struct.pack_into("<I", buf, tab_f + idx_r * 8, rel_offs[slot])
                    restored_rels += 1
        if restored_rels != rel_cnt:
            raise RuntimeError(f"Expected {rel_cnt} restored relocations, got {restored_rels}")

    out_bytes = bytes(buf)
    out_digest = sha256_bytes(out_bytes)
    if EXPECTED_UNPACKED_IL2CPP_SHA256 and out_digest != EXPECTED_UNPACKED_IL2CPP_SHA256:
        raise RuntimeError(f"Unexpected unpacked libil2cpp.so SHA-256: {out_digest}")
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    open(out_path, "wb").write(out_bytes)
    print(f"[OK] Unpacked libil2cpp.so -> {out_path} ({len(out_bytes)} B, sha256={out_digest[:16]}...)")


def rc4(key: bytes, data: bytes) -> bytes:
    S = list(range(256))
    j = 0
    klen = len(key)
    for i in range(256):
        j = (j + S[i] + key[i % klen]) & 0xFF
        S[i], S[j] = S[j], S[i]
    out = bytearray(len(data))
    i = j = 0
    for idx, b in enumerate(data):
        i = (i + 1) & 0xFF
        j = (j + S[i]) & 0xFF
        S[i], S[j] = S[j], S[i]
        out[idx] = b ^ S[(S[i] + S[j]) & 0xFF]
    return bytes(out)


def decrypt_metadata(in_path: str, out_path: str) -> None:
    raw = open(in_path, "rb").read()
    digest = sha256_bytes(raw)
    if digest != EXPECTED_METADATA_SHA256:
        raise RuntimeError(
            f"global-metadata.dat SHA-256 mismatch: got {digest}, expected {EXPECTED_METADATA_SHA256}"
        )
    dec = bytearray(len(raw))
    split = min(len(raw), 0x20000)
    dec[:split] = rc4(METADATA_RC4_KEY, raw[:split])
    for i in range(split, len(raw)):
        dec[i] = raw[i] ^ 0xAA
    magic, ver = struct.unpack_from("<II", dec, 0)
    if magic != 0xFAB11BAF or ver != 24:
        raise RuntimeError(f"Decrypted metadata header invalid: magic=0x{magic:08x}, ver={ver}")
    out_bytes = bytes(dec)
    out_digest = sha256_bytes(out_bytes)
    if out_digest != EXPECTED_DECRYPTED_METADATA_SHA256:
        raise RuntimeError(f"Unexpected decrypted metadata SHA-256: {out_digest}")
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    open(out_path, "wb").write(out_bytes)
    print(f"[OK] Decrypted global-metadata.dat -> {out_path} ({len(out_bytes)} B, sha256={out_digest[:16]}...)")


def main() -> int:
    ap = argparse.ArgumentParser(description="Unpack Implosion v1.5.6 AppGuard-protected artifacts")
    ap.add_argument("--apk-dir", required=True, help="Extracted APK directory")
    ap.add_argument("--out-dir", required=True, help="Output directory for unpacked artifacts")
    args = ap.parse_args()

    unpack_libil2cpp(
        os.path.join(args.apk_dir, "lib/armeabi-v7a/libil2cpp.so"),
        os.path.join(args.out_dir, "libil2cpp.so"),
    )
    decrypt_metadata(
        os.path.join(args.apk_dir, "assets/bin/Data/Managed/Metadata/global-metadata.dat"),
        os.path.join(args.out_dir, "global-metadata.dat"),
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
