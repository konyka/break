# 动画扩展：Morph、面部曲线与量化动画

日期：2026-11-02
分支：`cry-wave1-animation`

## 2026-12-10：全关节逐层启用与旧掩码兼容

`AnimationLayer` 新增固定 `u8 joint_enabled[ANIM_BLEND_MAX_BONES]`，八层各覆盖 0–127，无动态分配。`anim_blend_state_init()` 将全部项置 1；`anim_layer_set_joint_enabled(state, layer, joint, enabled)` 对有效输入写入 0/1 并返回 true，NULL、非法层、超出当前 `bone_count` 或 128 的关节返回 false 且不写状态。`anim_layer_joint_enabled()` 对有效输入返回实际位，对非法输入及 destroy 后的零状态返回 false。

最终混合包含条件是新启用位与旧 `bone_mask` 的逻辑与。显式 0 在旧掩码为 0 时仍禁用；旧掩码的 0=不筛选、0–63 位选择和 64–127 直通保持兼容。默认新位全 1，所以未使用新 API 的输出和跨架构 golden hash 不变。该入口对应 CryENGINE 每关节/层启用位的必要行为，不改变八层上限，也不宣称完整 virtual-layer 或真实 GPU parity。

实际 TDD 证据：缺 API 编译 RED 后实现；高关节/分层/组合场景修复前 3 项 RED，修复后 `test_animation` **45/45**、相关动画与公共 C++20 CTest **8/8**。初始化全零、删除 setter 写入、跳过新位、仅对低关节启用新位和绕过旧掩码均分别判红后恢复。完整回归、sanitizer、远端和独立评审结果只在实际取得后记录。

## 1. 目标与边界

本设计实现总设计 P4 中由动画代理负责的部分：

- 有界 morph target、权重求值，以及变形后的真实蒙皮顶点输入；
- 命名面部表情、命名曲线及确定性分段线性求值；
- 版本化 TRS 动画量化、解压、损坏输入校验及可证明的往返误差上界；
- C11、固定容量、求值/编解码热路径不分配，失败不留下部分输出。

布娃娃驱动与刚体姿态写回仍由物理代理负责，本设计不修改 `ragdoll` 或 `physics`。动画侧新增 `anim_ik_solve_unless_ragdoll` 互斥闸门：`ragdoll_active=true`，或 `IKSystem` 处于 `physics_suspended`、`physics_ragdoll_count > 0`（此时 `anim_ik_solve` 本身不求解）时返回 `false` 且不改局部 TRS；只有真正调用了求解器才返回 `true`，释放后复用既有真实 IK 求解器。不改变既有函数签名或公共结构布局，也不把固定容量的参数与 TRS 实现称为完整 CryAnimation 等价。v2 编解码器只覆盖 `AnimClip` 的静态 TRS 数据与 loop/playing 标志；含事件的 clip 会明确拒绝，避免静默丢失事件，播放游标不作为资源数据保存。

## 2. 方案取舍

### 采用：独立模块与真实顶点布局适配

新增 `morph`、`facial`、`anim_compression` 三个独立 TU。morph 适配器直接读写引擎已有的 64 字节 `SkinnedVertex`（pos3、normal3、uv2、joints u32x4、weights f32x4），测试把适配器输出送入现有 `lod_skin_positions`。优点是边界清晰、无既有 ABI 改动，并验证“先 morph、后蒙皮”的实际数据流，而非只检查权重字段。

### 不采用：把所有状态并入 Skeleton

在 `Skeleton` 内嵌入 morph、面部和压缩字节会增加每个骨架的内存占用并改变公共布局，还会把资源编解码与每帧姿态计算耦合。只有确有运行时需要才应改 skeleton，本方案无需修改。

### 不采用：动态数组或通用资源框架

按顶点数/target 数动态分配能支持任意资产，但不符合本轮固定容量和热路径不分配约束，也会引入新的所有权与失败回滚问题。调用者提供输入、输出和压缩字节存储，模块不取得其所有权。

## 3. 数据模型与容量

### 3.1 Morph

`AnimMorphSet` 保存 1 至 65,536 个顶点的共同拓扑和最多 32 个 target。每个 target 有最长 31 字节的唯一非空名称及调用者持有的 `Vec3 position_deltas[vertex_count]`；名称或 target 容量超限、空指针、非有限 delta 均返回 `false`，不追加半成品。初始化先验证顶点数再清零提交，非法初始化保持旧对象逐字节不变。

权重数量必须等于 target 数，每个权重必须有限且在 `[0, 1]`。求值公式为：

```
out[v] = base[v] + sum(target[t].position_deltas[v] * weight[t])
```

base、权重、delta 或计算结果出现 NaN/Inf 时失败。实现先完整计算并检查所有结果，再执行第二遍写出，因此失败时输出逐字节不变。无 target 是合法情况，结果是 base 的拷贝；允许输入输出原位复用。

蒙皮适配器要求输出至少 `vertex_count * 64` 字节，只改每条记录的 pos3，保留 normal、UV、joint、weight。它消费和产生的正是资产加载器、GPU 蒙皮和 `lod_skin_positions` 使用的记录布局；测试用编译期布局断言防止两套定义漂移。

### 3.2 面部

`AnimFacialLibrary` 最多包含 16 个唯一命名 expression，每个 expression 最多 8 条唯一命名 curve，每条 curve 最多 16 个关键帧。curve 通过 morph target 名称绑定，而不是持久化不稳定指针。

每个关键帧含有限时间和 `[0, 1]` 内的有限权重；时间必须非递减。求值使用分段线性插值，首、中、尾重复时间都取该时间的较晚关键帧，首帧前/末帧后保持端点。span、分子和权重插值使用 double 中间值，合法有限 f32 时间不会因中间减法溢出而产生 NaN。空 expression 输出全零权重。目标名不存在、expression 不存在、权重数组大小不等于 morph target 数、时间为非有限值时失败且输出不变。面部模块只生成权重，调用者可把它直接交给 morph 求值，不在热路径隐含分配临时权重数组。

## 4. 量化格式 v2

### 4.1 存储与版本

字节流全部按 little-endian 显式读写，不使用 packed struct 或别名强转。格式为：

- 32 字节头：magic `BANM`、version=2、header_size=32、total_size、joint_count、channel_count、duration f32、flags、payload_size、CRC32；
- 每 channel 40 字节：joint u16、path u8、interp u8、key_count u16、保留字段、min[4] f32、max[4] f32；
- 每关键帧：time u16，后跟 translation/scale 的 xyz 三个 u16 或 rotation 的 xyzw 四个 u16。

flags 仅定义 loop 与 playing 位，其余位必须为零。CRC32 依次覆盖受保护 header 的 `[0,28)` 和 payload 的 `[32,total_size)`；偏移 28 至 31 的 CRC 字段自身不参与计算，破坏该字段会因比较失败而被拒绝。解码还要求精确总长度、保留位为零、规范字段和全部通道记录边界正确，拒绝截断与尾随字节。旧版本或其他版本返回 `ANIM_CODEC_VERSION_UNSUPPORTED`，其他损坏返回 `ANIM_CODEC_CORRUPT`，调用参数或源数据非法返回 `ANIM_CODEC_INVALID`，输出容量不足返回 `ANIM_CODEC_CAPACITY` 并报告所需大小。

`joint_count` 为 1 至 128；channel 最多 64，keyframe 最多 256。零 channel 和零 keyframe channel 均合法并往返保留。joint 必须小于 joint_count，path/interp 使用显式枚举白名单而不依赖编译器的枚举底层符号。源 duration/time/value 必须有限，时间在 `[0, duration]` 内且非递减；四元数必须可有限归一化。含事件的源 clip 返回 `ANIM_CODEC_INVALID`。解码先验证整个流及所有将写出的有限值，再写 `AnimClip`，所以失败不修改调用者输出。

### 4.2 量化规则与误差上界

时间使用 clip duration 全局仿射量化到 `0..65535`。每个 translation/scale channel 按分量使用该 channel 的 min/max 仿射量化；零范围分量精确保留。rotation 先归一化，再将每个 `[-1,1]` 分量量化到 `0..65535`，解码后归一化。时间/仿射量化比例及对应解压仿射运算使用 double 中间值，避免 f32 中间舍入越过量化半步边界；四元数归一化仍使用 f32，最终资源值按 f32 输出。

令 `Q(d) = d / (2 * 65535)`，`R(M) = M * 2^-23 + 2^-149`，`B(d,M) = nextafterf(Q(d) + R(M), +infinity)`。公共辅助函数返回以下保守上界，包含 double 中间运算的微小误差、最终 f32 舍入和 subnormal 情况：

- 时间：`d = M = abs(duration)`，误差不超过 `B(d,M)`；
- translation/scale 分量：`d = abs(max - min)`，`M = max(abs(min), abs(max))`，误差不超过 `B(d,M)`；
- rotation 归一化后的角度误差上界仍为 `0.0001 rad`。四个分量各有最大 `1/65535` 的量化扰动，最坏欧氏扰动为 `2/65535`，重归一化后的角度误差小于该保守上界。

测试使用独立手算或精确量化码验证实现，不以被测辅助函数本身生成期望输出。

## 5. 错误与线程约束

所有新增对象的可变状态仅由 LogicThread 修改；输入资源与输出快照由调用者管理生命周期。模块不创建线程、不调用 RHI、不进行文件 I/O。所有循环都有上述固定上限，所有大小乘法在分配外的调用者缓冲区访问前检查溢出。求值、编码和解码不调用 `malloc/calloc/realloc/free`。

## 6. TDD 与验证

每个生产行为先有直接调用测试并观察预期 RED，再写最小实现：

1. morph 加权结果、空集合、容量、非法名称/权重/非有限值及失败原子性；
2. 64 字节顶点属性保留，并用真实 `lod_skin_positions` 验证 morph 后蒙皮位置；
3. 命名 expression/curve、端点/中点/重复时间、空 expression、容量及非法绑定；
4. codec v2 全 TRS/空通道往返与误差界，容量报告、源非有限值/越界 joint；
5. 对有效流逐字节翻转确认全部拒绝，另构造带有效 CRC 的非有限字段、越界 joint/path/channel 以穿透到语义校验；
6. 对损坏输入、非有限、容量和往返各做至少一项实际生产代码变异，确认相应测试杀死变异；
7. 普通、ASan+UBSan、TSan focused 构建均使用 `-j3`，运行新增测试和既有 `test_animation`、`test_lod_skin`；
8. 只读审查 Critical/Important 问题并修复，最后执行 `git diff --check`，写报告并提交本分支，不 push、不建 PR。

## 7. 非目标与剩余限制

- 不实现 Cry 私有 CAF/DBA 格式、运行时任意大资产、GPU morph 纹理或自动 glTF morph 导入；本轮交付的是明确有界的 CPU morph→现有蒙皮输入路径。
- 不修改资产加载器或渲染器全局生命周期；调用方需把适配器输出上传到其既有 vertex buffer。headless 测试证明真实 CPU 蒙皮消费，不声称 GPU 像素验证。
- v2 不压缩事件，含事件输入明确失败；后续格式必须升版本，不能静默改变 v2 语义。

## 补充（2026-11-20）：arm64 动画验证

arm64 lane 新增八项动画测试（37/2/10/8/13/1/1/1 例），统一选择达到九十四项，所有以动画模块为主体的已注册测试均在 arm64 QEMU 下运行（仅链接动画源码的 `test_asset_gltf`、`test_core_style_prototype` 与 core_app lifecycle locomotion/facial 测试除外）。原生与交叉 focused 均为 8/8，无新增 skip。arm64 通过只证明 CPU 路径在 arm64 构建内自洽，不证明跨架构逐位一致的动画回放，也不覆盖 GPU 蒙皮。locomotion、socket、aim 各只有单个用例。

