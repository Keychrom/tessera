#define _GNU_SOURCE 1
#include "shim_internal.h"
#include "primary-selection-server-protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ------------------------------------------------------------------
 * Clipboard (wl_data_device) & primary selection shim.
 * Selection is advertised to every existing matching device and replayed
 * to newly created devices, so clipboard copy/paste works without DnD
 * drag tracking. Offers keep a non-owning pointer to the source struct
 * and clear it through a source destroy listener.
 * ------------------------------------------------------------------ */

struct ts_device_entry {
    struct wl_list link;
    struct wl_resource *res;
    struct wl_listener destroy_listener;
    ts_server *server;
    int is_primary;
    struct wl_resource *current_offer; /* borrowed */
};

struct offer_ctx {
    struct wl_resource *res;
    struct ts_data_source *source;      /* NULL once source destroyed */
    struct wl_listener source_listener;
    int listening;
    struct wl_list mimes;               /* list of struct ts_mime_item */
    int is_primary;
    ts_server *server;
    int dnd_offer;
};

static void dnd_cancel_internal(ts_server *s, int notify_source);
static void dnd_complete_success(ts_server *s);
static uint32_t dnd_negotiate_action(uint32_t source_mask, uint32_t target_mask, uint32_t preferred);

static void mime_list_free(struct wl_list *list) {
    struct ts_mime_item *m, *tmp;
    wl_list_for_each_safe(m, tmp, list, link) {
        wl_list_remove(&m->link);
        free(m->str);
        free(m);
    }
}

static void mime_list_add(struct wl_list *list, const char *mime) {
    if (!mime) return;
    struct ts_mime_item *m = calloc(1, sizeof(*m));
    if (!m) return;
    m->str = strdup(mime);
    if (!m->str) { free(m); return; }
    wl_list_init(&m->link);
    wl_list_insert(list, &m->link);
}

static void offer_receive(struct wl_client *client, struct wl_resource *r, const char *mime, int32_t fd) {
    (void)client;
    struct offer_ctx *oc = wl_resource_get_user_data(r);
    if (fd < 0) return;
    if (!oc || !oc->source || !oc->source->alive || !oc->source->res) {
        close(fd);
        return;
    }
    /* libwayland-server duplicates fd internally (F_DUPFD_CLOEXEC) when marshaling the send
       event and closes only that duplicate after flushing. The caller owns the original fd,
       so we must close it right after posting the event, otherwise the compositor keeps a
       pipe writer open and the reader never sees EOF. */
    if (oc->is_primary) {
        zwp_primary_selection_source_v1_send_send(oc->source->res, mime, fd);
    } else {
        wl_data_source_send_send(oc->source->res, mime, fd);
    }
    close(fd);
    ts_server_flush_clients(oc->source->server);
}

static void offer_accept(struct wl_client *client, struct wl_resource *r, uint32_t serial, const char *mime_type) {
    (void)client; (void)r; (void)serial;
    struct offer_ctx *oc = wl_resource_get_user_data(r);
    if (oc && oc->source && oc->source->alive && oc->source->res && mime_type) {
        wl_data_source_send_target(oc->source->res, mime_type);
    }
}

