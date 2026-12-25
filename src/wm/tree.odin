package wm

import "core:math"

MAX_TREE_NODES :: 128

Split_Dir :: enum u8 {
    Horizontal, // left | right
    Vertical,   // top / bottom
}

Tree_Node_Kind :: enum u8 {
    None,
    Branch,
    Leaf,
}

Tree_Node :: struct {
    kind:      Tree_Node_Kind,
    parent:    i32, // -1 for root / invalid
    left:      i32, // branch children; for leaf left is unused (-1)
    right:     i32,
    dir:       Split_Dir,
    ratio:     f32, // fraction assigned to left (or top) child in [0.1, 0.9]
    surface_id: u64, // valid for Leaf
}

Container_Tree :: struct {
    nodes:     [MAX_TREE_NODES]Tree_Node,
    root:      i32, // index into nodes, -1 if empty
    free_list: [MAX_TREE_NODES]i32,
    free_len:  int,
}

tree_init :: proc(t: ^Container_Tree) {
    t.root = -1
    t.free_len = 0
    for i in 0..<MAX_TREE_NODES {
        t.nodes[i] = Tree_Node{kind = .None, parent = -1, left = -1, right = -1, ratio = 0.5}
        t.free_list[i] = i32(MAX_TREE_NODES - 1 - i)
    }
    t.free_len = MAX_TREE_NODES
}

tree_alloc_node :: proc(t: ^Container_Tree) -> i32 {
    if t.free_len == 0 do return -1
    t.free_len -= 1
    idx := t.free_list[t.free_len]
    t.nodes[idx] = Tree_Node{kind = .None, parent = -1, left = -1, right = -1, ratio = 0.5}
    return idx
}

tree_free_node :: proc(t: ^Container_Tree, idx: i32) {
    if idx < 0 || int(idx) >= MAX_TREE_NODES do return
    t.nodes[idx] = Tree_Node{kind = .None, parent = -1, left = -1, right = -1, ratio = 0.5}
    t.free_list[t.free_len] = idx
    t.free_len += 1
}

tree_find_leaf :: proc(t: ^Container_Tree, surface_id: u64) -> i32 {
    if surface_id == 0 do return -1
    for i in 0..<MAX_TREE_NODES {
        n := &t.nodes[i]
        if n.kind == .Leaf && n.surface_id == surface_id do return i32(i)
    }
    return -1
}

tree_count_leaves :: proc(t: ^Container_Tree) -> int {
    count := 0
    for i in 0..<MAX_TREE_NODES {
        if t.nodes[i].kind == .Leaf do count += 1
    }
    return count
}

// Insert a surface into the tiling tree. If focus_id is present as a leaf, split it
// (dir given); otherwise place as root when empty, or split the rightmost/bottom-most leaf.
// Returns true on success, false if already present or capacity exhausted.
tree_insert :: proc(t: ^Container_Tree, surface_id: u64, focus_id: u64, dir: Split_Dir = .Horizontal) -> bool {
    if tree_find_leaf(t, surface_id) >= 0 do return false
    leaf_idx := tree_alloc_node(t)
    if leaf_idx < 0 do return false
    t.nodes[leaf_idx].kind = .Leaf
    t.nodes[leaf_idx].surface_id = surface_id

    if t.root < 0 {
        t.root = leaf_idx
        return true
    }

    target := i32(-1)
    if focus_id != 0 {
        target = tree_find_leaf(t, focus_id)
    }
    if target < 0 {
        // Deterministic fallback: split the first DFS leaf on the far side of master
        target = rightmost_leaf(t, t.root)
    }
    if target < 0 || t.nodes[target].kind != .Leaf {
        tree_free_node(t, leaf_idx)
        return false
    }

    branch_idx := tree_alloc_node(t)
    if branch_idx < 0 {
        tree_free_node(t, leaf_idx)
        return false
    }

    parent := t.nodes[target].parent
    t.nodes[branch_idx].kind = .Branch
    t.nodes[branch_idx].parent = parent
    t.nodes[branch_idx].dir = dir
    t.nodes[branch_idx].ratio = 0.5
    // Existing target stays as left/top child, new window becomes right/bottom child
    t.nodes[branch_idx].left = target
    t.nodes[branch_idx].right = leaf_idx
    t.nodes[target].parent = branch_idx
    t.nodes[leaf_idx].parent = branch_idx

    if parent < 0 {
        t.root = branch_idx
    } else if t.nodes[parent].left == target {
        t.nodes[parent].left = branch_idx
    } else {
        t.nodes[parent].right = branch_idx
    }
    return true
}

rightmost_leaf :: proc(t: ^Container_Tree, idx: i32) -> i32 {
    if idx < 0 do return -1
    n := &t.nodes[idx]
    if n.kind == .Leaf do return idx
    if n.kind == .Branch do return rightmost_leaf(t, n.right)
    return -1
}

