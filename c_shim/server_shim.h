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

/* M9: output scale, presentation feedback counts, xdg window state callback */
void ts_server_set_output_scale(ts_server *s, int32_t output_scale_int, uint32_t preferred_frac_120);
int ts_presentation_feedback_count(ts_server *s);
int ts_presentation_presented_count(ts_server *s);
int ts_presentation_discarded_count(ts_server *s);
void ts_xdg_set_state_cb(ts_server *s, void (*cb)(void *user, uint64_t sid, int maximized, int fullscreen,
                                                 int32_t min_w, int32_t min_h, int32_t max_w, int32_t max_h), void *user);
void ts_xdg_set_minimized_cb(ts_server *s, void (*cb)(void *user, uint64_t sid), void *user);
void ts_xdg_clear_minimized_flag(ts_server *s, uint64_t surface_id);
void ts_xdg_set_toplevel_bounds_state(ts_server *s, uint64_t surface_id, int32_t maximized, int32_t fullscreen);
void ts_server_set_refresh_mhz(ts_server *s, uint32_t refresh_mhz);
void ts_server_set_refresh_ns_estimate(ts_server *s, uint64_t refresh_ns);
uint64_t ts_server_get_refresh_ns(ts_server *s);
void ts_server_notify_vblank_ns(ts_server *s, uint64_t vblank_ns);
void ts_surface_get_crop_uv(ts_server *s, uint64_t surface_id,
                            float *out_u0, float *out_v0, float *out_u1, float *out_v1);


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

/* M6: dmabuf buffer helpers (surface's current_buffer must hold a dmabuf wl_buffer).
   GPU import creates a GLES texture via EGLImage (current EGL context required).
   Returns GL texture id (>0) or 0 on failure. On success current_buffer is kept
   referenced until replaced by the next commit (so the client cannot overwrite
   texture-backed memory); mmap fallback releases current_buffer on success. */
uint32_t ts_dmabuf_import_to_texture(ts_server *s, uint64_t surface_id,
                                     int32_t *out_w, int32_t *out_h,
                                     uint32_t *out_format, int32_t *out_vflip);
/* CPU mmap fallback for linear dmabufs; same pixel/release semantics as ts_surface_copy_shm_pixels. */
int ts_surface_copy_dmabuf_pixels(ts_server *s, uint64_t surface_id,
                                  uint32_t *out_pixels, size_t out_cap,
                                  int32_t *out_w, int32_t *out_h,
                                  uint32_t *out_format, int32_t *out_vflip);
int ts_surface_is_dmabuf_current(ts_server *s, uint64_t surface_id);
int ts_dmabuf_gpu_import_count(ts_server *s);
int ts_dmabuf_mmap_import_count(ts_server *s);
int ts_dmabuf_created_count(ts_server *s);

uint64_t ts_surface_lookup_by_resource(ts_server *s, void *wl_surface_resource);

/* M7: cursor & activation */
void ts_cursor_set_change_cb(ts_server *s,
                             void (*cb)(void *user, uint64_t cursor_surface_id, int32_t hx, int32_t hy),
                             void *user);
uint64_t ts_cursor_get_state(ts_server *s, int32_t *out_hx, int32_t *out_hy);
int ts_cursor_set_count(ts_server *s);
int ts_surface_role(ts_server *s, uint64_t surface_id);
void ts_session_lock_set_change_cb(ts_server *s, void (*cb)(void *user, int locked), void *user);
int ts_session_lock_is_locked(ts_server *s);
int ts_session_lock_completed_count(ts_server *s);
void ts_session_lock_after_present(ts_server *s);
void ts_dnd_set_change_cb(ts_server *s, void (*cb)(void *user, int active, uint64_t icon_surf_id), void *user);
int ts_dnd_is_active(ts_server *s);
uint64_t ts_dnd_get_icon(ts_server *s, int32_t *out_x, int32_t *out_y);
int ts_dnd_completed_count(ts_server *s);
int ts_dnd_drop_count(ts_server *s);
int ts_dnd_cancel_count(ts_server *s);
void ts_data_device_cancel_dnd(ts_server *s);
void ts_server_set_activate_cb(ts_server *s, void (*cb)(void *user, uint64_t surface_id), void *user);
int ts_activation_issued_count(ts_server *s);
int ts_activation_accepted_count(ts_server *s);
int ts_activation_ignored_count(ts_server *s);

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
void ts_server_set_sighup_callback(ts_server *s, void (*cb)(void *data), void *data);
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
void ts_server_complete_frame_callbacks(ts_server *s);
void ts_server_set_output_size(ts_server *s, int32_t w, int32_t h);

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