static void offer_destroy_req(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static void offer_finish(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    struct offer_ctx *oc = wl_resource_get_user_data(r);
    if (!oc || !oc->dnd_offer || !oc->server) return;
    ts_server *s = oc->server;
    if (s->dnd_offer != r || !s->dnd_active) return;
    if (!s->dnd_dropped) {
        wl_resource_post_error(r, WL_DATA_OFFER_ERROR_INVALID_FINISH, "finish called before drop");
        return;
    }
    dnd_complete_success(s);
}

static void offer_set_actions(struct wl_client *client, struct wl_resource *r, uint32_t actions, uint32_t preferred) {
    (void)client;
    struct offer_ctx *oc = wl_resource_get_user_data(r);
    if (!oc || !oc->dnd_offer || !oc->server) return;
    const uint32_t valid_mask = WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY |
                                WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE |
                                WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK;
    if ((actions & ~valid_mask) != 0) {
        wl_resource_post_error(r, WL_DATA_OFFER_ERROR_INVALID_ACTION_MASK, "invalid action mask");
        return;
    }
    if (preferred != WL_DATA_DEVICE_MANAGER_DND_ACTION_NONE && preferred != valid_mask &&
        preferred != WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY &&
        preferred != WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE) {
        if (preferred != WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK) {
            wl_resource_post_error(r, WL_DATA_OFFER_ERROR_INVALID_ACTION, "invalid preferred action");
            return;
        }
    }
    ts_server *s = oc->server;
    if (s->dnd_offer != r || !s->dnd_active || s->dnd_dropped) return;
    s->dnd_offer_actions = actions;
    s->dnd_offer_preferred = preferred;
    uint32_t act = dnd_negotiate_action(s->dnd_source_actions, actions, preferred);
    s->dnd_action = act;
    if (wl_resource_get_version(r) >= 3) wl_data_offer_send_action(r, act);
    if (s->dnd_source && s->dnd_source->alive && s->dnd_source->res &&
        wl_resource_get_version(s->dnd_source->res) >= 3) {
        wl_data_source_send_action(s->dnd_source->res, act);
    }
    ts_server_flush_clients(s);
}

static const struct wl_data_offer_interface data_offer_impl = {
    .accept = offer_accept,
    .receive = offer_receive,
    .destroy = offer_destroy_req,
    .finish = offer_finish,
    .set_actions = offer_set_actions,
};

static void ps_offer_receive(struct wl_client *client, struct wl_resource *r, const char *mime, int32_t fd) {
    offer_receive(client, r, mime, fd);
}

static const struct zwp_primary_selection_offer_v1_interface ps_offer_impl = {
    .receive = ps_offer_receive,
    .destroy = offer_destroy_req,
};

static void offer_source_gone(struct wl_listener *l, void *data) {
    (void)data;
    struct offer_ctx *oc = wl_container_of(l, oc, source_listener);
    oc->source = NULL;
    oc->listening = 0;
}

static void offer_on_destroy(struct wl_resource *r) {
    struct offer_ctx *oc = wl_resource_get_user_data(r);
    if (!oc) return;
    ts_server *s = oc->server;
    int complete_dnd = (oc->dnd_offer && s && s->dnd_active && s->dnd_offer == r && s->dnd_dropped);
    if (s && s->dnd_offer == r) {
        s->dnd_offer = NULL;
    }
    if (oc->listening) {
        wl_list_remove(&oc->source_listener.link);
        oc->listening = 0;
    }
    mime_list_free(&oc->mimes);
    free(oc);
    if (complete_dnd && s && s->dnd_active) {
        dnd_complete_success(s);
    }
}

static struct wl_resource *offer_create(struct wl_client *client, struct ts_data_source *src, int is_primary, uint32_t dev_ver) {
    struct offer_ctx *oc = calloc(1, sizeof(*oc));
    if (!oc) return NULL;
    wl_list_init(&oc->mimes);
    oc->is_primary = is_primary;

    struct wl_resource *r;
    if (is_primary) {
        r = wl_resource_create(client, &zwp_primary_selection_offer_v1_interface, 1, 0);
        if (r) wl_resource_set_implementation(r, &ps_offer_impl, oc, offer_on_destroy);
    } else {
        uint32_t ver = dev_ver < 3 ? dev_ver : 3;
        r = wl_resource_create(client, &wl_data_offer_interface, ver, 0);
        if (r) wl_resource_set_implementation(r, &data_offer_impl, oc, offer_on_destroy);
    }
    if (!r) {
        free(oc);
        return NULL;
    }
    oc->res = r;
    oc->server = src ? src->server : NULL;

    /* Mime list is stored now; wl_data_offer.offer events must be emitted only AFTER
       wl_data_device.data_offer introduces the new object id to the client. */
    if (src) {
        struct ts_mime_item *m;
        wl_list_for_each(m, &src->mimes, link) {
            mime_list_add(&oc->mimes, m->str);
        }
        oc->source = src;
        oc->source_listener.notify = offer_source_gone;
        wl_resource_add_destroy_listener(src->res, &oc->source_listener);
        oc->listening = 1;
    }
    return r;
}

/* ---------------- Selection broadcast ---------------- */

static struct ts_data_source *get_source_slot(ts_server *s, int is_primary) {
    return is_primary ? s->primary_source : s->selection_source;
}

static int device_client_has_focus(ts_server *s, struct ts_device_entry *de) {
    if (s->kb_focus_id == 0) return 0;
    ts_surface_ctx *sc = ts_server_find_surface(s, s->kb_focus_id);
    return sc && sc->wl_res && wl_resource_get_client(sc->wl_res) == wl_resource_get_client(de->res);
}

static void send_selection_to_device(struct ts_device_entry *de) {
    ts_server *s = de->server;
    struct ts_data_source *src = get_source_slot(s, de->is_primary);

    /* Never destroy offers on the server side; the client owns their lifecycle.
       Broadcast selection offers to data devices (non-focused clients may also
       query clipboard state or act as clipboard utilities without a surface). */
    (void)device_client_has_focus;

    struct wl_client *owner = de->is_primary ? s->primary_client : s->selection_client;
    struct wl_client *dclient = wl_resource_get_client(de->res);
    if (!src || !src->alive || !src->res || (owner == dclient && owner != NULL)) {
        if (de->is_primary) {
            zwp_primary_selection_device_v1_send_selection(de->res, NULL);
        } else {
            wl_data_device_send_selection(de->res, NULL);
        }
        return;
    }

    struct wl_resource *offer = offer_create(dclient, src, de->is_primary, wl_resource_get_version(de->res));
    if (!offer) {
        if (de->is_primary) zwp_primary_selection_device_v1_send_selection(de->res, NULL);
        else wl_data_device_send_selection(de->res, NULL);
        return;
    }

    if (de->is_primary) {
        zwp_primary_selection_device_v1_send_data_offer(de->res, offer);
        struct ts_mime_item *m;
        wl_list_for_each(m, &src->mimes, link) zwp_primary_selection_offer_v1_send_offer(offer, m->str);
        zwp_primary_selection_device_v1_send_selection(de->res, offer);
    } else {
        wl_data_device_send_data_offer(de->res, offer);
        struct ts_mime_item *m;
        wl_list_for_each(m, &src->mimes, link) wl_data_offer_send_offer(offer, m->str);
        wl_data_device_send_selection(de->res, offer);
    }
    de->current_offer = offer;
}

/* ---------------- Devices ---------------- */

static void device_set_selection(struct wl_client *client, struct wl_resource *r, struct wl_resource *src_res, uint32_t serial) {
    (void)serial;
    struct ts_device_entry *de = wl_resource_get_user_data(r);
    if (!de) return;
    ts_server *s = de->server;
    int is_primary = de->is_primary;

    struct ts_data_source *src = NULL;
    if (src_res) {
        src = wl_resource_get_user_data(src_res);
        if (!src || !src->alive || src->server != s || src->is_primary != is_primary) return;
        if (src->used) {
            wl_resource_post_error(r, WL_DATA_DEVICE_ERROR_USED_SOURCE, "data source already used");
            fprintf(stderr, "[dnd] USED_SOURCE rejected in set_selection\n");
            return;
        }
        src->used = 1;
    }

    struct ts_data_source **slot = is_primary ? &s->primary_source : &s->selection_source;
    struct wl_client **owner_slot = is_primary ? &s->primary_client : &s->selection_client;

    struct ts_data_source *old = *slot;

    *slot = src;
    *owner_slot = src ? client : NULL;

    if (old && old != src && old->alive && old->res) {
        if (is_primary) {
            zwp_primary_selection_source_v1_send_cancelled(old->res);
        } else {
            wl_data_source_send_cancelled(old->res);
        }
    }
    /* Per spec, the owner of a non-NULL new selection is not sent the selection event. */
    struct ts_device_entry *it;
    wl_list_for_each(it, &s->data_devices, link) {
        if (it->is_primary != is_primary) continue;
        if (src && wl_resource_get_client(it->res) == client) continue;
        send_selection_to_device(it);
    }
    if (s->data_hooks.on_selection_changed) {
        s->data_hooks.on_selection_changed(s->data_user, is_primary, src != NULL);
    }
    ts_server_flush_clients(s);
}

/* ---------------- Drag and drop (wl_data_device DND, M8) ---------------- */

static uint32_t dnd_negotiate_action(uint32_t source_mask, uint32_t target_mask, uint32_t preferred) {
    uint32_t avail = source_mask & target_mask;
    if (preferred != WL_DATA_DEVICE_MANAGER_DND_ACTION_NONE && (avail & preferred)) {
        return preferred;
    }
    if (avail & WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY) return WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
    if (avail & WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE) return WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE;
    if (avail & WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK) return WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK;
    return WL_DATA_DEVICE_MANAGER_DND_ACTION_NONE;
}

static void dnd_emit_change(ts_server *s, int active, uint64_t icon_id) {
    if (s->on_dnd_change) s->on_dnd_change(s->dnd_change_user, active, icon_id);
    ts_server_flush_clients(s);
}

static void dnd_clear_fields(ts_server *s) {
    s->dnd_active = 0;
    s->dnd_dropped = 0;
    s->dnd_enter_sent = 0;
    s->dnd_source = NULL;
    s->dnd_client = NULL;
    s->dnd_origin_id = 0;
    s->dnd_icon_id = 0;
    s->dnd_over_id = 0;
    s->dnd_offer = NULL;
    s->dnd_target_dev = NULL;
    s->dnd_action = 0;
}

static void dnd_cancel_internal(ts_server *s, int notify_source) {
    if (!s || !s->dnd_active) return;
    struct ts_data_source *ds = s->dnd_source;
    struct ts_device_entry *dev = (struct ts_device_entry *)s->dnd_target_dev;
    struct wl_resource *offer = s->dnd_offer;

    /* Detach from server before destroying sub-objects so their dtors do not re-enter. */
    int had_dropped = s->dnd_dropped;
    uint64_t over_id = s->dnd_over_id;
    dnd_clear_fields(s);
    s->dnd_cancelled_total++;

    if (!had_dropped && dev && dev->res && over_id != 0) {
        wl_data_device_send_leave(dev->res);
    }
    if (offer) {
        wl_resource_destroy(offer);
    }
    if (notify_source && ds && ds->alive && ds->res) {
        wl_data_source_send_cancelled(ds->res);
    }
    fprintf(stderr, "[dnd] cancelled (notify_source=%d cancelled_total=%d)\n", notify_source, s->dnd_cancelled_total);
    dnd_emit_change(s, 0, 0);
}

static void dnd_complete_success(ts_server *s) {
    if (!s || !s->dnd_active) return;
    struct ts_data_source *ds = s->dnd_source;
    struct wl_resource *offer = s->dnd_offer;
    uint32_t act = s->dnd_action;
    dnd_clear_fields(s);
    s->dnd_completed_total++;

    if (ds && ds->alive && ds->res) {
        if (wl_resource_get_version(ds->res) >= 3) {
            wl_data_source_send_action(ds->res, act);
            wl_data_source_send_dnd_finished(ds->res);
        }
    }
    /* Offer object remains owned by target client until client destroys it. */
    (void)offer;
    fprintf(stderr, "[dnd] completed via finish (completed_total=%d)\n", s->dnd_completed_total);
    dnd_emit_change(s, 0, 0);
}

static void dnd_perform_drop(ts_server *s) {
    if (!s || !s->dnd_active || s->dnd_dropped) return;
    s->dnd_dropped = 1;
    s->dnd_drop_total++;

    struct ts_data_source *ds = s->dnd_source;
    struct ts_device_entry *dev = (struct ts_device_entry *)s->dnd_target_dev;

    if (ds && ds->alive && ds->res && wl_resource_get_version(ds->res) >= 3) {
        wl_data_source_send_dnd_drop_performed(ds->res);
    }
    if (dev && dev->res && s->dnd_offer && s->dnd_over_id != 0 && s->dnd_enter_sent) {
        wl_data_device_send_drop(dev->res);
        fprintf(stderr, "[dnd] drop event sent to target\n");
        ts_server_flush_clients(s);
    } else {
        /* Dropped outside any accepting target surface: cancel the drag for source. */
        dnd_cancel_internal(s, 1);
    }
}

static void data_device_start_drag(struct wl_client *client, struct wl_resource *r, struct wl_resource *src_res,
                                   struct wl_resource *origin_res, struct wl_resource *icon_res, uint32_t serial) {
    struct ts_device_entry *de = (struct ts_device_entry *)wl_resource_get_user_data(r);
    ts_server *s = de ? de->server : NULL;
    if (!s) return;
    if (s->session_lock_latched) {
        fprintf(stderr, "[dnd] start_drag ignored while session locked\n");
        return;
    }
    if (!origin_res || wl_resource_get_client(origin_res) != client) {
        wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "invalid origin surface");
        return;
    }
    ts_surface_ctx *origin_sc = ts_server_find_surface_by_wl(s, origin_res);
    if (!origin_sc) {
        wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "origin surface not tracked");
        return;
    }

    struct ts_data_source *ds = NULL;
    if (src_res) {
        ds = (struct ts_data_source *)wl_resource_get_user_data(src_res);
        if (!ds || !ds->alive || ds->is_primary || ds->server != s ||
            wl_resource_get_client(src_res) != client) {
            wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "invalid data source");
            return;
        }
        if (ds->used) {
            wl_resource_post_error(r, WL_DATA_DEVICE_ERROR_USED_SOURCE, "data source already used in set_selection or start_drag");
            fprintf(stderr, "[dnd] USED_SOURCE rejected in start_drag\n");
            return;
        }
    }

    ts_surface_ctx *icon_sc = NULL;
    if (icon_res) {
        if (wl_resource_get_client(icon_res) != client) {
            wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "icon belongs to another client");
            return;
        }
        icon_sc = ts_server_find_surface_by_wl(s, icon_res);
        if (!icon_sc) {
            wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "icon surface not tracked");
            return;
        }
        if (icon_sc->role != 0) {
            wl_resource_post_error(r, WL_DATA_DEVICE_ERROR_ROLE, "icon surface already has a role");
            fprintf(stderr, "[dnd] icon ROLE error rejected (existing role=%d)\n", icon_sc->role);
            return;
        }
    }

    if (s->dnd_active) {
        dnd_cancel_internal(s, 1);
    }

    if (ds) ds->used = 1;

    s->dnd_active = 1;
    s->dnd_dropped = 0;
    s->dnd_enter_sent = 0;
    s->dnd_serial = serial;
    s->dnd_source = ds;
    s->dnd_client = client;
    s->dnd_origin_id = origin_sc->id;
    s->dnd_icon_id = icon_sc ? icon_sc->id : 0;
    s->dnd_over_id = 0;
    s->dnd_offer = NULL;
    s->dnd_target_dev = NULL;
    s->dnd_offer_actions = 0;
    s->dnd_offer_preferred = WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
    s->dnd_source_actions = (ds && ds->supported_actions) ? ds->supported_actions :
        (WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY | WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE | WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK);
    s->dnd_action = WL_DATA_DEVICE_MANAGER_DND_ACTION_NONE;

    if (icon_sc) {
        icon_sc->role = TS_ROLE_DND_ICON;
        icon_sc->sub_parent = NULL;
        icon_sc->icon_dx = 0;
        icon_sc->icon_dy = 0;
    }
    fprintf(stderr, "[dnd] start_drag active icon_id=%llu\n", (unsigned long long)s->dnd_icon_id);
    dnd_emit_change(s, 1, s->dnd_icon_id);
}

