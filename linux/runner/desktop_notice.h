#ifndef TINTCADE_DESKTOP_NOTICE_H_
#define TINTCADE_DESKTOP_NOTICE_H_

#include <gio/gio.h>

inline void notify_desktop(const gchar* title, const gchar* body) {
  g_autoptr(GDBusConnection) bus =
      g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
  if (bus == nullptr) return;
  g_autofree gchar* safe = g_markup_escape_text(body, -1);
  GVariantBuilder hints;
  g_variant_builder_init(&hints, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&hints, "{sv}", "desktop-entry",
                        g_variant_new_string(APPLICATION_ID));
  g_autoptr(GVariant) answer = g_dbus_connection_call_sync(
      bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
      "org.freedesktop.Notifications", "Notify",
      g_variant_new("(susssasa{sv}i)", "Tintcade", 0u, APPLICATION_ID, title, safe,
                    nullptr, &hints, -1),
      nullptr, G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, nullptr);
}

#endif  // TINTCADE_DESKTOP_NOTICE_H_
