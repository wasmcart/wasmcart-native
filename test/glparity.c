/*
 * glparity -- GL calls wasmcart's JavaScript host serves that wasmcart.h does
 * not declare (test/gl_parity_test.sh). A cart that imports one on a host
 * without it gets the stub for a missing import: nothing written, 0 returned.
 * three.c and cartwheel import several (occlusion queries, what a framebuffer's
 * colour attachment holds), so a host without them drew those carts wrong.
 *
 * At wc_init it makes a 48x40 RGBA8 framebuffer with a depth renderbuffer, a
 * 24-byte buffer, a program with one float uniform set to 0.25, and asks about
 * each. Every frame it runs two occlusion queries, one over a triangle that
 * covers the screen and one over the same triangle scissored away, and reads
 * their results when they are there. What it learned is in its debug fields:
 *
 *   fb_type 0x8C17 (unsigned normalized)   fb_red 8        fb_obj 0x1702 (texture)
 *   fb0_obj 0x8218 (the default framebuffer, asked as GL_BACK)
 *   rb_width 48    is_fb 1    is_rb 1    not_fb 0
 *   buf_size 24    tex_min 0x2600 (nearest)    uniform 0.25
 *   src_len (the fragment shader's length)     src_ok 1 (and its text)
 *   prec_bits > 0 (a highp float's precision)  attr_on 1   attr_size 2
 *   q_done 2 (both results read)   q_seen 1   q_hidden 0
 *   gl_error 0
 *   ubo_size 64, ubo_error 0: a 64-byte buffer written 16 bytes at a time, from
 *   offset 0 on, is still 64 bytes and every write is in range (a host that
 *   re-made the buffer at the size of a write at offset 0 left it 16 bytes)
 *
 * Built with -DCONTROL it makes none of those calls (glparity_control.wasc):
 * every field keeps its start value, as on a host that stubs them, and every
 * check must fail.
 *
 * Rebuild (emcc + a wasmcart checkout for wasmcart.h / wc_cart.h):
 *   emcc test/glparity.c -O2 -DWC_USE_GL -I../wasmcart/include -s STANDALONE_WASM=1 --no-entry \
 *     -s EXPORTED_FUNCTIONS='["_wc_init","_wc_render","_wc_get_info","_wc_debug_state"]' \
 *     -s ERROR_ON_UNDEFINED_SYMBOLS=0 -o glparity.wasm
 *   npx wasmcart-pack --wasm glparity.wasm --name glparity -o test/gl/glparity.wasc
 *   (and with -DCONTROL, --name glparity_control, for test/gl/glparity_control.wasc)
 */
#include "wasmcart.h"
#include "wc_cart.h"

_Static_assert(WC_ABI_VERSION == 4, "glparity expects wasmcart ABI v4");

#define WIDTH  128
#define HEIGHT 64

#define IMP(name) __attribute__((import_module("gl"), import_name(#name)))
IMP(glGenQueries) extern void glGenQueries(GLsizei n, GLuint* ids);
IMP(glBeginQuery) extern void glBeginQuery(GLenum target, GLuint id);
IMP(glEndQuery) extern void glEndQuery(GLenum target);
IMP(glGetQueryObjectuiv) extern void glGetQueryObjectuiv(GLuint id, GLenum pname, GLuint* params);
IMP(glGetFramebufferAttachmentParameteriv) extern void glGetFramebufferAttachmentParameteriv(GLenum target, GLenum attachment, GLenum pname, GLint* params);
IMP(glGetRenderbufferParameteriv) extern void glGetRenderbufferParameteriv(GLenum target, GLenum pname, GLint* params);
IMP(glIsFramebuffer) extern int glIsFramebuffer(GLuint id);
IMP(glIsRenderbuffer) extern int glIsRenderbuffer(GLuint id);
IMP(glGetBufferParameteriv) extern void glGetBufferParameteriv(GLenum target, GLenum pname, GLint* params);
IMP(glGetTexParameteriv) extern void glGetTexParameteriv(GLenum target, GLenum pname, GLint* params);
IMP(glGetUniformfv) extern void glGetUniformfv(GLuint program, GLint location, float* params);
IMP(glGetShaderSource) extern void glGetShaderSource(GLuint shader, GLsizei size, GLsizei* length, char* source);
IMP(glGetShaderPrecisionFormat) extern void glGetShaderPrecisionFormat(GLenum shader, GLenum precision, GLint* range, GLint* bits);
IMP(glGetVertexAttribiv) extern void glGetVertexAttribiv(GLuint index, GLenum pname, GLint* params);

