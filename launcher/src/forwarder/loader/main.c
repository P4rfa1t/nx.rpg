/* NRO ABI loader adapted from nx.rpg and nx-hbloader.
 * See ../LICENSE.rpynx and ../LICENSE.nx-hbloader. */
#include <switch.h>
#include <string.h>

#include "launcher/services/home_shortcut.h"
#include "../nro_validation.h"

#define EXIT_DETECTION_STR "if this isn't replaced i will exit :)"

// this uses 16KiB less than nx-hbloader.
static char g_argv[2048] = {0};
// this can and will be modified by libnx if launched nro calls envSetNextLoad().
static char g_nextArgv[2048] = NXRPG_SHORTCUT_LAUNCHER_PATH;
static char g_nextNroPath[FS_MAX_PATH] = NXRPG_SHORTCUT_LAUNCHER_PATH;

static const char g_noticeText[] = { "nx.rpg " VERSION };

static u64 g_nroSize = 0;
static NroHeader g_nroHeader = {0};

static void*  g_heapAddr = {0};
static size_t g_heapSize = {0};

static Handle g_procHandle = {0};
static u128 g_userIdStorage = {0};
static u8 g_savedTls[0x100] = {0};

// Used by trampoline.s
u64 g_nroAddr = 0;
Result g_lastRet = 0;

void NX_NORETURN nroEntrypointTrampoline(const ConfigEntry* entries, u64 handle, u64 entrypoint);

