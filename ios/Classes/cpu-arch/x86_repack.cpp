// 依編譯目標架構引入 ggml-cpu 的 arch/x86/repack.cpp。
//
// CocoaPods / SwiftPM 沒辦法依架構挑檔案，只能 arm 與 x86 兩份一起編。
// 但 arch/x86/*.c 沒有架構守衛：在 arm64 上照樣會用 generic C 實作定義同名的
// ggml_vec_dot_* / ggml_gemm_* 符號，跟 arch/arm 的 NEON 版本撞名
// （SwiftPM 直接連結失敗；CocoaPods 的靜態庫則可能挑到慢的 generic 版）。
// 所以在這裡加上架構守衛，不符的架構編成空檔。
#if defined(__x86_64__) || defined(__i386__)
#include "../core/ggml/src/ggml-cpu/arch/x86/repack.cpp"
#endif
