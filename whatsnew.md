# llama.cpp Upgrade: b12978 → b13057 (user version stays v1.1.1)

**Date:** 2026-12-07
**Commits in range:** 106 upstream commits (`c59af87cb`, b12978 → upstream `aa16847d7`, b13057), merged onto our
`984bc8d86` (fork master, "v1.1.1 (b12978)"). No new upstream release tag: the user version stays **v1.1.1**, only
the build number moves.
**Integration doc:** `helper/docs/llama_cpp.md` (speculative decoding: `helper/docs/llama_speculative.md`, audio:
`helper/docs/llama_audio.md`) ·
**Consumers:** `thirdparty/llamacpp_swift/Sources/`, `ai/AIChatModel.swift`, `ai/AIChatModelBase.swift`,
`libs/GGUFileStructure.swift`, `ai/tool/parser/`, `libs/audio/llamaaudio/`, `tools/app-bridge/` (our `lab_*` shim,
links libcommon)

The previous file in this slot described b12816 → b12978; it is in git history at `984bc8d86`.

A maintenance range: no new text architecture, no public API change (one doc comment in `llama.h`), no new
`GGML_TYPE_*` id, no session-format change, two conflicts (both PrismML, resolved in P3). Nothing in the engine is
a build break for the bridge or the app (P7: **no forced fix**). The change **users can notice** is in mtmd
(`489b7443e`, "enforce no_realloc"): every vision projector now has a **default image-token cap** and the warmup
reserves the encoder compute buffer at that cap, so large images are downscaled more for Gemma 4 (1120 → 280 tokens),
Qwen-VL / LFM3-VL (→ 46×46) and PaddleOCR-VL / Youtu-VL (→ 2116 merged tokens), and the mmproj load reserves more
memory for models whose old warmup was small (R1). The same commit sizes the **audio** warmups to the longest
reference / chunk and makes the LFM3 audio encoder run in pieces (R2).

---

## New Features

### New Text Model Architectures
None. No `src/models/*.cpp` was added. Changes to existing architectures:

| Model | PR | Notes |
|-------|-----|-------|
| qwen4exp (Qwen4-35B-A3B) | #33778 `0a069810e`, #33702 `a105b1924` | MTP `nextn.hnorm` is now one RMSNorm over the whole `hc*n_embd` residual (was per hc stream), `eh_proj` one matmul over all streams × tokens. Target output unchanged; draft acceptance improves. Our separate head `mtp-Qwen4-35B-A3B-Q4_K_M.gguf` stores `blk.40.nextn.hnorm.weight` as `[8192]` (= 4 × 2048, read with gguf-py in P6) → loads with the new `{hc_dim}` shape, **no re-conversion**. |
| qwen4exp | #33786 `db7654fe6` | control vectors applied (`build_cvec`). We do not use control vectors. |
| qwen35 / qwen35moe | #29143 `04b24aa53` | optional `d2t` draft-vocabulary trim for the MTP head (smaller LM head, logits scattered back to full vocab). Only with a `d2t` tensor in the GGUF; our `qwen3.5-4b-mtp` row has none → no change. |
| spark2-5, k2-horizon, muse-spark, muse-glimmer, ricursive | #33734 `3bf411934` | last-layer token crop before gate / `o_proj` (prefill speed). Not in our catalogue. |
| qwen (Qwen 1), exaone | #33693 `15dd330d5` | `layernorm_rms_eps` falls back to `layernorm_eps` when missing. Load-only; no catalogue row. |
| command-r, cohere2 | #33896 `5bc3f57a4` | untied `lm_head`. All > 4B. |
| grovemoe | #33071 `321f8bba0` | adjugate-expert routing fix. > 4B. |
| Gemma 4 assistant | #33659 `4066b9d40` | `-sm tensor` head placement only (multi-device); no effect on Apple. |

