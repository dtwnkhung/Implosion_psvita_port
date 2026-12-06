#include "reimpl/crash_handler.h"
#include "reimpl/logger.h"
#include "loader/so_util.h"

#include <kubridge.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <stdint.h>

#define KUBRIDGE_REG_EXC_NID 0xF9025D19u

static volatile int g_in_crash = 0;
static char g_crash_buf[2048];
static size_t g_crash_pos = 0;

static void c_puts(const char *s) {
    if (!s) return;
    while (*s && g_crash_pos + 1 < sizeof(g_crash_buf)) {
        g_crash_buf[g_crash_pos++] = *s++;
    }
}

static void c_puthex(uint32_t v) {
    static const char hex[] = "0123456789abcdef";
    c_puts("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        if (g_crash_pos + 1 < sizeof(g_crash_buf)) {
            g_crash_buf[g_crash_pos++] = hex[(v >> shift) & 0xFu];
        }
    }
}

static void c_put_addr_sym(const char *label, uint32_t addr) {
    c_puts(label);
    c_puthex(addr);
    uint32_t clean = addr & ~1u;
    so_module *mod = so_find_module_by_addr((uintptr_t)clean);
    if (mod && mod->soname) {
        c_puts(" (");
        c_puts(mod->soname);
        c_puts("+");
        c_puthex((uint32_t)(clean - (uint32_t)mod->load_addr));
        c_puts(")");
    } else if (clean >= 0x81000000u && clean < 0x82000000u) {
        c_puts(" (implosion_vita+");
        c_puthex(clean - 0x81000000u);
        c_puts(")");
    } else if (clean >= 0xE0000000u) {
        c_puts(" (SceSysMod)");
    }
    c_puts("\n");
}

static const char *exc_name(uint32_t t) {
    switch (t) {
        case KU_KERNEL_EXCEPTION_TYPE_DATA_ABORT:            return "DATA_ABORT";
        case KU_KERNEL_EXCEPTION_TYPE_PREFETCH_ABORT:        return "PREFETCH_ABORT";
        case KU_KERNEL_EXCEPTION_TYPE_UNDEFINED_INSTRUCTION: return "UNDEFINED_INSTRUCTION";
        default:                                             return "UNKNOWN_EXCEPTION";
    }
}

// Runs in user-mode on the faulting thread's stack: ZERO locks, ZERO malloc, ZERO stdio.
static void impl_exception_handler(KuKernelExceptionContext *ctx) {
    if (__atomic_exchange_n(&g_in_crash, 1, __ATOMIC_SEQ_CST) != 0) {
        sceKernelExitProcess(0);
        return;
    }
    g_crash_pos = 0;
    c_puts("\n========== [IMPL][CRASH] ");
    c_puts(ctx ? exc_name(ctx->exceptionType) : "NULL_CTX");
    c_puts(" ==========\n");
    c_puts("tid=");
    c_puthex((uint32_t)sceKernelGetThreadId());
    if (ctx) {
        c_puts(" FAR=");
        c_puthex(ctx->FAR);
        c_puts(" FSR=");
        c_puthex(ctx->FSR);
        c_puts(" SPSR=");
        c_puthex(ctx->SPSR);
        c_puts("\n");
        c_put_addr_sym("PC = ", ctx->pc);
        c_put_addr_sym("LR = ", ctx->lr);
        c_puts("SP = "); c_puthex(ctx->sp); c_puts("\n");
        const uint32_t regs[13] = {
            ctx->r0, ctx->r1, ctx->r2, ctx->r3,
            ctx->r4, ctx->r5, ctx->r6, ctx->r7,
            ctx->r8, ctx->r9, ctx->r10, ctx->r11, ctx->r12
        };
        static const char *const rnames[13] = {
            "r0=", " r1=", " r2=", " r3=",
            "r4=", " r5=", " r6=", " r7=",
            "r8=", " r9=", " r10=", " r11=", "r12="
        };
        for (int i = 0; i < 13; i++) {
            c_puts(rnames[i]);
            c_puthex(regs[i]);
            if (i == 3 || i == 7 || i == 11 || i == 12) c_puts("\n");
        }
    } else {
        c_puts("\n");
    }
    c_puts("=================================================\n");

    SceUID fd = sceIoOpen(DATA_PATH "crash.log", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, g_crash_buf, (SceSize)g_crash_pos);
        sceIoClose(fd);
    }
    SceUID bfd = sceIoOpen(DATA_PATH "boot.log", SCE_O_WRONLY | SCE_O_APPEND | SCE_O_CREAT, 0777);
    if (bfd >= 0) {
        sceIoWrite(bfd, g_crash_buf, (SceSize)g_crash_pos);
        sceIoClose(bfd);
    }
    sceKernelExitProcess(0);
}

void crash_handler_install(void) {
    // Verify the weak kubridge import stub was patched by the OS before calling it
    // (avoids faulting on Vita3K or consoles with kubridge < v0.3).
    const uint32_t *stub = (const uint32_t *)((uintptr_t)&kuKernelRegisterExceptionHandler & ~(uintptr_t)1u);
    if (!stub || stub[2] == KUBRIDGE_REG_EXC_NID) {
        LOGI("[CRASH-HDL] kuKernelRegisterExceptionHandler weak NID unresolved (kubridge < v0.3 or emulator); skipped");
        return;
    }
    KuKernelExceptionHandlerOpt opt;
    opt.size = sizeof(opt);
    int r0 = kuKernelRegisterExceptionHandler(KU_KERNEL_EXCEPTION_TYPE_DATA_ABORT, impl_exception_handler, NULL, &opt);
    int r1 = kuKernelRegisterExceptionHandler(KU_KERNEL_EXCEPTION_TYPE_PREFETCH_ABORT, impl_exception_handler, NULL, &opt);
    int r2 = kuKernelRegisterExceptionHandler(KU_KERNEL_EXCEPTION_TYPE_UNDEFINED_INSTRUCTION, impl_exception_handler, NULL, &opt);
    LOGI("[CRASH-HDL] kubridge exception handlers registered: data=0x%x prefetch=0x%x undef=0x%x",
         (unsigned)r0, (unsigned)r1, (unsigned)r2);
}
