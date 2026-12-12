# 弹丸开火：服务端重算发射起点设计

日期：2026-12-12

状态：Tasks 1–3（Session 弹丸替换、独立客户端服务端规则校验与 tamper 真实回路、变异/CI/文档）已实现并记录于 §8；整分支终审修复后 Ready to merge；Task 4 fresh 门禁已实测（§9，含既有 lethal 偶发失败的如实记录）；首轮交付完成（§9.1）；最终状态提交的 HEAD 合同与 fast-forward **PENDING**。不是长期 CryENGINE parity 完成声明。

## 1. 基线与范围

基线为本地及 `origin/cryengine-behavior-parity` 的 `576b839200a8df83eda17a9066988a53b456755f`，沿用 `/home/timeshift/opensource/break/.worktrees/cryengine-projectile-remote`。Snowflake 固定 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改。BRCF/BRCE/BRPJ wire、消息 id、registry 不变。

本切片关闭上一切片记下的“Break 弹丸（建模 Cry CBullet）仍用客户端起点”缺口。射程、散布、准星辅助、weaponPosition/helper、回溯起点、serverSpawn 弹药区分不在范围内。

## 2. 已核实现状

- `engine/src/network/break_combat_session.c:419-423`：弹丸 `BreakKernelProjectileLaunch` 使用 `request.origin/direction`；`:305-306` BRPJ SPAWN 的 `initial_position/initial_direction` 取同样的客户端值；`:428` `pending->request = request` 保存客户端原请求。
- hitscan 分支（`:435-466` 附近）已有 `shooter_origin` 回调替换逻辑（声称命中点、退化方向拒绝），可提取共用。
- `engine/tests/test_break_combat_session.c:2123` `projectile_path_ignores_server_origin` 断言弹丸不调用回调——本切片需反转。
- `engine/tests/test_core_app_net_client.c:1934-1946` 独立客户端要求 SPAWN 初始位置/方向与客户端请求逐位相等——注册回调后将不再成立，需改为服务端规则校验。
- 生产 remote fire 两进程（`test_core_app_remote_input_fire.cmake:113` 带 `--combat-projectile`）与 projectile production 系列均走弹丸路径，会经过新逻辑。

## 3. Cry 参考

参考根 `/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code/Game/GameDll`（cp1252，iconv 读取）。

- `WeaponClientServer.cpp:134-164`：RMI 按 `IsServerSpawn(pAmmoType)` 选择；`Single.cpp:1632` `forceExtended=false`；`WeaponSystem.cpp:124` 把 Bullet 注册为 CBullet，`Bullet.xml` 非 serverspawn。故普通子弹走 `SvRequestShoot`。
- `WeaponClientServer.cpp:418-467`：`SvRequestShoot` 校验存活后 `NetShoot(params.hit, ph)`。
- `Single.cpp:2773-2780`：`NetShoot` 以 `NetGetFiringPos(hit)` 为起点、`ApplySpread(NetGetFiringDir(hit,pos))` 为方向调用 `NetShootEx`。
- `Single.cpp:2783-2818`：`NetShootEx` `SpawnAmmo` 后 `pAmmo->Launch(pos, dir, vel, m_speed_scale)`——子弹从服务端起点发射，按速度飞行，不在声称命中点截断。
- `WeaponSystem.cpp:409-416`：`IsServerSpawn` 返回 `serverSpawn != 0`。
- `Single.cpp:2020-2055`（`GetFiringVelocity`）、`Projectile.cpp:625-653`（`Launch`）：继承速度为 `sv.v * max(0, dot(v̂, dir))`；Break 使用射手完整速度（`core_app_combat.c:705-714`），不对齐。
- `Single.cpp:2058-2105`：`NetGetFiringPos` 取服务端移动状态 `weaponPosition`/helper；`NetGetFiringDir` 为 `(probableHit - firingPos).normalized()`。

Break 只对齐“弹丸从服务端起点、朝客户端声称命中点发射，飞行不截断”的方向；无散布、helper、准星辅助，无动态 Cry 差分；serverSpawn 弹药（Cry 沿用客户端参数）在 Break 中尚无对应类型。

## 4. 方案

`break_combat_session.c` 提取文件内 helper：

