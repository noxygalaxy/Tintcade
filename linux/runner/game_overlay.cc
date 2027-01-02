#include <gdk/gdkx.h>
#include <gio/gunixsocketaddress.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <json-glib/json-glib.h>
#include "app_bus.h"
#include "gamescope.h"
#include "layer_shell.h"
#include "overlay_programs.h"
#include "overlay_quick.h"
#include "overlay_ui.h"
#include "pad_reader.h"
#include "screen_recording.h"
#include "steam_events.h"
#include "steam_social.h"
#include "steam_web_helper.h"
#include "steam_windows.h"
#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xfixes.h>
#include <malloc.h>
#include <sqlite3.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

enum class FocusKind { none, game, overlay, steam };

// Steamworks never tells us which profile a game asked for. With Steam's own
// overlay disabled, Steam opens the profile in its main window instead, so the
// id is recovered from the webhelper history and shown in our overlay.
struct ProfileWatch {
  const char* history = nullptr;
  Window game = None;   // Window to return to once the profile is known.
  gint64 since = 0;     // Wall clock, for matching history visits.
  gint64 deadline = 0;  // Monotonic; 0 while idle.
  bool returning = false;
};

// How long nothing may have the focus before the game counts as left.
constexpr gint64 kUnfocusedTime = 250 * G_USEC_PER_SEC / 1000;

struct Overlay {
  GtkWindow* popup = nullptr;
  OverlayUi* ui = nullptr;
  GdkDisplay* x11 = nullptr;
  bool layer = false;
  Gamescope* scope = nullptr;
  GtkWindow* quick_window = nullptr;
  QuickMenu* quick = nullptr;
  PadReader* pads = nullptr;
  // Closed, the window can still be there with what is pinned over the game.
  bool open = false;
  Display* display = nullptr;
  Window root = None;
  Window overlay_xid = None;
  unsigned long appid = 0;
  bool not_on_steam = false;
  int keycode = 0;
  unsigned int modifiers = 0;
  Atom steam_id = None;
  Atom net_desktop = None, net_current_desktop = None;
  Atom net_active_window = None;
  Atom net_pid = None;
  bool held = false;
  int xi_opcode = 0;
  // Modifiers followed through raw events, see on_shortcut_event().
  unsigned char modifier_keys[256] = {};
  unsigned int raw_modifiers = 0;

  // The top-level game window we are currently attached to, and the X11
  // window/key grabs we hold for it.
  Window game = None;
  Window overlay_focus = None;
  int last_x = 0, last_y = 0, last_width = 0, last_height = 0;
  Window window_grabbed = None;
  bool root_grabbed = false;
  gint64 root_retry_at = 0;
  gint64 window_retry_at = 0;
  gint64 focus_grace_until = 0;
  guint tick = 0;  // Looks at everything again.
  guint tick_wait = 0;
  gint64 lively_until = 0;
  gint64 unfocused_since = 0;  // 0 while the game or the overlay has it.
  // Taking the keyboard and mouse from the game while open.
  guint input_timer = 0;
  int input_tries = 0;
  bool pointer_taken = false;
  bool focus_taken = false;
  bool minimized = false;  // The game, by itself, because of that.
  // The keyboard is with a pinned panel while the overlay is closed.
  bool typing = false;
  bool clicks_watched = false;
  int program = -1;  // Gets the keyboard as soon as there is one to give.
  Window left_open = None;
  gint64 left_at = 0;
  Window last_game = None;
  gint64 active_changed_at = 0;
  Time last_event_time = CurrentTime;
  Time toggled_at = CurrentTime;

  // The other shortcuts, by KeyId. They are only followed through raw events,
  // so the game keeps seeing these keys.
  struct Shortcut {
    int keycode = 0;
    unsigned int modifiers = 0;
    bool held = false;
  };
  static constexpr int kShortcuts = 4;  // One for every KeyId.
  Shortcut shortcuts[kShortcuts];

  // Over a program that came in front of the game.
  GtkWidget* way_back = nullptr;
  Window way_back_to = None;
  // What the overlay looked like, between the game and a program on Wayland.
  GtkWidget* backdrop = nullptr;
  cairo_surface_t* backdrop_picture = nullptr;

  GtkWidget* crosshair = nullptr;
  GdkRectangle crosshair_place{};

  ProfileWatch profile;

  // Steam's browser is off while playing. With events_ready it stays off until
  // the game exits or the user goes to Steam, otherwise only while the game
  // has focus.
  enum class SteamBrowser { on, paused, unloaded };
  SteamBrowser steam_browser = SteamBrowser::on;
  gint64 steam_needed_until = 0;
  bool steam_held = false;
  // The user wants it gone for good, not just while playing.
  bool steam_browser_unwanted = false;

  // Overlay requests straight from Steam, see steam_events.h.
  const char* steam_root = nullptr;
  GSubprocess* events = nullptr;
  GDataInputStream* events_output = nullptr;
  bool events_ready = false;

  bool workspace_moved = false;
  GDataInputStream* workspace_input = nullptr;
  GSocketConnection* workspace_connection = nullptr;
  int compositor = 0;  // 1 niri, 2 Hyprland
  gint64 niri_workspace = -1;
  gint64 layer_focus_at = 0;
  gint64 opened_at = 0;
  bool popup_shortcut_down = false;
  guint layer_release_timer = 0;
  guint layer_hide_timer = 0;

  GString* input = nullptr;
  gboolean quit = FALSE;
};

static void overlay_log(const char* format, ...) {
  va_list args;
  va_start(args, format);
  std::fprintf(stderr, "tintcade-overlay: ");
  std::vfprintf(stderr, format, args);
  std::fprintf(stderr, "\n");
  std::fflush(stderr);
  va_end(args);
}

static void send_raw(const char* json) {
  std::fputs(json, stdout);
  std::fputc('\n', stdout);
  std::fflush(stdout);
}

static void send_action(const char* action) {
  gchar* message = g_strdup_printf(
      "{\"type\":\"action\",\"action\":\"%s\"}", action);
  send_raw(message);
  g_free(message);
}

static unsigned long cardinal(Display* d, Window w, Atom property,
                              unsigned long fallback = 0) {
  Atom type;
  int format;
  unsigned long count, remaining;
  unsigned char* bytes = nullptr;
  unsigned long value = fallback;
  if (XGetWindowProperty(d, w, property, 0, 1, False, XA_CARDINAL, &type,
                         &format, &count, &remaining, &bytes) == Success &&
      format == 32 && count == 1) {
    value = *reinterpret_cast<unsigned long*>(bytes);
  }
  if (bytes) XFree(bytes);
  return value;
}

// The window the window manager calls active: None for one that is not an X11
// window. False when it does not say.
static bool active_window(Overlay* o, Window* active) {
  Atom type = None;
  int format = 0;
  unsigned long count = 0, remaining = 0;
  unsigned char* bytes = nullptr;
  *active = None;
  const bool known =
      XGetWindowProperty(o->display, o->root, o->net_active_window, 0, 1, False,
                         XA_WINDOW, &type, &format, &count, &remaining,
                         &bytes) == Success &&
      format == 32 && count == 1;
  if (known) *active = *reinterpret_cast<unsigned long*>(bytes);
  if (bytes) XFree(bytes);
  return known;
}

// Unmanaged windows are on every workspace, so the overlay follows the game's.
static bool on_current_workspace(Overlay* o, Window window) {
  constexpr unsigned long kEvery = 0xFFFFFFFF;
  constexpr unsigned long kUnknown = kEvery - 1;
  const auto wanted = cardinal(o->display, window, o->net_desktop, kUnknown);
  const auto current =
      cardinal(o->display, o->root, o->net_current_desktop, kUnknown);
  return (wanted & kEvery) == kEvery || wanted == kUnknown ||
         current == kUnknown || wanted == current;
}

static void clear_layer_held(Overlay* o) {
  o->held = false;
  if (o->layer_release_timer != 0) {
    g_source_remove(o->layer_release_timer);
    o->layer_release_timer = 0;
  }
}

static void focus_window(Overlay* o, Window window);

static bool run_quiet(const char* command, gchar** output) {
  gchar* out = nullptr;
  gint status = 0;
  GError* error = nullptr;
  const bool started = g_spawn_command_line_sync(
      command, output != nullptr ? output : &out, nullptr, &status, &error);
  if (error != nullptr) g_clear_error(&error);
  if (!started) {
    if (output == nullptr) g_free(out);
    return false;
  }
  if (!g_spawn_check_wait_status(status, &error)) {
    if (error != nullptr) g_clear_error(&error);
    if (output == nullptr) g_free(out);
    return false;
  }
  if (output == nullptr) g_free(out);
  return true;
}

static bool focus_game_niri(Overlay* o) {
  if (o->game == None) return false;
  const pid_t pid =
      static_cast<pid_t>(cardinal(o->display, o->game, o->net_pid, 0));
  if (pid <= 0) return false;
  gchar* output = nullptr;
  if (!run_quiet("niri msg --json windows", &output)) return false;
  bool focused = false;
  JsonParser* parser = json_parser_new();
  if (json_parser_load_from_data(parser, output, -1, nullptr)) {
    JsonNode* root = json_parser_get_root(parser);
    if (root != nullptr && JSON_NODE_HOLDS_ARRAY(root)) {
      JsonArray* array = json_node_get_array(root);
      for (guint i = 0; i < json_array_get_length(array); ++i) {
        JsonNode* item = json_array_get_element(array, i);
        if (item == nullptr || !JSON_NODE_HOLDS_OBJECT(item)) continue;
        JsonObject* object = json_node_get_object(item);
        if (json_object_get_int_member_with_default(object, "pid", 0) != pid) {
          continue;
        }
        if (!json_object_has_member(object, "id")) break;
        const gint64 id = json_object_get_int_member(object, "id");
        gchar* command = g_strdup_printf(
            "niri msg action focus-window --id %" G_GINT64_FORMAT, id);
        GError* error = nullptr;
        if (g_spawn_command_line_async(command, &error)) {
          focused = true;
        } else if (error != nullptr) {
          g_clear_error(&error);
        }
        g_free(command);
        break;
      }
    }
  }
  g_object_unref(parser);
  g_free(output);
  return focused;
}

static bool focus_game_hyprland(Overlay* o) {
  if (o->game == None) return false;
  const pid_t pid =
      static_cast<pid_t>(cardinal(o->display, o->game, o->net_pid, 0));
  if (pid <= 0) return false;
  gchar* output = nullptr;
  if (!run_quiet("hyprctl -j clients", &output)) return false;
  bool focused = false;
  JsonParser* parser = json_parser_new();
  if (json_parser_load_from_data(parser, output, -1, nullptr)) {
    JsonNode* root = json_parser_get_root(parser);
    if (root != nullptr && JSON_NODE_HOLDS_ARRAY(root)) {
      JsonArray* array = json_node_get_array(root);
      for (guint i = 0; i < json_array_get_length(array); ++i) {
        JsonNode* item = json_array_get_element(array, i);
        if (item == nullptr || !JSON_NODE_HOLDS_OBJECT(item)) continue;
        JsonObject* object = json_node_get_object(item);
        if (json_object_get_int_member_with_default(object, "pid", 0) != pid) {
          continue;
        }
        if (!json_object_has_member(object, "address")) break;
        const gchar* address = json_object_get_string_member(object, "address");
        if (address == nullptr || *address == '\0') break;
        gchar* command = g_strdup_printf(
            "hyprctl dispatch focuswindow address:%s", address);
        GError* error = nullptr;
        if (g_spawn_command_line_async(command, &error)) {
          focused = true;
        } else if (error != nullptr) {
          g_clear_error(&error);
        }
        g_free(command);
        break;
      }
    }
  }
  g_object_unref(parser);
  g_free(output);
  return focused;
}

static void restore_layer_focus(Overlay* o) {
  if (!o->layer || o->scope != nullptr || o->game == None || o->workspace_moved) return;
  Window focus = None;
  int revert = 0;
  XGetInputFocus(o->display, &focus, &revert);
  if (focus == o->game) return;
  if (o->compositor == 1) {
    if (focus_game_niri(o)) return;
  } else if (o->compositor == 2) {
    if (focus_game_hyprland(o)) return;
  }
  focus_window(o, o->game);
}

static bool steam_window(Display* display, Window w) {
  XClassHint hint{};
  if (!XGetClassHint(display, w, &hint)) return false;
  const bool steam = hint.res_class && !g_ascii_strcasecmp(hint.res_class, "steam");
  XFree(hint.res_name);
  XFree(hint.res_class);
  return steam;
}

static bool steam_main_window(Display* display, Window w) {
  char* title = nullptr;
  if (!steam_window(display, w) || !XFetchName(display, w, &title)) return false;
  const bool main = g_strcmp0(title, "Steam") == 0;
  XFree(title);
  return main;
}

static bool environ_matches(pid_t pid, unsigned long appid) {
  std::ifstream env("/proc/" + std::to_string(pid) + "/environ",
                    std::ios::binary);
  if (!env) return false;
  const std::string wanted = std::to_string(appid);
  std::string entry;
  while (std::getline(env, entry, '\0')) {
    for (const char* key : {"SteamAppId=", "SteamGameId=", "STEAM_COMPAT_APP_ID=",
                            "TINTCADE_GAME_ID="}) {
      const size_t length = std::strlen(key);
      if (entry.compare(0, length, key) == 0 && entry.substr(length) == wanted) {
        return true;
      }
    }
  }
  return false;
}

static pid_t parent_pid(pid_t pid) {
  std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
  if (!stat) return 0;
  std::string line;
  std::getline(stat, line);
  const size_t close = line.rfind(')');
  if (close == std::string::npos || close + 2 >= line.size()) return 0;
  int ppid = 0;
  // Fields after ") ": state, ppid, ...
  if (std::sscanf(line.c_str() + close + 2, "%*c %d", &ppid) != 1) return 0;
  return ppid > 1 ? ppid : 0;
}

