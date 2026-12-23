// test-spec-bridge: greedy speculative decoding through the app bridge's C API (lab_spec_*), as the app runs it.
// Fork-owned file, built only with LLAMA_APP_BRIDGE_TESTS=ON. // wangqi modified 2026-12-22
//
//   test-spec-bridge selftest
//   test-spec-bridge --model T.gguf --mode mtp|dflash2 [--draft D.gguf] --prompt-file P [--n-max 4] [--window 0]
//                    [--n-predict 200] [--out text.txt]
//
// --window caps the draft tokens per step below the loaded n-max, through the step budget as the app does (0 = off).
// The prompt file is used as is; chat markup in it is parsed.
#include "lab-spec-rules.h"
#include "llama-app-bridge.h"
#include "llama.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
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

int main(int argc, char ** argv) {
    if (argc == 2 && std::string(argv[1]) == "selftest") {
        return selftest();
    }
    std::string model_path, draft_path, mode, prompt_file, out_file;
    int32_t n_max = 4, window = 0, n_predict = 200;
    for (int i = 1; i < argc; i += 2) {
        const std::string a = argv[i];
        if (i + 1 >= argc) {
            return die("missing value for " + a);
        }
        const char * v = argv[i + 1];
        if      (a == "--model")       { model_path  = v; }
        else if (a == "--draft")       { draft_path  = v; }
        else if (a == "--mode")        { mode        = v; }
        else if (a == "--prompt-file") { prompt_file = v; }
        else if (a == "--out")         { out_file    = v; }
        else if (a == "--n-max")       { n_max       = atoi(v); }
        else if (a == "--window")      { window      = atoi(v); }
        else if (a == "--n-predict")   { n_predict   = atoi(v); }
        else { return die("unknown argument " + a); }
    }
    if (model_path.empty() || prompt_file.empty() || (mode != "mtp" && mode != "dflash2") || n_max < 1 || n_predict < 1) {
        return die("need --model, --prompt-file, --mode mtp|dflash2, --n-max >= 1 and --n-predict >= 1");
    }
    std::ifstream pf(prompt_file, std::ios::binary);
    const std::string prompt((std::istreambuf_iterator<char>(pf)), std::istreambuf_iterator<char>());
    if (prompt.empty()) {
        return die("empty or unreadable prompt file " + prompt_file);
    }

    lab_spec_params sp = lab_spec_default_params();
    sp.mode       = mode == "mtp" ? LAB_SPEC_MODE_MTP : LAB_SPEC_MODE_DFLASH2;
    sp.n_max      = n_max;
    sp.draft_path = draft_path.empty() ? nullptr : draft_path.c_str();

    llama_backend_init();
    llama_model_params mp = llama_model_default_params();
    lab_spec_model_params(&sp, &mp);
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
    cp.n_ctx   = (uint32_t) (n_prompt + n_predict + n_max + 64);
    cp.n_batch = 512;
    lab_spec_context_params(&sp, model, &cp);
    llama_context * ctx = llama_init_from_model(model, cp);
    if (ctx == nullptr) {
        return die("cannot create the context");
    }
    char err[512] = {};
    lab_spec * spec = lab_spec_init(model, ctx, &sp, err, sizeof(err));
    if (spec == nullptr) {
        return die(std::string("lab_spec_init: ") + err);
    }
    llama_sampler * chain = llama_sampler_chain_init(llama_sampler_chain_default_params());
    llama_sampler_chain_add(chain, llama_sampler_init_greedy());

    const int32_t n_batch = (int32_t) llama_n_batch(ctx);
    for (int32_t i = 0; i < n_prompt; i += n_batch) {
        llama_batch b = llama_batch_get_one(tokens.data() + i, std::min(n_batch, n_prompt - i));
        if (llama_decode(ctx, b) != 0 || lab_spec_process_batch(spec, &b) != 0) {
            return die("prompt decode failed");
        }
    }

    std::vector<llama_token> gen = { llama_sampler_sample(chain, ctx, -1) };
    int32_t n_past = n_prompt;
    std::vector<int32_t> ids(n_max + 2);
    const auto t0 = std::chrono::steady_clock::now();
    while ((int32_t) gen.size() < n_predict && !llama_vocab_is_eog(vocab, gen.back())) {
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
    lab_spec_get_stats(spec, &st);
    // draft-context decodes: a window below n_max must also save the drafting work
    printf("DRAFT decodes=%d steps=%lld\n", (int) llama_perf_context(lab_spec_test_ctx_dft(spec)).n_eval, (long long) st.n_steps);
    printf("RESULT mode=%s n_max=%d window=%d tokens=%zu hash=%016llx steps=%lld drafted=%lld accepted=%lld acceptance=%.1f%% tok/s=%.1f\n",
           mode.c_str(), (int) st.n_max, (int) window, gen.size(), (unsigned long long) hash, (long long) st.n_steps,
           (long long) st.n_drafted, (long long) st.n_accepted,
           st.n_drafted > 0 ? 100.0 * (double) st.n_accepted / (double) st.n_drafted : 0.0,
           (double) (gen.size() - 1) / sec);

    llama_sampler_free(chain);
    lab_spec_free(spec);
    llama_free(ctx);
    llama_model_free(model);
    llama_backend_free();
    return 0;
}