#define Q_ANY_SAMPLES_PASSED 0x8C2F
#define Q_RESULT 0x8866
#define Q_RESULT_AVAILABLE 0x8867
#define FB_ATTACHMENT_OBJECT_TYPE 0x8CD0
#define FB_ATTACHMENT_RED_SIZE 0x8212
#define FB_ATTACHMENT_COMPONENT_TYPE 0x8211
#define G_BACK 0x0405
#define RB_WIDTH 0x8D42
#define BUF_SIZE 0x8764
#define UNIFORM_BUF 0x8A11
#define HIGH_FLOAT 0x8DF2
#define ATTRIB_ENABLED 0x8622
#define ATTRIB_SIZE 0x8623

static wc_pad_t pads[4];
static wc_time_t time_info;
static wc_info_t info;
static wc_host_info_t host_info;

static int32_t fb_type = -1, fb_red = -1, fb_obj = -1, fb0_obj = -1, rb_width = -1, is_fb = -1, is_rb = -1, not_fb = -1;
static int32_t buf_size = -1, tex_min = -1, src_len = -1, src_ok = -1, prec_bits = -1, attr_on = -1, attr_size = -1;
static int32_t q_done, q_seen = -1, q_hidden = -1, gl_error = -1, linked = -1;
static float uniform = -1;
static int32_t ubo_size = -1, ubo_error = -1;

WC_DEBUG_FIELDS(
    WC_DBG("fb_type", fb_type, WC_DBG_I32), WC_DBG("fb_red", fb_red, WC_DBG_I32), WC_DBG("fb_obj", fb_obj, WC_DBG_I32),
    WC_DBG("fb0_obj", fb0_obj, WC_DBG_I32), WC_DBG("rb_width", rb_width, WC_DBG_I32),
    WC_DBG("is_fb", is_fb, WC_DBG_I32), WC_DBG("is_rb", is_rb, WC_DBG_I32), WC_DBG("not_fb", not_fb, WC_DBG_I32),
    WC_DBG("buf_size", buf_size, WC_DBG_I32), WC_DBG("tex_min", tex_min, WC_DBG_I32), WC_DBG("uniform", uniform, WC_DBG_F32),
    WC_DBG("src_len", src_len, WC_DBG_I32), WC_DBG("src_ok", src_ok, WC_DBG_I32), WC_DBG("prec_bits", prec_bits, WC_DBG_I32),
    WC_DBG("attr_on", attr_on, WC_DBG_I32), WC_DBG("attr_size", attr_size, WC_DBG_I32),
    WC_DBG("q_done", q_done, WC_DBG_I32), WC_DBG("q_seen", q_seen, WC_DBG_I32), WC_DBG("q_hidden", q_hidden, WC_DBG_I32),
    WC_DBG("gl_error", gl_error, WC_DBG_I32), WC_DBG("linked", linked, WC_DBG_I32),
    WC_DBG("ubo_size", ubo_size, WC_DBG_I32), WC_DBG("ubo_error", ubo_error, WC_DBG_I32)
)

static const char* VS = "#version 300 es\nin vec2 p;\nvoid main() { gl_Position = vec4(p, 0.0, 1.0); }\n";
static const char* FS = "#version 300 es\nprecision highp float;\nuniform float u;\nout vec4 c;\nvoid main() { c = vec4(u, 0.5, 0.25, 1.0); }\n";
static const float TRI[6] = { -1, -1, 3, -1, -1, 3 };

static GLuint program, vao, vbo, fbo, tex, rbo, query[2];
static int q_state[2]; /* 0 idle, 1 result pending, 2 read */

static int len(const char* s) { int n = 0; while (s[n]) n++; return n; }
static int same(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

static GLuint shader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, 0);
    glCompileShader(s);
    return s;
}