## 跨架构逐位一致的混合（2026-11-22）

`test_animation` 新增 `blending_matches_the_cross_architecture_golden_hashes`：两个循环片段（四根骨骼带位移、旋转、缩放关键帧的 walk，和旋转两根骨骼的 lean）在两层上播放：底层满权重，加法层权重 0.35 并带骨骼掩码，第 100 帧从 walk 交叉淡入到 lean，帧时间在 0.0171 与 0.0163 秒之间交替。第 40、120、240 帧对所有骨骼的局部 TRS 位模式计算 FNV-1a 哈希，并与固定值比较。

采样与混合只用加减乘除、`sqrtf` 和 `fmodf`，IEEE 754 对它们的结果有精确规定，所以只要编译器不把乘加融合成 FMA，每个架构都应得到相同的位。因此 `animation.c`、`skeleton.c` 和 `test_animation.c` 加入了 `-ffp-contract=off` 源文件列表（与物理和数学源相同），`test_physics_determinism_contract` 也检查这三项。实测：GCC -O0/-O2/-O3 -march=native、Clang -O2/-O3 -march=native 在关闭收缩时哈希相同；Clang 打开 `-ffp-contract=fast` 后，前两个哈希改变。哈希值在 x86-64 上测得，arm64（QEMU）、macOS 和 Windows 由 CI 验证。

两骨骼 IK 随后也改为逐位一致（2026-11-22）：`anim_ik_two_bone` 的 5 处角度计算从平台 `atan2f` 改为 `math_atan2f`（只用 IEEE 加减乘除，与物理相同），`test_physics_determinism_contract` 检查动画源码不调用平台的 atan2/sin/cos/tan。新增测试 `two_bone_ik_matches_the_cross_platform_golden_hash`：一条已经弯曲的链对 64 个目标求解（可达与不可达、带 z 偏移），对输出四元数的位模式计算哈希并与固定值比较，同时要求每个可达目标都被链末端命中（误差 2e-3）。

写这个测试时发现了一个缺陷：原实现总是绕“链方向 × pole 方向”这根轴修正角度，但这些角度修正只在链所在的弯曲平面内才精确。链本来就弯曲、且弯曲平面与 pole 不一致时，末端会偏离目标：中关节偏 0.05 时最多偏 0.09，偏 0.3 时最多偏 0.5。现在已弯曲的链保留自己的弯曲平面（使 ac 转向 ab 的轴），只有笔直的链才由 pole 决定平面。修复后上述各种弯曲情况都没有偏差；去掉修复时新测试失败。原有 IK 测试使用笔直的链，所以没有发现这个问题。

## GPU 蒙皮与 CPU 参考对照（2026-11-22）

GPU 蒙皮早已实现，此前文档的“未实现”说法有误：`shaders/skinned.vert`（GL）、`skinned_vk.vert`（Vulkan）、`skinned_mrt_hlsl.vert`（D3D12）在顶点着色器中按四个关节索引和权重混合关节矩阵；`main.c` 的 `skinned_pipeline` 使用这些着色器，`skeleton_upload` 把每个关节的矩阵写成 texel buffer 的 4 列，前一帧姿态放在偏移 512 处供运动矢量使用。

缺的是证明 GPU 结果与 CPU 结果一致的测试。`test_vulkan` 新增 `tv_test_gpu_skinning_matches_cpu`：16 个四边形组成横跨裁剪空间的条带，关节 0 为单位矩阵，关节 1 平移 y+0.4，顶点权重随 x 从 0 线性变到 1。GPU 把条带渲染到 64×64 RGBA8 离屏目标，CPU 用 `lod_skin_positions`（资产加载器、LOD 误差估计使用的同一套蒙皮函数）计算参考位置。在条带内部的每一列，读回的覆盖行范围必须与 CPU 位置换算出的行范围相差不超过 1 像素（两种读回行序都接受）。然后把权重反过来再跑一次，要求条带斜率方向相反，排除“恰好对上”的情况。当前本地 Vulkan 下 112 列全部吻合，斜率 10 / -10。只把 GPU 缓冲中关节 1 的平移改成 0（CPU 参考不变）时测试失败，第 8 列读回 [22,31]，CPU 为 [24,32]。

该测试运行在 `test_vulkan` 所在的每条 GPU 通道上；本地 OpenGL 构建同样 112 列吻合。测试结束时按窗口尺寸解绑离屏目标：最初按 64×64 解绑，GL 视口残留为 64×64，后续 golden 图像 MAE 升到 41。GPU 回放不追求逐位一致，只要求光栅化结果在 1 像素以内。


## 补充（2026-12-16）：core_app 分名 clip

`run.banm` 与 `level.banm` 由 baker 同步生成，初始数据相同以保持既有 golden。core_app 分别解码，movie Character 按名称选 clip、读时长和 seek，movie 激活时保留选择；普通 locomotion 的兼容路径不变。真实修改 run 数据的测试覆盖 crossfade 期间和之后，见 `docs/design/movie_sequence.md` 第 64 节。


## 补充（2026-12-16）：分名 clip 的 GPU 验收边界

通用 Vulkan 蒙皮测试 `tv_test_gpu_skinning_matches_cpu` 通过：112 列与 CPU 参考一致，斜率 10 / -10。该结果只证明引擎的通用蒙皮函数和 GPU 路径，不证明 core_app 的 walk/run 已上屏。

core_app 正式 BSCN 仍是普通 cube，没有 SkinnedMesh；WorldObject 使用静态几何，`app_skin_pose` 只是面部/位置资源，不提供 Character clip 的关节调色板。修改 run.banm 后 CPU loco 轨迹正确变化，但 WorldObject 截图不变化，分名动画的 core_app GPU 姿势现已由 `app_skin_vertices` 和 `CoreAppSkinUpload` 交付：BSCN 顶点经 32→36 字节转换后，以局部 TRS 生成 CPU 蒙皮顶点并用 `rhi_buffer_update_region` 更新实际顶点缓冲；不再只依赖 `app_skin_pose` 资源。该路径不需要新增 SkinnedMesh 资产，也不应被误称为通用 SkinnedMesh 资产管线。


## 补充（2026-12-16）：CPU 蒙皮上传与 GPU 验收

`app_skin_vertices` 将正式 BSCN 的 32 字节顶点经 `core_app_mesh_convert_vertices` 转为 36 字节 `MeshVertex`，以单关节绑定记录调用 `lod_skin_positions`。User（对象 2）和 Chaser（对象 3）分别使用 simulation 位置与 `chaser_position` 作为基座，movie 激活时叠加 clip TRS，停止时恢复绑定姿态。隐藏实体的 draw 不存在时跳过上传，隐藏过场不再失败。

法线由 `core_app_mesh_transform_normal` 按旋转的逆转置及非均匀缩放计算，X/Y/Z 基向量和零缩放回退均有单测。Vulkan/OpenGL 的真实 walk/run 截图已产生差异，相机 hand-back 用例也保持通过。该实现是现有 cube 的 CPU 蒙皮上传路径，不是新增 SkinnedMesh 资产格式或多关节资产绑定。

2026-12-24 审查修正：位置矩阵为 `R*S` 时，法线矩阵是 `R*S^-1`，因此先对每个输入分量除对应缩放，再旋转并归一化；不再先旋转后按输出轴除缩放。`test_core_app_mesh` 现有 **5/5**，额外覆盖混合法线、非均匀缩放的 X/Z 基向量，以及变换后法线与切线垂直。

2026-12-25 复审补强：当有限大法线经上述变换后的单精度长度平方溢出时，使用 double 重新计算逆缩放、旋转和归一化，不再由 `1/sqrt(Inf)` 产生零法线。普通路径、零缩放回退及低长度阈值保持原样。新增轴向大法线和带旋转、非均匀缩放的混合大法线用例，后者以相同浮点输入及变换矩阵在 double 下计算独立参考方向；`test_core_app_mesh` 现为 **6/6**。

## 补充（2026-12-27）：Cry兼容255关节容量

旧“骨骼遮罩只能单独挑选 0–63 号关节”缺口早已由 `AnimationLayer.joint_enabled[128]` 与 `anim_layer_set_joint_enabled`/`anim_layer_joint_enabled` 的 **0–127** API 关闭；本项不是重复实现宽掩码，而是把共享骨架容量从128扩到 **255**。最终生产提交 `467bfb17be81e99a4769299a40ed370d1966a1aa` 将 `SKELETON_MAX_JOINTS` 定为 `255u`，`ANIM_BLEND_MAX_BONES` 与 `LOD_SKIN_MAX_JOINTS` 继续由同一常量约束。最高有效索引为 **254**；逐关节 set/get 对255及更大索引失败且状态不变，骨架/混合输入数量超过255仍按原策略截断到255。64 channels、8个Blend层、旧64位 `bone_mask` 的零值与高关节直通语义不变。

Skeleton 的 parents、inverse bind、current/previous、local/world scratch 与逐层 `joint_enabled` 均随共享常量扩容；65/127/128/254 混合隔离、254父子链/socket/IK、LOD255/256及高索引clamp均有直接测试。公开定长 struct 布局变化，树内静态链接及外部旧二进制调用方都必须**整体重编译**，旧C函数源签名不变，不声称二进制ABI兼容；旧0–127行为、跨架构golden hash、事件/crossfade/IK顺序及64字节顶点布局保留。

资产接受域按解析器区分：BANM接受joint_count255/channel254，拒绝256/channel255；BSCN接受255/parent254/channel254，拒绝256/parent255/channel255；glTF保留截断并告警/clamp策略，255与索引254完整保留，更多源关节留在Scene并由 `skeleton_set_joints` 截断到255，顶点索引clamp到254。`370a8600` 在截断前明确断言256-joint glTF的 `scene.joint_count == 256` 和 `scene.joint_parents[255] == UINT32_MAX`，防止把源资产提前截断误当作正确行为。

GPU每slot为 **32640 bytes**，current从byte 0开始，previous byte offset为 **16320**，previous texel基址为 **1020** 而非1024；全部现有skinned GLSL/Vulkan GLSL/HLSL变体使用同一布局。Task 3 `17bd6ff7` 的真实 **Intel / Mesa Intel(R) UHD Graphics (TGL GT1)，OpenGL 4.6 / Mesa 26.3.2** 集成对照覆盖joint254唯一非单位current、不同previous、`FORWARD_MRT` 速度及三种LOD fade，current/previous/MRT/LOD像素均通过；旧joint0/1对照保留。分支阶段的 **Vulkan、D3D12、Metal NOT RUN** 是当时证据边界，静态shader构建不作为真实GPU证据。16 virtual layers、255以上关节、完整CryAnimation和多平台真实GPU仍开放。

合并树补充（2026-12-28）：同一 `d740c49a` 在主工作树Vulkan构建上再次实际执行joint254用例，设备为 **Intel(R) UHD Graphics (TGL GT1)**，shader为 `shaders/skinned_vk.vert`、`FORWARD_MRT+LOD_FADE`；三次pass均完成 `end=0 present=0 drain=0 readback=1/1`，slot保持32640 bytes。current 3844项像素覆盖、previous/MRT 896个像素各2个速度分量、LOD fade 7688项dither检查全部匹配，Vulkan joint254 **PASS**。该结果不回溯改写上述分支阶段历史；D3D12、Metal仍 **NOT RUN**。

## 补充（2026-12-28）：Cry兼容16层CPU动画混合容量

