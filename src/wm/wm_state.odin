package wm

Surface_Map_State :: enum {
    Created,        /* wl_surface exists, xdg role not yet constructed */
    Toplevel_Role,  /* xdg_toplevel constructed, initial configure pending */
    Configuring,    /* initial or resize configure sent, waiting for ack + commit */
    Mapped,         /* at least one acked buffer committed; visible */
    Popup,          /* popup surface (tracked separately from tiling order) */
    Layer,          /* layer-shell surface (outside tiling tree, mapped flag tracks visibility) */
    Subsurface,     /* wl_subsurface child of another surface; outside tiling tree */
    Input_Popup,    /* zwp_input_popup_surface_v2 (IME candidate window), outside tiling tree */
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
    Overview,
    Layout_Edit,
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
    Focus_Left,
    Focus_Right,
    Focus_Up,
    Focus_Down,
    Toggle_Monocle,
    Toggle_BSP,
    Move_Focused_Left,
    Move_Focused_Right,
    Move_Focused_Up,
    Move_Focused_Down,
    Resize_H_Grow,
    Resize_H_Shrink,
    Resize_V_Grow,
    Resize_V_Shrink,
    Enter_Move_Mode,
    Exit_Move_Mode,
    Toggle_Grid,
    Enter_Layout_Mode,
    Exit_Layout_Mode,
    Toggle_Overview,
    Overview_Select,
    Overview_Cancel,
    Toggle_Fullscreen,
    Toggle_Maximize,
    Minimize_Focused,
    Restore_Minimized,
}

Key_Bind :: struct {
    keysym: u32,
    action: Action_Kind,
}

XKB_KEY_RETURN     :: 0xFF0D
XKB_KEY_ESCAPE     :: 0xFF1B
XKB_KEY_LEFT       :: 0xFF51
XKB_KEY_UP         :: 0xFF52
XKB_KEY_RIGHT      :: 0xFF53
XKB_KEY_DOWN       :: 0xFF54
XKB_KEY_Shift_L    :: 0xFFE1
XKB_KEY_h          :: 0x0068
XKB_KEY_j          :: 0x006A
XKB_KEY_k          :: 0x006B
XKB_KEY_l          :: 0x006C
XKB_KEY_m          :: 0x006D
XKB_KEY_q          :: 0x0071
XKB_KEY_r          :: 0x0072
XKB_KEY_b          :: 0x0062
XKB_KEY_g          :: 0x0067
XKB_KEY_v          :: 0x0076
XKB_KEY_H_upper    :: 0x0048
XKB_KEY_J_upper    :: 0x004A
XKB_KEY_K_upper    :: 0x004B
XKB_KEY_L_upper    :: 0x004C
XKB_KEY_M_upper    :: 0x004D
XKB_KEY_Q_upper    :: 0x0051
XKB_KEY_R_upper    :: 0x0052

