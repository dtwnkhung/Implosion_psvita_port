#ifndef IMPLOSION_UNLOCK_HOOKS_H
#define IMPLOSION_UNLOCK_HOOKS_H

#include "loader/so_util.h"

#ifdef __cplusplus
extern "C" {
#endif

// Installs optional, version-locked (preimage-checked) runtime hooks into libil2cpp.so
// controlled via ux0:data/implosion/config.ini (all disabled by default):
// - enable_full_version: 3 IAPManager* hooks for offline Full Version without Google Play Billing.
// - enable_all_progress: 12 progression/Warmech hooks unlocking Chapters 1-4, Chapter J,
//   Pilot Program VR, Expert difficulty, and Avalon/Crimson/Jonathan immediately.
// - enable_all_skills_stats: maxes Warmech level/base stats (Lv30) + Credits (9,999,999),
//   unlocks all ARK skills & stat chips in the ARK Shop (bypassing quota/level/currency gates),
//   and expands ARK inventory capacity to 999 per slot type.
// - enable_no_skill_cooldown: removes active skill cooldown / OVERHEAT wait timer.
// - enable_no_skill_energy: allows using active skills with 0 Rage cost (even at 0 Rage).
// - enable_one_hit_kill: boosts player/enemy-layer incoming damage to lethal values (strictly
//   excludes Player & Ally layers while preserving scripted boss phase breakpoints).
void il2cpp_unlock_hooks_install(so_module *mod, int enable_full_version,
                                 int enable_all_progress, int enable_all_skills_stats,
                                 int enable_no_skill_cooldown, int enable_no_skill_energy,
                                 int enable_one_hit_kill);

// Live runtime toggle invoked from the in-game PS Vita config menu (L+R+START).
// Installs any newly enabled hook groups on demand and flips live enable flags immediately.
void il2cpp_unlock_hooks_update(int enable_full_version,
                                int enable_all_progress, int enable_all_skills_stats,
                                int enable_no_skill_cooldown, int enable_no_skill_energy,
                                int enable_one_hit_kill);

// Shared preimage-verified ARM hook installer for libil2cpp.so (also used by compat_hooks.c).
// Verifies the two 32-bit ARM instructions at rva match exp0/exp1 before patching.
// When out_tramp is non-NULL, allocates a 16-byte trampoline in mod's patch pool.
// Returns 1 on success, 0 if skipped due to preimage mismatch or patch pool exhaustion.
int il2cpp_install_arm_hook_tagged(so_module *mod, const char *log_tag,
                                   const char *name, uint32_t rva,
                                   uint32_t exp0, uint32_t exp1,
                                   uintptr_t dst, uintptr_t *out_tramp);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_UNLOCK_HOOKS_H
