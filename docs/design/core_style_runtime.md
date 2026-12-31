# 补齐 Cry 式运行时能力

## 1. 文档定位

本文记录 2026-11-01 的 CryENGINE 模块对照如何收成一条可验收的补齐路线，并钉到当前仓库里已经存在的模块。实施步骤在 [`docs/superpowers/plans/2026-11-01-core-style-actions.md`](../superpowers/plans/2026-11-01-core-style-actions.md)。

阶段 A 到 F、D、E 已有代码和 focused 测试，normal / ASan+UBSan / TSan 通过。旧的可玩原型（`test_core_style_prototype` 一系）是 headless 的，本文下面章节保留对它的描述。

2026-11 起的 `core_app` 是另一条线：它是可执行主程序，具备真实设备渲染通道（Vulkan 与 OpenGL，`--render=vulkan|opengl --require-device`），并在 640×480 上产出像素证据、经 `test_core_app_gpu_vulkan`/`_opengl` 校验；音频有 256 条有界命令队列与 record/null/device 三种模式；`--audio=device` 会打开真实播放设备、播放一次探测音，并由命令队列驱动设备（听者每 tick 跟随用户；`test_core_app_audio_device`）。但关卡还不产生 PLAY_3D 声音事件。无设备主机如实报告 UNAVAILABLE。网络仍是默认关闭的边界层（snapshot 编解码 + 权威防火墙），真实 TLS/Session 传输未接线。因此“有 GPU、音频设备由命令队列驱动但关卡声音事件未接入、无真实网络”才是 `core_app` 的准确表述，不能套用旧原型的 headless 结论。

植被、昼夜、VisArea 和块驻留的 CPU 结果不证明画面；`core_app` 的 GPU 证据证明的是“设备真实、几何到达目标、两后端一致”，不是逐对象影像回归。布娃娃和射线载具的测试不证明驾驶手感。`break_kernel` 与 `break_ai` 没有链入 `engine`。

对照来源是 CryENGINE 各模块与 Break 现有代码的差距，不是代码行数竞赛。Cry 侧行数只说明对方体量；Break 侧以源码路径为准。外部行为未在本仓库复核的细节保持未知，不写成需求。

“可做 Cry 式运行时”在本文里是两个递进的验收切片，不是 CryENGINE 3.1 的源码级复刻：

| 切片 | 用户能做的事 | 包含的阶段 |
|---|---|---|
| 可玩原型 | 在一张已加载的关卡里用键鼠/手柄移动；一个追踪者沿导航网格追过来，进入视野后切换行为；走进触发区会发出一次进入事件 | A 运行时内核、B 导航与行为、C 运动混合 |
| Cry 式关卡 | 同一张关卡有植被、随时间变化的日光、室内外裁剪，以及角色死亡后的布娃娃和一辆可驾驶载具；大地形按块驻留 | D 世界表现与流式、E 布娃娃与载具 |

阶段 F 把可玩原型接到一个 headless 关卡测试上。D 与 E 各自独立，不阻塞可玩原型。

## 2. 现状（2026-11-01）

| 模块 | 结论 | 已有、后续直接复用 | 本路线要补的部分 |
|---|---|---|---|
| 3D 引擎 | 部分 | 地形、水面、粒子、遮挡剔除、LOD、体积雾、天空盒、后处理；植被、昼夜、VisArea、块驻留、贴花吸附、体素外露面、道路条带、流式块对应的 `World` 实体。VFS 块文件是版本 1 的顶点网格，最多 64 个顶点。贴花、体素、道路用 28 字节顶点的管线画到 OpenGL 窗口 | 没有光照材质。headless 设备拒绝这次管线 |
| 动画 | 部分，且小 | [`engine/src/animation/animation.h`](../../engine/src/animation/animation.h)：8 层混合、淡入淡出、64 位骨骼遮罩、两骨 IK、动画事件。骨架上限 128 关节（[`skeleton.h`](../../engine/src/animation/skeleton.h)） | 一维参数混合、挂点、瞄准/注视 IK。变形、面部、压缩、布娃娃驱动放到明确的后续阶段 |
| 物理 | 部分 | 盒/球/胶囊、CCD、距离与球铰、朝向、铰链、可设刚度的滑轨、布娃娃、射线载具、绳索、带斜向弹簧和自碰撞的布料、可破坏盒子（最多 512 块）、4 至 128 质点的形状匹配软体 | 滑轨刚度上限 1e6。超过 128 个质点不做。一个世界最多 16 个步末回调 |
| 运行时框架 | 部分 | [`scene_serial`](../../docs/Engine_Modules.md) 场景存取；规则引擎是事实/推理引擎，不承担关卡脚本 | Actor、关卡加载、ActionMap、Area 已交付；固定物品表、事务背包、武器状态机与权威开火 intent 已交付。命中/生命裁决、背包网格、物品数据库、Flow Graph 不做 |
| AI | 没有 | 物理射线和角色控制器可被查询，仓库内无寻路、感知、行为树 | 烘焙导航网格、A*、跟随、视野感知、小型行为树、胶囊避障 |
| 实体 | 核心较好 | [`engine/src/ecs/ecs.h`](../../engine/src/ecs/ecs.h) archetype、缓存查询、快照与增量、AOI、对象池 | 实体类注册表、触发区。代理/扩展体系用组件代替 |
| 输入 | 大部分等价 | [`engine/src/platform/input.h`](../../engine/src/platform/input.h) 键鼠与手柄 | ActionMap 重绑定。振动与触摸留在范围外 |
| 网络 | 部分，安全面更强 | UDP 可靠/不可靠、实体复制、会话、TLS、AUTH-v2、重放窗口、消息限速 | 本路线不补大厅、NAT、语音、aspect 压缩 |
| 脚本 | 部分 | Lua 运行时、绑定、热重载、指令与内存预算 | 本路线用现有 `break_lua` 跑 Actor 脚本。调试器与 ScriptTable 绑定不做 |
| 声音 | 部分，且小 | miniaudio 的 2D/3D 播放、衰减、总线、流式 | 本路线不补音乐、DSP、遮挡、声音事件 |
| 系统 | 部分 | 日志、VFS、计时器、任务、分配器、性能分析、崩溃捕获 | 本路线不补全局 CVar、XML、插件动态加载 |

## 3. 顺序

AI 是最大的空白，但它要挂在 Actor 和关卡上才成为运行时能力。所以先做一层很薄的运行时内核，再做导航和行为。动画的运动混合与 AI 并行的前提是内核里已经有速度和朝向；世界表现和物理扩展都读这三层的结果，彼此不互相阻塞。

```mermaid
flowchart TD
    kernel[PhaseA_ActorKernel]
    ai[PhaseB_NavigationAndBehavior]
    anim[PhaseC_Locomotion]
    proto[PhaseF_PlayablePrototype]
    world[PhaseD_WorldPresentation]
    phys[PhaseE_RagdollAndVehicle]
    kernel --> ai
    kernel --> anim
    ai --> proto
    anim --> proto
    proto --> world
    proto --> phys
```

规则引擎保持独立。行为树求值不调用规则引擎，规则引擎也不变成 Flow Graph。

## 4. 所有权与语言

- 运行时核心继续是 C11。新增公共类型使用 `engine/src/core/types.h` 的 `u8/u16/u32/u64/f32`。
- Application 线程独占可变的 `World`、Actor 表、导航查询缓存、行为树、动画混合状态和物理世界。其它线程只提交烘焙结果或资源字节，不调用这些对象的 step。
- 网络回调继续只做校验、拷贝和入队。AI、动画、关卡加载都不在网络线程上运行。
- `break_kernel` 与 `break_ai` 是正式可选静态库：顶层 CMake target，`ENGINE_BUILD_TESTS=OFF` 时也产出，本计划不把它们链入 `engine`、`engine_demo`、`dxx_break`。接入 demo 是每阶段最后单独的集成任务，通过之后才能写“已接入运行时”。
- 动画和物理的增量改现有模块，因为类型已经在 `engine` 里。改动保持固定容量，热路径不在 step 内 `malloc`。
- 渲染增量（植被、昼夜、VisArea、地形块）留在 `engine/src/renderer/`，因为它们必须碰 RHI。`break_ai` 不包含 `renderer/terrain.h`：导航烘焙吃一份纯 CPU 的高度图副本（`f32` 网格、原点、格子大小、高度缩放）。

错误码沿用九类形状：`OK / INVALID / CLOSED / OVERLOAD / OOM / TIMEOUT / STALE / REJECTED / FAILED`，各自带库前缀。容量用尽返回 `OVERLOAD`，不扩容、不阻塞。句柄带 generation，销毁后的 id 返回 `STALE`。

## 5. 阶段 A — 运行时内核

CryAction 里本阶段只取关卡能跑起来所必需的四块。物品、武器、背包、载具框架、Flow Graph、可视化脚本编辑器不在本阶段。

