#ifndef IMPLOSION_DYNLIB_H
#define IMPLOSION_DYNLIB_H

#include <stdint.h>
#include "loader/so_util.h"

#ifdef __cplusplus
extern "C" {
#endif

int dynlib_resolve_module(const so_module *mod, int default_only);
uintptr_t dynlib_lookup(const char *symbol);
void dynlib_get_mb_stats(uint32_t *live_cnt, uint32_t *live_kb, uint32_t *peak_kb, uint32_t *fb_cnt);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_DYNLIB_H