static bool pid_matches_game(pid_t first, unsigned long appid) {
  // Asked again and again while a window is in front. A program that has just
  // started can still get another environment.
  static pid_t known = 0;
  static bool matched = false;
  static gint64 until = 0;
  const gint64 now = g_get_monotonic_time();
  if (first == known && now < until) return matched;
  known = first;
  until = now + 2 * G_USEC_PER_SEC;
  matched = false;
  pid_t pid = first;
  // A window's _NET_WM_PID is usually the game process itself, but Proton
  // helpers and launchers can own the window. Check a few ancestors too.
  for (int depth = 0; pid > 1 && depth < 6; ++depth) {
    if (environ_matches(pid, appid)) return matched = true;
    const pid_t parent = parent_pid(pid);
    if (parent == pid) break;
    pid = parent;
  }
  return false;
}

// The program a window belongs to. Never its title, which can be private.
static gchar* window_class(Display* display, Window window) {
  XClassHint hint{};
  if (!XGetClassHint(display, window, &hint)) return nullptr;
  gchar* name = hint.res_class != nullptr && *hint.res_class != '\0'
                    ? g_strdup(hint.res_class)
                    : nullptr;
  if (hint.res_name != nullptr) XFree(hint.res_name);
  if (hint.res_class != nullptr) XFree(hint.res_class);
  return name;
}

static bool inside_overlay(Overlay* o, Window window) {
  while (window != None && window != PointerRoot && window != o->root) {
    if (window == o->overlay_xid) return true;
    Window root, parent, *children = nullptr;
    unsigned int count;
    if (!XQueryTree(o->display, window, &root, &parent, &children, &count)) break;
    if (children) XFree(children);
    window = parent;
  }
  return false;
}

// Sets other to the class of the X11 program that has the focus instead.
static FocusKind classify_focus(Overlay* o, Window* game, Window* steam,
                                gchar** other_class) {
  *game = None;
  *steam = None;
  Window w;
  int revert;
  XGetInputFocus(o->display, &w, &revert);
  // Programs in the overlay are part of it, whatever they are.
  if (overlay_ui_has_program(o->ui) && inside_overlay(o, w)) {
    return FocusKind::overlay;
  }
  while (w != None && w != PointerRoot && w != o->root) {
    if (o->overlay_xid != None && w == o->overlay_xid) {
      return FocusKind::overlay;
    }
    if (o->profile.history &&
        (o->game != None || o->profile.deadline != 0) &&
        steam_main_window(o->display, w)) {
      *steam = w;
      return FocusKind::steam;
    }
    if (o->steam_held && steam_window(o->display, w)) {
      *steam = w;
      return FocusKind::steam;
    }
    auto id = cardinal(o->display, w, o->steam_id);
    if (id == Gamescope::kUnknownApp) id = 0;
    // Proton gives games that are not on Steam an id of its own.
    const bool other = id != 0 && id != o->appid && !o->not_on_steam;
    const auto pid = id == o->appid || other ? 0 : cardinal(o->display, w, o->net_pid);
    if (id == o->appid ||
        (pid && pid_matches_game(static_cast<pid_t>(pid), o->appid))) {
      *game = w;
      return FocusKind::game;
    }
    if (*other_class == nullptr) *other_class = window_class(o->display, w);
    Window root, parent, *children = nullptr;
    unsigned int count;
    if (!XQueryTree(o->display, w, &root, &parent, &children, &count)) break;
    if (children) XFree(children);
    w = parent;
  }
  return FocusKind::none;
}

static bool profile_id_from_url(const char* url, char id[18]) {
  if (url == nullptr) return false;
  const char* marker = std::strstr(url, "steamcommunity.com/profiles/");
  if (marker == nullptr) return false;
  const char* digits = marker + std::strlen("steamcommunity.com/profiles/");
  for (int i = 0; i < 17; ++i) {
    if (!std::isdigit(static_cast<unsigned char>(digits[i]))) return false;
  }
  const char next = digits[17];
  if (next != '\0' && next != '/' && next != '?' && next != '#') return false;
  std::memcpy(id, digits, 17);
  id[17] = '\0';
  return true;
}

static bool profile_opened(const ProfileWatch& profile, char id[18]) {
  constexpr gint64 epoch = 11644473600000000LL;
  struct stat before{};
  if (stat(profile.history, &before) || !S_ISREG(before.st_mode)) return false;
  const gint64 written = before.st_mtim.tv_sec * G_USEC_PER_SEC +
                         before.st_mtim.tv_nsec / 1000;
  if (written < profile.since - 500000 || g_get_real_time() - written < 200000) {
    return false;
  }
  constexpr char query[] =
      "SELECT u.url FROM visits v JOIN urls u ON v.url = u.id "
      "WHERE v.visit_time BETWEEN ?1 AND ?2 AND v.from_visit = 0 "
      "AND (v.transition & 255) = 1 "
      "AND u.url LIKE '%steamcommunity.com/profiles/%' "
      "ORDER BY v.visit_time DESC LIMIT 8";
  sqlite3* db = nullptr;
  sqlite3_stmt* statement = nullptr;
  bool found = false;
  if (sqlite3_open_v2(profile.history, &db, SQLITE_OPEN_READONLY, "unix-none") == SQLITE_OK &&
      sqlite3_prepare_v2(db, query, -1, &statement, nullptr) == SQLITE_OK) {
    sqlite3_bind_int64(statement, 1, epoch + profile.since - 500000);
    sqlite3_bind_int64(statement, 2, epoch + profile.since + 4 * G_USEC_PER_SEC);
    while (sqlite3_step(statement) == SQLITE_ROW) {
      const unsigned char* url = sqlite3_column_text(statement, 0);
      if (url != nullptr &&
          profile_id_from_url(reinterpret_cast<const char*>(url), id)) {
        found = true;
        break;
      }
    }
  }
  sqlite3_finalize(statement);
  sqlite3_close(db);
  struct stat after{};
  return found && !stat(profile.history, &after) && before.st_ino == after.st_ino &&
         before.st_mtim.tv_sec == after.st_mtim.tv_sec &&
         before.st_mtim.tv_nsec == after.st_mtim.tv_nsec;
}

static guint32 event_time(Overlay* o) {
  const guint32 time = o->last_event_time;
  o->last_event_time = CurrentTime;
  if (time != CurrentTime) return time;
  GdkWindow* window = gtk_widget_get_window(GTK_WIDGET(o->popup));
  if (window != nullptr && !o->layer) return gdk_x11_get_server_time(window);
  return CurrentTime;
}

static void focus_window(Overlay* o, Window window) {
  if (window == None) return;
  GdkWindow* target = gdk_x11_window_foreign_new_for_display(
      o->x11, window);
  if (!target) return;
  const guint32 time = event_time(o);
  gdk_window_raise(target);
  gdk_window_focus(target, time);
  g_object_unref(target);
  o->focus_grace_until = g_get_monotonic_time() + 800 * G_USEC_PER_SEC / 1000;
}

static void position_popup(Overlay* o) {
  if (o->layer || o->game == None) return;
  GdkDisplay* display = o->x11;
  GdkWindow* game =
      gdk_x11_window_foreign_new_for_display(display, o->game);
  if (!game) return;
  int x = 0, y = 0, width = 0, height = 0;
  gdk_window_get_origin(game, &x, &y);
  gdk_window_get_geometry(game, nullptr, nullptr, &width, &height);
  if (width < 2 || height < 2) {
    g_object_unref(game);
    return;
  }
  const bool moved = x != o->last_x || y != o->last_y;
  const bool resized = width != o->last_width || height != o->last_height;
  if (moved) gtk_window_move(o->popup, x, y);
  if (resized) {
    overlay_ui_set_size(o->ui, width, height);
    gtk_window_resize(o->popup, width, height);
  }
  if (moved) overlay_ui_moved(o->ui);
  if (moved || resized) {
    o->last_x = x;
    o->last_y = y;
    o->last_width = width;
    o->last_height = height;
  }
  GdkWindow* popup = gtk_widget_get_window(GTK_WIDGET(o->popup));
  if (popup != nullptr && o->overlay_focus != o->game) {
    gdk_window_set_transient_for(popup, game);
    o->overlay_focus = o->game;
  }
  g_object_unref(game);
}

static bool modifiers_match(unsigned int state, unsigned int wanted) {
  const unsigned int locks = LockMask | Mod2Mask | Mod3Mask | Mod5Mask;
  // Bits above the eight modifiers hold mouse buttons and the active keyboard
  // layout; neither may stop the shortcut from matching.
  const unsigned int relevant = 0xffu & ~(locks & ~wanted);
  return (state & relevant) == wanted;
}

static bool grab_root(Overlay* o) {
  GdkDisplay* gdk = o->x11;
  gdk_x11_display_error_trap_push(gdk);
  for (unsigned int locks : {0u, static_cast<unsigned int>(LockMask),
                             static_cast<unsigned int>(Mod2Mask),
                             static_cast<unsigned int>(LockMask | Mod2Mask)}) {
    XGrabKey(o->display, o->keycode, o->modifiers | locks, o->root, True,
             GrabModeAsync, GrabModeAsync);
  }
  XSync(o->display, False);
  const int error = gdk_x11_display_error_trap_pop(gdk);
  if (error != 0) {
    XUngrabKey(o->display, o->keycode, AnyModifier, o->root);
    XSync(o->display, False);
    return false;
  }
  return true;
}

static bool grab_window(Overlay* o, Window window) {
  GdkDisplay* gdk = o->x11;
  gdk_x11_display_error_trap_push(gdk);
  for (unsigned int locks : {0u, static_cast<unsigned int>(LockMask),
                             static_cast<unsigned int>(Mod2Mask),
                             static_cast<unsigned int>(LockMask | Mod2Mask)}) {
    XGrabKey(o->display, o->keycode, o->modifiers | locks, window, True,
             GrabModeAsync, GrabModeAsync);
  }
  XSync(o->display, False);
  const int error = gdk_x11_display_error_trap_pop(gdk);
  if (error != 0) {
    XUngrabKey(o->display, o->keycode, AnyModifier, window);
    XSync(o->display, False);
    return false;
  }
  return true;
}

static void release_window_grab(Overlay* o) {
  if (o->window_grabbed == None) return;
  XUngrabKey(o->display, o->keycode, AnyModifier, o->window_grabbed);
  o->window_grabbed = None;
}

static void release_grabs(Overlay* o) {
  if (!o->root_grabbed && o->window_grabbed == None) return;
  if (o->root_grabbed) {
    XUngrabKey(o->display, o->keycode, AnyModifier, o->root);
    o->root_grabbed = false;
  }
  release_window_grab(o);
  XSync(o->display, False);
}

static void update_grabs(Overlay* o, bool wanted, gint64 now) {
  if (!wanted) {
    release_grabs(o);
    o->root_retry_at = 0;
    o->window_retry_at = 0;
    return;
  }
  // A root grab catches the shortcut no matter which window of the game has
  // focus, including transient/override-redirect game windows.
  if (!o->root_grabbed && now >= o->root_retry_at) {
    if (grab_root(o)) {
      o->root_grabbed = true;
      overlay_log("shortcut grabbed on root window");
    } else {
      o->root_retry_at = now + 2 * G_USEC_PER_SEC;
      if (o->window_grabbed == None) {
        overlay_log("root shortcut grab unavailable (another overlay may own it); trying window grab");
      }
    }
  }
  if (!o->root_grabbed && o->game != None &&
      o->window_grabbed != o->game && now >= o->window_retry_at) {
    if (grab_window(o, o->game)) {
      o->window_grabbed = o->game;
      overlay_log("shortcut grabbed on game window");
    } else {
      o->window_retry_at = now + 2 * G_USEC_PER_SEC;
    }
  }
}

static void send_visibility(Overlay* o, bool visible) {
  (void)o;
  send_action(visible ? "opened" : "closed");
}

// The window manager never hears of the overlay, as with Steam's own. The game
// stays the active window, so nothing else on the desktop reacts, and only its
// keys and clicks go to the overlay instead.
static bool grab_input(Overlay* o, GdkSeatCapabilities input) {
  GdkWindow* popup = gtk_widget_get_window(GTK_WIDGET(o->popup));
  return popup != nullptr &&
         gdk_seat_grab(gdk_display_get_default_seat(o->x11), popup, input, TRUE,
                       nullptr, nullptr, nullptr, nullptr) == GDK_GRAB_SUCCESS;
}

// Whether the shortcut is still pressed, and whether a mouse button is.
static void pressed_input(Overlay* o, bool* keys, bool* buttons) {
  char down[32];
  XQueryKeymap(o->display, down);
  const auto pressed = [&down](int key) {
    return (down[key / 8] & (1 << (key % 8))) != 0;
  };
  *keys = pressed(o->keycode);
  for (int key = 0; key < 256; ++key) {
    if ((o->modifier_keys[key] & o->modifiers) != 0 && pressed(key)) *keys = true;
  }
  Window root, child;
  int rx, ry, wx, wy;
  unsigned int state = 0;
  XQueryPointer(o->display, o->root, &root, &child, &rx, &ry, &wx, &wy, &state);
  *buttons = (state & (Button1Mask | Button2Mask | Button3Mask)) != 0;
}

// Raw events, which arrive no matter which window has the keyboard or mouse.
// Clicks only while there is something to learn from them.
static void select_raw_events(Overlay* o, bool clicks) {
  if (o->xi_opcode == 0) return;
  unsigned char mask[4] = {0};
  XISetMask(mask, XI_RawKeyPress);
  XISetMask(mask, XI_RawKeyRelease);
  if (clicks) XISetMask(mask, XI_RawButtonPress);
  XIEventMask event_mask;
  event_mask.deviceid = XIAllMasterDevices;
  event_mask.mask_len = sizeof(mask);
  event_mask.mask = mask;
  XISelectEvents(o->display, o->root, &event_mask, 1);
}

static void watch_clicks(Overlay* o, bool wanted) {
  if (o->clicks_watched == wanted) return;
  o->clicks_watched = wanted;
  select_raw_events(o, wanted);
}

// Some games minimize themselves then, or stop drawing.
static void take_focus(Overlay* o, const char* reason) {
  if (!o->focus_taken) overlay_log("the game loses the keyboard: %s", reason);
  o->focus_taken = true;
}

