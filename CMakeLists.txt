cmake_minimum_required(VERSION 3.14)
project(y-swayfastcompmgr-simple LANGUAGES C CXX)

find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_SERVER REQUIRED wayland-server)
pkg_check_modules(SDL2 REQUIRED sdl2)
pkg_check_modules(XKBCOMMON REQUIRED xkbcommon)

set(MICROUI_DIR "/home/nick/compositor/Mess/y-sway/ysw/microui")
set(XDG_XML "/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml")
set(LAYER_XML "/home/nick/mew/wlr-layer-shell-unstable-v1.xml")
set(DECO_XML "/usr/share/wayland-protocols/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml")

add_custom_command(
    OUTPUT ${CMAKE_BINARY_DIR}/xdg-shell-protocol.h ${CMAKE_BINARY_DIR}/xdg-shell-protocol.c
           ${CMAKE_BINARY_DIR}/wlr-layer-shell-protocol.h ${CMAKE_BINARY_DIR}/wlr-layer-shell-protocol.c
           ${CMAKE_BINARY_DIR}/xdg-decoration-protocol.h ${CMAKE_BINARY_DIR}/xdg-decoration-protocol.c
    COMMAND wayland-scanner server-header ${XDG_XML} ${CMAKE_BINARY_DIR}/xdg-shell-protocol.h
    COMMAND wayland-scanner private-code  ${XDG_XML} ${CMAKE_BINARY_DIR}/xdg-shell-protocol.c
    COMMAND wayland-scanner server-header ${LAYER_XML} ${CMAKE_BINARY_DIR}/wlr-layer-shell-protocol.h
    COMMAND wayland-scanner private-code  ${LAYER_XML} ${CMAKE_BINARY_DIR}/wlr-layer-shell-protocol.c
    COMMAND wayland-scanner server-header ${DECO_XML} ${CMAKE_BINARY_DIR}/xdg-decoration-protocol.h
    COMMAND wayland-scanner private-code  ${DECO_XML} ${CMAKE_BINARY_DIR}/xdg-decoration-protocol.c
    DEPENDS ${XDG_XML} ${LAYER_XML} ${DECO_XML}
)

file(WRITE ${CMAKE_BINARY_DIR}/atlas_data.c "#include \"microui.h\"\n#define static\n#include \"atlas.inl\"\n#undef static\n")
add_executable(y-swayfastcompmgr-simple
    y-swayfastcompmgr-simple.cpp
    ${MICROUI_DIR}/src/microui.c
    ${CMAKE_BINARY_DIR}/xdg-shell-protocol.c
    ${CMAKE_BINARY_DIR}/wlr-layer-shell-protocol.c
    ${CMAKE_BINARY_DIR}/xdg-decoration-protocol.c
    ${CMAKE_BINARY_DIR}/atlas_data.c
)

target_include_directories(y-swayfastcompmgr-simple PRIVATE
    ${CMAKE_BINARY_DIR}
    "${MICROUI_DIR}/src"
    "${MICROUI_DIR}/demo"
    ${WAYLAND_SERVER_INCLUDE_DIRS}
    ${SDL2_INCLUDE_DIRS}
    ${XKBCOMMON_INCLUDE_DIRS}
)
target_compile_options(y-swayfastcompmgr-simple PRIVATE -std=gnu++17 -O2 -w)
target_link_libraries(y-swayfastcompmgr-simple PRIVATE
    ${WAYLAND_SERVER_LIBRARIES}
    ${SDL2_LIBRARIES}
    ${XKBCOMMON_LIBRARIES}
    m
)
