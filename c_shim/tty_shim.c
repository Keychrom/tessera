/* M4: Native TTY backend (libseat + libdrm atomic/KMS + GBM + EGL + libinput + xkbcommon).
 *
 * Safety properties:
 * - DRM master and evdev fds are opened only through libseat (seatd/logind/builtin).
 * - Seat disable drops input (libinput_suspend) and drops DRM master; devices are
 *   re-acquired and modeset is re-applied on seat enable.
 * - On normal exit, signal exit (via ts_server_run_loop teardown) or fatal error,
 *   ts_tty_destroy() restores the saved CRTC state, releases all GBM/EGL buffers
 *   and closes libseat (which releases DRM master and restores VT).
 */
#define _GNU_SOURCE 1
#include "tty_shim.h"
#include "shim_internal.h"
#include "nested_shim.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <libseat.h>
#include <libudev.h>
#include <libinput.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <gbm.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#define MAX_TRACKED_FB 32
#define MAX_INPUT_PATHS 256
#define MAX_LOCKED_BOS 16

struct tracked_fb {
    struct gbm_bo *bo;
    uint32_t fb_id;
    int active;
};

struct tty_impl {
    struct libseat *seat;
    int seat_enabled;
    int seat_device_id;      /* libseat device id for DRM */
    int drm_fd;
    char drm_path[128];

    int out_w, out_h;
    uint32_t crtc_id, connector_id, plane_id;
    uint32_t crtc_mask;
    uint64_t crtc_index;
    drmModeCrtc *saved_crtc;
    drmModeModeInfo mode_info;
    uint32_t mode_blob_id;
    struct gbm_device *gbm;
    struct gbm_surface *gbm_surf;
    uint32_t bo_format;

    /* Atomic/KMS property ids */
    uint32_t prop_conn_crtc_id;
    uint32_t prop_crtc_active, prop_crtc_mode_id;
    uint32_t prop_plane_fb_id, prop_plane_crtc_id;
    uint32_t prop_plane_src_x, prop_plane_src_y, prop_plane_src_w, prop_plane_src_h;
    uint32_t prop_plane_crtc_x, prop_plane_crtc_y, prop_plane_crtc_w, prop_plane_crtc_h;
    uint32_t prop_plane_type;

    EGLDisplay egl_dpy;
    EGLConfig egl_cfg;
    EGLContext egl_ctx;
    EGLSurface egl_surf;
    int egl_ready;

    struct tracked_fb fbs[MAX_TRACKED_FB];
    struct gbm_bo *front_bo;
    struct gbm_bo *next_bo;
    struct gbm_bo *locked_bos[MAX_LOCKED_BOS];
    int flip_pending;
    int modeset_done;

    /* libinput */
    struct udev *udev;
    struct libinput *li;
    int input_fd;
    int input_suspended;
    int li_fds[64];
    int li_dev_ids[64];

    /* xkb state for compositor keybindings */
    struct xkb_state *xkb_state;
    xkb_mod_mask_t alt_mask, ctrl_mask, shift_mask, super_mask;

    int ptr_x, ptr_y;
    int closed;
    int needs_redraw;

    ts_tty_hooks hooks;
    void *user;
    ts_server *server;
    void *server_ptr;
    int (*redraw_cb)(void *user);
    void *redraw_user;

    void *src_seat, *src_input, *src_drm;
};

static struct tty_impl *g_t = NULL;

static uint32_t tty_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL);
}

static int tty_alt_held(void) {
    return g_t && g_t->xkb_state && g_t->alt_mask != XKB_MOD_INVALID &&
           xkb_state_mod_index_is_active(g_t->xkb_state, g_t->alt_mask, XKB_STATE_MODS_DEPRESSED) > 0;
}

static uint32_t tty_prop_id(int fd, uint32_t obj_id, uint32_t obj_type, const char *name) {
    drmModeObjectPropertiesPtr props = drmModeObjectGetProperties(fd, obj_id, obj_type);
    if (!props) return 0;
    uint32_t found = 0;
    for (uint32_t i = 0; i < props->count_props; i++) {
        drmModePropertyPtr p = drmModeGetProperty(fd, props->props[i]);
        if (!p) continue;
        if (strcmp(p->name, name) == 0) found = p->prop_id;
        drmModeFreeProperty(p);
        if (found) break;
    }
    drmModeFreeObjectProperties(props);
    return found;
}

static int tty_add_prop(drmModeAtomicReqPtr req, uint32_t obj, uint32_t prop, uint64_t val) {
    if (!prop) return -1;
    return drmModeAtomicAddProperty(req, obj, prop, val) < 0 ? -1 : 0;
}

static int tty_find_primary_plane(struct tty_impl *t) {
    drmModePlaneResPtr pres = drmModeGetPlaneResources(t->drm_fd);
    if (!pres) return -1;
    uint32_t found = 0;
    uint32_t ptype_prop = 0;
    for (uint32_t i = 0; i < pres->count_planes && !found; i++) {
        drmModePlanePtr p = drmModeGetPlane(t->drm_fd, pres->planes[i]);
        if (!p) continue;
        if (!(p->possible_crtcs & (1u << t->crtc_index))) {
            drmModeFreePlane(p);
            continue;
        }
        if (!ptype_prop) ptype_prop = tty_prop_id(t->drm_fd, p->plane_id, DRM_MODE_OBJECT_PLANE, "type");
        uint64_t ptype = DRM_PLANE_TYPE_PRIMARY;
        if (ptype_prop) {
            drmModeObjectPropertiesPtr props = drmModeObjectGetProperties(t->drm_fd, p->plane_id, DRM_MODE_OBJECT_PLANE);
            if (props) {
                for (uint32_t j = 0; j < props->count_props; j++) {
                    if (props->props[j] == ptype_prop) ptype = props->prop_values[j];
                }
                drmModeFreeObjectProperties(props);
            }
        }
        if (ptype == DRM_PLANE_TYPE_PRIMARY) found = p->plane_id;
        drmModeFreePlane(p);
    }
    drmModeFreePlaneResources(pres);
    if (!found) return -1;
    t->plane_id = found;
    return 0;
}

