# Animation 八项活动 Additive Transition 设计

日期：2026-12-31
状态：设计已收敛，按既定增量路线进入 TDD 计划；实施与交付状态由后续实测更新。
基线：`e2a96218912bf8ffbeb015712c8ff32f6237985d`。

## 1. 目标与参考证据

本切片只把同一 additive 层的活动上限从七项扩到八项：第八项使用既有 `queued_tail[5]`，第九项继续原子拒绝。既有 override 二至八项、两至七项 additive、普通 FIFO、additive_weight、multilayer 和 layer_blend 行为保持。这里只关闭 additive 活动数量上限，不声称完整 CryAnimation/CryENGINE parity。

参考仍为 CryENGINE v3.1.2 Build 1742：

- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立 priority 及 trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放先前项，再分别 shaping 和归一化。
- `CommandBuffer_Create.cpp:82-96,114-116,176-192` additive weight 与层输出组合。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0 标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。
- 既有 R305 及二至七项 additive 交付：所有 additive 项的未寻址骨骼必须使用 additive-neutral pose，而非 running output。

隔离树已实测基线：focused **5/5（0.04秒）**、animation **180/180**、locomotion **10/10**、AIM **5/5**，CTest 注册 **704**。Snowflake 固定 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。

## 2. 方案比较

1. **采用：第八项写入既有 tail 5，全部使用 additive-neutral seed。** 复用八项 priority/shaping、时间事件、尾项元数据和 8→7→6→5→4→3→2→1 提升；override 路径不改。
2. 新建 additive 专用队列/API。会重复现有生命周期并改变公开接口，不采用。
3. 在第八项顺带改写共享 shaping 或补齐其他 CryAnimation 能力。会扩大回归面并混淆本切片验收，不采用。

## 3. 激活、OOM 与第九项拒绝

已有第七项且 `queued_tail_count==5` 时允许第八项 additive：

- 激活 guard 改为仅当 additive 且 `queued_tail_count>5u` 时拒绝；既有 OVERRIDE-only 守卫额外接受 `mode==ADDITIVE && queued_tail_count<=5u`。override 原三至八项逻辑不变。
- 第八项复用 `grow_queued_tail` 后写 tail 5，包含 `clip_index/speed/looping/time/transition_priority/transition_weight/transition_time/transition_active`；初始 time/priority/weight 为0，active=true。
- 正常 capacity8 时第八项不触发 realloc，pointer/capacity不变。强制 `capacity=count=5` 的扩容 OOM 必须保持完整 state、旧 pointer/capacity/count、内联字段和五份旧 tail 深字节，恢复后可成功并按既有策略从 capacity5 增长到 capacity10。
- 第九项 additive 在分配前原子拒绝，使用六份旧 tail 的深快照、完整 state 和 realloc 调用数验证；普通 FIFO 冲突规则不变。override 第八项仍成功，override 第九项继续按现有上限原子拒绝。
- `anim_layer_set_mode` 在已有活动 transition 时只允许保持原 mode；公开 API、结构布局和动态 tail 所有权不变。

第八项成功后 active_count=8、tail_count=6；第九项拒绝后仍保持该状态。所有 realloc 计数局部变量使用钩子真实返回类型 `usize`，不得隐式缩窄。

## 4. Priority、独立时间与 8→7→6→5→4→3→2→1

第二至第八项 priority 分别为 p1、p2、p3、p4、p5、p6、p7，各自按自己的 trans time 和 `fabs(dt)` 推进并 clamp [0,1]；负 time 默认1秒，0使用0.0001下限。

八项 raw 继续使用现有 double shaping 路径：

```text
raw0 = (1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7)
raw1 = p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7)
raw2 = p2(1-p3)(1-p4)(1-p5)(1-p6)(1-p7)
raw3 = p3(1-p4)(1-p5)(1-p6)(1-p7)
raw4 = p4(1-p5)(1-p6)(1-p7)
raw5 = p5(1-p6)(1-p7)
raw6 = p6(1-p7)
raw7 = p7
```

