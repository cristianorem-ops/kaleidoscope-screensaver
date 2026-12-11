/*
 * kaleidoscope-wayland — Native Wayland wlr-layer-shell multi-monitor
 * ASCII kaleidoscope screensaver for Omarchy / Hyprland.
 *
 * Covers every connected monitor on the OVERLAY layer (namespace:
 * org.omarchy.screensaver) without opening terminal windows or warping focus,
 * hides the pointer, renders crisp monospace JetBrainsMono ASCII glyphs from a
 * pre-rasterized alpha atlas, and dismisses cleanly on any key, click, touch,
 * or mouse movement.
 */

#define _GNU_SOURCE

#include <cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "kaleidoscope_core.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define BG_R 5
#define BG_G 6
#define BG_B 10
#define BG_PIXEL ((uint32_t)((BG_R << 16) | (BG_G << 8) | BG_B))

static volatile sig_atomic_t g_running = 1;

static void on_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* ---- Pre-rasterized monospace glyph alpha atlas ---- */
typedef struct {
    int cell_w;
    int cell_h;
    uint8_t *alpha[KS_GLYPH_COUNT]; /* cell_w * cell_h bytes per glyph */
} GlyphAtlas;

static void atlas_destroy(GlyphAtlas *a) {
    if (!a) return;
    for (int i = 0; i < KS_GLYPH_COUNT; i++) {
        free(a->alpha[i]);
        a->alpha[i] = NULL;
    }
    a->cell_w = 0;
    a->cell_h = 0;
}

static bool atlas_build(GlyphAtlas *a, int cell_w, int cell_h) {
    atlas_destroy(a);
    a->cell_w = cell_w;
    a->cell_h = cell_h;

    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_A8, cell_w, cell_h);
    if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surf);
        return false;
    }
    cairo_t *cr = cairo_create(surf);
    PangoLayout *layout = pango_cairo_create_layout(cr);

    /* Size font cleanly to cell_h using absolute pixel size */
    char font_buf[128];
    double px_size = (double)cell_h * 0.78;
    snprintf(font_buf, sizeof(font_buf), "JetBrainsMono Nerd Font, monospace %.1fpx", px_size);
    PangoFontDescription *desc = pango_font_description_from_string(font_buf);
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);

    int stride = cairo_image_surface_get_stride(surf);
    uint8_t *src = cairo_image_surface_get_data(surf);

    for (int i = 0; i < KS_GLYPH_COUNT; i++) {
        a->alpha[i] = calloc((size_t)(cell_w * cell_h), 1);
        if (!a->alpha[i]) continue;
        if (i == KS_GLYPH_SPACE) continue;

        cairo_save(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
        cairo_paint(cr);
        cairo_restore(cr);

        pango_layout_set_text(layout, KS_GLYPHS[i], -1);
        PangoRectangle ink, logical;
        pango_layout_get_pixel_extents(layout, &ink, &logical);

        double dx = ((double)cell_w - (double)logical.width) * 0.5 - (double)logical.x;
        double dy = ((double)cell_h - (double)logical.height) * 0.5 - (double)logical.y;

        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 1.0);
        cairo_move_to(cr, dx, dy);
        pango_cairo_show_layout(cr, layout);
        cairo_surface_flush(surf);

        for (int y = 0; y < cell_h; y++) {
            memcpy(a->alpha[i] + y * cell_w, src + y * stride, (size_t)cell_w);
        }
    }

    g_object_unref(layout);
    cairo_destroy(cr);
    cairo_surface_destroy(surf);
    return true;
}

/* ---- Double-buffered wl_shm surface ---- */
typedef struct {
    struct wl_buffer *wl_buf;
    uint32_t *pixels;
    size_t size;
    int width;
    int height;
    bool busy;
} ShmBuffer;

static void shm_buffer_release(void *data, struct wl_buffer *wl_buf) {
    (void)wl_buf;
    ShmBuffer *buf = data;
    buf->busy = false;
}

static const struct wl_buffer_listener shm_buffer_listener = {
    .release = shm_buffer_release,
};

static void shm_buffer_destroy(ShmBuffer *buf) {
    if (buf->wl_buf) {
        wl_buffer_destroy(buf->wl_buf);
        buf->wl_buf = NULL;
    }
    if (buf->pixels && buf->size > 0) {
        munmap(buf->pixels, buf->size);
        buf->pixels = NULL;
    }
    buf->size = 0;
    buf->width = 0;
    buf->height = 0;
    buf->busy = false;
}

