# 日志 sink（CrySystem 补齐 · 子项目 2）设计

## 1. 背景与目标

CrySystem 的 `Log.cpp` 提供详细级别、日志文件、回调和输出到控制台。Break 的 `engine/src/core/log.c` 只把带颜色的一行写到 stderr，并且只有一个全局最低级别。具体问题：

- 编辑器控制台环收不到 `LOG_*`：`src/editor`、`apps/editor` 里的 `LOG_WARN`/`LOG_ERROR`（例如 `editor_scene.c` 的侧车告警、`editor_hot_reload.c` 的线程停止失败）只出现在终端。
- 没有日志文件，没有时间戳，`core_app` 和编辑器都不能用参数或 CVar 调日志级别。

**目标**：在 `log.c` 上加有界的 sink 注册（回调接收结构化记录）、可选的文件 sink、时间戳与线程无关的格式化；`core_app` 与编辑器用子项目 1 的控制台 CVar 控制级别和日志文件；编辑器把 `LOG_*` 送进控制台环。

## 2. 约束

- `log.c` 被 93 个目标直接编入，其中不少不链接线程库。新代码只用 C11 `<stdatomic.h>`（与 `profiler.c` 的 `atomic_flag` 自旋锁同一做法），不引入 pthread 依赖，不分配堆内存。
- 现有 API（`log_set_level`、`log_write`、`LOG_*` 宏）与 stderr 输出格式保持不变；默认没有任何 sink 时行为与现在逐字节相同。
- 任意线程都会调用 `log_write`（IO 线程、网络线程、热重载 worker）。

## 3. 方案取舍

- **采用：在 `log.c` 内加固定容量的 sink 表**，每个 sink 有自己的最低级别；`log_write` 先格式化一次消息到栈缓冲，再按 sink 分发。分发期间持有一个 `atomic_flag` 自旋锁，保证注册/注销与分发互斥、各 sink 收到的顺序一致。等待者自旋 64 次后让出 CPU（POSIX `sched_yield`，在 libc 里；Win32 `SwitchToThread`，在 kernel32 里），持锁线程卡在 stderr 或 sink 里时不会占满一个核，也不新增链接依赖。sink 回调必须快、不能阻塞，也不能去拿其他线程可能在调用 `LOG_*` 时持有的锁。
- **不采用：消息队列 + 后台线程。** 需要线程库并改变“返回时已写出”的语义，崩溃前最后几行可能丢失。
- **不采用：只给编辑器加一个专用钩子。** 解决不了文件日志与 `core_app` 的需求。

## 4. 组件

### 4.1 `log.h` 扩展（只增不改）

```c
#define LOG_MAX_SINKS 8u
#define LOG_MESSAGE_CAPACITY 1024u

typedef struct LogRecord {
    LogLevel level;
    const char *file;     /* basename */
    int line;
    const char *message;  /* NUL-terminated, <= LOG_MESSAGE_CAPACITY-1 bytes, valid UTF-8 boundary */
    u64 time_us;          /* microseconds since the first log_write in the process (monotonic) */
} LogRecord;

typedef void (*LogSinkFn)(const LogRecord *record, void *user);
typedef u32 LogSinkHandle;  /* 0 = invalid */

LogSinkHandle log_add_sink(LogSinkFn fn, void *user, LogLevel min_level);
bool log_remove_sink(LogSinkHandle handle);
bool log_set_sink_level(LogSinkHandle handle, LogLevel min_level);
void log_set_stderr_enabled(bool enabled);
LogLevel log_get_level(void);
const char *log_level_name(LogLevel level);  /* "TRACE" .. "FATAL" */
bool log_parse_level(const char *text, LogLevel *out);  /* case-insensitive names */

/* File sink: appends "<seconds>.<micros> [LEVEL] file:line message\n", no colors. */
typedef struct LogFileSink LogFileSink;
LogFileSink *log_file_sink_open(const char *path, LogLevel min_level);
LogFileSink *log_file_sink_open_limited(const char *path, LogLevel min_level, u64 max_bytes);
u64 log_file_sink_failures(const LogFileSink *sink);
u64 log_dropped_reentrant(void);
void log_file_sink_close(LogFileSink *sink);
```

- 全局最低级别 `log_set_level` 仍决定 stderr 输出，同时是快速过滤：一条记录只有在“stderr 开启且级别达到全局最低级别”或“至少一个 sink 的级别达到”时才格式化。
- 句柄带代际（低 8 位槽位，高 24 位代际），注销后旧句柄失效，返回 false。
- sink 回调中再调用 `log_write` 会被丢弃（用 `_Thread_local` 重入标记防止递归与死锁），并计入 `log_dropped_reentrant()` 计数。
- 消息超过 1023 字节时在 UTF-8 边界截断，末尾加 `...`。
- `time_us` 由 `log.c` 自带的单调时钟提供：POSIX `clock_gettime(CLOCK_MONOTONIC)`，Windows `QueryPerformanceCounter`；不依赖 `platform/time.c`（很多目标不编它）。

### 4.2 文件 sink

