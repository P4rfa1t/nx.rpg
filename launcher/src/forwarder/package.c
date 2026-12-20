/* Container encoding adapted from nx.renpy (MIT), cea9f29; see LICENSE.rpynx.
 * Builds only nx.rpg content; no external image parser or ticket data. */
#include "package.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shortcut_assets.h"

#define NCA3_MAGIC                    0x3341434Eu /* "NCA3" */
#define PFS0_MAGIC                    0x30534650u /* "PFS0" */
#define IVFC_MAGIC                    0x43465649u /* "IVFC" */

#define NCA_SECTOR_SIZE               0x200u
#define IVFC_MAX_LEVEL                6
#define IVFC_HASH_BLOCK_SIZE          0x4000u
#define PFS0_EXEFS_HASH_BLOCK_SIZE    0x10000u
#define PFS0_META_HASH_BLOCK_SIZE     0x1000u
#define PFS0_PADDING_SIZE             0x200u
#define ROMFS_ENTRY_EMPTY             0xFFFFFFFFu
#define ROMFS_FILEPARTITION_OFS       0x200u
enum {
    NCA_CONTENT_PROGRAM = 0,
    NCA_CONTENT_META    = 1,
    NCA_CONTENT_CONTROL = 2,
};

enum {
    NCA_FS_ROMFS = 0,
    NCA_FS_PFS0  = 1,
};

enum {
    NCA_HASH_SHA256    = 2,
    NCA_HASH_INTEGRITY = 3,
};

enum {
    NCA_CRYPT_NONE = 1,
};

static const u8 HEADER_KEK_SRC[0x10] = {
    0x1F, 0x12, 0x91, 0x3A, 0x4A, 0xCB, 0xF0, 0x0D,
    0x4C, 0xDE, 0x3A, 0xF6, 0xD5, 0x23, 0x88, 0x2A,
};

static const u8 HEADER_KEY_SRC[0x20] = {
    0x5A, 0x3E, 0xD8, 0x4F, 0xDE, 0xC0, 0xD8, 0x26,
    0x31, 0xF7, 0xE2, 0x5D, 0x19, 0x7B, 0xF5, 0xD0,
    0x1C, 0x9B, 0x7B, 0xFA, 0xF6, 0x28, 0x18, 0x3D,
    0x71, 0xF6, 0x4D, 0x73, 0xF1, 0x50, 0xB9, 0xD2,
};

/* ------------------------------------------------------------------ structs */

typedef struct {
    u32 media_start_offset;
    u32 media_end_offset;
    u8 _0x8[0x4];
    u8 _0xC[0x4];
} NcaSectionTableEntry;

typedef struct {
    u64 offset;
    u64 size;
} NcaLayerRegion;

typedef struct {
    u8 master_hash[0x20];
    u32 block_size;
    u32 layer_count;
    NcaLayerRegion hash_layer;
    NcaLayerRegion pfs0_layer;
    NcaLayerRegion unused_layers[3];
    u8 _0x78[0x80];
} NcaHierarchicalSha256Data;
_Static_assert(sizeof(NcaHierarchicalSha256Data) == 0xF8, "NcaHierarchicalSha256Data size");

#pragma pack(push, 1)
typedef struct {
    u64 logical_offset;
    u64 hash_data_size;
    u32 block_size;
    u32 reserved;
} NcaIntegrityLevelInfo;
#pragma pack(pop)

typedef struct {
    u32 max_layers;
    NcaIntegrityLevelInfo levels[6];
    u8 signature_salt[0x20];
} NcaInfoLevelHash;

typedef struct {
    u32 magic;
    u32 version;
    u32 master_hash_size;
    NcaInfoLevelHash info_level_hash;
    u8 master_hash[0x20];
    u8 _0xE0[0x18];
} NcaIntegrityMetaInfo;
_Static_assert(sizeof(NcaIntegrityMetaInfo) == 0xF8, "NcaIntegrityMetaInfo size");

