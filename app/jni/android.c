// JNI glue for the camera: one game step per displayed frame, conversion into the RGB565 bitmap, audio pull.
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
static int64_t last_ns;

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
Java_dev_glowfly_GlowflyActivity_nativeFlap(JNIEnv *env, jclass cls)
{
    game_flap();
}

static inline uint16_t to565(uint32_t p)
{
    return (uint16_t)(((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x001F));
}

static inline int clampx(int x) { return x < 0 ? 0 : x >= SCR_W ? SCR_W - 1 : x; }

// The screen surface, written directly (Canvas scaling costs ~29 ms a frame on the camera).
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

// fb -> the window, each pixel doubled both ways (one 32-bit store per pixel pair, then a row copy).
// Returns 1 if the frame was shown, 0 if the caller must use the bitmap path.
static int present_window(int sx, int sy)
{
    static int warned;
    int shown = 0;
    pthread_mutex_lock(&win_lock);
    ANativeWindow_Buffer b;
    if (win && ANativeWindow_lock(win, &b, NULL) == 0) {
        int ox = (b.width - 2 * SCR_W) / 2, oy = (b.height - 2 * SCR_H) / 2;
        if (b.format == WINDOW_FORMAT_RGB_565 && ox >= 0 && oy >= 0 && !(ox & 1) && !(b.stride & 1)) {
            uint16_t *base = (uint16_t *)b.bits + oy * b.stride + ox;
            for (int y = 0; y < SCR_H; y++) {
                int yy = y + sy;
                yy = yy < 0 ? 0 : yy >= SCR_H ? SCR_H - 1 : yy;
                const uint32_t *src = fb + yy * SCR_W;
                uint16_t *r0 = base + 2 * y * b.stride;
                uint32_t *o = (uint32_t *)r0;
                if (sx == 0) {
                    for (int x = 0; x < SCR_W; x++) { uint32_t p = to565(src[x]); o[x] = p | p << 16; }
                } else {
                    for (int x = 0; x < SCR_W; x++) { uint32_t p = to565(src[clampx(x + sx)]); o[x] = p | p << 16; }
                }
                memcpy(r0 + b.stride, r0, 2 * SCR_W * 2);
            }
            shown = 1;
        } else if (!warned) {
            warned = 1;
            __android_log_print(ANDROID_LOG_WARN, TAG, "window %dx%d stride=%d format=%d: using bitmap path",
                                b.width, b.height, b.stride, b.format);
        }
        ANativeWindow_unlockAndPost(win);
    }
    pthread_mutex_unlock(&win_lock);
    return shown;
}

// Logic is locked to the display (about 30 Hz): one step per frame keeps motion perfectly even;
// after a hiccup longer than ~1.6 frames a second step catches up.
JNIEXPORT jint JNICALL
Java_dev_glowfly_GlowflyActivity_nativeTick(JNIEnv *env, jclass cls, jobject bitmap, jlong now)
{
    int steps = 1;
    if (last_ns && now - last_ns > 55000000LL) steps = 2;
    last_ns = now;
    while (steps--) game_update();
    game_render(fb);
    static int frames;
    static int64_t blit_ns;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);

    int sx, sy;
    game_shake(&sx, &sy);
    int shown = present_window(sx, sy);
    if (!shown) {
    // Fallback: the 320x240 RGB565 bitmap, which Java scales 2x onto the screen.
    AndroidBitmapInfo info;
    void *px;
    if (AndroidBitmap_getInfo(env, bitmap, &info) != 0 || info.format != ANDROID_BITMAP_FORMAT_RGB_565 ||
        info.width < SCR_W || info.height < SCR_H) return 0;
    if (AndroidBitmap_lockPixels(env, bitmap, &px) != 0) return 0;
    for (int y = 0; y < SCR_H; y++) {
        int yy = y + sy;
        yy = yy < 0 ? 0 : yy >= SCR_H ? SCR_H - 1 : yy;
        const uint32_t *src = fb + yy * SCR_W;
        uint32_t *o = (uint32_t *)((char *)px + y * info.stride);   // two pixels per store
        if (sx == 0) {
            for (int x = 0; x < SCR_W; x += 2) o[x >> 1] = to565(src[x]) | (uint32_t)to565(src[x + 1]) << 16;
        } else {
            for (int x = 0; x < SCR_W; x += 2) {
                int a = clampx(x + sx), b2 = clampx(x + 1 + sx);
                o[x >> 1] = to565(src[a]) | (uint32_t)to565(src[b2]) << 16;
            }
        }
    }
    AndroidBitmap_unlockPixels(env, bitmap);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    blit_ns += (t1.tv_sec - t0.tv_sec) * 1000000000LL + (t1.tv_nsec - t0.tv_nsec);
    if (++frames % 300 == 0) {
        char buf[256];
        game_profile(buf, sizeof buf);
        __android_log_print(ANDROID_LOG_INFO, TAG, "ms/frame: %s%s=%.2f", buf, shown ? "present" : "blit",
                            blit_ns / 300 / 1e6);
        blit_ns = 0;
    }
    return shown;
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
