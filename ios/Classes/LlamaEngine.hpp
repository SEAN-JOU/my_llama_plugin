#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

struct llama_context;
struct llama_model;

class LlamaEngine {
public:
    LlamaEngine();
    ~LlamaEngine();

    LlamaEngine(const LlamaEngine &) = delete;
    LlamaEngine & operator=(const LlamaEngine &) = delete;

    bool loadModel(const std::string & path, int contextSize, int gpuLayers, int threads);

    // backend 指定只用哪個後端：
    //   ""      → llama.cpp 預設（所有 GPU 裝置都可用，依 gpuLayers 卸載）
    //   "cpu"   → 只用 CPU
    //   其他    → 後端名稱（小寫，如 "opencl"、"vulkan"、"metal"），只用該後端的 GPU 裝置；
    //             找不到該後端時回傳 false
    bool loadModel(const std::string & path, int contextSize, int gpuLayers, int threads,
                   const std::string & backend);

    // 目前已載入、具備 GPU 裝置的後端名稱（小寫，不含 cpu）
    static std::vector<std::string> gpuBackends();

    // 以已載入的模型跑一次固定的小測試：處理 promptTokens 個 token 再貪婪生成 genTokens 個。
    // 回傳耗時（毫秒）；失敗或輸出含 NaN/Inf（GPU 驅動算錯）時回傳 -1。
    double benchmark(int promptTokens, int genTokens);

    // 目前模型實際使用的後端（"cpu"、"opencl"…）；未載入時為空字串
    std::string activeBackend();
    std::string generate(const std::string & prompt, int maxTokens, float temperature, int topK, float topP);

    // tokenCallback 每個 token 呼叫一次；回傳 false 可提前中止生成
    void generateStream(
        const std::string & prompt,
        int maxTokens,
        float temperature,
        int topK,
        float topP,
        std::function<bool(const std::string &)> tokenCallback
    );

    void dispose();

private:
    void disposeLocked();
    std::string tokenToPiece(int token) const;

    std::mutex mutex_;
    std::atomic<bool> cancelled_{false};
    llama_model * model_ = nullptr;
    llama_context * ctx_ = nullptr;
    std::string activeBackend_;
};
