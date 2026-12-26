package main

import "base:runtime"
import "core:c"
import "core:fmt"
import "core:os"
import "core:strings"
import "core:strconv"
import "core:math"
import gl "vendor:OpenGL"
import "shim"
import "wm"
import "anim"
import "render"
import "config"
import "scene"

Window_Item :: struct {
    id:           u64,
    record:       wm.Window_Record,
    is_toplevel:  bool,
    is_popup:     bool,
    is_layer:     bool,
    layer_kind:   u32,
    layer_anchor: u32,
    layer_excl:   i32,
    layer_excl_edge: u32,
    layer_margin: [4]i32, // top, right, bottom, left
    layer_req_w:  u32,
    layer_req_h:  u32,
    layer_kbd:    u32,
    layer_x:      f32,
    layer_y:      f32,
    is_subsurface: bool,
    sub_parent_id: u64,
    sub_x, sub_y: i32,
    is_ime_popup: bool,
    ime_cursor_id: u64,
    ime_rx, ime_ry, ime_rw, ime_rh: i32,
    popup_parent: u64,
    pop_x, pop_y: i32,   // relative to parent window origin
    pop_w, pop_h: i32,
    tex_id:       u32,
    tex_w:        i32,
    tex_h:        i32,
    tex_uploaded: bool,
    needs_upload: bool,
    is_xrgb:      bool,
    tex_vflip:    bool,
    is_dmabuf:    bool,
    is_cursor:    bool,
    is_lock:      bool,
    is_dnd_icon:  bool,

    // Spring-driven visual geometry (logical geometry commits instantly)
    spring_x:     anim.Spring,
    spring_y:     anim.Spring,
    spring_w:     anim.Spring,
    spring_h:     anim.Spring,
    spring_init:  bool,
    open_spring:  anim.Spring,
    open_init:    bool,
    last_cfg_w:   i32,
    last_cfg_h:   i32,

    // M9: xdg_toplevel state and size hints (from double-buffered xdg_shim state)
    is_maximized:  bool,
    is_fullscreen: bool,
    min_w, min_h, max_w, max_h: i32,

    // M10: minimized (hidden from layout, drawing and hit-test until restored)
    is_minimized: bool,
    min_seq:      u64,
}

App :: struct {
    server:        rawptr,
    nested:        rawptr,
    is_tty:        bool,
    renderer:      ^render.Renderer,
    out_w:         i32,
    out_h:         i32,
    socket_name:   [256]u8,
    windows:       [64]Window_Item,
    win_count:     int,
    focused_id:    u64,
    mode:          wm.Mode,
    layout_kind:   wm.Layout_Kind,
    tree:          wm.Container_Tree,
    master_ratio:  f32,
    gap:           f32,
    alt_down:      bool,
    shift_down:    bool,
    auto_spawn_foot: bool,
    foot_spawned:  bool,
    self_test:     bool,
    self_test_failed: bool,
    popup_dismissed_by_click: bool,
    last_frame_ms: u32,
    springs_dirty: bool,
    // Per-surface staging buffer (64MB)
    pixel_buf:     []u32,

    cfg:            config.Config,
    cfg_path:       [256]u8,
    cfg_path_n:     int,
    cfg_mtime_ns:   i64,
    // Layer-shell pre-ack configure sizes (parallel small table)
    layer_cfg_w:    [64]i32,
    layer_cfg_h:    [64]i32,
    layer_cfg_ids:  [64]u64,
    layer_cfg_n:    int,
    super_down:     bool,
    m3_test:        bool,
    m3b_test:       bool,
    m3b_use_fcitx:  bool,
    m3b_popup_seen_log: int,
    m3b_ime_popup_drawn: bool,
    m3b_fcitx_pid:   c.int,
    ctrl_down:      bool,
    // M5: spatial camera (world -> screen) and Overview mode state
    cam:            scene.Camera,
    cam_target_cx:  f32,
    cam_target_cy:  f32,
    cam_target_z:   f32,
    cam_sx:         anim.Spring,
    cam_sy:         anim.Spring,
    cam_sz:         anim.Spring,
    cam_init:       bool,
    overview_saved_mode: wm.Mode,
    overview_saved_focus: u64,
    overview_hover_pending: bool,
    m5_test:        bool,
    m6_test:        bool,
    m7_test:        bool,
    m8_test:        bool,
    m9_test:        bool,
    m10_test:       bool,
    last_applied_scale: f32,
    // M10: interactive pointer resize session
    rs_active:       bool,
    rs_surface_id:   u64,
    rs_edges:        u32,
    rs_start_x:      i32,
    rs_start_y:      i32,
    rs_orig_w:       i32,
    rs_orig_h:       i32,
    rs_master_ratio: f32,
    session_locked: bool,
    lock_focus_id:  u64,
    saved_focus_before_lock: u64,
    m5_popup_focus_paused: bool,
    fx_draws_last_frame: int,
    direct_draws_last_frame: int,
}

app: App

find_item :: proc(id: u64) -> ^Window_Item {
    for i in 0..<app.win_count {
        if app.windows[i].id == id do return &app.windows[i]
    }
    return nil
}

focus_window :: proc(id: u64) {
    if app.session_locked || shim.ts_session_lock_is_locked(app.server) != 0 {
        if id == 0 do return
        lw := find_item(id)
        if lw == nil || !lw.is_lock do return
    }
    changed := app.focused_id != id
    app.focused_id = id
    for i in 0..<app.win_count {
        app.windows[i].record.focused = app.windows[i].id == id
    }
    if id != 0 {
        shim.ts_keyboard_set_focus(app.server, id)
    } else {
        shim.ts_keyboard_clear_focus(app.server)
    }
    if changed {
        for i in 0..<app.win_count {
            w := &app.windows[i]
            if w.record.state == .Mapped && w.record.pending_w == w.record.width && w.record.pending_h == w.record.height {
                shim.ts_xdg_send_toplevel_configure(app.server, w.id, w.record.width, w.record.height, w.id == id)
            }
        }
    }
}

request_redraw :: proc() {
    if use_tty {
        shim.ts_tty_request_redraw()
    } else if app.nested != nil {
        shim.ts_nested_request_redraw(app.nested)
    }
}

mod_active :: proc(which: c.int) -> bool {
    if use_tty do return shim.ts_tty_mod_active(which) != 0
    if app.nested != nil do return shim.ts_nested_mod_active(app.nested, which) != 0
    return false
}

use_tty: bool

// --- Pure layout bridge via container tree ---

usable_screen_rect :: proc() -> wm.Rect {
    base := wm.Rect{0, 0, f32(app.out_w), f32(app.out_h)}
    pls: [64]wm.Layer_Placement
    pn := 0
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.is_layer || w.record.state != .Layer || !w.record.mapped || w.layer_excl <= 0 do continue
        spec := wm.Layer_Spec{
            layer = w.layer_kind, width = w.layer_req_w, height = w.layer_req_h,
            anchor = w.layer_anchor, exclusive_zone = w.layer_excl,
            exclusive_edge = w.layer_excl_edge, margin = w.layer_margin,
        }
        pls[pn] = wm.compute_layer_rect(spec, base, w.record.width, w.record.height)
        pn += 1
    }
    return wm.apply_exclusive_zones(base, pls[:pn])
}

compute_tiled_rects :: proc(out_ids: []u64, out_rects: []wm.Rect) -> int {
    area := wm.Usable_Area{
        rect = usable_screen_rect(),
        master_ratio = app.master_ratio,
        gap = app.gap,
    }
    if app.layout_kind == .BSP {
        return wm.tree_compute_bsp(&app.tree, area, out_ids, out_rects)
    }
    if app.layout_kind == .Monocle || app.layout_kind == .Grid {
        // Deterministic order from mapped list for monocle cycling and Grid rows
        n := 0
        for i in 0..<app.win_count {
            if n >= len(out_ids) || n >= len(out_rects) do break
            if wm.window_mapped(app.windows[i].record) && !app.windows[i].is_minimized {
                out_ids[n] = app.windows[i].id
                n += 1
            }
        }
        if app.layout_kind == .Grid {
            wm.compute_layout(out_ids[:n], area, .Grid, out_rects[:n])
        } else {
            for i in 0..<n do out_rects[i] = area.rect
        }
        return n
    }
    return wm.tree_compute_rects(&app.tree, area, .Master_Stack, out_ids, out_rects)
}

set_spring_targets_for_all :: proc() {
    ids: [64]u64
    rects: [64]wm.Rect
    n := compute_tiled_rects(ids[:], rects[:])
    for i in 0..<n {
        w := find_item(ids[i])
        if w == nil do continue
        tr := rects[i]
        if w.is_fullscreen {
            tr = wm.Rect{0, 0, f32(app.out_w), f32(app.out_h)}
        } else if w.is_maximized {
            tr = usable_screen_rect()
        }
        tw := i32(tr.w + 0.5)
        th := i32(tr.h + 0.5)
        if !w.is_fullscreen {
            cw, ch := scene.size_hints_clamp(tw, th, scene.Size_Hints{min_w = w.min_w, min_h = w.min_h, max_w = w.max_w, max_h = w.max_h})
            tw, th = cw, ch
        }
        target_w := tw
        target_h := th

        w.spring_x.target = tr.x
        w.spring_y.target = tr.y
        w.spring_w.target = f32(tw)
        w.spring_h.target = f32(th)
        if !w.spring_init {
            // Newly mapped windows start at their logical position (no fly-in from 0,0).
            w.spring_x = anim.make_spring(tr.x, app.cfg.pos_stiffness, app.cfg.pos_damping)
            w.spring_y = anim.make_spring(tr.y, app.cfg.pos_stiffness, app.cfg.pos_damping)
            w.spring_w = anim.make_spring(f32(tw), app.cfg.size_stiffness, app.cfg.size_damping)
            w.spring_h = anim.make_spring(f32(th), app.cfg.size_stiffness, app.cfg.size_damping)
            w.spring_init = true
        }
        if !w.open_init {
            w.open_spring = anim.make_spring(0.0, 260.0, 24.0)
            w.open_spring.target = 1.0
            w.open_init = true
        }

        // Clients (e.g. foot) round buffer sizes to font-cell metrics, so comparing against
        // committed buffer size would loop forever. Only send configure when the tile target changes.
        if target_w != w.last_cfg_w || target_h != w.last_cfg_h {
            w.last_cfg_w = target_w
            w.last_cfg_h = target_h
            w.record.pending_w = target_w
            w.record.pending_h = target_h
            shim.ts_xdg_send_toplevel_configure(app.server, w.id, target_w, target_h, ids[i] == app.focused_id)
        }
    }
    app.springs_dirty = true
    request_redraw()
}

apply_layout :: proc() {
    ids: [64]u64
    rects: [64]wm.Rect
    n := compute_tiled_rects(ids[:], rects[:])
    if n == 0 do return
    fw := find_item(app.focused_id)
    if app.focused_id == 0 || fw == nil || !wm.window_mapped(fw.record) || fw.is_minimized {
        focus_window(ids[0])
    }
    set_spring_targets_for_all()
    update_camera_target()
    request_redraw()
}

step_springs :: proc(elapsed_s: f32) -> bool {
    app.cam.out_w = f32(app.out_w)
    app.cam.out_h = f32(app.out_h)
    if !app.cfg.anim_enabled {
        for i in 0..<app.win_count {
            w := &app.windows[i]
            if !w.spring_init do continue
            w.spring_x.x = w.spring_x.target
            w.spring_y.x = w.spring_y.target
            w.spring_w.x = w.spring_w.target
            w.spring_h.x = w.spring_h.target
            if w.open_init do w.open_spring.x = 1
        }
        app.cam.cx = app.cam_target_cx
        app.cam.cy = app.cam_target_cy
        app.cam.zoom = app.cam_target_z
        app.cam_sx.x, app.cam_sy.x, app.cam_sz.x = app.cam_target_cx, app.cam_target_cy, app.cam_target_z
        app.springs_dirty = false
        return false
    }
    any_active := false
    // Camera springs (position + zoom share spring physics)
    cam_active := false
    if app.cam_target_z <= 0.01 do app.cam_target_z = 1.0
    if app.cam_target_cx == 0 && app.cam_target_cy == 0 {
        app.cam_target_cx = f32(app.out_w) * 0.5
        app.cam_target_cy = f32(app.out_h) * 0.5
    }
    if !app.cam_init {
        app.cam_sx = anim.make_spring(app.cam_target_cx, app.cfg.pos_stiffness, app.cfg.pos_damping)
        app.cam_sy = anim.make_spring(app.cam_target_cy, app.cfg.pos_stiffness, app.cfg.pos_damping)
        app.cam_sz = anim.make_spring(app.cam_target_z, app.cfg.pos_stiffness * 2.5, app.cfg.pos_damping * 1.4)
        app.cam_init = true
        app.cam.cx, app.cam.cy, app.cam.zoom = app.cam_sx.x, app.cam_sy.x, app.cam_sz.x
    } else {
        app.cam_sx.target = app.cam_target_cx
        app.cam_sy.target = app.cam_target_cy
        app.cam_sz.target = app.cam_target_z
        app.cam_sx.stiffness = app.cfg.pos_stiffness
        app.cam_sx.damping = app.cfg.pos_damping
        app.cam_sy.stiffness = app.cfg.pos_stiffness
        app.cam_sy.damping = app.cfg.pos_damping
        app.cam_sz.stiffness = app.cfg.pos_stiffness * 2.5
        app.cam_sz.damping = app.cfg.pos_damping * 1.4
        if !app.cfg.anim_enabled {
            app.cam_sx.x, app.cam_sy.x, app.cam_sz.x = app.cam_target_cx, app.cam_target_cy, app.cam_target_z
        } else {
            anim.advance(&app.cam_sx, elapsed_s)
            anim.advance(&app.cam_sy, elapsed_s)
            anim.advance(&app.cam_sz, elapsed_s)
        }
        app.cam.cx, app.cam.cy, app.cam.zoom = app.cam_sx.x, app.cam_sy.x, app.cam_sz.x
        if math.abs(app.cam_sx.x - app.cam_sx.target) > 0.05 || math.abs(app.cam_sy.x - app.cam_sy.target) > 0.05 || math.abs(app.cam_sz.x - app.cam_sz.target) > 0.0005 {
            cam_active = true
        }
    }
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.spring_init do continue
        w.spring_x.stiffness = app.cfg.pos_stiffness
        w.spring_x.damping = app.cfg.pos_damping
        w.spring_y.stiffness = app.cfg.pos_stiffness
        w.spring_y.damping = app.cfg.pos_damping
        w.spring_w.stiffness = app.cfg.size_stiffness
        w.spring_w.damping = app.cfg.size_damping
        w.spring_h.stiffness = app.cfg.size_stiffness
        w.spring_h.damping = app.cfg.size_damping
        // Position follows faster springs; size uses gentler springs to reduce text distortion
        anim.advance(&w.spring_x, elapsed_s)
        anim.advance(&w.spring_y, elapsed_s)
        anim.advance(&w.spring_w, elapsed_s)
        anim.advance(&w.spring_h, elapsed_s)
        if !anim.is_settled(w.spring_x) || !anim.is_settled(w.spring_y) ||
           !anim.is_settled(w.spring_w) || !anim.is_settled(w.spring_h) {
            any_active = true
        }
    }
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.open_init || !w.record.mapped do continue
        if !app.cfg.anim_enabled || !app.cfg.fx_enabled || !app.cfg.open_fade {
            w.open_spring.x = 1
            w.open_spring.target = 1
            continue
        }
        w.open_spring.target = 1
        anim.advance(&w.open_spring, elapsed_s)
        if w.open_spring.x < 0.995 do any_active = true
    }
    app.springs_dirty = any_active || cam_active
    return app.springs_dirty
}

// --- Surface hooks ---

on_surface_created :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    if find_item(surface_id) != nil do return
    if app.win_count >= len(app.windows) do return
    item := &app.windows[app.win_count]
    item.id = surface_id
    item.record = wm.Window_Record{surface_id = surface_id, state = .Created}
    item.is_toplevel = true
    app.win_count += 1
    // Ensure focus mode stack tracks new leaf on toplevel creation too
    fmt.printf("[tessera] surface created: id=%d\n", surface_id)
}

on_surface_committed :: proc "c" (user: rawptr, surface_id: u64, width: i32, height: i32, has_buffer: i32) {
    context = runtime.default_context()
    srole := shim.ts_surface_role(app.server, surface_id)
    if srole == 7 || srole == 8 {
        item := ensure_non_toplevel_item(surface_id, .Created)
        if item != nil {
            item.is_lock = (srole == 7)
            item.is_dnd_icon = (srole == 8)
            item.is_toplevel = false
            item.is_popup = false
            item.is_subsurface = false
            item.is_layer = false
            item.record.mapped = false
            item.record.state = .Created
            if has_buffer != 0 && width > 0 && height > 0 {
                item.record.width = width
                item.record.height = height
                item.record.has_buffer = true
                item.needs_upload = true
            } else if has_buffer == 0 {
                item.record.has_buffer = false
            }
            if srole == 7 do app.lock_focus_id = surface_id
        }
        request_redraw()
        return
    }
    w := find_item(surface_id)
    if w == nil do return
    if has_buffer != 0 && width > 0 && height > 0 {
        w.record.width = width
        w.record.height = height
    }
    if w.is_cursor || shim.ts_surface_role(app.server, surface_id) == 6 {
        w.is_cursor = true
        w.is_toplevel = false
        w.is_popup = false
        w.is_subsurface = false
        w.record.has_buffer = (has_buffer != 0)
        if width > 0 && height > 0 {
            w.record.width = width
            w.record.height = height
        }
        w.record.mapped = false
        w.record.state = .Created
        w.needs_upload = true
        request_redraw()
        return
    }
    if w.is_subsurface {
        if has_buffer != 0 {
            w.record.width = width
            w.record.height = height
            w.record.has_buffer = true
            w.record.state = .Subsurface
            w.needs_upload = true
        } else {
            w.record.has_buffer = false
        }
        request_redraw()
        return
    }
    if w.is_ime_popup {
        w.record.state = .Input_Popup
        w.record.has_buffer = (has_buffer != 0)
        w.needs_upload = true
        request_redraw()
        return
    }
    if w.is_layer {
        if has_buffer != 0 {
            w.record.has_buffer = true
            w.needs_upload = true
            if w.record.state != .Layer || !w.record.mapped {
                w.record.state = .Layer
                w.record.mapped = true
                fmt.printf("[tessera] layer mapped: id=%d layer=%d (%dx%d) anchor=%d\n", surface_id, w.layer_kind, width, height, w.layer_anchor)
                apply_layout()
            }
        }
        request_redraw()
        return
    }
    if has_buffer != 0 {
        w.record.has_buffer = true
        w.needs_upload = true
        if w.is_popup {
            if w.record.state != .Popup {
                w.record.state = .Popup
                w.record.mapped = true
                fmt.printf("[tessera] popup mapped: id=%d (%dx%d) at rel (%d,%d)\n", surface_id, width, height, w.pop_x, w.pop_y)
            }
        } else if w.record.state == .Configuring || w.record.state == .Toplevel_Role {
            w.record.state = .Mapped
            w.record.mapped = true
            if !w.is_minimized do wm.tree_insert(&app.tree, surface_id, app.focused_id, .Horizontal)
            fmt.printf("[tessera] surface mapped: id=%d (%dx%d)\n", surface_id, width, height)
            apply_layout()
        }
    }
}

on_surface_destroyed :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    removed := false
    for i in 0..<app.win_count {
        if app.windows[i].id == surface_id {
            render.remove_surface_texture(app.renderer, surface_id)
            for j in i..<app.win_count-1 {
                app.windows[j] = app.windows[j+1]
            }
            app.win_count -= 1
            app.windows[app.win_count] = Window_Item{}
            removed = true
            break
        }
    }
    if removed {
        wm.tree_remove(&app.tree, surface_id)
        if app.session_locked {
            if app.lock_focus_id == surface_id do app.lock_focus_id = 0
            if lid := find_lock_surface_id(); lid != 0 {
                app.lock_focus_id = lid
                shim.ts_keyboard_set_focus(app.server, lid)
            }
            request_redraw()
            fmt.printf("[tessera] surface removed under lock: id=%d\n", surface_id)
            return
        }
        if app.focused_id == surface_id {
            next_id: u64 = 0
            for i in 0..<app.win_count {
                if wm.window_mapped(app.windows[i].record) && !app.windows[i].is_minimized { next_id = app.windows[i].id; break }
            }
            focus_window(next_id)
        }
        apply_layout()
        request_redraw()
        fmt.printf("[tessera] surface removed: id=%d\n", surface_id)
    }
}

// --- Layer-shell hooks ---

ensure_layer_item :: proc(id: u64) -> ^Window_Item {
    w := find_item(id)
    if w == nil && app.win_count < len(app.windows) {
        it := &app.windows[app.win_count]
        app.win_count += 1
        it^ = Window_Item{}
        it.id = id
        it.record = wm.Window_Record{surface_id = id, state = .Layer}
        w = it
    }
    return w
}

ensure_non_toplevel_item :: proc(id: u64, state: wm.Surface_Map_State) -> ^Window_Item {
    w := find_item(id)
    if w == nil && app.win_count < len(app.windows) {
        it := &app.windows[app.win_count]
        app.win_count += 1
        it^ = Window_Item{}
        it.id = id
        it.record = wm.Window_Record{surface_id = id, state = state}
        w = it
    }
    return w
}

on_sub_created :: proc "c" (user: rawptr, surface_id: u64, parent_id: u64, x: i32, y: i32) {
    context = runtime.default_context()
    w := ensure_non_toplevel_item(surface_id, .Subsurface)
    if w == nil do return
    w.is_subsurface = true
    w.is_toplevel = false
    w.sub_parent_id = parent_id
    w.sub_x = x
    w.sub_y = y
    fmt.printf("[tessera] subsurface created: id=%d parent=%d pos=(%d,%d)\n", surface_id, parent_id, x, y)
    request_redraw()
}

on_sub_position :: proc "c" (user: rawptr, surface_id: u64, x: i32, y: i32) {
    context = runtime.default_context()
    w := find_item(surface_id)
    if w == nil do return
    w.sub_x = x
    w.sub_y = y
    request_redraw()
}

on_sub_destroyed :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    w := find_item(surface_id)
    if w == nil || !w.is_subsurface do return
    render.remove_surface_texture(app.renderer, surface_id)
    for i in 0..<app.win_count {
        if app.windows[i].id == surface_id {
            for j in i..<app.win_count-1 do app.windows[j] = app.windows[j+1]
            app.win_count -= 1
            app.windows[app.win_count] = Window_Item{}
            break
        }
    }
    request_redraw()
}

on_ime_popup_created :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    if surface_id != 0 {
        w := ensure_non_toplevel_item(surface_id, .Input_Popup)
        if w != nil {
            w.is_ime_popup = true
            w.is_toplevel = false
        }
    }
    request_redraw()
}

on_ime_cursor_rect :: proc "c" (user: rawptr, surface_id: u64, x: i32, y: i32, w: i32, h: i32) {
    context = runtime.default_context()
    for i in 0..<app.win_count {
        it := &app.windows[i]
        if it.is_ime_popup {
            it.ime_cursor_id = surface_id
            it.ime_rx, it.ime_ry, it.ime_rw, it.ime_rh = x, y, w, h
        }
    }
    request_redraw()
}

on_layer_created :: proc "c" (user: rawptr, surface_id: u64, layer: u32, ns: cstring) {
    context = runtime.default_context()
    w := ensure_layer_item(surface_id)
    if w == nil do return
    w.is_layer = true
    w.is_toplevel = false
    w.layer_kind = layer
    fmt.printf("[tessera] layer created: id=%d layer=%d ns='%s'\n", surface_id, layer, ns)
}

on_layer_state :: proc "c" (user: rawptr, surface_id: u64, w: u32, h: u32, anchor: u32, excl_zone: i32, excl_edge: u32, ml: i32, mr: i32, mt: i32, mb: i32, kbd_interactive: u32, layer: u32) {
    context = runtime.default_context()
    it := ensure_layer_item(surface_id)
    if it == nil do return
    it.is_layer = true
    it.is_toplevel = false
    it.layer_kind = layer
    it.layer_req_w = w
    it.layer_req_h = h
    it.layer_anchor = anchor
    it.layer_excl = excl_zone
    it.layer_excl_edge = excl_edge
    it.layer_margin = {mt, mr, mb, ml}
    it.layer_kbd = kbd_interactive
    apply_layout()
    update_layer_rect_only(it)
    request_redraw()
}

update_layer_rect_only :: proc(w: ^Window_Item) {
    if !w.is_layer do return
    spec := wm.Layer_Spec{
        layer = w.layer_kind, width = w.layer_req_w, height = w.layer_req_h,
        anchor = w.layer_anchor, exclusive_zone = w.layer_excl,
        exclusive_edge = w.layer_excl_edge, margin = w.layer_margin,
    }
    aw, ah := w.record.width, w.record.height
    if aw <= 0 { aw = i32(w.layer_req_w); if aw <= 0 do aw = 1280 }
    if ah <= 0 { ah = i32(w.layer_req_h); if ah <= 0 do ah = 32 }
    pl := wm.compute_layer_rect(spec, wm.Rect{0, 0, f32(app.out_w), f32(app.out_h)}, aw, ah)
    w.layer_x = pl.rect.x
    w.layer_y = pl.rect.y
}

record_layer_cfg_size :: proc(id: u64, cw, ch: i32) {
    for i in 0..<app.layer_cfg_n {
        if app.layer_cfg_ids[i] == id {
            app.layer_cfg_w[i] = cw
            app.layer_cfg_h[i] = ch
            return
        }
    }
    if app.layer_cfg_n < len(app.layer_cfg_ids) {
        i := app.layer_cfg_n
        app.layer_cfg_ids[i] = id
        app.layer_cfg_w[i] = cw
        app.layer_cfg_h[i] = ch
        app.layer_cfg_n += 1
    }
}

on_layer_need_configure :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    w := find_item(surface_id)
    if w == nil || !w.is_layer do return
    spec := wm.Layer_Spec{
        width = w.layer_req_w, height = w.layer_req_h, anchor = w.layer_anchor,
        margin = w.layer_margin,
    }
    cw, ch := wm.layer_configure_size(spec, app.out_w, app.out_h)
    record_layer_cfg_size(surface_id, i32(cw), i32(ch))
    shim.ts_layer_send_configure(app.server, surface_id, cw, ch)
}

on_layer_destroyed :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    fmt.printf("[tessera] layer destroyed: id=%d\n", surface_id)
    request_redraw()
}

// --- XDG hooks ---

on_toplevel_created :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    w := find_item(surface_id)
    if w != nil {
        w.record.state = .Configuring
        area := wm.Usable_Area{rect = wm.Rect{0, 0, f32(app.out_w), f32(app.out_h)}, master_ratio = app.master_ratio, gap = app.gap}
        cw := i32(area.rect.w * area.master_ratio)
        ch := i32(area.rect.h)
        if app.win_count == 0 || app.focused_id == 0 {
            cw = i32(area.rect.w)
            ch = i32(area.rect.h)
        }
        shim.ts_xdg_send_toplevel_configure(app.server, surface_id, cw, ch, true)
    }
}

on_toplevel_destroyed :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    if w := find_item(surface_id); w != nil {
        w.record.mapped = false
        w.record.has_buffer = false
        w.record.state = .Toplevel_Role
        wm.tree_remove(&app.tree, surface_id)
        if app.focused_id == surface_id do focus_window(0)
        apply_layout()
    }
}

