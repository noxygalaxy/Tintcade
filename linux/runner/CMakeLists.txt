cmake_minimum_required(VERSION 3.13)
project(runner LANGUAGES CXX)

# Define the application target. To change its name, change BINARY_NAME in the
# top-level CMakeLists.txt, not the value here, or `flutter run` will no longer
# work.
#
# Any new source files that you add to the application should be added here.
add_executable(${BINARY_NAME}
  "main.cc"
  "my_application.cc" "open_files.cc"
  "couch_mode.cc" "power.cc" "own_session.cc" "gamescope.cc"
  "quick_settings.cc" "overlay_quick.cc" "overlay_draw.cc" "overlay_words.cc"
  "quick_system.cc"
  "${FLUTTER_MANAGED_DIR}/generated_plugin_registrant.cc"
)

# Apply the standard set of build settings. This can be removed for applications
# that need different build settings.
apply_standard_settings(${BINARY_NAME})

# Add preprocessor definitions for the application ID.
add_definitions(-DAPPLICATION_ID="${APPLICATION_ID}")

# Add dependency libraries. Add any application-specific dependencies here.
target_link_libraries(${BINARY_NAME} PRIVATE flutter)
target_link_libraries(${BINARY_NAME} PRIVATE PkgConfig::GTK)

target_include_directories(${BINARY_NAME} PRIVATE "${CMAKE_SOURCE_DIR}")

pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11)
target_link_libraries(${BINARY_NAME} PRIVATE PkgConfig::X11)
pkg_check_modules(XI REQUIRED IMPORTED_TARGET xi)
pkg_check_modules(XEXT REQUIRED IMPORTED_TARGET xext)
pkg_check_modules(XFIXES REQUIRED IMPORTED_TARGET xfixes)
pkg_check_modules(JSONGLIB REQUIRED IMPORTED_TARGET json-glib-1.0)
target_link_libraries(${BINARY_NAME} PRIVATE PkgConfig::JSONGLIB)
pkg_check_modules(SQLITE REQUIRED IMPORTED_TARGET sqlite3)
pkg_check_modules(FONTCONFIG REQUIRED IMPORTED_TARGET fontconfig)
target_link_libraries(${BINARY_NAME} PRIVATE PkgConfig::FONTCONFIG)
# Knows the program of a window from its first moment on. Without it, programs
# in the overlay can show up on the desktop for a moment.
pkg_check_modules(XRES IMPORTED_TARGET xres)
# Counts the frames of a game; without it the overlay shows no FPS.
pkg_check_modules(XCB_PRESENT IMPORTED_TARGET xcb xcb-present)
add_executable(tintcade-game-overlay "game_overlay.cc" "overlay_ui.cc"
  "overlay_panels.cc" "overlay_profile.cc" "overlay_notes.cc"
  "overlay_widgets.cc" "overlay_draw.cc" "overlay_words.cc" "overlay_animation.cc"
  "gamescope.cc" "overlay_quick.cc" "quick_system.cc"
  "overlay_recorder.cc" "overlay_record_window.cc" "screen_recording.cc" "overlay_system.cc" "overlay_tools.cc" "overlay_programs.cc" "steam_events.cc"
  "steam_apps.cc" "steam_settings.cc" "steam_remote.cc" "steam_social.cc" "steam_web_helper.cc" "steam_windows.cc")
apply_standard_settings(tintcade-game-overlay)
target_compile_features(tintcade-game-overlay PRIVATE cxx_std_17)
# Libraries have to find the one in overlay_system.cc.
target_link_options(tintcade-game-overlay PRIVATE
  "LINKER:--export-dynamic-symbol=dlopen")
target_link_libraries(tintcade-game-overlay PRIVATE
  PkgConfig::GTK
  PkgConfig::SOUP
  PkgConfig::JSONGLIB
  PkgConfig::X11
  PkgConfig::XI
  PkgConfig::XEXT
  PkgConfig::XFIXES
  PkgConfig::SQLITE
  PkgConfig::FONTCONFIG
  ${CMAKE_DL_LIBS})
if(XCB_PRESENT_FOUND)
  target_link_libraries(tintcade-game-overlay PRIVATE PkgConfig::XCB_PRESENT)
  target_compile_definitions(tintcade-game-overlay PRIVATE HAVE_XCB_PRESENT)
endif()
if(XRES_FOUND)
  target_link_libraries(tintcade-game-overlay PRIVATE PkgConfig::XRES)
  target_compile_definitions(tintcade-game-overlay PRIVATE HAVE_XRES)