### 5.1 Actor

Actor 不是 C++ 类层次。一个 Actor 是一个 `Entity` 加上类注册表里的一条记录。

- 类记录：稳定的 `u32` 类 id、不超过 63 字节的名字、必须有的组件 id 列表、可选的 Lua 模块名。
- 生成：按类 id 创建实体，把列出的组件加到实体上并清零，记下 generation。
- 销毁：销毁实体，并作废该类实例槽。
- 每帧：对仍存活的实例调用已绑定的 Lua `on_actor_tick(dt)`。未绑定脚本的类只保留组件，tick 为空操作。

组件集合就是 Cry 的实体类。不另做代理指针或扩展 vtable。

固定上限：64 个类，4096 个同时存活的 Actor。超出返回 `OVERLOAD`。

### 5.2 关卡

关卡加载由宿主回调完成。`break_kernel` 不链接 `scene_serial` 和渲染器。回调签名接收路径和 `World*`，由集成层调用现有 `scene_load_binary`。

加载成功后，内核按一份关卡侧车（每行：实体 index、类名）把已有实体登记成 Actor。侧车缺失时关卡仍然算加载成功，Actor 数量为 0。卸载销毁内核登记过的 Actor，并调用宿主的卸载回调；`World` 本身由宿主释放。

同一内核同时只有一个已加载关卡。重复加载返回 `REJECTED`，调用方先卸载。

### 5.3 ActionMap

动作是名字到一串绑定的映射。绑定来自键、鼠标按键/轴或手柄按钮/轴，数据放在调用方提供的表里，运行时可以整表替换（重绑定）。

每帧根据 `InputState` 写出固定的 `ActionState`：每个动作一个 `bool down` 和一个 `f32 axis`。轴同时有正负绑定时相加后钳到 [-1, 1]。评估顺序固定，同帧内不分配。

上限：64 个动作，每个动作 8 个绑定。动作名不超过 63 字节。

角色移动不放进 `character_update`。内核的移动适配把“前进/侧移”轴和相机 yaw 合成世界 XZ，再连同跳跃动作交给现有 `character_update`。`CharacterController` 继续没有朝向；朝向记在 Actor 的移动组件里。

### 5.4 Area

触发区是轴对齐盒或球，挂在关卡坐标里。每帧用 Actor 脚底位置做进入/停留/离开，边界外加 0.25 m 滞回，避免站在边上反复触发。回调在 Application 线程同步调用，签名是区域 id、Actor 实体、事件种类。despawn 处于区域内的 Actor 会同步发出 `LEAVE`；此时该 Actor 已标记为正在销毁，回调里再次 despawn 同一实体返回 `STALE`，槽位只回收一次（`test_break_kernel_area` 的 `leave_callback_despawning_the_same_actor_frees_its_slot_once`）。

上限：256 个区域，每个区域每帧最多报告 64 个进入或离开。超出的 Actor 留到下一帧，返回值里带 `OVERLOAD` 计数，不丢状态。

### 5.5 物品与武器（后续增量，已交付）

固定物品表和事务式背包已经落地；武器增量复用同一 Actor 槽与背包存储。每种武器由宿主定义弹药物品、伤害、弹匣容量、开火间隔和装填 tick。装备、冷却、装填、退弹与 despawn 清理由 `break_kernel` 状态机处理，所有公开操作检查 owner 和 Entity generation。

equip 只选择武器且弹匣从 0 开始，Actor 时钟/冷却跨 unequip/equip 保留。装填完成时原子扣备弹，失败时武器状态和 inventory 完整回滚并可重试；unequip 容量不足不改装备或物品。开火只输出 `BreakKernelFireIntent`，其中伤害来自服务端配置、序号全 `BreakKernel` 单调。命中、目标生命和客户端裁决仍未交付。API、事务与测试命令见 [`items_weapons.md`](items_weapons.md)，行为测试为 `test_break_kernel_items` 和 `test_break_kernel_weapons`。

## 6. 阶段 B — 导航与行为

本阶段交付一个烘焙好的导航网格和一只会追人的代理。群组战术、智能对象、动态雕刻、局部避障速度障碍算法不在本阶段。

### 6.1 导航网格

烘焙输入是三角形汤或高度图副本，输出是分块多边形和邻接。运行时只查询，不在寻路当帧重建。

范围：一块 256 m × 256 m 的区域，32 m 一块，最多 64 块。每块最多 1024 个多边形。文件格式版本化，读取时任何越界计数整份拒绝。

查询是多边形中心上的 A*，再用漏斗算法拉成折线。起终点落在网格外返回 `FAILED` 且不写出部分路径。路径点上限 256。

高度图路径不包含 RHI 类型。集成层从 `Terrain.heightmap` 拷出 `f32` 缓冲再交给烘焙器。

### 6.2 跟随、感知、行为

- 跟随：沿路径点推进，输出本帧位移方向和剩余距离。真正的位移仍交给 `character_update`，跟随器不写物理体位置。
- 感知：一个视野圆锥（距离、半角、眼高）。圆锥内的目标再做一次 `physics_raycast`；被挡则看不见。每代理每帧最多 8 个候选。
- 行为：选择节点、序列节点、叶子。叶子只做三件事：待机、沿路径走向黑板里的目标、在距离内置“攻击”标记。黑板是 Actor 上的一块固定 POD（目标实体、最后看见的位置、看见与否）。
- 避障：对附近其它代理的胶囊做侧向偏置。不实现 RVO（参考引擎也不用 RVO，而是径向占用图，`break_ai` 已有其库级移植，见 `ai_dynamic.md` 2026-12-13 补充，core_app 尚未接入）。

行为树的节点图在 C 数组里，用索引引用子节点。Lua 可以写黑板，不能替换节点函数指针。

## 7. 阶段 C — 运动混合与瞄准

现有混合器已经能叠 8 层并做一次淡入淡出。本阶段在它上面加三件运行时会用到的东西，不改评估结果的存储方式（局部 TRS 数组）。

- **一维参数混合。** 一个参数（水平速度）在最多 4 个剪辑之间按阈值线性混合，输出写进指定层的权重。阈值必须严格递增，否则 `INVALID`。这是 locomotion 的最小参数混合，不带二维运动图编辑器。
- **挂点。** 名字（≤31 字节）对应关节索引加局部偏移。查询时用 `Skeleton.current_pose` 的世界矩阵变换偏移。未知名字返回 `STALE`。每骨架 32 个挂点。
- **瞄准 / 注视。** 复用两骨 IK。瞄准链和注视链各占 `IKSystem` 里的一个槽，权重由调用方每帧设置。被遮罩的骨骼必须落在 0..63，因为层遮罩仍是一个 `u64`。超过 63 的关节可以存在于骨架（上限 128），但不能被层遮罩单独挑选。

变形目标、面部动画、曲线压缩留在范围外。布娃娃驱动骨骼属于阶段 E，本阶段的 IK 不读物理姿态。

## 8. 阶段 D — 世界表现与流式

四条线都接在现有渲染器上，可分别合入。

### 8.1 植被

密度图（与地形网格对齐的 `u8`）在每个非零格子放一棵实例。实例是现有网格的副本，带每实例变换和一种原型 id。LOD 走现有 `lod` 路径。第一版不响应风，不可砍伐。单块上限 65536 实例，超出的格子忽略并计数。

### 8.2 昼夜

一个 `f32` 时钟（秒）映射到太阳方向、太阳颜色、环境色和雾强度。这些字段写进地形和天空盒已经有的光照 uniform（`loc_light_dir`、`loc_light_color`、`loc_ambient`、`loc_fog_strength`）。不模拟天气、云影和日期。

### 8.3 VisArea / Portal

房间是一个轴对齐体积加最多 8 个门户（矩形，带邻接房间 id）。摄像机在房间内时，可见集是当前房间、穿过门户视锥能看见的房间，以及被标成室外的物体。室外物体继续走现有遮挡剔除。门户裁剪在 CPU 上产出可见 id 列表，不替换遮挡剔除的实现。

上限：128 个房间，每房间 512 个物体 id。

### 8.4 流式

对象按 64 m 的块记录在清单里。摄像机周围 Chebyshev 距离 ≤ 1 的块为驻留，距离 ≥ 3 的块卸载。`world_stream_apply` 把这些意图提交给现有任务系统，由一个任务写回驻留位图，调用方在 `task_wait` 返回后看到结果。`world_stream_commit` 在调用线程上为范围内的加载块创建一个 `World` 实体，卸载时销毁它；同一块再加载不会再建第二个。`world_stream_commit_vfs` 再从 VFS 读取 `tile_<x>_<z>.bin`。文件是小端魔数 `TIL1`、版本 1、顶点个数，然后那么多个 `MeshStageVertex`。个数必须在 1 到 64，长度必须刚好等于头加顶点；魔数、版本、截断、超限都拒绝该块并且不创建实体。已经活着的块不会重读。地形窗口外的格子不在这份 CPU 合同里进 GPU 缓冲。

