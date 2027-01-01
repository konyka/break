# Animation Initial Keytime 设计

日期：2026-12-31
状态：Task 3本地门禁、archive/clean、master集成、普通推送与有界远端收据已交付；最终Task 3独立审查及worktree/branch/SDD清理由controller执行，长期开放边界保持不变。
基线：`6149cd11aa89777a39dcb1085e065cb7a2e136d7`。
隔离树：`.worktrees/animation-initial-keytime`，分支 `animation-initial-keytime`。

## 1. 目标与范围

本切片补齐空层首项的 start-at-keytime 初始 seek：现有 `anim_layer_queue_start_at_keytime` 在没有当前项时不再原子拒绝，而是创建立即 active 的首项；第一次 `anim_blend_evaluate` 时从 `key_time*duration` 的位置采样并继续播放。首项不是 queued 后继，也不参与 delay active-count 计算。

本切片只处理首项初始 seek 及其生命周期，不扩展到 tail/通用 flags、deferred queue 或自动 flags 默认策略。已交付的非空 keytime pending、严格近端比较、无 repeat seek 回退、start-after 和无 delay transition 均保持不变，不声称完整 CryAnimation/CryENGINE parity。

参考为 CryENGINE v3.1.2 Build 1742：

- `SkeletonAnim_Queue.cpp:662-672`：`m_fKeyTime>=0` 时，新动画的 previous/current normalized time 都从 keytime 初始化。
- 同文件 `:674-677`：transition priority/weight 与 repeat count 另行初始化，keytime seek 不改变这些状态。
- 同文件 `:712-792`：首项直接激活；有 delay 的后继保持未激活，说明首项与 pending 后继是不同状态。
- `SkeletonAnim_BlendMan.cpp:58-97`：队首必须激活，未激活队首才阻断输出。
- `SkeletonAnim_BlendMan.cpp:1205-1217` 的严格前项 keytime 比较只适用于后继激活，不是首项初始 seek 的额外等待条件。

隔离树实测基线：focused **5/5（0.04秒）**、animation **207/207**、locomotion **10/10**、AIM **5/5**、CTest注册 **704**。Snowflake固定 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改。

## 2. 状态表示方案比较

1. **采用：独立的 `initial_keytime_pending` / `initial_keytime`。** 明确表示当前首项还需在第一次 evaluate 物化起始位置，与 `queued_start_at_keytime` 的后继 pending 完全分离。状态清晰，守卫和提升逻辑不易误用。
2. 复用 `queued_start_at_keytime`，同时令 `has_queued_clip=false`。虽然少两个字段，但会把 active 当前项伪装成 transition pending，破坏 `layer_has_transition`、计数、crossfade和清理语义，不采用。
3. 新增 `anim_layer_play_at_keytime`。可避免扩展 queued 状态，但会迫使调用方改用不同入口，也无法消除首次 evaluate 的时长换算和生命周期清理，不采用。

## 3. 公开合同

在 `AnimationLayer` 尾部、`queued_keytime` 后增加：

```c
bool initial_keytime_pending;
f32  initial_keytime;
```

不新增公开函数，复用：

```c
bool anim_layer_queue_start_at_keytime(AnimBlendState *state, u32 layer,
                                       u32 clip_index, f32 speed, bool loop,
                                       f32 transition_time, f32 key_time);
```

