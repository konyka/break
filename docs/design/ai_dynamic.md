# 动态 AI、局部避障、编组与智能对象

日期：2026-11-02

## 1. 目标与边界

本设计在现有 `break_ai` 中补齐 P3：LogicThread 提交的动态障碍会改变实际 A* 可通行区域；导航版本和查询缓存拒绝陈旧结果；局部避障使用位置与速度；编组具有稳定槽位和确定性跟随；智能对象支持预约、释放和竞争拒绝；agent、障碍及其他运行对象都有创建时容量和事务式失败。

不建立第二套导航系统，不引入 RHI、渲染器、物理或 ECS 可变状态的跨线程访问。`BreakAiRuntime` 借用既有 `BreakNavMesh`，运行期障碍、查询、agent、编组和智能对象都只能在创建 runtime 的 LogicThread 上调用；非 owner 调用返回 `BREAK_NAV_REJECTED`。销毁 mesh 前必须先销毁 runtime。

障碍是按 XZ 轴对齐矩形定义的运行时覆盖层。矩形覆盖其中心落在范围内的已烘焙多边形；它不是连续碰撞体，也不改变基础高度图。局部避障是固定候选集上的有界最优速度选择，不承诺替代全局路径或完整 ORCA。编组跟随负责确定性地趋向槽位，调用方可把输出速度再送入局部避障；本切片不增加编组级路径规划。智能对象每个实例只有一个当前预约者，不实现等待队列。

## 2. 方案取舍

采用“预分配 runtime 侧车 + 同一 A* 核心”。基础 mesh 在 bake 时分配四个 A* 工作区组成有限池，runtime 另有一份创建时分配的工作区；动态查询额外接收每个 base poly 的阻挡计数。A* 的堆、评分、前驱和路径压缩逻辑仍由 `break_nav_query.c` 提供，旧 `break_nav_find_path` 通过原子 lease 使用池槽且不在热路径分配。

不采用“每次变化重新烘焙高度图”：它会在 LogicThread 分配大块内存，使障碍更新代价与整图大小耦合，也不能自然表达重叠障碍的独立生命周期。

不采用“独立动态网格/第二套查询算法”：它会复制邻居、A*、路径上限和错误语义，增加两套实现漂移的风险。

## 3. 固定容量与所有权

```c
#define BREAK_AI_MAX_OBSTACLES 4096u
#define BREAK_AI_MAX_AGENTS 1024u
#define BREAK_AI_MAX_CACHED_PATHS 256u
#define BREAK_AI_MAX_SMART_OBJECTS 1024u
#define BREAK_AI_MAX_FORMATIONS 256u
#define BREAK_AI_MAX_FORMATION_MEMBERS 32u

typedef struct BreakAiRuntimeDesc {
    u32 max_obstacles;
    u32 max_agents;
    u32 max_cached_paths;
    u32 max_smart_objects;
    u32 max_formations;
} BreakAiRuntimeDesc;

BreakAiRuntime *break_ai_runtime_create(BreakNavMesh *mesh,
                                        const BreakAiRuntimeDesc *desc);
void break_ai_runtime_destroy(BreakAiRuntime *runtime);
```

所有容量在 create 时检查并分配；超过编译期硬上限返回 `NULL`。容量为 0 表示禁用对应对象类型。创建失败释放全部分配，不留下可观察的半对象。create 记录 owner thread；运行期不加互斥锁，也不把 OS 线程类型放进公共 AI API。

`BreakNavError` 保持原枚举值不变，在末尾增加 `BREAK_NAV_STALE` 和 `BREAK_NAV_REJECTED`。无效输入返回 `INVALID`，容量或输出空间不足返回 `OVERLOAD`，句柄或导航版本失效返回 `STALE`，跨线程、重复创建、竞争或生命周期冲突返回 `REJECTED`，合法查询无法到达返回 `FAILED`。除特别说明的 getter 外，失败不修改输出或 runtime 状态。

## 4. 动态障碍、版本和查询缓存