// The keyboard, for a program in the overlay or with -1 for the overlay itself.
static void focus_inside(Overlay* o, int program, Time time) {
  if (!o->focus_taken) {
    // The game does not notice.
    if (program >= 0) gtk_window_set_focus(o->popup, nullptr);
    overlay_ui_lend_keys(o->ui, program);
  } else if (program >= 0) {
    overlay_ui_focus_program(o->ui, program, time);
  } else {
    XSetInputFocus(o->display, o->overlay_xid, RevertToParent, time);
  }
}

// While the overlay holds the mouse and keyboard, no other program gets
// anything. With one inside the overlay X hands out the mouse as usual instead.
// The keys still come here, for the program to get them from us. One that does
// not take them that way needs the keyboard itself, so the game has to lose it.
static void share_input(Overlay* o) {
  gdk_seat_ungrab(gdk_display_get_default_seat(o->x11));
  o->pointer_taken = false;
  if (!o->focus_taken && !(overlay_ui_can_borrow(o->ui, -1) &&
                           grab_input(o, GDK_SEAT_CAPABILITY_KEYBOARD))) {
    overlay_ui_lend_keys(o->ui, -1);
    take_focus(o, "the program needs it");
  }
  if (o->focus_taken) focus_inside(o, -1, event_time(o));
  watch_clicks(o, true);
  if (o->program >= 0) {
    focus_inside(o, o->program, event_time(o));
    o->program = -1;
  }
}

static gboolean take_input(gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  ++o->input_tries;
  gdk_x11_display_error_trap_push(o->x11);
  bool keys = false, buttons = false;
  pressed_input(o, &keys, &buttons);
  if (!o->pointer_taken) {
    o->pointer_taken = grab_input(o, GDK_SEAT_CAPABILITY_ALL_POINTING);
  }
  // The game has to see the shortcut's keys go up, or it keeps running with
  // Shift down.
  bool done = false;
  if (overlay_ui_has_program(o->ui)) {
    // A game that holds the mouse only lets go of it with the keyboard.
    const bool held = !o->pointer_taken && !o->focus_taken;
    const bool ready =
        (!keys || o->input_tries > 60) && (!held || o->input_tries > 4);
    if (ready) {
      if (held) take_focus(o, "it holds the mouse");
      share_input(o);
    }
    gdk_x11_display_error_trap_pop_ignored(o->x11);
    if (!ready) return G_SOURCE_CONTINUE;
    o->input_timer = 0;
    return G_SOURCE_REMOVE;
  }
  if (o->pointer_taken && (!keys || o->input_tries > 60)) {
    done = grab_input(o, GDK_SEAT_CAPABILITY_ALL);
  }
  // The game holds the mouse or keyboard itself, which it only lets go of when
  // it loses the focus.
  if (!done && !o->focus_taken && !keys && !buttons && o->input_tries > 4) {
    take_focus(o, "it holds the mouse or keyboard");
    XSetInputFocus(o->display, o->overlay_xid, RevertToParent, event_time(o));
  }
  gdk_x11_display_error_trap_pop_ignored(o->x11);
  if (!done && o->input_tries < 250) return G_SOURCE_CONTINUE;
  if (!done) overlay_log("the game does not let go of the mouse or keyboard");
  o->input_timer = 0;
  return G_SOURCE_REMOVE;
}

static void start_input(Overlay* o) {
  if (o->layer) return;
  gdk_window_raise(gtk_widget_get_window(GTK_WIDGET(o->popup)));
  // The shortcut's own grab would keep the keys from the game.
  XUngrabKeyboard(o->display, CurrentTime);
  o->input_tries = 0;
  o->pointer_taken = false;
  // Already gone from the game when the user was typing into a pinned panel.
  o->focus_taken = o->typing && o->focus_taken;
  o->typing = false;
  if (o->input_timer == 0 && take_input(o) == G_SOURCE_CONTINUE) {
    o->input_timer = g_timeout_add(20, take_input, o);
  }
}

static void stop_input(Overlay* o) {
  if (o->layer) return;
  if (o->input_timer != 0) g_source_remove(o->input_timer);
  o->input_timer = 0;
  o->program = -1;
  overlay_ui_lend_keys(o->ui, -1);
  watch_clicks(o, false);
  gdk_seat_ungrab(gdk_display_get_default_seat(o->x11));
}

// Gives the keyboard to a pinned panel, or to the program in it.
static void start_typing(Overlay* o, int program) {
  if (o->open || o->layer || o->game == None) return;
  gdk_x11_display_error_trap_push(o->x11);
  o->typing = true;
  watch_clicks(o, true);
  o->focus_taken = !((program < 0 || overlay_ui_can_borrow(o->ui, program)) &&
                     grab_input(o, GDK_SEAT_CAPABILITY_KEYBOARD));
  focus_inside(o, program, event_time(o));
  gdk_x11_display_error_trap_pop_ignored(o->x11);
}

static void stop_typing(Overlay* o, bool refocus = true) {
  if (!o->typing) return;
  o->typing = false;
  watch_clicks(o, false);
  gtk_window_set_focus(o->popup, nullptr);
  overlay_ui_lend_keys(o->ui, -1);
  gdk_seat_ungrab(gdk_display_get_default_seat(o->x11));
  if (refocus && o->focus_taken) focus_window(o, o->game);
}

