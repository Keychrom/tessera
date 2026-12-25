/* M7: xdg_activation_v1 (staging v1, interface name xdg_activation_v1) activation tokens. */
#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE 1
#include "shim_internal.h"
#include "xdg-activation-v1-server-protocol.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TS_ACT_MAX_TOKENS 128

typedef struct {
    ts_server *srv;
    int committed;
    int has_serial;
    int has_surface;
    int has_app_id;
} Ts_Act_Token_State;

struct ts_act_token {
    char key[65];
    struct ts_act_token *next;
};

static uint32_t act_rand_state = 0;

static void make_token_key(char out[65]) {
    unsigned char bytes[16];
    int got = 0;
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        ssize_t n = read(fd, bytes, sizeof(bytes));
        close(fd);
        if (n == (ssize_t)sizeof(bytes)) got = 1;
    }
    if (!got) {
        if (act_rand_state == 0) {
            struct timespec ts;
            clock_gettime(CLOCK_MONOTONIC, &ts);
            act_rand_state = (uint32_t)(ts.tv_sec ^ (ts.tv_nsec >> 3) ^ 0x9e3779b9u);
        }
        for (size_t i = 0; i < sizeof(bytes); i++) {
            act_rand_state = act_rand_state * 1664525u + 1013904223u;
            bytes[i] = (unsigned char)(act_rand_state >> 24);
        }
    }
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out[i * 2] = hex[(bytes[i] >> 4) & 0xf];
        out[i * 2 + 1] = hex[bytes[i] & 0xf];
    }
    out[32] = '\0';
}

static int token_list_contains(ts_server *s, const char *key) {
    for (struct ts_act_token *t = s->act_tokens; t; t = t->next) {
        if (strcmp(t->key, key) == 0) return 1;
    }
    return 0;
}

static struct ts_act_token *token_list_take(ts_server *s, const char *key) {
    struct ts_act_token **prev = &s->act_tokens;
    while (*prev) {
        struct ts_act_token *t = *prev;
        if (strcmp(t->key, key) == 0) {
            *prev = t->next;
            return t;
        }
        prev = &t->next;
    }
    return NULL;
}

static void token_dtor(struct wl_resource *r) {
    void *data = wl_resource_get_user_data(r);
    wl_resource_set_user_data(r, NULL);
    free(data);
}

static void tok_set_serial(struct wl_client *client, struct wl_resource *r, uint32_t serial, struct wl_resource *seat) {
    (void)client; (void)serial; (void)seat;
    Ts_Act_Token_State *st = (Ts_Act_Token_State *)wl_resource_get_user_data(r);
    if (!st) return;
    if (st->committed) {
        wl_resource_post_error(r, XDG_ACTIVATION_TOKEN_V1_ERROR_ALREADY_USED, "token already committed");
        return;
    }
    st->has_serial = 1;
}

static void tok_set_app_id(struct wl_client *client, struct wl_resource *r, const char *app_id) {
    (void)client; (void)app_id;
    Ts_Act_Token_State *st = (Ts_Act_Token_State *)wl_resource_get_user_data(r);
    if (!st) return;
    if (st->committed) {
        wl_resource_post_error(r, XDG_ACTIVATION_TOKEN_V1_ERROR_ALREADY_USED, "token already committed");
        return;
    }
    st->has_app_id = 1;
}

static void tok_set_surface(struct wl_client *client, struct wl_resource *r, struct wl_resource *surface) {
    (void)client; (void)surface;
    Ts_Act_Token_State *st = (Ts_Act_Token_State *)wl_resource_get_user_data(r);
    if (!st) return;
    if (st->committed) {
        wl_resource_post_error(r, XDG_ACTIVATION_TOKEN_V1_ERROR_ALREADY_USED, "token already committed");
        return;
    }
    st->has_surface = 1;
}

