#ifndef TESSERA_SERVER_SHIM_H
#define TESSERA_SERVER_SHIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ts_server ts_server;
typedef struct ts_surface_ctx ts_surface_ctx;

/*
 * C boundary for libwayland-server.
 * Odin receives integer surface IDs, never wl_resource pointers.
 * Ownership of resource teardown stays in C via wl_resource_destroy listeners.
 */
typedef struct ts_surface_hooks {
    void (*on_surface_created)(void *user, uint64_t surface_id);
    /* has_buffer is 1 only when a non-null SHM buffer is pending on commit */
    void (*on_surface_committed)(void *user, uint64_t surface_id, int32_t width, int32_t height, int32_t has_buffer);
    void (*on_surface_destroyed)(void *user, uint64_t surface_id);
} ts_surface_hooks;

/* Serial is obtained from wl_display_next_serial. */
uint32_t ts_server_next_serial(ts_server *s);

int ts_server_get_event_loop_fd(ts_server *s);
struct wl_display *ts_server_wl_display(ts_server *s);
void ts_server_request_redraw(ts_server *s);

/*
 * Copies pending SHM buffer into out_pixels (capacity out_cap bytes).
 * Returns 0 and fills width/height/format on success, non-zero otherwise.
 * Sends wl_buffer.release immediately after copying into compositor-owned memory.
 * Uses wl_shm_buffer_begin_access / end_access and checks pixel pointer for NULL.
 */
int ts_surface_copy_shm_pixels(ts_server *s, uint64_t surface_id,
                               uint32_t *out_pixels, size_t out_cap,
                               int32_t *out_w, int32_t *out_h, uint32_t *out_format);

/* Called after Odin finishes updating current surface pixels. */
void ts_surface_finish_frame(ts_server *s, uint64_t surface_id);

uint64_t ts_surface_lookup_by_resource(ts_server *s, void *wl_surface_resource);

/* Keyboard / focus delivery */
void ts_keyboard_set_focus(ts_server *s, uint64_t surface_id);
void ts_keyboard_clear_focus(ts_server *s);
void ts_keyboard_send_key(ts_server *s, uint32_t key, uint32_t state, uint32_t time_ms);
void ts_keyboard_send_modifiers(ts_server *s, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group);

/* Pointer delivery (screen_x/y tracked internally, surf_x/surf_y in surface-local coords). */
void ts_pointer_send_motion(ts_server *s, uint64_t surface_id, int32_t screen_x, int32_t screen_y, int32_t surf_x, int32_t surf_y, uint32_t time_ms);
void ts_pointer_send_button(ts_server *s, uint32_t button, uint32_t state, uint32_t time_ms);
void ts_pointer_send_axis(ts_server *s, uint32_t axis, int32_t value_fixed, uint32_t time_ms);
void ts_pointer_send_frame(ts_server *s);

ts_server *ts_server_create(const char *socket_name, char *out_socket, size_t out_cap);
void ts_server_set_hooks(ts_server *s, const ts_surface_hooks *hooks, void *user);
void ts_server_run_loop(ts_server *s);
void ts_server_add_external_fd(ts_server *s, int fd, uint32_t mask, int (*cb)(int, uint32_t, void *), void *data);
void ts_server_add_timer(ts_server *s, uint32_t interval_ms, int (*cb)(void *data), void *data);
void ts_server_stop(ts_server *s);
void ts_server_destroy(ts_server *s);

/* Integrate external fds (parent nested display) into the server event loop. */
void *ts_server_add_fd_listener(ts_server *s, int fd, uint32_t mask,
                                int (*cb)(int fd, uint32_t mask, void *data), void *data);
void ts_server_update_fd_listener(ts_server *s, void *source, uint32_t mask);
void ts_server_remove_fd_listener(ts_server *s, void *source);
void *ts_server_add_idle_callback(ts_server *s, void (*cb)(void *data), void *data);
void ts_server_remove_event_source(ts_server *s, void *source);
void ts_server_dispatch_idle(ts_server *s);

/* Expose Wayland globals interface for xdg_shim / seat in C */
int ts_server_publish_xdg(ts_server *s);
void ts_server_flush_clients(ts_server *s);

/* Keyboard keymap context created by server for client keymap upload */
void *ts_server_get_xkb_context(ts_server *s);
void *ts_server_get_xkb_keymap(ts_server *s);

/* XDG callbacks bridge (implemented in Odin, called from xdg_shim.c) */
typedef struct ts_xdg_hooks {
    void (*on_toplevel_created)(void *user, uint64_t surface_id);
    void (*on_toplevel_destroyed)(void *user, uint64_t surface_id);
    void (*on_toplevel_configured)(void *user, uint64_t surface_id, uint32_t serial, int32_t w, int32_t h);
    void (*on_toplevel_ack)(void *user, uint64_t surface_id, uint32_t serial);
    void (*on_toplevel_close)(void *user, uint64_t surface_id);
    void (*on_toplevel_title)(void *user, uint64_t surface_id, const char *title);
    void (*on_toplevel_app_id)(void *user, uint64_t surface_id, const char *app_id);
    void (*on_toplevel_resize_edge)(void *user, uint64_t surface_id, uint32_t edges);
    void (*on_popup_created)(void *user, uint64_t surface_id, uint64_t parent_surface_id, int32_t x, int32_t y, int32_t w, int32_t h);
    void (*on_popup_destroyed)(void *user, uint64_t surface_id);
    void (*on_popup_repositioned)(void *user, uint64_t surface_id, int32_t x, int32_t y, int32_t w, int32_t h);
} ts_xdg_hooks;

void ts_server_set_xdg_hooks(ts_server *s, const ts_xdg_hooks *hooks, void *user);
int ts_xdg_send_toplevel_configure(ts_server *s, uint64_t surface_id, int32_t w, int32_t h, bool activated);
void ts_xdg_dismiss_popups(ts_server *s);
void ts_xdg_send_toplevel_close(ts_server *s, uint64_t surface_id);
int ts_xdg_send_popup_configure(ts_server *s, uint64_t surface_id, int32_t x, int32_t y, int32_t w, int32_t h);

#ifdef __cplusplus
}
#endif

#endif /* TESSERA_SERVER_SHIM_H */
