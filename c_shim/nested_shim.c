#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE 1
#include "nested_shim.h"
#include "shim_internal.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>
#include <wayland-egl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "xdg-shell-client-protocol.h"

typedef struct nested_impl {
    ts_nested pub;
    struct wl_display *wl_dpy;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_surface *surface;
    struct xdg_wm_base *wm_base;
    struct xdg_surface *xsurface;
    struct xdg_toplevel *toplevel;
    struct wl_seat *seat;
    struct wl_keyboard *keyboard;
    struct wl_pointer *pointer;

    int init_configure_seen;
    struct wl_egl_window *egl_window;
    EGLDisplay egl_dpy;
    EGLSurface egl_surf;
    EGLContext egl_ctx;
    EGLConfig egl_cfg;
    bool egl_ready;

    struct xkb_context *xkb_ctx;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;
    uint32_t alt_mask, ctrl_mask, shift_mask, super_mask;

    int configured_width, configured_height;
    int current_width, current_height;
    bool closed;
    bool needs_redraw;

    int frame_cb_count;

    ts_nested_hooks hooks;
    void *user;
    ts_server *server;
} nested_impl;

static ts_nested *g_active = NULL;

static uint32_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL);
}

static int parent_xdg_surface_configure_dispatch(void *data, struct xdg_surface *xs, uint32_t serial) {
    nested_impl *ni = (nested_impl *)data;
    xdg_surface_ack_configure(xs, serial);
    if (!ni->egl_window) return 0;
    if (ni->configured_width > 0 && ni->configured_height > 0) {
        wl_egl_window_resize(ni->egl_window, ni->configured_width, ni->configured_height, 0, 0);
        ni->current_width = ni->configured_width;
        ni->current_height = ni->configured_height;
        if (ni->hooks.on_resize) ni->hooks.on_resize(ni->user, ni->current_width, ni->current_height);
    }
    ni->needs_redraw = true;
    wl_surface_commit(ni->surface);
    return 0;
}

static void parent_xdg_surface_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
    nested_impl *ni = data;
    ni->init_configure_seen = 1;
    (void)parent_xdg_surface_configure_dispatch(data, xs, serial);
}

static void parent_toplevel_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states) {
    (void)t; (void)states;
    nested_impl *ni = (nested_impl *)data;
    if (w > 0 && h > 0) {
        ni->configured_width = w;
        ni->configured_height = h;
    }
}
static void parent_toplevel_close(void *data, struct xdg_toplevel *t) {
    (void)t;
    nested_impl *ni = (nested_impl *)data;
    ni->closed = true;
    if (ni->server) ts_server_stop(ni->server);
    if (ni->hooks.on_close) ni->hooks.on_close(ni->user);
}
static void parent_toplevel_bounds(void *d, struct xdg_toplevel *t, int32_t w, int32_t h) { (void)d;(void)t;(void)w;(void)h; }
static void parent_toplevel_caps(void *d, struct xdg_toplevel *t, struct wl_array *c) { (void)d;(void)t;(void)c; }

static const struct xdg_toplevel_listener parent_tl_listener = {
    .configure = parent_toplevel_configure,
    .close = parent_toplevel_close,
    .configure_bounds = parent_toplevel_bounds,
    .wm_capabilities = parent_toplevel_caps,
};

static const struct xdg_surface_listener parent_xs_listener = {
    .configure = parent_xdg_surface_configure,
};

static void wm_base_ping(void *data, struct xdg_wm_base *wb, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wb, serial);
}
static const struct xdg_wm_base_listener parent_wm_base_listener = { .ping = wm_base_ping };

