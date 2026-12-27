# Cry 兼容 255 关节容量设计

日期：2026-12-27

## 现状核对与真实缺口

原始“骨骼遮罩只能单独挑选 0–63 号关节”已不符合现状。`AnimationLayer.joint_enabled[128]` 与 `anim_layer_set_joint_enabled`/`anim_layer_joint_enabled` 已支持每层独立启停 0–127，旧 `bone_mask` 保留 0=不筛选、0–63 位选择和 64–127 直通兼容。现有文档也已记录这一事实，本切片不重复实现宽掩码。

仍存在的是**骨架容量**：Break `SKELETON_MAX_JOINTS=128`，最高有效索引127；CryENGINE v3.1.2 `MAX_JOINT_AMOUNT=255`，CHR LOD0 接受最多255个关节，最高有效索引254。证据为 Cry `AnimationBase.h:23` 与 `LoaderCHR.cpp:289-299`。

本切片把 CPU、资产、LOD 和 GPU 蒙皮一致扩展到 **255个关节 / 索引0–254**，避免只改一个常量后在后续阶段越界或读取错误矩阵。

## 方案比较

### 采用：固定255容量，保留现有API和表示

只调整固定容量及所有依赖布局，不改 `bone_mask`、`joint_enabled` 表示或逐关节函数签名。固定数组保持无动态分配、值复制和 `memset` 生命周期，改动面可完整审计。

### 不采用：动态 joint_count bitset

它不能单独解决 Skeleton/GPU 容量，还会引入所有权、浅拷贝、分配失败和整对象 `memcmp` 失效。与当前固定存储约束不符。

### 不采用：固定4×u64统一宽掩码

该方案改变两种旧入口的零值语义或需要额外兼容状态，却仍必须另做 Skeleton、资产和 GPU 扩容；不是本容量缺口的必要条件。

依据当前自主继续授权，采用固定255容量。

## 容量与源/二进制兼容

- `SKELETON_MAX_JOINTS` 从128改为 **255u**；`ANIM_BLEND_MAX_BONES` 继续等于它，`LOD_SKIN_MAX_JOINTS` 同步为255并保持编译期相等约束。
- 最大有效 joint index 为 **254**。满容量下255及更大索引的逐关节set/get失败且状态不变；`bone_count` 超过255时 `anim_blend_state_init` 仍按原策略截断到255。
- `SKELETON_MAX_CHANNELS=64`、keyframe/event/socket上限、8个Blend层和旧64位 `bone_mask` 不变。本项不实现 Cry 16 virtual layers。
- `Skeleton` 的 parents、inverse bind、current/previous及local/world scratch均随常量扩为255；`joint_enabled` 每层由128增至255字节。
- 公开struct布局继续变化，树内静态链接及任何外部旧二进制调用方都必须整体重编译；不声称二进制ABI兼容。旧C函数源签名不变。
- 固定表示每层增加127字节、八层增加1016字节；每个Skeleton五个Mat4数组约增加40,640字节，parents另增加508字节。两个GPU slot各从16,384增至32,640字节。选择该成本以保留确定性和无分配生命周期。

## CPU混合、父子链与LOD

- 真实混合增加65、127、128、254边界：逐层禁用/恢复只影响目标关节，不串到63/64、127/128或253/254；旧非零 `bone_mask` 对高关节直通仍保留。
- 满255状态下128和254必须可写/可读，255和UINT32_MAX拒绝且整状态原子；现有 `bone_count=4` 的越界用例保留。
- 构造254号关节及高索引父子链，验证局部TRS、world transform、socket和IK索引检查遵循同一255容量；逐关节屏蔽不隐式变成子树开关。
- LOD CPU `joint_count=255` 合法，256拒绝；顶点关节索引255及以上按现有规则clamp到 `joint_count-1=254`，64字节顶点布局不变。
- 现有0–127混合、跨架构golden hash、事件/crossfade/IK顺序与所有低骨架输出必须逐位/逐字节不变。

## 资产接受域与兼容

不修改线上字段宽度或资产magic：

- BANM 的u16 joint_count/channel joint可容纳255；解码接受joint_count255和channel joint254，拒绝joint_count256及channel joint255，保持原失败原子性。
- BSCN 的u32 joint_count/parent/joint_index接受255/254，拒绝256/255；原有129/128损坏夹具必须改为新上限之外，不能删除负例。
- glTF 保留当前“截断并告警/clamp”策略：255个关节和索引254完整保留，更多关节截断到255，顶点关节索引clamp到254；不得把glTF悄悄改成BSCN式严格拒绝。
- 旧Break读取器会拒绝或截断超过128的新资产，这是接受域扩展的兼容边界；不宣称前向读取器兼容。
- `SkinnedVertex joints[4]` 已是u32，无需顶点格式变化；Scene/Animation wire与Snowflake不变。

