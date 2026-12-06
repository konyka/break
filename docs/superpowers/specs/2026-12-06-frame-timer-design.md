# 帧计时器（CrySystem 补齐 · 子项目 3）设计

## 1. 背景与目标

CrySystem 的 `Timer.cpp` 提供帧时间更新、时间缩放、按计时器暂停、帧平滑，以及 `t_Scale`、`t_Smoothing`、`t_FixedStep`、`t_MaxStep` 等控制台变量。Break 目前：

- `engine_frame`（`engine/src/engine.c`）直接用两帧之间的墙钟差作 `delta_time`，并把它写死截断到 0.1 s（R147）。`raw_delta_time` 保留未截断值，用于 FPS 统计。
- 时间缩放只有 `main.c` 里的 `slow_motion` 布尔值（物理乘 0.25），没有通用的时间缩放与暂停。
- 没有帧时间平滑，最大步长不可配置，模拟时间与 UI（真实）时间没有区分。

**目标**：提供一个纯 CPU、可确定测试的 `FrameTimer`，`engine_frame` 用它算 `delta_time`；时间缩放、暂停、平滑、最大步长与固定步长都可配置，并通过控制台 CVar 在 `core_app`（启动时）与 `engine_demo`（运行时）中调整。

## 2. 约束

- `Engine` 结构的现有字段（`delta_time`、`raw_delta_time`、`fps`、`frame_count`、`target_fps`、`last_frame_us`、`fps_accum`、`fps_frames`）与语义保持不变：默认配置下 `delta_time` 仍是截断到 0.1 s 的墙钟差，`main.c` 和其他调用方无须修改。
- 计时器本身不读时钟：输入是单调时钟微秒，便于测试与回放。`engine_frame` 负责读 `time_microseconds()` 并交给计时器。
- C11，固定大小，不分配内存，不依赖线程。

## 3. 方案取舍

- **采用：独立的 `frame_timer.{h,c}`（`engine/src/core/`），`Engine` 内嵌一个 `FrameTimer`。** 逻辑可单测，`engine_frame` 改动小。
- **不采用：直接在 `engine_frame` 里加分支。** 无法离线确定性测试，与 R147 的截断逻辑纠缠。
- **不采用：把缩放和暂停放进各个子系统。** 这正是现在 `slow_motion` 的问题：每个调用方各自乘系数。

## 4. 组件

### 4.1 `FrameTimer`（`engine/src/core/frame_timer.h`）

```c
#define FRAME_TIMER_SMOOTH_MAX 32u

typedef struct FrameTimerConfig {
    f64 time_scale;      /* >= 0; 1.0 = real time; 0 = frozen simulation */
    f64 max_step;        /* seconds, (0, 1]; default 0.1 (R147) */
    u32 smooth_frames;   /* 0 or 1 = off; 2..32 = moving average of raw deltas */
    f64 fixed_step;      /* 0 = off; else every frame advances by exactly this (seconds, (0, 1]) */
} FrameTimerConfig;

typedef struct FrameTimerSample {
    f64 real_delta;      /* unclamped wall delta (seconds), never negative */
    f64 ui_delta;        /* real_delta clamped to max_step; unaffected by pause/scale */
    f64 sim_delta;       /* simulation delta after clamp, then smoothing or fixed step, scale, pause */
    f64 sim_time;        /* accumulated sim_delta since init/reset */
    f64 real_time;       /* accumulated real_delta since init/reset */
    u64 frame;           /* number of ticks */
} FrameTimerSample;

typedef struct FrameTimer { /* fields private by convention */ } FrameTimer;

void frame_timer_default_config(FrameTimerConfig *out);
bool frame_timer_init(FrameTimer *t, const FrameTimerConfig *config, u64 now_us);
bool frame_timer_set_config(FrameTimer *t, const FrameTimerConfig *config); /* false: invalid, unchanged */
void frame_timer_get_config(const FrameTimer *t, FrameTimerConfig *out);
void frame_timer_set_paused(FrameTimer *t, bool paused);
bool frame_timer_paused(const FrameTimer *t);
void frame_timer_reset(FrameTimer *t, u64 now_us);
FrameTimerSample frame_timer_tick(FrameTimer *t, u64 now_us);
```

计算顺序（每次 `tick`）：

1. `real_delta = (now_us - last_us) / 1e6`；`now_us < last_us`（时钟回退）时为 0，`last_us` 更新为 `now_us`。
2. `ui_delta = min(real_delta, max_step)`。
3. 模拟步长基础值：`fixed_step > 0` 时为 `fixed_step`；否则 `smooth_frames >= 2` 时为最近 N 个“已截断到 max_step 的 real_delta”的平均值（环形缓冲，不足 N 个时按已有个数平均）；否则为 `ui_delta`。
4. `sim_delta = base * time_scale`；暂停时 `sim_delta = 0`。
5. `sim_time += sim_delta`，`real_time += real_delta`，`frame++`。

校验：`time_scale` 有限且 0..64；`max_step` 有限且 (0, 1]；`smooth_frames <= 32`；`fixed_step` 为 0 或有限且 (0, 1]。不合法时 `init` 返回 false 且不改 `t`，`set_config` 返回 false 且保留旧配置。

