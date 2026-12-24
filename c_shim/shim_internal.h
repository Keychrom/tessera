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
};

typedef struct ts_surface_ctx {
    struct wl_list link;
    struct wl_listener destroy_listener;
    struct wl_resource *wl_res;
    uint64_t id;

    struct wl_resource *pending_buffer;
    struct wl_resource *current_buffer;
    int32_t pending_w, pending_h;
    int32_t current_w, current_h;
    int32_t pending_scale, current_scale;
    int32_t has_buffer;

    struct wl_resource **frame_cbs;
    size_t frame_len;
    size_t frame_cap;

    int role; /* 0 = none, 1 = xdg_toplevel, 2 = xdg_popup, 3 = subsurface */
    struct ts_surface_ctx *sub_parent;
    struct wl_resource *sub_res;
    struct wl_listener sub_destroy_listener;
    int sub_x, sub_y;
    struct ts_surface_ctx *popup_parent;
    struct ts_xdg_surface *xds;

    /* Layer-shell (role == 4) */
    struct wl_resource *layer_res;      /* zwlr_layer_surface_v1 or NULL */
    struct layer_state *layer_st;       /* opaque layer state owned by layer_res lifetime */
    uint32_t layer_cfg_serial;
    uint32_t layer_acked_serial;
    int layer_cfg_sent;

    struct ts_server *server;
} ts_surface_ctx;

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

    struct wl_list seat_clients;
    struct wl_list surfaces;

    ts_surface_hooks hooks;
    ts_xdg_hooks xdg_hooks;
    ts_layer_hooks layer_hooks;
    ts_data_hooks data_hooks;
    void *user;
    void *xdg_user;
    void *layer_user;
    void *data_user;

    uint64_t next_surface_id;
    uint64_t kb_focus_id;
    uint64_t ptr_focus_id;
    int32_t ptr_last_screen_x, ptr_last_screen_y;

    uint32_t mods_depressed, mods_latched, mods_locked, mods_group;

    struct xkb_context *xkb_ctx;
    struct xkb_keymap *xkb_keymap;
    int keymap_fd;
    size_t keymap_size;
};

ts_surface_ctx *ts_server_find_surface(ts_server *s, uint64_t surface_id);
ts_surface_ctx *ts_server_find_surface_by_wl(ts_server *s, struct wl_resource *wl_surface);
void ts_flush_frame_callbacks(ts_surface_ctx *sc);

int ts_xdg_init(ts_server *s);
int ts_xdg_on_surface_commit(ts_surface_ctx *sc);
void ts_xdg_on_surface_destroyed(ts_surface_ctx *sc);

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
};

struct ts_mime_item {
    struct wl_list link;
    char *str;
};

int ts_data_device_init(ts_server *s);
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
