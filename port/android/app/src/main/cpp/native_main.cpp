/*
 * native_main.cpp — Android front-end for the WSC native port.
 *
 * android_main (NativeActivity glue) drives the HAL frame pump (~75.47 Hz),
 * presents the 224x144 RGB565 framebuffer via a GLES2 nearest-neighbour blit,
 * streams 48 kHz stereo s16 through AAudio, and merges the Kotlin overlay's
 * button bits into the HAL input poll. ROM: <externalFilesDir>/game.wsc.
 */
#include "wsc_hal.h"

#include <jni.h>
#include <android/log.h>
#include <android_native_app_glue.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <aaudio/AAudio.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "dbs", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "dbs", __VA_ARGS__)

static std::atomic<int> g_buttons{0};

extern "C" __attribute__((visibility("default")))
void Java_jp_digimonbs_nativeport_MainActivity_nativeSetButtons(
        JNIEnv *, jobject, jint bits) {
    g_buttons.store(bits, std::memory_order_relaxed);
}

/* ---------- audio ring ---------- */
struct AudioRing {
    std::mutex mu;
    std::vector<int16_t> buf;
    size_t rpos = 0, wpos = 0;      /* bytes */
    void init(size_t frames) { buf.assign(frames * 2 * 4, 0); }
    void push(const int16_t *stereo, size_t frames) {
        std::lock_guard<std::mutex> g(mu);
        const size_t n = frames * 4;
        for (size_t i = 0; i < n; i++) {
            buf[wpos] = stereo[i * 0];   /* placeholder; real copy below */
            wpos = (wpos + 1) % buf.size();
        }
    }
    void push_bytes(const int16_t *data, size_t bytes) {
        std::lock_guard<std::mutex> g(mu);
        for (size_t i = 0; i < bytes / 2; i++) {
            buf[wpos] = data[i];
            wpos = (wpos + 1) % buf.size();
        }
    }
    size_t pull(int16_t *out, size_t bytes) {
        std::lock_guard<std::mutex> g(mu);
        size_t avail = (wpos + buf.size() - rpos) % buf.size();
        size_t n = std::min(bytes / 2, avail);
        for (size_t i = 0; i < n; i++) {
            out[i] = buf[rpos];
            rpos = (rpos + 1) % buf.size();
        }
        return n * 2;
    }
};
static AudioRing g_audio;

static AAudioStream *g_astream = nullptr;

