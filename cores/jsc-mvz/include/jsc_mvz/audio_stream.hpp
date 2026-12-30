#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace nxrpg::jsc_mvz {

// A single-thread-owned incremental decoder. Keep the encoded source alive for
// the decoder's lifetime. Invoke open/read/rewind on a worker, never audout.
class AudioStreamDecoder {
 public:
  enum class Status { data, end, error };
  virtual ~AudioStreamDecoder() = default;
  // Reads at most capacity stereo S16 frames, at the requested output rate.
  // A data result always has frames > 0; end and error always have frames == 0.
  virtual Status read(std::int16_t* out, std::size_t capacity, std::size_t& frames) = 0;
  // Restarts at the first decoded frame, including codec priming semantics.
  virtual bool rewind() = 0;
  // Zero means the container provides no usable duration.
  virtual std::uint64_t duration_frames() const = 0;
};

// The shared source permits a per-clip anonymous handle without copying it for
// every voice. Returns null on unsupported input, invalid rate, or unavailable
// FFmpeg; no JSC objects are accessed by the decoder.
[[nodiscard]] std::unique_ptr<AudioStreamDecoder> open_audio_stream(
    std::shared_ptr<const std::vector<std::uint8_t>> encoded,
    std::uint32_t output_rate, bool defer_until_rewind = false);

}  // namespace nxrpg::jsc_mvz