这不是服务端 Cell，也不改网络 AOI。AOI 仍只决定谁的状态要复制。

`mesh_pipeline_create` 编译一对着色器并建立管线：位置和法线是 float3，材质是 uint，步长 28。片段颜色的 R 是法线 Y，G 是材质除以 255。`mesh_gpu_draw_with_pipeline` 先绑管线再画。OpenGL 窗口上贴花盖住画面中心，读回的 R 大于 200。空设备拒绝创建管线。绳索在物理节。

## 9. 阶段 E — 布娃娃与载具

`RigidBody` 今天只有位置和线速度，球铰的锚点是世界空间固定偏移。布娃娃和载具都要先有姿态。

### 9.1 姿态与铰链

给动态刚体增加四元数朝向和角速度，惯性用对角张量。球铰改为局部锚点，求解前用朝向变换到世界。新增铰链：一个轴、可选的角度上下限。距离约束保持原语义。

固定步长仍由调用方传入 `physics_step`。热路径继续使用世界内的固定数组，铰链计入现有 `PHYSICS_MAX_CONSTRAINTS`（64）的同一上限；需要更多约束时返回 `OVERLOAD`，本阶段不提高这个常数，除非单独的容量任务先改测试。

### 9.2 布娃娃

布娃娃是骨架关节到刚体的一张表，相邻关节之间一条铰链。激活时用当前世界姿态生成刚体；之后每物理步把刚体的位置和朝向写回关节的世界矩阵，再转回局部 TRS 交给蒙皮。激活前动画评估照常。同一骨架不能同时写 IK 和布娃娃；激活布娃娃时把 IK 权重置 0。

### 9.3 载具

第一辆载具是射线悬架：一个带朝向的底盘刚体，四个轮子各自向下做扫掠（现有 `physics_sweep_test`），用压缩量产生弹簧力。轮子不是刚体，因此不需要滑轨约束。油门、刹车、转向是 ActionMap 动作，写进载具组件，由底盘积分。

车上的角色每帧把脚底位置设到底盘上的挂点，并停用自己的 `character_update`。下车时在车体外侧找一个扫掠通过的落点，找不到则拒绝下车并保持在车上。

## 10. 阶段 F — 可玩原型验收

一个 headless 测试关卡，不依赖 GPU：

1. 加载包含地面碰撞、用户出生点、一个追踪者出生点、一个触发区的关卡描述。
2. 绑定 ActionMap：前进轴推满 3 秒，用户水平位移超过 2 m，朝向与位移一致。
3. 追踪者的行为树在视野射线畅通时选“走向用户”，导航路径长度大于直线距离（中间有一个绕行障碍）。
4. 用户速度从 0 增到跑步阈值时，一维混合的跑步剪辑权重大于步行剪辑。
5. 用户进入触发区正好一次 `ENTER`，离开一次 `LEAVE`，站在边界上抖动不超过滞回时不重复进入。

D 和 E 另有自己的测试，不作为本切片的门槛。

## 11. 后续能力补齐（2026-11-02 更新）

旧版把下列能力留在范围外；用户随后要求实现所有未覆盖项，因此该排除决定已由 `docs/superpowers/specs/2026-11-02-core-capability-completion-design.md` 取代。下列能力按独立子项目实施，不再把“旧计划排除”写成当前状态；只有对应代码、测试和文档实际交付后才能标为完成。

- P2：Flow Graph 与 myui 节点编辑。规则引擎仍保持独立，不改名为关卡脚本。
- P1 已交付固定物品/武器表、事务式背包、弹匣状态与权威开火 intent；背包网格、物品数据库、命中/弹道和权威目标生命接入属于后续集成，不在 P1 单独声称完成。
- P4：变形、面部、动画压缩和布娃娃驱动；P5：约束与载具框架。已有滑轨、128 质点软体、16 个步末回调、512 块碎片等固定边界按实测记录，不靠提高上限冒充功能。
- P3：导航群组、智能对象、动态导航更新。
- P8：大厅、匹配、NAT、语音、aspect 式复制编码。
- P9：脚本断点调试器、受界限表绑定和 Actor Lua 接线。
- P10 已交付：命名声音事件、并发/重触发、音乐 playlist/交叉淡化、滤波/延迟/混响 DSP、射线遮挡与距离衰减；固定 PCM 回调和 null/fake 验证见 `docs/design/audio_extended.md`。真实听测、跨采样率和真机验证仍未做。
- P11 已交付注册式 CVar、有界 XML 与 `break-scene` v1 侧车、PAL 动态插件生命周期；合同、限制和测试入口见 [`system_extensions.md`](system_extensions.md)。XML 不替代 BSCN，哈希 allowlist 不是签名认证，仍被引用的插件不能卸载。
- P7：手柄振动、触摸。
- P12：以上能力的真实生命周期集成与验收。

## 12. 测试与证据

每个阶段在合入前提供：

- 该阶段新增的 focused 测试，先红后绿。
- normal、ASan+UBSan、TSan 三棵树中 focused 目标通过。图形测试仅阶段 D 需要，且与 CPU 测试分开标记。
- 新静态库的 target contract：`ENGINE_BUILD_TESTS=OFF` 时仍生成，且不出现在 `engine`、`engine_demo`、`dxx_break` 的链接行上。
- `docs/Implementation_Status.md` 顶部追加一条，写明已交付行为和未交付边界。设计文档在对应阶段落地后把状态从“设计-only”改成“已交付”并指向测试名。

Windows 执行已于 2026-11-02 验证：Clang/OpenGL、Vulkan、D3D12、ASan+UBSan 及 MSVC、MinGW 构建树均包含本计划的 focused 测试并通过；测试的临时目录兼容性问题由 `test_world_stream_world` 修复，见 `docs/Implementation_Status.md` 同日期条目。macOS 和这些新增世界表现的真实 GPU 截图仍未验证。上述证据只覆盖 CPU/headless 合同，不把 `break_kernel`/`break_ai` 说成已接入 `engine`，也不把主机侧顶点字节说成设备缓冲或画面。

## 补充（2026-12-27）：阶段C骨架容量现状

上文“被遮罩的骨骼必须落在0..63、骨架上限128”是原阶段设计时点。逐层 `joint_enabled` 与 `anim_layer_set_joint_enabled`/`anim_layer_joint_enabled` 早已关闭旧 **0–63** 单独选择缺口，提供 **0–127** 独立启停；最终生产 `467bfb17be81e99a4769299a40ed370d1966a1aa` 本次交付的是 **255关节容量**，不是再次交付该API。旧64位 `bone_mask` 仍保留0=不筛选、0–63位选择和64以上直通兼容，8个Blend层不变，不实现Cry 16 virtual layers。

`SKELETON_MAX_JOINTS=255u` 是CPU、LOD与GPU共同容量，`ANIM_BLEND_MAX_BONES` 和 `LOD_SKIN_MAX_JOINTS` 不另设隐藏上限。有效索引为0–254；255及以上逐关节访问失败且状态不变，超数量Skeleton/Blend截断255。高索引父子链、局部TRS/world transform、socket、IK和逐层屏蔽共享该容量；禁用父关节不隐式变成子树开关。LOD接受 `joint_count=255`、拒绝256，顶点越界关节索引clamp到254，64字节顶点stride不变。

公开struct随定长数组扩容，所有树内和外部调用方必须整体重编译；源函数签名不变，不承诺旧二进制ABI兼容。GPU双姿态每slot **32640 bytes**，previous byte/texel基址分别为 **16320/1020**。真实joint254 current/previous/MRT/LOD fade仅在Intel/Mesa OpenGL通过，Vulkan、D3D12、Metal **NOT RUN**。16 virtual layers、255以上关节、完整CryAnimation、多平台真实GPU和完整CryENGINE parity保持开放。

## 补充（2026-12-28）：阶段C的16层CPU混合容量

上文“8层”及2026-12-27补充中的“8个Blend层不变”均为对应时点历史。最终生产 `7f2f1c39c2330964c792a343cec915e4feb67429` 将 `ANIM_MAX_LAYERS` 扩为 **16**，有效层索引为 **0–15**；与255关节容量组合后，有效关节索引仍为 **0–254**，层16和关节255及更大索引拒绝且状态不变。旧低层API、golden和64位掩码兼容语义保持。

16个 `AnimationLayer` 直接嵌入公开 `AnimBlendState`，没有动态分配；公开布局变化要求所有调用方整体重编译。高层override顺序、层15 additive与关节254逐层禁用、单槽crossfade及高层事件均有直接测试。locomotion可使用层14/15，姿态结果为 `2.625`；从层15开始会因需要层16而原子失败。