分别 shaping 后归一化并写回 f32 权重。p1=p2=p3=p4=p5=p6=p7=.5 时 raw 为1/128、1/128、1/64、1/32、1/16、1/8、1/4、1/2（含当前项），weights 为 **107890705/1089135283628、107890705/1089135283628、438356945/1089135283628、1809019825/1089135283628、7700341025/1089135283628、34805541433/1089135283628、174027707165/1089135283628、870138535825/1089135283628**，与既有 OVERRIDE 八项回归一致。只有有效第八项进入八分支；没有第八项仍走七项路径，不提前 advance p7。不得把该八项路径改成低阶 f32 分支。

八项分别按自己的 clip/duration/speed/loop 推进 time 和触发事件，完成帧先采样再只提升一次。8→7 时第三项进入内联、第四至第八项左移；随后7→6、6→5、5→4、4→3、3→2和2→1保留 time/speed/loop/priority/weight/trans_time 和旧 inactive/layer_blend/layer_blend_time。override 字段处理不变。

主手算场景：

- 基层bone0位置6、scale2、identity；旧 delta 位置2/scale1/identity，第二项6/scale3/90°Z。
- 第三项 duration=.0625、speed=.125、非loop，在 time=.0625 采样位置12.5/scale5/180°Z，事件 `additive_third_mid@0.05`。
- 第四项 duration=.03125、speed=.0625、非loop，在 time=.03125 采样位置20/scale7/45°Z，事件 `additive_fourth_mid@0.02`。
- 第五项 duration=.015625、speed=.03125、非loop，在 time=.015625 采样位置27.5/scale9/135°Z，事件 `additive_fifth_mid@0.01`。
- 第六项 duration=.0078125、speed=.015625、非loop，在 time=.0078125 采样位置35/scale11/60°Z，事件 `additive_sixth_mid@0.005`。
- 第七项 duration=.00390625、speed=.0078125、非loop，在 time=.00390625 采样位置42.5/scale13/30°Z，事件 `additive_seventh_mid@0.002`。
- 第八项 duration=.001953125、speed=.00390625、非loop，在 time=.001953125 采样位置50/scale15/15°Z，事件 `additive_eighth_mid@0.001`。
- `additive_weight=.25`、`layer_blend=1`，第一次 dt=.5 后第二项time=.25，第三项time=.0625，第四项time=.03125，第五项time=.015625，第六项time=.0078125，第七项time=.00390625，第八项time=.001953125；第三至第八项事件依次各触发一次，active_count=8。

独立推导结果：

- 位置 **157029654930259/8713082269024 = 18.022285349987**，scale **2381161824089/272283820907 = 8.745146208677**。
- 八项 delta 旋转 raw z/w 为 **0.1710047677/0.9817714957**，归一化 delta 为 **0.1715962585/0.9851673584**。
- 再经 additive_weight=.25 的 identity-to-delta nlerp 后，公开输出 z/w 为 **0.0430188721/0.9990742598**；不得混用门控前 delta 或角度线性 slerp。
- 第二次 dt=.5 后只8→7，随后六次独立 dt=0 依次7→6、6→5、5→4、4→3、3→2、2→1。第八项time `.001953125`、speed `.00390625`、非loop及priority/weight/trans_time保留。
- 最终 active_count=1，位置 **37/2 = 18.5**、scale **9**，公开 rotation z/w 为 **0.0326840182/0.9994657348**。

bone1使用位置6、scale2、90°Z基层姿态，而八个 additive clip 均只写bone0；输出必须保持该非identity姿态，直接区分 additive-neutral seed 与错误的 state-local seed。事件捕获容量为8，主场景六个事件均有独立名称和顺序。

## 5. 缺失 clip 与层权重

