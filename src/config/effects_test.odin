package config

import "core:testing"

@(test)
test_effects_section_and_grid :: proc(t: ^testing.T) {
    src := "[general]\nlayout = \"grid\"\n[effects]\nenabled = false\ncorner_radius = 18\nblur = true\nblur_strength = 6\nopen_fade = false\n"
    perr: Parse_Error
    c, ok := parse_text(src, &perr)
    testing.expect(t, ok, "valid effects section")
    testing.expect(t, c.layout_style == .Grid, "grid layout parsed")
    testing.expect(t, !c.fx_enabled && c.corner_radius == 18, "effects enabled/radius")
    testing.expect(t, c.fx_blur && c.blur_strength == 6 && !c.open_fade, "blur/open_fade parsed")
}

@(test)
test_effects_validation_and_defaults :: proc(t: ^testing.T) {
    perr: Parse_Error
    c, ok := parse_text("", &perr)
    testing.expect(t, ok, "empty defaults ok")
    testing.expect(t, c.fx_enabled && c.corner_radius == 10 && !c.fx_blur && c.open_fade, "default effects values")
    _, ok2 := parse_text("[effects]\ncorner_radius = 200\n", &perr)
    testing.expect(t, !ok2, "out-of-range corner_radius rejected")
}