// Whether the pointer is over a text field. Programs say so through its shape.
static bool pointer_is_for_text(Overlay* o) {
  XFixesCursorImage* cursor = XFixesGetCursorImage(o->display);
  if (cursor == nullptr) return false;
  const std::string name = cursor->name != nullptr ? cursor->name : "";
  bool text = name == "text" || name == "xterm" || name == "ibeam";
  if (name.empty()) {
    int left = cursor->width, right = -1, top = cursor->height, bottom = -1;
    for (int y = 0; y < cursor->height; ++y) {
      for (int x = 0; x < cursor->width; ++x) {
        if (((cursor->pixels[y * cursor->width + x] >> 24) & 0xff) < 0x60) continue;
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
    }
    // Arrows and hands are wider, and an arrow points with its corner.
    text = right >= left && (right - left + 1) * 2 <= bottom - top + 1 &&
           cursor->yhot > top + 2;
  }
  XFree(cursor);
  return text;
}

// A click anywhere, while a program in the overlay or a pinned panel may have
// the keyboard.
static void on_click(Overlay* o) {
  Window root = None, child = None;
  int rx = 0, ry = 0, wx = 0, wy = 0;
  unsigned int state = 0;
  gdk_x11_display_error_trap_push(o->x11);
  XQueryPointer(o->display, o->root, &root, &child, &rx, &ry, &wx, &wy, &state);
  // Menus of a program are windows of their own.
  const bool menu =
      child != None && child != o->overlay_xid && overlay_ui_owns(o->ui, child);
  gdk_x11_display_error_trap_pop_ignored(o->x11);
  if (menu) return;
  if (!o->open) {
    if (child == o->overlay_xid) return;
    stop_typing(o);
    overlay_ui_close_menu(o->ui);
  } else if (child == o->overlay_xid && o->input_timer == 0 &&
             overlay_ui_program_at(o->ui, rx - o->last_x, ry - o->last_y) < 0) {
    focus_inside(o, -1, event_time(o));
  }
}

// After GTK saw the click: the field in a pinned panel wants the keyboard.
static gboolean on_pinned_click(gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  GtkWidget* focus = gtk_window_get_focus(o->popup);
  if (!o->open && focus != nullptr &&
      (GTK_IS_ENTRY(focus) || GTK_IS_TEXT_VIEW(focus))) {
    start_typing(o, -1);
  }
  return G_SOURCE_REMOVE;
}

static gboolean on_crosshair_draw(GtkWidget* widget, cairo_t* cr, gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
  cairo_paint(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
  int size = gtk_widget_get_allocated_width(widget);
  if (o->scope != nullptr) {
    const int width = size;
    size = overlay_ui_crosshair(o->ui);
    cairo_translate(cr, (width - size) / 2,
                    (gtk_widget_get_allocated_height(widget) - size) / 2);
  }
  overlay_ui_draw_crosshair(o->ui, cr, size);
  return TRUE;
}

// The crosshair has a small window of its own, so that one as large as the game
// does not have to stay on screen for it.
static void update_crosshair(Overlay* o) {
  const int size = o->game != None && !o->open ? overlay_ui_crosshair(o->ui) : 0;
  if (size == 0) {
    if (o->crosshair != nullptr) gtk_widget_destroy(o->crosshair);
    o->crosshair = nullptr;
    return;
  }
  int x = 0, y = 0, width = 0, height = 0;
  if (!o->layer) {
    Window root = None, child = None;
    unsigned int w = 0, h = 0, border = 0, depth = 0;
    gdk_x11_display_error_trap_push(o->x11);
    const bool found =
        XGetGeometry(o->display, o->game, &root, &x, &y, &w, &h, &border, &depth) &&
        XTranslateCoordinates(o->display, o->game, root, 0, 0, &x, &y, &child);
    if (gdk_x11_display_error_trap_pop(o->x11) != 0 || !found) return;
    width = static_cast<int>(w);
    height = static_cast<int>(h);
  }
  const GdkRectangle place{x + width / 2 - size / 2, y + height / 2 - size / 2, size,
                           size};
  if (o->crosshair == nullptr) {
    o->crosshair = gtk_window_new(o->layer ? GTK_WINDOW_TOPLEVEL : GTK_WINDOW_POPUP);
    GtkWindow* window = GTK_WINDOW(o->crosshair);
    gtk_window_set_title(window, "Tintcade crosshair");
    gtk_window_set_accept_focus(window, FALSE);
    gtk_widget_set_app_paintable(o->crosshair, TRUE);
    GdkVisual* visual =
        gdk_screen_get_rgba_visual(gtk_widget_get_screen(o->crosshair));
    if (visual != nullptr) gtk_widget_set_visual(o->crosshair, visual);
    g_signal_connect(o->crosshair, "draw", G_CALLBACK(on_crosshair_draw), o);
    if (o->scope != nullptr) {
      o->scope->make_overlay(window, 1);
    } else if (o->layer) {
      // Without an edge to hold on to it is in the middle.
      const LayerShell& shell = LayerShell::get();
      shell.init_for_window(window);
      shell.set_namespace(window, "tintcade-crosshair");
      shell.set_layer(window, LayerShell::kOverlay);
      shell.set_exclusive_zone(window, -1);
      shell.set_keyboard_mode(window, LayerShell::kNoKeyboard);
    }
    o->crosshair_place = {};
  }
  if (o->scope == nullptr && !gdk_rectangle_equal(&place, &o->crosshair_place)) {
    o->crosshair_place = place;
    if (!o->layer) gtk_window_move(GTK_WINDOW(o->crosshair), place.x, place.y);
    gtk_widget_set_size_request(o->crosshair, size, size);
    gtk_window_resize(GTK_WINDOW(o->crosshair), size, size);
  }
  gtk_widget_show(o->crosshair);
  cairo_region_t* nothing = cairo_region_create();
  gtk_widget_input_shape_combine_region(o->crosshair, nothing);
  cairo_region_destroy(nothing);
}

static void cancel_layer_hide(Overlay* o) {
  if (o->layer_hide_timer != 0) g_source_remove(o->layer_hide_timer);
  o->layer_hide_timer = 0;
}

static void finish_layer_hide(Overlay* o) {
  if (o->layer_hide_timer == 0) return;
  cancel_layer_hide(o);
  gtk_widget_hide(GTK_WIDGET(o->popup));
}

static void layer_keyboard(Overlay* o, bool on) {
  if (o->scope != nullptr) {
    o->scope->take_input(o->popup, on);
    return;
  }
  LayerShell::get().set_keyboard_mode(o->popup, on ? LayerShell::kExclusiveKeyboard
                                                   : LayerShell::kNoKeyboard);
}

static void hide_layer(Overlay* o) {
  layer_keyboard(o, false);
  GtkWidget* popup = GTK_WIDGET(o->popup);
  if (o->game == None || !gtk_widget_get_visible(popup) ||
      !gtk_window_is_active(o->popup)) {
    cancel_layer_hide(o);
    gtk_widget_hide(popup);
    return;
  }
  cairo_region_t* nothing = cairo_region_create();
  gtk_widget_input_shape_combine_region(popup, nothing);
  cairo_region_destroy(nothing);
  gtk_widget_queue_draw(popup);
  if (o->layer_hide_timer != 0) return;
  o->layer_hide_timer = g_timeout_add(
      250,
      [](gpointer data) -> gboolean {
        auto* o = static_cast<Overlay*>(data);
        o->layer_hide_timer = 0;
        gtk_widget_hide(GTK_WIDGET(o->popup));
        return G_SOURCE_REMOVE;
      },
      o);
}

// Shows the window when there is something to see. While the overlay is closed
// the game keeps the keyboard and every click outside pinned panels.
static void update_popup(Overlay* o) {
  GtkWidget* popup = GTK_WIDGET(o->popup);
  update_crosshair(o);
  if (o->crosshair != nullptr) gtk_widget_queue_draw(o->crosshair);
  if (o->game == None || (!o->open && !overlay_ui_has_pinned(o->ui))) {
    stop_typing(o, o->game != None);
    if (o->layer) {
      hide_layer(o);
    } else {
      gtk_widget_hide(popup);
    }
    return;
  }
  if (o->layer) {
    cancel_layer_hide(o);
    layer_keyboard(o, o->open);
  }
  gtk_window_set_accept_focus(o->popup, o->open);
  gtk_window_set_focus_on_map(o->popup, o->open);
  position_popup(o);
  gtk_widget_show(popup);
  // Set last, because showing the window for the first time resets it.
  cairo_region_t* region = o->open ? nullptr : overlay_ui_input_region(o->ui);
  gtk_widget_input_shape_combine_region(popup, region);
  if (region != nullptr) cairo_region_destroy(region);
}

static gboolean refresh_tick(gpointer data);

static void set_tick(Overlay* o, guint wait) {
  if (o->tick != 0 && o->tick_wait == wait) return;
  if (o->tick != 0) g_source_remove(o->tick);
  o->tick_wait = wait;
  o->tick = g_timeout_add(wait, refresh_tick, o);
}

// Something has just happened, and more can follow.
static void hurry(Overlay* o) {
  o->lively_until = g_get_monotonic_time() + G_USEC_PER_SEC;
  set_tick(o, 100);
}

static void show_overlay(Overlay* o, bool returning = false) {
  hurry(o);
  if (o->game == None || o->open) return;
  o->open = true;
  o->opened_at = g_get_monotonic_time();
  o->popup_shortcut_down = false;
  o->minimized = false;
  position_popup(o);
  overlay_ui_set_open(o->ui, true, returning);
  update_popup(o);
  // GTK would highlight the first button.
  gtk_window_set_focus(o->popup, nullptr);
  start_input(o);
  o->focus_grace_until = g_get_monotonic_time() + 900 * G_USEC_PER_SEC / 1000;
  overlay_log("opened");
  send_visibility(o, true);
}

static void hide_overlay(Overlay* o, bool refocus, bool leaving = false,
                         const char* from = "?") {
  hurry(o);
  if (!o->open) return;
  o->open = false;
  if (leaving) {
    // Before anything else: it is over the window the user went to.
    if (o->layer) {
      layer_keyboard(o, false);
    }
    gtk_widget_hide(GTK_WIDGET(o->popup));
    XFlush(o->display);
  }
  overlay_ui_set_open(o->ui, false, leaving);
  gtk_window_set_focus(o->popup, nullptr);
  stop_input(o);
  update_popup(o);
  if (o->layer) {
    o->raw_modifiers = 0;
    if (o->layer_release_timer != 0) {
      g_source_remove(o->layer_release_timer);
      o->layer_release_timer = 0;
    }
    if (g_strcmp0(from, "shortcut") == 0) {
      o->held = true;
      o->layer_release_timer = g_timeout_add(
          400,
          [](gpointer data) -> gboolean {
            auto* o = static_cast<Overlay*>(data);
            bool keys = false, buttons = false;
            pressed_input(o, &keys, &buttons);
            if (keys) return G_SOURCE_CONTINUE;
            o->layer_release_timer = 0;
            o->held = false;
            return G_SOURCE_REMOVE;
          },
          o);
    } else {
      o->held = false;
    }
    restore_layer_focus(o);
  } else if (refocus && o->focus_taken) {
    focus_window(o, o->game);
  }
  if (o->layer) o->layer_focus_at = g_get_monotonic_time() + 300 * G_USEC_PER_SEC / 1000;
  o->focus_grace_until = g_get_monotonic_time() + 900 * G_USEC_PER_SEC / 1000;
  overlay_log("closed (%s)", from);
  send_visibility(o, false);
}

static void toggle_overlay(Overlay* o) {
  if (o->open) {
    hide_overlay(o, true, false, "toggle");
  } else {
    show_overlay(o);
  }
}

static void load_modifier_keys(Overlay* o) {
  std::memset(o->modifier_keys, 0, sizeof(o->modifier_keys));
  XModifierKeymap* map = XGetModifierMapping(o->display);
  if (map == nullptr) return;
  for (int modifier = 0; modifier < 8; ++modifier) {
    for (int i = 0; i < map->max_keypermod; ++i) {
      const KeyCode key = map->modifiermap[modifier * map->max_keypermod + i];
      if (key != 0) o->modifier_keys[key] |= 1u << modifier;
    }
  }
  XFreeModifiermap(map);
}

static void hide_way_back(Overlay* o) {
  if (o->way_back != nullptr) gtk_widget_destroy(o->way_back);
  o->way_back = nullptr;
  o->way_back_to = None;
}

static void hide_backdrop(Overlay* o) {
  if (o->backdrop != nullptr) gtk_widget_destroy(o->backdrop);
  o->backdrop = nullptr;
  if (o->backdrop_picture != nullptr) cairo_surface_destroy(o->backdrop_picture);
  o->backdrop_picture = nullptr;
}

static void go_back_to_game(Overlay* o, GtkWidget* from) {
  // Its time decides whether the desktop lets the game come back.
  GdkWindow* window = from != nullptr ? gtk_widget_get_window(from) : nullptr;
  if (window != nullptr) o->last_event_time = gdk_x11_get_server_time(window);
  focus_window(o, o->way_back_to);
}

// A window of the desktop, unlike the overlay, which would be above everything.
static void show_backdrop(Overlay* o) {
  o->backdrop_picture = overlay_ui_picture(o->ui);
  o->backdrop = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  GtkWindow* window = GTK_WINDOW(o->backdrop);
  gtk_window_set_title(window, "Tintcade behind a program");
  gtk_window_set_decorated(window, FALSE);
  gtk_window_set_skip_taskbar_hint(window, TRUE);
  gtk_window_set_skip_pager_hint(window, TRUE);
  gtk_window_set_accept_focus(window, FALSE);
  gtk_widget_set_app_paintable(o->backdrop, TRUE);
  GdkVisual* visual =
      gdk_screen_get_rgba_visual(gtk_widget_get_screen(o->backdrop));
  if (visual != nullptr) gtk_widget_set_visual(o->backdrop, visual);
  gtk_widget_add_events(o->backdrop, GDK_BUTTON_PRESS_MASK);
  g_signal_connect(o->backdrop, "draw",
                   G_CALLBACK(+[](GtkWidget*, cairo_t* cr, gpointer data) -> gboolean {
                     cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
                     cairo_set_source_surface(
                         cr, static_cast<Overlay*>(data)->backdrop_picture, 0, 0);
                     cairo_paint(cr);
                     return TRUE;
                   }),
                   o);
  // A click next to the program goes on in the overlay itself.
  g_signal_connect(o->backdrop, "button-press-event",
                   G_CALLBACK(+[](GtkWidget*, GdkEventButton*, gpointer data) -> gboolean {
                     g_idle_add(
                         [](gpointer data) -> gboolean {
                           auto* o = static_cast<Overlay*>(data);
                           if (o->backdrop == nullptr) return G_SOURCE_REMOVE;
                           o->left_open = o->way_back_to;
                           o->left_at = g_get_monotonic_time();
                           go_back_to_game(o, o->backdrop);
                           return G_SOURCE_REMOVE;
                         },
                         data);
                     return TRUE;
                   }),
                   o);
  g_signal_connect(o->backdrop, "delete-event", G_CALLBACK(gtk_true), nullptr);
  gtk_window_move(window, o->last_x, o->last_y);
  gtk_window_set_default_size(window, o->last_width, o->last_height);
  gtk_widget_realize(o->backdrop);
  // Without a time it would be put below the game.
  gdk_x11_window_set_user_time(gtk_widget_get_window(o->backdrop), event_time(o));
  // The size of the screen without this would be cut to what the panels leave.
  GdkRectangle screen{};
  gdk_monitor_get_geometry(
      gdk_display_get_monitor_at_point(o->x11, o->last_x + o->last_width / 2,
                                       o->last_y + o->last_height / 2),
      &screen);
  if (screen.width == o->last_width && screen.height == o->last_height) {
    gtk_window_fullscreen(window);
  }
  gtk_widget_show(o->backdrop);
}

static void show_way_back(Overlay* o, Window game) {
  hide_way_back(o);
  o->way_back_to = game;
  o->way_back = gtk_window_new(GTK_WINDOW_POPUP);
  gtk_window_set_title(GTK_WINDOW(o->way_back), "Tintcade way back");
  gtk_widget_set_app_paintable(o->way_back, TRUE);
  GdkVisual* visual =
      gdk_screen_get_rgba_visual(gtk_widget_get_screen(o->way_back));
  if (visual != nullptr) gtk_widget_set_visual(o->way_back, visual);
  GtkWidget* bar = overlay_ui_way_back(
      o->ui,
      [](bool back, gpointer data) {
        // It must not go away while its own button is still at work.
        g_idle_add(
            back ? [](gpointer data) -> gboolean {
              auto* o = static_cast<Overlay*>(data);
              go_back_to_game(o, o->way_back);
              return G_SOURCE_REMOVE;
            }
                 : [](gpointer data) -> gboolean {
              hide_way_back(static_cast<Overlay*>(data));
              return G_SOURCE_REMOVE;
            },
            data);
      },
      o);
  gtk_container_add(GTK_CONTAINER(o->way_back), bar);
  gtk_widget_show_all(bar);
  int width = 0;
  gtk_widget_get_preferred_width(bar, nullptr, &width);
  gtk_window_move(GTK_WINDOW(o->way_back), o->last_x + (o->last_width - width) / 2,
                  o->last_y);
  gtk_widget_show(o->way_back);
}

// Right above the game, whatever else is in front of that.
static void lift_backdrop(Overlay* o, Window game) {
  if (o->backdrop == nullptr || game == None) return;
  XEvent event{};
  event.xclient.type = ClientMessage;
  event.xclient.window = GDK_WINDOW_XID(gtk_widget_get_window(o->backdrop));
  event.xclient.message_type = XInternAtom(o->display, "_NET_RESTACK_WINDOW", False);
  event.xclient.format = 32;
  event.xclient.data.l[0] = 2;  // Like a taskbar. Others are only listened to
                                // while they have the focus.
  event.xclient.data.l[1] = static_cast<long>(game);
  event.xclient.data.l[2] = Above;
  XSendEvent(o->display, o->root, False,
             SubstructureRedirectMask | SubstructureNotifyMask, &event);
  XFlush(o->display);
}

// It is there before the program is, so that the program comes on top.
static void update_backdrop(Overlay* o) {
  const bool wanted =
      o->way_back != nullptr || (o->open && overlay_ui_opens_program(o->ui));
  if (!wanted) {
    if (o->backdrop != nullptr) hide_backdrop(o);
  } else if (o->backdrop == nullptr && o->open && !o->layer) {
    show_backdrop(o);
  }
}

// It goes when the game is there again, closed, or on another workspace.
static void check_way_back(Overlay* o) {
  if (o->way_back == nullptr) return;
  if (o->game != None) {
    hide_way_back(o);
    return;
  }
  XWindowAttributes now{};
  if (!XGetWindowAttributes(o->display, o->way_back_to, &now)) {
    hide_way_back(o);
    return;
  }
  const bool here =
      !o->workspace_moved && on_current_workspace(o, o->way_back_to);
  gtk_widget_set_visible(o->way_back, here);
  if (o->backdrop != nullptr) gtk_widget_set_visible(o->backdrop, here);
}

static void detach_game(Overlay* o, const char* reason, bool to_wayland = false) {
  if (o->game != None) overlay_log("left the game: %s", reason);
  o->raw_modifiers = 0;
  stop_typing(o, false);
  if (o->open) {
    if (to_wayland && overlay_ui_left_game(o->ui)) {
      show_way_back(o, o->game);
      lift_backdrop(o, o->game);
      hide_overlay(o, false, true, "detach");
    } else {
      hide_overlay(o, false, true, "detach");
      o->left_open = o->game;
      o->left_at = g_get_monotonic_time();
    }
  }
  o->game = None;
  overlay_ui_set_game(o->ui, None);
  update_popup(o);
  o->overlay_focus = None;
  release_window_grab(o);
}

static void watch_profile(Overlay* o) {
  if (o->profile.history == nullptr || o->game == None) return;
  o->profile.game = o->game;
  o->profile.since = g_get_real_time();
  // Chromium can take around ten seconds to write its history.
  o->profile.deadline = g_get_monotonic_time() + 15 * G_USEC_PER_SEC;
  o->profile.returning = false;
}

static void return_to_game(Overlay* o) {
  // niri ignores activation requests from X11 clients.
  const char* niri[] = {"niri", "msg", "action", "focus-window-previous", nullptr};
  if (g_getenv("NIRI_SOCKET") != nullptr &&
      g_spawn_async(nullptr, const_cast<char**>(niri), nullptr,
                    static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH |
                                             G_SPAWN_STDOUT_TO_DEV_NULL |
                                             G_SPAWN_STDERR_TO_DEV_NULL),
                    nullptr, nullptr, nullptr, nullptr)) {
    return;
  }
  focus_window(o, o->profile.game);
}

// Returns true when the overlay should be shown for a profile.
static bool check_profile(Overlay* o, FocusKind kind, Window focused, gint64 now) {
  ProfileWatch& profile = o->profile;
  if (profile.deadline == 0) return false;
  if (now >= profile.deadline) {
    profile.deadline = 0;
    return false;
  }
  const bool in_game =
      kind == FocusKind::overlay ||
      (kind == FocusKind::game && focused == profile.game);
  if (profile.returning) {
    if (!in_game) return false;
    profile.deadline = 0;
    return true;
  }
  if (!in_game && kind != FocusKind::steam) return false;
  char id[18];
  if (!profile_opened(profile, id)) return false;
  overlay_log("the game opened a Steam profile");
  overlay_ui_open_profile(o->ui, id);
  if (in_game) {
    profile.deadline = 0;
    return true;
  }
  profile.returning = true;
  profile.deadline = now + 4 * G_USEC_PER_SEC;
  return_to_game(o);
  return false;
}

static void update_steam_browser(Overlay* o, gint64 now) {
  if (o->steam_browser_unwanted || o->scope != nullptr) return;
  using SteamBrowser = Overlay::SteamBrowser;
  const bool needed = o->profile.deadline != 0 || now < o->steam_needed_until;
  if (o->game != None && o->events_ready && !needed) o->steam_held = true;
  if (needed || (o->game == None && !o->steam_held)) {
    if (o->steam_browser == SteamBrowser::on) return;
    o->steam_browser = SteamBrowser::on;
    steam_web_helper_resume();
    overlay_log("Steam's browser is back on");
  } else if (o->steam_held && o->steam_browser != SteamBrowser::unloaded) {
    o->steam_browser = SteamBrowser::unloaded;
    steam_web_helper_unload();
    overlay_log("Steam's browser is off");
  } else if (o->steam_browser == SteamBrowser::on) {
    o->steam_browser = SteamBrowser::paused;
    steam_web_helper_pause();
    overlay_log("Steam's browser is paused");
  }
}

static void remove_steam_browser() {
  // Waits for Steam, so it cannot run in here.
  GError* error = nullptr;
  GSubprocess* process =
      g_subprocess_new(static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
                                                     G_SUBPROCESS_FLAGS_STDERR_SILENCE),
                       &error, "/proc/self/exe",
                       "--steam-browser", "off", nullptr);
  if (process == nullptr) {
    overlay_log("could not turn off Steam's browser: %s", error->message);
    g_clear_error(&error);
    return;
  }
  g_object_unref(process);
}

