# Hàng đợi kiểm thử máy thật PS Vita — M6 (`hw_run_2`)

- **Ngày chuẩn bị**: 2026-11-26
- **Commit bản dựng sẵn sàng**: `84daa13` (`main`, chuỗi M6 đầy đủ **H5 → H1 → H3 → H2 → H4**, `IMPL_TEST_HARNESS=OFF`)
- **Trạng thái thẻ nhớ `/Volumes/VITA` lúc tạo danh sách**: **Chưa mount** (`ls /Volumes` chỉ có `Macintosh HD`). Chưa ghi tệp vào thẻ.
- **Trạng thái H1–H5 trong `BUGS.md`**: Toàn bộ đang ở **`PENDING_HW_TEST`** (chỉ chuyển `FIXED` sau khi xác nhận trên máy thật + kéo `boot.log` về `analysis/hw_run_2/`).

---

## 1. Các tệp bản dựng đã sẵn sàng (chỉ chép vào `app/IMPL00001` và `data/implosion`)

| Tệp nguồn trong repo / máy Mac | Đích trên thẻ nhớ PS Vita (`ux0:`) | Ghi chú |
|---|---|---|
| `build_vita/implosion_vita.vpk` (1,0 MB) | Cài qua VitaShell (khuyến nghị cho lần này) | Cập nhật đồng bộ `eboot.bin`, `param.sfo` (`STITLE="Implosion"`), `icon0.png`, `pic0.png`, `livearea/contents/*` và tự làm mới cache LiveArea của Vita OS |
| `build_vita/implosion_vita.self` (701 KB) | `/Volumes/VITA/app/IMPL00001/eboot.bin` | Dùng nếu cập nhật nhanh trực tiếp qua thẻ (lưu ý: muốn LiveArea/icon H1 đổi mới trên màn hình chính Vita cần cài lại VPK hoặc Refresh LiveArea trong VitaShell) |
| `build_vita/sce_sys/*` | `/Volumes/VITA/app/IMPL00001/sce_sys/` | Gồm `icon0.png` (128×128), `pic0.png` (960×544), `livearea/contents/bg.png` (840×500), `startup.png` (280×158), `template.xml` (đều 8-bit indexed PNG) |
| `~/Library/Application Support/Vita3K/Vita3K/fs/ux0/data/implosion/movie_vita/` | `/Volumes/VITA/data/implosion/movie_vita/` | Tùy chọn nhưng **rất khuyến nghị cho H3**: gồm `movie/titlescreen.mp4` (512×288 H.264 Baseline L3.0, 6,8 MB) và `titlescreen_bg.vbg` (576 KB khung nền tĩnh dự phòng). Cutscene OBB (`L01S01.mp4`, v.v.) tự đọc trực tiếp zero-copy từ file `.obb` sẵn có. |

### Lệnh chép an toàn khi cắm thẻ `/Volumes/VITA` (CHỈ đụng `IMPL00001` & `data/implosion`)

```bash
# Cách A (khuyến nghị để kiểm chứng cả H1 LiveArea): chép VPK vào ux0:data/implosion/ rồi cài bằng VitaShell
cp build_vita/implosion_vita.vpk /Volumes/VITA/data/implosion/implosion_vita.vpk

# Cách B (cập nhật trực tiếp app/IMPL00001):
cp build_vita/implosion_vita.self /Volumes/VITA/app/IMPL00001/eboot.bin
cp build_vita/implosion_vita.vpk_param.sfo /Volumes/VITA/app/IMPL00001/sce_sys/param.sfo
mkdir -p /Volumes/VITA/app/IMPL00001/sce_sys/livearea/contents
cp build_vita/sce_sys/icon0.png build_vita/sce_sys/pic0.png /Volumes/VITA/app/IMPL00001/sce_sys/
cp build_vita/sce_sys/livearea/contents/* /Volumes/VITA/app/IMPL00001/sce_sys/livearea/contents/

# Tùy chọn H3 (video nền menu 512x288 + ảnh nền dự phòng):
mkdir -p /Volumes/VITA/data/implosion/movie_vita/movie
cp "$HOME/Library/Application Support/Vita3K/Vita3K/fs/ux0/data/implosion/movie_vita/titlescreen_bg.vbg" \
   /Volumes/VITA/data/implosion/movie_vita/
cp "$HOME/Library/Application Support/Vita3K/Vita3K/fs/ux0/data/implosion/movie_vita/movie/titlescreen.mp4" \
   /Volumes/VITA/data/implosion/movie_vita/movie/
```

*(Tùy chọn cho H3 nếu cutscene 720p đọc trực tiếp từ OBB có giật trên máy thật: chạy `python3 tools/transcode_movies.py --obb ../Implosion_never_lost_hope/extracted/Android/obb/com.rayark.implosion/main.200463000.com.rayark.implosion.obb --out-dir /Volumes/VITA/data/implosion/movie_vita --all` để transcode toàn bộ video sang 512×288 Baseline L3.0.)*

