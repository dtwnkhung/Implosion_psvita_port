# Hàng đợi kiểm thử máy thật PS Vita — M11 (`hw_run_9`)

- **Ngày cập nhật**: 2026-11-27
- **Kết quả xác nhận từ `hw_run_8` (M10)**:
  - Màn 3 (`L01S03`) mượt và hết OOM, nhưng `render_scale=75` + `QUALITY_SETTINGS=0 (Low)` + `max_3d_tex_dim=256` + `RGB565` không dither làm đồ hoạ xuống cấp rõ rệt.
- **Bản dựng release M11 cho `hw_run_9` (`IMPL_TEST_HARNESS=OFF`)**:
  - `build_vita/implosion_vita.self` -> `/Volumes/VITA/app/IMPL00001/eboot.bin` (`801.669 B`, MD5 `0313f0892503704c74988278f9643d09`)
  - `build_vita/implosion_vita.vpk` -> `/Volumes/VITA/vita-ports/implosion_vita.vpk` (`1.118.093 B`, MD5 `e0408e8fef14b19e0901ee3867e0ce6e`)
  - Giữ nguyên OBB `main.200463000.com.rayark.implosion.obb` (`3.090.964.667 B`).
- **QUY TẮC BẮT BUỘC VỚI `/Volumes/VITA`**:
  - Không chạm `/Volumes/VITA/data/implosion/files/user_profile.json` và không đụng `implosion_vita_1512.vpk`.

---

## Bước 1: Quy trình kiểm thử trên PS Vita thật (`hw_run_9` — M11)

1. **Đồ hoạ `960×544` Medium + Cache `tex_cache/v3`**:
   - Vào `OPTIONS`, xác nhận `QUALITY` tự chuyển sang `MEDIUM` (nhờ `IMPL_M11_QUALITY_RESET=1` nâng cấp một lần từ `0 -> 1`).
   - Quan sát UI, chữ, chân dung Warmech (`RGBA8`) và cảnh 3D (`RGB565` Bayer 4×4 dither + `512px`, `tracked` kỳ vọng ~`51–52 MB`).
   - So sánh thời gian nạp lại sau khi cache mới `ux0:data/implosion/tex_cache/v3/*.vtex` được sinh ở lần chạy đầu.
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
