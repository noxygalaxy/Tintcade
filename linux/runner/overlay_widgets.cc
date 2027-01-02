#include "overlay_widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <utility>
#include <vector>


namespace {

constexpr size_t kMaxImages = 160;
constexpr gsize kMaxImageBytes = 8u * 1024u * 1024u;
// Between two frames, for everything that moves together: 30 a second.
constexpr gint64 kFrameTime = 33000;
// How long a video that nobody sees stays ready.
constexpr gint64 kVideoRest = G_USEC_PER_SEC;

struct ImageFetch {
  ImageStore* images;
  std::string source;
  SoupMessage* message;
  int width;
  int height;
};

struct Picture {
  ImageStore* images;
  PictureOptions options;
};

bool ends_with(const std::string& value, const std::string& suffix) {
  return value.size() >= suffix.size() &&
         value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

struct Icon {
  const char* name;
  guint32 rgb;
};

gboolean on_icon_draw(GtkWidget* widget, cairo_t* cr, gpointer data) {
  const auto* icon = static_cast<Icon*>(data);
  const double width = gtk_widget_get_allocated_width(widget);
  const double height = gtk_widget_get_allocated_height(widget);
  const double size = std::min(width, height);
  draw_icon(cr, icon->name, (width - size) / 2, (height - size) / 2, size,
            icon->rgb);
  return TRUE;
}

void draw_initials(cairo_t* cr, GtkWidget* widget, const std::string& text,
                   double size, guint32 rgb, double width, double height) {
  PangoLayout* layout = gtk_widget_create_pango_layout(widget, text.c_str());
  PangoFontDescription* font = pango_font_description_new();
  pango_font_description_set_weight(font, PANGO_WEIGHT_BOLD);
  pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
  int text_width = 0, text_height = 0;
  pango_layout_get_pixel_size(layout, &text_width, &text_height);
  set_color(cr, rgb);
  cairo_move_to(cr, (width - text_width) / 2.0, (height - text_height) / 2.0);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
}

gboolean on_picture_draw(GtkWidget* widget, cairo_t* cr, gpointer data) {
  auto* picture = static_cast<Picture*>(data);
  const PictureOptions& options = picture->options;
  const double width = gtk_widget_get_allocated_width(widget);
  const double height = gtk_widget_get_allocated_height(widget);
  // Only what is actually on screen gets loaded.
  picture->images->request(options.source, std::max(options.width, 1), options.height);
  ImageView view;
  if (!options.video.empty()) {
    view = picture->images->show_video(options.video, width, height, widget);
  }
  if (!view) view = picture->images->show(options.source, widget);
  // Filling this shape is a lot less work than clipping to it, which counts for
  // pictures that move.
  rounded_rect_path(cr, 0, 0, width, height, options.radius);
  if (!options.clear && (!view || (!options.contain && !view.opaque()))) {
    set_color(cr, options.background);
    cairo_fill_preserve(cr);
  }
  if (view) {
    const double pw = view.width, ph = view.height;
    const double scale = options.contain ? std::min(width / pw, height / ph)
                                         : std::max(width / pw, height / ph);
    cairo_save(cr);
    cairo_translate(cr, (width - pw * scale) / 2, (height - ph * scale) / 2);
    cairo_scale(cr, scale, scale);
    view.set_source(cr);
    cairo_fill_preserve(cr);
    cairo_restore(cr);
    if (options.shade > 0) {
      set_color(cr, 0x0B0A0F, options.shade);
      cairo_fill(cr);
    }
    return TRUE;
  }
  cairo_clip(cr);
  if (!options.initials.empty()) {
    draw_initials(cr, widget, options.initials, height * 0.4, options.foreground,
                  width, height);
  } else if (options.icon != nullptr) {
    const double size = options.icon_size;
    draw_icon(cr, options.icon, (width - size) / 2, (height - size) / 2, size,
              options.foreground);
  }
  return TRUE;
}

// A picture without a fixed height gets one as soon as its shape is known.
void fit_picture(GtkWidget* widget, const Picture& picture) {
  if (picture.options.height > 0) return;
  const ImageView view = picture.images->find(picture.options.source);
  if (!view) return;
  const double pw = view.width, ph = view.height;
  // Small pictures stay small instead of turning blurry.
  const int width = std::min<double>(picture.options.width, pw);
  gtk_widget_set_size_request(
      widget, width, std::max<int>(1, std::lround(width * ph / pw)));
}

// GdkPixbuf does not read animated PNGs. Without the parts that move, they are
// normal ones that show the first picture.
GBytes* still_png(GBytes* bytes) {
  gsize size = 0;
  const auto* data = static_cast<const guint8*>(g_bytes_get_data(bytes, &size));
  constexpr gsize kStart = 8;
  if (size < kStart || std::memcmp(data, "\x89PNG\r\n\x1a\n", kStart) != 0) {
    return g_bytes_ref(bytes);
  }
  GByteArray* out = g_byte_array_sized_new(size);
  g_byte_array_append(out, data, kStart);
  for (gsize at = kStart; at + 12 <= size;) {
    guint32 length = 0;
    std::memcpy(&length, data + at, 4);
    const gsize whole = static_cast<gsize>(GUINT32_FROM_BE(length)) + 12;
    if (whole > size - at) break;
    const auto is = [&](const char* kind) {
      return std::memcmp(data + at + 4, kind, 4) == 0;
    };
    if (!is("acTL") && !is("fcTL") && !is("fdAT")) {
      g_byte_array_append(out, data + at, whole);
    }
    at += whole;
  }
  return g_byte_array_free_to_bytes(out);
}

// Makes a picture just large enough to fill what it is shown in.
GdkPixbuf* decode(GBytes* raw, int width, int height) {
  GBytes* bytes = still_png(raw);
  struct Frame {
    double width, height;
  } frame{static_cast<double>(width), static_cast<double>(height)};
  GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
  g_signal_connect(loader, "size-prepared",
                   G_CALLBACK(+[](GdkPixbufLoader* loader, int width, int height,
                                  gpointer data) {
                     const auto* frame = static_cast<Frame*>(data);
                     const double scale =
                         std::max(frame->width / width, frame->height / height);
                     if (scale >= 1) return;
                     gdk_pixbuf_loader_set_size(
                         loader, std::max<int>(1, std::ceil(width * scale)),
                         std::max<int>(1, std::ceil(height * scale)));
                   }),
                   &frame);
  const bool written = gdk_pixbuf_loader_write_bytes(loader, bytes, nullptr);
  const bool whole = gdk_pixbuf_loader_close(loader, nullptr);
  GdkPixbuf* pixbuf =
      written && whole ? gdk_pixbuf_loader_get_pixbuf(loader) : nullptr;
  if (pixbuf != nullptr) g_object_ref(pixbuf);
  g_object_unref(loader);
  g_bytes_unref(bytes);
  return pixbuf;
}

bool may_move() {
  gboolean enabled = TRUE;
  g_object_get(gtk_settings_get_default(), "gtk-enable-animations", &enabled, nullptr);
  return enabled;
}

// Whether any of it can be seen, as far as the lists it is in are concerned.
bool on_screen(GtkWidget* widget) {
  if (!gtk_widget_get_mapped(widget)) return false;
  GdkRectangle area{0, 0, gtk_widget_get_allocated_width(widget),
                    gtk_widget_get_allocated_height(widget)};
  for (GtkWidget* list = gtk_widget_get_parent(widget); list != nullptr;
       list = gtk_widget_get_parent(list)) {
    if (!GTK_IS_SCROLLED_WINDOW(list)) continue;
    int x = 0, y = 0;
    if (!gtk_widget_translate_coordinates(widget, list, area.x, area.y, &x, &y)) {
      return false;
    }
    const GdkRectangle there{x, y, area.width, area.height};
    const GdkRectangle whole{0, 0, gtk_widget_get_allocated_width(list),
                             gtk_widget_get_allocated_height(list)};
    GdkRectangle left;
    if (!gdk_rectangle_intersect(&there, &whole, &left)) return false;
    area.x += left.x - x;
    area.y += left.y - y;
    area.width = left.width;
    area.height = left.height;
  }
  return true;
}

}  // namespace

void ImageView::set_source(cairo_t* cr) const {
  if (surface != nullptr) {
    cairo_set_source_surface(cr, surface, 0, 0);
    // It is at most twice as large as it is shown, so this looks the same, and
    // it is much faster.
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    return;
  }
  // GTK converts all of the pixels every time, so it only gets those that are
  // drawn: next to something that moves that is a small part of them.
  double left = 0, top = 0, right = 0, bottom = 0, dx = 1, dy = 1;
  cairo_clip_extents(cr, &left, &top, &right, &bottom);
  cairo_device_to_user_distance(cr, &dx, &dy);
  const int more = std::ceil(std::max(std::abs(dx), std::abs(dy))) * 2 + 2;
  const GdkRectangle whole{0, 0, width, height};
  const int x = std::floor(left) - more, y = std::floor(top) - more;
  const GdkRectangle drawn{x, y, static_cast<int>(std::ceil(right)) + more - x,
                           static_cast<int>(std::ceil(bottom)) + more - y};
  GdkRectangle part;
  if (!gdk_rectangle_intersect(&whole, &drawn, &part)) part = whole;
  GdkPixbuf* pixels =
      gdk_pixbuf_new_subpixbuf(pixbuf, part.x, part.y, part.width, part.height);
  gdk_cairo_set_source_pixbuf(cr, pixels, part.x, part.y);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
  g_object_unref(pixels);
}

bool ImageView::opaque() const {
  return surface != nullptr
             ? cairo_surface_get_content(surface) == CAIRO_CONTENT_COLOR
             : pixbuf != nullptr && !gdk_pixbuf_get_has_alpha(pixbuf);
}

ImageStore::~ImageStore() {
  if (timer_ != 0) g_source_remove(timer_);
  if (cancel_ != nullptr) {
    g_cancellable_cancel(cancel_);
    g_object_unref(cancel_);
  }
  if (cache_ != nullptr) {
    soup_cache_dump(cache_);
    g_object_unref(cache_);
  }
  if (soup_ != nullptr) g_object_unref(soup_);
  for (auto& image : images_) drop(&image.second);
}

void ImageStore::drop(Image* image) {
  if (image->still != nullptr) g_object_unref(image->still);
  image->still = nullptr;
  image->moving = nullptr;
}

ImageView ImageStore::find(const std::string& source) {
  ImageView view;
  const auto found = images_.find(source);
  if (found == images_.end()) return view;
  if (found->second.moving != nullptr) {
    view.surface = found->second.moving->surface();
    view.width = cairo_image_surface_get_width(view.surface);
    view.height = cairo_image_surface_get_height(view.surface);
  } else if (found->second.still != nullptr) {
    view.pixbuf = found->second.still;
    view.width = gdk_pixbuf_get_width(view.pixbuf);
    view.height = gdk_pixbuf_get_height(view.pixbuf);
  }
  return view;
}

ImageView ImageStore::show(const std::string& source, GtkWidget* widget) {
  const auto found = images_.find(source);
  if (found != images_.end() && found->second.due != 0) {
    Image& image = found->second;
    image.shown_by.insert(widget);
    // It goes on from where it was, however long nobody saw it.
    const gint64 now = g_get_monotonic_time();
    if (image.due < now - G_USEC_PER_SEC) image.due = now;
    plan();
  }
  return find(source);
}

ImageView ImageStore::show_video(const std::string& source, int width, int height,
                                 GtkWidget* widget) {
  ImageView view;
  if (!Video::available()) return view;
  std::unique_ptr<Video>& video = videos_[source];
  if (video == nullptr) {
    if (!may_move()) return view;
    video = std::make_unique<Video>(session(), source, width, height,
                                    [this, source] { redraw_video(source); });
  }
  if (!video->ready()) return view;
  const gint64 now = g_get_monotonic_time();
  video->drawn = true;
  video->seen = now;
  if (!video->running() && on_screen(widget)) {
    video->start();
    video->due = now + kFrameTime;
  }
  if (video->running()) plan();
  view.surface = video->surface();
  if (view.surface != nullptr) {
    view.width = cairo_image_surface_get_width(view.surface);
    view.height = cairo_image_surface_get_height(view.surface);
  }
  return view;
}

void ImageStore::redraw_video(const std::string& source) {
  for (GtkWidget* tile : tiles_) {
    auto* picture =
        static_cast<Picture*>(g_object_get_data(G_OBJECT(tile), "picture"));
    if (picture != nullptr && picture->options.video == source) {
      gtk_widget_queue_draw(tile);
    }
  }
}

void ImageStore::remove(GtkWidget* tile) {
  tiles_.erase(tile);
  for (auto& image : images_) image.second.shown_by.erase(tile);
}

// Sets the timer to what comes next.
void ImageStore::plan() {
  gint64 due = G_MAXINT64;
  for (const auto& image : images_) {
    if (image.second.due != 0 && !image.second.shown_by.empty()) {
      due = std::min(due, image.second.due);
    }
  }
  for (const auto& video : videos_) {
    if (video.second->running()) due = std::min(due, video.second->due);
  }
  if (due == G_MAXINT64) return;
  due = std::max(due, moved_ + kFrameTime);
  if (timer_ != 0) {
    if (timer_due_ <= due) return;
    g_source_remove(timer_);
  }
  timer_due_ = due;
  const gint64 left = std::max<gint64>(due - g_get_monotonic_time(), 0);
  timer_ = g_timeout_add(
      (left + 500) / 1000,
      [](gpointer data) -> gboolean {
        auto* images = static_cast<ImageStore*>(data);
        images->timer_ = 0;
        images->move_on();
        images->plan();
        return G_SOURCE_REMOVE;
      },
      this);
}

void ImageStore::move_on() {
  moved_ = g_get_monotonic_time();
  // What is due soon comes along, so that the overlay is drawn less often.
  const gint64 until = moved_ + kFrameTime / 3;
  for (auto& [source, image] : images_) {
    if (image.due == 0 || image.due > until || image.shown_by.empty()) continue;
    if (std::any_of(image.shown_by.begin(), image.shown_by.end(), on_screen)) {
      const gint64 start = g_get_monotonic_time();
      for (int step = 0; step < 4 && image.due != 0 && image.due <= until; ++step) {
        const gint64 delay = image.moving->advance();
        image.due = delay == 0 ? 0 : image.due + delay;
      }
      const gint64 end = g_get_monotonic_time();
      // A picture that is a lot of work gets slower instead of using more of the
      // processor.
      if (image.due != 0) image.due = std::max(image.due, end + (end - start) * 8);
    }
    // Where it cannot be seen this only marks it, so that it is drawn and starts
    // to move again as soon as it can.
    for (GtkWidget* widget : image.shown_by) gtk_widget_queue_draw(widget);
    image.shown_by.clear();
  }
  for (auto& [source, video] : videos_) {
    if (!video->running() || video->due > until) continue;
    bool seen = false;
    for (GtkWidget* tile : tiles_) {
      auto* picture =
          static_cast<Picture*>(g_object_get_data(G_OBJECT(tile), "picture"));
      seen = seen || (picture != nullptr && picture->options.video == source &&
                      on_screen(tile));
    }
    if (seen && video->drawn) {
      video->drawn = false;
      video->due =
          std::max<gint64>(video->due + G_USEC_PER_SEC / Video::kFps, moved_);
      video->read();
    } else if (moved_ - video->seen > kVideoRest) {
      video->stop();
      redraw_video(source);
    } else {
      video->due = moved_ + kVideoRest / 4;
    }
  }
}

void ImageStore::release() {
  std::set<std::string> used, playing;
  for (GtkWidget* tile : tiles_) {
    auto* picture =
        static_cast<Picture*>(g_object_get_data(G_OBJECT(tile), "picture"));
    if (picture == nullptr) continue;
    used.insert(picture->options.source);
    playing.insert(picture->options.video);
  }
  for (auto video = videos_.begin(); video != videos_.end();) {
    video = playing.count(video->first) != 0 ? std::next(video) : videos_.erase(video);
  }
  for (auto image = images_.begin(); image != images_.end();) {
    if (used.count(image->first) != 0) {
      ++image;
      continue;
    }
    drop(&image->second);
    tried_.erase(image->first);
    image = images_.erase(image);
  }
  if (cache_ != nullptr) soup_cache_dump(cache_);
}

// Empty when it stands still.
ImageStore::Image ImageStore::moving_image(GBytes* bytes, int width, int height) {
  Image image;
  if (may_move()) image.moving = Animation::open(bytes, width, height);
  if (image.moving != nullptr && image.moving->first_delay() != 0) {
    image.due = g_get_monotonic_time() + image.moving->first_delay();
  }
  return image;
}

void ImageStore::store(const std::string& source, Image image) {
  if (images_.size() >= kMaxImages) release();
  Image& kept = images_[source];
  drop(&kept);
  kept = std::move(image);
  for (GtkWidget* tile : tiles_) {
    auto* picture =
        static_cast<Picture*>(g_object_get_data(G_OBJECT(tile), "picture"));
    if (picture == nullptr) {  // A label with pictures.
      gtk_widget_queue_draw(tile);
      continue;
    }
    if (picture->options.source != source) continue;
    fit_picture(tile, *picture);
    gtk_widget_queue_draw(tile);
  }
}

void ImageStore::on_loaded(GObject* object, GAsyncResult* result, gpointer data) {
  auto* fetch = static_cast<ImageFetch*>(data);
  GError* error = nullptr;
  GBytes* bytes = soup_session_send_and_read_finish(SOUP_SESSION(object), result,
                                                    &error);
  const guint status = soup_message_get_status(fetch->message);
  // Without bytes when the request was cancelled, and the store is gone then.
  if (bytes != nullptr && status >= 200 && status < 300 &&
      g_bytes_get_size(bytes) <= kMaxImageBytes) {
    Image image = moving_image(bytes, fetch->width, fetch->height);
    if (image.moving == nullptr) {
      image.still = decode(bytes, fetch->width, fetch->height);
    }
    if (image.still != nullptr || image.moving != nullptr) {
      fetch->images->store(fetch->source, std::move(image));
    }
  } else if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
             (error != nullptr || status == 429 || status >= 500)) {
    // The connection was away for a moment. It is asked for again when it is
    // drawn the next time.
    fetch->images->tried_.erase(fetch->source);
  }
  g_clear_error(&error);
  if (bytes != nullptr) g_bytes_unref(bytes);
  g_object_unref(fetch->message);
  delete fetch;
}

