// test-spec-bridge: greedy speculative decoding through the app bridge's C API (lab_spec_*), as the app runs it.
// Fork-owned file, built only with LLAMA_APP_BRIDGE_TESTS=ON. // wangqi modified 2026-12-22
//
//   test-spec-bridge selftest
//   test-spec-bridge --model T.gguf --mode off|mtp|dflash2|draft [--draft D.gguf] --prompt-file P [--n-max 4] [--window 0]
//                    [--n-predict 200] [--out text.txt]
//   test-spec-bridge stoptest --model T.gguf --mode mtp|dflash2|draft [--draft D.gguf] --prompt-file P [--n-max 4]
//                    [--n-predict 200] [--per-kind 2]
//
// stoptest: two chat turns; turn 1 is stopped at positions inside partly and fully accepted steps (--per-kind of each
// shape, 0 = every position), the KV end is checked, then turn 2 runs on the kept context and is compared with a plain
// run (no speculation) of the same two turns. With --mode draft on a hybrid target (checkpoints) a stop inside an
// accepted run fails: the known limit. The prompt file is the user text of turn 1 (chat markup is added).
// --window caps the draft tokens per step below the loaded n-max, through the step budget as the app does (0 = off).
// The prompt file is used as is; chat markup in it is parsed.
#include "lab-spec-rules.h"
#include "llama-app-bridge.h"
#include "llama.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <numeric>
#include <string>
#include <vector>

llama_context * lab_spec_test_ctx_dft(lab_spec * spec); // llama-app-bridge.cpp

static int selftest() {
    struct { const char * name; bool has_tap_key; const char * arch; int32_t n_embd; int32_t n_layer; bool want; } cases[] = {
        { "Qwen4-35B-A3B",               false, "qwen4exp", 2048, 40, true  },
        { "Qwen4-35B-A3B, tagged",       true,  "qwen4exp", 2048, 40, false },
        { "Qwen3.8-Flash-Next",          false, "qwen4exp", 2560, 48, false },
        { "Flash-Next cut to 40 layers", false, "qwen4exp", 2560, 40, false },
        { "Flash-Next small (1.9B)",     false, "qwen4exp", 2560,  4, false },
        { "qwen4exp, other depth",       false, "qwen4exp", 2048, 48, false },
        { "other architecture",          false, "qwen3moe", 2048, 40, false },
        { "no architecture",             false, nullptr,    2048, 40, false },
    };
    int failed = 0;
    for (const auto & c : cases) {
        const bool ok = lab_dflash2_needs_attn_input(c.has_tap_key, c.arch, c.n_embd, c.n_layer) == c.want;
        printf("%s  %s\n", ok ? "ok  " : "FAIL", c.name);
        failed += ok ? 0 : 1;
    }
    printf("selftest: %s\n", failed == 0 ? "PASS" : "FAIL");
    return failed == 0 ? 0 : 1;
}

static int die(const std::string & msg) {
    fprintf(stderr, "test-spec-bridge: %s\n", msg.c_str());
    return 1;
}

// stop inside an accepted run // wangqi modified 2026-12-22
struct stop_test {
    llama_context     * ctx;
    lab_spec          * spec;
    llama_sampler     * chain;
    const llama_vocab * vocab;
    int32_t             n_max;

    struct turn {
        std::vector<llama_token> gen;
        std::vector<float>       margin; // plain runs: top-1 minus top-2 logit of every token
        bool        ok = false;
        std::string shape;               // the stopped step: accepted/drafted, and the stop index in it
        int32_t     kv_want = 0;
    };

    int32_t kv_end() const { return llama_memory_seq_pos_max(llama_get_memory(ctx), 0) + 1; }

    void clear() {
        llama_memory_clear(llama_get_memory(ctx), true);
        lab_spec_seq_rm(spec, -1, -1);
    }

    bool is_eog(llama_token t) const { return llama_vocab_is_eog(vocab, t); }

    // decode at the KV end with explicit positions, as the app does; mirror = the drafter follows
    bool feed(std::vector<llama_token> toks, bool mirror) {
        const int32_t n_batch = (int32_t) llama_n_batch(ctx);
        for (int32_t i = 0; i < (int32_t) toks.size(); i += n_batch) {
            llama_batch b = llama_batch_get_one(toks.data() + i, std::min(n_batch, (int32_t) toks.size() - i));
            std::vector<llama_pos> pos(b.n_tokens);
            std::iota(pos.begin(), pos.end(), kv_end());
            b.pos = pos.data();
            if (llama_decode(ctx, b) != 0 || (mirror && lab_spec_process_batch(spec, &b) != 0)) {
                return false;
            }
        }
        return true;
    }

