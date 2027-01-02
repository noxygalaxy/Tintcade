// Records the window of a game for the overlay: a program of its own, so that
// everything the encoder needs is gone from memory when nothing is recorded.
//
//   tintcade-recorder --window ID (--folder DIR | --root DIR) [options]
//   tintcade-recorder --cut DIR FROM TO FILE.mp4
//
// A picture is only taken when the game has shown a new one, and it keeps the
// time it was shown at. So no picture is ever in a recording twice: a slow
// moment of the game is a picture that stays longer, not a copy of it.
//
// With --shutter the picture is what a camera would have seen: the mean of all
// that the game showed while the shutter was open, 360 degrees being the whole
// time of a picture. That needs a game that draws at least twice as many
// pictures as are recorded, for others every picture stays as it is.
//
// The pictures never leave the graphics card before they are encoded, where its
// driver can share them with the encoder. What is
// encoded lies in files of a second each in DIR, not in memory, with a line for
// every file in DIR/index. Saving a part puts these files together as they
// are, without encoding anything again.
//
// Standard input takes one command a line:
//   save SECONDS FILE    puts the last seconds into FILE, 0 for everything
//   mark KIND TEXT       remembers a moment
//   stop
// Standard output says what happened, one line each:
//   started WIDTHxHEIGHT CODEC | saved FILE | failed TEXT | blur on|off | silent |
//   stopped

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <gio/gunixinputstream.h>
#include <glib-unix.h>
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/gl/egl/gstgldisplay_egl.h>
#include <gst/gl/gl.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xcb/composite.h>
#include <xcb/dri3.h>
#include <xcb/present.h>
#include <xcb/xcb.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "recorder_sound.h"

namespace {

constexpr double kFileSeconds = 1;
constexpr int kMostSamples = 16;
constexpr double kStill = 3;

struct Options {
  guint32 window = 0;
  std::string folder;
  std::string root;        // Makes a folder of its own there instead.
  std::string game;        // Its id and name.
  double room = 0;         // Gigabytes for all recordings there, 0 for no end.
  std::string codec = "h264";
  struct Sound {
    bool program = false;
    std::string name;
  };
  std::vector<Sound> sounds;
  bool tracks = false;
  std::string save;
  int fps = 60;
  int shutter = 0;    // Degrees, 0 for sharp pictures.
  int height = 0;     // The most lines of the video, 0 for those of the game.
  int quality = 2;    // 1 small, 2 good, 3 best.
  double keep = 0;    // Seconds that stay on the disk, 0 for all of them.
  double limit = 20;  // The most gigabytes on the disk.
};

void say(const std::string& line) {
  static std::mutex lock;
  const std::lock_guard<std::mutex> held(lock);
  std::printf("%s\n", line.c_str());
  std::fflush(stdout);
}

double seconds_now() {
  return g_get_monotonic_time() / static_cast<double>(G_USEC_PER_SEC);
}

void sleep_until(double when) {
  const double rest = when - seconds_now();
  if (rest > 0) g_usleep(static_cast<gulong>(rest * G_USEC_PER_SEC));
}

// ---------------------------------------------------------------------------
// The files of a recording.

struct Piece {
  std::string path;
  double from = 0, to = 0;
  guint64 size = 0;
};

// Puts files that follow each other into one, without encoding them again. Every
// picture and sound gets back the time it had in the recording: the files alone do
// not know how long their last picture stayed.
class Joining {
 public:
  explicit Joining(const std::string& to) : to_(to) {}
  bool run(const std::vector<Piece>& pieces, std::string* problem);

 private:
  struct Stream {
    GstElement* source = nullptr;
    std::string kind;
    GstClockTime last = 0;
  };
  bool add(const Piece& piece, double at);
  bool begin(std::map<int, GstCaps*> kinds);
  bool failed();

