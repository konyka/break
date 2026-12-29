# 物品、背包与权威武器开火

## 交付边界

`break_kernel` 现已提供固定物品表、事务式背包和每 Actor 武器状态机。物品与武器 id 都是 1..64；表内嵌在 `BreakKernel`，运行中的物品和武器操作不动态分配内存。

`break_kernel_weapon_fire()` 仍只生成开火意图；`break_kernel_combat_fire()` 现已在意图被接受后调用窄命中提供者，并在命中时执行权威生命/死亡事务。即时命中的库、通用 Snowflake Session 和 `core_app` 可选生产接线已经存在；生产服务端与独立测试客户端的真实进程 loopback 已验收。匀速、单点、首次碰撞销毁的 projectile 及其延迟伤害回路也已交付；完整 projectile 类型/表现、完整生产客户端和跨机验收仍未完成。正式 `core_app --connect` 现已在固定 User/Chaser 身份边界内接收 canonical BRCE，并维护独立只读 combat Aspect 健康/flags 投影及 BRCE/Aspect 有序收敛。后续独立 LETHAL 切片已在真实生产服务端/生产客户端回路实测 16 发、15 次伤害、唯一 DEATH 和死亡后第 16 发无新伤害；Task 1/合同修复、三项变异和 fresh 本地门禁均已通过，whole-branch/scoped 评审零开放发现；Step 5 已完成且首轮已普通 fast-forward 至 `526a5b04dc74c4b912501edb50eaedfb9097b533`；本地最终状态 HEAD 须 fresh 合同并由 controller 最终 fast-forward，Step 6 在此之前 PENDING，CI NOT RUN、PR=`[]`。该 LETHAL 记录时点不等于生产 BRCF、生产 REVIVE、通用 Aspect/身份或远端 Actor 表现已交付，详见文末 2026-12-11 BRCE、combat Aspect 与 LETHAL 记录。2026-12-12 起，正式 `core_app --connect` 可由 scenario 输入的 `fire` 按下边沿发送 BRCF 开火请求（`CRY-NETWORK-REMOTE-INPUT-FIRE-001`）；武器状态机、命中和伤害仍只在服务端执行，客户端接收保持只读。`BreakKernelFireIntent.damage` 完全来自宿主定义的武器配置，客户端报文不能提供伤害值。

## 公开 API

```c
typedef struct BreakKernelWeaponDesc {
    u32 weapon_id;
    u32 ammo_item_id;
    u32 damage;
    u32 magazine_capacity;
    u32 fire_interval_ticks;
    u32 reload_ticks;
    f32 damage_drop_per_meter;
    f32 damage_drop_min_distance;
} BreakKernelWeaponDesc;

typedef struct BreakKernelFireIntent {
    Entity shooter;
    u32 weapon_id;
    u32 damage;
    u64 sequence;
} BreakKernelFireIntent;

BreakKernelError break_kernel_weapon_define(BreakKernel *application,
                                        const BreakKernelWeaponDesc *desc);
BreakKernelError break_kernel_weapon_equip(BreakKernel *application, Entity entity,
                                       u32 weapon_id);
BreakKernelError break_kernel_weapon_unequip(BreakKernel *application, Entity entity);
BreakKernelError break_kernel_weapon_begin_reload(BreakKernel *application, Entity entity);
BreakKernelError break_kernel_weapon_tick(BreakKernel *application, Entity entity,
                                      u32 elapsed_ticks);
BreakKernelError break_kernel_weapon_fire(BreakKernel *application, Entity entity,
                                      BreakKernelFireIntent *out_intent);
BreakKernelError break_kernel_weapon_ammo(const BreakKernel *application, Entity entity,
                                      u32 *out_magazine);
```

定义约束：`weapon_id` 与 `ammo_item_id` 为 1..64，弹药物品必须已经定义；`damage` 为 1..10000，`magazine_capacity` 为 1..1000，`reload_ticks >= 1`。射速间隔允许为 0。两个距离衰减字段必须为有限值，最小距离平方也必须有限；有限负 drop 合法但禁用，有限负最小距离按平方生效。重复定义返回 `REJECTED`，未知定义返回 `STALE`，越界参数或非法衰减配置返回 `INVALID`，失败不覆盖原武器状态。

所有公开调用只允许 `BreakKernel` 创建线程。Actor 调用通过 `break_kernel_actor_slot` 同时检查 index 和 generation；despawn 后的旧句柄返回 `STALE`。失败不会写出部分 intent 或弹药查询结果。

## 状态与时序

每个 Actor 保存当前武器、弹匣、本地 tick、下次可开火 tick、装填完成 tick 和装填标志。equip 只选择武器并把弹匣置为 0，不赠送弹药；Actor 的 `now_tick` 和 `next_fire_tick` 在 unequip/equip 间保留。已装备时重复装备返回 `REJECTED`。

开火只在未装填、弹匣非空且 `now_tick >= next_fire_tick` 时成功。成功后弹匣减一，下一开火时刻为 `now_tick + fire_interval_ticks`，并输出 shooter、weapon_id、damage 和 sequence。序号从 1 开始，在整个 `BreakKernel` 上单调递增；未装备、冷却、空弹匣、装填中或过期句柄造成的拒绝都不消耗弹药、不推进序号，也不改输出。

`break_kernel_weapon_tick` 的 `elapsed_ticks` 必须大于 0。tick 加法、装填完成时刻、开火冷却加法和全局序号递增都在提交前检查溢出；这些 `INVALID/OVERLOAD` 路径不改武器或序号状态。

装填时序如下：

1. `begin_reload` 要求弹匣未满、当前不在装填且备弹非零；此时只设置完成 tick，不扣备弹。
2. 完成 tick 之前，tick 只推进时间，弹匣不变。
3. 到达完成 tick 后，先构造候选 `now_tick`，内部按槽事务助手一次性扣除 `capacity - magazine` 发备弹；所有可能失败的操作成功后才提交时间、弹匣和装填状态。
4. 如果备弹在开始装填后被转走，扣减返回 `OVERLOAD`，武器全部字段和 inventory 都保持调用前原值，包括 `now_tick`。补入备弹后从原时刻再次 tick 即可重试，不会部分扣弹或部分推进时间。
5. 开始时装填没有备弹返回 `REJECTED`。弹匣已满、装填尚未到期或已经处于装填状态时，重复 begin 均返回 `REJECTED`。到达完成 tick 后如果扣弹失败，武器和背包均回滚到原时刻；补弹后应从原时刻再次调用 tick 完成装填，而不是用 begin 绕过既定装填时序。

退弹时，unequip 先把当前弹匣余弹加入同一 Actor 的背包。背包容量不足返回 `OVERLOAD`，装备、弹匣、装填和背包全部保持原值；容量足够才提交。成功 unequip 取消装备和未完成的装填，但保留 Actor 的 `now_tick/next_fire_tick`；re-equip 仍为 0 弹匣，必须重新开始装填。despawn 才清空全部武器状态和该槽背包，Entity generation 复用不会继承装备、冷却或装填；全局开火序号不随 Actor 重置。`break_kernel_inventory_clear` 对应参考复活时的背包清空（`CInventory::Destroy`/`Clear`）：该槽所有备弹归零，已装备武器连同弹匣内余弹一起丢弃，不退回备弹；其他 Actor 不受影响，过期句柄返回 `STALE`。Session 复活死亡 Actor 时调用它。

内部物品助手只接受正的 `u32` 数量，分别执行按槽增加与扣减。武器代码不以负数调用公开 `break_kernel_inventory_add`，也不绕过物品 id、堆叠上限或余量校验。

## 验证

测试位于 `engine/tests/test_break_kernel_weapons.c`，共 16 个真实状态机测试，覆盖定义边界、开火与冷却、非空弹匣装填中开火、未知已装备 weapon id、装填精确时刻、失败时完整 tick/inventory 回滚与重试、装备循环弹药守恒、跨装备冷却保留、装填中重装不赠弹、有限背包空间及非零装填/冷却下的退弹回滚、owner/generation、NULL 参数、完整溢出状态、最大 tick 重试、despawn 槽复用和 intent 内容。

TDD RED 先看到新增类型/API 缺失的编译失败；最小声明和桩加入后，有效开火断言在 `test_break_kernel_weapons.c:85` 失败，8/8 测试失败。实现后首次 GREEN 为 8/8。

正常树：

```bash
cmake -S engine -B build-cry-final
cmake --build build-cry-final -j6 --target test_break_kernel_weapons
./build-cry-final/test_break_kernel_weapons
ctest --test-dir build-cry-final -R 'break_kernel|core_style' --output-on-failure
```

结果为武器 16/16，focused 9/9。

ASan+UBSan 与 TSan 树均运行 Actor、物品、武器和 Cry 原型四个 focused 测试：

```bash
cmake -S engine -B build-application-asan
cmake --build build-application-asan -j6 --target \
  test_break_kernel_items test_break_kernel_weapons \
  test_break_kernel_actor test_core_style_prototype
ctest --test-dir build-application-asan \
  -R '^(test_break_kernel_items|test_break_kernel_weapons|test_break_kernel_actor|test_core_style_prototype)$' \
  --output-on-failure

cmake -S engine -B build-application-tsan
cmake --build build-application-tsan -j6 --target \
  test_break_kernel_items test_break_kernel_weapons \
  test_break_kernel_actor test_core_style_prototype
ctest --test-dir build-application-tsan \
  -R '^(test_break_kernel_items|test_break_kernel_weapons|test_break_kernel_actor|test_core_style_prototype)$' \
  --output-on-failure
```

两树均为 4/4，无 sanitizer 报告。初始 8 项套件的变异验证中，临时跳过上弹扣备弹使备弹断言及失败重试测试变红（6/8）；临时移除冷却判断使第二次立即开火断言变红（7/8）。评审补强后，临时在扣弹失败时扣空现有备弹、在退弹容量不足时部分填满背包，均使 9 项套件按预期变为 8/9。所有变异恢复后，正常树 9/9、ASan+UBSan 4/4、TSan 4/4 再次通过。

## 补充（2026-12-08）：生命、死亡与即时命中编排

`break_kernel_combat.{h,c}` 提供 Actor 默认生命 100、伤害结果、死亡边沿和复活事务。`break_kernel_combat_apply_damage()` 校验 owner、Entity generation、武器 id 和伤害范围；死亡 shooter 被拒，重复死亡不重复产生事件，事务耗尽不改变状态。复活恢复生命并只推进 combat generation，不改 ECS Entity generation。

`break_kernel_combat_fire()` 先校验射线并调用既有武器开火入口，再经 `BreakKernelCombatHitProvider` 解析命中。命中才进入伤害事务；未命中不扣目标生命；提供者失败由 `hit_error` 报告，同时保留已经提交的开火、弹药和序号，避免把已发生的射击伪装成未发生。死亡 Actor 的 `break_kernel_weapon_fire()` 返回 `REJECTED`，不消耗弹药。

本机 `test_break_kernel_combat` 为 **11/11**，`test_break_kernel_weapons` 为 **17/17**。这些库级结果先取得；随后通用 Session、可选生产 `core_app` 接线和独立测试客户端 loopback 已交付。仍不代表完整生产客户端或全部 Cry 武器行为完成。

随后交付的 `CoreAppCombatScene` 已把当前 tick 的真实物理 raycast 与较早 tick 的历史包围盒查询接到同一命中回调，并接入可选生产关卡。`physics_raycast_filtered_ignore()` 负责按当前句柄排除射手，layer/mask 规则不变。当前 tick 命中真实 body，历史命中使用持久 id；未来和过老 view tick 拒绝。

## 补充（2026-12-09）：方向、射程与历史遮挡一致性

评审发现当前物理使用未归一化方向参数 `t`，而回溯使用世界距离。战斗适配入口现将非零有限方向归一化，并通过 `nextafterf` 让当前查询包含精确 `max_distance` 边界；非单位方向的当前/回溯命中点、距离及射程边界有直接回归。

历史不再只含 Actor：另一个同 tick `BreakLagComp` 以物理容量为上限记录非 Actor 代理的有效遮挡 AABB。layer 0、retired、parked 不遮挡，遮挡距离不大于 Actor 命中距离时保守判为 miss。测试覆盖墙尚不存在、已存在和已 park 三个历史状态，不把回溯写成可穿墙。

真实进程 fixture 原先依赖回溯没有墙的问题。现改为左移绕开墙，并从真实 snapshot 位置增加相同 0.25 高度偏移；临时诊断确认该偏移同时避开地面接触噪声和载具盒，未关闭任何世界遮挡。全部 15 次伤害、唯一死亡、未认证拒绝与同连接换关卡断言仍保留，最终客户端 `protocol_errors=0`。测试场景不是通用瞄准系统或完整生产客户端。

复核补充近平行非零轴测试：旧 BVH 将 `|d|<=1e-8` 当平行轴而回溯只认精确零，可能产生不同 hit/miss。现两者统一为精确零；Actor 历史错误也在任何命中距离比较之前返回，不读取未初始化结果。最终 `test_core_app_combat` 为 **13/13**。


## 补充（2026-12-10）：权威匀速点弹丸

新增 `break_kernel_projectile.{h,c}`，固定容量创建，不引入网络或资源依赖。`break_kernel_projectile_fire` 先校验有限输入、归一化方向、deadline 和空槽，再调用既有武器开火；只有旧开火成功才提交弹丸。合成速度为 `normalize(direction) * speed * speed_scale + inherited_velocity`，发射时不 raycast、不扣目标生命。

`break_kernel_projectile_advance` 由 owner 以显式 dt/current tick/frame start 调用，对 `position -> position + velocity*dt` 整段扫掠。命中 Actor 后复用 `break_kernel_combat_apply_damage`，随后销毁；普通 miss 继续，明确 `blocked` 的世界碰撞销毁但不扣血。`TickResult.first_error` 报告 provider/伤害错误，失败段不提交位置。完成回调中禁止重入 advance/fire/clear；clear/destroy/换代退役旧弹丸且不重用其 id。

`BreakKernelCombatHit` 新增 `blocked`，使“没有碰撞”和“撞到普通世界”不再共用空 target。这个公共 C 结构及包含它的 shot 需要树内调用方重编译，不承诺旧二进制 ABI；BRCF/BRCE 不含该字段。Session 配置和统计新增尾字段同样要求重编译。

该阶段直接测试为 `test_break_kernel_projectile` **18/18**、真实 `test_core_app_combat` **18/18**、Session **24/24**；生产相关回归 **8/8**。真实生产服务端与独立客户端的匀速点弹丸回路见 `online_session_network.md` 同日记录。

随后交付的 `CRY-ACTION-PROJECTILE-DAMAGE-DROP-001` 只在首次 Actor 碰撞前应用距离衰减：drop 必须大于 `0.0001f`，命中距离平方必须严格大于最小距离平方；衰减原点为 `initial_position + initial_direction * sqrtf(minimum_squared)`，保留原始未归一化方向，伤害减去 `floorf(drop * length(hit_point - drop_origin))` 后至少为 5。默认零保持旧行为，非有限中间值在伤害/通知/槽提交前失败。当前 projectile **33/33**、Session **25/25**、真实 `test_core_app_combat` **20/20**、net transport **167/167**；Task 3 生产 focused 为 **8/8**。

完整 projectile 物理类型、重力/阻力、穿透、水面、反弹、爆炸、散弹、弹丸实体/位置复制、客户端弹道预测和完整生产客户端仍未交付。衰减生产 CLI 与本机专用 loopback 已由后续切片交付，见 `online_session_network.md` 的精确 21 次接受/20 次伤害记录；MSVC fast-sqrt、动态参考差分、真实硬件和跨机验收仍为 NOT RUN。上述 source-derived/unit/physics/loopback 证据不构成完整 CryENGINE parity。

## 补充（2026-12-10）：远端弹丸出生/退役的 focused 基础

新增 `break_projectile_replica` 静态库和公共 `break_projectile_replica.h`。BRPJ/v1 是固定 **88 字节**的小端 canonical 格式，保留参考 spawn info 的 owner、host、武器配置 id、初始位置、原始方向和继承速度；weapon id 不冒充 Cry 的武器实体 id，缺失 host 不伪造身份。

`break_projectile_wire.c` 只负责严格编解码；`break_projectile_replica.c` 只拥有固定槽（1..64）、owner、事件/id 高水位、退役和显式换代。应用事件不调用武器、伤害、World、物理或 Snowflake，非 owner destroy 不释放。该基础库切片当时没有生产链接方，是 focused/test-only；后续 Session producer/publisher 和独立 receiver 已复用此库，但都不等于远端 Launch 或完整弹丸复制。

