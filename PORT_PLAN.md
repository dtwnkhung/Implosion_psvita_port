# Implosion: Never Lose Hope (Android v1.5.6, Rayark) → PS Vita — Kế hoạch port

## 1. Hiện trạng nguồn (đã khảo sát)
- `../Implosion_never_lost_hope/implosion-never-lose-hope-v1.5.6.xapk` (1.9 GB): `com.rayark.implosion.apk` (47 MB) + OBB `main.200463000.com.rayark.implosion.obb` (2.04 GB, Unity asset bundles).
- Engine: **Unity 2018.4.14f1, IL2CPP**. Có **armeabi-v7a** (dùng được cho Vita): `libunity.so` 13.9 MB, `libil2cpp.so` 28.2 MB, `libmain.so`, `global-metadata.dat` 7.6 MB.
- Lib phụ: `libAppGuard.so`, `libappsec_hg.so` (anti-tamper/packer — **rủi ro lớn**: libil2cpp/metadata có thể bị mã hoá), Firebase (Analytics/Messaging/App), `libBlueDoveMediaRender.so` (video), `classes.dex` 4.6 MB (Java: UnityPlayerActivity, billing, Google Play Games).
- Khác với Chaos Legion / MMX8 (PC exe → decompile thuần C/C++), đây là **Android .so → so_loader** giống các port Android trên psvita-game-port (Asphalt, Badland 2, Baba Is You, Backstab HD...: so_loader + vitaGL + FalsoJNI). Chưa có port Unity IL2CPP nào phổ biến dạng này → coi là dự án nghiên cứu có cổng khả thi.

## 2. Hướng kỹ thuật
Nạp `libunity.so` + `libil2cpp.so` (armv7, soft/hard-float kiểm tra) bằng **so_loader** (tham khảo mẫu của Rinnegatamante/v-atamanenko: `so_util`, `relocate`, `resolve_imports` với bảng `default_dynlib`), **vitaGL** cho GLES2/3 (ép Unity dùng GLES2 qua boot.config / trả về `GL_VERSION` "OpenGL ES 2.0"), **FalsoJNI** giả lập Java (UnityPlayer, Activity, Context, AssetManager, SharedPreferences, Display metrics, locale), pthread/bionic shim (newlib + pthread Vita), `AAssetManager` shim đọc trực tiếp từ apk/obb đã giải nén vào `ux0:data/implosion/`.
Không viết lại logic game; mọi thay đổi chỉ ở lớp shim/hook. Hook vào hàm C# (IL2CPP) chỉ khi bắt buộc (vd tắt Firebase/billing/AppGuard), phải ghi rõ tên method từ Il2CppDumper + địa chỉ.

## 3. Bài học rút ra (Chaos Legion, MMX8, port Android)
1. **Không bịa logic**: Chaos Legion từng có 222 state-function bị thay bằng handler tự chế → lỗi “fix mãi không hết”. Ở đây: cấm viết lại gameplay; mọi patch phải có địa chỉ/symbol gốc + lý do trong `PATCHES.md`.
2. **FIXED cần bằng chứng**: ảnh/log Vita3K (và máy thật nếu có) lưu `analysis/verify/`, không dựa vào test host.
3. **Bộ nhớ**: Vita 512 MB (+128 MB CDRAM khi dùng vitaGL). OBB 2 GB không thể nạp RAM → bắt buộc đọc stream từ file; cân nhắc `SceShaccCg` runtime shader compile tốn RAM; dùng `_newlib_heap_size_user`, eboot extended mem (mở 1 GB qua `sceKernelGetFreeMemorySize` kiểm tra); đo bộ nhớ từ M2.
4. **Shader**: Unity GLES2 shader GLSL → vitaGL cần `vglInitExtended` + `SceShaccCg` (libshacccg.suprx bắt buộc trên máy) hoặc cache shader đã dịch ở `ux0:data/implosion/shader_cache`. Ghi rõ yêu cầu `ur0:data/libshacccg.suprx` trong README.
5. **Quota/treo**: macOS không có `timeout` → `perl -e 'alarm 60; exec @ARGV' ...`; dọn Vita3K sau mỗi lần chạy; Vita3K title ID **IMPL00001** — không đụng CHLG0000x, MMX800001 hay dự án khác; không pkill agy/Vita3K chung chung.
6. Commit nhỏ, cập nhật `PROGRESS.md` + mục “Trạng thái tạm dừng” trước khi hết lượt.
7. Kiểm tra eboot cài vào Vita3K khớp HEAD trước khi báo kết quả (lỗi cũ của Chaos Legion).

