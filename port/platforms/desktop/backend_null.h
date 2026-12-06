/*
 * backend_null.h — dependency-free output backend for wsc_desktop.
 *
 * Also defines the common WscBackend interface every desktop backend
 * implements (backend_sdl.h includes this file for the same interface).
 *
 * The null backend:
 *   - present_fb: writes `<prefix>_<frame:06u>.ppm` (P6, RGB565 -> RGB888)
 *     when a prefix was given at create time, otherwise drops the frame.
 *   - push_audio: drops samples (or is never wired when --no-audio).
 *   - poll_input: no input source, always reports nothing pressed.
 */
#pragma once
#include <stdint.h>
#include <stddef.h>

struct WscBackend {
    virtual ~WscBackend() {}

    /* False when the backend failed to initialize and the caller should
     * fall back to another backend (null never fails). */
    virtual bool        ok() const = 0;

    /* RGB565 framebuffer, w x h (WSC_SCREEN_W x WSC_SCREEN_H). */
    virtual void        present_fb(const uint16_t *fb, int w, int h) = 0;

    /* Interleaved L,R s16 frames at `rate` Hz (WSC_AUDIO_RATE). */
    virtual void        push_audio(const int16_t *stereo, size_t frames, int rate) = 0;

    /* Called once per frame; returns WSC_BTN_* bits, set = pressed. */
    virtual uint16_t    poll_input() = 0;

    /* True when the user asked to exit (window close, Escape, ...). */
    virtual bool        should_quit() const = 0;

    virtual const char *name() const = 0;
};

/* ppm_prefix may be NULL (frames are dropped). Ownership: caller deletes. */
WscBackend *wsc_backend_null_create(const char *ppm_prefix);
