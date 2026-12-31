# Animation Start-After 设计

日期：2026-12-31
状态：Task 1生产、Task 2定向变异与合同、Task 3本地完整门禁、whole-branch Ready Yes审查、archive/clean及master首次集成推送完成；有界远端收据已记录，receipt提交后的feature/master合同复验与推送、最终Task 3独立审查待执行。
基线：`cf6d927578c611180685d272f29b8831e749c4d5`。
隔离树：`.worktrees/animation-start-after`，分支 `animation-start-after`。

## 1. 目标与范围

本切片为 Break 增加一个显式 start-after 后继：它先以 pending 状态留在当前项之后，不采样、不推进自己的 clock/priority、不计活动项；当前项 `repeat_count!=0` 或正在 loop 时，后继在下一次 `anim_blend_evaluate` 开始阶段进入既有活动 transition。激活后不再因 repeat_count 清零而退回 pending。

范围只包括当前项与第一个内联后继之间的 start-after transition。既有 `anim_layer_queue_transition` 的无 delay 立即激活、普通 FIFO、repeat-last-key、八项活动窗口和默认行为不变。本切片不实现 tail 链 start-after、通用逐动画 flags、start-at-keytime、idle/move flags、deferred queue 或 Cry 非零层自动 flags 默认策略，也不声称完整 CryAnimation/CryENGINE parity。

参考为 CryENGINE v3.1.2 Build 1742：

- `SkeletonAnim_Queue.cpp:674-676`：新后继 transition priority/weight 与 repeat count 初始化。
- 同文件 `:729-792`：首项激活，无 delay 后继立即激活，带 start-after 的后继保持未激活。
- `SkeletonAnim_BlendMan.cpp:58-97,110`：队首激活及每轮先求值 transition flags。
- 同文件 `:1116-1125`：逐个检查未激活后继及前项 loop、后继 start-after。
- 同文件 `:1197-1199`：前项 loop 时清除 start-after 等待，避免 FIFO 卡死。
- 同文件 `:1220-1225`：前项 repeat count 非零时激活后继。
- 同文件 `:1269-1276`：未激活后继阻断更后项，无 delay 时立即激活；激活项由 `:1119-1120` 保持激活。
- 同文件 `:180-190,323-373`：flags 求值之后才更新 transition/动画时间，因此本帧刚形成 repeat count 时，后继从下一轮开始激活。

已交付的 repeat-last-key 规格与 `AnimationLayer.repeat_count` 是本切片的直接依赖。隔离树实测基线：focused **5/5（0.04秒）**、animation **195/195**、locomotion **10/10**、AIM **5/5**，CTest 注册 **704**。Snowflake 固定 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改。

## 2. 方案比较

1. **采用：一个内联 pending 标志和专用队列 API。** `queued_start_after` 同时表示“此后继带 start-after 且尚未激活”，激活时清除并设置既有 `queued_transition_active`。无需改变 `AnimQueuedClip` 或 tail，改动和验收边界最小。
2. 给所有 `AnimQueuedClip` 增加通用 flags、pending/activated 状态并支持 tail 链。更接近完整 Cry flags，但会同时重写多动画激活、提升和公开布局，超出本切片。
3. 增加逐层 start-after 开关。该开关属于后继而非整个层，会误伤后续动画且难以表达 FIFO 中不同 flags，不采用。

## 3. 公开合同

在 `AnimationLayer` 尾部、`repeat_count` 后增加：

```c
bool queued_start_after;
```

新增：

```c
bool anim_layer_queue_start_after(AnimBlendState *state, u32 layer,
                                  u32 clip_index, f32 speed, bool loop,
                                  f32 transition_time);
```

