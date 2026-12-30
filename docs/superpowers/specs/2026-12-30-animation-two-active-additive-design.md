# Animation 两项活动 Additive Transition 设计

日期：2026-12-30
状态：已实施，独立审查并普通推送。
基线：`8b630caf27d48c0027c1260862fd61f3e9d87828`。

## 1. 目标与参考证据

本切片只交付同一 additive 层最多两项同时活动的 override-transition API 用法：`anim_layer_queue_transition` 在 `ANIM_BLEND_ADDITIVE` 下接受第二项，第三项继续原子拒绝。既有 override 的二至八项活动、普通 FIFO、additive_weight、multilayer 和 layer_blend 行为保持。三至八项 additive 活动不在本切片内。

参考仍为 CryENGINE v3.1.2 Build 1742：

- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立 priority 及 trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放先前项，再分别 shaping 和归一化。
- `CommandBuffer_Create.cpp:82-96,114-116,176-192` additive weight 与层输出组合。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0 标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。
- 现有 `animation.c` 的 R305：additive 未寻址骨骼必须使用 additive-neutral pose，而非 running output。

## 2. 方案比较

1. **采用：只放开第二项 additive，主/第二项使用 additive-neutral seed。** 复用现有内联 queued 元数据、两项 priority/shaping、时间事件和单次提升；override 分支不改，范围最小。
2. 直接泛化到八项 additive。会同时改变所有 tail 路径和缺失 clip 语义，回归面过大，不采用。
3. 新建 additive 专用队列/API。会重复现有生命周期并改变公开接口，不采用。

## 3. 激活、模式与原子拒绝

已有当前 additive 层且 `active || weight>0`，或层1–15处于既有预淡出状态时，允许第二项写入既有内联字段：

```text
has_queued_clip=true
queued_time=0
queued_transition_priority=0
queued_transition_weight=0
queued_transition_time=原始有限参数
queued_transition_active=true
当前 transition_weight=1
```

当前 mode 必须为 OVERRIDE 或 ADDITIVE；有限 transition_time 和同层无 crossfade 的要求不变。空层第一次调用仍沿用即时 play 语义，之后才能建立第二项。

- `queued_transition_active==false` 时接受第二项 additive，不分配 tail、不得改变 pointer/capacity。
- 已有第二项时，若 mode 为 ADDITIVE，直接 `return false`，第三项及以后不得写入 tail；若 mode 为 OVERRIDE，沿用既有三至八项 guard，行为不变。
- 普通 FIFO 已存在内联或 tail 时仍拒绝建立活动 transition。
- 第三项 additive、非法 mode、其他冲突调用均完整 state 不变；测试同时确认 override 第三项仍可成功。

`anim_layer_set_mode` 在已有活动 transition 时只允许保持原 mode，禁止在 additive/override 间切换；设置相同 mode 无副作用。无活动 transition 时保持原接口行为。

play/stop/locomotion 继续清活动状态；同层 fade_in/fade_out/crossfade 冲突拒绝规则不变，其他层不受影响。

## 4. Priority、Shaping 与独立时间

第二项 priority 为 p1，按自己的 trans time 和 `fabs(dt)` 推进并 clamp [0,1]；负 time 默认1秒，0使用0.0001下限。两项 raw 为 `1-p1` 和 `p1`，分别 shaping 后归一化，继续调用现有两项 f32 路径，不引入 double 或改变 override 运算顺序。

p1=.5 时旧/新 weight 各为 .5。独立 time 必须分别按 speed 推进，事件按自己的 clip/time/direction/loop 触发。完成帧先推进 time/event并采样，再仅在当前 weight 为0或旧 active 非 loop 到尾时提升一次；保留第二项 time/speed/loop/priority/weight/trans_time 和旧 inactive/layer_blend/layer_blend_time。

`priority/weight/trans_time` 的保存恢复只允许作用于 ADDITIVE；共用 `promote_queued` 的 OVERRIDE 路径仍按原 `clear_queued` 清零行为处理。测试必须同时证明 additive 字段保留与 override 字段清零，且每项定向变异断言都实际执行，不能用首个 priority 失败替代其余字段。

## 5. Additive-neutral seed、delta 混合与缺失 clip

主项和第二项数组都必须从 additive-neutral pose 开始：位置0、identity旋转、scale1。不得从 `state->local_*` seed，否则未寻址骨骼会把下层 transform 再次加入。

主项按旧/新 weight 形成 delta：

