// Tintcade's icon in the system tray: a program of its own, so that Tintcade
// itself does not have to stay in memory. It only waits for D-Bus and knows
// nothing but where Tintcade is.
//
//   tintcade-tray <path to tintcade> <file with its menu>
//
// The icon is a StatusNotifierItem and its menu a dbusmenu, which KDE, most
// panels and GNOME's AppIndicator extension understand.

#include <gio/gio.h>
#include <glib-unix.h>

#include <algorithm>
#include <csignal>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "app_bus.h"
#include "steam_process.h"
#include "tray_icon.h"

namespace {

constexpr char kWatcher[] = "org.kde.StatusNotifierWatcher";
constexpr char kItemPath[] = "/StatusNotifierItem";
constexpr char kMenuPath[] = "/MenuBar";

constexpr char kInterfaces[] = R"xml(<node>
<interface name="org.kde.StatusNotifierItem">
<property name="Category" type="s" access="read"/>
<property name="Id" type="s" access="read"/>
<property name="Title" type="s" access="read"/>
<property name="Status" type="s" access="read"/>
<property name="IconName" type="s" access="read"/>
<property name="IconPixmap" type="a(iiay)" access="read"/>
<property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
<property name="ItemIsMenu" type="b" access="read"/>
<property name="Menu" type="o" access="read"/>
<method name="Activate"><arg type="i"/><arg type="i"/></method>
<method name="SecondaryActivate"><arg type="i"/><arg type="i"/></method>
<method name="ContextMenu"><arg type="i"/><arg type="i"/></method>
<method name="Scroll"><arg type="i"/><arg type="s"/></method>
</interface>
<interface name="com.canonical.dbusmenu">
<property name="Version" type="u" access="read"/>
<property name="TextDirection" type="s" access="read"/>
<property name="Status" type="s" access="read"/>
<property name="IconThemePath" type="as" access="read"/>
<method name="GetLayout"><arg type="i"/><arg type="i"/><arg type="as"/>
<arg type="u" direction="out"/><arg type="(ia{sv}av)" direction="out"/></method>
<method name="GetGroupProperties"><arg type="ai"/><arg type="as"/>
<arg type="a(ia{sv})" direction="out"/></method>
<method name="GetProperty"><arg type="i"/><arg type="s"/>
<arg type="v" direction="out"/></method>
<method name="Event"><arg type="i"/><arg type="s"/><arg type="v"/><arg type="u"/>
</method>
<method name="EventGroup"><arg type="a(isvu)"/>
<arg type="ai" direction="out"/></method>
<method name="AboutToShow"><arg type="i"/><arg type="b" direction="out"/></method>
<method name="AboutToShowGroup"><arg type="ai"/><arg type="ai" direction="out"/>
<arg type="ai" direction="out"/></method>
<signal name="LayoutUpdated"><arg type="u"/><arg type="i"/></signal>
</interface>
<interface name="dev.noxygalaxy.tintcade.Tray"><method name="Quit"/>
<method name="Update"/></interface>
</node>)xml";

struct Item {
  std::string when, run, label;
  bool operator==(const Item& other) const {
    return when == other.when && run == other.run && label == other.label;
  }
};

struct Tray {
  GMainLoop* loop;
  GDBusConnection* bus;
  char* app;
  guint leaving;
  const char* file;
  // What the menu says, in the language Tintcade has.
  std::vector<Item> items;
  bool steam, busy;
  guint revision;
  bool app_runs = false;
  bool recording = false;
  GSubprocess* recorder = nullptr;
};

std::vector<Item> read_items(const char* file) {
  std::vector<Item> items;
  std::ifstream lines(file);
  for (std::string line; std::getline(lines, line);) {
    const size_t run = line.find('\t');
    if (run == std::string::npos || !g_utf8_validate(line.c_str(), -1, nullptr)) {
      continue;
    }
    const size_t label = line.find('\t', run + 1);
    if (label == std::string::npos) continue;
    items.push_back({line.substr(0, run), line.substr(run + 1, label - run - 1),
                     line.substr(label + 1)});
  }
  if (items.empty()) {
    items = {{"", "open", "Open Tintcade"}, {"", "", ""}, {"", "quit", "Quit"}};
  }
  return items;
}

