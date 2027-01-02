#include "my_application.h"

#include "idle_memory.h"

#include <dirent.h>
#include <dlfcn.h>
#include <malloc.h>
#include <unistd.h>
#include <flutter_linux/flutter_linux.h>
#include <gtk/gtk.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include "app_bus.h"
#include "couch_mode.h"
#include "own_session.h"
#include "quick_settings.h"
#include "flutter/generated_plugin_registrant.h"
#include "open_files.h"

struct _MyApplication {
  GtkApplication parent_instance;
  char** dart_entrypoint_arguments;
  GtkWindow* window;
  FlMethodChannel* channel;
  // Whether closing the window leaves an icon in the system tray.
  gboolean tray;
  gboolean unseen;
};

G_DEFINE_TYPE(MyApplication, my_application, GTK_TYPE_APPLICATION)

// The library that picks the graphics driver loads all of them to look for
// screens. With only an NVIDIA card, Mesa and its compiler are 30 MB for nothing.
static void load_only_needed_driver() {
  constexpr char kChoice[] = "__EGL_VENDOR_LIBRARY_FILENAMES";
  constexpr char kNvidia[] = "/usr/share/glvnd/egl_vendor.d/10_nvidia.json";
  if (getenv(kChoice) != nullptr || access(kNvidia, R_OK) != 0 ||
      access("/proc/driver/nvidia/version", R_OK) != 0) {
    return;
  }
  DIR* cards = opendir("/sys/class/drm");
  if (cards == nullptr) return;
  bool only = true, any = false;
  while (const dirent* card = readdir(cards)) {
    const std::string name = card->d_name;
    if (name.compare(0, 4, "card") != 0 || name.find('-') != std::string::npos) {
      continue;
    }
    std::string vendor;
    std::ifstream("/sys/class/drm/" + name + "/device/vendor") >> vendor;
    any = true;
    only = only && vendor == "0x10de";
  }
  closedir(cards);
  if (!any || !only) return;
  void* egl = dlopen("libEGL.so.1", RTLD_LAZY | RTLD_GLOBAL);
  if (egl == nullptr) return;
  using Query = const char* (*)(void*, int);
  const auto query = reinterpret_cast<Query>(dlsym(egl, "eglQueryString"));
  if (query == nullptr) return;
  // It chooses once, on the first question. Games must not get to see this.
  setenv(kChoice, kNvidia, 1);
  constexpr int kExtensions = 0x3055;
  query(nullptr, kExtensions);
  unsetenv(kChoice);
}

// Drivers for graphics cards take more memory than all of Tintcade, 60 MB with
// NVIDIA. The processor draws a window of this size in time as well, unless it
// is on a screen with many more pixels. The user can choose the card.
static bool draws_with_card() {
  g_autofree gchar* chosen = g_build_filename(g_get_user_config_dir(), "Tintcade",
                                              "draw-with-graphics-card", nullptr);
  if (g_file_test(chosen, G_FILE_TEST_EXISTS)) return true;
  GdkDisplay* display = gdk_display_get_default();
  for (int i = 0; i < gdk_display_get_n_monitors(display); ++i) {
    GdkMonitor* monitor = gdk_display_get_monitor(display, i);
    GdkRectangle area = {};
    gdk_monitor_get_geometry(monitor, &area);
    if (gdk_monitor_get_scale_factor(monitor) > 1 ||
        area.width * area.height > 1920 * 1080) {
      return true;
    }
  }
  return false;
}

static FlView* new_view(FlDartProject* project) {
  constexpr char kRenderer[] = "FLUTTER_LINUX_RENDERER";
  // GTK loads it in any case.
  load_only_needed_driver();
  // Impeller needs a card, and draws gradients as hard steps with OpenGL.
  fl_dart_project_set_enable_impeller(project, FALSE);
  if (g_getenv(kRenderer) != nullptr || draws_with_card()) return fl_view_new(project);
  // It is only read here. Games must not get to see it.
  g_setenv(kRenderer, "software", TRUE);
  FlView* view = fl_view_new(project);
  g_unsetenv(kRenderer);
  return view;
}