static void need_steam_browser(Overlay* o, int seconds) {
  const gint64 now = g_get_monotonic_time();
  o->steam_held = false;
  o->steam_needed_until = now + seconds * G_USEC_PER_SEC;
  update_steam_browser(o, now);
}

static void follow_steam_requests(Overlay* o);
static void send_steam_chat(Overlay* o, JsonObject* message);

static bool is_minimized(Overlay* o, Window window) {
  Atom type = None;
  int format = 0;
  unsigned long count = 0, left = 0;
  unsigned char* data = nullptr;
  const Atom state = XInternAtom(o->display, "WM_STATE", False);
  bool out = false;
  if (XGetWindowProperty(o->display, window, state, 0, 1, False, state, &type, &format,
                         &count, &left, &data) == Success &&
      type == state && format == 32 && count > 0) {
    out = *reinterpret_cast<long*>(data) == IconicState;
  }
  if (data != nullptr) XFree(data);
  return out;
}

// Changes come as events, and what follows them is looked for often. The rest of
// the time nothing happens, and the game shall have the processor to itself.
static void plan_tick(Overlay* o, FocusKind kind, bool active_known, gint64 now) {
  const bool visible = gtk_widget_get_visible(GTK_WIDGET(o->popup));
  guint wait = 1000;
  if (o->open || o->held || !active_known || now < o->lively_until ||
      now < o->focus_grace_until || o->profile.deadline != 0 ||
      (kind == FocusKind::none && o->game != None)) {
    wait = 100;
  } else if (visible || o->crosshair != nullptr || o->game == None) {
    wait = 300;
  }
  set_tick(o, wait);
}

static void close_quick(Overlay* o);
static void toggle_quick(Overlay* o, bool settings = false);

static void refresh(Overlay* o) {
  GdkDisplay* gdk = o->x11;
  gdk_x11_display_error_trap_push(gdk);
  const gint64 now = g_get_monotonic_time();

  Window focused_game = None;
  Window focused_steam = None;
  g_autofree gchar* other_class = nullptr;
  FocusKind kind =
      classify_focus(o, &focused_game, &focused_steam, &other_class);
  if (o->layer &&
      (o->open || (o->quick != nullptr && o->quick->is_open()))) {
    kind = FocusKind::overlay;
  }
  if (o->scope != nullptr) {
    GtkWindow* const ours[] = {o->popup, o->quick_window};
    const bool steam = o->scope->steam_wants_input(ours, 2);
    if (steam) {
      close_quick(o);
      hide_overlay(o, false, false, "Steam");
    }
    if (o->scope->steam_in_front() && !o->open) {
      close_quick(o);
      focused_game = None;
      kind = FocusKind::none;
      if (other_class == nullptr) other_class = g_strdup("Steam");
    }
  }
  Window active = None;
  const bool active_known = active_window(o, &active);
  // The window manager names the next window before the focus gets there.
  if (kind == FocusKind::none && active != None &&
      active == (o->game != None ? o->game : o->last_game) &&
      now - o->active_changed_at < kUnfocusedTime) {
    kind = FocusKind::game;
    focused_game = active;
  }

  // CS2 runs natively, so there is no Proton trace to announce the request;
  // Steam taking focus from the game is the only sign.
  if (kind == FocusKind::steam && o->appid == 730 && o->game != None &&
      o->profile.deadline == 0 && !o->events_ready) {
    watch_profile(o);
  }

  const bool elsewhere =
      o->game != None &&
      (o->workspace_moved || !on_current_workspace(o, o->game));
  if (elsewhere) {
    kind = FocusKind::none;
    o->focus_grace_until = 0;
  }
  const bool switched = active_known && active != o->game;
  const bool visible = gtk_widget_get_visible(GTK_WIDGET(o->popup));
  if (kind != FocusKind::none) {
    o->unfocused_since = 0;
  } else if (o->unfocused_since == 0) {
    o->unfocused_since = now;
  }

  const bool layer_focus_lost =
      o->layer && o->game != None && kind == FocusKind::none &&
      other_class == nullptr && (active == None || active == o->game);

  switch (kind) {
    case FocusKind::game:
      o->focus_grace_until = 0;
      if (o->game != focused_game) {
        // A game that goes on in another window keeps the overlay open.
        const bool stays = o->open;
        if (stays) {
          release_window_grab(o);
        } else {
          detach_game(o, "it has another window");
        }
        o->game = focused_game;
        o->workspace_moved = false;
        o->window_retry_at = 0;
        load_modifier_keys(o);
        overlay_ui_set_game(o->ui, o->game);
        update_popup(o);
        overlay_log("attached to game window 0x%lx", o->game);
        // What does not depend on the moment is ready before the first opening.
        g_idle_add_full(
            G_PRIORITY_LOW,
            [](gpointer data) -> gboolean {
              auto* o = static_cast<Overlay*>(data);
              if (o->game != None && !o->open) position_popup(o);
              return G_SOURCE_REMOVE;
            },
            o, nullptr);
        // It was open when the user left the game, or when the game closed one
        // window to go on in the next.
        if (!stays && o->left_open != None &&
            (o->left_open == o->game || now - o->left_at < 2 * G_USEC_PER_SEC)) {
          show_overlay(o, true);
        }
        o->left_open = None;
        // Steam is certainly running by now.
        follow_steam_requests(o);
        if (o->steam_browser_unwanted && o->last_game != o->game) {
          remove_steam_browser();
        }
        o->last_game = o->game;
      }
      break;
    case FocusKind::overlay:
      break;
    case FocusKind::steam:
      o->steam_held = false;
      detach_game(o, "Steam has the focus");
      break;
    case FocusKind::none:
      if (elsewhere) {
        detach_game(o, "it is on another workspace");
      } else if (layer_focus_lost) {
        if (now >= o->layer_focus_at) {
          restore_layer_focus(o);
          o->layer_focus_at = now + 300 * G_USEC_PER_SEC / 1000;
        }
      } else if ((o->open && switched) ||
                 (now >= o->focus_grace_until &&
                  (other_class != nullptr || (visible && switched) ||
                   now - o->unfocused_since >= kUnfocusedTime))) {
        // What can be seen has to go at once. Otherwise there is time to wait:
        // focus can be nowhere for a moment, such as when a game changes its
        // resolution.
        g_autofree gchar* reason =
            other_class != nullptr
                ? g_strdup_printf("%s has the focus", other_class)
                : g_strdup("no X11 window has the focus");
        detach_game(o, reason, other_class == nullptr);
      }
      break;
  }

  if (o->held && !o->layer &&
      XEventsQueued(o->display, QueuedAfterReading) == 0) {
    // Its release can go to the game instead.
    bool keys = false, buttons = false;
    pressed_input(o, &keys, &buttons);
    o->held = keys;
  }
  if (o->open && o->game != None && !o->minimized && is_minimized(o, o->game)) {
    o->minimized = true;
    overlay_log("the game minimized itself");
  }
  if (check_profile(o, kind, focused_game, now)) show_overlay(o);
  if (gtk_widget_get_visible(GTK_WIDGET(o->popup))) position_popup(o);
  if (o->crosshair != nullptr) update_crosshair(o);
  check_way_back(o);
  update_backdrop(o);
  update_grabs(o, o->game != None, now);
  update_steam_browser(o, now);
  plan_tick(o, kind, active_known, now);
  gdk_x11_display_error_trap_pop_ignored(gdk);
}

static gboolean refresh_once(gpointer data) {
  refresh(static_cast<Overlay*>(data));
  return G_SOURCE_REMOVE;
}

static gboolean refresh_tick(gpointer data) {
  refresh(static_cast<Overlay*>(data));
  return G_SOURCE_CONTINUE;
}

static void on_other_shortcut(Overlay* o, int keycode, bool press) {
  for (int id = 0; id < Overlay::kShortcuts; ++id) {
    Overlay::Shortcut& shortcut = o->shortcuts[id];
    if (shortcut.keycode == 0 || shortcut.keycode != keycode) continue;
    const bool repeated = press && shortcut.held;
    shortcut.held = press;
    if (!press || repeated ||
        !modifiers_match(o->raw_modifiers, shortcut.modifiers)) {
      continue;
    }
    refresh(o);
    if (o->game == None) return;
    overlay_ui_shortcut(o->ui, id);
    return;
  }
}

static gboolean on_shortcut_event(Overlay* o, XEvent* e, bool* handled) {
  *handled = false;
  if (o->layer && o->open) return false;
  if (e->type == GenericEvent && o->xi_opcode != 0 &&
      e->xgeneric.extension == o->xi_opcode) {
    // Games that grab the keyboard starve our passive grab, but raw events
    // still arrive. GDK has already claimed the cookie data for its filters.
    const auto* raw = static_cast<const XIRawEvent*>(e->xcookie.data);
    if (raw == nullptr || raw->detail < 0 || raw->detail > 255) return false;
    if (e->xcookie.evtype == XI_RawButtonPress) {
      if (raw->detail <= 3) on_click(o);
      return false;
    }
    if (e->xcookie.evtype == XI_ButtonPress) {
      const auto* click = static_cast<const XIDeviceEvent*>(e->xcookie.data);
      if (!o->open && !o->typing && click->event == o->overlay_xid) {
        g_idle_add_full(G_PRIORITY_LOW, on_pinned_click, o, nullptr);
      }
      return false;
    }
    const unsigned int modifier = o->modifier_keys[raw->detail];
    if (e->xcookie.evtype == XI_RawKeyPress) {
      o->raw_modifiers |= modifier;
    } else if (e->xcookie.evtype == XI_RawKeyRelease) {
      o->raw_modifiers &= ~modifier;
    }
    if (e->xcookie.evtype == XI_RawKeyPress ||
        e->xcookie.evtype == XI_RawKeyRelease) {
      on_other_shortcut(o, raw->detail, e->xcookie.evtype == XI_RawKeyPress);
    }
    if (raw->detail != o->keycode) return false;
    if (e->xcookie.evtype == XI_RawKeyRelease) {
      if (o->layer) {
        clear_layer_held(o);
      } else {
        o->held = false;
      }
    } else if (e->xcookie.evtype == XI_RawKeyPress && !o->held) {
      Window root, child;
      int rx, ry, wx, wy;
      unsigned int state = 0;
      XQueryPointer(o->display, o->root, &root, &child, &rx, &ry, &wx, &wy,
                    &state);
      // The queried state is the current one. On a busy system the modifier may
      // already be up again, so the state followed so far counts as well.
      if (!modifiers_match(state, o->modifiers) &&
          !modifiers_match(o->raw_modifiers, o->modifiers)) {
        return false;
      }
      refresh(o);
      if (o->game == None) return false;
      o->held = true;
      if (raw->time == o->toggled_at) return false;
      o->last_event_time = o->toggled_at = raw->time;
      toggle_overlay(o);
    }
    return false;
  }
  if (e->type != KeyPress && e->type != KeyRelease) return false;
  const bool press = e->type == KeyPress;
  if (e->xkey.keycode == o->keycode &&
      modifiers_match(e->xkey.state, o->modifiers)) {
    *handled = true;
    // The same press also arrives as a raw event.
    if (press && !o->held && e->xkey.time != o->toggled_at) {
      o->last_event_time = o->toggled_at = e->xkey.time;
      toggle_overlay(o);
    }
    o->held = press;
    return true;
  }
  return false;
}

static GdkFilterReturn event_filter(GdkXEvent* raw, GdkEvent*, gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  auto* event = static_cast<XEvent*>(raw);
  if (o->scope != nullptr && event->xany.display != o->display) {
    return GDK_FILTER_CONTINUE;
  }
  if (event->type == PropertyNotify && event->xproperty.window == o->root &&
      event->xproperty.atom == o->net_current_desktop) {
    hurry(o);
    refresh(o);
    return GDK_FILTER_CONTINUE;
  }
  if (event->type == PropertyNotify && event->xproperty.window == o->root &&
      event->xproperty.atom == o->net_active_window) {
    o->active_changed_at = g_get_monotonic_time();
    hurry(o);
    refresh(o);
    // The focus itself can follow a moment later.
    for (const guint wait : {8, 30}) g_timeout_add(wait, refresh_once, o);
    return GDK_FILTER_CONTINUE;
  }
  const int program = overlay_ui_x11_event(o->ui, event);
  if (program >= 0) {
    // Playing goes on while a pinned program is only clicked.
    if (o->open) {
      focus_inside(o, program, event->xbutton.time);
    } else if (pointer_is_for_text(o)) {
      start_typing(o, program);
    }
    return GDK_FILTER_REMOVE;
  }
  if (event->type == GenericEvent && o->xi_opcode != 0 && !o->focus_taken &&
      event->xgeneric.extension == o->xi_opcode &&
      (event->xcookie.evtype == XI_KeyPress || event->xcookie.evtype == XI_KeyRelease)) {
    const auto* key = static_cast<const XIDeviceEvent*>(event->xcookie.data);
    const bool shortcut =
        key != nullptr && key->detail == o->keycode &&
        modifiers_match(static_cast<unsigned int>(key->mods.effective), o->modifiers);
    if (key != nullptr && !shortcut && overlay_ui_pass_key(o->ui, key)) {
      return GDK_FILTER_REMOVE;
    }
  }
  bool handled = false;
  on_shortcut_event(o, event, &handled);
  return handled ? GDK_FILTER_REMOVE : GDK_FILTER_CONTINUE;
}