最终生产 `7f2f1c39c2330964c792a343cec915e4feb67429` 只把共享 `ANIM_MAX_LAYERS` 从8改为 **16**。当前CPU混合容量为16个定长层、有效层索引 **0–15**，并沿用255关节容量、有效关节索引 **0–254**；层16及更大索引和关节255及更大索引均被拒绝，拒绝保持状态原子性。上文2026-12-27及更早段落的“8层”是各自交付时点的历史。旧低层C API、跨架构golden、64位 `bone_mask` 的零值/低关节位选择/高关节直通语义不变。

`AnimBlendState.layers` 扩容为16个 `AnimationLayer`，公开定长struct的所有树内及外部调用方必须整体重编译；实现不增加动态分配。初始化和求值覆盖全部16层：高层override保持顺序并得到手算 `5.75`，层15 additive在关节254得到 `6.5`、禁用后恢复 `5.0`，单槽crossfade在层15保持所有权/取消语义并触发 `high_layer` 事件，locomotion使用层14/15得到 `2.625`。以层15作为locomotion起点需要不存在的层16，因此初始化失败且旧对象不变。

Task 1在生产宏仍为8时观察到四个新animation用例和新locomotion用例全部RED（animation **52 PASS + 4 FAIL / 56**，locomotion **7 PASS + 1 FAIL / 8**）；唯一生产改动是上述共享常量，修正测试规格中位于半开事件区间端点的时间戳后取得最终GREEN。Task 2分别把宏改回8、初始化循环限为8、求值循环限为8、删除逐关节启用条件、把locomotion层检查限为8，五项均实际RED并逐项精确恢复。恢复后两项CTest **2/2 PASS**，四项focused **4/4 PASS**，直接animation **56/56**、locomotion **8/8**。

本项只交付固定16层CPU混合容量。每层FIFO、多动画队列、额外Cry权重、完整virtual-layer调度、动态参考差分和完整CryAnimation/CryENGINE parity仍开放；255以上关节也不因此交付。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：Cry兼容整层关节遮罩

最终生产 `b89a83e5ef2ac826dcdfc9f9e6f8bf77b05fc333` 新增 `bool anim_layer_set_all_joints_enabled(AnimBlendState *state, u32 layer, u8 value)`。非NULL状态且层索引在 **0–15** 时返回 `true`，把该层当前 `bone_count` 个 `joint_enabled` 项写为 `value & 1u`：输入 **0/1/2/3** 分别得到 **0/1/0/1**。当前255关节容量的有效索引仍为 **0–254**；只写当前数量，较小状态的容量尾部保持不变。空骨架 `bone_count=0` 成功且完整状态不变。

NULL或层16及更大索引返回 `false`，在写入前拒绝并保持整个 `AnimBlendState` 原子不变。本项复用既有 `AnimationLayer.joint_enabled`，不改变公开struct布局；旧逐关节API与64位 `bone_mask` 保持兼容，最终包含条件仍为启用位与旧mask的逻辑与，其他层不被整层调用改写。

真实混合测试在层15整层禁用后验证关节0/63/64/254的X位移均为 **0**，重新启用后分别为 **4/6/8/10**，相邻层14的关节1保持 **12**。旧mask只选择bit 0时，上述四个关节为 **4/0/8/10**，证明低位旧mask筛选、高关节直通和整层开关组合生效。Task 1缺符号编译RED后取得focused **4/4 PASS**、直接animation **58/58**；Task 2六项安全变异均分别RED并精确恢复，恢复后再次为 **4/4** 与 **58/58**。

本项只交付整层关节遮罩，不交付每层FIFO、多动画队列、额外Cry权重、完整virtual-layer调度、动态参考差分或完整CryAnimation/CryENGINE parity。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：Cry兼容单位区间additive weight

最终生产 `755268d38ac79bea4b4ea2bd71cd4f300c4839bf` 在 `AnimationLayer.weight` 后新增固定 `f32 additive_weight`，并新增 `bool anim_layer_set_additive_weight(AnimBlendState *state, u32 layer, f32 weight)`。有效层为 **0–15**，只接受有限 **[0,1]**；NULL、非法层、负数、大于1、NaN和±Inf返回 `false` 且整个状态逐字节不变，成功调用只写目标层的该字段。

`anim_blend_state_init` 将层0设为 **0**、层1–15设为 **1**。层0保持 `BasePlayback` 式基础层边界，不参与 additive-weight 乘法；层1–15在现有 clamp 后的 `weight` 上乘 `additive_weight`，override与additive共用该有效权重。真实手算姿态分别为override **4.5**、additive **5**，additive weight为0时贡献被屏蔽、为1时恢复旧结果；crossfade中点与完成后的结果为 **1.5/2**。play、stop、重新play和crossfade均保持该字段。

新增字段改变公开 `AnimationLayer`/`AnimBlendState` 固定布局，树内及外部调用方必须整体重编译；没有动态分配。Task 1缺字段/符号编译RED后取得focused **4/4 PASS**、直接animation **61/61**，两个旧golden哈希不变；Task 2七类变异（第4类override-only与additive-only双向）均RED并精确恢复，恢复后再次为 **4/4** 与 **61/61**。

仍开放的是**原始越界/NaN/±Inf数值parity、每层FIFO/多动画队列、完整五因子权重链（含全局multilayer、动态blending和transition）、动态参考差分及完整CryAnimation/CryENGINE parity**。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：Cry兼容二值multilayer门控

最终生产 `d26b0bd0afc668cc51838cf957cd37d9f68bda46` 在 `AnimationLayer.additive_weight` 后新增固定 `bool disable_multilayer`，并新增 `bool anim_layer_set_multilayer_disabled(AnimBlendState *state, u32 layer, bool disabled)`。全部16层默认 **false**；有效层 **0–15** 只写目标层并返回 `true`，NULL、层16/17/`UINT32_MAX` 返回 `false` 且完整状态逐字节不变。所有层都能保存flag，但只有层0的值参与求值门控，其他层的flag保持隔离。

`anim_blend_evaluate` 在现有additive-weight乘法后，仅在层0 flag为true时把层1–15的有效权重置0，层0基础姿态不乘门控。底层4、上层样本8、layer/additive weight均0.5时，override为 **5→4→5**，additive为 **6→4→6**，依次对应允许、禁用、恢复。门控与现有layer weight、additive weight、mask和crossfade组合；play将目标层flag重置为false，stop及gradual/instant crossfade保持flag，crossfade中点/完成后的基础姿态为 **6/8** 且门控状态不变。

新增字段改变公开 `AnimationLayer`/`AnimBlendState` 固定布局，树内及外部调用方必须整体重编译；没有动态分配。Task 1缺字段/符号编译RED后取得focused **4/4 PASS**、直接animation **64/64**，两个旧golden哈希不变；Task 2八类变异（第4类override-only与additive-only双向）均RED并精确恢复，恢复后再次为 **4/4** 与 **64/64**。默认true的孤立变异在默认值和五个旧姿态断言处RED，两个旧golden均未RED：blending golden经 `anim_layer_play` 重置flag而保持GREEN；IK golden直接调用 `anim_ik_two_bone`，不执行 `AnimBlendState` 求值，因此也保持GREEN。

本项只交付单基础clip的二值门控。**多基础动画的transition-weighted分数汇总、from/to独立flags、任意浮点multilayer setter、动态blending、transition/FIFO与多动画队列、动态参考差分及完整CryAnimation/CryENGINE parity**仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：Cry兼容线性layer blend包络

最终生产 `22fb25004f305dd0b4896a2621d5633b3bb0a5e2` 在 `AnimationLayer.disable_multilayer` 后新增固定 `f32 layer_blend` 与 `f32 layer_blend_time`，并新增 `anim_layer_fade_in`/`anim_layer_fade_out`。fade API只接受层 **1–15** 和有限非负duration；NULL、层0、16/17/`UINT32_MAX`、负数、NaN和±Inf返回 `false`，全部验证先于写入，完整 `AnimBlendState` 逐字节不变。fade-in复用play的clip/time/speed/loop/weight、multilayer重置和同层clip-crossfade取消语义后恢复先前blend；fade-out只清 `active` 并记录duration。

初始化将层0 blend设为 **1**、层1–15设为 **0**，全部time为 **0**。非基础层求值使用 `time=max(layer_blend_time,0.00001)`，active时 `blend=clamp(blend+dt/time,0,1)`，inactive时 `blend=clamp(blend-dt/time,0,1)`。`had_pose` 在更新前快照，因此fade-out到零的当帧仍采样并推进clip time，后续帧才跳过且time保持冻结；层0不更新也不乘包络。duration=0没有单独分支：dt=0保持当前blend，正dt经下限到达端点。

基础4、目标8、duration=1时，dt **0/0.25/0.25/0.5** 对应blend **0/0.25/0.5/1** 和override输出 **4/5/6/8**；fade-out两个0.25步为 **7/6**，从blend 0.5重新fade-in后下一步为 **0.75/7**。与clip crossfade组合时，中点10在fade-out 0.25后为blend **0.75**、输出 **9.25**，再到零恢复基础4。零duration additive场景在dt=0保持 **6**，正dt到零后为 **4**。最终非基础层权重依次使用clamp后的layer weight、`additive_weight`、`layer_blend`，再由层0 multilayer门控屏蔽；override和additive共用。

旧入口保持即时语义：play设blend=1/time=0，stop设0/0，fresh-layer crossfade仅在blend≤0时设1/0而保留进行中的正blend，locomotion按active同步1/0并清time。新增字段改变公开 `AnimationLayer`/`AnimBlendState` 固定布局，所有树内和外部调用方必须整体重编译；旧调用方无需手工初始化新字段，默认输出和两个旧golden不变。

Task 2九类变异（第7类override-only/additive-only双向，第8类play、fresh-crossfade、locomotion分别）均取得RED并精确恢复；恢复后focused **4/4 PASS**、直接animation **68/68**、locomotion **8/8**。仍开放的是**基础层fade、负duration、per-animation transition、多动画FIFO与到零后的队列移除、动态参考差分及完整CryAnimation/CryENGINE parity**。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：Cry兼容两项顺序动画队列

最终生产 `4db9474d6242617b9db76bea57bd7e3c7329f10d` 在 `AnimationLayer.active` 后增加 `queued_clip_index`、`queued_speed`、`queued_looping` 和 `has_queued_clip`，公开 `anim_layer_queue_clip`/`anim_layer_queue_count`。有效层为 **0–15**；NULL或非法层入队返回false、count返回0。当前项按 `active || weight>0` 判定，count仅为当前项0/1加待播项0/1，因此只可能是 **0/1/2**。空层首次入队复用play立即启动，第二次保存clip/speed/loop，第三次返回false且完整状态逐字节不变；clip索引沿用play的延迟lookup，不在入队时验证。

looping当前项保持待播项；非循环到尾时，旧clip的事件、采样和混合先完成，现有全局crossfade fade-done随后完成，最后才取出并清空待播元数据并复用play。新当前项time=0、layer_blend=1/time=0，保留既有weight/additive weight，重置multilayer flag并取消同层旧crossfade；新姿态从下一次evaluate开始可见。fade-out到零时有待播项则推进，无待播项则最后采样后weight=0、count=0，后续旧clip time冻结。

play/stop清除目标层待播项，fade-in/fade-out/clip-crossfade保留，locomotion覆盖层对时清除二者，init/destroy清零。四个字段再次改变公开 `AnimationLayer`/`AnimBlendState` 固定布局，所有树内和外部调用方必须整体重编译；没有动态分配，默认旧输出和两个旧golden哈希不变。

Task 2九类变异均RED并精确恢复，恢复后focused **4/4 PASS**、直接animation **72/72**、locomotion **9/9**。仍开放的是**八项活动队列容量、同时活动多动画、delay/repeat/start-after flags、独立per-animation transition、deferred queue、动态参考差分及完整CryAnimation/CryENGINE parity**。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：Cry兼容动态顺序FIFO存储

