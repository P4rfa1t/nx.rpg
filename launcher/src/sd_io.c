#define _POSIX_C_SOURCE 200809L
#include "sd_io.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#ifndef __SWITCH__
#include <dirent.h>
#endif

// Device-qualified UTF-8 -> absolute FS path. Keep this part host-testable.
int sd_pack_path(const char *path, char *out, size_t capacity) {
    if (!path || !out || strncmp(path, "sdmc:/", 6) || strpbrk(path + 5, ":\\")) {
        errno = EINVAL;
        return -1;
    }
    const char *raw = path + 5;
    size_t length = strlen(raw);
    if (length >= capacity) { errno = ENAMETOOLONG; return -1; }
    for (const char *p = raw + 1; *p;) {
        size_t n = strcspn(p, "/");
        if (!n || (n == 1 && *p == '.') || (n == 2 && p[0] == '.' && p[1] == '.')) {
            errno = EINVAL;
            return -1;
        }
        p += n;
        if (*p) ++p;
    }
    memset(out, 0, capacity);
    memcpy(out, raw, length);
    return 0;
}

#ifdef __SWITCH__
static _Thread_local unsigned last_rc;
unsigned sd_result(void) { return last_rc; }

int sd_check(Result rc) {
    last_rc = rc;
    if (R_SUCCEEDED(rc)) return 0;
    // Horizon FS module 2 (fs_results.hpp). Never translate an unknown I/O
    // error to permission denied; preserve the full native result for logs.
    unsigned desc = R_DESCRIPTION(rc);
    errno = EIO;
    if (R_MODULE(rc) == 2) {
        if (desc == 1) errno = ENOENT;
        else if (desc == 2) errno = EEXIST;
        else if (desc == 7) errno = EBUSY;
        else if (desc == 8) errno = ENOTEMPTY;
        else if (desc >= 30 && desc <= 45) errno = ENOSPC;
        else if (desc == 6003) errno = ENAMETOOLONG;
        else if (desc >= 6002 && desc <= 6059) errno = EINVAL;
        else if (desc == 6369 || desc == 6372) errno = EROFS;
        else if (desc >= 6400 && desc <= 6449) errno = EACCES;
    }
    return -1;
}

int sd_translate(const char *path, FsFileSystem **fs, char out[FS_MAX_PATH]) {
    last_rc = 0;
    if (sd_pack_path(path, out, FS_MAX_PATH)) return -1;
    *fs = fsdevGetDeviceFileSystem("sdmc");
    if (!*fs) { errno = ENODEV; return -1; }
    return 0;
}

struct SdDir { FsDir handle; FsDirectoryEntry entries[8]; s64 used, index; };
struct SdDir *sd_dir_open(const char *path) {
    FsFileSystem *fs;
    char raw[FS_MAX_PATH];
    if (sd_translate(path, &fs, raw)) return NULL;
    struct SdDir *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    if (sd_check(fsFsOpenDirectory(fs, raw, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &d->handle))) {
        free(d);
        return NULL;
    }
    return d;
}
int sd_dir_next(struct SdDir *d, struct SdEntry *out) {
    if (d->index == d->used) {
        d->index = 0;
        if (sd_check(fsDirRead(&d->handle, &d->used, 8, d->entries))) return -1;
        if (!d->used) return 0;
        if (d->used < 0 || d->used > 8) { errno = EIO; return -1; }
    }
    const FsDirectoryEntry *e = &d->entries[d->index++];
    size_t n = strnlen(e->name, sizeof e->name);
    if (!n || n == sizeof e->name || strpbrk(e->name, "/\\:") || !strcmp(e->name, ".") ||
        !strcmp(e->name, "..") || (e->type != FsDirEntryType_File && e->type != FsDirEntryType_Dir)) {
        errno = EILSEQ;
        return -1;
    }
    memcpy(out->name, e->name, n + 1);
    out->directory = e->type == FsDirEntryType_Dir;
    out->size = e->file_size;
    return 1;
}
void sd_dir_close(struct SdDir *d) { fsDirClose(&d->handle); free(d); }
int sd_kind(const char *path) {
    FsFileSystem *fs;
    char raw[FS_MAX_PATH];
    FsDirEntryType type;
    if (sd_translate(path, &fs, raw) || sd_check(fsFsGetEntryType(fs, raw, &type))) return -1;
    return type == FsDirEntryType_Dir;
}
int sd_mkdir(const char *path) {
    FsFileSystem *fs;
    char raw[FS_MAX_PATH];
    if (sd_translate(path, &fs, raw)) return -1;
    return sd_check(fsFsCreateDirectory(fs, raw));
}
int sd_rename(const char *from, const char *to) {
    FsFileSystem *fs, *target;
    char a[FS_MAX_PATH], b[FS_MAX_PATH];
    FsDirEntryType type;
    if (sd_translate(from, &fs, a) || sd_translate(to, &target, b) ||
        sd_check(fsFsGetEntryType(fs, a, &type))) return -1;
    return sd_check(type == FsDirEntryType_Dir ? fsFsRenameDirectory(fs, a, b) : fsFsRenameFile(fs, a, b));
}
int sd_remove(const char *path, bool directory, bool recursive) {
    FsFileSystem *fs;
    char raw[FS_MAX_PATH];
    if (sd_translate(path, &fs, raw)) return -1;
    if (!strcmp(raw, "/")) { errno = EACCES; return -1; }
    if (!directory) return sd_check(fsFsDeleteFile(fs, raw));
    return sd_check(recursive ? fsFsDeleteDirectoryRecursively(fs, raw) : fsFsDeleteDirectory(fs, raw));
}
#else
unsigned sd_result(void) { return 0; }
struct SdDir { DIR *handle; };
struct SdDir *sd_dir_open(const char *path) {
    struct SdDir *d = malloc(sizeof *d);
    if (!d) return NULL;
    d->handle = opendir(path);
    if (!d->handle) { free(d); return NULL; }
    return d;
}
int sd_dir_next(struct SdDir *d, struct SdEntry *out) {
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(d->handle);
        if (!e) return errno ? -1 : 0;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        struct stat st;
        if (fstatat(dirfd(d->handle), e->d_name, &st, AT_SYMLINK_NOFOLLOW)) {
            if (errno == ENOENT) continue;
            return -1;
        }
        if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) continue;
        if (strlen(e->d_name) >= sizeof out->name) { errno = ENAMETOOLONG; return -1; }
        strcpy(out->name, e->d_name);
        out->directory = S_ISDIR(st.st_mode);
        out->size = st.st_size;
        return 1;
    }
}
void sd_dir_close(struct SdDir *d) { closedir(d->handle); free(d); }
int sd_kind(const char *path) {
    struct stat st;
    if (lstat(path, &st)) return -1;
    if (S_ISDIR(st.st_mode)) return 1;
    if (S_ISREG(st.st_mode)) return 0;
    errno = EACCES;
    return -1;
}
int sd_mkdir(const char *path) { return mkdir(path, 0777); }
int sd_rename(const char *from, const char *to) { return rename(from, to); }
int sd_remove(const char *path, bool directory, bool recursive) {
    if (recursive) { errno = ENOTSUP; return -1; }
    return directory ? rmdir(path) : unlink(path);
}
#endif

