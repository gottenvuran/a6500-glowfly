// Glowfly game logic and rendering. Everything is drawn in software into a 320x240 0x00RRGGBB buffer.
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "gfx.h"

enum { ST_READY, ST_PLAYING, ST_DYING, ST_OVER };

#define LW 640                       // width of the wrapping background strips
#define FAR_H 112
#define NEAR_H 134
#define GROUND_H (SCR_H - GROUND_Y)
#define TRUNK_W 34
#define N_BARK 3
#define MAX_OBS 4
#define SPACING 150                  // horizontal distance between obstacles
#define FLY_X 96
#define HIT_R 5
#define GRAVITY 0.55f
#define FLAP_V (-5.6f)
#define MAX_VY 8.5f
#define N_SPARKS 64
#define N_BUGS 10                    // distant fireflies
#define N_TWINKLE 14
#define OPAQUE 0x01000000u           // strip pixels: 0 = transparent
#define BARK_H (SCR_H + 48)          // taller than any trunk plus its texture offset: no wrap-around

typedef struct { float x; int gap_y, gap_h; uint32_t seed; int scored; } obstacle_t;
typedef struct { float x, y, vx, vy; int life, max; } spark_t;

static uint32_t sky[SCR_W * SCR_H];
static uint32_t far_l[LW * FAR_H], near_l[LW * NEAR_H], ground_l[LW * GROUND_H];

// The two tree layers are one colour each, so each row is stored as runs of covered pixels and drawn as
// plain fills (much cheaper than testing every pixel on this camera's slow memory).
#define MAX_RUNS 48
typedef struct { short n; short x0[MAX_RUNS], x1[MAX_RUNS]; } runs_t;
static runs_t far_runs[FAR_H], near_runs[NEAR_H];
static uint32_t far_colour, near_colour;
static uint32_t bark[N_BARK][TRUNK_W * BARK_H];
static struct { int x, y; float phase, rate; } twinkle[N_TWINKLE];
static struct { float x, y, phase, rate; } bugs[N_BUGS];

static struct {
    int state, tick, state_tick;
    float y, vy, angle;
    float speed, scroll;
    int score, best, new_best, show_logo;
    int prev_gap_y;
    obstacle_t obs[MAX_OBS];
    spark_t sparks[N_SPARKS];
    int flash, shake, light_boost, fall_sound_at;
    int menu, menu_sel, menu_tick, hold, quit;   // hold: resumed mid-run, frozen until the next flap
    int sfx_vol, amb_vol;                        // 0..10
    char save_path[512], settings_path[512];
    uint32_t rng;
} G;

// ---- input: buttons and touches arrive on the UI thread, the game reads them once per step ----
enum { EV_KEY, EV_TOUCH };
#define N_EV 32                                  // power of two
static struct { int type, a, b; } evq[N_EV];
static int ev_head, ev_tail;
static pthread_mutex_t ev_lock = PTHREAD_MUTEX_INITIALIZER;

static void push_event(int type, int a, int b)
{
    pthread_mutex_lock(&ev_lock);
    int next = (ev_head + 1) & (N_EV - 1);
    if (next != ev_tail) {                       // full: drop it
        evq[ev_head].type = type; evq[ev_head].a = a; evq[ev_head].b = b;
        ev_head = next;
    }
    pthread_mutex_unlock(&ev_lock);
}

static int pop_event(int *type, int *a, int *b)
{
    pthread_mutex_lock(&ev_lock);
    int ok = ev_tail != ev_head;
    if (ok) {
        *type = evq[ev_tail].type; *a = evq[ev_tail].a; *b = evq[ev_tail].b;
        ev_tail = (ev_tail + 1) & (N_EV - 1);
    }
    pthread_mutex_unlock(&ev_lock);
    return ok;
}

// ---- random numbers ----
static uint32_t xs(uint32_t *s)
{
    uint32_t x = *s ? *s : 0x9e3779b9u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *s = x;
}
static int rnd(uint32_t *s, int lo, int hi) { return lo + (int)(xs(s) % (uint32_t)(hi - lo + 1)); }
static float frnd(uint32_t *s) { return (xs(s) & 0xffff) / 65535.0f; }
static uint32_t hash(uint32_t a, uint32_t b)
{
    uint32_t h = a * 0x9e3779b1u ^ (b + 0x7f4a7c15u) * 0x85ebca77u;
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12;
    return h;
}

// ---- background generation ----
static void strip_put(uint32_t *strip, int h, int x, int y, uint32_t c)
{
    x = ((x % LW) + LW) % LW;
    if ((unsigned)y < (unsigned)h) strip[y * LW + x] = c | OPAQUE;
}

static void strip_circle(uint32_t *strip, int h, int cx, int cy, int r, uint32_t c)
{
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++)
            if (x * x + y * y <= r * r + r) strip_put(strip, h, cx + x, cy + y, c);
}

static void conifer(uint32_t *strip, int h, int cx, int base, int height, int width, uint32_t c, uint32_t *s)
{
    int top = base - height;
    for (int y = base - height / 6; y < base; y++)          // trunk
        for (int x = -1; x <= 1; x++) strip_put(strip, h, cx + x, y, c);
    for (int y = top; y < base - height / 8; y++) {
        float t = (float)(y - top) / (float)(height - height / 8);   // 0 at the tip .. 1 at the bottom
        float tier = t * 3.2f, frac = tier - (int)tier;
        float half = width * 0.5f * (0.3f + 0.7f * t) * (0.5f + 0.5f * frac);
        int hw = (int)(half + 0.5f) + (rnd(s, 0, 3) == 0);
        for (int x = -hw; x <= hw; x++) strip_put(strip, h, cx + x, y, c);
    }
}

static void round_tree(uint32_t *strip, int h, int cx, int base, int height, uint32_t c, uint32_t *s)
{
    for (int y = base - height / 2; y < base; y++)
        for (int x = -2; x <= 1; x++) strip_put(strip, h, cx + x, y, c);
    int ccy = base - height * 62 / 100, r = height * 30 / 100;
    for (int k = 0; k < 6; k++)
        strip_circle(strip, h, cx + rnd(s, -r * 6 / 10, r * 6 / 10), ccy + rnd(s, -r / 2, r / 2), r * rnd(s, 55, 85) / 100, c);
}

