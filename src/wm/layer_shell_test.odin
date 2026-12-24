package wm

import "core:testing"

@(test)
test_layer_top_bar_placement :: proc(t: ^testing.T) {
    out := Rect{0, 0, 1280, 720}
    spec := Layer_Spec{
        layer = LAYER_TOP,
        width = 0, height = 36,
        anchor = ANCHOR_TOP | ANCHOR_LEFT | ANCHOR_RIGHT,
        exclusive_zone = 40,
        margin = {0, 0, 0, 0},
    }
    cw, ch := layer_configure_size(spec, 1280, 720)
    testing.expect_value(t, cw, 1280)
    testing.expect_value(t, ch, u32(36))
    pl := compute_layer_rect(spec, out, 1280, 36)
    testing.expect_value(t, pl.rect.x, f32(0))
    testing.expect_value(t, pl.rect.y, f32(0))
    testing.expect_value(t, pl.rect.w, f32(1280))
    testing.expect_value(t, pl.rect.h, f32(36))
    testing.expect_value(t, pl.excl_top, i32(40))

    area := apply_exclusive_zones(out, []Layer_Placement{pl})
    testing.expect_value(t, area.y, f32(40))
    testing.expect_value(t, area.h, f32(680))
}

@(test)
test_layer_center_and_bottom_right :: proc(t: ^testing.T) {
    out := Rect{0, 0, 1280, 720}
    center := Layer_Spec{width = 400, height = 200, anchor = 0}
    pl_c := compute_layer_rect(center, out, 400, 200)
    testing.expect_value(t, pl_c.rect.x, f32(440))
    testing.expect_value(t, pl_c.rect.y, f32(260))

    br := Layer_Spec{width = 300, height = 100, anchor = ANCHOR_BOTTOM | ANCHOR_RIGHT, margin = {0, 10, 12, 0}}
    pl_br := compute_layer_rect(br, out, 300, 100)
    testing.expect_value(t, pl_br.rect.x, f32(1280 - 10 - 300))
    testing.expect_value(t, pl_br.rect.y, f32(720 - 12 - 100))
}

@(test)
test_layer_exclusive_edge_and_negative :: proc(t: ^testing.T) {
    spec := Layer_Spec{anchor = ANCHOR_TOP | ANCHOR_LEFT, exclusive_zone = 50, exclusive_edge = ANCHOR_LEFT}
    pl := compute_layer_rect(spec, Rect{0, 0, 1280, 720}, 100, 400)
    testing.expect_value(t, pl.excl_left, i32(50))
    testing.expect_value(t, pl.excl_top, i32(0))

    none := Layer_Spec{anchor = ANCHOR_BOTTOM, exclusive_zone = -1}
    p2 := compute_layer_rect(none, Rect{0, 0, 1280, 720}, 100, 40)
    area := apply_exclusive_zones(Rect{0, 0, 1280, 720}, []Layer_Placement{p2})
    testing.expect_value(t, area.h, f32(720))
}
