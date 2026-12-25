#pragma once

#include <cstdint>
#include <string_view>

namespace nxrpg::jsc_mvz {

struct AudioPlayParams {
  float volume = 1.0f;
  float pitch = 1.0f;
  float pan = 0.0f;
  bool loop = false;
  std::uint64_t loop_start_frames = 0;
  std::uint64_t loop_length_frames = 0;
};

/// Audio mixing and output abstraction:
/// Stage 1: miniaudio (over libnx audout) + FFmpeg full-PCM decode;
/// Stage 2: stripped FFmpeg + streaming BGM decoding.
class IAudioEngine {
 public:
  virtual ~IAudioEngine() = default;

  virtual bool initialize(std::uint32_t sample_rate_hz, std::uint32_t channels) = 0;
  virtual void shutdown() = 0;

  [[nodiscard]] virtual std::uint64_t play_file(
      std::string_view path_utf8,
      const AudioPlayParams& params) = 0;
  virtual void update_voice(std::uint64_t voice_id, const AudioPlayParams& params) = 0;
  virtual void stop_voice(std::uint64_t voice_id) = 0;
  virtual void stop_all() = 0;
};

}  // namespace nxrpg::jsc_mvz
