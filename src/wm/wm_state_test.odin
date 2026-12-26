package wm

import "core:testing"

@(test)
test_focus_cycle_pure :: proc(t: ^testing.T) {
    ids := [3]u64{10, 20, 30}
    testing.expect(t, next_focus_id(ids[:], 10, .Next) == 20, "next focus")
    testing.expect(t, next_focus_id(ids[:], 30, .Next) == 10, "next wraps")
    testing.expect(t, next_focus_id(ids[:], 10, .Prev) == 30, "prev wraps")
    testing.expect(t, next_focus_id(ids[:], 0, .Next) == 10, "fallback focus")
}

@(test)
test_mapped_filter_and_bindings :: proc(t: ^testing.T) {
    recs := [3]Window_Record{
        {surface_id = 1, state = .Configuring, has_buffer = false, mapped = false},
        {surface_id = 2, state = .Mapped, has_buffer = true, mapped = true},
        {surface_id = 3, state = .Mapped, has_buffer = false, mapped = true},
    }
    out: [4]u64
    n := mapped_surface_ids(recs[:], out[:])
    testing.expect(t, n == 1 && out[0] == 2, "only mapped surfaces with buffers are tiled")

    testing.expect(t, resolve_alt_binding(XKB_KEY_RETURN, .Normal) == .Spawn_Terminal)
    testing.expect(t, resolve_alt_binding(XKB_KEY_ESCAPE, .Move_Resize) == .Exit_Move_Mode)
    testing.expect(t, resolve_alt_binding(XKB_KEY_ESCAPE, .Normal) == .None)
}

@(test)
test_modal_mode_transitions_and_resize :: proc(t: ^testing.T) {
    // Normal mode ignores plain keys; Alt+R enters Move_Resize
    testing.expect(t, resolve_mode_binding(XKB_KEY_j, .Normal, false, false) == .None, "normal ignores plain j")
    testing.expect(t, resolve_mode_binding(XKB_KEY_r, .Normal, true, false) == .Enter_Move_Mode, "Alt+r enters")
    testing.expect(t, resolve_mode_binding(XKB_KEY_LEFT, .Normal, true, false) == .Focus_Left, "Alt+Left directional")
    testing.expect(t, resolve_mode_binding(XKB_KEY_b, .Normal, true, false) == .Toggle_BSP, "Alt+B toggles BSP")

    // Move_Resize mode: plain hjkl moves, Shift+hjkl resizes, r/Return/Esc exits
    testing.expect(t, resolve_mode_binding(XKB_KEY_h, .Move_Resize, false, false) == .Move_Focused_Left, "h moves")
    testing.expect(t, resolve_mode_binding(XKB_KEY_l, .Move_Resize, false, true) == .Resize_H_Grow, "Shift+l resizes H")
    testing.expect(t, resolve_mode_binding(XKB_KEY_k, .Move_Resize, false, true) == .Resize_V_Grow, "Shift+k resizes V")
    testing.expect(t, resolve_mode_binding(XKB_KEY_k, .Move_Resize, false, false) == .Move_Focused_Up, "k moves up")
    testing.expect(t, resolve_mode_binding(XKB_KEY_RETURN, .Move_Resize, false, false) == .Exit_Move_Mode, "Return exits")
    testing.expect(t, resolve_mode_binding(XKB_KEY_r, .Move_Resize, true, false) == .Exit_Move_Mode, "r exits")
}

@(test)
test_m10_window_state_shortcuts :: proc(t: ^testing.T) {
    testing.expect(t, resolve_mode_binding(XKB_KEY_f, .Normal, true, false) == .Toggle_Fullscreen)
    testing.expect(t, resolve_mode_binding(XKB_KEY_x, .Normal, true, false) == .Toggle_Maximize)
    testing.expect(t, resolve_mode_binding(XKB_KEY_x_upper, .Normal, true, true) == .Toggle_Maximize)
    testing.expect(t, resolve_mode_binding(XKB_KEY_z, .Normal, true, false) == .Minimize_Focused)
    testing.expect(t, resolve_mode_binding(XKB_KEY_u, .Normal, true, false) == .Restore_Minimized)
    testing.expect(t, resolve_mode_binding(XKB_KEY_f, .Normal, false, false) == .None)
    testing.expect(t, resolve_mode_binding(XKB_KEY_x, .Move_Resize, false, false) == .None)
}
