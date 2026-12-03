#include "LlamaEngine.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h> // TARGET_OS_SIMULATOR
#endif

#include "core/include/llama.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace {
constexpr int kDefaultContextSize = 2048;
constexpr int kDefaultMaxTokens = 128;
constexpr int kDefaultTopK = 40;
constexpr float kDefaultTemperature = 0.8f;
constexpr float kDefaultTopP = 0.95f;

void ensureBackendInitialized() {
    static const bool initialized = [] {
        std::setlocale(LC_NUMERIC, "C");
        llama_backend_init();
        return true;
    }();
    (void) initialized;
}

int normalizePositive(int value, int fallback) {
    return value > 0 ? value : fallback;
}

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool isGpuDevice(ggml_backend_dev_t dev) {
    const auto type = ggml_backend_dev_type(dev);
    return type == GGML_BACKEND_DEVICE_TYPE_GPU || type == GGML_BACKEND_DEVICE_TYPE_IGPU;
}

std::string backendNameOf(ggml_backend_dev_t dev) {
    return toLower(ggml_backend_reg_name(ggml_backend_dev_backend_reg(dev)));
}

// 指定後端的 GPU 裝置，結尾補 nullptr（llama_model_params::devices 的格式）
std::vector<ggml_backend_dev_t> gpuDevicesOf(const std::string & backend) {
    std::vector<ggml_backend_dev_t> devices;
    for (size_t i = 0; i < ggml_backend_dev_count(); ++i) {
        ggml_backend_dev_t dev = ggml_backend_dev_get(i);
        if (isGpuDevice(dev) && backendNameOf(dev) == backend) {
            devices.push_back(dev);
        }
    }
    devices.push_back(nullptr);
    return devices;
}

// 基準測試用的固定文字，混合中英文，接近實際對話的 token 分佈
constexpr const char * kBenchmarkText =
    "The quick brown fox jumps over the lazy dog. 今天天氣很好，我們去公園散步吧。"
    "Large language models run on phones by quantizing weights and batching the prompt. "
    "請用簡單的句子說明為什麼要每天練習英文會話，並舉出三個例子。";
} // namespace

LlamaEngine::LlamaEngine() {
    ensureBackendInitialized();
}

LlamaEngine::~LlamaEngine() {
    dispose();
}

bool LlamaEngine::loadModel(const std::string & path, int contextSize, int gpuLayers, int threads) {
    return loadModel(path, contextSize, gpuLayers, threads, "");
}

bool LlamaEngine::loadModel(const std::string & path, int contextSize, int gpuLayers, int threads,
                            const std::string & backendIn) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string backend = toLower(backendIn);

    cancelled_.store(false, std::memory_order_relaxed);
    disposeLocked();
    ensureBackendInitialized();

    // 模擬器上的 Metal 只是轉接到主機 GPU，功能不完整，一律走 CPU。
#if defined(TARGET_OS_SIMULATOR) && TARGET_OS_SIMULATOR
    gpuLayers = 0;