static void make_sky(void)
{
    uint32_t s = 7;
    for (int y = 0; y < SCR_H; y++) {
        float t = y < GROUND_Y ? (float)y / GROUND_Y : 1.0f;
        t = powf(t, 1.4f);
        uint32_t c = RGB((int)(7 + 31 * t), (int)(10 + 42 * t), (int)(28 + 64 * t));
        for (int x = 0; x < SCR_W; x++) sky[y * SCR_W + x] = c;
    }
    for (int i = 0; i < 90; i++) {                           // stars
        int x = rnd(&s, 0, SCR_W - 1), y = (int)(powf(frnd(&s), 1.6f) * 150);
        int b = rnd(&s, 70, 200);
        gfx_add(sky, x, y, b, b, b + 25 > 255 ? 255 : b + 25);   // slightly blue-white
    }
    for (int i = 0; i < 7; i++) {                            // a few brighter crossed stars
        int x = rnd(&s, 10, SCR_W - 10), y = rnd(&s, 6, 110);
        gfx_add(sky, x, y, 200, 200, 220);
        gfx_add(sky, x - 1, y, 70, 70, 90); gfx_add(sky, x + 1, y, 70, 70, 90);
        gfx_add(sky, x, y - 1, 70, 70, 90); gfx_add(sky, x, y + 1, 70, 70, 90);
    }
    const int mx = 284, my = 30;                              // moon, clear of the title
    gfx_glow(sky, mx, my, 52, 70, 78, 120, 150);              // halo
    gfx_ellipse(sky, mx, my, 13, 13, RGB(232, 229, 208));
    gfx_ellipse(sky, mx - 5, my - 4, 3, 2, RGB(210, 205, 186));
    gfx_ellipse(sky, mx + 4, my + 5, 4, 3, RGB(214, 209, 190));
    gfx_ellipse(sky, mx + 5, my - 6, 2, 2, RGB(214, 209, 190));
    for (int i = 0; i < N_TWINKLE; i++) {
        twinkle[i].x = rnd(&s, 0, SCR_W - 1);
        twinkle[i].y = rnd(&s, 4, 130);
        twinkle[i].phase = frnd(&s) * 6.28f;
        twinkle[i].rate = 0.04f + frnd(&s) * 0.08f;
    }
}

static void make_strips(void)
{
    uint32_t s = 4242;
    memset(far_l, 0, sizeof far_l);
    for (int x = 0; x < LW; x += rnd(&s, 13, 24)) {
        int hgt = rnd(&s, 45, FAR_H - 4);
        conifer(far_l, FAR_H, x, FAR_H, hgt, hgt * rnd(&s, 36, 46) / 100, RGB(25, 36, 66), &s);
    }
    memset(near_l, 0, sizeof near_l);
    for (int x = 0; x < LW; x += rnd(&s, 30, 56)) {
        int hgt = rnd(&s, 72, NEAR_H - 4);
        if (rnd(&s, 0, 9) < 7) conifer(near_l, NEAR_H, x, NEAR_H, hgt, hgt * rnd(&s, 40, 50) / 100, RGB(13, 19, 36), &s);
        else round_tree(near_l, NEAR_H, x, NEAR_H, hgt - 10, RGB(13, 19, 36), &s);
    }
    // undergrowth: a bumpy band of bushes along the bottom
    float ph = 0;
    for (int x = 0; x < LW; x++) {
        ph += 0.11f + 0.05f * sinf(x * 0.013f);
        int bh = 6 + (int)(4 * sinf(ph) + 3 * sinf(x * 0.047f + 1.3f));
        for (int y = NEAR_H - bh; y < NEAR_H; y++) strip_put(near_l, NEAR_H, x, y, RGB(13, 19, 36));
    }
    // forest floor: grass blades on top, soil below, a few glowing mushrooms
    for (int x = 0; x < LW; x++) {
        for (int y = 4; y < GROUND_H; y++) {
            uint32_t c = y == 4 ? RGB(34, 60, 42) : y == 5 ? RGB(22, 40, 30) : RGB(15, 24, 21);
            if (y > 6 && rnd(&s, 0, 9) == 0) c = RGB(10, 17, 15);
            if (y > 8 && rnd(&s, 0, 60) == 0) c = RGB(40, 44, 48);
            strip_put(ground_l, GROUND_H, x, y, c);
        }
        if (rnd(&s, 0, 9) < 6) {
            int bh = rnd(&s, 1, 4);
            for (int y = 4 - bh; y < 4; y++) strip_put(ground_l, GROUND_H, x, y, RGB(28, 54, 38));
        }
    }
    for (int x = 40; x < LW - 8; x += rnd(&s, 70, 130)) {
        strip_put(ground_l, GROUND_H, x, 3, RGB(170, 190, 180));
        strip_put(ground_l, GROUND_H, x, 2, RGB(170, 190, 180));
        for (int dx = -1; dx <= 1; dx++) strip_put(ground_l, GROUND_H, x + dx, 1, RGB(90, 215, 200));
        strip_put(ground_l, GROUND_H, x, 0, RGB(150, 240, 228));
    }
}

static void make_runs(const uint32_t *strip, int h, runs_t *runs, uint32_t *colour)
{
    for (int y = 0; y < h; y++) {
        const uint32_t *row = strip + y * LW;
        runs_t *r = &runs[y];
        r->n = 0;
        for (int x = 0; x < LW;) {
            if (!row[x]) { x++; continue; }
            *colour = row[x] & 0xffffff;
            int x0 = x;
            while (x < LW && row[x]) x++;
            if (r->n < MAX_RUNS) { r->x0[r->n] = x0; r->x1[r->n] = x; r->n++; }
        }
    }
}

