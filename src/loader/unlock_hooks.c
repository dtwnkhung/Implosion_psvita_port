#include "loader/unlock_hooks.h"
#include "reimpl/logger.h"

#include <string.h>
#include <psp2/kernel/clib.h>
#include <kubridge.h>

// Target: libil2cpp.so (Android v1.5.6 unpacked, SHA-256 a0dde0adc78d914e2397f0091a354b8694080d40c6b2b4a516ab88e05b474d2a)
// Note: PT_LOAD[0] covers 0x00000000..0x0197c200 with VirtAddr == FileOffset, so VA == file_offset.
enum {
    RVA_UITITLE_PASSED_FIRST_MISSION       = 0x0045a008u,
    RVA_GAMEDATA_IS_CHAPTER_UNLOCKED       = 0x00473c90u,
    RVA_GAMEDATA_CHECK_JONATHAN_UNLOCKED   = 0x00473ea0u,
    RVA_IAP_GET_IS_FULL_VERSION            = 0x004b34e0u,
    RVA_IAP_TRIAL_AWAKE                    = 0x004b3690u,
    RVA_IAP_TRIAL_GET_IS_FULL_VERSION      = 0x004b3ea0u,
    RVA_ENH_IS_LEVEL_SUFFICIENT            = 0x004e281cu,
    RVA_ENH_FILTER_BY_LEVEL                = 0x004e2cb0u,
    RVA_ENH_IS_CURRENCY_SUFFICIENT         = 0x004e2ec8u,
    RVA_ENH_SHOP_QUOTA_PREDICATE           = 0x004e38f8u,
    RVA_UI_EXTRA_CHECK_EXPERT_LOCKED       = 0x00553b34u,
    RVA_UI_EXTRA_CHECK_PILOT_LOCKED        = 0x00553bd4u,
    RVA_UI_MISSION_GET_FIRST_LOCKED_ID     = 0x00561fc4u,
    RVA_INV_IS_ANY_OVERFLOWED_0            = 0x005bb904u,
    RVA_INV_IS_OVERFLOWED_BY_TYPE          = 0x005bb960u,
    RVA_INV_IS_ANY_OVERFLOWED_1            = 0x005bb990u,
    RVA_INV_GET_MAX_SPACE_BY_TYPE          = 0x005bbf24u,
    RVA_USER_PROFILE_CREATE_INITIAL        = 0x0099b8e8u,
    RVA_USER_PROFILE_ON_DESERIALIZED       = 0x0099bf00u,
    RVA_USER_PROFILE_IS_JONATHAN_UNLOCKED  = 0x0099c174u,
    RVA_USER_PROFILE_INJECT_JONATHAN       = 0x0099c1e0u,
    RVA_USER_PROFILE_GET_WARMECH           = 0x0099c8f4u,
    RVA_USER_PROFILE_IS_WARMECH_UNLOCKED   = 0x0099cae4u,
    RVA_USER_PROFILE_IS_CRIMSON_UNLOCKED   = 0x0099cafcu,
    RVA_USER_PROFILE_INJECT_CRIMSON        = 0x0099ccc4u,
    RVA_USER_PROFILE_GET_MONEY             = 0x0099d16cu,
    RVA_USER_PROFILE_SET_MONEY             = 0x0099d1f8u,
    RVA_USER_PROFILE_GET_IS_EXPERT_MODE_ON = 0x0099d4a4u,
};

typedef uint32_t (*fn_u32_4_t)(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);
typedef int32_t  (*fn_i32_4_t)(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);
typedef void    *(*fn_ptr_4_t)(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);
typedef void     (*fn_void_4_t)(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);

static so_module *g_il2cpp_mod  = NULL;
static uintptr_t  g_il2cpp_base = 0;

static volatile int g_enable_full_version     = 0;
static volatile int g_enable_all_progress     = 0;
static volatile int g_enable_all_skills_stats = 0;

static int g_iap_installed            = 0;
static int g_profile_shared_installed = 0;
static int g_prog_installed           = 0;
static int g_skills_installed         = 0;

static void *g_maxed_profile = NULL;