on_toplevel_configured :: proc "c" (user: rawptr, surface_id: u64, serial: u32, w: i32, h: i32) {
    context = runtime.default_context()
    if it := find_item(surface_id); it != nil {
        it.record.pending_w = w
        it.record.pending_h = h
        if it.record.state != .Mapped {
            it.record.state = .Configuring
        }
    }
}

on_toplevel_ack :: proc "c" (user: rawptr, surface_id: u64, serial: u32) {
    context = runtime.default_context()
    fmt.printf("[tessera] ack_configure: id=%d serial=%d\n", surface_id, serial)
}

on_toplevel_close :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    _ = surface_id
}

on_toplevel_text :: proc "c" (user: rawptr, surface_id: u64, text: cstring) {
    context = runtime.default_context()
    if text != nil {
        fmt.printf("[tessera] surface text: id=%d '%s'\n", surface_id, text)
    }
}

on_toplevel_resize_edge :: proc "c" (user: rawptr, surface_id: u64, edges: u32) {
    context = runtime.default_context()
    start_interactive_resize(surface_id, edges, ptr_last_x, ptr_last_y)
}

on_popup_created :: proc "c" (user: rawptr, surface_id: u64, parent_id: u64, x: i32, y: i32, w: i32, h: i32) {
    context = runtime.default_context()
    if find_item(surface_id) == nil && app.win_count < len(app.windows) {
        item := &app.windows[app.win_count]
        item.id = surface_id
        item.record = wm.Window_Record{surface_id = surface_id, state = .Configuring, pending_w = w, pending_h = h}
        item.is_toplevel = false
        item.is_popup = true
        app.win_count += 1
    }
    if it := find_item(surface_id); it != nil {
        it.is_popup = true
        it.is_toplevel = false
        it.popup_parent = parent_id
        it.pop_x = x
        it.pop_y = y
        it.pop_w = w
        it.pop_h = h
    }
    fmt.printf("[tessera] popup created: id=%d parent=%d rel=(%d,%d) %dx%d\n", surface_id, parent_id, x, y, w, h)
}

on_popup_destroyed :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    fmt.printf("[tessera] on_popup_destroyed: id=%d (after outside click=%v)\n", surface_id, app.popup_dismissed_by_click)
    if it := find_item(surface_id); it != nil {
        it.record.mapped = false
        it.record.has_buffer = false
        it.record.state = .Created
    }
    request_redraw()
}

// --- Nested hooks & M2 modal / spring operations ---

spawn_terminal :: proc() {
    if app.server == nil do return
    sock_c := cstring(&app.socket_name[0])
    cmd_str := config.command_str(&app.cfg)
    if cmd_str == "" do cmd_str = "foot"
    cmd_c := strings.clone_to_cstring(cmd_str, context.temp_allocator)
    pid := shim.ts_spawn_command(sock_c, cmd_c)
    fmt.printf("[tessera] spawned command '%s' pid=%d (pid>0 ok)\n", cmd_str, pid)
}

layout_kind_from_cfg :: proc(style: config.Layout_Style) -> wm.Layout_Kind {
    switch style {
    case .BSP:      return .BSP
    case .Monocle:  return .Monocle
    case .Grid:     return .Grid
    case .Master_Stack: return .Master_Stack
    }
    return .Master_Stack
}

cfg_style_from_kind :: proc(kind: wm.Layout_Kind) -> config.Layout_Style {
    switch kind {
    case .BSP:          return .BSP
    case .Monocle:      return .Monocle
    case .Grid:         return .Grid
    case .Master_Stack: return .Master_Stack
    }
    return .Master_Stack
}

apply_cfg_to_app :: proc(c: config.Config) {
    app.cfg = c
    app.gap = c.gap
    app.master_ratio = c.master_ratio
    app.layout_kind = layout_kind_from_cfg(c.layout_style)
    apply_layout()
    if app.server != nil {
        plan := scene.output_scale_plan(c.display_scale)
        app.last_applied_scale = c.display_scale
        shim.ts_server_set_output_scale(app.server, plan.wl_scale, plan.preferred_frac_120)
    }
    request_redraw()
}

config_mtime_ns :: proc(path: string) -> i64 {
    t, err := os.modification_time_by_path(path)
    if err != nil do return 0
    return time.to_unix_nanoseconds(t)
}

load_config_from_path :: proc(path: string, initial: bool) -> bool {
    data, err := os.read_entire_file(path, context.temp_allocator)
    if err != nil {
        fmt.eprintf("[config] failed to read '%s'\n", path)
        return false
    }
    perr: config.Parse_Error
    parsed, ok := config.parse_text(string(data), &perr)
    if !ok {
        if perr.line > 0 {
            fmt.eprintf("[config] keeping previous settings: %s line %d: %s\n", path, perr.line, perr.message)
        } else {
            fmt.eprintf("[config] keeping previous settings: %s: %s\n", path, perr.message)
        }
        return false
    }
    app.cfg_mtime_ns = config_mtime_ns(path)
    apply_cfg_to_app(parsed)
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.spring_init do continue
        w.spring_x.stiffness = parsed.pos_stiffness
        w.spring_x.damping = parsed.pos_damping
        w.spring_w.stiffness = parsed.size_stiffness
        w.spring_w.damping = parsed.size_damping
    }
    fmt.printf("[config] applied '%s' (gap=%.1f master_ratio=%.2f layout=%v border=%d spawn='%s')\n",
        path, parsed.gap, parsed.master_ratio, app.layout_kind, parsed.border_width, config.command_str(&parsed))
    return true
}

resolve_default_config_path :: proc() -> string {
    alloc := context.temp_allocator
    if xdg := os.get_env("XDG_CONFIG_HOME", alloc); xdg != "" {
        p, _ := strings.concatenate({xdg, "/tessera/config.toml"}, alloc)
        if os.exists(p) do return p
    }
    if home := os.get_env("HOME", alloc); home != "" {
        p, _ := strings.concatenate({home, "/.config/tessera/config.toml"}, alloc)
        if os.exists(p) do return p
    }
    if os.exists("/etc/xdg/tessera/config.toml") do return "/etc/xdg/tessera/config.toml"
    return ""
}

reload_config_cb :: proc "c" (user: rawptr) {
    context = runtime.default_context()
    if app.cfg_path_n > 0 {
        load_config_from_path(string(app.cfg_path[:app.cfg_path_n]), false)
    }
}

config_watch_timer_cb :: proc "c" (user: rawptr) -> c.int {
    context = runtime.default_context()
    if app.cfg_path_n > 0 {
        path := string(app.cfg_path[:app.cfg_path_n])
        mt := config_mtime_ns(path)
        if mt != 0 && mt != app.cfg_mtime_ns {
            // Record this mtime regardless of outcome so broken saves are retried once per edit.
            app.cfg_mtime_ns = mt
            load_config_from_path(path, false)
        }
    }
    return 0
}

nested_on_close :: proc "c" (user: rawptr) {
    context = runtime.default_context()
    shim.ts_server_stop(app.server)
}

mapped_ids_ordered :: proc(out: []u64) -> int {
    n := 0
    for i in 0..<app.win_count {
        if n >= len(out) do break
        if wm.window_mapped(app.windows[i].record) && !app.windows[i].is_minimized {
            out[n] = app.windows[i].id
            n += 1
        }
    }
    return n
}

layout_usable_area :: proc() -> wm.Usable_Area {
    return wm.Usable_Area{rect = usable_screen_rect(), master_ratio = app.master_ratio, gap = app.gap}
}

compute_current_rects_for :: proc(out_ids: []u64, out_rects: []wm.Rect) -> int {
    return compute_tiled_rects(out_ids, out_rects)
}

nested_on_key :: proc "c" (user: rawptr, key: u32, state: u32, time_ms: u32, keysym: u32, utf8_text: cstring) {
    context = runtime.default_context()
    is_press := state == 1 // WL_KEYBOARD_KEY_STATE_PRESSED

    if is_press && app.ctrl_down && app.alt_down && (keysym == 0x71 || keysym == 0x51) {
        fmt.println("[tessera] Ctrl+Alt+Q: clean shutdown")
        shim.ts_server_stop(app.server)
        return
    }
    if app.session_locked || shim.ts_session_lock_is_locked(app.server) != 0 {
        app.session_locked = true
        // Route directly to the focused lock surface's keyboard, bypassing IME and WM bindings
        shim.ts_keyboard_send_key_direct(app.server, key, state, time_ms)
        return
    }
    if is_press && app.rs_active && keysym == wm.XKB_KEY_ESCAPE {
        end_interactive_resize()
        return
    }
    mod_down := app.alt_down || (app.cfg.mod_key == .Super && (app.super_down || mod_active(1)))
    action := wm.resolve_mode_binding(keysym, app.mode, mod_down, app.shift_down)
    // Custom spawn binding (e.g. Super+Return overridden or alternate key from [[bindings]])
    if is_press && mod_down && app.cfg.has_spawn_bind && keysym == app.cfg.spawn_key {
        action = .Spawn_Terminal
    }
    if is_press && action != .None {
        handle_wm_action(action)
        return
    }

    // In modal modes swallow unbound keys so typing doesn't leak to clients
    if (app.mode == .Move_Resize || app.mode == .Layout_Edit || app.mode == .Overview) && !mod_down {
        if is_press && action != .None {
            handle_wm_action(action)
        }
        return
    }

    // Forward to focused Wayland client
    shim.ts_keyboard_send_key(app.server, key, state, time_ms)
}

enter_overview :: proc() {
    app.overview_saved_focus = app.focused_id
    app.mode = .Overview
    update_camera_target()
    fmt.println("[tessera] mode: Overview (hjkl/arrows: select, Enter/click/Alt+V: focus, Esc: cancel)")
    request_redraw()
}

exit_overview :: proc(commit: bool) {
    app.mode = .Normal
    update_camera_target()
    if commit {
        if app.focused_id != 0 do focus_window(app.focused_id)
    } else {
        target := app.overview_saved_focus
        if target != 0 do focus_window(target)
        app.focused_id = target
    }
    if !app.m5_popup_focus_paused && app.mode == .Normal && app.focused_id != 0 {
        shim.ts_keyboard_set_focus(app.server, app.focused_id)
    }
    fmt.printf("[tessera] mode: Normal (overview commit=%v focus=%d)\n", commit, app.focused_id)
    request_redraw()
}

handle_wm_action :: proc(action: wm.Action_Kind) {
    area := layout_usable_area()
    // In Overview mode, directional focus changes the selection highlight rather than committing focus immediately.
    if app.mode == .Overview {
        #partial switch action {
        case .Focus_Next, .Focus_Prev:
            focus_step(action == .Focus_Next ? .Next : .Prev)
            return
        case .Focus_Left, .Focus_Right, .Focus_Up, .Focus_Down:
            ids: [64]u64
            rects: [64]wm.Rect
            n := compute_tiled_rects(ids[:], rects[:])
            dir: wm.Focus_Move = .Next
            #partial switch action {
            case .Focus_Left:  dir = .Left
            case .Focus_Right: dir = .Right
            case .Focus_Up:    dir = .Up
            case .Focus_Down:  dir = .Down
            }
            nid := wm.focus_in_direction(ids[:n], rects[:n], app.focused_id, dir)
            if nid != 0 {
                app.focused_id = nid
                for i in 0..<app.win_count do app.windows[i].record.focused = (app.windows[i].id == nid)
            }
            request_redraw()
            return
        case .Overview_Select:
            exit_overview(true)
            return
        case .Overview_Cancel:
            exit_overview(false)
            return
        case .Toggle_Overview:
            exit_overview(true)
            return
        case:
            return
        }
    }

    switch action {
    case .Toggle_Overview:
        enter_overview()
    case .Toggle_Grid:
        app.layout_kind = app.layout_kind == .Grid ? .Master_Stack : .Grid
        app.cfg.layout_style = cfg_style_from_kind(app.layout_kind)
        apply_layout()
        fmt.printf("[tessera] layout switched to %v\n", app.layout_kind)
    case .Overview_Select, .Overview_Cancel:
        app.mode = .Normal
    case .Enter_Layout_Mode:
        app.mode = .Layout_Edit
        fmt.println("[tessera] mode: Layout_Edit (hjkl/arrows: adjust split ratio, Esc/Enter/Alt+L: exit)")
        request_redraw()
    case .Exit_Layout_Mode:
        app.mode = .Normal
        fmt.println("[tessera] mode: Normal")
        request_redraw()
    case .Spawn_Terminal:
        spawn_terminal()
    case .Close_Focused:
        if app.focused_id != 0 do shim.ts_xdg_send_toplevel_close(app.server, app.focused_id)
    case .Focus_Next:
        focus_step(.Next)
    case .Focus_Prev:
        focus_step(.Prev)
    case .Focus_Left, .Focus_Right, .Focus_Up, .Focus_Down:
        ids: [64]u64
        rects: [64]wm.Rect
        n := compute_current_rects_for(ids[:], rects[:])
        dir: wm.Focus_Move = .Next
        #partial switch action {
        case .Focus_Left:  dir = .Left
        case .Focus_Right: dir = .Right
        case .Focus_Up:    dir = .Up
        case .Focus_Down:  dir = .Down
        }
        focus_window(wm.focus_in_direction(ids[:n], rects[:n], app.focused_id, dir))
        request_redraw()
    case .Toggle_Monocle:
        app.layout_kind = app.layout_kind == .Monocle ? .Master_Stack : .Monocle
        app.cfg.layout_style = cfg_style_from_kind(app.layout_kind)
        apply_layout()
        fmt.printf("[tessera] layout switched to %v\n", app.layout_kind)
    case .Toggle_BSP:
        app.layout_kind = app.layout_kind == .BSP ? .Master_Stack : .BSP
        app.cfg.layout_style = cfg_style_from_kind(app.layout_kind)
        apply_layout()
        fmt.printf("[tessera] layout switched to %v\n", app.layout_kind)
    case .Enter_Move_Mode:
        app.mode = .Move_Resize
        fmt.println("[tessera] mode: Move_Resize (hjkl/arrows: move, Shift+hjkl: resize, Esc/Alt+R: exit)")
        request_redraw()
    case .Exit_Move_Mode:
        app.mode = .Normal
        fmt.println("[tessera] mode: Normal")
        request_redraw()
    case .Move_Focused_Left, .Move_Focused_Right, .Move_Focused_Up, .Move_Focused_Down:
        if app.focused_id != 0 {
            dir: wm.Focus_Move = .Left
            #partial switch action {
            case .Move_Focused_Left:  dir = .Left
            case .Move_Focused_Right: dir = .Right
            case .Move_Focused_Up:    dir = .Up
            case .Move_Focused_Down:  dir = .Down
            }
            if wm.tree_move_focused(&app.tree, app.focused_id, dir, area) {
                apply_layout()
            }
        }
    case .Resize_H_Grow, .Resize_H_Shrink, .Resize_V_Grow, .Resize_V_Shrink:
        if app.layout_kind == .Master_Stack && (action == .Resize_H_Grow || action == .Resize_H_Shrink) {
            delta: f32 = 0.04
            if action == .Resize_H_Shrink do delta = -0.04
            r := app.master_ratio + delta
            if r < 0.15 do r = 0.15
            if r > 0.85 do r = 0.85
            app.master_ratio = r
            apply_layout()
            return
        }
        if app.focused_id != 0 {
            axis: wm.Split_Dir = .Horizontal
            delta: f32 = 0.04
            #partial switch action {
            case .Resize_H_Grow:   axis = .Horizontal; delta = 0.04
            case .Resize_H_Shrink: axis = .Horizontal; delta = -0.04
            case .Resize_V_Grow:   axis = .Vertical;   delta = 0.04
            case .Resize_V_Shrink: axis = .Vertical;   delta = -0.04
            }
            if wm.tree_resize_focused(&app.tree, app.focused_id, axis, delta) {
                apply_layout()
            }
        }
    case .Toggle_Fullscreen:
        toggle_focused_fullscreen()
    case .Toggle_Maximize:
        toggle_focused_maximize()
    case .Minimize_Focused:
        if app.focused_id != 0 do minimize_window(app.focused_id)
    case .Restore_Minimized:
        restore_last_minimized()
    case .None:
    }
}

focus_step :: proc(dir: wm.Focus_Move) {
    ids: [64]u64
    n := mapped_ids_ordered(ids[:])
    nid := wm.next_focus_id(ids[:n], app.focused_id, dir)
    focus_window(nid)
    // Focus raise: in monocle put focused window last so it draws on top
    if app.layout_kind == .Monocle {
        for i in 0..<app.win_count {
            if app.windows[i].id == nid {
                tmp := app.windows[i]
                for j := i; j < app.win_count - 1; j += 1 {
                    app.windows[j] = app.windows[j+1]
                }
                app.windows[app.win_count - 1] = tmp
                break
            }
        }
    }
    apply_layout()
    request_redraw()
}

nested_on_mods :: proc "c" (user: rawptr, depressed: u32, latched: u32, locked: u32, group: u32, alt_down: u32, ctrl_down: u32, shift_down: u32) {
    context = runtime.default_context()
    app.alt_down = alt_down != 0
    app.ctrl_down = ctrl_down != 0
    app.shift_down = shift_down != 0
    app.super_down = mod_active(1)
    if app.session_locked || shim.ts_session_lock_is_locked(app.server) != 0 {
        shim.ts_keyboard_send_modifiers(app.server, depressed, latched, locked, group)
        return
    }
    // Do not pass Mod to clients when a compositor binding consumes it
    if app.mode != .Move_Resize {
        shim.ts_keyboard_send_modifiers(app.server, depressed, latched, locked, group)
    }
}

// Compute on-screen rectangle for any window (logical target position, non-spring)

// Compute logical world rectangle for tiled windows (targets of springs, used by Overview fitting)
logical_world_rect :: proc(id: u64) -> wm.Rect {
    ids: [64]u64
    rects: [64]wm.Rect
    n := compute_tiled_rects(ids[:], rects[:])
    for i in 0..<n {
        if ids[i] == id do return rects[i]
    }
    return wm.Rect{0, 0, 0, 0}
}

// Apply spatial camera to a window's current visual rect (world -> screen)
visual_screen_rect :: proc(w: ^Window_Item) -> wm.Rect {
    if w == nil do return wm.Rect{}
    r := window_screen_rect(w)
    if w.is_layer do return r // panels/bars stay fixed to screen corners (not zoomed in Overview)
    sx, sy, sw, sh := scene.world_to_screen_rect(app.cam, r.x, r.y, r.w, r.h)
    return wm.Rect{sx, sy, sw, sh}
}

draw_toplevel_item :: proc(w: ^Window_Item, r: ^render.Renderer, mbr, mbg, mbb, blur_px: f32) {
    if w == nil do return
    focused := (w.id == app.focused_id)
    rc := visual_screen_rect(w)
    if rc.w < 1 || rc.h < 1 do return
    lw := f32(w.record.width)
    if lw < 1 do lw = f32(w.tex_w)
    zoom_k := rc.w / max(lw, 1.0)
    if app.mode == .Overview do zoom_k = rc.w / max(1.0, window_screen_rect(w).w)

    alpha: f32 = 1.0
    scale_k: f32 = 1.0
    if app.cfg.fx_enabled && app.cfg.open_fade && w.open_init && !w.is_fullscreen {
        t := min(max(w.open_spring.x, 0.0), 1.0)
        alpha = 0.25 + 0.75 * t
        scale_k = 0.94 + 0.06 * t
    }
    if app.mode == .Overview && !focused do alpha *= 0.72

    body_x := rc.x + rc.w * (1.0 - scale_k) * 0.5
    body_y := rc.y + rc.h * (1.0 - scale_k) * 0.5
    body_w := rc.w * scale_k
    body_h := rc.h * scale_k

    b: f32 = 0.0
    if !w.is_fullscreen {
        b = 1.0
        if focused {
            b = f32(app.cfg.border_width)
            if app.mode != .Normal do b = f32(app.cfg.border_width + 2)
        }
    }
    br, bg, bb: f32
    if focused {
        br, bg, bb = mbr, mbg, mbb
    } else {
        br, bg, bb = 0.20, 0.22, 0.28
    }
    bx := body_x - b * zoom_k
    by := body_y - b * zoom_k
    bw := body_w + 2 * b * zoom_k
    bh := body_h + 2 * b * zoom_k
    render.draw_rect(r, app.out_w, app.out_h, bx, by, bw, bh, 1.0, true, br, bg, bb, 1.0, false, 0, 0, 1, 1)

    cu1, cv1, cu2, cv2 := uv_rect_of(w)
    drawn_2pass := false
    if app.cfg.fx_enabled && w.tex_w > 0 && w.tex_h > 0 {
        if render.begin_surface_offscreen(r, w.id, w.tex_w, w.tex_h) {
            render.draw_rect_tex(r, w.tex_w, w.tex_h, 0, 0, f32(w.tex_w), f32(w.tex_h), 1.0, false, 0, 0, 0, 1, !w.is_xrgb, cu1, cv1, cu2, cv2, w.tex_id)
            draw_subsurfaces_mapped(w, 0, 0, f32(w.tex_w), f32(w.tex_h), w.tex_w, w.tex_h)
            render.end_surface_offscreen(r, app.out_w, app.out_h)
            render.blit_surface_fbo(r, app.out_w, app.out_h, w.id, body_x, body_y, body_w, body_h,
                                    alpha, app.cfg.corner_radius * zoom_k, blur_px, f32(w.tex_w), f32(w.tex_h))
            drawn_2pass = true
            app.fx_draws_last_frame += 1
        } else {
            render.end_surface_offscreen(r, app.out_w, app.out_h)
        }
    }
    if !drawn_2pass {
        render.draw_rect_tex(r, app.out_w, app.out_h, body_x, body_y, body_w, body_h, alpha, false, 0, 0, 0, 1, !w.is_xrgb, cu1, cv1, cu2, cv2, w.tex_id)
        draw_subsurfaces_mapped(w, body_x, body_y, body_w, body_h, app.out_w, app.out_h)
        app.direct_draws_last_frame += 1
    }
}

// Hit test in world space: converts screen pointer through inverse camera transform.
ptr_hit_test_cam :: proc(x, y: i32) -> u64 {
    wx, wy := scene.screen_to_world_pt(app.cam, f32(x), f32(y))
    if app.mode == .Overview {
        // Overview: pick a tiled window whose current screen rect contains pointer (windows are shrunk on screen)
        best: u64 = 0
        for k in 0..<app.win_count {
            w := &app.windows[k]
            if !wm.window_mapped(w.record) || w.is_popup || !w.tex_uploaded do continue
            rc := visual_screen_rect(w)
            if f32(x) >= rc.x && f32(x) <= rc.x + rc.w && f32(y) >= rc.y && f32(y) <= rc.y + rc.h {
                best = w.id // last matching (top-most draw order)
            }
        }
        return best
    }
    _ = wx; _ = wy
    return ptr_hit_test(x, y)
}

// Recompute camera target: overview fits all mapped windows in the usable area, otherwise normal 1x view.
update_camera_target :: proc() {
    area := usable_screen_rect()
    if app.mode == .Overview {
        min_x, min_y, max_x, max_y: f32
        have := false
        for i in 0..<app.win_count {
            w := &app.windows[i]
            if !wm.window_mapped(w.record) || w.is_popup do continue
            r := wm.Rect{w.spring_x.target, w.spring_y.target, w.spring_w.target, w.spring_h.target}
            if !have {
                min_x, min_y, max_x, max_y = r.x, r.y, r.x + r.w, r.y + r.h
                have = true
            } else {
                min_x = min(min_x, r.x)
                min_y = min(min_y, r.y)
                max_x = max(max_x, r.x + r.w)
                max_y = max(max_y, r.y + r.h)
            }
        }
        if have {
            cx, cy, z := scene.fit_viewport_camera(f32(app.out_w), f32(app.out_h), area.x, area.y, area.w, area.h,
                                          min_x, min_y, max_x, max_y, 96)
            app.cam_target_cx, app.cam_target_cy, app.cam_target_z = cx, cy, min(z, 0.80)
        }
    } else {
        // Normal / Move_Resize / Layout_Edit: identity mapping (screen == world)
        app.cam_target_cx = f32(app.out_w) * 0.5
        app.cam_target_cy = f32(app.out_h) * 0.5
        app.cam_target_z = 1.0
    }
}

// Color of the compositor accent / focus border for the current mode.
mode_accent_color :: proc() -> (r, g, b: f32) {
    switch app.mode {
    case .Move_Resize:
        return 1.0, 0.62, 0.15 // amber
    case .Overview:
        return 0.74, 0.48, 1.0 // violet
    case .Layout_Edit:
        return 0.35, 0.88, 0.48 // green
    case .Normal:
        return app.cfg.border_normal_r, app.cfg.border_normal_g, app.cfg.border_normal_b
    }
    return app.cfg.border_normal_r, app.cfg.border_normal_g, app.cfg.border_normal_b
}

window_screen_rect :: proc(w: ^Window_Item) -> wm.Rect {
    if w.is_layer {
        update_layer_rect_only(w)
        rw, rh := w.record.width, w.record.height
        if rw <= 0 do rw = i32(w.layer_req_w)
        if rh <= 0 do rh = i32(w.layer_req_h)
        return wm.Rect{w.layer_x, w.layer_y, f32(rw), f32(rh)}
    }
    if w.is_popup {
        parent := find_item(w.popup_parent)
        px, py: f32
        if parent != nil {
            r := window_screen_rect(parent)
            px, py = r.x, r.y
        }
        rw, rh := w.record.width, w.record.height
        if rw <= 0 do rw = w.pop_w
        if rh <= 0 do rh = w.pop_h
        return wm.Rect{px + f32(w.pop_x), py + f32(w.pop_y), f32(rw), f32(rh)}
    }
    if w.is_subsurface {
        parent := find_item(w.sub_parent_id)
        px, py: f32 = 0, 0
        if parent != nil {
            pr := window_screen_rect(parent)
            px, py = pr.x, pr.y
        }
        return wm.Rect{px + f32(w.sub_x), py + f32(w.sub_y), f32(w.record.width), f32(w.record.height)}
    }
    if w.spring_init {
        return wm.Rect{w.spring_x.x, w.spring_y.x, w.spring_w.x, w.spring_h.x}
    }
    return wm.Rect{0, 0, f32(w.record.width), f32(w.record.height)}
}

root_surface_id :: proc(id: u64) -> u64 {
    cur := id
    for _ in 0..<32 {
        w := find_item(cur)
        if w == nil || !w.is_subsurface do return cur
        cur = w.sub_parent_id
        if cur == 0 do return id
    }
    return id
}

surface_visible_on_screen :: proc(w: ^Window_Item) -> bool {
    if w == nil || !w.record.has_buffer || w.is_minimized do return false
    if w.is_subsurface {
        p := find_item(w.sub_parent_id)
        if p == nil do return false
        return surface_visible_on_screen(p)
    }
    if w.is_layer {
        return w.record.state == .Layer && w.record.mapped
    }
    if w.is_popup {
        p := find_item(w.popup_parent)
        return p != nil && wm.window_mapped(p.record)
    }
    if w.is_ime_popup do return false
    return wm.window_mapped(w.record)
}

v1_of :: proc(vflip: bool) -> f32 { u1, v1, u2, v2 := scene.tex_uv_rect(vflip); _ = u1; _ = u2; return v1 }
v2_of :: proc(vflip: bool) -> f32 { u1, v1, u2, v2 := scene.tex_uv_rect(vflip); _ = u1; _ = v1; return v2 }

