#include "gfx.h"

void gfx_rect(uint32_t *fb, int x, int y, int w, int h, uint32_t c)
{
    int x0 = clampi(x, 0, SCR_W), x1 = clampi(x + w, 0, SCR_W);
    int y0 = clampi(y, 0, SCR_H), y1 = clampi(y + h, 0, SCR_H);
    for (int yy = y0; yy < y1; yy++)
        for (int xx = x0; xx < x1; xx++) fb[yy * SCR_W + xx] = c;
}

static inline uint32_t mix(uint32_t d, uint32_t c, int a)
{
    int r = R_(d) + (((int)R_(c) - (int)R_(d)) * a >> 8);
    int g = G_(d) + (((int)G_(c) - (int)G_(d)) * a >> 8);
    int b = B_(d) + (((int)B_(c) - (int)B_(d)) * a >> 8);
    return RGB(r, g, b);
}

void gfx_blend(uint32_t *fb, int x, int y, uint32_t c, int a256)
{
    if ((unsigned)x >= SCR_W || (unsigned)y >= SCR_H) return;
    uint32_t *p = &fb[y * SCR_W + x];
    *p = mix(*p, c, a256);
}

void gfx_blend_rect(uint32_t *fb, int x, int y, int w, int h, uint32_t c, int a256)
{
    int x0 = clampi(x, 0, SCR_W), x1 = clampi(x + w, 0, SCR_W);
    int y0 = clampi(y, 0, SCR_H), y1 = clampi(y + h, 0, SCR_H);
    for (int yy = y0; yy < y1; yy++)
        for (int xx = x0; xx < x1; xx++) fb[yy * SCR_W + xx] = mix(fb[yy * SCR_W + xx], c, a256);
}

void gfx_add(uint32_t *fb, int x, int y, int r, int g, int b)
{
    if ((unsigned)x >= SCR_W || (unsigned)y >= SCR_H) return;
    uint32_t *p = &fb[y * SCR_W + x];
    int rr = R_(*p) + r, gg = G_(*p) + g, bb = B_(*p) + b;
    *p = RGB(rr > 255 ? 255 : rr, gg > 255 ? 255 : gg, bb > 255 ? 255 : bb);
}

void gfx_ellipse(uint32_t *fb, int cx, int cy, int rx, int ry, uint32_t c)
{
    if (rx <= 0 || ry <= 0) return;
    for (int y = -ry; y <= ry; y++) {
        int yy = cy + y;
        if ((unsigned)yy >= SCR_H) continue;
        for (int x = -rx; x <= rx; x++) {
            // inside if x^2/rx^2 + y^2/ry^2 <= 1 (with a little slack so small shapes look round)
            if (x * x * ry * ry + y * y * rx * rx <= rx * rx * ry * ry + (rx * ry)) {
                int xx = cx + x;
                if ((unsigned)xx < SCR_W) fb[yy * SCR_W + xx] = c;
            }
        }
    }
}

void gfx_glow(uint32_t *fb, int cx, int cy, int radius, int r, int g, int b, int strength256)
{
    int r2 = radius * radius;
    if (r2 <= 0) return;
    const int inv = (256 << 16) / r2;   // one division here: the Cortex-A5 has no hardware divide
    for (int y = -radius; y <= radius; y++) {
        int yy = cy + y;
        if ((unsigned)yy >= SCR_H) continue;
        uint32_t *row = fb + yy * SCR_W;
        for (int x = -radius; x <= radius; x++) {
            int xx = cx + x, d2 = x * x + y * y;
            if ((unsigned)xx >= SCR_W || d2 >= r2) continue;
            int f = (r2 - d2) * inv >> 16;           // 256 at centre .. 0 at the edge
            f = (f * f >> 8) * strength256 >> 8;     // squared: soft edge
            uint32_t p = row[xx];
            int rr = R_(p) + (r * f >> 8), gg = G_(p) + (g * f >> 8), bb = B_(p) + (b * f >> 8);
            row[xx] = RGB(rr > 255 ? 255 : rr, gg > 255 ? 255 : gg, bb > 255 ? 255 : bb);
        }
    }
}

void gfx_light(uint32_t *fb, int cx, int cy, int radius, int boost256, int warm256)
{
    int r2 = radius * radius;
    if (r2 <= 0) return;
    const int inv = (256 << 16) / r2;   // one division here: the Cortex-A5 has no hardware divide
    for (int y = -radius; y <= radius; y++) {
        int yy = cy + y;
        if ((unsigned)yy >= SCR_H) continue;
        uint32_t *row = fb + yy * SCR_W;
        for (int x = -radius; x <= radius; x++) {
            int xx = cx + x, d2 = x * x + y * y;
            if ((unsigned)xx >= SCR_W || d2 >= r2) continue;
            int f = (r2 - d2) * inv >> 16;
            f = f * f >> 8;
            uint32_t p = row[xx];
            int pr = R_(p), pg = G_(p), pb = B_(p);
            int k = boost256 * f >> 8;                           // multiplicative: lit surfaces
            int w = warm256 * f >> 8;                            // additive: glow in the air
            // warm tint: more red/green than blue
            int rr = pr + (pr * k * 5 >> 10) + (255 * w >> 8);
            int gg = pg + (pg * k * 9 >> 11) + (225 * w >> 8);
            int bb = pb + (pb * k >> 9) + (110 * w >> 8);
            row[xx] = RGB(rr > 255 ? 255 : rr, gg > 255 ? 255 : gg, bb > 255 ? 255 : bb);
        }
    }
}

