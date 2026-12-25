package scene

import "core:testing"

@(test)
dnd_action_negotiation_test :: proc(t: ^testing.T) {
    both := u32(DND_ACTION_COPY | DND_ACTION_MOVE | DND_ACTION_ASK)
    testing.expect(t, dnd_action_mask_valid(both), "all standard actions mask is valid")
    testing.expect(t, !dnd_action_mask_valid(8), "unknown bit in mask is rejected")
    testing.expect(t, !dnd_action_preferred_valid(3), "multi-bit preferred action is rejected")

    // Preferred COPY selected when in both masks
    testing.expect(t, dnd_negotiate_action_pure(both, both, DND_ACTION_COPY) == DND_ACTION_COPY, "preferred copy honored")
    // Preferred MOVE falls back to COPY when target only supports COPY
    testing.expect(t, dnd_negotiate_action_pure(both, DND_ACTION_COPY, DND_ACTION_MOVE) == DND_ACTION_COPY, "fallback to copy")
    // No preferred: MOVE is preferred over ASK when COPY is absent
    testing.expect(t, dnd_negotiate_action_pure(both, DND_ACTION_MOVE | DND_ACTION_ASK, DND_ACTION_NONE) == DND_ACTION_MOVE, "move over ask")
    // Disjoint masks negotiate NONE
    testing.expect(t, dnd_negotiate_action_pure(DND_ACTION_COPY, DND_ACTION_MOVE, DND_ACTION_MOVE) == DND_ACTION_NONE, "disjoint gives none")
    // Invalid preferred or masks give NONE
    testing.expect(t, dnd_negotiate_action_pure(both, both, 16) == DND_ACTION_NONE, "invalid preferred rejected")
    testing.expect(t, dnd_negotiate_action_pure(8, both, DND_ACTION_COPY) == DND_ACTION_NONE, "invalid source mask rejected")
}

@(test)
lock_surface_policy_test :: proc(t: ^testing.T) {
    testing.expect(t, lock_draw_allows_role(false, SURFACE_ROLE_TOPLEVEL), "toplevel drawn when unlocked")
    testing.expect(t, !lock_draw_allows_role(true, SURFACE_ROLE_TOPLEVEL), "toplevel hidden when locked")
    testing.expect(t, !lock_draw_allows_role(true, SURFACE_ROLE_DND_ICON), "dnd icon hidden when locked")
    testing.expect(t, !lock_draw_allows_role(true, 4), "layer shell hidden when locked")
    testing.expect(t, lock_draw_allows_role(true, SURFACE_ROLE_LOCK), "lock surface drawn when locked")

    testing.expect(t, lock_focus_allows_role(true, SURFACE_ROLE_LOCK), "focus allowed on lock surface")
    testing.expect(t, !lock_focus_allows_role(true, SURFACE_ROLE_TOPLEVEL), "focus blocked on toplevel when locked")
    testing.expect(t, lock_focus_allows_role(false, SURFACE_ROLE_TOPLEVEL), "focus allowed on toplevel when unlocked")
}