最终生产 `415341cc9ca84ffffb5f6c84b8affb1e540e5d8c` 保留当前项和四个内联首待播字段，新增 `AnimQueuedClip *queued_tail`、`queued_tail_count`、`queued_tail_capacity`。空层首项立即play，第二项写内联槽，第三项起按 clip/speed/loop 追加动态尾队列；容量从4几何增长，不再以2、8或16作为FIFO总容量上限。`anim_layer_queue_count` 报告当前项、内联项与有效尾项之和。

每次evaluate每层最多推进一项：保存内联项作为下一当前项，将 `queued_tail[0]` 连同speed/loop补入内联槽，左移剩余尾项并减少计数，再经 `play_current` 启动；旧事件、采样和全局fade-done仍先完成，新姿态下次求值可见。play/stop/locomotion清逻辑队列但保留容量，fade-in/fade-out/crossfade保留完整顺序，destroy释放全部16层尾指针。

OOM、计数和字节溢出均在写入前原子拒绝；测试尺寸上限在64位测试目标执行同一字节guard表达式。拥有尾队列的 `AnimBlendState` 禁止浅拷贝后分别destroy，公开布局变化要求整体重编译。前两项不分配，求值与清理后容量复用不分配。

Task 1缺字段/类型编译RED后，存储阶段取得 **80/80**；新增推进和生命周期测试实际 **80 PASS + 2 FAIL / 82**、locomotion **8 PASS + 1 FAIL / 9**，修复后focused **4/4 PASS**、animation **82/82**、locomotion **9/9**。独立审查的2 Important+1 Minor由 `9e16f770094705e9f77c7ad691a12f0ef1e8ce14` 补齐并复审关闭。Task 2九类变异均RED并恢复，destroy变异实际泄漏 **576 bytes/5 allocations**，恢复后ASan/LSan通过。

仍开放的是**八项活动执行窗口及transition权重、同时活动多动画、delay/repeat/start-after flags、独立per-animation transition、deferred queue、Cry超16项性能告警、动态参考差分及完整CryAnimation/CryENGINE parity**。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：Cry兼容FIFO超16项性能告警

最终生产 `9bf9ffd8fe103489ab3098eff21495544b0d6a12` 在动态尾队列成功追加后调用 `anim_layer_queue_count`，以当前项、内联首待播项和有效尾项之和执行 `count>16` 检查。第16项静默，第17、18…次成功入队各写一条 `LOG_WARN`：`Animation-queue overflow. More then %u entries. This is a serious performance problem.`。消息在状态提交后产生，OOM、溢出、NULL和非法层失败保持静默。

超过128项没有额外ERROR/FATAL、拒绝或移除；真实LogSink验证129项全部成功且共产生 **113** 条WARN（17..129闭区间），最后消息包含129。Break状态没有Cry model路径，本项只对齐队列阈值、次数、级别和条数消息，不伪造 `AnimFileWarning` 资源路径前缀。

无告警实现先取得 **82 PASS + 1 FAIL / 83** 行为RED，实现后focused **4/4 PASS**、animation **83/83**、locomotion **9/9**。四类变异分别覆盖16项误告警、18项不重复、OOM前误告警和129项额外ERROR，均RED并精确恢复；独立审查Minor由 `b0bdd8291c89524a4fbb1956772e5d52e9d2be9b` 将既有17项测试也改为无条件清理并复审关闭。

本项已关闭超16项性能告警；**模型资源路径前缀、八项活动执行窗口、同时活动动画、复杂flags、独立transition、deferred queue、动态参考差分和完整CryAnimation/CryENGINE parity**继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：Cry兼容两项活动override transition

最终生产 `ea62175676b1b1fac10ce0459203a0fc0c1d6fcb` 新增 `anim_layer_queue_transition` 和 `anim_layer_queue_active_count`，并在 `AnimationLayer` 尾部增加当前/第二项transition weight、第二项time/priority/trans_time和活动标志。空层首项立即play，第二项在无顺序待播/tail、override、有pose且无同层crossfade时立即活动；普通顺序队列count2/active1，双活动为2/2。

第二项priority按 `fabs(dt)/trans_time` 增长并夹取[0,1]，负time默认1秒，0使用0.0001下限。原始权重1-p/p经Cry shaping和归一化；旧4新8在p=0.25/0.5/1时输出 **4.4/6/8**。两项独立time/speed/loop和事件，随后以权重混合override TRS，再进入既有层权重路径。当前帧事件/采样后，p完成或旧项到尾才提升，新项保留queued_time。

活动期间第三项、同层fade/crossfade和additive切换原子拒绝；拒绝同层crossfade前不得提交其他层旧fade。play/stop/locomotion清完整活动状态。weight=0仍推进时间/priority，无pose weight残留不能激活。

TDD取得缺API/字段编译RED和激活后 **84 PASS + 3 FAIL / 87**、locomotion **9 PASS + 1 FAIL / 10** 行为RED；修复后animation **87/87**、locomotion **10/10**。审查补测增加时间变化TRS（位置7、缩放1.5、45°Z）、第二项正/反loop-wrap和其他层crossfade原子性；完整周期now==prev事件缺失由 `a247d3c49dfe263a26fbcd49da04e9f5f0f14ce3` 修复，最终animation **88/88**、focused **4/4 PASS**。九类Task 2变异均RED并恢复。

本项只交付两项override活动。**三到八项活动窗口、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、动态参考差分和完整CryAnimation/CryENGINE parity**继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：Cry兼容三项活动override transition

最终生产 `80f903124745ba5b162281a0889f5ff8ef288987` 扩展 `AnimQueuedClip`，以tail 0保存第三项time/priority/weight/trans_time/active。已有两项时可原子扩容激活第三项，active_count最大3，第四项拒绝；普通顺序尾项元数据为0，OOM保持已有两项和完整state。

三项raw为 `(1-p1)(1-p2), p1(1-p2), p2`，分别shaping并归一化。p1=p2=.5时weights 1/7/1/7/5/7，常量4/8/12输出 **72/7**；p1=1/p2=.25时输出 **8.4**。三项独立time/speed/loop/event/TRS采样，旋转按累计weight做nlerp。当前weight==0或旧到尾时，本帧事件/采样后每次只移除一个队首；第二项成为当前项，第三项完整元数据移入内联。

zero-weight继续推进；预淡出no-pose冻结旧time而第二/第三项继续，提升不复活。第二项lookup缺失但第三项有效时，缺失项以seeded pose参与且第三项仍采样，手算64/7；该独立采样修复为 `beb483832c725e4755b847d311832ea1bed9fb3a`，无第三项旧缺失行为不变。

TDD取得缺字段编译RED和存储后 **90 PASS + 4 FAIL / 94** 行为RED，修复后animation **94/94**；审查补测后实际 **94 PASS + 1 FAIL / 95** 并修复，最终focused **4/4 PASS**、animation **95/95**、locomotion **10/10**。十类Task 2变异均RED并恢复。

本项只交付三项override活动。**四到八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、动态参考差分和完整CryAnimation/CryENGINE parity**继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-29）：Cry兼容四项活动override transition

最终生产 `6a201d32ee987be17bd087ed7b0679b1f521dfa4` 复用 `AnimQueuedClip` 既有元数据，以tail 1保存第四项time/priority/weight/trans_time/active，active_count最大4；第五项及非法tail状态原子拒绝。正常第四项复用既有tail pointer/capacity，强制容量耗尽并注入OOM时不提交pointer/capacity/count或旧tail内容，随后重试成功。公开结构布局和动态FIFO所有权不变。

四项raw为 `(1-p1)(1-p2)(1-p3), p1(1-p2)(1-p3), p2(1-p3), p3`，分别shaping并归一化。p1=p2=p3=.5时四项weights为1/32、1/32、5/32、25/32，常量4/8/12/16输出 **14.75**；前两项完成而p3=.25时第三/第四项weight为.9/.1，输出 **12.4**。四项独立推进time/speed/loop/event和TRS采样，旋转按累计weight执行nlerp；mid、正/反loop-wrap均有直接回归。

本帧事件/采样后每次求值最多移除一个队首：第二项成为当前项，第三项移入内联，第四项完整左移到tail 0，保留time/priority/weight/trans_time/speed/loop和tail容量。zero-weight继续推进；预淡出no-pose冻结旧当前time而后续项继续，提升不复活。第二或第三项clip缺失仍采样第四项；第四项clip缺失时其scratch仍从当前输出seed并参与weight，手算位置 **61/16**、scale **57/32** 及nlerp分量 **0.58234495/0.81294179**。

Task 1新增七个四项回归及两层locomotion清理；Task 2十一类变异均实际RED并精确恢复，其中强制OOM只作用于第四项扩容提交路径。测试补强 `1d0c8528d3496746b4850bc300c4a48c0e9ce570` 以深快照观察第五项覆盖和OOM旧tail内容，不另起交付行。最终focused **4/4 PASS**、animation **103/103**、locomotion **10/10**，旧两项、三项和普通FIFO回归保持通过。

本项只交付四项override活动。**五到八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。
## 补充（2026-12-29）：多圈事件、高关节IK与fade-out FIFO修正

`fire_clip_events` 对有限、正duration的loop播放以double计算未折回终点和跨圈数，只在跨圈数有限且位于 `1..UINT32_MAX` 时转换为 `u32` 并展开中间完整圈。正向按旧首段尾部、中间整圈、末段头部派发，反向按旧首段头部、中间整圈、末段尾部派发；保留原有半开区间、duration闭端点和同圈事件登记顺序。因此第二/第三活动clip从0正向推进 **1.25** 会触发尾部事件，正向/反向推进 **2** 个周期均触发两轮；普通未跨圈区间和非loop路径仍走旧分支。非有限值或超出可转换范围时不做整数转换并回退旧分支；极大合法跨圈数仍是线性callback工作量，未做大数性能或穷举验收。

`anim_ik_set_slot` 的root/mid/tip上限改用共享 `SKELETON_MAX_JOINTS`，AIM和LOOK均接受 **252/253/254**，任一索引为 **255** 都在写入前拒绝且完整 `IKSystem` 不变。255骨架测试分别经公开AIM和LOOK入口设置同一高关节链并实际求解、重算world后命中目标；`anim_ik_solve` 对调用方实际 `bone_count` 的检查保留，越界链仍不求解。

`anim_layer_queue_clip` 只有在既无当前项又无任何待播项时才复用 `anim_layer_play`。非基层已有A/B/C、fade-out后weight为0但尚未evaluate时再排D，不再清掉内联B和动态tail C，而是把D追加到tail；第一次到零求值提升B，随后按B/C/D播放。按既有 `active || weight>0` 计数口径，尚未求值的零权重A不占count，因此排D后待播计数为 **3**，三次提升后含新当前项的计数依次为 **3/2/1**。显式play/stop仍清内联和动态tail。

TDD基线为animation **96/96**、aim **5/5**；加入回归后实际RED为animation **95 PASS + 8 FAIL / 103**、aim **3 PASS + 2 FAIL / 5**。最小修复后普通直接可执行测试为animation **103/103**、aim **5/5**，两项focused CTest **2/2**。独立Debug构建使用 `ENGINE_USE_ASAN=ON`、`ENGINE_USE_UBSAN=ON`，以 `ASAN_OPTIONS=detect_leaks=0` 和 `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1` 实际运行同为 **103/103**、**5/5**；macOS不支持本次 `detect_leaks=1`，故LSan **NOT RUN**。未覆盖非有限/极大跨圈输入的具体回调语义、跨平台与完整CryAnimation parity。

## 补充（2026-12-30）：Cry兼容五项活动override transition

