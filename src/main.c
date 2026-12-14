// main.c — Standalone wasmcart player (SDL2 frontend for 2D framebuffer carts)
//
// Usage: wasmcart-run game.wasc
//
// This is one frontend on top of libwasmcart. The libretro core is another.
// GL carts are not yet supported in this frontend (needs EGL context setup).

#include "../include/wasmcart_host.h"
#include "egl_context.h"
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_syswm.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <signal.h>
#include <math.h>
#ifndef _WIN32
#include <sys/resource.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>  // _NSGetExecutablePath
#elif defined(_WIN32)
#include <windows.h>
#endif

#define MAX_CONTROLLERS 4

static SDL_GameController* controllers[MAX_CONTROLLERS] = {0};

// Letterboxing is NOT done here. GL carts are scaled by wc_gl_blit_to_screen
// (gl_imports.cpp), which computes a centred destination rect from the cart's
// real blit size; 2D carts are scaled by SDL via SDL_RenderSetLogicalSize.

// The GL loader the host resolves GL entry points through. It makes the EGL
// context on first use, so a cart that runs on WebGPU (whose GL imports are
// traps) never creates a GL context: on a two-GPU machine that context would
// sit on the default GPU whatever WASMCART_WGPU_POWER picked for WebGPU.
static bool egl_tried = false;
static void ensure_egl(void) {
    if (egl_tried) return;
    egl_tried = true;
    egl_create_context(16, 16);
}

static void* lazy_gl_proc(const char* name) {
    ensure_egl();
    return egl_is_initialized() ? egl_get_proc_address(name) : NULL;
}

// The cart a game ships beside its player: <name>.wasc next to <name>
// (<name>.exe on Windows), or in the bundle's Resources/ for a macOS .app
// (<name>.app/Contents/MacOS/<name>). Run with no cart, the player plays it,
// so a renamed player and its cart are a game to double-click. False when
// there is none.
static bool cart_beside_exe(char* out, size_t cap) {
    char exe[4096] = {0};
#if defined(__linux__)
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) return false;
    exe[n] = 0;
#elif defined(__APPLE__)
    uint32_t sz = sizeof(exe);
    if (_NSGetExecutablePath(exe, &sz) != 0) return false;
#elif defined(_WIN32)
    if (!GetModuleFileNameA(NULL, exe, sizeof(exe))) return false;
#else
    return false;
#endif
    char* slash = strrchr(exe, '/');
#ifdef _WIN32
    char* bslash = strrchr(exe, '\\');
    if (!slash || (bslash && bslash > slash)) slash = bslash;
#endif
    if (!slash) return false;
    char stem[1024];
    snprintf(stem, sizeof(stem), "%s", slash + 1);
#ifdef _WIN32
    size_t sl = strlen(stem);
    if (sl > 4 && _stricmp(stem + sl - 4, ".exe") == 0) stem[sl - 4] = 0;
#endif
    *slash = 0;  // exe is now its directory
    const char* where[] = { "", "/../Resources" };
    for (int i = 0; i < 2; i++) {
        snprintf(out, cap, "%s%s/%s.wasc", exe, where[i], stem);
        FILE* f = fopen(out, "rb");
        if (f) { fclose(f); return true; }
    }
    return false;
}

#ifdef _WIN32
// Release builds are GUI-subsystem programs (no console window opens beside
// the game). Their log still reaches a console: output the parent redirected
// (a file, a pipe) stays as it is; otherwise stdout and stderr go to the
// console the player was started from, or with --console to a new one.
static void windows_console(int argc, char* argv[]) {
    bool want = false;
    for (int i = 1; i < argc; i++) if (strcmp(argv[i], "--console") == 0) want = true;
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE), err = GetStdHandle(STD_ERROR_HANDLE);
    bool out_ok = out && out != INVALID_HANDLE_VALUE && GetFileType(out) != FILE_TYPE_UNKNOWN;
    bool err_ok = err && err != INVALID_HANDLE_VALUE && GetFileType(err) != FILE_TYPE_UNKNOWN;
    if (out_ok && err_ok) return;
    if (!AttachConsole(ATTACH_PARENT_PROCESS) && !(want && AllocConsole())) return;
    if (!out_ok) freopen("CONOUT$", "w", stdout);
    if (!err_ok) freopen("CONOUT$", "w", stderr);
}
#endif

static void print_usage(const char* argv0) {
    fprintf(stderr, "Usage: %s <cart.wasc|cart.wasm> [options]\n", argv0);
    fprintf(stderr, "       %s [options]   (plays <name>.wasc beside the player, <name> its own file name)\n", argv0);
    fprintf(stderr, "Options:\n");
    fprintf(stderr, "  --res WxH       Window resolution (e.g. 1920x1080)\n");
    fprintf(stderr, "  --width <N>     Window width (default: 2x cart width)\n");
    fprintf(stderr, "  --height <N>    Window height (default: 2x cart height)\n");
    fprintf(stderr, "  --scale <N>     Integer scale factor (default: 2)\n");
    fprintf(stderr, "  --fullscreen    Start in fullscreen mode\n");
    fprintf(stderr, "  --fps           Show FPS counter\n");
    fprintf(stderr, "  --uncapped      Disable vsync and frame cap\n");
    fprintf(stderr, "  --quality N     Ask the cart to start at graphics quality N: 1 Very Low, 2 Low,\n");
    fprintf(stderr, "                  3 Medium, 4 High, 5 Ultra (default 0: the cart's own choice)\n");
    fprintf(stderr, "  --console       Windows: open a console for the log when not started from one\n");
    fprintf(stderr, "  --max-memory GB Stop the player (exit 3) once its resident memory passes GB\n");
    fprintf(stderr, "                  (default 10; 0 = no limit)\n");
    fprintf(stderr, "  --fixed-step MS Host clock advances exactly MS per frame (deterministic tests;\n");
    fprintf(stderr, "                  the run starts with no save and writes none)\n");
    fprintf(stderr, "  --shot N FILE   Save frame N as a PPM, at the size the cart drew it (tests)\n");
    fprintf(stderr, "  --debug-dump N FILE  After frame N, write the cart's debug state as JSON (tests; repeatable)\n");
    fprintf(stderr, "  --debug-file FILE    Follow FILE (from its start) while the cart runs: each line in it is a request,\n");
    fprintf(stderr, "                       taken in order: 'cmd TEXT' (as --debug-cmd, now; the next line waits for\n");
    fprintf(stderr, "                       its reply), 'field NAME FILE' (FILE's bytes into the bytes debug field NAME),\n");
    fprintf(stderr, "                       'shot FILE' (the frame just drawn, as --shot), 'dump FILE' (as --debug-dump)\n");
    fprintf(stderr, "  --debug-cmd N TEXT   Before frame N, post TEXT to a cartwheel-style dbg.cmd mailbox;\n");
    fprintf(stderr, "                       replies (dbg.reply) print to stderr (repeatable)\n");
}

// ─── Memory ceiling (--max-memory) ─────────────────────────────────────────
// A watchdog thread checks the process's peak resident size and ends the run
// once it passes the limit: a runaway player must not take the machine down
// (a headless uncapped run reached 50 GB on 2026-10-07 and the OOM killer
// took the user's terminal with it). Exit status 3 says it was the ceiling.
// On by default, like Node's heap limit: a wasm32 cart's memory tops out at
// 4 GB, so 10 GB leaves the host and the GPU driver ample room; a cart that
// really needs more raises it, and --max-memory 0 turns it off.

#define DEFAULT_MAX_MEMORY_GB 10.0
static uint64_t max_memory_bytes = (uint64_t)(DEFAULT_MAX_MEMORY_GB * 1073741824.0);

static int memory_watchdog(void* unused) {
    (void)unused;
#ifndef _WIN32
    for (;;) {
        struct rusage ru;
        if (getrusage(RUSAGE_SELF, &ru) == 0) {
#ifdef __APPLE__
            uint64_t peak = (uint64_t)ru.ru_maxrss;          /* bytes */
#else
            uint64_t peak = (uint64_t)ru.ru_maxrss * 1024;   /* KiB */
#endif
            if (peak > max_memory_bytes) {
                fprintf(stderr, "wasmcart: resident memory %llu MB passed --max-memory %.1f GB: stopping\n",
                    (unsigned long long)(peak >> 20), max_memory_bytes / 1073741824.0);
                fflush(stderr);
                _exit(3);
            }
        }
        SDL_Delay(100);
    }
#endif
    return 0;
}

// ─── Controller management ─────────────────────────────────────────────────

// SDL reports a controller present at start twice: in the device list read
// after init, and as an SDL_CONTROLLERDEVICEADDED event its init queued.
// Opening both put one controller in two pad slots (the cart saw pad 0 again
// as pad 1, and a further controller found the slots full), so a device
// already open is skipped. The slot is the controller's SDL player index when
// it has a free one (the XInput slot, the index SDL handed out at connect), so
// pads that come back in another order keep their players; otherwise the
// first free slot.
static void open_controller(int device_index) {
    if (!SDL_IsGameController(device_index)) return;
    SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device_index);
    for (int i = 0; i < MAX_CONTROLLERS; i++)
        if (controllers[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(controllers[i])) == id) return;
    int want = SDL_JoystickGetDevicePlayerIndex(device_index);
    for (int k = -1; k < MAX_CONTROLLERS; k++) {
        int i = k < 0 ? want : k;
        if (i < 0 || i >= MAX_CONTROLLERS || controllers[i]) continue;
        controllers[i] = SDL_GameControllerOpen(device_index);
        if (controllers[i]) {
            fprintf(stderr, "wasmcart: controller %d connected: %s\n",
                i, SDL_GameControllerName(controllers[i]));
        }
        return;
    }
}

