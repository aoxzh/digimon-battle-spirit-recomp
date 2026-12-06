/*
 * wsc_hal.h — platform-facing HAL API for the WSC native port.
 * Platforms (desktop SDL, Android NDK) link libwsc_hal and only use this
 * header plus wsc_hw.h constants.
 */
#pragma once
#include "wsc_hw.h"
#include "wsc_modules.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct WscHal WscHal;

typedef struct WscHostVt {
    void    *user;
    /* RGB565, WSC_SCREEN_W x WSC_SCREEN_H, one frame per call (~75.47Hz). */
    void    (*present_fb)(const uint16_t *fb, int w, int h, void *user);
    /* interleaved L,R s16 frames at `rate` Hz (WSC_AUDIO_RATE). */
    void    (*push_audio)(const int16_t *stereo, size_t frames, int rate, void *user);
    /* WSC_BTN_* bits, set = pressed. Called once per frame. */
    uint16_t (*poll_input)(void *user);
} WscHostVt;

/* Loads rom into memory, loads sram file if present (may be NULL),
 * wires host callbacks (all optional: NULL = sink). */
int  wsc_hal_create(WscHal **out, const char *rom_path, const char *sram_path,
                    const WscHostVt *host);
void wsc_hal_destroy(WscHal *h);

/* Run exactly one LCD frame (default 40704 cycles): executes ported game
 * code scheduled for this frame, renders, mixes audio, presents. */
void wsc_hal_run_frame(WscHal *h);

/* Flush save RAM back to the sram_path given at create (call on pause/exit). */
int  wsc_hal_save_sram(WscHal *h);

/* accessors */
WscMem         *wsc_hal_mem(WscHal *h);
WscVideo       *wsc_hal_video(WscHal *h);
WscApu         *wsc_hal_apu(WscHal *h);
WscSys         *wsc_hal_sys(WscHal *h);
const uint16_t *wsc_hal_fb(WscHal *h);
uint32_t        wsc_hal_frame_count(WscHal *h);

#ifdef __cplusplus
}
#endif