// resolve_mode_binding maps key presses according to the modal state machine.
// - mod_down: configured compositor modifier (Alt or Super) held.
// - shift_down: Shift modifier held (distinguishes resize from move in Move_Resize).
resolve_mode_binding :: proc(keysym: u32, mode: Mode, mod_down: bool, shift_down: bool) -> Action_Kind {
    switch mode {
    case .Normal:
        if !mod_down do return .None
        switch keysym {
        case XKB_KEY_RETURN:                       return .Spawn_Terminal
        case XKB_KEY_q, XKB_KEY_Q_upper:           return .Close_Focused
        case XKB_KEY_j:                            return .Focus_Next
        case XKB_KEY_k:                            return .Focus_Prev
        case XKB_KEY_LEFT:                         return .Focus_Left
        case XKB_KEY_RIGHT:                        return .Focus_Right
        case XKB_KEY_UP:                           return .Focus_Up
        case XKB_KEY_DOWN:                         return .Focus_Down
        case XKB_KEY_m, XKB_KEY_M_upper:           return .Toggle_Monocle
        case XKB_KEY_b, XKB_KEY_B_upper:           return .Toggle_BSP
        case XKB_KEY_r, XKB_KEY_R_upper:           return .Enter_Move_Mode
        case XKB_KEY_g, XKB_KEY_G_upper:           return .Toggle_Grid
        case XKB_KEY_l, XKB_KEY_L_upper:           return .Enter_Layout_Mode
        case XKB_KEY_v, XKB_KEY_V_upper:           return .Toggle_Overview
        case XKB_KEY_f, XKB_KEY_F_upper:           return .Toggle_Fullscreen
        case XKB_KEY_x, XKB_KEY_x_upper:           return .Toggle_Maximize
        case XKB_KEY_z, XKB_KEY_Z_upper:           return .Minimize_Focused
        case XKB_KEY_u, XKB_KEY_U_upper:           return .Restore_Minimized
        }
        return .None

    case .Move_Resize:
        // Modal mode: plain keys (and Mod-modified keys) drive move/resize; Esc/Mod+R/Enter exits.
        if keysym == XKB_KEY_ESCAPE do return .Exit_Move_Mode
        if keysym == XKB_KEY_RETURN do return .Exit_Move_Mode
        if mod_down && (keysym == XKB_KEY_r || keysym == XKB_KEY_R_upper) do return .Exit_Move_Mode

        if shift_down {
            switch keysym {
            case XKB_KEY_h, XKB_KEY_LEFT, XKB_KEY_H_upper:  return .Resize_H_Shrink
            case XKB_KEY_l, XKB_KEY_RIGHT, XKB_KEY_L_upper: return .Resize_H_Grow
            case XKB_KEY_k, XKB_KEY_UP, XKB_KEY_K_upper:    return .Resize_V_Grow
            case XKB_KEY_j, XKB_KEY_DOWN, XKB_KEY_J_upper:  return .Resize_V_Shrink
            }
            return .None
        }

        switch keysym {
        case XKB_KEY_h, XKB_KEY_LEFT, XKB_KEY_H_upper:  return .Move_Focused_Left
        case XKB_KEY_l, XKB_KEY_RIGHT, XKB_KEY_L_upper: return .Move_Focused_Right
        case XKB_KEY_k, XKB_KEY_UP, XKB_KEY_K_upper:    return .Move_Focused_Up
        case XKB_KEY_j, XKB_KEY_DOWN, XKB_KEY_J_upper:  return .Move_Focused_Down
        }
        return .None

    case .Layout_Edit:
        // Branch-ratio editing mode: hjkl/arrows adjust the nearest split along that axis.
        if keysym == XKB_KEY_ESCAPE do return .Exit_Layout_Mode
        if keysym == XKB_KEY_RETURN do return .Exit_Layout_Mode
        if mod_down && (keysym == XKB_KEY_l || keysym == XKB_KEY_L_upper) do return .Exit_Layout_Mode
        switch keysym {
        case XKB_KEY_h, XKB_KEY_LEFT, XKB_KEY_H_upper:  return .Resize_H_Shrink
        case XKB_KEY_l, XKB_KEY_RIGHT, XKB_KEY_L_upper: return .Resize_H_Grow
        case XKB_KEY_k, XKB_KEY_UP, XKB_KEY_K_upper:    return .Resize_V_Grow
        case XKB_KEY_j, XKB_KEY_DOWN, XKB_KEY_J_upper:  return .Resize_V_Shrink
        }
        return .None

    case .Overview:
        // Overview (camera overview): hjkl/arrows move the selection, Enter/click/Alt+V confirm, Esc cancels.
        if keysym == XKB_KEY_ESCAPE do return .Overview_Cancel
        if keysym == XKB_KEY_RETURN do return .Overview_Select
        if mod_down && (keysym == XKB_KEY_v || keysym == XKB_KEY_V_upper) do return .Overview_Select
        switch keysym {
        case XKB_KEY_h, XKB_KEY_LEFT, XKB_KEY_H_upper:  return .Focus_Left
        case XKB_KEY_l, XKB_KEY_RIGHT, XKB_KEY_L_upper: return .Focus_Right
        case XKB_KEY_k, XKB_KEY_UP, XKB_KEY_K_upper:    return .Focus_Up
        case XKB_KEY_j, XKB_KEY_DOWN, XKB_KEY_J_upper:  return .Focus_Down
        }
        return .None
    }
    return .None
}

XKB_KEY_G_upper :: 0x0047
XKB_KEY_V_upper :: 0x0056
XKB_KEY_f :: 0x0066
XKB_KEY_F_upper :: 0x0046
XKB_KEY_x :: 0x0078
XKB_KEY_x_upper :: 0x0058
XKB_KEY_z :: 0x007A
XKB_KEY_Z_upper :: 0x005A
XKB_KEY_u :: 0x0075
XKB_KEY_U_upper :: 0x0055
XKB_KEY_B_upper :: 0x0042

resolve_alt_binding :: proc(keysym: u32, mode: Mode) -> Action_Kind {
    return resolve_mode_binding(keysym, mode, true, false)
}
