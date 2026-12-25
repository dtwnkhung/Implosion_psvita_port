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
    RVA_HURTABLE_HURT_INTERNAL             = 0x004ace38u,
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
    RVA_INV_GET_LIST_BY_TYPE               = 0x005bbec8u,
    RVA_INV_GET_MAX_SPACE_BY_TYPE          = 0x005bbf24u,
    RVA_INV_ADD_ENHANCEMENT                = 0x005bc01cu,
    RVA_ENH_CFG_COPY_ARRAY_TO_LIST         = 0x005bac04u,
    RVA_ENH_CFG_SET_AT_SLOT                = 0x005bb020u,
    RVA_ENH_BINDING_RELOAD                 = 0x005c7588u,
    RVA_SKILL_GET_NORM_COOLDOWN            = 0x006a6c54u,
    RVA_SKILL_HAS_ENOUGH_RAGE              = 0x006a6d10u,
    RVA_SLOT_HAS_ENOUGH_RAGE               = 0x006a6da0u,
    RVA_SKILL_MECANIM_PRE_UPDATE           = 0x006a7764u,
    RVA_SKILL_MAKE_COOLDOWN                = 0x006a7b58u,
    RVA_SLOT_USE                           = 0x006a7e18u,
    RVA_LAYER_INFO_GET_INSTANCE            = 0x006fe9fcu,
    RVA_USER_PROFILE_CREATE_INITIAL        = 0x0099b8e8u,
    RVA_USER_PROFILE_ON_DESERIALIZED       = 0x0099bf00u,
    RVA_USER_PROFILE_IS_JONATHAN_UNLOCKED  = 0x0099c174u,
    RVA_USER_PROFILE_INJECT_JONATHAN       = 0x0099c1e0u,
    RVA_USER_PROFILE_SYNC_ENH_READ_BIN     = 0x0099c498u,
    RVA_USER_PROFILE_SYNC_ENH_READ_DC      = 0x0099c60cu,
    RVA_USER_PROFILE_GET_WARMECH           = 0x0099c8f4u,
    RVA_USER_PROFILE_IS_WARMECH_UNLOCKED   = 0x0099cae4u,
    RVA_USER_PROFILE_IS_CRIMSON_UNLOCKED   = 0x0099cafcu,
    RVA_USER_PROFILE_INJECT_CRIMSON        = 0x0099ccc4u,
    RVA_USER_PROFILE_GET_MONEY             = 0x0099d16cu,
    RVA_USER_PROFILE_SET_MONEY             = 0x0099d1f8u,
    RVA_USER_PROFILE_GET_IS_EXPERT_MODE_ON = 0x0099d4a4u,
    RVA_COMPONENT_GET_GAMEOBJ              = 0x00f6d1b8u,
    RVA_GAMEOBJECT_GET_TAG                 = 0x00f6d9e0u,
    RVA_GAMEOBJECT_GET_LAYER               = 0x00f76048u,
};

typedef uint32_t (*fn_u32_4_t)(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);
typedef int32_t  (*fn_i32_4_t)(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);
typedef void    *(*fn_ptr_4_t)(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);
typedef void     (*fn_void_4_t)(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);
typedef void    *(*fn_il2cpp_string_new_t)(const char *str);

static so_module *g_il2cpp_mod  = NULL;
static uintptr_t  g_il2cpp_base = 0;
static fn_il2cpp_string_new_t g_il2cpp_string_new = NULL;

static volatile int g_enable_full_version      = 0;
static volatile int g_enable_all_progress      = 0;
static volatile int g_enable_all_skills_stats  = 0;
static volatile int g_enable_no_skill_cooldown = 0;
static volatile int g_enable_no_skill_energy   = 0;
static volatile int g_enable_one_hit_kill      = 0;

static int g_iap_installed            = 0;
static int g_profile_shared_installed = 0;
static int g_prog_installed           = 0;
static int g_skills_installed         = 0;
static int g_combat_skills_installed  = 0;
static int g_one_hit_kill_installed   = 0;

static void *g_active_profile = NULL;
static void *g_maxed_profile  = NULL;
static volatile int g_applying_max = 0;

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
static fn_void_4_t g_orig_sync_enh_read_bin     = NULL;
static fn_void_4_t g_orig_sync_enh_read_dc      = NULL;
static fn_void_4_t g_orig_enh_binding_reload    = NULL;
static fn_ptr_4_t  g_orig_get_warmech           = NULL;
static fn_i32_4_t  g_orig_get_money             = NULL;
static fn_u32_4_t  g_orig_enh_shop_quota        = NULL;
static fn_ptr_4_t  g_orig_enh_filter_level      = NULL;
static fn_u32_4_t  g_orig_enh_level_suff        = NULL;
static fn_u32_4_t  g_orig_enh_currency_suff     = NULL;
static fn_u32_4_t  g_orig_inv_overflow_0        = NULL;
static fn_u32_4_t  g_orig_inv_overflow_1        = NULL;
static fn_u32_4_t  g_orig_inv_overflow_type     = NULL;
static fn_u32_4_t  g_orig_skill_get_norm_cd     = NULL;
static fn_u32_4_t  g_orig_skill_has_enough_rage = NULL;
static fn_u32_4_t  g_orig_slot_has_enough_rage  = NULL;
static fn_void_4_t g_orig_skill_mecanim_pre     = NULL;
static fn_void_4_t g_orig_skill_make_cd         = NULL;
static fn_u32_4_t  g_orig_skill_slot_use        = NULL;
static fn_void_4_t g_orig_hurtable_hurt         = NULL;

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

