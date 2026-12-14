/*
 * swresize -- a framebuffer cart (gpu_api 0, fb_ptr) that changes its
 * resolution while it runs (wasmcart SPEC.md "Resolution changes"), for
 * test/gpu_resize_test.sh. Its framebuffer holds 128x96, and a frame is drawn
 * at the size written into wc_info_t in the same wc_render:
 *
 *   frames  0..9    64x48    the size at load
 *   frames 10..19   128x96   a grow, inside the framebuffer
 *   frames 20..29   32x24    a shrink
 *   frames 30..     70000x70000 written into wc_info_t, with no memory behind
 *                   it; the cart goes on drawing 32x24. The host must refuse
 *                   it, say so once and keep 32x24
 *
 * Every frame: a red bar across the top (an eighth of the height), a green
 * bar down the left (an eighth of the width), a magenta 8x8 square in the
 * bottom-right corner, on dark blue.
 *
 * Rebuild (wasi-sdk's clang, and a wasmcart checkout or npm package):
 *   $WASI_SDK/bin/clang --target=wasm32 -nostdlib -O2 -I$WASMCART/include -Wl,--no-entry -s \
 *     -Wall test/swresize.c -o swresize.wasm
 *   node $WASMCART/bin/wasmcart-pack.js --wasm swresize.wasm --name swresize -o test/swresize.wasc
 */
#include "wasmcart.h"

#define MAX_W 128
#define MAX_H 96
static uint32_t fb[MAX_W * MAX_H];
static wc_info_t info;
static wc_pad_t pads[4];
static wc_time_t time_info;
static wc_host_info_t host_info;
static int W = 64, H = 48;
static int frame;

static void rect(int x, int y, int w, int h, uint32_t argb) {
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) fb[j * W + i] = argb;
}

__attribute__((export_name("wc_get_info")))
wc_info_t* wc_get_info(void) {
    info.version = WC_ABI_VERSION;
    info.width = (uint32_t)W;
    info.height = (uint32_t)H;
    info.fb_ptr = (uint32_t)fb;
    info.gpu_api = 0;
    info.input_ptr = (uint32_t)pads;
    info.time_ptr = (uint32_t)&time_info;
    info.host_info_ptr = (uint32_t)&host_info;
    info.flags = 0;
    return &info;
}

__attribute__((export_name("wc_init")))
void wc_init(void) {}

__attribute__((export_name("wc_render")))
void wc_render(void) {
    if (frame == 10) W = 128, H = 96;
    else if (frame == 20) W = 32, H = 24;
    rect(0, 0, W, H, 0xff0d0d33);
    rect(0, 0, W, H / 8, 0xffff1a1a);
    rect(0, 0, W / 8, H, 0xff1ae61a);
    rect(W - 8, H - 8, 8, 8, 0xffff1aff);
    info.width = frame >= 30 ? 70000u : (uint32_t)W;
    info.height = frame >= 30 ? 70000u : (uint32_t)H;
    frame++;
}