/* --- Parent pointer --- */
static void pptr_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t sx, wl_fixed_t sy) {
    (void)p; (void)serial; (void)s;
    nested_impl *ni = data;
    if (ni->hooks.on_pointer_motion) ni->hooks.on_pointer_motion(ni->user, wl_fixed_to_int(sx), wl_fixed_to_int(sy), now_ms());
}
static void pptr_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) { (void)data;(void)p;(void)serial;(void)s; }
static void pptr_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
    (void)p;
    nested_impl *ni = data;
    if (ni->hooks.on_pointer_motion) ni->hooks.on_pointer_motion(ni->user, wl_fixed_to_int(sx), wl_fixed_to_int(sy), time);
}
static void pptr_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
    (void)p; (void)serial;
    nested_impl *ni = data;
    if (ni->hooks.on_pointer_button) ni->hooks.on_pointer_button(ni->user, button, state, time);
}
static void pptr_axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value) {
    (void)p;
    nested_impl *ni = data;
    if (ni->hooks.on_pointer_axis) ni->hooks.on_pointer_axis(ni->user, axis, (int32_t)(wl_fixed_to_int(value) * 120), time);
}
static void pptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void pptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void pptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void pptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t disc) { (void)d; (void)p; (void)a; (void)disc; }
static void pptr_axis_value120(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static void pptr_axis_rel_dir(void *d, struct wl_pointer *p, uint32_t a, uint32_t dir) { (void)d; (void)p; (void)a; (void)dir; }

static const struct wl_pointer_listener parent_ptr_listener = {
    .enter = pptr_enter, .leave = pptr_leave, .motion = pptr_motion,
    .button = pptr_button, .axis = pptr_axis, .frame = pptr_frame,
    .axis_source = pptr_axis_source, .axis_stop = pptr_axis_stop,
    .axis_discrete = pptr_axis_discrete, .axis_value120 = pptr_axis_value120,
    .axis_relative_direction = pptr_axis_rel_dir,
};

/* --- Parent keyboard --- */
static void pkb_keymap(void *data, struct wl_keyboard *k, uint32_t format, int fd, uint32_t size) {
    nested_impl *ni = data;
    (void)k;
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { close(fd); return; }
    char *buf = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
    if (buf == MAP_FAILED) { close(fd); return; }
    if (!ni->xkb_ctx) ni->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap *km = xkb_keymap_new_from_string(ni->xkb_ctx, buf, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    munmap(buf, size);
    close(fd);
    if (km) {
        if (ni->xkb_state) xkb_state_unref(ni->xkb_state);
        if (ni->xkb_keymap) xkb_keymap_unref(ni->xkb_keymap);
        ni->xkb_keymap = km;
        ni->xkb_state = xkb_state_new(km);
        ni->alt_mask = xkb_keymap_mod_get_index(km, "Mod1");
        ni->ctrl_mask = xkb_keymap_mod_get_index(km, "Control");
        ni->shift_mask = xkb_keymap_mod_get_index(km, "Shift");
        ni->super_mask = xkb_keymap_mod_get_index(km, "Mod4");
    }
}

static void pkb_enter(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s, struct wl_array *keys) {
    (void)k; (void)serial; (void)s; (void)keys;
    nested_impl *ni = data;
    /* Reset xkb state on focus enter to avoid stuck modifier masks */
    if (ni->xkb_state) {
        xkb_state_unref(ni->xkb_state);
        ni->xkb_state = ni->xkb_keymap ? xkb_state_new(ni->xkb_keymap) : NULL;
    }
}
static void pkb_leave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s) {
    (void)k; (void)serial; (void)s; (void)data;
}

static void pkb_key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
    (void)k; (void)serial;
    nested_impl *ni = data;
    if (!ni->xkb_state) return;
    uint32_t xkb_key = key + 8; /* X11/wayland keycode convention */
    enum xkb_key_direction dir = state == WL_KEYBOARD_KEY_STATE_PRESSED ? XKB_KEY_DOWN : XKB_KEY_UP;
    xkb_state_update_key(ni->xkb_state, xkb_key, dir);
    xkb_keysym_t sym = xkb_state_key_get_one_sym(ni->xkb_state, xkb_key);
    char utf8[16] = {0};
    int len = xkb_keysym_to_utf8(sym, utf8, sizeof(utf8));
    if (len <= 0 || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_BackSpace || sym == XKB_KEY_Tab) {
        if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { utf8[0] = '\r'; utf8[1] = 0; }
        else if (sym == XKB_KEY_BackSpace) { utf8[0] = '\b'; utf8[1] = 0; }
        else if (sym == XKB_KEY_Tab) { utf8[0] = '\t'; utf8[1] = 0; }
        else utf8[0] = 0;
    }

    uint32_t depressed = xkb_state_serialize_mods(ni->xkb_state, XKB_STATE_MODS_DEPRESSED);
    uint32_t latched = xkb_state_serialize_mods(ni->xkb_state, XKB_STATE_MODS_LATCHED);
    uint32_t locked = xkb_state_serialize_mods(ni->xkb_state, XKB_STATE_MODS_LOCKED);
    uint32_t group = xkb_state_serialize_layout(ni->xkb_state, XKB_STATE_LAYOUT_EFFECTIVE);

    bool alt_held = (ni->alt_mask != XKB_MOD_INVALID) && (xkb_state_mod_index_is_active(ni->xkb_state, ni->alt_mask, XKB_STATE_MODS_DEPRESSED) > 0);

    /* If Alt is held, tessera consumes the key for WM bindings (also send modified release-free path to Odin).
       We still report to Odin which decides to consume or forward. */
    if (ni->hooks.on_key) ni->hooks.on_key(ni->user, key, state, time, sym, (alt_held || utf8[0] == 0) ? NULL : utf8);
    if (ni->hooks.on_modifiers) {
        uint32_t alt_b = (ni->alt_mask != XKB_MOD_INVALID) ? (xkb_state_mod_index_is_active(ni->xkb_state, ni->alt_mask, XKB_STATE_MODS_DEPRESSED) != 0) : 0;
        uint32_t ctrl_b = (ni->ctrl_mask != XKB_MOD_INVALID) ? (xkb_state_mod_index_is_active(ni->xkb_state, ni->ctrl_mask, XKB_STATE_MODS_DEPRESSED) != 0) : 0;
        uint32_t shift_b = (ni->shift_mask != XKB_MOD_INVALID) ? (xkb_state_mod_index_is_active(ni->xkb_state, ni->shift_mask, XKB_STATE_MODS_DEPRESSED) != 0) : 0;
        uint32_t super_b = (ni->super_mask != XKB_MOD_INVALID) ? (xkb_state_mod_index_is_active(ni->xkb_state, ni->super_mask, XKB_STATE_MODS_DEPRESSED) != 0) : 0;
        (void)super_b;
        ni->hooks.on_modifiers(ni->user, depressed, latched, locked, group, alt_b, ctrl_b, shift_b);
    }
}

