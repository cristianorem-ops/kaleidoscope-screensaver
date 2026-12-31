/*
 * kaleidoscope_core.h — Shared kaleidoscope math, scenes, palettes, and glyphs
 *
 * Used by both kaleidoscope-screensaver (ANSI terminal CLI) and
 * kaleidoscope-wayland (native Wayland wlr-layer-shell multi-monitor overlay).
 */

#ifndef KALEIDOSCOPE_CORE_H
#define KALEIDOSCOPE_CORE_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ---- Glyph modes ---- */
typedef enum {
    GLYPH_AUTO = 0,    /* Cycles across mixed / squares / letters / numbers per scene */
    GLYPH_MIXED,       /* Squares + numbers + letters layered across kaleidoscope facets */
    GLYPH_SQUARES,     /* Crisp monospace squares & shaded blocks */
    GLYPH_LETTERS,     /* Luminous ASCII letters */
    GLYPH_NUMBERS,     /* Shimmering numeric mandala */
    GLYPH_ASCII        /* Strict 7-bit printable ASCII only */
} GlyphMode;

static const char *GLYPH_MODE_NAMES[] = {
    "auto", "mixed", "squares", "letters", "numbers", "ascii"
};

/* ---- Unified flat glyph table (all verified wcwidth == 1) ---- */
/*
 * Indices:
 *   0         : ' ' (space)
 *   1..26     : 'A'..'Z'
 *   27..52    : 'a'..'z'
 *   53..62    : '0'..'9'
 *   63..71    : squares & blocks: · ▫ ▪ □ ░ ▒ ▓ ■ █
 *   72..80    : ASCII symbols: . : - = + * # % @
 */
#define KS_GLYPH_SPACE       0
#define KS_GLYPH_UPPER_BASE  1
#define KS_GLYPH_LOWER_BASE  27
#define KS_GLYPH_DIGIT_BASE  53
#define KS_GLYPH_SQUARE_BASE 63
#define KS_GLYPH_SQUARE_CNT  9
#define KS_GLYPH_ASCII_BASE  72
#define KS_GLYPH_ASCII_CNT   9
#define KS_GLYPH_COUNT       81

static const char *KS_GLYPHS[KS_GLYPH_COUNT] = {
    " ",
    "A","B","C","D","E","F","G","H","I","J","K","L","M",
    "N","O","P","Q","R","S","T","U","V","W","X","Y","Z",
    "a","b","c","d","e","f","g","h","i","j","k","l","m",
    "n","o","p","q","r","s","t","u","v","w","x","y","z",
    "0","1","2","3","4","5","6","7","8","9",
    "\xc2\xb7", "\xe2\x96\xab", "\xe2\x96\xaa", "\xe2\x96\xa1",
    "\xe2\x96\x91", "\xe2\x96\x92", "\xe2\x96\x93", "\xe2\x96\xa0", "\xe2\x96\x88",
    ".", ":", "-", "=", "+", "*", "#", "%", "@"
};

/* ---- Vibrant HSV + Palette Color System ---- */
typedef struct {
    const char *name;
    double hue_start;
    double hue_span;
    double sat_min;
    double sat_max;
} Palette;

static const Palette PALETTES[] = {
    {"prism",  0.00, 1.00, 0.88, 1.00},
    {"neon",   0.78, 0.72, 0.92, 1.00},
    {"aurora", 0.35, 0.55, 0.85, 1.00},
    {"solar",  0.94, 0.36, 0.90, 1.00},
    {"ocean",  0.46, 0.42, 0.84, 1.00},
    {"candy",  0.05, 0.95, 0.68, 0.90},
};
#define NUM_PALETTES ((int)(sizeof(PALETTES) / sizeof(PALETTES[0])))

/* ---- Kaleidoscope scenes (smoothly morphed over time) ---- */
typedef struct {
    const char *name;
    int fold;
    int palette_idx;
    GlyphMode glyph_mode;
    double w_stained;
    double w_rosette;
    double w_star;
    double w_mandala;
    double freq_scale;
    double rot_speed;
    double twist_amp;
} Scene;