/* ---------------- KMS / GBM present ---------------- */

/* All BOs ever locked from gbm_surface and not yet returned to it live in locked_bos. */

static void release_unlocked_bos(struct tty_impl *t, struct gbm_bo *keep_front, struct gbm_bo *keep_inflight) {
    if (!t || !t->gbm_surf) return;
    for (int i = 0; i < MAX_LOCKED_BOS; i++) {
        struct gbm_bo *b = t->locked_bos[i];
        if (!b || b == keep_front || b == keep_inflight) continue;
        gbm_surface_release_buffer(t->gbm_surf, b);
        t->locked_bos[i] = NULL;
    }
}

static void page_flip_done(int fd, unsigned int sequence, unsigned int tv_sec, unsigned int tv_usec, uint32_t crtc_id, void *user_data) {
    (void)fd; (void)sequence; (void)crtc_id;
    struct tty_impl *t = (struct tty_impl *)user_data;
    if (!t) return;
    if (t->server && tv_sec != 0) {
        ts_server_notify_vblank_ns(t->server, (uint64_t)tv_sec * 1000000000ULL + (uint64_t)tv_usec * 1000ULL);
    }
    t->flip_pending = 0;
    if (t->next_bo) {
        t->front_bo = t->next_bo;
        t->next_bo = NULL;
    }
    release_unlocked_bos(t, t->front_bo, NULL);
    if (t->needs_redraw && t->redraw_cb && t->seat_enabled) {
        t->needs_redraw = 0;
        t->redraw_cb(t->redraw_user);
    }
}

static drmEventContext g_drm_ev_ctx = {
    .version = DRM_EVENT_CONTEXT_VERSION,
    .vblank_handler = NULL,
    .page_flip_handler = NULL,
    .page_flip_handler2 = page_flip_done,
};

static uint32_t fb_for_bo(struct tty_impl *t, struct gbm_bo *bo) {
    for (int i = 0; i < MAX_TRACKED_FB; i++) {
        if (t->fbs[i].active && t->fbs[i].bo == bo) return t->fbs[i].fb_id;
    }
    int slot = -1;
    for (int i = 0; i < MAX_TRACKED_FB; i++) {
        if (!t->fbs[i].active) { slot = i; break; }
    }
    if (slot < 0) slot = 0; /* fallback: recycle slot 0 */
    if (t->fbs[slot].active && t->fbs[slot].fb_id) {
        drmModeRmFB(t->drm_fd, t->fbs[slot].fb_id);
        t->fbs[slot].active = 0;
    }
    uint32_t handle = gbm_bo_get_handle(bo).u32;
    uint32_t pitch = gbm_bo_get_stride(bo);
    uint32_t fb_id = 0;
    int rc = drmModeAddFB2(t->drm_fd, gbm_bo_get_width(bo), gbm_bo_get_height(bo),
                           t->bo_format, &handle, &pitch, &(uint32_t){0}, &fb_id, 0);
    if (rc != 0) {
        fprintf(stderr, "[tty] drmModeAddFB2 failed: %s\n", strerror(-rc));
        return 0;
    }
    t->fbs[slot].bo = bo;
    t->fbs[slot].fb_id = fb_id;
    t->fbs[slot].active = 1;
    return fb_id;
}

static int present_bo(struct tty_impl *t, struct gbm_bo *bo, int do_modeset) {
    if (!bo) return -1;
    uint32_t fb_id = fb_for_bo(t, bo);
    if (!fb_id) return -2;

    int rc = -1;
    int use_atomic = (t->prop_plane_fb_id != 0);
    uint32_t flags = 0;
    if (use_atomic) {
        drmModeAtomicReqPtr req = drmModeAtomicAlloc();
        if (!req) {
            use_atomic = 0;
        } else {
            if (do_modeset) {
                tty_add_prop(req, t->connector_id, t->prop_conn_crtc_id, t->crtc_id);
                tty_add_prop(req, t->crtc_id, t->prop_crtc_active, 1);
                tty_add_prop(req, t->crtc_id, t->prop_crtc_mode_id, t->mode_blob_id);
            }
            tty_add_prop(req, t->plane_id, t->prop_plane_fb_id, fb_id);
            tty_add_prop(req, t->plane_id, t->prop_plane_crtc_id, t->crtc_id);
            tty_add_prop(req, t->plane_id, t->prop_plane_src_x, 0);
            tty_add_prop(req, t->plane_id, t->prop_plane_src_y, 0);
            tty_add_prop(req, t->plane_id, t->prop_plane_src_w, (uint64_t)t->out_w << 16);
            tty_add_prop(req, t->plane_id, t->prop_plane_src_h, (uint64_t)t->out_h << 16);
            tty_add_prop(req, t->plane_id, t->prop_plane_crtc_x, 0);
            tty_add_prop(req, t->plane_id, t->prop_plane_crtc_y, 0);
            tty_add_prop(req, t->plane_id, t->prop_plane_crtc_w, (uint64_t)t->out_w);
            tty_add_prop(req, t->plane_id, t->prop_plane_crtc_h, (uint64_t)t->out_h);

            uint32_t flags = do_modeset ? DRM_MODE_ATOMIC_ALLOW_MODESET : (DRM_MODE_ATOMIC_NONBLOCK | DRM_MODE_PAGE_FLIP_EVENT);
            rc = drmModeAtomicCommit(t->drm_fd, req, flags, t);
            drmModeAtomicFree(req);
            if (rc != 0 && !do_modeset) {
                /* Retry without NONBLOCK if driver rejected non-blocking commit (e.g. EBUSY). */
                flags = DRM_MODE_ATOMIC_ALLOW_MODESET;
                req = drmModeAtomicAlloc();
                if (req) {
                    tty_add_prop(req, t->plane_id, t->prop_plane_fb_id, fb_id);
                    tty_add_prop(req, t->plane_id, t->prop_plane_crtc_id, t->crtc_id);
                    tty_add_prop(req, t->plane_id, t->prop_plane_src_x, 0);
                    tty_add_prop(req, t->plane_id, t->prop_plane_src_y, 0);
                    tty_add_prop(req, t->plane_id, t->prop_plane_src_w, (uint64_t)t->out_w << 16);
                    tty_add_prop(req, t->plane_id, t->prop_plane_src_h, (uint64_t)t->out_h << 16);
                    tty_add_prop(req, t->plane_id, t->prop_plane_crtc_x, 0);
                    tty_add_prop(req, t->plane_id, t->prop_plane_crtc_y, 0);
                    tty_add_prop(req, t->plane_id, t->prop_plane_crtc_w, (uint64_t)t->out_w);
                    tty_add_prop(req, t->plane_id, t->prop_plane_crtc_h, (uint64_t)t->out_h);
                    rc = drmModeAtomicCommit(t->drm_fd, req, flags, NULL);
                    drmModeAtomicFree(req);
                }
            }
        }
        if (rc == 0) {
            t->modeset_done = 1;
            t->flip_pending = (flags & DRM_MODE_PAGE_FLIP_EVENT) ? 1 : 0;
            if (!t->flip_pending) {
                t->front_bo = t->next_bo;
                t->next_bo = NULL;
                release_unlocked_bos(t, t->front_bo, NULL);
            }
            return 0;
        }
    }
    if (do_modeset || !use_atomic) {
        uint32_t conn_id = t->connector_id;
        rc = drmModeSetCrtc(t->drm_fd, t->crtc_id, fb_id, 0, 0, &conn_id, 1, &t->mode_info);
        if (rc != 0) {
            fprintf(stderr, "[tty] modeset failed: %s\n", strerror(errno));
            return -3;
        }
        t->modeset_done = 1;
        t->flip_pending = 0;
        t->front_bo = t->next_bo;
        t->next_bo = NULL;
        release_unlocked_bos(t, t->front_bo, NULL);
        return 0;
    }
    return -3;
}