该基础库切片的直接 `test_break_projectile_replica` 为 **10/10**，包含固定 golden、全截断/尾随、非有限值、非 canonical retire、容量原子性、回放、换代、直接 API 非法输入和真实非 owner 线程。`fuzz_projectile_replica_smoke` 使用独立参考模型，实际 seed=97/2000 轮接受 spawn=249、retire=15、成功应用=44；全部 fuzz **36/36**。容量变异最初在随机序列中存活，加入确定性满槽探针后按预期 RED；恢复后通过。

该基础库切片时点没有 Session、core_app 或生产客户端接线。后续独立 Session receiver 先补齐库级接收与镜像应用，现又由独立测试客户端在真实 BRPJ socket loopback 中实际使用，见文末 2026-12-11 记录；这不等于完整生产客户端、远端实体/表现、位置/物理状态复制、预测或远端 Launch 已交付，完整 CryENGINE parity 不因此关闭。


## 补充（2026-12-10）：Session 的可选 BRPJ 生产事件

上节“Session 未接入”只描述 focused 基础库时点。当前 `BreakCombatSessionConfig` 尾部新增可选的 `BreakCombatSessionProjectileEmitFn` 与 borrowed user 指针；回调使用既有 `BreakProjectileReplicaEvent`，只在 Session 的 pump/advance 内同步执行，事件指针仅在回调期间有效。未配置 `emit_projectile` 时不产生 BRPJ、不为其分配 event id，既有 BRCE 编号和统计保持原语义；回调内的 nested pump/advance 仍被拒绝。

启用后，BRPJ 与 BRCE 共用 Session 的单调 event 高水位。只有权威弹丸成功接受后才发出 SPAWN，字段来自该次发射的原始方向、实际继承速度、原 shooter 持久身份、weapon/level 与 `shot.fire.sequence`，顺序为 **BRPJ SPAWN → BRCE SHOT**。有效 IMPACT 先产生 DAMAGE，若致死再产生 DEATH，最后才产生 RETIRE；BLOCKED/EXPIRED 不伪造 DAMAGE/DEATH。三种正常完成分别映射为 IMPACT/BLOCKED/EXPIRED retirement，同一完成不重复 RETIRE。RETIRE 只填 event id、projectile id、level、kind 和 retirement，owner/host/weapon/flags/position/direction/inherited velocity 全为零；无效 IMPACT 仍走原错误路径。

close/key reuse 不取消权威弹丸，也不改写 SPAWN 的原 owner 或延迟 BRCE DAMAGE 的原 source；close 本身不产生 RETIRE。rebaseline 清旧代 pending/domain 而不补发旧代 RETIRE，并保留共享 event 高水位。同一 kernel 的 projectile id 在换代后继续递增（直接轨迹为 1→2）；实际替换新 kernel/system 时可以从 1 重启，两种场景的 Session event id 都继续为 3/4，没有新增 `fire_sequence` 重置接口。

实现任务已有记录为 Task 2 Session **33/33**、focused CTest **3/3（0.02 秒）**，加入 publisher 后 Task 3 Session **35/35**、focused CTest **4/4（0.02 秒）**。稳定契约为 `CRY-NETWORK-PROJECTILE-SESSION-001`，证据仅限 **source-derived + unit + Snowflake outbound queue**。该 producer 切片时点的 core_app 没有设置 `emit_projectile`；该 producer 切片当时没有内置 BRPJ 接收 handler 或客户端 store 生命周期，当前独立 `break_projectile_session` 已补齐这两项库级能力，见下节。远端实体/表现、位置/物理复制、预测和远端 Launch 仍未交付。Cry `PostRemoteSpawn()` 源码仍以 `Launch(m_initial_pos, m_initial_vel, m_initial_dir)` 的实际顺序调用，这一观察仅是后续 Launch 约束，不是本切片已执行远端 Launch。动态 Cry、BRPJ socket loopback、跨机和实体平台在该时点均未取得；后续真实 loopback 见文末 2026-12-11 记录，不回溯提升本项证据；Task 4 完整本地门禁已实测 **652 项、0 FAIL**；首轮验证提交 `1d2bb0b9` 的三项最终 HEAD 合同通过并已 fast-forward 推送，CI/PR 和最终 SHA 以实际远端收据为准。


## 补充（2026-12-10）：BRPJ 单上游接收与真实镜像应用

新增 Snowflake 条件的独立生产源码库 `break_projectile_session` 和公共头 `network/break_projectile_session.h`。`BreakProjectileSession` 创建并拥有真实 `BreakProjectileReplicaStore`，`attach` 只向调用方提供的 `BreakSessionManager` 注册一个 BRPJ handler；它不创建 socket，不与其它连接共享 store，也没有额外 inbound 队列。生产库存在不等于 core_app/core_app_remote 已拥有 receiver：截至该 receiver 切片，二者均没有创建、配置或销毁 `BreakProjectileSession` 的代码，这一宿主生命周期缺口仍存在；后续真实接收接线位于独立测试客户端，生产 core_app 服务端的 producer 接线见文末 2026-12-11 记录。

生命周期是终身单上游：`open` 要求已 attach、非零 connection 且该 key 在 manager 中为 AUTHENTICATED；一个对象只允许一次成功 open。匹配 key 的 `close` 只停止接收，不清槽、不清统计、不重置 event/projectile 高水位，也不允许同 key 或新 key 再次 open。未 open、已 close 或错误 connection 的输入均为 REJECTED/rejected，handler 返回 false。manager 是 borrowed，必须先销毁 manager 或永久停止 dispatch，再由原 owner 销毁 receiver；非 owner destroy 返回 REJECTED 且不释放 receiver/store。

handler 使用既有 `break_projectile_replica_decode` 和 `break_projectile_replica_apply`，没有重写 codec 或第二套镜像。OK 的 SPAWN/RETIRE 分别增加 spawned/retired；STALE 只增加 stale 并幂等返回 true，不产生新状态；OVERLOAD 只增加 overloaded 并返回 false，不覆盖旧槽，也不混计 rejected；其它失败增加 rejected 并返回 false。`last_result` 保存本次 handler 或显式 rebaseline 的真实结果，stats 另提供 stale/rejected/overloaded 等计数。调用方只能经 const borrowed store 使用既有 `get`/`active_count` 查询，没有绕过连接校验的公开写入口。

错误层次不能混写：相同 transport sequence 的重发由 manager 在 handler 前幂等吞掉，不增加 receiver stale；新 sequence 携带的重复/旧 event 到达 store 后才是 STALE。通过 registry/phase 后的 0..87 字节截断、内部 magic/version/kind/flags、非有限向量或非 canonical RETIRE 由 handler decoder 判 INVALID/rejected。89 字节 over-limit、错误 envelope version 和认证前 phase 输入在 handler 前由 registry/manager 拒绝，不改变 receiver 的 last_result/stats。outbound queue 接受、handler true 和远端实体/表现提交互不蕴含；本项只有前两层各自的既有/新增库级证据，没有 remote presentation。

失败保持镜像原子性，RETIRE 不补填 owner/host/weapon/向量。capacity=1 时第二个不同弹丸为 OVERLOAD，首条记录逐字段不变；合法 RETIRE 释放容量后新 projectile id 可接受。显式 `rebaseline` 要求非零且不同的新 level，清活跃槽并重置代内 projectile 高水位，但保留跨代 event 高水位；同代/零代失败不清状态，成功也不改 open/connection 或统计。旧代事件以及不超过既有 event 高水位的新代事件均为 STALE。

实现提交为 `67b2586b90d438d757f8967466671f73052062b2`（生命周期）和 `636fad7125f59f0c0207d5a5241196f826bcfdfa`（真实接收/应用）。任务报告中的最终证据为 receiver **10/10**、既有 replica **10/10**、focused CTest **5/5（0.02 秒）**；六种行为变异均实际 RED，精确恢复后回到 10/10。`CRY-NETWORK-PROJECTILE-RECEIVE-001` 仅使用 **source-derived + unit + real Session/store handler** 证据。

本 receiver 切片当时没有新增 core_app 接线或 BRPJ socket loopback；后续真实回路见文末 2026-12-11 记录，不回溯改变 `CRY-NETWORK-PROJECTILE-RECEIVE-001` 的证据等级。远端实体/表现、位置/物理复制、预测和远端 Launch 仍未交付。whole-branch 评审及 NULL stats 修复复审已完成，无开放发现；focused **11/11**、全部 fuzz **36/36**、库级 sanitizer 与 **653 项 = 649 PASS + 4 SKIP + 0 FAIL** 的完整本地回归已实测。首轮验证提交 `ec8b0b650ab91fbea260fdf99e14e30d74463522` 的三项最终 HEAD 合同已通过并 fast-forward 推送；最终状态提交不预写自身 SHA，focused 数字没有被外推为外部平台证据。


## 补充（2026-12-11）：生产服务端与独立客户端的真实 BRPJ loopback

实现提交 `a74da4b0a72ec5652987f12d3177037c1e056010` 将既有部分接成真实回路。core_app 只有 `transport.projectile=true` 才配置 `emit_projectile/emit_projectile_user`，回调仍显式调用 `break_combat_session_publish_projectile_all`；hitscan/default-off 保持回调为 NULL，不产生 BRPJ、不分配其 event id，新增生产计数均为零。生产 `network_combat_stats` 在旧字段后追加来自真实 Session 的 `projectile_events_sent/projectile_send_failed`，不把 BRCE 计数混入。

两条既有 projectile CTest 的独立客户端现在于真实初始快照、健康和 session welcome 之后，以 welcome 的实际 session id 建立真实 manager/receiver/store。后续真实 TLS/AUTH-v2 socket envelope 经 `break_session_manager_apply_adapter_event` 进入 receiver；客户端不直接 apply store。本地 manager 的认证状态只是测试客户端 dispatch 适配，不是生产客户端 transport，更不是完整生产客户端。

客户端核对 SPAWN 的 owner、host=0、weapon=1、level、非零 id 以及与保存请求逐分量一致的初始位置/原始方向；BRPJ/BRCE 共用严格事件高水位，SHOT 对照 SPAWN transaction，RETIRE 核对 projectile id 与 IMPACT，并要求最终镜像 active=0。manager 先于 receiver 销毁，raw socket 已先关闭。本切片没有新增 receiver 换代场景。

最终实测：普通回路 `accepted=16`、`spawned=16`、`retired=16`、BRPJ `sent=32 failed=0`；drop 回路 `accepted=21`、`spawned=21`、`retired=21`、BRPJ `sent=42 failed=0`。两者 `stale/rejected/overloaded/protocol_errors=0`、`active=0`，旧战斗/伤害/死亡、重复请求和离线 non-network trace 断言均保留并通过。主实现 focused 为 **9/9 PASS（23.22 秒）**，controller 独立复验为 **9/9 PASS（22.89 秒）**；省略 producer 回调和跳过 RETIRE 两项生产变异均实际 RED，精确恢复后均 GREEN。

新合同 `CRY-NETWORK-PROJECTILE-LOOPBACK-001` 的证据仅为 **source-derived + unit + real production-server/independent-client loopback**，不回溯升级旧 SPAWN/SESSION/RECEIVE 条目。没有新增 CTest；前序 **653** 项完整回归不是本切片 fresh final-gate 结果。完整生产客户端、远端实体/表现、位置/物理复制、预测、应用层 ACK/重试、远端 Launch、动态 Cry、跨机和实体平台仍未交付，whole-branch 终审发现的顺序/计数断言问题已由 `bd6ba271` 修复并复审通过；本切片 focused **12/12**、全部 fuzz **36/36**、真实回路 ASan+UBSan/LSan **8/8**、完整本地回归 **653 项 = 649 PASS + 4 SKIP + 0 FAIL** 均已实测。首轮验证提交 `aafc1ba113495a783349663e978b49e0938c8c1e` 的三项最终 HEAD 合同已通过并 fast-forward 推送；最终状态提交不预写自身 SHA。


## 补充（2026-12-11）：BRPJ 真实换代与重连生命周期

计划提交 `44de7936`；实现提交为 `949f408f3870cfefa07ecad950f3bb9a846e5077` 和 `07057c8ae93d0c2247280784d46aaa2db5b50567`。新增 `test_core_app_network_combat_projectile_lifecycle`、`engine/tests/data/core_app_projectile_lifecycle.scenario` 和独立测试客户端模式 `combat-projectile-lifecycle`，走真实 core_app TLS/AUTH-v2。它不是生产客户端 receiver 集成；原普通/drop 的 16/21 计数及报告格式不变。

公共 snapshot 路径在协议版本、decode 和 shape 校验成功后，若 level 变化则先调用 receiver rebaseline，再替换当前 snapshot；同 level 不调用。store 清活跃槽和代内 projectile 高水位，保留跨代 event 高水位；失败不提交新 snapshot。专用 scenario 保留 tick 500 换级，只有原弹丸序列完成且 active=0 后才进入新代，换级后等待 25 个实际 fixture frames，不验证在飞取消。

重连先关闭实际 raw socket，再恰好一次把旧 receiver 的 spawned/retired 加入 base，清 request/spawn 有效标志，并按 manager→receiver 销毁旧对象。旧 snapshot/health 失效后重新 TLS/AUTH-v2，必须取得 fresh snapshot/health 和不同且非零的新 welcome session，再以该 id 创建全新 manager/receiver；没有一次性 open 对象重用。新 receiver/store 初始 active=0、其自身 event 高水位为 0；客户端全局 `last_event_id` 高水位和统计 base 保留，成功总数为 base+current；统计查询失败不再包装成正常总数。

全局请求去重 sequence 在新代和重连后分别为 **17、18**。新 kernel 的代内 projectile id/BRCE SHOT transaction 则来自 `shot.fire.sequence`，分别为 **1、2**；两者不是同一序号，不能互相改写。

实际 Linux loopback 客户端为 `accepted=18 duplicates=1 damage_events=17 death_events=1 health=86 dead=0 delayed_hits=17 quiet_frames=1 protocol_errors=0 projectile_spawned=18 projectile_retired=18 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_rebaselines=1 projectile_initializations=2`。服务端为 `accepted=18 rejected=0 duplicates=1 events_sent=36 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=18 projectile_impacts=18 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=36 projectile_send_failed=0`；两个真实 welcome 对应两个不同非零 session，联网/离线 non-network trace 断言保持。

实现者最初观察到真实新代 STALE RED，但原始 STALE 行未保留。parent 随后在本机 `build-baseline/projectile-lifecycle-tdd/` 保存 CI selection、no-rebaseline、retained-old-receiver 三项受控变异的 RED 与精确恢复 GREEN 日志；这些是未提交构建产物，不是新增测试。任务阶段有 implementer 报告的计划精确 regex **11/11 PASS**、parent 生命周期 **1/1 PASS** 和受控恢复证据；最终 parent focused 为 **13/13 PASS（24.00 秒）**。规格/质量评审在 Minor 修正后分别为 **SPEC PASS**、**QUALITY PASS**，whole-branch 评审为 **WHOLE-BRANCH PASS**。

新增 `CRY-NETWORK-PROJECTILE-LIFECYCLE-001`，证据仅为 **source-derived + unit/focused CTest + real production-server/independent-client Linux loopback**，不回溯升级旧条目。macOS Snowflake workflow 选择式配置为 **32** 项，没有远端 macOS 执行。parent 已实测 focused **13/13 PASS（24.00 秒）**、全部 fuzz **36/36 PASS（6.61 秒）**、ASan+UBSan/LSan **9/9 PASS（23.78 秒）**、TSan 直接 receiver/Session/replica **10/10、35/35、10/10**，no-tests `core_app` 构建通过；未过滤 CTest 实测 **654 项 = 650 PASS + 4 SKIP + 0 FAIL（375.29 秒）**，仓库合同 **3/3 PASS（3.51 秒）**；验证提交 `7193ac3d60c4010b819ccca791da3de99ce40f65` 的最终 HEAD 合同 **3/3 PASS（176.39 秒）**，已 fast-forward 推送；CI **NOT RUN**（Actions 为空），PR 为 `[]`。最终状态提交不预写自身 SHA。在飞取消、跨连接旧包重放注入、完整生产客户端、远端实体/表现、位置/物理复制、预测、远端 Launch、动态 Cry 差分、跨机、实体平台/GPU 与全进程 Lua/core_app TSan 仍未交付或未验证；长期精确 CryENGINE v3.1.2 Build 1742 parity 继续 active。


## 补充（2026-12-11）：生产 `core_app --connect` 的 BRPJ receiver