Task 1五个新用例在旧8层实现上全部RED，最终直接animation **56/56**、locomotion **8/8**。Task 2五项独立生产变异均RED并精确恢复，随后两项CTest **2/2 PASS**、四项focused **4/4 PASS**。当前交付仅是固定16层CPU混合容量；每层FIFO、多动画队列、额外Cry权重、完整virtual-layer调度、动态参考差分及完整CryAnimation/CryENGINE parity继续开放。

## 补充（2026-12-28）：阶段C的整层关节遮罩

`b89a83e5ef2ac826dcdfc9f9e6f8bf77b05fc333` 在既有16层、255关节状态上新增 `bool anim_layer_set_all_joints_enabled(AnimBlendState *state, u32 layer, u8 value)`。有效层为 **0–15**、有效关节为 **0–254**；成功返回 `true`，按 `value & 1u` 将0/2写为禁用、1/3写为启用，仅覆盖当前 `bone_count` 项并保留容量尾部。空骨架成功且状态不变；NULL或越界层返回 `false`，拒绝发生在任何写入之前，完整状态保持原子性。

该入口复用既有逐层启用数组，公开struct布局不变，也不改变旧逐关节API。整层启用位继续与旧64位 `bone_mask` 逻辑与，且只修改目标层。直接姿态断言覆盖关节0/63/64/254的禁用后 **0/0/0/0**、启用后 **4/6/8/10**、旧mask仅选bit 0时 **4/0/8/10**，并验证相邻层14的关节1保持 **12**。六项安全变异均RED后恢复，最终focused **4/4 PASS**、直接animation **58/58**。

每层FIFO、多动画队列、额外Cry权重、完整virtual-layer调度、动态参考差分及完整CryAnimation/CryENGINE parity继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：阶段C的单位区间additive weight

`755268d38ac79bea4b4ea2bd71cd4f300c4839bf` 为每层增加独立于现有 `weight` 的固定 `f32 additive_weight`，公开入口为 `anim_layer_set_additive_weight`。层 **0–15** 可调用，但仅接受有限 **[0,1]**；NULL、层16及更大索引、负数、大于1、NaN和±Inf原子失败，有效调用只改目标层的additive weight，不改既有layer weight、mask、clip或时间。

初始化值为层0 **0**、层1–15 **1**；层0求值不乘该字段，其他层使用 `clamp(weight,0,1) * additive_weight`，override和additive路径都生效。直接姿态断言覆盖 **4.5** 的override与 **5** 的additive，crossfade为 **1.5/2**；play/stop保持0.25。公开定长struct新增字段，所有树内和外部调用方必须整体重编译；默认1与层0豁免使旧行为和两个golden哈希不变。

Task 2七类变异（第4类双向）均RED并精确恢复，最终focused **4/4 PASS**、直接animation **61/61**。本项只交付独立单位区间乘子；**原始越界/NaN/±Inf数值parity、每层FIFO/多动画队列、完整五因子权重链（含全局multilayer、动态blending和transition）、动态参考差分及完整CryAnimation/CryENGINE parity**继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：阶段C的二值multilayer门控

`d26b0bd0afc668cc51838cf957cd37d9f68bda46` 为每层增加固定 `bool disable_multilayer` 和 `anim_layer_set_multilayer_disabled`。有效层 **0–15** 仅修改目标层；NULL或非法层原子失败。初始化全部为 **false**，只有层0的flag控制层1–15，其他层flag不影响权重。公开定长struct再次变化，所有树内和外部调用方必须整体重编译。

层0基础层保留，非基础层在additive-weight乘法后接受0/1门控，override与additive共用。手算场景在允许、禁用、恢复时分别为override **5/4/5**、additive **6/4/6**，并与layer/additive weight、mask和crossfade组合。play重置目标flag，stop和crossfade保持；crossfade中点/完成后为 **6/8**。Task 2八类变异（第4类双向）均RED并恢复，最终focused **4/4 PASS**、直接animation **64/64**，默认输出和两个旧golden不变。

本项不交付**多基础动画的transition-weighted分数汇总、from/to独立flags、任意浮点multilayer setter、动态blending、transition/FIFO与多动画队列、动态参考差分或完整CryAnimation/CryENGINE parity**。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：阶段C的线性layer blend包络

`22fb25004f305dd0b4896a2621d5633b3bb0a5e2` 为层1–15增加独立 `layer_blend`/`layer_blend_time` 和 `anim_layer_fade_in`/`anim_layer_fade_out`。NULL、层0/16+、负duration、NaN和±Inf在写入前原子拒绝；fade-in保留当前blend并复用play语义，fade-out保留clip、time、weight、additive weight、mask、multilayer flag及clip-crossfade状态，只把active设为false并记录duration。公开定长struct再次变化，所有树内和外部调用方必须整体重编译。

求值在跳过采样前更新非基础层包络：`time=max(duration,0.00001)`，active增 `dt/time`、inactive减 `dt/time`，再clamp到 **[0,1]**。fade-out到零当帧仍采样并推进time，后续帧跳过且time冻结；duration=0在dt=0不变，正dt到端点。最终有效权重为clamp后的layer weight乘additive weight和layer blend，再接受既有层0 multilayer门控，override/additive均生效，层0不更新也不乘该包络。

手算序列覆盖fade-in **4/5/6/8** 与blend **0/0.25/0.5/1**、fade-out **7/6**、中途从0.5恢复后到 **0.75/7**，以及clip-crossfade中点10在fade-out后为 **9.25**、到零后4；零duration additive为 **6→4**。旧play/stop、fresh crossfade和locomotion显式迁移为即时1/0与time=0，旧输出和两个golden保持。Task 2九类变异（第7类双向、第8类三个旧入口分别）均RED并恢复，最终focused **4/4 PASS**、animation **68/68**、locomotion **8/8**。

**基础层fade、负duration、per-animation transition、多动画FIFO与到零队列移除、动态参考差分及完整CryAnimation/CryENGINE parity**继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：阶段C的两项顺序动画队列

`4db9474d6242617b9db76bea57bd7e3c7329f10d` 为每层增加一个固定待播项及 `anim_layer_queue_clip`/`anim_layer_queue_count`。有效层0–15的当前项由 `active || weight>0` 判定，count只报告0/1/2；空层首项立即play，第二项保存clip/speed/loop，第三项原子拒绝。公开定长struct再次变化，所有树内和外部调用方必须整体重编译，没有动态分配。

looping不自动推进；非循环到尾先交付旧结尾事件和姿态，再完成全局fade-done，最后推进到time=0的新项，新姿态下次求值可见。fade-out到零有待播项时推进，无待播项时weight/count归零并冻结后续旧time。play/stop清待播项，fade-in/fade-out/crossfade保留，locomotion清除层对待播项；旧输出和两个golden保持。

Task 2九类变异均RED并恢复，最终focused **4/4 PASS**、animation **72/72**、locomotion **9/9**。**八项活动队列容量、同时活动多动画、delay/repeat/start-after flags、独立per-animation transition、deferred queue、动态参考差分及完整CryAnimation/CryENGINE parity**继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：阶段C的动态顺序FIFO存储

`415341cc9ca84ffffb5f6c84b8affb1e540e5d8c` 在两项顺序队列后增加 `AnimQueuedClip` 动态尾队列。前两项仍走当前项和内联首待播项且不分配，第三项起几何扩容；逻辑顺序为当前项、内联项、tail 0..count，count包含全部有效项。每次求值只提升内联队首，tail 0补入内联并左移余项，speed/loop不丢失。

play/stop/locomotion清逻辑队列并复用容量，fade/crossfade保留完整FIFO，destroy释放16层尾指针。OOM和溢出原子失败；拥有状态不得浅拷贝后分别销毁，公开struct变化要求整体重编译。生产库无分配测试钩子，`test_animation` 独占OOM与尺寸上限注入。

最终focused **4/4 PASS**、animation **82/82**、locomotion **9/9**；九类变异和三项审查补测变异均RED后精确恢复。**八项活动执行窗口及transition权重、同时活动动画、复杂flags、独立transition、deferred queue、动态参考差分及完整CryAnimation/CryENGINE parity**继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：阶段C的FIFO超16项性能告警

`9bf9ffd8fe103489ab3098eff21495544b0d6a12` 在动态FIFO成功追加后按完整逻辑条数执行 `count>16`：16项静默，17项起每次成功追加一条WARN；OOM、溢出和非法调用不告警，129项仍成功且不增加ERROR/FATAL。消息保留Cry参考文本和实际条数，不改变容量、求值或所有权。

真实LogSink验证17..129共 **113** 条WARN、OOM后重试和最后129条消息。最终focused **4/4 PASS**、animation **83/83**、locomotion **9/9**；四类变异均RED后恢复。模型资源路径前缀未伪造，八项活动执行窗口、同时活动动画、复杂flags、独立transition、deferred queue和完整parity继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：阶段C的两项活动override transition

