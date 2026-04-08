# ysm-dec-c

English | 中文

`ysm-dec-c` is a C-based YSM unpack and recovery toolchain. It includes:
`ysm-dec-c` 是一个基于 C 的 YSM 解包与恢复工具链，包含：

- `ysm-dec-c.exe` - stage-1 decoder / 第一阶段解包器
- `ysm-post-c.exe` - post-processor / 后处理器
- `ysm-dec-gui.exe` - Windows GUI frontend / Windows 图形界面前端

## Overview | 项目简介

- Reads `.ysm` files, extracts internal payloads, and restores recovered assets into an output directory
- 读取 `.ysm` 文件，提取内部数据，并把恢复结果输出到指定目录
- Pure C runtime path, no runtime dependency on `ysm-core` or Python
- 纯 C 运行时路径，运行时不再依赖 `ysm-core` 或 Python
- Bundles zstd source material needed by the decoder build
- 已包含解码器构建所需的 zstd 相关源码材料

Typical outputs / 常见输出：

- `unpack_manifest.json`
- `restored/restore_manifest.json`
- `restored/main.json`
- `restored/arm.json`
- `restored/animations/manifest.json`
- `pack_recovered/pack_manifest.json`
- `pack_recovered/main_mesh.bbmodel`

## Layout | 目录结构

```text
.
├─ assets/
│  └─ ysm_taiji_icon.ico
├─ csrc/
│  ├─ ysm_dec.c
│  ├─ ysm_post.c
│  ├─ ysm_gui.c
│  ├─ ysm_gui.rc
│  ├─ gcc_wmain_shim.c
│  ├─ gcc_wwinmain_shim.c
│  └─ zstddeclib.c
├─ tools/
│  └─ zstd_src/
│     └─ lib/
├─ third_party/
│  └─ zstd/
├─ build_ysm_dec.bat
├─ launch_ysm_c_unpack.bat
├─ test_examples_c_full.bat
├─ LICENSE
└─ THIRD_PARTY_NOTICES.md
```

## Requirements | 环境要求

- Windows
- `zig` or `gcc` in `PATH` / `PATH` 中可用的 `zig` 或 `gcc`
- For GCC GUI builds: `windres` / 使用 GCC 构建 GUI 时还需要 `windres`
- For GCC `ysm_post.c`: Windows Imaging Component headers/libs such as `wincodec.h` and `libwindowscodecs.a`
- 对 GCC 的 `ysm_post.c` 构建，还需要 Windows Imaging Component 相关头文件和库，例如 `wincodec.h` 与 `libwindowscodecs.a`

Compiler detection order / 编译器自动探测顺序：

1. `zig`
2. `gcc`

You can force the toolchain with `YSM_CC`.
也可以通过 `YSM_CC` 强制指定工具链。

```bat
set YSM_CC=zig
build_ysm_dec.bat
```

```bat
set YSM_CC=gcc
build_ysm_dec.bat
```

## Build | 构建

Default build / 默认构建：

```bat
build_ysm_dec.bat
```

Outputs / 生成文件：

- `ysm-dec-c.exe`
- `ysm-post-c.exe`
- `ysm-dec-gui.exe`

Recommended:
推荐：

- `zig` is the easiest Windows build path
- `zig` 是 Windows 下最省心的构建方式
- GCC works well with a complete MinGW-w64 / MSYS2 environment
- GCC 更适合配套完整的 MinGW-w64 / MSYS2 环境

## Explicit Compiler Paths | 显式指定编译器路径

Use Zig by path / 按路径使用 Zig：

```bat
build_ysm_dec.bat --zig C:\tools\zig\zig.exe
```

Use GCC by path / 按路径使用 GCC：

```bat
build_ysm_dec.bat --gcc D:\mingw-w64\bin\gcc.exe
```

Specify both GCC and `windres` / 同时指定 GCC 和 `windres`：

