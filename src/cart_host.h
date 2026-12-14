// cart_host.h — Internal cart host types and functions

#ifndef WC_CART_HOST_INTERNAL_H
#define WC_CART_HOST_INTERNAL_H

#include "../include/wasmcart_host.h"
#include "abi.h"

// ─── Internal host struct ──────────────────────────────────────────────────

// One queued peer event, drained into the cart's wc_peer_on_* exports once per
// frame. Queued rather than delivered inline because a socket callback can fire
// at any point in node's loop, and re-entering the cart mid-frame is not safe.
typedef struct {
    int      type;      // WC_PEER_EV_*
    uint8_t* data;      // message payload (owned), NULL for non-message events
    uint32_t len;
} wc_peer_event_t;

#define WC_PEER_EV_CONNECT    0
#define WC_PEER_EV_MESSAGE    1
#define WC_PEER_EV_DISCONNECT 2
#define WC_PEER_EV_ERROR      3

typedef struct {
    int32_t  id;
    char     name[128];     // display only, NOT a handle, never trusted
    int      state;         // WC_PEER_CONNECTING / OPEN / CLOSING / CLOSED
    uint32_t transport;     // WC_TRANSPORT_* bitmask
    bool     host_supplied; // came from wc_host_add_peer, not wc_peer_open
    void*    js_ws;         // v8::Global<v8::Object>* for a dialled WebSocket
    void*    user;          // embedder pointer for a host-supplied peer
    wc_peer_send_fn send;   // host-supplied peers only

    wc_peer_event_t* events;
    uint32_t events_len;
    uint32_t events_cap;
} wc_peer_t;

// The largest frame a GPU cart may ask for at runtime, per side (SPEC.md,
// "Resolution changes"): the limit wasmcart's JavaScript hosts use.
#define WC_MAX_GPU_FRAME_SIDE 8192

struct wc_host {
    // V8 state (opaque, managed by cart_host.cpp)
    void* v8_state;

    // WASM memory (refreshed after grow)
    uint8_t* memory;
    uint32_t memory_size;

    // Raw WASM bytes (kept for module compilation)
    uint8_t* wasm_bytes;
    size_t   wasm_bytes_len;

    // Function export handles (opaque, point into v8_state)
    void* fn_wc_get_info;
    void* fn_wc_init;
    void* fn_wc_render;

    // Cart info (parsed from wc_get_info return)
    wc_cart_info_t info;
    wc_manifest_t manifest;

    // Cached "_filelist.txt" body; built on first request, freed on close.
    char*    file_list;
    uint32_t file_list_len;

    // GL state
    bool uses_gl;

    // WebGPU (SPEC.md, "WebGPU"): what the cart imports, and what the host
    // selected. A cart importing both GPU APIs runs on WebGPU when this host
    // has it (built with WASMCART_WGPU and an adapter exists), else on GL.
    bool cart_imports_gl;
    bool cart_imports_wgpu;
    bool uses_wgpu;
    // Where the cart's wc_info_t lives, so a size change (SPEC.md,
    // "Resolution changes") is re-read after every wc_render.
    uint32_t info_ptr;
    bool size_warned;   // a size the cart asked for was refused (said once)
    // The host's WebGPU device was lost while the cart ran: wc_render is no
    // longer called (wasmcart docs/webgpu.md, "Errors and device loss").
    bool gpu_lost;
    char gpu_lost_msg[256];

    // WASI threads: imports wasi.thread-spawn + exports wasi_thread_start
    bool threaded;
    wc_gl_get_proc_fn gl_loader;

    // Audio ring buffer state
    uint32_t audio_read_cursor;

    // Error state
    bool trapped;
    char trap_reason[512];  // why, for an embedder to show (wc_host_trap_reason)
    bool init_deferred;  // _initialize/wc_init not yet called
    wc_host_options_t deferred_opts;  // saved for finish_init

    // .wasc archive (kept open for wc_load_asset)
    void* archive;  // mz_zip_archive*
    // Where the archive came from, so a background fetch can open a reader of
    // its own on it (one mz_zip_archive is not safe to use from two threads).
    char*          archive_path;
    const uint8_t* archive_mem;
    size_t         archive_mem_len;

    // Asset prefetch (wasmcart SPEC.md, "Asset prefetch"): the host's own
    // copies of assets the cart asked for ahead of a read, extracted on
    // libuv's threadpool. wc_archive_asset_size and wc_archive_load_asset
    // answer from a READY copy first. NULL until the first request.
    void* prefetch;      // wc_prefetch_t* (asset_loader.c)
    bool  prefetch_off;  // WASMCART_NO_PREFETCH: the imports are not provided
                         // and the flag is not written (an old host, for tests)