当前、第二、第三、第四、第五、第六、第七和第八项均从 additive-neutral pose 开始：位置0、identity旋转、scale1。任一 clip 缺失都使用 neutral pose 并参与 weight；NULL clip 不得阻断 time 推进或其他项的事件。缺失项本身不虚构 clip event。

主场景继续以 .25 有效层 weight 计算：

1. 第八项99缺失：位置 **70015801347759/8713082269024**、scale **3433677545581/1089135283628**。
2. 第七项99缺失：位置 **71118649910617/4356541134512**、scale **605748646669/77795377402**。
3. 第六项99缺失：位置 **154593267029949/8713082269024**、scale **9350619589191/1089135283628**。
4. 第五项99缺失：位置 **39151534043471/2178270567256**、scale **339065926152/38897688701**。
5. 第四项99缺失：位置 **22422470591037/1244726038432**、scale **9519220236881/1089135283628**。
6. 第三项99缺失：位置 **11215621143331/622363019216**、scale **680269327319/77795377402**。
7. 第二项99缺失：位置 **157028360241799/8713082269024**、scale **9524539405651/1089135283628**。
8. 当前项99缺失：位置 **157029223367439/8713082269024**、scale **2381161824089/272283820907**。
9. 八种场景均要求第八项time独立推进；当前、第二、第三、第四、第五、第六或第七项缺失时第八项event继续，第八项缺失时明确断言没有第八项event。

`additive_weight` 和 `layer_blend` 必须在 delta 已混合后相乘，不能在 seed 前混入 running output。例：additive_weight=.5、layer_blend=.25，总有效 weight=.125，主场景输出位置 **209308148544403/17426164538048 = 12.011142674993**、scale **2925729465903/544567641814 = 5.372573104339**。层0 `disable_multilayer` 继续屏蔽 additive 层输出，基层不变。

## 6. zero-weight、no-pose、loop 与清理

- layer weight=0时只跳过可见采样，八项time/priority/event和完成判断继续。
- 预淡出 no-pose 时旧time冻结，第二至第八项time/priority/event继续；inactive/layer_blend0保持，8→7→6→5→4→3→2→1不复活。
- 第八项loop/reverse-wrap、完整周期事件和active_count=8独立验证。
- 零/负transition time与反向dt下，当前项time/transition_weight及queued/tail的time/transition_priority/transition_weight/transition_time均有限，每次求值最多提升一次。`AnimationLayer`不新增当前项priority或trans_time字段。
- 普通顺序FIFO、no-pose、locomotion清理和旧additive/crossfade未寻址骨骼回归保持。

## 7. TDD 设计

先修改现有 `test_animation`，在第八项 additive 仍被拒绝时取得 RED，再实现最小路径。新增 CTest 注册为0，新增七个现有 `test_animation` 可执行体内的用例；若无其他变化，animation预期 **187/187**，最终只记录真实输出。

七类正式用例：

1. **激活、正常capacity复用、强制扩容OOM与第九项拒绝**：第八项成功且active_count=8，OOM完整原子，第九项和普通FIFO拒绝；override第八项仍成功而第九项继续拒绝。
2. **157029654930259/8713082269024、2381161824089/272283820907手算、独立time/TRS/event与提升**：验证weights、位置/scale/nlerp、第八项time/event和8→7→6→5→4→3→2→1元数据。
3. **当前/第二/第三/第四/第五/第六/第七/第八项缺失使用neutral seed**：分别锁定157029223367439/8713082269024、157028360241799/8713082269024、11215621143331/622363019216、22422470591037/1244726038432、39151534043471/2178270567256、154593267029949/8713082269024、71118649910617/4356541134512、70015801347759/8713082269024及对应scale，验证第八项time/event不被NULL clip阻断。
4. **zero-weight和预淡出**：不可见时八项继续，no-pose不提前提升、不复活，提升保留淡出状态。
5. **第八项loop/reverse-wrap和完整周期**：第八项事件正反向绕回、完整周期和active_count保持8。
6. **additive_weight/layer_blend与multilayer**：总weight=.125时输出209308148544403/17426164538048和2925729465903/544567641814，层0禁用multilayer后 additive 输出消失且基层不变。
7. **零/负transition time与反向dt**：负duration默认1秒，零duration下限，所有实际存在的current/queued/tail time、priority、weight字段有限且每次求值最多提升一次。

