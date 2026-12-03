package com.example.my_llama_plugin

import android.content.Context
import android.content.SharedPreferences
import android.os.Build
import android.util.Log
import java.io.File

/**
 * 自動挑選最快的推論後端（CPU / OpenCL / Vulkan）。
 *
 * 流程：
 *  1. 第一次用某個模型時，先用每個 GPU 後端載入模型、跑一次固定的小基準測試
 *     （處理 [BENCH_PROMPT_TOKENS] 個 token + 生成 [BENCH_GEN_TOKENS] 個）。
 *     有 GPU 能用才再測 CPU 來比較；GPU 全部不能用就直接選 CPU。
 *  2. 結果存在 SharedPreferences，之後直接用，不再測。
 *     手機系統更新、App 更新、換模型（檔名或大小不同）都會重新測。
 *  3. GPU 要比 CPU 快 [GPU_MIN_SPEEDUP] 以上才採用 —— 差不多快時選 CPU，比較穩定。
 *  4. 防閃退：測某個後端前先記下「正在測 X」，測完才清掉。若 GPU 驅動在測試中讓 App
 *     整個崩潰，下次啟動會看到這個記號，把 X 列入黑名單，之後不再嘗試（系統或 App 更新後解除）。
 *  5. GPU 算出 NaN/Inf（驅動算錯）會被視為失敗，不會被選上。
 *  6. 模擬器一律用 CPU：Apple Silicon Mac 上的模擬器是 arm64 映像，會帶 Vulkan（轉接到電腦顯卡），
 *     跑 llama.cpp 不可靠也沒有加速意義，不去測。明確指定 backend 時不受影響。
 */
internal class AutoBackend(context: Context) {

  data class Info(
    val backend: String,
    val fromCache: Boolean,
    val timingsMs: Map<String, Double>,
    val blacklisted: Set<String>,
    val available: List<String>,
  ) {
    fun toMap(): Map<String, Any> = mapOf(
      "backend" to backend,
      "fromCache" to fromCache,
      "timingsMs" to timingsMs,
      "blacklisted" to blacklisted.toList(),
      "available" to available,
    )
  }

  private val prefs: SharedPreferences =
    context.applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

  // 手機系統版本 + App 版本：任一改變，快取與黑名單都失效
  private val environmentKey: String = run {
    val appUpdated = try {
      context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime
    } catch (e: Exception) {
      0L
    }
    "${Build.FINGERPRINT}|$appUpdated"
  }

  var lastInfo: Info? = null
    private set

  /**
   * 以自動選出的後端載入模型。[gpuLayers] 是選到 GPU 時要卸載的層數（預設全部）。
   * 呼叫端需自行確保與其他 native 呼叫互斥（MyLlamaNative 已用鎖處理）。
   */
  fun loadModel(path: String, contextSize: Int, threads: Int, gpuLayers: Int): Boolean {
    val blacklist = recoverFromCrashAndGetBlacklist()
    val available = if (isEmulator) listOf(CPU) else listOf(CPU) + MyLlamaNative.gpuBackendsLocked()
    val candidates = available.filterNot { it in blacklist }

    val file = File(path)
    // 檔案讀不到時每個後端都會失敗，不能把這當成「GPU 不能用」而記住結果
    if (!file.canRead()) {
      Log.w(TAG, "model file not readable: $path")
      return false
    }
    val choiceKey = "choice|$environmentKey|${file.name}|${file.length()}|$contextSize"

    prefs.getString(choiceKey, null)?.let { cached ->
      if (cached in candidates && loadWith(cached, path, contextSize, threads, gpuLayers)) {
        lastInfo = Info(cached, true, decodeTimings(prefs.getString("$choiceKey|timings", null)), blacklist, available)
        Log.i(TAG, "auto backend: $cached (cached)")
        return true
      }
    }

    // 只有 CPU 可選時不必測
    if (candidates.size == 1) {
      val only = candidates[0]
      val ok = loadWith(only, path, contextSize, threads, gpuLayers)
      if (ok) lastInfo = Info(only, false, emptyMap(), blacklist, available)
      return ok
    }

    // 先測 GPU：很多手機的 GPU 後端會在載入時就被拒絕（驅動版本太舊、裝置不支援），
    // 全部失敗時直接選 CPU，省下測 CPU 的時間（低階手機上要 10 秒以上）。
    val timings = linkedMapOf<String, Double>()
    for (backend in candidates.filter { it != CPU }) {
      timings[backend] = benchmark(backend, path, contextSize, threads, gpuLayers)
    }
    if (timings.values.any { it > 0 }) {
      timings[CPU] = benchmark(CPU, path, contextSize, threads, gpuLayers)
    } else {
      Log.i(TAG, "no GPU backend usable — choosing cpu without benchmarking it")
    }

    val chosen = choose(timings)
    if (chosen == null) {
      Log.w(TAG, "all backends failed benchmark: $timings")
      return false
    }

    val ok = loadWith(chosen, path, contextSize, threads, gpuLayers)
    if (ok) {
      // 確定載入成功才記住選擇
      prefs.edit()
        .putString(choiceKey, chosen)
        .putString("$choiceKey|timings", encodeTimings(timings))
        .apply()
      lastInfo = Info(chosen, false, timings, blacklist, available)
      Log.i(TAG, "auto backend: $chosen  timings=$timings")
    }
    return ok
  }