static void close_controller(SDL_JoystickID id) {
    for (int i = 0; i < MAX_CONTROLLERS; i++) {
        if (controllers[i] &&
            SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(controllers[i])) == id) {
            fprintf(stderr, "wasmcart: controller %d disconnected\n", i);
            SDL_GameControllerClose(controllers[i]);
            controllers[i] = NULL;
            return;
        }
    }
}

// ─── Input-action origins (wasmcart SPEC.md, "Input actions") ───────────────
// Tell the host what a cart's actions are on: the keyboard map below (the
// first key poll_keyboard_as_pad lists for each input) and, per player, the
// device used last plus the controller family from SDL.

static int pad_family(SDL_GameController* gc) {
    switch (SDL_GameControllerGetType(gc)) {
    case SDL_CONTROLLER_TYPE_XBOX360:
    case SDL_CONTROLLER_TYPE_XBOXONE: return WC_HOST_PAD_XBOX;
    case SDL_CONTROLLER_TYPE_PS3:
    case SDL_CONTROLLER_TYPE_PS4:
    case SDL_CONTROLLER_TYPE_PS5: return WC_HOST_PAD_PLAYSTATION;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
#if SDL_VERSION_ATLEAST(2, 24, 0)
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
#endif
        return WC_HOST_PAD_NINTENDO;
    default: return WC_HOST_PAD_GENERIC;
    }
}

static void register_key_origins(wc_host_t* host) {
    static const struct { int input; const char* label; int hid; } keys[] = {
        { 0, "Z", 0x1d }, { 1, "X", 0x1b }, { 2, "C", 0x06 }, { 3, "V", 0x19 },
        { 4, "Q", 0x14 }, { 5, "E", 0x08 }, { 6, "Enter", 0x28 }, { 7, "Backspace", 0x2a },
        { 8, "Up", 0x52 }, { 9, "Down", 0x51 }, { 10, "Left", 0x50 }, { 11, "Right", 0x4f },
        { 36, "Arrow keys", 0 },
    };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        wc_host_input_key(host, keys[i].input, keys[i].label, keys[i].hid);
}

static int pad_in_use(const wc_pad_t* p) {
    const int dz = 16000;
    return p->buttons || p->left_x > dz || p->left_x < -dz || p->left_y > dz || p->left_y < -dz ||
           p->right_x > dz || p->right_x < -dz || p->right_y > dz || p->right_y < -dz ||
           p->left_trigger > dz || p->right_trigger > dz;
}

// Calls into the host only when a player's device or pad family changes.
static void update_input_devices(wc_host_t* host, const wc_pad_t pads[WC_MAX_PADS], int kb_used) {
    static int last_dev[WC_MAX_PADS] = { -1, -1, -1, -1 }, last_fam[WC_MAX_PADS];
    for (int i = 0; i < WC_MAX_PADS; i++) {
        SDL_GameController* gc = i < MAX_CONTROLLERS ? controllers[i] : NULL;
        int dev = gc ? WC_HOST_DEVICE_GAMEPAD : WC_HOST_DEVICE_UNKNOWN;
        if (i == 0) {
            dev = last_dev[0] > 0 ? last_dev[0] : (gc ? WC_HOST_DEVICE_GAMEPAD : WC_HOST_DEVICE_KEYBOARD_MOUSE);
            if (kb_used) dev = WC_HOST_DEVICE_KEYBOARD_MOUSE;
            else if (gc && pad_in_use(&pads[0])) dev = WC_HOST_DEVICE_GAMEPAD;
            else if (!gc && dev == WC_HOST_DEVICE_GAMEPAD) dev = WC_HOST_DEVICE_KEYBOARD_MOUSE;
        }
        int fam = gc ? pad_family(gc) : 0;
        if (dev != last_dev[i] || fam != last_fam[i]) {
            wc_host_input_device(host, i, dev, fam);
            last_dev[i] = dev;
            last_fam[i] = fam;
        }
    }
}

// ─── Poll gamepads ─────────────────────────────────────────────────────────

static void poll_pads(wc_pad_t pads[WC_MAX_PADS]) {
    memset(pads, 0, sizeof(wc_pad_t) * WC_MAX_PADS);
    for (int i = 0; i < MAX_CONTROLLERS; i++) {
        SDL_GameController* gc = controllers[i];
        if (!gc) continue;
        pads[i].connected = 1;

        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_A))       pads[i].buttons |= WC_BUTTON_A;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_B))       pads[i].buttons |= WC_BUTTON_B;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_X))       pads[i].buttons |= WC_BUTTON_X;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y))       pads[i].buttons |= WC_BUTTON_Y;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER))  pads[i].buttons |= WC_BUTTON_L;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) pads[i].buttons |= WC_BUTTON_R;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_START))   pads[i].buttons |= WC_BUTTON_START;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK))    pads[i].buttons |= WC_BUTTON_SELECT;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_UP))    pads[i].buttons |= WC_BUTTON_UP;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_DOWN))  pads[i].buttons |= WC_BUTTON_DOWN;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_LEFT))  pads[i].buttons |= WC_BUTTON_LEFT;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) pads[i].buttons |= WC_BUTTON_RIGHT;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSTICK))  pads[i].buttons |= WC_BUTTON_L3;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSTICK)) pads[i].buttons |= WC_BUTTON_R3;
        /* ABI v4 buttons. SDL_GameControllerHasButton is checked because the
         * paddles and touchpad only exist on some pads, and asking for an
         * absent button is not meaningful. */
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_GUIDE))    pads[i].buttons |= WC_BUTTON_GUIDE;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_MISC1))    pads[i].buttons |= WC_BUTTON_MISC1;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_PADDLE1))  pads[i].buttons |= WC_BUTTON_PADDLE1;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_PADDLE2))  pads[i].buttons |= WC_BUTTON_PADDLE2;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_PADDLE3))  pads[i].buttons |= WC_BUTTON_PADDLE3;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_PADDLE4))  pads[i].buttons |= WC_BUTTON_PADDLE4;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_TOUCHPAD)) pads[i].buttons |= WC_BUTTON_TOUCHPAD;

        /* Straight assignment, no scaling: SDL and the pad struct now use the
         * same representation for every analog axis. The triggers used to need
         * `>> 7` to fit a byte, which is the shift that was wrong by one in
         * the libretro core. */
        pads[i].left_x  = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX);
        pads[i].left_y  = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY);
        pads[i].right_x = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTX);
        pads[i].right_y = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTY);
        pads[i].left_trigger  = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
        pads[i].right_trigger = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
    }
}

// ─── Keyboard → pad fallback (player 0) ────────────────────────────────────
//
// The keyboard acts as a virtual gamepad so a cart is playable with no
// controller attached. This runs IN ADDITION to any real pad rather than
// instead of it: making it conditional on hotplug state would mean unplugging
// a controller silently changed what keys do.
//
// The caller suppresses this while text input is active. See the call site.

static void poll_keyboard_as_pad(wc_pad_t* pad) {
    const uint8_t* kb = SDL_GetKeyboardState(NULL);

    if (kb[SDL_SCANCODE_UP]    || kb[SDL_SCANCODE_W]) pad->buttons |= WC_BUTTON_UP;
    if (kb[SDL_SCANCODE_DOWN]  || kb[SDL_SCANCODE_S]) pad->buttons |= WC_BUTTON_DOWN;
    if (kb[SDL_SCANCODE_LEFT]  || kb[SDL_SCANCODE_A]) pad->buttons |= WC_BUTTON_LEFT;
    if (kb[SDL_SCANCODE_RIGHT] || kb[SDL_SCANCODE_D]) pad->buttons |= WC_BUTTON_RIGHT;
    if (kb[SDL_SCANCODE_Z] || kb[SDL_SCANCODE_SPACE]) pad->buttons |= WC_BUTTON_A;
    if (kb[SDL_SCANCODE_X] || kb[SDL_SCANCODE_LSHIFT]) pad->buttons |= WC_BUTTON_B;
    if (kb[SDL_SCANCODE_C])     pad->buttons |= WC_BUTTON_X;
    if (kb[SDL_SCANCODE_V])     pad->buttons |= WC_BUTTON_Y;
    if (kb[SDL_SCANCODE_Q])     pad->buttons |= WC_BUTTON_L;
    if (kb[SDL_SCANCODE_E])     pad->buttons |= WC_BUTTON_R;
    if (kb[SDL_SCANCODE_RETURN]) pad->buttons |= WC_BUTTON_START;
    if (kb[SDL_SCANCODE_BACKSPACE] || kb[SDL_SCANCODE_RSHIFT]) pad->buttons |= WC_BUTTON_SELECT;

    if (pad->buttons) pad->connected = 1;
}

// ─── Main ──────────────────────────────────────────────────────────────────

// Set from a signal handler, so it must be sig_atomic_t and volatile: the
// main loop polls it instead of the process dying where it stands. Without
// this, Ctrl+C (and any SIGTERM, including the one `timeout` sends) kills the
// player before the save is written, which loses exactly the progress the
// player was asked to keep.
static volatile sig_atomic_t g_should_quit = 0;
static void on_quit_signal(int sig) { (void)sig; g_should_quit = 1; }

