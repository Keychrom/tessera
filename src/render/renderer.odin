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

    gl.Enable(gl.BLEND)
    gl.BlendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA)
    gl.Disable(gl.DEPTH_TEST)
    return r, true
}

deinit :: proc(r: ^Renderer) {
    if r == nil do return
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
    if tid, ok := r.surface_tex[surface_id]; ok {
        t := tid
        gl.DeleteTextures(1, &t)
        delete_key(&r.surface_tex, surface_id)
    }
}
