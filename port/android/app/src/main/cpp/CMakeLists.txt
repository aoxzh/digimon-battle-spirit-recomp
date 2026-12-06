cmake_minimum_required(VERSION 3.22.1)
project(game LANGUAGES C CXX)

set(WSC_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../)  # cpp -> main -> src -> app -> android -> port

# HAL + recomp runtime + lift-generated blocks = one libgame.so
file(GLOB WSC_CORE_SRC CONFIGURE_DEPENDS
     ${WSC_ROOT}/src/hal/*.cpp
     ${WSC_ROOT}/src/recomp/*.cpp
     ${WSC_ROOT}/src/game/generated/*.c)

find_library(android-lib android)
add_library(native_app_glue STATIC ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c)

add_library(game SHARED
    native_main.cpp
    ${WSC_CORE_SRC})

target_include_directories(game PUBLIC ${WSC_ROOT}/src/hal ${ANDROID_NDK}/sources/android/native_app_glue)

find_library(log-lib log)
find_library(android-lib android)
# NativeActivity dlsym()s ANativeActivity_onCreate; nothing inside the lib
# references it, so --gc-sections strips the glue entry and startup dies with
# UnsatisfiedLinkError. -u forces the linker to pull it from the glue archive.
target_link_options(game PRIVATE "-u" "ANativeActivity_onCreate")
target_link_libraries(game
    native_app_glue
    EGL
    GLESv2
    ${log-lib}
    ${android-lib}
    aaudio)
