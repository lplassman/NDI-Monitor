/*
 * NDI Source Monitor
 * 
 * This program can be used and distrubuted without resrictions
 */

#include <cassert>
#include <cstdio>
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <iostream>
#include <math.h>
#include <signal.h>
#include <ctime>
#include <atomic>
#include <unistd.h>
#include <fstream> //for reading and writing preset file
#include <mongoose.h>
#include "mjson.h"
#include <thread>
#include <vector>
#include <mutex>
#include <climits>
#include "framebuffer.h"
#include "gpu_output.h"

#include <getopt.h> 
#include <condition_variable>
#include <chrono>
#include <map>
#include "settings.h"
#include "idle_media.h"

#include <Processing.NDI.Lib.h>

NDIlib_find_create_t NDI_find_create_desc; /* Default settings for NDI find */
NDIlib_find_instance_t pNDI_find;
const NDIlib_source_t* p_sources = NULL;
struct mg_mgr mgr;   

//Function Definitions
std::string convertToString(char* a);

static std::string framebuffer_path = "/dev/fb0";
static bool framebuffer_selected = false;
static volatile sig_atomic_t stopping = 0;
struct discovered_source {
  std::string name;
  std::string url;
};
static std::vector<discovered_source> discovered_sources;
static std::string settings_path = "/opt/ndi_monitor/settings.json";
static monitor_settings app_settings;
static bool restore_pending = false;
static bool restore_on_failure = false;


struct monitor {
 monitor(const char* source, const char* url = nullptr); //constructor
 ~monitor(void); //destructor 
 bool failed() const { return m_failed; }
 void present_pending();
 private:	
 void receive();
 std::unique_ptr<framebuffer> m_framebuffer;
 std::unique_ptr<gpu_output> m_gpu_output;
 std::mutex m_frame_mutex;
 std::vector<uint8_t> m_pending_pixels;
 int m_pending_width = 0;
 int m_pending_height = 0;
 int m_pending_stride = 0;
 Uint32 m_pending_format = SDL_PIXELFORMAT_UNKNOWN;
 double m_pending_aspect = 0;
	NDIlib_recv_instance_t m_pNDI_recv; // Create the receiver
	std::atomic<bool> m_exit;	// Are we ready to exit
  std::atomic<bool> m_failed{false};
  std::thread m_thread;
};




//Constructor
monitor::monitor(const char* source, const char* url)
    : m_pNDI_recv(NULL), m_exit(false) {
  if (framebuffer_selected)
    m_framebuffer.reset(new framebuffer(framebuffer_path.c_str()));
  else
    m_gpu_output.reset(new gpu_output());
  printf("Starting Monitor for %s\n", source);
  NDIlib_recv_create_v3_t settings = {};
  settings.source_to_connect_to.p_ndi_name = source;
  settings.source_to_connect_to.p_url_address = url;
  settings.color_format = m_gpu_output ? NDIlib_recv_color_format_UYVY_BGRA
                                       : NDIlib_recv_color_format_BGRX_BGRA;
  settings.bandwidth = NDIlib_recv_bandwidth_highest;
  settings.allow_video_fields = false;
  settings.p_ndi_recv_name = app_settings.receiver_id.empty() ? nullptr : app_settings.receiver_id.c_str();
  m_pNDI_recv = NDIlib_recv_create_v3(&settings);
  if (!m_pNDI_recv) throw std::runtime_error("Cannot create NDI receiver");
  try {
    m_thread = std::thread(&monitor::receive, this);
  } catch (...) {
    NDIlib_recv_destroy(m_pNDI_recv);
    throw;
  }
}

