#pragma once

#include <stdint.h>

#define NXRPG_SHORTCUT_LAUNCHER_PATH "sdmc:/switch/nx.rpg/nx.rpg.nro"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NxShortcut_Created,
    NxShortcut_TargetMissing,
    NxShortcut_Conflict,
    NxShortcut_Unavailable,
    NxShortcut_Failed,
    NxShortcut_CleanupIncomplete,
} NxShortcutStatus;

typedef struct {
    NxShortcutStatus status;
    uint32_t code;
    const char *stage;
} NxShortcutResult;

/* Only the app-owned launcher shortcut; never replaces an installed title. */
NxShortcutResult nxrpg_install_home_shortcut(void);

#ifdef __cplusplus
}
#endif
