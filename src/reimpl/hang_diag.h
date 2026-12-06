#pragma once
#include <stdint.h>
void diag_register_thread(void);
void diag_unregister_thread(void);
void diag_start(int log_s, int dump_s);
void diag_op(unsigned op, unsigned a, unsigned b);
void diag_swap_complete(void);
void diag_snapshot(unsigned ram, unsigned vram, unsigned phy, unsigned lp, unsigned cd, unsigned sysphy, unsigned heapused, unsigned heapfree);
void diag_threads_window(void);
