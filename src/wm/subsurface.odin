package wm

// Pure subsurface placement helper. Subsurface position is relative to its
// immediate parent surface origin, and parent chains can be nested.

subsurface_screen_origin :: proc(
    ids: []u64,
    parent_ids: []u64,
    rel_xs, rel_ys: []i32,
    index: int,
    root_x, root_y: f32,
) -> (f32, f32, bool) {
    if index < 0 || index >= len(ids) do return 0, 0, false
    x := root_x + f32(rel_xs[index])
    y := root_y + f32(rel_ys[index])
    cur := parent_ids[index]
    for _ in 0..<len(ids) {
        if cur == 0 do return x, y, true
        next := -1
        for j in 0..<len(ids) {
            if ids[j] == cur { next = j; break }
        }
        if next < 0 do return x, y, true // parent is a root toplevel (not a subsurface in this list)
        if next == index do return x, y, false
        x += f32(rel_xs[next])
        y += f32(rel_ys[next])
        cur = parent_ids[next]
    }
    return 0, 0, false
}
