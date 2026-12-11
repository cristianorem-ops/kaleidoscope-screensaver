/*
 * kaleidoscope-screensaver — Colorful ASCII / CLI Kaleidoscope for Omarchy
 *
 * Pure ANSI 24-bit truecolor terminal renderer with dihedral (D_n) mirror
 * symmetry, smooth cosine rainbow palettes, and selectable glyph modes
 * (squares, letters, numbers, mixed, and strict 7-bit ASCII).
 *
 * Build: gcc -O3 -Wall -Wextra -o kaleidoscope-screensaver kaleidoscope.c -lm
 */

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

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
    GLYPH_ASCII        /* Strict 7-bit printable ASCII only (letters, numbers, #=+*:.) */
} GlyphMode;

static const char *GLYPH_MODE_NAMES[] = {
    "auto", "mixed", "squares", "letters", "numbers", "ascii"
};

/* ---- Vibrant HSV + Palette Color System ---- */
typedef struct {
    const char *name;
    double hue_start;   /* Base hue [0, 1) */
    double hue_span;    /* How much of the color wheel to sweep */
    double sat_min;     /* Minimum saturation [0, 1] */
    double sat_max;     /* Maximum saturation [0, 1] */
} Palette;

static const Palette PALETTES[] = {
    {"prism",  0.00, 1.00, 0.88, 1.00}, /* Full electric rainbow spectrum */
    {"neon",   0.78, 0.72, 0.92, 1.00}, /* Hot magenta -> violet -> electric cyan -> lime */
    {"aurora", 0.35, 0.55, 0.85, 1.00}, /* Emerald -> turquoise -> sapphire -> vivid magenta */
    {"solar",  0.94, 0.36, 0.90, 1.00}, /* Ruby -> coral -> tangerine -> molten gold -> lime */
    {"ocean",  0.46, 0.42, 0.84, 1.00}, /* Aqua -> cyan -> cobalt -> electric violet -> pink */
    {"candy",  0.05, 0.95, 0.68, 0.90}, /* Vivid pastel-bright rainbow */
};
#define NUM_PALETTES ((int)(sizeof(PALETTES) / sizeof(PALETTES[0])))

/* ---- Kaleidoscope scenes (smoothly morphed over time) ---- */
typedef struct {
    const char *name;
    int fold;           /* Dihedral symmetry order N (2N mirror axes) */
    int palette_idx;
    GlyphMode glyph_mode;
    double w_stained;   /* Stained-glass geometric crystal facets */
    double w_rosette;   /* Floral kaleidoscope rosette petals */
    double w_star;      /* Sharp diamond starburst lattice */
    double w_mandala;   /* Concentric orbital interference rings */
    double freq_scale;  /* Spatial zoom / intricacy */
    double rot_speed;   /* Angular rotation speed */
    double twist_amp;   /* Gentle optical tube twist */
} Scene;

static const Scene SCENES[] = {
    {"Prism Mandala",      8,  0, GLYPH_MIXED,   0.45, 0.40, 0.15, 0.00, 1.00,  0.22, 0.18},
    {"Neon Square Mosaic", 6,  1, GLYPH_SQUARES, 0.60, 0.00, 0.40, 0.00, 1.08, -0.18, 0.10},
    {"Numeric Vortex",     10, 2, GLYPH_NUMBERS, 0.15, 0.35, 0.00, 0.50, 1.02,  0.25, 0.28},
    {"Cipher Rose",        12, 3, GLYPH_LETTERS, 0.20, 0.55, 0.25, 0.00, 0.96, -0.20, 0.14},
    {"Crystal Matrix",     8,  4, GLYPH_MIXED,   0.30, 0.15, 0.55, 0.00, 1.12,  0.17, 0.20},
    {"Arcade Prism",       6,  5, GLYPH_SQUARES, 0.25, 0.35, 0.00, 0.40, 1.05, -0.24, 0.18},
};
#define NUM_SCENES ((int)(sizeof(SCENES) / sizeof(SCENES[0])))

static const int FOLD_OPTIONS[] = {4, 6, 8, 10, 12, 16};
#define NUM_FOLD_OPTIONS ((int)(sizeof(FOLD_OPTIONS) / sizeof(FOLD_OPTIONS[0])))

/* ---- Glyph lookup tables (all verified wcwidth == 1) ---- */
static const char *SQUARE_RAMP[] = {
    " ", "\xc2\xb7", "\xe2\x96\xab", "\xe2\x96\xaa",
    "\xe2\x96\xa1", "\xe2\x96\x91", "\xe2\x96\x92",
    "\xe2\x96\x93", "\xe2\x96\xa0", "\xe2\x96\x88"
};
#define SQUARE_RAMP_LEN ((int)(sizeof(SQUARE_RAMP) / sizeof(SQUARE_RAMP[0])))

static const char BRIGHT_LETTERS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
#define BRIGHT_LETTERS_LEN 26

static const char ASCII_RAMP[] = " .:-=+*#%@";
#define ASCII_RAMP_LEN ((int)(sizeof(ASCII_RAMP) - 1))