static void draw_runs(uint32_t *fb, const runs_t *runs, int h, int dst_y, float scroll, uint32_t c)
{
    int off = ((int)scroll % LW + LW) % LW;
    for (int y = 0; y < h; y++) {
        int yy = dst_y + y;
        if ((unsigned)yy >= SCR_H) continue;
        uint32_t *dst = fb + yy * SCR_W;
        const runs_t *r = &runs[y];
        for (int i = 0; i < r->n; i++) {
            // the strip wraps, so a run can show up twice: at x0-off and at x0-off+LW
            for (int k = 0; k < 2; k++) {
                int a = r->x0[i] - off + k * LW, b = r->x1[i] - off + k * LW;
                if (a < 0) a = 0;
                if (b > SCR_W) b = SCR_W;
                for (int x = a; x < b; x++) dst[x] = c;
            }
        }
    }
}

static uint32_t shade(uint32_t c, int k256)
{
    return RGB(clampi(R_(c) * k256 >> 8, 0, 255), clampi(G_(c) * k256 >> 8, 0, 255), clampi(B_(c) * k256 >> 8, 0, 255));
}

static void make_bark(void)
{
    for (int v = 0; v < N_BARK; v++) {
        uint32_t s = 900 + v * 131;
        int groove[TRUNK_W] = { 0 };
        for (int k = 0; k < 7; k++) {
            int gx = rnd(&s, 3, TRUNK_W - 5);
            groove[gx] = 1;
            if (rnd(&s, 0, 1)) groove[gx + 1] = 1;
        }
        uint32_t *t = bark[v];
        for (int y = 0; y < BARK_H; y++) {
            int wob = (int)lrintf(sinf(y * 0.08f + v * 2.1f) * 1.3f);
            for (int x = 0; x < TRUNK_W; x++) {
                int n = rnd(&s, -6, 6);
                uint32_t c = RGB(54 + n, 39 + n, 30 + n);
                if (groove[clampi(x - wob, 0, TRUNK_W - 1)]) c = RGB(31 + n / 2, 22 + n / 2, 17 + n / 2);
                t[y * TRUNK_W + x] = c;
            }
            if (rnd(&s, 0, 13) == 0) {                         // horizontal crack
                int cx = rnd(&s, 2, TRUNK_W - 10), len = rnd(&s, 3, 8);
                for (int x = cx; x < cx + len; x++) t[y * TRUNK_W + x] = RGB(28, 20, 16);
            }
            for (int x = 0; x < TRUNK_W; x++) {                // round the trunk: dark left, moonlit right rim
                uint32_t *p = &t[y * TRUNK_W + x];
                if (x < 4) *p = shade(*p, 150 + x * 25);
                else if (x >= TRUNK_W - 3) {
                    int a = (x - (TRUNK_W - 4)) * 50;
                    *p = RGB(R_(*p) + ((84 - (int)R_(*p)) * a >> 8), G_(*p) + ((92 - (int)G_(*p)) * a >> 8),
                             B_(*p) + ((128 - (int)B_(*p)) * a >> 8));
                }
            }
        }
    }
}

// ---- strips onto the screen ----
static void draw_strip(uint32_t *fb, const uint32_t *strip, int h, int dst_y, float scroll)
{
    int off = ((int)scroll % LW + LW) % LW;
    for (int y = 0; y < h; y++) {
        int yy = dst_y + y;
        if ((unsigned)yy >= SCR_H) continue;
        const uint32_t *src = strip + y * LW;
        uint32_t *dst = fb + yy * SCR_W;
        int first = LW - off < SCR_W ? LW - off : SCR_W;   // pixels before the strip wraps
        const uint32_t *a = src + off;
        for (int x = 0; x < first; x++) { uint32_t p = a[x]; if (p) dst[x] = p & 0xffffff; }
        for (int x = first; x < SCR_W; x++) { uint32_t p = src[x - first]; if (p) dst[x] = p & 0xffffff; }
    }
}

// ---- obstacles ----
static int gap_top(const obstacle_t *o) { return o->gap_y - o->gap_h / 2; }
static int gap_bot(const obstacle_t *o) { return o->gap_y + o->gap_h / 2; }

static void place_obstacle(obstacle_t *o, float x)
{
    int lo = 46, hi = GROUND_Y - 46;
    int y = rnd(&G.rng, lo, hi);
    if (G.prev_gap_y) y = clampi(y, G.prev_gap_y - 74, G.prev_gap_y + 74);
    G.prev_gap_y = y;
    o->x = x;
    o->gap_y = y;
    o->gap_h = clampi(76 - G.score * 4 / 5, 56, 76);
    o->seed = xs(&G.rng);
    o->scored = 0;
}

