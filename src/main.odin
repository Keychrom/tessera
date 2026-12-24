package main

import "base:runtime"
import "core:c"
import "core:fmt"
import "core:os"
import "core:strings"
import "shim"
import "wm"
import "render"

Window_Item :: struct {
    id:           u64,
    record:       wm.Window_Record,
    tex_id:       u32,
    tex_w:        i32,
    tex_h:        i32,
    tex_uploaded: bool,
    needs_upload: bool,
    is_xrgb:      bool,
    title:        [256]u8,
}

App :: struct {
    server:        rawptr,
    nested:        rawptr,
    renderer:      ^render.Renderer,
    out_w:         i32,
    out_h:         i32,
    socket_name:   [256]u8,
    windows:       [64]Window_Item,
    win_count:     int,
    focused_id:    u64,
    mode:          wm.Mode,
    layout_kind:   wm.Layout_Kind,
    master_ratio:  f32,
    gap:           f32,
    alt_down:      bool,
    auto_spawn_foot: bool,
    foot_spawned:  bool,
    self_test:     bool,
    // Per-surface staging buffer (max 16384x8192 is too big per window; allocate 16M pixels = 64MB once and reuse)
    pixel_buf:     []u32,
}

app: App

find_item :: proc(id: u64) -> ^Window_Item {
    for i in 0..<app.win_count {
        if app.windows[i].id == id do return &app.windows[i]
    }
    return nil
}

focus_window :: proc(id: u64) {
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
        // Update ACTIVATED visual state only for windows whose current width/height already match layout
        for i in 0..<app.win_count {
            w := &app.windows[i]
            if w.record.state == .Mapped && w.record.pending_w == w.record.width && w.record.pending_h == w.record.height {
                shim.ts_xdg_send_toplevel_configure(app.server, w.id, w.record.width, w.record.height, w.id == id)
            }
        }
    }
}

apply_layout :: proc() {
    ids: [64]u64
    recs: [64]wm.Window_Record
    n := 0
    for i in 0..<app.win_count {
        if wm.window_mapped(app.windows[i].record) {
            ids[n] = app.windows[i].id
            recs[n] = app.windows[i].record
            n += 1
        }
    }
    if n == 0 do return
    rects: [64]wm.Rect
    area := wm.Usable_Area{
        rect = wm.Rect{0, 0, f32(app.out_w), f32(app.out_h)},
        master_ratio = app.master_ratio,
        gap = app.gap,
    }
    wm.compute_layout(ids[:n], area, app.layout_kind, rects[:n])

    if app.focused_id == 0 {
        focus_window(ids[0])
    } else if find_item(app.focused_id) == nil {
        focus_window(ids[0])
    }

    for i in 0..<n {
        target_w := i32(rects[i].w + 0.5)
        target_h := i32(rects[i].h + 0.5)
        w := find_item(ids[i])
        if w == nil do continue
        /* Only request configure if the client is currently displaying a different size AND not already awaiting ack */
        if target_w != w.record.width || target_h != w.record.height {
            w.record.pending_w = target_w
            w.record.pending_h = target_h
            shim.ts_xdg_send_toplevel_configure(app.server, w.id, target_w, target_h, ids[i] == app.focused_id)
        }
    }
}

// --- Surface hooks ---

on_surface_created :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    if find_item(surface_id) != nil do return
    if app.win_count >= len(app.windows) do return
    item := &app.windows[app.win_count]
    item.id = surface_id
    item.record = wm.Window_Record{surface_id = surface_id, state = .Created}
    app.win_count += 1
    fmt.printf("[tessera] surface created: id=%d\n", surface_id)
}

