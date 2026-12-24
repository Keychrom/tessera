package shim

import "core:c"

Surface_Created_Proc :: #type proc "c" (user: rawptr, surface_id: u64)
Surface_Committed_Proc :: #type proc "c" (user: rawptr, surface_id: u64, width: i32, height: i32)
Surface_Destroyed_Proc :: #type proc "c" (user: rawptr, surface_id: u64)

Surface_Hooks :: struct {
    on_surface_created:   Surface_Created_Proc,
    on_surface_committed: Surface_Committed_Proc,
    on_surface_destroyed: Surface_Destroyed_Proc,
}

// Linked from build/libshim.a (see build.sh and -extra-linker-flags "-Lbuild").
foreign import shim_lib "system:libshim.a"

foreign shim_lib {
    ts_server_create :: proc(socket_name: cstring, out_socket: [^]u8, out_cap: c.size_t) -> rawptr ---
    ts_server_set_hooks :: proc(s: rawptr, hooks: ^Surface_Hooks, user: rawptr) ---
    ts_server_get_fd :: proc(s: rawptr) -> c.int ---
    ts_server_run :: proc(s: rawptr) ---
    ts_server_stop :: proc(s: rawptr) ---
    ts_server_destroy :: proc(s: rawptr) ---
}