// Trampolines for live ON/OFF toggling
static fn_u32_4_t  g_orig_iap_get_is_full       = NULL;
static fn_void_4_t g_orig_iap_trial_awake       = NULL;
static fn_u32_4_t  g_orig_is_chapter_unlocked   = NULL;
static fn_u32_4_t  g_orig_check_jonathan        = NULL;
static fn_i32_4_t  g_orig_get_first_locked_id   = NULL;
static fn_u32_4_t  g_orig_check_expert_locked   = NULL;
static fn_u32_4_t  g_orig_check_pilot_locked    = NULL;
static fn_u32_4_t  g_orig_is_jonathan_unlocked  = NULL;
static fn_u32_4_t  g_orig_is_crimson_unlocked   = NULL;
static fn_u32_4_t  g_orig_is_warmech_unlocked   = NULL;
static fn_u32_4_t  g_orig_get_is_expert_mode_on = NULL;
static fn_u32_4_t  g_orig_passed_first_mission  = NULL;
static fn_ptr_4_t  g_orig_create_initial_profile = NULL;
static fn_void_4_t g_orig_user_profile_on_deserialized = NULL;
static fn_ptr_4_t  g_orig_get_warmech           = NULL;
static fn_i32_4_t  g_orig_get_money             = NULL;
static fn_u32_4_t  g_orig_enh_shop_quota        = NULL;
static fn_ptr_4_t  g_orig_enh_filter_level      = NULL;
static fn_u32_4_t  g_orig_enh_level_suff        = NULL;
static fn_u32_4_t  g_orig_enh_currency_suff     = NULL;
static fn_u32_4_t  g_orig_inv_overflow_0        = NULL;
static fn_u32_4_t  g_orig_inv_overflow_1        = NULL;
static fn_u32_4_t  g_orig_inv_overflow_type     = NULL;

// --- Group 1: Offline Full Version (IAP) ---
static uint32_t hook_iap_get_is_full(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_full_version) return 1u;
    return g_orig_iap_get_is_full ? g_orig_iap_get_is_full(a0, a1, a2, a3) : 0u;
}

static void hook_iap_trial_awake(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    uint8_t *self = (uint8_t *)a0;
    if (g_enable_full_version) {
        if (self) self[21] = 1u;
        return;
    }
    if (g_orig_iap_trial_awake) g_orig_iap_trial_awake(a0, a1, a2, a3);
}

static uint32_t hook_iap_trial_get_is_full_version(uint8_t *self) {
    if (g_enable_full_version) {
        if (self) self[21] = 1u;
        return 1u;
    }
    return self ? (uint32_t)self[21] : 0u;
}

// --- Group 3 helpers: Max Lv30 Base Stats & 9,999,999 Credits ---
static void apply_max_stats_and_credits(void *profile) {
    if (!profile || !g_enable_all_skills_stats) return;
    g_maxed_profile = profile;
    int upgraded = 0;

    // UserProfile.warmeches (List<WarmechProfile>) at +0x1c
    uint8_t *warmeches = *(uint8_t **)((uint8_t *)profile + 0x1c);
    if (warmeches) {
        uint8_t *items = *(uint8_t **)(warmeches + 0x08);
        int32_t size   = *(int32_t *)(warmeches + 0x0c);
        if (items && size > 0 && size <= 16) {
            for (int32_t i = 0; i < size; i++) {
                uint8_t *wp = *(uint8_t **)(items + 0x10 + (uint32_t)i * 4u);
                if (!wp) continue;
                int32_t *exp_p = (int32_t *)(wp + 0x0c);
                int32_t *lvl_p = (int32_t *)(wp + 0x10);
                if (*lvl_p < 30) {
                    *lvl_p = 30;
                    *exp_p = 0;
                    upgraded++;
                }
            }
        }
    }

    fn_i32_4_t  get_money = g_orig_get_money ? g_orig_get_money
                                             : (fn_i32_4_t)(g_il2cpp_base + RVA_USER_PROFILE_GET_MONEY);
    fn_void_4_t set_money = (fn_void_4_t)(g_il2cpp_base + RVA_USER_PROFILE_SET_MONEY);
    int32_t cur_money = get_money((uintptr_t)profile, 0, 0, 0);
    int boosted_money = 0;
    if (cur_money < 9999999) {
        set_money((uintptr_t)profile, (uintptr_t)9999999, 0, 0);
        boosted_money = 1;
    }
    if (upgraded > 0 || boosted_money) {
        LOGI("[UNLOCK] Applied max Warmech stats (Lv30 upgraded=%d) & Credits=%d (was %d)",
             upgraded, boosted_money ? 9999999 : (int)cur_money, (int)cur_money);
    }
}

