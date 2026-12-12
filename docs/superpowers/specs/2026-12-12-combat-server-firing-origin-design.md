# 即时命中开火：服务端重算起点设计

日期：2026-12-12

状态：Tasks 1–3（Session、core_app 接线与真实回路、测试加固/变异/文档/CI）已实现，整分支终审修复后 Ready to merge，Task 4 fresh 全量/sanitizer 门禁已在代码 HEAD `4b07f149` 实测通过，见 §9；首轮交付已将 `origin/cryengine-behavior-parity` 从 `2b10771de8ff2b38e31f9bba0cd6bdb454d553cc` 普通 fast-forward 到验证提交 `c898552b68c699fcc51e0f698f527768caeaf908`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。验证提交精确 HEAD 三项合同 **3/3 PASS（173.20 秒）**。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。不是长期 CryENGINE parity 完成声明。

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

- `WeaponClientServer.cpp:134-164`（`RequestShoot`）：`:143,151` 按 `IsServerSpawn(pAmmoType) || forceExtended` 选择 RMI；`WeaponSystem.cpp:409-416` 读弹药 `serverspawn`；`Single.cpp:1632` 传 `forceExtended=false`。`Bullet.xml` 无 `serverspawn`，设为 1 的是 Rocket、ExplosiveGrenade、SCARGrenade、C4Explosive、HomingMissile 等。普通子弹因此走 `SvRequestShoot(pos, dir, hit, ph)`，只有 serverSpawn 弹药走 `SvRequestShootEx(pos, dir, vel, hit, ...)`。
- `WeaponClientServer.cpp:418-466`（`SvRequestShoot`）：检查开火者存活；客户端 pos/dir 只用于给其他客户端做表现射线；本地非 listen 时调用 `NetShoot(params.hit, ph)`。
- `Single.cpp:2773-2780`（`NetShoot`）：`pos = NetGetFiringPos(hit)`、`dir = ApplySpread(NetGetFiringDir(hit, pos))`，即服务端起点 + 指向客户端声称命中点的方向。随后 `NetShootEx`（`:2783`）`SpawnAmmo` 并 `Launch`（`:2804,2818`），Bullet 注册为 `CBullet`（`WeaponSystem.cpp:124`）：Cry 的 hitscan 与子弹同走弹丸路径，弹丸会飞过客户端 `GetProbableHit`（`Single.cpp:1437`）命中点。
- `Single.cpp:2058-2105`：`NetGetFiringPos` 取服务端角色移动状态的 `weaponPosition`（或武器 helper）；`NetGetFiringDir` 为 `(probableHit - firingPos).normalized()`。
- `WeaponClientServer.cpp:470-495`（`SvRequestShootEx`）：仅 serverSpawn 弹药走这里，直接使用客户端 pos/dir/vel，不校验。
- Cry 不因起点偏差拒绝请求，只是不使用客户端起点结算。

Break 的 BRCF 字节、固定 User/Chaser 与 0.25 眼高是本地设计。本切片的 hitscan 只对齐“服务端起点 + 指向客户端声称命中点的方向、偏差不拒绝”；把射线截断在声称点 `origin + dir * max_distance` 是 Break 自身限制。Break projectile 建模的是 CBullet（见 `CRY-ACTION-UNIFORM-PROJECTILE-001`），Cry 普通子弹从服务端起点发射，Break projectile 仍用客户端起点，是保留缺口（生产 remote fire 恰走该路径）；不实现散布、`weaponPosition` 动画/helper、准星辅助，没有动态 Cry 差分。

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
2. 否则调用回调取 `server_origin`；回调非 OK 或输出非 finite：该请求 `rejected++`，不退回客户端起点。
3. `unit = normalize(request.direction)`；若为零向量（方向过短或分量平方和溢出）则 `rejected++`。`claimed_hit = request.origin + unit * request.max_distance`。
4. `delta = claimed_hit - server_origin`；若 `claimed_hit` 非 finite、长度非 finite 或为 0（声称命中点与服务端起点重合）则 `rejected++`。
5. 以 `server_origin`、`normalize(delta)`、`|delta|` 调用 `break_kernel_combat_fire()`；`view_tick` 不变。