/* ---- Global state for clean signal/terminal teardown ---- */
static volatile sig_atomic_t g_running = 1;
static volatile sig_atomic_t g_resized = 0;
static struct termios g_orig_termios;
static bool g_termios_saved = false;
static bool g_in_alt_screen = false;
static bool g_mouse_enabled = false;

static void handle_signal(int sig) {
    if (sig == SIGWINCH) {
        g_resized = 1;
    } else {
        g_running = 0;
    }
}

static void write_all(int fd, const char *buf, size_t len) {
    while (len > 0) {
        ssize_t n = write(fd, buf, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        buf += (size_t)n;
        len -= (size_t)n;
    }
}

static void restore_terminal(void) {
    if (g_mouse_enabled) {
        const char *seq = "\x1b[?1006l\x1b[?1003l";
        write_all(STDOUT_FILENO, seq, strlen(seq));
        g_mouse_enabled = false;
    }
    if (g_in_alt_screen) {
        const char *seq = "\x1b[0m\x1b[?25h\x1b[?1049l";
        write_all(STDOUT_FILENO, seq, strlen(seq));
        g_in_alt_screen = false;
    }
    if (g_termios_saved) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_termios);
        g_termios_saved = false;
    }
}

static void setup_terminal(bool enable_mouse) {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return;

    if (tcgetattr(STDIN_FILENO, &g_orig_termios) == 0) {
        g_termios_saved = true;
        struct termios raw = g_orig_termios;
        raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN);
        raw.c_iflag &= (tcflag_t)~(IXON | ICRNL);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    }

    /* Enter alt screen, hide cursor, clear screen */
    const char *enter_seq = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
    write_all(STDOUT_FILENO, enter_seq, strlen(enter_seq));
    g_in_alt_screen = true;

    if (enable_mouse) {
        /* Enable SGR any-event mouse tracking so mouse move/click wakes screensaver */
        const char *mouse_seq = "\x1b[?1003h\x1b[?1006h";
        write_all(STDOUT_FILENO, mouse_seq, strlen(mouse_seq));
        g_mouse_enabled = true;
    }

    atexit(restore_terminal);
}

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void get_term_size(int *cols, int *rows, double *aspect) {
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *cols = ws.ws_col;
        *rows = ws.ws_row;
        if (ws.ws_xpixel > 0 && ws.ws_ypixel > 0) {
            double cell_w = (double)ws.ws_xpixel / (double)ws.ws_col;
            double cell_h = (double)ws.ws_ypixel / (double)ws.ws_row;
            if (cell_w > 0.5 && cell_h > 0.5) {
                double a = cell_h / cell_w;
                if (a < 1.35) a = 1.35;
                if (a > 2.80) a = 2.80;
                *aspect = a;
                return;
            }
        }
    } else {
        *cols = 80;
        *rows = 24;
    }
    *aspect = 2.0;
}

static inline double clamp01(double x) {
    if (x < 0.0) return 0.0;
    if (x > 1.0) return 1.0;
    return x;
}

static inline double smoothstep(double edge0, double edge1, double x) {
    double t = clamp01((x - edge0) / (edge1 - edge0));
    return t * t * (3.0 - 2.0 * t);
}

static inline double lerp(double a, double b, double t) {
    return a + (b - a) * t;
}

static inline void hsv_to_rgb(double h, double s, double v, uint8_t *r, uint8_t *g, uint8_t *b) {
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
    *r = (uint8_t)(clamp01(rf) * 255.0 + 0.5);
    *g = (uint8_t)(clamp01(gf) * 255.0 + 0.5);
    *b = (uint8_t)(clamp01(bf) * 255.0 + 0.5);
}

/* Sample a vibrant, high-saturation rainbow palette with bright jewel highlights */
static inline void sample_color(
    const Palette *p0,
    const Palette *p1,
    double blend,
    double pos,
    double lum,
    uint8_t *out_r,
    uint8_t *out_g,
    uint8_t *out_b
) {
    double h_start = lerp(p0->hue_start, p1->hue_start, blend);
    double h_span  = lerp(p0->hue_span,  p1->hue_span,  blend);
    double s_min   = lerp(p0->sat_min,   p1->sat_min,   blend);
    double s_max   = lerp(p0->sat_max,   p1->sat_max,   blend);

    /* Triangle-fold hue inside span for non-full-wheel palettes so there are no seams */
    double cycle = pos - floor(pos);
    double sweep = (h_span >= 0.98) ? cycle : (1.0 - fabs(2.0 * cycle - 1.0));
    double hue = h_start + sweep * h_span;

    /* High saturation in midtones, gentle crisp white-gold sparkle at peak brilliance */
    double sat = lerp(s_max, s_min, smoothstep(0.70, 1.0, lum));
    if (lum > 0.90) {
        sat *= lerp(1.0, 0.45, (lum - 0.90) / 0.10);
    }

    /* Keep colors bright and luminous on dark terminal background */
    double val = 0.56 + 0.44 * pow(clamp01(lum), 0.70);

    /* Perceptual luminance lift around pure blue so cobalt glows vividly instead of looking dark */
    double h_wrap = hue - floor(hue);
    double blue_dist = fabs(h_wrap - 0.66);
    if (blue_dist < 0.12) {
        double boost = 1.0 - (blue_dist / 0.12);
        sat *= (1.0 - 0.18 * boost);
        val = clamp01(val + 0.18 * boost);
    }

    hsv_to_rgb(hue, sat, val, out_r, out_g, out_b);
}

