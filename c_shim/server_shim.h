#ifndef TESSERA_SERVER_SHIM_H
#define TESSERA_SERVER_SHIM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Thin C boundary for libwayland-server.
 * All wl_listener / wl_resource pointer arithmetic stays in C.
 * Odin only ever sees integer surface IDs.
 */
typedef struct ts_surface_hooks {
    void (*on_surface_created)(void *user, uint64_t surface_id);
    void (*on_surface_committed)(void *user, uint64_t surface_id, int32_t width, int32_t height);
    void (*on_surface_destroyed)(void *user, uint64_t surface_id);
} ts_surface_hooks;

typedef struct ts_server ts_server;

/* Returns 0 on success, non-zero on failure. out_socket must hold >= 64 bytes. */
ts_server *ts_server_create(const char *socket_name, char *out_socket, size_t out_cap);
void ts_server_set_hooks(ts_server *s, const ts_surface_hooks *hooks, void *user);
int ts_server_get_fd(ts_server *s);
void ts_server_run(ts_server *s);
void ts_server_stop(ts_server *s);
void ts_server_destroy(ts_server *s);

#ifdef __cplusplus
}
#endif

#endif /* TESSERA_SERVER_SHIM_H */