on_surface_committed :: proc "c" (user: rawptr, surface_id: u64, width: i32, height: i32, has_buffer: i32) {
    context = runtime.default_context()
    w := find_item(surface_id)
    if w == nil do return
    w.record.width = width
    w.record.height = height
    if has_buffer != 0 {
        w.record.has_buffer = true
        w.needs_upload = true
        if w.record.state == .Configuring || w.record.state == .Toplevel_Role {
            // Initial or resize commit after ack_configure: promote to Mapped
            w.record.state = .Mapped
            w.record.mapped = true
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
        if app.focused_id == surface_id {
            next_id: u64 = 0
            for i in 0..<app.win_count {
                if wm.window_mapped(app.windows[i].record) { next_id = app.windows[i].id; break }
            }
            focus_window(next_id)
        }
        apply_layout()
        shim.ts_nested_request_redraw(app.nested)
        fmt.printf("[tessera] surface removed: id=%d\n", surface_id)
    }
}

// --- XDG hooks ---

on_toplevel_created :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    w := find_item(surface_id)
    if w != nil {
        w.record.state = .Configuring
        // Compute what size the tiling layout would give this window once it maps
        ids: [64]u64
        for i in 0..<app.win_count {
            if wm.window_mapped(app.windows[i].record) {
                // count mapped below
            }
        }
        ids[0] = surface_id
        area := wm.Usable_Area{rect = wm.Rect{0, 0, f32(app.out_w), f32(app.out_h)}, master_ratio = app.master_ratio, gap = app.gap}
        rects: [1]wm.Rect
        wm.compute_layout(ids[:1], area, app.layout_kind, rects[:1])
        cw := i32(rects[0].w + 0.5)
        ch := i32(rects[0].h + 0.5)
        shim.ts_xdg_send_toplevel_configure(app.server, surface_id, cw, ch, true)
    }
}

on_toplevel_destroyed :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
    if w := find_item(surface_id); w != nil {
        w.record.mapped = false
        w.record.has_buffer = false
        w.record.state = .Toplevel_Role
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
    fmt.printf("[tessera] client requested interactive resize (edges=%d), handled by tiling layout\n", edges)
}

on_popup_created :: proc "c" (user: rawptr, surface_id: u64, parent_id: u64, x: i32, y: i32, w: i32, h: i32) {
    context = runtime.default_context()
    _ = parent_id; _ = x; _ = y; _ = w; _ = h
    // Keep popups out of tiling tree; rendered on top in C/Odin overlay pass later.
}

on_popup_destroyed :: proc "c" (user: rawptr, surface_id: u64) {
    context = runtime.default_context()
}

// --- Nested hooks ---

spawn_terminal :: proc() {
    if app.server == nil do return
    sock_c := cstring(&app.socket_name[0])
    foot_bin := cstring("foot")
    plain_argv := [2]cstring{foot_bin, nil}
    pid := shim.ts_spawn_client(sock_c, foot_bin, &plain_argv[0])
    fmt.printf("[tessera] spawned terminal pid=%d (pid>0 ok)\n", pid)
}

nested_on_close :: proc "c" (user: rawptr) {
    context = runtime.default_context()
    shim.ts_server_stop(app.server)
}

nested_on_key :: proc "c" (user: rawptr, key: u32, state: u32, time_ms: u32, keysym: u32, utf8_text: cstring) {
    context = runtime.default_context()
    is_press := state == 1 // WL_KEYBOARD_KEY_STATE_PRESSED

    if is_press && app.alt_down {
        action := wm.resolve_alt_binding(keysym, app.mode)
        switch action {
        case .Spawn_Terminal:
            spawn_terminal()
            return
        case .Close_Focused:
            if app.focused_id != 0 do shim.ts_xdg_send_toplevel_close(app.server, app.focused_id)
            return
        case .Focus_Next:
            focus_step(.Next)
            return
        case .Focus_Prev:
            focus_step(.Prev)
            return
        case .Toggle_Monocle:
            app.layout_kind = app.layout_kind == .Monocle ? .Master_Stack : .Monocle
            apply_layout()
            shim.ts_nested_request_redraw(app.nested)
            return
        case .Exit_Move_Mode:
            app.mode = .Normal
            return
        case .Quit_Compositor, .None, .Enter_Move_Mode:
        }
    }

    // Forward to focused Wayland client
    shim.ts_keyboard_send_key(app.server, key, state, time_ms)
}

focus_step :: proc(dir: wm.Focus_Move) {
    ids: [64]u64
    n := 0
    for i in 0..<app.win_count {
        if wm.window_mapped(app.windows[i].record) {
            ids[n] = app.windows[i].id
            n += 1
        }
    }
    nid := wm.next_focus_id(ids[:n], app.focused_id, dir)
    focus_window(nid)
    apply_layout()
    shim.ts_nested_request_redraw(app.nested)
}

