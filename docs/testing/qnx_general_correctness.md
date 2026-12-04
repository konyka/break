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
