package scene

import "core:testing"

@(test)
test_tex_uv_rect_normal :: proc(t: ^testing.T) {
    u1, v1, u2, v2 := tex_uv_rect(false)
    testing.expect(t, u1 == 0 && v1 == 0 && u2 == 1 && v2 == 1, "normal UV top-left origin")
}

@(test)
test_tex_uv_rect_y_invert :: proc(t: ^testing.T) {
    u1, v1, u2, v2 := tex_uv_rect(true)
    testing.expect(t, u1 == 0 && v1 == 1 && u2 == 1 && v2 == 0, "y_invert flips v endpoints only")
}