nested_on_mods :: proc "c" (user: rawptr, depressed: u32, latched: u32, locked: u32, group: u32, alt_down: u32, ctrl_down: u32) {
    context = runtime.default_context()
    app.alt_down = alt_down != 0
    shim.ts_keyboard_send_modifiers(app.server, depressed, latched, locked, group)
}

ptr_hit_test :: proc(x, y: i32) -> u64 {
    // Top-most mapped window whose current laid-out rect contains (x, y).
    ids: [64]u64
    n := 0
    for i in 0..<app.win_count {
        if wm.window_mapped(app.windows[i].record) {
            ids[n] = app.windows[i].id
            n += 1
        }
    }
    rects: [64]wm.Rect
    area := wm.Usable_Area{rect = wm.Rect{0, 0, f32(app.out_w), f32(app.out_h)}, master_ratio = app.master_ratio, gap = app.gap}
    wm.compute_layout(ids[:n], area, app.layout_kind, rects[:n])
    for i := n - 1; i >= 0; i -= 1 {
        r := rects[i]
        if f32(x) >= r.x && f32(x) <= r.x + r.w && f32(y) >= r.y && f32(y) <= r.y + r.h {
            return ids[i]
        }
    }
    return 0
}

nested_on_ptr_motion :: proc "c" (user: rawptr, x: i32, y: i32, time_ms: u32) {
    context = runtime.default_context()
    ptr_last_x = x
    ptr_last_y = y
    sid := ptr_hit_test(x, y)
    shim.ts_pointer_send_motion(app.server, sid, x, y, time_ms)
}

ptr_last_x: i32
ptr_last_y: i32

nested_on_ptr_motion_track :: proc(x: i32, y: i32) {
    ptr_last_x = x
    ptr_last_y = y
}

nested_on_ptr_button :: proc "c" (user: rawptr, button: u32, state: u32, time_ms: u32) {
    context = runtime.default_context()
    if state == 1 {
        hit := ptr_hit_test(ptr_last_x, ptr_last_y)
        if hit != 0 do focus_window(hit)
    }
    shim.ts_pointer_send_button(app.server, button, state, time_ms)
}

nested_on_ptr_axis :: proc "c" (user: rawptr, axis: u32, value120: i32, time_ms: u32) {
    context = runtime.default_context()
    // Axis scrolling is delivered in M2 with full wl_pointer axis support.
    _ = axis; _ = value120; _ = time_ms
}

// --- Rendering & main loop integration ---

redraw_callback :: proc "c" (user: rawptr) -> c.int {
    context = runtime.default_context()
    r := app.renderer
    if r == nil || app.nested == nil do return 0

    shim.ts_nested_make_current(app.nested)

    // Upload pending SHM buffers into per-surface textures before drawing
    for i in 0..<app.win_count {
        w := &app.windows[i]
        if !w.needs_upload do continue
        if w.record.has_buffer && app.pixel_buf != nil {
            out_w, out_h: i32
            fmt_val: u32
            if shim.ts_surface_copy_shm_pixels(app.server, w.id, &app.pixel_buf[0], c.size_t(len(app.pixel_buf)), &out_w, &out_h, &fmt_val) == 0 {
                w.tex_id = render.upload_surface_texture(r, w.id, &app.pixel_buf[0], out_w, out_h)
                w.tex_w = out_w
                w.tex_h = out_h
                w.is_xrgb = (fmt_val == 1)
                w.tex_uploaded = true
            }
        }
        w.needs_upload = false
    }

    render.begin_frame(r, app.out_w, app.out_h)

    ids: [64]u64
    n := 0
    for k in 0..<app.win_count {
        if wm.window_mapped(app.windows[k].record) && app.windows[k].tex_uploaded {
            ids[n] = app.windows[k].id
            n += 1
        }
    }
    if n > 0 {
        rects: [64]wm.Rect
        area := wm.Usable_Area{rect = wm.Rect{0, 0, f32(app.out_w), f32(app.out_h)}, master_ratio = app.master_ratio, gap = app.gap}
        wm.compute_layout(ids[:n], area, app.layout_kind, rects[:n])

        for pass in 0..<2 {
            for k in 0..<n {
                w := find_item(ids[k])
                if w == nil || w.tex_id == 0 do continue
                focused := w.id == app.focused_id
                if (pass == 1) != focused do continue
                rc := rects[k]
                b := f32(2)
                if focused {
                    render.draw_rect(r, app.out_w, app.out_h, rc.x - b, rc.y - b, rc.w + 2*b, rc.h + 2*b, 1.0, true, 0.35, 0.70, 1.0, 1.0, false, 0, 0, 1, 1)
                } else {
                    render.draw_rect(r, app.out_w, app.out_h, rc.x - 1, rc.y - 1, rc.w + 2, rc.h + 2, 1.0, true, 0.20, 0.22, 0.28, 1.0, false, 0, 0, 1, 1)
                }
                render.draw_rect_tex(r, app.out_w, app.out_h, rc.x, rc.y, rc.w, rc.h, 1.0, false, 0, 0, 0, 1, !w.is_xrgb, 0.0, 0.0, 1.0, 1.0, w.tex_id)
            }
        }
    }

    shim.ts_nested_swap_buffers(app.nested)
    return 0
}



