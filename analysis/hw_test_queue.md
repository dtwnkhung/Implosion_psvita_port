# Hàng đợi kiểm thử máy thật PS Vita — M8 (`hw_run_5`)

- **Ngày chuẩn bị**: 2026-11-26
- **Commit bản dựng release sẵn sàng (`IMPL_TEST_HARNESS=OFF`)**: `943e7b4` (`main`, chuỗi M8 **P1 → P3 → P2 → P4**, 0 hook IL2CPP/game mới trong `PATCHES.md`)
- **Trạng thái thẻ nhớ `/Volumes/VITA`**: **Hiện chưa mount** (đã thu hồi `analysis/hw_run_4/boot.log` trước khi thẻ ngắt kết nối). Bản release `build_vita/implosion_vita.self` (`698 KB`) và `build_vita/implosion_vita.vpk` đã build xanh và đồng bộ 100% với Vita3K `IMPL00001/eboot.bin`.
- **Trạng thái M8 trong `BUGS.md`**: **P1, P2, P3 đang ở `PENDING_HW_TEST`**; **P4 đã xác nhận OK trên máy thật ở `hw_run_4`** (thêm dọn cảnh báo `getAccount` + log `dt`, chờ kiểm chứng lại ở `hw_run_5`). Không đánh dấu `FIXED` cho P1–P3 trước khi có bằng chứng `hw_run_5`.

---

## 1. Chép bản dựng M8 lên `/Volumes/VITA` (khi cắm lại USB VitaShell)

Chỉ ghi vào đúng hai thư mục `/Volumes/VITA/app/IMPL00001/` và `/Volumes/VITA/data/implosion/`. OBB STORED (`3.086.753.619 B`, `2,875 GiB`) trên thẻ giữ nguyên — **không cần chép lại OBB**.

```bash
ls -ld /Volumes/VITA/app/IMPL00001 /Volumes/VITA/data/implosion
cp -f build_vita/implosion_vita.self /Volumes/VITA/app/IMPL00001/eboot.bin
cp -f build_vita/implosion_vita.vpk  /Volumes/VITA/data/implosion/Implosion_M8.vpk
cmp build_vita/implosion_vita.self /Volumes/VITA/app/IMPL00001/eboot.bin && echo "EBOOT_OK"
cmp build_vita/implosion_vita.vpk  /Volumes/VITA/data/implosion/Implosion_M8.vpk && echo "VPK_OK"
sync
```

> Sau khi `EBOOT_OK` và `sync` xong, ngắt USB an toàn và mở thẳng bubble **Implosion** trên màn hình chính PS Vita (không cần cài lại VPK vì `sce_sys/` không đổi).

---

## 2. Quy trình kiểm thử trên máy PS Vita thật (`hw_run_5` — P1 → P3 → P2 → P4)

1. **P3 – Hết kẹt nền title ~5 phút ở `L01S01.mp4` + Overlay Loading Implosion động (`e59bc40`)**:
   - Quan sát sau logo Rayark và ngay sau khi chọn **`CAMPAIGN`**: **KHÔNG bấm thêm nút skip/X** sau khi bấm `CAMPAIGN`.
   - Xác nhận cutscene `L01S01.mp4` không còn đóng băng ảnh nền `"Implosion never lose hope"` suốt 5 phút — tự kết thúc sau ~`0,15 s` và chuyển thẳng vào quá trình nạp Chapter 1.
   - Xác nhận khung loading sci-fi mới ở cạnh đáy màn hình hiển thị rõ ràng và **chạy động liên tục**: biểu tượng lõi kim cương Warmech nhấp nháy bên trái + vòng spinner xoay 8 đỉnh bên phải + `LOADING... ASSETS:XMB TEX:Y` + thanh quét cyan 10 đoạn.
   - Xác nhận banner **tự ẩn hoàn toàn** ngay khi Main Menu ổn định và ngay khi vào gameplay 3D Chapter 1-1 (không đọng lại trong lúc chơi).
2. **P2 – Tốc độ load Boot, Menu & Chapter 1 (`5390695`)**:
   - Ghi nhận thời gian thực tế cho 3 mốc so với baseline máy thật `hw_run_4`:
     - Boot → Frame 1 (baseline `hw_run_4`: **`48,7 s`**)
     - Rayark → Main Menu (baseline `hw_run_4`: **`68,5 s`**)
     - `CAMPAIGN` → Chapter 1-1 gameplay (baseline `hw_run_4`: **`74,3 s`** sau khi bỏ kẹt cutscene)
   - Xác nhận chất lượng hình ảnh/màu sắc 3D & UI trong Menu và Chapter 1-1 hoàn toàn bình thường (không sai kênh màu, không lỗi mip-skip hay NEON).
3. **P1 – Số đo `[LOADPROF]` trên máy thật (`c0c3a15`)**:
   - Chơi tự nhiên qua Chapter 1-1 (có thể bật HUD `L + R + SELECT` kiểm tra FPS `720×408` vẫn giữ `47–60 FPS` như `hw_run_4`).
   - Sau khi kéo `boot.log`, xem các dòng `[LOADPROF] 1s(...)` và `[LOADPROF] SUMMARY` để đối chiếu số `open`, `seek`, `hit`, `io`, `ds_cpu`, `mip`, và xác định phần thời gian còn lại (nếu có, chủ yếu là giải mã CPU ASTC trong Unity).
4. **P4 – GPG offline sạch cảnh báo (`943e7b4`)**:
   - Xác nhận vào thẳng Main Menu không hiện hộp thoại timeout Google Play, và `boot.log` có dòng `[GPG] setResultCallback ... (dt=...ms)` kèm **`0`** dòng `GetMethodID UNMAPPED: class=java/lang/Object method=getAccount`.

---

## 3. Thu hồi bằng chứng sau khi chạy trên máy thật (`analysis/hw_run_5/`)

Sau khi thử xong trên PS Vita và cắm lại USB VitaShell (`/Volumes/VITA`), chạy:

```bash
mkdir -p analysis/hw_run_5
cp /Volumes/VITA/data/implosion/boot.log analysis/hw_run_5/boot.log
ls -la /Volumes/VITA/data/psp2core-*.psp2dmp 2>/dev/null && cp /Volumes/VITA/data/psp2core-*.psp2dmp analysis/hw_run_5/ || echo "0 psp2core"

echo "=== KIỂM TRA M8 (P1-P4) ==="
echo -n "UNMAPPED getAccount: "; grep -c "method=getAccount" analysis/hw_run_5/boot.log || true
echo -n "Auto-END L01S01: ";     grep -c "Fallback cutscene auto-END" analysis/hw_run_5/boot.log || true
echo -n "LOAD-UI events: ";      grep -c "\[LOAD-UI\]" analysis/hw_run_5/boot.log || true
echo -n "Unknown compression: "; grep -c "Unknown compression" analysis/hw_run_5/boot.log || true
echo -n "GL_INVALID_ENUM: ";     grep -c "GL_INVALID_ENUM" analysis/hw_run_5/boot.log || true
echo -n "WAIT-TIMEOUT: ";        grep -c "\[WAIT-TIMEOUT\]" analysis/hw_run_5/boot.log || true
grep -E '\[OBB-IO\]|\[LOADPROF\]|\[LOAD-UI\]|\[VIDEO\]|\[GPG\]|\[SHADER\] Boot-to-frame1|mission_enter' analysis/hw_run_5/boot.log | head -n 120
```

Dựa trên số đo từ `analysis/hw_run_5/boot.log` và phản hồi người dùng, ta sẽ đối chiếu để chuyển các mục M8 đạt chuẩn sang `FIXED` trong `BUGS.md`.
