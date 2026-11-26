# Hàng đợi kiểm thử máy thật PS Vita — M8 (`hw_run_5` → `hw_run_6`)

- **Ngày cập nhật**: 2026-11-27
- **Bản dựng đang chạy trên máy PS Vita của người dùng (`hw_run_5`)**: `943e7b4` (chuỗi M8 **P1 → P3 → P2 → P4**)
- **Bản dựng release mới sẵn sàng cho `hw_run_6` (`IMPL_TEST_HARNESS=OFF`)**: `e3b2d82` (`main`, bổ sung **P6** `9fd2cc7` + **P5** `e3b2d82`, 0 hook IL2CPP/game mới trong `PATCHES.md`; `build_vita/implosion_vita.self` `709 KB` đã build xanh và cài khớp Vita3K `IMPL00001/eboot.bin`)
- **QUY TẮC BẮT BUỘC VỚI `/Volumes/VITA`**:
  - **TUYỆT ĐỐI KHÔNG chép `eboot.bin` mới (`e3b2d82`) lên `/Volumes/VITA` trước khi đã kéo xong `analysis/hw_run_5/boot.log`!**
  - Chỉ được ghi vào đúng 2 thư mục `/Volumes/VITA/app/IMPL00001/` và `/Volumes/VITA/data/implosion/`. Giữ nguyên OBB STORED (`3.086.753.619 B`) đang có trên thẻ.
- **Trạng thái M8 trong `BUGS.md`**: **P1, P2, P3, P5, P6 đang ở `PENDING_HW_TEST`**; **P4 đã xác nhận OK ở `hw_run_4`** (thêm dọn cảnh báo `getAccount` chờ kiểm lại ở `hw_run_5`). Không đánh dấu `FIXED` trước khi có bằng chứng từ PS Vita thật.

---

## Bước 1 (LÀM TRƯỚC TIÊN): Thu hồi log `hw_run_5` (bản `943e7b4` — P1–P4)

Khi người dùng thử xong bản M8 (`943e7b4`) trên máy thật và cắm lại USB VitaShell (`/Volumes/VITA`):

```bash
mkdir -p analysis/hw_run_5
cp /Volumes/VITA/data/implosion/boot.log analysis/hw_run_5/boot.log
ls -la /Volumes/VITA/data/psp2core-*.psp2dmp 2>/dev/null && cp /Volumes/VITA/data/psp2core-*.psp2dmp analysis/hw_run_5/ || echo "0 psp2core"

echo "=== KIỂM TRA M8 hw_run_5 (P1-P4) ==="
echo -n "UNMAPPED getAccount: "; grep -c "method=getAccount" analysis/hw_run_5/boot.log || true
echo -n "Auto-END L01S01: ";     grep -c "Fallback cutscene auto-END" analysis/hw_run_5/boot.log || true
echo -n "LOAD-UI events: ";      grep -c "\[LOAD-UI\]" analysis/hw_run_5/boot.log || true
echo -n "Unknown compression: "; grep -c "Unknown compression" analysis/hw_run_5/boot.log || true
echo -n "GL_INVALID_ENUM: ";     grep -c "GL_INVALID_ENUM" analysis/hw_run_5/boot.log || true
echo -n "WAIT-TIMEOUT: ";        grep -c "\[WAIT-TIMEOUT\]" analysis/hw_run_5/boot.log || true
grep -E '\[OBB-IO\]|\[LOADPROF\]|\[LOAD-UI\]|\[VIDEO\]|\[GPG\]|\[SHADER\] Boot-to-frame1|mission_enter' analysis/hw_run_5/boot.log | head -n 120
```

---

## Bước 2: Chép bản dựng mới `e3b2d82` (P6 + P5) lên `/Volumes/VITA` cho `hw_run_6`

**Chỉ chạy sau khi Bước 1 đã lưu thành công `analysis/hw_run_5/boot.log`!**

```bash
test -s analysis/hw_run_5/boot.log || { echo "STOP: Kéo analysis/hw_run_5/boot.log trước!"; exit 1; }
ls -ld /Volumes/VITA/app/IMPL00001 /Volumes/VITA/data/implosion
cp -f build_vita/implosion_vita.self /Volumes/VITA/app/IMPL00001/eboot.bin
cp -f build_vita/implosion_vita.vpk  /Volumes/VITA/data/implosion/Implosion_M8_P6_P5.vpk
cmp build_vita/implosion_vita.self /Volumes/VITA/app/IMPL00001/eboot.bin && echo "EBOOT_OK"
cmp build_vita/implosion_vita.vpk  /Volumes/VITA/data/implosion/Implosion_M8_P6_P5.vpk && echo "VPK_OK"
sync
```

