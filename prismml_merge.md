# PrismML picks in this fork — what is carried, and what a weekly upgrade must do

_This file is ours, not upstream's. It lives in the submodule so it is in front of you while you are
working in this repo during an upgrade._

**Audience:** whoever runs the weekly `llama.cpp` upstream merge.

**One-line summary:** this fork carries **25 cherry-picked commits** (23 with an `-x` trailer, 2 plain picks of 2026-10-24) from
`github.com/PrismML-Eng/llama.cpp` branch `prism`, on branch `prism-pq2`, adding the `PQ2_0` /
`PTQ1_0` quant types and the `prism.hadamard` activation-rotation runtime. **They are ordinary
commits in our history. Do not re-pick, re-merge or "restore" them on an upgrade.**

The design rationale, the full commit table and the exclusion list live in
`helper/docs/llama_cpp_prism.md` in the app repo. This file is the operational half.

---

## 1. The rule that matters most

We **merge** upstream into this fork; we do not rebase onto it. So the PrismML picks behave exactly
like the `// wangqi modified` patches: they are already in history, and an upstream merge either
leaves them alone or raises a conflict.

| Situation | What to do |
|---|---|
| Upstream merge touches none of the files below | Nothing. The picks are fine. |
| Upstream merge conflicts in one of the files below | Resolve by hand using §4. **Never** resolve by taking the PrismML side wholesale. |
| A pick appears "missing" after a merge | It is almost certainly not. Run §2 before concluding anything. |
| PrismML published new work | Triage it with §3. Do not bulk-pick. |

There is **no re-application step**. If you find yourself running `git cherry-pick` against
`prismml/prism` during a routine upgrade, stop and re-read this file.

---

## 2. Verify the set is intact (30 seconds)

```bash
cd thirdparty/llama.cpp
BASE=04e243217   # the v0.4.1 pin this set sits on. Use the SHA: a *branch* named v0.4.1
                 # also exists, so the bare tag name is ambiguous and git will warn.

git log --grep="cherry picked from commit" --oneline $BASE..HEAD | wc -l   # expect 25 on master: our 23 plus two upstream b11854 commits (701fd25b3, 649dcb103) that carry their own trailers
git log --grep="^\[PrismML\] Carry PrismML" --oneline $BASE..HEAD | wc -l   # expect 2
```

The branch carries **26** commits over that base: the 25 picks plus one that annotates the
hand-resolved conflicts.

Picks before 2026-10-24 used `git cherry-pick -x`; new picks use plain `git cherry-pick` and record
provenance in the subject `[PrismML] Carry PrismML <short sha>` (no trailers). The `-x` trailers and
those subjects together are the provenance record.

A functional check that does not depend on git history at all:

```bash
grep -n "GGML_TYPE_PQ2_0\|GGML_TYPE_PTQ1_0\|GGML_TYPE_COUNT" ggml/include/ggml.h
# GGML_TYPE_PQ2_0  = 142
# GGML_TYPE_PTQ1_0 = 143
# GGML_TYPE_COUNT  = 144
```

If `GGML_TYPE_COUNT` is back to 43, the picks really are gone — recover them from the reflog or
from `origin/prism-pq2`, do not re-pick from `prismml/prism` (you would lose the conflict
resolutions).

---

## 3. See what PrismML has published since

```bash
cd thirdparty/llama.cpp
BASE=04e243217
git fetch prismml prism

# The 25 SHAs we carry (23 from trailers, 2 plain picks added by printf). Take the LAST cherry-pick trailer in each message: PrismML's own
# commit bodies contain nested trailers, so a naive grep over the range returns 41, not 23.
git log --grep="cherry picked from commit" --format=%H $BASE..HEAD | while read c; do
    git log -1 --format=%B "$c" | grep -o "cherry picked from commit [0-9a-f]\{40\}" | tail -1 | awk '{print $NF}'
done > /tmp/ours
printf '%s\n' 67a9ab9943682a042107048bddd0aef656431fde 23e863c7d8251ffa52abf83c6101dbccee817392 >> /tmp/ours
sort -o /tmp/ours /tmp/ours
wc -l < /tmp/ours                      # 27 on master (25 ours + the two upstream trailer commits); extras are harmless, comm -13 lists only what we lack

git log --format=%H prismml/prism --not upstream/master | sort > /tmp/theirs
comm -13 /tmp/ours /tmp/theirs          # in prism, not carried by us
```