    // Rumble backend supplied by the embedder (libretro, SDL, ...).
    // has_rumble == NULL means "no backend": the imports become silent no-ops
    // and wc_pad_has_rumble reports 0.
    wc_rumble_backend_t rumble;

    // Text input (ABI v3). Characters, not scancodes -- the platform has
    // already applied layout, shift, dead keys and IME composition, which is
    // work a cart must never redo. Same split every engine uses: SDL_TEXTINPUT
    // vs SDL_KEYDOWN, glfwSetCharCallback vs glfwSetKeyCallback, WM_CHAR vs
    // WM_KEYDOWN.
    //
    // Off until the cart calls wc_text_input_begin(), so a cart that never asks
    // cannot be surprised by text and an embedder may forward platform text
    // unconditionally. Queued strings are dropped on end(), so what was typed
    // into one field cannot resurface in the next.
    bool  text_active;

    // Runtime code generation: the off switch, and its notice once raised.
    bool  jit_disabled;
    char  jit_notice[512];
    char* text_queue;        // NUL-separated UTF-8 strings
    size_t text_queue_len;
    size_t text_queue_cap;

    // Scroll wheel (ABI v3.1), in 1/120 notch units. Accumulated across
    // however many events arrive during a frame and zeroed after each
    // wc_render, so the cart reads one delta per frame and never clears
    // anything. A device with no wheel leaves these at zero forever.
    int32_t wheel_dx;
    int32_t wheel_dy;

    // Peer connections (ABI v3). Two kinds live in one table on purpose: a
    // connection the CART dialled (wc_peer_open) and a peer the HOST handed it
    // (wc_host_add_peer) are the same object to the cart, which is the whole
    // point of hiding transport behind wc_peer_*.
    //
    // The security asymmetry is deliberate and matches the JS host: dialling
    // out is allowlisted, because the cart names a destination the packager may
    // not have anticipated. A host-supplied peer needs no grant -- the host
    // already chose it.
    wc_peer_t* peers;
    uint32_t   peer_count;
    uint32_t   peer_cap;
    int32_t    peer_next_id;
};

// ─── Asset loading ─────────────────────────────────────────────────────

int  wc_archive_open(wc_host_t* host, const char* path);
int  wc_archive_open_memory(wc_host_t* host, const uint8_t* data, size_t len);
void wc_archive_close(wc_host_t* host);

int32_t wc_archive_load_asset(wc_host_t* host, const char* path, uint8_t* dest, uint32_t max_size);
int32_t wc_archive_asset_size(wc_host_t* host, const char* path);

// ─── Asset prefetch (wasmcart SPEC.md, "Asset prefetch") ───────────────
//
// The two imports' state machine, main thread only. `uv_loop` is the host's
// libuv loop (uv_loop_t*): a fetch is one uv_queue_work job that extracts the
// entry with a reader of its own, into a buffer the host keeps until the cart
// reads the whole asset or cancels. Returns WC_PREFETCH_* (abi.h).
int32_t wc_prefetch_request(wc_host_t* host, void* uv_loop, const char* path, int32_t priority);
void    wc_prefetch_cancel(wc_host_t* host, const char* path);
// Promote the fetches that finished to READY/FAILED. Called once per frame,
// before wc_render, so a state change is never seen during a call into the
// cart (SPEC: "observed between calls into the cart").
void    wc_prefetch_settle(wc_host_t* host);
// Fetches in flight on the threadpool; wc_host_destroy pumps until zero.
uint32_t wc_prefetch_inflight(wc_host_t* host);
// Drop every copy; a job still in flight frees the table when it lands.
// wc_archive_close calls it.
void    wc_prefetch_close(wc_host_t* host);

int wc_parse_manifest(wc_host_t* host, const char* json, size_t len);

// ─── GL imports ────────────────────────────────────────────────────────

void wc_gl_imports_init(wc_host_t* host);

// ─── Cart memory the host writes (wasmcart SPEC.md) ─────────────────────
//
// Every byte the host must place in the cart's memory (glGetString strings,
// glMapBufferRange mappings, wc_on_text and wc_peer_on_message payloads) goes
// in a block the CART allocates with its wc_alloc(size, align)/wc_free(ptr)
// exports (never its malloc: a cart without both is stopped). Call with the
// usual V8 scopes open. wc_cart_alloc returns a pointer checked against the
// cart's memory (re-read after the call), or 0 with the cart marked trapped
// and a JS exception pending whose message names `what`.
uint32_t wc_cart_alloc(wc_host_t* host, uint32_t size, uint32_t align, const char* what);
void     wc_cart_free(wc_host_t* host, uint32_t ptr);

// ─── WASI stubs ────────────────────────────────────────────────────────
// (handled in cart_host.cpp for V8 version)

// ─── Env imports ───────────────────────────────────────────────────────
// (handled in cart_host.cpp for V8 version)

#endif // WC_CART_HOST_INTERNAL_H
