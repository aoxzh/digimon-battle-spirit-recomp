cmake_minimum_required(VERSION 3.20)
project(wsc_port LANGUAGES C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# HAL + recomp runtime. Lifted game blocks live in src/game/generated/ and are
# produced on the player's machine from their own ROM+BIOS (never shipped).
file(GLOB WSC_HAL_SRC CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/src/hal/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/recomp/*.cpp)
file(GLOB WSC_GEN_SRC CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/src/game/generated/gen_blocks.c
     ${CMAKE_CURRENT_SOURCE_DIR}/src/game/generated/gen_registry.c)
if(WSC_GEN_SRC)
  list(APPEND WSC_HAL_SRC ${WSC_GEN_SRC})
  message(STATUS "wsc_port: using lifted blocks in src/game/generated/")
else()
  list(APPEND WSC_HAL_SRC
       ${CMAKE_CURRENT_SOURCE_DIR}/src/game/generated/gen_registry_stub.c)
  message(STATUS "wsc_port: no lifted blocks yet — linking stub registry (run lift.py)")
endif()

add_library(wsc_hal STATIC ${WSC_HAL_SRC})
target_include_directories(wsc_hal PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/src/hal
  ${CMAKE_CURRENT_SOURCE_DIR}/src/recomp)
target_compile_options(wsc_hal PRIVATE -Wall -Wextra)

add_executable(wsc_selftest src/selftest.cpp)
target_link_libraries(wsc_selftest PRIVATE wsc_hal)
target_compile_options(wsc_selftest PRIVATE -Wall -Wextra)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/platforms/desktop/CMakeLists.txt)
  add_subdirectory(platforms/desktop)
endif()
