# 弹丸衰减生产 CLI 与真实回路设计

日期：2026-12-10

状态：实现、专用真实回路、完整本地门禁、独立终审与远端交付已完成。验证记录提交 `95960be62d4fde61cfd82e0516179c58e5bf9521` 已推送到 `origin/cryengine-behavior-parity`；实际 Actions 为空、PR 为无，CI 为 NOT RUN。最终状态文档提交自身仍须通过同一 HEAD 合同并 fast-forward 推送，其 SHA 由最终 `ls-remote` 记录。本文只补齐既有距离衰减的生产命令行入口和专用 Snowflake 验收，不新增战斗算法。

## 1. 当前事实与目标

当前远端基线为 `origin/cryengine-behavior-parity`，SHA 为 `77d96d0328477be47745530312bf942371ff05b8`。该基线已实现可信武器/生产 C 配置、首次碰撞距离衰减、权威伤害/Session/Aspect 一致性和真实 core_app 物理测试，但正式 `core_app` 没有对应 CLI，既有真实进程弹丸回路只覆盖零衰减兼容。

本切片交付：

1. 正式服务端可显式配置 `projectile_damage_drop_per_meter` 与 `projectile_damage_drop_min_distance`。
2. 独立测试客户端通过既有 TLS/AUTH-v2、BRCF/BRCE、Aspect 和 Snowflake 证明衰减后的实际伤害、延迟顺序、去重和唯一死亡。
3. 旧即时命中和默认弹丸真实回路的数值、报告字段与协议保持原样。

## 2. 方案比较

### 采用：严格 CLI 解析 + 参数化既有真实场景

正式 CLI 写入已经存在的 `CoreAppNetTransportConfig` 尾字段。测试客户端把现有 `scenario_combat_projectile` 提取为伤害/致死序号可配置的同一场景，旧模式委托原参数，新模式只改变服务端可信配置和期望。

这样可复用真实 snapshot 位置、开火、事件、Aspect、去重和关闭路径，不建立第二套网络或复制一份大场景。

### 不采用：只增加 CLI 合同而不跑衰减回路

这只能证明参数文本被接受，不能证明它到达武器、弹丸、伤害事务和客户端 Aspect，不满足本切片目的。

### 不采用：在本切片加入远端弹丸出生/位置协议

参考 `Projectile.cpp` 的 spawn info/PostRemoteSpawn 需要独立版本化协议、生命周期和客户端所有权设计。它与当前 CLI/验收可分离，不在此扩大范围。

## 3. 正式 CLI 契约

新增：

```text
--combat-projectile-damage-drop-per-meter F
--combat-projectile-damage-drop-min-distance F
```

两种形式 `--name F` 与 `--name=F` 都使用现有 `take_value`，并加入 `kValueOptions` 以保证 `--config` 预扫描正确跳过分离值。

解析使用一个静态 `parse_finite_f32`：

- 拒绝空值、缺失值、未消费尾字符、NaN、Inf 和 `strtof` 的 ERANGE；输出只在完整成功后写入。
- drop 为有限负值时保留并由领域既有 `>0.0001f` 比较禁用；最小距离允许有限负值并按既有平方语义处理。
- 最小距离分支另拒绝平方结果非有限的值，使 CLI 在启动前以退出码 2 报错，而不是把非法配置留给服务运行。
- 两个选项默认值均为 0，直接写入既有配置字段，不改变默认行为。

任一选项出现时要求已有 `--combat-projectile`，继续沿用其 `--combat --network --aspect-replication` 前提。无 transport 构建仍识别这些选项并明确报告：

```text
--combat-projectile-damage-drop is unavailable in this build
```

联网构建中的缺前提错误为：

```text
--combat-projectile-damage-drop requires --combat-projectile
```

帮助文本在所有构建中列出两个选项。不新增 CVar、环境变量、客户端请求字段或 Snowflake 配置。

## 4. 真实回路参数化

现有场景提取为共享内部函数，至少接收：

```c
u32 damage;
u64 lethal_sequence;
const char *report_mode;
```

旧入口使用 damage=7、lethal_sequence=15、`combat-projectile`。新入口使用 damage=5、lethal_sequence=20、`combat-projectile-drop`。公共 TLS/AUTH、snapshot 定位、首发 quiet frame、重复 sequence 1、逐发等待、死亡事务、死亡后请求和报告格式均复用。

### 旧模式必须保持

```text
accepted=16 duplicates=1 damage_events=15 death_events=1 health=-5 dead=1 delayed_hits=15 quiet_frames=1 protocol_errors=0
```

服务端保持 accepted=16、events_sent=32、launched=16、impacts=16，其它既有精确断言不变。

### 新模式的服务端配置

```text
--aspect-replication --combat --combat-projectile
--combat-projectile-damage-drop-per-meter=1000
--combat-projectile-damage-drop-min-distance=0
```