`ea62175676b1b1fac10ce0459203a0fc0c1d6fcb` 提供两项同时活动的clip及 `anim_layer_queue_transition/active_count`。第二项无delay立即活动，priority使用fabs(dt)、负/零trans time规则和Cry shaping；手算输出4.4/6/8。两项独立time/event/TRS采样，p完成或旧到尾后保留新time提升，普通顺序待播不计活动。

第三项、additive、无pose和同层fade/crossfade冲突原子拒绝，play/stop/locomotion清理。最终focused **4/4 PASS**、animation **88/88**、locomotion **10/10**；覆盖非零time TRS、正/反loop-wrap、完整周期事件和九类变异。

本项不关闭完整八项窗口：**三到八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue和完整parity**继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：阶段C的三项活动override transition

`80f903124745ba5b162281a0889f5ff8ef288987` 在动态尾项保存第三项独立元数据，active_count最大3。三项按Cry顺序缩放、shaping和归一化，手算72/7和8.4；独立time/event/TRS，逐帧只出一个队首，提升保留第三项全部元数据。OOM、第四项、zero-weight和预淡出均有直接测试。

`beb483832c725e4755b847d311832ea1bed9fb3a` 解耦第二项lookup与第三项采样，缺失第二项以seeded pose参与，第三项仍有效。最终focused **4/4 PASS**、animation **95/95**、locomotion **10/10**；十类变异均RED后恢复。

**四到八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue和完整parity**继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-29）：阶段C的四项活动override transition

`6a201d32ee987be17bd087ed7b0679b1f521dfa4` 在既有动态尾项的tail 1保存第四项独立元数据，active_count最大4，第五项原子拒绝。第四项正常复用容量，强制扩容OOM保持完整state和旧tail内容；四项raw按1-p3缩放先前项后分别shaping并归一化，手算 **14.75** 和 **12.4**。四项独立time/event/TRS，逐帧只出一个队首，第四项左移并保留全部元数据。

zero-weight继续推进，预淡出no-pose不复活；缺失第二/第三项clip仍采样第四项，缺失第四项使用seeded pose，旧两项、三项及普通FIFO不变。最终focused **4/4 PASS**、animation **103/103**、locomotion **10/10**；十一类变异均RED后精确恢复，`1d0c8528` 的深快照只补强原子性观测。

**五到八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：阶段C的五项活动override transition

`00f440e5fd30f47377603a171075bafdc5d07a76` 在既有动态尾项的tail 2保存第五项独立元数据，active_count最大5，第六项原子拒绝；`86d0ee8d4ac3cb6ca9daf8bacc4b86ba85565861` 修正完成帧第五项time推进。第五项正常复用容量，强制扩容OOM保持完整state和两项深尾heap快照；五项raw按1-p4缩放先前项后分别shaping并归一化，手算 **67196/3553** 和 **16.4**。五项独立time/event/TRS，逐帧只出一个队首，第四/第五项左移并保留全部元数据。

zero-weight继续推进，预淡出no-pose不复活；缺失第二/第三/第四项clip仍采样第五项，缺失第五项使用seeded pose，覆盖 **16346/3553**、**6378/3553** 和nlerp，旧两项、三项、四项及普通FIFO不变。最终focused **5/5 PASS**、animation **117/117**、locomotion **10/10**、AIM **5/5**；十二类变异均RED后精确恢复，第六项覆盖使用三项深尾heap快照，OOM变异只进入第五项扩容提交路径。

**六到八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放；动态参考差分与真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：阶段C的六项活动override transition

`66825c6912fde0d64b7c8bcbb060e0808c7ad1ad` 在既有动态尾项的tail 3保存第六项独立元数据，active_count最大6，第七项原子拒绝。第六项正常复用容量，强制扩容OOM保持完整state和三项深尾heap快照；六项raw按1-p5缩放先前项后分别shaping并归一化，手算 **19547474/851309** 和 **20.4**。六项独立time/event/TRS，逐帧只出一个队首，第四/第五/第六项左移并保留全部元数据。

zero-weight继续推进，预淡出no-pose不复活；缺失第二/第三/第四/第五项clip仍采样第六项，缺失第六项使用seeded pose，覆盖 **4600399/851309**、**3061443/1702618** 和nlerp；完成帧覆盖24、scale 3和180°Z。旧两项、三项、四项、五项及普通FIFO不变。最终focused **5/5 PASS**、animation **124/124**、locomotion **10/10**、AIM **5/5**；十三类变异均RED后精确恢复，no-pose time/priority/active/blend分别由单点变异覆盖，第七项覆盖使用四项深尾heap快照，OOM变异只进入第六项扩容提交路径。

**七到八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放；动态参考差分与真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：阶段C的七项活动override transition

`294b59f2d273fcef0fcf030e343a373813147d9c` 在既有动态尾项的tail 4保存第七项独立元数据，active_count最大7，第八项原子拒绝。第七项需要容量4到8的增长并保留旧尾字节，强制扩容OOM保持完整state和四项真实深尾heap快照；七项raw按1-p6缩放先前项后分别shaping并归一化，手算 **18218740720/675361351** 和 **24.4**。七项独立time/event/TRS，逐帧只出一个队首，第四/第五/第六/第七项左移并保留全部元数据。

zero-weight继续推进，预淡出no-pose不复活；缺失第二/第三/第四/第五/第六项clip仍采样第七项，缺失第七项使用seeded pose，覆盖 **4192949070/675361351**、**1214814876/675361351** 和nlerp；完成帧覆盖28、scale 3和180°Z。普通FIFO七项active_count仍为1，旧两项至六项及普通FIFO不变。最终focused **5/5 PASS**、animation **131/131**、locomotion **10/10**、AIM **5/5**；十四类共16个有效变异轮均RED后精确恢复，no-pose time/priority/active/blend分别由单点变异覆盖，第八项覆盖使用五项真实深尾heap快照，OOM变异只进入第七项扩容失败提交路径。

**第八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放；动态参考差分与真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-30）：阶段C的八项活动override transition

`5e7ce59f177340171ff2d77706413ada9929f66b` 在既有动态尾项的tail 5保存第八项独立元数据，active_count最大8，第九项原子拒绝；`bbea92c28b075986d1f7fb2b52230940061534f6` 仅将八项raw/shaping中间精度改为double，二至七项保持f32。第八项正常直接复用capacity 8，下一次realloc故障注入证明不分配且pointer/capacity不变；强制capacity 5的OOM保持完整state和五项真实深尾heap快照，重试成功。八项raw按1-p7缩放先前项后分别shaping并归一化，手算 **8435512012728/272283820907** 和 **28.4**；`.25^7` shaped>0，raw0精确为0仍出队。

八项独立time/event/TRS，逐帧只出一个队首，第四至第八项左移并保留全部元数据。zero-weight继续推进，预淡出no-pose不复活；第二至第七项任一clip缺失仍采样第八项，第八项缺失使用seeded pose和weight，覆盖 **545563712583/77795377402**、**1959273819453/1089135283628** 和nlerp。完成帧覆盖32、scale 3和180°Z；普通FIFO八项active_count仍为1，旧两项至七项及普通FIFO不变。最终focused **5/5 PASS**、animation **138/138**、locomotion **10/10**、AIM **5/5**；十七类共19个有效变异轮均RED后精确恢复，第九项覆盖使用六项真实深尾heap快照，OOM变异只进入第八项扩容失败提交路径。

**additive活动、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放；动态参考差分与真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：阶段C的两项活动additive transition

`94079efc97348dfcb3f60cf24cbf227f2c329391` 复用两项override的公开API与状态布局，允许additive层第二项立即活动，active_count最大2；第三项additive及活动期mode切换原子拒绝。两项独立time/speed/loop/event/TRS，priority使用fabs(dt)和负/零trans time规则，raw 1-p/p继续经shaping和归一化；逐帧最多提升一个队首并保留第二项time和metadata。

additive两项均以neutral seed求值，override的state-local seed不变；当前或第二项clip缺失仍进入求值。手算覆盖 **7/2.5/7.5**、缺失第二项 **6.25**、缺失当前项 **6.75**、层权重组合 **6.5** 及scale **2.25**，并覆盖独立nlerp分量、mid/loop-wrap、zero-weight/no-pose和零duration/反向dt。layer weight、additive weight、layer blend之后仍由层0 multilayer门控，基层保持 **6/2**。旧override和FIFO回归保持通过。

Task 2十二类有效变异均实际目标RED并精确恢复，目标短路时以临时探针补充output/TRS/event/scale/nlerp与完整state证据，日志在 `build-animation-two-active-additive/task2-mutations/`。恢复后focused **5/5 PASS**、animation **145/145**、locomotion **10/10**、AIM **5/5**，生产与Task 1正式测试diff为0。**三至八项additive、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放；动态参考差分与真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-30）：阶段C的三项活动additive transition

