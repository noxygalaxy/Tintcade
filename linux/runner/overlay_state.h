#ifndef TINTCADE_OVERLAY_STATE_H_
#define TINTCADE_OVERLAY_STATE_H_

#include <gtk/gtk.h>
#include <json-glib/json-glib.h>

#include <cmath>
#include <initializer_list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "overlay_notes.h"
#include "overlay_programs.h"
#include "overlay_recorder.h"
#include "overlay_system.h"
#include "overlay_tools.h"
#include "overlay_ui.h"
#include "overlay_widgets.h"

enum PanelId {
  kOverview,
  kAchievements,
  kBrowser,
  kNotes,
  kPerformance,
  kFriends,
  kDiscussions,
  kController,
  kScreenshots,
  kMusic,
  kWorkshop,
  kSettings,
  kAssistant,
  kSound,
  kHelper,
  kCrosshair,
  kProfile,       // Of a friend; only there while one is open.
  kPrograms,      // Where the user picks one.
  kFirstProgram,  // One panel for every slot of ProgramHost.
  kPanelCount = kFirstProgram + ProgramHost::kSlots,
};

struct ProfileData {
  std::string id;
  std::string name;
  std::string avatar;
  std::string status;
  std::string summary;
  std::string url;
};

struct FriendData {
  std::string id;
  std::string name;
  std::string avatar;
  bool group = false;
  // "ingame", "online", "offline", or empty when Steam does not say.
  std::string state;
  std::string game;
  // In Steam's words; empty when only [state] is known.
  std::string status;
  int level = 0;
  // In a lobby or on a server of this game that can be joined.
  bool can_join = false;
};

// A game a friend invited the user to.
struct InviteData {
  std::string id;  // Of the friend.
  std::string name;
  std::string avatar;
  std::string game;
  std::string invite;
};

struct AchievementData {
  std::string title;
  std::string description;
  std::string icon;
  bool unlocked = false;
  gint64 unlocked_at = 0;
  gint64 progress = 0;
  gint64 goal = 0;
  double rate = -1;  // How many players have it, in percent; -1 when unknown.
};

struct GameData {
  gint64 appid = 0;
  // Others have no achievements, guides, discussions or Workshop.
  bool on_steam = true;
  std::string name = "Steam game";
  int unlocked = -1;
  int total = 0;
  int next = -1;
  std::vector<AchievementData> achievements;
};

struct Screenshot {
  std::string path;
  std::string thumbnail;
  gint64 created = 0;
  bool clip = false;
  bool own = false;  // Taken by Tintcade, not by Steam.
};

struct NoteData {
  std::string id;  // Empty for the first one.
  std::string text;
};

// Shortcuts next to the one that opens the overlay. They work while playing.
enum KeyId { kScreenshotKey, kClipKey, kAskKey, kCrosshairKey, kKeyCount };

struct KeyBinding {
  std::string accelerator;  // Empty: turned off.
  std::string label;
};

// How much the performance monitor shows while playing.
enum PerformanceDetail { kFpsOnly, kFpsAndLoad, kAllDetails, kDetailCount };

// An entry of a list that comes from Steam's website.
struct WebItem {
  std::string title;
  std::string author;
  std::string text;
  std::string image;
  std::string url;
  gint64 number = 0;  // Replies, or the date of a news item.
  bool flag = false;  // Pinned or subscribed.
};

struct WebList {
  bool asked = false;
  bool loading = false;
  std::string argument;
  std::string error;
  std::vector<WebItem> items;
};

struct Block {
  std::string type;
  std::string text;
  std::string detail;
  std::string image;
  std::string url;
};

// A guide, thread or news item being read. Empty url: none.
struct Article {
  std::string url;
  std::string kind;
  bool loading = false;
  std::string error;
  std::string title;
  std::string author;
  std::string image;
  std::vector<Block> blocks;
};

struct ChatLine {
  std::string text;
  bool mine = false;
  gint64 time = 0;  // 0 while it is being sent.
  std::string sticker;
  std::vector<std::string> emoticons;  // For every U+FFFC in the text.
  std::string invite;  // Sent back to accept it.
};