// --- Group 3 helpers: Max Lv30 Stats, All Skills & Max-Tier ARK Loadout ---
typedef struct {
    int slot_type;   // 0=Lambda, 1=Alpha, 2=Beta, 3=Gamma, 4=Jonathan/Retrofit
    const char *id;
    int min_qty;
} TrainerChipGrant;

// Verified 49/49 against enhancement_atlas (covers ALL 6 Avalon skills 101..106,
// ALL 6 Crimson skills 201..206, ALL 13 max-tier Lv3 Retrofit/Jonathan skills 311..337,
// plus top Lv30 Excellent Alpha/Beta/Gamma chips with enough copies for Avalon + Crimson).
static const TrainerChipGrant k_trainer_chips[] = {
    // Avalon Lambda (Slot 0): all 8 max-tier Excellent chips -> skills 101..106
    { 0, "w_avalon_final_reward",       1 },
    { 0, "w_avalon_general_a_r5e",      1 },
    { 0, "w_avalon_general_b_r5e",      1 },
    { 0, "w_avalon_infight_r3e",        1 },
    { 0, "w_avalon_shooter_r3e",        1 },
    { 0, "w_avalon_survival_r3e",       1 },
    { 0, "w_avalon_strike_r2e",         1 },
    { 0, "w_avalon_skills_r3e",         1 },
    // Crimson Lambda (Slot 0): all 8 max-tier Excellent chips -> skills 201..206
    { 0, "w_crimson_final_reward",      1 },
    { 0, "w_crimson_general_a_r5e",     1 },
    { 0, "w_crimson_general_b_r5e",     1 },
    { 0, "w_crimson_power_r3e",         1 },
    { 0, "w_crimson_ko_r3e",            1 },
    { 0, "w_crimson_def_r3e",           1 },
    { 0, "w_crimson_flash_r2e",         1 },
    { 0, "w_crimson_skills_r3e",        1 },
    // Alpha Lv30 Excellent (Slot 1): 5 copies of a_attackmix_exc_lv30 (2 Avalon + 3 Crimson)
    { 1, "a_attackmix_exc_lv30",        5 },
    { 1, "a_atk_exc_lv30",              2 },
    { 1, "a_atk_excmk2_lv30",           2 },
    { 1, "a_atkforce_exc_lv30",         2 },
    { 1, "a_mhp_exc_lv30",              2 },
    { 1, "a_rage_exc_lv30",             2 },
    // Beta Lv30 Excellent (Slot 2): 3 copies of b_defencemix_exc_lv30 (2 Avalon + 1 Crimson)
    { 2, "b_defencemix_exc_lv30",       3 },
    { 2, "b_mhp_exc_lv30",              2 },
    { 2, "b_armor_exc_lv30",            2 },
    { 2, "b_dodge_exc_lv30",            2 },
    { 2, "b_atk_exc_lv30",              2 },
    { 2, "b_atkmk2_exc_lv30",           2 },
    // Gamma Max-Tier & Badge Awards (Slot 3)
    { 3, "c_regen_hpmax_exc_lv30",      2 },
    { 3, "c_recovery_exc_lv9",          2 },
    { 3, "c_hack_lv3",                  2 },
    { 3, "c_shield_cd_award",           2 },
    { 3, "c_recharge_shield_award",     2 },
    { 3, "c_dodge_exc_lv30",            2 },
    { 3, "c_critical_exc_lv30",         2 },
    { 3, "c_critical_adv_lv6",          2 },
    { 3, "c_money_lv6",                 1 },
    // Jonathan / WM-II Retrofit (Slot 4): ALL 13 max-level Lv3 skills
    { 4, "j_jonathan_emshock_lv3",      1 },
    { 4, "j_jonathan_napalm_lv3",       1 },
    { 4, "j_jonathan_railgun_lv3",      1 },
    { 4, "j_jonathan_adrenaline_lv3",   1 },
    { 4, "j_jonathan_adrenaline_mk2lv3",1 },
    { 4, "j_jonathan_cbullet_lv3",      1 },
    { 4, "j_jonathan_longcbullet_lv3",  1 },
    { 4, "j_jonathan_armor_lv3",        1 },
    { 4, "j_jonathan_impluse_lv3",      1 },
    { 4, "j_jonathan_impluse_mk2_lv3",  1 },
    { 4, "j_jonathan_firstaid_lv3",     1 },
    { 4, "j_jonathan_landmine_lv3",     1 },
    { 4, "j_jonathan_submunition_lv3",  1 },
};

static int il2cpp_str_to_ascii(const void *s, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return 0;
    out[0] = '\0';
    if (!s) return 0;
    int32_t len = *(const int32_t *)((const uint8_t *)s + 0x08);
    if (len <= 0 || len > 256) return 0;
    const uint16_t *chars = (const uint16_t *)((const uint8_t *)s + 0x0c);
    size_t n = ((size_t)len < out_sz - 1) ? (size_t)len : (out_sz - 1);
    for (size_t i = 0; i < n; i++) {
        uint16_t ch = chars[i];
        out[i] = (ch < 128u) ? (char)ch : '?';
    }
    out[n] = '\0';
    return (int)n;
}

