// wasmcart_host.h — Native C CartHost public API
// Embed wasmcart in any application: standalone player, libretro core, etc.

#ifndef WASMCART_HOST_H
#define WASMCART_HOST_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// ─── ABI Constants (matches abi.js) ────────────────────────────────────────

#define WC_ABI_VERSION     4
// v4 moved every field after wc_pad_t.buttons, so a v1-v3 cart cannot be read
// with v4 offsets: it is refused at load rather than reinterpreted.
#define WC_MIN_ABI_VERSION 4

#define WC_MAX_PADS        4
#define WC_TIME_SIZE       20
#define WC_MAX_POINTERS    10
#define WC_KEYS_STATE_SIZE 32

// Button bitmask
#define WC_BUTTON_A      (1 << 0)
#define WC_BUTTON_B      (1 << 1)
#define WC_BUTTON_X      (1 << 2)
#define WC_BUTTON_Y      (1 << 3)
#define WC_BUTTON_L      (1 << 4)
#define WC_BUTTON_R      (1 << 5)
#define WC_BUTTON_START  (1 << 6)
#define WC_BUTTON_SELECT (1 << 7)
#define WC_BUTTON_UP     (1 << 8)
#define WC_BUTTON_DOWN   (1 << 9)
#define WC_BUTTON_LEFT   (1 << 10)
#define WC_BUTTON_RIGHT  (1 << 11)
#define WC_BUTTON_L3     (1 << 12)
#define WC_BUTTON_R3     (1 << 13)
// ABI v4: the rest of SDL2's controller button set, which libretro mirrors.
// Bits 0-13 above keep the meanings they have always had. A pad lacking one
// of these never sets the bit, so a cart may read them unconditionally.
#define WC_BUTTON_GUIDE    (1 << 14)  // centre/home/logo
#define WC_BUTTON_MISC1    (1 << 15)  // share/capture/microphone, varies
#define WC_BUTTON_PADDLE1  (1 << 16)  // upper right paddle (Elite/Pro)
#define WC_BUTTON_PADDLE2  (1 << 17)  // upper left paddle
#define WC_BUTTON_PADDLE3  (1 << 18)  // lower right paddle
#define WC_BUTTON_PADDLE4  (1 << 19)  // lower left paddle
#define WC_BUTTON_TOUCHPAD (1 << 20)  // touchpad click (DualShock)
// Bits 21-31 reserved.

// Full travel on a trigger. Matches SDL2 and libretro, so an embedder reading
// either assigns the value through rather than scaling it.
#define WC_TRIGGER_MAX     32767

// Cart info flags
#define WC_FLAG_AUDIO_F32 (1 << 0)
#define WC_FLAG_NET_PEER  (1 << 1)  // cart wants peer-connection imports
// (1 << 2) is RESERVED AND UNUSED — it was WC_FLAG_NET_DC before the WebSocket
// and data-channel families merged into one peer-connection family. Hosts must
// ignore it; carts must not set it. WC_FLAG_NET_PEER governs all networking.
#define WC_FLAG_POINTER   (1 << 3)
#define WC_FLAG_KEYBOARD  (1 << 4)
#define WC_FLAG_DEBUG     (1 << 5)  // cart exports wc_debug_state() (SPEC "Debug state")
// The cart's wc_host_info_t has hardware_threads (SPEC "wc_host_info_t"): the
// host writes the machine's hardware thread count at offset 20
#define WC_FLAG_HOST_THREADS (1 << 7)
// The cart's wc_host_info_t has preferred_quality (SPEC "wc_host_info_t"):
// the host writes wc_host_options_t.preferred_quality at offset 24
#define WC_FLAG_HOST_QUALITY (1 << 8)

// wc_host_options_t.preferred_quality: the graphics quality preset the host
// would like the cart to start at (a hint; the player's own choice in the
// cart wins, and a deterministic run ignores it)
#define WC_QUALITY_NONE     0  // no preference: the cart picks its own default
#define WC_QUALITY_VERY_LOW 1
#define WC_QUALITY_LOW      2
#define WC_QUALITY_MEDIUM   3
#define WC_QUALITY_HIGH     4
#define WC_QUALITY_ULTRA    5

