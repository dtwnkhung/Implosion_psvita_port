#include "reimpl/prefs_store.h"
#include "reimpl/egl_shim.h"
#include "reimpl/logger.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define PREFS_PATH DATA_PATH "files/playerprefs.ini"
#define MAX_PREFS  256

typedef struct {
    int  used;
    char type; // 'i', 'f', 'b', 's'
    char key[128];
    char val[256];
} PrefEntry;

static PrefEntry g_prefs[MAX_PREFS];
static int g_prefs_loaded = 0;

static int find_entry(const char *key) {
    if (!key) return -1;
    for (int i = 0; i < MAX_PREFS; i++) {
        if (g_prefs[i].used && strcmp(g_prefs[i].key, key) == 0) return i;
    }
    return -1;
}

static int alloc_entry(const char *key) {
    int idx = find_entry(key);
    if (idx >= 0) return idx;
    for (int i = 0; i < MAX_PREFS; i++) {
        if (!g_prefs[i].used) {
            g_prefs[i].used = 1;
            snprintf(g_prefs[i].key, sizeof(g_prefs[i].key), "%s", key);
            return i;
        }
    }
    return -1;
}

void prefs_store_load(void) {
    if (g_prefs_loaded) return;
    g_prefs_loaded = 1;
    FILE *f = fopen(PREFS_PATH, "rb");
    if (f) {
        char line[512];
        int count = 0;
        while (fgets(line, sizeof(line), f)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
            if (len < 3 || line[1] != '|') continue;
            char type = line[0];
            char *eq = strchr(line + 2, '=');
            if (!eq) continue;
            *eq = '\0';
            int idx = alloc_entry(line + 2);
            if (idx >= 0) {
                g_prefs[idx].type = type;
                snprintf(g_prefs[idx].val, sizeof(g_prefs[idx].val), "%s", eq + 1);
                count++;
            }
        }
        fclose(f);
        LOGI("[SAVE] Loaded %d PlayerPrefs entries from %s", count, PREFS_PATH);
    }
    // Sync Unity's saved Screenmanager resolution with egl_shim's active display resolution
    // so upgrading from a scaled build (e.g. 720x408) or Low RT (628x356) to native 960x544 applies cleanly.
    int synced = 0;
    {
        int dw = egl_shim_get_display_width();
        int dh = egl_shim_get_display_height();
        int wi = find_entry("Screenmanager Resolution Width");
        int hi = find_entry("Screenmanager Resolution Height");
        if (wi >= 0 && atoi(g_prefs[wi].val) != dw) {
            snprintf(g_prefs[wi].val, sizeof(g_prefs[wi].val), "%d", dw);
            LOGI("[QUALITY] Synced Screenmanager Resolution Width -> %d", dw);
            synced = 1;
        }
        if (hi >= 0 && atoi(g_prefs[hi].val) != dh) {
            snprintf(g_prefs[hi].val, sizeof(g_prefs[hi].val), "%d", dh);
            LOGI("[QUALITY] Synced Screenmanager Resolution Height -> %d", dh);
            synced = 1;
        }
    }
    // One-time M11 migration: M8-M10 seeded QUALITY_SETTINGS=0 (Low, 628x356 RT) on Vita.
    // Restore Medium (1 -> full 960x544 panel resolution) once per upgrade while still
    // honoring any subsequent user change inside OPTIONS.
    int qi = find_entry("QUALITY_SETTINGS");
    if (find_entry("IMPL_M11_QUALITY_RESET") < 0) {
        int mi = alloc_entry("IMPL_M11_QUALITY_RESET");
        if (mi >= 0) {
            g_prefs[mi].type = 'i';
            snprintf(g_prefs[mi].val, sizeof(g_prefs[mi].val), "1");
        }
        if (qi < 0 || atoi(g_prefs[qi].val) == 0) {
            int idx = (qi >= 0) ? qi : alloc_entry("QUALITY_SETTINGS");
            if (idx >= 0) {
                g_prefs[idx].type = 'i';
                snprintf(g_prefs[idx].val, sizeof(g_prefs[idx].val), "1");
                LOGI("[QUALITY] %s QUALITY_SETTINGS=1 (Medium) for native Vita resolution",
                     (qi >= 0) ? "Upgraded M8/M10 Low->" : "Seeded default");
                synced = 1;
            }
        }
    } else if (qi < 0) {
        int idx = alloc_entry("QUALITY_SETTINGS");
        if (idx >= 0) {
            g_prefs[idx].type = 'i';
            snprintf(g_prefs[idx].val, sizeof(g_prefs[idx].val), "1");
            LOGI("[QUALITY] Seeded default QUALITY_SETTINGS=1 (Medium) for native Vita resolution");
            synced = 1;
        }
    }
    if (synced) {
        prefs_store_save();
    }
}

