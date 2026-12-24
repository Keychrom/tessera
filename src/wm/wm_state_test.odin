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