// ─── Structs ───────────────────────────────────────────────────────────────

// Matches the in-memory layout of wc_pad_t (20 bytes, ABI v4).
//
// EVERY ANALOG AXIS IS int16: sticks -32768..32767, triggers 0..32767. That
// is bit-for-bit what SDL_GameControllerGetAxis and libretro's
// RETRO_DEVICE_ANALOG already report, so an embedder assigns the value
// straight through with no scaling at all.
//
// The static assert below is load-bearing. This struct is memcpy'd into cart
// memory with sizeof(), and the previous version declared itself as "16
// bytes" in a comment while actually compiling to FOURTEEN -- so the copy
// moved 56 bytes where the cart expected 64, and pads 1 through 3 were
// silently misaligned. A comment cannot hold a layout; an assertion can.
typedef struct {
    uint32_t buttons;        // WC_BTN_* bitmask; bits 21-31 reserved
    int16_t  left_x;
    int16_t  left_y;
    int16_t  right_x;
    int16_t  right_y;
    int16_t  left_trigger;   // 0..32767, never negative
    int16_t  right_trigger;  // 0..32767, never negative
    uint8_t  connected;
    uint8_t  _pad[3];
} wc_pad_t;

#ifdef __cplusplus
static_assert(sizeof(wc_pad_t) == 20, "wc_pad_t must be exactly 20 bytes (ABI v4)");
#else
_Static_assert(sizeof(wc_pad_t) == 20, "wc_pad_t must be exactly 20 bytes (ABI v4)");
#endif

// Parsed from wc_get_info() return
typedef struct {
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t fb_ptr;
    uint32_t audio_ptr;
    uint32_t audio_cap;       // capacity in stereo frames
    uint32_t audio_write_ptr; // pointer to cart's write cursor (u32 in cart memory)
    uint32_t input_ptr;
    uint32_t save_ptr;
    uint32_t save_size;
    uint32_t time_ptr;
    uint32_t host_info_ptr;
    uint32_t flags;
    uint32_t audio_sample_rate;
    // v3 extended
    uint32_t pointer_ptr;
    uint32_t keys_ptr;
    uint32_t gpu_api;          // 0=2D, 1=WebGL2/GLES3, 2=WebGPU; any other value is refused at load
    // v3.1
    uint32_t wheel_ptr;        // wc_wheel_t, 0 = cart does not read the wheel
} wc_cart_info_t;

// GPU API values
#define WC_GPU_API_NONE    0
#define WC_GPU_API_WEBGL2  1
#define WC_GPU_API_WEBGPU  2

// Manifest `controls` presentation hint (SPEC.md, Manifest > Fields): which
// parts of the standard pad the game actually reads. Advisory only — every
// button and axis is always delivered regardless. Hosts drawing on-screen
// touch controls use it to show only what the game needs.
#define WC_CTRL_DPAD    (1u << 0)
#define WC_CTRL_A       (1u << 1)
#define WC_CTRL_B       (1u << 2)
#define WC_CTRL_X       (1u << 3)
#define WC_CTRL_Y       (1u << 4)
#define WC_CTRL_L       (1u << 5)
#define WC_CTRL_R       (1u << 6)
#define WC_CTRL_START   (1u << 7)
#define WC_CTRL_SELECT  (1u << 8)
#define WC_CTRL_LSTICK  (1u << 9)
#define WC_CTRL_RSTICK  (1u << 10)
#define WC_CTRL_LTRIG   (1u << 11)
#define WC_CTRL_RTRIG   (1u << 12)
#define WC_CTRL_L3      (1u << 13)
#define WC_CTRL_R3      (1u << 14)

// The retro default set hosts SHOULD assume when the manifest omits the field
// (sticks and triggers only appear when declared).
#define WC_CTRL_DEFAULT_SET (WC_CTRL_DPAD | WC_CTRL_A | WC_CTRL_B | \
                             WC_CTRL_X | WC_CTRL_Y | WC_CTRL_START | \
                             WC_CTRL_SELECT | WC_CTRL_L | WC_CTRL_R)