typedef struct {
    u16 version;
    u8 fs_type;
    u8 hash_type;
    u8 encryption_type;
    u8 metadata_hash_type;
    u8 _0x6[2];
    union {
        NcaHierarchicalSha256Data sha256;
        NcaIntegrityMetaInfo integrity;
    } hash_data;
    u8 _0x100[0x100];
} NcaFsHeader;
_Static_assert(sizeof(NcaFsHeader) == 0x200, "NcaFsHeader size");

typedef struct {
    u8 rsa_fixed_key[0x100];
    u8 rsa_npdm[0x100];
    u32 magic;
    u8 distribution_type;
    u8 content_type;
    u8 old_key_gen;
    u8 kaek_index;
    u64 size;
    u64 program_id;
    u32 context_id;
    u32 sdk_version;
    u8 key_gen;
    u8 sig_key_gen;
    u8 _0x222[0xE];
    FsRightsId rights_id;
    NcaSectionTableEntry fs_table[4];
    u8 fs_header_hash[4][0x20];
    u8 key_area[4][0x10];
    u8 _0x340[0xC0];
    NcaFsHeader fs_header[4];
} NcaHeader;
_Static_assert(sizeof(NcaHeader) == 0xC00, "NcaHeader size");

typedef struct {
    u32 magic;
    u32 total_files;
    u32 string_table_size;
    u32 padding;
} Pfs0Header;

typedef struct {
    u64 data_offset;
    u64 data_size;
    u32 name_offset;
    u32 padding;
} Pfs0FileEntry;
typedef struct {
    u64 title_id;
    u32 title_version;
    u8 meta_type;
    u8 _0xD;
    NcmContentMetaHeader meta_header;
    u8 install_type;
    u8 _0x17;
    u32 required_sys_version;
    u8 _0x1C[4];
} CnmtHeader;
_Static_assert(sizeof(CnmtHeader) == 0x20, "CnmtHeader size");

typedef struct {
    const char *name;
    const u8 *data;
    size_t size;
} FileItem;

/* ----------------------------------------------------------- buffer helpers */

static bool buf_grow(Buf *b, size_t need)
{
    if (need <= b->cap)
        return true;
    size_t cap = b->cap ? b->cap : 4096u;
    while (cap < need) {
        if (cap > (size_t)-1 / 2)
            return false;
        cap *= 2u;
    }
    u8 *p = realloc(b->data, cap);
    if (!p)
        return false;
    b->data = p;
    b->cap = cap;
    return true;
}

static bool buf_write_at(Buf *b, size_t off, const void *src, size_t n)
{
    if (!buf_grow(b, off + n))
        return false;
    if (off > b->size)
        memset(b->data + b->size, 0, off - b->size);
    if (n)
        memcpy(b->data + off, src, n);
    if (off + n > b->size)
        b->size = off + n;
    return true;
}

static bool buf_write(Buf *b, const void *src, size_t n)
{
    return buf_write_at(b, b->size, src, n);
}

static bool buf_zero(Buf *b, size_t n)
{
    if (!n)
        return true;
    size_t off = b->size;
    if (!buf_grow(b, off + n))
        return false;
    memset(b->data + off, 0, n);
    b->size = off + n;
    return true;
}

static size_t buf_pad(Buf *b, size_t align, bool always_pad)
{
    size_t rem = b->size % align;
    size_t pad = rem ? (align - rem) : (always_pad ? align : 0);
    return buf_zero(b, pad) ? pad : (size_t)-1;
}

static void buf_free(Buf *b)
{
    free(b->data);
    b->data = NULL;
    b->size = b->cap = 0;
}
/* -------------------------------------------------------- PFS0 / RomFS / NCA */

static bool build_pfs0(const FileItem *items, size_t count, Buf *out)
{
    Pfs0FileEntry *ft = calloc(count, sizeof *ft);
    Buf str = { 0 };
    if (!ft)
        return false;

    u64 data_off = 0;
    for (size_t i = 0; i < count; i++) {
        size_t nlen = strlen(items[i].name) + 1;
        ft[i].data_offset = data_off;
        ft[i].data_size = items[i].size;
        ft[i].name_offset = (u32)str.size;
        if (!buf_write(&str, items[i].name, nlen)) {
            free(ft);
            buf_free(&str);
            return false;
        }
        data_off += items[i].size;
    }
    if (buf_pad(&str, 0x20, false) == (size_t)-1) {
        free(ft);
        buf_free(&str);
        return false;
    }

    Pfs0Header hdr = {
        .magic = PFS0_MAGIC,
        .total_files = (u32)count,
        .string_table_size = (u32)str.size,
    };
    bool ok = buf_write(out, &hdr, sizeof hdr) &&
              buf_write(out, ft, sizeof *ft * count) &&
              buf_write(out, str.data, str.size);
    for (size_t i = 0; ok && i < count; i++)
        ok = buf_write(out, items[i].data, items[i].size);

    free(ft);
    buf_free(&str);
    return ok;
}

