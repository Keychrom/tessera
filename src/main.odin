package main

import "base:runtime"
import "core:c"
import "core:fmt"
import "core:os"
import "core:strings"
import "shim"

Surface_State :: struct {
    id:     u64,
    width:  i32,
    height: i32,
}

state: map[u64]Surface_State

on_surface_created :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    state[surface_id] = Surface_State{id = surface_id}
    fmt.printf("[tessera] surface created: id=%d\n", surface_id)
}

on_surface_committed :: proc "c" (user: rawptr, surface_id: u64, width: i32, height: i32) {
    context = runtime.default_context()
    if s, ok := state[surface_id]; ok {
        s.width = width
        s.height = height
        state[surface_id] = s
        fmt.printf("[tessera] surface committed: id=%d size=%dx%d\n", surface_id, width, height)
    }
}

on_surface_destroyed :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    delete_key(&state, surface_id)
    fmt.printf("[tessera] surface destroyed: id=%d\n", surface_id)
}

main :: proc() {
    socket_name: cstring = nil
    socket_buf: [256]u8
    args := os.args[1:]
    for i in 0..<len(args) {
        if args[i] == "--socket" && i + 1 < len(args) {
            socket_name = strings.clone_to_cstring(args[i+1], context.temp_allocator)
        }
    }

    server := shim.ts_server_create(socket_name, &socket_buf[0], c.size_t(len(socket_buf)))
    if server == nil {
        fmt.eprintln("error: failed to create Wayland server socket (check XDG_RUNTIME_DIR and WAYLAND_DISPLAY)")
        os.exit(1)
    }
    defer shim.ts_server_destroy(server)

    hooks := shim.Surface_Hooks{
        on_surface_created   = on_surface_created,
        on_surface_committed = on_surface_committed,
        on_surface_destroyed = on_surface_destroyed,
    }
    shim.ts_server_set_hooks(server, &hooks, nil)

    sock_str := strings.string_from_cstring(cstring(&socket_buf[0]))
    fmt.printf("tessera M0 server running.\nRun in another terminal:\n  WAYLAND_DISPLAY=%s weston-info\n", sock_str)
    shim.ts_server_run(server)
}
