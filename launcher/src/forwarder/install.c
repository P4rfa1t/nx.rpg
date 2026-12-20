#include "launcher/services/home_shortcut.h"

#include <limits.h>
#include <string.h>

#include "nro_validation.h"
#include "package.h"

#define BAD_RESULT MAKERESULT(Module_Libnx, LibnxError_BadInput)

static bool target_available(void)
{
    FsFileSystem sd;
    if (R_FAILED(fsOpenSdCardFileSystem(&sd))) return false;
    FsFile file;
    // fsFsOpenFile takes an absolute path without the devoptab mount name.
    if (R_FAILED(fsFsOpenFile(&sd, NXRPG_SHORTCUT_LAUNCHER_PATH + sizeof("sdmc:") - 1,
                             FsOpenMode_Read, &file))) {
        fsFsClose(&sd);
        return false;
    }
    struct { NroStart start; NroHeader header; } nro;
    u64 bytes = 0, mapped = 0;
    s64 size = 0;
    const bool valid = R_SUCCEEDED(fsFileGetSize(&file, &size)) && size > 0 &&
        R_SUCCEEDED(fsFileRead(&file, 0, &nro, sizeof nro, FsReadOption_None, &bytes)) &&
        bytes == sizeof nro && nxrpg_nro_layout(&nro.start, &nro.header, (u64)size, 0xC0000000ULL, &mapped);
    fsFileClose(&file);
    fsFsClose(&sd);
    return valid;
}

static Result app_record_exists(bool *present)
{
    *present = false;
    NsApplicationRecord batch[32];
    for (s32 offset = 0; offset <= INT_MAX - 32;) {
        s32 count = 0;
        const Result rc = nsListApplicationRecord(batch, 32, offset, &count);
        if (R_FAILED(rc)) return rc;
        if (count < 0 || count > 32) return BAD_RESULT;
        for (s32 i = 0; i < count; ++i) {
            if (batch[i].application_id == NXRPG_SHORTCUT_TITLE_ID) {
                *present = true;
                return 0;
            }
        }
        if (count < 32) return 0;
        offset += count;
    }
    return BAD_RESULT;
}

static Result meta_exists(NcmContentMetaDatabase *db, bool *present)
{
    NcmContentMetaKey entry;
    s32 total = 0, written = 0;
    const u64 id = NXRPG_SHORTCUT_TITLE_ID;
    const Result rc = ncmContentMetaDatabaseList(db, &total, &written, &entry, 1,
        NcmContentMetaType_Unknown, 0, id, id, NcmContentInstallType_Unknown);
    if (R_FAILED(rc)) return rc;
    if (total < 0 || written < 0 || written > 1 || (total > 0) != (written > 0)) return BAD_RESULT;
    *present = total > 0;
    return 0;
}

static Result push_home_record(Service *manager, const NcmContentMetaKey *key)
{
    const struct { u8 event; u8 reserved[7]; u64 id; } request = { 3, {0}, key->id };
    const struct { NcmContentMetaKey key; u8 storage; u8 reserved[7]; } record = {
        *key, NcmStorageId_SdCard, {0},
    };
    // ApplicationManager PushApplicationRecord. No deletion or replacement call.
    return serviceDispatchIn(manager, 16, request,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { &record, sizeof record } });
}

static Result register_content(NcmContentStorage *cs, const BuiltNca *item,
                               const NcmContentId *id, bool *cleanup_incomplete)
{
    NcmPlaceHolderId placeholder;
    Result rc = ncmContentStorageGeneratePlaceHolderId(cs, &placeholder);
    if (R_FAILED(rc)) return rc;
    rc = ncmContentStorageCreatePlaceHolder(cs, id, &placeholder, (s64)item->buf.size);
    if (R_FAILED(rc)) return rc;
    rc = ncmContentStorageWritePlaceHolder(cs, &placeholder, 0, item->buf.data, item->buf.size);
    if (R_SUCCEEDED(rc)) rc = ncmContentStorageRegister(cs, id, &placeholder);
    if (R_FAILED(rc) && R_FAILED(ncmContentStorageDeletePlaceHolder(cs, &placeholder))) {
        *cleanup_incomplete = true;
    }
    return rc;
}

static bool rollback(NcmContentStorage *cs, NcmContentMetaDatabase *db, const ShortcutPackage *package,
                     const NcmContentId *ids, unsigned registered, bool meta_written)
{
    if (meta_written) {
        // Do not remove a record if it no longer contains the bytes we wrote.
        ShortcutMeta current;
        u64 size = 0;
        if (R_FAILED(ncmContentMetaDatabaseGet(db, &package->key, &size, &current, sizeof current)) ||
            size != sizeof current || memcmp(&current, &package->meta, sizeof current) != 0 ||
            R_FAILED(ncmContentMetaDatabaseRemove(db, &package->key)) ||
            R_FAILED(ncmContentMetaDatabaseCommit(db))) return false;
    }
    bool clean = true;
    for (unsigned i = 0; i < registered; ++i) {
        bool orphaned = false;
        if (R_FAILED(ncmContentMetaDatabaseLookupOrphanContent(db, &orphaned, &ids[i], 1)) || !orphaned ||
            R_FAILED(ncmContentStorageDelete(cs, &ids[i]))) clean = false;
    }
    return clean;
}

