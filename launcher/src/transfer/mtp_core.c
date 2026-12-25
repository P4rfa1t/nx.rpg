#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "mtp_core.h"
#include "../sd_io.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#ifdef __SWITCH__
#include <malloc.h>
#include <switch.h>
#endif

#define STORAGE_ID 0x00010001u
#define ROOT_HANDLE UINT32_MAX
#define CHUNK (2 * 1024 * 1024)
#define WRITE_SLOTS 4
#define OBJECT_LIMIT 200000
#define PATH_BUCKETS 65536u
#define PATH_LIMIT 1024
#define FILE_FORMAT 0x3000
#define FOLDER_FORMAT 0x3001

struct object {
    char *path;
    uint32_t parent, next, seen;
    uint64_t size;
    bool directory;
};

struct MtpCore {
    MtpRead read;
    MtpLogRead log_read;
    MtpWrite write;
    MtpProgress progress;
    void *context;
    char *root;
    struct object *objects;
    uint32_t buckets[PATH_BUCKETS];
    size_t used, capacity;
    uint32_t session, transaction, scan_id;
    uint16_t operation;
    uint32_t pending;
    uint32_t size;
    uint32_t temp_seq;
    bool failed;
    // Keep the SD buffers page-aligned, including after the first ring slot.
    _Alignas(4096) unsigned char data[CHUNK];
    unsigned char ring[WRITE_SLOTS][CHUNK];
    size_t sizes[WRITE_SLOTS];
    size_t w_head, w_tail, w_count;
    int w_fd, w_errno;
    uint32_t written;
    char error[128];
    bool w_busy, w_error, w_stop, w_started;
    pthread_t writer;
    pthread_mutex_t w_lock;
    pthread_cond_t w_cond;
};

struct packet {
    unsigned char *bytes;
    size_t size, capacity;
    bool failed;
};

static uint16_t get16(const unsigned char *p)
{
    return (uint16_t)(p[0] | (uint16_t)p[1] << 8);
}

static uint32_t get32(const unsigned char *p)
{
    return (uint32_t)get16(p) | (uint32_t)get16(p + 2) << 16;
}

static void raw(struct packet *p, const void *value, size_t size)
{
    if (size > p->capacity - p->size) {
        p->failed = true;
        return;
    }
    memcpy(p->bytes + p->size, value, size);
    p->size += size;
}

static void word(struct packet *p, uint16_t value)
{
    unsigned char bytes[] = { value & 255, value >> 8 };
    raw(p, bytes, sizeof bytes);
}

static void integer(struct packet *p, uint32_t value)
{
    word(p, value & 65535);
    word(p, value >> 16);
}

static void wide(struct packet *p, uint64_t value)
{
    integer(p, (uint32_t)value);
    integer(p, (uint32_t)(value >> 32));
}

static uint32_t utf8_next(const unsigned char **text)
{
    uint32_t code = *(*text)++;
    if (code < 0x80) return code;
    int extra = code >= 0xf0 ? 3 : code >= 0xe0 ? 2 : code >= 0xc2 ? 1 : 0;
    if (!extra || code > 0xf4) return 0xfffd;
    code &= 0x7f >> (extra + 1);
    for (int i = 0; i < extra; ++i) {
        if ((**text & 0xc0) != 0x80) return 0xfffd;
        code = code << 6 | (*(*text)++ & 63);
    }
    if ((extra == 2 && code < 0x800) || (extra == 3 && code < 0x10000) || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) return 0xfffd;
    return code;
}

static void string(struct packet *p, const char *text)
{
    const unsigned char *it = (const unsigned char *)text;
    uint16_t chars[255];
    unsigned char size = 0;
    while (*it) {
        uint32_t code = utf8_next(&it);
        if (size + (code > 0xffff ? 2 : 1) > 254) { p->failed = true; return; }
        if (code > 0xffff) {
            code -= 0x10000;
            chars[size++] = 0xd800 | (code >> 10);
            chars[size++] = 0xdc00 | (code & 1023);
        } else {
            chars[size++] = (uint16_t)code;
        }
    }
    if (size) {
        chars[size++] = 0;
        raw(p, &size, 1);
        for (unsigned i = 0; i < size; ++i) word(p, chars[i]);
    } else {
        raw(p, &size, 1);
    }
}

static bool decode_name(const unsigned char *data, size_t size, char *out)
{
    if (size < 3 || data[0] < 2 || (size_t)data[0] * 2 + 1 > size) return false;
    unsigned count = data[0] - 1;
    if (get16(data + 1 + count * 2)) return false;
    size_t n = 0;
    for (unsigned i = 0; i < count; ++i) {
        uint32_t cp = get16(data + 1 + i * 2);
        if (cp < 32 || (cp < 128 && strchr("/\\:\"<>|?*", (int)cp))) return false;
        if (cp >= 0xd800 && cp <= 0xdbff) {
            if (++i >= count) return false;
            uint16_t low = get16(data + 1 + i * 2);
            if (low < 0xdc00 || low > 0xdfff) return false;
            cp = 0x10000 + ((cp - 0xd800) << 10) + low - 0xdc00;
        } else if (cp >= 0xdc00 && cp <= 0xdfff) {
            return false;
        }
        // MTP limits UTF-16 units, not UTF-8 bytes. Bound the encoded component separately.
        size_t width = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
        if (n + width >= PATH_LIMIT) return false;
        if (cp <= 127) out[n++] = (char)cp;
        else if (cp <= 0x7ff) {
            out[n++] = (char)(0xc0 | (cp >> 6));
            out[n++] = (char)(0x80 | (cp & 63));
        } else if (cp <= 0xffff) {
            out[n++] = (char)(0xe0 | (cp >> 12));
            out[n++] = (char)(0x80 | (cp >> 6 & 63));
            out[n++] = (char)(0x80 | (cp & 63));
        } else {
            out[n++] = (char)(0xf0 | (cp >> 18));
            out[n++] = (char)(0x80 | (cp >> 12 & 63));
            out[n++] = (char)(0x80 | (cp >> 6 & 63));
            out[n++] = (char)(0x80 | (cp & 63));
        }
    }
    out[n] = 0;
    return n && out[n - 1] != '.' && out[n - 1] != ' ' && strncmp(out, ".nxrpg-mtp-", sizeof ".nxrpg-mtp-" - 1) != 0;
}