原第八项 additive 激活拒绝断言迁移为第九项拒绝，保留旧七项 additive、override 激活与所有既有回归。至少实际执行并恢复以下十三类变异：

1. 保留第八项 additive 激活拒绝。
2. 第八项错误从 `state->local_*` seed；非identity bone1必须取得旋转RED，position/scale同步验证，缺失clip neutral position/scale必须另行独立取得RED并保留missing-position敏感性要求，不敏感公开旋转单列PASS不变量。
3. 八项不归一化或漏乘 `1-p7`。
4. 第八项 time 不推进。
5. 漏第八项事件。
6. 一帧连续提升两项或 p1<1 提前提升；中间各阶段active_count/current clip必须RED，最终收敛到第八项单独活动时active_count=1、当前clip=8显式记录为PASS不变量，不要求无区分度的终态RED。
7. 提升或左移丢第八项 time/speed/loop/priority/weight/trans_time，同时验证override清零不变。
8. 第八项 clip 缺失时跳过 neutral seed/weight；transition-drop变异必须使缺失第八项scale **3433677545581/1089135283628** 及第八项time RED。缺失neutral position **70015801347759/8713082269024** 的additive-neutral位置贡献为零，是该变异明确的PASS不变量，不得冒充transition-drop RED；其missing-position敏感性仍由第2类的独立state-local-seed变异取得RED。弱变异的不敏感PASS不冒充RED。
9. no-pose 第八项停止或复活。
10. 接受第九项 additive；完整state/count/deep-tail必须RED，pointer/capacity等天然不敏感字段单列PASS不变量，强制扩容时以realloc调用和capacity补证。
11. 第八项扩容 OOM 预提交状态；完整state和独立count/retry子变异取得RED，未触及字段不要求在同一变异中失败。
12. additive_weight/layer_blend顺序或 multilayer gate 错用。
13. 零duration产生NaN/Inf或反向dt未使用 `fabs(dt)`。

每次只改一个概念性缺陷，先取得目标RED再精确恢复；早期断言短路时增加不中断探针。对当前变异数学或实现上不敏感的断言明确记录为PASS不变量，不能计入RED，也不得为追求全字段失败引入无效setup或危险探针。逐轮日志保留到独立审查完成，无效探针不计证据。

验证器必须显式声明预期的十三类与每轮唯一名称，按实际集合计算类数和轮数；缺失、重复或未知round均失败。排除探针使用独立名称清单，不能拿硬编码的13或任意round总数代替证据审查。每轮还要求精确CTest状态8、manifest对应的animation计数、locomotion/AIM PASS、精确两文件hash集合、非空且类型正确的RED/PASS目标列表、原始退出状态与status.json一致以及PASS-control恢复/hash一致性，并为这些条件编写负向自测。

## 8. 合同、文档与开放边界

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。普通注册704、fuzz37，新增注册0；实际结果不预写。

同步八份当前文档及 `test_status_ledger.py`，新增第 **102** 个 delivered“Cry兼容八项活动additive transition”，parity ID 为 `CRY-ANIM-EIGHT-ACTIVE-ADDITIVE-001`，只写 source-derived + unit/CTest。14 open、32 kept和9个合同文档不变。

新交付行使用生产提交首次引入的 `engine/src/animation/animation.c` 中 `fill_bind_pose(eighth_pos, eighth_rot, eighth_scl, bc);` 作为当前源锚点，避免后续修改激活上限时失效。既有两至七项 additive 行继续使用当前稳定anchor，不再修改激活上限相关历史字面量。合同-only RED必须只有缺失第102行，不得修改验证器或借用历史提交。

