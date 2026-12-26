package wm

import "core:testing"

@(test)
test_resize_target_edges_and_hints :: proc(t: ^testing.T) {
    // Bottom-right edge grows with positive dx, dy.
    w, h := resize_target_from_drag(500, 400, 300, 200, RESIZE_EDGE_BOTTOM|RESIZE_EDGE_RIGHT, 300, 240, 700, 560)
    testing.expect(t, w == 700 && h == 560, "clamped to max hints")

    w, h = resize_target_from_drag(500, 400, -900, -900, RESIZE_EDGE_BOTTOM|RESIZE_EDGE_RIGHT, 300, 240, 700, 560)
    testing.expect(t, w == 300 && h == 240, "clamped to min hints")

    // Left/top edges invert pointer direction.
    w, h = resize_target_from_drag(500, 400, -100, -50, RESIZE_EDGE_TOP|RESIZE_EDGE_LEFT, 0, 0, 0, 0)
    testing.expect(t, w == 600 && h == 450, "dragging left/top edge outward grows window")

    w, h = resize_target_from_drag(500, 400, 100, 50, RESIZE_EDGE_TOP|RESIZE_EDGE_LEFT, 0, 0, 0, 0)
    testing.expect(t, w == 400 && h == 350, "dragging left/top edge inward shrinks window")
}

@(test)
test_tree_branch_target_size_bsp :: proc(t: ^testing.T) {
    tr := Container_Tree{}
    tree_init(&tr)
    tree_insert(&tr, 10, 0, .Horizontal)
    tree_insert(&tr, 20, 10, .Horizontal)
    tree_insert(&tr, 30, 20, .Vertical)
    area := Usable_Area{rect = Rect{0, 0, 1200, 800}, master_ratio = 0.5, gap = 0}

    // Root H branch: left = leaf 10, right = V branch (20, 30).
    changed := tree_apply_focused_target_size(&tr, 10, 400, 300, area)
    testing.expect(t, changed, "branch found for leaf 10")
    ids: [8]u64
    rects: [8]Rect
    n := tree_compute_bsp(&tr, area, ids[:], rects[:])
    found_w: f32 = 0
    for i in 0..<n {
        if ids[i] == 10 do found_w = rects[i].w
    }
    testing.expect(t, abs(found_w - 400) < 1.5, "BSP branch ratio produces target width ~400")

    // Leaf 20 is inside V branch (top child): target height 500.
    tree_apply_focused_target_size(&tr, 20, 800, 500, area)
    n = tree_compute_bsp(&tr, area, ids[:], rects[:])
    found_h: f32 = 0
    for i in 0..<n {
        if ids[i] == 20 do found_h = rects[i].h
    }
    testing.expect(t, abs(found_h - 500) < 1.5, "BSP vertical branch ratio produces target height ~500")
}