static void draw_obstacle(uint32_t *fb, const obstacle_t *o)
{
    int x0 = (int)lrintf(o->x), top = gap_top(o), bot = gap_bot(o);
    const uint32_t *tb = bark[o->seed % N_BARK], *bb = bark[(o->seed >> 4) % N_BARK];
    int toff = (o->seed >> 8) % 40, boff = (o->seed >> 16) % 40;
    for (int cx = 0; cx < TRUNK_W; cx++) {
        int x = x0 + cx;
        if ((unsigned)x >= SCR_W) continue;
        // hanging branch, broken off at the bottom
        int tooth = hash(o->seed, cx) % 6;
        if (cx < 2 || cx > TRUNK_W - 3) tooth = 6;
        int end = top - tooth;
        const uint32_t *tp = tb + toff * TRUNK_W + cx;
        for (int y = 0; y < end && y < SCR_H; y++, tp += TRUNK_W) fb[y * SCR_W + x] = *tp;
        if (end >= 0 && end < SCR_H) fb[end * SCR_W + x] = RGB(126, 94, 62);       // splintered wood
        if (end - 1 >= 0) fb[(end - 1) * SCR_W + x] = RGB(92, 68, 46);
        // trunk from the ground with a moss cap
        const uint32_t *bp = bb + boff * TRUNK_W + cx;
        for (int y = bot < 0 ? 0 : bot; y < GROUND_Y; y++) fb[y * SCR_W + x] = bp[(y - bot) * TRUNK_W];
        int drip = 4 + hash(o->seed + 7, cx) % 6;
        for (int y = bot; y < bot + drip && y < GROUND_Y; y++)
            fb[y * SCR_W + x] = y < bot + 2 ? RGB(66, 106, 60) : RGB(38, 72, 42);
    }
    // leaves clinging to the end of the branch
    for (int k = 0; k < 7; k++) {
        uint32_t h = hash(o->seed, 100 + k);
        int lx = x0 + 3 + h % (TRUNK_W - 6), ly = top - 9 - (h >> 8) % 26;
        gfx_ellipse(fb, lx, ly, 2, 1, RGB(26, 52, 30));
        gfx_blend(fb, lx - 1, ly - 1, RGB(48, 86, 50), 200);
    }
    // glowing bracket fungus on some trunks
    if (o->seed & 1) {
        int fy = bot + 14 + (o->seed >> 3) % 24;
        if (fy + 4 < GROUND_Y) {
            static const int wid[4] = { 7, 6, 4, 2 };
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < wid[r]; c++)
                    if ((unsigned)(x0 + c) < SCR_W)
                        fb[(fy + r) * SCR_W + x0 + c] = r == 0 ? RGB(150, 245, 230) : RGB(66, 186, 176);
            gfx_glow(fb, x0 + 3, fy + 1, 12, 30, 120, 110, 170);
        }
    }
}

static int hit_rect(float cx, float cy, float r, float x0, float y0, float x1, float y1)
{
    float nx = cx < x0 ? x0 : cx > x1 ? x1 : cx;
    float ny = cy < y0 ? y0 : cy > y1 ? y1 : cy;
    float dx = cx - nx, dy = cy - ny;
    return dx * dx + dy * dy < r * r;
}

// ---- sparks ----
static void emit(float x, float y, float vx, float vy, int life)
{
    for (int i = 0; i < N_SPARKS; i++)
        if (G.sparks[i].life <= 0) {
            G.sparks[i] = (spark_t){ x, y, vx, vy, life, life };
            return;
        }
}

// abdomen (the light) relative to the body centre, rotated with the fly
static void abdomen(float *ax, float *ay)
{
    float c = cosf(G.angle), s = sinf(G.angle);
    *ax = FLY_X + c * -4.5f - s * 1.0f;
    *ay = G.y + s * -4.5f + c * 1.0f;
}

// ---- state ----
static void save_best(void)
{
    FILE *f = fopen(G.save_path, "w");
    if (f) { fprintf(f, "%d\n", G.best); fclose(f); }
}

static void to_ready(int show_logo)
{
    G.state = ST_READY;
    G.state_tick = 0;
    G.show_logo = show_logo;
    G.score = 0;
    G.y = 104;
    G.vy = 0;
    G.angle = 0;
    G.speed = 2.4f;
    G.prev_gap_y = 0;
    G.flash = G.shake = 0;
    for (int i = 0; i < MAX_OBS; i++) G.obs[i].x = 9999;
}

static void start_game(void)
{
    G.state = ST_PLAYING;
    G.state_tick = 0;
    for (int i = 0; i < MAX_OBS; i++) place_obstacle(&G.obs[i], 360 + i * SPACING);
}

static void die(void)
{
    G.state = ST_DYING;
    G.state_tick = 0;
    G.flash = 6;
    G.shake = 9;
    G.vy = G.vy < -3 ? G.vy : -3;
    G.fall_sound_at = 5;
    snd_play(SND_HIT);
}

static void game_over(void)
{
    G.state = ST_OVER;
    G.state_tick = 0;
    G.new_best = G.score > G.best;
    if (G.new_best) {
        G.best = G.score;
        save_best();
    }
}

static void save_settings(void)
{
    FILE *f = fopen(G.settings_path, "w");
    if (f) { fprintf(f, "%d %d\n", G.sfx_vol, G.amb_vol); fclose(f); }
}

void game_init(const char *save_dir)
{
    memset(&G, 0, sizeof G);
    G.rng = 0x1234567u;
    snprintf(G.save_path, sizeof G.save_path, "%s/best.txt", save_dir);
    FILE *f = fopen(G.save_path, "r");
    if (f) { if (fscanf(f, "%d", &G.best) != 1) G.best = 0; fclose(f); }
    snprintf(G.settings_path, sizeof G.settings_path, "%s/settings.txt", save_dir);
    G.sfx_vol = G.amb_vol = 10;
    f = fopen(G.settings_path, "r");
    if (f) {
        if (fscanf(f, "%d %d", &G.sfx_vol, &G.amb_vol) != 2) G.sfx_vol = G.amb_vol = 10;
        fclose(f);
    }
    G.sfx_vol = clampi(G.sfx_vol, 0, 10);
    G.amb_vol = clampi(G.amb_vol, 0, 10);
    snd_set_volume(G.sfx_vol, G.amb_vol);
    make_sky();
    make_strips();
    make_runs(far_l, FAR_H, far_runs, &far_colour);
    make_runs(near_l, NEAR_H, near_runs, &near_colour);
    make_bark();
    uint32_t s = 99;
    for (int i = 0; i < N_BUGS; i++) {
        bugs[i].x = rnd(&s, 0, SCR_W + 40);
        bugs[i].y = rnd(&s, 96, 200);
        bugs[i].phase = frnd(&s) * 6.28f;
        bugs[i].rate = 0.6f + frnd(&s) * 0.8f;
    }
    to_ready(1);
}

void game_flap(void) { push_event(EV_KEY, KEY_OK, 0); }
void game_key(int key) { push_event(EV_KEY, key, 0); }
void game_touch(int x, int y) { push_event(EV_TOUCH, x, y); }
int game_quit_requested(void) { return G.quit; }

