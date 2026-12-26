#ifndef TESSERA_SHIM_INTERNAL_H
#define TESSERA_SHIM_INTERNAL_H

#include "server_shim.h"
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>

struct ts_xdg_surface {
    struct wl_resource *xs_res;   /* xdg_surface */
    struct wl_resource *tl_res;   /* xdg_toplevel or NULL */
    struct wl_resource *popup_res;/* xdg_popup or NULL */
    struct ts_surface_ctx *sc;
    int role_top;                 /* 1 if toplevel, 0 otherwise */
    int initial_configure_sent;
    uint32_t last_configure_serial;
    uint32_t last_acked_serial;
    uint32_t max_seen_configure_serial;
    int32_t configure_w, configure_h;
    int32_t geo_x, geo_y, geo_w, geo_h;
    int has_geo;
    /* M9: maximized / fullscreen / double-buffered size hints */
    int maximized, fullscreen;
    int minimized; /* M10: set_minimized requested by client */
    int32_t min_w, min_h, max_w, max_h;
    int32_t pending_min_w, pending_min_h, pending_max_w, pending_max_h;
    uint32_t last_configure_states;
};

typedef struct ts_surface_ctx {
    struct wl_list link;
    struct wl_listener destroy_listener;
    struct wl_resource *wl_res;
    uint64_t id;

    struct wl_resource *pending_buffer;
    struct wl_resource *current_buffer;
    struct wl_resource *staged_buffer; /* sync subsurface: committed but waiting for parent commit */
    int32_t staged_w, staged_h, staged_scale, staged_has_buffer;
    int32_t staged_sub_x, staged_sub_y;
    int32_t pending_w, pending_h;
    int32_t current_w, current_h;
    int32_t base_buf_w, base_buf_h;       /* physical pixel size of active content (survives post-upload release) */
    int content_present;               /* 1 once non-NULL buffer promoted, until NULL attach */
    int32_t pending_scale, current_scale;
    int32_t has_buffer;
    int attached_pending;             /* M10: wl_surface.attach issued since last commit (incl. NULL) */

    struct wl_resource **frame_cbs;
    int frame_cb_deferred;
    size_t frame_len;
    size_t frame_cap;

    int role; /* 0 = none, 1 = xdg_toplevel, 2 = xdg_popup, 3 = subsurface, 4 = layer, 5 = input_popup */
    struct ts_surface_ctx *sub_parent;
    struct wl_resource *sub_res;
    struct wl_listener sub_destroy_listener;
    struct wl_list buf_trackers; /* list of ts_buf_tracker */
    struct wl_list sub_order_link;      /* in ts_server.sub_order (bottom -> top) */
    int sub_in_order;
    int sub_sync;                       /* 1 = sync with parent commit, 0 = desync */
    int sub_staged;                     /* sync child committed new state waiting for parent */
    struct wl_resource *ime_popup_res;   /* zwp_input_popup_surface_v2 (role == 5) */
    int ime_popup_active;                /* input method currently activated */
    int32_t sub_x, sub_y;
    int32_t pending_sub_x, pending_sub_y;
    struct ts_surface_ctx *popup_parent;
    struct ts_xdg_surface *xds;

    /* Layer-shell (role == 4) */
    struct wl_resource *layer_res;      /* zwlr_layer_surface_v1 or NULL */
    struct layer_state *layer_st;       /* opaque layer state owned by layer_res lifetime */
    uint32_t layer_cfg_serial;
    uint32_t layer_acked_serial;
    int layer_cfg_sent;

    int32_t icon_dx, icon_dy;          /* DND icon relative offset (wl_surface.offset) */
    void *lock_ls_state;               /* session_lock_shim.c state while role == TS_ROLE_LOCK */
    /* M9: fractional scale addon & presentation feedback lists */
    int use_fractional_scale;
    uint32_t frac_scale_120;
    struct wl_resource *frac_scale_res;
    struct wl_listener frac_scale_listener;
    struct wl_list present_fbs;        /* feedback objects awaiting next commit (wl_list of ts_present_fb) */
    struct wl_list present_inflight;   /* feedback objects attached to an unpresented commit */
    /* M10: wp_viewporter crop & scale (double-buffered, fixed-point 24.8 for source) */
    void *vp_ctx;                     /* struct ts_vp_ctx* or NULL */
    struct wl_resource *viewport_res; /* borrowed wp_viewport resource */
    int vp_p_src_set, vp_c_src_set;
    int32_t vp_p_sx, vp_p_sy, vp_p_sw, vp_p_sh;
    int32_t vp_c_sx, vp_c_sy, vp_c_sw, vp_c_sh;
    int32_t vp_p_dst_w, vp_p_dst_h, vp_c_dst_w, vp_c_dst_h; /* -1 = unset */
    struct ts_server *server;
} ts_surface_ctx;