void monitor::receive() {
  while (!m_exit) {
    NDIlib_video_frame_v2_t video = {};
    const auto type = NDIlib_recv_capture_v3(m_pNDI_recv, &video, nullptr, nullptr, 100);
    if (type == NDIlib_frame_type_video) {
      try {
        if (m_gpu_output) {
          const bool uyvy = video.FourCC == NDIlib_FourCC_video_type_UYVY;
          if (!uyvy && video.FourCC != NDIlib_FourCC_video_type_BGRA &&
              video.FourCC != NDIlib_FourCC_video_type_BGRX)
            throw std::runtime_error("NDI receiver returned an unsupported pixel format");
          const int bytes_per_pixel = uyvy ? 2 : 4;
          if (!video.p_data || video.xres <= 0 || video.yres <= 0 ||
              (uyvy && video.xres % 2 != 0) ||
              video.xres > INT_MAX / bytes_per_pixel ||
              int64_t(video.line_stride_in_bytes) < int64_t(video.xres) * bytes_per_pixel) {
            throw std::runtime_error("Invalid NDI video frame");
          }
          const size_t row_bytes = size_t(video.xres) * bytes_per_pixel;
          if (size_t(video.yres) > SIZE_MAX / row_bytes ||
              uint64_t(video.yres - 1) * uint64_t(video.line_stride_in_bytes) +
                  row_bytes > SIZE_MAX)
            throw std::runtime_error("NDI video frame is too large");
          std::vector<uint8_t> frame(row_bytes * size_t(video.yres));
          for (int y = 0; y < video.yres; ++y) {
            std::memcpy(frame.data() + size_t(y) * row_bytes,
                        video.p_data + size_t(y) * video.line_stride_in_bytes,
                        row_bytes);
          }
          std::lock_guard<std::mutex> lock(m_frame_mutex);
          m_pending_pixels.swap(frame);
          m_pending_width = video.xres;
          m_pending_height = video.yres;
          m_pending_stride = static_cast<int>(row_bytes);
          m_pending_format = uyvy ? SDL_PIXELFORMAT_UYVY : SDL_PIXELFORMAT_BGRA32;
          m_pending_aspect = video.picture_aspect_ratio;
        } else
        {
          if (video.FourCC != NDIlib_FourCC_video_type_BGRX &&
              video.FourCC != NDIlib_FourCC_video_type_BGRA)
            throw std::runtime_error("NDI receiver returned an unsupported pixel format");
          m_framebuffer->render(video.p_data, video.xres, video.yres,
                                video.line_stride_in_bytes, video.picture_aspect_ratio);
        }
      } catch (const std::exception& error) {
        fprintf(stderr, "Monitor: %s\n", error.what());
        m_failed = true;
      }
      NDIlib_recv_free_video_v2(m_pNDI_recv, &video);
      if (m_failed) break;
    } else if (type == NDIlib_frame_type_error) {
      fprintf(stderr, "NDI receiver capture failed\n");
      m_failed = true;
      break;
    }
  }
}

void monitor::present_pending() {
  if (!m_gpu_output) return;
  std::vector<uint8_t> pixels;
  int width;
  int height;
  int stride;
  Uint32 format;
  double aspect;
  {
    std::lock_guard<std::mutex> lock(m_frame_mutex);
    if (m_pending_pixels.empty()) return;
    pixels.swap(m_pending_pixels);
    width = m_pending_width;
    height = m_pending_height;
    stride = m_pending_stride;
    format = m_pending_format;
    aspect = m_pending_aspect;
  }
  try {
    m_gpu_output->render(pixels.data(), width, height, stride, format, aspect);
  } catch (const std::exception& error) {
    fprintf(stderr, "Monitor: %s\n", error.what());
    m_failed = true;
  }
}

// Destructor
monitor::~monitor(void){	// Wait for the thread to exit
	m_exit = true;
  if (m_thread.joinable()) m_thread.join();
  NDIlib_recv_destroy(m_pNDI_recv);
  if (m_framebuffer) m_framebuffer->clear();
  if (m_gpu_output) m_gpu_output->clear();
}


static const int no_monitors = 1; //max number of monitor instances
monitor* p_monitors[no_monitors] = { 0 };
std::string ndi_running_name[no_monitors] = { "" };

static std::string idle_error;

static std::string installation_path(const std::string& filename) {
  const size_t slash = settings_path.find_last_of('/');
  return (slash == std::string::npos ? std::string(".") : settings_path.substr(0, slash)) + "/" + filename;
}