endif()
target_include_directories(tintcade-game-overlay PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(${BINARY_NAME} tintcade-game-overlay)

# Only stays for the icon, so it uses nothing but GIO.
pkg_check_modules(GIO REQUIRED IMPORTED_TARGET gio-2.0)
add_executable(tintcade-tray "tray.cc")
apply_standard_settings(tintcade-tray)
target_compile_features(tintcade-tray PRIVATE cxx_std_17)
target_link_libraries(tintcade-tray PRIVATE PkgConfig::GIO)
add_dependencies(${BINARY_NAME} tintcade-tray)

# Only runs while somebody looks at the servers of a game.
add_executable(tintcade-servers "steam_servers.cc")
apply_standard_settings(tintcade-servers)
target_compile_features(tintcade-servers PRIVATE cxx_std_17)
target_link_libraries(tintcade-servers PRIVATE ${CMAKE_DL_LIBS})
add_dependencies(${BINARY_NAME} tintcade-servers)

# Plays trailers and the videos behind profiles, while one is on screen. Without
# GStreamer the overlay shows a picture there.
pkg_check_modules(GSTREAMER IMPORTED_TARGET gstreamer-1.0 gstreamer-video-1.0)
if(GSTREAMER_FOUND)
  add_executable(tintcade-video "video.cc" "trailer.cc")
  apply_standard_settings(tintcade-video)
  target_compile_features(tintcade-video PRIVATE cxx_std_17)
  target_link_libraries(tintcade-video PRIVATE PkgConfig::GSTREAMER
    ${CMAKE_DL_LIBS})
  add_dependencies(${BINARY_NAME} tintcade-video)
endif()

# Records games. Without it gpu-screen-recorder records the screen, if there is one.
pkg_check_modules(RECORD IMPORTED_TARGET gio-unix-2.0 gstreamer-app-1.0
  gstreamer-video-1.0 gstreamer-gl-egl-1.0>=1.24 xcb xcb-composite
  xcb-dri3>=1.13 xcb-present egl glesv2 libpulse)
if(RECORD_FOUND)
  add_executable(tintcade-recorder "recorder.cc" "recorder_sound.cc")
  apply_standard_settings(tintcade-recorder)
  target_compile_features(tintcade-recorder PRIVATE cxx_std_17)
  target_link_libraries(tintcade-recorder PRIVATE PkgConfig::RECORD)
  add_dependencies(${BINARY_NAME} tintcade-recorder)
endif()

# A Wayland display for one program, so that its windows can come into the
# overlay. Without it they open in front of the overlay instead.
pkg_check_modules(NEST IMPORTED_TARGET wayland-server>=1.22 pixman-1 xkbcommon
  xkbcommon-x11 xcb xcb-dri3>=1.15 xcb-present xcb-render xcb-shape xcb-shm
  xcb-sync xcb-xfixes xcb-xkb)
pkg_check_modules(DRM libdrm)
find_program(WAYLAND_SCANNER wayland-scanner)
if(NEST_FOUND AND DRM_FOUND AND WAYLAND_SCANNER)
  enable_language(C)
  set(NEST_PROTOCOLS "")
  foreach(name xdg-shell linux-dmabuf-v1 viewporter fractional-scale-v1
      xdg-decoration-unstable-v1 primary-selection-unstable-v1
      linux-drm-syncobj-v1)
    set(from "${CMAKE_CURRENT_SOURCE_DIR}/protocols/${name}.xml")
    set(to "${CMAKE_CURRENT_BINARY_DIR}/protocols/${name}")
    add_custom_command(OUTPUT "${to}-server.h" "${to}.c"
      COMMAND "${CMAKE_COMMAND}" -E make_directory
        "${CMAKE_CURRENT_BINARY_DIR}/protocols"
      COMMAND "${WAYLAND_SCANNER}" server-header "${from}" "${to}-server.h"
      COMMAND "${WAYLAND_SCANNER}" private-code "${from}" "${to}.c"
      DEPENDS "${from}" VERBATIM)
    list(APPEND NEST_PROTOCOLS "${to}-server.h" "${to}.c")
  endforeach()
  add_executable(tintcade-nest "nest.cc" "nest_buffers.cc" "nest_shell.cc"
    "nest_seat.cc" "nest_clipboard.cc" "nest_sync.cc" ${NEST_PROTOCOLS})
  target_compile_features(tintcade-nest PRIVATE cxx_std_17)
  target_compile_options(tintcade-nest PRIVATE -Wall
    "$<$<NOT:$<CONFIG:Debug>>:-O2>")
  target_compile_definitions(tintcade-nest PRIVATE
    "$<$<NOT:$<CONFIG:Debug>>:NDEBUG>")
  target_include_directories(tintcade-nest PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/protocols" ${DRM_INCLUDE_DIRS})
  target_link_libraries(tintcade-nest PRIVATE PkgConfig::NEST)
  # Not every desktop has the libraries for the keyboard, which only fit each
  # other.
  set_target_properties(tintcade-nest PROPERTIES
    INSTALL_RPATH "$ORIGIN/../lib" BUILD_WITH_INSTALL_RPATH TRUE)
  add_dependencies(${BINARY_NAME} tintcade-nest)
endif()
