# Animation Start-At-Keytime 设计

日期：2026-12-31
状态：Task 1生产、Task 2变异与第105行合同、Task 3本地门禁、whole-branch审查、archive/clean及master集成推送已交付；有界远端快照已记录，最终Task 3独立审查待执行。
基线：`30c487f909d28e5bb51f4c62cb9c61ccd8d50b65`。
隔离树：`.worktrees/animation-start-at-keytime`，分支 `animation-start-at-keytime`。

## 1. 选择、目标与范围

本切片选择**当前项与第一个内联后继之间的 start-at-keytime**，不扩展到 tail 链或通用 flags 容器。后继先 pending，只有前项归一化播放位置满足 Cry 的严格 keytime 比较时，才在 evaluate 帧首进入既有活动 transition；后继同时从同一归一化 keytime 对应的自身时长位置开始播放。

选择理由：它复用现有 pending、计数、清理和混合框架，回归面显著小于多级 tail pending 图或通用 flags 重写。tail start-after、start-at-keytime tail、idle/move、deferred queue、自动 flags 默认策略和空层首项 keytime seek 仍开放，不声称完整 CryAnimation/CryENGINE parity。

参考为 CryENGINE v3.1.2 Build 1742：

- `CryCharAnimationParams.h:110-116`：`CA_START_AT_KEYTIME` 等待前项经过指定 keytime，start-after 可由 keytime+repeat 模拟。
- `SkeletonAnim_Queue.cpp:662-677`：新动画从 `m_fKeyTime` 初始化归一化播放位置，transition priority/weight 与 repeat count 初始化。
- 同文件 `:729-792`：首项激活，无 delay 后继立即激活，带 keytime 的后继保持未激活。
- `SkeletonAnim_BlendMan.cpp:58-110`：每轮先求值 transition flags。
- 同文件 `:1119-1125`：已激活后继保持，读取前项 loop 与后继 delay flags。
- 同文件 `:1205-1217`：`atnew=前项归一化time`、`atold=atnew-0.000001f`，只有 `atold<keytime && atnew>keytime` 才增加前项 key-passed 并激活。
- 同文件 `:1269-1276`：未激活后继阻断更后项，无 delay 时立即激活。
- `CryCharAnimationParams.h:834-869`：key-passed 初始化为0；本切片条件满足时同帧即激活，因此无需增加一个无法产生额外行为的公开计数器。

既有 inline start-after、repeat-last-key、普通 FIFO、无 delay transition、八项活动和 golden 不变。隔离树实测基线：focused **5/5（0.04秒）**、animation **201/201**、locomotion **10/10**、AIM **5/5**、CTest注册 **704**。Snowflake固定 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改。

## 2. 方案比较

1. **采用：内联 keytime pending + 归一化阈值 + 后继 seek。** 新 API 保存 keytime 与 pending flag，在 evaluate 中换算前/后继各自时长；保留严格比较和较大步进漏检的源码行为，改动集中于现有状态机。
2. 扩展 `AnimQueuedClip` 与 tail，支持多级 keytime/start-after。需要表达多级 pending、阻断和提升元数据，适合后续通用 flags 切片，不采用。
3. 把 keytime 简化为 `prev<key && now>=key` 的常规区间检测，或只做 transition 不做后继 seek。看似易用却改变 Cry 严格比较、精确端点和大步进行为，并丢失起始姿态/事件，不采用。

## 3. 公开合同

在 `AnimationLayer` 尾部、`queued_start_after` 后增加：

```c
bool queued_start_at_keytime;
f32  queued_keytime;
```

新增：

```c
bool anim_layer_queue_start_at_keytime(AnimBlendState *state, u32 layer,
                                       u32 clip_index, f32 speed, bool loop,
                                       f32 transition_time, f32 key_time);
```

- `key_time` 是归一化 `[0,1]` 值，必须有限；transition_time沿用旧有限校验。NULL、非法层、非有限值、key_time<0或>1均原子拒绝。
- 本切片要求已有当前项。空层调用原子拒绝，不实现空层首项 keytime seek；start-after 的空层首项 play 行为不变。
- 成功时保存内联 clip/speed/loop/trans_time/keytime，设置 `has_queued_clip=true`、`queued_start_at_keytime=true`、`queued_transition_active=false`；`queued_start_after=false`，当前 transition weight=1，后继 priority/weight从0开始。
- pending 计 queue_count、不计 active_count。第一次 evaluate 起，后继 `queued_time=key_time*后继duration`，该位置在 pending 中保持但不得采样或触发事件；priority保持0。
- 已存在活动 transition、普通 FIFO/tail、start-after 或另一 keytime pending 时原子拒绝，不得进入活动 tail 追加分支持。
- `AnimQueuedClip`、既有公开函数签名、start-after 与无 delay 行为不变。两个字段改变公开定长布局，树内和外部调用方必须整体重编译，不声称旧二进制 ABI 兼容；memset使默认 flag=false/keytime=0。