static void data_device_release(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static const struct wl_data_device_interface data_device_impl = {
    .start_drag = data_device_start_drag,
    .set_selection = device_set_selection,
    .release = data_device_release,
};

static const struct zwp_primary_selection_device_v1_interface ps_device_impl = {
    .set_selection = device_set_selection,
    .destroy = data_device_release,
};

static void device_on_destroy(struct wl_resource *r) {
    struct ts_device_entry *de = wl_resource_get_user_data(r);
    if (!de) return;
    if (de->server && de->server->dnd_target_dev == (void *)de) {
        ts_server *s = de->server;
        s->dnd_target_dev = NULL;
        s->dnd_over_id = 0;
        s->dnd_enter_sent = 0;
        if (s->dnd_offer) {
            struct wl_resource *o = s->dnd_offer;
            s->dnd_offer = NULL;
            wl_resource_destroy(o);
        }
        if (!s->dnd_dropped) {
            /* Keep drag alive over no target; icon stays with cursor until release. */
        }
    }
    wl_list_remove(&de->link);
    free(de);
}

/* We must pass destroy callback through wl_resource_set_implementation at creation time. */
static struct ts_device_entry *make_device(ts_server *s, struct wl_client *client, uint32_t ver, uint32_t id, int is_primary) {
    struct wl_resource *res;
    if (is_primary) {
        res = wl_resource_create(client, &zwp_primary_selection_device_v1_interface, 1, id);
        if (res) wl_resource_set_implementation(res, &ps_device_impl, NULL, device_on_destroy);
    } else {
        uint32_t v = ver < 3 ? ver : 3;
        res = wl_resource_create(client, &wl_data_device_interface, v, id);
        if (res) wl_resource_set_implementation(res, &data_device_impl, NULL, device_on_destroy);
    }
    if (!res) return NULL;
    struct ts_device_entry *de = calloc(1, sizeof(*de));
    if (!de) { wl_resource_destroy(res); return NULL; }
    de->res = res;
    de->server = s;
    de->is_primary = is_primary;
    wl_list_init(&de->link);
    wl_list_insert(&s->data_devices, &de->link);
    wl_resource_set_user_data(res, de);

    send_selection_to_device(de);
    ts_server_flush_clients(s);
    return de;
}

/* ---------------- Sources ---------------- */

static void source_offer(struct wl_client *c, struct wl_resource *r, const char *mime) {
    (void)c;
    struct ts_data_source *ds = wl_resource_get_user_data(r);
    if (ds && ds->alive) mime_list_add(&ds->mimes, mime);
}

static void source_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void source_set_actions(struct wl_client *c, struct wl_resource *r, uint32_t a) {
    (void)c;
    struct ts_data_source *ds = wl_resource_get_user_data(r);
    if (!ds) return;
    const uint32_t valid_mask = WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY |
                                WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE |
                                WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK;
    if ((a & ~valid_mask) != 0) {
        wl_resource_post_error(r, WL_DATA_SOURCE_ERROR_INVALID_ACTION_MASK, "invalid action mask");
        return;
    }
    ds->supported_actions = a;
}

static const struct wl_data_source_interface data_source_impl = {
    .offer = source_offer,
    .destroy = source_destroy,
    .set_actions = source_set_actions,
};

static const struct zwp_primary_selection_source_v1_interface ps_source_impl = {
    .offer = source_offer,
    .destroy = source_destroy,
};

static void source_on_destroy(struct wl_resource *r) {
    struct ts_data_source *ds = wl_resource_get_user_data(r);
    if (!ds) return;
    ds->alive = 0;
    ts_server *s = ds->server;
    if (s && s->dnd_source == ds) {
        s->dnd_source = NULL;
        dnd_cancel_internal(s, 0);
    }
    if (s) {
        if (s->selection_source == ds) {
            s->selection_source = NULL;
            s->selection_client = NULL;
        }
        if (s->primary_source == ds) {
            s->primary_source = NULL;
            s->primary_client = NULL;
        }
    }
    wl_list_remove(&ds->link);
    mime_list_free(&ds->mimes);
    free(ds);
}

/* Client disconnect cleanup: sources have wl_resource destroy listeners that fire on client teardown. */
void ts_data_device_on_client_destroyed(ts_server *s, struct wl_client *client) {
    (void)s; (void)client;
}

void ts_data_device_on_keyboard_focus(ts_server *s, ts_surface_ctx *focused_sc) {
    if (!s || !focused_sc || !focused_sc->wl_res) return;
    struct wl_client *fc = wl_resource_get_client(focused_sc->wl_res);
    struct ts_device_entry *it;
    wl_list_for_each(it, &s->data_devices, link) {
        if (wl_resource_get_client(it->res) == fc) {
            send_selection_to_device(it);
        }
    }
    ts_server_flush_clients(s);
}

static struct ts_data_source *create_source(ts_server *s, struct wl_client *client, int is_primary, uint32_t id, uint32_t ver) {
    struct ts_data_source *ds = calloc(1, sizeof(*ds));
    if (!ds) return NULL;
    wl_list_init(&ds->mimes);
    wl_list_init(&ds->link);
    ds->server = s;
    ds->is_primary = is_primary;
    ds->alive = 1;

    if (is_primary) {
        ds->res = wl_resource_create(client, &zwp_primary_selection_source_v1_interface, 1, id);
        if (ds->res) wl_resource_set_implementation(ds->res, &ps_source_impl, ds, source_on_destroy);
    } else {
        uint32_t v = ver < 3 ? ver : 3;
        ds->res = wl_resource_create(client, &wl_data_source_interface, v, id);
        if (ds->res) wl_resource_set_implementation(ds->res, &data_source_impl, ds, source_on_destroy);
    }
    if (!ds->res) {
        free(ds);
        return NULL;
    }
    wl_list_insert(&s->data_sources, &ds->link);
    return ds;
}

/* ---------------- Globals ---------------- */

static void ddm_create_data_source(struct wl_client *client, struct wl_resource *r, uint32_t id) {
    ts_server *s = wl_resource_get_user_data(r);
    create_source(s, client, 0, id, wl_resource_get_version(r));
}

static void ddm_get_data_device(struct wl_client *client, struct wl_resource *r, uint32_t id, struct wl_resource *seat) {
    (void)seat;
    ts_server *s = wl_resource_get_user_data(r);

    make_device(s, client, wl_resource_get_version(r), id, 0);
}

static const struct wl_data_device_manager_interface ddm_impl = {
    .create_data_source = ddm_create_data_source,
    .get_data_device = ddm_get_data_device,
};

static void ddm_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    ts_server *s = data;
    uint32_t v = version < 3 ? version : 3;
    struct wl_resource *r = wl_resource_create(client, &wl_data_device_manager_interface, v, id);
    if (r) wl_resource_set_implementation(r, &ddm_impl, s, NULL);
}

