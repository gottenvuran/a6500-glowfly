// JNI glue for the camera: one game step per displayed frame, written straight into the screen surface,
// plus the audio pull.
#include <jni.h>
#include <android/bitmap.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include "game.h"

#define TAG "Glowfly"

static uint32_t fb[SCR_W * SCR_H];

static int64_t now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
}

JNIEXPORT void JNICALL
Java_dev_glowfly_GlowflyActivity_nativeInit(JNIEnv *env, jclass cls, jstring jdir)
{
    const char *dir = (*env)->GetStringUTFChars(env, jdir, NULL);
    game_init(dir);
    (*env)->ReleaseStringUTFChars(env, jdir, dir);
    snd_init();
    __android_log_print(ANDROID_LOG_INFO, TAG, "game ready");
}

JNIEXPORT void JNICALL
Java_dev_glowfly_GlowflyActivity_nativeKey(JNIEnv *env, jclass cls, jint key)
{
    game_key(key);
}

JNIEXPORT void JNICALL
Java_dev_glowfly_GlowflyActivity_nativeTouch(JNIEnv *env, jclass cls, jint x, jint y)
{
    game_touch(x, y);
}

static inline uint32_t to565(uint32_t p)
{
    return ((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x001F);
}

static inline int clampx(int x) { return x < 0 ? 0 : x >= SCR_W ? SCR_W - 1 : x; }
static inline int clampy(int y) { return y < 0 ? 0 : y >= SCR_H ? SCR_H - 1 : y; }

// The screen surface, written directly: Canvas scaling costs ~29 ms a frame on the camera.
// The mutex makes surfaceDestroyed wait until a frame being drawn is finished.
static pthread_mutex_t win_lock = PTHREAD_MUTEX_INITIALIZER;
static ANativeWindow *win;

JNIEXPORT void JNICALL
Java_dev_glowfly_GlowflyActivity_nativeSetSurface(JNIEnv *env, jclass cls, jobject surface)
{
    pthread_mutex_lock(&win_lock);
    if (win) { ANativeWindow_release(win); win = NULL; }
    if (surface) win = ANativeWindow_fromSurface(env, surface);
    pthread_mutex_unlock(&win_lock);
    __android_log_print(ANDROID_LOG_INFO, TAG, "native window %p", (void *)win);
}

static int window_usable(const ANativeWindow_Buffer *b)
{
    static int warned;
    int ox = (b->width - 2 * SCR_W) / 2, oy = (b->height - 2 * SCR_H) / 2;
    if (b->format == WINDOW_FORMAT_RGB_565 && ox >= 0 && oy >= 0 && !(ox & 1) && !(b->stride & 1)) return 1;
    if (!warned) {
        warned = 1;
        __android_log_print(ANDROID_LOG_WARN, TAG, "window %dx%d stride=%d format=%d: using bitmap path",
                            b->width, b->height, b->stride, b->format);
    }
    return 0;
}

// fb -> the window buffer, each pixel doubled both ways. The window buffer is uncached memory: reading it
// back is very slow (copying the first doubled row into the second that way cost ~18 ms a frame), so each
// line is built in a cached buffer and only ever written to the window, twice.
static void copy_2x(const ANativeWindow_Buffer *b, int sx, int sy)
{
    static uint32_t line[SCR_W];
    int ox = (b->width - 2 * SCR_W) / 2, oy = (b->height - 2 * SCR_H) / 2;
    uint16_t *base = (uint16_t *)b->bits + oy * b->stride + ox;
    for (int y = 0; y < SCR_H; y++) {
        const uint32_t *src = fb + clampy(y + sy) * SCR_W;
        if (sx == 0) {
            for (int x = 0; x < SCR_W; x++) { uint32_t p = to565(src[x]); line[x] = p | p << 16; }
        } else {
            for (int x = 0; x < SCR_W; x++) { uint32_t p = to565(src[clampx(x + sx)]); line[x] = p | p << 16; }
        }
        uint16_t *r0 = base + 2 * y * b->stride;
        memcpy(r0, line, sizeof line);
        memcpy(r0 + b->stride, line, sizeof line);
    }
}

// fb -> the 320x240 RGB565 bitmap that Java scales onto the screen (fallback path).
static int copy_bitmap(JNIEnv *env, jobject bitmap, int sx, int sy)
{
    AndroidBitmapInfo info;
    void *px;
    if (AndroidBitmap_getInfo(env, bitmap, &info) != 0 || info.format != ANDROID_BITMAP_FORMAT_RGB_565 ||
        info.width < SCR_W || info.height < SCR_H) return 0;
    if (AndroidBitmap_lockPixels(env, bitmap, &px) != 0) return 0;
    for (int y = 0; y < SCR_H; y++) {
        const uint32_t *src = fb + clampy(y + sy) * SCR_W;
        uint32_t *o = (uint32_t *)((char *)px + y * info.stride);   // two pixels per store
        for (int x = 0; x < SCR_W; x += 2)
            o[x >> 1] = to565(src[clampx(x + sx)]) | to565(src[clampx(x + 1 + sx)]) << 16;
    }
    AndroidBitmap_unlockPixels(env, bitmap);
    return 1;
}

// One displayed frame. The window buffer is taken FIRST: ANativeWindow_lock blocks until the display can
// take a new frame (most of the 33 ms). Reading input, stepping and drawing only after that means a press
// shows up in the very next frame instead of waiting out a whole extra display wait.
// Logic is locked to the display (~30 Hz): one step per frame; after a stall over ~1.6 frames, two.
// Returns bit 0: the frame went to the screen (else Java must draw `bitmap`); bit 1: quit was chosen.
JNIEXPORT jint JNICALL
Java_dev_glowfly_GlowflyActivity_nativeTick(JNIEnv *env, jclass cls, jobject bitmap, jlong unused)
{
    static int64_t last_ns, wait_ns, copy_ns, work_ns;
    static int frames;

    pthread_mutex_lock(&win_lock);
    ANativeWindow_Buffer b;
    int64_t t0 = now_ns();
    int locked = win && ANativeWindow_lock(win, &b, NULL) == 0;
    int64_t t1 = now_ns();

    int steps = (last_ns && t1 - last_ns > 55000000LL) ? 2 : 1;
    last_ns = t1;
    while (steps--) game_update();
    game_render(fb);
    int sx, sy;
    game_shake(&sx, &sy);
    int64_t t2 = now_ns();

    int shown = 0;
    if (locked) {
        if (window_usable(&b)) { copy_2x(&b, sx, sy); shown = 1; }
        ANativeWindow_unlockAndPost(win);
    }
    pthread_mutex_unlock(&win_lock);
    if (!shown) copy_bitmap(env, bitmap, sx, sy);
    int64_t t3 = now_ns();

    wait_ns += t1 - t0; work_ns += t2 - t1; copy_ns += t3 - t2;
    if (++frames % 300 == 0) {
        char buf[256];
        game_profile(buf, sizeof buf);
        __android_log_print(ANDROID_LOG_INFO, TAG, "ms/frame: %s| work=%.2f %s=%.2f wait=%.2f", buf,
                            work_ns / 300 / 1e6, shown ? "copy" : "bitmap", copy_ns / 300 / 1e6,
                            wait_ns / 300 / 1e6);
        wait_ns = copy_ns = work_ns = 0;
    }
    return shown | (game_quit_requested() ? 2 : 0);
}

// Called from the SonyAudio thread: fills `out` (16-bit LE stereo, 48 kHz). Returns frames.
JNIEXPORT jint JNICALL
Java_dev_glowfly_SonyAudio_nativeMixAudio(JNIEnv *env, jclass cls, jbyteArray out)
{
    static int16_t buf[4096 * 2];
    int frames = (*env)->GetArrayLength(env, out) / 4;
    if (frames > 4096) frames = 4096;
    snd_mix(buf, frames);
    (*env)->SetByteArrayRegion(env, out, 0, frames * 4, (const jbyte *)buf);
    return frames;
}
