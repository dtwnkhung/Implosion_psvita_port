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
    RVA_UI_EXTRA_CHECK_EXPERT_LOCKED       = 0x00553b34u,
    RVA_UI_EXTRA_CHECK_PILOT_LOCKED        = 0x00553bd4u,
    RVA_UI_MISSION_GET_FIRST_LOCKED_ID     = 0x00561fc4u,
    RVA_USER_PROFILE_CREATE_INITIAL        = 0x0099b8e8u,
    RVA_USER_PROFILE_ON_DESERIALIZED       = 0x0099bf00u,
    RVA_USER_PROFILE_IS_JONATHAN_UNLOCKED  = 0x0099c174u,
    RVA_USER_PROFILE_INJECT_JONATHAN       = 0x0099c1e0u,
    RVA_USER_PROFILE_IS_WARMECH_UNLOCKED   = 0x0099cae4u,
    RVA_USER_PROFILE_IS_CRIMSON_UNLOCKED   = 0x0099cafcu,
    RVA_USER_PROFILE_INJECT_CRIMSON        = 0x0099ccc4u,
    RVA_USER_PROFILE_GET_IS_EXPERT_MODE_ON = 0x0099d4a4u,
};

typedef uint32_t (*fn_u32_p1_t)(void *self);
typedef uint32_t (*fn_u32_p2_t)(void *self, void *arg);
typedef void (*fn_void_p2_t)(void *self, void *method_info);
typedef void *(*fn_create_initial_profile_t)(void *method_info);
typedef void (*fn_on_deserialized_t)(void *self, uint32_t a1, uint32_t a2, uint32_t a3);

static uintptr_t g_il2cpp_base = 0;
static fn_u32_p1_t g_orig_is_jonathan_unlocked = NULL;
static fn_u32_p1_t g_orig_is_crimson_unlocked  = NULL;
static fn_u32_p2_t g_orig_is_warmech_unlocked  = NULL;
static fn_create_initial_profile_t g_orig_create_initial_profile = NULL;
static fn_on_deserialized_t        g_orig_user_profile_on_deserialized = NULL;

static uint32_t hook_ret_true(void *self) {
    (void)self;
    return 1u;
}

static uint32_t hook_ret_false(void *self) {
    (void)self;
    return 0u;
}

static uint32_t hook_iap_trial_get_is_full_version(uint8_t *self) {
    if (self) self[21] = 1u;
    return 1u;
}

static void hook_iap_trial_awake(uint8_t *self) {
    // Mark Full Version immediately and skip Android BillingClient JNI startup.
    if (self) self[21] = 1u;
}

