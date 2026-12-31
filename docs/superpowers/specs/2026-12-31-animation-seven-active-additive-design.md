# Animation 七项活动 Additive Transition 设计

日期：2026-12-31
状态：已实施、独立whole-branch审查通过并普通推送；最终集成与实际远端收据见第10节。
基线：`2c1a67bc9c7e8c8eb702a97c5857fc711bd653ae`。

## 1. 目标与参考证据

本切片只把同一 additive 层的活动上限从六项扩到七项：第七项使用既有 `queued_tail[4]`，第八项继续原子拒绝。既有 override 二至八项、两至六项 additive、普通 FIFO、additive_weight、multilayer 和 layer_blend 行为保持。八项 additive 不在本切片内。

参考仍为 CryENGINE v3.1.2 Build 1742：

- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立 priority 及 trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放先前项，再分别 shaping 和归一化。
- `CommandBuffer_Create.cpp:82-96,114-116,176-192` additive weight 与层输出组合。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0 标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。
- 既有 R305 及二至六项 additive 交付：所有 additive 项的未寻址骨骼必须使用 additive-neutral pose，而非 running output。

隔离树已实测基线：focused **5/5（0.04秒）**、animation **173/173**、locomotion **10/10**、AIM **5/5**，CTest 注册 **704**。Snowflake 固定 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。

## 2. 方案比较

1. **采用：第七项写入既有 tail 4，全部使用 additive-neutral seed。** 复用七项 priority/shaping、时间事件、尾项元数据和 7→6→5→4→3→2→1 提升；override 路径不改。
2. 直接泛化到八项 additive。会同时改变全部 tail 路径、缺失 clip 语义和验收范围，不采用。
3. 新建 additive 专用队列/API。会重复现有生命周期并改变公开接口，不采用。

## 3. 激活、OOM 与第八项拒绝

已有第六项且 `queued_tail_count==4` 时允许第七项 additive：

- 激活 guard 改为仅当 additive 且 `queued_tail_count>4u` 时拒绝；既有 OVERRIDE-only 守卫额外接受 `mode==ADDITIVE && queued_tail_count<=4u`。override 原三至八项逻辑不变。
- 第七项复用 `grow_queued_tail` 后写 tail 4，包含 `clip_index/speed/looping/time/transition_priority/transition_weight/transition_time/transition_active`；初始 time/priority/weight 为0，active=true。
- 正常 `capacity=count=4` 时第七项触发一次 realloc，容量增长到8，pointer允许变化，四份旧 tail 深字节必须保留。强制 `capacity=count` 的扩容 OOM 必须保持完整 state、旧 pointer/capacity/count、内联字段和四份旧 tail 深字节，恢复后可成功并增长容量。
- 第八项 additive 在分配前原子拒绝，即使 capacity 已满也不得调用 realloc；使用五份旧 tail 的深快照、完整 state 和 realloc 调用数验证。普通 FIFO 冲突规则不变，override 第八项仍成功。
- `anim_layer_set_mode` 在已有活动 transition 时只允许保持原 mode；公开 API、结构布局和动态 tail 所有权不变。

第七项成功后 active_count=7、tail_count=5；第八项拒绝后仍保持该状态。所有 realloc 计数局部变量使用钩子真实返回类型 `usize`，不得发生 `usize` 到 `u32` 的隐式缩窄。

## 4. Priority、独立时间与 7→6→5→4→3→2→1

第二至第七项 priority 分别为 p1、p2、p3、p4、p5、p6，各自按自己的 trans time 和 `fabs(dt)` 推进并 clamp [0,1]；负 time 默认1秒，0使用0.0001下限。

七项 raw 继续使用现有 f32 路径：

```text
raw0 = (1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)
raw1 = p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)
raw2 = p2(1-p3)(1-p4)(1-p5)(1-p6)
raw3 = p3(1-p4)(1-p5)(1-p6)
raw4 = p4(1-p5)(1-p6)
raw5 = p5(1-p6)
raw6 = p6
```

分别 shaping 后归一化，写回当前、内联 queued、tail 0、tail 1、tail 2、tail 3和tail 4的 transition_weight。p1=p2=p3=p4=p5=p6=.5 时 raw 为1/64、1/64、1/32、1/16、1/8、1/4、1/2（含当前项），shaping/归一化 weights 为 **271765/675361351、271765/675361351、1121525/675361351、4773925/675361351、21578141/675361351、107890705/675361351、539453525/675361351**，与既有 OVERRIDE 七项回归一致。只有有效第七项进入七分支；没有第七项仍走六项路径，不提前 advance p6。

七项分别按自己的 clip/duration/speed/loop 推进 time 和触发事件，完成帧先采样再只提升一次。7→6 时第三项进入内联、第四至第七项左移；随后6→5、5→4、4→3、3→2和2→1保留 time/speed/loop/priority/weight/trans_time 和旧 inactive/layer_blend/layer_blend_time。override 字段处理不变。