    float margin() const {
        const float * l = llama_get_logits_ith(ctx, -1);
        float a = -INFINITY, b = -INFINITY;
        for (int32_t i = 0; i < llama_vocab_n_tokens(vocab); ++i) {
            if (l[i] > a) { b = a; a = l[i]; } else if (l[i] > b) { b = l[i]; }
        }
        return a - b;
    }

    turn plain(const std::vector<llama_token> & prompt, int32_t n_predict) {
        turn t;
        if (!feed(prompt, false)) {
            return t;
        }
        while (true) {
            t.margin.push_back(margin());
            t.gen.push_back(llama_sampler_sample(chain, ctx, -1));
            if ((int32_t) t.gen.size() >= n_predict || is_eog(t.gen.back())) {
                break;
            }
            if (!feed({ t.gen.back() }, false)) {
                return t;
            }
        }
        t.ok = true;
        return t;
    }

    // speculative turn; stop >= 1: stop on generated token `stop` (not decoded, as in the app)
    turn speculate(const std::vector<llama_token> & prompt, int32_t n_predict, int32_t stop,
                   std::vector<std::string> * shapes = nullptr) {
        turn t;
        if (!feed(prompt, true)) {
            return t;
        }
        t.gen.push_back(llama_sampler_sample(chain, ctx, -1));
        if (shapes) {
            shapes->push_back("");
        }
        std::vector<int32_t> ids(n_max + 2);
        while ((int32_t) t.gen.size() < n_predict && !is_eog(t.gen.back())) {
            const int32_t n_past = kv_end();
            lab_spec_stats s0 = {}, s1 = {};
            lab_spec_get_stats(spec, &s0);
            const int32_t n = lab_spec_step(spec, ctx, chain, t.gen.back(), n_past, n_predict - (int32_t) t.gen.size(),
                                            ids.data(), (int32_t) ids.size());
            if (n <= 0) {
                fprintf(stderr, "lab_spec_step failed: %d\n", (int) n);
                return t;
            }
            lab_spec_get_stats(spec, &s1);
            const int d = (int) (s1.n_drafted - s0.n_drafted), a = (int) (s1.n_accepted - s0.n_accepted);
            for (int32_t j = 0; j < n; ++j) {
                t.gen.push_back(ids[j]);
                const std::string shape = std::string(a == d ? "full " : "partial ") + std::to_string(a) + "/" +
                        std::to_string(d) + (is_eog(ids[n - 1]) ? " eog" : "") + " stop at " + std::to_string(j);
                if (shapes) {
                    shapes->push_back(shape);
                }
                if ((int32_t) t.gen.size() - 1 == stop) {
                    t.shape   = shape;
                    t.kv_want = n_past + 1 + j;
                    t.ok      = trim(n_past, 1 + j);
                    return t;
                }
            }
            if (!trim(n_past, n)) {
                return t;
            }
        }
        t.ok = true;
        return t;
    }

    // the step decoded at n_past; keep n_keep of its positions
    bool trim(int32_t n_past, int32_t n_keep) {
        return lab_spec_commit(spec, ctx, n_keep) == 0 && kv_end() == n_past + n_keep;
    }