```text
delta_pos   = old_pos*w0 + queued_pos*w1
delta_rot   = nlerp(old_rot, queued_rot, w1/(w0+w1))
delta_scale = old_scale*w0 + queued_scale*w1
```

随后才进入既有层输出组合：

```text
out_pos   = lower_pos + delta_pos * effective_weight
out_rot   = nlerp(identity, delta_rot, effective_weight) * lower_rot
out_scale = lower_scale * (1 + (delta_scale - 1) * effective_weight)
effective_weight = clamp(layer weight) * additive_weight * layer_blend（再经既有multilayer gate）
```

`two_active && (queued_clip || three_active)` 的 override 快速路径不能直接用于 additive：当第二项 clip 缺失且不存在第三项时，也必须进入混合，使用 neutral seed 和 weight。override 的缺失 clip 处理保持原条件与顺序。

主项 clip 缺失同样使用 neutral pose；第二项 clip 缺失同样使用 neutral pose 并参与 weight。这样缺失表示 neutral delta，而不是把下层 override pose 当作 additive delta。

手算场景：基层位置6、scale2、identity；旧 additive delta 位置2、scale1、identity，新 delta 位置6、scale3、90°Z，第二项 speed .5，dt=.5、p1=.5，`additive_weight=.25`、`layer_blend=1`，因此层有效 weight 为 `.25`：

- 混合 delta 位置4、scale2；transition 的 nlerp 为 `0.38268343/0.92387953`。再经 `.25` additive weight，raw z/w 为 `0.09567086/0.98096988`，归一化后 rotation z/w 为 **0.09706628/0.99527794**。输出位置 **7**、scale **2.5**。
- 第二项 time 为 `.25`，事件 `additive_mid@0.2` 触发一次，active_count=2；避开共享 `[prev,now)` 事件区间的 `.25` 上界。
- 再 `dt=.5` 后 p1=1，第二项先推进到 time `.5` 再提升为新 clip；输出位置 **7.5**、scale **3**，rotation z/w 为 **0.18736555/0.98229026**，active_count=1。提升沿用既有 queued_time 保留规则，不需要额外 clip 时长或生产特判。
- 旋转 golden 必须按实际 nlerp 的线性分量和归一化独立推导，不得写成角度线性 slerp 的理想值。提升后 raw z/w 为 `0.17677670/0.92677670`，归一化后得到上述 `0.18736555/0.98229026`。
- 若第二项 clip 99缺失，半权重时 delta 为位置1/scale1，输出位置 **6.25**、scale **2**，证明 neutral seed 参与 weight。
- 若旧当前 clip 99缺失而新 clip 有效，半权重时 delta 为位置3/scale1.5，输出位置 **6.75**、scale **2.25**。

## 6. 层权重、zero-weight、no-pose 与清理

`additive_weight` 和 `layer_blend` 必须在 delta 已混合后相乘，不能在两个 clip 各自 seed 前混入 running output。例：additive_weight=.5、layer_blend=.25，总有效 weight 为 .125，上述半权重场景输出位置 **6.5**、scale **2.25**。层0 `disable_multilayer` 继续屏蔽 additive 层输出，基层不变。

- layer weight=0时只跳过可见采样，两个 time/priority/event 和完成判断继续。
- 预淡出 no-pose 时旧 time 冻结，第二项 time/priority/event 继续；只在当前 weight==0时提升且不复活 inactive/layer_blend0。
- 普通顺序 FIFO、no-pose、locomotion 清理和旧 additive/crossfade 未寻址骨骼回归保持。

## 7. TDD 设计

先修改现有 `test_animation`，在 additive 第二项仍被拒绝时取得 RED，再实现最小路径。新增 CTest 注册为0；隔离树已实测基线 focused **5/5（0.04秒）**、animation **138/138**、locomotion **10/10**、AIM **5/5**，CTest 注册 **704**。

新增七个现有测试可执行体内的用例：

1. **激活、模式与第三项拒绝**：第二项 additive 成功且不分配 tail，第三项原子拒绝，override第三项仍成功；活动中模式切换被拒绝，其他入口保持。
2. **7/2.5手算、独立time、TRS/event与提升**：验证两个 weight/time、位置7/scale2.5、nlerp z/w 0.09706628/0.99527794、mid事件和提升后7.5/scale3/0.18736555/0.98229026/active_count=1。
3. **主项或第二项缺失使用 neutral seed**：分别锁定6.25/scale2与6.75/scale2.25，并验证第二项 time/event 不被缺失 clip 阻断。
4. **zero-weight和预淡出**：不可见时两项继续，no-pose不提前提升、不复活，提升保留淡出状态。
5. **loop/reverse-wrap和完整周期**：第二项事件正反向绕回、完整周期和active_count保持2。
6. **additive_weight/layer_blend与multilayer**：总 weight .125时输出6.5/scale2.25，层0禁用multilayer后 additive 输出消失且基层不变。
7. **零/负transition time与反向dt**：负duration默认1秒，dt=-.5得到半权重；零duration下限在 dt=-.5 时完成，所有 weight/time 有限且提升一次。

