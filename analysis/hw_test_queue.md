# Hàng đợi kiểm thử máy thật PS Vita — M7 (`hw_run_3`)

- **Ngày chuẩn bị**: 2026-11-26
- **Commit bản dựng đã chép sẵn lên thẻ**: `6a20c4c` (`main`, chuỗi M7 đầy đủ **L1 → L2 → L3 → L5 → L4**, bản release `IMPL_TEST_HARNESS=OFF`, 0 hook IL2CPP/game mới)
- **Trạng thái thẻ nhớ `/Volumes/VITA`**: **Đã mount và đã chép xong toàn bộ tệp M7** (chỉ ghi vào `/Volumes/VITA/app/IMPL00001/` và `/Volumes/VITA/data/implosion/`, đã kiểm `cmp` byte-for-byte + đối khớp dung lượng OBB + `sync`).
- **Trạng thái L1–L5 trong `BUGS.md`**: Toàn bộ đang ở **`PENDING_HW_TEST`** (chỉ chuyển `FIXED` sau khi xác nhận trên máy thật + kéo `boot.log` về `analysis/hw_run_3/`).

---

## 1. Các tệp đã được chép sẵn lên `/Volumes/VITA`

| Tệp nguồn (repo / máy Mac) | Đích trên thẻ nhớ PS Vita (`ux0:`) | Kích thước & kiểm chứng |
|---|---|---|
| `build_vita/implosion_vita.self` (`6a20c4c`) | `/Volumes/VITA/app/IMPL00001/eboot.bin` | `687 KB` (`cmp` khớp 100% byte-for-byte) — **chạy thẳng từ bubble Implosion trên màn hình chính**, không cần cài lại VPK vì `sce_sys/` không đổi từ M6 |
| `build_vita/implosion_vita.vpk` (`6a20c4c`) | `/Volumes/VITA/data/implosion/Implosion_M7.vpk` | `996 KB` (`cmp` khớp 100%, bản dự phòng nếu muốn cài lại qua VitaShell) |
| `../Implosion_never_lost_hope/vita_obb/main.200463000.com.rayark.implosion.obb` | `/Volumes/VITA/data/implosion/main.200463000.com.rayark.implosion.obb` | `3.086.753.619 B` (`2,875 GiB`, **100% STORED, căn lề 4 KB**, `0 Defl`, đã thay thế OBB Deflate 1,9 GiB cũ và đã kiểm chứng 0 lỗi `Unknown compression method` trên Vita3K) |

> **Lưu ý về OBB sạch Google Play (v1.5.6)**: Bản OBB STORED hiện tại được đóng gói lại từ xapk mirror (`7.968` entry hợp lệ; `66` entry hỏng không giải nén được ở nguồn đã bị bỏ qua minh bạch, xem `../Implosion_never_lost_hope/vita_obb/repack_report.txt`). Khi người dùng có OBB sạch v1.5.6 đặt tại `../Implosion_never_lost_hope/clean_obb/`, chỉ cần chạy lại `tools/repack_obb.py` từ bản sạch đó rồi chép đè vào `ux0:data/implosion/`.

---

## 2. Quy trình kiểm thử trên máy PS Vita thật (`hw_run_3` — 5 mục L1–L5)

Sau khi ngắt kết nối USB an toàn trên máy Mac / VitaShell, mở thẳng bubble **Implosion** trên màn hình chính PS Vita và kiểm tra theo thứ tự:

1. **L1 – Tốc độ load OBB STORED (sau logo Rayark & vào màn chơi)** (`90d89ba`):
   - Quan sát thời gian từ lúc qua logo Rayark tới Main Menu và từ lúc chọn `CAMPAIGN` (hoặc Chapter 1-1) tới lúc vào gameplay 3D.
   - Xác nhận nhanh hơn rõ rệt so với `hw_run_2`, cutscene chưa transcode bỏ qua tức thì (không khựng 2 giây).
   - Sau khi kéo `boot.log`, đối chiếu xác nhận **`0` lỗi `Unknown compression method`** (trước là `375`).
2. **L5 – Overlay UI loading động** (`85037c8`):
   - Quan sát sau logo Rayark và lúc nạp vào màn chơi: phải xuất hiện khung **`LOADING...  ASSETS:XMB  TEX:Y`** kèm thanh quét 10 đoạn xanh cyan chạy động ở cạnh đáy màn hình (không còn màn đen im lặng tưởng treo).
   - Xác nhận banner **tự ẩn hoàn toàn** ngay khi Main Menu hoặc gameplay Chapter 1 hiện ra (không bị đọng banner trong lúc chơi).