// Remove a surface leaf and collapse its parent branch into its sibling subtree.
tree_remove :: proc(t: ^Container_Tree, surface_id: u64) -> bool {
    leaf := tree_find_leaf(t, surface_id)
    if leaf < 0 do return false
    parent := t.nodes[leaf].parent
    if parent < 0 {
        tree_free_node(t, leaf)
        t.root = -1
        return true
    }

    sibling := t.nodes[parent].left
    if sibling == leaf do sibling = t.nodes[parent].right
    grand := t.nodes[parent].parent

    // Free removed leaf and collapsed branch
    tree_free_node(t, leaf)
    tree_free_node(t, parent)

    if sibling >= 0 {
        t.nodes[sibling].parent = grand
    }
    if grand < 0 {
        t.root = sibling
    } else if t.nodes[grand].left == parent {
        t.nodes[grand].left = sibling
    } else {
        t.nodes[grand].right = sibling
    }
    return true
}

// Collect leaves in in-order DFS so order is deterministic.
tree_collect_leaves :: proc(t: ^Container_Tree, out_ids: []u64) -> int {
    n := 0
    dfs_collect(t, t.root, out_ids, &n)
    return n
}

dfs_collect :: proc(t: ^Container_Tree, idx: i32, out_ids: []u64, n: ^int) {
    if idx < 0 do return
    node := &t.nodes[idx]
    if node.kind == .Leaf {
        if int(n^) < len(out_ids) {
            out_ids[int(n^)] = node.surface_id
            n^ += 1
        }
        return
    }
    if node.kind == .Branch {
        dfs_collect(t, node.left, out_ids, n)
        dfs_collect(t, node.right, out_ids, n)
    }
}

// Compute layout rectangles by traversing the container tree.
// Returns rects aligned with DFS leaf order from tree_collect_leaves.
tree_compute_rects :: proc(t: ^Container_Tree, area: Usable_Area, kind: Layout_Kind, out_ids: []u64, out_rects: []Rect) -> int {
    ids_buf: [MAX_TREE_NODES]u64
    rects_buf: [MAX_TREE_NODES]Rect
    raw_n := tree_collect_leaves(t, ids_buf[:])
    out_n := raw_n
    if len(out_ids) < out_n do out_n = len(out_ids)
    if len(out_rects) < out_n do out_n = len(out_rects)
    for i in 0..<out_n {
        out_ids[i] = ids_buf[i]
    }

    switch kind {
    case .Monocle:
        for i in 0..<out_n do out_rects[i] = area.rect
        return out_n
    case .Master_Stack, .Grid:
        compute_layout(ids_buf[:raw_n], area, kind, rects_buf[:])
        for i in 0..<out_n do out_rects[i] = rects_buf[i]
        return out_n
    case .BSP:
        return tree_compute_bsp(t, area, out_ids, out_rects)
    }
    return 0
}

// Pure BSP traversal of the container tree: respects each branch's split direction and ratio.
tree_compute_bsp :: proc(t: ^Container_Tree, area: Usable_Area, out_ids: []u64, out_rects: []Rect) -> int {
    ids_buf: [MAX_TREE_NODES]u64
    rect_by_leaf: [MAX_TREE_NODES]Rect
    raw_n := tree_collect_leaves(t, ids_buf[:])
    layout_bsp_node(t, t.root, area.rect, area.gap, rect_by_leaf[:])

    out_n := raw_n
    if len(out_ids) < out_n do out_n = len(out_ids)
    if len(out_rects) < out_n do out_n = len(out_rects)
    for i in 0..<out_n {
        leaf := tree_find_leaf(t, ids_buf[i])
        out_ids[i] = ids_buf[i]
        if leaf >= 0 do out_rects[i] = rect_by_leaf[leaf]
    }
    return out_n
}

layout_bsp_node :: proc(t: ^Container_Tree, idx: i32, rect: Rect, gap: f32, rect_by_leaf: []Rect) {
    if idx < 0 do return
    node := &t.nodes[idx]
    if node.kind == .Leaf {
        rect_by_leaf[int(idx)] = rect
        return
    }
    if node.kind != .Branch do return

    ratio := clamp_ratio(node.ratio)
    g := gap
    switch node.dir {
    case .Horizontal:
        w_total := rect.w - g
        if w_total < 2 do w_total = 2
        wl := w_total * ratio
        wr := w_total - wl
        layout_bsp_node(t, node.left, Rect{rect.x, rect.y, wl, rect.h}, gap, rect_by_leaf)
        layout_bsp_node(t, node.right, Rect{rect.x + wl + g, rect.y, wr, rect.h}, gap, rect_by_leaf)
    case .Vertical:
        h_total := rect.h - g
        if h_total < 2 do h_total = 2
        hl := h_total * ratio
        hr := h_total - hl
        layout_bsp_node(t, node.left, Rect{rect.x, rect.y, rect.w, hl}, gap, rect_by_leaf)
        layout_bsp_node(t, node.right, Rect{rect.x, rect.y + hl + g, rect.w, hr}, gap, rect_by_leaf)
    }
}