bool look(Tray* tray) {
  std::vector<Item> items = read_items(tray->file);
  const bool steam = steam_runs();
  if (items == tray->items && steam == tray->steam) return false;
  tray->items = std::move(items);
  tray->steam = steam;
  ++tray->revision;
  return true;
}

void tell_changed(Tray* tray) {
  g_dbus_connection_emit_signal(tray->bus, nullptr, kMenuPath,
                                "com.canonical.dbusmenu", "LayoutUpdated",
                                g_variant_new("(ui)", tray->revision, 0), nullptr);
}

void set_app_runs(Tray* tray, bool runs) {
  if (tray->app_runs == runs) return;
  tray->app_runs = runs;
  ++tray->revision;
  tell_changed(tray);
}

void set_recording(Tray* tray, bool recording) {
  if (tray->recording == recording) return;
  tray->recording = recording;
  ++tray->revision;
  tell_changed(tray);
}

void recorder_said(GObject* source, GAsyncResult* result, gpointer data) {
  Tray* tray = static_cast<Tray*>(data);
  GDataInputStream* output = G_DATA_INPUT_STREAM(source);
  g_autofree gchar* line =
      g_data_input_stream_read_line_finish(output, result, nullptr, nullptr);
  set_recording(tray, line != nullptr && std::strcmp(line, "on") == 0);
  if (line == nullptr) {
    g_clear_object(&tray->recorder);
    g_object_unref(output);
    return;
  }
  g_data_input_stream_read_line_async(output, G_PRIORITY_DEFAULT, nullptr,
                                      recorder_said, tray);
}

void tell_recorder(Tray* tray, const char* line) {
  g_output_stream_write_all(g_subprocess_get_stdin_pipe(tray->recorder), line,
                            std::strlen(line), nullptr, nullptr, nullptr);
}

void record_screen(Tray* tray) {
  if (tray->recorder != nullptr) return tell_recorder(tray, "start\n");
  g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(
      static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDIN_PIPE |
                                    G_SUBPROCESS_FLAGS_STDOUT_PIPE));
  g_subprocess_launcher_set_cwd(launcher, "/");
  g_autoptr(GError) error = nullptr;
  tray->recorder = g_subprocess_launcher_spawn(launcher, &error, tray->app,
                                               "--record", nullptr);
  if (tray->recorder == nullptr) {
    g_warning("Could not record the screen: %s", error->message);
    return;
  }
  g_data_input_stream_read_line_async(
      g_data_input_stream_new(g_subprocess_get_stdout_pipe(tray->recorder)),
      G_PRIORITY_DEFAULT, nullptr, recorder_said, tray);
}

void set_busy(Tray* tray, bool busy) {
  look(tray);
  tray->busy = busy;
  ++tray->revision;
  tell_changed(tray);
}

bool is_steam(const std::string& run) {
  return run.rfind("--steam", 0) == 0 && run != "--steam=kill";
}

void start_app(Tray* tray, const std::string& run = "") {
  const bool waits = is_steam(run);
  std::string argument = run;
  char* arguments[] = {tray->app, run.empty() ? nullptr : argument.data(), nullptr};
  g_autoptr(GError) error = nullptr;
  GPid pid = 0;
  if (!g_spawn_async("/", arguments, nullptr,
                     waits ? G_SPAWN_DO_NOT_REAP_CHILD : G_SPAWN_DEFAULT, nullptr,
                     nullptr, &pid, &error)) {
    g_warning("Could not open Tintcade: %s", error->message);
    return;
  }
  if (!waits) return;
  set_busy(tray, true);
  g_child_watch_add(
      pid,
      [](GPid pid, gint, gpointer data) {
        g_spawn_close_pid(pid);
        set_busy(static_cast<Tray*>(data), false);
      },
      tray);
}

void open_app(Tray* tray) {
  g_dbus_connection_call(
      tray->bus, kAppName, kAppPath, kAppName, "Show", nullptr, nullptr,
      G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr,
      [](GObject* source, GAsyncResult* result, gpointer data) {
        g_autoptr(GError) error = nullptr;
        g_autoptr(GVariant) answer = g_dbus_connection_call_finish(
            G_DBUS_CONNECTION(source), result, &error);
        // It is only started when it is not running, never next to one that
        // is slow to answer.
        if (answer == nullptr &&
            (g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
             g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER))) {
          start_app(static_cast<Tray*>(data));
        }
      },
      tray);
}

