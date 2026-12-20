#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <algorithm>
namespace nxglyph {
// A cmap hit can still refer to an empty outline. Inspect only visible
// symbols: whitespace and combining marks must retain their normal advances.
inline bool symbol(uint32_t cp) {
    return (cp >= 0x2190 && cp <= 0x2bff) || cp == 0xb1 || cp == 0xd7 || cp == 0xf7;
}
inline bool cjk(uint32_t cp) {
    return (cp >= 0x2e80 && cp <= 0x9fff) || (cp >= 0xac00 && cp <= 0xd7af) ||
           (cp >= 0xf900 && cp <= 0xfaff) || (cp >= 0xff00 && cp <= 0xffef) ||
           (cp >= 0x20000 && cp <= 0x323af);
}
// One core process hosts one game. Bound disk traffic even on damaged text.
struct MissLog {
    uint32_t seen[64] = {};
    unsigned count = 0;
    bool first(uint32_t cp) {
        if (cp < 32 || (cp >= 0x7f && cp < 0xa0) || cp > 0x10ffff ||
            (cp >= 0xd800 && cp <= 0xdfff) || count == 64 ||
            std::find(seen, seen + count, cp) != seen + count) return false;
        seen[count++] = cp;
        return true;
    }
    static void write(uint32_t cp, const char *engine, std::string fonts, const char *path = nullptr) {
        char text[5] = {};
        int n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
        uint32_t value = cp;
        for (int i = n - 1; i > 0; --i) { text[i] = char(0x80 | (value & 63)); value >>= 6; }
        text[0] = char(value | (n == 1 ? 0 : n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0));
        for (char &c : fonts) if (static_cast<unsigned char>(c) < 32) c = ' ';
        FILE *out = path && *path ? std::fopen(path, "a") : nullptr;
        if (!out) out = stderr;
        std::fprintf(out, "[WARN][glyph] engine=%s char=%s U+%04X tried=%s\n", engine, text,
                     static_cast<unsigned>(cp), fonts.c_str());
        if (out != stderr) std::fclose(out); else std::fflush(out);
    }
};
} // namespace nxglyph
