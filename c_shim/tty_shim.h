#ifndef TESSERA_TTY_SHIM_H
#define TESSERA_TTY_SHIM_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ts_tty ts_tty;

typedef struct ts_tty_hooks {
    void (*on_resize)(void *user, int32_t w, int32_t h);
    void (*on_close)(void *user);
    /* wayland key code without +8 (evdev keycode is passed to wl_keyboard.key).
       keysym / utf8_text come from the compositor's own xkb state. */
    void (*on_key)(void *user, uint32_t key, uint32_t state, uint32_t time_ms, uint32_t keysym, const char *utf8_text);
    void (*on_modifiers)(void *user, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group, uint32_t alt_down, uint32_t ctrl_down, uint32_t shift_down);
    void (*on_pointer_motion)(void *user, int32_t x, int32_t y, uint32_t time_ms);
    void (*on_pointer_button)(void *user, uint32_t button, uint32_t state, uint32_t time_ms);
    void (*on_pointer_axis)(void *user, uint32_t axis, int32_t value120, uint32_t time_ms);
} ts_tty_hooks;

/* Opens libseat seat, finds an active DRM connector + mode, opens the DRM device
   through libseat, sets up GBM + EGL (EGL_PLATFORM_GBM_KHR) and libinput (udev seat).
   Returns 0 on success, negative error code on failure.
   TESSERA_DRY_RUN=1 validates seat/DRM/input discovery without keeping the session
   or modesetting (used for diagnostics where no real seat is available). */
int ts_tty_open(int preferred_w, int preferred_h, int32_t *out_w, int32_t *out_h);

int ts_tty_init_egl(void);
void ts_tty_make_current(void);
/* Presents the rendered frame: gbms bo lock + atomic page flip (non-blocking with
   pending flag, or blocking fallback). Retains front buffers and releases them on flip event. */
int ts_tty_swap_buffers(void);

void ts_tty_attach_hooks(const ts_tty_hooks *hooks, void *user, void *ts_server_ptr);
int ts_tty_start_loop_integrations(void *server_ptr, int (*redraw_cb)(void *user), void *user);

void ts_tty_request_redraw(void);
bool ts_tty_is_closed(void);
int ts_tty_mod_active(int which);
/* Close libinput/libseat/DRM/EGL/GBM resources and restore VT/session state. Safe to call twice. */
void ts_tty_destroy(void);

/* Runs `--dry-run` validation of tty discovery; returns 0 if this environment has usable seat/DRM. */
int ts_tty_dry_run(int preferred_w, int preferred_h);

#ifdef __cplusplus
}
#endif
#endif