static void pkb_modifiers(void *data, struct wl_keyboard *k, uint32_t serial,
                          uint32_t mods_dep, uint32_t mods_lat, uint32_t mods_lock, uint32_t group) {
    (void)k; (void)serial;
    nested_impl *ni = data;
    if (ni->xkb_state) {
        xkb_state_update_mask(ni->xkb_state, mods_dep, mods_lat, mods_lock, 0, 0, group);
        if (ni->hooks.on_modifiers) {
            uint32_t alt_b = (ni->alt_mask != XKB_MOD_INVALID) ? (xkb_state_mod_index_is_active(ni->xkb_state, ni->alt_mask, XKB_STATE_MODS_DEPRESSED) != 0) : 0;
            uint32_t ctrl_b = (ni->ctrl_mask != XKB_MOD_INVALID) ? (xkb_state_mod_index_is_active(ni->xkb_state, ni->ctrl_mask, XKB_STATE_MODS_DEPRESSED) != 0) : 0;
            uint32_t shift_b = (ni->shift_mask != XKB_MOD_INVALID) ? (xkb_state_mod_index_is_active(ni->xkb_state, ni->shift_mask, XKB_STATE_MODS_DEPRESSED) != 0) : 0;
            uint32_t super_b = (ni->super_mask != XKB_MOD_INVALID) ? (xkb_state_mod_index_is_active(ni->xkb_state, ni->super_mask, XKB_STATE_MODS_DEPRESSED) != 0) : 0;
            (void)super_b;
            ni->hooks.on_modifiers(ni->user, mods_dep, mods_lat, mods_lock, group, alt_b, ctrl_b, shift_b);
        }
    }
}
static void pkb_repeat_info(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) { (void)d;(void)k;(void)rate;(void)delay; }

static const struct wl_keyboard_listener parent_kb_listener = {
    .keymap = pkb_keymap, .enter = pkb_enter, .leave = pkb_leave,
    .key = pkb_key, .modifiers = pkb_modifiers, .repeat_info = pkb_repeat_info,
};

static void pseat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    nested_impl *ni = data;
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !ni->keyboard) {
        ni->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(ni->keyboard, &parent_kb_listener, ni);
    }
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !ni->pointer) {
        ni->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(ni->pointer, &parent_ptr_listener, ni);
    }
}
static void pseat_name(void *d, struct wl_seat *s, const char *name) { (void)d;(void)s;(void)name; }
static const struct wl_seat_listener parent_seat_listener = { .capabilities = pseat_capabilities, .name = pseat_name };

