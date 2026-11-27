# Hàng đợi kiểm thử máy thật PS Vita — M9 (`hw_run_7`)

- **Ngày cập nhật**: 2026-11-27
- **Kết quả xác nhận từ `hw_run_6` (`e3b2d82`, M8 P6+P5)**:
  - `QUALITY_SETTINGS=0` (`Low`, `628×356`): xác nhận trong [analysis/hw_run_6/playerprefs.ini](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/hw_run_6/playerprefs.ini).
  - Chapter 1-1 (`L01S01`, `swap=1690..8229` tới `mission_exit`): **`25,1–59,9 FPS` (avg `42,0 FPS`)**, VRAM tracked ổn định **`42,5–42,7 MB`** (dư **`vgl_vram=24–27 MB`**, `sys_lpddr=31 MB`, `sys_cdram=16 MB`), 0 cạn VRAM, 0 crash, 0 `GL_INVALID_ENUM`, 0 `Unknown compression`, 0 `WAIT-TIMEOUT`.
  - Lỗi kẹt loading Màn 2 (`L01S02`) ở `swap=9338`: xác định do thiếu `sharedassets9.assets.split9` trong OBB mirror `1.5.6`.
- **Bản dựng release mới cho `hw_run_7` (`IMPL_TEST_HARNESS=OFF`)**: `f32483c` + `docs(M9)` (`build_vita/implosion_vita.self`, `Implosion_M9.vpk`, và OBB mới `3.090.964.667 B` đã khôi phục 4 shard `sharedassets9.split9`, `sharedassets11.split3`, `sharedassets17.split17`, `sharedassets19.split4` + 3 MP4 khớp 100% `file_size + CRC-32` từ `implosion_1.5.11_base.apk`).
- **QUY TẮC BẮT BUỘC VỚI `/Volumes/VITA`**:
  - Chỉ được ghi vào đúng 2 thư mục `/Volumes/VITA/app/IMPL00001/` và `/Volumes/VITA/data/implosion/`.
  - **KHÔNG** chạm `/Volumes/VITA/data/implosion/files/user_profile.json` (save tiến độ đã mở khoá Màn 2 `L01S02` của người dùng).

---

## Bước 1: Quy trình kiểm thử trên PS Vita thật (`hw_run_7` — M9 S1–S4)

1. **S3 – Thời gian Boot & quét OBB**:
   - Quan sát thời gian từ lúc bấm mở app tới màn hình Menu (`Boot-to-frame1` ở `hw_run_6` là `51,8 s`). Kỳ vọng giảm mạnh nhờ cache ZIP CD (`717 KB`) + Local Header (`280 KB`) trong RAM.
2. **S2 – Menu FPS khi phát `titlescreen.mp4`**:
   - Bật HUD `L + R + SELECT` (hoặc kiểm `boot.log` `[PERF]` lúc `drw/f=3`, `vid=1`) để kiểm tra FPS Menu có cải thiện rõ từ mức `18,1 FPS` nhờ NEON NV12→RGBA + `timeStamp` dedup + `glTexSubImage2D`.
3. **S1 – Vào và chơi Màn 2 Chapter 1 (`L01S02` - Neuroplasticity) & Màn 3 (`L01S03`)**:
   - Từ `CAMPAIGN` → chọn **Màn 2 (`Neuroplasticity`)** (hoặc tiếp tục sau Màn 1) → xác nhận không còn treo ở màn hình loading, nạp thẳng vào gameplay 3D Màn 2.
   - Chơi qua Màn 2 và thử vào **Màn 3 (`L01S03`, đã khôi phục `sharedassets11.assets.split3`)**.
   - Nếu thử vào các màn sau (ví dụ Ch1-4 `sharedassets12.assets` vốn vẫn thiếu shard ở bản mirror), kiểm tra khung cảnh báo `OBB ASSET INCOMPLETE: <tên>` ở cạnh dưới màn hình.
4. **S4 – `rebased` cache misses ở combat**:
   - Đánh quái ở Chapter 1-1 / 1-2 và kiểm tra `[PERF]` xem `rebased(... miss=...)` có giảm mạnh từ mức `601..1136` hay không.

---

## Bước 2: Thu hồi bằng chứng sau `hw_run_7` (`analysis/hw_run_7/`)

```bash
mkdir -p analysis/hw_run_7
cp /Volumes/VITA/data/implosion/boot.log analysis/hw_run_7/boot.log
cp /Volumes/VITA/data/implosion/files/playerprefs.ini analysis/hw_run_7/playerprefs.ini 2>/dev/null || true
ls -la /Volumes/VITA/data/psp2core-*.psp2dmp 2>/dev/null && cp /Volumes/VITA/data/psp2core-*.psp2dmp analysis/hw_run_7/ || echo "0 psp2core"

echo "=== KIỂM TRA M9 hw_run_7 (S1-S4) ==="
grep -E '\[OBB-IO\]|\[SHADER\] Boot-to-frame1|\[LOADPROF\]' analysis/hw_run_7/boot.log | head -n 40
echo -n "Fast-failing: ";        grep -c "Fast-failing" analysis/hw_run_7/boot.log || true
echo -n "sharedassets9: ";       grep -c "sharedassets9" analysis/hw_run_7/boot.log || true
echo -n "GL_INVALID_ENUM: ";     grep -c "GL_INVALID_ENUM" analysis/hw_run_7/boot.log || true
echo -n "WAIT-TIMEOUT: ";        grep -c "\[WAIT-TIMEOUT\]" analysis/hw_run_7/boot.log || true
grep -E '\[PERF\]|\[VRAM\]|mission_|L01S02|L01S03' analysis/hw_run_7/boot.log | tail -n 80
```
