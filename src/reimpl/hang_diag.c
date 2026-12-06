#include "reimpl/hang_diag.h"
#include "reimpl/logger.h"
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/io/fcntl.h>
#include <string.h>

#define SLOTS 128
static volatile int slots[SLOTS];
static volatile unsigned swaps, gl_op, gl_a, gl_b, io_a, io_b, io_tid;
void vgl_diagnostics_totals(unsigned *gc, unsigned *fail);
static volatile unsigned pool[8];
static int log_seconds, dump_seconds;
static SceUID hang_fd = -1;
static char hang_buf[512];

void diag_register_thread(void) {
    int tid = sceKernelGetThreadId();
    for (int i=0; i<SLOTS; ++i) if (__atomic_load_n(&slots[i], __ATOMIC_ACQUIRE)==tid) return;
    for (int i=0; i<SLOTS; ++i) { int empty=0; if (__atomic_compare_exchange_n(&slots[i], &empty, tid, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) return; }
}
void diag_unregister_thread(void) {
    int tid = sceKernelGetThreadId();
    for (int i=0; i<SLOTS; ++i) { int expected=tid; __atomic_compare_exchange_n(&slots[i], &expected, 0, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED); }
}
void diag_op(unsigned op, unsigned a, unsigned b) {
    if (op == 9) {
        __atomic_store_n(&io_a,a,__ATOMIC_RELAXED); __atomic_store_n(&io_b,b,__ATOMIC_RELAXED);
        __atomic_store_n(&io_tid,(unsigned)sceKernelGetThreadId(),__ATOMIC_RELAXED);
    } else {
        __atomic_store_n(&gl_a,a,__ATOMIC_RELAXED); __atomic_store_n(&gl_b,b,__ATOMIC_RELAXED);
        __atomic_store_n(&gl_op,op,__ATOMIC_RELAXED);
    }
}
void diag_swap_complete(void) { __atomic_add_fetch(&swaps,1,__ATOMIC_RELEASE); }
void diag_snapshot(unsigned ram,unsigned vram,unsigned phy,unsigned lp,unsigned cd,unsigned sysphy,unsigned hu,unsigned hf) {
    unsigned values[8]={ram,vram,phy,lp,cd,sysphy,hu,hf};
    for(int i=0;i<8;i++) __atomic_store_n(&pool[i],values[i],__ATOMIC_RELAXED);
}
void diag_threads_window(void) {
    static int prev_uid[SLOTS]; static uint64_t prev_clock[SLOTS];
    struct sample { int uid; uint64_t delta; SceKernelThreadInfo info; } best[5] = {0};
    for(int i=0;i<SLOTS;i++) {
        int uid=__atomic_load_n(&slots[i],__ATOMIC_ACQUIRE); SceKernelThreadInfo info={0}; info.size=sizeof(info);
        if(uid<=0 || sceKernelGetThreadInfo(uid,&info)<0 || uid!=__atomic_load_n(&slots[i],__ATOMIC_ACQUIRE)) { prev_uid[i]=0; continue; }
        uint64_t delta=prev_uid[i]==uid && info.runClocks>=prev_clock[i] ? info.runClocks-prev_clock[i] : 0;
        prev_uid[i]=uid; prev_clock[i]=info.runClocks;
        for(int j=0;j<5;j++) if(delta>best[j].delta) { for(int k=4;k>j;k--) best[k]=best[k-1]; best[j].uid=uid; best[j].delta=delta; best[j].info=info; break; }
    }
    for(int j=0;j<5 && best[j].uid;j++) LOGI("[THREADS] tid=0x%x name=%s affinity=0x%x runClocks_delta=%llu", best[j].uid,best[j].info.name,best[j].info.currentCpuAffinityMask,(unsigned long long)best[j].delta);
}
static void raw_line(int n) { if(hang_fd>=0 && n>0) sceIoWrite(hang_fd,hang_buf,n<(int)sizeof(hang_buf)?n:(int)sizeof(hang_buf)-1); }
static int watchdog(SceSize args, void *argp) {
    (void)args; (void)argp;
    unsigned last=0; uint64_t start=0, before=sceKernelGetProcessTimeWide(); int logged=0;
    uint64_t clocks[SLOTS]={0}; int uids[SLOTS]={0};
    for (;;) {
        sceKernelDelayThread(1000000);
        uint64_t now=sceKernelGetProcessTimeWide(); unsigned current=__atomic_load_n(&swaps,__ATOMIC_ACQUIRE);
        if(!current || current!=last || now<before || now-before>2500000ULL) { start=now; logged=0; last=current; }
        before=now;
        if(!current || !start) continue;
        uint64_t elapsed=now-start;
        if(!logged && ((log_seconds>0 && elapsed >= (uint64_t)log_seconds*1000000ULL) || (dump_seconds>0 && elapsed >= (uint64_t)dump_seconds*1000000ULL))) {
            logged=1;
            unsigned gc_total, fail_total; vgl_diagnostics_totals(&gc_total, &fail_total);
            raw_line(sceClibSnprintf(hang_buf,sizeof(hang_buf),"[HANG] swap=%u elapsed_s=%u gl_op=%u gl_a=%u gl_b=%u io_a=%u io_b=%u io_tid=0x%x forced_gc_total=%u alloc_fail_total=%u ram_kb=%u vram_kb=%u phy_kb=%u lp_kb=%u cd_kb=%u sysphy_kb=%u heap_used_mb=%u heap_free_mb=%u\n",current,(unsigned)(elapsed/1000000),__atomic_load_n(&gl_op,__ATOMIC_RELAXED),__atomic_load_n(&gl_a,__ATOMIC_RELAXED),__atomic_load_n(&gl_b,__ATOMIC_RELAXED),__atomic_load_n(&io_a,__ATOMIC_RELAXED),__atomic_load_n(&io_b,__ATOMIC_RELAXED),__atomic_load_n(&io_tid,__ATOMIC_RELAXED),gc_total,fail_total,pool[0],pool[1],pool[2],pool[3],pool[4],pool[5],pool[6],pool[7]));
            for(int i=0;i<SLOTS;i++) { int uid=__atomic_load_n(&slots[i],__ATOMIC_ACQUIRE); SceKernelThreadInfo t={0}; t.size=sizeof(t); if(uid<=0 || sceKernelGetThreadInfo(uid,&t)<0 || uid!=__atomic_load_n(&slots[i],__ATOMIC_ACQUIRE)) continue;
                uint64_t delta=(uids[i]==uid && t.runClocks>=clocks[i])?t.runClocks-clocks[i]:0; uids[i]=uid; clocks[i]=t.runClocks;
                raw_line(sceClibSnprintf(hang_buf,sizeof(hang_buf),"[HANG] tid=0x%x name=%s status=0x%x wait=%u waitid=0x%x affinity=0x%x runClocks_delta=%llu\n",uid,t.name,t.status,t.waitType,t.waitId,t.currentCpuAffinityMask,(unsigned long long)delta)); }
            if(hang_fd>=0) sceIoSync("ux0:",0);
        }
        if(dump_seconds>0 && elapsed >= (uint64_t)dump_seconds*1000000ULL && current==__atomic_load_n(&swaps,__ATOMIC_ACQUIRE)) {
            if(hang_fd>=0) { raw_line(sceClibSnprintf(hang_buf,sizeof(hang_buf),"[HANG] forcing core\n")); sceIoSync("ux0:",0); sceIoClose(hang_fd); hang_fd=-1; }
            *(volatile int *)0=1;
        }
        for(int i=0;i<SLOTS;i++) {
            int uid=__atomic_load_n(&slots[i],__ATOMIC_ACQUIRE); SceKernelThreadInfo t={0}; t.size=sizeof(t);
            if(uid>0 && sceKernelGetThreadInfo(uid,&t)>=0 && uid==__atomic_load_n(&slots[i],__ATOMIC_ACQUIRE)) { uids[i]=uid; clocks[i]=t.runClocks; }
            else uids[i]=0;
        }
    }
    return 0;
}
void diag_start(int log_s,int dump_s) {
    log_seconds=log_s; dump_seconds=dump_s; diag_register_thread();
    hang_fd=sceIoOpen(DATA_PATH "hang.log",SCE_O_WRONLY|SCE_O_CREAT|SCE_O_APPEND,0777);
    raw_line(sceClibSnprintf(hang_buf,sizeof(hang_buf),"[HANG] session start\n"));
    if(!log_s && !dump_s) { if(hang_fd>=0) { sceIoClose(hang_fd); hang_fd=-1; } return; }
    SceUID tid=sceKernelCreateThread("hang_watchdog",watchdog,0x10000100,0x10000,0,0,NULL);
    if(tid>=0) sceKernelStartThread(tid,0,NULL);
}
