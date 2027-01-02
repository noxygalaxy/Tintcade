#include "screen_recording.h"

#include <gio/gunixinputstream.h>
#include <glib-unix.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>

#include "desktop_notice.h"
#include "overlay_state.h"
#include "overlay_words.h"

namespace {

struct ScreenRecording {
  OverlayUi* ui = nullptr;
  bool on = false;
};

std::string state_folder() {
  return std::string(g_get_user_config_dir()) + "/Tintcade";
}

std::string state_file() { return state_folder() + "/overlay.json"; }

JsonObject* read_state() {
  const std::string file = state_file();
  if (!g_file_test(file.c_str(), G_FILE_TEST_EXISTS)) return json_object_new();
  JsonParser* parser = json_parser_new();
  JsonNode* root = json_parser_load_from_file(parser, file.c_str(), nullptr)
                       ? json_parser_get_root(parser)
                       : nullptr;
  JsonObject* state = root != nullptr && JSON_NODE_HOLDS_OBJECT(root)
                          ? json_object_ref(json_node_get_object(root))
                          : nullptr;
  g_object_unref(parser);
  return state;
}

void save_state(JsonObject* changed) {
  JsonObject* state = read_state();
  if (state == nullptr || changed == nullptr) return;
  GList* names = json_object_get_members(changed);
  for (GList* name = names; name != nullptr; name = name->next) {
    const auto* key = static_cast<const char*>(name->data);
    if (!g_str_has_prefix(key, "record")) continue;
    json_object_set_member(state, key,
                           json_node_copy(json_object_get_member(changed, key)));
  }
  g_list_free(names);
  JsonNode* root = json_node_new(JSON_NODE_OBJECT);
  json_node_take_object(root, state);
  gchar* text = json_to_string(root, FALSE);
  g_mkdir_with_parents(state_folder().c_str(), 0755);
  g_file_set_contents(state_file().c_str(), text, -1, nullptr);
  g_free(text);
  json_node_unref(root);
}

void receive(OverlayUi* ui, const char* text) {
  JsonParser* parser = json_parser_new();
  if (json_parser_load_from_data(parser, text, -1, nullptr)) {
    overlay_ui_receive(ui, json_node_get_object(json_parser_get_root(parser)));
  }
  g_object_unref(parser);
}

gboolean end(gpointer) {
  gtk_main_quit();
  return G_SOURCE_REMOVE;
}

void tell(ScreenRecording* self, bool on) {
  std::puts(on ? "on" : "off");
  std::fflush(stdout);
  if (self->on && !on) g_idle_add(end, nullptr);
  self->on = on;
}

void heard(const char* json, gpointer data) {
  JsonParser* parser = json_parser_new();
  if (json_parser_load_from_data(parser, json, -1, nullptr)) {
    JsonObject* message = json_node_get_object(json_parser_get_root(parser));
    const std::string action = json_text(message, "action");
    if (action == "save_state") {
      save_state(json_child(message, "state"));
    } else if (action == "recording") {
      tell(static_cast<ScreenRecording*>(data), json_text(message, "on") == "1");
    } else if (action == "recorded") {
      notify_desktop(json_text(message, "title").c_str(),
                     json_text(message, "text").c_str());
    }
  }
  g_object_unref(parser);
}

void start(ScreenRecording* self) {
  OverlayUi* ui = self->ui;
  const bool shown = ui->record_window != nullptr;
  receive(ui, R"({"type": "record", "on": true})");
  if (shown || ui->record_window == nullptr) return;
  g_signal_connect(ui->record_window, "destroy",
                   G_CALLBACK(+[](GtkWidget*, gpointer data) {
                     if (!static_cast<OverlayUi*>(data)->record_whole) {
                       g_idle_add(end, nullptr);
                     }
                   }),
                   ui);
}

void stop(ScreenRecording* self) {
  if (self->ui->record_whole) {
    receive(self->ui, R"({"type": "record", "on": false})");
  } else {
    g_idle_add(end, nullptr);
  }
}

void on_line(GObject* source, GAsyncResult* result, gpointer data) {
  auto* self = static_cast<ScreenRecording*>(data);
  auto* input = G_DATA_INPUT_STREAM(source);
  gchar* line =
      g_data_input_stream_read_line_finish(input, result, nullptr, nullptr);
  if (line != nullptr && std::strcmp(line, "start") == 0) {
    start(self);
  } else {
    stop(self);
  }
  if (line == nullptr) return;
  g_free(line);
  g_data_input_stream_read_line_async(input, G_PRIORITY_DEFAULT, nullptr, on_line,
                                      self);
}

void open_ui(ScreenRecording* self) {
  OverlayUiCallbacks callbacks;
  callbacks.send = heard;
  OverlayUi* ui = self->ui = overlay_ui_new(&callbacks, self);
  GdkDisplay* display = gdk_display_get_default();
  GdkMonitor* monitor = gdk_display_get_primary_monitor(display);
  if (monitor == nullptr) monitor = gdk_display_get_monitor(display, 0);
  GdkRectangle size = {0, 0, 1920, 1080};
  if (monitor != nullptr) gdk_monitor_get_geometry(monitor, &size);
  overlay_ui_set_size(ui, size.width, size.height);

  JsonObject* state = read_state();
  JsonObject* game = json_object_new();
  json_object_set_string_member(game, "name", "Screen");
  JsonObject* snapshot = json_object_new();
  json_object_set_object_member(snapshot, "game", game);
  json_object_set_object_member(snapshot, "state",
                                state != nullptr ? state : json_object_new());
  JsonObject* message = json_object_new();
  json_object_set_string_member(message, "type", "init");
  json_object_set_object_member(message, "snapshot", snapshot);
  overlay_ui_receive(ui, message);
  json_object_unref(message);
}

}  // namespace

int screen_recording_run() {
  g_set_prgname(APPLICATION_ID);
  if (!gtk_init_check(nullptr, nullptr)) return 1;
  if (!Recorder::can_record_screen()) {
    notify_desktop(tr("Could not record the screen").c_str(),
                   tr("Install gpu-screen-recorder first.").c_str());
    return 1;
  }
  ScreenRecording self;
  open_ui(&self);
  GInputStream* lines = g_unix_input_stream_new(STDIN_FILENO, FALSE);
  GDataInputStream* input = g_data_input_stream_new(lines);
  g_object_unref(lines);
  g_data_input_stream_read_line_async(input, G_PRIORITY_DEFAULT, nullptr, on_line,
                                      &self);
  for (const int signal : {SIGTERM, SIGINT, SIGHUP}) {
    g_unix_signal_add(
        signal,
        [](gpointer data) -> gboolean {
          stop(static_cast<ScreenRecording*>(data));
          return G_SOURCE_CONTINUE;
        },
        &self);
  }
  start(&self);
  gtk_main();
  overlay_ui_free(self.ui);
  return 0;
}