static void registry_global(void *data, struct wl_registry *reg, uint32_t name, const char *interface, uint32_t version) {
    nested_impl *ni = data;
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        uint32_t v = version < 4 ? version : 4;
        ni->compositor = wl_registry_bind(reg, name, &wl_compositor_interface, v);
    } else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
        uint32_t v = version < 4 ? version : 4;
        ni->wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, v);
        xdg_wm_base_add_listener(ni->wm_base, &parent_wm_base_listener, ni);
    } else if (strcmp(interface, wl_seat_interface.name) == 0) {
        uint32_t v = version < 7 ? version : 7;
        ni->seat = wl_registry_bind(reg, name, &wl_seat_interface, v);
        wl_seat_add_listener(ni->seat, &parent_seat_listener, ni);
    }
}
static void registry_global_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d;(void)r;(void)n; }
static const struct wl_registry_listener reg_listener = { .global = registry_global, .global_remove = registry_global_remove };

ts_nested *ts_nested_create(int w, int h, const char *title) {
    nested_impl *ni = calloc(1, sizeof(*ni));
    if (!ni) return NULL;
    ni->configured_width = w;
    ni->configured_height = h;
    ni->current_width = w;
    ni->current_height = h;
    ni->egl_dpy = EGL_NO_DISPLAY;
    ni->egl_surf = EGL_NO_SURFACE;
    ni->egl_ctx = EGL_NO_CONTEXT;

    ni->wl_dpy = wl_display_connect(NULL);
    if (!ni->wl_dpy) { free(ni); return NULL; }
    ni->registry = wl_display_get_registry(ni->wl_dpy);
    wl_registry_add_listener(ni->registry, &reg_listener, ni);
    if (wl_display_roundtrip(ni->wl_dpy) < 0 || !ni->compositor || !ni->wm_base) {
        wl_display_disconnect(ni->wl_dpy);
        free(ni);
        return NULL;
    }

    ni->surface = wl_compositor_create_surface(ni->compositor);
    ni->xsurface = xdg_wm_base_get_xdg_surface(ni->wm_base, ni->surface);
    xdg_surface_add_listener(ni->xsurface, &parent_xs_listener, ni);
    ni->toplevel = xdg_surface_get_toplevel(ni->xsurface);
    xdg_toplevel_add_listener(ni->toplevel, &parent_tl_listener, ni);
    xdg_toplevel_set_title(ni->toplevel, title ? title : "tessera");
    xdg_toplevel_set_app_id(ni->toplevel, "tessera");

    ni->pub.internal = ni;
    g_active = &ni->pub;

    /* Initial commit with no buffer to trigger configure */
    wl_surface_commit(ni->surface);
    wl_display_roundtrip(ni->wl_dpy);

    if (!ni->init_configure_seen || ni->configured_width <= 0 || ni->configured_height <= 0) {
        wl_display_disconnect(ni->wl_dpy);
        free(ni);
        return NULL;
    }
    return &ni->pub;
}

int ts_nested_init_egl(ts_nested *n) {
    if (!n || !n->internal) return -1;
    nested_impl *ni = (nested_impl *)n->internal;
    ni->egl_window = wl_egl_window_create(ni->surface, ni->configured_width, ni->configured_height);
    if (!ni->egl_window) return -2;

    ni->egl_dpy = eglGetDisplay((EGLNativeDisplayType)ni->wl_dpy);
    if (ni->egl_dpy == EGL_NO_DISPLAY) return -3;
    if (!eglInitialize(ni->egl_dpy, NULL, NULL)) return -4;
    if (!eglBindAPI(EGL_OPENGL_ES_API)) return -5;

    static const EGLint config_attribs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLint num_config = 0;
    if (!eglChooseConfig(ni->egl_dpy, config_attribs, &ni->egl_cfg, 1, &num_config) || num_config < 1) {
        return -6;
    }
    static const EGLint ctx_attribs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    ni->egl_ctx = eglCreateContext(ni->egl_dpy, ni->egl_cfg, EGL_NO_CONTEXT, ctx_attribs);
    if (ni->egl_ctx == EGL_NO_CONTEXT) return -7;

    ni->egl_surf = eglCreateWindowSurface(ni->egl_dpy, ni->egl_cfg, (EGLNativeWindowType)ni->egl_window, NULL);
    if (ni->egl_surf == EGL_NO_SURFACE) return -8;
    if (!eglMakeCurrent(ni->egl_dpy, ni->egl_surf, ni->egl_surf, ni->egl_ctx)) return -9;
    eglSwapInterval(ni->egl_dpy, 1);
    ni->egl_ready = true;
    return 0;
}

