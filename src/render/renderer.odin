package render

import "core:fmt"
import "core:c"
import gl "vendor:OpenGL"
import "vendor:egl"

Renderer :: struct {
    program:     u32,
    vao:         u32,
    vbo:         u32,
    tex:         u32,
    tex_w:       i32,
    tex_h:       i32,
    tex_fmt:     u32,
    u_screen:    i32,
    u_rect:      i32,
    u_uv_rect:   i32,
    u_alpha:     i32,
    u_solid:     i32,
    u_color:     i32,
    u_premul:    i32,
    // Per-surface texture pool so multiple windows can draw distinct pixels
    surface_tex: map[u64]u32,
    // 2-pass FBO pipeline (M5): per-surface offscreen color target + composite program
    offscreen:   map[u64]Offscreen_Target,
    fx_program:  u32,
    fx_u_screen: i32,
    fx_u_rect:   i32,
    fx_u_uv:     i32,
    fx_u_alpha:  i32,
    fx_u_radius: i32,
    fx_u_blur:   i32,
    fx_u_srcpx:  i32,
    active_fbo_key: u64,
}

VERTEX_SHADER_SRC :: string(`#version 300 es
precision highp float;
uniform vec2 u_screen;
uniform vec4 u_rect;
uniform vec4 u_uv_rect;
out vec2 v_uv;
void main() {
    // gl_VertexID: 0,1,2,3 for TRIANGLE_STRIP
    vec2 pos = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
    // pos.y=0 is the top edge of the screen rect (ndc.y ~ +1). SHM row 0 is uploaded at
    // OpenGL texture coordinate v=0, so screen top must sample v=uv_y1 directly.
    v_uv = mix(u_uv_rect.xy, u_uv_rect.zw, pos);
    vec2 pixel = u_rect.xy + vec2(pos.x * u_rect.z, pos.y * u_rect.w);
    vec2 ndc = vec2(pixel.x / u_screen.x * 2.0 - 1.0, 1.0 - pixel.y / u_screen.y * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
}
`)

FRAGMENT_SHADER_SRC :: string(`#version 300 es
precision mediump float;
in vec2 v_uv;
uniform sampler2D u_tex;
uniform float u_alpha;
uniform float u_solid;
uniform vec4 u_color;
uniform float u_premul;
out vec4 out_color;
void main() {
    if (u_solid > 0.5) {
        out_color = vec4(u_color.rgb * u_color.a, u_color.a);
        return;
    }
    vec4 c = texture(u_tex, v_uv);
    // SHM ARGB8888 is premultiplied; XRGB8888 has arbitrary alpha byte, force 1.
    if (u_premul < 0.5) {
        c.a = 1.0;
    }
    out_color = vec4(c.rgb * u_alpha, c.a * u_alpha);
}
`)


FX_VERTEX_SHADER_SRC :: string(`#version 300 es
precision highp float;
uniform vec2 u_screen;
uniform vec4 u_rect;
uniform vec4 u_uv;
out vec2 v_uv;
out vec2 v_local_px;
void main() {
    vec2 pos = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
    // FBO color attachment row 0 is at v=0 in GL; offscreen pass draws top at v=0,
    // so when compositing onto screen top (pos.y=0) sample v=0 directly (flip via uniform/uv below).
    v_uv = vec2(mix(u_uv.x, u_uv.z, pos.x), mix(u_uv.y, u_uv.w, 1.0 - pos.y));
    v_local_px = pos * u_rect.zw;
    vec2 pixel = u_rect.xy + pos * u_rect.zw;
    vec2 ndc = vec2(pixel.x / u_screen.x * 2.0 - 1.0, 1.0 - pixel.y / u_screen.y * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
}
`)

