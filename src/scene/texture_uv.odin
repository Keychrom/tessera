package scene

// UV coordinates for sampling a surface texture into an upright quad.
// Wayland dmabuf with y_invert flag (or pre-rotated bottom-up storage) needs vertical flip.
tex_uv_rect :: proc(y_invert: bool) -> (u1, v1, u2, v2: f32) {
    if y_invert do return 0.0, 1.0, 1.0, 0.0
    return 0.0, 0.0, 1.0, 1.0
}