/* ---------------- Seat callbacks ---------------- */

static void seat_enable_cb(struct libseat *seat, void *data) {
    struct tty_impl *t = (struct tty_impl *)data;
    if (!t) return;
    t->seat_enabled = 1;
    if (t->li && t->input_suspended) {
        libinput_resume(t->li);
        t->input_suspended = 0;
    }
    t->modeset_done = 0;
    t->needs_redraw = 1;
    if (t->redraw_cb) t->redraw_cb(t->redraw_user);
}

static void seat_disable_cb(struct libseat *seat, void *data) {
    struct tty_impl *t = (struct tty_impl *)data;
    if (!t) return;
    t->seat_enabled = 0;
    if (t->li && !t->input_suspended) {
        libinput_suspend(t->li);
        t->input_suspended = 1;
    }
    /* Release front buffer reference before dropping master. */
    if (t->front_bo && t->gbm_surf) {
        gbm_surface_release_buffer(t->gbm_surf, t->front_bo);
        t->front_bo = NULL;
    }
    if (t->next_bo && t->gbm_surf) {
        gbm_surface_release_buffer(t->gbm_surf, t->next_bo);
        t->next_bo = NULL;
    }
    release_unlocked_bos(t, NULL, NULL);
    t->modeset_done = 0;
    t->flip_pending = 0;
    libseat_disable_seat(seat);
}

static const struct libseat_seat_listener g_seat_listener = {
    .enable_seat = seat_enable_cb,
    .disable_seat = seat_disable_cb,
};

/* ---------------- libinput ---------------- */

static int li_open_restricted(const char *path, int flags, void *user_data) {
    struct tty_impl *t = (struct tty_impl *)user_data;
    if (!t || !t->seat) return -1;
    int fd = -1;
    int dev_id = libseat_open_device(t->seat, path, &fd);
    if (dev_id < 0 || fd < 0) return -1;
    for (int i = 0; i < 64; i++) {
        if (t->li_fds[i] <= 0) { t->li_fds[i] = fd; t->li_dev_ids[i] = dev_id; break; }
    }
    return fd;
}

static int find_li_dev_id(int fd, int *dev_id_out) {
    if (!g_t || !g_t->seat) return 0;
    /* libinput fds share no other table here; close via libseat_open_device mapping:
       we store the most recent dev_id per fd in a tiny array in tty_impl below. */
    for (int i = 0; i < 64; i++) {
        if (g_t->li_fds[i] == fd) { *dev_id_out = g_t->li_dev_ids[i]; return 1; }
    }
    return 0;
}

static void li_close_restricted(int fd, void *user_data) {
    struct tty_impl *t = (struct tty_impl *)user_data;
    if (fd < 0) return;
    int dev_id = -1;
    if (t && find_li_dev_id(fd, &dev_id) && t->seat && dev_id >= 0) {
        libseat_close_device(t->seat, dev_id);
        for (int i = 0; i < 64; i++) if (t->li_fds[i] == fd) t->li_fds[i] = -1;
    } else {
        close(fd);
    }
}

static const struct libinput_interface g_li_iface = {
    .open_restricted = li_open_restricted,
    .close_restricted = li_close_restricted,
};

