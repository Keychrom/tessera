/* M3b IME support: zwp_text_input_manager_v3, zwp_input_method_manager_v2,
 * zwp_virtual_keyboard_manager_v1.
 * Implemented from the published protocol XML specifications.
 */
#define _GNU_SOURCE
#include "shim_internal.h"
#include "xdg-shell-server-protocol.h"
#include "text-input-unstable-v3-server-protocol.h"
#include "input-method-unstable-v2-server-protocol.h"
#include "virtual-keyboard-unstable-v1-server-protocol.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct ti_obj {
    struct wl_list link;
    struct wl_listener destroy_l;
    ts_server *srv;
    struct wl_resource *res;
    uint64_t surface_id;
    uint64_t entered_surface_id; /* surface for which enter was last sent (0 = outside) */
    uint32_t commit_count; /* number of zwp_text_input_v3.commit requests */

    /* pending (double-buffered) */
    int p_enabled;
    char *p_surr;
    int p_surr_set;
    uint32_t p_cursor, p_anchor;
    uint32_t p_cause;
    uint32_t p_hint, p_purpose;
    int32_t p_rx, p_ry, p_rw, p_rh;
    int p_has_rect;

    /* current (committed) */
    int c_enabled;
    char *c_surr;
    int c_surr_set;
    uint32_t c_cursor, c_anchor;
    uint32_t c_cause;
    uint32_t c_hint, c_purpose;
    int32_t c_rx, c_ry, c_rw, c_rh;
    int c_has_rect;
} ti_obj;

typedef struct popup_ctx {
    struct wl_list link;
    struct wl_listener destroy_l;
    ts_server *srv;
    struct wl_resource *res;     /* zwp_input_popup_surface_v2 */
    ts_surface_ctx *sc;          /* wl_surface (role == 5) */
} popup_ctx;

typedef struct im_priv {
    struct wl_listener destroy_l;
    struct ime_state *g;
    /* IM pending output (double-buffered) */
    char *commit_str;
    char *preedit;
    int has_preedit;
    int32_t preedit_begin, preedit_end;
    uint32_t del_before, del_after;
} im_priv;

typedef struct grab_priv {
    struct wl_listener destroy_l;
    struct ime_state *g;
    struct wl_resource *res;
} grab_priv;

typedef struct ime_state {
    ts_server *srv;
    struct wl_list ti_list;      /* ti_obj.link */
    struct wl_list popup_list;   /* popup_ctx.link */

    struct wl_resource *im_res;  /* zwp_input_method_v2 */
    uint32_t im_done_count;      /* number of done events sent to IM */
    int im_activated;            /* current active state */

    struct wl_resource *grab;    /* zwp_input_method_keyboard_grab_v2 */
    ti_obj *active_ti;           /* enabled text_input on focused surface */
} ime_state;

static void free_str(char **p) { if (p && *p) { free(*p); *p = NULL; } }
static char *dup_str(const char *s) { return strdup(s ? s : ""); }
static void ime_flush(ime_state *g) { if (g && g->srv) ts_server_flush_clients(g->srv); }

static void ime_send_done(ime_state *g) {
    if (!g->im_res) return;
    zwp_input_method_v2_send_done(g->im_res);
    g->im_done_count++;
}

static void ime_push_text_state(ime_state *g, ti_obj *ti) {
    if (!g->im_res || !ti || !ti->c_enabled) return;
    if (ti->c_surr_set && ti->c_surr) {
        zwp_input_method_v2_send_surrounding_text(g->im_res, ti->c_surr, ti->c_cursor, ti->c_anchor);
    }
    zwp_input_method_v2_send_text_change_cause(g->im_res, ti->c_cause);
    zwp_input_method_v2_send_content_type(g->im_res, ti->c_hint, ti->c_purpose);
}

static int ti_is_focused_active(ime_state *g, ti_obj *ti) {
    if (!ti || !ti->c_enabled) return 0;
    if (g->srv->kb_focus_id != ti->surface_id) return 0;
    return 1;
}

