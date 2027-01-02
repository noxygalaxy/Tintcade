#include "recorder_sound.h"

#include <gst/app/gstappsrc.h>

#include <algorithm>
#include <cstdlib>

#include "sound_name.h"

namespace {

constexpr int kRate = 48000;
constexpr int kChannels = 2;
constexpr gint64 kDelay = kRate / 10;
constexpr gint64 kDrift = kRate / 20;
constexpr pa_usec_t kPeriod = 20 * PA_USEC_PER_MSEC;

std::string text_of(const pa_proplist* list, const char* key) {
  const char* text = pa_proplist_gets(list, key);
  return text != nullptr ? text : "";
}

}  // namespace

ProgramSounds::~ProgramSounds() {
  if (loop_ != nullptr) {
    pa_threaded_mainloop_lock(loop_);
    while (!streams_.empty()) forget(streams_.begin()->first);
    if (context_ != nullptr) {
      pa_context_set_state_callback(context_, nullptr, nullptr);
      pa_context_set_subscribe_callback(context_, nullptr, nullptr);
      pa_context_disconnect(context_);
      pa_context_unref(context_);
    }
    pa_threaded_mainloop_unlock(loop_);
    pa_threaded_mainloop_stop(loop_);
    pa_threaded_mainloop_free(loop_);
  }
  for (const auto& program : programs_) gst_object_unref(program->source);
}

void ProgramSounds::add(const std::string& name, GstElement* source) {
  GstCaps* caps = gst_caps_new_simple(
      "audio/x-raw", "format", G_TYPE_STRING, "F32LE", "layout", G_TYPE_STRING,
      "interleaved", "rate", G_TYPE_INT, kRate, "channels", G_TYPE_INT, kChannels,
      nullptr);
  g_object_set(source, "caps", caps, "format", GST_FORMAT_TIME, "is-live", TRUE,
               "do-timestamp", FALSE, "block", FALSE, "min-latency",
               static_cast<gint64>(150 * GST_MSECOND), nullptr);
  gst_caps_unref(caps);
  auto program = std::make_unique<Program>();
  program->name = name;
  program->source = GST_ELEMENT(gst_object_ref(source));
  programs_.push_back(std::move(program));
}

void ProgramSounds::start() {
  if (programs_.empty()) return;
  loop_ = pa_threaded_mainloop_new();
  pa_mainloop_api* api = pa_threaded_mainloop_get_api(loop_);
  context_ = pa_context_new(api, "Tintcade");
  pa_context_set_state_callback(context_, on_state, this);
  pa_context_connect(context_, nullptr, PA_CONTEXT_NOFLAGS, nullptr);
  pa_context_rttime_new(context_, pa_rtclock_now() + kPeriod, on_time, this);
  pa_threaded_mainloop_start(loop_);
}

void ProgramSounds::on_state(pa_context* context, void* data) {
  if (pa_context_get_state(context) != PA_CONTEXT_READY) return;
  pa_context_set_subscribe_callback(context, on_event, data);
  if (pa_operation* asked = pa_context_subscribe(
          context, PA_SUBSCRIPTION_MASK_SINK_INPUT, nullptr, nullptr)) {
    pa_operation_unref(asked);
  }
  if (pa_operation* asked =
          pa_context_get_sink_input_info_list(context, on_program, data)) {
    pa_operation_unref(asked);
  }
}

void ProgramSounds::on_event(pa_context* context, pa_subscription_event_type_t event,
                             uint32_t index, void* data) {
  if ((event & PA_SUBSCRIPTION_EVENT_TYPE_MASK) == PA_SUBSCRIPTION_EVENT_REMOVE) {
    static_cast<ProgramSounds*>(data)->forget(index);
  } else if (pa_operation* asked = pa_context_get_sink_input_info(
                 context, index, on_program, data)) {
    pa_operation_unref(asked);
  }
}

void ProgramSounds::on_program(pa_context*, const pa_sink_input_info* info, int end,
                               void* data) {
  if (end != 0 || info == nullptr) return;
  auto* self = static_cast<ProgramSounds*>(data);
  if (self->streams_.count(info->index) > 0) return;
  const std::string name =
      sound_name_of(text_of(info->proplist, PA_PROP_APPLICATION_NAME),
                    text_of(info->proplist, PA_PROP_APPLICATION_PROCESS_BINARY),
                    text_of(info->proplist, PA_PROP_MEDIA_NAME));
  for (const auto& program : self->programs_) {
    if (program->name == name) self->listen(program.get(), info->index);
  }
}