/* ---- Dynamic output buffer ---- */
typedef struct {
    char *data;
    size_t len;
    size_t cap;
} FrameBuf;

static void fb_reserve(FrameBuf *fb, size_t need) {
    if (fb->len + need <= fb->cap) return;
    size_t new_cap = fb->cap ? fb->cap * 2 : 65536;
    while (new_cap < fb->len + need) new_cap *= 2;
    char *p = realloc(fb->data, new_cap);
    if (!p) return;
    fb->data = p;
    fb->cap = new_cap;
}

static inline void fb_append(FrameBuf *fb, const char *s, size_t n) {
    if (fb->len + n > fb->cap) fb_reserve(fb, n);
    if (fb->len + n <= fb->cap) {
        memcpy(fb->data + fb->len, s, n);
        fb->len += n;
    }
}

static inline void fb_append_str(FrameBuf *fb, const char *s) {
    fb_append(fb, s, strlen(s));
}

static inline void fb_append_char(FrameBuf *fb, char c) {
    if (fb->len + 1 > fb->cap) fb_reserve(fb, 1);
    if (fb->len + 1 <= fb->cap) {
        fb->data[fb->len++] = c;
    }
}

/* Fast integer-to-ASCII append for 0..255 */
static inline void fb_append_u8(FrameBuf *fb, uint8_t v) {
    char tmp[4];
    int n = 0;
    if (v >= 100) {
        tmp[n++] = (char)('0' + (v / 100));
        tmp[n++] = (char)('0' + ((v / 10) % 10));
        tmp[n++] = (char)('0' + (v % 10));
    } else if (v >= 10) {
        tmp[n++] = (char)('0' + (v / 10));
        tmp[n++] = (char)('0' + (v % 10));
    } else {
        tmp[n++] = (char)('0' + v);
    }
    fb_append(fb, tmp, (size_t)n);
}

/* ---- Configuration ---- */
typedef struct {
    bool screensaver_mode;
    bool interactive_mode;
    bool show_hud;
    bool no_mouse;
    bool headless;
    int headless_frames;
    int forced_cols;
    int forced_rows;
    int fps;
    int pinned_fold;       /* 0 = auto from scene */
    int pinned_palette;    /* -1 = auto from scene */
    GlyphMode glyph_mode;  /* GLYPH_AUTO = follow scene */
    double speed;
    double scene_duration;
    uint32_t seed;
} Config;

static void print_usage(const char *prog) {
    printf(
        "Usage: %s [options]\n"
        "\n"
        "Colorful ASCII / CLI kaleidoscope screensaver for Omarchy.\n"
        "\n"
        "Options:\n"
        "  --screensaver          Exit on any key press, click, or mouse movement\n"
        "  --interactive          Interactive CLI mode (q:quit g:glyphs p:palette s:fold space:scene h:hud)\n"
        "  --glyphs MODE          auto | mixed | squares | letters | numbers | ascii (default: auto)\n"
        "  --ascii-only           Shorthand for --glyphs ascii (strict 7-bit ASCII)\n"
        "  --palette NAME         auto | prism | neon | aurora | solar | ocean | candy\n"
        "  --fold N               Symmetry mirrors (e.g. 4, 6, 8, 10, 12, 16; default: auto)\n"
        "  --speed FLOAT          Animation speed multiplier (default: 1.0)\n"
        "  --fps N                Target frames per second (10..60, default: 30)\n"
        "  --scene-seconds FLOAT  Seconds per kaleidoscope scene (default: 16.0)\n"
        "  --hud                  Show retro command-line status bar at bottom\n"
        "  --no-mouse             Disable mouse wake in screensaver mode\n"
        "  --seed N               Deterministic starting phase seed\n"
        "  --headless             Render frames to stdout without TTY control (for testing)\n"
        "  --frames N             Number of frames in headless mode (default: 1)\n"
        "  --cols N --rows N      Override canvas size (default: terminal size)\n"
        "  -h, --help             Show this help\n",
        prog
    );
}

static int parse_palette(const char *s) {
    if (strcmp(s, "auto") == 0) return -1;
    for (int i = 0; i < NUM_PALETTES; i++) {
        if (strcmp(s, PALETTES[i].name) == 0) return i;
    }
    return -2;
}

static int parse_glyph_mode(const char *s) {
    for (int i = 0; i <= GLYPH_ASCII; i++) {
        if (strcmp(s, GLYPH_MODE_NAMES[i]) == 0) return i;
    }
    return -1;
}