---

## 2. Quy trình kiểm thử trên máy PS Vita thật (5 mục H1–H5)

1. **H1 – Icon & LiveArea** (`3b8867e`):
   - Kiểm tra bong bóng (bubble) trên màn hình chính PS Vita hiển thị icon `Implosion` (không còn vòng tròn rỗng/mặc định) và tên `"Implosion"`.
   - Chạm mở trang LiveArea: kiểm tra ảnh nền `bg.png`, nút khởi động `startup.png`, và màn hình splash `pic0.png` khi nhấn mở game.
2. **H2 – Tiến độ nạp/biên dịch shader & bộ nhớ đệm lần 2** (`0ab4bc0`):
   - **Lần chạy 1**: Quan sát màn hình tiến độ khởi động `IMPLOSION - NEVER LOSE HOPE - PS VITA` chạy qua các mốc nạp `.so` → khởi tạo Unity → biên dịch shader (không còn màn đen im lặng). Khi vào Chapter 1-1 lần đầu, quan sát banner `"COMPILING SHADERS"` ở đáy màn hình nếu có shader mới biên dịch.
   - **Lần chạy 2** (thoát game rồi mở lại): Xác nhận vào menu nhanh rõ rệt nhờ cache GXP (`ux0:data/implosion/shader_cache/v5/`), các dòng `[SHADER]` trong `boot.log` báo `HIT`.
3. **H3 – Video nền Menu & Cutscene** (`a548d86` + `84daa13`):
   - Ở màn hình Main Menu (`CAMPAIGN / EXTRA / OPTIONS`): xác nhận nền xanh vũ trụ `titlescreen.mp4` **chuyển động mượt** (không còn màn đen) hoặc ít nhất hiển thị nền tĩnh `titlescreen_bg.vbg`.
   - Chọn `CAMPAIGN`: xác nhận cutscene mở màn `L01S01.mp4` phát được hình + tiếng (hoặc bỏ qua/chuyển tiếp mượt vào Chapter 1-1 mà không treo hay crash).
4. **H5 – Ánh xạ nút tay cầm trong gameplay** (`916746e`):
   - Vào Chapter 1-1 gameplay (sau đoạn hội thoại & hướng dẫn).
   - Nhấn lần lượt **`□`**, **`×`**, **`○`**, **`△`**: xác nhận **KHÔNG nút nào mở menu Pause**.
   - Kiểm tra chức năng đúng: **`□`** = đánh cận chiến, **`×`** = né/dash, **giữ `R` + `○`/`△`/`□`** = kỹ năng ARK, **cần analog trái** = di chuyển, **cần analog phải** = ngắm & bắn súng, **`START`** = mở menu Pause.
5. **H4 – Hiệu năng gameplay, HUD FPS & tùy chọn `config.ini`** (`84daa13`):
   - Trong Chapter 1-1 (đặc biệt lúc đánh quái/di chuyển), bấm tổ hợp **`L + R + SELECT`** để bật HUD góc trên trái (`FPS / MS (MAX) / DRW / RAM / VRAM / HEAP`) — xác nhận không kích hoạt Pause, bấm lần nữa để tắt.
   - Chơi thực tế 2–3 phút để `[PERF]` ghi đủ mẫu vào `ux0:data/implosion/boot.log` (mỗi 2 giây một dòng).
   - *(Tùy chọn)* Nếu muốn thử cân bằng độ mượt/độ nét trên máy thật, tạo tệp `ux0:data/implosion/config.ini` thử:
     ```ini
     show_fps=1
     fps_cap=30
     max_tex_dim=256
     ```

---

## 3. Thu hồi bằng chứng sau khi chạy trên máy thật (`analysis/hw_run_2/`)

Sau khi thử xong trên PS Vita và mount lại thẻ nhớ vào `/Volumes/VITA`, chạy:

```bash
mkdir -p analysis/hw_run_2
cp /Volumes/VITA/data/implosion/boot.log analysis/hw_run_2/boot.log
ls -la /Volumes/VITA/data/psp2core-*.psp2dmp 2>/dev/null && cp /Volumes/VITA/data/psp2core-*.psp2dmp analysis/hw_run_2/ || true
grep -E '\[PERF\]|\[SHADER\]|\[VIDEO\]|\[INPUT\]|\[CFG\]|\[AUDIO\]' analysis/hw_run_2/boot.log | tail -n 80
```

Dựa trên phản hồi của người dùng và `analysis/hw_run_2/boot.log`, ta sẽ chốt `FIXED` các mục đã đạt và tiếp tục tinh chỉnh (đặc biệt H4 nếu FPS máy thật vẫn chưa đạt mục tiêu).
