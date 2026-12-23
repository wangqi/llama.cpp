// Pure rules of the app bridge's speculative decoding, apart so test-spec-bridge can check them without a model.
// Fork-owned file, internal: not copied into llama.framework. // wangqi modified 2026-12-22
#pragma once

#include <cstdint>
#include <cstring>

// Whether the bridge must turn on the target's attention input for a DFlash2 draft. has_tap_key: the draft carries
// dflash.target_feature_tap, which always wins (common/speculative.cpp applies it). Without the key, true only for the Qwen4-35B-A3B shape: the published drafts (RadixArk, incoai) tap the attention input, and files
// converted before the key existed do not say so. Qwen3.8-Flash-Next has the same architecture (qwen4exp), but its
// drafts tap the layer input; it is 2560 wide with 48 layers (config.json of both models on Hugging Face). The width
// cannot change in a fine-tune, nor between a draft and its target. The expert count is left out on purpose: pruned
// variants change it. n_layer excludes the NextN (MTP) layers, as llama_model_n_layer does.
inline bool lab_dflash2_needs_attn_input(bool has_tap_key, const char * target_arch, int32_t n_embd, int32_t n_layer) {
    return !has_tap_key && target_arch != nullptr && std::strcmp(target_arch, "qwen4exp") == 0 && n_embd == 2048 && n_layer == 40;
}