static int32_t hook_get_first_locked_mission_id(void *self, const uint8_t *records) {
    (void)self;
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

static void ensure_jonathan_injected(void *profile) {
    if (!profile) return;
    if (g_orig_is_jonathan_unlocked && g_orig_is_jonathan_unlocked(profile) == 0u) {
        fn_void_p2_t inject = (fn_void_p2_t)(g_il2cpp_base + RVA_USER_PROFILE_INJECT_JONATHAN);
        inject(profile, NULL);
        LOGI("[UNLOCK] Injected Jonathan warmech into active UserProfile");
    }
}

static void ensure_crimson_injected(void *profile) {
    if (!profile) return;
    if (g_orig_is_crimson_unlocked && g_orig_is_crimson_unlocked(profile) == 0u) {
        fn_void_p2_t inject = (fn_void_p2_t)(g_il2cpp_base + RVA_USER_PROFILE_INJECT_CRIMSON);
        inject(profile, NULL);
        LOGI("[UNLOCK] Injected Crimson warmech into active UserProfile");
    }
}

static uint32_t hook_is_jonathan_unlocked(void *profile) {
    ensure_jonathan_injected(profile);
    return 1u;
}

static uint32_t hook_is_crimson_unlocked(void *profile) {
    ensure_crimson_injected(profile);
    return 1u;
}

static uint32_t hook_is_warmech_unlocked(void *profile, void *warmech_id) {
    if (!profile || !g_orig_is_warmech_unlocked) return 1u;
    if (g_orig_is_warmech_unlocked(profile, warmech_id)) return 1u;
    // Ensure bonus Warmechs (Jonathan/Crimson) are present if UI queries IsWarmechUnlocked directly.
    ensure_jonathan_injected(profile);
    ensure_crimson_injected(profile);
    return g_orig_is_warmech_unlocked(profile, warmech_id);
}

static void *hook_create_initial_profile(void *method_info) {
    void *profile = g_orig_create_initial_profile ? g_orig_create_initial_profile(method_info) : NULL;
    if (profile) {
        ensure_jonathan_injected(profile);
        ensure_crimson_injected(profile);
    }
    return profile;
}

static void hook_user_profile_on_deserialized(void *self, uint32_t a1, uint32_t a2, uint32_t a3) {
    if (g_orig_user_profile_on_deserialized) {
        g_orig_user_profile_on_deserialized(self, a1, a2, a3);
    }
    if (self) {
        ensure_jonathan_injected(self);
        ensure_crimson_injected(self);
    }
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

void il2cpp_unlock_hooks_install(so_module *mod) {
    if (!mod || !mod->load_addr) return;
    g_il2cpp_base = mod->load_addr;

    int installed = 0;
    installed += install_arm_hook(mod, "IAPManager.get_IsFullVersion",
                                  RVA_IAP_GET_IS_FULL_VERSION, 0xe92d4c70u, 0xe28db010u,
                                  (uintptr_t)hook_ret_true, NULL);
    installed += install_arm_hook(mod, "IAPManagerTrial.Awake",
                                  RVA_IAP_TRIAL_AWAKE, 0xe92d4830u, 0xe28db008u,
                                  (uintptr_t)hook_iap_trial_awake, NULL);
    installed += install_arm_hook(mod, "IAPManagerTrial.get_IsFullVersion",
                                  RVA_IAP_TRIAL_GET_IS_FULL_VERSION, 0xe5d00015u, 0xe12fff1eu,
                                  (uintptr_t)hook_iap_trial_get_is_full_version, NULL);
    installed += install_arm_hook(mod, "GameDataManager.IsChapterUnlocked",
                                  RVA_GAMEDATA_IS_CHAPTER_UNLOCKED, 0xe92d4bf0u, 0xe28db018u,
                                  (uintptr_t)hook_ret_true, NULL);
    installed += install_arm_hook(mod, "GameDataManager._CheckJonathanUnlocked",
                                  RVA_GAMEDATA_CHECK_JONATHAN_UNLOCKED, 0xe92d4c10u, 0xe28db008u,
                                  (uintptr_t)hook_ret_true, NULL);
    installed += install_arm_hook(mod, "UIMissionPresenter._GetFirstLockedMissionID",
                                  RVA_UI_MISSION_GET_FIRST_LOCKED_ID, 0xe92d4df0u, 0xe28db018u,
                                  (uintptr_t)hook_get_first_locked_mission_id, NULL);
    installed += install_arm_hook(mod, "UIExtraPresenter.CheckExpertLocked",
                                  RVA_UI_EXTRA_CHECK_EXPERT_LOCKED, 0xe92d4c10u, 0xe28db008u,
                                  (uintptr_t)hook_ret_false, NULL);
    installed += install_arm_hook(mod, "UIExtraPresenter.CheckPilotLocked",
                                  RVA_UI_EXTRA_CHECK_PILOT_LOCKED, 0xe92d4c10u, 0xe28db008u,
                                  (uintptr_t)hook_ret_false, NULL);
    installed += install_arm_hook(mod, "UserProfile.IsJonathanUnlocked",
                                  RVA_USER_PROFILE_IS_JONATHAN_UNLOCKED, 0xe92d4c10u, 0xe28db008u,
                                  (uintptr_t)hook_is_jonathan_unlocked, (uintptr_t *)&g_orig_is_jonathan_unlocked);
    installed += install_arm_hook(mod, "UserProfile.IsCrimsonUnlocked",
                                  RVA_USER_PROFILE_IS_CRIMSON_UNLOCKED, 0xe92d4c10u, 0xe28db008u,
                                  (uintptr_t)hook_is_crimson_unlocked, (uintptr_t *)&g_orig_is_crimson_unlocked);
    installed += install_arm_hook(mod, "UserProfile.IsWarmechUnlocked",
                                  RVA_USER_PROFILE_IS_WARMECH_UNLOCKED, 0xe92d4800u, 0xe1a0b00du,
                                  (uintptr_t)hook_is_warmech_unlocked, (uintptr_t *)&g_orig_is_warmech_unlocked);
    installed += install_arm_hook(mod, "UserProfile.CreateInitialProfile",
                                  RVA_USER_PROFILE_CREATE_INITIAL, 0xe92d4df0u, 0xe28db018u,
                                  (uintptr_t)hook_create_initial_profile, (uintptr_t *)&g_orig_create_initial_profile);
    installed += install_arm_hook(mod, "UserProfile.OnDeserializedMethod",
                                  RVA_USER_PROFILE_ON_DESERIALIZED, 0xe92d4830u, 0xe28db008u,
                                  (uintptr_t)hook_user_profile_on_deserialized, (uintptr_t *)&g_orig_user_profile_on_deserialized);
    installed += install_arm_hook(mod, "UserProfile.get_IsExpertModeOn",
                                  RVA_USER_PROFILE_GET_IS_EXPERT_MODE_ON, 0xe92d4c10u, 0xe28db008u,
                                  (uintptr_t)hook_ret_true, NULL);
    installed += install_arm_hook(mod, "UITitleScreenPresenter._PasssedFirstMission",
                                  RVA_UITITLE_PASSED_FIRST_MISSION, 0xe92d4bf0u, 0xe28db018u,
                                  (uintptr_t)hook_ret_true, NULL);

    LOGI("[UNLOCK] Installed %d/15 runtime full-version & all-stage unlock hooks (base=0x%08x)",
         installed, (unsigned)mod->load_addr);
}