真实 capsule 命中点距发射原点大于零，因此每发进入衰减并被钳到 5。该场景专门验证最小值钳制；普通非钳制数值已由现有领域/Session 手算用例覆盖。实测网络场景中的双方会移动，不能把静态 runtime 的 2.5 米命中假设扩展为逐发固定非钳制伤害；这也是选择稳定最小值验收的原因。

### 新模式的独立期望

- 首发后 SHOT 先到，一个实际 snapshot quiet frame 内 health=100、DAMAGE=0，随后 health=95。
- 重发 sequence 1 不新增弹丸、弹药消耗或伤害。
- 第 2..20 发逐次等待，`health=100-5*sequence`，不得用瞬时总伤害代替。
- 第 20 发 health=0、dead=1、DAMAGE=20、DEATH=1，damage/death transaction 均为 20。
- 第 21 发是死亡后请求：物理 impact 可发生，但不产生新 DAMAGE/DEATH。
- 最终客户端精确为：

```text
combat-projectile-drop accepted=21 duplicates=1 damage_events=20 death_events=1 health=0 dead=1 delayed_hits=20 quiet_frames=1 protocol_errors=0
```

- 服务端精确为 accepted=21、rejected=0、duplicates=1、events_sent=42、send_failed=0、aspect_errors=0、bind_errors=0、tick_errors=0、launched=21、impacts=21、blocked=0、expired=0、projectile_errors=0。
- 联网与离线场景的非 network trace 逐行一致。

不把该独立测试客户端称为完整生产客户端，也不把本机 loopback 写成跨机或远端 CI。

## 5. CTest 与 CI 注册

新增 `test_core_app_network_combat_projectile_drop`，复用同一 driver 和资产/TLS fixture，但使用独立 `core_app_network_combat_projectile_drop` 工作目录、标签 `network;snowflake;core_app;combat` 和 180 秒超时。

driver 新增 `MODE=combat_projectile_drop`，映射客户端 `combat-projectile-drop` 和上述服务端参数；不得落入默认 aspect 拒绝分支或未知 MODE 分支。

macOS Snowflake 的既有选择式加入该测试，本地注册数由 30 增至 31；`test_ci_execution_semantics.cmake` 与 `.github/workflows/ci.yml` 必须同步。CI 配置变化不是远端执行证据。

不新增 wire codec 或 fuzz 协议目标；全部既有 35 项 fuzz 必须继续通过。

## 6. TDD、变异与完整门禁

1. 先在 `test_core_app_target_contract.cmake` 添加帮助、合法/非法、分离值、缺前提和无 transport 测试；旧二进制因 unknown option RED。
2. 实现最小严格解析和前提，先使命名/CLI 合同 GREEN。至少变异：接受 NaN、忽略 min-distance、缺 projectile 前提，均 RED 后恢复。
3. 先让 CI 执行合同因缺新注册/选择 RED，再增加 CTest、driver 和 workflow。
4. 新客户端模式/期望先在旧服务端缺 CLI 时 RED；完成接线后真实回路 GREEN。
5. 临时让 CLI 不写配置、把 drop 强制为零或把 projectile 改回即时命中，分别必须被 health/quiet_frames 断言捕获；恢复后重跑。
6. 既有 `combat` 与 `combat_projectile` 原断言不得修改；旧模式参数化后必须逐字保持报告。
7. 运行相关 focused、全部 fuzz、no-tests、ASan+UBSan/LSan、适用库级 TSan、显式 fuzzer 构建和完整未过滤普通 CTest。
8. 独立评审 Critical/Important 必须先 RED 再修复。最终 HEAD 重跑 crash/compat/CTest 配置合同，文档改变 HEAD 后重跑。
9. 更新 `items_weapons.md`、`online_session_network.md`、`core_app_integration.md`、`cryengine_parity.md`、`missing_capabilities.md`、`Implementation_Status.md` 及本切片规格/计划。
10. 全部通过后 fast-forward 推送 `cryengine-behavior-parity`，核对完整 SHA、Actions 和 PR；不强推、不合入 master。

## 7. 明确边界

本切片不改变弹丸物理、衰减算法、BRCF/BRCE、Snowflake pin 或生产客户端。远端弹丸出生/位置复制、客户端弹道预测、共享可变权威 World、其它弹药类型、参考动态差分、真实 GPU、跨机和实体平台仍未完成。长期 CryENGINE parity 继续 active。

## 8. 自动模式决策记录

- 用户持续目标已授权检查、计划、TDD、文档和无问题后的远端提交；自动模式不再进行额外问答。
- 无需视觉辅助。
- 继续使用 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改或复制其源码。
- 在外部管理的 `.worktrees/cryengine-projectile-remote` 继续，保留原 worktree，不改写已推送历史。