void ts_nested_make_current(ts_nested *n) {
    if (!n || !n->internal) return;
    nested_impl *ni = (nested_impl *)n->internal;
    if (ni->egl_ready) eglMakeCurrent(ni->egl_dpy, ni->egl_surf, ni->egl_surf, ni->egl_ctx);
}

void ts_nested_swap_buffers(ts_nested *n) {
    if (!n || !n->internal) return;
    nested_impl *ni = (nested_impl *)n->internal;
    if (ni->egl_ready) {
        eglSwapBuffers(ni->egl_dpy, ni->egl_surf);
        wl_display_flush(ni->wl_dpy);
        ni->needs_redraw = false;
        if (ni->hooks.on_frame_done) ni->hooks.on_frame_done(ni->user);
    }
}

void ts_nested_attach_hooks(ts_nested *n, const ts_nested_hooks *hooks, void *user, void *ts_server_ptr) {
    if (!n || !n->internal) return;
    nested_impl *ni = (nested_impl *)n->internal;
    if (hooks) ni->hooks = *hooks;
    ni->user = user;
    ni->server = (ts_server *)ts_server_ptr;
}

int ts_nested_get_fd(ts_nested *n) {
    if (!n || !n->internal) return -1;
    nested_impl *ni = (nested_impl *)n->internal;
    return wl_display_get_fd(ni->wl_dpy);
}

void ts_nested_flush_requests(ts_nested *n) {
    if (!n || !n->internal) return;
    nested_impl *ni = (nested_impl *)n->internal;
    wl_display_flush(ni->wl_dpy);
}

/* Safe non-blocking parent event read that cooperates with libwayland's internal
   reader coordination (used by Mesa EGL as well). Never calls read_events without prepare_read. */
static void drain_parent_events(nested_impl *ni) {
    if (!ni || ni->closed) return;
    wl_display_flush(ni->wl_dpy);

    if (wl_display_prepare_read(ni->wl_dpy) != 0) {
        /* Another thread currently owns the read slot; just dispatch what is already queued. */
        wl_display_dispatch_pending(ni->wl_dpy);
        return;
    }

    struct pollfd pfd = { .fd = wl_display_get_fd(ni->wl_dpy), .events = POLLIN, .revents = 0 };
    int r;
    do { r = poll(&pfd, 1, 0); } while (r < 0 && errno == EINTR);

    if (r > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
        if (wl_display_read_events(ni->wl_dpy) < 0) {
            ni->closed = true;
            if (ni->server) ts_server_stop(ni->server);
            if (ni->hooks.on_close) ni->hooks.on_close(ni->user);
            return;
        }
        wl_display_dispatch_pending(ni->wl_dpy);
    } else {
        wl_display_cancel_read(ni->wl_dpy);
    }
}

int ts_nested_on_event_loop_fd(int fd, uint32_t mask, void *data) {
    (void)fd;
    nested_impl *ni = (nested_impl *)data;
    if (mask & WL_EVENT_READABLE) {
        drain_parent_events(ni);
    }
    if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
        ni->closed = true;
        if (ni->server) ts_server_stop(ni->server);
        if (ni->hooks.on_close) ni->hooks.on_close(ni->user);
    }
    wl_display_flush(ni->wl_dpy);
    return 0;
}

bool ts_nested_is_closed(ts_nested *n) {
    if (!n || !n->internal) return true;
    return ((nested_impl *)n->internal)->closed;
}

void ts_nested_request_redraw(ts_nested *n) {
    if (!n || !n->internal) return;
    nested_impl *ni = (nested_impl *)n->internal;
    ni->needs_redraw = true;
}

struct loop_integration {
    nested_impl *ni;
    int (*redraw_cb)(void *user);
    void *user;
    uint64_t last_ping_ms;
};

static int loop_parent_fd_cb(int fd, uint32_t mask, void *data) {
    struct loop_integration *li = (struct loop_integration *)data;
    return ts_nested_on_event_loop_fd(fd, mask, li->ni);
}

static int loop_redraw_timer_cb(void *data) {
    struct loop_integration *li = (struct loop_integration *)data;
    drain_parent_events(li->ni);
    if (li->ni->closed) {
        if (li->ni->server) ts_server_stop(li->ni->server);
        return -1;
    }
    if (li->ni->needs_redraw) {
        li->ni->needs_redraw = false;
        if (li->redraw_cb) li->redraw_cb(li->user);
    }
    return 0;
}

