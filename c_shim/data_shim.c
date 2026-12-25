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
};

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
    if (oc && oc->source && oc->source->alive && oc->source->res) {
        wl_data_source_send_target(oc->source->res, mime_type);
    }
}

static void offer_destroy_req(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static void offer_finish(struct wl_client *client, struct wl_resource *r) { (void)client; (void)r; }
static void offer_set_actions(struct wl_client *client, struct wl_resource *r, uint32_t actions, uint32_t preferred) {
    (void)client; (void)r; (void)actions; (void)preferred;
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
    if (oc->listening) {
        wl_list_remove(&oc->source_listener.link);
        oc->listening = 0;
    }
    mime_list_free(&oc->mimes);
    free(oc);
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

    /* Mime list is stored now; wl_data_offer.offer events must be emitted only AFTER
       wl_data_device.data_offer introduces the new object id to the client. */
    struct ts_mime_item *m;
    wl_list_for_each(m, &src->mimes, link) {
        mime_list_add(&oc->mimes, m->str);
    }

    oc->source = src;
    oc->source_listener.notify = offer_source_gone;
    wl_resource_add_destroy_listener(src->res, &oc->source_listener);
    oc->listening = 1;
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

static void data_device_start_drag(struct wl_client *c, struct wl_resource *r, struct wl_resource *src,
                                   struct wl_resource *orig, struct wl_resource *icon, uint32_t serial) {
    (void)c; (void)r; (void)src; (void)orig; (void)icon; (void)serial;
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
    (void)c; (void)r; (void)a;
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