主手算场景：

- 基层bone0位置6、scale2、identity；旧 delta 位置2/scale1/identity，第二项6/scale3/90°Z。
- 第三项 duration=.0625、speed=.125、非loop，在 time=.0625 采样位置12.5/scale5/180°Z，事件 `additive_third_mid@0.05`。
- 第四项 duration=.03125、speed=.0625、非loop，在 time=.03125 采样位置20/scale7/45°Z，事件 `additive_fourth_mid@0.02`。
- 第五项 duration=.015625、speed=.03125、非loop，在 time=.015625 采样位置27.5/scale9/135°Z，事件 `additive_fifth_mid@0.01`。
- 第六项 duration=.0078125、speed=.015625、非loop，在 time=.0078125 采样位置35/scale11/60°Z，事件 `additive_sixth_mid@0.005`。
- 第七项 duration=.00390625、speed=.0078125、非loop，在 time=.00390625 采样位置42.5/scale13/30°Z，事件 `additive_seventh_mid@0.002`。
- `additive_weight=.25`、`layer_blend=1`，第一次 dt=.5 后第二项time=.25，第三项time=.0625，第四项time=.03125，第五项time=.015625，第六项time=.0078125，第七项time=.00390625；第三至第七项事件依次各触发一次，active_count=7。

独立推导结果：

- 位置 **87233384943/5402890808 = 16.145687196535**，scale **5230046531/675361351 = 7.744071411928**。
- 七项 delta 旋转 raw z/w 为 **0.3251682828/0.9342415736**，归一化 delta 为 **0.3287142277/0.9444294344**。
- 再经 additive_weight=.25 的 identity-to-delta nlerp 后，公开输出 z/w 为 **0.0830484342/0.9965455120**；不得混用门控前 delta 或角度线性 slerp。
- 第二次 dt=.5 后只7→6，随后五次独立 dt=0 依次6→5、5→4、4→3、3→2、2→1。第七项time `.00390625`、speed `.0078125`、非loop及priority/weight/trans_time保留。
- 最终 active_count=1，位置 **133/8 = 16.625**、scale **8**，公开 rotation z/w 为 **0.0651221584/0.9978772993**。

bone1使用位置6、scale2、90°Z基层姿态，而七个 additive clip 均只写bone0；输出必须保持该非identity姿态，直接区分 additive-neutral seed 与错误的 state-local seed。测试事件捕获容量从4扩到8，主场景五个事件均有独立名称和顺序，不得越界或丢事件。

## 5. 缺失 clip 与层权重

当前、第二、第三、第四、第五、第六和第七项均从 additive-neutral pose 开始：位置0、identity旋转、scale1。任一 clip 缺失都使用 neutral pose 并参与 weight；NULL clip 不得阻断 time 推进或其他项的事件。缺失项本身不虚构 clip event。

主场景继续以 .25 有效层 weight 计算：

1. 第七项99缺失：位置 **20689917659/2701445404**、scale **1993325381/675361351**。
2. 第六项99缺失：位置 **79681035593/5402890808**、scale **4690593006/675361351**。
3. 第五项99缺失：位置 **21511646797/1350722702**、scale **5143733967/675361351**。
4. 第四项99缺失：位置 **87042427943/5402890808**、scale **5215724756/675361351**。
5. 第三项99缺失：位置 **43602673409/2701445404**、scale **5227803481/675361351**。
6. 第二项99缺失：位置 **87230123763/5402890808**、scale **5229774766/675361351**。
7. 当前项99缺失：位置 **87232297883/5402890808**、scale **5230046531/675361351**。
8. 七种场景均要求第七项time独立推进；当前、第二、第三、第四、第五或第六项缺失时第七项event继续，第七项缺失时明确断言没有第七项event。

`additive_weight` 和 `layer_blend` 必须在 delta 已混合后相乘，不能在 seed 前混入 running output。例：additive_weight=.5、layer_blend=.25，总有效 weight=.125，主场景输出位置 **119650729791/10805781616 = 11.072843598267**、scale **6580769233/1350722702 = 4.872035705964**。层0 `disable_multilayer` 继续屏蔽 additive 层输出，基层不变。

## 6. zero-weight、no-pose、loop 与清理

- layer weight=0时只跳过可见采样，七项time/priority/event和完成判断继续。
- 预淡出 no-pose 时旧time冻结，第二至第七项time/priority/event继续；inactive/layer_blend0保持，7→6→5→4→3→2→1不复活。
- 第七项loop/reverse-wrap、完整周期事件和active_count=7独立验证。
- 零/负transition time与反向dt下，当前项time/transition_weight及queued/tail的time/transition_priority/transition_weight/transition_time均有限，每次求值最多提升一次。`AnimationLayer`不新增当前项priority或trans_time字段。
- 普通顺序FIFO、no-pose、locomotion清理和旧additive/crossfade未寻址骨骼回归保持。