// Parsed from manifest.json
typedef struct {
    char     name[256];
    char     version[64];
    uint32_t abi;
    char     entry[256];
    /*
     * Asset root inside the archive, e.g. "app/". The JS host reads this;
     * this one used to assume "assets/" unconditionally, so a cart whose
     * manifest said otherwise could not find its own assets: the zip holds
     * "app/roms/game.prg" while the cart asks for "roms/game.prg".
     * Empty means assets sit at the archive root.
     */
    char     assets[256];
    /*
     * The size the cart AUTHOR declared. Passed to the cart as the host's
     * preferred_width/height when the user gave no --res, matching the JS
     * host: a runtime that sizes itself from preferred_width (Defold and Godot
     * both do) otherwise ignores the declaration and falls back to its own
     * default, so a 1280x720 cart opened in a 960x540 window with its picture
     * cropped. 0 means the manifest did not say.
     */
    uint32_t width;
    uint32_t height;
    uint32_t players;
    bool     pointer;
    bool     keyboard;
    uint32_t controls;       // WC_CTRL_* bitmask; valid only if controls_set
    bool     controls_set;   // manifest had a `controls` array
    // networking (v3)
    bool     websocket;
    bool     data_channel;
    char     ws_domains[8][256]; // up to 8 allowed domains
    uint32_t ws_domain_count;
    bool     has_net;            // a "net" object was present at all
} wc_manifest_t;

// Options for loading a cart
typedef struct {
    uint32_t preferred_width;
    uint32_t preferred_height;
    uint32_t host_fps;
    uint32_t audio_sample_rate;
    const uint8_t* save_data;
    uint32_t save_data_size;
    bool     defer_init;        // if true, skip _initialize/wc_init — call wc_host_finish_init() later
    // RNG seeding. A normal load (rng_seed_set == false) rolls fresh entropy
    // for the cart's wc_set_seed export, so every boot shuffles differently.
    // Set rng_seed_set for deterministic replay: the cart is seeded with
    // rng_seed exactly, same as the JS hosts' deterministic:{seed}.
    uint32_t rng_seed;
    bool     rng_seed_set;
    // Runtime code generation (wasmcart SPEC.md, "Runtime code generation").
    // true is the loud off switch (so is WASMCART_JIT=0): the cart's links
    // get -1, and wc_host_jit_notice() returns the notice the embedder MUST
    // show the user, where they are looking, once the cart has asked.
    bool     jit_disabled;
    // Act as a host without WebGPU for this cart (as WASMCART_NO_WGPU=1
    // does): a dual GL + WebGPU cart runs on GL, a WebGPU-only cart is
    // refused. A user's "use GL" setting.
    bool     wgpu_disabled;
    // Keep Dawn's command validation for a WebGPU cart (tests, debugging).
    // Off, a player's run skips it (Dawn's "skip_validation"): it costs CPU on
    // every call. WASMCART_WGPU_VALIDATION=1 / 0 overrides either way.
    bool     wgpu_validate;
    // Run a WebGPU cart on this GPU (PCI vendor and device ids, both nonzero):
    // an embedder that shows the frames with GL pins Dawn to its GL context's
    // GPU (wc_gl_context_gpu). Zero: the power preference picks the adapter.
    uint32_t wgpu_adapter_vendor, wgpu_adapter_device;
    // Make the cart's WebGPU device able to share its frames with GL
    // (wc_host_wgpu_gl_share): Dawn's shared-texture features, requested
    // where the adapter has them.
    bool     wgpu_gl_share;
    // Where the cart's compiled code is kept between runs (V8's serialized
    // module, optimized functions included; one file per cart, by the SHA-256
    // of its wasm): NULL = the platform's cache directory
    // ($XDG_CACHE_HOME/wasmcart/code, ~/Library/Caches/wasmcart/code,
    // %LOCALAPPDATA%\wasmcart\cache\code), "" = none.
    const char* code_cache_dir;
    // The graphics quality preset to ask the cart to start at:
    // WC_QUALITY_NONE (0, the cart picks) to WC_QUALITY_ULTRA (5). Written to
    // wc_host_info_t.preferred_quality only for a cart that sets
    // WC_FLAG_HOST_QUALITY. A value above 5 fails the load.
    uint32_t preferred_quality;
} wc_host_options_t;

