#include <SDL.h>
#include <cassert>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <atomic>
#include <fstream>
#include <iterator>
#include <netinet/in.h>
#include <sys/socket.h>
#include <signal.h>

#define NDI_MONITOR_GPU_OUTPUT_H
static int idle_renders = 0;
static int idle_gpu_instances = 0, idle_gpu_creates = 0, idle_gpu_discards = 0;
static bool idle_saw_yuv = false;
static bool idle_planar_supported = true;
class gpu_output {
 public:
  gpu_output() { ++idle_gpu_instances; ++idle_gpu_creates; }
  ~gpu_output() { --idle_gpu_instances; }
  bool supports_yuv420() const { return idle_planar_supported; }
  bool supports_uyvy() const { return true; }
  bool accepts_uyvy() const { return true; }
  const std::string& renderer_name() const { static const std::string name = "mock"; return name; }
  void set_uyvy_to_yuv420(bool) {}
  void upload(const uint8_t*, int, int, int, Uint32) {}
  void present(double) {}
  void render(const uint8_t* pixels, int width, int height, int stride, Uint32 format, double,
              SDL_YUV_CONVERSION_MODE = SDL_YUV_CONVERSION_AUTOMATIC,
              const uint8_t* = nullptr, int = 0, const uint8_t* = nullptr, int = 0) {
    if (width == 1 && height == 1) {
      assert(stride == 4 && format == SDL_PIXELFORMAT_BGRA32);
      assert(pixels[0] == 0 && pixels[1] == 0 && pixels[2] == 0 && pixels[3] == 255);
    }
    if (format == SDL_PIXELFORMAT_IYUV) idle_saw_yuv = true;
    ++idle_renders;
  }
  void clear() {}
  void discard_frame() { ++idle_gpu_discards; }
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
extern "C" const char* NDIlib_version() { return "NDI SDK TEST 6.0"; }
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
  assert(!settings->source_to_connect_to.p_ndi_name);
  return reinterpret_cast<NDIlib_recv_instance_t>(&token);
}
extern "C" void NDIlib_recv_connect(NDIlib_recv_instance_t, const NDIlib_source_t* selected) {
  if (!selected) return;
  assert(std::string(selected->p_ndi_name) == source.p_ndi_name);
  assert(std::string(selected->p_url_address) == source.p_url_address);
}
extern "C" void NDIlib_recv_destroy(NDIlib_recv_instance_t) {}
extern "C" NDIlib_framesync_instance_t NDIlib_framesync_create(NDIlib_recv_instance_t) {
  return reinterpret_cast<NDIlib_framesync_instance_t>(&token);
}
extern "C" void NDIlib_framesync_destroy(NDIlib_framesync_instance_t) {}
extern "C" void NDIlib_framesync_capture_video(
    NDIlib_framesync_instance_t, NDIlib_video_frame_v2_t* frame, NDIlib_frame_format_type_e) {
  std::memset(frame, 0, sizeof(*frame));
}
extern "C" void NDIlib_framesync_free_video(NDIlib_framesync_instance_t, NDIlib_video_frame_v2_t*) {}
extern "C" void NDIlib_recv_get_performance(
    NDIlib_recv_instance_t, NDIlib_recv_performance_t* total, NDIlib_recv_performance_t* dropped) {
  total->video_frames = dropped->video_frames = 0;
}

static void command(mg_connection& client, const char* json) {
  mg_ws_message message = {};
  message.data.ptr = json;
  message.data.len = std::strlen(json);
  fn(&client, MG_EV_WS_MSG, &message, nullptr);
}