// Called when first Flutter frame received.
static void first_frame_cb(MyApplication* self, FlView* view) {
  if (!self->unseen) gtk_widget_show(gtk_widget_get_toplevel(GTK_WIDGET(view)));
}

struct PickFileRequest {
  FlMethodCall* call;
};

static void pick_file_response(GtkNativeDialog* dialog,
                               gint response,
                               gpointer user_data) {
  PickFileRequest* request = static_cast<PickFileRequest*>(user_data);
  gchar* path = nullptr;
  if (response == GTK_RESPONSE_ACCEPT) {
    path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
  }
  if (path != nullptr && path[0] != '\0') {
    fl_method_call_respond_success(request->call,
                                   fl_value_new_string(path), nullptr);
  } else {
    fl_method_call_respond_success(request->call, fl_value_new_null(),
                                   nullptr);
  }
  g_object_unref(request->call);
  g_free(path);
  g_object_unref(dialog);
  g_free(request);
}

static void handle_pick_file(MyApplication* self, FlMethodCall* method_call,
                             GtkFileChooserAction action) {
  FlValue* args = fl_method_call_get_args(method_call);
  const gchar* title = "Choose file";
  if (args != nullptr && fl_value_get_type(args) == FL_VALUE_TYPE_MAP) {
    FlValue* value = fl_value_lookup_string(args, "title");
    if (value != nullptr && fl_value_get_type(value) == FL_VALUE_TYPE_STRING) {
      title = fl_value_get_string(value);
    }
  }
  GtkFileChooserNative* dialog = gtk_file_chooser_native_new(
      title, self->window, action, "_Open", "_Cancel");
  if (args != nullptr && fl_value_get_type(args) == FL_VALUE_TYPE_MAP) {
    FlValue* extensions = fl_value_lookup_string(args, "extensions");
    if (extensions != nullptr &&
        fl_value_get_type(extensions) == FL_VALUE_TYPE_LIST &&
        fl_value_get_length(extensions) > 0) {
      GtkFileFilter* filter = gtk_file_filter_new();
      gtk_file_filter_set_name(filter, "Supported files");
      for (size_t i = 0; i < fl_value_get_length(extensions); i++) {
        FlValue* ext = fl_value_get_list_value(extensions, i);
        if (ext != nullptr &&
            fl_value_get_type(ext) == FL_VALUE_TYPE_STRING) {
          gchar* pattern =
              g_strdup_printf("*.%s", fl_value_get_string(ext));
          gtk_file_filter_add_pattern(filter, pattern);
          g_free(pattern);
        }
      }
      gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);
    }
  }
  PickFileRequest* request = g_new0(PickFileRequest, 1);
  request->call = FL_METHOD_CALL(g_object_ref(method_call));
  gtk_native_dialog_set_modal(GTK_NATIVE_DIALOG(dialog), TRUE);
  g_signal_connect(dialog, "response", G_CALLBACK(pick_file_response),
                   request);
  gtk_native_dialog_show(GTK_NATIVE_DIALOG(dialog));
}

// Returns memory that is no longer used, which glibc does not do for threads.
static gpointer release_memory(gpointer) {
#ifdef __GLIBC__
  malloc_trim(0);
#endif
  return nullptr;
}

static gpointer set_memory_aside(gpointer) {
  give_back_memory();
  return nullptr;
}

// It can take some milliseconds, which would show in animations.
static gboolean release_memory_in_background(gpointer) {
  g_thread_unref(g_thread_new("trim", release_memory, nullptr));
  return G_SOURCE_REMOVE;
}

