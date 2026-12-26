package config

import "core:fmt"
import "core:strings"
import "core:strconv"

// Pure TOML-subset configuration model and parser for tessera.
// Config holds fixed-size buffers (value semantics: safe to copy for live-reload rollback).

Mod_Key :: enum { Alt, Super }

Layout_Style :: enum { Master_Stack, BSP, Monocle, Grid }

Config :: struct {
    gap:             f32,
    master_ratio:    f32,
    layout_style:    Layout_Style,
    anim_enabled:    bool,
    pos_stiffness:   f32,
    pos_damping:     f32,
    size_stiffness:  f32,
    size_damping:    f32,
    border_width:    i32,
    mod_key:         Mod_Key,
    has_spawn_bind:  bool,
    spawn_key:       u32, // keysym
    spawn_command:   [128]u8,
    spawn_command_n: int,
    border_normal_r, border_normal_g, border_normal_b: f32,
    // [effects] (M5): 2-pass FBO shader effects; all can be disabled to fall back to direct 1-pass blit.
    fx_enabled:      bool,
    corner_radius:   f32, // px, 0 = square corners
    fx_blur:         bool, // background/window content blur (off by default: cost)
    blur_strength:   f32, // px radius 0..16
    open_fade:       bool, // scale/alpha spring on newly mapped windows
    display_scale:   f32,  // [display] output scale in 1.0..4.0 (integer or fractional, e.g. 1.5)
}

Parse_Error :: struct {
    line:    int, // 1-based line number (0 if file-level error)
    message: string,
}

set_cstr_buf :: proc(buf: ^[128]u8, n: ^int, s: string) {
    l := len(s)
    if l > len(buf) - 1 do l = len(buf) - 1
    for i in 0..<l { buf[i] = s[i] }
    for i in l..<len(buf) { buf[i] = 0 }
    n^ = l
}

command_str :: proc(c: ^Config) -> string {
    return string(c.spawn_command[:c.spawn_command_n])
}

default_config :: proc() -> Config {
    c := Config{
        gap = 8,
        master_ratio = 0.58,
        layout_style = .Master_Stack,
        anim_enabled = true,
        pos_stiffness = 300,
        pos_damping = 32,
        size_stiffness = 170,
        size_damping = 28,
        border_width = 2,
        mod_key = .Alt,
        has_spawn_bind = true,
        spawn_key = 0xFF0D, // XKB_KEY_Return
        border_normal_r = 0.35,
        border_normal_g = 0.70,
        border_normal_b = 1.0,
        fx_enabled = true,
        corner_radius = 10,
        fx_blur = false,
        blur_strength = 4.0,
        open_fade = true,
        display_scale = 1.0,
    }
    set_cstr_buf(&c.spawn_command, &c.spawn_command_n, "foot")
    return c
}

trim_space :: proc(s: string) -> string {
    return strings.trim(s, " \t\r\n")
}

strip_comment :: proc(line: string) -> string {
    in_quote := false
    escaped := false
    for i in 0..<len(line) {
        c := line[i]
        if escaped {
            escaped = false
            continue
        }
        if c == '\\' && in_quote {
            escaped = true
            continue
        }
        if c == '"' {
            in_quote = !in_quote
        } else if c == '#' && !in_quote {
            return line[:i]
        }
    }
    return line
}

parse_float_val :: proc(raw: string, line_no: int, field: string) -> (f32, Parse_Error) {
    s := trim_space(raw)
    v, ok := strconv.parse_f64(s)
    if !ok {
        return 0, Parse_Error{line = line_no, message = fmt.tprintf("%s must be a number, got '%s'", field, s)}
    }
    return f32(v), Parse_Error{}
}

parse_bool_val :: proc(raw: string, line_no: int, field: string) -> (bool, Parse_Error) {
    s := trim_space(raw)
    switch s {
    case "true":  return true, Parse_Error{}
    case "false": return false, Parse_Error{}
    }
    return false, Parse_Error{line = line_no, message = fmt.tprintf("%s must be true or false, got '%s'", field, s)}
}