实现提交 `f69bbbfa820c97c108abdbe3fbb451a3e7038658` 将既有 `BreakProjectileSession` 接入正式远程客户端宿主。实际拓扑是 canonical `test_core_app_remote_peer` 驱动生产 `core_app --connect --world-replication`，证据仅为 real production-client/canonical-test-peer Linux loopback；不是生产服务端/生产客户端组合。后者仍受生产 combat 唯一连接 slot 必须供开火端使用的前置约束，本切片没有实现双 combat 连接或独立开火端。

receiver/manager 在 welcome 和首个非零 CSNP 之后按 `accepted_level` 惰性创建，World-only 路径不分配。welcome session id 只作本地 manager key，bind/begin_auth/auth_succeeded 是真实 TLS/AUTH-v2 后的 dispatch 适配；一次性 open 成功后，实际 BRPJ envelope 以 borrowed payload 同步进入 manager/receiver/store。CSNP 前 BRPJ 增加 `protocol_errors` 并 REJECTED；STALE/OVERLOAD/INVALID 或 adapter false 均不作为成功。canonical decoder 成功后只重读 trace，不重复 apply。

严格更高 CSNP 在 World rebaseline 成功后、accepted level 和 pending replay 更新前 rebaseline 既有 projectile receiver，不重开对象。它清活跃槽与代内 projectile 高水位、保留 event 高水位和统计，并要求 active=0；World 与 projectile 不声称跨资源事务。公开 stats 尾部依次追加 spawned、retired、stale、rejected、overloaded、active、level、initializations、rebaselines 九个 `u64` 字段；Session 计数/active 来自真实查询，level/init/rebaseline 由宿主维护。dispatch/rebaseline 含失败及 run 收尾刷新，target-limited run 不 close/reset，destroy 在 World/TLS/socket 前按 manager→receiver 执行；早期用例也覆盖无 receiver 的销毁。

`test_core_app_network_remote_projectile` 实测 **1/1 PASS**，包含正常和早期拒绝两个真实 CLI 用例。正常事件严格为 level 1 spawn(event=1,id=1,active=1)、retire(event=2,active=0)，level 2 rebaseline(active=0)，再 spawn(event=3,id=1,active=1)、retire(event=4,active=0)。最终 World 为 `level=1 applied=1 rebased=1 acks=1 need_full=0 errors=0 entities=1`，projectile 为 spawned/retired=2/2、stale/rejected/overloaded/active=0、level=2、initializations/rebaselines=1/1；早期 CLI=2、`applied=0 errors=1`、九个 projectile 字段全零。两个用例 peer 均 0 且 port 文件删除。clock reply 仅是处理屏障，不是 BRPJ ACK。

既有 World full 的 snapshot ID 是非零内容 hash，本次实际为 `9089082597983675954`。首个接受运行只因此夹具期望失败，随后仅将无关的 `snapshot=1` matcher 改为 `snapshot=[1-9][0-9]*`；所有 BRPJ 事件、九项 projectile 统计及其它原 stats 值仍精确断言，没有改生产 snapshot 语义或删除断言。CI 注册实际由 0/1 转 1/1，初始生产行为因忽略 BRPJ 取得 0/1 RED；省略 dispatch、跳过 rebaseline 两项生产变异均 RED，SHA-256 精确恢复后均 1/1 GREEN。Tasks 1–2 focused 实测 **16/16 PASS（28.27 秒）**，这是本切片已有证据，不是 Task 3 文档同步的新运行。

新增 `CRY-NETWORK-REMOTE-PROJECTILE-001`，证据严格为 **source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback**，不回溯升级 SPAWN/SESSION/RECEIVE/LOOPBACK/LIFECYCLE。macOS Snowflake **33** 项仅为注册配置，不是远端运行。whole-branch 评审无 Critical/Important，唯一 launcher Minor 已由 `ffe48ee984f54689f1ff86f1543d50a974be5404` 修复并复审关闭。parent 实测 focused **16/16（28.31 秒）**、fuzz **36/36（6.70 秒）**、ASan+UBSan/LSan **12/12（24.28 秒）**、TSan 直接库 **10/10 + 35/35 + 10/10** 和真实 remote projectile TSan **1/1**；两种 no-tests 及完整普通/显式 fuzz 构建通过。未过滤全量实测 **655 项 = 651 PASS + 4 SKIP + 0 FAIL（372.49 秒）**，全量后 no-tests 复建与仓库合同 **3/3 PASS（3.62 秒）** 通过；验证提交 `230d0461eed48135204e4f3c2388c2991f061a2b` 的最终 HEAD 合同 **3/3 PASS（166.62 秒）**，已 fast-forward 推送；CI **NOT RUN**（Actions 为空），PR 为 `[]`。最终状态提交不预写自身 SHA；前序切片的 654 项或远端收据不转记为本切片结果。远端实体/表现、位置/物理复制、预测、在飞取消、远端 Launch、动态 Cry、跨机、实体平台/GPU 与全进程 Lua/core_app TSan 仍未交付或未验证，长期 CryENGINE parity 继续 active。


## 补充（2026-12-11）：生产服务端到生产客户端的受控 BRPJ 组合回路

实现提交 `7b7661900861912e6099ef26fb64a12f3f33c34a`、Tasks 1–2 评审修复 `d18439fa52e8a43a67706595632912c1940c7867` 和最终 whole-branch 修复 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 取得真实生产 core_app 服务端与正式 `core_app --connect --world-replication` 生产客户端同时参与的 BRPJ Linux loopback。专用 CTest 还启动独立 `test_core_app_net_client combat-projectile-fire-only`；它是唯一开火触发端，不是接收端，也不是完整生产客户端。本节转录任务报告和 final 原始日志，本次文档同步未重跑。

生产 combat 容量从 1 改为 2，删除 scalar `runtime->connection` 及 open/close/unbind 的单连接状态。两条真实 Session 连接共享同一 `runtime->user`、弹匣、共享 kernel 的 fire/projectile id 与继承速度；request replay/FIFO/close 则按连接独立。这是“一个被动生产接收端 + 一个 fire-only 端”的受控拓扑，不是通用多人身份或不同账号/Actor 分配。基础 null/zero close guard 因真实非 combat transport 释放路径保留，不能误写为恢复单连接守卫；Session 生产库没有改动。

新增 Session 表征证明两个连接各自接受相同 request sequence、一次 pump 得到不同 projectile/fire id、关闭一个 key 不影响另一个，直接套件从 35 增至 **36/36 PASS**。launch/pump 时 health=100，damage 到后续 advance 才发生；计划中的 86 示例没有导致库改动。旧 `test_core_app_combat` 第二 open 改为成功并保留重复/第三连接拒绝，旧 `test_core_app_net_transport` 第二 session 改为 AUTHENTICATED；其它精确计数和早期拒绝保持。

fire-only 先等待生产接收端 session 的服务端 clock-offset trace 达到 `samples=4`，然后才打开并认证第二连接；之后只校验 CSNP，等待首帧后的 25 个实际 fixture frames，再用既有 `combat_aim()`/canonical BRCF/`combat_send()` 发一次。它不使用 `combat_process()`、AspectPeer 或自己的 projectile receiver，非 CSNP 流量只丢弃。评审修复加入 frame 回退拒绝（100→99）和边界接受（100→125）、空 `SERVER_TRACE` 退出 2，以及观察到 socket peer close/EOF + server stopped 之后有界 drain launcher stdin 到真实 EOF；最终报告必须含 `launcher_eof=1`。

最终事件为生产接收端 SPAWN `event_id=1 projectile=1 level=1 active=1`，BRCE SHOT/DAMAGE=2/3，RETIRE `event_id=4 projectile=1 level=1 active=0`。服务端 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2`，combat `accepted=1 rejected=0 duplicates=0 events_sent=4 send_failed=0`，`projectiles_launched=1 projectile_impacts=1 projectile_events_sent=4 projectile_send_failed=0`，其余相关错误/blocked/expired 为 0。生产接收端 `errors=0 applied=acks>0 spawned=1 retired=1 active=0 stale=0 rejected=0 overloaded=0 level=1 initializations=1 rebaselines=0`；fire-only 为 `session=2 fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`。BRCE/BRPJ 的 4/4 是两个接收者各一份的精确双份统计。

初始旧合同 focused 为 **1/3 PASS**，第二 open=false 与第二 session=CLOSING 是预期 RED；有效旧生产组合也实际得到 fire-only=1、`fire_sent=0`、welcomes=1、无 BRPJ/launch/impact。CI 选择配置先 RED 后 GREEN并变为 34 项，未在远端 macOS 执行。三项生产变异分别为 max connections 回到 1、临时恢复 scalar guard、BRPJ 只发首个接收者：前两项均使直接和真实回路 RED（3/4 failed），第三项得到 `projectile_events_sent=2`；全部 SHA-256 精确恢复并分别回到 4/4、4/4、production+Session 2/2 GREEN。

初始精确 focused 在评审修复前为 **17/17 PASS（29.28 秒）**；评审发现的 launcher EOF Important 与 frame 下溢/空路径 Minor 均先以新增检查 RED 再修复，skip-EOF 变异也 RED 并恢复。覆盖这些修复的后续回归为 **8/8 PASS（22.75 秒）**，不能与初始 17/17 合并或称为 Task 3 复跑。拒绝认证路径同样实测正常 server/receiver 退出和 `launcher_eof=1`。

新增 `CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001`，证据仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级任何旧条目。本切片不交付生产客户端 BRCF 开火、BRCE/Aspect 伤害或死亡应用、通用多人身份、远端实体/表现、位置/物理复制、预测、远端 Launch、跨机或动态 Cry parity；长期 CryENGINE parity 继续 active。

最终 whole-branch 评审无 Critical/Important；null-open、非 EOF 分类和 peer-close 措辞三个 Minor 由 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 修复，scoped 复审全部 ADDRESSED，无残余发现。null-open 先实际 SIGSEGV 再由最小 null guard 修复；非 EOF 接收失败不再冒充正常关闭，真实 EOF 的精确 fire 报告和全部弹丸计数保持。

最终代码 direct/production/remote 为 **6/6 PASS（7.17 秒）**，精确 focused 复跑为 **17/17 PASS（29.57 秒）**；旧的 17/17（29.28 秒）和 fix-only 8/8（22.75 秒）保持独立历史。fuzz-final **36/36 PASS（6.71 秒）**；ASan+UBSan/LSan **13/13 PASS（23.95 秒）**，无 sanitizer/leak 诊断。

TSan 直接 receiver/Session/replica 为 **10/10、36/36、10/10**，canonical production-client/canonical-peer 为 **1/1 PASS（0.27 秒）**。真实 production-server/production-client TSan **NOT RUN（无通过证据）**：GCC 16 和新 Clang 23.1.6 均在 server Lua `longjmp` 报 `can't find longjmp buf`、exit 66，尚未到 receiver READY；这是既有 Fedora/glibc 全进程边界，不是 BRPJ 断言失败、SKIP 或 PASS。不得宣称所有本地 sanitizer 或全进程 Lua/core_app 已通过。

默认和 Snowflake-enabled no-tests、完整普通构建与显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告；默认 no-tests 在全量后复建成功。未过滤 CTest 实测 **656 = 652 个执行 PASS + 4 个既有 SKIP + 0 FAIL（372.63 秒）**；SKIP 为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计 PASS。仓库命名/源码编码/CI 语义 **3/3 PASS（3.60 秒）**，`git diff --check` 通过。

首轮验证提交 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b` 的 crash-build/contract-compat/CTest-config **3/3 PASS（166.44 秒）**，见 `14-final-head-contract-11883279.log`。推送前远端 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a` 为本地祖先且工作区干净，fast-forward 后远端为 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b`；无强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR=`[]`，未创建 PR。macOS Snowflake 34 项仍只是选择配置。

当前执行最终状态事务：最终状态提交不包含自身 SHA，在该提交上重跑同一三项合同后才 fast-forward；最终完整 SHA 仅由最终 `ls-remote` 和交付回复记录。


## 补充（2026-12-11）：真实生产组合的两代两发 quiescent reload

实现提交 `75c9bb3291e17d5f9ef34c8768afd0cadae84320` 新增 `test_core_app_network_remote_projectile_production_reload` 与 `combat-projectile-fire-only-reload`，复用既有生产 core_app 服务端、正式 `core_app --connect --world-replication` 生产接收端和独立 fire-only 端的三进程 driver、同一 lifecycle scenario 及独立 WORK_DIR。原单发 production CTest 保留；共享 User 仍只是受控拓扑，不是通用多人身份。该提交只改测试、CTest/CI 选择，**没有生产代码修改**，也没有新 wire、公共 API 或生产 CLI。

状态机要求 quiescent-before-reload：request sequence=1 后，fire-only 先用既有接收/snapshot 路径等到 level-1 RETIRE(projectile=1)，才允许接受 level 2；若 level 2 先到则失败。RETIRE 仅作有界调度屏障，fire-only 不创建 manager/store/receiver、不调用 `projectile_process()`、不应用事件或产生 receiver stats，唯一接收证据来自生产 `core_app --connect`。进入 level 2 后从该代首个 snapshot 重新建立 `first_frame` 并等待 25 个实际 fixture frames，再发 sequence=2、等待 level-2 RETIRE，最后沿用 peer EOF → server stop → launcher EOF。两个新 kernel 代的 projectile id/BRCE transaction 均从 1 开始，与每连接 request sequence=1→2 不同。

生产 integration 实测原单发与 reload **2/2 PASS**。生产接收端事件严格为 spawn event=1/id=1/level=1/active=1 → retire event=4/active=0 → rebaseline level=2/active=0 → spawn event=5/id=1/level=2/active=1 → retire event=8/active=0。最终为 `session=1 level=2`、该次观察到 `applied=203 acks=203`、`rebased=1 need_full=0 errors=0`、spawned/retired=2/2、stale/rejected/overloaded/active=0、projectile level=2、initializations/rebaselines=1/1；203 不写成固定预期，合同仍是 applied==acks 且至少为 2。

服务端精确为 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2 accepted=2 rejected=0 duplicates=0 events_sent=8 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=2 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=8 projectile_send_failed=0`。BRCE/BRPJ 8/8 是两代各向两个接收者发送一份的双份计数。fire-only 有真实 session-2 welcome，报告为 `fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`，三进程均返回 0。

作为证据的初始 RED 暂用正常单发模式：fire-only 正常关闭且 `fire_sent=1 protocol_errors=0 launcher_eof=1`，三个进程先均返回 0；server 仅 accepted/events/launched/impacts=1/4/1/1，生产端只有 event 1/4、换代后无 event 5/8、spawned/retired=1/1，最后由新生产 receiver stats 断言判 RED。两次更早 `protocol_errors=1` 的尝试不算该证据。CI 选择也因缺新测试和旧 34 计数先 RED，改为 35 后 GREEN，但只是 macOS 配置。

四项变异均 RED、SHA-256 精确恢复并各自恢复 reload 1/1 GREEN：只跳过第二 send 得到 `fire_sent=1`、server 1/4/1/1、无 event 5/8；只删除 unbind 与换代 bind 两处 combat key reset 得到 `fire_sent=2` 但第二 RETIRE 失败、server accepted/rejected=1/1、仅一次 launch/impact（bind-only memset 校准 GREEN，不计数）；只跳过生产 projectile rebaseline 使第二代 id=1 STALE、`errors=1`、receiver REJECTED；只在 replica rebaseline 保留 `largest_projectile_id` 时 server 两发均 accepted/launch/impact，receiver 仍以 stale=1/errors=1 拒绝第二代 id=1。所有临时生产变异均已恢复，最终提交无生产差异。

Tasks 1–2 评审为 **spec compliant + quality Approved，无 findings**；Task 2 当时 focused **18/18 PASS**。新增 `CRY-NETWORK-PROJECTILE-PRODUCTION-RELOAD-001`，证据仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级旧条目。

Task 3 Step 1 的 final whole-branch 独立评审为 **Ready=Yes，zero Critical/Important/Minor**。Step 2 的精确 18 项 focused 复跑为 **18/18 PASS（28.44 秒）**，见 `build-baseline/production-reload-final/01-focused.log`；fuzz-final **36/36 PASS（6.58 秒）**，见同目录 `02-fuzz.log`。ASan+UBSan/LSan **14/14 PASS（25.13 秒）**，无 sanitizer/leak 诊断，见 `build-combat-asan/production-reload-final/02-asan-ubsan-lsan.log`。

直接 TSan receiver/Session/replica 分别为 **10/10、36/36、10/10**，canonical remote TSan CTest **1/1 PASS（0.28 秒）**；原始日志在 `build-combat-tsan/production-reload-final/`。默认与 Snowflake-enabled no-tests、完整普通构建及显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。