    // a caller that never commits: the next step does it, and a batch decoded on rejected drafts is refused
    bool guards(const std::vector<llama_token> & p1, const turn & want, int32_t n_predict) {
        clear();
        std::vector<llama_token> gen;
        if (!feed(p1, true)) {
            return false;
        }
        gen.push_back(llama_sampler_sample(chain, ctx, -1));
        std::vector<int32_t> ids(n_max + 2);
        int32_t n_past = (int32_t) p1.size();
        int n_refused = 0;
        bool ok = lab_spec_commit(spec, ctx, 1) == LAB_SPEC_ERR_ARGS; // no step yet
        while (ok && (int32_t) gen.size() < n_predict && !is_eog(gen.back())) {
            const int32_t n = lab_spec_step(spec, ctx, chain, gen.back(), n_past, n_predict - (int32_t) gen.size(),
                                            ids.data(), (int32_t) ids.size());
            if (n <= 0) {
                return false;
            }
            gen.insert(gen.end(), ids.begin(), ids.begin() + n);
            n_past += n;
            ok = lab_spec_commit(spec, ctx, 0) == LAB_SPEC_ERR_ARGS && lab_spec_commit(spec, ctx, n + 1) == LAB_SPEC_ERR_ARGS;
            if (kv_end() > n_past) {
                llama_token t = gen.back();
                llama_batch b = llama_batch_get_one(&t, 1);
                ok = ok && lab_spec_process_batch(spec, &b) == LAB_SPEC_ERR_ROLLBACK;
                n_refused++;
            }
        }
        const bool same = gen == want.gen;
        lab_spec_stats st = {};
        lab_spec_get_stats(spec, &st);
        ok = ok && (st.use_ckpt_tgt == 1 || n_refused > 0); // a checkpoint target keeps no rejected drafts
        printf("%s no commit: tokens %s, %d uncommitted batches refused\n", ok && same ? "ok  " : "FAIL",
               same ? "equal" : "differ", n_refused);
        return ok && same;
    }

    int run(const std::vector<llama_token> & p1, const std::vector<llama_token> & p2, int32_t n_predict, int32_t per_kind) {
        const int32_t n_second = 32;
        int n_cases = 0, n_ties = 0, n_partial = 0; // stops in a partly accepted step: the case the test is for
        clear();
        std::vector<std::string> shapes;
        const turn scan = speculate(p1, n_predict, -1, &shapes);
        if (!scan.ok) {
            return die("the scan turn failed");
        }
        int failed = guards(p1, scan, n_predict) ? 0 : 1;
        std::map<std::string, int> seen;
        for (int32_t stop = 1; stop < (int32_t) scan.gen.size(); ++stop) {
            if (per_kind > 0 && seen[shapes[stop]]++ >= per_kind) {
                continue;
            }
            n_cases++;
            n_partial += shapes[stop].rfind("partial", 0) == 0 ? 1 : 0;
            clear();
            const turn t1  = speculate(p1, n_predict, stop);
            const int  end = kv_end();
            turn t2;
            if (t1.ok) {
                t2 = speculate(p2, n_second, -1);
            }
            // the same two turns without speculation, on the tokens the stopped turn kept
            clear();
            std::vector<llama_token> kept = p1;
            kept.insert(kept.end(), t1.gen.begin(), t1.gen.end() - 1);
            turn ref;
            if (feed(p1, false)) {
                bool ok = true;
                for (size_t i = p1.size(); ok && i < kept.size(); ++i) {
                    ok = feed({ kept[i] }, false);
                }
                if (ok) {
                    ref = plain(p2, n_second);
                }
            }
            const size_t n = std::min(t2.gen.size(), ref.gen.size());
            size_t k = 0;
            while (k < n && t2.gen[k] == ref.gen[k]) {
                k++;
            }
            const bool same   = t2.gen == ref.gen;
            const bool tie    = !same && k < ref.margin.size() && ref.margin[k] < 0.25f;
            const bool kv_ok  = end == t1.kv_want && end == (int) kept.size();
            const bool passed = t1.ok && t2.ok && ref.ok && kv_ok && (same || tie);
            failed += passed ? 0 : 1;
            n_ties += tie ? 1 : 0;
            printf("%s token %3d, %-26s KV end %d, kept %zu, turn 2 %s", passed ? "ok  " : "FAIL", (int) stop,
                   (t1.shape + ":").c_str(), end, kept.size(), !t1.ok || !t2.ok ? "failed" : same ? "equal" : "differs");
            if (!same && t2.ok && k < ref.margin.size()) {
                printf(" at token %zu, margin %.3f", k, (double) ref.margin[k]);
            }
            printf("\n");
            fflush(stdout);
        }
        const bool pass = failed == 0 && n_partial > 0;
        printf("stoptest: %s, %d stops (%d in partly accepted steps), %d failed, %d near ties\n", pass ? "PASS" : "FAIL",
               n_cases, n_partial, failed, n_ties);
        return pass ? 0 : 1;
    }
};