static bool shm_buffer_create(ShmBuffer *buf, struct wl_shm *shm, int width, int height) {
    shm_buffer_destroy(buf);
    int stride = width * 4;
    size_t size = (size_t)stride * (size_t)height;

    int fd = memfd_create("kaleidoscope-shm", MFD_CLOEXEC);
    if (fd < 0) return false;
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return false;
    }

    uint32_t *pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels == MAP_FAILED) {
        close(fd);
        return false;
    }

    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int)size);
    close(fd);
    if (!pool) {
        munmap(pixels, size);
        return false;
    }

    struct wl_buffer *wl_buf = wl_shm_pool_create_buffer(
        pool, 0, width, height, stride, WL_SHM_FORMAT_XRGB8888
    );
    wl_shm_pool_destroy(pool);
    if (!wl_buf) {
        munmap(pixels, size);
        return false;
    }

    wl_buffer_add_listener(wl_buf, &shm_buffer_listener, buf);
    buf->wl_buf = wl_buf;
    buf->pixels = pixels;
    buf->size = size;
    buf->width = width;
    buf->height = height;
    buf->busy = false;
    return true;
}

/* ---- Per-monitor layer surface ---- */
typedef struct App App;

typedef struct OutputSurface {
    App *app;
    uint32_t registry_name;
    struct wl_output *wl_output;
    struct wl_surface *wl_surface;
    struct zwlr_layer_surface_v1 *layer_surface;
    struct wl_callback *frame_cb;

    int32_t scale;
    int width;      /* logical width */
    int height;     /* logical height */
    int pix_w;      /* physical buffer width */
    int pix_h;      /* physical buffer height */
    bool configured;
    bool ready_for_frame;

    ShmBuffer buffers[2];
    GlyphAtlas atlas;

    struct OutputSurface *next;
} OutputSurface;

struct App {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct wl_seat *seat;
    struct wl_keyboard *keyboard;
    struct wl_pointer *pointer;
    struct wl_touch *touch;

    OutputSurface *outputs;

    /* Options */
    GlyphMode glyph_mode;
    int pinned_palette;
    int pinned_fold;
    int fps;
    double speed;
    double scene_duration;
    double max_duration; /* 0 = infinite */
    uint32_t seed;
    bool no_mouse;

    /* Runtime state */
    double start_time;
    bool has_pointer_origin;
    double pointer_x0;
    double pointer_y0;
};

static void destroy_output_surface(OutputSurface *out) {
    if (!out) return;
    if (out->frame_cb) wl_callback_destroy(out->frame_cb);
    shm_buffer_destroy(&out->buffers[0]);
    shm_buffer_destroy(&out->buffers[1]);
    atlas_destroy(&out->atlas);
    if (out->layer_surface) zwlr_layer_surface_v1_destroy(out->layer_surface);
    if (out->wl_surface) wl_surface_destroy(out->wl_surface);
    if (out->wl_output) wl_output_destroy(out->wl_output);
    free(out);
}

static void frame_done_cb(void *data, struct wl_callback *cb, uint32_t time_ms) {
    (void)time_ms;
    OutputSurface *out = data;
    if (out->frame_cb == cb) out->frame_cb = NULL;
    wl_callback_destroy(cb);
    out->ready_for_frame = true;
}

static const struct wl_callback_listener frame_cb_listener = {
    .done = frame_done_cb,
};

static void ensure_output_resources(OutputSurface *out) {
    if (!out->configured || out->width <= 0 || out->height <= 0) return;
    int scale = out->scale > 0 ? out->scale : 1;
    int pw = out->width * scale;
    int ph = out->height * scale;

    if (out->pix_w != pw || out->pix_h != ph || !out->buffers[0].wl_buf) {
        out->pix_w = pw;
        out->pix_h = ph;
        shm_buffer_create(&out->buffers[0], out->app->shm, pw, ph);
        shm_buffer_create(&out->buffers[1], out->app->shm, pw, ph);

        /* Crisp monospace terminal sizing scaled nicely to monitor height */
        int cell_h = ph / 58;
        if (cell_h < 16) cell_h = 16;
        if (cell_h > 30) cell_h = 30;
        if (cell_h & 1) cell_h++; /* even height for clean 2:1 cell aspect */
        int cell_w = cell_h / 2;
        atlas_build(&out->atlas, cell_w, cell_h);
    }
}