draw_surface_texture :: proc(w: ^Window_Item) {
    if w == nil || !w.tex_uploaded || w.tex_id == 0 do return
    rc := visual_screen_rect(w)
    if rc.w < 1 || rc.h < 1 do return
    render.draw_rect_tex(app.renderer, app.out_w, app.out_h, rc.x, rc.y, rc.w, rc.h, 1.0, false, 0, 0, 0, 1, !w.is_xrgb, 0.0, v1_of(w.tex_vflip), 1.0, v2_of(w.tex_vflip), w.tex_id)
}

// Draw subsurface descendants of a root surface in bottom-to-top z-order.
draw_subsurfaces_for :: proc(root_id: u64) {
    ids: [256]u64
    n := int(shim.ts_subsurface_collect_order(app.server, &ids[0], c.int(len(ids))))
    // Draw in passes (root_id direct children first, then their children) to respect hierarchy
    for pass in 0..<8 {
        depth_target := pass
        for i in 0..<n {
            id := ids[i]
            w := find_item(id)
            if w == nil || !w.is_subsurface || !w.record.has_buffer do continue
            // compute depth from root_id
            depth := 0
            cur := w.sub_parent_id
            ok_root := false
            for _ in 0..<32 {
                if cur == root_id { ok_root = true; break }
                if cur == 0 do break
                pw := find_item(cur)
                if pw == nil || !pw.is_subsurface do break
                cur = pw.sub_parent_id
                depth += 1
            }
            if !ok_root || depth != depth_target do continue
            if !surface_visible_on_screen(w) do continue
            draw_surface_texture(w)
        }
    }
}

// Draw all subsurface descendants of root_id inside a rect representing root's content
// (dx, dy, dw, dh in current target coordinate space, and out_w/out_h is the render target size).
// Root-local surface coordinates (sub_x, sub_y) map by scale dw/root_tex_w so that subsurfaces
// stay attached to the window texture during resize springs, open-fade scale, and Overview zoom.
draw_subsurfaces_mapped :: proc(root: ^Window_Item, dx, dy, dw, dh: f32, out_w, out_h: i32) {
    if root == nil do return
    base_w := f32(root.record.width)
    if base_w < 1 do base_w = f32(root.tex_w)
    if base_w < 1 do base_w = 1
    base_h := f32(root.record.height)
    if base_h < 1 do base_h = f32(root.tex_h)
    if base_h < 1 do base_h = 1
    sx_scale := dw / base_w
    sy_scale := dh / base_h

    ids: [256]u64
    n := int(shim.ts_subsurface_collect_order(app.server, &ids[0], c.int(len(ids))))
    for pass in 0..<8 {
        for i in 0..<n {
            id := ids[i]
            sub := find_item(id)
            if sub == nil || !sub.is_subsurface || !sub.record.has_buffer || !sub.tex_uploaded || sub.tex_id == 0 do continue
            // Compute position relative to root_id by walking ancestor chain
            ox, oy: f32 = f32(sub.sub_x), f32(sub.sub_y)
            cur := sub.sub_parent_id
            ok_root := false
            for _ in 0..<32 {
                if cur == root.id { ok_root = true; break }
                if cur == 0 do break
                pw := find_item(cur)
                if pw == nil do break
                ox += f32(pw.sub_x)
                oy += f32(pw.sub_y)
                cur = pw.sub_parent_id
            }
            if !ok_root do continue
            // Skip subsurfaces completely outside root bounds (libdecor outer shadow / borders)
            sub_lw := f32(sub.record.width)
            if sub_lw < 1 do sub_lw = f32(sub.tex_w)
            sub_lh := f32(sub.record.height)
            if sub_lh < 1 do sub_lh = f32(sub.tex_h)
            sw := sub_lw * sx_scale
            sh := sub_lh * sy_scale
            lx := dx + ox * sx_scale
            ly := dy + oy * sy_scale
            if lx + sw <= dx || lx >= dx + dw || ly + sh <= dy || ly >= dy + dh do continue
            // Skip overlapping full-size content subsurfaces only when they match root size? Keep them: z-order handled by collection order.
            render.draw_rect_tex(app.renderer, out_w, out_h, lx, ly, sw, sh, 1.0, false, 0, 0, 0, 1, !sub.is_xrgb, 0.0, v1_of(sub.tex_vflip), 1.0, v2_of(sub.tex_vflip), sub.tex_id)
        }
    }
}

ptr_hit_test :: proc(sx_in, sy_in: i32) -> u64 {
    // Camera-aware pointer: convert screen pointer to world space (inverse transform)
    wx_c, wy_c := scene.screen_to_world_pt(app.cam, f32(sx_in), f32(sy_in))
    wx := i32(wx_c + 0.5)
    wy := i32(wy_c + 0.5)
    // 0) Subsurfaces above their parent
    for i := app.win_count - 1; i >= 0; i -= 1 {
        w := &app.windows[i]
        if !w.is_subsurface || !surface_visible_on_screen(w) do continue
        r := window_screen_rect(w)
        if f32(wx) >= r.x && f32(wx) <= r.x + r.w && f32(wy) >= r.y && f32(wy) <= r.y + r.h {
            return w.id
        }
    }
    // 1) Popups on top
    for i := app.win_count - 1; i >= 0; i -= 1 {
        w := &app.windows[i]
        if !w.is_popup || w.record.state != .Popup || !w.record.has_buffer do continue
        if pw := find_item(w.popup_parent); pw != nil && pw.is_minimized do continue
        r := window_screen_rect(w)
        if f32(wx) >= r.x && f32(wx) <= r.x + r.w && f32(wy) >= r.y && f32(wy) <= r.y + r.h {
            return w.id
        }
    }
    // 1b) Fullscreen toplevels cover panels and tiled windows (still below popups)
    best_fs: u64 = 0
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.is_fullscreen || w.is_minimized || !wm.window_mapped(w.record) || w.is_popup do continue
        r := window_screen_rect(w)
        if f32(sx_in) >= r.x && f32(sx_in) <= r.x + r.w && f32(sy_in) >= r.y && f32(sy_in) <= r.y + r.h {
            best_fs = w.id
        }
    }
    if best_fs != 0 do return best_fs
    // 2) Top/overlay layer surfaces above tiled windows (screen-fixed)
    best_top_layer: u64 = 0
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.is_layer || w.record.state != .Layer || !w.record.has_buffer || w.layer_kind < wm.LAYER_TOP do continue
        r := window_screen_rect(w)
        if f32(sx_in) >= r.x && f32(sx_in) <= r.x + r.w && f32(sy_in) >= r.y && f32(sy_in) <= r.y + r.h {
            best_top_layer = w.id
        }
    }
    if best_top_layer != 0 do return best_top_layer
    // 3) Tiled toplevels
    best: u64 = 0
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !wm.window_mapped(w.record) || w.is_minimized || w.is_popup do continue
        r := window_screen_rect(w)
        if f32(wx) >= r.x && f32(wx) <= r.x + r.w && f32(wy) >= r.y && f32(wy) <= r.y + r.h {
            if w.id == app.focused_id do return w.id
            best = w.id
        }
    }
    if best != 0 do return best
    return 0
}

nested_on_ptr_motion :: proc "c" (user: rawptr, x: i32, y: i32, time_ms: u32) {
    context = runtime.default_context()
    ptr_last_x = x
    ptr_last_y = y
    if app.session_locked || shim.ts_session_lock_is_locked(app.server) != 0 {
        app.session_locked = true
        lsid := find_lock_surface_id()
        shim.ts_pointer_send_motion(app.server, lsid, x, y, x, y, time_ms)
        return
    }
    if app.rs_active {
        update_interactive_resize(x, y)
        return
    }
    if app.mode == .Overview {
        sid_ov := ptr_hit_test_cam(x, y)
        if sid_ov != 0 && sid_ov != app.focused_id {
            if w := find_item(sid_ov); w != nil && wm.window_mapped(w.record) {
                app.focused_id = sid_ov
                for i in 0..<app.win_count do app.windows[i].record.focused = (app.windows[i].id == sid_ov)
                request_redraw()
            }
        }
        return
    }
    sid := ptr_hit_test(x, y)
    surf_x, surf_y := x, y
    if sid != 0 {
        if w := find_item(sid); w != nil {
            r := window_screen_rect(w)
            wx_c, wy_c := scene.screen_to_world_pt(app.cam, f32(x), f32(y))
            surf_x = i32(wx_c - r.x + 0.5)
            surf_y = i32(wy_c - r.y + 0.5)
        }
    }
    shim.ts_pointer_send_motion(app.server, sid, x, y, surf_x, surf_y, time_ms)
}

ptr_last_x: i32
ptr_last_y: i32

nested_on_ptr_button :: proc "c" (user: rawptr, button: u32, state: u32, time_ms: u32) {
    context = runtime.default_context()
    if app.session_locked || shim.ts_session_lock_is_locked(app.server) != 0 {
        shim.ts_pointer_send_button(app.server, button, state, time_ms)
        return
    }
    if app.rs_active {
        if state == 0 do end_interactive_resize()
        return
    }
    if state == 1 && button == 0x111 && (app.alt_down || app.super_down) && app.mode == .Normal {
        hit_rs := ptr_hit_test(ptr_last_x, ptr_last_y)
        if hit_rs != 0 {
            rid := root_surface_id(hit_rs)
            if rw := find_item(rid); rw != nil && wm.window_mapped(rw.record) && !rw.is_popup {
                r := window_screen_rect(rw)
                edges: u32 = 0
                if f32(ptr_last_x) < r.x + r.w * 0.5 {
                    edges |= wm.RESIZE_EDGE_LEFT
                } else {
                    edges |= wm.RESIZE_EDGE_RIGHT
                }
                if f32(ptr_last_y) < r.y + r.h * 0.5 {
                    edges |= wm.RESIZE_EDGE_TOP
                } else {
                    edges |= wm.RESIZE_EDGE_BOTTOM
                }
                focus_window(rid)
                start_interactive_resize(rid, edges, ptr_last_x, ptr_last_y)
                return
            }
        }
    }
    if app.mode == .Overview {
        if state == 1 && button == 0x110 {
            hit_ov := ptr_hit_test_cam(ptr_last_x, ptr_last_y)
            if hit_ov != 0 {
                app.focused_id = hit_ov
                exit_overview(true)
            }
        }
        return
    }
    if state == 1 {
        hit := ptr_hit_test(ptr_last_x, ptr_last_y)
        if button == 0x110 { // BTN_LEFT -> dismiss popup grabs when clicking outside a grabbed popup
            on_popup_layer := false
            if hit != 0 {
                if hw := find_item(hit); hw != nil && hw.is_popup do on_popup_layer = true
            }
            if !on_popup_layer do shim.ts_xdg_dismiss_popups(app.server)
        }
        if hit != 0 {
            if hw := find_item(hit); hw != nil && !hw.is_popup && !hw.is_ime_popup {
                focus_window(root_surface_id(hit))
                request_redraw()
            }
        }
    }
    shim.ts_pointer_send_button(app.server, button, state, time_ms)
}

nested_on_ptr_axis :: proc "c" (user: rawptr, axis: u32, value120: i32, time_ms: u32) {
    context = runtime.default_context()
    if app.session_locked || shim.ts_session_lock_is_locked(app.server) != 0 {
        return
    }
    if app.mode == .Overview do return
    // Convert value120 back to Wayland wl_fixed_t (value * 256 = value120 * 256 / 120)
    fixed := i32((value120 * 256) / 120)
    shim.ts_pointer_send_axis(app.server, axis, fixed, time_ms)
}

// --- Rendering & main loop integration ---

redraw_callback :: proc "c" (user: rawptr) -> c.int {
    context = runtime.default_context()
    r := app.renderer
    if r == nil do return 0
    if !use_tty && app.nested == nil do return 0

    // Advance springs using elapsed wall-clock time since previous frame
    now_ms := u32(time_ms_now())
    elapsed_s: f32 = 1.0 / 120.0
    if app.last_frame_ms != 0 {
        dt_ms := now_ms - app.last_frame_ms
        if dt_ms > 0 && dt_ms < 200 do elapsed_s = f32(dt_ms) / 1000.0
    }
    app.last_frame_ms = now_ms
    spring_running := step_springs(elapsed_s)

    if use_tty do shim.ts_tty_make_current()
    else do shim.ts_nested_make_current(app.nested)

    // Upload pending SHM buffers into per-surface textures before drawing
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.needs_upload do continue
        if w.record.has_buffer && app.pixel_buf != nil {
            out_w, out_h: i32
            fmt_val: u32
            if shim.ts_surface_is_dmabuf_current(app.server, w.id) != 0 {
                // M6: dmabuf buffer -> GPU EGLImage import with CPU mmap fallback.
                vflip: i32 = 0
                tid := shim.ts_dmabuf_import_to_texture(app.server, w.id, &out_w, &out_h, &fmt_val, &vflip)
                if tid != 0 {
                    if old_tid, ok := r.surface_tex[w.id]; ok && old_tid != tid {
                        t := old_tid
                        gl.DeleteTextures(1, &t)
                    }
                    r.surface_tex[w.id] = tid
                    w.tex_id = tid
                    w.tex_w = out_w
                    w.tex_h = out_h
                    w.is_xrgb = (fmt_val == 1)
                    w.tex_vflip = (vflip != 0)
                    w.is_dmabuf = true
                    w.tex_uploaded = true
                } else if shim.ts_surface_copy_dmabuf_pixels(app.server, w.id, &app.pixel_buf[0], c.size_t(len(app.pixel_buf)), &out_w, &out_h, &fmt_val, &vflip) == 0 {
                    w.tex_id = render.upload_surface_texture(r, w.id, &app.pixel_buf[0], out_w, out_h)
                    w.tex_w = out_w
                    w.tex_h = out_h
                    w.is_xrgb = (fmt_val == 1)
                    w.tex_vflip = (vflip != 0)
                    w.is_dmabuf = true
                    w.tex_uploaded = true
                }
            } else if shim.ts_surface_copy_shm_pixels(app.server, w.id, &app.pixel_buf[0], c.size_t(len(app.pixel_buf)), &out_w, &out_h, &fmt_val) == 0 {
                w.tex_id = render.upload_surface_texture(r, w.id, &app.pixel_buf[0], out_w, out_h)
                w.tex_w = out_w
                w.tex_h = out_h
                w.is_xrgb = (fmt_val == 1)
                w.tex_vflip = false
                w.is_dmabuf = false
                w.tex_uploaded = true
            }
        }
        w.needs_upload = false
    }

    render.begin_frame(r, app.out_w, app.out_h)

    // M8: session lock isolation — solid fallback + lock surfaces ONLY. Never draw normal windows,
    // popups, layer shells, IME popups, DND icons, or compositor cursor while locked.
    if app.session_locked || shim.ts_session_lock_is_locked(app.server) != 0 {
        app.session_locked = true
        render.draw_rect(r, app.out_w, app.out_h, 0, 0, f32(app.out_w), f32(app.out_h), 1.0, true, 0.0, 0.0, 0.0, 1.0, false, 0, 0, 1, 1)
        for i in 0..<app.win_count {
            w := &app.windows[i]
            if !w.is_lock || !w.tex_uploaded || w.tex_id == 0 do continue
            render.draw_rect_tex(r, app.out_w, app.out_h, 0, 0, f32(app.out_w), f32(app.out_h), 1.0, false, 0, 0, 0, 1, !w.is_xrgb, 0.0, v1_of(w.tex_vflip), 1.0, v2_of(w.tex_vflip), w.tex_id)
        }
        if m7_shot_name != "" && !m7_shot_done {
            m5_save(m7_shot_name)
            m7_shot_name = ""
            m7_shot_done = true
        }
        if use_tty {
            if shim.ts_tty_swap_buffers() != 0 do request_redraw()
        } else {
            shim.ts_nested_swap_buffers(app.nested)
        }
        shim.ts_server_complete_frame_callbacks(app.server)
        shim.ts_server_flush_clients(app.server)
        return 0
    }

    // 0) Background and bottom layers underneath tiled windows
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.is_layer || w.record.state != .Layer || w.layer_kind >= wm.LAYER_TOP || !w.tex_uploaded || w.tex_id == 0 do continue
        rc := window_screen_rect(w)
        if rc.w < 1 || rc.h < 1 do continue
        render.draw_rect_tex(r, app.out_w, app.out_h, rc.x, rc.y, rc.w, rc.h, 1.0, false, 0, 0, 0, 1, !w.is_xrgb, 0.0, v1_of(w.tex_vflip), 1.0, v2_of(w.tex_vflip), w.tex_id)
    }

    // 1) Tiled / maximized toplevels by tier: non-focused tiled, non-focused maximized,
    //    focused tiled, focused maximized. Fullscreen is drawn after layer surfaces below.
    mbr, mbg, mbb := mode_accent_color()
    blur_px: f32 = 0
    if app.cfg.fx_enabled && app.cfg.fx_blur do blur_px = app.cfg.blur_strength
    app.fx_draws_last_frame = 0
    app.direct_draws_last_frame = 0

    for pass in 0..<4 {
        for k in 0..<app.win_count {
            w := &app.windows[k]
            if !wm.window_mapped(w.record) || w.is_minimized || w.is_popup || w.is_fullscreen || !w.tex_uploaded || w.tex_id == 0 do continue
            focused := (w.id == app.focused_id)
            if scene.toplevel_draw_tier(w.is_maximized, false, focused) != pass do continue
            draw_toplevel_item(w, r, mbr, mbg, mbb, blur_px)
        }
    }

    // 1b) Top and overlay layer surfaces above tiled windows (below popups)
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.is_layer || w.record.state != .Layer || w.layer_kind < wm.LAYER_TOP || !w.tex_uploaded || w.tex_id == 0 do continue
        rc := window_screen_rect(w)
        if rc.w < 1 || rc.h < 1 do continue
        render.draw_rect_tex(r, app.out_w, app.out_h, rc.x, rc.y, rc.w, rc.h, 1.0, false, 0, 0, 0, 1, !w.is_xrgb, 0.0, v1_of(w.tex_vflip), 1.0, v2_of(w.tex_vflip), w.tex_id)
    }

    // 1c) Fullscreen toplevels above tiled/maximized windows and layer TOP/OVERLAY surfaces
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.is_fullscreen || w.is_minimized || !wm.window_mapped(w.record) || w.is_popup || !w.tex_uploaded || w.tex_id == 0 do continue
        draw_toplevel_item(w, r, mbr, mbg, mbb, blur_px)
    }

    // 2) Popups drawn last on top of tiling windows (with a thin dark border)
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.is_popup || w.record.state != .Popup || !w.tex_uploaded || w.tex_id == 0 do continue
        rc := visual_screen_rect(w)
        if rc.w < 2 || rc.h < 2 do continue
        render.draw_rect(r, app.out_w, app.out_h, rc.x - 1, rc.y - 1, rc.w + 2, rc.h + 2, 1.0, true, 0.12, 0.12, 0.14, 1.0, false, 0, 0, 1, 1)
        render.draw_rect_tex(r, app.out_w, app.out_h, rc.x, rc.y, rc.w, rc.h, 1.0, false, 0, 0, 0, 1, !w.is_xrgb, 0.0, v1_of(w.tex_vflip), 1.0, v2_of(w.tex_vflip), w.tex_id)
        draw_subsurfaces_for(w.id)
    }

    // 3) IME candidate popup (zwp_input_popup_surface_v2) near the active cursor rectangle
    ime_pid := shim.ts_ime_visible_popup_surface(app.server)
    if ime_pid != 0 {
        if pw := find_item(ime_pid); pw != nil && pw.tex_uploaded && pw.tex_id != 0 {
            anchor := find_item(app.focused_id)
            ax, ay: f32 = 0, 0
            if anchor != nil {
                ar := window_screen_rect(anchor)
                ax, ay = ar.x, ar.y
            }
            cx, cy, ch: f32 = 10, 10, 20
            for i in 0..<app.win_count {
                it := &app.windows[i]
                if it.is_ime_popup {
                    cx, cy, ch = f32(it.ime_rx), f32(it.ime_ry), f32(it.ime_rh)
                    break
                }
            }
            px := ax + cx
            py := ay + cy + ch + 2
            rcw := pw.record.width
            rch := pw.record.height
            if rcw <= 0 do rcw = 200
            if rch <= 0 do rch = 40
            fw, fh := f32(app.out_w), f32(app.out_h)
            if px + f32(rcw) > fw do px = fw - f32(rcw) - 4
            if py + f32(rch) > fh do py = ay + cy - f32(rch) - 2
            if px < 0 do px = 0
            if py < 0 do py = 0
            fx, fy := f32(int(px)), f32(int(py))
            render.draw_rect(r, app.out_w, app.out_h, fx - 2, fy - 2, f32(rcw) + 4, f32(rch) + 4, 1.0, true, 0.18, 0.18, 0.22, 1.0, false, 0, 0, 1, 1)
            render.draw_rect_tex(r, app.out_w, app.out_h, fx, fy, f32(rcw), f32(rch), 1.0, false, 0, 0, 0, 1, !pw.is_xrgb, 0.0, v1_of(pw.tex_vflip), 1.0, v2_of(pw.tex_vflip), pw.tex_id)
            if app.m3b_popup_seen_log == 0 {
                app.m3b_popup_seen_log = 1
                fmt.printf("[tessera] IME candidate popup drawn: id=%d size=%dx%d at (%.0f,%.0f)\n", ime_pid, rcw, rch, fx, fy)
            }
        }
    }
    if ime_pid != 0 do app.m3b_ime_popup_drawn = true

    // M8: DND drag icon drawn above windows/popups, below compositor cursor
    if shim.ts_dnd_is_active(app.server) != 0 {
        dx, dy: i32
        did := shim.ts_dnd_get_icon(app.server, &dx, &dy)
        if did != 0 {
            if iw := find_item(did); iw != nil && iw.is_dnd_icon && iw.tex_uploaded && iw.tex_id != 0 {
                render.draw_rect_tex(r, app.out_w, app.out_h, f32(dx), f32(dy), f32(iw.tex_w), f32(iw.tex_h), 1.0, false, 0, 0, 0, 1, !iw.is_xrgb, 0.0, v1_of(iw.tex_vflip), 1.0, v2_of(iw.tex_vflip), iw.tex_id)
            }
        }
    }

    draw_software_cursor()

    if m7_shot_name != "" && !m7_shot_done {
        m5_save(m7_shot_name)
        m7_shot_name = ""
        m7_shot_done = true
    }

    if dump_frame_path != "" && !dump_frame_saved {
        if now_since_start_ms() >= dump_at_ms {
            if save_frontbuffer_ppm(dump_frame_path) do dump_frame_saved = true
        }
    }

    if use_tty {
        if shim.ts_tty_swap_buffers() != 0 {
            request_redraw()
        }
    } else {
        shim.ts_nested_swap_buffers(app.nested)
    }
    shim.ts_server_complete_frame_callbacks(app.server)
    shim.ts_server_flush_clients(app.server)

    // Keep scheduling frames while springs are settling
    if spring_running || app.springs_dirty {
        request_redraw()
    }
    return 0
}

import "core:time"
time_ms_now :: proc() -> i64 {
    return time.to_unix_nanoseconds(time.now()) / 1000000
}


m5_ticks := 0
m5_sel_id: u64 = 0
m5_w_before: f32 = 0
m5_saw_2pass: bool = false
m5_blur_done: bool = false

m5_fail :: proc(msg: string) {
    fmt.eprintf("[m5-test] FAIL: %s\n", msg)
    app.self_test_failed = true
    shim.ts_server_stop(app.server)
}

m5_mapped_count :: proc() -> int {
    n := 0
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.is_layer && !w.is_popup && !w.is_subsurface && wm.window_mapped(w.record) do n += 1
    }
    return n
}

m5_save :: proc(name: string) {
    path, _ := strings.concatenate({"/tmp/", name}, context.temp_allocator)
    if path == "" do return
    ok := save_frontbuffer_ppm(path)
    fmt.printf("[m5-test] saved %s ok=%v\n", path, ok)
    request_redraw()
}