static size_t align_sz(size_t v, size_t a) { return (v + (a - 1u)) & ~(a - 1u); }

static u32 romfs_hash_count(u32 n)
{
    if (n < 3)
        return 3;
    if (n < 19)
        return n | 1u;
    while (n % 2 == 0 || n % 3 == 0 || n % 5 == 0 || n % 7 == 0 ||
           n % 11 == 0 || n % 13 == 0 || n % 17 == 0)
        n++;
    return n;
}

static u32 calc_romfs_hash(u32 parent, const u8 *name, size_t len)
{
    u32 h = parent ^ 123456789u;
    for (size_t i = 0; i < len; i++) {
        h = (h >> 5) | (h << 27);
        h ^= name[i];
    }
    return h;
}

/* Build flat root-level RomFS padded to IVFC_HASH_BLOCK_SIZE; writes logical size
 * (unpadded) to `*out_logical_size`. Item names start with '/' (skipped in table). */
static bool build_romfs(const FileItem *items, size_t count, Buf *out, u64 *out_logical_size)
{
    u32 dir_hash_n = romfs_hash_count(1);
    u32 file_hash_n = romfs_hash_count((u32)count);
    u32 *dir_hash = malloc(dir_hash_n * sizeof(u32));
    u32 *file_hash = malloc(file_hash_n * sizeof(u32));
    size_t file_table_size = 0;
    size_t *file_off = calloc(count, sizeof(size_t));
    size_t *entry_off = calloc(count, sizeof(size_t));
    if (!dir_hash || !file_hash || !file_off || !entry_off) {
        free(dir_hash);
        free(file_hash);
        free(file_off);
        free(entry_off);
        return false;
    }
    for (u32 i = 0; i < dir_hash_n; i++) dir_hash[i] = ROMFS_ENTRY_EMPTY;
    for (u32 i = 0; i < file_hash_n; i++) file_hash[i] = ROMFS_ENTRY_EMPTY;

    size_t file_part_size = 0;
    for (size_t i = 0; i < count; i++) {
        const char *fname = items[i].name[0] == '/' ? items[i].name + 1 : items[i].name;
        size_t nlen = strlen(fname);
        file_part_size = align_sz(file_part_size, 0x10);
        file_off[i] = file_part_size;
        file_part_size += items[i].size;
        entry_off[i] = file_table_size;
        file_table_size += sizeof(romfs_file) + align_sz(nlen, 4);
    }

    size_t dir_table_size = sizeof(romfs_dir);
    u8 *dir_table = calloc(1, dir_table_size);
    u8 *file_table = calloc(1, file_table_size ? file_table_size : 4);
    if (!dir_table || !file_table) {
        free(dir_hash);
        free(file_hash);
        free(file_off);
        free(entry_off);
        free(dir_table);
        free(file_table);
        return false;
    }

    /* Populate file table matching Sphaira's reverse-linked insertion order. */
    for (size_t i = 0; i < count; i++) {
        const char *fname = items[i].name[0] == '/' ? items[i].name + 1 : items[i].name;
        size_t nlen = strlen(fname);
        const u32 h = calc_romfs_hash(0, (const u8 *)fname, nlen) % file_hash_n;
        const romfs_file entry = {
            .sibling = i == 0 ? ROMFS_ENTRY_EMPTY : (u32)entry_off[i - 1],
            .dataOff = file_off[i],
            .dataSize = items[i].size,
            .nextHash = file_hash[h],
            .nameLen = (u32)nlen,
        };
        file_hash[h] = (u32)entry_off[i];
        // RomFS records are only 4-byte aligned, but romfs_file contains u64s.
        memcpy(file_table + entry_off[i], &entry, sizeof entry);
        memcpy(file_table + entry_off[i] + sizeof entry, fname, nlen);
    }

    romfs_dir *root = (romfs_dir *)dir_table;
    root->parent = 0;
    root->sibling = ROMFS_ENTRY_EMPTY;
    root->childDir = ROMFS_ENTRY_EMPTY;
    root->childFile = count ? (u32)entry_off[count - 1] : ROMFS_ENTRY_EMPTY;
    u32 dh = calc_romfs_hash(0, NULL, 0);
    root->nextHash = dir_hash[dh % dir_hash_n];
    dir_hash[dh % dir_hash_n] = 0;
    root->nameLen = 0;

    romfs_header rh = { 0 };
    rh.headerSize = sizeof rh;
    rh.dirHashTableSize = (u64)dir_hash_n * 4u;
    rh.dirTableSize = dir_table_size;
    rh.fileHashTableSize = (u64)file_hash_n * 4u;
    rh.fileTableSize = file_table_size;
    rh.fileDataOff = ROMFS_FILEPARTITION_OFS;
    rh.dirHashTableOff = align_sz(file_part_size + ROMFS_FILEPARTITION_OFS, 4);
    rh.dirTableOff = rh.dirHashTableOff + rh.dirHashTableSize;
    rh.fileHashTableOff = rh.dirTableOff + rh.dirTableSize;
    rh.fileTableOff = rh.fileHashTableOff + rh.fileHashTableSize;

    bool ok = buf_write(out, &rh, sizeof rh);
    for (size_t i = 0; ok && i < count; i++)
        ok = buf_write_at(out, file_off[i] + ROMFS_FILEPARTITION_OFS, items[i].data, items[i].size);
    if (ok && rh.dirHashTableOff > out->size)
        ok = buf_zero(out, (size_t)(rh.dirHashTableOff - out->size));
    if (ok) {
        ok = buf_write(out, dir_hash, (size_t)rh.dirHashTableSize) &&
             buf_write(out, dir_table, dir_table_size) &&
             buf_write(out, file_hash, (size_t)rh.fileHashTableSize) &&
             buf_write(out, file_table, file_table_size);
    }
    *out_logical_size = (u64)out->size;
    if (ok && buf_pad(out, IVFC_HASH_BLOCK_SIZE, true) == (size_t)-1)
        ok = false;

    free(dir_hash);
    free(file_hash);
    free(file_off);
    free(entry_off);
    free(dir_table);
    free(file_table);
    return ok;
}