static gboolean on_popup_key(GtkWidget*, GdkEventKey* event, gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  if (overlay_ui_key(o->ui, event)) return TRUE;
  if (event->hardware_keycode == o->keycode) {
    if (modifiers_match(event->state, o->modifiers)) {
      if (o->layer) {
        const bool repeated = o->popup_shortcut_down;
        o->popup_shortcut_down = true;
        if (repeated ||
            g_get_monotonic_time() - o->opened_at < 150 * 1000) {
          return TRUE;
        }
      }
      // Otherwise the raw events do it.
      if (o->layer || o->xi_opcode == 0) {
        hide_overlay(o, true, false, "shortcut");
      }
      return TRUE;  // The shortcut itself must not move keyboard focus.
    }
  }
  if (event->keyval != GDK_KEY_Escape) return FALSE;
  o->last_event_time = event->time;
  if (o->typing) stop_typing(o);
  hide_overlay(o, true, false, "escape");
  return TRUE;
}

static gboolean on_popup_key_release(GtkWidget*, GdkEventKey* event,
                                     gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  if (!o->layer || event->hardware_keycode != o->keycode) return FALSE;
  o->popup_shortcut_down = false;
  clear_layer_held(o);
  return FALSE;
}

static gboolean on_popup_focus_out(GtkWidget*, GdkEvent*, gpointer data) {
  finish_layer_hide(static_cast<Overlay*>(data));
  return FALSE;
}

static gboolean on_popup_delete(GtkWidget*, GdkEvent*, gpointer data) {
  hide_overlay(static_cast<Overlay*>(data), true, false, "delete");
  return TRUE;
}

static void process_message(Overlay* o, const char* line) {
  const size_t length = std::strlen(line);
  if (length == 0) return;
  JsonParser* parser = json_parser_new();
  GError* error = nullptr;
  if (!json_parser_load_from_data(parser, line, -1, &error)) {
    overlay_log("invalid message from host: %s",
                error != nullptr ? error->message : "parse error");
    if (error != nullptr) g_clear_error(&error);
    g_object_unref(parser);
    return;
  }
  JsonNode* root = json_parser_get_root(parser);
  if (root == nullptr || !JSON_NODE_HOLDS_OBJECT(root)) {
    g_object_unref(parser);
    return;
  }
  JsonObject* object = json_node_get_object(root);
  const gchar* type = json_object_has_member(object, "type") &&
                              json_object_get_string_member(object, "type")
                          ? json_object_get_string_member(object, "type")
                          : "";
  if (g_strcmp0(type, "quit") == 0) {
    o->quit = TRUE;
    gtk_main_quit();
    g_object_unref(parser);
    return;
  }
  if (g_strcmp0(type, "log") == 0) {
    const gchar* message = json_object_has_member(object, "message")
                               ? json_object_get_string_member(object, "message")
                               : "";
    overlay_log("host: %s", message ? message : "");
    g_object_unref(parser);
    return;
  }
  if (g_strcmp0(type, "command") == 0) {
    const gchar* command = json_object_has_member(object, "command") &&
                                   json_object_get_string_member(object, "command")
                               ? json_object_get_string_member(object, "command")
                               : "";
    if (g_strcmp0(command, "open") == 0) {
      const gchar* request = json_object_has_member(object, "request")
                                 ? json_object_get_string_member(object, "request")
                                 : nullptr;
      // Steam tells us the same thing, including which profile it is about.
      if (request != nullptr && o->events_ready) {
        g_object_unref(parser);
        return;
      }
      if (o->ui != nullptr) overlay_ui_receive(o->ui, object);
      refresh(o);
      if (g_strcmp0(request, "user") == 0 ||
          g_strcmp0(request, "webPage") == 0) {
        watch_profile(o);
      }
      if (request != nullptr) {
        need_steam_browser(o, 15);
      }
      show_overlay(o);
      g_object_unref(parser);
      return;
    }
    if (g_strcmp0(command, "close") == 0) {
      hide_overlay(o, true, false, "host");
      g_object_unref(parser);
      return;
    }
  }
  if (g_strcmp0(type, "quick") == 0) {
    toggle_quick(o, json_object_get_boolean_member_with_default(
                        object, "settings", FALSE));
    g_object_unref(parser);
    return;
  }
  if (g_strcmp0(type, "steam_chat") == 0) {
    send_steam_chat(o, object);
    g_object_unref(parser);
    return;
  }
  // init / profile / toast / commands are handled by the native GTK UI.
  if (o->ui != nullptr) overlay_ui_receive(o->ui, object);
  g_object_unref(parser);
}

static void open_view(Overlay* o, const char* view) {
  JsonObject* command = json_object_new();
  json_object_set_string_member(command, "type", "command");
  json_object_set_string_member(command, "command", "open");
  json_object_set_string_member(command, "view", view);
  overlay_ui_receive(o->ui, command);
  json_object_unref(command);
}

static void on_steam_request(Overlay* o, guint64 steam_id, guint64 appid,
                             const char* dialog) {
  refresh(o);
  // Not from this game, or the user already left it: Steam handles it.
  if (o->game == None || o->ui == nullptr) return;

  // The high half of a personal account's ID is always the same.
  constexpr guint64 kPerson = 0x01100001;
  char id[18] = "";
  if ((steam_id >> 32) == kPerson) {
    g_snprintf(id, sizeof(id), "%" G_GUINT64_FORMAT, steam_id);
  } else {
    profile_id_from_url(dialog, id);
  }
  const char* view = nullptr;
  if (g_ascii_strcasecmp(dialog, "friends") == 0 ||
      g_ascii_strcasecmp(dialog, "players") == 0) {
    view = "friends";
  } else if (g_ascii_strcasecmp(dialog, "achievements") == 0 ||
             g_ascii_strcasecmp(dialog, "stats") == 0) {
    view = "achievements";
  }

  if (id[0] == '\0' && view == nullptr) {
    std::string page;
    if (g_ascii_strcasecmp(dialog, "store") == 0) {
      page = "https://store.steampowered.com/";
      if (appid != 0) page += "app/" + std::to_string(appid);
    } else if (g_str_has_prefix(dialog, "https://") ||
               g_str_has_prefix(dialog, "http://")) {
      page = dialog;
    }
    if (!page.empty() && open_outside(page.c_str())) {
      overlay_log("opened a page from the game in the default browser");
      return;
    }
    // Invites only exist in Steam, which has to start its browser again.
    overlay_log("the game asked for something only Steam can show");
    need_steam_browser(o, 60);
    return;
  }
  overlay_log("the game asked for %s", id[0] != '\0' ? "a profile" : view);
  if (id[0] != '\0') {
    overlay_ui_open_profile(o->ui, id);
  } else {
    open_view(o, view);
  }
  show_overlay(o);
}

// Tells Tintcade about Steam's chat.
static void report_chat(const char* event, const std::string& id,
                        const std::string& text) {
  JsonObject* object = json_object_new();
  json_object_set_string_member(object, "type", "action");
  json_object_set_string_member(object, "action", "steam_chat");
  json_object_set_string_member(object, "event", event);
  json_object_set_string_member(object, "id", id.c_str());
  json_object_set_string_member(object, "text", text.c_str());
  JsonNode* node = json_node_init_object(json_node_alloc(), object);
  json_object_unref(object);
  gchar* line = json_to_string(node, FALSE);
  send_raw(line);
  g_free(line);
  json_node_unref(node);
}

static void send_steam_chat(Overlay* o, JsonObject* message) {
  const char* number = json_object_get_string_member_with_default(message, "number", "");
  const char* id = json_object_get_string_member_with_default(message, "id", "");
  const char* text = json_object_get_string_member_with_default(message, "text", "");
  // Without a text it is an invite to the game.
  const bool invite = *text == '\0';
  bool written = false;
  if (o->events != nullptr && o->events_ready &&
      g_subprocess_get_stdin_pipe(o->events) != nullptr) {
    gchar* encoded = g_base64_encode(reinterpret_cast<const guchar*>(text),
                                     std::strlen(text));
    const std::string line =
        invite ? std::string("invite ") + number + " " + id + "\n"
               : std::string("send ") + number + " " + id + " " + encoded + "\n";
    g_free(encoded);
    written = g_output_stream_write_all(g_subprocess_get_stdin_pipe(o->events),
                                        line.data(), line.size(), nullptr,
                                        nullptr, nullptr);
  }
  if (!written) report_chat("sent", number, "0");
}

static void on_events_line(GObject* source, GAsyncResult* result, gpointer data) {
  GError* error = nullptr;
  gchar* line = g_data_input_stream_read_line_finish(
      G_DATA_INPUT_STREAM(source), result, nullptr, &error);
  if (line == nullptr) {
    // Steam closed or cannot be followed; the older ways still work.
    g_clear_error(&error);
    auto* o = static_cast<Overlay*>(data);
    if (o->events_ready) overlay_log("Steam's requests ended");
    o->events_ready = false;
    report_chat("off", "", "");
    g_clear_object(&o->events_output);
    g_clear_object(&o->events);
    return;
  }
  auto* o = static_cast<Overlay*>(data);
  if (g_strcmp0(line, "ready") == 0) {
    o->events_ready = true;
    overlay_log("listening for requests from Steam");
  } else if (g_str_has_prefix(line, "request ")) {
    char* rest = nullptr;
    const guint64 id = g_ascii_strtoull(line + std::strlen("request "), &rest, 10);
    const guint64 appid = g_ascii_strtoull(rest, &rest, 10);
    if (*rest == ' ') on_steam_request(o, id, appid, rest + 1);
  } else if (g_strcmp0(line, "chat") == 0) {
    report_chat("on", "", "");
  } else if (g_str_has_prefix(line, "friends ")) {
    report_chat("friends", "", line + std::strlen("friends "));
  } else if (g_strcmp0(line, "invites") == 0) {
    report_chat("invites", "", "");
  } else if (g_strcmp0(line, "reading") == 0) {
    report_chat("reading", "", "");
  } else if (g_str_has_prefix(line, "message ")) {
    gchar** parts = g_strsplit(line, " ", 3);
    if (g_strv_length(parts) == 3) {
      gsize length = 0;
      guchar* text = g_base64_decode(parts[2], &length);
      gchar* valid =
          g_utf8_make_valid(reinterpret_cast<const char*>(text), length);
      report_chat("message", parts[1], valid);
      g_free(valid);
      g_free(text);
    }
    g_strfreev(parts);
  } else if (g_str_has_prefix(line, "sent ")) {
    gchar** parts = g_strsplit(line, " ", 3);
    if (g_strv_length(parts) == 3) report_chat("sent", parts[1], parts[2]);
    g_strfreev(parts);
  } else if (g_strcmp0(line, "closing") == 0) {
    // Steam waits for its browser before it exits.
    need_steam_browser(o, 20);
  }
  g_free(line);
  g_data_input_stream_read_line_async(o->events_output, G_PRIORITY_DEFAULT,
                                      nullptr, on_events_line, o);
}

static void follow_steam_requests(Overlay* o) {
  if (o->steam_root == nullptr || o->events != nullptr) return;
  GError* error = nullptr;
  const char* own = g_getenv("TINTCADE_STEAM_CHAT_APP");
  const std::string playing = std::to_string(o->not_on_steam ? 0 : o->appid);
  // With its browser Steam shows the messages itself.
  o->events = g_subprocess_new(
      static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDIN_PIPE |
                                    G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                    G_SUBPROCESS_FLAGS_STDERR_SILENCE),
      &error, "/proc/self/exe", "--steam-events", o->steam_root,
      o->steam_browser_unwanted ? "chat" : "-",
      own != nullptr ? own : "-", playing.c_str(), nullptr);
  if (o->events == nullptr) {
    overlay_log("could not follow Steam: %s", error->message);
    g_clear_error(&error);
    return;
  }
  o->events_output =
      g_data_input_stream_new(g_subprocess_get_stdout_pipe(o->events));
  g_data_input_stream_read_line_async(o->events_output, G_PRIORITY_DEFAULT,
                                      nullptr, on_events_line, o);
}

static gboolean on_stdin(GIOChannel*, GIOCondition, gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  char buffer[16384];
  const ssize_t count = read(STDIN_FILENO, buffer, sizeof(buffer));
  if (count < 0) return G_SOURCE_CONTINUE;
  if (count == 0) {
    gtk_main_quit();
    return G_SOURCE_REMOVE;
  }
  g_string_append_len(o->input, buffer, count);
  if (o->input->len > 8u * 1024u * 1024u) {
    overlay_log("discarding oversized host message");
    g_string_truncate(o->input, 0);
  }
  char* start = o->input->str;
  char* newline = nullptr;
  while ((newline = std::strchr(start, '\n')) != nullptr) {
    const size_t line_length = static_cast<size_t>(newline - start);
    gchar* line = g_strndup(start, line_length);
    g_strchomp(line);
    process_message(o, line);
    g_free(line);
    start = newline + 1;
    if (o->quit) return G_SOURCE_REMOVE;
  }
  const size_t consumed = static_cast<size_t>(start - o->input->str);
  if (consumed > 0) g_string_erase(o->input, 0, static_cast<gssize>(consumed));
  return G_SOURCE_CONTINUE;
}

static void ui_send_cb(const char* json, gpointer) { send_raw(json); }

static void ui_open_cb(gpointer data) { show_overlay(static_cast<Overlay*>(data)); }

static void ui_close_cb(bool refocus, gpointer data) {
  hide_overlay(static_cast<Overlay*>(data), refocus, false, "ui");
}

static void ui_need_steam_cb(gpointer data) {
  need_steam_browser(static_cast<Overlay*>(data), 60);
}

static void ui_pinned_changed_cb(gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  if (o->open || o->ui == nullptr) return;
  // A click into the game closes a menu.
  if (!o->typing) watch_clicks(o, overlay_ui_has_menu(o->ui));
  update_popup(o);
}

static void ui_program_cb(int slot, gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  update_backdrop(o);
  if (!o->open || o->input_timer != 0) {
    if (o->open && slot >= 0) o->program = slot;
    return;
  }
  gdk_x11_display_error_trap_push(o->x11);
  if (slot >= 0) {
    o->program = slot;
    share_input(o);
  } else if (!o->clicks_watched && overlay_ui_has_program(o->ui)) {
    share_input(o);
  }
  gdk_x11_display_error_trap_pop_ignored(o->x11);
}