GCancellable* ImageStore::cancel() {
  if (cancel_ == nullptr) cancel_ = g_cancellable_new();
  return cancel_;
}

// Large pictures from the disk, such as screenshots.
void ImageStore::decode_later(const std::string& source, int width) {
  struct Job {
    ImageStore* images;
    std::string source;
    int width;
  };
  GTask* task = g_task_new(
      nullptr, cancel(),
      [](GObject*, GAsyncResult* result, gpointer) {
        auto* job = static_cast<Job*>(g_task_get_task_data(G_TASK(result)));
        // Nothing when it was cancelled, and the store is gone then.
        auto* still =
            static_cast<GdkPixbuf*>(g_task_propagate_pointer(G_TASK(result), nullptr));
        if (still == nullptr) return;
        Image image;
        image.still = still;
        job->images->store(job->source, std::move(image));
      },
      nullptr);
  g_task_set_task_data(task, new Job{this, source, width},
                       [](gpointer data) { delete static_cast<Job*>(data); });
  g_task_run_in_thread(task, [](GTask* task, gpointer, gpointer data, GCancellable*) {
    const auto* job = static_cast<Job*>(data);
    g_task_return_pointer(task,
                          gdk_pixbuf_new_from_file_at_scale(
                              job->source.c_str(), job->width, -1, TRUE, nullptr),
                          g_object_unref);
  });
  g_object_unref(task);
}

