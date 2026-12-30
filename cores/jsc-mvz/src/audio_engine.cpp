#include "jsc_mvz/audio_engine.hpp"
#include "jsc_mvz/audio_stream.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#define MA_NO_DEVICE_IO
#define MA_NO_THREADING
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#include "miniaudio.h"

#if defined(NXRPG_HAS_FFMPEG)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}
#endif

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
#include <malloc.h>
#include <switch.h>
#endif

namespace nxrpg::jsc_mvz {

namespace {

constexpr std::uint32_t kDefaultSampleRate = 48000;
constexpr std::uint32_t kStereoChannels = 2;

#if defined(NXRPG_HAS_FFMPEG)
struct MemoryAvioState {
  const std::uint8_t* data = nullptr;
  std::size_t size = 0;
  std::size_t pos = 0;
};

int memory_avio_read(void* opaque, std::uint8_t* buf, int buf_size) {
  auto* st = static_cast<MemoryAvioState*>(opaque);
  if (!st || st->pos >= st->size) return AVERROR_EOF;
  const std::size_t avail = st->size - st->pos;
  const std::size_t n = std::min<std::size_t>(avail, static_cast<std::size_t>(buf_size));
  std::memcpy(buf, st->data + st->pos, n);
  st->pos += n;
  return static_cast<int>(n);
}

std::int64_t memory_avio_seek(void* opaque, std::int64_t offset, int whence) {
  auto* st = static_cast<MemoryAvioState*>(opaque);
  if (!st) return -1;
  if (whence == AVSEEK_SIZE) return static_cast<std::int64_t>(st->size);
  std::int64_t target = 0;
  if (whence == SEEK_SET) target = offset;
  else if (whence == SEEK_CUR) target = static_cast<std::int64_t>(st->pos) + offset;
  else if (whence == SEEK_END) target = static_cast<std::int64_t>(st->size) + offset;
  else return -1;
  if (target < 0 || static_cast<std::size_t>(target) > st->size) return -1;
  st->pos = static_cast<std::size_t>(target);
  return target;
}

bool decode_audio_ctx_ffmpeg(
    AVFormatContext* fmt_ctx,
    std::uint32_t target_sample_rate,
    std::vector<std::int16_t>& out_pcm) {
  out_pcm.clear();
  AVCodecContext* codec_ctx = nullptr;
  SwrContext* swr_ctx = nullptr;
  AVFrame* frame = nullptr;
  AVPacket* packet = nullptr;

  auto cleanup = [&]() {
    if (packet) av_packet_free(&packet);
    if (frame) av_frame_free(&frame);
    if (swr_ctx) swr_free(&swr_ctx);
    if (codec_ctx) avcodec_free_context(&codec_ctx);
  };

  if (avformat_find_stream_info(fmt_ctx, nullptr) < 0) {
    cleanup();
    return false;
  }

  const AVCodec* decoder = nullptr;
  const int stream_idx = av_find_best_stream(fmt_ctx, AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
  if (stream_idx < 0 || !decoder) {
    cleanup();
    return false;
  }

  codec_ctx = avcodec_alloc_context3(decoder);
  if (!codec_ctx || avcodec_parameters_to_context(codec_ctx, fmt_ctx->streams[stream_idx]->codecpar) < 0 ||
      avcodec_open2(codec_ctx, decoder, nullptr) < 0) {
    cleanup();
    return false;
  }

  AVChannelLayout out_layout = AV_CHANNEL_LAYOUT_STEREO;
  AVChannelLayout in_layout{};
  if (codec_ctx->ch_layout.nb_channels > 0) {
    av_channel_layout_copy(&in_layout, &codec_ctx->ch_layout);
  } else {
    av_channel_layout_default(&in_layout, 2);
  }

  const int swr_rc = swr_alloc_set_opts2(
      &swr_ctx,
      &out_layout,
      AV_SAMPLE_FMT_S16,
      static_cast<int>(target_sample_rate),
      &in_layout,
      codec_ctx->sample_fmt,
      codec_ctx->sample_rate > 0 ? codec_ctx->sample_rate : static_cast<int>(target_sample_rate),
      0,
      nullptr);
  av_channel_layout_uninit(&in_layout);

  if (swr_rc < 0 || !swr_ctx || swr_init(swr_ctx) < 0) {
    cleanup();
    return false;
  }

  frame = av_frame_alloc();
  packet = av_packet_alloc();
  if (!frame || !packet) {
    cleanup();
    return false;
  }

  std::vector<std::int16_t> scratch;
  auto drain_frames = [&]() {
    while (avcodec_receive_frame(codec_ctx, frame) == 0) {
      const int max_out = swr_get_out_samples(swr_ctx, frame->nb_samples);
      if (max_out <= 0) continue;
      scratch.resize(static_cast<std::size_t>(max_out) * kStereoChannels);
      std::uint8_t* out_planes[1] = {reinterpret_cast<std::uint8_t*>(scratch.data())};
      const int converted = swr_convert(
          swr_ctx,
          out_planes,
          max_out,
          const_cast<const std::uint8_t**>(frame->extended_data),
          frame->nb_samples);
      if (converted > 0) {
        out_pcm.insert(out_pcm.end(),
                       scratch.begin(),
                       scratch.begin() + static_cast<std::ptrdiff_t>(converted * static_cast<int>(kStereoChannels)));
      }
      av_frame_unref(frame);
    }
  };

  while (av_read_frame(fmt_ctx, packet) >= 0) {
    if (packet->stream_index == stream_idx) {
      if (avcodec_send_packet(codec_ctx, packet) == 0) {
        drain_frames();
      }
    }
    av_packet_unref(packet);
  }

  (void)avcodec_send_packet(codec_ctx, nullptr);
  drain_frames();
  const int delayed = swr_get_out_samples(swr_ctx, 0);
  if (delayed > 0) {
    scratch.resize(static_cast<std::size_t>(delayed) * kStereoChannels);
    std::uint8_t* out_planes[1] = {reinterpret_cast<std::uint8_t*>(scratch.data())};
    const int converted = swr_convert(swr_ctx, out_planes, delayed, nullptr, 0);
    if (converted > 0) {
      out_pcm.insert(out_pcm.end(),
                     scratch.begin(),
                     scratch.begin() + static_cast<std::ptrdiff_t>(converted * static_cast<int>(kStereoChannels)));
    }
  }

  cleanup();
  return !out_pcm.empty();
}

bool decode_audio_file_ffmpeg(
    std::string_view path_utf8,
    std::uint32_t target_sample_rate,
    std::vector<std::int16_t>& out_pcm) {
  const std::string path_str(path_utf8);
  AVFormatContext* fmt_ctx = nullptr;
  if (avformat_open_input(&fmt_ctx, path_str.c_str(), nullptr, nullptr) < 0 || !fmt_ctx) {
    return false;
  }
  const bool ok = decode_audio_ctx_ffmpeg(fmt_ctx, target_sample_rate, out_pcm);
  avformat_close_input(&fmt_ctx);
  return ok;
}

bool decode_audio_memory_ffmpeg(
    const std::uint8_t* encoded_data,
    std::size_t encoded_size,
    std::uint32_t target_sample_rate,
    std::vector<std::int16_t>& out_pcm) {
  if (!encoded_data || encoded_size == 0) return false;
  constexpr std::size_t kAvioBufSize = 32768;
  auto* avio_buf = static_cast<std::uint8_t*>(av_malloc(kAvioBufSize));
  if (!avio_buf) return false;
  MemoryAvioState state{encoded_data, encoded_size, 0};
  AVIOContext* avio = avio_alloc_context(
      avio_buf, static_cast<int>(kAvioBufSize), 0, &state, &memory_avio_read, nullptr, &memory_avio_seek);
  if (!avio) {
    av_free(avio_buf);
    return false;
  }
  AVFormatContext* fmt_ctx = avformat_alloc_context();
  if (!fmt_ctx) {
    av_freep(&avio->buffer);
    avio_context_free(&avio);
    return false;
  }
  fmt_ctx->pb = avio;
  fmt_ctx->flags |= AVFMT_FLAG_CUSTOM_IO;
  if (avformat_open_input(&fmt_ctx, "", nullptr, nullptr) < 0) {
    av_freep(&avio->buffer);
    avio_context_free(&avio);
    return false;
  }
  const bool ok = decode_audio_ctx_ffmpeg(fmt_ctx, target_sample_rate, out_pcm);
  avformat_close_input(&fmt_ctx);
  av_freep(&avio->buffer);
  avio_context_free(&avio);
  return ok;
}
#endif

// Only the producer touches FFmpeg. The mixer uses try_lock and emits silence
// on starvation, so decoding and seeking never block the output thread.
class StreamSource {
 public:
  static constexpr std::size_t kCapacity = 32768;
  explicit StreamSource(std::unique_ptr<AudioStreamDecoder> decoder, AudioPlayParams params,
                        std::uint64_t start)
      : decoder_(std::move(decoder)), params_(params), requested_(start), cursor_(start),
        pcm_(kCapacity * 2), positions_(kCapacity), worker_([this] {
          try { run(); }
          catch (...) { std::lock_guard<std::mutex> lock(mu_); terminal_ = 2; }
        }) {}
  ~StreamSource() {
    { std::lock_guard<std::mutex> lock(mu_); stop_ = true; }
    wake_.notify_one();
    if (worker_.joinable()) worker_.join();
  }
  void seek(std::uint64_t frame) {
    std::lock_guard<std::mutex> lock(mu_);
    requested_ = cursor_ = frame;
    ++generation_;
    read_ = count_ = 0;
    terminal_ = 0;
    wake_.notify_one();
  }
  void update_loop(const AudioPlayParams& params) {
    std::lock_guard<std::mutex> lock(mu_);
    if (params.loop == params_.loop && params.loop_start_frames == params_.loop_start_frames &&
        params.loop_length_frames == params_.loop_length_frames) return;
    params_ = params;
    requested_ = cursor_;
    ++generation_;
    read_ = count_ = 0;
    terminal_ = 0;
    wake_.notify_one();
  }
  // 0 means starved, 1 means ended, 2 means decoder error.
  std::size_t pull(std::int16_t* dst, std::size_t want, int& terminal) noexcept {
    terminal = 0;
    std::unique_lock<std::mutex> lock(mu_, std::try_to_lock);
    if (!lock.owns_lock()) return 0;
    const auto n = std::min(want, count_);
    for (std::size_t i = 0; i < n; ++i) {
      const auto index = (read_ + i) % kCapacity;
      dst[i * 2] = pcm_[index * 2];
      dst[i * 2 + 1] = pcm_[index * 2 + 1];
      cursor_ = positions_[index];
    }
    read_ = (read_ + n) % kCapacity;
    count_ -= n;
    if (!count_) terminal = terminal_;
    wake_.notify_one();
    return n;
  }
  std::uint64_t position() const {
    std::lock_guard<std::mutex> lock(mu_);
    return cursor_;
  }
  int status() const {
    std::lock_guard<std::mutex> lock(mu_);
    return count_ ? 0 : terminal_;
  }
 private:
  void run() {
    std::vector<std::int16_t> scratch(2048 * 2);
    std::uint64_t generation = ~std::uint64_t{0}, position = 0;
    bool have_data_since_rewind = false;
    for (;;) {
      std::unique_lock<std::mutex> lock(mu_);
      wake_.wait(lock, [&] { return stop_ || generation != generation_ || (count_ < kCapacity && !terminal_); });
      if (stop_) return;
      if (generation != generation_) {
        generation = generation_;
        const auto target = requested_;
        lock.unlock();
        bool ok = decoder_->rewind();
        std::uint64_t remaining = target;
        while (ok && remaining) {
          { std::lock_guard<std::mutex> check(mu_); if (stop_) return; if (generation != generation_) break; }
          std::size_t got = 0;
          const auto result = decoder_->read(scratch.data(), static_cast<std::size_t>(std::min<std::uint64_t>(remaining, 2048)), got);
          if (result != AudioStreamDecoder::Status::data) { ok = false; break; }
          remaining -= got;
        }
        position = target;
        have_data_since_rewind = false;
        lock.lock();
        if (generation != generation_) continue;
        if (!ok) terminal_ = 2;
        continue;
      }
      const auto params = params_;
      const auto loop_end = params.loop_length_frames > UINT64_MAX - params.loop_start_frames
          ? UINT64_MAX : params.loop_start_frames + params.loop_length_frames;
      if (params.loop && params.loop_length_frames && position >= loop_end) {
        requested_ = params.loop_start_frames;
        ++generation_;
        continue;
      }
      const auto space = kCapacity - count_;
      auto batch = std::min<std::size_t>(2048, space);
      if (params.loop && params.loop_length_frames)
        batch = static_cast<std::size_t>(std::min<std::uint64_t>(batch, loop_end - position));
      lock.unlock();
      std::size_t got = 0;
      const auto result = decoder_->read(scratch.data(), batch, got);
      lock.lock();
      if (generation != generation_) continue;
      if (result == AudioStreamDecoder::Status::error) { terminal_ = 2; continue; }
      if (result == AudioStreamDecoder::Status::end) {
        if (params.loop && (position > params.loop_start_frames || have_data_since_rewind)) {
          requested_ = params.loop_start_frames;
          ++generation_;
        } else terminal_ = params.loop ? 2 : 1;
        continue;
      }
      have_data_since_rewind = true;
      for (std::size_t i = 0; i < got; ++i) {
        const auto index = (read_ + count_ + i) % kCapacity;
        pcm_[index * 2] = scratch[i * 2];
        pcm_[index * 2 + 1] = scratch[i * 2 + 1];
        positions_[index] = position + i + 1;
      }
      count_ += got;
      position += got;
    }
  }
  std::unique_ptr<AudioStreamDecoder> decoder_;
  mutable std::mutex mu_;
  std::condition_variable wake_;
  AudioPlayParams params_;
  std::uint64_t requested_, cursor_, generation_ = 0;
  std::vector<std::int16_t> pcm_;
  std::vector<std::uint64_t> positions_;
  std::size_t read_ = 0, count_ = 0;
  int terminal_ = 0;
  bool stop_ = false;
  std::thread worker_;
};

struct Voice {
  std::unique_ptr<StreamSource> stream;
  std::vector<std::int16_t> pcm;  // Interleaved stereo S16
  std::uint64_t total_frames = 0;
  std::uint64_t cursor_frame = 0;
  std::uint32_t source_rate = kDefaultSampleRate;
  AudioPlayParams params{};
  ma_resampler resampler{};
  bool resampler_ready = false;
  bool finished = false;

  ~Voice() {
    if (resampler_ready) {
      ma_resampler_uninit(&resampler, nullptr);
      resampler_ready = false;
    }
  }
};

class MiniaudioEngine final : public IAudioEngine {
 public:
  ~MiniaudioEngine() override { shutdown(); }

  bool initialize(std::uint32_t sample_rate_hz, std::uint32_t channels) override {
    std::lock_guard<std::mutex> lock(mu_);
    if (initialized_) return true;
    sample_rate_ = sample_rate_hz > 0 ? sample_rate_hz : kDefaultSampleRate;
    channels_ = (channels == kStereoChannels) ? channels : kStereoChannels;
    initialized_ = true;

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
    if (R_SUCCEEDED(audoutInitialize())) {
      audout_initialized_ = true;
      if (R_SUCCEEDED(audoutStartAudioOut())) {
        audout_started_ = true;
        start_audout_thread_locked();
      }
    }
#endif
    return true;
  }

  void shutdown() override {
#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
    stop_audout_thread();
    if (audout_started_) {
      audoutStopAudioOut();
      audout_started_ = false;
    }
    if (audout_initialized_) {
      audoutExit();
      audout_initialized_ = false;
    }
#endif
    decltype(voices_) old;
    {
      std::lock_guard<std::mutex> lock(mu_);
      old.swap(voices_);
      initialized_ = false;
    }
  }

  std::uint64_t play_file(std::string_view path_utf8, const AudioPlayParams& params) override {
#if defined(NXRPG_HAS_FFMPEG)
    std::vector<std::int16_t> decoded;
    if (!decode_audio_file_ffmpeg(path_utf8, sample_rate_, decoded)) {
      return 0;
    }
    return play_pcm(std::move(decoded), sample_rate_, params);
#else
    (void)path_utf8;
    (void)params;
    return 0;
#endif
  }

  bool decode_memory(
      const std::uint8_t* encoded_data,
      std::size_t encoded_size,
      std::vector<std::int16_t>& out_interleaved_stereo_pcm,
      std::uint32_t& out_sample_rate_hz) override {
    out_sample_rate_hz = sample_rate_;
#if defined(NXRPG_HAS_FFMPEG)
    return decode_audio_memory_ffmpeg(encoded_data, encoded_size, sample_rate_, out_interleaved_stereo_pcm);
#else
    (void)encoded_data;
    (void)encoded_size;
    out_interleaved_stereo_pcm.clear();
    return false;
#endif
  }

  std::uint64_t play_pcm(
      std::vector<std::int16_t> interleaved_stereo_pcm,
      std::uint32_t source_sample_rate_hz,
      const AudioPlayParams& params) override {
    std::lock_guard<std::mutex> lock(mu_);
    if (!initialized_ || interleaved_stereo_pcm.size() < kStereoChannels) return 0;

    auto voice = std::make_unique<Voice>();
    voice->total_frames = interleaved_stereo_pcm.size() / kStereoChannels;
    voice->pcm = std::move(interleaved_stereo_pcm);
    voice->source_rate = source_sample_rate_hz > 0 ? source_sample_rate_hz : sample_rate_;
    voice->params = sanitize_params(params, voice->total_frames);

    ma_resampler_config cfg = ma_resampler_config_init(
        ma_format_s16,
        kStereoChannels,
        voice->source_rate,
        sample_rate_,
        ma_resample_algorithm_linear);
    if (ma_resampler_init(&cfg, nullptr, &voice->resampler) != MA_SUCCESS) {
      return 0;
    }
    voice->resampler_ready = true;
    apply_pitch_ratio(*voice);

    const std::uint64_t id = next_voice_id_++;
    voices_.emplace(id, std::move(voice));
    return id;
  }

  std::uint64_t play_stream(std::shared_ptr<const std::vector<std::uint8_t>> encoded,
                            const AudioPlayParams& params, std::uint64_t start_frame, bool already_probed) override {
    std::uint32_t rate;
    { std::lock_guard<std::mutex> lock(mu_); if (!initialized_) return 0; rate = sample_rate_; }
    auto decoder = open_audio_stream(std::move(encoded), rate, already_probed);
    if (!decoder) return 0;
    auto voice = std::make_unique<Voice>();
    voice->source_rate = rate;
    voice->params = sanitize_params(params, 0);
    ma_resampler_config cfg = ma_resampler_config_init(ma_format_s16, kStereoChannels, rate, rate,
                                                       ma_resample_algorithm_linear);
    if (ma_resampler_init(&cfg, nullptr, &voice->resampler) != MA_SUCCESS) return 0;
    voice->resampler_ready = true;
    apply_pitch_ratio(*voice);
    std::lock_guard<std::mutex> lock(mu_);
    if (!initialized_ || sample_rate_ != rate) return 0;
    constexpr std::size_t kMaxStreamVoices = 8;
    const auto streams = std::count_if(voices_.begin(), voices_.end(),
        [](const auto& entry) { return bool(entry.second->stream); });
    if (static_cast<std::size_t>(streams) >= kMaxStreamVoices) return 0;
    voice->stream = std::make_unique<StreamSource>(std::move(decoder), voice->params, start_frame);
    const auto id = next_voice_id_++;
    voices_.emplace(id, std::move(voice));
    return id;
  }

  bool seek_stream(std::uint64_t id, std::uint64_t frame) override {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = voices_.find(id);
    if (it == voices_.end() || !it->second->stream) return false;
    it->second->stream->seek(frame);
    it->second->finished = false;
    ma_resampler_reset(&it->second->resampler);
    return true;
  }

  StreamStatus stream_status(std::uint64_t id) const override {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = voices_.find(id);
    if (it == voices_.end() || !it->second->stream) return StreamStatus::missing;
    const int status = it->second->stream->status();
    return status == 2 ? StreamStatus::error : status == 1 ? StreamStatus::ended : StreamStatus::playing;
  }

  bool stream_position(std::uint64_t id, std::uint64_t& frame) const override {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = voices_.find(id);
    if (it == voices_.end() || !it->second->stream) return false;
    frame = it->second->stream->position();
    return true;
  }

  void update_voice(std::uint64_t voice_id, const AudioPlayParams& params) override {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = voices_.find(voice_id);
    if (it == voices_.end()) return;
    const auto previous = it->second->params;
    it->second->params = sanitize_params(params, it->second->total_frames);
    if (it->second->stream) {
      it->second->stream->update_loop(it->second->params);
      if (previous.loop != params.loop || previous.loop_start_frames != params.loop_start_frames ||
          previous.loop_length_frames != params.loop_length_frames) {
        it->second->finished = false;
        ma_resampler_reset(&it->second->resampler);
      }
    }
    apply_pitch_ratio(*it->second);
  }

  void stop_voice(std::uint64_t voice_id) override {
    std::unique_ptr<Voice> old;
    {
      std::lock_guard<std::mutex> lock(mu_);
      auto it = voices_.find(voice_id);
      if (it != voices_.end()) { old = std::move(it->second); voices_.erase(it); }
    }
  }

  void stop_all() override {
    decltype(voices_) old;
    { std::lock_guard<std::mutex> lock(mu_); old.swap(voices_); }
  }

  void render_frames(std::int16_t* interleaved_out, std::size_t frame_count) override {
    if (!interleaved_out || frame_count == 0) return;
    std::unique_lock<std::mutex> lock(mu_, std::try_to_lock);
    if (!lock.owns_lock() || !initialized_ || voices_.empty()) {
      std::memset(interleaved_out, 0, frame_count * kStereoChannels * sizeof(std::int16_t));
      return;
    }

    mix_accum_.assign(frame_count * kStereoChannels, 0.0f);
    voice_out_scratch_.resize(frame_count * kStereoChannels);

    std::vector<std::uint64_t> finished_ids;
    for (auto& [id, voice] : voices_) {
      const std::size_t produced = render_single_voice(*voice, voice_out_scratch_.data(), frame_count);
      const float vol = voice->params.volume;
      const float pan = voice->params.pan;  // [-1, 1]
      const float left_gain = vol * std::min(1.0f, 1.0f - pan);
      const float right_gain = vol * std::min(1.0f, 1.0f + pan);

      for (std::size_t i = 0; i < produced; ++i) {
        mix_accum_[i * 2] += static_cast<float>(voice_out_scratch_[i * 2]) * left_gain;
        mix_accum_[i * 2 + 1] += static_cast<float>(voice_out_scratch_[i * 2 + 1]) * right_gain;
      }

      if (voice->finished && !voice->stream) {
        finished_ids.push_back(id);
      }
    }

    for (std::uint64_t id : finished_ids) {
      voices_.erase(id);
    }

    for (std::size_t i = 0; i < frame_count * kStereoChannels; ++i) {
      const float clamped = std::clamp(mix_accum_[i], -32768.0f, 32767.0f);
      interleaved_out[i] = static_cast<std::int16_t>(std::lrint(clamped));
    }
  }

  std::size_t active_voice_count() const noexcept override {
    std::lock_guard<std::mutex> lock(mu_);
    return static_cast<std::size_t>(std::count_if(voices_.begin(), voices_.end(),
        [](const auto& entry) { return !entry.second->finished; }));
  }

 private:
  static AudioPlayParams sanitize_params(AudioPlayParams p, std::uint64_t total_frames) noexcept {
    p.volume = std::clamp(p.volume, 0.0f, 4.0f);
    p.pitch = std::clamp(p.pitch, 0.25f, 4.0f);
    p.pan = std::clamp(p.pan, -1.0f, 1.0f);
    if (p.loop && total_frames > 0) {
      if (p.loop_start_frames >= total_frames) {
        p.loop_start_frames = 0;
      }
      if (p.loop_length_frames == 0 || p.loop_start_frames + p.loop_length_frames > total_frames) {
        p.loop_length_frames = total_frames - p.loop_start_frames;
      }
    }
    return p;
  }

  void apply_pitch_ratio(Voice& voice) noexcept {
    if (!voice.resampler_ready) return;
    const double base_ratio = static_cast<double>(voice.source_rate) / static_cast<double>(sample_rate_);
    const float ratio = static_cast<float>(base_ratio * static_cast<double>(voice.params.pitch));
    (void)ma_resampler_set_rate_ratio(&voice.resampler, std::clamp(ratio, 0.05f, 16.0f));
  }

  std::size_t pull_source_frames(Voice& voice, std::int16_t* dst, std::size_t want_frames) noexcept {
    if (voice.stream) {
      int terminal = 0;
      const auto n = voice.stream->pull(dst, want_frames, terminal);
      if (!n && terminal) voice.finished = true;
      return n;
    }
    if (voice.total_frames == 0 || voice.finished) return 0;

    std::size_t copied = 0;
    const std::uint64_t loop_start = voice.params.loop_start_frames;
    const std::uint64_t loop_end =
        voice.params.loop ? (loop_start + voice.params.loop_length_frames) : voice.total_frames;

    while (copied < want_frames) {
      if (voice.cursor_frame >= loop_end) {
        if (voice.params.loop && voice.params.loop_length_frames > 0) {
          voice.cursor_frame = loop_start;
        } else {
          voice.finished = true;
          break;
        }
      }
      const std::uint64_t avail = loop_end - voice.cursor_frame;
      const std::size_t chunk = static_cast<std::size_t>(std::min<std::uint64_t>(want_frames - copied, avail));
      std::memcpy(dst + copied * kStereoChannels,
                  voice.pcm.data() + voice.cursor_frame * kStereoChannels,
                  chunk * kStereoChannels * sizeof(std::int16_t));
      voice.cursor_frame += chunk;
      copied += chunk;
    }
    return copied;
  }

  std::size_t render_single_voice(Voice& voice, std::int16_t* dst, std::size_t want_out_frames) {
    std::size_t produced = 0;
    while (produced < want_out_frames && !voice.finished) {
      const ma_uint64 rem_out = static_cast<ma_uint64>(want_out_frames - produced);
      ma_uint64 req_in = 0;
      if (ma_resampler_get_required_input_frame_count(&voice.resampler, rem_out, &req_in) != MA_SUCCESS ||
          req_in == 0) {
        req_in = rem_out;
      }
      const std::size_t batch_in = static_cast<std::size_t>(std::min<ma_uint64>(req_in, 2048));
      voice_in_scratch_.resize(batch_in * kStereoChannels);

      const std::size_t got_in = pull_source_frames(voice, voice_in_scratch_.data(), batch_in);
      if (got_in == 0) {
        if (!voice.stream) voice.finished = true;
        break;
      }

      ma_uint64 in_count = static_cast<ma_uint64>(got_in);
      ma_uint64 out_count = rem_out;
      if (ma_resampler_process_pcm_frames(
              &voice.resampler,
              voice_in_scratch_.data(),
              &in_count,
              dst + produced * kStereoChannels,
              &out_count) != MA_SUCCESS) {
        voice.finished = true;
        break;
      }
      produced += static_cast<std::size_t>(out_count);
      if (out_count == 0 && in_count == 0) {
        break;
      }
    }
    return produced;
  }

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  void start_audout_thread_locked() {
    audout_running_.store(true, std::memory_order_release);
    audout_thread_ = std::thread([this] { audout_loop(); });
  }

  void stop_audout_thread() {
    audout_running_.store(false, std::memory_order_release);
    if (audout_thread_.joinable()) {
      audout_thread_.join();
    }
  }

  void audout_loop() {
    constexpr std::size_t kFramesPerBuffer = 1024;
    constexpr std::size_t kDataSize = kFramesPerBuffer * kStereoChannels * sizeof(std::int16_t);
    constexpr std::size_t kAlignedSize = (kDataSize + 0xFFFu) & ~0xFFFu;

    AudioOutBuffer bufs[2]{};
    void* mem[2] = {::memalign(0x1000, kAlignedSize), ::memalign(0x1000, kAlignedSize)};
    if (!mem[0] || !mem[1]) {
      std::free(mem[0]);
      std::free(mem[1]);
      return;
    }

    for (int i = 0; i < 2; ++i) {
      std::memset(mem[i], 0, kAlignedSize);
      bufs[i].next = nullptr;
      bufs[i].buffer = mem[i];
      bufs[i].buffer_size = kAlignedSize;
      bufs[i].data_size = kDataSize;
      bufs[i].data_offset = 0;
      render_frames(static_cast<std::int16_t*>(mem[i]), kFramesPerBuffer);
      audoutAppendAudioOutBuffer(&bufs[i]);
    }

    while (audout_running_.load(std::memory_order_acquire)) {
      AudioOutBuffer* released = nullptr;
      u32 released_count = 0;
      if (R_SUCCEEDED(audoutWaitPlayFinish(&released, &released_count, 50000000ULL)) &&
          released && released_count > 0) {
        render_frames(static_cast<std::int16_t*>(released->buffer), kFramesPerBuffer);
        audoutAppendAudioOutBuffer(released);
      }
    }

    std::free(mem[0]);
    std::free(mem[1]);
  }

  bool audout_initialized_ = false;
  bool audout_started_ = false;
  std::atomic<bool> audout_running_{false};
  std::thread audout_thread_;
#endif

  mutable std::mutex mu_;
  bool initialized_ = false;
  std::uint32_t sample_rate_ = kDefaultSampleRate;
  std::uint32_t channels_ = kStereoChannels;
  std::uint64_t next_voice_id_ = 1;
  std::unordered_map<std::uint64_t, std::unique_ptr<Voice>> voices_;
  std::vector<float> mix_accum_;
  std::vector<std::int16_t> voice_out_scratch_;
  std::vector<std::int16_t> voice_in_scratch_;
};

}  // namespace

std::unique_ptr<IAudioEngine> create_miniaudio_engine() {
  return std::make_unique<MiniaudioEngine>();
}

}  // namespace nxrpg::jsc_mvz
