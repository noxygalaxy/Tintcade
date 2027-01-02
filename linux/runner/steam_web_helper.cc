#include "steam_web_helper.h"

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <vector>

static const char kPlaceholder[] = "tintcade-no-web-helper";

// The link is only readable for our own processes, which also keeps other
// users' Steam out of the list.
static bool is_web_helper(pid_t pid) {
  char target[4096];
  const std::string link = "/proc/" + std::to_string(pid) + "/exe";
  const ssize_t length = readlink(link.c_str(), target, sizeof(target) - 1);
  if (length <= 0) return false;
  target[length] = '\0';
  const char* name = std::strrchr(target, '/');
  name = name != nullptr ? name + 1 : target;
  // A Steam update replaces the file and leaves "steamwebhelper (deleted)".
  return std::strcmp(name, "steamwebhelper") == 0 ||
         std::strcmp(name, "steamwebhelper (deleted)") == 0;
}

static std::vector<pid_t> web_helpers() {
  std::vector<pid_t> found;
  DIR* proc = opendir("/proc");
  if (proc == nullptr) return found;
  while (const dirent* entry = readdir(proc)) {
    char* end = nullptr;
    const long pid = std::strtol(entry->d_name, &end, 10);
    if (pid > 1 && *end == '\0' && is_web_helper(static_cast<pid_t>(pid))) {
      found.push_back(static_cast<pid_t>(pid));
    }
  }
  closedir(proc);
  std::sort(found.begin(), found.end());
  return found;
}

// Chromium starts all other processes with a --type argument.
static bool is_main(pid_t pid) {
  std::ifstream file("/proc/" + std::to_string(pid) + "/cmdline",
                     std::ios::binary);
  std::string argument;
  while (std::getline(file, argument, '\0')) {
    if (argument.compare(0, 7, "--type=") == 0) return false;
  }
  return true;
}

static bool is_stopped(pid_t pid) {
  std::ifstream file("/proc/" + std::to_string(pid) + "/stat");
  std::string stat;
  std::getline(file, stat);
  const size_t name_end = stat.rfind(')');
  return name_end != std::string::npos && stat.compare(name_end, 3, ") T") == 0;
}

bool steam_web_helper_running() { return !web_helpers().empty(); }

void steam_web_helper_pause() {
  std::set<pid_t> paused;
  // Look again in case one of them was starting a child at that moment.
  for (int pass = 0; pass < 3; ++pass) {
    bool added = false;
    for (const pid_t pid : web_helpers()) {
      if (paused.count(pid) == 0 && kill(pid, SIGSTOP) == 0) {
        paused.insert(pid);
        added = true;
      }
    }
    if (!added) break;
  }
}

void steam_web_helper_unload() {
  steam_web_helper_pause();
  for (const pid_t pid : web_helpers()) {
    if (!is_main(pid)) kill(pid, SIGKILL);
  }
}

void steam_web_helper_resume() {
  std::vector<pid_t> stopped;
  bool complete = false;
  for (const pid_t pid : web_helpers()) {
    if (!is_stopped(pid)) continue;
    stopped.push_back(pid);
    complete |= !is_main(pid);
  }
  for (const pid_t pid : stopped) kill(pid, complete ? SIGCONT : SIGKILL);
}

static std::vector<pid_t> placeholders() {
  std::vector<pid_t> found;
  DIR* proc = opendir("/proc");
  if (proc == nullptr) return found;
  while (const dirent* entry = readdir(proc)) {
    char* end = nullptr;
    const long pid = std::strtol(entry->d_name, &end, 10);
    if (pid <= 1 || *end != '\0') continue;
    const std::string path = std::string("/proc/") + entry->d_name;
    struct stat info{};
    if (stat(path.c_str(), &info) != 0 || info.st_uid != getuid()) continue;
    std::ifstream file(path + "/cmdline", std::ios::binary);
    std::string name;
    if (std::getline(file, name, '\0') && name == kPlaceholder) {
      found.push_back(static_cast<pid_t>(pid));
    }
  }
  closedir(proc);
  return found;
}