  std::string to_, wrong_;
  GstElement* pipeline_ = nullptr;
  GstBus* bus_ = nullptr;
  std::map<int, Stream> streams_;  // The pictures under 0, every sound after them.
};

bool Joining::failed() {
  GstMessage* message =
      bus_ != nullptr ? gst_bus_pop_filtered(bus_, GST_MESSAGE_ERROR) : nullptr;
  if (message == nullptr) return !wrong_.empty();
  GError* error = nullptr;
  gst_message_parse_error(message, &error, nullptr);
  wrong_ = error->message;
  g_clear_error(&error);
  gst_message_unref(message);
  return true;
}

bool Joining::begin(std::map<int, GstCaps*> kinds) {
  pipeline_ = gst_pipeline_new(nullptr);
  GstElement* mux = gst_element_factory_make("mp4mux", nullptr);
  GstElement* sink = gst_element_factory_make("filesink", nullptr);
  if (mux == nullptr || sink == nullptr) return false;
  g_object_set(mux, "faststart", TRUE, nullptr);
  g_object_set(sink, "location", to_.c_str(), nullptr);
  gst_bin_add_many(GST_BIN(pipeline_), mux, sink, nullptr);
  bool fine = gst_element_link(mux, sink);
  for (const auto& [track, caps] : kinds) {
    const std::string kind =
        gst_structure_get_name(gst_caps_get_structure(caps, 0));
    const char* parser = kind == "video/x-av1"    ? "av1parse"
                         : kind == "video/x-h265" ? "h265parse"
                         : kind == "video/x-h264" ? "h264parse"
                         : kind == "audio/mpeg"   ? "aacparse"
                                                  : "opusparse";
    GstElement* source = gst_element_factory_make("appsrc", nullptr);
    GstElement* parse = gst_element_factory_make(parser, nullptr);
    if (parse == nullptr) return false;
    g_object_set(source, "caps", caps, "format", GST_FORMAT_TIME, "max-bytes",
                 static_cast<guint64>(0), nullptr);
    gst_bin_add_many(GST_BIN(pipeline_), source, parse, nullptr);
    fine = fine && gst_element_link(source, parse) &&
           gst_element_link_pads(parse, "src", mux,
                                 track == 0 ? "video_%u" : "audio_%u");
    streams_[track] = {source, kind, 0};
  }
  bus_ = gst_element_get_bus(pipeline_);
  return fine && gst_element_set_state(pipeline_, GST_STATE_PLAYING) !=
                     GST_STATE_CHANGE_FAILURE;
}

// Reads one file, which begins at a time of the new one.
bool Joining::add(const Piece& piece, double at) {
  GError* error = nullptr;
  GstElement* reading = gst_parse_launch(
      "filesrc name=file ! matroskademux name=parts", &error);
  if (reading == nullptr) {
    g_clear_error(&error);
    return false;
  }
  GstElement* file = gst_bin_get_by_name(GST_BIN(reading), "file");
  g_object_set(file, "location", piece.path.c_str(), nullptr);
  gst_object_unref(file);
  GstElement* parts = gst_bin_get_by_name(GST_BIN(reading), "parts");
  g_signal_connect(
      parts, "pad-added", G_CALLBACK(+[](GstElement* parts, GstPad* pad, gpointer) {
        GstObject* bin = gst_object_get_parent(GST_OBJECT(parts));
        gchar* name = gst_pad_get_name(pad);
        GstElement* sink = gst_element_factory_make("appsink", name);
        g_free(name);
        g_object_set(sink, "sync", FALSE, "async", FALSE, nullptr);
        gst_bin_add(GST_BIN(bin), sink);
        gst_element_sync_state_with_parent(sink);
        GstPad* in = gst_element_get_static_pad(sink, "sink");
        gst_pad_link(pad, in);
        gst_object_unref(in);
        gst_object_unref(bin);
      }),
      nullptr);
  std::atomic<bool> known{false};
  g_signal_connect(parts, "no-more-pads",
                   G_CALLBACK(+[](GstElement*, gpointer data) {
                     *static_cast<std::atomic<bool>*>(data) = true;
                   }),
                   &known);
  gst_object_unref(parts);
  bool fine = gst_element_set_state(reading, GST_STATE_PLAYING) !=
              GST_STATE_CHANGE_FAILURE;
  for (int i = 0; fine && !known; ++i) {
    if (i > 5000) fine = false;
    g_usleep(1000);
  }
  std::map<int, std::vector<GstSample*>> samples;
  for (int track = 0;; ++track) {
    const std::string name =
        track == 0 ? "video_0" : "audio_" + std::to_string(track - 1);
    GstElement* sink = gst_bin_get_by_name(GST_BIN(reading), name.c_str());
    if (sink == nullptr && track == 0) continue;
    if (sink == nullptr) break;
    while (GstSample* one = gst_app_sink_try_pull_sample(GST_APP_SINK(sink),
                                                         5 * GST_SECOND)) {
      samples[track].push_back(one);
    }
    gst_object_unref(sink);
  }
  fine = fine && !samples[0].empty();
  if (fine && pipeline_ == nullptr) {
    std::map<int, GstCaps*> kinds;
    for (const auto& [track, all] : samples) {
      if (!all.empty()) kinds[track] = gst_sample_get_caps(all.front());
    }
    if (!begin(kinds)) wrong_ = "Saving needs the GStreamer plugins \"good\".";
  }
  if (fine && wrong_.empty()) {
    const GstClockTime first =
        GST_BUFFER_PTS(gst_sample_get_buffer(samples[0].front()));
    const auto start = static_cast<GstClockTime>(at * GST_SECOND);
    for (const auto& [track, all] : samples) {
      const auto stream = streams_.find(track);
      if (stream == streams_.end()) continue;
      for (GstSample* one : all) {
        GstBuffer* buffer = gst_buffer_copy(gst_sample_get_buffer(one));
        GstClockTime time = GST_BUFFER_PTS(buffer) + start;
        // Sound can begin a little before its picture.
        time = time > first ? time - first : 0;
        time = std::max(time, stream->second.last);
        stream->second.last = time + 1;
        GST_BUFFER_PTS(buffer) = time;
        GST_BUFFER_DTS(buffer) = GST_CLOCK_TIME_NONE;
        // Until the next one, which can be in the next file.
        if (track == 0) GST_BUFFER_DURATION(buffer) = GST_CLOCK_TIME_NONE;
        gst_app_src_push_buffer(GST_APP_SRC(stream->second.source), buffer);
      }
    }
  }
  for (const auto& [track, all] : samples) {
    for (GstSample* one : all) gst_sample_unref(one);
  }
  gst_element_set_state(reading, GST_STATE_NULL);
  gst_object_unref(reading);
  return fine;
}

bool Joining::run(const std::vector<Piece>& pieces, std::string* problem) {
  for (const Piece& piece : pieces) {
    // One that cannot be read is a gap, and no reason to lose the others.
    add(piece, piece.from - pieces.front().from);
    if (failed()) break;
    // The writer gets some time, so that not all of it is in memory.
    for (int i = 0; i < 5000 && pipeline_ != nullptr; ++i) {
      guint64 waiting = 0;
      for (const auto& [track, stream] : streams_) {
        waiting += gst_app_src_get_current_level_bytes(GST_APP_SRC(stream.source));
      }
      if (waiting < 32 << 20 || failed()) break;
      g_usleep(2000);
    }
  }
  bool fine = pipeline_ != nullptr && !failed();
  if (fine) {
    for (const auto& [track, stream] : streams_) {
      gst_app_src_end_of_stream(GST_APP_SRC(stream.source));
    }
    GstMessage* message = gst_bus_timed_pop_filtered(
        bus_, 10 * 60 * GST_SECOND,
        static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
    fine = message != nullptr && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
    if (message != nullptr) gst_message_unref(message);
  }
  if (pipeline_ != nullptr) {
    gst_element_set_state(pipeline_, GST_STATE_NULL);
    gst_object_unref(pipeline_);
  }
  if (bus_ != nullptr) gst_object_unref(bus_);
  if (!fine) {
    *problem = pieces.empty() || (pipeline_ == nullptr && wrong_.empty())
                   ? "Nothing was recorded yet."
                   : "The clip could not be saved. " + wrong_;
  }
  return fine;
}

bool join(const std::vector<Piece>& pieces, const std::string& to,
          std::string* problem) {
  // A file that is not whole never has the name of one that is.
  const std::string unfinished = to + ".part";
  bool fine = Joining(unfinished).run(pieces, problem);
  if (fine && std::rename(unfinished.c_str(), to.c_str()) != 0) {
    *problem = "The clip could not be saved in that folder.";
    fine = false;
  }
  if (!fine) unlink(unfinished.c_str());
  return fine;
}

// The files that hold a part of a recording.
std::vector<Piece> between(const std::vector<Piece>& all, double from,
                           double to) {
  std::vector<Piece> part;
  for (const Piece& piece : all) {
    if (piece.to > from && piece.from < to) part.push_back(piece);
  }
  return part;
}

std::vector<Piece> read_index(const std::string& folder) {
  std::vector<Piece> pieces;
  gchar* text = nullptr;
  if (!g_file_get_contents((folder + "/index").c_str(), &text, nullptr, nullptr)) {
    return pieces;
  }
  gchar** lines = g_strsplit(text, "\n", -1);
  g_free(text);
  for (gchar** line = lines; *line != nullptr; ++line) {
    gchar** part = g_strsplit(*line, " ", 5);
    if (g_strv_length(part) >= 4 && std::strcmp(part[0], "piece") == 0 &&
        std::strchr(part[1], '/') == nullptr) {
      Piece piece;
      piece.path = folder + "/" + part[1];
      piece.from = g_ascii_strtod(part[2], nullptr);
      piece.to = g_ascii_strtod(part[3], nullptr);
      if (g_file_test(piece.path.c_str(), G_FILE_TEST_IS_REGULAR)) {
        pieces.push_back(piece);
      }
    }
    g_strfreev(part);
  }
  g_strfreev(lines);
  return pieces;
}

// ---------------------------------------------------------------------------
// The folder of all recordings. Whole sessions stay there until they are deleted
// or need too much room, what was only kept for a moment goes at once.

// The files in a folder that this program can have made there.
std::vector<std::string> own_files(const std::string& folder) {
  std::vector<std::string> files;
  GDir* dir = g_dir_open(folder.c_str(), 0, nullptr);
  if (dir == nullptr) return files;
  while (const gchar* name = g_dir_read_name(dir)) {
    const size_t digits = std::strspn(name, "0123456789");
    if (std::strcmp(name, "index") == 0 ||
        (digits >= 6 && std::strcmp(name + digits, ".mkv") == 0)) {
      files.push_back(folder + "/" + name);
    }
  }
  g_dir_close(dir);
  return files;
}

void remove_recording(const std::string& folder) {
  for (const std::string& file : own_files(folder)) unlink(file.c_str());
  // Fails when there is anything else in it, which then stays.
  rmdir(folder.c_str());
}

// Whoever records into a folder holds its index until the end.
int hold(const std::string& folder, bool make) {
  const int file = open((folder + "/index").c_str(),
                        O_RDWR | O_CLOEXEC | (make ? O_CREAT : 0), 0644);
  if (file < 0) return -1;
  if (flock(file, LOCK_EX | LOCK_NB) == 0) return file;
  close(file);
  return -1;
}

bool make_folder(Options* options) {
  if (g_mkdir_with_parents(options->root.c_str(), 0700) != 0) return false;
  std::vector<std::string> sessions;
  GDir* dir = g_dir_open(options->root.c_str(), 0, nullptr);
  while (const gchar* name = dir != nullptr ? g_dir_read_name(dir) : nullptr) {
    const bool session = g_str_has_prefix(name, "session-");
    if (!session && !g_str_has_prefix(name, "moments-")) continue;
    const std::string folder = options->root + "/" + name;
    if (session) {
      sessions.push_back(folder);
    } else if (const int held = hold(folder, false); held >= 0) {
      // Left by a crash.
      remove_recording(folder);
      close(held);
    }
  }
  if (dir != nullptr) g_dir_close(dir);
  // The names begin with the time, so the oldest is the first one.
  std::sort(sessions.begin(), sessions.end());
  if (options->keep <= 0 && options->room > 0) {
    std::vector<double> sizes;
    double all = 0;
    for (const std::string& session : sessions) {
      double size = 0;
      for (const std::string& file : own_files(session)) {
        struct stat info = {};
        if (stat(file.c_str(), &info) == 0) size += info.st_size / 1e9;
      }
      sizes.push_back(size);
      all += size;
    }
    // The new one gets at least a quarter of the room.
    for (size_t i = 0; i < sessions.size() && all > options->room * .75; ++i) {
      const int held = hold(sessions[i], false);
      if (held < 0) continue;
      remove_recording(sessions[i]);
      close(held);
      all -= sizes[i];
    }
    options->limit = std::max(options->room - all, options->room * .25);
  }
  const std::string id =
      options->game.substr(0, options->game.find(' '));
  options->folder = options->root + (options->keep > 0 ? "/moments-" : "/session-") +
                    std::to_string(g_get_real_time() / G_USEC_PER_SEC) + "-" +
                    (id.empty() || id.find('/') != std::string::npos ? "0" : id);
  if (g_mkdir_with_parents(options->folder.c_str(), 0700) != 0) return false;
  // Held until the program ends.
  return hold(options->folder, true) >= 0;
}

// ---------------------------------------------------------------------------
// The window of the game.

// A buffer the game or the X server draws to. There are a few, which take turns.
struct Shown {
  EGLImageKHR image = EGL_NO_IMAGE_KHR;
  GLuint texture = 0;
  guint64 used = 0;
};

const char* const kCorners =
    "#version 300 es\n"
    "out vec2 at;\n"
    "void main() {\n"
    "  vec2 p = vec2(float((gl_VertexID & 1) << 1), float(gl_VertexID & 2));\n"
    "  at = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";
// Light adds up, the numbers of a picture do not: they are made for the eye.
const char* const kTake =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D game; uniform float share; in vec2 at; out vec4 colour;\n"
    "void main() {\n"
    "  vec3 c = texture(game, at).rgb;\n"
    "  colour = vec4(share > 0.0 ? c * c * share : c, 1.0);\n"
    "}\n";
const char* const kGive =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D game; in vec2 at; out vec4 colour;\n"
    "void main() { colour = vec4(sqrt(texture(game, at).rgb), 1.0); }\n";

class Recording {
 public:
  explicit Recording(const Options& options) : options_(options) {}

  // Everything until it is stopped; the text of a problem, or nothing.
  std::string run();
  bool saved() const { return saved_; }

 private:
  // Capturing, on a thread of its own.
  bool find_window();
  void capture();
  int drain();
  bool wait_for_frame(double until);
  Shown* current();
  void forget(bool all);
  // Drawing, on the thread of the graphics context.
  void draw(const std::function<void()>& what);
  bool prepare();
  void take(float share, bool first);
  void give(bool blurred, double when);
  void place();
  void hand_over();
  void again();
  void let_go();

  // Encoding and storing.
  std::string build();
  GstElement* encoder(const std::string& codec);
  static const char* sound_encoder();
  static GstBusSyncReply on_sync(GstBus* bus, GstMessage* message, gpointer data);
  static gboolean on_message(GstBus* bus, GstMessage* message, gpointer data);
  static void on_line(GObject* source, GAsyncResult* result, gpointer data);
  static gchar* on_location(GstElement* sink, guint id, gpointer data);
  void listen();
  void command(const std::string& line);
  void closed(const std::string& path, double end);
  void save(double seconds, const std::string& file);
  void note(const std::string& line);
  void stop();

  Options options_;
  GMainLoop* loop_ = nullptr;
  std::string problem_;

  xcb_connection_t* x_ = nullptr;
  xcb_window_t window_ = 0;
  guint8 present_ = 0;
  int width_ = 0, height_ = 0;    // Of the window.
  int across_ = 0, down_ = 0;     // Of the video.
  bool resized_ = false, gone_ = false, works_ = false;
  double fps_ = 0;                // What the game draws.
  int counted_ = 0;
  double counted_since_ = 0;
  std::map<ino_t, Shown> shown_;
  guint64 turn_ = 0;
  std::thread thread_;
  std::atomic<bool> stopping_{false};
  std::atomic<bool> remind_{false};  // A file cannot end before a next picture.

  GstGLDisplay* display_ = nullptr;
  GstGLContext* context_ = nullptr;
  GstBufferPool* pool_ = nullptr;
  EGLDisplay egl_ = EGL_NO_DISPLAY;
  PFNEGLCREATEIMAGEKHRPROC create_image_ = nullptr;
  PFNEGLDESTROYIMAGEKHRPROC destroy_image_ = nullptr;
  PFNGLEGLIMAGETARGETTEXTURE2DOESPROC to_texture_ = nullptr;
  GLuint take_ = 0, give_ = 0, compare_ = 0, nothing_ = 0, target_ = 0;
  GLuint differs_ = 0;            // Asks whether a picture is a new one.
  GstBuffer* next_ = nullptr;     // Drawn, but not known to be new yet.
  GstBuffer* before_ = nullptr;   // The last one the encoder got.
  GLuint light_ = 0, light_target_ = 0;
  GLuint differ_ = 0, differ_target_ = 0;
  GLint share_ = -1;

  GstElement* pipeline_ = nullptr;
  GstElement* source_ = nullptr;
  GstElement* files_ = nullptr;
  bool saved_ = false;
  std::vector<GstElement*> heard_;  // The sound, when there is any.
  ProgramSounds programs_;
  double base_ = 0;       // When the recording began.
  double last_ = -1;      // The time of the last picture in it.
  GDataInputStream* input_ = nullptr;

  std::vector<Piece> pieces_;
  std::map<std::string, double> open_;  // When a file began.
  guint64 stored_ = 0;
  std::vector<std::pair<double, std::string>> saves_;  // Waiting for a file.
  std::vector<std::thread> saving_;
  std::atomic<int> busy_{0};
};

// The window that shows the game can lie deep inside the one it was found by.
bool Recording::find_window() {
  x_ = xcb_connect(nullptr, nullptr);
  if (xcb_connection_has_error(x_)) return false;
  const auto* present = xcb_get_extension_data(x_, &xcb_present_id);
  const auto* dri3 = xcb_get_extension_data(x_, &xcb_dri3_id);
  const auto* composite = xcb_get_extension_data(x_, &xcb_composite_id);
  if (!present->present || !dri3->present || !composite->present) return false;
  present_ = present->major_opcode;
  auto* version = xcb_dri3_query_version_reply(
      x_, xcb_dri3_query_version(x_, 1, 2), nullptr);
  const bool recent = version != nullptr &&
                      (version->major_version > 1 || version->minor_version >= 2);
  std::free(version);
  if (!recent) return false;
  std::free(xcb_composite_query_version_reply(
      x_, xcb_composite_query_version(x_, 0, 4), nullptr));
  std::free(xcb_present_query_version_reply(
      x_, xcb_present_query_version(x_, 1, 0), nullptr));
  window_ = options_.window;
  for (int depth = 0; depth < 6; ++depth) {
    auto* tree = xcb_query_tree_reply(x_, xcb_query_tree(x_, window_), nullptr);
    auto* outer = xcb_get_geometry_reply(x_, xcb_get_geometry(x_, window_), nullptr);
    if (tree == nullptr || outer == nullptr) {
      std::free(tree);
      std::free(outer);
      return false;
    }
    xcb_window_t inside = 0;
    const xcb_window_t* children = xcb_query_tree_children(tree);
    for (int i = 0; i < xcb_query_tree_children_length(tree); ++i) {
      auto* state = xcb_get_window_attributes_reply(
          x_, xcb_get_window_attributes(x_, children[i]), nullptr);
      auto* size = xcb_get_geometry_reply(x_, xcb_get_geometry(x_, children[i]),
                                          nullptr);
      if (state != nullptr && size != nullptr &&
          state->map_state == XCB_MAP_STATE_VIEWABLE &&
          state->_class == XCB_WINDOW_CLASS_INPUT_OUTPUT &&
          size->width * 10 >= outer->width * 9 &&
          size->height * 10 >= outer->height * 9) {
        inside = children[i];
      }
      std::free(state);
      std::free(size);
    }
    width_ = outer->width;
    height_ = outer->height;
    std::free(tree);
    std::free(outer);
    if (inside == 0) break;
    window_ = inside;
  }
  const guint32 mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
  xcb_change_window_attributes(x_, window_, XCB_CW_EVENT_MASK, &mask);
  // Only a redirected window has a picture of its own.
  xcb_composite_redirect_window(x_, window_, XCB_COMPOSITE_REDIRECT_AUTOMATIC);
  xcb_present_select_input(x_, xcb_generate_id(x_), window_,
                           XCB_PRESENT_EVENT_MASK_COMPLETE_NOTIFY);
  xcb_flush(x_);
  return width_ > 1 && height_ > 1;
}

// Reads what happened and returns how many pictures the game showed.
int Recording::drain() {
  int frames = 0;
  while (xcb_generic_event_t* event = xcb_poll_for_event(x_)) {
    const int type = event->response_type & 0x7f;
    if (type == XCB_GE_GENERIC) {
      const auto* one =
          reinterpret_cast<xcb_present_complete_notify_event_t*>(event);
      if (one->extension == present_ &&
          one->event_type == XCB_PRESENT_COMPLETE_NOTIFY &&
          one->kind == XCB_PRESENT_COMPLETE_KIND_PIXMAP &&
          one->mode != XCB_PRESENT_COMPLETE_MODE_SKIP) {
        ++frames;
      }
    } else if (type == XCB_CONFIGURE_NOTIFY) {
      const auto* one = reinterpret_cast<xcb_configure_notify_event_t*>(event);
      if (one->window == window_ &&
          (one->width != width_ || one->height != height_)) {
        width_ = one->width;
        height_ = one->height;
        resized_ = true;
      }
    } else if (type == XCB_DESTROY_NOTIFY) {
      if (reinterpret_cast<xcb_destroy_notify_event_t*>(event)->window == window_) {
        gone_ = true;
      }
    }
    std::free(event);
  }
  if (xcb_connection_has_error(x_)) gone_ = true;
  counted_ += frames;
  const double now = seconds_now();
  if (now - counted_since_ >= .5) {
    fps_ = counted_ / (now - counted_since_);
    counted_ = 0;
    counted_since_ = now;
  }
  return frames;
}

// Waits for a new picture; false when there was none until then.
bool Recording::wait_for_frame(double until) {
  for (;;) {
    if (drain() > 0) return true;
    const double rest = until - seconds_now();
    if (rest <= 0 || gone_ || stopping_) return false;
    xcb_flush(x_);
    pollfd wait = {xcb_get_file_descriptor(x_), POLLIN, 0};
    poll(&wait, 1, std::max(1, static_cast<int>(rest * 1000)));
  }
}

void Recording::draw(const std::function<void()>& what) {
  gst_gl_context_thread_add(
      context_,
      +[](GstGLContext*, gpointer data) {
        (*static_cast<const std::function<void()>*>(data))();
      },
      const_cast<std::function<void()>*>(&what));
}

void Recording::forget(bool all) {
  for (auto one = shown_.begin(); one != shown_.end();) {
    if (!all && turn_ - one->second.used < 32) {
      ++one;
      continue;
    }
    glDeleteTextures(1, &one->second.texture);
    destroy_image_(egl_, one->second.image);
    one = shown_.erase(one);
  }
}

// The buffer that is on screen now.
Shown* Recording::current() {
  const xcb_pixmap_t pixmap = xcb_generate_id(x_);
  xcb_composite_name_window_pixmap(x_, window_, pixmap);
  auto* buffers = xcb_dri3_buffers_from_pixmap_reply(
      x_, xcb_dri3_buffers_from_pixmap(x_, pixmap), nullptr);
  xcb_free_pixmap(x_, pixmap);
  if (buffers == nullptr) return nullptr;
  int* files = xcb_dri3_buffers_from_pixmap_reply_fds(x_, buffers);
  const guint32* strides = xcb_dri3_buffers_from_pixmap_strides(buffers);
  const guint32* offsets = xcb_dri3_buffers_from_pixmap_offsets(buffers);
  struct stat file = {};
  Shown* found = nullptr;
  ++turn_;
  if (buffers->nfd > 0 && fstat(files[0], &file) == 0) {
    const auto known = shown_.find(file.st_ino);
    if (known != shown_.end()) {
      found = &known->second;
    } else {
      constexpr EGLint kPlane[4][5] = {
          {EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE0_OFFSET_EXT,
           EGL_DMA_BUF_PLANE0_PITCH_EXT, EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
           EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT},
          {EGL_DMA_BUF_PLANE1_FD_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT,
           EGL_DMA_BUF_PLANE1_PITCH_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
           EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT},
          {EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE2_OFFSET_EXT,
           EGL_DMA_BUF_PLANE2_PITCH_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT,
           EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT},
          {EGL_DMA_BUF_PLANE3_FD_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT,
           EGL_DMA_BUF_PLANE3_PITCH_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT,
           EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT}};
      const guint32 format = buffers->depth == 30   ? 0x30335258   // XR30
                             : buffers->depth == 32 ? 0x34325241   // AR24
                                                    : 0x34325258;  // XR24
      std::vector<EGLint> is = {EGL_WIDTH, buffers->width, EGL_HEIGHT,
                                buffers->height, EGL_LINUX_DRM_FOURCC_EXT,
                                static_cast<EGLint>(format)};
      // Without a known layout the driver has to find it out by itself.
      const bool layout = buffers->modifier != G_GUINT64_CONSTANT(0xffffffffffffff);
      for (int i = 0; i < std::min<int>(buffers->nfd, 4); ++i) {
        is.insert(is.end(), {kPlane[i][0], files[i], kPlane[i][1],
                             static_cast<EGLint>(offsets[i]), kPlane[i][2],
                             static_cast<EGLint>(strides[i])});
        if (layout) {
          is.insert(is.end(),
                    {kPlane[i][3], static_cast<EGLint>(buffers->modifier),
                     kPlane[i][4], static_cast<EGLint>(buffers->modifier >> 32)});
        }
      }
      is.push_back(EGL_NONE);
      Shown made;
      draw([&] {
        made.image = create_image_(egl_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT,
                                   nullptr, is.data());
        if (made.image == EGL_NO_IMAGE_KHR) return;
        glGenTextures(1, &made.texture);
        glBindTexture(GL_TEXTURE_2D, made.texture);
        to_texture_(GL_TEXTURE_2D, made.image);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        forget(false);
      });
      if (made.image != EGL_NO_IMAGE_KHR) {
        found = &(shown_[file.st_ino] = made);
      }
    }
  }
  for (int i = 0; i < buffers->nfd; ++i) close(files[i]);
  std::free(buffers);
  if (found != nullptr) found->used = turn_;
  return found;
}

// Leaves something only where two pictures differ.
const char* const kCompare =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D game, before; in vec2 at; out vec4 colour;\n"
    "void main() {\n"
    "  if (texture(game, at).rgb == texture(before, at).rgb) discard;\n"
    "  colour = vec4(1.0);\n"
    "}\n";

GLuint program(const char* pixels) {
  const GLuint both = glCreateProgram();
  for (const auto& [kind, text] :
       {std::pair<GLenum, const char*>{GL_VERTEX_SHADER, kCorners},
        {GL_FRAGMENT_SHADER, pixels}}) {
    const GLuint one = glCreateShader(kind);
    glShaderSource(one, 1, &text, nullptr);
    glCompileShader(one);
    glAttachShader(both, one);
    glDeleteShader(one);
  }
  glLinkProgram(both);
  GLint fine = 0;
  glGetProgramiv(both, GL_LINK_STATUS, &fine);
  return fine ? both : 0;
}

bool Recording::prepare() {
  bool fine = false;
  draw([&] {
    egl_ = eglGetCurrentDisplay();
    create_image_ = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(
        eglGetProcAddress("eglCreateImageKHR"));
    destroy_image_ = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
        eglGetProcAddress("eglDestroyImageKHR"));
    to_texture_ = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
        eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    if (!create_image_ || !destroy_image_ || !to_texture_) return;
    take_ = program(kTake);
    share_ = glGetUniformLocation(take_, "share");
    glGenVertexArrays(1, &nothing_);
    glGenFramebuffers(1, &target_);
    compare_ = program(kCompare);
    glUseProgram(compare_);
    glUniform1i(glGetUniformLocation(compare_, "before"), 1);
    glGenQueries(1, &differs_);
    fine = take_ != 0 && compare_ != 0;
    glGenRenderbuffers(1, &differ_);
    glBindRenderbuffer(GL_RENDERBUFFER, differ_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_R8, across_, down_);
    glGenFramebuffers(1, &differ_target_);
    glBindFramebuffer(GL_FRAMEBUFFER, differ_target_);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                              GL_RENDERBUFFER, differ_);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (options_.shutter == 0) return;
    give_ = program(kGive);
    glGenTextures(1, &light_);
    glBindTexture(GL_TEXTURE_2D, light_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA16F, across_, down_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &light_target_);
    glBindFramebuffer(GL_FRAMEBUFFER, light_target_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           light_, 0);
    fine = fine && give_ != 0 &&
           glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  });
  return fine;
}