static void notify_popup_visibility(ime_state *g) {
    if (g && g->srv->ime_hooks.on_ime_popup_created) {
        g->srv->ime_hooks.on_ime_popup_created(g->srv->ime_user, 0);
    }
}

static void ime_update_active(ime_state *g, int force_resend) {
    if (!g || !g->im_res) return;
    ti_obj *ti = g->active_ti;
    if (!ti_is_focused_active(g, ti)) {
        ti = NULL;
        ti_obj *it;
        wl_list_for_each(it, &g->ti_list, link) {
            if (ti_is_focused_active(g, it)) { ti = it; break; }
        }
        g->active_ti = ti;
    }
    int want = ti != NULL;
    if (want && (!g->im_activated || force_resend)) {
        if (!g->im_activated) { zwp_input_method_v2_send_activate(g->im_res); }
        g->im_activated = 1;
        ime_push_text_state(g, ti);
        ime_send_done(g);
        if (ti->c_has_rect) {
            popup_ctx *pc;
            wl_list_for_each(pc, &g->popup_list, link) {
                if (pc->res && pc->sc && pc->sc->wl_res && g->srv->kb_focus_id == ti->surface_id) {
                    zwp_input_popup_surface_v2_send_text_input_rectangle(pc->res, ti->c_rx, ti->c_ry, ti->c_rw, ti->c_rh);
                }
            }
            if (g->srv->ime_hooks.on_ime_cursor_rect) {
                g->srv->ime_hooks.on_ime_cursor_rect(g->srv->ime_user, ti->surface_id, ti->c_rx, ti->c_ry, ti->c_rw, ti->c_rh);
            }
        }
        ime_flush(g);
        notify_popup_visibility(g);
    } else if (!want && g->im_activated) { zwp_input_method_v2_send_deactivate(g->im_res);
        g->im_activated = 0;
        ime_send_done(g);
        ime_flush(g);
        notify_popup_visibility(g);
    }
}

/* ---------------- zwp_text_input_v3 ---------------- */

static void ti_req_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void ti_req_enable(struct wl_client *c, struct wl_resource *r) {
    (void)c; ti_obj *ti = wl_resource_get_user_data(r);
    if (ti) ti->p_enabled = 1;
}
static void ti_req_disable(struct wl_client *c, struct wl_resource *r) {
    (void)c; ti_obj *ti = wl_resource_get_user_data(r);
    if (ti) ti->p_enabled = 0;
}
static void ti_req_set_surrounding_text(struct wl_client *c, struct wl_resource *r, const char *text, int32_t cursor, int32_t anchor) {
    (void)c; ti_obj *ti = wl_resource_get_user_data(r);
    if (!ti) return;
    free_str(&ti->p_surr);
    ti->p_surr = dup_str(text);
    ti->p_cursor = cursor < 0 ? 0u : (uint32_t)cursor;
    ti->p_anchor = anchor < 0 ? 0u : (uint32_t)anchor;
    ti->p_surr_set = 1;
}
static void ti_req_set_text_change_cause(struct wl_client *c, struct wl_resource *r, uint32_t cause) {
    (void)c; ti_obj *ti = wl_resource_get_user_data(r);
    if (ti) ti->p_cause = cause;
}
static void ti_req_set_content_type(struct wl_client *c, struct wl_resource *r, uint32_t hint, uint32_t purpose) {
    (void)c; ti_obj *ti = wl_resource_get_user_data(r);
    if (ti) { ti->p_hint = hint; ti->p_purpose = purpose; }
}
static void ti_req_set_cursor_rectangle(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t width, int32_t height) {
    (void)c; ti_obj *ti = wl_resource_get_user_data(r);
    if (!ti) return;
    ti->p_rx = x; ti->p_ry = y; ti->p_rw = width; ti->p_rh = height;
    ti->p_has_rect = 1;
}