/* ---- Render a single kaleidoscope frame ---- */
static void render_frame(
    FrameBuf *fb,
    int cols,
    int rows,
    double aspect,
    double t,
    double scene_time,
    int scene_offset,
    const Config *cfg
) {
    fb->len = 0;

    if (!cfg->headless) {
        /* Synchronized update start + cursor home + reset */
        fb_append_str(fb, "\x1b[?2026h\x1b[H");
    }

    int render_rows = (cfg->show_hud && rows > 3) ? rows - 1 : rows;

    /* Determine current and next scene for smooth morphing */
    double scene_pos = scene_time / cfg->scene_duration;
    int idx0 = ((int)floor(scene_pos) + scene_offset) % NUM_SCENES;
    if (idx0 < 0) idx0 += NUM_SCENES;
    int idx1 = (idx0 + 1) % NUM_SCENES;
    double frac = scene_pos - floor(scene_pos);
    /* Hold steady for first 75% of scene, smoothly cross-fade over final 25% */
    double blend = smoothstep(0.75, 1.0, frac);

    const Scene *s0 = &SCENES[idx0];
    const Scene *s1 = &SCENES[idx1];

    /* Symmetry fold transitions cleanly near the midpoint of the cross-fade */
    int fold = cfg->pinned_fold > 0 ? cfg->pinned_fold : (blend < 0.5 ? s0->fold : s1->fold);
    double sector = (2.0 * M_PI) / (double)fold;
    double half_sector = sector * 0.5;
    double inv_half_sector = 1.0 / half_sector;

    /* Blend scene wave parameters */
    double w_stained = lerp(s0->w_stained, s1->w_stained, blend);
    double w_rosette = lerp(s0->w_rosette, s1->w_rosette, blend);
    double w_star    = lerp(s0->w_star,    s1->w_star,    blend);
    double w_mandala = lerp(s0->w_mandala, s1->w_mandala, blend);
    double freq      = lerp(s0->freq_scale, s1->freq_scale, blend);
    double rot_spd   = lerp(s0->rot_speed, s1->rot_speed, blend);
    double twist_amp = lerp(s0->twist_amp, s1->twist_amp, blend);

    /* Subtle breathing dip across fold change so transitions feel organic */
    double fold_fade = 1.0;
    if (cfg->pinned_fold == 0 && s0->fold != s1->fold && blend > 0.35 && blend < 0.65) {
        double d = fabs(blend - 0.5) / 0.15; /* 0 at midpoint, 1 at edges */
        fold_fade = 0.20 + 0.80 * d * d;
    }

    const Palette *pal0 = &PALETTES[cfg->pinned_palette >= 0 ? cfg->pinned_palette : s0->palette_idx];
    const Palette *pal1 = &PALETTES[cfg->pinned_palette >= 0 ? cfg->pinned_palette : s1->palette_idx];
    double pal_blend = (cfg->pinned_palette >= 0) ? 0.0 : blend;

    GlyphMode active_glyph = cfg->glyph_mode;
    if (active_glyph == GLYPH_AUTO) {
        active_glyph = (blend < 0.5) ? s0->glyph_mode : s1->glyph_mode;
    }

    double cx = ((double)cols - 1.0) * 0.5;
    double cy = ((double)render_rows - 1.0) * 0.5;
    double min_dim = ((double)cols < (double)render_rows * aspect)
                         ? (double)cols
                         : (double)render_rows * aspect;
    if (min_dim < 4.0) min_dim = 4.0;

    /* Gentle organic zoom breathing */
    double zoom = (0.44 + 0.05 * sin(t * 0.23)) * min_dim / freq;
    double inv_zoom = 1.0 / zoom;

    /* Smooth kaleidoscope tube rotation */
    double rot = t * rot_spd + 0.38 * sin(t * 0.17);
    double twist_wave = twist_amp * sin(t * 0.29);

    /* Precompute time-dependent phases */
    double t1 = t * 1.10;
    double t2 = t * 0.83;
    double t3 = t * 1.48;
    double t4 = t * 0.61;
    double t_hue = t * 0.085;
    double t_shimmer = t * 2.2;

    int prev_r = -1, prev_g = -1, prev_b = -1;

    for (int row = 0; row < render_rows; row++) {
        double ny = ((double)row - cy) * aspect * inv_zoom;
        double ny2 = ny * ny;

        for (int col = 0; col < cols; col++) {
            double nx = ((double)col - cx) * inv_zoom;
            double r = sqrt(nx * nx + ny2);
            double theta = atan2(ny, nx) + rot + twist_wave * r;

            /* Exact dihedral (D_n) kaleidoscope mirror folding */
            double a = fmod(theta, sector);
            if (a < 0.0) a += sector;
            if (a > half_sector) a = sector - a;

            double a_norm = a * inv_half_sector; /* [0, 1] symmetric across mirror edges */
            double u = r * cos(a);
            double v = r * sin(a);

            /* 4 high-contrast geometric kaleidoscope motifs with crisp dark valleys */
            double sg1 = sin(u * 5.2 + t1) * cos(v * 5.2 - t2);
            double sg2 = cos((u + v) * 4.4 - t3) * cos((u - v) * 4.4 + t4);
            double f_stained = clamp01(fabs(sg1 + 0.75 * sg2) * 0.88);

            double petal_r = r * 5.8 - t3 + 1.15 * cos(a_norm * M_PI * 2.0 + t4);
            double petal_w = 0.5 + 0.5 * sin(petal_r);
            double petal_edge = 1.0 - fabs(sin(r * 3.4 + a_norm * M_PI * 2.0 - t2));
            double f_rosette = clamp01(pow(petal_w, 1.45) * 0.70 + pow(petal_edge, 2.4) * 0.56);

            double d1 = fabs(sin((u * 4.2 + v * 2.8) + t1));
            double d2 = fabs(sin((u * 2.8 - v * 4.2) - t2));
            double star_ridge = 1.0 - fabs(d1 - d2);
            double f_star = clamp01(pow(star_ridge, 2.2) * 0.80 + (1.0 - d1 * d2) * 0.30);

            double ring_wave = sin(r * 6.4 - t3 + 1.4 * sin(a_norm * M_PI * 2.0 + r * 2.2 - t4));
            double spoke_wave = cos(a_norm * M_PI * 4.0 + r * 3.2 - t1);
            double f_mandala = clamp01(pow(0.5 + 0.5 * ring_wave, 1.55) * 0.72 +
                                       pow(0.5 + 0.5 * spoke_wave, 2.4) * 0.44);

            double combined =
                w_stained * f_stained +
                w_rosette * f_rosette +
                w_star    * f_star +
                w_mandala * f_mandala;

            /* Glowing jewel core at the center */
            double core = 0.38 * exp(-r * r * 5.5) * (0.65 + 0.35 * cos(t * 1.6));

            /* Delicate caustic gleam along crystal mirror intersections */
            double seam = exp(-fabs(a_norm - 0.0) * 18.0) + exp(-fabs(a_norm - 1.0) * 18.0);
            double seam_gleam = 0.28 * seam * pow(0.5 + 0.5 * sin(r * 7.5 - t3), 2.0);

            /* Sculpt contrast so dark negative space (~30% of screen) frames vivid glowing petals */
            double energy = clamp01((combined - 0.16) * 1.28 + core + seam_gleam) * fold_fade;

            if (energy < 0.28) {
                fb_append_char(fb, ' ');
                continue;
            }

            double norm_e = clamp01((energy - 0.28) / 0.72); /* [0, 1] */

            /* Choose glyph symmetrically from folded coordinates + energy */
            char ascii_buf[2] = {' ', '\0'};
            const char *glyph = ascii_buf;

            if (active_glyph == GLYPH_SQUARES) {
                int idx = (int)(norm_e * (double)(SQUARE_RAMP_LEN - 1) + 0.5);
                if (idx < 2) idx = 2; /* crisp visible squares */
                if (idx >= SQUARE_RAMP_LEN) idx = SQUARE_RAMP_LEN - 1;
                glyph = SQUARE_RAMP[idx];
            } else if (active_glyph == GLYPH_NUMBERS) {
                /* 100% pure digits 0-9 shimmering symmetrically along kaleidoscope petals */
                double dphase = fabs(r * 4.2 + a_norm * 5.0 + combined * 4.0 - t_shimmer * 0.45);
                int d = ((int)floor(dphase * 2.0) + (int)(norm_e * 9.0)) % 10;
                ascii_buf[0] = (char)('0' + d);
            } else if (active_glyph == GLYPH_LETTERS) {
                /* 100% pure ASCII letters: lowercase wisps on edges, bold uppercase on bright petals */
                double lphase = fabs(u * 3.8 + v * 3.8 + r * 2.8 + t_shimmer * 0.35);
                int li = (int)floor(lphase * 3.0) % BRIGHT_LETTERS_LEN;
                ascii_buf[0] = (norm_e < 0.24)
                                   ? (char)('a' + li)
                                   : BRIGHT_LETTERS[li];
            } else if (active_glyph == GLYPH_ASCII) {
                int band = (int)floor(fabs(r * 3.2 + combined * 2.4)) % 3;
                if (norm_e > 0.66 && band == 0) {
                    int li = (int)floor(fabs(u * 4.0 + v * 4.0 + t_shimmer * 0.4)) % BRIGHT_LETTERS_LEN;
                    ascii_buf[0] = BRIGHT_LETTERS[li];
                } else if (norm_e > 0.36 && band == 1) {
                    int d = (int)floor(fabs(r * 5.0 + a_norm * 6.0 - t_shimmer * 0.5)) % 10;
                    ascii_buf[0] = (char)('0' + d);
                } else {
                    int idx = (int)(norm_e * (double)(ASCII_RAMP_LEN - 1) + 0.5);
                    if (idx < 2) idx = 2;
                    if (idx >= ASCII_RAMP_LEN) idx = ASCII_RAMP_LEN - 1;
                    ascii_buf[0] = ASCII_RAMP[idx];
                }
            } else {
                /* GLYPH_MIXED: squares for bold crystal facets, numbers for rings, uppercase letters for sparkling veins */
                int facet = (int)floor(fabs(r * 3.0 + a_norm * 2.4 + combined * 1.8)) % 3;
                if (seam > 0.42 && norm_e > 0.35) {
                    int li = (int)floor(fabs(r * 6.0 + t_shimmer * 0.4)) % BRIGHT_LETTERS_LEN;
                    ascii_buf[0] = BRIGHT_LETTERS[li];
                } else if (facet == 0 || norm_e > 0.78) {
                    int idx = (int)(norm_e * (double)(SQUARE_RAMP_LEN - 1) + 0.5);
                    if (idx < 2) idx = 2;
                    if (idx >= SQUARE_RAMP_LEN) idx = SQUARE_RAMP_LEN - 1;
                    glyph = SQUARE_RAMP[idx];
                } else if (facet == 1) {
                    int d = (int)floor(fabs(r * 4.8 + a_norm * 5.0 + combined * 3.0 - t_shimmer * 0.45)) % 10;
                    ascii_buf[0] = (char)('0' + d);
                } else {
                    int li = (int)floor(fabs(u * 4.0 + v * 4.0 + r * 2.0 + t_shimmer * 0.35)) % BRIGHT_LETTERS_LEN;
                    ascii_buf[0] = BRIGHT_LETTERS[li];
                }
            }

            /* Continuous radial + angular + geometric rainbow mapping */
            double hue_pos = 0.36 * r + 0.34 * norm_e + 0.24 * a_norm + 0.18 * combined + t_hue;
            uint8_t cr, cg, cb;
            sample_color(pal0, pal1, pal_blend, hue_pos, norm_e, &cr, &cg, &cb);

            /* Quantize slightly (step 4) for huge RLE compression with imperceptible diff */
            cr &= 0xFC;
            cg &= 0xFC;
            cb &= 0xFC;

            if ((int)cr != prev_r || (int)cg != prev_g || (int)cb != prev_b) {
                fb_append_str(fb, "\x1b[38;2;");
                fb_append_u8(fb, cr);
                fb_append_char(fb, ';');
                fb_append_u8(fb, cg);
                fb_append_char(fb, ';');
                fb_append_u8(fb, cb);
                fb_append_char(fb, 'm');
                prev_r = cr;
                prev_g = cg;
                prev_b = cb;
            }

            fb_append_str(fb, glyph);
        }

        if (row < render_rows - 1 || cfg->show_hud || cfg->headless) {
            if (cfg->headless) {
                fb_append_str(fb, "\x1b[0m\n");
                prev_r = prev_g = prev_b = -1;
            } else if (row < render_rows - 1) {
                fb_append_str(fb, "\r\n");
            }
        }
    }

    if (cfg->show_hud && rows > 3 && !cfg->headless) {
        char hud[256];
        const char *pal_name = (cfg->pinned_palette >= 0) ? PALETTES[cfg->pinned_palette].name : pal0->name;
        snprintf(
            hud, sizeof(hud),
            " $ kaleidoscope  scene:%-18s  glyphs:%-7s  palette:%-6s  fold:%2d  [q:quit g:glyphs p:palette s:fold space:scene h:hud]",
            s0->name,
            GLYPH_MODE_NAMES[cfg->glyph_mode],
            pal_name,
            fold
        );
        fb_append_str(fb, "\r\n\x1b[0m\x1b[2K\x1b[38;2;170;185;205m");
        size_t tlen = strlen(hud);
        if ((int)tlen > cols) tlen = (size_t)cols;
        fb_append(fb, hud, tlen);
        prev_r = prev_g = prev_b = -1;
    }

    if (!cfg->headless) {
        fb_append_str(fb, "\x1b[0m\x1b[?2026l");
    }
}