static bool build_ivfc_level(const Buf *src, Buf *dst)
{
    u8 hash[SHA256_HASH_SIZE];
    for (size_t i = 0; i < src->size; i += IVFC_HASH_BLOCK_SIZE) {
        size_t chunk = src->size - i;
        if (chunk > IVFC_HASH_BLOCK_SIZE)
            chunk = IVFC_HASH_BLOCK_SIZE;
        sha256CalculateHash(hash, src->data + i, chunk);
        if (!buf_write(dst, hash, sizeof hash))
            return false;
    }
    return buf_pad(dst, IVFC_HASH_BLOCK_SIZE, true) != (size_t)-1;
}

static bool write_nca_pfs0(NcaHeader *hdr, u8 idx, const FileItem *items, size_t count, u32 block_size, Buf *nca)
{
    Buf pfs0 = { 0 }, htab = { 0 };
    if (!build_pfs0(items, count, &pfs0)) {
        buf_free(&pfs0);
        return false;
    }
    u8 hash[SHA256_HASH_SIZE];
    for (size_t i = 0; i < pfs0.size; i += block_size) {
        size_t chunk = pfs0.size - i;
        if (chunk > block_size)
            chunk = block_size;
        sha256CalculateHash(hash, pfs0.data + i, chunk);
        if (!buf_write(&htab, hash, sizeof hash)) {
            buf_free(&pfs0);
            buf_free(&htab);
            return false;
        }
    }
    u8 master_hash[SHA256_HASH_SIZE];
    sha256CalculateHash(master_hash, htab.data, htab.size);

    size_t sec_start = (idx == 0) ? sizeof(NcaHeader) : (size_t)hdr->fs_table[idx - 1].media_end_offset * NCA_SECTOR_SIZE;
    bool ok = buf_write(nca, htab.data, htab.size);
    size_t pad = ok ? buf_pad(nca, PFS0_PADDING_SIZE, true) : (size_t)-1;
    if (!ok || pad == (size_t)-1 || !buf_write(nca, pfs0.data, pfs0.size) ||
        buf_pad(nca, NCA_SECTOR_SIZE, true) == (size_t)-1) {
        buf_free(&pfs0);
        buf_free(&htab);
        return false;
    }

    hdr->fs_table[idx].media_start_offset = (u32)(sec_start / NCA_SECTOR_SIZE);
    hdr->fs_table[idx].media_end_offset = (u32)(nca->size / NCA_SECTOR_SIZE);
    hdr->fs_table[idx]._0x8[0] = 1;

    NcaFsHeader *fs = &hdr->fs_header[idx];
    fs->version = 2;
    fs->fs_type = NCA_FS_PFS0;
    fs->hash_type = NCA_HASH_SHA256;
    fs->encryption_type = NCA_CRYPT_NONE;
    fs->hash_data.sha256.block_size = block_size;
    fs->hash_data.sha256.layer_count = 2;
    fs->hash_data.sha256.hash_layer.offset = 0;
    fs->hash_data.sha256.hash_layer.size = htab.size;
    fs->hash_data.sha256.pfs0_layer.offset = htab.size + pad;
    fs->hash_data.sha256.pfs0_layer.size = pfs0.size;
    memcpy(fs->hash_data.sha256.master_hash, master_hash, SHA256_HASH_SIZE);
    sha256CalculateHash(hdr->fs_header_hash[idx], fs, sizeof *fs);

    buf_free(&pfs0);
    buf_free(&htab);
    return true;
}