// ─── Debug state (tests) ─────────────────────────────────────────────────
//
// --debug-dump reads the cart's named debug fields (SPEC "Debug state") and
// writes them as one JSON object: {"name": value | [values] | "hex"}, the
// form cartwheel's run-cart.mjs writes for its other hosts. --debug-cmd posts
// a request into a mailbox carried by three fields: dbg.cmd (bytes, the
// NUL-terminated request), dbg.cmd_seq (u32, bumped per request) and the
// reply fields dbg.reply / dbg.reply_seq / dbg.reply_len, which is how
// cartwheel carts (and romdev's wasm({op:'command'})) speak. Host side only:
// both read and write existing debug fields, no new ABI.
typedef struct { uint32_t name, ptr, type, len; } dbg_field;

static int dbg_fields(wc_host_t* host, dbg_field* out, int cap, uint8_t** mem_out, uint32_t* size_out) {
    uint32_t base = wc_host_debug_state(host);
    uint32_t size = 0;
    uint8_t* mem = (uint8_t*)wc_host_get_memory(host, &size);
    *mem_out = mem;
    *size_out = size;
    if (!base || !mem) return 0;
    int n = 0;
    for (uint32_t p = base; n < cap && p + 16 <= size; p += 16) {
        uint32_t name; memcpy(&name, mem + p, 4);
        if (!name) break;
        dbg_field f = { name, 0, mem[p + 8], 0 };
        memcpy(&f.ptr, mem + p + 4, 4);
        memcpy(&f.len, mem + p + 12, 4);
        out[n++] = f;
    }
    return n;
}

static const char* dbg_name(const uint8_t* mem, uint32_t size, uint32_t p) {
    return p < size && memchr(mem + p, 0, size - p) ? (const char*)(mem + p) : "";
}

static const dbg_field* dbg_find(const dbg_field* f, int n, const uint8_t* mem, uint32_t size, const char* name) {
    for (int i = 0; i < n; i++) if (!strcmp(dbg_name(mem, size, f[i].name), name)) return &f[i];
    return NULL;
}

static void dbg_dump(wc_host_t* host, const char* path) {
    static dbg_field f[1024];
    uint8_t* mem; uint32_t size;
    int n = dbg_fields(host, f, 1024, &mem, &size);
    FILE* out = fopen(path, "wb");
    if (!out) { fprintf(stderr, "wasmcart: cannot write %s\n", path); return; }
    static const int sizes[] = { 1, 1, 2, 2, 4, 4, 4, 8 };
    fputc('{', out);
    for (int i = 0; i < n; i++) {
        fprintf(out, "%s\"", i ? ", " : "");
        for (const char* c = dbg_name(mem, size, f[i].name); *c; c++) {
            if (*c == '"' || *c == '\\') fputc('\\', out);
            fputc(*c, out);
        }
        fputs("\": ", out);
        if (f[i].type == 8) { /* bytes: hex */
            fputc('"', out);
            for (uint32_t k = 0; k < f[i].len && f[i].ptr + k < size; k++) fprintf(out, "%02x", mem[f[i].ptr + k]);
            fputc('"', out);
            continue;
        }
        if (f[i].type > 7) { fputs("null", out); continue; }
        if (f[i].len != 1) fputc('[', out);
        for (uint32_t k = 0; k < f[i].len; k++) {
            uint32_t at = f[i].ptr + k * sizes[f[i].type];
            if (at + sizes[f[i].type] > size) break;
            const uint8_t* q = mem + at;
            if (k) fputs(", ", out);
            switch (f[i].type) {
                case 0: fprintf(out, "%u", q[0]); break;
                case 1: fprintf(out, "%d", (int8_t)q[0]); break;
                case 2: { uint16_t v; memcpy(&v, q, 2); fprintf(out, "%u", v); } break;
                case 3: { int16_t v; memcpy(&v, q, 2); fprintf(out, "%d", v); } break;
                case 4: { uint32_t v; memcpy(&v, q, 4); fprintf(out, "%u", v); } break;
                case 5: { int32_t v; memcpy(&v, q, 4); fprintf(out, "%d", v); } break;
                case 6: { float v; memcpy(&v, q, 4); fprintf(out, "%.9g", (double)v); } break;
                case 7: { double v; memcpy(&v, q, 8); fprintf(out, "%.17g", v); } break;
            }
        }
        if (f[i].len != 1) fputc(']', out);
    }
    fputs("}\n", out);
    fclose(out);
    fprintf(stderr, "wasmcart: debug state (%d fields) -> %s\n", n, path);
}

/* post a request; false when the cart has no mailbox */
static bool dbg_post(wc_host_t* host, const char* text) {
    static dbg_field f[1024];
    uint8_t* mem; uint32_t size;
    int n = dbg_fields(host, f, 1024, &mem, &size);
    const dbg_field* cmd = dbg_find(f, n, mem, size, "dbg.cmd");
    const dbg_field* seq = dbg_find(f, n, mem, size, "dbg.cmd_seq");
    size_t len = strlen(text);
    if (!cmd || !seq || cmd->type != 8 || len + 1 > cmd->len || cmd->ptr + cmd->len > size || seq->ptr + 4 > size) {
        fprintf(stderr, "wasmcart: --debug-cmd: the cart has no dbg.cmd mailbox big enough (not a cartwheel debug cart?)\n");
        return false;
    }
    memcpy(mem + cmd->ptr, text, len + 1);
    uint32_t v; memcpy(&v, mem + seq->ptr, 4); v++; memcpy(mem + seq->ptr, &v, 4);
    return true;
}

/* print a reply that arrived since the last call; true when one did */
static bool dbg_poll_reply(wc_host_t* host, uint32_t* last_seq) {
    static dbg_field f[1024];
    uint8_t* mem; uint32_t size;
    int n = dbg_fields(host, f, 1024, &mem, &size);
    const dbg_field* seq = dbg_find(f, n, mem, size, "dbg.reply_seq");
    const dbg_field* rep = dbg_find(f, n, mem, size, "dbg.reply");
    const dbg_field* len = dbg_find(f, n, mem, size, "dbg.reply_len");
    if (!seq || !rep || !len || seq->ptr + 4 > size || len->ptr + 4 > size) return false;
    uint32_t s, l; memcpy(&s, mem + seq->ptr, 4); memcpy(&l, mem + len->ptr, 4);
    if (s == *last_seq) return false;
    *last_seq = s;
    if (l > rep->len) l = rep->len;
    if (rep->ptr + l > size) return false;
    fprintf(stderr, "wasmcart: debug reply %u: %.*s\n", s, (int)l, (const char*)(mem + rep->ptr));
    return true;
}

/* the cart's reply count now (0 without a mailbox) */
static uint32_t dbg_reply_seq_now(wc_host_t* host) {
    static dbg_field f[1024];
    uint8_t* mem; uint32_t size;
    int n = dbg_fields(host, f, 1024, &mem, &size);
    const dbg_field* seq = dbg_find(f, n, mem, size, "dbg.reply_seq");
    uint32_t s = 0;
    if (seq && seq->ptr + 4 <= size) memcpy(&s, mem + seq->ptr, 4);
    return s;
}

/* a file's bytes into a bytes debug field (the rest of the field is left as it was, but for one NUL after) */
static bool dbg_write_field(wc_host_t* host, const char* name, const char* path) {
    static dbg_field f[1024];
    uint8_t* mem; uint32_t size;
    int n = dbg_fields(host, f, 1024, &mem, &size);
    const dbg_field* fld = dbg_find(f, n, mem, size, name);
    FILE* in = fld && fld->type == 8 && fld->ptr + fld->len <= size ? fopen(path, "rb") : NULL;
    if (!in) { fprintf(stderr, "wasmcart: --debug-file: no bytes field %s, or cannot read %s\n", name, path); return false; }
    size_t got = fread(mem + fld->ptr, 1, fld->len, in);
    bool whole = fgetc(in) == EOF;
    fclose(in);
    if (got < fld->len) mem[fld->ptr + got] = 0;
    if (!whole) fprintf(stderr, "wasmcart: --debug-file: %s is larger than the field %s (%u bytes): cut\n", path, name, fld->len);
    else fprintf(stderr, "wasmcart: debug field %s <- %zu bytes\n", name, got);
    return whole;
}

// --debug-file: requests appended to a file while the cart runs (a dev loop:
// a tool appends lines, the player follows). Lines are taken in order. A
// 'cmd' holds the lines after it until the cart has answered, so
// "field ..., cmd ..., shot ..." writes the field, runs the request and saves
// the first frame drawn after it. A line is taken once its newline is
// there, so a tool may write one in pieces. Host side only, as --debug-cmd
// is. test/debug_file_test.sh.
static FILE* dbg_file;
static bool dbg_file_waiting;       /* a cmd was posted, its reply has not come */
static uint32_t dbg_file_reply_seq;
static char dbg_file_shot[1024];    /* a 'shot' asked for the frame just drawn */

