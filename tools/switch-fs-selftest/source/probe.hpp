#pragma once

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace selftest {
using std::string;
using std::string_view;
using namespace std::string_view_literals;
constexpr string_view payload = "FS test\0中文かな\xff"sv;
constexpr string_view mount = "sdmc:";
constexpr size_t path_capacity = 0x301;
#ifdef __SWITCH__
static_assert(path_capacity == FS_MAX_PATH);
#endif

struct Test {
    string label;
    std::vector<string> dirs;
    string src, dst;
    size_t length = 0;  // desired full device path in the fixed-leaf sweep
};

inline std::vector<Test> cases() {
    const string large(200, 'a');
    std::vector<Test> tests = {
        {"ascii", {"English"}, "sample.txt", "renamed.txt"},
        {"to_zh", {}, "sample.txt", "中文.txt"},
        {"to_ja", {}, "sample.txt", "かな.txt"},
        {"zh_file", {}, "中文文件", "改名文件"},
        {"ja_file", {}, "かなかな", "カタカナ"},
        {"zh_dir", {"中文目录"}, "中文文件", "新文件"},
        {"ja_dir", {"かなフォルダ"}, "テスト", "リネーム"},
        {"short", {}, "a", "b"},
        {"symbols", {"A & B (2)"}, "a ~ b + #1.txt", "c - d [2].txt"},
        {"mixed", {"音乐 ~测试~"}, "画像 - コピー.png", "校验 - リネーム.bin"},
        {"long204@250", {}, large + ".txt", large + "-2.txt"},
        {"long204@265", {string(14, 'p')}, large + ".txt", large + "-2.txt"},
    };
    // Keep the leaf at 8 bytes, vary only the directory prefix. Both sides
    // of the rename have the same byte count. Cover the 255/260/265 edges.
    for (size_t n : {64, 96, 128, 160, 192, 208, 224, 240, 248, 252, 253, 254,
                     255, 256, 257, 258, 259, 260, 261, 262, 263, 264, 265, 266,
                     267, 268, 272, 280, 300, 320, 384, 512}) {
        tests.push_back({"len" + std::to_string(n), {}, "file.txt", "next.txt", n});
    }
    return tests;
}

inline string box_name(const string& root, bool native, size_t i) {
    return root + (native ? "/n" : "/s") + (i < 10 ? "0" : "") + std::to_string(i);
}

inline bool plan(Test& test, const string& box) {
    if (!test.length) return true;
    const size_t minimum = box.size() + 1 + test.src.size();
    if (test.length < minimum) return false;
    size_t extra = test.length - minimum;
    while (extra) {
        if (extra == 1) return false;
        size_t part = std::min<size_t>(extra, 97);
        if (extra - part == 1) --part;
        test.dirs.push_back(string(part - 1, 'p'));
        extra -= part;
    }
    return true;
}

inline string hex(string_view bytes) {
    constexpr char table[] = "0123456789abcdef";
    string result;
    result.reserve(bytes.size() * 2);
    for (unsigned char ch : bytes) {
        result += table[ch >> 4];
        result += table[ch & 15];
    }
    return result;
}

inline string printable(string_view s) {
    string result;
    for (unsigned char c : s) {
        if (c < 32 || c == 127 || c == '"' || c == '\\') {
            result += "\\x";
            result += hex(string_view(reinterpret_cast<const char*>(&c), 1));
        } else result += static_cast<char>(c);
    }
    return result;
}

inline string describe(const char* field, string_view path) {
    const string k(field);
    string out = " " + k + "=\"" + printable(path) + "\" " + k + "_bytes=" +
                 std::to_string(path.size()) + " " + k + "_hex=" + hex(path);
    if (path.starts_with("sdmc:/")) {
        path.remove_prefix(mount.size());
        out += " " + k + "_fs_bytes=" + std::to_string(path.size()) + " " + k + "_fs_hex=" + hex(path);
    }
    return out;
}

inline string code_hex(unsigned rc) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%x", rc);
    return text;
}