static void psm_create_source(struct wl_client *client, struct wl_resource *r, uint32_t id) {
    ts_server *s = wl_resource_get_user_data(r);
    create_source(s, client, 1, id, 1);
}

static void psm_get_device(struct wl_client *client, struct wl_resource *r, uint32_t id, struct wl_resource *seat) {
    (void)seat;
    ts_server *s = wl_resource_get_user_data(r);

    make_device(s, client, 1, id, 1);
}

static void psm_destroy(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static const struct zwp_primary_selection_device_manager_v1_interface psm_impl = {
    .create_source = psm_create_source,
    .get_device = psm_get_device,
    .destroy = psm_destroy,
};

static void psm_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    (void)version;
    ts_server *s = data;
    struct wl_resource *r = wl_resource_create(client, &zwp_primary_selection_device_manager_v1_interface, 1, id);
    if (r) wl_resource_set_implementation(r, &psm_impl, s, NULL);
}

/* ---------------- Pointer hooks for DND (called from server_shim.c) ---------------- */

void ts_dnd_set_change_cb(ts_server *s, void (*cb)(void *user, int active, uint64_t icon_surf_id), void *user) {
    if (!s) return;
    s->on_dnd_change = cb;
    s->dnd_change_user = user;
}

int ts_dnd_is_active(ts_server *s) { return (s && s->dnd_active) ? 1 : 0; }