`72fa4f869df48b1df9f4805d00f2e6b532448eb5` 以空tail的ADDITIVE例外和OVERRIDE-only守卫交付最多三项活动，第四项ADDITIVE原子拒绝；公开布局与动态FIFO所有权不变。三项独立time/speed/loop/event/TRS，第三项使用additive-neutral seed而OVERRIDE保留state-local seed；三项raw经shaping/归一化得到 **1/7、1/7、5/7**，输出 **477/56、25/7**，逐帧 **3→2→1** 后为 **73/8、4**。

第三项缺失、第二项缺失和当前项缺失分别为 **44/7、15/7**，**465/56、24/7**，**473/56、25/7**；第三项time/event/TRS、mid/loop-wrap、首次扩容OOM深尾快照、zero-weight/no-pose、零duration/反向dt均有直接回归。每次求值只提升一个队首并保留第三项metadata。layer/additive/blend/multilayer顺序输出 **813/112、39/14**，基层保持 **6/2** 和identity，旋转使用独立nlerp分量；旧两项ADDITIVE、OVERRIDE及FIFO不变。

Task 2十三类所需RED目标均逐项取得，天然不敏感项与未触及字段单列PASS不变量并精确恢复，日志在 `build-animation-three-active-additive/task2-mutations/`。恢复后focused **5/5 PASS**、animation **152/152**、locomotion **10/10**、AIM **5/5**，生产与Task 1正式测试diff为0。**四至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放；动态参考差分与真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。



## 补充（2026-12-30）：阶段C的四项活动additive transition

`e4980f11e4789e464bf42345aa683aa6c7c3736f` 以tail 1交付最多四项ADDITIVE活动，第五项ADDITIVE原子拒绝且完整state与两项深尾字节不变；OVERRIDE-only守卫、公开布局和动态FIFO所有权不变。正常第四项复用capacity 4、pointer不变且realloc为0，强制capacity==count的第四项OOM保持完整state、pointer/capacity/count与旧尾字节，重试成功；OVERRIDE第五项仍活动。

四项独立time/speed/loop/event/TRS，第四项使用additive-neutral seed而OVERRIDE保留state-local seed。四项raw经shaping/归一化得到 **1/32、1/32、5/32、25/32**，输出 **2677/256、75/16**，逐帧 **4→3→2→1** 后为 **11、5**。第四/第三/第二/当前项缺失分别为 **1677/256、75/32**，**319/32、35/8**，**2665/256、149/32**，**2673/256、75/16**；第四项time均为 `.03125`。bone1保持 **6/2/90°Z**，公开nlerp首帧z/w **0.1394800533/0.9902248809**、最终 **0.0970662752/0.9952779201**。

逐帧只提升一个队首并保留第四项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight/no-pose继续且不复活，mid、loop/reverse-wrap和完整周期事件、零duration/反向dt均有回归。layer/additive/blend/multilayer顺序输出 **4213/512、107/32**，基层保持 **6/2**、identity和bone1旋转；旧两项/三项ADDITIVE、OVERRIDE及FIFO不变。

Task 2十三类27个有效变异轮均目标RED并精确恢复，两轮弱变异PASS与两轮排除探针单列；天然不敏感和未触及字段只记PASS不变量。恢复后focused **5/5 PASS**、animation **159/159**、locomotion **10/10**、AIM **5/5**，注册 **704**，生产与Task 1正式测试diff为0，日志在 `build-animation-four-active-additive/task2-mutations/`。**五至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放；动态参考差分与真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-30）：阶段C的五项活动additive transition

`dc8c3f056e3bf2fabf75b98a61b3ec334b27d86c` 以tail 2交付最多五项ADDITIVE活动，第六项ADDITIVE在分配前原子拒绝且完整state与三项深尾字节不变；OVERRIDE-only守卫、公开布局和动态FIFO所有权不变。正常第五项复用capacity 4、pointer不变且realloc为0，强制capacity==count的第五项OOM保持完整state、pointer/capacity/count与两项深尾字节，重试成功；OVERRIDE第六项仍活动。

五项独立time/speed/loop/event/TRS，第五项使用additive-neutral seed而OVERRIDE保留state-local seed。五项raw经shaping/归一化得到 **25/3553、25/3553、113/3553、565/3553、2825/3553**，输出 **43968/3553、20352/3553**，逐帧 **5→4→3→2→1** 后为 **103/8、6**。第五/第四/第三/第二/当前项缺失分别为 **196369/28424、9052/3553**，**41143/3553、18657/3553**，**348919/28424、20126/3553**，**87861/7106、20327/3553**，**87911/7106、20352/3553**；第五项time均为 `.015625`。bone1保持 **6/2/90°Z**，公开nlerp首帧z/w **0.2420905894/0.9702536506**、最终 **0.2634702856/0.9646675120**。

逐帧只提升一个队首并保留第五项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight/no-pose继续且不复活，mid、loop/reverse-wrap和完整周期事件、零duration/反向dt均有回归。layer/additive/blend/multilayer顺序输出 **32643/3553、13729/3553**，基层保持 **6/2**、identity和bone1旋转；旧两项至四项ADDITIVE、OVERRIDE及FIFO不变。

Task 2十三类19个有效变异轮均目标RED并精确恢复，PASS不变量独立记录；类6的 **5→4→3→2** 中间active_count/current clip均为RED，终端 `step5.active_count` 和 `step5.current_clip` 的1/clip 5收敛为PASS不变量；普通第六项acceptor的旧三项深尾PASS，独立提交覆盖旧tail子变异取得深尾RED，缺失第五项弱drop与有效transition-drop分组举证。一个崩溃的count-precommit版本保留并排除，替换轮覆盖count/retry且正常结束。恢复后focused **5/5 PASS**、animation **166/166**、locomotion **10/10**、AIM **5/5**，注册 **704**，生产与Task 1正式测试diff为0，日志在 `build-animation-five-active-additive/task2-mutations/`，验证器实测 **13 classes + 19 rounds + 0 findings**。**六至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放；动态参考差分与真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：阶段C的六项活动additive transition

`e2516b3fc3c17d77f0d599a3de5cef66dd9b4357` 以tail 3交付最多六项ADDITIVE活动，第七项ADDITIVE在分配前原子拒绝且完整state与四份深尾字节不变；OVERRIDE-only守卫、公开布局和动态FIFO所有权不变。正常第六项复用capacity 4、pointer不变且realloc为0，强制capacity==count的第六项OOM保持完整state、pointer/capacity/count与三份深尾字节，重试成功；OVERRIDE第七项仍活动。

六项独立time/speed/loop/event/TRS，第六项使用additive-neutral seed而OVERRIDE保留state-local seed。六项raw经shaping/归一化得到 **2825/1702618、2825/1702618、12025/1702618、54353/1702618、271765/1702618、1358825/1702618**，输出 **97155217/6810472、11476355/1702618**，逐帧 **6→5→4→3→2→1** 后为 **59/4、7**。第六/第五/第四/第三/第二/当前项缺失分别为 **24798171/3405236、2341115/851309**，**179363359/13620944、611135/100154**，**96068157/6810472、332744/50077**，**194009809/13620944、673665/100154**，**97138267/6810472、5736765/851309**，**97149567/6810472、11476355/1702618**；第六项time均为 `.0078125`。bone1保持 **6/2/90°Z**，公开nlerp首帧z/w **0.1526471599/0.9882807519**、最终 **0.1282635287/0.9917401208**。

逐帧只提升一个队首并保留第六项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight/no-pose继续且不复活，mid、loop/reverse-wrap和完整周期事件、零duration/反向dt均有回归。layer/additive/blend/multilayer顺序输出 **138018049/13620944、14881591/3405236**，基层保持 **6/2**、identity和bone1旋转；旧两至五项ADDITIVE、OVERRIDE及FIFO不变。

Task 2十三类22个有效变异轮均目标RED并精确恢复，PASS不变量独立记录；类6的 **6→5→4→3→2** 中间active_count/current clip均为RED，最终active_count 1/current clip 6收敛为PASS不变量；正确第七项拒绝的旧四份深尾与未移动pointer为PASS，独立覆盖旧tail子变异取得深尾RED，缺失第六项弱drop与有效transition-drop分组举证。一个后续SEGFAULT的retry-corruption保留并排除，限定第六项ADDITIVE OOM的替换轮完整结束。恢复后focused **5/5 PASS**、animation **173/173**、locomotion **10/10**、AIM **5/5**，注册 **704**，生产与Task 1正式测试diff为0，日志在 `build-animation-six-active-additive/task2-mutations/`，显式manifest验证器实测 **13 classes + 22 rounds + 13 exclusions + 0 findings**。**七至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放；动态参考差分与真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：阶段C的七项活动additive transition

