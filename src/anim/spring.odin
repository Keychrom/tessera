package anim

Spring :: struct {
    x:         f32,
    v:         f32,
    target:    f32,
    stiffness: f32,
    damping:   f32,
}

make_spring :: proc(initial: f32, stiffness: f32 = 220.0, damping: f32 = 26.0) -> Spring {
    return Spring{x = initial, v = 0, target = initial, stiffness = stiffness, damping = damping}
}

// Semi-implicit Euler step. Caller passes a small fixed dt (e.g. 1/240 s).
step :: proc(s: ^Spring, dt: f32) {
    if dt <= 0 do return
    force := s.stiffness * (s.target - s.x) - s.damping * s.v
    s.v += force * dt
    s.x += s.v * dt
}

// Advance over elapsed seconds by splitting into fixed substeps.
advance :: proc(s: ^Spring, elapsed: f32, max_dt: f32 = 1.0/240.0) {
    t := elapsed
    for t > 0 {
        dt := t
        if dt > max_dt do dt = max_dt
        step(s, dt)
        t -= dt
    }
}

is_settled :: proc(s: Spring, eps_pos: f32 = 0.1, eps_vel: f32 = 0.5) -> bool {
    diff := s.target - s.x
    if diff < 0 do diff = -diff
    v := s.v
    if v < 0 do v = -v
    return diff < eps_pos && v < eps_vel
}