```c
typedef struct { u32 index, generation; } BreakAiObstacleHandle;
typedef struct { f32 min_x, min_z, max_x, max_z; } BreakAiObstacleDesc;
typedef struct { BreakNavPath path; u32 nav_version; } BreakAiPath;

BreakNavError break_ai_obstacle_add(BreakAiRuntime *, const BreakAiObstacleDesc *,
                                    BreakAiObstacleHandle *out);
BreakNavError break_ai_obstacle_update(BreakAiRuntime *, BreakAiObstacleHandle,
                                       const BreakAiObstacleDesc *);
BreakNavError break_ai_obstacle_remove(BreakAiRuntime *, BreakAiObstacleHandle);
u32 break_ai_nav_version(const BreakAiRuntime *);
BreakNavError break_ai_find_path(BreakAiRuntime *, Vec3 start, Vec3 end,
                                 u32 expected_version, BreakAiPath *out);
bool break_ai_path_is_current(const BreakAiRuntime *, const BreakAiPath *);
```

每个 base poly 保存 `u32 blocked_count`。add 先验证句柄容量、矩形、至少影响一个多边形以及版本可递增，再一次性增加计数；remove 按保存的原矩形减少同一批计数。重叠障碍不会因移除其中一个而提前开路。update 先完整验证新矩形和版本，再减少旧计数、增加新计数并替换描述；相同矩形为无操作。所有提交前检查保证失败时版本、计数、槽位和输出均不变。

导航版本初值为 1，每次有效 add/update/remove 增加 1，失败和无操作不增加；到 `UINT32_MAX` 后需要变更的操作返回 `REJECTED`，不环绕。句柄由槽 index 和 generation 组成，空槽复用时 generation 增加，旧句柄返回 `STALE`。

`break_ai_find_path` 要求 `expected_version` 等于当前版本，否则返回 `STALE`。缓存键包含精确 start/end 和版本；只有当前版本的完整匹配可命中。版本变化无需清空缓存，旧项自然不可命中并会被确定性轮转替换。成功输出携带当前版本；`FAILED/INVALID/OVERLOAD/STALE/REJECTED` 均不改 `out`。`break_ai_path_is_current` 使持有旧路径的跟随者能明确拒绝继续使用它。

动态 A* 先沿用 base component 快速排除，再把 `blocked_count != 0` 的起点、终点和邻居视为不可通行。因而整墙会真实断开路径，移除后同一 A* 可重新找到路径；不可达返回 `FAILED`，不伪造空路径或直达路径。

## 5. 无分配 A* 工作区

`BreakNavWorkspace` 在 bake/runtime create 时按 `poly_count` 分配 `gscore/fscore/came/closed/heap/chain`。`break_nav_query.c` 暴露内部共享入口：

```c
BreakNavError break_nav_find_path_workspace(const BreakNavMesh *mesh,
                                            BreakNavWorkspace *workspace,
                                            const u32 *blocked_counts,
                                            Vec3 start, Vec3 end,
                                            BreakNavPath *out);
```

旧公共查询以 acquire/release 内存序从 mesh 的四槽工作区池取得 lease，并传入 `NULL` 阻挡表；每个槽同时只服务一个调用，支持有界并发与重入。池耗尽立即返回 `OVERLOAD`，不等待、不写输出；所有查询返回路径都释放 lease。动态查询仍使用 LogicThread runtime 的独立工作区和计数表。查询过程只使用调用栈上的定长数组和已分配工作区，不调用 `malloc/calloc/realloc/free`。

## 6. 带速度的有界局部避障与 agent

```c
typedef struct { Vec3 position, velocity; f32 radius; } BreakSteerAgent;
typedef struct {
    Vec3 position, velocity;
    f32 radius, max_speed;
} BreakAiAgentDesc;

BreakNavError break_steer_avoid_velocity(
    Vec3 self, Vec3 self_velocity, f32 self_radius, f32 max_speed,
    Vec3 desired_velocity, const BreakSteerAgent *neighbors, u32 count,
    f32 horizon, Vec3 *out_velocity);

BreakNavError break_ai_agent_add(BreakAiRuntime *, Entity, const BreakAiAgentDesc *);
BreakNavError break_ai_agent_update(BreakAiRuntime *, Entity, const BreakAiAgentDesc *);
BreakNavError break_ai_agent_remove(BreakAiRuntime *, Entity);
BreakNavError break_ai_agent_avoid(BreakAiRuntime *, Entity self,
                                   Vec3 desired_velocity, f32 horizon,
                                   Vec3 *out_velocity);
```

