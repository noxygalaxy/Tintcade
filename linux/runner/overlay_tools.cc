#include "overlay_tools.h"

#include <dirent.h>
#include <json-glib/json-glib.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

#include "overlay_widgets.h"
#include "sound_name.h"

// ---------------------------------------------------------------------------
// Sound.

SoundMixer::SoundMixer(std::function<void()> changed)
    : changed_(std::move(changed)), cancel_(g_cancellable_new()) {}

SoundMixer::~SoundMixer() {
  g_cancellable_cancel(cancel_);
  g_object_unref(cancel_);
}

bool SoundMixer::installed() {
  gchar* path = g_find_program_in_path("pactl");
  const bool found = path != nullptr;
  g_free(path);
  return found;
}

void SoundMixer::run(const std::vector<std::string>& arguments, Answer answer) {
  std::vector<const gchar*> argv = {"pactl"};
  for (const std::string& argument : arguments) argv.push_back(argument.c_str());
  argv.push_back(nullptr);
  GSubprocessLauncher* launcher = g_subprocess_launcher_new(
      static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                    G_SUBPROCESS_FLAGS_STDERR_SILENCE));
  // Numbers and words are otherwise written the way the user's country does.
  g_subprocess_launcher_setenv(launcher, "LC_ALL", "C.UTF-8", TRUE);
  GSubprocess* process = g_subprocess_launcher_spawnv(launcher, argv.data(), nullptr);
  g_object_unref(launcher);
  if (process == nullptr) {
    answer("");
    return;
  }
  g_subprocess_communicate_utf8_async(
      process, nullptr, cancel_,
      [](GObject* source, GAsyncResult* result, gpointer data) {
        auto* answer = static_cast<Answer*>(data);
        gchar* text = nullptr;
        GError* error = nullptr;
        g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &text,
                                             nullptr, &error);
        // The mixer is gone then.
        if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
          (*answer)(text != nullptr ? text : "");
        }
        g_clear_error(&error);
        g_free(text);
        delete answer;
      },
      new Answer(std::move(answer)));
  g_object_unref(process);
}

void SoundMixer::update() {
  if (waiting_ > 0) return;
  waiting_ = 3;
  const gint64 started = g_get_monotonic_time();
  // What was read before a change would move the slider back.
  const auto done = [this, started](const std::function<void()>& read) {
    if (sending_ == 0 && wanted_.empty() && sent_ < started) read();
    if (--waiting_ == 0) changed_();
  };
  run({"-f", "json", "list", "sink-inputs"}, [this, done](const std::string& text) {
    done([&] { read_apps(text); });
  });
  run({"get-sink-volume", "@DEFAULT_SINK@"}, [this, done](const std::string& text) {
    done([&] {
      // "Volume: front-left: 29491 /  45% / -20.81 dB, ..."
      const size_t end = text.find('%');
      if (end == std::string::npos) {
        volume = -1;
        return;
      }
      const size_t start = text.rfind(' ', end);
      volume = std::atoi(text.c_str() + (start == std::string::npos ? 0 : start));
    });
  });
  run({"get-sink-mute", "@DEFAULT_SINK@"}, [this, done](const std::string& text) {
    done([&] { muted = text.find("yes") != std::string::npos; });
  });
}

static std::string text_of(JsonObject* object, const char* key) {
  JsonNode* node = object != nullptr ? json_object_get_member(object, key) : nullptr;
  if (node == nullptr || !JSON_NODE_HOLDS_VALUE(node) ||
      json_node_get_value_type(node) != G_TYPE_STRING) {
    return "";
  }
  return json_node_get_string(node);
}

static JsonObject* object_of(JsonObject* object, const char* key) {
  JsonNode* node = object != nullptr ? json_object_get_member(object, key) : nullptr;
  return node != nullptr && JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node)
                                                         : nullptr;
}

