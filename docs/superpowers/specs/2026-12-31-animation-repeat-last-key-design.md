# Animation Repeat-Last-Key 设计

日期：2026-12-31
状态：当前切片已交付，Task 3 本地变异、合同与文档实测完成；Task 4 完整门禁与远端交付待执行。
基线：`048c6571f506c1c9d17fe0550c0a764b06cafb52`。
隔离树：`.worktrees/animation-repeat-last-key`，分支 `animation-repeat-last-key`。

## 1. 目标、范围与参考证据

本切片给 Break 的当前动画增加显式 repeat-last-key 能力：非循环正向越过尾端时保持最后 key，反向越过首端时保持第一 key，并把当前项 `repeat_count` 锁存为 1；loop 始终优先并继续绕回。默认关闭，既有调用方、golden 和非循环默认结束行为不变。

本切片只交付当前动画的边界保持、锁存计数以及与现有 FIFO、fade-out、活动 transition 和生命周期的组合。它为实现 start-after 提供必要状态，但**不实现** start-after、延迟激活、独立 per-animation flags、deferred queue 或 Cry 非零层自动补 `CA_REPEAT_LAST_KEY | CA_FADEOUT` 的默认策略，也不声称完整 CryAnimation/CryENGINE parity。

参考为 CryENGINE v3.1.2 Build 1742：

- `SkeletonAnim_Queue.cpp:104-115`：非零层无 loop/repeat 标志时自动补 repeat-last-key 与 fade-out；本切片保留 Break 默认关闭的兼容边界，由调用方显式启用。
- `SkeletonAnim_BlendMan.cpp:335-339`：loop 清除 repeat-last-key 效果。
- 同文件 `:353-373`：正向越过归一化尾端后 `repeat_count=1`、不移除并保持 `time=1`。
- 同文件 `:419-440`：反向越过首端后 `repeat_count=1`、不移除并保持 `time=0`。
- 同文件 `:443-446`：transition weight 为零仍标记移除，说明 repeat 边界与权重移除是两个条件。
- 同文件 `:1197-1199,1220-1225,1272-1276`：start-after 依赖前项 repeat count，loop 前项不等待；这些激活规则留到后续切片。
- `SkeletonAnim_Queue.cpp:676`：新动画初始化 repeat count 为零。

隔离树已实测基线：focused **5/5（0.04秒）**、animation **188/188**、locomotion **10/10**、AIM **5/5**，CTest 注册 **704**。构建使用固定 Snowflake `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；不修改 Snowflake。

## 2. 方案比较

1. **采用：逐层 opt-in setter，加当前项布尔配置和锁存计数。** 复用现有时间推进、采样、事件、FIFO 和 transition；只在当前层边界及移除条件增加门控。改动小，默认行为不变，并为后续 start-after 提供稳定读取点。
2. 扩展 play/queue flags，并给每个 `AnimQueuedClip` 增加 repeat 元数据。更接近最终完整 flags 模型，但会同时改变多个公开签名、排队布局及活动后继语义，超出本切片，不采用。
3. 非零层默认自动开启 repeat+fade-out。符合 Cry 默认调用路径，却会破坏 Break 已有非循环测试和调用方，不采用；自动 flags 映射可另行设计迁移。

## 3. 公开合同与兼容性

在 `AnimationLayer` 尾部增加：

```c
bool repeat_last_key;
u32 repeat_count;
```

新增公开函数：

```c
bool anim_layer_set_repeat_last_key(AnimBlendState *state,
                                    u32 layer, bool enabled);