原 additive 激活拒绝断言迁移为第三项拒绝，保留旧 override 激活与所有既有回归。至少实际执行并恢复以下十二类变异：

1. 保留第二项 additive 激活拒绝。
2. 第二项错误从 `state->local_*` seed，导致未寻址骨骼重复叠加。
3. 两项不归一化或漏乘 `1-p1`。
4. 第二项 time 不推进。
5. 漏第二项事件。
6. 一帧连续提升两项或在 p1<1 时提前提升。
7. 提升丢第二项 time/speed/loop/priority/trans_time。
8. 第二项 clip 缺失时跳过 neutral seed/weight。
9. no-pose 第二项停止或复活。
10. 接受第三项 additive。
11. additive_weight/layer_blend顺序或 multilayer gate 错用。
12. 零duration产生 NaN/Inf 或反向dt未使用 `fabs(dt)`。

所有临时变异或探针必须精确恢复，并再次确认生产及正式测试无临时 diff；逐轮日志保留到独立审查完成，无效探针结果不得计入证据。

## 8. 验证、文档与开放边界

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。普通基线704、fuzz37，新增注册0；实际结果不预写。若新增七个用例且无其他变化，animation预期145项，但最终只记录真实输出。

同步八份当前文档及 `test_status_ledger.py`，新增第96个 delivered“Cry兼容两项活动additive transition”，使用生产提交首次引入的 `engine/src/animation/animation.c` 中 `if (L->mode == ANIM_BLEND_ADDITIVE) return false;` 源锚点；`cryengine_parity.md` 新增 `CRY-ANIM-TWO-ACTIVE-ADDITIVE-001`，只写 source-derived + unit/CTest。14 open、32 kept 和9个合同文档不变。合同-only RED必须只有缺失该交付行，不能使用历史 anchor 或修改验证器。

仍开放：三至八项 additive 活动、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。网络与 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 不修改，QNX 暂停且不读取连接凭据，长期 goal 不因此 complete。

## 9. 实施、独立审查与本地门禁验收（2026-12-30）

- 实施锚点：生产 `94079efc97348dfcb3f60cf24cbf227f2c329391`，metadata修复 `6dbffb547263b0688a2fb8955975ec189a507d3e`，模式限定修复 `a45a8605e964aafb2f6e7e94c0ca37005a949dfa`，Task 2 `ba4569a206045bd49b12deb4baa66a49e2d362df`。两轮修复原始日志分别在 `build-animation-two-active-additive/task1-fix-round1-logs/` 及其 `round2/`。
- §7七类正式测试均已实施：激活/mode/第三项拒绝，独立weight/time/TRS/event与提升，主项或第二项缺失neutral seed，zero-weight/no-pose，loop/reverse-wrap/完整周期，layer/additive/blend/multilayer，以及零/负transition time与反向dt。第三项additive完整状态原子拒绝，逐帧最多提升一个队首。
- 两项均从additive-neutral position 0、identity rotation、scale 1开始。独立nlerp线性分量及归一化得到首帧z/w **0.09706628/0.99527794**、提升后 **0.18736555/0.98229026**，未改为slerp或生产特判。promote只在ADDITIVE保存/恢复queued priority/weight/trans_time并保留inactive/layer_blend/layer_blend_time；OVERRIDE三项继续清零，直接断言和独立GDB探针均覆盖。
- 十二类有效变异均实际目标RED并精确恢复，逐轮脚本及有效/无效原始日志保留在 `build-animation-two-active-additive/task2-mutations/`。`00` 错误fade/queue setup和首次 `10` 第三项GREEN均排除，不计有效证据。完整TRS/weight、zero-weight/no-pose、loop和layer-weight/multilayer部分路径在neutral-seed修正前已GREEN，old-current-99首次又被同测试先前缺失第二项RED短路；这些首次即GREEN/未独立到达的历史限制不改写，由有效变异补证。
- focused **5/5 PASS**，ASan树直接animation **145/145**、locomotion **10/10**、AIM **5/5**。Clang **23.1.6** ASan+UBSan+显式LSan **5/5 PASS（0.11秒）**、0诊断且未关闭LSan；TSan **3/3 PASS（0.05秒）**、0诊断。
- 默认全部目标构建 **PASS（81秒）**；未过滤完整CTest **704 = 700 PASS + 4 SKIP + 0 FAIL（722.20秒）**，独立fuzz **37/37 PASS（6.93秒）**，七项合同 **7/7 PASS（196.39秒）**。四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行PASS；既有Lua `tmpnam`链接警告保留。原始日志在 `build-a2additive-task3-logs/run-20261230-142526/`。
- 树半 **96 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **96 rows + 0 findings**。独立whole-branch审查为 **Ready to merge Yes**，Critical/Important/Minor均无；审查未重跑门禁，上述本地结果是实施者证据。开放边界仍按§8执行，长期goal不complete。

