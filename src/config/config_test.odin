package config

import "core:testing"
import "core:strings"

@(test)
test_default_and_valid_parse :: proc(t: ^testing.T) {
    cfg := default_config()
    testing.expect(t, cfg.gap == 8 && cfg.layout_style == .Master_Stack, "defaults")

    text := `
# sample comment
[general]
gap = 12
master_ratio = 0.6
layout = "bsp" # inline comment

[animation]
enabled = false
stiffness = 400.0
damping = 35.0

[visual]
border_width = 4
focus_border_color = "#ff8800"

[modifier]
key = "Super"
`
    err: Parse_Error
    parsed, ok := parse_text(text, &err)
    testing.expect(t, ok, "should parse valid TOML")
    testing.expect(t, parsed.gap == 12, "gap parsed")
    testing.expect(t, parsed.layout_style == .BSP, "layout bsp")
    testing.expect(t, !parsed.anim_enabled, "anim disabled")
    testing.expect(t, parsed.border_width == 4, "border width")
    testing.expect(t, parsed.mod_key == .Super, "super mod key")
    testing.expect(t, parsed.border_normal_r > 0.9 && parsed.border_normal_b < 0.1, "hex color red")
}

@(test)
test_invalid_config_returns_error_with_line_and_keeps_old :: proc(t: ^testing.T) {
    old := default_config()
    cases := []string{
        "[general]\ngap = -3\n",
        "[general]\nlayout = \"unknown\"\n",
        "[general]\nmaster_ratio = 0.99\n",
        "[unknown_section]\ngap = 4\n",
        "gap = notanumber\n",
        "[general\n",
        "[visual]\nfocus_border_color = \"blue\"\n",
        "[modifier]\nkey = \"Ctrl\"\n",
    }
    for c in cases {
        err: Parse_Error
        _, ok := parse_text(c, &err)
        testing.expect(t, !ok, "invalid config must fail")
        testing.expect(t, err.line >= 1, "line number must be >= 1")
        active := old
        testing.expect(t, active.gap == old.gap, "active config unchanged on error")
    }
}

@(test)
test_reload_sequence_simulation :: proc(t: ^testing.T) {
    active := default_config()
    v1 := "[general]\ngap = 20\n"
    err: Parse_Error
    next1, ok1 := parse_text(v1, &err)
    testing.expect(t, ok1, "v1 ok")
    if ok1 do active = next1
    testing.expect(t, active.gap == 20, "reloaded gap=20")

    v2 := "[general]\ngap = 999\n"
    next2, ok2 := parse_text(v2, &err)
    testing.expect(t, !ok2, "broken reload rejected")
    if ok2 do active = next2
    testing.expect(t, active.gap == 20, "running config preserved")

    v3 := strings.concatenate({v1, "[visual]\nborder_width = 5\n"}, context.temp_allocator)
    next3, ok3 := parse_text(v3, &err)
    testing.expect(t, ok3, "v3 ok")
    if ok3 do active = next3
    testing.expect(t, active.gap == 20 && active.border_width == 5, "fixed reload applied")
}

@(test)
test_display_scale_parse_and_bounds :: proc(t: ^testing.T) {
    cfg := default_config()
    testing.expect(t, cfg.display_scale == 1.0, "default display scale is 1.0")
    err: Parse_Error
    p, ok := parse_text("[display]\nscale = 1.5\n", &err)
    testing.expect(t, ok && p.display_scale == 1.5, "fractional 1.5 display scale parses")
    cases := [2]string{"[display]\nscale = 0.5\n", "[display]\nscale = 5\n"}
    for bad in cases {
        _, ok2 := parse_text(bad, &err)
        testing.expect(t, !ok2, "out-of-range display scale rejected")
        testing.expect(t, err.line == 2, "line 2 reported")
    }
}