static bool write_nca_romfs(NcaHeader *hdr, u8 idx, const FileItem *items, size_t count, Buf *nca)
{
    Buf ivfc[IVFC_MAX_LEVEL] = { 0 };
    u64 logical_size = 0;
    bool ok = build_romfs(items, count, &ivfc[5], &logical_size);
    NcaFsHeader *fs = &hdr->fs_header[idx];
    NcaInfoLevelHash *ilh = &fs->hash_data.integrity.info_level_hash;
    ilh->levels[5].hash_data_size = logical_size;
    ilh->levels[5].block_size = 0x0E; /* log2(0x4000) */

    for (int b = 4; ok && b >= 0; b--) {
        ok = build_ivfc_level(&ivfc[b + 1], &ivfc[b]);
        ilh->levels[b].hash_data_size = ivfc[b].size;
        ilh->levels[b].block_size = 0x0E;
    }
    ilh->levels[0].logical_offset = 0;
    for (int l = 1; l <= 5; l++)
        ilh->levels[l].logical_offset = ilh->levels[l - 1].logical_offset + ilh->levels[l - 1].hash_data_size;

    size_t sec_start = (idx == 0) ? sizeof(NcaHeader) : (size_t)hdr->fs_table[idx - 1].media_end_offset * NCA_SECTOR_SIZE;
    for (int l = 0; ok && l < IVFC_MAX_LEVEL; l++)
        ok = buf_write(nca, ivfc[l].data, ivfc[l].size);
    if (ok && buf_pad(nca, NCA_SECTOR_SIZE, true) == (size_t)-1)
        ok = false;

    if (ok) {
        sha256CalculateHash(fs->hash_data.integrity.master_hash, ivfc[0].data, ivfc[0].size);
        hdr->fs_table[idx].media_start_offset = (u32)(sec_start / NCA_SECTOR_SIZE);
        hdr->fs_table[idx].media_end_offset = (u32)(nca->size / NCA_SECTOR_SIZE);
        hdr->fs_table[idx]._0x8[0] = 1;

        fs->version = 2;
        fs->fs_type = NCA_FS_ROMFS;
        fs->hash_type = NCA_HASH_INTEGRITY;
        fs->encryption_type = NCA_CRYPT_NONE;
        fs->hash_data.integrity.magic = IVFC_MAGIC;
        fs->hash_data.integrity.version = 0x20000;
        fs->hash_data.integrity.master_hash_size = SHA256_HASH_SIZE;
        ilh->max_layers = 7;
        sha256CalculateHash(hdr->fs_header_hash[idx], fs, sizeof *fs);
    }

    for (int l = 0; l < IVFC_MAX_LEVEL; l++)
        buf_free(&ivfc[l]);
    return ok;
}