// Adds what is on screen to the light of the picture.
void Recording::take(float share, bool first) {
  Shown* game = current();
  if (game == nullptr) return;
  draw([&] {
    glBindFramebuffer(GL_FRAMEBUFFER, light_target_);
    glViewport(0, 0, across_, down_);
    if (first) {
      glClearColor(0, 0, 0, 0);
      glClear(GL_COLOR_BUFFER_BIT);
    }
    if (resized_) place();
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glUseProgram(take_);
    glUniform1f(share_, share);
    glBindVertexArray(nothing_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, game->texture);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glFlush();
  });
}

GLuint texture_of(GstBuffer* buffer) {
  return gst_gl_memory_get_texture_id(
      reinterpret_cast<GstGLMemory*>(gst_buffer_peek_memory(buffer, 0)));
}

// A window that changed its shape keeps it, with black beside it.
void Recording::place() {
  const double grow = std::min(static_cast<double>(across_) / width_,
                               static_cast<double>(down_) / height_);
  const int w = std::abs(width_ * grow - across_) < 3 ? across_ : width_ * grow;
  const int h = std::abs(height_ * grow - down_) < 3 ? down_ : height_ * grow;
  glViewport((across_ - w) / 2, (down_ - h) / 2, w, h);
}

// Draws the next picture of the video.
void Recording::give(bool blurred, double when) {
  hand_over();
  // An encoder that cannot keep up must not fill the memory.
  if (gst_app_src_get_current_level_buffers(GST_APP_SRC(source_)) >= 3) return;
  Shown* game = blurred ? nullptr : current();
  if (!blurred && game == nullptr) return;
  GstBuffer* buffer = nullptr;
  if (gst_buffer_pool_acquire_buffer(pool_, &buffer, nullptr) != GST_FLOW_OK) return;
  GstMemory* memory = gst_buffer_peek_memory(buffer, 0);
  draw([&] {
    GstMapInfo map;
    if (!gst_memory_map(memory, &map,
                        static_cast<GstMapFlags>(GST_MAP_WRITE | GST_MAP_GL))) {
      return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, target_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           texture_of(buffer), 0);
    glViewport(0, 0, across_, down_);
    glDisable(GL_BLEND);
    glBindVertexArray(nothing_);
    glActiveTexture(GL_TEXTURE0);
    if (blurred) {
      glUseProgram(give_);
      glBindTexture(GL_TEXTURE_2D, light_);
    } else {
      if (resized_) {
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        place();
      }
      glUseProgram(take_);
      glUniform1f(share_, 0);
      glBindTexture(GL_TEXTURE_2D, game->texture);
    }
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (before_ != nullptr) {
      // Nothing is written there: only whether any pixel is left counts.
      glBindFramebuffer(GL_FRAMEBUFFER, differ_target_);
      glViewport(0, 0, across_, down_);
      glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
      glUseProgram(compare_);
      glBindTexture(GL_TEXTURE_2D, texture_of(buffer));
      glActiveTexture(GL_TEXTURE1);
      glBindTexture(GL_TEXTURE_2D, texture_of(before_));
      glBeginQuery(GL_ANY_SAMPLES_PASSED, differs_);
      glDrawArrays(GL_TRIANGLES, 0, 3);
      glEndQuery(GL_ANY_SAMPLES_PASSED);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
      glBindTexture(GL_TEXTURE_2D, 0);
      glActiveTexture(GL_TEXTURE0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glFlush();
    gst_memory_unmap(memory, &map);
  });
  GST_BUFFER_PTS(buffer) =
      static_cast<GstClockTime>(std::max(when - base_, 0.0) * GST_SECOND);
  GST_BUFFER_DTS(buffer) = GST_CLOCK_TIME_NONE;
  next_ = buffer;
}

// Gives the encoder the picture that was drawn last, if it is a new one. That is
// asked one picture later, when the graphics card has long known the answer.
void Recording::hand_over() {
  if (next_ == nullptr) return;
  GLuint differs = 1;
  if (before_ != nullptr) {
    draw([&] { glGetQueryObjectuiv(differs_, GL_QUERY_RESULT, &differs); });
  }
  GstBuffer* buffer = std::exchange(next_, nullptr);
  const double at = static_cast<double>(GST_BUFFER_PTS(buffer)) / GST_SECOND;
  if (!differs || at < last_ + .0005) {
    gst_buffer_unref(buffer);
    return;
  }
  last_ = at;
  gst_buffer_replace(&before_, buffer);
  gst_app_src_push_buffer(GST_APP_SRC(source_), buffer);
}

// A game can stand still for minutes, in a menu for example. Then its picture is
// sent once more every few seconds, or no file would end and a clip of half a
// minute could not begin where it should.
void Recording::again() {
  const double at = seconds_now() - base_;
  const bool asked = remind_.exchange(false);
  if (before_ == nullptr || at - last_ < (asked ? .1 : kStill)) return;
  if (gst_app_src_get_current_level_buffers(GST_APP_SRC(source_)) >= 3) return;
  GstBuffer* buffer = gst_buffer_copy(before_);
  GST_BUFFER_PTS(buffer) = static_cast<GstClockTime>(at * GST_SECOND);
  last_ = at;
  gst_app_src_push_buffer(GST_APP_SRC(source_), buffer);
}

void Recording::let_go() {
  hand_over();
  gst_clear_buffer(&before_);
}

void Recording::capture() {
  const double step = 1.0 / options_.fps;
  const double open = step * options_.shutter / 360;
  double due = seconds_now();
  bool blurring = false;
  counted_since_ = due;
  give(false, due);
  while (!stopping_ && !gone_) {
    // Fewer pictures than that would only give ghosts, not a blur.
    const bool blur = options_.shutter > 0 &&
                      fps_ > options_.fps * (blurring ? 1.7 : 1.95);
    if (blur != blurring) {
      blurring = blur;
      say(blur ? "blur on" : "blur off");
      due = seconds_now() + step;
    }
    if (blurring) {
      sleep_until(due - open);
      int fresh = drain();
      const int samples = std::clamp(
          static_cast<int>(std::ceil(fps_ * open * 2)), 2, kMostSamples);
      for (int i = 0; i < samples; ++i) {
        sleep_until(due - open + open * (i + .5) / samples);
        take(1.0f / samples, i == 0);
        fresh += drain();
      }
      if (fresh > 0) {
        give(true, due - open);
      } else {
        hand_over();
        again();
      }
      due += step;
      // Behind by more than a picture: leave it out instead of hurrying.
      if (seconds_now() > due + step) due = seconds_now() + step;
      continue;
    }
    // A game that is faster than the video is asked at even times, any other
    // one says itself when there is something new.
    const bool faster = fps_ > options_.fps * 1.4;
    sleep_until(faster ? due : due - step / 2);
    if (!wait_for_frame(seconds_now() + .1)) {
      hand_over();
      again();
      continue;
    }
    const double now = seconds_now();
    give(false, now);
    due += step;
    if (now > due) due = now + (faster ? step : step / 2);
  }
  let_go();
  if (gone_ && !stopping_) {
    g_idle_add(+[](gpointer data) -> gboolean {
      static_cast<Recording*>(data)->stop();
      return G_SOURCE_REMOVE;
    }, this);
  }
}

// ---------------------------------------------------------------------------
// Encoding.

GstElement* Recording::encoder(const std::string& codec) {
  const std::string kind = codec == "hevc" ? "h265" : codec;
  // NVIDIA first, then what Mesa has for AMD and Intel.
  for (const std::string& name :
       {"nv" + kind + "enc", "va" + kind + "enc", "va" + kind + "lpenc"}) {
    GstElement* one = gst_element_factory_make(name.c_str(), nullptr);
    if (one == nullptr) continue;
    const int quality = std::clamp(options_.quality, 1, 3);
    if (name[0] == 'n') {
      const int level = (kind == "av1" ? 38 : 29) - 4 * (quality - 1);
      gst_util_set_object_arg(G_OBJECT(one), "preset", "p2");
      gst_util_set_object_arg(G_OBJECT(one), "tune", "low-latency");
      // Named differently in the newer elements.
      for (const char* rate : {"rc-mode", "rate-control"}) {
        if (g_object_class_find_property(G_OBJECT_GET_CLASS(one), rate)) {
          gst_util_set_object_arg(G_OBJECT(one), rate, "vbr");
        }
      }
      g_object_set(one, "const-quality", static_cast<double>(level),
                   "bitrate", 0, "max-bitrate", 80000, "gop-size",
                   options_.fps * 2, nullptr);
      if (g_object_class_find_property(G_OBJECT_GET_CLASS(one), "zerolatency")) {
        g_object_set(one, "zerolatency", TRUE, nullptr);
      }
    } else {
      const int level = kind == "av1" ? 130 - 25 * (quality - 1)
                                      : 28 - 4 * (quality - 1);
      gst_util_set_object_arg(G_OBJECT(one), "rate-control", "cqp");
      for (const char* which : {"qpi", "qpp"}) {
        if (g_object_class_find_property(G_OBJECT_GET_CLASS(one), which)) {
          g_object_set(one, which, level, nullptr);
        }
      }
      g_object_set(one, "key-int-max", options_.fps * 2, "target-usage", 6,
                   nullptr);
    }
    return one;
  }
  return nullptr;
}

const char* Recording::sound_encoder() {
  for (const char* one : {"opusenc bitrate=160000", "fdkaacenc bitrate=192000",
                          "avenc_aac bitrate=192000"}) {
    const std::string name(one, std::strcspn(one, " "));
    if (GstElementFactory* found = gst_element_factory_find(name.c_str())) {
      gst_object_unref(found);
      return one;
    }
  }
  return "opusenc";
}

std::string Recording::build() {
  const double shrink = options_.height > 0 && height_ > options_.height
                            ? static_cast<double>(options_.height) / height_
                            : 1;
  across_ = static_cast<int>(width_ * shrink) & ~1;
  down_ = static_cast<int>(height_ * shrink) & ~1;

  g_setenv("GST_GL_WINDOW", "surfaceless", FALSE);
  GstGLDisplayEGL* egl = gst_gl_display_egl_new_surfaceless();
  if (egl == nullptr) return "This graphics driver cannot record games.";
  display_ = GST_GL_DISPLAY(egl);
  gst_gl_display_filter_gl_api(display_, GST_GL_API_GLES2);
  GError* error = nullptr;
  context_ = gst_gl_context_new(display_);
  if (!gst_gl_context_create(context_, nullptr, &error)) {
    g_clear_error(&error);
    return "This graphics driver cannot record games.";
  }
  if (!prepare()) return "This graphics driver cannot record games.";

  GstElement* encode = encoder(options_.codec);
  if (encode == nullptr) return "no encoder";
  const bool cuda = g_str_has_prefix(
      GST_OBJECT_NAME(gst_element_get_factory(encode)), "nv");
  const std::string parser = options_.codec == "av1"    ? "av1parse"
                             : options_.codec == "hevc" ? "h265parse"
                                                        : "h264parse";
  pipeline_ = gst_pipeline_new(nullptr);
  gst_pipeline_use_clock(GST_PIPELINE(pipeline_), gst_system_clock_obtain());
  source_ = gst_element_factory_make("appsrc", nullptr);
  files_ = gst_element_factory_make("splitmuxsink", nullptr);
  GstElement* parse = gst_element_factory_make(parser.c_str(), nullptr);
  GstElement* queue = gst_element_factory_make("queue", nullptr);
  GstElement* mux = gst_element_factory_make("matroskamux", nullptr);
  // Its clock ticks once a millisecond otherwise, too seldom for smooth motion.
  if (mux != nullptr) {
    g_object_set(mux, "timecodescale", static_cast<gint64>(100000), nullptr);
  }
  if (source_ == nullptr || files_ == nullptr || parse == nullptr || mux == nullptr) {
    return "Recording needs the GStreamer plugins \"good\" and \"bad\".";
  }
  GstCaps* caps = gst_caps_new_simple(
      "video/x-raw", "format", G_TYPE_STRING, cuda ? "RGBA" : "RGBx", "width",
      G_TYPE_INT, across_, "height", G_TYPE_INT, down_, "framerate", GST_TYPE_FRACTION, options_.fps, 1,
      "texture-target", G_TYPE_STRING, "2D", nullptr);
  gst_caps_set_features(caps, 0, gst_caps_features_new("memory:GLMemory", nullptr));
  pool_ = gst_gl_buffer_pool_new(context_);
  GstVideoInfo info;
  gst_video_info_from_caps(&info, caps);
  GstStructure* config = gst_buffer_pool_get_config(pool_);
  gst_buffer_pool_config_set_params(config, caps, info.size, 2, 8);
  gst_buffer_pool_set_config(pool_, config);
  gst_buffer_pool_set_active(pool_, TRUE);
  g_object_set(source_, "caps", caps, "format", GST_FORMAT_TIME, "is-live", TRUE,
               "do-timestamp", FALSE, "block", FALSE, "max-buffers",
               static_cast<guint64>(4), nullptr);
  gst_caps_unref(caps);
  g_object_set(files_, "muxer", mux, "max-size-time",
               static_cast<guint64>(kFileSeconds * GST_SECOND),
               "send-keyframe-requests", TRUE, nullptr);
  g_signal_connect(files_, "format-location", G_CALLBACK(on_location), this);
  g_object_set(queue, "max-size-time", static_cast<guint64>(3 * GST_SECOND),
               "max-size-buffers", 0, "max-size-bytes", 0, nullptr);
  gst_bin_add_many(GST_BIN(pipeline_), source_, encode, parse, queue, files_,
                   nullptr);
  bool linked;
  if (cuda) {
    linked = gst_element_link(source_, encode);
  } else {
    // Stays on the graphics card as well, only that VA-API has to see it.
    GError* wrong = nullptr;
    GstElement* convert = gst_parse_bin_from_description(
        "gldownload ! vapostproc ! "
        "capsfilter caps=\"video/x-raw(memory:VAMemory),format=NV12\"",
        TRUE, &wrong);
    g_clear_error(&wrong);
    if (convert == nullptr) return "no encoder";
    gst_bin_add(GST_BIN(pipeline_), convert);
    linked = gst_element_link_many(source_, convert, encode, nullptr);
  }
  linked = linked && gst_element_link_many(encode, parse, queue, nullptr) &&
           gst_element_link_pads(queue, "src", files_, "video");
  if (!linked) return "no encoder";

  const size_t together = options_.tracks ? 1 : options_.sounds.size();
  for (size_t from = 0; from < options_.sounds.size(); from += together) {
    std::string sound;
    for (size_t i = from; i < from + together; ++i) {
      sound += options_.sounds[i].program ? "appsrc name=sound"
                                          : "pulsesrc provide-clock=false name=sound";
      sound += std::to_string(i) +
               " ! audioconvert ! audioresample ! "
               "audio/x-raw,rate=48000,channels=2 ! ";
      if (together > 1) sound += "mix. ";
    }
    if (together > 1) sound += "audiomixer name=mix ! ";
    sound += std::string("queue ! ") + sound_encoder();
    GstElement* bin = gst_parse_bin_from_description(sound.c_str(), TRUE, &error);
    if (bin == nullptr) {
      say("silent");
      g_clear_error(&error);
      continue;
    }
    for (size_t i = from; i < from + together; ++i) {
      const std::string name = "sound" + std::to_string(i);
      GstElement* one = gst_bin_get_by_name(GST_BIN(bin), name.c_str());
      if (options_.sounds[i].program) {
        programs_.add(options_.sounds[i].name, one);
      } else {
        g_object_set(one, "device", options_.sounds[i].name.c_str(), "client-name",
                     "Tintcade", nullptr);
      }
      gst_object_unref(one);
    }
    gst_bin_add(GST_BIN(pipeline_), bin);
    heard_.push_back(bin);
    gst_element_link_pads(bin, "src", files_, "audio_%u");
  }
  GstBus* bus = gst_element_get_bus(pipeline_);
  gst_bus_set_sync_handler(bus, on_sync, this, nullptr);
  gst_bus_add_watch(bus, on_message, this);
  gst_object_unref(bus);
  return "";
}

// The encoder asks which graphics context the pictures come from.
GstBusSyncReply Recording::on_sync(GstBus*, GstMessage* message, gpointer data) {
  auto* self = static_cast<Recording*>(data);
  if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
    // The first one says what is wrong, others only follow from it.
    static std::mutex lock;
    const std::lock_guard<std::mutex> held(lock);
    if (!self->problem_.empty()) return GST_BUS_PASS;
    GError* error = nullptr;
    gst_message_parse_error(message, &error, nullptr);
    self->problem_ =
        std::any_of(self->heard_.begin(), self->heard_.end(),
                    [message](GstElement* bin) {
                      return gst_object_has_as_ancestor(GST_MESSAGE_SRC(message),
                                                        GST_OBJECT(bin));
                    })
            ? "sound"
            : error->message;
    g_clear_error(&error);
  }
  if (GST_MESSAGE_TYPE(message) != GST_MESSAGE_NEED_CONTEXT) return GST_BUS_PASS;
  const gchar* type = nullptr;
  gst_message_parse_context_type(message, &type);
  GstContext* answer = nullptr;
  if (g_strcmp0(type, GST_GL_DISPLAY_CONTEXT_TYPE) == 0) {
    answer = gst_context_new(GST_GL_DISPLAY_CONTEXT_TYPE, TRUE);
    gst_context_set_gl_display(answer, self->display_);
  } else if (g_strcmp0(type, "gst.gl.app_context") == 0) {
    answer = gst_context_new("gst.gl.app_context", TRUE);
    gst_structure_set(gst_context_writable_structure(answer), "context",
                      GST_TYPE_GL_CONTEXT, self->context_, nullptr);
  }
  if (answer != nullptr) {
    gst_element_set_context(GST_ELEMENT(GST_MESSAGE_SRC(message)), answer);
    gst_context_unref(answer);
  }
  return GST_BUS_PASS;
}

gchar* Recording::on_location(GstElement*, guint id, gpointer data) {
  char name[32];
  std::snprintf(name, sizeof name, "%06u.mkv", id);
  return g_build_filename(static_cast<Recording*>(data)->options_.folder.c_str(),
                          name, nullptr);
}

void Recording::note(const std::string& line) {
  FILE* index = std::fopen((options_.folder + "/index").c_str(), "a");
  if (index == nullptr) return;
  std::fprintf(index, "%s\n", line.c_str());
  std::fclose(index);
}

// A file of the recording is whole.
void Recording::closed(const std::string& path, double end) {
  Piece piece;
  piece.path = path;
  piece.from = open_.count(path) ? open_[path] : 0;
  piece.to = end;
  open_.erase(path);
  struct stat file = {};
  if (stat(path.c_str(), &file) == 0) piece.size = file.st_size;
  stored_ += piece.size;
  pieces_.push_back(piece);
  gchar* name = g_path_get_basename(path.c_str());
  char times[96];
  char from[G_ASCII_DTOSTR_BUF_SIZE], to[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(from, sizeof from, "%.3f", piece.from);
  g_ascii_formatd(to, sizeof to, "%.3f", piece.to);
  std::snprintf(times, sizeof times, " %s %s", from, to);
  note(std::string("piece ") + name + times);
  g_free(name);
  for (const auto& [seconds, file] : std::exchange(saves_, {})) {
    save(seconds, file);
  }
  // Nothing is thrown away while it could be part of a clip that is saved.
  if (busy_ > 0) return;
  size_t old = 0;
  while (old + 1 < pieces_.size() &&
         ((options_.keep > 0 && pieces_[old].to < end - options_.keep - 1) ||
          stored_ > options_.limit * 1e9)) {
    unlink(pieces_[old].path.c_str());
    stored_ -= pieces_[old].size;
    ++old;
  }
  pieces_.erase(pieces_.begin(), pieces_.begin() + old);
}

void Recording::save(double seconds, const std::string& file) {
  const double end = pieces_.empty() ? 0 : pieces_.back().to;
  const auto part = between(pieces_, seconds > 0 ? end - seconds : -1, end);
  ++busy_;
  saving_.emplace_back([this, part, file] {
    setpriority(PRIO_PROCESS, gettid(), 15);
    std::string problem;
    if (join(part, file, &problem)) {
      say("saved " + file);
    } else {
      say("failed " + problem);
    }
    --busy_;
  });
}

gboolean Recording::on_message(GstBus*, GstMessage* message, gpointer data) {
  auto* self = static_cast<Recording*>(data);
  if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ELEMENT) {
    const GstStructure* what = gst_message_get_structure(message);
    GstClockTime time = 0;
    const gchar* path = gst_structure_get_string(what, "location");
    gst_structure_get_clock_time(what, "running-time", &time);
    const double at = static_cast<double>(time) / GST_SECOND;
    if (path == nullptr) return G_SOURCE_CONTINUE;
    if (gst_structure_has_name(what, "splitmuxsink-fragment-opened")) {
      self->open_[path] = at;
      // Only now it is known that the encoder can do it.
      if (!self->works_) {
        self->works_ = true;
        say("started " + std::to_string(self->across_) + "x" +
            std::to_string(self->down_) + " " + self->options_.codec);
      }
    } else if (gst_structure_has_name(what, "splitmuxsink-fragment-closed")) {
      self->closed(path, at);
    }
  } else if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
    g_main_loop_quit(self->loop_);
  } else if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS) {
    g_main_loop_quit(self->loop_);
  }
  return G_SOURCE_CONTINUE;
}

