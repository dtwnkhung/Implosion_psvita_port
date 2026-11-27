# Hàng đợi kiểm thử máy thật PS Vita — M11 + M12 (`hw_run_9`)

- **Ngày cập nhật**: 2026-11-27
- **Kết quả xác nhận từ `hw_run_8` (M10)**:
  - Màn 3 (`L01S03`) mượt và hết OOM, nhưng `render_scale=75` + `QUALITY_SETTINGS=0 (Low)` + `max_3d_tex_dim=256` + `RGB565` không dither làm đồ hoạ xuống cấp rõ rệt; thêm phản hồi M12 về khung màu hồng khi `WM-1 PALADIN` bắn ở C1-4 và nhiễu màu màn thiếu sáng.
- **Bản dựng release M12 cho `hw_run_9` (`IMPL_TEST_HARNESS=OFF`)**:
  - `build_vita/implosion_vita.self` (`eboot.bin`): `802.267 B`, MD5 `60120d5c0b34520d24a0127d7879c14b`
  - `build_vita/implosion_vita.vpk` -> `/Volumes/VITA/vita-ports/implosion_vita.vpk` (`1.118.515 B`, MD5 `1cb67996a2b11ff8dfe6b61b8e54bd45`)
  - **OBB BẮT BUỘC CẬP NHẬT**: chép `../Implosion_never_lost_hope/vita_obb/main.200463000.com.rayark.implosion.obb` (`3.091.677.317 B`, MD5 `1d605fe6b775f22b59163f4d83274b12`, `8.015` entry gồm `fx_flare_red` `1da5eab4...` và `crawler_attack_02_fx_02` `b0f013b0...`) -> `/Volumes/VITA/data/implosion/main.200463000.com.rayark.implosion.obb` (cũng nên xoá `/Volumes/VITA/data/implosion/tex_cache/v4` & `obb_lh_cache.bin` cũ để tái tạo cache `v5` và LH cache `8015/8015`).
- **QUY TẮC BẮT BUỘC VỚI `/Volumes/VITA`**:
  - Không chạm `/Volumes/VITA/data/implosion/files/user_profile.json` và không đụng `implosion_vita_1512.vpk`.

---

## Bước 1: Quy trình kiểm thử trên PS Vita thật (`hw_run_9` — M11 + M12)

1. **Đồ hoạ `960×544` Medium + Fix C1-4 & vùng tối (`tex_cache/v5`)**:
   - Vào `OPTIONS`, xác nhận `QUALITY` ở `MEDIUM` (kèm `IMPL_M11_QUALITY_RESET=1` và độ phân giải `960×544`).
   - Quan sát ảnh nền World Map, Stage Select, chân dung Warmech (`RGBA8`) và cảnh 3D (`RGB565` Bayer 4×4 dither khoá luma vùng tối + `512px`, `tracked` kỳ vọng ~`52–57 MB`) hết hoàn toàn khối ô vuông `6×6` và nhiễu hạt xanh/tím vùng tối.
   - Cache mới dùng `ux0:data/implosion/tex_cache/v5/*.vtex` (giữ `<=128px` ở `RGBA8`).
2. **Kiểm tra mở khoá & chiến đấu màn tối (`C1-1..C1-4`)**:
   - Từ Title → `CAMPAIGN`: vào thẳng World Map (`CHAPTER 1–4`, `CHAPTER J` mở hoàn toàn, chuyển được độ khó `HARD`/`EXPERT`).
   - Kiểm tra màn hình `WARMECH SELECTION`: `AVALON`, `CRIMSON` (`LV 15`), và `JONATHAN` (`LV 30`) đều đã mở khoá.
   - Vào `C1-1..C1-4`, đặc biệt đấu với `WM-1 PALADIN` ở `C1-4`: xác nhận đạn bắn là tia lửa cam/đỏ sạch sẽ, không còn khung hồng neon hay quầng xanh/tím; lưu ý các cảnh sau bị thiếu `.split*` từ XAPK `1.5.6` gốc (`19` entry chưa thể khôi phục) vẫn kích hoạt `OBB-IO` fast-fail khi chạm shard thiếu.

---

## Bước 2: Thu hồi bằng chứng sau `hw_run_9` (`analysis/hw_run_9/`)

```bash
mkdir -p analysis/hw_run_9
cp /Volumes/VITA/data/implosion/boot.log analysis/hw_run_9/boot.log
cp /Volumes/VITA/data/implosion/files/playerprefs.ini analysis/hw_run_9/playerprefs.ini 2>/dev/null || true
ls -la /Volumes/VITA/data/psp2core-*.psp2dmp 2>/dev/null && cp /Volumes/VITA/data/psp2core-*.psp2dmp analysis/hw_run_9/ || echo "0 psp2core"
grep -E '\[UNLOCK\]|\[VRAM\]|\[PERF\]|QUALITY|OBB-IO' analysis/hw_run_9/boot.log | tail -n 60
```