- 参数和有效模式复用 `anim_layer_queue_transition`：NULL、非法层、非有限 transition time 原子拒绝；支持 OVERRIDE 与 ADDITIVE，保留原 mode、crossfade、no-pose 和已有队列检查。
- 空层首项复用 play 立即激活，因为 Cry 的队首不能等待不存在的前项；此后 `queued_start_after=false`。
- 非空且没有冲突时写入内联 queued 元数据：`has_queued_clip=true`、`queued_start_after=true`、`queued_transition_active=false`，clip/speed/loop/trans_time 保存，queued time/priority/weight 从既有零值开始，当前 transition weight 为1。
- 已存在活动 transition、普通 FIFO/tail 或另一 pending 时，新 start-after 原子拒绝。它不得借既有“活动 tail 追加”分支变成一个立即活动 tail。
- `anim_layer_queue_count` 继续把 pending 计为一个待播项，因此当前+pending通常为2；`anim_layer_queue_active_count` 只计当前项，pending 自身不算活动项。
- `AnimQueuedClip` 不变，tail 的既有活动 transition 不变。新字段改变公开 `AnimationLayer`/`AnimBlendState` 定长布局，树内与外部调用方必须整体重编译，不声称旧二进制 ABI 兼容；memset 初始化使默认 flag 为 false。

## 4. 状态机与时序

```mermaid
flowchart TB
    Host[调用方] --> API[anim_layer_queue_start_after]
    API --> Pending[queued_start_after=true<br/>active=false, clock=0]
    Pending --> Eval{下一次 evaluate 开始}
    Eval -->|前项 looping| Activate[清除 pending<br/>进入既有活动 transition]
    Eval -->|前项 repeat_count!=0| Activate
    Eval -->|其他| Wait[继续 pending<br/>后继 clock/priority 不推进]
    Wait --> Eval
    Activate --> Blend[既有 time/event/TRS/shaping]
    Blend --> Done[transition weight=0 后提升<br/>新当前 count=0]
    Pending -->|无 repeat 的非循环前项结束| First[既有 FIFO 提升/队首激活]
```

```mermaid
stateDiagram-v2
    [*] --> Pending: start-after 入队<br/>active_count 不含后继
    Pending --> Pending: 前项未 loop 且 count=0<br/>后继 clock 保持
    Pending --> Active: 下一次 evaluate 前项 loop 或 count!=0
    Pending --> Promoted: 无 repeat 的非循环前项结束移除<br/>按既有首项路径
    Active --> Active: 已激活保持，不重新等待
    Active --> Current: transition weight=0<br/>play_current 清 count
```

```mermaid
sequenceDiagram
    participant Host as 调用方
    participant Layer as AnimationLayer
    participant Eval as anim_blend_evaluate
    Host->>Layer: queue_start_after(next, trans_time)
    Layer->>Layer: pending=true, active=false, queued_time=0
    Host->>Eval: 前项本帧越过边界
    Eval->>Layer: repeat_count=1；pending 已在帧首检查过，故仍等待
    Note over Layer: 后继 clock/event/priority 不推进
    Host->>Eval: 下一次 evaluate(dt)
    Eval->>Layer: 帧首看到 count!=0，清 pending、设 active
    Eval->>Layer: 同一帧推进两项 clock/event/priority 并混合 TRS
    Note over Layer: 激活后即使 count 清0也不重新等待
```

## 5. 激活、时间与混合语义

每次 evaluate 的每个层，在既有 `had_pose`、时间推进和 `two_active` 计算之前执行：

```c
if (L->queued_start_after && (L->looping || L->repeat_count != 0u)) {
    L->queued_start_after = false;
    L->queued_transition_active = true;
}
```

- 只有 pending 才进入该分支。loop 前项无需 repeat count，避免永远等待；非 loop 前项只有已锁存 count 才触发。
- 如果本帧才由 repeat-last-key 形成 count，帧首检查时尚未满足，因此本帧仍 pending；下一次 evaluate 才激活。若入队前 count 已为1，下一次 evaluate 直接激活。
- 激活帧立即进入既有 `two_active` 路径：旧当前与后继各自的 time/event 和 transition priority 从该帧 dt 开始推进，weight 经既有 shaping 归一化，再采样 TRS。pending 期间这些后继字段不推进，也不触发后继事件。
- 激活后 `queued_start_after=false`，即使随后 repeat setter 清 count，也不重新等待。weight=0 的既有提升仍发生，`play_current` 清当前 repeat count 并保留层 repeat 配置。
- 旧当前启用 repeat 时，既有旧尾端条件不会提前移除它；loop 前项则按原绕回规则推进，直到 transition weight 完成。
- 无 repeat 的非循环前项不使用该等待锁存。它到尾时沿用现有普通 FIFO 提升，pending 随 `clear_queued` 清除，后继作为新队首从 time0/count0 开始；这对应 Cry 前项被移除后队首激活的兼容回退，不伪称发生了渐变。
- duration<=0、零 speed 或其他无法形成 repeat count 的非 loop/repeat 组合会保持 pending；本切片不增加人工超时或虚构完成。