void quit(Tray* tray) {
  g_dbus_connection_call(
      tray->bus, kAppName, kAppPath, kAppName, "Quit", nullptr, nullptr,
      G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr,
      [](GObject*, GAsyncResult*, gpointer data) {
        g_main_loop_quit(static_cast<Tray*>(data)->loop);
      },
      tray);
}

const Item* item_of(const Tray* tray, int id) {
  return id > 0 && id <= static_cast<int>(tray->items.size())
             ? &tray->items[id - 1]
             : nullptr;
}

bool is_shown(const Tray* tray, const Item& item) {
  if (item.when == "app-on") return tray->app_runs;
  if (item.when == "game-record") return tray->app_runs && !tray->recording;
  if (item.when == "record-on") return tray->recording;
  if (item.when == "record-off") {
    return !tray->recording &&
           !(tray->app_runs &&
             std::any_of(tray->items.begin(), tray->items.end(),
                         [](const Item& one) { return one.when == "game-record"; }));
  }
  return item.when.empty() ||
         item.when == (tray->steam ? "steam-on" : "steam-off");
}

void chosen(Tray* tray, int id, const char* event) {
  const Item* item = item_of(tray, id);
  if (item == nullptr || std::strcmp(event, "clicked") != 0) return;
  if (item->run == "open") {
    open_app(tray);
  } else if (item->run == "quit") {
    quit(tray);
  } else if (item->run == "record") {
    record_screen(tray);
  } else if (item->run == "stop-recording") {
    if (tray->recorder != nullptr) tell_recorder(tray, "stop\n");
  } else if (item->run.rfind("--", 0) == 0 &&
             !(tray->busy && is_steam(item->run))) {
    start_app(tray, std::string(item->run));
  }
}

std::string without_shortcuts(const std::string& label) {
  std::string text;
  for (const char letter : label) text.append(letter == '_' ? 2 : 1, letter);
  return text;
}

GVariant* item_properties(const Tray* tray, int id) {
  const Item* item = item_of(tray, id);
  GVariantBuilder properties;
  g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
  if (id == 0) {
    g_variant_builder_add(&properties, "{sv}", "children-display",
                          g_variant_new_string("submenu"));
  } else if (item == nullptr || item->label.empty()) {
    g_variant_builder_add(&properties, "{sv}", "type",
                          g_variant_new_string("separator"));
  } else {
    g_variant_builder_add(
        &properties, "{sv}", "label",
        g_variant_new_string(without_shortcuts(item->label).c_str()));
    g_variant_builder_add(
        &properties, "{sv}", "enabled",
        g_variant_new_boolean(!(tray->busy && is_steam(item->run))));
  }
  return g_variant_builder_end(&properties);
}

GVariant* item_layout(const Tray* tray, int id, bool children) {
  GVariantBuilder list;
  g_variant_builder_init(&list, G_VARIANT_TYPE("av"));
  if (id == 0 && children) {
    for (size_t at = 0; at < tray->items.size(); ++at) {
      if (!is_shown(tray, tray->items[at])) continue;
      g_variant_builder_add(&list, "v",
                            item_layout(tray, static_cast<int>(at) + 1, false));
    }
  }
  return g_variant_new("(i@a{sv}av)", id, item_properties(tray, id), &list);
}