// ─── Host API ──────────────────────────────────────────────────────────────

typedef struct wc_host wc_host_t;

// Lifecycle
wc_host_t* wc_host_create(void);
void       wc_host_destroy(wc_host_t* host);

// Loading
int  wc_host_load_file(wc_host_t* host, const char* wasc_path, const wc_host_options_t* opts);
int  wc_host_load_memory(wc_host_t* host, const uint8_t* data, size_t len, const wc_host_options_t* opts);
int  wc_host_finish_init(wc_host_t* host);  // call after GL context ready if defer_init was set

// ─── Rumble (ABI v3) ───────────────────────────────────────────────────────
//
// Rumble runs the OPPOSITE way to the rest of input: the cart drives it, so it
// arrives as three host imports rather than a field in wc_pad_t. The embedder
// supplies a backend (libretro's rumble interface, SDL, ...); with none set the
// imports are silent no-ops and has_rumble reports 0, which is the honest
// answer for a keyboard-only setup.
//
// The host library clamps and caps before calling through, so a backend only
// has to translate: low/high arrive already in 0..1 and duration_ms already
// capped at WC_RUMBLE_MAX_MS.
//
// low  = low-frequency / "strong" motor      high = high-frequency / "weak"
#define WC_RUMBLE_MAX_MS 5000

typedef struct {
    // Return non-zero if THIS pad can rumble. Per-device, not per-platform:
    // an X360 pad reports rumble but no trigger rumble.
    int  (*has_rumble)(void* user, uint32_t pad_id);
    void (*rumble)(void* user, uint32_t pad_id, float low, float high,
                   uint32_t duration_ms);
    void (*stop)(void* user, uint32_t pad_id);
    void* user;
} wc_rumble_backend_t;

// Pass NULL to detach. Safe to call before or after loading a cart.
void wc_host_set_rumble_backend(wc_host_t* host, const wc_rumble_backend_t* backend);

// ─── Text input (ABI v3) ───────────────────────────────────────────────────
//
// Characters, not scancodes. A scancode is a key POSITION: Shift+2 is "@" on a
// US layout and something else on many others, and an accented character may
// take a dead-key sequence or an IME commit with no scancode of its own. The
// platform already resolved all of that, so the host forwards the result rather
// than making every cart reimplement keyboard layouts.
//
// This is the same split every engine draws -- SDL_TEXTINPUT vs SDL_KEYDOWN,
// glfwSetCharCallback vs glfwSetKeyCallback, WM_CHAR vs WM_KEYDOWN. The raw
// keyboard ABI stays for gameplay and for editing keys (backspace, arrows,
// enter), which are presses rather than characters.
//
// Feed it whatever the platform gives you: an SDL_TEXTINPUT event's `text` is
// exactly right. Text is IGNORED unless the cart has called
// wc_text_input_begin(), so it is safe to forward unconditionally.
//
// While text input is active an embedder SHOULD suppress its own key bindings:
// typing "q" into a name field must not quit, and "w" must not also walk the
// player forward. wc_host_text_input_active() reports the state; on platforms
// with an on-screen keyboard it is also the signal to raise and dismiss it.
void wc_host_push_text(wc_host_t* host, const char* utf8, uint32_t len);
int  wc_host_text_input_active(wc_host_t* host);

// Input — call before wc_host_run_frame()
void wc_host_set_pads(wc_host_t* host, const wc_pad_t pads[WC_MAX_PADS]);
void wc_host_set_keyboard(wc_host_t* host, const uint8_t keys[WC_KEYS_STATE_SIZE]);
void wc_host_set_pointer(wc_host_t* host, int index, int16_t x, int16_t y, uint8_t buttons, uint8_t active);