// ---- the menu: sound volumes, resume, quit ----
enum { M_SFX, M_AMB, M_RESUME, M_QUIT, M_N };
#define MENU_X 60
#define MENU_W 200
#define MENU_Y 40
#define MENU_H 160
static const int M_ROW_Y[M_N] = { 88, 112, 144, 166 };   // row centres
#define BAR_X 166                                        // ten 6-px segments, 7 px apart
#define MINUS_X 146
#define PLUS_X 240
#define SPEAKER_X 8                                      // menu button on the title / game over screens
#define SPEAKER_Y 8

static void open_menu(void)
{
    G.menu = 1;
    G.menu_sel = M_SFX;
    G.menu_tick = 0;
}

static void close_menu(void)
{
    G.menu = 0;
    G.menu_tick = 0;                             // the "press to continue" blink starts visible
    if (G.state == ST_PLAYING) G.hold = 1;      // give the player a moment: wait for a flap
}

static void set_volume(int row, int v)
{
    v = clampi(v, 0, 10);
    int *p = row == M_SFX ? &G.sfx_vol : &G.amb_vol;
    if (*p == v) return;
    *p = v;
    snd_set_volume(G.sfx_vol, G.amb_vol);
    if (row == M_SFX) snd_play(SND_SCORE);       // a sample at the new level
    save_settings();
}

static void menu_choose(void)
{
    if (G.menu_sel == M_RESUME) close_menu();
    else if (G.menu_sel == M_QUIT) G.quit = 1;
}

static void menu_touch(int x, int y)
{
    for (int r = 0; r < M_N; r++) {
        if (y < M_ROW_Y[r] - 11 || y > M_ROW_Y[r] + 11) continue;
        G.menu_sel = r;
        if (r == M_RESUME || r == M_QUIT) { if (x >= MENU_X && x < MENU_X + MENU_W) menu_choose(); return; }
        int *v = r == M_SFX ? &G.sfx_vol : &G.amb_vol;
        if (x >= MINUS_X - 14 && x < BAR_X - 2) set_volume(r, *v - 1);
        else if (x >= BAR_X + 70 && x < PLUS_X + 22) set_volume(r, *v + 1);
        else if (x >= BAR_X - 2 && x < BAR_X + 70) set_volume(r, (x - BAR_X) / 7 + 1);   // tap on the bar
        return;
    }
}

// One input event. Returns 1 if it is a flap for the game.
static int handle_event(int type, int a, int b)
{
    if (G.menu) {
        if (type == EV_TOUCH) { menu_touch(a, b); return 0; }
        switch (a) {
        case KEY_UP: case KEY_NAV_UP: G.menu_sel = (G.menu_sel + M_N - 1) % M_N; break;
        case KEY_DOWN: G.menu_sel = (G.menu_sel + 1) % M_N; break;
        case KEY_LEFT: case KEY_RIGHT:
            if (G.menu_sel == M_SFX || G.menu_sel == M_AMB)
                set_volume(G.menu_sel, (G.menu_sel == M_SFX ? G.sfx_vol : G.amb_vol) + (a == KEY_RIGHT ? 1 : -1));
            break;
        case KEY_OK: menu_choose(); break;
        case KEY_MENU: close_menu(); break;
        }
        return 0;
    }
    if (type == EV_TOUCH) {
        if ((G.state == ST_READY || G.state == ST_OVER) && a < SPEAKER_X + 48 && b < SPEAKER_Y + 36) {
            open_menu();
            return 0;
        }
        return 1;
    }
    if (a == KEY_MENU) { open_menu(); return 0; }
    return a == KEY_OK || a == KEY_UP;
}

void game_update(void)
{
    int flap = 0, type, a, b;
    while (pop_event(&type, &a, &b)) flap |= handle_event(type, a, b);
    G.menu_tick++;
    if (G.menu) return;                          // paused
    if (G.hold) {
        if (!flap) return;
        G.hold = 0;
    }
    G.tick++;
    G.state_tick++;
    if (G.light_boost > 0) G.light_boost -= 3;
    if (G.flash > 0) G.flash--;
    if (G.shake > 0) G.shake--;

    switch (G.state) {
    case ST_READY:
        G.y = 104 + 7 * sinf(G.state_tick * 0.1f);
        G.angle = 0.08f * sinf(G.state_tick * 0.1f + 1.5f);
        G.scroll += 1.0f;
        if (flap) start_game();
        else break;
        /* fall through: the starting press is the first flap */
    case ST_PLAYING:
        if (flap) {
            G.vy = FLAP_V;
            G.light_boost = 42;
            snd_play(SND_FLAP);
            float ax, ay;
            abdomen(&ax, &ay);
            for (int k = 0; k < 6; k++)
                emit(ax, ay, -G.speed * 0.5f - frnd(&G.rng) * 1.5f, frnd(&G.rng) * 2 - 1, rnd(&G.rng, 12, 22));
        }
        G.vy += GRAVITY;
        if (G.vy > MAX_VY) G.vy = MAX_VY;
        G.y += G.vy;
        if (G.y < 8) { G.y = 8; G.vy = 0; }
        {
            float target = G.vy < 0 ? -0.35f : (G.vy * 0.13f > 1.2f ? 1.2f : G.vy * 0.13f);
            G.angle += (target - G.angle) * 0.3f;
        }
        G.scroll += G.speed;
        if ((G.tick % 3) == 0) {
            float ax, ay;
            abdomen(&ax, &ay);
            emit(ax, ay, -G.speed * 0.35f, frnd(&G.rng) * 0.6f - 0.3f, 18);
        }
        {
            float maxx = 0;
            for (int i = 0; i < MAX_OBS; i++) if (G.obs[i].x > maxx) maxx = G.obs[i].x;
            for (int i = 0; i < MAX_OBS; i++) {
                obstacle_t *o = &G.obs[i];
                o->x -= G.speed;
                if (o->x + TRUNK_W < 0) { place_obstacle(o, maxx + SPACING); maxx = o->x; }
                if (!o->scored && o->x + TRUNK_W < FLY_X - HIT_R) {
                    o->scored = 1;
                    G.score++;
                    G.speed = 2.4f + G.score * 0.02f;   // +0.02 px/step per point
                    if (G.speed > 3.7f) G.speed = 3.7f;
                    snd_play(SND_SCORE);
                }
                if (hit_rect(FLY_X, G.y, HIT_R, o->x, -100, o->x + TRUNK_W, gap_top(o) - 3) ||
                    hit_rect(FLY_X, G.y, HIT_R, o->x, gap_bot(o), o->x + TRUNK_W, GROUND_Y)) {
                    die();
                    break;
                }
            }
        }
        if (G.state == ST_PLAYING && G.y + HIT_R >= GROUND_Y) {
            G.y = GROUND_Y - HIT_R;
            die();
            G.fall_sound_at = 0;
            game_over();
        }
        break;
    case ST_DYING:
        if (G.state_tick == G.fall_sound_at) snd_play(SND_FALL);
        G.vy += GRAVITY;
        if (G.vy > MAX_VY) G.vy = MAX_VY;
        G.y += G.vy;
        G.angle += (1.5f - G.angle) * 0.2f;
        if (G.y + HIT_R >= GROUND_Y) {
            G.y = GROUND_Y - HIT_R;
            game_over();
        }
        break;
    case ST_OVER:
        G.angle += (1.5f - G.angle) * 0.2f;
        if (G.state_tick == 12 && G.new_best) snd_play(SND_BEST);
        if (flap && G.state_tick > 24) to_ready(0);
        break;
    }

    for (int i = 0; i < N_SPARKS; i++) {
        spark_t *p = &G.sparks[i];
        if (p->life <= 0) continue;
        p->x += p->vx;
        p->y += p->vy;
        p->vy += 0.02f;
        p->life--;
    }
}