static bool send_bytes(MtpCore *c, const void *p, size_t n)
{
    if (c->failed || !c->write(c->context, p, n)) {
        c->failed = true;
        return false;
    }
    return true;
}

static bool receive(MtpCore *c, void *p, size_t n)
{
    if (!c->read(c->context, p, n)) {
        c->failed = true;
        return false;
    }
    return true;
}

static bool header(MtpCore *c, uint16_t type, uint16_t code, uint32_t length)
{
    unsigned char bytes[12];
    struct packet p = { bytes, 0, sizeof bytes, false };
    integer(&p, length + 12);
    word(&p, type);
    word(&p, code);
    integer(&p, c->transaction);
    return send_bytes(c, bytes, sizeof bytes);
}

static bool reply(MtpCore *c, uint16_t code, const uint32_t *values, size_t count)
{
    unsigned char bytes[32];
    struct packet p = { bytes, 0, sizeof bytes, false };
    integer(&p, (uint32_t)(12 + 4 * count));
    word(&p, 3);
    word(&p, code);
    integer(&p, c->transaction);
    for (size_t i = 0; i < count; ++i) integer(&p, values[i]);
    return send_bytes(c, bytes, p.size);
}

static uint16_t dataset(MtpCore *c, struct packet *p)
{
    if (p->failed) return 0x2002;
    if (header(c, 2, c->operation, (uint32_t)p->size) && p->size) send_bytes(c, p->bytes, p->size);
    return 0x2001;
}

static bool receive_header(MtpCore *c, uint32_t *left)
{
    unsigned char bytes[12];
    if (!receive(c, bytes, sizeof bytes)) return false;
    uint32_t length = get32(bytes);
    if (length < 12 || get16(bytes + 4) != 2 || get16(bytes + 6) != c->operation ||
        get32(bytes + 8) != c->transaction) {
        c->failed = true;
        return false;
    }
    *left = length - 12;
    return true;
}

static bool receive_data(MtpCore *c, uint32_t *length)
{
    if (!receive_header(c, length)) return false;
    if (*length > sizeof c->data) {
        c->failed = true;
        return false;
    }
    return receive(c, c->data, *length);
}

static struct object *object(MtpCore *c, uint32_t id)
{
    if (!id || id > c->used || !c->objects[id - 1].path) return NULL;
    return &c->objects[id - 1];
}

static const char *name_of(const char *path)
{
    const char *name = strrchr(path, '/');
    return name ? name + 1 : path;
}

static const char *parent_of(MtpCore *c, uint32_t id)
{
    if (!id || id == ROOT_HANDLE) return c->root;
    struct object *entry = object(c, id);
    return entry && entry->directory ? entry->path : NULL;
}

static bool joined(char *out, const char *parent, const char *name)
{
    return parent && snprintf(out, PATH_LIMIT, "%s/%s", parent, name) < PATH_LIMIT;
}

/* Chains contain handles, not pointers into the reallocatable object array. */
static unsigned path_bucket(const char *path)
{
    uint32_t hash = 2166136261u;
    while (*path) hash = (hash ^ (unsigned char)*path++) * 16777619u;
    return hash % PATH_BUCKETS;
}

static void unindex_object(MtpCore *c, uint32_t id)
{
    struct object *entry = &c->objects[id - 1];
    uint32_t *link = &c->buckets[path_bucket(entry->path)];
    while (*link && *link != id) link = &c->objects[*link - 1].next;
    if (*link) *link = entry->next;
}

static void index_object(MtpCore *c, uint32_t id)
{
    struct object *entry = &c->objects[id - 1];
    unsigned bucket = path_bucket(entry->path);
    entry->next = c->buckets[bucket];
    c->buckets[bucket] = id;
}

static void forget_tree(MtpCore *c, const char *path);

static uint32_t remember(MtpCore *c, const char *path, uint32_t parent, bool dir)
{
    unsigned bucket = path_bucket(path);
    for (uint32_t id = c->buckets[bucket]; id; id = c->objects[id - 1].next) {
        struct object *old = &c->objects[id - 1];
        if (strcmp(old->path, path)) continue;
        if (old->directory == dir && old->parent == parent) return id;
        // A replaced object must never inherit a stale delete request.
        forget_tree(c, path);
        break;
    }
    if (c->used == OBJECT_LIMIT) return 0;
    if (c->used == c->capacity) {
        size_t capacity = c->capacity ? c->capacity * 2 : 64;
        struct object *objects = realloc(c->objects, capacity * sizeof *objects);
        if (!objects) return 0;
        c->objects = objects;
        c->capacity = capacity;
    }
    char *copy = strdup(path);
    if (!copy) return 0;
    c->objects[c->used++] = (struct object){ .path = copy, .parent = parent, .next = c->buckets[bucket], .directory = dir };
    c->buckets[bucket] = (uint32_t)c->used;
    return (uint32_t)c->used;
}