// Steam starts its browser through steamwebhelper.sh. This takes that file's
// place for the one start that follows and puts the original back first thing.
// Should that start only happen much later, for example because the computer
// lost power in between, it runs the real browser.
static const std::string kRunningPlaceholder =
    std::string("#!/bin/bash\n"
                "cd \"$(dirname \"$0\")\"\n"
                "age=$(( $(date +%s) - $(stat -c %Y steamwebhelper.sh) ))\n"
                "mv -f steamwebhelper.sh.tintcade steamwebhelper.sh\n"
                "[ \"$age\" -gt 30 ] && exec ./steamwebhelper.sh \"$@\"\n"
                "exec -a ") +
    // Ends with Steam, also when that crashes.
    kPlaceholder + " tail -s 5 --pid=$PPID -f /dev/null\n";

static bool replace_script(const std::string& script,
                           const std::string& original,
                           const std::string& text) {
  const std::string temporary = script + ".tintcade-new";
  {
    std::ofstream file(temporary, std::ios::trunc);
    file << text;
    if (!file.flush()) return false;
  }
  // A leftover of an interrupted attempt is only kept if it is the original.
  if (link(script.c_str(), original.c_str()) != 0) {
    std::ifstream file(script);
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    if (text.find(kPlaceholder) == std::string::npos &&
        (unlink(original.c_str()) != 0 ||
         link(script.c_str(), original.c_str()) != 0)) {
      unlink(temporary.c_str());
      return false;
    }
  }
  if (chmod(temporary.c_str(), 0755) != 0 ||
      rename(temporary.c_str(), script.c_str()) != 0) {
    unlink(temporary.c_str());
    return false;
  }
  return true;
}

// Waits for up to 15 seconds.
static bool wait_until(bool (*done)()) {
  for (int i = 0; i < 150; ++i) {
    if (done()) return true;
    usleep(100000);
  }
  return false;
}

// Turning off and on must not overlap: until Steam has started the
// placeholder there is nothing to turn on again.
static int lock_switch() {
  const char* runtime = std::getenv("XDG_RUNTIME_DIR");
  const std::string path =
      std::string(runtime != nullptr ? runtime : "/tmp") +
      "/tintcade-web-helper-" + std::to_string(getuid());
  const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd >= 0) flock(fd, LOCK_EX);
  return fd;
}

static bool is_off() { return !placeholders().empty(); }

// The parent of a process and when it started.
static bool process_origin(pid_t pid, pid_t* parent, time_t* started) {
  std::ifstream file("/proc/" + std::to_string(pid) + "/stat");
  std::string text;
  std::getline(file, text);
  const size_t close = text.rfind(')');
  if (close == std::string::npos) return false;
  std::istringstream fields(text.substr(close + 1));
  std::string field;
  long long ticks = 0;
  // The state, which follows the name, is the third field.
  for (int i = 3; i <= 22 && fields >> field; ++i) {
    if (i == 4) *parent = static_cast<pid_t>(std::atoi(field.c_str()));
    if (i == 22) ticks = std::atoll(field.c_str());
  }
  double uptime = 0;
  if (ticks <= 0 || !(std::ifstream("/proc/uptime") >> uptime)) return false;
  *started = time(nullptr) - static_cast<time_t>(uptime) +
             static_cast<time_t>(ticks / sysconf(_SC_CLK_TCK));
  return true;
}

enum class Login { unknown, busy, done };

