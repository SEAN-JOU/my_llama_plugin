#include <jni.h>

#include <android/log.h>
#include <dlfcn.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "LlamaEngine.hpp"
#include "core/include/llama.h"

#ifndef MY_LLAMA_CPU_MODULES
#define MY_LLAMA_CPU_MODULES
#endif
#ifndef MY_LLAMA_GPU_MODULES
#define MY_LLAMA_GPU_MODULES
#endif

#define LOG_TAG "my_llama_plugin"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

namespace {
LlamaEngine g_engine;

// CMake 產生的後端模組清單（見 CMakeLists.txt）
const char * const kCpuModules[] = { MY_LLAMA_CPU_MODULES nullptr };
const char * const kGpuModules[] = { MY_LLAMA_GPU_MODULES nullptr };

std::once_flag g_backendsOnce;
std::string g_backendSummary;

void androidLog(ggml_log_level level, const char * text, void * /* user */) {
    if (level == GGML_LOG_LEVEL_ERROR) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "%s", text);
    } else if (level == GGML_LOG_LEVEL_WARN) {
        __android_log_print(ANDROID_LOG_WARN, LOG_TAG, "%s", text);
    }
}

// 用 dlopen 檔名載入（不帶路徑）：Android 會從 APK 內的 lib/<abi>/ 找，
// 不需要 extractNativeLibs=true。
void loadBackends() {
    llama_log_set(androidLog, nullptr);

    // CPU：每個變體都有 ggml_backend_score()，會檢查這支手機的 CPU 功能，
    // 不支援回傳 0，支援的話功能越多分數越高。挑最高分的載入。
    using score_fn_t = int (*)();
    const char * bestCpu = nullptr;
    int bestScore = 0;
    for (const char * const * name = kCpuModules; *name != nullptr; ++name) {
        void * handle = dlopen(*name, RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr) {
            LOGW("skip %s: %s", *name, dlerror());
            continue;
        }
        auto score = reinterpret_cast<score_fn_t>(dlsym(handle, "ggml_backend_score"));
        const int s = score != nullptr ? score() : 0;
        dlclose(handle);
        if (s > bestScore) {
            bestScore = s;
            bestCpu = *name;
        }
    }
    if (bestCpu == nullptr || ggml_backend_load(bestCpu) == nullptr) {
        LOGW("no usable CPU backend module");
    } else {
        LOGI("CPU backend: %s (score %d)", bestCpu, bestScore);
    }

    // GPU：載入失敗（例如手機沒有 libOpenCL.so）就略過
    std::string gpus;
    for (const char * const * name = kGpuModules; *name != nullptr; ++name) {
        if (ggml_backend_load(*name) != nullptr) {
            LOGI("GPU backend module loaded: %s", *name);
        } else {
            LOGI("GPU backend module unavailable: %s", *name);
        }
    }
    for (const auto & gpu : LlamaEngine::gpuBackends()) {
        gpus += (gpus.empty() ? "" : ",") + gpu;
    }
    g_backendSummary = std::string("cpu=") + (bestCpu != nullptr ? bestCpu : "none") + ";gpu=" + gpus;
    LOGI("backends: %s", g_backendSummary.c_str());
}

void ensureBackendsLoaded() {
    std::call_once(g_backendsOnce, loadBackends);
}

std::string jstringToString(JNIEnv *env, jstring value) {
    if (value == nullptr) {
        return "";
    }

    const char *chars = env->GetStringUTFChars(value, nullptr);
    if (chars == nullptr) {
        return "";
    }

    std::string result(chars);
    env->ReleaseStringUTFChars(value, chars);
    return result;
}