## 7. TDD 设计

先修改现有 `test_animation`，在第七项 additive 仍被拒绝时取得 RED，再实现最小路径。新增 CTest 注册为0，新增七个现有 `test_animation` 可执行体内的用例；若无其他变化，animation预期 **180/180**，最终只记录真实输出。

七类正式用例：

1. **激活、正常扩容、强制扩容OOM与第八项拒绝**：第七项成功且active_count=7，正常4→8扩容保留旧tail，OOM完整原子，第八项在满capacity和普通FIFO冲突时均原子拒绝，override第八项仍成功。
2. **87233384943/5402890808、5230046531/675361351手算、独立time/TRS/event与提升**：验证weights、位置/scale/nlerp、第七项time/event和7→6→5→4→3→2→1元数据。
3. **当前/第二/第三/第四/第五/第六/第七项缺失使用neutral seed**：分别锁定87232297883/5402890808、87230123763/5402890808、43602673409/2701445404、87042427943/5402890808、21511646797/1350722702、79681035593/5402890808、20689917659/2701445404及对应scale，验证第七项time/event不被NULL clip阻断。
4. **zero-weight和预淡出**：不可见时七项继续，no-pose不提前提升、不复活，提升保留淡出状态。
5. **第七项loop/reverse-wrap和完整周期**：第七项事件正反向绕回、完整周期和active_count保持7。
6. **additive_weight/layer_blend与multilayer**：总weight=.125时输出119650729791/10805781616和6580769233/1350722702，层0禁用multilayer后 additive 输出消失且基层不变。
7. **零/负transition time与反向dt**：负duration默认1秒，零duration下限，所有实际存在的current/queued/tail time、priority、weight字段有限且每次求值最多提升一次。

原第七项 additive 激活拒绝断言迁移为第八项拒绝，保留旧六项 additive、override 激活与所有既有回归。至少实际执行并恢复以下十三类变异：

1. 保留第七项 additive 激活拒绝。
2. 第七项错误从 `state->local_*` seed；非identity bone1必须取得旋转RED，position/scale同步验证。同一变异在第七项clip缺失时还必须取得neutral position/scale RED；全通道值和identity旋转等不敏感字段单列PASS不变量。
3. 七项不归一化或漏乘 `1-p6`。
4. 第七项 time 不推进。
5. 漏第七项事件。
6. 一帧连续提升两项或 p1<1 提前提升；中间各阶段active_count/current clip必须RED，最终收敛到第七项单独活动时active_count=1、当前clip=7显式记录为PASS不变量，不要求无区分度的终态RED。
7. 提升或左移丢第七项 time/speed/loop/priority/weight/trans_time，同时验证override清零不变。
8. 第七项 clip 缺失时跳过 neutral seed/weight；使用能使position/scale/time区分的transition-drop变异，弱变异的不敏感PASS不冒充RED。单独命名的position-only PASS exclusion保持；zero-weight-only试跑必须如实记录position PASS、scale RED（`diff=0.399382`）和seventh_time RED，不得称为position/scale-insensitive，且不另计有效轮。
9. no-pose 第七项停止或复活。
10. 接受第八项 additive；完整state/count/deep-tail必须RED，pointer/capacity等天然不敏感字段单列PASS不变量，强制扩容时以realloc调用和capacity补证。
11. 第七项扩容 OOM 预提交状态；完整state和独立count/retry子变异取得RED，未触及字段不要求在同一变异中失败。
12. additive_weight/layer_blend顺序或 multilayer gate 错用。
13. 零duration产生NaN/Inf或反向dt未使用 `fabs(dt)`。

每次只改一个概念性缺陷，先取得目标RED再精确恢复；早期断言短路时增加不中断探针。对当前变异数学或实现上不敏感的断言明确记录为PASS不变量，不能计入RED，也不得为追求全字段失败引入无效setup或危险探针。逐轮日志保留到独立审查完成，无效探针不计证据。

验证器必须显式声明预期的十三类与每轮唯一名称，按实际集合计算类数和轮数；缺失、重复或未知round均失败。排除探针使用独立名称清单，不能拿硬编码的13或任意round总数代替证据审查。每轮还要求精确CTest状态8、manifest对应的animation计数、locomotion/AIM PASS、精确两文件hash集合以及PASS-control恢复/hash一致性，并为这些条件编写负向自测。每个RED round的 `target_patterns` 必须是非空list且每项为非空string，每个PASS invariant的 `patterns` 同样有效；每份build/direct/CTest/PASS-control原始日志必须恰好含一个 `EXIT_STATUS` 并与对应status.json字段一致。空/错误类型list、空字符串、缺失/重复raw status及raw/status mismatch必须有负向自测。