static void render_output(OutputSurface *out, double anim_t, double elapsed, int scene_offset) {
    if (!out->configured || !out->ready_for_frame) return;
    ensure_output_resources(out);
    if (!out->buffers[0].wl_buf || !out->atlas.cell_w) return;

    ShmBuffer *buf = NULL;
    if (!out->buffers[0].busy) buf = &out->buffers[0];
    else if (!out->buffers[1].busy) buf = &out->buffers[1];
    if (!buf) return;

    int pw = buf->width;
    int ph = buf->height;
    int cw = out->atlas.cell_w;
    int ch = out->atlas.cell_h;
    int cols = pw / cw;
    int rows = ph / ch;
    if (cols < 2 || rows < 2) return;

    int ox = (pw - cols * cw) / 2;
    int oy = (ph - rows * ch) / 2;

    /* Fast background fill */
    uint32_t *pixels = buf->pixels;
    size_t total_px = (size_t)pw * (size_t)ph;
    for (size_t i = 0; i < total_px; i++) {
        pixels[i] = BG_PIXEL;
    }

    App *app = out->app;
    double aspect = (double)ch / (double)cw;
    FrameParams fp;
    ks_prepare_frame(
        &fp, cols, rows, aspect, anim_t, elapsed, scene_offset,
        app->scene_duration, app->pinned_fold, app->pinned_palette, app->glyph_mode
    );

    for (int row = 0; row < rows; row++) {
        double ny = ((double)row - fp.cy) * fp.aspect * fp.inv_zoom;
        double ny2 = ny * ny;
        int py0 = oy + row * ch;

        for (int col = 0; col < cols; col++) {
            double nx = ((double)col - fp.cx) * fp.inv_zoom;
            uint8_t cr = 0, cg = 0, cb = 0;
            int gidx = ks_eval_cell(&fp, nx, ny, ny2, &cr, &cg, &cb);
            if (gidx == KS_GLYPH_SPACE) continue;

            const uint8_t *alpha = out->atlas.alpha[gidx];
            if (!alpha) continue;

            int px0 = ox + col * cw;
            uint32_t solid = ((uint32_t)cr << 16) | ((uint32_t)cg << 8) | (uint32_t)cb;

            for (int gy = 0; gy < ch; gy++) {
                uint32_t *dst = pixels + (size_t)(py0 + gy) * (size_t)pw + (size_t)px0;
                const uint8_t *arow = alpha + (size_t)gy * (size_t)cw;
                for (int gx = 0; gx < cw; gx++) {
                    uint8_t a = arow[gx];
                    if (a == 0) continue;
                    if (a == 255) {
                        dst[gx] = solid;
                    } else {
                        uint32_t inv = (uint32_t)(255 - a);
                        uint32_t r = ((uint32_t)cr * a + BG_R * inv) >> 8;
                        uint32_t g = ((uint32_t)cg * a + BG_G * inv) >> 8;
                        uint32_t b = ((uint32_t)cb * a + BG_B * inv) >> 8;
                        dst[gx] = (r << 16) | (g << 8) | b;
                    }
                }
            }
        }
    }

    buf->busy = true;
    out->ready_for_frame = false;

    out->frame_cb = wl_surface_frame(out->wl_surface);
    wl_callback_add_listener(out->frame_cb, &frame_cb_listener, out);

    wl_surface_set_buffer_scale(out->wl_surface, out->scale > 0 ? out->scale : 1);
    wl_surface_attach(out->wl_surface, buf->wl_buf, 0, 0);
    wl_surface_damage_buffer(out->wl_surface, 0, 0, pw, ph);
    wl_surface_commit(out->wl_surface);
}

/* ---- Layer surface events ---- */
static void layer_surface_configure(
    void *data,
    struct zwlr_layer_surface_v1 *surface,
    uint32_t serial,
    uint32_t width,
    uint32_t height
) {
    OutputSurface *out = data;
    zwlr_layer_surface_v1_ack_configure(surface, serial);
    if (width > 0) out->width = (int)width;
    if (height > 0) out->height = (int)height;
    out->configured = true;
    out->ready_for_frame = true;
}