## 4. Các mốc
- **M0 – Khả thi (CỔNG DỪNG)**: giải nén xapk vào `../Implosion_never_lost_hope/extracted/` (không commit). Kiểm tra libil2cpp.so/global-metadata.dat có bị AppGuard mã hoá không (magic `0xFAB11BAF`, section ELF hợp lệ, chạy Il2CppDumper). Liệt kê import của libunity/libil2cpp/libmain (readelf) → bảng symbol cần shim; kiểm tra ABI float (softfp vs hard). Kiểm tra OBB là zip (stored?) chứa `assets/bin/Data/*`. Ước lượng RAM. Kết quả → `analysis/M0_FEASIBILITY.md` với kết luận GO/NO-GO. **Nếu NO-GO (metadata/so bị mã hoá không gỡ được, hoặc JNI/AppGuard chặn cứng) thì DỪNG và báo cáo.**
- **M1 – Loader khởi chạy**: CMake VitaSDK, so_loader nạp libunity+libil2cpp+libmain, resolve import, FalsoJNI tối thiểu, gọi `JNI_OnLoad` và chuỗi khởi tạo UnityPlayer (nativeInit/nativeRender…). Stub Firebase/AppGuard/billing/Play Games. Mục tiêu: log Unity “Initialize engine version 2018.4.14f1” trong Vita3K.
- **M2 – Render**: vitaGL, EGL shim, màn hình 960×544, splash Rayark hiện. Overlay FPS/RAM.
- **M3 – Dữ liệu & âm thanh**: AAssetManager/OBB stream, FMOD/OpenSL ES (Unity 2018 dùng FMOD → OpenSLES shim → sceAudio), video (BlueDove/Unity VideoPlayer) — chấp nhận skip nếu quá nặng, ghi lại.
- **M4 – Input**: map touch + phím/analog Vita sang input game (game twin-stick → hai analog; hook Input C# nếu cần, ghi PATCHES.md). Save game vào `ux0:data/implosion/`.
- **M5 – Ổn định & hiệu năng**: chơi hết chương 1 trên Vita3K, tối ưu (giảm res render, shader cache), đóng gói VPK + README hướng dẫn copy OBB.

Hết mốc: commit `impl(Mx): finalize`, tag `mx-done`, sang mốc tiếp không hỏi (trừ cổng M0).

## 5. Tham khảo port Android→Vita thực tế (9mm-vita, asphalt8-vita)
Cả hai là game native Gameloft (một .so), không phải Unity — chỉ tái dùng phần loader/JNI/GL.
- **Loader**: so_util (`so_load`, `so_relocate`, `so_resolve(mod, default_dynlib, sizeof, 0)`), bảng `default_dynlib` `{ "sym", (uintptr_t)&sym }`; symbol thiếu log lỗi, trả NULL. `dlopen` trả NULL có chủ đích, `mprotect` stub 0. Ở Implosion cần tự cài `dlopen/dlsym` giữa libmain→libunity→libil2cpp (Unity nạp libil2cpp bằng dlopen) → trả handle so_util thật.
- **Khoá đúng phiên bản**: kiểm tra kích thước/hash .so trước khi nạp (9mm: 11524815 byte; Asphalt8: hash APK/OBB), patch byte có kiểm preimage, sai → dừng. Áp dụng: v1.5.6, hash libunity/libil2cpp ghi trong `PATCHES.md`.
- **JNI**: FalsoJNI; `JNI_OnLoad(&jvm)`, `java_init()` tạo jstring `Build.*`; lấy entry `Java_com_unity3d_player_UnityPlayer_native*` qua `so_symbol`; vòng lặp chính: poll input → nativeRender → `vglSwapBuffers` trên main thread.
- **ABI/Build**: VitaSDK softfp (`-mfloat-abi=softfp -O3 -ffast-math`), vitaGL `SOFTFP_ABI=1 NO_DEBUG=1`, `git clone --recursive`.
- **Bộ nhớ/luồng**: `_newlib_heap_size_user` ≈256 MB (Implosion có thể cần nhiều hơn → đo), `sceUserMainThreadStackSize` 4 MB+ (Unity đệ quy sâu), `sceLibcHeapSize` 4 MB. Pthread: tra object bằng hash có giới hạn, giải phóng sync object khi guest free.
- **Shader**: libshacccg tại `ur0:data/libshacccg.suprx` (hoặc `ur0:data/external/`), cache shader ghi temp rồi rename; xoá shader chờ GPU xong.
- **Render**: có thể render nội bộ 85% (816×462) để đạt ~60 FPS; vitaGL speedhack "safer draw".
- **File/OBB**: AAsset tự cài (`reimpl/asset_manager.cpp`); OBB giữ nguyên dạng zip (Asphalt8: cache central-directory rồi giải phóng) — không giải nén 2 GB nếu không cần; remap đường dẫn Android → `ux0:data/implosion/`.
- **Audio**: OpenSLES shim → sceAudio, khớp sample rate nguồn; truy vấn trạng thái không được block.
- **Input**: analog → joystick ảo/touch giả hoặc Android gamepad events; nút → điểm touch HUD.
- **Plugin người dùng**: `kubridge.skprx` (bắt buộc), `fd_fix.skprx` (bỏ nếu dùng rePatch).
- **Lỗi đã biết của họ**: null-pointer khi streaming mà Android chịu được → cần map trang 0 hoặc patch có ghi chép.

## 6. Công cụ RE: REA (https://github.com/morluto/rea, MIT)
Cài: `npm install --global rea-agents` (Node 22.23.4+/24.22.1+), hoặc `npx rea-agents setup` để đăng ký MCP.
- `rea inspect-il2cpp-metadata <abs>/global-metadata.dat --json` → tên type/method + địa chỉ code (dùng ở M0 kiểm tra metadata có bị mã hoá không; REA KHÔNG giải mã metadata).
- `rea inspect-artifact` / `extract-artifact` cho UnityFS AssetBundle trong OBB (kiểm định dạng, shader GLES trong bundle).
- `rea analyze <abs>/libil2cpp.so --provider ghidra --json --evidence_output analysis/rea/...` → pseudocode hàm cần hook (dùng Ghidra cục bộ đã có). Lưu evidence vào `analysis/rea/` làm bằng chứng cho mỗi mục trong PATCHES.md.
- Dùng song song Il2CppDumper; đối chiếu chéo khi lệch.

## 7. M6 – Hoàn thiện trên máy PS Vita thật (feedback người dùng 2026-11-25, sau 5 phút chơi máy thật)
Nguyên tắc M6: **chỉ máy thật mới là bằng chứng**. Vita3K chỉ dùng để kiểm hồi quy nhanh. Mỗi lô sửa: build release → khi thẻ nhớ Vita mount ở `/Volumes/VITA` (USB VitaShell) thì chép `build_vita/implosion_vita.self` → `/Volumes/VITA/app/IMPL00001/eboot.bin` (và `sce_sys/` nếu đổi LiveArea), ghi vào `analysis/hw_test_queue.md` cần người dùng thử gì, rồi DỪNG chờ. Khi người dùng cắm lại USB: chép `ux0:data/implosion/boot.log` + `ux0:data/psp2core-*.psp2dmp` về `analysis/hw_run_N/`, phân tích (vita-parse-core với ELF `build_vita/implosion_vita`). Chỉ được ghi vào `app/IMPL00001/` và `data/implosion/` trên thẻ; không xoá/sửa gì khác; không ghi khi không mount.

### H1 – Icon/LiveArea (dễ)
`sce_sys/icon0.png` 128×128, `sce_sys/pic0.png` 960×544, `sce_sys/livearea/contents/bg.png` 840×500, `startup.png` 280×158, `template.xml` chuẩn. Lấy từ `res/mipmap-xxxhdpi-v4/app_icon.png` + `res/drawable*/app_logo.png` trong APK (KHÔNG commit ảnh gốc của game nếu không cần — sinh bằng script `tools/make_livearea.py` từ APK tại thời điểm build, xuất vào `build_vita/`). PNG phải 8-bit indexed (pngquant) nếu không bubble lỗi. param.sfo: TITLE "Implosion", STITLE ngắn.

### H2 – Shader loading lâu + màn đen (vừa)
- Đo trên máy thật: số shader compile lần đầu, ms mỗi lần (log `[SHADER]`), tổng thời gian tới frame menu đầu.
- Màn chờ: trước khi gọi Unity init, loader vẽ splash (logo từ APK) + dòng trạng thái ("Đang chuẩn bị shader N/M…") bằng vitaGL; trong lúc Unity compile shader (hook ở lớp shim `glCompileShader`/`glLinkProgram`), cứ mỗi ~250 ms vẽ lại overlay tiến độ lên backbuffer hiện tại và `vglSwapBuffers` — chỉ trên render thread, không đổi state GL của Unity (lưu/khôi phục).
- Rút ngắn: (a) shader cache `ux0:data/implosion/shader_cache/` phải được dùng đúng ở lần 2 (xác minh hit-rate); (b) cân nhắc phát hành kèm cache đã sinh trên máy thật (copy từ thẻ người dùng sau khi chơi), ghi rõ trong README; (c) gom/giảm biến thể shader nếu có thể ở lớp shim.

### H3 – Menu đen (vừa–khó)
Nguyên nhân: nền menu là video `assets/movie/titlescreen.mp4` (OBB) phát qua plugin EasyMovieTexture/`libBlueDoveMediaRender.so`, hiện bị stub. Cùng lỗi làm mất mọi cutscene (`assets/movie/<lang>/*.mp4`, credits, trailer).
- Ưu tiên: hiện thực plugin video bằng **sceAvPlayer** (giải mã H.264 phần cứng) → cập nhật GL texture mà plugin trả về cho Unity (đọc kỹ API JNI/native của EasyMovieTexture mà game gọi; ghi PATCHES.md nếu cần hook). Kiểm profile/độ phân giải mp4 (ffprobe); nếu vượt khả năng AvPlayer thì chuyển mã bản Vita (≤960×544, H.264 baseline/main) lưu ở `ux0:data/implosion/movie_vita/` + redirect đường dẫn ở lớp I/O, script chuyển mã trong `tools/`.
- Phương án dự phòng (người dùng chấp nhận): ảnh nền tĩnh trích từ frame của titlescreen.mp4, tối ưu 960×544.

### H4 – Hiệu năng không ổn định trên máy thật (khó)
- Bật `[PERF]` trong build release (mỗi 2 s: fps, ms CPU main/render, draws, shader compile trong khung, RAM/CDRAM, GC) ghi boot.log; thêm overlay FPS bật/tắt bằng tổ hợp L+R+SELECT.
- Profiling trên máy thật để biết nút thắt: compile shader trong gameplay (stutter), GC/IL2CPP, draw call, fill-rate, texture upload.
- Hướng tối ưu (đo trước/sau, máy thật): render nội bộ ~85% (816×462) + upscale; vitaGL speedhack an toàn; giảm Unity QualitySettings qua cơ chế có sẵn của game (không bịa logic); clocks 444/222/222/166 đã đặt; tránh glReadPixels/finish thừa; giảm texture lớn.
- Mục tiêu: gameplay ≥30 FPS ổn định (ưu tiên khóa 30 nếu 60 không ổn), không tụt dưới 25.

### H5 – Mapping nút sai: ×/○/□/△/SELECT/START đều mở menu (vừa)
- Tìm nguyên nhân gốc: kiểm tra các getter KeyEvent Unity gọi (getKeyCode, getSource, getDeviceId, getScanCode, getMetaState, getRepeatCount, getUnicodeChar, InputDevice.getDevice/getSources/getName...) — có thể Unity nhận mọi phím thành cùng một mã (ví dụ BACK/MENU) do `fjni_cur_this` sai hoặc thiếu getter. Log từng KeyEvent trên máy thật.
- Xác định sơ đồ nút gốc của game cho tay cầm Android (đọc từ metadata IL2CPP / input settings của game) và map Vita theo đúng: × xác nhận/tấn công, ○ quay lại/né, START menu, v.v. Ghi bảng map vào README.

Thứ tự đề xuất: H5 → H1 → H3 → H2 → H4. Mỗi mục: commit riêng, cập nhật BUGS.md (FIXED chỉ khi người dùng xác nhận trên máy thật hoặc log máy thật chứng minh).

## 8. M7 – Tốc độ load, UI loading, ổn định FPS (feedback máy thật hw_run_2, 2026-11-26)
Người dùng: mượt hơn M5; overlay shader OK; nhưng sau logo Rayark là màn đen rất lâu (lâu hơn dịch shader), load vào màn chơi cũng đen không có tín hiệu; boss Chapter 1 FPS sụt liên tục, không chơi tiếp được.
Log máy thật: `analysis/hw_run_2/boot.log` (12.9k dòng, 153 dòng [PERF]). Phân tích của Claude:

**L1 – OBB sai định dạng (nguyên nhân chính load lâu):** OBB từ bản xapk mirror bị nén lại: 7.851/8.034 entry là **Deflate** (Unity yêu cầu Stored), 4 entry hỏng CRC (`sharedassets9.assets.split9`, 3 mp4). Log có 375 lỗi `Unknown compression method`, riêng `assets/bin/Data/09a40dbe1770a1e4dba5557c3cdec70c` thất bại 241 lần (Unity thử lại), mỗi lỗi in kèm stack. CPU Vita giải nén Deflate rất chậm.
→ Viết `tools/repack_obb.py`: đọc OBB gốc, ghi OBB mới **mọi entry Stored**, giữ nguyên tên/thứ tự, căn lề dữ liệu 4 KB nếu có lợi cho đọc, báo cáo entry hỏng CRC (không bịa nội dung). Kết quả ~2,9 GB ra `../Implosion_never_lost_hope/vita_obb/` (KHÔNG commit). Kiểm lại bằng `unzip -lv` (0 Defl) và chạy Vita3K: 0 lỗi `Unknown compression method`. Ghi README: entry hỏng chỉ sửa được bằng OBB sạch từ Google Play.

**L2 – Log quá nhiều trên đường nóng:** 8.411 dòng `[JNI] IsInstanceOf` (mỗi input event 2 dòng), log mỗi input event, 307 `GL_INVALID_ENUM` từ Unity (lỗi GL thật: tìm lệnh GL nào trả INVALID_ENUM trong shim và sửa), lỗi Unity kèm stack trace. Ghi file trên thẻ nhớ đồng bộ từng dòng là rất chậm trên máy thật.
→ Build release: tắt log đường nóng (JNI IsInstanceOf/GetMethodID cache hit, input, nativeRender), rate-limit lỗi lặp (in 3 lần đầu + đếm), log ghi qua bộ đệm RAM và flush định kỳ/khi thoát, giữ [PERF].

**L3 – Đứng hình đúng bội số 1 giây khi đánh boss:** cuối log FPS 1–2, `max=1000/2000/3000ms` gần như đúng bội số giây, không có dòng log nào khác xen giữa → gần chắc là **chờ có timeout 1 s** (pthread_cond_timedwait / sem_timedwait / futex / sceKernelWaitSema / chờ fence GPU hoặc audio/video) bị lỡ tín hiệu, không phải GPU quá tải (draws/frame ~150 như lúc bình thường). → Đo: trong shim bionic ghi lại mọi lần chờ trả về TIMEOUT ≥ 500 ms kèm LR caller (rate-limit), tìm thread/đối tượng; kiểm tra đồng hồ dùng cho timedwait (từng có lệch 2,64 h ở M1), wake-up bị mất ở cond_signal/broadcast, priority/affinity thread (Vita 3 lõi user), và luồng video/audio. Sửa nguyên nhân gốc, không “vá” bằng rút timeout.

**L4 – FPS gameplay thường ~20 (avg 45 ms/khung, ~150 draw):** sau L2/L3 đo lại; tối ưu theo đo: CPU main thread (IL2CPP/GC), số draw, fill-rate (render nội bộ ~85% có tuỳ chọn trong config.ini), cache rebase EBO. Mục tiêu ≥30 FPS ổn định, boss không dưới 25.

**L5 – UI loading:** màn đen sau logo Rayark và khi vào màn chơi. Hiện overlay “Đang tải…” + vòng xoay/thanh tiến trình bằng vita_overlay (như overlay shader) khi phát hiện đang tải: ví dụ không có draw call game > N khung, hoặc đang đọc OBB/asset nhiều, hoặc nativeRender trả frame trống; tắt khi frame game có nội dung. Không chặn/đổi luồng load của game.

Thứ tự: L1 → L2 → L3 → L5 → L4. Mỗi mục commit riêng, đánh dấu PENDING_HW_TEST, gom bước thử vào `analysis/hw_test_queue.md` (gồm chép OBB mới ~2,9 GB thay OBB cũ trên thẻ — thẻ còn ~4,8 GB trống).

## 9. M8 – Load vào màn chơi nhanh hơn + chỉ báo loading (feedback hw_run_4, 2026-11-26)
Người dùng: sau khi chọn CAMPAIGN, load vào game rất lâu, màn hình chỉ có hình nền "Implosion never lose hope", không có icon/animation loading.
Quan sát của Claude:
- Overlay L5 hiện chỉ bật khi frame trống (≤1 draw ≥18 khung) hoặc OBB đọc ≥256 KB/khung, và tắt ngay khi draws>6 hoặc video đang phát. Màn nền title (video `titlescreen` / ảnh nền ~6–8 draw) nên overlay bị tắt suốt lúc load. Khi Unity load đồng bộ trên main thread thì không có swap → overlay không thể vẽ.
- Vita3K: chạm CAMPAIGN → vào Ch1 mất ~14 s (swap 896→909, khung bị chặn); trên máy thật chậm hơn nhiều (I/O thẻ nhớ + CPU 444 MHz).
- Mỗi texture lớn bị giảm 1/2 bằng CPU khi upload (`[MEM-TEX] TexStorage2D downscaled`, ~60 texture, ~200 MB) — tốn CPU lúc load; nhiều texture có đủ mip (lvls=11).
- hw_run_3 log dừng ở `SocialManager: Timer = 0.017` không thấy `Login Callback` (Vita3K có callback sau ~10 s) — cần kiểm tra trên máy thật callback offline GPG có tới không và có làm game chờ không.

Việc:
- **P1 – Đo trước:** thêm `[LOADPROF]` mỗi 1 s khi đang load (từ lúc mất frame game đến khi gameplay có draw ổn định): bytes + số lần + ms của sceIoRead trên OBB (kích thước đọc trung bình), số/ms texture upload (riêng phần downscale CPU), shader compile, thời gian main thread bị chặn giữa 2 swap. Lấy log máy thật `hw_run_4` (người dùng cắm USB) và xác định nút thắt bằng số.
- **P2 – Tăng tốc (theo số đo):** OBB read-ahead/cache khối lớn căn 64–256 KB thay vì nhiều đọc nhỏ; texture có mip → bỏ mip 0 dùng sẵn mip 1 (không resample); texture không mip → downscale nhanh (box 2×2 NEON) hoặc bỏ downscale nếu bộ nhớ cho phép; không đọc lại dữ liệu trùng. Đo lại thời gian CAMPAIGN→gameplay trên máy thật, mục tiêu giảm ≥50%.
- **P3 – Chỉ báo loading thật sự:** overlay (icon Implosion + vòng xoay/thanh tiến trình + chữ "LOADING…") phải hiện suốt quá trình chuyển cảnh kể cả khi nền title vẫn được vẽ: kích hoạt theo hoạt động load (OBB đọc/texture upload/main thread bị chặn) thay vì chỉ theo số draw; khi main thread bị chặn lâu (>150 ms kể từ lần present cuối) và đang ở GL thread trong hook upload/đọc, vẽ overlay + present một frame (lưu/khôi phục state GL như overlay shader). Không chặn/đổi logic load của game. Ẩn khi gameplay có frame ổn định.
- **P4 – GPG offline callback trên máy thật:** xác minh `Login Callback/Login Failed` tới trên máy thật; nếu không thì sửa shim (không đổi logic game).
Mỗi mục commit riêng, PENDING_HW_TEST, gom bước thử vào hw_test_queue.md. Chỉ ghi vào app/IMPL00001 và data/implosion trên /Volumes/VITA.
- **P5 – Giảm hiệu ứng bằng cơ chế chất lượng có sẵn của game:** metadata IL2CPP có hệ thống chất lượng riêng của game: `SwitchQuality`, `CurrentQuality`, `GetQualityLevel`, `DeactivateWithQualityLevel` (tắt object/hiệu ứng theo mức chất lượng), `_InitializeLayoutWithQualityToggle` / `_InitializeLayoutWithoutQualityToggle` (menu Options có/không có nút chọn chất lượng tùy thiết bị), `EnterShadowMode`, `GetOptimizedParticle`. Việc: (1) dùng Il2CppDumper/REA tìm cách game chọn mức chất lượng mặc định và khi nào hiện nút chọn (dựa trên RAM/GPU/model thiết bị qua SystemInfo/JNI?); (2) cho Vita đi đúng nhánh "máy yếu" của chính game bằng cách trả thông tin thiết bị phù hợp ở lớp shim (SystemInfo/JNI/GL renderer), hoặc hiện nút chọn để người chơi tự hạ; (3) đo FPS trước/sau (máy thật) ở Ch1 và boss. KHÔNG tự xoá hiệu ứng bằng hook; nếu bắt buộc hook một method thì ghi PATCHES.md và hỏi Claude trước.