```

- 有效层为 `0..ANIM_MAX_LAYERS-1`。NULL 或越界层返回 `false`，完整 state 不变；有效调用保存逐层配置并清 `repeat_count`，返回 `true`。
- 初始化默认 `repeat_last_key=false`、`repeat_count=0`。配置像 additive weight 一样属于层策略，play、stop、FIFO/transition 提升和 crossfade 不静默关闭；调用方可显式关闭。
- `repeat_count` 是当前项的 0/1 锁存状态，不是循环次数，不累计。它只在当前项按播放方向越过有效正 duration 的边界时置 1。
- `AnimQueuedClip` 不增加字段。活动后继仍走既有 clock；提升为当前项后继承所属层的 repeat 策略，并由 `play_current` 从 count 0 开始。
- 两个字段改变公开定长 `AnimationLayer`/`AnimBlendState` 布局。树内及外部静态/二进制调用方必须**整体重编译**，不声称旧二进制 ABI 兼容；旧 C 源调用无需手工初始化新字段。

## 4. 分层、状态流与调用时序

```mermaid
flowchart TB
    Caller[现有动画调用方] --> Setter[逐层 repeat_last_key setter]
    Caller --> Play[play / queue / crossfade / locomotion]
    Setter --> Layer[AnimationLayer 当前项策略与 count]
    Play --> Layer
    Layer --> Clock[当前项时间推进与边界锁存]
    Clock --> Sample[既有 clip 采样与事件]
    Sample --> Gates{移除原因}
    Gates -->|repeat 边界且未淡出| Hold[保持首/尾 key 与 FIFO]
    Gates -->|fade 到零或 transition weight 0| Promote[既有提升或移除]
    Promote --> Reset[新当前项 count=0]
    Hold -. 后续独立切片 .-> StartAfter[start-after 读取 count]
```

```mermaid
stateDiagram-v2
    [*] --> Playing: play / promote / crossfade commit<br/>count=0
    Playing --> Playing: loop 正反向绕回<br/>count=0
    Playing --> HeldLast: 非循环正向越过尾端<br/>time=duration, count=1
    Playing --> HeldFirst: 非循环反向越过首端<br/>time=0, count=1
    HeldLast --> HeldLast: 同向继续推进<br/>保持尾 key 与 count=1
    HeldFirst --> HeldFirst: 同向继续推进<br/>保持首 key 与 count=1
    HeldLast --> Playing: 新 play / 提升 / crossfade<br/>count=0
    HeldFirst --> Playing: 新 play / 提升 / crossfade<br/>count=0
    HeldLast --> Removed: fade 到零 / stop / 无后继移除<br/>count=0
    HeldFirst --> Removed: fade 到零 / stop / 无后继移除<br/>count=0
```

```mermaid
sequenceDiagram
    participant Host as 调用方
    participant Layer as AnimationLayer
    participant Eval as anim_blend_evaluate
    participant Queue as FIFO/transition
    Host->>Layer: set_repeat_last_key(true)
    Layer->>Layer: enabled=true, count=0
    Host->>Eval: evaluate(dt)
    Eval->>Layer: 推进当前 time；loop 优先
    alt 非循环越过首/尾边界
        Eval->>Layer: clamp 到首/尾，count=1
        Eval->>Eval: 触发既有事件并采样首/尾 key
        Eval->>Queue: repeat 边界不触发结束提升
    else fade-out 到零或 transition weight==0
        Eval->>Queue: 保留原提升/移除
        Queue->>Layer: 新当前项 count=0，或移除后清零
    end