```c
static bool resolve_server_aim(BreakCombatSession *session, Entity shooter,
                               const BreakCombatFireRequest *request,
                               Vec3 *out_origin, Vec3 *out_direction, f32 *out_length);
```

逻辑即现有 hitscan 替换：调用 `shooter_origin`；失败或非 finite 返回 false；`unit = normalize(request->direction)`，零向量返回 false；`claimed = origin + unit * max_distance`；`delta = claimed - server_origin`，长度非 finite 或 ≤0 返回 false；输出 server_origin、`delta/length`、`length`。hitscan 与弹丸共用。

弹丸分支（仅当 `session->shooter_origin != NULL`）：

1. 在占用 pending、调用 inherited_velocity 之前（或之后但在 `break_kernel_projectile_fire` 之前，且失败不留副作用）调用 helper；false 则 `rejected++; continue`，不占 pending、不扣弹、不发事件、不 mark replay。
2. 发射使用服务端 origin 与 direction；速度、寿命、继承速度不变；飞行距离不截断（不使用 length）。
3. `pending->request` 保存替换后的副本（origin/direction 为服务端值，其余字段不变），保证 SPAWN 广播与完成回调使用同一组服务端发射参数。
4. BRPJ SPAWN `initial_position/initial_direction` 为服务端值。

`shooter_origin == NULL`：弹丸与 hitscan 行为与基线逐位一致。core_app 已注册回调（上一切片），无需新接线；回调只对 User 返回 `user_position + 0.25`。

## 5. 测试与验证（TDD）

- Session 单元：反转 `projectile_path_ignores_server_origin` 为“回调调用一次、SPAWN initial_position=服务端起点、direction 指向声称命中点”；弹丸路径四种拒绝（回调失败、非 finite、声称点重合、方向退化）均不占 pending、不扣弹、无事件、同 sequence 可重投；NULL 回调兼容；完成回调/RETIRE 关联的 pending request 为服务端版本。
- 独立客户端 `test_core_app_net_client.c`：SPAWN 校验改为——initial_position 与发送后某帧快照中 User 眼位一致（容差 0.01，同 origin_tamper 匹配策略），direction 指向客户端声称命中点（共线）；不得放宽 owner/level/id 等其它检查。
- 新增真实两进程弹丸 tamper：客户端 origin 放到 Chaser 旁，服务端广播 SPAWN 位置为服务端眼位，非客户端值；注册 CTest 并加入 CI Snowflake 选择。
- 回归：生产 remote fire 两进程、projectile production 单发/reload/inflight/lethal、network_combat_projectile 系列、origin_tamper，数值断言不放宽；如有变化查因。
- 变异：删除弹丸替换、失败时退回客户端起点、只替换 hitscan（弹丸不替换）各实际 RED，精确恢复 GREEN。
- 门禁：独立任务评审、整分支终审；未过滤全量、fuzz、ASan+UBSan/LSan（含新 tamper 重复）、TSan、两种 no-tests、仓库合同、验证提交 HEAD 三项合同；普通 fast-forward。生产全进程 Lua/core_app TSan NOT RUN；CI 无运行行时 NOT RUN。

## 6. 文档

新增 `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001`（证据只写实际取得层级，不回溯升级旧条目）；更新 `CRY-NETWORK-HITSCAN-SERVER-ORIGIN-001`、`CRY-NETWORK-REMOTE-INPUT-FIRE-001`、`online_session_network.md`、`items_weapons.md`、`Implementation_Status.md`、`cross_engine/missing_capabilities.md` 中“Break projectile 起点仍来自客户端”的表述。

## 7. 明确保留的缺口

- 射程上限（hitscan 的 `max_distance` 仍来自客户端）。
- 散布、准星辅助、weaponPosition/helper/动画枪口。
- 回溯起点、预测/回滚、通用多人身份。
- 继承速度按 `max(0, dot(v̂, dir))` 缩放（Cry `GetFiringVelocity`）。
- serverSpawn 弹药类型（火箭、榴弹等）及其客户端发射参数语义。
- 完整 CryENGINE v3.1.2 Build 1742 parity；长期目标继续 active。

## 8. 执行记录