#define TS_ROLE_CURSOR 6
#define TS_ROLE_LOCK 7
#define TS_ROLE_DND_ICON 8

struct seat_client {
    struct wl_list link;
    struct wl_listener destroy_listener;
    ts_server *server;
    struct wl_resource *keyboard;
    struct wl_resource *pointer;
};

struct ts_server {
    struct wl_display *display;
    struct wl_event_loop *loop;
    struct wl_global *g_compositor;
    struct wl_global *g_output;
    struct wl_global *g_seat;
    struct wl_global *g_subcompositor;
    struct wl_global *g_data_device_mgr;
    struct wl_global *g_primary_selection_mgr;
    struct wl_global *g_layer_shell;
    struct wl_global *g_xdg_wm_base;
    struct wl_global *g_xdg_decoration;

    /* Clipboard & primary selection sources (owned by source wl_resource) */
    struct ts_data_source *selection_source;       /* NULL = none */
    struct ts_data_source *primary_source;         /* NULL = none */
    struct wl_client *selection_client;            /* owner client of selection_source */
    struct wl_client *primary_client;
    struct wl_list data_devices;                   /* list of struct ts_device_entry */
    struct wl_list data_sources;                   /* list of struct ts_data_source (link) */

    struct wl_resource *output_resource;
    int32_t out_w, out_h;
    struct wl_list output_resources; /* list of struct ts_output_entry */

    struct wl_list seat_clients;
    struct wl_list surfaces;
    struct wl_list sub_order; /* list of ts_surface_ctx.sub_order_link, bottom -> top */

    ts_surface_hooks hooks;
    ts_xdg_hooks xdg_hooks;
    ts_layer_hooks layer_hooks;
    ts_data_hooks data_hooks;
    ts_sub_hooks sub_hooks;
    void *sub_user;
    ts_ime_hooks ime_hooks;
    void *ime_user;
    void *ime_state; /* internal ime_shim state */
    void *user;
    void *xdg_user;
    void *layer_user;
    void *data_user;

    struct wl_global *g_linux_dmabuf;

    /* M7: cursor & activation */
    uint64_t cursor_surface_id;
    struct wl_client *cursor_owner_client;
    int32_t cursor_hx, cursor_hy;
    int cursor_set_total;
    void (*cursor_change_cb)(void *user, uint64_t cursor_surface_id, int32_t hx, int32_t hy);
    void *cursor_change_user;
    struct wl_global *g_xdg_activation;
    struct ts_act_token *act_tokens;
    int activation_issued_total, activation_accepted_total, activation_ignored_total;
    void (*on_surface_activate)(void *user, uint64_t surface_id);
    void *activation_user;

    int dmabuf_created_total;
    int dmabuf_gpu_import_total;
    int dmabuf_mmap_import_total;

    uint64_t next_surface_id;
    uint64_t kb_focus_id;
    uint64_t ptr_focus_id;
    int32_t ptr_last_screen_x, ptr_last_screen_y;

    uint32_t mods_depressed, mods_latched, mods_locked, mods_group;

    struct xkb_context *xkb_ctx;
    struct xkb_keymap *xkb_keymap;
    int keymap_fd;
    size_t keymap_size;

    /* M8: session lock (ext_session_lock_v1) */
    struct wl_global *g_session_lock;
    int session_lock_latched;          /* 1 once locking starts; stays 1 even if lock client dies */
    int session_lock_state;            /* 0 = unlocked, 1 = locking (pre-locked event), 2 = locked */
    int session_lock_ever_sent;        /* locked event sent for current active_lock_res */
    struct wl_resource *active_lock_res;
    struct wl_client *active_lock_client;
    int session_lock_completed_total;
    void (*on_lock_change_cb)(void *user, int locked);
    void *lock_change_user;

