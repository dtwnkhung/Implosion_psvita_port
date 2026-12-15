#include <assert.h>
#include "../src/reimpl/video_watch.h"
int main(void) {
    assert(video_start_retry(1, 1, 0) == 0);
    assert(video_start_retry(1, 1, (int)0x806a0002u) == 100001);
    assert(video_start_retry(100001, 2, -1) == 300001);
    assert(video_start_retry(300001, 3, -1) == 700001);
    assert(video_start_retry(700001, 4, -1) == 0);
    VideoWatch w;
    for (int loop=0; loop<=1; ++loop) {
        video_watch_reset(&w, 1);
        assert(video_watch_poll(&w,100,1,1100,1,loop,274000)==VW_RUN);
        assert(video_watch_poll(&w,200,0,0,0,loop,274000)==VW_WAIT);
        assert(video_watch_poll(&w,900000,1,1133,1,loop,274000)==VW_RUN);
        assert(video_watch_poll(&w,2900000,1,1133,1,loop,274000)==VW_RETRY);
        assert(video_watch_poll(&w,4900000,0,0,0,loop,274000)==VW_FAIL);
    }
    video_watch_reset(&w, 1);
    video_watch_poll(&w,100,1,51990,1,1,52000);
    assert(video_watch_poll(&w,200,0,0,0,1,52000)==VW_WAIT);
    assert(video_watch_poll(&w,300000,0,0,0,1,52000)==VW_WAIT);
    assert(video_watch_poll(&w,310000,1,0,1,1,52000)==VW_RUN);
    assert(video_watch_poll(&w,650000,1,0,1,1,52000)==VW_WAIT);
    video_watch_reset(&w, 9000000);
    assert(video_watch_poll(&w,9001000,0,0,1,0,0)==VW_RUN);
    video_watch_poll(&w,9010000,1,273977,1,0,274000);
    assert(video_watch_poll(&w,9020000,0,0,0,0,274000)==VW_WAIT);
    assert(video_watch_poll(&w,9320000,0,0,0,0,0)==VW_WAIT);
    assert(video_watch_poll(&w,9320000,0,0,0,0,274000)==VW_FINISH);
    video_watch_reset(&w, 10000000);
    assert(video_watch_poll(&w,12000000,0,0,0,0,0)==VW_RETRY);
    assert(video_watch_poll(&w,14000000,0,0,1,0,0)==VW_FAIL);

    // 60 Hz polling, 30 fps media. Inject a brief inactive miss every second.
    for (int menu=0; menu<=1; ++menu) {
        video_watch_reset(&w, 1);
        unsigned count = menu ? 3600 : 8220;
        for (unsigned i=0; i<count; ++i) {
            uint64_t now = 1 + i*1000000ULL/30;
            unsigned pts = (menu ? i%1562 : i)*1000/30;
            unsigned duration = menu ? 52067 : 274000;
            assert(video_watch_poll(&w, now, 1, pts, 1, menu, duration)==VW_RUN);
            VideoDecision idle = video_watch_poll(&w, now+16666, 0, 0, i%30!=4, menu, duration);
            assert(idle==VW_RUN || idle==VW_WAIT);
        }
        if (!menu) {
            assert(video_watch_poll(&w,274000000,0,0,0,0,274000)==VW_WAIT);
            assert(video_watch_poll(&w,274250000,0,0,0,0,274000)==VW_FINISH);
        }
    }
}
