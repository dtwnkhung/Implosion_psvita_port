
## REOPENED (Claude review 2026-11-25, commit c25fbda / tag m5-done)
- **B1 – Dải đen ngang giữa màn hình trong gameplay**: `analysis/verify/m5_final_combat.png` có một băng đen ngang ~y 35%–57% chiều cao, cắt ngang sàn/hangar (nhân vật vẫn vẽ đè lên). Có thể do lỗi depth/clear một phần FBO, scissor, hoặc RenderTexture tile sau fix 1× scale. M5 chưa đạt cho tới khi có ảnh combat không có băng đen.
- **B2 – Chưa có bằng chứng âm thanh**: cần log PCM khác 0 (peak/RMS) từ FMOD → sceAudioOut.
- **B3 – FPS sau tuning bộ nhớ**: cần dòng `[PERF]` fps/RAM trong Chapter 1 trên build release.