// Scroll wheel (ABI v3.1). Units are 1/120 of a notch, right and UP positive:
// one click of a detented wheel is 120, and a trackpad or free-spin wheel
// reports whatever fraction it actually moved, so smooth scrolling survives
// instead of being rounded to a click.
//
// ACCUMULATE, DO NOT ASSIGN. Call this once per event as they arrive; the host
// sums them, hands the cart the frame's total, and zeroes it afterwards. That
// is what makes a trackpad flick (dozens of events) one delta, and makes a
// cart behave the same at 30fps as at 144. An embedder that never calls this
// leaves the field zero forever, which is how a device with no wheel looks.
// One click of a detented wheel. Public because an embedder converting from a
// platform's "notches" needs it: SDL reports whole notches, so a notch up is
// wc_host_add_wheel(host, 0, WC_WHEEL_DELTA).
#define WC_WHEEL_DELTA 120

void wc_host_add_wheel(wc_host_t* host, int32_t dx, int32_t dy);
void wc_host_set_time(wc_host_t* host, double time_ms, double delta_ms, uint32_t frame);

// ─── Peer connections (ABI v3) ─────────────────────────────────────────────
//
// One networking primitive: a connection to a peer. The cart opens one, sends
// bytes, receives bytes, and is told when it opens or closes. Transport stays
// opaque -- a peer is the same object to the cart whether it arrived over a
// WebSocket, a LAN socket or a serial cable.
//
// Two ways a peer appears, with deliberately different security:
//
//   wc_peer_open()      the CART dials. Requires BOTH the cart's
//                       WC_FLAG_NET_PEER and a manifest net grant covering the
//                       address. Fails closed. Handled entirely inside the
//                       host using node's WebSocket -- an embedder does nothing.
//
//   wc_host_add_peer()  the HOST hands the cart a peer it established itself.
//                       No manifest grant needed: the host already made that
//                       decision, and requiring it to also write a manifest key
//                       permitting its own action would be ceremony.
//
// A host-supplied peer needs a send callback, because only the embedder knows
// how to put bytes on its transport. Feed inbound bytes back with
// wc_host_peer_recv(), and report a drop with wc_host_remove_peer().

#define WC_PEER_CONNECTING 0
#define WC_PEER_OPEN       1
#define WC_PEER_CLOSING    2
#define WC_PEER_CLOSED     3

#define WC_TRANSPORT_UNKNOWN     0x00
#define WC_TRANSPORT_RELIABLE    0x01
#define WC_TRANSPORT_ORDERED     0x02
#define WC_TRANSPORT_LOW_LATENCY 0x04

// Return 0 on success, non-zero to signal the send failed.
typedef int (*wc_peer_send_fn)(void* user, const uint8_t* data, uint32_t len);

// Register a peer the host established. `name` is display-only and is never
// treated as a handle. Returns the peer id, or -1 if the table is full.
int32_t wc_host_add_peer(wc_host_t* host, const char* name,
                         wc_peer_send_fn send, void* user, uint32_t transport);

// Deliver bytes that arrived on a host-supplied peer.
void wc_host_peer_recv(wc_host_t* host, int32_t peer_id,
                       const uint8_t* data, uint32_t len);

// Report that a host-supplied peer went away. The cart sees
// wc_peer_on_disconnect on the next frame.
void wc_host_remove_peer(wc_host_t* host, int32_t peer_id);

// Advance node's event loop without running a frame. wc_host_run_frame() does
// this for you; call it directly only when driving async work outside the
// frame loop (waiting on a connection before the cart starts, say).
void wc_host_pump(wc_host_t* host);

// Run one frame — calls wc_render() on the cart
void wc_host_run_frame(wc_host_t* host);