上述拒绝路径与既有 kernel 拒绝一致，都发生在 replay 窗口 `check_and_mark` 之前：不标记 replay、不扣弹、不发 SHOT/DAMAGE 事件；同一 sequence 在失败条件消除后重投会被正常接受（duplicates 不增加）。

projectile 路径不调用该回调，保持客户端 origin/direction。这不是 Cry 行为：Cry 只对 serverSpawn 弹药沿用客户端参数，普通子弹（CBullet）经 `NetShoot` 从服务端起点发射；本切片把它留作缺口（§8）。起点偏差大小不作为拒绝条件。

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
- Break projectile 服务端起点：Cry 普通子弹从服务端 `NetGetFiringPos` 发射，Break projectile 仍用客户端起点，生产 remote fire 走该路径；列为后续切片。
- 完整 CryENGINE v3.1.2 Build 1742 parity；长期目标继续 active。

## 9. 执行记录

- Task 1 `9affae05`：Session 回调与 hitscan 替换。新增 5 个 Session 用例，RED：编译 RED，然后行为 RED 38/41；GREEN 41/41。
- Task 2 `a30b8d41`：退化方向（`normalize` 返回零向量，含溢出）拒绝。拒绝用例补“同 sequence 重投被接受、duplicates=0”，RED 41/42，GREEN 42/42。
- Task 2 `40e2fb53`：core_app `runtime_shooter_origin`，常量 `CORE_APP_COMBAT_EYE_HEIGHT 0.25f`。组件用例 RED 20/21，GREEN 21/21。rebind 后的 hitscan 断言由变异“rebaseline 清除回调”实际打红。新增两进程 CTest `test_core_app_network_combat_origin_tamper`：篡改起点为 Chaser 前 1 m、`max_distance=2`；未接线时 hit_distance=0.399 RED，接线后为 6.98566，误差 4.8e-7。§6 中“回退 0.5 / max 1.5”的构造未采用，因为该起点落在半径 0.5 的胶囊表面。
- Task 3 `cf5e3736`（`test(combat): lock hitscan server origin geometry`）：
  - origin_tamper 匹配容差 0.05→0.01，并新增共线检查：命中点须在匹配帧眼位→声称点线段上，along∈(0,1]，偏离 ≤0.01。实测 along=0.815、偏离 0，连续 5 次 PASS。该检查依赖结算帧 CSNP 到达客户端，8 槽 outbox 溢出会误报 FAIL；Task 4 在 ASan 下重复 10 次、普通树重复 20 次，均未失败（§9.1）。
  - 组件新增两个用例。其一是非零 user_position 的眼高几何：场景 raycast 为 BVH AABB 判定，Chaser 代理 AABB y∈[2.15,4.15]；眼位 y=2.25 在盒内而命中，脚底 y=2.0 在盒外而擦过。其二验证回调只接受绑定 User，Chaser、generation 不匹配、空参数均返回 INVALID 且不写输出；`test_core_app_combat` 改为直接包含 `core_app_combat.c` 来调用 static 回调，不新增生产接口。组件测试 23/23。
  - 删除未读测试字段 `use_server_origin`/`record_ray`。
- Task 3 定向变异，均实际 RED 且精确恢复 GREEN：
  - 删除替换：Session 2 例、组件 3 例、origin_tamper 3 项检查 RED。
  - 失败退回客户端起点：拒绝用例 RED。
  - projectile 调用回调：projectile 用例 RED。
  - 眼高 0：两个新组件用例 RED。
  - 方向改用客户端方向：只有共线检查 RED。
- Task 3 CI：Snowflake 选择 49→50，`test_ci_execution_semantics` 先改合同时实际 RED，同步后 GREEN。文档新增 `CRY-NETWORK-HITSCAN-SERVER-ORIGIN-001`，并同步 §7 所列文档。
- 整分支终审（BASE `2b10771d`）结论 With fixes，仅文档问题；修复 `4b07f149`（`docs(combat): correct Cry projectile origin mapping`）后 scoped 复审全部 ADDRESSED，Ready to merge。M-5（共享眼高常量）、M-6（`finite_vec3_local` 命名）为可选代码整理，未做。
- 生产 remote fire 走 projectile 路径，生产客户端 + hitscan 服务端组合没有 CTest。

