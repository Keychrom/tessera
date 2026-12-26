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

Output_Scale_Plan :: struct {
    wl_scale:           i32,  // wl_output.scale (ceil of fractional scale; legacy clients render at integer scale)
    preferred_frac_120: u32,  // wp_fractional_scale_v1 preferred_scale (scale * 120)
}

// output_scale_plan maps a configured display scale (1.0..4.0) to wl_output and fractional_scale hints.
output_scale_plan :: proc(scale: f32) -> Output_Scale_Plan {
    s := scale
    if !(s >= 1.0) do s = 1.0
    if s > 4.0 do s = 4.0
    s_milli := int(s * 1000.0 + 0.5)
    wl_s := i32((s_milli + 999) / 1000)
    if wl_s < 1 do wl_s = 1
    if wl_s > 4 do wl_s = 4
    f120 := u32((s_milli * 120 + 500) / 1000)
    if f120 < 120 do f120 = 120
    if f120 > 480 do f120 = 480
    return Output_Scale_Plan{wl_scale = wl_s, preferred_frac_120 = f120}
}

refresh_ns_from_mhz :: proc(mhz: u32) -> u64 {
    if mhz == 0 do return 16666667
    return (u64(1000000000000) + u64(mhz) / 2) / u64(mhz)
}

// next_refresh_estimate_ns smooths measured frame-to-frame intervals (in ms) for
// wp_presentation_feedback.presented refresh_ns; rejects outlier stalls (10..200 Hz range).
next_refresh_estimate_ns :: proc(prev_ns: u64, dt_ms: f32) -> u64 {
    base := prev_ns > 0 ? prev_ns : u64(16666667)
    if dt_ms < 5.0 || dt_ms > 100.0 do return base
    sample := u64(dt_ms * 1000000.0 + 0.5)
    return (base * 3 + sample) / 4
}
