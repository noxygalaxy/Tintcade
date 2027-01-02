#ifndef TINTCADE_RECORDER_SOUND_H_
#define TINTCADE_RECORDER_SOUND_H_

#include <gst/gst.h>
#include <pulse/pulseaudio.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

class ProgramSounds {
 public:
  ~ProgramSounds();
  void add(const std::string& name, GstElement* source);
  void start();

 private:
  struct Program {
    std::string name;
    GstElement* source = nullptr;
    std::vector<float> mixed;
    gint64 from = -1;
  };
  struct Stream {
    ProgramSounds* owner = nullptr;
    Program* program = nullptr;
    pa_stream* stream = nullptr;
    uint32_t index = 0;
    gint64 next = -1;
  };

  static void on_state(pa_context* context, void* data);
  static void on_event(pa_context* context, pa_subscription_event_type_t event,
                       uint32_t index, void* data);
  static void on_program(pa_context* context, const pa_sink_input_info* info,
                         int end, void* data);
  static void on_stream(pa_stream* stream, void* data);
  static void on_sound(pa_stream* stream, size_t bytes, void* data);
  static void on_time(pa_mainloop_api* api, pa_time_event* event,
                      const struct timeval* when, void* data);
  void listen(Program* program, uint32_t index);
  void forget(uint32_t index);
  void give(Program* program);
  static gint64 now(const Program& program);

  std::vector<std::unique_ptr<Program>> programs_;
  std::map<uint32_t, std::unique_ptr<Stream>> streams_;
  pa_threaded_mainloop* loop_ = nullptr;
  pa_context* context_ = nullptr;
};

#endif  // TINTCADE_RECORDER_SOUND_H_