#endif

    llama_model_params modelParams = llama_model_default_params();
    modelParams.n_gpu_layers = std::max(0, gpuLayers);

    // 裝置清單：
    //   - gpuLayers == 0 或指定 "cpu"：傳空清單（只有結尾 nullptr）。否則 llama.cpp 仍會把
    //     GPU 裝置掛上 context，大批次時把部分運算丟給 GPU。
    //   - 指定後端名稱：只放該後端的 GPU 裝置。
    //   - 空字串：nullptr，交給 llama.cpp 用所有可用裝置。
    std::vector<ggml_backend_dev_t> devices;
    if (gpuLayers <= 0 || backend == "cpu") {
        gpuLayers = 0;
        devices.push_back(nullptr);
        modelParams.n_gpu_layers = 0;
        modelParams.devices = devices.data();
    } else if (!backend.empty()) {
        devices = gpuDevicesOf(backend);
        if (devices.size() <= 1) {
            return false; // 這支手機沒有這個後端
        }
        modelParams.devices = devices.data();
    }

    llama_model * model = llama_model_load_from_file(path.c_str(), modelParams);
    if (model == nullptr) {
        return false;
    }

    const int nCtx = normalizePositive(contextSize, kDefaultContextSize);

    llama_context_params ctxParams = llama_context_default_params();
    ctxParams.n_ctx              = static_cast<uint32_t>(nCtx);
    ctxParams.n_batch            = std::min(static_cast<uint32_t>(nCtx), 512u);
    ctxParams.n_ubatch           = std::min(ctxParams.n_batch, 512u);
    // AUTO：後端支援才開 flash attention。強制開啟時，不支援的 GPU 後端（如部分 OpenCL/Vulkan
    // 驅動）會把 attention 退回 CPU 執行，反而更慢。
    ctxParams.flash_attn_type    = LLAMA_FLASH_ATTN_TYPE_AUTO;
    ctxParams.offload_kqv        = (gpuLayers > 0);
    ctxParams.type_k             = GGML_TYPE_F16;
    ctxParams.type_v             = GGML_TYPE_F16;
    if (threads > 0) {
        ctxParams.n_threads       = threads;
        ctxParams.n_threads_batch = threads;
    }

    llama_context * ctx = llama_init_from_model(model, ctxParams);
    if (ctx == nullptr) {
        llama_model_free(model);
        return false;
    }

    model_ = model;
    ctx_ = ctx;
    if (gpuLayers <= 0) {
        activeBackend_ = "cpu";
    } else if (!backend.empty()) {
        activeBackend_ = backend;
    } else {
        // 預設裝置選擇：取第一個 GPU 裝置的後端名稱；沒有 GPU 就是 cpu
        activeBackend_ = "cpu";
        for (size_t i = 0; i < ggml_backend_dev_count(); ++i) {
            ggml_backend_dev_t dev = ggml_backend_dev_get(i);
            if (isGpuDevice(dev)) {
                activeBackend_ = backendNameOf(dev);
                break;
            }
        }
    }
    return true;
}

std::vector<std::string> LlamaEngine::gpuBackends() {
    ensureBackendInitialized();
    std::vector<std::string> names;
    for (size_t i = 0; i < ggml_backend_dev_count(); ++i) {
        ggml_backend_dev_t dev = ggml_backend_dev_get(i);
        if (!isGpuDevice(dev)) {
            continue;
        }
        const std::string name = backendNameOf(dev);
        if (std::find(names.begin(), names.end(), name) == names.end()) {
            names.push_back(name);
        }
    }
    return names;
}

std::string LlamaEngine::activeBackend() {
    std::lock_guard<std::mutex> lock(mutex_);
    return model_ != nullptr ? activeBackend_ : std::string();
}

double LlamaEngine::benchmark(int promptTokens, int genTokens) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (model_ == nullptr || ctx_ == nullptr) {
        return -1.0;
    }

    const llama_vocab * vocab = llama_model_get_vocab(model_);
    const int nVocab = llama_vocab_n_tokens(vocab);
    const int nCtx = static_cast<int>(llama_n_ctx(ctx_));
    const int nBatch = static_cast<int>(llama_n_batch(ctx_));

    genTokens = std::max(1, genTokens);
    promptTokens = std::max(8, std::min({promptTokens, nBatch, nCtx - genTokens - 1}));
    if (promptTokens < 8) {
        return -1.0;
    }

    // 重複固定文字直到 token 數夠用
    std::vector<llama_token> tokens;
    const std::string text = kBenchmarkText;
    std::vector<llama_token> chunk(text.size() + 8);
    const int n = llama_tokenize(vocab, text.c_str(), static_cast<int32_t>(text.size()),
                                 chunk.data(), static_cast<int32_t>(chunk.size()), false, true);
    if (n <= 0) {
        return -1.0;
    }
    chunk.resize(static_cast<size_t>(n));
    while (static_cast<int>(tokens.size()) < promptTokens) {
        tokens.insert(tokens.end(), chunk.begin(), chunk.end());
    }
    tokens.resize(static_cast<size_t>(promptTokens));

    auto logitsFinite = [&]() {
        const float * logits = llama_get_logits_ith(ctx_, -1);
        if (logits == nullptr) {
            return false;
        }
        for (int i = 0; i < nVocab; ++i) {
            if (!std::isfinite(logits[i])) {
                return false;
            }
        }
        return true;
    };
    auto argmax = [&]() {
        const float * logits = llama_get_logits_ith(ctx_, -1);
        return static_cast<llama_token>(std::max_element(logits, logits + nVocab) - logits);
    };

    llama_memory_t mem = llama_get_memory(ctx_);

    // 暖機：第一次執行常包含 GPU kernel 編譯、記憶體配置，不計入
    llama_memory_clear(mem, true);
    if (llama_decode(ctx_, llama_batch_get_one(tokens.data(), 8)) != 0) {
        llama_memory_clear(mem, true);
        return -1.0;
    }
    llama_memory_clear(mem, true);

    const auto t0 = std::chrono::steady_clock::now();
    bool ok = llama_decode(ctx_, llama_batch_get_one(tokens.data(), static_cast<int32_t>(tokens.size()))) == 0
              && logitsFinite();
    for (int i = 0; ok && i < genTokens; ++i) {
        llama_token next = argmax();
        ok = llama_decode(ctx_, llama_batch_get_one(&next, 1)) == 0 && logitsFinite();
    }
    const auto t1 = std::chrono::steady_clock::now();

    llama_memory_clear(mem, true);
    if (!ok) {
        return -1.0;
    }
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

