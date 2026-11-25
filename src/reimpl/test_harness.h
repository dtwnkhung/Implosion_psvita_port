#ifndef IMPL_TEST_HARNESS_H
#define IMPL_TEST_HARNESS_H

#include <stdint.h>
#include <psp2/ctrl.h>
#include <psp2/touch.h>

#ifdef IMPL_TEST_HARNESS

void test_harness_init(void);
void test_harness_on_log(const char *msg);
void test_harness_apply_ctrl(SceCtrlData *pad);
void test_harness_apply_touch(SceTouchData *td, float max_x, float max_y);
void test_harness_before_swap(uint32_t swap_idx);

#else

static inline void test_harness_init(void) {}
static inline void test_harness_on_log(const char *msg) { (void)msg; }
static inline void test_harness_apply_ctrl(SceCtrlData *pad) { (void)pad; }
static inline void test_harness_apply_touch(SceTouchData *td, float max_x, float max_y) {
    (void)td; (void)max_x; (void)max_y;
}
static inline void test_harness_before_swap(uint32_t swap_idx) { (void)swap_idx; }

#endif

#endif // IMPL_TEST_HARNESS_H