static unsigned int x11_modifiers(GdkModifierType modifiers) {
  unsigned int out = 0;
  if (modifiers & GDK_SHIFT_MASK) out |= ShiftMask;
  if (modifiers & GDK_CONTROL_MASK) out |= ControlMask;
  if (modifiers & GDK_MOD1_MASK) out |= Mod1Mask;
  if (modifiers & GDK_MOD4_MASK) out |= Mod4Mask;
  if (modifiers & GDK_SUPER_MASK) out |= Mod4Mask;
  if (modifiers & GDK_MOD5_MASK) out |= Mod5Mask;
  return out;
}

static bool ui_set_shortcut_cb(guint key, GdkModifierType modifiers,
                               gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  const int keycode = XKeysymToKeycode(o->display, key);
  if (keycode == 0) return false;
  release_grabs(o);
  o->keycode = keycode;
  o->modifiers = x11_modifiers(modifiers);
  // It is still pressed and would close the overlay right away.
  o->held = true;
  return true;
}

static bool ui_set_key_cb(int id, guint key, GdkModifierType modifiers,
                          gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  const int keycode = key != 0 ? XKeysymToKeycode(o->display, key) : 0;
  // It can still be pressed.
  o->shortcuts[id] = {keycode, x11_modifiers(modifiers), o->open};
  return keycode != 0;
}

// The game's own window, without the overlay in front of it.
static cairo_surface_t* ui_picture_cb(gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  if (o->game == None) return nullptr;
  GdkWindow* game = gdk_x11_window_foreign_new_for_display(o->x11, o->game);
  if (game == nullptr) return nullptr;
  const int width = gdk_window_get_width(game), height = gdk_window_get_height(game);
  gdk_x11_display_error_trap_push(o->x11);
  // Whatever the game leaves in its alpha channel does not matter.
  cairo_surface_t* surface =
      cairo_image_surface_create(CAIRO_FORMAT_RGB24, width, height);
  cairo_t* cr = cairo_create(surface);
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  gdk_cairo_set_source_window(cr, game, 0, 0);
  cairo_paint(cr);
  const bool failed = cairo_status(cr) != CAIRO_STATUS_SUCCESS;
  cairo_destroy(cr);
  const bool error = gdk_x11_display_error_trap_pop(o->x11) != 0;
  g_object_unref(game);
  if (!failed && !error) return surface;
  cairo_surface_destroy(surface);
  return nullptr;
}

static void ui_log_cb(const char* message, gpointer) {
  overlay_log("ui: %s", message != nullptr ? message : "");
}

static bool setup_ui(Overlay* o) {
  GtkWidget* popup_widget = GTK_WIDGET(o->popup);
  GdkScreen* screen = gtk_widget_get_screen(popup_widget);
  GdkVisual* visual = gdk_screen_get_rgba_visual(screen);
  if (visual != nullptr) gtk_widget_set_visual(popup_widget, visual);
  gtk_widget_set_app_paintable(popup_widget, TRUE);
  OverlayUiCallbacks callbacks;
  callbacks.send = ui_send_cb;
  callbacks.open = ui_open_cb;
  callbacks.close = ui_close_cb;
  callbacks.need_steam = ui_need_steam_cb;
  callbacks.pinned_changed = ui_pinned_changed_cb;
  callbacks.set_shortcut = ui_set_shortcut_cb;
  callbacks.set_key = ui_set_key_cb;
  callbacks.picture = ui_picture_cb;
  callbacks.program = ui_program_cb;
  callbacks.log = ui_log_cb;
  o->ui = overlay_ui_new(&callbacks, o);
  if (o->ui == nullptr) return false;
  GtkWidget* widget = overlay_ui_widget(o->ui);
  if (widget == nullptr) return false;
  gtk_container_add(GTK_CONTAINER(o->popup), widget);
  g_signal_connect(o->popup, "key-press-event", G_CALLBACK(on_popup_key), o);
  g_signal_connect(o->popup, "key-release-event",
                   G_CALLBACK(on_popup_key_release), o);
  g_signal_connect(o->popup, "focus-out-event", G_CALLBACK(on_popup_focus_out), o);
  g_signal_connect(o->popup, "delete-event", G_CALLBACK(on_popup_delete), o);
  return true;
}

static void workspace_changed(Overlay* o) {
  o->workspace_moved = true;
  if (o->game == None && o->way_back == nullptr) return;
  refresh(o);
  o->left_open = None;
}

static GDataInputStream* connect_workspace_socket(const char* path,
                                                  GSocketConnection** keep) {
  GSocketClient* client = g_socket_client_new();
  g_socket_client_set_timeout(client, 1000);
  GSocketAddress* address = g_unix_socket_address_new(path);
  GSocketConnection* connection = g_socket_client_connect(
      client, G_SOCKET_CONNECTABLE(address), nullptr, nullptr);
  g_object_unref(address);
  g_object_unref(client);
  if (connection == nullptr) return nullptr;
  *keep = connection;
  return g_data_input_stream_new(
      g_io_stream_get_input_stream(G_IO_STREAM(connection)));
}

static void on_hyprland_workspace_line(GObject* source, GAsyncResult* result,
                                       gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  GError* error = nullptr;
  gchar* line = g_data_input_stream_read_line_finish(
      G_DATA_INPUT_STREAM(source), result, nullptr, &error);
  if (line == nullptr) {
    g_clear_error(&error);
    return;
  }
  const bool switched =
      g_str_has_prefix(line, "workspace>>") ||
      g_str_has_prefix(line, "workspacev2>>") ||
      g_str_has_prefix(line, "focusedmon>>") ||
      g_str_has_prefix(line, "focusedmonv2>>");
  g_free(line);
  if (switched) workspace_changed(o);
  g_data_input_stream_read_line_async(
      o->workspace_input, G_PRIORITY_DEFAULT, nullptr,
      on_hyprland_workspace_line, o);
}

static bool niri_workspace_changed(Overlay* o, const char* line) {
  JsonParser* parser = json_parser_new();
  bool switched = false;
  if (json_parser_load_from_data(parser, line, -1, nullptr)) {
    JsonNode* root = json_parser_get_root(parser);
    if (root != nullptr && JSON_NODE_HOLDS_OBJECT(root)) {
      JsonObject* object = json_node_get_object(root);
      gint64 focused_id = -1;
      bool is_focus = false;
      if (json_object_has_member(object, "WorkspaceActivated")) {
        JsonNode* node = json_object_get_member(object, "WorkspaceActivated");
        if (node != nullptr && JSON_NODE_HOLDS_OBJECT(node)) {
          JsonObject* event = json_node_get_object(node);
          is_focus = json_object_get_boolean_member_with_default(
              event, "focused", false);
          if (is_focus) {
            focused_id = json_object_get_int_member_with_default(event, "id", -1);
          }
        }
      } else if (json_object_has_member(object, "WorkspacesChanged")) {
        JsonNode* node = json_object_get_member(object, "WorkspacesChanged");
        if (node != nullptr && JSON_NODE_HOLDS_OBJECT(node)) {
          JsonObject* event = json_node_get_object(node);
          if (json_object_has_member(event, "workspaces")) {
            JsonNode* list = json_object_get_member(event, "workspaces");
            if (list != nullptr && JSON_NODE_HOLDS_ARRAY(list)) {
              JsonArray* array = json_node_get_array(list);
              gint64 any_active = -1;
              for (guint i = 0; i < json_array_get_length(array); ++i) {
                JsonNode* item = json_array_get_element(array, i);
                if (item == nullptr || !JSON_NODE_HOLDS_OBJECT(item)) continue;
                JsonObject* workspace = json_node_get_object(item);
                const gint64 id = json_object_get_int_member_with_default(
                    workspace, "id", -1);
                if (json_object_get_boolean_member_with_default(
                        workspace, "is_focused", false)) {
                  is_focus = true;
                  focused_id = id;
                  break;
                }
                if (any_active < 0 &&
                    json_object_get_boolean_member_with_default(
                        workspace, "is_active", false)) {
                  any_active = id;
                }
              }
              if (!is_focus && any_active >= 0) {
                is_focus = true;
                focused_id = any_active;
              }
            }
          }
        }
      }
      if (is_focus) {
        if (focused_id >= 0) {
          if (o->niri_workspace != -1 && o->niri_workspace != focused_id) {
            switched = true;
          }
          o->niri_workspace = focused_id;
        } else {
          switched = true;
        }
      }
    }
  }
  g_object_unref(parser);
  return switched;
}

static void on_niri_workspace_line(GObject* source, GAsyncResult* result,
                                   gpointer data) {
  auto* o = static_cast<Overlay*>(data);
  GError* error = nullptr;
  gchar* line = g_data_input_stream_read_line_finish(
      G_DATA_INPUT_STREAM(source), result, nullptr, &error);
  if (line == nullptr) {
    g_clear_error(&error);
    return;
  }
  const bool switched = niri_workspace_changed(o, line);
  g_free(line);
  if (switched) workspace_changed(o);
  g_data_input_stream_read_line_async(
      o->workspace_input, G_PRIORITY_DEFAULT, nullptr,
      on_niri_workspace_line, o);
}

static gchar* discover_niri_socket() {
  const char* runtime = g_getenv("XDG_RUNTIME_DIR");
  if (runtime == nullptr || *runtime == '\0') return nullptr;
  GDir* dir = g_dir_open(runtime, 0, nullptr);
  if (dir == nullptr) return nullptr;
  gchar* found = nullptr;
  const char* name = nullptr;
  while ((name = g_dir_read_name(dir)) != nullptr) {
    if (g_str_has_prefix(name, "niri.wayland-") &&
        g_str_has_suffix(name, ".sock")) {
      found = g_build_filename(runtime, name, nullptr);
      break;
    }
  }
  g_dir_close(dir);
  return found;
}

static gchar* discover_hyprland_socket() {
  const char* runtime = g_getenv("XDG_RUNTIME_DIR");
  const char* bases[2] = {
      runtime != nullptr && *runtime != '\0' ? runtime : nullptr, "/tmp"};
  for (const char* base : bases) {
    if (base == nullptr) continue;
    gchar* root = g_build_filename(base, "hypr", nullptr);
    GDir* dir = g_dir_open(root, 0, nullptr);
    if (dir != nullptr) {
      gchar* found = nullptr;
      const char* name = nullptr;
      while ((name = g_dir_read_name(dir)) != nullptr) {
        gchar* candidate =
            g_build_filename(root, name, ".socket2.sock", nullptr);
        if (g_file_test(candidate, G_FILE_TEST_EXISTS)) {
          found = candidate;
          break;
        }
        g_free(candidate);
      }
      g_dir_close(dir);
      g_free(root);
      if (found != nullptr) return found;
    } else {
      g_free(root);
    }
  }
  return nullptr;
}

// Hyprland and niri do not tell X11 which workspace is current.
static void start_workspace_watch(Overlay* o) {
  const char* niri = g_getenv("NIRI_SOCKET");
  gchar* niri_path = (niri != nullptr && *niri != '\0')
                         ? g_strdup(niri)
                         : discover_niri_socket();
  if (niri_path != nullptr) {
    GSocketConnection* connection = nullptr;
    GDataInputStream* input = connect_workspace_socket(niri_path, &connection);
    if (input == nullptr) {
      overlay_log("could not follow niri workspaces at %s", niri_path);
      g_free(niri_path);
      return;
    }
    o->compositor = 1;
    o->workspace_connection = connection;
    o->workspace_input = input;
    GOutputStream* out = g_io_stream_get_output_stream(G_IO_STREAM(connection));
    const char request[] = "\"EventStream\"\n";
    g_output_stream_write_all(out, request, sizeof(request) - 1, nullptr,
                              nullptr, nullptr);
    g_output_stream_flush(out, nullptr, nullptr);
    overlay_log("following niri workspaces at %s", niri_path);
    g_free(niri_path);
    g_data_input_stream_read_line_async(
        input, G_PRIORITY_DEFAULT, nullptr, on_niri_workspace_line, o);
    return;
  }
  const char* hyprland = g_getenv("HYPRLAND_INSTANCE_SIGNATURE");
  gchar* hypr_path = nullptr;
  if (hyprland != nullptr && *hyprland != '\0') {
    const char* runtime = g_getenv("XDG_RUNTIME_DIR");
    hypr_path = g_build_filename(runtime != nullptr && *runtime != '\0'
                                     ? runtime
                                     : "/tmp",
                                 "hypr", hyprland, ".socket2.sock", nullptr);
    if (!g_file_test(hypr_path, G_FILE_TEST_EXISTS)) {
      g_free(hypr_path);
      hypr_path = g_build_filename("/tmp", "hypr", hyprland,
                                   ".socket2.sock", nullptr);
    }
  }
  if (hypr_path == nullptr ||
      !g_file_test(hypr_path, G_FILE_TEST_EXISTS)) {
    g_free(hypr_path);
    hypr_path = discover_hyprland_socket();
  }
  if (hypr_path == nullptr) return;
  GSocketConnection* connection = nullptr;
  GDataInputStream* input = connect_workspace_socket(hypr_path, &connection);
  if (input == nullptr) {
    overlay_log("could not follow Hyprland workspaces at %s", hypr_path);
    g_free(hypr_path);
    return;
  }
  o->compositor = 2;
  o->workspace_connection = connection;
  o->workspace_input = input;
  overlay_log("following Hyprland workspaces at %s", hypr_path);
  g_free(hypr_path);
  g_data_input_stream_read_line_async(
      input, G_PRIORITY_DEFAULT, nullptr, on_hyprland_workspace_line, o);
}

static bool setup_xinput(Overlay* o) {
  int event = 0, error = 0;
  // GDK already negotiates the XInput2 version during gtk_init(); calling
  // XIQueryVersion again from here can raise BadValue on XWayland.
  if (!XQueryExtension(o->display, "XInputExtension", &o->xi_opcode, &event,
                       &error)) {
    o->xi_opcode = 0;
    return false;
  }
  return true;
}

static void enable_raw_events(Overlay* o) {
  if (o->xi_opcode == 0) return;
  GdkDisplay* gdk = o->x11;
  gdk_x11_display_error_trap_push(gdk);
  select_raw_events(o, false);
  XSync(o->display, False);
  if (gdk_x11_display_error_trap_pop(gdk) == 0) {
    overlay_log("watching shortcut through XInput2 raw events");
  } else {
    overlay_log("XInput2 raw events are unavailable");
  }
}

