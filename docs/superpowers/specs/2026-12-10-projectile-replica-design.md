# 弹丸远端出生/退役复制基础设计

日期：2026-12-10

状态：BRPJ focused/test-only 基础切片已完成本地门禁并首轮推送到指定远端分支；最终状态提交不预写其自身 SHA。本文只定义严格事件编解码和有界只读镜像存储，不是完整弹丸复制、生产客户端或 CryENGINE 完成声明。

## 1. 当前事实与目标

当前远端基线为 `origin/cryengine-behavior-parity` 的 `7498dceed03fa6e6d1159966c7446611b3190d38`。已有权威匀速点弹丸、首次碰撞距离衰减、生产 CLI、Session、BRCE 和独立测试客户端回路，但没有远端弹丸实体或出生信息。

本切片只交付：

- 一个版本化、固定长度、严格 canonical 的 BRPJ 事件及 codec。
- 一个固定容量、单 owner、只读的远端弹丸镜像存储，能应用出生/退役、按 id 查询、显式换代并拒绝回放/乱序/容量攻击。
- 直接单元测试和结构化 fuzz 证据。

本切片不接入 `BreakCombatSession`、core_app 或生产客户端，不修改 Snowflake，不新增伤害授权、物理推进或预测。它是 focused/test-only 基础能力，后续集成必须另行设计可靠投递、事件排序和生命周期。

## 2. 固定参考与范围

参考根目录：

```text
/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code
```

- `Game/GameDll/Projectile.cpp:1292-1335`：spawn info 包含 hostId、ownerId、weaponId、初始 pos、原始 dir 和继承 vel。
- 同文件 `:1286-1289`：远端出生后以这些初始值执行 Launch。
- 同文件 `:242-245`：非 client/server-only 且非预测出生时才 BindToNetwork。
- `Game/GameDll/WeaponSystem.cpp:346-405`：serverSpawn、predictSpawn、isRemote 与实体创建/预测注册存在明确分工。

本切片只保存上述出生字段及明确的退役事件。没有资源、实体类、渲染、IPhysicalEntity、Cry 物理快照或完整游戏对象系统，不能声称远端 Launch 已生产执行。weapon_id 是 Break 的可信武器配置 id，不冒充 Cry 的武器实体身份；host_id 无对应宿主时为 0，不伪造宿主。

## 3. 方案比较

### 采用：独立 BRPJ codec + 有界镜像存储

协议只负责严格编码；镜像只负责事件准入和只读状态。后续 Session/transport 可以复用两者，而不把网络接收、伤害或 World 修改揉进一个回调。

### 不采用：直接在现有 BRCE 中塞入弹丸字段

BRCE v1 的长度/golden 和既有语义必须保持不变，且 DAMAGE transaction 不是 projectile id。不得复用无关字段。

### 不采用：首切片直接修改生产 World 或宣称共享 live World

当前跨 World 持久身份、资源/实体类、可靠 spawn 顺序和接收方生命周期尚未在本切片接线。直接改 World 会把这些缺口隐藏成一个看似可运行但无法验收的实现。

## 4. BRPJ v1 公共格式

新增：

```c
#define BREAK_PROJECTILE_WIRE_MAGIC 0x4a505242u
#define BREAK_PROJECTILE_WIRE_VERSION 1u
#define BREAK_PROJECTILE_WIRE_BYTES 88u
#define BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA 0x4023u
```

`BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA` 只保留唯一 id；本切片不注册生产 handler。

```c
typedef enum {
    BREAK_PROJECTILE_REPLICA_SPAWN = 1,
    BREAK_PROJECTILE_REPLICA_RETIRE = 2
} BreakProjectileReplicaKind;
typedef enum {
    BREAK_PROJECTILE_RETIRE_NONE = 0,
    BREAK_PROJECTILE_RETIRE_IMPACT = 1,
    BREAK_PROJECTILE_RETIRE_BLOCKED = 2,
    BREAK_PROJECTILE_RETIRE_EXPIRED = 3
} BreakProjectileRetirement;

typedef struct {
    u8 kind;
    u8 retirement;
    u16 flags;
    u32 weapon_id;
    u64 event_id;
    u64 projectile_id;
    u64 level_generation;
    BreakNetEntityId owner_id;
    BreakNetEntityId host_id;
    Vec3 initial_position;
    Vec3 initial_direction;
    Vec3 inherited_velocity;
} BreakProjectileReplicaEvent;
```

