#include "../include/idle_media.h"
#include <cassert>
#include <chrono>
#include <iostream>
#include <fstream>
#include <iterator>
#include <thread>
#include <atomic>

extern "C" {
#include <libavutil/cpu.h>
}

static idle_decoder_threading automatic_threading(const char* path) {
  AVFormatContext* format = nullptr;
  assert(avformat_open_input(&format, path, nullptr, nullptr) == 0);
  assert(avformat_find_stream_info(format, nullptr) >= 0);
  const int index = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  assert(index >= 0);
  const AVCodec* codec = avcodec_find_decoder(format->streams[index]->codecpar->codec_id);
  assert(codec);
  AVCodecContext* context = avcodec_alloc_context3(codec);
  assert(context && avcodec_parameters_to_context(context, format->streams[index]->codecpar) >= 0);
  context->max_pixels = int64_t(7680) * 4320;
  context->thread_count = 0;
  assert(avcodec_open2(context, codec, nullptr) >= 0);
  const idle_decoder_threading result{context->thread_count, context->active_thread_type};
  avcodec_free_context(&context);
  avformat_close_input(&format);
  return result;
}

int main(int argc, char** argv) {
  assert(argc == 3 || argc == 4 || argc == 5 || argc == 8);
  idle_frame frame;
  {
    idle_decoder image(argv[1], "image");
    assert(image.next(frame));
    assert(frame.width == 16 && frame.height == 16 && frame.pixels.size() == 16 * 16 * 4);
    assert(!image.next(frame));
  }
  {
    idle_decoder video(argv[2], "video");
    const idle_decoder_threading expected = automatic_threading(argv[2]);
    const idle_decoder_threading actual = video.threading();
    assert(actual.count == expected.count && actual.type == expected.type);
    assert(video.next(frame));
    double first = frame.timestamp;
    assert(video.next(frame));
    assert(frame.timestamp > first);
    int frame_count = 2;
    while (video.next(frame)) ++frame_count;
    if (argc >= 5) assert(frame_count == 4);
    video.rewind();
    assert(video.next(frame));
    assert(frame.timestamp == first);
  }
  for (int cpu_count : {1, 4}) {
    av_cpu_force_count(cpu_count);
    idle_decoder video(argv[2], "video");
    const idle_decoder_threading expected = automatic_threading(argv[2]);
    const idle_decoder_threading actual = video.threading();
    assert(actual.count == expected.count && actual.type == expected.type);
    assert(video.next(frame));
  }
  av_cpu_force_count(0);
  try { idle_decoder invalid(argv[1], "video"); assert(false); }
  catch (const std::runtime_error&) {}
  if (argc >= 4) {
    idle_decoder transparent(argv[3], "image");
    assert(transparent.next(frame));
    for (size_t i = 0; i < frame.pixels.size(); i += 4)
      assert(frame.pixels[i] == 0 && frame.pixels[i + 1] == 0 &&
             frame.pixels[i + 2] == 0 && frame.pixels[i + 3] == 255);
  }
  if (argc >= 5) {
    idle_decoder video(argv[2], "video", true);
    assert(video.next(frame));
    assert(frame.format == idle_pixel_format::yuv420p && frame.decoded && frame.pixels.empty());
    assert(frame.planes[0] == frame.decoded->data[0]);
    std::ifstream reference(argv[4], std::ios::binary);
    std::vector<uint8_t> expected((std::istreambuf_iterator<char>(reference)),
                                  std::istreambuf_iterator<char>());
    assert(!expected.empty());
    size_t offset = 0;
    for (int plane = 0; plane < 3; ++plane) {
      const int width = plane ? (frame.width + 1) / 2 : frame.width;
      const int height = plane ? (frame.height + 1) / 2 : frame.height;
      for (int y = 0; y < height; ++y) {
        assert(offset + width <= expected.size());
        assert(std::equal(frame.planes[plane] + y * frame.strides[plane],
                          frame.planes[plane] + y * frame.strides[plane] + width,
                          expected.begin() + offset));
        offset += width;
      }
    }
    assert(offset == expected.size());
    idle_frame retained = frame;
    assert(video.next(frame));
    assert(retained.planes[0] == retained.decoded->data[0]);
    assert(retained.planes[0][0] == expected[0]);
    idle_decoder bgra(argv[2], "video", false);
    assert(bgra.next(frame));
    assert(frame.format == idle_pixel_format::bgra && frame.stride == frame.width * 4);
  }
  if (argc == 8) {
    idle_decoder limited709(argv[5], "video", true);
    assert(limited709.next(frame) && frame.format == idle_pixel_format::yuv420p &&
           frame.colorspace == idle_yuv_colorspace::bt709);
    idle_decoder full709(argv[6], "video", true);
    assert(full709.next(frame) && frame.format == idle_pixel_format::bgra);
    idle_decoder full601(argv[7], "video", true);
    assert(full601.next(frame) && frame.format == idle_pixel_format::yuv420p &&
           frame.colorspace == idle_yuv_colorspace::full_range);
  }
  try { idle_decoder missing("/no/such/idle-media", "image"); assert(false); }
  catch (const std::runtime_error&) {}
  {
    std::atomic<int> notifications{0};
    idle_media_player player(argv[2], "video", true,
        [](void* data) { ++*static_cast<std::atomic<int>*>(data); }, &notifications);
    int observed = 0;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    double last = -1;
    bool looped = false;
    while (std::chrono::steady_clock::now() < deadline && !looped) {
      if (player.take_frame(frame)) {
        if (argc >= 5) assert(frame.format == idle_pixel_format::yuv420p);
        ++observed;
        if (last > frame.timestamp) looped = true;
        last = frame.timestamp;
      }
      assert(player.take_error().empty());
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(observed >= 3 && looped && notifications > 0);
  }
  std::cout << "Idle image and looping video tests passed\n";
}