static NxShortcutResult add_package(Service *manager, const ShortcutPackage *package)
{
    NcmContentMetaDatabase db;
    Result rc = ncmOpenContentMetaDatabase(&db, NcmStorageId_SdCard);
    if (R_FAILED(rc)) return (NxShortcutResult){ NxShortcut_Unavailable, rc, "open-sd-meta" };
    NcmContentStorage cs;
    rc = ncmOpenContentStorage(&cs, NcmStorageId_SdCard);
    if (R_FAILED(rc)) {
        ncmContentMetaDatabaseClose(&db);
        return (NxShortcutResult){ NxShortcut_Unavailable, rc, "open-sd-storage" };
    }

    NxShortcutResult result = { NxShortcut_Failed, 0, "content-preflight" };
    NcmContentId ids[NXRPG_SHORTCUT_CONTENT_COUNT];
    unsigned registered = 0;
    bool meta_written = false, cleanup_incomplete = false, may_rollback = true;
    for (unsigned i = 0; i < NXRPG_SHORTCUT_CONTENT_COUNT; ++i) {
        memcpy(&ids[i], package->ncas[i].hash, sizeof ids[i]);
        bool present = false;
        rc = ncmContentStorageHas(&cs, &present, &ids[i]);
        if (R_FAILED(rc)) goto done;
        if (present) {
            result.status = NxShortcut_Conflict;
            goto done;
        }
    }
    result.stage = "register-content";
    for (; registered < NXRPG_SHORTCUT_CONTENT_COUNT; ++registered) {
        rc = register_content(&cs, &package->ncas[registered], &ids[registered], &cleanup_incomplete);
        if (R_FAILED(rc)) goto done;
    }

    result.stage = "meta-preflight";
    bool present = false;
    rc = meta_exists(&db, &present);
    if (R_FAILED(rc)) goto done;
    if (present) {
        result.status = NxShortcut_Conflict;
        goto done;
    }
    result.stage = "set-meta";
    rc = ncmContentMetaDatabaseSet(&db, &package->key, &package->meta, sizeof package->meta);
    if (R_FAILED(rc)) goto done;
    meta_written = true;
    result.stage = "commit-meta";
    rc = ncmContentMetaDatabaseCommit(&db);
    if (R_FAILED(rc)) goto done;

    result.stage = "publish-home-record";
    rc = app_record_exists(&present);
    if (R_FAILED(rc) || present) {
        // An app record may already point at the SD metadata; don't delete it.
        may_rollback = false;
        goto done;
    }
    rc = push_home_record(manager, &package->key);
    if (R_FAILED(rc)) {
        // The service did not confirm success. Roll back only if the title is still absent.
        may_rollback = R_SUCCEEDED(app_record_exists(&present)) && !present;
        goto done;
    }
    result.status = NxShortcut_Created;

done:
    result.code = rc;
    if (result.status != NxShortcut_Created) {
        if (!may_rollback || !rollback(&cs, &db, package, ids, registered, meta_written) || cleanup_incomplete) {
            result.status = NxShortcut_CleanupIncomplete;
        }
    }
    ncmContentStorageClose(&cs);
    ncmContentMetaDatabaseClose(&db);
    return result;
}

NxShortcutResult nxrpg_install_home_shortcut(void)
{
    const AppletType mode = appletGetAppletType();
    // Album may request only this fixed shortcut, never a library or core launch.
    if ((mode != AppletType_Application && mode != AppletType_SystemApplication &&
         mode != AppletType_LibraryApplet && mode != AppletType_SystemApplet) ||
        !hosversionIsAtmosphere() || !hosversionAtLeast(19, 0, 0)) {
        return (NxShortcutResult){ NxShortcut_Unavailable, 0, "startup-environment" };
    }
    u64 program_id = 0;
    if (R_SUCCEEDED(svcGetInfo(&program_id, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0)) &&
        program_id == NXRPG_SHORTCUT_TITLE_ID) {
        return (NxShortcutResult){ NxShortcut_Conflict, 0, "running-shortcut" };
    }
    if (!target_available()) return (NxShortcutResult){ NxShortcut_TargetMissing, 0, "target" };

    Result rc = nsInitialize();
    if (R_FAILED(rc)) return (NxShortcutResult){ NxShortcut_Unavailable, rc, "ns-init" };
    Service manager = { 0 };
    bool ncm_ready = false;
    ShortcutPackage package = { 0 };
    NxShortcutResult result = { NxShortcut_Unavailable, 0, "ns-manager" };
    rc = nsGetApplicationManagerInterface(&manager);
    if (R_FAILED(rc)) goto done;
    bool present = false;
    result.stage = "record-preflight";
    rc = app_record_exists(&present);
    if (R_FAILED(rc)) goto done;
    if (present) { result.status = NxShortcut_Conflict; goto done; }

    result.stage = "ncm-init";
    rc = ncmInitialize();
    if (R_FAILED(rc)) goto done;
    ncm_ready = true;
    const NcmStorageId storages[] = { NcmStorageId_BuiltInSystem, NcmStorageId_BuiltInUser, NcmStorageId_SdCard };
    result.stage = "title-preflight";
    for (unsigned i = 0; i < sizeof storages / sizeof *storages; ++i) {
        NcmContentMetaDatabase db;
        rc = ncmOpenContentMetaDatabase(&db, storages[i]);
        if (R_FAILED(rc)) goto done;
        rc = meta_exists(&db, &present);
        ncmContentMetaDatabaseClose(&db);
        if (R_FAILED(rc)) goto done;
        if (present) { result.status = NxShortcut_Conflict; goto done; }
    }
    result.stage = "build-package";
    rc = nxrpg_build_shortcut_package(&package);
    if (R_FAILED(rc)) goto done;
    result = add_package(&manager, &package);
    rc = result.code;

done:
    result.code = rc;
    nxrpg_free_shortcut_package(&package);
    if (ncm_ready) ncmExit();
    serviceClose(&manager);
    nsExit();
    return result;
}