void game_shake(int *dx, int *dy)
{
    if (G.shake > 0) {
        int a = G.shake / 2 + 1;
        *dx = rnd(&G.rng, -a, a);
        *dy = rnd(&G.rng, -a, a);
    } else {
        *dx = *dy = 0;
    }
}

// ---- the firefly sprite: drawn into a small buffer, then rotated onto the screen ----
#define SPR 21
static uint32_t spr_c[SPR * SPR];
static uint8_t spr_a[SPR * SPR];

static void spr_ellipse(int cx, int cy, int rx, int ry, uint32_t c, int a)
{
    for (int y = -ry; y <= ry; y++)
        for (int x = -rx; x <= rx; x++)
            if (x * x * ry * ry + y * y * rx * rx <= rx * rx * ry * ry + rx * ry) {
                int xx = cx + x, yy = cy + y;
                if ((unsigned)xx < SPR && (unsigned)yy < SPR) {
                    if (a >= 255 || !spr_a[yy * SPR + xx]) { spr_c[yy * SPR + xx] = c; spr_a[yy * SPR + xx] = a; }
                    else {   // wing over body: blend
                        uint32_t d = spr_c[yy * SPR + xx];
                        spr_c[yy * SPR + xx] = RGB(R_(d) + (((int)R_(c) - (int)R_(d)) * a >> 8),
                                                   G_(d) + (((int)G_(c) - (int)G_(d)) * a >> 8),
                                                   B_(d) + (((int)B_(c) - (int)B_(d)) * a >> 8));
                    }
                }
            }
}

static void spr_px(int x, int y, uint32_t c)
{
    if ((unsigned)x < SPR && (unsigned)y < SPR) { spr_c[y * SPR + x] = c; spr_a[y * SPR + x] = 255; }
}

static void draw_firefly(uint32_t *fb, int glow256)
{
    memset(spr_a, 0, sizeof spr_a);
    const int c = SPR / 2;   // body centre
    int lamp = 150 + glow256 * 105 / 256;
    spr_ellipse(c - 5, c + 1, 4, 3, RGB(lamp * 9 / 10, lamp, lamp * 45 / 100), 255);   // glowing abdomen
    spr_ellipse(c - 2, c + 1, 1, 3, RGB(70, 60, 40), 255);                              // segment ring
    spr_ellipse(c, c, 3, 3, RGB(54, 42, 31), 255);                                      // thorax
    spr_px(c - 1, c - 2, RGB(96, 76, 54)); spr_px(c, c - 2, RGB(96, 76, 54));
    spr_ellipse(c + 3, c - 1, 2, 2, RGB(40, 31, 25), 255);                              // head
    spr_px(c + 4, c - 1, RGB(235, 225, 175));                                           // eye
    spr_px(c + 4, c - 3, RGB(64, 52, 40)); spr_px(c + 5, c - 4, RGB(64, 52, 40)); spr_px(c + 6, c - 5, RGB(64, 52, 40));
    spr_px(c + 3, c - 3, RGB(64, 52, 40)); spr_px(c + 3, c - 4, RGB(64, 52, 40)); spr_px(c + 4, c - 5, RGB(64, 52, 40));
    spr_px(c - 1, c + 3, RGB(40, 31, 25)); spr_px(c + 1, c + 3, RGB(40, 31, 25)); spr_px(c, c + 4, RGB(40, 31, 25));
    int up = G.state == ST_OVER ? 0 : ((G.tick >> 1) & 1) || G.light_boost > 30;
    if (up) spr_ellipse(c - 1, c - 5, 5, 2, RGB(185, 215, 255), 150);                   // wings
    else spr_ellipse(c - 2, c - 1, 5, 2, RGB(185, 215, 255), 120);

    float cs = cosf(G.angle), sn = sinf(G.angle);
    int fx = FLY_X, fy = (int)lrintf(G.y);
    for (int dy = -c; dy <= c; dy++)
        for (int dx = -c; dx <= c; dx++) {
            int sx = (int)lrintf(cs * dx + sn * dy) + c, sy = (int)lrintf(-sn * dx + cs * dy) + c;
            if ((unsigned)sx >= SPR || (unsigned)sy >= SPR) continue;
            int a = spr_a[sy * SPR + sx];
            if (a) gfx_blend(fb, fx + dx, fy + dy, spr_c[sy * SPR + sx], a);
        }
}

