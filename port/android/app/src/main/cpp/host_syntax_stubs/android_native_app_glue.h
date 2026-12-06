#pragma once
#include <stdint.h>
struct AInputEvent;
struct ANativeActivity { const char* externalDataPath; };
struct android_app {
    int destroyRequested; void* userData;
    struct ANativeWindow* window;
    void (*onAppCmd)(struct android_app*, int32_t);
    int32_t (*onInputEvent)(struct android_app*, AInputEvent*);
    struct ANativeActivity* activity;
};
struct android_poll_source { void (*process)(struct android_app*, struct android_poll_source*); };
struct ALooper;
int ALooper_pollAll(int, int*, void*, void**);
#define APP_CMD_INIT_WINDOW 1
#define APP_CMD_TERM_WINDOW 2
#define APP_CMD_GAINED_FOCUS 3
#define APP_CMD_LOST_FOCUS 4
void ANativeActivity_finish(ANativeActivity*);