static const Scene SCENES[] = {
    {"Prism Mandala",      8,  0, GLYPH_MIXED,   0.45, 0.40, 0.15, 0.00, 1.00,  0.075, 0.11},
    {"Neon Square Mosaic", 6,  1, GLYPH_SQUARES, 0.60, 0.00, 0.40, 0.00, 1.08, -0.065, 0.07},
    {"Numeric Vortex",     10, 2, GLYPH_NUMBERS, 0.15, 0.35, 0.00, 0.50, 1.02,  0.085, 0.14},
    {"Cipher Rose",        12, 3, GLYPH_LETTERS, 0.20, 0.55, 0.25, 0.00, 0.96, -0.070, 0.09},
    {"Crystal Matrix",     8,  4, GLYPH_MIXED,   0.30, 0.15, 0.55, 0.00, 1.12,  0.060, 0.11},
    {"Arcade Prism",       6,  5, GLYPH_SQUARES, 0.25, 0.35, 0.00, 0.40, 1.05, -0.080, 0.10},
};
#define NUM_SCENES ((int)(sizeof(SCENES) / sizeof(SCENES[0])))

static const int FOLD_OPTIONS[] = {4, 6, 8, 10, 12, 16};
#define NUM_FOLD_OPTIONS ((int)(sizeof(FOLD_OPTIONS) / sizeof(FOLD_OPTIONS[0])))

static inline double ks_clamp01(double x) {
    if (x < 0.0) return 0.0;
    if (x > 1.0) return 1.0;
    return x;
}

static inline double ks_smoothstep(double edge0, double edge1, double x) {
    double t = ks_clamp01((x - edge0) / (edge1 - edge0));
    return t * t * (3.0 - 2.0 * t);
}

static inline double ks_lerp(double a, double b, double t) {
    return a + (b - a) * t;
}

static inline int ks_parse_palette(const char *s) {
    if (strcmp(s, "auto") == 0) return -1;
    for (int i = 0; i < NUM_PALETTES; i++) {
        if (strcmp(s, PALETTES[i].name) == 0) return i;
    }
    return -2;
}

static inline int ks_parse_glyph_mode(const char *s) {
    for (int i = 0; i <= GLYPH_ASCII; i++) {
        if (strcmp(s, GLYPH_MODE_NAMES[i]) == 0) return i;
    }
    return -1;
}

static inline void ks_hsv_to_rgb(double h, double s, double v, uint8_t *r, uint8_t *g, uint8_t *b) {
    h = h - floor(h);
    double hh = h * 6.0;
    int sector = (int)hh;
    double f = hh - (double)sector;
    double p = v * (1.0 - s);
    double q = v * (1.0 - s * f);
    double t = v * (1.0 - s * (1.0 - f));
    double rf, gf, bf;
    switch (sector % 6) {
        case 0: rf = v; gf = t; bf = p; break;
        case 1: rf = q; gf = v; bf = p; break;
        case 2: rf = p; gf = v; bf = t; break;
        case 3: rf = p; gf = q; bf = v; break;
        case 4: rf = t; gf = p; bf = v; break;
        default: rf = v; gf = p; bf = q; break;
    }
    *r = (uint8_t)(ks_clamp01(rf) * 255.0 + 0.5);
    *g = (uint8_t)(ks_clamp01(gf) * 255.0 + 0.5);
    *b = (uint8_t)(ks_clamp01(bf) * 255.0 + 0.5);
}

static inline void ks_sample_color(
    const Palette *p0,
    const Palette *p1,
    double blend,
    double pos,
    double lum,
    uint8_t *out_r,
    uint8_t *out_g,
    uint8_t *out_b
) {
    double h_start = ks_lerp(p0->hue_start, p1->hue_start, blend);
    double h_span  = ks_lerp(p0->hue_span,  p1->hue_span,  blend);
    double s_min   = ks_lerp(p0->sat_min,   p1->sat_min,   blend);
    double s_max   = ks_lerp(p0->sat_max,   p1->sat_max,   blend);

    double cycle = pos - floor(pos);
    double sweep = (h_span >= 0.98) ? cycle : (1.0 - fabs(2.0 * cycle - 1.0));
    double hue = h_start + sweep * h_span;

    double sat = ks_lerp(s_max, s_min, ks_smoothstep(0.70, 1.0, lum));
    if (lum > 0.90) {
        sat *= ks_lerp(1.0, 0.45, (lum - 0.90) / 0.10);
    }

    double val = 0.56 + 0.44 * pow(ks_clamp01(lum), 0.70);

    double h_wrap = hue - floor(hue);
    double blue_dist = fabs(h_wrap - 0.66);
    if (blue_dist < 0.12) {
        double boost = 1.0 - (blue_dist / 0.12);
        sat *= (1.0 - 0.18 * boost);
        val = ks_clamp01(val + 0.18 * boost);
    }

    ks_hsv_to_rgb(hue, sat, val, out_r, out_g, out_b);
}