## 6. 冲突、清理与既有行为

新增内部谓词表达“活动或 pending transition”：

```c
static bool layer_has_transition(const AnimationLayer *L) {
    return L->queued_transition_active || L->queued_start_after;
}
```

以下入口对 pending 采用与活动 transition 相同的冲突规则，所有验证先于写入：

- `anim_layer_queue_clip`、第二个 start-after、即时 `anim_layer_queue_transition`：返回 false。
- `anim_layer_fade_in` / `anim_layer_fade_out`：返回 false。
- `anim_layer_set_mode`：不改变 mode。
- `anim_crossfade`：直接返回，且不得先提交另一层旧 fade。

`play` 与 `stop` 按现有所有权清整个内联/tail 逻辑队列并清 pending；`clear_queued` 统一清 flag。`anim_loco1d_apply` 两个被覆盖层也清 pending，保留动态 tail capacity 和层 repeat 配置。无 repeat 普通 FIFO 提升复用现有 plain-FIFO 分支，不把 pending 当作两项活动混合。

既有 `anim_layer_queue_transition` 的函数签名和无 delay 立即激活行为、活动 tail 追加及八项上限不变。内部可用一个带 `start_after` 布尔参数的共享实现避免复制校验，但公开旧入口只传 false，新入口只传 true。

## 7. TDD 设计

先修改现有 `test_animation`，取得缺 API/字段的编译 RED，再逐组取得行为 RED 后实现最小代码。新增六项测试并加入现有可执行体，CTest 注册不变；若无其他变化，直接 animation 预期 **201/201**，只记录实际结果。

1. **API、默认、空层首项和原子拒绝**：全部层默认 pending=false；空层首项立即 play。NULL/16/17/UINT32_MAX、NaN/±Inf、活动 transition、普通 FIFO/tail、重复 pending 原子拒绝。pending 与普通 FIFO、即时 transition、fade、mode、crossfade 的冲突及完整 state 不变。
2. **正向 repeat 激活、冻结 clock、手算混合、active-once 与 old-end 完成**：duration1、当前位置4、后继8，repeat=true、trans_time=1。前项越界当帧 count=1但后继仍 pending/time0；下一帧 dt=.25 激活，p=.25、旧/新weight=.9/.1、输出4.4。激活后关闭 repeat 以验证 active-once（清 count 后仍 active 且不退回 pending）；p=.75 帧先采样输出7.6，随后在同一帧帧末经既有 old-end 条件提升，最终 `clip_index=1`、输出8、`repeat_count=0`；最后 .25 步只求值已提升的后继。该场景不独立证明 p=1 weight-zero 提升；共享 weight-zero 机制由已交付的 `animation_repeat_last_key_transition_end_and_zero_weight_release` 覆盖，专用 start-after weight-zero 覆盖仍是明确的证据限制。
3. **反向 repeat 激活**：负 speed 从 time=.25 越过首端，当帧仍 pending；下一次 dt=0 激活，active_count=2、queued time/priority=0、pending=false，保持首 key 和既有事件规则。
4. **loop 防卡死与无 delay 对照**：loop 前项的 start-after 入队先为 pending/active_count1，第一次 evaluate 即激活并推进两项；repeat_count保持0。既有无 delay API 仍在入队时立即 active_count2。
5. **无 repeat 的非循环回退**：当前 repeat=false，pending 不阻止既有结束提升；后继成为新当前，pending=false、time=0/count=0、active_count=1。零 speed 且 repeat=true 的独立对照持续等待且不伪造激活。
6. **ADDITIVE 与生命周期**：基层6、当前 delta2、后继 delta4，激活帧 p=.25 时 neutral-seed delta=2.2、公开输出8.2。play/stop/locomotion 清 pending，locomotion 两层 tail capacity/配置不变；旧 additive、override、FIFO 和 golden 回归保持。

至少执行并恢复以下定向变异，每轮保存 diff、原始断言/CTest 状态、目标 RED/PASS 和恢复 hash：