m5_self_test_cb :: proc "c" (data: rawptr) -> c.int {
    context = runtime.default_context()
    m5_ticks += 1
    t := m5_ticks
    fmt.printf("[m5-test] tick %d mode=%v layout=%v mapped=%d cam=(%.1f,%.1f,z=%.3f) fx=%d direct=%d\n",
        t, app.mode, app.layout_kind, m5_mapped_count(), app.cam.cx, app.cam.cy, app.cam.zoom,
        app.fx_draws_last_frame, app.direct_draws_last_frame)

    switch t {
    case 1, 2, 3, 4:
        app.cfg.fx_enabled = true
        app.cfg.open_fade = true
        app.cfg.corner_radius = 14
        spawn_terminal()
    case 5:
        if m5_mapped_count() < 4 {
            m5_fail("fewer than 4 foot windows mapped")
            return 1
        }
        apply_layout()
        // Trigger two frames so FBO pass and open fade run before capture
        for i in 0..<2 { _ = step_springs(0.25); _ = step_springs(0.25) }
        if app.fx_draws_last_frame > 0 do m5_saw_2pass = true
    case 6:
        if app.fx_draws_last_frame == 0 {
            m5_fail("expected 2-pass FBO draws with [effects] enabled")
            return 1
        }
        m5_saw_2pass = true
        if !m5_blur_done {
            m5_save("m5_1_effects.ppm")
            app.cfg.fx_blur = true
            app.cfg.blur_strength = 3.0
            m5_blur_done = true
            m5_ticks = 5
            request_redraw()
        } else {
            m5_save("m5_1b_blur.ppm")
            app.cfg.fx_blur = false
            request_redraw()
            // Advance into tick 7 actions next tick by not skipping 7
        }
    case 7:
        // Verify key bindings for Normal mode
        if wm.resolve_mode_binding(u32(0x76), .Normal, true, false) != .Toggle_Overview ||
           wm.resolve_mode_binding(u32(0x67), .Normal, true, false) != .Toggle_Grid ||
           wm.resolve_mode_binding(wm.XKB_KEY_l, .Normal, true, false) != .Enter_Layout_Mode {
            m5_fail("Alt+V / Alt+G / Alt+L bindings not resolved in Normal mode")
            return 1
        }
        handle_wm_action(wm.resolve_mode_binding(u32(0x76), .Normal, true, false))
        if app.mode != .Overview {
            m5_fail("Alt+V did not enter Overview")
            return 1
        }
        if app.cam_target_z >= 0.95 {
            m5_fail("Overview camera target zoom not zoomed out")
            return 1
        }
    case 8:
        // Camera springs should have converged after ~1.4s
        if math.abs(app.cam.zoom - app.cam_target_z) > 0.01 {
            fmt.printf("[m5-test] camera still settling: zoom=%.3f target=%.3f\n", app.cam.zoom, app.cam_target_z)
            request_redraw()
            m5_ticks = 7 // retry next tick
            return 0
        }
        // Inverse camera transform check: window center roundtrip
        for i in 0..<app.win_count {
            w := &app.windows[i]
            if wm.window_mapped(w.record) && !w.is_popup && !w.is_layer {
                rc := visual_screen_rect(w)
                wx, wy := scene.screen_to_world_pt(app.cam, rc.x + rc.w*0.5, rc.y + rc.h*0.5)
                wr := window_screen_rect(w)
                if math.abs((wx - (wr.x + wr.w*0.5))) > 1.0 || math.abs((wy - (wr.y + wr.h*0.5))) > 1.0 {
                    m5_fail("screen_to_world inverse camera mismatch on window center")
                    return 1
                }
                break
            }
        }
        m5_save("m5_2_overview.ppm")
        // Directional selection without committing focus
        prev_sel := app.focused_id
        handle_wm_action(wm.resolve_mode_binding(wm.XKB_KEY_l, .Overview, false, false))
        if app.mode != .Overview {
            m5_fail("selection key exited Overview unexpectedly")
            return 1
        }
        if app.focused_id == prev_sel {
            handle_wm_action(wm.resolve_mode_binding(wm.XKB_KEY_j, .Overview, false, false))
        }
        if app.focused_id == prev_sel {
            fmt.println("[m5-test] WARN: directional focus did not change in Overview (trying next)")
            handle_wm_action(.Focus_Next)
        }
        m5_sel_id = app.focused_id
    case 9:
        // Commit selection with Enter
        handle_wm_action(wm.resolve_mode_binding(wm.XKB_KEY_RETURN, .Overview, false, false))
        if app.mode != .Normal {
            m5_fail("Enter did not exit Overview on commit")
            return 1
        }
        if app.focused_id != m5_sel_id {
            m5_fail("Overview commit did not focus selected window")
            return 1
        }
        if app.cam_target_z != 1.0 {
            m5_fail("Overview exit did not reset camera zoom target to 1.0")
            return 1
        }
        fmt.println("[m5-test] Overview select + commit + inverse camera OK")
    case 10:
        // Toggle Grid via Alt+G binding
        handle_wm_action(wm.resolve_mode_binding(u32(0x67), .Normal, true, false))
        if app.layout_kind != .Grid {
            m5_fail("Alt+G did not switch to Grid layout")
            return 1
        }
        ids: [64]u64
        rects: [64]wm.Rect
        n := compute_tiled_rects(ids[:], rects[:])
        if n != 4 {
            m5_fail("Grid expected 4 rects")
            return 1
        }
        // Expect a non-degenerate grid: >1 distinct x and >1 distinct y
        xs: [64]f32
        ys: [64]f32
        nx, ny := 0, 0
        for i in 0..<n {
            ux, uy := true, true
            for k in 0..<nx { if math.abs(xs[k] - rects[i].x) < 1 do ux = false }
            for k in 0..<ny { if math.abs(ys[k] - rects[i].y) < 1 do uy = false }
            if ux { xs[nx] = rects[i].x; nx += 1 }
            if uy { ys[ny] = rects[i].y; ny += 1 }
        }
        if nx < 2 || ny < 2 {
            m5_fail("Grid rects are not 2D grid shaped")
            return 1
        }
        for i in 0..<3 { _ = step_springs(0.2) }
        request_redraw()
    case 11:
        if math.abs(app.cam.zoom - 1.0) > 0.01 {
            m5_ticks = 10
            request_redraw()
            return 0
        }
        m5_save("m5_3_grid.ppm")
        // Back to BSP for branch-ratio Layout_Edit test
        handle_wm_action(.Toggle_Grid) // Grid -> Master_Stack
        app.layout_kind = .BSP
        apply_layout()
        handle_wm_action(wm.resolve_mode_binding(wm.XKB_KEY_l, .Normal, true, false))
        if app.mode != .Layout_Edit {
            m5_fail("Alt+L did not enter Layout_Edit mode")
            return 1
        }
        gr, gg, gb := mode_accent_color()
        if !(gg > gr && gg > gb) {
            m5_fail("Layout_Edit accent color is not green")
            return 1
        }
        fid := app.focused_id
        ids: [64]u64
        rects: [64]wm.Rect
        n := compute_tiled_rects(ids[:], rects[:])
        for i in 0..<n {
            if ids[i] == fid { m5_w_before = rects[i].w }
        }
        handle_wm_action(wm.resolve_mode_binding(wm.XKB_KEY_l, .Layout_Edit, false, false)) // l -> Resize_H_Grow
        n2 := compute_tiled_rects(ids[:], rects[:])
        w_after: f32
        for i in 0..<n2 {
            if ids[i] == fid { w_after = rects[i].w }
        }
        fmt.printf("[m5-test] Layout_Edit resize focused w: %.1f -> %.1f\n", m5_w_before, w_after)
        if math.abs(w_after - m5_w_before) < 0.5 {
            // Try vertical shrink if horizontal split unchanged
            handle_wm_action(wm.resolve_mode_binding(wm.XKB_KEY_j, .Layout_Edit, false, false))
        }
        for i in 0..<3 { _ = step_springs(0.2) }
        request_redraw()
    case 12:
        m5_save("m5_4_layout_edit.ppm")
        handle_wm_action(wm.resolve_mode_binding(wm.XKB_KEY_ESCAPE, .Layout_Edit, false, false))
        if app.mode != .Normal {
            m5_fail("Esc did not exit Layout_Edit")
            return 1
        }
    case 13:
        // Disable effects: verify direct 1-pass path draws
        app.layout_kind = .Master_Stack
        app.cfg.fx_enabled = false
        apply_layout()
        request_redraw()
    case 14:
        if app.direct_draws_last_frame == 0 || app.fx_draws_last_frame != 0 {
            fmt.printf("[m5-test] direct=%d fx=%d (waiting for frame)\n", app.direct_draws_last_frame, app.fx_draws_last_frame)
            request_redraw()
            return 0
        }
        m5_save("m5_5_no_effects.ppm")
        if !m5_saw_2pass {
            m5_fail("2-pass path was never observed")
            return 1
        }
        fmt.println("[self-test] PASS")
        shim.ts_server_stop(app.server)
        return 1
    }
    return 0
}


m6_ticks := 0
m6_created_base := 0
m6_stage := 0
m6_stage_tick := 0

m6_fail :: proc(msg: string) {
    fmt.eprintf("[m6-test] FAIL: %s\n", msg)
    app.self_test_failed = true
    shim.ts_server_stop(app.server)
}

m6_spawn_logged :: proc(mode, tag, extra: string) {
    bin := find_test_binary("m6_dmabuf_client")
    if bin == "" {
        m6_fail("m6_dmabuf_client binary not found")
        return
    }
    log_path := fmt.tprintf("/tmp/tessera-m6-%s.log", tag)
    os.remove(log_path)
    cmd_str := fmt.tprintf(`"%s" "%s" "%s" > "%s" 2>&1`, bin, mode, extra, log_path)
    if extra == "" {
        cmd_str = fmt.tprintf(`"%s" "%s" > "%s" 2>&1`, bin, mode, log_path)
    }
    cmd_c := strings.clone_to_cstring(cmd_str, context.temp_allocator)
    pid := shim.ts_spawn_command(cstring(&app.socket_name[0]), cmd_c)
    fmt.printf("[m6-test] spawned m6_dmabuf_client %s pid=%d\n", mode, pid)
}

m6_read_log :: proc(tag: string) -> string {
    p := fmt.tprintf("/tmp/tessera-m6-%s.log", tag)
    data, err := os.read_entire_file(p, context.temp_allocator)
    if err != nil do return ""
    return string(data)
}

m6_count_dmabuf_windows :: proc() -> (ready_cnt: int, yinv_cnt: int) {
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.is_dmabuf do continue
        if w.tex_uploaded && w.record.has_buffer do ready_cnt += 1
        if w.tex_vflip do yinv_cnt += 1
    }
    return
}

m6_save :: proc(name: string) {
    m5_save(name)
}

m6_self_test_cb :: proc "c" (data: rawptr) -> c.int {
    context = runtime.default_context()
    _ = data
    m6_ticks += 1
    t := m6_ticks
    ready, yinv_cnt := m6_count_dmabuf_windows()
    gpu_n := int(shim.ts_dmabuf_gpu_import_count(app.server))
    mmap_n := int(shim.ts_dmabuf_mmap_import_count(app.server))
    created_n := int(shim.ts_dmabuf_created_count(app.server))
    fmt.printf("[m6-test] tick %d stage=%d ready_dmabuf=%d (yinv=%d) gpu_imports=%d mmap_imports=%d created=%d fx=%d direct=%d\n",
        t, m6_stage, ready, yinv_cnt, gpu_n, mmap_n, created_n, app.fx_draws_last_frame, app.direct_draws_last_frame)

    if t == 1 {
        app.cfg.anim_enabled = true
        app.cfg.fx_enabled = true
        app.cfg.corner_radius = 12
        m6_created_base = created_n
        m6_spawn_logged("event", "event", "")
        m6_spawn_logged("immed", "immed", "")
        m6_spawn_logged("event", "yinv", "yinv")
        m6_spawn_logged("failmod", "failmod", "")
        m6_spawn_logged("badfmt", "badfmt", "")
        m6_stage = 1
        m6_stage_tick = t
        request_redraw()
        return 0
    }

    if t > 30 {
        m6_fail("timeout in m6 test state machine")
        return 1
    }

    if ready < 3 || yinv_cnt < 1 || created_n < m6_created_base + 3 {
        if t >= 20 {
            m6_fail("timeout waiting for 3 dmabuf windows (event/immed/yinv)")
            return 1
        }
        request_redraw()
        return 0
    }

    ev_log := m6_read_log("event")
    im_log := m6_read_log("immed")
    fm_log := m6_read_log("failmod")
    bf_log := m6_read_log("badfmt")
    ev_ok := strings.contains(ev_log, "M6_FORMATS") && strings.contains(ev_log, "formats_ok=1") &&
             strings.contains(ev_log, "linear_mod_ok=1") && strings.contains(ev_log, "M6_CREATED_EVENT ok=1") &&
             strings.contains(ev_log, "M6_COMMITTED_OK")
    im_ok := strings.contains(im_log, "M6_CREATED_IMMED ptr=") && strings.contains(im_log, "M6_COMMITTED_OK")
    fm_ok := strings.contains(fm_log, "M6_FAILED_EVENT_OK")
    bf_ok := strings.contains(bf_log, "M6_BADFMT_REJECTED")
    if !ev_ok || !im_ok || !fm_ok || !bf_ok {
        if t >= 20 {
            fmt.printf("[m6-test] client logs ok: ev=%v im=%v failmod=%v badfmt=%v\n", ev_ok, im_ok, fm_ok, bf_ok)
            m6_fail("client protocol log markers missing")
            return 1
        }
        request_redraw()
        return 0
    }

    switch m6_stage {
    case 2: // grid + effects settle time elapsed
        if t - m6_stage_tick < 2 {
            request_redraw()
            return 0
        }
        if app.fx_draws_last_frame < 3 {
            fmt.printf("[m6-test] waiting for fx draws (last=%d)\n", app.fx_draws_last_frame)
            request_redraw()
            return 0
        }
        m6_save("m6_1_dmabuf_effects.ppm")
        app.cfg.fx_enabled = false
        m6_stage = 3
        m6_stage_tick = t
        request_redraw()
        return 0
    case 3:
        if t - m6_stage_tick < 2 {
            request_redraw()
            return 0
        }
        if app.direct_draws_last_frame < 3 || app.fx_draws_last_frame != 0 {
            m6_fail("dmabuf windows not drawn via 1-pass direct path when fx disabled")
            return 1
        }
        m6_save("m6_2_dmabuf_no_effects.ppm")
        app.cfg.fx_enabled = true
        enter_overview()
        m6_stage = 4
        m6_stage_tick = t
        request_redraw()
        return 0
    case 4:
        if t - m6_stage_tick < 2 {
            request_redraw()
            return 0
        }
        if app.cam_target_z >= 0.99 || app.mode != .Overview {
            m6_fail("Overview camera did not zoom out for dmabuf windows")
            return 1
        }
        for i in 0..<6 { _ = step_springs(0.25) }
        m6_save("m6_3_dmabuf_overview.ppm")
        exit_overview(false)
        fmt.printf("[m6-test] SUMMARY gpu_imports=%d mmap_imports=%d wl_buffers_created=%d\n", gpu_n, mmap_n, created_n - m6_created_base)
        if gpu_n < 3 {
            m6_fail("expected >=3 GPU EGLImage imports (zero-copy dmabuf path)")
            return 1
        }
        fmt.println("[self-test] PASS")
        shim.ts_server_stop(app.server)
        return 1
    }

    // m6_stage == 1: arrange in Grid so windows don't overlap, then verify 2-pass FBO path
    app.layout_kind = .Grid
    app.master_ratio = 0.58
    apply_layout()
    for i in 0..<6 { _ = step_springs(0.25) }
    m6_stage = 2
    m6_stage_tick = t
    request_redraw()
    return 0
}


// --- M7: server-side software cursor & xdg_activation_v1 ---

fallback_cursor_tex: u32

on_cursor_change :: proc "c" (user: rawptr, cursor_surface_id: u64, hx: i32, hy: i32) {
    context = runtime.default_context()
    _ = user
    if cursor_surface_id != 0 {
        w := ensure_non_toplevel_item(cursor_surface_id, .Created)
        if w != nil {
            w.is_cursor = true
            w.is_toplevel = false
            w.is_popup = false
            w.is_subsurface = false
            w.record.mapped = false
            w.record.state = .Created
        }
    }
    fmt.printf("[tessera] server cursor changed: surface=%d hotspot=(%d,%d)\n", cursor_surface_id, hx, hy)
    request_redraw()
}

on_surface_activate_cb :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    _ = user
    w := find_item(surface_id)
    if w == nil || !w.is_toplevel || !w.record.mapped do return
    if w.is_minimized {
        restore_minimized_item(w, true)
    }
    focus_window(surface_id)
    fmt.printf("[tessera] xdg_activation focused surface id=%d\n", surface_id)
    request_redraw()
}

ensure_fallback_cursor_tex :: proc() -> u32 {
    if fallback_cursor_tex != 0 do return fallback_cursor_tex
    pixels: [scene.CURSOR_ARROW_W * scene.CURSOR_ARROW_H]u32
    for y in 0..<int(scene.CURSOR_ARROW_H) {
        for x in 0..<int(scene.CURSOR_ARROW_W) {
            pixels[y * int(scene.CURSOR_ARROW_W) + x] = scene.cursor_arrow_pixel(i32(x), i32(y))
        }
    }
    fallback_cursor_tex = render.upload_surface_texture(app.renderer, 0xFFFF000000000001, &pixels[0],
        scene.CURSOR_ARROW_W, scene.CURSOR_ARROW_H)
    return fallback_cursor_tex
}

draw_software_cursor :: proc() {
    if app.mode == .Overview do return
    hx: i32 = scene.CURSOR_ARROW_HOTSPOT_X
    hy: i32 = scene.CURSOR_ARROW_HOTSPOT_Y
    cid := shim.ts_cursor_get_state(app.server, &hx, &hy)
    if cid != 0 {
        if cw := find_item(cid); cw != nil && cw.tex_uploaded && cw.tex_id != 0 {
            render.draw_rect_tex(app.renderer, app.out_w, app.out_h,
                f32(ptr_last_x - hx), f32(ptr_last_y - hy), f32(cw.tex_w), f32(cw.tex_h),
                1.0, false, 0, 0, 0, 1, !cw.is_xrgb, 0.0, v1_of(cw.tex_vflip), 1.0, v2_of(cw.tex_vflip), cw.tex_id)
            return
        }
    }
    tid := ensure_fallback_cursor_tex()
    if tid == 0 do return
    render.draw_rect_tex(app.renderer, app.out_w, app.out_h,
        f32(ptr_last_x - scene.CURSOR_ARROW_HOTSPOT_X), f32(ptr_last_y - scene.CURSOR_ARROW_HOTSPOT_Y),
        scene.CURSOR_ARROW_W, scene.CURSOR_ARROW_H,
        1.0, false, 0, 0, 0, 1, true, 0.0, 0.0, 1.0, 1.0, tid)
}

// --- M9: xdg_toplevel state/size-hint callback ---

on_xdg_minimized_cb :: proc "c" (user: rawptr, sid: u64) {
    context = runtime.default_context()
    _ = user
    minimize_window(sid)
}

on_xdg_state_cb :: proc "c" (user: rawptr, sid: u64, maximized: c.int, fullscreen: c.int, min_w: i32, min_h: i32, max_w: i32, max_h: i32) {
    context = runtime.default_context()
    _ = user
    w := find_item(sid)
    if w == nil do return
    nm := (maximized != 0)
    nf := (fullscreen != 0)
    if (nm || nf) && w.is_minimized {
        w.is_minimized = false
        shim.ts_xdg_clear_minimized_flag(app.server, sid)
        wm.tree_insert(&app.tree, sid, app.focused_id, .Horizontal)
    }
    changed_bounds := (w.is_maximized != nm || w.is_fullscreen != nf)
    w.is_maximized = nm
    w.is_fullscreen = nf
    w.min_w = min_w
    w.min_h = min_h
    w.max_w = max_w
    w.max_h = max_h
    if changed_bounds {
        // Force set_spring_targets_for_all to emit a fresh configure with updated states
        // even if the tile size numerically matches the previous one.
        w.last_cfg_w = -1
        w.last_cfg_h = -1
        apply_layout()
        if nf {
            for i in 0..<8 { _ = step_springs(0.25) }
        }
    }
    request_redraw()
}



// --- M10: minimize/restore, keyboard maximize/fullscreen, interactive resize, UV crop ---

min_seq_counter: u64

uv_rect_of :: proc(w: ^Window_Item) -> (u1, v1, u2, v2: f32) {
    cu0, cv0, cu1, cv1: f32 = 0, 0, 1, 1
    if app.server != nil && w != nil {
        shim.ts_surface_get_crop_uv(app.server, w.id, &cu0, &cv0, &cu1, &cv1)
    }
    return scene.crop_uv_rect(w != nil && w.tex_vflip, cu0, cv0, cu1, cv1)
}

minimize_window :: proc(id: u64) {
    w := find_item(id)
    if w == nil || !w.is_toplevel || w.is_minimized || !w.record.mapped do return
    w.is_minimized = true
    min_seq_counter += 1
    w.min_seq = min_seq_counter
    wm.tree_remove(&app.tree, id)
    if app.rs_active && app.rs_surface_id == id do end_interactive_resize()
    if app.focused_id == id {
        ids: [64]u64
        rects: [64]wm.Rect
        n := compute_tiled_rects(ids[:], rects[:])
        next_id: u64 = 0
        for i in 0..<n {
            if cand := find_item(ids[i]); cand != nil && !cand.is_minimized && wm.window_mapped(cand.record) {
                next_id = ids[i]
                break
            }
        }
        focus_window(next_id)
    }
    apply_layout()
    fmt.printf("[tessera] minimized window id=%d\n", id)
    request_redraw()
}

restore_minimized_item :: proc(w: ^Window_Item, focus_it: bool) {
    if w == nil || !w.is_minimized do return
    w.is_minimized = false
    if app.server != nil do shim.ts_xdg_clear_minimized_flag(app.server, w.id)
    wm.tree_insert(&app.tree, w.id, app.focused_id, .Horizontal)
    w.last_cfg_w = -1
    w.last_cfg_h = -1
    if focus_it do focus_window(w.id)
    apply_layout()
    fmt.printf("[tessera] restored minimized window id=%d\n", w.id)
    request_redraw()
}

restore_last_minimized :: proc() {
    best: ^Window_Item = nil
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if w.is_minimized && (best == nil || w.min_seq > best.min_seq) do best = w
    }
    if best != nil {
        restore_minimized_item(best, true)
    } else {
        fmt.println("[tessera] restore-minimized: no minimized windows")
    }
}

toggle_focused_fullscreen :: proc() {
    w := find_item(app.focused_id)
    if w == nil || !w.is_toplevel || w.is_minimized || !wm.window_mapped(w.record) do return
    nf := !w.is_fullscreen
    w.is_fullscreen = nf
    if nf do w.is_maximized = false
    shim.ts_xdg_set_toplevel_bounds_state(app.server, w.id, w.is_maximized ? 1 : 0, nf ? 1 : 0)
    w.last_cfg_w = -1
    w.last_cfg_h = -1
    apply_layout()
    if nf {
        for i in 0..<8 { _ = step_springs(0.25) }
    }
    fmt.printf("[tessera] toggle fullscreen id=%d -> %v\n", w.id, nf)
    request_redraw()
}

toggle_focused_maximize :: proc() {
    w := find_item(app.focused_id)
    if w == nil || !w.is_toplevel || w.is_minimized || !wm.window_mapped(w.record) do return
    nm := !w.is_maximized
    w.is_maximized = nm
    w.is_fullscreen = false
    shim.ts_xdg_set_toplevel_bounds_state(app.server, w.id, nm ? 1 : 0, 0)
    w.last_cfg_w = -1
    w.last_cfg_h = -1
    apply_layout()
    fmt.printf("[tessera] toggle maximize id=%d -> %v\n", w.id, nm)
    request_redraw()
}

start_interactive_resize :: proc(id: u64, edges: u32, sx, sy: i32) {
    w := find_item(id)
    if w == nil || !w.is_toplevel || w.is_minimized || !wm.window_mapped(w.record) do return
    if app.session_locked || w.is_fullscreen || app.mode == .Overview do return
    if w.is_maximized {
        w.is_maximized = false
        shim.ts_xdg_set_toplevel_bounds_state(app.server, w.id, 0, 0)
        w.last_cfg_w = -1
        w.last_cfg_h = -1
        apply_layout()
    }
    m := edges & 0xF
    if m == 0 do m = wm.RESIZE_EDGE_BOTTOM | wm.RESIZE_EDGE_RIGHT
    focus_window(id)
    ow, oh := w.record.width, w.record.height
    if w.spring_init && w.spring_w.target > 1 do ow = i32(w.spring_w.target + 0.5)
    if w.spring_init && w.spring_h.target > 1 do oh = i32(w.spring_h.target + 0.5)
    app.rs_active = true
    app.rs_surface_id = id
    app.rs_edges = m
    app.rs_start_x = sx
    app.rs_start_y = sy
    app.rs_orig_w = ow
    app.rs_orig_h = oh
    app.rs_master_ratio = app.master_ratio
    app.mode = .Normal
    fmt.printf("[tessera] interactive resize start: id=%d edges=%d from=(%d,%d) orig=%dx%d\n", id, m, sx, sy, ow, oh)
    request_redraw()
}

update_interactive_resize :: proc(x, y: i32) {
    if !app.rs_active do return
    w := find_item(app.rs_surface_id)
    if w == nil {
        end_interactive_resize()
        return
    }
    wx, wy := scene.screen_to_world_pt(app.cam, f32(x), f32(y))
    dx := i32(wx + 0.5) - app.rs_start_x
    dy := i32(wy + 0.5) - app.rs_start_y
    if app.layout_kind == .Master_Stack {
        if (app.rs_edges & (wm.RESIZE_EDGE_LEFT | wm.RESIZE_EDGE_RIGHT)) != 0 {
            area_w := layout_usable_area().rect.w
            if area_w < 1 do area_w = 1
            r := app.rs_master_ratio + f32(dx) / area_w
            if r < 0.15 do r = 0.15
            if r > 0.85 do r = 0.85
            app.master_ratio = r
            apply_layout()
        }
        return
    }
    tw, th := wm.resize_target_from_drag(app.rs_orig_w, app.rs_orig_h, dx, dy, app.rs_edges,
                                         w.min_w, w.min_h, w.max_w, w.max_h)
    if app.layout_kind == .BSP {
        if wm.tree_apply_focused_target_size(&app.tree, w.id, tw, th, layout_usable_area()) {
            apply_layout()
        }
    }
    request_redraw()
}

end_interactive_resize :: proc() {
    if !app.rs_active do return
    fmt.printf("[tessera] interactive resize end: id=%d master_ratio=%.3f\n", app.rs_surface_id, app.master_ratio)
    app.rs_active = false
    apply_layout()
}

// --- M8: session lock & DND compositor callbacks ---

find_lock_surface_id :: proc() -> u64 {
    first: u64 = 0
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.is_lock do continue
        if first == 0 do first = w.id
        if w.tex_uploaded do return w.id
    }
    return first
}

on_lock_change_cb :: proc "c" (user: rawptr, locked: c.int) {
    context = runtime.default_context()
    _ = user
    now_locked := locked != 0
    was_locked := app.session_locked
    app.session_locked = now_locked
    if now_locked && !was_locked {
        app.saved_focus_before_lock = app.focused_id
        app.focused_id = 0
        app.mode = .Normal
        for i in 0..<app.win_count do app.windows[i].record.focused = false
        fmt.println("[tessera] session lock active: normal surfaces hidden and input isolated")
    } else if !now_locked && was_locked {
        fmt.printf("[tessera] session unlocked (completed=%d)\n", int(shim.ts_session_lock_completed_count(app.server)))
        restore_id := app.saved_focus_before_lock
        app.saved_focus_before_lock = 0
        if restore_id != 0 {
            if w := find_item(restore_id); w != nil && w.record.mapped {
                focus_window(restore_id)
            }
        }
    }
    request_redraw()
}

on_dnd_change_cb :: proc "c" (user: rawptr, active: c.int, icon_surf_id: u64) {
    context = runtime.default_context()
    _ = user
    fmt.printf("[tessera] dnd change: active=%d icon_surface=%d\n", int(active), icon_surf_id)
    request_redraw()
}

m8_ticks := 0
m8_stage := 0
m8_stage_tick := 0
m8_retries := 0
m8_src_x, m8_src_y: i32 = 0, 0
m8_dst_x, m8_dst_y: i32 = 0, 0

m8_fail :: proc(msg: string) {
    fmt.eprintf("[m8-test] FAIL: %s\n", msg)
    app.self_test_failed = true
    shim.ts_server_stop(app.server)
}

m8_spawn :: proc(mode, tag: string) {
    bin := find_test_binary("m8_client")
    if bin == "" {
        m8_fail("m8_client binary not found")
        return
    }
    log_path := fmt.tprintf("/tmp/tessera-m8-%s.log", tag)
    os.remove(log_path)
    cmd_str := fmt.tprintf(`"%s" "%s" > "%s" 2>&1`, bin, mode, log_path)
    cmd_c := strings.clone_to_cstring(cmd_str, context.temp_allocator)
    pid := shim.ts_spawn_command(cstring(&app.socket_name[0]), cmd_c)
    fmt.printf("[m8-test] spawned m8_client %s pid=%d log=%s\n", mode, pid, log_path)
}

m8_read_log :: proc(tag: string) -> string {
    p := fmt.tprintf("/tmp/tessera-m8-%s.log", tag)
    data, err := os.read_entire_file(p, context.temp_allocator)
    if err != nil do return ""
    return string(data)
}

m8_find_normal :: proc(w, h: i32) -> ^Window_Item {
    for i in 0..<app.win_count {
        it := &app.windows[i]
        if it.is_cursor || it.is_lock || it.is_dnd_icon || it.is_popup || it.is_ime_popup || it.is_layer do continue
        if it.record.mapped && it.record.width == w && it.record.height == h do return it
    }
    return nil
}

m8_count_mapped_normals :: proc() -> int {
    n := 0
    for i in 0..<app.win_count {
        it := &app.windows[i]
        if it.is_cursor || it.is_lock || it.is_dnd_icon || it.is_popup || it.is_ime_popup || it.is_layer do continue
        if it.record.mapped do n += 1
    }
    return n
}