static void tell_dart(MyApplication* self, const char* what,
                      FlValue* argument = nullptr) {
  if (self->channel != nullptr) {
    fl_method_channel_invoke_method(self->channel, what, argument, nullptr,
                                    nullptr, nullptr);
  }
}

static bool name_exists(GDBusConnection* bus, const char* name) {
  g_autoptr(GVariant) answer = g_dbus_connection_call_sync(
      bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
      "org.freedesktop.DBus", "NameHasOwner", g_variant_new("(s)", name),
      G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, 500, nullptr, nullptr);
  gboolean exists = FALSE;
  if (answer != nullptr) g_variant_get(answer, "(b)", &exists);
  return exists;
}

static bool ask_tray(GDBusConnection* bus, const char* method) {
  g_autoptr(GVariant) answer = g_dbus_connection_call_sync(
      bus, kTrayName, kTrayPath, kTrayName, method, nullptr, nullptr,
      G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, nullptr, nullptr);
  return answer != nullptr;
}

// Starts the icon, which is a program of its own, or ends it. False when there
// is no tray to show it in.
static bool set_tray(MyApplication* self, const gchar* menu) {
  self->tray = FALSE;
  g_autoptr(GDBusConnection) bus =
      g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
  if (bus == nullptr) return false;
  if (menu == nullptr) {
    g_dbus_connection_call(bus, kTrayName, kTrayPath, kTrayName, "Quit", nullptr,
                           nullptr, G_DBUS_CALL_FLAGS_NO_AUTO_START, -1, nullptr,
                           nullptr, nullptr);
    return true;
  }
  if (!name_exists(bus, "org.kde.StatusNotifierWatcher")) return false;
  self->tray = TRUE;
  if (name_exists(bus, kTrayName)) {
    if (ask_tray(bus, "Reload")) return true;
    ask_tray(bus, "Quit");
    for (int i = 0; i < 50 && name_exists(bus, kTrayName); ++i) g_usleep(20000);
  }
  g_autofree gchar* self_path = g_file_read_link("/proc/self/exe", nullptr);
  if (self_path == nullptr) return false;
  g_autofree gchar* directory = g_path_get_dirname(self_path);
  g_autofree gchar* program =
      g_build_filename(directory, "libexec", "tintcade-tray", nullptr);
  const gchar* package = g_getenv("APPIMAGE");
  gchar* arguments[] = {program,
                        package != nullptr ? const_cast<gchar*>(package) : self_path,
                        const_cast<gchar*>(menu), nullptr};
  self->tray = g_spawn_async("/", arguments, nullptr, G_SPAWN_DEFAULT, nullptr,
                             nullptr, nullptr, nullptr);
  return self->tray;
}

// Without its icon nobody could bring the window back.
static bool tray_is_there(MyApplication* self) {
  if (!self->tray) return false;
  g_autoptr(GDBusConnection) bus =
      g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
  return bus != nullptr && name_exists(bus, kTrayName) &&
         name_exists(bus, "org.kde.StatusNotifierWatcher");
}

static gboolean window_closed(GtkWidget* window, GdkEvent*, gpointer data) {
  MyApplication* self = MY_APPLICATION(data);
  if (!tray_is_there(self)) return FALSE;
  gtk_widget_hide(window);
  // It quits as soon as nothing needs it any more.
  tell_dart(self, "windowClosed");
  return TRUE;
}

