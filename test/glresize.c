/*
 * glresize -- a GL cart (gpu_api 1) that changes its own resolution while it
 * runs (wasmcart SPEC.md "Resolution changes", GPU carts), for
 * test/gpu_resize_test.sh.
 *
 * It writes the size of the NEXT frame into wc_info_t at the end of a
 * wc_render, as an engine does when the player picks a display resolution:
 * the host re-reads the size after every wc_render and gives the cart a
 * default framebuffer that holds the whole of its next frame.
 *
 *   frames  0..9    256x192   the size at load
 *   frames 10..19   512x384   a grow
 *   frames 20..29   768x432   a change of aspect (4:3 to 16:9)
 *   frames 30..39   256x192   a shrink
 *   frames 40..     128x96    below the size at load
 *
 * Every frame draws, at the size it is drawn in:
 *   - a RED bar across the TOP edge (an eighth of the height),
 *   - a GREEN bar down the LEFT edge (an eighth of the width),
 *   - a WHITE 32x32 square inside the top-left corner of the two bars,
 *   - a MAGENTA 32x32 square in the BOTTOM-RIGHT corner,
 * on dark blue. A host that kept the first framebuffer shows a cropped
 * corner of a larger frame (no magenta at the far corner, the red bar not at
 * the top), and a smaller frame in the corner of a picture of the old size.
 *
 * -DDUAL (glresize_dual.wasc): the same cart declaring gpu_api 2 and
 * importing a WebGPU function it only calls when the host selected WebGPU, as
 * an engine's one cart for both APIs (SPEC.md "WebGPU"). It has no WebGPU
 * renderer: run it on GL (WASMCART_NO_WGPU=1).
 *
 * -DHUGE (glresize_huge.wasc): at the end of frame 5 it asks for 9000x100,
 * over the host's limit per side, and goes on drawing 256x192: the host
 * refuses, says so once and keeps 256x192.
 *
 * Rebuild (wasi-sdk's clang, and a wasmcart checkout or npm package for
 * wasmcart.h and wasmcart-pack):
 *   for v in "glresize" "glresize_dual -DDUAL" "glresize_huge -DHUGE"; do set -- $v
 *     $WASI_SDK/bin/clang --target=wasm32 -nostdlib -O2 -I$WASMCART/include -Wl,--no-entry -s \
 *       -Wall $2 test/glresize.c -o $1.wasm
 *     node $WASMCART/bin/wasmcart-pack.js --wasm $1.wasm --name $1 -o test/gl/$1.wasc
 *   done
 */
#include "wasmcart.h"

__attribute__((import_module("gl"), import_name("glClearColor")))
extern void glClearColor(float r, float g, float b, float a);
__attribute__((import_module("gl"), import_name("glClear")))
extern void glClear(uint32_t mask);
__attribute__((import_module("gl"), import_name("glEnable")))
extern void glEnable(uint32_t cap);
__attribute__((import_module("gl"), import_name("glDisable")))
extern void glDisable(uint32_t cap);
__attribute__((import_module("gl"), import_name("glScissor")))
extern void glScissor(int x, int y, int w, int h);
__attribute__((import_module("gl"), import_name("glViewport")))
extern void glViewport(int x, int y, int w, int h);

#ifdef DUAL
__attribute__((import_module("env"), import_name("wgpuCreateInstance")))
extern void *wgpuCreateInstance(const void *descriptor);
#define HOST_FLAG_GPU_WGPU_BIT 0x02
#endif

#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_SCISSOR_TEST     0x0C11

static wc_info_t info;
static wc_pad_t pads[4];
static wc_time_t time_info;
static wc_host_info_t host_info;
static int W = 256, H = 192;
static int frame;

static void fill_rect_topdown(int x, int y_top, int w, int h, float r, float g, float b) {
    glScissor(x, H - (y_top + h), w, h);
    glClearColor(r, g, b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

__attribute__((export_name("wc_get_info")))
wc_info_t* wc_get_info(void) {
    info.version = WC_ABI_VERSION;
    info.width = (uint32_t)W;
    info.height = (uint32_t)H;
    info.fb_ptr = 0;
#ifdef DUAL
    info.gpu_api = 2;
#else
    info.gpu_api = 1;
#endif
    info.input_ptr = (uint32_t)pads;
    info.time_ptr = (uint32_t)&time_info;
    info.host_info_ptr = (uint32_t)&host_info;
    info.flags = 0;
    return &info;
}

__attribute__((export_name("wc_init")))
void wc_init(void) {
#ifdef DUAL
    if (host_info.flags & HOST_FLAG_GPU_WGPU_BIT) wgpuCreateInstance(0);
#endif
}

__attribute__((export_name("wc_render")))
void wc_render(void) {
    glViewport(0, 0, W, H);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.05f, 0.05f, 0.20f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    fill_rect_topdown(0, 0, W, H / 8, 1.0f, 0.1f, 0.1f);               /* red, top */
    fill_rect_topdown(0, 0, W / 8, H, 0.1f, 0.9f, 0.1f);               /* green, left */
    fill_rect_topdown(W / 8 + 8, H / 8 + 8, 32, 32, 1.0f, 1.0f, 1.0f); /* white, top-left */
    fill_rect_topdown(W - 32, H - 32, 32, 32, 1.0f, 0.1f, 1.0f);       /* magenta, bottom-right */
    glDisable(GL_SCISSOR_TEST);

    /* the size of the next frame, announced now */
    frame++;
#ifdef HUGE
    if (frame == 6) { info.width = 9000; info.height = 100; }
#else
    if (frame == 10) W = 512, H = 384;
    else if (frame == 20) W = 768, H = 432;
    else if (frame == 30) W = 256, H = 192;
    else if (frame == 40) W = 128, H = 96;
    info.width = (uint32_t)W;
    info.height = (uint32_t)H;
#endif
}
