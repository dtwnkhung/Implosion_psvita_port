#ifndef IMPL_VIDEO_WATCH_H
#define IMPL_VIDEO_WATCH_H
#include <stdint.h>

// Times from the process clock are in us. Media timestamps are in ms.
typedef struct {
    uint64_t progress_us, inactive_us, pts;
    int have_pts, retried, waiting;
} VideoWatch;

typedef enum { VW_RUN, VW_WAIT, VW_FINISH, VW_RETRY, VW_FAIL } VideoDecision;

static inline void video_watch_reset(VideoWatch *w, uint64_t now) {
    *w = (VideoWatch){ .progress_us = now };
}

static inline VideoDecision video_watch_poll(VideoWatch *w, uint64_t now,
        int frame, uint64_t pts, int active, int loop, uint32_t duration) {
    if (frame && (!w->have_pts || pts != w->pts)) {
        w->pts = pts;
        w->have_pts = 1;
        w->progress_us = now;
        w->inactive_us = 0;
        w->waiting = 0;
        return VW_RUN;
    }
    if (active) w->inactive_us = 0;
    else if (!w->inactive_us) w->inactive_us = now;
    uint64_t gap = now - w->progress_us;
    if (!loop && !active && w->have_pts && duration &&
        w->pts + 250 >= duration && w->pts <= (uint64_t)duration + 250 &&
        now - w->inactive_us >= 250000)
        return VW_FINISH;
    if (gap >= 2000000) {
        if (w->retried) return VW_FAIL;
        w->retried = 1;
        w->progress_us = now;
        w->inactive_us = 0;
        return VW_RETRY;
    }
    if (!active || gap >= 250000) w->waiting = 1;
    return w->waiting ? VW_WAIT : VW_RUN;
}
// Return zero on success or exhaustion. The playback watchdog remains bounded.
static inline uint64_t video_start_retry(uint64_t now, unsigned attempt, int rc) {
    if (rc >= 0 || !attempt || attempt >= 4) return 0;
    return now + (100000ULL << (attempt - 1));
}
#endif