// Frame profiling (a host's performance log, e.g. wasmcart-libretro's
// wasmcart_perf_log option). Off by default; on, every GL import a cart calls
// is timed, wc_render and wc_host_run_frame are timed, WebGPU calls served
// directly by Dawn are counted, V8's garbage collections are counted, and wc_host_prof_take
// returns the totals since the last take and starts them again.
typedef struct {
    double   gl_ms;            // time inside the cart's GL imports (the GL driver and the import glue)
    uint32_t gl_calls;         // GL imports called
    double   gl_max_ms;        // the slowest single GL import ...
    const char* gl_max_name;   // ... and its name ("glFinish", ...), NULL when none ran
    double   gc_ms;            // V8 garbage collection (prologue to epilogue)
    uint32_t gc_count;
    double   heap_used_mb;     // V8 heap in use at the take
    double   render_ms;        // the cart's wc_render (its code, its imports and the WebGPU glue)
    double   frame_ms;         // all of wc_host_run_frame: wc_render and the host's work around it
    uint64_t wgpu_calls;       // WebGPU imports served by calling Dawn directly
} wc_host_prof_t;
void wc_host_prof_enable(int on);
void wc_host_prof_take(wc_host_prof_t* out);

// ─── Runtime code generation ───────────────────────────────────────────────
// After writing a save state or rewind snapshot back into cart memory: unlink
// every slot the cart linked (they are never carried across a restore), drop
// compiles in flight and change the restore generation (wc_jit_config key 7),
// in one step, before the cart runs again. The cart's engine sees key 7 change
// and forgets its slots.
void wc_host_jit_unlink_all(wc_host_t* host);
// NULL, or the off-switch notice once a cart has called a JIT import while
// runtime code generation is off. Show it (window title, OSD, toast).
const char* wc_host_jit_notice(wc_host_t* host);

// ─── Input actions (wasmcart SPEC.md, "Input actions") ───────────────────────
// The cart declares actions with default pad bindings; the embedder says what
// they are on. Each call bumps wc_input_revision when an answer changes, so
// call on change, not every frame.
#define WC_HOST_DEVICE_UNKNOWN        0
#define WC_HOST_DEVICE_KEYBOARD_MOUSE 1
#define WC_HOST_DEVICE_GAMEPAD        2
#define WC_HOST_DEVICE_TOUCH          3
#define WC_HOST_DEVICE_REMOTE         4
#define WC_HOST_PAD_XBOX        1
#define WC_HOST_PAD_PLAYSTATION 2
#define WC_HOST_PAD_NINTENDO    3
#define WC_HOST_PAD_GENERIC     4
// The device a player used last; pad_family (WC_HOST_PAD_*) labels a gamepad.
void wc_host_input_device(wc_host_t* host, int player, int device, int pad_family);
// The embedder's keyboard map: the key on which a logical input (WC_IN_*,
// 0-20 button bit index, 32-36 sticks/triggers/d-pad) sits, as a label and
// HID scancode (0 = none). Once any key is set, inputs with no key read as
// unbound on the keyboard.
void wc_host_input_key(wc_host_t* host, int input, const char* label, int hid_scancode);
// Remap an action for a player: an input id, -1 unbound, -2 back to the default.
void wc_host_action_bind(wc_host_t* host, int player, int action, int input);
// The cart's declared actions, for remap screens, help overlays and frontend
// input descriptors. Fills up to max entries; returns how many exist.
typedef struct {
    char    name[65];       // UTF-8, as the cart declared it
    char    set[65];        // the action set's name
    int32_t set_id;
    int32_t kind;           // 0 digital, 1 analog
    int32_t default_input;  // the cart's default binding (input id, -1 none)
    int32_t input;          // the binding in effect for this player
    int32_t active;         // 1 if the set is the player's active one
} wc_host_action_t;
int wc_host_actions(wc_host_t* host, int player, wc_host_action_t* out, int max);
// The embedder's own mapping changed in a way the calls above do not cover.
void wc_host_input_changed(wc_host_t* host);

// V8 locking — hold locker persistently for hosts that call from the same thread
void wc_host_enter_v8(void);
void wc_host_exit_v8(void);

// Readback — call after wc_host_run_frame()
const uint8_t*  wc_host_get_framebuffer(wc_host_t* host, uint32_t* width, uint32_t* height);
const void*     wc_host_get_audio(wc_host_t* host, uint32_t* num_frames, bool* is_f32);
// The same frames as interleaved stereo int16 in one pass from the cart's
// ring (a float ring clamped to [-1, 1] and scaled by 32767), for a host
// whose output takes int16 (libretro's audio_batch). Valid until the next call.
const int16_t*  wc_host_get_audio_s16(wc_host_t* host, uint32_t* num_frames);
uint8_t*        wc_host_get_save_data(wc_host_t* host, uint32_t* size);

