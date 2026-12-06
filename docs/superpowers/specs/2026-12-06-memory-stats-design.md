# 进程内存统计（CrySystem 补齐 · 子项目 4）设计

## 1. 背景与目标

CrySystem 有 `MemoryManager`、`CrySizer` 各模块内存统计、`MemReplay` 和 `BudgetingSystem`。Break 现状：

- `core/alloc.h` 有 heap/arena/debug 分配器，`debug_alloc` 统计总量与峰值，但 `src/` 与 `apps/` 中没有生产调用。
- 没有任何进程级内存采样（RSS、峰值、虚拟内存）。全源码树只有 `break_integrity.c` 读 `/proc/self/status`，用途是反调试。
- Lua 运行时已有 `break_lua_runtime_memory_in_use`，但没有地方显示它。

**目标**：提供跨平台的进程内存采样，并让用户真正看得到：`core_app` 在 trace 中记录启动与结束时的内存，编辑器控制台提供 `mem` 命令。不做按子系统打标签的分配统计（改所有分配点，范围过大）。

## 2. 组件

### 2.1 `platform_memory`（`engine/src/platform/platform_memory.{h,c}`，编进 `engine`）

```c
typedef struct PlatformMemoryInfo {
    u64 resident_bytes;       /* current RSS / working set */
    u64 peak_resident_bytes;  /* max RSS / peak working set; 0 if unknown */
    u64 virtual_bytes;        /* VmSize / private bytes; 0 if unknown */
} PlatformMemoryInfo;

bool platform_memory_query(PlatformMemoryInfo *out);
```

- Linux：解析 `/proc/self/status` 的 `VmRSS`、`VmHWM`、`VmSize`（kB 行），固定 4 KiB 栈缓冲读取，不分配。缺少字段时该字段为 0；`VmRSS` 缺失则返回 false。
- Windows：`GetProcessMemoryInfo`（`psapi`，链接 `psapi`，或用 `K32GetProcessMemoryInfo` 免额外库）取 `WorkingSetSize`、`PeakWorkingSetSize`、`PrivateUsage`（需 `PROCESS_MEMORY_COUNTERS_EX`）。使用 `K32GetProcessMemoryInfo`（kernel32），不新增链接库。
- macOS：`task_info(mach_task_self(), MACH_TASK_BASIC_INFO, ...)` 取 `resident_size`、`resident_size_max`、`virtual_size`。
- 其他平台（QNX 等）：返回 false。
- 线程安全，可在任意线程调用；不写日志。

### 2.2 格式化助手

`bool platform_memory_format_bytes(u64 bytes, char *out, usize capacity)`：输出 `512 B`、`12.3 KiB`、`45.6 MiB`、`1.2 GiB`（1024 进制，一位小数）。放在同一文件，供两个使用方共用。

### 2.3 `core_app`

- `core_app_run` 在 `runtime_running` 之后与 `runtime_stopped` 之前各写一行 trace：`COREAPPTRACE version=1 event=memory stage=start|stop rss=<bytes> peak=<bytes> virtual=<bytes>`；查询失败时写 `event=memory stage=... result=unavailable`。
- trace 是 `core_app` 已有的诊断输出通道，现有 trace 解析测试按事件名过滤，新增事件不影响它们（实现时逐个核对按行计数的断言）。

### 2.4 编辑器

- 控制台命令 `mem`：输出三行：
  - `process rss <x> (peak <y>), virtual <z>`，查询失败时输出 `process memory unavailable` 并返回 `FAILED`；
  - `lua <x> in use`（Lua 控制台核心不可用时省略）。
- 需要编辑器 Lua 控制台核心暴露运行时内存：在 `editor_lua.h` 增加 `usize break_editor_lua_memory_in_use(const BreakEditorLuaConsole *)`。

## 3. 测试（先写失败测试再实现）

- `test_platform_memory`（新，链接 `platform_memory.c`）：
  - Linux：`query` 成功，`resident_bytes > 0`、`peak >= resident`；分配并触碰 64 MiB 后 `resident` 增加至少 32 MiB；释放后 `peak` 不减少。
  - 解析器单元测试：把解析函数 `platform_memory_parse_proc_status(const char *text, PlatformMemoryInfo *out)` 公开在测试宏下，喂入固定文本（含缺失字段、非法数字、超大值、无尾换行）。
  - 格式化：边界值 0、1023、1024、1536、1 MiB−1、1 GiB、`UINT64_MAX`，容量不足返回 false。
  - 非 Linux 平台由 CI lane 运行 `query` 的基本断言（成功或明确不支持），macOS 与 Windows lane 均有 headless 测试。
- `core_app` 合同测试：trace 中 `event=memory stage=start` 与 `stage=stop` 各一行，`rss` 为正整数，`peak >= rss`（Linux）。
- `test_editor_shell`：执行 `mem` 后控制台环出现 `process rss ` 与 `lua `；Lua 核心降级时只有进程行。
- 验证：普通 Debug 全量、ASan+UBSan focused、zig 交叉编译（Windows、macOS 两种架构）`platform_memory.c`、命名契约、原生 CI（Windows 与 macOS lane 实际运行 `test_platform_memory`）。

## 4. 不在范围

按子系统打标签的分配统计、分配记录/回放、内存预算告警、GPU 显存统计、`runtime_metrics` 接入（目前没有生产使用方）。

## 5. 假设（自动模式下的默认决定）

- Windows 用 `K32GetProcessMemoryInfo`，避免新增 `psapi` 链接。
- `core_app` 只在开始与结束各采样一次，不做周期采样。
- 编辑器只提供按需的 `mem` 命令，不加常驻面板。