void method_called(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                   const gchar* method, GVariant* parameters,
                   GDBusMethodInvocation* invocation, gpointer data) {
  Tray* tray = static_cast<Tray*>(data);
  GVariant* answer = nullptr;
  if (g_str_equal(method, "Activate") || g_str_equal(method, "SecondaryActivate")) {
    open_app(tray);
  } else if (g_str_equal(method, "Quit")) {
    g_main_loop_quit(tray->loop);
  } else if (g_str_equal(method, "Update")) {
    g_autofree gchar* self = g_file_read_link("/proc/self/exe", nullptr);
    if (self == nullptr || !g_file_test(self, G_FILE_TEST_EXISTS)) {
      g_dbus_method_invocation_return_error(invocation, G_IO_ERROR, G_IO_ERROR_CLOSED,
                                            "This is not the installed tray any more");
      return;
    }
    if (look(tray)) tell_changed(tray);
  } else if (g_str_equal(method, "GetLayout")) {
    look(tray);
    gint32 parent = 0, depth = 0;
    g_variant_get_child(parameters, 0, "i", &parent);
    g_variant_get_child(parameters, 1, "i", &depth);
    answer = g_variant_new("(u@(ia{sv}av))", tray->revision,
                           item_layout(tray, parent, depth != 0));
  } else if (g_str_equal(method, "GetGroupProperties")) {
    g_autoptr(GVariant) ids = g_variant_get_child_value(parameters, 0);
    GVariantBuilder list;
    g_variant_builder_init(&list, G_VARIANT_TYPE("a(ia{sv})"));
    const int last = static_cast<int>(tray->items.size());
    const auto add = [&list, tray](int id) {
      g_variant_builder_add(&list, "(i@a{sv})", id, item_properties(tray, id));
    };
    if (g_variant_n_children(ids) == 0) {
      for (int id = 0; id <= last; ++id) add(id);
    }
    for (gsize i = 0; i < g_variant_n_children(ids); ++i) {
      gint32 id = 0;
      g_variant_get_child(ids, i, "i", &id);
      if (id >= 0 && id <= last) add(id);
    }
    answer = g_variant_new("(a(ia{sv}))", &list);
  } else if (g_str_equal(method, "GetProperty")) {
    gint32 id = 0;
    const gchar* name = nullptr;
    g_variant_get(parameters, "(i&s)", &id, &name);
    g_autoptr(GVariant) properties = g_variant_ref_sink(item_properties(tray, id));
    g_autoptr(GVariant) value =
        g_variant_lookup_value(properties, name, nullptr);
    answer = g_variant_new(
        "(v)", value != nullptr ? value : g_variant_new_string(""));
  } else if (g_str_equal(method, "Event")) {
    gint32 id = 0;
    const gchar* event = nullptr;
    g_variant_get_child(parameters, 0, "i", &id);
    g_variant_get_child(parameters, 1, "&s", &event);
    chosen(tray, id, event);
  } else if (g_str_equal(method, "EventGroup")) {
    g_autoptr(GVariant) events = g_variant_get_child_value(parameters, 0);
    for (gsize i = 0; i < g_variant_n_children(events); ++i) {
      g_autoptr(GVariant) event = g_variant_get_child_value(events, i);
      gint32 id = 0;
      const gchar* name = nullptr;
      g_variant_get_child(event, 0, "i", &id);
      g_variant_get_child(event, 1, "&s", &name);
      chosen(tray, id, name);
    }
    answer = g_variant_new("(ai)", nullptr);
  } else if (g_str_equal(method, "AboutToShow")) {
    const bool changed = look(tray);
    if (changed) tell_changed(tray);
    answer = g_variant_new("(b)", changed);
  } else if (g_str_equal(method, "AboutToShowGroup")) {
    if (look(tray)) tell_changed(tray);
    answer = g_variant_new("(aiai)", nullptr, nullptr);
  }
  g_dbus_method_invocation_return_value(invocation, answer);
}

GVariant* icon() {
  g_autoptr(GByteArray) pixels = g_byte_array_new();
  for (gsize i = 0; i < sizeof(kTrayIcon); i += 5) {
    for (int count = 0; count < kTrayIcon[i]; ++count) {
      g_byte_array_append(pixels, kTrayIcon + i + 1, 4);
    }
  }
  GVariantBuilder icons;
  g_variant_builder_init(&icons, G_VARIANT_TYPE("a(iiay)"));
  g_variant_builder_add(
      &icons, "(ii@ay)", kTrayIconSize, kTrayIconSize,
      g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, pixels->data, pixels->len, 1));
  return g_variant_builder_end(&icons);
}