/* ---- Parse SGR mouse motion vs keypress in screensaver mode ---- */
typedef struct {
    bool has_origin;
    int origin_x;
    int origin_y;
} MouseState;

/* Returns true if the input should wake/exit screensaver mode */
static bool process_screensaver_input(const char *buf, ssize_t n, MouseState *ms) {
    ssize_t i = 0;
    while (i < n) {
        /* Check for SGR mouse sequence: ESC [ < btn ; x ; y (M|m) */
        if (buf[i] == '\x1b' && i + 2 < n && buf[i + 1] == '[' && buf[i + 2] == '<') {
            ssize_t j = i + 3;
            int vals[3] = {0, 0, 0};
            int part = 0;
            bool valid = false;
            while (j < n && part < 3) {
                char ch = buf[j++];
                if (ch >= '0' && ch <= '9') {
                    vals[part] = vals[part] * 10 + (ch - '0');
                } else if (ch == ';') {
                    part++;
                } else if (ch == 'M' || ch == 'm') {
                    valid = (part == 2);
                    break;
                } else {
                    break;
                }
            }
            if (valid) {
                int btn = vals[0];
                int mx = vals[1];
                int my = vals[2];
                /* Button click or scroll wakes immediately */
                if ((btn & 32) == 0) {
                    return true;
                }
                /* Pointer motion: wake once pointer moves >= 3 cells from first seen pos */
                if (!ms->has_origin) {
                    ms->has_origin = true;
                    ms->origin_x = mx;
                    ms->origin_y = my;
                } else {
                    int dist = abs(mx - ms->origin_x) + abs(my - ms->origin_y);
                    if (dist >= 3) {
                        return true;
                    }
                }
                i = j;
                continue;
            }
        }
        /* Any keyboard press or non-motion event wakes immediately */
        return true;
    }
    return false;
}