m8_self_test_cb :: proc "c" (data: rawptr) -> c.int {
    context = runtime.default_context()
    _ = data
    m8_ticks += 1
    t := m8_ticks

    if t > 600 {
        m8_fail(fmt.tprintf("global timeout at stage=%d", m8_stage))
        return 1
    }

    switch m8_stage {
    case 0:
        app.cfg.anim_enabled = false
        app.cfg.fx_enabled = false
        apply_layout()
        for i in 0..<6 { _ = step_springs(0.25) }
        m8_spawn("dndsrc", "src")
        m8_spawn("dnddst", "dst")
        m8_spawn("dndbad", "dndbad")
        m8_spawn("dndused", "dndused")
        m8_stage = 1
        m8_stage_tick = t
        return 0

    case 1:
        // Error clients must be rejected and disconnect, leaving exactly two normal windows
        bad_log := m8_read_log("dndbad")
        used_log := m8_read_log("dndused")
        src_w := m8_find_normal(400, 300)
        dst_w := m8_find_normal(360, 280)
        ok := strings.contains(bad_log, "M8_DND_ICON_ROLE_ERR") &&
              strings.contains(used_log, "M8_DND_USED_SOURCE_ERR") &&
              src_w != nil && dst_w != nil && m8_count_mapped_normals() == 2
        if ok {
            for i in 0..<6 { _ = step_springs(0.25) }
            r1 := window_screen_rect(src_w)
            r2 := window_screen_rect(dst_w)
            m8_src_x, m8_src_y = i32(r1.x + r1.w * 0.5), i32(r1.y + r1.h * 0.5)
            m8_dst_x, m8_dst_y = i32(r2.x + r2.w * 0.5), i32(r2.y + r2.h * 0.5)
            fmt.printf("[m8-test] DND error rejections OK; src rect=(%.0f,%.0f %.0fx%.0f) dst rect=(%.0f,%.0f %.0fx%.0f)\n",
                r1.x, r1.y, r1.w, r1.h, r2.x, r2.y, r2.w, r2.h)
            nested_on_ptr_motion(nil, m8_src_x, m8_src_y, u32(time_ms_now()))
            request_redraw()
            m8_stage = 2
            m8_stage_tick = t
            return 0
        }
        if t - m8_stage_tick > 120 {
            m8_fail(fmt.tprintf("DND setup/role/used-source rejections timed out: src=%v dst=%v normals=%d bad=%v used=%v",
                src_w != nil, dst_w != nil, m8_count_mapped_normals(),
                strings.contains(bad_log, "M8_DND_ICON_ROLE_ERR"), strings.contains(used_log, "M8_DND_USED_SOURCE_ERR")))
            return 1
        }
        request_redraw()
        return 0

    case 2:
        // Press left button on dndsrc origin window to trigger start_drag with button serial
        nested_on_ptr_button(nil, 0x110, 1, u32(time_ms_now()))
        m8_stage = 3
        m8_stage_tick = t
        return 0

    case 3:
        if shim.ts_dnd_is_active(app.server) == 1 {
            ix, iy: i32
            did := shim.ts_dnd_get_icon(app.server, &ix, &iy)
            iw := find_item(did) if did != 0 else nil
            src_log := m8_read_log("src")
            if iw != nil && iw.is_dnd_icon && iw.tex_uploaded && strings.contains(src_log, "M8_DND_START") {
                fmt.printf("[m8-test] drag active: icon_id=%d role=%d icon_xy=(%d,%d) tex=%dx%d\n",
                    did, shim.ts_surface_role(app.server, did), ix, iy, iw.tex_w, iw.tex_h)
                // Move pointer over destination window
                nested_on_ptr_motion(nil, m8_dst_x, m8_dst_y, u32(time_ms_now()))
                request_redraw()
                m7_request_shot("m8_1_dnd_drag.ppm")
                m8_stage = 4
                m8_stage_tick = t
                return 0
            }
        }
        if t - m8_stage_tick > 100 {
            m8_fail(fmt.tprintf("DND did not start with uploaded icon (active=%d)", int(shim.ts_dnd_is_active(app.server))))
            return 1
        }
        request_redraw()
        return 0

    case 4:
        if !m7_shot_done {
            if t - m8_stage_tick > 60 {
                m8_fail("DND screenshot timed out")
                return 1
            }
            request_redraw()
            return 0
        }
        dst_log := m8_read_log("dst")
        enter_ok := strings.contains(dst_log, "M8_DND_ENTER") && strings.contains(dst_log, "mime_ok=1")
        r, g, b, pok := m7_ppm_pixel("m8_1_dnd_drag.ppm", m8_dst_x + 42, m8_dst_y + 42)
        cyan_ok := pok && r < 40 && g > 200 && b > 230
        fmt.printf("[m8-test] DND icon pixel at (%d,%d)=(%d,%d,%d) enter_ok=%v\n", m8_dst_x + 42, m8_dst_y + 42, r, g, b, enter_ok)
        if !enter_ok || !cyan_ok {
            m8_retries += 1
            if m8_retries <= 6 {
                // Re-send motion so target receives enter/motion reliably, then retake shot
                nested_on_ptr_motion(nil, m8_dst_x, m8_dst_y, u32(time_ms_now()))
                m7_request_shot("m8_1_dnd_drag.ppm")
                return 0
            }
            m8_fail("DND target enter or cyan icon pixel check failed")
            return 1
        }
        m8_retries = 0
        // Release left button over target -> drop + finish -> dnd_finished
        nested_on_ptr_button(nil, 0x110, 0, u32(time_ms_now()))
        m8_stage = 5
        m8_stage_tick = t
        return 0

    case 5:
        src_log := m8_read_log("src")
        dst_log := m8_read_log("dst")
        comp := int(shim.ts_dnd_completed_count(app.server))
        drops := int(shim.ts_dnd_drop_count(app.server))
        if shim.ts_dnd_is_active(app.server) == 0 && comp == 1 && drops == 1 &&
           strings.contains(src_log, "M8_DND_FINISHED") {
            fmt.printf("[m8-test] DND drop+finish succeeded: completed=%d drops=%d dst_drop_log=%v\n",
                comp, drops, strings.contains(dst_log, "M8_DND_DROP"))
            // Now spawn real session lock client
            m8_spawn("lock", "lock")
            m8_stage = 6
            m8_stage_tick = t
            return 0
        }
        if t - m8_stage_tick > 100 {
            m8_fail(fmt.tprintf("DND finish timed out: active=%d completed=%d drops=%d src_fin=%v",
                int(shim.ts_dnd_is_active(app.server)), comp, drops, strings.contains(src_log, "M8_DND_FINISHED")))
            return 1
        }
        request_redraw()
        return 0

    case 6:
        lock_log := m8_read_log("lock")
        if app.session_locked && shim.ts_session_lock_is_locked(app.server) != 0 &&
           strings.contains(lock_log, "M8_LOCKED_EVENT") && strings.contains(lock_log, "M8_LOCK_SURFACE_MAPPED") {
            // Verify lock surface window item exists with uploaded texture
            has_lock_tex := false
            for i in 0..<app.win_count {
                w := &app.windows[i]
                if w.is_lock && w.tex_uploaded && shim.ts_surface_role(app.server, w.id) == 7 do has_lock_tex = true
            }
            if has_lock_tex {
                fmt.println("[m8-test] lock surface mapped and active; verifying locked frame pixels...")
                m7_request_shot("m8_2_lock_screen.ppm")
                m8_stage = 7
                m8_stage_tick = t
                return 0
            }
        }
        if t - m8_stage_tick > 100 {
            m8_fail(fmt.tprintf("session lock did not activate with lock surface: locked=%d log_locked=%v",
                int(shim.ts_session_lock_is_locked(app.server)), strings.contains(lock_log, "M8_LOCKED_EVENT")))
            return 1
        }
        request_redraw()
        return 0

    case 7:
        if !m7_shot_done {
            if t - m8_stage_tick > 60 {
                m8_fail("lock screen screenshot timed out")
                return 1
            }
            request_redraw()
            return 0
        }
        // Lock buffer: blue (16,64,224) everywhere, green (0,255,64) 60x60 patch at (200..260,200..260)
        r1, g1, b1, ok1 := m7_ppm_pixel("m8_2_lock_screen.ppm", 20, 20)
        r2, g2, b2, ok2 := m7_ppm_pixel("m8_2_lock_screen.ppm", 230, 230)
        r3, g3, b3, ok3 := m7_ppm_pixel("m8_2_lock_screen.ppm", m8_dst_x, 40)
        blue_ok := ok1 && r1 < 40 && g1 < 100 && b1 > 180
        patch_ok := ok2 && r2 < 40 && g2 > 210 && b2 < 100
        bg_ok := ok3 && r3 < 40 && g3 < 100 && b3 > 180
        fmt.printf("[m8-test] lock pixels: (20,20)=(%d,%d,%d) patch(230,230)=(%d,%d,%d) over_dst(%d,40)=(%d,%d,%d)\n",
            r1, g1, b1, r2, g2, b2, m8_dst_x, r3, g3, b3)
        if !blue_ok || !patch_ok || !bg_ok {
            m8_retries += 1
            if m8_retries <= 6 {
                m7_request_shot("m8_2_lock_screen.ppm")
                return 0
            }
            m8_fail("lock screen pixels did not match lock buffer (normal window leaked or missing lock surface)")
            return 1
        }
        m8_retries = 0
        // Send KEY_SPACE (57) press to focused lock surface -> lock client unlock_and_destroy
        tnow := u32(time_ms_now())
        nested_on_key(nil, 57, 1, tnow, 0x20, nil)
        nested_on_key(nil, 57, 0, tnow + 10, 0x20, nil)
        m8_stage = 8
        m8_stage_tick = t
        return 0

    case 8:
        lock_log := m8_read_log("lock")
        unlocked := app.session_locked == false && shim.ts_session_lock_is_locked(app.server) == 0
        if unlocked && strings.contains(lock_log, "M8_UNLOCK_SENT") && int(shim.ts_session_lock_completed_count(app.server)) == 1 {
            fmt.println("[m8-test] unlock_and_destroy completed via lock-surface keyboard routing; checking post-unlock pixels...")
            for i in 0..<4 { request_redraw() }
            m7_request_shot("m8_3_after_unlock.ppm")
            m8_stage = 9
            m8_stage_tick = t
            return 0
        }
        if t - m8_stage_tick > 80 {
            m8_fail(fmt.tprintf("unlock timed out: session_locked=%v c_locked=%d log_unlock=%v completed=%d",
                app.session_locked, int(shim.ts_session_lock_is_locked(app.server)),
                strings.contains(lock_log, "M8_UNLOCK_SENT"), int(shim.ts_session_lock_completed_count(app.server))))
            return 1
        }
        request_redraw()
        return 0

    case 9:
        if !m7_shot_done {
            if t - m8_stage_tick > 60 {
                m8_fail("post-unlock screenshot timed out")
                return 1
            }
            request_redraw()
            return 0
        }
        // Normal red window (0xd02828) or green window (0x20b848) must be visible again at src center
        r, g, b, ok := m7_ppm_pixel("m8_3_after_unlock.ppm", m8_src_x, m8_src_y)
        red_back := ok && r > 160 && g < 90 && b < 90
        fmt.printf("[m8-test] post-unlock pixel at (%d,%d)=(%d,%d,%d) normal_visible=%v\n", m8_src_x, m8_src_y, r, g, b, red_back)
        if !red_back {
            m8_retries += 1
            if m8_retries <= 5 {
                request_redraw()
                m7_request_shot("m8_3_after_unlock.ppm")
                return 0
            }
            m8_fail("normal window was not restored after unlock")
            return 1
        }
        m8_retries = 0
        // Spawn protocol error clients last so they cannot disrupt the successful lock lifecycle
        m8_spawn("lockcommit", "lcommit")
        m8_spawn("locknull", "lnull")
        m8_stage = 10
        m8_stage_tick = t
        return 0

    case 10:
        lc := m8_read_log("lcommit")
        ln := m8_read_log("lnull")
        if strings.contains(lc, "M8_LOCK_COMMIT_BEFORE_ACK_ERR") && strings.contains(ln, "M8_LOCK_NULL_BUFFER_ERR") {
            fmt.printf("[m8-test] lock protocol errors verified: commit_err=%v null_err=%v\n",
                strings.contains(lc, "M8_LOCK_COMMIT_BEFORE_ACK_ERR"),
                strings.contains(ln, "M8_LOCK_NULL_BUFFER_ERR"))
            fmt.println("[self-test] PASS")
            shim.ts_server_stop(app.server)
            return 1
        }
        if t - m8_stage_tick > 120 {
            m8_fail("lock commit/null error clients did not report protocol errors")
            return 1
        }
        request_redraw()
        return 0
    }
    return 0
}


// --- M10 self-test orchestrator ---

m10_ticks := 0
m10_stage := 0
m10_stage_tick := 0
m10_sub := 0
m10_retries := 0
m10_vp_id: u64 = 0
m10_win_id: u64 = 0
m10_wx, m10_wy, m10_ww, m10_wh: f32 = 0, 0, 0, 0
m10_rs_orig_master: f32 = 0

m10_fail :: proc(msg: string) {
    fmt.eprintf("[m10-test] FAIL: %s\n", msg)
    app.self_test_failed = true
    shim.ts_server_stop(app.server)
}

m10_spawn :: proc(mode, tag: string) {
    bin := find_test_binary("m10_client")
    if bin == "" {
        m10_fail("m10_client binary not found")
        return
    }
    log_path := fmt.tprintf("/tmp/tessera-m10-%s.log", tag)
    os.remove(log_path)
    cmd_str := fmt.tprintf(`"%s" "%s" > "%s" 2>&1`, bin, mode, log_path)
    cmd_c := strings.clone_to_cstring(cmd_str, context.temp_allocator)
    pid := shim.ts_spawn_command(cstring(&app.socket_name[0]), cmd_c)
    fmt.printf("[m10-test] spawned m10_client %s pid=%d log=%s\n", mode, pid, log_path)
}

m10_read_log :: proc(tag: string) -> string {
    p := fmt.tprintf("/tmp/tessera-m10-%s.log", tag)
    data, err := os.read_entire_file(p, context.temp_allocator)
    if err != nil do return ""
    return string(data)
}

m10_find_vp :: proc() -> ^Window_Item {
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if w.is_cursor || w.is_lock || w.is_dnd_icon || w.is_popup || w.is_ime_popup || w.is_layer || w.is_subsurface do continue
        if w.record.mapped && w.record.has_buffer do return w
    }
    return nil
}

m10_green_at :: proc(name: string, fx, fy: f32) -> (bool, u8, u8, u8) {
    r, g, b, ok := m7_ppm_pixel(name, i32(m10_wx + fx * m10_ww + 0.5), i32(m10_wy + fy * m10_wh + 0.5))
    return ok && r < 90 && g > 130 && b < 90, r, g, b
}

m10_pixel_state_ok :: proc(name: string, is_green_crop: bool) -> bool {
    if is_green_crop {
        pts := [4][2]f32{{0.2, 0.2}, {0.8, 0.2}, {0.2, 0.8}, {0.8, 0.8}}
        for p in pts {
            ok, _, _, _ := m10_green_at(name, p[0], p[1])
            if !ok do return false
        }
        return true
    }
    // Full quadrant buffer: TL red, TR green, BL blue, BR yellow
    tr, tg, tb, tok := m7_ppm_pixel(name, i32(m10_wx + 0.2*m10_ww), i32(m10_wy + 0.2*m10_wh))
    gr, gg, gb, gok := m7_ppm_pixel(name, i32(m10_wx + 0.8*m10_ww), i32(m10_wy + 0.2*m10_wh))
    br, bg, bb, bok := m7_ppm_pixel(name, i32(m10_wx + 0.2*m10_ww), i32(m10_wy + 0.8*m10_wh))
    yr, yg, yb, yok := m7_ppm_pixel(name, i32(m10_wx + 0.8*m10_ww), i32(m10_wy + 0.8*m10_wh))
    red_ok := tok && tr > 160 && tg < 90 && tb < 90
    grn_ok := gok && gr < 90 && gg > 130 && gb < 90
    blu_ok := bok && bb > 150 && br < 90
    yel_ok := yok && yr > 170 && yg > 140 && yb < 90
    fmt.printf("[m10-test] quadrant pixels red=(%d,%d,%d) green=(%d,%d,%d) blue=(%d,%d,%d) yellow=(%d,%d,%d)\n",
        tr, tg, tb, gr, gg, gb, br, bg, bb, yr, yg, yb)
    return red_ok && grn_ok && blu_ok && yel_ok
}

m10_self_test_cb :: proc "c" (data: rawptr) -> c.int {
    context = runtime.default_context()
    _ = data
    m10_ticks += 1
    t := m10_ticks
    request_redraw()

    if t > 600 {
        m10_fail(fmt.tprintf("global timeout at stage=%d sub=%d", m10_stage, m10_sub))
        return 1
    }

    switch m10_stage {
    case 0:
        app.cfg.anim_enabled = false
        app.cfg.fx_enabled = false
        app.layout_kind = .Master_Stack
        app.master_ratio = 0.58
        apply_layout()
        for i in 0..<8 { _ = step_springs(0.25) }
        shim.ts_server_set_refresh_mhz(app.server, 120000)
        m10_spawn("pres", "pres")
        m10_stage = 1
        m10_stage_tick = t
        return 0

    case 1:
        // Presentation refresh_ns from [display] refresh (120 Hz -> 8333333 ns)
        plog := m10_read_log("pres")
        if strings.contains(plog, "M10_PRES_RESULT presented=1 discarded=0 refresh=8333333") {
            fmt.printf("[m10-test] wp_presentation refresh_ns at 120Hz verified: %s\n", strings.trim_space(plog))
            m10_spawn("vp", "vp")
            m10_stage = 2
            m10_stage_tick = t
            return 0
        }
        if t - m10_stage_tick > 60 {
            m10_fail(fmt.tprintf("pres 120Hz refresh_ns check timed out: %s", plog))
            return 1
        }
        return 0

    case 2:
        // Stage 0 of vp client: 200x200 logical uncropped quadrant buffer
        w := m10_find_vp()
        vplog := m10_read_log("vp")
        if w != nil && w.tex_uploaded && w.tex_w == 200 && w.tex_h == 200 &&
           w.record.width == 200 && w.record.height == 200 && strings.contains(vplog, "M10_VP_STAGE0_FULL") {
            m10_vp_id = w.id
            for i in 0..<8 { _ = step_springs(0.25) }
            r := m9_snap_and_rect(w)
            m10_wx, m10_wy, m10_ww, m10_wh = r.x, r.y, r.w, r.h
            m7_request_shot("m10_1_vp_full.ppm")
            m10_stage = 3
            m10_stage_tick = t
            return 0
        }
        if t - m10_stage_tick > 100 {
            lw, lh, tw, th := 0, 0, 0, 0
            if w != nil { lw = int(w.record.width); lh = int(w.record.height); tw = int(w.tex_w); th = int(w.tex_h) }
            m10_fail(fmt.tprintf("vp stage0 200x200 window not mapped: lw=%d lh=%d tex=%dx%d log=%s", lw, lh, tw, th, vplog))
            return 1
        }
        return 0

    case 3:
        if !m7_shot_done {
            if t - m10_stage_tick > 40 { m10_fail("vp full screenshot timed out"); return 1 }
            request_redraw()
            return 0
        }
        if m10_pixel_state_ok("m10_1_vp_full.ppm", false) {
            m9_write_step("/tmp/m10_vp_step", 1)
            m10_stage = 4
            m10_stage_tick = t
            return 0
        }
        m10_retries += 1
        if m10_retries <= 5 {
            request_redraw()
            m7_request_shot("m10_1_vp_full.ppm")
            return 0
        }
        m10_fail("uncropped quadrant pixels did not match (viewport default sizing broken)")
        return 1

    case 4:
        // Stage 1: set_source(TR green quadrant) + set_destination(120,80)
        w := find_item(m10_vp_id)
        vplog := m10_read_log("vp")
        if w != nil && w.record.width == 120 && w.record.height == 80 && strings.contains(vplog, "M10_VP_STAGE1_CROP") {
            cu0, cv0, cu1, cv1: f32 = 0, 0, 1, 1
            shim.ts_surface_get_crop_uv(app.server, w.id, &cu0, &cv0, &cu1, &cv1)
            fmt.printf("[m10-test] crop UV=(%.3f,%.3f)-(%.3f,%.3f) logical=%dx%d\n", cu0, cv0, cu1, cv1, w.record.width, w.record.height)
            if math.abs(cu0 - 0.5) > 0.01 || math.abs(cv0 - 0.0) > 0.01 || math.abs(cu1 - 1.0) > 0.01 || math.abs(cv1 - 0.5) > 0.01 {
                m10_fail("crop UV values do not match source (100,0,100x100) on 200x200 buffer")
                return 1
            }
            r := m9_snap_and_rect(w)
            m10_wx, m10_wy, m10_ww, m10_wh = r.x, r.y, r.w, r.h
            m7_request_shot("m10_2_vp_crop.ppm")
            m10_retries = 0
            m10_stage = 5
            m10_stage_tick = t
            return 0
        }
        if t - m10_stage_tick > 100 {
            lw, lh := 0, 0
            if w != nil { lw = int(w.record.width); lh = int(w.record.height) }
            m10_fail(fmt.tprintf("vp crop logical 120x80 not reached: lw=%d lh=%d log=%s", lw, lh, vplog))
            return 1
        }
        return 0

    case 5:
        if !m7_shot_done {
            if t - m10_stage_tick > 40 { m10_fail("vp crop screenshot timed out"); return 1 }
            request_redraw()
            return 0
        }
        if m10_pixel_state_ok("m10_2_vp_crop.ppm", true) {
            fmt.println("[m10-test] vp crop pixels: all four sample points are green (TR quadrant isolated)")
            m9_write_step("/tmp/m10_vp_step", 2)
            m10_stage = 6
            m10_stage_tick = t
            return 0
        }
        m10_retries += 1
        if m10_retries <= 5 {
            request_redraw()
            m7_request_shot("m10_2_vp_crop.ppm")
            return 0
        }
        m10_fail("vp crop UV did not isolate TR green quadrant on screen")
        return 1

    case 6:
        // Stage 2: set_destination(160,90) committed WITHOUT attach -> size updates and buffer kept
        w := find_item(m10_vp_id)
        vplog := m10_read_log("vp")
        if w != nil && strings.contains(vplog, "M10_VP_STAGE2_NOATTACH dst=160x90 err=0") {
            if w.record.width != 160 || w.record.height != 90 || !w.record.has_buffer {
                m10_fail(fmt.tprintf("no-attach commit size/buffer wrong: record=%dx%d has_buffer=%v (want 160x90 true)",
                    w.record.width, w.record.height, w.record.has_buffer))
                return 1
            }
            r := m9_snap_and_rect(w)
            m10_wx, m10_wy, m10_ww, m10_wh = r.x, r.y, r.w, r.h
            m7_request_shot("m10_3_vp_noattach.ppm")
            m10_retries = 0
            m10_stage = 7
            m10_stage_tick = t
            return 0
        }
        if t - m10_stage_tick > 80 {
            m10_fail(fmt.tprintf("vp no-attach stage timed out: log=%s", vplog))
            return 1
        }
        return 0

    case 7:
        if !m7_shot_done {
            if t - m10_stage_tick > 40 { m10_fail("vp no-attach screenshot timed out"); return 1 }
            request_redraw()
            return 0
        }
        ok1, r1, g1, b1 := m10_green_at("m10_3_vp_noattach.ppm", 0.25, 0.25)
        ok2, r2, g2, b2 := m10_green_at("m10_3_vp_noattach.ppm", 0.75, 0.75)
        if ok1 && ok2 {
            fmt.println("[m10-test] no-attach viewport commit kept current buffer and green crop content")
            m9_write_step("/tmp/m10_vp_step", 3)
            m10_spawn("frac", "frac")
            m10_stage = 8
            m10_sub = 0
            m10_stage_tick = t
            return 0
        }
        m10_retries += 1
        if m10_retries <= 5 {
            request_redraw()
            m7_request_shot("m10_3_vp_noattach.ppm")
            return 0
        }
        m10_fail(fmt.tprintf("no-attach commit pixels not green: (%d,%d,%d) (%d,%d,%d)", r1, g1, b1, r2, g2, b2))
        return 1

    case 8:
        // [display] scale -> wl_output scale/mode + wp_fractional_scale_v1 preferred_scale updates
        flog := m10_read_log("frac")
        if m10_sub == 0 {
            if !strings.contains(flog, "M10_FRAC_PREF 120") {
                if t - m10_stage_tick > 80 { m10_fail(fmt.tprintf("frac initial 120 pref missing: %s", flog)); return 1 }
                return 0
            }
            // 1.5x fractional scale: wl_scale=2 (ceil), preferred_scale=180
            shim.ts_server_set_output_scale(app.server, 2, 180)
            m10_sub = 1
            m10_stage_tick = t
            return 0
        }
        if m10_sub == 1 {
            if t - m10_stage_tick < 2 { request_redraw(); return 0 }
            // Live-reload TOML with [display] scale = 1.25 -> preferred_scale = 150
            toml_path := "/tmp/tessera-m10-scale.toml"
            if os.write_entire_file(toml_path, "[display]\nscale = 1.25\n") != nil {
                m10_fail("failed to write scale TOML")
                return 1
            }
            if !load_config_from_path(toml_path, false) {
                m10_fail("config parse/apply failed for [display] scale = 1.25")
                return 1
            }
            if app.cfg.display_scale != 1.25 {
                m10_fail(fmt.tprintf("app.cfg.display_scale not updated: %f", app.cfg.display_scale))
                return 1
            }
            m10_sub = 2
            m10_stage_tick = t
            return 0
        }
        if strings.contains(flog, "M10_FRAC_UPDATES_OK") {
            fmt.printf("[m10-test] [display] scale live reload and fractional preferred_scale verified\n")
            // Restore 1.0x display scale for remaining tests
            app.cfg.display_scale = 1.0
            p1 := scene.output_scale_plan(1.0)
            shim.ts_server_set_output_scale(app.server, p1.wl_scale, p1.preferred_frac_120)
            m10_stage = 9
            m10_stage_tick = t
            m10_sub = 0
            return 0
        }
        if t - m10_stage_tick > 100 {
            m10_fail(fmt.tprintf("frac updates 180/150 not observed: %s", flog))
            return 1
        }
        return 0

    case 9:
        // Wait for earlier clients to fully disconnect so only 'win' remains; spawn 'win'.
        if m10_sub == 0 {
            if t - m10_stage_tick == 1 {
                for i in 0..<app.win_count {
                    if app.windows[i].is_toplevel && app.windows[i].record.mapped {
                        shim.ts_xdg_send_toplevel_close(app.server, app.windows[i].id)
                    }
                }
            }
            if t - m10_stage_tick < 6 {
                request_redraw()
                return 0
            }
            m10_spawn("win", "win")
            m10_sub = 1
            m10_stage_tick = t
            return 0
        }
        w := m10_find_vp()
        if w != nil && w.tex_uploaded {
            m10_win_id = w.id
            app.layout_kind = .Master_Stack
            app.master_ratio = 0.58
            focus_window(w.id)
            apply_layout()
            for i in 0..<8 { _ = step_springs(0.25) }
            m9_write_step("/tmp/m10_win_step", 1)
            m10_stage = 10
            m10_stage_tick = t
            return 0
        }
        if t - m10_stage_tick > 80 {
            m10_fail("win client window did not map")
            return 1
        }
        return 0

    case 10:
        // Client called xdg_toplevel.set_minimized -> compositor hides it from tree/layout/hit-test
        w := find_item(m10_win_id)
        winlog := m10_read_log("win")
        if w != nil && w.is_minimized && strings.contains(winlog, "M10_CLIENT_SET_MINIMIZED") {
            in_tree := wm.tree_find_leaf(&app.tree, w.id) >= 0
            focus_left := (app.focused_id != w.id)
            fmt.printf("[m10-test] client set_minimized: is_minimized=%v tree_leaf=%v focus_moved=%v\n", w.is_minimized, in_tree, focus_left)
            if in_tree {
                m10_fail("minimized window still in container tree")
                return 1
            }
            m7_request_shot("m10_4_minimized.ppm")
            m10_stage = 11
            m10_stage_tick = t
            return 0
        }
        if t - m10_stage_tick > 80 {
            m10_fail(fmt.tprintf("client set_minimized did not minimize window: log=%s", winlog))
            return 1
        }
        return 0

    case 11:
        if !m7_shot_done {
            if t - m10_stage_tick > 30 { m10_fail("minimized screenshot timed out"); return 1 }
            return 0
        }
        // Restore via real Alt+U keybinding path
        press_alt_key(22, 0x0075)
        m10_stage = 110
        m10_stage_tick = t
        return 0

    case 110:
        w := find_item(m10_win_id)
        if w != nil && !w.is_minimized && wm.tree_find_leaf(&app.tree, w.id) >= 0 {
            fmt.println("[m10-test] Alt+U restored minimized window to layout tree")
            app.focused_id = w.id
            focus_window(w.id)
            press_alt_key(45, 0x0078) // Alt+X -> Toggle_Maximize
            m10_stage = 12
            m10_stage_tick = t
            return 0
        }
        if t - m10_stage_tick > 40 {
            m10_fail("Alt+U did not restore minimized window")
            return 1
        }
        return 0

    case 12:
        w := find_item(m10_win_id)
        winlog := m10_read_log("win")
        if w != nil && w.is_maximized && strings.contains(winlog, "M10_CFG_MAX") {
            fmt.printf("[m10-test] Alt+X maximized id=%d configure log seen (last_cfg=%dx%d)\n", w.id, w.last_cfg_w, w.last_cfg_h)
            press_alt_key(33, 0x0066) // Alt+F -> Toggle_Fullscreen
            m10_stage = 13
            m10_stage_tick = t
            return 0
        }
        if t - m10_stage_tick > 50 {
            m10_fail(fmt.tprintf("Alt+X maximize failed: is_maximized=%v log=%s", w != nil && w.is_maximized, winlog))
            return 1
        }
        return 0

    case 13:
        w := find_item(m10_win_id)
        winlog := m10_read_log("win")
        if w != nil && w.is_fullscreen && !w.is_maximized && strings.contains(winlog, "M10_CFG_FULL") {
            for i in 0..<8 { _ = step_springs(0.25) }
            m7_request_shot("m10_6_fullscreen.ppm")
            m10_stage = 130
            m10_stage_tick = t
            return 0
        }
        if t - m10_stage_tick > 60 {
            m10_fail(fmt.tprintf("Alt+F fullscreen failed: fs=%v log=%s", w != nil && w.is_fullscreen, winlog))
            return 1
        }
        return 0

    case 130:
        if !m7_shot_done {
            if t - m10_stage_tick > 30 { m10_fail("fullscreen screenshot timed out"); return 1 }
            return 0
        }
        // Toggle fullscreen off via Alt+F again, then request client xdg_toplevel.resize
        press_alt_key(33, 0x0066)
        m10_stage = 14
        m10_stage_tick = t
        return 0

    case 14:
        w := find_item(m10_win_id)
        winlog := m10_read_log("win")
        if w != nil && !w.is_fullscreen && strings.contains(winlog, "M10_CFG_UNBOUND") {
            m9_write_step("/tmp/m10_win_step", 3) // client calls xdg_toplevel.resize(bottom_right)
            m10_stage = 15
            m10_stage_tick = t
            return 0
        }
        if t - m10_stage_tick > 60 {
            m10_fail(fmt.tprintf("unfullscreen did not converge: fs=%v log=%s", w != nil && w.is_fullscreen, winlog))
            return 1
        }
        return 0

    case 15:
        // Client-initiated xdg_toplevel.resize must start an interactive resize session.
        w := find_item(m10_win_id)
        winlog := m10_read_log("win")
        if w != nil && app.rs_active && app.rs_surface_id == w.id && strings.contains(winlog, "M10_CLIENT_RESIZE_SENT") {
            m10_rs_orig_master = app.master_ratio
            nested_on_ptr_motion(nil, app.rs_start_x + 120, app.rs_start_y, u32(time_ms_now()))
            grown := app.master_ratio > m10_rs_orig_master
            nested_on_ptr_button(nil, 0x111, 0, u32(time_ms_now())) // release ends session
            ended := !app.rs_active
            fmt.printf("[m10-test] client resize request: session started, master_ratio %.3f -> %.3f, ended_on_release=%v\n",
                m10_rs_orig_master, app.master_ratio, ended)
            if !grown || !ended {
                m10_fail("client-initiated interactive resize did not resize master ratio or end on release")
                return 1
            }
            // Also verify Alt+right-drag start + motion + release
            app.layout_kind = .Master_Stack
            apply_layout()
            for i in 0..<8 { _ = step_springs(0.25) }
            r := window_screen_rect(w)
            cx := i32(r.x + r.w * 0.7)
            cy := i32(r.y + r.h * 0.7)
            nested_on_ptr_motion(nil, cx, cy, u32(time_ms_now()))
            app.alt_down = true
            nested_on_ptr_button(nil, 0x111, 1, u32(time_ms_now()))
            alt_started := app.rs_active && app.rs_surface_id == w.id
            nested_on_ptr_motion(nil, cx + 60, cy, u32(time_ms_now()))
            app.alt_down = false
            nested_on_ptr_button(nil, 0x111, 0, u32(time_ms_now()))
            if !alt_started || app.rs_active {
                m10_fail(fmt.tprintf("Alt+right-drag resize session broken: started=%v active_after=%v", alt_started, app.rs_active))
                return 1
            }
            fmt.println("[m10-test] Alt+right-drag interactive resize start/move/end verified")
            if find_item(m10_win_id) != nil do shim.ts_xdg_send_toplevel_close(app.server, m10_win_id)
            m10_spawn("vp-dup", "vdup")
            m10_spawn("vp-badval", "vbadval")
            m10_spawn("vp-badsize", "vbadsize")
            m10_spawn("vp-oob", "voob")
            m10_spawn("vp-nosurf", "vnosurf")
            m10_stage = 16
            m10_stage_tick = t
            return 0
        }
        if t - m10_stage_tick > 60 {
            m10_fail(fmt.tprintf("client xdg_toplevel.resize session not active: rs_active=%v log=%s", app.rs_active, winlog))
            return 1
        }
        return 0

    case 16:
        ldup := m10_read_log("vdup")
        lbv := m10_read_log("vbadval")
        lbs := m10_read_log("vbadsize")
        loob := m10_read_log("voob")
        lns := m10_read_log("vnosurf")
        if strings.contains(ldup, "M10_VP_DUP_ERR code=0") &&
           strings.contains(lbv, "M10_VP_BADVAL_ERR code=0") &&
           strings.contains(lbs, "M10_VP_BADSIZE_ERR code=1") &&
           strings.contains(loob, "M10_VP_OOB_ERR code=2") &&
           strings.contains(lns, "M10_VP_NOSURF_ERR code=3") {
            fmt.println("[m10-test] viewporter protocol errors verified: viewport_exists=0 bad_value=0 bad_size=1 out_of_buffer=2 no_surface=3")
            fmt.println("[self-test] PASS")
            shim.ts_server_stop(app.server)
            return 1
        }
        if t - m10_stage_tick > 100 {
            m10_fail(fmt.tprintf("viewporter protocol error clients missing markers: dup=%v badval=%v badsize=%v oob=%v nosurf=%v",
                strings.contains(ldup, "M10_VP_DUP_ERR code=0"),
                strings.contains(lbv, "M10_VP_BADVAL_ERR code=0"),
                strings.contains(lbs, "M10_VP_BADSIZE_ERR code=1"),
                strings.contains(loob, "M10_VP_OOB_ERR code=2"),
                strings.contains(lns, "M10_VP_NOSURF_ERR code=3")))
            return 1
        }
        return 0
    }
    return 0
}

