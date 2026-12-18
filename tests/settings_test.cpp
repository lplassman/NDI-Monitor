#include "../include/settings.h"
#include <cassert>
#include <iostream>

int main() {
  char directory[] = "/tmp/ndi-settings-test-XXXXXX";
  assert(mkdtemp(directory));
  const std::string path = std::string(directory) + "/settings.json";

  monitor_settings initial = load_settings(path);
  char hostname[256] = {};
  assert(gethostname(hostname, sizeof(hostname) - 1) == 0);
  assert(initial.receiver_id == hostname && initial.saved_source.empty());

  monitor_settings changed{"Studio \"A\" \\ receiver", "Camera \"one\" \\ source"};
  write_settings(path, changed);
  monitor_settings restored = load_settings(path);
  assert(restored.receiver_id == changed.receiver_id);
  assert(restored.saved_source == changed.saved_source);
  assert(restored.idle_mode == "black" && restored.idle_file.empty());
  changed.idle_mode = "video";
  changed.idle_file = "idle-media-Ab12cD";
  write_settings(path, changed);
  restored = load_settings(path);
  assert(restored.idle_mode == "video" && restored.idle_file == changed.idle_file);
  assert(restored.video_pipeline == "auto");
  changed.video_pipeline = "yuv420";
  write_settings(path, changed);
  assert(load_settings(path).video_pipeline == "yuv420");

  for (const monitor_settings& invalid : {monitor_settings{"", "source"},
                                         monitor_settings{"receiver\nbad", ""},
                                         monitor_settings{"receiver", std::string(1025, 'x')},
                                         monitor_settings{"receiver", "", "image", "../bad"},
                                         monitor_settings{"receiver", "", "black", "", "vulkan"}}) {
    try { write_settings(path, invalid); assert(false); }
    catch (const std::runtime_error&) {}
    restored = load_settings(path);
    assert(restored.receiver_id == changed.receiver_id && restored.saved_source == changed.saved_source &&
           restored.idle_file == changed.idle_file);
  }
  try { write_settings(std::string(directory) + "/missing/settings.json", changed); assert(false); }
  catch (const std::runtime_error&) {}

  for (const char* invalid : {"{\"receiver_id\":\"ok\"}", "{\"receiver_id\":\"ok\",\"saved_source\":\"bad\\u0000x\"}",
                              "{\"receiver_id\":\"ok\",\"saved_source\":\"\"} trailing",
                              "{\"receiver_id\":\"ok\",\"saved_source\":\"\",\"idle_mode\":\"video\"}",
                              "{\"receiver_id\":\"ok\",\"saved_source\":\"\",\"idle_mode\":\"video\",\"idle_file\":\"../escape\"}",
                              "{\"receiver_id\":\"ok\",\"saved_source\":\"\",\"video_pipeline\":\"bogus\"}"}) {
    std::ofstream file(path);
    file << invalid;
    file.close();
    try { load_settings(path); assert(false); }
    catch (const std::runtime_error&) {}
  }
  {
    std::ofstream file(path);
    file << "{\"receiver_id\":\"old\",\"saved_source\":\"old source\"}";
  }
  restored = load_settings(path);
  assert(restored.idle_mode == "black" && restored.saved_source == "old source" &&
         restored.video_pipeline == "auto");
  assert(unlink(path.c_str()) == 0);
  restored = load_settings(path, "Legacy source");
  assert(restored.saved_source == "Legacy source");
  assert(load_settings(path, "Other source").saved_source == "Legacy source");
  assert(unlink(path.c_str()) == 0);
  assert(rmdir(directory) == 0);
  std::cout << "Settings persistence tests passed\n";
}