static void close_quick(Overlay* o) {
  if (o->quick == nullptr || !o->quick->is_open()) return;
  o->quick->close();
  gdk_seat_ungrab(gdk_display_get_default_seat(o->scope->display()));
  o->scope->take_input(o->quick_window, false);
  gtk_widget_hide(GTK_WIDGET(o->quick_window));
  o->pads->take(false);
  o->pads->quiet(true);
  overlay_log("quick menu closed");
}

static void open_quick(Overlay* o, bool settings) {
  if (o->quick == nullptr || o->quick->is_open()) return;
  if (o->game == None &&
      (!Gamescope::is_own_session() || o->scope->steam_in_front())) {
    return;
  }
  hide_overlay(o, false, false, "quick menu");
  o->pads->quiet(false);
  o->pads->take(true);
  o->quick->open(settings);
  gtk_widget_show_all(GTK_WIDGET(o->quick_window));
  const bool shares = Gamescope::is_own_session();
  o->scope->take_input(o->quick_window, true, shares);
  if (shares) {
    GdkWindow* window = gtk_widget_get_window(GTK_WIDGET(o->quick_window));
    gdk_seat_grab(gdk_display_get_default_seat(o->scope->display()), window,
                  GDK_SEAT_CAPABILITY_KEYBOARD, FALSE, nullptr, nullptr, nullptr,
                  nullptr);
  }
  overlay_log("quick menu opened");
}

static void toggle_quick(Overlay* o, bool settings) {
  if (o->quick == nullptr) return;
  if (o->quick->is_open()) {
    close_quick(o);
  } else if (o->open) {
    hide_overlay(o, true, false, "controller");
  } else {
    open_quick(o, settings);
  }
}

static void on_pad(Overlay* o, const std::string& what,
                   const PadReader::Pad& pad) {
  if (what == "guide" || what == "quick") {
    if (Gamescope::is_own_session() && is_system_button(what, pad)) {
      toggle_quick(o, what == "quick");
    }
    return;
  }
  const bool both = (what == "view" || what == "menu") &&
                    pad.buttons.count(BTN_SELECT) != 0 &&
                    pad.buttons.count(BTN_START) != 0;
  if (both) {
    toggle_quick(o);
  } else if (o->quick->is_open()) {
    o->quick->key(what);
  }
}

static void setup_quick(Overlay* o) {
  o->quick_window = GTK_WINDOW(gtk_window_new(GTK_WINDOW_TOPLEVEL));
  GtkWidget* window = GTK_WIDGET(o->quick_window);
  gtk_window_set_title(o->quick_window, "Tintcade quick menu");
  gtk_window_set_decorated(o->quick_window, FALSE);
  GdkVisual* visual = gdk_screen_get_rgba_visual(gtk_widget_get_screen(window));
  if (visual != nullptr) gtk_widget_set_visual(window, visual);
  gtk_widget_set_app_paintable(window, TRUE);
  o->scope->make_overlay(o->quick_window, 3);
  o->quick = new QuickMenu(o->scope, std::to_string(o->appid));
  o->quick->on_close = [o] { close_quick(o); };
  o->quick->on_tintcade = [o] {
    close_quick(o);
    g_autoptr(GDBusConnection) bus =
        g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (bus == nullptr) return;
    g_dbus_connection_call(bus, kAppName, kAppPath, kAppName, "Show", nullptr,
                           nullptr, G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000,
                           nullptr, nullptr, nullptr);
  };
  o->quick->on_close_game = [o] {
    close_quick(o);
    send_action("close_game");
  };
  o->quick->on_overlay = [o] {
    close_quick(o);
    show_overlay(o);
  };
  gtk_container_add(GTK_CONTAINER(window), o->quick->widget());
  g_signal_connect(
      window, "key-press-event",
      G_CALLBACK(+[](GtkWidget*, GdkEventKey* event, gpointer data) {
        static_cast<Overlay*>(data)->quick->key(quick_key_name(event->keyval));
        return static_cast<gboolean>(TRUE);
      }),
      o);
  g_signal_connect(window, "delete-event", G_CALLBACK(gtk_true), nullptr);
  o->pads = new PadReader();
  o->pads->copies_first = Gamescope::is_steams_session();
  o->pads->reads_deck = Gamescope::is_own_session();
  o->pads->on_key = [o](const char* what, const PadReader::Pad& pad) {
    on_pad(o, what, pad);
  };
  o->pads->quiet(true);
  o->pads->start();
  o->quick->apply();
}

static gboolean on_terminate(gpointer) {
  gtk_main_quit();
  return G_SOURCE_CONTINUE;
}

int main(int argc, char** argv) {
  // Used by Tintcade when a helper died without cleaning up.
  if (argc == 2 && std::strcmp(argv[1], "--resume-steam") == 0) {
    steam_web_helper_resume();
    return 0;
  }
  if (argc >= 3 && Gamescope::is_steams_session() &&
      ((std::strcmp(argv[1], "--steam-browser") == 0 &&
        std::strcmp(argv[2], "on") != 0) ||
       std::strcmp(argv[1], "--minimize-steam-windows") == 0)) {
    return 0;
  }
  if (argc == 3 && std::strcmp(argv[1], "--steam-browser") == 0) {
    if (std::strcmp(argv[2], "on") == 0) {
      steam_web_helper_turn_on();
      return 0;
    }
    if (std::strcmp(argv[2], "off-after-start") == 0) {
      return steam_web_helper_turn_off_after_start() ? 0 : 1;
    }
    return steam_web_helper_turn_off() ? 0 : 1;
  }
  if (argc > 2 && std::strcmp(argv[1], "--minimize-steam-windows") == 0) {
    return steam_windows_minimize(argc - 2, argv + 2);
  }
  if (argc == 3 && std::strcmp(argv[1], "--steam-service") == 0) {
    return steam_service_run(argv[2]);
  }
  if (argc == 4 && std::strcmp(argv[1], "--steam-state") == 0) {
    return steam_state_run(argv[2], std::atoi(argv[3]));
  }
  if (argc >= 5 && std::strcmp(argv[1], "--steam-social") == 0) {
    return steam_social_run(argv[2], argc - 3, argv + 3);
  }
  if (argc == 6 && std::strcmp(argv[1], "--steam-events") == 0) {
    return steam_events_run(argv[2], std::strcmp(argv[3], "chat") == 0,
                            std::strcmp(argv[4], "-") == 0 ? nullptr : argv[4],
                            static_cast<uint32_t>(g_ascii_strtoull(argv[5], nullptr, 10)));
  }
  if (argc == 2 && std::strcmp(argv[1], "--record") == 0) {
    return screen_recording_run();
  }
  const std::string first = Gamescope::first_display();
  const std::string own =
      g_getenv("DISPLAY") != nullptr ? g_getenv("DISPLAY") : first;
  if (!first.empty()) g_setenv("DISPLAY", first.c_str(), TRUE);
  g_setenv("GDK_BACKEND",
           first.empty() && g_getenv("WAYLAND_DISPLAY") != nullptr &&
                   LayerShell::get().found
               ? "wayland,x11"
               : "x11",
           TRUE);
  // Steam's listener can be gone when a message is passed to it.
  std::signal(SIGPIPE, SIG_IGN);
  if (argc < 3 || argc > 5 || !gtk_init_check(&argc, &argv)) {
    return 1;
  }
#ifdef __GLIBC__
  // Freed memory goes back to the game instead of being kept for later.
  mallopt(M_ARENA_MAX, 2);
  mallopt(M_MMAP_THRESHOLD, 128 * 1024);
  mallopt(M_TRIM_THRESHOLD, 128 * 1024);
#endif
  Overlay o;
  o.x11 = gdk_display_get_default();
  if (!first.empty()) {
    o.layer = true;
    o.scope = new Gamescope(o.x11);
    g_setenv("DISPLAY", own.c_str(), TRUE);
    o.x11 = gdk_display_open(own.c_str());
    if (o.x11 == nullptr) return 1;
    overlay_log("in gamescope, windows on %s, games on %s", first.c_str(),
                own.c_str());
  }
  if (!GDK_IS_X11_DISPLAY(o.x11)) {
    o.layer = LayerShell::get().found && LayerShell::get().is_supported();
    o.x11 = gdk_display_open(g_getenv("DISPLAY"));
    if (!o.layer && o.x11 != nullptr) {
      gdk_display_manager_set_default_display(gdk_display_manager_get(), o.x11);
    }
  }
  if (!GDK_IS_X11_DISPLAY(o.x11)) {
    overlay_log("X11 or XWayland is required for game shortcuts");
    return 1;
  }
  o.display = GDK_DISPLAY_XDISPLAY(o.x11);
  o.root = DefaultRootWindow(o.display);
  o.appid = g_ascii_strtoull(argv[1], nullptr, 10);
  // Tintcade's own numbers, and those Steam gives to shortcuts.
  o.not_on_steam = o.appid >= 0x40000000UL;
  guint key = 0;
  GdkModifierType gdk_modifiers = static_cast<GdkModifierType>(0);
  gtk_accelerator_parse(argv[2], &key, &gdk_modifiers);
  o.keycode = key != 0 ? XKeysymToKeycode(o.display, key) : 0;
  if (o.appid == 0 || o.keycode == 0) {
    overlay_log("usage: tintcade-game-overlay <appid> <shortcut> [history] [steam]");
    return 1;
  }
  o.modifiers = x11_modifiers(gdk_modifiers);
  o.steam_id = XInternAtom(o.display, "STEAM_GAME", False);
  o.net_pid = XInternAtom(o.display, "_NET_WM_PID", False);
  o.net_desktop = XInternAtom(o.display, "_NET_WM_DESKTOP", False);
  o.net_current_desktop = XInternAtom(o.display, "_NET_CURRENT_DESKTOP", False);
  o.net_active_window = XInternAtom(o.display, "_NET_ACTIVE_WINDOW", False);
  GdkWindow* root = gdk_screen_get_root_window(gdk_display_get_default_screen(o.x11));
  gdk_window_set_events(root, static_cast<GdkEventMask>(
                                  gdk_window_get_events(root) |
                                  GDK_PROPERTY_CHANGE_MASK));
  if (argc >= 4 && *argv[3] != '\0') o.profile.history = argv[3];
  if (argc == 5 && *argv[4] != '\0') o.steam_root = argv[4];
  o.steam_browser_unwanted =
      o.scope == nullptr &&
      g_strcmp0(g_getenv("TINTCADE_STEAM_BROWSER"), "off") == 0;
  o.input = g_string_new(nullptr);

  o.popup = GTK_WINDOW(
      gtk_window_new(o.layer ? GTK_WINDOW_TOPLEVEL : GTK_WINDOW_POPUP));
  GtkWidget* popup_widget = GTK_WIDGET(o.popup);
  if (o.layer && o.scope == nullptr) {
    const LayerShell& shell = LayerShell::get();
    shell.init_for_window(o.popup);
    shell.set_namespace(o.popup, "tintcade-game-overlay");
    shell.set_layer(o.popup, LayerShell::kOverlay);
    shell.set_exclusive_zone(o.popup, -1);
    for (int edge = 0; edge < LayerShell::kEdges; ++edge) {
      shell.set_anchor(o.popup, edge, TRUE);
    }
    shell.set_keyboard_mode(o.popup, LayerShell::kExclusiveKeyboard);
    overlay_log("using Wayland overlay layer");
  }
  gtk_window_set_title(o.popup, "Tintcade game overlay");
  gtk_window_set_decorated(o.popup, FALSE);
  gtk_window_set_resizable(o.popup, TRUE);
  gtk_window_set_skip_taskbar_hint(o.popup, TRUE);
  gtk_window_set_skip_pager_hint(o.popup, TRUE);
  gtk_window_set_keep_above(o.popup, TRUE);
  gtk_window_set_accept_focus(o.popup, TRUE);
  gtk_window_set_focus_on_map(o.popup, TRUE);
  gtk_window_set_type_hint(o.popup, GDK_WINDOW_TYPE_HINT_NORMAL);
  if (!setup_ui(&o)) {
    return 1;
  }
  if (o.scope != nullptr) {
    o.scope->make_overlay(o.popup, 2);
    setup_quick(&o);
  }
  if (!o.layer) {
    gtk_widget_realize(popup_widget);
    o.overlay_xid = GDK_WINDOW_XID(gtk_widget_get_window(popup_widget));
    overlay_ui_allow_programs(o.ui, gtk_widget_get_window(popup_widget));
  }

  Bool supported = False;
  XkbSetDetectableAutoRepeat(o.display, True, &supported);
  if (setup_xinput(&o)) enable_raw_events(&o);
  gdk_window_add_filter(nullptr, event_filter, &o);
  if (o.scope == nullptr) start_workspace_watch(&o);

  GIOChannel* input = g_io_channel_unix_new(STDIN_FILENO);
  g_io_channel_set_encoding(input, nullptr, nullptr);
  g_io_channel_set_buffered(input, FALSE);
  g_io_add_watch(input, static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR),
                 on_stdin, &o);
  hurry(&o);
  overlay_log("started for appid %lu (shortcut %s)", o.appid, argv[2]);
  for (const int signal : {SIGTERM, SIGINT, SIGHUP}) {
    g_unix_signal_add(signal, on_terminate, nullptr);
  }
  gtk_main();
  if (o.quick != nullptr) {
    close_quick(&o);
    o.pads->stop();
    o.quick->restore(!o.quit);
    for (GBusType type : {G_BUS_TYPE_SESSION, G_BUS_TYPE_SYSTEM}) {
      if (GDBusConnection* bus = g_bus_get_sync(type, nullptr, nullptr)) {
        g_dbus_connection_flush_sync(bus, nullptr, nullptr);
        g_object_unref(bus);
      }
    }
  }
  if (o.events != nullptr) g_subprocess_force_exit(o.events);
  if (o.steam_browser != Overlay::SteamBrowser::on) steam_web_helper_resume();
  release_grabs(&o);
  g_io_channel_unref(input);
  overlay_ui_free(o.ui);
  g_string_free(o.input, TRUE);
  return 0;
}