static int il2cpp_str_eq_ascii(const void *s, const char *ascii) {
    if (!s || !ascii) return 0;
    int32_t len = *(const int32_t *)((const uint8_t *)s + 0x08);
    if (len < 0 || len > 256) return 0;
    size_t alen = strlen(ascii);
    if ((size_t)len != alen) return 0;
    const uint16_t *chars = (const uint16_t *)((const uint8_t *)s + 0x0c);
    for (size_t i = 0; i < alen; i++) {
        if (chars[i] != (uint16_t)(unsigned char)ascii[i]) return 0;
    }
    return 1;
}

static int count_chip_in_inventory(void *inventory, int slot_type, const char *eid) {
    if (!inventory || slot_type < 0 || slot_type >= 5 || !eid) return 0;
    fn_ptr_4_t get_list = (fn_ptr_4_t)(g_il2cpp_base + RVA_INV_GET_LIST_BY_TYPE);
    uint8_t *list = (uint8_t *)get_list((uintptr_t)inventory, (uintptr_t)slot_type, 0, 0);
    if (!list) return 0;
    uint8_t *items = *(uint8_t **)(list + 0x08);
    int32_t size   = *(int32_t *)(list + 0x0c);
    if (!items || size <= 0 || size > 2048) return 0;
    int count = 0;
    for (int32_t i = 0; i < size; i++) {
        uint8_t *entry = *(uint8_t **)(items + 0x10 + (uint32_t)i * 4u);
        if (!entry) continue;
        void *entry_id = *(void **)(entry + 0x08); // EnhancementIdInInventory.enhancementId
        if (il2cpp_str_eq_ascii(entry_id, eid)) count++;
    }
    return count;
}

static int is_max_tier_chip(int slot_type, const char *eid) {
    if (!eid || !eid[0]) return 0;
    if (slot_type == 0) {
        // Only preserve true max-tier 3-skill Excellent Lambda chips for Avalon & Crimson
        static const char *const k_top_lambda[] = {
            "w_avalon_final_reward", "w_avalon_general_a_r5e", "w_avalon_general_b_r5e",
            "w_avalon_infight_r3e", "w_avalon_shooter_r3e", "w_avalon_survival_r3e",
            "w_avalon_strike_r2e", "w_avalon_skills_r3e",
            "w_crimson_final_reward", "w_crimson_general_a_r5e", "w_crimson_general_b_r5e",
            "w_crimson_power_r3e", "w_crimson_ko_r3e", "w_crimson_def_r3e",
            "w_crimson_flash_r2e", "w_crimson_skills_r3e",
        };
        for (size_t i = 0; i < sizeof(k_top_lambda) / sizeof(k_top_lambda[0]); i++) {
            if (strcmp(eid, k_top_lambda[i]) == 0) return 1;
        }
        return 0;
    }
    if (slot_type == 1 || slot_type == 2) {
        return (strstr(eid, "_lv30") != NULL || strstr(eid, "_lv29") != NULL || strstr(eid, "_lv28") != NULL);
    }
    if (slot_type == 3) {
        return (strstr(eid, "_lv30") != NULL ||
                strcmp(eid, "c_recovery_exc_lv9") == 0 ||
                strcmp(eid, "c_critical_adv_lv6") == 0 ||
                strcmp(eid, "c_hack_lv3") == 0 ||
                strstr(eid, "_award") != NULL ||
                strcmp(eid, "c_money_lv6") == 0);
    }
    if (slot_type == 4) {
        return (strstr(eid, "lv3") != NULL);
    }
    return 0;
}

static const char *upgrade_jonathan_skill_to_lv3(const char *cur_eid, int slot_idx) {
    static const char *k_defaults[3] = {
        "j_jonathan_emshock_lv3",
        "j_jonathan_armor_lv3",
        "j_jonathan_landmine_lv3",
    };
    if (!cur_eid || !cur_eid[0]) return k_defaults[slot_idx % 3];
    if (strstr(cur_eid, "lv3") != NULL) return cur_eid;
    if (strstr(cur_eid, "emshock"))      return "j_jonathan_emshock_lv3";
    if (strstr(cur_eid, "napalm"))       return "j_jonathan_napalm_lv3";
    if (strstr(cur_eid, "railgun"))      return "j_jonathan_railgun_lv3";
    if (strstr(cur_eid, "adrenaline_mk2")) return "j_jonathan_adrenaline_mk2lv3";
    if (strstr(cur_eid, "adrenaline"))   return "j_jonathan_adrenaline_lv3";
    if (strstr(cur_eid, "longcbullet"))  return "j_jonathan_longcbullet_lv3";
    if (strstr(cur_eid, "cbullet"))      return "j_jonathan_cbullet_lv3";
    if (strstr(cur_eid, "armor"))        return "j_jonathan_armor_lv3";
    if (strstr(cur_eid, "impluse_mk2"))  return "j_jonathan_impluse_mk2_lv3";
    if (strstr(cur_eid, "impluse"))      return "j_jonathan_impluse_lv3";
    if (strstr(cur_eid, "firstaid"))     return "j_jonathan_firstaid_lv3";
    if (strstr(cur_eid, "landmine"))     return "j_jonathan_landmine_lv3";
    if (strstr(cur_eid, "submunition"))  return "j_jonathan_submunition_lv3";
    return k_defaults[slot_idx % 3];
}