// GL carts
bool wc_host_uses_gl(wc_host_t* host);

/* WebGPU (SPEC.md, "WebGPU"). True if the cart runs on WebGPU: it imports
 * WebGPU functions and this host was built with WASMCART_WGPU (a `wgpu/`
 * directory beside the executable, or $WASMCART_WGPU_DIR) and found an
 * adapter. Such a cart has no GL context and no framebuffer to read: present
 * it with wc_host_wgpu_present and read it with wc_host_wgpu_read_frame. */
bool wc_host_uses_wgpu(wc_host_t* host);
/* kind: "xlib", "wayland", "win32" or "metal-layer". display is the X11
 * Display pointer, wl_display pointer or HINSTANCE (0 for metal-layer);
 * handle is the X11 Window id, wl_surface pointer, HWND or CAMetalLayer
 * pointer. 0 on success. */
int wc_host_wgpu_attach_window(wc_host_t* host, const char* kind, uint64_t display, uint64_t handle, int vsync);
/* Draw the frame letterboxed into (x, y, w, h) of a win_w x win_h window
 * surface and present it. 0 on success. */
int wc_host_wgpu_present(wc_host_t* host, int x, int y, int w, int h, int win_w, int win_h);
/* The last frame, top-down RGBA, w*h*4 bytes at the cart's size. Waits for
 * the GPU. 0 on success. */
int wc_host_wgpu_read_frame(wc_host_t* host, uint8_t* out, uint32_t w, uint32_t h);
/* "reason: message" once the host's WebGPU device was lost while the cart ran
 * (a driver reset, the GPU removed), else NULL. The cart cannot continue:
 * wc_host_run_frame no longer calls its wc_render. Tell the user rather than
 * presenting black (wasmcart docs/webgpu.md, "Errors and device loss"). */
const char* wc_host_gpu_lost(wc_host_t* host);
/* The size of the surface a WebGPU cart renders into. Prefer it to
 * wc_get_info's width/height for sizing a readback or a letterbox: an engine
 * may lay out its own project size. Returns 0 and fills w/h, or -1 (not a
 * WebGPU cart, or no surface configured yet). */
int wc_host_wgpu_frame_size(wc_host_t* host, uint32_t* w, uint32_t* h);
/* The adapter a WebGPU cart runs on (as logged), or "" for one that does not. */
const char* wc_host_wgpu_adapter(wc_host_t* host);
/* Why this host has no WebGPU for the cart loaded last, which imports it
 * (a dual cart that runs on GL, or a WebGPU-only cart wc_host_load_file
 * refused), or "" when it has WebGPU or the cart does not import it. */
const char* wc_host_wgpu_unavailable_reason(wc_host_t* host);
/* Pipelined readback, for a host that shows a WebGPU cart's frame through
 * another API (the libretro core's GL framebuffer) without waiting on the GPU
 * every frame. After wc_host_run_frame, wc_host_wgpu_frame_queue starts
 * copying the frame just rendered into a mapped buffer (no wait). 
 * wc_host_wgpu_frame_take gives the oldest queued frame, leaving `keep` newer
 * ones queued: keep 1 shows frame N-1 while the GPU works on N. It waits up
 * to wait_ms for that frame's copy. 0 and *out filled (rows bytes_per_row
 * apart, top row first; bgra: B, G, R, A byte order, else R, G, B, A), valid
 * until wc_host_wgpu_frame_release; 1 when there is no frame to take. Up to
 * 3 frames are queued; a host that takes none loses the oldest. */