> Tuỳ chọn để kiểm chứng trường hợp **cài mới (xoá `playerprefs.ini`) → OPTIONS mặc định LOW**: có thể sao lưu rồi xoá `/Volumes/VITA/data/implosion/files/playerprefs.ini` (chỉ xoá tuỳ chọn cài đặt, KHÔNG xoá `user_profile.json` là file save tiến độ màn chơi!).

---

## Bước 3: Quy trình kiểm thử trên PS Vita thật (`hw_run_6` — P6 + P5)

1. **P5 – Mặc định LOW trên bản cài mới & độ chính xác cảm ứng (`e3b2d82`)**:
   - Nếu đã xoá `playerprefs.ini`: quan sát game tự qua `trailer.mp4` (không đứng màn đen), vào Main Menu → mở **OPTIONS** → xác nhận mục **QUALITY** hiển thị sẵn **`LOW`**.
   - Kiểm tra cảm ứng chạm chính xác mọi nút (**OPTIONS**, nút Back góc dưới trái, **CAMPAIGN**, nút chọn màn) ở chế độ **LOW** (`628×356` software-scaled trong `720×408`).
   - Đo FPS (bật HUD **`L + R + SELECT`**) ở **LOW** (`628×356`) trong Chapter 1-1 & boss, sau đó đổi **OPTIONS → QUALITY** sang **MEDIUM** (`720×408` native HW, 0 blit), kiểm tra thoát game và mở lại vẫn giữ **MEDIUM** (không bị ghi đè về LOW) và đo lại FPS để so sánh.
2. **P6 – Chống cạn VRAM & chống tụt 0,1–0,4 FPS khi sang màn tiếp theo Chapter 1 (`9fd2cc7`)**:
   - Chơi qua **Chapter 1-1** và tiếp tục chuyển sang **màn kế tiếp (1-2)** — kiểm tra màu sắc 3D & UI (RGB565 không đảo R↔B, UI sắc nét `512px`, cảnh 3D `256px`).
   - Kiểm tra xem còn bị tụt FPS về `0,1–0,4 FPS` khi sang màn 1-2 hay không (OBB mirror thiếu `sharedassets9.assets.split9` giờ đã fast-fail không bão retry 33×/khung; nếu cần dữ liệu 1-2 đầy đủ 100%, cần nguồn OBB gốc sạch từ Google Play).

---

## Bước 4: Thu hồi bằng chứng sau `hw_run_6` (`analysis/hw_run_6/`)

```bash
mkdir -p analysis/hw_run_6
cp /Volumes/VITA/data/implosion/boot.log analysis/hw_run_6/boot.log
cp /Volumes/VITA/data/implosion/files/playerprefs.ini analysis/hw_run_6/playerprefs.ini 2>/dev/null || true
ls -la /Volumes/VITA/data/psp2core-*.psp2dmp 2>/dev/null && cp /Volumes/VITA/data/psp2core-*.psp2dmp analysis/hw_run_6/ || echo "0 psp2core"

echo "=== KIỂM TRA M8 hw_run_6 (P6 + P5) ==="
echo -n "QUALITY logs: ";           grep -c "\[QUALITY\]" analysis/hw_run_6/boot.log || true
echo -n "ANativeWindow reset 0x0: ";grep -c "ANativeWindow_setBuffersGeometry(0x0" analysis/hw_run_6/boot.log || true
echo -n "Incomplete split fastfail:";grep -c "incomplete split" analysis/hw_run_6/boot.log || true
echo -n "sharedassets9 retries: ";  grep -c "sharedassets9" analysis/hw_run_6/boot.log || true
echo -n "GL_INVALID_ENUM: ";        grep -c "GL_INVALID_ENUM" analysis/hw_run_6/boot.log || true
echo -n "WAIT-TIMEOUT: ";           grep -c "\[WAIT-TIMEOUT\]" analysis/hw_run_6/boot.log || true
grep -E '\[QUALITY\]|\[NDK\]|\[VRAM\]|\[VRAM-TOP\]|\[PERF\]|\[OBB-IO\]|mission_enter' analysis/hw_run_6/boot.log | head -n 120
```