static void apply_max_stats_and_credits(void *profile) {
    if (!profile || !g_enable_all_skills_stats || g_applying_max) return;
    g_applying_max = 1;
    g_active_profile = profile;
    g_maxed_profile = profile;

    if (!g_il2cpp_string_new && g_il2cpp_mod) {
        g_il2cpp_string_new = (fn_il2cpp_string_new_t)so_symbol(g_il2cpp_mod, "il2cpp_string_new");
    }

    int lvl_upgraded = 0;
    int chips_granted = 0;
    int slots_upgraded = 0;

    // 1. Grant all max-tier skills & Lv30 Excellent ARK chips into UserProfile.inventory (+0x24)
    void *inventory = *(void **)((uint8_t *)profile + 0x24);
    if (inventory && g_il2cpp_string_new) {
        fn_void_4_t add_enh = (fn_void_4_t)(g_il2cpp_base + RVA_INV_ADD_ENHANCEMENT);
        const size_t n_grants = sizeof(k_trainer_chips) / sizeof(k_trainer_chips[0]);
        for (size_t i = 0; i < n_grants; i++) {
            const TrainerChipGrant *g = &k_trainer_chips[i];
            int have = count_chip_in_inventory(inventory, g->slot_type, g->id);
            while (have < g->min_qty) {
                void *s = g_il2cpp_string_new(g->id);
                if (!s) break;
                add_enh((uintptr_t)inventory, (uintptr_t)g->slot_type, (uintptr_t)s, 0);
                have++;
                chips_granted++;
            }
        }
    }

    // 2. Max Warmech Lv30 + upgrade starter/sub-max ARK & Skill slots across Avalon, Crimson & Retrofit
    // UserProfile.warmeches (List<WarmechProfile>) at +0x1c
    uint8_t *warmeches = *(uint8_t **)((uint8_t *)profile + 0x1c);
    if (warmeches) {
        uint8_t *items = *(uint8_t **)(warmeches + 0x08);
        int32_t size   = *(int32_t *)(warmeches + 0x0c);
        fn_void_4_t set_at_slot = (fn_void_4_t)(g_il2cpp_base + RVA_ENH_CFG_SET_AT_SLOT);
        fn_void_4_t copy_to_list = (fn_void_4_t)(g_il2cpp_base + RVA_ENH_CFG_COPY_ARRAY_TO_LIST);

        static const int k_avalon_types[7]  = { 1, 1, 2, 2, 3, 3, 0 };
        static const char *k_avalon_best[7] = {
            "a_attackmix_exc_lv30", "a_attackmix_exc_lv30",
            "b_defencemix_exc_lv30", "b_defencemix_exc_lv30",
            "c_regen_hpmax_exc_lv30", "c_hack_lv3",
            "w_avalon_general_b_r5e"
        };
        static const int k_crimson_types[7]  = { 1, 1, 1, 2, 3, 3, 0 };
        static const char *k_crimson_best[7] = {
            "a_attackmix_exc_lv30", "a_attackmix_exc_lv30", "a_attackmix_exc_lv30",
            "b_defencemix_exc_lv30",
            "c_regen_hpmax_exc_lv30", "c_hack_lv3",
            "w_crimson_general_b_r5e"
        };

        if (items && size > 0 && size <= 16) {
            for (int32_t i = 0; i < size; i++) {
                uint8_t *wp = *(uint8_t **)(items + 0x10 + (uint32_t)i * 4u);
                if (!wp) continue;
                void *wm_id_obj = *(void **)(wp + 0x08);
                int32_t *exp_p  = (int32_t *)(wp + 0x0c);
                int32_t *lvl_p  = (int32_t *)(wp + 0x10);
                if (*lvl_p < 30) {
                    *lvl_p = 30;
                    *exp_p = 0;
                    lvl_upgraded++;
                }

                // Upgrade equipped EnhancementConfiguration (+0x18) if array is initialized
                uint8_t *cfg = *(uint8_t **)(wp + 0x18);
                uint8_t *arr = cfg ? *(uint8_t **)(cfg + 0x08) : NULL;
                int32_t arr_len = arr ? *(int32_t *)(arr + 0x0c) : 0;
                if (!cfg || !arr || arr_len <= 0 || !g_il2cpp_string_new) continue;

                char wm_name[32];
                il2cpp_str_to_ascii(wm_id_obj, wm_name, sizeof(wm_name));
                int cfg_dirty = 0;

                if (strcmp(wm_name, "avalon") == 0 || strcmp(wm_name, "crimson") == 0) {
                    const int *stypes = (strcmp(wm_name, "avalon") == 0) ? k_avalon_types : k_crimson_types;
                    const char *const *best = (strcmp(wm_name, "avalon") == 0) ? k_avalon_best : k_crimson_best;
                    int nslots = (arr_len < 7) ? arr_len : 7;
                    for (int s = 0; s < nslots; s++) {
                        void *cur_obj = *(void **)(arr + 0x10 + (uint32_t)s * 4u);
                        char cur_id[64];
                        il2cpp_str_to_ascii(cur_obj, cur_id, sizeof(cur_id));
                        if (!is_max_tier_chip(stypes[s], cur_id)) {
                            void *new_str = g_il2cpp_string_new(best[s]);
                            if (new_str) {
                                set_at_slot((uintptr_t)cfg, (uintptr_t)s, (uintptr_t)new_str, 0);
                                cfg_dirty = 1;
                                slots_upgraded++;
                            }
                        }
                    }
                } else if (strcmp(wm_name, "jonathan") == 0) {
                    int nslots = (arr_len < 3) ? arr_len : 3;
                    for (int s = 0; s < nslots; s++) {
                        void *cur_obj = *(void **)(arr + 0x10 + (uint32_t)s * 4u);
                        char cur_id[64];
                        il2cpp_str_to_ascii(cur_obj, cur_id, sizeof(cur_id));
                        if (!is_max_tier_chip(4, cur_id)) {
                            const char *target_id = upgrade_jonathan_skill_to_lv3(cur_id, s);
                            void *new_str = g_il2cpp_string_new(target_id);
                            if (new_str) {
                                set_at_slot((uintptr_t)cfg, (uintptr_t)s, (uintptr_t)new_str, 0);
                                cfg_dirty = 1;
                                slots_upgraded++;
                            }
                        }
                    }
                }

                if (cfg_dirty) {
                    copy_to_list((uintptr_t)cfg, 0, 0, 0);
                }
            }
        }
    }

    // 3. Max Credits (9,999,999)
    fn_i32_4_t  get_money = g_orig_get_money ? g_orig_get_money
                                             : (fn_i32_4_t)(g_il2cpp_base + RVA_USER_PROFILE_GET_MONEY);
    fn_void_4_t set_money = (fn_void_4_t)(g_il2cpp_base + RVA_USER_PROFILE_SET_MONEY);
    int32_t cur_money = get_money((uintptr_t)profile, 0, 0, 0);
    int boosted_money = 0;
    if (cur_money < 9999999) {
        set_money((uintptr_t)profile, (uintptr_t)9999999, 0, 0);
        boosted_money = 1;
    }

    if (lvl_upgraded > 0 || chips_granted > 0 || slots_upgraded > 0 || boosted_money) {
        LOGI("[UNLOCK] Trainer applied: lv30=%d chips_granted=%d slots_upgraded=%d credits=%d (was %d)",
             lvl_upgraded, chips_granted, slots_upgraded,
             boosted_money ? 9999999 : (int)cur_money, (int)cur_money);
    }
    g_applying_max = 0;
}

