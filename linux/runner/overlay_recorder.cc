#include "overlay_recorder.h"

#include <sys/stat.h>

#include <algorithm>
#include <csignal>
#include <cstring>

namespace {

constexpr char kScreenRecorder[] = "gpu-screen-recorder";

const std::string& own_recorder() {
  static const std::string path = [] {
    gchar* self = g_file_read_link("/proc/self/exe", nullptr);
    if (self == nullptr) return std::string();
    gchar* folder = g_path_get_dirname(self);
    gchar* file = g_build_filename(folder, "tintcade-recorder", nullptr);
    const std::string found =
        g_file_test(file, G_FILE_TEST_IS_EXECUTABLE) ? file : "";
    g_free(file);
    g_free(folder);
    g_free(self);
    return found;
  }();
  return path;
}

bool has_screen_recorder() {
  gchar* path = g_find_program_in_path(kScreenRecorder);
  const bool found = path != nullptr;
  g_free(path);
  return found;
}

// Capturing a monitor directly needs no permission dialog, but not every
// desktop allows it. Lines look like "DP-1|1920x1080" or "portal".
std::string capture_target(const char* output, const std::string& monitor) {
  std::vector<std::string> monitors;
  gchar** lines = g_strsplit(output, "\n", -1);
  for (gchar** line = lines; *line != nullptr; ++line) {
    gchar* bar = std::strchr(*line, '|');
    if (bar != nullptr) monitors.emplace_back(*line, bar);
  }
  g_strfreev(lines);
  if (monitors.size() == 1) return monitors[0];
  return std::find(monitors.begin(), monitors.end(), monitor) != monitors.end()
             ? monitor
             : "portal";
}

std::string one_line(std::string text) {
  std::replace(text.begin(), text.end(), '\n', ' ');
  return text;
}

}  // namespace

Recorder::Recorder(Report report) : report_(std::move(report)) {}

Recorder::~Recorder() {
  if (asking_ != nullptr) {
    g_cancellable_cancel(asking_);
    g_object_unref(asking_);
  }
  if (process_ == nullptr) return;
  g_cancellable_cancel(cancel_);
  g_subprocess_send_signal(process_, SIGINT);
  g_object_unref(output_);
  g_object_unref(process_);
  g_object_unref(cancel_);
}

bool Recorder::installed() {
  return !own_recorder().empty() || has_screen_recorder();
}

bool Recorder::can_record_screen() { return has_screen_recorder(); }

void Recorder::start(const std::string& folder, const RecordedGame& game,
                     bool to_file) {
  if (active()) return;
  file_.clear();
  if (to_file) {
    GDateTime* now = g_date_time_new_now_local();
    gchar* name = g_date_time_format(now, "/Recording %Y-%m-%d %H-%M-%S.mp4");
    file_ = folder + name;
    g_free(name);
    g_date_time_unref(now);
  }
  if (g_mkdir_with_parents(folder.c_str(), 0755) != 0) {
    report_(false, "Could not create the folder for clips.");
    return;
  }
  folder_ = folder;
  game_ = game;
  used_ = settings;
  codec_ = settings.codec;
  problem_.clear();
  if ((to_file && used_.screen) || !record_game()) record_screen();
}

bool Recorder::record_game() {
  if (own_recorder().empty() || game_.window == 0) return false;
  own_ = true;
  whole_ = used_.mode == 2 || !file_.empty();
  std::vector<std::string> words = {
      own_recorder(), "--window", std::to_string(game_.window), "--root",
      std::string(g_get_user_cache_dir()) + "/tintcade/recordings",
      "--game", game_.id + " " + one_line(game_.name), "--codec", codec_,
      "--fps", std::to_string(used_.fps), "--shutter",
      std::to_string(used_.shutter), "--quality", std::to_string(used_.quality),
      "--keep", std::to_string(whole_ ? 0 : seconds), "--room",
      std::to_string(file_.empty() ? used_.room : 0), "--height",
      std::to_string(used_.height), "--tracks", used_.tracks ? "1" : "0"};
  if (used_.desktop) words.insert(words.end(), {"--sound", "@DEFAULT_MONITOR@"});
  if (!used_.desktop || used_.tracks) {
    for (const std::string& name : used_.programs) {
      words.insert(words.end(), {"--program", name});
    }
  }
  if (used_.microphone) {
    words.insert(words.end(),
                 {"--sound", used_.input.empty() ? "@DEFAULT_SOURCE@" : used_.input});
  }
  if (!file_.empty()) words.insert(words.end(), {"--save", file_});
  return run(words);
}