```bat
build_ysm_dec.bat --gcc D:\mingw-w64\bin\gcc.exe --windres D:\mingw-w64\bin\windres.exe
```

MSYS2 example / MSYS2 示例：

```bat
build_ysm_dec.bat --gcc C:\msys64\mingw64\bin\x86_64-w64-mingw32-gcc.exe --windres C:\msys64\mingw64\bin\windres.exe
```

When `--gcc` points into an MSYS2/MinGW tree, the script also prepends the matching tool directories to `PATH` for the current build.
当 `--gcc` 指向 MSYS2 / MinGW 目录时，脚本会自动把对应工具目录补到当前构建的 `PATH` 中。

If needed, you can also provide WIC header/library locations:
如果需要，也可以显式指定 WIC 头文件和库目录：

```bat
set YSM_GCC_INCLUDE=D:\path\to\include
set YSM_GCC_LIB=D:\path\to\lib
build_ysm_dec.bat --gcc D:\mingw-w64\bin\gcc.exe
```

- `YSM_GCC_INCLUDE` should contain `wincodec.h`
- `YSM_GCC_INCLUDE` 应该指向包含 `wincodec.h` 的目录
- `YSM_GCC_LIB` should contain `libwindowscodecs.a`
- `YSM_GCC_LIB` 应该指向包含 `libwindowscodecs.a` 的目录

Custom output names are still supported:
仍支持自定义输出文件名：

```bat
build_ysm_dec.bat custom-decoder.exe custom-post.exe custom-gui.exe
```

```bat
build_ysm_dec.bat --gcc D:\mingw-w64\bin\gcc.exe custom-decoder.exe custom-post.exe custom-gui.exe
```

## Usage | 使用方式

One-shot wrapper / 一键封装脚本：

```bat
launch_ysm_c_unpack.bat input.ysm [out-dir]
```

This wrapper builds missing executables, runs `ysm-dec-c.exe`, then runs `ysm-post-c.exe`.
该脚本会在可执行文件缺失时自动构建，然后依次运行 `ysm-dec-c.exe` 和 `ysm-post-c.exe`。

Manual two-step flow / 手动两阶段执行：

```bat
ysm-dec-c.exe input.ysm out-dir
ysm-post-c.exe out-dir
```

GUI / 图形界面：

```bat
ysm-dec-gui.exe
```
If `out-dir` is omitted in the wrapper, output defaults to:
如果封装脚本未传 `out-dir`，默认输出到：

```text
unpacked_c\<input-file-name>\
```

## Output Notes | 输出说明

- `restored/` is better for intermediate analysis
- `restored/` 更适合中间结果分析
- `pack_recovered/` is better for directly browsing recovered assets
- `pack_recovered/` 更适合直接查看恢复后的结果

## Testing | 测试

Batch regression script / 批处理回归脚本：

```bat
test_examples_c_full.bat <examples-dir> [out-dir]
```

Examples / 示例：

```bat
test_examples_c_full.bat D:\samples\ysm
test_examples_c_full.bat D:\samples\ysm D:\tmp\ysm-regression
```

The script checks key recovered artifacts such as `restore_manifest.json`, `pack_manifest.json`, animation outputs, and `main_mesh.bbmodel`.
脚本会检查关键恢复结果，例如 `restore_manifest.json`、`pack_manifest.json`、动画输出和 `main_mesh.bbmodel`。

## Status | 当前状态

- No runtime `ysm-core` dependency
- 运行时不再依赖 `ysm-core`
- Old native `.so` compatibility argument removed
- 旧的 native `.so` 兼容参数已移除
- Native hash dependency replaced by a pure C equivalent implementation
- 原先的 native hash 依赖已替换为纯 C 等价实现

## License | 许可证

- Project code: MIT License - see `LICENSE`
- 项目自身代码：MIT License，见 `LICENSE`
- Third-party components keep their original licenses - see `THIRD_PARTY_NOTICES.md`
- 第三方组件保留其原始许可证，见 `THIRD_PARTY_NOTICES.md`
