package scene

// UV coordinates for sampling a surface texture into an upright quad.
// Wayland dmabuf with y_invert flag (or pre-rotated bottom-up storage) needs vertical flip.
tex_uv_rect :: proc(y_invert: bool) -> (u1, v1, u2, v2: f32) {
    if y_invert do return 0.0, 1.0, 1.0, 0.0
    return 0.0, 0.0, 1.0, 1.0
}

// crop_uv_rect maps a normalized source crop [u0..u1, v0..v1] onto the texture's UV space.
crop_uv_rect :: proc(y_invert: bool, u0, v0, u1, v1: f32) -> (tu1, tv1, tu2, tv2: f32) {
    if y_invert do return u0, 1.0 - v0, u1, 1.0 - v1
    return u0, v0, u1, v1
}
