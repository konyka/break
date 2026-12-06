# 系统事件分发器（CrySystem 补齐 · 子项目 7）设计

## 1. 背景与目标

CrySystem 的 `CSystemEventDispatcher`（`SystemEventDispatcher.cpp`，33 行）是一个 `std::vector<ISystemEventListener*>`：`RegisterListener` 去重后追加，`OnSystemEvent(event, wparam, lparam)` 按注册顺序同步调用每个监听者。事件枚举 `ESystemEvent` 见 `CryCommon/ISystem.h`，包括焦点、移动、尺寸、关卡加载开始/结束、关卡卸载/卸载后、关停、语言切换、全屏切换，以及从 `ESYSTEM_EVENT_USER = 0x1000` 开始的自定义事件。原实现在分发中移除监听者会使迭代器失效。

Break 现状：`runtime_bus` 是跨线程、带队列与版本的消息总线，属于可选库 `runtime_core`；`break_kernel` 有关卡 load/unload 钩子，只有一个使用方。没有“同一线程内、多个子系统订阅生命周期事件”的分发器，`core_app` 的关卡生命周期只写 trace。

**目标**：提供一个单线程、有界、可重入的系统事件分发器，并在 `core_app` 的关卡与关停生命周期上分发事件，日志监听者在 DEBUG 级别记录每个事件。

## 2. 组件

### 2.1 `break_system_event`（`engine/src/system/break_system_event.{h,c}`，编进 `break_console`）

```c
typedef enum BreakSystemEvent {
    BREAK_SYSTEM_EVENT_FOCUS_CHANGED = 1,   /* a: 1 获得焦点，0 失去 */
    BREAK_SYSTEM_EVENT_RESIZE,              /* a: 宽，b: 高 */
    BREAK_SYSTEM_EVENT_LEVEL_LOAD_START,    /* a: 本次加载将使用的 generation */
    BREAK_SYSTEM_EVENT_LEVEL_LOAD_END,      /* a: generation，b: 1 成功，0 失败 */
    BREAK_SYSTEM_EVENT_LEVEL_UNLOAD,        /* a: 即将销毁的 generation */
    BREAK_SYSTEM_EVENT_LEVEL_POST_UNLOAD,   /* a: 已销毁的 generation */
    BREAK_SYSTEM_EVENT_LANGUAGE_CHANGED,    /* a: 新语言编号 */
    BREAK_SYSTEM_EVENT_SHUTDOWN,
    BREAK_SYSTEM_EVENT_USER = 0x1000u       /* 0x1000..0xFFFF 留给使用方 */
} BreakSystemEvent;

typedef u32 BreakSystemEventListenerId;      /* 0 无效 */
typedef void (*BreakSystemEventFn)(u32 event, u64 a, u64 b, void *user);

BreakSystemEventDispatcher *break_system_event_dispatcher_create(void);
void break_system_event_dispatcher_destroy(BreakSystemEventDispatcher *d);
BreakSystemEventListenerId break_system_event_add_listener(BreakSystemEventDispatcher *d,
                                                           BreakSystemEventFn fn, void *user);
bool break_system_event_remove_listener(BreakSystemEventDispatcher *d,
                                        BreakSystemEventListenerId id);
u32 break_system_event_listener_count(const BreakSystemEventDispatcher *d);
u32 break_system_event_dispatch(BreakSystemEventDispatcher *d, u32 event, u64 a, u64 b);
u64 break_system_event_dropped(const BreakSystemEventDispatcher *d);
const char *break_system_event_name(u32 event);
```

- **容量**：最多 `BREAK_SYSTEM_EVENT_MAX_LISTENERS`（32）个监听者，内嵌数组，创建后不再分配。
- **注册**：`fn` 为 NULL、同一 (`fn`, `user`) 已注册、表满时返回 0。id 为每个分发器的递增序号，不复用（与 `VFSMountId` 相同）。
- **合法事件**：1..`SHUTDOWN` 与 `USER`..0xFFFF。其他值 `dispatch` 返回 0，计入 `dropped`。
- **顺序**：按注册顺序调用；返回本次实际调用的监听者数。
- **重入**：
  - 回调中移除任意监听者（包括自己）是安全的：分发开始时快照 id，调用前按 id 重新查找，移除时立即压缩表，被移除者在本次分发中不再被调用。
  - 回调中注册的监听者从下一次分发开始接收。
  - 回调中可以再次 `dispatch`，嵌套深度上限 `BREAK_SYSTEM_EVENT_MAX_DEPTH`（4）。超过时返回 0，计入 `dropped`。
  - 回调中不得销毁分发器。
- **线程**：只能在创建它的线程使用，不加锁。跨线程投递用 `runtime_bus`。
- **名字**：`break_system_event_name` 返回 `focus_changed`、`level_load_start` 等小写名字，`USER` 区间返回 `user`，其余返回 `unknown`。

### 2.2 `core_app` 接线

`core_app_run` 在 `runtime_running` 之前创建分发器，并注册一个日志监听者。该监听者写 `LOG_DEBUG("system event: %s a=%" PRIu64 " b=%" PRIu64)`，默认 INFO 级别下不输出，用 `--log-level DEBUG` 可见。分发点如下：

| 事件 | 位置 |
|---|---|
| `LEVEL_LOAD_START` | `core_app_level_load` 与 checkpoint `load` 开始暂存之前，a 为 `next_generation` |
| `LEVEL_LOAD_END` | 两条加载路径返回前；成功时 a 为新 generation、b=1，失败时 a 为尝试的 generation、b=0 |
| `LEVEL_UNLOAD` / `LEVEL_POST_UNLOAD` | `app_destroy_level` 的四个调用点：commit 替换旧关卡、`core_app_unload_level`（场景 `unload` 与协调器 destroy 回调）、协调器停止后的 GPU 分支、回滚；分别在销毁前和销毁后 |
| `SHUTDOWN` | 场景正常结束、`break_runtime_coordinator_stop` 之前 |

`core_app` 的 trace 不变，因此现有逐字节比较 trace 的测试不受影响。

## 3. 测试

- `test_break_system_event`（C 单元测试）：注册/去重/表满/NULL；id 不复用；顺序；非法事件计入 dropped；`USER` 区间；回调中移除自己、移除后面的监听者、移除前面的监听者；回调中注册；嵌套分发与深度上限；名字表。
- `test_core_app_target_contract`：`--log-level DEBUG --log-file` 跑一个单关卡场景，日志中依次出现 `level_load_start`、`level_load_end ... b=1`、`shutdown`；带 `unload` 事件的场景出现 `level_unload` 与 `level_post_unload`；默认级别下日志中没有 `system event:`。
- `test_break_console_target_contract`：`break_system_event.c` 属于 `break_console`。

## 4. 不做

- 不接 `FOCUS_CHANGED`、`RESIZE`、`LANGUAGE_CHANGED` 的生产分发：`core_app` 没有窗口，编辑器的语言切换已有直接的重翻译路径。这几个枚举值先保留，供后续接线。
- 不做跨线程投递（由 `runtime_bus` 负责）、优先级与事件过滤掩码。
