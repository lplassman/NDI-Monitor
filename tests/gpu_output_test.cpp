#include <cassert>
#include <cstring>
#include <SDL.h>
#include "gpu_output.h"

static int window_token, renderer_token, texture_tokens[64];
static int texture_creates = 0, texture_destroys = 0, uploads = 0, presents = 0;
static int clears = 0;
static bool fail_texture = false;
static bool planar_supported = true;
static bool uyvy_supported = true;
static bool fail_copy = false;
static bool fail_hide_cursor = false;
static int cursor_hides = 0, video_quits = 0, window_destroys = 0;
static bool window_created = false;
static Uint32 last_format;
static int last_pitch;
static const void* last_pixels;
static SDL_Texture *last_uploaded_texture, *last_copied_texture;
static SDL_Rect last_destination;
static const Uint8 *last_y, *last_u, *last_v;
static int last_y_pitch, last_u_pitch, last_v_pitch;
static SDL_YUV_CONVERSION_MODE conversion_mode = SDL_YUV_CONVERSION_AUTOMATIC;
static SDL_YUV_CONVERSION_MODE copied_mode;
static SDL_YUV_CONVERSION_MODE created_mode;
static int created_width, created_height, locks = 0, unlocks = 0;
static const int lock_padding = 2;
static uint8_t locked_pixels[256];

extern "C" int SDL_VideoInit(const char* driver) {
  assert(std::strcmp(driver, "KMSDRM") == 0);
  return 0;
}
extern "C" void SDL_VideoQuit() { ++video_quits; }
extern "C" SDL_bool SDL_SetHint(const char*, const char*) { return SDL_TRUE; }
extern "C" int SDL_GetDesktopDisplayMode(int, SDL_DisplayMode* mode) {
  mode->w = 1920;
  mode->h = 1080;
  mode->refresh_rate = 60;
  return 0;
}
extern "C" SDL_Window* SDL_CreateWindow(const char*, int, int, int, int, Uint32) {
  window_created = true;
  return reinterpret_cast<SDL_Window*>(&window_token);
}
extern "C" int SDL_ShowCursor(int toggle) {
  assert(window_created && toggle == SDL_DISABLE);
  ++cursor_hides;
  return fail_hide_cursor ? -1 : SDL_ENABLE;
}
extern "C" SDL_Renderer* SDL_CreateRenderer(SDL_Window*, int, Uint32 flags) {
  assert(flags == (SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC));
  assert(cursor_hides > 0);
  return reinterpret_cast<SDL_Renderer*>(&renderer_token);
}
extern "C" int SDL_GetRendererInfo(SDL_Renderer*, SDL_RendererInfo* info) {
  info->name = "test";
  info->flags = SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC;
  info->num_texture_formats = 0;
  if (planar_supported) info->texture_formats[info->num_texture_formats++] = SDL_PIXELFORMAT_IYUV;
  if (uyvy_supported) info->texture_formats[info->num_texture_formats++] = SDL_PIXELFORMAT_UYVY;
  return 0;
}
extern "C" int SDL_GetRendererOutputSize(SDL_Renderer*, int* width, int* height) {
  *width = 1920;
  *height = 1080;
  return 0;
}
extern "C" SDL_Texture* SDL_CreateTexture(SDL_Renderer*, Uint32 format, int access,
                                          int width, int height) {
  assert(access == SDL_TEXTUREACCESS_STREAMING);
  ++texture_creates;
  created_width = width;
  created_height = height;
  last_format = format;
  created_mode = conversion_mode;
  if (fail_texture) return nullptr;
  assert(texture_creates <= 64);
  return reinterpret_cast<SDL_Texture*>(&texture_tokens[texture_creates - 1]);
}
extern "C" int SDL_SetTextureBlendMode(SDL_Texture*, SDL_BlendMode mode) {
  assert(mode == SDL_BLENDMODE_NONE);
  return 0;
}
extern "C" int SDL_UpdateTexture(SDL_Texture* texture, const SDL_Rect*, const void* pixels, int pitch) {
  ++uploads;
  last_pitch = pitch;
  last_pixels = pixels;
  last_uploaded_texture = texture;
  return 0;
}
extern "C" int SDL_UpdateYUVTexture(SDL_Texture* texture, const SDL_Rect*, const Uint8* y, int yp,
                                     const Uint8* u, int up, const Uint8* v, int vp) {
  ++uploads;
  last_uploaded_texture = texture;
  last_y = y; last_u = u; last_v = v;
  last_y_pitch = yp; last_u_pitch = up; last_v_pitch = vp;
  return 0;
}
extern "C" int SDL_LockTexture(SDL_Texture* texture, const SDL_Rect* rect, void** pixels, int* pitch) {
  assert(!rect && last_format == SDL_PIXELFORMAT_IYUV && locks == unlocks);
  ++locks;
  last_uploaded_texture = texture;
  *pitch = created_width + lock_padding;
  std::memset(locked_pixels, 0xee, sizeof locked_pixels);
  *pixels = locked_pixels;
  return 0;
}
extern "C" void SDL_UnlockTexture(SDL_Texture*) { ++unlocks; ++uploads; }
extern "C" SDL_YUV_CONVERSION_MODE SDL_GetYUVConversionMode() { return conversion_mode; }
extern "C" void SDL_SetYUVConversionMode(SDL_YUV_CONVERSION_MODE mode) { conversion_mode = mode; }
extern "C" int SDL_SetRenderDrawColor(SDL_Renderer*, Uint8, Uint8, Uint8, Uint8) { return 0; }
extern "C" int SDL_RenderClear(SDL_Renderer*) { ++clears; return 0; }
extern "C" int SDL_RenderCopy(SDL_Renderer*, SDL_Texture* texture, const SDL_Rect*, const SDL_Rect* dst) {
  last_copied_texture = texture;
  last_destination = *dst;
  copied_mode = conversion_mode;
  return fail_copy ? -1 : 0;
}
extern "C" void SDL_RenderPresent(SDL_Renderer*) { ++presents; }
extern "C" void SDL_DestroyTexture(SDL_Texture*) { ++texture_destroys; }
extern "C" void SDL_DestroyRenderer(SDL_Renderer*) {}
extern "C" void SDL_DestroyWindow(SDL_Window*) { ++window_destroys; window_created = false; }
extern "C" const char* SDL_GetError() { return "test error"; }