static void *hook_get_warmech(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    void *profile = (void *)a0;
    if (g_enable_all_skills_stats && profile && profile != g_maxed_profile) {
        apply_max_stats_and_credits(profile);
    }
    return g_orig_get_warmech ? g_orig_get_warmech(a0, a1, a2, a3) : NULL;
}

static int32_t hook_get_money(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    void *profile = (void *)a0;
    if (g_enable_all_skills_stats && profile && profile != g_maxed_profile) {
        apply_max_stats_and_credits(profile);
    }
    return g_orig_get_money ? g_orig_get_money(a0, a1, a2, a3) : 0;
}

// --- Group 2: All Chapters, Stages, Modes & Warmechs ---
static void ensure_jonathan_injected(void *profile) {
    if (!profile || !g_enable_all_progress) return;
    if (g_orig_is_jonathan_unlocked && g_orig_is_jonathan_unlocked((uintptr_t)profile, 0, 0, 0) == 0u) {
        fn_void_4_t inject = (fn_void_4_t)(g_il2cpp_base + RVA_USER_PROFILE_INJECT_JONATHAN);
        inject((uintptr_t)profile, 0, 0, 0);
        LOGI("[UNLOCK] Injected Jonathan warmech into active UserProfile");
        if (g_enable_all_skills_stats) apply_max_stats_and_credits(profile);
    }
}

static void ensure_crimson_injected(void *profile) {
    if (!profile || !g_enable_all_progress) return;
    if (g_orig_is_crimson_unlocked && g_orig_is_crimson_unlocked((uintptr_t)profile, 0, 0, 0) == 0u) {
        fn_void_4_t inject = (fn_void_4_t)(g_il2cpp_base + RVA_USER_PROFILE_INJECT_CRIMSON);
        inject((uintptr_t)profile, 0, 0, 0);
        LOGI("[UNLOCK] Injected Crimson warmech into active UserProfile");
        if (g_enable_all_skills_stats) apply_max_stats_and_credits(profile);
    }
}

static uint32_t hook_is_chapter_unlocked(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_progress) return 1u;
    return g_orig_is_chapter_unlocked ? g_orig_is_chapter_unlocked(a0, a1, a2, a3) : 0u;
}

static uint32_t hook_check_jonathan(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_progress) return 1u;
    return g_orig_check_jonathan ? g_orig_check_jonathan(a0, a1, a2, a3) : 0u;
}

static int32_t hook_get_first_locked_mission_id(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (!g_enable_all_progress) {
        return g_orig_get_first_locked_id ? g_orig_get_first_locked_id(a0, a1, a2, a3) : 1;
    }
    const uint8_t *records = (const uint8_t *)a1;
    if (!records) return 1;
    int32_t len = *(const int32_t *)(records + 12);
    if (len <= 0) return 1;
    const uint8_t *last_rec = *(const uint8_t *const *)(records + 16 + (uint32_t)(len - 1) * 4u);
    if (last_rec) {
        const uint8_t *mission = *(const uint8_t *const *)(last_rec + 8);
        if (mission) return *(const int32_t *)(mission + 20) + 1;
    }
    return len + 1;
}

static uint32_t hook_check_expert_locked(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_progress) return 0u;
    return g_orig_check_expert_locked ? g_orig_check_expert_locked(a0, a1, a2, a3) : 1u;
}

static uint32_t hook_check_pilot_locked(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_progress) return 0u;
    return g_orig_check_pilot_locked ? g_orig_check_pilot_locked(a0, a1, a2, a3) : 1u;
}

static uint32_t hook_is_jonathan_unlocked(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_progress) {
        ensure_jonathan_injected((void *)a0);
        return 1u;
    }
    return g_orig_is_jonathan_unlocked ? g_orig_is_jonathan_unlocked(a0, a1, a2, a3) : 0u;
}

