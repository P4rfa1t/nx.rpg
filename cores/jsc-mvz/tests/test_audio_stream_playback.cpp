#include "jsc_mvz/audio_engine.hpp"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

using namespace nxrpg::jsc_mvz;
using namespace std::chrono_literals;

static std::shared_ptr<const std::vector<std::uint8_t>> silence() {
  constexpr std::uint32_t samples = 48000 * 2;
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
  u32(48000);
  u32(96000);
  u16(2);
  u16(16);
  text("data");
  u32(samples * 2);
  p->resize(44 + samples * 2, 0);
  return p;
}

int main() {
  auto audio = create_miniaudio_engine();
  assert(audio->initialize(48000, 2));
  assert(!audio->play_stream(
      std::make_shared<const std::vector<std::uint8_t>>(64, 0), {}, 0));
  auto source = silence();
  AudioPlayParams loop{};
  loop.loop = true;
  loop.loop_start_frames = 100;
  loop.loop_length_frames = 400;
  auto id = audio->play_stream(source, loop, 0);
  assert(id);
  std::int16_t out[256 * 2];
  std::uint64_t previous = 0;
  bool progressed = false, wrapped = false;
  for (int i = 0; i < 100; ++i) {
    audio->render_frames(out, 256);
    for (auto sample : out)
      assert(sample == 0);
    std::this_thread::sleep_for(1ms);
    assert(audio->stream_status(id) == IAudioEngine::StreamStatus::playing);
    std::uint64_t position = 0;
    assert(audio->stream_position(id, position));
    progressed |= position > 0;
    wrapped |= position < previous;
    previous = position;
  }
  assert(progressed && wrapped);
  assert(audio->seek_stream(id, 95000));
  loop.loop = false;
  audio->update_voice(id, loop);
  assert(audio->seek_stream(id, 95000));
  for (int i = 0; i < 500 && audio->stream_status(id) ==
                                 IAudioEngine::StreamStatus::playing;
       ++i) {
    audio->render_frames(out, 256);
    std::this_thread::sleep_for(1ms);
  }
  assert(audio->stream_status(id) == IAudioEngine::StreamStatus::ended);
  assert(audio->seek_stream(id, 100000));
  for (int i = 0; i < 500 && audio->stream_status(id) ==
                                 IAudioEngine::StreamStatus::playing;
       ++i)
    std::this_thread::sleep_for(1ms);
  assert(audio->stream_status(id) == IAudioEngine::StreamStatus::error);
  assert(audio->seek_stream(id, 0));
  audio->stop_voice(id);
  assert(audio->stream_status(id) == IAudioEngine::StreamStatus::missing);
  assert(!audio->seek_stream(id, 0));
  auto pcm = audio->play_pcm(std::vector<std::int16_t>(128 * 2, 0), 48000, {});
  assert(pcm && !audio->seek_stream(pcm, 0));
  audio->stop_all();
  assert(!audio->active_voice_count());
  id = audio->play_stream(source, loop, 0);
  assert(id);
  for (int i = 0; i < 7; ++i)
    assert(audio->play_stream(source, loop, 0));
  assert(!audio->play_stream(source, loop, 0));
  audio->shutdown();
  assert(!audio->active_voice_count());
}
