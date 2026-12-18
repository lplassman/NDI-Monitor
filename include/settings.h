#ifndef NDI_MONITOR_SETTINGS_H
#define NDI_MONITOR_SETTINGS_H

#include "mjson.h"
#include <cerrno>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>
#include <unistd.h>

struct monitor_settings {
  std::string receiver_id;
  std::string saved_source;
  std::string idle_mode = "black";
  std::string idle_file = "";
  std::string video_pipeline = "auto";
};

inline bool valid_video_pipeline(const std::string& pipeline) {
  return pipeline == "auto" || pipeline == "uyvy" || pipeline == "yuv420" || pipeline == "rgb";
}

inline bool valid_idle_settings(const monitor_settings& settings) {
  if (settings.idle_mode == "black") return settings.idle_file.empty();
  if (settings.idle_mode != "image" && settings.idle_mode != "video") return false;
  const std::string prefix = "idle-media-";
  if (settings.idle_file.size() != prefix.size() + 6 ||
      settings.idle_file.compare(0, prefix.size(), prefix) != 0) return false;
  for (size_t i = prefix.size(); i < settings.idle_file.size(); ++i) {
    const unsigned char c = settings.idle_file[i];
    if (!std::isalnum(c)) return false;
  }
  return true;
}

inline bool valid_setting_string(const std::string& value, size_t max_length,
                                 bool allow_empty) {
  if ((!allow_empty && value.empty()) || value.size() > max_length) return false;
  for (unsigned char c : value)
    if (c < 32 || c == 127) return false;
  return true;
}

inline std::string setting_string(const std::string& json, const char* path) {
  std::vector<char> buffer(json.size() + 1);
  int length = mjson_get_string(json.c_str(), static_cast<int>(json.size()),
                                path, buffer.data(), static_cast<int>(buffer.size()));
  if (length < 0 || std::strlen(buffer.data()) != static_cast<size_t>(length))
    throw std::runtime_error(std::string("Invalid settings field: ") + path);
  return std::string(buffer.data(), length);
}

inline void write_settings(const std::string& path, const monitor_settings& settings) {
  if (!valid_setting_string(settings.receiver_id, 255, false) ||
      !valid_setting_string(settings.saved_source, 1024, true) ||
      !valid_idle_settings(settings) || !valid_video_pipeline(settings.video_pipeline))
    throw std::runtime_error("Invalid receiver ID, saved source, idle output or video pipeline");
  char* json = mjson_aprintf("{\"receiver_id\":%Q,\"saved_source\":%Q,\"idle_mode\":%Q,\"idle_file\":%Q,\"video_pipeline\":%Q}\n",
                             settings.receiver_id.c_str(), settings.saved_source.c_str(),
                             settings.idle_mode.c_str(), settings.idle_file.c_str(),
                             settings.video_pipeline.c_str());
  if (!json) throw std::runtime_error("Cannot encode settings");
  std::string encoded(json);
  free(json);
  std::string pattern = path + ".tmp.XXXXXX";
  std::vector<char> temporary(pattern.begin(), pattern.end());
  temporary.push_back('\0');
  int fd = mkstemp(temporary.data());
  if (fd < 0) throw std::runtime_error("Cannot create settings file in " + path + ": " + std::strerror(errno));
  FILE* file = fdopen(fd, "w");
  if (!file) {
    int error = errno;
    close(fd);
    unlink(temporary.data());
    throw std::runtime_error("Cannot open temporary settings file: " + std::string(std::strerror(error)));
  }
  bool ok = std::fwrite(encoded.data(), 1, encoded.size(), file) == encoded.size();
  if (std::fflush(file) != 0 || fsync(fd) != 0) ok = false;
  if (std::fclose(file) != 0) ok = false;
  if (!ok || std::rename(temporary.data(), path.c_str()) != 0) {
    int error = errno;
    unlink(temporary.data());
    throw std::runtime_error("Cannot write settings file " + path + ": " + std::strerror(error));
  }
}

inline monitor_settings load_settings(const std::string& path, const std::string& initial_source = "") {
  std::ifstream file(path, std::ios::binary);
  if (!file && errno != ENOENT)
    throw std::runtime_error("Cannot open settings file " + path + ": " + std::strerror(errno));
  std::string json;
  if (file) {
    json.resize(65537);
    file.read(&json[0], json.size());
    json.resize(static_cast<size_t>(file.gcount()));
    if (file.bad()) throw std::runtime_error("Cannot read settings file " + path);
  }
  if (json.empty()) {
    char hostname[256] = {};
    if (gethostname(hostname, sizeof(hostname) - 1) != 0 || !hostname[0])
      throw std::runtime_error("Cannot determine machine name");
    monitor_settings settings{hostname, initial_source};
    write_settings(path, settings);
    return settings;
  }
  if (json.size() > 65536) throw std::runtime_error("Settings file is too large");
  int parsed = mjson(json.c_str(), static_cast<int>(json.size()), nullptr, nullptr);
  if (parsed < 0 || json.find_first_not_of(" \t\r\n", static_cast<size_t>(parsed)) != std::string::npos ||
      json[json.find_first_not_of(" \t\r\n")] != '{')
    throw std::runtime_error("Invalid settings JSON");
  monitor_settings settings{setting_string(json, "$.receiver_id"),
                            setting_string(json, "$.saved_source")};
  const int mode_type = mjson_find(json.c_str(), static_cast<int>(json.size()), "$.idle_mode", nullptr, nullptr);
  const int file_type = mjson_find(json.c_str(), static_cast<int>(json.size()), "$.idle_file", nullptr, nullptr);
  if (mode_type || file_type) {
    settings.idle_mode = setting_string(json, "$.idle_mode");
    settings.idle_file = setting_string(json, "$.idle_file");
  }
  if (mjson_find(json.c_str(), static_cast<int>(json.size()), "$.video_pipeline", nullptr, nullptr))
    settings.video_pipeline = setting_string(json, "$.video_pipeline");
  if (!valid_setting_string(settings.receiver_id, 255, false) ||
      !valid_setting_string(settings.saved_source, 1024, true) ||
      !valid_idle_settings(settings) || !valid_video_pipeline(settings.video_pipeline))
    throw std::runtime_error("Invalid receiver ID, saved source, idle output or video pipeline in settings");
  return settings;
}

#endif
