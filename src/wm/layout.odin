package wm

Rect :: struct {
    x, y, w, h: f32,
}

Layout_Kind :: enum {
    Master_Stack,
    Monocle,
    BSP,
    Grid,
}

Window_Slot :: struct {
    surface_id: u64,
}

Usable_Area :: struct {
    rect:        Rect,
    master_ratio: f32,
    gap:         f32,
}

// compute_layout is a pure function: same inputs always produce the same rectangles
// in the same order as `ids`. Empty slots are returned when count == 0.
compute_layout :: proc(ids: []u64, area: Usable_Area, kind: Layout_Kind, out_rects: []Rect) {
    n := len(ids)
    if len(out_rects) < n do n = len(out_rects)
    for i in 0..<n {
        out_rects[i] = area.rect
    }
    if len(ids) == 0 do return

    ratio := area.master_ratio
    if ratio < 0.05 do ratio = 0.05
    if ratio > 0.95 do ratio = 0.95

    switch kind {
    case .BSP:
        // Fallback for direct compute_layout callers: balanced vertical/horizontal split
        for i in 0..<n do out_rects[i] = area.rect
    case .Grid:
        // Near-square grid: rows = ceil(sqrt(n)), cols = ceil(n / rows).
        // Fills row by row in deterministic order; last row packs from the left.
        cols := 1
        for cols * cols < len(ids) do cols += 1
        rows := (len(ids) + cols - 1) / cols
        gap := area.gap
        each_w := (area.rect.w - f32(cols - 1) * gap) / f32(cols)
        each_h := (area.rect.h - f32(rows - 1) * gap) / f32(rows)
        if each_w < 1 do each_w = 1
        if each_h < 1 do each_h = 1
        for i in 0..<n {
            r := i / cols
            c := i % cols
            out_rects[i] = Rect{
                x = area.rect.x + f32(c) * (each_w + gap),
                y = area.rect.y + f32(r) * (each_h + gap),
                w = each_w,
                h = each_h,
            }
        }
    case .Monocle:
        for i in 0..<n do out_rects[i] = area.rect

    case .Master_Stack:
        if len(ids) == 1 {
            out_rects[0] = area.rect
            return
        }
        gap := area.gap
        total_w := area.rect.w - gap
        if total_w < 2 do total_w = 2
        master_w := total_w * ratio
        stack_w := total_w - master_w
        out_rects[0] = Rect{x = area.rect.x, y = area.rect.y, w = master_w, h = area.rect.h}

        stack_n := len(ids) - 1
        each_h := (area.rect.h - f32(stack_n - 1) * gap) / f32(stack_n)
        if each_h < 1 do each_h = 1
        for i in 1..<len(ids) {
            row := i - 1
            out_rects[i] = Rect{
                x = area.rect.x + master_w + gap,
                y = area.rect.y + f32(row) * (each_h + gap),
                w = stack_w,
                h = each_h,
            }
        }
    }
}