static bool exists(const char *path, struct stat *st)
{
    return lstat(path, st) == 0 && (S_ISREG(st->st_mode) || S_ISDIR(st->st_mode));
}

static void forget_tree(MtpCore *c, const char *path)
{
    char prefix[PATH_LIMIT];
    size_t len = strlen(path);
    if (len >= sizeof prefix) return;
    memcpy(prefix, path, len + 1);
    for (size_t i = 0; i < c->used; ++i) {
        char *entry = c->objects[i].path;
        if (entry && strncmp(prefix, entry, len) == 0 && (entry[len] == 0 || entry[len] == '/')) {
            unindex_object(c, (uint32_t)i + 1);
            if (c->pending == i + 1) c->pending = 0;
            free(entry);
            c->objects[i].path = NULL;
        }
    }
}

#ifndef __SWITCH__
/* Descriptor-relative walks keep the POSIX backend confined even if a
 * directory is replaced with a symlink after MTP cached its handle. */
static bool remove_at(int parent, const char *name, bool directory, unsigned depth)
{
    if (!directory) return unlinkat(parent, name, 0) == 0;
    if (depth >= 64) return false;
    int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) return false;
    DIR *dir = fdopendir(fd);
    if (!dir) {
        close(fd);
        return false;
    }
    bool ok = true;
    while (ok) {
        errno = 0;
        struct dirent *child = readdir(dir);
        if (!child) {
            ok = errno == 0;
            break;
        }
        if (!strcmp(child->d_name, ".") || !strcmp(child->d_name, "..")) continue;
        struct stat st;
        if (fstatat(fd, child->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
            ok = errno == ENOENT;
        } else {
            ok = remove_at(fd, child->d_name, S_ISDIR(st.st_mode), depth + 1);
        }
    }
    if (closedir(dir) != 0) return false;
    return ok && unlinkat(parent, name, AT_REMOVEDIR) == 0;
}
#endif

static uint16_t fs_error(MtpCore *c, const char *op, const char *path, int error, unsigned rc)
{
    sd_report("mtp", op, path, error, rc);
    if (error == ENOENT || error == EIO || error == EILSEQ) sd_compare(path, true);
    snprintf(c->error, sizeof c->error, "%s errno=%d rc=0x%x: %s", op, error, rc, strerror(error));
    switch (error) {
        case ENOENT: case ENOTDIR: return 0x2009; // invalid object handle
        case EBUSY: case EAGAIN: return 0x2019;
        case EROFS: return 0x200e;
        case EACCES: case EPERM: return 0x200f;
        case ENOSPC: return 0x200c;
        case ENOTEMPTY: return 0x2012; // partial deletion
        case EINVAL: case ENAMETOOLONG: case EILSEQ: return 0x201d;
        default: return 0x2002;
    }
}

// Old name probes can contain children invisible to directory enumeration.
// Do not invoke recursive deletion anywhere inside these diagnostic sandboxes.
static bool probe_path(const MtpCore *c, const char *path)
{
    const char *name = path + strlen(c->root) + 1;
    bool check = !strncmp(name, ".nxrpg-check-", 13);
    if (!check && strncmp(name, ".nxp-", 5)) return false;
    name += check ? 13 : 5;
    size_t digits = strspn(name, "0123456789");
    if (!digits) return false;
    name += digits;
    if (!check) {
        if (!strncmp(name, "-ja", 3) || !strncmp(name, "-zh", 3)) name += 3;
        else if (!strncmp(name, "-leaf", 5)) name += 5;
        else return false;
    }
    return !*name || *name == '/';
}

static uint16_t delete_failed(MtpCore *c, struct object *entry, int error, unsigned rc)
{
    uint16_t code = fs_error(c, "delete", entry->path, error, rc);
    if (!entry->directory) return code;
    // A native recursive delete may already have removed some children.
    size_t len = strlen(entry->path);
    bool partial = false;
    for (size_t i = 0; i < c->used; ++i) {
        struct object *o = &c->objects[i];
        if (!o->path || strncmp(o->path, entry->path, len) || o->path[len] != '/') continue;
        int kind = sd_kind(o->path);
        if (kind < 0 ? errno == ENOENT || errno == ENOTDIR : kind != (int)o->directory) {
            forget_tree(c, o->path);
            partial = true;
        }
    }
    if (error == ENOTEMPTY) {
        struct SdEntry child;
        struct SdDir *dir = sd_dir_open(entry->path);
        int visible = dir ? sd_dir_next(dir, &child) : -1;
        if (dir) sd_dir_close(dir);
        const char *reason = visible == 0 ? "delete-hidden" : "delete-nonempty";
        sd_report("mtp", reason, entry->path, error, rc);
        snprintf(c->error, sizeof c->error, "%s errno=%d rc=0x%x", reason, error, rc);
        return partial ? 0x2012 : 0x200f;
    }
    return partial ? 0x2012 : code;
}

