# core_app 预测体二维化与二维可见范围（设计）

状态：已实现（2026-11-30，`f2030fbc`、`e06d2431` 与其后的 TLS 覆盖与文档提交）。先设计后实现，实现采用 TDD。

## 1. 背景

`core_app --prediction` 中每个连接驱动一个服务端拥有的预测体，状态是一维的：`[0] i32 位置`、`[4] i32 速度`，输入是 `[0] i32 加速度`（`core_app_network.h`「Prediction channel」）。`--world-replication` 下 8 个预测槽实体带组件 7（位置）、8（速度）、9（标志）、10（设备 `key_id`）。`--prediction-interest-radius N` 按 u32 位置环上的一维距离裁剪每个连接看到的槽（`core_app_prediction_slot_in_interest`）。

`docs/design/runtime_world_aoi_integration.md` 与 `docs/cross_engine/missing_capabilities.md` 把「多维位置与空间索引、`break_aoi` 网格接线」列为未交付。

## 2. 目标与非目标

目标：

1. 预测体改为二维：状态 16 字节 `[0] i32 x`、`[4] i32 vx`、`[8] i32 y`、`[12] i32 vy`；输入 8 字节 `[0] i32 ax`、`[4] i32 ay`。前 8 字节与旧布局含义相同。
2. 每一轴独立按旧规则推进：`v += a`，钳制到 ±`CORE_APP_PREDICTION_MAX_SPEED`，再 `p += v`（u32 回绕）；任一轴加速度超出 ±`CORE_APP_PREDICTION_MAX_ACCEL` 时整次拒绝，不写输出。
3. 预测槽实体新增组件 11（y，i32）与 12（vy，i32），写入规则与组件 7、8 相同（未打开或未认证时为 0）。
4. `--prediction-interest-radius N` 改为二维距离：每轴在 u32 环上取环距离 `d = min(Δ, 2^32 - Δ)`，判定 `dx² + dy² <= N²`，全部用 u64 整数计算，不用浮点。y 恒为 0 时结果与现在完全相同。
5. 半径取值范围、可靠日志路径与 publication 路径的接线、CLI 规则都不变。

非目标：

- 不接 `break_aoi` 的 `BreakSpatialIndex` 网格。理由：core_app 最多 8 个槽，逐对比较是 28 次整数运算；`break_aoi` 用 f32 坐标，u32 环上的位置超过 2^24 后失去精度，环回绕也无法表达。`break_aoi` 网格仍是有大量实体、有空间语义的宿主的接入路径（见 `runtime_world_aoi_integration.md` 2026-11-26 结论）。
- 不做三维。
- 不改固定诊断对象、组件 1..6、组件 9、10 的含义。

## 3. 设计

### 3.1 推进函数

`core_app_prediction_step` 签名不变（`BreakPredictionStepFn`），按 §2 目标 2 推进两轴。先校验两个加速度，全部合法后先读出两轴的位置与速度，再写任何输出；所有输入都在第一次写之前读完，所以 `out_state` 与 `state` 以任意方式重叠都安全。

### 3.2 判定函数

```c
bool core_app_prediction_slot_in_interest(u32 viewer_slot, const i32 viewer_position[2],
                                          bool viewer_occupied, u32 other_slot,
                                          const i32 other_position[2], bool other_occupied,
                                          u32 radius);
```

自己的槽恒为 true；任一方未占用为 false；否则按 §2 目标 4。每轴环距离不超过 2^31，平方和不超过 2^63，u64 不溢出；`radius² <= 10^12`。

### 3.3 接线

- `net_world_write_prediction_slot` 额外写组件 11、12。
- 槽 schema 注册组件 11、12（`DETERMINISTIC_POD | RAW_BYTES`，i32）。schema 哈希随之改变，测试客户端的 World peer 同步注册。
- `net_world_prediction_read` 读组件 7 与 11 组成位置。

## 4. 测试

- 单元（`test_core_app_network`）：推进的黄金字节（两轴各自的速度、位置、钳制、回绕）；任一轴越界整次拒绝且不写；判定的边界：(3,4) 在半径 5 内，(4,4) 不在，(0,5) 在，(0,6) 不在，两轴同时跨回绕点，i32 两端。
- `test_core_app_net_transport`：三体对角布局。A 在 (0,0)、B 在 (3,4)、C 在 (4,4)，半径 5：A 的视图含 B 不含 C；C 移到 (3,4) 后进入，以 delta 应用，NEED_FULL 为 0。
- TLS 场景 `world_prediction`：B 的输入带非 0 的 ay，断言组件 11、12 等于本地推进结果。既有 interest 场景 y 为 0，断言不变，作为一维回归。

## 5. 假设（按「继续所有的开发项」的指令自行决定）

1. 二维足以覆盖「多维位置」；三维按需再加。
2. 距离用欧氏距离，与 `break_aoi` 的球形 witness 一致；半径包含边界。
3. 预测状态与输入布局变化只影响 core_app 自己的服务端与测试客户端，不需要版本协商。

## 6. 交付边界

完成后：core_app 预测体二维，可见范围按二维环距离裁剪。仍不包括：三维、`break_aoi` 网格在 core_app 中的接线（不适用，见 §2）、按身份的裁剪范围、关卡多用户 simulation、物理角色。

## 7. 实现记录（2026-11-30）

- `f2030fbc`：`core_app_prediction_step` 与 `core_app_prediction_slot_in_interest` 二维化（§3.1、§3.2），调用方暂传 y = 0、ay = 0，行为不变。
- `e06d2431`：槽组件 11、12 的注册与写入，`net_world_prediction_read` 读组件 7 与 11（§3.3）；进程内 y 轴 full 测试与对角布局裁剪测试（进程内与三设备真实 TLS）。
- 其后的提交：真实进程场景 `world_prediction` 的输入带非 0 的 ay，断言组件 11、12 等于本地推进结果；文档补充。
- 与 §4 的差异：对角布局 C 移到 (3,4) 的检查由 `test_core_app_net_transport` 中的三设备真实 TLS 测试承担（A 端 World session 以 delta 应用、NEED_FULL 为 0），另加一个进程内 full 测试同时检查 B、C 的视图。
- 变异与验证结果见 `docs/design/core_app_integration.md` 与 `docs/Implementation_Status.md` 同日条目。