class idle_output {
 public:
  idle_output() {
    if (framebuffer_selected) framebuffer_.reset(new framebuffer(framebuffer_path.c_str()));
    else gpu_.reset(new gpu_output());
    black();
    idle_error.clear();
    if (app_settings.idle_mode != "black") {
      try {
        const bool planar = gpu_ && gpu_->supports_yuv420();
        if (app_settings.idle_mode == "video" && gpu_ && !planar)
          fprintf(stderr, "GPU renderer does not advertise planar YUV; idle video uses CPU color conversion\n");
        media_.reset(new idle_media_player(installation_path(app_settings.idle_file), app_settings.idle_mode, planar));
        present();
      } catch (const std::exception& error) {
        idle_error = error.what();
        fprintf(stderr, "Idle output: %s\n", idle_error.c_str());
      }
    }
  }
  void present() {
    if (!media_) return;
    const std::string error = media_->take_error();
    if (!error.empty()) {
      idle_error = error;
      fprintf(stderr, "Idle output: %s\n", error.c_str());
      media_.reset();
      black();
      return;
    }
    idle_frame frame;
    if (media_->take_frame(frame)) {
      if (frame.format == idle_pixel_format::yuv420p) {
        SDL_YUV_CONVERSION_MODE mode = SDL_YUV_CONVERSION_BT601;
        if (frame.colorspace == idle_yuv_colorspace::bt709) mode = SDL_YUV_CONVERSION_BT709;
        else if (frame.colorspace == idle_yuv_colorspace::full_range) mode = SDL_YUV_CONVERSION_JPEG;
        gpu_->render(frame.pixels.data(), frame.width, frame.height, frame.stride,
                     SDL_PIXELFORMAT_IYUV, frame.aspect, mode);
      } else {
        render(frame.pixels.data(), frame.width, frame.height, frame.stride, frame.aspect);
      }
    }
  }
 private:
  void black() {
    const uint8_t pixel[] = {0, 0, 0, 255};
    render(pixel, 1, 1, 4, 1);
  }
  void render(const uint8_t* pixels, int width, int height, int stride, double aspect) {
    if (gpu_) gpu_->render(pixels, width, height, stride, SDL_PIXELFORMAT_BGRA32, aspect);
    else framebuffer_->render(pixels, width, height, stride, aspect);
  }
  std::unique_ptr<framebuffer> framebuffer_;
  std::unique_ptr<gpu_output> gpu_;
  std::unique_ptr<idle_media_player> media_;
};

static std::unique_ptr<idle_output> idle_display;

static void report_error(struct mg_connection* c, const char* message) {
  fprintf(stderr, "%s\n", message);
  char* json = mjson_aprintf("{\"prefix\":\"error\",\"message\":%Q}", message);
  if (json) {
    mg_ws_send(c, json, strlen(json), WEBSOCKET_OP_TEXT);
    free(json);
  }
}

static void send_settings(struct mg_connection* c) {
  char* json = mjson_aprintf(
      "{\"prefix\":\"settings\",\"action\":\"display\",\"receiver_id\":%Q,\"saved_source\":%Q,\"idle_mode\":%Q,\"idle_error\":%Q}",
      app_settings.receiver_id.c_str(), app_settings.saved_source.c_str(),
      app_settings.idle_mode.c_str(), idle_error.c_str());
  if (!json) {
    report_error(c, "Cannot encode settings");
    return;
  }
  mg_ws_send(c, json, strlen(json), WEBSOCKET_OP_TEXT);
  free(json);
}

static void broadcast_settings() {
  for (struct mg_connection* client = mgr.conns; client; client = client->next)
    if (client->label[0] == 'W') send_settings(client);
}

static std::string json_string(const std::string& value) {
  char* encoded = mjson_aprintf("%Q", value.c_str());
  if (!encoded) throw std::runtime_error("Cannot encode source list");
  std::string result(encoded);
  free(encoded);
  return result;
}

