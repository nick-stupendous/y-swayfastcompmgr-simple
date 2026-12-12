cmake_minimum_required(VERSION 3.16)
project(y-swayfastcompmgr-simple LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND REQUIRED wayland-server)
pkg_check_modules(SDL2 REQUIRED sdl2)
pkg_check_modules(CAIRO REQUIRED cairo)

add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/xdg-shell-protocol.h ${CMAKE_BINARY_DIR}/xdg-shell-protocol.c
  COMMAND wayland-scanner server-header /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml ${CMAKE_BINARY_DIR}/xdg-shell-protocol.h
  COMMAND wayland-scanner private-code  /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml ${CMAKE_BINARY_DIR}/xdg-shell-protocol.c
)
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/xdg-decoration-protocol.h ${CMAKE_BINARY_DIR}/xdg-decoration-protocol.c
  COMMAND wayland-scanner server-header /usr/share/wayland-protocols/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml ${CMAKE_BINARY_DIR}/xdg-decoration-protocol.h
  COMMAND wayland-scanner private-code  /usr/share/wayland-protocols/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml ${CMAKE_BINARY_DIR}/xdg-decoration-protocol.c
)
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/wlr-layer-shell-protocol.h ${CMAKE_BINARY_DIR}/wlr-layer-shell-protocol.c
  COMMAND wayland-scanner server-header /home/nick/rwaybar/protocols/wlr-layer-shell-unstable-v1.xml ${CMAKE_BINARY_DIR}/wlr-layer-shell-protocol.h
  COMMAND wayland-scanner private-code  /home/nick/rwaybar/protocols/wlr-layer-shell-unstable-v1.xml ${CMAKE_BINARY_DIR}/wlr-layer-shell-protocol.c
)
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/wlr-foreign-toplevel-management-unstable-v1-protocol.h ${CMAKE_BINARY_DIR}/wlr-foreign-toplevel-management-unstable-v1-protocol.c
  COMMAND wayland-scanner server-header /home/nick/rwaybar/protocols/wlr-foreign-toplevel-management-unstable-v1.xml ${CMAKE_BINARY_DIR}/wlr-foreign-toplevel-management-unstable-v1-protocol.h
  COMMAND wayland-scanner private-code  /home/nick/rwaybar/protocols/wlr-foreign-toplevel-management-unstable-v1.xml ${CMAKE_BINARY_DIR}/wlr-foreign-toplevel-management-unstable-v1-protocol.c
)

file(WRITE ${CMAKE_BINARY_DIR}/mu_atlas.c "#include \"microui.h\"\n#define static\n#include \"atlas.inl\"\n#undef static\n")
add_executable(y-swayfastcompmgr-simple
  ${CMAKE_BINARY_DIR}/mu_atlas.c
  y-swayfastcompmgr-simple.cpp
  /home/nick/microui/src/microui.c
  ${CMAKE_BINARY_DIR}/xdg-shell-protocol.c
  ${CMAKE_BINARY_DIR}/xdg-decoration-protocol.c
  ${CMAKE_BINARY_DIR}/wlr-layer-shell-protocol.c
  ${CMAKE_BINARY_DIR}/wlr-foreign-toplevel-management-unstable-v1-protocol.c
)

target_include_directories(y-swayfastcompmgr-simple PRIVATE
  ${CMAKE_BINARY_DIR}
  ${WAYLAND_INCLUDE_DIRS}
  ${SDL2_INCLUDE_DIRS}
  ${CAIRO_INCLUDE_DIRS}
  /home/nick/microui/src
  /home/nick/microui/demo
)

target_link_libraries(y-swayfastcompmgr-simple PRIVATE
  ${WAYLAND_LIBRARIES}
  ${SDL2_LIBRARIES}
  ${CAIRO_LIBRARIES}
  xkbcommon
  m
)