static void tty_handle_key(struct tty_impl *t, uint32_t key, uint32_t state, uint32_t time_ms) {
    if (!t->xkb_state) return;
    uint32_t xkb_key = key + 8;
    enum xkb_key_direction dir = state == 1 ? XKB_KEY_DOWN : XKB_KEY_UP;
    xkb_state_update_key(t->xkb_state, xkb_key, dir);
    xkb_keysym_t sym = xkb_state_key_get_one_sym(t->xkb_state, xkb_key);
    char utf8[16] = {0};
    int len = xkb_keysym_to_utf8(sym, utf8, sizeof(utf8));
    if (len <= 0 || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_BackSpace || sym == XKB_KEY_Tab) {
        if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { utf8[0] = '\r'; utf8[1] = 0; }
        else if (sym == XKB_KEY_BackSpace) { utf8[0] = '\b'; utf8[1] = 0; }
        else if (sym == XKB_KEY_Tab) { utf8[0] = '\t'; utf8[1] = 0; }
        else utf8[0] = 0;
    }

    /* Ctrl+Alt+Backspace or Ctrl+Alt+Esc: emergency clean exit to restore TTY. */
    bool ctrl_held = (t->ctrl_mask != XKB_MOD_INVALID &&
                      xkb_state_mod_index_is_active(t->xkb_state, t->ctrl_mask, XKB_STATE_MODS_DEPRESSED) > 0);
    bool alt_held = tty_alt_held();
    if (state == 1 && ctrl_held && alt_held && (sym == XKB_KEY_BackSpace || sym == XKB_KEY_Escape)) {
        fprintf(stderr, "[tty] Ctrl+Alt+Esc/Backspace pressed: exiting cleanly\n");
        if (t->server) ts_server_stop(t->server);
        t->closed = 1;
        return;
    }
    /* Ctrl+Alt+Fn: switch VT session through libseat. */
    if (state == 1 && ctrl_held && alt_held && sym >= XKB_KEY_F1 && sym <= XKB_KEY_F12 && t->seat) {
        libseat_switch_session(t->seat, (int)(sym - XKB_KEY_F1 + 1));
        return;
    }

    uint32_t depressed = xkb_state_serialize_mods(t->xkb_state, XKB_STATE_MODS_DEPRESSED);
    uint32_t latched = xkb_state_serialize_mods(t->xkb_state, XKB_STATE_MODS_LATCHED);
    uint32_t locked = xkb_state_serialize_mods(t->xkb_state, XKB_STATE_MODS_LOCKED);
    uint32_t group = xkb_state_serialize_layout(t->xkb_state, XKB_STATE_LAYOUT_EFFECTIVE);

    if (t->hooks.on_key) {
        t->hooks.on_key(t->user, key, state, time_ms, sym, (!alt_held && utf8[0] != 0) ? utf8 : NULL);
    }
    if (t->hooks.on_modifiers) {
        uint32_t alt_b = alt_held ? 1u : 0u;
        uint32_t ctrl_b = ctrl_held ? 1u : 0u;
        uint32_t shift_b = (t->shift_mask != XKB_MOD_INVALID && xkb_state_mod_index_is_active(t->xkb_state, t->shift_mask, XKB_STATE_MODS_DEPRESSED) > 0) ? 1u : 0u;
        (void)t->super_mask;
        t->hooks.on_modifiers(t->user, depressed, latched, locked, group, alt_b, ctrl_b, shift_b);
    }
}

static void tty_drain_input(struct tty_impl *t) {
    if (!t || !t->li || t->input_suspended) return;
    if (libinput_dispatch(t->li) != 0) return;
    struct libinput_event *ev;
    while ((ev = libinput_get_event(t->li)) != NULL) {
        enum libinput_event_type type = libinput_event_get_type(ev);
        if (type == LIBINPUT_EVENT_KEYBOARD_KEY) {
            struct libinput_event_keyboard *ke = libinput_event_get_keyboard_event(ev);
            uint32_t key = libinput_event_keyboard_get_key(ke);
            uint32_t state = (uint32_t)libinput_event_keyboard_get_key_state(ke);
            uint32_t time_ms = libinput_event_keyboard_get_time(ke);
            tty_handle_key(t, key, state, time_ms);
        } else if (type == LIBINPUT_EVENT_POINTER_MOTION) {
            struct libinput_event_pointer *pe = libinput_event_get_pointer_event(ev);
            t->ptr_x += (int)(libinput_event_pointer_get_dx(pe) + 0.5);
            t->ptr_y += (int)(libinput_event_pointer_get_dy(pe) + 0.5);
            if (t->ptr_x < 0) t->ptr_x = 0;
            if (t->ptr_y < 0) t->ptr_y = 0;
            if (t->ptr_x >= t->out_w) t->ptr_x = t->out_w - 1;
            if (t->ptr_y >= t->out_h) t->ptr_y = t->out_h - 1;
            if (t->hooks.on_pointer_motion) t->hooks.on_pointer_motion(t->user, t->ptr_x, t->ptr_y, libinput_event_pointer_get_time(pe));
        } else if (type == LIBINPUT_EVENT_POINTER_MOTION_ABSOLUTE) {
            struct libinput_event_pointer *pe = libinput_event_get_pointer_event(ev);
            t->ptr_x = (int)(libinput_event_pointer_get_absolute_x_transformed(pe, t->out_w) + 0.5);
            t->ptr_y = (int)(libinput_event_pointer_get_absolute_y_transformed(pe, t->out_h) + 0.5);
            if (t->hooks.on_pointer_motion) t->hooks.on_pointer_motion(t->user, t->ptr_x, t->ptr_y, libinput_event_pointer_get_time(pe));
        } else if (type == LIBINPUT_EVENT_POINTER_BUTTON) {
            struct libinput_event_pointer *pe = libinput_event_get_pointer_event(ev);
            uint32_t button = libinput_event_pointer_get_button(pe);
            uint32_t state = (uint32_t)libinput_event_pointer_get_button_state(pe);
            uint32_t time_ms = libinput_event_pointer_get_time(pe);
            if (t->hooks.on_pointer_button) t->hooks.on_pointer_button(t->user, button, state, time_ms);
        } else if (type == LIBINPUT_EVENT_POINTER_SCROLL_WHEEL || type == LIBINPUT_EVENT_POINTER_SCROLL_FINGER || type == LIBINPUT_EVENT_POINTER_SCROLL_CONTINUOUS) {
            struct libinput_event_pointer *pe = libinput_event_get_pointer_event(ev);
            uint32_t time_ms = libinput_event_pointer_get_time(pe);
            for (int a = 0; a < 2; a++) {
                enum libinput_pointer_axis lax = a == 0 ? LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL : LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL;
                double val = libinput_event_pointer_get_axis_value(pe, lax);
                if (val == 0.0) continue;
                int32_t v120 = libinput_event_pointer_get_scroll_value_v120(pe, lax);
                if (v120 == 0) v120 = (int32_t)(val * 120.0);
                if (t->hooks.on_pointer_axis) t->hooks.on_pointer_axis(t->user, (uint32_t)a, v120, time_ms);
            }
        }
        libinput_event_destroy(ev);
    }
}

