/*
 * dbgcart -- fixture for the player's --debug-file (test/debug_file_test.sh).
 *
 * A GL cart with the debug mailbox cartwheel carts carry, in its smallest
 * form: dbg.cmd (bytes, a NUL-terminated request) and dbg.cmd_seq (u32, the
 * host bumps it per request); the cart answers at the start of its next frame
 * in dbg.reply / dbg.reply_len and bumps dbg.reply_seq.
 *
 *   request "add N"   sum += N, reply "sum <sum>"
 *   anything else     reply "unknown <request>"
 *
 * colour (bytes, 3) is the clear colour (r, g, b); it starts as 20, 30, 40.
 * Other fields: sum (i32), frames (u32), handled (u32, requests answered).
 *
 * Rebuild (emcc + a wasmcart checkout for wasmcart.h / wc_cart.h):
 *   emcc test/dbgcart.c -O2 -I../wasmcart/include -s STANDALONE_WASM=1 --no-entry \
 *     -s EXPORTED_FUNCTIONS='["_wc_init","_wc_render","_wc_get_info","_wc_debug_state"]' \
 *     -s ERROR_ON_UNDEFINED_SYMBOLS=0 -o dbgcart.wasm
 *   npx wasmcart-pack --wasm dbgcart.wasm --name dbgcart -o test/dbgcart.wasc
 */
#include "wasmcart.h"
#include "wc_cart.h"

_Static_assert(WC_ABI_VERSION == 4, "dbgcart expects wasmcart ABI v4");

#define WIDTH  64
#define HEIGHT 64

__attribute__((import_module("gl"), import_name("glClearColor")))
extern void glClearColor(float r, float g, float b, float a);
__attribute__((import_module("gl"), import_name("glClear")))
extern void glClear(uint32_t mask);
__attribute__((import_module("gl"), import_name("glViewport")))
extern void glViewport(int x, int y, int w, int h);
#define GL_COLOR_BUFFER_BIT 0x4000

static wc_pad_t pads[4];
static wc_time_t time_info;
static wc_info_t info;
static wc_host_info_t host_info;

static uint8_t cmd[64], reply[96], colour[3] = { 20, 30, 40 };
static uint32_t cmd_seq, cmd_seen, reply_seq, reply_len, frames, handled;
static int32_t sum;

WC_DEBUG_FIELDS(
    WC_DBG_ARR("dbg.cmd", cmd, WC_DBG_BYTES, sizeof cmd),
    WC_DBG("dbg.cmd_seq", cmd_seq, WC_DBG_U32),
    WC_DBG_ARR("dbg.reply", reply, WC_DBG_BYTES, sizeof reply),
    WC_DBG("dbg.reply_seq", reply_seq, WC_DBG_U32),
    WC_DBG("dbg.reply_len", reply_len, WC_DBG_U32),
    WC_DBG_ARR("colour", colour, WC_DBG_BYTES, sizeof colour),
    WC_DBG("sum", sum, WC_DBG_I32),
    WC_DBG("frames", frames, WC_DBG_U32),
    WC_DBG("handled", handled, WC_DBG_U32)
)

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
void wc_init(void) { }

static void put(const char* s) { while (*s && reply_len < sizeof reply - 1) reply[reply_len++] = (uint8_t)*s++; }
static void put_int(int32_t v) {
    char b[12]; int n = 0;
    uint32_t u = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
    do { b[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (v < 0 && reply_len < sizeof reply - 1) reply[reply_len++] = '-';
    while (n && reply_len < sizeof reply - 1) reply[reply_len++] = (uint8_t)b[--n];
}

static void answer(void) {
    reply_len = 0;
    cmd[sizeof cmd - 1] = 0;
    if (cmd[0] == 'a' && cmd[1] == 'd' && cmd[2] == 'd' && cmd[3] == ' ') {
        int32_t v = 0; int neg = cmd[4] == '-';
        for (const uint8_t* p = cmd + 4 + neg; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0');
        sum += neg ? -v : v;
        put("sum "); put_int(sum);
    } else {
        put("unknown "); put((const char*)cmd);
    }
    reply[reply_len] = 0;
    reply_seq++;
    handled++;
}

__attribute__((export_name("wc_render")))
void wc_render(void) {
    frames++;
    if (cmd_seq != cmd_seen) { cmd_seen = cmd_seq; answer(); }
    glViewport(0, 0, WIDTH, HEIGHT);
    glClearColor(colour[0] / 255.0f, colour[1] / 255.0f, colour[2] / 255.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}
