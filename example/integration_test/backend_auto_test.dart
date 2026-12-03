// 實機測試：自動選擇推論後端（Android）。
//
// 執行方式（模型要放在 App 讀得到的位置，例如 App 的 external files 目錄）：
//   flutter test integration_test/backend_auto_test.dart -d <device> \
//     --dart-define=MODEL_PATH=/sdcard/Android/data/com.example.my_llama_plugin_example/files/model.gguf
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:my_llama_plugin/my_llama_plugin.dart';

const modelPath = String.fromEnvironment('MODEL_PATH');

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('backend: auto benchmarks once, then uses the cached choice',
      (tester) async {
    expect(modelPath, isNotEmpty,
        reason: 'pass --dart-define=MODEL_PATH=<model.gguf on device>');
    final plugin = MyLlamaPlugin();
    await plugin.resetBackendCache();

    final sw = Stopwatch()..start();
    expect(await plugin.loadModel(modelPath, contextSize: 1024), isTrue);
    // ignore: avoid_print
    print('[auto] first load (with benchmark): ${sw.elapsedMilliseconds} ms');
    final info = await plugin.getBackendInfo();
    // ignore: avoid_print
    print('[auto] info: $info');
    expect((info!['auto'] as Map)['fromCache'], isFalse);

    sw.reset();
    final out = await plugin.generate(
      '<|im_start|>user\nSay hello in one short sentence.<|im_end|>\n'
      '<|im_start|>assistant\n',
      maxTokens: 24,
      temperature: 0,
    );
    // ignore: avoid_print
    print('[auto] generate ${sw.elapsedMilliseconds} ms: $out');
    expect(out?.trim(), isNotEmpty);
    await plugin.disposeModel();

    sw.reset();
    expect(await plugin.loadModel(modelPath, contextSize: 1024), isTrue);
    // ignore: avoid_print
    print('[auto] second load (cached): ${sw.elapsedMilliseconds} ms');
    final info2 = await plugin.getBackendInfo();
    // ignore: avoid_print
    print('[auto] info2: $info2');
    expect((info2!['auto'] as Map)['fromCache'], isTrue);
    expect(info2['active'], (info['auto'] as Map)['backend']);
    await plugin.disposeModel();
  }, timeout: const Timeout(Duration(minutes: 15)));
}
