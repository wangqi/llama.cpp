// Fork-owned: which copy of the CPU backend an iPhone or iPad runs. The iOS device framework holds two copies
// (build-xcframework-ios.sh, "CPU variants"). No system calls here, so the choice can be tested with injected flags.
// wangqi modified 2026-12-22
#pragma once

#include <stdbool.h>
#include <stddef.h>

// 0 = baseline (A10, A12), 1 = dotprod + fp16 (A13, M1 and later).
// force can only lower the choice, never select code the chip cannot run; -1 = no force.
static inline int ggml_cpu_apple_pick(bool dotprod, bool fp16, int force) {
    return (dotprod && fp16 && force != 0) ? 1 : 0;
}

// GGML_CPU_VARIANT: exactly "0" or "1"; unset or anything else means no force
static inline int ggml_cpu_apple_parse_force(const char * value) {
    if (value == NULL || value[0] < '0' || value[0] > '1' || value[1] != 0) {
        return -1;
    }
    return value[0] - '0';
}