// Browsers and the programs made from them name their engine instead of
// themselves.
static std::string sound_name(JsonObject* properties) {
  const std::string name = sound_name_of(
      text_of(properties, "application.name"),
      text_of(properties, "application.process.binary"),
      text_of(properties, "media.name"));
  return name.empty() ? tr("Unknown program") : name;
}

void SoundMixer::read_apps(const std::string& text) {
  JsonParser* parser = json_parser_new();
  JsonNode* root =
      !text.empty() && json_parser_load_from_data(parser, text.c_str(), -1, nullptr)
          ? json_parser_get_root(parser)
          : nullptr;
  failed = root == nullptr || !JSON_NODE_HOLDS_ARRAY(root);
  known = true;
  apps.clear();
  JsonArray* list = failed ? nullptr : json_node_get_array(root);
  for (guint i = 0; list != nullptr && i < json_array_get_length(list); ++i) {
    JsonNode* node = json_array_get_element(list, i);
    if (!JSON_NODE_HOLDS_OBJECT(node)) continue;
    JsonObject* stream = json_node_get_object(node);
    if (!json_object_has_member(stream, "index")) continue;
    int loudest = 0;
    if (JsonObject* channels = object_of(stream, "volume")) {
      GList* names = json_object_get_members(channels);
      for (GList* item = names; item != nullptr; item = item->next) {
        JsonObject* channel =
            object_of(channels, static_cast<const char*>(item->data));
        loudest = std::max(loudest,
                           std::atoi(text_of(channel, "value_percent").c_str()));
      }
      g_list_free(names);
    }
    const bool muted = json_object_has_member(stream, "mute") &&
                       json_object_get_boolean_member(stream, "mute");
    const int index = static_cast<int>(json_object_get_int_member(stream, "index"));
    const std::string name = sound_name(object_of(stream, "properties"));
    const auto app = std::find_if(apps.begin(), apps.end(), [&](const AppSound& app) {
      return app.name == name;
    });
    if (app == apps.end()) {
      apps.push_back({name, {index}, loudest, muted});
      continue;
    }
    app->streams.push_back(index);
    app->volume = std::max(app->volume, loudest);
    app->muted = app->muted && muted;
  }
  std::sort(apps.begin(), apps.end(), [](const AppSound& a, const AppSound& b) {
    return fold_case(a.name) < fold_case(b.name);
  });
  g_object_unref(parser);
}

std::vector<std::string> SoundMixer::targets(const std::string& name) const {
  if (name.empty()) return {"@DEFAULT_SINK@"};
  std::vector<std::string> out;
  for (const AppSound& app : apps) {
    if (app.name != name) continue;
    for (const int stream : app.streams) out.push_back(std::to_string(stream));
  }
  return out;
}

void SoundMixer::set_volume(const std::string& name, int percent) {
  percent = std::clamp(percent, 0, 100);
  if (name.empty()) {
    volume = percent;
  } else {
    for (AppSound& app : apps) {
      if (app.name == name) app.volume = percent;
    }
  }
  wanted_[name] = percent;
  send();
}

void SoundMixer::send() {
  if (sending_ > 0 || wanted_.empty()) return;
  const auto [name, percent] = *wanted_.begin();
  wanted_.erase(wanted_.begin());
  const char* command = name.empty() ? "set-sink-volume" : "set-sink-input-volume";
  const std::vector<std::string> ids = targets(name);
  sending_ = static_cast<int>(ids.size());
  if (ids.empty()) send();
  for (const std::string& id : ids) {
    run({command, id, std::to_string(percent) + "%"}, [this](const std::string&) {
      sent_ = g_get_monotonic_time();
      if (--sending_ == 0) send();
    });
  }
}

void SoundMixer::set_muted(const std::string& name, bool value) {
  if (name.empty()) {
    muted = value;
  } else {
    for (AppSound& app : apps) {
      if (app.name == name) app.muted = value;
    }
  }
  const char* command = name.empty() ? "set-sink-mute" : "set-sink-input-mute";
  for (const std::string& id : targets(name)) {
    run({command, id, value ? "1" : "0"},
        [this](const std::string&) { sent_ = g_get_monotonic_time(); });
  }
  changed_();
}