Task 3 Step 3 已完成。未过滤 CTest 实测 **657 total = 653 executed PASS + 4 个既有 SKIP + 0 FAIL（371.83 秒）**，见 `build-baseline/production-reload-final/07-full-ctest.log`。SKIP 为 `test_d3d12_dependency_gate` 与三个 core_app NM 能力合同 `test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计 PASS。仓库 naming/source-encoding/CI semantics **3/3 PASS（3.58 秒）**，见 `build-baseline/production-reload-final/08-repo-contracts.log`。

默认 no-tests `core_app` 在全量后复建成功（`build-baseline/production-reload-final/09-no-tests-after-full.log`），Snowflake-enabled no-tests 此前已通过。

首轮验证提交 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4` 的 crash-build/contract-compat/CTest-config **3/3 PASS（173.26 秒）**，见 `build-baseline/production-reload-final/10-final-head-contract-218d50f9.log`。推送前远端 `f8f6a823049c3f3ac4db72c84c78ab3199e3bc4f` 为本地祖先且工作区干净，fast-forward 后远端为 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4`；无强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR=`[]`，未创建 PR。

Step 6 正在执行最终状态事务：最终状态提交不包含自身 SHA，必须在该提交上重跑同一三项合同后才 fast-forward；最终完整 SHA 仅由最终 `ls-remote` 和交付回复记录。macOS 35 仅配置。生产 reload full-process TSan 因已知 Lua `longjmp` 边界为 **NOT RUN（无通过证据）**；未为制造失败而重跑，永不写作 PASS。


## 补充（2026-12-11）：真实生产组合的首发在飞换级

实现提交 `49c106b17e1ede1f2ee319d0c8bca79a13585ae1` 新增 `test_core_app_network_remote_projectile_production_inflight` 与 `combat-projectile-fire-only-inflight`，复用生产 core_app 服务端、正式 `core_app --connect --world-replication` 生产接收端和独立 fire-only 端的三进程 driver、同一 lifecycle scenario，并使用独立 WORK_DIR。两个连接继续共享同一 User，不是通用多人身份。原单发与 quiescent RELOAD 的命令、scenario、WORK_DIR、事件和统计断言均保留；INFLIGHT 与 RELOAD 互斥。提交只改测试、CTest/CI 选择，**没有生产代码修改**，也没有新 wire、公共 API 或生产 CLI。

状态机在真实 TLS/AUTH-v2、welcome、clock-offset READY 和初始 25 帧后，等到实际 level-1 CSNP 满足 `frame_id>=450` 才发送 request sequence=1，不使用固定 sleep。随后必须实际解码到 canonical BRPJ SPAWN `event_id=1 projectile=1 level=1`，才允许接受 level 2；level 2 先于该 SPAWN，或 level-1 的任何 RETIRE 先于换级，都立即失败。进入 level 2 后重新建立该代 25 帧基线，再发 sequence=2 并等待 level-2/projectile-1 RETIRE。fire-only 的 decode 只用于调度，不创建或应用 manager/store/receiver、不调用 `projectile_process()`、不输出 receiver stats；生产 `core_app --connect` 是唯一接收证据。

初始 GREEN 的生产接收端严格为 SPAWN event=1/id=1/level=1/active=1 → rebaseline level=2/active=0、无旧代 RETIRE → SPAWN event=3/id=1/level=2/active=1 → RETIRE event=6/active=0。服务端两代事件为 BRPJ SPAWN=1/3、BRCE SHOT=2/4、BRCE DAMAGE=5、BRPJ RETIRE/IMPACT=6；新 kernel 的 projectile id 与 BRCE transaction 均从 1 重启，与 request sequence=1→2 不同。生产最终为 `session=1 level=2`、该次 observed `applied=219 acks=219`、rebased=1、need_full/errors=0、spawned/retired=2/1、stale/rejected/overloaded/active=0、projectile level=2、initializations/rebaselines=1/1；219 只是观测值，合同仍是 applied==acks>=2。

服务端精确为 `accepted=2 rejected=0 duplicates=0 events_sent=6 send_failed=0`、`projectiles_launched=2 projectile_impacts=1 projectile_events_sent=6 projectile_send_failed=0`，aspect/bind/tick 与 blocked/expired/projectile errors 均为 0。BRCE/BRPJ 6/6 各来自三条对应事件向两个连接的双份发送，不是生产 receiver 重复应用。fire-only 有真实 session-2 welcome，报告精确为 `fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`；三进程均返回 0，保持 peer EOF → server `runtime_stopped` → launcher EOF，并清理 port 文件。

旧 domain/pending 在换级时清理而不补发旧代 RETIRE，生产 receiver 同时清活跃槽并重置代内 projectile 高水位、保留 event 高水位。直接 `projectile_replica_new_kernel_can_restart_projectile_ids` 将 replacement domain 容量从 2 收紧为 1，第二发仍以 projectile 1 成功 launch，直接证明同容量下旧 pending 槽已释放；加强前的直接基线也通过，因此没有借此伪造生产修复。

Qualifying 行为 RED 暂让 INFLIGHT 使用已工作的 `combat-projectile-fire-only-reload`：三进程先正常返回 0，旧行为实际为 event 1/4→rebaseline→5/8、spawned/retired=2/2，server accepted/events/launched/impacts/BRPJ=2/8/2/2/8，最终由 INFLIGHT receiver stats 断言 RED。更早一次暂存 attempt 虽完成两发，却观察到 fire-only receive failure；其根因当时未确立（后续证据见文末），未用作 qualifying RED，未修改代码掩盖，也不声称已修复。CI 合同另因 workflow 缺新测试和 36 计数先 RED，更新 35→36 后 GREEN；macOS Snowflake 36 项仅为选择配置。

四项独立生产变异均实际 RED、精确恢复并重跑 GREEN：清活跃槽 memset 删除使直接 active 检查与生产 active=0 失败；旧代 unbind/clear 额外发 canonical RETIRE 使 event=3 在第二发前被拒绝；保留代内 projectile 高水位使第二代 id=1 STALE、stale/errors=1/1；删除 transport 两处 combat key reset 使第二请求 rejected、第二 RETIRE 失败。所有变异均以 SHA-256 核对恢复，最终生产文件无 diff。Tasks 1–2 的 integration/direct 为 **4/4 PASS**、最终精确 focused 为 **19/19 PASS**，任务级评审为 **spec compliant + quality Approved，无 findings**；这些不是 Task 3 复跑。

新增 `CRY-NETWORK-PROJECTILE-INFLIGHT-RELOAD-001`，证据仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级旧条目。

Task 3 Step 1 final whole-branch 独立评审为 **Ready=Yes，zero Critical/Important/Minor**。Step 2 精确 19 项 focused 复跑 **19/19 PASS（28.61 秒）**，见 `build-baseline/inflight-final/01-focused.log`；fuzz-final **36/36 PASS（6.60 秒）**，见 `build-baseline/inflight-final/02-fuzz.log`。ASan+UBSan/LSan **15/15 PASS（24.71 秒）**，无 sanitizer/leak 诊断，见 `build-combat-asan/inflight-final/02-asan-ubsan-lsan.log`。直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**，canonical remote TSan **1/1 PASS（0.28 秒）**，原始日志在 `build-combat-tsan/inflight-final/`。

默认和 Snowflake-enabled no-tests、完整普通构建及显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。Step 3 首轮完整 **658** 项实际 **3 FAIL**；修正后的复跑以最终记录为准。**658 = 654 PASS + 4 个既有 SKIP + 0 FAIL** 仍为 projection，不是实测完成结果，SKIP 不计 PASS。仓库合同、文档 commits、最终 HEAD 合同和远端交付均为 **PENDING**，Steps 3–6 未完成。macOS Snowflake 36 项仅为选择配置。

生产 INFLIGHT full-process TSan 因已知 Lua `longjmp` 边界保持 **NOT RUN（无通过证据）**，未为制造失败而重跑，绝不写成 PASS。该 INFLIGHT 切片当时未交付通用取消协议、自动重连、通用多人身份、生产客户端 BRCF/BRCE/Aspect/伤害/死亡、远端实体/表现、位置/物理复制、预测、远端 Launch、动态 Cry、跨机和实体平台/GPU；其中正式生产客户端的窄 BRCE 接收缺口已由下文后续切片收窄，其余历史边界不被回溯改写，长期 CryENGINE parity 继续 active。


## 追加：网络生产组合门禁修正（2026-12-11）

首轮完整 658 项为 **3 FAIL**，第二轮为 **1 FAIL**；没有把串行重试当作通过。随后定位并修正测试客户端的停止后 `ECONNRESET` 分类、预测旧 90-tick 终点竞态、同 tick 等待匹配指纹，以及旧 tick 的实际保留前驱/fresh-World 前提。真实 RST、错误指纹和旧 revision 仍按边界拒绝；没有生产源码或 Snowflake 改动。错误的容量/FULL-retry 方案已撤回。

修正后并行压力 **60/60 轮 PASS（114.52 秒）**，focused **19/19 PASS（24.60 秒）**，fuzz **36/36 PASS（6.55 秒）**，ASan+UBSan/LSan **16/16 PASS（26.58 秒）**。最新 scoped 独立评审 **Ready=Yes，零 Critical/Important/Minor**。完整日志与 RED/撤回证据见 `docs/superpowers/specs/2026-12-11-core-app-projectile-inflight-reload-design.md` 末节及 `docs/design/client_prediction.md` §12。最终未过滤全量实测 **658 = 654 PASS + 4 个既有 SKIP + 0 FAIL（377.02 秒）**（`20-full-final-code.log`），修正提交为 `d6f96c74eceff505a466939f5fb1e6e3637578fa`；首轮文档提交与最终 HEAD 合同 **3/3 PASS（185.70 秒）**；fast-forward 远端为 `1523f33649054c2918113fad1d56277909e44304`，Actions **NOT RUN**、PR=`[]`，最终状态事务见状态页；生产 INFLIGHT full-process TSan 继续 NOT RUN。

## 补充（2026-12-11）：正式生产客户端的 BRCE 权威战斗镜像

Task 1 `22131d34289b30d6014192ca03441c33416de4c0`、Task 2 `723444ce1497fd3fa152c9ae75bd7f183cb35d10` 及评审修复 `64ff9290f68243310d740c35061bb6fa8f3a34b1` 只关闭“正式 `core_app --connect` 完全不接收 BRCE”的窄缺口。`CoreAppRemoteClient` 以值拥有 `CoreAppRemoteCombatMirror`，在固定 handle `{1,1}`/`{2,1}` 导出的 User/Chaser 持久网络 id 上消费 canonical SHOT/DAMAGE/DEATH/REVIVE；公开只读 state 查询和尾部十一项 stats 直接反映已提交观察结果。SHOT 不写健康，DAMAGE 不自行产生死亡边沿，DEATH/REVIVE 遵循权威事务前提；最新完全相同事件只增加 duplicate，不重复业务 trace 或状态迁移。

BRCE 必须先有 welcome session 和非零 CSNP，outer version/canonical decode、身份、level、event 高水位及状态准入失败均不提交业务镜像。更高 CSNP 在 World/projectile rebaseline 后清当前 combat 健康有效性，再写 `health_valid=0` 并提交新 accepted level；计数和跨代 event 高水位保留。trace 写失败属于 post-commit FAILED，保留已提交健康且不增加协议错误。客户端不裁决伤害、不调用权威复活，也不创建本地权威 combat kernel。

Task 1 直接测试从桩行为 **1/10 PASS（9 FAIL）** 转为 **10/10 PASS**；Task 2 旧生产 canonical 与真实单发回路均先因缺 BRCE trace/stats 而 RED。五项定向变异分别覆盖 dispatch 不 apply、换代保留 valid、删除最新事件幂等、DEATH 接受 already-dead、DAMAGE transaction `<=`→`<`，全部实际 RED、SHA-256 精确恢复并 GREEN。第一次 combined 的 8/10 只暴露 reload/inflight 新代 transaction oracle 错写为 2；真实值为 1，仅修正四个夹具字符串后定向 2/2 GREEN，没有改生产行为。最终 Task 2 focused **10/10 PASS（5.67 秒）**，见 `build-baseline/task-2-evidence/final-green.log`；评审修复后的 canonical+auth **2/2 PASS（5.73 秒）** 是独立运行，见 `fix-round1-tests.log`。Task 1 原始文件在 `build-baseline/remote-combat-task1-*`，Task 2 RED、夹具和五项变异证据在 `build-baseline/task-2-evidence/`。

canonical test peer→正式生产 CLI 实际顺序为 SHOT=1、DAMAGE=2/health=93、相同 DAMAGE 重放、致死 DAMAGE=3、DEATH=4、REVIVE=5、level 2 换代、DAMAGE=6/health=93，最终 shots/damage/death/revive/duplicates/highwater=`1/3/1/1/1/6`。真实生产服务端→正式生产客户端证据分开：单发 shots/damage/highwater=`1/1/3`，reload=`2/2/7`，inflight=`2/1/5`；三者最终均为 target=4294967298、新代 health=93、dead=0、valid=1，death/revive/duplicates=0。**DEATH/REVIVE 只有直接和 canonical-peer 证据，不是真实生产服务端证据。**

新增独立 parity 条目 `CRY-NETWORK-REMOTE-COMBAT-001`，证据分开限定为 **source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback** 与 **real core_app production-server/production-client Linux loopback**，不回溯升级旧条目。BRCF、生产战斗 Aspect、通用身份、远端 Actor 实体/资源/动画/布娃娃/音频/死亡表现和动态 Cry 继续开放。macOS Snowflake **37** 仅为选择配置；最终评审及 Task 3 final-code 门禁见下文实测记录，验证提交的最终 HEAD 合同由 Task 3 report 记录。首轮 Step 5 已普通 fast-forward 至 `201271a53977d30eab8b2783689c8d4ec8f166d8`，post-push `ls-remote` 一致；CI NOT RUN（无 Actions 行，不是 PASS），PR=`[]` 且未创建。最终状态提交不预写自身 SHA，须在最新 HEAD 重跑三项合同后再由 controller fast-forward；该后续交付 PENDING，长期精确 CryENGINE parity 继续 active。


### BRCE 切片的最终评审与本地门禁（2026-12-11）

最终 scoped 复审（agent-787）确认三项评审发现全部 **ADDRESSED**、无新破坏，deferred Minor 已由真实生产 CLI/组件负例、无业务 trace 断言和 decode-guard RED/恢复 GREEN 解决，零未关闭 Critical/Important/Minor。最终代码 HEAD 为 `750b1d321b810f8b89e9162b847fc1eb33055986`；这不是远端交付收据。

新鲜证据位于 `build-baseline/task3-final-20261211-163524/`、`build-combat-asan/task3-final-20261211-163524/`、`build-combat-tsan/task3-final-20261211-163524/`：focused **10/10（5.60 秒）**、全部 fuzz **36/36（6.64 秒）**、ASan+UBSan/LSan **19/19（26.75 秒）**；直接 TSan mirror/projectile Session/combat Session/replica 为 **10/10、10/10、36/36、10/10**，canonical remote-combat TSan **1/1（1.06 秒）**，均无 sanitizer/leak/race 诊断。生产三进程 full-process Lua/core_app TSan 保持 NOT RUN。

两种 no-tests、完整普通构建和全部显式 fuzz targets 均通过。首轮未过滤 660 项为 **655 PASS + 4 SKIP + 1 FAIL（377.74 秒）**，唯一失败来自规格“受限角色称谓”触发中性命名合同；只改为“角色生命”，覆盖合同 1/1 GREEN 后，完整复跑为 **660 total = 656 执行 PASS + 4 个既有 SKIP + 0 FAIL（378.59 秒）**。SKIP 为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计 PASS。全量后 no-tests 与 naming/source-encoding/CI semantics **3/3（3.54 秒）**通过。详见规格 §11 和 Task 3 report 的逐命令记录。

验证文档提交和最终 HEAD 三项合同的完整 SHA/输出只在实际产生后写入 Task 3 report。首轮 Step 5 已到 `201271a53977d30eab8b2783689c8d4ec8f166d8` 并经 `ls-remote` 确认，CI NOT RUN、PR=`[]`；Step 6 最终状态 HEAD 不预写自身 SHA 或声称已推送，其合同和后续 fast-forward 由实际执行决定。上述结果不关闭完整武器/生产客户端或长期 CryENGINE parity。


## 补充（2026-12-11）：正式生产客户端的 combat Aspect 与 BRCE 收敛

Task 1 `48ab8edd3238e59a2e372012d25f7c250ee88d02`、容量计划校正 `8108073ec288a4415a1c780f3818253a5d020123`、Task 2 `796b1ece81a9766d018857b5e706c43281c88059` 和评审修复 `b0db0936b4d6aad5eb7cd7d9643bedcd66f418ce` 只关闭正式 `core_app --connect` 的当前 combat Aspect 接收/收敛缺口。Aspect 仍只是第二条只读权威观察通道，不授予客户端伤害、死亡或复活权力，也不覆盖 BRCE 镜像。

独立 `CoreAppRemoteAspectReceiver` 拥有 manager、receive-only session/bridge 和固定 8-schema store。store 使用 **3 slots / 2 logical objects**，保留 index 0 并 adopt User `{1,1}`、Chaser `{2,1}`；Aspect 7=I32 health、8=U32 flags，其它 schema 与生产端一致。首片 base 必须等于该 schema hash；CSNP 前输入和 schema mismatch 拒绝，World-only 不分配。真实 envelope 经本地认证适配和 manager 进入 bridge，逐条 drain；只有目标 **record epoch** 前进才更新投影，不能把本地 value revision 当作网络记录顺序。

收敛要求当前 BRCE 健康和 Aspect 均有效、target/health 相同、flags 只有 bit0 且与 dead 一致、两个 sequence 非零并且 **Aspect observed sequence > 最新 BRCE DAMAGE/DEATH/REVIVE sequence**。SHOT/duplicate 不推进 BRCE 健康顺序；未知 flags 和暂时 mismatch 只令 converged=0，不是协议错误。只统计 false→true 边沿。更高 CSNP 清当前健康/flags/valid、BRCE health sequence 和 converged，但保留 bridge/store 高水位、record/observed 诊断与累计统计；不重开或 rebaseline Aspect bridge。销毁顺序为 manager→session→store，并先于 projectile/World/TLS/socket。

Task 1 的合法 epoch baseline 和合法收敛分别取得行为 RED，最终直接 **13/13、8/8 PASS**，focused **6/6（0.02 秒）**。夹具修正包括三槽容量、正确 include/指针/DTO、wire buffer 隔离和 borrowed packet 生命周期。Task 2 的旧 canonical/真实单发均因无 Aspect 投影 RED；故意 health=92 mismatch 的独立精确列表和实际 valid rebaseline trace 是夹具修正，不是削弱断言。五项变异分别覆盖 dispatch、严格 epoch、严格 sequence、invalidate 和 rejected-packet delta，全部 RED、SHA-256 恢复并 GREEN。

Task 2 评审另以真实 CSNP send OVERLOAD、真实 CSNP encode failure 和第二 session welcome 三个用例证明旧 transport-wide one-pump skip 可在恢复时发 pre-CSNP BRFG、或抑制既有 peer，RED 为 **167 passed / 3 failed / 170 total**。`b0db0936` 改为 per-slot `aspect_initial_csnp_sent[]`，只在真实 CSNP encode+send OK 后置位；修复后 transport **1/1（7.22 秒）**，完整 focused 集合 **15/15（24.56 秒）**。Task 2 实现后的较早集合为 **12/12（5.61 秒）**，两次运行不合并。

新增 **`CRY-NETWORK-REMOTE-COMBAT-ASPECT-001`**，不回溯升级 `CRY-NETWORK-REMOTE-COMBAT-001` 或任何旧条目。直接证据不是 socket 证据；canonical peer→生产 CLI 的 DEATH/REVIVE 不是生产服务端 DEATH/REVIVE；真实生产服务端/生产客户端 single/reload/inflight 分别取得 Aspect applied/drained=`2920/2920`、`2900/2900`、`2910/2910`，epoch=`2828/2810/2819`，Aspect/BRCE sequence=`6535>552`、`6551>2183`、`6515>2190`，最终均 health=93/flags=0/valid=1/converged=1。fire-only 只作有界 trace 屏障。

以上是首版快照的 Tasks 1–2 focused 证据；后续 whole-branch 最终评审、fresh 门禁及原 deferred Minor 的关闭见末节。macOS Snowflake **39** 仅配置，生产三进程 full-process Lua/core_app TSan **NOT RUN**。生产 BRCF、通用 Aspect schema/身份、远端 Actor 表现和动态 Cry 继续开放，CI/远端交付 PENDING，长期精确 CryENGINE parity 保持 active。


### combat Aspect 切片的最终评审与 fresh 门禁（2026-12-11）

最终修复 `b7fe43812181f6bca0ae60ad797724b4335a5222` 将仅 peer INVALID/REJECTED 计入协议错误，本地 OOM/FAILED 原样传播；真实 `PlatformThread` 非 owner 查询覆盖 record-epoch getter。agent-793 scoped 复审将本地误分类和非 owner 覆盖均标为 **ADDRESSED**，无新破坏，原 deferred Minor 关闭。两个 host fault 用例只是真实 TLS 组件 driver 的一次性本地结果注入，不是实际 allocator exhaustion 或生产 CLI 注入；非 owner 覆盖为直接 PASS，不伪造 RED。

最终代码 fresh 实测：focused **15/15（24.58 秒）**、全部 fuzz **36/36（6.55 秒）**、两种 no-tests 构建通过；ASan+UBSan/LSan **22/22（26.49 秒）**，直接 TSan **8/8、13/13、12/12、10/10、36/36、10/10**，canonical remote-combat-Aspect TSan **1/1（0.54 秒）**，无 sanitizer 诊断。完整普通/29 个 fuzz target 构建通过。首轮全量 **662 = 657 PASS + 4 SKIP + 1 FAIL（373.20 秒）** 只含规格中性命名失败；单行文档修正并取得覆盖 GREEN 后，复跑 **662 = 658 PASS + 4 SKIP + 0 FAIL（370.31 秒）**。全量后 no-tests 和仓库合同 **3/3（3.56 秒）**通过。逐命令与原始日志见规格 §11 和 Task 3 report。

验证文档提交及每个精确 HEAD 的三项合同由 Task 3 report 记录；若文档 HEAD 改变则重跑。首轮 Step 5 推送与 CI/PR 实际收据见末节；Step 6 最终状态提交须 fresh 合同并由 controller 最终推送，此前仍 PENDING。macOS Snowflake **39** 仅配置，生产 full-process Lua/core_app TSan NOT RUN。生产 BRCF、通用身份/schema、远端 Actor 表现、动态 Cry 和长期 CryENGINE parity 继续开放。


### combat Aspect 首轮 Step 5 交付与 Step 6 本地状态（2026-12-11）

首轮远端实际从 `9cf0398b407e5418d73554e0d36a35edfffa915f` 普通 fast-forward 到 `00ec0ebfcde816ac0d4825e2215abbb95d17f969`；post-push `ls-remote origin refs/heads/cryengine-behavior-parity` 精确一致。Actions 查询无行，CI **NOT RUN**，不是 PASS；PR=`[]`，未创建。没有强推或 master 合并，Step 5 已完成，但功能证据等级不变。

本次 Step 6 本地状态提交只记录上述已完成首轮推送，不包含自身 SHA，也不声称自身已推送。其精确 HEAD 必须重新通过 crash-build/contract-compat/CTest-config，再由 controller 普通 fast-forward 并以 `ls-remote` 核对；最终 SHA 仅由 controller 的最终远端输出/回复给出。Step 6 在 controller 最终推送前保持 PENDING，避免自引用递归。

这不改变本地结果注入不是 allocator exhaustion/CLI 注入、canonical DEATH/REVIVE 不是生产服务端证据、macOS 39 仅配置和生产 full-process Lua/core_app TSan NOT RUN 的边界；长期缺口继续开放。


## 补充（2026-12-11）：真实生产组合的 projectile 致死回路

实现提交 `7f6afba85ec39f1ea0db8ef33ea0f3d0328d8199` 和三项评审合同修复 `83ea4b7062f03fbaa078856948a32cb71c9c3317` 新增唯一 `test_core_app_network_remote_projectile_production_lethal` 与 `combat-projectile-fire-only-lethal`。Task 1 和合同修复已独立 scoped 评审清洁；Task 2 当前 BASE 为后者。永久提交只改测试/CTest/CI 选择，不改权威生产行为、wire/id/registry、生产 CLI、Snowflake pin 或源 scenario。

LETHAL 在同一 level 对 sequence/projectile id 1..16 逐发发送 canonical BRCF 并等待匹配 IMPACT RETIRE。第 15 发后、第 16 发前的 30 秒有界完整行 trace 屏障要求 DAMAGE 59、DEATH 60、RETIRE 61 以及目标 Aspect health=-5/flags=1/valid=1/converged=1，且 Aspect observed sequence 严格晚于 BRCE health sequence；内外读取循环均受共同 deadline 约束。fire-only 不创建或应用 receiver，只作调度。

最终真实顺序为 **DAMAGE 59 → DEATH 60 → RETIRE 61 → SPAWN 62 → SHOT 63 → RETIRE 64**，DEATH 后没有新 DAMAGE/DEATH。生产端 shots/damage/death/revive=`16/15/1/0`，spawned/retired/active=`16/16/0`，health=-5、dead=1，Aspect health=-5/flags=1，converged=1。BRCE-only highwater 是 **63**；共享 Session 编号/ projectile RETIRE **64** 单独断言，不能写成 BRCE 64。

真实收敛是 **14 个普通 DAMAGE 边沿 + 1 个 coalesced 致死 DAMAGE/DEATH 对边沿 = 15**。共享 validator 精确要求 14 个 pre-59 边沿、15 个总边沿、致死对之间无目标 Aspect/true 收敛及之后的严格有序致死边沿；两个 validator-only 负副本分别验证插入中间 Aspect、移动 pre-59 边沿而保持总数都会被拒绝。派生 scenario 另有 exactly-once 插入、长度/位置/移除后原文逐字节恢复验证，以及重复插入点和预存 key-up 两个 pre-launch 负夹具。

三项独立变异均构建成功后取得实际 lethal RED，再反向 Edit、SHA-256 精确恢复并 GREEN：漏 DEATH 得 death=0、BRCE dead=0/Aspect flags=1/converged=0 和有界屏障失败；允许死亡目标扣血使 server events_sent=66，生产 receiver 对 already-dead DAMAGE REJECTED，未观察到客户端 health=-12 提交；循环停在 15 得 fire/shots/highwater=15/15/60，缺 62/63/64，后续 receiver SIGPIPE 仅为次级症状。最终 focused **5/5 PASS（0.56 秒）** 覆盖 lethal、原 single/reload/inflight 和 CI 配置；verbose lethal **1/1 PASS（0.27 秒）**。

新增 **`CRY-NETWORK-PROJECTILE-PRODUCTION-LETHAL-001`**，证据仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级旧条目。canonical REVIVE 与本项无关；生产 BRCF、生产 REVIVE、通用身份、远端实体/表现、动态 Cry、跨机和实体平台仍未交付。该段为前半快照边界；clean whole-branch/scoped 评审与 fresh 本地门禁见末节，精确 HEAD 合同见 Task 2 report。Step 6 和 CI/远端交付仍 PENDING；macOS **40** 仅配置，生产 full-process Lua/core_app TSan NOT RUN。详细命令和原始日志见 Task 2 report 的 `build-baseline/projectile-lethal-task2-*` 引用。


### LETHAL 最终评审与 fresh 门禁（2026-12-11）

whole-branch 评审未发现实现侧缺陷；agent-797 对计划 TSan 修复给出 **ADDRESSED、无新破坏**，零开放发现。代码 HEAD `157ad49079d7179105e33bb7a9e086dc9cc4faa2` 上实测：focused **22/22（38.10 秒）**、fuzz-label **36/36（6.86 秒）**、ASan+UBSan+LSan **21/21（50.82 秒，构建 11.74 秒）**、direct/component TSan 七项合计 **99/99（构建 10.04 秒）**，均无 sanitizer/leak/race 诊断。

两种 no-tests 分别 **4.67/5.26 秒**，完整普通构建 **4.66 秒**，29 个 fuzz targets 构建 **3.99 秒**。未过滤 CTest 为 **663 = 659 PASS + 4 SKIP + 0 FAIL（375.63 秒）**；SKIP 是 D3D12 dependency gate 和三个既有 NM 合同，不计 PASS。全量后 no-tests **0.20 秒**，仓库合同 **3/3（3.75 秒）**。

证据位于 `build-baseline/projectile-lethal-final-20261211-230516/`、`build-combat-asan/projectile-lethal-final-20261211-230516/`、`build-combat-tsan/projectile-lethal-final-20261211-230516/`。Step 5 已完成：验证提交 `526a5b04dc74c4b912501edb50eaedfb9097b533` 的三项合同 **3/3 PASS（168.93 秒）**。首轮交付已将 `origin/cryengine-behavior-parity` 从 `f5ca92f34c992f43bf010e435b9a385fce24f280` 普通 fast-forward 到该 SHA，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**，PR=`[]` 且未创建，无强推或 master 合并。本次最终状态提交不包含自身 SHA、不声称已推送；其精确 HEAD 须 fresh 三项合同，再由 controller fast-forward，最终 SHA 由 controller 的 `ls-remote`/最终回复给出，Step 6 在此之前 PENDING。production-lethal TSan CTest 和所有 full three-process Lua/core_app TSan 未运行，继续 NOT RUN。63/15、14+coalesced-1、拓扑和全部非目标不变。

## 补充（2026-12-12）：正式客户端输入驱动的开火请求

`fire` 动作（默认 `mouse_button 300` 与 `pad_button 5`）现在由离线 simulation 和远端客户端共用 `core_app_actions` 默认表与 `BreakKernelActionMap` 求值。远端客户端只把按下边沿转成 BRCF 开火意图：它不调用 `break_kernel_weapon_fire()`/`break_kernel_combat_fire()`，不持有武器状态、ammo 或冷却，也不创建权威 kernel。武器是否接受请求、命中、伤害、死亡和 BRCE 事件完全由服务端 `BreakCombatSession` 决定。

请求的 origin 是 CSNP 中 User 位置加 0.25 眼高，direction 指向 Chaser 同高位置，`max_distance` 为距离加 1。这是当前受控拓扑的固定瞄准，不是相机/准星、真实 muzzle 或通用目标选择。本切片生产回路走 projectile 路径；hitscan 与 projectile 起点后续已先后改由服务端结算（core_app 注册回调时），见文末两节补充，`max_distance` 仍来自客户端。

真实生产两进程回路实测一发 SHOT→DAMAGE（health 93），server accepted=1、projectiles_launched/impacts=1/1，客户端 fire edges/sent/acks=1/1/1。生产 fixture 在 tick 120 开火，以避开 tick ≈185 之后 User 下坠导致的弹道 blocked。自动/半自动节奏、reload/ammo 输入和预测不交付。Task 6 fresh 门禁通过，验证提交 `d20f6febe51f061e8213e017da60b96390a032cb` 已首轮 fast-forward 推送（自 `1b8a23f34fb6887be9f406f5f65ba9fda235c2bf`，`ls-remote` 一致）；CI NOT RUN（Actions 无行），PR=`[]`；最终状态提交不含自身 SHA，须重跑三项合同后由主代理 fast-forward，此前 PENDING。详见 `CRY-NETWORK-REMOTE-INPUT-FIRE-001`。

## 补充（2026-12-12）：hitscan 起点由服务端结算

注册 `shooter_origin` 回调后，`BreakCombatSession` 的 hitscan 分支以服务端起点结算。core_app 的起点为权威 User 位置加 `CORE_APP_COMBAT_EYE_HEIGHT`（0.25，与客户端瞄准约定一致），方向指向客户端声称命中点 `origin + normalize(direction) * max_distance`，长度为两点距离。客户端把 origin 挪到目标旁或墙后，都不能改变服务端射线的起点和遮挡判定。回调失败、输出非 finite、方向退化、声称点非 finite 或与服务端起点重合时拒绝：不扣弹、不发事件、不标记 replay。起点偏差大小不作为拒绝条件，这与 Cry `NetShoot` 一致。

仍由客户端提供的部分：`max_distance`（服务端射程上限是保留缺口）。本节交付时 projectile 发射 origin/direction 也来自客户端；Cry 普通子弹（CBullet，对应 Break projectile）走 `SvRequestShoot`→`NetShoot`，从服务端 `NetGetFiringPos` 发射，该缺口已由下一节在注册回调时收窄。Cry 的 hitscan 与子弹同走 `NetShoot` 弹丸路径，Break hitscan 只对齐“服务端起点 + 指向声称命中点”的方向；Cry 的 hit 是客户端 `GetProbableHit` 命中点，弹丸会飞过它，Break 把射线截断在声称点 `origin + dir * max_distance` 是 Break 自身限制。不交付散布、`weaponPosition`/武器 helper、准星辅助或回溯起点。证据见 `cryengine_parity.md` 的 `CRY-NETWORK-HITSCAN-SERVER-ORIGIN-001`。Task 4 fresh 门禁（代码 HEAD `4b07f149`）：未过滤 674 = 670 PASS + 4 SKIP + 0 FAIL，fuzz 36/36，ASan+UBSan/LSan 36/36，origin_tamper ASan 重复 10/10、普通树 0/20 失败，TSan 直接 153/153；生产 full-process Lua/core_app TSan NOT RUN；macOS 50 仅配置。首轮交付已将 `origin/cryengine-behavior-parity` 从 `2b10771de8ff2b38e31f9bba0cd6bdb454d553cc` 普通 fast-forward 到验证提交 `c898552b68c699fcc51e0f698f527768caeaf908`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。验证提交精确 HEAD 三项合同 **3/3 PASS（173.20 秒）**。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。

## 补充（2026-12-12）：projectile 发射起点由服务端结算

注册 `shooter_origin` 回调后，projectile 分支与 hitscan 共用同一 helper：弹丸从服务端起点（User 位置 + `CORE_APP_COMBAT_EYE_HEIGHT`）发射，方向指向客户端声称命中点；速度、继承速度、寿命不变，飞行不在声称点截断（仅此一点与 Cry `NetShootEx` 的 `Launch(pos, dir, vel)` 一致；继承速度使用射手完整速度，未按开火方向点积缩放，见保留缺口）。BRPJ SPAWN 的初始位置与方向为服务端值。拒绝条件与 hitscan 相同，拒绝发生在占用 pending、继承速度和发射之前，不扣弹、不发事件、不标记 replay。未注册回调时行为不变。

保留缺口：射程上限、散布、准星辅助、`weaponPosition`/helper/动画枪口、回溯起点、继承速度按 `max(0, dot(v̂, dir))` 缩放（Cry `GetFiringVelocity`，`Single.cpp:2020-2055`）；Cry serverSpawn 弹药（Rocket、ExplosiveGrenade 等）经 `SvRequestShootEx` 沿用客户端参数，Break 尚无对应弹药类型。证据见 `cryengine_parity.md` 的 `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001`（source-derived + Session unit + 测试客户端/真实 core_app 服务端两进程 Linux loopback）。生产 fire-only/remote fire 路径不检查起点，只靠既有数值回归。Task 4 fresh 门禁（代码 HEAD `34b91b38`）：未过滤 **675 = 671 PASS + 4 SKIP + 0 FAIL**、fuzz 36/36、ASan+UBSan/LSan 37/37（projectile_origin_tamper 与 origin_tamper ASan 各 10/10）、TSan 直接 157/157、普通树 projectile_origin_tamper 0/20 失败。既有 `test_core_app_network_remote_projectile_production_lethal` 偶发失败（基线 `576b8392` 8/120、HEAD 3/190；第 16 发 RETIRE 为 BLOCKED 而非 IMPACT）不是本切片引入，留待下一切片修复。首轮交付已将 `origin/cryengine-behavior-parity` 从 `576b839200a8df83eda17a9066988a53b456755f` 普通 fast-forward 到验证提交 `7a80023bf262f56e8e41f0ad01a1a7b833fdceee`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。验证提交精确 HEAD 三项合同 **3/3 PASS（179.01 秒）**。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。

## 补充（2026-12-12）：projectile 继承速度按开火方向缩放

projectile Session 现在只继承射手速度在开火方向上的分量，`v * max(0, dot(normalize(v), dir))`，速度平方不超过 0.01 时为零，与 Cry `CSingle::GetFiringVelocity` 一致；回调输出非 finite 时在发射前拒绝。上文“继承速度按开火方向点积缩放”的保留缺口由此关闭。射手速度仍是 core_app 相邻 tick 的 User 位置差。证据见 `docs/design/cryengine_parity.md` 的 `CRY-NETWORK-PROJECTILE-INHERITED-VELOCITY-001`。

## 补充（2026-12-12）：射程上限不是 Cry parity 缺口

Cry 服务端 `SvRequestShoot`/`NetShoot` 不校验声称命中点距离，`WEAPON_HIT_RANGE`（2000）只用于客户端探测，子弹射程由速度和寿命决定。上文列出的“射程上限”缺口因此不属于 Cry 行为对齐；如需服务端上限，应作为 Break 自身加固另行设计。详见 `docs/design/cryengine_parity.md` 的“服务端射程上限不是 Cry 行为”一节。

## 补充（2026-12-12）：武器散布

`BreakKernelWeaponDesc` 新增可选散布参数，kernel 维护每个 Actor 当前武器的散布状态并提供 `CSingle::ApplySpread` 同式旋转；`BreakCombatSession` 在服务端方向确定后、继承速度之前施加散布，随机数来自 `spread_seed` 种子的确定性流。参数全为 0 时行为与之前逐位相同。core_app 尚未启用散布，也未每帧推进散布状态。证据与边界见 `docs/design/cryengine_parity.md` 的 `CRY-ACTION-WEAPON-SPREAD-001`。

## 补充（2026-12-13）：散布空中倍率

后续切片已让 core_app 启用散布（`--combat-weapon-spread`）并每 tick 推进。本次新增 `BreakKernelWeaponDesc.spread_jump_m` 与 `break_kernel_weapon_spread_in_air`：射手离地至少 0.05 s 时散布乘该倍率，对应 `CSingle::GetSpread` 的 `inAir` 分支。Session 经可选 `shooter_in_air` 回调取得离地时间，core_app 由 `CoreAppSimulation` 累计并以 1.5 的倍率启用。姿态（蹲伏/卧倒）、零重力、载具与角速度项仍未实现。证据见 `docs/design/cryengine_parity.md` 的“后续：散布空中倍率”。

## 补充（2026-12-16）：散布完整输入与载具状态已接线

上节末尾的未实现清单已被后续提交部分关闭：`BreakCombatSessionConfig.shooter_spread_state` 将可信角速度、姿态、载具与零重力输入交给 `break_kernel_weapon_spread_full`，hitscan 与 projectile 共用；core_app 启用散布时已注册该回调，`CoreAppCombatBinding.user_in_vehicle` 随绑定/重绑更新，因此载具内不会误用空中倍率。core_app 的蹲伏/卧倒散布输入已由 2026-12-16 后续切片接入；完整姿态状态机、独立角速度和零重力输入仍未提供，后两项继续固定为 0、否。库层公式已经实现，不能写成库也未实现。

证据：`test_break_combat_session` 的 `spread_state_callback_feeds_rotation_and_stance` 与 `test_core_app_combat` 的 `runtime_spread_state_reports_bound_vehicle_seat`。真实两进程回路在该时点未让 User 上车开火；载具内端到端射击及其底盘自遮挡修复已由 2026-12-16 后续切片验收，见文末补充。详细数值与变异记录见 `docs/design/cryengine_parity.md` 的散布完整输入和 core_app 载具状态两节。


## 补充（2026-12-16）：载具乘员弹丸不再被自身底盘阻挡

`CoreAppCombatBinding` 尾部新增服务器拥有的 `vehicle_body`，生产绑定传入 `level->vehicle.chassis`。当且仅当 `user_in_vehicle` 且句柄有效并可解析时，combat scene 在当前射线中同时忽略射手代理和该底盘，历史世界遮挡记录也排除同一代际句柄。其他车辆、墙体和 Actor 不变；改为未乘座后，底盘恢复阻挡。原有单忽略物理 API 保持为双忽略查询的包装，BRPJ/BRCE、弹药、伤害和 Snowflake 代码均未改变。

组件回归 `runtime_projectile_from_seated_user_ignores_only_linked_vehicle` 连续验证三种情况：座位内命中并伤害 Chaser（health 93、impact 1、blocked 0）；另一堵墙仍阻挡且不追加伤害；改为未乘座后底盘再次阻挡。最终 launched/impacts/blocked=3/1/2。第三发前已 park 第二发的墙，避免把旧墙误判为下车后的底盘阻挡；另有历史遮挡、回收槽代际和重新链接回归。新字段使实现前编译 RED；真实两进程在实现前得到 accepted/SPAWN 但 `projectile_blocked=1`、无伤害。

永久 `test_core_app_network_remote_input_fire_vehicle` 使用生产服务端和正式生产客户端，tick 40 上车、tick 60 开火，要求 seated、SHOT→DAMAGE health 93→RETIRE 及 `projectile_impacts=1 projectile_blocked=0`。普通组件 31/31、物理 92/92、既有 remote fire/spread/jump 3/3；Snowflake+ASan+UBSan 组件 31/31、真实回路 1/1。屏蔽 linked handle 的变异使组件和真实回路均 RED，恢复后 GREEN。CI Snowflake 选择由 58 增至 59。该切片只修复固定拓扑中的自遮挡，不交付通用枪口、载具武器、多乘员或动态 CryENGINE 对照。


## 补充（2026-12-16）：crouch/prone 散布输入接入

共享 ActionMap 新增 `crouch`/`prone`，本地默认键 `c`/`z`，可按名字重绑定。`core_app_simulation_intent` 每帧计算 stance：prone 优先，其次 crouch，否则站立。`CoreAppCombatBinding.user_stance` 经 combat runtime 传给既有 `break_kernel_weapon_spread_full`；初次绑定和同 level 重绑都会更新。启用 SCAR 时同时补齐参考默认 rotation 0.35、crouch 0.85、prone 0.75、zeroG 1.0，空中、载具和零重力优先级仍由原公式决定。

动作测试覆盖默认键与 named rebind；runtime 覆盖 crouch 0.85、prone 0.75、站立 1.0 及重绑更新。永久 `test_core_app_network_remote_input_fire_crouch` 让服务端从 tick 1 按住 c，tick 60 开火，独立脚本按 0.85 校验 seeded spread，health 93、impact 1/blocked 0。普通动作 4/4、input bindings 13/13、combat 32/32、既有 fire/spread/jump/vehicle 4/4；Snowflake+ASan+UBSan 同样通过。恒站立变异使组件和真实回路都 RED，恢复后 GREEN。CI Snowflake 选择由 59 增至 60。

这是姿态输入到散布，不是完整姿态状态机、胶囊、动画或移动速度改造。独立角速度和零重力仍无 core_app 输入，动态 Cry 与原生 Windows/macOS 未运行。


## 补充（2026-12-16）：非正 recoil 最大值的散布重置

参考 `CSingle::UpdateRecoil` 在 `m_recoilparams.max.x` 和 `.y` 都不大于 0 时，于更新末尾调用 `ResetRecoil()`，将散布恢复为 `spread_min`（`Single.cpp:2691-2693,2742-2765`）。`BreakKernelWeaponDesc` 尾部新增 `recoil_max_x`、`recoil_max_y`、`has_recoil_max`。显式启用时两项必须有限，负值和零合法；两项均非正时，在既有攻击、衰减和 `CLAMP` 计算之后把结果改为 `spread_min`，成功更新仍清除 fired。任一项大于 0 则保留旧计算，不新增视角后座力。

`has_recoil_max == false` 是兼容模式：不读取两个最大值，旧零初始化描述的行为不变。仓库原有位置初始化列表只追加零值和 `false`。参考 SCAR 的 recoil max 为 30/0；本轮 core_app 描述符仍为零初始化且 `has_recoil_max == false`，经兼容路径保持生产散布不变，并非已经接入运行时正 max 分支。没有新增 BRCF/BRCE/BRPJ 字段、Session 回调、Snowflake 改动或生产场景。

TDD：缺少三个字段时先编译 RED；仅声明字段并补齐旧初始化后，新重置用例实际得到 2.18、期望 1.5，非有限最大值也错误地被接受。实现后 `test_break_kernel_weapons` **26/26**、Session **57/57**、core_app combat **32/32**、projectile **33/33**、kernel combat **11/11**。覆盖 `(0,0)`、单轴负值、反向 min/max、两种正最大值、旧配置与两种非有限最大值；临时去掉末尾重置后新用例 RED，恢复后 GREEN。独立复审后补验 flag-false 搭配 NaN/Inf 仍定义成功且保持 2.3，以及非法更新时间保留非最小 spread 和 fired；两项错误实现的临时变异均 RED，恢复后普通与 sanitizer 仍为 26/26。Snowflake+ASan+UBSan/LSan 下 kernel **26/26**、Session **57/57**、core_app combat **32/32**，无诊断；既有 kernel 与 spread/jump/crouch/vehicle 真实回路 CTest **5/5**。

这只是非正 recoil 最大值控制的散布重置，不交付 recoil attack/decay 状态、视角偏移、方向 hints/randomness、双持、AI 例外或按需 fire-mode 更新。Cry 的角速度项读取 `pe_status_dynamics.w`；Break 的 `CharacterController` 没有物理朝向/角速度，World 19/20 是客户端视角 yaw/pitch，不能用其差分或鼠标增量冒充角色角速度。因此 core_app 独立角速度输入仍未交付，动态 Cry、跨机和原生 Windows/macOS 也未运行。


## 补充（2026-12-17）：生产远端按视角开火

`CoreAppRemoteInput.build_request` 不再把快照 Chaser 自动设为目标。BRCF 方向改为本地 `view_yaw/view_pitch`：Y-up、yaw 0 朝 +Z，`x=sin(yaw)*cos(pitch)`、`y=sin(pitch)`、`z=cos(yaw)*cos(pitch)`；`max_distance` 改为参考 `WEAPON_HIT_RANGE` 的 2000。快照仍校验固定 User/Chaser 身份、呈现代际和有限位置，但不再决定瞄准；位置重合不拒绝独立视角。服务端起点、散布、弹药、命中和伤害仍由服务端裁决，协议布局未改。

`test_core_app_remote_input` 新增视角用例，合计 **26/26**：初始空 snapshot 后输入 `(1,1)`，得到 yaw/pitch 均为 `-0.14985`，方向逐分量匹配公式，范围 2000。默认范围旧断言也由 5 改为 2000。真实生产共享场景在 tick 55 输入 72°、tick 60 开火；jump 加 -19°，载具加 -7°。服务端前 30 tick 前进，之后释放旧方向再交替移动，保持速度和墙后瞄准线；crouch 从 tick 1、jump 从 tick 60。

普通和 Snowflake+ASan+UBSan 的全部 remote-input/peer CTest 均 **13/13**。真实 spread 检查读取 `network_projectile_launch tick` 计算速度和空中状态，同时检查眼位，避免往返位置重复。临时恢复 `normalize(chaser-user_eye)` 时组件和真实方向校验均 RED，恢复后 GREEN。`test_core_app_remote_peer` 的旧 5 m 夹具断言同步为 2000。没有自动瞄准回退、通用目标系统、动态 Cry 或跨机/原生 Windows/macOS 验收。


### 独立复审修正（2026-12-17）

换代诊断在 bind/unbind 时静默记录当前代际与累计 launch count，只有同代际内计数实际增加才追加 `network_projectile_launch`；不再把换代本身误报成新发射。`combat_projectile_launch_trace_is_incremental_across_levels` 使用与生产一致的新 World/Kernel 和真实网络消息序号，验证旧发射不在解绑或第二代重放，第二代首发恰好新增一次；普通与 ASan+UBSan 的 `test_core_app_net_transport` 均为 **175/175**。测试专用序号注入位于 `BREAK_NET_TESTING`，不改变 Snowflake 或生产协议。

载具的 `occupied=1` 断言改为读取服务端实际 launch tick，而非把客户端 tick-60 输入误当服务端发射 tick；本轮一次实测为 tick 88。生产服务端轮询调整为 2 ms，使认证与首个可应用快照先于 tick-55 视角输入，首个快照前跳过输入的规则及全部命中、姿态断言保持不变。普通与 Snowflake+ASan+UBSan 的 remote-input/peer 仍各为 **13/13**。设计/计划中 `(1,1)` 的 pitch 符号同步更正为 `-0.14985`。


## 补充（2026-12-17）：正式生产客户端的 REVIVE 验收

新增 `test_core_app_network_remote_input_revive`，把已有生产服务端 `--combat-auto-revive` 与正式 `core_app --connect` 客户端接入同一 TLS/AUTH-v2 两进程回路，不再只用独立 `test_core_app_net_client` 或 canonical peer 证明复活。生产代码、Snowflake 和 wire 未改。客户端 tick 55 输入 72°，tick 60 与 80 分别产生 8 和 7 个独立开火边沿；每批不超过 Session 的 8 项有界队列，不表示支持自动武器节奏。

结果为 15 次 SHOT、15 次 DAMAGE、唯一 DEATH 和同代 REVIVE。DAMAGE transaction 1..15 的健康依次为 93、86、79、72、65、58、51、44、37、30、23、16、9、2、-5；DEATH transaction 15，REVIVE transaction 16、health 100、weapon 0。最终 combat mirror high-water 62，包含共享 BRCE/BRPJ 事件空间，服务端则精确 `accepted=15 rejected=0 events_sent=32 projectile_events_sent=30`，两套计数不能混淆。15 个 BRCF 均获 ACK，15 个弹丸均 spawn/retire，最终 health 100、dead 0、Aspect flags 0 且收敛，未换代或二次死亡。

检查器比较死亡前最后 World 快照和复活后首个 World 快照，要求至少相隔 150 tick；精确的 `>150` 边界仍由直接 combat 测试负责，不用墙钟代替。最初同批 15 发被有界队列拒绝 6 发，改为 8+7 后通过；共享事件高水位由实际 event id 核对为 62，不是 BRCE 条数 32。临时禁用自动复活得到 `combat_revive_events=0` 的预期 RED，恢复后普通 focused **15/15**。补齐 `test_core_app_net_client` 等所有选中目标的构建后，普通及 Snowflake+ASan+UBSan 相关测试均 **15/15**。此前旧 sanitizer 客户端造成的失败记录已由独立复审纠正，不再视为当前缺陷。CI Snowflake 选择由 60 增至 61，仅为配置。

这里只关闭正式客户端 REVIVE 的端到端验收缺口。退出载具、朝向、重生点选择、自动武器、远端表现和动态 Cry 仍未交付，跨机与原生 Windows/macOS 未运行。


## 补充（2026-12-17）：按 fire-mode 请求调度散布更新

`core_app_combat_tick` 不再每个 tick 无条件衰减散布。新增 `break_kernel_weapon_spread_update_if_required(kernel, entity, frame_seconds, &updated)`：接受的权威开火设置 pending 请求，零冷却只执行一次后续更新；同一装备周期内，首次调度后冷却可继续驱动每 tick 至多一次更新，`now_tick == next_fire_tick` 就绪后停止。合法空闲返回 `BREAK_KERNEL_OK` 且 `updated=false`，不是 tick 错误。

原 `break_kernel_weapon_spread_update` 保持显式单步原语，行为不变，也不修改调度历史。清装备/销毁会清 pending 和调度历史；换枪虽保留既有冷却字段，却不会重新启动调度。没有新 descriptor、wire、Snowflake 或自动开火行为。

TDD 先缺 API 编译 RED，再验证零冷却 2.18 后不再空闲衰减到 2.06、三 tick 冷却依次 2.18/2.06/1.94、同 tick 去重、换枪、非法输入和非 owner。生产旧调用在第二 idle tick 实得 2.26，新的期望为一次更新后的 2.28，第三 tick 也保持不变；切换调用后普通及 Snowflake+ASan+UBSan 均为 kernel **27/27**、core_app combat **32/32**、Session **57/57**、remote-input/revive **14/14**，无 sanitizer/leak 报告。换枪后冷却重新激活的初版实现曾被新用例判红，已按同一装备周期规则修复。

这里只调度既有 spread 更新，不实现自动武器、后座视角、hints/randomness、双持或全部 CSingle timers。旧文“宿主每帧推进”的限制由此关闭，但动态 Cry 与跨机验收仍未取得。


### 独立复审修正：生产武器时钟与冷却到期（2026-12-17）

独立 agent-853 发现生产从未推进 `now_tick`，导致第二次及后续射击的调度被旧 `last_spread_update_tick` 吞掉。新增 `runtime_weapon_clock_advances_for_each_accepted_shot`，在 hitscan 和 projectile 两种真实 runtime 配置中连续执行三次请求，修复前第二发后与 3.0 相差 0.72；现每个 combat tick 在 pump 前调用一次 `break_kernel_weapon_tick`，第二发后钳制到 3.0，第三发从该状态继续裁决。

冷却另按 `Single.cpp` 的 entry-positive `m_next_shot` 和 `keepUpdating` 语义补齐：活动中、到期、最后一更三个阶段，冷却到期和随后一次更新都执行，而不是在 `now_tick == next_fire_tick` 提前停止。kernel 新用例还覆盖同 tick 多发只更新一次、下一发推迟到下一 tick、非法/失效/非 owner 调用保持 pending，以及显式单步不污染调度历史。普通及 Snowflake+ASan+UBSan 的结果更新为 kernel **29/29**、combat **33/33**、Session **57/57**、remote-input/revive **14/14**。此前单次和首次调度通过不能覆盖上述缺陷，不能用旧全量结果替代修复后的全量门禁。


## 补充（2026-12-17）：连续两发的生产散布验收

新增 `test_core_app_network_remote_input_fire_sequence`，在正式生产服务端/客户端和 seed 394 下产生 tick 60/80 两次独立点击，要求两个不同的权威发射 tick。第一发使用 `1.5 + 1.5 * speed`，第二发使用首次发后更新的 `2.28 + 1.5 * speed`，idle 不再继续衰减。两发 health 93→86，无死亡，两个请求均 ACK、两个弹丸均退休；服务端 accepted/events_sent=2/4，projectile_events_sent=4，最终 combat mirror high-water 为 7（最后 RETIRE 为共享 event 8）。

`test_core_app_remote_fire_spread.py --sequence` 分别解析两发 BRCF、launch tick、眼位、速度和 SPAWN。随机流严格按 splitmix64 高 24 位，第一组偏移约 0.118484/0.040987，第二组约 0.068312/-0.013362，逐发验证种子旋转和 `v * max(0,dot(v̂,dir))` 继承速度，没有自动瞄准或协议修改。

普通和 Snowflake+ASan+UBSan 均为 kernel **29/29**、combat **33/33**、Session **57/57**、remote-input/revive **15/15**，CI 选择由 61 增至 62。连续恢复每 tick 衰减的变异只产生相邻 tick 的一步差异，未超过 0.02° 容差；该局限已明确记录，idle 边界由直接组件用例保证。完全跳过一次发后更新则实际得到第二发偏差 0.636899°、期望 0.691193°，按预期 RED，恢复后 GREEN。这里没有新增自动开火，只关闭真实连续两发验收缺口。


### 复审修正：连续发射的身份、顺序和 signed rotation（2026-12-17）

独立 agent-854 指出原检查只验证聚合计数与偏差角，无法发现事件关联错误或交换随机偏移。现要求精确八事件序列：SPAWN 1、SHOT 1、DAMAGE 1/93、RETIRE 1、SPAWN 2、SHOT 2、DAMAGE 2/86、RETIRE 2，event id 1..8，geometry id 1/5。第二发 SHOT 保留合法的历史 health 93，而不是误写成 0。

`BreakCombatSessionStats` 尾部新增 `last_projectile_id`，仅在成功发射时更新。单发 tick 追加 `network_projectile_launch_shot tick=N projectile=M transaction=M`，原累计 launch 记录与线上协议不变。检查器直接据此绑定发射 tick、弹丸和事务，并要求两个 launch tick 之间至少有一个 idle tick。

方向断言独立实现参考 Z-up 基变换、`SetRotationVDir`、有序 rx/rz 欧拉偏移和 `SetRotationXYZ` 第一列，逐分量要求 1e-5，不再只比较角度大小。真实 trace 的退休 event id、SHOT 事务交换、rx/rz 交换和相邻 launch 变异均被拒绝。普通及 sanitizer 的 Session **57/57**、net transport **175/175**、remote-input/revive **15/15** 均通过。该新增内容仅为可观测诊断与验收，不改变武器或网络行为。


## 补充（2026-12-17）：乘座刚体角速度接入散布

`runtime_user_spread_state` 现在在有效 `scene->shooter_vehicle` 上读取真实 `RigidBody.angular_velocity`，供既有 `BreakCombatSpreadState` 和 `break_kernel_weapon_spread_full` 使用，不再对所有乘座场景恒报零向量。无有效链接句柄时保持零，任一角速度分量非有限则返回 `BREAK_KERNEL_INVALID`。没有视角差分、四元数估算、客户端字段或新协议。

这对应参考 `pe_status_dynamics.w` 的物理来源，但只覆盖乘座刚体，不宣称独立角色身体朝向模型。离座后即使底盘继续旋转，回调也恢复零值；既有载具自遮挡与命中行为不变。

新 `runtime_spread_state_uses_linked_vehicle_angular_velocity` 先因零向量得到 0.25 分量差而 RED，再验证 `(0.25,-0.5,1.0)` 全分量、0.35 旋转系数、NaN 拒绝及离座归零。普通及 Snowflake+ASan+UBSan 均为 combat **34/34**、Session **57/57**、remote-input/revive **15/15**，无 sanitizer/leak 报告。全角色物理角速度、动态 Cry 和跨机/原生平台仍未交付或未运行。


## 补充（2026-12-17）：远端开火使用 SHOT ACK 背压

REVIVE 的 tick-60 八发加 tick-80 七发曾暴露有界 Session 队列的真实溢出：高负载下第二批到达时，首批八发只有两发已 dequeue，队列还剩六发，仅有两个空位，于是七发中两发入队、五发拒绝。最终服务端 `accepted=10 rejected=5`，客户端 15 个请求只有 10 个 SHOT ACK 并留下五个 pending；目标 health 30，没有后续死亡/复活。把输入简单写成 8+7 并不能替代发送侧背压。

提交 `58b01ad2462d02f5222e3d3c256bc7ccaef3c770` 将服务端私有容量宏替换为 wire 头中的共享 `BREAK_COMBAT_FIRE_QUEUE_CAPACITY=8`，队列容量、入队和其他拒绝原因不变。正式客户端在每次 prepare 前只统计 `sent && !acknowledged`，到 8 就返回 OK、全零 request 和 `ready=false`，暂不选择 unsent 槽；`remote_pump_input` 停止新发送，精确 SHOT ACK 到达后再继续。服务端 pump 在 SHOT emit 前已经推进 head、减少 count，因此 SHOT ACK 证明对应队列槽已释放，客户端以 8 个 sent-unacknowledged 为上限可避免这种容量溢出。

`fire_pending` 仍是所有未 ACK 本地边沿（含 unsent）的总数，不参与背压计数。直接回归的 15 边沿在八个已发送后暂停，ACK sequence 1 后允许 sequence 9，统计为 `edges=15 sent=9 acks=1 pending=14`；没有输入丢弃、伪造拒绝或通用 rejected-shot retry。BRCF/BRCE payload、协议版本、消息 id 与 Snowflake wire 均未改变，服务端武器、弹药、命中和伤害规则也未改变。

Task 1 直接证据为 RED **26/1**（`ASSERT_FALSE(ready)`）及 GREEN remote-input **27/27**、Session **57/57**、生产 revive **1/1**。本步相关 CTest **16/16**、生产 revive 连续 **20/20**；Snowflake+ASan+UBSan/LSan 的 remote-input **27/27**、Session **57/57**、revive **1/1**，无 sanitizer/leak 诊断。本步证据不包括完整 CTest、最终合同、远端交付或动态 Cry 验证。


## 补充（2026-12-17）：连续开火 fixture 保持近距运动几何

完整 `-j16` 曾出现两发都 accepted 并成功 launch、随后都 EXPIRED 且没有 DAMAGE 的 sequence 失败；客户端 2/2 SHOT ACK、pending=0，孤立运行可通过，因此不是八项请求队列溢出，也不是武器拒绝。成功轨迹 launch tick 为 **76/123**，User z≈2.5；失败轨迹 `fire_view_waits` 从 62 增至 309。旧 fixture 在 tick 120 后持续 W，导致 User 在延迟发射前离开近距区域，服务端眼位到客户端声称点的连线合法 miss；没有据此修改生产瞄准或散布。

真实 trace 的边界为：tick 31–120 y≈0、z=2.465/2.55；**tick 121 y=-8.38190317e-09、z=2.63500094**；tick 300 y=-1.17199063、z=17.8500252；tick 396 y=-37.7053299、z=26.0099373。sequence validator 对 tick **31–1500** 逐项要求真实 User 记录、`abs(y)<=0.001` 和 `2.4<=z<=2.6`。旧 fixture 在两发既有检查可通过的情况下仍确定性 RED 于 tick 121/z=2.63500094。复审 Minor 修复 `cc80cd0d` 使用 `not abs(y)<=0.001` 拒绝 NaN/Inf；一次性旧谓词探针 `old_envelope_rejects_nan=False`（exit 1），新谓词为 `new_envelope_rejects_nan=True`（exit 0），sequence 随后 **1/1 PASS**。命中、signed spread、继承速度、launch 和事件顺序断言均保留。

最终共享服务端 scenario 保留原 214 行前缀（末尾为 `120 key s 0`、`120 key w 1`），tick **121–1500** 按奇数 `w=0,s=1`、偶数 `w=1,s=0` 交替，末尾为 **`1501 quit`**，精确 **2975 行**。持续非零速度继续覆盖 `speed_m`，同时保持近距几何。中间 2973 行版本四场景仅 3/4，sequence 报 `fixture missing User tick 1500`；仅改 quit=1501 后又报 tick 1500 z=2.38000083 越界。quit 先于 `app_tick_level`，所以最终必须加入 tick-1500 的偶数输入并在 1501 退出。Task 1 最终 sequence **1/1**、fire/spread/revive/sequence **4/4**、相关选择 **16/16**。

本步 sequence 精确重复 **20/20 PASS（50.04 秒）**；Snowflake+ASan+UBSan 四场景 **4/4 PASS（CTest 2.85 秒）**，启用 leak detection 与 UBSan halt，无诊断。生产 C/C++、武器/瞄准/散布公式、协议、Snowflake、客户端 scenario 和资产均未改变，只有 validator、服务端 fixture 与文档变更。该结果不表示所有发射时序问题已解决；本步未执行完整 CTest、最终合同或远端交付。


## 补充（2026-12-20）：连续两发夹具的第二发边沿移至 tick 90

`test_core_app_network_remote_input_fire_sequence` 的客户端夹具 `engine/tests/data/core_app_remote_fire_sequence.scenario` 只移动了第二发边沿：tick 80 的按下与松开改为 tick 90。tick 55 的视角输入、tick 60 的第一发边沿和 tick 400 的 quit 不变。

没有放宽任何断言，也没有改动生产代码：检查器 `engine/tests/test_core_app_remote_fire_spread.py`、它的 driver、共享服务端 scenario、bindings 和 CMake 注册都相同。测试仍要求两个不同的权威发射 tick 且二者之间至少有一个 idle tick、八事件顺序、seeded 散布值和继承速度。

Task 1 的执行证据：注册测试顺序运行 **60/60** 通过；三个并行 worker 的 **36/36** 通过，并且这 36 次里两个请求的 `view_tick` 都不相同（最小间隔 9 tick）；共享同一服务端 scenario 的四个测试 **4/4** 通过；注册测试数保持 684。

旧间隔失败的原因：客户端只把 scenario 事件应用到已呈现的快照帧为止，连接早期的帧很稀疏，20 tick 的间隔下两个边沿有时被应用在同一帧里。这些运行中服务端在同一 tick 或相邻 tick 发射了两个弹丸，共享的 event id 交错，检查器拒绝该次运行。这些运行里的生产行为是正确的。

残余风险：如果 tick 60 之后的第一帧在 tick 90 或更晚才到达，两个边沿仍可能合并；Task 1 的 36 次与任务前的 60 次候选测量中都没有出现。这样的运行会在检查器里显式失败，不会被静默接受。

本切片只改一个测试夹具。切片级独立评审已完成：whole-slice 评审返回 Ready to merge: Yes，无 Critical/Important，六项 Minor，其中三项文档问题已修复，修复波经 scoped 复审逐项核验。完整门禁在包含本切片的 `6864fd19` 上通过：未过滤 CTest 为 **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（503.94 秒，`-j3`）**，四项 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，随后三项仓库合同 **3/3 PASS（56.04 秒）**。本段改变了文档 HEAD；推送前在该 HEAD 上再运行一次完整门禁，其结果不在仓库内回写。远端交付尚未执行。


## 补充（2026-12-23）：远端 Actor 的 Area/Flow 背包归属

CryENGINE v3.1.2 `CItem::PickUp` 以 `pickerId` 找 Actor 并调用其背包 `AddItem`（`Game/GameDll/Item.cpp:1403-1407,1555`）。Break 内置关卡的对应小切片现由 `55d49a12` 交付：远端 trigger enter 经 targeted Flow post 复用同一事件图与 delay，物品 1 只进入该远端 Actor 的 kernel 背包；旧 generation 的未执行事件在离开/换 session 时取消。没有客户端物品数量字段或客户端裁决入口。

确定性 replay 要求 slot 0 `34→65`、slot 1 `47→78`，slot 2 在 60 发起事件、80 换 session 时取消一项且两代都不获得物品；真实 Snowflake 生产客户端最终让服务端产生一条 `level_user_item count=1`，本地 `event=item` 为 0。八项 focused 与四项 CI/命名/配置/编码合同通过，普通 post、禁用触发、跳过取消和本地效果串线的变异均判红。

本段只证明背包归属、延迟、取消与真实网络服务端结果。完整 `CItem::PickUp`、武器/附件选择、物品实体移除/respawn、拾取音效/RMI、客户端背包复制/渲染/存档未交付；sanitizer、完整 CTest 和远端工作流结果不在本段预写。

## 补充（2026-12-24）：散布调度历史的独立有效标志

`last_spread_update_tick` 不再以 `UINT32_MAX` 兼任“从未调度”哨兵，因为该值也是合法 tick。`BreakKernelActor.last_spread_update_tick_valid` 单独表示历史是否存在，清装备/武器时置 false，成功调度后置 true，仅“历史有效且同 tick”才跳过。时钟到达 `UINT32_MAX` 后首次开火仍会执行一次散布更新并清 pending，同 tick 第二次不重复。`test_break_kernel_weapons` **30/30**；只把哨兵改成 `now_tick-1` 的候选修复会留下同类缺陷，未采用。

## 补充（2026-12-25）：极端有限速度的散布中间值

速度和角速度的模长乘以散布系数保留原单精度快速路径；当平方和或乘积溢出、非零向量的平方和低于 `FLT_MIN`（含次正规数和零）、或非零输入的乘积下溢为零时，改用 double 计算中间值。角速度项在 double 下先钳制到 `[0,3]` 再转回 f32，避免无限值提前钳成 3。基础散布、姿态倍率、最终 f32 有限性检查和失败时不写输出的语义不变。

`test_break_kernel_weapons` 新增四种独立配置：`1e30` 线速度/角速度分别配 `1e-30` 系数，以及 `3e-23` 线速度配 `1e30` 系数、角速度配 `3e22` 系数。前两者都应得到 2.5 度而不是查询失败或错误钳到上限；后两者以 double 直接从浮点输入计算参考值，覆盖次正规平方和仍产生非零但明显偏差乘积的边界。修复后内部用例为 **31/31**。

## 补充（2026-12-25）：生产 RELOAD 的几何与退出稳定性

复审发现原 lifecycle 的持续前进会让首发离开有效地形，换级后又可能让射线穿过 `DynamicWall`。RELOAD 独立夹具复用现有近距 `core_app_remote_fire_view_server.scenario`，在 tick 500 插入换级，501–530 重复连续前进以重新建立近距区域。两发前等待实际快照中 User 位于 `z=2.4..2.6` 且目标位于 `z>2`，不再把合法遮挡误当成网络或命中回归。两代命中、伤害、退休、事件编号和最终统计断言均保持，原 lifecycle 与其它模式不改。

关闭时，adapter 先完成当前输出，写缓冲为空后执行写方向 `shutdown`，随后设置 close；stop 在 driver 退出后、后端连接句柄销毁前为有效连接兜底写关闭。这样生产接收端在服务端销毁连接对象前能够收到确定的 TCP EOF，并避免与关闭回调或 fd 复用并发。主仓库实现的 RELOAD 连续 **100/100 PASS**，Snowflake 源码和 pin 未改；不据此宣称所有负载下的间歇故障永久消失。


## 补充（2026-12-26）：服务端武器射程上限

Task 1 `1fda992f5af83762741addde73a1cb0f45698e56` 在 `BreakKernelWeaponDesc` 的 `has_recoil_max` 之后追加 `max_distance`，并新增 `break_kernel_weapon_max_distance()` 只读查询。注册时拒绝负数、NaN 和 Inf，失败保持原注册与输出不变；非 owner 查询返回 `REJECTED`。旧字段的位置均不变，既有位置聚合只追加尾部 `0.0f`。**0 仅是旧配置和旧夹具的无限射程兼容值，不是生产 core_app 的默认值。**

Task 2 `735603c0808ec964996fe4e2fe2c42849d33ef4a` 让 Session 在 hitscan/projectile 分支前按当前已装备武器收窄本地请求，并把 core_app 的 User/Chaser 武器都显式配置为 **2000.0f**。客户端较小值保持原值，不反向放大；较大值被封顶，不作为协议错误拒绝，既有 ammo、SHOT 和 replay 流程不变。kernel combat 在 hit provider 前再次独立封顶，因此直接 kernel 宿主也有相同上界。BRCF/BRCE/BRPJ 字节、版本、消息 ID 和 Snowflake 均未改变。

有 server-origin 时，Session 先用收窄后的距离重建声称点，再计算服务端方向；hitscan 还对重建后的几何长度封顶。方向回归使用客户端 origin `(100,0,0)`、服务端 origin `(0,0,0)`、权威上限 5 和原始请求 1000，要求方向对应收窄后的 claimed `(100,0,5)`，因此只依赖 kernel 最终长度封顶的实现不能通过该测试。无 origin 的 100→5、2→2 与 kernel 的 `{5,100,5}`、`{5,2,2}`、`{0,100,100}` 分别覆盖大值、小值和旧兼容。

Projectile 只使用收窄后的请求重建服务端瞄准方向；实际飞行仍由既有服务端 **speed/lifetime** 权威控制，既有 speed_scale 和继承速度路径不变。测试以 speed=10、lifetime=0.001、权威上限 5 验证真实 BRPJ SPAWN 方向，并在 advance 0.5 后要求 EXPIRED、无 DAMAGE、目标健康不变。**没有新增 max_distance 到 lifetime 的换算，也没有交付逐武器 projectile 飞行距离。**通用 BRCF 相机/真实 muzzle、完整 BRCF parity、共享 live World、跨 World 持久化、QNX、`#326` 和完整 CryENGINE parity 继续开放。