static void restore_saved_source() {
  if (!restore_pending || app_settings.saved_source.empty()) return;
  uint32_t count = 0;
  const NDIlib_source_t* sources = NDIlib_find_get_current_sources(pNDI_find, &count);
  for (uint32_t i = 0; i < count; ++i) {
    if (sources[i].p_ndi_name && app_settings.saved_source == sources[i].p_ndi_name) {
      try {
        idle_display.reset();
        std::unique_ptr<monitor> instance(new monitor(sources[i].p_ndi_name, sources[i].p_url_address));
        ndi_running_name[0] = app_settings.saved_source;
        p_monitors[0] = instance.release();
        restore_pending = false;
        restore_on_failure = true;
      } catch (const std::exception& error) {
        fprintf(stderr, "Cannot restore saved source: %s\n", error.what());
      }
      return;
    }
  }
}

static bool parse_id(const std::string& text, size_t limit, size_t& id) {
  if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
    return false;
  errno = 0;
  char* end = nullptr;
  const unsigned long value = strtoul(text.c_str(), &end, 10);
  if (errno || *end || value >= limit) return false;
  id = value;
  return true;
}

struct idle_upload {
  FILE* file = nullptr;
  std::string path;
  std::string mode;
  size_t expected = 0;
  size_t received = 0;
  ~idle_upload() {
    if (file) fclose(file);
    if (!path.empty()) unlink(path.c_str());
  }
};

static std::map<mg_connection*, std::unique_ptr<idle_upload>> idle_uploads;
static const size_t max_idle_upload = 256 * 1024 * 1024;

static void upload_reply(mg_connection* c, int status, const std::string& message) {
  mg_http_reply(c, status, "Content-Type: text/plain; charset=utf-8\r\n", "%s", message.c_str());
  c->is_draining = 1;
}

static void process_idle_upload(mg_connection* c, mg_http_message* hm, bool partial) {
  if (c->is_draining) return;
  try {
    auto& upload = idle_uploads[c];
    if (!upload) {
      if (idle_uploads.size() > 2) throw std::runtime_error("Too many uploads in progress");
      if (std::string(hm->method.ptr, hm->method.len) != "POST" ||
          mg_http_get_header(hm, "Transfer-Encoding"))
        throw std::runtime_error("Upload requires a POST with a content length");
      mg_str* length = mg_http_get_header(hm, "Content-Length");
      if (!length) throw std::runtime_error("Upload requires a content length");
      const std::string size_text(length->ptr, length->len);
      if (size_text.empty() || size_text.find_first_not_of("0123456789") != std::string::npos)
        throw std::runtime_error("Invalid upload size");
      errno = 0;
      unsigned long long size = strtoull(size_text.c_str(), nullptr, 10);
      if (errno || size == 0 || size > max_idle_upload)
        throw std::runtime_error("Upload must be between 1 byte and 256 MiB");
      char mode[16] = {};
      if (mg_http_get_var(&hm->query, "mode", mode, sizeof(mode)) <= 0 ||
          (strcmp(mode, "image") != 0 && strcmp(mode, "video") != 0))
        throw std::runtime_error("Choose image or video");
      std::unique_ptr<idle_upload> created(new idle_upload());
      created->expected = static_cast<size_t>(size);
      created->mode = mode;
      std::string pattern = installation_path("idle-media-XXXXXX");
      std::vector<char> name(pattern.begin(), pattern.end());
      name.push_back('\0');
      int fd = mkstemp(name.data());
      if (fd < 0) throw std::runtime_error(std::string("Cannot create upload: ") + strerror(errno));
      created->path = name.data();
      created->file = fdopen(fd, "wb");
      if (!created->file) {
        int error = errno;
        close(fd);
        throw std::runtime_error(std::string("Cannot open upload: ") + strerror(error));
      }
      upload = std::move(created);
    }
    const mg_str data = partial ? hm->chunk : hm->body;
    if (data.len > upload->expected - upload->received)
      throw std::runtime_error("Upload exceeds declared size");
    if (data.len && fwrite(data.ptr, 1, data.len, upload->file) != data.len)
      throw std::runtime_error("Cannot write uploaded media");
    upload->received += data.len;
    if (partial && data.len) mg_http_delete_chunk(c, hm);
    if (upload->received != upload->expected) return;
    if (fflush(upload->file) != 0 || fsync(fileno(upload->file)) != 0)
      throw std::runtime_error("Cannot flush uploaded media");
    int close_result = fclose(upload->file);
    upload->file = nullptr;
    if (close_result != 0) throw std::runtime_error("Cannot close uploaded media");
    idle_decoder decoder(upload->path, upload->mode, !framebuffer_selected);
    idle_frame frame;
    if (!decoder.next(frame)) throw std::runtime_error("Uploaded media contains no decodable frame");
    if (upload->mode == "video") decoder.rewind();
    monitor_settings updated = app_settings;
    updated.idle_mode = upload->mode;
    updated.idle_file = upload->path.substr(upload->path.find_last_of('/') + 1);
    write_settings(settings_path, updated);
    std::string previous = app_settings.idle_file;
    app_settings = updated;
    upload->path.clear();
    idle_uploads.erase(c);
    idle_error.clear();
    idle_display.reset();
    if (!previous.empty() && unlink(installation_path(previous).c_str()) != 0 && errno != ENOENT)
      fprintf(stderr, "Cannot remove old idle media: %s\n", strerror(errno));
    broadcast_settings();
    upload_reply(c, 200, "Idle media saved");
  } catch (const std::exception& error) {
    fprintf(stderr, "Idle upload: %s\n", error.what());
    idle_uploads.erase(c);
    upload_reply(c, 400, error.what());
  }
}

