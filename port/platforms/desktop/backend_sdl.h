/*
 * backend_sdl.h — SDL2 output backend for wsc_desktop.
 *
 * Compiled only when CMake found SDL2 and defined WSC_DESKTOP_SDL2;
 * otherwise this header declares nothing and main.cpp falls back to the
 * null backend. Keeps the platform layer buildable on hosts without SDL.
 */
#pragma once
#include "backend_null.h"

#ifdef WSC_DESKTOP_SDL2

/* scale: integer window multiplier (window = 224*scale x 144*scale).
 * enable_audio: open a 48kHz s16 stereo queue device; when false no audio
 * subsystem is touched at all (--no-audio).
 * Returns NULL after printing a diagnostic when SDL init fails. */
WscBackend *wsc_backend_sdl_create(int scale, bool enable_audio);

#endif /* WSC_DESKTOP_SDL2 */
