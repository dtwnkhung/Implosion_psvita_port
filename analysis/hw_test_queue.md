# Hàng đợi kiểm thử máy thật PS Vita — M11 (`hw_run_9`)

- **Ngày cập nhật**: 2026-11-27
- **Kết quả xác nhận từ `hw_run_8` (M10)**:
  - Màn 3 (`L01S03`) mượt và hết OOM, nhưng `render_scale=75` + `QUALITY_SETTINGS=0 (Low)` + `max_3d_tex_dim=256` + `RGB565` không dither làm đồ hoạ xuống cấp rõ rệt.
- **Bản dựng release M11 cho `hw_run_9` (`IMPL_TEST_HARNESS=OFF`)**:
  - `build_vita/implosion_vita.self` (`eboot.bin`): `801.726 B`, MD5 `a4709021b98ea6068ac76311447cf255`
  - `build_vita/implosion_vita.vpk` -> `/Volumes/VITA/vita-ports/implosion_vita.vpk` (`1.118.061 B`, MD5 `9879505a571f3585355aa3e4989df552`)
  - Dữ liệu `tex_cache/v4` (`21 MB` pre-warmed từ ASTC strict-aliasing fix) chép sẵn sang `/Volumes/VITA/data/implosion/tex_cache/v4`; giữ nguyên OBB `main.200463000.com.rayark.implosion.obb` (`3.090.964.667 B`) và `user_profile.json`.
- **QUY TẮC BẮT BUỘC VỚI `/Volumes/VITA`**:
  - Không chạm `/Volumes/VITA/data/implosion/files/user_profile.json` và không đụng `implosion_vita_1512.vpk`.

---

## Bước 1: Quy trình kiểm thử trên PS Vita thật (`hw_run_9` — M11)

1. **Đồ hoạ `960×544` Medium + Cache `tex_cache/v4`**:
   - Vào `OPTIONS`, xác nhận `QUALITY` ở `MEDIUM` (kèm `IMPL_M11_QUALITY_RESET=1` và độ phân giải `960×544`).
   - Quan sát ảnh nền World Map, Stage Select, chân dung Warmech (`RGBA8`) và cảnh 3D (`RGB565` Bayer 4×4 dither + `512px`, `tracked` kỳ vọng ~`50–52 MB`) hết hoàn toàn khối ô vuông `6×6` sau khi vá strict-aliasing ASTC.
   - Cache `ux0:data/implosion/tex_cache/v4/*.vtex` (`21 MB` / `23` file) đã có sẵn giúp lần boot/vào Stage đầu nhanh ngay lập tức.
2. **Kiểm tra mở khoá toàn bộ menu & giáp**:
   - Từ Title → `CAMPAIGN`: vào thẳng World Map (`CHAPTER 1–4`, `CHAPTER J` mở hoàn toàn, chuyển được độ khó `HARD`/`EXPERT`).
   - Kiểm tra màn hình `WARMECH SELECTION` (cả Campaign lẫn `EXTRA -> PILOT PROGRAM`): `AVALON`, `CRIMSON` (`LV 15`), và `JONATHAN` (`LV 30`) đều đã mở khoá.
   - Chơi `L01S01`, `L01S02`, `L01S03` bằng Avalon/Crimson; lưu ý **56 cảnh còn lại (`L01S04..L04S10`, `P01..P03`, `J01`)** đều bị thiếu mảnh `.split*` từ XAPK `1.5.6` nguồn nên `OBB-IO` sẽ fast-fail khi thử nạp dữ liệu từ `sharedassets12/14/25/31/39` hoặc các file `level` thiếu shard.

---

## Bước 2: Thu hồi bằng chứng sau `hw_run_9` (`analysis/hw_run_9/`)

```bash
mkdir -p analysis/hw_run_9
cp /Volumes/VITA/data/implosion/boot.log analysis/hw_run_9/boot.log
cp /Volumes/VITA/data/implosion/files/playerprefs.ini analysis/hw_run_9/playerprefs.ini 2>/dev/null || true
ls -la /Volumes/VITA/data/psp2core-*.psp2dmp 2>/dev/null && cp /Volumes/VITA/data/psp2core-*.psp2dmp analysis/hw_run_9/ || echo "0 psp2core"
grep -E '\[UNLOCK\]|\[VRAM\]|\[PERF\]|QUALITY|OBB-IO' analysis/hw_run_9/boot.log | tail -n 60
```