static void fn(struct mg_connection *c, int ev, void *ev_data, void *fn_data){
  if (ev == MG_EV_CLOSE) {
    idle_uploads.erase(c);
    mg_http_message pending = {};
    if (!c->is_websocket && c->recv.len &&
        mg_http_parse(reinterpret_cast<const char*>(c->recv.buf), c->recv.len, &pending) > 0 &&
        mg_http_match_uri(&pending, "/idle-upload"))
      mg_iobuf_del(&c->recv, 0, c->recv.len);
  }
  if (ev == MG_EV_HTTP_CHUNK) {
    auto* hm = static_cast<mg_http_message*>(ev_data);
    if (mg_http_match_uri(hm, "/idle-upload")) process_idle_upload(c, hm, true);
  }
  if(ev == MG_EV_WS_OPEN){
    c->label[0] = 'W';  // Mark this connection as an established WS client
  }
  if (ev == MG_EV_HTTP_MSG){
  struct mg_http_message *hm = (struct mg_http_message *) ev_data;
   if(mg_http_match_uri(hm, "/idle-upload")){
      process_idle_upload(c, hm, false);
   }else if(mg_http_match_uri(hm, "/ws")){ //upgrade to WebSocket
      mg_ws_upgrade(c, hm, NULL);
   }else if(mg_http_match_uri(hm, "/rest")) { //handle REST events
      mg_http_reply(c, 200, "", "{\"result\": %d}\n", 123);
   }else{ // Serve static files
      struct mg_http_serve_opts opts = {.root_dir = "/opt/ndi_monitor/assets/"};
      mg_http_serve_dir(c, (mg_http_message*)ev_data, &opts);
   }
  }else if (ev == MG_EV_WS_MSG){
    // Got websocket frame. Received data is wm->data. Echo it back!
    struct mg_ws_message *wm = (struct mg_ws_message *) ev_data;
    //std::cout << "WebSocket: " << wm->data.ptr << std::endl;
    char prefix_buf[100] = {};
    char action_buf[100] = {};
    if (mjson_get_string(wm->data.ptr, wm->data.len, "$.prefix", prefix_buf, sizeof(prefix_buf)) < 0 ||
        mjson_get_string(wm->data.ptr, wm->data.len, "$.action", action_buf, sizeof(action_buf)) < 0) {
      report_error(c, "Invalid source command");
      return;
    }
    std::string prefix_string = convertToString(prefix_buf);
    std::string action_string = convertToString(action_buf);
    if (prefix_string == "get_settings" && action_string == "get") {
      send_settings(c);
    }
    if (prefix_string == "set_receiver_id" && action_string == "save") {
      try {
        std::string message(wm->data.ptr, wm->data.len);
        monitor_settings updated = app_settings;
        updated.receiver_id = setting_string(message, "$.receiver_id");
        write_settings(settings_path, updated);
        app_settings = updated;
        send_settings(c);
        broadcast_settings();
      } catch (const std::exception& error) {
        report_error(c, error.what());
      }
    }
    if (prefix_string == "clear_saved_source" && action_string == "clear") {
      try {
        monitor_settings updated = app_settings;
        updated.saved_source.clear();
        write_settings(settings_path, updated);
        app_settings = updated;
        restore_pending = false;
        restore_on_failure = false;
        send_settings(c);
        broadcast_settings();
      } catch (const std::exception& error) {
        report_error(c, error.what());
      }
    }
    if (prefix_string == "set_idle_black" && action_string == "save") {
      try {
        monitor_settings updated = app_settings;
        updated.idle_mode = "black";
        updated.idle_file.clear();
        write_settings(settings_path, updated);
        std::string previous = app_settings.idle_file;
        app_settings = updated;
        idle_error.clear();
        idle_display.reset();
        if (!previous.empty() && unlink(installation_path(previous).c_str()) != 0 && errno != ENOENT)
          fprintf(stderr, "Cannot remove old idle media: %s\n", strerror(errno));
        send_settings(c);
        broadcast_settings();
      } catch (const std::exception& error) {
        report_error(c, error.what());
      }
    }
    if(prefix_string == "refresh"){
     if(action_string == "refresh"){

      uint32_t no_sources = 0; 
      p_sources = NDIlib_find_get_current_sources(pNDI_find, &no_sources);
      discovered_sources.clear();
      for (uint32_t i = 0; i < no_sources; ++i)
        discovered_sources.push_back({p_sources[i].p_ndi_name,
                                      p_sources[i].p_url_address ? p_sources[i].p_url_address : ""});
      std::string discover_json;
      std::string source_json = "";
      discover_json = "{\"prefix\":\"discover_source\",\"action\":\"display\",\"source_list\":{";
      for(uint32_t i = 0; i < no_sources; i++){
       std::string ndi_string = discovered_sources[i].name;
       std::string url_string = discovered_sources[i].url;
       std::string source_id = std::to_string(i); 
       int conflict = 0;
       for(uint32_t i = 0; i < no_monitors; i++){ //check for conflicts
        if((ndi_running_name[i] == ndi_string)&&(conflict == 0)){
         conflict = 1; //found conflict with a name that is already stored - already running this receiver
        }  
       }
       if(conflict == 0){ //since this is not running on a receiver - display
        //std::cout << "Source IP: " << p_sources[i].p_url_address << std::endl;
        if(source_json == ""){
         source_json += "\""+source_id + "\":{\"name\":"+json_string(ndi_string)+",\"url\":"+json_string(url_string)+"}";
        }else{
         source_json += ",\""+source_id + "\":{\"name\":"+json_string(ndi_string)+",\"url\":"+json_string(url_string)+"}";
        }
       }
      }
      discover_json += source_json;
      discover_json += "}";
      discover_json += "}";
      const char* pub_json1 = discover_json.c_str();
      for (struct mg_connection *c2 = mgr.conns; c2 != NULL; c2 = c2->next) { //traverse over all client connections
       if (c2->label[0] == 'W'){ //make sure it is a websocket connection
        mg_ws_send(c2, pub_json1, strlen(pub_json1), WEBSOCKET_OP_TEXT);
       }
      }

      std::string connected_json;
      source_json = "";
      connected_json = "{\"prefix\":\"playing_source\",\"action\":\"display\",\"source_list\":{";
      for(uint32_t i = 0; i < no_monitors; i++){
       if(ndi_running_name[i] != ""){ //make sure receiver is not empty
        std::string source_id = std::to_string(i); 
        if(source_json == ""){
         source_json += "\""+source_id + "\":{\"name\":"+json_string(ndi_running_name[i])+"}";
        }else{
         source_json += ",\""+source_id + "\":{\"name\":"+json_string(ndi_running_name[i])+"}";
        }
       }
      }
      connected_json += source_json;
      connected_json += "}";
      connected_json += "}";
      const char* pub_json2 = connected_json.c_str();
      for (struct mg_connection *c2 = mgr.conns; c2 != NULL; c2 = c2->next) { //traverse over all client connections
       if (c2->label[0] == 'W'){ //make sure it is a websocket connection
        mg_ws_send(c2, pub_json2, strlen(pub_json2), WEBSOCKET_OP_TEXT);
       }
      }
     } 
    }

    if(prefix_string == "connect_source"){
     size_t source_id;
     if (!parse_id(action_string, discovered_sources.size(), source_id)) {
       report_error(c, "Invalid or stale NDI source ID; refresh sources");
       return;
     }
     const char* name_token = nullptr;
     int name_length = 0;
     if (mjson_find(wm->data.ptr, wm->data.len, "$.name", &name_token, &name_length)) {
       try {
         if (setting_string(std::string(wm->data.ptr, wm->data.len), "$.name") !=
             discovered_sources[source_id].name) {
           report_error(c, "Source list changed; refresh sources and try again");
           return;
         }
       } catch (const std::exception& error) {
         report_error(c, error.what());
         return;
       }
     }
     int stored = 0;
     int monitor_id = 0;
     int conflict = 0;
     std::string ndi_string = discovered_sources[source_id].name;
     for(uint32_t i = 0; i < no_monitors; i++){ //check for conflicts
      if((ndi_running_name[i] == ndi_string)&&(conflict == 0)){
       conflict = 1; //found conflict with a name that is already stored - already running this monitor
      }  
     }
     if(conflict == 0){
      for(uint32_t i = 0; i < no_monitors; i++){
       if(stored == 0){
        if(ndi_running_name[i] == ""){ //empty string array
         std::cout << "ID: " << i << std::endl;
         stored = 1;
         monitor_id = i;
        } 
       }
      }
      if (!stored) {
        report_error(c, "Stop the current monitor before connecting another source");
        return;
      }
      try {
        const auto& source = discovered_sources[source_id];
        idle_display.reset();
        std::unique_ptr<monitor> instance(new monitor(
            source.name.c_str(), source.url.empty() ? nullptr : source.url.c_str()));
        ndi_running_name[monitor_id] = ndi_string;
        p_monitors[monitor_id] = instance.release();
        restore_pending = false;
        restore_on_failure = false;
      } catch (const std::exception& error) {
        report_error(c, error.what());
      }
     }else{
      //std::cout << "Monitor already running for:  " << p_sources[source_id].p_ndi_name << std::endl; 
     }
    }

    if(prefix_string == "disconnect_source"){
     size_t source_id;
     if (!parse_id(action_string, no_monitors, source_id)) {
       report_error(c, "Invalid monitor ID");
       return;
     }
     delete p_monitors[source_id]; //delete receiver
     p_monitors[source_id] = nullptr;
     ndi_running_name[source_id] = ""; //update the running receiver
     restore_pending = false;
     restore_on_failure = false;
    }

    if(prefix_string == "save_streams"){
     try {
       monitor_settings updated = app_settings;
       updated.saved_source = ndi_running_name[0];
       write_settings(settings_path, updated);
       app_settings = updated;
       restore_pending = false;
       restore_on_failure = false;
       send_settings(c);
       broadcast_settings();
     } catch (const std::exception& error) {
       report_error(c, error.what());
     }
    }
    
  }
}