FX_FRAGMENT_SHADER_SRC :: string(`#version 300 es
precision mediump float;
in vec2 v_uv;
in vec2 v_local_px;
uniform sampler2D u_tex;
uniform float u_alpha;
uniform float u_radius;
uniform float u_blur;
uniform vec2 u_srcpx;
out vec4 out_color;
void main() {
    vec2 half_size = u_srcpx * 0.5;
    float r = min(u_radius, min(half_size.x, half_size.y));
    // Signed distance from rounded rectangle boundary (local pixel coordinates, centered)
    vec2 p = v_local_px - u_srcpx * 0.5;
    vec2 q = abs(p) - half_size + vec2(r);
    float dist = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
    float mask = 1.0 - smoothstep(-0.75, 0.75, dist);
    if (mask <= 0.001) { out_color = vec4(0.0); return; }

    vec4 acc;
    if (u_blur > 0.05) {
        vec2 step_uv = vec2(u_blur, u_blur) / u_srcpx;
        acc = texture(u_tex, v_uv) * 0.24;
        acc += texture(u_tex, v_uv + vec2(step_uv.x, 0.0)) * 0.12;
        acc += texture(u_tex, v_uv - vec2(step_uv.x, 0.0)) * 0.12;
        acc += texture(u_tex, v_uv + vec2(0.0, step_uv.y)) * 0.12;
        acc += texture(u_tex, v_uv - vec2(0.0, step_uv.y)) * 0.12;
        acc += texture(u_tex, v_uv + step_uv) * 0.07;
        acc += texture(u_tex, v_uv - step_uv) * 0.07;
        acc += texture(u_tex, v_uv + vec2(step_uv.x, -step_uv.y)) * 0.07;
        acc += texture(u_tex, v_uv - vec2(step_uv.x, -step_uv.y)) * 0.07;
    } else {
        acc = texture(u_tex, v_uv);
    }
    out_color = acc * (u_alpha * mask);
}
`)

compile_shader :: proc(kind: u32, src_text: string) -> (u32, bool) {
    s := gl.CreateShader(kind)
    src_ptr := cstring(raw_data(src_text))
    src_len := i32(len(src_text))
    gl.ShaderSource(s, 1, &src_ptr, &src_len)
    gl.CompileShader(s)
    status: i32
    gl.GetShaderiv(s, gl.COMPILE_STATUS, &status)
    if status == 0 {
        buf: [2048]u8
        length: i32
        gl.GetShaderInfoLog(s, i32(len(buf)), &length, &buf[0])
        fmt.eprintf("shader compile error: %s\n", string(buf[:int(length)]))
        gl.DeleteShader(s)
        return 0, false
    }
    return s, true
}