static aaudio_data_callback_result_t audio_cb(
        AAudioStream *, void *userData, void *audioData, int32_t numFrames) {
    (void)userData;
    auto *out = (int16_t *)audioData;
    size_t want = (size_t)numFrames * 2 * 2;
    size_t got = g_audio.pull(out, want);
    if (got < want) memset((uint8_t *)out + got, 0, want - got);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

/* ---------- GLES2 blit ---------- */
static const char *kVtx =
    "attribute vec2 a_pos;\n"
    "varying vec2 v_uv;\n"
    "void main(){ v_uv = vec2(a_pos.x*0.5+0.5, 0.5-a_pos.y*0.5);\n"
    "  gl_Position = vec4(a_pos, 0.0, 1.0); }\n";
static const char *kFrag =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "void main(){ gl_FragColor = texture2D(u_tex, v_uv); }\n";

static GLuint mk_shader(GLenum t, const char *src) {
    GLuint s = glCreateShader(t);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    return s;
}

/* ---------- HAL host callbacks ---------- */
static WscHal *g_hal = nullptr;
static std::vector<uint16_t> g_fb;         /* RGB565 224x144 */

static void present_fb(const uint16_t *fb, int w, int h, void *) {
    memcpy(g_fb.data(), fb, (size_t)w * h * 2);   /* upload happens on GL thread */
}
static void push_audio(const int16_t *stereo, size_t frames, int, void *) {
    g_audio.push_bytes(stereo, frames * 4);
}
static uint16_t poll_input(void *) {
    return (uint16_t)g_buttons.load(std::memory_order_relaxed);
}

/* ---------- main loop ---------- */
static void tick_gl(GLuint tex) {
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, WSC_SCREEN_W, WSC_SCREEN_H,
                    GL_RGB, GL_UNSIGNED_SHORT_5_6_5, g_fb.data());
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

/* EGL is only valid once NativeActivity hands us a window; recreate on each
 * INIT_WINDOW after a TERM_WINDOW. app->window is null until then, so the
 * startup path must not touch EGL at all. */
static EGLDisplay g_dpy = EGL_NO_DISPLAY;
static EGLSurface g_surf = EGL_NO_SURFACE;
static EGLContext g_ctx = EGL_NO_CONTEXT;
static GLuint g_prog = 0, g_tex = 0;
static bool g_gl_inited = false;

/* glVertexAttribPointer stores the pointer only; the array must outlive
 * gl_init_once or glDrawArrays reads freed stack (renders nothing, no GL error). */
static const GLfloat kQuad[] = { -1,-1, 1,-1, -1,1, 1,1 };

static void gl_init_once() {
    if (g_gl_inited) return;
    g_prog = glCreateProgram();
    glAttachShader(g_prog, mk_shader(GL_VERTEX_SHADER, kVtx));
    glAttachShader(g_prog, mk_shader(GL_FRAGMENT_SHADER, kFrag));
    glLinkProgram(g_prog);
    glUseProgram(g_prog);
    glGenTextures(1, &g_tex);
    glBindTexture(GL_TEXTURE_2D, g_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, WSC_SCREEN_W, WSC_SCREEN_H, 0,
                 GL_RGB, GL_UNSIGNED_SHORT_5_6_5, g_fb.data());
    GLint ap = glGetAttribLocation(g_prog, "a_pos");
    glEnableVertexAttribArray(ap);
    glVertexAttribPointer(ap, 2, GL_FLOAT, GL_FALSE, 0, kQuad);
    glUniform1i(glGetUniformLocation(g_prog, "u_tex"), 0);
    g_gl_inited = true;
}

static void egl_open(ANativeWindow *win) {
    if (g_surf != EGL_NO_SURFACE) return;
    if (g_dpy == EGL_NO_DISPLAY) {
        g_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        eglInitialize(g_dpy, nullptr, nullptr);
    }
    if (g_ctx == EGL_NO_CONTEXT) {
        const EGLint ctxAttr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
        g_ctx = eglCreateContext(g_dpy, nullptr, nullptr, ctxAttr);
    }
    const EGLint cfgAttr[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_NONE };
    EGLConfig cfg; EGLint n = 0;
    eglChooseConfig(g_dpy, cfgAttr, &cfg, 1, &n);
    g_surf = eglCreateWindowSurface(g_dpy, cfg, win, nullptr);
    eglMakeCurrent(g_dpy, g_surf, g_surf, g_ctx);
    EGLint sw = 0, sh = 0;
    eglQuerySurface(g_dpy, g_surf, EGL_WIDTH, &sw);
    eglQuerySurface(g_dpy, g_surf, EGL_HEIGHT, &sh);
    glViewport(0, 0, sw, sh);
    gl_init_once();
}

static void egl_close() {
    if (g_surf == EGL_NO_SURFACE) return;
    eglMakeCurrent(g_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(g_dpy, g_surf); g_surf = EGL_NO_SURFACE;
}   /* context survives: GL program/texture must outlive the window */

static void handle_cmd(android_app *app, int32_t cmd) {
    (void)app;
    (void)cmd;
}   /* window lifecycle is driven by app->window checks in the pump */

static int32_t handle_input(android_app *, AInputEvent *) { return 0; }  /* overlay handles */

/* Frame execution runs on a dedicated big-stack thread: wsc_exec dispatch is
 * C recursion (lifted blocks call back into wsc_exec), so stack depth scales
 * with the per-line instruction budget and the BIOS scanline-poll loops land
 * thousands of frames deep. The native_app_glue android_main thread only has
 * a 1 MB stack — SIGSEGV (SEGV_ACCERR) inside the BIOS boot — while the
 * desktop main thread gets 8 MB. 16 MB here covers it with headroom. */
static std::mutex      g_stepMx;
static std::condition_variable g_stepCv, g_doneCv;
static bool g_stepReq = false, g_stepDone = false, g_workerRun = true;

static void *frame_worker(void *) {
    for (;;) {
        std::unique_lock<std::mutex> lk(g_stepMx);
        g_stepCv.wait(lk, [] { return g_stepReq || !g_workerRun; });
        if (!g_workerRun) break;
        lk.unlock();
        wsc_hal_run_frame(g_hal);
        lk.lock();
        g_stepReq = false;
        g_stepDone = true;
        g_doneCv.notify_one();
    }
    return nullptr;
}

static pthread_t g_worker;
static bool g_workerJoined = false;

static bool frame_worker_start() {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 16u << 20);
    return pthread_create(&g_worker, &attr, frame_worker, nullptr) == 0;
}

static void frame_step() {   /* run exactly one emulated frame, blocking */
    std::unique_lock<std::mutex> lk(g_stepMx);
    g_stepReq = true;
    g_stepDone = false;
    g_stepCv.notify_one();
    g_doneCv.wait(lk, [] { return g_stepDone; });
}

static void frame_worker_stop() {
    if (g_workerJoined) return;
    { std::lock_guard<std::mutex> lk(g_stepMx); g_workerRun = false; g_stepCv.notify_one(); }
    pthread_join(g_worker, nullptr);
    g_workerJoined = true;
}

void android_main(struct android_app *app) {
    app->onAppCmd = handle_cmd;
    app->onInputEvent = handle_input;

    /* ROM: external files dir / game.wsc */
    std::string romPath(app->activity->externalDataPath ? app->activity->externalDataPath : "");
    romPath += "/game.wsc";
    std::string sramPath = romPath + ".sav";

    /* Console boot ROM: wsc_hal_create only consults WSC_BIOS / rom/boot.rom.
     * Without it the firmware never fills the OS task stubs (RAM 0x3000+)
     * and the game freezes on the logo — point WSC_BIOS at files/bios.rom
     * (same MAME boot.rom dump as the desktop build) when present. */
    {
        std::string dir(romPath, 0, romPath.rfind('/'));
        std::string biosPath = dir + "/bios.rom";
        if (FILE *t = fopen(biosPath.c_str(), "rb")) { fclose(t); setenv("WSC_BIOS", biosPath.c_str(), 0); }
    }

    g_fb.resize(WSC_FB_PIXELS);
    g_audio.init(48000 / 30);

    WscHostVt vt{};
    vt.user = nullptr;
    vt.present_fb = present_fb;
    vt.push_audio = push_audio;
    vt.poll_input = poll_input;

    if (wsc_hal_create(&g_hal, romPath.c_str(), sramPath.c_str(), &vt) != 0) {
        LOGE("wsc_hal_create failed: place ROM at %s", romPath.c_str());
        ANativeActivity_finish(app->activity);
        return;
    }
    LOGI("HAL up: rom=%s", romPath.c_str());
    if (!frame_worker_start()) {
        LOGE("frame worker start failed");
        wsc_hal_destroy(g_hal); g_hal = nullptr;
        ANativeActivity_finish(app->activity);
        return;
    }

    /* AAudio stream */
    AAudioStreamBuilder *b;
    AAudio_createStreamBuilder(&b);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(b, AAUDIO_CHANNEL_STEREO);
    AAudioStreamBuilder_setSampleRate(b, WSC_AUDIO_RATE);
    AAudioStreamBuilder_setDataCallback(b, audio_cb, nullptr);
    AAudioStreamBuilder_openStream(b, &g_astream);
    AAudioStreamBuilder_delete(b);
    AAudioStream_requestStart(g_astream);

    /* frame pump: 75.47 Hz -> 13.25 ms */
    using clock = std::chrono::steady_clock;
    auto t0 = clock::now();
    const auto period = std::chrono::nanoseconds(13250431);
    uint64_t frame = 0;

    while (!app->destroyRequested) {
        android_poll_source *src = nullptr;
        while (ALooper_pollOnce(0, nullptr, nullptr, (void **)&src) >= 0 && src) {
            if (src->process) src->process(app, src);
        }
        if (app->window) egl_open(app->window);
        else egl_close();
        if (!g_surf) {   /* no surface yet: idle at ~60 Hz until INIT_WINDOW */
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        frame_step();
        tick_gl(g_tex);
        eglSwapBuffers(g_dpy, g_surf);

        ++frame;
        auto target = t0 + period * (int64_t)frame;
        std::this_thread::sleep_until(target);
        auto now = clock::now();
        if (now > target + period) { t0 = now - period * (int64_t)frame; }
    }

    AAudioStream_requestStop(g_astream);
    AAudioStream_close(g_astream);
    frame_worker_stop();
    wsc_hal_destroy(g_hal); g_hal = nullptr;
    egl_close();
}