1. repeat count 永远不激活或同帧越界提前激活。
2. pending 期间错误推进后继 time/priority/event。
3. loop 前项仍永久等待。
4. 激活后 repeat count 清零导致重新 pending。
5. 无 repeat 非循环回退被堵死。
6. pending 未计入 queue_count 或错误计入 active_count。
7. pending 未纳入普通 FIFO/fade/mode/crossfade/重复入队原子守卫。
8. play/stop/locomotion 未清 pending。
9. start-after 错误追加为立即活动 tail，或改变既有无 delay API。
10. ADDITIVE 激活后未走 neutral-seed 与既有 shaping。

提前返回处用临时不中断探针；天然不敏感项单列 PASS，不把编译错误、错误 fixture 或任意失败计为有效变异。fresh implementer 与独立 reviewer 分责，Critical/Important 先补 RED 再修复。

## 8. 文档、完整门禁与开放边界

已新增 `CRY-ANIM-START-AFTER-001` 和第 **104** 个 delivered，14 open、32 kept、9 documents 不变。已同步八份当前文档、`animation_extended.md`、相关架构/运行文档和 `test_status_ledger.py`。合同-only RED 实际只有缺失的新行；稳定anchor `L->queued_start_after &&` 经 `git log --reverse -S` 与 `verify_status_ledger.py` 确认由Task 1生产提交首次引入。日期历史保持原文，当前边界明确拆分为内联后继已交付、tail链与通用逐动画flags仍开放。

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式 LSan、TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、master 集成复验、普通推送与实际远端收据。注册预期保持704、fuzz预期37，只写实际输出。skip/cancelled/pending/not triggered 不计通过，WARP/Proton/lavapipe 不冒充物理 GPU。

仍开放：tail/通用 flags、start-at-keytime、idle/move flags、deferred queue、自动 flags 默认策略、动态 Cry 参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。QNX 暂停且不读取连接信息或凭据，长期 goal 不因此 complete。

## 9. 决策记录

本次沿用既定增量路线和自动权限，由主代理选择内联 pending 方案并收敛边界；没有额外请求交互，也不把此记录写成用户对具体 API 或测试的另行批准。后续计划、实现和审查均以本规格为唯一范围。


## 10. 实施与 Task 2 实测记录（2026-12-31）

Task 1生产提交为 `467d227be51e3ebbfdbcec4030fc1aa6e8dc9b27`。实现保持内联pending API与计数、冻结后继clock/priority/event、下一次evaluate帧首激活、loop防卡死、激活不退回、无repeat普通首项回退、原子冲突及play/stop/locomotion清理；旧无delay与活动tail行为不变，ADDITIVE复用neutral-seed和既有shaping。公开 `AnimationLayer`/`AnimBlendState` 定长布局变化要求所有树内及外部调用方整体重编译。`g_clips[9]`、Snowflake pin和QNX边界未改。

六项正式新增测试为：

1. `animation_start_after_api_defaults_and_atomic_reject`
2. `animation_start_after_repeat_forward_clock_weights_and_promote`
3. `animation_start_after_reverse_repeat_activates_next_evaluation`
4. `animation_start_after_loop_fallback_and_no_delay_control`
5. `animation_start_after_nonrepeat_fifo_fallback_and_wait`
6. `animation_start_after_additive_and_lifecycle`

Task 2完成十类共 **24** 个有效行为敏感变异轮：repeat永不/同帧提前激活两轮；pending time/priority/event三轮；loop等待、激活后重新pending、无repeat回退堵死各一轮；queue_count/active_count两轮；普通FIFO、即时transition、重复start-after、fade-in、fade-out、mode、crossfade七个独立守卫轮；play/stop/locomotion三轮；活动tail与旧无delay两轮；ADDITIVE neutral-seed与shaping两轮。每轮均构建成功，animation以命名目标断言RED/exit 1，三项CTest以animation RED/exit 8，直接locomotion **10/10**和AIM **5/5**及对应CTest均PASS。repeat轮的loop控制、loop轮的既有repeat控制、ADDITIVE shaping轮的OVERRIDE控制等PASS不变量逐轮记录；没有把编译失败、错误fixture、陈旧binary、崩溃或任意失败计为证据。