init :: proc() -> (r: ^Renderer, ok: bool) {
    r = new(Renderer)
    gl.load_gles_up_to(3, 0, egl.gl_set_proc_address)

    vs, ok_vs := compile_shader(gl.VERTEX_SHADER, VERTEX_SHADER_SRC)
    fs, ok_fs := compile_shader(gl.FRAGMENT_SHADER, FRAGMENT_SHADER_SRC)
    if !ok_vs || !ok_fs {
        if ok_vs do gl.DeleteShader(vs)
        if ok_fs do gl.DeleteShader(fs)
        free(r)
        return nil, false
    }
    prog := gl.CreateProgram()
    gl.AttachShader(prog, vs)
    gl.AttachShader(prog, fs)
    gl.LinkProgram(prog)
    gl.DeleteShader(vs)
    gl.DeleteShader(fs)
    status: i32
    gl.GetProgramiv(prog, gl.LINK_STATUS, &status)
    if status == 0 {
        buf: [2048]u8
        length: i32
        gl.GetProgramInfoLog(prog, i32(len(buf)), &length, &buf[0])
        fmt.eprintf("program link error: %s\n", string(buf[:int(length)]))
        gl.DeleteProgram(prog)
        free(r)
        return nil, false
    }
    r.program = prog
    r.surface_tex = make(map[u64]u32)
    gl.UseProgram(prog)
    gl.Uniform1i(gl.GetUniformLocation(prog, "u_tex"), 0)

    r.u_screen  = gl.GetUniformLocation(prog, "u_screen")
    r.u_rect    = gl.GetUniformLocation(prog, "u_rect")
    r.u_uv_rect = gl.GetUniformLocation(prog, "u_uv_rect")
    r.u_alpha   = gl.GetUniformLocation(prog, "u_alpha")
    r.u_solid   = gl.GetUniformLocation(prog, "u_solid")
    r.u_color   = gl.GetUniformLocation(prog, "u_color")
    r.u_premul  = gl.GetUniformLocation(prog, "u_premul")

    gl.GenVertexArrays(1, &r.vao)
    gl.BindVertexArray(r.vao)
    gl.GenBuffers(1, &r.vbo)
    gl.BindBuffer(gl.ARRAY_BUFFER, r.vbo)
    gl.GenTextures(1, &r.tex)
    gl.BindTexture(gl.TEXTURE_2D, r.tex)
    gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, i32(gl.LINEAR))
    gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, i32(gl.LINEAR))
    gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, i32(gl.CLAMP_TO_EDGE))
    gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, i32(gl.CLAMP_TO_EDGE))

    // 2-pass composite program (rounded corners + optional blur)
    fvs, ok_fvs := compile_shader(gl.VERTEX_SHADER, FX_VERTEX_SHADER_SRC)
    ffs, ok_ffs := compile_shader(gl.FRAGMENT_SHADER, FX_FRAGMENT_SHADER_SRC)
    if !ok_fvs || !ok_ffs {
        deinit(r)
        return nil, false
    }
    fx_prog := gl.CreateProgram()
    gl.AttachShader(fx_prog, fvs)
    gl.AttachShader(fx_prog, ffs)
    gl.LinkProgram(fx_prog)
    gl.DeleteShader(fvs)
    gl.DeleteShader(ffs)
    gl.GetProgramiv(fx_prog, gl.LINK_STATUS, &status)
    if status == 0 {
        deinit(r)
        return nil, false
    }
    r.fx_program = fx_prog
    gl.UseProgram(fx_prog)
    gl.Uniform1i(gl.GetUniformLocation(fx_prog, "u_tex"), 0)
    r.fx_u_screen = gl.GetUniformLocation(fx_prog, "u_screen")
    r.fx_u_rect   = gl.GetUniformLocation(fx_prog, "u_rect")
    r.fx_u_uv     = gl.GetUniformLocation(fx_prog, "u_uv")
    r.fx_u_alpha  = gl.GetUniformLocation(fx_prog, "u_alpha")
    r.fx_u_radius = gl.GetUniformLocation(fx_prog, "u_radius")
    r.fx_u_blur   = gl.GetUniformLocation(fx_prog, "u_blur")
    r.fx_u_srcpx  = gl.GetUniformLocation(fx_prog, "u_srcpx")
    r.offscreen = make(map[u64]Offscreen_Target)

    gl.Enable(gl.BLEND)
    gl.BlendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA)
    gl.Disable(gl.DEPTH_TEST)
    return r, true
}

deinit :: proc(r: ^Renderer) {
    if r == nil do return
    for _, t in r.offscreen {
        tt := t
        if tt.fbo != 0 do gl.DeleteFramebuffers(1, &tt.fbo)
        if tt.tex != 0 do gl.DeleteTextures(1, &tt.tex)
    }
    if r.offscreen != nil do delete(r.offscreen)
    if r.fx_program != 0 do gl.DeleteProgram(r.fx_program)
    for _, t in r.surface_tex {
        tt := t
        gl.DeleteTextures(1, &tt)
    }
    delete(r.surface_tex)
    if r.tex != 0 do gl.DeleteTextures(1, &r.tex)
    if r.vbo != 0 do gl.DeleteBuffers(1, &r.vbo)
    if r.vao != 0 do gl.DeleteVertexArrays(1, &r.vao)
    if r.program != 0 do gl.DeleteProgram(r.program)
    free(r)
}

