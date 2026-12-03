import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

class MyLlamaPlugin {
  // 建立與原生層 (iOS/Android) 溝通的專屬通道
  static const MethodChannel _channel = MethodChannel('my_llama_plugin');

  /// 載入模型
  /// 傳入模型在設備上的「實體絕對路徑」
  ///
  /// [backend]（目前只有 Android 使用，iOS 會忽略）：
  /// - `'auto'`（預設）：第一次載入某個模型時，自動測試 CPU / OpenCL / Vulkan，
  ///   選最快的並記住結果；之後直接使用。首次會多花幾秒到幾十秒。
  /// - `'cpu'`：只用 CPU。
  /// - `'gpu'`：交給 llama.cpp 預設的 GPU 選擇。
  /// - `'opencl'`、`'vulkan'`：強制使用指定的 GPU 後端（手機不支援時載入失敗）。
  ///
  /// [gpuLayers]：使用 GPU 時要卸載的層數。不指定時 Android 會全部卸載；
  /// 明確傳 0 代表只用 CPU。iOS 不指定時為 0（CPU），要用 Metal 請傳入大於 0 的值。
  Future<bool> loadModel(
    String path, {
    int contextSize = 2048,
    int? gpuLayers,
    int threads = 0,
    String backend = 'auto',
  }) async {
    try {
      final args = <String, Object?>{
        'path': path,
        'contextSize': contextSize,
        'threads': threads,
        'backend': backend,
      };
      if (gpuLayers != null) {
        args['gpuLayers'] = gpuLayers;
      }

      // 透過 invokeMethod 呼叫原生的 'loadModel'，並傳遞參數 map
      final bool? result = await _channel.invokeMethod<bool>('loadModel', args);
      return result ?? false;
    } on PlatformException catch (e) {
      debugPrint("🤖 [Dart 端] 載入模型發生平台例外: ${e.message}");
      return false;
    } catch (e) {
      debugPrint("🤖 [Dart 端] 載入模型失敗: $e");
      return false;
    }
  }

  /// 產生對話回覆
  /// 傳入已經組裝好的 Prompt 字串
  Future<String?> generate(
    String prompt, {
    int maxTokens = 128,
    double temperature = 0.8,
    int topK = 40,
    double topP = 0.95,
  }) async {
    try {
      // 透過 invokeMethod 呼叫原生的 'generate'
      final String? result = await _channel.invokeMethod<String>('generate', {
        'prompt': prompt,
        'maxTokens': maxTokens,
        'temperature': temperature,
        'topK': topK,
        'topP': topP,
      });
      return result;
    } on PlatformException catch (e) {
      debugPrint("🤖 [Dart 端] 產生對話發生平台例外: ${e.message}");
      return null;
    } catch (e) {
      debugPrint("🤖 [Dart 端] 產生對話失敗: $e");
      return null;
    }
  }

  /// 推論後端狀態（目前只有 Android 支援，其他平台回傳 null）。
  ///
  /// 內容：
  /// - `active`：目前模型使用的後端，例如 `'cpu'`、`'opencl'`
  /// - `modules`：載入的 CPU 變體與 GPU 模組
  /// - `gpuBackends`：這支手機可用的 GPU 後端
  /// - `auto`：最近一次自動選擇的結果（`backend`、`fromCache`、各後端耗時 `timingsMs`、
  ///   因測試時閃退而停用的 `blacklisted`）
  Future<Map<String, dynamic>?> getBackendInfo() async {
    try {
      final result = await _channel.invokeMethod<Map<Object?, Object?>>(
        'getBackendInfo',
      );
      return result?.map((key, value) => MapEntry(key.toString(), value));
    } on MissingPluginException {
      return null;
    } on PlatformException catch (e) {
      debugPrint("🤖 [Dart 端] 取得後端資訊發生平台例外: ${e.message}");
      return null;
    }
  }

  /// 清除自動選擇後端的快取與黑名單（目前只有 Android），下次 `backend: 'auto'` 載入會重新測試。
  Future<void> resetBackendCache() async {
    try {
      await _channel.invokeMethod('resetBackendCache');
    } on MissingPluginException {
      // 其他平台沒有自動選擇
    } on PlatformException catch (e) {
      debugPrint("🤖 [Dart 端] 清除後端快取發生平台例外: ${e.message}");
    }
  }

  /// 釋放模型記憶體
  /// 在 App 退出或切換模型前務必呼叫，避免 OOM (Out Of Memory) 閃退
  Future<bool> disposeModel() async {
    try {
      // 呼叫原生的 'disposeModel'，不需要傳遞參數
      await _channel.invokeMethod('disposeModel');
      debugPrint("🤖 [推論引擎] 請求釋放記憶體成功");
      return true;
    } on PlatformException catch (e) {
      debugPrint("🤖 [推論引擎] 釋放記憶體發生平台例外: ${e.message}");
      return false;
    } catch (e) {
      debugPrint("🤖 [推論引擎] 釋放模型失敗: $e");
      return false;
    }
  }
}
