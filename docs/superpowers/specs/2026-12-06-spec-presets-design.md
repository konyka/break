# 硬件规格探测与质量预设（CrySystem 补齐 · 子项目 6）设计

## 1. 背景与目标

CrySystem 的 `AutoDetectSpec.cpp` 在首次启动时探测 CPU/GPU/内存，写出 `sys_spec`（低/中/高/超高），`SystemInit.cpp` 再按 `sys_spec_*` 分组批量设置一组渲染 CVar。Break 现状：

- 只有 `task.c` 的 CPU 核数探测，没有内存总量与 GPU 类型的统一采集，也没有质量等级。
- `engine_demo`（`src/main.c`）的画质由一组写死的默认值决定：`render_scale_idx = 1`（0.5）、`fxaa_preset = 1`、`bloom_preset = 2`、`ssao_preset = 2`，运行中可用按键循环切换；另有 `BREAK_TAA`、`BREAK_BLOOM` 等环境变量开关。
- RHI 已能给出设备类型（`RHIDeviceInfo.device_type`：集成、独立、虚拟、CPU、OTHER、UNKNOWN），但只有 Vulkan 报告真实类型；OpenGL 对软件渲染器（llvmpipe/softpipe/SwiftShader）报 CPU、其余报 OTHER，D3D12 与 Metal 固定报 UNKNOWN。

**目标**：提供一个纯 CPU 的规格分级模块，从硬件快照算出质量等级，并把等级映射为 `engine_demo` 已有的几项画质设置；`engine_demo` 启动时按设备自动选择，`BREAK_SPEC=low|medium|high|ultra` 可覆盖。

## 2. 组件

### 2.1 `spec_preset`（`engine/src/renderer/spec_preset.{h,c}`，编进 `engine`）

```c
typedef enum SpecLevel {
    SPEC_LEVEL_LOW = 0,
    SPEC_LEVEL_MEDIUM,
    SPEC_LEVEL_HIGH,
    SPEC_LEVEL_ULTRA
} SpecLevel;

typedef struct SpecHardware {
    u32 cpu_threads;          /* 0 = unknown */
    u64 system_memory_bytes;  /* 0 = unknown */
    RHIDeviceType gpu_type;   /* RHI_DEVICE_TYPE_UNKNOWN if not known */
} SpecHardware;

typedef struct SpecPreset {
    u32 render_scale_index;   /* index into {0.3, 0.5, 0.75, 1.0} */
    u32 fxaa_preset;          /* 0..2 */
    u32 bloom_preset;         /* 0..3 */
    u32 ssao_preset;          /* 0..3 */
    bool taa;
} SpecPreset;

SpecLevel spec_level_detect(const SpecHardware *hw);
bool spec_preset_for_level(SpecLevel level, SpecPreset *out);
const char *spec_level_name(SpecLevel level);               /* "low".."ultra" */
bool spec_level_parse(const char *text, SpecLevel *out);     /* case-insensitive */
```

分级规则（固定、可测，第一版保守）：

| 条件 | 等级 |
|---|---|
| GPU 为 CPU 或虚拟设备，或内存 < 4 GiB，或线程数 < 4 | low |
| GPU 不是独立显卡（集成、OTHER 或 UNKNOWN），或内存 < 8 GiB，或内存未知 | medium |
| GPU 为独立显卡，内存 ≥ 16 GiB，线程数 ≥ 8 | ultra |
| 其余（独立显卡，内存 ≥ 8 GiB） | high |

未知字段（0 或 UNKNOWN）本身不触发 low 的降级条件，也不满足 high 或 ultra 的条件：只有确认是独立显卡（`RHI_DEVICE_TYPE_DISCRETE`）且内存已知、≥ 8 GiB 时才能到 high/ultra，其余落在 medium（第二行），即现有默认画质。原因是各后端报告 GPU 类型的能力不同：Vulkan 能区分独立/集成显卡，OpenGL 报 OTHER，D3D12 与 Metal 报 UNKNOWN，集成显卡和 Apple silicon 也会这样报，不能据此提高画质。规则按表中顺序逐行匹配，先命中者生效。

预设表（与 `main.c` 现有选项表一致，`medium` 即现有默认值）：

