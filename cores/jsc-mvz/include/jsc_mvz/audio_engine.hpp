#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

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
/// Stage 1: miniaudio DSP resampler/mixer (over libnx audout on Switch) + FFmpeg full-PCM decode;
/// Stage 2: stripped FFmpeg + streaming BGM decoding.
class IAudioEngine {
 public:
  virtual ~IAudioEngine() = default;

  virtual bool initialize(std::uint32_t sample_rate_hz, std::uint32_t channels) = 0;
  virtual void shutdown() = 0;

  [[nodiscard]] virtual std::uint64_t play_file(
      std::string_view path_utf8,
      const AudioPlayParams& params) = 0;

  /// Decodes an encoded audio buffer (OGG/M4A/MP3/WAV) in memory to 48kHz interleaved stereo S16 PCM.
  [[nodiscard]] virtual bool decode_memory(
      const std::uint8_t* encoded_data,
      std::size_t encoded_size,
      std::vector<std::int16_t>& out_interleaved_stereo_pcm,
      std::uint32_t& out_sample_rate_hz) = 0;

  /// Plays pre-decoded interleaved stereo 16-bit PCM directly (used for decoded caches and host tests).
  [[nodiscard]] virtual std::uint64_t play_pcm(
      std::vector<std::int16_t> interleaved_stereo_pcm,
      std::uint32_t source_sample_rate_hz,
      const AudioPlayParams& params) = 0;

  /// Starts an encoded source using a bounded worker-fed PCM queue. Open this
  /// on a worker unless metadata was already probed and validated. Frame positions
  /// are in the engine output sample rate. Returns 0 when opening fails or the
  /// limit of eight retained streaming voices is reached. Stop ended voices to
  /// release their slots.
  [[nodiscard]] virtual std::uint64_t play_stream(
      std::shared_ptr<const std::vector<std::uint8_t>> encoded,
      const AudioPlayParams& params, std::uint64_t start_frame = 0,
      bool already_probed = false) = 0;

  /// Requests an asynchronous exact frame seek. False means unknown voice or
  /// unsupported voice type; out-of-range seeks are reported by stream_status.
  virtual bool seek_stream(std::uint64_t voice_id, std::uint64_t frame) = 0;
  enum class StreamStatus { missing, playing, ended, error };
  [[nodiscard]] virtual StreamStatus stream_status(std::uint64_t voice_id) const = 0;
  /// Source position consumed by the mixer, in output-rate frames. Resampling
  /// can make this slightly ahead of what has reached the output device.
  virtual bool stream_position(std::uint64_t voice_id, std::uint64_t& frame) const = 0;

  virtual void update_voice(std::uint64_t voice_id, const AudioPlayParams& params) = 0;
  virtual void stop_voice(std::uint64_t voice_id) = 0;
  virtual void stop_all() = 0;

  /// Mixes `frame_count` interleaved stereo 16-bit frames into `interleaved_out`.
  /// Called by the Switch `audout` thread or directly by host unit tests.
  virtual void render_frames(std::int16_t* interleaved_out, std::size_t frame_count) = 0;

  [[nodiscard]] virtual std::size_t active_voice_count() const noexcept = 0;
};

/// Creates the miniaudio + FFmpeg (+ Switch libnx audout) audio engine.
[[nodiscard]] std::unique_ptr<IAudioEngine> create_miniaudio_engine();

}  // namespace nxrpg::jsc_mvz