int main(int argc, char **argv) {
    Config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.screensaver_mode = false;
    cfg.interactive_mode = true;
    cfg.show_hud = false;
    cfg.no_mouse = false;
    cfg.headless = false;
    cfg.headless_frames = 1;
    cfg.forced_cols = 0;
    cfg.forced_rows = 0;
    cfg.fps = 30;
    cfg.pinned_fold = 0;
    cfg.pinned_palette = -1;
    cfg.glyph_mode = GLYPH_AUTO;
    cfg.speed = 1.0;
    cfg.scene_duration = 16.0;
    cfg.seed = (uint32_t)time(NULL) ^ (uint32_t)getpid();

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(arg, "--screensaver") == 0) {
            cfg.screensaver_mode = true;
            cfg.interactive_mode = false;
        } else if (strcmp(arg, "--interactive") == 0) {
            cfg.interactive_mode = true;
            cfg.screensaver_mode = false;
        } else if (strcmp(arg, "--hud") == 0) {
            cfg.show_hud = true;
        } else if (strcmp(arg, "--no-mouse") == 0) {
            cfg.no_mouse = true;
        } else if (strcmp(arg, "--ascii-only") == 0) {
            cfg.glyph_mode = GLYPH_ASCII;
        } else if (strcmp(arg, "--headless") == 0) {
            cfg.headless = true;
        } else if (strcmp(arg, "--glyphs") == 0 && i + 1 < argc) {
            int gm = parse_glyph_mode(argv[++i]);
            if (gm < 0) {
                fprintf(stderr, "Unknown glyph mode: %s\n", argv[i]);
                return 1;
            }
            cfg.glyph_mode = (GlyphMode)gm;
        } else if (strcmp(arg, "--palette") == 0 && i + 1 < argc) {
            int pi = parse_palette(argv[++i]);
            if (pi == -2) {
                fprintf(stderr, "Unknown palette: %s\n", argv[i]);
                return 1;
            }
            cfg.pinned_palette = pi;
        } else if (strcmp(arg, "--fold") == 0 && i + 1 < argc) {
            int f = atoi(argv[++i]);
            if (f < 2 || f > 32) {
                fprintf(stderr, "Invalid fold (expected 2..32): %s\n", argv[i]);
                return 1;
            }
            cfg.pinned_fold = f;
        } else if (strcmp(arg, "--speed") == 0 && i + 1 < argc) {
            cfg.speed = atof(argv[++i]);
            if (cfg.speed < 0.05) cfg.speed = 0.05;
            if (cfg.speed > 5.0) cfg.speed = 5.0;
        } else if (strcmp(arg, "--fps") == 0 && i + 1 < argc) {
            cfg.fps = atoi(argv[++i]);
            if (cfg.fps < 1) cfg.fps = 1;
            if (cfg.fps > 60) cfg.fps = 60;
        } else if (strcmp(arg, "--scene-seconds") == 0 && i + 1 < argc) {
            cfg.scene_duration = atof(argv[++i]);
            if (cfg.scene_duration < 2.0) cfg.scene_duration = 2.0;
        } else if (strcmp(arg, "--frames") == 0 && i + 1 < argc) {
            cfg.headless_frames = atoi(argv[++i]);
            if (cfg.headless_frames < 1) cfg.headless_frames = 1;
        } else if (strcmp(arg, "--cols") == 0 && i + 1 < argc) {
            cfg.forced_cols = atoi(argv[++i]);
        } else if (strcmp(arg, "--rows") == 0 && i + 1 < argc) {
            cfg.forced_rows = atoi(argv[++i]);
        } else if (strcmp(arg, "--seed") == 0 && i + 1 < argc) {
            cfg.seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else {
            fprintf(stderr, "Unknown option: %s\n", arg);
            print_usage(argv[0]);
            return 1;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    sigaction(SIGWINCH, &sa, NULL);

    FrameBuf fb = {NULL, 0, 0};
    fb_reserve(&fb, 131072);

    int cols = 80, rows = 24;
    double aspect = 2.0;

    if (cfg.headless) {
        if (cfg.forced_cols > 0) cols = cfg.forced_cols;
        if (cfg.forced_rows > 0) rows = cfg.forced_rows;
        double phase_offset = (double)(cfg.seed % 1000) * 0.17;
        int scene_offset = (int)(cfg.seed % NUM_SCENES);
        for (int f = 0; f < cfg.headless_frames; f++) {
            double t = phase_offset + (double)f * (1.0 / (double)cfg.fps) * cfg.speed;
            render_frame(&fb, cols, rows, aspect, t, (double)f / (double)cfg.fps, scene_offset, &cfg);
            write_all(STDOUT_FILENO, fb.data, fb.len);
        }
        free(fb.data);
        return 0;
    }

    setup_terminal(cfg.screensaver_mode && !cfg.no_mouse);

    get_term_size(&cols, &rows, &aspect);
    if (cfg.forced_cols > 0) cols = cfg.forced_cols;
    if (cfg.forced_rows > 0) rows = cfg.forced_rows;

    double start_time = now_sec();
    double phase_offset = (double)(cfg.seed % 1000) * 0.13;
    int scene_offset = (int)(cfg.seed % NUM_SCENES);
    double frame_period = 1.0 / (double)cfg.fps;
    double grace_period = 0.55; /* Ignore launch jitter in screensaver mode */
    MouseState mouse_state = {false, 0, 0};

    int fold_cursor = 2; /* starts at 8 */

    while (g_running) {
        double frame_start = now_sec();
        double elapsed = frame_start - start_time;

        if (g_resized) {
            g_resized = 0;
            get_term_size(&cols, &rows, &aspect);
            if (cfg.forced_cols > 0) cols = cfg.forced_cols;
            if (cfg.forced_rows > 0) rows = cfg.forced_rows;
            /* Clear screen cleanly on resize */
            const char *clr = "\x1b[2J\x1b[H";
            write_all(STDOUT_FILENO, clr, strlen(clr));
        }

        double anim_t = phase_offset + elapsed * cfg.speed;
        render_frame(&fb, cols, rows, aspect, anim_t, elapsed, scene_offset, &cfg);
        write_all(STDOUT_FILENO, fb.data, fb.len);

        /* Wait until next frame while polling stdin for immediate responsiveness */
        double frame_end = now_sec();
        double remaining = frame_period - (frame_end - frame_start);
        int wait_ms = (remaining > 0.001) ? (int)(remaining * 1000.0) : 1;

        struct pollfd pfd;
        pfd.fd = STDIN_FILENO;
        pfd.events = POLLIN;
        pfd.revents = 0;

        int pr = poll(&pfd, 1, wait_ms);
        if (pr > 0 && (pfd.revents & POLLIN)) {
            char inbuf[256];
            ssize_t n = read(STDIN_FILENO, inbuf, sizeof(inbuf));
            if (n > 0) {
                if (cfg.screensaver_mode) {
                    if (elapsed >= grace_period) {
                        if (process_screensaver_input(inbuf, n, &mouse_state)) {
                            break;
                        }
                    }
                } else {
                    for (ssize_t k = 0; k < n; k++) {
                        char ch = inbuf[k];
                        if (ch == 'q' || ch == 'Q' || ch == 3 || ch == 27) {
                            g_running = 0;
                            break;
                        } else if (ch == 'g' || ch == 'G') {
                            cfg.glyph_mode = (GlyphMode)((cfg.glyph_mode + 1) % (GLYPH_ASCII + 1));
                        } else if (ch == '1') {
                            cfg.glyph_mode = GLYPH_AUTO;
                        } else if (ch == '2') {
                            cfg.glyph_mode = GLYPH_MIXED;
                        } else if (ch == '3') {
                            cfg.glyph_mode = GLYPH_SQUARES;
                        } else if (ch == '4') {
                            cfg.glyph_mode = GLYPH_LETTERS;
                        } else if (ch == '5') {
                            cfg.glyph_mode = GLYPH_NUMBERS;
                        } else if (ch == '6') {
                            cfg.glyph_mode = GLYPH_ASCII;
                        } else if (ch == 'p' || ch == 'P') {
                            if (cfg.pinned_palette < 0) cfg.pinned_palette = 0;
                            else cfg.pinned_palette = (cfg.pinned_palette + 1) % NUM_PALETTES;
                        } else if (ch == 'a' || ch == 'A') {
                            cfg.pinned_palette = -1;
                            cfg.pinned_fold = 0;
                            cfg.glyph_mode = GLYPH_AUTO;
                        } else if (ch == 's' || ch == 'S') {
                            fold_cursor = (fold_cursor + 1) % NUM_FOLD_OPTIONS;
                            cfg.pinned_fold = FOLD_OPTIONS[fold_cursor];
                        } else if (ch == ' ') {
                            scene_offset = (scene_offset + 1) % NUM_SCENES;
                        } else if (ch == 'h' || ch == 'H' || ch == '?') {
                            cfg.show_hud = !cfg.show_hud;
                            const char *clr = "\x1b[2J\x1b[H";
                            write_all(STDOUT_FILENO, clr, strlen(clr));
                        } else if (ch == '+' || ch == '=') {
                            cfg.speed = fmin(3.5, cfg.speed + 0.2);
                        } else if (ch == '-' || ch == '_') {
                            cfg.speed = fmax(0.2, cfg.speed - 0.2);
                        }
                    }
                }
            }
        }
    }

    restore_terminal();
    free(fb.data);
    return 0;
}