/* Subsurface hooks: parent_id is immediate parent wl_surface's tessera id. */
typedef struct ts_sub_hooks {
    void (*on_subsurface_created)(void *user, uint64_t surface_id, uint64_t parent_id, int32_t x, int32_t y);
    void (*on_subsurface_position)(void *user, uint64_t surface_id, int32_t x, int32_t y);
    void (*on_subsurface_destroyed)(void *user, uint64_t surface_id);
} ts_sub_hooks;
void ts_server_set_sub_hooks(ts_server *s, const ts_sub_hooks *hooks, void *user);
int ts_subsurface_collect_order(ts_server *s, uint64_t *out_ids, int max_count);
int ts_surface_is_sync_subsurface(ts_server *s, uint64_t surface_id);
int ts_xdg_send_toplevel_configure(ts_server *s, uint64_t surface_id, int32_t w, int32_t h, bool activated);
void ts_xdg_dismiss_popups(ts_server *s);
void ts_xdg_send_toplevel_close(ts_server *s, uint64_t surface_id);
int ts_xdg_send_popup_configure(ts_server *s, uint64_t surface_id, int32_t x, int32_t y, int32_t w, int32_t h);

/* Layer-shell hooks (layer 0=background,1=bottom,2=top,3=overlay) */
typedef struct ts_layer_hooks {
    void (*on_layer_created)(void *user, uint64_t surface_id, uint32_t layer, const char *ns);
    void (*on_layer_destroyed)(void *user, uint64_t surface_id);
    /* state changed: anchor/size/exclusive/keyboard_interactivity updated */
    void (*on_layer_state)(void *user, uint64_t surface_id, uint32_t width, uint32_t height,
                           uint32_t anchor, int32_t exclusive_zone, uint32_t exclusive_edge,
                           int32_t margin_l, int32_t margin_r, int32_t margin_t, int32_t margin_b,
                           uint32_t kbd_interactive, uint32_t layer);
    /* Odin must call ts_layer_send_configure inside this hook (or C falls back to requested size). */
    void (*on_layer_need_configure)(void *user, uint64_t surface_id);
} ts_layer_hooks;

void ts_server_set_layer_hooks(ts_server *s, const ts_layer_hooks *hooks, void *user);
int ts_layer_send_configure(ts_server *s, uint64_t surface_id, uint32_t w, uint32_t h);
void ts_layer_set_layer(ts_server *s, uint64_t surface_id, uint32_t layer);

/* Server-side selection event broadcast (fired when selection changes) */
typedef struct ts_data_hooks {
    void (*on_selection_changed)(void *user, int is_primary, int has_selection);
} ts_data_hooks;
void ts_server_set_data_hooks(ts_server *s, const ts_data_hooks *hooks, void *user);

/* IME (text-input-v3 + input-method-v2 + virtual-keyboard-v1), M3b */
typedef struct ts_ime_hooks {
    /* Input popup (candidate window) surface created or position/visibility changed */
    void (*on_ime_popup_created)(void *user, uint64_t surface_id);
    void (*on_ime_cursor_rect)(void *user, uint64_t surface_id, int32_t x, int32_t y, int32_t w, int32_t h);
} ts_ime_hooks;
int ts_ime_init(ts_server *s);
void ts_server_set_ime_hooks(ts_server *s, const ts_ime_hooks *hooks, void *user);
/* Forward a key press/release from nested backend; returns 1 if consumed by input method grab. */
int ts_ime_forward_key(ts_server *s, uint32_t key, uint32_t state, uint32_t time_ms);
int ts_ime_is_popup_visible(ts_server *s);
int ts_ime_is_active(ts_server *s);
/* Returns 1 if surface_id is an input popup (role == 5) and IM is active. */
int ts_ime_surface_is_popup(ts_server *s, uint64_t surface_id);
/* Find first visible input-popup surface (0 if none). */
uint64_t ts_ime_visible_popup_surface(ts_server *s);
int ts_ime_has_keyboard_grab(ts_server *s);

#ifdef __cplusplus
}
#endif

#endif /* TESSERA_SERVER_SHIM_H */