- 既有有限 transition_time 与归一化 `[0,1]` key_time 校验不变，非法输入仍在任何写入前原子拒绝。
- 空层调用成功时复用 `anim_layer_play` 建立 active 当前项，然后只写 `initial_keytime_pending=true` 与 `initial_keytime=key_time`。`has_queued_clip=false`、`queued_start_at_keytime=false`、`queued_transition_active=false`，queue_count和active_count都为1。
- 首次 evaluate 前 `time=0` 是既有 play 初始化；首次 evaluate 才物化 `time=initial_keytime*当前duration`。这不是 delay，也不是把 normalized 值误当秒写入。
- 首次物化后立即清 `initial_keytime_pending=false` 与 `initial_keytime=0`，后续 evaluate 不得再次 seek。`prev_time` 在物化后取得，因此 dt=0只采样key位置而不伪造从0到key的事件区间。
- 当前 clip 缺失或 duration<=0 时不 seek 并消费/清理pending，不留下影响后续clip的陈旧seek；首次 `dt=0` 求值仍保持time=0，正dt的time推进沿用既有时钟。没有有效duration时不虚构姿态。
- 非空已有当前项仍走原 `queued_start_at_keytime` pending，不写initial字段。start-after与无delay首项仍为 `initial_keytime_pending=false/initial_keytime=0`。
- 两个字段改变公开定长 `AnimationLayer`/`AnimBlendState` 布局，树内与外部调用方必须整体重编译，不声称旧二进制ABI兼容；memset初始化默认false/0。

## 4. 状态流与调用时序

```mermaid
flowchart TB
    Host[空层调用start_at_keytime] --> Play[复用play建立active首项]
    Play --> Initial[initial_pending=true<br/>queue_count=active_count=1]
    Initial --> First{第一次evaluate}
    First -->|有效正duration| Seek[time=keytime*duration<br/>清pending/keytime]
    First -->|缺失或duration<=0| Zero[不seek，dt=0时time=0<br/>清pending/keytime]
    Seek --> Sample[从key位置采样<br/>之后正常time/event]
    Zero --> Sample
    Sample --> Continue[后续evaluate不再seek]
```

```mermaid
sequenceDiagram
    participant Host as 调用方
    participant Layer as AnimationLayer
    participant Eval as anim_blend_evaluate
    Host->>Layer: queue_start_at_keytime(empty, key=.5)
    Layer->>Layer: active=true, has_queued=false, initial_pending=true
    Host->>Eval: evaluate(0)
    Eval->>Layer: time=.5*duration，清initial_pending
    Eval->>Layer: prev_time=time，采样key位置，无伪造pre-key事件
    Host->>Eval: evaluate(dt)
    Eval->>Layer: 从key位置继续time/event，不再次seek
    Host->>Layer: play/stop/crossfade commit/locomotion
    Layer->>Layer: 清initial_pending与initial_keytime，避免泄漏
```

## 5. 求值顺序与事件

在每层既有 queued keytime/start-after 激活逻辑之前插入：

```c
if (L->initial_keytime_pending) {
    L->initial_keytime_pending = false;
    const AnimClip *clip = clip_at(clips, clip_count, L->clip_index);
    if (clip && clip->duration > 0.0f)
        L->time = L->initial_keytime * clip->duration;
    L->initial_keytime = 0.0f;
}
```

随后仍走既有 had_pose、`prev_time=L->time`、`advance_layer_time` 和 `fire_clip_events`：

- dt=0时time保持key位置，prev==now，只采样该姿态，不触发key前或key后事件。
- 正dt从key位置继续，只有实际跨过后续时间点的key后事件触发；key前事件不能补发。
- key=0时从0开始并清pending；key=1时从duration开始，非循环/loop/repeat沿用既有规则，不额外制造端点事件。循环零位移不再取模，因此key=1的dt=0保持尾端位置；实际非零位移仍正常回绕。
- 若首次evaluate同时存在活动后继，先物化首项time，再执行既有queued激活与两项时钟/混合；initial pending本身不进入 `layer_has_transition`。

## 6. 生命周期与兼容边界

- `play_current`：清initial pending/value，确保公开play、fade-in和普通提升的新当前从0开始；空层start-at-keytime在该调用之后再设置新initial值。
- `anim_layer_stop`：清initial pending/value，沿用队列/weight/crossfade清理。
- instant crossfade、gradual fade_done和覆盖另一层旧crossfade的提交点：清initial pending/value；crossfade尚未提交时，from clip仍可在首次evaluate物化自己的seek。
- `anim_loco1d_apply`：两个被覆盖层清initial pending/value，保留tail capacity、repeat配置和原有weight/time规则。
- 非空 `queued_start_at_keytime` 的物化、严格近端比较与plain-FIFO seek保留不改；initial字段不得参与 queued count 或 transition guard。