/* Precomputed per-frame state shared across every cell of a frame */
typedef struct {
    int fold;
    double sector;
    double half_sector;
    double inv_half_sector;
    double w_stained;
    double w_rosette;
    double w_star;
    double w_mandala;
    double sector1;
    double half_sector1;
    double inv_half_sector1;
    double w1_stained;
    double w1_rosette;
    double w1_star;
    double w1_mandala;
    double blend;
    bool crossfading;
    const Palette *pal0;
    const Palette *pal1;
    double pal_blend;
    const Scene *scene0;
    GlyphMode active_glyph;
    GlyphMode glyph1;
    double cx;
    double cy;
    double aspect;
    double inv_zoom;
    double rot;
    double twist_wave;
    double t;
    double t1, t2, t3, t4;
    double t_hue;
    double t_shimmer;
} FrameParams;

#define KS_SCENE_BLEND_START 0.72

/* Exact C1-continuous integral of rot_speed(scene_time) so scene transitions never spike spin */
static inline double ks_integrated_rot(double scene_time, int scene_offset, double scene_duration) {
    if (scene_duration <= 0.0) return 0.0;

    const double blend_start = KS_SCENE_BLEND_START;
    const double blend_len = 1.0 - blend_start;
    const double w_cur = blend_start + 0.5 * blend_len;
    const double w_nxt = 0.5 * blend_len;

    double scene_pos = scene_time / scene_duration;
    long long full_scenes = (long long)floor(scene_pos);
    double frac = scene_pos - (double)full_scenes;

    double cycle_sum = 0.0;
    for (int i = 0; i < NUM_SCENES; i++) {
        int next_i = (i + 1) % NUM_SCENES;
        cycle_sum += w_cur * SCENES[i].rot_speed + w_nxt * SCENES[next_i].rot_speed;
    }

    long long cycles = full_scenes / NUM_SCENES;
    long long rem = full_scenes % NUM_SCENES;
    if (rem < 0) {
        rem += NUM_SCENES;
        cycles -= 1;
    }

    double accum = (double)cycles * cycle_sum;
    for (long long k = 0; k < rem; k++) {
        int idx0 = (int)((k + scene_offset) % NUM_SCENES);
        if (idx0 < 0) idx0 += NUM_SCENES;
        int idx1 = (idx0 + 1) % NUM_SCENES;
        accum += w_cur * SCENES[idx0].rot_speed + w_nxt * SCENES[idx1].rot_speed;
    }

    int cur0 = (int)((rem + scene_offset) % NUM_SCENES);
    if (cur0 < 0) cur0 += NUM_SCENES;
    int cur1 = (cur0 + 1) % NUM_SCENES;
    double r0 = SCENES[cur0].rot_speed;
    double r1 = SCENES[cur1].rot_speed;

    if (frac <= blend_start) {
        accum += frac * r0;
    } else {
        double u = (frac - blend_start) / blend_len;
        /* Integral of smoothstep(0, 1, x) = 3x^2 - 2x^3 from 0 to u is u^3 - 0.5*u^4 */
        double int_blend = u * u * u * (1.0 - 0.5 * u);
        accum += blend_start * r0 + blend_len * (u * r0 + int_blend * (r1 - r0));
    }

    return accum * scene_duration;
}