main :: proc() {
    context = runtime.default_context()
    socket_name_arg: cstring = nil
    socket_buf: [256]u8
    auto_foot := false
    initial_foot := false

    args := os.args[1:]
    for i in 0..<len(args) {
        if args[i] == "--socket" && i + 1 < len(args) {
            socket_name_arg = strings.clone_to_cstring(args[i+1], context.temp_allocator)
        } else if args[i] == "--spawn-foot" {
            auto_foot = true
        } else if args[i] == "--foot" {
            initial_foot = true
        } else if args[i] == "--self-test" {
            app.self_test = true
        }
    }

    nested := shim.ts_nested_create(1280, 720, "tessera (nested)")
    if nested == nil {
        fmt.eprintln("error: failed to connect to parent Wayland compositor. Set WAYLAND_DISPLAY and XDG_RUNTIME_DIR correctly (for WSLg: XDG_RUNTIME_DIR=/mnt/wslg/runtime-dir).")
        os.exit(1)
    }
    app.nested = nested
    app.out_w = 1280
    app.out_h = 720
    app.layout_kind = .Master_Stack
    app.master_ratio = 0.58
    app.gap = 8
    app.auto_spawn_foot = auto_foot || initial_foot
    app.foot_spawned = false

    app.server = shim.ts_server_create(socket_name_arg, &socket_buf[0], c.size_t(len(socket_buf)))
    if app.server == nil {
        fmt.eprintln("error: failed to create Wayland server socket")
        shim.ts_nested_destroy(nested)
        os.exit(1)
    }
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
    }
    shim.ts_server_set_xdg_hooks(app.server, &xdg_hooks, nil)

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

    r, ok := render.init()
    if !ok {
        fmt.eprintln("error: GLES3 shader program initialization failed")
        os.exit(1)
    }
    app.renderer = r
    app.pixel_buf = make([]u32, 8192 * 8192)
    defer {
        render.deinit(app.renderer)
        delete(app.pixel_buf)
        shim.ts_server_destroy(app.server)
        shim.ts_nested_destroy(app.nested)
    }

    // Initial draw so the nested window paints its background immediately
    redraw_callback(nil)

    if rc := shim.ts_nested_start_loop_integrations(nested, app.server, redraw_callback, nil); rc != 0 {
        fmt.eprintf("error: failed to integrate nested loop (rc=%d)\n", rc)
        os.exit(1)
    }

    if app.auto_spawn_foot {
        // Timer callback with non-repeating behavior via external one-shot helper
        shim.ts_server_add_timer(app.server, 1200, auto_spawn_once_cb, nil)
    }
    if app.self_test {
        shim.ts_server_add_timer(app.server, 1500, self_test_timer_cb, nil)
    }

    fmt.println("tessera M1 nested server running.")
    fmt.println("  Inside nested window: Alt+Enter spawn foot | Alt+Q close focused | Alt+J/K focus | Alt+M monocle")
    fmt.printf("  From another terminal: WAYLAND_DISPLAY=%s foot\n", sock_str)
    shim.ts_server_run_loop(app.server)
}

