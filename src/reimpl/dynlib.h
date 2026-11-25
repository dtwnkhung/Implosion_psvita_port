#ifndef IMPLOSION_DYNLIB_H
#define IMPLOSION_DYNLIB_H

#include <stdint.h>
#include "loader/so_util.h"

#ifdef __cplusplus
extern "C" {
#endif

int dynlib_resolve_module(const so_module *mod, int default_only);
uintptr_t dynlib_lookup(const char *symbol);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_DYNLIB_H
