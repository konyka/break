# Cry 兼容 255 关节容量 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将CPU骨架、逐关节混合、LOD、资产接受域和GPU双姿态蒙皮一致扩展到255个关节（索引0–254），保持旧API、低骨架输出和全部旧负例。

**Architecture:** 先独立迁移GPU slot/previous布局并保持低关节GREEN，再统一修改CPU容量常量及所有共享资产边界，最后以joint254 current/previous GPU对照验收。临时GPU容量常量只用于中间提交，最终buffer和shader布局统一由255的 `SKELETON_MAX_JOINTS` 驱动。

**Tech Stack:** C11、Skeleton/AnimationLayer、BANM/BSCN/glTF、LOD skinning、RHI texel/SSBO、GLSL/HLSL、Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CTest、Clang sanitizers。

## Global Constraints

- 规格：`docs/superpowers/specs/2026-12-27-animation-255-joints-design.md`。
- 工作树 `.worktrees/animation-255-joints`，分支 `animation-255-joints`。
- 最终 **255个关节，最大索引254**；255及更大不是有效关节，禁止误写256容量。
- 旧 `bone_mask` 0/高位直通、`joint_enabled` API、8层、64 channels及其它上限不变；公开struct变化要求整体重编译，不声称ABI兼容。
- BSCN/BANM严格拒绝超限；glTF保留截断+告警/clamp；Skeleton/Blend setter保留截断策略。
- 最终每GPU slot `2*255*64=32640` bytes，previous byte offset16320、texel base **1020**，禁止1024或遗留512/隐藏128常量。
- 低骨架混合/golden/旧资产和既有GPU结果不变；新资产不宣称能被旧Break读取器接受。
- 不改顶点格式、资产字段宽度、wire或Snowflake；新增CTest **0**，总数 **734**；台账 **79→80 delivered、14 open、32 kept**。
- 基线内部：animation49、compression13、scene129、glTF53、LOD8；六项CTest全过。严格TDD和逐任务/whole-branch审查。

---

### Task 1: GPU双姿态255布局先行迁移

**Files:**
- Modify: `engine/src/animation/skeleton.h`
- Modify: `engine/src/animation/skeleton.c:23-40,266-275`
- Modify: `engine/shaders/skinned.vert`
- Modify: `engine/shaders/skinned_vk.vert`
- Modify: `engine/shaders/skinned_mrt_hlsl.vert`
- Modify: `engine/shaders/skinned_mrt_lodfade_hlsl.vert`
- Modify: `engine/shaders/gbuffer_skinned.vert`
- Modify: `engine/shaders/gbuffer_skinned_vk.vert`
- Modify: `engine/shaders/gbuffer_skinned_hlsl.vert`
- Modify: `engine/shaders/gbuffer_skinned_lodfade_hlsl.vert`
- Modify: `engine/shaders/pbr_clustered_skin.vert`
- Modify: `engine/shaders/pbr_clustered_skin_vk.vert`
- Modify: `engine/shaders/pbr_clustered_skin_hlsl.vert`
- Modify: `engine/shaders/pbr_clustered_skin_lodfade_hlsl.vert`
- Test: `engine/src/test_vulkan.c` existing current/previous skinning case

**Interfaces:**
- Produces: 临时 `SKELETON_GPU_MAX_JOINTS=255u`、32640-byte slots、previous byte/texel offsets 16320/1020。
- Consumes: 当前128 CPU joints、现有RHI current/previous对照。

- [ ] **Step 1: 基线与低关节布局RED**

```bash
cmake --build build-animation-255-joints -j2 --target \
  test_animation test_anim_compression test_scene_serial test_asset_gltf test_lod_skin test_vulkan
TMPDIR=/dev/shm ctest --test-dir build-animation-255-joints \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_compression|test_scene_serial|test_asset_gltf|test_lod_skin|test_vulkan)$'
```

在现有current/previous GPU对照中，把previous测试数据/期望基址从512改为 **1020**，并增加布局常量断言：slot 32640 bytes、previous byte offset16320。保持joint0/1矩阵和像素oracle不变。旧生产仍写byte8192/shader512，必须实际RED；记录test_vulkan实际device/headless证据，不能把CTest PASS自动当真实GPU。

- [ ] **Step 2: 临时独立GPU容量与上传布局**

在skeleton.h增加：

```c
#define SKELETON_GPU_MAX_JOINTS 255u
_Static_assert(SKELETON_GPU_MAX_JOINTS >= SKELETON_MAX_JOINTS,
               "GPU joint layout must cover CPU joints");
```

本任务 `SKELETON_MAX_JOINTS` 仍128，CPU数组不变。buffer desc.size和 `skeleton_upload` previous byte offset改用 `SKELETON_GPU_MAX_JOINTS`；current仍从0写 `joint_count*sizeof(Mat4)`。

- [ ] **Step 3: 同步全部12个shader**

上述12个文件所有previous joint texel基址从512改 **1020**。同时聚焦搜索这些skinned文件及SSBO路径中的 `512`、`128` 和previous/current基址，只有确属关节布局的常量才改；禁止全局替换其它数值。当前pose `j*4` 不变。