// Every picture of the screen, for games that show theirs in another way.
void Recorder::record_screen() {
  own_ = whole_ = false;
  if (!has_screen_recorder()) {
    report_(false, problem_.empty()
                       ? "This game needs gpu-screen-recorder to be recorded."
                       : problem_);
    return;
  }
  if (!target_.empty() && asked_for_ == game_.monitor) {
    record_target(target_);
    return;
  }
  // It asks the graphics driver, which takes a moment.
  GError* error = nullptr;
  GSubprocess* list = g_subprocess_new(
      static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                    G_SUBPROCESS_FLAGS_STDERR_SILENCE),
      &error, kScreenRecorder, "--list-capture-options", nullptr);
  if (list == nullptr) {
    report_(false, error->message);
    g_clear_error(&error);
    return;
  }
  asking_ = g_cancellable_new();
  g_subprocess_communicate_utf8_async(list, nullptr, asking_, on_targets, this);
  g_object_unref(list);
}

void Recorder::on_targets(GObject* source, GAsyncResult* result, gpointer data) {
  gchar* output = nullptr;
  GError* error = nullptr;
  g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &output, nullptr,
                                       &error);
  // The recorder can be gone by then.
  const bool cancelled = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error(&error);
  if (!cancelled) {
    auto* self = static_cast<Recorder*>(data);
    g_clear_object(&self->asking_);
    self->asked_for_ = self->game_.monitor;
    self->target_ =
        capture_target(output != nullptr ? output : "", self->game_.monitor);
    self->record_target(self->target_);
  }
  g_free(output);
}

void Recorder::record_target(const std::string& target) {
  std::vector<std::string> words = {
      kScreenRecorder, "-w", target, "-f", std::to_string(used_.fps), "-c", "mp4",
      "-k", codec_, "-q",
      used_.quality == 1   ? "medium"
      : used_.quality == 3 ? "ultra"
                           : "very_high",
      "-o", file_.empty() ? folder_ : file_};
  if (file_.empty()) {
    words.insert(words.end(),
                 {"-r", std::to_string(seconds), "-replay-storage", "disk"});
  }
  if (used_.height > 0) {
    words.insert(words.end(), {"-s", std::to_string(used_.height * 16 / 9) + "x" +
                                         std::to_string(used_.height)});
  }
  std::vector<std::string> sounds;
  if (used_.desktop) sounds.push_back("default_output");
  if (!used_.desktop || used_.tracks) {
    for (const std::string& name : used_.programs) sounds.push_back("app:" + name);
  }
  if (used_.microphone) {
    sounds.push_back(used_.input.empty() ? "default_input" : "device:" + used_.input);
  }
  std::string together;
  for (const std::string& one : sounds) {
    if (used_.tracks) {
      words.insert(words.end(), {"-a", one});
    } else {
      together += (together.empty() ? "" : "|") + one;
    }
  }
  if (!together.empty()) words.insert(words.end(), {"-a", together});
  // Only a picture that comes from the desktop says when it is a new one.
  if (target == "portal") {
    words.insert(words.end(), {"-fm", "content", "-restore-portal-session", "yes"});
  }
  run(words);
}

bool Recorder::run(const std::vector<std::string>& words) {
  std::vector<const char*> command;
  for (const std::string& word : words) command.push_back(word.c_str());
  command.push_back(nullptr);
  GError* error = nullptr;
  process_ = g_subprocess_newv(
      command.data(),
      static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDIN_PIPE |
                                    G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                    G_SUBPROCESS_FLAGS_STDERR_SILENCE),
      &error);
  if (process_ == nullptr) {
    if (!own_) report_(false, error->message);
    g_clear_error(&error);
    return false;
  }
  stopping_ = blurs_ = false;
  began_ = !own_;
  started_ = g_get_monotonic_time();
  cancel_ = g_cancellable_new();
  output_ = g_data_input_stream_new(g_subprocess_get_stdout_pipe(process_));
  g_data_input_stream_read_line_async(output_, G_PRIORITY_DEFAULT, cancel_,
                                      on_line, this);
  g_subprocess_wait_async(process_, cancel_, on_exit, this);
  return true;
}