static uint32_t hook_is_crimson_unlocked(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_progress) {
        ensure_crimson_injected((void *)a0);
        return 1u;
    }
    return g_orig_is_crimson_unlocked ? g_orig_is_crimson_unlocked(a0, a1, a2, a3) : 0u;
}

static uint32_t hook_is_warmech_unlocked(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (!g_orig_is_warmech_unlocked) return g_enable_all_progress ? 1u : 0u;
    if (!g_enable_all_progress) return g_orig_is_warmech_unlocked(a0, a1, a2, a3);
    if (g_orig_is_warmech_unlocked(a0, a1, a2, a3)) return 1u;
    ensure_jonathan_injected((void *)a0);
    ensure_crimson_injected((void *)a0);
    return g_orig_is_warmech_unlocked(a0, a1, a2, a3);
}

static uint32_t hook_get_is_expert_mode_on(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_progress) return 1u;
    return g_orig_get_is_expert_mode_on ? g_orig_get_is_expert_mode_on(a0, a1, a2, a3) : 0u;
}

static uint32_t hook_passed_first_mission(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_progress) return 1u;
    return g_orig_passed_first_mission ? g_orig_passed_first_mission(a0, a1, a2, a3) : 0u;
}

// --- Shared UserProfile lifecycle hooks ---
static void *hook_create_initial_profile(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    void *profile = g_orig_create_initial_profile ? g_orig_create_initial_profile(a0, a1, a2, a3) : NULL;
    if (profile) {
        if (g_enable_all_progress) {
            ensure_jonathan_injected(profile);
            ensure_crimson_injected(profile);
        }
        if (g_enable_all_skills_stats) {
            apply_max_stats_and_credits(profile);
        }
    }
    return profile;
}

static void hook_user_profile_on_deserialized(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_orig_user_profile_on_deserialized) {
        g_orig_user_profile_on_deserialized(a0, a1, a2, a3);
    }
    void *self = (void *)a0;
    if (self) {
        if (g_enable_all_progress) {
            ensure_jonathan_injected(self);
            ensure_crimson_injected(self);
        }
        if (g_enable_all_skills_stats) {
            apply_max_stats_and_credits(self);
        }
    }
}

// --- Group 3: ARK Shop & Inventory hooks ---
static uint32_t hook_enh_shop_quota(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_skills_stats) return 1u;
    return g_orig_enh_shop_quota ? g_orig_enh_shop_quota(a0, a1, a2, a3) : 0u;
}

static void *hook_enh_filter_level(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_skills_stats) return (void *)a1;
    return g_orig_enh_filter_level ? g_orig_enh_filter_level(a0, a1, a2, a3) : (void *)a1;
}

static uint32_t hook_enh_level_suff(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_skills_stats) return 1u;
    return g_orig_enh_level_suff ? g_orig_enh_level_suff(a0, a1, a2, a3) : 0u;
}

static uint32_t hook_enh_currency_suff(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_skills_stats) return 1u;
    return g_orig_enh_currency_suff ? g_orig_enh_currency_suff(a0, a1, a2, a3) : 0u;
}

static int32_t hook_max_inventory_space(uint32_t slot_type) {
    if (slot_type >= 5u) return 0;
    return g_enable_all_skills_stats ? 999 : 64;
}

static uint32_t hook_inv_overflow_0(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_skills_stats) return 0u;
    return g_orig_inv_overflow_0 ? g_orig_inv_overflow_0(a0, a1, a2, a3) : 0u;
}

static uint32_t hook_inv_overflow_1(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_skills_stats) return 0u;
    return g_orig_inv_overflow_1 ? g_orig_inv_overflow_1(a0, a1, a2, a3) : 0u;
}

static uint32_t hook_inv_overflow_type(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_skills_stats) return 0u;
    return g_orig_inv_overflow_type ? g_orig_inv_overflow_type(a0, a1, a2, a3) : 0u;
}