Task 1 缺字段/查询的编译 RED、Task 2 的 Session **57 PASS + 2 FAIL / 59** 与 core_app **34 PASS + 1 FAIL / 35** 行为 RED 均已实测。最终内部计数为 kernel weapons **32/32**、kernel combat **12/12**、Session **59/59**、core_app combat **35/35**；指定八项组合 **8/8 PASS（24.04 秒）**，CTest 注册保持 **732**。禁用 kernel 封顶、删除注册校验、跳过 Session 收窄及把 core_app 配置改回 0 的变异均按预期 RED，精确恢复后 GREEN。Task 3 完整门禁与 clean 结果见 `.superpowers/sdd/2026-12-26-combat-server-range/task-3-report.md`。

## 补充（2026-12-26）：Projectile 服务端实际射程

前节“逐武器 projectile 飞行距离未交付”只描述前一切片时点。Task 1 `a05c689d9fae97d73616110ee192cea6acba169d` 现在在 `.c` 文件的私有 `ProjectileSlot` 中保存 `max_distance` 与 `distance_traveled`；成功开火后从实际 `shot.fire.weapon_id` 对应的注册武器描述符复制上限并清零累计。`BreakKernelProjectileLaunch`、`BreakKernelProjectileView`、公共函数签名、公共聚合、BRCF/BRCE/BRPJ wire、消息 ID、registry、Snowflake 和 core_app CLI 均未改变，新增 CTest 为 **0**。