static void dbg_file_pump(wc_host_t* host, bool after_frame) {
    if (!dbg_file) return;
    if (dbg_file_waiting) {
        if (!after_frame || !dbg_poll_reply(host, &dbg_file_reply_seq)) return;
        dbg_file_waiting = false;
    }
    static char line[8192];
    for (;;) {
        long at = ftell(dbg_file);
        clearerr(dbg_file);
        if (!fgets(line, sizeof line, dbg_file)) return;
        size_t len = strlen(line);
        if (!len || line[len - 1] != '\n') { fseek(dbg_file, at, SEEK_SET); return; } /* a line still being written */
        line[--len] = 0;
        if (len && line[len - 1] == '\r') line[--len] = 0;
        if (!strncmp(line, "cmd ", 4)) {
            dbg_file_reply_seq = dbg_reply_seq_now(host); /* the reply waited for is the one after this */
            if (!dbg_post(host, line + 4)) continue;
            dbg_file_waiting = true;
            return;
        }
        if (!strncmp(line, "field ", 6)) {
            char* sp = strchr(line + 6, ' ');
            if (sp) { *sp = 0; dbg_write_field(host, line + 6, sp + 1); }
            continue;
        }
        if (!strncmp(line, "shot ", 5) || !strncmp(line, "dump ", 5)) {
            if (!after_frame) { fseek(dbg_file, at, SEEK_SET); return; } /* of a frame: after the next one */
            if (line[0] == 'd') { dbg_dump(host, line + 5); continue; }
            snprintf(dbg_file_shot, sizeof dbg_file_shot, "%s", line + 5);
            return; /* one shot a frame: a second 'shot' takes the next frame */
        }
        if (len) fprintf(stderr, "wasmcart: --debug-file: unknown request '%s'\n", line);
    }
}

// ─── Save data ──────────────────────────────────────────────────────────
//
// A cart's save block is a region of its own linear memory that the host is
// responsible for writing out at exit and restoring at load. Without this the
// cart's save API appears to work for the length of one run and loses
// everything on the next, which reads as "saving is broken" rather than as a
// missing host step.
//
// Path convention matches the JS players (src/save.js): a local cart saves
// alongside itself with ".sav" appended, so a cart moved between players finds
// the same file.
static void sav_path_for(const char* cart_path, char* out, size_t out_size) {
    snprintf(out, out_size, "%s.sav", cart_path);
}

// Returns a malloc'd buffer the caller frees, or NULL when there is no save
// yet (the ordinary first run, not an error).
static uint8_t* load_sav(const char* sav_path, uint32_t* out_size) {
    *out_size = 0;
    FILE* f = fopen(sav_path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n <= 0) { fclose(f); return NULL; }
    rewind(f);
    uint8_t* buf = (uint8_t*)malloc((size_t)n);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    if (got != (size_t)n) { free(buf); return NULL; }
    *out_size = (uint32_t)n;
    return buf;
}

// Must run BEFORE wc_host_destroy(): the pointer returned points INTO the
// cart's linear memory, which is gone afterwards.
static void persist_sav(wc_host_t* host, const char* sav_path) {
    uint32_t size = 0;
    const uint8_t* data = wc_host_get_save_data(host, &size);
    if (!data || size == 0) return;  // cart declares no save block
    FILE* f = fopen(sav_path, "wb");
    if (!f) {
        fprintf(stderr, "wasmcart: could not write save to %s\n", sav_path);
        return;
    }
    if (fwrite(data, 1, size, f) != size) {
        fprintf(stderr, "wasmcart: short write saving to %s\n", sav_path);
    }
    fclose(f);
}

// A frame read bottom-up (GL) as a top-down PPM.
static bool save_ppm_bottom_up(const char* path, const uint8_t* px, uint32_t w, uint32_t h) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) fwrite(px + ((size_t)(h - 1 - y) * w + x) * 4, 1, 3, f);
    return fclose(f) == 0;
}

int main(int argc, char* argv[]) {
#ifdef _WIN32
    windows_console(argc, argv);
#endif
    // no cart named (no arguments, or options only): the one beside the player
    static char beside[4096];
    int first_option = 2;
    const char* cart_path = argc >= 2 ? argv[1] : NULL;
    if (!cart_path || strncmp(cart_path, "--", 2) == 0) {
        if (!cart_beside_exe(beside, sizeof(beside))) {
            print_usage(argv[0]);
            return 1;
        }
        cart_path = beside;
        first_option = 1;
    }
    int scale = 1;
    bool fullscreen = false;
    bool show_fps = false;
    bool uncapped = false;
    bool no_direct = false; /* --no-direct: always present through the redirect */
    int exit_status = 0;    /* 1: a --shot frame could not be read */
    long shot_frame = -1;   /* --shot N file.ppm: save frame N as the cart drew it (tests) */
    const char* shot_path = NULL;
    double fixed_step = 0.0; /* --fixed-step MS: time_ms = frame * MS (tests) */
    uint32_t pref_width = 0;
    uint32_t pref_height = 0;
    uint32_t quality = 0;   /* --quality N: wc_host_info_t.preferred_quality */
    /* Tests. WASMCART_KEEP_FIRST_SIZE=1: a GL or framebuffer cart keeps the
     * frame size it had after its first frame, as players did before they
     * followed a size change at runtime (the control of
     * test/gpu_resize_test.sh).
     * WASMCART_SHOT_PRESENTED=1: --shot of a GL cart saves what was presented
     * (the window's pixels, letterbox included) instead of the cart's frame. */
    const char* env_keep = getenv("WASMCART_KEEP_FIRST_SIZE");
    const char* env_presented = getenv("WASMCART_SHOT_PRESENTED");
    bool keep_first_size = env_keep && env_keep[0] && strcmp(env_keep, "0") != 0;
    bool shot_presented = env_presented && env_presented[0] && strcmp(env_presented, "0") != 0;
    enum { MAX_DUMPS = 16 };  /* --debug-dump N FILE, repeatable (a test reads the state at several frames) */
    long dump_frame[MAX_DUMPS];
    const char* dump_path[MAX_DUMPS];
    int dump_count = 0;
    enum { MAX_DBG_CMDS = 64 };
    long dbg_cmd_frame[MAX_DBG_CMDS];
    const char* dbg_cmd_text[MAX_DBG_CMDS];
    int dbg_cmd_count = 0;

    for (int i = first_option; i < argc; i++) {
        if (strcmp(argv[i], "--console") == 0)
            ;  // Windows: windows_console() above
        else if (strcmp(argv[i], "--res") == 0 && i + 1 < argc) {
            char* res = argv[++i];
            char* x = strchr(res, 'x');
            if (x) { pref_width = atoi(res); pref_height = atoi(x + 1); }
        }
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc)
            pref_width = atoi(argv[++i]);
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc)
            pref_height = atoi(argv[++i]);
        else if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc)
            scale = atoi(argv[++i]);
        else if (strcmp(argv[i], "--fullscreen") == 0)
            fullscreen = true;
        else if (strcmp(argv[i], "--fps") == 0)
            show_fps = true;
        else if (strcmp(argv[i], "--uncapped") == 0)
            uncapped = true;
        else if (strcmp(argv[i], "--max-memory") == 0 && i + 1 < argc) {
            char* end = NULL;
            double gb = strtod(argv[++i], &end);
            if (end == argv[i] || *end || !(gb >= 0.0)) {
                fprintf(stderr, "wasmcart: --max-memory needs a number of gigabytes (0 = no limit)\n");
                return 1;
            }
            max_memory_bytes = (uint64_t)(gb * 1073741824.0);
        }
        else if (strcmp(argv[i], "--quality") == 0 && i + 1 < argc) {
            char* end = NULL;
            long q = strtol(argv[++i], &end, 10);
            if (end == argv[i] || *end || q < 0 || q > 5) {
                fprintf(stderr, "wasmcart: --quality needs 0 to 5 (0 none, 1 Very Low, 2 Low, 3 Medium, 4 High, 5 Ultra)\n");
                return 1;
            }
            quality = (uint32_t)q;
        }
        else if (strcmp(argv[i], "--msaa") == 0 && i + 1 < argc)
            egl_set_samples(atoi(argv[++i]));
        else if (strcmp(argv[i], "--no-direct") == 0)
            no_direct = true;
        else if (strcmp(argv[i], "--fixed-step") == 0 && i + 1 < argc) {
            fixed_step = atof(argv[++i]);
            if (!(fixed_step > 0.0)) {
                fprintf(stderr, "wasmcart: --fixed-step needs a positive number of milliseconds\n");
                return 1;
            }
        }
        else if (strcmp(argv[i], "--debug-dump") == 0 && i + 2 < argc) {
            if (dump_count == MAX_DUMPS) { fprintf(stderr, "wasmcart: too many --debug-dump\n"); return 1; }
            dump_frame[dump_count] = atol(argv[++i]);
            dump_path[dump_count++] = argv[++i];
        }
        else if (strcmp(argv[i], "--debug-file") == 0 && i + 1 < argc) {
            const char* p = argv[++i];
            FILE* mk = fopen(p, "ab"); /* it may not exist yet; it is read from its start, so hand over a new or empty one */
            if (mk) fclose(mk);
            dbg_file = fopen(p, "rb");
            if (!dbg_file) { fprintf(stderr, "wasmcart: --debug-file: cannot open %s\n", p); return 1; }
        }
        else if (strcmp(argv[i], "--debug-cmd") == 0 && i + 2 < argc) {
            if (dbg_cmd_count == MAX_DBG_CMDS) { fprintf(stderr, "wasmcart: too many --debug-cmd\n"); return 1; }
            dbg_cmd_frame[dbg_cmd_count] = atol(argv[++i]);
            dbg_cmd_text[dbg_cmd_count++] = argv[++i];
        }
        else if (strcmp(argv[i], "--shot") == 0 && i + 2 < argc) {
            shot_frame = atol(argv[++i]);
            shot_path = argv[++i];
        }
    }

    if (max_memory_bytes) {
#ifndef _WIN32
        SDL_Thread* t = SDL_CreateThread(memory_watchdog, "wc-memory", NULL);
        if (t) SDL_DetachThread(t);
        else fprintf(stderr, "wasmcart: no --max-memory watchdog: %s\n", SDL_GetError());
#endif
    }

    // 1. Create host
    wc_host_t* host = wc_host_create();
    if (!host) {
        fprintf(stderr, "wasmcart: failed to create host\n");
        return 1;
    }

    // 2. GL (BEFORE the SDL window): the EGL context is made when the host
    //    first resolves GL, during the load of a cart that runs on GL; after
    //    the load for a 2D cart, whose frame is presented with GL too; and
    //    never for a cart that runs on WebGPU.
    wc_host_set_gl_loader(host, (wc_gl_get_proc_fn)lazy_gl_proc);

    // 3. Load cart
    // A --fixed-step run is a test: it starts from no save and leaves none
    // behind, so a previous run's progress can't change what it plays.
    char sav_path[4096] = "";
    if (fixed_step <= 0.0) sav_path_for(cart_path, sav_path, sizeof(sav_path));
    uint32_t sav_size = 0;
    uint8_t* sav_data = sav_path[0] ? load_sav(sav_path, &sav_size) : NULL;

    wc_host_options_t opts = {
        .wgpu_validate = fixed_step > 0.0,  // a test run keeps Dawn's validation
        .preferred_width = pref_width,
        .preferred_height = pref_height,
        .host_fps = 60,
        .audio_sample_rate = 48000,
        .save_data = sav_data,
        .save_data_size = sav_size,
        .preferred_quality = quality,
    };

    int rc = wc_host_load_file(host, cart_path, &opts);
    if (rc != 0) {
        fprintf(stderr, "wasmcart: failed to load %s\n", cart_path);
        wc_host_destroy(host);
        free(sav_data);
        return 1;
    }
    register_key_origins(host);

    const wc_cart_info_t* info = wc_host_get_cart_info(host);
    const wc_manifest_t* manifest = wc_host_get_manifest(host);
    bool is_gl = wc_host_uses_gl(host);
    // A WebGPU cart (SPEC.md, "WebGPU") has no GL context: the host draws its
    // frame into a WebGPU surface on the window.
    bool is_wgpu = wc_host_uses_wgpu(host);
    if (!is_wgpu) ensure_egl();

    // A GL cart cannot run without a GL context, and its first GL call through
    // an unresolved proc is a NULL jump. Say why instead of segfaulting.
    if (is_gl && !egl_is_initialized()) {
        fprintf(stderr, "wasmcart: %s is a GL cart but EGL failed to initialize "
            "(no usable display?); 2D carts still run without it\n", cart_path);
        wc_host_destroy(host);
        free(sav_data);
        return 1;
    }

    uint32_t cart_w = info->width;
    uint32_t cart_h = info->height;
    uint32_t win_w, win_h;
    if (is_gl || is_wgpu) {
        // GPU carts: use preferred dimensions if specified, otherwise cart defaults
        win_w = pref_width ? pref_width : cart_w;
        win_h = pref_height ? pref_height : cart_h;
    } else {
        // 2D carts get scaled up for display
        win_w = pref_width ? pref_width : cart_w * scale;
        win_h = pref_height ? pref_height : cart_h * scale;
    }

    // 5. Init SDL