static void usage(FILE *fp, const char* program){
        fprintf(fp,
                 "Usage: %s [options]\n\n"
                 "Version 1.0\n"
                 "Options:\n"
                 "-h | --help          Print this message\n"
                 "-f | --framebuffer   Use fbdev output (default /dev/fb0)\n"
                 "",
                 program);
}

static const char short_options[] = "hf:";

static const struct option
long_options[] = {
        { "help",   no_argument,       NULL, 'h' },
        { "framebuffer", required_argument, NULL, 'f' },
        { 0, 0, 0, 0 }
};

static void initialize_settings() {
  std::ifstream previous_settings(settings_path, std::ios::binary);
  const bool new_settings = !previous_settings || previous_settings.peek() == std::ifstream::traits_type::eof();
  std::string initial_source;
  if (new_settings) {
    errno = 0;
    std::ifstream legacy("/opt/ndi_monitor/assets/presets.txt");
    if (!legacy && errno != ENOENT)
      throw std::runtime_error(std::string("Cannot open legacy presets: ") + std::strerror(errno));
    std::string source;
    while (std::getline(legacy, source)) {
      if (source.empty()) continue;
      if (!valid_setting_string(source, 1024, false))
        throw std::runtime_error("Invalid legacy saved source");
      initial_source = source;
      break;
    }
    if (legacy.bad()) throw std::runtime_error("Cannot read legacy presets");
  }
  app_settings = load_settings(settings_path, initial_source);
  restore_pending = !app_settings.saved_source.empty();
}