## 4. 状态流与时序

```mermaid
flowchart TB
    Host[调用方] --> API[queue_start_at_keytime]
    API --> Pending[pending=true<br/>keytime∈0..1]
    Pending --> Seek[首次evaluate<br/>后继time=keytime*后继duration<br/>不采样、不触发事件]
    Seek --> Check{帧首前项归一化比较}
    Check -->|atold<key && atnew>key| Active[清pending<br/>进入既有活动transition]
    Check -->|其他| Wait[继续pending<br/>priority和事件冻结]
    Wait --> Check
    Active --> Blend[从keytime位置推进<br/>time/event/shaping/TRS]
    Pending -->|无repeat非循环前项结束| First[既有FIFO提升<br/>保留后继keytime位置]
```

```mermaid
sequenceDiagram
    participant Host as 调用方
    participant Layer as AnimationLayer
    participant Eval as anim_blend_evaluate
    Host->>Layer: queue_start_at_keytime(next, key=.5)
    Layer->>Layer: pending=true，保存归一化key=.5
    Host->>Eval: evaluate(0)
    Eval->>Layer: 后继time=.5*后继duration，但不采样/发事件
    Eval->>Layer: atnew==key，atnew>key为false，继续等待
    Host->>Eval: 小步推进后再次evaluate
    Eval->>Layer: atold<key且atnew>key，清pending并设active
    Eval->>Layer: 从后继keytime位置推进并混合
    Note over Layer: 大步进已远离keytime时<br/>不把普通区间跨越当成命中
```

## 5. 前项触发与后继起始位置

每次 evaluate 的每层，在既有 start-after 激活检查相邻的帧首位置、had_pose和two_active之前：

1. 若 keytime pending且后继 clip 有正 duration，先令 `queued_time=key_time*queued_duration`；这不是播放推进，只是物化 Cry 在入队时保存的起始位置。无有效正 duration 时保持0，不虚构 seek。
2. 前项 clip 有正 duration 时计算：

```c
f32 atnew = L->time / current_duration;
f32 atold = atnew - 0.000001f;
bool key_hit = atold < L->queued_keytime &&
               atnew > L->queued_keytime;
```

3. `key_hit=true` 时清 `queued_start_at_keytime`、设 `queued_transition_active=true`，随后在本帧进入既有两项 time/event/priority/shaping/TRS路径。否则保持pending。
4. 比较使用帧首已经保存的前项位置，与本切片其他 delay 激活顺序一致。`atnew==key` 不命中；下一小步使 `atnew>key` 且仍在归一化 `0.000001` 窗口内时，下一次evaluate才命中。
5. 这是 Cry 的严格近端比较，不是通用 `previous<key && now>=key` 区间 crossing。若大步进已使 `atold>key`，即使更早一帧曾跨过keytime也不命中；负speed从key上方整段跨到下方后，`atnew>key` 不成立，也不命中。但比较本身不检查speed/dt，帧首位置已处于 `atold<key && atnew>key` 近端窗口时，即使负speed或dt=0也会命中。这些源码边界必须有直接测试，不得“修正”为更符合直觉但不同的行为。
6. keytime不依赖repeat_count，也没有start-after的loop清除特例。前项loop可继续绕回直到近端命中；`repeat_last_key=true` 的非循环组合无法命中时保持pending，不增加人工超时；repeat=false的非循环前项按第6节走既有FIFO回退。
7. 激活后keytime flag已清，后续repeat/count变化不会重新pending。weight=0仍按既有路径提升，后继从keytime位置继续成为当前项。

## 6. 无repeat回退、冲突与清理

无repeat的非循环前项到尾时继续走既有普通FIFO提升，不因keytime未命中而卡死。提升前pending已经物化 `queued_time=key_time*queued_duration`；`promote_queued` 必须在plain-FIFO分支保存该flag/time，play_current后恢复time，避免错误从0开始。此路径对应前项移除后的队首激活，不伪称发生渐变。

`layer_has_transition` 扩展为：

```c
return L->queued_transition_active ||
       L->queued_start_after || L->queued_start_at_keytime;
```

普通FIFO、即时transition、start-after、另一个keytime、fade-in/out、mode和crossfade均对pending采用既有原子冲突规则；crossfade拒绝仍先于另一层旧fade提交。start-after与keytime互斥，不能在同一内联后继上叠加。