static void layer_surface_closed(void *data, struct zwlr_layer_surface_v1 *surface) {
    (void)data;
    (void)surface;
    g_running = 0;
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
    .configure = layer_surface_configure,
    .closed = layer_surface_closed,
};

/* ---- Output events ---- */
static void output_geometry(void *data, struct wl_output *o, int32_t x, int32_t y,
                            int32_t pw, int32_t ph, int32_t subpixel,
                            const char *make, const char *model, int32_t transform) {
    (void)data; (void)o; (void)x; (void)y; (void)pw; (void)ph;
    (void)subpixel; (void)make; (void)model; (void)transform;
}

static void output_mode(void *data, struct wl_output *o, uint32_t flags,
                        int32_t w, int32_t h, int32_t refresh) {
    (void)o; (void)refresh;
    OutputSurface *out = data;
    if ((flags & WL_OUTPUT_MODE_CURRENT) && !out->configured) {
        out->width = w;
        out->height = h;
    }
}

static void output_done(void *data, struct wl_output *o) {
    (void)data;
    (void)o;
}

static void output_scale(void *data, struct wl_output *o, int32_t factor) {
    (void)o;
    OutputSurface *out = data;
    if (factor > 0) out->scale = factor;
}

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry,
    .mode = output_mode,
    .done = output_done,
    .scale = output_scale,
};

static void create_layer_for_output(App *app, OutputSurface *out) {
    if (out->layer_surface || !app->compositor || !app->layer_shell) return;

    out->wl_surface = wl_compositor_create_surface(app->compositor);
    if (!out->wl_surface) return;

    out->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
        app->layer_shell,
        out->wl_surface,
        out->wl_output,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        "org.omarchy.screensaver"
    );
    if (!out->layer_surface) return;

    zwlr_layer_surface_v1_set_anchor(
        out->layer_surface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT
    );
    zwlr_layer_surface_v1_set_size(out->layer_surface, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(out->layer_surface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        out->layer_surface,
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
    );
    zwlr_layer_surface_v1_add_listener(out->layer_surface, &layer_surface_listener, out);
    wl_surface_commit(out->wl_surface);
}

/* ---- Input listeners (any key, click, touch, or pointer move dismisses) ---- */
static void keyboard_keymap(void *data, struct wl_keyboard *kb, uint32_t fmt, int32_t fd, uint32_t size) {
    (void)data; (void)kb; (void)fmt; (void)size;
    close(fd);
}

static void keyboard_enter(void *data, struct wl_keyboard *kb, uint32_t serial,
                           struct wl_surface *surface, struct wl_array *keys) {
    (void)data; (void)kb; (void)serial; (void)surface; (void)keys;
}

static void keyboard_leave(void *data, struct wl_keyboard *kb, uint32_t serial, struct wl_surface *surface) {
    (void)data; (void)kb; (void)serial; (void)surface;
}

static void keyboard_key(void *data, struct wl_keyboard *kb, uint32_t serial,
                         uint32_t time_ms, uint32_t key, uint32_t state) {
    (void)kb; (void)serial; (void)time_ms; (void)key;
    App *app = data;
    if (state == WL_KEYBOARD_KEY_STATE_PRESSED && (now_sec() - app->start_time) >= 0.25) {
        g_running = 0;
    }
}

