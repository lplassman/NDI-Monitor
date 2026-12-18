#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <vector>
#include <SDL.h>

#define NDI_MONITOR_GPU_OUTPUT_H
static int gpu_creates = 0, gpu_clears = 0, gpu_destroys = 0, gpu_discards = 0;
static int uploads = 0, presents = 0;
static bool gpu_upload_fails = false, gpu_present_fails = false, frame_owned = false;
static bool native_uyvy = true;
static bool planar_yuv = false;
static bool requested_uyvy = true;
static bool forced_yuv420 = false;
static const uint8_t* gpu_input;
static Uint32 gpu_format;
static int gpu_stride;
static std::vector<uint8_t> gpu_pixels;
class gpu_output {
 public:
  gpu_output() { ++gpu_creates; }
  ~gpu_output() { ++gpu_destroys; }
  bool supports_yuv420() const { return planar_yuv; }
  bool supports_uyvy() const { return native_uyvy; }
  const std::string& renderer_name() const { static const std::string name = "mock"; return name; }
  void set_uyvy_to_yuv420(bool enabled) {
    if (enabled && !planar_yuv) throw std::runtime_error("no planar YUV");
    forced_yuv420 = enabled;
  }
  void upload(const uint8_t* pixels, int width, int height, int stride,
              Uint32 format, SDL_YUV_CONVERSION_MODE = SDL_YUV_CONVERSION_AUTOMATIC,
              const uint8_t* = nullptr, int = 0, const uint8_t* = nullptr, int = 0) {
    assert(frame_owned && width == 2 && height == 2);
    if (gpu_upload_fails) throw std::runtime_error("upload failed");
    ++uploads;
    gpu_input = pixels;
    gpu_format = format;
    gpu_stride = stride;
    gpu_pixels.assign(pixels, pixels + stride * height);
  }
  void present(double) {
    assert(!frame_owned);
    if (gpu_present_fails) throw std::runtime_error("present failed");
    ++presents;
  }
  void render(const uint8_t*, int, int, int, Uint32, double,
              SDL_YUV_CONVERSION_MODE = SDL_YUV_CONVERSION_AUTOMATIC,
              const uint8_t* = nullptr, int = 0, const uint8_t* = nullptr, int = 0) {}
  void clear() { ++gpu_clears; }
  void discard_frame() { ++gpu_discards; forced_yuv420 = false; }
};

#define main ndi_monitor_main
#include "../ndi_monitor.cpp"
#undef main

static uint8_t video_pixels[] = {0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0};
static uint8_t uyvy_pixels[] = {128, 16, 128, 32, 99, 99, 128, 48, 128, 64, 99, 99};
static int receiver_token, finder_token, sync_token;
static int creates = 0, destroys = 0, sync_creates = 0, sync_destroys = 0, connects = 0, disconnects = 0;
static int captures = 0, frames_freed = 0;
static bool create_fails = false, sync_create_fails = false;
enum class capture_mode { video, alpha, cadence, empty, no_timestamp,
                          bad_format, bad_stride, missing_data, odd_width };
static capture_mode mode = capture_mode::video;
static NDIlib_source_t sources[] = {
  {"Test source", "127.0.0.1:5960"}, {"Second source", "127.0.0.1:5961"}
};

