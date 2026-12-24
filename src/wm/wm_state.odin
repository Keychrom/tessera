package wm

Surface_Map_State :: enum {
    Created,        /* wl_surface exists, xdg role not yet constructed */
    Toplevel_Role,  /* xdg_toplevel constructed, initial configure pending */
    Configuring,    /* initial or resize configure sent, waiting for ack + commit */
    Mapped,         /* at least one acked buffer committed; visible */
    Popup,          /* popup surface (tracked separately from tiling order) */
}

Window_Record :: struct {
    surface_id: u64,
    state:      Surface_Map_State,
    width:      i32,
    height:     i32,
    pending_w:  i32,
    pending_h:  i32,
    has_buffer: bool,
    focused:    bool,
    mapped:     bool,
}

Mode :: enum {
    Normal,
    Move_Resize,
}

Focus_Move :: enum {
    Next,
    Prev,
    Left,
    Right,
    Up,
    Down,
}

/* Pure state machine helpers: no I/O, no GL. */

window_mapped :: proc(rec: Window_Record) -> bool {
    return rec.state == .Mapped && rec.mapped && rec.has_buffer
}

mapped_surface_ids :: proc(records: []Window_Record, out_ids: []u64) -> int {
    n := 0
    for r in records {
        if window_mapped(r) && n < len(out_ids) {
            out_ids[n] = r.surface_id
            n += 1
        }
    }
    return n
}

/* Advance keyboard focus in stacking order of mapped windows; deterministic pure function. */
next_focus_id :: proc(ids: []u64, current: u64, dir: Focus_Move) -> u64 {
    if len(ids) == 0 do return 0
    if len(ids) == 1 do return ids[0]
    idx := -1
    for id, i in ids {
        if id == current { idx = i; break }
    }
    if idx < 0 do return ids[0]
    switch dir {
    case .Next, .Down, .Right:
        return ids[(idx + 1) % len(ids)]
    case .Prev, .Up, .Left:
        return ids[(idx - 1 + len(ids)) % len(ids)]
    }
    return ids[idx]
}

/* Alt-modifier keybind decisions. Returns action codes understood by main loop. */
Action_Kind :: enum {
    None,
    Spawn_Terminal,
    Close_Focused,
    Focus_Next,
    Focus_Prev,
    Toggle_Monocle,
    Quit_Compositor,
    Enter_Move_Mode,
    Exit_Move_Mode,
}

Key_Bind :: struct {
    keysym: u32,
    action: Action_Kind,
}

XKB_KEY_RETURN :: 0xFF0D
XKB_KEY_Q      :: 0x0071
XKB_KEY_q      :: 0x0071
XKB_KEY_Q_upper :: 0x0051
XKB_KEY_j      :: 0x006A
XKB_KEY_k      :: 0x006B
XKB_KEY_m      :: 0x006D
XKB_KEY_ESCAPE :: 0xFF1B
XKB_KEY_M_upper :: 0x004D

resolve_alt_binding :: proc(keysym: u32, mode: Mode) -> Action_Kind {
    switch mode {
    case .Move_Resize:
        if keysym == XKB_KEY_ESCAPE do return .Exit_Move_Mode
    case .Normal:
    }
    switch keysym {
    case XKB_KEY_RETURN: return .Spawn_Terminal
    case XKB_KEY_q, XKB_KEY_Q_upper: return .Close_Focused
    case XKB_KEY_j, 'J': return .Focus_Next
    case XKB_KEY_k, 'K': return .Focus_Prev
    case XKB_KEY_m, XKB_KEY_M_upper: return .Toggle_Monocle
    }
    return .None
}