static void keyboard_modifiers(void *data, struct wl_keyboard *kb, uint32_t serial,
                               uint32_t dep, uint32_t lat, uint32_t locked, uint32_t group) {
    (void)data; (void)kb; (void)serial; (void)dep; (void)lat; (void)locked; (void)group;
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *kb, int32_t rate, int32_t delay) {
    (void)data; (void)kb; (void)rate; (void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap,
    .enter = keyboard_enter,
    .leave = keyboard_leave,
    .key = keyboard_key,
    .modifiers = keyboard_modifiers,
    .repeat_info = keyboard_repeat_info,
};

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
                          struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy) {
    (void)surface;
    App *app = data;
    /* Hide the cursor over every screensaver surface */
    wl_pointer_set_cursor(pointer, serial, NULL, 0, 0);
    app->has_pointer_origin = true;
    app->pointer_x0 = wl_fixed_to_double(sx);
    app->pointer_y0 = wl_fixed_to_double(sy);
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface) {
    (void)data; (void)pointer; (void)serial; (void)surface;
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time_ms,
                           wl_fixed_t sx, wl_fixed_t sy) {
    (void)pointer; (void)time_ms;
    App *app = data;
    if (app->no_mouse) return;
    if ((now_sec() - app->start_time) < 0.55) {
        app->has_pointer_origin = true;
        app->pointer_x0 = wl_fixed_to_double(sx);
        app->pointer_y0 = wl_fixed_to_double(sy);
        return;
    }
    double x = wl_fixed_to_double(sx);
    double y = wl_fixed_to_double(sy);
    if (!app->has_pointer_origin) {
        app->has_pointer_origin = true;
        app->pointer_x0 = x;
        app->pointer_y0 = y;
        return;
    }
    if (fabs(x - app->pointer_x0) + fabs(y - app->pointer_y0) >= 14.0) {
        g_running = 0;
    }
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial,
                           uint32_t time_ms, uint32_t button, uint32_t state) {
    (void)pointer; (void)serial; (void)time_ms; (void)button;
    App *app = data;
    if (state == WL_POINTER_BUTTON_STATE_PRESSED && (now_sec() - app->start_time) >= 0.30) {
        g_running = 0;
    }
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time_ms,
                         uint32_t axis, wl_fixed_t value) {
    (void)pointer; (void)time_ms; (void)axis; (void)value;
    App *app = data;
    if (!app->no_mouse && (now_sec() - app->start_time) >= 0.40) {
        g_running = 0;
    }
}

static void pointer_frame(void *data, struct wl_pointer *pointer) {
    (void)data; (void)pointer;
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer, uint32_t source) {
    (void)data; (void)pointer; (void)source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time_ms, uint32_t axis) {
    (void)data; (void)pointer; (void)time_ms; (void)axis;
}

static void pointer_axis_discrete(void *data, struct wl_pointer *pointer, uint32_t axis, int32_t discrete) {
    (void)data; (void)pointer; (void)axis; (void)discrete;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_enter,
    .leave = pointer_leave,
    .motion = pointer_motion,
    .button = pointer_button,
    .axis = pointer_axis,
    .frame = pointer_frame,
    .axis_source = pointer_axis_source,
    .axis_stop = pointer_axis_stop,
    .axis_discrete = pointer_axis_discrete,
};

static void touch_down(void *data, struct wl_touch *t, uint32_t serial, uint32_t time_ms,
                       struct wl_surface *surface, int32_t id, wl_fixed_t x, wl_fixed_t y) {
    (void)t; (void)serial; (void)time_ms; (void)surface; (void)id; (void)x; (void)y;
    App *app = data;
    if ((now_sec() - app->start_time) >= 0.30) g_running = 0;
}

static void touch_up(void *data, struct wl_touch *t, uint32_t serial, uint32_t time_ms, int32_t id) {
    (void)data; (void)t; (void)serial; (void)time_ms; (void)id;
}

static void touch_motion(void *data, struct wl_touch *t, uint32_t time_ms,
                         int32_t id, wl_fixed_t x, wl_fixed_t y) {
    (void)data; (void)t; (void)time_ms; (void)id; (void)x; (void)y;
}

static void touch_frame(void *data, struct wl_touch *t) { (void)data; (void)t; }
static void touch_cancel(void *data, struct wl_touch *t) { (void)data; (void)t; }

static const struct wl_touch_listener touch_listener = {
    .down = touch_down,
    .up = touch_up,
    .motion = touch_motion,
    .frame = touch_frame,
    .cancel = touch_cancel,
};

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    App *app = data;
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !app->keyboard) {
        app->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(app->keyboard, &keyboard_listener, app);
    } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && app->keyboard) {
        wl_keyboard_destroy(app->keyboard);
        app->keyboard = NULL;
    }

    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !app->pointer) {
        app->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(app->pointer, &pointer_listener, app);
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && app->pointer) {
        wl_pointer_destroy(app->pointer);
        app->pointer = NULL;
    }

    if ((caps & WL_SEAT_CAPABILITY_TOUCH) && !app->touch) {
        app->touch = wl_seat_get_touch(seat);
        wl_touch_add_listener(app->touch, &touch_listener, app);
    } else if (!(caps & WL_SEAT_CAPABILITY_TOUCH) && app->touch) {
        wl_touch_destroy(app->touch);
        app->touch = NULL;
    }
}

