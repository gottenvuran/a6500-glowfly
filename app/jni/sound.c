// Glowfly sound: every effect is synthesised at start-up (no sample files), plus a looping cricket
// ambience. snd_mix() is pulled by the audio thread (SonyAudio on the camera).
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "game.h"

#define RATE 48000
#define NCH 8
#define CRICKET_SECONDS 9
#define PI 3.14159265f

typedef struct { int16_t *data; int len; } sample_t;
typedef struct { const int16_t *data; int len, pos; } chan_t;

static sample_t snd[SND_COUNT];
static int16_t *crickets;            // stereo loop
static int cricket_frames, cricket_pos;
static chan_t ch[NCH];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t seed = 2024;
// Volume 0..10 per group, as 8.8 gains on a square curve (sounds even to the ear); 10 = full level.
static const int GAIN[11] = { 0, 3, 10, 23, 41, 64, 92, 125, 164, 207, 256 };
static volatile int sfx_gain = 256, amb_gain = 256;

void snd_set_volume(int sfx, int amb)
{
    sfx_gain = GAIN[sfx < 0 ? 0 : sfx > 10 ? 10 : sfx];
    amb_gain = GAIN[amb < 0 ? 0 : amb > 10 ? 10 : amb];
}

static float noise(void)
{
    seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
    return (seed & 0xffff) / 32767.5f - 1.0f;
}

static sample_t alloc_ms(int ms)
{
    sample_t s;
    s.len = RATE * ms / 1000;
    s.data = calloc(s.len, sizeof(int16_t));
    return s;
}