void prefs_store_save(void) {
    mkdir(DATA_PATH "files", 0777);
    FILE *f = fopen(PREFS_PATH, "wb");
    if (!f) {
        LOGW("[SAVE] Failed to open %s for writing", PREFS_PATH);
        return;
    }
    int count = 0;
    for (int i = 0; i < MAX_PREFS; i++) {
        if (g_prefs[i].used) {
            fprintf(f, "%c|%s=%s\n", g_prefs[i].type, g_prefs[i].key, g_prefs[i].val);
            count++;
        }
    }
    fclose(f);
    LOGI("[SAVE] Persisted %d PlayerPrefs entries to %s", count, PREFS_PATH);
}

int prefs_store_contains(const char *key) {
    prefs_store_load();
    return find_entry(key) >= 0;
}

void prefs_store_remove(const char *key) {
    prefs_store_load();
    int idx = find_entry(key);
    if (idx >= 0) g_prefs[idx].used = 0;
}

void prefs_store_clear(void) {
    memset(g_prefs, 0, sizeof(g_prefs));
    g_prefs_loaded = 1;
}

int prefs_store_get_int(const char *key, int def_val) {
    prefs_store_load();
    int idx = find_entry(key);
    int res = (idx >= 0) ? atoi(g_prefs[idx].val) : def_val;
    if (key && strcmp(key, "QUALITY_SETTINGS") == 0) {
        LOGI("[QUALITY] PlayerPrefs.GetInt(\"QUALITY_SETTINGS\", def=%d) -> %d (%s, %s)",
             def_val, res, (res == 0) ? "Low" : (res == 1 ? "Medium" : "High"),
             (idx >= 0) ? "saved" : "default");
    }
    return res;
}

float prefs_store_get_float(const char *key, float def_val) {
    prefs_store_load();
    int idx = find_entry(key);
    return (idx >= 0) ? (float)atof(g_prefs[idx].val) : def_val;
}

int prefs_store_get_bool(const char *key, int def_val) {
    prefs_store_load();
    int idx = find_entry(key);
    return (idx >= 0) ? (atoi(g_prefs[idx].val) != 0) : def_val;
}

const char *prefs_store_get_string(const char *key, const char *def_val) {
    prefs_store_load();
    int idx = find_entry(key);
    return (idx >= 0) ? g_prefs[idx].val : def_val;
}

void prefs_store_put_int(const char *key, int val) {
    prefs_store_load();
    int idx = alloc_entry(key);
    if (idx >= 0) {
        g_prefs[idx].type = 'i';
        snprintf(g_prefs[idx].val, sizeof(g_prefs[idx].val), "%d", val);
        if (key && strcmp(key, "QUALITY_SETTINGS") == 0) {
            LOGI("[QUALITY] PlayerPrefs.SetInt(\"QUALITY_SETTINGS\", %d -> %s)",
                 val, (val == 0) ? "Low" : (val == 1 ? "Medium" : "High"));
        }
    }
}

void prefs_store_put_float(const char *key, float val) {
    prefs_store_load();
    int idx = alloc_entry(key);
    if (idx >= 0) {
        g_prefs[idx].type = 'f';
        snprintf(g_prefs[idx].val, sizeof(g_prefs[idx].val), "%.6g", (double)val);
    }
}

void prefs_store_put_bool(const char *key, int val) {
    prefs_store_load();
    int idx = alloc_entry(key);
    if (idx >= 0) {
        g_prefs[idx].type = 'b';
        snprintf(g_prefs[idx].val, sizeof(g_prefs[idx].val), "%d", val ? 1 : 0);
    }
}

void prefs_store_put_string(const char *key, const char *val) {
    prefs_store_load();
    int idx = alloc_entry(key);
    if (idx >= 0) {
        g_prefs[idx].type = 's';
        snprintf(g_prefs[idx].val, sizeof(g_prefs[idx].val), "%s", val ? val : "");
    }
}