SoupSession* ImageStore::session() {
  if (soup_ == nullptr) {
    soup_ = soup_session_new();
    // The same avatars every time the overlay opens. On disk they take no memory
    // and need no connection.
    gchar* folder =
        g_build_filename(g_get_user_cache_dir(), "tintcade", "pictures", nullptr);
    cache_ = soup_cache_new(folder, SOUP_CACHE_SINGLE_USER);
    g_free(folder);
    soup_cache_set_max_size(cache_, 24 * 1024 * 1024);
    soup_session_add_feature(soup_, SOUP_SESSION_FEATURE(cache_));
    soup_cache_load(cache_);
    soup_session_set_timeout(soup_, 12);
    soup_session_set_idle_timeout(soup_, 8);
  }
  return soup_;
}

void ImageStore::request(const std::string& source, int width, int height) {
  if (source.empty()) return;
  const auto tried = tried_.insert({source, width});
  if (!tried.second) {
    if (width <= tried.first->second) return;
    tried.first->second = width;
  }
  if (source[0] == '/') {
    Image image;
    bool large = false;
    if (GMappedFile* file = g_mapped_file_new(source.c_str(), FALSE, nullptr)) {
      GBytes* bytes = g_mapped_file_get_bytes(file);
      if (g_bytes_get_size(bytes) <= kMaxImageBytes) {
        image = moving_image(bytes, width, height);
      }
      large = g_bytes_get_size(bytes) > 256 * 1024;
      g_bytes_unref(bytes);
      g_mapped_file_unref(file);
    }
    if (image.moving == nullptr && large) {
      decode_later(source, width);
      return;
    }
    if (image.moving == nullptr) {
      image.still =
          gdk_pixbuf_new_from_file_at_scale(source.c_str(), width, -1, TRUE, nullptr);
    }
    if (image.moving != nullptr || image.still != nullptr) {
      store(source, std::move(image));
    }
    return;
  }
  if (!image_host_allowed(source) &&
      (source != trusted || safe_https_url(source).empty())) {
    return;
  }
  SoupMessage* message = soup_message_new(SOUP_METHOD_GET, source.c_str());
  if (message == nullptr) return;
  SoupMessageHeaders* headers = soup_message_get_request_headers(message);
  soup_message_headers_replace(headers, "User-Agent", "Tintcade/1.0");
  soup_message_headers_replace(headers, "Accept", "image/*");
  soup_session_send_and_read_async(session(), message, G_PRIORITY_DEFAULT, cancel(),
                                   on_loaded,
                                   new ImageFetch{this, source, message, width, height});
}