advance 先执行既有 deadline 检查，再由包含继承速度的 `view.velocity * dt` 计算 raw delta、方向和段长。有限射程下，`remaining = max_distance - distance_traveled`；raw length 大于或等于 remaining 时，同时把 provider 的 raycast 长度和 candidate 位移收窄到 remaining。provider 调用前不修改 slot；provider、有效伤害计算或权威伤害应用失败都不提交 position 或累计距离。完成顺序保持为 **deadline → 边界内 IMPACT/伤害 → 边界内 BLOCKED → MISS 提交 candidate/实际段长 → 射程 EXPIRED**。边界 MISS 只计一次 expired、释放一次 slot 并回调一次 EXPIRED，不计 advanced；恰好位于边界的 target 或阻挡仍优先完成。

`max_distance=0` 完整保留旧配置的无限射程兼容；speed、speed_scale、lifetime、damage drop、继承速度和确定性顺序不变。Task 1 三组新用例在旧实现上为 **33 PASS + 3 FAIL / 36**，实现后 projectile **36/36**；不收窄段长、每 tick 清零累计、provider 前提前到期三种变异均 RED，精确恢复后 GREEN。Task 2 `59f714051e8e9d840666a37bd2da26dc2e6abbdb` 只增加真实 Session 覆盖：speed=10、lifetime=100、权威射程 0.05、客户端请求 1000、dt=0.5 时 raw length=5，provider 实际只看到 0.05，随后 RETIRE_EXPIRED、无 DAMAGE、仅 SHOT、active=0；既有 lifetime=0.001 用例继续区分寿命到期。最终 Session **60/60**、core_app combat **35/35**，七项组合首轮及变异恢复后分别 **7/7（26.57/23.73 秒）**，CTest 注册 **732**。

