#include <SDL.h>
#include <cassert>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

#define NDI_MONITOR_FRAMEBUFFER_H
class framebuffer {
 public:
  explicit framebuffer(const char*) {}
  void render(const uint8_t*, int, int, int, double) {}
  void clear() {}
};

#define NDI_MONITOR_GPU_OUTPUT_H
class gpu_output {
 public:
  void render(const uint8_t*, int, int, int, Uint32, double) {}
  void clear() {}
};

#define main ndi_monitor_main
#include "../ndi_monitor.cpp"
#undef main

static int token;
static bool source_available = false;
static std::string created_receiver;
static NDIlib_source_t source = {"Test \"camera\"", "127.0.0.1:5960"};

extern "C" bool NDIlib_initialize() { return true; }
extern "C" void NDIlib_destroy() {}
extern "C" NDIlib_find_instance_t NDIlib_find_create_v2(const NDIlib_find_create_t*) {
  return reinterpret_cast<NDIlib_find_instance_t>(&token);
}
extern "C" void NDIlib_find_destroy(NDIlib_find_instance_t) {}
extern "C" const NDIlib_source_t* NDIlib_find_get_current_sources(
    NDIlib_find_instance_t, uint32_t* count) {
  *count = source_available ? 1 : 0;
  return source_available ? &source : nullptr;
}
extern "C" NDIlib_recv_instance_t NDIlib_recv_create_v3(const NDIlib_recv_create_v3_t* settings) {
  created_receiver = settings->p_ndi_recv_name;
  assert(std::string(settings->source_to_connect_to.p_ndi_name) == source.p_ndi_name);
  assert(std::string(settings->source_to_connect_to.p_url_address) == source.p_url_address);
  return reinterpret_cast<NDIlib_recv_instance_t>(&token);
}
extern "C" void NDIlib_recv_destroy(NDIlib_recv_instance_t) {}
extern "C" NDIlib_frame_type_e NDIlib_recv_capture_v3(
    NDIlib_recv_instance_t, NDIlib_video_frame_v2_t*, NDIlib_audio_frame_v3_t*,
    NDIlib_metadata_frame_t*, uint32_t) {
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return NDIlib_frame_type_none;
}
extern "C" void NDIlib_recv_free_video_v2(NDIlib_recv_instance_t, const NDIlib_video_frame_v2_t*) {}

static void command(mg_connection& client, const char* json) {
  mg_ws_message message = {};
  message.data.ptr = json;
  message.data.len = std::strlen(json);
  fn(&client, MG_EV_WS_MSG, &message, nullptr);
}

int main() {
  char directory[] = "/tmp/ndi-settings-integration-XXXXXX";
  assert(mkdtemp(directory));
  settings_path = std::string(directory) + "/settings.json";
  app_settings = load_settings(settings_path);
  mg_mgr_init(&mgr);
  mg_connection client = {};
  client.mgr = &mgr;

  command(client, "{\"prefix\":\"set_receiver_id\",\"action\":\"save\",\"receiver_id\":\"Studio A\"}");
  assert(load_settings(settings_path).receiver_id == "Studio A");
  source_available = true;
  command(client, "{\"prefix\":\"refresh\",\"action\":\"refresh\"}");
  command(client, "{\"prefix\":\"connect_source\",\"action\":\"0\",\"name\":\"stale\"}");
  assert(!p_monitors[0]);
  command(client, "{\"prefix\":\"connect_source\",\"action\":\"0\",\"name\":\"Test \\\"camera\\\"\"}");
  assert(p_monitors[0] && created_receiver == "Studio A");
  command(client, "{\"prefix\":\"save_streams\",\"action\":\"save\"}");
  assert(load_settings(settings_path).saved_source == source.p_ndi_name);
  command(client, "{\"prefix\":\"disconnect_source\",\"action\":\"0\"}");
  assert(!p_monitors[0] && load_settings(settings_path).saved_source == source.p_ndi_name);

  app_settings = load_settings(settings_path);
  restore_pending = true;
  source_available = false;
  restore_saved_source();
  assert(restore_pending && !p_monitors[0]);
  source_available = true;
  restore_saved_source();
  assert(!restore_pending && p_monitors[0] && created_receiver == "Studio A");
  command(client, "{\"prefix\":\"clear_saved_source\",\"action\":\"clear\"}");
  assert(load_settings(settings_path).saved_source.empty() && p_monitors[0]);
  command(client, "{\"prefix\":\"set_receiver_id\",\"action\":\"save\",\"receiver_id\":\"\"}");
  assert(load_settings(settings_path).receiver_id == "Studio A");
  command(client, "{\"prefix\":\"disconnect_source\",\"action\":\"0\"}");

  mg_iobuf_free(&client.send);
  mg_mgr_free(&mgr);
  assert(unlink(settings_path.c_str()) == 0);
  assert(rmdir(directory) == 0);
  std::cout << "Settings and source restoration integration tests passed\n";
}