最终生产 `00f440e5fd30f47377603a171075bafdc5d07a76` 复用 `AnimQueuedClip` 既有元数据，以tail 2保存第五项time/priority/weight/trans_time/active，active_count最大5；第六项及非法tail状态原子拒绝。正常第五项复用tail pointer/capacity，强制容量耗尽并注入OOM时不提交pointer/capacity/count或旧tail内容，两项深尾heap快照保持不变，随后重试成功。完成帧第五项time推进由 `86d0ee8d4ac3cb6ca9daf8bacc4b86ba85565861` 修正，公开结构布局和动态FIFO所有权不变。

五项raw为 `(1-p1)(1-p2)(1-p3)(1-p4), p1(1-p2)(1-p3)(1-p4), p2(1-p3)(1-p4), p3(1-p4), p4`，分别shaping并归一化。p1=p2=p3=p4=.5时五项weights为25/3553、25/3553、113/3553、565/3553、2825/3553，常量4/8/12/16/20输出 **67196/3553**；前四项完成而第五项p4=.25的完成帧场景输出 **16.4**。五项独立推进time/speed/loop/event和TRS采样，旋转按累计weight执行nlerp；mid、正/反loop-wrap均有直接回归。

本帧事件/采样后每次求值最多移除一个队首：第二项成为当前项，第三项移入内联，第四项左移到tail 0，第五项左移到tail 1，保留time/priority/weight/trans_time/speed/loop和tail容量。zero-weight继续推进；预淡出no-pose冻结旧当前time而后续项继续，提升不复活。第二、第三或第四项clip缺失仍采样第五项；第五项clip缺失时其scratch仍从当前输出seed并参与weight，手算位置 **16346/3553**、scale **6378/3553** 及nlerp分量 **0.59113665/0.80657142**。

Task 1新增七个五项回归及locomotion清理；Task 2十二类变异均实际RED并精确恢复，第六项覆盖和第五项OOM分别使用三项、两项深尾heap快照，OOM变异只进入第五项扩容提交路径。提前返回处用临时定向探针确认目标output/TRS/event/scale/nlerp断言实际执行，全部探针和生产变异恢复后diff为0。最终focused **5/5 PASS**、animation **117/117**、locomotion **10/10**、AIM **5/5**，旧两项、三项、四项和普通FIFO回归保持通过。

本项只交付五项override活动。**六到八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：Cry兼容六项活动override transition

最终生产 `66825c6912fde0d64b7c8bcbb060e0808c7ad1ad` 复用 `AnimQueuedClip` 既有元数据，以tail 3保存第六项time/priority/weight/trans_time/active，active_count最大6；第七项及非法tail状态原子拒绝。正常第六项复用tail pointer/capacity，强制容量耗尽并注入OOM时不提交pointer/capacity/count或旧tail内容，三项深尾heap快照保持不变，随后重试成功。公开结构布局和动态FIFO所有权不变。

六项raw为 `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5), p1(1-p2)(1-p3)(1-p4)(1-p5), p2(1-p3)(1-p4)(1-p5), p3(1-p4)(1-p5), p4(1-p5), p5`，分别shaping并归一化。p1=p2=p3=p4=p5=.5时六项weights为2825/1702618、2825/1702618、12025/1702618、54353/1702618、271765/1702618、1358825/1702618，常量4/8/12/16/20/24输出 **19547474/851309**；前五项完成而第六项p5=.25的完成帧场景输出 **20.4**。六项独立推进time/speed/loop/event和TRS采样，旋转按累计weight执行nlerp；mid、正/反loop-wrap以及完成帧24、scale 3、180°Z均有直接回归。

本帧事件/采样后每次求值最多移除一个队首：第二项成为当前项，第三项移入内联，第四项左移到tail 0，第五项左移到tail 1，第六项左移到tail 2，保留time/priority/weight/trans_time/speed/loop和tail容量。zero-weight继续推进；预淡出no-pose冻结旧当前time而后续项继续，提升不复活。第二、第三、第四或第五项clip缺失仍采样第六项；第六项clip缺失时其scratch仍从当前输出seed并参与weight，手算位置 **4600399/851309**、scale **3061443/1702618** 及nlerp分量 **0.59301102/0.80519435**。

Task 1新增七个六项回归及locomotion清理；Task 2十三类变异均实际RED并精确恢复，no-pose停止、priority冻结与复活分别单点变异。第七项覆盖和第六项OOM分别使用四项、三项真实深尾heap快照，OOM变异只进入第六项扩容提交路径且旧FIFO保持GREEN。提前返回处用临时非中止探针确认目标output/TRS/event/scale/nlerp断言实际执行；第13类分别取得完成帧24/scale 3/180°Z、`sixth_complete_mid` 和zero-weight第六项time `.03125` RED。逐轮脚本与原始日志保留在 `build-animation-six-active/task2-mutation-logs/`。全部探针和生产变异恢复后diff为0，最终focused **5/5 PASS**、animation **124/124**、locomotion **10/10**、AIM **5/5**，旧两项至五项和普通FIFO回归保持通过。

本项只交付六项override活动。**七到八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：Cry兼容七项活动override transition

最终生产 `294b59f2d273fcef0fcf030e343a373813147d9c` 复用 `AnimQueuedClip` 既有元数据，以tail 4保存第七项time/priority/weight/trans_time/active，active_count最大7；第八项及非法tail状态原子拒绝。第七项需要容量4到8的增长并保留旧四项tail字节，强制容量耗尽并注入OOM时不提交pointer/capacity/count或旧tail内容，四项真实深尾heap快照保持不变，随后重试成功。公开结构布局和动态FIFO所有权不变。

七项raw为 `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6), p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6), p2(1-p3)(1-p4)(1-p5)(1-p6), p3(1-p4)(1-p5)(1-p6), p4(1-p5)(1-p6), p5(1-p6), p6`，分别shaping并归一化。p1至p6均为.5时七项weights为271765/675361351、271765/675361351、1121525/675361351、4773925/675361351、21578141/675361351、107890705/675361351、539453525/675361351，常量4/8/12/16/20/24/28输出 **18218740720/675361351**；前六项完成而第七项p6=.25的完成帧场景输出 **24.4**。七项独立推进time/speed/loop/event和TRS采样，旋转按累计weight执行nlerp；mid、正/反loop-wrap以及完成帧28、scale 3、180°Z均有直接回归。

本帧事件/采样后每次求值最多移除一个队首：第二项成为当前项，第三项移入内联，第四项左移到tail 0、第五项左移到tail 1、第六项左移到tail 2、第七项左移到tail 3，保留time/priority/weight/trans_time/speed/loop和tail容量。zero-weight继续推进；预淡出no-pose冻结旧当前time而后续项继续，提升不复活。第二、第三、第四、第五或第六项clip缺失仍采样第七项；第七项clip缺失时其scratch仍从当前输出seed并参与weight，手算位置 **4192949070/675361351**、scale **1214814876/675361351** 及nlerp分量 **0.59344030/0.80487801**。

Task 1新增七个七项回归及locomotion清理；Task 2十四类共16个有效变异轮均实际目标RED并精确恢复，no-pose停止、priority冻结与复活分别单点变异。第八项覆盖和第七项OOM分别使用五项、四项真实深尾heap快照，OOM变异只进入第七项扩容失败提交路径且旧FIFO保持GREEN。提前返回处用临时定向探针确认目标output/TRS/event/scale/nlerp断言实际执行；第12类分别覆盖五个先前clip缺失位置，第13类分别取得完成帧28/scale 3/180°Z、`seventh_complete_mid` 和zero-weight第七项time `.015625` RED，第14类取得普通FIFO七项active_count=1 RED。逐轮脚本与原始日志保留在 `build-animation-seven-active/task2-mutations/`。全部探针和生产变异恢复后diff为0，最终focused **5/5 PASS**、animation **131/131**、locomotion **10/10**、AIM **5/5**，旧两项至六项和普通FIFO回归保持通过。

本项只交付七项override活动。**第八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-30）：Cry兼容八项活动override transition

最终生产 `5e7ce59f177340171ff2d77706413ada9929f66b` 复用 `AnimQueuedClip` 既有元数据，以tail 5保存第八项time/priority/weight/trans_time/active，active_count最大8，第九项及非法tail状态原子拒绝；数值修复 `bbea92c28b075986d1f7fb2b52230940061534f6` 仅让八项raw/shaping使用double中间精度，二至七项f32路径不变。正常第八项直接复用capacity 8的pointer/capacity，下一次realloc故障注入不妨碍成功且pointer/capacity不变；强制capacity 5并注入OOM时，不提交pointer/capacity/count或旧tail内容，五项真实深尾heap快照保持不变，随后重试成功并增长到capacity 10。第九项拒绝前后完整state及六项真实深尾heap快照不变，公开结构布局和动态FIFO所有权不变。

八项raw为 `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7), p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7), p2(1-p3)(1-p4)(1-p5)(1-p6)(1-p7), p3(1-p4)(1-p5)(1-p6)(1-p7), p4(1-p5)(1-p6)(1-p7), p5(1-p6)(1-p7), p6(1-p7), p7`，分别shaping并归一化。p1至p7均为.5时八项weights为107890705/1089135283628、107890705/1089135283628、438356945/1089135283628、1809019825/1089135283628、7700341025/1089135283628、34805541433/1089135283628、174027707165/1089135283628、870138535825/1089135283628，常量4/8/12/16/20/24/28/32输出 **8435512012728/272283820907**；前七项完成而第八项p7=.25的完成帧场景输出 **28.4**。`.25^7` 的shaped在double路径保持正值，raw0精确为0仍按当前weight==0出队，不额外要求queued priority先到1。

八项独立推进time/speed/loop/event和TRS采样，旋转按累计weight执行nlerp；mid、正/反loop-wrap以及完成帧32、scale 3、180°Z均有直接回归。本帧事件/采样后每次求值最多移除一个队首：第二项成为当前项，第三项移入内联，第四至第八项依次左移到tail 0/1/2/3/4，保留time/priority/weight/trans_time/speed/loop和tail容量。第二至第七项任一clip缺失仍推进第八项time/event并采样；第八项clip缺失时其scratch仍从当前输出seed并参与weight，手算位置 **545563712583/77795377402**、scale **1959273819453/1089135283628** 及nlerp分量 **0.59354285/0.80480239**。zero-weight继续推进，预淡出no-pose冻结旧当前time而后续项继续，提升不复活；普通FIFO八项active_count=1，旧两项至七项及普通FIFO回归保持通过。

Task 1新增七个八项回归及两层locomotion清理；Task 2十七类共19个有效变异轮均实际目标RED并精确恢复，no-pose停止和复活分别单点变异，visible/no-pose raw0出队也分别验证。提前返回处使用临时定向探针确认目标output/TRS/event/scale/nlerp断言实际执行；第九项覆盖和第八项OOM分别使用六项、五项真实深尾heap快照，OOM变异只进入第八项扩容失败提交路径且旧FIFO保持GREEN。第12类六个先前clip缺失位置的output/time/event均分别RED；第13类取得完成帧32/scale 3/180°Z、`eighth_complete_mid` 和zero-weight第八项time `.0078125` RED；第14类取得普通FIFO八项active_count=1 RED。逐轮脚本与有效/无效原始日志保留在 `build-animation-eight-active/task2/`，无效探针排除。全部探针和生产变异恢复后diff为0，最终focused **5/5 PASS**、animation **138/138**、locomotion **10/10**、AIM **5/5**。

本项只交付八项override活动窗口，不声称完整CryAnimation/CryENGINE parity。**additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**继续开放；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：Cry兼容两项活动additive transition

