// llama-app-bridge: see llama-app-bridge.h.
// Fork-owned file: app bridge for llama.cpp audio (TTS / ASR prompts) // wangqi modified 2026-11-24
#include "llama-app-bridge.h"

#include "chat.h"
#include "common.h"
#include "llama.h"
#include "mtmd.h"
#include "../../src/llama-ext.h"
// speculative decoding (lab_spec_*) // wangqi modified 2026-11-24
#include "speculative.h"
#include "gguf.h"
// DFlash2 input rule for untagged drafts // wangqi modified 2026-12-22
#include "lab-spec-rules.h"

#include <algorithm>
#include <cstdio>
// strtoll for the MTP head trunk check // wangqi modified 2026-12-07
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
// target layer list of a DFlash2 draft // wangqi modified 2026-12-07
#include <vector>

namespace {

// copies s into out; returns the length, or LAB_PROMPT_BUF_TOO_SMALL
int32_t lab_copy_out(const std::string & s, char * out, size_t out_size) {
    if (out == nullptr || out_size == 0) {
        return LAB_PROMPT_BUF_TOO_SMALL;
    }
    if (s.size() + 1 > out_size) {
        out[0] = '\0';
        return LAB_PROMPT_BUF_TOO_SMALL;
    }
    std::memcpy(out, s.data(), s.size());
    out[s.size()] = '\0';
    return (int32_t) s.size();
}

std::string lab_str(const char * s) {
    return s ? std::string(s) : std::string();
}

} // namespace

extern "C" int32_t lab_tts_prompt(const struct llama_model * model, struct mtmd_context * mctx,
                                  const char * text, const char * lang, const char * voice,
                                  char * out, size_t out_size) {
    if (model == nullptr || text == nullptr) {
        fprintf(stderr, "%s: model and text are required\n", __func__);
        return LAB_PROMPT_ERROR;
    }
    std::string prompt;
    try {
        // the same call sequence as tools/tts/tts.cpp
        auto tmpls = common_chat_templates_init(model, "");
        prompt = common_chat_get_tts_prompt(tmpls.get(), text, lab_str(lang), lab_str(voice),
            [mctx](const std::string & word) {
                char buf[512];
                return mctx && mtmd_gen_audio_g2p(mctx, word.c_str(), buf, sizeof(buf)) > 0 ? std::string(buf) : std::string();
            });
    } catch (const std::exception & e) {
        fprintf(stderr, "%s: tts template failed: %s\n", __func__, e.what());
        return LAB_PROMPT_ERROR;
    }
    if (prompt.empty()) {
        if (out != nullptr && out_size > 0) {
            out[0] = '\0';
        }
        return LAB_PROMPT_NO_TEMPLATE;
    }
    return lab_copy_out(prompt, out, out_size);
}

namespace {

// the chat inputs of a transcription request, the steps of convert_transcriptions_to_chatcmpl
// (tools/server/server-chat.cpp) and the server defaults of oaicompat_chat_params_parse (jinja, generation
// prompt, reasoning format deepseek)
common_chat_templates_inputs lab_asr_inputs(const common_chat_templates * tmpls, const char * lang,
                                            double audio_seconds, const char * user_context) {
    const std::string language = lab_str(lang);
    std::string prompt         = lab_str(user_context);

    common_chat_prompt_preset preset = common_chat_get_asr_prompt(tmpls, language, 0.0, prompt);
    if (preset.needs_audio_length && audio_seconds > 0.0) {
        preset = common_chat_get_asr_prompt(tmpls, language, audio_seconds, prompt);
    }
    if (prompt.empty() || preset.has_context) {
        prompt = preset.user;
    }
    if (!language.empty() && !preset.has_language) {
        prompt += " (language: " + language + ")";
    }
    const std::string marker = mtmd_default_marker();
    prompt = preset.media_first ? marker + prompt : prompt + marker;

    common_chat_templates_inputs inputs;
    inputs.use_jinja             = true;
    inputs.add_generation_prompt = true;
    inputs.reasoning_format      = COMMON_REASONING_FORMAT_DEEPSEEK;
    if (!preset.system.empty()) {
        common_chat_msg sys;
        sys.role    = "system";
        sys.content = preset.system;
        inputs.messages.push_back(sys);
    }
    common_chat_msg user;
    user.role    = "user";
    user.content = prompt;
    inputs.messages.push_back(user);
    return inputs;
}

} // namespace

extern "C" int32_t lab_asr_prompt(const struct llama_model * model, const char * lang, double audio_seconds,
                                  const char * user_context, char * out, size_t out_size) {
    if (model == nullptr) {
        fprintf(stderr, "%s: model is required\n", __func__);
        return LAB_PROMPT_ERROR;
    }
    try {
        auto tmpls = common_chat_templates_init(model, "");
        const auto inputs = lab_asr_inputs(tmpls.get(), lang, audio_seconds, user_context);
        // the prompt llama-server sends (common_chat_session, server-common.cpp)
        common_chat_session session(tmpls.get(), llama_model_get_vocab(model), inputs);
        return lab_copy_out(session.prompt().str(), out, out_size);
    } catch (const std::exception & e) {
        fprintf(stderr, "%s: asr template failed: %s\n", __func__, e.what());
        return LAB_PROMPT_ERROR;
    }
}

extern "C" int32_t lab_asr_parse(const struct llama_model * model, const char * lang, double audio_seconds,
                                 const char * user_context, const char * generated, char * out, size_t out_size) {
    if (model == nullptr || generated == nullptr) {
        fprintf(stderr, "%s: model and generated text are required\n", __func__);
        return LAB_PROMPT_ERROR;
    }
    try {
        auto tmpls = common_chat_templates_init(model, "");
        const auto inputs = lab_asr_inputs(tmpls.get(), lang, audio_seconds, user_context);
        common_chat_session session(tmpls.get(), llama_model_get_vocab(model), inputs);
        const common_chat_msg & msg = session.finish(common_chat_input(std::string(generated)));
        if (msg.content.empty()) {
            if (out == nullptr || out_size == 0) {
                return LAB_PROMPT_BUF_TOO_SMALL;
            }
            out[0] = '\0';
            return 0;
        }
        return lab_copy_out(msg.content, out, out_size);
    } catch (const std::exception & e) {
        fprintf(stderr, "%s: asr output parse failed: %s\n", __func__, e.what());
        return LAB_PROMPT_ERROR;
    }
}

