// Glowfly: a one-button night-forest flyer for the Sony a6500 (and a PC host build for testing).
#ifndef GAME_H
#define GAME_H
#include <stdint.h>

#define SCR_W 320
#define SCR_H 240
#define GROUND_Y 216          // top of the forest floor
#define STEP_HZ 30            // game logic runs in fixed 1/30 s steps

// Pixels are 0x00RRGGBB.
void game_init(const char *save_dir);
void game_flap(void);                       // flap (same as KEY_OK; any thread)

// Buttons, as the game sees them. Out of the menu OK and UP flap, MENU opens the menu and the rest do
// nothing; in the menu they move, change and choose. NAV_UP moves up in the menu only.
enum { KEY_OK, KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_MENU, KEY_NAV_UP };
void game_key(int key);                     // any thread
void game_touch(int x, int y);              // a finger down at game coordinates (0..SCR_W, 0..SCR_H); any thread
int game_quit_requested(void);              // QUIT was chosen in the menu
void game_update(void);                     // advance one step
void game_render(uint32_t *fb);             // draw the current state into a SCR_W x SCR_H buffer
void game_shake(int *dx, int *dy);          // camera shake offset for the current frame
int game_profile(char *buf, int len);       // average ms per render section since the last call

// Debug view of the state, for the host autopilot.
typedef struct { int state; float y, vy; int next_gap_y, next_gap_x, score; } game_debug_t;
void game_debug(game_debug_t *d);

// Sounds (sound.c)
enum { SND_FLAP, SND_SCORE, SND_HIT, SND_FALL, SND_BEST, SND_COUNT };
void snd_init(void);
void snd_play(int id);
void snd_mix(int16_t *out, int frames);     // interleaved stereo, 48 kHz
void snd_set_volume(int sfx, int ambience); // 0..10 each

#endif