static void *hook_get_warmech(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    void *profile = (void *)a0;
    if (profile) g_active_profile = profile;
    if (g_enable_all_skills_stats && profile && profile != g_maxed_profile) {
        apply_max_stats_and_credits(profile);
    }
    return g_orig_get_warmech ? g_orig_get_warmech(a0, a1, a2, a3) : NULL;
}

static int32_t hook_get_money(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    void *profile = (void *)a0;
    if (profile) g_active_profile = profile;
    if (g_enable_all_skills_stats && profile && profile != g_maxed_profile) {
        apply_max_stats_and_credits(profile);
    }
    return g_orig_get_money ? g_orig_get_money(a0, a1, a2, a3) : 0;
}

static void hook_enh_binding_reload(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_all_skills_stats && g_active_profile && g_active_profile != g_maxed_profile) {
        apply_max_stats_and_credits(g_active_profile);
    }
    if (g_orig_enh_binding_reload) {
        g_orig_enh_binding_reload(a0, a1, a2, a3);
    }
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
        g_active_profile = profile;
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
        g_active_profile = self;
        // Defer warmech injection & EnhancementConfiguration slot upgrades until
        // SyncEnhancementConfigurationReadFromDataContract / ReadFromBinary finishes
        // syncing serialized slot lists -> equippedEnhancementIds.
    }
}

static void on_profile_enhancements_synced(void *self) {
    if (!self) return;
    g_active_profile = self;
    if (g_enable_all_progress) {
        ensure_jonathan_injected(self);
        ensure_crimson_injected(self);
    }
    if (g_enable_all_skills_stats) {
        apply_max_stats_and_credits(self);
    }
}

static void hook_sync_enh_read_bin(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_orig_sync_enh_read_bin) {
        g_orig_sync_enh_read_bin(a0, a1, a2, a3);
    }
    on_profile_enhancements_synced((void *)a0);
}

static void hook_sync_enh_read_dc(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_orig_sync_enh_read_dc) {
        g_orig_sync_enh_read_dc(a0, a1, a2, a3);
    }
    on_profile_enhancements_synced((void *)a0);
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

// --- Group 4: Combat Skill Trainer (No Cooldown & No Energy/Rage Cost) ---
// NOTE: Android libil2cpp.so uses ARM softfp ABI (floats passed/returned in r0..r3),
// while Vita C code compiles with -mfloat-abi=hard. Use uint32_t/uintptr_t in all
// hook signatures so IEEE-754 float bits stay in r0..r3 without VFP register mismatch.
static uint32_t hook_skill_get_norm_cd(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_no_skill_cooldown) return 0u; // IEEE-754 +0.0f in r0
    return g_orig_skill_get_norm_cd ? g_orig_skill_get_norm_cd(a0, a1, a2, a3) : 0u;
}

static uint32_t hook_skill_has_enough_rage(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_no_skill_energy && a0) {
        uint8_t *slots = *(uint8_t **)((uint8_t *)a0 + 0x0c); // SkillController._slots
        uint32_t idx = (uint32_t)a1;
        if (slots) {
            uint32_t len = *(uint32_t *)(slots + 0x0c);
            if (idx < len && *(void **)(slots + 0x10 + idx * 4u) != NULL) {
                return 1u;
            }
        }
        return 0u;
    }
    return g_orig_skill_has_enough_rage ? g_orig_skill_has_enough_rage(a0, a1, a2, a3) : 0u;
}

static uint32_t hook_slot_has_enough_rage(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_no_skill_energy) return 1u;
    return g_orig_slot_has_enough_rage ? g_orig_slot_has_enough_rage(a0, a1, a2, a3) : 0u;
}

