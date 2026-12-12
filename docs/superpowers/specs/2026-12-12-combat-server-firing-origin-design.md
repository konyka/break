# 即时命中开火：服务端重算起点设计

日期：2026-12-12

状态：设计已在对话中展示，连续继续指令确认进入书面规格；实现、评审、验证和推送尚未执行。不是长期 CryENGINE parity 完成声明。

## 1. 基线与范围

基线为本地及 `origin/cryengine-behavior-parity` 的 `2b10771de8ff2b38e31f9bba0cd6bdb454d553cc`，沿用 `/home/timeshift/opensource/break/.worktrees/cryengine-projectile-remote`。Snowflake 固定 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改。BRCF/BRCE/BRPJ wire、消息 id 和 registry 不变。

本切片只关闭上一切片记下的“服务端不约束客户端开火起点”在**即时命中（hitscan）**路径上的缺口。弹丸路径、射程上限、散布、准星辅助、回溯起点都不在范围内。

## 2. 已核实现状

- `engine/src/network/break_combat_session.c:428-431`：hitscan 直接把 `request.origin/direction/max_distance` 交给 `break_kernel_combat_fire()`，命中提供者 `raycast_with_identity()`（`:111-124`）原样使用客户端起点。
- `:394-426`：projectile 路径用客户端 origin/direction 加服务端继承速度发射。
- `engine/src/network/break_combat_session.h:30-43`：`BreakCombatSessionConfig` 已有可选回调模式（`projectile->inherited_velocity`），新增可选字段可保持旧调用方零初始化兼容。
- `engine/apps/core_app/core_app_combat.c:280-283,580-583`：服务端 runtime 持有当前 `user_position`；`:606-623` 是 Session 配置点。
- 客户端现有瞄准约定是 User 位置加 `0.25f` 眼高（`core_app_remote_input.c` 与 `test_core_app_net_client.c:2164-2183`）。

## 3. Cry 参考

参考根 `/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code/Game/GameDll`。

- `WeaponClientServer.cpp:134-164`（`RequestShoot`）：hitscan 走 `SvRequestShoot(pos, dir, hit, ph)`；服务端生成弹丸走 `SvRequestShootEx(pos, dir, vel, hit, ...)`。
- `WeaponClientServer.cpp:418-466`（`SvRequestShoot`）：检查开火者存活；客户端 pos/dir 只用于给其他客户端做表现射线；本地非 listen 时调用 `NetShoot(params.hit, ph)`。
- `Single.cpp:2773-2780`（`NetShoot`）：`pos = NetGetFiringPos(hit)`、`dir = ApplySpread(NetGetFiringDir(hit, pos))`，即服务端起点 + 指向客户端声称命中点的方向。
- `Single.cpp:2058-2105`：`NetGetFiringPos` 取服务端角色移动状态的 `weaponPosition`（或武器 helper）；`NetGetFiringDir` 为 `(probableHit - firingPos).normalized()`。
- `WeaponClientServer.cpp:470-495`（`SvRequestShootEx`）：服务端生成弹丸直接使用客户端 pos/dir/vel，不校验。
- Cry 不因起点偏差拒绝请求，只是不使用客户端起点结算。

Break 的 BRCF 字节、固定 User/Chaser 与 0.25 眼高是本地设计。本切片对齐“hitscan 由服务端起点结算、方向指向客户端声称命中点、弹丸沿用客户端发射参数、偏差不拒绝”的职责方向；不实现散布、`weaponPosition` 动画/helper、准星辅助，没有动态 Cry 差分。

## 4. 方案

### 采用：可选服务端起点回调，仅 hitscan 生效

`BreakCombatSessionConfig` 尾部新增：

```c
typedef BreakKernelError (*BreakCombatSessionOriginFn)(
    void *user, Entity shooter, Vec3 *out_origin);
...
BreakCombatSessionOriginFn shooter_origin;
void *origin_user;
```

hitscan 出队通过既有校验后：

