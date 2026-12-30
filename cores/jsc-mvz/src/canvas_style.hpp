#pragma once
#include "jsc_mvz/canvas2d.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#if defined(NXRPG_HAS_SKIA)
#include "include/core/SkBlendMode.h"
#endif
namespace nxrpg::jsc_mvz::canvas_style {
inline std::uint8_t clamp_u8(double v) {
  if (v <= 0.0) return 0;
  if (v >= 255.0) return 255;
  return static_cast<std::uint8_t>(std::lround(v));
}

inline int hex_nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

inline std::string trim_ascii(std::string_view sv) {
  std::size_t a = 0;
  while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
  std::size_t b = sv.size();
  while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
  std::string out;
  out.reserve(b - a);
  for (std::size_t i = a; i < b; ++i) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(sv[i]))));
  }
  return out;
}

inline ColorRgba parse_css_color(std::string_view raw, float global_alpha = 1.0f) {
  const std::string s = trim_ascii(raw);
  ColorRgba c{0, 0, 0, 255};
  bool parsed = false;

  if (!s.empty() && s[0] == '#') {
    const std::size_t len = s.size() - 1;
    if (len == 3 || len == 4) {
      const int r = hex_nibble(s[1]);
      const int g = hex_nibble(s[2]);
      const int b = hex_nibble(s[3]);
      const int a = len == 4 ? hex_nibble(s[4]) : 15;
      if (r >= 0 && g >= 0 && b >= 0 && a >= 0) {
        c = {static_cast<std::uint8_t>(r * 17), static_cast<std::uint8_t>(g * 17),
             static_cast<std::uint8_t>(b * 17), static_cast<std::uint8_t>(a * 17)};
        parsed = true;
      }
    } else if (len == 6 || len == 8) {
      auto byte2 = [&](std::size_t off) -> int {
        const int hi = hex_nibble(s[off]);
        const int lo = hex_nibble(s[off + 1]);
        return (hi >= 0 && lo >= 0) ? (hi * 16 + lo) : -1;
      };
      const int r = byte2(1), g = byte2(3), b = byte2(5);
      const int a = len == 8 ? byte2(7) : 255;
      if (r >= 0 && g >= 0 && b >= 0 && a >= 0) {
        c = {static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
             static_cast<std::uint8_t>(b), static_cast<std::uint8_t>(a)};
        parsed = true;
      }
    }
  } else if (s.rfind("rgba(", 0) == 0 || s.rfind("rgb(", 0) == 0) {
    const std::size_t lp = s.find('(');
    const std::size_t rp = s.rfind(')');
    if (lp != std::string::npos && rp != std::string::npos && rp > lp) {
      const std::string body = s.substr(lp + 1, rp - lp - 1);
      double vals[4] = {0.0, 0.0, 0.0, 1.0};
      int idx = 0;
      const char* p = body.c_str();
      while (*p && idx < 4) {
        while (*p && (std::isspace(static_cast<unsigned char>(*p)) || *p == ',' || *p == '/')) ++p;
        if (!*p) break;
        char* end = nullptr;
        double v = std::strtod(p, &end);
        if (end == p) break;
        if (*end == '%') {
          ++end;
          v = (idx < 3) ? (v * 2.55) : (v * 0.01);
        }
        vals[idx++] = v;
        p = end;
      }
      if (idx >= 3) {
        c = {clamp_u8(vals[0]), clamp_u8(vals[1]), clamp_u8(vals[2]),
             clamp_u8((idx >= 4 ? vals[3] : 1.0) * 255.0)};
        parsed = true;
      }
    }
  } else {
    struct Named {
      const char* name;
      ColorRgba color;
    };
    static constexpr Named kNamed[] = {
        {"transparent", {0, 0, 0, 0}},
        {"black", {0, 0, 0, 255}},
        {"white", {255, 255, 255, 255}},
        {"red", {255, 0, 0, 255}},
        {"green", {0, 128, 0, 255}},
        {"lime", {0, 255, 0, 255}},
        {"blue", {0, 0, 255, 255}},
        {"yellow", {255, 255, 0, 255}},
        {"cyan", {0, 255, 255, 255}},
        {"aqua", {0, 255, 255, 255}},
        {"magenta", {255, 0, 255, 255}},
        {"fuchsia", {255, 0, 255, 255}},
        {"gray", {128, 128, 128, 255}},
        {"grey", {128, 128, 128, 255}},
        {"silver", {192, 192, 192, 255}},
        {"orange", {255, 165, 0, 255}},
        {"gold", {255, 215, 0, 255}},
        {"purple", {128, 0, 128, 255}},
        {"pink", {255, 192, 203, 255}},
        {"navy", {0, 0, 128, 255}},
        {"maroon", {128, 0, 0, 255}},
        {"teal", {0, 128, 128, 255}},
        {"olive", {128, 128, 0, 255}},
    };
    for (const auto& n : kNamed) {
      if (s == n.name) {
        c = n.color;
        parsed = true;
        break;
      }
    }
  }
  if (!parsed) c = {0, 0, 0, 255};

  const float a = std::clamp(global_alpha, 0.0f, 1.0f);
  c.a = static_cast<std::uint8_t>(std::lround(static_cast<double>(c.a) * a));
  return c;
}