As of 2026-09-18 that last command prints **67** commits; on 2026-09-27 it printed **104**, triaged in
`whatsnew.md` (only `0324c6652` is a candidate). **That is the expected steady state, not
a backlog.** Almost all of it is deliberately excluded — see the exclusion table in
`helper/docs/llama_cpp_prism.md`. The short version:

- **GDN ring decode + graph fusions** — rewrites `src/models/qwen35.cpp` and the
  `ssm_conv`/`ssm_scan` Metal pipeline signatures, the path every hybrid model in our catalogue
  runs on *today*, for a claimed +2.6% decode. Not worth it.
- **DSpark / DFlash / DFly drafters (~25)** — speculative decoding is not enabled in our bridge.
- **CUDA / HIP / Vulkan / SYCL (~30)** — not built by `build-xcframework-ios.sh`.
- **CI workflows, README, AGENTS.md** — theirs, not ours.

Only pick something new if it fixes correctness on `PQ2_0`, `PTQ1_0` or the Hadamard path.

**PrismML rebases.** After a rebase their SHAs go unreachable and `merge-base` collapses. They keep
`prism-b<n>-<sha>` release tags; the `-x` trailers (the subject SHA for the two plain picks) preserve the original SHAs regardless. If
`comm` suddenly reports ~1,100 commits, you are looking at a post-rebase branch, not new work.

---

## 4. The four files that conflict, and how to resolve them

Only these are files we ship. Anything else that conflicts is CUDA, Vulkan or tests.

| File | Why it conflicts | Correct resolution |
|---|---|---|
| `ggml/src/ggml-cpu/arch-fallback.h` | We add `pq2_0` / `ptq1_0` `_generic` aliases into lists upstream edits constantly | Keep both sides. Check for duplicate `#define`s afterwards. |
| `ggml/src/ggml-cpu/quants.{c,h}` | Our `ggml_vec_dot_pq2_0_*` / `ptq1_0` declarations sit among upstream's | Keep both sides. |
| `src/llama-context.h` | Our `hadamard_verified` flag sits next to upstream's `gf_res_prev_active` | Keep both fields. |
| `ggml/src/ggml-metal/ggml-metal-device.m` | **See the warning below.** | Read it before touching. |

### The `ggml-metal-device.m` trap

This is the one resolution that can fail silently.

PrismML wrote their FWHT-width guard when `GGML_OP_MUL_MAT` and `GGML_OP_MUL_MAT_ID` shared a single
`case` body, so the guard distinguished them internally with `op->op == GGML_OP_MUL_MAT`. **Upstream
has since split those into separate cases.**

Taking the PrismML side verbatim puts the guard inside the `MUL_MAT_ID` case, where
`op->op == GGML_OP_MUL_MAT` is never true — dead code — and simultaneously replaces upstream's
`ggml_metal_supports_mul_mat_op(...)` dispatch with a stale fallback.

The consequence is the dangerous kind: Hadamard-folded F16 matmuls at widths Metal has no FWHT
kernel for would be **accepted and computed without the rotation**. That produces fluent,
on-topic-looking nonsense, not an error, and no test that only checks exit codes will catch it.

**The guard belongs on the `MUL_MAT` case; `MUL_MAT_ID` keeps upstream's dispatch.** The block is
marked `// wangqi modified 2026-09-18` and says so in-source. That also matches PrismML's intent —
their guard only ever applied to `MUL_MAT`.