#if defined(__linux__)
    /* A WebGPU cart's window is a Wayland window where the session has one.
     * SDL 2 prefers X11, and on a Wayland desktop running Xwayland a Vulkan
     * surface on an X11 window presents through Xwayland: Rider ran at 1 fps
     * there and at the display's rate on a Wayland window of the same session
     * (Mesa 26, Mutter). GL carts keep X11 (egl_context.c binds X11 windows).
     * SDL_VIDEODRIVER, when set, decides. */
    if (is_wgpu && getenv("WAYLAND_DISPLAY") && !getenv("SDL_VIDEODRIVER"))
        SDL_SetHint(SDL_HINT_VIDEODRIVER, "wayland,x11");
#endif
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) < 0) {
        fprintf(stderr, "wasmcart: SDL_Init failed: %s\n", SDL_GetError());
        wc_host_destroy(host);
        free(sav_data);
        return 1;
    }

    // Load embedded gamecontroller database
    {
        #include "../deps/gamecontrollerdb.h"
        int count = 0;
        for (const char** p = _gamecontrollerdb_lines; *p; p++) {
            if (SDL_GameControllerAddMapping(*p) >= 0) count++;
        }
        fprintf(stderr, "wasmcart: loaded %d controller mappings\n", count);
    }

    // 6. Create window + renderer
    uint32_t win_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
    if (fullscreen) win_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    // Don't use SDL_WINDOW_OPENGL — EGL provides our GL context, not SDL
    // SDL_WINDOW_OPENGL would make SDL create a competing GLX context
#ifdef __APPLE__
    // A WebGPU cart presents through a CAMetalLayer (SDL_Metal_CreateView
    // below). SDL marks a macOS window OpenGL unless it is created Metal, and
    // refuses a Metal view on an OpenGL window; only the cocoa driver has Metal
    // (the offscreen driver would refuse to create the window).
    if (is_wgpu && SDL_GetCurrentVideoDriver() && strcmp(SDL_GetCurrentVideoDriver(), "cocoa") == 0)
        win_flags |= SDL_WINDOW_METAL;
    // Any other driver (offscreen, for headless runs): SDL2 on macOS adds
    // SDL_WINDOW_OPENGL to every window that is not Metal or Vulkan, and the
    // offscreen driver then fails to load a GL library. A WebGPU cart uses no
    // GL, so declare the context external and SDL leaves the flag off.
    else if (is_wgpu)
        SDL_SetHint(SDL_HINT_VIDEO_EXTERNAL_CONTEXT, "1");