static inline void ks_prepare_frame(
    FrameParams *fp,
    int cols,
    int rows,
    double aspect,
    double t,
    double scene_time,
    int scene_offset,
    double scene_duration,
    int pinned_fold,
    int pinned_palette,
    GlyphMode glyph_mode
) {
    double scene_pos = scene_time / scene_duration;
    int idx0 = ((int)floor(scene_pos) + scene_offset) % NUM_SCENES;
    if (idx0 < 0) idx0 += NUM_SCENES;
    int idx1 = (idx0 + 1) % NUM_SCENES;
    double frac = scene_pos - floor(scene_pos);
    double blend = ks_smoothstep(KS_SCENE_BLEND_START, 1.0, frac);

    const Scene *s0 = &SCENES[idx0];
    const Scene *s1 = &SCENES[idx1];
    fp->scene0 = s0;

    int fold0 = pinned_fold > 0 ? pinned_fold : s0->fold;
    int fold1 = pinned_fold > 0 ? pinned_fold : s1->fold;
    fp->fold = (blend < 0.5) ? fold0 : fold1;
    fp->blend = blend;
    fp->crossfading = (blend > 0.0);

    fp->sector = (2.0 * M_PI) / (double)fold0;
    fp->half_sector = fp->sector * 0.5;
    fp->inv_half_sector = 1.0 / fp->half_sector;

    fp->sector1 = (2.0 * M_PI) / (double)fold1;
    fp->half_sector1 = fp->sector1 * 0.5;
    fp->inv_half_sector1 = 1.0 / fp->half_sector1;

    fp->w_stained = s0->w_stained;
    fp->w_rosette = s0->w_rosette;
    fp->w_star    = s0->w_star;
    fp->w_mandala = s0->w_mandala;

    fp->w1_stained = s1->w_stained;
    fp->w1_rosette = s1->w_rosette;
    fp->w1_star    = s1->w_star;
    fp->w1_mandala = s1->w_mandala;

    double freq      = ks_lerp(s0->freq_scale, s1->freq_scale, blend);
    double twist_amp = ks_lerp(s0->twist_amp,  s1->twist_amp,  blend);

    fp->pal0 = &PALETTES[pinned_palette >= 0 ? pinned_palette : s0->palette_idx];
    fp->pal1 = &PALETTES[pinned_palette >= 0 ? pinned_palette : s1->palette_idx];
    fp->pal_blend = (pinned_palette >= 0) ? 0.0 : blend;

    fp->active_glyph = (glyph_mode == GLYPH_AUTO) ? s0->glyph_mode : glyph_mode;
    fp->glyph1       = (glyph_mode == GLYPH_AUTO) ? s1->glyph_mode : glyph_mode;

    fp->cx = ((double)cols - 1.0) * 0.5;
    fp->cy = ((double)rows - 1.0) * 0.5;
    fp->aspect = aspect;

    double min_dim = ((double)cols < (double)rows * aspect)
                         ? (double)cols
                         : (double)rows * aspect;
    if (min_dim < 4.0) min_dim = 4.0;

    double zoom = (0.44 + 0.05 * sin(t * 0.14)) * min_dim / freq;
    fp->inv_zoom = 1.0 / zoom;

    fp->rot = ks_integrated_rot(scene_time, scene_offset, scene_duration) + 0.18 * sin(t * 0.11);
    fp->twist_wave = twist_amp * sin(t * 0.16);

    fp->t = t;
    fp->t1 = t * 0.68;
    fp->t2 = t * 0.52;
    fp->t3 = t * 0.86;
    fp->t4 = t * 0.38;
    fp->t_hue = t * 0.072;
    fp->t_shimmer = t * 1.35;
}

typedef struct {
    double energy;
    double combined;
    double a_norm;
    double u;
    double v;
    double seam;
} LayerSample;

static inline void ks_eval_layer(
    const FrameParams *fp,
    double r,
    double theta,
    double core,
    double sector,
    double half_sector,
    double inv_half_sector,
    double w_stained,
    double w_rosette,
    double w_star,
    double w_mandala,
    LayerSample *out
) {
    double a = fmod(theta, sector);
    if (a < 0.0) a += sector;
    if (a > half_sector) a = sector - a;

    double a_norm = a * inv_half_sector;
    double u = r * cos(a);
    double v = r * sin(a);

    double sg1 = sin(u * 5.2 + fp->t1) * cos(v * 5.2 - fp->t2);
    double sg2 = cos((u + v) * 4.4 - fp->t3) * cos((u - v) * 4.4 + fp->t4);
    double f_stained = ks_clamp01(fabs(sg1 + 0.75 * sg2) * 0.88);

    double petal_r = r * 5.8 - fp->t3 + 1.15 * cos(a_norm * M_PI * 2.0 + fp->t4);
    double petal_w = 0.5 + 0.5 * sin(petal_r);
    double petal_edge = 1.0 - fabs(sin(r * 3.4 + a_norm * M_PI * 2.0 - fp->t2));
    double f_rosette = ks_clamp01(pow(petal_w, 1.45) * 0.70 + pow(petal_edge, 2.4) * 0.56);

    double d1 = fabs(sin((u * 4.2 + v * 2.8) + fp->t1));
    double d2 = fabs(sin((u * 2.8 - v * 4.2) - fp->t2));
    double star_ridge = 1.0 - fabs(d1 - d2);
    double f_star = ks_clamp01(pow(star_ridge, 2.2) * 0.80 + (1.0 - d1 * d2) * 0.30);

    double ring_wave = sin(r * 6.4 - fp->t3 + 1.4 * sin(a_norm * M_PI * 2.0 + r * 2.2 - fp->t4));
    double spoke_wave = cos(a_norm * M_PI * 4.0 + r * 3.2 - fp->t1);
    double f_mandala = ks_clamp01(pow(0.5 + 0.5 * ring_wave, 1.55) * 0.72 +
                                  pow(0.5 + 0.5 * spoke_wave, 2.4) * 0.44);

    double combined =
        w_stained * f_stained +
        w_rosette * f_rosette +
        w_star    * f_star +
        w_mandala * f_mandala;

    double seam = exp(-fabs(a_norm - 0.0) * 18.0) + exp(-fabs(a_norm - 1.0) * 18.0);
    double seam_gleam = 0.28 * seam * pow(0.5 + 0.5 * sin(r * 7.5 - fp->t3), 2.0);

    out->energy = ks_clamp01((combined - 0.16) * 1.28 + core + seam_gleam);
    out->combined = combined;
    out->a_norm = a_norm;
    out->u = u;
    out->v = v;
    out->seam = seam;
}