最终生产 `94079efc97348dfcb3f60cf24cbf227f2c329391` 让既有 `anim_layer_queue_transition` 接受当前有pose的additive层第二项，active_count为2；第三项additive原子拒绝且完整state不变，活动期间mode保持additive。第二项沿用独立priority、`fabs(dt)`、负/零trans_time规则和两项shaping/归一化，旧override路径与顺序FIFO不变。

两项分别推进time/speed/loop、mid与正/反loop-wrap事件并独立采样TRS。additive当前项和第二项的scratch都以position 0、identity rotation、scale 1的neutral seed开始，override仍从 `state->local_*` seed；当前clip或第二项clip缺失也都进入求值并以neutral贡献参与weight。手算回归覆盖第一帧position **7**、scale **2.5**、nlerp z/w **0.09706628/0.99527794**，提升后position **7.5**、scale **3**、nlerp z/w **0.18736555/0.98229026**；缺失第二项为 **6.25/2**，缺失当前项为 **6.75/2.25**。每次求值最多提升一个队首并保留第二项time/speed/loop等元数据；zero-weight继续推进，预淡出no-pose冻结旧time而第二项继续且不复活，零duration和反向dt保持有限状态。

最终有效权重依次使用clamp后的layer weight、`additive_weight`、`layer_blend`，再由层0 multilayer门控屏蔽。组合手算为position **6.5**、scale **2.25**，门控启用后基层保持 **6/2** 和identity rotation。Task 2十二类有效变异均取得目标RED并精确恢复，早期断言短路处以临时定向探针观察output/TRS/event/scale/nlerp或完整state；独立分量计算nlerp期望，未改为slerp。逐轮脚本和有效/无效原始日志保留在 `build-animation-two-active-additive/task2-mutations/`，无效探针不计证据。全部探针恢复后生产与Task 1正式测试diff为0，focused **5/5 PASS**、animation **145/145**、locomotion **10/10**、AIM **5/5**。

本项只交付两项additive活动。**三至八项additive、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-30）：Cry兼容三项活动additive transition

最终生产 `72fa4f869df48b1df9f4805d00f2e6b532448eb5` 复用既有公开API与状态布局，以空tail的ADDITIVE例外接受第三项活动，active_count为3；OVERRIDE-only守卫仍限制其它模式，第四项ADDITIVE在分配前原子拒绝，完整state、pointer/capacity/count和深尾字节保持不变。三项独立推进time/speed/loop、mid与正/反loop-wrap事件并采样TRS；第三项ADDITIVE使用position 0、identity rotation、scale 1的neutral seed，OVERRIDE仍从 `state->local_*` seed。

三项raw `(1-p1)(1-p2),p1(1-p2),p2` 分别shaping并归一化。p1=p2=.5时weights为 **1/7、1/7、5/7**，第一帧position **477/56**、scale **25/7**；最终提升后position **73/8**、scale **4**。第三项clip缺失时为 **44/7、15/7**，第二项缺失时为 **465/56、24/7**，当前项缺失时为 **473/56、25/7**，第三项time均为 `.0625`，后两种场景仍触发第三项事件。旋转按独立nlerp分量归一化，公开输出首帧z/w为 **0.2768558238/0.9609114698**，最终为 **0.31622777/0.94868330**。

每次求值最多提升一个队首，逐帧完成 **3→2→1** 并保留第三项time/speed/loop/priority/weight/trans_time；OVERRIDE清零语义不变。首次扩容OOM保持预提交state和深尾快照，重试成功；zero-weight继续推进，预淡出no-pose不停止第三项也不复活旧项，零duration与反向dt保持有限状态。layer weight、`additive_weight`、`layer_blend`之后由层0 multilayer门控，组合position **813/112**、scale **39/14**，门控后基层保持 **6/2** 和identity。旧两项ADDITIVE、二至八项OVERRIDE及普通FIFO兼容回归保持通过。

Task 2十三类所需RED目标均逐项取得，天然不敏感项与未触及字段单列PASS不变量并精确恢复；提前返回处以临时不中断探针记录目标weight/time/TRS/event/state，错误setup、崩溃探针和存活变异均排除。逐轮脚本、mutant diff和原始日志保留在 `build-animation-three-active-additive/task2-mutations/`。恢复后focused **5/5 PASS**、animation **152/152**、locomotion **10/10**、AIM **5/5**，注册 **704**，生产与Task 1正式测试diff为0。本项只有source-derived与unit/CTest证据；**四至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。



## 补充（2026-12-30）：Cry兼容四项活动additive transition

最终生产 `e4980f11e4789e464bf42345aa683aa6c7c3736f` 复用既有公开API、状态布局和动态FIFO所有权，以tail 1接受第四项ADDITIVE活动，active_count为4。正常第四项复用capacity 4的pointer/capacity且realloc为0；第五项ADDITIVE在分配前原子拒绝，完整state与两项深尾字节不变，强制 `capacity==count` 时也保持拒绝。强制第四项扩容OOM保持完整state、pointer/capacity/count和旧尾字节，故障清除后重试成功；OVERRIDE第五项活动仍接受。

四项独立推进time/speed/loop、mid与正/反loop-wrap事件并采样TRS，第四项ADDITIVE以position 0、identity rotation、scale 1的neutral seed开始，OVERRIDE保留state-local seed。raw `(1-p1)(1-p2)(1-p3),p1(1-p2)(1-p3),p2(1-p3),p3` 分别shaping并归一化；p1=p2=p3=.5时weights为 **1/32、1/32、5/32、25/32**，首帧position **2677/256**、scale **75/16**，最终position **11**、scale **5**。非identity bone1保持position **6**、scale **2** 和90°Z旋转；公开nlerp首帧z/w为 **0.1394800533/0.9902248809**，最终为 **0.0970662752/0.9952779201**。

第四项缺失时position/scale为 **1677/256、75/32**，第三项缺失为 **319/32、35/8**，第二项缺失为 **2665/256、149/32**，当前项缺失为 **2673/256、75/16**；第四项time均为 `.03125`，事件按实际存在clip触发。每次求值最多提升一个队首，逐帧 **4→3→2→1** 并保留第四项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight继续推进，预淡出no-pose不停止后续项也不复活；零duration与反向dt保持有限状态。layer weight、`additive_weight`、`layer_blend`之后由层0 multilayer门控，组合position **4213/512**、scale **107/32**，基层保持 **6/2**、identity及bone1的90°Z。旧两项/三项ADDITIVE、二至八项OVERRIDE及普通FIFO兼容回归保持通过。

Task 2十三类共 **27** 个行为敏感变异轮均取得目标RED并精确恢复，另有两轮行为不敏感弱变异PASS（`08b` 为逻辑冗余guard，`12d` 为测试取值下乘法顺序不敏感）和两轮被取代的弱drop探针单列排除；PASS不变量不写成失败。临时不中断探针基线 **166/166**，`validate_evidence.py` 实测 **27 RED + 2 weak PASS + 1 baseline、0 findings**。逐轮脚本、mutant diff、direct/CTest原始日志和SHA恢复证明保留在 `build-animation-four-active-additive/task2-mutations/`。恢复后focused **5/5 PASS**、animation **159/159**、locomotion **10/10**、AIM **5/5**，注册 **704**，生产与Task 1正式测试diff为0。本项只有source-derived与unit/CTest证据；**五至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-30）：Cry兼容五项活动additive transition

最终生产 `dc8c3f056e3bf2fabf75b98a61b3ec334b27d86c` 复用既有公开API、状态布局和动态FIFO所有权，以tail 2接受第五项ADDITIVE活动，active_count为5；第六项ADDITIVE在分配前原子拒绝，完整state与三项深尾字节不变。正常第五项复用capacity 4的pointer/capacity且realloc为0；强制 `capacity==count` 的第五项扩容OOM保持完整state、pointer/capacity/count和两项深尾字节，故障清除后重试成功。OVERRIDE第六项活动仍接受。

五项独立推进time/speed/loop、mid与正/反loop-wrap事件并采样TRS，第五项ADDITIVE以position 0、identity rotation、scale 1的neutral seed开始，OVERRIDE保留state-local seed。raw `(1-p1)(1-p2)(1-p3)(1-p4),p1(1-p2)(1-p3)(1-p4),p2(1-p3)(1-p4),p3(1-p4),p4` 分别shaping并归一化；p1至p4均为.5时weights为 **25/3553、25/3553、113/3553、565/3553、2825/3553**，首帧position **43968/3553**、scale **20352/3553**，最终position **103/8**、scale **6**。非identity bone1保持position **6**、scale **2** 和90°Z旋转；公开nlerp首帧z/w为 **0.2420905894/0.9702536506**，最终为 **0.2634702856/0.9646675120**。

第五项缺失时position/scale为 **196369/28424、9052/3553**，第四项缺失为 **41143/3553、18657/3553**，第三项缺失为 **348919/28424、20126/3553**，第二项缺失为 **87861/7106、20327/3553**，当前项缺失为 **87911/7106、20352/3553**；第五项time均为 `.015625`，事件按实际存在clip触发。每次求值最多提升一个队首，逐帧 **5→4→3→2→1** 并保留第五项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight继续推进，预淡出no-pose不停止后续项也不复活；零duration与反向dt保持有限状态。layer weight、`additive_weight`、`layer_blend`之后由层0 multilayer门控，组合position **32643/3553**、scale **13729/3553**，基层保持 **6/2**、identity及bone1的90°Z。旧两项至四项ADDITIVE、二至八项OVERRIDE及普通FIFO兼容回归保持通过。

Task 2十三类共 **19** 个有效行为敏感变异轮均取得目标RED并精确恢复，天然不敏感项与未触及字段单列PASS不变量；类6仅要求 **5→4→3→2** 中间active_count/current clip为RED，终端 `step5.active_count` 和 `step5.current_clip` 的1/clip 5收敛为PASS不变量；普通第六项acceptor的旧三项深尾PASS，独立提交覆盖旧tail子变异取得深尾RED。缺失第五项弱drop的position/time/active为PASS，独立transition-drop取得position/scale/time/active RED。一个崩溃的count-precommit版本在 `excluded-11b-count-precommit-segfault/` 保留并排除，替换轮覆盖count/retry且正常结束。逐轮脚本、mutant diff、原始日志和SHA恢复证明保留在 `build-animation-five-active-additive/task2-mutations/`，`validate_evidence.py` 实测 **13 classes + 19 rounds + 0 findings**。恢复后focused **5/5 PASS**、animation **166/166**、locomotion **10/10**、AIM **5/5**，注册 **704**，生产与Task 1正式测试diff为0。本项只有source-derived与unit/CTest证据；**六至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：Cry兼容六项活动additive transition

最终生产 `e2516b3fc3c17d77f0d599a3de5cef66dd9b4357` 复用既有公开API、状态布局和动态FIFO所有权，以tail 3接受第六项ADDITIVE活动，active_count为6；第七项ADDITIVE在分配前原子拒绝，完整state与四份深尾字节不变。正常第六项复用capacity 4的pointer/capacity且realloc为0；强制 `capacity==count` 的第六项扩容OOM保持完整state、pointer/capacity/count和三份深尾字节，故障清除后重试成功。OVERRIDE第七项活动仍接受。

六项独立推进time/speed/loop、mid与正/反loop-wrap事件并采样TRS，第六项ADDITIVE以position 0、identity rotation、scale 1的neutral seed开始，OVERRIDE保留state-local seed。raw `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5),p1(1-p2)(1-p3)(1-p4)(1-p5),p2(1-p3)(1-p4)(1-p5),p3(1-p4)(1-p5),p4(1-p5),p5` 分别shaping并归一化；p1至p5均为.5时weights为 **2825/1702618、2825/1702618、12025/1702618、54353/1702618、271765/1702618、1358825/1702618**，首帧position **97155217/6810472**、scale **11476355/1702618**，最终position **59/4**、scale **7**。非identity bone1保持position **6**、scale **2** 和90°Z旋转；公开nlerp首帧z/w为 **0.1526471599/0.9882807519**，最终为 **0.1282635287/0.9917401208**。