## 7. TDD 设计

先新增现有 `test_animation` 四项用例，取得缺字段的编译RED，再取得空层拒绝/未seek的行为RED后实现。CTest注册不变；若无其他变化，直接animation预期 **211/211**，只记录真实输出。

1. **空层seek、姿态、事件和只消费一次**：clip duration4、位置0→8，pre_key@1.9/post_key@2.1，空层key=.5。入队立即active/count1/has_queued=false/initial_pending=true。dt=0后time=2、姿态4、无事件；再dt=.25后time=2.25、姿态4.5，只有post_key一次；后续不再重置time。
2. **key=0/1、缺失/零duration与ADDITIVE**：key=0从0开始；key=1从duration开始且遵循repeat/端点规则，loop在dt=0保持尾端、实际正dt才回绕，plain-FIFO looping后继同样覆盖。缺失clip和零duration在首次evaluate(dt=0)清pending、time=0；正dt沿用既有时钟。基层6、空层additive delta0→4/duration4/key=.5，首次dt=0输出8，active_count=1。非法keytime继续原子拒绝。
3. **play/stop/crossfade/locomotion清理**：分别建立未物化initial pending，验证公开play、stop、instant crossfade、gradual fade_done、跨层旧fade提交和locomotion两层均清flag/value；crossfade提交前from clip的seek仍有效，tail capacity/repeat配置保持。
4. **非空与无delay兼容**：已有当前项仍只使用queued字段，initial字段保持false/0；严格近端激活、无repeat time3回退、start-after空层play和无delay立即active保持。非法层/keytime/transition_time完整state原子拒绝。

至少执行并恢复以下定向变异，保存diff、原始断言/CTest状态、RED/PASS目标和四文件hash：

1. 空层仍拒绝或首项没有立即active。
2. 漏initial seek或把normalized keytime直接当秒。
3. 每帧重复seek，或dt=0伪造pre-key事件/key后事件遗漏。
4. 缺失/零duration未消费pending，污染后续clip。
5. play/stop/crossfade/locomotion漏清initial状态。
6. 非空keytime/start-after/无delay被改变，或ADDITIVE首项未走neutral-seed。

提前返回处使用临时不中断探针；天然不敏感项单列PASS，不把编译错误、错误fixture、陈旧binary或任意失败计为证据。fresh implementer与独立reviewer分责，Critical/Important先补RED再修复。

## 8. 文档、门禁与开放边界

交付后新增 `CRY-ANIM-INITIAL-KEYTIME-001`，目标第 **106** 个delivered，14 open、32 kept、9 documents不变。同步八份当前文档、规格和 `test_status_ledger.py`。合同-only RED只能缺新行，anchor必须由本切片生产提交首次引入并当前稳定，日期历史不改写。

完整门禁包括focused、默认全部目标、未过滤普通CTest、独立fuzz、ASan+UBSan+显式LSan、TSan、七项合同、最终HEAD archive/clean、独立逐任务与whole-branch审查、master集成复验、普通推送及实际远端收据。注册预期704、fuzz预期37，只写实际输出；skip/cancelled/pending/not triggered不算PASS，WARP/Proton/lavapipe不算物理GPU。

仍开放：tail/通用flags、idle/move、deferred queue、自动flags默认策略、动态Cry参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity。QNX暂停且不读取连接信息或凭据，长期goal不因此complete。

## 9. 决策记录

本次在自动权限下选择独立initial seek状态，而非复用queued标志或新增play API；没有额外请求交互，也不把此记录写成用户对具体字段或测试的另行批准。后续计划、实现与审查以本规格为唯一范围。


## 10. 交付记录（2026-12-31）