    /* M8: drag-and-drop (wl_data_device DND) */
    int dnd_active;
    int dnd_dropped;
    int dnd_enter_sent;
    uint32_t dnd_serial;
    struct ts_data_source *dnd_source; /* borrowed; cleared in source_on_destroy */
    struct wl_client *dnd_client;
    uint64_t dnd_origin_id;
    uint64_t dnd_icon_id;
    uint64_t dnd_over_id;
    struct wl_resource *dnd_offer;     /* borrowed resource pointer; NULLed on destroy */
    void *dnd_target_dev;              /* struct ts_device_entry * */
    uint32_t dnd_source_actions, dnd_offer_actions, dnd_offer_preferred, dnd_action;
    uint32_t last_button_serial;
    int dnd_completed_total, dnd_drop_total, dnd_cancelled_total;
    void (*on_dnd_change)(void *user, int active, uint64_t icon_surf_id);
    void *dnd_change_user;

    /* M9: presentation-time, output/fractional scale, xdg window state */
    int32_t output_scale;
    uint32_t preferred_frac_120;
    struct wl_global *g_presentation;
    struct wl_global *g_frac_scale;
    uint64_t present_seq;
    int present_feedback_total, present_presented_total, present_discarded_total;
    void (*on_xdg_state_cb)(void *user, uint64_t sid, int maximized, int fullscreen,
                            int32_t min_w, int32_t min_h, int32_t max_w, int32_t max_h);
    void *xdg_state_user;
    /* M10: viewporter, display refresh, minimized state */
    struct wl_global *g_viewporter;
    uint32_t output_refresh_mhz;
    uint64_t refresh_ns;
    uint64_t last_vblank_ns;
    void (*on_xdg_minimized_cb)(void *user, uint64_t sid);
    void *xdg_minimized_user;
};

ts_surface_ctx *ts_server_find_surface(ts_server *s, uint64_t surface_id);
ts_surface_ctx *ts_server_find_surface_by_wl(ts_server *s, struct wl_resource *wl_surface);
void ts_flush_frame_callbacks(ts_surface_ctx *sc);

int ts_xdg_init(ts_server *s);
/* dmabuf_shim.c */
int ts_dmabuf_init(ts_server *s);
int ts_activation_init(ts_server *s);
void ts_activation_cleanup(ts_server *s);
int ts_dmabuf_is_buffer(struct wl_resource *buf);
int ts_dmabuf_buffer_size(struct wl_resource *buf, int32_t *out_w, int32_t *out_h);
/* cursor_shim.c */
void ts_cursor_handle_set_cursor(struct wl_client *client, struct wl_resource *r,
                                 uint32_t serial, struct wl_resource *surface,
                                 int32_t hx, int32_t hy);
int ts_xdg_on_surface_commit(ts_surface_ctx *sc);
void ts_xdg_on_surface_destroyed(ts_surface_ctx *sc);

/* Subsurface helpers (subsurface_shim.c) */
int ts_subsurface_init(ts_server *s);
void ts_subcomp_bind_public(struct wl_client *client, void *data, uint32_t version, uint32_t id);
void ts_subsurface_remove_from_order(ts_surface_ctx *sc);
/* Returns 1 if commit was handled (staged or promoted) and main loop should flush frame callbacks itself. */
int ts_subsurface_on_surface_commit(ts_surface_ctx *sc);
/* Promote staged state of sync children of psc after psc committed; returns non-zero if any promoted. */
int ts_subsurface_on_parent_commit(ts_surface_ctx *psc);
void ts_subsurface_on_surface_destroyed(ts_surface_ctx *sc);
ts_surface_ctx *ts_subsurface_root_ancestor(ts_surface_ctx *sc);
void ts_ime_on_keyboard_focus(ts_server *s, uint64_t prev_id, uint64_t new_id);
void ts_ime_on_surface_destroyed(ts_surface_ctx *sc);
void ts_ime_send_modifiers_if_grabbed(ts_server *s);
void ts_keyboard_send_key_direct(ts_server *s, uint32_t key, uint32_t state, uint32_t time_ms);
int ts_ime_forward_modifiers(ts_server *s, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group);
int ts_subsurface_collect_order(ts_server *s, uint64_t *out_ids, int max_count);
void ts_surface_promote_pending_public(ts_surface_ctx *sc);
void ts_surface_promote_pending_for_sub(ts_surface_ctx *sc, int release_only);
struct wl_list *ts_server_sub_order_list(ts_server *s);