第六项缺失时position/scale为 **24798171/3405236、2341115/851309**，第五项缺失为 **179363359/13620944、611135/100154**，第四项缺失为 **96068157/6810472、332744/50077**，第三项缺失为 **194009809/13620944、673665/100154**，第二项缺失为 **97138267/6810472、5736765/851309**，当前项缺失为 **97149567/6810472、11476355/1702618**；第六项time均为 `.0078125`，事件按实际存在clip触发。每次求值最多提升一个队首，逐帧 **6→5→4→3→2→1** 并保留第六项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight继续，预淡出no-pose不停止后续项也不复活；零duration与反向dt保持有限状态。layer weight、`additive_weight`、`layer_blend`之后由层0 multilayer门控，组合position **138018049/13620944**、scale **14881591/3405236**，基层保持 **6/2**、identity及bone1的90°Z。旧两至五项ADDITIVE、二至八项OVERRIDE及普通FIFO兼容回归保持通过。

Task 2十三类共 **22** 个有效行为敏感变异轮均取得目标RED并精确恢复，天然不敏感项与未触及字段单列PASS不变量；类6的 **6→5→4→3→2** 中间active_count/current clip为RED，最终active_count 1/current clip 6为PASS。正确第七项拒绝的旧四份深尾与未移动pointer为PASS，独立覆盖旧tail子变异取得深尾RED。缺失第六项弱guard及pose-only drop不冒充有效RED，独立transition-drop取得position/scale/time RED。一个后续SEGFAULT的全局retry-corruption在 `exclusions/excluded-class11-retry-segfault/` 保留并排除，替换轮覆盖count/retry且完整结束。逐轮脚本、mutant diff、原始日志和SHA恢复证明保留在 `build-animation-six-active-additive/task2-mutations/`，显式manifest `validate_evidence.py` 实测 **13 classes + 22 rounds + 13 exclusions + 0 findings**。恢复后focused **5/5 PASS**、animation **173/173**、locomotion **10/10**、AIM **5/5**，注册 **704**，生产与Task 1正式测试diff为0。本项只有source-derived与unit/CTest证据；**七至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：Cry兼容七项活动additive transition

最终生产 `ea2c5654ef701f2a18618286c3d2fd9233b5952b` 复用既有公开API、状态布局和动态FIFO所有权，以tail 4接受第七项ADDITIVE活动，active_count为7；第八项ADDITIVE在分配前原子拒绝，完整state与五份深尾字节不变。自然 `count==capacity==4` 的第七项单次扩容4→8、realloc为1并保留旧四项字节；强制第七项扩容OOM保持完整state、pointer/capacity/count和四份深尾字节，故障清除后重试成功。OVERRIDE第八项活动仍接受，旧两至六项ADDITIVE、二至八项OVERRIDE和普通FIFO保持兼容。

七项独立推进time/speed/loop、mid与正/反loop-wrap事件并采样TRS，第七项ADDITIVE以position 0、identity rotation、scale 1的neutral seed开始，OVERRIDE保留state-local seed。raw `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6),p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6),p2(1-p3)(1-p4)(1-p5)(1-p6),p3(1-p4)(1-p5)(1-p6),p4(1-p5)(1-p6),p5(1-p6),p6` 分别shaping并归一化；p1至p6均为.5时weights为 **271765/675361351、271765/675361351、1121525/675361351、4773925/675361351、21578141/675361351、107890705/675361351、539453525/675361351**，首帧position **87233384943/5402890808**、scale **5230046531/675361351**，最终position **133/8**、scale **8**。非identity bone1保持position **6**、scale **2** 和90°Z旋转；公开nlerp首帧z/w为 **0.0830484342/0.9965455120**，最终为 **0.0651221584/0.9978772993**。

第七项缺失时position/scale为 **20689917659/2701445404、1993325381/675361351**，第六项缺失为 **79681035593/5402890808、4690593006/675361351**，第五项缺失为 **21511646797/1350722702、5143733967/675361351**，第四项缺失为 **87042427943/5402890808、5215724756/675361351**，第三项缺失为 **43602673409/2701445404、5227803481/675361351**，第二项缺失为 **87230123763/5402890808、5229774766/675361351**，当前项缺失为 **87232297883/5402890808、5230046531/675361351**；第七项time均为 `.00390625`，事件按实际存在clip触发。每次求值最多提升一个队首，逐帧 **7→6→5→4→3→2→1** 并保留第七项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight继续，预淡出no-pose不停止后续项也不复活；零duration与反向dt保持有限状态。layer weight、`additive_weight`、`layer_blend`之后由层0 multilayer门控，组合position **119650729791/10805781616**、scale **6580769233/1350722702**，基层保持 **6/2**、identity及bone1的90°Z。

Task 2十三类共 **23** 个有效行为敏感变异轮均取得目标RED并精确恢复，显式manifest验证器实测 **13 classes + 23 rounds + 1 exclusion + 8 PASS invariant groups + 0 findings**，24项负向自测全部通过。class 2同一state-local-seed变异在缺失第七项时另取得neutral position **20689917659/2701445404**、scale **1993325381/675361351** RED；主场景全通道bone0 TRS、首末公开旋转及缺失场景time/event均为PASS不变量。类6的 **7→6→5→4→3→2** 中间active_count/current clip为RED，最终active_count 1/current clip 7及 **133/8、8** 为PASS不变量；class 10普通acceptor的旧五份深尾和本次未移动pointer为PASS，独立覆盖旧tail子变异另取得五份深尾RED；OOM未触及字段及OVERRIDE清零均单列PASS。缺失第七项的零position-only弱变异单列PASS排除，有效transition-drop取得position/scale/time RED；无效编译、错误第八项setup和会崩溃的capacity-precommit试跑均保留日志但不计证据。逐轮脚本、diff、原始日志和SHA恢复证明保留在 `build-animation-seven-active-additive/task2-mutations/`。恢复后focused **5/5 PASS**、animation **180/180**、locomotion **10/10**、AIM **5/5**，注册 **704**，生产与Task 1正式测试diff为0。本项只有source-derived与unit/CTest证据；**八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：Cry兼容八项活动additive transition

最终生产 `824ef510390e8111fb91e142adb6ef1acae761e6` 复用既有公开API、状态布局和动态FIFO所有权，以tail 5接受第八项ADDITIVE活动，active_count为8；第九项ADDITIVE在分配前原子拒绝，完整state与六份深尾字节不变，第九项OVERRIDE和普通FIFO冲突也保持原子拒绝。正常第八项复用capacity 8的pointer/capacity且realloc为0；强制 `capacity==count==5` 的第八项扩容OOM保持完整state、pointer/capacity/count和五份深尾字节，故障清除后重试成功并按既有策略增长到capacity 10。OVERRIDE第八项仍接受而第九项拒绝，旧两至七项ADDITIVE、二至八项OVERRIDE及普通FIFO保持兼容。

八项独立推进time/speed/loop、mid与正/反loop-wrap及完整周期事件并采样TRS，第八项ADDITIVE以position 0、identity rotation、scale 1的neutral seed开始，OVERRIDE保留state-local seed。raw `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7),p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7),p2(1-p3)(1-p4)(1-p5)(1-p6)(1-p7),p3(1-p4)(1-p5)(1-p6)(1-p7),p4(1-p5)(1-p6)(1-p7),p5(1-p6)(1-p7),p6(1-p7),p7` 分别shaping并归一化；p1至p7均为.5时weights为 **107890705/1089135283628、107890705/1089135283628、438356945/1089135283628、1809019825/1089135283628、7700341025/1089135283628、34805541433/1089135283628、174027707165/1089135283628、870138535825/1089135283628**。首帧position **157029654930259/8713082269024**、scale **2381161824089/272283820907**，公开nlerp z/w **0.0430188721/0.9990742598**；逐帧 **8→7→6→5→4→3→2→1** 后为position **37/2**、scale **9**、公开nlerp z/w **0.0326840182/0.9994657348**。非identity bone1保持position **6**、scale **2** 和90°Z旋转。

八类缺失场景依次为：第八项 **70015801347759/8713082269024、3433677545581/1089135283628**，第七项 **71118649910617/4356541134512、605748646669/77795377402**，第六项 **154593267029949/8713082269024、9350619589191/1089135283628**，第五项 **39151534043471/2178270567256、339065926152/38897688701**，第四项 **22422470591037/1244726038432、9519220236881/1089135283628**，第三项 **11215621143331/622363019216、680269327319/77795377402**，第二项 **157028360241799/8713082269024、9524539405651/1089135283628**，当前项 **157029223367439/8713082269024、2381161824089/272283820907**；第八项time均为 `.001953125`，事件只来自实际存在clip。每次求值最多提升一个队首并保留第八项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight继续，预淡出no-pose不停止后续项也不复活；零duration与反向dt保持有限状态。layer weight、`additive_weight`、`layer_blend`之后由层0 multilayer门控，组合position **209308148544403/17426164538048**、scale **2925729465903/544567641814**，基层保持 **6/2**、identity及bone1的90°Z。

Task 2十三类共 **19** 个有效行为敏感变异轮均取得目标RED并精确恢复，另有 **9** 个命名exclusions保留无效、崩溃或不敏感试跑。class 2同一state-local-seed变异取得bone1 **6/2/90°Z** 和缺失第八项neutral position/scale RED，主场景全通道bone0 TRS与identity字段为PASS；class 6中间active_count/current clip为RED，最终active_count 1/current clip 8及 **37/2、9** 为PASS；class 8缺失neutral position的零贡献为PASS，独立scale/time及主输出取得RED；class 10普通第九项acceptor的旧六份深尾和未移动pointer为PASS，独立第九项提交覆盖子变异取得六份深尾RED；class 11的count/retry子变异独立举证，未触及字段和OVERRIDE清零均为PASS。临时不中断探针使每轮animation总数为188，CTest状态精确为8、locomotion/AIM均PASS，同探针恢复控制188/188且两文件hash精确还原。显式manifest验证器比较预期/实际round及exclusion集合，派生 **13 classes + 19 rounds + 9 exclusions + 0 findings**；34项自测（33项负向及1个有效fixture）全部通过。逐轮脚本、diff、原始日志和SHA恢复证明保留在 `build-animation-eight-active-additive/task2-mutations/`。

恢复后focused **5/5 PASS**、animation **187/187**、locomotion **10/10**、AIM **5/5**，注册 **704**，生产与Task 1正式测试diff为0。新anchor `fill_bind_pose(eighth_pos, eighth_rot, eighth_scl, bc);` 的 `git log --reverse -S` 仅返回上述Task 1生产提交，既有两至七项ADDITIVE anchor未改。合同-only RED exit 1且唯一finding为缺 `824ef510` 第102行，输出 **101 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **102 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **102 rows + 0 findings**。本项只有source-derived与unit/CTest证据，未运行动态参考差分、完整704、sanitizer、fuzz、Task 3或远端门禁；**复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


八项活动additive实际恢复记录验证修正（2026-12-31，fix 1/5）：runner在恢复后实测两文件SHA-256并同步写入 `status.json` 和 `restoration.json`；19个既有status也已用当前文件实测值同步。validator逐轮读取实际 `restoration.json`，要求精确顶层键、精确两文件hash键、baseline/status一致、`matches_baseline=true`，并重新哈希当前受保护文件进行比对；缺失、部分/额外键、错误轮名、错误hash、false和当前文件漂移均记finding。8个新增负向用例直接删除或破坏实际记录且保持status不变，验证fail closed。自测 **33/33（32负向+1有效fixture）**，真实证据 **13 classes + 19 rounds + 9 exclusions + 0 findings**；生产和Task 1正式测试diff保持0，开放边界不变。