static void bus_method_call(GDBusConnection*, const gchar*, const gchar*,
                            const gchar*, const gchar* method,
                            GVariant* arguments, GDBusMethodInvocation* invocation, gpointer data) {
  MyApplication* self = MY_APPLICATION(data);
  g_dbus_method_invocation_return_value(invocation, nullptr);
  if (g_strcmp0(method, "Quit") == 0) {
    tell_dart(self, "quit");
  } else if (g_strcmp0(method, "Do") == 0) {
    const gchar* what = nullptr;
    g_variant_get(arguments, "(&s)", &what);
    g_autoptr(FlValue) value = fl_value_new_string(what);
    tell_dart(self, "do", value);
  } else if (self->window != nullptr) {
    tell_dart(self, "windowShown");
    gtk_widget_show(GTK_WIDGET(self->window));
    gtk_window_present(self->window);
    own_session_front(true);
    if (g_strcmp0(method, "Play") == 0) {
      const gchar* game = nullptr;
      g_variant_get(arguments, "(&s)", &game);
      g_autoptr(FlValue) value = fl_value_new_string(game);
      tell_dart(self, "play", value);
    } else if (g_strcmp0(method, "Page") == 0) {
      const gchar* page = nullptr;
      g_variant_get(arguments, "(&s)", &page);
      g_autoptr(FlValue) value = fl_value_new_string(page);
      tell_dart(self, "page", value);
    }
  }
}

static void bus_acquired(GDBusConnection* bus, const gchar*, gpointer data) {
  static const GDBusInterfaceVTable table = {bus_method_call, nullptr, nullptr, {}};
  g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(
      "<node><interface name='dev.noxygalaxy.tintcade.App'>"
      "<method name='Show'/><method name='Quit'/>"
      "<method name='Play'><arg type='s' direction='in'/></method>"
      "<method name='Page'><arg type='s' direction='in'/></method>"
      "<method name='Do'><arg type='s' direction='in'/></method>"
      "</interface></node>",
      nullptr);
  g_dbus_connection_register_object(bus, kAppPath, node->interfaces[0], &table,
                                    data, nullptr, nullptr);
}

static const char* argument_of(char** arguments, const char* name) {
  const size_t length = strlen(name);
  for (; arguments != nullptr && *arguments != nullptr; ++arguments) {
    if (!g_str_has_prefix(*arguments, name)) continue;
    if ((*arguments)[length] == '=') return *arguments + length + 1;
    if ((*arguments)[length] == '\0') return arguments[1];
  }
  return nullptr;
}

// The game in "--play <game>", or null.
static const char* game_to_play(char** arguments) {
  return argument_of(arguments, "--play");
}

// Shows the window of a Tintcade that already runs, maybe without one, and has
// it play a game.
static bool show_running(char** arguments) {
  g_autoptr(GDBusConnection) bus =
      g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
  if (bus == nullptr) return false;
  const auto ask = [&bus](const char* method, const char* what) {
    if (what == nullptr || !g_utf8_validate(what, -1, nullptr)) return false;
    g_autoptr(GVariant) answer = g_dbus_connection_call_sync(
        bus, kAppName, kAppPath, kAppName, method, g_variant_new("(s)", what),
        nullptr, G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr, nullptr);
    return answer != nullptr;
  };
  if (ask("Do", argument_of(arguments, "--do")) ||
      ask("Play", game_to_play(arguments)) ||
      ask("Page", argument_of(arguments, "--page"))) {
    return true;
  }
  g_autoptr(GVariant) answer = g_dbus_connection_call_sync(
      bus, kAppName, kAppPath, kAppName, "Show", nullptr, nullptr,
      G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr, nullptr);
  return answer != nullptr;
}

static void notify(FlValue* texts) {
  if (texts == nullptr || fl_value_get_type(texts) != FL_VALUE_TYPE_LIST ||
      fl_value_get_length(texts) != 2) {
    return;
  }
  FlValue* title = fl_value_get_list_value(texts, 0);
  FlValue* body = fl_value_get_list_value(texts, 1);
  if (fl_value_get_type(title) != FL_VALUE_TYPE_STRING ||
      fl_value_get_type(body) != FL_VALUE_TYPE_STRING) {
    return;
  }
  g_autoptr(GDBusConnection) bus =
      g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
  if (bus == nullptr) return;
  g_autofree gchar* safe = g_markup_escape_text(fl_value_get_string(body), -1);
  GVariantBuilder hints;
  g_variant_builder_init(&hints, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&hints, "{sv}", "desktop-entry",
                        g_variant_new_string(APPLICATION_ID));
  g_autoptr(GVariant) answer = g_dbus_connection_call_sync(
      bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
      "org.freedesktop.Notifications", "Notify",
      g_variant_new("(susssasa{sv}i)", "Tintcade", 0u, APPLICATION_ID,
                    fl_value_get_string(title), safe, nullptr, &hints, -1),
      nullptr, G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, nullptr);
}