#endif

    char title[300];
    snprintf(title, sizeof(title), "wasmcart - %s", manifest->name);
    // Runtime code generation switched off (WASMCART_JIT=0) is a breaking
    // setting: say so in the title, where the player is looking.
    if (wc_host_jit_notice(host))
        snprintf(title, sizeof(title), "wasmcart - %s - RUNTIME CODE GENERATION OFF (WASMCART_JIT=0)", manifest->name);

    SDL_Window* window = SDL_CreateWindow(title,
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        win_w, win_h, win_flags);
    if (!window) {
        fprintf(stderr, "wasmcart: SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        wc_host_destroy(host);
        free(sav_data);
        return 1;
    }

    SDL_Renderer* renderer = NULL;
    SDL_Texture* fb_tex = NULL;
    uint32_t fb_tex_w = cart_w, fb_tex_h = cart_h;  /* the size fb_tex was made at */
    /* Frames are paced by the display when presents wait for vsync (a FIFO
     * WebGPU surface, a GL swap interval of 1, a vsynced SDL renderer): the
     * loop runs at the display's rate (60, 120, 144 Hz). Otherwise (no
     * window surface, a driver that refused the interval) it sleeps to 60 Hz. */
    bool vsync_paced = false;

    // WebGPU carts: no EGL; a WebGPU surface on the window's native handles.
    // A window without native handles (SDL's offscreen driver) still runs the
    // cart, with nothing presented: --shot reads the cart's own frame.
    if (is_wgpu) {
        egl_destroy();
        SDL_SysWMinfo wm_info;
        SDL_VERSION(&wm_info.version);
        int attached = -1;
        if (SDL_GetWindowWMInfo(window, &wm_info)) {
#ifdef SDL_VIDEO_DRIVER_WAYLAND
            if (wm_info.subsystem == SDL_SYSWM_WAYLAND)
                attached = wc_host_wgpu_attach_window(host, "wayland",
                    (uint64_t)(uintptr_t)wm_info.info.wl.display, (uint64_t)(uintptr_t)wm_info.info.wl.surface, !uncapped);
#endif
#ifdef SDL_VIDEO_DRIVER_X11
            if (wm_info.subsystem == SDL_SYSWM_X11)
                attached = wc_host_wgpu_attach_window(host, "xlib",
                    (uint64_t)(uintptr_t)wm_info.info.x11.display, (uint64_t)wm_info.info.x11.window, !uncapped);
#endif
#ifdef SDL_VIDEO_DRIVER_WINDOWS
            if (wm_info.subsystem == SDL_SYSWM_WINDOWS)
                attached = wc_host_wgpu_attach_window(host, "win32",
                    (uint64_t)(uintptr_t)wm_info.info.win.hinstance, (uint64_t)(uintptr_t)wm_info.info.win.window, !uncapped);
#endif
        }
#ifdef __APPLE__
        // macOS: Dawn presents into a CAMetalLayer; SDL makes one in a view
        // over the window's content.
        if (attached != 0 && (SDL_GetWindowFlags(window) & SDL_WINDOW_METAL)) {
            SDL_MetalView view = SDL_Metal_CreateView(window);
            void* layer = view ? SDL_Metal_GetLayer(view) : NULL;
            if (layer)
                attached = wc_host_wgpu_attach_window(host, "metal-layer", 0, (uint64_t)(uintptr_t)layer, !uncapped);
        }
#endif
        fprintf(stderr, attached == 0 ? "wasmcart: rendering %ux%u via WebGPU (%s window)\n"
                                      : "wasmcart: rendering %ux%u via WebGPU, no window surface (nothing presented; %s)\n",
                cart_w, cart_h, SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "no video driver");
        vsync_paced = attached == 0 && !uncapped;  // FIFO: present waits for the display
    }
    // 2D carts: destroy EGL (conflicts with SDL renderer), use SDL accelerated renderer
    // GL carts: keep EGL for direct GL rendering
    else if (!is_gl) {
        egl_destroy();
        uint32_t render_flags = SDL_RENDERER_ACCELERATED;
        if (!uncapped) render_flags |= SDL_RENDERER_PRESENTVSYNC;
        renderer = SDL_CreateRenderer(window, -1, render_flags);
        if (renderer) {
            // (SDL's offscreen and dummy drivers report vsync and wait for nothing)
            SDL_RendererInfo ri;
            const char* drv = SDL_GetCurrentVideoDriver();
            bool headless = drv && (!strcmp(drv, "offscreen") || !strcmp(drv, "dummy"));
            vsync_paced = !uncapped && !headless && SDL_GetRendererInfo(renderer, &ri) == 0 && (ri.flags & SDL_RENDERER_PRESENTVSYNC);
            fb_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                SDL_TEXTUREACCESS_STREAMING, cart_w, cart_h);
            SDL_RenderSetLogicalSize(renderer, cart_w, cart_h);
            fprintf(stderr, "wasmcart: rendering %ux%u via SDL renderer%s\n",
                cart_w, cart_h, uncapped ? " (uncapped)" : "");
        } else {
            fprintf(stderr, "wasmcart: SDL_CreateRenderer failed: %s\n", SDL_GetError());
        }
    }

    // GL carts: create EGL window surface
    if (is_gl && egl_is_initialized()) {
        SDL_SysWMinfo wm_info;
        SDL_VERSION(&wm_info.version);
        if (SDL_GetWindowWMInfo(window, &wm_info)) {
            // Runtime check — SDL2 may use X11 or Wayland regardless of compile flags
            if (wm_info.subsystem == SDL_SYSWM_WAYLAND) {
#ifdef SDL_VIDEO_DRIVER_WAYLAND
                fprintf(stderr, "wasmcart: using Wayland EGL window surface\n");
                egl_create_window_surface((void*)wm_info.info.wl.egl_window);
#endif
            } else if (wm_info.subsystem == SDL_SYSWM_X11) {
#ifdef SDL_VIDEO_DRIVER_X11
                fprintf(stderr, "wasmcart: using X11 EGL window surface\n");
                egl_create_window_surface((void*)(uintptr_t)wm_info.info.x11.window);
#endif
            } else if (wm_info.subsystem == SDL_SYSWM_COCOA) {
#ifdef SDL_VIDEO_DRIVER_COCOA
                // NSWindow*; egl_create_window_surface resolves it to the
                // contentView's CALayer for ANGLE's Metal backend.
                fprintf(stderr, "wasmcart: using Cocoa EGL window surface\n");
                egl_create_window_surface((void*)wm_info.info.cocoa.window);
#endif
            }
            egl_make_current();
            /* Vsync unless uncapped: unsynced timer-paced presents land at
             * random phases of the refresh — microstutter at a nominally
             * perfect frame rate. egl_set_swap_interval also handles the
             * macOS Metal path, where eglSwapInterval alone is a no-op. */
            bool interval_ok = egl_set_swap_interval(uncapped ? 0 : 1);
            vsync_paced = !uncapped && interval_ok && egl_has_window_surface();
            fprintf(stderr, "wasmcart: swap interval %d%s\n", uncapped ? 0 : 1, uncapped || interval_ok ? "" : " (refused: frames paced by a 60 Hz timer)");
            // Set up FBO redirect for GL carts
            {
                extern void wc_gl_setup_redirect(uint32_t width, uint32_t height);
                uint32_t redir_w = pref_width > cart_w ? pref_width : cart_w;
                uint32_t redir_h = pref_height > cart_h ? pref_height : cart_h;
                wc_gl_setup_redirect(redir_w, redir_h);
            }
            int actual_w, actual_h;
            SDL_GetWindowSize(window, &actual_w, &actual_h);
            fprintf(stderr, "wasmcart: rendering to %dx%d window via EGL (%s%s)\n",
                actual_w, actual_h, is_gl ? "GL cart" : "2D cart",
                uncapped ? ", uncapped" : "");
        }
    }

    // Set up the FBO redirect: the cart's "framebuffer 0". It holds the
    // larger of the preferred size and the cart's own, per side, and follows
    // the cart when it changes size (after the present, below); the cart's
    // frame is the bottom-left cart_w x cart_h of it.
    // Only with a live EGL context: the redirect is GL calls, and without one
    // (eglInitialize failed, or a 2D cart that just ran egl_destroy) the GL
    // procs may never have been resolved, so this jumped through NULL.
    if (egl_is_initialized()) {
        extern void wc_gl_setup_redirect(uint32_t width, uint32_t height);
        uint32_t redir_w = pref_width > cart_w ? pref_width : cart_w;
        uint32_t redir_h = pref_height > cart_h ? pref_height : cart_h;
        wc_gl_setup_redirect(redir_w, redir_h);
        // Headless there is no window surface to present into. A test that
        // reads what was presented gets a stand-in of the window's size.
        if (is_gl && shot_presented && !egl_has_window_surface()) {
            int pw, ph;
            SDL_GetWindowSize(window, &pw, &ph);
            if (!egl_resize_pbuffer((uint32_t)pw, (uint32_t)ph))
                fprintf(stderr, "wasmcart: WASMCART_SHOT_PRESENTED: no %dx%d surface to present into\n", pw, ph);
        }
        // Setting the redirect up leaves the context's own framebuffer bound
        // (headless: the placeholder pbuffer). A GL cart that never binds
        // framebuffer 0 itself then drew its first frame there, and the frame
        // presented, or read by --shot 0, was empty; every later frame was
        // right because the present leaves the redirect bound.
        if (is_gl) {
            extern void wc_gl_rebind_redirect(void);
            wc_gl_rebind_redirect();
        }
    }

    // For 2D carts: create a GL texture to blit the framebuffer
    GLuint blit_tex = 0;
    GLuint blit_program = 0;
    GLuint blit_vao = 0;
    if (!is_gl && egl_is_initialized()) {
        // Create texture for framebuffer upload
        glGenTextures(1, &blit_tex);
        glBindTexture(GL_TEXTURE_2D, blit_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, cart_w, cart_h, 0,
            GL_BGRA_EXT, GL_UNSIGNED_BYTE, NULL);

        // Simple blit shader
        const char* vs_src =
            "#version 300 es\n"
            "out vec2 uv;\n"
            "void main() {\n"
            "  float x = float((gl_VertexID & 1) << 2) - 1.0;\n"
            "  float y = float((gl_VertexID & 2) << 1) - 1.0;\n"
            "  uv = vec2((x + 1.0) * 0.5, 1.0 - (y + 1.0) * 0.5);\n"
            "  gl_Position = vec4(x, y, 0.0, 1.0);\n"
            "}\n";
        const char* fs_src =
            "#version 300 es\n"
            "precision mediump float;\n"
            "in vec2 uv;\n"
            "out vec4 fragColor;\n"
            "uniform sampler2D tex;\n"
            "void main() { fragColor = texture(tex, uv); }\n";

        GLuint vs = glCreateShader(GL_VERTEX_SHADER);
        glShaderSource(vs, 1, &vs_src, NULL);
        glCompileShader(vs);
        GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(fs, 1, &fs_src, NULL);
        glCompileShader(fs);
        blit_program = glCreateProgram();
        glAttachShader(blit_program, vs);
        glAttachShader(blit_program, fs);
        glLinkProgram(blit_program);
        glDeleteShader(vs);
        glDeleteShader(fs);

        glGenVertexArrays(1, &blit_vao);
    }

    // 5. Open audio device
    SDL_AudioDeviceID audio_dev = 0;
    uint32_t audio_max_queued = 0; /* bytes: half a second */
    uint32_t audio_rate = info->audio_sample_rate ? info->audio_sample_rate : 48000;
    bool audio_f32 = (info->flags & WC_FLAG_AUDIO_F32) != 0;

    if (info->audio_ptr && info->audio_cap) {
        SDL_AudioSpec want = {0};
        want.freq = audio_rate;
        want.format = audio_f32 ? AUDIO_F32 : AUDIO_S16;
        want.channels = 2;
        want.samples = 1024;
        want.callback = NULL; // use SDL_QueueAudio

        SDL_AudioSpec have;
        audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (audio_dev) {
            // Pre-seed with ~50ms of silence to prevent initial underruns
            uint32_t seed_frames = have.freq / 20; // 50ms
            uint32_t seed_bytes = seed_frames * have.channels * (audio_f32 ? 4 : 2);
            uint8_t* silence = calloc(1, seed_bytes);
            SDL_QueueAudio(audio_dev, silence, seed_bytes);
            free(silence);
            audio_max_queued = (uint32_t)have.freq / 2 * have.channels * (audio_f32 ? 4 : 2);
            SDL_PauseAudioDevice(audio_dev, 0);
            fprintf(stderr, "wasmcart: audio %uHz %s stereo\n",
                have.freq, audio_f32 ? "F32" : "S16");
        }
    }

    // 6. Open any already-connected controllers
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        open_controller(i);
    }

    fprintf(stderr, "wasmcart: running %s (%ux%u)\n", manifest->name, cart_w, cart_h);

    // 7. Main loop — enter V8 scopes once (avoids per-frame lock overhead)
    extern void wc_host_enter_v8(void);
    extern void wc_host_exit_v8(void);
    wc_host_enter_v8();
    signal(SIGINT, on_quit_signal);
    signal(SIGTERM, on_quit_signal);
    bool running = true;
    uint32_t frame_count = 0;
    uint64_t start_ticks = SDL_GetTicks64();
    uint32_t fps_counter = 0;
    uint64_t fps_last = start_ticks;
    uint64_t last_frame_ticks = start_ticks;

    while (running) {
        uint64_t now = SDL_GetTicks64();

        // SDL only emits SDL_TEXTINPUT between StartTextInput and
        // StopTextInput, so mirror whatever the cart asked for. This is also
        // what raises and dismisses the on-screen keyboard on mobile.
        {
            static bool text_started = false;
            bool want = wc_host_text_input_active(host) != 0;
            if (want != text_started) {
                if (want) SDL_StartTextInput(); else SDL_StopTextInput();
                text_started = want;
            }
        }

        // Events
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
                case SDL_QUIT:
                    running = false;
                    break;
                case SDL_TEXTINPUT:
                    // Characters, already resolved by the OS: layout, shift,
                    // dead keys and IME composition are all applied before this
                    // arrives. Forwarded unconditionally -- the host ignores it
                    // unless the cart called wc_text_input_begin().
                    wc_host_push_text(host, event.text.text,
                                      (uint32_t)strlen(event.text.text));
                    break;
                case SDL_CONTROLLERDEVICEADDED:
                    open_controller(event.cdevice.which);
                    break;
                case SDL_CONTROLLERDEVICEREMOVED:
                    close_controller(event.cdevice.which);
                    break;
                case SDL_KEYDOWN:
                    if (event.key.keysym.sym == SDLK_ESCAPE) running = false;
                    if (event.key.keysym.sym == SDLK_F11) {
                        uint32_t flags = SDL_GetWindowFlags(window);
                        SDL_SetWindowFullscreen(window,
                            (flags & SDL_WINDOW_FULLSCREEN_DESKTOP) ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                    }
                    break;
            }
        }

        // Don't set viewport before wc_render — the cart manages its own GL state

        // Input
        wc_pad_t pads[WC_MAX_PADS];
        poll_pads(pads);
        // Not while the cart is taking text. The keyboard doubles as a virtual
        // gamepad here, so without this guard typing a name also plays the
        // game: "w" walks the player, Q/E fire the shoulders, Return presses
        // Start. Gamepads are unaffected -- a controller keeps working while a
        // text field is open, which is what you want for a d-pad character
        // picker.
        wc_pad_t kb_pad;
        memset(&kb_pad, 0, sizeof kb_pad);
        if (!wc_host_text_input_active(host)) {
            poll_keyboard_as_pad(&kb_pad);
            pads[0].buttons |= kb_pad.buttons;
            if (kb_pad.connected) pads[0].connected = 1;
        }
        wc_host_set_pads(host, pads);
        update_input_devices(host, pads, kb_pad.buttons != 0);

        // Time. --fixed-step replaces the wall clock with frame * step, so a
        // given frame always sees the same time no matter how fast frames ran
        // (a --shot of frame N is then reproducible).
        double time_ms, delta_ms;
        if (fixed_step > 0.0) {
            time_ms = (double)frame_count * fixed_step;
            delta_ms = fixed_step;
        } else {
            time_ms = (double)(now - start_ticks);
            delta_ms = (double)(now - last_frame_ticks);
            if (delta_ms <= 0.0) delta_ms = 0.001;  // avoid zero delta
        }
        last_frame_ticks = now;
        wc_host_set_time(host, time_ms, delta_ms, frame_count);

        // DIRECT PRESENT: when the surface is exactly the cart's render size,
        // with nothing to scale or letterbox, the cart draws straight onto it
        // and the per-frame redirect blit is skipped. Decided between frames;
        // a resized window (or a cart that blits a smaller picture into
        // "framebuffer 0") goes back to the redirect and the letterbox blit.
        if (egl_is_initialized() && is_gl) {
            extern void wc_gl_set_direct(int on);
            extern void wc_gl_get_blit_size(uint32_t* w, uint32_t* h);
            int sw, sh;
            if (!egl_get_drawable_size(&sw, &sh))
                SDL_GetWindowSize(window, &sw, &sh);
            /* the cart's frame: its own size, which it may have changed
             * after the last frame (then the surface no longer matches, and
             * the cart goes back to the redirect; or it matches now) */
            uint32_t rw = cart_w;
            uint32_t rh = cart_h;
            uint32_t bw = 0, bh = 0;
            wc_gl_get_blit_size(&bw, &bh);
            bool blit_ok = (!bw && !bh) || (bw == rw && bh == rh);
            /* Decided from the first frame on, so a cart sees the real
             * surface from the start. With --msaa a cart that started on
             * the (single-sampled) redirect stays there: it may have chosen
             * to do its own antialiasing then, and a multisampled surface
             * swapped in later would break that (three.c resolves into
             * "framebuffer 0", which a multisampled target refuses). */
            /* Headless (no window surface) "framebuffer 0" is the small
             * placeholder pbuffer the context was made with, not a surface
             * of the window's size: the cart stays on the redirect, which is
             * what --shot reads. */
            static int started_redirect = -1;
            bool want = !no_direct && egl_has_window_surface() && blit_ok && (uint32_t)sw == rw && (uint32_t)sh == rh;
            if (started_redirect < 0) started_redirect = !want;
            if (want && started_redirect && egl_get_samples() > 0) want = false;
            wc_gl_set_direct(want);
        }

        // --debug-cmd: requests due before this frame (the cart answers at its start)
        for (int k = 0; k < dbg_cmd_count; k++)
            if (dbg_cmd_frame[k] == (long)frame_count) dbg_post(host, dbg_cmd_text[k]);
        dbg_file_pump(host, false);

        // Run frame
        wc_host_run_frame(host);
        {
            static bool jit_titled = false;
            if (!jit_titled && wc_host_jit_notice(host)) {
                jit_titled = true;
                char t[300];
                snprintf(t, sizeof(t), "wasmcart - %s - RUNTIME CODE GENERATION OFF (WASMCART_JIT=0)", manifest->name);
                SDL_SetWindowTitle(window, t);
            }
        }
        if (dbg_cmd_count) {
            static uint32_t reply_seq = 0;
            dbg_poll_reply(host, &reply_seq);
        }
        for (int d = 0; d < dump_count; d++)
            if ((long)frame_count == dump_frame[d]) dbg_dump(host, dump_path[d]);
        dbg_file_pump(host, true);
        if (dbg_file_shot[0]) { /* 'shot FILE': this frame, by the --shot code below */
            static char path[1024];
            memcpy(path, dbg_file_shot, sizeof path);
            dbg_file_shot[0] = 0;
            shot_path = path;
            shot_frame = (long)frame_count;
        }

        // The first frame ran wc_init for a cart whose init was deferred: the
        // size it settled on there (an engine reads host_info and lays itself
        // out) is the size it drew this frame at. Later changes are taken
        // after the present, below.
        if (frame_count == 0 && is_gl) {
            const wc_cart_info_t* new_info = wc_host_get_cart_info(host);
            cart_w = new_info->width;
            cart_h = new_info->height;
        }

        if (wc_host_has_trapped(host)) {
            fprintf(stderr, "wasmcart: cart trapped, exiting\n");
            running = false;
            break;
        }

        // The host's WebGPU device was lost: the cart cannot continue, so say
        // so (a message box when there is a window to own it) and exit 4,
        // rather than presenting black frames.
        if (is_wgpu && wc_host_gpu_lost(host)) {
            char msg[512];
            snprintf(msg, sizeof msg, "The GPU device was lost (%s). The cart cannot continue; restart it to play again.",
                     wc_host_gpu_lost(host));
            fprintf(stderr, "wasmcart: %s\n", msg);
            const char* drv = SDL_GetCurrentVideoDriver();
            if (drv && strcmp(drv, "offscreen") != 0 && strcmp(drv, "dummy") != 0)
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "wasmcart", msg, window);
            exit_status = 4;
            running = false;
            break;
        }

        if (g_should_quit) {
            running = false;
            break;
        }

        bool shot_now = shot_path && (long)frame_count == shot_frame;
        if (shot_now && egl_is_initialized() && !shot_presented) {
            extern int wc_gl_read_frame(uint8_t* out, uint32_t w, uint32_t h);
            extern int wc_gl_is_direct(void);
            // the frame as the cart drew it: its own size, whole
            uint32_t rw = cart_w, rh = cart_h;
            uint8_t* px = (uint8_t*)malloc((size_t)rw * rh * 4);
            bool f = px && wc_gl_read_frame(px, rw, rh) && save_ppm_bottom_up(shot_path, px, rw, rh);
            if (f) fprintf(stderr, "wasmcart: frame %ld -> %s (%ux%u, %s)\n", shot_frame, shot_path, rw, rh, wc_gl_is_direct() ? "direct" : "redirect");
            free(px);
            // A shot that cannot be written ends the run with an error rather
            // than leaving a caller waiting for a file that never comes.
            if (!f) {
                fprintf(stderr, "wasmcart: --shot: could not save frame %ld to %s\n", shot_frame, shot_path);
                exit_status = 1;
                running = false;
                break;
            }
        }

        if (shot_now && is_wgpu) {
            const wc_cart_info_t* ci = wc_host_get_cart_info(host);
            // The surface the cart really renders into, not wc_get_info's size
            // (they differ for an engine that lays out its own project size).
            uint32_t rw = ci->width, rh = ci->height;
            (void)wc_host_wgpu_frame_size(host, &rw, &rh);
            uint8_t* px = (uint8_t*)malloc((size_t)rw * rh * 4);
            int rrc = px ? wc_host_wgpu_read_frame(host, px, rw, rh) : -1;
            FILE* f = rrc == 0 ? fopen(shot_path, "wb") : NULL;
            if (rrc != 0)
                fprintf(stderr, "wasmcart: --shot: reading the WebGPU frame (%ux%u) failed, no file written\n", rw, rh);
            else if (!f)
                fprintf(stderr, "wasmcart: --shot: cannot write %s\n", shot_path);
            if (f) {
                fprintf(f, "P6\n%u %u\n255\n", rw, rh);
                for (size_t i = 0; i < (size_t)rw * rh; i++) fwrite(px + i * 4, 1, 3, f);  // top-down already
                fclose(f);
                fprintf(stderr, "wasmcart: frame %ld -> %s (%ux%u, webgpu)\n", shot_frame, shot_path, rw, rh);
            }
            free(px);
            if (!f) {
                fprintf(stderr, "wasmcart: --shot: could not save frame %ld to %s\n", shot_frame, shot_path);
                exit_status = 1;
                running = false;
                break;
            }
        }

        // A framebuffer cart's frame is in its memory, at the size the host
        // adopted for it (a size its memory does not back is refused).
        uint32_t fb_w = 0, fb_h = 0;
        const uint8_t* fb_px = renderer ? wc_host_get_framebuffer(host, &fb_w, &fb_h) : NULL;
        if (keep_first_size) { fb_w = fb_tex_w; fb_h = fb_tex_h; }
        if (shot_now && renderer) {
            FILE* f = fb_px && fb_w && fb_h ? fopen(shot_path, "wb") : NULL;
            if (f) {
                fprintf(f, "P6\n%u %u\n255\n", fb_w, fb_h);
                for (size_t i = 0; i < (size_t)fb_w * fb_h; i++) {  // B, G, R, A in memory
                    const uint8_t* p = fb_px + i * 4;
                    fputc(p[2], f); fputc(p[1], f); fputc(p[0], f);
                }
                fclose(f);
                fprintf(stderr, "wasmcart: frame %ld -> %s (%ux%u, framebuffer)\n", shot_frame, shot_path, fb_w, fb_h);
            } else {
                fprintf(stderr, "wasmcart: --shot: could not save frame %ld to %s\n", shot_frame, shot_path);
                exit_status = 1;
                running = false;
                break;
            }
        }

        // Present
        if (is_wgpu) {
            // Letterbox the cart into the window's pixels, as the GL path does.
            int ww, wh;
            SDL_GetWindowSizeInPixels(window, &ww, &wh);
            const wc_cart_info_t* ci = wc_host_get_cart_info(host);
            uint32_t fw = ci->width, fh = ci->height;
            (void)wc_host_wgpu_frame_size(host, &fw, &fh);   // the real surface
            double s = fmin((double)ww / fw, (double)wh / fh);
            int dw = (int)(fw * s), dh = (int)(fh * s);
            wc_host_wgpu_present(host, (ww - dw) / 2, (wh - dh) / 2, dw, dh, ww, wh);
        } else if (egl_is_initialized()) {
            // GL carts: blit redirect FBO to screen, then swap
            extern void wc_gl_blit_to_screen(uint32_t cart_w, uint32_t cart_h, uint32_t win_w, uint32_t win_h);
            // The letterbox rect and viewport are in surface PIXELS. On Retina
            // the surface is backing-scale times the window's point size, so
            // SDL_GetWindowSize would put the picture in a corner quarter.
            int cur_w, cur_h;
            if (!egl_get_drawable_size(&cur_w, &cur_h))
                SDL_GetWindowSize(window, &cur_w, &cur_h);
            // The source is the cart's frame at the size it drew it, so a cart
            // that changed size fills the same letterboxed rect of the window
            // at its new aspect.
            wc_gl_blit_to_screen(cart_w, cart_h, (uint32_t)cur_w, (uint32_t)cur_h);
            if (shot_now && shot_presented) {
                extern int wc_gl_read_presented(uint8_t* out, uint32_t w, uint32_t h);
                if (!egl_has_window_surface()) SDL_GetWindowSize(window, &cur_w, &cur_h);
                uint8_t* px = (uint8_t*)malloc((size_t)cur_w * cur_h * 4);
                bool ok = px && wc_gl_read_presented(px, (uint32_t)cur_w, (uint32_t)cur_h)
                    && save_ppm_bottom_up(shot_path, px, (uint32_t)cur_w, (uint32_t)cur_h);
                free(px);
                if (ok) fprintf(stderr, "wasmcart: frame %ld as presented -> %s (%dx%d, the cart's frame %ux%u)\n",
                    shot_frame, shot_path, cur_w, cur_h, cart_w, cart_h);
                else {
                    fprintf(stderr, "wasmcart: --shot: could not save frame %ld to %s\n", shot_frame, shot_path);
                    exit_status = 1;
                    running = false;
                }
            }
            egl_swap_buffers();
        } else if (renderer) {
            // 2D carts: SDL accelerated renderer. The host adopted a new size
            // the cart's memory backs (wc_host_get_framebuffer reports it):
            // the texture and the logical size follow it.
            uint32_t w = fb_w, h = fb_h;
            const uint8_t* fb = fb_px;
            if (fb && w > 0 && h > 0 && (w != fb_tex_w || h != fb_tex_h)) {
                SDL_Texture* t = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
                if (t) {
                    if (fb_tex) SDL_DestroyTexture(fb_tex);
                    fb_tex = t;
                    SDL_RenderSetLogicalSize(renderer, w, h);
                    fprintf(stderr, "wasmcart: the cart's frame is now %ux%u (was %ux%u)\n", w, h, fb_tex_w, fb_tex_h);
                    fb_tex_w = w;
                    fb_tex_h = h;
                } else fb = NULL;  /* keep the last picture rather than upload past the old texture */
            }
            if (fb && w > 0 && h > 0) {
                SDL_UpdateTexture(fb_tex, NULL, fb, w * 4);
                SDL_RenderClear(renderer);
                SDL_RenderCopy(renderer, fb_tex, NULL, NULL);
                SDL_RenderPresent(renderer);
            }
        }

        // A GPU cart that changed its size (SPEC.md "Resolution changes", GPU
        // carts) wrote the new one into wc_info_t in the frame just shown and
        // draws the next frame at it. Two integers to compare a frame.
        //   GL: the redirect takes the new size here, between two frames, so
        //     the cart finds a "framebuffer 0" that holds its whole picture;
        //     the present's source rect, direct present and --shot follow
        //     cart_w x cart_h.
        //   WebGPU: the cart reconfigured its own surface; the present and
        //     --shot read that surface's size (wc_host_wgpu_frame_size).
        if (is_gl || is_wgpu) {
            const wc_cart_info_t* ni = wc_host_get_cart_info(host);
            bool keep = keep_first_size && is_gl && frame_count > 0;
            if (!keep && (ni->width != cart_w || ni->height != cart_h)) {
                fprintf(stderr, "wasmcart: the cart's frame is now %ux%u (was %ux%u)\n", ni->width, ni->height, cart_w, cart_h);
                cart_w = ni->width;
                cart_h = ni->height;
            }
            if (is_gl && egl_is_initialized()) {
                extern void wc_gl_resize_redirect(uint32_t width, uint32_t height);
                wc_gl_resize_redirect(pref_width > cart_w ? pref_width : cart_w, pref_height > cart_h ? pref_height : cart_h);
            }
        }

        // Queue audio
        if (audio_dev) {
            uint32_t num_audio_frames;
            bool is_f32_out;
            const void* audio = wc_host_get_audio(host, &num_audio_frames, &is_f32_out);
            if (num_audio_frames > 0) {
                uint32_t bytes = num_audio_frames * (is_f32_out ? 8 : 4);
                /* The device drains in real time; a run faster than real time
                 * (--uncapped, --fixed-step) queued a frame of audio per frame
                 * and grew without bound (0.5 GB/s at 78k frames/s, 50 GB
                 * before the OOM killer on 2026-10-07). Past half a second
                 * queued, drop the frame's audio. */
                if (SDL_GetQueuedAudioSize(audio_dev) < audio_max_queued)
                    SDL_QueueAudio(audio_dev, audio, bytes);
            }
        }

        // FPS counter
        frame_count++;
        fps_counter++;
        if (show_fps && (now - fps_last) >= 5000) {
            fprintf(stderr, "wasmcart: FPS: %.1f\n", fps_counter * 1000.0 / (now - fps_last));
            fps_counter = 0;
            fps_last = now;
        }

        // Frame timing: a vsynced present already waited for the display
        // (sleeping 16 ms - elapsed on top capped a 120/144 Hz display at
        // 62.5 fps with judder). Without vsync, a 60 Hz deadline that does
        // not drift: each frame's target is the last one's + 1/60 s.
        if (!uncapped && !vsync_paced) {
            static uint64_t next = 0;  // performance-counter ticks
            const uint64_t freq = SDL_GetPerformanceFrequency();
            const uint64_t period = freq / 60;
            uint64_t t = SDL_GetPerformanceCounter();
            if (!next || t > next + period) next = t;  // first frame, or fell behind: no catch-up burst
            next += period;
            if (next > t) SDL_Delay((uint32_t)((next - t) * 1000 / freq));
        }
    }

    // 8. Cleanup
    wc_host_exit_v8();
    fprintf(stderr, "wasmcart: shutting down\n");

    if (audio_dev) SDL_CloseAudioDevice(audio_dev);
    if (fb_tex) SDL_DestroyTexture(fb_tex);
    if (renderer) SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    egl_destroy();
    if (sav_path[0]) persist_sav(host, sav_path);  // before destroy: reads the cart's memory
    wc_host_destroy(host);
    free(sav_data);
    SDL_Quit();

    return exit_status;
}