`clear_queued` 清两个delay flag和keytime；play/stop沿用该清理。locomotion两层同样清keytime pending，保留tail capacity、repeat配置和既有time/weight规则。公开play不得保留keytime seek到用户明确指定的新clip。

## 7. TDD 设计

先新增现有 `test_animation` 六项用例，取得缺字段/API的编译RED，再取得pending激活和起始位置行为RED后实现。CTest注册不变；若无其他变化，直接animation预期 **207/207**，只记录真实输出。

1. **API默认、空层拒绝和原子冲突**：全层默认false/0；空层完整state不变地拒绝。非法层、负数、>1、NaN/±Inf拒绝。活动transition、普通FIFO/tail、start-after、重复keytime及pending与普通FIFO/即时transition/fade/mode/crossfade冲突均原子拒绝，且不进入活动tail。
2. **精确端点、近端激活、后继seek、事件与weight=0**：前项duration2、位置4、repeat=true，归一化key=.5；后继duration4、位置0→8。time=1时dt=0不命中；再走0.000001秒仍未到下一次帧首检查，随后dt=.25在前项atnew=.5000005/atold=.4999995时激活。后继从time2推进到2.25，p=.25、weights=.9/.1，后继样本4.5、公开输出4.05；key前事件不触发，key后事件触发一次。继续p=1提升，输出6、count=0。
3. **大步进漏检、反向整段跨越与近端窗口**：duration2、key=.5，前项从0一次推进1.25秒至归一化.625，下一次evaluate不得因历史区间跨越激活。负speed从归一化.75经过.5到0，不得激活；repeat_count可形成但不替代key_hit。另以负speed、dt=0、前项帧首time1.000001直接置于近端窗口，比较满足时必须激活，不得把“反向不命中”扩展成额外方向门。
4. **loop与零speed边界**：loop前项用同样的精确近端窗口可以激活且repeat_count保持0。key=0且speed=0时atnew>0不成立，持续pending，不伪造完成。
5. **无repeat回退保留seek**：前项duration2、repeat=false、key=.75，后继duration4。前项到尾后按FIFO提升，后继从time3开始并采样位置6，pending=false/count=0，而非错误从0开始。
6. **ADDITIVE与生命周期**：基层6、当前delta2、后继常量delta4/duration4/key=.5，近端激活后dt=.25，delta=2.2、公开输出8.2。play/stop/locomotion清keytime flag/keytime值，保留tail pointer/capacity和repeat配置；旧start-after/additive/golden保持。

至少执行并恢复以下定向变异，每轮保存diff、原始断言/CTest状态、RED/PASS目标和四文件hash：

1. 近端永不激活，或 `atnew==key` 提前激活。
2. 改用普通区间crossing，使大步进/反向错误激活。
3. 忽略归一化duration或后继seek，导致time/姿态错误。
4. pending或key前事件被错误触发，key后事件遗漏。
5. 无repeat回退被堵死或丢失keytime起始位置。
6. pending计数错误或冲突守卫/活动tail拒绝缺失。
7. play/stop/locomotion未清flag/keytime。
8. 改变start-after、无delay旧入口或两类pending互斥。
9. loop被错误禁止，零speed被伪造激活。
10. ADDITIVE未使用neutral-seed或既有shaping。

提前返回处使用临时不中断探针；天然不敏感项单列PASS，不把编译错误、错误fixture、陈旧binary或任意失败计为证据。fresh implementer与独立reviewer分责，Critical/Important先补RED再修复。

## 8. 文档、门禁与开放边界

交付后新增 `CRY-ANIM-START-AT-KEYTIME-001`，目标第 **105** 个delivered，14 open、32 kept、9 documents不变。同步八份当前文档、规格和 `test_status_ledger.py`。合同-only RED只能缺新行，anchor必须由本切片生产提交首次引入并当前稳定，日期历史不改写。

完整门禁包括focused、默认全部目标、未过滤普通CTest、独立fuzz、ASan+UBSan+显式LSan、TSan、七项合同、最终HEAD archive/clean、独立逐任务与whole-branch审查、master集成复验、普通推送及实际远端收据。注册预期704、fuzz预期37，只写实际输出；skip/cancelled/pending/not triggered不算PASS，WARP/Proton/lavapipe不算物理GPU。

仍开放：空层首项keytime seek、tail/通用flags、idle/move、deferred queue、自动flags默认策略、动态Cry参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity。QNX暂停且不读取连接信息或凭据，长期goal不因此complete。

## 9. 决策记录