逐轮mutant diff、build/direct/CTest原始输出与退出状态、目标RED/PASS和四文件恢复SHA-256保存在 `build-animation-start-after/task2-mutations/`。恢复后的四个hash与Task 1完全一致：

- `animation.h`: `efa76768b2b2fa3697a9228ce33a4e854e839f96644b1d585aab77b8d9bc6e5e`
- `animation.c`: `bf1587cd0c815126b4d2b51e9ed8101836730f221ff8b3f6b9e826a930794cc1`
- `anim_locomotion.c`: `4e1ea22fe8b3e554c28de8835477db1fe39529a4d9ac460debe5d1c5f1681c5f`
- `test_animation.c`: `60ec13470ec0c91e1e7dcb488574fb734f4ada139e20207ede42aaf18fd98d5c`

独立复算为 **10 classes + 24 rounds + 0 findings**。最终protected diff为0；重新构建五个focused消费目标后animation **201/201**、locomotion **10/10**、AIM **5/5**，focused **5/5 PASS**。稳定anchor的 `git log --reverse -S'L->queued_start_after &&'` 仅返回Task 1生产提交。只加入合同tuple后实际exit 1，唯一finding为缺第104行，输出 **103 delivered + 14 open + 32 kept + 9 documents + 1 finding**；文档同步后树半 **104 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **104 rows + 0 findings**，`git diff --check`通过。

本切片证据仅为source-derived与unit/CTest；未运行完整CTest、sanitizer、fuzz、archive、Task 3完整门禁、动态Cry参考差分或远端验收。**内联start-after后继已交付；tail链start-after与通用逐动画flags仍开放**。start-at-keytime、idle/move flags、deferred queue、Cry自动flags默认策略、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity保持开放，长期goal不complete。


## 11. Task 3 本地门禁与 whole-branch 审查（2026-12-31）

本地门禁在 `5dc2c287f1eb5a1938a75e794972e452e03c58ba` 上实际执行，Clang **23.1.6**，默认/fuzz GCC **16.2.1**，15个记录退出状态均为0：

- ASan+UBSan配置/五目标构建 **5.880/20.963秒**；显式LSan focused **5/5 PASS**（wrapper **0.117秒**，CTest **0.11秒**），未关闭LSan。直接animation **201/201（0.032秒）**、locomotion **10/10（0.006秒）**、AIM **5/5（0.005秒）**。ASan/UBSan/LSan诊断为0。
- TSan配置/三目标构建 **5.583/1.705秒**，focused **3/3 PASS**（wrapper **0.074秒**，CTest **0.07秒**），TSan诊断为0。
- 默认all构建 **79.660秒**；普通未过滤CTest **704 = 700 PASS + 4 SKIP + 0 FAIL**（wrapper **728.277秒**，CTest **728.27秒**）。四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计PASS。
- 独立fuzz配置/显式目标构建 **5.306/27.902秒**，fuzz **37/37 PASS**（wrapper **6.914秒**，CTest **6.91秒**）；七项合同 **7/7 PASS**（wrapper **204.423秒**，CTest **204.42秒**）。

原始日志在 `build-start-after-task3-logs/`：`asan-configure.log`、`asan-build.log`、`asan-focused-ctest.log`、`asan-direct-animation.log`、`asan-direct-locomotion.log`、`asan-direct-aim.log`、`tsan-configure.log`、`tsan-build.log`、`tsan-focused-ctest.log`、`default-all-build.log`、`default-unfiltered-ctest.log`、`fuzz-configure.log`、`fuzz-build.log`、`fuzz-ctest.log`、`contracts-ctest.log`；对应同名 `.status` 保存退出状态，`environment-start.log` 与 `final-repository-state.log` 保存工具链和最终状态。

whole-branch reviewer `agent-1208` 返回 **Ready to merge: Yes**，无Critical/Important。scoped re-review的Minor只涉及上一澄清提交的正向测试时序措辞：repeat在激活后关闭以验证active-once；p=.75帧先采样7.6，再在同帧帧末经既有old-end条件提升；最后 `.25` 只求值已提升后继。本规格与plan已据此修正，不把该场景写成独立p=1 weight-zero证据；共享weight-zero机制仍由已交付 `animation_repeat_last_key_transition_end_and_zero_weight_release` 覆盖，专用start-after weight-zero覆盖继续作为明确证据限制。既有Lua `tmpnam` warning保持parked。

