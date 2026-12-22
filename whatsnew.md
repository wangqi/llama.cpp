# llama.cpp Upgrade: b13057 → b13605 (user version v1.1.1 → v1.2.0)

**Date:** 2026-12-22
**Commits in range:** 529 upstream commits (`aa16847d7`, b13057 → `de66854b3`, b13605), merged onto our `da9c4486f`
(fork master, "v1.1.1 (b13057)" plus the 2026-12-12 mlock patch).
**Integration doc:** `helper/docs/llama_cpp.md` (speculative decoding: `helper/docs/llama_speculative.md`, audio:
`helper/docs/llama_audio.md`) ·
**Consumers:** `thirdparty/llamacpp_swift/Sources/`, `ai/AIChatModel.swift`, `libs/GGUFileStructure.swift`,
`libs/audio/llamaaudio/`, `testcases/engines/`, `helper/scripts/model_regression/`, `tools/app-bridge/` (our `lab_*`
shim, links libcommon)

The previous file in this slot described b12978 → b13057; it is in git history at `da9c4486f`.

A large range with a small API surface: every public header change is an addition, no default in
`llama_context_default_params()` or `mtmd_context_params_default()` changed, no `GGML_TYPE_*` id is new to us, and the
session format is unchanged. P7 found **no forced fix** in the bridge or the app. What can change results or memory:

- the BPE pre-tokenizer engine was rewritten, and some patterns were corrected (R1);
- vision / audio embeddings now stay on the GPU, and images decoded by mtmd use Wuffs instead of stb (R2);
- a draft context shares the compute buffers of its target, with a new assert on the free order (R4);
- DFlash2 gained the `dflash.target_feature_tap` key. Our existing draft file has no such key, so it still loads and
  still reads the old feature (R3).

PTQ1_0 is now an upstream type (same id 143 and block layout as ours), but upstream refuses it on Metal; our kernels are
kept and the refusal is removed.

**Found by the P10 regression and fixed in the fork:** upstream #34947 (`e9be3d8f6`) makes the DeepSeek-OCR projector reserve memory
for its widest row of tiles at load. Unlimited-SVG has no tiles (`preproc_max_tiles` 0), so that row was 0 pixels high and the load
aborted. `mtmd_subcontext::warmup_steps()` now skips it for a model without tiles. *Verify after every merge:*
`run_model_tests.py --gguf-only --only Unlimited-SVG`.

---

## New Features

### New Text Model Architectures

| Arch | Model | Commit | Notes |
|---|---|---|---|
| `aion` | Aion Instruct | #34205 `77aef257b3` | 2.3B GGUFs exist |
| `quark` | Quark | #34041 `6a72ead811` | 16-layer hybrid: 12 local layers (SWA 256 + gated short conv), 4 global; 1M-context variants, 150M |
| `clef2` | Clef-2 | #34533 `19e27494b7` | 55.6B; server / large Mac only |
| `nemochonk` | Mistral NemoChonk Nano / Flash | #35028 `80ca635e13` | sparse attention, vision; built-in MTP (#35052 `3ea58b123c`), recurrent rollback (#35206 `67c5ad3dd5`). Nano is 95B-A7B |
| `cohere_asr_v2` | Cohere Transcribe 2.0 / 2.0 nano | #34034 `7bc939427c` | audio encoder in the mmproj + text decoder with cross attention |