新避障函数最多接收 `BREAK_STEER_MAX_NEIGHBORS` 个邻居，超限返回 `OVERLOAD`，不再静默截断。候选包括期望速度、当前速度、零速度，以及以期望方向为基准的固定角度/速度采样。每个候选按“与期望速度偏差 + 预测碰撞代价”评分；预测使用 `candidate - neighbor.velocity` 的相对速度和 horizon 内最近距离。固定候选顺序解决同分，输出速度长度不超过 `max_speed`。所有输入必须有限，半径/速度/horizon 必须合法，失败不改输出。

runtime 以带 generation 的 `Entity` 作为 agent 身份。重复 add 返回 `REJECTED`，未知 update/remove/avoid 返回 `STALE`，容量满返回 `OVERLOAD`。agent avoid 确定性地选择最近 16 个邻居，距离同分按 Entity index/generation 排序，然后调用同一速度避障函数。agent 若仍属于编组或持有智能对象预约，remove 返回 `REJECTED`，避免遗留悬空拥有者。

旧 `break_steer_avoid` 保留以兼容已有调用；新行为只由显式速度 API 提供。

## 7. 编组槽位与确定性跟随

```c
typedef struct { u32 index, generation; } BreakAiFormationHandle;

BreakNavError break_ai_formation_create(BreakAiRuntime *, const Entity *members,
                                        u32 member_count, f32 spacing,
                                        BreakAiFormationHandle *out);
BreakNavError break_ai_formation_destroy(BreakAiRuntime *, BreakAiFormationHandle);
BreakNavError break_ai_formation_slots(BreakAiRuntime *, BreakAiFormationHandle,
                                       Vec3 leader_position, Vec3 leader_forward,
                                       Vec3 *out_slots, u32 cap, u32 *out_count);
BreakNavError break_ai_formation_tick(BreakAiRuntime *, BreakAiFormationHandle,
                                      f32 dt, Vec3 *out_velocities,
                                      u32 cap, u32 *out_count);
```

成员顺序就是稳定槽位顺序，0 号是 leader。create 要求 1..32 个已注册且不重复的 agent、正有限 spacing；任何失败均不占用 formation 槽。槽位使用 XZ 平面 wedge：leader 在自身位置，后续成员按行在 leader 后方左右交替；无效/近零 forward 确定性回退到 +X。

slots 是纯计算。tick 从 leader 当前 agent 位置/速度得到编组框架，leader 输出其当前速度；跟随者使用既有 `break_nav_follow_wish` 的到达半径和限速语义趋向各自槽位，位移除以 `dt` 得到不超过 agent `max_speed` 的速度。输出严格按创建时成员顺序排列，重复调用和同输入重放得到相同结果。输出容量不足、无效 dt 或 stale handle 不改输出。

## 8. 智能对象预约

```c
typedef struct { u32 index, generation; } BreakAiSmartObjectHandle;

BreakNavError break_ai_smart_object_add(BreakAiRuntime *, Vec3 position,
                                        BreakAiSmartObjectHandle *out);
BreakNavError break_ai_smart_object_remove(BreakAiRuntime *,
                                           BreakAiSmartObjectHandle);
BreakNavError break_ai_smart_object_reserve(BreakAiRuntime *,
                                            BreakAiSmartObjectHandle, Entity agent);
BreakNavError break_ai_smart_object_release(BreakAiRuntime *,
                                            BreakAiSmartObjectHandle, Entity agent);
BreakNavError break_ai_smart_object_owner(BreakAiRuntime *,
                                          BreakAiSmartObjectHandle, Entity *out_owner);
```

对象位置由 add 保存，句柄含 generation。reserve 要求已注册 agent：空闲对象预约成功，同一 agent 重复预约幂等成功，另一 agent 竞争返回 `REJECTED` 且原拥有者不变。release 只接受当前拥有者；错误拥有者返回 `REJECTED`。owner 查询在空闲时返回 `ENTITY_NULL`。已预约对象不能 remove，持有预约的 agent 不能 remove；这些冲突不会清掉原预约。

## 9. 测试与变异证据

新增 focused 测试分别覆盖：

