/*
 * kaleidoscope-screensaver — Colorful ASCII / CLI Kaleidoscope for Omarchy
 *
 * Pure ANSI 24-bit truecolor terminal renderer with dihedral (D_n) mirror
 * symmetry, smooth rainbow palettes, and selectable glyph modes
 * (squares, letters, numbers, mixed, and strict 7-bit ASCII).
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

#include "kaleidoscope_core.h"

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

    const char *enter_seq = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
    write_all(STDOUT_FILENO, enter_seq, strlen(enter_seq));
    g_in_alt_screen = true;

    if (enable_mouse) {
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
    int pinned_fold;
    int pinned_palette;
    GlyphMode glyph_mode;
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
        fb_append_str(fb, "\x1b[?2026h\x1b[H");
    }

    int render_rows = (cfg->show_hud && rows > 3) ? rows - 1 : rows;

    FrameParams fp;
    ks_prepare_frame(
        &fp, cols, render_rows, aspect, t, scene_time, scene_offset,
        cfg->scene_duration, cfg->pinned_fold, cfg->pinned_palette, cfg->glyph_mode
    );

    int prev_r = -1, prev_g = -1, prev_b = -1;

    for (int row = 0; row < render_rows; row++) {
        double ny = ((double)row - fp.cy) * fp.aspect * fp.inv_zoom;
        double ny2 = ny * ny;

        for (int col = 0; col < cols; col++) {
            double nx = ((double)col - fp.cx) * fp.inv_zoom;
            uint8_t cr = 0, cg = 0, cb = 0;
            int gidx = ks_eval_cell(&fp, nx, ny, ny2, &cr, &cg, &cb);
            if (gidx == KS_GLYPH_SPACE) {
                fb_append_char(fb, ' ');
                continue;
            }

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

            fb_append_str(fb, KS_GLYPHS[gidx]);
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
        const char *pal_name = (cfg->pinned_palette >= 0) ? PALETTES[cfg->pinned_palette].name : fp.pal0->name;
        snprintf(
            hud, sizeof(hud),
            " $ kaleidoscope  scene:%-18s  glyphs:%-7s  palette:%-6s  fold:%2d  [q:quit g:glyphs p:palette s:fold space:scene h:hud]",
            fp.scene0->name,
            GLYPH_MODE_NAMES[cfg->glyph_mode],
            pal_name,
            fp.fold
        );
        fb_append_str(fb, "\r\n\x1b[0m\x1b[2K\x1b[38;2;170;185;205m");
        size_t tlen = strlen(hud);
        if ((int)tlen > cols) tlen = (size_t)cols;
        fb_append(fb, hud, tlen);
    }

    if (!cfg->headless) {
        fb_append_str(fb, "\x1b[0m\x1b[?2026l");
    }
}

typedef struct {
    bool has_origin;
    int origin_x;
    int origin_y;
} MouseState;

static bool process_screensaver_input(const char *buf, ssize_t n, MouseState *ms) {
    ssize_t i = 0;
    while (i < n) {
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
                if ((btn & 32) == 0) return true;
                if (!ms->has_origin) {
                    ms->has_origin = true;
                    ms->origin_x = mx;
                    ms->origin_y = my;
                } else if (abs(mx - ms->origin_x) + abs(my - ms->origin_y) >= 3) {
                    return true;
                }
                i = j;
                continue;
            }
        }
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
            int gm = ks_parse_glyph_mode(argv[++i]);
            if (gm < 0) {
                fprintf(stderr, "Unknown glyph mode: %s\n", argv[i]);
                return 1;
            }
            cfg.glyph_mode = (GlyphMode)gm;
        } else if (strcmp(arg, "--palette") == 0 && i + 1 < argc) {
            int pi = ks_parse_palette(argv[++i]);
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
    double grace_period = 0.55;
    MouseState mouse_state = {false, 0, 0};
    int fold_cursor = 2;

    while (g_running) {
        double frame_start = now_sec();
        double elapsed = frame_start - start_time;

        if (g_resized) {
            g_resized = 0;
            get_term_size(&cols, &rows, &aspect);
            if (cfg.forced_cols > 0) cols = cfg.forced_cols;
            if (cfg.forced_rows > 0) rows = cfg.forced_rows;
            const char *clr = "\x1b[2J\x1b[H";
            write_all(STDOUT_FILENO, clr, strlen(clr));
        }

        double anim_t = phase_offset + elapsed * cfg.speed;
        render_frame(&fb, cols, rows, aspect, anim_t, elapsed, scene_offset, &cfg);
        write_all(STDOUT_FILENO, fb.data, fb.len);

        double frame_end = now_sec();
        double remaining = frame_period - (frame_end - frame_start);
        int wait_ms = (remaining > 0.001) ? (int)(remaining * 1000.0) : 1;

        struct pollfd pfd = { .fd = STDIN_FILENO, .events = POLLIN, .revents = 0 };
        int pr = poll(&pfd, 1, wait_ms);
        if (pr > 0 && (pfd.revents & POLLIN)) {
            char inbuf[256];
            ssize_t n = read(STDIN_FILENO, inbuf, sizeof(inbuf));
            if (n > 0) {
                if (cfg.screensaver_mode) {
                    if (elapsed >= grace_period && process_screensaver_input(inbuf, n, &mouse_state)) {
                        break;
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