仍开放：复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。网络与 Snowflake pin 不修改，QNX 暂停且不读取连接凭据，长期 goal 不因此 complete。


## 9. 本地实施验证与审查记录（2026-12-31）

本切片已完成本地Phase A及所指派审查修正：ASan+UBSan+显式LSan **5/5**、TSan **3/3**、直接animation/locomotion/AIM **187/10/5**；默认all成功，普通CTest **704 = 700 PASS + 4 SKIP + 0 FAIL**，fuzz **37/37**、七项合同 **7/7**。whole-branch初审为 **With fixes**；测试fixture容量提交 `9f17d121b2a97fc49f5d35f0aca690bd1ff2e606` 与证据再生成提交 `f24b32898c0125ca66b7954396881914ae609e54` 均经scoped review接受，最终无Critical/Important。

原始证据历史保留在 `build-animation-eight-active-additive/task2-mutations-pre-capacity-fix/`，并保留其 **19 stale-hash findings** RED。修正基线的两文件SHA-256为 `e6832339bf876eb8580a25ec6f174289f28924e2ea16e25be2406d28e8b8a751`（`animation.c`）和 `0f3ac306e1d4531e58795c5fb9d94df828dd9a18a05d07d8e47ce2c705b30530`（`test_animation.c`）。全部19轮已在该基线重新执行，hardened validator实测 **13 classes + 19 rounds + 9 exclusions + 0 findings**，34项测试全部通过。class 12的PASS仅限bone1 position/scale；c04只保留setup-failure而非虚构restoration record；class 8要求scale/time RED、missing-position为PASS并继续由class 2独立举证。

既有第三方Lua `tmpnam` linker warning清单为默认all **17行**、fuzz **1行**。本节只记录已执行的本地与独立审查证据；archive/clean、main集成、普通推送和实际远端收据按后续实测追加，不据此关闭复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、物理真实GPU、多平台实体机、QNX、`#326` 或完整CryAnimation/CryENGINE parity。


## 10. 实施、集成与远端收据状态（2026-12-31）

状态：**已实施、独立审查并普通推送**。功能/validation HEAD为 `d113dae0ba7c8caf0f74c409b2b4ef09fa15fe63`；最终ordinary merge/production HEAD为 `eac9ddc919ef761e91f7e7eab521a19631525e66`，同时保留 `5dbae8063a77156efaec5100d7f4e0881e889a88` 的独立Aggregate修复。archive注册 **0未计PASS**，clean nested-`r` **2/2**；merged-main focused+七项合同 **12/12**、直接 **188/10/5**，普通推送后 `ls-remote`一致。

当前H1权威快照不代表terminal结果：2026-12-31T13:30:01+08:00一次性 `gh run view` 记录run `52906597318` 对production merge SHA `eac9ddc919ef761e91f7e7eab521a19631525e66` 为 **in_progress / conclusion NONE**，不是PASS或FAIL；28 jobs为 **21 success + 3 skipped + 4 in_progress + 0 failed + 0 cancelled**。四个in-progress为Windows Clang ASan `163793778356`、Windows MinGW GCC `163793778749`、Windows MSVC `163793778803`、Linux GCC TSan `163794391845`。独立Windows `52906597253` 和独立Proton `52907239741` 均为 **completed/success**。Snowflake **UNAVAILABLE / NOT RUN**，QUIC **NOT TRIGGERED / NOT RUN**，physical real-GPU acceptance保持开放；WARP/Proton/lavapipe不记物理真机PASS。原始JSON为 `build-a8additive-task3-logs/steps-4-6/47-current-h1-snapshot.log`，bounded watch timeout不是产品结果，本收据提交自身CI不循环等待或追加；复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、物理真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity保持开放。