- 动态墙阻路、移除重新开路、无路径、重叠障碍、矩形更新和失败原子性。
- 版本递增、旧 expected version/旧路径拒绝、缓存不能跨版本命中、失败输出不变。
- agent/障碍/编组/智能对象容量，重复身份、stale generation 和 owner-thread 拒绝。
- 移动邻居的相对速度避障、速度上限、邻居上限、确定性及实际模拟不碰撞。
- wedge 槽位、成员顺序、跟随收敛、容量失败和相同输入重放。
- 预约竞争、同者幂等、错误释放、释放后重新预约和生命周期冲突。
- 源合同确认查询/避障/编组/预约热文件没有分配调用，`break_ai` 不包含 RHI，也未链入核心消费者。

至少在 normal 树上做四项临时变异并看到对应测试变红：忽略导航 expected version；让动态 A* 不检查阻挡计数；竞争 reserve 直接覆盖 owner；容量满错误被改成其他状态。变异后立即恢复并重跑。normal、ASan+UBSan、TSan 均用 `-j3` 构建并运行所有 `break_ai` focused 测试及旧 Cry 原型测试。最终进行只读评审或自审，修复 Critical/Important 后再提交报告。

## 10. 限制

本实现不承诺任意形状连续障碍的精确侵蚀；调用方需按 agent 半径烘焙基础 mesh，并用网格尺度合适的动态矩形。固定候选局部避障在极度拥挤时只能给出评分最优的有界速度，不是全局无死锁保证。编组不会自动为每个槽位规划独立 A* 路径。未运行 Windows 或真机图形验证；P3 的验证目标是确定性 CPU/headless 行为。

## 补充（2026-11-20）：arm64 验证

arm64 lane 新增 `break_ai` 块注册的十四项（十二个可执行目标共 34 个分项，加两项宿主 CMake 契约），统一选择达到一百零八项。改动前干净容器交叉基线与改动后原生 focused（完整新 `-R`）均为 14/14，无新增 skip；nav query concurrent 在 QEMU 下运行真实线程。arm64 通过只证明确定性 CPU/headless 行为在 arm64 构建内成立，不证明跨架构逐位一致的寻路结果。

## 补充（2026-12-12）：死亡 Chaser 停止更新

core_app 的 Chaser 在 Actor 生命 ≤ 0 后不再感知、寻路或转向，保持最后位置，每 tick 仍写 `event=sim`。这对应 Cry `CPuppet` 收到 `AIEVENT_AGENTDIED` 后禁用、只有 enabled puppet 才完整更新（`CRY-AI-DEAD-AGENT-001`，`docs/design/cryengine_parity.md`）。`break_ai` 库本身没有改动；尸体登记、组/编队释放和复活后重新启用未实现。

## 补充（2026-12-13）：参考径向占用避障

参考引擎的局部避障不是 RVO/ORCA，而是 `CPuppet::NavigateAroundObjects`（`CryEngine/CryAISystem/Puppet.cpp:2614-2850`）每次更新重建的 `CAIRadialOccypancy`（`AIRadialOcclusion.cpp:159-388`）：以 agent 为中心、`avoidanceRadius * 2` 为半径，把邻居圆、载具矩形边和“已在矩形内”的方向登记为被占角度区间，再把移动方向转到最近的未占边缘，并用 `bias` 记住上次转向的一侧。所以原表中“不做 RVO 避障”不是对参考行为的缺口；缺的是这套占用图。

`break_ai` 新增 `BreakSteerOccupancy` 与五个函数（`break_steer_occupancy_reset/add_circle/add_line/add_direction/nearest`，`engine/src/ai/break_steer_occupancy.c`），按参考逐行移植：区间合并的 0.0001 容差、跨 ±π 拆分、圆超出地图半径时半角乘 `1 - ((d-R)/r)^3`、圆包含中心时登记半圆、线段先与地图圆求交并裁剪到 [0,1]、`nearest` 中 bias 的 0.4/0.75 权重。坐标从参考 Z-up 的 (x, y) 映射为 Break 的 (x, -z)。区间表固定容量 32（参考为 `std::vector`），合并后超过容量时返回 `BREAK_NAV_OVERLOAD` 且不改动；输入非 finite、前向无水平分量、半径非正时返回 `BREAK_NAV_INVALID`。