void Recording::command(const std::string& line) {
  if (line.rfind("save ", 0) == 0) {
    char* rest = nullptr;
    const double seconds = g_ascii_strtod(line.c_str() + 5, &rest);
    while (*rest == ' ') ++rest;
    if (*rest != '/') return;
    // The last moments are still in an open file.
    saves_.emplace_back(seconds, rest);
    g_signal_emit_by_name(files_, "split-now");
    remind_ = true;
  } else if (line.rfind("mark ", 0) == 0) {
    char at[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_formatd(at, sizeof at, "%.3f", seconds_now() - base_);
    note(std::string("mark ") + at + " " + line.substr(5));
  } else if (line == "stop") {
    stop();
  }
}

void Recording::on_line(GObject* source, GAsyncResult* result, gpointer data) {
  gchar* line = g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(source),
                                                     result, nullptr, nullptr);
  auto* self = static_cast<Recording*>(data);
  // Whoever started this is gone.
  if (line == nullptr) return self->stop();
  self->command(line);
  g_free(line);
  self->listen();
}

void Recording::listen() {
  g_data_input_stream_read_line_async(input_, G_PRIORITY_DEFAULT, nullptr,
                                      on_line, this);
}

void Recording::stop() {
  if (stopping_.exchange(true)) return;
  if (thread_.joinable()) thread_.join();
  gst_app_src_end_of_stream(GST_APP_SRC(source_));
  gst_element_send_event(pipeline_, gst_event_new_eos());
  // Should the encoder hang, what is on the disk is enough.
  g_timeout_add_seconds(4, +[](gpointer data) -> gboolean {
    g_main_loop_quit(static_cast<GMainLoop*>(data));
    return G_SOURCE_REMOVE;
  }, loop_);
}