inline string result_text(unsigned rc) {
    return "result=" + code_hex(rc) + " module=" + std::to_string(rc & 511u) +
           " desc=" + std::to_string((rc >> 9) & 8191u) + " errno=NA";
}

// Device prefix is not part of an IFileSystem path. libnx passes the full
// fixed-size buffer over IPC, so even its unused tail must be initialized.
struct RawPath {
    char data[path_capacity]{};
    bool pack(string_view p) {
        if (!p.starts_with("sdmc:/switch/fs-selftest-") || p.find('\0') != p.npos) return false;
        p.remove_prefix(mount.size());
        if (p.size() >= sizeof data || p.find_first_of("\\:") != p.npos) return false;
        auto rest = p.substr(1);
        for (;;) {
            size_t slash = rest.find('/');
            auto part = rest.substr(0, slash);
            if (part.empty() || part == "." || part == "..") return false;
            if (slash == rest.npos) break;
            rest.remove_prefix(slash + 1);
        }
        std::memset(data, 0, sizeof data);
        std::memcpy(data, p.data(), p.size());
        return true;
    }
};

struct Log {
    FILE* stream;
    bool healthy = true;
    void line(const string& text) {
        if (healthy && std::fprintf(stream, "%s\n", text.c_str()) < 0) healthy = false;
    }
    void sync() {
        if (healthy && (std::fflush(stream) || ::fsync(fileno(stream)))) healthy = false;
    }
};

struct Trace {
    Log& log;
    string prefix;
    string first;
    string failure_path;
    bool record(const string& op, const string& path, bool ok, const string& fields,
                const string& code, const string& target = {}) {
        if (!ok && first.empty()) {
            first = op + ":" + code;
            failure_path = path;
        }
        log.line(prefix + " op=" + op + " status=" + (ok ? "OK " : "FAIL ") + fields +
                 describe("src", path) + (target.empty() ? "" : describe("dst", target)));
        return ok;
    }
    bool posix(const char* op, const string& path, int error, const string& target = {}) {
        return record(op, path, !error, "result=NA errno=" + std::to_string(error), std::to_string(error), target);
    }
    bool native(const char* op, const string& path, unsigned rc, const string& target = {}) {
        return record(op, path, rc == 0, result_text(rc), code_hex(rc), target);
    }
    bool check(const char* op, const string& path, bool ok, const string& extra = {}) {
        return record(op, path, ok, "result=NA errno=NA " + extra, "mismatch");
    }
    void no_result(const char* op, const string& path) {
        log.line(prefix + " op=" + op + " status=void result=NA errno=NA" + describe("src", path));
    }
    void observe(const string& path, const string& name, const string& expected) {
        log.line(prefix + " op=entry result=NA errno=NA exact=" + std::to_string(name == expected) +
                 describe("dir", path) + describe("name", name));
    }
};