static std::string upload(unsigned short port, const std::string& mode,
                          const std::vector<char>& data, size_t declared_size = 0,
                          bool incomplete = false) {
  std::atomic<bool> done{false};
  std::string response;
  std::thread client([&] {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    const std::string header = "POST /idle-upload?mode=" + mode +
        " HTTP/1.1\r\nHost: localhost\r\nContent-Length: " +
        std::to_string(declared_size ? declared_size : data.size()) + "\r\n\r\n";
    assert(send(fd, header.data(), header.size(), 0) == static_cast<ssize_t>(header.size()));
    size_t written = 0;
    while (written < data.size()) {
      ssize_t n = send(fd, data.data() + written, data.size() - written, 0);
      if (n <= 0) break;
      written += static_cast<size_t>(n);
    }
    if (incomplete) shutdown(fd, SHUT_WR);
    char buffer[1024];
    ssize_t n;
    while ((n = recv(fd, buffer, sizeof(buffer), 0)) > 0) response.append(buffer, static_cast<size_t>(n));
    close(fd);
    done = true;
  });
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (!done && std::chrono::steady_clock::now() < deadline) mg_mgr_poll(&mgr, 10);
  assert(done);
  client.join();
  return response;
}

int main(int argc, char** argv) {
  assert(argc == 3);
  signal(SIGPIPE, SIG_IGN);
  char directory[] = "/tmp/ndi-settings-integration-XXXXXX";
  assert(mkdtemp(directory));
  settings_path = std::string(directory) + "/settings.json";
  app_settings = load_settings(settings_path);
  mg_mgr_init(&mgr);
  mg_connection client = {};
  client.mgr = &mgr;

  command(client, "{\"prefix\":\"set_receiver_id\",\"action\":\"save\",\"receiver_id\":\"Studio A\"}");
  assert(load_settings(settings_path).receiver_id == "Studio A");
  idle_display.reset(new idle_output());
  assert(idle_gpu_instances == 1 && idle_renders == 1);
  source_available = true;
  command(client, "{\"prefix\":\"refresh\",\"action\":\"refresh\"}");
  command(client, "{\"prefix\":\"connect_source\",\"action\":\"0\",\"name\":\"stale\"}");
  assert(!p_monitors[0]);
  command(client, "{\"prefix\":\"connect_source\",\"action\":\"0\",\"name\":\"Test \\\"camera\\\"\"}");
  assert(p_monitors[0] && created_receiver == "Studio A" && !idle_display && idle_gpu_instances == 1);
  command(client, "{\"prefix\":\"save_streams\",\"action\":\"save\"}");
  assert(load_settings(settings_path).saved_source == source.p_ndi_name);
  app_settings = {};
  restore_pending = false;
  initialize_settings();
  assert(app_settings.receiver_id == "Studio A" && app_settings.saved_source == source.p_ndi_name && restore_pending);
  command(client, "{\"prefix\":\"disconnect_source\",\"action\":\"0\"}");
  assert(!p_monitors[0] && load_settings(settings_path).saved_source == source.p_ndi_name);
  idle_display.reset(new idle_output());
  assert(idle_gpu_instances == 1 && idle_renders == 2);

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
  const auto sent = [&client] {
    return std::string(reinterpret_cast<char*>(client.send.buf), client.send.len);
  };
  mg_iobuf_free(&client.send);
  command(client, "{\"prefix\":\"set_video_pipeline\",\"action\":\"save\",\"video_pipeline\":\"rgb\"}");
  assert(load_settings(settings_path).video_pipeline == "rgb" && app_settings.video_pipeline == "rgb");
  assert(p_monitors[0] && ndi_running_name[0] == source.p_ndi_name &&
         ndi_running_url[0] == source.p_url_address);
  assert(sent().find("\"video_pipeline\":\"rgb\"") != std::string::npos);
  mg_iobuf_free(&client.send);
  command(client, "{\"prefix\":\"set_video_pipeline\",\"action\":\"save\",\"video_pipeline\":\"bogus\"}");
  assert(load_settings(settings_path).video_pipeline == "rgb");
  assert(sent().find("\"prefix\":\"error\"") != std::string::npos);
  mg_iobuf_free(&client.send);
  sample_cpu_usage();
  command(client, "{\"prefix\":\"get_status\",\"action\":\"get\"}");
  assert(sent().find("\"prefix\":\"status\"") != std::string::npos);
  assert(sent().find("\"ndi_version\":\"NDI SDK TEST 6.0\"") != std::string::npos);
  assert(sent().find("\"renderer\":\"mock\"") != std::string::npos);
  assert(sent().find("\"memory_kib\":") != std::string::npos);
  assert(sent().find("\"active_pipeline\":\"rgb\"") != std::string::npos);
  mg_iobuf_free(&client.send);
  command(client, "{\"prefix\":\"restart\",\"action\":\"restart\"}");
  assert(restart_requested);
  restart_requested = false;
  command(client, "{\"prefix\":\"set_receiver_id\",\"action\":\"save\",\"receiver_id\":\"\"}");
  assert(load_settings(settings_path).receiver_id == "Studio A");
  command(client, "{\"prefix\":\"disconnect_source\",\"action\":\"0\"}");

  mg_connection* listener = mg_http_listen(&mgr, "http://127.0.0.1:0", fn, nullptr);
  assert(listener);
  sockaddr_in address = {};
  socklen_t address_size = sizeof(address);
  assert(getsockname(static_cast<int>(reinterpret_cast<intptr_t>(listener->fd)),
                     reinterpret_cast<sockaddr*>(&address), &address_size) == 0);
  const unsigned short port = ntohs(address.sin_port);
  std::ifstream image_file(argv[1], std::ios::binary);
  std::vector<char> image((std::istreambuf_iterator<char>(image_file)), std::istreambuf_iterator<char>());
  assert(!image.empty());
  image.resize(4 * 1024 * 1024, 0);
  assert(upload(port, "image", image).find("200 OK") != std::string::npos);
  monitor_settings uploaded = load_settings(settings_path);
  assert(uploaded.idle_mode == "image" && !uploaded.idle_file.empty());
  idle_display.reset(new idle_output());
  assert(idle_renders >= 4);

  std::ifstream video_file(argv[2], std::ios::binary);
  std::vector<char> video((std::istreambuf_iterator<char>(video_file)), std::istreambuf_iterator<char>());
  assert(!video.empty());
  assert(upload(port, "video", video).find("200 OK") != std::string::npos);
  monitor_settings uploaded_video = load_settings(settings_path);
  assert(uploaded_video.idle_mode == "video" && uploaded_video.idle_file != uploaded.idle_file);
  app_settings = {};
  initialize_settings();
  assert(app_settings.idle_mode == "video" && app_settings.idle_file == uploaded_video.idle_file);
  idle_display.reset(new idle_output());
  assert(idle_gpu_instances == 1 && idle_saw_yuv);
  command(client, "{\"prefix\":\"connect_source\",\"action\":\"0\",\"name\":\"Test \\\"camera\\\"\"}");
  assert(p_monitors[0] && !idle_display && idle_gpu_instances == 1);
  command(client, "{\"prefix\":\"disconnect_source\",\"action\":\"0\"}");
  assert(!p_monitors[0] && idle_gpu_instances == 1);
  // Every stream/idle switch reuses the one display instead of reinitializing SDL.
  assert(idle_gpu_creates == 1 && idle_gpu_discards > 5);
  idle_planar_supported = false;
  idle_saw_yuv = false;
  idle_display.reset(new idle_output());
  assert(idle_gpu_instances == 1 && !idle_saw_yuv);
  idle_display.reset();
  idle_planar_supported = true;
  assert(access(installation_path(uploaded.idle_file).c_str(), F_OK) != 0);
  assert(upload(port, "image", video).find("400 Bad Request") != std::string::npos);
  assert(load_settings(settings_path).idle_file == uploaded_video.idle_file);
  assert(upload(port, "video", std::vector<char>{'x'}, 500, true).empty());
  assert(idle_uploads.empty() && load_settings(settings_path).idle_file == uploaded_video.idle_file);
  assert(upload(port, "image", std::vector<char>{'x'}, max_idle_upload + 1).find("400 Bad Request") != std::string::npos);
  command(client, "{\"prefix\":\"set_idle_black\",\"action\":\"save\"}");
  assert(load_settings(settings_path).idle_mode == "black");
  assert(access(installation_path(uploaded_video.idle_file).c_str(), F_OK) != 0);
  idle_display.reset(new idle_output());
  assert(idle_gpu_instances == 1);
  idle_display.reset();

  mg_iobuf_free(&client.send);
  mg_mgr_free(&mgr);
  assert(unlink(settings_path.c_str()) == 0);
  assert(rmdir(directory) == 0);
  std::cout << "Settings and source restoration integration tests passed\n";
}
