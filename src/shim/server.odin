package shim

import "core:c"

Surface_Created_Proc :: #type proc "c" (user: rawptr, surface_id: u64)
Surface_Committed_Proc :: #type proc "c" (user: rawptr, surface_id: u64, width: i32, height: i32, has_buffer: i32)
Surface_Destroyed_Proc :: #type proc "c" (user: rawptr, surface_id: u64)

Surface_Hooks :: struct {
    on_surface_created:   Surface_Created_Proc,
    on_surface_committed: Surface_Committed_Proc,
    on_surface_destroyed: Surface_Destroyed_Proc,
}

XDG_Toplevel_Created_Proc :: #type proc "c" (user: rawptr, surface_id: u64)
XDG_Toplevel_Destroyed_Proc :: #type proc "c" (user: rawptr, surface_id: u64)
XDG_Toplevel_Configured_Proc :: #type proc "c" (user: rawptr, surface_id: u64, serial: u32, w: i32, h: i32)
XDG_Toplevel_Ack_Proc :: #type proc "c" (user: rawptr, surface_id: u64, serial: u32)
XDG_Toplevel_Close_Proc :: #type proc "c" (user: rawptr, surface_id: u64)
XDG_Toplevel_Text_Proc :: #type proc "c" (user: rawptr, surface_id: u64, text: cstring)
XDG_Toplevel_Resize_Edge_Proc :: #type proc "c" (user: rawptr, surface_id: u64, edges: u32)
XDG_Popup_Created_Proc :: #type proc "c" (user: rawptr, surface_id: u64, parent_id: u64, x: i32, y: i32, w: i32, h: i32)
XDG_Popup_Destroyed_Proc :: #type proc "c" (user: rawptr, surface_id: u64)
XDG_Popup_Repositioned_Proc :: #type proc "c" (user: rawptr, surface_id: u64, x: i32, y: i32, w: i32, h: i32)

XDG_Hooks :: struct {
    on_toplevel_created:      XDG_Toplevel_Created_Proc,
    on_toplevel_destroyed:    XDG_Toplevel_Destroyed_Proc,
    on_toplevel_configured:   XDG_Toplevel_Configured_Proc,
    on_toplevel_ack:          XDG_Toplevel_Ack_Proc,
    on_toplevel_close:        XDG_Toplevel_Close_Proc,
    on_toplevel_title:        XDG_Toplevel_Text_Proc,
    on_toplevel_app_id:       XDG_Toplevel_Text_Proc,
    on_toplevel_resize_edge:  XDG_Toplevel_Resize_Edge_Proc,
    on_popup_created:         XDG_Popup_Created_Proc,
    on_popup_destroyed:       XDG_Popup_Destroyed_Proc,
    on_popup_repositioned:    XDG_Popup_Repositioned_Proc,
}

Nested_On_Resize_Proc :: #type proc "c" (user: rawptr, w: i32, h: i32)
Nested_On_Close_Proc :: #type proc "c" (user: rawptr)
Nested_On_Key_Proc :: #type proc "c" (user: rawptr, key: u32, state: u32, time_ms: u32, keysym: u32, utf8_text: cstring)
Nested_On_Mods_Proc :: #type proc "c" (user: rawptr, depressed: u32, latched: u32, locked: u32, group: u32, alt_down: u32, ctrl_down: u32, shift_down: u32)
Nested_On_Ptr_Motion_Proc :: #type proc "c" (user: rawptr, x: i32, y: i32, time_ms: u32)
Nested_On_Ptr_Button_Proc :: #type proc "c" (user: rawptr, button: u32, state: u32, time_ms: u32)
Nested_On_Ptr_Axis_Proc :: #type proc "c" (user: rawptr, axis: u32, value120: i32, time_ms: u32)
Nested_On_Frame_Done_Proc :: #type proc "c" (user: rawptr)

Nested_Hooks :: struct {
    on_resize:          Nested_On_Resize_Proc,
    on_close:           Nested_On_Close_Proc,
    on_key:             Nested_On_Key_Proc,
    on_modifiers:       Nested_On_Mods_Proc,
    on_pointer_motion:  Nested_On_Ptr_Motion_Proc,
    on_pointer_button:  Nested_On_Ptr_Button_Proc,
    on_pointer_axis:    Nested_On_Ptr_Axis_Proc,
    on_frame_done:      Nested_On_Frame_Done_Proc,
}

