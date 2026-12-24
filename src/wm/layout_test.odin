package wm

import "core:testing"

@(test)
test_master_stack_tiling :: proc(t: ^testing.T) {
    ids := [3]u64{10, 20, 30}
    rects: [3]Rect
    area := Usable_Area{rect = Rect{0, 0, 1200, 800}, master_ratio = 0.6, gap = 10}
    compute_layout(ids[:], area, .Master_Stack, rects[:])

    // Master on the left, two stacked on the right; no overlap between master and stack.
    testing.expect(t, rects[0].w > rects[1].w, "master must be wider than stack items")
    testing.expect(t, rects[1].x > rects[0].x + rects[0].w, "stack starts to the right of master")
    testing.expect(t, rects[2].y > rects[1].y, "stack items do not overlap vertically")
}

@(test)
test_monocle_overlays :: proc(t: ^testing.T) {
    ids := [2]u64{1, 2}
    rects: [2]Rect
    area := Usable_Area{rect = Rect{5, 6, 1000, 700}, master_ratio = 0.5, gap = 0}
    compute_layout(ids[:], area, .Monocle, rects[:])
    testing.expect(t, rects[0] == rects[1], "monocle rects are identical")
}