| 等级 | render_scale_index | fxaa | bloom | ssao | taa |
|---|---|---|---|---|---|
| low | 0（0.3） | 0 | 0 | 0 | false |
| medium | 1（0.5） | 1 | 2 | 2 | true |
| high | 2（0.75） | 1 | 2 | 2 | true |
| ultra | 3（1.0） | 2 | 3 | 3 | true |

### 2.2 硬件快照采集

- `cpu_threads`：复用 `task.c` 的探测。把 `platform_cpu_count` 移到 `platform/platform_cpu.{h,c}`（`u32 platform_cpu_thread_count(void)`），`task.c` 与规格模块共用。
- `system_memory_bytes`：新增 `u64 platform_system_memory_bytes(void)`（同一文件）：Linux/POSIX `sysconf(_SC_PHYS_PAGES) * sysconf(_SC_PAGESIZE)`，Windows `GlobalMemoryStatusEx`，macOS `sysctlbyname("hw.memsize")`，其他返回 0。
- `gpu_type`：调用方从 `rhi_device_get_info` 取得。

### 2.3 `engine_demo` 接线

- 设备创建后：采集快照 → `spec_level_detect`；若 `BREAK_SPEC` 设置且可解析则覆盖，不可解析时 `LOG_WARN` 并沿用自动结果。
- 用 `spec_preset_for_level` 的结果设置 `render_scale_idx`、`fxaa_preset`（并同步 `fxaa_sys.threshold`）、`bloom_preset`（同步 `postfx.bloom_strength`）、`ssao_preset`（同步 `ssao.radius`）、`taa_enabled`。这些值必须在现有的 `BREAK_TAA`、`BREAK_BLOOM` 环境开关**之前**应用，使开关仍然生效。
- 启动日志输出一行：`spec: level=<name> source=auto|env cpu_threads=N memory=<bytes> gpu=<type>`。
- 运行时的按键循环切换保持不变。

## 3. 测试（先写失败测试再实现）

- `test_spec_preset`（新，纯 C，不链接 `engine`，只编 `spec_preset.c`）：
  - 分级表每一行的正例与边界（4 GiB、8 GiB、16 GiB 的上下各一字节；4/8 线程；每种 GPU 类型）。
  - 未知字段：全部未知 → medium；GPU 为 OTHER 或 UNKNOWN、内存与线程都很高 → medium；独立显卡但内存未知 → medium。
  - 预设表四行与 `main.c` 选项表的取值范围一致（索引不越界）。
  - `spec_level_parse`/`spec_level_name` 往返、大小写、非法值。
- `test_platform_cpu`（新）：`platform_cpu_thread_count() >= 1`；`platform_system_memory_bytes()` 在 Linux 上 > 256 MiB 且不小于当前进程 RSS。
- `engine_demo`：增加源码契约，断言预设应用位于 `BREAK_TAA`/`BREAK_BLOOM` 处理之前，且 `medium` 预设等于现有默认值（防止自动分级悄悄改变现有默认画质）。
- 验证：普通 Debug 全量、ASan+UBSan（新测试）、zig 交叉编译 Windows 与 macOS（`spec_preset.c`、`platform_cpu.c`、`task.c`）、命名契约、原生 CI。

## 4. 不在范围

- CVar 分组（`sys_spec_*`）：`engine_demo` 没有控制台；控制台宿主（`core_app`、编辑器）不使用这些画质参数。
- GPU 显存容量、驱动黑名单、基准测试式自动调优、`EnginePropertyBlending`。

## 5. 假设（自动模式下的默认决定）

- 分级规则如 §2.1，保守：只有确认的独立显卡、8 GiB 以上才到 high，再加 16 GiB 以上、8 线程以上才到 ultra；不报告 GPU 类型的后端（OpenGL、D3D12、Metal）最高为 medium。
- 规格模块放在 `renderer/`，因为预设内容是画质设置；硬件采集放在 `platform/`。
- 自动分级会改变部分机器上的启动画质（例如集成显卡仍为 medium，与现有默认一致；独立显卡机器会提高到 high/ultra）。这是有意的变化，文档写明，`BREAK_SPEC=medium` 可恢复旧默认。
