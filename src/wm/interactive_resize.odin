package wm

// M10: pure helpers for interactive pointer resize of a tiling toplevel.

RESIZE_EDGE_TOP    :: 1
RESIZE_EDGE_BOTTOM :: 2
RESIZE_EDGE_LEFT   :: 4
RESIZE_EDGE_RIGHT  :: 8

// Requested window size after dragging from (start_w, start_h) by (dx, dy) on the
// given xdg_toplevel resize edges, clamped to the client's min/max hints (0 = unset).
resize_target_from_drag :: proc(start_w, start_h, dx, dy: i32, edges: u32,
                                min_w, min_h, max_w, max_h: i32) -> (w, h: i32) {
    rw := start_w
    rh := start_h
    if (edges & RESIZE_EDGE_RIGHT) != 0 do rw += dx
    if (edges & RESIZE_EDGE_LEFT) != 0 do rw -= dx
    if (edges & RESIZE_EDGE_BOTTOM) != 0 do rh += dy
    if (edges & RESIZE_EDGE_TOP) != 0 do rh -= dy

    cw := max(rw, 1)
    ch := max(rh, 1)
    if min_w > 0 do cw = max(cw, min_w)
    if min_h > 0 do ch = max(ch, min_h)
    if max_w > 0 do cw = min(cw, max_w)
    if max_h > 0 do ch = min(ch, max_h)
    return cw, ch
}

// Compute the world rect of a specific branch node using the same math as layout_bsp_node.
tree_branch_rect :: proc(t: ^Container_Tree, idx: i32, rect: Rect, gap: f32, target: i32) -> (Rect, bool) {
    if idx < 0 do return Rect{}, false
    if idx == target do return rect, true
    node := &t.nodes[idx]
    if node.kind != .Branch do return Rect{}, false
    ratio := clamp_ratio(node.ratio)
    switch node.dir {
    case .Horizontal:
        w_total := rect.w - gap
        if w_total < 2 do w_total = 2
        wl := w_total * ratio
        if r, ok := tree_branch_rect(t, node.left, Rect{rect.x, rect.y, wl, rect.h}, gap, target); ok do return r, true
        return tree_branch_rect(t, node.right, Rect{rect.x + wl + gap, rect.y, w_total - wl, rect.h}, gap, target)
    case .Vertical:
        h_total := rect.h - gap
        if h_total < 2 do h_total = 2
        hl := h_total * ratio
        if r, ok := tree_branch_rect(t, node.left, Rect{rect.x, rect.y, rect.w, hl}, gap, target); ok do return r, true
        return tree_branch_rect(t, node.right, Rect{rect.x, rect.y + hl + gap, rect.w, h_total - hl}, gap, target)
    }
    return Rect{}, false
}

// Adjust the nearest Horizontal branch ratio to reach target_w and the nearest
// Vertical branch ratio to reach target_h for focused_id (used by BSP branch resizing).
tree_apply_focused_target_size :: proc(t: ^Container_Tree, focused_id: u64, target_w, target_h: i32, area: Usable_Area) -> bool {
    leaf := tree_find_leaf(t, focused_id)
    if leaf < 0 do return false
    changed := false
    did_h, did_v := false, false
    child := leaf
    p := t.nodes[leaf].parent
    for p >= 0 {
        br := &t.nodes[p]
        if br.kind != .Branch do break
        in_left := (br.left == child)
        if !did_h && br.dir == .Horizontal {
            if brect, ok := tree_branch_rect(t, t.root, area.rect, area.gap, p); ok {
                w_total := brect.w - area.gap
                if w_total < 2 do w_total = 2
                left_share := in_left ? f32(target_w) : (w_total - f32(target_w))
                br.ratio = clamp_ratio(left_share / w_total)
                changed = true
            }
            did_h = true
        } else if !did_v && br.dir == .Vertical {
            if brect, ok := tree_branch_rect(t, t.root, area.rect, area.gap, p); ok {
                h_total := brect.h - area.gap
                if h_total < 2 do h_total = 2
                top_share := in_left ? f32(target_h) : (h_total - f32(target_h))
                br.ratio = clamp_ratio(top_share / h_total)
                changed = true
            }
            did_v = true
        }
        child = p
        p = br.parent
    }
    return changed
}