static void seat_name(void *data, struct wl_seat *seat, const char *name) {
    (void)data; (void)seat; (void)name;
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

/* ---- Registry ---- */
static void registry_global(void *data, struct wl_registry *registry, uint32_t name,
                            const char *interface, uint32_t version) {
    App *app = data;

    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        uint32_t v = version < 4 ? version : 4;
        app->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, v);
    } else if (strcmp(interface, wl_shm_interface.name) == 0) {
        app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        uint32_t v = version < 4 ? version : 4;
        app->layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, v);
    } else if (strcmp(interface, wl_seat_interface.name) == 0 && !app->seat) {
        uint32_t v = version < 5 ? version : 5;
        app->seat = wl_registry_bind(registry, name, &wl_seat_interface, v);
        wl_seat_add_listener(app->seat, &seat_listener, app);
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        OutputSurface *out = calloc(1, sizeof(*out));
        if (!out) return;
        out->app = app;
        out->registry_name = name;
        out->scale = 1;
        out->ready_for_frame = true;
        uint32_t v = version < 3 ? version : 3;
        out->wl_output = wl_registry_bind(registry, name, &wl_output_interface, v);
        wl_output_add_listener(out->wl_output, &output_listener, out);
        out->next = app->outputs;
        app->outputs = out;

        if (app->compositor && app->layer_shell) {
            create_layer_for_output(app, out);
        }
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name) {
    (void)registry;
    App *app = data;
    OutputSurface **pp = &app->outputs;
    while (*pp) {
        if ((*pp)->registry_name == name) {
            OutputSurface *gone = *pp;
            *pp = gone->next;
            destroy_output_surface(gone);
            return;
        }
        pp = &(*pp)->next;
    }
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static void print_usage(const char *prog) {
    printf(
        "Usage: %s [options]\n"
        "\n"
        "Native Wayland multi-monitor ASCII kaleidoscope screensaver (wlr-layer-shell).\n"
        "\n"
        "Options:\n"
        "  --glyphs MODE          auto | mixed | squares | letters | numbers | ascii (default: auto)\n"
        "  --ascii-only           Shorthand for --glyphs ascii\n"
        "  --palette NAME         auto | prism | neon | aurora | solar | ocean | candy\n"
        "  --fold N               Symmetry mirrors (2..32; default: auto)\n"
        "  --speed FLOAT          Animation speed multiplier (default: 1.0)\n"
        "  --fps N                Target frames per second (10..60, default: 30)\n"
        "  --scene-seconds FLOAT  Seconds per kaleidoscope scene (default: 16.0)\n"
        "  --seed N               Deterministic starting phase seed\n"
        "  --no-mouse             Ignore pointer motion\n"
        "  --duration FLOAT       Auto-exit after N seconds (for testing)\n"
        "  -h, --help             Show this help\n",
        prog
    );
}

int main(int argc, char **argv) {
    App app;
    memset(&app, 0, sizeof(app));
    app.glyph_mode = GLYPH_AUTO;
    app.pinned_palette = -1;
    app.pinned_fold = 0;
    app.fps = 30;
    app.speed = 1.0;
    app.scene_duration = 16.0;
    app.max_duration = 0.0;
    app.seed = (uint32_t)time(NULL) ^ (uint32_t)getpid();

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(arg, "--screensaver") == 0) {
            /* Accepted for CLI parity */
        } else if (strcmp(arg, "--ascii-only") == 0) {
            app.glyph_mode = GLYPH_ASCII;
        } else if (strcmp(arg, "--no-mouse") == 0) {
            app.no_mouse = true;
        } else if (strcmp(arg, "--glyphs") == 0 && i + 1 < argc) {
            int gm = ks_parse_glyph_mode(argv[++i]);
            if (gm < 0) {
                fprintf(stderr, "Unknown glyph mode: %s\n", argv[i]);
                return 1;
            }
            app.glyph_mode = (GlyphMode)gm;
        } else if (strcmp(arg, "--palette") == 0 && i + 1 < argc) {
            int pi = ks_parse_palette(argv[++i]);
            if (pi == -2) {
                fprintf(stderr, "Unknown palette: %s\n", argv[i]);
                return 1;
            }
            app.pinned_palette = pi;
        } else if (strcmp(arg, "--fold") == 0 && i + 1 < argc) {
            int f = atoi(argv[++i]);
            if (f < 2 || f > 32) {
                fprintf(stderr, "Invalid fold (expected 2..32): %s\n", argv[i]);
                return 1;
            }
            app.pinned_fold = f;
        } else if (strcmp(arg, "--speed") == 0 && i + 1 < argc) {
            app.speed = atof(argv[++i]);
            if (app.speed < 0.05) app.speed = 0.05;
            if (app.speed > 5.0) app.speed = 5.0;
        } else if (strcmp(arg, "--fps") == 0 && i + 1 < argc) {
            app.fps = atoi(argv[++i]);
            if (app.fps < 1) app.fps = 1;
            if (app.fps > 60) app.fps = 60;
        } else if (strcmp(arg, "--scene-seconds") == 0 && i + 1 < argc) {
            app.scene_duration = atof(argv[++i]);
            if (app.scene_duration < 2.0) app.scene_duration = 2.0;
        } else if (strcmp(arg, "--seed") == 0 && i + 1 < argc) {
            app.seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(arg, "--duration") == 0 && i + 1 < argc) {
            app.max_duration = atof(argv[++i]);
        } else {
            fprintf(stderr, "Unknown option: %s\n", arg);
            print_usage(argv[0]);
            return 1;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    app.display = wl_display_connect(NULL);
    if (!app.display) {
        fprintf(stderr, "kaleidoscope-wayland: failed to connect to Wayland display\n");
        return 1;
    }

    app.start_time = now_sec();
    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &registry_listener, &app);
    wl_display_roundtrip(app.display);

    if (!app.compositor || !app.shm || !app.layer_shell) {
        fprintf(stderr, "kaleidoscope-wayland: missing required Wayland globals (compositor/shm/wlr-layer-shell)\n");
        return 1;
    }

    /* Create an OVERLAY layer surface on every connected output */
    for (OutputSurface *out = app.outputs; out; out = out->next) {
        create_layer_for_output(&app, out);
    }
    wl_display_roundtrip(app.display);

    double phase_offset = (double)(app.seed % 1000) * 0.13;
    int scene_offset = (int)(app.seed % NUM_SCENES);
    double frame_period = 1.0 / (double)app.fps;
    double next_frame_at = now_sec();
    int wl_fd = wl_display_get_fd(app.display);

    while (g_running) {
        double t_now = now_sec();
        double elapsed = t_now - app.start_time;
        if (app.max_duration > 0.0 && elapsed >= app.max_duration) {
            break;
        }

        if (t_now >= next_frame_at) {
            double anim_t = phase_offset + elapsed * app.speed;
            for (OutputSurface *out = app.outputs; out; out = out->next) {
                render_output(out, anim_t, elapsed, scene_offset);
            }
            wl_display_flush(app.display);
            next_frame_at = t_now + frame_period;
        }

        /* Standard non-blocking Wayland poll loop */
        while (wl_display_prepare_read(app.display) != 0) {
            if (wl_display_dispatch_pending(app.display) < 0) {
                g_running = 0;
                break;
            }
        }
        if (!g_running) break;

        if (wl_display_flush(app.display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(app.display);
            break;
        }

        double wait_sec = next_frame_at - now_sec();
        int timeout_ms = (wait_sec > 0.001) ? (int)(wait_sec * 1000.0) : 1;
        if (timeout_ms > 50) timeout_ms = 50;

        struct pollfd pfd = { .fd = wl_fd, .events = POLLIN, .revents = 0 };
        int pr = poll(&pfd, 1, timeout_ms);
        if (pr > 0) {
            if (wl_display_read_events(app.display) < 0) break;
            if (wl_display_dispatch_pending(app.display) < 0) break;
        } else {
            wl_display_cancel_read(app.display);
            if (pr < 0 && errno != EINTR) break;
        }
    }

    while (app.outputs) {
        OutputSurface *next = app.outputs->next;
        destroy_output_surface(app.outputs);
        app.outputs = next;
    }
    if (app.touch) wl_touch_destroy(app.touch);
    if (app.pointer) wl_pointer_destroy(app.pointer);
    if (app.keyboard) wl_keyboard_destroy(app.keyboard);
    if (app.seat) wl_seat_destroy(app.seat);
    if (app.layer_shell) zwlr_layer_shell_v1_destroy(app.layer_shell);
    if (app.shm) wl_shm_destroy(app.shm);
    if (app.compositor) wl_compositor_destroy(app.compositor);
    if (app.registry) wl_registry_destroy(app.registry);
    wl_display_disconnect(app.display);
    return 0;
}