static inline int ks_pick_glyph(
    GlyphMode mode,
    double norm_e,
    double r,
    double u,
    double v,
    double a_norm,
    double combined,
    double seam,
    double t_shimmer
) {
    if (mode == GLYPH_SQUARES) {
        int idx = (int)(norm_e * (double)(KS_GLYPH_SQUARE_CNT - 1) + 0.5);
        if (idx < 1) idx = 1;
        if (idx >= KS_GLYPH_SQUARE_CNT) idx = KS_GLYPH_SQUARE_CNT - 1;
        return KS_GLYPH_SQUARE_BASE + idx;
    } else if (mode == GLYPH_NUMBERS) {
        double dphase = fabs(r * 4.2 + a_norm * 5.0 + combined * 4.0 - t_shimmer * 0.45);
        int d = ((int)floor(dphase * 2.0) + (int)(norm_e * 9.0)) % 10;
        return KS_GLYPH_DIGIT_BASE + d;
    } else if (mode == GLYPH_LETTERS) {
        double lphase = fabs(u * 3.8 + v * 3.8 + r * 2.8 + t_shimmer * 0.35);
        int li = (int)floor(lphase * 3.0) % 26;
        return (norm_e < 0.24) ? (KS_GLYPH_LOWER_BASE + li) : (KS_GLYPH_UPPER_BASE + li);
    } else if (mode == GLYPH_ASCII) {
        int band = (int)floor(fabs(r * 3.2 + combined * 2.4)) % 3;
        if (norm_e > 0.66 && band == 0) {
            int li = (int)floor(fabs(u * 4.0 + v * 4.0 + t_shimmer * 0.4)) % 26;
            return KS_GLYPH_UPPER_BASE + li;
        } else if (norm_e > 0.36 && band == 1) {
            int d = (int)floor(fabs(r * 5.0 + a_norm * 6.0 - t_shimmer * 0.5)) % 10;
            return KS_GLYPH_DIGIT_BASE + d;
        } else {
            int idx = (int)(norm_e * (double)(KS_GLYPH_ASCII_CNT - 1) + 0.5);
            if (idx < 1) idx = 1;
            if (idx >= KS_GLYPH_ASCII_CNT) idx = KS_GLYPH_ASCII_CNT - 1;
            return KS_GLYPH_ASCII_BASE + idx;
        }
    } else {
        /* GLYPH_MIXED: squares + numbers + uppercase letters */
        int facet = (int)floor(fabs(r * 3.0 + a_norm * 2.4 + combined * 1.8)) % 3;
        if (seam > 0.42 && norm_e > 0.35) {
            int li = (int)floor(fabs(r * 6.0 + t_shimmer * 0.4)) % 26;
            return KS_GLYPH_UPPER_BASE + li;
        } else if (facet == 0 || norm_e > 0.78) {
            int idx = (int)(norm_e * (double)(KS_GLYPH_SQUARE_CNT - 1) + 0.5);
            if (idx < 1) idx = 1;
            if (idx >= KS_GLYPH_SQUARE_CNT) idx = KS_GLYPH_SQUARE_CNT - 1;
            return KS_GLYPH_SQUARE_BASE + idx;
        } else if (facet == 1) {
            int d = (int)floor(fabs(r * 4.8 + a_norm * 5.0 + combined * 3.0 - t_shimmer * 0.45)) % 10;
            return KS_GLYPH_DIGIT_BASE + d;
        } else {
            int li = (int)floor(fabs(u * 4.0 + v * 4.0 + r * 2.0 + t_shimmer * 0.35)) % 26;
            return KS_GLYPH_UPPER_BASE + li;
        }
    }
}

