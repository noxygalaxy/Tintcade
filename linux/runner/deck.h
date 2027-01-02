#ifndef TINTCADE_DECK_H_
#define TINTCADE_DECK_H_

#include <glib.h>
#include <linux/input.h>
#include <sys/types.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "steam_process.h"

namespace deck {

inline constexpr int kVendor = 0x28de;
inline constexpr int kProduct = 0x1205;
inline constexpr size_t kReport = 64;

struct Button {
  int code, byte, bit;
};

inline constexpr Button kButtons[] = {
    {BTN_A, 8, 7},          {BTN_X, 8, 6},         {BTN_B, 8, 5},
    {BTN_Y, 8, 4},          {BTN_TL, 8, 3},        {BTN_TR, 8, 2},
    {BTN_DPAD_UP, 9, 0},    {BTN_DPAD_RIGHT, 9, 1}, {BTN_DPAD_LEFT, 9, 2},
    {BTN_DPAD_DOWN, 9, 3},  {BTN_SELECT, 9, 4},    {BTN_START, 9, 6},
    {BTN_THUMBL, 10, 6},    {BTN_THUMBR, 11, 2},
};

struct Axis {
  int code, sign, byte, low;
};

inline constexpr int kHigh = 32767;
inline constexpr Axis kAxes[] = {
    {ABS_X, 1, 48, -kHigh},   {ABS_Y, -1, 50, -kHigh},
    {ABS_RX, 1, 52, -kHigh},  {ABS_RY, -1, 54, -kHigh},
    {ABS_Z, 1, 44, 0},        {ABS_RZ, 1, 46, 0},
};

inline bool is_report(const unsigned char* data, ssize_t size) {
  return size == static_cast<ssize_t>(kReport) && data[0] == 1 &&
         data[1] == 0 && data[2] == 9;
}

inline bool steam_button(const unsigned char* data) { return data[9] & 0x20; }

inline bool more_button(const unsigned char* data) { return data[14] & 0x04; }

inline int number(const unsigned char* data, int byte) {
  return static_cast<__s16>(data[byte] | data[byte + 1] << 8);
}

struct Thumb {
  bool touched = false, pressed = false;
  double x = 0, y = 0;
};

class Thumbs {
 public:
  void feed(const unsigned char* data) {
    for (const int side : {0, 1}) {
      set(side, data[10] >> (3 + side) & 1, data[10] >> (1 + side) & 1,
          number(data, 16 + side * 4), number(data, 18 + side * 4));
    }
  }

  void set(int side, bool touched, bool pressed, int x, int y) {
    Thumb& thumb = at_[side];
    const double part = thumb.touched ? kFollow : 1;
    clicked_[side] = pressed && !thumb.pressed;
    thumb.touched = touched;
    thumb.pressed = pressed;
    if (!touched) return;
    const auto follow = [&](double& value, int raw) {
      value += (std::clamp(raw / double{kHigh}, -1.0, 1.0) - value) * part;
    };
    follow(thumb.x, x);
    follow(thumb.y, y);
  }

  bool news() {
    bool any = false;
    for (int side = 0; side < 2; ++side) {
      const Thumb &now = at_[side], &told = told_[side];
      any = any || now.touched != told.touched || now.pressed != told.pressed ||
            std::hypot(now.x - told.x, now.y - told.y) > kStill;
    }
    if (any) told_ = at_;
    return any;
  }

  bool clicked(int side) const { return clicked_[side]; }
  const std::array<Thumb, 2>& all() const { return at_; }

 private:
  static constexpr double kFollow = .35, kStill = .002;
  std::array<Thumb, 2> at_, told_;
  bool clicked_[2] = {};
};

inline std::array<unsigned char, 65> haptic(int side, bool strong) {
  const int lasts = strong ? 900 : 400;
  return {0,
          0x8f,
          8,
          static_cast<unsigned char>(side ^ 1),
          static_cast<unsigned char>(lasts & 0xff),
          static_cast<unsigned char>(lasts >> 8),
          0,
          0,
          1,
          0,
          static_cast<unsigned char>(strong ? 0 : -6)};
}

class State {
 public:
  std::vector<input_event> feed(const unsigned char* data) {
    const bool chord = steam_button(data) || more_button(data);
    std::vector<input_event> events;
    const auto add = [&events](int type, int code, int value) {
      input_event event{};
      event.type = static_cast<__u16>(type);
      event.code = static_cast<__u16>(code);
      event.value = value;
      events.push_back(event);
    };
    for (size_t i = 0; i < std::size(kButtons); ++i) {
      const Button& button = kButtons[i];
      const bool down = !chord && (data[button.byte] >> button.bit & 1) != 0;
      if (known_ && down != down_[i]) add(EV_KEY, button.code, down);
      down_[i] = down;
    }
    for (size_t i = 0; i < std::size(kAxes); ++i) {
      const Axis& axis = kAxes[i];
      const int value =
          chord ? 0
                : std::clamp(number(data, axis.byte) * axis.sign, axis.low,
                             kHigh);
      if (!known_ || value != at_[i]) add(EV_ABS, axis.code, value);
      at_[i] = value;
    }
    known_ = true;
    return events;
  }

 private:
  bool known_ = false;
  bool down_[std::size(kButtons)] = {};
  int at_[std::size(kAxes)] = {};
};

inline std::string device() {
  if (!steam_runs()) return "";
  GDir* folder = g_dir_open("/sys/class/hidraw", 0, nullptr);
  if (folder == nullptr) return "";
  std::string found;
  while (const gchar* name = g_dir_read_name(folder)) {
    const std::string about =
        std::string("/sys/class/hidraw/") + name + "/device/";
    std::ifstream descriptor(about + "report_descriptor", std::ios::binary);
    constexpr int kKeyboardOrMouse = 0x05;
    if (descriptor.get() == kKeyboardOrMouse) continue;
    std::ifstream event(about + "uevent");
    std::string line;
    while (std::getline(event, line)) {
      if (line.compare(0, 7, "HID_ID=") == 0 &&
          line.find(":000028DE:00001205") != std::string::npos) {
        found = std::string("/dev/") + name;
      }
    }
  }
  g_dir_close(folder);
  return found;
}

}  // namespace deck

#endif  // TINTCADE_DECK_H_