- [ ] **Step 4: GREEN、变异与提交**

重建test_vulkan及全部渲染shader，运行六项focused。临时恢复previous byte8192或任一shader 512，低关节previous对照必须RED；精确恢复1020后GREEN。CTest仍734。

```bash
TMPDIR=/dev/shm ctest --test-dir build-animation-255-joints \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_compression|test_scene_serial|test_asset_gltf|test_lod_skin|test_vulkan)$'
git add engine/src/animation/skeleton.h engine/src/animation/skeleton.c \
  engine/shaders/skinned.vert engine/shaders/skinned_vk.vert \
  engine/shaders/skinned_mrt_hlsl.vert engine/shaders/skinned_mrt_lodfade_hlsl.vert \
  engine/shaders/gbuffer_skinned.vert engine/shaders/gbuffer_skinned_vk.vert \
  engine/shaders/gbuffer_skinned_hlsl.vert engine/shaders/gbuffer_skinned_lodfade_hlsl.vert \
  engine/shaders/pbr_clustered_skin.vert engine/shaders/pbr_clustered_skin_vk.vert \
  engine/shaders/pbr_clustered_skin_hlsl.vert engine/shaders/pbr_clustered_skin_lodfade_hlsl.vert \
  engine/src/test_vulkan.c
git commit -m "feat: expand skinned GPU joint layout"
```

### Task 2: CPU、LOD与资产共享255容量

**Files:**
- Modify: `engine/src/animation/skeleton.h:6`
- Modify: `engine/src/animation/skeleton.c:23-40,266-275`
- Modify: `engine/src/renderer/lod_skin.h:16-18`
- Modify: `engine/src/animation/anim_compression.c` only joint-bound checks that do not already use the constant
- Modify: `engine/src/scene/scene_serial.c` only joint-bound checks that do not already use the constant
- Modify: `engine/src/asset/asset.c` only joint clamp/warning checks that do not already use the constant
- Test: `engine/tests/test_animation.c`
- Test: `engine/tests/test_lod_skin.c`
- Test: `engine/tests/test_anim_compression.c`
- Test: `engine/tests/test_scene_serial.c`
- Test: `engine/tests/test_asset_gltf.c`

**Interfaces:**
- Consumes: Task1已迁移GPU布局。
- Produces: 最终 `SKELETON_MAX_JOINTS=255u`，移除临时GPU常量；CPU/LOD/资产共享边界。

- [ ] **Step 1: 写全部直接边界与旧负例RED**

新增并注册：

1. animation `joint_enable_covers_255_joint_capacity`：真实65/128/254混合、逐层disable/re-enable、相邻关节不串位；满255时128/254有效，255/UINT32_MAX拒绝且整状态原子；旧mask高关节直通不变。
2. animation `skeleton_255_joint_parent_socket_and_ik`：255关节数组、254局部TRS及高索引parent/world、socket joint254、252/253/254 IK链合法，255拒绝；屏蔽单关节不隐式屏蔽子树。
3. animation `skeleton_joint_count_clamps_at_255`：`skeleton_set_joints(256,...)` 和 `anim_blend_state_init(...,256)` 都截断255，254姿态有效，旧0–127 golden不变。
4. LOD `lod_skin_accepts_255_joints_and_clamps_to_254`：joint_count255合法、256失败，顶点索引255+ clamp254，64字节stride不变。
5. compression `banm_accepts_255_joints_and_rejects_256`：joint_count255/channel254 roundtrip，joint_count256/channel255失败原子。
6. scene `bscn_rig_accepts_255_joints_and_rejects_256`：255 joints/parent254/joint254 roundtrip，256/255拒绝；把旧129/128损坏夹具改为256/255，保留所有其它负例。
7. glTF `gltf_skin_preserves_255_joints_and_clamps_beyond_capacity`：255 joints/index254保留，更多joints截断255并告警，顶点索引clamp254，不改成严格拒绝。

预期最终animation52、LOD9、compression14、scene130、glTF54。先构建运行：高关节正例在CPU仍128时应真实RED；旧负例迁移本身不作为RED证据。

- [ ] **Step 2: 统一最终容量与GPU常量**

`SKELETON_MAX_JOINTS` 改 **255u**；删除 `SKELETON_GPU_MAX_JOINTS`，buffer size和previous byte offset重新使用 `SKELETON_MAX_JOINTS`，布局数值保持Task1不变。`ANIM_BLEND_MAX_BONES` 继续alias。

LOD以编译期可见方式绑定同一常量（直接include skeleton并使用alias，或等值 `_Static_assert`），不得只改注释。检查animation/skeleton/LOD/compression/scene/asset中的关节相关128字面量，仅修改确属旧上限的判断；不得动texture size等无关128。

- [ ] **Step 3: GREEN、全兼容回归与变异**

