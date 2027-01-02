#include "my_application.h"

#include <malloc.h>
#include <unistd.h>

#include <cstring>

static int record_screen(char** argv) {
  g_autofree gchar* self = g_file_read_link("/proc/self/exe", nullptr);
  if (self == nullptr) return 1;
  g_autofree gchar* directory = g_path_get_dirname(self);
  g_autofree gchar* program =
      g_build_filename(directory, "libexec", "tintcade-game-overlay", nullptr);
  execv(program, argv);
  return 1;
}

int main(int argc, char** argv) {
  if (argc == 2 && std::strcmp(argv[1], "--record") == 0) return record_screen(argv);
#ifdef __GLIBC__
  // By default glibc raises these limits as the app runs and then keeps freed
  // memory to itself, mostly from decoded images.
  mallopt(M_MMAP_THRESHOLD, 128 * 1024);
  mallopt(M_TRIM_THRESHOLD, 128 * 1024);
#endif
  g_autoptr(MyApplication) app = my_application_new();
  return g_application_run(G_APPLICATION(app), argc, argv);
}