// Steam cannot finish logging in without its browser, and hangs when it is
// taken away before. What Steam wrote since it started tells how far it is.
static Login login_state(const std::string& steam_root, time_t started) {
  std::ifstream file(steam_root + "/logs/steamui_login.txt");
  Login state = Login::unknown;
  bool current = false;
  std::string line;
  while (std::getline(file, line)) {
    if (line.find("] Client version: ") != std::string::npos) {
      // [2026-01-31 12:34:56]
      struct tm written{};
      written.tm_isdst = -1;
      current = strptime(line.c_str(), "[%Y-%m-%d %H:%M:%S]", &written) != nullptr &&
                mktime(&written) + 2 >= started;
      state = Login::unknown;
    } else if (current && line.find("SetLoginState: ") != std::string::npos) {
      state = line.find("SetLoginState: Success") != std::string::npos
                  ? Login::done
                  : Login::busy;
    }
  }
  return state;
}

// False when someone still has to log in, which needs Steam's window.
static bool wait_for_login(const std::string& steam_root, pid_t steam,
                           time_t started) {
  Login state = Login::unknown;
  for (int i = 0; i < 200; ++i) {
    if (kill(steam, 0) != 0) return false;
    state = login_state(steam_root, started);
    if (state == Login::done) return true;
    usleep(100000);
  }
  return state == Login::unknown;
}

static bool is_wanted() {
  DIR* proc = opendir("/proc");
  if (proc == nullptr) return false;
  bool wanted = false;
  while (const dirent* entry = readdir(proc)) {
    if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
    const std::string process = std::string("/proc/") + entry->d_name;
    std::string name, variable;
    std::ifstream name_file(process + "/comm");
    if (!std::getline(name_file, name) || name != "steam") continue;
    std::ifstream variables(process + "/environ", std::ios::binary);
    while (!wanted && std::getline(variables, variable, '\0')) {
      wanted = variable == "TINTCADE_KEEP_STEAM_BROWSER=1";
    }
    if (wanted) break;
  }
  closedir(proc);
  return wanted;
}

static bool turn_off() {
  if (is_off() || is_wanted()) return true;
  for (const pid_t pid : web_helpers()) {
    if (!is_main(pid)) continue;
    char target[4096];
    const std::string link = "/proc/" + std::to_string(pid) + "/exe";
    const ssize_t length = readlink(link.c_str(), target, sizeof(target));
    if (length <= 0) return false;
    std::string script(target, static_cast<size_t>(length));
    script = script.substr(0, script.rfind('/') + 1) + "steamwebhelper.sh";
    const std::string directory = script.substr(0, script.rfind('/'));
    pid_t steam = 0, other = 0;
    time_t started = 0;
    if (!process_origin(pid, &steam, &started) ||
        !process_origin(steam, &other, &started) ||
        !wait_for_login(directory.substr(0, directory.rfind('/')), steam,
                        started)) {
      return false;
    }
    const std::string original = script + ".tintcade";
    if (!replace_script(script, original, kRunningPlaceholder)) return false;
    steam_web_helper_unload();
    kill(pid, SIGKILL);
    for (int i = 0; i < 150 && kill(steam, 0) == 0; ++i) {
      if (is_off()) return true;
      usleep(100000);
    }
    // Steam closed meanwhile, or no longer starts its browser this way. It
    // would repair the changed file at length when it starts again.
    rename(original.c_str(), script.c_str());
    return false;
  }
  return false;
}

bool steam_web_helper_turn_off() {
  const int lock = lock_switch();
  const bool off = turn_off();
  if (lock >= 0) close(lock);
  return off;
}

bool steam_web_helper_turn_off_after_start() {
  const int lock = lock_switch();
  bool off = false;
  // An update of Steam can take a while.
  for (int i = 0; i < 1200 && !off; ++i) {
    off = is_off();
    if (!off && !web_helpers().empty()) {
      off = turn_off();
      break;
    }
    usleep(100000);
  }
  if (lock >= 0) close(lock);
  return off;
}

void steam_web_helper_turn_on() {
  const int lock = lock_switch();
  const std::vector<pid_t> found = placeholders();
  for (const pid_t pid : found) kill(pid, SIGKILL);
  if (!found.empty()) {
    wait_until([] { return !web_helpers().empty(); });
  }
  if (lock >= 0) close(lock);
}
