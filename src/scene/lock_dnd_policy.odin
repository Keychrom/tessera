package scene

// M8: pure policy helpers for ext_session_lock_v1 and wl_data_device drag-and-drop.

DND_ACTION_NONE :: 0
DND_ACTION_COPY :: 1
DND_ACTION_MOVE :: 2
DND_ACTION_ASK  :: 4
DND_ACTION_MASK :: u32(DND_ACTION_COPY | DND_ACTION_MOVE | DND_ACTION_ASK)

SURFACE_ROLE_UNASSIGNED :: 0
SURFACE_ROLE_TOPLEVEL   :: 1
SURFACE_ROLE_LOCK       :: 7
SURFACE_ROLE_DND_ICON   :: 8

dnd_action_mask_valid :: proc(actions: u32) -> bool {
    return (actions & ~DND_ACTION_MASK) == 0
}

dnd_action_preferred_valid :: proc(preferred: u32) -> bool {
    switch preferred {
    case DND_ACTION_NONE, DND_ACTION_COPY, DND_ACTION_MOVE, DND_ACTION_ASK:
        return true
    }
    return false
}

// Negotiate a single DND action from source mask, target mask, and preferred action.
// Mirrors the compositor-side negotiation in c_shim/data_shim.c.
dnd_negotiate_action_pure :: proc(source_mask, target_mask, preferred: u32) -> u32 {
    if !dnd_action_mask_valid(source_mask) || !dnd_action_mask_valid(target_mask) do return DND_ACTION_NONE
    if !dnd_action_preferred_valid(preferred) do return DND_ACTION_NONE
    avail := source_mask & target_mask
    if preferred != DND_ACTION_NONE && (avail & preferred) != 0 {
        return preferred
    }
    if (avail & DND_ACTION_COPY) != 0 do return DND_ACTION_COPY
    if (avail & DND_ACTION_MOVE) != 0 do return DND_ACTION_MOVE
    if (avail & DND_ACTION_ASK) != 0 do return DND_ACTION_ASK
    return DND_ACTION_NONE
}

// While locked, normal windows/popups/layer-shell/IME/DND icons/cursors must not be drawn;
// only session lock surfaces (role 7) are drawn on top of the solid fallback background.
lock_draw_allows_role :: proc(locked: bool, role: i32) -> bool {
    if !locked do return true
    return role == SURFACE_ROLE_LOCK
}

// While locked, keyboard focus is only permitted on lock surfaces.
lock_focus_allows_role :: proc(locked: bool, role: i32) -> bool {
    if !locked do return true
    return role == SURFACE_ROLE_LOCK
}
