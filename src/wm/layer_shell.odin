package wm

/* wlr-layer-shell layout math (pure functions, unit tested). */

LAYER_BACKGROUND :: 0
LAYER_BOTTOM     :: 1
LAYER_TOP        :: 2
LAYER_OVERLAY    :: 3

ANCHOR_TOP    :: 1
ANCHOR_BOTTOM :: 2
ANCHOR_LEFT   :: 4
ANCHOR_RIGHT  :: 8

Layer_Spec :: struct {
    layer:          u32,
    width:          u32,   // requested size (0 = auto when opposite anchors present)
    height:         u32,
    anchor:         u32,
    exclusive_zone: i32,   // <=0 none, -1 ignore
    exclusive_edge: u32,   // 0 = deduce from anchor
    // margin order: top, right, bottom, left
    margin:         [4]i32,
}

Layer_Placement :: struct {
    rect:        Rect,     // suggested placement when size known
    excl_top:    i32,
    excl_bottom: i32,
    excl_left:   i32,
    excl_right:  i32,
}

layer_configure_size :: proc(spec: Layer_Spec, out_w, out_h: i32) -> (u32, u32) {
    cw := spec.width
    ch := spec.height
    has_l := (spec.anchor & ANCHOR_LEFT) != 0
    has_r := (spec.anchor & ANCHOR_RIGHT) != 0
    has_t := (spec.anchor & ANCHOR_TOP) != 0
    has_b := (spec.anchor & ANCHOR_BOTTOM) != 0
    if cw == 0 && has_l && has_r {
        rem := out_w - spec.margin[3] - spec.margin[1]
        if rem > 0 do cw = u32(rem)
    }
    if ch == 0 && has_t && has_b {
        rem := out_h - spec.margin[0] - spec.margin[2]
        if rem > 0 do ch = u32(rem)
    }
    return cw, ch
}

layer_exclusivity :: proc(spec: Layer_Spec) -> (et, eb, el, er: i32) {
    if spec.exclusive_zone <= 0 do return
    zone := spec.exclusive_zone
    edge := spec.exclusive_edge
    if edge == 0 {
        has_t := (spec.anchor & ANCHOR_TOP) != 0
        has_b := (spec.anchor & ANCHOR_BOTTOM) != 0
        has_l := (spec.anchor & ANCHOR_LEFT) != 0
        has_r := (spec.anchor & ANCHOR_RIGHT) != 0
        switch {
        case has_t && !has_b: edge = ANCHOR_TOP
        case has_b && !has_t: edge = ANCHOR_BOTTOM
        case has_l && !has_r: edge = ANCHOR_LEFT
        case has_r && !has_l: edge = ANCHOR_RIGHT
        case has_t:           edge = ANCHOR_TOP
        case has_l:           edge = ANCHOR_LEFT
        }
    }
    switch edge {
    case ANCHOR_TOP:    et = zone
    case ANCHOR_BOTTOM: eb = zone
    case ANCHOR_LEFT:   el = zone
    case ANCHOR_RIGHT:  er = zone
    }
    return
}

/* Compute placement for committed (actual_w, actual_h > 0) buffer size. */
compute_layer_rect :: proc(spec: Layer_Spec, out: Rect, actual_w, actual_h: i32) -> Layer_Placement {
    w := f32(actual_w)
    h := f32(actual_h)
    mt := f32(spec.margin[0])
    mr := f32(spec.margin[1])
    mb := f32(spec.margin[2])
    ml := f32(spec.margin[3])

    has_t := (spec.anchor & ANCHOR_TOP) != 0
    has_b := (spec.anchor & ANCHOR_BOTTOM) != 0
    has_l := (spec.anchor & ANCHOR_LEFT) != 0
    has_r := (spec.anchor & ANCHOR_RIGHT) != 0

    x: f32
    if has_l && has_r && spec.width == 0 {
        x = out.x + ml
        w = out.w - ml - mr
    } else if has_l {
        x = out.x + ml
    } else if has_r {
        x = out.x + out.w - mr - w
    } else {
        x = out.x + (out.w - w) * 0.5
    }

    y: f32
    if has_t && has_b && spec.height == 0 {
        y = out.y + mt
        h = out.h - mt - mb
    } else if has_t {
        y = out.y + mt
    } else if has_b {
        y = out.y + out.h - mb - h
    } else {
        y = out.y + (out.h - h) * 0.5
    }

    if w < 1 do w = 1
    if h < 1 do h = 1

    et, eb, el, er := layer_exclusivity(spec)
    return Layer_Placement{
        rect = Rect{x, y, w, h},
        excl_top = et,
        excl_bottom = eb,
        excl_left = el,
        excl_right = er,
    }
}

/* Shrink usable area by panel exclusive zones (keeps non-negative area). */
apply_exclusive_zones :: proc(base: Rect, placements: []Layer_Placement) -> Rect {
    top, bottom, left, right: i32
    for p in placements {
        if p.excl_top > top do top = p.excl_top
        if p.excl_bottom > bottom do bottom = p.excl_bottom
        if p.excl_left > left do left = p.excl_left
        if p.excl_right > right do right = p.excl_right
    }
    w := base.w - f32(left + right)
    h := base.h - f32(top + bottom)
    if w < 16 do w = 16
    if h < 16 do h = 16
    return Rect{base.x + f32(left), base.y + f32(top), w, h}
}