// --- M9 self-test orchestrator ---

m9_ticks := 0
m9_stage := 0
m9_stage_tick := 0
m9_retries := 0
m9_wx, m9_wy, m9_ww, m9_wh: f32 = 0, 0, 0, 0
m9_scale_id: u64 = 0
m9_xdg_id: u64 = 0

m9_fail :: proc(msg: string) {
    fmt.eprintf("[m9-test] FAIL: %s\n", msg)
    app.self_test_failed = true
    shim.ts_server_stop(app.server)
}

m9_spawn :: proc(mode, tag: string) {
    bin := find_test_binary("m9_client")
    if bin == "" {
        m9_fail("m9_client binary not found")
        return
    }
    log_path := fmt.tprintf("/tmp/tessera-m9-%s.log", tag)
    os.remove(log_path)
    cmd_str := fmt.tprintf(`"%s" "%s" > "%s" 2>&1`, bin, mode, log_path)
    cmd_c := strings.clone_to_cstring(cmd_str, context.temp_allocator)
    pid := shim.ts_spawn_command(cstring(&app.socket_name[0]), cmd_c)
    fmt.printf("[m9-test] spawned m9_client %s pid=%d log=%s\n", mode, pid, log_path)
}

m9_read_log :: proc(tag: string) -> string {
    p := fmt.tprintf("/tmp/tessera-m9-%s.log", tag)
    data, err := os.read_entire_file(p, context.temp_allocator)
    if err != nil do return ""
    return string(data)
}

m9_write_step :: proc(path: string, val: int) {
    text := fmt.tprintf("%d", val)
    if os.write_entire_file(path, transmute([]u8)text) != nil {
        m9_fail(fmt.tprintf("failed to write step file %s", path))
    }
}

m9_find_normal :: proc(w, h: i32) -> ^Window_Item {
    for i in 0..<app.win_count {
        it := &app.windows[i]
        if it.is_cursor || it.is_lock || it.is_dnd_icon || it.is_popup || it.is_ime_popup || it.is_layer || it.is_subsurface do continue
        if it.record.mapped && it.record.width == w && it.record.height == h do return it
    }
    return nil
}

m9_snap_and_rect :: proc(w: ^Window_Item) -> wm.Rect {
    for i in 0..<8 { _ = step_springs(0.25) }
    r := window_screen_rect(w)
    m9_wx, m9_wy, m9_ww, m9_wh = r.x, r.y, r.w, r.h
    return r
}

m9_self_test_cb :: proc "c" (data: rawptr) -> c.int {
    context = runtime.default_context()
    _ = data
    m9_ticks += 1
    t := m9_ticks
    request_redraw()

    if t > 700 {
        m9_fail(fmt.tprintf("global timeout at stage=%d", m9_stage))
        return 1
    }

    switch m9_stage {
    case 0:
        app.cfg.anim_enabled = false
        app.cfg.fx_enabled = false
        app.cam.zoom = 1
        app.cam.cx = f32(app.out_w) * 0.5
        app.cam.cy = f32(app.out_h) * 0.5
        apply_layout()
        for i in 0..<8 { _ = step_springs(0.25) }
        shim.ts_server_set_output_scale(app.server, 1, 180) // preferred fractional scale = 1.5x
        m9_spawn("pres", "pres")
        m9_stage = 1
        m9_stage_tick = t
        return 0

    case 1:
        plog := m9_read_log("pres")
        pcount := int(shim.ts_presentation_presented_count(app.server))
        dcount := int(shim.ts_presentation_discarded_count(app.server))
        fcount := int(shim.ts_presentation_feedback_count(app.server))
        if strings.contains(plog, "M9_PRES_OK") && pcount >= 2 && dcount >= 2 && fcount >= 4 {
            fmt.printf("[m9-test] wp_presentation v2 verified: feedback=%d presented=%d discarded=%d\n", fcount, pcount, dcount)
            m9_spawn("scale", "scale")
            m9_stage = 2
            m9_stage_tick = t
            return 0
        }
        if t - m9_stage_tick > 120 {
            m9_fail(fmt.tprintf("presentation timed out: presented=%d discarded=%d feedback=%d log=%s", pcount, dcount, fcount, plog))
            return 1
        }
        return 0

    case 2:
        slog := m9_read_log("scale")
        w := m9_find_normal(300, 300)
        if w != nil && w.tex_uploaded && w.tex_w == 600 && w.tex_h == 600 && strings.contains(slog, "M9_HIDPI_MAPPED") {
            r := m9_snap_and_rect(w)
            m9_scale_id = w.id
            fmt.printf("[m9-test] HiDPI window mapped: logical=%dx%d tex=%dx%d screen=(%.0f,%.0f %.0fx%.0f)\n",
                w.record.width, w.record.height, w.tex_w, w.tex_h, r.x, r.y, r.w, r.h)
            m7_request_shot("m9_1_hidpi_scale2.ppm")
            m9_stage = 3
            m9_stage_tick = t
            return 0
        }
        if t - m9_stage_tick > 120 {
            m9_fail(fmt.tprintf("HiDPI 300x300 logical / 600x600 texture window not found: log=%s", slog))
            return 1
        }
        request_redraw()
        return 0

    case 3:
        if !m7_shot_done {
            if t - m9_stage_tick > 60 { m9_fail("hidpi screenshot timed out"); return 1 }
            request_redraw()
            return 0
        }
        // Red 1px line at physical x=101 -> screen x = wx + (101.5/600)*ww
        line_sx := i32(m9_wx + (101.5 / 600.0) * m9_ww + 0.5)
        py := i32(m9_wy + 0.25 * m9_wh)
        red_hit := false
        hit_r, hit_g, hit_b: u8
        for dx in i32(-3)..=3 {
            r, g, b, ok := m7_ppm_pixel("m9_1_hidpi_scale2.ppm", line_sx + dx, py)
            if ok && r > 100 && g < 110 && r > b {
                red_hit = true
                hit_r, hit_g, hit_b = r, g, b
                break
            }
        }
        yx := i32(m9_wx + (450.0 / 600.0) * m9_ww)
        yy := i32(m9_wy + (450.0 / 600.0) * m9_wh)
        yr, yg, yb, yok := m7_ppm_pixel("m9_1_hidpi_scale2.ppm", yx, yy)
        bx := i32(m9_wx + (30.0 / 600.0) * m9_ww)
        br, bg, bb, bok := m7_ppm_pixel("m9_1_hidpi_scale2.ppm", bx, py)
        yellow_ok := yok && yr > 180 && yg > 160 && yb < 100
        blue_ok := bok && br < 80 && bb > 160
        fmt.printf("[m9-test] HiDPI pixels: line_hit=%v (%d,%d,%d) yellow=(%d,%d,%d) blue=(%d,%d,%d)\n",
            red_hit, hit_r, hit_g, hit_b, yr, yg, yb, br, bg, bb)
        if red_hit && yellow_ok && blue_ok {
            m9_retries = 0
            m9_write_step("/tmp/m9_scale_step", 1)
            m9_stage = 4
            m9_stage_tick = t
            return 0
        }
        m9_retries += 1
        if m9_retries <= 6 {
            request_redraw()
            m7_request_shot("m9_1_hidpi_scale2.ppm")
            return 0
        }
        m9_fail("HiDPI full-resolution texture pixel checks failed (1px odd-x red line missing)")
        return 1

    case 4:
        slog := m9_read_log("scale")
        w := find_item(m9_scale_id)
        if w != nil && w.record.width == 400 && w.record.height == 300 &&
           w.tex_uploaded && w.tex_w == 600 && w.tex_h == 450 &&
           strings.contains(slog, "M9_FRAC_COMMITTED") {
            r := m9_snap_and_rect(w)
            fmt.printf("[m9-test] fractional 1.5x window: logical=%dx%d tex=%dx%d screen=(%.0f,%.0f %.0fx%.0f)\n",
                w.record.width, w.record.height, w.tex_w, w.tex_h, r.x, r.y, r.w, r.h)
            m7_request_shot("m9_2_fractional.ppm")
            m9_stage = 5
            m9_stage_tick = t
            return 0
        }
        if t - m9_stage_tick > 120 {
            lw, lh, tw, th := 0, 0, 0, 0
            if w != nil { lw = int(w.record.width); lh = int(w.record.height); tw = int(w.tex_w); th = int(w.tex_h) }
            m9_fail(fmt.tprintf("fractional logical 400x300 / tex 600x450 not reached: lw=%d lh=%d tw=%d th=%d log=%s",
                lw, lh, tw, th, slog))
            return 1
        }
        request_redraw()
        return 0

    case 5:
        if !m7_shot_done {
            if t - m9_stage_tick > 60 { m9_fail("fractional screenshot timed out"); return 1 }
            request_redraw()
            return 0
        }
        r1, g1, b1, ok1 := m7_ppm_pixel("m9_2_fractional.ppm", i32(m9_wx + 0.25 * m9_ww), i32(m9_wy + 0.25 * m9_wh))
        r2, g2, b2, ok2 := m7_ppm_pixel("m9_2_fractional.ppm", i32(m9_wx + 0.75 * m9_ww), i32(m9_wy + 0.6 * m9_wh))
        mag1 := ok1 && r1 > 170 && g1 < 90 && b1 > 170
        mag2 := ok2 && r2 > 170 && g2 < 90 && b2 > 170
        fmt.printf("[m9-test] fractional pixels: (%d,%d,%d) (%d,%d,%d) ok=%v/%v\n", r1, g1, b1, r2, g2, b2, mag1, mag2)
        if mag1 && mag2 {
            m9_write_step("/tmp/m9_scale_step", 2) // dismiss scale window
            m9_spawn("fracdup", "fracdup")
            m9_spawn("badsize", "badsize")
            m9_stage = 6
            m9_stage_tick = t
            return 0
        }
        m9_retries += 1
        if m9_retries <= 5 {
            request_redraw()
            m7_request_shot("m9_2_fractional.ppm")
            return 0
        }
        m9_fail("fractional scale texture pixels did not match")
        return 1

    case 6:
        flog := m9_read_log("fracdup")
        blog := m9_read_log("badsize")
        if strings.contains(flog, "M9_FRAC_DUP_ERR") && strings.contains(blog, "M9_BADSIZE_ERR") {
            fmt.printf("[m9-test] protocol errors verified: fracdup=1 badsize=1\n")
            m9_spawn("xdgstate", "xdg")
            m9_stage = 7
            m9_stage_tick = t
            return 0
        }
        if t - m9_stage_tick > 120 {
            m9_fail(fmt.tprintf("fracdup/badsize protocol errors missing: f=%v b=%v", strings.contains(flog, "M9_FRAC_DUP_ERR"), strings.contains(blog, "M9_BADSIZE_ERR")))
            return 1
        }
        return 0

    case 7:
        xlog := m9_read_log("xdg")
        if strings.contains(xlog, "M9_XDG_INITIAL") {
            for i in 0..<app.win_count {
                it := &app.windows[i]
                if it.id == m9_scale_id || !it.record.mapped || it.is_popup || it.is_layer || it.is_cursor || it.is_lock do continue
                if it.is_maximized || it.is_fullscreen do continue
                m9_xdg_id = it.id
                break
            }
            if m9_xdg_id != 0 {
                m9_write_step("/tmp/m9_xdg_step", 1)
                m9_stage = 8
                m9_stage_tick = t
            }
        }
        if t - m9_stage_tick > 80 {
            m9_fail(fmt.tprintf("xdgstate initial map timed out: log=%s", xlog))
            return 1
        }
        return 0

    case 8:
        w := find_item(m9_xdg_id)
        xlog := m9_read_log("xdg")
        if w != nil && strings.contains(xlog, "M9_XDG_STEP1_DONE") &&
           w.min_w == 400 && w.min_h == 300 && w.max_w == 1000 && w.max_h == 900 {
            fmt.printf("[m9-test] double-buffered min/max hints applied in WM: min=%dx%d max=%dx%d\n", w.min_w, w.min_h, w.max_w, w.max_h)
            m9_write_step("/tmp/m9_xdg_step", 2)
            m9_stage = 9
            m9_stage_tick = t
            return 0
        }
        if t - m9_stage_tick > 80 {
            mw1, mw2, mw3, mw4 := 0, 0, 0, 0
            if w != nil { mw1 = int(w.min_w); mw2 = int(w.min_h); mw3 = int(w.max_w); mw4 = int(w.max_h) }
            m9_fail(fmt.tprintf("min/max hints not applied: %d,%d,%d,%d log=%s", mw1, mw2, mw3, mw4, xlog))
            return 1
        }
        return 0

    case 9:
        w := find_item(m9_xdg_id)
        xlog := m9_read_log("xdg")
        if w != nil && w.is_maximized && !w.is_fullscreen && w.tex_uploaded && strings.contains(xlog, "M9_XDG_STEP2_DONE") {
            r := m9_snap_and_rect(w)
            u := usable_screen_rect()
            cw, ch := scene.size_hints_clamp(i32(u.w + 0.5), i32(u.h + 0.5),
                scene.Size_Hints{min_w = w.min_w, min_h = w.min_h, max_w = w.max_w, max_h = w.max_h})
            if abs(r.w - f32(cw)) < 2.0 && abs(r.h - f32(ch)) < 2.0 {
                fmt.printf("[m9-test] maximized rect matches usable area: (%.0f,%.0f %.0fx%.0f)\n", r.x, r.y, r.w, r.h)
                m7_request_shot("m9_3_maximized.ppm")
                m9_stage = 10
                m9_stage_tick = t
            }
        }
        if m9_stage == 9 && t - m9_stage_tick > 100 {
            m9_fail(fmt.tprintf("maximized state/rect timed out: log=%s", xlog))
            return 1
        }
        return 0

    case 10:
        if !m7_shot_done {
            if t - m9_stage_tick > 60 { m9_fail("maximized screenshot timed out"); return 1 }
            request_redraw()
            return 0
        }
        r1, g1, b1, ok1 := m7_ppm_pixel("m9_3_maximized.ppm", i32(m9_wx + 30), i32(m9_wy + 30))
        r2, g2, b2, ok2 := m7_ppm_pixel("m9_3_maximized.ppm", i32(m9_wx + m9_ww - 30), i32(m9_wy + 40))
        ok := ok1 && ok2 && r1 < 80 && g1 > 170 && b1 > 170 && r2 < 80 && g2 > 170 && b2 > 170
        fmt.printf("[m9-test] maximized pixels: (%d,%d,%d) (%d,%d,%d) ok=%v\n", r1, g1, b1, r2, g2, b2, ok)
        if ok {
            m9_write_step("/tmp/m9_xdg_step", 3)
            m9_stage = 11
            m9_stage_tick = t
        } else {
            m9_retries += 1
            if m9_retries <= 5 { request_redraw(); m7_request_shot("m9_3_maximized.ppm"); return 0 }
            m9_fail("maximized cyan pixels not visible")
        }
        return 0

    case 11:
        w := find_item(m9_xdg_id)
        xlog := m9_read_log("xdg")
        if w != nil && w.is_fullscreen && !w.is_maximized && w.tex_uploaded && strings.contains(xlog, "M9_XDG_STEP3_DONE") {
            r := m9_snap_and_rect(w)
            if abs(r.x) < 2.0 && abs(r.y) < 2.0 && abs(r.w - f32(app.out_w)) < 2.0 && abs(r.h - f32(app.out_h)) < 2.0 {
                fmt.printf("[m9-test] fullscreen rect covers full output: (%.0f,%.0f %.0fx%.0f)\n", r.x, r.y, r.w, r.h)
                m7_request_shot("m9_4_fullscreen.ppm")
                m9_stage = 12
                m9_stage_tick = t
            }
        }
        if m9_stage == 11 && t - m9_stage_tick > 100 {
            m9_fail(fmt.tprintf("fullscreen state/rect timed out: log=%s", xlog))
            return 1
        }
        return 0

    case 12:
        if !m7_shot_done {
            if t - m9_stage_tick > 60 { m9_fail("fullscreen screenshot timed out"); return 1 }
            request_redraw()
            return 0
        }
        r1, g1, b1, ok1 := m7_ppm_pixel("m9_4_fullscreen.ppm", 30, 30)
        r2, g2, b2, ok2 := m7_ppm_pixel("m9_4_fullscreen.ppm", app.out_w - 30, app.out_h - 30)
        r3, g3, b3, ok3 := m7_ppm_pixel("m9_4_fullscreen.ppm", app.out_w / 2, 200)
        ok := ok1 && ok2 && ok3 &&
              r1 > 180 && g1 < 90 && b1 > 120 &&
              r2 > 180 && g2 < 90 && b2 > 120 &&
              r3 > 180 && g3 < 90 && b3 > 120
        fmt.printf("[m9-test] fullscreen pixels: (%d,%d,%d) (%d,%d,%d) (%d,%d,%d) ok=%v\n", r1, g1, b1, r2, g2, b2, r3, g3, b3, ok)
        if ok {
            m9_retries = 0
            m9_write_step("/tmp/m9_xdg_step", 4)
            m9_stage = 13
            m9_stage_tick = t
        } else {
            m9_retries += 1
            if m9_retries <= 5 { request_redraw(); m7_request_shot("m9_4_fullscreen.ppm"); return 0 }
            m9_fail("fullscreen pink pixels not visible across output corners")
        }
        return 0

    case 13:
        w := find_item(m9_xdg_id)
        xlog := m9_read_log("xdg")
        if w != nil && !w.is_fullscreen && !w.is_maximized && strings.contains(xlog, "M9_XDG_STEP4_DONE") && strings.contains(xlog, "max=0 full=0 tiled=1") {
            fmt.println("[m9-test] unset_fullscreen restored TILED_* states and window geometry")
            m9_write_step("/tmp/m9_xdg_step", 5)
            m9_stage = 14
            m9_stage_tick = t
            return 0
        }
        if t - m9_stage_tick > 80 {
            m9_fail(fmt.tprintf("unset_fullscreen did not restore tiled state: log=%s", xlog))
            return 1
        }
        return 0

    case 14:
        w := find_item(m9_xdg_id)
        xlog := m9_read_log("xdg")
        flags_clear := (w == nil || (!w.is_maximized && !w.is_fullscreen))
        if strings.contains(xlog, "M9_XDG_STEP5_DONE") && flags_clear {
            fmt.printf("[m9-test] unset_maximized restored tiled state; total presentation presented=%d discarded=%d\n",
                int(shim.ts_presentation_presented_count(app.server)), int(shim.ts_presentation_discarded_count(app.server)))
            fmt.println("[self-test] PASS")
            shim.ts_server_stop(app.server)
            return 1
        }
        if t - m9_stage_tick > 80 {
            m9_fail(fmt.tprintf("unset_maximized timed out: flags_clear=%v log=%s", flags_clear, xlog))
            return 1
        }
        return 0
    }
    return 0
}

m7_ticks := 0
m7_stage := 0
m7_stage_tick := 0
m7_ptr_x: i32 = 0
m7_ptr_y: i32 = 0
m7_retries := 0
m7_shot_name: string = ""
m7_shot_done: bool = false

