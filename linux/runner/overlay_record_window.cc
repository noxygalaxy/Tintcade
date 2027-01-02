#include "overlay_record_window.h"

#include <algorithm>
#include <utility>

#include "overlay_words.h"

namespace {

struct Microphone {
  std::string name, title;
};

struct RecordWindow {
  OverlayUi* ui = nullptr;
  std::function<void()> start;
  RecordSettings settings;
  GtkWidget* window = nullptr;
  GtkWidget* programs = nullptr;
  GtkWidget* microphones = nullptr;
  std::unique_ptr<SoundMixer> mixer;
  std::vector<std::string> playing;
  std::vector<std::string> listed;
  std::vector<Microphone> inputs;
  std::vector<std::function<void()>> sync;
  std::vector<std::function<void()>> sync_programs;
  std::vector<std::function<void()>> sync_inputs;
  GCancellable* cancel = nullptr;
  guint timer = 0;
};

bool has(const std::vector<std::string>& all, const std::string& one) {
  return std::find(all.begin(), all.end(), one) != all.end();
}

void update(RecordWindow* self) {
  for (const auto* all : {&self->sync, &self->sync_programs, &self->sync_inputs}) {
    for (const auto& one : *all) one();
  }
}

GtkWidget* row_line(OverlayUi* ui, const char* icon) {
  GtkWidget* line = box_new(false, ui->px(12));
  set_margin(line, 0, ui->px(14), 0, ui->px(14));
  append(line, row_icon(ui, icon));
  return line;
}

GtkWidget* switch_row(RecordWindow* self, std::vector<std::function<void()>>* sync,
                      const char* icon, const Words& title, const Words& text,
                      std::function<bool()> on, std::function<void(bool)> set) {
  OverlayUi* ui = self->ui;
  GtkWidget* line = row_line(ui, icon);
  GtkWidget* words = box_new(true, ui->px(2));
  gtk_widget_set_valign(words, GTK_ALIGN_CENTER);
  append(words, label_new(title, "row-title"));
  if (!text.empty()) append(words, label_new(text, "row-sub"));
  append(line, words, true);
  GtkWidget* mark = gtk_stack_new();
  gtk_stack_add_named(GTK_STACK(mark),
                      icon_new("check_box_blank", ui->px(22), tint::kMuted), "off");
  gtk_stack_add_named(GTK_STACK(mark),
                      icon_new("check_box", ui->px(22), tint::kPrimary), "on");
  gtk_widget_set_valign(mark, GTK_ALIGN_CENTER);
  append(line, mark);
  GtkWidget* button = button_new("row", line, [self, on, set] {
    set(!on());
    update(self);
  });
  gtk_widget_set_size_request(button, -1, ui->px(56));
  gtk_widget_show_all(button);
  const std::string name = title.text;
  sync->push_back([button, mark, on, name] {
    gtk_stack_set_visible_child_name(GTK_STACK(mark), on() ? "on" : "off");
    atk_object_set_name(gtk_widget_get_accessible(button),
                        (name + ", " + tr(on() ? "On" : "Off")).c_str());
  });
  return button;
}

GtkWidget* pill(RecordWindow* self, std::vector<std::function<void()>>* sync,
                const Words& text, std::function<bool()> on,
                std::function<void()> choose) {
  GtkWidget* label = caption_new(text);
  gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(label), 34);
  GtkWidget* button = button_new("choice", label, [self, choose] {
    choose();
    update(self);
  });
  sync->push_back([button, on] { set_class(button, "on", on()); });
  return button;
}

template <typename Value>
void choice(RecordWindow* self, GtkWidget* list, const char* title, Value* value,
            const std::vector<std::pair<Value, const char*>>& all) {
  GtkWidget* row = box_new(false, self->ui->px(12));
  GtkWidget* name = label_new(title, "row-title");
  gtk_widget_set_size_request(name, self->ui->px(120), -1);
  append(row, name);
  GtkWidget* line = box_new(false, self->ui->px(6));
  for (const auto& [one, text] : all) {
    append(line, pill(self, &self->sync, text,
                      [value, one = one] { return *value == one; },
                      [value, one = one] { *value = one; }));
  }
  append(row, line, true);
  append(list, row);
}