extern "C" bool NDIlib_initialize() { return true; }
extern "C" void NDIlib_destroy() {}
extern "C" const char* NDIlib_version() { return "NDI SDK TEST 6.0"; }
extern "C" NDIlib_find_instance_t NDIlib_find_create_v2(const NDIlib_find_create_t*) {
  return reinterpret_cast<NDIlib_find_instance_t>(&finder_token);
}
extern "C" void NDIlib_find_destroy(NDIlib_find_instance_t) {}
extern "C" const NDIlib_source_t* NDIlib_find_get_current_sources(
    NDIlib_find_instance_t, uint32_t* count) {
  *count = 2;
  return sources;
}
extern "C" NDIlib_recv_instance_t NDIlib_recv_create_v3(const NDIlib_recv_create_v3_t* settings) {
  std::string note;
  requested_uyvy = resolve_video_pipeline(app_settings.video_pipeline, native_uyvy, planar_yuv, note) != "rgb";
  assert(settings->color_format == (requested_uyvy ? NDIlib_recv_color_format_UYVY_BGRA
                                                   : NDIlib_recv_color_format_BGRX_BGRA));
  assert(settings->bandwidth == NDIlib_recv_bandwidth_highest && !settings->allow_video_fields);
  assert(!settings->source_to_connect_to.p_ndi_name);
  ++creates;
  return create_fails ? nullptr : reinterpret_cast<NDIlib_recv_instance_t>(&receiver_token);
}
extern "C" void NDIlib_recv_destroy(NDIlib_recv_instance_t receiver) {
  assert(receiver == reinterpret_cast<NDIlib_recv_instance_t>(&receiver_token));
  assert(sync_creates == sync_destroys);
  ++destroys;
}
extern "C" void NDIlib_recv_connect(NDIlib_recv_instance_t receiver, const NDIlib_source_t* source) {
  assert(receiver == reinterpret_cast<NDIlib_recv_instance_t>(&receiver_token));
  if (!source) {
    assert(sync_creates == sync_destroys + 1);
    ++disconnects;
    return;
  }
  assert(sync_creates == sync_destroys + 1);
  assert(std::strcmp(source->p_ndi_name, "Test source") == 0);
  ++connects;
  captures = 0;
}
extern "C" NDIlib_framesync_instance_t NDIlib_framesync_create(NDIlib_recv_instance_t) {
  if (sync_create_fails) return nullptr;
  ++sync_creates;
  return reinterpret_cast<NDIlib_framesync_instance_t>(&sync_token);
}
extern "C" void NDIlib_framesync_destroy(NDIlib_framesync_instance_t) {
  assert(!frame_owned);
  ++sync_destroys;
}
extern "C" void NDIlib_framesync_capture_video(
    NDIlib_framesync_instance_t, NDIlib_video_frame_v2_t* video, NDIlib_frame_format_type_e field) {
  assert(!frame_owned && field == NDIlib_frame_format_type_progressive);
  frame_owned = true;
  const int capture = captures++;
  if (mode == capture_mode::empty) {
    std::memset(video, 0, sizeof(*video));
    return;
  }
  video->xres = mode == capture_mode::odd_width ? 1 : 2;
  video->yres = 2;
  const bool uyvy = requested_uyvy && mode != capture_mode::alpha;
  video->line_stride_in_bytes = mode == capture_mode::bad_stride ? 1 : uyvy ? 6 : 8;
  video->picture_aspect_ratio = 1;
  video->p_data = mode == capture_mode::missing_data ? nullptr : uyvy ? uyvy_pixels : video_pixels;
  video->FourCC = mode == capture_mode::bad_format ? NDIlib_FourCC_video_type_UYVA :
                  uyvy ? NDIlib_FourCC_video_type_UYVY : NDIlib_FourCC_video_type_BGRA;
  video->timestamp = mode == capture_mode::no_timestamp ? NDIlib_recv_timestamp_undefined :
                     mode == capture_mode::cadence ? 1 + capture / 2 : 1;
}
extern "C" void NDIlib_framesync_free_video(NDIlib_framesync_instance_t, NDIlib_video_frame_v2_t*) {
  assert(frame_owned);
  frame_owned = false;
  ++frames_freed;
}
extern "C" void NDIlib_recv_get_performance(
    NDIlib_recv_instance_t, NDIlib_recv_performance_t* total, NDIlib_recv_performance_t* dropped) {
  total->video_frames = captures;
  dropped->video_frames = 0;
}

static void command(mg_connection& client, const char* json) {
  mg_ws_message message = {};
  message.data.ptr = json;
  message.data.len = std::strlen(json);
  fn(&client, MG_EV_WS_MSG, &message, nullptr);
}