Layer_Created_Proc :: #type proc "c" (user: rawptr, surface_id: u64, layer: u32, ns: cstring)
Layer_Destroyed_Proc :: #type proc "c" (user: rawptr, surface_id: u64)
Layer_State_Proc :: #type proc "c" (user: rawptr, surface_id: u64, w: u32, h: u32, anchor: u32, excl_zone: i32, excl_edge: u32, ml: i32, mr: i32, mt: i32, mb: i32, kbd_interactive: u32, layer: u32)
Layer_Need_Configure_Proc :: #type proc "c" (user: rawptr, surface_id: u64)

Layer_Hooks :: struct {
    on_layer_created:         Layer_Created_Proc,
    on_layer_destroyed:       Layer_Destroyed_Proc,
    on_layer_state:           Layer_State_Proc,
    on_layer_need_configure:  Layer_Need_Configure_Proc,
}

Sub_Created_Proc :: #type proc "c" (user: rawptr, surface_id: u64, parent_id: u64, x: i32, y: i32)
Sub_Position_Proc :: #type proc "c" (user: rawptr, surface_id: u64, x: i32, y: i32)
Sub_Destroyed_Proc :: #type proc "c" (user: rawptr, surface_id: u64)
Sub_Hooks :: struct {
    on_subsurface_created:  Sub_Created_Proc,
    on_subsurface_position: Sub_Position_Proc,
    on_subsurface_destroyed: Sub_Destroyed_Proc,
}

Ime_Popup_Created_Proc :: #type proc "c" (user: rawptr, surface_id: u64)
Ime_Cursor_Rect_Proc :: #type proc "c" (user: rawptr, surface_id: u64, x: i32, y: i32, w: i32, h: i32)
Ime_Hooks :: struct {
    on_ime_popup_created: Ime_Popup_Created_Proc,
    on_ime_cursor_rect:   Ime_Cursor_Rect_Proc,
}

Tty_Hooks :: struct {
    on_resize:          Nested_On_Resize_Proc,
    on_close:           Nested_On_Close_Proc,
    on_key:             Nested_On_Key_Proc,
    on_modifiers:       Nested_On_Mods_Proc,
    on_pointer_motion:  Nested_On_Ptr_Motion_Proc,
    on_pointer_button:  Nested_On_Ptr_Button_Proc,
    on_pointer_axis:    Nested_On_Ptr_Axis_Proc,
}

WL_EVENT_READABLE :: 0x01
WL_EVENT_WRITABLE :: 0x02

foreign import shim_lib "system:libshim.a"