static void platform_method_call(FlMethodChannel* channel,
                                 FlMethodCall* method_call,
                                 gpointer user_data) {
  (void)channel;
  MyApplication* self = MY_APPLICATION(user_data);
  const gchar* name = fl_method_call_get_name(method_call);
  if (g_strcmp0(name, "pickFile") == 0) {
    handle_pick_file(self, method_call, GTK_FILE_CHOOSER_ACTION_OPEN);
  } else if (g_strcmp0(name, "pickFolder") == 0) {
    handle_pick_file(self, method_call, GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER);
  } else if (g_strcmp0(name, "open") == 0) {
    open_files(self->window, method_call);
  } else if (g_strcmp0(name, "trimMemory") == 0) {
    g_thread_unref(g_thread_new("trim", set_memory_aside, nullptr));
    fl_method_call_respond_success(method_call, nullptr, nullptr);
  } else if (g_strcmp0(name, "releaseMemory") == 0) {
    release_memory_in_background(nullptr);
    fl_method_call_respond_success(method_call, nullptr, nullptr);
  } else if (g_strcmp0(name, "setTray") == 0) {
    // What its menu says, or nothing to take it away.
    FlValue* menu = fl_method_call_get_args(method_call);
    const bool wanted =
        menu != nullptr && fl_value_get_type(menu) == FL_VALUE_TYPE_STRING;
    g_autoptr(FlValue) done = fl_value_new_bool(
        set_tray(self, wanted ? fl_value_get_string(menu) : nullptr));
    fl_method_call_respond_success(method_call, done, nullptr);
  } else if (g_strcmp0(name, "notify") == 0) {
    notify(fl_method_call_get_args(method_call));
    fl_method_call_respond_success(method_call, nullptr, nullptr);
  } else {
    fl_method_call_respond_not_implemented(method_call, nullptr);
  }
}

// Implements GApplication::activate.
static void my_application_activate(GApplication* application) {
  MyApplication* self = MY_APPLICATION(application);

  GtkWindow* window =
      GTK_WINDOW(gtk_application_window_new(GTK_APPLICATION(application)));
  gtk_window_set_default_size(window, 1280, 720);
  gtk_window_set_title(window, "Tintcade");
  gtk_window_set_decorated(window, FALSE);
  gtk_window_set_resizable(window, FALSE);
  gtk_window_set_position(window, GTK_WIN_POS_CENTER);
  GdkGeometry geometry = {};
  geometry.min_width = 1280;
  geometry.min_height = 720;
  geometry.max_width = 1280;
  geometry.max_height = 720;
  gtk_window_set_geometry_hints(
      window, nullptr, &geometry,
      static_cast<GdkWindowHints>(GDK_HINT_MIN_SIZE | GDK_HINT_MAX_SIZE));
  self->window = window;
  // Before Flutter's own handler, which ends the app.
  g_signal_connect(window, "delete-event", G_CALLBACK(window_closed), self);
  if (!self->unseen) {
    g_bus_own_name(G_BUS_TYPE_SESSION, kAppName, G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE,
                   bus_acquired, nullptr, nullptr, self, nullptr);
  }

  g_autoptr(FlDartProject) project = fl_dart_project_new();
  fl_dart_project_set_dart_entrypoint_arguments(
      project, self->dart_entrypoint_arguments);

  FlView* view = new_view(project);
  GdkRGBA background_color;
  gdk_rgba_parse(&background_color, "#16131b");
  fl_view_set_background_color(view, &background_color);
  gtk_widget_show(GTK_WIDGET(view));
  gtk_container_add(GTK_CONTAINER(window),
                    quick_settings_around(window, GTK_WIDGET(view)));

  // Show the window when Flutter renders.
  // Requires the view to be realized so we can start rendering.
  g_signal_connect_swapped(view, "first-frame", G_CALLBACK(first_frame_cb),
                           self);
  gtk_widget_realize(GTK_WIDGET(view));

  fl_register_plugins(FL_PLUGIN_REGISTRY(view));

  FlEngine* engine = fl_view_get_engine(view);
  FlBinaryMessenger* messenger = fl_engine_get_binary_messenger(engine);
  g_autoptr(FlStandardMethodCodec) codec = fl_standard_method_codec_new();
  self->channel =
      fl_method_channel_new(messenger, "tintcade/platform",
                            FL_METHOD_CODEC(codec));
  fl_method_channel_set_method_call_handler(
      self->channel, platform_method_call, self, nullptr);

  couch_mode_register(window, messenger);
  own_session_start(window);

  gtk_widget_grab_focus(GTK_WIDGET(view));

  // Once the library is loaded and the start animation is over.
  g_timeout_add_seconds(10, release_memory_in_background, nullptr);
}

