#include "jsc_mvz/audio_stream.hpp"

#include <cassert>
#include <cstdint>
#include <memory>
#include <vector>

using namespace nxrpg::jsc_mvz;

static std::shared_ptr<const std::vector<std::uint8_t>> silence() {
  constexpr std::uint32_t samples = 8000 * 30;
  auto p = std::make_shared<std::vector<std::uint8_t>>();
  auto text = [&](const char *s) {
    for (int i = 0; i < 4; ++i)
      p->push_back(s[i]);
  };
  auto u16 = [&](std::uint16_t x) {
    p->push_back(x);
    p->push_back(x >> 8);
  };
  auto u32 = [&](std::uint32_t x) {
    u16(x);
    u16(x >> 16);
  };
  text("RIFF");
  u32(36 + samples * 2);
  text("WAVE");
  text("fmt ");
  u32(16);
  u16(1);
  u16(1);
  u32(8000);
  u32(16000);
  u16(2);
  u16(16);
  text("data");
  u32(samples * 2);
  p->resize(44 + samples * 2, 0);
  return p;
}

int main() {
  assert(!open_audio_stream({}, 48000));
  assert(!open_audio_stream(
      std::make_shared<const std::vector<std::uint8_t>>(100, 0), 48000));
  auto source = silence();
  assert(!open_audio_stream(source, 0));
  auto stream = open_audio_stream(source, 48000);
  assert(stream);
  source.reset(); // Decoder owns the encoded source independently.
  std::int16_t out[257 * 2];
  auto pass = [&] {
    std::size_t total = 0, count = 0;
    for (;;) {
      auto status = stream->read(out, 257, count);
      if (status == AudioStreamDecoder::Status::end) {
        assert(count == 0);
        break;
      }
      assert(status == AudioStreamDecoder::Status::data && count > 0 &&
             count <= 257);
      for (std::size_t i = 0; i < count * 2; ++i)
        assert(out[i] == 0);
      total += count;
    }
    assert(total == 30 * 48000);
  };
  pass();
  assert(stream->rewind());
  pass();
  std::size_t count = 123;
  assert(stream->read(nullptr, 1, count) == AudioStreamDecoder::Status::error &&
         !count);
}