本次仅改文档，四个受保护生产/正式测试文件与Task 1 SHA-256逐项一致，因此24轮变异及恢复hash无需刷新。Snowflake pin不变。archive/clean、master集成、普通推送、远端收据和最终Task 3独立审查仍待执行；tail/通用flags、start-at-keytime、deferred queue、动态参考差分、物理GPU/硬件、QNX、`#326` 和完整parity保持开放，长期goal不complete。


## 12. archive/clean、集成与有界远端收据（2026-12-31）

- **archive/clean**：validation HEAD为 `ea005a1a4f924e7099fdf320e2dc95326e76be4e`。无 `.git` archive configure/build identity为 `ea005a1a4f92`，configure/build **5.512/14.393秒**；compat/config注册 **Total Tests: 0，不记PASS**。独立 `--no-hardlinks` clean clone与feature完整SHA一致，nested configure/build **5.230/14.401秒**，compat/config **2/2 PASS**（wrapper **200.823秒**，CTest **200.82秒**）。证据保存在 `build-start-after-task3-logs/` 的 `step4-preflight`、`archive-create`、`archive-configure`、`archive-build`、`archive-register`、`clean-clone`、`clean-identity`、`clean-configure`、`clean-build`、`clean-contracts`、`step4-cleanup` 对应 `.log/.status` 后，仅删除三个固定临时目录。
- **集成与首次推送**：master从 `cf6d927578c611180685d272f29b8831e749c4d5` fast-forward到 `ea005a1a4f924e7099fdf320e2dc95326e76be4e`。指定五目标构建 **3.146秒**，focused+七项合同 **12/12 PASS**（wrapper **200.974秒**，CTest **200.97秒**），直接animation **201/201（0.012秒）**、locomotion **10/10（0.001秒）**、AIM **5/5（0.001秒）**。普通 `git push origin master` 更新 `cf6d9275..ea005a1a`，`ls-remote`与本地完整SHA一致。日志为同目录 `step5-fetch`、`step5-merge`、`step5-build`、`step5-focused-contracts`、`step5-direct-animation`、`step5-direct-locomotion`、`step5-direct-aim`、`step5-push`、`step5-ls-remote` 对应 `.log/.status`。
- **主CI单次快照**：2026-12-31T18:24:58+08:00汇总有界查询，不启动watch。主CI run **52947483772** 对上述SHA为 **queued / conclusion NONE**，17个已登记jobs为 **7 in_progress + 5 queued + 5 completed**；按conclusion为 **2 success + 3 skipped + 12 NONE/非终态**，不称PASS或FAIL。独立Windows run **52947483559**、job **163928561909** 为 **in_progress / NONE**；14个登记steps为 **6 success + 1 in_progress + 7 pending**，Build执行中，headless/contracts、WARP、Agility、artifact和Real GPU placeholder均pending。
- **Snowflake、Proton、QUIC与GPU边界**：Snowflake job **163928562137** 为 **queued且无steps，NOT RUN**，不预写UNAVAILABLE或PASS。独立Proton查询为 `[]`，**NOT TRIGGERED / NOT RUN**；主CI Proton reference job **163928563641** 零步骤skipped。QUIC查询为 `[]`，**NOT TRIGGERED / NOT RUN**。主CI Windows D3D12 **163928563654** 与Steam Deck **163928564813** 零步骤skipped；unavailable-receipt **163928562252** 仅记录UNAVAILABLE；native Metal **163928562132** queued，Windows Real GPU placeholder仍pending。WARP/Proton/lavapipe、placeholder、pending、skipped及UNAVAILABLE均不构成物理真实GPU验收。
- **原始收据与后续**：`step6-main-run-list.json.log`、`step6-windows-run-list.json.log`、`step6-proton-run-list.json.log`、`step6-quic-run-list.json.log`、`step6-main-jobs.json.log`、`step6-windows-jobs.json.log`、`step6-receipt-summary.log` 及对应status均保存在 `build-start-after-task3-logs/`。本receipt提交后的feature七项合同、master独立复验和普通推送随后执行；不循环等待或追加receipt提交自身CI。最终Task 3独立审查待执行，长期开放边界与Snowflake pin不变，长期goal不complete。
