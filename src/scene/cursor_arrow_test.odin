package scene

import "core:testing"

@(test)
cursor_arrow_outline_and_fill_test :: proc(t: ^testing.T) {
    hx, hy := cursor_arrow_hotspot()
    testing.expect(t, hx == 1 && hy == 1, "fallback hotspot is tip at (1,1)")
    // Tip edge is outline (opaque black-ish)
    testing.expect(t, cursor_arrow_pixel(1, 1) == 0xff151515, "tip is opaque outline")
    // Interior sample around (4, 6) is solid white
    white_seen := false
    for y in i32(3)..<10 {
        for x in i32(2)..<8 {
            if cursor_arrow_pixel(x, y) == 0xffffffff do white_seen = true
        }
    }
    testing.expect(t, white_seen, "arrow interior contains solid white pixels")
    // Far bottom-right outside arrow is transparent
    testing.expect(t, cursor_arrow_pixel(22, 22) == 0, "outside arrow is transparent")
    testing.expect(t, cursor_arrow_pixel(-1, 0) == 0, "out-of-bounds is transparent")
}

@(test)
cursor_arrow_fill_sample_for_pixel_test :: proc(t: ^testing.T) {
    // Known interior point checked by M7 screenshot pixel assertion: (2, 5) local -> white fill
    testing.expect(t, cursor_arrow_pixel(2, 5) == 0xffffffff, "(2,5) is white fill")
}
