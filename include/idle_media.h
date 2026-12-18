#ifndef NDI_MONITOR_IDLE_MEDIA_H
#define NDI_MONITOR_IDLE_MEDIA_H

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

enum class idle_pixel_format { bgra, yuv420p };
enum class idle_yuv_colorspace { bt601, bt709, full_range };

struct idle_frame {
  std::vector<uint8_t> pixels;
  std::shared_ptr<AVFrame> decoded;
  const uint8_t* planes[3] = {};
  int strides[3] = {};
  int width = 0;
  int height = 0;
  int stride = 0;
  idle_pixel_format format = idle_pixel_format::bgra;
  idle_yuv_colorspace colorspace = idle_yuv_colorspace::bt601;
  double aspect = 0;
  double timestamp = -1;
};

struct idle_decoder_threading {
  int count;
  int type;
};

inline std::string media_error(const char* message, int code) {
  char text[AV_ERROR_MAX_STRING_SIZE] = {};
  av_strerror(code, text, sizeof(text));
  return std::string(message) + ": " + text;
}

class idle_decoder {
 public:
  idle_decoder(const std::string& path, const std::string& mode, bool prefer_yuv = false)
      : prefer_yuv_(prefer_yuv && mode == "video") {
    try {
      AVDictionary* options = nullptr;
      av_dict_set(&options, "protocol_whitelist", "file", 0);
      av_dict_set(&options, "format_whitelist", "png_pipe,jpeg_pipe,webp_pipe,mov,matroska,webm", 0);
      int rc = avformat_open_input(&format_, path.c_str(), nullptr, &options);
      av_dict_free(&options);
      if (rc < 0) throw std::runtime_error(media_error("Cannot open idle media", rc));
      const std::string format_name = format_->iformat->name;
      const bool image = format_name == "png_pipe" || format_name == "jpeg_pipe" || format_name == "webp_pipe";
      if ((mode == "image" && !image) || (mode == "video" && image))
        throw std::runtime_error("Uploaded file does not match the selected image or video type");
      rc = avformat_find_stream_info(format_, nullptr);
      if (rc < 0) throw std::runtime_error(media_error("Cannot read idle media information", rc));
      stream_index_ = av_find_best_stream(format_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
      if (stream_index_ < 0) throw std::runtime_error("Idle media has no video stream");
      AVStream* stream = format_->streams[stream_index_];
      const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
      if (!codec) throw std::runtime_error("Unsupported idle media codec");
      codec_ = avcodec_alloc_context3(codec);
      if (!codec_) throw std::runtime_error("Cannot allocate idle media decoder");
      rc = avcodec_parameters_to_context(codec_, stream->codecpar);
      if (rc < 0) throw std::runtime_error(media_error("Cannot configure idle media decoder", rc));
      codec_->max_pixels = int64_t(7680) * 4320;
      if (mode == "video") codec_->thread_count = 0;
      rc = avcodec_open2(codec_, codec, nullptr);
      if (rc < 0) throw std::runtime_error(media_error("Cannot start idle media decoder", rc));
      if (mode == "video") {
        const idle_decoder_threading threads = threading();
        const char* type = (threads.type & FF_THREAD_FRAME) ? "frame" :
                           (threads.type & FF_THREAD_SLICE) ? "slice" : "single or codec-managed";
        std::printf("Idle video decoder %s: %d thread(s), %s threading\n",
                    codec->name, threads.count, type);
      }
      packet_ = av_packet_alloc();
      frame_ = av_frame_alloc();
      if (!packet_ || !frame_) throw std::runtime_error("Cannot allocate idle media frame");
      AVRational rate = av_guess_frame_rate(format_, stream, nullptr);
      if (rate.num > 0 && rate.den > 0) {
        double duration = av_q2d(av_inv_q(rate));
        if (std::isfinite(duration) && duration >= 0.001 && duration <= 10) frame_duration_ = duration;
      }
    } catch (...) {
      release();
      throw;
    }
  }
  ~idle_decoder() { release(); }
  idle_decoder(const idle_decoder&) = delete;
  idle_decoder& operator=(const idle_decoder&) = delete;

  double frame_duration() const { return frame_duration_; }
  idle_decoder_threading threading() const {
    return {codec_->thread_count, codec_->active_thread_type};
  }

  bool next(idle_frame& result) {
    for (;;) {
      int rc = avcodec_receive_frame(codec_, frame_);
      if (rc == 0) {
        convert(result);
        av_frame_unref(frame_);
        return true;
      }
      if (rc == AVERROR_EOF) return false;
      if (rc != AVERROR(EAGAIN)) throw std::runtime_error(media_error("Cannot decode idle media", rc));
      if (draining_) return false;
      for (;;) {
        rc = av_read_frame(format_, packet_);
        if (rc == AVERROR_EOF) {
          draining_ = true;
          rc = avcodec_send_packet(codec_, nullptr);
          if (rc < 0 && rc != AVERROR_EOF) throw std::runtime_error(media_error("Cannot finish idle media", rc));
          break;
        }
        if (rc < 0) throw std::runtime_error(media_error("Cannot read idle media", rc));
        if (packet_->stream_index != stream_index_) {
          av_packet_unref(packet_);
          continue;
        }
        rc = avcodec_send_packet(codec_, packet_);
        av_packet_unref(packet_);
        if (rc < 0) throw std::runtime_error(media_error("Cannot submit idle media frame", rc));
        break;
      }
    }
  }

  void rewind() {
    AVStream* stream = format_->streams[stream_index_];
    int64_t start = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
    int rc = av_seek_frame(format_, stream_index_, start, AVSEEK_FLAG_BACKWARD);
    if (rc < 0) throw std::runtime_error(media_error("Cannot loop idle video", rc));
    avcodec_flush_buffers(codec_);
    draining_ = false;
  }

 private:
  void convert(idle_frame& result) {
    result = idle_frame{};
    const int width = frame_->width, height = frame_->height;
    if (width <= 0 || height <= 0 || width > 7680 || height > 4320 ||
        uint64_t(width) * height > uint64_t(7680) * 4320)
      throw std::runtime_error("Idle media dimensions are unsupported");
    result.width = width;
    result.height = height;
    const AVPixelFormat format = static_cast<AVPixelFormat>(frame_->format);
    const bool full_range = frame_->color_range == AVCOL_RANGE_JPEG || format == AV_PIX_FMT_YUVJ420P;
    const bool bt709 = frame_->colorspace == AVCOL_SPC_BT709;
    const bool bt601 = frame_->colorspace == AVCOL_SPC_UNSPECIFIED ||
                       frame_->colorspace == AVCOL_SPC_BT470BG ||
                       frame_->colorspace == AVCOL_SPC_SMPTE170M;
    const int chroma_width = (width + 1) / 2;
    if (prefer_yuv_ && (format == AV_PIX_FMT_YUV420P || format == AV_PIX_FMT_YUVJ420P) &&
        (bt601 || bt709) && !(full_range && bt709) &&
        frame_->data[0] && frame_->data[1] && frame_->data[2] &&
        frame_->linesize[0] >= width && frame_->linesize[1] >= chroma_width &&
        frame_->linesize[2] >= chroma_width) {
      result.format = idle_pixel_format::yuv420p;
      result.colorspace = full_range ? idle_yuv_colorspace::full_range :
                          bt709 ? idle_yuv_colorspace::bt709 : idle_yuv_colorspace::bt601;
      AVFrame* retained = av_frame_clone(frame_);
      if (!retained) throw std::runtime_error("Cannot retain idle video frame");
      result.decoded = std::shared_ptr<AVFrame>(retained, [](AVFrame* frame) { av_frame_free(&frame); });
      for (int plane = 0; plane < 3; ++plane) {
        result.planes[plane] = retained->data[plane];
        result.strides[plane] = retained->linesize[plane];
      }
      result.stride = result.strides[0];
    } else {
      result.format = idle_pixel_format::bgra;
      if (prefer_yuv_ && !reported_conversion_) {
        std::fprintf(stderr, "Idle video format or color space requires CPU color conversion\n");
        reported_conversion_ = true;
      }
      scaler_ = sws_getCachedContext(scaler_, width, height, format,
                                     width, height, AV_PIX_FMT_BGRA, SWS_BILINEAR,
                                     nullptr, nullptr, nullptr);
      if (!scaler_) throw std::runtime_error("Cannot convert idle media frame");
      result.stride = width * 4;
      result.pixels.resize(size_t(result.stride) * height);
      uint8_t* output[] = {result.pixels.data(), nullptr, nullptr, nullptr};
      int strides[] = {result.stride, 0, 0, 0};
      if (sws_scale(scaler_, frame_->data, frame_->linesize, 0, height, output, strides) != height)
        throw std::runtime_error("Cannot convert idle media frame");
      const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(format);
      if (descriptor && (descriptor->flags & (AV_PIX_FMT_FLAG_ALPHA | AV_PIX_FMT_FLAG_PAL))) {
        for (size_t i = 0; i < result.pixels.size(); i += 4) {
          const unsigned alpha = result.pixels[i + 3];
          for (size_t channel = 0; channel < 3; ++channel)
            result.pixels[i + channel] = static_cast<uint8_t>((result.pixels[i + channel] * alpha + 127) / 255);
          result.pixels[i + 3] = 255;
        }
      }
    }
    AVRational sar = av_guess_sample_aspect_ratio(format_, format_->streams[stream_index_], frame_);
    result.aspect = double(width) / height;
    if (sar.num > 0 && sar.den > 0) result.aspect *= av_q2d(sar);
    result.timestamp = frame_->best_effort_timestamp == AV_NOPTS_VALUE
        ? -1 : frame_->best_effort_timestamp * av_q2d(format_->streams[stream_index_]->time_base);
  }
  void release() {
    sws_freeContext(scaler_);
    av_frame_free(&frame_);
    av_packet_free(&packet_);
    avcodec_free_context(&codec_);
    avformat_close_input(&format_);
  }
  AVFormatContext* format_ = nullptr;
  AVCodecContext* codec_ = nullptr;
  AVPacket* packet_ = nullptr;
  AVFrame* frame_ = nullptr;
  SwsContext* scaler_ = nullptr;
  int stream_index_ = -1;
  bool draining_ = false;
  bool prefer_yuv_ = false;
  bool reported_conversion_ = false;
  double frame_duration_ = 1.0 / 30;
};

class idle_media_player {
 public:
  idle_media_player(const std::string& path, const std::string& mode, bool prefer_yuv = false,
                    void (*notify)(void*) = nullptr, void* notify_data = nullptr)
      : decoder_(new idle_decoder(path, mode, prefer_yuv)), notify_(notify), notify_data_(notify_data) {
    if (!decoder_->next(pending_)) throw std::runtime_error("Idle media contains no decodable frame");
    if (mode == "video") {
      decoder_->rewind();
      thread_ = std::thread(&idle_media_player::play, this);
    } else decoder_.reset();
  }
  ~idle_media_player() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    wake_.notify_one();
    if (thread_.joinable()) thread_.join();
  }
  bool take_frame(idle_frame& frame) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (pending_.pixels.empty() && !pending_.decoded) return false;
    frame = std::move(pending_);
    pending_ = idle_frame{};
    return true;
  }
  std::string take_error() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string error;
    error.swap(error_);
    return error;
  }
 private:
  void play() {
    try {
      idle_decoder& decoder = *decoder_;
      auto origin = std::chrono::steady_clock::now();
      double first = -1, previous = -1;
      bool saw_frame = false;
      for (;;) {
        idle_frame frame;
        if (!decoder.next(frame)) {
          if (!saw_frame) throw std::runtime_error("Idle video contains no decodable frame");
          auto end = origin + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
              std::chrono::duration<double>(std::max(0.0, previous) + decoder.frame_duration()));
          std::unique_lock<std::mutex> lock(mutex_);
          if (wake_.wait_until(lock, end, [this] { return stopping_; })) return;
          lock.unlock();
          decoder.rewind();
          origin = std::chrono::steady_clock::now();
          first = previous = -1;
          saw_frame = false;
          continue;
        }
        saw_frame = true;
        if (first < 0 && frame.timestamp >= 0) first = frame.timestamp;
        double position = frame.timestamp >= 0 && first >= 0
            ? frame.timestamp - first : (previous < 0 ? 0 : previous + decoder.frame_duration());
        if (!std::isfinite(position) || position < 0 ||
            (previous >= 0 && (position < previous || position - previous > 10)))
          position = previous < 0 ? 0 : previous + decoder.frame_duration();
        previous = position;
        auto due = origin + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(position));
        std::unique_lock<std::mutex> lock(mutex_);
        if (wake_.wait_until(lock, due, [this] { return stopping_; })) return;
        const bool notify = pending_.pixels.empty() && !pending_.decoded;
        pending_ = std::move(frame);
        lock.unlock();
        if (notify && notify_) notify_(notify_data_);
      }
    } catch (const std::exception& error) {
      std::lock_guard<std::mutex> lock(mutex_);
      error_ = error.what();
      if (notify_) notify_(notify_data_);
    }
  }
  std::unique_ptr<idle_decoder> decoder_;
  void (*notify_)(void*) = nullptr;
  void* notify_data_ = nullptr;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool stopping_ = false;
  idle_frame pending_;
  std::string error_;
  std::thread thread_;
};

#endif
