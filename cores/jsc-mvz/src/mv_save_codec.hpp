#pragma once
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace nxrpg::jsc_mvz {
// Legacy MV LZ-String stores whole UTF-16 words in big-endian byte order
// before Base64 padding. Newer six-bit encoders have a different wire format.
template <class Unit>
std::string mv_save_base64(const Unit *text, size_t length) {
  if (length > (16u << 20)) throw std::length_error("MV save too large");
  constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  unsigned pending = 0, bits = 0, written = 0;
  auto emit = [&](uint32_t code, unsigned width) {
    for (unsigned i = 0; i < width; ++i) {
      pending = pending * 2 + ((code >> i) & 1);
      ++written;
      if (++bits == 6) {
        out += alphabet[pending];
        bits = pending = 0;
      }
    }
  };
  // Phrase keys are (prefix code, next UTF-16 unit). The empty prefix
  // denotes a literal which is written verbatim only on its first use.
  std::unordered_map<uint64_t, uint32_t> dict;
  dict.reserve(std::min<size_t>(length, 65536));
  std::vector<uint8_t> literal(65536);
  uint32_t next = 3, prefix = 0, slots = 2;
  unsigned width = 2;
  auto grow = [&] {
    if (!--slots) slots = 1u << width++;
  };
  auto flush = [&](uint32_t phrase, uint16_t last) {
    if (literal[last] && dict.at(last) == phrase) {
      const bool wide = last > 255;
      emit(wide, width);
      emit(last, wide ? 16 : 8);
      literal[last] = 0;
      grow();
    } else {
      emit(phrase, width);
    }
    grow();
  };
  for (size_t i = 0; i < length; ++i) {
    const auto unit = static_cast<uint16_t>(text[i]);
    const auto [it, added] = dict.try_emplace(unit, next);
    if (added) {
      literal[unit] = 1;
      ++next;
    }
    const uint32_t single = it->second;
    if (!prefix) { prefix = single; continue; }
    const uint64_t key = (uint64_t(prefix) << 16) | unit;
    const auto [entry, fresh] = dict.try_emplace(key, next);
    if (!fresh) { prefix = entry->second; continue; }
    if (++next > (1u << 20)) throw std::length_error("MV dictionary limit");
    flush(prefix, text[i - 1]);
    prefix = single;
  }
  if (prefix) flush(prefix, text[length - 1]);
  emit(2, width);
  emit(0, 16 - written % 16);
  if (bits) emit(0, 6 - bits);
  while (out.size() % 4) out += '=';
  return out;
}
}  // namespace nxrpg::jsc_mvz
