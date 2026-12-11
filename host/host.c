// PC test harness: plays Glowfly with a simple autopilot, saves screenshots (PPM) and the mixed audio (WAV).
// usage: glowfly-host <outdir> [frames] [die_after_score]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../app/jni/game.h"

static uint32_t fb[SCR_W * SCR_H];

static void save_ppm(const char *dir, const char *name)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", SCR_W, SCR_H);
    for (int i = 0; i < SCR_W * SCR_H; i++) {
        unsigned char px[3] = { fb[i] >> 16, fb[i] >> 8, fb[i] };
        fwrite(px, 1, 3, f);
    }
    fclose(f);
}

static void wav_header(FILE *f, int frames)
{
    int bytes = frames * 4;
    fwrite("RIFF", 1, 4, f);
    int v = 36 + bytes; fwrite(&v, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f);
    v = 16; fwrite(&v, 4, 1, f);
    short s = 1; fwrite(&s, 2, 1, f);
    s = 2; fwrite(&s, 2, 1, f);
    v = 48000; fwrite(&v, 4, 1, f);
    v = 48000 * 4; fwrite(&v, 4, 1, f);
    s = 4; fwrite(&s, 2, 1, f);
    s = 16; fwrite(&s, 2, 1, f);
    fwrite("data", 1, 4, f);
    fwrite(&bytes, 4, 1, f);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    int frames = argc > 2 ? atoi(argv[2]) : 900;
    int die_after = argc > 3 ? atoi(argv[3]) : 6;
    game_init(dir);
    snd_init();

    char wavpath[512];
    snprintf(wavpath, sizeof wavpath, "%s/audio.wav", dir);
    FILE *wav = fopen(wavpath, "wb");
    wav_header(wav, frames * 1600);
    int peak = 0;
    double render_ns = 0;

    int last_state = -1, state_frame = 0, games = 0, menu_at = -1;
    for (int f = 0; f < frames; f++) {
        game_debug_t d;
        game_debug(&d);
        if (d.state != last_state) { last_state = d.state; state_frame = f; }
        // menu test, once, 100 frames into the first run: open, lower the crickets 3 steps by key and the
        // effects to 6 by a tap on the bar, then resume and flap to continue
        if (d.state == 1 && f - state_frame == 100 && menu_at < 0) { menu_at = f; game_key(KEY_MENU); }
        if (menu_at >= 0 && f - menu_at < 40) {
            int t = f - menu_at;
            if (t == 6) save_ppm(dir, "menu");
            if (t == 8) game_key(KEY_DOWN);
            if (t == 10 || t == 12 || t == 14) game_key(KEY_LEFT);
            if (t == 16) game_touch(166 + 5 * 7 + 3, 88);         // effects bar, 6th segment
            if (t == 18) save_ppm(dir, "menu2");
            if (t == 20) { game_key(KEY_DOWN); game_key(KEY_DOWN); }   // -> RESUME (selection is EFFECTS)
            if (t == 22) game_key(KEY_OK);
            if (t == 28) save_ppm(dir, "hold");
            if (t == 30) game_flap();
            goto step;
        }
        // autopilot: wait on the title, fly towards the next gap, then give up after a few points
        if (d.state == 0 && f - state_frame == 45) game_flap();
        if (d.state == 1 && d.score < die_after && d.y > d.next_gap_y + 4 && d.vy > -1) game_flap();
        if (d.state == 3 && f - state_frame == 40 && games++ < 1) game_flap();
    step:
        game_update();

        struct timespec a, b;
        clock_gettime(CLOCK_MONOTONIC, &a);
        game_render(fb);
        clock_gettime(CLOCK_MONOTONIC, &b);
        render_ns += (b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec);

        game_debug(&d);
        char name[64];
        if (f == 20) save_ppm(dir, "title");
        if (d.state == 1 && f - state_frame == 60) save_ppm(dir, "play1");
        if (d.state == 1 && f - state_frame == 200) save_ppm(dir, "play2");
        if (d.state == 2 && f - state_frame == 1) save_ppm(dir, "hit");
        if (d.state == 3 && f - state_frame == 30) { snprintf(name, sizeof name, "over%d", games); save_ppm(dir, name); }
        if (d.state == 0 && games == 1 && f - state_frame == 10) save_ppm(dir, "ready");

        int16_t audio[1600 * 2];
        snd_mix(audio, 1600);
        for (int i = 0; i < 3200; i++) { int v = abs(audio[i]); if (v > peak) peak = v; }
        fwrite(audio, sizeof audio, 1, wav);
    }
    fclose(wav);
    game_debug_t d;
    game_debug(&d);
    printf("frames=%d final_state=%d score=%d audio_peak=%d render=%.2f ms/frame (host)\n",
           frames, d.state, d.score, peak, render_ns / frames / 1e6);
    char sp[600];
    snprintf(sp, sizeof sp, "%s/settings.txt", dir);
    FILE *sf = fopen(sp, "r");
    if (sf) { char line[64] = ""; if (fgets(line, sizeof line, sf)) printf("settings.txt: %s", line); fclose(sf); }
    return 0;
}