```

## 5. 时间、事件与精确边界

时间推进先保留旧值并计算本帧有符号位移 `dt * speed`：

- `looping=true` 时完全复用既有正反向 modulo、事件和绕回逻辑，求值后 `repeat_count=0`；repeat 配置只保留，不覆盖 loop。
- 非循环且 `duration>0` 时沿用现有 clamp。正向位移使未钳制时间**严格大于** duration，则保持 `time=duration`、置 count 1；反向位移使未钳制时间**严格小于** 0，则保持 `time=0`、置 count 1。
- 恰好到达 duration 或 0 时先钳制，但对应 Cry 的 `>1` / `<0` 分支尚未发生，count 保持 0；下一次同向推进才锁存 1。测试必须分别覆盖恰好到端点和真实越界，不能用 `>=` / `<=` 偷换参考语义。
- count 一旦为 1，在非循环当前项的后续内部播放和 clamp 中保持；不是每帧重新模拟一次完成。只有本切片明确的 loop、新动画、替换、移除或 setter 重置路径清零。
- `duration<=0`、缺失 clip、零 speed 或零 dt 不虚构 repeat 完成；既有时间、事件和数值行为不改。非有限输入不在本切片新增标准化规则。
- 首/尾 key 的采样复用当前 `clip_sample`。边界事件沿用 `fire_clip_events` 已有的非循环闭端点规则；越界后重复 clamp 不重复制造新时间区间或端点事件。

## 6. FIFO、fade-out 与活动 transition

### 普通 FIFO

当前项启用 repeat 后，正向到尾不因 `time>=duration` 自动提升普通 FIFO 后继；当前项保持可见，待播项及 tail 保留，count 只在真实越界时锁存。这里用 `repeat_last_key` 阻止“结束移除”，而不是要求 count 已经为 1，从而覆盖恰好到尾的首帧。关闭配置后，下一帧恢复既有结束提升。

非基础层 fade-out 到零是独立移除原因：有待播项时仍按既有顺序提升；无待播项时最后采样后 weight=0、count=0，后续旧 time 冻结。zero-weight/no-pose 路径不得复活旧项，也不得让 repeat 永久卡住 fade-out。

### 活动 transition

`transition_done` 的“旧当前非循环到尾”分支在 repeat 启用时不得单独提升；旧当前与后继仍按原 priority、time、event 和 TRS 规则混合。`transition_weight<=0` 始终保留既有提升，与 Cry 的 weight-zero removal 一致，提升后新当前 count=0。

本切片不实现 start-after，不改变 queued/tail 激活时刻、priority/shaping、八项活动上限或 additive-neutral seed。zero-weight 的当前项仍推进时间与事件；repeat 只挡结束移除，不挡 fade-out/transition-weight 移除。

### 生命周期

- `play_current`：每次新当前从 count 0 开始，覆盖 play、fade-in、FIFO 和 transition 提升；保留层 repeat 配置。
- `anim_layer_stop`：清 count，保留配置。
- instant/gradual crossfade 真正提交新 clip，以及覆盖另一层未完成 crossfade 时：替换后的当前 count=0；旧片段在提交前仍按原时钟运行。
- `anim_loco1d_apply`：两个被覆盖层 count=0，配置保留；不得通过 memcpy/浅拷贝引入新所有权。
- setter：有效切换清 count；关闭后既有默认行为恢复。

## 7. TDD 与定向变异

先改现有 `engine/tests/test_animation.c`，取得缺 API/字段的编译 RED，再逐组取得行为 RED 后实现最小代码。新增七类测试，均加入现有 `test_animation`，CTest 注册数不变；若无其他测试增减，直接 animation 预期 **195/195**，最终只记录真实输出。

1. **API、默认和原子性**：默认 false/0，全部有效层可设置；NULL、16、17、`UINT32_MAX` 原子拒绝；切换清 count 且配置按层隔离。
2. **正向保持、采样、事件和重播**：duration 1、位置 0→10、尾端事件；越界后 time=1/count=1/位置10，后续 clamp 不重复尾事件；重新 play 后 count=0、time=0。
3. **反向与 loop 优先**：负 speed 越过首端后 time=0/count=1/首 key；同层启用 loop 后原正反向 wrap、完整周期事件保持且 count=0。
4. **普通 FIFO 与 fade-out**：repeat 当前到尾不提前提升，FIFO 元数据保持；关闭后恢复提升。fade-out 到零时有后继仍提升、无后继仍移除，且不复活、不遗留当前 count。
5. **活动 transition**：较长 transition 中旧项 repeat 到尾不提前提升；旧项 time/count 与第二项独立。priority 到 1、transition weight=0 后仍提升并保留第二项既有 time/speed/loop，新的当前 count=0。
6. **play/stop/crossfade/locomotion 重置**：所有替换路径 count=0、repeat 配置按合同保留；同层与跨层 gradual/instant crossfade、locomotion 两层均有断言。既有 locomotion 直接测试继续验证旧输出。
7. **精确端点、零 duration 和默认兼容**：恰好到端点先保持 count 0，下一同向推进置 1；零/负 duration、缺失 clip、零 speed/dt 不虚构 count；未启用 repeat 的旧非循环/FIFO/golden 行为保持。

至少执行并精确恢复以下定向变异；每轮保存 diff、目标断言、直接/CTest 原始退出状态和恢复 hash，不用任意失败代替行为敏感 RED：

1. 忽略正向 repeat 或不锁存 count。
2. 忽略反向 repeat。
3. loop 被 repeat 覆盖或绕回后未清 count。
4. FIFO 仍按旧尾端提升；另一轮让 fade-out 被 repeat 永久阻挡。
5. transition 旧尾端忽略 repeat；另一轮错误地连 transition weight=0 也阻挡。
6. play/提升、crossfade、locomotion 分别漏清 count。
7. setter 接受非法输入、写入其他层或改变默认配置。
8. 把严格越界误写成等号即锁存，或对零 duration/缺失 clip 虚构 repeat。

天然不敏感字段记录 PASS 不变量；早期断言短路时使用临时不中断探针，并在恢复后确认生产与正式测试 diff 为零。独立 implementer 与 reviewer 分责，Critical/Important 先补 RED 再修复和复审。

## 8. 文档、完整门禁与开放边界

交付后已同步当前状态文档、`docs/design/animation_extended.md`、相关架构/运行文档及 `test_status_ledger.py`，新增 parity ID `CRY-ANIM-REPEAT-LAST-KEY-001`；实际为第 **103** 个 delivered，14 open、32 kept、9 个合同文档不变。合同-only RED 只有缺失的新行，文档 GREEN 后记录为 delivered。新行使用生产提交首次引入且当前稳定的 `!L->repeat_last_key &&` 源锚点，并由 `git log --reverse -S` 与 `verify_status_ledger.py` 验证。

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式 LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务与 whole-branch 审查、master 集成复验、普通推送及实际远端收据。普通注册预期保持704、fuzz预期保持37；只写实际结果。archive 注册 0 不计 PASS，skip/cancelled/pending/not triggered 不计通过，WARP/Proton/lavapipe 不冒充物理真实 GPU。

仍开放：Cry 自动 flags 默认策略、start-after、独立 per-animation transition/flags、deferred queue、动态 Cry 参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。QNX 继续暂停且不读取连接信息或凭据，长期 goal 不因此 complete。

## 9. 决策记录

本次沿用用户既定的增量路线和“继续”指令，在自动权限模式下由主代理选择第 1 方案并收敛上述边界；没有额外请求交互，也不将此记录表述为用户对具体字段或测试用例的另行批准。规格自审与后续实现计划均以此合同为唯一范围。


## 10. 实施与 Task 3 实测记录（2026-12-31）

Task 1 生产提交为 `d1cf794400fda4c5acea1105af7fe5db46945206`，Task 2 生产提交为 `c28becc788c7467df19921cf45e60386f2a32ac3`。实现保持逐层显式 opt-in、默认 false/0、正反向严格越界锁存、loop 优先、FIFO/transition 旧尾端保持、fade/weight 释放和生命周期清零；两个公开字段要求所有树内及外部调用方整体重编译。`g_clips[9]`、Snowflake pin 和 QNX 边界未改。

七项正式新增测试为：

1. `animation_repeat_last_key_api_defaults_and_atomic_validation`
2. `animation_repeat_last_key_forward_hold_pose_event_and_replay`
3. `animation_repeat_last_key_reverse_hold_and_loop_precedence`
4. `animation_repeat_last_key_play_stop_crossfade_and_locomotion_reset`
5. `animation_repeat_last_key_fifo_hold_and_fadeout_release`
6. `animation_repeat_last_key_transition_end_and_zero_weight_release`
7. `animation_repeat_last_key_exact_end_and_zero_duration_compatibility`

Task 3 完成八类共 **18** 个有效行为敏感变异轮：正向、反向、loop 各一轮；visible/zero-weight FIFO、fade-out successor/no-successor/no-pose 共五轮；transition 旧尾端与 weight=0 两轮；play/提升一轮，三种 crossfade 提交一轮，两个 locomotion 层一轮；setter 非法索引、跨层写入与默认开启三轮；正反向等号端点一轮，零/负 duration 与缺失 clip 一轮。每轮均构建成功，animation 以目标断言 RED/exit 1，focused CTest 以 animation RED/exit 8，直接 locomotion/AIM 及四个非 animation focused CTest 均 PASS。三个 crossfade 提交、两个 locomotion 层和三个无效 duration 场景使用的临时非中断探针已撤除；没有把编译失败、错误 fixture、陈旧 binary、崩溃或任意失败计为证据。

逐轮 mutant diff、原始输出/退出状态、目标 RED/PASS 不变量和四文件恢复 SHA-256 保存在 `build-animation-repeat-last-key/task3-mutations/`。恢复后的四个 hash 与 Task 2 完全一致：

- `animation.h`: `21b93927f5ea4e2d386c719edef2a55be1f49f8de0a39c1dd4e2dd0ab36219ab`
- `animation.c`: `fee2a79d6ed2c395a23ec84bf936a805047900492856cc22aa8229afb044a329`
- `anim_locomotion.c`: `1d690201c1ca1b32001e77f77b6f145a42a02dc87abaac8d25d7e67a43796a1c`
- `test_animation.c`: `95b703083692d138a63649732e37f09f3a710505ef896afb867a5ffc8cc91a99`

最终 protected diff 为 0；重新构建后 animation **195/195**、locomotion **10/10**、AIM **5/5**，focused **5/5 PASS**。稳定 anchor 的 `git log --reverse -S'!L->repeat_last_key &&'` 仅返回 Task 2 生产提交。只加入合同 tuple 后实际 exit 1，唯一 finding 为缺第 103 行，输出 **102 delivered + 14 open + 32 kept + 9 documents + 1 finding**；文档同步后树半 **103 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **103 rows + 0 findings**，`git diff --check` 通过。

本切片证据仅为 source-derived 与 unit/CTest；未运行完整 CTest、sanitizer、fuzz、archive、Task 4 或远端门禁。**repeat-last-key 已交付；start-after 仍开放**。自动 flags 默认策略、独立 per-animation flags、deferred queue、动态 Cry 参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity 保持开放。


## 11. Task 4本地门禁与whole-branch审查记录（2026-12-31）

Clang **23.1.6** 上实际完成：ASan+UBSan配置/构建 **5/23秒**，显式LSan focused **5/5 PASS（CTest 0.12秒）**，直接animation **195/195**、locomotion **10/10**、AIM **5/5**；TSan配置/构建 **5/1秒**，focused **3/3 PASS（CTest 0.07秒）**，均无sanitizer诊断且未关闭LSan。默认all构建 **83秒**；普通未过滤CTest **704 = 700 PASS + 4 SKIP + 0 FAIL（CTest 722.02秒）**。独立fuzz配置/显式目标构建 **5/28秒**，fuzz **37/37 PASS（CTest 6.62秒）**；七项合同 **7/7 PASS（CTest 202.77秒）**。四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，未计PASS。

原始日志在 `build-rlk-task4-logs/`。focused/direct证据为 `03-asan-focused-ctest.log`、`04-asan-direct-animation.log`、`05-asan-direct-locomotion.log`、`06-asan-direct-aim.log`、`09-tsan-focused-ctest.log`；默认all、未过滤CTest、fuzz及七项合同分别为 `10-default-all-build.log`、`11-default-unfiltered-ctest.log`、`14-fuzz-ctest.log`、`15-contracts-ctest.log`。configure/build、精确命令、起止时间及退出状态保存在同目录其余编号日志。

独立whole-branch reviewer `agent-1201` 初审 verdict 为 **With fixes**：没有生产代码正确性问题，唯一Important是Task 1–3持久独立审查记录缺失。controller已保存 `task-1-independent-review.md`、`task-2-independent-review.md`、`task-3-independent-review.md`，并向三份implementer报告追加匹配addenda。SDD ledger记录实际独立门禁为controller-dispatched `agent-1195`（Task 1）、`agent-1197`（Task 2）、`agent-1199`（Task 3），均spec compliant / Approved；implementer-session self-review不构成这些独立门禁。同一 `agent-1201` scoped re-review确认所有findings已解决、无新增破坏，ledger记录无剩余Critical/Important/Minor产品finding；修正未改生产或正式测试。

本提交只记录本地门禁与审查结论；archive/clean、master集成、普通推送和远端收据尚待实际执行，不作预先通过声明。**repeat-last-key已交付；start-after仍开放**。自动flags默认策略、独立per-animation flags、deferred queue、动态Cry参考差分、物理真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity保持开放，长期goal不complete。


## 12. archive/clean、集成与远端实际收据（2026-12-31）

validation/功能HEAD `713a785444857eeb9a6100f498293f54cfc2639c` 的无 `.git` archive configure/build identity为 `713a78544485`，compat/config注册 **Total Tests: 0，不记PASS**；独立 `--no-hardlinks` clean clone完整SHA一致，nested-`r` identity相同，compat/config **2/2 PASS（CTest 199.59秒）**。目录创建证明与日志保存后仅删除三个固定临时目录。master从 `048c6571f506c1c9d17fe0550c0a764b06cafb52` fast-forward到该HEAD，指定目标构建 **3秒**，focused+七项合同 **12/12 PASS（CTest 200.66秒）**，直接animation **195/195**、locomotion **10/10**、AIM **5/5**。普通 `git push origin master` 更新 `048c6571..713a7854`，`ls-remote`完整SHA与本地一致，未rebase或强推。证据在 `build-rlk-task4-logs/19-step4-preflight.log` 至 `41-master-ls-remote.log`。

2026-12-31T15:59:31+08:00只汇总一次有界远端快照，不启动watch。主CI run `52927365764` 为 **queued / conclusion空**；28 jobs精确 **7 completed + 19 in_progress + 2 queued**，按conclusion为 **4 success + 3 skipped + 21空/非终态**，不称全绿。独立Windows run `52927365673`、job `163861599120` 为 **in_progress / conclusion空**；14个已登记steps为 **6 success + 1 in_progress + 7 pending**，Build正在执行，headless/contracts、WARP、Agility、artifact及Real GPU placeholder均pending，未记PASS。

Proton对本SHA查询为 `[]`，**NOT TRIGGERED / NOT RUN**；主CI Proton reference `163861601756` 零步骤skipped。Snowflake job `163861599650` 虽completed/success，实质Snowflake checkout、依赖、configure/build、测试和fuzz全skipped，仅UNAVAILABLE boundary成功，**UNAVAILABLE / NOT RUN**。QUIC查询 `[]`，**NOT TRIGGERED / NOT RUN**。主CI Windows D3D12 `163861601556` 与Steam Deck `163861602051` 零步骤skipped；unavailable-receipt `163861599675` 只记录UNAVAILABLE。native Metal `163861599688` 仍in_progress且device contract pending；lavapipe `163861947604` 和benchmark `163861947660` 仍in_progress且属软件渲染。WARP/Proton/lavapipe、placeholder和pending均不构成物理真实GPU验收。原始JSON及汇总为 `42-remote-run-list.json.log` 至 `47-remote-receipt-summary.log`。

本纯收据提交自身CI不循环追加。**repeat-last-key已交付；start-after仍开放**。自动flags默认策略、独立per-animation flags、deferred queue、动态Cry参考差分、物理真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放，Snowflake pin不变，长期goal不complete。
