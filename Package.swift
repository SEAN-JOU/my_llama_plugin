// swift-tools-version: 5.9
import PackageDescription

let package = Package(
    name: "LlamaKit",
    platforms: [.iOS(.v16)],
    products: [
        .library(name: "LlamaKit", targets: ["LlamaKit"]),
    ],
    targets: [
        // ggml Metal GPU 後端。獨立成一個 target，因為這些 .m 是手動 retain/release（MRC），
        // 而 SwiftPM 預設用 ARC 編譯 Objective-C —— 只能用 -fno-objc-arc 關掉。
        // shader 原始碼嵌在 LlamaCore 的 ios/Classes/metal/ggml-metal-embed.s。
        .target(
            name: "GGMLMetal",
            path: "ios/Classes/core/ggml/src/ggml-metal",
            exclude: [
                "CMakeLists.txt",
                "ggml-metal.metal",
            ],
            // 沒有對外公開的標頭；指向本目錄只是為了讓 SwiftPM 驗證通過（預設的 include/ 不存在）。
            publicHeadersPath: ".",
            cSettings: [
                .define("GGML_METAL_EMBED_LIBRARY"),
                .define("GGML_VERSION", to: "\"0.15.1\""),
                .define("GGML_COMMIT", to: "\"unknown\""),
                .headerSearchPath("../../include"),
                .headerSearchPath(".."),
                .unsafeFlags(["-fno-objc-arc"]),
            ],
            cxxSettings: [
                .define("GGML_METAL_EMBED_LIBRARY"),
                .define("GGML_VERSION", to: "\"0.15.1\""),
                .define("GGML_COMMIT", to: "\"unknown\""),
                .headerSearchPath("../../include"),
                .headerSearchPath(".."),
            ],
            linkerSettings: [
                .linkedFramework("Foundation"),
                .linkedFramework("Metal"),
                .linkedFramework("MetalKit"),
            ]
        ),
        // C/C++/ObjC++ target: llama.cpp core + CPU backend + ObjC bridge
        .target(
            name: "LlamaCore",
            dependencies: ["GGMLMetal"],
            path: "ios/Classes",
            exclude: [
                // Flutter-specific Swift file — SPM cannot mix Swift and Clang in one target
                "MyLlamaPlugin.swift",
                // Executables / tests (contain main())
                "core/app",
                "core/examples",
                "core/tests",
                "core/tools",
                "core/benches",
                "core/pocs",
                // Helper utilities not needed for core inference
                "core/common",
                // Non-CPU ggml backends (ggml-metal is built by the GGMLMetal target)
                "core/ggml/src/ggml-blas",
                "core/ggml/src/ggml-cann",
                "core/ggml/src/ggml-cuda",
                "core/ggml/src/ggml-hexagon",
                "core/ggml/src/ggml-hip",
                "core/ggml/src/ggml-metal",
                "core/ggml/src/ggml-musa",
                "core/ggml/src/ggml-opencl",
                "core/ggml/src/ggml-openvino",
                "core/ggml/src/ggml-rpc",
                "core/ggml/src/ggml-sycl",
                "core/ggml/src/ggml-virtgpu",
                "core/ggml/src/ggml-vulkan",
                "core/ggml/src/ggml-webgpu",
                "core/ggml/src/ggml-zdnn",
                "core/ggml/src/ggml-zendnn",
                // Third-party vendor libraries (httplib, miniaudio, etc.) — not needed for inference
                "core/vendor",
                // ggml-cpu: vendor-specific and unreachable-architecture subdirectories.
                // arch/arm 與 arch/x86 不直接編譯：它們沒有架構守衛，一起編會撞名。
                // 改由 ios/Classes/cpu-arch/ 的包裝檔依目標架構引入。
                "core/ggml/src/ggml-cpu/arch/arm",
                "core/ggml/src/ggml-cpu/arch/x86",
                "core/ggml/src/ggml-cpu/amx",
                "core/ggml/src/ggml-cpu/kleidiai",
                "core/ggml/src/ggml-cpu/llamafile",
                "core/ggml/src/ggml-cpu/spacemit",
                "core/ggml/src/ggml-cpu/arch/loongarch",
                "core/ggml/src/ggml-cpu/arch/powerpc",
                "core/ggml/src/ggml-cpu/arch/riscv",
                "core/ggml/src/ggml-cpu/arch/s390",
                "core/ggml/src/ggml-cpu/arch/wasm",
            ],
            publicHeadersPath: ".",
            cSettings: [
                .define("GGML_USE_CPU"),
                .define("GGML_USE_METAL"),
                .define("GGML_METAL_EMBED_LIBRARY"),
                .define("GGML_VERSION", to: "\"0.15.1\""),
                .define("GGML_COMMIT", to: "\"unknown\""),
                .headerSearchPath("."),
                .headerSearchPath("core/include"),
                .headerSearchPath("core/src"),
                .headerSearchPath("core/ggml/include"),
                .headerSearchPath("core/ggml/src"),
                .headerSearchPath("core/ggml/src/ggml-cpu"),
            ],
            cxxSettings: [
                .define("GGML_USE_CPU"),
                .define("GGML_USE_METAL"),
                .define("GGML_METAL_EMBED_LIBRARY"),
                .define("GGML_VERSION", to: "\"0.15.1\""),
                .define("GGML_COMMIT", to: "\"unknown\""),
                .headerSearchPath("."),
                .headerSearchPath("core/include"),
                .headerSearchPath("core/src"),
                .headerSearchPath("core/ggml/include"),
                .headerSearchPath("core/ggml/src"),
                .headerSearchPath("core/ggml/src/ggml-cpu"),
            ],
            linkerSettings: [
                .linkedFramework("Accelerate"),
            ]
        ),
        // Pure Swift API layer — no Flutter dependency
        .target(
            name: "LlamaKit",
            dependencies: ["LlamaCore"],
            path: "Sources/LlamaKit"
        ),
    ],
    cxxLanguageStandard: .cxx17
)