1. 若 `shooter_origin == NULL`：行为与现在完全一致（兼容旧测试和其它调用方）。
2. 否则调用回调取 `server_origin`；回调非 OK 或输出非 finite：该请求 `rejected++`，不退回客户端起点，不消耗 replay 标记以外的状态，不扣弹。
3. `claimed_hit = request.origin + normalize(request.direction) * request.max_distance`。
4. `delta = claimed_hit - server_origin`；若长度非 finite 或为 0（声称命中点与服务端起点重合）则 `rejected++`。
5. 以 `server_origin`、`normalize(delta)`、`|delta|` 调用 `break_kernel_combat_fire()`；`view_tick` 不变。

projectile 路径不调用该回调，保持客户端 origin/direction（与 `SvRequestShootEx` 一致）。起点偏差大小不作为拒绝条件。

### 不采用

- 按距离阈值拒绝客户端起点：Cry 不这样做，且会把网络抖动变成拒绝。
- 在 core_app 的 raycast 提供者里改写起点：职责错位，Session 层不可测，且会误伤 projectile segment 查询。
- 回溯到 `view_tick` 的历史起点：Cry 使用当前状态；可作为后续独立切片。

## 5. core_app 接线

`core_app_combat.c` 的 Session 配置设置 `shooter_origin = runtime_shooter_origin`、`origin_user = runtime`。回调只接受 `runtime->user`（index/generation 匹配），返回 `runtime->user_position` 加 `(0, 0.25f, 0)`；其它实体返回 `BREAK_KERNEL_INVALID`。`user_position` 在每次 bind 时由服务端权威模拟更新。

## 6. 测试与验证（TDD）

### Session 单元（`test_break_combat_session.c`，先 RED）

- 记录型 raycast 提供者：注册回调后，提供者收到的 origin 等于服务端起点，direction/max_distance 指向客户端声称命中点。
- 篡改起点：客户端 origin 放到目标旁、服务端起点处被遮挡（提供者按起点判定遮挡）时不命中、无 DAMAGE。
- 未注册回调：提供者收到的仍是客户端原值（兼容）。
- 回调失败 / 非 finite / 声称命中点与服务端起点重合：rejected++，无 SHOT，弹匣不变。
- projectile 模式注册回调：发射参数仍为客户端 origin/direction，回调不被调用。

### core_app 回路

- `test_core_app_combat` 组件：回调只对 User 返回 `user_position + 0.25`。
- 现有 `test_core_app_network_combat`、projectile 系列和生产 remote fire 两进程继续 PASS（合法客户端起点与服务端起点一致或接近，声称命中点不变）。
- 独立客户端 `test_core_app_net_client` 增加篡改起点模式：BRCF origin 偏移到 Chaser 附近但方向/距离仍指向原命中点之外的墙后点，真实服务端不产生 DAMAGE；若现有拓扑无法构造遮挡，则改为验证服务端 SHOT 的命中距离来自服务端起点（`hit_distance` 与服务端 User→Chaser 距离一致，而非客户端缩短的距离）。

### 变异与门禁

- 删除替换逻辑、错误地在失败时退回客户端起点、对 projectile 也替换：各自实际 RED，精确恢复 GREEN。
- 独立任务评审、整分支终审；未过滤全量、fuzz、ASan+UBSan/LSan、适用 TSan、两种 no-tests、仓库合同、验证提交 HEAD 三项合同；普通 fast-forward 推送，不强推、不合入 master、不建 PR。生产全进程 Lua/core_app TSan 继续 NOT RUN；CI 无运行行时记 NOT RUN。

## 7. 文档

新增 `CRY-NETWORK-HITSCAN-SERVER-ORIGIN-001`（证据仅为实际取得层级，不回溯升级旧条目）；同步 `items_weapons.md`、`online_session_network.md`、`cryengine_parity.md` 中 `CRY-NETWORK-REMOTE-INPUT-FIRE-001` 的信任边界描述（hitscan 已收窄，projectile 与射程仍由客户端提供）、`Implementation_Status.md`、`cross_engine/missing_capabilities.md`。

## 8. 明确保留的缺口

- 射程上限：`max_distance` 仍来自客户端，服务端武器射程约束未实现。
- 散布、准星辅助、`weaponPosition`/武器 helper 起点、动画驱动的枪口。
- 回溯起点、预测/回滚、通用多人身份。
- projectile 的服务端发射校验（Cry 亦未做）。
- 完整 CryENGINE v3.1.2 Build 1742 parity；长期目标继续 active。