Renamed: `kolibri1` → `bienenelfe1` (old GGUFs still load). Converter-only support: Mage-VL, MiniMind (#34536),
minicpm5moe, Relic-Y2K-20B, Nemotron 3.5 Decision 8B, Spark2.5 DSpark.

Changes to architectures we ship:

| Model | Commit | Notes |
|---|---|---|
| qwen35 | `4b6414fa9`, `79513e8fb` | last-layer token crop happens earlier: prefill speed |
| qwen4exp | `b046a8d2d` | Hadamard-folded weights enabled |
| qwen4exp | `d521ac526` | QSA row lists use an internal op Metal does not have; a probe keeps Metal on the mask path |
| qwen4exp | `d820375bd` | direct depthwise PLE conv, BF16 on Metal |
| qwen4exp, deepseek4 | #34462 `77ea610b2` | `n_embd_nextn` separated from `n_embd_out`; MTP rows use `llama_model_n_embd_nextn` |
| qwen2vl | `3b602ce5b` | reads the RMS eps from the file |
| lfm2 | `64812a72b` | keeps logits in embeddings mode |

### Metal
- BF16 op support in more kernels (`5ceda6dfc`), BF16 IM2COL (#34283), TQ1_0 mat-mul (`8f504eec6`), faster k-quant MoE
  mat-vec (`e3f4539a8`), tiled transposed copies (`fae5626b7`).
- Fixes: flash-attention `kv_rows` (`c873d177e`), CONV_TRANSPOSE_1D contiguity (`15a95b76b`), argmax -1 (`666841044`),
  NORM fusion rejected when the result is reused (`a420321aa`), half-open memory ranges (#34985 `b8d32bd4f`, our patch
  absorbed).
- MetalKit is no longer needed by ggml-metal (#34287 `a1798caa4`).

### Shared ggml / llama
- KV cache is recreated when automatic flash attention resolves to off (`8f3abefc7`); `create_memory` moved into the
  model classes (`b8cf501a3`).
- A draft / MTP context shares the compute buffers of its target (`d316259b1`, `c000059b9`): less memory for
  speculation. `LLAMA_SHARE_COMPUTE_BUFFERS=0` turns it off.
- mmap prefetch is skipped when the non-lazy bytes exceed RAM (`cb892788b`); the scheduler grows in place (`2ce91a907`).
- Hardening: divide-by-zero guards when loading a GGUF (`a46f1ce76`, `2335c5adf`, `9bd3b9611`), `pooling_type` validated
  (`03d923fdb`), LoRA with a wrong expert count rejected (`5e13c87f2`), graph-build exceptions caught.
- Vocab: `std::regex` replaced by a dedicated pre-tokenizer engine (`af0cdb0a1`, new `src/llama-vocab-regex.cpp`), then
  pattern corrections (`517de4be6`, `38551e82b`, `f9e6c2572`) and byte fallback for UGM (`518320e0f`).
- Faster grammar sampling (`cbb75a96b`); exact GELU fix on CPU (`a902b6a89`).
- PTQ1_0 core, CPU, loader and quantize support (#29672 `dc93509ad`).

### mtmd / audio
- Image files are decoded by Wuffs, not stb (`442cadfdc`, `902e806a6`): jpg, png, gif, bmp, tga, pnm. WebP is still not
  decoded.
- `mtmd_helper_eval_chunk*` passes embeddings to the language model on the device (#35055 `7e9975545`), through a GPU
  output buffer reserved at warmup; it falls back to host copies with a warning.
- Flash-attention K / V are cast to F16 before the permute (`08c00f2be`); warmup sizes grow slightly for the MiniCPM-V /
  UHD family.
- Very thin images: the long edge is cut to stay under the pixel limit (`15f00d216`: MiniCPM-V, LFM2, Nemotron Omni).
- LFM3 audio: one code table per codebook in generation (`ad4b0a309`).
- Crash fixes: too-short audio returns an error (`ead0e29bd`), very short Qwen3-TTS voice clips (`e13eac106`),
  Chatterbox heap overwrite (`9a0a0c97b`).
- New projectors: Cohere Transcribe 2.0, Reverb TTS (#34638 `10c7501118`), Phonon TTS (#34439 `64bcbc3de5`), Fish Audio
  realtime1-mini (#34738 `6db3c5787f`, audio in / text out), muse-glimmer-1.5 vision and video, MiniCPM-V 4.7.

### Jinja / chat (reach only our `lab_*` TTS / ASR prompts)
- Chat parsers refactored into `common_chat_dialect` (#35332 `12e4ac331`); jinja fixes for the `int` filter, tuples,
  `indent`, `in`, `dictsort` and member numerics.
- Qwen3-ASR (#34309 `50283ac0e2`): the preset gained `assistant_prefix` (`language <Name><asr_text>`) for a known language.
  `lab_asr_inputs` does not read it, so our prompt is unchanged (see Opportunities).

### Third-party / UI / other backends
- Vendor: Wuffs added, stb removed, cpp-httplib 0.71.0, BoringSSL bump. Web UI, server, CUDA, Vulkan, SYCL, HIP, Hexagon,
  OpenVINO and RPC work is not on Apple. CLI tools keep their config in `~/.config/llama` now (#35229); the app is not
  affected.

---

## API Changes

### `include/llama.h`
- **Added:** `llama_context_params.kv_offload_dir` (`const char *`, default `nullptr`, Linux / macOS, experimental). It
  is **mid-struct**, after `moe_cache_cpu_share`; our `n_kv_vram_cells` is still the last field.
- **Added:** `struct llama_model_probe_data`, `llama_model_quantize_params.dkl_probes`, `llama_model_n_embd_nextn()`,
  `llama_model_n_layer_swa()`, `LLAMA_FTYPE_MOSTLY_PTQ1_0 = 143` (was our line).
- Removed / renamed: none.

### `ggml/include/ggml.h`
- `GGML_TYPE_PTQ1_0 = 143`, `COUNT = 144`, ggml ftype 129: now upstream, same values. **Added:**
  `ggml_set_compute_type` / get, `ggml_set_type`.

### `tools/mtmd/mtmd.h`, `mtmd-helper.h` (`clip.h` unchanged)
- **Added:** `mtmd_batch_clear`, `mtmd_batch_transfer_output`, `MTMD_VIDEO_TEMPLATE_MUSE_GLIMMER`,
  `MTMD_GEN_AUDIO_TYPE_REVERB`; helper: video `stored_width` / `stored_height`, `no_pixel_aspect`,
  `audio_resample_sinc`, `mtmd_helper_decode_batch_chunk` and a range callback.

### Behavioural API changes (no signature change)
- `~llama_context` asserts that no child context is alive: free the draft **before** its target (R4).
- The GGUF writer always writes 4 dimensions (#31845 `70c67e1cf`): newly made files have trailing 1s.
- Image token limits: the limit and default-max lines are identical to b13057.
- Target layer ids of a draft must be in `[0, n_layer]` and widths must match, else context creation throws
  (`c0c90515a`); the bridge returns this as an error.

### State Save/Load Behavioral Changes
`LLAMA_SESSION_VERSION` (11) and `LLAMA_STATE_SEQ_VERSION` (4) are unchanged. **No session cache invalidation.**

---

## Speculative decoding (Mac only in the app)

| Commit | Effect |
|---|---|
| #33695 `6d44fea7e` | Reads the optional string key `dflash.target_feature_tap`. `attn_input`: the draft gets the attention input (only qwen4exp exposes it, other targets throw). `layer_input` or **absent**: the previous behaviour (stream mean). Any other value throws. |
| #34791 `e24105dc9` | Converter only: exports the draft vocabulary, pre-tokenizer `qwen4` instead of `qwen35`. No runtime effect. |
| #35371 `58b4833a3` | DFlash2 graph uses views / broadcast instead of copies. No key or tensor change. Upstream says validation is pending. |
| #34340 `f294bd888` | Only DSpark drafts with a Markov context. Our bridge refuses those. |
| #34461 `60322a5cc` | Device pinning of the Qwen4 hyper-connection norm when layers are split over devices. No effect on one GPU. |
| #35226 `eb5ae1050` | The device-embedding check looks at the draft model's own devices. No effect when draft and target are both on Metal; a CPU draft with a GPU target may use host copies. |

`dflash2-Qwen4-35B-A3B-Q8_0.gguf` (header read) has **no** `target_feature_tap` and `pre = qwen35`. By code reading it loads
unchanged, and it keeps receiving the stream mean: the merge alone does not change the feature it reads.
`mtp-Qwen4-35B-A3B-Q4_K_M.gguf` has the shapes the new loader expects and needs no new key.

---

## Risk Assessment: 10 risks (0 high, 5 medium, 5 low)

### MEDIUM: R1 — pre-tokenizer engine and pattern corrections
**Problem:** every BPE model goes through new code. Intended changes: `tekken` (both Ministral 3 rows) now follows Unicode
case for non-ASCII letters; `youtu` (Youtu-LLM, Youtu-VL) and others get digit / script corrections. Tokens for non-ASCII
text can differ from b13057, normally toward the reference tokenizer.
**Verify:** generate and tool-call sweeps vs P1; `ToolCallReplayTests`; tokenize one accented, one Cyrillic and one CJK
sentence with Ministral-3-3B and Youtu-LLM-2B on the old and new `llama-tokenize`, and compare differences with the HF
tokenizer.

### MEDIUM: R2 — vision path: device embeddings, output buffer, Wuffs
**Problem:** embeddings no longer pass through the host. Projectors with batch support reserve an extra GPU buffer of
about `n_embd_mmproj × 4 × 1024` bytes at load. Wuffs is used when the bridge falls back to
`mtmd_helper_bitmap_init_from_file`; jpg pixels may differ slightly.
**Verify:** `GGUFVisionModelTests`, `VideoFrameMtmdTests` on the macOS host vs P1; one page of document OCR on
PaddleOCR-VL-1.8; search the log for the host-fallback warning; read the mmproj compute-buffer lines against P1. Load
memory on iOS needs a device.

### MEDIUM: R3 — DFlash2 graph change, tap unchanged
**Problem:** `58b4833a3` rewrites the DFlash2 graph and upstream had not finished validating it. Separately, our draft
still gets the old feature, so low acceptance from that cause stays.
**Verify:** `TEST_RUNNER_LLAMASPEC_QWEN4=1 ./run_tests.sh LlamaSpecSpeedTests LlamaSpecDecoderTests`, and the `--spec`
probe: acceptance not below P1, output equal to plain greedy decoding.

### MEDIUM: R4 — shared compute buffers and free order
**Problem:** freeing a target while its draft context lives now aborts the app. `LLaMa.swift` closes the spec decoder first
in both paths (`reset_context` 1777 before `llama_free` 1783; `destroy_objects` 2132 before ~2142), so it is safe today.
**Verify:** with MTP and with DFlash2: load, generate, reset, generate, switch model, release; no
`ctx_children.empty()` assert; log shows "sharing the compute buffers of the parent context".

### MEDIUM: R5 — PrismML types stay on the GPU
**Problem:** upstream declines PTQ1_0 on Metal. P3 removed both exclusions; if a later merge brings them back, mat-muls go to
the CPU with no error.
**Verify:** `test-backend-ops -b MTL0 -o MUL_MAT -p "pq2_0|ptq1_0"`, also `MUL_MAT_ID`, `GET_ROWS`, `CPY`, and again with
`GGML_METAL_TENSOR_ENABLE=1`; read the `N/N tests passed` line. Bonsai 1.7B / 4B / 8B generate speed vs P1.

### LOW: L1 — llamaaudio
LFM3 audio TTS uses new code-table indexing; very short clips now return an error. **Verify:**
`LlamaAudioCatalogueRegressionTests LlamaASRTests LlamaASRPromptTests LlamaTTSPromptTests LlamaAudioGenCPUTests
LlamaVoiceCloneRenderTests` vs P1.

### LOW: L2 — Metal kernel changes
MoE mat-vec, transposed copy, BF16 and IM2COL kernels changed; `conv.metal` was merged by hand. **Verify:**
`test-backend-ops -b MTL0 -o IM2COL` and `-o CPY`; generate sweep with one MoE row.

### LOW: L3 — Wuffs link
The framework does not link without `libvendor-wuffs.a`. **Verify:** the xcframework build ends with no undefined `wuffs`
symbol, for each slice.

### LOW: L4 — `create_memory` refactor with our tiered-KV argument
**Verify:** generate sweep covers a hybrid row (LFM3-1.7B), a recurrent-hybrid row (Qwen3.5) and a plain row; session
save / restore on one of them.

### LOW: L5 — log text parsed by `model_regression`
The strings in `speculative.py` / `run_model_tests.py` were checked in the merged source: "exceeds the trained block size",
"adding speculative implementation", "decoded … speed", `n_drafted`, `n_accept`, "eval time" are present. **Verify:** one
regression row and one `--spec` row report non-empty speeds.

---

## Build Script Comparison

| Aspect | Official `build-xcframework.sh` | Our `build-xcframework-ios.sh` |
|---|---|---|
| Wuffs | adds `libvendor-wuffs.a` (#34654 `fc235780d`) | same line added to `combine_static_libraries` (P3) |
| Platforms | iOS, macOS, visionOS, tvOS | iOS, macOS, Mac Catalyst |
| Metal kernels | embedded library | precompiled `default.metallib` + `ggml-tensor.metallib`; no kernel file added or removed upstream |
| MetalKit | no longer needed by ggml-metal | `Package.swift:36` still links it; harmless |

---

## Conflicts and fork patches (P3)

34 conflicted files.

| File | Resolution |
|---|---|
| `CLAUDE.md` | ours kept (upstream deleted it, #34198) |
| `tests/test-backend-ops.cpp` | upstream's deletion (split per op group, #35075); PQ2_0 / PTQ1_0 entries and the Bonsai decode-shape MUL_MAT loops ported to `tests/test-backend-ops/{common.h,common.cpp,gemm.cpp}` |
| `ggml.h`, `ggml-common.h`, `ggml.c`, `include/llama.h`, `ggml-cpu/quants.{c,h}`, `src/llama-quant.cpp`, `tests/test-quantize-fns.cpp`, `gguf-py/gguf/constants.py` | upstream's PTQ1_0 line + our PQ2_0 line |
| `ggml-cpu/arch-fallback.h` | upstream; our `pq2_0` aliases stay, our `ptq1_0` aliases dropped |
| `ggml-metal-common.cpp` | upstream (same half-open check) |
| `kernels/conv.metal` | ours (IM2COL coalescing; #34045 never merged) + `kernel_im2col_flat_bf16` for upstream's BF16 destination |
| `kernels/quantize.h`, `quantize.metal` | upstream's templated q4_0 family + our PQ2_0 |
| `src/llama-kv-cache.{h,cpp}`, `llama-memory-hybrid.{h,cpp}` | both; `n_kv_vram_cells` follows upstream's `mmap_dir, filter_mmap` |
| `src/llama-model.cpp` | upstream's refactor; tiered-KV argument re-added at the plain hybrid and in `create_memory_attn` |
| `src/llama-model-loader.cpp` | both `get_arr` instantiations |
| `tools/mtmd/mtmd-model.cpp` | our Unlimited-SVG block + upstream's throw instead of assert |
| CUDA, 11 files, **not compiled** | `common.cuh` upstream (our traits moved to `quantize-types.cuh`); `convert.cu`, `dequantize.cuh`, `vecdotq.cuh`, `generate_cu_files.py`, `ggml-cuda.cu` both; `mmq-config-{ampere,pascal-dp4a,rdna2}.cuh`, `mmq.cuh` upstream + PQ2_0; `mmvq.cu` PTQ1_0 multi-column arm on upstream's loop |

Changes without a conflict marker (P3 audit, markers `wangqi modified 2026-12-22`):
- PTQ1_0 was defined twice after the auto-merge; our copies are removed (`ggml-common.h`, `ggml.c`, `ggml-quants.{c,h}`,
  `ggml-cpu/{ggml-cpu.c,ops.cpp,quants.c,quants.h}`, `llama-quant.cpp`, `llama-model-loader.cpp`,
  `tools/quantize/quantize.cpp`).
- Upstream's PTQ1_0 exclusions in `ggml-metal-device.m` (`ggml_metal_supports_mul_mat_op`, `GET_ROWS`) are removed.
- `build-xcframework-ios.sh`: `libvendor-wuffs.a`.

Patch inventory:

| Status | Patches |
|---|---|
| Absorbed | PTQ1_0 core / CPU / loader / quantize / gguf-py; Metal half-open ranges |
| Kept | PQ2_0 everywhere (25 Metal kernel names); PTQ1_0 Metal (24), CUDA and Vulkan kernels; tiered KV; IM2COL coalescing; `_sn` decode; conv fold; flash-attention cap; token_type; Raon; deepseekocr; Unlimited-SVG; Hexagon / OpenVINO / SYCL / Vulkan deltas |
| Kept (2026-12-12) | `llama_mlock::lock_range` in `src/llama-mmap.{h,cpp}`, `src/llama-model-loader.cpp`: with mlock, only the non-lazy tensor ranges are wired, not the whole file prefix |
| Not ported | the fork's old `test_fwht_signed`, extra IM2COL / MUL_MAT_HADAMARD cases, its own `test_ssm_conv_state` (upstream has one) |
| Lost | none |

Marker counts: two drops, both explained (`arch-fallback.h` 1 → 0, `ggml-cuda/common.cuh` 1 → 0, moved). Published Bonsai
files (header check): PQ2_0 = type 142 / file_type 141, PTQ1_0 = 143 / 143, compatible.

`prismml/prism` was not triaged in this upgrade.

---

## New models

Sizes from the Hugging Face listings on 2026-12-22; nothing was downloaded or run.

| Model | Size | Note |
|---|---|---|
| Cohere Transcribe 2.0 nano | Q8_0 0.09 GB + mmproj 0.38 GB, Apache-2.0 | small ASR; needs encoder-decoder support in `LlamaAudioASR` |
| Cohere Transcribe 2.0 | Q8_0 0.16 GB + mmproj 2.11 GB, Apache-2.0 | Mac size |
| Aion 1.0 Instruct 2.3B | IQ4_XS 1.35 GB, MIT | iOS-sized chat model |
| Quark 150M 1M | Q8_0 0.26 GB, Apache-2.0 | long-context curiosity, very small |
| MiniMind-3 | 0.07 GB, Apache-2.0 | too small to be useful |
| Reverb TTS | Q8_0 0.35 GB + mmproj 0.65 GB, **CC-BY-NC-4.0** | licence rules it out for the app |
| NemoChonk Nano, Clef-2, Realtime1-Mini-Thinker | 95B-A7B, 55.6B, 34.7B | not for iOS |

## Opportunities (not built)

| Upstream feature | Consumer | Value |
|---|---|---|
| `assistant_prefix` for Qwen3-ASR | `lab_asr_inputs` (`llama-app-bridge.cpp:78`) | a language chosen by the user would be forced; today it is ignored for this model |
| `dflash.target_feature_tap` | DFlash2 draft row | correct feature for the Qwen4 draft; needs a new file |
| `kv_offload_dir` | `LLaMa.swift` context params, Mac | long context on sparse-attention models with less RAM |
| `audio_resample_sinc` | `LLaMa_MModal.swift`, `LlamaAudioGen.swift` helper options | better resampling of audio input |
| `mtmd_batch_transfer_output` | `LLaMa_MModal.swift` | keeps embeddings on the GPU if we stop using the helper |
| Layer id equal to `n_layer` in a draft | `lab_dflash2_check`, `DFlashDraftInfo.fit` | upstream accepts it, we refuse |
| MetalKit not needed | `Package.swift:36` | one framework less |
| Cohere Transcribe 2.0 nano | `libs/audio/llamaaudio/` | small on-device ASR |

## Verification
- P3: conflict markers 0; four targets build with 0 warnings (276/276); all kernels compile (43/43). No model loaded.
- P6 / P7: header diffs, bridge symbols checked against the merged headers, GGUF headers of the DFlash2 and MTP files, log
  strings. Reading only: nothing was built or run.
- Pending: `test-backend-ops`, `test-quantize-fns`, xcframework build, generate / tool-call / vision / audio / speculative
  suites vs P1. iOS load memory (R2) needs a device.

## Action Items
1. **REQUIRED before building:** none in the app or the bridge.
2. **REQUIRED after building:** R5 backend-op tests, since a regression there is silent.
3. **Decide:** the DFlash2 draft file (tap key), after this upgrade.
4. **Recommended:** R1–R4 checks; one iOS device load of a vision row.
