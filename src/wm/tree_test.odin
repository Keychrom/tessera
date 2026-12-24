package wm

import "core:testing"

@(test)
test_tree_insert_remove_and_bsp_rects :: proc(t: ^testing.T) {
    tr: Container_Tree
    tree_init(&tr)

    area := Usable_Area{rect = Rect{0, 0, 1000, 800}, master_ratio = 0.6, gap = 10}
    testing.expect(t, tree_insert(&tr, 1, 0, .Horizontal), "insert first leaf")
    testing.expect(t, tree_insert(&tr, 2, 1, .Horizontal), "split 1 horizontally with 2")
    testing.expect(t, tree_insert(&tr, 3, 2, .Vertical), "split 2 vertically with 3")
    testing.expect(t, !tree_insert(&tr, 3, 1, .Horizontal), "duplicate insert rejected")
    testing.expect(t, tree_count_leaves(&tr) == 3, "3 leaves in tree")

    ids: [16]u64
    rects: [16]Rect
    n := tree_compute_bsp(&tr, area, ids[:], rects[:])
    testing.expect(t, n == 3, "three BSP rectangles")

    // Find rect per id and check partition covers non-overlapping areas
    area_sum: f32 = 0
    for i in 0..<n {
        area_sum += rects[i].w * rects[i].h
        testing.expect(t, rects[i].w > 0 && rects[i].h > 0, "positive rect")
        testing.expect(t, rects[i].x >= 0 && rects[i].x + rects[i].w <= 1000.01, "inside horizontal bounds")
        testing.expect(t, rects[i].y >= 0 && rects[i].y + rects[i].h <= 800.01, "inside vertical bounds")
    }
    testing.expect(t, abs(area_sum - (1000*800 - 2*10*1000/1)) < 40000, "areas are partitioned roughly without overlap")

    // Remove middle leaf 2 -> parent branch collapses, 1 and 3 remain
    testing.expect(t, tree_remove(&tr, 2), "remove leaf 2")
    testing.expect(t, tree_count_leaves(&tr) == 2, "2 leaves after removal")
    testing.expect(t, tree_remove(&tr, 99) == false, "missing remove is no-op")

    n2 := tree_compute_bsp(&tr, area, ids[:], rects[:])
    testing.expect(t, n2 == 2, "2 rects after removal")

    testing.expect(t, tree_remove(&tr, 1) && tree_remove(&tr, 3), "remove remaining leaves")
    testing.expect(t, tr.root == -1, "tree empty root is -1")
    testing.expect(t, tr.free_len == MAX_TREE_NODES, "all nodes returned to free list")
}

@(test)
test_tree_directional_focus_move_and_resize :: proc(t: ^testing.T) {
    tr: Container_Tree
    tree_init(&tr)
    area := Usable_Area{rect = Rect{0, 0, 1000, 800}, master_ratio = 0.6, gap = 10}
    tree_insert(&tr, 10, 0, .Horizontal)
    tree_insert(&tr, 20, 10, .Horizontal) // 10 left | 20 right
    tree_insert(&tr, 30, 20, .Vertical)   // right side: 20 top / 30 bottom

    ids: [16]u64
    rects: [16]Rect
    n := tree_compute_bsp(&tr, area, ids[:], rects[:])
    testing.expect(t, n == 3, "3 rects")

    testing.expect(t, focus_in_direction(ids[:n], rects[:n], 10, .Right) == 20, "right of left window is right-top")
    testing.expect(t, focus_in_direction(ids[:n], rects[:n], 20, .Down) == 30, "below 20 is 30")
    testing.expect(t, focus_in_direction(ids[:n], rects[:n], 30, .Left) == 10, "left of 30 is 10")

    // Resize: focused=10 (left of horizontal branch), grow horizontal axis -> wider
    before_w := rects[0].w
    for i in 0..<n {
        if ids[i] == 10 { before_w = rects[i].w }
    }
    testing.expect(t, tree_resize_focused(&tr, 10, .Horizontal, 0.1), "resize focused horizontal")
    n_after := tree_compute_bsp(&tr, area, ids[:], rects[:])
    after_w: f32 = 0
    for i in 0..<n_after {
        if ids[i] == 10 { after_w = rects[i].w }
    }
    testing.expect(t, after_w > before_w + 40, "focused window grew horizontally")

    // Swap/move: move 10 right swaps with right branch leaf (20)
    ok := tree_move_focused(&tr, 10, .Right, area)
    testing.expect(t, ok, "move focused right succeeds")
    n_swap := tree_compute_bsp(&tr, area, ids[:], rects[:])
    pos10_x: f32 = -1
    for i in 0..<n_swap {
        if ids[i] == 10 { pos10_x = rects[i].x }
    }
    testing.expect(t, pos10_x > 200, "window 10 moved to right side of screen")
}

@(test)
test_move_resize_mode_state_machine :: proc(t: ^testing.T) {
    // Normal mode ignores plain keys, Alt+R enters move mode
    testing.expect(t, resolve_mode_binding(XKB_KEY_h, .Normal, false, false) == .None, "plain h forwarded in normal mode")
    testing.expect(t, resolve_mode_binding(XKB_KEY_r, .Normal, true, false) == .Enter_Move_Mode, "Alt+R enters move mode")
    testing.expect(t, resolve_mode_binding(XKB_KEY_ESCAPE, .Normal, false, false) == .None, "plain Esc in normal mode not bound")

    // Move_Resize mode: plain hjkl moves, Shift+hjkl resizes, Esc exits
    testing.expect(t, resolve_mode_binding(XKB_KEY_h, .Move_Resize, false, false) == .Move_Focused_Left, "h moves left")
    testing.expect(t, resolve_mode_binding(XKB_KEY_l, .Move_Resize, false, false) == .Move_Focused_Right, "l moves right")
    testing.expect(t, resolve_mode_binding(XKB_KEY_h, .Move_Resize, false, true) == .Resize_H_Shrink, "Shift+h shrinks width")
    testing.expect(t, resolve_mode_binding(XKB_KEY_l, .Move_Resize, false, true) == .Resize_H_Grow, "Shift+l grows width")
    testing.expect(t, resolve_mode_binding(XKB_KEY_ESCAPE, .Move_Resize, false, false) == .Exit_Move_Mode, "Esc exits move mode")
    testing.expect(t, resolve_mode_binding(XKB_KEY_r, .Move_Resize, true, false) == .Exit_Move_Mode, "Alt+R exits move mode")
}