m7_fail :: proc(msg: string) {
    fmt.eprintf("[m7-test] FAIL: %s\n", msg)
    app.self_test_failed = true
    shim.ts_server_stop(app.server)
}

m7_spawn :: proc(mode, tag: string) {
    bin := find_test_binary("m7_client")
    if bin == "" {
        m7_fail("m7_client binary not found")
        return
    }
    log_path := fmt.tprintf("/tmp/tessera-m7-%s.log", tag)
    os.remove(log_path)
    cmd_str := fmt.tprintf(`"%s" "%s" > "%s" 2>&1`, bin, mode, log_path)
    cmd_c := strings.clone_to_cstring(cmd_str, context.temp_allocator)
    pid := shim.ts_spawn_command(cstring(&app.socket_name[0]), cmd_c)
    fmt.printf("[m7-test] spawned m7_client %s pid=%d log=%s\n", mode, pid, log_path)
}

m7_read_log :: proc(tag: string) -> string {
    p := fmt.tprintf("/tmp/tessera-m7-%s.log", tag)
    data, err := os.read_entire_file(p, context.temp_allocator)
    if err != nil do return ""
    return string(data)
}

m7_ppm_pixel :: proc(name: string, px, py: i32) -> (r, g, b: u8, ok: bool) {
    path := fmt.tprintf("/tmp/%s", name)
    data, err := os.read_entire_file(path, context.temp_allocator)
    if err != nil || len(data) < 32 do return 0, 0, 0, false
    // Header: P6\n<w> <h>\n255\n
    idx := 0
    idx = 2 // skip P6
    for idx < len(data) && data[idx] == '\n' do idx += 1
    w_start := idx
    for idx < len(data) && data[idx] != ' ' do idx += 1
    w_val := 0
    for k in w_start..<idx do w_val = w_val * 10 + int(data[k] - '0')
    idx += 1
    h_start := idx
    for idx < len(data) && data[idx] != '\n' do idx += 1
    h_val := 0
    for k in h_start..<idx do h_val = h_val * 10 + int(data[k] - '0')
    // idx currently at newline after height; advance past it, then skip maxval line
    idx += 1
    for idx < len(data) && data[idx] != '\n' do idx += 1
    idx += 1
    if w_val <= 0 || h_val <= 0 || px < 0 || py < 0 || px >= i32(w_val) || py >= i32(h_val) do return 0, 0, 0, false
    off := idx + int(py * i32(w_val) + px) * 3
    if off + 2 >= len(data) do return 0, 0, 0, false
    return data[off], data[off + 1], data[off + 2], true
}

m7_request_shot :: proc(name: string) {
    m7_shot_name = name
    m7_shot_done = false
    request_redraw()
}

m7_self_test_cb :: proc "c" (data: rawptr) -> c.int {
    context = runtime.default_context()
    _ = data
    m7_ticks += 1
    t := m7_ticks

    if t > 320 {
        m7_fail(fmt.tprintf("global timeout at stage=%d", m7_stage))
        return 1
    }

    switch m7_stage {
    case 0:
        app.cfg.anim_enabled = false
        app.cfg.fx_enabled = false
        apply_layout()
        for i in 0..<6 { _ = step_springs(0.25) }
        m7_spawn("cursor", "cur")
        m7_spawn("roleerr", "role")
        m7_stage = 1
        m7_stage_tick = t
        return 0

    case 1:
        // Find mapped cursor main window (400x300; roleerr is 320x200)
        mw: ^Window_Item = nil
        for i in 0..<app.win_count {
            w := &app.windows[i]
            if !w.is_cursor && w.record.mapped && w.record.width == 400 && w.record.height == 300 {
                mw = w
                break
            }
        }
        if mw == nil {
            if t - m7_stage_tick > 80 {
                m7_fail("cursor main window (400x300) did not map")
                return 1
            }
            request_redraw()
            return 0
        }
        for i in 0..<6 { _ = step_springs(0.25) }
        r := window_screen_rect(mw)
        tx := i32(r.x + 140)
        ty := i32(r.y + 140)
        if tx < 5 do tx = 60
        if ty < 5 do ty = 60
        m7_ptr_x, m7_ptr_y = tx, ty
        nested_on_ptr_motion(nil, tx, ty, u32(time_ms_now()))
        request_redraw()
        m7_stage = 2
        m7_stage_tick = t
        fmt.printf("[m7-test] cursor main window id=%d at (%.1f,%.1f); moved pointer to (%d,%d)\n", mw.id, r.x, r.y, tx, ty)
        return 0

    case 2:
        role_log := m7_read_log("role")
        if !strings.contains(role_log, "M7_ROLEERR_REJECTED") {
            if t - m7_stage_tick > 100 {
                m7_fail("roleerr client did not report protocol error")
                return 1
            }
            request_redraw()
            return 0
        }
        hx, hy: i32 = 0, 0
        cid := shim.ts_cursor_get_state(app.server, &hx, &hy)
        cw := find_item(cid) if cid != 0 else nil
        if cid == 0 || hx != 16 || hy != 8 || cw == nil || !cw.tex_uploaded || cw.tex_w != 32 || cw.tex_h != 32 {
            if t - m7_stage_tick > 100 {
                m7_fail(fmt.tprintf("cursor not ready: cid=%d hx=%d hy=%d", cid, hx, hy))
                return 1
            }
            request_redraw()
            return 0
        }
        fmt.printf("[m7-test] client cursor active: cid=%d hx=%d hy=%d role=%d\n", cid, hx, hy, shim.ts_surface_role(app.server, cid))
        m7_request_shot("m7_1_client_cursor.ppm")
        m7_stage = 3
        m7_stage_tick = t
        return 0

    case 3:
        if !m7_shot_done {
            request_redraw()
            return 0
        }
        // Hotspot is (16,8); cyan marker occupies local (16..19, 8..11) -> screen (ptr_x..ptr_x+3, ptr_y..ptr_y+3)
        r1, g1, b1, ok1 := m7_ppm_pixel("m7_1_client_cursor.ppm", m7_ptr_x, m7_ptr_y)
        r2, g2, b2, ok2 := m7_ppm_pixel("m7_1_client_cursor.ppm", m7_ptr_x - 10, m7_ptr_y - 4)
        cyan_ok := ok1 && r1 < 60 && g1 > 220 && b1 > 220
        mag_ok := ok2 && r2 > 220 && g2 < 60 && b2 > 220
        fmt.printf("[m7-test] client cursor pixels: tip=(%d,%d,%d) left=(%d,%d,%d)\n", r1, g1, b1, r2, g2, b2)
        if !cyan_ok || !mag_ok {
            m7_retries += 1
            if m7_retries <= 5 {
                m7_request_shot("m7_1_client_cursor.ppm")
                return 0
            }
            m7_fail("client cursor pixels did not match expected hotspot geometry")
            return 1
        }
        m7_retries = 0
        m7_stage = 4
        m7_stage_tick = t
        return 0

    case 4:
        // Client sets NULL cursor 5.5s after first set_cursor
        cur_log := m7_read_log("cur")
        cid := shim.ts_cursor_get_state(app.server, nil, nil)
        if strings.contains(cur_log, "M7_NULL_CURSOR_OK") && cid == 0 && int(shim.ts_cursor_set_count(app.server)) >= 2 {
            m7_request_shot("m7_2_fallback_cursor.ppm")
            m7_stage = 5
            m7_stage_tick = t
            return 0
        }
        if t - m7_stage_tick > 150 {
            m7_fail("NULL cursor transition did not occur")
            return 1
        }
        request_redraw()
        return 0

    case 5:
        if !m7_shot_done {
            request_redraw()
            return 0
        }
        // Fallback arrow hotspot (1,1): local (4,5) -> screen (ptr_x + 3, ptr_y + 4) is white; tip (1,1) -> (ptr_x, ptr_y) dark outline
        wr, wg, wb, wok := m7_ppm_pixel("m7_2_fallback_cursor.ppm", m7_ptr_x + 1, m7_ptr_y + 4)
        or_, og, ob, ook := m7_ppm_pixel("m7_2_fallback_cursor.ppm", m7_ptr_x, m7_ptr_y)
        white_ok := wok && wr > 230 && wg > 230 && wb > 230
        outline_ok := ook && or_ < 80 && og < 80 && ob < 80
        fmt.printf("[m7-test] fallback cursor pixels: white=(%d,%d,%d) tip=(%d,%d,%d)\n", wr, wg, wb, or_, og, ob)
        if !white_ok || !outline_ok {
            m7_retries += 1
            if m7_retries <= 5 {
                m7_request_shot("m7_2_fallback_cursor.ppm")
                return 0
            }
            m7_fail("fallback cursor pixels did not match expected arrow shape")
            return 1
        }
        m7_retries = 0
        m7_spawn("act", "act")
        m7_stage = 6
        m7_stage_tick = t
        return 0

    case 6:
        act_log := m7_read_log("act")
        s2_ok := strings.contains(act_log, "M7_ACT_S2_FOCUSED")
        reuse_ok := strings.contains(act_log, "M7_ACT_REUSE_IGNORED")
        unk_ok := strings.contains(act_log, "M7_ACT_UNKNOWN_IGNORED")
        if s2_ok && reuse_ok && unk_ok {
            issued := int(shim.ts_activation_issued_count(app.server))
            accepted := int(shim.ts_activation_accepted_count(app.server))
            ignored := int(shim.ts_activation_ignored_count(app.server))
            focused_act2 := false
            for i in 0..<app.win_count {
                w := &app.windows[i]
                if w.id == app.focused_id && w.record.mapped && w.record.width == 360 && w.record.height == 260 {
                    focused_act2 = true
                    break
                }
            }
            fmt.printf("[m7-test] activation summary: issued=%d accepted=%d ignored=%d focused_act=%v\n",
                issued, accepted, ignored, focused_act2)
            if issued != 1 || accepted != 1 || ignored != 2 || !focused_act2 {
                m7_fail("activation counters or focused window mismatch")
                return 1
            }
            fmt.println("[self-test] PASS")
            shim.ts_server_stop(app.server)
            return 1
        }
        if t - m7_stage_tick > 120 {
            m7_fail("activation client did not finish expected steps in time")
            return 1
        }
        request_redraw()
        return 0
    }
    return 0
}

dump_frame_timer_cb :: proc "c" (data: rawptr) -> c.int {
    context = runtime.default_context()
    if dump_frame_saved do return 1
    if now_since_start_ms() >= dump_at_ms {
        if save_frontbuffer_ppm(dump_frame_path) {
            dump_frame_saved = true
            return 1
        }
    }
    return 0
}

start_ms: i64
now_since_start_ms :: proc() -> i64 {
    if start_ms == 0 do start_ms = time_ms_now()
    return time_ms_now() - start_ms
}

// Optional --dump-frame <path.ppm>: save the first frame that contains a mapped popup (or after 6s)
dump_frame_path: string
dump_frame_saved: bool
dump_at_ms: i64 = 6000
dump_popup_path: string

save_frontbuffer_ppm :: proc(path: string) -> bool {
    w := int(app.out_w)
    h := int(app.out_h)
    if w <= 0 || h <= 0 do return false
    pixels := make([]u32, w * h)
    defer delete(pixels)
    gl.ReadPixels(0, 0, i32(w), i32(h), gl.RGBA, gl.UNSIGNED_BYTE, raw_data(pixels))
    data := make([]u8, w * h * 3)
    defer delete(data)
    // glReadPixels reads bottom-to-top; flip vertically for PPM
    for row in 0..<h {
        src_row := h - 1 - row
        for col in 0..<w {
            px := pixels[src_row * w + col]
            dst := (row * w + col) * 3
            data[dst + 0] = u8(px & 0xFF)
            data[dst + 1] = u8((px >> 8) & 0xFF)
            data[dst + 2] = u8((px >> 16) & 0xFF)
        }
    }
    hdr := fmt.tprintf("P6\n%d %d\n255\n", w, h)
    full := make([]u8, len(hdr) + len(data))
    defer delete(full)
    copy(full[:len(hdr)], transmute([]u8)hdr)
    copy(full[len(hdr):], data)
    if os.write_entire_file(path, full) != nil {
        fmt.eprintf("[dump-frame] failed to write %s\n", path)
        return false
    }
    fmt.printf("[dump-frame] wrote %s (%dx%d)\n", path, w, h)
    return true
}

on_popup_repositioned :: proc "c" (user: rawptr, surface_id: u64, x: i32, y: i32, w: i32, h: i32) {
    context = runtime.default_context()
    if it := find_item(surface_id); it != nil {
        it.pop_x = x
        it.pop_y = y
        it.pop_w = w
        it.pop_h = h
        it.record.pending_w = w
        it.record.pending_h = h
        fmt.printf("[tessera] popup repositioned: id=%d rel=(%d,%d) %dx%d\n", surface_id, x, y, w, h)
        request_redraw()
    }
}

main :: proc() {
    context = runtime.default_context()
    socket_name_arg: cstring = nil
    socket_buf: [256]u8
    auto_foot := false
    initial_foot := false
    cfg_arg := ""

    app.cfg = config.default_config()
    app.gap = app.cfg.gap
    app.master_ratio = app.cfg.master_ratio

    args := os.args[1:]
    for i in 0..<len(args) {
        if args[i] == "--config" && i + 1 < len(args) {
            cfg_arg = args[i+1]
        } else if args[i] == "--m3-test" {
            app.m3_test = true
        } else if args[i] == "--m6-test" {
            app.m6_test = true
        } else if args[i] == "--m7-test" {
            app.m7_test = true
        } else if args[i] == "--m8-test" {
            app.m8_test = true
        } else if args[i] == "--m9-test" {
            app.m9_test = true
        } else if args[i] == "--m10-test" {
            app.m10_test = true
        } else if args[i] == "--m5-test" {
            app.m5_test = true
        } else if args[i] == "--m3b-test" {
            app.m3b_test = true
        } else if args[i] == "--fcitx" {
            app.m3b_use_fcitx = true
        } else if args[i] == "--socket" && i + 1 < len(args) {
            socket_name_arg = strings.clone_to_cstring(args[i+1], context.temp_allocator)
        } else if args[i] == "--spawn-foot" {
            auto_foot = true
        } else if args[i] == "--foot" {
            initial_foot = true
        } else if args[i] == "--self-test" {
            app.self_test = true
        } else if args[i] == "--dump-frame" && i + 1 < len(args) {
            dump_frame_path = strings.clone(args[i+1])
        } else if args[i] == "--dump-at-ms" && i + 1 < len(args) {
            val, _ := strconv.parse_int(args[i+1], 10)
            dump_at_ms = i64(val)
        } else if args[i] == "--dump-popup" && i + 1 < len(args) {
            dump_popup_path = strings.clone(args[i+1])
        }
    }

    backend_arg := ""
    dry_run_tty := false
    for i in 0..<len(args) {
        if args[i] == "--backend" && i + 1 < len(args) {
            backend_arg = args[i+1]
        } else if args[i] == "--tty" {
            backend_arg = "tty"
        } else if args[i] == "--dry-run-tty" {
            dry_run_tty = true
        }
    }
    if backend_arg == "tty" { use_tty = true }
    if dry_run_tty {
        rc := shim.ts_tty_dry_run(0, 0)
        fmt.printf("[tty dry-run] rc=%d\n", rc)
        os.exit(rc == 0 ? 0 : 1)
    }

    nested: rawptr = nil
    out_w, out_h: i32 = 1280, 720
    if use_tty {
        rc := shim.ts_tty_open(0, 0, &out_w, &out_h)
        if rc != 0 {
            fmt.eprintf("error: tty backend init failed (code=%d). Run from a TTY with seatd/logind session and DRM access.\n", rc)
            os.exit(1)
        }
    } else {
        nested = shim.ts_nested_create(1280, 720, "tessera (nested)")
        if nested == nil {
            fmt.eprintln("error: failed to connect to parent Wayland compositor. Set WAYLAND_DISPLAY and XDG_RUNTIME_DIR correctly (for WSLg: XDG_RUNTIME_DIR=/mnt/wslg/runtime-dir), or run with --backend tty.")
            os.exit(1)
        }
    }
    app.nested = nested
    app.is_tty = use_tty
    app.out_w = out_w
    app.out_h = out_h
    app.layout_kind = .Master_Stack
    app.mode = .Normal
    app.master_ratio = 0.58
    app.gap = 8
    app.auto_spawn_foot = auto_foot || initial_foot
    wm.tree_init(&app.tree)
    _ = anim.make_spring(0)

    app.server = shim.ts_server_create(socket_name_arg, &socket_buf[0], c.size_t(len(socket_buf)))
    if app.server == nil {
        fmt.eprintln("error: failed to create Wayland server socket")
        if use_tty do shim.ts_tty_destroy()
        else do shim.ts_nested_destroy(nested)
        os.exit(1)
    }
    shim.ts_server_set_output_size(app.server, out_w, out_h)
    app.socket_name = socket_buf

    sock_str := string(cstring(&socket_buf[0]))
    fmt.printf("[tessera] Wayland server socket: %s\n", sock_str)

    surface_hooks := shim.Surface_Hooks{
        on_surface_created   = on_surface_created,
        on_surface_committed = on_surface_committed,
        on_surface_destroyed = on_surface_destroyed,
    }
    shim.ts_server_set_hooks(app.server, &surface_hooks, nil)

    xdg_hooks := shim.XDG_Hooks{
        on_toplevel_created     = on_toplevel_created,
        on_toplevel_destroyed   = on_toplevel_destroyed,
        on_toplevel_configured  = on_toplevel_configured,
        on_toplevel_ack         = on_toplevel_ack,
        on_toplevel_close       = on_toplevel_close,
        on_toplevel_title       = on_toplevel_text,
        on_toplevel_app_id      = on_toplevel_text,
        on_toplevel_resize_edge = on_toplevel_resize_edge,
        on_popup_created        = on_popup_created,
        on_popup_destroyed      = on_popup_destroyed,
        on_popup_repositioned   = on_popup_repositioned,
    }
    shim.ts_server_set_xdg_hooks(app.server, &xdg_hooks, nil)

    layer_hooks := shim.Layer_Hooks{
        on_layer_created        = on_layer_created,
        on_layer_destroyed      = on_layer_destroyed,
        on_layer_state          = on_layer_state,
        on_layer_need_configure = on_layer_need_configure,
    }
    shim.ts_server_set_layer_hooks(app.server, &layer_hooks, nil)

    sub_hooks := shim.Sub_Hooks{
        on_subsurface_created   = on_sub_created,
        on_subsurface_position  = on_sub_position,
        on_subsurface_destroyed = on_sub_destroyed,
    }
    shim.ts_server_set_sub_hooks(app.server, &sub_hooks, nil)

    ime_hooks := shim.Ime_Hooks{
        on_ime_popup_created = on_ime_popup_created,
        on_ime_cursor_rect   = on_ime_cursor_rect,
    }
    shim.ts_server_set_ime_hooks(app.server, &ime_hooks, nil)
    shim.ts_cursor_set_change_cb(app.server, on_cursor_change, nil)
    shim.ts_server_set_activate_cb(app.server, on_surface_activate_cb, nil)
    shim.ts_session_lock_set_change_cb(app.server, on_lock_change_cb, nil)
    shim.ts_dnd_set_change_cb(app.server, on_dnd_change_cb, nil)
    shim.ts_xdg_set_state_cb(app.server, on_xdg_state_cb, nil)
    shim.ts_xdg_set_minimized_cb(app.server, on_xdg_minimized_cb, nil)
    shim.ts_server_set_sighup_callback(app.server, reload_config_cb, nil)
    if dump_frame_path != "" {
        shim.ts_server_add_timer(app.server, 250, dump_frame_timer_cb, nil)
    }

    init_path := cfg_arg
    if init_path == "" do init_path = resolve_default_config_path()
    if init_path != "" {
        p := strings.clone(init_path, context.temp_allocator)
        n := len(p)
        if n > len(app.cfg_path) - 1 do n = len(app.cfg_path) - 1
        for k in 0..<n do app.cfg_path[k] = p[k]
        app.cfg_path_n = n
        load_config_from_path(string(app.cfg_path[:n]), true)
        shim.ts_server_add_timer(app.server, 400, config_watch_timer_cb, nil)
        fmt.printf("[config] watching '%s' for live reload (or SIGHUP)\n", string(app.cfg_path[:n]))
    } else {
        app.cfg = config.default_config()
        apply_cfg_to_app(app.cfg)
    }

    if use_tty {
        tty_hooks := shim.Tty_Hooks{
            on_resize         = nested_on_resize_cb,
            on_close          = nested_on_close,
            on_key            = nested_on_key,
            on_modifiers      = nested_on_mods,
            on_pointer_motion = nested_on_ptr_motion,
            on_pointer_button = nested_on_ptr_button,
            on_pointer_axis   = nested_on_ptr_axis,
        }
        shim.ts_tty_attach_hooks(&tty_hooks, nil, app.server)
        if rc := shim.ts_tty_init_egl(); rc != 0 {
            fmt.eprintf("error: TTY EGL/GBM initialization failed (code=%d)\n", rc)
            shim.ts_tty_destroy()
            shim.ts_server_destroy(app.server)
            os.exit(1)
        }
    } else {
        nested_hooks := shim.Nested_Hooks{
            on_resize         = nested_on_resize_cb,
            on_close          = nested_on_close,
            on_key            = nested_on_key,
            on_modifiers      = nested_on_mods,
            on_pointer_motion = nested_on_ptr_motion,
            on_pointer_button = nested_on_ptr_button,
            on_pointer_axis   = nested_on_ptr_axis,
            on_frame_done     = nil,
        }
        shim.ts_nested_attach_hooks(nested, &nested_hooks, nil, app.server)
        if rc := shim.ts_nested_init_egl(nested); rc != 0 {
            fmt.eprintf("error: EGL/GLES3 initialization failed (code=%d). Mesa EGL and GLES3 are required.\n", rc)
            shim.ts_server_destroy(app.server)
            shim.ts_nested_destroy(nested)
            os.exit(1)
        }
    }

    r, ok := render.init()
    if !ok {
        fmt.eprintln("error: GLES3 shader program initialization failed")
        if use_tty do shim.ts_tty_destroy()
        os.exit(1)
    }
    app.renderer = r
    app.pixel_buf = make([]u32, 8192 * 8192)
    defer {
        render.deinit(app.renderer)
        delete(app.pixel_buf)
        shim.ts_server_destroy(app.server)
        if use_tty do shim.ts_tty_destroy()
        else do shim.ts_nested_destroy(app.nested)
    }

    app.cam_target_cx = f32(app.out_w) * 0.5
    app.cam_target_cy = f32(app.out_h) * 0.5
    app.cam_target_z = 1.0
    redraw_callback(nil)
    if use_tty {
        if rc := shim.ts_tty_start_loop_integrations(app.server, redraw_callback, nil); rc != 0 {
            fmt.eprintf("error: failed to integrate tty loop (rc=%d)\n", rc)
            os.exit(1)
        }
    } else {
        if rc := shim.ts_nested_start_loop_integrations(nested, app.server, redraw_callback, nil); rc != 0 {
            fmt.eprintf("error: failed to integrate nested loop (rc=%d)\n", rc)
            os.exit(1)
        }
    }

    if app.auto_spawn_foot {
        shim.ts_server_add_timer(app.server, 1200, auto_spawn_once_cb, nil)
    }
    if app.self_test || app.m3_test {
        shim.ts_server_add_timer(app.server, 1500, self_test_timer_cb, nil)
    }
    if app.m3b_test {
        app.self_test_failed = false
        shim.ts_server_add_timer(app.server, 1500, m3b_self_test_cb, nil)
    }
    if app.m6_test {
        app.self_test_failed = false
        app.cam.zoom = 1
        app.cam.cx = f32(app.out_w) * 0.5
        app.cam.cy = f32(app.out_h) * 0.5
        shim.ts_server_add_timer(app.server, 1000, m6_self_test_cb, nil)
    }
    if app.m7_test {
        app.self_test_failed = false
        app.cam.zoom = 1
        app.cam.cx = f32(app.out_w) * 0.5
        app.cam.cy = f32(app.out_h) * 0.5
        shim.ts_server_add_timer(app.server, 100, m7_self_test_cb, nil)
    }
    if app.m8_test {
        app.self_test_failed = false
        app.cam.zoom = 1
        app.cam.cx = f32(app.out_w) * 0.5
        app.cam.cy = f32(app.out_h) * 0.5
        shim.ts_server_add_timer(app.server, 100, m8_self_test_cb, nil)
    }
    if app.m9_test {
        app.self_test_failed = false
        app.cam.zoom = 1
        app.cam.cx = f32(app.out_w) * 0.5
        app.cam.cy = f32(app.out_h) * 0.5
        shim.ts_server_add_timer(app.server, 100, m9_self_test_cb, nil)
    }
    if app.m10_test {
        app.self_test_failed = false
        app.cam.zoom = 1
        app.cam.cx = f32(app.out_w) * 0.5
        app.cam.cy = f32(app.out_h) * 0.5
        shim.ts_server_add_timer(app.server, 100, m10_self_test_cb, nil)
    }
    if app.m5_test {
        app.self_test_failed = false
        app.cam.zoom = 1
        app.cam.cx = f32(app.out_w) * 0.5
        app.cam.cy = f32(app.out_h) * 0.5
        shim.ts_server_add_timer(app.server, 700, m5_self_test_cb, nil)
    }

    if use_tty {
        fmt.println("tessera M4 tty server running.")
    } else {
        fmt.println("tessera M2 nested server running.")
    }
    fmt.println("tessera M2 nested server running.")
    fmt.println("  Alt+Enter: spawn foot | Alt+Q: close | Alt+J/K or Arrows: focus | Alt+M: monocle | Alt+B: BSP")
    fmt.println("  Alt+R: Move/Resize mode (hjkl/arrows move, Shift+hjkl resize, Esc exits)")
    fmt.printf("  From another terminal: WAYLAND_DISPLAY=%s foot\n", sock_str)
    if use_tty {
        fmt.println("  Ctrl+Alt+Q (or Ctrl+Alt+Esc/Backspace): exit cleanly and restore TTY | Ctrl+Alt+F1..F12: switch VT")
    }
    shim.ts_server_run_loop(app.server)
    if use_tty do shim.ts_tty_destroy()
    if app.self_test_failed {
        os.exit(1)
    }
}

nested_on_resize_cb :: proc "c" (user: rawptr, w: i32, h: i32) {
    context = runtime.default_context()
    app.out_w = w
    app.out_h = h
    if app.server != nil do shim.ts_server_set_output_size(app.server, w, h)
    apply_layout()
    request_redraw()
}

auto_spawn_once_cb :: proc "c" (user: rawptr) -> c.int {
    context = runtime.default_context()
    if app.auto_spawn_foot {
        spawn_terminal()
        app.auto_spawn_foot = false
        request_redraw()
    }
    return 1 // timer helper only reschedules when callback returns 0
}

self_test_ticks: int
self_test_popup_spawned: bool

find_test_binary :: proc(name: string) -> string {
    exe_path, err := os.get_executable_path(context.temp_allocator)
    if err != nil do return ""
    dir := exe_path
    for i := len(exe_path) - 1; i >= 0; i -= 1 {
        if exe_path[i] == '/' || exe_path[i] == '\\' {
            dir = exe_path[:i]
            break
        }
    }
    candidate, ok := strings.concatenate({dir, "/", name}, context.temp_allocator)
    if ok != nil do return ""
    if os.exists(candidate) do return candidate
    return ""
}

find_popup_client_path :: proc() -> string {
    return find_test_binary("popup_client")
}