### Metal
- Native **F8_E4M3** (#33533 `a0292428f`, #33999 `5c28615b8`): dequant + MUL_MAT / MUL_MAT_ID / GET_ROWS / CPY / ADD /
  FLASH_ATTN_EXT, new `fa_f8_e4m3.metal` / `fa_vec_f8_e4m3.metal`; lightning indexer F8 (#33911), sparse FA for F8 KV
  (#33990 `c0bdc415b`, #34025 `553923ee5`). F8 is a software dequant (no hardware fp8), so it compiles into the
  precompiled metallib for every slice.
- FA memory / correctness: F16 dequant scratch no longer reserved for **non-quantized KV** (#33915 `05446fd8b`) —
  smaller compute buffer for our default F16 KV; scratch skipped on the sparse path (#33978 `d0be57c5e`); kv_rows
  buffer sizing with `ggml_row_size` for quantized KV (#33887 `c8abb2d84`); bf16 K/V and partial-chunk fixes on the
  kv_rows (sparse attention) path (#33608 `a4e5552db`). The kv_rows path serves the DSV4-style sparse indexer only.
- Direct `mul_mm` tensor path for F16/BF16 src0 (#33917 `64655fba1`, tensor-API devices). P3 checked the PrismML
  instantiations in `mul_mm_tensor.metal` survive.
- Removed unused `FA_TYPES` macros (#33895).

### Shared ggml / llama
- `llama_decode` returns **-1** instead of aborting when a batch exceeds `n_batch` (or `n_ubatch` for non-causal)
  (#30523 `d293b7dad`). A causal context caps `n_batch` at `n_ctx`, so an app that asked for `n_batch > n_ctx` and sent
  a full chunk used to crash.
- Scheduler: an in-place op is placed on a backend that can write its view source (#33716 `4f4b5b261`, new
  `GGML_ASSERT` if none can); allocator reuses view parents in place again (#34030 `866dc60a3`, changes which Metal
  fusions fire on some MoE reductions); zero-size async reads skipped (#33709); models stop using explicit
  `_inplace` ops (#33721 `e86f02bcd`).
- Vocab: `llama_detokenize` accumulates in 64-bit and returns `INT32_MIN` on overflow (#33802 `dd3417bdc`).
- MoE expert cache: pipelined direct-I/O uploads, host pinning (#33698, #33612, #33966). Server / desktop only.
- CPU: f8_e4m3 split into generic + arch-specific (x86 SIMD), SVE `gemv_q5_K_8x8`, s390x kernels.

### mtmd / audio (reaches `libs/audio/llamaaudio/` and `LLaMa_MModal.swift`)
- **"enforce no_realloc"** (#33377 `489b7443e`): `set_warmup_n_tokens` replaced by `set_default_max_tokens` /
  `set_default_max_patches` (cap = 46×46×4 encoder patches). The default image max is lowered unless the caller sets
  `image_max_tokens`; the warmup reserves exactly that max, so no image needs a bigger buffer than the warmup. Zero
  padding / `img_break` rows built without uninitialised tensors (NaN fix). Aborting on a realloc happens only with
  `GGML_SCHED_NO_REALLOC` (CMake option, OFF in our script).
- Audio warmups sized to the real maximum: Parakeet / LFM2A / D1Omni chunk 30 s (LFM2A was 1 s, its preprocessor now
  normalises each 30 s chunk separately), Zonos3 60 s reference, PocketTTS / VoxCPM2 / Fish-S2 30 s, Chatterbox 10 s,
  Muse-Spark receptive field. `mtmd_audio_log_mel_reserve` at warmup.
- Generation paths split into fixed-size passes: VoxCPM2 rows of 64, Yue2 projections 512 rows / VAE 160 rows,
  Soprano windows; new per-call limits (tiny_voca 512 tokens, Yue2 VAE, Music3 200-frame window) return an error
  instead of reallocating.
- LFM3 audio encoder (`lfm3a.cpp`) encodes long clips in pieces through the streaming state (`encode_pieces`).

### Jinja / chat (upstream `common/jinja` + `common/chat`, used only by our `lab_*` TTS / ASR prompts)
- `{{ x }}` writes floats like Python `str()` (#33820 `ad10e73c0`); `value_compare` honours the operator for every
  value pair (#33884 `b3dceabe7`).
- Media marked with a jinja bitmask (#33555 `8b8de44c2`): `common_chat_prompt_part.is_input` → `mark` + `is_input()`,
  new `media_marker`. The shim uses none of these members (P3).
- qwen3-coder parser: named `tool_choice`, empty string parameter (#33701, #33772). Server-side only; our tool-call
  parsers are Swift (`ai/tool/parser/`).

### Third-party / UI / other backends
- `vendor/cpp-httplib` 0.70.0 (#33829) — not linked into our framework (see Build Script Comparison).
- Large web-UI churn (`ui/`), CUDA / Vulkan / SYCL / HIP / Hexagon / OpenVINO / RPC work: not on Apple.

---

## API Changes

### `include/llama.h`
- **Changed (doc only)**: `llama_detokenize` documents `INT32_MIN` on overflow. The bridge never calls
  `llama_detokenize` (it uses `llama_token_to_piece`, unchanged); no impact.

### `ggml/include/ggml.h`, `ggml/include/gguf.h`, `tools/mtmd/mtmd.h`, `tools/mtmd/mtmd-helper.h`, `tools/mtmd/clip.h`
- **Unchanged.** No new `GGML_TYPE_*` (F8_E4M3 43, PQ2_0 142, PTQ1_0 143, COUNT 144 — all already in
  `libs/GGUFileStructure.swift`), no ftype change.

### Behavioural API changes (no signature change)
- `llama_decode`: -1 for an oversized batch instead of abort (see Risk L1).
- `mtmd_init_from_file`: default `image_max_tokens` (-1 = "from metadata") now resolves to the new caps (Risk R1).
- `common/chat.h` (libcommon, linked by the shim): `common_chat_prompt_part` members changed; shim unaffected (P3).

### State Save/Load Behavioral Changes
- `LLAMA_SESSION_VERSION` / `LLAMA_STATE_SEQ_VERSION` unchanged; `llama-kv-cache.cpp`, the recurrent memory and the
  state code in `llama-context.cpp` are untouched in the range. **No session cache invalidation.**

---

## Risk Assessment — 8 risks (0 high, 2 medium, 6 low)

### MEDIUM: R1 — vision image-token caps and warmup reserve (`489b7443e`)
**Problem:** with `image_max_tokens` left at -1 (our `LLaMa_MModal.swift` does not set it), the new defaults apply:
Gemma 4 V (E2B / E4B rows) max 1120 → **280** tokens; Qwen2/2.5/3-VL, LFM3-VL, GLM4V… → 46×46 = 2116; PaddleOCR-VL
(merge 2) max from metadata → **2116**, warmup 784 → 2116 tokens; Youtu-VL max 62 500 → **2116**, warmup 256 → 2116.
Large images (documents, screenshots) get fewer tokens — OCR on dense pages may lose detail — and the mmproj load
reserves the larger encoder compute buffer up front (iOS memory at load goes up for PaddleOCR-VL / Youtu-VL; peak memory
for a large image goes *down*, as it can no longer realloc past the cap).
**Verify:** `GGUFVisionModelTests` + `VideoFrameMtmdTests` on the macOS test host (adapter P10 command) vs P1; read the
`mtmd` / `clip` "compute buffer size" log lines for LFM3-VL-2B, PaddleOCR-VL-1.6, Gemma-4-E2B mmproj against the P1 log;
one document-OCR prompt on PaddleOCR-VL compared with P1. **Status:** needs P10. **Decision:** open question 1.

### MEDIUM: R2 — llamaaudio preprocessing / warmup sizes (`489b7443e`)
**Problem:** shipped rows are zonos3-mini, pocket-tts-english, qwen3-asr 0.6b/1.7b, granite-speech-4.1-2b-plus,
lfm3-audio-2b asr/tts (iOS + Mac), qwen3-tts-1.7b-base, vibevoice-asr (Mac). Warmup now reserves the longest reference
(Zonos3 60 s fbank, PocketTTS 30 s) → more memory at load; LFM3 audio encodes long clips in pieces (stated
equivalent: "a zero state gives the same result as encoding the whole clip"); the conformer preprocessor (LFM2A /
D1Omni, not shipped) now chunks at 30 s.
**Verify:** `./run_tests.sh LlamaAudioCatalogueRegressionTests LlamaASRTests LlamaASRPromptTests LlamaTTSPromptTests
LlamaAudioGenCPUTests LlamaVoiceCloneRenderTests` (macOS host), compare transcripts / WAV checks with P1; iOS memory at
load of zonos3-mini on a device (`LlamaTTSDeviceRenderTests`) if available. **Status:** needs P10.

### LOW: L1 — `llama_decode` returns -1 instead of aborting (`d293b7dad`)
Every bridge caller already checks the status: `LLaMa.decodeChunk` treats `< 0` as fatal (`lastDecodeError`, returns
false), warmup / bench log `rc != 0`, `spm_llama_decode` returns it, `LlamaAudioASR` / `mtmd_helper_eval_chunks` check
their result, the shim's `lab_spec_step` logs `rc` and fails. Nothing caught or relied on the abort. The one path that
could hit it: `LLaMa.batchSize = max(64, sampleParams.n_batch)` while llama caps `n_batch` at `n_ctx` — a context smaller
than `n_batch` (or `n_batch < 64`) now fails the turn with an error instead of crashing. **Verify:** regression sweeps.

### LOW: L2 — Qwen4 MTP head numerics (`0a069810e`, `a105b1924`)
Head GGUF shape checked (`hnorm [8192]`), loads. Draft logits change (acceptance should rise), target output unchanged.
**Verify:** `TEST_RUNNER_LLAMASPEC_QWEN4=1 ./run_tests.sh LlamaSpecSpeedTests LlamaSpecDecoderTests` (Mac, weights on
`/Volumes/ssd2t`), or the `--spec` probe; acceptance ≥ the 2026-12-07 record (0.963 n1).

### LOW: L3 — Metal FA scratch / F8 kernels / direct mul_mm
`05446fd8b` drops the F16-dequant scratch for non-quantized KV (our F16 default) — less memory, same kernel; the
F8 kernels grow `default.metallib`. **Verify:** regression generate sweep vs P1; `test-backend-ops -o FLASH_ATTN_EXT`
on a Mac build; metallib size in the P5 log.

### LOW: L4 — scheduler in-place placement + allocator view reuse (`4f4b5b261`, `866dc60a3`)
New `GGML_ASSERT(*cur_backend_id != -1)` fires only if no backend can write a view source; on Apple Silicon Metal
buffers are shared (host) so CPU can always write. Fusion changes on MoE reductions. **Verify:** regression on a MoE
row and a PrismML (Bonsai PQ2_0 / PTQ1_0) row — PTQ1_0 CPY falls back to CPU.

### LOW: L5 — detokenize overflow (`dd3417bdc`)
Bridge uses `llama_token_to_piece` only (unchanged). No action.

### LOW: L6 — jinja float / compare fixes (`ad10e73c0`, `b3dceabe7`)
Reach only the `lab_*` TTS / ASR prompts (the chat path renders with swift-jinja). ASR audio length is formatted in C
(`%.2f`), not by jinja. **Verify:** `LlamaTTSPromptTests`, `LlamaASRPromptTests` goldens.

---

## Build Script Comparison

| Aspect | Official `build-xcframework.sh` | Our `build-xcframework-ios.sh` |
|--------|--------------------------------|-------------------------------|
| Platforms | iOS, macOS, visionOS, tvOS | iOS, macOS, Mac Catalyst only |
| Metal kernels | embedded library | precompiled `default.metallib` (+ `ggml-tensor.metallib`) from `METALLIB_KERNEL_SOURCES`; the two new `fa_f8_e4m3.metal` / `fa_vec_f8_e4m3.metal` entries are picked up by the list, no script change |
| cpp-httplib | n/a | 0.70.0 bump irrelevant: `common` links it PRIVATE for `download.cpp`; our dylib force-loads only `combined.a` and links libcommon with `-dead_strip`, the shim references no download / httplib object (the optional `libcpp-httplib.a` adds no symbol) |
| Upstream CMake drift | `GGML_SYCL_XMX_EMULATION` (SYCL, OFF) | n/a on Apple |

`build-xcframework.sh` is unchanged upstream; root / `ggml` / `src` / `tools/mtmd` / `common` CMake changes are the
two kernel entries and the SYCL option only. **No structural changes.** After P5: `nm -gU` on the framework binary
should show no `httplib` symbol.

---

## Conflicts and fork patches (P3)

| File | Resolution |
|---|---|
| `ggml/src/ggml-cpu/arch-fallback.h` | union: our `ptq1_0` / `q1_0` / `pq2_0` aliases + upstream's `f8_e4m3_f32` aliases (ARM, s390x); x86 gets upstream's real `ggml_vec_dot_f8_e4m3_f32` |
| `ggml/src/ggml-metal/ggml-metal-device.m` | upstream's `ggml_metal_supports_cpy_type()` + `GGML_OP_SET`; PrismML CPY rules ported into the helper (F32→PQ2_0 yes, F32→PTQ1_0 no / CPU, PQ2_0/PTQ1_0→F32/F16 yes); 2 new `wangqi modified 2026-12-07` markers |

Patch inventory: `wangqi modified` counts equal OLD vs NEW in all 32 files except `ggml-metal-device.m` 0 → 2; root
`CMakeLists.txt` 2 = 2, `build-xcframework-ios.sh` 22 = 22. Type ids intact. Shadowing checks (`mul_mm_tensor.metal`
vs `64655fba1`, `deepseekocr.cpp` vs `489b7443e`, Raon-1-mini steering): no change needed. Nothing absorbed or
restored.

## PrismML triage (`prismml/prism` 9470eb93d → e72db8db9, 71 new; none picked)
~42 CUDA / Vulkan / Hexagon / SYCL / CI / syncs not ours. Metal decode picks (afd94dc76 PQ2_0 mat-vec, 1bea4d8d3
PTQ1_0, 3ec9743a4 + 2e7d73614 ADD+RMS_NORM+FWHT, ad472a42c / fb8481d33 SSM_CONV, e4ec485b6 memory-range check) are
a **separate task** (decided). qwen35 MTP assert fixes 96dd29738 / c9f31bb2f not applicable. PQ1_0 / PQ2_0M still not
carried.

---

## New models
None within target (≤ 4B text): the range adds no architecture. Command-R / Cohere2 / GroveMoE fixes are > 4B.

## Opportunities (not built)

| Upstream feature | Consumer that would use it | Value |
|---|---|---|
| F8_E4M3 KV cache on Metal (native FA kernels, `a0292428f`) | `LLaMa.ggmlType(from:)` + the `kv_cache_type_k/v` option lists in `ModelDetailLocalForSettingsView.swift` | half the KV memory of F16 with less loss than q8_0 on some models; needs a quality check |
| `mtmd_context_params.image_max_tokens` | `LLaMa_MModal.swift` (set per catalogue row, e.g. PaddleOCR-VL documents) | restore detail where R1's cap hurts, or lower it on iOS to cut memory |
| qwen35 `d2t` draft-vocab trim (`04b24aa53`) | Qwen3.5 MTP rows (`qwen3.5-4b-mtp`) | smaller MTP LM head = faster drafting, needs a re-converted head |
| `llama_decode` -1 on oversized batch | `LLaMa.decodeChunk` could size chunks by `llama_n_batch(context)` | removes the n_ctx < n_batch failure in L1 entirely |
| qwen4exp control vectors | — | none planned |

## Verification
- P3: conflicts resolved, marker and type-id audit clean (`handoff-P3.md`).
- P6 (this file): API diff of the six headers; Qwen4 MTP head `hnorm` shape read with gguf-py (`[8192]`, F32).
- P7: bridge `Sources/`, the shim, `ai/AIChatModel*.swift`, `libs/GGUFileStructure.swift`, `ai/tool/parser/` — no
  changed or removed symbol is used; **no forced fix**; nothing built here.
- Pending P10: generate + tool-call sweeps vs P1; `GGUFTypeParityTests`, `ToolCallReplayTests`; vision suites on the
  macOS host (R1); llamaaudio suites (R2); Qwen4 spec suites (L2). iOS-only effects (load-time memory of R1 / R2) need a
  device and cannot be proven on macOS.

## Action Items
1. **REQUIRED**: none before building.
2. **REQUIRED after building**: none (no session cache invalidation).
3. **Decide** open question 1 (vision caps) after the R1 measurements.
4. **Recommended**: P10 sweeps; R1 / R2 suites on the macOS host; one iOS device load of a vision row and zonos3-mini.

## Fork patches after this upgrade

| Date | Files | Change |
|---|---|---|
| 2026-12-12 | `src/llama-mmap.h`, `src/llama-mmap.cpp`, `src/llama-model-loader.cpp` | `llama_mlock::lock_range(offset, len)`: with mlock, the loader locks each non-lazy tensor's page-rounded range instead of `grow_to(offs + size)`, which wired the whole file prefix including lazy tensors before the last non-lazy one (Qwen4-35B-A3B: ~37 GB analytic prefix -> 23.0 GB wired delta at 8K, mmap-only 22.3 GB). Ranges are unlocked in `~impl`; the `grow_to` prefix (CPU buffers, `llama-model.cpp`) is unchanged and still not unlocked (its buffers are freed before the lock object). Markers: `llama-mmap.h` 0 -> 1, `llama-mmap.cpp` 0 -> 7, `llama-model-loader.cpp` 3 -> 4. Plan `strata-memory-fixes` Part 3. |