int main() {
  uint8_t pixels[32] = {};
  {
    gpu_output output;
    assert(cursor_hides == 1);
    assert(output.supports_uyvy());
    output.render(pixels, 2, 2, 6, SDL_PIXELFORMAT_UYVY, 1);
    assert(texture_creates == 1 && last_format == SDL_PIXELFORMAT_UYVY);
    assert(last_pixels == pixels && last_pitch == 6 && uploads == 1 && presents == 1);
    assert(last_destination.x == 420 && last_destination.y == 0 &&
           last_destination.w == 1080 && last_destination.h == 1080);
    SDL_Texture* first_texture = last_uploaded_texture;
    assert(last_copied_texture == first_texture);
    output.render(pixels, 2, 2, 4, SDL_PIXELFORMAT_UYVY, 1);
    assert(texture_creates == 1 && texture_destroys == 0);
    assert(last_uploaded_texture == first_texture && last_copied_texture == first_texture);
    output.render(pixels, 2, 2, 6, SDL_PIXELFORMAT_UYVY, 1);
    assert(texture_creates == 1 && last_uploaded_texture == first_texture);
    output.render(pixels, 2, 2, 8, SDL_PIXELFORMAT_BGRA32, 1);
    assert(texture_creates == 2 && texture_destroys == 1);
    assert(last_format == SDL_PIXELFORMAT_BGRA32 && last_pitch == 8);
    output.render(pixels, 4, 2, 8, SDL_PIXELFORMAT_UYVY, 2);
    assert(texture_creates == 3 && texture_destroys == 2);
    assert(last_format == SDL_PIXELFORMAT_UYVY && last_pitch == 8);
    output.render(pixels, 6, 2, 12, SDL_PIXELFORMAT_UYVY, 3);
    assert(texture_creates == 4 && texture_destroys == 3);
    try {
      output.render(pixels, 3, 2, 6, SDL_PIXELFORMAT_UYVY, 1);
      assert(false);
    } catch (const std::runtime_error&) {}
    try {
      output.render(pixels, 2, 2, 3, SDL_PIXELFORMAT_UYVY, 1);
      assert(false);
    } catch (const std::runtime_error&) {}
    assert(uploads == 6);
    const int previous_presents = presents;
    output.upload(pixels, 6, 2, 12, SDL_PIXELFORMAT_UYVY);
    assert(uploads == 7 && presents == previous_presents);
    output.present(3);
    output.present(3);
    assert(uploads == 7 && presents == previous_presents + 2);
    const int previous_clears = clears;
    output.present(1920.0 / 1080);
    assert(clears == previous_clears + 1);
    output.present(1);
    assert(clears == previous_clears + 2);
    const int previous_creates = texture_creates;
    for (int frame = 0; frame < 30; ++frame)
      output.render(pixels, 6, 2, 12, SDL_PIXELFORMAT_UYVY, 3);
    assert(texture_creates == previous_creates);
  }
  assert(texture_destroys == 4);
  {
    gpu_output output;
    assert(cursor_hides == 2);
    fail_texture = true;
    try {
      output.render(pixels, 2, 2, 4, SDL_PIXELFORMAT_UYVY, 1);
      assert(false);
    } catch (const std::runtime_error& error) {
      assert(std::strstr(error.what(), "Cannot create GPU video texture"));
    }
  }
  assert(texture_destroys == 4);
  fail_texture = false;
  {
    gpu_output output;
    assert(cursor_hides == 3);
    assert(output.supports_yuv420() && output.renderer_name() == "test");
    const int previous_locks = locks;
    output.set_uyvy_to_yuv420(true);
    output.render(pixels, 4, 2, 8, SDL_PIXELFORMAT_UYVY, 1);
    assert(last_format == SDL_PIXELFORMAT_IYUV && locks == previous_locks + 1);
    output.set_uyvy_to_yuv420(false);
    output.render(pixels, 4, 2, 8, SDL_PIXELFORMAT_UYVY, 1);
    assert(last_format == SDL_PIXELFORMAT_UYVY && locks == previous_locks + 1);
    output.render(pixels, 3, 3, 3, SDL_PIXELFORMAT_IYUV, 1, SDL_YUV_CONVERSION_BT709);
    assert(last_format == SDL_PIXELFORMAT_IYUV && created_mode == SDL_YUV_CONVERSION_BT709);
    assert(last_y == pixels && last_u == pixels + 9 && last_v == pixels + 13);
    assert(last_y_pitch == 3 && last_u_pitch == 2 && last_v_pitch == 2);
    assert(copied_mode == SDL_YUV_CONVERSION_BT709 && conversion_mode == SDL_YUV_CONVERSION_AUTOMATIC);
    uint8_t u[8] = {}, v[10] = {};
    output.render(pixels, 3, 3, 4, SDL_PIXELFORMAT_IYUV, 1, SDL_YUV_CONVERSION_BT709,
                  u, 4, v, 5);
    assert(last_y == pixels && last_u == u && last_v == v);
    assert(last_y_pitch == 4 && last_u_pitch == 4 && last_v_pitch == 5);
    try {
      output.render(pixels, 3, 3, 4, SDL_PIXELFORMAT_IYUV, 1,
                    SDL_YUV_CONVERSION_BT709, u, 1, v, 5);
      assert(false);
    } catch (const std::runtime_error&) {}
    int previous_creates = texture_creates;
    output.render(pixels, 3, 3, 3, SDL_PIXELFORMAT_IYUV, 1, SDL_YUV_CONVERSION_BT709);
    assert(texture_creates == previous_creates);
    output.render(pixels, 3, 3, 3, SDL_PIXELFORMAT_IYUV, 1, SDL_YUV_CONVERSION_JPEG);
    assert(texture_creates == previous_creates + 1 && created_mode == SDL_YUV_CONVERSION_JPEG);
    fail_copy = true;
    try { output.render(pixels, 3, 3, 3, SDL_PIXELFORMAT_IYUV, 1, SDL_YUV_CONVERSION_BT601); assert(false); }
    catch (const std::runtime_error&) {}
    assert(conversion_mode == SDL_YUV_CONVERSION_AUTOMATIC);
    fail_copy = false;
    try { output.render(pixels, 3, 3, 2, SDL_PIXELFORMAT_IYUV, 1); assert(false); }
    catch (const std::runtime_error&) {}
  }
  uyvy_supported = false;
  {
    gpu_output output;
    assert(output.accepts_uyvy() && !output.supports_uyvy());
    // 4x3 UYVY with a padded stride: rows are U Y V Y U Y V Y.
    const uint8_t uyvy[] = {
      10, 1, 20, 2, 30, 3, 40, 4, 0, 0,
      12, 5, 22, 6, 33, 7, 44, 8, 0, 0,
      50, 9, 60, 10, 70, 11, 80, 12, 0, 0,
    };
    const int previous_uploads = uploads;
    output.render(uyvy, 4, 3, 10, SDL_PIXELFORMAT_UYVY, 1, SDL_YUV_CONVERSION_JPEG);
    assert(last_format == SDL_PIXELFORMAT_IYUV && created_mode == SDL_YUV_CONVERSION_AUTOMATIC);
    assert(locks == 2 && unlocks == 2 && uploads == previous_uploads + 1);
    const int pitch = 4 + lock_padding, chroma_pitch = pitch / 2;
    const uint8_t expected_y[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    for (int row = 0; row < 3; ++row)
      assert(std::memcmp(locked_pixels + row * pitch, expected_y + row * 4, 4) == 0);
    const uint8_t* u = locked_pixels + pitch * 3;
    const uint8_t* v = u + chroma_pitch * 2;
    assert(u[0] == 11 && u[1] == 32 && u[chroma_pitch] == 50 && u[chroma_pitch + 1] == 70);
    assert(v[0] == 21 && v[1] == 42 && v[chroma_pitch] == 60 && v[chroma_pitch + 1] == 80);
    const int previous_creates = texture_creates;
    output.render(uyvy, 4, 3, 10, SDL_PIXELFORMAT_UYVY, 1);
    assert(texture_creates == previous_creates && locks == 3 && unlocks == 3);    const int previous_destroys = texture_destroys;
    output.discard_frame();
    assert(texture_destroys == previous_destroys + 1);
    last_copied_texture = nullptr;
    output.present(1);
    assert(!last_copied_texture);
    output.render(uyvy, 4, 3, 10, SDL_PIXELFORMAT_UYVY, 1);
    assert(texture_creates == previous_creates + 1 && last_copied_texture);
  }
  planar_supported = false;
  {
    gpu_output output;
    assert(cursor_hides == 5);
    assert(!output.supports_yuv420());
    assert(!output.supports_uyvy() && !output.accepts_uyvy());
    try { output.set_uyvy_to_yuv420(true); assert(false); }
    catch (const std::runtime_error&) {}
    try { output.render(pixels, 2, 2, 2, SDL_PIXELFORMAT_IYUV, 1); assert(false); }
    catch (const std::runtime_error&) {}
  }
  fail_hide_cursor = true;
  const int quits_before = video_quits;
  const int windows_before = window_destroys;
  try { gpu_output output; assert(false); }
  catch (const std::runtime_error& error) {
    assert(std::strstr(error.what(), "Cannot hide mouse cursor"));
  }
  assert(cursor_hides == 6 && video_quits == quits_before + 1 &&
         window_destroys == windows_before + 1 && !window_created);
}
