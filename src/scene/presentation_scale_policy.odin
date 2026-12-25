package scene

// M9: pure policy helpers for wp_presentation-time, HiDPI / fractional scaling,
// and xdg_toplevel min/max size double-buffering and maximize/fullscreen state.

// wp_presentation_feedback.presented: sec_hi/sec_lo form a 64-bit second count and
// nsec must be within [0, 1e9); refresh_ns is the nominal refresh period in ns.
presentation_time_valid :: proc(sec_hi, sec_lo, nsec, refresh_ns: u32) -> bool {
    if nsec >= 1000000000 do return false
    if refresh_ns == 0 do return false
    _ = sec_hi
    _ = sec_lo
    return true
}

fractional_logical_size :: proc(buf_px: i32, frac_120: u32) -> i32 {
    if buf_px <= 0 || frac_120 == 0 do return 0
    num := i64(buf_px) * 120 + i64(frac_120) / 2
    return i32(num / i64(frac_120))
}

Size_Hints :: struct {
    min_w, min_h, max_w, max_h: i32, // 0 means unconstrained
}

size_hints_valid :: proc(min_w, min_h, max_w, max_h: i32) -> bool {
    if min_w < 0 || min_h < 0 || max_w < 0 || max_h < 0 do return false
    if max_w != 0 && min_w > max_w do return false
    if max_h != 0 && min_h > max_h do return false
    return true
}

// stage_min / stage_max mirror xdg_toplevel.set_min_size / set_max_size against pending values.
size_hints_stage_min :: proc(p: Size_Hints, min_w, min_h: i32) -> (Size_Hints, bool) {
    next := p
    next.min_w = min_w
    next.min_h = min_h
    if !size_hints_valid(next.min_w, next.min_h, next.max_w, next.max_h) {
        return p, false
    }
    return next, true
}

size_hints_stage_max :: proc(p: Size_Hints, max_w, max_h: i32) -> (Size_Hints, bool) {
    next := p
    next.max_w = max_w
    next.max_h = max_h
    if !size_hints_valid(next.min_w, next.min_h, next.max_w, next.max_h) {
        return p, false
    }
    return next, true
}

size_hints_clamp :: proc(w, h: i32, hints: Size_Hints) -> (i32, i32) {
    cw := max(w, 1)
    ch := max(h, 1)
    if hints.min_w > 0 do cw = max(cw, hints.min_w)
    if hints.min_h > 0 do ch = max(ch, hints.min_h)
    if hints.max_w > 0 do cw = min(cw, hints.max_w)
    if hints.max_h > 0 do ch = min(ch, hints.max_h)
    return cw, ch
}

Hints_Double_Buffer :: struct {
    current: Size_Hints,
    pending: Size_Hints,
}

hints_db_commit :: proc(db: ^Hints_Double_Buffer) -> bool {
    changed := db.current != db.pending
    db.current = db.pending
    return changed
}

Toplevel_Bounds_Action :: enum {
    Set_Maximized,
    Unset_Maximized,
    Set_Fullscreen,
    Unset_Fullscreen,
}

toplevel_bounds_next :: proc(cur_max, cur_full: bool, action: Toplevel_Bounds_Action) -> (maximized, fullscreen: bool) {
    switch action {
    case .Set_Maximized:
        return true, false
    case .Unset_Maximized:
        return false, false
    case .Set_Fullscreen:
        return false, true
    case .Unset_Fullscreen:
        return false, false
    }
    return cur_max, cur_full
}

// Fullscreen covers the whole output and draws above panels; maximized uses the usable area.
toplevel_draw_tier :: proc(is_maximized, is_fullscreen, focused: bool) -> int {
    if is_fullscreen do return 4
    if is_maximized do return focused ? 3 : 1
    return focused ? 2 : 0
}