std::string Recording::run() {
  if (!find_window()) return "This game cannot be recorded by its window.";
  if (g_mkdir_with_parents(options_.folder.c_str(), 0755) != 0) {
    return "Could not create the folder for recordings.";
  }
  loop_ = g_main_loop_new(nullptr, FALSE);
  const std::string wrong = build();
  if (!wrong.empty()) return wrong;
  // A window whose picture cannot be read is found out before anything starts.
  if (current() == nullptr) return "This game cannot be recorded by its window.";
  if (gst_element_set_state(pipeline_, GST_STATE_PLAYING) ==
      GST_STATE_CHANGE_FAILURE) {
    gst_element_set_state(pipeline_, GST_STATE_NULL);
    return problem_.empty() ? "no encoder" : problem_;
  }
  programs_.start();
  base_ = static_cast<double>(gst_element_get_base_time(pipeline_)) / GST_SECOND;
  if (base_ <= 0) base_ = seconds_now();
  if (!options_.game.empty()) note("game " + options_.game);
  note("video " + std::to_string(across_) + " " + std::to_string(down_) + " " +
       options_.codec);
  GInputStream* keys = g_unix_input_stream_new(STDIN_FILENO, FALSE);
  input_ = g_data_input_stream_new(keys);
  g_object_unref(keys);
  listen();
  const auto quit = +[](gpointer data) -> gboolean {
    static_cast<Recording*>(data)->stop();
    return G_SOURCE_CONTINUE;
  };
  g_unix_signal_add(SIGINT, quit, this);
  g_unix_signal_add(SIGTERM, quit, this);
  g_timeout_add_seconds(6, +[](gpointer data) -> gboolean {
    auto* self = static_cast<Recording*>(data);
    if (!self->works_ && !self->stopping_) {
      if (self->problem_.empty()) self->problem_ = "no encoder";
      g_main_loop_quit(self->loop_);
    }
    return G_SOURCE_REMOVE;
  }, this);
  thread_ = std::thread([this] { capture(); });
  g_main_loop_run(loop_);
  stopping_ = true;
  if (thread_.joinable()) thread_.join();
  gst_element_set_state(pipeline_, GST_STATE_NULL);
  for (std::thread& one : saving_) one.join();
  if (!options_.save.empty() && !pieces_.empty()) {
    std::string wrong;
    saved_ = join(pieces_, options_.save, &wrong);
    say(saved_ ? "saved " + options_.save : "failed " + wrong);
  }
  return problem_;
}