/* ---------------- Event loop callbacks ---------------- */

static int loop_seat_fd_cb(int fd, uint32_t mask, void *data) {
    (void)fd; (void)mask;
    struct tty_impl *t = (struct tty_impl *)data;
    if (!t || !t->seat) return -1;
    if (libseat_dispatch(t->seat, 0) < 0) {
        fprintf(stderr, "[tty] libseat_dispatch failed: %s\n", strerror(errno));
        if (t->server) ts_server_stop(t->server);
        t->closed = 1;
        return -1;
    }
    return 0;
}

static int loop_input_fd_cb(int fd, uint32_t mask, void *data) {
    (void)fd; (void)mask;
    struct tty_impl *t = (struct tty_impl *)data;
    tty_drain_input(t);
    return 0;
}

static int loop_drm_fd_cb(int fd, uint32_t mask, void *data) {
    (void)mask;
    struct tty_impl *t = (struct tty_impl *)data;
    if (drmHandleEvent(fd, &g_drm_ev_ctx) != 0) {
        /* Keep running even if an event had an error */
    }
    (void)t;
    return 0;
}

static int loop_redraw_timer_cb(void *data) {
    struct tty_impl *t = (struct tty_impl *)data;
    if (!t || t->closed) return -1;
    if (!t->seat_enabled) { t->needs_redraw = 1; return 0; }
    if (t->needs_redraw && !t->flip_pending) {
        t->needs_redraw = 0;
        if (t->redraw_cb) t->redraw_cb(t->redraw_user);
    }
    return 0;
}

static int loop_ping_timer_cb(void *data) {
    struct tty_impl *t = (struct tty_impl *)data;
    if (!t || t->closed) return -1;
    if (t->server) ts_xdg_tick_pings(t->server, (uint64_t)tty_now_ms());
    return 0;
}

/* ---------------- Open / modeset discovery ---------------- */

static int pick_drm_device(struct tty_impl *t, int pref_w, int pref_h, int dry_run) {
    for (int card = 0; card < 16; card++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/dri/card%d", card);
        int fd = -1;
        int dev_id = -1;
        if (!dry_run && t->seat) {
            dev_id = libseat_open_device(t->seat, path, &fd);
            if (dev_id < 0 || fd < 0) continue;
        } else {
            fd = open(path, O_RDWR | O_CLOEXEC);
            if (fd < 0) continue;
        }

        drmModeResPtr res = drmModeGetResources(fd);
        if (!res) {
            if (!dry_run && t->seat && dev_id >= 0) libseat_close_device(t->seat, dev_id);
            else close(fd);
            continue;
        }

        int found = 0;
        for (int i = 0; i < res->count_connectors && !found; i++) {
            drmModeConnectorPtr conn = drmModeGetConnector(fd, res->connectors[i]);
            if (!conn) continue;
            if (conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0) {
                drmModeModeInfo chosen = conn->modes[0];
                for (int m = 0; m < conn->count_modes; m++) {
                    if ((int)conn->modes[m].hdisplay == pref_w && (int)conn->modes[m].vdisplay == pref_h) {
                        chosen = conn->modes[m];
                        break;
                    }
                }
                uint32_t crtc_id = 0;
                uint64_t crtc_idx = 0;
                if (conn->encoder_id) {
                    drmModeEncoderPtr enc = drmModeGetEncoder(fd, conn->encoder_id);
                    if (enc) {
                        if (enc->crtc_id) crtc_id = enc->crtc_id;
                        for (int c = 0; c < res->count_crtcs; c++) {
                            if (res->crtcs[c] == crtc_id || (!crtc_id && (enc->possible_crtcs & (1u << c)))) {
                                if (!crtc_id) { crtc_id = res->crtcs[c]; }
                                if (crtc_id == res->crtcs[c]) crtc_idx = (uint64_t)c;
                            }
                        }
                        drmModeFreeEncoder(enc);
                    }
                }
                if (!crtc_id && res->count_crtcs > 0) {
                    crtc_id = res->crtcs[0];
                    crtc_idx = 0;
                }
                if (crtc_id) {
                    t->connector_id = conn->connector_id;
                    t->crtc_id = crtc_id;
                    t->crtc_index = crtc_idx;
                    t->crtc_mask = 1u << (unsigned)crtc_idx;
                    t->mode_info = chosen;
                    t->out_w = (int)chosen.hdisplay;
                    t->out_h = (int)chosen.vdisplay;
                    t->drm_fd = fd;
                    t->seat_device_id = dev_id;
                    snprintf(t->drm_path, sizeof(t->drm_path), "%s", path);

                    t->saved_crtc = drmModeGetCrtc(fd, crtc_id);

                    drmModeModeInfo mode = chosen;
                    t->mode_blob_id = 0;
                    drmModeCreatePropertyBlob(fd, &mode, sizeof(mode), &t->mode_blob_id);
                    found = 1;
                }
            }
            drmModeFreeConnector(conn);
        }
        drmModeFreeResources(res);
        if (found) {
            drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
            if (drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1) == 0) {
                /* property ids cached after connector id is known */
            }
            return 0;
        }
        if (!dry_run && t->seat && dev_id >= 0) libseat_close_device(t->seat, dev_id);
        else close(fd);
    }
    return -1;
}