**Retired in the b11222 merge (2026-09-27).** Upstream adopted the F16-input and wide-width FWHT
work itself (#29094, #29095) and now asks one predicate, `ggml_metal_op_mul_mat_use_fwht()` in
`ggml-metal-common.cpp`, from both `supports_op` and the dispatch. Our guard was dropped in favour
of it. That is safe because the fold's rotation is a materialised F32 Hadamard matrix
(`llama-model.cpp`, `prism.hadamard.<n>`), so any width the FWHT kernel declines still multiplies by
the real rotation on the generic path or the CPU. If this hunk conflicts again, take upstream.

### The b11222 merge (2026-09-27): upstream now owns the FWHT kernels

Twelve files conflicted, almost all because upstream landed its own version of FWHT code we carry.
Resolutions, with the one that git did **not** flag first:

| File | Resolution |
|---|---|
| `ggml/src/ggml-metal/ggml-metal-impl.h` | **Auto-merged with `GGML_METAL_FWHT_TG_MIN_N` defined twice** (ours 512 from PrismML #161, upstream 1024). A redefinition is only a warning; the last one wins. Keeping our `misc.metal` instantiations with upstream's threshold would dispatch the 256-thread threadgroup kernel as a 64-thread simdgroup kernel: wrong output, no error. We took upstream (1024) and deleted ours. After any merge, check each `#define` in this file appears once. |
| `ggml-metal-device.{m,h,cpp}`, `kernels/misc.metal`, the FWHT hunks of `ggml-metal-ops.cpp` | Take upstream. `misc.metal`'s hunk also carries upstream's `FC_dsv4_hc_n_hc` constant, which must survive. Cost: PrismML #161's +3.6% decode at block width 512 (1024 and above use the threadgroup kernel either way). |
| `ggml-metal-ops.cpp`, flash-attention hunk | Upstream replaced `FATTN_SMEM` with an `fa_smem` lambda and still does not cap `nsg`. Our 2026-05-14 iPhone crash fix was re-applied on the lambda. |
| `ggml-cpu/ggml-cpu.c` | Take upstream; same F16-src1 assertion, different wording. |
| `src/llama-context.cpp`, `src/llama-graph.cpp` | Keep both. `graph_params` is positional aggregate init: `hadamard_rotations`, `hadamard_inverses`, then upstream's `prec_policy`, matching `llm_graph_params` in `llama-graph.h`. |
| `conversion/base.py` | Keep both (`add_hadamard_metadata()` and upstream's `prec_a4` block). |
| `ggml-cuda/fwht.cu`, `ggml-cuda.cu` | Not built. Keep our `fwht.cu` (the sign-fused dispatch `ggml-cuda.cu` calls) and add upstream's `ggml_cuda_op_mul_mat_use_fwht()`; take upstream in `ggml-cuda.cu`. |
| `tests/test-backend-ops.cpp` | Keep both, close `test_fwht_signed`'s body, de-duplicate the FWHT case list. |

Verification that caught nothing wrong and is worth repeating: build `test-backend-ops` on the Mac
and run `-o MUL_MAT_HADAMARD -b MTL0` (37/37), `-o MUL_MAT|MUL_MAT_ID|GET_ROWS|CPY -p 'pq2_0|ptq1_0'`
(266/266) and `-o FLASH_ATTN_EXT -b MTL0` (4954/4954).

### The b11716 merge (2026-10-17): upstream now owns the Hadamard runtime too

<!-- the b11222 "keep both" rows above are superseded for the runtime files // wangqi modified 2026-10-17 -->
Upstream `a9d27ac69` (#29600, "support for Prism Bonsai 2 27B", authored by PrismML) landed the
same `prism.hadamard` runtime we carried from PrismML #121/#137/#148, refactored around
`llama_model::hdmd` (`llama_hadamard`), `load_hparams_hadamard()`, `load_tensors_hadamard()` and
`build_hadamard_input()`. It adds `prism.hadamard.version 2` (tied output), which our copy rejected.

**The b11222 rows above that say "keep both" for `llama-context.cpp`, `llama-graph.cpp` and
`conversion/base.py` are now wrong.** Keeping both leaves two runtimes; the auto-merge already
put two inverse-embedding blocks in `build_tok` with no conflict marker, which rotates every token
embedding twice: fluent nonsense, no error. Our side of these files was pure Hadamard runtime, so
the resolution was to take upstream whole:

| File | Resolution |
|---|---|
| `src/llama-{context,graph,model}.{cpp,h}`, `conversion/{base,qwen}.py` | Take upstream (`git checkout MERGE_HEAD -- <file>`; `llama-model.h` and `llama-context.h` auto-merged with duplicates, so `--theirs` does not reach them). Check: `grep -rn 'hadamard_inverses\|hadamard_weight_blocks\|hadamard_memo' src/ conversion/` prints nothing. |
| `ggml-cpu/arch-fallback.h` | Upstream's `#elif` (adds `_M_ARM64EC`) plus our `ptq1_0` alias. In the x86 block drop our `q2_0` alias: upstream #30447 added an AVX2 `ggml_vec_dot_q2_0_q8_0`, and the alias is a duplicate symbol in the macOS x86_64 slice. |
| `ggml-cuda/mmq.cuh` | Keep our `PQ2_0` cases, with upstream's new `prec_src1` template argument on `write_back_*`. |
| `ggml-cuda/fwht.{cu,cuh}`, `ggml-cuda.cu` | Take upstream; our sign-fused `ggml_cuda_op_fwht_signed` fusion was removed with it. Not built. |

What remains ours after this merge is only the `PQ2_0` / `PTQ1_0` quant types (ggml, CPU, Metal,
CUDA, `llama.h`, `gguf-py`). The Hadamard runtime is upstream's.

### The b12816 merge (2026-11-27): the tensor mat-mul moved to its own file

<!-- wangqi modified 2026-11-27 -->
Upstream #32677 moved the tensor-API mat-mul kernels out of `mul_mm.metal` into a new
`ggml/src/ggml-metal/kernels/mul_mm_tensor.metal`. The new file carries no PrismML types and raised **no
conflict**, but the host builds kernel names from the type name, so on M5 / A19 and newer (the only
devices with the tensor path) a PQ2_0 / PTQ1_0 model would ask for a kernel that does not exist. The
merge adds the 10 `pq2_0` / `ptq1_0` instantiations there. Check after every merge:
`grep -c 'pq2_0\|ptq1_0' ggml/src/ggml-metal/kernels/mul_mm_tensor.metal` is non-zero, and
`GGML_METAL_TENSOR_ENABLE=1 test-backend-ops -o MUL_MAT -p 'pq2_0|ptq1_0'` passes on a Mac.

| File | Resolution |
|---|---|
| `kernels/mul_mm.metal` | Take upstream (new template signature, `_prec_bf16` / `_prec_f32` variants), then add a `pq2_0` and `ptq1_0` instantiation after each of upstream's 8 `q2_0` ones. |
| `kernels/mul_mm_tensor.metal` | No conflict; add the PrismML instantiations (above). |
| `src/llama-quant.cpp` | Upstream's new `fallback_type_for()` now holds the quant fallback; map `PTQ1_0` / `PQ2_0` to `Q4_0` there. |
| `ggml-cuda/mmq-config-cdna.cuh` | Take upstream; keep the 7 PQ2_0 rows retuned to mirror upstream's Q4_0 rows. Not built. |

Not carried (triage 2026-11-27): PrismML's new `PQ1_0` (group 64) and the `PQ2_0M` type its Metal commits
reference. A GGUF in either type will not load in this fork; carry them when a model ships in one.

### The b13057 merge (2026-12-08): copy types moved into a helper

Upstream replaced the inline CPY/DUP/CONT `src -> dst` type switch in `ggml_metal_device_supports_op` with
`ggml_metal_supports_cpy_type(src, dst)`, which the new `GGML_OP_SET` case also calls. Our PrismML entries now
live inside that helper (two `wangqi modified 2026-12-08` markers): F32 -> PQ2_0 allowed; F32 -> PTQ1_0 **not**
allowed (there is no Metal `quantize_ptq1_0`, so it falls back to the CPU); PQ2_0 / PTQ1_0 -> F32 / F16 allowed.
MUL_MAT / MUL_MAT_ID / GET_ROWS auto-merged to upstream's form with no PrismML delta. Gate: Ternary Bonsai
1.7B PQ2_0 answered coherently in the merged `llama-completion`, and the full GGUF sweeps were identical to the
pre-merge baseline. PrismML's prism branch had 52 new non-merge commits; none were picked (the Metal decode
mat-vec commits afd94dc76, 1bea4d8d3 and e4ec485b6 are a separate task).

### The b13605 merge (2026-12-22): upstream now owns PTQ1_0

Upstream landed `PTQ1_0` (#29672) with the same type id (143), ftype and block layout as ours, on CPU only. PQ2_0 is still ours alone.

- **`PTQ1_0` core is upstream code now** (type table, CPU kernels, quantize, loader, gguf-py). The auto-merge left both copies
  side by side with no conflict marker; ours were removed. On a later merge take the upstream side for it.
- **The `PTQ1_0` Metal kernels are still ours.** Upstream ships none, so it declines the type in two places of
  `ggml-metal-device.m`: `ggml_metal_supports_mul_mat_op()` and the `GET_ROWS` case. Both exclusions are removed here. **Check
  both after every merge:** if one comes back, those mat-muls fall to the CPU with no error, only slowly.
- `tests/test-backend-ops.cpp` was split into `tests/test-backend-ops/`; our PQ2_0 cases live in `common.{h,cpp}` and `gemm.cpp`.
- mtmd links a compiled `vendor::wuffs`; `build-xcframework-ios.sh` merges `libvendor-wuffs.a`.
- CUDA PQ2_0 / PTQ1_0 moved to upstream refactored files and is not compiled or tested.

Check, on a machine with a Metal GPU, also with `GGML_METAL_TENSOR_ENABLE=1`:
`test-backend-ops -b MTL0 -o MUL_MAT -p "pq2_0|ptq1_0"` (112/112 here; quantized src0 with F16 src1 is "not supported" for every
quant type), then the same for `MUL_MAT_ID`, `GET_ROWS` and `CPY`.

### The b13879 merge (2026-12-31): no PrismML conflict on Metal, CUDA mat-vec moved to config rows

- **Metal:** only `ggml-metal/CMakeLists.txt` conflicted. Take upstream's `METAL_OS_MIN` / `-mtargetos` rework and keep our
  `GGML_METAL_LIB_TARGETOS` condition and `GGML_METAL_LIB_BF16` block. Upstream's alignment fixes (`0dc1839057`, `d360e91ee6`) are in host
  code, so PQ2_0 / PTQ1_0 mat-mul goes through them. Upstream's two PTQ1_0 exclusions did not come back.
- **CUDA (not compiled):** the `VDR_*_MMVQ` defines are gone. A type without a row in `mmvq-config-<arch>.cuh` silently loses the mat-vec path,
  so PQ2_0 / PTQ1_0 rows, copied from Q2_0, are in all 19 files, and both types are in `mmvq-config.cuh` `get_vec_dot()`. In `mmvq.cu` keep
  our two `CASE` lines and the PTQ1_0 multi-column arm.
- **Tiered KV** conflicted in `common/arg.cpp` and `common/common.cpp` only: keep both sides.

Triage of `38ae4abd3..92e6ee6e9` (63 non-merge commits outside upstream). The next triage starts from `92e6ee6e9`. One pick was added on top: `e1adb85bea`.

| PrismML | What | Verdict |
|---|---|---|
| `e1adb85bea` | Metal: no conv fold when the window is read after SSM_CONV | **Carried** (`[PrismML] Carry PrismML e1adb85bea`), correctness. Our `ggml_metal_conv_fold_detect` (from `ad472a42c` / `f8991e696`) has the same early exit, and Inkling 2 Mini, a Mac catalogue row, reads the window again. `SHORT_CONV` failed 2 of 82 cases before, 0 after. Check: `test-backend-ops -b MTL0 -o SHORT_CONV`; `GGML_METAL_CONV_FOLD=0` avoids it |
| `7cb250da85` | Metal: probe input cooperative tensors before the PQ2_0 `fewrow` kernel | not needed, we do not carry `fewrow` |
| `b5206dcf1c`, `1a7c318738`, `868a023f0d` | recurrent rollback bound, state clear with a fill, strided qwen35 gate | not needed: our tree already has upstream's form of the first two and not the GLU op of the third |
| `3d1a589e92`, `e1455c69ba`, `720a73673f` | Metal: PQ2_0 / PTQ1_0 mat-vec for 2 to 3 columns, opt-in | speed for speculation only; we ship no Bonsai draft |
| `5a5fcc6b79`, `9cc158d084`, `53b7481bd6`, `658c4e15c2` | CPU: PTQ1_0 repack for ARM | speed of PTQ1_0 on the CPU; no catalogue row uses PTQ1_0 |
| `3ec6b614d2`, `c4b0244725` | new type `PTQ1_G` (Muse Glimmer) | no shipped model; **a GGUF in this type will not load here** |
| `303dd563a9`, `d7d95288dc`, `084869c445` | DFlash2 draft trees with a tree operation | a feature, not a fix |
| the rest | SYCL, CUDA, Vulkan, AMX, server, tests, CI, docs | not built or not ours |

### Vulkan is declined on purpose

`ggml-vulkan.cpp` and the Vulkan shaders conflicted heavily. We build no Vulkan backend for any
target, so those hunks were dropped wholesale (`git checkout --ours`). Keeping upstream's Vulkan
verbatim also reduces future merge cost, which is the entire point of carrying a curated set. If a
Vulkan conflict appears, resolve it the same way: take upstream.

---

## 5. Two commits are deliberately NOT carried — do not "fix" this

`4ad963fa4` (aarch64 repack fallback aliases) and `cd3f8ed4f` (ARM NEON+DP repack GEMV/GEMM for
Q1_0) were picked during development and then **dropped**, because `cd3f8ed4f` does not compile
here:

```
ggml/src/ggml-cpu/arch/arm/repack.cpp: error: unknown type name 'block_q1_0x4'
ggml/src/ggml-cpu/arch/arm/repack.cpp: error: use of undeclared identifier 'ggml_gemv_q1_0_4x4_q8_0_generic'
```

Those symbols come from PrismML repack infrastructure in a commit outside this set. `4ad963fa4` is
inert without it — nothing here defines or calls `ggml_gemv_pq2_0_4x8_q8_0`, so its aliases are
macros for symbols that do not exist.

Both are ARM repack **optimisations**, not correctness, and `PQ2_0` does not depend on them. If you
ever want them, the missing repack commit has to come too — and then `Bonsai-8B-Q1` (a shipping
catalogue row) must be re-verified, because that is the quant path they touch.

---

## 6. Gates after any upgrade that touches this set

Run in this order. The last one is the blocking gate.

```bash
# 1. The app links the xcframework, not the regression binaries - build it.
cd thirdparty/llama.cpp && ./build-xcframework-ios.sh
```

No build-script or CMake change should ever be needed for this set: it adds no new file under
`ggml/src/ggml-metal/` or `src/`, and all its code lands in `libggml-base` / `libggml-cpu` /
`libggml-metal`, three of the six archives `combine_static_libraries()` merges. If you find
yourself editing the Metal kernel list in `ggml/src/ggml-metal/CMakeLists.txt` because of these
picks, something is wrong.

```bash
# 2. The GGUFType mirror in the app must know every live ggml type (now automated).
cd testcases && ./run_tests.sh --no-build GGUFTypeParityTests          # 4/4

# 3. THE GATE - every model that worked before must still work.
cd helper/scripts/model_regression
./run_model_tests.py --gguf-only --scan-local --download-missing \
    --compare /Volumes/ssd2t/modeltests/baseline-b11222.json
./run_model_tests.py --gguf-only --tool-call --no-build
```

**Pass condition: zero `REGRESSED`, and zero tool-call fixture drift.** Not "no crashes".

`--scan-local` globs the **top level** of `/Volumes/ssd2t/models/`, which is where
`Ternary-Bonsai-2-27B-PQ2_0.gguf` sits — so the Bonsai file is covered with no catalogue edit. The
sweep sorts smallest-first, so the 27B runs last and cannot poison earlier results.

### Reference results (2026-09-18, `b6f8660a7`)

- Pass 1: **75 models, 73 PASS / 2 FAIL, zero REGRESSED.** The two FAILs (`HunyuanOCR-Q4_K_M`,
  `Bonsai-27B-Q1_0`) were **already failing in the pre-change baseline** — they are not regressions.
  <!-- both FAILs since explained // wangqi modified 2026-10-17 -->
  Neither should appear any more: HunyuanOCR was replaced (see below), and `Bonsai-27B-Q1_0` was
  a half-downloaded file (1.92 of 3.80 GB) that failed with `data is not within the file bounds`.
  It was re-fetched on 2026-10-17, SHA-256 matching Hugging Face, and passes. If it fails again,
  check the file size before the engine.
- `Ternary-Bonsai-2-27B-PQ2_0`: PASS, 7 GiB, 12.2 s.
- `Bonsai-8B-Q1`: PASS (the shipping Q1_0 row).
- Superseded as the diff target by `/Volumes/ssd2t/modeltests/baseline-b11222.json` (2026-09-27, 78
  models, 74 PASS / 4 FAIL). Its `meta.llama_cpp_sha` reads `a1a30c5` because the run was made on
  the uncommitted merge tree, which became `12f9cb99a`. Its HunyuanOCR FAIL is stale: the files were
  replaced with HunyuanOCR-1.5 the same day and now pass.

---

## 7. Judging a Hadamard failure by eye — don't

If the rotation is applied wrongly, the model still loads and still emits fluent, on-topic text. It
does **not** error. Two of the carried Metal commits were marked `[UNVERIFIED - needs Apple HW]` by
PrismML themselves; we are the first Metal validation of them.

The real check is not the output, it is the built-in graph verifier. `llama_verify_hadamard_graph()`
in `src/llama-context.cpp` walks the first built graph and **throws** unless every folded weight is
consumed with its activation transform, and every latent table with its inverse:

```
Hadamard-folded weight '<name>' is consumed without its activation transform;
this graph's matmul path does not support prism.hadamard folding
```

A clean load of a `prism.hadamard` model therefore already proves the rotation is wired. If you ever
see that exception after an upgrade, the graph changed underneath the fold — look at
`ggml-metal-device.m` (§4) first.

Measured on an M-series host at 8K context with `q8_0` KV: **7.85 GB peak RSS**, 47.8 tok/s prefill,
19.5 tok/s decode. Note the model's **default `n_ctx` is 262144** — anything that does not set a
context explicitly will try to allocate a ~24 GB shape.

---

## 8. Known gaps (as of 2026-09-23)

<!-- PTQ1_0 has now been run end to end, so the "never run" gap is closed // wangqi modified 2026-09-23 -->
- **`PTQ1_0` runs (closed 2026-09-23).** Loaded with `llama-server -c 8192 -ctk q8_0 -ctv q8_0
  -ngl 99` on an M4 Pro: correct greedy output, 53.9 tok/s prefill, 17.9 tok/s decode, 6.79 GB RSS
  after one request. Also run on device by the developer. Full record in
  `helper/docs/llama_cpp_prism.md`. (Download note kept for the next fetch: HuggingFace Xet
  misbehaved badly on that file — 12 GB transferred, zero completed transmissions;
  `HF_HUB_DISABLE_XET=1` or plain `curl -C -` are the fallbacks.)
- **No catalogue row and no RAM gate.** `Ternary-Bonsai-2-27B` is not in `models_*.json`, and the
  llama path has no memory preflight at all. A 7.2 GB model needs one before it can ship to users;
  reuse `SystemMemoryHelper.canLoadModel(fileSizeMB:)` and copy the MLX policy at
  `ai/AIChatModelMLX.swift`, rather than building a new mechanism.
- **Vision untested.** The `mmproj-Q8_0` (629 MB) uses `qwen3vl_merger`, already supported at
  `tools/mtmd/clip.cpp:975`; it needs no PrismML work, but nobody has tried it.

## 9. Picks added 2026-10-24

Carried after the b11854 upgrade's triage, with plain `git cherry-pick` (no `-x`), subjects
`[PrismML] Carry PrismML <sha> …`:

| PrismML commit | Fixes | Resolution |
|---|---|---|
| `23e863c7d` (#227) | `gguf.cpp`: the legacy `Q2_0` layout-size hint called `ggml_row_size(GGML_TYPE_PQ2_0, ne)` on rows not divisible by `QK_PQ2_0`. Under our `-DNDEBUG` builds that assert is compiled out, so the hint was silently mis-sized rather than aborting. Adds a `test-gguf` odd-block case. | clean pick |
| `67a9ab994` (#190) | `ggml-cpu/repack.cpp`: `set_tensor` dereferenced a null `tensor_traits` for tensors placed in the repack buffer without an optimised layout (now a plain copy), and the buffer's `get_tensor` was `nullptr`, so any read-back of a repacked tensor jumped to null (now copies unpacked tensors and aborts with a message on packed ones). | 2 conflict regions in `ggml_repack_get_optimal_repack_type`, our side empty in both, **deleted whole**: (1) PrismML's `Q1_0` instance declarations, which we already declare at the top of the function (keeping them is a redefinition error), plus the x86 `pq2_0_4x8_q8_0` instance; (2) the AVX512 `PQ2_0` branch. We do not carry PrismML's x86 PQ2_0 repack code, so neither belongs here. The `set_tensor` / `get_tensor` / `iface` hunks auto-merged. |

Proof: host `cmake --build … --target ggml-cpu test-gguf` (no redefinition) and `ctest -R '^test-gguf$'`
pass, then the xcframework, the Bonsai PQ2_0 rows and the full `--gguf-only` sweep.

## 10. Picks added 2026-12-08 (on b13057)

Reviewed PrismML `prism` from `9470eb93d` to `d22d40328` (65 non-merge commits outside upstream). The next
triage starts from `d22d40328`. Carried 14 with plain `git cherry-pick`, subjects
`[PrismML] Carry PrismML <sha>: <their subject>`:

| PrismML | What | How |
|---|---|---|
| `afd94dc76`, `1bea4d8d3` | Metal PQ2_0 / PTQ1_0 decode mat-vec through fp16 subnormals (`_sn` kernels; `GGML_METAL_PQ2_SN=0` / `GGML_METAL_PTQ1_SN=0` select the stock kernels) | ported |
| `ad472a42c`, `f8991e696` | Metal: fold the decode conv window into SSM_CONV, and not when a node in between writes its sources (`GGML_METAL_CONV_FOLD=0` disables) | ported / as-is |
| `e4ec485b6` | Metal concurrency check uses half-open memory ranges | as-is |
| `5a866279c` | Metal IM2COL coalescing (a port of upstream #34045: take upstream's file when that merge conflicts) | ported |
| `8ad17b13c` | Metal fused MoE reduce rounds each product as the unfused MUL + ADD chain does | as-is |
| `3317275af` | SYCL FWHT kernel with src1 broadcast over ne[3] | ported |
| `26890e57e`, `e1091cfd1`, `f34c2cfea` | CUDA tiered KV cache (`--kv-vram-cells`); adds `n_kv_vram_cells` as the LAST field of `llama_context_params` (ABI; our callers start from `llama_context_default_params()`) | ported; git silently put `n_kv_vram_cells` into upstream's `bool is_indexer` slot in `llama-memory-hybrid.cpp` / `llama-model.cpp` with no marker: corrected by hand; allocation fallback and `memory_breakdown()` re-expressed on upstream's `llama_memory_bufs` |
| `f8815bd9d`, `739b85ee5`, `c00395a84` | Hexagon / OpenVINO integer widening | ported / as-is |

Skipped 51: 26 patch-equivalent to upstream; 7 PrismML backports of upstream PRs already merged from upstream
(#30953, #31921, #32228, #31688, #33175, #32300, #33217); openvino sync `7c93ee103`, sycl XMX `71ae906ca`, docs
`9ebdbb3cc`, CI `bc6335afa` / `c92f8b245` (upstream newer or not ours); and 14 that target code this fork does not
carry: Vulkan `PQ2_0M` (`0515bbe6e`, `78e3b3057`, `8e2189216`), Metal ADD + RMS_NORM + FWHT (`3ec9743a4`,
`2e7d73614`: need PrismML's sign-fused FWHT, which we gave up for upstream's), SSM_CONV rows default (`fb8481d33`:
needs `b72cdfcbd`), CUDA `cde85d1b9` / `86f161ea6` (files absent), Hexagon `dafeb7286` (14 hunks against rewritten
code), qwen35 MTP chain `96dd29738` / `c9f31bb2f` (`build_chain` absent), fusion baselines `0ce5335ef` / `10f53f854`
and test bound `4f4951d27`.

Proof: `test-backend-ops -b MTL0` MUL_MAT pq2_0|ptq1_0 112/112 with the `_sn` kernels and 112/112 stock,
MUL_MAT_ID 150/150, GET_ROWS 16/16, CPY 6/6, MUL_MAT_HADAMARD 40/40, SSM_CONV_STATE 2/2, SSM_CONV 75/75, IM2COL
118/118, FLASH_ATTN_EXT 5651/5651, ADD 107/107; the GGUF generate and tool-call sweeps (iOS and macOS catalogues)
identical to the b13057 run; llamaaudio 9/9; Qwen4 MTP head acceptance 0.95 and output identical with speculation
off; Bonsai decode speed unchanged within noise on an M-series Mac (48-token bench).