double ease_out_cubic(double t) { return 1 - std::pow(1 - t, 3); }

double ease_out_quint(double t) { return 1 - std::pow(1 - t, 5); }

double ease_out_expo(double t) { return t >= 1 ? 1 : 1 - std::pow(2, -10 * t); }

double ease_out_back(double t) {
  constexpr double k = 1.70158;
  return 1 + (k + 1) * std::pow(t - 1, 3) + k * std::pow(t - 1, 2);
}

namespace {

struct Moving {
  Motion motion;
  double opacity = 1;  // Once it is there.
  gint64 start = 0;
  int x = 0, y = 0;
  guint tick = 0;
  gulong draw = 0;
};

constexpr char kMoving[] = "moving";

Moving* moving(GtkWidget* widget) {
  return static_cast<Moving*>(g_object_get_data(G_OBJECT(widget), kMoving));
}

gboolean on_moving_draw(GtkWidget* widget, cairo_t* cr, gpointer data) {
  const auto* state = static_cast<Moving*>(data);
  // GTK undoes this after every handler, so the widget is drawn in here.
  cairo_translate(cr, state->x, state->y);
  GTK_WIDGET_GET_CLASS(widget)->draw(widget, cr);
  return TRUE;
}

// Where a widget may draw. It grows while the widget is on its way.
void set_reach(GtkWidget* widget, double x, double y) {
  GtkAllocation area;
  gtk_widget_get_allocation(widget, &area);
  const int dx = std::ceil(std::abs(x)), dy = std::ceil(std::abs(y));
  area.x -= dx;
  area.y -= dy;
  area.width += 2 * dx;
  area.height += 2 * dy;
  gtk_widget_set_clip(widget, &area);
}

gboolean on_moving_frame(GtkWidget* widget, GdkFrameClock* clock, gpointer data) {
  auto* state = static_cast<Moving*>(data);
  const gint64 now = gdk_frame_clock_get_frame_time(clock);
  if (state->start == 0) state->start = now + state->motion.delay * 1000;
  const double t = std::clamp(
      (now - state->start) / (state->motion.duration * 1000.0), 0.0, 1.0);
  // Closed before it was there.
  const bool hidden = !gtk_widget_get_visible(widget);
  if (t >= 1 || hidden) {
    const double opacity = state->opacity;
    state->tick = 0;  // Returning removes it.
    g_signal_handler_disconnect(widget, state->draw);
    g_object_set_data(G_OBJECT(widget), kMoving, nullptr);
    gtk_widget_set_opacity(widget, opacity);
    if (hidden) return G_SOURCE_REMOVE;  // GTK has no area for it.
    gtk_widget_queue_draw(widget);
    set_reach(widget, 0, 0);
    return G_SOURCE_REMOVE;
  }
  const double left = 1 - state->motion.ease(t);
  state->x = std::lround(state->motion.x * left);
  state->y = std::lround(state->motion.y * left);
  set_reach(widget, state->motion.x, state->motion.y);
  gtk_widget_set_opacity(widget, state->opacity * ease_out_cubic(t));
  gtk_widget_queue_draw(widget);
  return G_SOURCE_CONTINUE;
}

}  // namespace

