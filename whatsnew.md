# llama.cpp Upgrade: b13605 → b13879 (user version v1.2.0 → v1.3.0)

**Date:** 2026-12-31
**Commits in range:** 265 upstream commits (`de66854b32`, b13605 → `9965d267dd`, b13879), merged onto our `04641370b3`; merge
commit `954d254691`.
**Integration doc:** `helper/docs/llama_cpp.md` (speculative decoding: `helper/docs/llama_speculative.md`, audio:
`helper/docs/llama_audio.md`) ·
**Consumers:** `thirdparty/llamacpp_swift/Sources/`, `ai/AIChatModel.swift`, `libs/GGUFileStructure.swift`,
`libs/audio/llamaaudio/`, `testcases/engines/`, `helper/scripts/model_regression/`, `tools/app-bridge/` (our `lab_*` shim, links
libcommon)

The previous file in this slot described b13057 → b13605; it is in git history at `04641370b3`.

The public API only grows by two context fields, no existing default changes, there is no new `GGML_TYPE_*` and the session format is
the same. P7 found **no forced source fix** in the bridge or the app; the framework and the Swift package must be rebuilt together,
because the new fields are mid-struct. What can change memory or results:

- every context now keeps up to 16 graphs, each with its own scheduler (graph arenas, R1). This is **not** limited to
  speculation: ordinary chat on iPhone uses them too;
- `</s>` ends generation only when the GGUF marks it as a control token (R3);
- Metal mat-mul takes slower, safe kernels for misaligned views, and the flash-attention tuning table was rebuilt (R4);
- the Inkling 2 graph changed, and reading it against our conv fold shows a **wrong-result bug that was already in our
  b13605 build** (R2). It is ours, not upstream's; fixed here by carrying PrismML `e1adb85bea`.

Statements about behaviour come from reading the merged source unless a check is named. No model was run for this document.

---

## New Features

### New Text Model Architectures

| Arch | Model | Commit | Notes |
|---|---|---|---|
| `glm-loop` | GLM-5.4 | #35707 `29bf7a1b23` | text only; over 180 GB even at 1 bit, server only |
| `hy_v4_next_dfly` | DFly2 draft for HY4 Flash | #35929 `f9400339c0`, #36345 `7d9b57b782` | draft model, not a chat model; its target is over 130 GB |

Existing architectures that now cover more models:

| Model | Commit | Notes |
|---|---|---|
| Microsoft BitNet b1.58 2B4T (`bitnet`) | #36177 `b20d25c003` | reads `hidden_act` (relu2); a file without the key keeps the old silu |
| Spark-X2.6 4B / 1.7B (`spark2_5`) | #35863 `2342220a62` | new chat template and the 4B label; the architecture was already there |
| Terminus-1 | #35855 `50589ebd2f` | converter only (pre-tokenizer hash, maps to `spark2_5`) |
| K-EXAONE | #36005 `4855beff56` | MTP speculation; 236B, server only |