- Task 1 `19d22cda`：`resolve_server_aim()` 由 hitscan 与弹丸共用；弹丸在 `find_pending_free`、继承速度与发射前替换本地 request 的 origin/direction，launch、`pending->request`、SPAWN 同用服务端值，声称距离丢弃（飞行不截断）。Session 45/45。
- Task 2 `f3ae4e21`：独立客户端 SPAWN 校验按 §5 实现（眼位容差 0.01、方向点积 ≥ 1−1e-4，RETIRE 时强制）；`test_core_app_network_combat_projectile_origin_tamper` 实测 SPAWN `0,0.25,2.72` 匹配第 32 帧眼位（误差 0），距篡改起点 2.90581，连续 5 次相同；回归 22/22，数值断言未放宽。
- Task 3：
  - 完成用例改名为 `projectile_completion_uses_server_launch_origin`。它证明的是发射起点（衰减由服务端起点决定）；`pending->request` 的 origin/direction 当前无读取者，“保存客户端副本”变异实际全绿，记为不可观测。
  - 独立客户端按“一次一发”把 SPAWN 与最后发送的请求配对；校验要求发射帧 CSNP 先于 RETIRE 到达：服务端在 reactor 事件队列非空时暂缓 snapshot（`core_app_net_transport.c:3564`），8 槽 outbox 溢出会丢帧（`core_app_network.c:398`），二者都会误报失败；core_app 每 tick 先 advance 后 pump，不存在同帧发射并命中。该校验同时覆盖 `combat_projectile`、`_drop`、`_lifecycle`。已写入 `projectile_spawn_verify` 注释。
  - §5 三项变异实际 RED，精确恢复 SHA-256 后 GREEN：删除弹丸替换与只替换 hitscan 都被 Session 用例和 tamper 捕获；失败退回客户端起点被拒绝用例捕获。诚实模式 `test_core_app_network_combat_projectile` 在三项中均 PASS，起点来源只由 tamper 区分。
  - 生产 fire-only/remote fire 路径不检查起点，证据只是既有数值断言不变。
  - CI Snowflake 选择 50→51，`test_ci_execution_semantics` 同步（先 RED 后 GREEN）；macOS 51 仅配置。
  - 文档：新增 `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001`，§6 所列文档改为“注册回调时已收窄”，保留缺口见 §7。
- 终审修复波（本节不预写自身 SHA，见 `git log`）：F1 校正 CSNP/outbox 依赖表述；F2 hitscan 条目改为“不覆盖 hitscan 分支（弹丸路径自 `19d22cda` 起调用同一回调）”；F3 新增 `projectile_direction_points_from_server_origin_to_claimed_hit`（server_origin=(1,0,0)、客户端 origin=(0,0,4)/direction=(0,0,1)/max=100，声称点 (0,0,104)），变异“服务端起点+客户端方向”仅该用例在 Session 中 RED、两进程 honest/tamper 也 RED，sha256 恢复后 46/46；SPAWN 方向来源除该单元用例外亦由 tamper 区分；F4 记录继承速度缺口并把“与 Cry Launch 一致”限定为飞行不截断；F5 引用 `418-467` 与 `WeaponSystem.cpp:409-416`。
- 整分支终审（BASE `576b8392`）With fixes，无 Critical/Important；修复波后 scoped 复审全部 ADDRESSED，Ready to merge。
- Task 4：fresh 门禁见 §9；首轮交付见 §9.1。

## 9. Task 4 fresh 门禁（代码 HEAD `34b91b38`）

日志在被忽略目录 `build-baseline/projectile-origin-final/`、`build-combat-asan/projectile-origin-final/`、`build-combat-tsan/projectile-origin-final/`，未提交。系统重启后各构建树缓存完好，按既有缓存增量构建/重新配置，无需重新 configure。