// ---- 5x7 font: rows top to bottom, bit 4 = leftmost column ----
static const uint8_t FONT_DIGITS[10][7] = {
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
};
static const uint8_t FONT_LETTERS[26][7] = {
    {0x0E,0x11,0x11,0x11,0x1F,0x11,0x11}, {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, {0x11,0x11,0x19,0x15,0x13,0x11,0x11},
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
    {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
    {0x11,0x11,0x11,0x0A,0x04,0x04,0x04}, {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
};
static const uint8_t GLYPH_BANG[7]  = {0x04,0x04,0x04,0x04,0x04,0x00,0x04};
static const uint8_t GLYPH_COLON[7] = {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00};
static const uint8_t GLYPH_DASH[7]  = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00};
static const uint8_t GLYPH_DOT[7]   = {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C};
static const uint8_t GLYPH_PLUS[7]  = {0x00,0x04,0x04,0x1F,0x04,0x04,0x00};

static const uint8_t *glyph(char ch)
{
    if (ch >= '0' && ch <= '9') return FONT_DIGITS[ch - '0'];
    if (ch >= 'a' && ch <= 'z') ch -= 32;
    if (ch >= 'A' && ch <= 'Z') return FONT_LETTERS[ch - 'A'];
    if (ch == '!') return GLYPH_BANG;
    if (ch == ':') return GLYPH_COLON;
    if (ch == '-') return GLYPH_DASH;
    if (ch == '.') return GLYPH_DOT;
    if (ch == '+') return GLYPH_PLUS;
    return 0;   // space and unknown
}

int gfx_text_width(const char *s, int scale)
{
    int n = 0;
    for (; *s; s++) n++;
    return n ? (n * 6 - 1) * scale : 0;
}

// Fills a scale x scale square per set bit of a mask (rows of up to 16 bits, bit 15 = leftmost).
static void draw_mask(uint32_t *fb, int x, int y, const uint16_t *mask, int rows, int cols, int scale, uint32_t c)
{
    for (int row = 0; row < rows; row++) {
        uint16_t m = mask[row];
        if (!m) continue;
        for (int col = 0; col < cols; col++) {
            if (!(m & (0x8000 >> col))) continue;
            int x0 = x + col * scale, y0 = y + row * scale;
            if (x0 < 0 || y0 < 0 || x0 + scale > SCR_W || y0 + scale > SCR_H) {   // clipped edge case
                gfx_rect(fb, x0, y0, scale, scale, c);
                continue;
            }
            uint32_t *p = fb + y0 * SCR_W + x0;
            for (int yy = 0; yy < scale; yy++, p += SCR_W)
                for (int xx = 0; xx < scale; xx++) p[xx] = c;
        }
    }
}

// Text in two passes: the outline is the glyph mask grown by one cell in every direction (a 7x9 mask),
// drawn first in the outline colour, then the glyph itself.
void gfx_text(uint32_t *fb, int x, int y, const char *s, int scale, uint32_t c, uint32_t outline)
{
    for (; *s; s++, x += 6 * scale) {
        const uint8_t *g = glyph(*s);
        if (!g) continue;
        uint16_t m[7], o[9];
        for (int r = 0; r < 7; r++) m[r] = (uint16_t)(g[r] << 11);     // 5 bits -> bits 15..11
        if (outline != c) {
            for (int r = 0; r < 9; r++) o[r] = 0;
            for (int r = 0; r < 7; r++) {
                uint16_t w = (uint16_t)(m[r] >> 1);                      // shifted one cell right in the 7-wide box
                uint16_t grow = (uint16_t)(w | w << 1 | w >> 1);
                o[r] |= grow; o[r + 1] |= grow; o[r + 2] |= grow;
            }
            draw_mask(fb, x - scale, y - scale, o, 9, 7, scale, outline);
        }
        draw_mask(fb, x, y, m, 7, 5, scale, c);
    }
}

void gfx_text_centered(uint32_t *fb, int cy, const char *s, int scale, uint32_t c, uint32_t outline)
{
    gfx_text(fb, (SCR_W - gfx_text_width(s, scale)) / 2, cy - 7 * scale / 2, s, scale, c, outline);
}