  /** 清掉所有快取與黑名單，下次載入會重新測試。 */
  fun reset() {
    prefs.edit().clear().commit()
    lastInfo = null
  }

  private fun benchmark(backend: String, path: String, contextSize: Int, threads: Int, gpuLayers: Int): Double {
    markPending(backend)
    val ms = try {
      if (loadWith(backend, path, contextSize, threads, gpuLayers)) {
        MyLlamaNative.benchmarkLocked(BENCH_PROMPT_TOKENS, BENCH_GEN_TOKENS)
      } else {
        -1.0
      }
    } finally {
      MyLlamaNative.disposeModelLocked()
      clearPending()
    }
    Log.i(TAG, "benchmark $backend: ${if (ms < 0) "failed" else "%.0f ms".format(ms)}")
    return ms
  }

  private fun choose(timings: Map<String, Double>): String? {
    val ok = timings.filterValues { it > 0 }
    // 沒有任何 GPU 能用時不會測 CPU（timings 裡沒有 cpu），直接選 CPU
    if (ok.isEmpty()) return if (CPU !in timings) CPU else null
    val cpu = ok[CPU]
    val bestGpu = ok.filterKeys { it != CPU }.minByOrNull { it.value }
    return when {
      cpu == null -> bestGpu?.key
      bestGpu == null -> CPU
      bestGpu.value * GPU_MIN_SPEEDUP < cpu -> bestGpu.key
      else -> CPU
    }
  }

  private fun loadWith(backend: String, path: String, contextSize: Int, threads: Int, gpuLayers: Int): Boolean {
    val layers = if (backend == CPU) 0 else gpuLayers
    return MyLlamaNative.loadModelLocked(path, contextSize, layers, threads, backend)
  }

  // ── 防閃退記號 ─────────────────────────────────────────────────────────────

  private fun markPending(backend: String) {
    // commit()（同步寫入）：崩潰前必須已經落地
    prefs.edit().putString(KEY_PENDING, "$environmentKey|$backend").commit()
  }

  private fun clearPending() {
    prefs.edit().remove(KEY_PENDING).commit()
  }

  private fun recoverFromCrashAndGetBlacklist(): Set<String> {
    val blacklistKey = "blacklist|$environmentKey"
    val blacklist = prefs.getStringSet(blacklistKey, emptySet())!!.toMutableSet()

    val pending = prefs.getString(KEY_PENDING, null)
    if (pending != null) {
      val backend = pending.substringAfterLast('|')
      if (pending.substringBeforeLast('|') == environmentKey && backend != CPU) {
        Log.w(TAG, "previous benchmark of '$backend' did not finish (crash?) — disabling it")
        blacklist += backend
        prefs.edit().putStringSet(blacklistKey, blacklist).remove(KEY_PENDING).commit()
      } else {
        clearPending()
      }
    }
    return blacklist
  }

  private fun encodeTimings(t: Map<String, Double>) = t.entries.joinToString(",") { "${it.key}=${it.value}" }

  private fun decodeTimings(s: String?): Map<String, Double> =
    s?.split(',')?.mapNotNull {
      val (k, v) = it.split('=').takeIf { p -> p.size == 2 } ?: return@mapNotNull null
      v.toDoubleOrNull()?.let { d -> k to d }
    }?.toMap() ?: emptyMap()

  companion object {
    private const val TAG = "my_llama_plugin"
    private const val PREFS_NAME = "my_llama_plugin.backend"
    private const val KEY_PENDING = "pending"
    const val CPU = "cpu"

    const val BENCH_PROMPT_TOKENS = 128
    const val BENCH_GEN_TOKENS = 32
    const val GPU_MIN_SPEEDUP = 1.15

    /** Android Studio 模擬器（goldfish / ranchu 核心）與舊版 SDK 模擬器映像。 */
    val isEmulator: Boolean by lazy {
      Build.HARDWARE == "ranchu" ||
        Build.HARDWARE == "goldfish" ||
        Build.FINGERPRINT.startsWith("generic") ||
        Build.MODEL.contains("Android SDK built for")
    }
  }
}