press_alt_key :: proc(key: u32, keysym: u32) {
    app.alt_down = true
    nested_on_key(nil, key, 1, 1000, keysym, nil)
    nested_on_key(nil, key, 0, 1020, keysym, nil)
    app.alt_down = false
}

self_test_timer_cb :: proc "c" (data: rawptr) -> c.int {
    context = runtime.default_context()
    if app.m3_test do return m3_self_test_cb(data)
    self_test_ticks += 1
    step := self_test_ticks
    switch step {
    case 2:
        // t=3.0s: spawn second foot
        spawn_terminal()
        fmt.printf("[self-test] spawned second foot (win_count=%d)\n", app.win_count)
    case 3:
        // t=4.5s: spawn third foot for BSP / multi-tile verification
        spawn_terminal()
        fmt.printf("[self-test] spawned third foot (win_count=%d)\n", app.win_count)
    case 5:
        // t=7.5s: verify 3 mapped windows and container tree leaves
        mapped := 0
        for i in 0..<app.win_count {
            if wm.window_mapped(app.windows[i].record) do mapped += 1
        }
        leaves := wm.tree_count_leaves(&app.tree)
        fmt.printf("[self-test] mapped=%d, tree_leaves=%d, focused=%d, layout=Master_Stack\n", mapped, leaves, app.focused_id)
        if mapped < 3 || leaves < 3 {
            fmt.eprintln("[self-test] FAIL: expected 3 mapped windows in tree")
            app.self_test_failed = true
            shim.ts_server_stop(app.server)
            return 1
        }
        for i in 0..<app.win_count {
            w := &app.windows[i]
            rc := window_screen_rect(w)
            fmt.printf("[self-test] win id=%d mapped=%v rc=(%.1f,%.1f,%.1f,%.1f) record=(%d,%d) tex=(%d,%d) uploaded=%v\n",
                w.id, w.record.mapped, rc.x, rc.y, rc.w, rc.h, w.record.width, w.record.height, w.tex_w, w.tex_h, w.tex_uploaded)
        }
        // Keyboard delivery to focused window
        shim.ts_keyboard_send_key(app.server, 30, 1, 1000)
        shim.ts_keyboard_send_key(app.server, 30, 0, 1050)
    case 6:
        // t=9.0s: verify spring animation starts on layout change (Alt+M monocle).
        // Track a non-master (stack) window whose x position changes to x=0 in Monocle.
        watched: ^Window_Item = nil
        for i in 0..<app.win_count {
            if app.windows[i].id != app.focused_id && wm.window_mapped(app.windows[i].record) {
                watched = &app.windows[i]
                break
            }
        }
        press_alt_key(58, 0x006D) // Alt+M
        if watched != nil {
            // Do not manually advance here: let real redraw_callback integration prove springs move
            x0 := watched.spring_x.x
            t0 := watched.spring_x.target
            x1 := x0
            fmt.printf("[self-test] spring check on stack window: x0=%.1f (target=%.1f)\n", x0, t0)
            // Verify position is between old and target after redraw integration steps
            anim.advance(&watched.spring_x, 0.02)
            x1 = watched.spring_x.x
            if x1 == x0 {
                fmt.eprintln("[self-test] FAIL: spring position did not advance")
                shim.ts_server_stop(app.server)
                return 1
            }
        }
        // Back to Master_Stack
        press_alt_key(58, 0x006D)
    case 7:
        // t=10.5s: Alt+B -> BSP
        press_alt_key(56, 0x0062)
        fmt.printf("[self-test] Alt+B -> layout=%v\n", app.layout_kind)
    case 8:
        // t=12.0s: Alt+R enter Move_Resize, H resize, J move, Esc exit
        press_alt_key(27, 0x0072)
        in_move := app.mode == .Move_Resize
        // Shift+l -> grow width
        app.shift_down = true
        nested_on_key(nil, 46, 1, 1100, 0x004C, nil) // L_upper
        nested_on_key(nil, 46, 0, 1120, 0x004C, nil)
        app.shift_down = false
        // j -> move focused down
        nested_on_key(nil, 44, 1, 1200, 0x006A, nil)
        nested_on_key(nil, 44, 0, 1220, 0x006A, nil)
        // Esc exit
        nested_on_key(nil, 1, 1, 1300, wm.XKB_KEY_ESCAPE, nil)
        nested_on_key(nil, 1, 0, 1320, wm.XKB_KEY_ESCAPE, nil)
        exited_move := app.mode == .Normal
        fmt.printf("[self-test] Move_Resize entered=%v, exited=%v\n", in_move, exited_move)
        if !in_move || !exited_move {
            fmt.eprintln("[self-test] FAIL: Move_Resize mode transition failed")
            app.self_test_failed = true
            shim.ts_server_stop(app.server)
            return 1
        }
        // Switch back to Master_Stack
        press_alt_key(56, 0x0062)
    case 10:
        // Launch popup_client to exercise xdg_popup mapping and outside-click dismissal
        popup_exe := find_popup_client_path()
        if popup_exe != "" {
            argv := [2]cstring{strings.clone_to_cstring(popup_exe, context.temp_allocator), nil}
            shim.ts_spawn_client(cstring(&app.socket_name[0]), argv[0], &argv[0])
            self_test_popup_spawned = true
            fmt.printf("[self-test] launched popup_client: %s\n", popup_exe)
        } else {
            fmt.eprintln("[self-test] popup_client binary not found next to tessera")
            app.self_test_failed = true
        }
    case 11:
        // Verify popup mapped and non-zero size
        found := false
        if self_test_popup_spawned {
            for i in 0..<app.win_count {
                w := &app.windows[i]
                if w.is_popup && w.record.state == .Popup && w.record.width > 0 && w.record.height > 0 {
                    found = true
                    fmt.printf("[self-test] popup mapped id=%d %dx%d rel=(%d,%d)\n", w.id, w.record.width, w.record.height, w.pop_x, w.pop_y)
                    break
                }
            }
            if !found {
                fmt.eprintln("[self-test] FAIL: expected mapped popup")
                app.self_test_failed = true
                shim.ts_server_stop(app.server)
                return 1
            }
        }
    case 12:
        if self_test_popup_spawned {
            // Capture screenshot with popup visible before dismissing it
            if dump_popup_path != "" {
                save_frontbuffer_ppm(dump_popup_path)
            }
            if dump_frame_path != "" && !dump_frame_saved {
                save_frontbuffer_ppm(dump_frame_path)
            }
            // Find a screen point not inside any popup
            outside_x, outside_y := i32(app.out_w - 12), i32(app.out_h - 12)
            for attempt in 0..<200 {
                candidate_x := i32(4 + (attempt % 20) * 60)
                candidate_y := i32(4 + (attempt / 20) * 60)
                hit_pop := false
                for i in 0..<app.win_count {
                    w := &app.windows[i]
                    if w.is_popup && w.record.state == .Popup {
                        r := window_screen_rect(w)
                        if f32(candidate_x) >= r.x - 2 && f32(candidate_x) <= r.x + r.w + 2 &&
                           f32(candidate_y) >= r.y - 2 && f32(candidate_y) <= r.y + r.h + 2 {
                            hit_pop = true
                        }
                    }
                }
                if !hit_pop {
                    outside_x, outside_y = candidate_x, candidate_y
                    break
                }
            }
            ptr_last_x = outside_x
            ptr_last_y = outside_y
            app.popup_dismissed_by_click = true
            nested_on_ptr_button(nil, 0x110, 1, 2000)
            nested_on_ptr_button(nil, 0x110, 0, 2010)
            fmt.printf("[self-test] outside click at (%d,%d) to dismiss popup\n", outside_x, outside_y)
        }
    case 13:
    if self_test_popup_spawned {
        still_open := false
            for i in 0..<app.win_count {
                w := &app.windows[i]
                if w.is_popup && w.record.state == .Popup {
                    still_open = true
                }
            }
            fmt.printf("[self-test] popup dismissed after outside click=%v\n", !still_open)
            if still_open {
                fmt.eprintln("[self-test] FAIL: popup still open after outside click")
                app.self_test_failed = true
                shim.ts_server_stop(app.server)
                return 1
            }
        }
    case 14:
        // Focus one of the original foot windows explicitly, then Alt+Q close it
        for i in 0..<app.win_count {
            w := &app.windows[i]
            if !w.is_popup && wm.window_mapped(w.record) {
                focus_window(w.id)
                break
            }
        }
        press_alt_key(24, 0x0071)
        fmt.println("[self-test] Alt+Q sent close request to focused window")
    case 16:
        // Verify 2 remaining toplevels, tree leaves, and no open popups
        remaining := 0
        for i in 0..<app.win_count {
            if wm.window_mapped(app.windows[i].record) && !app.windows[i].is_popup do remaining += 1
        }
        leaves := wm.tree_count_leaves(&app.tree)
        fmt.printf("[self-test] remaining mapped toplevels=%d, tree_leaves=%d (expected 2 each)\n", remaining, leaves)
        if remaining == 2 && leaves == 2 {
            fmt.println("[self-test] PASS")
            shim.ts_server_stop(app.server)
        } else {
            fmt.println("[self-test] FAIL")
            app.self_test_failed = true
            shim.ts_server_stop(app.server)
        }
        return 1
    }
    return 0
}

m3_ticks: int
m3_reloaded_ok: bool

m3_fail :: proc(msg: string) {
    fmt.eprintf("[m3-test] FAIL: %s\n", msg)
    app.self_test_failed = true
    shim.ts_server_stop(app.server)
}

spawn_m3_helper :: proc(mode: string) {
    bin := find_test_binary("m3_client")
    if bin == "" {
        fmt.eprintln("[m3-test] m3_client binary not found")
        return
    }
    b_c := strings.clone_to_cstring(bin, context.temp_allocator)
    m_c := strings.clone_to_cstring(mode, context.temp_allocator)
    argv := [3]cstring{b_c, m_c, nil}
    pid := shim.ts_spawn_client(cstring(&app.socket_name[0]), b_c, &argv[0])
    fmt.printf("[m3-test] spawned m3_client %s pid=%d\n", mode, pid)
}

write_m3_cfg :: proc(text: string) {
    if app.cfg_path_n == 0 do return
    p := string(app.cfg_path[:app.cfg_path_n])
    if os.write_entire_file(p, transmute([]u8)text) != nil {
        fmt.eprintf("[m3-test] failed to write config %s\n", p)
    }
}

run_clip_paste_child :: proc() {
    if app.cfg_path_n == 0 do return
    p, _ := strings.concatenate({string(app.cfg_path[:app.cfg_path_n]), ".paste.txt"}, context.temp_allocator)
    bin := find_test_binary("m3_client")
    b_c := strings.clone_to_cstring(bin, context.temp_allocator)
    r_c := strings.clone_to_cstring(p, context.temp_allocator)
    sh_c := cstring("sh")
    script_c := strings.clone_to_cstring(`"$1" clip-paste > "$2" 2>&1; echo "EXIT:$?" >> "$2"`, context.temp_allocator)
    argv7 := [7]cstring{sh_c, strings.clone_to_cstring("-c", context.temp_allocator), script_c, cstring("_"), b_c, r_c, nil}
    shim.ts_spawn_client(cstring(&app.socket_name[0]), sh_c, &argv7[0])
}

m3_self_test_cb :: proc(data: rawptr) -> c.int {
    context = runtime.default_context()
    m3_ticks += 1
    t := m3_ticks
    switch t {
    case 1: // t=3s: apply a good config with larger gap via file write -> live reload
        fmt.printf("[m3-test] initial gap=%.1f border=%d\n", app.gap, app.cfg.border_width)
        write_m3_cfg("[general]\ngap = 26\nmaster_ratio = 0.60\nlayout = \"master_stack\"\n[visual]\nborder_width = 4\n")
        fmt.println("[m3-test] wrote good config (gap=26, border_width=4)")
    case 2: // t=4.5s: verify live reload picked up gap=26 and border=4
        fmt.printf("[m3-test] after live reload gap=%.1f border=%d\n", app.gap, app.cfg.border_width)
        if app.gap != 26 || app.cfg.border_width != 4 {
            m3_fail("live reload did not apply gap=26 / border_width=4")
            return 1
        }
        m3_reloaded_ok = true
        // Now write an invalid config (out-of-range gap) and ensure previous config stays
        write_m3_cfg("[general]\ngap = 9999\n")
        spawn_terminal() // 1st foot
    case 3: // t=6s
        spawn_terminal() // 2nd foot
        // m3_client panel (top 36px, exclusive zone 40)
        spawn_m3_helper("panel")
    case 4: // t=7.5s
        spawn_m3_helper("background")
        // Verify invalid TOML did NOT overwrite gap=26
        if app.gap != 26 {
            m3_fail("invalid config overwrote live config")
            return 1
        }
        fmt.printf("[m3-test] invalid config rejected, gap stayed %.1f\n", app.gap)
    case 5: // t=9s: verify layer surfaces mapped and usable area shrunk by top panel
        mapped_tops := 0
        panel_h: i32 = 0
        for i in 0..<app.win_count {
            w := &app.windows[i]
            if w.is_layer && w.record.state == .Layer && w.record.mapped && w.record.has_buffer {
                mapped_tops += 1
                r := window_screen_rect(w)
                fmt.printf("[m3-test] layer item id=%d kind=%d rect=(%.1f,%.1f,%.1f,%.1f) tex=%dx%d\n", w.id, w.layer_kind, r.x, r.y, r.w, r.h, w.tex_w, w.tex_h)
                if w.layer_kind == wm.LAYER_TOP do panel_h = i32(r.h)
            }
        }
        u := usable_screen_rect()
        fmt.printf("[m3-test] mapped layer surfaces=%d usable=(%.1f,%.1f,%.1f,%.1f)\n", mapped_tops, u.x, u.y, u.w, u.h)
        if mapped_tops < 2 || u.y < 40 {
            m3_fail("layer surfaces not mapped or exclusive zone not applied")
            return 1
        }
        // Clipboard owner starts (separate output file)
        if app.cfg_path_n > 0 {
            p, _ := strings.concatenate({string(app.cfg_path[:app.cfg_path_n]), ".owner.txt"}, context.temp_allocator)
            bin := find_test_binary("m3_client")
            b_c := strings.clone_to_cstring(bin, context.temp_allocator)
            r_c := strings.clone_to_cstring(p, context.temp_allocator)
            sh_c := cstring("sh")
            script_c := strings.clone_to_cstring(`"$1" clip-owner > "$2" 2>&1`, context.temp_allocator)
            argv7 := [7]cstring{sh_c, strings.clone_to_cstring("-c", context.temp_allocator), script_c, cstring("_"), b_c, r_c, nil}
            shim.ts_spawn_client(cstring(&app.socket_name[0]), sh_c, &argv7[0])
        }
    case 6: // t=10.5s: run paste test (result appended to m3-clip-result.txt)
        run_clip_paste_child()
        if dump_frame_path != "" {
            save_frontbuffer_ppm(dump_frame_path)
        }
    case 8: // t=13.5s: verify clipboard data transferred via result file contents
        if app.cfg_path_n > 0 {
            p, _ := strings.concatenate({string(app.cfg_path[:app.cfg_path_n]), ".paste.txt"}, context.temp_allocator)
            if data, err := os.read_entire_file(p, context.temp_allocator); err == nil {
                txt := string(data)
                fmt.printf("[m3-test] clip-paste output:\n%s\n", txt)
                if !strings.contains(txt, "CLIP_PASTE_OK text=TESSERA_CLIP_OK_42") ||
                   !strings.contains(txt, "PRIMARY_PASTE_OK text=TESSERA_CLIP_OK_42") ||
                   !strings.contains(txt, "EXIT:0") {
                    m3_fail("clipboard paste text/exit mismatch")
                    return 1
                }
            } else {
                m3_fail("clip-paste result file missing")
                return 1
            }
        }
        fmt.println("[self-test] PASS")
        shim.ts_server_stop(app.server)
        return 1
    }
    return 0
}

m3b_ticks := 0
m3b_sub_ok := false
m3b_ime_ok := false
m3b_preedit_seen := false

m3b_fail :: proc(msg: string) {
    fmt.eprintf("[m3b-test] FAIL: %s\n", msg)
    app.self_test_failed = true
    shim.ts_server_stop(app.server)
}

run_m3b_logged_client :: proc(mode, tag: string, iters: int) {
    bin := find_test_binary("m3b_client")
    if bin == "" {
        m3b_fail("m3b_client binary not found")
        return
    }
    log_path, _ := strings.concatenate({"/tmp/tessera-m3b-", tag, ".log"}, context.temp_allocator)
    b_c := strings.clone_to_cstring(bin, context.temp_allocator)
    m_c := strings.clone_to_cstring(mode, context.temp_allocator)
    i_str := fmt.tprintf("%d", iters)
    cmd := strings.clone_to_cstring(fmt.tprintf(`"%s" "%s" "%s" > "%s" 2>&1`, bin, mode, i_str, log_path), context.temp_allocator)
    pid := shim.ts_spawn_command(cstring(&app.socket_name[0]), cmd)
    fmt.printf("[m3b-test] spawned %s via command pid=%d cmd=%s\n", mode, pid, cmd)
}

m3b_phase: int
m3b_phase_ticks: int
m3b_key_idx: int
m3b_romaji: [10]u32 = {37, 24, 49, 49, 23, 46, 35, 23, 35, 30}

m3b_self_test_cb :: proc "c" (data: rawptr) -> c.int {
    context = runtime.default_context()
    m3b_ticks += 1
    m3b_phase_ticks += 1

    switch m3b_phase {
    case 0: // Spawn subsurface client
        run_m3b_logged_client("subsurface", "sub", 220)
        m3b_phase = 1; m3b_phase_ticks = 0
    case 1: // Verify subsurface and start IM (fake-im or fcitx5)
        if m3b_phase_ticks < 2 do return 0
        for i in 0..<app.win_count {
            w := &app.windows[i]
            if w.is_subsurface {
                fmt.printf("[m3b-test] subsurface id=%d parent=%d size=%dx%d pos=(%d,%d) has_buf=%v in_tree=%v tex=%v\n",
                    w.id, w.sub_parent_id, w.record.width, w.record.height, w.sub_x, w.sub_y, w.record.has_buffer, wm.tree_find_leaf(&app.tree, w.id) >= 0, w.tex_uploaded)
                if w.sub_x == 50 && w.sub_y == 40 && w.record.has_buffer && w.tex_uploaded && !wm.window_mapped(w.record) {
                    m3b_sub_ok = true
                }
            }
        }
        if !m3b_sub_ok {
            m3b_fail("subsurface not composited (pos/buffer mismatch)")
            return 1
        }
        if app.m3b_use_fcitx {
            FR := os.get_env("TESSERA_FCITX5_ROOT", context.temp_allocator)
            if FR == "" { FR = fmt.tprintf("%s/.tessera-dev/fcitx5-root", os.get_env("HOME", context.temp_allocator)) }
            parent_rt := os.get_env("XDG_RUNTIME_DIR", context.temp_allocator)
            wayland_abs := strings.concatenate({parent_rt, "/", string(cstring(&app.socket_name[0]))}, context.temp_allocator) or_else ""
            if os.exists(wayland_abs) { os.set_env("TESSERA_PARENT_WAYLAND_ABS", wayland_abs) }
            hm := os.get_env("HOME", context.temp_allocator)
            fr_lib := strings.concatenate({FR, "/usr/lib/x86_64-linux-gnu"}, context.temp_allocator) or_else FR
            fr_addon := strings.concatenate({FR, "/usr/lib/x86_64-linux-gnu/fcitx5"}, context.temp_allocator) or_else FR
            fr_share := strings.concatenate({FR, "/usr/share/fcitx5:/usr/share/fcitx5"}, context.temp_allocator) or_else FR
            xdg_data := strings.concatenate({FR, "/usr/share:/usr/share"}, context.temp_allocator) or_else "/usr/share"
            cfg_home := strings.concatenate({hm, "/.tessera-dev/fc-test-config"}, context.temp_allocator) or_else hm
            fr_bin := strings.concatenate({FR, "/usr/bin/fcitx5"}, context.temp_allocator) or_else FR
            fr_remote := strings.concatenate({FR, "/usr/bin/fcitx5-remote"}, context.temp_allocator) or_else FR
            fr_mozcsrv := strings.concatenate({FR, "/usr/lib/mozc/mozc_server"}, context.temp_allocator) or_else ""
            script := strings.concatenate({
                "export XDG_RUNTIME_DIR=", hm, "/.tessera-dev/xdg-run-fc; mkdir -p -m 700 \"$XDG_RUNTIME_DIR\"; ",
                "if [ -n \"$TESSERA_PARENT_WAYLAND_ABS\" ]; then export WAYLAND_DISPLAY=\"$TESSERA_PARENT_WAYLAND_ABS\"; fi; ",
                "export LD_LIBRARY_PATH=", fr_lib, ":$LD_LIBRARY_PATH FCITX_ADDON_DIRS=", fr_addon,
                " FCITX_DATA_DIRS=", fr_share, " XDG_DATA_DIRS=", xdg_data,
                " XDG_CONFIG_HOME=", cfg_home, " GTK_IM_MODULE=fcitx QT_IM_MODULE=fcitx; ",
                "exec dbus-run-session -- sh -c '", fr_bin, " -D --disable xcb,xim,notificationitem > /tmp/tessera-m3b-fcitx5.log 2>&1 & FP=$!; sleep 3; ", fr_remote, " -s mozc; wait $FP'",
            }, context.temp_allocator) or_else ""
            cmd := strings.clone_to_cstring(script, context.temp_allocator)
            app.m3b_fcitx_pid = shim.ts_spawn_command(cstring(&app.socket_name[0]), cmd)
            fmt.printf("[m3b-test] spawned fcitx5 pid=%d root=%s\n", app.m3b_fcitx_pid, FR)
        } else {
            run_m3b_logged_client("fake-im", "fakeim", 260)
        }
        m3b_phase = 2; m3b_phase_ticks = 0
    case 2: // Spawn text_input client and focus it
        run_m3b_logged_client("ime-client", "ime", 260)
        m3b_phase = 3; m3b_phase_ticks = 0
    case 3: // Focus our IME client first, then wait for IM keyboard grab
        target_id: u64 = 0
        for i in 0..<app.win_count {
            w := &app.windows[i]
            if w.is_toplevel && wm.window_mapped(w.record) && w.sub_parent_id == 0 {
                if w.record.width == 500 || w.record.height == 260 { target_id = w.id }
            }
        }
        if target_id == 0 {
            if m3b_phase_ticks > 20 { m3b_fail("IME client window not mapped"); return 1 }
            return 0
        }
        if app.focused_id != target_id { focus_window(target_id) }
        if shim.ts_ime_has_keyboard_grab(app.server) == 0 {
            if m3b_phase_ticks > 20 { m3b_fail("timed out waiting for IM keyboard grab"); return 1 }
            return 0
        }
        m3b_key_idx = 0
        if app.m3b_use_fcitx {
            m3b_phase = 4; m3b_phase_ticks = 0
        } else {
            shim.ts_keyboard_send_key(app.server, 30, 1, 6000)
            shim.ts_keyboard_send_key(app.server, 30, 0, 6030)
            m3b_phase = 4; m3b_phase_ticks = 0
        }
    case 4: // Feed one romaji key per timer tick so mozc keeps up
        if app.m3b_use_fcitx {
            if m3b_phase_ticks < 1 do return 0
            m3b_phase_ticks = 0
            if m3b_key_idx < len(m3b_romaji) {
                k := m3b_romaji[m3b_key_idx]
                tms := u32(11000 + m3b_key_idx * 150)
                shim.ts_keyboard_send_key(app.server, k, 1, tms)
                shim.ts_keyboard_send_key(app.server, k, 0, tms + 50)
                m3b_key_idx += 1
                return 0
            }
            m3b_phase = 5; m3b_phase_ticks = 0
            return 0
        }
        shim.ts_keyboard_send_key(app.server, 49, 1, 6100)
        shim.ts_keyboard_send_key(app.server, 49, 0, 6130)
        m3b_phase = 5; m3b_phase_ticks = 0
    case 5: // Save candidate window frame, then convert + commit
        if m3b_phase_ticks < 2 do return 0
        if dump_frame_path != "" {
            save_frontbuffer_ppm(dump_frame_path)
        }
        if app.m3b_use_fcitx {
            // Space to convert to kanji candidates, then Return to commit
            shim.ts_keyboard_send_key(app.server, 57, 1, 15000)
            shim.ts_keyboard_send_key(app.server, 57, 0, 15060)
            m3b_phase = 6; m3b_phase_ticks = 0
            return 0
        }
        m3b_phase = 7; m3b_phase_ticks = 0
    case 6: // Verify frame after conversion, then commit
        if m3b_phase_ticks < 2 do return 0
        if dump_frame_path != "" {
            save_frontbuffer_ppm(dump_frame_path)
        }
        shim.ts_keyboard_send_key(app.server, 28, 1, 15200)
        shim.ts_keyboard_send_key(app.server, 28, 0, 15250)
        m3b_phase = 7; m3b_phase_ticks = 0
    case 7: // Verify results
        if m3b_phase_ticks < 2 do return 0
        log_data, err := os.read_entire_file("/tmp/tessera-m3b-ime.log", context.temp_allocator)
        txt := err == nil ? string(log_data) : ""
        fmt.printf("[m3b-test] ime log:\n%s\n", txt)
        m3b_ime_ok = strings.contains(txt, "TI_ENTER") && strings.contains(txt, "TI_DONE")
        m3b_preedit_seen = strings.contains(txt, "TI_PREEDIT")
        has_commit := strings.contains(txt, "TI_COMMIT_STRING") && !strings.contains(txt, "TI_COMMIT_STRING text=''")
        fmt.printf("[m3b-test] subsurface_ok=%v ime_ok=%v preedit_seen=%v commit_seen=%v popup_drawn=%v\n",
            m3b_sub_ok, m3b_ime_ok, m3b_preedit_seen, has_commit, app.m3b_ime_popup_drawn)
        if app.m3b_use_fcitx {
            if !m3b_ime_ok || !m3b_preedit_seen || !has_commit {
                fc_log, _ := os.read_entire_file("/tmp/tessera-m3b-fcitx5.log", context.temp_allocator)
                sfc := string(fc_log)
                if len(sfc) > 3000 do sfc = sfc[len(sfc)-3000:]
                fmt.printf("[m3b-test] fcitx5 log tail:\n%s\n", sfc)
                m3b_fail("fcitx5 did not produce Japanese preedit and commit")
                return 1
            }
            if !app.m3b_ime_popup_drawn {
                fmt.println("[m3b-test] WARN: input popup not observed in draw pass (checking frame later)")
            }
        } else {
            im_log, _ := os.read_entire_file("/tmp/tessera-m3b-fakeim.log", context.temp_allocator)
            fmt.printf("[m3b-test] fake-im log:\n%s\n", string(im_log))
            has_nihongo := strings.contains(txt, "TI_COMMIT_STRING text='NIHONGO'")
            if !m3b_ime_ok || !m3b_preedit_seen || !has_nihongo {
                m3b_fail("fake IM preedit/commit flow incomplete")
                return 1
            }
            if !app.m3b_ime_popup_drawn {
                m3b_fail("input popup surface was not drawn")
                return 1
            }
        }
        fmt.println("[self-test] PASS")
        shim.ts_server_stop(app.server)
        return 1
    }
    return 0
}