验证：`test_break_steer_occupancy` 10/10，用例的期望值按参考公式手算（如圆距 2、半径 1 的区间 ±π/6，线段 x=1 穿过半径 2 地图得 ±π/3）。另用一次性程序对 400 组随机输入，把 C 结果与参考代码的 Python 双精度转写逐项对比：区间数量与 bias 全部相同，最大数值差 5.1e-6（f32 舍入）；该脚本未入库。四项定向变异均 RED 后恢复：bias 0 时右侧权重改为 1、衰减由三次方改为二次方、去掉 `< -π` 回绕、容量判断放宽。前两项和回绕最初未被抓到，补了 `occupancy_zero_bias_prefers_the_right_edge` 与 `occupancy_span_below_minus_pi_wraps` 后才 RED。

未接入：本切片只交付库函数，core_app Chaser 仍走既有避障；`NavigateAroundObjects` 中的邻居收集（2.5 m 圆柱、最多 10 个）、0.5 s 收集周期、载具矩形按速度外扩、`m_steeringAdjustTime` 半径缩放、减速 `slowdown` 与路径跟随前移都未移植。无动态 Cry 差分。

## 补充（2026-12-13）：占用图转向步骤

`break_steer_occupancy_step` 移植 `CPuppet::NavigateAroundObjects`（`Puppet.cpp:2665-2832`）地面 puppet 分支中使用占用图的部分：以 `avoidance_radius * 2` 建图；自身半径为 `path_radius * (1 - clamp(adjust_time - 1, 0, 1))`；每个邻居登记半径为两者之和的圆，邻居速度超过 0.1 m/s 时再在 `pos + v*0.25 + right*r*0.3` 登记一个预测圆（`right` 为参考的 `(bodyDir.y, -bodyDir.x)`，映射到 Break 为 `(-dir.z, 0, dir.x)`）；转向后 `|bias| > 0.1` 视为在转向，按 `1 - (dot(old,new)+1)/2` 向 `min_speed` 减速，减速量超过 0.1 时 `adjust_time += dt`，不转向时 `adjust_time -= dt`，最后限制在 [0, 3]。`|move_dir| <= 0.01` 或期望速度 `<= 0.01` 时不转向、不改状态。

由调用方负责：邻居收集（参考为 2.5 m 圆柱内最多 10 个活体/动态实体，每 0.5 s 重新收集，并做高度重叠过滤），因此邻居上限为 10。未覆盖：载具矩形障碍与按速度外扩、3D 导航和非 puppet 的旧式转向、路径跟随点前移（`m_pPathFollower->Advance`）以及 `GetMovementSpeedRange` 对最小速度的计算（由调用方传入 `min_speed`）。`test_break_steer_occupancy` 15/15，六项变异（不衰减、阈值去掉、预测时间 0.5、半径不缩放、不减速、right 取反）均 RED 后恢复。core_app 仍未接入。

## 补充（2026-12-13）：转向邻居收集

`break_steer_occupancy_gather` 移植 `NavigateAroundObjects`（`Puppet.cpp:2620-2662`）的收集部分：转向启用时，距上次收集超过 0.5 s 或刚从未启用变为启用才重建列表；圆柱从 agent 位置向上 2.5 m，半径为 `min(2.5, 到路径终点的距离)`；跳过自身，最多保留 10 个，按候选顺序。参考用物理 `PrimitiveWorldIntersection` 让圆柱与实体几何求交，Break 改为“候选竖直范围与圆柱重叠，且 XZ 距离不超过圆柱半径加候选半径”，所以收集到的集合在几何细节上与参考不同；实体是否 active/enabled、`GetNavInteraction` 的敌我与体型规则（参考类型 AIOBJECT_PLAYER 的导航者忽略一切、小型 agent 绕开所有 agent 等）由调用方决定。转向未启用时不收集，保留旧列表。`test_break_steer_occupancy` 17/17；四项变异（去掉“刚启用”条件、不限 2.5 m、高度条件改为“与”、不加候选半径）RED 后恢复，其中高度变异第一次因未使用变量编译失败，结果无效未计入。

## 补充（2026-12-13）：载具矩形障碍