clamp_ratio :: proc(r: f32) -> f32 {
    if r < 0.1 do return 0.1
    if r > 0.9 do return 0.9
    return r
}

// Directional focus lookup using current rectangles: pick the mapped window whose
// center is in the requested direction and closest in Euclidean distance.
focus_in_direction :: proc(ids: []u64, rects: []Rect, current_id: u64, dir: Focus_Move) -> u64 {
    if len(ids) == 0 do return 0
    if len(ids) == 1 do return ids[0]
    cx, cy: f32
    found := false
    for i in 0..<min(len(ids), len(rects)) {
        if ids[i] == current_id {
            cx = rects[i].x + rects[i].w * 0.5
            cy = rects[i].y + rects[i].h * 0.5
            found = true
            break
        }
    }
    if !found {
        return ids[0]
    }

    best_id := u64(0)
    best_score := f32(math.F32_MAX)
    for i in 0..<min(len(ids), len(rects)) {
        if ids[i] == current_id do continue
        ox := rects[i].x + rects[i].w * 0.5
        oy := rects[i].y + rects[i].h * 0.5
        dx := ox - cx
        dy := oy - cy
        ok := false
        switch dir {
        case .Left:  ok = dx < -1
        case .Right: ok = dx > 1
        case .Up:    ok = dy < -1
        case .Down:  ok = dy > 1
        case .Next, .Prev:
            ok = true
        }
        if !ok do continue
        score := dx*dx + dy*dy
        // Penalize heavy perpendicular offset so straight neighbours win
        if dir == .Left || dir == .Right do score += dy*dy*3
        if dir == .Up || dir == .Down do score += dx*dx*3
        if score < best_score {
            best_score = score
            best_id = ids[i]
        }
    }
    if best_id != 0 do return best_id
    return next_focus_id(ids, current_id, dir)
}

// Swap two leaves in the tree (used by move operations in Move_Resize mode).
tree_swap_leaves :: proc(t: ^Container_Tree, a_id: u64, b_id: u64) -> bool {
    a := tree_find_leaf(t, a_id)
    b := tree_find_leaf(t, b_id)
    if a < 0 || b < 0 || a == b do return false
    t.nodes[a].surface_id, t.nodes[b].surface_id = t.nodes[b].surface_id, t.nodes[a].surface_id
    return true
}

// Swap focused leaf with the nearest leaf in the given direction.
tree_move_focused :: proc(t: ^Container_Tree, focused_id: u64, dir: Focus_Move, area: Usable_Area) -> bool {
    ids: [MAX_TREE_NODES]u64
    rects: [MAX_TREE_NODES]Rect
    n := tree_compute_bsp(t, area, ids[:], rects[:])
    target := focus_in_direction(ids[:n], rects[:n], focused_id, dir)
    if target == 0 || target == focused_id do return false
    return tree_swap_leaves(t, focused_id, target)
}

// Adjust the ratio of the nearest ancestor branch with matching split direction.
// Positive delta expands the focused leaf along that axis.
tree_resize_focused :: proc(t: ^Container_Tree, focused_id: u64, axis: Split_Dir, delta: f32) -> bool {
    leaf := tree_find_leaf(t, focused_id)
    if leaf < 0 do return false
    child := leaf
    p := t.nodes[leaf].parent
    for p >= 0 {
        br := &t.nodes[p]
        if br.dir == axis {
            if br.left == child {
                br.ratio = clamp_ratio(br.ratio + delta)
            } else {
                br.ratio = clamp_ratio(br.ratio - delta)
            }
            return true
        }
        child = p
        p = br.parent
    }
    return false
}

// For Layout_Edit mode: find nearest ancestor branch along axis and report its current ratio
// and which side of that branch the focused leaf occupies (-1 = left/top child, +1 = right/bottom child, 0 = none).
tree_focused_branch_info :: proc(t: ^Container_Tree, focused_id: u64, axis: Split_Dir) -> (branch_idx: i32, side: int) {
    leaf := tree_find_leaf(t, focused_id)
    if leaf < 0 do return -1, 0
    child := leaf
    p := t.nodes[leaf].parent
    for p >= 0 {
        br := &t.nodes[p]
        if br.dir == axis {
            return p, (br.left == child ? -1 : 1)
        }
        child = p
        p = br.parent
    }
    return -1, 0
}