void animate_in(GtkWidget* widget, const Motion& motion) {
  gboolean enabled = TRUE;
  g_object_get(gtk_widget_get_settings(widget), "gtk-enable-animations", &enabled,
               nullptr);
  if (!enabled) return;
  Moving* state = moving(widget);
  if (state == nullptr) {
    state = new Moving();
    state->opacity = gtk_widget_get_opacity(widget);
    state->draw =
        g_signal_connect(widget, "draw", G_CALLBACK(on_moving_draw), state);
    state->tick = gtk_widget_add_tick_callback(widget, on_moving_frame, state,
                                               nullptr);
    g_object_set_data_full(G_OBJECT(widget), kMoving, state, [](gpointer data) {
      delete static_cast<Moving*>(data);
    });
  }
  state->motion = motion;
  state->start = 0;
  state->x = std::lround(motion.x);
  state->y = std::lround(motion.y);
  gtk_widget_set_opacity(widget, 0);
}

void set_opacity(GtkWidget* widget, double opacity) {
  if (Moving* state = moving(widget)) {
    state->opacity = opacity;
  } else {
    gtk_widget_set_opacity(widget, opacity);
  }
}

// A drawing area with a window of its own would lie above the button it is put
// into later, and take its clicks.
GtkWidget* drawing_new() {
  GtkWidget* area = gtk_drawing_area_new();
  gtk_widget_set_has_window(area, FALSE);
  return area;
}