std::string LlamaEngine::generate(
    const std::string & prompt,
    int maxTokens,
    float temperature,
    int topK,
    float topP
) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (model_ == nullptr || ctx_ == nullptr || prompt.empty()) {
        return "";
    }

    const llama_vocab * vocab = llama_model_get_vocab(model_);
    if (vocab == nullptr) {
        return "";
    }

    llama_memory_clear(llama_get_memory(ctx_), true);

    int tokenCount = llama_tokenize(
        vocab,
        prompt.c_str(),
        static_cast<int32_t>(prompt.size()),
        nullptr,
        0,
        true,
        true
    );
    if (tokenCount == INT32_MIN) {
        return "";
    }
    if (tokenCount < 0) {
        tokenCount = -tokenCount;
    }
    if (tokenCount <= 0) {
        return "";
    }

    const int nCtx = static_cast<int>(llama_n_ctx(ctx_));
    if (tokenCount >= nCtx) {
        return "";
    }

    std::vector<llama_token> promptTokens(static_cast<size_t>(tokenCount));
    const int encoded = llama_tokenize(
        vocab,
        prompt.c_str(),
        static_cast<int32_t>(prompt.size()),
        promptTokens.data(),
        static_cast<int32_t>(promptTokens.size()),
        true,
        true
    );
    if (encoded < 0) {
        return "";
    }
    promptTokens.resize(static_cast<size_t>(encoded));

    int tokensToGenerate = normalizePositive(maxTokens, kDefaultMaxTokens);
    tokensToGenerate = std::min(tokensToGenerate, nCtx - static_cast<int>(promptTokens.size()));
    if (tokensToGenerate <= 0) {
        return "";
    }

    const float temp = temperature > 0.0f ? temperature : kDefaultTemperature;
    const int k = normalizePositive(topK, kDefaultTopK);
    const float p = topP > 0.0f && topP <= 1.0f ? topP : kDefaultTopP;

    llama_sampler * sampler = llama_sampler_chain_init(llama_sampler_chain_default_params());
    if (sampler == nullptr) {
        return "";
    }

    if (temperature <= 0.0f) {
        llama_sampler_chain_add(sampler, llama_sampler_init_greedy());
    } else {
        llama_sampler_chain_add(sampler, llama_sampler_init_top_k(k));
        llama_sampler_chain_add(sampler, llama_sampler_init_top_p(p, 1));
        llama_sampler_chain_add(sampler, llama_sampler_init_temp(temp));
        llama_sampler_chain_add(sampler, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));
    }

    std::string response;
    llama_batch batch = llama_batch_get_one(promptTokens.data(), static_cast<int32_t>(promptTokens.size()));
    llama_token nextToken = LLAMA_TOKEN_NULL;

    for (int i = 0; i < tokensToGenerate; ++i) {
        if (cancelled_.load(std::memory_order_relaxed)) {
            break;
        }

        if (llama_decode(ctx_, batch) != 0) {
            break;
        }

        nextToken = llama_sampler_sample(sampler, ctx_, -1);
        if (llama_vocab_is_eog(vocab, nextToken)) {
            break;
        }

        response += tokenToPiece(nextToken);
        batch = llama_batch_get_one(&nextToken, 1);
    }

    llama_sampler_free(sampler);
    return response;
}

