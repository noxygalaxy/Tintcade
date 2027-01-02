#ifndef TINTCADE_OVERLAY_RECORD_WINDOW_H_
#define TINTCADE_OVERLAY_RECORD_WINDOW_H_

#include <functional>

#include "overlay_state.h"

void show_record_window(OverlayUi* ui, std::function<void()> start);

#endif  // TINTCADE_OVERLAY_RECORD_WINDOW_H_
