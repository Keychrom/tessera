package scene

import "core:testing"
import "core:math"

@(test)
test_camera_roundtrip :: proc(t: ^testing.T) {
    c := make_camera(1280, 720)
    c.cx = 410
    c.cy = 295
    c.zoom = 0.42
    pts := [4][2]f32{{0, 0}, {640, 360}, {1200, 690}, {123.4, 567.8}}
    for pt in pts {
        sx, sy := world_to_screen_pt(c, pt[0], pt[1])
        wx, wy := screen_to_world_pt(c, sx, sy)
        testing.expect(t, math.abs(wx - pt[0]) < 0.001 && math.abs(wy - pt[1]) < 0.001, "roundtrip point")
    }
}

@(test)
test_camera_fit_bounds :: proc(t: ^testing.T) {
    cx, cy, z := fit_bounds_camera(1280, 720, 0, 0, 1280, 720, 80)
    c := Camera{cx = cx, cy = cy, zoom = z, out_w = 1280, out_h = 720}
    // Corners of world bounds must lie inside screen bounds
    x1, y1 := world_to_screen_pt(c, 0, 0)
    x2, y2 := world_to_screen_pt(c, 1280, 720)
    testing.expect(t, x1 >= 70 && y1 >= 70 && x2 <= 1210 && y2 <= 650, "bounds fit inside margin")
}

@(test)
test_camera_rect_inverse :: proc(t: ^testing.T) {
    c := Camera{cx = 100, cy = 50, zoom = 0.6, out_w = 800, out_h = 600}
    sx, sy, sw, sh := world_to_screen_rect(c, 20, 30, 200, 100)
    wx, wy, ww, wh := screen_to_world_rect(c, sx, sy, sw, sh)
    testing.expect(t, math.abs(wx-20) < 0.001 && math.abs(wy-30) < 0.001 && math.abs(ww-200) < 0.01 && math.abs(wh-100) < 0.01, "rect roundtrip")
}

@(test)
test_fit_viewport_camera :: proc(t: ^testing.T) {
    cx, cy, z := fit_viewport_camera(1280, 720, 0, 40, 1280, 680, 0, 40, 1280, 720, 40)
    c := Camera{cx = cx, cy = cy, zoom = z, out_w = 1280, out_h = 720}
    x1, y1 := world_to_screen_pt(c, 0, 40)
    x2, y2 := world_to_screen_pt(c, 1280, 720)
    testing.expect(t, x1 >= 30 && x2 <= 1250, "x bounds inside usable viewport")
    testing.expect(t, y1 >= 60 && y2 <= 710, "y bounds inside usable viewport below bar")
}
