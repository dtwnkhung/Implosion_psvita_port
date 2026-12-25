#ifndef IMPLOSION_COMPAT_HOOKS_H
#define IMPLOSION_COMPAT_HOOKS_H

#include "loader/so_util.h"

#ifdef __cplusplus
extern "C" {
#endif

// Installs always-on, version-locked (preimage-verified) compatibility hooks into
// libil2cpp.so (independent of Trainer/config.ini toggles):
// - Screen.get_safeArea_Injected: sanitizes non-finite or non-positive safeArea rects
//   to (0, 0, Screen.width, Screen.height) so in-mission radio dialogs do not get NaN X.
// - SubtitleBean.get_Array: fixes the upstream typo in l01s01 Japanese-voice subtitle
//   entry 54 (start 525.22s -> 252.22s) so opening cutscene subtitles continue past 251.66s.
void il2cpp_compat_hooks_install(so_module *mod);

// Installs an always-on, preimage-verified hook on libunity.so's CPU-relax helper, so Unity's
// busy-wait loops give up the core now and then (see compat_hooks.c for the deadlock it prevents).
void unity_compat_hooks_install(so_module *mod);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_COMPAT_HOOKS_H