`ea2c5654ef701f2a18618286c3d2fd9233b5952b` 以tail 4交付最多七项ADDITIVE活动，第八项ADDITIVE在分配前原子拒绝且完整state与五份深尾字节不变；OVERRIDE-only守卫、公开布局和动态FIFO所有权不变。自然第七项从4/4单次扩容4→8、realloc为1并保留旧四项字节，强制第七项扩容OOM保持完整state、pointer/capacity/count与四份深尾字节，重试成功；OVERRIDE第八项仍活动。

七项独立time/speed/loop/event/TRS，第七项使用additive-neutral seed而OVERRIDE保留state-local seed。七项raw经shaping/归一化得到 **271765/675361351、271765/675361351、1121525/675361351、4773925/675361351、21578141/675361351、107890705/675361351、539453525/675361351**，输出 **87233384943/5402890808、5230046531/675361351**，逐帧 **7→6→5→4→3→2→1** 后为 **133/8、8**。第七/第六/第五/第四/第三/第二/当前项缺失分别为 **20689917659/2701445404、1993325381/675361351**，**79681035593/5402890808、4690593006/675361351**，**21511646797/1350722702、5143733967/675361351**，**87042427943/5402890808、5215724756/675361351**，**43602673409/2701445404、5227803481/675361351**，**87230123763/5402890808、5229774766/675361351**，**87232297883/5402890808、5230046531/675361351**；第七项time均为 `.00390625`。bone1保持 **6/2/90°Z**，公开nlerp首帧z/w **0.0830484342/0.9965455120**、最终 **0.0651221584/0.9978772993**。

逐帧只提升一个队首并保留第七项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight/no-pose继续且不复活，mid、loop/reverse-wrap和完整周期事件、零duration/反向dt均有回归。layer/additive/blend/multilayer顺序输出 **119650729791/10805781616、6580769233/1350722702**，基层保持 **6/2**、identity和bone1旋转；旧两至六项ADDITIVE、OVERRIDE及FIFO不变。

Task 2十三类23个有效变异轮均目标RED并精确恢复，显式manifest验证 **13 classes + 23 rounds + 1 exclusion + 8 PASS invariant groups + 0 findings**，24项负向自测通过；class 2同一state-local-seed变异在缺失第七项时另取得neutral position **20689917659/2701445404**、scale **1993325381/675361351** RED；主场景全通道bone0 TRS、首末公开旋转及缺失场景time/event均为PASS不变量。类6的 **7→6→5→4→3→2** 中间active_count/current clip均为RED，最终active_count 1/current clip 7收敛为PASS不变量。class 10普通acceptor的旧五份深尾与未移动pointer为PASS，独立覆盖旧tail子变异另取得五份深尾RED；class 11未触及字段及OVERRIDE清零均单列PASS，缺失第七项position-only弱变异单独排除，有效transition-drop取得position/scale/time RED。无效或崩溃试跑不计证据。恢复后focused **5/5 PASS**、animation **180/180**、locomotion **10/10**、AIM **5/5**，注册 **704**，生产与Task 1正式测试diff为0，日志在 `build-animation-seven-active-additive/task2-mutations/`。**八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放；动态参考差分与真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：阶段C的八项活动additive transition

`824ef510390e8111fb91e142adb6ef1acae761e6` 以tail 5交付最多八项ADDITIVE活动，active_count最大8；第九项ADDITIVE在分配前原子拒绝且完整state与六份深尾字节不变，OVERRIDE-only守卫、公开布局和动态FIFO所有权不变。正常第八项复用capacity 8、pointer不变且realloc为0；强制 `capacity==count==5` 的第八项OOM保持完整state、pointer/capacity/count和五份深尾字节，重试成功并增长到capacity 10。OVERRIDE第八项仍接受而第九项拒绝，旧两至七项ADDITIVE、二至八项OVERRIDE及FIFO保持兼容。

八项独立time/speed/loop/event/TRS，第八项使用additive-neutral seed，OVERRIDE保留state-local seed。八项raw `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7),p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7),p2(1-p3)(1-p4)(1-p5)(1-p6)(1-p7),p3(1-p4)(1-p5)(1-p6)(1-p7),p4(1-p5)(1-p6)(1-p7),p5(1-p6)(1-p7),p6(1-p7),p7` 经shaping/归一化得到 **107890705/1089135283628、107890705/1089135283628、438356945/1089135283628、1809019825/1089135283628、7700341025/1089135283628、34805541433/1089135283628、174027707165/1089135283628、870138535825/1089135283628**，输出 **157029654930259/8713082269024、2381161824089/272283820907**，公开nlerp首帧z/w **0.0430188721/0.9990742598**；逐帧 **8→7→6→5→4→3→2→1** 后为 **37/2、9** 与 **0.0326840182/0.9994657348**。bone1保持 **6/2/90°Z**。

第八/第七/第六/第五/第四/第三/第二/当前项缺失分别为 **70015801347759/8713082269024、3433677545581/1089135283628**，**71118649910617/4356541134512、605748646669/77795377402**，**154593267029949/8713082269024、9350619589191/1089135283628**，**39151534043471/2178270567256、339065926152/38897688701**，**22422470591037/1244726038432、9519220236881/1089135283628**，**11215621143331/622363019216、680269327319/77795377402**，**157028360241799/8713082269024、9524539405651/1089135283628**，**157029223367439/8713082269024、2381161824089/272283820907**，第八项time均为 `.001953125`。逐帧单项提升保留第八项全部metadata，OVERRIDE清零语义不变；zero-weight/no-pose继续且不复活，mid、loop/reverse-wrap和完整周期事件、零duration/反向dt均有回归。layer/additive/blend/multilayer顺序输出 **209308148544403/17426164538048、2925729465903/544567641814**，基层保持 **6/2**、identity和bone1旋转。

Task 2十三类19个有效变异轮均目标RED并精确恢复，9个命名exclusions不计证据。class 6终态active_count 1/current clip 8与 **37/2、9** 为PASS；class 8缺失neutral position零贡献为PASS，scale/time及主输出取得RED；class 10普通acceptor的旧六份深尾和未移动pointer为PASS，独立第九项提交覆盖取得六份深尾RED；class 11 count/retry及未触及字段分别记录RED/PASS，OVERRIDE清零为PASS。每轮临时探针加正式套件为188项，CTest精确exit 8、locomotion/AIM PASS，同探针恢复控制188/188。显式manifest派生 **13 classes + 19 rounds + 9 exclusions + 0 findings**，34项自测（33项负向及1个有效fixture）通过；逐轮证据在 `build-animation-eight-active-additive/task2-mutations/`。恢复后focused **5/5 PASS**、animation **187/187**、locomotion **10/10**、AIM **5/5**，注册 **704**，生产与Task 1正式测试diff为0。

新anchor `fill_bind_pose(eighth_pos, eighth_rot, eighth_scl, bc);` 由上述Task 1生产提交首次引入，既有两至七项ADDITIVE anchor未改。合同-only RED唯一finding为缺 `824ef510` 第102行，计数 **101 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **102 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **102 rows + 0 findings**。本项只有source-derived与unit/CTest证据；**复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放，未运行完整704、sanitizer、fuzz、Task 3或远端门禁，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


八项活动additive实际恢复记录验证修正（2026-12-31，fix 1/5）：恢复后hash不再由baseline字段自证。runner实测当前两文件并同步status与独立 `restoration.json`；validator要求每轮实际记录存在、顶层结构精确、两个受保护hash键完整且无额外键、baseline/status/记录一致、flag为true，并独立重算当前文件hash。缺失、损坏、部分/额外键、false、错误轮名和当前文件漂移均被拒绝。新增8个保持status不变的负向用例后自测 **33/33（32负向+1有效fixture）**，19轮真实记录及当前文件复验 **13 classes + 19 rounds + 9 exclusions + 0 findings**。生产与Task 1正式测试未改，完整parity及长期边界保持开放。


八项活动additive容量修复后证据再生成（2026-12-31）：原始19轮包未改写，历史完整保留在 `build-animation-eight-active-additive/task2-mutations-pre-capacity-fix/`；再生成前current-file验证为 **19 stale-hash findings**。新 `task2-mutations/` 基于 `9f17d121b2a97fc49f5d35f0aca690bd1ff2e606` 和 `g_clips[9]`，`engine/src/animation/animation.c` SHA-256为 `e6832339bf876eb8580a25ec6f174289f28924e2ea16e25be2406d28e8b8a751`，`engine/tests/test_animation.c` 为 `0f3ac306e1d4531e58795c5fb9d94df828dd9a18a05d07d8e47ce2c705b30530`。无 `--only` 过滤重跑19轮（55.02秒）均取得目标RED、CTest exit 8、PASS-control 188/188并精确恢复；当前validator输出 `validated_classes=13 validated_rounds=19 exclusions=9 findings=0`，34项自测（33项负向及1个有效fixture）全部OK。当前证据保留在 `build-animation-eight-active-additive/task2-mutations/`。