static int install_arm_hook(so_module *mod, const char *name, uint32_t rva,
                            uint32_t exp0, uint32_t exp1, uintptr_t dst,
                            uintptr_t *out_tramp) {
    uintptr_t addr = mod->load_addr + (uintptr_t)rva;
    const uint32_t *insns = (const uint32_t *)addr;
    if (insns[0] != exp0 || insns[1] != exp1) {
        LOGW("[UNLOCK] Preimage mismatch at %s (0x%08x): got [%08x %08x], expected [%08x %08x] - skipped",
             name, (unsigned)rva, (unsigned)insns[0], (unsigned)insns[1],
             (unsigned)exp0, (unsigned)exp1);
        return 0;
    }
    if (out_tramp) {
        if (mod->patch_head + 16u > mod->patch_base + mod->patch_size) {
            LOGE("[UNLOCK] Patch pool exhausted at %s", name);
            return 0;
        }
        uint32_t *tramp = (uint32_t *)mod->patch_head;
        tramp[0] = insns[0];
        tramp[1] = insns[1];
        tramp[2] = 0xe51ff004u; // LDR PC, [PC, #-4]
        tramp[3] = (uint32_t)(addr + 8u);
        mod->patch_head += 16u;
        kuKernelFlushCaches(tramp, 16u);
        *out_tramp = (uintptr_t)tramp;
    }
    hook_addr(addr, dst);
    return 1;
}