/* Evaluate one kaleidoscope cell; returns glyph index (0 == space) + RGB color */
static inline int ks_eval_cell(
    const FrameParams *fp,
    double nx,
    double ny,
    double ny2,
    uint8_t *out_r,
    uint8_t *out_g,
    uint8_t *out_b
) {
    double r = sqrt(nx * nx + ny2);
    double theta = atan2(ny, nx) + fp->rot + fp->twist_wave * r;
    double core = 0.38 * exp(-r * r * 5.5) * (0.65 + 0.35 * cos(fp->t * 1.1));

    LayerSample s0;
    ks_eval_layer(
        fp, r, theta, core,
        fp->sector, fp->half_sector, fp->inv_half_sector,
        fp->w_stained, fp->w_rosette, fp->w_star, fp->w_mandala,
        &s0
    );

    const double cutoff = 0.22;
    const double inv_span = 1.0 / (1.0 - cutoff);

    if (!fp->crossfading) {
        if (s0.energy < cutoff) return KS_GLYPH_SPACE;
        double norm_e = ks_clamp01((s0.energy - cutoff) * inv_span);
        double hue_pos = 0.36 * r + 0.34 * norm_e + 0.24 * s0.a_norm + 0.18 * s0.combined + fp->t_hue;
        ks_sample_color(fp->pal0, fp->pal1, fp->pal_blend, hue_pos, norm_e, out_r, out_g, out_b);
        return ks_pick_glyph(
            fp->active_glyph, norm_e, r, s0.u, s0.v, s0.a_norm, s0.combined, s0.seam, fp->t_shimmer
        );
    }

    /* Continuous dual-layer crossfade between scenes: zero fade-to-black */
    LayerSample s1;
    ks_eval_layer(
        fp, r, theta, core,
        fp->sector1, fp->half_sector1, fp->inv_half_sector1,
        fp->w1_stained, fp->w1_rosette, fp->w1_star, fp->w1_mandala,
        &s1
    );

    double b = fp->blend;
    double energy = ks_clamp01(sqrt((1.0 - b) * s0.energy * s0.energy + b * s1.energy * s1.energy));
    if (energy < cutoff) return KS_GLYPH_SPACE;

    double norm_e = ks_clamp01((energy - cutoff) * inv_span);

    double hue0 = 0.36 * r + 0.34 * norm_e + 0.24 * s0.a_norm + 0.18 * s0.combined + fp->t_hue;
    double hue1 = 0.36 * r + 0.34 * norm_e + 0.24 * s1.a_norm + 0.18 * s1.combined + fp->t_hue;

    uint8_t r0, g0, b0, r1, g1, b1;
    ks_sample_color(fp->pal0, fp->pal0, 0.0, hue0, norm_e, &r0, &g0, &b0);
    ks_sample_color(fp->pal1, fp->pal1, 0.0, hue1, norm_e, &r1, &g1, &b1);

    double c0 = (1.0 - b) * (s0.energy + 0.08);
    double c1 = b * (s1.energy + 0.08);
    double ct = c1 / (c0 + c1);

    *out_r = (uint8_t)(ks_lerp((double)r0, (double)r1, ct) + 0.5);
    *out_g = (uint8_t)(ks_lerp((double)g0, (double)g1, ct) + 0.5);
    *out_b = (uint8_t)(ks_lerp((double)b0, (double)b1, ct) + 0.5);

    if (c1 > c0) {
        return ks_pick_glyph(
            fp->glyph1, norm_e, r, s1.u, s1.v, s1.a_norm, s1.combined, s1.seam, fp->t_shimmer
        );
    }
    return ks_pick_glyph(
        fp->active_glyph, norm_e, r, s0.u, s0.v, s0.a_norm, s0.combined, s0.seam, fp->t_shimmer
    );
}

#endif /* KALEIDOSCOPE_CORE_H */