begin_frame :: proc(r: ^Renderer, out_w, out_h: i32) {
    gl.Viewport(0, 0, out_w, out_h)
    // Dark slate background so window borders stand out
    gl.ClearColor(0.09, 0.10, 0.13, 1.0)
    gl.Clear(gl.COLOR_BUFFER_BIT)
}

// draw_rect draws either a solid color (solid=true) or texture `tex_id` (or r.tex when tex_id==0).
draw_rect_tex :: proc(r: ^Renderer, screen_w, screen_h: i32, x, y, w, h: f32,
                      alpha: f32, solid: bool, cr, cg, cb, ca: f32, premul: bool,
                      uv_x1, uv_y1, uv_x2, uv_y2: f32, tex_id: u32 = 0) {
    gl.UseProgram(r.program)
    gl.BindVertexArray(r.vao)
    gl.ActiveTexture(gl.TEXTURE0)
    gl.BindTexture(gl.TEXTURE_2D, tex_id != 0 ? tex_id : r.tex)
    gl.Uniform2f(r.u_screen, f32(screen_w), f32(screen_h))
    gl.Uniform4f(r.u_rect, x, y, w, h)
    gl.Uniform4f(r.u_uv_rect, uv_x1, uv_y1, uv_x2, uv_y2)
    gl.Uniform1f(r.u_alpha, alpha)
    if solid {
        gl.Uniform1f(r.u_solid, 1.0)
        gl.Uniform4f(r.u_color, cr, cg, cb, ca)
    } else {
        gl.Uniform1f(r.u_solid, 0.0)
        gl.Uniform1f(r.u_premul, premul ? 1.0 : 0.0)
    }
    gl.DrawArrays(gl.TRIANGLE_STRIP, 0, 4)
}

draw_rect :: proc(r: ^Renderer, screen_w, screen_h: i32, x, y, w, h: f32,
                  alpha: f32, solid: bool, cr, cg, cb, ca: f32, premul: bool,
                  uv_x1, uv_y1, uv_x2, uv_y2: f32) {
    draw_rect_tex(r, screen_w, screen_h, x, y, w, h, alpha, solid, cr, cg, cb, ca, premul, uv_x1, uv_y1, uv_x2, uv_y2, 0)
}

upload_surface_texture :: proc(r: ^Renderer, surface_id: u64, pixels: [^]u32, w, h: i32) -> u32 {
    tid := r.surface_tex[surface_id]
    if tid == 0 {
        gl.GenTextures(1, &tid)
        r.surface_tex[surface_id] = tid
        gl.BindTexture(gl.TEXTURE_2D, tid)
        gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, i32(gl.LINEAR))
        gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, i32(gl.LINEAR))
        gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, i32(gl.CLAMP_TO_EDGE))
        gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, i32(gl.CLAMP_TO_EDGE))
    } else {
        gl.BindTexture(gl.TEXTURE_2D, tid)
    }
    gl.PixelStorei(gl.UNPACK_ALIGNMENT, 1)
    gl.TexImage2D(gl.TEXTURE_2D, 0, i32(gl.RGBA), w, h, 0, gl.BGRA, gl.UNSIGNED_BYTE, pixels)
    return tid
}

remove_surface_texture :: proc(r: ^Renderer, surface_id: u64) {
    if r == nil do return
    if r.offscreen != nil {
        if _, ok := r.offscreen[surface_id]; ok {
            t := r.offscreen[surface_id]
            if t.fbo != 0 do gl.DeleteFramebuffers(1, &t.fbo)
            if t.tex != 0 do gl.DeleteTextures(1, &t.tex)
            delete_key(&r.offscreen, surface_id)
        }
    }
    if tid, ok := r.surface_tex[surface_id]; ok {
        t := tid
        gl.DeleteTextures(1, &t)
        delete_key(&r.surface_tex, surface_id)
    }
}

Offscreen_Target :: struct {
    fbo: u32,
    tex: u32,
    w, h: i32,
}