int main (int argc, char *argv[]){
  for (;;) {
   int idx;
   int c;
   c = getopt_long(argc, argv,short_options, long_options, &idx);
   if (-1 == c){
    break;
   }
   switch(c){
    case 'h':
     usage(stdout, argv[0]);
     exit(EXIT_SUCCESS);          
    case 'f':
     framebuffer_path = optarg;
     framebuffer_selected = true;
     break;
    default:
     usage(stderr, argv[0]);
     exit(EXIT_FAILURE);
   }
  }

  try {
    initialize_settings();
  } catch (const std::exception& error) {
    fprintf(stderr, "Settings: %s\n", error.what());
    return EXIT_FAILURE;
  }

  if(!NDIlib_initialize()){	
	 fprintf(stderr, "Cannot initialize NDI.\n");
	 return EXIT_FAILURE;
	}

	// Create a NDI finder	
  NDI_find_create_desc.show_local_sources = (bool)false; //don't include local sources when searching for NDI
	pNDI_find = NDIlib_find_create_v2(&NDI_find_create_desc);
	if (!pNDI_find) {
    fprintf(stderr, "Cannot create NDI finder.\n");
    NDIlib_destroy();
    return EXIT_FAILURE;
  }

  signal(SIGINT, [](int) { stopping = 1; });
  signal(SIGTERM, [](int) { stopping = 1; });

  mg_mgr_init(&mgr);
  const bool listening = mg_http_listen(&mgr, "http://0.0.0.0:80", fn, NULL) != nullptr;
  if (!listening) fprintf(stderr, "Cannot listen on port 80\n");
  bool display_failed = false;
  auto next_restore = std::chrono::steady_clock::now();
  while (listening && !stopping) {
   try {
    std::string previous_error = idle_error;
    if (!p_monitors[0] && !idle_display) idle_display.reset(new idle_output());
    if (idle_display) idle_display->present();
    if (idle_error != previous_error) broadcast_settings();
   } catch (const std::exception& error) {
    fprintf(stderr, "Cannot display idle output: %s\n", error.what());
    display_failed = true;
    break;
   }
   mg_mgr_poll(&mgr, 10);
   if (restore_pending && std::chrono::steady_clock::now() >= next_restore) {
    restore_saved_source();
    next_restore = std::chrono::steady_clock::now() + std::chrono::seconds(3);
   }
   for (uint32_t i = 0; i < no_monitors; ++i) {
    if (p_monitors[i]) p_monitors[i]->present_pending();
    if (p_monitors[i] && p_monitors[i]->failed()) {
     for (struct mg_connection* client = mgr.conns; client; client = client->next)
      if (client->label[0] == 'W') report_error(client, "NDI monitor failed; see service logs");
     delete p_monitors[i];
     p_monitors[i] = nullptr;
     ndi_running_name[i].clear();
     if (restore_on_failure && !app_settings.saved_source.empty())
       restore_pending = true;
    }
   }
  }
  for (auto* instance : p_monitors) delete instance;
  idle_display.reset();
  mg_mgr_free(&mgr);
  NDIlib_find_destroy(pNDI_find);
  NDIlib_destroy();
  return listening && !display_failed ? EXIT_SUCCESS : EXIT_FAILURE;
}

std::string convertToString(char* a){
  std::string s = a;
  return s;
}