Task 1 `11e80d363091a532babf90c3d9a825330d9aa83d` 已交付 `CRY-ANIM-INITIAL-KEYTIME-001`：空层首项立即active，`has_queued_clip=false`，queue_count/active_count均为1；独立initial状态与queued后继、delay/transition计数隔离，非空keytime、start-after与无delay旧路径保持。首次evaluate只做一次 `keytime*当前正duration` 物化并清pending/value；物化后的 `prev_time` 保证dt=0不伪造pre-key事件，正dt只发实际跨过的key后事件。缺失clip或duration<=0在time=0消费pending，后续有效clip不受旧seek污染；ADDITIVE首项沿用neutral-seed，手算输出8和8.25。play/fade-in/普通提升、stop、instant crossfade、gradual fade_done、跨层旧fade提交及locomotion两层均清initial，未提交fade仍可物化，tail capacity/repeat配置保持。公开定长布局变化要求整体重编译，最终构建覆盖core_app与 `test_public_api_cpp20`，`g_clips[9]`不变。

Task 2完成六类 **20** 个有效变异轮，按类 **2/2/3/2/7/4**；每轮build成功、命名animation RED/exit 1、三项CTest exit 8，locomotion **10/10**与AIM **5/5**及其CTest保持PASS，逐轮保存diff、原始输出/状态、RED/PASS目标和四文件SHA-256恢复。一个影响普通no-delay的宽泛inactive探针导致locomotion失败，保留为排除项且不计有效轮。恢复后直接animation **211/211**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，四个受保护文件与Task 1一致；证据在 `build-animation-initial-keytime/task2-mutations/`。

稳定anchor `if (L->initial_keytime_pending) {` 仅由Task 1首次引入。只加入tuple后的合同-only RED实际exit 1，唯一finding为缺第106行，输出 **105 delivered + 14 open + 32 kept + 9 documents + 1 finding**；同步八份当前文档与本规格后树半 **106 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **106 rows + 0 findings**。当前证据仅为source-derived + unit/CTest，Task 3完整门禁、动态Cry参考差分与远端验收未执行。**空层首项seek已交付；tail链start-after/keytime与通用逐动画flags仍开放**。idle/move、deferred queue、自动flags默认策略、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放；Snowflake与QNX边界未改，长期goal不complete。


## 11. Task 3 本地验证与 whole-branch 审查（2026-12-31）

Clang **23.1.6**。ASan+UBSan配置/五目标fresh构建 **7/22秒**，显式LSan focused **5/5 PASS（CTest 0.11秒，wrapper 0秒）**，直接animation **211/211**、locomotion **10/10**、AIM **5/5**（各wrapper 0秒，一秒分辨率），无sanitizer诊断且未关闭LSan。TSan配置/三目标fresh构建 **5/1秒**，focused **3/3 PASS（CTest 0.07秒，wrapper 0秒）**，无TSan诊断。

默认all在既有构建目录增量构建 **81秒**，有实际compile/link。普通未过滤CTest **704 = 700 PASS + 4 SKIP + 0 FAIL（CTest 727.47秒，wrapper 728秒）**；四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计PASS。独立fuzz配置/fresh目标构建 **4/29秒**，fuzz **37/37 PASS（CTest 7.37秒，wrapper 8秒）**；七项合同 **7/7 PASS（CTest 203.25秒，wrapper 203秒）**。

原始日志及同名 `.status` 保存在 `build-initial-keytime-task3-logs/`：`03-asan-ctest.log`、`04-asan-direct-animation.log`、`04-asan-direct-locomotion.log`、`04-asan-direct-aim.log`、`08-tsan-ctest.log`、`09-default-all-build.log`、`10-default-unfiltered-ctest.log`、`13-fuzz-ctest.log`、`14-contracts-ctest.log`，以及全部configure/build、工具链和最终状态证据。

whole-branch reviewer `agent-1222` 返回 **Ready to merge: Yes**，无Critical/Important。warning-attribution Minor的追加addendum经独立复审为 **ADDRESSED**：准确结果为默认all **17** 次、独立fuzz **1** 次既有vendored-Lua `tmpnam` linker warning；localized `警告：` marker导致早先ASCII-only搜索漏报。来源均为 `liblua.a(onelua.c.o)` 的 `os_tmpname` / `engine/external/lua/loslib.c:174`，`build-animation-initial-keytime/baseline-build.log:620-621` 证明其先于本分支。Lua及无关构建文件未修改，不恢复先前无警告措辞。