// Ensure an FBO of (w, h) exists for key. Returns texture id (0 on failure).
ensure_offscreen :: proc(r: ^Renderer, key: u64, w, h: i32) -> u32 {
    if r == nil || w < 1 || h < 1 do return 0
    t := r.offscreen[key]
    need_alloc := (t.tex == 0 || t.w != w || t.h != h)
    if t.tex == 0 {
        gl.GenTextures(1, &t.tex)
        gl.BindTexture(gl.TEXTURE_2D, t.tex)
        gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, i32(gl.LINEAR))
        gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, i32(gl.LINEAR))
        gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, i32(gl.CLAMP_TO_EDGE))
        gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, i32(gl.CLAMP_TO_EDGE))
    } else {
        gl.BindTexture(gl.TEXTURE_2D, t.tex)
    }
    t.w, t.h = w, h
    if need_alloc {
        gl.TexImage2D(gl.TEXTURE_2D, 0, i32(gl.RGBA), w, h, 0, gl.RGBA, gl.UNSIGNED_BYTE, nil)
    }
    if t.fbo == 0 {
        gl.GenFramebuffers(1, &t.fbo)
    }
    gl.BindFramebuffer(gl.FRAMEBUFFER, t.fbo)
    gl.FramebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, t.tex, 0)
    ok := (gl.CheckFramebufferStatus(gl.FRAMEBUFFER) == gl.FRAMEBUFFER_COMPLETE)
    gl.BindFramebuffer(gl.FRAMEBUFFER, 0)
    r.offscreen[key] = t
    if !ok do return 0
    return t.tex
}

// begin_surface_offscreen binds the FBO for local drawing with draw_rect_tex(..., out_w=w, out_h=h).
begin_surface_offscreen :: proc(r: ^Renderer, key: u64, w, h: i32) -> bool {
    if ensure_offscreen(r, key, w, h) == 0 do return false
    t := r.offscreen[key]
    r.active_fbo_key = key
    gl.BindFramebuffer(gl.FRAMEBUFFER, t.fbo)
    gl.Viewport(0, 0, w, h)
    gl.ClearColor(0, 0, 0, 0)
    gl.Clear(gl.COLOR_BUFFER_BIT)
    return true
}

end_surface_offscreen :: proc(r: ^Renderer, screen_w, screen_h: i32) {
    if r == nil do return
    gl.BindFramebuffer(gl.FRAMEBUFFER, 0)
    r.active_fbo_key = 0
    gl.Viewport(0, 0, screen_w, screen_h)
}

// Blit a previously rendered offscreen target to screen with rounded corners / optional blur.
// FBO contents have top-left at GL y=0 -> texture v=0 is the bottom of the FBO image when read
// through OpenGL, because drawing into an FBO writes GL bottom at y=0. So we flip UV vertically.
blit_surface_fbo :: proc(r: ^Renderer, screen_w, screen_h: i32, key: u64,
                         x, y, w, h, alpha, corner_radius, blur_px, src_tex_w, src_tex_h: f32) {
    t, ok := r.offscreen[key]
    if !ok || t.tex == 0 do return
    _, _ = src_tex_w, src_tex_h
    gl.UseProgram(r.fx_program)
    gl.BindVertexArray(r.vao)
    gl.ActiveTexture(gl.TEXTURE0)
    gl.BindTexture(gl.TEXTURE_2D, t.tex)
    gl.Uniform2f(r.fx_u_screen, f32(screen_w), f32(screen_h))
    gl.Uniform4f(r.fx_u_rect, x, y, w, h)
    gl.Uniform4f(r.fx_u_uv, 0, 0, 1, 1)
    gl.Uniform1f(r.fx_u_alpha, alpha)
    gl.Uniform1f(r.fx_u_radius, corner_radius)
    gl.Uniform1f(r.fx_u_blur, blur_px)
    // Pass on-screen destination size in pixels for the rounded-corner SDF so corners stay circular
    // in screen space regardless of window scale.
    gl.Uniform2f(r.fx_u_srcpx, w, h)
    gl.DrawArrays(gl.TRIANGLE_STRIP, 0, 4)
}
