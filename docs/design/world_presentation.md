# 世界呈现集成设计

日期：2026-11-02

## 目标与边界

本设计实现总体能力设计的 P6：普通世界网格与流式块使用受光、可 textured 的材质；CPU 植被布局进入真实实例化绘制并选择 LOD；昼夜参数进入着色器；VisArea 可见集决定对象提交。Vulkan 仍是默认后端，OpenGL 仅作最终降级，两条路径都只调用现有 RHI。

不修改 ECS 流式驻留策略、VFS、其他应用子系统或 `docs/Implementation_Status.md`。本设计不声称 D3D12/Metal 的画面 parity，也不把 headless/fake RHI 记录当作图形证据。

## 方案取舍

1. **采用：扩展现有网格/RHI，并增加一个有界世界快照提交层。** 旧 CPU 模块继续负责布局、驻留和可见性；新层只在 LogicThread 生成 POD 快照，在 RenderThread 通过同一个绘制辅助函数提交普通对象和流式对象。优点是真实消费链短、可分别做 CPU/fake/像素验收。
2. 不采用：把材质和植被直接塞进各后端。这样会产生 GL-only 旁路，并重复 Vulkan 描述符、顶点布局和实例缓冲逻辑。
3. 不采用：保留 28 字节顶点并用 material id 猜测 UV，或为植被逐实例发出单实例 draw。前者不能可靠采样纹理，后者不是实际实例化且无法验证批次行为。

## 顶点、材质与着色

`MeshStageVertex` 保持 28 字节 ABI：position/normal/material。`MeshBuffer` 使用新的 36 字节 `MeshVertex`，在末尾增加 `vec2 uv`。`mesh_buffer_from_legacy` 完整迁移旧数据，按主法线轴生成确定性的平面 UV； decal/voxel/road 的现有 staging 入口也经过该迁移。输入验证先于任何输出写入，失败保持整个旧 `MeshBuffer` 不变。V1 流式块因此无需改写磁盘格式即可进入新路径。后续新格式可显式提供 UV，不改变 V1 的含义。

RHI 的 `mesh_stage_vertex` 布局同时支持 28 字节旧布局和 36 字节迁移布局：location 0/1/2 保持 position/normal/material，36 字节时增加 location 3 UV。OpenGL 与 Vulkan 使用相同 stride 和偏移；两个 `rhi_pipeline_create` 入口在分配 GPU 资源前只接受 stride 0/28/36，0 保持 28 字节默认值，其他值直接拒绝。

`MeshMaterial` 包含 base color、roughness、albedo texture 和 sampler。材质无纹理时由呈现器绑定自有的 1x1 白色 fallback；base color 始终参与着色。新受光管线支持普通与实例两个变体，使用同一组参数：view/projection、sun direction/color、ambient、fog、camera position、base color、roughness，以及实例批偏移。Vulkan 使用反射后的 push-constant 偏移，OpenGL 使用同名 uniform location；创建时缺少必需绑定会失败，不静默黑屏。OpenGL 的 albedo location 是必需项，缺失会清理已创建资源；Vulkan 的 push reflection 不为 sampler 提供偏移，`loc_albedo == -1` 属于正常情况。

片元颜色为 `base_color * texture(albedo, uv)`，再做法线方向光、受 roughness 控制的低强度高光、环境光及距离雾。`time_of_day_eval` 的结果由快照逐值传入这些 uniform，而不是仅保留 CPU 参数。

## LogicThread 快照

`world_presentation_snapshot` 是纯 LogicThread 构建步骤，输入和输出分离：

- `frame_id`、相机 view/projection、FOV/screen height/pixel error 和 `TimeOfDayLighting` 均按值复制。
- 普通/流式对象记录包含稳定 object id、`MeshGpu` 句柄、`MeshDrawDesc`、材质和来源标记。GPU 资源由 RenderThread 资源所有者管理；快照不拥有或销毁它们。
- 若提供 `VisQuery`，构建器调用 `visarea_visible`，只复制可见 id 对应的对象。可见集溢出是 `OVERLOAD`，不是截断后继续。
- 植被输入只在构建期间读取。每个实例的 prototype 和位置被复制，并生成 unit-scale matrix；LOD 由现有 `lod_instance_select`/`lod_select_by_screen_error` 计算，再由 `lod_bucket_instances` 按 prototype/level 排序。调用 LOD 前先以独立 pass 验证 projection factor、距离、pixels-per-unit 和误差乘积均为有限值，溢出时旧输出和 LOD state 均不变。快照保存排序后的 4x4 model matrix 和有界批次，不保存 `VegetationBuild` 或 prototype 数组指针。
- `world_presentation_stream_mesh` 将 `StreamTileData` 的 V1 顶点通过同一个 `mesh_buffer_from_legacy` 迁移，并在 CPU 阶段烘焙块平移。之后的 upload、材质和提交与普通网格完全相同。

容量固定为 512 个普通/流式对象、1024 个植被实例、8 个 prototype、每 prototype 最多 4 个 LOD、最多 32 个实例批次。所有输入、句柄、draw stride/count、材质数值、prototype 引用和非递减 LOD error 在写入输出前验证。失败返回 `INVALID` 或 `OVERLOAD` 且保持旧输出及 LOD 状态不变；成功才替换整个快照。热路径无动态分配。

