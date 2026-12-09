// host_quality_test.c: wc_host_info_t.preferred_quality (wasmcart SPEC.md,
// "wc_host_info_t"): wc_host_options_t.preferred_quality is written at offset
// 24 for a cart that sets WC_FLAG_HOST_QUALITY, 0 when no preference is given,
// a value above 5 fails the load, and nothing is written past the 24-byte
// struct of a cart without the flag.
//
// The fixtures copy what they saw at wc_init into debug fields: "quality"
// (hostquality.wasc) and "sentinel", the word after a legacy cart's 24-byte
// struct (hostquality_legacy.wasc, which must still read 0x5e771e15 with a
// preference of 5 given: the control a host writing offset 24 for every cart
// fails).
//
// Usage: ./host_quality_test ../wasmcart/test/fixtures/hostquality.wasc \
//                            ../wasmcart/test/fixtures/hostquality_legacy.wasc

#include "wasmcart_host.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const uint8_t* m, uint32_t off) { uint32_t v; memcpy(&v, m + off, 4); return v; }

// Load the cart with this preference; -1 when the load fails, else the u32
// debug field `name` after one frame.
static int64_t debug_u32(const char* cart_path, uint32_t quality, const char* name) {
    wc_host_t* host = wc_host_create();
    if (!host) { fprintf(stderr, "FAIL: wc_host_create\n"); exit(2); }
    wc_host_options_t opts = {0};
    opts.preferred_quality = quality;
    if (wc_host_load_file(host, cart_path, &opts) != 0) { wc_host_destroy(host); return -1; }
    wc_host_enter_v8();
    wc_host_set_time(host, 0, 16.7, 0);
    wc_host_run_frame(host);
    uint32_t table = wc_host_debug_state(host);
    uint32_t size = 0;
    const uint8_t* mem = (const uint8_t*)wc_host_get_memory(host, &size);
    if (!table) { fprintf(stderr, "FAIL: %s has no debug state\n", cart_path); exit(2); }
    for (uint32_t e = table; e + 16 <= size && rd32(mem, e); e += 16) {
        if (strcmp((const char*)mem + rd32(mem, e), name) != 0) continue;
        uint32_t v = rd32(mem, rd32(mem, e + 4));
        wc_host_exit_v8();
        wc_host_destroy(host);
        return v;
    }
    fprintf(stderr, "FAIL: no debug field %s in %s\n", name, cart_path);
    exit(2);
}

int main(int argc, char* argv[]) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <hostquality.wasc> <hostquality_legacy.wasc>\n", argv[0]);
        return 1;
    }
    int ok = 1;
    for (uint32_t q = WC_QUALITY_NONE; q <= WC_QUALITY_ULTRA; q++) {
        int64_t got = debug_u32(argv[1], q, "quality");
        if (got != (int64_t)q) {
            fprintf(stderr, "FAIL: preferred_quality %u given, the cart read %lld\n", q, (long long)got);
            ok = 0;
        }
    }
    int64_t bad = debug_u32(argv[1], 6, "quality");
    if (bad != -1) {
        fprintf(stderr, "FAIL: preferred_quality 6 loaded the cart (it read %lld); it must fail the load\n", (long long)bad);
        ok = 0;
    }
    int64_t sentinel = debug_u32(argv[2], WC_QUALITY_ULTRA, "sentinel");
    if (sentinel != 0x5e771e15) {
        fprintf(stderr, "FAIL: the word after a 24-byte host info became %08llx (the host wrote past the struct)\n",
                (long long)sentinel);
        ok = 0;
    }
    if (!ok) return 1;
    printf("PASS: preferred_quality 0-5 read as given, 6 refused; a cart without the flag keeps its word after the struct\n");
    return 0;
}
