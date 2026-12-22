// Fork-owned: iOS device build only (GGML_CPU_APPLE_VARIANTS, build-xcframework-ios.sh "CPU variants").
// The framework holds two copies of the CPU backend, and only the baseline copy exports the functions of ggml-cpu.h.
// When the dotprod copy is picked, a direct call to one of them must still reach the dotprod copy: a thread pool of one
// copy given to the other makes the threads of one graph run different code, and mul_mat then returns wrong numbers.
// So every exported function whose result depends on the copy starts with a check of ggml_cpu_apple_picked().
// wangqi modified 2026-12-22
#pragma once

#include "ggml-backend.h"
#include "ggml-cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

// functions of the dotprod copy, taken from its ggml_backend_cpu_get_proc_address
struct ggml_cpu_apple_api {
    ggml_backend_reg_t reg;
    __typeof__(&ggml_backend_cpu_init)    backend_init;
    __typeof__(&ggml_threadpool_new)      threadpool_new;
    __typeof__(&ggml_threadpool_free)     threadpool_free;
    __typeof__(&ggml_threadpool_pause)    threadpool_pause;
    __typeof__(&ggml_threadpool_resume)   threadpool_resume;
    __typeof__(&ggml_graph_plan)          graph_plan;
    __typeof__(&ggml_graph_compute)       graph_compute;
    __typeof__(&ggml_get_type_traits_cpu) get_type_traits;
};

// NULL when this (baseline) copy is the picked one. The first call makes the choice; it never changes afterwards.
const struct ggml_cpu_apple_api * ggml_cpu_apple_picked(void);

#ifdef __cplusplus
}
#endif
