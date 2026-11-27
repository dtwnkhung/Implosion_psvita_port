# Hàng đợi kiểm thử máy thật PS Vita — M10 (`hw_run_8`)

- **Ngày cập nhật**: 2026-11-27
- **Kết quả xác nhận từ `hw_run_7` (M9 S1–S4)**:
  - **S1 / S4 Màn 2 (`L01S02` - Neuroplasticity)**: vào, chơi hoàn chỉnh & quay lại Stage Select (`swap=10714..11864`) ở **`50–59,9 FPS`**, `rebased miss=0` ở combat, `Boot-to-frame1` giảm `51,8 → 27,0 s`.
  - **Vấn đề chuyển sang M10**:
    1. **Màn 3 (`L01S03`) crash OOM** (`psp2core-1795756946-0x0003bc2a7f-eboot.bin.psp2dmp`): `ASTCenc` xin 2 buffer RGBA32 `16 MB` khi `brk` Newlib chạm `211,1/224 MB` + `vsnprintf("%zu")` segfault trong `strlen`.
    2. **Load còn chậm** (`Boot 27,0 s`, `Menu 86,9 s`, `Stage 2 79,2 s`, `Map return 60,9 s`) do `ASTCenc` CPU (~48–67 s/cảnh) + ~7.600 OBB seek Pass 1/Menu.
- **Bản dựng release M10 cho `hw_run_8` (`IMPL_TEST_HARNESS=OFF`)**: `build_vita/implosion_vita.self` (`eboot.bin`), `build_vita/implosion_vita.vpk` (giữ nguyên OBB `3.090.964.667 B` đã chép từ M9).
- **QUY TẮC BẮT BUỘC VỚI `/Volumes/VITA`**:
  - Chỉ được ghi vào đúng 2 thư mục `/Volumes/VITA/app/IMPL00001/` và `/Volumes/VITA/data/implosion/`.
  - **KHÔNG** chạm `/Volumes/VITA/data/implosion/files/user_profile.json` (save tiến độ của người dùng).

---

## Bước 1: Quy trình kiểm thử trên PS Vita thật (`hw_run_8` — M10-1..M10-3)

1. **Lần chạy 1 (Cold cache — `obb_lh_cache.bin` & `tex_cache/v1/` vừa khởi tạo)**:
   - Xác nhận boot vào Menu mượt (chưa có `obb_lh_cache.bin` ở lần đầu, nhưng Pass 1+2 đã giảm nhiều nhờ LRU `8 MB` MemBlock + `256 KB` prefetch; cuối boot ghi xong `obb_lh_cache.bin`).
   - Quan sát thời gian vào **Menu** (không còn stall ~48 s của `ASTCenc`).
   - Kiểm tra trực quan màu sắc/alpha/font của Menu, Stage Select, và icon UI (vì chuyển từ `ASTCenc` sang `astc_decode.cpp` `RGB565`/`RGBA8`).
2. **Màn 3 Chapter 1 (`L01S03` - Synapse on Fire)**:
   - Từ Chapter 1 map → chọn **Màn 3 (`L01S03`)** → xác nhận **nạp thẳng vào gameplay 3D Màn 3**, KHÔNG còn `psp2core` OOM crash!
   - Chơi combat Màn 3, kiểm tra FPS, âm thanh, màu sắc mô hình/hiệu ứng, và `[VRAM]`/`[MEM]` headroom (`heap_used`, `sys_lpddr`, `vgl_vram`).
3. **Lần chạy 2 (Warm cache — thoát game và mở lại)**:
   - Kiểm tra `ux0:data/implosion/obb_lh_cache.bin` (`241 KB`) và `ux0:data/implosion/tex_cache/v1/*.vtex` tồn tại.
   - Đo lại thời gian **Boot-to-frame1**, **Menu load**, **Stage 2 (`L01S02`)** và **Stage 3 (`L01S03`)**: kỳ vọng Boot Pass 1+2 gần 0 ms OBB seek và thời gian load Menu/Stage rút ngắn mạnh nhiều lần.

---

## Bước 2: Thu hồi bằng chứng sau `hw_run_8` (`analysis/hw_run_8/`)

```bash
mkdir -p analysis/hw_run_8
cp /Volumes/VITA/data/implosion/boot.log analysis/hw_run_8/boot.log
cp /Volumes/VITA/data/implosion/files/playerprefs.ini analysis/hw_run_8/playerprefs.ini 2>/dev/null || true
ls -lh /Volumes/VITA/data/implosion/obb_lh_cache.bin /Volumes/VITA/data/implosion/tex_cache/v1 | head -n 30
ls -la /Volumes/VITA/data/psp2core-*.psp2dmp 2>/dev/null && cp /Volumes/VITA/data/psp2core-*.psp2dmp analysis/hw_run_8/ || echo "0 psp2core"

echo "=== KIỂM TRA M10 hw_run_8 ==="
grep -E '\[OBB-IO\]|\[SHADER\] Boot-to-frame1|\[LOADPROF\].*SUMMARY|\[ASTC-TEX\]|L01S03|L01S02' analysis/hw_run_8/boot.log | head -n 60
grep -E '\[PERF\]|\[VRAM\]|\[MEM\]' analysis/hw_run_8/boot.log | tail -n 50
echo -n "OOM/Could not allocate: "; grep -c "Could not allocate" analysis/hw_run_8/boot.log || true
echo -n "GL_INVALID_ENUM: ";        grep -c "GL_INVALID_ENUM" analysis/hw_run_8/boot.log || true
```