static void tok_commit(struct wl_client *client, struct wl_resource *r) {
    Ts_Act_Token_State *st = (Ts_Act_Token_State *)wl_resource_get_user_data(r);
    if (!st || !st->srv) return;
    ts_server *srv = st->srv;
    if (st->committed) {
        wl_resource_post_error(r, XDG_ACTIVATION_TOKEN_V1_ERROR_ALREADY_USED, "token commit called twice");
        return;
    }
    st->committed = 1;

    char key[65];
    make_token_key(key);
    for (int tries = 0; tries < 8 && token_list_contains(srv, key); tries++) {
        make_token_key(key);
    }

    struct ts_act_token *node = (struct ts_act_token *)calloc(1, sizeof(*node));
    if (!node) {
        wl_client_post_no_memory(client);
        return;
    }
    memcpy(node->key, key, 33);
    /* Bound the outstanding token table so a client cannot leak memory via tokens. */
    size_t count = 0;
    for (struct ts_act_token *it = srv->act_tokens; it; it = it->next) count++;
    if (count >= TS_ACT_MAX_TOKENS) {
        /* Drop oldest (tail) from the singly linked list. */
        struct ts_act_token **link = &srv->act_tokens;
        while ((*link)->next) link = &(*link)->next;
        free(*link);
        *link = NULL;
    }
    node->next = srv->act_tokens;
    srv->act_tokens = node;
    srv->activation_issued_total++;

    /* Token remains valid even if the client destroys the token object after done. */
    xdg_activation_token_v1_send_done(r, key);
}

static void tok_destroy_req(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static const struct xdg_activation_token_v1_interface token_impl = {
    .set_serial = tok_set_serial,
    .set_app_id = tok_set_app_id,
    .set_surface = tok_set_surface,
    .commit = tok_commit,
    .destroy = tok_destroy_req,
};

static void act_destroy_req(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static void act_get_activation_token(struct wl_client *client, struct wl_resource *r, uint32_t id) {
    int ver = wl_resource_get_version(r);
    struct wl_resource *tr = wl_resource_create(client, &xdg_activation_token_v1_interface, ver, id);
    if (!tr) {
        wl_client_post_no_memory(client);
        return;
    }
    Ts_Act_Token_State *st = (Ts_Act_Token_State *)calloc(1, sizeof(*st));
    if (!st) {
        wl_resource_destroy(tr);
        wl_client_post_no_memory(client);
        return;
    }
    st->srv = (ts_server *)wl_resource_get_user_data(r);
    wl_resource_set_implementation(tr, &token_impl, st, token_dtor);
}

static void act_activate(struct wl_client *client, struct wl_resource *r, const char *token, struct wl_resource *surface) {
    ts_server *srv = (ts_server *)wl_resource_get_user_data(r);
    if (!srv || !token) return;

    struct ts_act_token *taken = token_list_take(srv, token);
    if (!taken) {
        /* Unknown or already-consumed tokens are ignored per spec (never fatal). */
        srv->activation_ignored_total++;
        ts_server_flush_clients(srv);
        return;
    }
    free(taken);

    ts_surface_ctx *sc = surface ? ts_server_find_surface_by_wl(srv, surface) : NULL;
    if (!sc || !surface || wl_resource_get_client(sc->wl_res) != client) {
        srv->activation_ignored_total++;
        ts_server_flush_clients(srv);
        return;
    }

    srv->activation_accepted_total++;
    if (srv->on_surface_activate) {
        srv->on_surface_activate(srv->activation_user, sc->id);
    }
    ts_server_flush_clients(srv);
}

static const struct xdg_activation_v1_interface activation_impl = {
    .destroy = act_destroy_req,
    .get_activation_token = act_get_activation_token,
    .activate = act_activate,
};

static void activation_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    uint32_t ver = version > 1 ? 1 : version;
    struct wl_resource *r = wl_resource_create(client, &xdg_activation_v1_interface, ver, id);
    if (!r) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(r, &activation_impl, data, NULL);
}

void ts_server_set_activate_cb(ts_server *s, void (*cb)(void *user, uint64_t surface_id), void *user) {
    if (!s) return;
    s->on_surface_activate = cb;
    s->activation_user = user;
}

int ts_activation_issued_count(ts_server *s) { return s ? s->activation_issued_total : 0; }
int ts_activation_accepted_count(ts_server *s) { return s ? s->activation_accepted_total : 0; }
int ts_activation_ignored_count(ts_server *s) { return s ? s->activation_ignored_total : 0; }

int ts_activation_init(ts_server *s) {
    if (!s || !s->display) return -1;
    s->g_xdg_activation = wl_global_create(s->display, &xdg_activation_v1_interface,
                                           1, s, activation_bind);
    return s->g_xdg_activation ? 0 : -1;
}

void ts_activation_cleanup(ts_server *s) {
    if (!s) return;
    struct ts_act_token *it = s->act_tokens;
    while (it) {
        struct ts_act_token *next = it->next;
        free(it);
        it = next;
    }
    s->act_tokens = NULL;
}