void Recorder::heard(const std::string& line) {
  if (!own_) {
    if (line[0] == '/') report_(true, line);
  } else if (line.rfind("saved ", 0) == 0) {
    report_(true, line.substr(6));
  } else if (line.rfind("started ", 0) == 0) {
    began_ = true;
    started_ = g_get_monotonic_time();
    if (codec_ != used_.codec) {
      report_(false, used_.codec == "av1"
                         ? "This graphics card cannot record AV1, using H.264."
                         : "This graphics card cannot record HEVC, using H.264.");
    }
  } else if (line.rfind("failed ", 0) == 0) {
    problem_ = line.substr(7);
    if (began_) report_(false, problem_);
  } else if (line == "blur on" || line == "blur off") {
    blurs_ = line == "blur on";
  }
}

void Recorder::on_line(GObject* source, GAsyncResult* result, gpointer data) {
  GError* error = nullptr;
  gchar* line = g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(source),
                                                     result, nullptr, &error);
  if (error != nullptr || line == nullptr) {
    g_clear_error(&error);
    return;
  }
  auto* self = static_cast<Recorder*>(data);
  self->heard(line);
  g_free(line);
  if (self->output_ == nullptr) return;
  g_data_input_stream_read_line_async(self->output_, G_PRIORITY_DEFAULT,
                                      self->cancel_, on_line, self);
}

void Recorder::on_exit(GObject* source, GAsyncResult* result, gpointer data) {
  GError* error = nullptr;
  g_subprocess_wait_finish(G_SUBPROCESS(source), result, &error);
  if (error != nullptr) {
    const bool cancelled = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_clear_error(&error);
    if (cancelled) return;
  }
  auto* self = static_cast<Recorder*>(data);
  // The last lines can still be on their way.
  while (self->output_ != nullptr &&
         !g_input_stream_has_pending(G_INPUT_STREAM(self->output_))) {
    gchar* line = g_data_input_stream_read_line(self->output_, nullptr, nullptr,
                                                nullptr);
    if (line == nullptr) break;
    self->heard(line);
    g_free(line);
  }
  const bool wanted = self->stopping_;
  g_cancellable_cancel(self->cancel_);
  g_clear_object(&self->output_);
  g_clear_object(&self->process_);
  g_clear_object(&self->cancel_);
  self->started_ = 0;
  self->blurs_ = false;
  if (self->own_ && !self->began_ && !wanted) {
    // Every card that records at all knows H.264.
    if (self->codec_ != "h264") {
      self->codec_ = "h264";
      if (self->record_game()) return;
    }
    self->codec_ = self->used_.codec;
    self->record_screen();
    return;
  }
  struct stat made = {};
  if (!self->own_ && !self->file_.empty() &&
      stat(self->file_.c_str(), &made) == 0 && made.st_size > 0) {
    self->report_(true, self->file_);
    self->report_(false, "");
    return;
  }
  if (!wanted && !self->own_) {
    self->target_.clear();
    self->report_(false, "Recording could not start.");
    return;
  }
  // It also ends with the window of the game, which needs no words.
  self->report_(false, wanted ? "Recording stopped." : "");
}

void Recorder::tell(const std::string& line) {
  if (process_ == nullptr || !own_) return;
  const std::string text = one_line(line) + "\n";
  // Far less than a pipe holds, so this never waits.
  g_output_stream_write_all(g_subprocess_get_stdin_pipe(process_), text.c_str(),
                            text.size(), nullptr, nullptr, nullptr);
}

void Recorder::save(bool everything) {
  if (process_ == nullptr) return;
  if (!own_) {
    g_subprocess_send_signal(process_, SIGUSR1);
    return;
  }
  GDateTime* now = g_date_time_new_now_local();
  gchar* name = g_date_time_format(now, "%Y-%m-%d %H-%M-%S");
  tell("save " + std::to_string(everything ? 0 : seconds) + " " + folder_ + "/" +
       (everything ? "Session " : "Clip ") + name + ".mp4");
  g_free(name);
  g_date_time_unref(now);
}

void Recorder::mark(const char* kind, const std::string& text) {
  tell(std::string("mark ") + kind + " " + text);
}

void Recorder::stop() {
  if (asking_ != nullptr) {
    g_cancellable_cancel(asking_);
    g_clear_object(&asking_);
    report_(false, "Recording stopped.");
    return;
  }
  if (process_ == nullptr) return;
  stopping_ = true;
  if (own_) {
    tell("stop");
  } else {
    g_subprocess_send_signal(process_, SIGINT);
  }
}