// A program the user put into the overlay.
struct Program {
  std::string id;  // Empty: a free slot.
  std::string name;
  GdkPixbuf* icon = nullptr;
};

struct Panel {
  GtkWidget* frame = nullptr;
  GtkWidget* body = nullptr;
  GtkWidget* pin = nullptr;
  bool open = true;
  bool pinned = false;
  bool shown = false;
  // Its content is out of date and gets built when the panel is next shown.
  bool dirty = true;
  GdkRectangle rect{};
  // Where the user moved it, as a share of the window; negative if not.
  double moved_x = -1;
  double moved_y = -1;
  bool lent = false;  // The usual place was taken when it opened.
  // The size the user gave it, also as a share of the window.
  double sized_w = -1;
  double sized_h = -1;
  std::string page;  // Keeps the scroll position while this stays the same.
  std::map<std::string, double> scroll;
};

// A question to the AI the user chose in Tintcade, or its answer.
struct AskLine {
  bool mine = false;
  bool picture = false;
  std::string text;
};

struct OverlayUi {
  OverlayUiCallbacks callbacks;
  gpointer user_data = nullptr;

  GtkWidget* root = nullptr;
  GtkWidget* scrim = nullptr;
  GtkWidget* stage = nullptr;
  GtkWidget* header = nullptr;
  GtkWidget* game_title = nullptr;
  GtkWidget* session_label = nullptr;
  GtkWidget* pill = nullptr;
  GtkWidget* clock = nullptr;
  GtkWidget* shortcut_label = nullptr;
  GtkWidget* dock = nullptr;
  GtkWidget* notice = nullptr;
  GtkWidget* menu = nullptr;  // While one is open.
  GtkCssProvider* user_css = nullptr;
  std::string user_style;
  GtkCssProvider* css = nullptr;
  Panel panels[kPanelCount];

  int width = 0;
  int height = 0;
  double scale = 1;
  bool is_open = false;
  bool still = false;  // Shows panels without their animation.
  guint tick = 0;
  guint state_timer = 0;
  guint note_timer = 0;
  guint resize_idle = 0;
  guint release_timer = 0;
  gint64 session_start = 0;       // Monotonic.
  gint64 session_start_wall = 0;  // Seconds since 1970.
  guint32 game_window = 0;

  // Settings.
  double opacity = 0.8;
  std::string notice_corner = "bottom-right";
  std::string performance_corner;  // Empty: not shown while playing.
  std::string shortcut_accelerator;
  bool capturing_shortcut = false;
  KeyBinding keys[kKeyCount];
  int capturing_key = -1;
  int performance_detail = kAllDetails;
  int clip_seconds = 30;
  RecordSettings record;
  bool quiet = false;  // No notifications while playing.

  bool ready = false;
  GameData game;
  ProfileData user;
  std::vector<FriendData> friends;
  std::vector<FriendData> requests;  // Who wants to be a friend.
  std::vector<FriendData> recent;    // Met in games, not friends.
  int requests_sent = 0;
  int own_state = -1;  // The user's own EPersonaState, -1 when unknown.
  std::string shortcut = "Shift + Tab";
  std::string played;
  std::string last_session;
  std::vector<Screenshot> screenshots;
  std::vector<std::pair<std::string, std::string>> steam_notes;
  std::string note;
  std::string note_id;
  std::vector<NoteData> note_list;
  bool notes_listed = false;
  std::string note_deleting;  // Pressed once; empty is none, see build_notes.

  WebList news, guides, topics, workshop, presence, rates;
  bool browser_guides = false;  // The panel lists guides instead of its start.
  // What the user's style sheet takes out, such as "#music".
  std::set<std::string> hidden;
  Article page;
  Article topic;
  // What was read before the page, for the way back.
  std::vector<Article> page_back;