__attribute__((export_name("wc_get_info")))
wc_info_t* wc_get_info(void) {
    info.version = WC_ABI_VERSION;
    info.width = WIDTH;
    info.height = HEIGHT;
    info.fb_ptr = 0;
    info.gpu_api = 1;
    info.input_ptr = (uint32_t)pads;
    info.time_ptr = (uint32_t)&time_info;
    info.host_info_ptr = (uint32_t)&host_info;
    info.flags = WC_FLAG_DEBUG;
    return &info;
}

__attribute__((export_name("wc_init")))
void wc_init(void) {
    GLuint vs = shader(GL_VERTEX_SHADER, VS);
    GLuint fs = shader(GL_FRAGMENT_SHADER, FS);
    program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 0, "p");
    glLinkProgram(program);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    linked = ok;
    glUseProgram(program);
    GLint loc = glGetUniformLocation(program, "u");
    glUniform1f(loc, 0.25f);

    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof TRI, TRI, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, 0, 0, 0);

    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 48, 40);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenRenderbuffers(1, &rbo);
    glBindRenderbuffer(GL_RENDERBUFFER, rbo);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, 48, 40);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rbo);

#ifndef CONTROL
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, FB_ATTACHMENT_COMPONENT_TYPE, &fb_type);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, FB_ATTACHMENT_RED_SIZE, &fb_red);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, FB_ATTACHMENT_OBJECT_TYPE, &fb_obj);
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, RB_WIDTH, &rb_width);
    is_fb = glIsFramebuffer(fbo);
    is_rb = glIsRenderbuffer(rbo);
    not_fb = glIsFramebuffer(fbo + 1000);
    glGetBufferParameteriv(GL_ARRAY_BUFFER, BUF_SIZE, &buf_size);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &tex_min);
    glGetUniformfv(program, loc, &uniform);
    static char text[256];
    GLsizei n = -1;
    glGetShaderSource(fs, sizeof text, &n, text);
    src_len = n;
    src_ok = same(text, FS);
    GLint range[2] = { 0, 0 }, bits = 0;
    glGetShaderPrecisionFormat(GL_FRAGMENT_SHADER, HIGH_FLOAT, range, &bits);
    prec_bits = bits;
    glGetVertexAttribiv(0, ATTRIB_ENABLED, &attr_on);
    glGetVertexAttribiv(0, ATTRIB_SIZE, &attr_size);
#endif
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
#ifndef CONTROL
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, G_BACK, FB_ATTACHMENT_OBJECT_TYPE, &fb0_obj);
    glGenQueries(2, query);
    gl_error = (int32_t)glGetError();
    static const float block[4] = { 1, 2, 3, 4 };
    GLuint ubo;
    glGenBuffers(1, &ubo);
    glBindBuffer(UNIFORM_BUF, ubo);
    glBufferData(UNIFORM_BUF, 64, 0, GL_DYNAMIC_DRAW);
    for (int i = 0; i < 4; i++) glBufferSubData(UNIFORM_BUF, i * 16, 16, block);
    ubo_error = (int32_t)glGetError();
    glGetBufferParameteriv(UNIFORM_BUF, BUF_SIZE, &ubo_size);
#endif
}

__attribute__((export_name("wc_render")))
void wc_render(void) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, WIDTH, HEIGHT);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.1f, 0.1f, 0.2f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(program);
    glBindVertexArray(vao);
#ifdef CONTROL
    glDrawArrays(GL_TRIANGLES, 0, 3);
#else
    for (int i = 0; i < 2; i++) {
        if (q_state[i] == 1) {
            GLuint avail = 0, result = 7;
            glGetQueryObjectuiv(query[i], Q_RESULT_AVAILABLE, &avail);
            if (!avail) continue;
            glGetQueryObjectuiv(query[i], Q_RESULT, &result);
            if (i == 0) q_seen = (int32_t)result; else q_hidden = (int32_t)result;
            q_state[i] = 2;
            q_done++;
        }
    }
    /* query 0: the triangle covers the screen; query 1: scissored away */
    for (int i = 0; i < 2; i++) {
        if (i == 1) { glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 0, 0); }
        if (q_state[i] == 0) glBeginQuery(Q_ANY_SAMPLES_PASSED, query[i]);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        if (q_state[i] == 0) { glEndQuery(Q_ANY_SAMPLES_PASSED); q_state[i] = 1; }
    }
    glDisable(GL_SCISSOR_TEST);
    gl_error |= (int32_t)glGetError();
#endif
}