`BreakSteerOccupancyNeighbor` 新增 `vehicle` 与朝向包围盒字段（局部 x/y/z 轴与局部包围盒，参考约定 y 为前、z 为上）。`break_steer_occupancy_step` 对载具邻居执行 `NavigateAroundObjects` 的载具分支（`Puppet.cpp:2703-2765`）与 `GetFloorRectangleFromOrientedBox`（`AICollision.cpp:840-874`）：u 轴为前向压平归一化，v 为参考的 `(u.y, -u.x)`；8 个角点投影得到地面矩形；沿 u、v 按速度的 1/4 向运动方向外扩，再四边各加自身半径；agent 在矩形 0.1 容差内时登记朝向载具中心的半平面，否则登记四条边。

验证：`test_break_steer_occupancy` 21/21（边缘角 ±atan(3)、速度外扩后 atan2(-2.5, 0.5)、0.1 容差内外、非对称包围盒、非法包围盒与竖直前向拒绝）。变异：不做 v 向速度外扩、不加自身半径、容差改为 0，均 RED 后恢复。v 轴取反是等价变异：v 同时用于角点投影和矩形重建，取反后几何不变，所以不构成缺口。参考在登记前还会用高度重叠过滤和 `GetNavInteraction` 判定载具是否绕行，这些由调用方负责；core_app 仍未接入。

## 补充（2026-12-13）：绕行判定表

`break_steer_nav_interaction` 移植 `CPuppet::GetNavInteraction` 与 `GetObjectType`（`Puppet.cpp:2442-2523`，枚举顺序见 `Puppet.h:248`）：障碍没有 AI 代理或坐在载具里时忽略；导航者为未知类型或参考的 `AIOBJECT_PLAYER`（Break 记为 `BREAK_STEER_OBJECT_CONTROLLED`，即不由 AI 驱动的 Actor）时忽略一切；小型 agent（puppet）绕开所有障碍（参考里“敌对方更大才绕”的分支已注释掉）；中型 agent（载具）对敌对且类型更小的障碍不绕行，其余绕行。参考的 `NI_SLOW` 在该函数里不会返回，Break 用 bool 表示 STEER/IGNORE。`test_break_steer_occupancy` 22/22（12 行判定表加代理、载具内、NULL）；三项变异（`>=` 改 `>`、去掉载具内判断、受控类型当小型 agent）RED 后恢复。

## 补充（2026-12-13）：转向时的路径前移不移植

`NavigateAroundObjects` 在转向时，若路径前方点离 agent 不到 `avoidanceRadius`，会让路径跟随器前移 `pathRadius * 0.3`（`Puppet.cpp:2793-2812`）。核对后不移植这一步：参考的人形 AI 脚本（`Grunt_x.lua:45`、`Civilian_x.lua:34`，参考包 `Code/` 同级脚本目录下的 `Scripts/Entities/AI/`）开启 `usePredictiveFollowing`，`CPipeUser::GetPathFollower`（`PipeUser.cpp:3312-3326`）因此创建跟随器；控制台变量 `ai_UseSmartPathFollower` 默认 1（`AIConsoleVariables.cpp:612`），`CPuppet::CreatePathFollower`（`Puppet.cpp:2460-2475`）于是创建 `CSmartPathFollower`，而它的 `Advance` 是空函数（`SmartPathFollower.h:157`）。默认配置下该前移对人形 AI 不产生效果。只有关闭预测跟随的 agent 才走 `m_Path.GetPosAlongPath`/`UpdatePathPosition` 分支；Break 的 core_app Chaser 未对应到这一类，不实现。

## 补充（2026-12-13）：core_app Chaser 接入占用图转向

`core_app --ai-occupancy-steering`（`CoreAppConfig.ai_occupancy_steering`，默认关）让 Chaser 在行为树和既有速度避障之后，再走一遍 `NavigateAroundObjects`：候选邻居只有 User（类型为参考 `AIOBJECT_PLAYER` 对应的 `BREAK_STEER_OBJECT_CONTROLLED`，经 `break_steer_nav_interaction` 判定 puppet 要绕开），按参考周期和圆柱收集，再用 `break_steer_occupancy_step` 转向并减速。Chaser 的 `avoidance_radius` 取参考 `BasicAITable.lua:125` 的 1.5（参考包 `Code/` 同级脚本目录下的 `Scripts/Entities/AI/Shared/`），两者的 `path_radius` 取各自胶囊半径 0.4；最小速度传 0（core_app 没有 `GetMovementSpeedRange` 的速度档）。时间用 tick × 固定步长。占用图状态在加载存档时清零。