`set_config` 改变 `smooth_frames` 时清空平滑缓冲。暂停期间平滑缓冲照常更新（恢复后不出现跳变）。

### 4.2 `engine_frame` 接线

- `Engine` 新增字段 `FrameTimer timer;` 与 `f64 ui_delta_time;`（追加在结构体末尾）。
- `engine_init` 以默认配置初始化计时器（`time_scale 1`、`max_step 0.1`、平滑关、固定步长关），这与现有 R147 行为一致。
- `engine_frame`：`sample = frame_timer_tick(&e->timer, now_us)`；`e->raw_delta_time = sample.real_delta`；`e->delta_time = sample.sim_delta`；`e->ui_delta_time = sample.ui_delta`。FPS 统计照旧用 `raw_delta_time`。`last_frame_us` 继续更新（`target_fps` 节流仍用它）。
- 新增 `bool engine_set_timer_config(Engine *e, const FrameTimerConfig *c)`、`void engine_get_timer_config(const Engine *e, FrameTimerConfig *out)`、`void engine_set_paused(Engine *e, bool paused)`、`bool engine_paused(const Engine *e)`。

### 4.3 宿主与 CVar

- 控制台不进 `engine`（子项目 1 的约束），而目前同时具备控制台并使用 `engine_frame` 的宿主不存在：
  - `core_app` 的模拟时间由场景 tick 与 `--fixed-step` 驱动，不用 `engine_frame` 的 `delta_time`；
  - 编辑器有控制台，但播放状态有自己的帧计数，也不经过 `engine_frame`；
  - `engine_demo` 使用 `engine_frame`，但没有控制台。
- 因此本项目**不交付 CVar 助手**，避免再出现“已交付但没有生产使用方”的库。CVar 接入留到第一个同时满足两点的宿主出现时。
- `engine_demo` 的 `slow_motion` 保持原样（只让物理 0.25 倍）。改成全局时间缩放会让相机也变慢，属于没人要求的可见行为变化。

生产接线只有 `engine_frame`。调用它的程序是 `engine_demo`（`src/main.c`）与 `test_vulkan`，以及经 `EngineHost` 驱动的移动宿主；它们都通过它取得 `delta_time`，并获得暂停与缩放 API。`dxx_break` 不调用 `engine_frame`，不受影响。

## 5. 测试（先写失败测试再实现）

- `test_frame_timer`（新，纯 C，不链接 `engine`）：
  - 默认配置等价 R147：0.05 s 帧得 0.05；0.5 s 帧 `sim_delta` 与 `ui_delta` 都为 0.1，`real_delta` 为 0.5。
  - 时间缩放 0.25、0、2；暂停时 `sim_delta = 0` 而 `ui_delta`、`real_delta` 照常；恢复后正常。
  - 平滑：交替 10 ms/30 ms 帧在 N=4 时收敛到 20 ms；不足 N 帧时按已有帧平均；尖峰先被 `max_step` 截断再进入平均。
  - 固定步长：任意墙钟间隔都得到 `fixed_step * scale`。
  - 时钟回退得到 0 而不是巨大值。
  - `sim_time`/`real_time`/`frame` 累加；`reset` 清零并以新时间为基准。
  - 配置校验：每个字段的边界与非法值（NaN、负数、超上限）；失败时旧配置不变；改变 `smooth_frames` 清空缓冲。
- `test_engine_lifecycle`：默认配置下 `delta_time` 截断到 0.1 不变；`engine_set_timer_config` 设置 `time_scale = 0.5` 后，两帧之间相同墙钟间隔得到一半的 `delta_time`（用 `time_sleep_us` 控制间隔，断言区间而非精确值）；`engine_set_paused(true)` 后 `delta_time == 0` 且 `ui_delta_time > 0`。
- 验证：普通 Debug 全量、ASan+UBSan focused、zig Windows 交叉编译 `frame_timer.c` 与 `engine.c`、命名契约、原生 CI。

## 6. 不在范围

- CVar 助手与任何宿主的 CVar 接入，以及 `engine_demo` 慢放改为全局缩放（理由见 §4.3）。
- `core_app` 模拟时钟、编辑器播放计时。
- 多计时器（UI 计时器、游戏内计时器分组）与按计时器暂停。

## 7. 假设（自动模式下的默认决定）

- 计时器放在 `engine/src/core/`，编进 `engine`。
- `time_scale` 上限 64、平滑窗口上限 32 帧、`max_step` 范围 (0, 1]。
- `Engine` 新字段追加在结构体末尾，`Engine` 一律以零初始化后经 `engine_init` 使用（现有调用点都是 `Engine engine = {0};`）。

## 8. 实现记录（2026-12-06）

- 引擎层断言放在 `test_engine_mobile_host`（无头、假时钟，`time_sleep_us` 推进假时钟，因此断言是精确值），而不是 `test_engine_lifecycle`：后者链接真实平台，在无窗口环境下从不完成 `engine_init`。
- 平滑窗口在暂停与固定步长开启时都照常填充，切换回来不会跳变。
- 时钟回退时 `raw_delta_time` 为 0（旧代码 u64 回绕成巨大值）。
- 计时器 API 只应在 `engine_init` 成功后使用。