static void ti_req_commit(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    ti_obj *ti = wl_resource_get_user_data(r);
    if (!ti || !ti->srv) return;
    ts_server *srv = ti->srv;
    ime_state *g = srv->ime_state;
    if (!g) return;

    /* Spec: ignore enabling a second text_input while another one is enabled. */
    int another_enabled = 0;
    ti_obj *it;
    wl_list_for_each(it, &g->ti_list, link) {
        if (it != ti && it->c_enabled) { another_enabled = 1; break; }
    }
    ti->c_enabled = ti->p_enabled && !another_enabled;
    free_str(&ti->c_surr);
    ti->c_surr = ti->p_surr ? dup_str(ti->p_surr) : NULL;
    ti->c_surr_set = ti->p_surr_set;
    ti->c_cursor = ti->p_cursor;
    ti->c_anchor = ti->p_anchor;
    ti->c_cause = ti->p_cause;
    ti->c_hint = ti->p_hint;
    ti->c_purpose = ti->p_purpose;
    ti->c_rx = ti->p_rx; ti->c_ry = ti->p_ry; ti->c_rw = ti->p_rw; ti->c_rh = ti->p_rh;
    ti->c_has_rect = ti->p_has_rect;
    ti->commit_count++;

    if (ti->c_enabled && srv->kb_focus_id == ti->surface_id) {
        g->active_ti = ti;
    } else if (g->active_ti == ti && !ti->c_enabled) {
        g->active_ti = NULL;
    }

    ime_update_active(g, 1);
    /* Always respond with done so the client's commit counter advances. */
    if (ti->res) {
        zwp_text_input_v3_send_done(ti->res, ti->commit_count);
        ts_server_flush_clients(srv);
    }
}

static const struct zwp_text_input_v3_interface ti_impl = {
    .destroy = ti_req_destroy,
    .enable = ti_req_enable,
    .disable = ti_req_disable,
    .set_surrounding_text = ti_req_set_surrounding_text,
    .set_text_change_cause = ti_req_set_text_change_cause,
    .set_content_type = ti_req_set_content_type,
    .set_cursor_rectangle = ti_req_set_cursor_rectangle,
    .commit = ti_req_commit,
};

static void ti_on_destroy_res(struct wl_listener *l, void *data) {
    (void)data;
    ti_obj *ti = wl_container_of(l, ti, destroy_l);
    ts_server *srv = ti->srv;
    ime_state *g = srv ? srv->ime_state : NULL;
    if (g && g->active_ti == ti) g->active_ti = NULL;
    wl_list_remove(&ti->link);
    ti->res = NULL;
    free(ti->p_surr);
    free(ti->c_surr);
    free(ti);
    if (g) ime_update_active(g, 0);
}

static void timgr_req_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void timgr_get_text_input(struct wl_client *client, struct wl_resource *mr, uint32_t id, struct wl_resource *seat_res) {
    (void)seat_res;
    ts_server *s = wl_resource_get_user_data(mr);
    if (!s || !s->ime_state) return;
    ime_state *g = s->ime_state;
    ti_obj *ti = calloc(1, sizeof(*ti));
    struct wl_resource *r = wl_resource_create(client, &zwp_text_input_v3_interface, 1, id);
    if (!ti || !r) {
        if (ti) free(ti);
        if (r) wl_resource_destroy(r);
        return;
    }
    ti->srv = s;
    ti->res = r;
    ti->p_cause = ZWP_TEXT_INPUT_V3_CHANGE_CAUSE_INPUT_METHOD;
    wl_list_init(&ti->link);
    wl_list_insert(&g->ti_list, &ti->link); /* newest first */

    wl_resource_set_implementation(r, &ti_impl, ti, NULL);
    ti->destroy_l.notify = ti_on_destroy_res;
    wl_resource_add_destroy_listener(r, &ti->destroy_l);

    if (s->kb_focus_id) {
        ts_surface_ctx *sc = ts_server_find_surface(s, s->kb_focus_id);
        if (sc && sc->wl_res && wl_resource_get_client(sc->wl_res) == client) {
            ti->surface_id = s->kb_focus_id;
            ti->entered_surface_id = s->kb_focus_id;
            zwp_text_input_v3_send_enter(ti->res, sc->wl_res);
        }
    }
    ts_server_flush_clients(s);
}