编解码使用独立返回域：

```c
typedef enum {
    BREAK_PROJECTILE_WIRE_OK = 0,
    BREAK_PROJECTILE_WIRE_INVALID,
    BREAK_PROJECTILE_WIRE_FULL
} BreakProjectileWireResult;
```

88 字节的小端布局：

| 偏移 | 长度 | 内容 |
|---|---:|---|
| 0 | 4 | BRPJ magic |
| 4 | 1 | version=1 |
| 5 | 1 | kind |
| 6 | 1 | retirement |
| 7 | 1 | flags=0 |
| 8 | 4 | weapon_id |
| 12 | 8 | event_id |
| 20 | 8 | projectile_id |
| 28 | 8 | level_generation |
| 36 | 8 | owner_id |
| 44 | 8 | host_id |
| 52 | 12 | initial_position 三个 f32 位模式 |
| 64 | 12 | initial_direction 三个 f32 位模式 |
| 76 | 12 | inherited_velocity 三个 f32 位模式 |

SPAWN 要求 event/projectile/level/owner/weapon 非零、retirement=NONE、flags=0，三个向量有限且原始 direction 非零。RETIRE 要求 event/projectile/level 非零、retirement 为 IMPACT/BLOCKED/EXPIRED；owner、host、weapon 和三个向量必须全零。所有未使用字节为零。

编码器使用临时 88 字节缓冲，非法输入或容量不足不改变调用方输出。解码器先清零输出，再检查精确长度、magic/version/保留位和 kind-specific canonical 规则；任何尾随、截断、NaN/Inf 或非 canonical 退役字段拒绝。成功才写完整事件。

## 5. 有界只读镜像

新增独立静态库 `break_projectile_replica`，包含 codec 与 store 两个职责明确的源文件；首个切片没有生产链接方，状态明确为 focused/test-only。

```c
#define BREAK_PROJECTILE_REPLICA_MAX_CAPACITY 64u

typedef enum {
    BREAK_PROJECTILE_REPLICA_OK = 0,
    BREAK_PROJECTILE_REPLICA_INVALID,
    BREAK_PROJECTILE_REPLICA_REJECTED,
    BREAK_PROJECTILE_REPLICA_STALE,
    BREAK_PROJECTILE_REPLICA_OVERLOAD,
    BREAK_PROJECTILE_REPLICA_OOM
} BreakProjectileReplicaResult;
```

创建参数为 capacity=1..64 和非零 level_generation。create 记录 `platform_thread_current_id()`；apply/get/count/rebaseline/destroy 用 `platform_thread_id_equal` 检查 owner，非 owner 返回 REJECTED，不读或修改可变槽状态。destroy(NULL)=OK；非 owner destroy 不释放。

apply 规则：

1. 先完成公共参数、owner 和事件 canonical 校验。
2. level 必须等于当前代；更高/更低代都返回 STALE，调用方必须显式 rebaseline。
3. event_id 必须严格大于本存储见过的最大 event_id；重复/乱序事件返回 STALE 且不改变状态。
4. SPAWN 的 projectile_id 必须大于本代见过的最大 projectile_id，防止退役后同 id 回放；已有活跃 id、重复出生或旧 id 均 STALE。
5. 活跃槽不足返回 OVERLOAD，不改变 event/projectile 高水位或已有槽。
6. RETIRE 只接受当前活跃 id，成功后清槽并释放容量；未知/已退役 id 返回 STALE，不重复退役。
7. 成功事件才推进 event 高水位；SPAWN 同时推进 projectile 高水位。应用只写存储自有槽，不调用 weapon、combat、World 或伤害函数。

`get` 返回出生事件原值；未知/已退役 id 返回 STALE 且不写输出。`active_count` 返回当前活跃数。`rebaseline(new_level)` 要求非零且不同于当前代，清全部槽、代内 projectile 高水位归零，但保留事件高水位，使旧代事件不能借 event id 回放。新代允许 projectile id 从 1 重新开始，因为 level_generation 是身份的一部分。

没有 tick、积分、raycast、命中、伤害或自动清理。后续位置/物理复制和客户端预测必须另行定义。

## 6. TDD 与对抗验证

新增 `test_break_projectile_replica` 和 `fuzz_projectile_replica_smoke`，不修改既有测试期望。

直接测试至少覆盖：

