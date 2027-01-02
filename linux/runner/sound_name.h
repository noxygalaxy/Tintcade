#ifndef TINTCADE_SOUND_NAME_H_
#define TINTCADE_SOUND_NAME_H_

#include <glib.h>

#include <string>

inline std::string sound_name_of(std::string name, const std::string& binary,
                                 const std::string& media) {
  const bool engine = name.empty() || name.rfind("WEBRTC", 0) == 0 ||
                      name == "Chromium" || name == "ALSA plug-in" ||
                      name == "Playback";
  if (engine && !binary.empty()) {
    name = binary;
    name[0] = g_ascii_toupper(name[0]);
  }
  return name.empty() ? media : name;
}

#endif  // TINTCADE_SOUND_NAME_H_
