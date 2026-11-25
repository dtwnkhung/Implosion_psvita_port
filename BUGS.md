
## REOPENED → RESOLVED (Claude review 2026-11-25, commit c25fbda / tag m5-done)

- **B1 – Dải đen ngang giữa màn hình & thiếu/méo đa giác môi trường 3D trong gameplay**: **FIXED**
  - **Nguyên nhân gốc**: Unity Static Batching gộp tới ~64.000 đỉnh (`2.046.400 B`, `stride=32`) vào chung một VBO tĩnh và phát ~82 lệnh `glDrawElements` mỗi khung hình với dải chỉ số đỉnh cao (`idx = [6688..63938]`). `vitaGL` (`STRICT_DRAW_COMPLIANCE`) truyền con trỏ gốc của toàn bộ VBO 2 MB cho cả 4 vertex stream (`sceGxmSetVertexStream`) cùng chỉ số gốc vào `sceGxmDraw`, khiến bộ đệm vòng upload vertex mỗi khung hình trên Vita3K bị tràn (~82 draw × 4 stream × ~1,5 MB ≈ ~490 MB/khung hình) — ghi đè đỉnh giữa các draw, gây mất hàng loạt ô sàn (lộ nền đen `glClearColor`) và tạo các dải đen/thanh chéo cắt ngang màn hình.
  - **Cách sửa**: Triển khai rebase chỉ số đỉnh chuẩn GLES3 trong `gl_shim_DrawElements` (`src/reimpl/egl_shim.c`): với các lệnh `glDrawElements(GL_UNSIGNED_SHORT)` dùng VBO có `imin >= 64`, dịch offset mỗi vertex attribute thêm `imin * stride` và chuẩn hóa chỉ số về `[0..imax-imin]`, rút lượng dữ liệu vertex stream mỗi draw từ ~8 MB xuống vài trăm byte (~0,3 MB/khung hình). Đồng thời sửa theo dõi texture unit (`g_bound_tex_2d_units[32]`), swizzle `Alpha8` `(0,0,0,R) → (255,255,255,v)` (chữ HUD/hội thoại trắng sắc nét), orphan buffer cho `glMapBufferRange`/`glMapBuffer`, và dùng `libvitaGL.a` chuẩn theo `tools/setup_deps.sh` (0 hook vào logic game/IL2CPP).
  - **Bằng chứng kiểm chứng (Vita3K nền quy tắc 7, 5 PNG 1920×1152 MD5 khác nhau, 0 dải đen/đa giác méo)**:
    - [analysis/verify/m5_final_menu_notimeout.png](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m5_final_menu_notimeout.png) (MD5 `1df19810e207856cdd0a1867e6518bf8`)
    - [analysis/verify/m5_final_intro.png](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m5_final_intro.png) (MD5 `8d228cd1b7ceaf191383d5107e7f459c`)
    - [analysis/verify/m5_final_tutorial.png](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m5_final_tutorial.png) (MD5 `0d682381d91e4429dcfb837b383194db`)
    - [analysis/verify/m5_final_hud.png](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m5_final_hud.png) (MD5 `d8227d513ac613ea5d87222615fc9af1`)
    - [analysis/verify/m5_final_combat.png](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m5_final_combat.png) (MD5 `65a66a907b47a0d2608f241be8305736`) — toàn bộ sàn hangar, tường, trụ đèn, thùng hàng, máy tính, tháp pháo và cửa bọc thép đang mở hiển thị đầy đủ, sắc nét.

- **B2 – Bằng chứng âm thanh PCM khác 0 (peak + RMS) từ FMOD → `sceAudioOut`**: **FIXED**
  - **Cách sửa**: Bổ sung tính và log `rms` bên cạnh `peak` trong `fmod_audio_thread` (`src/reimpl/fmod_vita.c`, `24000 Hz` stereo S16LE, `grain=512`).
  - **Bằng chứng log**:
    - Chapter 1-1 ([analysis/verify/m5_final.log](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m5_final.log)): `[AUDIO] First non-silent FMOD PCM block #276! peak=139 rms=52 rc=0`, `[AUDIO] blocks=2000 nonzero=1135 peak=14719 rms=6616 rc=0`, `[AUDIO] blocks=2500 nonzero=1635 peak=9543 rms=5182 rc=0`.
    - Release boot ([analysis/verify/m5_release_boot.log](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m5_release_boot.log)): `[AUDIO] First non-silent FMOD PCM block #260! peak=121 rms=45 rc=0`, `[AUDIO] blocks=500 nonzero=241 peak=178 rms=80 rc=0`.