  std::string friend_filter;
  std::set<std::string> folded;  // Closed groups of the friends list.
  std::map<std::string, int> unread;
  std::vector<std::string> recent_chats;  // Newest first.
  std::map<std::string, std::string> chat_drafts;
  int achievement_filter = 0;  // All, unlocked or locked.
  std::string profile_id;
  bool profile_loading = false;
  bool profile_failed = false;
  JsonObject* profile_page = nullptr;  // What Tintcade sent about it.
  std::vector<std::string> profile_back;  // Where the back button goes.
  std::string comment_draft;  // For the profile that is open.
  std::string comment_error;
  bool comment_sending = false;
  std::string comment_asked;  // Whether it should really be deleted.
  GtkWidget* friend_list = nullptr;
  // Whether chats are shown in here instead of in Steam.
  bool chat = false;
  // Steam takes invites to this game.
  bool can_invite = false;
  // Steam passes messages on for this game.
  bool chat_reading = false;
  std::vector<InviteData> invites;
  std::string chat_id;
  std::string chat_error;
  std::string chat_draft;
  bool chat_loading = false;
  std::vector<ChatLine> chat_lines;
  size_t chat_drawn = 0;  // More than that are new.
  bool chat_stickers = false;  // Whether they can be sent.
  bool stickers_shown = false;
  bool stickers_loading = false;
  std::string stickers_error;
  std::vector<std::string> stickers;
  std::vector<std::string> emoticons;

  std::string viewed_picture;
  std::string browser_draft;
  bool picking_picture = false;
  std::unique_ptr<NoteEditor> notes;
  GtkWidget* notes_footer = nullptr;
  GtkWidget* notes_pictures = nullptr;

  ImageStore images;
  SystemMonitor system;
  FrameCounter frames;
  int fps = -1;
  std::vector<int> fps_history;  // One for every second, newest last.
  int saving = 0;  // Screenshots on their way to the disk.
  Controller controller;
  GtkWidget* controller_sticks = nullptr;
  GtkWidget* controller_button = nullptr;
  std::unique_ptr<MediaPlayer> player;
  GtkWidget* player_progress = nullptr;
  GtkWidget* player_volume = nullptr;
  std::string player_drawn;
  std::unique_ptr<Recorder> recorder;
  bool record_wanted = false;  // Goes on when the game opens another window.
  guint32 last_window = 0;
  bool record_whole = false;
  std::string record_problem;
  bool record_done = false;
  guint record_delay = 0;
  guint record_limit = 0;
  GtkWidget* record_window = nullptr;
  bool record_told = false;
  guint record_timer = 0;
  std::vector<gint64> moments;  // Marked by the user, seconds since 1970.
  std::unique_ptr<SoundMixer> mixer;
  std::string mixer_drawn;
  std::map<std::string, GtkWidget*> mixer_sliders;
  std::unique_ptr<PerformanceHelper> helper;
  std::string helper_drawn;
  Crosshair crosshair;
  GtkWidget* crosshair_preview = nullptr;

  std::string ask_name;  // Of the AI; empty while none is set up.
  std::vector<AskLine> ask_lines;
  std::string ask_draft;
  std::string ask_picture;  // The file that goes with the next question.
  std::string ask_error;
  bool ask_waiting = false;
  std::unique_ptr<ProgramHost> host;  // Null where windows cannot be embedded.
  Program programs[ProgramHost::kSlots];
  std::set<int> programs_changed;
  guint programs_idle = 0;
  std::string program_filter;
  GdkRectangle menu_rect{};
  GtkWidget* timeline = nullptr;

  int px(double value) const {
    return static_cast<int>(std::lround(value * scale));
  }
};

// Shared by the frame (overlay_ui.cc) and the panels (overlay_panels.cc).

using Fields = std::initializer_list<std::pair<const char*, std::string>>;
void ui_send(OverlayUi* ui, const char* action, Fields fields = {});
// Shows a page in the overlay itself.
void ui_open_url(OverlayUi* ui, const std::string& url);
// For what only a real browser can do, such as anything that needs a login.
void ui_open_browser(OverlayUi* ui, const std::string& url);
void ui_page_back(OverlayUi* ui);
void ui_notice(OverlayUi* ui, const Words& title, const Words& text,
               const std::string& image = "", const char* icon = nullptr);
void ui_save_state(OverlayUi* ui);
void ui_save_note(OverlayUi* ui);
// Rebuilds a panel, or marks it for when it is shown.
void ui_refresh(OverlayUi* ui, PanelId id);
// Shows a panel and opens the overlay.
void ui_reveal(OverlayUi* ui, PanelId id);
void ui_layout(OverlayUi* ui);
void ui_update_dock(OverlayUi* ui);
void ui_open_article(OverlayUi* ui, Article* article, const std::string& url,
                     const std::string& kind);