static bool delete_object(const MtpCore *c, const char *path, bool directory)
{
    size_t root_len = strlen(c->root);
    if (strncmp(path, c->root, root_len) || path[root_len] != '/' || !path[root_len + 1]) {
        errno = EACCES;
        return false;
    }
#ifdef __SWITCH__
    return sd_remove(path, directory, directory) == 0;
#else
    char relative[PATH_LIMIT];
    int n = snprintf(relative, sizeof relative, "%s", path + root_len + 1);
    if (n < 0 || (size_t)n >= sizeof relative) return false;
    int parent = open(c->root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (parent < 0) return false;
    bool ok = false;
    char *rest;
    for (char *part = strtok_r(relative, "/", &rest); part; ) {
        if (!strcmp(part, ".") || !strcmp(part, "..")) break;
        char *next = strtok_r(NULL, "/", &rest);
        if (!next) {
            ok = remove_at(parent, part, directory, 0);
            break;
        }
        int child = openat(parent, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        if (child < 0) break;
        close(parent);
        parent = child;
        part = next;
    }
    close(parent);
    return ok;
#endif
}

static void reset(MtpCore *c)
{
    for (size_t i = 0; i < c->used; ++i) free(c->objects[i].path);
    memset(c->buckets, 0, sizeof c->buckets);
    c->used = 0;
    c->session = c->pending = 0;
}

static bool scan_one(MtpCore *c, uint32_t parent, uint32_t **children, size_t *used,
                 uint16_t format, struct packet *p, uint32_t *count)
{
    const char *base = parent_of(c, parent);
    if (!base) return false;
    struct SdDir *dir = sd_dir_open(base);
    if (!dir) { sd_report("mtp", "enumerate", base, errno, sd_result()); return false; }
    bool ok = true;
    // Recurse only after closing the current directory. Avoid keeping 64
    // native SD handles and UTF-8 path buffers live on the USB worker stack.
    size_t capacity = 0;
    struct SdEntry entry;
    int next = 0;
    while (ok && !p->failed && (next = sd_dir_next(dir, &entry)) > 0) {
        const char *name = entry.name;
        if (!strncmp(name, ".nxrpg-mtp-", 11) || !strncmp(name, ".nxrpg-transfer-", 16)) continue;
        char path[PATH_LIMIT];
        if (!joined(path, base, name)) { sd_report("mtp", "join", base, ENAMETOOLONG, 0); continue; }
        bool directory = entry.directory;
        uint32_t id = remember(c, path, parent, directory);
        if (!id) {
            ok = false;
        } else {
            c->objects[id - 1].seen = c->scan_id;
            c->objects[id - 1].size = directory ? 0 : entry.size;
            if (!format || format == (directory ? FOLDER_FORMAT : FILE_FORMAT)) {
                ++*count;
                integer(p, id);
            }
            if (directory && children) {
                if (*used == capacity) {
                    capacity = capacity ? capacity * 2 : 8;
                    uint32_t *more = realloc(*children, capacity * sizeof *more);
                    if (!more) { ok = false; break; }
                    *children = more;
                }
                (*children)[(*used)++] = id;
            }
        }
    }
    if (next < 0) { sd_report("mtp", "enumerate", base, errno, sd_result()); ok = false; }
    sd_dir_close(dir);
    return ok;
}

static bool scan(MtpCore *c, uint32_t parent, bool recurse, unsigned depth,
                 uint16_t format, struct packet *p, uint32_t *count)
{
    if (depth > 64) return false;
    size_t used = 0;
    uint32_t *children = NULL;
    bool ok = scan_one(c, parent, recurse ? &children : NULL, &used, format, p, count);
    for (size_t i = 0; ok && !p->failed && i < used; ++i)
        ok = scan(c, children[i], true, depth + 1, format, p, count);
    free(children);
    return ok;
}

static void codes(struct packet *p, const uint16_t *items, size_t count)
{
    integer(p, (uint32_t)count);
    for (size_t i = 0; i < count; ++i) word(p, items[i]);
}

static const uint16_t properties[] = { 0xdc01, 0xdc02, 0xdc03, 0xdc04, 0xdc07, 0xdc0b, 0xdc41, 0xdc44 };

static uint16_t property_type(uint16_t prop)
{
    switch (prop) {
    case 0xdc01: case 0xdc0b: return 6;
    case 0xdc02: case 0xdc03: return 4;
    case 0xdc04: return 8;
    case 0xdc07: case 0xdc44: return 0xffff;
    case 0xdc41: return 10;
    default: return 0;
    }
}

static void property_value(struct packet *p, uint16_t prop, const struct object *entry,
                           uint32_t id, uint64_t size)
{
    switch (prop) {
    case 0xdc01: integer(p, STORAGE_ID); break;
    case 0xdc02: word(p, entry ? entry->directory ? FOLDER_FORMAT : FILE_FORMAT : 0); break;
    case 0xdc03: word(p, 0); break;
    case 0xdc04: wide(p, size); break;
    case 0xdc07: case 0xdc44: string(p, entry ? name_of(entry->path) : ""); break;
    case 0xdc0b: integer(p, entry && entry->parent != ROOT_HANDLE ? entry->parent : 0); break;
    case 0xdc41: wide(p, id); wide(p, STORAGE_ID); break;
    }
}

static uint16_t device_info(MtpCore *c, struct packet *p)
{
    static const uint16_t ops[] = { 0x1001, 0x1002, 0x1003, 0x1004, 0x1005, 0x1006, 0x1007, 0x1008,
        0x1009, 0x100b, 0x100c, 0x100d, 0x1019, 0x9801, 0x9802, 0x9803, 0x9804, 0x9805 };
    static const uint16_t formats[] = { FILE_FORMAT, FOLDER_FORMAT };
    word(p, 100);
    integer(p, 6);
    word(p, 100);
    string(p, "microsoft.com: 1.0;");
    word(p, 0);
    codes(p, ops, sizeof ops / sizeof ops[0]);
    integer(p, 0);
    integer(p, 0);
    integer(p, 0);
    codes(p, formats, sizeof formats / sizeof formats[0]);
    string(p, "nx.rpg");
    string(p, "nx.rpg");
    string(p, "1.0");
    string(p, "nxrpg-1");
    return dataset(c, p);
}

static uint16_t object_info(MtpCore *c, struct packet *p, struct object *entry, const struct stat *st)
{
    integer(p, STORAGE_ID);
    word(p, entry->directory ? FOLDER_FORMAT : FILE_FORMAT);
    word(p, 0);
    integer(p, entry->directory ? 0 : st->st_size >= UINT32_MAX ? UINT32_MAX : (uint32_t)st->st_size);
    word(p, 0);
    for (int i = 0; i < 6; ++i) integer(p, 0);
    integer(p, entry->parent == ROOT_HANDLE ? 0 : entry->parent);
    word(p, entry->directory ? 1 : 0);
    integer(p, 0);
    integer(p, 0);
    string(p, name_of(entry->path));
    string(p, ""); string(p, ""); string(p, "");
    return dataset(c, p);
}

void mtp_core_set_log_reader(MtpCore *c, MtpLogRead reader) { c->log_read = reader; }

static uint16_t download(MtpCore *c, const char *path, uint64_t size)
{
    if (size > UINT32_MAX - 12u) return 0x200a;
    // Horizon can reject a second open while the launcher is appending.
    // Read exactly the prefix advertised to WPD, never chase new log lines.
    const bool launcher = !strcmp(path + strlen(c->root), "/logs/launcher.log");
    size_t first = size > sizeof c->data ? sizeof c->data : (size_t)size;
    int active = launcher && c->log_read ? c->log_read(path, 0, c->data, first) : 0;
    if (active < 0) return fs_error(c, "log-read", path, EIO, 0);
    int fd = -1;
    if (!active) {
        struct stat st;
        if (lstat(path, &st)) return fs_error(c, "download-stat", path, errno, 0);
        if (!S_ISREG(st.st_mode)) return fs_error(c, "download-kind", path, EACCES, 0);
        if ((uint64_t)st.st_size != size) return fs_error(c, "download-changed", path, EBUSY, 0);
        fd = sd_open(path, O_RDONLY);
        if (fd < 0) return fs_error(c, "download-open", path, errno, sd_result());
    }
    uint64_t left = size;
    if (c->progress) c->progress(c->context, path, 0, size, false, true, false);
    if (header(c, 2, c->operation, (uint32_t)size)) {
        while (left) {
            size_t count = left > sizeof c->data ? sizeof c->data : (size_t)left;
            // Read into the transfer buffer without a second stdio buffer.
            if (active && left != size && c->log_read(path, size - left, c->data, count) != 1) {
                fs_error(c, "log-read", path, EIO, 0);
                c->failed = true;
                break;
            }
            size_t filled = active ? count : 0;
            while (filled < count) {
                ssize_t n = read(fd, c->data + filled, count - filled);
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) {
                    fs_error(c, "download-read", path, n < 0 ? errno : EIO, 0);
                    c->failed = true;
                    break;
                }
                filled += (size_t)n;
            }
            if (c->failed) break;
            if (!send_bytes(c, c->data, count)) break;
            left -= count;
            if (c->progress) c->progress(c->context, path, size - left, size, false, true, false);
        }
    }
    if (fd >= 0) close(fd);
    if (c->progress) c->progress(c->context, path, size - left, size, true, !c->failed && left == 0, false);
    return 0x2001;
}

static uint16_t prepare_upload(MtpCore *c, uint32_t parent, uint32_t *params, size_t *n)
{
    uint32_t size;
    char name[PATH_LIMIT], path[PATH_LIMIT];
    struct object *abandoned = object(c, c->pending);
    if (abandoned) forget_tree(c, abandoned->path);
    c->pending = 0;
    if (!receive_data(c, &size) || size < 55 || !decode_name(c->data + 52, size - 52, name)) return 0x201d;
    if (parent == 0) parent = ROOT_HANDLE;
    if (!joined(path, parent_of(c, parent), name)) return 0x201a;
    struct stat st;
    if (lstat(path, &st) == 0) return 0x200f;
    if (errno != ENOENT) return fs_error(c, "upload-stat", path, errno, 0);
    bool dir = get16(c->data + 4) == FOLDER_FORMAT;
    // The absence check above confirmed this is a new object.
    for (uint32_t h = c->buckets[path_bucket(path)]; h; h = c->objects[h - 1].next) {
        if (!strcmp(c->objects[h - 1].path, path)) { forget_tree(c, path); break; }
    }
    uint32_t id = remember(c, path, parent, dir);
    if (!id) return 0x2002;
    if (dir && sd_mkdir(path) < 0) {
        const uint16_t failure = fs_error(c, "mkdir", path, errno, sd_result());
        forget_tree(c, path);
        return failure;
    }
    c->size = get32(c->data + 8);
    c->pending = dir ? 0 : id;
    params[0] = STORAGE_ID;
    params[1] = parent;
    params[2] = id;
    *n = 3;
    return 0x2001;
}

static bool write_all(int fd, const unsigned char *buf, size_t n, uint32_t *written)
{
    while (n) {
        ssize_t w = write(fd, buf, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (w == 0) { errno = EIO; return false; }
        *written += (uint32_t)w;
        buf += (size_t)w;
        n -= (size_t)w;
    }
    return true;
}

static void *writer_main(void *arg)
{
    MtpCore *c = arg;
    pthread_mutex_lock(&c->w_lock);
    for (;;) {
        while (!c->w_count && !c->w_stop)
            pthread_cond_wait(&c->w_cond, &c->w_lock);
        if (c->w_stop && !c->w_count)
            break;
        size_t slot = c->w_tail;
        size_t n = c->sizes[slot];
        int fd = c->w_fd;
        bool err = c->w_error;
        c->w_busy = true;
        pthread_mutex_unlock(&c->w_lock);

        bool ok = !err && fd >= 0 && write_all(fd, c->ring[slot], n, &c->written);
        int saved = errno;

        pthread_mutex_lock(&c->w_lock);
        if (!ok && !err) { c->w_error = true; c->w_errno = saved; }
        c->w_tail = (slot + 1) % WRITE_SLOTS;
        --c->w_count;
        c->w_busy = false;
        // The producer only waits on full or while draining at file end.
        if (!c->w_count || c->w_count == WRITE_SLOTS - 1) pthread_cond_signal(&c->w_cond);
    }
    pthread_mutex_unlock(&c->w_lock);
    return NULL;
}

static int open_temp(MtpCore *c, const char *parent, char *temporary)
{
    if (!parent) return -1;
    for (int tries = 0; tries < 16; ++tries) {
        if (snprintf(temporary, PATH_LIMIT, "%s/.nxrpg-mtp-%08x", parent, ++c->temp_seq) >= PATH_LIMIT)
            return -1;
        int fd = sd_open(temporary, O_WRONLY | O_CREAT | O_EXCL);
        if (fd >= 0) return fd;
        if (errno != EEXIST) return -1;
    }
    return joined(temporary, parent, ".nxrpg-mtp-XXXXXX") ? mkstemp(temporary) : -1;
}

static uint16_t upload(MtpCore *c)
{
    uint32_t left;
    struct object *entry = object(c, c->pending);
    c->pending = 0;
    if (!receive_header(c, &left)) {
        snprintf(c->error, sizeof c->error, "USB header");
        return 0x2002;
    }
    uint32_t total = left;
    c->written = 0;
    const char *failure = !entry ? "metadata" : total != c->size ? "size" : NULL;
    char temporary[PATH_LIMIT];
    int fd = (entry && total == c->size) ? open_temp(c, parent_of(c, entry->parent), temporary) : -1;
    bool ok = fd >= 0;
    int saved = 0;
    if (!ok && !failure) { failure = "create"; saved = errno; }
    if (ok && c->progress) c->progress(c->context, entry->path, 0, total, false, true, true);

    // No second chunk to receive in parallel: skip the writer handoff.
    if (total <= CHUNK) {
        if (total && !receive(c, c->data, total)) {
            ok = false;
        } else {
            left = 0;
            if (ok && !write_all(fd, c->data, total, &c->written)) {
                failure = "write"; saved = errno; ok = false;
            }
        }
    } else {
#ifdef __SWITCH__
        // Reserve the validated payload once. On failure drain the container,
        // unlink the private file and keep the next transaction in sync.
        if (ok && ftruncate(fd, (off_t)total) != 0 && errno != ENOSYS && errno != ENOTSUP) {
            failure = "reserve"; saved = errno; ok = false;
        }
#endif
        pthread_mutex_lock(&c->w_lock);
        c->w_fd = fd;
        c->w_errno = 0;
        c->w_error = !ok;
        pthread_mutex_unlock(&c->w_lock);

        while (left) {
            size_t count = left > CHUNK ? CHUNK : left;
            pthread_mutex_lock(&c->w_lock);
            while (c->w_count == WRITE_SLOTS)
                pthread_cond_wait(&c->w_cond, &c->w_lock);
            size_t slot = c->w_head;
            bool err = c->w_error;
            pthread_mutex_unlock(&c->w_lock);

            unsigned char *dst = err ? c->data : c->ring[slot];
            if (!receive(c, dst, count)) {
                ok = false;
                break;
            }
            if (!err) {
                pthread_mutex_lock(&c->w_lock);
                c->sizes[slot] = count;
                c->w_head = (slot + 1) % WRITE_SLOTS;
                if (++c->w_count == 1) pthread_cond_signal(&c->w_cond);
                pthread_mutex_unlock(&c->w_lock);
            }
            left -= (uint32_t)count;
            if (ok && !err && left && c->progress) c->progress(c->context, entry->path, total - left, total, false, true, true);
        }

        pthread_mutex_lock(&c->w_lock);
        while (c->w_count || c->w_busy)
            pthread_cond_wait(&c->w_cond, &c->w_lock);
        if (c->w_error && !failure) {
            failure = "write"; saved = c->w_errno; ok = false;
        }
        c->w_fd = -1;
        pthread_mutex_unlock(&c->w_lock);
    }

    if (!ok && !failure) failure = "USB read";
    if (ok && c->written != total) { failure = "short write"; ok = false; }
    if (fd >= 0) {
        if (ok && fsync(fd) != 0) { failure = "sync"; saved = errno; ok = false; }
        if (close(fd) != 0 && ok) { failure = "close"; saved = errno; ok = false; }
    }
    if (ok && sd_rename(temporary, entry->path) != 0) { failure = "rename"; saved = errno; ok = false; }
    if (!ok) {
        snprintf(c->error, sizeof c->error, "%s errno=%d written=%u rx=%u total=%u meta=%u",
                 failure, saved, (unsigned)c->written, (unsigned)(total-left), (unsigned)total, (unsigned)c->size);
        sd_report("mtp", failure, entry ? entry->path : "", saved, !strcmp(failure, "rename") ? sd_result() : 0);
        if (fd >= 0) sd_remove(temporary, false, false);
    }
    if (c->progress) c->progress(c->context, entry ? entry->path : "", total - left, total, true, ok, true);
    if (ok && entry) entry->size = total;
    if (!ok && entry) forget_tree(c, entry->path);
    return ok ? 0x2001 : saved == ENOSPC ? 0x200c : 0x2007;
}

static uint16_t move_object(MtpCore *c, uint32_t id, struct object *entry, uint32_t parent, const char *name)
{
    const char *base = parent_of(c, parent);
    char target[PATH_LIMIT];
    struct stat st;
    if (!joined(target, base, name)) return 0x201a;
    if (!strcmp(target, entry->path)) return 0x2001;
    size_t len = strlen(entry->path);
    if (entry->directory && !strncmp(entry->path, target, len) && target[len] == '/') return 0x201d;
    if (lstat(target, &st) == 0) return 0x200f;
    if (errno != ENOENT) return fs_error(c, "rename-stat", target, errno, 0);
    char *next = strdup(target);
    if (!next) return 0x2002;
    if (sd_rename(entry->path, target)) {
        const uint16_t failure = fs_error(c, "rename", target, errno, sd_result());
        free(next);
        return failure;
    }
    char *old = entry->path;
    unindex_object(c, id);
    entry->path = next;
    index_object(c, id);
    entry->parent = parent;
    for (size_t i = 0; i < c->used; ++i) {
        struct object *child = &c->objects[i];
        if (!child->path || i + 1 == id || strncmp(old, child->path, len) || child->path[len] != '/') continue;
        size_t total = strlen(target) + strlen(child->path + len) + 1;
        char *updated = malloc(total);
        if (updated) snprintf(updated, total, "%s%s", target, child->path + len);
        unindex_object(c, (uint32_t)i + 1);
        free(child->path);
        child->path = updated;
        if (updated) index_object(c, (uint32_t)i + 1);
    }
    free(old);
    return 0x2001;
}

static uint16_t handle(MtpCore *c, uint32_t *args, uint32_t *response, size_t *count)
{
    struct packet p = { c->data, 0, sizeof c->data, false };
    if (c->operation == 0x1001) return device_info(c, &p);
    if (c->operation == 0x1002) {
        if (!args[0]) return 0x201d;
        if (c->session) return 0x201e;
        c->session = args[0];
        return 0x2001;
    }
    if (!c->session) return 0x2003;
    struct object *entry = object(c, args[0]);
    struct stat st;
    // Storage IDs and property codes can numerically coincide with handles.
    bool needs_object = c->operation == 0x1008 || c->operation == 0x1009 ||
                        c->operation == 0x1019 || (c->operation >= 0x9803 && c->operation <= 0x9805);
    // Metadata must match the SD enumeration even if a second path lookup
    // through libc fails. Actual reads and mutations still check live paths.
    bool metadata = c->operation == 0x1008 || c->operation == 0x1009 || c->operation == 0x9803 || c->operation == 0x9805;
    bool present = needs_object && entry && args[0] != c->pending;
    if (present && metadata) st.st_size = (off_t)entry->size;
    else if (present) present = exists(entry->path, &st) && !!S_ISDIR(st.st_mode) == entry->directory;
    uint16_t prop = (uint16_t)args[1];
    switch (c->operation) {
    case 0x1003: reset(c); return 0x2001;
    case 0x1004: integer(&p, 1); integer(&p, STORAGE_ID); break;
    case 0x1005: {
        if (args[0] != STORAGE_ID) return 0x2008;
        struct statvfs volume = { 0 };
        statvfs(c->root, &volume);
        word(&p, 4); word(&p, 2); word(&p, 0);
        wide(&p, (uint64_t)volume.f_blocks * volume.f_frsize);
        wide(&p, (uint64_t)volume.f_bavail * volume.f_frsize);
        integer(&p, UINT32_MAX);
        string(&p, "nx.rpg"); string(&p, "nx.rpg");
        break;
    }
    case 0x1006: case 0x1007: {
        if (args[0] != STORAGE_ID && args[0] != UINT32_MAX && args[0] != 0) return 0x2008;
        uint32_t n = 0;
        integer(&p, 0);
        bool all = !args[2];
        ++c->scan_id;
        if (!scan(c, all ? ROOT_HANDLE : args[2], all, 0, prop, &p, &n)) return 0x2009;
        if (p.failed) return 0x2002;
        // Only a complete scan is authoritative. Filtered results still visit
        // both file types. Never retire an in-flight SendObject reservation.
        for (size_t i = 0; i < c->used; ++i) {
            struct object *o = &c->objects[i];
            if (o->path && (all || o->parent == args[2]) && o->seen != c->scan_id && i + 1 != c->pending)
                forget_tree(c, o->path);
        }
        struct packet prefix = { p.bytes, 0, 4, false };
        integer(&prefix, n);
        if (c->operation == 0x1006) {
            response[0] = n;
            *count = 1;
            return 0x2001;
        }
        break;
    }
    case 0x1008: return present ? object_info(c, &p, entry, &st) : 0x2009;
    case 0x1009:
        if (!present || entry->directory) {
            snprintf(c->error, sizeof c->error, "download-handle id=%u tx=%u", args[0], c->transaction);
            return 0x2009;
        }
        return download(c, entry->path, entry->size);
    case 0x100b: {
        if (!entry) return fs_error(c, "delete-handle", "", ENOENT, 0);
        const int kind = sd_kind(entry->path);
        if (kind < 0 || kind != (int)entry->directory) {
            int error = kind < 0 ? errno : EBUSY;
            uint16_t failure = fs_error(c, "delete-stat", entry->path, error, kind < 0 ? sd_result() : 0);
            if (kind >= 0 || error == ENOENT || error == ENOTDIR) forget_tree(c, entry->path);
            return failure;
        }
        if (probe_path(c, entry->path)) return fs_error(c, "delete-probe", entry->path, EACCES, 0);
        if (!delete_object(c, entry->path, entry->directory))
            return delete_failed(c, entry, errno, sd_result());
        forget_tree(c, entry->path);
        return 0x2001;
    }
    case 0x100c: return prepare_upload(c, args[1], response, count);
    case 0x100d: return upload(c);
    case 0x1019:
        if (!present) return 0x2009;
        if (args[1] != STORAGE_ID && args[1] != 0) return 0x2008;
        return move_object(c, args[0], entry, args[2] ? args[2] : ROOT_HANDLE, name_of(entry->path));
    case 0x9801:
        codes(&p, properties, sizeof properties / sizeof properties[0]);
        break;
    case 0x9802: {
        uint16_t type = property_type((uint16_t)args[0]);
        if (!type) return 0xa801;
        word(&p, (uint16_t)args[0]); word(&p, type);
        const unsigned char writable = args[0] == 0xdc07 || args[0] == 0xdc44;
        raw(&p, &writable, 1);
        property_value(&p, (uint16_t)args[0], NULL, 0, 0);
        integer(&p, 0);
        const unsigned char form = 0;
        raw(&p, &form, 1);
        break;
    }
    case 0x9803:
        if (!present) return 0x2009;
        if (!property_type(prop)) return 0xa801;
        property_value(&p, prop, entry, args[0], entry->directory ? 0 : (uint64_t)st.st_size);
        break;
    case 0x9804: {
        uint32_t length;
        char name[PATH_LIMIT];
        if (!receive_data(c, &length)) return 0x2002;
        if (!present) return 0x2009;
        // Windows WPD can set Name to a display label without the extension.
        // Only ObjectFileName changes the actual name on disk.
        if (prop == 0xdc44) return 0x2001;
        if (prop != 0xdc07) return 0xa801;
        if (!decode_name(c->data, length, name)) return 0x201d;
        return move_object(c, args[0], entry, entry->parent, name);
    }
    case 0x9805: {
        if (!present) return 0x2009;
        uint32_t requested = args[2];
        if (requested != UINT32_MAX && !property_type((uint16_t)requested)) return 0xa801;
        integer(&p, requested == UINT32_MAX ? sizeof properties / sizeof properties[0] : 1);
        for (size_t i = 0; i < sizeof properties / sizeof properties[0]; ++i) {
            uint16_t code = properties[i];
            if (requested != UINT32_MAX && requested != code) continue;
            integer(&p, args[0]); word(&p, code); word(&p, property_type(code));
            property_value(&p, code, entry, args[0], entry->directory ? 0 : (uint64_t)st.st_size);
        }
        break;
    }
    default: return 0x2005;
    }
    return dataset(c, &p);
}

MtpCore *mtp_core_new(const char *root, MtpRead read, MtpWrite write, MtpProgress progress, void *context)
{
#ifdef __SWITCH__
    MtpCore *c = memalign(_Alignof(MtpCore), sizeof *c);
    if (!c) return NULL;
#else
    void *memory = NULL;
    if (posix_memalign(&memory, _Alignof(MtpCore), sizeof(MtpCore)) != 0) return NULL;
    MtpCore *c = memory;
#endif
    memset(c, 0, sizeof *c);
    c->root = strdup(root);
    if (!c->root) {
        free(c);
        return NULL;
    }
    c->read = read;
    c->write = write;
    c->progress = progress;
    c->context = context;
    c->w_fd = -1;
    pthread_mutex_init(&c->w_lock, NULL);
    pthread_cond_init(&c->w_cond, NULL);
    if (pthread_create(&c->writer, NULL, writer_main, c) == 0) {
        c->w_started = true;
    } else {
        pthread_cond_destroy(&c->w_cond);
        pthread_mutex_destroy(&c->w_lock);
        free(c->root);
        free(c);
        return NULL;
    }
    return c;
}

const char *mtp_core_error(const MtpCore *c) { return c->error; }

bool mtp_core_step(MtpCore *c)
{
    c->error[0] = 0;
    unsigned char bytes[20];
    if (!receive(c, bytes, 12)) return false;
    uint32_t length = get32(bytes);
    if (length < 12 || length > 32 || length % 4 || get16(bytes + 4) != 1) return false;
    c->operation = get16(bytes + 6);
    c->transaction = get32(bytes + 8);
    uint32_t args[5] = { 0 }, result[5];
    if (length > 12 && !receive(c, bytes, length - 12)) return false;
    for (size_t i = 0; i < (length - 12) / 4; ++i) args[i] = get32(bytes + i * 4);
    size_t count = 0;
    uint16_t code = handle(c, args, result, &count);
    if (c->operation == 0x100c && code != 0x2001 && !c->error[0])
        snprintf(c->error, sizeof c->error, "metadata MTP=0x%04x", (unsigned)code);
    return !c->failed && reply(c, code, result, count);
}

void mtp_core_free(MtpCore *c)
{
    if (!c) return;
    if (c->w_started) {
        pthread_mutex_lock(&c->w_lock);
        c->w_stop = true;
        pthread_cond_broadcast(&c->w_cond);
        pthread_mutex_unlock(&c->w_lock);
        pthread_join(c->writer, NULL);
        pthread_cond_destroy(&c->w_cond);
        pthread_mutex_destroy(&c->w_lock);
    }
    reset(c);
    free(c->objects);
    free(c->root);
    free(c);
}
