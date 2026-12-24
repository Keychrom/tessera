package anim

import "core:testing"

@(test)
test_spring_converges :: proc(t: ^testing.T) {
    s := make_spring(0)
    s.target = 100
    advance(&s, 4.0)
    testing.expect(t, is_settled(s), "spring should settle to target")
}

@(test)
test_spring_never_explodes :: proc(t: ^testing.T) {
    s := make_spring(0)
    s.target = 50
    for i in 0..<2000 {
        step(&s, 1.0 / 60.0)
        testing.expect(t, s.x == s.x, "spring value must not become NaN")
    }
}