static bool finalize_nca(NcaHeader *hdr, u64 tid, u8 content_type, const u8 header_key[0x20], BuiltNca *out)
{
    hdr->magic = NCA3_MAGIC;
    hdr->distribution_type = 0;
    hdr->content_type = content_type;
    hdr->program_id = tid;
    hdr->sdk_version = 0x000C1100;
    hdr->size = out->buf.size;

    u8 encrypted[sizeof(NcaHeader)];
    Aes128XtsContext ctx;
    aes128XtsContextCreate(&ctx, header_key, header_key + 0x10, true);
    for (u64 sector = 0; sector < sizeof(NcaHeader) / NCA_SECTOR_SIZE; sector++) {
        size_t pos = (size_t)sector * NCA_SECTOR_SIZE;
        aes128XtsContextResetSector(&ctx, sector, true);
        aes128XtsEncrypt(&ctx, encrypted + pos, (const u8 *)hdr + pos, NCA_SECTOR_SIZE);
    }
    if (!buf_write_at(&out->buf, 0, encrypted, sizeof encrypted))
        return false;
    sha256CalculateHash(out->hash, out->buf.data, out->buf.size);
    return true;
}

static void clear_secret(void *ptr, size_t size)
{
    volatile u8 *bytes = ptr;
    while (size--) *bytes++ = 0;
}