八项活动additive容量修复后证据再生成（2026-12-31）：原始19轮包未改写，历史完整保留在 `build-animation-eight-active-additive/task2-mutations-pre-capacity-fix/`；再生成前current-file验证为 **19 stale-hash findings**。新 `task2-mutations/` 基于 `9f17d121b2a97fc49f5d35f0aca690bd1ff2e606` 和 `g_clips[9]`，`engine/src/animation/animation.c` SHA-256为 `e6832339bf876eb8580a25ec6f174289f28924e2ea16e25be2406d28e8b8a751`，`engine/tests/test_animation.c` 为 `0f3ac306e1d4531e58795c5fb9d94df828dd9a18a05d07d8e47ce2c705b30530`。无 `--only` 过滤重跑19轮（55.02秒）均取得目标RED、CTest exit 8、PASS-control 188/188并精确恢复；当前validator输出 `validated_classes=13 validated_rounds=19 exclusions=9 findings=0`，34项自测（33项负向及1个有效fixture）全部OK。当前证据保留在 `build-animation-eight-active-additive/task2-mutations/`。


## 补充（2026-12-31）：Cry兼容动画 repeat-last-key

最终生产 `c28becc788c7467df19921cf45e60386f2a32ac3` 在 `AnimationLayer` 尾部新增 `repeat_last_key` 与当前项 `repeat_count`，并公开逐层显式 opt-in setter。默认false/0，非法调用原子拒绝，有效设置隔离各层并清count。非循环正duration仅在实际严格越界时锁存1：正向保持尾key/time=duration，反向保持首key/time=0；恰好端点、零/负duration、缺失clip及零speed/dt不虚构count。loop保持原绕回与事件并清count。repeat配置阻止普通FIFO和活动transition旧尾端移除，fade-out到零及transition weight=0仍按既有原因提升或移除。play/stop/FIFO与transition提升/instant、gradual及跨层覆盖crossfade/locomotion两层均清count且保留配置；公开布局变化要求整体重编译，`g_clips[9]`未变。

七项新测试覆盖上述API、正反向、loop、FIFO/fade、transition、生命周期和精确边界。Task 3八类共18个有效变异轮均行为敏感RED并精确恢复，另以临时非中断探针覆盖三个crossfade提交、两个locomotion层及零/负duration和缺失clip三个独立场景；每轮locomotion/AIM及四个非animation focused CTest保持PASS。恢复后四文件hash与Task 2一致且diff为0，直接animation **195/195**、locomotion **10/10**、AIM **5/5**，focused **5/5 PASS**，证据在 `build-animation-repeat-last-key/task3-mutations/`。合同-only RED仅缺第103行，计数 **102 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **103 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **103 rows + 0 findings**。

本项只有source-derived与unit/CTest证据，未执行完整CTest、sanitizer、fuzz、archive、Task 4或远端门禁。**repeat-last-key已交付；start-after仍开放**。延迟激活和deferred queue、Cry自动flags默认策略、独立per-animation flags、动态Cry参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放；Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：Cry兼容内联动画 start-after 后继

最终生产 `467d227be51e3ebbfdbcec4030fc1aa6e8dc9b27` 在公开 `AnimationLayer` 尾部加入 `queued_start_after`，并新增 `anim_layer_queue_start_after`。非空层只把第一个内联后继置为pending：queue_count包含它，active_count不包含；后继time、transition priority和event冻结。前项loop或repeat_count非零时，下一次evaluate帧首清pending并复用既有活动transition；本帧越界刚形成count仍等待下一轮，loop避免永久等待，激活后即使清count也不退回。无repeat的非循环前项到尾沿用普通FIFO提升，后继成为time0/count0的新队首而非伪造渐变。空层首项立即play，旧无delay入口与活动tail语义不变。

普通FIFO、即时transition、第二个start-after、fade-in/out、mode和crossfade对pending均原子拒绝，crossfade不会先提交另一层旧fade；play/stop/locomotion清pending并保留既有tail容量/repeat配置。ADDITIVE激活复用neutral seed和既有shaping。新增公开字段改变定长`AnimationLayer`/`AnimBlendState`布局，树内与外部调用方必须整体重编译；`g_clips[9]`保持不变。

六项正式测试覆盖上述API、正反向repeat、loop、FIFO回退、ADDITIVE和生命周期。Task 2执行十类 **24** 个有效变异轮（每类 **2/3/1/1/1/2/7/3/2/2**），每轮build成功、命名animation断言RED/exit 1、三项CTest exit 8，locomotion **10/10**与AIM **5/5**始终PASS；逐轮保存目标RED/PASS不变量、diff、原始输出/退出状态和四文件SHA恢复。最终animation **201/201**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，四文件与Task 1一致，证据在 `build-animation-start-after/task2-mutations/`。合同-only RED仅缺第104行，计数 **103 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **104 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **104 rows + 0 findings**。

本项只有source-derived与unit/CTest证据，未执行完整CTest、sanitizer、fuzz、archive、Task 3完整门禁、动态Cry参考差分或远端验收。**内联start-after已交付；tail链start-after和通用逐动画flags仍开放**。start-at-keytime、idle/move flags、deferred queue、Cry自动flags默认策略、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放；Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：Cry兼容内联动画 start-at-keytime 后继

最终生产 `b2a5a79d97138a0aaab4e2186932bfadf9f75157` 在公开 `AnimationLayer` 尾部加入 `queued_start_at_keytime` 与归一化 `queued_keytime`，并新增 `anim_layer_queue_start_at_keytime`。非空层的第一个内联后继先pending，计queue_count而不计active_count，priority保持0且不采样、不触发事件。每次evaluate先物化 `queued_time=keytime*后继duration`，再以 `atnew=前项time/前项duration`、`atold=atnew-0.000001f` 执行严格 `atold<key && atnew>key` 近端比较；精确等于、大步进和反向均不命中。

命中后清pending并复用既有活动transition，后继从自身keytime位置推进time/event/TRS并接受既有shaping。无repeat的非循环前项到尾仍走普通FIFO提升，保留后继time3及位置6，不错误从0开始。普通FIFO、即时transition、start-after、重复keytime、fade/mode/crossfade与pending原子冲突，活动tail追加分支持拒绝；play/stop/locomotion清flag/keytime并保留tail容量和repeat配置。ADDITIVE复用neutral-seed，旧start-after和无delay入口不变。两个新增公开字段要求树内与外部调用方整体重编译，`g_clips[9]`不变。

六项正式测试覆盖API默认/原子拒绝、精确端点/近端激活/seek/event/promote、大步进与反向不命中、loop与零speed、无repeat回退、ADDITIVE及生命周期。Task 2十类共 **24** 个有效变异轮按类为 **2/2/2/2/2/3/4/3/2/2**，每轮build成功、命名animation RED/exit 1、三项CTest exit 8，locomotion **10/10**与AIM **5/5**保持PASS；逐轮保存RED/PASS目标、diff、原始输出/退出状态及四文件SHA-256恢复证明。恢复后直接animation **207/207**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，四文件与Task 1一致，证据在 `build-animation-start-at-keytime/task2-mutations/`。

只加入tuple后的合同-only RED实际exit 1，唯一finding为缺第105行，计数 **104 delivered + 14 open + 32 kept + 9 documents + 1 finding**。其后误选不存在的 `&&` anchor形式，两半各出现一次literal-not-found finding；根因是文档anchor选择错误，并非生产行为缺失。现统一采用实际稳定条件 `if (L->queued_start_at_keytime) {`，pickaxe仅返回Task 1 `b2a5a79d97138a0aaab4e2186932bfadf9f75157`；更正后树半 **105 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **105 rows + 0 findings**，生产、正式测试、四文件hash和两个validators未改。内联keytime行为已交付；**空层首项keytime seek、tail链和通用逐动画flags仍开放**。idle/move、deferred queue、自动flags默认策略、动态Cry参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放；Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：Cry兼容空层首项 initial keytime seek

最终生产 `11e80d363091a532babf90c3d9a825330d9aa83d` 交付 `CRY-ANIM-INITIAL-KEYTIME-001`。空层start-at-keytime复用play建立立即active的首项，`has_queued_clip=false`，queue_count和active_count均为1；独立的 `initial_keytime_pending/initial_keytime` 与queued后继隔离，不进入delay/transition计数。非空层仍使用queued keytime，start-after和无delay首项保持initial=false/0。首次evaluate只在pending时执行一次 `keytime*当前正duration` 物化并清flag/value，后续不再seek；物化后才取得 `prev_time`，所以dt=0只采样key姿态、不伪造pre-key事件，正dt仅触发实际跨过的key后事件。key=0/1与repeat端点沿用既有规则。

缺失clip或duration<=0在time=0消费pending，后续有效clip不被陈旧seek污染；ADDITIVE首项沿用neutral-seed，基层6加delta 2得到8，随后为8.25。公开play/fade-in/普通提升、stop、instant crossfade、gradual fade_done、跨层旧fade提交及locomotion primary/secondary均清initial状态；未提交fade的from clip仍可物化，tail capacity和repeat配置保持。两个公开字段改变定长 `AnimationLayer/AnimBlendState` 布局，树内与外部调用方必须整体重编译；最终构建包含 `core_app`、`test_public_api_cpp20`，`g_clips[9]`不变。

四项正式测试覆盖上述行为。Task 2六类共 **20** 个有效变异轮按类为 **2/2/3/2/7/4**，每轮build成功、命名animation RED/exit 1、三项CTest exit 8，locomotion **10/10**与AIM **5/5**及其CTest保持PASS；逐轮保存RED/PASS目标、diff、原始输出/状态和四文件SHA-256恢复。一个同时改变普通no-delay的宽泛inactive探针导致locomotion失败，保留为排除项；缩小到start-at-keytime后取得有效RED。恢复后直接animation **211/211**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，四文件与Task 1一致，证据在 `build-animation-initial-keytime/task2-mutations/`。

只加入tuple后的合同-only RED实际exit 1，唯一finding为缺第106行，计数 **105 delivered + 14 open + 32 kept + 9 documents + 1 finding**。稳定anchor `if (L->initial_keytime_pending) {` 仅由Task 1首次引入；同步文档后树半 **106 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **106 rows + 0 findings**。本项只有source-derived与unit/CTest证据，未执行完整Task 3门禁、动态Cry参考差分或远端验收。**空层首项keytime seek已交付；tail链start-after/keytime和通用逐动画flags仍开放**。idle/move、deferred queue、自动flags默认策略、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放；Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 修正（2027-01-01）：keytime 零位移回绕与合同边界

`advance_time_value` 对循环时钟的零位移直接返回，不再以 `fmodf` 把 `key=1` 的尾端位置变成0。空层initial-keytime及plain-FIFO looping后继在首次 `dt=0` 时保持尾端姿态、不制造尾端事件；实际正dt仍按原规则回绕并发事件。非循环时钟及正常正反向loop不变。

严格近端比较不读取speed/dt。此前“反向不命中”的简述仅指从key上方整段跨到下方的fixture；若帧首已位于 `atold<key && atnew>key` 窗口，负speed也会激活。缺失clip或duration<=0的initial-keytime只保证不seek并清pending，已验证的time=0限于首次dt=0，正dt继续走既有时钟。本段取代本文及旧交付日志中上述无条件简写；完整验证证据见 `docs/Implementation_Status.md` 的2027-01-01维护记录。