void ProgramSounds::listen(Program* program, uint32_t index) {
  const pa_sample_spec kind = {PA_SAMPLE_FLOAT32LE, kRate, kChannels};
  pa_stream* stream = pa_stream_new(context_, "Recording", &kind, nullptr);
  if (stream == nullptr) return;
  auto one = std::make_unique<Stream>();
  one->owner = this;
  one->program = program;
  one->stream = stream;
  one->index = index;
  pa_stream_set_state_callback(stream, on_stream, one.get());
  pa_stream_set_read_callback(stream, on_sound, one.get());
  pa_buffer_attr sizes;
  sizes.maxlength = sizes.tlength = sizes.prebuf = sizes.minreq = UINT32_MAX;
  sizes.fragsize = pa_usec_to_bytes(kPeriod, &kind);
  const bool fine =
      pa_stream_set_monitor_stream(stream, index) == 0 &&
      pa_stream_connect_record(stream, nullptr, &sizes, PA_STREAM_ADJUST_LATENCY) == 0;
  streams_[index] = std::move(one);
  if (!fine) forget(index);
}

void ProgramSounds::forget(uint32_t index) {
  const auto found = streams_.find(index);
  if (found == streams_.end()) return;
  pa_stream* stream = found->second->stream;
  pa_stream_set_state_callback(stream, nullptr, nullptr);
  pa_stream_set_read_callback(stream, nullptr, nullptr);
  pa_stream_disconnect(stream);
  pa_stream_unref(stream);
  streams_.erase(found);
}

void ProgramSounds::on_stream(pa_stream* stream, void* data) {
  auto* one = static_cast<Stream*>(data);
  if (PA_STREAM_IS_GOOD(pa_stream_get_state(stream))) return;
  ProgramSounds* self = one->owner;
  const uint32_t index = one->index;
  self->forget(index);
}

gint64 ProgramSounds::now(const Program& program) {
  const GstClockTime time = gst_element_get_current_running_time(program.source);
  return GST_CLOCK_TIME_IS_VALID(time)
             ? static_cast<gint64>(gst_util_uint64_scale(time, kRate, GST_SECOND))
             : -1;
}

void ProgramSounds::on_sound(pa_stream* stream, size_t, void* data) {
  auto* one = static_cast<Stream*>(data);
  Program* program = one->program;
  while (pa_stream_readable_size(stream) > 0) {
    const void* read = nullptr;
    size_t bytes = 0;
    if (pa_stream_peek(stream, &read, &bytes) < 0 || bytes == 0) return;
    const gint64 count = bytes / (sizeof(float) * kChannels);
    const gint64 time = now(*program);
    if (time >= 0 && program->from >= 0) {
      if (one->next < 0 || std::llabs(one->next - (time - count)) > kDrift) {
        one->next = time - count;
      }
      const gint64 start = one->next - program->from;
      const auto* sound = static_cast<const float*>(read);
      if (start + count > 0) {
        const size_t size = (start + count) * kChannels;
        if (program->mixed.size() < size) program->mixed.resize(size);
        for (gint64 i = std::max<gint64>(0, -start); sound != nullptr && i < count;
             ++i) {
          for (int c = 0; c < kChannels; ++c) {
            program->mixed[(start + i) * kChannels + c] += sound[i * kChannels + c];
          }
        }
      }
      one->next += count;
    }
    pa_stream_drop(stream);
  }
}

void ProgramSounds::give(Program* program) {
  const gint64 time = now(*program);
  if (time < 0) return;
  if (program->from < 0) program->from = 0;
  const gint64 count = time - kDelay - program->from;
  if (count <= 0) return;
  const size_t size = count * kChannels;
  if (program->mixed.size() < size) program->mixed.resize(size);
  GstBuffer* buffer =
      gst_buffer_new_memdup(program->mixed.data(), size * sizeof(float));
  GST_BUFFER_PTS(buffer) =
      gst_util_uint64_scale(program->from, GST_SECOND, kRate);
  GST_BUFFER_DURATION(buffer) = gst_util_uint64_scale(count, GST_SECOND, kRate);
  program->mixed.erase(program->mixed.begin(), program->mixed.begin() + size);
  program->from += count;
  gst_app_src_push_buffer(GST_APP_SRC(program->source), buffer);
}

void ProgramSounds::on_time(pa_mainloop_api*, pa_time_event* event,
                            const struct timeval*, void* data) {
  auto* self = static_cast<ProgramSounds*>(data);
  for (const auto& program : self->programs_) self->give(program.get());
  pa_context_rttime_restart(self->context_, event, pa_rtclock_now() + kPeriod);
}
