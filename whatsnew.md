# llama.cpp Upgrade: b12816 → b12978 (user version v1.1.0 → v1.1.1)

**Date:** 2026-12-04
**Commits in range:** 155 upstream commits (`0976d73fe` our b12816 + patches → upstream `c59af87cb`, b12978),
merge `dcac88a45` on branch `tag-b12978`.
**Integration doc:** `helper/docs/llama_cpp.md` (speculative decoding: `helper/docs/llama_speculative.md`) ·
**Consumers:** `thirdparty/llamacpp_swift/Sources/`, `ai/AIChatModel.swift`, `ai/AIChatModelBase.swift`,
`libs/GGUFileStructure.swift`, `libs/GGUFTagDetector.swift`, `ai/tool/parser/`, `libs/audio/llamaaudio/`,
`MacCommandLine/main.swift`, `tools/app-bridge/` (our `lab_*` shim, links libcommon)

The previous file in this slot described b12632 → b12816; it is in git history at `0976d73fe`.

Upstream bumped llama.cpp to **1.1.1** (#33672) and ggml to **1.2.0** (ggml/1714); our user version follows to
v1.1.1. The reason for this run is **Qwen4** (`74e7f4465`, #33626): arch `qwen4exp` gains the Qwen4-35B-A3B type,
a dense-FFN path (`Qwen4ForCausalLM`) and the `qwen4` pre-tokenizer. No silent ship-blocker in the engine: `llama.h`
and the mtmd headers are unchanged, the `ggml.h` changes are renames / deprecations of graph builders our bridge does
not call, there is no new `GGML_TYPE_*` id and no `LLAMA_SESSION_VERSION` bump, and the merge had one conflict (test
code). The one change **users notice** is in libcommon, which our `lab_*` shim links: **Qwen3-ASR prompts no longer
carry the requested language** (#33135, risk R1) — `LlamaASRPromptTests` goldens will go red until that is decided.

---

## New Features

### Qwen4 (`qwen4exp`, #33626 `74e7f4465`, #33380 `7dca4a8da`)
- Qwen4-35B-A3B: 40 + 1 (MTP) layers, hybrid gated delta-net (every 4th layer attention, 2 KV heads × 256), 256
  experts / 8 used, hyper-connections, PLE n-gram embeddings (conv history in the recurrent cache), sparse attention
  indexer with compressed KV on the attention layers. `qwen4` pre-tokenizer = Qwen 3.5 regex, tiktoken-style
  `ignore_merges`. Vision through the existing `qwen3vl_merger` projector.
- PLE conv graph simplified (no permute copy, 3-D kernel load).
- Template `models/templates/Qwen4-35B-A3B.jinja` (byte-identical to the Unsloth GGUF's and the MLX repo's): a
  fixed first system line `Reasoning effort is set to <xhigh|high|low|off>.`, `enable_thinking` / `reasoning_effort`
  (conflicts raise), compact `<think>…</think>` with no newlines, generation prompt ends with an **open `<think>`**
  (`<think></think>` when off), tool role `<|im_start|>tool\n`, Qwen3-coder XML tool calls, `{% generation %}` blocks.
  `common/parsers/qwen3-coder.cpp` learned the compact think + tool role (server only; the app parses itself).
- Measured on this Mac (M4 Pro 64 GB), UD-Q4_K_M split 2 parts, new engine CLI: load 32-34 s, tg 38-44 tok/s, pp 325
  tok/s (184 tokens); also with the app's KV config (`-ctk q8_0 -ctv q8_0 -fa on`, details under Verification).
  Mac-only (35 GB), no catalogue row.

### New Text Model Architectures
No new architecture in this range is an iOS candidate (≤ 4B):

| Model | PR | Notes |
|-------|-----|-------|
| Ergo (`ergo`, Amazon FMR) | #33485 `9b4a75c47` | MoE with leading dense blocks; size not in the commit, MoE → not an iOS target |
| MiniCPM5 MoE (`minicpm5_moe`) | #32644 `e18d1b215` | MoE (DSpark draft options); the dense MiniCPM5-1B stays on its existing arch |
| Clef-Omni (`clef-omni`, Cloudflare) | #33354 `94be107ac` | decision / classifier head over a vision LM, not a chat model |

Existing-arch additions: Apertus v1.5 text + chat template (#32880), BERT Sentence-Transformers dense output
projections (#33280), OLMo2 YaRN attn factor (#33314), Gemma 4 12B size label (#33275), LFM3 / shortconv
projections accepted as `prism.hadamard`-folded weights (#33387), laguna / afmoe last-layer crop (#33557).

### Performance and correctness (Metal / CPU / shared)
- Metal: one thread per row for short-row `soft_max` / `sum_rows` (#33189, new kernels in `softmax.metal` /
  `reduce.metal`); ADD-chain fusion independent of batch size (#33217); apertus in the fusion baseline (#33453);
  one pipeline-cache lookup (#32977); MUL_MAT weight scale kept off skipped MoE slots (#33430, correctness for
  scaled MoE); Taylor series for ELU / EXPM1 / XIELU near 0 (#33226); quantized FA kernels for head sizes not
  divisible by 32 removed (#33534 — unreachable from llama: `llama-context.cpp` already refuses a quantized KV whose
  block does not divide the head size).
- Metal tensor API: enabled by `MTLGPUFamilyApple10` instead of chip names (#33272) — same M5 / A19 devices today,
  future chips automatically; `GGML_METAL_TENSOR_ENABLE` / `_DISABLE` unchanged. Our PrismML instantiations in
  `mul_mm_tensor.metal` are intact (P3).
- KV cache: SWA cells shared by several sequences are reused once masked for all of them (#32309; unified multi-seq
  caches, `ParallelBatchManager` on Gemma-style SWA models); graph-node budget for KV rotation (#33382); view init
  no longer skipped after a buft `max_size` split (#25584, large models on Metal).
- `get_yarn_attn_factor` moved into the model (#33314); behaviour as before for our bridge (it pins
  `yarn_attn_factor = 1.0`, see the b12816 file's L2).
- Unicode: `\p{Lu}` / `\p{Ll}` fixed (#33403) and tokenization speed-up (#33164) — pre-tokenizer regexes using
  `\p{Lu}` / `\p{Ll}` can tokenize differently (risk L1).
- CPU: BF16 inputs rejected in `supports_op` for ops without a BF16 kernel (#33190).
- Decision-model API in the private `src/llama-ext.h` refactored (#33305: `llama_batch_ext_set_decision_order` /
  `_group` → pool spans + `llama_batch_ext_set_attn_scope`, `llama_get_embeddings_pool_span`). Not used by
  `tools/app-bridge` or the bridge (Laya runs server-side).

### mtmd / audio (reaches `libs/audio/llamaaudio/` through `tools/app-bridge`)
- **Qwen3-ASR prompt** (#33135, `common/chat.cpp`): for a template containing `<asr_text>` the context goes into the
  system turn, the user turn is audio only, and **the language is no longer appended** ("detected from the audio").
  See R1.
- Fish-DAC streaming decode moved into `mtmd-helper-impl.h` (new private header); Drama 3 emits its first frame at
  once (#33512). Qwen3-Omni deepstack with audio and video (#33041).

### Jinja / chat (upstream `common/jinja`, used only by our `lab_*` TTS / ASR prompts)
- Bitmask input marking (#33553), Unicode strip / trim (#33461), string iteration (#33433), python modulo (#33336),
  negative string index (#33370), `replace` count=0 (#33319), functions truthy (#33419); Olala parser (#33514), K2
  Horizon tool call inside thought (#32993). The chat path renders with swift-jinja, so these do not reach it.

---

## API Changes

### `include/llama.h`, `tools/mtmd/mtmd.h`, `tools/mtmd/mtmd-helper.h`, `tools/mtmd/clip.h`
- No change.

### `ggml/include/ggml.h` (+44 / −16)
- **Renamed params**: `ggml_mul_mat_ext(…, scale_weight, scale_activations)` → `(…, scale_a, scale_b)`;
  `ggml_mul_mat_id_ext` → `(…, scale_as, scale_b)` (#33431). Signature-compatible.
- **Added** `ggml_flash_attn_ext_set_sinks`, `ggml_flash_attn_ext_set_bias(a, bias, bias_idxs)` (dense or indexed
  bias, #33178). **Deprecated**: `ggml_flash_attn_ext_add_sinks`, `ggml_flash_attn_ext_has_indexed_bias`,
  `ggml_flash_attn_ext_add_indexed_bias`. (The deprecation text names `ggml_flash_attn_ext_bias_is_indexed`, which is
  defined in `ggml.c` but not declared in the public header — upstream nit, nothing for us.)
- **Added** internal ops: `GGML_INTERNAL_OP_PARAMS` and `ggml_custom_*` with `fun == NULL` + a name string (#33000).
- **No `GGML_TYPE_*` change:** NVFP4 40, Q1_0 41, Q2_0 42, F8_E4M3 43, PrismML PQ2_0 142, PTQ1_0 143, COUNT 144 —
  matches `libs/GGUFileStructure.swift` (P5 `GGUFTypeParityTests` checks). No `llama_ftype` change.
- Bridge / app impact: none. `grep -rn` for every symbol above in `llamacpp_swift/Sources`, `tools/app-bridge`,
  `ai/AIChatModel*.swift`, `libs/GGUFileStructure.swift`, `ai/tool/parser/`, `libs/audio/llamaaudio/`,
  `MacCommandLine/main.swift`: no hit (the bridge's only ggml calls are threadpool, backend-device and
  `ggml_metal_synchronize`).

### `ggml/include/gguf.h` (+1)
- Comment: keys and tensor names must not contain NUL bytes (#33355 now rejects such files at load). Our GGUFs are
  produced by upstream converters; no impact.

### State Save/Load Behavioral Changes
- `LLAMA_SESSION_VERSION` stays 11, `LLAMA_STATE_SEQ_VERSION` stays 4; no change to the state read / write code in
  `llama-context.cpp`, `llama-kv-cache.cpp` or the recurrent memory. **No session cache invalidation.** (The app writes
  no session files anyway; the b12816 file's L3 still stands.)

---

## Risk Assessment — 6 risks (0 high, 2 medium, 4 low)

### MEDIUM: R1 — Qwen3-ASR no longer receives the requested language (#33135, via libcommon)
**Problem:** `lab_asr_inputs` asks `common_chat_get_asr_prompt`; for Qwen3-ASR (template has `<asr_text>`) the preset
now sets `has_language = true`, `user = ""`, so the prompt is `<|im_start|>user\n<|audio_start|><audio><|audio_end|>
<|im_end|>\n<|im_start|>assistant\n` — no "Transcribe audio to text", no `(language: xx)`. A language the user picks in
the app is ignored (the model detects it); a context string moves to a system turn.
**Verify:** `cd testcases && ./run_tests.sh LlamaASRPromptTests` — expected **red** on the Qwen3-ASR en / zh goldens
(`fixtures/asr_prompt_qwen3-asr-0.6b_{en,zh}.txt` hold the old prompt); then a zh and an en clip through
`LlamaASRTests` to see whether detection alone transcribes correctly. **Status:** decision needed (handoff Open questions).

### MEDIUM: R2 — Qwen4 through the app's llama path (Mac, linked folder)
**Problem:** new arch with PLE, hyper-connections, compressed sparse attention and MTP head; the app adds its own KV
config (q8_0 K/V + flash attention), its swift-jinja renderer and its parsers. Checked statically and with the CLI
(Verification): swift-jinja renders every app shape byte-identical to transformers; q8_0 KV + FA generates; a two-round
tool call (app-rendered prompts, continuation included) answers correctly. Not yet run inside the app.
**Verify:** Mac app, Link a Folder → `/Volumes/ssd2t/models/Qwen4-35B-A3B-GGUF/` (not Copy a Model…, not Link a File:
see Opportunities), context raised to ≥ 8192, one chat with thinking on, one with thinking off, one `get_date`-style tool
call, one image turn. **Status:** user test.

### LOW: L1 — tokenizer changes (#33403 `\p{Lu}`/`\p{Ll}`, #33164 speed-up)
Only pre-tokenizer regexes with those classes change tokens. **Verify:** P10 generate + tool-call sweeps vs the P1
baseline of this run, per-model rows identical.

### LOW: L2 — Qwen 3.5 / Qwen3-VL-MoE output-tensor load refactor (`has_lm_head()`, #33354)
Load-path change on catalogue archs. **Verify:** P10 generate sweep rows of the Qwen 3.5 GGUFs (and the
`--spec` probe for the Qwen3.5-4B MTP pair) identical to baseline.

### LOW: L3 — Metal kernel additions (short-row soft_max / sum_rows, ADD fusion, Taylor ELU)
Generic kernels on every Metal graph. **Verify:** P10 generate sweep on Metal; `test-backend-ops -b MTL0 -o
SOFT_MAX,SUM_ROWS,ADD,UNARY` on the P3 build if a row differs.

### LOW: L4 — llamaaudio TTS streaming (fish-DAC decode moved, Drama 3 first frame)
**Verify:** `./run_tests.sh LlamaAudioGenCPUTests LlamaAudioCatalogueRegressionTests` on the macOS host.

---

## Build Script Comparison

| Aspect | Official `build-xcframework.sh` | Our `build-xcframework-ios.sh` |
|--------|--------------------------------|-------------------------------|
| Platforms | iOS, macOS, visionOS, tvOS | iOS, macOS, Mac Catalyst only |
| Source layout | CMake from tree | CMake from tree (no flat copy since 2026-11-27); new model `.cpp` files and `mtmd-helper-impl.h` picked up by the existing globs / include paths |
| Public headers | same set | unchanged copy list (`llama.h`, ggml headers, `gguf.h`, `mtmd.h`, `mtmd-helper.h`) |
| Versions | ggml 1.2.0, llama 1.1.1 from CMake | read from the same CMake files |
| Upstream CMake drift | `GGML_HRX` option (experimental backend, default OFF); OpenVINO / Hexagon / Vulkan / CUDA work | n/a on Apple |

`build-xcframework.sh` is unchanged upstream. P5 rebuild: `Verified: default.metallib present in every slice`,
`Done` (`p5-xcframework.log`). **No structural changes.**

---

## Conflicts and fork patches (P3)

- One conflict: `tests/test-backend-ops.cpp` — kept our PrismML `test_fwht_signed` struct whole, took upstream's
  reworded comment (GGML_PREC_Q4 W4A4 note). Test code, not built for the app, no marker.
- `wangqi modified` counts identical OLD vs NEW in all 28 marked files; scripted fork-delta check over the 34 files both
  sides touched: 0 fork lines missing.
- `ggml-metal-device.m` trap not triggered: upstream refactored `has_tensor` into `ggml_metal_has_tensor()` and renamed
  `has_indexed_bias` → `has_bias`; our 4 PrismML `supports_op` case lines intact.
- No new Metal kernel file, no new Q2_0 / Q4_0 type switch in Metal / CPU / llama sources (upstream's new Q1_0 / Q2_0
  sites are Hexagon / OpenCL). Type ids 142 / 143 / COUNT 144 and ftypes 141-143 intact; no duplicate LLM_ARCH / LLM_KV.
- `tools/app-bridge/*`, `raon1-mini.cpp`, `deepseekocr.cpp` compile against the new headers.

## PrismML triage (prismml/prism `43f31f400..9470eb93d`, 4 new commits; none picked)
`15337ae0f` fused PTQ1_0 SwiGLU mat-vec, `cea47a51e` prefill on Ada — both CUDA — plus 2 merges. Unpicked total 352.
Nothing for Metal / iOS. (Upstream #33387 now accepts `prism.hadamard`-folded LFM3 / shortconv weights.)

---

## Opportunities (not built)

| Upstream feature / gap | Consumer that would use it | Value |
|---|---|---|
| Qwen4 effort tiers (`reasoning_effort` low / high / xhigh) | a local `thinkingControl` entry `^Qwen4-.*\.gguf$` in `model_settings_*.json` (`effort.template_var: reasoning_effort`, low → `low`, high → `high`, max → `xhigh`) | the app's effort menu reaches the template; today only on / off (default `high`). Limit: an entry's `off` block must be a prefill (`</think>` after `<think>`) because `translate` strips `enable_thinking` — the template's own `enable_thinking=false` (system line "off") is better, so the schema needs a "native off" kind first |
| Link a File / Copy a Model… on a split shard | `ExternalModelScanner.scan(isFile:)`, the GGUF copy importer (`GGUFDocumentView.importGGUFFile` → `move_model`) | a picked `-00001-of-0000N.gguf` alone is accepted: Link a File gets a sandbox grant for that file only, so shard 2 fails at load; Copy a Model… **moves** shard 1 (copy, then removes the source) and renames it `imported_…`, which breaks llama.cpp's shard-name derivation and splits the pair on the user's disk. Refuse a shard there with "link the folder" (handoff Open questions) |
| Imported / linked GGUF context = `min(2048, n_ctx_train)` | `to_model_item`, `nameOnlyGGUFItem` | hybrid models (Qwen 3.5 / Qwen4: 10 of 41 layers hold KV) could default much higher; an app system prompt with tools exceeds 2048 |
| Qwen4 MTP head (`nextn_predict_layers = 1`) | Mac speculative decoding (`LlamaSpeculative.swift`) | MTP self-speculation as for Qwen3.5-4B MTP, once a catalogue or linked row opts in |
| Qwen3-ASR forced language (assistant prefix `language <Name><asr_text>`, the model card's form) | `tools/app-bridge` `lab_asr_inputs` | restores language choice without reverting upstream (R1 option B) |
| `ggml_flash_attn_ext_set_bias`, internal ops | none today | — |
| From b12816 (still open) | NVFP4 / scaled GGUFs on Metal, YaRN defaults → inherit, `llama_state_load_file` result check, `llama_batch_ext` migration, PrismML PQ1_0 / PQ2_0M | see git history `0976d73fe:whatsnew.md` |

---

## Verification
- P3: `llama-completion` LFM2.5-1.2B Q4_0 and Ternary-Bonsai-1.7B PQ2_0 identical to the last run; Qwen4-35B-A3B
  UD-Q4_K_M (split, from part 1) generates and chats; `test-backend-ops` PrismML 272/272, `MUL_MAT_HADAMARD` 37/37.
- P5: xcframework built (`p5-xcframework.log`); `GGUFTypeParityTests` in `p5-parity.log`.
- P7 (this file's author): `chat_template_render` (app renderer, swift-jinja as pinned) vs transformers Jinja2 on the
  Qwen4 GGUF template, all 9 shapes (`user` … `tool_two`, `vision`): **PASS, every shape identical, no unset variables**.
  `GGUFTagDetector` reference (`detect.py`) on the GGUF: think `<think>`/`</think>` (template), tool
  `<tool_call>`/`</tool_call>` (template), family `chatml`, parser hint `qwen35` (logged; applied id `qwen`, chain falls
  through to `Qwen35ToolCallParser`). CLI with the app's KV config (`-c 8192 -b 512 -ctk q8_0 -ctv q8_0 -fa on`) on the
  app-rendered first-turn prompt: `The user asks for the date in 10 days. I should call get_date with offset
  10.</think><tool_call>\n<function=get_date>\n<parameter=offset>\n10\n</parameter>\n</function>\n</tool_call><|im_end|>`
  (tg 38.6 tok/s); round 2 (app tool-continuation render appended, which re-emits the template's fixed system line
  before the tool turn): `<think></think>The date 10 days from now is **December 14, 2026**.` Logs
  `p7-qwen4-q8kv-tool*.{out,log}`, `p7-qwen4-round2.{out,log}` in the run dir.
- Pending P10: regression sweeps (L1-L3), `LlamaASRPromptTests` (R1), llamaaudio suites (L4), app builds; R2 in the app.

## Action Items
1. **REQUIRED**: none before building.
2. **REQUIRED after building**: none (no session cache invalidation).
3. **Decide** R1 (Qwen3-ASR language) before P10 is called green.
4. **Recommended**: P10 sweeps vs this run's P1 baseline; the R2 app test of Qwen4 on the Mac.