// ---- menu drawing ----
// Speaker icon, 18x12 cells drawn 2x; the right part is either sound waves or a cross (both volumes 0).
static void draw_speaker(uint32_t *fb, int x, int y, int muted)
{
    static const char *const BODY[12] = {
        "....#", "...##", "..###", "#####", "#####", "#####",
        "#####", "#####", "#####", "..###", "...##", "....#" };
    static const char *const WAVES[12] = {
        "", "........#", "....#....#", ".....#....#", "..#...#...#", "..#...#...#",
        "..#...#...#", "..#...#...#", ".....#....#", "....#....#", "........#", "" };
    static const char *const CROSS[12] = {
        "", "", "...#.....#", "....#...#", ".....#.#", "......#",
        ".....#.#", "....#...#", "...#.....#", "", "", "" };
    const uint32_t c = RGB(200, 214, 240);
    gfx_blend_rect(fb, x - 4, y - 4, 44, 32, RGB(8, 12, 28), 150);
    for (int r = 0; r < 12; r++) {
        const char *rows[2] = { BODY[r], muted ? CROSS[r] : WAVES[r] };
        for (int k = 0; k < 2; k++)
            for (int i = 0; rows[k][i]; i++)
                if (rows[k][i] == '#') gfx_rect(fb, x + 2 * (i + 5 * k), y + 2 * r, 2, 2, c);
    }
}

static void draw_menu(uint32_t *fb)
{
    const uint32_t ink = RGB(8, 12, 28), warm = RGB(255, 222, 130), cool = RGB(170, 186, 220);
    const uint32_t edge = RGB(110, 130, 180);
    gfx_blend_rect(fb, MENU_X, MENU_Y, MENU_W, MENU_H, RGB(6, 10, 24), 215);
    gfx_blend_rect(fb, MENU_X, MENU_Y, MENU_W, 1, edge, 200);
    gfx_blend_rect(fb, MENU_X, MENU_Y + MENU_H - 1, MENU_W, 1, edge, 200);
    gfx_text_centered(fb, MENU_Y + 18, "PAUSED", 2, RGB(222, 255, 140), ink);

    static const char *label[M_N] = { "EFFECTS", "CRICKETS", "RESUME", "QUIT" };
    for (int r = 0; r < M_N; r++) {
        int sel = r == G.menu_sel, cy = M_ROW_Y[r];
        uint32_t col = sel ? warm : cool;
        if (sel) {
            gfx_blend_rect(fb, MENU_X + 6, cy - 9, MENU_W - 12, 19, RGB(60, 80, 40), 110);
            int pulse = 150 + (int)(70 * sinf(G.menu_tick * 0.25f));
            gfx_glow(fb, MENU_X + 14, cy, 7, 140, 230, 70, pulse);
            gfx_rect(fb, MENU_X + 13, cy - 1, 3, 3, RGB(230, 255, 160));
        }
        if (r == M_RESUME || r == M_QUIT) {
            gfx_text_centered(fb, cy, label[r], 2, col, ink);
            continue;
        }
        gfx_text(fb, MENU_X + 24, cy - 3, label[r], 1, col, ink);
        int v = r == M_SFX ? G.sfx_vol : G.amb_vol;
        gfx_text(fb, MINUS_X, cy - 3, "-", 1, col, ink);
        gfx_text(fb, PLUS_X, cy - 3, "+", 1, col, ink);
        for (int i = 0; i < 10; i++) {
            int x = BAR_X + i * 7, h = 4 + i / 2;                 // rising steps
            uint32_t c = i < v ? (sel ? RGB(190, 250, 110) : RGB(130, 190, 90)) : RGB(40, 48, 70);
            gfx_rect(fb, x, cy + 4 - h, 6, h, c);
        }
    }
    gfx_text_centered(fb, MENU_Y + MENU_H - 12, "MENU: BACK", 1, RGB(120, 136, 170), ink);
}

// ---- frame profiler: per-section time, averaged and reported by game_profile() ----
#include <time.h>
enum { P_SKY, P_FAR, P_NEAR, P_OBS, P_GROUND, P_LIGHT, P_FLY, P_UI, P_N };
static const char *P_NAME[P_N] = { "sky", "far", "near", "obs", "ground", "light", "fly", "ui" };
static uint64_t prof[P_N], prof_t;
static int prof_frames;
static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + ts.tv_nsec;
}
#define PROF(slot) do { uint64_t t_ = now_ns(); prof[slot] += t_ - prof_t; prof_t = t_; } while (0)

int game_profile(char *buf, int len)
{
    int n = 0;
    if (!prof_frames) return 0;
    for (int i = 0; i < P_N; i++) {
        n += snprintf(buf + n, len - n, "%s=%.2f ", P_NAME[i], prof[i] / 1e6 / prof_frames);
        prof[i] = 0;
    }
    prof_frames = 0;
    return n;
}

