package scene

// Built-in fallback cursor (classic top-left arrow) used by server-side software cursor
// when no client cursor surface is set (or its texture is not uploaded yet).
// Pixels are returned in premultiplied 0xAARRGGBB format (binary alpha: opaque or transparent).

CURSOR_ARROW_W :: 24
CURSOR_ARROW_H :: 24
CURSOR_ARROW_HOTSPOT_X :: 1
CURSOR_ARROW_HOTSPOT_Y :: 1

cursor_arrow_hotspot :: proc() -> (i32, i32) {
    return CURSOR_ARROW_HOTSPOT_X, CURSOR_ARROW_HOTSPOT_Y
}

@(private)
CURSOR_POLY := [7][2]f32{
    {1.0, 1.0},
    {1.0, 21.0},
    {5.0, 17.0},
    {8.0, 23.0},
    {11.0, 22.0},
    {8.0, 16.0},
    {14.0, 16.0},
}

@(private)
point_in_poly :: proc(px, py: f32, poly: [][2]f32) -> bool {
    inside := false
    n := len(poly)
    j := n - 1
    for i in 0..<n {
        xi, yi := poly[i][0], poly[i][1]
        xj, yj := poly[j][0], poly[j][1]
        if ((yi > py) != (yj > py)) && (px < (xj - xi) * (py - yi) / (yj - yi) + xi) {
            inside = !inside
        }
        j = i
    }
    return inside
}

@(private)
seg_dist :: proc(px, py, x1, y1, x2, y2: f32) -> f32 {
    dx, dy := x2 - x1, y2 - y1
    l2 := dx * dx + dy * dy
    t: f32 = 0
    if l2 > 0 {
        t = ((px - x1) * dx + (py - y1) * dy) / l2
        if t < 0 do t = 0
        if t > 1 do t = 1
    }
    ex := x1 + t * dx - px
    ey := y1 + t * dy - py
    // squared distance compared via sqrt-free approximation? Use exact sqrt via Newton-free intrinsic.
    return math_sqrt(ex * ex + ey * ey)
}

math_sqrt :: proc(v: f32) -> f32 {
    // f32 Newton refinement after bit-level initial guess (pure Odin, no libc math dependency).
    if v <= 0 do return 0
    x := v * 0.5
    for _ in 0..<8 do x = 0.5 * (x + v / x)
    return x
}

cursor_arrow_pixel :: proc(x, y: i32) -> u32 {
    if x < 0 || y < 0 || x >= CURSOR_ARROW_W || y >= CURSOR_ARROW_H do return 0
    px := f32(x) + 0.5
    py := f32(y) + 0.5
    min_d: f32 = 100.0
    for i in 0..<len(CURSOR_POLY) {
        a := CURSOR_POLY[i]
        b := CURSOR_POLY[(i + 1) % len(CURSOR_POLY)]
        d := seg_dist(px, py, a[0], a[1], b[0], b[1])
        if d < min_d do min_d = d
    }
    if min_d <= 1.2 do return 0xff151515
    if point_in_poly(px, py, CURSOR_POLY[:]) do return 0xffffffff
    return 0
}