// Implements GApplication::local_command_line.
static gboolean my_application_local_command_line(GApplication* application,
                                                  gchar*** arguments,
                                                  int* exit_status) {
  MyApplication* self = MY_APPLICATION(application);
  // Strip out the first argument as it is the binary name.
  self->dart_entrypoint_arguments = g_strdupv(*arguments + 1);

  self->unseen = argument_of(self->dart_entrypoint_arguments, "--steam") != nullptr;
  if (!self->unseen && show_running(self->dart_entrypoint_arguments)) {
    *exit_status = 0;
    return TRUE;
  }

  g_autoptr(GError) error = nullptr;
  if (!g_application_register(application, nullptr, &error)) {
    g_warning("Failed to register: %s", error->message);
    *exit_status = 1;
    return TRUE;
  }

  g_application_activate(application);
  *exit_status = 0;

  return TRUE;
}

// Implements GApplication::startup.
static void my_application_startup(GApplication* application) {
  G_APPLICATION_CLASS(my_application_parent_class)->startup(application);
}

// Implements GApplication::shutdown.
static void my_application_shutdown(GApplication* application) {
  G_APPLICATION_CLASS(my_application_parent_class)->shutdown(application);
}

// Implements GObject::dispose.
static void my_application_dispose(GObject* object) {
  MyApplication* self = MY_APPLICATION(object);
  g_clear_object(&self->channel);
  g_clear_pointer(&self->dart_entrypoint_arguments, g_strfreev);
  G_OBJECT_CLASS(my_application_parent_class)->dispose(object);
}

static void my_application_class_init(MyApplicationClass* klass) {
  G_APPLICATION_CLASS(klass)->activate = my_application_activate;
  G_APPLICATION_CLASS(klass)->local_command_line =
      my_application_local_command_line;
  G_APPLICATION_CLASS(klass)->startup = my_application_startup;
  G_APPLICATION_CLASS(klass)->shutdown = my_application_shutdown;
  G_OBJECT_CLASS(klass)->dispose = my_application_dispose;
}

static void my_application_init(MyApplication* self) {}

MyApplication* my_application_new() {
  // Set the program name to the application ID, which helps various systems
  // like GTK and desktop environments map this running application to its
  // corresponding .desktop file. This ensures better integration by allowing
  // the application to be recognized beyond its binary name.
  g_set_prgname(APPLICATION_ID);

  return MY_APPLICATION(g_object_new(my_application_get_type(),
                                     "application-id", APPLICATION_ID, "flags",
                                     G_APPLICATION_NON_UNIQUE, nullptr));
}