uint64_t ts_dnd_get_icon(ts_server *s, int32_t *out_x, int32_t *out_y) {
    if (!s || !s->dnd_active || !s->dnd_icon_id) return 0;
    ts_surface_ctx *isc = ts_server_find_surface(s, s->dnd_icon_id);
    if (!isc) return 0;
    if (out_x) *out_x = s->ptr_last_screen_x + isc->icon_dx;
    if (out_y) *out_y = s->ptr_last_screen_y + isc->icon_dy;
    return s->dnd_icon_id;
}

int ts_dnd_completed_count(ts_server *s) { return s ? s->dnd_completed_total : 0; }
int ts_dnd_drop_count(ts_server *s) { return s ? s->dnd_drop_total : 0; }
int ts_dnd_cancel_count(ts_server *s) { return s ? s->dnd_cancelled_total : 0; }

void ts_data_device_cancel_dnd(ts_server *s) {
    if (s && s->dnd_active) dnd_cancel_internal(s, 1);
}

void ts_dnd_cancel_for_lock(ts_server *s) {
    if (s && s->dnd_active) dnd_cancel_internal(s, 1);
}

void ts_dnd_on_surface_destroyed(ts_surface_ctx *sc) {
    if (!sc || !sc->server) return;
    ts_server *s = sc->server;
    if (!s->dnd_active) return;
    if (sc->id == s->dnd_origin_id) {
        dnd_cancel_internal(s, 1);
        return;
    }
    if (sc->id == s->dnd_icon_id) {
        s->dnd_icon_id = 0;
        dnd_emit_change(s, 1, 0);
    }
    if (sc->id == s->dnd_over_id) {
        struct ts_device_entry *dev = (struct ts_device_entry *)s->dnd_target_dev;
        struct wl_resource *offer = s->dnd_offer;
        int do_leave = (!s->dnd_dropped && dev && dev->res && s->dnd_enter_sent);
        s->dnd_offer = NULL;
        s->dnd_over_id = 0;
        s->dnd_enter_sent = 0;
        s->dnd_target_dev = NULL;
        if (do_leave) wl_data_device_send_leave(dev->res);
        if (offer) wl_resource_destroy(offer);
        ts_server_flush_clients(s);
    }
}