GtkWidget* section(RecordWindow* self, GtkWidget* list, const char* title) {
  GtkWidget* name = label_new(title, "panel-title");
  set_margin(name, self->ui->px(10), 0, 0, self->ui->px(2));
  append(list, name);
  GtkWidget* box = box_new(true, self->ui->px(8));
  append(list, box);
  return box;
}

void show_programs(RecordWindow* self) {
  std::vector<std::string> names = self->playing;
  for (const std::string& one : self->settings.programs) {
    if (!has(names, one)) names.push_back(one);
  }
  if (names == self->listed && !self->sync_programs.empty()) return;
  self->listed = names;
  self->sync_programs.clear();
  clear_container(self->programs);
  for (const std::string& name : names) {
    append(self->programs,
           switch_row(
               self, &self->sync_programs, "chat", raw(name),
               has(self->playing, name) ? "Only this program"
                                        : "Plays nothing right now",
               [self, name] { return has(self->settings.programs, name); },
               [self, name](bool on) {
                 auto& chosen = self->settings.programs;
                 chosen.erase(std::remove(chosen.begin(), chosen.end(), name),
                              chosen.end());
                 if (!on) return;
                 chosen.push_back(name);
                 if (!self->settings.tracks) self->settings.desktop = false;
               }));
  }
  gtk_widget_show_all(self->programs);
  update(self);
}

void show_inputs(RecordWindow* self) {
  self->sync_inputs.clear();
  clear_container(self->microphones);
  GtkWidget* line = box_new(true, self->ui->px(6));
  gtk_widget_set_halign(line, GTK_ALIGN_START);
  const auto add = [&](const Words& title, const std::string& name) {
    append(line, pill(self, &self->sync_inputs, title,
                      [self, name] { return self->settings.input == name; },
                      [self, name] { self->settings.input = name; }));
  };
  add("Default microphone", "");
  bool known = self->settings.input.empty();
  for (const Microphone& one : self->inputs) {
    add(raw(one.title), one.name);
    known = known || one.name == self->settings.input;
  }
  if (!known) add(raw(self->settings.input), self->settings.input);
  append(self->microphones, line);
  gtk_widget_show_all(line);
  self->sync_inputs.push_back([self] {
    gtk_widget_set_visible(self->microphones, self->settings.microphone);
  });
  update(self);
}

void read_inputs(RecordWindow* self, const char* text) {
  JsonParser* parser = json_parser_new();
  JsonNode* root = text != nullptr &&
                           json_parser_load_from_data(parser, text, -1, nullptr)
                       ? json_parser_get_root(parser)
                       : nullptr;
  JsonArray* list = root != nullptr && JSON_NODE_HOLDS_ARRAY(root)
                        ? json_node_get_array(root)
                        : nullptr;
  for (guint i = 0; list != nullptr && i < json_array_get_length(list); ++i) {
    JsonNode* node = json_array_get_element(list, i);
    if (!JSON_NODE_HOLDS_OBJECT(node)) continue;
    JsonObject* source = json_node_get_object(node);
    JsonObject* about = json_child(source, "properties");
    const std::string name = json_text(source, "name");
    if (name.empty() ||
        (about != nullptr && json_text(about, "device.class") == "monitor")) {
      continue;
    }
    const std::string title = json_text(source, "description");
    self->inputs.push_back({name, title.empty() ? name : title});
  }
  g_object_unref(parser);
  show_inputs(self);
}

void ask_inputs(RecordWindow* self) {
  GSubprocessLauncher* launcher = g_subprocess_launcher_new(
      static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                    G_SUBPROCESS_FLAGS_STDERR_SILENCE));
  g_subprocess_launcher_setenv(launcher, "LC_ALL", "C.UTF-8", TRUE);
  GSubprocess* process = g_subprocess_launcher_spawn(
      launcher, nullptr, "pactl", "-f", "json", "list", "sources", nullptr);
  g_object_unref(launcher);
  if (process == nullptr) return;
  g_subprocess_communicate_utf8_async(
      process, nullptr, self->cancel,
      +[](GObject* source, GAsyncResult* result, gpointer data) {
        gchar* text = nullptr;
        GError* error = nullptr;
        g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &text,
                                             nullptr, &error);
        if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
          read_inputs(static_cast<RecordWindow*>(data), text);
        }
        g_clear_error(&error);
        g_free(text);
      },
      self);
  g_object_unref(process);
}