## 10. 最终推送与远端收据（2026-12-30）

- 提交链：生产 `94079efc97348dfcb3f60cf24cbf227f2c329391`，metadata修复 `6dbffb547263b0688a2fb8955975ec189a507d3e` 和 `a45a8605e964aafb2f6e7e94c0ca37005a949dfa`，Task 2 `ba4569a206045bd49b12deb4baa66a49e2d362df`，validation/功能HEAD `16f25a276d78690bac0a6003988a55a0d2f3562f`。whole-branch独立终审无finding，审查未重跑门禁。
- 本地实测：focused **5/5 PASS**，直接animation **145/145**、locomotion **10/10**、AIM **5/5**；ASan+UBSan+显式LSan **5/5 PASS（0.11秒）**、0诊断且未关闭LSan，TSan **3/3 PASS（0.05秒）**、0诊断；完整 **704 = 700 PASS + 4 SKIP + 0 FAIL（722.20秒）**，fuzz **37/37 PASS（6.93秒）**，七项合同 **7/7 PASS（196.39秒）**。四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行PASS。
- 证据边界保持：首次即GREEN及old-current-99历史限制不改写，错误setup与首次第三项GREEN变异排除；十二类有效变异原始脚本及有效/无效日志在 `build-animation-two-active-additive/task2-mutations/`，本地门禁原始日志在 `build-a2additive-task3-logs/run-20261230-142526/`，既有Lua `tmpnam`链接警告保留。
- Validation与精确HEAD验证：validation文档后七项合同 **7/7 PASS（188.64秒）**。archive `core_app`构建成功，identity `16f25a276d78`，compat/config注册 **0，不记PASS**；同HEAD clean nested-`r` compat/config **2/2 PASS（191.79秒）**，identity相同，固定临时目录已删除。
- 主工作树与普通推送：fast-forward后focused+七项合同 **12/12 PASS（200.76秒）**，直接animation **145/145**、locomotion **10/10**、AIM **5/5**。`8b630caf..16f25a27` 普通推送成功，当时 `ls-remote` 与本地完整SHA均为 `16f25a276d78690bac0a6003988a55a0d2f3562f`，未强推。台账保持 **96 delivered + 14 open + 32 kept + 9 documents，0 findings**。
- 主CI：run `52702369529` 为 **completed/failure**，28 jobs精确 **22 success + 3 cancelled + 3 skipped + 0 failed job**，不称全绿。零步骤取消为macOS Redis `163104619197`、macOS native Metal `163104619493`、Snowflake `163104619560`，相关验收 **NOT RUN**；零步骤skipped为Windows D3D12 GPU runtime `163104620966`、Proton reference `163104620997`、Steam Deck `163104621837`，均不计PASS。原始收据为 `build-a2additive-task3-logs/run-20261230-142526/remote-main-final.json`。
- 独立Windows与Proton：Windows run `52702369613`、job `163104619060` 均为 **completed/success**；headless/合同、WARP、push-constant、Agility和artifact上传实际成功，Real GPU仅为placeholder。Proton run `52704668400`、job `163112126335` 均为 **completed/success**；安装、Proton/vkd3d合同和收据实际成功，不冒充真实GPU。原始收据分别为同目录 `remote-windows-final.json` 和 `remote-proton-final.json`。Snowflake零步骤cancelled即 **NOT RUN**；`16f25a27` 未触发QUIC，QUIC **NOT RUN**。
- **三至八项additive、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；QNX暂停且不读取连接凭据，长期goal不complete。本收据提交自身的CI不循环追加。