inline float parse_css_font_size_px(std::string_view font_str) {
  const std::string s = trim_ascii(font_str);
  const char* p = s.c_str();
  while (*p) {
    if (std::isdigit(static_cast<unsigned char>(*p)) || (*p == '.' && std::isdigit(static_cast<unsigned char>(p[1])))) {
      char* end = nullptr;
      const double v = std::strtod(p, &end);
      if (end > p) {
        if (std::strncmp(end, "px", 2) == 0) return static_cast<float>(std::clamp(v, 1.0, 512.0));
        if (std::strncmp(end, "pt", 2) == 0) return static_cast<float>(std::clamp(v * 1.333333, 1.0, 512.0));
        if (std::strncmp(end, "em", 2) == 0 || std::strncmp(end, "rem", 3) == 0) {
          return static_cast<float>(std::clamp(v * 16.0, 1.0, 512.0));
        }
      }
      p = end > p ? end : (p + 1);
    } else {
      ++p;
    }
  }
  return 16.0f;
}

#if defined(NXRPG_HAS_SKIA)
inline SkBlendMode parse_blend_mode(std::string_view op) {
  if (op == "source-over") return SkBlendMode::kSrcOver;
  if (op == "copy") return SkBlendMode::kSrc;
  if (op == "source-in") return SkBlendMode::kSrcIn;
  if (op == "source-out") return SkBlendMode::kSrcOut;
  if (op == "source-atop") return SkBlendMode::kSrcATop;
  if (op == "destination-over") return SkBlendMode::kDstOver;
  if (op == "destination-in") return SkBlendMode::kDstIn;
  if (op == "destination-out") return SkBlendMode::kDstOut;
  if (op == "destination-atop") return SkBlendMode::kDstATop;
  if (op == "lighter") return SkBlendMode::kPlus;
  if (op == "xor") return SkBlendMode::kXor;
  if (op == "multiply") return SkBlendMode::kMultiply;
  if (op == "screen") return SkBlendMode::kScreen;
  if (op == "overlay") return SkBlendMode::kOverlay;
  if (op == "darken") return SkBlendMode::kDarken;
  if (op == "lighten") return SkBlendMode::kLighten;
  return SkBlendMode::kSrcOver;
}

#endif
inline std::string base64_encode_bytes(const std::uint8_t* data, std::size_t len) {
  static constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  for (std::size_t i = 0; i < len; i += 3) {
    const std::uint32_t a = data[i];
    const std::uint32_t b = (i + 1 < len) ? data[i + 1] : 0;
    const std::uint32_t c = (i + 2 < len) ? data[i + 2] : 0;
    const std::uint32_t tri = (a << 16) | (b << 8) | c;
    out.push_back(kB64[(tri >> 18) & 63]);
    out.push_back(kB64[(tri >> 12) & 63]);
    out.push_back(i + 1 < len ? kB64[(tri >> 6) & 63] : '=');
    out.push_back(i + 2 < len ? kB64[tri & 63] : '=');
  }
  return out;
}

}  // namespace nxrpg::jsc_mvz::canvas_style
