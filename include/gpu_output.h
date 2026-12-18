#ifndef NDI_MONITOR_GPU_OUTPUT_H
#define NDI_MONITOR_GPU_OUTPUT_H

#include <SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

class gpu_output {
 public:
  gpu_output() {
    if (SDL_VideoInit("KMSDRM") != 0) fail("Cannot initialize SDL KMS/DRM video");
    video_initialized_ = true;
    try {
      SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
      SDL_DisplayMode mode = {};
      if (SDL_GetDesktopDisplayMode(0, &mode) != 0 || mode.w <= 0 || mode.h <= 0)
        fail("Cannot query KMS/DRM display mode");
      window_ = SDL_CreateWindow("NDI Monitor", SDL_WINDOWPOS_UNDEFINED,
                                 SDL_WINDOWPOS_UNDEFINED, mode.w, mode.h,
                                 SDL_WINDOW_FULLSCREEN_DESKTOP);
      if (!window_) fail("Cannot create KMS/DRM display");
      if (SDL_ShowCursor(SDL_DISABLE) < 0) fail("Cannot hide mouse cursor");
      renderer_ = SDL_CreateRenderer(
          window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
      if (!renderer_) fail("Cannot create accelerated KMS/DRM renderer");
      SDL_RendererInfo info = {};
      if (SDL_GetRendererInfo(renderer_, &info) != 0 ||
          !(info.flags & SDL_RENDERER_ACCELERATED) ||
          !(info.flags & SDL_RENDERER_PRESENTVSYNC)) {
        throw std::runtime_error(
            "KMS/DRM renderer must support GPU acceleration and vertical sync");
      }
      renderer_name_ = info.name ? info.name : "unknown";
      std::printf("Using accelerated KMS/DRM renderer: %s\n", renderer_name_.c_str());
      std::printf("Display mode: %dx%d at %d Hz\n", mode.w, mode.h, mode.refresh_rate);
      for (Uint32 i = 0; i < info.num_texture_formats; ++i) {
        if (info.texture_formats[i] == SDL_PIXELFORMAT_IYUV) supports_yuv420_ = true;
        if (info.texture_formats[i] == SDL_PIXELFORMAT_UYVY) supports_uyvy_ = true;
      }
      if (SDL_GetRendererOutputSize(renderer_, &width_, &height_) != 0 ||
          width_ <= 0 || height_ <= 0) {
        fail("Cannot query KMS/DRM renderer size");
      }
    } catch (...) {
      release();
      throw;
    }
  }

  ~gpu_output() { release(); }
  gpu_output(const gpu_output&) = delete;
  gpu_output& operator=(const gpu_output&) = delete;

  bool supports_yuv420() const { return supports_yuv420_; }
  bool supports_uyvy() const { return supports_uyvy_; }
  // UYVY is accepted natively or converted to a GPU-converted 4:2:0 texture.
  bool accepts_uyvy() const { return supports_uyvy_ || supports_yuv420_; }
  const std::string& renderer_name() const { return renderer_name_; }
  // Converts UYVY to YUV 4:2:0 even when the renderer accepts UYVY natively.
  void set_uyvy_to_yuv420(bool enabled) {
    if (enabled && !supports_yuv420_)
      throw std::runtime_error("GPU renderer does not support planar YUV textures");
    force_uyvy_to_yuv420_ = enabled;
  }

  void render(const uint8_t* pixels, int width, int height, int stride,
              Uint32 format, double aspect_ratio,
              SDL_YUV_CONVERSION_MODE color_mode = SDL_YUV_CONVERSION_AUTOMATIC,
              const uint8_t* u = nullptr, int u_stride = 0,
              const uint8_t* v = nullptr, int v_stride = 0) {
    upload(pixels, width, height, stride, format, color_mode, u, u_stride, v, v_stride);
    present(aspect_ratio);
  }

  void upload(const uint8_t* pixels, int width, int height, int stride,
              Uint32 format,
              SDL_YUV_CONVERSION_MODE color_mode = SDL_YUV_CONVERSION_AUTOMATIC,
              const uint8_t* u = nullptr, int u_stride = 0,
              const uint8_t* v = nullptr, int v_stride = 0) {
    const bool uyvy = format == SDL_PIXELFORMAT_UYVY;
    const bool yuv420 = format == SDL_PIXELFORMAT_IYUV;
    if (!uyvy && !yuv420 && format != SDL_PIXELFORMAT_BGRA32)
      throw std::runtime_error("Unsupported GPU video format");
    if (yuv420 && !supports_yuv420_)
      throw std::runtime_error("GPU renderer does not support planar YUV textures");
    if (!pixels || width <= 0 || height <= 0 ||
        (uyvy && width % 2 != 0) ||
        int64_t(stride) < int64_t(width) * (yuv420 ? 1 : uyvy ? 2 : 4) ||
        (yuv420 && (size_t(height) > SIZE_MAX / size_t(stride) ||
                    int64_t(stride) + 1 > INT32_MAX))) {
      throw std::runtime_error("Invalid NDI video frame");
    }
    const bool uyvy_to_yuv420 =
        uyvy && supports_yuv420_ && (force_uyvy_to_yuv420_ || !supports_uyvy_);
    const Uint32 texture_format = uyvy_to_yuv420 ? SDL_PIXELFORMAT_IYUV : format;
    if (uyvy_to_yuv420) color_mode = SDL_YUV_CONVERSION_AUTOMATIC;
    yuv_conversion_guard conversion(yuv420 || uyvy_to_yuv420, color_mode);
    if (!texture_ || texture_width_ != width || texture_height_ != height ||
        texture_format_ != texture_format ||
        (texture_format == SDL_PIXELFORMAT_IYUV && texture_color_mode_ != color_mode)) {
      if (texture_) SDL_DestroyTexture(texture_);
      texture_ = SDL_CreateTexture(renderer_, texture_format,
                                   SDL_TEXTUREACCESS_STREAMING, width, height);
      if (!texture_) fail("Cannot create GPU video texture");
      texture_width_ = width;
      texture_height_ = height;
      texture_format_ = texture_format;
      texture_color_mode_ = color_mode;
      if (SDL_SetTextureBlendMode(texture_, SDL_BLENDMODE_NONE) != 0)
        fail("Cannot configure GPU video texture");
    }
    if (uyvy_to_yuv420) {
      upload_uyvy_as_yuv420(pixels, width, height, stride);
    } else if (yuv420) {
      if (!u && !v) {
        const size_t y_size = size_t(stride) * height;
        const int chroma_stride = (stride + 1) / 2;
        const size_t chroma_height = (size_t(height) + 1) / 2;
        if (chroma_height > (SIZE_MAX - y_size) / size_t(chroma_stride) / 2)
          throw std::runtime_error("GPU video frame is too large");
        const size_t chroma_size = size_t(chroma_stride) * chroma_height;
        u = pixels + y_size;
        v = u + chroma_size;
        u_stride = v_stride = chroma_stride;
      }
      if (!u || !v || u_stride < (int64_t(width) + 1) / 2 ||
          v_stride < (int64_t(width) + 1) / 2)
        throw std::runtime_error("Invalid planar video frame");
      if (SDL_UpdateYUVTexture(texture_, nullptr, pixels, stride, u, u_stride,
                               v, v_stride) != 0)
        fail("Cannot upload planar video frame to GPU");
    } else if (SDL_UpdateTexture(texture_, nullptr, pixels, stride) != 0)
      fail("Cannot upload video frame to GPU");
  }

  void present(double aspect_ratio) {
    if (!texture_) {
      clear();
      return;
    }
    if (!std::isfinite(aspect_ratio) || aspect_ratio <= 0)
      aspect_ratio = double(texture_width_) / texture_height_;
    yuv_conversion_guard conversion(texture_format_ == SDL_PIXELFORMAT_IYUV, texture_color_mode_);
    if (SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255) != 0 ||
        SDL_RenderClear(renderer_) != 0)
      fail("Cannot clear GPU display");
    SDL_Rect destination = {0, 0, width_, height_};
    if (double(width_) / height_ > aspect_ratio) {
      destination.w = std::max(
          1, std::min(width_, int(std::lround(height_ * aspect_ratio))));
      destination.x = (width_ - destination.w) / 2;
    } else {
      destination.h = std::max(
          1, std::min(height_, int(std::lround(width_ / aspect_ratio))));
      destination.y = (height_ - destination.h) / 2;
    }
    if (SDL_RenderCopy(renderer_, texture_, nullptr, &destination) != 0)
      fail("Cannot render GPU video frame");
    SDL_RenderPresent(renderer_);
  }