- 工作树干净，`git diff --check 576b8392..HEAD` rc=0；Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 未改动。
- 普通树 `build-baseline`（gcc Debug，Snowflake ON）：完整构建 rc=0（4.31 秒，增量）；31 个 `fuzz_*` target 构建 rc=0（4.46 秒）。
- 未过滤 `ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3`：**675 = 671 PASS + 4 SKIP + 0 FAIL（385.10 秒）**。SKIP 不计 PASS：`test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。`-L fuzz`：**36/36（6.74 秒）**，0 SKIP。
- ASan+UBSan/LSan（`build-combat-asan`，clang，`ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1`）：选择集 **37/37（63.48 秒）**，0 条 sanitizer/泄漏/runtime error；选择集为上一切片 36 项加 `test_core_app_network_combat_projectile_origin_tamper`。直接运行：`test_break_combat_session` 46/46、`test_core_app_combat` 23/23、`test_break_kernel_combat` 11/11。
- ASan 重复（每次 sanitizer 0、结果逐次相同）：`projectile_origin_tamper` **10/10**（24.09–25.22 秒；SPAWN `0,0.25,2.72`、匹配帧 32、眼位误差 0、方向点积 1、被篡改方向点积 0.999456、距篡改起点 2.90581、health 93）；`origin_tamper` **10/10**（9.65–9.75 秒；匹配帧 32、hit_distance 6.98566、误差 4.76837e-07、along 0.814622、偏离 0）；`combat_projectile` **5/5**（16 发全部 SPAWN/RETIRE、health −5）、`_drop` **5/5**（21 发、health 0）、`_lifecycle` **5/5**（18 发、health 86、rebaseline 1），protocol_errors 均为 0。发射帧 CSNP 先于 RETIRE 的依赖在这些重复中未触发误报。
- TSan（`build-combat-tsan`，gcc，`TSAN_OPTIONS=halt_on_error=1`）：直接运行 **157/157**，0 条 TSan 警告（Session 46、core_app combat 23，以及上一切片直接集合 88）；canonical fire（driver/peer 无 `lua_` 符号）**7/7（1.16 秒）**，0 警告。
- 普通树重复：`projectile_origin_tamper` **0/20 失败**（每次 23.76–24.22 秒，数值与 ASan 相同）；`test_core_app_network_remote_projectile_production_lethal` **1/10 失败**（见下条）。
- 既有 lethal 偶发失败（不是本切片引入，本切片未修改该测试）：`test_core_app_network_remote_projectile_production_lethal` 在本切片基线 `576b8392`（`git archive` 后以同样缓存选项在树外构建）上 **8/120 失败**，在 HEAD 上 **3/190 失败**（含门禁内 1/10）。失败形态一致：第 16 发（Chaser 死后）RETIRE 为 BLOCKED 而非 IMPACT（服务端 `projectile_impacts=15 projectile_blocked=1`，通过时为 16/0），而测试只等待 IMPACT，因此 `fire_only_lethal_matching_retire` 失败（随服务端退出时机，另见 `closed=0 protocol_errors=1` 形态）。失败与通过运行的服务端 Chaser/User 逐 tick 位置相同，变量是第 16 发的发射 tick（客户端在第 15 发 RETIRE 与远端死亡收敛后才发送，受墙钟影响）；几何遮挡是未证实假设。列为下一切片待修复的既有测试稳定性问题。（2026-12-12 后续：根因已查明并修复，死亡 Chaser 仍在移动导致第 16 发撞墙，见 `docs/design/cryengine_parity.md` 的 `CRY-AI-DEAD-AGENT-001`。）
- no-tests：`build-remote-input-default-notests`（`ENGINE_BUILD_TESTS=OFF`，Snowflake OFF）重新配置并构建 `core_app` rc=0（5.79 秒）；`build-remote-input-snowflake-notests`（Debug，Snowflake/网络/加密 ON）rc=0（6.47 秒）；全量后默认 no-tests 复建 rc=0（0.26 秒）。
- 仓库合同 `test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_core_app_naming_contract|test_break_kernel_target_contract|test_remote_ci_windows_contract`：**6/6（3.84 秒）**。
- NOT RUN：生产全进程 Lua/core_app TSan 与真实两进程 TSan；CI（GitHub Actions）。macOS Snowflake 选择 51 项只是配置，未运行。验证提交 `7a80023bf262f56e8e41f0ad01a1a7b833fdceee` 精确 HEAD 的三项合同 **3/3 PASS（179.01 秒）**，naming/encoding/CI semantics 3/3（3.86 秒）。

### 9.1 首轮交付

- 首轮交付已将 `origin/cryengine-behavior-parity` 从 `576b839200a8df83eda17a9066988a53b456755f` 普通 fast-forward 到验证提交 `7a80023bf262f56e8e41f0ad01a1a7b833fdceee`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。
- 本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。