void ts_data_device_on_pointer_motion(ts_server *s, uint64_t surface_id, int32_t sx, int32_t sy, uint32_t time_ms) {
    if (!s || !s->dnd_active || s->dnd_dropped || s->session_lock_latched) return;
    ts_surface_ctx *tsc = surface_id ? ts_server_find_surface(s, surface_id) : NULL;
    if (!tsc || !tsc->wl_res || tsc->role == TS_ROLE_DND_ICON || tsc->role == TS_ROLE_CURSOR) {
        tsc = NULL;
        surface_id = 0;
    }
    struct wl_client *tc = tsc ? wl_resource_get_client(tsc->wl_res) : NULL;
    int eligible = 0;
    if (surface_id != 0) {
        if (s->dnd_source == NULL) eligible = (tc == s->dnd_client);
        else eligible = (tc != s->dnd_client);
    }

    if (surface_id != s->dnd_over_id) {
        /* Leave previous target */
        struct ts_device_entry *odev = (struct ts_device_entry *)s->dnd_target_dev;
        struct wl_resource *ooffer = s->dnd_offer;
        int oleave = (!s->dnd_enter_sent ? 0 : 1) && odev && odev->res;
        s->dnd_offer = NULL;
        s->dnd_target_dev = NULL;
        s->dnd_over_id = 0;
        s->dnd_enter_sent = 0;
        s->dnd_offer_actions = 0;
        s->dnd_action = 0;
        if (oleave) wl_data_device_send_leave(odev->res);
        if (ooffer) wl_resource_destroy(ooffer);

        /* Enter new target */
        if (tsc && eligible) {
            struct ts_device_entry *tde = NULL;
            wl_list_for_each(tde, &s->data_devices, link) {
                if (!tde->is_primary && wl_resource_get_client(tde->res) == tc) break;
            }
            if (tde && tde->res && (tde->is_primary || tde->res) && wl_list_length(&tde->link) >= 0) {
                /* Verify we did not loop off the end: wl_list_for_each leaves tde pointing at list head container; recheck */
            }
            int found = 0;
            wl_list_for_each(tde, &s->data_devices, link) {
                if (!tde->is_primary && wl_resource_get_client(tde->res) == tc) { found = 1; break; }
            }
            if (found) {
                struct wl_resource *offer = offer_create(tc, s->dnd_source ? s->dnd_source : NULL, 0, wl_resource_get_version(tde->res));
                /* offer_create requires src for mime list; handle NULL source gracefully */
                if (s->dnd_source == NULL) {
                    /* Recreate an empty offer context for NULL-source drags (only initiating client). */
                    if (offer) wl_resource_destroy(offer);
                    offer = NULL;
                }
                if (offer || s->dnd_source == NULL) {
                    struct offer_ctx *oc = offer ? (struct offer_ctx *)wl_resource_get_user_data(offer) : NULL;
                    if (oc) oc->dnd_offer = 1;
                    s->dnd_offer = offer;
                    s->dnd_target_dev = tde;
                    s->dnd_over_id = surface_id;
                    uint32_t serial = wl_display_next_serial(s->display);
                    if (offer) {
                        wl_data_device_send_data_offer(tde->res, offer);
                        struct ts_mime_item *m;
                        if (s->dnd_source) {
                            wl_list_for_each(m, &s->dnd_source->mimes, link) {
                                wl_data_offer_send_offer(offer, m->str);
                            }
                        }
                        if (wl_resource_get_version(offer) >= 3) {
                            wl_data_offer_send_source_actions(offer, s->dnd_source_actions);
                        }
                    }
                    wl_data_device_send_enter(tde->res, serial, tsc->wl_res, wl_fixed_from_int(sx), wl_fixed_from_int(sy), offer);
                    s->dnd_enter_sent = 1;
                    fprintf(stderr, "[dnd] enter target sid=%llu\n", (unsigned long long)surface_id);
                }
            }
        }
    } else if (s->dnd_offer && s->dnd_target_dev && s->dnd_enter_sent) {
        struct ts_device_entry *tde = (struct ts_device_entry *)s->dnd_target_dev;
        if (tde && tde->res) {
            wl_data_device_send_motion(tde->res, time_ms, wl_fixed_from_int(sx), wl_fixed_from_int(sy));
        }
    }
    ts_server_flush_clients(s);
}

int ts_data_device_on_pointer_button(ts_server *s, uint32_t button, uint32_t state, uint32_t time_ms) {
    if (!s || !s->dnd_active) return 0;
    /* Left button release performs the drop; right click cancels. */
    if (button == 0x110 && state == 0) {
        dnd_perform_drop(s);
        return 1;
    }
    if (state == 1) {
        dnd_cancel_internal(s, 1);
        return 1;
    }
    (void)time_ms;
    return 1; /* consume other button events during drag */
}

void ts_server_set_data_hooks(ts_server *s, const ts_data_hooks *hooks, void *user) {
    if (!s || !hooks) return;
    s->data_hooks = *hooks;
    s->data_user = user;
}

int ts_data_device_init(ts_server *s) {
    s->g_data_device_mgr = wl_global_create(s->display, &wl_data_device_manager_interface, 3, s, ddm_bind);
    s->g_primary_selection_mgr = wl_global_create(s->display, &zwp_primary_selection_device_manager_v1_interface, 1, s, psm_bind);
    return (s->g_data_device_mgr && s->g_primary_selection_mgr) ? 0 : -1;
}