// ---------------------------------------------------------------------------
// Performance.

namespace {
constexpr char kPowerName[] = "org.freedesktop.UPower.PowerProfiles";
constexpr char kPowerPath[] = "/org/freedesktop/UPower/PowerProfiles";
constexpr size_t kReadings = 8;
constexpr size_t kFewest = 3;
}  // namespace

PerformanceHelper::PerformanceHelper(std::function<void()> changed)
    : changed_(std::move(changed)), cancel_(g_cancellable_new()) {}

PerformanceHelper::~PerformanceHelper() {
  g_cancellable_cancel(cancel_);
  g_object_unref(cancel_);
  // The profile goes back by itself when the connection closes.
  g_clear_object(&bus_);
}

void PerformanceHelper::power_call(const char* interface, const char* method,
                                   GVariant* arguments,
                                   std::function<void(GVariant*)> answer) {
  if (bus_ == nullptr) bus_ = g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, nullptr);
  if (bus_ == nullptr) {
    g_variant_unref(g_variant_ref_sink(arguments));
    return;
  }
  using Done = std::function<void(GVariant*)>;
  g_dbus_connection_call(
      bus_, kPowerName, kPowerPath, interface, method, arguments, nullptr,
      G_DBUS_CALL_FLAGS_NONE, 3000, cancel_,
      [](GObject* source, GAsyncResult* result, gpointer data) {
        auto* done = static_cast<Done*>(data);
        GError* error = nullptr;
        GVariant* value =
            g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
        if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) (*done)(value);
        g_clear_error(&error);
        if (value != nullptr) g_variant_unref(value);
        delete done;
      },
      new Done(std::move(answer)));
}

void PerformanceHelper::read_power() {
  power_call("org.freedesktop.DBus.Properties", "GetAll",
             g_variant_new("(s)", kPowerName), [this](GVariant* value) {
               power_.clear();
               power_offered_ = false;
               if (value == nullptr) return;
               GVariant* all = g_variant_get_child_value(value, 0);
               const gchar* active = nullptr;
               if (g_variant_lookup(all, "ActiveProfile", "&s", &active)) {
                 power_ = active;
               }
               GVariant* profiles = g_variant_lookup_value(
                   all, "Profiles", G_VARIANT_TYPE("aa{sv}"));
               for (gsize i = 0;
                    profiles != nullptr && i < g_variant_n_children(profiles); ++i) {
                 GVariant* profile = g_variant_get_child_value(profiles, i);
                 const gchar* name = nullptr;
                 if (g_variant_lookup(profile, "Profile", "&s", &name) &&
                     std::strcmp(name, "performance") == 0) {
                   power_offered_ = true;
                 }
                 g_variant_unref(profile);
               }
               if (profiles != nullptr) g_variant_unref(profiles);
               g_variant_unref(all);
               changed_();
             });
}

void PerformanceHelper::toggle_power() {
  if (hold_ != 0) {
    power_call(kPowerName, "ReleaseProfile", g_variant_new("(u)", hold_),
               [this](GVariant*) { read_power(); });
    hold_ = 0;
    return;
  }
  if (power_busy_) return;
  power_busy_ = true;
  power_call(kPowerName, "HoldProfile",
             g_variant_new("(sss)", "performance", "Playing a game", "Tintcade"),
             [this](GVariant* value) {
               power_busy_ = false;
               if (value != nullptr) g_variant_get(value, "(u)", &hold_);
               read_power();
             });
}

