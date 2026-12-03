package com.example.my_llama_plugin

import android.content.Context

object MyLlamaNative {
  private val nativeLock = Any()

  /** 後端選擇。 */
  object Backend {
    /** 自動測試後挑最快的（需要 Context，結果會快取）。 */
    const val AUTO = "auto"
    const val CPU = "cpu"
    const val OPENCL = "opencl"
    const val VULKAN = "vulkan"
    /** 交給 llama.cpp 預設：有 GPU 就用全部 GPU 裝置。 */
    const val DEFAULT = ""
  }

  private var autoBackend: AutoBackend? = null

  init {
    System.loadLibrary("my_llama_plugin")
  }

  /**
   * 載入模型。
   *
   * @param backend [Backend.AUTO]（需要 [context]）、[Backend.CPU]、[Backend.OPENCL]、
   *   [Backend.VULKAN] 或 [Backend.DEFAULT]。
   * @param gpuLayers 使用 GPU 時卸載的層數；傳 0 一律只用 CPU（不論 backend）。
   */
  @JvmStatic
  @JvmOverloads
  fun loadModel(
    path: String,
    contextSize: Int = 2048,
    gpuLayers: Int = 0,
    threads: Int = 0,
    backend: String = Backend.DEFAULT,
    context: Context? = null,
  ): Boolean = synchronized(nativeLock) {
    require(path.isNotBlank()) { "Model path must not be blank." }
    if (backend == Backend.AUTO && gpuLayers > 0) {
      requireNotNull(context) { "backend=auto needs a Context to cache the benchmark result." }
      autoBackendFor(context).loadModel(path, contextSize, threads, gpuLayers)
    } else {
      val explicit = if (backend == Backend.AUTO) Backend.CPU else backend
      loadModelNative(path, contextSize, gpuLayers, threads, explicit)
    }
  }

  @JvmStatic
  @JvmOverloads
  fun generate(
    prompt: String,
    maxTokens: Int = 128,
    temperature: Float = 0.8f,
    topK: Int = 40,
    topP: Float = 0.95f
  ): String = synchronized(nativeLock) {
    generateNative(prompt, maxTokens, temperature, topK, topP)
  }

  @JvmStatic
  fun disposeModel() = synchronized(nativeLock) {
    disposeModelNative()
  }

  /** 這支手機可用的 GPU 後端（例如 ["opencl", "vulkan"]）。 */
  @JvmStatic
  fun gpuBackends(): List<String> = synchronized(nativeLock) { gpuBackendsLocked() }

  /** 目前模型使用的後端（"cpu"、"opencl"…），沒載入模型時為空字串。 */
  @JvmStatic
  fun activeBackend(): String = synchronized(nativeLock) { activeBackendNative() }

  /**
   * 後端狀態，給除錯 / 顯示用：
   * active、modules（載入的 CPU 變體與 GPU 模組）、以及最近一次自動選擇的結果。
   */
  @JvmStatic
  fun backendInfo(): Map<String, Any?> = synchronized(nativeLock) {
    mapOf(
      "active" to activeBackendNative(),
      "modules" to initBackendsNative(),
      "gpuBackends" to gpuBackendsLocked(),
      "auto" to autoBackend?.lastInfo?.toMap(),
    )
  }

  /** 清掉自動選擇的快取與黑名單，下次 backend=auto 載入會重新測試。 */
  @JvmStatic
  fun resetAutoBackend(context: Context) = synchronized(nativeLock) {
    autoBackendFor(context).reset()
  }

  // ── 以下供 AutoBackend 在已持有 nativeLock 時呼叫 ────────────────────────────

  internal fun gpuBackendsLocked(): List<String> = gpuBackendsNative().toList()

  internal fun loadModelLocked(path: String, contextSize: Int, gpuLayers: Int, threads: Int, backend: String) =
    loadModelNative(path, contextSize, gpuLayers, threads, backend)

  internal fun benchmarkLocked(promptTokens: Int, genTokens: Int): Double =
    benchmarkNative(promptTokens, genTokens)

  internal fun disposeModelLocked() = disposeModelNative()

  private fun autoBackendFor(context: Context): AutoBackend =
    autoBackend ?: AutoBackend(context).also { autoBackend = it }

  private external fun loadModelNative(
    path: String,
    contextSize: Int,
    gpuLayers: Int,
    threads: Int,
    backend: String
  ): Boolean

  private external fun generateNative(
    prompt: String,
    maxTokens: Int,
    temperature: Float,
    topK: Int,
    topP: Float
  ): String

  private external fun disposeModelNative()

  private external fun initBackendsNative(): String

  private external fun gpuBackendsNative(): Array<String>

  private external fun benchmarkNative(promptTokens: Int, genTokens: Int): Double

  private external fun activeBackendNative(): String
}