## 补充（2026-12-31）：当前项 repeat-last-key 状态与队列组合

`c28becc788c7467df19921cf45e60386f2a32ac3` 交付逐层显式opt-in的 `repeat_last_key`、`repeat_count` 和setter，默认false/0；NULL/越界层原子失败，有效设置只写目标层并清count。非循环正duration下，正向严格越过尾端保持最后key，反向严格越过首端保持第一key并锁存1；恰好端点不锁存，零/负duration、缺失clip、零speed/dt不虚构完成。loop优先并清count。普通FIFO及活动transition旧尾端不因结束提升，fade-out和transition weight=0仍释放；play/stop/FIFO与transition提升/crossfade/locomotion清count而保留配置。新增公开字段改变定长 `AnimationLayer`/`AnimBlendState` 布局，所有调用方必须整体重编译。

七项新测试覆盖API/原子性、正反向与loop、生命周期、FIFO/fade、transition及精确边界。Task 3八类18个有效变异轮覆盖锁存、loop、visible/zero-weight FIFO、fade释放、transition完成、play/提升、三种crossfade、两层locomotion、setter/default及严格/无效duration，均取得目标RED并逐轮恢复四文件SHA-256。恢复后生产与正式测试diff为0，直接animation **195/195**、locomotion **10/10**、AIM **5/5**，focused **5/5 PASS**；每轮四个非animation focused CTest及locomotion/AIM均PASS。证据在 `build-animation-repeat-last-key/task3-mutations/`。合同-only RED为 **102 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN为树半 **103 delivered + 14 open + 32 kept + 9 documents + 0 findings**、Git半 **103 rows + 0 findings**。

本项只有source-derived与unit/CTest证据，未运行完整CTest、sanitizer、fuzz、archive、Task 4或远端门禁。**repeat-last-key已交付；start-after仍开放**。自动flags、独立per-animation flags、deferred queue、动态Cry参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity保持开放；Snowflake pin及QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：内联 start-after 的 pending 状态与队列组合

`467d227be51e3ebbfdbcec4030fc1aa6e8dc9b27` 交付 `anim_layer_queue_start_after` 和层尾 `queued_start_after`。非空层的内联后继pending时计一个queue_count、不计active_count，后继time/priority/event不推进；前项loop或已有repeat_count时，下一次evaluate帧首进入既有活动transition。本帧刚形成count不提前激活，loop前项不会卡死，激活后清count也不会重新pending。无repeat非循环前项到尾走既有FIFO首项提升，后继从time0/count0开始。空层首项与旧无delay入口仍立即激活，既有活动tail不变。

pending与普通FIFO、即时transition、重复start-after、fade-in/out、mode及crossfade冲突且保持原子性；play/stop/locomotion负责清理。ADDITIVE后继激活继续使用neutral-seed与既有shaping。公开定长`AnimationLayer`/`AnimBlendState`布局变化要求所有树内和外部调用方整体重编译，`g_clips[9]`未变。

六项新测试和Task 2十类 **24** 个有效变异轮覆盖repeat永不/提前激活、冻结time/priority/event、loop、激活不退回、无repeat回退、两种计数、七个独立守卫、三类生命周期清理、活动tail/旧入口以及ADDITIVE两条路径。每轮均build成功并取得命名animation RED/exit 1，三项CTest exit 8，locomotion **10/10**、AIM **5/5**保持PASS；目标RED/PASS、diff、原始日志/状态和四文件SHA-256恢复记录均在 `build-animation-start-after/task2-mutations/`。最终animation **201/201**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，生产与正式测试相对Task 1 diff为0。合同-only RED为 **103 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN为树半 **104 delivered + 14 open + 32 kept + 9 documents + 0 findings**、Git半 **104 rows + 0 findings**。

本项只有source-derived与unit/CTest证据，未运行完整CTest、sanitizer、fuzz、archive、Task 3完整门禁、动态参考差分或远端门禁。**内联start-after后继已交付；tail链start-after与通用逐动画flags仍开放**。start-at-keytime、idle/move flags、deferred queue、自动flags、真实GPU、多平台实体机、QNX、`#326` 和完整parity保持开放；Snowflake pin及QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：阶段C的内联 start-at-keytime pending 与后继 seek

`b2a5a79d97138a0aaab4e2186932bfadf9f75157` 交付 `anim_layer_queue_start_at_keytime` 和层尾 `queued_start_at_keytime/queued_keytime`。已有当前项的第一个内联后继pending时计queue_count、不计active_count，priority为0且不采样/发事件；帧首物化后继 `keytime*duration` seek，并以前项归一化位置执行 `atold<key && atnew>key`，其中 `atold=atnew-0.000001f`。精确等于、大步进和反向不激活，loop可继续等待近端命中，key=0且speed=0不伪造完成。

激活复用既有活动transition和ADDITIVE neutral-seed/shaping，后继从keytime位置推进并只触发该位置之后的事件。无repeat非循环前项到尾走既有FIFO提升并保留time3。普通FIFO、即时transition、start-after、重复keytime、fade/mode/crossfade及活动tail冲突原子拒绝；play/stop/locomotion清flag/keytime，旧start-after与无delay行为保持。公开定长`AnimationLayer`/`AnimBlendState`布局变化要求所有树内和外部调用方整体重编译，`g_clips[9]`未变。

六项新测试与Task 2十类 **24** 个有效变异轮覆盖上述行为，轮次按类为 **2/2/2/2/2/3/4/3/2/2**。每轮build成功并取得命名animation RED/exit 1，三项CTest exit 8，locomotion **10/10**、AIM **5/5**保持PASS；逐轮RED/PASS、diff、原始日志/状态和四文件SHA-256恢复均在 `build-animation-start-at-keytime/task2-mutations/`。最终animation **207/207**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，生产与正式测试相对Task 1 diff为0。

合同-only RED为 **104 delivered + 14 open + 32 kept + 9 documents + 1 finding**，仅缺第105行。其后误选不存在的 `&&` anchor形式，两半各出现一次literal-not-found finding；根因是文档anchor选择错误，并非生产行为缺失。现统一采用实际稳定条件 `if (L->queued_start_at_keytime) {`，pickaxe仅返回Task 1 `b2a5a79d97138a0aaab4e2186932bfadf9f75157`；更正后树半 **105 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **105 rows + 0 findings**，生产、正式测试、四文件hash和两个validators未改。内联keytime已交付；**空层首项seek、tail/通用flags、idle/move、deferred queue、自动flags、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity保持开放**；Snowflake pin及QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：空层首项 initial keytime 状态与一次性物化

`11e80d363091a532babf90c3d9a825330d9aa83d` 交付 `CRY-ANIM-INITIAL-KEYTIME-001`。空层首项立即active，`has_queued_clip=false`，queue/active count均为1；独立 `initial_keytime_pending/initial_keytime` 与queued后继隔离，也不构成delay/transition。非空keytime仍写queued字段，start-after和无delay路径不写initial。首次evaluate仅执行一次 `keytime*当前正duration` seek并清pending/value，后续从key位置推进；`prev_time` 在物化后取得，dt=0不产生pre-key事件，正dt只产生实际跨过的key后事件。

缺失clip和零duration均在time=0消费pending，之后有效clip不会再次seek；ADDITIVE首项复用neutral-seed，6+2与下一步8.25的公开输出保持手算合同。play/fade-in/普通提升、stop、instant crossfade、gradual fade_done、跨层旧fade提交及locomotion两层都清initial；未提交fade保留from clip的首次物化，tail capacity/repeat配置不变。公开定长 `AnimationLayer/AnimBlendState` 布局变化要求所有调用方整体重编译，`core_app` 与 `test_public_api_cpp20` 已在最终构建中重建，`g_clips[9]`未变。

四项新测试与Task 2六类 **20** 个有效变异轮按类 **2/2/3/2/7/4** 覆盖上述行为。每轮build成功并取得命名animation RED/exit 1，三项CTest exit 8，locomotion **10/10**、AIM **5/5**及其CTest保持PASS；逐轮RED/PASS、diff、原始日志/状态和四文件SHA-256恢复均在 `build-animation-initial-keytime/task2-mutations/`。一个波及普通no-delay的宽泛探针作为排除项保留，不计20轮。最终animation **211/211**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，生产与正式测试相对Task 1 diff为0。

合同-only RED为 **105 delivered + 14 open + 32 kept + 9 documents + 1 finding**，仅缺第106行。稳定anchor `if (L->initial_keytime_pending) {` 仅由Task 1首次引入；同步文档后树半 **106 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **106 rows + 0 findings**。证据仅为source-derived + unit/CTest，完整Task 3门禁、动态参考差分和远端验收未执行。**空层首项seek已交付；tail/通用flags、idle/move、deferred queue、自动flags、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity保持开放**；Snowflake pin及QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。
