# my_llama_plugin

透過 llama.cpp 在 Android 與 iOS 上執行本機 `.gguf` 語言模型的 Flutter 外掛。

目前兩個平台的實作都只使用 CPU。支援從裝置上的實際檔案路徑載入模型、同步產生文字
補全，以及釋放原生記憶體。

## 取得原始碼

llama.cpp 以 git submodule 的形式放在 `ios/Classes/core`，Android（CMake）與 iOS
的建置都會從這裡編譯。請連同 submodule 一起 clone：

```sh
git clone --recursive <repo-url>
```

如果已經 clone 但沒有加 `--recursive`，請事後補抓：

```sh
git submodule update --init --recursive
```

若缺少 submodule，Android 建置會在 CMake configure 階段失敗，錯誤訊息為
`The source directory ... does not appear to contain CMakeLists.txt`。抓好
submodule 後，刪除 `android/.cxx` 再重新 Sync Gradle 即可。

## 使用方式

```dart
final llama = MyLlamaPlugin();

final loaded = await llama.loadModel(
  '/absolute/path/to/model.gguf',
  contextSize: 2048,
);

if (loaded) {
  final text = await llama.generate(
    'Hello, my name is',
    maxTokens: 128,
    temperature: 0.8,
  );
  print(text);
}

await llama.disposeModel();
```

## 模型檔案

`loadModel` 需要傳入實際的檔案系統路徑，Flutter 的 asset key 無法使用。請先把
`.gguf` 檔複製或下載到 App 可存取的儲存空間，再傳入該檔案的絕對路徑。

## 範例

範例 App 提供一個簡單的手動測試畫面：

```sh
cd example
flutter run
```

輸入 `.gguf` 模型路徑並載入，接著輸入 prompt 產生文字。

## 原生 Android 使用方式

Android 實作也提供一組方便 Kotlin/Java 呼叫的精簡 API，供原生 App 使用。把 Android
library 或產生的 AAR 加入原生 Android 專案後，呼叫 `MyLlamaNative`。由於模型載入與
文字產生都是同步執行，請在背景執行緒呼叫。

```kotlin
import com.example.my_llama_plugin.MyLlamaNative
import java.util.concurrent.Executors

private val llamaExecutor = Executors.newSingleThreadExecutor()

fun runLocalModel(modelPath: String) {
  llamaExecutor.execute {
    val loaded = MyLlamaNative.loadModel(
      path = modelPath,
      contextSize = 2048,
      gpuLayers = 0,
      threads = 0,
    )

    if (loaded) {
      val text = MyLlamaNative.generate(
        prompt = "Hello, my name is",
        maxTokens = 128,
        temperature = 0.8f,
        topK = 40,
        topP = 0.95f,
      )
      println(text)
    }

    MyLlamaNative.disposeModel()
  }
}
```

Java 呼叫端可使用同一個類別提供的 static 多載方法：

```java
boolean loaded = MyLlamaNative.loadModel(modelPath, 2048, 0, 0);
String text = MyLlamaNative.generate("Hello", 128, 0.8f, 40, 0.95f);
MyLlamaNative.disposeModel();
```
