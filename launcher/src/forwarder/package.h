#pragma once

#include <switch.h>

#define NXRPG_SHORTCUT_CONTENT_COUNT 3

typedef struct {
    u8 *data;
    size_t size;
    size_t cap;
} Buf;

typedef struct {
    Buf buf;
    u8 type;
    u8 hash[SHA256_HASH_SIZE];
} BuiltNca;

typedef struct {
    NcmContentMetaHeader header;
    NcmApplicationMetaExtendedHeader extended;
    NcmContentInfo infos[NXRPG_SHORTCUT_CONTENT_COUNT];
} ShortcutMeta;

typedef struct {
    BuiltNca ncas[NXRPG_SHORTCUT_CONTENT_COUNT];
    NcmContentMetaKey key;
    ShortcutMeta meta;
} ShortcutPackage;

// Empty-initialized package must be freed, including after a partially built result.
Result nxrpg_build_shortcut_package(ShortcutPackage *package);
void nxrpg_free_shortcut_package(ShortcutPackage *package);