jstring stringToJString(JNIEnv *env, const std::string &value) {
    jbyteArray bytes = env->NewByteArray(static_cast<jsize>(value.size()));
    if (bytes == nullptr) {
        return env->NewStringUTF("");
    }

    env->SetByteArrayRegion(
        bytes,
        0,
        static_cast<jsize>(value.size()),
        reinterpret_cast<const jbyte *>(value.data())
    );

    jclass stringClass = env->FindClass("java/lang/String");
    jmethodID constructor = env->GetMethodID(stringClass, "<init>", "([BLjava/lang/String;)V");
    jstring charset = env->NewStringUTF("UTF-8");
    auto result = static_cast<jstring>(env->NewObject(stringClass, constructor, bytes, charset));

    env->DeleteLocalRef(bytes);
    env->DeleteLocalRef(charset);
    env->DeleteLocalRef(stringClass);

    return result != nullptr ? result : env->NewStringUTF("");
}

jboolean loadModel(
    JNIEnv *env,
    jstring path,
    jint contextSize,
    jint gpuLayers,
    jint threads,
    jstring backend
) {
    ensureBackendsLoaded();
    const std::string modelPath = jstringToString(env, path);
    const bool success = g_engine.loadModel(
        modelPath, contextSize, gpuLayers, threads, jstringToString(env, backend));
    return success ? JNI_TRUE : JNI_FALSE;
}

jstring generate(
    JNIEnv *env,
    jstring prompt,
    jint maxTokens,
    jfloat temperature,
    jint topK,
    jfloat topP
) {
    const std::string promptString = jstringToString(env, prompt);
    const std::string response = g_engine.generate(
        promptString,
        maxTokens,
        temperature,
        topK,
        topP
    );
    return stringToJString(env, response);
}

void disposeModel() {
    g_engine.dispose();
}
} // namespace

extern "C" JNIEXPORT jboolean JNICALL
Java_com_example_my_1llama_1plugin_MyLlamaNative_loadModelNative(
    JNIEnv *env,
    jobject /* this */,
    jstring path,
    jint contextSize,
    jint gpuLayers,
    jint threads,
    jstring backend
) {
    return loadModel(env, path, contextSize, gpuLayers, threads, backend);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_example_my_1llama_1plugin_MyLlamaNative_initBackendsNative(
    JNIEnv *env,
    jobject /* this */
) {
    ensureBackendsLoaded();
    return env->NewStringUTF(g_backendSummary.c_str());
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_example_my_1llama_1plugin_MyLlamaNative_gpuBackendsNative(
    JNIEnv *env,
    jobject /* this */
) {
    ensureBackendsLoaded();
    const std::vector<std::string> names = LlamaEngine::gpuBackends();
    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray result = env->NewObjectArray(static_cast<jsize>(names.size()), stringClass, nullptr);
    for (size_t i = 0; i < names.size(); ++i) {
        jstring item = env->NewStringUTF(names[i].c_str());
        env->SetObjectArrayElement(result, static_cast<jsize>(i), item);
        env->DeleteLocalRef(item);
    }
    env->DeleteLocalRef(stringClass);
    return result;
}

extern "C" JNIEXPORT jdouble JNICALL
Java_com_example_my_1llama_1plugin_MyLlamaNative_benchmarkNative(
    JNIEnv * /* env */,
    jobject /* this */,
    jint promptTokens,
    jint genTokens
) {
    return g_engine.benchmark(promptTokens, genTokens);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_example_my_1llama_1plugin_MyLlamaNative_activeBackendNative(
    JNIEnv *env,
    jobject /* this */
) {
    return env->NewStringUTF(g_engine.activeBackend().c_str());
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_example_my_1llama_1plugin_MyLlamaNative_generateNative(
    JNIEnv *env,
    jobject /* this */,
    jstring prompt,
    jint maxTokens,
    jfloat temperature,
    jint topK,
    jfloat topP
) {
    return generate(env, prompt, maxTokens, temperature, topK, topP);
}

extern "C" JNIEXPORT void JNICALL
Java_com_example_my_1llama_1plugin_MyLlamaNative_disposeModelNative(
    JNIEnv * /* env */,
    jobject /* this */
) {
    disposeModel();
}