// The programs that hold the most memory, all of their processes together.
void PerformanceHelper::read_programs() {
  std::map<std::string, double> sizes;
  DIR* dir = opendir("/proc");
  if (dir == nullptr) return;
  while (const dirent* entry = readdir(dir)) {
    if (!g_ascii_isdigit(entry->d_name[0])) continue;
    const std::string folder = std::string("/proc/") + entry->d_name;
    std::ifstream status(folder + "/status");
    std::string line;
    char name[64] = "";
    double kilobytes = 0;
    while (std::getline(status, line)) {
      std::sscanf(line.c_str(), "Name: %63[^\n]", name);
      // Without what it shares with others, which would be counted again.
      if (std::sscanf(line.c_str(), "RssAnon: %lf", &kilobytes) == 1) break;
    }
    if (kilobytes < 1024) continue;
    // Helpers have names of their own, but share the file they were started from.
    std::string program = name;
    char target[4096];
    const ssize_t length =
        readlink((folder + "/exe").c_str(), target, sizeof(target) - 1);
    if (length > 0) {
      target[length] = '\0';
      const char* slash = std::strrchr(target, '/');
      const std::string file = slash != nullptr ? slash + 1 : target;
      // Every Windows program is started from the same file.
      if (file.find("wine") == std::string::npos &&
          file.rfind("python", 0) != 0 && file != "electron") {
        program = file.substr(0, file.find(" (deleted)"));
      }
    }
    sizes[program] += kilobytes / 1024 / 1024;
  }
  closedir(dir);
  largest_.assign(sizes.begin(), sizes.end());
  std::sort(largest_.begin(), largest_.end(),
            [](const auto& a, const auto& b) { return a.second > b.second; });
  if (largest_.size() > 3) largest_.resize(3);
}

void PerformanceHelper::sample(const SystemMonitor& system, int fps, double refresh) {
  if (readings_.size() >= kReadings) readings_.erase(readings_.begin());
  readings_.push_back({fps, system.cpu, system.core, system.gpu});
  refresh_ = refresh;
  memory_ = system.memory;
  temperature_ = system.temperature;
  temperature_of_ = system.temperature_of;
  if (ticks_++ % 5 == 0) {
    read_programs();
    read_power();
  }
}

std::vector<Advice> PerformanceHelper::advice() const {
  std::vector<Advice> out;
  // Values that could not be read are left out of the average.
  const auto average = [this](int Reading::*value) {
    int sum = 0, count = 0;
    for (const Reading& reading : readings_) {
      if (reading.*value < 0) continue;
      sum += reading.*value;
      ++count;
    }
    return count > 0 ? sum / count : -1;
  };
  const int fps = average(&Reading::fps), gpu = average(&Reading::gpu),
            core = average(&Reading::core);
  const auto percent = [](int value) { return std::to_string(value) + "%"; };
  if (readings_.size() < kFewest) {
    out.push_back({"schedule", "Measuring…", "This takes a few seconds"});
  } else if (fps > 0 && refresh_ > 0 && fps >= refresh_ * 0.97 &&
             fps <= refresh_ * 1.03) {
    out.push_back({"check", "Nothing holds the game back",
                   fill("{0} FPS is all your {1} Hz monitor shows",
                        {std::to_string(fps),
                         std::to_string(std::lround(refresh_))})});
  } else if (gpu >= 92) {
    out.push_back({"speed", "The graphics card is the limit",
                   fill("It is {0} busy. Lower the resolution, shadows or ray tracing, "
                        "or turn on FSR, DLSS or XeSS in the game.",
                        {percent(gpu)})});
  } else if (core >= 92) {
    out.push_back({"speed", "The processor is the limit",
                   (gpu >= 0 ? fill("One core is {0} busy, the graphics card {1}.",
                                    {percent(core), percent(gpu)})
                             : fill("One core is {0} busy.", {percent(core)})) +
                       " " +
                       tr("Lower view distance, crowds or physics. A lower resolution "
                          "does not help here.")});
  } else {
    out.push_back({"check", "The computer has room to spare",
                   (gpu >= 0 ? fill("Graphics card {0}.", {percent(gpu)}) + " " : "") +
                       tr("If the game feels slow, look for a frame limit or VSync in "
                          "its settings.")});
  }
  if (temperature_ >= 87) {
    out.push_back({"speed", fill("{0} is hot", {temperature_of_}),
                   fill("{0}°, so it may slow itself down. A frame limit helps, and so "
                        "does cleaning the fans.",
                        {std::to_string(temperature_)})});
  }
  std::string programs;
  for (const auto& [name, gigabytes] : largest_) {
    char size[32];
    std::snprintf(size, sizeof(size), " %.1f GB", gigabytes);
    programs += (programs.empty() ? "" : ", ") + name + size;
  }
  if (memory_ >= 88) {
    out.push_back({"dashboard", "Memory is almost full",
                   fill("{0} used. Close what you do not need: {1}",
                        {percent(memory_), programs})});
  } else if (!programs.empty()) {
    out.push_back({"dashboard", fill("Memory {0} used", {percent(memory_)}),
                   fill("Most of it: {0}", {programs})});
  }
  if (hold_ != 0) {
    out.push_back({"battery", "Performance mode is on",
                   "Until the game ends. Press to turn it off.", true});
  } else if (power_offered_ && power_ != "performance") {
    out.push_back({"battery", "Turn on performance mode",
                   power_ == "power-saver"
                       ? "The computer is in power saver mode. Goes back when the game "
                         "ends."
                       : "The computer is in balanced mode. Goes back when the game "
                         "ends.",
                   true});
  }
  return out;
}