本项只让既有服务端武器上限约束匀速点弹丸的累计实际段长，不新增重力、阻力、穿透、反弹或客户端预测等弹道模型，也不表示完整 BRCF parity 或完整 CryENGINE parity。共享 live World、跨 World 持久化、QNX、`#326` 和跨机/实体平台验收继续开放。Task 3 的实际 sanitizer、完整门禁、archive 与 clean 收据见 `.superpowers/sdd/2026-12-26-projectile-server-range/task-3-report.md`。

## 补充（2026-12-27）：core_app 固定零冷却武器的显式自动开火

Task 1 原始功能提交 `3ce681bc` 与最终修复 HEAD `5a68bb5c` 交付内部 `core_app_remote_input_set_automatic_fire`，默认 **off**。`core_app_actions_fire_down` 通过既有 `BreakKernelActionMap` 的 `CORE_APP_ACTION_FIRE.down` 更新 held；自动开关切换期间的 press/release 也刷新 held。自动模式把物理按下留到 `core_app_remote_input_accept_snapshot` 的全部同快照事件应用后提交：每个新接受快照最多一个 slot，physical edge 优先且只计一次；没有 edge 时，只有 held 且未 quit 才追加一个 repeat。release 或 quit 不生成新 repeat，stale/重复 snapshot 不调度。

