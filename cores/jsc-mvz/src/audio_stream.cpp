#include "jsc_mvz/audio_stream.hpp"

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstring>
#include <limits>

#if defined(NXRPG_HAS_FFMPEG)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
}
#endif

namespace nxrpg::jsc_mvz {
#if defined(NXRPG_HAS_FFMPEG)
namespace {
// Bound converted PCM even for malformed files declaring huge frames.
constexpr int kMaxConvertedFrames = 131072;
constexpr int kIoBufferSize = 32768;

class FfmpegStream final : public AudioStreamDecoder {
public:
  FfmpegStream(std::shared_ptr<const std::vector<std::uint8_t>> source,
               std::uint32_t rate)
      : source_(std::move(source)), rate_(rate) {}
  ~FfmpegStream() override { close(); }

  bool open() {
    if (!source_ || source_->empty() || source_->size() > INT64_MAX || !rate_ ||
        rate_ > 192000)
      return false;
    position_ = 0;
    auto *buffer = static_cast<unsigned char *>(av_malloc(kIoBufferSize));
    if (!buffer)
      return false;
    io_ = avio_alloc_context(buffer, kIoBufferSize, 0, this, &read_bytes,
                             nullptr, &seek_bytes);
    if (!io_) {
      av_free(buffer);
      return false;
    }
    format_ = avformat_alloc_context();
    if (!format_)
      return false;
    format_->pb = io_;
    format_->flags |= AVFMT_FLAG_CUSTOM_IO;
    if (avformat_open_input(&format_, "", nullptr, nullptr) < 0 ||
        avformat_find_stream_info(format_, nullptr) < 0)
      return false;
    const AVCodec *decoder = nullptr;
    stream_ =
        av_find_best_stream(format_, AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
    if (stream_ < 0 || !decoder)
      return false;
    codec_ = avcodec_alloc_context3(decoder);
    if (!codec_ ||
        avcodec_parameters_to_context(
            codec_, format_->streams[stream_]->codecpar) < 0 ||
        avcodec_open2(codec_, decoder, nullptr) < 0 ||
        codec_->sample_rate <= 0 || codec_->ch_layout.nb_channels <= 0 ||
        codec_->ch_layout.nb_channels > 32)
      return false;
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    if (swr_alloc_set_opts2(&swr_, &stereo, AV_SAMPLE_FMT_S16,
                            static_cast<int>(rate_), &codec_->ch_layout,
                            codec_->sample_fmt, codec_->sample_rate, 0,
                            nullptr) < 0 ||
        !swr_ || swr_init(swr_) < 0)
      return false;
    frame_ = av_frame_alloc();
    packet_ = av_packet_alloc();
    return frame_ && packet_;
  }

  Status read(std::int16_t *out, std::size_t capacity,
              std::size_t &frames) override {
    frames = 0;
    if (!out || !capacity || !format_ || failed_)
      return Status::error;
    while (frames < capacity) {
      const auto available = pcm_.size() / 2 - pcm_pos_;
      if (available) {
        const auto n = std::min(available, capacity - frames);
        std::memcpy(out + frames * 2, pcm_.data() + pcm_pos_ * 2,
                    n * 2 * sizeof(*out));
        frames += n;
        pcm_pos_ += n;
        continue;
      }
      if (ended_)
        break;
      if (!fill()) {
        failed_ = true;
        break;
      }
    }
    if (frames)
      return Status::data;
    return failed_ ? Status::error : Status::end;
  }

  std::uint64_t duration_frames() const override {
    if (!format_ || stream_ < 0)
      return 0;
    const AVStream *stream = format_->streams[stream_];
    const auto frames =
        stream->duration > 0
            ? av_rescale_q(stream->duration, stream->time_base,
                           AVRational{1, int(rate_)})
            : av_rescale(format_->duration, rate_, AV_TIME_BASE);
    return frames > 0 ? std::uint64_t(frames) : 0;
  }
  bool rewind() override {
    close();
    failed_ = !open();
    return !failed_;
  }

private:
  static int read_bytes(void *opaque, std::uint8_t *dst, int size) {
    auto &s = *static_cast<FfmpegStream *>(opaque);
    if (size <= 0)
      return AVERROR(EINVAL);
    const auto n = std::min<std::size_t>(static_cast<std::size_t>(size),
                                         s.source_->size() - s.position_);
    if (!n)
      return AVERROR_EOF;
    std::memcpy(dst, s.source_->data() + s.position_, n);
    s.position_ += n;
    return static_cast<int>(n);
  }
  static std::int64_t seek_bytes(void *opaque, std::int64_t offset,
                                 int whence) {
    auto &s = *static_cast<FfmpegStream *>(opaque);
    if (whence == AVSEEK_SIZE)
      return static_cast<std::int64_t>(s.source_->size());
    whence &= ~AVSEEK_FORCE;
    std::int64_t base = 0;
    if (whence == SEEK_CUR)
      base = static_cast<std::int64_t>(s.position_);
    else if (whence == SEEK_END)
      base = static_cast<std::int64_t>(s.source_->size());
    else if (whence != SEEK_SET)
      return AVERROR(EINVAL);
    if (offset < -base ||
        offset > static_cast<std::int64_t>(s.source_->size()) - base)
      return AVERROR(EINVAL);
    s.position_ = static_cast<std::size_t>(base + offset);
    return static_cast<std::int64_t>(s.position_);
  }
  bool convert(const AVFrame *frame) {
    const int input_frames = frame ? frame->nb_samples : 0;
    if (input_frames < 0 || input_frames > kMaxConvertedFrames)
      return false;
    const int max_out = swr_get_out_samples(swr_, input_frames);
    if (max_out < 0 || max_out > kMaxConvertedFrames)
      return false;
    pcm_pos_ = 0;
    pcm_.resize(static_cast<std::size_t>(max_out) * 2);
    if (!max_out)
      return true;
    std::uint8_t *output[] = {reinterpret_cast<std::uint8_t *>(pcm_.data())};
    const int n = swr_convert(
        swr_, output, max_out,
        frame ? const_cast<const std::uint8_t **>(frame->extended_data)
              : nullptr,
        input_frames);
    if (n < 0)
      return false;
    pcm_.resize(static_cast<std::size_t>(n) * 2);
    return true;
  }
  bool fill() {
    pcm_.clear();
    pcm_pos_ = 0;
    for (;;) {
      const int rc = avcodec_receive_frame(codec_, frame_);
      if (rc == 0) {
        const bool ok = convert(frame_);
        av_frame_unref(frame_);
        if (!ok)
          return false;
        if (!pcm_.empty())
          return true;
        continue;
      }
      if (rc == AVERROR_EOF) {
        if (!convert(nullptr))
          return false;
        if (pcm_.empty())
          ended_ = true;
        return true;
      }
      if (rc != AVERROR(EAGAIN))
        return false;
      if (packet_pending_) {
        const int sent = avcodec_send_packet(codec_, packet_);
        if (sent < 0)
          return false;
        av_packet_unref(packet_);
        packet_pending_ = false;
        continue;
      }
      if (input_end_) {
        if (flush_sent_)
          return false;
        if (avcodec_send_packet(codec_, nullptr) < 0)
          return false;
        flush_sent_ = true;
        continue;
      }
      const int read_result = av_read_frame(format_, packet_);
      if (read_result == AVERROR_EOF) {
        input_end_ = true;
        continue;
      }
      if (read_result < 0)
        return false;
      if (packet_->stream_index != stream_) {
        av_packet_unref(packet_);
        continue;
      }
      packet_pending_ = true;
    }
  }
  void close() {
    av_packet_free(&packet_);
    av_frame_free(&frame_);
    swr_free(&swr_);
    avcodec_free_context(&codec_);
    avformat_close_input(&format_);
    if (io_) {
      av_freep(&io_->buffer);
      avio_context_free(&io_);
    }
    pcm_.clear();
    pcm_pos_ = 0;
    input_end_ = flush_sent_ = packet_pending_ = ended_ = false;
    stream_ = -1;
  }
  std::shared_ptr<const std::vector<std::uint8_t>> source_;
  std::uint32_t rate_;
  std::size_t position_ = 0, pcm_pos_ = 0;
  AVIOContext *io_ = nullptr;
  AVFormatContext *format_ = nullptr;
  AVCodecContext *codec_ = nullptr;
  SwrContext *swr_ = nullptr;
  AVFrame *frame_ = nullptr;
  AVPacket *packet_ = nullptr;
  int stream_ = -1;
  bool input_end_ = false, flush_sent_ = false, packet_pending_ = false,
       ended_ = false, failed_ = false;
  std::vector<std::int16_t> pcm_;
};
} // namespace
#endif

std::unique_ptr<AudioStreamDecoder>
open_audio_stream(std::shared_ptr<const std::vector<std::uint8_t>> encoded,
                  std::uint32_t output_rate, bool defer_until_rewind) {
#if defined(NXRPG_HAS_FFMPEG)
  auto decoder =
      std::make_unique<FfmpegStream>(std::move(encoded), output_rate);
  if (defer_until_rewind || decoder->open())
    return decoder;
#else
  (void)defer_until_rewind;
  (void)encoded;
  (void)output_rate;
#endif
  return nullptr;
}
} // namespace nxrpg::jsc_mvz