void choose_folder(RecordWindow* self, GtkWidget* shown) {
  GtkFileChooserNative* dialog = gtk_file_chooser_native_new(
      tr("Folder for recordings").c_str(), GTK_WINDOW(self->window),
      GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, tr("Select").c_str(),
      tr("Cancel").c_str());
  gtk_file_chooser_set_create_folders(GTK_FILE_CHOOSER(dialog), TRUE);
  gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog),
                                      ui_clips_base(self->settings).c_str());
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
    gchar* path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
    if (path != nullptr) self->settings.folder = path;
    g_free(path);
    gtk_label_set_text(GTK_LABEL(shown), ui_clips_base(self->settings).c_str());
  }
  g_object_unref(dialog);
}

void build_sound(RecordWindow* self, GtkWidget* list) {
  GtkWidget* box = section(self, list, "Sound");
  RecordSettings& settings = self->settings;
  append(box, switch_row(
                  self, &self->sync, "volume", "Everything you hear",
                  "The game, voice chats and all other programs",
                  [&settings] { return settings.desktop; },
                  [&settings](bool on) {
                    settings.desktop = on;
                    if (on && !settings.tracks) settings.programs.clear();
                  }));
  self->programs = box_new(true, self->ui->px(8));
  append(box, self->programs);
  append(box, switch_row(
                  self, &self->sync, "mic", "Microphone", "Your own voice",
                  [&settings] { return settings.microphone; },
                  [&settings](bool on) { settings.microphone = on; }));
  self->microphones = box_new(true, 0);
  gtk_widget_set_no_show_all(self->microphones, TRUE);
  append(box, self->microphones);
  append(box, switch_row(
                  self, &self->sync, "list", "A track for each",
                  "For editing. Most players only play the first one.",
                  [&settings] { return settings.tracks; },
                  [&settings](bool on) {
                    settings.tracks = on;
                    if (!on && settings.desktop) settings.programs.clear();
                  }));
}

void build_folder(RecordWindow* self, GtkWidget* list) {
  OverlayUi* ui = self->ui;
  GtkWidget* box = section(self, list, "Save to");
  GtkWidget* line = row_line(ui, "folder");
  GtkWidget* words = box_new(true, ui->px(2));
  gtk_widget_set_valign(words, GTK_ALIGN_CENTER);
  GtkWidget* path = label_new(raw(ui_clips_base(self->settings)), "row-title");
  gtk_label_set_ellipsize(GTK_LABEL(path), PANGO_ELLIPSIZE_MIDDLE);
  append(words, path);
  append(words, label_new(ui->game.appid != 0 ? "In a folder for every game"
                                             : "In the folder \"Screen\"",
                          "row-sub"));
  append(line, words, true);
  append(line, label_new("Change", "row-sub"));
  GtkWidget* button =
      button_new("row", line, [self, path] { choose_folder(self, path); });
  gtk_widget_set_size_request(button, -1, ui->px(56));
  append(box, button);
}

void build_picture(RecordWindow* self, GtkWidget* list) {
  GtkWidget* box = section(self, list, "Picture");
  RecordSettings& settings = self->settings;
  const bool game = self->ui->game.appid != 0;
  if (game && Recorder::can_record_screen()) {
    choice<bool>(self, box, "Record", &settings.screen,
                 {{false, "The game"}, {true, "The whole screen"}});
  }
  choice<int>(self, box, "Size", &settings.height,
              {{0, "Original"}, {1440, "1440p"}, {1080, "1080p"}, {720, "720p"}});
  choice<int>(self, box, "FPS", &settings.fps,
              {{30, "30"}, {60, "60"}, {120, "120"}});
  choice<int>(self, box, "Quality", &settings.quality,
              {{1, "Small files"}, {2, "Good"}, {3, "Best"}});
  choice<std::string>(self, box, "Format", &settings.codec,
                      {{"h264", "H.264"}, {"hevc", "HEVC"}, {"av1", "AV1"}});
  if (!game) return;
  choice<int>(self, box, "Motion blur", &settings.shutter,
              {{0, "Off"}, {180, "180°"}, {360, "360°"}});
}

void build_time(RecordWindow* self, GtkWidget* list) {
  GtkWidget* box = section(self, list, "Time");
  choice<int>(self, box, "Start after", &self->settings.delay,
              {{0, "At once"}, {3, "3 s"}, {5, "5 s"}, {10, "10 s"}});
  choice<int>(self, box, "Stop after", &self->settings.minutes,
              {{0, "Never"}, {10, "10 min"}, {30, "30 min"}, {60, "1 h"}});
}

