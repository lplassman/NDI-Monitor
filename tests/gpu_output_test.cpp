#include <cassert>
#include <cstring>
#include <SDL.h>
#include "gpu_output.h"

static int window_token, renderer_token, texture_token;
static int texture_creates = 0, texture_destroys = 0, uploads = 0, presents = 0;
static bool fail_texture = false;
static Uint32 last_format;
static int last_pitch;
static const void* last_pixels;
static SDL_Rect last_destination;

extern "C" int SDL_VideoInit(const char* driver) {
  assert(std::strcmp(driver, "KMSDRM") == 0);
  return 0;
}
extern "C" void SDL_VideoQuit() {}
extern "C" SDL_bool SDL_SetHint(const char*, const char*) { return SDL_TRUE; }
extern "C" int SDL_GetDesktopDisplayMode(int, SDL_DisplayMode* mode) {
  mode->w = 1920;
  mode->h = 1080;
  return 0;
}
extern "C" SDL_Window* SDL_CreateWindow(const char*, int, int, int, int, Uint32) {
  return reinterpret_cast<SDL_Window*>(&window_token);
}
extern "C" SDL_Renderer* SDL_CreateRenderer(SDL_Window*, int, Uint32 flags) {
  assert(flags == (SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC));
  return reinterpret_cast<SDL_Renderer*>(&renderer_token);
}
extern "C" int SDL_GetRendererInfo(SDL_Renderer*, SDL_RendererInfo* info) {
  info->name = "test";
  info->flags = SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC;
  return 0;
}
extern "C" int SDL_GetRendererOutputSize(SDL_Renderer*, int* width, int* height) {
  *width = 1920;
  *height = 1080;
  return 0;
}
extern "C" SDL_Texture* SDL_CreateTexture(SDL_Renderer*, Uint32 format, int access,
                                          int, int) {
  assert(access == SDL_TEXTUREACCESS_STREAMING);
  ++texture_creates;
  last_format = format;
  if (fail_texture) return nullptr;
  return reinterpret_cast<SDL_Texture*>(&texture_token);
}
extern "C" int SDL_SetTextureBlendMode(SDL_Texture*, SDL_BlendMode mode) {
  assert(mode == SDL_BLENDMODE_NONE);
  return 0;
}
extern "C" int SDL_UpdateTexture(SDL_Texture*, const SDL_Rect*, const void* pixels, int pitch) {
  ++uploads;
  last_pitch = pitch;
  last_pixels = pixels;
  return 0;
}
extern "C" int SDL_SetRenderDrawColor(SDL_Renderer*, Uint8, Uint8, Uint8, Uint8) { return 0; }
extern "C" int SDL_RenderClear(SDL_Renderer*) { return 0; }
extern "C" int SDL_RenderCopy(SDL_Renderer*, SDL_Texture*, const SDL_Rect*, const SDL_Rect* dst) {
  last_destination = *dst;
  return 0;
}
extern "C" void SDL_RenderPresent(SDL_Renderer*) { ++presents; }
extern "C" void SDL_DestroyTexture(SDL_Texture*) { ++texture_destroys; }
extern "C" void SDL_DestroyRenderer(SDL_Renderer*) {}
extern "C" void SDL_DestroyWindow(SDL_Window*) {}
extern "C" const char* SDL_GetError() { return "test error"; }

int main() {
  uint8_t pixels[32] = {};
  {
    gpu_output output;
    output.render(pixels, 2, 2, 6, SDL_PIXELFORMAT_UYVY, 1);
    assert(texture_creates == 1 && last_format == SDL_PIXELFORMAT_UYVY);
    assert(last_pixels == pixels && last_pitch == 6 && uploads == 1 && presents == 1);
    assert(last_destination.x == 420 && last_destination.y == 0 &&
           last_destination.w == 1080 && last_destination.h == 1080);
    output.render(pixels, 2, 2, 4, SDL_PIXELFORMAT_UYVY, 1);
    assert(texture_creates == 1 && texture_destroys == 0);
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
    assert(uploads == 5);
  }
  assert(texture_destroys == 4);
  {
    gpu_output output;
    fail_texture = true;
    try {
      output.render(pixels, 2, 2, 4, SDL_PIXELFORMAT_UYVY, 1);
      assert(false);
    } catch (const std::runtime_error& error) {
      assert(std::strstr(error.what(), "Cannot create GPU video texture"));
    }
  }
  assert(texture_destroys == 4);
}
