package scene

import "core:math"

// Spatial camera: maps world coordinates (logical compositor space) to screen pixels.
// Screen mapping: screen = (world - center) * zoom + screen_extent / 2.
Camera :: struct {
    cx, cy: f32, // world coordinate at the center of the screen
    zoom:   f32,
    out_w, out_h: f32,
}

make_camera :: proc(out_w, out_h: f32) -> Camera {
    z := f32(1.0)
    return Camera{cx = out_w * 0.5, cy = out_h * 0.5, zoom = z, out_w = out_w, out_h = out_h}
}

world_to_screen_pt :: proc(c: Camera, wx, wy: f32) -> (f32, f32) {
    return (wx - c.cx) * c.zoom + c.out_w * 0.5, (wy - c.cy) * c.zoom + c.out_h * 0.5
}

screen_to_world_pt :: proc(c: Camera, sx, sy: f32) -> (f32, f32) {
    if c.zoom <= 0.0001 do return sx, sy
    return (sx - c.out_w * 0.5) / c.zoom + c.cx, (sy - c.out_h * 0.5) / c.zoom + c.cy
}

world_to_screen_rect :: proc(c: Camera, x, y, w, h: f32) -> (sx, sy, sw, sh: f32) {
    sx, sy = world_to_screen_pt(c, x, y)
    return sx, sy, w * c.zoom, h * c.zoom
}

screen_to_world_rect :: proc(c: Camera, sx, sy, sw, sh: f32) -> (wx, wy, ww, wh: f32) {
    wx, wy = screen_to_world_pt(c, sx, sy)
    inv := f32(1.0) / (c.zoom > 0.0001 ? c.zoom : 1.0)
    return wx, wy, sw * inv, sh * inv
}

// Fit the bounding box of [min_x, min_y, max_x, max_y] inside the screen with margin_px.
fit_bounds_camera :: proc(out_w, out_h, min_x, min_y, max_x, max_y, margin_px: f32) -> (cx, cy, zoom: f32) {
    bw := max_x - min_x
    bh := max_y - min_y
    if bw < 1 do bw = 1
    if bh < 1 do bh = 1
    avail_w := out_w - 2 * margin_px
    avail_h := out_h - 2 * margin_px
    if avail_w < 1 do avail_w = 1
    if avail_h < 1 do avail_h = 1
    zx := avail_w / bw
    zy := avail_h / bh
    zoom = min(min(zx, zy), 1.0)
    if zoom < 0.05 do zoom = 0.05
    cx = min_x + bw * 0.5
    cy = min_y + bh * 0.5
    return cx, cy, zoom
}

// Fit world bounds inside a specific viewport rectangle (e.g. usable area excluding bars).
fit_viewport_camera :: proc(out_w, out_h, vx, vy, vw, vh, min_x, min_y, max_x, max_y, margin_px: f32) -> (cx, cy, zoom: f32) {
    bw := max_x - min_x
    bh := max_y - min_y
    if bw < 1 do bw = 1
    if bh < 1 do bh = 1
    avail_w := max(vw - 2 * margin_px, 1)
    avail_h := max(vh - 2 * margin_px, 1)
    zoom = min(min(avail_w / bw, avail_h / bh), 1.0)
    if zoom < 0.05 do zoom = 0.05
    bcx := min_x + bw * 0.5
    bcy := min_y + bh * 0.5
    scx := vx + vw * 0.5
    scy := vy + vh * 0.5
    // Solve (bcx - cx) * zoom + out_w/2 = scx  =>  cx = bcx - (scx - out_w/2) / zoom
    cx = bcx - (scx - out_w * 0.5) / zoom
    cy = bcy - (scy - out_h * 0.5) / zoom
    return cx, cy, zoom
}

// Mode style: border color and dim factor for non-focused tiles.
mode_visual_style :: proc(mode_idx: int) -> (r, g, b, dim_others: f32) {
    switch mode_idx {
    case 1: return 1.0, 0.62, 0.15, 1.0 // Move_Resize: amber
    case 2: return 0.72, 0.45, 1.0, 0.72 // Overview: violet, non-selected slightly dimmed
    case 3: return 0.35, 0.88, 0.48, 1.0 // Layout_Edit: green
    case:   return 0.35, 0.70, 1.0, 1.0  // Normal: cyan (overridden by config border color)
    }
}