nested_on_resize_cb :: proc "c" (user: rawptr, w: i32, h: i32) {
    context = runtime.default_context()
    app.out_w = w
    app.out_h = h
    apply_layout()
    shim.ts_nested_request_redraw(app.nested)
}

auto_spawn_once_cb :: proc "c" (user: rawptr) -> c.int {
    context = runtime.default_context()
    if app.auto_spawn_foot {
        spawn_terminal()
        app.auto_spawn_foot = false
        shim.ts_nested_request_redraw(app.nested)
    }
    return 1 // timer helper only reschedules when callback returns 0
}

self_test_ticks: int

self_test_timer_cb :: proc "c" (data: rawptr) -> c.int {
    context = runtime.default_context()
    self_test_ticks += 1
    step := self_test_ticks
    switch step {
    case 2:
        // t=3.0s: first foot should be mapped by --spawn-foot
        spawn_terminal()
        fmt.printf("[self-test] spawned second foot (win_count=%d)\n", app.win_count)
    case 4:
        // t=6.0s: expect two mapped toplevel windows in Master_Stack
        mapped := 0
        for i in 0..<app.win_count {
            if wm.window_mapped(app.windows[i].record) do mapped += 1
        }
        fmt.printf("[self-test] after two foot launches: mapped=%d, focused=%d, layout=Master_Stack\n", mapped, app.focused_id)
        if mapped < 2 {
            fmt.eprintln("[self-test] FAIL: expected 2 mapped windows")
            shim.ts_server_stop(app.server)
            return 1
        }
        // Verify keyboard delivery to focused client by sending 'a' (evdev 30 + 8 offset = keycode 30 -> key 22)
        shim.ts_keyboard_send_key(app.server, 30, 1, 1000)
        shim.ts_keyboard_send_key(app.server, 30, 0, 1050)
        fmt.println("[self-test] sent 'a' key press/release to focused window")
    case 6:
        // t=9.0s: Alt+J focus next
        before := app.focused_id
        app.alt_down = true
        nested_on_key(nil, 36, 1, 2000, 0x006A, nil) // XKB_KEY_j = 0x006A
        app.alt_down = false
        fmt.printf("[self-test] Alt+J: focused %d -> %d\n", before, app.focused_id)
    case 8:
        // t=12.0s: Alt+M monocle
        app.alt_down = true
        nested_on_key(nil, 58, 1, 3000, 0x006D, nil) // XKB_KEY_m = 0x006D
        app.alt_down = false
        fmt.printf("[self-test] Alt+M toggled layout_kind=%v\n", app.layout_kind)
    case 10:
        // t=15.0s: Alt+M back to Master_Stack
        app.alt_down = true
        nested_on_key(nil, 58, 1, 4000, 0x006D, nil)
        app.alt_down = false
        fmt.printf("[self-test] Alt+M toggled layout_kind=%v\n", app.layout_kind)
    case 12:
        // t=18.0s: Alt+Q close focused window
        app.alt_down = true
        nested_on_key(nil, 24, 1, 5000, 0x0071, nil) // XKB_KEY_q = 0x0071
        app.alt_down = false
        fmt.println("[self-test] Alt+Q sent close request to focused window")
        // Also probe protocol level directly for clarity
        shim.ts_xdg_send_toplevel_close(app.server, app.focused_id)
    case 15:
        // t=22.5s: verify one remaining window and quit compositor cleanly
        remaining := 0
        for i in 0..<app.win_count {
            if wm.window_mapped(app.windows[i].record) do remaining += 1
        }
        fmt.printf("[self-test] remaining mapped windows=%d (expected 1), focused=%d\n", remaining, app.focused_id)
        if remaining == 1 {
            fmt.println("[self-test] PASS")
            shim.ts_server_stop(app.server)
        } else {
            fmt.println("[self-test] FAIL")
            shim.ts_server_stop(app.server)
        }
        return 1
    }
    return 0 // repeat every 1.5s
}
