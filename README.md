# mcvc — 以区块为单位的 Minecraft 存档版本控制

类似 Git，但最小版本化单元是 Minecraft 区块（chunk，16×256×16 区域），
而不是文件。一个存档里主世界/下界/末地的所有区块都纳入版本控制。

## 构建

```bash
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

产物：

- `build/mcvc` —— 命令行工具（核心）
- `build/mcvc_map_viewer` —— 基于 Qt 的 2D 俯视地图查看器
- `build/mcvc_gui` —— 原 RegionWorld 演示 GUI

## 地图查看器

```bash
./build/mcvc_map_viewer            # 默认尝试打开 ./saves 或 $MCVC_SAVE
MCVC_SAVE=/path/to/world ./build/mcvc_map_viewer
```

- 滚轮缩放（1～32 倍）、左键拖拽平移、悬停显示方块坐标与名称
- 「文件 → 打开存档…」切换存档
- 渲染规则：每个方块列取最高非空气方块，按方块类型着色
- 无头导出地图：`MCVC_SCREENSHOT=/tmp/map.png QT_QPA_PLATFORM=offscreen ./build/mcvc_map_viewer`

## 快速上手

在存档根目录（包含 `level.dat` 或 `dimensions/` 的目录）执行：

```bash
mcvc init                 # 在存档根目录创建 .mcvc
mcvc status               # 查看暂存/未暂存/未跟踪的区块
mcvc add                  # 暂存所有变更（或 mcvc add minecraft:overworld/0/0）
mcvc commit -m "初始快照"  # 提交
mcvc log --oneline        # 查看历史
```

## 命令

| 命令 | 说明 |
| --- | --- |
| `init [path]` | 初始化仓库，默认分支 `main` |
| `status [--refresh]` | 工作区/暂存区/HEAD 三层比较 |
| `add [chunk...] [--refresh]` | 暂存区块（不传参=全部） |
| `commit -m <msg>` | 提交暂存区为一次快照 |
| `log [--oneline]` | 提交历史 |
| `diff [--staged] [--blocks] [--refresh]` | 区块粒度 diff；`--blocks` 显示方块级变更 |
| `checkout <rev> [-b name] [--force]` | 把存档回滚/切换到某次提交或分支（重写 .mca） |
| `branch [-l] [name [start]]` | 列出/创建分支 |
| `show <rev>` | 查看某次提交的元信息与区块列表 |

## 区块键

格式为 `维度/区块X/区块Z`，例如 `minecraft:overworld/-1/0`。

## 设计

- **对象库**：`.mcvc/objects`，SHA-256 内容寻址，三种对象：
  - `blob`：一个区块的完整解压 NBT 原始字节（两个相同区块自动去重）
  - `tree`：世界快照（区块键 → blob 哈希）
  - `commit`：tree + 父提交 + 作者 + 时间 + 信息
- **索引**：`.mcvc/index`，即暂存区。
- **引用**：`.mcvc/refs/heads/*` 与 `.mcvc/HEAD`，支持多分支。
- **两层变更检测**（`.mcvc/wtree-cache`，对应 Git 的 stat 缓存）：
  1. 文件级：比较每个 `.mca` 的大小 + 修改时间，没变则整文件跳过；
  2. 区块级：文件变了则只读 8 KiB 头部，按「时间戳 + 位置项」逐区块判断，
     只重新解压+哈希真正变化的区块。

## 当前限制

- 只版本化 `region/`（方块数据），不包含 `entities/`、`poi/`；
  `checkout` 也只重写方块区域文件。
- 区块压缩统一以 zlib 写回；LZ4 区块可读取但写回时转为 zlib。