static const struct zwp_text_input_manager_v3_interface timgr_impl = {
    .destroy = timgr_req_destroy,
    .get_text_input = timgr_get_text_input,
};

static void timgr_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    uint32_t v = version < 1 ? version : 1;
    struct wl_resource *r = wl_resource_create(client, &zwp_text_input_manager_v3_interface, v, id);
    if (r) wl_resource_set_implementation(r, &timgr_impl, data, NULL);
}

/* ---------------- zwp_input_popup_surface_v2 ---------------- */

static void ipopup_req_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct zwp_input_popup_surface_v2_interface ipopup_impl = {
    .destroy = ipopup_req_destroy,
};

static void ipopup_on_destroy(struct wl_listener *l, void *data) {
    (void)data;
    popup_ctx *pc = wl_container_of(l, pc, destroy_l);
    ts_server *s = pc->srv;
    if (pc->sc) {
        if (pc->sc->ime_popup_res == pc->res) {
            pc->sc->ime_popup_res = NULL;
            if (pc->sc->role == 5) pc->sc->role = 0;
        }
        pc->sc->ime_popup_active = 0;
    }
    wl_list_remove(&pc->link);
    free(pc);
    if (s) {
        ime_state *g = s->ime_state;
        if (g) ime_flush(g);
        notify_popup_visibility(g);
    }
}

/* ---------------- zwp_input_method_keyboard_grab_v2 ---------------- */

static void grab_req_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct zwp_input_method_keyboard_grab_v2_interface grab_impl = {
    .release = grab_req_release,
};

static void grab_on_destroy(struct wl_listener *l, void *data) {
    (void)data;
    grab_priv *gp = wl_container_of(l, gp, destroy_l);
    if (gp->g && gp->g->grab == gp->res) gp->g->grab = NULL;
    free(gp);
}

/* ---------------- zwp_input_method_v2 ---------------- */

static void im_req_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void im2_req_commit_string(struct wl_client *c, struct wl_resource *r, const char *text) {
    (void)c;
    im_priv *p = wl_resource_get_user_data(r);
    if (!p) return;
    free_str(&p->commit_str);
    p->commit_str = dup_str(text);
}
static void im2_req_set_preedit_string(struct wl_client *c, struct wl_resource *r, const char *text, int32_t cb, int32_t ce) {
    (void)c;
    im_priv *p = wl_resource_get_user_data(r);
    if (!p) return;
    free_str(&p->preedit);
    p->preedit = dup_str(text);
    p->has_preedit = 1;
    p->preedit_begin = cb;
    p->preedit_end = ce;
}
static void im2_req_delete_surrounding_text(struct wl_client *c, struct wl_resource *r, uint32_t before_length, uint32_t after_length) {
    (void)c;
    im_priv *p = wl_resource_get_user_data(r);
    if (!p) return;
    p->del_before = before_length;
    p->del_after = after_length;
}
static void im2_req_commit(struct wl_client *c, struct wl_resource *r, uint32_t serial) {
    (void)c;
    im_priv *p = wl_resource_get_user_data(r);
    if (!p || !p->g) return;
    ime_state *g = p->g;
    ti_obj *ti = g->active_ti;
    if (serial != g->im_done_count) {
        /* Protocol: mismatched serial must not modify text_input state */
    } else if (ti && ti->res && g->srv->kb_focus_id == ti->surface_id && g->im_activated) {
        if (p->del_before > 0 || p->del_after > 0) {
            zwp_text_input_v3_send_delete_surrounding_text(ti->res, p->del_before, p->del_after);
        }
        if (p->commit_str && p->commit_str[0]) {
            zwp_text_input_v3_send_commit_string(ti->res, p->commit_str);
        }
        if (p->has_preedit) {
            zwp_text_input_v3_send_preedit_string(ti->res, p->preedit ? p->preedit : "",
                                                 p->preedit_begin, p->preedit_end);
        } else if (p->commit_str && p->commit_str[0]) {
            zwp_text_input_v3_send_preedit_string(ti->res, "", 0, 0);
        }
        /* done serial = number of commit requests from this text_input (protocol spec) */
        zwp_text_input_v3_send_done(ti->res, ti->commit_count);
        ts_server_flush_clients(g->srv);
    }

    free_str(&p->commit_str);
    free_str(&p->preedit);
    p->has_preedit = 0;
    p->preedit_begin = 0;
    p->preedit_end = 0;
    p->del_before = 0;
    p->del_after = 0;
    (void)serial;
}

