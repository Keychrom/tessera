package scene

import "core:testing"

@(test)
test_presentation_time_valid :: proc(t: ^testing.T) {
    testing.expect(t, presentation_time_valid(0, 1000, 12345, 16666666))
    testing.expect(t, !presentation_time_valid(0, 1000, 1000000000, 16666666))
    testing.expect(t, !presentation_time_valid(0, 1000, 0, 0))
}

@(test)
test_fractional_logical_size :: proc(t: ^testing.T) {
    testing.expect_value(t, fractional_logical_size(600, 180), 400)
    testing.expect_value(t, fractional_logical_size(450, 180), 300)
    testing.expect_value(t, fractional_logical_size(600, 120), 600)
    testing.expect_value(t, fractional_logical_size(601, 180), 401) // round-half-up
    testing.expect_value(t, fractional_logical_size(100, 0), 0)
}

@(test)
test_size_hints_double_buffer_and_validation :: proc(t: ^testing.T) {
    db := Hints_Double_Buffer{}
    p, ok := size_hints_stage_min(db.pending, 400, 300)
    testing.expect(t, ok)
    db.pending = p
    // Double-buffered: current unchanged until commit
    testing.expect_value(t, db.current.min_w, i32(0))
    testing.expect(t, hints_db_commit(&db))
    testing.expect_value(t, db.current.min_w, i32(400))
    testing.expect(t, !hints_db_commit(&db))

    // Invalid min > pending max must be rejected without mutating pending
    pm, ok_max := size_hints_stage_max(db.pending, 1000, 900)
    testing.expect(t, ok_max)
    db.pending = pm
    _, bad := size_hints_stage_min(db.pending, 1200, 300)
    testing.expect(t, !bad)
    _, neg := size_hints_stage_max(db.pending, -10, 500)
    testing.expect(t, !neg)
    testing.expect(t, !size_hints_valid(-1, 0, 0, 0))
    testing.expect(t, size_hints_valid(0, 0, 0, 0))
}

@(test)
test_size_hints_clamp :: proc(t: ^testing.T) {
    hints := Size_Hints{min_w = 400, min_h = 300, max_w = 1000, max_h = 900}
    w1, h1 := size_hints_clamp(200, 2000, hints)
    testing.expect(t, w1 == 400 && h1 == 900)
    w2, h2 := size_hints_clamp(640, 480, hints)
    testing.expect(t, w2 == 640 && h2 == 480)
    w3, h3 := size_hints_clamp(640, 480, Size_Hints{})
    testing.expect(t, w3 == 640 && h3 == 480)
}

@(test)
test_toplevel_bounds_and_tiers :: proc(t: ^testing.T) {
    m, f := toplevel_bounds_next(false, false, .Set_Maximized)
    testing.expect(t, m && !f)
    m, f = toplevel_bounds_next(m, f, .Set_Fullscreen)
    testing.expect(t, !m && f)
    m, f = toplevel_bounds_next(m, f, .Unset_Fullscreen)
    testing.expect(t, !m && !f)

    testing.expect_value(t, toplevel_draw_tier(false, false, false), 0)
    testing.expect_value(t, toplevel_draw_tier(true, false, false), 1)
    testing.expect_value(t, toplevel_draw_tier(false, false, true), 2)
    testing.expect_value(t, toplevel_draw_tier(true, false, true), 3)
    testing.expect_value(t, toplevel_draw_tier(true, true, false), 4)
}

@(test)
test_output_scale_plan_and_crop_uv :: proc(t: ^testing.T) {
    p1 := output_scale_plan(1.0)
    testing.expect(t, p1.wl_scale == 1 && p1.preferred_frac_120 == 120)
    p15 := output_scale_plan(1.5)
    testing.expect(t, p15.wl_scale == 2 && p15.preferred_frac_120 == 180)
    p2 := output_scale_plan(2.0)
    testing.expect(t, p2.wl_scale == 2 && p2.preferred_frac_120 == 240)
    p125 := output_scale_plan(1.25)
    testing.expect(t, p125.wl_scale == 2 && p125.preferred_frac_120 == 150)

    testing.expect_value(t, refresh_ns_from_mhz(60000), u64(16666667))
    testing.expect_value(t, refresh_ns_from_mhz(120000), u64(8333333))
    testing.expect_value(t, refresh_ns_from_mhz(144000), u64(6944444))
    testing.expect_value(t, refresh_ns_from_mhz(0), u64(16666667))

    prev := u64(16666667)
    nxt := next_refresh_estimate_ns(prev, 8.0)
    testing.expect(t, nxt < prev && nxt > u64(8000000), "EMA moves toward 120Hz sample")
    testing.expect_value(t, next_refresh_estimate_ns(prev, 500.0), prev)

    u1, v1, u2, v2 := crop_uv_rect(false, 0.25, 0.1, 0.75, 0.9)
    testing.expect(t, u1 == 0.25 && v1 == 0.1 && u2 == 0.75 && v2 == 0.9)
    u1, v1, u2, v2 = crop_uv_rect(true, 0.25, 0.1, 0.75, 0.9)
    testing.expect(t, v1 > 0.89 && v1 < 0.91 && v2 > 0.09 && v2 < 0.11 && u1 == 0.25 && u2 == 0.75, "y-inverted crop UV maps v0/v1 to 1-v0/1-v1")
}