static int16_t s16(float v)
{
    v *= 32767.0f;
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

// A soft wing beat: filtered noise with a low body tone.
static void make_flap(void)
{
    sample_t s = alloc_ms(110);
    float lp1 = 0, lp2 = 0, ph = 0;
    for (int i = 0; i < s.len; i++) {
        float t = (float)i / s.len;
        float env = i < RATE * 6 / 1000 ? i / (RATE * 0.006f) : (1 - t) * (1 - t);
        lp1 += (noise() - lp1) * 0.20f;
        lp2 += (lp1 - lp2) * 0.35f;
        float f = 240 - 120 * t;
        ph += 2 * PI * f / RATE;
        s.data[i] = s16(env * (0.55f * lp2 * 2.2f + 0.18f * sinf(ph)));
    }
    snd[SND_FLAP] = s;
}

static void add_bell(sample_t *s, int start_ms, float freq, float amp, float decay)
{
    int start = RATE * start_ms / 1000;
    for (int i = start; i < s->len; i++) {
        float t = (float)(i - start) / RATE;
        float env = expf(-t * decay) * (t < 0.003f ? t / 0.003f : 1);
        float v = sinf(2 * PI * freq * t) + 0.35f * sinf(2 * PI * freq * 2.01f * t) + 0.12f * sinf(2 * PI * freq * 3.02f * t);
        int x = s->data[i] + s16(amp * env * v / 1.5f);
        s->data[i] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
    }
}

static void make_bells(void)
{
    sample_t s = alloc_ms(420);                 // score: two quick glassy notes
    add_bell(&s, 0, 1568.0f, 0.30f, 14);
    add_bell(&s, 70, 2093.0f, 0.30f, 12);
    snd[SND_SCORE] = s;
    sample_t b = alloc_ms(900);                 // new best: rising arpeggio
    add_bell(&b, 0, 1047.0f, 0.26f, 8);
    add_bell(&b, 100, 1319.0f, 0.26f, 8);
    add_bell(&b, 200, 1568.0f, 0.26f, 8);
    add_bell(&b, 300, 2093.0f, 0.30f, 6);
    snd[SND_BEST] = b;
}

// Bump into wood: a falling low thud plus a short knock of noise.
static void make_hit(void)
{
    sample_t s = alloc_ms(260);
    float ph = 0, lp = 0;
    for (int i = 0; i < s.len; i++) {
        float t = (float)i / RATE;
        float f = 55 + 120 * expf(-t * 18);
        ph += 2 * PI * f / RATE;
        lp += (noise() - lp) * 0.3f;
        s.data[i] = s16(0.75f * expf(-t * 13) * sinf(ph) + 0.5f * expf(-t * 45) * lp);
    }
    snd[SND_HIT] = s;
}

// Tumbling down: a descending whistle.
static void make_fall(void)
{
    sample_t s = alloc_ms(620);
    float ph = 0;
    for (int i = 0; i < s.len; i++) {
        float t = (float)i / s.len;
        float f = 950 * powf(0.28f, t) * (1 + 0.015f * sinf(t * 60));
        ph += 2 * PI * f / RATE;
        float env = t < 0.04f ? t / 0.04f : t > 0.75f ? (1 - t) / 0.25f : 1;
        s.data[i] = s16(0.22f * env * (sinf(ph) + 0.2f * sinf(2 * ph)));
    }
    snd[SND_FALL] = s;
}

// Two crickets, one on each side, chirping at irregular intervals.
static void make_crickets(void)
{
    cricket_frames = RATE * CRICKET_SECONDS;
    crickets = calloc(cricket_frames * 2, sizeof(int16_t));
    const float pitch[2] = { 4300.0f, 5150.0f };
    const float pan[2][2] = { { 0.9f, 0.35f }, { 0.35f, 0.9f } };
    for (int c = 0; c < 2; c++) {
        float t = 0.2f + c * 0.37f;
        while (t < CRICKET_SECONDS - 0.2f) {
            int pulses = 3 + (int)((noise() + 1) * 1.0f);       // 3-4 pulses per chirp
            for (int p = 0; p < pulses; p++) {
                int start = (int)((t + p * 0.032f) * RATE), len = RATE * 18 / 1000;
                for (int i = 0; i < len && start + i < cricket_frames; i++) {
                    float e = sinf(PI * i / len);
                    float v = 0.05f * e * e * sinf(2 * PI * pitch[c] * (start + i) / RATE);
                    int k = (start + i) * 2;
                    crickets[k] = (int16_t)(crickets[k] + s16(v * pan[c][0]));
                    crickets[k + 1] = (int16_t)(crickets[k + 1] + s16(v * pan[c][1]));
                }
            }
            t += 0.55f + (noise() + 1) * 0.45f;
        }
    }
}

void snd_init(void)
{
    make_flap();
    make_bells();
    make_hit();
    make_fall();
    make_crickets();
}

void snd_play(int id)
{
    if (id < 0 || id >= SND_COUNT || !snd[id].data) return;
    pthread_mutex_lock(&lock);
    int pick = -1;
    for (int i = 0; i < NCH; i++)                    // the same sound restarts on its channel
        if (ch[i].data == snd[id].data) { pick = i; break; }
    if (pick < 0)
        for (int i = 0; i < NCH; i++) if (!ch[i].data) { pick = i; break; }
    if (pick < 0) pick = 0;
    ch[pick].data = snd[id].data;
    ch[pick].len = snd[id].len;
    ch[pick].pos = 0;
    pthread_mutex_unlock(&lock);
}

void snd_mix(int16_t *out, int frames)
{
    static int32_t acc[4096 * 2];
    if (frames > 4096) frames = 4096;
    memset(acc, 0, frames * 2 * sizeof acc[0]);
    const int ag = amb_gain, sg = sfx_gain;
    if (crickets) {                                  // the loop keeps its place even when muted
        for (int i = 0; i < frames; i++) {
            acc[2 * i] += crickets[cricket_pos * 2] * ag >> 8;
            acc[2 * i + 1] += crickets[cricket_pos * 2 + 1] * ag >> 8;
            if (++cricket_pos == cricket_frames) cricket_pos = 0;
        }
    }
    pthread_mutex_lock(&lock);
    for (int c = 0; c < NCH; c++) {
        chan_t *k = &ch[c];
        if (!k->data) continue;
        int n = k->len - k->pos < frames ? k->len - k->pos : frames;
        for (int i = 0; i < n; i++) {
            int v = k->data[k->pos + i] * sg >> 8;
            acc[2 * i] += v;
            acc[2 * i + 1] += v;
        }
        k->pos += n;
        if (k->pos >= k->len) k->data = NULL;
    }
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < frames * 2; i++) {
        int v = acc[i];
        out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
}