void ui_load(OverlayUi* ui, WebList* list, const char* what,
             const std::string& argument = "");
// Opens the page of a profile. [back] when it is the one before.
void ui_show_profile(OverlayUi* ui, const std::string& id, bool back = false);
// Opens the conversation with a friend; empty closes it.
void ui_show_chat(OverlayUi* ui, const std::string& id);
struct MenuItem {
  const char* icon;
  const char* text;
  std::function<void()> clicked;
};
// Opens a menu at a point of the window. A window of its own could take the
// focus from the game.
void ui_show_menu(OverlayUi* ui, int x, int y, const std::vector<MenuItem>& items);
// False when none is open.
bool ui_close_menu(OverlayUi* ui);
void ui_add_program(OverlayUi* ui, const std::string& id);
void ui_open_program(OverlayUi* ui, int slot);

const FriendData* ui_find_friend(const OverlayUi* ui, const std::string& id);
void ui_record(OverlayUi* ui);
void ui_stop_recording(OverlayUi* ui);
// Takes what the game shows along with the next question.
void ui_ask_picture(OverlayUi* ui);
void ui_ask(OverlayUi* ui);
void ui_forget_picture(OverlayUi* ui);
void ui_screenshot(OverlayUi* ui);
std::string ui_pictures_folder(const OverlayUi* ui);
// Shows another note, or an empty one for an id that is not used yet.
void ui_open_note(OverlayUi* ui, const std::string& id);
void ui_delete_note(OverlayUi* ui, const std::string& id);
std::string ui_clips_folder(const OverlayUi* ui);
std::string ui_clips_base(const RecordSettings& settings);

void panel_build(OverlayUi* ui, PanelId id);
// Called about once a second for panels that are on screen.
void panel_tick(OverlayUi* ui, PanelId id);
void panel_player_changed(OverlayUi* ui);

// overlay_profile.cc
void build_profile(OverlayUi* ui, GtkWidget* body);

// Building blocks of the panels, in overlay_panels.cc.
using Click = std::function<void()>;
GtkWidget* icon_button(OverlayUi* ui, const char* icon, const char* label,
                       Click clicked, guint32 rgb = tint::kMuted, int size = 32);
GtkWidget* row_icon(OverlayUi* ui, const char* icon);
GtkWidget* row_picture(OverlayUi* ui, const std::string& source, const char* icon,
                       bool circle, int size = 32);
GtkWidget* row_new(OverlayUi* ui, GtkWidget* lead, const Words& title,
                   const Words& text, Click clicked = nullptr,
                   GtkWidget* trail = nullptr, int height = 56);
GtkWidget* hint_new(OverlayUi* ui, const char* icon, const Words& text,
                    const char* action = nullptr, Click clicked = nullptr);
GtkWidget* scroller_new(OverlayUi* ui, PanelId id, const std::string& page,
                        GtkWidget* content);
GtkWidget* list_new(OverlayUi* ui);
double content_width(const OverlayUi* ui, PanelId id);
GtkWidget* bar_new(OverlayUi* ui, double height, std::function<double()> share);
std::string date_text(gint64 seconds, const char* format = "%-d %B %Y");
std::string friend_status(const FriendData& person);
void message_friend(OverlayUi* ui, const std::string& id);
// Accepts or ignores a request. For anyone else [add] sends one.
void answer_friend(OverlayUi* ui, const std::string& id, bool add);
const FriendData* find_in(const std::vector<FriendData>& list, const std::string& id);

// Reading messages, in overlay_ui.cc.
std::string json_text(JsonObject* object, const char* key,
                      const std::string& fallback = "");
double json_number(JsonObject* object, const char* key, double fallback);
bool json_flag(JsonObject* object, const char* key, bool fallback = false);
JsonObject* json_child(JsonObject* object, const char* key);
std::vector<JsonObject*> json_objects(JsonObject* object, const char* key);
std::vector<std::string> json_texts(JsonObject* object, const char* key);

#endif  // TINTCADE_OVERLAY_STATE_H_