static void hook_skill_make_cd(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_no_skill_cooldown && a0) {
        uint8_t *slots = (uint8_t *)a0;
        int32_t len = *(int32_t *)(slots + 0x0c);
        if (len > 0 && len <= 16) {
            for (int32_t i = 0; i < len; i++) {
                uint8_t *slot = *(uint8_t **)(slots + 0x10 + (uint32_t)i * 4u);
                if (slot) *(float *)(slot + 0x0c) = 0.0f; // SkillSlot._timer = 0
            }
        }
        return;
    }
    if (g_orig_skill_make_cd) g_orig_skill_make_cd(a0, a1, a2, a3);
}

static void hook_skill_mecanim_pre(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (!g_orig_skill_mecanim_pre) return;
    uint8_t *sc = (uint8_t *)a0;
    if (g_enable_no_skill_energy && sc) {
        // SkillController._MecanimPreUpdate inlines `slot._skill.rageCost > this._rageValue`
        // and never writes this._rageValue (+0x14). Temporarily raise _rageValue across the
        // trigger check and restore exact saved value immediately afterward so HUD RA bar
        // and live ON/OFF toggling remain completely intact.
        float *rage_p = (float *)(sc + 0x14);
        float saved_rage = *rage_p;
        float max_rage = *(float *)(sc + 0x10);
        *rage_p = (max_rage > 99.0f) ? max_rage : 99.0f;
        g_orig_skill_mecanim_pre(a0, a1, a2, a3);
        *rage_p = saved_rage;
        return;
    }
    g_orig_skill_mecanim_pre(a0, a1, a2, a3);
}

static uint32_t hook_skill_slot_use(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    uint32_t ret = g_orig_skill_slot_use ? g_orig_skill_slot_use(a0, a1, a2, a3) : (uint32_t)a1;
    if (g_enable_no_skill_cooldown && a0) {
        *(float *)((uint8_t *)a0 + 0x0c) = 0.0f; // Clear SkillSlot._timer immediately
    }
    if (g_enable_no_skill_energy) {
        return (uint32_t)a1; // Return original curRage bits unchanged (zero energy cost)
    }
    return ret;
}

// --- Group 5: One Hit Kill (Enemy layers only; Player & Allies strictly protected) ---
// Hooks Rayark.Implosion.Hurtable._Hurt(Hurtable *this, HurtArgs *args), which is the
// single entry point for melee, guns, lasers, missiles, mines, and all Warmech/Retrofit skills.
// Uses Implosion's own LayerInfo masks (_P1AllMask +0x38, _P2AllMask +0x48, _PEAllMask +0x58)
// plus GameObject.tag != "Player" defense-in-depth, and keeps IHurtFilters intact so Boss
// super armor & enemy shields shatter in 1 hit while scripted phase breakpoints remain safe.
static int gameobject_has_player_tag(uintptr_t go) {
    if (!go || !g_il2cpp_base) return 0;
    fn_ptr_4_t fn_get_tag = (fn_ptr_4_t)(g_il2cpp_base + RVA_GAMEOBJECT_GET_TAG);
    void *tag_str = fn_get_tag(go, 0, 0, 0);
    if (!tag_str) return 0;
    char tag_buf[32];
    if (il2cpp_str_to_ascii(tag_str, tag_buf, sizeof(tag_buf)) <= 0) return 0;
    return strcmp(tag_buf, "Player") == 0;
}

static void hook_hurtable_hurt(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    if (g_enable_one_hit_kill && a0 && a1 && g_il2cpp_base) {
        float *dmg_p = (float *)((uint8_t *)a1 + 0x34); // HurtArgs.damage
        float orig_dmg = *dmg_p;
        if (orig_dmg > 0.0f && *(void **)((uint8_t *)a0 + 0x08) != NULL) {
            fn_ptr_4_t fn_get_go    = (fn_ptr_4_t)(g_il2cpp_base + RVA_COMPONENT_GET_GAMEOBJ);
            fn_i32_4_t fn_get_layer = (fn_i32_4_t)(g_il2cpp_base + RVA_GAMEOBJECT_GET_LAYER);
            fn_ptr_4_t fn_get_li    = (fn_ptr_4_t)(g_il2cpp_base + RVA_LAYER_INFO_GET_INSTANCE);

            void *go = fn_get_go(a0, 0, 0, 0);
            uint8_t *li = (uint8_t *)fn_get_li(0, 0, 0, 0);
            if (go && li) {
                uint32_t friendly_mask = *(uint32_t *)(li + 0x38) | *(uint32_t *)(li + 0x48);
                uint32_t enemy_mask    = *(uint32_t *)(li + 0x58);
                int32_t layer = fn_get_layer((uintptr_t)go, 0, 0, 0);
                uint32_t bit  = 1u << ((uint32_t)layer & 31u);
                int is_friendly = ((bit & friendly_mask) != 0) || gameobject_has_player_tag((uintptr_t)go);
                int is_enemy    = ((bit & enemy_mask) != 0);

                // Also inspect Hurtable._health (+0x1c -> MHealth) in case hitbox is on a child object
                uint8_t *health = *(uint8_t **)((uint8_t *)a0 + 0x1c);
                if (health && *(void **)(health + 0x08) != NULL) {
                    void *hgo = fn_get_go((uintptr_t)health, 0, 0, 0);
                    if (hgo && hgo != go) {
                        int32_t hlayer = fn_get_layer((uintptr_t)hgo, 0, 0, 0);
                        uint32_t hbit  = 1u << ((uint32_t)hlayer & 31u);
                        if (((hbit & friendly_mask) != 0) || gameobject_has_player_tag((uintptr_t)hgo)) {
                            is_friendly = 1;
                        }
                        if ((hbit & enemy_mask) != 0) {
                            is_enemy = 1;
                        }
                    }
                }

                if (is_enemy && !is_friendly) {
                    float target_dmg = 9999999.0f;
                    float cur_hp = -1.0f, max_hp = -1.0f;
                    if (health) {
                        max_hp = *(float *)(health + 0x30);
                        cur_hp = *(float *)(health + 0x38);
                        if (max_hp > 500000.0f && max_hp < 1e12f) {
                            target_dmg = max_hp * 20.0f;
                        }
                    }
                    if (orig_dmg < target_dmg) {
                        *dmg_p = target_dmg;
                        static uint32_t s_ohk_hits = 0;
                        s_ohk_hits++;
                        if (s_ohk_hits <= 8u || (s_ohk_hits % 50u) == 0u) {
                            LOGI("[OHK] enemy hit #%u layer=%d dmg=%.1f -> %.1f (hp=%.1f/%.1f)",
                                 (unsigned)s_ohk_hits, (int)layer, orig_dmg, target_dmg, cur_hp, max_hp);
                        }
                    }
                }
            }
        }
    }
    if (g_orig_hurtable_hurt) g_orig_hurtable_hurt(a0, a1, a2, a3);
}