static void im2_req_get_input_popup_surface(struct wl_client *client, struct wl_resource *imr, uint32_t id, struct wl_resource *surf) {
    im_priv *p = wl_resource_get_user_data(imr);
    ts_surface_ctx *sc = wl_resource_get_user_data(surf);
    if (!p || !sc || !sc->server) {
        wl_resource_post_error(imr, XDG_WM_BASE_ERROR_ROLE, "invalid surface");
        return;
    }
    ime_state *g = p->g;
    if (sc->role != 0 || sc->xds || sc->sub_res || sc->ime_popup_res) {
        wl_resource_post_error(imr, XDG_WM_BASE_ERROR_ROLE, "wl_surface already has a role");
        return;
    }
    struct wl_resource *r = wl_resource_create(client, &zwp_input_popup_surface_v2_interface, 1, id);
    if (!r) return;
    popup_ctx *pc = calloc(1, sizeof(*pc));
    if (!pc) { wl_resource_destroy(r); return; }
    sc->role = 5;
    sc->ime_popup_res = r;
    sc->ime_popup_active = g->im_activated ? 1 : 0;
    pc->srv = sc->server;
    pc->res = r;
    pc->sc = sc;
    wl_list_init(&pc->link);
    wl_list_insert(g->popup_list.prev, &pc->link);
    wl_resource_set_implementation(r, &ipopup_impl, pc, NULL);
    pc->destroy_l.notify = ipopup_on_destroy;
    wl_resource_add_destroy_listener(r, &pc->destroy_l);

    if (g->active_ti && g->active_ti->c_has_rect) {
        zwp_input_popup_surface_v2_send_text_input_rectangle(pc->res, g->active_ti->c_rx, g->active_ti->c_ry, g->active_ti->c_rw, g->active_ti->c_rh);
    }
    notify_popup_visibility(g);
    ts_server_flush_clients(g->srv);
}

static void im2_req_grab_keyboard(struct wl_client *client, struct wl_resource *imr, uint32_t id) {
    im_priv *p = wl_resource_get_user_data(imr);
    if (!p || !p->g) return;
    ime_state *g = p->g;
    if (g->grab) {
        struct wl_resource *old = g->grab;
        g->grab = NULL;
        wl_resource_destroy(old);
    }
    struct wl_resource *kr = wl_resource_create(client, &zwp_input_method_keyboard_grab_v2_interface, 1, id);
    if (!kr) return;
    g->grab = kr;
    wl_resource_set_implementation(kr, &grab_impl, g, NULL);
    grab_priv *gp = calloc(1, sizeof(*gp));
    if (gp) {
        gp->g = g;
        gp->res = kr;
        gp->destroy_l.notify = grab_on_destroy;
        wl_resource_add_destroy_listener(kr, &gp->destroy_l);
    }
    ts_server *s = g->srv;
    if (s->keymap_fd >= 0) {
        zwp_input_method_keyboard_grab_v2_send_keymap(kr, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, s->keymap_fd, (uint32_t)s->keymap_size);
    }
    zwp_input_method_keyboard_grab_v2_send_repeat_info(kr, 30, 400);
    ts_server_flush_clients(s);
}