- **B3 – FPS & RAM sau tuning bộ nhớ trong Chapter 1 và trên build release**: **FIXED**
  - **Build release (`IMPL_TEST_HARNESS=OFF`, cài khớp byte-for-byte `build_vita/implosion_vita.self` → `IMPL00001/eboot.bin`)**:
    - Log [analysis/verify/m5_release_boot.log](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m5_release_boot.log) (0 `[REPLAY]`, instant `[GPG] SIGN_IN_REQUIRED=4`): `[PERF] swap=360 fps=60.4 shaders=8 progs=4 draws=735 sys_lpddr=77MB sys_cdram=48MB heap_used=98MB heap_free=23MB tex_ds=37(107952KB_saved) comp_tex=1(512KB)`.
  - **Chapter 1-1 (`L01S01.unity`, cùng pipeline render/bộ nhớ/âm thanh)**:
    - Log [analysis/verify/m5_final.log](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m5_final.log): `[PERF] swap=600..1440 fps=51.6–56.8 shaders=42 progs=21 draws=140838 sys_lpddr=77MB sys_cdram=48MB heap_used=162MB heap_free=11MB tex_ds=63(206512KB_saved) comp_tex=1(512KB)` (0 crash, 0 `invalid_access`, 0 OOM).

## M6 – Feedback máy thật (2026-11-25)
- **H1 – Thiếu icon/LiveArea**: **PENDING_HW_TEST** (đã tạo script `tools/make_livearea.py` sinh đầy đủ `sce_sys/icon0.png` 128×128, `pic0.png` 960×544, `livearea/contents/bg.png` 840×500, `startup.png` 280×158 dạng PNG 8-bit indexed colormap + `template.xml` vào `build_vita/sce_sys/` lúc build, đóng gói tự động vào `implosion_vita.vpk` với `TITLE`/`STITLE="Implosion"`; chờ xác nhận hiển thị bubble & LiveArea trên máy PS Vita thật)
- **H2 – Shader load lâu, màn đen không có tiến độ**: OPEN
- **H3 – Menu đen (video titlescreen.mp4 bị stub BlueDove; cutscene cũng mất)**: OPEN
- **H4 – FPS tụt mạnh trong gameplay trên máy thật**: OPEN
- **H5 – ×/○/□/△/SELECT/START đều mở menu**: **PENDING_HW_TEST** (đã sửa nguyên nhân gốc & kiểm chứng hồi quy trên Vita3K; chờ xác nhận trên máy PS Vita thật để đóng `FIXED`)
  - **Nguyên nhân gốc**:
    1. `src/jni/unity_jni.c`: `KeyCharacterMap.get(keyCode, metaState)` được ánh xạ tới `MID_retZeroInt`, nhưng bảng `methodsInt[]` lại gán `{ MID_retZeroInt, m_ret1_int }` (trả `1` thay vì `0`). Khi nhấn bất kỳ phím tay cầm nào (`×/○/□/△/SELECT/START`), `libunity.so` (`ProcessKeyEvent` @ `0x2f7654`) thấy `unicode=1 != 0` nên gọi `SetKeyState(KeyCode.None = 0, down=1)` (`0x4c3bd0`). Trong `globalgamemanagers`, các nút `SHIELD 1P Start` và `SHIELD 1P Back` có `altPositiveButton=""` (`KeyCode.None`), nên `Input.GetButtonDown("SHIELD 1P Start"/"Back")` trả `true` trên mọi nút → `UIPlayingPage.ProcessEvent` (`HasFlag(0x300)`) mở menu Pause.
    2. `src/reimpl/input_vita.c`: Cần analog phải gửi qua `AXIS_Z`/`AXIS_RZ` (Unity axes 13/14) thay vì `AXIS_RX`/`AXIS_RY` (Unity axes 2/3 khớp bảng `axis_std` `0xd38618` & `SHIELD 1P Right X/Y`).
    3. `src/jni/unity_jni.c`: `InputEvent.getDevice()` (0 tham số) xung đột `MID_getDevice` với `InputDevice.getDevice(int)` (1 tham số).
    4. `third_party/falso_jni/FalsoJNI.c`: `CallFloatMethod*`/`CallLongMethod*`/`CallVoidMethod*`/`CallNonvirtual*Method*` không gán `fjni_cur_this = obj`.
  - **Kiểm chứng hồi quy Vita3K** ([m6_h5_v3k_after_face_btns.png](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m6_h5_v3k_after_face_btns.png), [m6_h5_v3k_after_start.png](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m6_h5_v3k_after_start.png), [m6_h5_v3k.log](file:///Users/qn249_mac_mini/Projects/P_V/game_port/implosion_vita/analysis/verify/m6_h5_v3k.log)): Nhấn `□`, `×`, `○`, `△` trong Chapter 1-1 KHÔNG mở Pause (Warmech hành động bình thường); nhấn `START` mới mở menu Pause. Cập nhật bảng điều khiển trong `README.md`.
