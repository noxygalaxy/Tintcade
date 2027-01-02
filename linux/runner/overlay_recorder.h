#ifndef TINTCADE_OVERLAY_RECORDER_H_
#define TINTCADE_OVERLAY_RECORDER_H_

#include <gio/gio.h>

#include <functional>
#include <string>
#include <vector>

struct RecordSettings {
  int mode = 0;  // 0 when asked, 1 always the last moments, 2 the whole session.
  std::string codec = "h264";  // Or hevc or av1.
  int fps = 60;
  int shutter = 0;   // Degrees a shutter would be open for, 0 for sharp pictures.
  int quality = 2;   // From 1, small, to 3, best.
  bool microphone = false;
  int room = 20;     // Gigabytes for whole sessions.
  bool desktop = true;
  std::string input;
  std::vector<std::string> programs;
  bool tracks = false;
  int height = 0;
  std::string folder;
  bool screen = false;
  int delay = 0;
  int minutes = 0;
};

struct RecordedGame {
  guint32 window = 0;   // On X11, 0 when the game has none there.
  std::string monitor;  // The connector it is on, such as DP-1.
  std::string id, name;
};

// Keeps the last seconds of a game, or all of it, but only after the user asked
// for it. tintcade-recorder does the work: it takes every picture of the game
// once, and none twice. Where it cannot, gpu-screen-recorder records the screen.
class Recorder {
 public:
  // Reports a finished clip (path) or a problem (text).
  using Report = std::function<void(bool saved, const std::string& text)>;
  explicit Recorder(Report report);
  ~Recorder();

  int seconds = 30;  // Used from the next start on.
  RecordSettings settings;
  static bool installed();
  bool active() const { return process_ != nullptr || asking_ != nullptr; }
  gint64 started_at() const { return started_; }
  bool whole() const { return own_ && whole_; }
  // Whether the pictures are those of the game itself.
  bool own() const { return own_; }
  bool blurs() const { return own_ && blurs_; }
  int shutter() const { return used_.shutter; }
  guint32 window() const { return game_.window; }
  static bool can_record_screen();
  const std::string& file() const { return file_; }
  void start(const std::string& folder, const RecordedGame& game,
             bool to_file = false);
  // The last seconds, or everything since the start.
  void save(bool everything = false);
  void mark(const char* kind, const std::string& text);
  void stop();

 private:
  static void on_targets(GObject* source, GAsyncResult* result, gpointer data);
  static void on_line(GObject* source, GAsyncResult* result, gpointer data);
  static void on_exit(GObject* source, GAsyncResult* result, gpointer data);
  bool record_game();
  void record_screen();
  void record_target(const std::string& target);
  bool run(const std::vector<std::string>& words);
  void heard(const std::string& line);
  void tell(const std::string& line);

  Report report_;
  std::string folder_, codec_, problem_;
  RecordedGame game_;
  RecordSettings used_;
  std::string file_;
  bool own_ = false, began_ = false, blurs_ = false, whole_ = false;
  bool stopping_ = false;
  std::string asked_for_;               // The monitor the target below is for.
  std::string target_;                  // What gpu-screen-recorder captures.
  GCancellable* asking_ = nullptr;      // While it lists what it can.
  GSubprocess* process_ = nullptr;
  GDataInputStream* output_ = nullptr;
  GCancellable* cancel_ = nullptr;
  gint64 started_ = 0;
};

#endif  // TINTCADE_OVERLAY_RECORDER_H_
