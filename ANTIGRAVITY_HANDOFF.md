# Handoff cho Antigravity — Implosion → PS Vita

Lệnh chạy (trong thư mục implosion_vita):
```bash
agy --model gemini-4-neon-xhigh --effort xhigh --dangerously-skip-permissions -p "$(sed -n '/^--- PROMPT BẮT ĐẦU ---$/,/^--- PROMPT KẾT THÚC ---$/p' ANTIGRAVITY_HANDOFF.md)" >> analysis/agy_run.log 2>&1
```
Tiếp tục lượt sau: thêm `-c`.

--- PROMPT BẮT ĐẦU ---
Bạn phụ trách port Implosion: Never Lose Hope (Android Unity 2018.4.14f1 IL2CPP, file `../Implosion_never_lost_hope/implosion-never-lose-hope-v1.5.6.xapk`) sang PS Vita bằng so_loader + vitaGL + FalsoJNI, trong thư mục hiện tại `implosion_vita`. Đọc kỹ `PORT_PLAN.md` (hiện trạng, hướng kỹ thuật, bài học từ Chaos Legion/MMX8) trước khi làm. Nếu chưa có git repo: `git init`, nhánh `main`, commit PORT_PLAN.md + file này + .gitignore (loại trừ build*/, extracted/, *.apk, *.obb, *.so, *.dat của game).

THAM KHẢO (chỉ đọc, KHÔNG sửa): `../chaos_legion_vita` (nhánh decomp) và `../megaman_x8_vita` — CMake Vita, cách cài vào Vita3K, tooling tiến độ, BUGS.md. Mẫu so_loader Android→Vita công khai (GitHub: Rinnegatamante, v-atamanenko FalsoJNI, MetalSyntax) — clone vào `third_party/` nếu cần, ghi license.

THỨ TỰ: M0 là cổng khả thi — viết `analysis/M0_FEASIBILITY.md` với GO/NO-GO. NO-GO → DỪNG, ghi “Trạng thái tạm dừng” trong PROGRESS.md, báo cáo. GO → M1 → M5 theo PORT_PLAN, hết mốc commit + tag `mx-done`, sang mốc kế không hỏi.

QUY TẮC BẮT BUỘC (vi phạm = Claude review sẽ REOPEN):
1. Không viết lại/bịa logic game. Chỉ shim nền tảng (bionic, JNI, EGL/GLES, OpenSL, AAsset, input). Mọi hook vào hàm game/IL2CPP ghi vào `PATCHES.md`: tên method (Il2CppDumper), offset, lý do, hành vi gốc.
2. Stub JNI/Java trả về giá trị hợp lý và log lần gọi đầu; không trả giá trị tự chế làm thay đổi gameplay.
3. FIXED chỉ khi có ảnh/log Vita3K lưu `analysis/verify/` + build eboot cài đúng HEAD (Vita3K title `IMPL00001` tại `~/Library/Application Support/Vita3K/Vita3K/fs/ux0/app/IMPL00001/`, dữ liệu game `.../ux0/data/implosion/`). KHÔNG đụng CHLG00001/CHLG00002/MMX800001 hay dự án khác.
4. macOS không có `timeout`: bọc mọi lệnh chạy thử `perl -e 'alarm 120; exec @ARGV' ...`; chỉ kill tiến trình do chính bạn mở (theo PID), không pkill agy/Vita3K chung chung.
5. VITASDK=~/vitasdk. Build Vita phải xanh trước mỗi commit. Theo dõi RAM/FPS từ M2.
6. Commit nhỏ `impl(Mx): ...`, cập nhật PROGRESS.md. Không commit dữ liệu game gốc, build, file rác.
7. VITA3K CHẠY NỀN, KHÔNG ĐƯỢC ẢNH HƯỞNG MÁY NGƯỜI DÙNG: cấm `app.activate`/`osascript activate`, cấm gửi CGEvent/click chuột/phím thật, cấm `screencapture` toàn màn hình (được phép DUY NHẤT `screencapture -x -o -l <CGWindowID của cửa sổ Vita3K IMPL00001>` — chụp riêng cửa sổ, không activate, không chuột/phím; lấy WindowID qua CGWindowListCopyWindowInfo theo PID). Nếu `open -g -j` (ẩn) cho ảnh trắng thì dùng `open -g -n` (cửa sổ nằm sau các app khác, không lấy focus) — cửa sổ bị che vẫn chụp được bằng -l. Khởi động Vita3K ẩn, không lấy focus: `open -g -j -n -a /Applications/Vita3K.app --args ...` (lấy PID bằng pgrep theo IMPL00001, kill đúng PID khi xong). Input kiểm thử: đọc kịch bản `ux0:data/implosion/replay.txt` (frame, nút/touch) và tiêm vào shim sceCtrl/sceTouch bên trong eboot, chỉ bật ở build test. Ảnh kiểm chứng: dump framebuffer từ trong eboot (glReadPixels trước vglSwapBuffers → PPM ở `ux0:data/implosion/cap/`) rồi chuyển PNG vào `analysis/verify/`; mỗi ảnh phải khác nhau (kiểm md5) và không đơn sắc, kèm log `[PERF]`.

TRƯỚC KHI KẾT THÚC LƯỢT (hết ngữ cảnh/quota): commit mọi thứ, ghi mục “Trạng thái tạm dừng” trong PROGRESS.md (mốc, bước tiếp theo cụ thể, commit xanh cuối), in tóm tắt tiếng Việt.
--- PROMPT KẾT THÚC ---

## Từ 2026-11-27: Antigravity tự điều phối + tự review (Claude chỉ kiểm tra sức khoẻ khi người dùng hỏi)
Antigravity tự làm, tự review từng commit theo quy tắc ở trên (không bịa logic game; hook ghi PATCHES.md kèm lý do; shim/loader không dựa vào hành vi Vita3K; chỉ ghi app/IMPL00001 và data/implosion trên /Volumes/VITA; không commit OBB/dữ liệu game; FIXED chỉ khi có log/xác nhận máy thật). Việc đang mở: BUGS.md mục M8 (P5 mặc định LOW, P6 VRAM khi sang màn tiếp theo Ch1 — kiểm tra rò rỉ khi đổi cảnh), sau đó các yêu cầu người dùng ghi vào BUGS.md. Khi cần người dùng thử máy thật: cập nhật analysis/hw_test_queue.md và in tóm tắt tiếng Việt cuối lượt.