  // Drops the current frame so the next owner of the display starts from black.
  void discard_frame() {
    if (texture_) SDL_DestroyTexture(texture_);
    texture_ = nullptr;
    texture_width_ = texture_height_ = 0;
    texture_format_ = SDL_PIXELFORMAT_UNKNOWN;
    force_uyvy_to_yuv420_ = false;
  }

  void clear() {
    if (!renderer_) return;
    if (SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255) != 0 ||
        SDL_RenderClear(renderer_) != 0)
      fail("Cannot clear GPU display");
    SDL_RenderPresent(renderer_);
  }

 private:
  struct yuv_conversion_guard {
    bool active;
    SDL_YUV_CONVERSION_MODE previous;
    yuv_conversion_guard(bool use_yuv, SDL_YUV_CONVERSION_MODE mode)
        : active(use_yuv), previous(SDL_YUV_CONVERSION_AUTOMATIC) {
      if (active) {
        previous = SDL_GetYUVConversionMode();
        SDL_SetYUVConversionMode(mode);
      }
    }
    ~yuv_conversion_guard() {
      if (active) SDL_SetYUVConversionMode(previous);
    }
  };

  // Writes straight into SDL's streaming IYUV buffer (Y, then U, then V; chroma
  // pitch is half the luma pitch) so the GPU, not the CPU, converts to RGB.
  // Vertical chroma is averaged from each pair of 4:2:2 rows.
  void upload_uyvy_as_yuv420(const uint8_t* pixels, int width, int height, int stride) {
    void* locked = nullptr;
    int pitch = 0;
    if (SDL_LockTexture(texture_, nullptr, &locked, &pitch) != 0)
      fail("Cannot lock GPU video texture");
    if (!locked || pitch < width) {
      SDL_UnlockTexture(texture_);
      throw std::runtime_error("GPU video texture has an invalid layout");
    }
    uint8_t* y_plane = static_cast<uint8_t*>(locked);
    const size_t chroma_pitch = (size_t(pitch) + 1) / 2;
    uint8_t* u_plane = y_plane + size_t(pitch) * height;
    uint8_t* v_plane = u_plane + chroma_pitch * ((size_t(height) + 1) / 2);
    const int pairs = width / 2;
    for (int row = 0; row < height; row += 2) {
      const uint8_t* __restrict top = pixels + size_t(row) * stride;
      const uint8_t* __restrict bottom = row + 1 < height ? top + stride : top;
      uint8_t* __restrict y_top = y_plane + size_t(row) * pitch;
      uint8_t* __restrict y_bottom = row + 1 < height ? y_top + pitch : y_top;
      uint8_t* __restrict u = u_plane + size_t(row / 2) * chroma_pitch;
      uint8_t* __restrict v = v_plane + size_t(row / 2) * chroma_pitch;
      for (int i = 0; i < pairs; ++i) {
        y_top[2 * i] = top[4 * i + 1];
        y_top[2 * i + 1] = top[4 * i + 3];
        y_bottom[2 * i] = bottom[4 * i + 1];
        y_bottom[2 * i + 1] = bottom[4 * i + 3];
        u[i] = uint8_t((top[4 * i] + bottom[4 * i] + 1) >> 1);
        v[i] = uint8_t((top[4 * i + 2] + bottom[4 * i + 2] + 1) >> 1);
      }
    }
    SDL_UnlockTexture(texture_);
  }

  static void fail(const char* message) {
    throw std::runtime_error(std::string(message) + ": " + SDL_GetError());
  }

  void release() {
    if (texture_) SDL_DestroyTexture(texture_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    if (video_initialized_) SDL_VideoQuit();
    texture_ = nullptr;
    renderer_ = nullptr;
    window_ = nullptr;
    video_initialized_ = false;
  }

  bool video_initialized_ = false;
  bool supports_yuv420_ = false;
  bool supports_uyvy_ = false;
  bool force_uyvy_to_yuv420_ = false;
  std::string renderer_name_;
  SDL_Window* window_ = nullptr;
  SDL_Renderer* renderer_ = nullptr;
  SDL_Texture* texture_ = nullptr;
  int width_ = 0;
  int height_ = 0;
  int texture_width_ = 0;
  int texture_height_ = 0;
  Uint32 texture_format_ = SDL_PIXELFORMAT_UNKNOWN;
  SDL_YUV_CONVERSION_MODE texture_color_mode_ = SDL_YUV_CONVERSION_AUTOMATIC;
};

#endif