static bool build_package(ShortcutPackage *package, const u8 header_key[0x20])
{
    const u64 tid = NXRPG_SHORTCUT_TITLE_ID;
    BuiltNca *program = &package->ncas[0];
    BuiltNca *control = &package->ncas[1];
    BuiltNca *meta = &package->ncas[2];
    {
        NcaHeader hdr = { 0 };
        const FileItem exefs[] = {
            { "main", shortcut_main, sizeof shortcut_main },
            { "main.npdm", shortcut_npdm, sizeof shortcut_npdm },
        };
        const FileItem notices[] = {
            { "/LICENSE.rpynx", rpynx_license, sizeof rpynx_license },
            { "/LICENSE.nx-hbloader", hbloader_license, sizeof hbloader_license },
        };
        program->type = NcmContentType_Program;
        if (!buf_zero(&program->buf, sizeof hdr) ||
            !write_nca_pfs0(&hdr, 0, exefs, 2, PFS0_EXEFS_HASH_BLOCK_SIZE, &program->buf) ||
            !write_nca_romfs(&hdr, 1, notices, 2, &program->buf) ||
            !finalize_nca(&hdr, tid, NCA_CONTENT_PROGRAM, header_key, program)) return false;
    }
    {
        NcaHeader hdr = { 0 };
        NacpStruct nacp = { 0 };
        snprintf(nacp.lang[0].name, sizeof nacp.lang[0].name, "nx.rpg");
        snprintf(nacp.lang[0].author, sizeof nacp.lang[0].author, "nx.rpg contributors");
        snprintf(nacp.display_version, sizeof nacp.display_version, "%s", NXRPG_BUILD_VERSION);
        nacp.supported_language_flag = BIT(0);
        nacp.presence_group_id = tid;
        nacp.save_data_owner_id = tid;
        nacp.add_on_content_base_id = tid + 0x1000u;
        memset(nacp.rating_age, 0xFF, sizeof nacp.rating_age);
        const FileItem romfs[] = {
            { "/control.nacp", (const u8 *)&nacp, sizeof nacp },
            { "/icon_AmericanEnglish.dat", shortcut_icon, sizeof shortcut_icon },
        };
        control->type = NcmContentType_Control;
        if (!buf_zero(&control->buf, sizeof hdr) ||
            !write_nca_romfs(&hdr, 0, romfs, 2, &control->buf) ||
            !finalize_nca(&hdr, tid, NCA_CONTENT_CONTROL, header_key, control)) return false;
    }
    NcmPackagedContentInfo infos[2] = { 0 };
    for (unsigned i = 0; i < 2; ++i) {
        const BuiltNca *item = &package->ncas[i];
        memcpy(infos[i].hash, item->hash, sizeof infos[i].hash);
        memcpy(&infos[i].info.content_id, item->hash, sizeof(NcmContentId));
        infos[i].info.content_type = item->type;
        ncmU64ToContentInfoSize(item->buf.size, &infos[i].info);
    }
    const CnmtHeader cnmt_header = {
        .title_id = tid,
        .meta_type = NcmContentMetaType_Application,
        .meta_header = {
            .extended_header_size = sizeof(NcmApplicationMetaExtendedHeader),
            .content_count = 2,
            .storage_id = NcmStorageId_SdCard,
        },
        .install_type = NcmContentInstallType_Full,
    };
    const NcmApplicationMetaExtendedHeader extended = { .patch_id = tid | 0x800u };
    Buf cnmt = { 0 };
    bool ok = buf_write(&cnmt, &cnmt_header, sizeof cnmt_header) &&
              buf_write(&cnmt, &extended, sizeof extended) &&
              buf_write(&cnmt, infos, sizeof infos);
    if (ok) {
        u8 digest[SHA256_HASH_SIZE];
        sha256CalculateHash(digest, cnmt.data, cnmt.size);
        ok = buf_write(&cnmt, digest, sizeof digest);
    }
    if (ok) {
        NcaHeader hdr = { 0 };
        char name[40];
        snprintf(name, sizeof name, "Application_%016llX.cnmt", (unsigned long long)tid);
        const FileItem items[] = { { name, cnmt.data, cnmt.size } };
        meta->type = NcmContentType_Meta;
        ok = buf_zero(&meta->buf, sizeof hdr) &&
             write_nca_pfs0(&hdr, 0, items, 1, PFS0_META_HASH_BLOCK_SIZE, &meta->buf) &&
             finalize_nca(&hdr, tid, NCA_CONTENT_META, header_key, meta);
    }
    buf_free(&cnmt);
    if (!ok) return false;

    package->key = (NcmContentMetaKey) {
        .id = tid,
        .type = NcmContentMetaType_Application,
        .install_type = NcmContentInstallType_Full,
    };
    package->meta.header = cnmt_header.meta_header;
    package->meta.header.content_count = NXRPG_SHORTCUT_CONTENT_COUNT;
    package->meta.header.storage_id = NcmStorageId_None;
    package->meta.extended = extended;
    memcpy(&package->meta.infos[0].content_id, meta->hash, sizeof(NcmContentId));
    package->meta.infos[0].content_type = meta->type;
    ncmU64ToContentInfoSize(meta->buf.size, &package->meta.infos[0]);
    package->meta.infos[1] = infos[0].info;
    package->meta.infos[2] = infos[1].info;
    return true;
}

Result nxrpg_build_shortcut_package(ShortcutPackage *package)
{
    u8 key[0x20] = { 0 };
    u8 kek[0x10] = { 0 };
    Result rc = splCryptoInitialize();
    if (R_FAILED(rc)) return rc;
    rc = splCryptoGenerateAesKek(HEADER_KEK_SRC, 0, 0, kek);
    if (R_SUCCEEDED(rc)) rc = splCryptoGenerateAesKey(kek, HEADER_KEY_SRC, key);
    if (R_SUCCEEDED(rc)) rc = splCryptoGenerateAesKey(kek, HEADER_KEY_SRC + 0x10, key + 0x10);
    splCryptoExit();
    if (R_SUCCEEDED(rc) && !build_package(package, key)) rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    clear_secret(key, sizeof key);
    clear_secret(kek, sizeof kek);
    return rc;
}

void nxrpg_free_shortcut_package(ShortcutPackage *package)
{
    for (unsigned i = 0; i < NXRPG_SHORTCUT_CONTENT_COUNT; ++i) buf_free(&package->ncas[i].buf);
}
