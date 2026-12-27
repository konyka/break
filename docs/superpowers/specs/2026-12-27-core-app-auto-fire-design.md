# core_app 零冷却自动开火设计

日期：2026-12-27

## 目标与范围

正式 remote input 当前只在 fire 按下边沿生成一个 BRCF。这个切片为当前 core_app 的固定零冷却武器增加显式自动模式：按住 fire 时，每个新接受的服务端快照最多生成一个重复请求，松开或 scenario 退出后停止。

默认模式、服务端武器定义、冷却、ammo、伤害、replay、BRCF/BRCE/BRPJ 和 Snowflake 不变。非零冷却的通用自动武器节奏需要可靠拒绝回执或配置协商，不在本切片；本项不冒充完整 Cry ActionMap activation/hold 或通用自动武器。

## 方案比较

### 采用：快照驱动、显式零冷却自动重复

复用现有 RemoteFireSlot、sequence、prepare/mark_sent/SHOT ACK/compaction。输入只在快照边界追加，服务端仍独立裁决每一发。

### 不采用：客户端自由计时器持续发送

没有与服务端核心 tick 对齐，容易制造拒绝、无 ACK pending 和带宽洪峰。

### 不采用：本切片新增服务端 hold 协议

虽然可扩展到通用非零冷却，但需要按下/持续/松开 wire、断线清理和回执，是独立大切片，不用隐式 flag 滥用现有字段。

## 输入 API 与状态

新增 core_app 内部配置入口：

```c
BreakRuntimeError core_app_remote_input_set_automatic_fire(
    CoreAppRemoteInput *input, bool enabled);
```

NULL 返回 INVALID；默认 false。`CoreAppRemoteConfig` 增加 `bool automatic_fire`，remote open 创建 input 后调用。关闭只停止后续自动追加，已排队请求的 ACK/done 语义不变。

为识别真实按住状态，`core_app_actions` 增加内部 `fire_down` 查询：复用 `break_kernel_action_map_eval` 和 `CORE_APP_ACTION_FIRE`，不是根据键名猜测。每次 key/pad 事件应用后更新 `fire_held`，没有事件时保持。

私有 input 增加 automatic、fire_held、deferred physical edge 和调度统计。默认 false 路径逐字保持当前边沿 append。

## 快照调度事务

自动模式下，物理按下先记录 deferred edge，不立即 append；在 `core_app_remote_input_accept_snapshot` 的全部同快照事件应用后统一提交：

1. deferred physical edge 必须仍只 append 一次，即使同一快照随后松开；这保留单发点击语义。`fire_edges` 只在这里增加。
2. 若本快照已提交 physical edge，不再追加自动重复。
3. 否则只有 `fire_held && !quit_requested` 时追加一个 repeat，并增加新 `fire_repeats`。
4. 松开事件更新 fire_held=false，之后不再追加。退出不再产生 repeat。
5. stale/重复 snapshot 仍在输入事务前拒绝，不产生请求。

```mermaid
flowchart TD
    E[应用本快照全部输入事件] --> D{有 deferred 物理按下?}
    D -->|是| F[一个 edge slot；fire_edges++]
    D -->|否| H{fire_held 且未 quit?}
    H -->|否| X[本快照无新请求]
    H -->|是| R[一个 repeat slot；fire_repeats++]
    F --> Q[既有 FIFO prepare/mark_sent]
    R --> Q
    X --> Q
    Q --> S[唯一递增 sequence；真实 socket]
    S --> A[服务端零冷却/ammo/伤害裁决]
    A --> K[既有 SHOT ACK/compaction/done]
```

## 有界队列与背压

`append_fire` 区分 physical edge 与 automatic repeat：两者都占用既有 RemoteFireSlot 并增加 fire_pending，但只有 edge 增加 fire_edges，repeat 增加 fire_repeats。

- Physical edge 保持既有容量失败语义，不能因自动模式吞掉 OVERLOAD。
- Automatic repeat 遇到 `CORE_APP_SCENARIO_MAX_EVENTS` 时不使快照失败、不覆盖旧 slot；跳过本次追加并增加 `fire_backpressure`，后续快照有空位再试。
- `sent_unacknowledged_fire` 上限、FIFO sequence、mark_sent 原子性、SHOT ACK prefix compaction、pending/done 均复用现有代码。

## CLI 与生产接线

新增 `--auto-fire`，只对正式 `core_app --connect` 且提供输入 scenario 的路径有效；服务端或没有 scenario 时明确 CLI 错误，不静默无效。默认不加该选项，现有脚本输出不变。

