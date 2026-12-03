package com.example.my_llama_plugin

import android.content.Context
import android.os.Handler
import android.os.Looper
import androidx.annotation.NonNull
import io.flutter.embedding.engine.plugins.FlutterPlugin
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import io.flutter.plugin.common.MethodChannel.MethodCallHandler
import io.flutter.plugin.common.MethodChannel.Result
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors

class MyLlamaPlugin: FlutterPlugin, MethodCallHandler {
  private lateinit var channel : MethodChannel
  private var appContext: Context? = null
  private val executor: ExecutorService = Executors.newSingleThreadExecutor()
  private val mainHandler = Handler(Looper.getMainLooper())

  override fun onAttachedToEngine(@NonNull flutterPluginBinding: FlutterPlugin.FlutterPluginBinding) {
    appContext = flutterPluginBinding.applicationContext
    channel = MethodChannel(flutterPluginBinding.binaryMessenger, "my_llama_plugin")
    channel.setMethodCallHandler(this)
  }

  override fun onMethodCall(@NonNull call: MethodCall, @NonNull result: Result) {
    when (call.method) {
      "loadModel" -> {
        val path = call.argument<String>("path") ?: ""
        val contextSize = call.argument<Int>("contextSize") ?: 2048
        val threads = call.argument<Int>("threads") ?: 0
        // backend："auto"（預設）、"cpu"、"gpu"（llama.cpp 預設 GPU 選擇）、"opencl"、"vulkan"
        val backendArg = call.argument<String>("backend") ?: MyLlamaNative.Backend.AUTO
        val backend = if (backendArg == "gpu") MyLlamaNative.Backend.DEFAULT else backendArg
        // 沒指定 gpuLayers：用 GPU 時全部卸載；明確傳 0 則一律 CPU
        val gpuLayers = call.argument<Int>("gpuLayers")
          ?: if (backend == MyLlamaNative.Backend.CPU) 0 else 99
        runOnNativeThread(result) {
          MyLlamaNative.loadModel(path, contextSize, gpuLayers, threads, backend, appContext)
        }
      }
      "generate" -> {
        val prompt = call.argument<String>("prompt") ?: ""
        val maxTokens = call.argument<Int>("maxTokens") ?: 128
        val temperature = call.argument<Double>("temperature")?.toFloat() ?: 0.8f
        val topK = call.argument<Int>("topK") ?: 40
        val topP = call.argument<Double>("topP")?.toFloat() ?: 0.95f
        runOnNativeThread(result) {
          MyLlamaNative.generate(prompt, maxTokens, temperature, topK, topP)
        }
      }
      "disposeModel" -> {
        runOnNativeThread(result) {
          MyLlamaNative.disposeModel()
          true
        }
      }
      "getBackendInfo" -> {
        runOnNativeThread(result) {
          MyLlamaNative.backendInfo()
        }
      }
      "resetBackendCache" -> {
        val context = appContext
        runOnNativeThread(result) {
          if (context != null) MyLlamaNative.resetAutoBackend(context)
          true
        }
      }
      "getPlatformVersion" -> {
        result.success("Android " + android.os.Build.VERSION.RELEASE)
      }
      else -> {
        result.notImplemented()
      }
    }
  }

  override fun onDetachedFromEngine(@NonNull binding: FlutterPlugin.FlutterPluginBinding) {
    channel.setMethodCallHandler(null)
    appContext = null
    executor.shutdown()
  }

  private fun <T> runOnNativeThread(result: Result, block: () -> T) {
    executor.execute {
      try {
        val value = block()
        mainHandler.post {
          result.success(value)
        }
      } catch (error: Throwable) {
        mainHandler.post {
          result.error("NATIVE_ERROR", error.message, null)
        }
      }
    }
  }
}
