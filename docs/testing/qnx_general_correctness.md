# QNX general correctness

## 2026-12-04 — Task 1：平台时钟 deadline、EINTR 与未来时间戳

- `time_delta_since(last_us)` 在单调时钟读数小于或等于 `last_us` 时返回 `0.0`，避免未来时间戳触发无符号下溢；`time_microseconds_checked()`、Windows QPC checked clock 与现有失败/溢出测试 hook 保留。
- 普通 POSIX 的 `time_sleep_us(u64)` 保持相对睡眠：`nanosleep` 被 `EINTR` 中断后，以 kernel 写回同一个剩余 `timespec` 续睡，不改用全局绝对 deadline。
- QNX 先读取一次 `CLOCK_MONOTONIC`，将请求微秒规范化到绝对 deadline，再以 `TIMER_ABSTIME` 调用 `clock_nanosleep`；`EINTR` 重试使用同一 deadline，永久错误退出，读时钟失败不进入睡眠。
- Linux GNU/Clang 宿主测试通过链接器 wrap 注入系统调用结果。QNX 模拟目标仅私有定义 `ENGINE_PLATFORM_TIME_QNX_TEST=1`，正式库与 Linux 全局均不定义 `__QNX__`。

### 验证

| 配置 | focused 结果 |
|------|--------------|
| normal | 2/2 PASS，0 FAIL |
| ASan | 2/2 PASS，0 FAIL |
| UBSan | 2/2 PASS，0 FAIL |
| TSan | 2/2 PASS，0 FAIL |

normal 联合回归 `test_platform_time`、`test_platform_time_qnx`、`test_profiler`、`test_mipmap_stream`：4/4 PASS，0 FAIL。

**HOST SIM PASS**：QNX 用例验证了只读一次时钟、跨两次 `EINTR` 保持 `124 s + 1000000 ns` 的同一绝对 deadline、`EINVAL` 只调用一次，以及读时钟 `EIO` 时零次睡眠。

**真实 QNX NOT RUN**：本结果不是 qcc/Neutrino 交叉编译或目标机运行收据。

## 2026-12-04 — Review round 1：`time_t` 秒数边界

QNX deadline 在保留原有 `u64` 纳秒加法/乘法溢出检查之后，先将 `deadline_ns / 1000000000` 保存为 `u64 deadline_seconds`，再执行 `u64 -> time_t -> u64` round-trip；不相等即不睡。因此窄无符号类型截断和窄有符号类型产生负值都不能进入 `clock_nanosleep`。

宿主 64 位 `time_t` 无法自然覆盖 32 位边界，所以只有 `test_platform_time_qnx` 私有定义 `ENGINE_PLATFORM_TIME_QNX_TEST_MAX_TIME_T_SECONDS=4294967295ULL`，模拟 QNX 7.1 32 位 unsigned `time_t` 上限。该宏只在 `ENGINE_PLATFORM_TIME_QNX_TEST` 分支内增加预转换检查，没有替代真实 QNX 的通用 round-trip，也未传入正式 engine 或其他平台。

新增 HOST SIM 边界收据：

- `time_sleep_us(4294967296000000ULL)`（2^32 秒请求）读取一次时钟，但 `clock_nanosleep` 调用为 0；
- `time_sleep_us(4294967172000000ULL)` 到达可表示上限，调用一次睡眠，deadline 为 `tv_sec=4294967295`、`tv_nsec=999500000`，证明并非一律拒绝大值。

Round 1 实际重跑：normal、ASan、UBSan、TSan focused 各 **2/2 PASS，0 FAIL**；normal 两项时钟测试与 profiler/mipmap 联合回归 **4/4 PASS，0 FAIL**。证据仍为 **HOST SIM PASS**；**真实 32 位 QNX NOT RUN**。

## 2026-12-04 — Task 2：my_timer pending 单趟压缩

只替换 `my_timer_manager_fire()` 最外层 pending 提交段：`read_index/write_index` 单趟压缩取代逐项头删，失活项立即释放；首次 heap OOM 后当前项和未扫描项按原顺序保留并重设私有索引，供后续 fire 重试。其他 sweep 使用的 `timer_pending_reindex_from` 保留，Task 1 的两个平台时钟提交及其功能未改，公共 timer API 不变。

### RED / GREEN 正确性证据

Linux GNU/Clang `test_myui_timer_pending` 直接链接真实 `myui_core`，以 `--wrap=my_darray_remove_at` 计数且只在外层 fire 开启 probe；没有为测试修改生产行为。生产修改前，64 个 pending 的顺序断言全部通过，但操作数为 **64**，测试因 `observed_remove_calls != 0u` 失败；生产修改后操作数为 **0**，同一测试通过。48 个早 deadline 和 16 个晚 deadline 的回调逐项符合 deadline 优先、同 deadline 按 ID。

扩展 `timer_pending_heap_oom_preserves_added_timer` 为 8 个独立编号 context：首次 heap OOM 后的第一轮重试真实轨迹为 **[0]**，第二轮为 **[1, 2, 3, 4, 5, 6, 7]**。nested fire、回调取消、lease 和 deferred destroy 由原 window-manager 用例回归。

| 配置 | focused（pending、stress、window-manager） | 其他指定回归 |
|------|--------------------------------------------|--------------|
| normal | 3/3 PASS，0 FAIL | `test_myui_break_pal` 1/1 PASS |
| ASan | 3/3 PASS，0 FAIL | 未额外声明 |
| UBSan | 3/3 PASS，0 FAIL | 未额外声明 |

构建使用 `--parallel 3`，CTest 使用 `--parallel 3`。这些结果是 Linux 宿主 timer 单元/集成回归；**真实 QNX NOT RUN**。

### 性能测量（非门槛）

`test_myui_timer_stress` 仅检查单生产者 10,000 个 pending 全部创建、下一轮全部触发，并报告 7 次外层提交的当前中位数，没有墙钟上限，也未移植旧四生产者测试。本次 Debug 宿主记录：normal **1198 µs**、ASan **3078 µs**、UBSan **1780 µs**。性能数字只描述本次测量；正确性依据是上述 **64→0 操作数**、真实 OOM 顺序、生命周期回归及 sanitizer 结果。