void LlamaEngine::generateStream(
    const std::string & prompt,
    int maxTokens,
    float temperature,
    int topK,
    float topP,
    std::function<bool(const std::string &)> tokenCallback
) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (model_ == nullptr || ctx_ == nullptr || prompt.empty() || !tokenCallback) {
        return;
    }

    const llama_vocab * vocab = llama_model_get_vocab(model_);
    if (vocab == nullptr) {
        return;
    }

    llama_memory_clear(llama_get_memory(ctx_), true);

    int tokenCount = llama_tokenize(vocab, prompt.c_str(), static_cast<int32_t>(prompt.size()), nullptr, 0, true, true);
    if (tokenCount == INT32_MIN) return;
    if (tokenCount < 0) tokenCount = -tokenCount;
    if (tokenCount <= 0) return;

    const int nCtx = static_cast<int>(llama_n_ctx(ctx_));
    if (tokenCount >= nCtx) return;

    std::vector<llama_token> promptTokens(static_cast<size_t>(tokenCount));
    const int encoded = llama_tokenize(vocab, prompt.c_str(), static_cast<int32_t>(prompt.size()), promptTokens.data(), static_cast<int32_t>(promptTokens.size()), true, true);
    if (encoded < 0) return;
    promptTokens.resize(static_cast<size_t>(encoded));

    int tokensToGenerate = normalizePositive(maxTokens, kDefaultMaxTokens);
    tokensToGenerate = std::min(tokensToGenerate, nCtx - static_cast<int>(promptTokens.size()));
    if (tokensToGenerate <= 0) return;

    const float temp = temperature > 0.0f ? temperature : kDefaultTemperature;
    const int k = normalizePositive(topK, kDefaultTopK);
    const float p = topP > 0.0f && topP <= 1.0f ? topP : kDefaultTopP;

    llama_sampler * sampler = llama_sampler_chain_init(llama_sampler_chain_default_params());
    if (sampler == nullptr) return;

    if (temperature <= 0.0f) {
        llama_sampler_chain_add(sampler, llama_sampler_init_greedy());
    } else {
        llama_sampler_chain_add(sampler, llama_sampler_init_top_k(k));
        llama_sampler_chain_add(sampler, llama_sampler_init_top_p(p, 1));
        llama_sampler_chain_add(sampler, llama_sampler_init_temp(temp));
        llama_sampler_chain_add(sampler, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));
    }

    llama_batch batch = llama_batch_get_one(promptTokens.data(), static_cast<int32_t>(promptTokens.size()));
    llama_token nextToken = LLAMA_TOKEN_NULL;

    for (int i = 0; i < tokensToGenerate; ++i) {
        if (cancelled_.load(std::memory_order_relaxed)) break;
        if (llama_decode(ctx_, batch) != 0) break;

        nextToken = llama_sampler_sample(sampler, ctx_, -1);
        if (llama_vocab_is_eog(vocab, nextToken)) break;

        std::string piece = tokenToPiece(nextToken);
        if (!tokenCallback(piece)) break;

        batch = llama_batch_get_one(&nextToken, 1);
    }

    llama_sampler_free(sampler);
}

void LlamaEngine::dispose() {
    cancelled_.store(true, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(mutex_);
    disposeLocked();
}

void LlamaEngine::disposeLocked() {
    if (ctx_ != nullptr) {
        llama_free(ctx_);
        ctx_ = nullptr;
    }
    if (model_ != nullptr) {
        llama_model_free(model_);
        model_ = nullptr;
    }
    activeBackend_.clear();
}

std::string LlamaEngine::tokenToPiece(int token) const {
    const llama_vocab * vocab = llama_model_get_vocab(model_);
    if (vocab == nullptr) {
        return "";
    }

    char smallBuffer[256];
    int length = llama_token_to_piece(vocab, token, smallBuffer, sizeof(smallBuffer), 0, true);
    if (length >= 0) {
        return std::string(smallBuffer, static_cast<size_t>(length));
    }

    const int required = -length;
    if (required <= 0) {
        return "";
    }

    std::vector<char> buffer(static_cast<size_t>(required));
    length = llama_token_to_piece(vocab, token, buffer.data(), required, 0, true);
    if (length < 0) {
        return "";
    }
    return std::string(buffer.data(), static_cast<size_t>(length));
}