3. **L2 – Sạch lỗi `GL_INVALID_ENUM` & log đường nóng** (`72f71cb`):
   - Chơi tự nhiên, nhấn nhiều nút/cần analog (trước đây mỗi input ghi 2 dòng `IsInstanceOf` đồng bộ xuống thẻ).
   - Sau khi kéo `boot.log`, xác nhận: **`GL_INVALID_ENUM = 0`** (từ `307`), **`IsInstanceOf` ≤ 1** (từ `8.411`), file log gọn và có đầy đủ `[PERF]` được ghi qua bộ đệm RAM 32 KB.
4. **L4 – FPS gameplay thường & độ phân giải phần cứng `720×408`** (`6a20c4c`):
   - Trong Chapter 1-1, bấm **`L + R + SELECT`** bật HUD góc trên trái (`FPS / MS (MAX) / DRW / RAM / VRAM / HEAP`) — xác nhận HUD hiển thị sắc nét đúng tỉ lệ, cảm ứng chạm các nút menu/UI chính xác.
   - Quan sát FPS gameplay thường (mục tiêu **≥30 FPS ổn định**, trước là ~20 FPS ở `960×544`).
   - *(Tùy chọn so sánh)* Nếu muốn so sánh trực tiếp độ nét vs FPS, tạo tệp `ux0:data/implosion/config.ini`:
     ```ini
     show_fps=1
     render_scale=75   # mặc định 720x408 (HW scaler); thử 100 (960x544 gốc) hoặc 67 (640x368)
     fps_cap=0         # thử 30 nếu muốn khóa nhịp 30 FPS đều
     max_tex_dim=512   # thử 256 nếu muốn giảm thêm tải texture
     ```
5. **L3 – Boss Chapter 1 không còn đứng hình bội số 1 giây** (`fb63b5d`):
   - Chơi tới **Boss Chapter 1** (điểm đứng hình `1000 / 2000 / 3000 ms` ở `hw_run_2`) và đánh boss 1–2 phút.
   - Xác nhận **không còn hiện tượng khựng cứng 1 s / 2 s / 3 s**, FPS boss ổn định (mục tiêu không tụt dưới 25 FPS).
   - Kiểm tra sau trong `boot.log`: xem `vgl_ram` / `vgl_vram` còn dư, `miss=0` trong `rebased(...)`, và `0` dòng `[WAIT-TIMEOUT]`.

---

## 3. Thu hồi bằng chứng sau khi chạy trên máy thật (`analysis/hw_run_3/`)

Sau khi thử xong trên PS Vita và cắm lại USB VitaShell (`/Volumes/VITA`), chạy:

```bash
mkdir -p analysis/hw_run_3
cp /Volumes/VITA/data/implosion/boot.log analysis/hw_run_3/boot.log
ls -la /Volumes/VITA/data/psp2core-*.psp2dmp 2>/dev/null && cp /Volumes/VITA/data/psp2core-*.psp2dmp analysis/hw_run_3/ || true

echo "=== KIỂM TRA M7 (L1-L5) ==="
echo -n "Unknown compression: "; grep -c "Unknown compression" analysis/hw_run_3/boot.log || true
echo -n "GL_INVALID_ENUM: ";     grep -c "GL_INVALID_ENUM" analysis/hw_run_3/boot.log || true
echo -n "IsInstanceOf: ";        grep -c "IsInstanceOf" analysis/hw_run_3/boot.log || true
echo -n "WAIT-TIMEOUT: ";        grep -c "\[WAIT-TIMEOUT\]" analysis/hw_run_3/boot.log || true
echo -n "LOAD-UI events: ";      grep -c "\[LOAD-UI\]" analysis/hw_run_3/boot.log || true
grep -E 'Initializing vitaGL|\[CFG\]|\[SHADER\] Boot-to-frame1|\[LOAD-UI\]|\[WAIT-TIMEOUT\]|\[PERF\]' analysis/hw_run_3/boot.log | tail -n 80
```

Dựa trên phản hồi của người dùng và `analysis/hw_run_3/boot.log`, ta sẽ xác minh từng mục L1–L5 để đóng `FIXED` trong `BUGS.md` (cùng các mục M6 H1–H5 đã đạt từ `hw_run_2` + `hw_run_3`).
