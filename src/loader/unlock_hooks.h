#ifndef IMPLOSION_UNLOCK_HOOKS_H
#define IMPLOSION_UNLOCK_HOOKS_H

#include "loader/so_util.h"

#ifdef __cplusplus
extern "C" {
#endif

// Installs version-locked (preimage-checked) runtime hooks into libil2cpp.so
// so Full Version IAP, Chapters 1-4, Chapter J (Jonathan), Pilot Program VR,
// Expert difficulty, and all Warmechs (Avalon/Crimson/Jonathan) are unlocked
// cleanly without modifying on-disk game binaries or player save progress.
void il2cpp_unlock_hooks_install(so_module *mod);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_UNLOCK_HOOKS_H