void game_render(uint32_t *fb)
{
    prof_t = now_ns();
    prof_frames++;
    // The ground strip is opaque from its 4th row down, so the sky stops there.
    memcpy(fb, sky, (GROUND_Y + 4) * SCR_W * sizeof *fb);
    for (int i = 0; i < N_TWINKLE; i++) {
        float v = sinf(G.tick * twinkle[i].rate + twinkle[i].phase);
        if (v > 0) { int b = (int)(150 * v); gfx_add(fb, twinkle[i].x, twinkle[i].y, b, b, b); }
    }
    PROF(P_SKY);
    draw_runs(fb, far_runs, FAR_H, GROUND_Y - FAR_H + 2, G.scroll * 0.2f, far_colour);
    for (int i = 0; i < N_BUGS; i++) {                         // distant fireflies drifting in the trees
        float v = sinf(G.tick * 0.05f * bugs[i].rate + bugs[i].phase);
        if (v < 0.25f) continue;
        int b = (int)((v - 0.25f) * 220);
        int w = SCR_W + 40;
        int x = (((int)(bugs[i].x - G.scroll * 0.35f)) % w + w) % w - 20;
        int y = (int)(bugs[i].y + 6 * sinf(G.tick * 0.03f + bugs[i].phase));
        gfx_glow(fb, x, y, 4, 120, 170, 50, b);
        gfx_add(fb, x, y, b, b, b / 3);
    }
    PROF(P_FAR);
    draw_runs(fb, near_runs, NEAR_H, GROUND_Y - NEAR_H, G.scroll * 0.45f, near_colour);
    PROF(P_NEAR);
    for (int i = 0; i < MAX_OBS; i++)
        if (G.obs[i].x < SCR_W && G.obs[i].x > -TRUNK_W) draw_obstacle(fb, &G.obs[i]);
    PROF(P_OBS);
    draw_strip(fb, ground_l, GROUND_H, GROUND_Y, G.scroll);
    PROF(P_GROUND);

    // the firefly's light: strong while flying, fading after a crash
    int glow = 256;
    if (G.state == ST_DYING) glow = 256 - G.state_tick * 8;
    if (G.state == ST_OVER) glow = 100 + (int)(30 * sinf(G.tick * 0.08f));
    if (glow < 60) glow = 60;
    float ax, ay;
    abdomen(&ax, &ay);
    int radius = 54 + (int)(4 * sinf(G.tick * 0.13f)) + G.light_boost / 2;
    gfx_light(fb, (int)ax, (int)ay, radius * glow / 256, 330 * glow / 256, (24 + G.light_boost / 2) * glow / 256);
    PROF(P_LIGHT);

    for (int i = 0; i < N_SPARKS; i++) {
        spark_t *p = &G.sparks[i];
        if (p->life <= 0) continue;
        int k = 256 * p->life / p->max;
        gfx_glow(fb, (int)p->x, (int)p->y, 3, 150, 220, 60, k);
        gfx_add(fb, (int)p->x, (int)p->y, 180 * k >> 8, 230 * k >> 8, 90 * k >> 8);
    }
    gfx_glow(fb, (int)ax, (int)ay, 12, 140, 230, 70, 170 * glow / 256);
    draw_firefly(fb, glow);
    gfx_glow(fb, (int)ax, (int)ay, 4, 120, 140, 60, 200 * glow / 256);

    PROF(P_FLY);
    if (G.flash > 0) gfx_blend_rect(fb, 0, 0, SCR_W, SCR_H, RGB(255, 250, 230), G.flash * 32);

    // ---- text ----
    char buf[32];
    const uint32_t ink = RGB(8, 12, 28);
    switch (G.state) {
    case ST_READY:
        if (G.show_logo) {
            for (int x = 70; x <= 250; x += 30) gfx_glow(fb, x, 56, 30, 40, 70, 20, 160);
            gfx_text_centered(fb, 56, "GLOWFLY", 5, RGB(222, 255, 140), RGB(20, 34, 22));
            gfx_text_centered(fb, 84, "A NIGHT FOREST FLIGHT", 1, RGB(150, 172, 214), ink);
        } else {
            gfx_text_centered(fb, 26, "0", 3, RGB(255, 255, 255), ink);
        }
        if (!G.menu && (G.state_tick / 16) % 2 == 0)
            gfx_text_centered(fb, 160, "PRESS SHUTTER", 2, RGB(255, 236, 170), ink);
        if (G.best > 0) {
            snprintf(buf, sizeof buf, "BEST %d", G.best);
            gfx_text_centered(fb, 184, buf, 1, RGB(170, 190, 230), ink);
        }
        break;
    case ST_PLAYING:
    case ST_DYING:
        snprintf(buf, sizeof buf, "%d", G.score);
        gfx_text_centered(fb, 26, buf, 3, RGB(255, 255, 255), ink);
        if (G.hold && !G.menu && (G.menu_tick / 16) % 2 == 0)
            gfx_text_centered(fb, 160, "PRESS TO CONTINUE", 2, RGB(255, 236, 170), ink);
        break;
    case ST_OVER:
        gfx_blend_rect(fb, 70, 58, 180, 110, RGB(6, 10, 24), 200);
        gfx_blend_rect(fb, 70, 58, 180, 1, RGB(110, 130, 180), 200);
        gfx_blend_rect(fb, 70, 167, 180, 1, RGB(110, 130, 180), 200);
        gfx_text_centered(fb, 80, "GAME OVER", 3, RGB(255, 210, 120), ink);
        snprintf(buf, sizeof buf, "SCORE %d", G.score);
        gfx_text_centered(fb, 112, buf, 2, RGB(255, 255, 255), ink);
        snprintf(buf, sizeof buf, "BEST %d", G.best);
        gfx_text_centered(fb, 134, buf, 2, RGB(180, 200, 240), ink);
        if (G.new_best && (G.state_tick / 8) % 2 == 0)
            gfx_text_centered(fb, 154, "NEW BEST!", 1, RGB(200, 255, 140), ink);
        if (G.state_tick > 24 && (G.state_tick / 16) % 2 == 0)
            gfx_text_centered(fb, 190, "PRESS TO FLY AGAIN", 1, RGB(255, 236, 170), ink);
        break;
    }
    if (G.menu) draw_menu(fb);
    else if (G.state == ST_READY || G.state == ST_OVER) draw_speaker(fb, SPEAKER_X, SPEAKER_Y, G.sfx_vol == 0 && G.amb_vol == 0);
    PROF(P_UI);
}

void game_debug(game_debug_t *d)
{
    d->state = G.state;
    d->y = G.y;
    d->vy = G.vy;
    d->score = G.score;
    d->next_gap_y = GROUND_Y / 2;
    d->next_gap_x = 9999;
    for (int i = 0; i < MAX_OBS; i++) {
        const obstacle_t *o = &G.obs[i];
        if (o->x + TRUNK_W >= FLY_X - HIT_R && o->x < d->next_gap_x) {
            d->next_gap_x = (int)o->x;
            d->next_gap_y = o->gap_y;
        }
    }
}