typedef struct {
    const uint8_t* data;
    uint32_t width, height, bytes_per_row;
    int bgra;
    // ms from wc_host_wgpu_frame_queue until the copy was mapped, as seen by
    // the host's event loop: the GPU finishing the frame and the copy (no
    // earlier than the take that saw it, if the host was not pumping).
    double latency_ms;
} wc_wgpu_frame_t;
/* Sharing a WebGPU cart's frames with GL (an embedder that shows them in its
 * own GL context: the libretro core), instead of reading them back through
 * the CPU. Linux: the frame is copied on the GPU into memory GL and Dawn
 * share (Vulkan opaque fds, GL_EXT_memory_object_fd / GL_EXT_semaphore_fd),
 * the same frame, with no CPU wait. Load the cart with wgpu_gl_share, and with
 * wgpu_adapter_vendor/device set to the GL context's GPU (wc_gl_context_gpu).
 * All of these run with the GL context current.
 *   wc_gl_context_gpu       the GL context's GPU (PCI ids): 0, or -1 with why
 *   wc_host_wgpu_gl_share   set up for the loaded cart: 0, or -1 with why
 *                           (then the frames go through wc_host_wgpu_frame_*)
 *   wc_host_wgpu_gl_frame   after wc_host_run_frame: the frame in a GL texture,
 *                           GL already waiting for the GPU copy. 0; 1 when the
 *                           cart has drawn no frame yet; -1 with why (sharing
 *                           is then off)
 *   wc_host_wgpu_gl_frame_done   after GL has drawn from the texture
 *   wc_host_wgpu_gl_unshare      before the GL context goes away */
typedef struct {
    uint32_t texture;  // GL texture name (GL_TEXTURE_2D, rows top-down)
    uint32_t width, height;
    int      bgra;     // the memory is B, G, R, A
} wc_wgpu_gl_frame_t;
int  wc_gl_context_gpu(wc_host_t* host, uint32_t* vendor, uint32_t* device, char* why, size_t why_len);
int  wc_host_wgpu_gl_share(wc_host_t* host, char* why, size_t why_len);
int  wc_host_wgpu_gl_frame(wc_host_t* host, wc_wgpu_gl_frame_t* out, char* why, size_t why_len);
void wc_host_wgpu_gl_frame_done(wc_host_t* host);
void wc_host_wgpu_gl_unshare(wc_host_t* host);
// The PCI ids of the GPU the cart's WebGPU device is on: 0, or -1.
int  wc_host_wgpu_adapter_ids(wc_host_t* host, uint32_t* vendor, uint32_t* device);

int  wc_host_wgpu_frame_queue(wc_host_t* host);
int  wc_host_wgpu_frame_take(wc_host_t* host, wc_wgpu_frame_t* out, int keep, int wait_ms);
void wc_host_wgpu_frame_release(wc_host_t* host);
// Set a function that resolves GL function names to pointers.
// For standalone: use eglGetProcAddress. For libretro: use retro_hw_get_proc_address.
typedef void* (*wc_gl_get_proc_fn)(const char* name);
void wc_host_set_gl_loader(wc_host_t* host, wc_gl_get_proc_fn loader);

// Error state
bool wc_host_has_trapped(wc_host_t* host);
/* Why the cart stopped (wc_render threw, a cart thread died, a WebGPU error
 * from a callback), once it has trapped; NULL otherwise or when there is no
 * message. For an embedder to show the player. */
const char* wc_host_trap_reason(wc_host_t* host);

// Info
const wc_cart_info_t* wc_host_get_cart_info(wc_host_t* host);
const wc_manifest_t*  wc_host_get_manifest(wc_host_t* host);

// Direct memory access (for save states, etc.)
void*  wc_host_get_memory(wc_host_t* host, uint32_t* size);

// Named debug state (SPEC "Debug state"): the cart-memory offset of the
// cart's wc_debug_field_t array (16-byte entries: name_ptr, value_ptr, type
// u8, len u32 at 12; ended by name_ptr == 0) from its wc_debug_state()
// export; 0 when the cart does not opt in (no WC_FLAG_DEBUG or no export).
// Pull-only: call between frames, then re-read wc_host_get_memory (the call
// may grow memory).
uint32_t wc_host_debug_state(wc_host_t* host);

#ifdef __cplusplus
}
#endif

#endif // WASMCART_HOST_H
