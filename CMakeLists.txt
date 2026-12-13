cmake_minimum_required(VERSION 3.20)
project(mira LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(DEPS REQUIRED IMPORTED_TARGET
  wayland-client wayland-egl egl glesv2 zlib)

find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

set(PROTO_OUT ${CMAKE_BINARY_DIR}/protocols)
file(MAKE_DIRECTORY ${PROTO_OUT})
set(PROTO_SRCS)
foreach(name xdg-shell wlr-layer-shell-unstable-v1)
  set(xml ${CMAKE_SOURCE_DIR}/protocols/${name}.xml)
  add_custom_command(
    OUTPUT ${PROTO_OUT}/${name}-protocol.h ${PROTO_OUT}/${name}-protocol.c
    COMMAND ${WAYLAND_SCANNER} client-header ${xml} ${PROTO_OUT}/${name}-protocol.h
    COMMAND ${WAYLAND_SCANNER} private-code ${xml} ${PROTO_OUT}/${name}-protocol.c
    DEPENDS ${xml})
  list(APPEND PROTO_SRCS ${PROTO_OUT}/${name}-protocol.c ${PROTO_OUT}/${name}-protocol.h)
endforeach()

add_executable(mira
  src/main.c src/wl.c src/gfx.c src/gen.c src/fwm.c src/config.c src/png.c src/wall.c
  ${PROTO_SRCS})
target_include_directories(mira PRIVATE ${PROTO_OUT} src)
target_link_libraries(mira PRIVATE PkgConfig::DEPS m)
target_compile_options(mira PRIVATE -Wall -Wextra -Wno-unused-parameter)

install(TARGETS mira RUNTIME DESTINATION bin)