edge 与 repeat 复用既有 `RemoteFireSlot`、FIFO sequence、prepare/mark_sent、sent-unacknowledged 上限、SHOT ACK、prefix compaction 和 pending/done。repeat 遇本地 slot 满是非致命 backpressure，不覆盖旧请求，后续快照有空位再试；physical edge 仍保留 OVERLOAD。Task 1 实现者最终直接测试 **36/36**，三项原始调度变异及两项跨开关 held 回归均先 RED 后恢复 GREEN。

Task 2 `5ae7bb32` 增加 `--auto-fire`，只对正式 `core_app --connect` 且提供输入 scenario 的路径有效；缺 connect 或 scenario 均为 exit 2。生产 fixture 保留 tick 55 瞄准、tick 400 quit，只设 tick 60 press、tick 65 release；实际接受 tick 60–64 快照，生成 **edge=1 + repeat=4**。真实动态 World、固定零冷却 hitscan 服务端与正式 remote 的 auto 组精确为 **5 SHOT/5 DAMAGE、sent=ACK=5、pending=0、backpressure=0**，默认 off 对照为 **1 SHOT/1 DAMAGE、edge=1、repeat=0、sent=ACK=1**。服务端零冷却、ammo、伤害和 BRCF/BRCE/BRPJ 不变。

动态 World 的 presented tick 与最新 core snapshot 对齐后才 prepare/send，因此已排队 slot 可以在 release 后发送；同一 presented-view 批次可包含多个 slot 并共享 `view_tick`，跨批只能向前且不得回退。release 的停止含义是没有新 repeat，不是丢弃已排队请求。Task 2 实现者 focused **5/5 PASS**、CTest 注册 **733**；主会话交接前另复跑 focused **5/5** 和总数 **733**。

Task 3 实测：ASan+UBSan+LSan 的注册 CTest 选择器为 **1/1 PASS**，另有 driver 三项直接自检通过，均无 sanitizer/leak 诊断；brief 同时列出的 `test_core_app_remote_driver` 只有 executable、没有 `add_test`，不能记成 CTest 2/2。纯库 TSan **1/1 PASS**。默认全部目标与 **30** 个显式 fuzz targets 构建成功；完整 **733 = 729 PASS + 4 既有 SKIP + 0 FAIL**，独立 fuzz **37/37**，七项合同 **7/7**。本轮真实 auto/default 仍为 **5/1**，auto 五个 send 同批 `view_tick=75`、sequence=1..5。详细命令与偏差见本切片 Task 3 report。

这里只交付当前固定零冷却配置的显式自动重复。通用非零冷却自动武器、武器模式协商、可靠拒绝回执、新 hold wire、完整 ActionMap activation/修饰键、真实 muzzle、共享 live World、QNX、`#326` 和完整 CryENGINE parity 继续开放。

## 补充（2026-12-27）：载具进入视角门与武器/BRCF 边界

`ff666dd2` 与 `f5f9dbbf` 只把当前权威视角用于远端 level user 的载具进入。Cry 参考是 `CInteractor` 的 `"p"` 查询和严格 `dotToItem > bestDotResult`，不是武器射线；Break 保留原 3 m 水平 reach，以 `character.position + (0,0.25,0)` 到 chassis 中心的归一化三维方向与权威 view direction 做严格 **dot > 0.8**。client-view 已启用但快照无效、applied intent 缺失或方向非法时 fail-closed；未启用时 legacy 仍只受原 reach 约束。exit、local enter 和驾驶不变。

旧 7/8 字段录像继续按零 view 回放，新 12 字段录像以三个 u32 记录 f32 bits；视角和 interact 属于同一服务端应用 tick，replay 不重查网络。该门不改变 BRCF 方向、开火、ammo、命中、伤害、projectile、BRCE/BRPJ 或 Snowflake，也不实现完整 Interactor、AABB/fallback、物理遮挡 LOS 或通用目标优先级。离线 tick 60 由实际 dot -0.332 的 +X 修正为 dot 约 0.913 的 +Z，正式 remote 首次鼠标为 0.1；进入/下车与 replay 断言均未放宽。

## 补充（2026-12-29）：弹丸射程数值边界与零射程服务端瞄准

`ProjectileSlot.distance_traveled` 改为私有 `f64`，避免有限射程下 `f32` 累计在 2^24 后加 1 停滞。公共回归固定 `max_distance=16777218`、方向 `(1,1,0)`、同值 speed 和 origin `(-11863284,-11863284,0)`：首段仍精确累计 `16777216`，之后两个 `dt=2^-24` 小段各计 1；第二个小段恰好到达上限，只产生一次 EXPIRED、active=0，后续 advance 不再 raycast 或移动。公开 launch/view、函数签名和 wire 均未改变。

段长的正常有限非零路径保留原 `f32` 平方和、`sqrtf` 与方向舍入；只有平方结果溢出，或非零 delta 的平方和下溢成长度 0 时，才用 double 恢复实际长度和单位方向。有限射程在实际长度到达 remaining 时先收窄 candidate 与 provider 距离：speed=1e20、dt=1、上限 5 时 provider 只收到 5，同 tick EXPIRED 且无错误；speed=1e-30、dt=1 时会执行一次长度 1e-30 的有限 raycast 和位移，不再静默停留。未被射程收窄的平方溢出仍按既有语义报告 INVALID；非有限 delta/candidate、非法方向、speed/lifetime/dt 拒绝及边界 IMPACT/BLOCKED 优先级不变。

注册 `shooter_origin` 时，`resolve_server_aim` 对客户端 `max_distance=0` 明确拒绝，hitscan 和 projectile 均不再把 client claimed origin 与不同 server origin 的差值重建成非零射线。拒绝发生在扣弹、速度查询、pending/spawn、raycast、伤害和事件之前；测试还推进一次 projectile Session，确认 active/raycast/damage 仍为 0。未注册 origin 的路径、合法正射程请求和服务端武器封顶不变；武器描述符自身的 `max_distance=0` 仍是旧配置无限射程兼容值，不与本次客户端零请求混淆。

TDD RED 实测 projectile **36 PASS + 3 FAIL / 39**、Session **60 PASS + 2 FAIL / 62**。最终 GREEN 为 projectile **39/39**、Session **62/62**、weapons **32/32**、kernel combat **12/12**，四项聚焦 CTest **4/4 PASS**；没有新增测试文件或 CTest 注册，没有运行全量构建。