GVariant* get_property(GDBusConnection*, const gchar*, const gchar*,
                       const gchar* interface, const gchar* name, GError**,
                       gpointer) {
  const bool menu = g_str_equal(interface, "com.canonical.dbusmenu");
  if (g_str_equal(name, "Version")) return g_variant_new_uint32(3);
  if (g_str_equal(name, "IconThemePath")) return g_variant_new_strv(nullptr, 0);
  if (g_str_equal(name, "IconPixmap")) return icon();
  if (g_str_equal(name, "ToolTip")) {
    return g_variant_new("(sa(iiay)ss)", "", nullptr, "Tintcade", "");
  }
  if (g_str_equal(name, "ItemIsMenu")) return g_variant_new_boolean(FALSE);
  if (g_str_equal(name, "Menu")) return g_variant_new_object_path(kMenuPath);
  const char* text = "";
  if (g_str_equal(name, "Category")) text = "ApplicationStatus";
  if (g_str_equal(name, "Id")) text = "tintcade";
  if (g_str_equal(name, "Title")) text = "Tintcade";
  if (g_str_equal(name, "Status")) text = menu ? "normal" : "Active";
  if (g_str_equal(name, "TextDirection")) text = "ltr";
  return g_variant_new_string(text);
}

constexpr GDBusInterfaceVTable kTable = {method_called, get_property, nullptr, {}};

void watcher_appeared(GDBusConnection* bus, const gchar*, const gchar*,
                      gpointer data) {
  Tray* tray = static_cast<Tray*>(data);
  if (tray->leaving != 0) g_source_remove(tray->leaving);
  tray->leaving = 0;
  g_dbus_connection_call(bus, kWatcher, "/StatusNotifierWatcher", kWatcher,
                         "RegisterStatusNotifierItem",
                         g_variant_new("(s)", kTrayName), nullptr,
                         G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr, nullptr);
}

void watcher_vanished(GDBusConnection*, const gchar*, gpointer data) {
  Tray* tray = static_cast<Tray*>(data);
  if (tray->leaving != 0) return;
  // A panel that restarts is soon back. Without one nobody sees the icon.
  tray->leaving = g_timeout_add_seconds(
      20,
      [](gpointer data) -> gboolean {
        g_main_loop_quit(static_cast<Tray*>(data)->loop);
        return G_SOURCE_CONTINUE;
      },
      tray);
}

void name_acquired(GDBusConnection* bus, const gchar*, gpointer data) {
  g_bus_watch_name_on_connection(
      bus, kAppName, G_BUS_NAME_WATCHER_FLAGS_NONE,
      [](GDBusConnection*, const gchar*, const gchar*, gpointer data) {
        set_app_runs(static_cast<Tray*>(data), true);
      },
      [](GDBusConnection*, const gchar*, gpointer data) {
        set_app_runs(static_cast<Tray*>(data), false);
      },
      data, nullptr);
  g_bus_watch_name_on_connection(bus, kWatcher, G_BUS_NAME_WATCHER_FLAGS_NONE,
                                 watcher_appeared, watcher_vanished, data,
                                 nullptr);
}

void bus_acquired(GDBusConnection* bus, const gchar*, gpointer data) {
  Tray* tray = static_cast<Tray*>(data);
  tray->bus = bus;
  g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(kInterfaces, nullptr);
  g_dbus_connection_register_object(bus, kItemPath, node->interfaces[0], &kTable,
                                    tray, nullptr, nullptr);
  g_dbus_connection_register_object(bus, kMenuPath, node->interfaces[1], &kTable,
                                    tray, nullptr, nullptr);
  g_dbus_connection_register_object(bus, kTrayPath, node->interfaces[2], &kTable,
                                    tray, nullptr, nullptr);
}

// Another one is running, or there is no session bus.
void name_lost(GDBusConnection*, const gchar*, gpointer data) {
  g_main_loop_quit(static_cast<Tray*>(data)->loop);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) return 1;
  Tray tray = {g_main_loop_new(nullptr, FALSE), nullptr, argv[1], 0, argv[2],
               {}, false, false, 1};
  look(&tray);
  g_unix_signal_add(SIGTERM,
                    [](gpointer data) -> gboolean {
                      g_main_loop_quit(static_cast<Tray*>(data)->loop);
                      return G_SOURCE_CONTINUE;
                    },
                    &tray);
  g_bus_own_name(G_BUS_TYPE_SESSION, kTrayName, G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE,
                 bus_acquired, name_acquired, name_lost, &tray, nullptr);
  g_main_loop_run(tray.loop);
  return 0;
}
