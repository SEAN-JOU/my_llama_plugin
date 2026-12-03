#!/usr/bin/env python3
"""產生 ios/Classes/metal/ggml-metal-embed.s

把 ggml-metal.metal（併入 ggml-common.h 與 ggml-metal-impl.h）以 .ascii 直接寫進組語，
定義 _ggml_metallib_start / _ggml_metallib_end 兩個符號，對應 GGML_METAL_EMBED_LIBRARY。
跟 llama.cpp 的 CMake 做法相同，差別是不用 .incbin —— CocoaPods / SwiftPM 都沒辦法
可靠地指定 .incbin 的搜尋路徑，所以把內容直接展開進 .s。

更新 ios/Classes/core（llama.cpp）之後要重跑：
    python3 ios/scripts/gen_metal_embed.py
"""
import pathlib

root = pathlib.Path(__file__).resolve().parent.parent / "Classes"
metal_dir = root / "core/ggml/src/ggml-metal"
common = (root / "core/ggml/src/ggml-common.h").read_text()
impl = (metal_dir / "ggml-metal-impl.h").read_text()

out_lines = []
for line in (metal_dir / "ggml-metal.metal").read_text().splitlines(keepends=True):
    if "__embed_ggml-common.h__" in line:
        out_lines.append(common if common.endswith("\n") else common + "\n")
    elif line.strip() == '#include "ggml-metal-impl.h"':
        out_lines.append(impl if impl.endswith("\n") else impl + "\n")
    else:
        out_lines.append(line)
src = "".join(out_lines).encode("utf-8")


def esc(chunk: bytes) -> str:
    s = []
    for b in chunk:
        if b == 0x5C:
            s.append("\\\\")
        elif b == 0x22:
            s.append('\\"')
        elif 0x20 <= b < 0x7F:
            s.append(chr(b))
        else:
            s.append("\\%03o" % b)
    return "".join(s)


asm = [
    "/* 自動產生，請勿手改。來源：ios/scripts/gen_metal_embed.py */",
    ".section __DATA,__ggml_metallib",
    ".globl _ggml_metallib_start",
    "_ggml_metallib_start:",
]
for i in range(0, len(src), 96):
    asm.append('    .ascii "%s"' % esc(src[i:i + 96]))
asm += [".globl _ggml_metallib_end", "_ggml_metallib_end:", ""]

out = root / "metal/ggml-metal-embed.s"
out.parent.mkdir(parents=True, exist_ok=True)
out.write_text("\n".join(asm))
print(f"wrote {out} ({len(src)} bytes of shader source)")