static const struct zwp_input_method_v2_interface im_impl = {
    .destroy = im_req_destroy,
    .commit_string = im2_req_commit_string,
    .set_preedit_string = im2_req_set_preedit_string,
    .delete_surrounding_text = im2_req_delete_surrounding_text,
    .commit = im2_req_commit,
    .get_input_popup_surface = im2_req_get_input_popup_surface,
    .grab_keyboard = im2_req_grab_keyboard,
};

static void im_on_destroy(struct wl_listener *l, void *data) {
    (void)data;
    im_priv *p = wl_container_of(l, p, destroy_l);
    ime_state *g = p->g;
    if (g && g->im_res) {
        struct wl_resource *gr = g->grab;
        g->grab = NULL;
        if (gr) wl_resource_destroy(gr);
        g->im_res = NULL;
        g->im_activated = 0;
        notify_popup_visibility(g);
    }
    free_str(&p->commit_str);
    free_str(&p->preedit);
    free(p);
}

static void imgr_req_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void imgr_get_input_method(struct wl_client *client, struct wl_resource *mr, struct wl_resource *seat_res, uint32_t id) {
    (void)seat_res;
    ts_server *s = wl_resource_get_user_data(mr);
    if (!s || !s->ime_state) return;
    ime_state *g = s->ime_state;
    struct wl_resource *r = wl_resource_create(client, &zwp_input_method_v2_interface, 1, id);
    if (!r) return;
    if (g->im_res) {
        static const struct zwp_input_method_v2_interface im_inert_impl = {
            .destroy = im_req_destroy,
        };
        wl_resource_set_implementation(r, &im_inert_impl, NULL, NULL);
        zwp_input_method_v2_send_unavailable(r);
        ts_server_flush_clients(s);
        return;
    }
    im_priv *p = calloc(1, sizeof(*p));
    if (!p) { wl_resource_destroy(r); return; }
    p->g = g;
    g->im_res = r;
    g->im_done_count = 0;
    g->im_activated = 0;
    wl_resource_set_implementation(r, &im_impl, p, NULL);
    p->destroy_l.notify = im_on_destroy;
    wl_resource_add_destroy_listener(r, &p->destroy_l);

    if (g->active_ti && g->active_ti->c_enabled && s->kb_focus_id == g->active_ti->surface_id) {
        ime_update_active(g, 1);
    }
    ts_server_flush_clients(s);
}

static const struct zwp_input_method_manager_v2_interface imgr_impl = {
    .destroy = imgr_req_destroy,
    .get_input_method = imgr_get_input_method,
};

static void imgr_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    uint32_t v = version < 1 ? version : 1;
    struct wl_resource *r = wl_resource_create(client, &zwp_input_method_manager_v2_interface, v, id);
    if (r) wl_resource_set_implementation(r, &imgr_impl, data, NULL);
}

/* ---------------- zwp_virtual_keyboard_v1 ---------------- */

static void vk_req_keymap(struct wl_client *c, struct wl_resource *r, uint32_t format, int32_t fd, uint32_t size) {
    (void)c; (void)r; (void)format; (void)size;
    if (fd >= 0) close(fd);
}
/* Deliver key from IM's virtual keyboard directly to the focused application,
   bypassing the IM keyboard grab (otherwise unhandled keys loop back to the IM). */
void ts_keyboard_send_key_direct(ts_server *s, uint32_t key, uint32_t state, uint32_t time_ms);