bool number(const char* text, double least, double most, double* value) {
  char* end = nullptr;
  *value = g_ascii_strtod(text, &end);
  return end != text && *end == 0 && *value >= least && *value <= most;
}

int cut(int count, char** words) {
  double from = 0, to = 0;
  if (count != 6 || !number(words[3], 0, 1e9, &from) ||
      !number(words[4], 0, 1e9, &to)) {
    return 2;
  }
  std::string problem;
  if (!join(between(read_index(words[2]), from, to), words[5], &problem)) {
    say("failed " + problem);
    return 1;
  }
  say(std::string("saved ") + words[5]);
  return 0;
}

}  // namespace

int main(int count, char** words) {
  std::signal(SIGPIPE, SIG_IGN);
  // Keeps CUDA from raising the clocks of the graphics card.
  g_setenv("CUDA_DISABLE_PERF_BOOST", "1", FALSE);
  gst_init(nullptr, nullptr);
  if (count > 1 && std::strcmp(words[1], "--cut") == 0) return cut(count, words);
  prctl(PR_SET_PDEATHSIG, SIGTERM);
  Options options;
  for (int i = 1; i + 1 < count; i += 2) {
    const std::string name = words[i];
    const char* value = words[i + 1];
    double amount = 0;
    if (name == "--window") {
      options.window = std::strtoul(value, nullptr, 0);
    } else if (name == "--folder") {
      options.folder = value;
    } else if (name == "--root") {
      options.root = value;
    } else if (name == "--game") {
      options.game = value;
    } else if (name == "--codec") {
      options.codec = value;
    } else if (name == "--sound") {
      options.sounds.push_back({false, value});
    } else if (name == "--program") {
      options.sounds.push_back({true, value});
    } else if (name == "--tracks") {
      options.tracks = std::strcmp(value, "1") == 0;
    } else if (name == "--save") {
      options.save = value;
    } else if (!number(value, 0, 1e6, &amount)) {
      return 2;
    } else if (name == "--fps") {
      options.fps = std::clamp(static_cast<int>(amount), 10, 240);
    } else if (name == "--shutter") {
      options.shutter = std::clamp(static_cast<int>(amount), 0, 360);
    } else if (name == "--height") {
      options.height = static_cast<int>(amount);
    } else if (name == "--quality") {
      options.quality = static_cast<int>(amount);
    } else if (name == "--keep") {
      options.keep = amount;
    } else if (name == "--limit") {
      options.limit = std::max(.1, amount);
    } else if (name == "--room") {
      options.room = amount;
    } else {
      return 2;
    }
  }
  if (!options.root.empty() && !make_folder(&options)) {
    say("failed Could not create the folder for recordings.");
    return 1;
  }
  if (options.window == 0 || options.folder.empty() || options.folder[0] != '/' ||
      (options.codec != "h264" && options.codec != "hevc" &&
       options.codec != "av1")) {
    return 2;
  }
  // The driver keeps threads that do not end by themselves.
  Recording first(options);
  std::string problem = first.run();
  bool whole = first.saved();
  if (problem == "sound") {
    // A silent recording is better than none.
    say("silent");
    options.sounds.clear();
    if (whole) options.save.insert(options.save.rfind('.'), " 2");
    auto* second = new Recording(options);
    problem = second->run();
    whole = second->saved();
  }
  if (!options.root.empty() && (options.keep > 0 || whole ||
                                (options.save.empty() && !problem.empty()))) {
    remove_recording(options.folder);
  }
  if (!problem.empty()) say("failed " + problem);
  say("stopped");
  std::fflush(stdout);
  _exit(problem.empty() ? 0 : 1);
}