## 8. 合同、文档与开放边界

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。普通注册704、fuzz37，新增注册0；实际结果不预写。

同步八份当前文档及 `test_status_ledger.py`，新增第 **101** 个 delivered“Cry兼容七项活动additive transition”，parity ID 为 `CRY-ANIM-SEVEN-ACTIVE-ADDITIVE-001`，只写 source-derived + unit/CTest。14 open、32 kept和9个合同文档不变。

新交付行使用生产提交首次引入的 `engine/src/animation/animation.c` 中 `fill_bind_pose(seventh_pos, seventh_rot, seventh_scl, bc);` 作为当前源锚点，避免下一切片修改激活上限时失效。既有两至六项 additive 行继续使用当前稳定anchor，不再修改激活上限相关历史字面量。合同-only RED必须只有缺失第101行，不得修改验证器或借用历史提交。

仍开放：八项 additive 活动、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。网络与 Snowflake pin 不修改，QNX 暂停且不读取连接凭据，长期 goal 不因此 complete。


## 9. 实施、独立审查与本地验证收据

实际Phase A在 `2e917cbed8b0ae3452c68853c68770fddde19317` 完成：Clang **23.1.6**，ASan+UBSan+显式LSan **5/5**、TSan **3/3**，直接animation/locomotion/AIM **180/180、10/10、5/5**，无sanitizer诊断；默认all构建成功，完整 **704 = 700 PASS + 4 SKIP + 0 FAIL**，fuzz **37/37**，七项合同 **7/7**。精确配置、构建和测试耗时见 `.superpowers/sdd/2026-12-31-animation-seven-active-additive/task-3-report.md` 与 `build-a7additive-task3-logs/phase-a/`。

独立whole-branch审查在同一HEAD给出 **Ready to merge Yes**、无Critical/Important。非阻塞建议已落地：zero-weight-only如实记录position PASS、scale RED（`diff=0.399382`）和seventh_time RED，position-only PASS exclusion及有效transition-drop RED轮保持；强化验证器实测 **13 classes + 23 rounds + 1 exclusion + 8 PASS-invariant groups、0 findings**，新12项自测先RED，最终 **36个负向自测PASS**，24个条目的240份原始exit status均与status.json一致。既有Lua `tmpnam` warning为默认all **17行**、fuzz **1行**；新增compiler诊断 **0**、sanitizer诊断 **0**。

本节只记录已执行的本地与审查证据。精确validation HEAD、archive/clean、主工作树集成、普通推送及远端run/job/step状态由后续实测追加；§8全部开放边界继续保持。


## 10. 最终集成与远端收据

最终生产SHA为 `ea2c5654ef701f2a18618286c3d2fd9233b5952b`；独立whole-branch审查 `2e917cbed8b0ae3452c68853c68770fddde19317` 为 **Ready to merge Yes**、无Critical/Important；validation/production HEAD为 `410c3f5fd4a489773c52feaa381f5c0279dd0d6e`。validation后七项合同 **7/7**；archive compat/config注册 **0，不记PASS**，identity `410c3f5fd4a4`；clean nested-`r` compat/config **2/2 PASS**，完整SHA和identity一致，日志保存后仅删除三个固定临时目录。main ordinary fast-forward后focused+七项合同 **12/12**，直接 **180/180、10/10、5/5**；普通推送成功且 `ls-remote` 与 `410c3f5f` 一致，未rebase或强推。本地及review/archive/clean/integration原始日志均在 `build-a7additive-task3-logs/`。

主CI run `52876382745` 为 **completed/failure**，28 jobs精确 **23 success + 2 cancelled + 3 skipped + 0 failed jobs + 0 pending**，不称全绿。Cocoa `163694115607` 和iOS `163694115628` 零步骤cancelled；Snowflake `163694115740` 仅UNAVAILABLE boundary成功，实质测试全skipped，**NOT RUN**；QUIC查询 `[]`，**NOT TRIGGERED / NOT RUN**。独立Windows run `52876382699`、job `163694114445` 为 **completed/success**，15个记录步骤全success；独立Proton run `52878879244`、job `163702443872` 为 **completed/success**，9个记录步骤全success。Windows MSVC与macOS native Metal实际成功；Steam Deck、Windows D3D12 runtime和主CI Proton reference均为零步骤skipped，unavailable-receipt只记UNAVAILABLE，lavapipe为软件渲染。WARP/Proton/lavapipe及上述单一lane不冒充完整physical real-GPU验收。

§8开放边界全部保持。最终纯收据提交自身CI不循环等待或追加；精确run/job/step状态见 `build-a7additive-task3-logs/steps-4-6/` 的final JSON和summary日志。
