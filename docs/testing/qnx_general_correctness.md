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
