/*
 * backend_null.cpp — stdlib-only output backend (PPM writer, audio sink).
 *
 * No SDL, no external dependencies: usable for headless regression runs
 * (--frames N --ppm PREFIX) and as the automatic fallback when SDL2 is
 * unavailable.
 */
#include "backend_null.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

/* Row scratch buffer bound; the WSC LCD is 224 px wide by contract. */
constexpr int kMaxRowPixels = 1024;

class NullBackend : public WscBackend {
public:
    explicit NullBackend(const char *ppm_prefix)
        : prefix_(ppm_prefix ? strdup(ppm_prefix) : nullptr) {}

    ~NullBackend() override { free(prefix_); }

    bool ok() const override { return true; }

    void present_fb(const uint16_t *fb, int w, int h) override {
        if (prefix_ && w > 0 && h > 0 && w <= kMaxRowPixels) write_ppm(fb, w, h);
        frame_++;
    }

    void push_audio(const int16_t * /*stereo*/, size_t /*frames*/,
                    int /*rate*/) override {
        /* audio sink: dropped */
    }

    uint16_t poll_input() override { return 0; }

    bool should_quit() const override { return false; }

    const char *name() const override { return prefix_ ? "null+ppm" : "null"; }

private:
    /* P6 binary pixmap, RGB565 expanded to RGB888 with bit replication
     * (5-bit 0x1F -> 0xFF, 6-bit 0x3F -> 0xFF). */
    void write_ppm(const uint16_t *fb, int w, int h) {
        char path[1024];
        if (snprintf(path, sizeof path, "%s_%06llu.ppm", prefix_,
                     (unsigned long long)frame_) >= (int)sizeof path) {
            fprintf(stderr, "wsc_desktop: ppm path too long, stopping dumps\n");
            free(prefix_);
            prefix_ = nullptr;
            return;
        }
        FILE *f = fopen(path, "wb");
        if (!f) {
            fprintf(stderr, "wsc_desktop: cannot open %s, stopping dumps\n", path);
            free(prefix_);
            prefix_ = nullptr;
            return;
        }
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        unsigned char rgb[kMaxRowPixels * 3];
        for (int y = 0; y < h; y++) {
            const uint16_t *src = fb + (size_t)y * w;
            for (int x = 0; x < w; x++) {
                unsigned r = (src[x] >> 11) & 0x1F;
                unsigned g = (src[x] >> 5)  & 0x3F;
                unsigned b =  src[x]        & 0x1F;
                rgb[x * 3 + 0] = (unsigned char)((r << 3) | (r >> 2));
                rgb[x * 3 + 1] = (unsigned char)((g << 2) | (g >> 4));
                rgb[x * 3 + 2] = (unsigned char)((b << 3) | (b >> 2));
            }
            fwrite(rgb, 3, (size_t)w, f);
        }
        fclose(f);
    }

    char    *prefix_ = nullptr;
    uint64_t frame_  = 0;
};

} // namespace

WscBackend *wsc_backend_null_create(const char *ppm_prefix) {
    return new NullBackend(ppm_prefix);
}