int il2cpp_install_arm_hook_tagged(so_module *mod, const char *log_tag,
                                   const char *name, uint32_t rva,
                                   uint32_t exp0, uint32_t exp1,
                                   uintptr_t dst, uintptr_t *out_tramp) {
    if (!mod || !mod->load_addr) return 0;
    const char *tag = (log_tag && log_tag[0]) ? log_tag : "UNLOCK";
    uintptr_t addr = mod->load_addr + (uintptr_t)rva;
    const uint32_t *insns = (const uint32_t *)addr;
    if (insns[0] != exp0 || insns[1] != exp1) {
        LOGW("[%s] Preimage mismatch at %s (0x%08x): got [%08x %08x], expected [%08x %08x] - skipped",
             tag, name, (unsigned)rva, (unsigned)insns[0], (unsigned)insns[1],
             (unsigned)exp0, (unsigned)exp1);
        return 0;
    }
    if (out_tramp) {
        if (mod->patch_head + 16u > mod->patch_base + mod->patch_size) {
            LOGE("[%s] Patch pool exhausted at %s", tag, name);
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

static int install_arm_hook(so_module *mod, const char *name, uint32_t rva,
                            uint32_t exp0, uint32_t exp1, uintptr_t dst,
                            uintptr_t *out_tramp) {
    return il2cpp_install_arm_hook_tagged(mod, "UNLOCK", name, rva, exp0, exp1, dst, out_tramp);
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

    if (!g_profile_shared_installed) {
        g_profile_shared_installed += install_arm_hook(mod, "UserProfile.CreateInitialProfile",
                                                       RVA_USER_PROFILE_CREATE_INITIAL, 0xe92d4df0u, 0xe28db018u,
                                                       (uintptr_t)hook_create_initial_profile,
                                                       (uintptr_t *)&g_orig_create_initial_profile);
        g_profile_shared_installed += install_arm_hook(mod, "UserProfile.OnDeserializedMethod",
                                                       RVA_USER_PROFILE_ON_DESERIALIZED, 0xe92d4830u, 0xe28db008u,
                                                       (uintptr_t)hook_user_profile_on_deserialized,
                                                       (uintptr_t *)&g_orig_user_profile_on_deserialized);
        g_profile_shared_installed += install_arm_hook(mod, "UserProfile.SyncEnhancementConfigurationReadFromBinary",
                                                       RVA_USER_PROFILE_SYNC_ENH_READ_BIN, 0xe92d48f0u, 0xe28db010u,
                                                       (uintptr_t)hook_sync_enh_read_bin,
                                                       (uintptr_t *)&g_orig_sync_enh_read_bin);
        g_profile_shared_installed += install_arm_hook(mod, "UserProfile.SyncEnhancementConfigurationReadFromDataContract",
                                                       RVA_USER_PROFILE_SYNC_ENH_READ_DC, 0xe92d48f0u, 0xe28db010u,
                                                       (uintptr_t)hook_sync_enh_read_dc,
                                                       (uintptr_t *)&g_orig_sync_enh_read_dc);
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
        g_skills_installed += install_arm_hook(mod, "EnhancementBinding.Reload",
                                               RVA_ENH_BINDING_RELOAD, 0xe92d4c10u, 0xe28db008u,
                                               (uintptr_t)hook_enh_binding_reload, (uintptr_t *)&g_orig_enh_binding_reload);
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

    if ((g_enable_no_skill_cooldown || g_enable_no_skill_energy) && !g_combat_skills_installed) {
        g_combat_skills_installed += install_arm_hook(mod, "SkillController.GetNormalizedCoolDown",
                                                      RVA_SKILL_GET_NORM_COOLDOWN, 0xe92d4830u, 0xe28db008u,
                                                      (uintptr_t)hook_skill_get_norm_cd,
                                                      (uintptr_t *)&g_orig_skill_get_norm_cd);
        g_combat_skills_installed += install_arm_hook(mod, "SkillController.HasEnoughRage",
                                                      RVA_SKILL_HAS_ENOUGH_RAGE, 0xe92d4c70u, 0xe28db010u,
                                                      (uintptr_t)hook_skill_has_enough_rage,
                                                      (uintptr_t *)&g_orig_skill_has_enough_rage);
        g_combat_skills_installed += install_arm_hook(mod, "SkillSlot.HasEnoughRage",
                                                      RVA_SLOT_HAS_ENOUGH_RAGE, 0xe92d4c10u, 0xe28db008u,
                                                      (uintptr_t)hook_slot_has_enough_rage,
                                                      (uintptr_t *)&g_orig_slot_has_enough_rage);
        g_combat_skills_installed += install_arm_hook(mod, "SkillController._MecanimPreUpdate",
                                                      RVA_SKILL_MECANIM_PRE_UPDATE, 0xe92d4ff0u, 0xe28db01cu,
                                                      (uintptr_t)hook_skill_mecanim_pre,
                                                      (uintptr_t *)&g_orig_skill_mecanim_pre);
        g_combat_skills_installed += install_arm_hook(mod, "SkillController._MakeCoolDown",
                                                      RVA_SKILL_MAKE_COOLDOWN, 0xe92d48f0u, 0xe28db010u,
                                                      (uintptr_t)hook_skill_make_cd,
                                                      (uintptr_t *)&g_orig_skill_make_cd);
        g_combat_skills_installed += install_arm_hook(mod, "SkillSlot.Use",
                                                      RVA_SLOT_USE, 0xe92d4c70u, 0xe28db010u,
                                                      (uintptr_t)hook_skill_slot_use,
                                                      (uintptr_t *)&g_orig_skill_slot_use);
        newly += g_combat_skills_installed;
    }

    if (g_enable_one_hit_kill && !g_one_hit_kill_installed) {
        g_one_hit_kill_installed += install_arm_hook(mod, "Hurtable._Hurt",
                                                     RVA_HURTABLE_HURT_INTERNAL, 0xe92d4c70u, 0xe28db010u,
                                                     (uintptr_t)hook_hurtable_hurt,
                                                     (uintptr_t *)&g_orig_hurtable_hurt);
        newly += g_one_hit_kill_installed;
    }

    if (newly > 0) {
        LOGI("[UNLOCK] Installed %d/3 full-version + %d/4 shared-profile + %d/10 progress + %d/11 skills/stats + %d/6 combat-skill + %d/1 ohk hooks (base=0x%08x)",
             g_iap_installed, g_profile_shared_installed, g_prog_installed, g_skills_installed,
             g_combat_skills_installed, g_one_hit_kill_installed, (unsigned)mod->load_addr);
    }
}

void il2cpp_unlock_hooks_install(so_module *mod, int enable_full_version,
                                 int enable_all_progress, int enable_all_skills_stats,
                                 int enable_no_skill_cooldown, int enable_no_skill_energy,
                                 int enable_one_hit_kill) {
    if (!mod || !mod->load_addr) return;
    g_il2cpp_mod  = mod;
    g_il2cpp_base = mod->load_addr;
    g_enable_full_version      = enable_full_version ? 1 : 0;
    g_enable_all_progress      = enable_all_progress ? 1 : 0;
    g_enable_all_skills_stats  = enable_all_skills_stats ? 1 : 0;
    g_enable_no_skill_cooldown = enable_no_skill_cooldown ? 1 : 0;
    g_enable_no_skill_energy   = enable_no_skill_energy ? 1 : 0;
    g_enable_one_hit_kill      = enable_one_hit_kill ? 1 : 0;

    // Always install lightweight passive UserProfile lifecycle hooks so live toggling
    // from the L+R+START menu always has the active UserProfile pointer.
    ensure_hook_groups_installed(mod);
    if (!g_enable_full_version && !g_enable_all_progress && !g_enable_all_skills_stats &&
        !g_enable_no_skill_cooldown && !g_enable_no_skill_energy && !g_enable_one_hit_kill) {
        LOGI("[UNLOCK] Runtime cheats disabled by config (all Trainer toggles OFF)");
    }
}

void il2cpp_unlock_hooks_update(int enable_full_version,
                                int enable_all_progress, int enable_all_skills_stats,
                                int enable_no_skill_cooldown, int enable_no_skill_energy,
                                int enable_one_hit_kill) {
    int prev_skills = g_enable_all_skills_stats;
    g_enable_full_version      = enable_full_version ? 1 : 0;
    g_enable_all_progress      = enable_all_progress ? 1 : 0;
    g_enable_all_skills_stats  = enable_all_skills_stats ? 1 : 0;
    g_enable_no_skill_cooldown = enable_no_skill_cooldown ? 1 : 0;
    g_enable_no_skill_energy   = enable_no_skill_energy ? 1 : 0;
    g_enable_one_hit_kill      = enable_one_hit_kill ? 1 : 0;
    if (!prev_skills && g_enable_all_skills_stats) {
        g_maxed_profile = NULL; // trigger immediate Lv30 + Credits + ARK upgrade on next profile query
    }
    if (g_il2cpp_mod) {
        ensure_hook_groups_installed(g_il2cpp_mod);
    }
    LOGI("[UNLOCK] Runtime flags updated: full_version=%d all_progress=%d all_skills_stats=%d no_skill_cd=%d no_skill_energy=%d one_hit_kill=%d",
         g_enable_full_version, g_enable_all_progress, g_enable_all_skills_stats,
         g_enable_no_skill_cooldown, g_enable_no_skill_energy, g_enable_one_hit_kill);
}