快照提交后即视为不可变。LogicThread 不得继续写该帧存储；RenderThread 只读快照。调用者以 frame 生命周期或双缓冲保证快照存储复用、被引用 GPU 句柄销毁及 presenter 销毁都晚于所有引用它们的 in-flight 帧完成。此边界不使用原子指针掩盖数据竞争。

## RenderThread 提交

`WorldPresenter` 在创建时生成普通/实例两条 RHI 管线、白色纹理、sampler 和固定 1024 实例的 texel buffer。任何资源创建或绑定反射失败都会逆序销毁已创建资源并留下空 presenter。

`world_presenter_submit` 不开始/结束 render pass，也不 present。它：

1. 绑定普通受光管线，写入相机和昼夜参数；逐对象绑定材质并用共享 geometry 辅助函数发出 indexed/non-indexed draw。普通和流式来源走同一代码段。
2. 若有植被，将整个有序 matrix 数组一次写入实例 texel buffer，绑定实例管线、材质和 LOD 对应网格；通过批偏移 uniform 让每个 batch 从正确 matrix 区间读取，并以 `instance_count > 1`（批次内数量）发出真实实例化 draw。
3. 返回普通 draw、实例批次、实例数和流式 draw 统计，供 fake RHI 对照；统计不是图形通过证据。

提交前重新验证快照计数和 stride。渲染调用没有可恢复错误返回的 RHI 入口仍遵循现有 RHI 合同；快照格式错误不会发出部分 draw。

## 测试与变异

CPU/fake 合同严格先添加会失败的测试，再实现：

- CPU：28→36 迁移和 UV、V1 流式块迁移、VisArea 过滤、LOD 近远选择/分桶、容量溢出、非法材质与失败原子性、昼夜数值。
- fake RHI：纹理/sampler 与实际 base color/lighting/fog 写入；普通与流式使用同一管线；可见对象之外的 mesh 不提交；植被批次 instance count、LOD mesh 和实例 matrix 正确；创建失败完整清理。
- 真实图形：同一帧用不同颜色绘制普通网格、V1 流式块和至少两株由 `vegetation_build` 生成的实例植被；普通网格使用双色纹理验证 UV，VisArea 排除的高亮全屏网格不得出现，昼夜两帧必须有显著明暗差。Vulkan 和 OpenGL 可创建设备时分别执行并保存像素统计；无 display/device 返回既有 skip code，并在报告标为缺证。本次像素测试在核心实现后添加，初次即绿；这一例外和后续流式变异 RED 必须在报告中明示。
- 回归：focused normal、ASan+UBSan、TSan 的构建均使用 `-j3`；运行现有 mesh/world/RHI 测试和可用 graphics 测试。

至少对材质光照、可见性过滤、LOD 选择和流式同源提交做变异检查：临时破坏实现，确认对应测试变红，再恢复并重新变绿。报告记录每条命令、结果、图形设备/跳过原因和未验证平台。

## arm64 验证（2026-11-20）

arm64 lane 新增全部十五项 `headless;world` 测试（29 例），统一选择达到一百七十九项。改动前干净容器交叉基线与改动后原生 focused 均为 15/15。mesh_gpu 用 headless RHI，两个 fake 测试用 `tests/world_fake_rhi.c`，因此 QEMU 下通过只说明 CPU 侧的网格分阶段、流式与呈现逻辑在同一 arm64 构建内自洽；`test_mesh_gpu_gl` 与 `test_world_presentation_gl` 需要 GPU，仍不在 arm64 选择内。

## 补充（2026-12-13）：光照材质与真实 GPU 截图的核实

11-01 状态记录“没有光照，没有材质贴图”只描述当日的 28 字节网格管线（片段输出法线 Y 与材质 id）。之后 `f4e204d3`（36 字节带 UV 顶点）、`d3e4f374`（`world: submit lit visible objects and vegetation`）把 `mesh_gpu.c` 的 lit 管线改为按 `TimeOfDayLighting` 的太阳方向/颜色/环境光做漫反射与 Blinn-Phong 高光（粗糙度在 64 与 4 之间插值），并支持纹理 UV；`a89cebc7` 加入像素测试。该记录已过时，不代表当前缺口。

2026-12-13 在本机真实 GPU 上重跑两项图形测试，均 PASS：`test_world_presentation_vk`（Vulkan，NVIDIA RTX A5000 Laptop GPU）与 `test_world_presentation_gl`（OpenGL，Mesa Intel UHD Graphics TGL GT1）。两者像素统计相同：`red=200 green=400 blue=800 magenta=200 yellow=0 day_luma=462000 night_luma=18200`（magenta 为普通网格的纹理第二色，yellow 为 VisArea 应排除的高亮网格，必须为 0），并各保存昼夜两张 PPM。这是 Linux 本机真实设备证据；Windows、macOS、移动端实体机与 D3D12/Metal 仍未运行。不是 CryENGINE 渲染管线（如延迟着色、阴影、后处理）的逐像素对齐。