foreign shim_lib {
    ts_server_create :: proc(socket_name: cstring, out_socket: [^]u8, out_cap: c.size_t) -> rawptr ---
    ts_server_set_hooks :: proc(s: rawptr, hooks: ^Surface_Hooks, user: rawptr) ---
    ts_server_set_xdg_hooks :: proc(s: rawptr, hooks: ^XDG_Hooks, user: rawptr) ---
    ts_server_next_serial :: proc(s: rawptr) -> u32 ---
    ts_server_get_event_loop_fd :: proc(s: rawptr) -> c.int ---
    ts_server_run_loop :: proc(s: rawptr) ---
    ts_server_stop :: proc(s: rawptr) ---
    ts_server_flush_clients :: proc(s: rawptr) ---
    ts_server_destroy :: proc(s: rawptr) ---
    ts_server_add_external_fd :: proc(s: rawptr, fd: c.int, mask: u32, cb: proc "c" (fd: c.int, mask: u32, data: rawptr) -> c.int, data: rawptr) ---
    ts_server_add_timer :: proc(s: rawptr, interval_ms: u32, cb: proc "c" (data: rawptr) -> c.int, data: rawptr) ---

    ts_surface_copy_shm_pixels :: proc(s: rawptr, surface_id: u64, out_pixels: [^]u32, out_cap: c.size_t, out_w: ^i32, out_h: ^i32, out_format: ^u32) -> c.int ---
    ts_surface_finish_frame :: proc(s: rawptr, surface_id: u64) ---

    ts_keyboard_set_focus :: proc(s: rawptr, surface_id: u64) ---
    ts_keyboard_clear_focus :: proc(s: rawptr) ---
    ts_keyboard_send_key :: proc(s: rawptr, key: u32, state: u32, time_ms: u32) ---
    ts_keyboard_send_modifiers :: proc(s: rawptr, depressed: u32, latched: u32, locked: u32, group: u32) ---
    ts_pointer_send_motion :: proc(s: rawptr, surface_id: u64, screen_x: i32, screen_y: i32, surf_x: i32, surf_y: i32, time_ms: u32) ---
    ts_pointer_send_button :: proc(s: rawptr, button: u32, state: u32, time_ms: u32) ---
    ts_pointer_send_axis :: proc(s: rawptr, axis: u32, value_fixed: i32, time_ms: u32) ---
    ts_pointer_send_frame :: proc(s: rawptr) ---

    ts_xdg_send_toplevel_configure :: proc(s: rawptr, surface_id: u64, w: i32, h: i32, activated: bool) -> c.int ---
    ts_xdg_send_toplevel_close :: proc(s: rawptr, surface_id: u64) ---
    ts_xdg_dismiss_popups :: proc(s: rawptr) ---
    ts_xdg_send_popup_configure :: proc(s: rawptr, surface_id: u64, x: i32, y: i32, w: i32, h: i32) -> c.int ---
    ts_xdg_tick_pings :: proc(s: rawptr, now_ms: u64) ---

    ts_server_set_layer_hooks :: proc(s: rawptr, hooks: ^Layer_Hooks, user: rawptr) ---
    ts_layer_send_configure :: proc(s: rawptr, surface_id: u64, w: u32, h: u32) -> c.int ---
    ts_layer_set_layer :: proc(s: rawptr, surface_id: u64, layer: u32) ---
    ts_server_set_sighup_callback :: proc(s: rawptr, cb: proc "c" (data: rawptr), data: rawptr) ---

    ts_server_set_sub_hooks :: proc(s: rawptr, hooks: ^Sub_Hooks, user: rawptr) ---
    ts_subsurface_collect_order :: proc(s: rawptr, out_ids: [^]u64, max_count: c.int) -> c.int ---
    ts_server_set_ime_hooks :: proc(s: rawptr, hooks: ^Ime_Hooks, user: rawptr) ---
    ts_ime_is_active :: proc(s: rawptr) -> c.int ---
    ts_ime_is_popup_visible :: proc(s: rawptr) -> c.int ---
    ts_ime_surface_is_popup :: proc(s: rawptr, surface_id: u64) -> c.int ---
    ts_ime_visible_popup_surface :: proc(s: rawptr) -> u64 ---
    ts_ime_has_keyboard_grab :: proc(s: rawptr) -> c.int ---

    ts_server_set_output_size :: proc(s: rawptr, w: i32, h: i32) ---
    ts_server_complete_frame_callbacks :: proc(s: rawptr) ---
    ts_tty_open :: proc(preferred_w: c.int, preferred_h: c.int, out_w: ^i32, out_h: ^i32) -> c.int ---
    ts_tty_init_egl :: proc() -> c.int ---
    ts_tty_make_current :: proc() ---
    ts_tty_swap_buffers :: proc() -> c.int ---
    ts_tty_attach_hooks :: proc(hooks: ^Tty_Hooks, user: rawptr, server_ptr: rawptr) ---
    ts_tty_start_loop_integrations :: proc(server_ptr: rawptr, redraw_cb: proc "c" (user: rawptr) -> c.int, user: rawptr) -> c.int ---
    ts_tty_request_redraw :: proc() ---
    ts_tty_is_closed :: proc() -> bool ---
    ts_tty_mod_active :: proc(which: c.int) -> c.int ---
    ts_tty_destroy :: proc() ---
    ts_tty_dry_run :: proc(preferred_w: c.int, preferred_h: c.int) -> c.int ---

    ts_nested_create :: proc(w: c.int, h: c.int, title: cstring) -> rawptr ---
    ts_nested_init_egl :: proc(n: rawptr) -> c.int ---
    ts_nested_make_current :: proc(n: rawptr) ---
    ts_nested_swap_buffers :: proc(n: rawptr) ---
    ts_nested_attach_hooks :: proc(n: rawptr, hooks: ^Nested_Hooks, user: rawptr, server_ptr: rawptr) ---
    ts_nested_get_fd :: proc(n: rawptr) -> c.int ---
    ts_nested_on_event_loop_fd :: proc(fd: c.int, mask: u32, data: rawptr) -> c.int ---
    ts_nested_flush_requests :: proc(n: rawptr) ---
    ts_nested_request_redraw :: proc(n: rawptr) ---
    ts_nested_is_closed :: proc(n: rawptr) -> bool ---
    ts_nested_start_loop_integrations :: proc(n: rawptr, server_ptr: rawptr, redraw_cb: proc "c" (user: rawptr) -> c.int, user: rawptr) -> c.int ---
    ts_spawn_client :: proc(server_socket_name: cstring, command: cstring, argv: [^]cstring) -> c.int ---
    ts_spawn_command :: proc(server_socket_name: cstring, command: cstring) -> c.int ---
    ts_nested_mod_active :: proc(n: rawptr, which: c.int) -> c.int ---
    ts_nested_destroy :: proc(n: rawptr) ---

    ts_dmabuf_import_to_texture :: proc(s: rawptr, surface_id: u64, out_w, out_h: ^i32, out_format: ^u32, out_vflip: ^i32) -> u32 ---
    ts_surface_copy_dmabuf_pixels :: proc(s: rawptr, surface_id: u64, out_pixels: [^]u32, out_cap: c.size_t, out_w, out_h: ^i32, out_format: ^u32, out_vflip: ^i32) -> c.int ---
    ts_surface_is_dmabuf_current :: proc(s: rawptr, surface_id: u64) -> c.int ---
    ts_dmabuf_gpu_import_count :: proc(s: rawptr) -> c.int ---
    ts_dmabuf_mmap_import_count :: proc(s: rawptr) -> c.int ---
    ts_dmabuf_created_count :: proc(s: rawptr) -> c.int ---

    ts_cursor_set_change_cb :: proc(s: rawptr, cb: proc "c" (user: rawptr, cursor_surface_id: u64, hx: i32, hy: i32), user: rawptr) ---
    ts_cursor_get_state :: proc(s: rawptr, out_hx, out_hy: ^i32) -> u64 ---
    ts_cursor_set_count :: proc(s: rawptr) -> c.int ---
    ts_surface_role :: proc(s: rawptr, surface_id: u64) -> c.int ---
    ts_server_set_activate_cb :: proc(s: rawptr, cb: proc "c" (user: rawptr, surface_id: u64), user: rawptr) ---
    ts_activation_issued_count :: proc(s: rawptr) -> c.int ---
    ts_activation_accepted_count :: proc(s: rawptr) -> c.int ---
    ts_activation_ignored_count :: proc(s: rawptr) -> c.int ---
    ts_positioner_compute :: proc(size_wh: [^]i32, anchor_xywh: [^]i32, anchor: u32, gravity: u32, adj: u32, offset_x: i32, offset_y: i32, parent_w: i32, parent_h: i32, out_x: ^i32, out_y: ^i32, out_w: ^i32, out_h: ^i32) -> c.int ---
    ts_session_lock_set_change_cb :: proc(s: rawptr, cb: proc "c" (user: rawptr, locked: c.int), user: rawptr) ---
    ts_session_lock_is_locked :: proc(s: rawptr) -> c.int ---
    ts_session_lock_completed_count :: proc(s: rawptr) -> c.int ---
    ts_dnd_set_change_cb :: proc(s: rawptr, cb: proc "c" (user: rawptr, active: c.int, icon_surf_id: u64), user: rawptr) ---
    ts_dnd_is_active :: proc(s: rawptr) -> c.int ---
    ts_dnd_get_icon :: proc(s: rawptr, out_x, out_y: ^i32) -> u64 ---
    ts_dnd_completed_count :: proc(s: rawptr) -> c.int ---
    ts_dnd_drop_count :: proc(s: rawptr) -> c.int ---
    ts_dnd_cancel_count :: proc(s: rawptr) -> c.int ---
    ts_data_device_cancel_dnd :: proc(s: rawptr) ---
    ts_keyboard_send_key_direct :: proc(s: rawptr, key: u32, state: u32, time_ms: u32) ---

    // M9: presentation-time, HiDPI scale and xdg-shell window state hints
    ts_server_set_output_scale :: proc(s: rawptr, output_scale_int: i32, preferred_frac_120: u32) ---
    ts_xdg_set_minimized_cb :: proc(s: rawptr, cb: proc "c" (user: rawptr, sid: u64), user: rawptr) ---
    ts_xdg_clear_minimized_flag :: proc(s: rawptr, surface_id: u64) ---
    ts_xdg_set_toplevel_bounds_state :: proc(s: rawptr, surface_id: u64, maximized: i32, fullscreen: i32) ---
    ts_server_set_refresh_mhz :: proc(s: rawptr, refresh_mhz: u32) ---
    ts_server_set_refresh_ns_estimate :: proc(s: rawptr, refresh_ns: u64) ---
    ts_server_get_refresh_ns :: proc(s: rawptr) -> u64 ---
    ts_server_notify_vblank_ns :: proc(s: rawptr, vblank_ns: u64) ---
    ts_surface_get_crop_uv :: proc(s: rawptr, surface_id: u64, out_u0, out_v0, out_u1, out_v1: ^f32) ---
    ts_presentation_feedback_count :: proc(s: rawptr) -> c.int ---
    ts_presentation_presented_count :: proc(s: rawptr) -> c.int ---
    ts_presentation_discarded_count :: proc(s: rawptr) -> c.int ---
    ts_xdg_set_state_cb :: proc(s: rawptr, cb: proc "c" (user: rawptr, sid: u64, maximized: c.int, fullscreen: c.int, min_w: i32, min_h: i32, max_w: i32, max_h: i32), user: rawptr) ---
}

