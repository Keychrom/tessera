#ifndef TESSERA_NESTED_SHIM_H
#define TESSERA_NESTED_SHIM_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ts_nested {
    void *internal;
} ts_nested;

typedef struct ts_nested_hooks {
    void (*on_resize)(void *user, int32_t w, int32_t h);
    void (*on_close)(void *user);
    /* wayland_key is evdev keycode without +8; utf8_text may be NULL if non-printable */
    void (*on_key)(void *user, uint32_t key, uint32_t state, uint32_t time_ms, uint32_t keysym, const char *utf8_text);
    void (*on_modifiers)(void *user, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group, uint32_t alt_down, uint32_t ctrl_down, uint32_t shift_down);
    void (*on_pointer_motion)(void *user, int32_t x, int32_t y, uint32_t time_ms);
    void (*on_pointer_button)(void *user, uint32_t button, uint32_t state, uint32_t time_ms);
    void (*on_pointer_axis)(void *user, uint32_t axis, int32_t value120, uint32_t time_ms);
    void (*on_frame_done)(void *user);
} ts_nested_hooks;

/* parent_display_name: NULL or "" -> use WAYLAND_DISPLAY env.
   Returns 0 on success, <0 on error. */
ts_nested *ts_nested_create(int w, int h, const char *title);
int ts_nested_init_egl(ts_nested *n);
void ts_nested_make_current(ts_nested *n);
void ts_nested_swap_buffers(ts_nested *n);
void ts_nested_attach_hooks(ts_nested *n, const ts_nested_hooks *hooks, void *user, void *ts_server_ptr);

/* Returns parent Wayland display fd and prepares a non-blocking poll cycle. */
int ts_nested_get_fd(ts_nested *n);
/* Called by libwayland-server event loop when parent socket is readable. */
int ts_nested_on_event_loop_fd(int fd, uint32_t mask, void *data);
void ts_nested_flush_requests(ts_nested *n);
void ts_nested_request_redraw(ts_nested *n);
bool ts_nested_is_closed(ts_nested *n);

/* Wire parent fd + 16ms redraw timer into the ts_server event loop. */
int ts_nested_start_loop_integrations(ts_nested *n, void *server_ptr,
                                      int (*redraw_cb)(void *user), void *user);

/* Spawn a child client connected to our Wayland server socket.
   Child gets WAYLAND_DISPLAY=<server_socket> and inherits XDG_RUNTIME_DIR and PATH.
   Returns child PID (>0) or -1 on failure. */
int ts_spawn_client(const char *server_socket_name, const char *command, char *const argv[]);
int ts_spawn_command(const char *server_socket_name, const char *command);
int ts_nested_mod_active(ts_nested *n, int which);


void ts_nested_destroy(ts_nested *n);

#ifdef __cplusplus
}
#endif
#endif