### New Vision Models
- **Granite Docling V2** 500M / 2B (#33607 `4a14631660`, new `tools/mtmd/models/granite-docling-v2.cpp`): "part 1", coarse path
  only, no density routing and no MTP.
- **MiniCPM-o 5.5** (#35686 `5b90097e94`): text and vision through the MiniCPM-V 4.6 / 4.7 merger. Q4_K_M is 21 GB.

### Changes to architectures we ship

| Model | Commit | Notes |
|---|---|---|
| Inkling 2 Mini (Mac) | #35255 `cbe12fcefd` | depth mix uses `OUT_PROD` where the backend has it. **Metal has none**, so we get a mat-mul over a transposed copy with a new output layout |
| Gemma 4 | #31793 `54fa06524e` | one extra copy of the per-layer embeddings per graph |
| Granite 4.2 | #35790 `358311e5fe` | skips scales equal to 1.0 |
| LFM2 / LFM3, Ministral 3 | `d560afd9d3`, `6edf887269` | message delimiters in the libcommon chat parsers; the app does not use them |
| Qwen3.5, Qwen4, Inkling 2, Llama | #33975 `fa786e7e98` | can use BF16 activations; opt-in, off for us |

### Metal
- **Misaligned matrix views** (#35659 `0dc1839057`, #36384 `d360e91ee6`): `ggml_metal_tensor_is_aligned()` is checked for both
  mat-mul inputs. A misaligned F32 / F16 / BF16 view now takes the bounds-checked kernel and not the tensor-API or `_4` one. PQ2_0
  and PTQ1_0 go through the same host code.
- Flash attention: BF16 accumulates in F32 (#36385 `456ae7db98`); tuning table rebuilt from logs (#34978 `abbbdd18b3`) with M6 and
  M5 Ultra entries (#36169 `d7c18a85c6`); BF16 tensor kernels are guarded (#35077 `4aec11771d`).
- The tensor metallib builds with a minimum macOS version (#35433 `f72d445ad0`).

### Shared ggml / llama
- **Graph arenas** (#31156 `9965d267dd`): see "What the four big changes mean for us".
- **Context shift with a scaled RoPE** (#36012 `d28954c3cd`): each shift scaled the kept keys once more. The bridge shifts with
  `llama_memory_seq_add`, so long chats on YaRN models gain from the fix.
- After an image, text prefill no longer reallocates buffers on each batch (#36083 `df52187bb1`).
- With `swa_full` the sliding-window cache keeps every cell, also in saved state (#34469 `fb89eb95f8`). macOS uses `swa_full`, iOS
  turns it off.
- `</s>` rule (#36296 `f0eb2c1234`); NFC for EXAONE 4.5 and K-EXAONE (#36256 `70139179e4`).
- CPU: softmax in fewer passes (#26468 `e4b54f391e`); inactive `MUL_MAT_ID` rows are not converted (#35105 `8fac5f1823`); q4_K i8mm
  with fused multiply-add, rounding-level differences (#33543 `0fd7adf8e9`).
- libcommon sampler takes top-k straight from the logits (#32458 `fd36a77cf9`). The app samples with its own `llama_sampler` chain,
  so only libcommon's own samplers (drafting, CLI tools) use it.
- DFlash: draft graphs reserve only the output rows (#33537 `f7415fd02d`); target features are gathered on the target's device
  (#35642 `1d113fe07a`).
- MoE: host RAM tier (#33248 `df263f8d22`) and automatic fit on integrated GPUs (#36149 `09bbb6aea6`); off unless configured.

### mtmd / audio
- Images of different shapes are not batched (#35838 `f48be4fe73`); decoded images over 64 Mi pixels are refused by the file helper
  (#35120 `10bca5f406`).
- pixtral im2col view has real strides (#35525 `2f0d9de96d`); direct depthwise conv in mobilenetv5 (#36115) and yasa2 (#36261).
- Pocket-TTS family: long text also splits at CJK, Devanagari and Arabic sentence ends, and oversized sentences at commas
  (#35380 `8d72c26b8e`). We ship Pocket TTS.

### Jinja / chat (reach only the `lab_*` TTS / ASR prompts and the `--jinja` regression probes)
The app renders templates with its own `ChatTemplate.swift`. Upstream fixed `sort` (several attributes, case), `join`, `indent`,
`slice`, `default()`, `selectattr` indices, dotted attribute paths and `float`, and added `loop.changed`, `str.isalnum`, `replace` with
a count and the `le` test.

### Third-party / other backends
cpp-httplib 0.73.0 (`25dc007380`, `850262008c`). CUDA, HIP, HGGC, Vulkan, SYCL, OpenCL, WebGPU, OpenVINO, Hexagon, HRX, server and web UI
work is not on Apple.

---

## What the four big changes mean for us

### Graph arenas (#31156)
- `process_ubatch` keeps the graph of each recent topology, at most 16. A batch smaller than `n_ubatch` gets its own scheduler. The
  topology includes the token count, so **each different prompt-tail length of a normal chat makes a new arena**: after about 15
  turns a context holds 16. Full batches stay on the main scheduler.
- GPU compute buffers are shared, so Metal memory does not multiply. Host memory does. From the code, each arena scheduler writes
  about 2 MB per 1,000 graph nodes (`ggml_backend_sched_set_graph_size` clears four arrays of 61 ints per node for twice the node
  count), and the graph and allocator records add roughly 1 MB. That is up to about 45 MB per 1,000 nodes with 16 arenas, plus roughly
  0.6 GB of address space that is reserved but not touched. **Estimate, not measured.**
- Speculation is off on iOS (`LLaMa.swift` `resolvedSpecMode`), so on iPhone the cost is real and the gain is small: one graph rebuild
  saved after each prompt. On the Mac, drafting alternates batch shapes and is the case the change was made for.
- The bridge needs nothing to work. The only switch is the environment variable `LLAMA_GRAPH_ARENAS_DISABLE=1`, read when a context is
  created. No public API exists.

### `</s>` as end of generation (#36296)
Before, any token spelled `</s>` ended generation. Now it must have the control attribute. The three special cases for Gemma 4, PLaMo and
Beam are gone. Token types read from the GGUF headers of all 46 catalogue files:

| Type in the file | Catalogue rows | Effect |
|---|---|---|
| normal (1) | Bonsai-8B-Q1, Ternary-Bonsai 1.7B / 4B / 8B, Jan-v1-4B, OpenReasoning-Nemotron-1.5B, dots.ocr | **changed**: writing the HTML strike-through end tag no longer stops the answer. Each has its own separate EOS token |
| normal (1) | Gemma 4 E2B / E4B, Huihui4-8B | no change, the old special case did the same |
| control (3) | ERNIE-4.5, both Ministral 3, Nanbeige4.2, PaddleOCR-VL 1.6 / 1.8, Granite 4.2, MiniCPM5 1B / 2B | no change, still ends generation |
| no such token | all others | no change |

Audio files: Qwen3-ASR (both), Qwen3-TTS and VibeVoice-ASR are type 1 with their own EOS; the others are unaffected.

### BF16 activations (`type_act`, `--act-type bf16`)
Default F32 and we do not set it: no change. If requested, it applies only to `llama`, `qwen35`, `qwen35moe`, `qwen4exp`, `inkling2` and
`inkling2_loop`, with all layers and the KV cache on the GPU and no LoRA; otherwise the context logs the reason and uses F32.

### mtmd batching and image bounds
- Batching: the app calls `mtmd_helper_eval_chunks`, one chunk at a time, and never `mtmd_batch_*`. No change.
- 64 Mi pixel limit (67,108,864): it is in the file helper only. The app decodes photos with UIImage / NSImage and calls
  `mtmd_bitmap_init`, which has no limit. Only an image the system cannot decode reaches the helper and could be refused.
- Token limits (`image_max_tokens`) and `mtmd_context_params` defaults are unchanged.

---

## API Changes

### `include/llama.h`
- **Added:** `llama_context_params.type_act` (after `type_v`, default `GGML_TYPE_F32`) and `moe_cache_host_size` (after
  `moe_cache_cpu_share`, default 0). Both are **mid-struct**; `n_kv_vram_cells` is still last. All our callers start from
  `llama_context_default_params()`.
- Removed / renamed: none.

### `ggml/include/ggml.h`, `gguf.h`, `mtmd.h`, `mtmd-helper.h`
- Unchanged. `GGML_TYPE_COUNT` stays 144, `GGUF_VERSION` 3; `GGUFTypeParityTests` needs no new case.

### State Save/Load Behavioral Changes
`LLAMA_SESSION_VERSION` (11) and `LLAMA_STATE_SEQ_VERSION` (4) are unchanged: **no session cache invalidation.** On macOS a saved state of
a sliding-window model (Gemma) now holds every cell, so the file can be larger.

---

## Risk Assessment: 8 risks (1 high, 3 medium, 4 low)

### HIGH: R1 — host memory of graph arenas on iPhone
**Problem:** up to 16 schedulers per context, in normal chat, close to the memory limit with a 4B model.
**Verify:** on an iPhone, load Qwen3.5-4B and Gemma 4 E4B, send 20 messages of different lengths, and compare the app's memory footprint
after turn 1 and turn 20; repeat with `LLAMA_GRAPH_ARENAS_DISABLE=1`. On the Mac the same A/B with `footprint <pid>` gives the size
without a device.
**Status:** needs a device. Possible mitigation: one `setenv` on iOS before the context is created.

### MEDIUM: R2 — Inkling 2 Mini: our conv fold and the new depth mix
**Problem:** two separate points. (a) Our Metal fold (`ggml_metal_conv_fold_detect`, PrismML `ad472a42c`) skips the CONCAT of a width-4 conv
window and stops looking for readers once it has found the state copy and the SSM_CONV. Inkling 2 reads the window again afterwards, for its
input-dependent taps, in the full-attention layers (blocks 5, 11, 17, 23 of our file), so single-token decoding would read unwritten memory.
The shapes match in the GGUF header (`shortconv.l_cache` 4, F32 conv weights). This is already in b13605, so **a comparison with the P1
baseline cannot show it**. (b) The depth mix has a new layout on the mat-mul path.
**Verify:** `test-backend-ops -b MTL0 -o SHORT_CONV` (the cases with H=8), then the same with `GGML_METAL_CONV_FOLD=0`; generate greedily
with Inkling-2-Mini with and without the variable and compare the text.
**Status:** confirmed and fixed. `SHORT_CONV` failed 2 of 82 cases (C=1024, H=8, one token) with the fold on, 0 with it off; after carrying
PrismML `e1adb85bea` it passes 82/82, with the tensor API off and on. One greedy Inkling 2 Mini prompt (96 tokens) was identical with the fold
on and off before the fix, so no visible effect on real output is proven.

### MEDIUM: R3 — end of generation with `</s>`
**Problem:** the seven rows above no longer stop at that token. A model that used it as a real end would run on and show it.
**Verify:** generate and tool-call sweeps vs P1 for those rows: no longer outputs, no visible `</s>`; `ToolCallReplayTests`; the dots.ocr
page probe.

### MEDIUM: R4 — Metal alignment checks, tuning table and our kernels
**Problem:** kernel choice changes for misaligned views and for flash attention on every chip; upstream's Metal exclusions for PTQ1_0 would
move the type to the CPU without an error if they came back (P3: they did not).
**Verify:** `test-backend-ops -b MTL0 -o MUL_MAT -p 'pq2_0|ptq1_0'`, `-o MUL_MAT_ID`, `-o GET_ROWS`, `-o CPY`, `-o FLASH_ATTN_EXT`, each also
with `GGML_METAL_TENSOR_ENABLE=1`; read the `N/N tests passed` line. Generate speed of Bonsai and Qwen3.5-4B vs P1.

### LOW: L1 — speculative decoding on the Mac
Arenas, the smaller draft reserve and the target feature gather all touch it. **Verify:** the `--spec` probe on Qwen3.5-4B and
`testcases/engines/local/run_llamaspec_live_test.sh --qwen4`: acceptance and speed not below P1, output equal to plain greedy decoding.

### LOW: L2 — Mac Gemma state with `swa_full`
**Verify:** on macOS save and restore a Gemma 4 E2B chat longer than its window, then continue it.

### LOW: L3 — Pocket TTS sentence splitting
**Verify:** `run_llama_audio_tests.py` vs P1, plus one long English paragraph with a sentence over the chunk limit.

### LOW: L4 — stale binaries
An app or package object built against the old header reads wrong context fields. **Verify:** clean build of `llamacpp_swift` after the new
xcframework; the load log shows the expected `n_ctx`, KV type and flash attention.

---

## Build Script Comparison

| Aspect | Official `build-xcframework.sh` | Our `build-xcframework-ios.sh` |
|---|---|---|
| Change in this range | none | none needed |
| Static libraries | no new `vendor::` library | same list |
| Platforms | iOS, macOS, visionOS, tvOS | iOS, macOS, Mac Catalyst |
| Metal kernels | embedded library | precompiled `default.metallib` + `ggml-tensor.metallib`; no kernel file added or removed |

New sources (`hy-v4-next-dfly.cpp`, `granite-docling-v2.cpp`) come in through upstream's CMake files.

---

## Conflicts and fork patches (P3)

5 conflicted files.

| File | Resolution |
|---|---|
| `common/arg.cpp` | both: our `--kv-vram-cells`, then upstream's `--act-type` |
| `common/common.cpp` | both: `n_kv_vram_cells`, `moe_cache_host_size` |
| `ggml/src/ggml-metal/CMakeLists.txt` | upstream's `METAL_OS_MIN` / `-mtargetos` rework (`f72d445ad0`) + our `GGML_METAL_LIB_TARGETOS` condition (without it the macOS metallib targets the SDK's OS) and our `GGML_METAL_LIB_BF16` block |
| `ggml-cuda/mmvq.cu`, **not compiled** | upstream + `CASE(PQ2_0)`, `CASE(PTQ1_0)` + the PTQ1_0 multi-column arm on upstream's new loop |
| `ggml-cuda/vecdotq.cuh`, **not compiled** | upstream; the `VDR_*_MMVQ` defines are config rows now; `VDR_PQ2_0_Q8_1_MMQ` and our three vec_dot functions kept |

Changes without a conflict marker (20 CUDA files, **not compiled**, markers `wangqi modified 2026-12-31`): `mmvq-config.cuh` has PQ2_0 and
PTQ1_0 in `get_vec_dot()`, and 19 `mmvq-config-<arch>.cuh` files have rows copied from Q2_0. Without rows the types lose the CUDA mat-vec path
silently.

Patch inventory:

| Status | Patches |
|---|---|
| Absorbed | none as a whole. The `-mmacosx-version-min` clash that our CMake comment described is fixed upstream; only our condition stays |
| Kept | PQ2_0 everywhere (25 of 25 Metal kernel names found in the built metallibs); PTQ1_0 Metal and CUDA kernels; tiered KV; IM2COL coalescing; `_sn` decode; conv fold (R2); `llama_mlock::lock_range`; token_type; Raon; deepseekocr; the Unlimited-SVG warmup guard; CPU variants; the per-request MTP draft limit (`c83b00fb3e`) |
| Moved | the CUDA mat-vec config only |
| Lost | none: the added and removed lines of the fork delta are identical for every fork file except the three resolved by hand |

Marker counts equal the old ones except `mmvq.cu` 1 → 2 (the new CASE lines).

### PrismML triage
63 non-merge commits in `38ae4abd3..prismml/prism` outside upstream; the branch head is `92e6ee6e9`. Nothing was picked. **One commit fixes
correctness of something we ship: `e1adb85bea`** (R2). Details in `prismml_merge.md`, "The b13879 merge".

---

## New models

Sizes from the Hugging Face listings on 2026-12-31; nothing was downloaded or run.

| Model | Size | Note |
|---|---|---|
| Granite Docling V2 500M | Q8_0 0.42 GB + mmproj 0.35 GB, Apache-2.0 | iOS-sized document OCR; best candidate. Community GGUF `MohammadAminDHM/granite-docling-v2-500m-llama.cpp` |
| Granite Docling V2 2B | Q4_K_M 1.11 GB + mmproj 0.96 GB, Apache-2.0 | iOS-sized; `MohammadAminDHM/granite-docling-v2-2b-llama.cpp` |
| Spark-X2.6 1.7B / 4B | Q4_K_M 1.77 / 3.54 GB, Apache-2.0 | iOS-sized chat; `XHToken/Spark-X2.6-1.7B-GGUF`, `-4B-GGUF` |
| BitNet b1.58 2B4T | TQ2_0 0.90 GB, MIT | iOS-sized. The official `i2_s` file is for bitnet.cpp; needs a converted file, and TQ2_0 is not on Metal here |
| Terminus-1 | Q4_K_M 1.30 GB, other licence | read the licence first |
| MiniCPM-o 5.5, GLM-5.4, Hy4.1 flash, K-EXAONE | 21 GB and far larger | over our limits |

Docling files made from early versions of the upstream pull request are rejected by the loader ("v6" files): check the file before mirroring.

## Opportunities (not built)

| Upstream feature | Consumer | Value |
|---|---|---|
| `type_act = BF16` | `LLaMa.swift` context params, Qwen3.5 / Qwen4 / Inkling rows | less memory traffic on chips with BF16; needs a quality and speed check |
| `LLAMA_GRAPH_ARENAS_DISABLE` on iOS | `LLaMa.swift`, `LlamaAudioGen.swift` | gives back host memory (R1) |
| `moe_cache_size` + `moe_cache_host_size` | Mac MoE rows | MoE models larger than RAM |
| Granite Docling V2 | document scanner, OCR rows | structured document OCR in a small model |
| `dflash.target_feature_tap` (from b13605) | DFlash2 draft row | still open |

## Regression results (2027-01-01, against the baseline at 04641370b3)

| Mode | Baseline | This version |
|---|---|---|
| Generate, iOS catalogue | 55 / 0 / 0 | 55 / 0 / 0 |
| Tool call, iOS catalogue | 30 / 0 / 12 | 31 / 0 / 11 |
| Generate, Mac catalogue | 43 / 0 / 0 | 43 / 0 / 0 |
| Tool call, Mac catalogue | 33 / 0 / 10 | 34 / 0 / 9 |
| Speculative, llama audio | 2 / 0 / 0, 10 / 0 / 0 | same |
| Mac real-model suites | 18 passed, 1 skipped (Youtu-VL has no mmproj) | same |

Passed / failed / skipped. Not measured: host memory of graph arenas on an iPhone (R1).

## Verification
- P3: 0 conflict markers; llama-completion, llama-quantize, llama-speculative-simple, llama-app-bridge, test-spec-bridge, test-backend-ops,
  test-quantize-fns and all Metal kernels build with 0 errors; iOS 18 syntax-only compile of four files passes. Nothing was run.
- P6 / P7: header diffs, defaults, log strings, GGUF headers. Reading only.
- Pending: the R1–R4 checks, `test-quantize-fns`, xcframework build, generate / tool-call / vision / audio / speculative suites vs P1. iOS
  memory (R1) needs a device.

## Action Items
1. **REQUIRED before building:** none in the bridge or the app.
2. **REQUIRED when building:** rebuild `llamacpp_swift` and the app cleanly against the new xcframework (L4).
3. **REQUIRED after building:** R4 backend-op tests, and `SHORT_CONV` (R2).
4. **Decide:** turn graph arenas off on iOS (R1), after a measurement on an iPhone. (R2 is done: `e1adb85bea` is carried.)