parse_string_val :: proc(raw: string, line_no: int, field: string) -> (string, Parse_Error) {
    s := trim_space(raw)
    if len(s) < 2 || s[0] != '"' || s[len(s)-1] != '"' {
        return "", Parse_Error{line = line_no, message = fmt.tprintf("%s must be a quoted string, got '%s'", field, s)}
    }
    return s[1:len(s)-1], Parse_Error{}
}

key_name_to_keysym :: proc(name: string) -> (u32, bool) {
    s := trim_space(name)
    switch s {
    case "Return", "Enter": return 0xFF0D, true
    case "Escape", "Esc":   return 0xFF1B, true
    case "Space":           return 0x0020, true
    case "Tab":             return 0xFF09, true
    case "BackSpace":       return 0xFF08, true
    }
    if len(s) == 1 {
        c := s[0]
        if c >= 'A' && c <= 'Z' { return u32(c - 'A' + 'a'), true }
        if (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') { return u32(c), true }
    }
    return 0, false
}

parse_text :: proc(text: string, err: ^Parse_Error) -> (cfg: Config, ok: bool) {
    cfg = default_config()
    err^ = Parse_Error{}

    section := "root"
    line_no := 0

    // Pending [[bindings]] entry (committed when block ends)
    pend_in := false
    pend_key: u32 = 0
    pend_has_key := false
    pend_spawn := false
    pend_cmd: [128]u8
    pend_cmd_n := 0
    commit_pending :: proc(cfg: ^Config, pend_in: bool, pend_key: u32, pend_has_key: bool, pend_spawn: bool, pend_cmd: ^[128]u8, pend_cmd_n: int) {
        if !pend_in || !pend_spawn do return
        if pend_has_key do cfg.spawn_key = pend_key
        cfg.has_spawn_bind = true
        if pend_cmd_n > 0 {
            for i in 0..<pend_cmd_n { cfg.spawn_command[i] = pend_cmd[i] }
            cfg.spawn_command_n = pend_cmd_n
        }
    }

    lines := strings.split(text, "\n", context.temp_allocator)
    for raw_line in lines {
        line_no += 1
        line := trim_space(strip_comment(raw_line))
        if line == "" do continue

        if strings.has_prefix(line, "[[") || strings.has_prefix(line, "[") {
            commit_pending(&cfg, pend_in, pend_key, pend_has_key, pend_spawn, &pend_cmd, pend_cmd_n)
            pend_in = false
            pend_has_key = false
            pend_spawn = false
            pend_cmd_n = 0
        }
        if strings.has_prefix(line, "[[") {
            if !strings.has_suffix(line, "]]") {
                err^ = Parse_Error{line = line_no, message = "unterminated [[array of tables]] header"}
                return cfg, false
            }
            name := trim_space(line[2:len(line)-2])
            switch name {
            case "bindings":
                section = "bindings"
                pend_in = true
            case:
                section = "ignore_block"
            }
            continue
        }

        if strings.has_prefix(line, "[") {
            if !strings.has_suffix(line, "]") {
                err^ = Parse_Error{line = line_no, message = "unterminated [table] header"}
                return cfg, false
            }
            name := trim_space(line[1:len(line)-1])
            switch name {
            case "general":     section = "general"
            case "animation":   section = "animation"
            case "visual":      section = "visual"
            case "modifier":    section = "modifier"
            case "effects":     section = "effects"
            case "display":     section = "display"
            case:
                err^ = Parse_Error{line = line_no, message = fmt.tprintf("unknown section [%s]", name)}
                return cfg, false
            }
            continue
        }

        eq_idx := -1
        in_q := false
        for i in 0..<len(line) {
            if line[i] == '"' { in_q = !in_q }
            if line[i] == '=' && !in_q { eq_idx = i; break }
        }
        if eq_idx < 1 {
            err^ = Parse_Error{line = line_no, message = fmt.tprintf("expected key = value, got '%s'", line)}
            return cfg, false
        }
        key := trim_space(line[:eq_idx])
        val := trim_space(line[eq_idx+1:])
        if key == "" || val == "" {
            err^ = Parse_Error{line = line_no, message = "empty key or value"}
            return cfg, false
        }

        switch section {
        case "root", "general":
            switch key {
            case "gap":
                v, e := parse_float_val(val, line_no, "gap")
                if e.line != 0 { err^ = e; return cfg, false }
                if v < 0 || v > 128 {
                    err^ = Parse_Error{line = line_no, message = "gap must be between 0 and 128"}
                    return cfg, false
                }
                cfg.gap = v
            case "master_ratio":
                v, e := parse_float_val(val, line_no, "master_ratio")
                if e.line != 0 { err^ = e; return cfg, false }
                if v < 0.15 || v > 0.85 {
                    err^ = Parse_Error{line = line_no, message = "master_ratio must be between 0.15 and 0.85"}
                    return cfg, false
                }
                cfg.master_ratio = v
            case "layout":
                s, e := parse_string_val(val, line_no, "layout")
                if e.line != 0 { err^ = e; return cfg, false }
                switch s {
                case "master_stack": cfg.layout_style = .Master_Stack
                case "bsp":          cfg.layout_style = .BSP
                case "monocle":      cfg.layout_style = .Monocle
                case "grid":         cfg.layout_style = .Grid
                case:
                    err^ = Parse_Error{line = line_no, message = fmt.tprintf("layout must be 'master_stack', 'bsp', 'monocle' or 'grid', got '%s'", s)}
                    return cfg, false
                }
            }

        case "animation":
            switch key {
            case "enabled":
                b, e := parse_bool_val(val, line_no, "enabled")
                if e.line != 0 { err^ = e; return cfg, false }
                cfg.anim_enabled = b
            case "stiffness", "pos_stiffness":
                v, e := parse_float_val(val, line_no, key)
                if e.line != 0 { err^ = e; return cfg, false }
                if v < 10 || v > 2000 {
                    err^ = Parse_Error{line = line_no, message = "stiffness must be between 10 and 2000"}
                    return cfg, false
                }
                cfg.pos_stiffness = v
            case "damping", "pos_damping":
                v, e := parse_float_val(val, line_no, key)
                if e.line != 0 { err^ = e; return cfg, false }
                if v < 1 || v > 200 {
                    err^ = Parse_Error{line = line_no, message = "damping must be between 1 and 200"}
                    return cfg, false
                }
                cfg.pos_damping = v
            case "size_stiffness":
                v, e := parse_float_val(val, line_no, key)
                if e.line != 0 { err^ = e; return cfg, false }
                if v < 10 || v > 2000 {
                    err^ = Parse_Error{line = line_no, message = "size_stiffness out of range"}
                    return cfg, false
                }
                cfg.size_stiffness = v
            case "size_damping":
                v, e := parse_float_val(val, line_no, key)
                if e.line != 0 { err^ = e; return cfg, false }
                if v < 1 || v > 200 {
                    err^ = Parse_Error{line = line_no, message = "size_damping out of range"}
                    return cfg, false
                }
                cfg.size_damping = v
            }

        case "visual":
            switch key {
            case "border_width":
                v, e := parse_float_val(val, line_no, key)
                if e.line != 0 { err^ = e; return cfg, false }
                if v < 1 || v > 16 {
                    err^ = Parse_Error{line = line_no, message = "border_width must be between 1 and 16"}
                    return cfg, false
                }
                cfg.border_width = i32(v)
            case "focus_border_color":
                s, e := parse_string_val(val, line_no, key)
                if e.line != 0 { err^ = e; return cfg, false }
                r, g, b, ok_rgb := parse_hex_color(s)
                if !ok_rgb {
                    err^ = Parse_Error{line = line_no, message = fmt.tprintf("focus_border_color must be '#rrggbb', got '%s'", s)}
                    return cfg, false
                }
                cfg.border_normal_r, cfg.border_normal_g, cfg.border_normal_b = r, g, b
            }

        case "effects":
            switch key {
            case "enabled":
                b, e := parse_bool_val(val, line_no, "enabled")
                if e.line != 0 { err^ = e; return cfg, false }
                cfg.fx_enabled = b
            case "corner_radius":
                v, e := parse_float_val(val, line_no, key)
                if e.line != 0 { err^ = e; return cfg, false }
                if v < 0 || v > 64 {
                    err^ = Parse_Error{line = line_no, message = "corner_radius must be between 0 and 64"}
                    return cfg, false
                }
                cfg.corner_radius = v
            case "blur":
                b, e := parse_bool_val(val, line_no, "blur")
                if e.line != 0 { err^ = e; return cfg, false }
                cfg.fx_blur = b
            case "blur_strength":
                v, e := parse_float_val(val, line_no, key)
                if e.line != 0 { err^ = e; return cfg, false }
                if v < 0.5 || v > 16 {
                    err^ = Parse_Error{line = line_no, message = "blur_strength must be between 0.5 and 16"}
                    return cfg, false
                }
                cfg.blur_strength = v
            case "open_fade":
                b, e := parse_bool_val(val, line_no, "open_fade")
                if e.line != 0 { err^ = e; return cfg, false }
                cfg.open_fade = b
            }

        case "display":
            switch key {
            case "scale":
                v, e := parse_float_val(val, line_no, "display.scale")
                if e.line != 0 { err^ = e; return cfg, false }
                if v < 1.0 || v > 4.0 {
                    err^ = Parse_Error{line = line_no, message = "display.scale must be between 1.0 and 4.0"}
                    return cfg, false
                }
                cfg.display_scale = v
            }

        case "modifier":
            switch key {
            case "key":
                s, e := parse_string_val(val, line_no, "modifier.key")
                if e.line != 0 { err^ = e; return cfg, false }
                switch s {
                case "Alt", "Mod1":           cfg.mod_key = .Alt
                case "Super", "Logo", "Mod4": cfg.mod_key = .Super
                case:
                    err^ = Parse_Error{line = line_no, message = fmt.tprintf("modifier.key must be 'Alt' or 'Super', got '%s'", s)}
                    return cfg, false
                }
            }

        case "bindings":
            switch key {
            case "keys":
                s, e := parse_string_val(val, line_no, "keys")
                if e.line != 0 { err^ = e; return cfg, false }
                parts := strings.split(s, "+", context.temp_allocator)
                if len(parts) != 2 {
                    err^ = Parse_Error{line = line_no, message = fmt.tprintf("keys must be 'Mod+Key', got '%s'", s)}
                    return cfg, false
                }
                ks, kok := key_name_to_keysym(parts[1])
                if !kok {
                    err^ = Parse_Error{line = line_no, message = fmt.tprintf("unsupported key name '%s'", parts[1])}
                    return cfg, false
                }
                pend_key = ks
                pend_has_key = true
            case "action":
                s, e := parse_string_val(val, line_no, "action")
                if e.line != 0 { err^ = e; return cfg, false }
                if s == "spawn" || s == "spawn_terminal" {
                    pend_spawn = true
                }
            case "value":
                s, e := parse_string_val(val, line_no, "value")
                if e.line != 0 { err^ = e; return cfg, false }
                if s != "" {
                    set_cstr_buf(&pend_cmd, &pend_cmd_n, s)
                }
            }
        }
    }

    commit_pending(&cfg, pend_in, pend_key, pend_has_key, pend_spawn, &pend_cmd, pend_cmd_n)
    return cfg, true
}

hex_nibble :: proc(c: u8) -> (u8, bool) {
    switch {
    case c >= '0' && c <= '9': return c - '0', true
    case c >= 'a' && c <= 'f': return c - 'a' + 10, true
    case c >= 'A' && c <= 'F': return c - 'A' + 10, true
    }
    return 0, false
}

parse_hex_color :: proc(s: string) -> (r, g, b: f32, ok: bool) {
    if len(s) != 7 || s[0] != '#' do return 0, 0, 0, false
    r1, ok1 := hex_nibble(s[1]); r2, ok2 := hex_nibble(s[2])
    g1, ok3 := hex_nibble(s[3]); g2, ok4 := hex_nibble(s[4])
    b1, ok5 := hex_nibble(s[5]); b2, ok6 := hex_nibble(s[6])
    if !ok1 || !ok2 || !ok3 || !ok4 || !ok5 || !ok6 do return 0, 0, 0, false
    r = f32(int(r1)*16 + int(r2)) / 255.0
    g = f32(int(g1)*16 + int(g2)) / 255.0
    b = f32(int(b1)*16 + int(b2)) / 255.0
    return r, g, b, true
}