- `log_file_sink_open` 以追加方式打开文件并注册 sink；写失败只计数（`log_file_sink_failures`），不递归记日志。每条记录后 `fflush`，`FATAL` 记录后再 `fsync`（POSIX）/`_commit`（Windows）。
- 文件大小上限：可选参数 `max_bytes`（0 为不限，文件里已有的字节也计入）；在文件将要超过 `max_bytes` 之前停止写记录，之后可能再写一行 `[log truncated at N bytes]`。打开时文件已经达到或超过 `max_bytes` 则什么都不写，反复重开同一文件不会每次多一行截断提示。超长的一行（文件名加消息超出行缓冲）在 UTF-8 边界截断。为保持 API 简单，第一版只提供 `log_file_sink_open_limited(path, min_level, max_bytes)`，`log_file_sink_open` 等于 `max_bytes = 0`。
- 文件 sink 不带颜色，时间写成相对进程首条日志的 `秒.微秒`（例如 `12.003456`），不做墙钟时间，避免依赖时区。

### 4.3 `core_app` 接线

- 新 CVar：`log.level`（字符串，默认 `info`，合法值 `trace/debug/info/warn/error/fatal`）、`log.file`（字符串，默认空；`REQUIRE_RESTART`；非空时启动阶段打开文件 sink）。`BreakCVarDesc` 没有校验器，注册表也拒绝在变更回调里写入，所以 `log.level` 没有变更回调：在启动锁定（`break_cvar_lock_startup`）之后用 `log_parse_level` 校验一次，调用 `log_set_level` 并把 CVar 改写为小写名；非法值输出 `invalid log.level '<v>'` 并以 2 退出。
- 新参数 `--log-level LEVEL` 与 `--log-file PATH`，与 `+log.level=...`、`+log.file=...` 按 argv 顺序决定（与子项目 1 的 `--frames` 同一规则）。`--log-level` 在出现处立即用 `log_parse_level` 校验，非法值即使后面有 `+log.level=info` 也以 2 退出（`invalid log.level '<v>'`）。
- `--log-file` 的路径保存在 CVar 之外（不受 127 字节字符串容量限制）。先后规则：后面的 `+log.file` 清掉它；每次 `--log-file` 时记下当时 `log.file` 的值，结束时只有 `log.file` 仍等于这个值才用 `--log-file`，否则（后面的 `+exec` 脚本改了 `log.file`）用 CVar。`--config` 在处理 argv 之前执行，所以它设置的 `log.file` 总会被 argv 里的 `--log-file` 覆盖。
- 运行结束时关闭文件 sink。

### 4.4 编辑器接线

- 编辑器 shell 创建时注册一个 sink（级别默认 `info`），把记录写进共享控制台环，格式 `[WARN] file:line message`（超长按环宽在 UTF-8 边界截断）。
- 只有 owner 线程能写控制台环，而日志可能来自任意线程（多个生产者），所以 sink 回调一律把记录放进一个 `atomic_flag` 保护的 64 条环形暂存区，包括 owner 线程自己产生的记录，以保持顺序；`break_editor_shell_tick` 在 owner 线程上取出并写入控制台环。暂存区满时丢弃最旧的一条并计数，下一次 tick 输出一行 `[log] dropped N line(s)`。
- shell 销毁前注销 sink。
- 编辑器控制台（子项目 1）新增控制台命令 `log.level [name]`（全局级别，`log_set_level`）与 `log.console_level [name]`（该 shell 的 sink 级别，`log_set_sink_level`），不是 CVar：`BreakCVarDesc` 没有校验器，非法名字无法在写入时拒绝，而注册表又拒绝在变更回调里回写，所以改成命令，未知名字返回 `INVALID`，无参数时打印当前值。

## 5. 测试（先写失败测试再实现）

- `test_log`（新）：
  - 无 sink 时 stderr 输出与旧格式一致（重定向 stderr 到临时文件比对）。
  - 注册/注销、句柄代际失效、上限 8、每 sink 级别过滤、全局级别与 sink 级别相互独立、`log_set_stderr_enabled(false)`。
  - 超长消息在 UTF-8 边界截断。
  - 回调内 `log_write` 被丢弃并计数，不死锁。
  - 多线程：4 个线程在同一起跑闸门（原子计数）后各写 100000 条到一个计数 sink，每线程条数、总数正确，回调互不重叠，每线程内顺序递增（只在有 pthread 的 Linux 测试构建中注册）。
  - `log_parse_level` / `log_level_name`。
  - 文件 sink：内容格式、追加、`max_bytes` 截断行、打开失败返回 NULL。
- `core_app` 合同测试：`--log-file` 写出文件且包含启动行；`--log-level warn` 抑制 INFO；`+log.level=nope` 以 2 退出；`--log-level debug +log.level=error` 后者生效。
- `test_editor_shell`：`LOG_WARN` 进入控制台环（tick 之后）；非 owner 线程写入的记录在 tick 后出现；暂存区溢出计数行；`log.console_level error` 后 WARN 不再进入；shell 销毁后 sink 已注销（再次 `LOG_WARN` 不崩溃）。
- 验证：普通 Debug 全量、ASan+UBSan、TSan（`test_log` 多线程用例与 `test_editor_shell` 的跨线程用例）、zig Windows 交叉编译 `log.c`、命名契约、原生 CI。

## 6. 不在范围

- 分频道（按子系统名过滤）、日志轮转、远程日志上传、结构化 JSON 日志。
- 改写现有 `LOG_*` 调用点。

## 7. 假设（自动模式下的默认决定）

- 采用第 3 节方案；sink 上限 8、消息上限 1024 字节、编辑器暂存区 64 条。
- 级别名大小写不敏感，CVar 存小写。
- `core_app` 的 `log.file` 为 `REQUIRE_RESTART`；`log.level` 运行期可改（`core_app` 目前运行期无控制台，所以实际只在启动阶段生效）。
