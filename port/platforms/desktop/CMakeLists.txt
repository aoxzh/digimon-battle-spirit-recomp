cmake_minimum_required(VERSION 3.20)

# ---------------------------------------------------------------------------
# wsc_desktop — desktop platform layer for the WSC native port.
#
# Two modes:
#   1. add_subdirectory()'d from port/CMakeLists.txt (default):
#      reuses the parent's already-built `wsc_hal` core target and only
#      adds this directory's own sources.
#   2. configured standalone (cmake -S platforms/desktop -B ...):
#      CMAKE_SOURCE_DIR == CMAKE_CURRENT_SOURCE_DIR, so we glob the HAL
#      core from ../../src/hal/*.cpp and build everything ourselves.
#
# SDL2 is optional: when found (find_package, with an sdl2-config
# fallback) WSC_DESKTOP_SDL2 is defined and backend_sdl.cpp is active;
# otherwise the build silently degrades to the null backend (PPM +
# audio sink) and a status message is printed.
# ---------------------------------------------------------------------------

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(WSC_DESKTOP_STANDALONE ON)
  project(wsc_desktop LANGUAGES C CXX)
  set(CMAKE_C_STANDARD 11)
  set(CMAKE_CXX_STANDARD 17)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
  endif()
else()
  set(WSC_DESKTOP_STANDALONE OFF)
endif()

# --- HAL core ---------------------------------------------------------------
if(WSC_DESKTOP_STANDALONE)
  file(GLOB WSC_DESKTOP_HAL_SRC CONFIGURE_DEPENDS
       ${CMAKE_CURRENT_SOURCE_DIR}/../../src/hal/*.cpp)
  add_library(wsc_hal STATIC ${WSC_DESKTOP_HAL_SRC})
  target_include_directories(wsc_hal PUBLIC
       ${CMAKE_CURRENT_SOURCE_DIR}/../../src/hal)
  target_compile_options(wsc_hal PRIVATE -Wall -Wextra)
endif()

# --- optional stub HAL (standalone smoke-test only) --------------------------
# The PPU/APU/SYS/IO/bus modules land from parallel agents; until they do,
# WSC_DESKTOP_STUB_HAL=ON links minimal stubs (hal_stubs.cpp) so the desktop
# layer itself stays verifiable. Never active in add_subdirectory mode and
# never part of the shared wsc_hal target.
option(WSC_DESKTOP_STUB_HAL
       "Link stub HAL modules for a standalone smoke test (no real PPU/APU/SYS)" OFF)

set(WSC_DESKTOP_SRC
    main.cpp
    backend_null.cpp
    backend_sdl.cpp
)
if(WSC_DESKTOP_STUB_HAL)
  if(WSC_DESKTOP_STANDALONE)
    list(APPEND WSC_DESKTOP_SRC hal_stubs.cpp)
    message(STATUS "desktop: WSC_DESKTOP_STUB_HAL=ON (platform smoke test, no real modules)")
  else()
    message(WARNING "desktop: WSC_DESKTOP_STUB_HAL ignored outside standalone mode")
  endif()
endif()

add_executable(wsc_desktop ${WSC_DESKTOP_SRC})
target_compile_features(wsc_desktop PRIVATE cxx_std_17)
target_compile_options(wsc_desktop PRIVATE -Wall -Wextra)
target_link_libraries(wsc_desktop PRIVATE wsc_hal)

# --- SDL2 (optional) ---------------------------------------------------------
set(WSC_DESKTOP_HAVE_SDL2 OFF)
find_package(SDL2 QUIET)
if(SDL2_FOUND OR TARGET SDL2::SDL2)
  set(WSC_DESKTOP_HAVE_SDL2 ON)
else()
  # Homebrew/macOS fallback: locate via sdl2-config when find_package missed it.
  find_program(WSC_SDL2_CONFIG sdl2-config)
  if(WSC_SDL2_CONFIG)
    execute_process(COMMAND ${WSC_SDL2_CONFIG} --cflags
                     OUTPUT_VARIABLE _sdl2_cflags OUTPUT_STRIP_TRAILING_SPACE)
    execute_process(COMMAND ${WSC_SDL2_CONFIG} --libs
                     OUTPUT_VARIABLE _sdl2_libs  OUTPUT_STRIP_TRAILING_SPACE)
    separate_arguments(_sdl2_cflags NATIVE_COMMAND "${_sdl2_cflags}")
    separate_arguments(_sdl2_libs  NATIVE_COMMAND "${_sdl2_libs}")
    set(_sdl2_inc "")
    foreach(_f IN LISTS _sdl2_cflags)
      if(_f MATCHES "^-I")
        list(APPEND _sdl2_inc ${_f})
      endif()
    endforeach()
    if(_sdl2_inc)
      target_include_directories(wsc_desktop PRIVATE ${_sdl2_inc})
    endif()
    target_link_options(wsc_desktop PRIVATE ${_sdl2_libs})
    set(WSC_DESKTOP_HAVE_SDL2 ON)
    message(STATUS "desktop: SDL2 located via sdl2-config")
  endif()
endif()

if(WSC_DESKTOP_HAVE_SDL2)
  if(TARGET SDL2::SDL2)
    target_link_libraries(wsc_desktop PRIVATE SDL2::SDL2)
    if(TARGET SDL2::SDL2main AND (APPLE OR WIN32))
      target_link_libraries(wsc_desktop PRIVATE SDL2::SDL2main)
    endif()
  else()
    target_include_directories(wsc_desktop PRIVATE ${SDL2_INCLUDE_DIRS})
    target_link_libraries(wsc_desktop PRIVATE ${SDL2_LIBRARIES})
  endif()
  target_compile_definitions(wsc_desktop PRIVATE WSC_DESKTOP_SDL2=1)
  message(STATUS "desktop: SDL2 found -> window/audio backend enabled")
else()
  message(STATUS "desktop: SDL2 not found -> null backend only (PPM dumps, no audio)")
endif()