### 9.1 Task 4 fresh 门禁（代码 HEAD `4b07f149`）

日志在被忽略目录 `build-baseline/server-origin-final/`、`build-combat-asan/server-origin-final/`、`build-combat-tsan/server-origin-final/`，未提交。

- 工作树干净，`git diff --check 2b10771d..HEAD` rc=0；Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 未改动。
- 普通树 `build-baseline`（gcc Debug，Snowflake ON）：完整构建 rc=0（4.28 秒，增量）；31 个 `fuzz_*` target 构建 rc=0（4.67 秒）。
- 未过滤 `ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3`：**674 = 670 PASS + 4 SKIP + 0 FAIL（383.48 秒）**。SKIP 不计 PASS：`test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。`-L fuzz`：**36/36（6.68 秒）**，0 SKIP。
- ASan+UBSan/LSan（`build-combat-asan`，clang，`ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1`）：选择集 **36/36（43.47 秒）**，0 条 sanitizer/泄漏/runtime error。选择集为上一切片的 33 项加 `test_core_app_combat`、`test_break_kernel_combat`、`test_core_app_network_combat_origin_tamper`，包含 `test_core_app_network_combat*`（含 origin_tamper 与 projectile 三项）、8 项 remote_input_fire 与 4 项 remote_projectile_production。直接运行：`test_break_combat_session` 42/42、`test_core_app_combat` 23/23、`test_break_kernel_combat` 11/11。
- origin_tamper ASan 重复 **10/10 PASS**，每次 9.63–10.22 秒；每次结果相同：发送帧 30、匹配帧 32、hit=1、hit_distance=6.98566、误差 4.76837e-07、along=0.814622、偏离 0、health=93、sanitizer 0。
- TSan（`build-combat-tsan`，gcc，`TSAN_OPTIONS=halt_on_error=1`）：直接运行 **153/153**，0 条 TSan 警告：`test_break_combat_session` 42、`test_core_app_combat` 23，以及上一切片直接集合 88（actions 3、remote_input 17、kernel_actions 5、remote_combat 10、remote_aspect 8、online_aspect 13、online_aspect_session 12、projectile_session 10、projectile_replica 10）。canonical fire（driver/peer 无 `lua_` 符号）7/7（1.14 秒），0 警告。
- 普通树重复：origin_tamper **0/20 失败**（每次 9.47–9.68 秒，几何数值与 ASan 相同）；`test_core_app_network_remote_projectile_production_lethal` **0/10 失败**（共 2.82 秒）。
- no-tests：`build-remote-input-default-notests`（`ENGINE_BUILD_TESTS=OFF`，Snowflake OFF）重新配置并构建 `core_app` rc=0（3.77 秒）；`build-remote-input-snowflake-notests`（Debug，Snowflake/网络/加密 ON）rc=0（4.54 秒）；全量后默认 no-tests 复建 rc=0（0.23 秒）。
- 仓库合同 `test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_core_app_naming_contract|test_break_kernel_target_contract|test_remote_ci_windows_contract`：**6/6（3.87 秒）**。
- NOT RUN：生产全进程 Lua/core_app TSan 与真实两进程 TSan（已知 longjmp 边界）；CI（GitHub Actions）。macOS Snowflake 选择 50 项只是配置，未运行。验证提交 `c898552b68c699fcc51e0f698f527768caeaf908` 精确 HEAD 的三项合同（`test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)`）**3/3 PASS（173.20 秒）**。

### 9.2 首轮交付

- 首轮交付已将 `origin/cryengine-behavior-parity` 从 `2b10771de8ff2b38e31f9bba0cd6bdb454d553cc` 普通 fast-forward 到验证提交 `c898552b68c699fcc51e0f698f527768caeaf908`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。
- 本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。
