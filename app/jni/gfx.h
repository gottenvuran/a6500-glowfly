// Small software drawing helpers on 0x00RRGGBB buffers of SCR_W x SCR_H.
#ifndef GFX_H
#define GFX_H
#include <stdint.h>
#include "game.h"

#define RGB(r, g, b) ((uint32_t)(((r) << 16) | ((g) << 8) | (b)))
#define R_(c) (((c) >> 16) & 0xff)
#define G_(c) (((c) >> 8) & 0xff)
#define B_(c) ((c) & 0xff)

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void gfx_rect(uint32_t *fb, int x, int y, int w, int h, uint32_t c);
void gfx_blend_rect(uint32_t *fb, int x, int y, int w, int h, uint32_t c, int a256);
void gfx_blend(uint32_t *fb, int x, int y, uint32_t c, int a256);
void gfx_add(uint32_t *fb, int x, int y, int r, int g, int b);
void gfx_ellipse(uint32_t *fb, int cx, int cy, int rx, int ry, uint32_t c);
// Additive radial glow: colour * strength256 at the centre, smooth falloff to 0 at radius.
void gfx_glow(uint32_t *fb, int cx, int cy, int radius, int r, int g, int b, int strength256);
// Light pass: brighten what is already drawn around (cx, cy) as if lit by a warm lamp.
void gfx_light(uint32_t *fb, int cx, int cy, int radius, int boost256, int warm256);

// 5x7 pixel font, upper case, digits and a little punctuation. Returns the text width in pixels.
int gfx_text_width(const char *s, int scale);
void gfx_text(uint32_t *fb, int x, int y, const char *s, int scale, uint32_t c, uint32_t outline);
void gfx_text_centered(uint32_t *fb, int cy, const char *s, int scale, uint32_t c, uint32_t outline);

#endif
