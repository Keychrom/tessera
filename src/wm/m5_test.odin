package wm

import "core:testing"

@(test)
test_grid_layout_geometry :: proc(t: ^testing.T) {
    area := Usable_Area{rect = Rect{0, 40, 1280, 680}, master_ratio = 0.58, gap = 8}
    ids := []u64{1, 2, 3, 4}
    out: [4]Rect
    compute_layout(ids, area, .Grid, out[:])
    // 2x2 grid inside 1280x680 with gap 8 -> each 636 x 336
    testing.expect(t, out[0].w == 636 && out[0].h == 336, "cell size")
    testing.expect(t, out[0].x == 0 && out[1].x == 644 && out[1].y == 40, "2x2 positions row0")
    testing.expect(t, out[2].x == 0 && out[2].y == 384 && out[3].x == 644, "2x2 positions row1")
}

@(test)
test_grid_layout_three_windows :: proc(t: ^testing.T) {
    area := Usable_Area{rect = Rect{0, 0, 1200, 600}, master_ratio = 0.58, gap = 0}
    ids := []u64{1, 2, 3}
    out: [3]Rect
    compute_layout(ids, area, .Grid, out[:])
    testing.expect(t, out[0].w == 600 && out[0].h == 300, "3-window grid uses 2x2 cells")
    testing.expect(t, out[1].x == 600 && out[1].y == 0, "second cell right")
    testing.expect(t, out[2].x == 0 && out[2].y == 300, "third cell bottom-left")
}

@(test)
test_m5_mode_bindings :: proc(t: ^testing.T) {
    testing.expect(t, resolve_mode_binding(XKB_KEY_v, .Normal, true, false) == .Toggle_Overview, "Alt+V enters overview")
    testing.expect(t, resolve_mode_binding(XKB_KEY_v, .Overview, true, false) == .Overview_Select, "Alt+V exits overview selecting")
    testing.expect(t, resolve_mode_binding(XKB_KEY_ESCAPE, .Overview, false, false) == .Overview_Cancel, "Esc cancels overview")
    testing.expect(t, resolve_mode_binding(XKB_KEY_j, .Overview, false, false) == .Focus_Down, "j moves overview selection")
    testing.expect(t, resolve_mode_binding(XKB_KEY_l, .Normal, true, false) == .Enter_Layout_Mode, "Alt+L enters layout edit")
    testing.expect(t, resolve_mode_binding(XKB_KEY_h, .Layout_Edit, false, false) == .Resize_H_Shrink, "h shrinks horizontal split in layout edit")
    testing.expect(t, resolve_mode_binding(XKB_KEY_ESCAPE, .Layout_Edit, false, false) == .Exit_Layout_Mode, "Esc exits layout edit")
    testing.expect(t, resolve_mode_binding(XKB_KEY_g, .Normal, true, false) == .Toggle_Grid, "Alt+G toggles grid")
}