int main(int argc, char ** argv) {
    if (argc == 2 && std::string(argv[1]) == "selftest") {
        return selftest();
    }
    std::string model_path, draft_path, mode, prompt_file, out_file;
    llama_lazy_mode lazy = LLAMA_LAZY_MODE_AUTO;
    int32_t n_max = 4, window = 0, n_predict = 200, per_kind = 2;
    const bool stoptest = argc > 1 && std::string(argv[1]) == "stoptest";
    for (int i = stoptest ? 2 : 1; i < argc; i += 2) {
        const std::string a = argv[i];
        if (i + 1 >= argc) {
            return die("missing value for " + a);
        }
        const char * v = argv[i + 1];
        if      (a == "--model")       { model_path  = v; }
        else if (a == "--draft")       { draft_path  = v; }
        else if (a == "--mode")        { mode        = v; }
        else if (a == "--prompt-file") { prompt_file = v; }
        else if (a == "--lazy")        { lazy        = std::string(v) == "on" ? LLAMA_LAZY_MODE_ON : std::string(v) == "off" ? LLAMA_LAZY_MODE_OFF : LLAMA_LAZY_MODE_AUTO; }
        else if (a == "--out")         { out_file    = v; }
        else if (a == "--n-max")       { n_max       = atoi(v); }
        else if (a == "--window")      { window      = atoi(v); }
        else if (a == "--n-predict")   { n_predict   = atoi(v); }
        else if (a == "--per-kind")    { per_kind    = atoi(v); }
        else { return die("unknown argument " + a); }
    }
    if (model_path.empty() || prompt_file.empty() || (mode != "mtp" && mode != "dflash2" && mode != "draft" && (mode != "off" || stoptest)) || n_max < 1 || n_predict < 1) {
        return die("need --model, --prompt-file, --mode off|mtp|dflash2|draft (stoptest: not off), --n-max >= 1 and --n-predict >= 1");
    }
    std::ifstream pf(prompt_file, std::ios::binary);
    std::string prompt((std::istreambuf_iterator<char>(pf)), std::istreambuf_iterator<char>());
    if (prompt.empty()) {
        return die("empty or unreadable prompt file " + prompt_file);
    }

    const std::string answer = "<|im_end|>\n<|im_start|>assistant\n<think>\n\n</think>\n\n";
    if (stoptest) {
        prompt = "<|im_start|>user\n" + prompt + answer;
    }

    lab_spec_params sp = lab_spec_default_params();
    sp.mode       = mode == "mtp" ? LAB_SPEC_MODE_MTP : mode == "draft" ? LAB_SPEC_MODE_DRAFT :
                    mode == "off" ? LAB_SPEC_MODE_OFF : LAB_SPEC_MODE_DFLASH2;
    const bool off = mode == "off"; // plain decoding, the speed baseline
    sp.n_max      = n_max;
    sp.draft_path = draft_path.empty() ? nullptr : draft_path.c_str();

    llama_backend_init();
    llama_model_params mp = llama_model_default_params();
    lab_spec_model_params(&sp, &mp);
    mp.lazy_mode = lazy;
    llama_model * model = llama_model_load_from_file(model_path.c_str(), mp);
    if (model == nullptr) {
        return die("cannot load the model");
    }
    const llama_vocab * vocab = llama_model_get_vocab(model);

    std::vector<llama_token> tokens(prompt.size() + 16);
    const int32_t n_prompt = llama_tokenize(vocab, prompt.data(), (int32_t) prompt.size(), tokens.data(),
                                            (int32_t) tokens.size(), true, true);
    if (n_prompt <= 0) {
        return die("cannot tokenize the prompt");
    }
    tokens.resize(n_prompt);

    llama_context_params cp = llama_context_default_params();
    cp.n_ctx   = (uint32_t) (n_prompt + n_predict + n_max + (stoptest ? 256 : 64));
    cp.n_batch = 512;
    lab_spec_context_params(&sp, model, &cp);
    llama_context * ctx = llama_init_from_model(model, cp);
    if (ctx == nullptr) {
        return die("cannot create the context");
    }
    char err[512] = {};
    lab_spec * spec = off ? nullptr : lab_spec_init(model, ctx, &sp, err, sizeof(err));
    if (spec == nullptr && !off) {
        return die(std::string("lab_spec_init: ") + err);
    }
    llama_sampler * chain = llama_sampler_chain_init(llama_sampler_chain_default_params());
    llama_sampler_chain_add(chain, llama_sampler_init_greedy());

    if (stoptest) {
        const std::string second = "<|im_end|>\n<|im_start|>user\nNow say the same in one short sentence." + answer;
        std::vector<llama_token> tokens2(second.size() + 16);
        tokens2.resize(std::max(0, llama_tokenize(vocab, second.data(), (int32_t) second.size(), tokens2.data(),
                                                  (int32_t) tokens2.size(), false, true)));
        lab_spec_stats st = {};
        lab_spec_get_stats(spec, &st);
        const int rc = stop_test{ ctx, spec, chain, vocab, st.n_max }.run(tokens, tokens2, n_predict, per_kind);
        llama_sampler_free(chain);
        lab_spec_free(spec);
        llama_free(ctx);
        llama_model_free(model);
        llama_backend_free();
        return rc;
    }

    const int32_t n_batch = (int32_t) llama_n_batch(ctx);
    for (int32_t i = 0; i < n_prompt; i += n_batch) {
        llama_batch b = llama_batch_get_one(tokens.data() + i, std::min(n_batch, n_prompt - i));
        if (llama_decode(ctx, b) != 0 || (!off && lab_spec_process_batch(spec, &b) != 0)) {
            return die("prompt decode failed");
        }
    }

    std::vector<llama_token> gen = { llama_sampler_sample(chain, ctx, -1) };
    int32_t n_past = n_prompt;
    std::vector<int32_t> ids(n_max + 2);
    const auto t0 = std::chrono::steady_clock::now();
    while ((int32_t) gen.size() < n_predict && !llama_vocab_is_eog(vocab, gen.back())) {
        if (off) {
            llama_token last = gen.back();
            if (llama_decode(ctx, llama_batch_get_one(&last, 1)) != 0) {
                return die("plain decode failed");
            }
            gen.push_back(llama_sampler_sample(chain, ctx, -1));
            continue;
        }
        int32_t budget = n_predict - (int32_t) gen.size();
        if (window > 0) {
            budget = std::min(budget, window + 1);
        }
        const int32_t n = lab_spec_step(spec, ctx, chain, gen.back(), n_past, budget, ids.data(), (int32_t) ids.size());
        if (n <= 0) {
            return die("lab_spec_step failed: " + std::to_string(n));
        }
        gen.insert(gen.end(), ids.begin(), ids.begin() + n);
        n_past += n;
        if (lab_spec_commit(spec, ctx, n) != 0) {
            return die("lab_spec_commit failed");
        }
    }
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    uint64_t hash = 14695981039346656037ull; // FNV-1a over the token ids
    std::string text;
    for (const llama_token t : gen) {
        hash = (hash ^ (uint32_t) t) * 1099511628211ull;
        char buf[256];
        const int32_t n = llama_token_to_piece(vocab, t, buf, sizeof(buf), 0, true);
        text.append(buf, (size_t) std::max(0, n));
    }
    if (!out_file.empty()) {
        std::ofstream(out_file, std::ios::binary) << text;
    }
    lab_spec_stats st = {};
    if (!off) {
        lab_spec_get_stats(spec, &st);
    }
    // draft-context decodes: a window below n_max must also save the drafting work
    const int32_t n_dft = off ? 0 : llama_perf_context(lab_spec_test_ctx_dft(spec)).n_eval;
    printf("DRAFT decodes=%d steps=%lld\n", (int) n_dft, (long long) st.n_steps);
    // the first draft token comes from a decode n_eval does not count, so a window of 1 leaves about none per step
    const bool window_ok = mode != "mtp" || window != 1 || n_dft < st.n_steps;
    if (!window_ok) {
        printf("window: FAIL, the drafter decoded more than the window asks for\n");
    }
    printf("RESULT mode=%s n_max=%d window=%d tokens=%zu hash=%016llx steps=%lld drafted=%lld accepted=%lld acceptance=%.1f%% tok/s=%.1f\n",
           mode.c_str(), (int) st.n_max, (int) window, gen.size(), (unsigned long long) hash, (long long) st.n_steps,
           (long long) st.n_drafted, (long long) st.n_accepted,
           st.n_drafted > 0 ? 100.0 * (double) st.n_accepted / (double) st.n_drafted : 0.0,
           (double) (gen.size() - 1) / sec);

    llama_sampler_free(chain);
    if (!off) {
        lab_spec_free(spec);
    }
    llama_free(ctx);
    llama_model_free(model);
    llama_backend_free();
    return window_ok ? 0 : 1;
}