`CoreAppRemoteInputStats`/`CoreAppRemoteStats` 在末尾追加 `fire_repeats` 与 `fire_backpressure`，既有 stats/trace 字段顺序不变。自动重复仍使用最新已呈现 snapshot 构造 origin/direction/max_distance=2000；客户端不直接写伤害。

## TDD 与验收

### Remote input 直接测试

- 默认 false：现有按下/松开/多次点击、sequence、ACK、done 全部原样。
- 自动：press 快照一个 edge；随后每个新快照一个 repeat；同快照 edge 不双发；release/quit 停止。统计 edge=1、repeat=N、pending/ACK 精确。
- press+release 同快照仍只有一个 edge；stale snapshot 不追加；切换 enabled=false 后停止但旧请求可完成。
- 填满 slot 后 repeat 非致命、backpressure 增加且旧 FIFO/sequence 不变；physical edge 的 OVERLOAD 仍原子。
- 变异“自动模式仍每事件立即 append”“同快照 edge+repeat”“release 后继续 repeat”分别 RED 并恢复。

### 真实生产回路

新增一个 CTest，使用真实 core_app 服务端和正式 remote client，复用 `core_app_remote_fire_view_server.scenario` 的动态 World 与 `core_app_remote_fire.bindings`，服务端保持零冷却 hitscan。直接输入测试仍用 tick 1–6 fixture 精确验证 tick 1–5 五发；生产回路不复用它，因为 TLS/AUTH 后首个 core snapshot 晚于 tick 1，既有首快照语义会跳过更早输入。

生产客户端 fixture 逐字继承已通过的 `core_app_remote_fire_production.scenario` header、tick 55 瞄准和 tick 400 退出，只改为 tick 60 按下、tick 65 松开。实际 accept_snapshot 每 tick 前进，因此产生 tick 60–64 共 **5 个 slot**：edge=1、repeat=4、sent=ACK=5、pending=0、backpressure=0，服务端 SHOT/DAMAGE 精确 5；默认关闭的相同 scenario 为 1 发/1 DAMAGE。

动态 World 的 presented tick 必须与最新 core snapshot 对齐才能 prepare/send，所以已排队 slot 可以在 release 后发送；release 只保证不再生成新 repeat。同一 presented-view 批次可包含多个 slot 并共享 view_tick，跨批 view_tick 只能向前；生产测试断言 send 数量、sequence=1..N 和 view_tick 不回退，不猜固定发送 tick。最终 SHOT/DAMAGE 数和 repeat=4 证明 release 后没有新增调度。

新增生产客户端 scenario 一个，复用动态 server fixture；CTest **732→733**，新增 CTest **1**。

### 最终门禁与文档

focused、纯库适用 TSan、默认全部目标、733 项完整 CTest、独立 fuzz、七项合同、独立审查、archive/clean Git checkout 均按既定范围执行。ASan+UBSan+LSan 保留 `test_core_app_remote_input test_core_app_remote_driver` 两目标构建及原 CTest 选择器 `^(test_core_app_remote_input|test_core_app_remote_driver)$`。`test_core_app_remote_driver` 在 CMake 中只有 `add_executable`、没有 `add_test`，所以该选择器的实际合同是 **remote_input CTest 1/1**，不是 2/2；不得为凑数新增 CTest 注册而改变 733 总数。

driver 的 sanitizer 验收由以下三个既有直接自检补足，三条命令均须 exit 0，`--self-test` 使用临时 report 并在结束时删除：

```bash
report=$(mktemp /dev/shm/core-app-auto-fire-asan-report.XXXXXX)
trap 'rm -f "$report"' EXIT
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ./build-core-app-auto-fire-asan/test_core_app_remote_driver --self-test "$report"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ./build-core-app-auto-fire-asan/test_core_app_remote_driver --prediction-view-self-test
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ./build-core-app-auto-fire-asan/test_core_app_remote_driver --prediction-context-self-test
```

ASan+UBSan+LSan 的 remote_input **1/1** 与三个直接自检均无诊断，纯库 TSan **1/1**。台账预计 **75→76 delivered**，开放行数不变；通用非零冷却自动武器仍明确开放。普通推送后按实际记录远端结果。

## 非目标

- 非零冷却自动节奏、武器模式协商、可靠拒绝回执或新 hold wire；
- 通用 ActionMap activation/修饰键、真实 muzzle、相机/辅助瞄准；
- 客户端本地伤害、共享 live World、跨 World 持久化；
- QNX、`#326` 和完整 CryENGINE parity。