运行六项focused及test_vulkan低关节current/previous，确认GPU布局未回退。旧资产byte golden、三个animation golden hash、旧损坏输入、低关节mask和事件顺序不变。临时把逐关节混合仍限128、LOD仍限128、BANM/BSCN仍拒255、glTF clamp127，分别应被对应测试RED捕获；恢复后GREEN。

```bash
TMPDIR=/dev/shm ctest --test-dir build-animation-255-joints \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_compression|test_scene_serial|test_asset_gltf|test_lod_skin|test_vulkan)$'
git add engine/src/animation/skeleton.h engine/src/animation/skeleton.c \
  engine/src/renderer/lod_skin.h engine/src/animation/anim_compression.c \
  engine/src/scene/scene_serial.c engine/src/asset/asset.c \
  engine/tests/test_animation.c engine/tests/test_lod_skin.c \
  engine/tests/test_anim_compression.c engine/tests/test_scene_serial.c \
  engine/tests/test_asset_gltf.c
git commit -m "feat: support 255 animation joints"
```

### Task 3: joint254 current/previous GPU集成对照

**Files:**
- Test: `engine/src/test_vulkan.c`
- Modify only if a focused regression proves it necessary: `engine/src/animation/skeleton.c`
- Modify only if a focused regression proves it necessary: the 12 Task1 shader files

**Interfaces:**
- Consumes: Tasks1–2最终CPU/GPU255布局。
- Produces: 高关节GPU证据；不新增CTest。

- [ ] **Step 1: 添加高关节current/previous用例**

构造255 joints，joint254使用唯一非单位current矩阵和不同previous矩阵；顶点四个joint/weight至少覆盖254、253、1、0，包含权重归一化和LOD fade。CPU独立计算expected，GPU读取current与previous/MRT结果逐分量比较；旧joint0/1用例保持原样。记录真实device、queue submit/fence/readback和shader variant，CTest PASS但无device不得写GPU PASS。

- [ ] **Step 2: 变异敏感性与GREEN**

当前生产应先建立集成基线。临时把previous shader基址改回512，previous高关节断言必须RED；临时只上传前128个关节但保持255-slot buffer不变，current/previous高关节均必须RED，且不得产生越界写。精确恢复完整上传和1020/255布局后GREEN。不得伪称这些测试在Task2生产前已运行。

```bash
cmake --build build-animation-255-joints -j2 --target test_vulkan
TMPDIR=/dev/shm ctest --test-dir build-animation-255-joints \
  --output-on-failure --no-tests=error -R '^test_vulkan$'
ctest --test-dir build-animation-255-joints -N | tail -1
git add engine/src/test_vulkan.c
# 仅在上述聚焦回归要求时加入对应生产文件
git commit -m "test: verify skinning at joint 254"
```

### Task 4: 文档台账、审查与完整门禁

**Files:**
- Modify: `docs/design/animation_extended.md`
- Modify: `docs/design/runtime_asset_streaming.md`
- Modify: `docs/design/core_style_runtime.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`

**Interfaces:**
- Consumes: Task2最终生产SHA及Tasks1–3全部RED/GREEN/GPU证据。
- Produces: 第 **80** 个 delivered“Cry兼容255关节容量”；原14 open/32 kept不变。

- [ ] **Step 1: 合同RED/GREEN与文档**

先只改合同，实际1 finding；同步七份文档后树半 **80 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半80 rows。明确旧0–63缺口早已由0–127 API关闭，本项是255容量；写清254上限、接受域、重编译、32640/16320/1020、真实GPU与NOT RUN平台。

- [ ] **Step 2: Sanitizer、全量构建与测试**

ASan+UBSan+LSan以Snowflake/network ON/OpenGL配置，构建animation/compression/scene/glTF/LOD/Vulkan目标并运行对应 **6/6**。TSan运行animation/compression/scene/glTF/LOD **5/5**，无Lua runtime用例；真实诊断保留，不把静态构建当测试。

默认树构建全部目标和30个显式fuzz targets：

```bash
cmake --build build-animation-255-joints -j2
cmake --build build-animation-255-joints -j2 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head fuzz_editor_remote
TMPDIR=/dev/shm ctest --test-dir build-animation-255-joints \
  --output-on-failure --no-tests=error -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-255-joints \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-255-joints \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期 **734 = 730 PASS + 4既有SKIP + 0 FAIL**、fuzz **37/37**、合同 **7/7**。文档补录后复跑合同。

- [ ] **Step 3: 审查、archive/clean与推送**

逐任务和whole-branch审查：最终单常量、254边界、旧API/golden、三解析器策略、所有shader和current/previous高关节、无隐藏128/512。Critical/Important修复并范围化复审。

最终HEAD无`.git` archive core_app构建；clean使用 `build-a255-clean/r`，compat/config **2/2**。主工作树普通同步/集成并push，绝不强推；按实际run/job/steps记录CI、Windows、Proton及各GPU平台，skipped/未运行为NOT RUN。纯收据提交复验七项合同并普通推送，不循环等待其CI，只清理本切片资源。

16 virtual layers、255以上关节、完整CryAnimation、多平台真实GPU、QNX、`#326`和完整CryENGINE parity保持开放，长期goal不complete。
