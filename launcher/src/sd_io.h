#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

// Paths are absolute, validated by the caller against its own shared root.
// Never infer an alternative filename from a directory listing.
int sd_pack_path(const char *path, char *out, size_t capacity);
struct SdDir;
struct SdEntry {
    char name[1024];
    bool directory;
    int64_t size;
};
struct SdDir *sd_dir_open(const char *path);
int sd_dir_next(struct SdDir *dir, struct SdEntry *entry); // 1 entry, 0 EOF, -1 error
void sd_dir_close(struct SdDir *dir);
int sd_open(const char *path, int flags);
int sd_mkdir(const char *path);
int sd_rename(const char *from, const char *to);
int sd_remove(const char *path, bool directory, bool recursive);
int sd_kind(const char *path); // 0 file, 1 directory, -1 error
void sd_report(const char *tag, const char *op, const char *path, int error, unsigned native_rc);
void sd_compare(const char *path, bool trace_success);
unsigned sd_result(void);
#ifdef __SWITCH__
int sd_translate(const char *path, FsFileSystem **fs, char out[FS_MAX_PATH]);
int sd_check(Result rc);
void nxrpg_fs_log(const char *tag, const char *message);
#endif

#ifdef __cplusplus
}
#endif