- 固定 88 字节 golden、spawn/retire roundtrip、全截断、尾随、错误 magic/version/kind/retirement/flags、NaN/Inf、非零退役负载、输出原子性。
- owner 拒绝、非法创建、容量 1 与 64、满容量原子性、slot 回收、未知查询、重复/乱序 event、重复/旧 projectile id、退役后同 id 回放、重复退役、显式换代和旧代隔离。
- 多弹丸交错出生/退役后各出生字段不变；存储没有任何伤害/World 副作用。
- destroy 非 owner 不释放；合法 owner 销毁后不得继续使用。

fuzz 使用固定 seed、有界状态和独立参考 canonical 校验，混合随机字节、合法/非法事件与重复/乱序应用，检查任何输入都不会越界、绕过 owner/容量或产生非 canonical 状态。保留 codec 的既有全 fuzz 标签，不新增不受构建门禁管理的可执行文件。

实际变异至少包括：接受尾随、忽略 kind-specific 零字段、接受重复 event、允许同 id 重生、容量满仍覆盖槽、换代不清槽。每个变异先 RED 后精确恢复并重跑。

## 7. 完整门禁与文档

- 新静态库、直接测试、公共 C++20 头和 fuzz smoke 纳入 CMake/CTest； fuzzer 显式加入相关 CI 构建列表。
- 新直接测试与 fuzz smoke 各新增一个 CTest；若无其它变化，总数由 650 增至 652，正常终端结果为 648 PASS + 4 个既有条件 SKIP + 0 FAIL，fuzz 由 35 增至 36。以实际 `ctest -N` 和输出为准。
- 运行新 focused、全部 fuzz、no-tests、ASan+UBSan/LSan、适用 TSan、完整普通构建和未过滤全量 CTest。
- 独立评审 Critical/Important 必须先 RED 再修复；最终 HEAD 重跑 crash/compat/CTest 配置合同。
- 更新 `items_weapons.md`、`online_session_network.md`、`core_app_integration.md`、`cryengine_parity.md`、`missing_capabilities.md`、`Implementation_Status.md` 和本切片规格/计划。
- 新 parity 条目为 `CRY-NETWORK-PROJECTILE-SPAWN-001`，只允许 source-derived + unit/fuzz；Session、生产 core_app、完整客户端、动态参考差分、跨机和实体平台不得提前声称。
- 全部通过后 fast-forward 推送 `cryengine-behavior-parity`，核对完整 SHA、Actions 和 PR；不强推、不合入 master。

修正提交 `4de7430d` 的实际门禁输出为：focused **5/5**（0.02 秒），全部 fuzz **36/36**（6.59 秒）；ASan+UBSan/LSan **3/3**（0.02 秒），无 sanitizer/leak 诊断；TSan 直接测试 **10/10**，无 TSan 诊断。no-tests `core_app` 在完整回归前后均构建通过。完整普通构建和显式 fuzz target 构建成功；未过滤 CTest **652 项 = 648 PASS + 4 个既有条件 SKIP + 0 FAIL**，总耗时 **372.72 秒**，整条命令链退出码为 0。skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计为执行 PASS。

首轮验证提交 `21134249933a5b946f1cb148cd356e2d59eabad3` 的最终 HEAD 合同实测 **3/3 PASS**（187.58 秒）。推送前远端为 `7498dceed03fa6e6d1159966c7446611b3190d38`，推送后 `ls-remote` 返回上述验证提交；没有强推或 master 合并。首轮 Actions 查询为空、PR 查询为 `[]`，所以该分支 CI 是 **NOT RUN**，不是 PASS。最终状态提交不自引用其 SHA；最终完整 SHA 由提交后的合同、fast-forward 推送及最终 `ls-remote` 输出确认。

## 8. 后续明确分解

1. Session 的可靠 spawn/retire 投递、与 BRCE 的排序、背压和连接/换代清理。
2. core_app 与独立/生产客户端的接收和只读实体/表现映射。
3. 弹丸位置/物理状态复制、校正与客户端预测。
4. 其它弹药、资源/实体类和完整远端 Launch 行为。

这些后续均不属于本切片完成范围。长期 CryENGINE parity 继续 active。

## 9. 自动模式决策记录

- 用户持续目标已授权检查、计划、TDD、文档及无问题后的远端提交；自动模式不额外提问。
- 无需视觉辅助。
- Snowflake 保持 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改或复制其源码。
- 在外部管理的 `.worktrees/cryengine-projectile-remote` 继续，保留原 worktree，不改写已推送历史。