static void vk_req_key(struct wl_client *c, struct wl_resource *r, uint32_t time, uint32_t key, uint32_t state) {
    (void)c; (void)r;
    ts_server *s = wl_resource_get_user_data(r);
    if (!s) return;
    ts_keyboard_send_key_direct(s, key, state, time);
}
static void vk_req_modifiers(struct wl_client *c, struct wl_resource *r, uint32_t mods_depressed, uint32_t mods_latched, uint32_t mods_locked, uint32_t group) {
    (void)c; (void)r;
    ts_server *s = wl_resource_get_user_data(r);
    if (!s) return;
    if (ts_ime_forward_modifiers(s, mods_depressed, mods_latched, mods_locked, group)) return;
    ts_keyboard_send_modifiers(s, mods_depressed, mods_latched, mods_locked, group);
}
static void vk_req_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static const struct zwp_virtual_keyboard_v1_interface vk_impl = {
    .keymap = vk_req_keymap,
    .key = vk_req_key,
    .modifiers = vk_req_modifiers,
    .destroy = vk_req_destroy,
};

static void vkmgr_req_create_virtual_keyboard(struct wl_client *client, struct wl_resource *mr, struct wl_resource *seat_res, uint32_t id) {
    (void)seat_res;
    ts_server *s = wl_resource_get_user_data(mr);
    struct wl_resource *r = wl_resource_create(client, &zwp_virtual_keyboard_v1_interface, 1, id);
    if (r) wl_resource_set_implementation(r, &vk_impl, s, NULL);
}
static const struct zwp_virtual_keyboard_manager_v1_interface vkmgr_impl = {
    .create_virtual_keyboard = vkmgr_req_create_virtual_keyboard,
};
static void vkmgr_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    uint32_t v = version < 1 ? version : 1;
    struct wl_resource *r = wl_resource_create(client, &zwp_virtual_keyboard_manager_v1_interface, v, id);
    if (r) wl_resource_set_implementation(r, &vkmgr_impl, data, NULL);
}

/* ---------------- Hooks from server_shim.c ---------------- */

int ts_ime_init(ts_server *s) {
    if (!s) return -1;
    ime_state *g = calloc(1, sizeof(*g));
    if (!g) return -1;
    g->srv = s;
    wl_list_init(&g->ti_list);
    wl_list_init(&g->popup_list);
    s->ime_state = g;

    struct wl_display *d = s->display;
    struct wl_global *g1 = wl_global_create(d, &zwp_text_input_manager_v3_interface, 1, s, timgr_bind);
    struct wl_global *g2 = wl_global_create(d, &zwp_input_method_manager_v2_interface, 1, s, imgr_bind);
    struct wl_global *g3 = wl_global_create(d, &zwp_virtual_keyboard_manager_v1_interface, 1, s, vkmgr_bind);
    return (g1 && g2 && g3) ? 0 : -1;
}

void ts_server_set_ime_hooks(ts_server *s, const ts_ime_hooks *hooks, void *user) {
    if (!s || !hooks) return;
    s->ime_hooks = *hooks;
    s->ime_user = user;
}

void ts_ime_on_keyboard_focus(ts_server *s, uint64_t prev_id, uint64_t new_id) {
    if (!s || !s->ime_state) return;
    ime_state *g = s->ime_state;
    /* Leave for every text_input that had enter on prev_id */
    if (prev_id && prev_id != new_id) {
        ts_surface_ctx *psc = ts_server_find_surface(s, prev_id);
        ti_obj *it;
        wl_list_for_each(it, &g->ti_list, link) {
            if (it->res && it->entered_surface_id == prev_id) {
                if (psc && psc->wl_res) zwp_text_input_v3_send_leave(it->res, psc->wl_res);
                it->entered_surface_id = 0;
            }
        }
    }
    if (g->active_ti && !ti_is_focused_active(g, g->active_ti)) g->active_ti = NULL;

    if (new_id) {
        ts_surface_ctx *nsc = ts_server_find_surface(s, new_id);
        if (nsc && nsc->wl_res) {
            struct wl_client *cl = wl_resource_get_client(nsc->wl_res);
            ti_obj *nt = NULL, *it;
            /* Prefer text_input already bound to this surface and belonging to this client */
            wl_list_for_each(it, &g->ti_list, link) {
                if (it->res && it->surface_id == new_id && wl_resource_get_client(it->res) == cl) { nt = it; break; }
            }
            if (!nt) {
                /* Most recently created text_input belonging to this client */
                wl_list_for_each(it, &g->ti_list, link) {
                    if (it->res && wl_resource_get_client(it->res) == cl) { nt = it; break; }
                }
            }
            if (nt && nt->entered_surface_id != new_id) {
                zwp_text_input_v3_send_enter(nt->res, nsc->wl_res);
                nt->entered_surface_id = new_id;
            }
            if (nt) {
                nt->surface_id = new_id;
                if (nt->c_enabled) g->active_ti = nt;
                else if (g->active_ti == nt) g->active_ti = NULL;
            }
        }
    }

    if (g->im_res) {
        ime_update_active(g, 1);
    } else {
        ime_flush(g);
    }
}