static void ensure_hook_groups_installed(so_module *mod) {
    if (!mod || !mod->load_addr) return;
    int newly = 0;

    if (g_enable_full_version && !g_iap_installed) {
        g_iap_installed += install_arm_hook(mod, "IAPManager.get_IsFullVersion",
                                            RVA_IAP_GET_IS_FULL_VERSION, 0xe92d4c70u, 0xe28db010u,
                                            (uintptr_t)hook_iap_get_is_full, (uintptr_t *)&g_orig_iap_get_is_full);
        g_iap_installed += install_arm_hook(mod, "IAPManagerTrial.Awake",
                                            RVA_IAP_TRIAL_AWAKE, 0xe92d4830u, 0xe28db008u,
                                            (uintptr_t)hook_iap_trial_awake, (uintptr_t *)&g_orig_iap_trial_awake);
        g_iap_installed += install_arm_hook(mod, "IAPManagerTrial.get_IsFullVersion",
                                            RVA_IAP_TRIAL_GET_IS_FULL_VERSION, 0xe5d00015u, 0xe12fff1eu,
                                            (uintptr_t)hook_iap_trial_get_is_full_version, NULL);
        newly += g_iap_installed;
    }

    if ((g_enable_all_progress || g_enable_all_skills_stats) && !g_profile_shared_installed) {
        g_profile_shared_installed += install_arm_hook(mod, "UserProfile.CreateInitialProfile",
                                                       RVA_USER_PROFILE_CREATE_INITIAL, 0xe92d4df0u, 0xe28db018u,
                                                       (uintptr_t)hook_create_initial_profile,
                                                       (uintptr_t *)&g_orig_create_initial_profile);
        g_profile_shared_installed += install_arm_hook(mod, "UserProfile.OnDeserializedMethod",
                                                       RVA_USER_PROFILE_ON_DESERIALIZED, 0xe92d4830u, 0xe28db008u,
                                                       (uintptr_t)hook_user_profile_on_deserialized,
                                                       (uintptr_t *)&g_orig_user_profile_on_deserialized);
        newly += g_profile_shared_installed;
    }

    if (g_enable_all_progress && !g_prog_installed) {
        g_prog_installed += install_arm_hook(mod, "GameDataManager.IsChapterUnlocked",
                                             RVA_GAMEDATA_IS_CHAPTER_UNLOCKED, 0xe92d4bf0u, 0xe28db018u,
                                             (uintptr_t)hook_is_chapter_unlocked, (uintptr_t *)&g_orig_is_chapter_unlocked);
        g_prog_installed += install_arm_hook(mod, "GameDataManager._CheckJonathanUnlocked",
                                             RVA_GAMEDATA_CHECK_JONATHAN_UNLOCKED, 0xe92d4c10u, 0xe28db008u,
                                             (uintptr_t)hook_check_jonathan, (uintptr_t *)&g_orig_check_jonathan);
        g_prog_installed += install_arm_hook(mod, "UIMissionPresenter._GetFirstLockedMissionID",
                                             RVA_UI_MISSION_GET_FIRST_LOCKED_ID, 0xe92d4df0u, 0xe28db018u,
                                             (uintptr_t)hook_get_first_locked_mission_id, (uintptr_t *)&g_orig_get_first_locked_id);
        g_prog_installed += install_arm_hook(mod, "UIExtraPresenter.CheckExpertLocked",
                                             RVA_UI_EXTRA_CHECK_EXPERT_LOCKED, 0xe92d4c10u, 0xe28db008u,
                                             (uintptr_t)hook_check_expert_locked, (uintptr_t *)&g_orig_check_expert_locked);
        g_prog_installed += install_arm_hook(mod, "UIExtraPresenter.CheckPilotLocked",
                                             RVA_UI_EXTRA_CHECK_PILOT_LOCKED, 0xe92d4c10u, 0xe28db008u,
                                             (uintptr_t)hook_check_pilot_locked, (uintptr_t *)&g_orig_check_pilot_locked);
        g_prog_installed += install_arm_hook(mod, "UserProfile.IsJonathanUnlocked",
                                             RVA_USER_PROFILE_IS_JONATHAN_UNLOCKED, 0xe92d4c10u, 0xe28db008u,
                                             (uintptr_t)hook_is_jonathan_unlocked, (uintptr_t *)&g_orig_is_jonathan_unlocked);
        g_prog_installed += install_arm_hook(mod, "UserProfile.IsCrimsonUnlocked",
                                             RVA_USER_PROFILE_IS_CRIMSON_UNLOCKED, 0xe92d4c10u, 0xe28db008u,
                                             (uintptr_t)hook_is_crimson_unlocked, (uintptr_t *)&g_orig_is_crimson_unlocked);
        g_prog_installed += install_arm_hook(mod, "UserProfile.IsWarmechUnlocked",
                                             RVA_USER_PROFILE_IS_WARMECH_UNLOCKED, 0xe92d4800u, 0xe1a0b00du,
                                             (uintptr_t)hook_is_warmech_unlocked, (uintptr_t *)&g_orig_is_warmech_unlocked);
        g_prog_installed += install_arm_hook(mod, "UserProfile.get_IsExpertModeOn",
                                             RVA_USER_PROFILE_GET_IS_EXPERT_MODE_ON, 0xe92d4c10u, 0xe28db008u,
                                             (uintptr_t)hook_get_is_expert_mode_on, (uintptr_t *)&g_orig_get_is_expert_mode_on);
        g_prog_installed += install_arm_hook(mod, "UITitleScreenPresenter._PasssedFirstMission",
                                             RVA_UITITLE_PASSED_FIRST_MISSION, 0xe92d4bf0u, 0xe28db018u,
                                             (uintptr_t)hook_passed_first_mission, (uintptr_t *)&g_orig_passed_first_mission);
        newly += g_prog_installed;
    }

    if (g_enable_all_skills_stats && !g_skills_installed) {
        g_skills_installed += install_arm_hook(mod, "UserProfile.GetWarmech",
                                               RVA_USER_PROFILE_GET_WARMECH, 0xe92d4c70u, 0xe28db010u,
                                               (uintptr_t)hook_get_warmech, (uintptr_t *)&g_orig_get_warmech);
        g_skills_installed += install_arm_hook(mod, "UserProfile.get_Money",
                                               RVA_USER_PROFILE_GET_MONEY, 0xe92d4c10u, 0xe28db008u,
                                               (uintptr_t)hook_get_money, (uintptr_t *)&g_orig_get_money);
        g_skills_installed += install_arm_hook(mod, "UIStatusEnhancement.<_DisplayShop>m__2",
                                               RVA_ENH_SHOP_QUOTA_PREDICATE, 0xe92d4830u, 0xe28db008u,
                                               (uintptr_t)hook_enh_shop_quota, (uintptr_t *)&g_orig_enh_shop_quota);
        g_skills_installed += install_arm_hook(mod, "UIStatusEnhancement._FilterByLevel",
                                               RVA_ENH_FILTER_BY_LEVEL, 0xe92d48f0u, 0xe28db010u,
                                               (uintptr_t)hook_enh_filter_level, (uintptr_t *)&g_orig_enh_filter_level);
        g_skills_installed += install_arm_hook(mod, "UIStatusEnhancement._IsLevelSufficient",
                                               RVA_ENH_IS_LEVEL_SUFFICIENT, 0xe92d4c70u, 0xe28db010u,
                                               (uintptr_t)hook_enh_level_suff, (uintptr_t *)&g_orig_enh_level_suff);
        g_skills_installed += install_arm_hook(mod, "UIStatusEnhancement._IsCurrencySufficient",
                                               RVA_ENH_IS_CURRENCY_SUFFICIENT, 0xe92d4df0u, 0xe28db018u,
                                               (uintptr_t)hook_enh_currency_suff, (uintptr_t *)&g_orig_enh_currency_suff);
        g_skills_installed += install_arm_hook(mod, "EnhancementInventory.GetMaxInventorySpaceByType",
                                               RVA_INV_GET_MAX_SPACE_BY_TYPE, 0xe3a01000u, 0xe3500005u,
                                               (uintptr_t)hook_max_inventory_space, NULL);
        g_skills_installed += install_arm_hook(mod, "EnhancementInventory.IsAnyInventoryOverflowed()",
                                               RVA_INV_IS_ANY_OVERFLOWED_0, 0xe92d4830u, 0xe28db008u,
                                               (uintptr_t)hook_inv_overflow_0, (uintptr_t *)&g_orig_inv_overflow_0);
        g_skills_installed += install_arm_hook(mod, "EnhancementInventory.IsAnyInventoryOverflowed(type)",
                                               RVA_INV_IS_ANY_OVERFLOWED_1, 0xe92d4df0u, 0xe28db018u,
                                               (uintptr_t)hook_inv_overflow_1, (uintptr_t *)&g_orig_inv_overflow_1);
        g_skills_installed += install_arm_hook(mod, "EnhancementInventory.IsInventoryOverflowedByType",
                                               RVA_INV_IS_OVERFLOWED_BY_TYPE, 0xe92d4c10u, 0xe28db008u,
                                               (uintptr_t)hook_inv_overflow_type, (uintptr_t *)&g_orig_inv_overflow_type);
        newly += g_skills_installed;
    }

    if (newly > 0) {
        LOGI("[UNLOCK] Installed %d/3 full-version + %d/2 shared-profile + %d/10 progress + %d/10 skills/stats hooks (base=0x%08x)",
             g_iap_installed, g_profile_shared_installed, g_prog_installed, g_skills_installed, (unsigned)mod->load_addr);
    }
}