GtkWidget* icon_new(const char* name, int size, guint32 rgb) {
  GtkWidget* area = drawing_new();
  gtk_widget_set_size_request(area, size, size);
  gtk_widget_set_halign(area, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(area, GTK_ALIGN_CENTER);
  g_signal_connect_data(
      area, "draw", G_CALLBACK(on_icon_draw), new Icon{name, rgb},
      [](gpointer data, GClosure*) { delete static_cast<Icon*>(data); },
      static_cast<GConnectFlags>(0));
  return area;
}

GtkWidget* picture_new(ImageStore* images, const PictureOptions& options) {
  GtkWidget* area = drawing_new();
  gtk_widget_set_size_request(area, options.width,
                              options.height > 0 ? options.height : 1);
  gtk_widget_set_halign(area, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(area, GTK_ALIGN_CENTER);
  auto* picture = new Picture{images, options};
  g_object_set_data(G_OBJECT(area), "picture", picture);
  images->add(area);
  fit_picture(area, *picture);
  g_signal_connect(area, "draw", G_CALLBACK(on_picture_draw), picture);
  g_signal_connect(area, "destroy",
                   G_CALLBACK(+[](GtkWidget* widget, gpointer data) {
                     auto* picture = static_cast<Picture*>(data);
                     g_signal_handlers_disconnect_by_data(widget, data);
                     picture->images->remove(widget);
                     delete picture;
                   }),
                   picture);
  return area;
}

namespace {

struct InlinePicture {
  ImageStore* images;
  std::string source;
};

void draw_inline_picture(cairo_t* cr, PangoAttrShape* shape, gboolean do_path,
                         gpointer label) {
  const auto* picture = static_cast<InlinePicture*>(shape->data);
  double x = 0, y = 0;
  cairo_get_current_point(cr, &x, &y);
  const double size = shape->ink_rect.width / static_cast<double>(PANGO_SCALE);
  y += shape->ink_rect.y / static_cast<double>(PANGO_SCALE);
  if (do_path) return;
  picture->images->request(picture->source, static_cast<int>(size));
  const ImageView view =
      picture->images->show(picture->source, static_cast<GtkWidget*>(label));
  if (!view) return;
  cairo_save(cr);
  cairo_translate(cr, x, y);
  const double scale = size / std::max(view.width, view.height);
  cairo_scale(cr, scale, scale);
  view.set_source(cr);
  cairo_paint(cr);
  cairo_restore(cr);
}

}  // namespace

GtkWidget* picture_label_new(ImageStore* images, const std::string& text,
                             const std::vector<std::string>& pictures, int size) {
  GtkWidget* label = gtk_label_new(text.c_str());
  if (pictures.empty()) return label;
  pango_cairo_context_set_shape_renderer(gtk_widget_get_pango_context(label),
                                         draw_inline_picture, label, nullptr);
  PangoAttrList* attributes = pango_attr_list_new();
  const std::string mark = "\xEF\xBF\xBC";
  size_t at = 0;
  for (const std::string& source : pictures) {
    at = text.find(mark, at);
    if (at == std::string::npos) break;
    const PangoRectangle area{0, -size * PANGO_SCALE * 4 / 5, size * PANGO_SCALE,
                              size * PANGO_SCALE};
    PangoAttribute* shape = pango_attr_shape_new_with_data(
        &area, &area, new InlinePicture{images, source},
        [](gconstpointer data) -> gpointer {
          return new InlinePicture(*static_cast<const InlinePicture*>(data));
        },
        [](gpointer data) { delete static_cast<InlinePicture*>(data); });
    shape->start_index = at;
    at += mark.size();
    shape->end_index = at;
    pango_attr_list_insert(attributes, shape);
  }
  gtk_label_set_attributes(GTK_LABEL(label), attributes);
  pango_attr_list_unref(attributes);
  images->add(label);
  g_signal_connect(label, "destroy",
                   G_CALLBACK(+[](GtkWidget* widget, gpointer data) {
                     static_cast<ImageStore*>(data)->remove(widget);
                   }),
                   images);
  return label;
}

static std::set<std::string>& hidden_classes() {
  static std::set<std::string> names;
  return names;
}

void add_class(GtkWidget* widget, const char* name) {
  gtk_style_context_add_class(gtk_widget_get_style_context(widget), name);
  if (!hidden_classes().empty() && hidden_classes().count(name) != 0) {
    // What is never shown is never drawn, so its pictures are not loaded.
    gtk_widget_set_no_show_all(widget, TRUE);
    gtk_widget_hide(widget);
  }
}

void set_class(GtkWidget* widget, const char* name, bool enabled) {
  GtkStyleContext* context = gtk_widget_get_style_context(widget);
  enabled ? gtk_style_context_add_class(context, name)
          : gtk_style_context_remove_class(context, name);
}

void set_margin(GtkWidget* widget, int top, int right, int bottom, int left) {
  gtk_widget_set_margin_top(widget, top);
  gtk_widget_set_margin_end(widget, right);
  gtk_widget_set_margin_bottom(widget, bottom);
  gtk_widget_set_margin_start(widget, left);
}

void clear_container(GtkWidget* container) {
  gtk_container_foreach(
      GTK_CONTAINER(container),
      [](GtkWidget* child, gpointer) { gtk_widget_destroy(child); }, nullptr);
}

GtkWidget* caption_new(const Words& text) { return gtk_label_new(text.text.c_str()); }

void set_tip(GtkWidget* widget, const Words& text) {
  gtk_widget_set_tooltip_text(widget, text.text.c_str());
}

void set_placeholder(GtkWidget* entry, const Words& text) {
  gtk_entry_set_placeholder_text(GTK_ENTRY(entry), text.text.c_str());
}

GtkWidget* label_new(const Words& text, const char* css_class) {
  GtkWidget* label = caption_new(text);
  gtk_label_set_xalign(GTK_LABEL(label), 0);
  gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode(GTK_LABEL(label), TRUE);
  add_class(label, css_class);
  return label;
}

GtkWidget* paragraph_new(const Words& text, const char* css_class) {
  GtkWidget* label = caption_new(text);
  gtk_label_set_xalign(GTK_LABEL(label), 0);
  gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
  gtk_label_set_line_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
  // Without this the text asks for its full width and widens the panel.
  gtk_label_set_max_width_chars(GTK_LABEL(label), 1);
  gtk_widget_set_hexpand(label, TRUE);
  gtk_widget_set_halign(label, GTK_ALIGN_FILL);
  add_class(label, css_class);
  return label;
}

GtkWidget* box_new(bool vertical, int spacing) {
  return gtk_box_new(
      vertical ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, spacing);
}

void append(GtkWidget* box, GtkWidget* child, bool expand) {
  gtk_box_pack_start(GTK_BOX(box), child, expand, expand, 0);
}

void connect_clicked(GtkWidget* button, std::function<void()> clicked) {
  g_signal_connect_data(
      button, "clicked",
      G_CALLBACK(+[](GtkButton*, gpointer data) {
        (*static_cast<std::function<void()>*>(data))();
      }),
      new std::function<void()>(std::move(clicked)),
      [](gpointer data, GClosure*) {
        delete static_cast<std::function<void()>*>(data);
      },
      static_cast<GConnectFlags>(0));
}

void connect_menu(GtkWidget* widget, std::function<void(double, double)> open) {
  using Open = std::function<void(double, double)>;
  auto* shared = new Open(std::move(open));
  g_signal_connect_data(
      widget, "button-press-event",
      G_CALLBACK(+[](GtkWidget*, GdkEventButton* event, gpointer data) -> gboolean {
        if (!gdk_event_triggers_context_menu(reinterpret_cast<GdkEvent*>(event))) {
          return FALSE;
        }
        (*static_cast<Open*>(data))(event->x, event->y);
        return TRUE;
      }),
      shared, [](gpointer data, GClosure*) { delete static_cast<Open*>(data); },
      static_cast<GConnectFlags>(0));
  // The menu key and Shift+F10.
  g_signal_connect(widget, "popup-menu",
                   G_CALLBACK(+[](GtkWidget* widget, gpointer data) -> gboolean {
                     (*static_cast<Open*>(data))(
                         gtk_widget_get_allocated_width(widget) / 2.0,
                         gtk_widget_get_allocated_height(widget) / 2.0);
                     return TRUE;
                   }),
                   shared);
}

GtkWidget* button_new(const char* css_class, GtkWidget* child,
                      std::function<void()> clicked) {
  GtkWidget* button = gtk_button_new();
  add_class(button, css_class);
  gtk_widget_set_focus_on_click(button, FALSE);
  if (child != nullptr) gtk_container_add(GTK_CONTAINER(button), child);
  connect_clicked(button, std::move(clicked));
  return button;
}

std::string trim_copy(const std::string& value) {
  const char* space = " \t\r\n";
  const size_t start = value.find_first_not_of(space);
  if (start == std::string::npos) return "";
  return value.substr(start, value.find_last_not_of(space) - start + 1);
}

std::string fold_case(const std::string& value) {
  gchar* folded = g_utf8_casefold(value.c_str(), -1);
  std::string out = folded;
  g_free(folded);
  return out;
}

std::string initials_for(const std::string& name) {
  std::string result;
  int words = 0;
  bool start = true;
  for (const char* p = name.c_str(); *p != '\0' && words < 2;
       p = g_utf8_next_char(p)) {
    const gunichar c = g_utf8_get_char(p);
    if (g_unichar_isspace(c)) {
      start = true;
    } else if (start) {
      char buffer[6];
      result.append(buffer, g_unichar_to_utf8(g_unichar_toupper(c), buffer));
      start = false;
      ++words;
    }
  }
  return result.empty() ? "?" : result;
}

std::string safe_https_url(const std::string& raw) {
  const std::string value = trim_copy(raw);
  if (value.compare(0, 8, "https://") != 0) return "";
  for (unsigned char c : value) {
    if (c <= 0x20 || c == '"' || c == '\'' || c == '<' || c == '>' || c == '`') {
      return "";
    }
  }
  return value.size() > 8 && value[8] != '/' ? value : "";
}

bool image_host_allowed(const std::string& url) {
  const std::string valid = safe_https_url(url);
  if (valid.empty()) return false;
  std::string host = valid.substr(8, valid.find_first_of("/?#", 8) - 8);
  if (host.find('@') != std::string::npos) return false;
  for (char& c : host) c = g_ascii_tolower(c);
  for (const char* suffix :
       {"steamstatic.com", "steampowered.com", "steamcommunity.com",
        "steamusercontent.com", "akamaihd.net"}) {
    if (host == suffix || ends_with(host, std::string(".") + suffix)) return true;
  }
  return false;
}

static const char kCss[] = R"CSS(
* {
  font-family: "Google Sans", "Roboto", "Noto Sans", sans-serif;
  text-shadow: none;
  -gtk-icon-shadow: none;
}
window { background-color: transparent; }
window.record-window { background-color: #141218; color: #e6e0e9; }
.scrim { background-color: rgba(11, 10, 15, 0.55); }
.game-title { font-size: 26px; font-weight: 700; color: #e6e0e9; }
.session, .shortcut { font-size: 14px; color: #cac4d0; }
.clock { font-size: 16px; font-weight: 500; color: #e6e0e9; }
button, entry {
  background-image: none;
  background-color: transparent;
  border: none;
  box-shadow: none;
  outline: none;
  padding: 0;
  margin: 0;
  min-width: 0;
  min-height: 0;
}
button.pill {
  background-color: #211f26;
  border-radius: 24px;
  padding: 0 24px;
}
button.pill:hover { background-color: #2f2d35; }
.panel {
  background-color: rgba(33, 31, 38, 0.97);
  border-radius: 28px;
}
.panel.solid { background-color: #211f26; }
.strip { background-color: rgba(33, 31, 38, 0.9); border-radius: 24px; }
.way-back {
  background-color: #211f26;
  border-radius: 0 0 24px 24px;
  padding: 6px 12px 6px 6px;
}
.way-back button.pill { min-height: 36px; padding: 0 16px; }
.panel-title { font-size: 16px; font-weight: 500; color: #e6e0e9; }
button.icon-button { border-radius: 10px; }
button.icon-button:hover { background-color: rgba(230, 224, 233, 0.12); }
button.icon-button.on { background-color: #d0bcff; }
button.icon-button:focus, button.row:focus, button.pill:focus,
.row { background-color: #36343b; border-radius: 16px; }
button.row:hover { background-color: #423f48; }
.popup-menu { background-color: #2f2d35; border-radius: 16px; padding: 6px; }
button.menu-item { border-radius: 10px; min-height: 40px; padding: 0 12px; }
button.menu-item:hover, button.menu-item:focus { background-color: #423f48; }
.row-title { font-size: 15px; color: #e6e0e9; }
.row-sub { font-size: 12px; color: #cac4d0; }
button.card { border-radius: 20px; }
button.card:hover { background-color: rgba(230, 224, 233, 0.1); }
button.card:focus { box-shadow: inset 0 0 0 2px #d0bcff; }
.big { font-size: 30px; font-weight: 700; color: #d0bcff; }
.field {
  background-color: #141218;
  border-radius: 22px;
  color: #e6e0e9;
  caret-color: #d0bcff;
  font-size: 14px;
  min-height: 44px;
  padding: 0 20px;
}
entry.field:focus { box-shadow: inset 0 0 0 2px #4f378b; }
entry selection, textview text selection {
  background-color: #4f378b;
  color: #eaddff;
}
entry image { color: #cac4d0; }
.message { min-height: 52px; border-radius: 26px; color: #cac4d0; }
button.message:hover { background-color: #201d26; color: #e6e0e9; }
.bubble {
  background-color: rgba(230, 224, 233, 0.12);
  border-radius: 18px;
  color: #e6e0e9;
  font-size: 14px;
  padding: 8px 14px;
}
.picture-button { border-radius: 12px; padding: 4px; }
.picture-button:hover { background-color: rgba(230, 224, 233, 0.12); }
.bubble.mine { background-color: #4f378b; color: #eaddff; }
.article-title { font-size: 24px; font-weight: 700; color: #e6e0e9; }
.article-heading { font-size: 18px; font-weight: 700; color: #e6e0e9; }
.article-text { font-size: 15px; color: #d6d0da; }
.article-by { font-size: 13px; font-weight: 700; color: #d0bcff; }
.hint { font-size: 14px; color: #cac4d0; }
.section { font-size: 16px; font-weight: 500; color: #e6e0e9; }
.card-box { background-color: rgba(54, 52, 59, 0.75); border-radius: 18px; padding: 12px; }
.stat { font-size: 18px; font-weight: 700; color: #e6e0e9; }
.level { font-size: 15px; font-weight: 700; color: #e6e0e9; border: 2px solid #d0bcff; border-radius: 22px; min-width: 32px; min-height: 36px; padding: 0 2px; }
.group-name { font-size: 13px; font-weight: 700; color: #cac4d0; }
button.group { border-radius: 10px; padding: 4px 6px; }
button.group:hover { background-color: rgba(230, 224, 233, 0.1); }
.badge {
  background-color: #efb8c8;
  color: #492532;
  border-radius: 10px;
  min-width: 8px;
  min-height: 20px;
  padding: 0 6px;
  font-size: 12px;
  font-weight: 700;
}
button.choice {
  background-color: #36343b;
  color: #cac4d0;
  border-radius: 16px;
  min-height: 32px;
  padding: 0 14px;
  font-size: 13px;
}
button.choice:hover { background-color: #423f48; }
button.choice.on { background-color: #d0bcff; color: #381e72; }
button.group:focus, button.choice:focus { box-shadow: inset 0 0 0 2px #d0bcff; }
button.choice.on:focus { box-shadow: inset 0 0 0 2px #381e72; }
.metric { font-size: 11px; color: #cac4d0; }
.metric-value { font-size: 22px; font-weight: 700; color: #e6e0e9; }
.metric-value.narrow { font-size: 18px; }
button.filled {
  background-color: #d0bcff;
  color: #381e72;
  border-radius: 24px;
  min-height: 48px;
  padding: 0 32px;
  font-size: 15px;
  font-weight: 700;
}
button.filled:hover { background-color: #ddceff; }
button.tonal {
  background-color: #4a4458;
  color: #e6e0e9;
  border-radius: 24px;
  min-height: 48px;
  padding: 0 24px;
  font-size: 15px;
  font-weight: 500;
}
button.tonal:hover { background-color: #575066; }
entry.note-title { font-size: 20px; font-weight: 700; color: #e6e0e9; }
textview, textview text {
  background-color: transparent;
  color: #e6e0e9;
  caret-color: #d0bcff;
  font-size: 15px;
}
.track-title { font-size: 22px; font-weight: 700; color: #e6e0e9; }
.track-artist { font-size: 14px; color: #cac4d0; }
scrolledwindow, viewport { background-color: transparent; border: none; }
scrolledwindow undershoot, scrolledwindow overshoot { background: none; }
scrollbar { background-color: transparent; border: none; }
scrollbar slider {
  min-width: 6px;
  min-height: 24px;
  border-radius: 99px;
  border: none;
  background-color: rgba(202, 196, 208, 0.4);
}
scale { padding: 0; min-width: 0; }
scale trough {
  min-height: 8px;
  border: none;
  border-radius: 4px;
  background-image: none;
  background-color: #4a4458;
}
scale highlight {
  border: none;
  border-radius: 4px;
  background-image: none;
  background-color: #d0bcff;
}
scale slider {
  min-width: 16px;
  min-height: 16px;
  margin: -4px;
  border: none;
  border-radius: 8px;
  box-shadow: none;
  background-image: none;
  background-color: #eaddff;
}
.notice {
  background-color: rgba(47, 45, 53, 0.98);
  border-radius: 20px;
  padding: 12px 20px 12px 14px;
}
tooltip { background-color: #36343b; border-radius: 10px; }
tooltip * { font-size: 13px; color: #e6e0e9; }
)CSS";

namespace {

// The colours the style sheet above is written with, by their names in the app.
struct ThemeColor {
  const char* name;
  guint32 color;
  guint32* tint;
};
constexpr guint32 kNone = 0xFFFFFFFF;
const ThemeColor kTheme[] = {
    {"on-surface", 0xE6E0E9, &tint::kText},
    {"on-surface-variant", 0xCAC4D0, &tint::kMuted},
    {"on-surface-variant", 0xD6D0DA, nullptr},
    {"primary", 0xD0BCFF, &tint::kPrimary},
    {"primary", 0xDDCEFF, nullptr},
    {"on-primary", 0x381E72, &tint::kOnPrimary},
    {"primary-container", 0x4F378B, &tint::kContainer},
    {"on-primary-container", 0xEADDFF, &tint::kOnContainer},
    {"surface-variant", 0x4A4458, &tint::kTrack},
    {"surface-variant", 0x575066, nullptr},
    {"tertiary", 0xEFB8C8, &tint::kMarker},
    {"on-tertiary", 0x492532, nullptr},
    {"surface-container", 0x211F26, nullptr},
    {"surface-container-high", 0x2F2D35, nullptr},
    {"surface-container-highest", 0x36343B, &tint::kRow},
    {"surface-container-high", 0x2B2930, &tint::kEmpty},
    {"surface-container-highest", 0x423F48, nullptr},
    {"surface-container-lowest", 0x141218, nullptr},
    {"surface-container-lowest", 0x201D26, nullptr},
    {"scrim", 0x0B0A0F, nullptr},
};
std::map<guint32, guint32>& replaced_colors() {
  static std::map<guint32, guint32> colors;
  return colors;
}

void replace_all(std::string* text, const std::string& from, const std::string& to) {
  for (size_t at = text->find(from); at != std::string::npos;
       at = text->find(from, at + to.size())) {
    text->replace(at, from.size(), to);
  }
}

}  // namespace

void set_theme(const std::map<std::string, guint32>& colors, double corners) {
  corner_scale = std::clamp(corners, 0.0, 4.0);
  replaced_colors().clear();
  for (const ThemeColor& theme : kTheme) {
    const auto found = colors.find(theme.name);
    const guint32 color = found == colors.end() ? kNone : found->second;
    if (theme.tint != nullptr) *theme.tint = color == kNone ? theme.color : color;
    if (color != kNone) replaced_colors()[theme.color] = color;
  }
}

void set_hidden_classes(const std::set<std::string>& names) {
  hidden_classes() = names;
}

std::string scale_css(const std::string& css, double scale) {
  std::string out;
  for (const char* p = css.c_str(); *p != '\0';) {
    char* end = nullptr;
    const bool number =
        g_ascii_isdigit(*p) &&
        (p == css.c_str() || (!g_ascii_isalnum(p[-1]) && p[-1] != '#' && p[-1] != '.'));
    const double value = number ? g_ascii_strtod(p, &end) : 0;
    if (number && end[0] == 'p' && end[1] == 'x') {
      out += std::to_string(std::max(1L, std::lround(value * scale))) + "px";
      p = end + 2;
    } else if (number) {
      out.append(p, end - p);
      p = end;
    } else {
      out += *p++;
    }
  }
  return out;
}
std::string overlay_css(double scale) {
  std::string css = kCss;
  for (const auto& [from, to] : replaced_colors()) {
    char old_hex[8], new_hex[8], old_rgb[32], new_rgb[32];
    g_snprintf(old_hex, sizeof old_hex, "#%06x", from);
    g_snprintf(new_hex, sizeof new_hex, "#%06X", to);
    g_snprintf(old_rgb, sizeof old_rgb, "rgba(%u, %u, %u,", from >> 16,
               from >> 8 & 0xFF, from & 0xFF);
    g_snprintf(new_rgb, sizeof new_rgb, "rgba( %u, %u, %u,", to >> 16,
               to >> 8 & 0xFF, to & 0xFF);
    // Written differently, so that no colour is replaced twice.
    replace_all(&css, old_hex, new_hex);
    replace_all(&css, old_rgb, new_rgb);
  }
  if (corner_scale != 1) {
    constexpr char kRadius[] = "border-radius: ";
    size_t at = 0;
    while ((at = css.find(kRadius, at)) != std::string::npos) {
      at += sizeof kRadius - 1;
      const size_t end = css.find("px", at);
      if (end == std::string::npos) break;
      const long radius = std::lround(corner(std::atof(css.c_str() + at)));
      css.replace(at, end - at, std::to_string(radius));
    }
  }
  return scale_css(css, scale);
}