void ts_ime_on_surface_destroyed(ts_surface_ctx *sc) {
    if (!sc || !sc->server || !sc->server->ime_state) return;
    ime_state *g = sc->server->ime_state;
    ti_obj *ti;
    wl_list_for_each(ti, &g->ti_list, link) {
        if (ti->surface_id == sc->id) {
            ti->surface_id = 0;
            ti->c_enabled = 0;
            ti->p_enabled = 0;
            if (g->active_ti == ti) g->active_ti = NULL;
        }
    }
    /* popup_ctx holds sc pointer; its lifetime is tied to the wl_surface resource
       which is destroyed before surface_on_destroy returns. Clear dangling sc. */
    popup_ctx *pc;
    wl_list_for_each(pc, &g->popup_list, link) {
        if (pc->sc == sc) pc->sc = NULL;
    }
}

int ts_ime_forward_key(ts_server *s, uint32_t key, uint32_t state, uint32_t time_ms) {
    if (!s || !s->ime_state) return 0;
    ime_state *g = s->ime_state;
    if (!g->grab || !g->im_activated) return 0;
    /* Track modifier latch/lock bits for IM grab events */
    zwp_input_method_keyboard_grab_v2_send_key(g->grab, wl_display_next_serial(s->display), time_ms, key, state);
    ts_ime_send_modifiers_if_grabbed(s);
    ts_server_flush_clients(s);
    return 1;
}

void ts_ime_send_modifiers_if_grabbed(ts_server *s) {
    if (!s || !s->ime_state) return;
    ime_state *g = s->ime_state;
    if (g->grab && g->im_activated) {
        zwp_input_method_keyboard_grab_v2_send_modifiers(g->grab, wl_display_next_serial(s->display),
            s->mods_depressed, s->mods_latched, s->mods_locked, s->mods_group);
        ts_server_flush_clients(s);
    }
}

int ts_ime_is_active(ts_server *s) {
    if (!s || !s->ime_state) return 0;
    ime_state *g = s->ime_state;
    return (g->im_res && g->im_activated) ? 1 : 0;
}

int ts_ime_is_popup_visible(ts_server *s) {
    return (int)ts_ime_visible_popup_surface(s);
}

int ts_ime_surface_is_popup(ts_server *s, uint64_t surface_id) {
    ts_surface_ctx *sc = ts_server_find_surface(s, surface_id);
    return (sc && sc->role == 5 && sc->ime_popup_res) ? 1 : 0;
}

int ts_ime_has_keyboard_grab(ts_server *s) {
    if (!s || !s->ime_state) return 0;
    ime_state *g = s->ime_state;
    return (g->grab && g->im_activated) ? 1 : 0;
}

uint64_t ts_ime_visible_popup_surface(ts_server *s) {
    if (!s || !s->ime_state) return 0;
    ime_state *g = s->ime_state;
    if (!g->im_res || !g->im_activated) return 0;
    /* Prefer the most recently created popup that currently has a buffer */
    popup_ctx *pc;
    wl_list_for_each(pc, &g->popup_list, link) {
        if (pc->sc && pc->sc->role == 5 && pc->sc->current_buffer && pc->sc->current_w > 0) {
            return pc->sc->id;
        }
    }
    return 0;
}