// Streaming protocols need a descriptor (fdopen, fsync, ftruncate). Only
// allow the devoptab path when it translates to the exact same FS bytes.
int sd_open(const char *path, int flags) {
#ifdef __SWITCH__
    FsFileSystem *fs = NULL, *dev = NULL;
    char raw[FS_MAX_PATH], actual[FS_MAX_PATH] = {0};
    if (sd_translate(path, &fs, raw)) return -1;
    if (fsdevTranslatePath(path, &dev, actual) || dev != fs || strcmp(raw, actual)) {
        errno = EILSEQ;
        return -1;
    }
#endif
    int fd = open(path, flags, 0666);
#ifdef __SWITCH__
    if (fd < 0 && errno == EIO) {
        const Result rc = fsdevGetLastResult();
        if (R_FAILED(rc)) sd_check(rc);
    }
#endif
    return fd;
}

static void report(const char *tag, char *s) {
    for (char *p = s; *p; ++p) if ((unsigned char)*p < 32) *p = '?';
#ifdef __SWITCH__
    nxrpg_fs_log(tag, s);
#else
    fprintf(stderr, "[%s] %s\n", tag, s);
#endif
}
void sd_report(const char *tag, const char *op, const char *path, int error, unsigned native_rc) {
    int saved = errno;
    char msg[1280];
    char result[96] = "result=NA module=NA desc=NA";
    if (native_rc) snprintf(result, sizeof result, "result=0x%x module=%u desc=%u", native_rc,
                            native_rc & 0x1ffu, (native_rc >> 9) & 0x1fffu);
    snprintf(msg, sizeof msg, "%s errno=%d (%s) %s path=%s", op, error, error ? strerror(error) : "no errno", result, path);
    report(tag, msg);
    errno = saved;
}

static void log_bytes(const char *label, const char *s) {
    char msg[2200];
    size_t offset = snprintf(msg, sizeof msg, "%s bytes=%zu hex=", label, strlen(s));
    for (; *s && offset + 2 < sizeof msg; ++s) offset += snprintf(msg + offset, 3, "%02x", (unsigned char)*s);
    report("sd", msg);
}
void sd_compare(const char *path, bool trace_success) {
    int saved = errno;
    char parent[1024];
    const char *slash = strrchr(path, '/');
    if (!slash || slash == path || (size_t)(slash - path) >= sizeof parent) return;
    memcpy(parent, path, slash - path);
    parent[slash - path] = 0;
    struct SdDir *dir = sd_dir_open(parent);
    if (!dir) {
        sd_report("sd", "parent-open", parent, errno, sd_result());
    } else {
        struct SdEntry entry;
        const char *leaf = slash + 1;
        char closest[1024] = {0};
        size_t common = 0, count = 0;
        int rc;
        while ((rc = sd_dir_next(dir, &entry)) > 0) {
            ++count;
            size_t n = 0;
            while (leaf[n] && leaf[n] == entry.name[n]) ++n;
            if (!leaf[n] && !entry.name[n]) { strcpy(closest, leaf); break; }
            if (n > common) { common = n; strcpy(closest, entry.name); }
        }
        if (rc < 0) sd_report("sd", "parent-read", parent, errno, sd_result());
        sd_dir_close(dir);
        if (trace_success || rc <= 0) {
            char msg[128];
            snprintf(msg, sizeof msg, "exact=%d scanned=%zu common-prefix=%zu", rc > 0, count, common);
            report("sd", msg);
            log_bytes("requested", leaf);
            if (*closest) log_bytes(rc > 0 ? "returned" : "nearest (diagnostic only)", closest);
        }
    }
    errno = saved;
}
