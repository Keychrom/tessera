package wm

import "core:testing"

@(test)
test_subsurface_origin_nested :: proc(t: ^testing.T) {
    ids := []u64{10, 20}
    parents := []u64{1, 10}
    rxs := []i32{15, 5}
    rys := []i32{20, -4}
    x, y, ok := subsurface_screen_origin(ids, parents, rxs, rys, 1, 100, 200)
    testing.expect(t, ok, "origin resolves")
    testing.expect(t, x == 120 && y == 216, "nested origin sums relative offsets")
}