// ---------------------------------------------------------------------------
// Crosshair.

const char* const kCrosshairShapes[4] = {"Cross", "Cross with a dot", "Dot", "Circle"};
const CrosshairColor kCrosshairColors[6] = {
    {"Green", 0x39FF14}, {"Cyan", 0x00E5FF},   {"Red", 0xFF3B30},
    {"Yellow", 0xFFEB3B}, {"Magenta", 0xFF4DFF}, {"White", 0xFFFFFF}};

int Crosshair::extent() const { return 2 * (gap + size + thickness + 4); }

void Crosshair::draw(cairo_t* cr, double x, double y) const {
  x = std::floor(x);
  y = std::floor(y);
  const double half = thickness / 2.0;
  // Lines of an even width lie around the middle, others on one pixel of it.
  const double middle = thickness % 2 == 0 ? 0 : 0.5;
  const auto path = [&](double grow) {
    const auto bar = [&](double left, double top, double width, double height) {
      cairo_rectangle(cr, left - grow, top - grow, width + 2 * grow,
                      height + 2 * grow);
    };
    cairo_new_path(cr);
    if (shape <= 1) {
      const double cx = x + middle, cy = y + middle;
      const double start = shape == 0 && gap == 0 ? 0 : gap + half;
      bar(cx - half, cy - start - size, thickness, size);
      bar(cx - half, cy + start, thickness, size);
      bar(cx - start - size, cy - half, size, thickness);
      bar(cx + start, cy - half, size, thickness);
      if (shape == 1) bar(cx - half, cy - half, thickness, thickness);
    } else if (shape == 2) {
      cairo_arc(cr, x + middle, y + middle, half + 1 + grow, 0, 2 * G_PI);
    }
  };
  if (shape == 3) {
    for (const bool under : {true, false}) {
      if (under && !outline) continue;
      cairo_new_path(cr);
      cairo_arc(cr, x, y, size, 0, 2 * G_PI);
      cairo_set_line_width(cr, thickness + (under ? 2 : 0));
      set_color(cr, under ? 0x000000 : kCrosshairColors[color].rgb, under ? 0.7 : 1);
      cairo_stroke(cr);
    }
    return;
  }
  if (outline) {
    path(1);
    set_color(cr, 0x000000, 0.7);
    cairo_fill(cr);
  }
  path(0);
  set_color(cr, kCrosshairColors[color].rgb);
  cairo_fill(cr);
}