## GPU矩阵布局与shader

GPU buffer分配和上传已经使用 `SKELETON_MAX_JOINTS`，容量改为255后每slot为：

```text
2 * 255 * sizeof(Mat4) = 32640 bytes
current pose offset  = 0
previous pose offset = 255 * sizeof(Mat4) = 16320 bytes
```

每个Mat4占4个vec4 texel，因此所有texel-fetch shader的previous pose基址必须由 **512** 改为：

```text
255 * 4 = 1020 texels
```

不能使用256对齐的1024，也不能只改CPU buffer。覆盖forward、MRT/LOD fade、deferred、clustered的GLSL/Vulkan GLSL/HLSL全部12个现有skinned变体，以及测试中的硬编码复制基址。SSBO变体若有独立当前/前一帧常量，也必须由同一255布局生成，不保留隐藏128常量。

新增真实高关节GPU/CPU对照：joint254具有唯一非单位矩阵，顶点的四个权重分别覆盖高关节与低关节，current和previous使用不同矩阵，证明当前帧、前一帧及LOD fade都读取正确位置。真实Vulkan执行按本机/CI能力记录；OpenGL、D3D12、Metal没有实际高关节运行时证据时明确NOT RUN，静态shader编译不冒充GPU验收。

```mermaid
flowchart LR
    A[255 joints CPU] --> B[BANM/BSCN/glTF boundary]
    A --> C[LOD joint_count 255]
    A --> D[current 255 Mat4]
    A --> E[previous 255 Mat4]
    D --> F[GPU slot 32640 bytes]
    E --> F
    F --> G[current texel j*4]
    E --> H[previous texel 1020+j*4]
    G --> I[CPU/GPU joint254 comparison]
    H --> I
```

## TDD与验收

### Task 1：GPU 双姿态布局先行迁移

在不扩大CPU数组前，以临时 `SKELETON_GPU_MAX_JOINTS=255` 只扩GPU slot和previous上传基址，并把全部shader previous texel基址改为1020。用现有低关节current/previous GPU对照先取得旧512布局RED，再迁移GREEN；此提交不宣称支持高关节CPU。后续CPU任务移除临时常量并统一回 `SKELETON_MAX_JOINTS`。

### Task 2：CPU骨架、混合、LOD与资产接受域

一次写齐共享容量直接测试：65/128/254混合与逐层隔离、满容量255越界原子性、254父子链/socket/IK、LOD255/256及高索引clamp，以及BANM/BSCN/glTF的255/254正例和256/255负例。随后统一修改 `SKELETON_MAX_JOINTS`、LOD常量、隐藏关节上限并移除Task1临时GPU常量；保留旧golden和既有GPU低关节回归。共享常量决定的资产行为在同一任务验收，不伪称资产测试在生产变化前已单独RED。

### Task 3：joint254 GPU current/previous对照

在已统一255布局上新增真实高关节GPU/CPU对照，current和previous使用不同矩阵，四个权重覆盖高低关节及LOD fade。通过临时恢复512 previous基址或只上传前128个关节证明测试能RED，再精确恢复；不缩小buffer制造越界。这是已交付容量的GPU集成覆盖，不伪称生产前RED。检查所有skinned shader无旧512/隐藏128常量，旧两关节结果不变。

### Task 4：文档、审查与完整门禁

新增第 **80** 个 delivered“Cry兼容255关节容量”，锚定CPU/布局生产实现最终SHA；**14 open、32 kept** 不变。更新animation_extended、skeleton/scene/asset/LOD相关设计、两份cross-engine文档和Implementation_Status，明确旧“0–63”早已关闭，本项是255容量。

运行focused、ASan+UBSan+LSan、适用TSan、默认全部目标和30个fuzz targets、完整 **734 = 730 PASS + 4既有SKIP + 0 FAIL**、fuzz **37/37**、七项合同 **7/7**、真实适用GPU、逐任务/whole-branch审查、archive/clean。新增CTest **0**，总数保持 **734**。普通推送后按实际run/job/steps记录远端，未运行平台为NOT RUN。

## 非目标

- 不重写现有逐关节API为动态位图或统一宽掩码，不实现16个Cry virtual layers；
- 不支持255个以上的有效关节，不把索引255变成合法；
- 不改变旧 `bone_mask` 零值/高关节直通、8层上限、channel/keyframe/event/socket上限；
- 不改变资产字段宽度、顶点格式、网络wire或Snowflake；
- 不声称旧Break读取器能接受所有新资产，也不把静态shader编译当真实GPU验证；
- 不关闭完整CryAnimation、真实多平台GPU、QNX、`#326`或完整CryENGINE parity。