static int loop_ping_timer_cb(void *data) {
    struct loop_integration *li = (struct loop_integration *)data;
    if (li->ni->closed) return -1;
    if (li->ni->server) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t now_ms = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
        ts_xdg_tick_pings(li->ni->server, now_ms);
    }
    return 0;
}

int ts_nested_start_loop_integrations(ts_nested *n, void *server_ptr,
                                      int (*redraw_cb)(void *user), void *user) {
    if (!n || !n->internal || !server_ptr) return -1;
    nested_impl *ni = (nested_impl *)n->internal;
    ts_server *srv = (ts_server *)server_ptr;
    struct loop_integration *li = calloc(1, sizeof(*li));
    if (!li) return -2;
    li->ni = ni;
    li->redraw_cb = redraw_cb;
    li->user = user;

    struct wl_event_loop *loop = wl_display_get_event_loop(srv->display);
    int pfd = wl_display_get_fd(ni->wl_dpy);
    struct wl_event_source *fd_src = wl_event_loop_add_fd(loop, pfd, WL_EVENT_READABLE, loop_parent_fd_cb, li);
    if (!fd_src) { free(li); return -3; }

    ts_server_add_timer(srv, 8, loop_redraw_timer_cb, li);
    ts_server_add_timer(srv, 1000, loop_ping_timer_cb, li);
    ni->server = srv;
    return 0;
}

int ts_nested_mod_active(ts_nested *n, int which) {
    if (!n || !n->internal) return 0;
    nested_impl *ni = (nested_impl *)n->internal;
    if (!ni->xkb_state) return 0;
    uint32_t idx = (which == 1) ? ni->super_mask : ni->alt_mask;
    if (idx == XKB_MOD_INVALID) return 0;
    return xkb_state_mod_index_is_active(ni->xkb_state, idx, XKB_STATE_MODS_DEPRESSED) > 0 ? 1 : 0;
}

int ts_spawn_command(const char *server_socket_name, const char *command) {
    if (!command || !command[0]) return -1;
    char *argv[] = { (char *)"sh", (char *)"-c", (char *)command, NULL };
    return ts_spawn_client(server_socket_name, "sh", argv);
}

int ts_spawn_client(const char *server_socket_name, const char *command, char *const argv[]) {
    if (!command) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        /* Child: reset signal handlers to default and point to our Wayland server */
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        if (server_socket_name && server_socket_name[0]) {
            setenv("WAYLAND_DISPLAY", server_socket_name, 1);
        }
        unsetenv("DISPLAY"); /* avoid XWayland fallback; force native Wayland */
        if (argv) {
            execvp(command, argv);
        } else {
            execlp(command, command, (char *)NULL);
        }
        _exit(127);
    }
    return (int)pid;
}

void ts_nested_destroy(ts_nested *n) {
    if (!n || !n->internal) return;
    nested_impl *ni = (nested_impl *)n->internal;
    if (ni->egl_dpy != EGL_NO_DISPLAY) {
        eglMakeCurrent(ni->egl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (ni->egl_surf != EGL_NO_SURFACE) eglDestroySurface(ni->egl_dpy, ni->egl_surf);
        if (ni->egl_ctx != EGL_NO_CONTEXT) eglDestroyContext(ni->egl_dpy, ni->egl_ctx);
        eglTerminate(ni->egl_dpy);
    }
    if (ni->egl_window) wl_egl_window_destroy(ni->egl_window);
    if (ni->toplevel) xdg_toplevel_destroy(ni->toplevel);
    if (ni->xsurface) xdg_surface_destroy(ni->xsurface);
    if (ni->surface) wl_surface_destroy(ni->surface);
    if (ni->keyboard) wl_keyboard_destroy(ni->keyboard);
    if (ni->pointer) wl_pointer_destroy(ni->pointer);
    if (ni->seat) wl_seat_destroy(ni->seat);
    if (ni->wm_base) xdg_wm_base_destroy(ni->wm_base);
    if (ni->compositor) wl_compositor_destroy(ni->compositor);
    if (ni->registry) wl_registry_destroy(ni->registry);
    if (ni->wl_dpy) wl_display_disconnect(ni->wl_dpy);
    if (ni->xkb_state) xkb_state_unref(ni->xkb_state);
    if (ni->xkb_keymap) xkb_keymap_unref(ni->xkb_keymap);
    if (ni->xkb_ctx) xkb_context_unref(ni->xkb_ctx);
    if (g_active == &ni->pub) g_active = NULL;
    free(ni);
}