void il2cpp_unlock_hooks_install(so_module *mod, int enable_full_version,
                                 int enable_all_progress, int enable_all_skills_stats) {
    if (!mod || !mod->load_addr) return;
    g_il2cpp_mod  = mod;
    g_il2cpp_base = mod->load_addr;
    g_enable_full_version     = enable_full_version ? 1 : 0;
    g_enable_all_progress     = enable_all_progress ? 1 : 0;
    g_enable_all_skills_stats = enable_all_skills_stats ? 1 : 0;

    if (!g_enable_full_version && !g_enable_all_progress && !g_enable_all_skills_stats) {
        LOGI("[UNLOCK] Runtime hooks disabled by config (unlock_full_version=0, unlock_all_progress=0, unlock_all_skills_stats=0)");
        return;
    }
    ensure_hook_groups_installed(mod);
}

void il2cpp_unlock_hooks_update(int enable_full_version,
                                int enable_all_progress, int enable_all_skills_stats) {
    int prev_skills = g_enable_all_skills_stats;
    g_enable_full_version     = enable_full_version ? 1 : 0;
    g_enable_all_progress     = enable_all_progress ? 1 : 0;
    g_enable_all_skills_stats = enable_all_skills_stats ? 1 : 0;
    if (!prev_skills && g_enable_all_skills_stats) {
        g_maxed_profile = NULL; // trigger immediate Lv30 + Credits upgrade on next profile query
    }
    if (g_il2cpp_mod) {
        ensure_hook_groups_installed(g_il2cpp_mod);
    }
    LOGI("[UNLOCK] Runtime flags updated: full_version=%d all_progress=%d all_skills_stats=%d",
         g_enable_full_version, g_enable_all_progress, g_enable_all_skills_stats);
}
