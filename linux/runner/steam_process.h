#ifndef TINTCADE_STEAM_PROCESS_H_
#define TINTCADE_STEAM_PROCESS_H_

#include <glib.h>

#include <fstream>
#include <string>

inline bool steam_runs() {
  g_autofree gchar* path =
      g_build_filename(g_get_home_dir(), ".steam", "steam.pid", nullptr);
  std::string pid, name;
  std::ifstream pid_file(path);
  if (!std::getline(pid_file, pid) || pid.empty()) return false;
  std::ifstream name_file("/proc/" + pid + "/comm");
  return std::getline(name_file, name) && name == "steam";
}

#endif  // TINTCADE_STEAM_PROCESS_H_