void build_buttons(RecordWindow* self, GtkWidget* column) {
  OverlayUi* ui = self->ui;
  GtkWidget* line = box_new(false, ui->px(8));
  gtk_widget_set_halign(line, GTK_ALIGN_END);
  append(line, button_new("tonal", caption_new("Cancel"),
                          [self] { gtk_window_close(GTK_WINDOW(self->window)); }));
  GtkWidget* begin =
      button_new("filled", caption_new("Start recording"), [self] {
        OverlayUi* ui = self->ui;
        const auto start = self->start;
        ui->record = self->settings;
        ui_save_state(ui);
        ui_refresh(ui, kSettings);
        gtk_window_close(GTK_WINDOW(self->window));
        start();
      });
  append(line, begin);
  append(column, line);
  gtk_widget_set_can_default(begin, TRUE);
  gtk_window_set_default(GTK_WINDOW(self->window), begin);
  gtk_widget_grab_focus(begin);
}

}  // namespace

void show_record_window(OverlayUi* ui, std::function<void()> start) {
  if (ui->record_window != nullptr) {
    gtk_window_present(GTK_WINDOW(ui->record_window));
    return;
  }
  auto* self = new RecordWindow();
  self->ui = ui;
  self->start = std::move(start);
  self->settings = ui->record;
  self->cancel = g_cancellable_new();
  self->window = ui->record_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  g_object_add_weak_pointer(G_OBJECT(self->window),
                            reinterpret_cast<gpointer*>(&ui->record_window));
  GtkWindow* window = GTK_WINDOW(self->window);
  add_class(self->window, "record-window");
  const std::string title = ui->game.appid != 0
                                ? fill("Record {0}", {ui->game.name})
                                : tr("Record the screen");
  gtk_window_set_title(window, title.c_str());
  gtk_window_set_icon_name(window, "dev.noxygalaxy.tintcade");
  gtk_window_set_position(window, GTK_WIN_POS_CENTER);
  gtk_window_set_default_size(window, ui->px(600), ui->px(720));
  GtkWidget* column = box_new(true, ui->px(12));
  set_margin(column, ui->px(18), ui->px(18), ui->px(18), ui->px(18));
  GtkWidget* list = box_new(true, ui->px(8));
  gtk_widget_set_margin_end(list, ui->px(10));
  GtkWidget* scroller = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER,
                                 GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroller), FALSE);
  gtk_container_add(GTK_CONTAINER(scroller), list);
  append(column, scroller, true);
  build_sound(self, list);
  build_folder(self, list);
  build_picture(self, list);
  build_time(self, list);
  build_buttons(self, column);
  gtk_container_add(GTK_CONTAINER(self->window), column);
  show_programs(self);
  show_inputs(self);
  self->mixer = std::make_unique<SoundMixer>([self] {
    self->playing.clear();
    for (const AppSound& one : self->mixer->apps) self->playing.push_back(one.name);
    show_programs(self);
  });
  if (SoundMixer::installed()) {
    self->mixer->update();
    ask_inputs(self);
    self->timer = g_timeout_add_seconds(
        2,
        +[](gpointer data) -> gboolean {
          static_cast<RecordWindow*>(data)->mixer->update();
          return G_SOURCE_CONTINUE;
        },
        self);
  }
  g_signal_connect(self->window, "key-press-event",
                   G_CALLBACK(+[](GtkWidget* window, GdkEventKey* event,
                                  gpointer) -> gboolean {
                     if (event->keyval != GDK_KEY_Escape) return FALSE;
                     gtk_window_close(GTK_WINDOW(window));
                     return TRUE;
                   }),
                   nullptr);
  g_signal_connect(self->window, "destroy",
                   G_CALLBACK(+[](GtkWidget*, gpointer data) {
                     auto* self = static_cast<RecordWindow*>(data);
                     if (self->timer != 0) g_source_remove(self->timer);
                     g_cancellable_cancel(self->cancel);
                     g_object_unref(self->cancel);
                     delete self;
                   }),
                   self);
  gtk_widget_show_all(self->window);
  update(self);
  gtk_window_present(window);
}