int main() {
  {
    monitor receiver("Test source");
    assert(captures == 0);
    receiver.present_pending();
    assert(!receiver.failed() && frames_freed == 1 && presents == 1);
    assert(gpu_input == uyvy_pixels && gpu_format == SDL_PIXELFORMAT_UYVY && gpu_stride == 6);
    assert(gpu_pixels == std::vector<uint8_t>(uyvy_pixels, uyvy_pixels + sizeof(uyvy_pixels)));
    receiver.present_pending();
    assert(uploads == 1 && presents == 2 && frames_freed == 2);
    mode = capture_mode::alpha;
    receiver.present_pending();
    assert(uploads == 2 && gpu_input == video_pixels && gpu_format == SDL_PIXELFORMAT_BGRA32);
  }
  assert(gpu_clears == 1 && gpu_creates == 1 && gpu_destroys == 0 && gpu_discards == 1);
  assert(creates == 1 && destroys == 0 && connects == 1 && disconnects == 1);
  assert(sync_creates == 1 && sync_destroys == 1);
  mode = capture_mode::cadence;
  {
    monitor receiver("Test source");
    const int previous_uploads = uploads, previous_presents = presents, previous_frees = frames_freed;
    for (int tick = 0; tick < 60; ++tick) receiver.present_pending();
    assert(!receiver.failed() && captures == 60);
    assert(uploads - previous_uploads == 30 && presents - previous_presents == 60);
    assert(frames_freed - previous_frees == 60);
  }
  // The receiver is reused across streams and recreated only for creation-time settings.
  assert(creates == 1 && destroys == 0 && connects == 2 && disconnects == 2 && sync_creates == 2);
  app_settings.receiver_id = "Renamed";
  { monitor receiver("Test source"); }
  assert(creates == 2 && destroys == 1);
  app_settings.receiver_id.clear();
  mode = capture_mode::empty;
  {
    monitor receiver("Test source");
    const int previous_uploads = uploads, previous_presents = presents;
    receiver.present_pending();
    assert(!receiver.failed() && uploads == previous_uploads && presents == previous_presents + 1);
  }
  mode = capture_mode::no_timestamp;
  {
    monitor receiver("Test source");
    const int previous_uploads = uploads;
    receiver.present_pending();
    receiver.present_pending();
    assert(!receiver.failed() && uploads == previous_uploads + 2);
  }
  mode = capture_mode::video;
  native_uyvy = false;
  {
    monitor receiver("Test source");
    receiver.present_pending();
    assert(!receiver.failed() && gpu_input == video_pixels && gpu_format == SDL_PIXELFORMAT_BGRA32);
  }
  native_uyvy = true;
  {
    std::string note;
    assert(resolve_video_pipeline("auto", true, true, note) == "uyvy" && note.empty());
    assert(resolve_video_pipeline("auto", false, true, note) == "yuv420" && note.empty());
    assert(resolve_video_pipeline("auto", false, false, note) == "rgb" && note.empty());
    assert(resolve_video_pipeline("yuv420", true, true, note) == "yuv420" && note.empty());
    assert(resolve_video_pipeline("rgb", true, true, note) == "rgb" && note.empty());
    assert(resolve_video_pipeline("uyvy", false, true, note) == "yuv420" && !note.empty());
    assert(resolve_video_pipeline("yuv420", false, false, note) == "rgb" && !note.empty());
  }
  app_settings.video_pipeline = "rgb";
  {
    monitor receiver("Test source");
    receiver.present_pending();
    assert(!receiver.failed() && gpu_format == SDL_PIXELFORMAT_BGRA32 && !forced_yuv420);
    assert(video_renderer.active_pipeline == "rgb" && video_renderer.name == "mock");
  }
  assert(video_renderer.active_pipeline.empty());
  planar_yuv = true;
  app_settings.video_pipeline = "yuv420";
  {
    monitor receiver("Test source");
    receiver.present_pending();
    assert(!receiver.failed() && gpu_format == SDL_PIXELFORMAT_UYVY && forced_yuv420);
    assert(video_renderer.active_pipeline == "yuv420" && video_renderer.note.empty());
  }
  native_uyvy = false;
  app_settings.video_pipeline = "uyvy";
  {
    monitor receiver("Test source");
    assert(video_renderer.active_pipeline == "yuv420" && !video_renderer.note.empty());
  }
  native_uyvy = true;
  planar_yuv = forced_yuv420 = false;
  app_settings.video_pipeline = "auto";
  for (auto failure : {capture_mode::bad_stride, capture_mode::odd_width,
                       capture_mode::bad_format, capture_mode::missing_data}) {
    mode = failure;
    const int previous_frees = frames_freed;
    monitor receiver("Test source");
    receiver.present_pending();
    assert(receiver.failed() && frames_freed == previous_frees + 1);
  }
  mode = capture_mode::video;
  for (bool fail_upload : {true, false}) {
    monitor receiver("Test source");
    gpu_upload_fails = fail_upload;
    gpu_present_fails = !fail_upload;
    const int previous_frees = frames_freed;
    receiver.present_pending();
    assert(receiver.failed() && frames_freed == previous_frees + 1);
    gpu_upload_fails = gpu_present_fails = false;
  }
  release_receiver();
  const int previous_destroys = destroys;
  create_fails = true;
  try { monitor receiver("Test source"); assert(false); }
  catch (const std::runtime_error&) {}
  assert(destroys == previous_destroys);
  create_fails = false;
  sync_create_fails = true;
  try { monitor receiver("Test source"); assert(false); }
  catch (const std::runtime_error&) {}
  assert(destroys == previous_destroys + 1);
  sync_create_fails = false;

  mg_mgr_init(&mgr);
  mg_connection client = {};
  client.mgr = &mgr;
  command(client, "{\"prefix\":\"refresh\",\"action\":\"refresh\"}");
  assert(discovered_sources.size() == 2);
  sources[0].p_ndi_name = "Changed finder storage";
  command(client, "{\"prefix\":\"connect_source\",\"action\":\"0\"}");
  assert(p_monitors[0] && ndi_running_name[0] == "Test source");
  const int previous_creates = creates;
  command(client, "{\"prefix\":\"connect_source\",\"action\":\"0\"}");
  command(client, "{\"prefix\":\"connect_source\",\"action\":\"1\"}");
  assert(creates == previous_creates);
  command(client, "{\"prefix\":\"disconnect_source\",\"action\":\"0\"}");
  assert(!p_monitors[0] && ndi_running_name[0].empty());
  command(client, "{\"prefix\":\"disconnect_source\",\"action\":\"0\"}");
  command(client, "{\"prefix\":\"connect_source\",\"action\":\"999999999999999999999999\"}");
  command(client, "{\"prefix\":\"disconnect_source\",\"action\":\"-1\"}");
  command(client, "{\"prefix\":\"connect_source\"}");
  assert(!p_monitors[0]);
  release_receiver();
  create_fails = true;
  command(client, "{\"prefix\":\"connect_source\",\"action\":\"0\"}");
  assert(!p_monitors[0] && ndi_running_name[0].empty());
  assert(std::string(reinterpret_cast<char*>(client.send.buf), client.send.len)
             .find("\"prefix\":\"error\"") != std::string::npos);
  mg_iobuf_free(&client.send);
  mg_mgr_free(&mgr);
  std::cout << "Monitor frame synchronization and source control tests passed\n";
}