struct Standard {
    Trace& t;
    bool mkdir(const string& p) { return t.posix("mkdir", p, ::mkdir(p.c_str(), 0700) ? errno : 0); }
    bool rmdir(const string& p) { return t.posix("rmdir", p, ::rmdir(p.c_str()) ? errno : 0); }
    bool remove(const string& p) { return t.posix("unlink", p, ::unlink(p.c_str()) ? errno : 0); }
    bool rename(const string& from, const string& to) {
        return t.posix("rename", from, ::rename(from.c_str(), to.c_str()) ? errno : 0, to);
    }
    bool write(const string& p) {
        int fd = ::open(p.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
        if (!t.posix("create-open", p, fd < 0 ? errno : 0)) return false;
        const ssize_t n = ::write(fd, payload.data(), payload.size());
        bool ok = t.posix("write", p, n < 0 ? errno : 0) &&
                  t.check("write-size", p, n == static_cast<ssize_t>(payload.size()), "bytes=" + std::to_string(n));
        if (ok) ok = t.posix("fsync", p, ::fsync(fd) ? errno : 0);
        return t.posix("close-write", p, ::close(fd) ? errno : 0) && ok;
    }
    bool read(const string& p) {
        int fd = ::open(p.c_str(), O_RDONLY);
        if (!t.posix("reopen", p, fd < 0 ? errno : 0)) return false;
        std::array<char, payload.size() + 1> bytes{};
        ssize_t n = ::read(fd, bytes.data(), bytes.size());
        bool ok = t.posix("read", p, n < 0 ? errno : 0) &&
                  t.check("compare", p, n == static_cast<ssize_t>(payload.size()) &&
                          std::memcmp(bytes.data(), payload.data(), payload.size()) == 0, "bytes=" + std::to_string(n));
        return t.posix("close-read", p, ::close(fd) ? errno : 0) && ok;
    }
    bool list(const string& dir, const string& expected, bool directory = false) {
        DIR* d = ::opendir(dir.c_str());
        if (!t.posix("opendir", dir, d ? 0 : errno)) return false;
        size_t count = 0;
        bool ok = true;
        for (;;) {
            errno = 0;
            const auto* entry = ::readdir(d);
            const int err = errno;
            if (!entry) { ok = t.posix("readdir-end", dir, err) && ok; break; }
            const size_t len = strnlen(entry->d_name, sizeof entry->d_name);
            const string name(entry->d_name, len);
            if (!len || len == sizeof entry->d_name) ok = false;
            if (name == "." || name == "..") continue;
            t.posix("readdir", dir, 0);
            if (entry->d_type != (directory ? DT_DIR : DT_REG)) ok = false;
            t.observe(dir, name, expected);
            ++count;
            if (name != expected) ok = false;
            if (count >= 32) { ok = false; break; }
        }
        if (!t.posix("closedir", dir, ::closedir(d) ? errno : 0)) ok = false;
        return t.check("list", dir, ok && count == (expected.empty() ? 0u : 1u),
                       "count=" + std::to_string(count) + describe("expected", expected));
    }
};

#ifdef __SWITCH__
struct Native {
    Trace& t;
    FsFileSystem* fs;
    bool pack(RawPath& out, const string& path) {
        return out.pack(path) || t.check("pack", path, false);
    }
    bool mkdir(const string& p) {
        RawPath raw;
        return pack(raw, p) && t.native("mkdir", p, fsFsCreateDirectory(fs, raw.data));
    }
    bool rmdir(const string& p) {
        RawPath raw;
        return pack(raw, p) && t.native("rmdir", p, fsFsDeleteDirectory(fs, raw.data));
    }
    bool remove(const string& p) {
        RawPath raw;
        return pack(raw, p) && t.native("unlink", p, fsFsDeleteFile(fs, raw.data));
    }
    bool rename(const string& from, const string& to) {
        RawPath src, dst;
        return pack(src, from) && pack(dst, to) &&
               t.native("rename", from, fsFsRenameFile(fs, src.data, dst.data), to);
    }
    bool write(const string& p) {
        RawPath raw;
        FsFile file{};
        if (!pack(raw, p) || !t.native("create", p, fsFsCreateFile(fs, raw.data, payload.size(), 0)) ||
            !t.native("open-write", p, fsFsOpenFile(fs, raw.data, FsOpenMode_Write, &file))) return false;
        const bool ok = t.native("write", p, fsFileWrite(&file, 0, payload.data(), payload.size(), FsWriteOption_None)) &&
                        t.native("flush", p, fsFileFlush(&file));
        fsFileClose(&file);
        t.no_result("close-write", p);
        return ok;
    }
    bool read(const string& p) {
        RawPath raw;
        FsFile file{};
        if (!pack(raw, p) || !t.native("reopen", p, fsFsOpenFile(fs, raw.data, FsOpenMode_Read, &file))) return false;
        std::array<char, payload.size() + 1> bytes{};
        u64 n = 0;
        const bool ok = t.native("read", p, fsFileRead(&file, 0, bytes.data(), bytes.size(), FsReadOption_None, &n)) &&
                        t.check("compare", p, n == payload.size() &&
                            std::memcmp(bytes.data(), payload.data(), payload.size()) == 0, "bytes=" + std::to_string(n));
        fsFileClose(&file);
        t.no_result("close-read", p);
        return ok;
    }
    bool list(const string& dir, const string& expected, bool directory = false) {
        RawPath raw;
        FsDir d{};
        if (!pack(raw, dir) || !t.native("opendir", dir, fsFsOpenDirectory(fs, raw.data,
              FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &d))) return false;
        s64 reported = -1;
        bool ok = t.native("dir-count", dir, fsDirGetEntryCount(&d, &reported));
        size_t count = 0;
        for (;;) {
            FsDirectoryEntry entry{};
            s64 n = 0;
            if (!t.native("readdir", dir, fsDirRead(&d, &n, 1, &entry))) { ok = false; break; }
            if (!n) break;
            const auto len = strnlen(entry.name, sizeof entry.name);
            const string name(entry.name, len);
            t.observe(dir, name, expected);
            ++count;
            if (entry.type != (directory ? FsDirEntryType_Dir : FsDirEntryType_File)) ok = false;
            if (n != 1 || !len || len == sizeof entry.name || count >= 32) { ok = false; break; }
            if (name != expected) ok = false;
        }
        fsDirClose(&d);
        t.no_result("closedir", dir);
        return t.check("list", dir, ok && reported == static_cast<s64>(count) && count == (expected.empty() ? 0u : 1u),
                       "count=" + std::to_string(count) + " reported=" + std::to_string(reported) + describe("expected", expected));
    }
};
#endif

inline bool component(string_view name) {
    return !name.empty() && name != "." && name != ".." && name.find_first_of("/\\:") == name.npos &&
           name.find('\0') == name.npos;
}

// No deletion based on enumerated names. An unexpected listing, even when
// a direct read works, is evidence: stop mutating this case immediately.
template<class IO>
bool run_case(IO& io, const string& box, const Test& test) {
    Trace& t = io.t;
    if (!component(test.src) || !component(test.dst) || test.src == test.dst ||
        !std::all_of(test.dirs.begin(), test.dirs.end(), component)) return t.check("unsafe-case", box, false);
    std::vector<string> dirs{box};
    for (const auto& part : test.dirs) dirs.push_back(dirs.back() + "/" + part);
    const string& parent = dirs.back();
    const string src = parent + "/" + test.src;
    const string dst = parent + "/" + test.dst;
    t.log.line(t.prefix + " op=plan" + describe("src", src) + describe("dst", dst));
    if (test.length && (src.size() != test.length || dst.size() != test.length)) return t.check("length", src, false);
    if (!io.mkdir(box) || !io.list(box, {})) return false;
    for (size_t i = 1; i < dirs.size(); ++i) {
        if (!io.mkdir(dirs[i])) { io.list(dirs[i-1], {}); return false; }
        if (!io.list(dirs[i-1], test.dirs[i-1], true) || !io.list(dirs[i], {})) return false;
    }
    if (!io.write(src)) { io.list(parent, {}); return false; }
    const bool listed = io.list(parent, test.src);
    if (!io.read(src) || !listed) return false;
    if (!io.rename(src, dst)) { io.list(parent, test.src); return false; }
    const bool renamed = io.list(parent, test.dst);
    if (!io.read(dst) || !renamed) return false;
    if (!io.remove(dst)) { io.list(parent, test.dst); return false; }
    if (!io.list(parent, {})) return false;
    for (size_t i = dirs.size(); i-- > 0;) {
        if (!io.rmdir(dirs[i])) { io.list(dirs[i], {}); return false; }
        if (i && !io.list(dirs[i-1], {})) return false;
    }
    return true;
}
} // namespace selftest