/* Ping/pong unresponsive client checks (5s timeout). */
void ts_xdg_tick_pings(ts_server *s, uint64_t now_ms);

/* Clipboard & primary-selection shims */
struct ts_data_source {
    struct wl_list mimes;       /* list of struct ts_mime_item */
    struct wl_list link;        /* in ts_server.data_sources */
    struct wl_resource *res;
    struct wl_listener destroy_listener;
    ts_server *server;
    int is_primary;
    int alive;                  /* 1 while source is alive */
    int used;                   /* 1 once used in set_selection or start_drag */
    uint32_t supported_actions; /* wl_data_source.set_actions mask (0 = default) */
};

struct ts_mime_item {
    struct wl_list link;
    char *str;
};

int ts_data_device_init(ts_server *s);
void ts_dnd_cancel_for_lock(ts_server *s);
void ts_data_device_on_pointer_motion(ts_server *s, uint64_t surface_id, int32_t sx, int32_t sy, uint32_t time_ms);
int ts_data_device_on_pointer_button(ts_server *s, uint32_t button, uint32_t state, uint32_t time_ms);
void ts_dnd_on_surface_destroyed(ts_surface_ctx *sc);
int ts_xdg_output_init(ts_server *s);
void ts_data_device_on_keyboard_focus(ts_server *s, ts_surface_ctx *focused_sc);
void ts_data_device_on_client_destroyed(ts_server *s, struct wl_client *client);

/* Layer-shell shims */
struct layer_state {
    uint32_t layer;
    uint32_t width, height;
    uint32_t anchor;
    int32_t exclusive_zone;
    uint32_t exclusive_edge;
    int32_t margin_top, margin_right, margin_bottom, margin_left;
    uint32_t keyboard_interactivity;
    uint32_t last_cfg_serial;
    int configured;
    int dirty;
    char *namespace_str;
};

int ts_layer_shell_init(ts_server *s);
void ts_layer_shell_on_surface_destroyed(ts_surface_ctx *sc);
int ts_layer_on_surface_commit(ts_surface_ctx *sc);
int ts_server_is_layer_surface(ts_server *s, uint64_t surface_id);

#endif

/* session_lock_shim.c internal helpers */
int ts_session_lock_init(ts_server *s);
void ts_session_lock_cleanup(ts_server *s);
int ts_session_lock_on_surface_commit(ts_surface_ctx *sc);
void ts_session_lock_after_commit(ts_surface_ctx *sc);
void ts_session_lock_on_surface_destroyed(ts_surface_ctx *sc);

/* M9 presentation_shim.c */
void ts_server_send_presentation_sync_outputs(ts_server *s, struct wl_resource *fb_res);
int ts_presentation_init(ts_server *s);
void ts_presentation_on_commit(ts_surface_ctx *sc, int has_buffer);
void ts_presentation_after_present(ts_server *s);
void ts_presentation_on_surface_destroyed(ts_surface_ctx *sc);

/* M9 scale_shim.c */
int ts_scale_init(ts_server *s);
void ts_scale_on_surface_destroyed(ts_surface_ctx *sc);
void ts_scale_broadcast_preferred(ts_server *s, uint32_t frac120);

/* M10 viewporter_shim.c */
int ts_viewporter_init(ts_server *s);
void ts_viewporter_on_surface_destroyed(ts_surface_ctx *sc);
int ts_viewporter_on_commit(ts_surface_ctx *sc);
int ts_buffer_pixel_dims(struct wl_resource *buf, int32_t *out_w, int32_t *out_h);

/* M9 xdg_shim.c internal hook */
void ts_xdg_emit_state_cb(ts_surface_ctx *sc);