static void cache_kms_props(struct tty_impl *t) {
    t->prop_conn_crtc_id = tty_prop_id(t->drm_fd, t->connector_id, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID");
    t->prop_crtc_active = tty_prop_id(t->drm_fd, t->crtc_id, DRM_MODE_OBJECT_CRTC, "ACTIVE");
    t->prop_crtc_mode_id = tty_prop_id(t->drm_fd, t->crtc_id, DRM_MODE_OBJECT_CRTC, "MODE_ID");
    tty_find_primary_plane(t);
    t->prop_plane_fb_id = tty_prop_id(t->drm_fd, t->plane_id, DRM_MODE_OBJECT_PLANE, "FB_ID");
    t->prop_plane_crtc_id = tty_prop_id(t->drm_fd, t->plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_ID");
    t->prop_plane_src_x = tty_prop_id(t->drm_fd, t->plane_id, DRM_MODE_OBJECT_PLANE, "SRC_X");
    t->prop_plane_src_y = tty_prop_id(t->drm_fd, t->plane_id, DRM_MODE_OBJECT_PLANE, "SRC_Y");
    t->prop_plane_src_w = tty_prop_id(t->drm_fd, t->plane_id, DRM_MODE_OBJECT_PLANE, "SRC_W");
    t->prop_plane_src_h = tty_prop_id(t->drm_fd, t->plane_id, DRM_MODE_OBJECT_PLANE, "SRC_H");
    t->prop_plane_crtc_x = tty_prop_id(t->drm_fd, t->plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_X");
    t->prop_plane_crtc_y = tty_prop_id(t->drm_fd, t->plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_Y");
    t->prop_plane_crtc_w = tty_prop_id(t->drm_fd, t->plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_W");
    t->prop_plane_crtc_h = tty_prop_id(t->drm_fd, t->plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_H");
}

int ts_tty_open(int preferred_w, int preferred_h, int32_t *out_w, int32_t *out_h) {
    if (g_t) return -1;
    struct tty_impl *t = calloc(1, sizeof(*t));
    if (!t) return -1;
    g_t = t;
    t->drm_fd = -1;
    t->seat_device_id = -1;
    for (int i = 0; i < 64; i++) t->li_fds[i] = -1;
    t->egl_dpy = EGL_NO_DISPLAY;
    t->egl_cfg = 0;
    t->egl_ctx = EGL_NO_CONTEXT;
    t->egl_surf = EGL_NO_SURFACE;

    t->seat = libseat_open_seat(&g_seat_listener, t);
    if (!t->seat) {
        fprintf(stderr, "[tty] libseat_open_seat failed: %s (need seatd/logind session or root for builtin backend)\n", strerror(errno));
        g_t = NULL;
        free(t);
        return -2;
    }
    /* Wait until the seat becomes active. */
    for (int i = 0; i < 200 && !t->seat_enabled; i++) {
        struct pollfd pfd = { .fd = libseat_get_fd(t->seat), .events = POLLIN, .revents = 0 };
        poll(&pfd, 1, 50);
        libseat_dispatch(t->seat, 0);
    }
    if (!t->seat_enabled) {
        fprintf(stderr, "[tty] seat did not become active within 10s (need foreground VT and seatd/logind running)\n");
        libseat_close_seat(t->seat);
        t->seat = NULL;
        g_t = NULL;
        free(t);
        return -11;
    }

    if (pick_drm_device(t, preferred_w, preferred_h, 0) != 0) {
        fprintf(stderr, "[tty] no connected DRM output found\n");
        libseat_close_seat(t->seat);
        g_t = NULL;
        free(t);
        return -3;
    }
    cache_kms_props(t);
    if (!t->plane_id) {
        fprintf(stderr, "[tty] no primary plane found\n");
        ts_tty_destroy();
        return -4;
    }
    t->gbm = gbm_create_device(t->drm_fd);
    if (!t->gbm) {
        fprintf(stderr, "[tty] gbm_create_device failed\n");
        ts_tty_destroy();
        return -5;
    }
    t->bo_format = GBM_FORMAT_ARGB8888;
    t->gbm_surf = gbm_surface_create(t->gbm, t->out_w, t->out_h, t->bo_format, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
    if (!t->gbm_surf) {
        t->bo_format = GBM_FORMAT_XRGB8888;
        t->gbm_surf = gbm_surface_create(t->gbm, t->out_w, t->out_h, t->bo_format, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
    }
    if (!t->gbm_surf) {
        fprintf(stderr, "[tty] gbm_surface_create failed\n");
        ts_tty_destroy();
        return -6;
    }

    /* libinput via udev seat assigned by libseat */
    t->udev = udev_new();
    t->li = libinput_udev_create_context(&g_li_iface, t, t->udev);
    if (!t->li) {
        fprintf(stderr, "[tty] libinput_udev_create_context failed\n");
        ts_tty_destroy();
        return -7;
    }
    const char *sname = libseat_seat_name(t->seat);
    if (libinput_udev_assign_seat(t->li, sname ? sname : "seat0") != 0) {
        fprintf(stderr, "[tty] libinput_udev_assign_seat(%s) failed\n", sname ? sname : "seat0");
    }

    t->xkb_state = NULL;
    if (out_w) *out_w = t->out_w;
    if (out_h) *out_h = t->out_h;
    t->ptr_x = t->out_w / 2;
    t->ptr_y = t->out_h / 2;
    g_t = t;
    fprintf(stderr, "[tty] opened %s mode %dx%d crtc=%u plane=%u connector=%u seat=%s\n",
            t->drm_path, t->out_w, t->out_h, t->crtc_id, t->plane_id, t->connector_id,
            sname ? sname : "seat0");
    return 0;
}

int ts_tty_dry_run(int preferred_w, int preferred_h) {
    (void)preferred_w; (void)preferred_h;
    struct libseat *seat = libseat_open_seat(&g_seat_listener, NULL);
    if (seat) {
        fprintf(stderr, "[tty dry-run] libseat_open_seat succeeded (seat=%s)\n", libseat_seat_name(seat));
        libseat_close_seat(seat);
    } else {
        fprintf(stderr, "[tty dry-run] libseat_open_seat unavailable: %s\n", strerror(errno));
    }

    for (int card = 0; card < 16; card++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/dri/card%d", card);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        drmModeResPtr res = drmModeGetResources(fd);
        int nconn = res ? res->count_connectors : 0;
        int connected = 0;
        for (int i = 0; i < nconn; i++) {
            drmModeConnectorPtr c = drmModeGetConnector(fd, res->connectors[i]);
            if (c && c->connection == DRM_MODE_CONNECTED && c->count_modes > 0) connected++;
            if (c) drmModeFreeConnector(c);
        }
        fprintf(stderr, "[tty dry-run] %s: drm resources=%s connectors=%d connected_outputs=%d\n",
                path, res ? "yes" : "no", nconn, connected);
        if (res) drmModeFreeResources(res);
        close(fd);
    }

    struct udev *u = udev_new();
    if (u) {
        struct udev_enumerate *e = udev_enumerate_new(u);
        udev_enumerate_add_match_subsystem(e, "input");
        udev_enumerate_scan_devices(e);
        struct udev_list_entry *entry = udev_enumerate_get_list_entry(e), *tmp = NULL;
        int ndev = 0;
        udev_list_entry_foreach(tmp, entry) { ndev++; }
        fprintf(stderr, "[tty dry-run] udev input devices visible: %d\n", ndev);
        udev_enumerate_unref(e);
        udev_unref(u);
    }
    fprintf(stderr, "[tty dry-run] completed (diagnostic check finished)\n");
    return 0;
}

/* ---------------- EGL / GLES3 on GBM ---------------- */

int ts_tty_init_egl(void) {
    struct tty_impl *t = g_t;
    if (!t || !t->gbm) return -1;

    PFNEGLGETPLATFORMDISPLAYPROC get_plat = (PFNEGLGETPLATFORMDISPLAYPROC)eglGetProcAddress("eglGetPlatformDisplay");
    if (get_plat) {
        t->egl_dpy = get_plat(EGL_PLATFORM_GBM_KHR, (void *)t->gbm, NULL);
    }
    if (t->egl_dpy == EGL_NO_DISPLAY) {
        t->egl_dpy = eglGetDisplay((EGLNativeDisplayType)t->gbm);
    }
    if (t->egl_dpy == EGL_NO_DISPLAY) return -2;
    if (!eglInitialize(t->egl_dpy, NULL, NULL)) return -3;
    if (!eglBindAPI(EGL_OPENGL_ES_API)) return -4;

    static const EGLint cfg_attribs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLint ncfg = 0;
    if (!eglChooseConfig(t->egl_dpy, cfg_attribs, &t->egl_cfg, 1, &ncfg) || ncfg < 1) return -5;
    EGLint visual_id = 0;
    if (eglGetConfigAttrib(t->egl_dpy, t->egl_cfg, EGL_NATIVE_VISUAL_ID, &visual_id) && visual_id) {
        t->bo_format = (uint32_t)visual_id;
    }
    static const EGLint ctx_attribs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    t->egl_ctx = eglCreateContext(t->egl_dpy, t->egl_cfg, EGL_NO_CONTEXT, ctx_attribs);
    if (t->egl_ctx == EGL_NO_CONTEXT) return -6;

    t->egl_surf = eglCreateWindowSurface(t->egl_dpy, t->egl_cfg, (EGLNativeWindowType)t->gbm_surf, NULL);
    if (t->egl_surf == EGL_NO_SURFACE) return -7;
    if (!eglMakeCurrent(t->egl_dpy, t->egl_surf, t->egl_surf, t->egl_ctx)) return -8;
    eglSwapInterval(t->egl_dpy, 0);
    t->egl_ready = 1;
    return 0;
}

void ts_tty_make_current(void) {
    if (g_t && g_t->egl_ready) {
        eglMakeCurrent(g_t->egl_dpy, g_t->egl_surf, g_t->egl_surf, g_t->egl_ctx);
    }
}

static void track_locked_bo(struct tty_impl *t, struct gbm_bo *bo) {
    for (int i = 0; i < MAX_LOCKED_BOS; i++) {
        if (t->locked_bos[i] == bo) return;
    }
    for (int i = 0; i < MAX_LOCKED_BOS; i++) {
        if (!t->locked_bos[i]) { t->locked_bos[i] = bo; return; }
    }
}

int ts_tty_swap_buffers(void) {
    struct tty_impl *t = g_t;
    if (!t || !t->egl_ready || !t->seat_enabled) return 0;
    if (t->flip_pending) {
        t->needs_redraw = 1;
        return 0;
    }
    if (!eglSwapBuffers(t->egl_dpy, t->egl_surf)) {
        fprintf(stderr, "[tty] eglSwapBuffers failed (0x%x)\n", eglGetError());
        return -2;
    }
    struct gbm_bo *bo = gbm_surface_lock_front_buffer(t->gbm_surf);
    if (!bo) {
        fprintf(stderr, "[tty] gbm_surface_lock_front_buffer failed\n");
        return -3;
    }
    track_locked_bo(t, bo);
    t->next_bo = bo;
    if (present_bo(t, bo, !t->modeset_done) != 0) {
        /* Blocking fallback or failure: release the lock if it never became front. */
        if (t->next_bo == bo) {
            t->next_bo = NULL;
            gbm_surface_release_buffer(t->gbm_surf, bo);
            for (int i = 0; i < MAX_LOCKED_BOS; i++) if (t->locked_bos[i] == bo) t->locked_bos[i] = NULL;
        }
        return -4;
    }
    return 0;
}

void ts_tty_request_redraw(void) {
    if (g_t) g_t->needs_redraw = 1;
}

bool ts_tty_is_closed(void) {
    return !g_t || g_t->closed;
}

void ts_tty_attach_hooks(const ts_tty_hooks *hooks, void *user, void *ts_server_ptr) {
    if (!g_t || !hooks) return;
    g_t->hooks = *hooks;
    g_t->user = user;
    g_t->server_ptr = ts_server_ptr;
    g_t->server = (ts_server *)ts_server_ptr;
    if (g_t->server) {
        g_t->xkb_state = xkb_state_new(ts_server_get_xkb_keymap(g_t->server));
        struct xkb_keymap *km = xkb_state_get_keymap(g_t->xkb_state);
        g_t->alt_mask = xkb_keymap_mod_get_index(km, "Mod1");
        g_t->ctrl_mask = xkb_keymap_mod_get_index(km, "Control");
        g_t->shift_mask = xkb_keymap_mod_get_index(km, "Shift");
        g_t->super_mask = xkb_keymap_mod_get_index(km, "Mod4");
        if (g_t->mode_info.clock > 0 && g_t->mode_info.htotal > 0 && g_t->mode_info.vtotal > 0) {
            uint64_t den = (uint64_t)g_t->mode_info.htotal * (uint64_t)g_t->mode_info.vtotal;
            uint64_t mhz = ((uint64_t)g_t->mode_info.clock * 1000000ULL + den / 2) / den;
            if (mhz >= 20000 && mhz <= 1000000) ts_server_set_refresh_mhz(g_t->server, (uint32_t)mhz);
        }
    }
}

int ts_tty_mod_active(int which) {
    if (!g_t || !g_t->xkb_state) return 0;
    xkb_mod_index_t idx = (which == 1) ? g_t->super_mask : g_t->alt_mask;
    if (idx == XKB_MOD_INVALID) return 0;
    return xkb_state_mod_index_is_active(g_t->xkb_state, idx, XKB_STATE_MODS_DEPRESSED) > 0 ? 1 : 0;
}

int ts_tty_start_loop_integrations(void *server_ptr, int (*redraw_cb)(void *user), void *user) {
    struct tty_impl *t = g_t;
    if (!t || !server_ptr) return -1;
    t->server_ptr = server_ptr;
    t->server = (ts_server *)server_ptr;
    t->redraw_cb = redraw_cb;
    t->redraw_user = user;

    t->src_seat = ts_server_add_fd_listener(t->server, libseat_get_fd(t->seat), WL_EVENT_READABLE, loop_seat_fd_cb, t);
    t->src_input = ts_server_add_fd_listener(t->server, libinput_get_fd(t->li), WL_EVENT_READABLE, loop_input_fd_cb, t);
    t->src_drm = ts_server_add_fd_listener(t->server, t->drm_fd, WL_EVENT_READABLE, loop_drm_fd_cb, t);
    ts_server_add_timer(t->server, 16, loop_redraw_timer_cb, t);
    ts_server_add_timer(t->server, 1000, loop_ping_timer_cb, t);
    return 0;
}

void ts_tty_destroy(void) {
    struct tty_impl *t = g_t;
    if (!t) return;
    t->closed = 1;
    g_t = NULL;

    if (t->server) {
        if (t->src_seat) ts_server_remove_fd_listener(t->server, t->src_seat);
        if (t->src_input) ts_server_remove_fd_listener(t->server, t->src_input);
        if (t->src_drm) ts_server_remove_fd_listener(t->server, t->src_drm);
    }

    if (t->li) {
        libinput_unref(t->li);
        t->li = NULL;
    }
    if (t->udev) { udev_unref(t->udev); t->udev = NULL; }

    if (t->egl_dpy != EGL_NO_DISPLAY) {
        eglMakeCurrent(t->egl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (t->egl_surf != EGL_NO_SURFACE) eglDestroySurface(t->egl_dpy, t->egl_surf);
        if (t->egl_ctx != EGL_NO_CONTEXT) eglDestroyContext(t->egl_dpy, t->egl_ctx);
        eglTerminate(t->egl_dpy);
        t->egl_dpy = EGL_NO_DISPLAY;
    }

    /* Restore saved CRTC mode before releasing GBM front buffers */
    if (t->drm_fd >= 0 && t->saved_crtc) {
        uint32_t cid = t->connector_id;
        drmModeSetCrtc(t->drm_fd, t->saved_crtc->crtc_id, t->saved_crtc->buffer_id,
                       t->saved_crtc->x, t->saved_crtc->y, &cid, 1, &t->saved_crtc->mode);
        drmModeFreeCrtc(t->saved_crtc);
        t->saved_crtc = NULL;
    }

    for (int i = 0; i < MAX_TRACKED_FB; i++) {
        if (t->fbs[i].active && t->fbs[i].fb_id && t->drm_fd >= 0) {
            drmModeRmFB(t->drm_fd, t->fbs[i].fb_id);
        }
        t->fbs[i].active = 0;
    }
    if (t->gbm_surf) {
        release_unlocked_bos(t, NULL, NULL);
        t->front_bo = NULL;
        t->next_bo = NULL;
        gbm_surface_destroy(t->gbm_surf);
        t->gbm_surf = NULL;
    }
    if (t->mode_blob_id && t->drm_fd >= 0) {
        drmModeDestroyPropertyBlob(t->drm_fd, t->mode_blob_id);
        t->mode_blob_id = 0;
    }
    if (t->gbm) { gbm_device_destroy(t->gbm); t->gbm = NULL; }

    if (t->seat) {
        if (t->seat_device_id >= 0) libseat_close_device(t->seat, t->seat_device_id);
        t->seat_device_id = -1;
        libseat_close_seat(t->seat);
        t->seat = NULL;
    } else if (t->drm_fd >= 0) {
        close(t->drm_fd);
    }
    t->drm_fd = -1;
    if (t->xkb_state) { xkb_state_unref(t->xkb_state); t->xkb_state = NULL; }
    free(t);
}