本次在自动权限下选择内联start-at-keytime而非tail/通用容器，并明确保留严格比较、较大步进漏检及后继keytime seek。没有额外请求交互，也不把此记录写成用户对具体API或测试的另行批准。后续计划、实现与审查以本规格为唯一范围。

## 10. Task 1生产与Task 2实测记录（2026-12-31）

Task 1生产提交为 `b2a5a79d97138a0aaab4e2186932bfadf9f75157`。交付仅覆盖当前项与第一个内联后继：pending计queue_count而不计active_count，priority/event冻结；每次evaluate先物化后继 `queued_time=keytime*queued_duration`，再以 `atnew=L->time/current_duration`、`atold=atnew-0.000001f` 执行严格 `atold<key && atnew>key`。精确等于、大步进和反向整段跨越不命中；帧首近端窗口内即使负speed也按比较命中；命中后复用活动transition并从keytime位置推进time/event/TRS。无repeat非循环前项到尾按普通FIFO提升并保留time3；pending冲突和活动tail拒绝、play/stop/locomotion清理、ADDITIVE neutral-seed/shaping及旧start-after/no-delay行为保持。公开布局变化要求整体重编译，`g_clips[9]`未变。

六项正式测试为 `animation_start_at_keytime_api_defaults_and_atomic_reject`、`animation_start_at_keytime_exact_activation_seek_events_and_promote`、`animation_start_at_keytime_large_step_and_reverse_crossing_do_not_activate`、`animation_start_at_keytime_loop_and_zero_speed_boundaries`、`animation_start_at_keytime_nonrepeat_fallback_preserves_seek`、`animation_start_at_keytime_additive_and_lifecycle`。Task 2执行十类 **24** 个有效变异轮，按类为 **2/2/2/2/2/3/4/3/2/2**：永不/等号激活，大步进/反向crossing，归一化/seek，pending与key前后事件，回退堵死/time清零，计数/守卫/活动tail，play/stop/locomotion清理，start-after/no-delay/pending互斥，loop/零speed，ADDITIVE neutral-seed/shaping。每轮build成功、命名animation RED/exit 1、三项CTest exit 8，locomotion **10/10**和AIM **5/5**保持PASS；逐轮保存diff、原始direct/CTest输出与状态、RED/PASS目标和四文件SHA-256恢复证明。ADDITIVE neutral-seed轮的新keytime六项天然PASS，由既有13个命名ADDITIVE用例取得RED；无效、陈旧binary和编译失败试跑均排除。最终直接animation **207/207**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，四文件与Task 1一致，证据在 `build-animation-start-at-keytime/task2-mutations/`。

只加入 `('b2a5a79d', 'Cry兼容动画start-at-keytime后继激活')` 后的合同-only RED实际exit 1，唯一finding为缺第105行，输出 **104 delivered + 14 open + 32 kept + 9 documents + 1 finding**。其后误选不存在的 `&&` anchor形式，两半各出现一次literal-not-found finding；根因是文档anchor选择错误，并非生产行为缺失。现统一采用实际稳定条件 `if (L->queued_start_at_keytime) {`，pickaxe仅返回Task 1 `b2a5a79d97138a0aaab4e2186932bfadf9f75157`；更正后树半 **105 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **105 rows + 0 findings**，生产、正式测试、四文件hash和两个validators未改。

当前边界仍为：**内联keytime已交付；空层首项keytime seek、tail链start-after/keytime与通用逐动画flags开放**。idle/move、deferred queue、自动flags默认策略、动态Cry参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放；Snowflake pin与QNX边界未改。Task 3 Steps 1–2本地门禁及whole-branch审查已实测，见第11节；archive/clean、集成、普通推送和远端收据待执行，不预写结果。

## 11. Task 3 本地门禁与 whole-branch 审查（2026-12-31）

Clang **23.1.6**，默认/fuzz GCC **16.2.1**，15个记录退出状态均为0。ASan+UBSan配置/五目标构建 **6/21秒**，显式LSan focused **5/5 PASS（CTest 0.11秒）**，直接animation **207/207**、locomotion **10/10**、AIM **5/5**，无sanitizer诊断且未关闭LSan。TSan配置/三目标构建 **6/2秒**，focused **3/3 PASS（CTest 0.07秒）**，无TSan诊断。默认all构建 **80秒**；普通未过滤CTest **704 = 700 PASS + 4 SKIP + 0 FAIL（CTest 729.56秒，wrapper 730秒）**。四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计PASS。独立fuzz配置/显式目标构建 **4/28秒**，fuzz **37/37 PASS（CTest 6.93秒）**；七项合同 **7/7 PASS（CTest 184.51秒）**。