extern "C" void lab_audio_context_params(const struct llama_model * model, struct llama_context_params * io) {
    if (model == nullptr || io == nullptr) {
        fprintf(stderr, "%s: model and params are required\n", __func__);
        return;
    }
    // the TTS rules of common_init_from_params (common/common.cpp); tools/tts/tts.cpp sets embedding = true
    io->embeddings = true;
    if (llama_model_classifier_free_guidance(model)) {
        io->kv_unified = true;
        io->n_seq_max *= 2;
    }
    if (io->n_batch > io->n_ubatch) {
        io->n_batch = io->n_ubatch;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Speculative decoding (lab_spec_*): a transliteration of examples/speculative-simple/speculative-simple.cpp
// (L33-36 output limits, L54-70 drafter set-up, L132-155 prompt feed, L166-345 the step) on the app's own
// llama_sampler chain. Single sequence (seq 0).
// Fork-owned code: app bridge for Mac speculative decoding // wangqi modified 2026-11-24
// ---------------------------------------------------------------------------------------------------------------

namespace {

constexpr llama_seq_id LAB_SPEC_SEQ = 0;
// a re-decode after a checkpoint restore normally accepts everything; bound the loop so a numerically different
// re-decode can never spin
constexpr int LAB_SPEC_MAX_RESTORES_PER_STEP = 8;

void lab_err(char * err, size_t err_size, const std::string & msg) {
    if (err != nullptr && err_size > 0) {
        snprintf(err, err_size, "%s", msg.c_str());
    }
}

// the draft file's architecture; "" when unreadable
std::string lab_gguf_arch(const std::string & path) {
    gguf_init_params gp = { /* .no_alloc = */ true, /* .ctx = */ nullptr };
    gguf_context * g = gguf_init_from_file(path.c_str(), gp);
    if (g == nullptr) {
        return "";
    }
    std::string arch;
    const int64_t id = gguf_find_key(g, "general.architecture");
    if (id >= 0 && gguf_get_kv_type(g, id) == GGUF_TYPE_STRING) {
        arch = gguf_get_val_str(g, id);
    }
    gguf_free(g);
    return arch;
}

bool lab_ends_with(const std::string & s, const std::string & suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// an unsigned/signed integer key of a GGUF header; -1 when missing or not an integer
// separate MTP head support (arch / nextn / embedding / trunk checks) // wangqi modified 2026-12-07
int64_t lab_gguf_int(const gguf_context * g, const std::string & key) {
    const int64_t id = gguf_find_key(g, key.c_str());
    if (id < 0) {
        return -1;
    }
    switch (gguf_get_kv_type(g, id)) {
        case GGUF_TYPE_UINT8:  return gguf_get_val_u8(g, id);
        case GGUF_TYPE_INT8:   return gguf_get_val_i8(g, id);
        case GGUF_TYPE_UINT16: return gguf_get_val_u16(g, id);
        case GGUF_TYPE_INT16:  return gguf_get_val_i16(g, id);
        case GGUF_TYPE_UINT32: return gguf_get_val_u32(g, id);
        case GGUF_TYPE_INT32:  return gguf_get_val_i32(g, id);
        case GGUF_TYPE_UINT64: return (int64_t) gguf_get_val_u64(g, id);
        case GGUF_TYPE_INT64:  return gguf_get_val_i64(g, id);
        default:               return -1;
    }
}

// MTP mode with a draft_path: the file must be a separate MTP head of the target (upstream loads one as
// `-md <head> --spec-type draft-mtp`). Accepted only when its architecture equals the target's, it declares
// nextn_predict_layers > 0, its embedding length equals the target's n_embd, and it carries no trunk block (every
// blk.N tensor has N >= block_count - nextn). The last two refuse a same-arch full model that has NextN layers of its
// own (Qwen3.5-0.8B for a Qwen3.5-4B target), which a persisted Draft -> MTP switch can leave in draft_path.
// Returns "" when the file is a head; otherwise the reason. arch_out / nextn_out are filled when readable.
// separate MTP head support (arch / nextn / embedding / trunk checks) // wangqi modified 2026-12-07
std::string lab_mtp_head_check(const std::string & path, const llama_model * tgt, std::string & arch_out,
                               int64_t & nextn_out) {
    gguf_init_params gp = { /* .no_alloc = */ true, /* .ctx = */ nullptr };
    gguf_context * g = gguf_init_from_file(path.c_str(), gp);
    if (g == nullptr) {
        return "cannot read the MTP head file: " + path;
    }
    std::string arch;
    const int64_t aid = gguf_find_key(g, "general.architecture");
    if (aid >= 0 && gguf_get_kv_type(g, aid) == GGUF_TYPE_STRING) {
        arch = gguf_get_val_str(g, aid);
    }
    char tgt_arch_buf[128] = { 0 };
    const int32_t tn = llama_model_meta_val_str(tgt, "general.architecture", tgt_arch_buf, sizeof(tgt_arch_buf));
    const std::string tgt_arch = tn > 0 ? std::string(tgt_arch_buf) : std::string();
    arch_out = arch;
    std::string why;
    if (arch.empty() || arch != tgt_arch) {
        why = "MTP head architecture " + (arch.empty() ? std::string("(unknown)") : arch) +
              " does not match the model's " + (tgt_arch.empty() ? std::string("(unknown)") : tgt_arch);
    } else {
        const int64_t nextn = lab_gguf_int(g, arch + ".nextn_predict_layers");
        nextn_out = nextn;
        const int64_t n_embd = lab_gguf_int(g, arch + ".embedding_length");
        const int64_t n_block = lab_gguf_int(g, arch + ".block_count");
        if (nextn <= 0) {
            why = "file is not an MTP head (no nextn_predict_layers)";
        } else if (n_embd <= 0) {
            why = "file is not an MTP head (no embedding_length)";
        } else if (n_embd != (int64_t) llama_model_n_embd(tgt)) {
            why = "file is a full model, not an MTP head (embedding length " + std::to_string(n_embd) +
                  " differs from the model's " + std::to_string(llama_model_n_embd(tgt)) + ")";
        } else if (n_block <= 0) {
            why = "file is not an MTP head (no block_count)";
        } else {
            const int64_t first_head_block = n_block - nextn;
            const int64_t n_tensors = gguf_get_n_tensors(g);
            for (int64_t i = 0; i < n_tensors && why.empty(); ++i) {
                const char * name = gguf_get_tensor_name(g, i);
                if (name == nullptr || std::strncmp(name, "blk.", 4) != 0) {
                    continue;
                }
                const long long blk = std::strtoll(name + 4, nullptr, 10);
                if (blk < first_head_block) {
                    why = "file is a full model, not an MTP head";
                }
            }
        }
    }
    gguf_free(g);
    return why;
}

// DFLASH2 mode: the file must be a DFlash2 draft (arch "dflash" with the selector head, no Markov context: the
// DSpark / LiliCorr heads carry markov_w1, a plain DFlash draft has no selector) that reads layers this target has,
// at this target's width. Upstream asserts / aborts on a misfit draft (GGML_ASSERT target_layer_ids_n > 0,
// GGML_ABORT "DFlash: target layer %d input not extracted", common/speculative.cpp:1049,1258), which would end the
// app, so the header is checked first. The width is checked before the layer range: a draft for another model
// usually fails both, and the width names the mismatch. Returns "" when the draft fits, else the reason;
// block_size_out = dflash.block_size (16 when absent, upstream's default), filled when readable.
// DFlash2 mode: header pre-check // wangqi modified 2026-12-07
std::string lab_dflash2_check(const std::string & path, const llama_model * tgt, int64_t & block_size_out) {
    gguf_init_params gp = { /* .no_alloc = */ true, /* .ctx = */ nullptr };
    gguf_context * g = gguf_init_from_file(path.c_str(), gp);
    if (g == nullptr) {
        return "cannot read the DFlash2 draft file: " + path;
    }
    std::string arch;
    const int64_t aid = gguf_find_key(g, "general.architecture");
    if (aid >= 0 && gguf_get_kv_type(g, aid) == GGUF_TYPE_STRING) {
        arch = gguf_get_val_str(g, aid);
    }
    const int64_t bs = lab_gguf_int(g, "dflash.block_size");
    // clamp the header's block size to a sane range before any int32 cast // wangqi modified 2026-12-07
    block_size_out = bs > 0 ? std::min<int64_t>(bs, 4096) : 16;
    std::string why;
    if (arch != "dflash") {
        why = "file is not a DFlash draft (architecture " + (arch.empty() ? std::string("(unknown)") : arch) + ")";
    } else if (gguf_find_tensor(g, "selector_hidden.weight") < 0 || gguf_find_tensor(g, "markov_w1.weight") >= 0) {
        why = "file is a DFlash draft of another kind, not DFlash2";
    } else {
        std::vector<int64_t> layers;
        const int64_t lid = gguf_find_key(g, "dflash.target_layers");
        // gguf_get_arr_data asserts on a string array: read the element type first // wangqi modified 2026-12-07
        bool layers_not_integer = false;
        if (lid >= 0 && gguf_get_kv_type(g, lid) == GGUF_TYPE_ARRAY) {
            const enum gguf_type t = gguf_get_arr_type(g, lid);
            const bool integer = t == GGUF_TYPE_UINT8 || t == GGUF_TYPE_INT8 || t == GGUF_TYPE_UINT16 ||
                                 t == GGUF_TYPE_INT16 || t == GGUF_TYPE_UINT32 || t == GGUF_TYPE_INT32 ||
                                 t == GGUF_TYPE_UINT64 || t == GGUF_TYPE_INT64;
            layers_not_integer = !integer;
            const size_t n = integer ? gguf_get_arr_n(g, lid) : 0;
            const void * data = integer ? gguf_get_arr_data(g, lid) : nullptr;
            for (size_t i = 0; i < n && data != nullptr; ++i) {
                switch (t) {
                    case GGUF_TYPE_UINT8:  layers.push_back(((const uint8_t  *) data)[i]); break;
                    case GGUF_TYPE_INT8:   layers.push_back(((const int8_t   *) data)[i]); break;
                    case GGUF_TYPE_UINT16: layers.push_back(((const uint16_t *) data)[i]); break;
                    case GGUF_TYPE_INT16:  layers.push_back(((const int16_t  *) data)[i]); break;
                    case GGUF_TYPE_UINT32: layers.push_back(((const uint32_t *) data)[i]); break;
                    case GGUF_TYPE_INT32:  layers.push_back(((const int32_t  *) data)[i]); break;
                    case GGUF_TYPE_UINT64: layers.push_back((int64_t) ((const uint64_t *) data)[i]); break;
                    case GGUF_TYPE_INT64:  layers.push_back(((const int64_t  *) data)[i]); break;
                    default: break;
                }
            }
        }
        const int64_t n_embd     = lab_gguf_int(g, "dflash.embedding_length");
        const int64_t n_embd_tgt = llama_model_n_embd(tgt);
        const int64_t n_layer    = llama_model_n_layer(tgt);
        // a non-integer layer list gets its own reason // wangqi modified 2026-12-07
        if (layers_not_integer) {
            why = "DFlash2 draft's target layer list is not a list of integers";
        } else if (layers.empty()) {
            why = "DFlash2 draft has no target layers";
        } else if (n_embd != n_embd_tgt) {
            why = "DFlash2 draft is for " + std::to_string(n_embd) + "-wide models, this model is " +
                  std::to_string(n_embd_tgt);
        } else {
            for (const int64_t l : layers) {
                if (l < 0 || l >= n_layer) {
                    why = "DFlash2 draft reads layer " + std::to_string(l) + "; the model has " +
                          std::to_string(n_layer);
                    break;
                }
            }
        }
    }
    gguf_free(g);
    return why;
}

// The common_speculative type for a mode and draft file.
// MTP: draft-mtp on the target's own NextN layers, or, when draft_path is set, on that separate MTP head (validated by
// lab_mtp_head_check; an invalid file gives NONE, so the turn runs without speculation). DRAFT: an "*-assistant"
// architecture (gemma4-assistant) is an MTP head that
// shares the target's KV and only runs as draft-mtp (P0b ran it as `-md <assistant> --spec-type draft-mtp`); any
// other file is a standalone model and runs as draft-simple, even when it carries NextN layers of its own (the
// Qwen3.5-0.8B draft does: upstream's GGUF auto-detection, common_speculative_types_from_gguf, would wrongly pick
// draft-mtp for it). DFlash-family drafts ("dflash") run only in DFLASH2 mode, and only the DFlash2 variant
// (lab_dflash2_check). block_size_out (DFLASH2) receives the draft's trained block size.
// tgt argument + MTP head branch; DFLASH2 branch // wangqi modified 2026-12-07
common_speculative_type lab_spec_type(const lab_spec_params & p, const llama_model * tgt, std::string & why,
                                      int64_t * block_size_out = nullptr) {
    // DFlash2 mode // wangqi modified 2026-12-07
    if (p.mode == LAB_SPEC_MODE_DFLASH2) {
        const std::string draft = lab_str(p.draft_path);
        if (draft.empty()) {
            why = "DFlash2 mode needs a draft path";
            return COMMON_SPECULATIVE_TYPE_NONE;
        }
        int64_t block_size = 16;
        why = lab_dflash2_check(draft, tgt, block_size);
        if (block_size_out != nullptr) {
            *block_size_out = block_size;
        }
        return why.empty() ? COMMON_SPECULATIVE_TYPE_DRAFT_DFLASH2 : COMMON_SPECULATIVE_TYPE_NONE;
    }
    if (p.mode == LAB_SPEC_MODE_MTP) {
        const std::string head = lab_str(p.draft_path);
        if (head.empty()) {
            return COMMON_SPECULATIVE_TYPE_DRAFT_MTP;
        }
        std::string arch;
        int64_t nextn = 0;
        why = lab_mtp_head_check(head, tgt, arch, nextn);
        return why.empty() ? COMMON_SPECULATIVE_TYPE_DRAFT_MTP : COMMON_SPECULATIVE_TYPE_NONE;
    }
    if (p.mode != LAB_SPEC_MODE_DRAFT) {
        why = "speculative mode off";
        return COMMON_SPECULATIVE_TYPE_NONE;
    }
    const std::string path = lab_str(p.draft_path);
    if (path.empty()) {
        why = "draft mode needs a draft model path";
        return COMMON_SPECULATIVE_TYPE_NONE;
    }
    const std::string arch = lab_gguf_arch(path);
    if (arch.empty()) {
        why = "cannot read the draft model's architecture: " + path;
        return COMMON_SPECULATIVE_TYPE_NONE;
    }
    // DFlash drafts run in DFLASH2 mode // wangqi modified 2026-12-07
    if (arch == "dflash") {
        why = "use the DFlash2 method for a DFlash draft";
        return COMMON_SPECULATIVE_TYPE_NONE;
    }
    if (lab_ends_with(arch, "-assistant")) {
        return COMMON_SPECULATIVE_TYPE_DRAFT_MTP;
    }
    return COMMON_SPECULATIVE_TYPE_DRAFT_SIMPLE;
}

// MTP mode carries a separate head file
// separate MTP head support // wangqi modified 2026-12-07
bool lab_spec_has_mtp_head(const lab_spec_params & p) {
    return p.mode == LAB_SPEC_MODE_MTP && !lab_str(p.draft_path).empty();
}

// 0 = the default: 3 (upstream) for MTP / DRAFT, 4 for DFLASH2 (the app's DFlash2 default)
// DFlash2 default // wangqi modified 2026-12-07
int32_t lab_spec_n_max(const lab_spec_params & p) {
    if (p.n_max > 0) {
        return p.n_max;
    }
    return p.mode == LAB_SPEC_MODE_DFLASH2 ? 4 : 3;
}

// lab_spec_n_max, clamped in DFLASH2 mode to the draft's block_size - 1 (the block is [id_last, mask x
// (block_size - 1)], common/speculative.cpp:1016,1646), so the target context and the verify batch are sized for
// the draft length the impl will run
// DFlash2 n_max clamp // wangqi modified 2026-12-07
int32_t lab_spec_effective_n_max(const lab_spec_params & p, int64_t block_size) {
    const int32_t n_max = lab_spec_n_max(p);
    if (p.mode != LAB_SPEC_MODE_DFLASH2) {
        return n_max;
    }
    const int32_t cap = (int32_t) std::max<int64_t>(1, block_size - 1);
    if (n_max > cap) {
        fprintf(stderr, "lab_spec: DFlash2 n_max %d clamped to %d (block_size %lld)\n", (int) n_max, (int) cap,
                (long long) block_size);
        return cap;
    }
    return n_max;
}

} // namespace

struct lab_spec {
    common_params                      params;     // the target's params as common sees them (n_ctx, batch, threads, speculative)
    common_speculative_init_result_ptr spec_init;  // owns the draft model / context
    common_speculative               * spec    = nullptr;
    llama_context                    * ctx_tgt = nullptr;
    llama_context                    * ctx_dft = nullptr;
    common_speculative_type            type    = COMMON_SPECULATIVE_TYPE_NONE;

    bool use_ckpt_tgt = false;
    bool use_ckpt_dft = false;
    bool need_begin   = true;

    llama_tokens prompt_tgt; // every token in the target context, by position (LLAMA_TOKEN_NULL for media positions)
    llama_tokens draft;
    common_prompt_checkpoint ckpt;
    common_batch batch_tgt;
    common_batch batch_in;   // the app's llama_batch, mirrored for common_speculative_process

    // the last step until lab_spec_commit ends it // wangqi modified 2026-12-22
    bool      step_open     = false;
    llama_pos step_beg      = 0; // position of the step's id_last
    int32_t   step_count    = 0; // tokens the step returned = valid positions from step_beg on
    bool      step_rejected = false; // rejected drafts follow them in the target KV

    lab_spec_stats stats = {};

    ~lab_spec() {
        if (spec != nullptr) {
            common_speculative_free(spec);
            spec = nullptr;
        }
        spec_init.reset(); // draft context, then draft model
    }
};

extern "C" struct lab_spec_params lab_spec_default_params(void) {
    lab_spec_params p = {};
    p.mode       = LAB_SPEC_MODE_OFF;
    p.n_max      = 3;   // common_params_speculative_draft defaults
    p.n_min      = 0;
    p.p_min      = 0.0f;
    p.draft_path = nullptr;
    p.draft_ngl  = -1;
    return p;
}

extern "C" void lab_spec_model_params(const struct lab_spec_params * p, struct llama_model_params * io) {
    if (p == nullptr || io == nullptr) {
        fprintf(stderr, "%s: params are required\n", __func__);
        return;
    }
    // common_model_params_to_llama: load_mtp when draft-mtp runs on the target's own NextN layers; a separate head
    // supplies the layers itself, so the target's NextN layers are not loaded (memory)
    // no load_mtp with a separate MTP head // wangqi modified 2026-12-07
    if (p->mode == LAB_SPEC_MODE_MTP && !lab_spec_has_mtp_head(*p)) {
        io->load_mtp = true;
    }
}

extern "C" void lab_spec_context_params(const struct lab_spec_params * p, const struct llama_model * tgt,
                                        struct llama_context_params * io) {
    if (p == nullptr || io == nullptr || tgt == nullptr) {
        fprintf(stderr, "%s: params and model are required\n", __func__);
        return;
    }
    if (p->mode == LAB_SPEC_MODE_OFF) {
        return;
    }
    // common_context_params_to_llama: n_rs_seq = need_n_rs_seq() (n_max for the MTP and DFlash families, 0 for
    // draft-simple)
    std::string why;
    // tgt argument; DFlash2 block size, clamped n_max and n_rs_seq // wangqi modified 2026-12-07
    int64_t block_size = 16;
    const common_speculative_type type = lab_spec_type(*p, tgt, why, &block_size);
    const int32_t n_max = lab_spec_effective_n_max(*p, block_size);
    if (type == COMMON_SPECULATIVE_TYPE_DRAFT_MTP || type == COMMON_SPECULATIVE_TYPE_DRAFT_DFLASH2) {
        io->n_rs_seq = (uint32_t) n_max;
    }
    // speculative-simple.cpp:33-36
    const auto limits = common_speculative_get_output_limits((int32_t) io->n_batch, 1, n_max);
    io->n_outputs_max         = limits.total;
    io->n_outputs_max_per_seq = limits.per_seq;
}

extern "C" struct lab_spec * lab_spec_init(struct llama_model * tgt, struct llama_context * ctx_tgt,
                                           const struct lab_spec_params * p, char * err, size_t err_size) {
    if (tgt == nullptr || ctx_tgt == nullptr || p == nullptr) {
        lab_err(err, err_size, "model, context and params are required");
        return nullptr;
    }
    std::string why;
    // tgt argument; the NextN check applies only without a separate head; DFlash2 block size // wangqi modified 2026-12-07
    int64_t block_size = 16;
    const common_speculative_type type = lab_spec_type(*p, tgt, why, &block_size);
    const bool dflash2 = type == COMMON_SPECULATIVE_TYPE_DRAFT_DFLASH2;
    if (type == COMMON_SPECULATIVE_TYPE_NONE) {
        lab_err(err, err_size, why);
        return nullptr;
    }
    const bool mtp_head = lab_spec_has_mtp_head(*p);
    if (mtp_head && llama_model_n_layer_nextn(tgt) > 0) {
        fprintf(stderr, "lab_spec: the model has NextN layers of its own; drafting with the attached MTP head\n");
    }
    if (p->mode == LAB_SPEC_MODE_MTP && !mtp_head && llama_model_n_layer_nextn(tgt) <= 0) {
        lab_err(err, err_size, "the model has no NextN (MTP) layers, or they were not loaded (load_mtp)");
        return nullptr;
    }

    std::unique_ptr<lab_spec> s(new lab_spec());
    try {
        auto & cp = s->params;
        // the target as common_init_from_params would have set it up; the draft context copies these
        // (common_base_params_to_speculative)
        cp.n_ctx      = (int32_t) llama_n_ctx(ctx_tgt);
        cp.n_batch    = (int32_t) llama_n_batch(ctx_tgt);
        cp.n_ubatch   = (int32_t) llama_n_ubatch(ctx_tgt);
        cp.n_parallel = 1;
        cp.cpuparams.n_threads       = llama_n_threads(ctx_tgt);
        cp.cpuparams_batch.n_threads = llama_n_threads_batch(ctx_tgt);
        cp.fit_params = false;
        // common_model_params_to_llama overwrites use_extra_bufts, so pass the library default on: a draft model on the
        // CPU must not be repacked into RAM on an iOS device either // wangqi modified 2026-12-22
        cp.no_extra_bufts = !llama_model_default_params().use_extra_bufts;
        cp.speculative.types       = { type };
        // DFlash2 n_max clamp // wangqi modified 2026-12-07
        cp.speculative.draft.n_max = lab_spec_effective_n_max(*p, block_size);
        cp.speculative.draft.n_min = std::max(0, p->n_min);
        cp.speculative.draft.p_min = p->p_min;
        // a separate MTP head loads like a draft model (common_speculative_init_result: has_dft() + draft-mtp ->
        // ctx_type MTP, load_mtp from the type), the server's `-md <head> --spec-type draft-mtp` path
        // MTP head and DFlash2 draft load as the draft model // wangqi modified 2026-12-07
        if (p->mode == LAB_SPEC_MODE_DRAFT || mtp_head || dflash2) {
            cp.speculative.draft.mparams.path = lab_str(p->draft_path);
            cp.speculative.draft.n_gpu_layers = p->draft_ngl;
        }

        // speculative-simple.cpp:54-66
        common_params params_dft = common_base_params_to_speculative(cp);
        s->spec_init = common_speculative_init_from_params(params_dft, tgt, ctx_tgt);
        s->ctx_dft   = s->spec_init->context();
        if (s->ctx_dft == nullptr) {
            // MTP head and DFlash2 messages // wangqi modified 2026-12-07
            lab_err(err, err_size, p->mode == LAB_SPEC_MODE_DRAFT
                    ? "failed to load the draft model or create its context: " + lab_str(p->draft_path)
                    : dflash2  ? "failed to load the DFlash2 draft or create its context: " + lab_str(p->draft_path)
                    : mtp_head ? "failed to load the MTP head or create its context: " + lab_str(p->draft_path)
                               : "failed to create the MTP context");
            return nullptr;
        }
        // the loaded draft must be the DFlash2 variant with the target's vocabulary and a mask token, checked here
        // because the impl constructor asserts on them (common_speculative_init would end the app)
        // DFlash2 loaded-draft checks // wangqi modified 2026-12-07
        if (dflash2) {
            const llama_model * dft = s->spec_init->model();
            if (dft == nullptr || llama_model_dflash_variant(dft) != LLAMA_DFLASH_VARIANT_DFLASH2) {
                lab_err(err, err_size, "file is a DFlash draft of another kind, not DFlash2");
                return nullptr;
            }
            const llama_vocab * vocab_dft = llama_model_get_vocab(dft);
            if (llama_vocab_n_tokens(vocab_dft) != llama_vocab_n_tokens(llama_model_get_vocab(tgt)) ||
                !common_speculative_are_compatible(tgt, dft)) {
                lab_err(err, err_size, "the DFlash2 draft's vocabulary does not match the model's");
                return nullptr;
            }
            if (llama_vocab_mask(vocab_dft) < 0) {
                lab_err(err, err_size, "DFlash2 draft has no mask token");
                return nullptr;
            }
        }
        if (p->mode == LAB_SPEC_MODE_DRAFT && type == COMMON_SPECULATIVE_TYPE_DRAFT_SIMPLE &&
            !common_speculative_are_compatible(tgt, s->spec_init->model())) {
            lab_err(err, err_size, "the draft model's vocabulary does not match the target's");
            return nullptr;
        }
        cp.speculative.draft.ctx_tgt = ctx_tgt;
        cp.speculative.draft.ctx_dft = s->ctx_dft;

        // speculative-simple.cpp:69-70 (the probe clears the target memory: nothing may be decoded on it yet)
        s->use_ckpt_tgt = common_context_can_seq_rm(ctx_tgt)    == COMMON_CONTEXT_SEQ_RM_TYPE_FULL;
        s->use_ckpt_dft = common_context_can_seq_rm(s->ctx_dft) == COMMON_CONTEXT_SEQ_RM_TYPE_FULL;

        // speculative-simple.cpp:119-129
        s->spec = common_speculative_init(cp.speculative, 1);
        if (s->spec == nullptr) {
            lab_err(err, err_size, "failed to initialize speculative decoding");
            return nullptr;
        }
        // Qwen4-35B-A3B drafts converted before dflash.target_feature_tap existed read the attention input without
        // saying so; with the default layer input the output is right but few drafts are accepted
        // attention input for untagged Qwen4-35B-A3B drafts // wangqi modified 2026-12-22
        if (dflash2) {
            char tap[32]   = { 0 };
            char arch[128] = { 0 };
            const bool has_tap = llama_model_meta_val_str(s->spec_init->model(), "dflash.target_feature_tap", tap, sizeof(tap)) >= 0;
            llama_model_meta_val_str(tgt, "general.architecture", arch, sizeof(arch));
            if (lab_dflash2_needs_attn_input(has_tap, arch, llama_model_n_embd(tgt), llama_model_n_layer(tgt))) {
                if (llama_set_embeddings_layer_inp_attn(ctx_tgt, true)) {
                    fprintf(stderr, "lab_spec: the DFlash2 draft names no target input; using the attention input (Qwen4-35B-A3B)\n");
                } else {
                    fprintf(stderr, "lab_spec: warning: the model does not expose its attention input; the DFlash2 draft runs on the layer input\n");
                }
            }
        }
    } catch (const std::exception & e) {
        lab_err(err, err_size, std::string("speculative init failed: ") + e.what());
        return nullptr;
    }

    s->ctx_tgt   = ctx_tgt;
    s->type      = type;
    s->batch_tgt = common_batch(ctx_tgt);
    s->batch_in  = common_batch(ctx_tgt);
    s->prompt_tgt.reserve(llama_n_ctx(ctx_tgt));
    s->stats.type         = (int32_t) type;
    s->stats.use_ckpt_tgt = s->use_ckpt_tgt ? 1 : 0;
    s->stats.use_ckpt_dft = s->use_ckpt_dft ? 1 : 0;
    s->stats.n_max        = common_speculative_n_max(s->spec);
    // success log for a separate MTP head // wangqi modified 2026-12-07
    if (mtp_head) {
        char arch_buf[128] = { 0 };
        llama_model_meta_val_str(tgt, "general.architecture", arch_buf, sizeof(arch_buf));
        const std::string head_path = lab_str(p->draft_path);
        const size_t slash = head_path.find_last_of('/');
        const std::string head_file = slash == std::string::npos ? head_path : head_path.substr(slash + 1);
        const int32_t head_nextn = s->spec_init->model() != nullptr ? llama_model_n_layer_nextn(s->spec_init->model()) : 0;
        fprintf(stderr, "lab_spec: MTP head %s (arch %s, nextn %d)\n", head_file.c_str(), arch_buf, (int) head_nextn);
    }
    // success log for a DFlash2 draft // wangqi modified 2026-12-07
    if (dflash2) {
        const std::string draft_path = lab_str(p->draft_path);
        const size_t slash = draft_path.find_last_of('/');
        const std::string draft_file = slash == std::string::npos ? draft_path : draft_path.substr(slash + 1);
        fprintf(stderr, "lab_spec: DFlash2 draft %s (block_size %lld, n_max %d, target layers %u)\n", draft_file.c_str(),
                (long long) block_size, (int) s->stats.n_max,
                (unsigned) llama_model_target_layer_ids_n(s->spec_init->model()));
    }
    return s.release();
}

// the draft context, for test-spec-bridge only (declared there, not in the header) // wangqi modified 2026-12-22
llama_context * lab_spec_test_ctx_dft(lab_spec * spec) {
    return spec != nullptr ? spec->ctx_dft : nullptr;
}

extern "C" void lab_spec_free(struct lab_spec * spec) {
    delete spec;
}

// the single rollback of a step, see the header // wangqi modified 2026-12-22
extern "C" int32_t lab_spec_commit(struct lab_spec * spec, struct llama_context * ctx_tgt, int32_t n_keep) {
    if (spec == nullptr || spec->spec == nullptr || ctx_tgt == nullptr || ctx_tgt != spec->ctx_tgt ||
        !spec->step_open || n_keep < 1 || n_keep > spec->step_count) {
        return LAB_SPEC_ERR_ARGS;
    }
    const llama_pos end = spec->step_beg + n_keep;

    // the drafter goes on from the last kept token; its target rows are valid until the next target decode
    try {
        common_speculative_accept(spec->spec, LAB_SPEC_SEQ, (uint16_t) (n_keep - 1));
    } catch (const std::exception & e) {
        fprintf(stderr, "%s: %s\n", __func__, e.what());
        return LAB_SPEC_ERR_PROCESS;
    }
    if ((size_t) end < spec->prompt_tgt.size()) {
        spec->prompt_tgt.resize(end);
    }
    if (spec->ctx_dft != nullptr) {
        llama_memory_seq_rm(llama_get_memory(spec->ctx_dft), LAB_SPEC_SEQ, end, -1);
    }
    llama_memory_t mem = llama_get_memory(ctx_tgt);
    if (llama_memory_seq_pos_max(mem, LAB_SPEC_SEQ) + 1 > end && !llama_memory_seq_rm(mem, LAB_SPEC_SEQ, end, -1)) {
        fprintf(stderr, "%s: the target refused to roll back to %d\n", __func__, (int) end);
        // rejected drafts stay an error for every later call; accepted ones (checkpoint target) are the known limit
        spec->step_open = spec->step_rejected;
        return LAB_SPEC_ERR_ROLLBACK;
    }
    spec->step_open = false;
    return 0;
}

extern "C" int32_t lab_spec_process_batch(struct lab_spec * spec, const struct llama_batch * batch) {
    if (spec == nullptr || batch == nullptr || batch->token == nullptr || batch->n_tokens <= 0) {
        return LAB_SPEC_ERR_ARGS;
    }
    // the target has just decoded this batch on top of rejected drafts // wangqi modified 2026-12-22
    if (spec->step_open && spec->step_rejected) {
        fprintf(stderr, "%s: the last step was not committed, the target KV holds rejected drafts\n", __func__);
        return LAB_SPEC_ERR_ROLLBACK;
    }
    spec->step_open = false;
    // speculative-simple.cpp:132-144, with the app's own batch (token entries only; mtmd media is decoded through
    // mtmd_helper_eval_chunks and never reaches here, the app runs such turns without speculation)
    auto & b = spec->batch_in;
    b.clear();
    // positions of a batch without its own: prompt_tgt grows inside the loop, so take its size once // wangqi modified 2026-12-22
    const llama_pos pos_beg = (llama_pos) spec->prompt_tgt.size();
    for (int32_t i = 0; i < batch->n_tokens; ++i) {
        const llama_pos    pos = batch->pos ? batch->pos[i] : pos_beg + i;
        const llama_seq_id sid = (batch->seq_id && batch->n_seq_id && batch->n_seq_id[i] > 0) ? batch->seq_id[i][0] : LAB_SPEC_SEQ;
        const bool         out = batch->logits ? batch->logits[i] != 0 : (i == batch->n_tokens - 1);
        b.add(batch->token[i], pos, sid, out);
        if (sid == LAB_SPEC_SEQ && pos >= 0) {
            if ((size_t) pos < spec->prompt_tgt.size()) {
                spec->prompt_tgt.resize(pos);
            }
            while ((llama_pos) spec->prompt_tgt.size() < pos) {
                spec->prompt_tgt.push_back(LLAMA_TOKEN_NULL);
            }
            spec->prompt_tgt.push_back(batch->token[i]);
        }
    }
    try {
        if (!common_speculative_process(spec->spec, b)) {
            fprintf(stderr, "%s: failed to process the batch on the drafter\n", __func__);
            return LAB_SPEC_ERR_PROCESS;
        }
    } catch (const std::exception & e) {
        fprintf(stderr, "%s: %s\n", __func__, e.what());
        return LAB_SPEC_ERR_PROCESS;
    }
    spec->need_begin = true;
    return 0;
}

extern "C" void lab_spec_seq_rm(struct lab_spec * spec, int32_t p0, int32_t p1) {
    if (spec == nullptr) {
        return;
    }
    // an uncommitted step: a cut inside its tokens commits it there; it is over once the target no longer holds
    // anything after them // wangqi modified 2026-12-22
    if (spec->step_open) {
        const llama_pos end = spec->step_beg + spec->step_count;
        if (p0 > spec->step_beg && p0 <= end && p1 < 0) {
            lab_spec_commit(spec, spec->ctx_tgt, p0 - spec->step_beg);
        } else if (p0 < 0 || llama_memory_seq_pos_max(llama_get_memory(spec->ctx_tgt), LAB_SPEC_SEQ) < end) {
            spec->step_open = false;
        }
    }
    if (spec->ctx_dft != nullptr) {
        llama_memory_seq_rm(llama_get_memory(spec->ctx_dft), LAB_SPEC_SEQ, p0 < 0 ? -1 : p0, p0 < 0 ? -1 : p1);
    }
    if (p0 < 0) {
        spec->prompt_tgt.clear();
    } else if (p1 < 0) {
        if ((size_t) p0 < spec->prompt_tgt.size()) {
            spec->prompt_tgt.resize(p0);
        }
    } else if ((size_t) p0 < spec->prompt_tgt.size()) {
        // a hole in the middle: positions shift on the target, the token list no longer maps; drop the tail
        spec->prompt_tgt.resize(p0);
    }
    spec->draft.clear();
    spec->ckpt.clear();
    spec->need_begin = true;
}

extern "C" int32_t lab_spec_step(struct lab_spec * spec, struct llama_context * ctx_tgt, struct llama_sampler * chain,
                                 int32_t id_last, int32_t n_past, int32_t n_budget, int32_t * out_ids, int32_t cap) {
    if (spec == nullptr || spec->spec == nullptr || ctx_tgt == nullptr || ctx_tgt != spec->ctx_tgt ||
        chain == nullptr || out_ids == nullptr || n_past < 0) {
        return LAB_SPEC_ERR_ARGS;
    }
    if (cap < spec->stats.n_max + 1) {
        return LAB_SPEC_ERR_CAP;
    }
    // never decode on top of an uncommitted step: n_past says how much of it the caller kept // wangqi modified 2026-12-22
    if (spec->step_open && lab_spec_commit(spec, ctx_tgt, n_past - spec->step_beg) != 0) {
        fprintf(stderr, "%s: the last step (%d tokens at %d) cannot be committed to n_past %d\n", __func__,
                (int) spec->step_count, (int) spec->step_beg, (int) n_past);
        return LAB_SPEC_ERR_ROLLBACK;
    }
    llama_context * ctx_dft = spec->ctx_dft;
    auto & prompt_tgt = spec->prompt_tgt;
    auto & draft      = spec->draft;
    auto & ckpt       = spec->ckpt;
    auto & batch_tgt  = spec->batch_tgt;
    const llama_vocab * vocab = llama_model_get_vocab(llama_get_model(ctx_tgt));

    // the target KV holds n_past positions; the drafter's token list follows it (id_last is not in it yet)
    if ((size_t) n_past < prompt_tgt.size()) {
        prompt_tgt.resize(n_past);
    }
    while ((int32_t) prompt_tgt.size() < n_past) {
        prompt_tgt.push_back(LLAMA_TOKEN_NULL);
    }
    if (spec->need_begin) {
        // speculative-simple.cpp:155, once per run of target decodes the drafter has seen
        common_speculative_begin(spec->spec, LAB_SPEC_SEQ, prompt_tgt);
        spec->need_begin = false;
    }
    draft.clear();

    llama_pos pos = n_past;
    int restores = 0;
    // review fix E-M1: count the first pass, not the forced re-decode // wangqi modified 2026-11-25
    // a pass that re-decodes the accepted drafts after a checkpoint restore was counted on its first pass, so it
    // does not count again (the app's acceptance kill switch reads these stats)
    bool redecode = false;

    try {
        while (true) {
            // speculative-simple.cpp:175-224
            // review fix E-M2: a re-decode may hold no accepted draft; it never drafts // wangqi modified 2026-11-25
            if (!redecode) {
                ckpt.update_pos(
                        prompt_tgt.size(),
                        llama_memory_seq_pos_min(llama_get_memory(ctx_tgt), LAB_SPEC_SEQ),
                        llama_memory_seq_pos_max(llama_get_memory(ctx_tgt), LAB_SPEC_SEQ));

                if (spec->use_ckpt_dft) {
                    ckpt.update_dft(ctx_dft, LAB_SPEC_SEQ, LLAMA_STATE_SEQ_FLAGS_PARTIAL_ONLY);
                }

                // the max draft that fits the remaining context and the caller's budget
                int n_draft_max = (int) llama_n_ctx(ctx_tgt) - pos - 2;
                if (n_budget >= 0) {
                    n_draft_max = std::min(n_draft_max, n_budget - 1);
                }
                n_draft_max = std::max(n_draft_max, 0);

                if (n_draft_max > 0) {
                    common_speculative_get_draft_params(spec->spec, LAB_SPEC_SEQ) = {
                        /* .drafting   = */ true,
                        /* .n_max      = */ n_draft_max,
                        /* .pos0       = */ pos,
                        /* .id_last    = */ id_last,
                        /* .prompt     = */ &prompt_tgt,
                        /* .result     = */ &draft,
                    };
                    common_speculative_draft(spec->spec);
                }
                if ((int) draft.size() > n_draft_max) {
                    draft.resize(n_draft_max);
                }

                if (!draft.empty() && spec->use_ckpt_tgt) {
                    ckpt.update_tgt(ctx_tgt, LAB_SPEC_SEQ, LLAMA_STATE_SEQ_FLAGS_PARTIAL_ONLY);
                }

                if (ctx_dft) {
                    if (spec->use_ckpt_dft && !ckpt.load_dft(ctx_dft, LAB_SPEC_SEQ, LLAMA_STATE_SEQ_FLAGS_PARTIAL_ONLY)) {
                        fprintf(stderr, "%s: draft checkpoint restore failed\n", __func__);
                        return LAB_SPEC_ERR_CKPT;
                    }
                    llama_memory_seq_rm(llama_get_memory(ctx_dft), LAB_SPEC_SEQ, ckpt.pos_max + 1, -1);
                }
            } else if (spec->use_ckpt_tgt && ckpt.empty()) {
                return LAB_SPEC_ERR_CKPT;
            }

            // speculative-simple.cpp:227-238: [id_last, draft0, ..., draftN-1], every row an output
            batch_tgt.clear();
            batch_tgt.add(id_last, pos, LAB_SPEC_SEQ, true);
            for (size_t i = 0; i < draft.size(); ++i) {
                batch_tgt.add(draft[i], pos + 1 + (llama_pos) i, LAB_SPEC_SEQ, true);
            }
            const int32_t rc = llama_process(ctx_tgt, LLAMA_PROCESS_TYPE_DECODE, batch_tgt.get());
            if (rc != 0) {
                fprintf(stderr, "%s: target decode failed rc=%d at pos %d\n", __func__, rc, (int) pos);
                return LAB_SPEC_ERR_DECODE;
            }

            // speculative-simple.cpp:241-244
            if (!common_speculative_process(spec->spec, batch_tgt)) {
                fprintf(stderr, "%s: failed to process the verify batch on the drafter\n", __func__);
                return LAB_SPEC_ERR_PROCESS;
            }

            // speculative-simple.cpp:247-250: keep the chain's state when a partial acceptance may roll it back
            llama_sampler * chain_save = spec->use_ckpt_tgt ? llama_sampler_clone(chain) : nullptr;
            if (spec->use_ckpt_tgt && chain_save == nullptr) {
                fprintf(stderr, "%s: the sampler chain cannot be cloned; no rollback possible\n", __func__);
                return LAB_SPEC_ERR_ARGS;
            }

            const size_t n_draft = draft.size();

            // common_sampler_sample_and_accept_n (common/sampling.cpp:698-730) on the app's chain:
            // llama_sampler_sample applies the chain to row i and accepts the token into it
            llama_tokens ids;
            ids.reserve(n_draft + 1);
            size_t i = 0;
            size_t n_match = 0;
            for (; i < n_draft; ++i) {
                const llama_token id = llama_sampler_sample(chain, ctx_tgt, (int32_t) i);
                ids.push_back(id);
                if (draft[i] != id) {
                    break;
                }
                n_match++;
                // review fix E-M2: stop on any EOG, incl. the last draft // wangqi modified 2026-11-25
                // an EOG ends the step as a partial accept: nothing is sampled or decoded after it, so it is the
                // step's last token and never sits in the target KV (a hybrid target cannot trim a token after it)
                if (llama_vocab_is_eog(vocab, id)) {
                    break;
                }
            }
            if (i == n_draft) {
                ids.push_back(llama_sampler_sample(chain, ctx_tgt, (int32_t) i));
            }

            // speculative-simple.cpp:271-294: partial acceptance on a context without partial seq_rm
            if (spec->use_ckpt_tgt && ids.size() - 1 < n_draft) {
                if (++restores > LAB_SPEC_MAX_RESTORES_PER_STEP) {
                    if (chain_save) {
                        llama_sampler_free(chain_save);
                    }
                    fprintf(stderr, "%s: the step did not settle after %d restores\n", __func__, restores - 1);
                    return LAB_SPEC_ERR_CKPT;
                }
                spec->stats.n_restores++;
                // review fix E-M1, E-M2: count the first pass; re-decode only the accepted drafts
                // wangqi modified 2026-11-25
                if (!redecode) {
                    spec->stats.n_drafted  += (int64_t) n_draft;
                    spec->stats.n_accepted += (int64_t) n_match;
                }
                redecode = true;

                // the last token (the correction, or the EOG the run stopped on) comes back as the re-decode's
                // bonus sample from the restored chain and is never decoded
                ids.pop_back();
                draft = std::move(ids);

                if (!ckpt.load_tgt(ctx_tgt, LAB_SPEC_SEQ, LLAMA_STATE_SEQ_FLAGS_PARTIAL_ONLY)) {
                    if (chain_save) {
                        llama_sampler_free(chain_save);
                    }
                    fprintf(stderr, "%s: target checkpoint restore failed\n", __func__);
                    return LAB_SPEC_ERR_CKPT;
                }
                llama_memory_seq_rm(llama_get_memory(ctx_tgt), LAB_SPEC_SEQ, ckpt.pos_max + 1, -1);

                if (ctx_dft) {
                    if (!ckpt.load_dft(ctx_dft, LAB_SPEC_SEQ, LLAMA_STATE_SEQ_FLAGS_PARTIAL_ONLY)) {
                        if (chain_save) {
                            llama_sampler_free(chain_save);
                        }
                        fprintf(stderr, "%s: draft checkpoint restore failed\n", __func__);
                        return LAB_SPEC_ERR_CKPT;
                    }
                    llama_memory_seq_rm(llama_get_memory(ctx_dft), LAB_SPEC_SEQ, ckpt.pos_max + 1, -1);
                }

                prompt_tgt.resize(ckpt.n_tokens);

                // the reference swaps its sampler object for the saved clone (smpl = std::move(smpl_save)); the
                // app owns its chain pointer, so the saved state moves into it instead: both are the same sampler
                // type (iface), only the state (ctx) is exchanged, then the advanced state is freed
                if (chain_save) {
                    std::swap(chain->ctx, chain_save->ctx);
                    llama_sampler_free(chain_save);
                }

                pos = (llama_pos) prompt_tgt.size();
                continue;
            }
            if (chain_save) {
                llama_sampler_free(chain_save);
            }

            // speculative-simple.cpp:296-341: full acceptance
            // common_speculative_accept and the seq_rm of both contexts moved to lab_spec_commit: only the caller
            // knows how many tokens it keeps // wangqi modified 2026-12-22
            spec->stats.n_steps++;
            // review fix E-M1: a forced re-decode was counted on its first pass // wangqi modified 2026-11-25
            if (!redecode) {
                spec->stats.n_drafted  += (int64_t) n_draft;
                spec->stats.n_accepted += (int64_t) n_match;
            }

            // open the step for lab_spec_commit // wangqi modified 2026-12-22
            spec->step_open     = true;
            spec->step_beg      = pos;
            spec->step_count    = (int32_t) ids.size();
            spec->step_rejected = n_draft + 1 > ids.size();

            for (size_t k = 0; k < ids.size(); ++k) {
                prompt_tgt.push_back(id_last);
                id_last = ids[k];
            }

            draft.clear();

            if ((int32_t) ids.size() > cap) {
                return LAB_SPEC_ERR_CAP;
            }
            for (size_t k = 0; k < ids.size(); ++k) {
                out_ids[k] = ids[k];
            }
            return (int32_t) ids.size();
        }
    } catch (const std::exception & e) {
        fprintf(stderr, "%s: %s\n", __func__, e.what());
        return LAB_SPEC_ERR_PROCESS;
    }
}

extern "C" void lab_spec_get_stats(const struct lab_spec * spec, struct lab_spec_stats * out) {
    if (out == nullptr) {
        return;
    }
    if (spec == nullptr) {
        *out = {};
        return;
    }
    *out = spec->stats;
}