archive/clean、master集成、普通推送、实际远端收据和最终Task 3独立审查待执行。tail/通用flags、idle/move、deferred queue、动态参考差分、物理GPU/硬件、QNX、`#326` 和完整parity保持开放，Snowflake pin不变，长期goal不complete。


## 12. archive/clean、集成、推送与有界远端收据（2026-12-31）

validation HEAD为 `adf024b2aec4e11778cc5a1c2b756b1c2bed4c96`。无 `.git` archive configure/build identity为 `adf024b2aec4`，耗时 **4/15秒**，compat/config注册 **Total Tests: 0，不记PASS**。独立 `--no-hardlinks` clean clone与feature完整SHA一致，nested-`r` identity相同，configure/build **6/15秒**，compat/config **2/2 PASS（CTest 182.82秒，wrapper 183秒）**。`build-initial-keytime-task3-logs/19-step4-preflight` 至 `29-step4-cleanup` 保存原始日志和退出状态；保存证据后仅删除预先证明不存在、由本任务创建的三个固定临时目录。

master从 `6149cd11aa89777a39dcb1085e065cb7a2e136d7` fast-forward到 `adf024b2aec4e11778cc5a1c2b756b1c2bed4c96`，指定五目标构建 **4秒**，focused+七项合同 **12/12 PASS（CTest 213.68秒，wrapper 214秒）**，直接animation **211/211**、locomotion **10/10**、AIM **5/5**。普通 `git push origin master` 更新 `6149cd11..adf024b2`，`ls-remote`与本地完整SHA一致；未rebase或强推。原始日志为同目录 `30-step5-fetch` 至 `39-step5-ls-remote` 对应 `.log/.status`。

2026-12-31T23:50:50+08:00有界快照不启动watch：主CI run **52993692993** 对首次推送SHA为 **queued / conclusion NONE**，28 jobs为 **6 completed + 15 in_progress + 7 queued**，conclusion为 **3 success + 3 skipped + 22 NONE/非终态**，不称全绿。独立Windows run **52993692926**、job **164082379667** 为 **in_progress / NONE**；14个登记steps为 **6 completed + 1 in_progress + 7 pending**，Build执行中，headless/contracts、两个WARP步骤、Agility、artifact及Real GPU placeholder均pending，不记PASS。原始JSON为 `40-step6-integration-run-list.json.log`、`41-step6-main-jobs.json.log`、`42-step6-windows-jobs.json.log`，汇总为 `45-step6-receipt-summary.log`。

Snowflake job **164082381522** queued且零steps，**NOT RUN**。独立Proton对本SHA查询 `[]`，**NOT TRIGGERED / NOT RUN**；主CI Proton reference **164082382931** 零步骤skipped。QUIC查询 `[]`，**NOT TRIGGERED / NOT RUN**。主CI Windows D3D12 runtime **164082383197** 和Steam Deck **164082383991** 零步骤skipped；unavailable-receipt **164082381541** 只记录UNAVAILABLE boundary；native Metal **164082381543** queued，iOS Metal **164082381635** 仅compile-only且仍in_progress；lavapipe benchmark **164082757167** queued、lavapipe Clang **164082757181** in_progress且属软件渲染。WARP/Proton/lavapipe、placeholder、pending、skipped和UNAVAILABLE不冒充物理真实GPU验收。原始查询 `43-step6-proton-list.json.log`、`44-step6-quic-list.json.log` 及对应status均保留。

本纯收据提交自身CI不循环追加。tail/通用flags、idle/move、deferred queue、动态参考差分、物理GPU/硬件、QNX、`#326` 和完整parity继续开放，Snowflake pin不变，长期goal不complete；最终Task 3独立审查及worktree/branch/SDD清理由controller执行。