验证：`test_core_app_runtime` 新用例 `occupancy_steering_keeps_the_chaser_off_the_user`（先因配置字段不存在编译失败）。同一 600 tick 场景下，默认运行 Chaser 走到距 User 0.1995 m；开启后最近距离 0.400009 m。第一版测试把下限写成 0.8（两半径之和）而失败，调试输出显示转向减速超过 1 s 后 `m_steeringAdjustTime` 把 Chaser 自身半径缩向 0，只剩 User 的 0.4，这是参考行为，测试改为 [0.39, 0.8)。真实 CLI `core_app --ai-occupancy-steering` 同场景复现 0.4。三项变异（不登记邻居、不接线、User 半径改 0.1）RED 后恢复。默认关闭时既有 trace 逐字节不变（全量回归覆盖）。

边界：该切片只有 User 一个邻居，没有其它 AI 或载具；`body_dir` 用移动方向代替（core_app 没有独立的身体朝向）；没有动态 Cry 差分。当前底盘已由 2026-12-17 的后续切片接入，其它 AI 仍未作为候选。


## 补充（2026-12-17）：seated User 与真实底盘候选

`core_app_occupancy_user_candidate` 将 `level->vehicle.occupied` 传给既有 `break_steer_nav_interaction`：步行 User 保持原圆形候选，seated User 按参考 linked-vehicle 规则被排除。`core_app_vehicle_occupancy_candidate` 从已解析的底盘 `RigidBody` 生成真实车辆候选：位置/速度来自刚体，旋转后的 `(1,0,0)`、`(0,0,1)`、`(0,1,0)` 分别成为 right/forward/up；参考局部 y 前向、z 向上，半尺寸 `(hx,hy,hz)` 映射为 `(-hx,-hz,-hy)` 到 `(hx,hz,hy)`。垂向半范围按世界 OBB 计算：`|right.y|*hx + |forward.y|*hz + |up.y|*hy`，支持 roll/pitch；收集半径取半盒对角线，保留现有圆柱近似。怠速底盘仍是有效车辆候选，不虚构 AI 驾驶员或通用代理体系。

`core_app_occupancy_candidates` 固定按步行 User（若纳入）、底盘的顺序组合最多两项；seated 时只有底盘。公共生产步骤 `core_app_occupancy_steer` 通过该组合入口调用原有 gather/step；静态 level 适配层只提供 simulation velocity、真实 occupied 状态和当前物理句柄。失效句柄返回 STALE，非法物理数据返回 FAILED。默认开关不变，导航网格没有扩大，Snowflake/协议/checkpoint 均未修改。

证据为 source-derived + unit/component：runtime 由 145 增至 **148/148**，真实 `Vehicle` 旋转 90° 后检查坐标轴和局部盒体，再以真实 `break_steer_occupancy_step` 验证近边 `(0.8,±1.3)` 对应 `atan2(1.3,0.8)` 的绕行方向。步行为两项、seated 为一项，NaN 半尺寸拒绝。强制纳入 seated User、组合时省略底盘两项变异均 RED，恢复后 GREEN。普通与 ASan+UBSan/LSan 均 148/148，focused runtime/occupancy/vehicle CTest **3/3**。原 600 tick 场景保持旧边界，deterministic 场景的 2631 条非内存行为事件逐行一致；仅 start/stop RSS/virtual 统计不同。独立复审后新增穿过 `core_app_occupancy_steer` 的 walking/seated gather 用例，并补 45° roll 的世界 Y 半范围 `|right.y|*hx + |forward.y|*hz + |up.y|*hy`；前者防止调用点漏接，后者先 RED 后 GREEN，最终普通与 sanitizer 均 148/148。

边界：没有为了测试把导航网格扩到初始 `x=-4` 的底盘处，因此这些结果不是近距离载具追逐的整关验收。其它 AI、通用实体代理、独立身体朝向、精确物理圆柱/OBB 求交、RVO 和动态 Cry 对照仍未交付。