原始日志和退出状态在 `build-keytime-task3-logs/`。关键文件为 `03-asan-ctest.log`、`04-asan-direct-animation.log`、`05-asan-direct-locomotion.log`、`06-asan-direct-aim.log`、`09-tsan-ctest.log`、`10-default-all-build.log`、`11-default-ctest.log`、`14-fuzz-ctest.log`、`15-contracts-ctest.log`；`16-validation-summary.log` 独立复算CTest状态行、direct计数和warning contexts。既有第三方Lua `tmpnam` linker warning为默认all **17行**、fuzz **1行**，不属于新增animation回归。

whole-branch reviewer `agent-1215` 对 `1502be96b4c4bd67357e4e10396affdca01fe52e` 返回 **Ready to merge: Yes**，无Critical/Important；严格反向fixture与更正后的第105行anchor均获接受。唯一Minor为已确认pre-existing的Lua `tmpnam` warning，继续作为third-party cleanup parked。完整审查保存在 `.superpowers/sdd/2026-12-31-animation-start-at-keytime/whole-branch-review.md`。

archive/clean、master集成、普通推送、远端收据和最终Task 3独立审查待执行。空层首项keytime seek、tail/通用flags、idle/move、deferred queue、动态参考差分、物理GPU/硬件、QNX、`#326` 和完整parity继续开放，Snowflake pin不变，长期goal不complete。

## 12. archive/clean、集成与有界远端收据（2026-12-31）

validation HEAD为 `f9abee6565a979d850c63937fc9c70fedff16419`。无 `.git` archive configure/build identity为 `f9abee6565a9`，耗时 **5/15秒**，compat/config注册 **Total Tests: 0，不记PASS**。独立 `--no-hardlinks` clean clone与feature完整SHA一致，nested configure/build **6/14秒**，compat/config **2/2 PASS（CTest 202.68秒，wrapper 202秒）**。原始日志和退出状态保存在 `build-keytime-task3-logs/22-step4-preflight` 至 `32-step4-cleanup` 对应 `.log/.status`；保存证据后仅删除三个固定临时目录。

master从 `30c487f909d28e5bb51f4c62cb9c61ccd8d50b65` fast-forward到该HEAD，指定五目标构建 **3秒**，focused+七项合同 **12/12 PASS（CTest 202.41秒，wrapper 203秒）**，直接animation **207/207**、locomotion **10/10**、AIM **5/5**。普通 `git push origin master` 更新 `30c487f9..f9abee65`，`ls-remote`完整SHA与本地一致；未rebase或强推。原始日志为同目录 `33-step5-fetch` 至 `42-step5-ls-remote` 对应 `.log/.status`。

2026-12-31T21:05:24+08:00执行一次有界汇总，不启动watch。主CI run **52969587491** 为 **queued / conclusion NONE**，28 jobs精确为 **6 completed + 14 in_progress + 8 queued**；conclusion为 **3 success + 3 skipped + 22 NONE/非终态**，不称全绿。独立Windows run **52969587420**、job **164001994950** 为 **in_progress / NONE**；14个登记steps为 **6 success + 1 in_progress + 7 pending**，Build执行中，headless/contracts、两个WARP步骤、Agility、artifact及Real GPU placeholder均pending，不记PASS。原始JSON为 `43-step6-integration-run-list.json.log`、`44-step6-main-jobs.json.log`、`45-step6-windows-jobs.json.log`，汇总为 `48-step6-receipt-summary.log`。

Snowflake job **164001995409** queued且零steps，**NOT RUN**，不预写UNAVAILABLE或PASS。独立Proton对本SHA查询为0，**NOT TRIGGERED / NOT RUN**；主CI Proton reference **164001997918** 零步骤skipped。QUIC对本SHA查询为0，**NOT TRIGGERED / NOT RUN**。主CI Windows D3D12 runtime **164001997268** 和Steam Deck **164001997150** 零步骤skipped；unavailable-receipt **164001995193** 只成功记录UNAVAILABLE boundary；native Metal **164001995518** queued，lavapipe及benchmark queued且属软件渲染。WARP/Proton/lavapipe、placeholder、pending、skipped和UNAVAILABLE不构成物理真实GPU验收。原始查询 `46-step6-proton-list.json.log`、`47-step6-quic-list.json.log` 及对应status均保留。

本纯收据提交自身CI不循环追加。空层首项keytime seek、tail/通用flags、idle/move、deferred queue、动态参考差分、物理GPU/硬件、QNX、`#326` 和完整parity继续开放，Snowflake pin不变，长期goal不complete；最终Task 3独立审查待执行。
