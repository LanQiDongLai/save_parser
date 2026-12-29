# save_parser

Minecraft 存档解析库。只做「读」与「写」存档这件事，不含版本控制或渲染。

## 内容

| 模块 | 说明 |
| --- | --- |
| `src/core/region_io.h/.cpp` | Anvil 区域文件（.mca）读写：区块枚举、原始 NBT 读写、zlib 压缩、整文件重写 |
| `src/core/nbt.h` | 独立 NBT 读取器 + 区块方块状态解码（palette → 每格方块名） |
| `src/world/RegionWorld.h/.cpp` | 高层查询：`getBlockWithXYZ(x,y,z)`，内部带区块 LRU 缓存 |

## 构建与测试

```bash
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

产物：

- `build/libsave_parser.a` —— 库（被 `mcvc`、`map_viewer` 两个项目引用）
- `build/save_parser_demo` —— 读取 `saves/` 示例的演示程序

## 作为库被引用

其它项目通过 CMake `FetchContent` 引用本仓库（默认取 `../save_parser`，可用
`-DMCVC_SAVEPARSER_DIR=/path/to/save_parser` 覆盖），链接目标 `save_parser` 即可，
头文件位于 `src/` 下（如 `#include "core/region_io.h"`、`#include "core/nbt.h"`）。