static Result restoreMainThreadAffinity(void) {
    u64 core_mask = 0;
    Result rc = svcGetInfo(&core_mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    if (R_FAILED(rc))
        return rc;

    return svcSetThreadCoreMask(CUR_THREAD_HANDLE, -1, core_mask);
}

// Credit to behemoth
// SOURCE: https://github.com/HookedBehemoth/nx-hbloader/commit/7f8000a41bc5e8a6ad96a097ef56634cfd2fabcb
static void NX_NORETURN selfExit(void) {
    Result rc = smInitialize();
    if (R_FAILED(rc))
        goto fail0;

    Service applet, proxy, self;

    rc = smGetService(&applet, "appletOE");
    if (R_FAILED(rc))
        goto fail1;

    const u32 cmd_id = 0;
    const u64 reserved = 0;

    // GetSessionProxy
    rc = serviceDispatchIn(&applet, cmd_id, reserved,
        .in_send_pid = true,
        .in_num_handles = 1,
        .in_handles = { g_procHandle },
        .out_num_objects = 1,
        .out_objects = &proxy,
    );
    if (R_FAILED(rc))
        goto fail2;

    // GetSelfController
    rc = serviceDispatch(&proxy, 1,
        .out_num_objects = 1,
        .out_objects = &self,
    );
    if (R_FAILED(rc))
        goto fail3;

    // Exit
    rc = serviceDispatch(&self, 0);

    serviceClose(&self);

fail3:
    serviceClose(&proxy);

fail2:
    serviceClose(&applet);

fail1:
    smExit();

fail0:
    if (R_SUCCEEDED(rc)) {
        while(1) svcSleepThread(86400000000000ULL);
        svcExitProcess();
        __builtin_unreachable();
    } else {
        diagAbortWithResult(rc);
    }
}

static u64 calculateMaxHeapSize(void) {
    u64 size = 0;
    u64 mem_available = 0, mem_used = 0;

    svcGetInfo(&mem_available, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&mem_used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);

    if (mem_available > mem_used+0x200000)
        size = (mem_available - mem_used - 0x200000) & ~0x1FFFFF;
    if (size == 0)
        size = 0x2000000*16;
    if (size > 0x6000000)
        size -= 0x6000000;

    return size;
}

static void setupHbHeap(void) {
    void* addr = NULL;
    u64 size = calculateMaxHeapSize();
    Result rc = svcSetHeapSize(&addr, size);

    if (R_FAILED(rc) || addr==NULL)
        diagAbortWithResult(MAKERESULT(Module_HomebrewLoader, 9));

    g_heapAddr = addr;
    g_heapSize = size;
}

static void procHandleReceiveThread(void* arg) {
    Handle session = (Handle)(uintptr_t)arg;
    Result rc;

    void* base = armGetTls();
    hipcMakeRequestInline(base);

    s32 idx = 0;
    rc = svcReplyAndReceive(&idx, &session, 1, INVALID_HANDLE, UINT64_MAX);
    if (R_FAILED(rc))
        diagAbortWithResult(MAKERESULT(Module_HomebrewLoader, 15));

    HipcParsedRequest r = hipcParseRequest(base);
    if (r.meta.num_copy_handles != 1)
        diagAbortWithResult(MAKERESULT(Module_HomebrewLoader, 17));

    g_procHandle = r.data.copy_handles[0];
    svcCloseHandle(session);
}

static void getOwnProcessHandle(void) {
    Result rc;

    Handle server_handle, client_handle;
    rc = svcCreateSession(&server_handle, &client_handle, 0, 0);
    if (R_FAILED(rc))
        diagAbortWithResult(MAKERESULT(Module_HomebrewLoader, 12));

    Thread t;
    u8* stack = g_heapAddr;
    rc = threadCreate(&t, &procHandleReceiveThread, (void*)(uintptr_t)server_handle, stack, 0x1000, 0x20, 0);
    if (R_FAILED(rc))
        diagAbortWithResult(MAKERESULT(Module_HomebrewLoader, 10));

    rc = threadStart(&t);
    if (R_FAILED(rc))
        diagAbortWithResult(MAKERESULT(Module_HomebrewLoader, 13));

    hipcMakeRequestInline(armGetTls(),
        .num_copy_handles = 1,
    ).copy_handles[0] = CUR_PROCESS_HANDLE;

    svcSendSyncRequest(client_handle);
    svcCloseHandle(client_handle);

    threadWaitForExit(&t);
    threadClose(&t);
}

static bool supported_path(const char *path) {
    return strcmp(path, NXRPG_SHORTCUT_LAUNCHER_PATH) == 0 ||
        strcmp(path, "sdmc:/switch/nx.rpg/cores/easyrpg.nro") == 0 ||
        strcmp(path, "sdmc:/switch/nx.rpg/cores/mkxp-z.nro") == 0 ||
        strcmp(path, "sdmc:/switch/nx.rpg/cores/nxjs-mvz.nro") == 0 ||
        strcmp(path, "sdmc:/switch/nx.rpg/cores/jsc-mvz.nro") == 0;
}

static bool read_image(NroHeader *header, u64 *mapped_size) {
    FsFileSystem sd;
    if (R_FAILED(fsOpenSdCardFileSystem(&sd))) return false;
    FsFile file;
    if (R_FAILED(fsFsOpenFile(&sd, g_nextNroPath + sizeof("sdmc:") - 1, FsOpenMode_Read, &file))) {
        fsFsClose(&sd);
        return false;
    }
    NroStart *start = g_heapAddr;
    NroHeader *disk_header = (NroHeader *)((u8 *)g_heapAddr + sizeof *start);
    const size_t headers_size = sizeof *start + sizeof *disk_header;
    s64 size = 0;
    u64 read = 0;
    bool ok = R_SUCCEEDED(fsFileGetSize(&file, &size)) && size >= (s64)headers_size &&
        R_SUCCEEDED(fsFileRead(&file, 0, start, headers_size, FsReadOption_None, &read)) &&
        read == headers_size && nxrpg_nro_layout(start, disk_header, (u64)size, g_heapSize, mapped_size);
    if (ok) {
        *header = *disk_header;
        const size_t count = header->size - headers_size;
        ok = R_SUCCEEDED(fsFileRead(&file, headers_size, (u8 *)g_heapAddr + headers_size,
                                   count, FsReadOption_None, &read)) && read == count;
        if (ok) memset((u8 *)g_heapAddr + header->size, 0, *mapped_size - header->size);
    }
    fsFileClose(&file);
    fsFsClose(&sd);
    return ok;
}

static void unload_image(void) {
    if (!g_nroSize) return;
    svcBreak(BreakReason_NotificationOnlyFlag | BreakReason_PreUnloadDll, g_nroAddr, g_nroSize);
    for (unsigned i = 0; i < 3; ++i) {
        const NroSegment *seg = &g_nroHeader.segments[i];
        const u64 size = i == 2 ? g_nroSize - seg->file_off : seg->size;
        Result rc = svcUnmapProcessCodeMemory(g_procHandle, g_nroAddr + seg->file_off,
            (u64)g_heapAddr + seg->file_off, size);
        if (R_FAILED(rc)) diagAbortWithResult(rc);
    }
    svcBreak(BreakReason_NotificationOnlyFlag | BreakReason_PostUnloadDll, g_nroAddr, g_nroSize);
    g_nroAddr = g_nroSize = 0;
}

void NX_NORETURN loadNro(void) {
    memcpy((u8 *)armGetTls() + 0x100, g_savedTls, sizeof g_savedTls);
    if (!memchr(g_nextNroPath, '\0', sizeof g_nextNroPath) ||
        !memchr(g_nextArgv, '\0', sizeof g_nextArgv) || !supported_path(g_nextNroPath)) selfExit();
    if (strcmp(g_nextArgv, EXIT_DETECTION_STR) == 0) {
        if (strcmp(g_nextNroPath, NXRPG_SHORTCUT_LAUNCHER_PATH) == 0) selfExit();
        strcpy(g_nextNroPath, NXRPG_SHORTCUT_LAUNCHER_PATH);
        strcpy(g_nextArgv, NXRPG_SHORTCUT_LAUNCHER_PATH " --from-core");
    }
    unload_image();

    u64 mapped_size = 0;
    if (!read_image(&g_nroHeader, &mapped_size)) {
        if (strcmp(g_nextNroPath, NXRPG_SHORTCUT_LAUNCHER_PATH) == 0) selfExit();
        strcpy(g_nextNroPath, NXRPG_SHORTCUT_LAUNCHER_PATH);
        strcpy(g_nextArgv, NXRPG_SHORTCUT_LAUNCHER_PATH " --core-load-failed");
        if (!read_image(&g_nroHeader, &mapped_size)) selfExit();
    }
    memcpy(g_argv, g_nextArgv, sizeof g_argv);
    svcBreak(BreakReason_NotificationOnlyFlag | BreakReason_PreLoadDll, (uintptr_t)g_argv, sizeof g_argv);

    virtmemLock();
    void *address = virtmemFindCodeMemory(mapped_size, 0);
    const Result mapped = address ? svcMapProcessCodeMemory(g_procHandle, (u64)address,
        (u64)g_heapAddr, mapped_size) : MAKERESULT(Module_HomebrewLoader, LibnxError_OutOfMemory);
    virtmemUnlock();
    if (R_FAILED(mapped)) diagAbortWithResult(mapped);

    const u32 permissions[] = { Perm_R | Perm_X, Perm_R, Perm_Rw };
    for (unsigned i = 0; i < 3; ++i) {
        const NroSegment *seg = &g_nroHeader.segments[i];
        const u64 size = i == 2 ? mapped_size - seg->file_off : seg->size;
        const Result rc = svcSetProcessMemoryPermission(g_procHandle, (u64)address + seg->file_off,
                                                       size, permissions[i]);
        if (R_FAILED(rc)) diagAbortWithResult(rc);
    }

    // The title was launched as an application. The same heap and envSetNextLoad
    // buffers are handed to each NRO in turn, never to an unrelated title.
    const u64 syscalls2 = (1ULL << 0) | (1ULL << 3) | (1ULL << 4) | (1ULL << 5) |
        (1ULL << 11) | (1ULL << 12) | (1ULL << 47) | (1ULL << 51) | (1ULL << 55) | (1ULL << 56);
    ConfigEntry entries[] = {
        { EntryType_MainThreadHandle, 0, { envGetMainThreadHandle(), 0 } },
        { EntryType_ProcessHandle, 0, { g_procHandle, 0 } },
        { EntryType_AppletType, 0, { AppletType_SystemApplication, EnvAppletFlags_ApplicationOverride } },
        { EntryType_OverrideHeap, EntryFlag_IsMandatory,
            { (u64)g_heapAddr + mapped_size, g_heapSize - mapped_size } },
        { EntryType_Argv, 0, { 0, (u64)(uintptr_t)g_argv } },
        { EntryType_NextLoadPath, 0, { (u64)(uintptr_t)g_nextNroPath, (u64)(uintptr_t)g_nextArgv } },
        { EntryType_LastLoadResult, 0, { g_lastRet, 0 } },
        { EntryType_SyscallAvailableHint, 0,
            { 0x00FFFFFFFFFFFFFEULL, detectMesosphere() ? syscalls2 : syscalls2 & ~((1ULL << 11) | (1ULL << 12)) } },
        { EntryType_SyscallAvailableHint2, 0, { 0, 0 } },
        { EntryType_RandomSeed, 0, { randomGet64(), randomGet64() } },
        { EntryType_UserIdStorage, 0, { (u64)(uintptr_t)&g_userIdStorage, 0 } },
        { EntryType_HosVersion, 0, { hosversionGet(), hosversionIsAtmosphere() ? 0x41544d4f53504852ULL : 0 } },
        { EntryType_EndOfList, 0, { (u64)(uintptr_t)g_noticeText, sizeof g_noticeText } },
    };
    // The trampoline resets SP before jumping; keep the ABI entries off the stack.
    static ConfigEntry config[sizeof entries / sizeof *entries];
    memcpy(config, entries, sizeof config);
    g_nroAddr = (u64)address;
    g_nroSize = mapped_size;
    svcBreak(BreakReason_NotificationOnlyFlag | BreakReason_PostLoadDll, g_nroAddr, g_nroSize);
    strcpy(g_nextArgv, EXIT_DETECTION_STR);
    const Result rc = restoreMainThreadAffinity();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    nroEntrypointTrampoline(config, -1, g_nroAddr);
}

int main(void) {
    memcpy(g_savedTls, (const u8 *)armGetTls() + 0x100, sizeof g_savedTls);
    setupHbHeap();
    getOwnProcessHandle();
    loadNro();
}

u32 __nx_applet_type = AppletType_Application;
u32 __nx_fs_num_sessions = 1;

void __libnx_initheap(void) {
    extern char* fake_heap_start;
    extern char* fake_heap_end;

    fake_heap_start = NULL;
    fake_heap_end   = NULL;
}

void __appInit(void) {
    Result rc;

    // Detect Atmosphère early on. This is required for hosversion logic.
    // In the future, this check will be replaced by detectMesosphere().
    Handle dummy;
    rc = svcConnectToNamedPort(&dummy, "ams");
    u32 ams_flag = (R_VALUE(rc) != KERNELRESULT(NotFound)) ? BIT(31) : 0;
    if (R_SUCCEEDED(rc))
        svcCloseHandle(dummy);

    rc = smInitialize();
    if (R_FAILED(rc))
        diagAbortWithResult(MAKERESULT(Module_HomebrewLoader, LibnxError_InitFail_SM));

    rc = setsysInitialize();
    if (R_SUCCEEDED(rc)) {
        SetSysFirmwareVersion fw;
        rc = setsysGetFirmwareVersion(&fw);
        if (R_SUCCEEDED(rc))
            hosversionSet(ams_flag | MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        setsysExit();
    }

    rc = fsInitialize();
    if (R_FAILED(rc))
        diagAbortWithResult(MAKERESULT(Module_HomebrewLoader, LibnxError_InitFail_FS));

    smExit(); // Close SM as we don't need it anymore.
}

void __appExit(void) {

}

// exit() effectively never gets called, so let's stub it out.
void __wrap_exit(void) {
    diagAbortWithResult(MAKERESULT(Module_HomebrewLoader, 39));
}

// stub alloc calls as they're not used (saves 4KiB).
void* __libnx_alloc(size_t size) {
    diagAbortWithResult(MAKERESULT(Module_HomebrewLoader, 40));
}

void* __libnx_aligned_alloc(size_t alignment, size_t size) {
    diagAbortWithResult(MAKERESULT(Module_HomebrewLoader, 41));
}

void __libnx_free(void* p) {
    diagAbortWithResult(MAKERESULT(Module_HomebrewLoader, 43));
}
