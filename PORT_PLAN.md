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
