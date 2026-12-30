# Animation 六项活动 Additive Transition 设计

日期：2026-12-31
状态：已实施、独立审查并普通推送；本地 archive/clean 与集成复验完成，远端 run/job/step 收据按实际状态追加。
基线：`077732fc88781e40f55c495e6f4088c8f2b35b0e`。

## 1. 目标与参考证据

本切片只把同一 additive 层的活动上限从五项扩到六项：第六项使用既有 `queued_tail[3]`，第七项继续原子拒绝。既有 override 二至八项、两至五项 additive、普通 FIFO、additive_weight、multilayer 和 layer_blend 行为保持。七至八项 additive 不在本切片内。

参考仍为 CryENGINE v3.1.2 Build 1742：

- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立 priority 及 trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放先前项，再分别 shaping 和归一化。
- `CommandBuffer_Create.cpp:82-96,114-116,176-192` additive weight 与层输出组合。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0 标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。
- 既有 R305 及二至五项 additive 交付：所有 additive 项的未寻址骨骼必须使用 additive-neutral pose，而非 running output。

隔离树已实测基线：focused **5/5（0.04秒）**、animation **166/166**、locomotion **10/10**、AIM **5/5**，CTest 注册 **704**。Snowflake 固定 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。

## 2. 方案比较

1. **采用：第六项写入既有 tail 3，全部使用 additive-neutral seed。** 复用六项 priority/shaping、时间事件、尾项元数据和 6→5→4→3→2→1 提升；override 路径不改。
2. 直接泛化到八项 additive。会同时改变全部 tail 路径、缺失 clip 语义和验收范围，不采用。
3. 新建 additive 专用队列/API。会重复现有生命周期并改变公开接口，不采用。

## 3. 激活、OOM 与第七项拒绝

已有第五项且 `queued_tail_count==3` 时允许第六项 additive：

- 激活 guard 改为仅当 additive 且 `queued_tail_count>3u` 时拒绝；既有 OVERRIDE-only 守卫额外接受 `mode==ADDITIVE && queued_tail_count<=3u`。override 原三至八项逻辑不变。
- 第六项复用 `grow_queued_tail` 后写 tail 3，包含 `clip_index/speed/looping/time/transition_priority/transition_weight/transition_time/transition_active`；初始 time/priority/weight 为0，active=true。
- 正常 capacity4 时第六项不触发 realloc，pointer/capacity不变。强制 `capacity=count` 的扩容 OOM 必须保持完整 state、旧 pointer/capacity/count、内联字段和三份旧 tail 深字节，恢复后可成功。
- 第七项 additive 在分配前原子拒绝，使用四份旧 tail 的深快照、完整 state 和 realloc 调用数验证；普通 FIFO 冲突规则不变。override 第七项仍成功。
- `anim_layer_set_mode` 在已有活动 transition 时只允许保持原 mode；公开 API、结构布局和动态 tail 所有权不变。

第六项成功后 active_count=6、tail_count=4；第七项拒绝后仍保持该状态。

## 4. Priority、独立时间与 6→5→4→3→2→1

第二至第六项 priority 分别为 p1、p2、p3、p4、p5，各自按自己的 trans time 和 `fabs(dt)` 推进并 clamp [0,1]；负 time 默认1秒，0使用0.0001下限。

六项 raw 继续使用现有 f32 路径：

```text
raw0 = (1-p1)(1-p2)(1-p3)(1-p4)(1-p5)
raw1 = p1(1-p2)(1-p3)(1-p4)(1-p5)
raw2 = p2(1-p3)(1-p4)(1-p5)
raw3 = p3(1-p4)(1-p5)
raw4 = p4(1-p5)
raw5 = p5
```

分别 shaping 后归一化，写回当前、内联 queued、tail 0、tail 1、tail 2和tail 3的 transition_weight。p1=p2=p3=p4=p5=.5 时 raw 为1/32、1/32、1/16、1/8、1/4、1/2（含当前项），shaping/归一化 weights 为 **2825/1702618、2825/1702618、12025/1702618、54353/1702618、271765/1702618、1358825/1702618**，与既有 OVERRIDE 六项回归一致。只有有效第六项进入六分支；没有第六项仍走五项路径，不提前 advance p5。

六项分别按自己的 clip/duration/speed/loop 推进 time 和触发事件，完成帧先采样再只提升一次。6→5 时第三项进入内联、第四至第六项左移；随后5→4、4→3、3→2和2→1保留 time/speed/loop/priority/weight/trans_time 和旧 inactive/layer_blend/layer_blend_time。override 字段处理不变。

主手算场景：

- 基层bone0位置6、scale2、identity；旧 delta 位置2/scale1/identity，第二项6/scale3/90°Z。
- 第三项 duration=.0625、speed=.125、非loop，在 time=.0625 采样位置12.5/scale5/180°Z，事件 `additive_third_mid@0.05`。
- 第四项 duration=.03125、speed=.0625、非loop，在 time=.03125 采样位置20/scale7/45°Z，事件 `additive_fourth_mid@0.02`。
- 第五项 duration=.015625、speed=.03125、非loop，在 time=.015625 采样位置27.5/scale9/135°Z，事件 `additive_fifth_mid@0.01`。
- 第六项 duration=.0078125、speed=.015625、非loop，在 time=.0078125 采样位置35/scale11/60°Z，事件 `additive_sixth_mid@0.005`。
- `additive_weight=.25`、`layer_blend=1`，第一次 dt=.5 后第二项time=.25，第三项time=.0625，第四项time=.03125，第五项time=.015625，第六项time=.0078125；第三至第六项事件依次各触发一次，active_count=6。

独立推导结果：

- 位置 **97155217/6810472 = 14.265562944830**，scale **11476355/1702618 = 6.740416816925**。
- 六项 delta 旋转 raw z/w 为 **0.5749333077/0.7903202642**，归一化 delta 为 **0.5882753795/0.8086606692**。
- 再经 additive_weight=.25 的 identity-to-delta nlerp 后，公开输出 z/w 为 **0.1526471599/0.9882807519**；不得混用门控前 delta 或角度线性 slerp。
- 第二次 dt=.5 后只6→5，随后四次独立 dt=0 依次5→4、4→3、3→2、2→1。第六项time `.0078125`、speed `.015625`、非loop及priority/weight/trans_time保留。
- 最终 active_count=1，位置 **59/4 = 14.75**、scale **7**，公开 rotation z/w 为 **0.1282635287/0.9917401208**。

bone1使用位置6、scale2、90°Z基层姿态，而六个 additive clip 均只写bone0；输出必须保持该非identity姿态，直接区分 additive-neutral seed 与错误的 state-local seed。

## 5. 缺失 clip 与层权重

当前、第二、第三、第四、第五和第六项均从 additive-neutral pose 开始：位置0、identity旋转、scale1。任一 clip 缺失都使用 neutral pose 并参与 weight；NULL clip 不得阻断 time 推进或其他项的事件。缺失项本身不虚构 clip event。

主场景继续以 .25 有效层 weight 计算：

1. 第六项99缺失：位置 **24798171/3405236**、scale **2341115/851309**。
2. 第五项99缺失：位置 **179363359/13620944**、scale **611135/100154**。
3. 第四项99缺失：位置 **96068157/6810472**、scale **332744/50077**。
4. 第三项99缺失：位置 **194009809/13620944**、scale **673665/100154**。
5. 第二项99缺失：位置 **97138267/6810472**、scale **5736765/851309**。
6. 当前项99缺失：位置 **97149567/6810472**、scale **11476355/1702618**。
7. 六种场景均要求第六项time独立推进；当前、第二、第三、第四或第五项缺失时第六项event继续，第六项缺失时明确断言没有第六项event。

`additive_weight` 和 `layer_blend` 必须在 delta 已混合后相乘，不能在 seed 前混入 running output。例：additive_weight=.5、layer_blend=.25，总有效 weight=.125，主场景输出位置 **138018049/13620944 = 10.132781472415**、scale **14881591/3405236 = 4.370208408463**。层0 `disable_multilayer` 继续屏蔽 additive 层输出，基层不变。

## 6. zero-weight、no-pose、loop 与清理

- layer weight=0时只跳过可见采样，六项time/priority/event和完成判断继续。
- 预淡出 no-pose 时旧time冻结，第二至第六项time/priority/event继续；inactive/layer_blend0保持，6→5→4→3→2→1不复活。
- 第六项loop/reverse-wrap、完整周期事件和active_count=6独立验证。
- 零/负transition time与反向dt下，当前项time/transition_weight及queued/tail的time/transition_priority/transition_weight/transition_time均有限，每次求值最多提升一次。`AnimationLayer`不新增当前项priority或trans_time字段。
- 普通顺序FIFO、no-pose、locomotion清理和旧additive/crossfade未寻址骨骼回归保持。

## 7. TDD 设计

先修改现有 `test_animation`，在第六项 additive 仍被拒绝时取得 RED，再实现最小路径。新增 CTest 注册为0，新增七个现有 `test_animation` 可执行体内的用例；若无其他变化，animation预期 **173/173**，最终只记录真实输出。

七类正式用例：

1. **激活、正常复用capacity、强制扩容OOM与第七项拒绝**：第六项成功且active_count=6，OOM完整原子，第七项和普通FIFO拒绝，override第七项仍成功。
2. **97155217/6810472、11476355/1702618手算、独立time/TRS/event与提升**：验证weights、位置/scale/nlerp、第六项time/event和6→5→4→3→2→1元数据。
3. **当前/第二/第三/第四/第五/第六项缺失使用neutral seed**：分别锁定97149567/6810472、97138267/6810472、194009809/13620944、96068157/6810472、179363359/13620944、24798171/3405236及对应scale，验证第六项time/event不被NULL clip阻断。
4. **zero-weight和预淡出**：不可见时六项继续，no-pose不提前提升、不复活，提升保留淡出状态。
5. **第六项loop/reverse-wrap和完整周期**：第六项事件正反向绕回、完整周期和active_count保持6。
6. **additive_weight/layer_blend与multilayer**：总weight=.125时输出138018049/13620944和14881591/3405236，层0禁用multilayer后 additive 输出消失且基层不变。
7. **零/负transition time与反向dt**：负duration默认1秒，零duration下限，所有实际存在的current/queued/tail time、priority、weight字段有限且每次求值最多提升一次。

原第六项 additive 激活拒绝断言迁移为第七项拒绝，保留旧五项 additive、override 激活与所有既有回归。至少实际执行并恢复以下十三类变异：

1. 保留第六项 additive 激活拒绝。
2. 第六项错误从 `state->local_*` seed；非identity bone1必须取得旋转RED，position/scale同步验证。
3. 六项不归一化或漏乘 `1-p5`。
4. 第六项 time 不推进。
5. 漏第六项事件。
6. 一帧连续提升两项或 p1<1 提前提升；中间各阶段active_count/current clip必须RED，最终收敛到第六项单独活动时active_count=1、当前clip=6显式记录为PASS不变量，不要求无区分度的终态RED。
7. 提升或左移丢第六项 time/speed/loop/priority/weight/trans_time，同时验证override清零不变。
8. 第六项 clip 缺失时跳过 neutral seed/weight；使用能使position/scale/time区分的transition-drop变异，弱变异的不敏感PASS不冒充RED。
9. no-pose 第六项停止或复活。
10. 接受第七项 additive；完整state/count/deep-tail必须RED，pointer/capacity等天然不敏感字段单列PASS不变量，强制扩容时以realloc调用和capacity补证。
11. 第六项扩容 OOM 预提交状态；完整state和独立count/retry子变异取得RED，未触及字段不要求在同一变异中失败。
12. additive_weight/layer_blend顺序或 multilayer gate 错用。
13. 零duration产生NaN/Inf或反向dt未使用 `fabs(dt)`。

每次只改一个概念性缺陷，先取得目标RED再精确恢复；早期断言短路时增加不中断探针。对当前变异数学或实现上不敏感的断言明确记录为PASS不变量，不能计入RED，也不得为追求全字段失败引入无效setup或危险探针。逐轮日志保留到独立审查完成，无效探针不计证据。

验证器必须显式声明预期的十三类与每轮唯一名称，按实际集合计算类数和轮数；缺失、重复或未知round均失败。排除探针使用独立名称清单，不能拿硬编码的13或任意round总数代替证据审查。

## 8. 合同、文档与开放边界

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。普通注册704、fuzz37，新增注册0；实际结果不预写。

同步八份当前文档及 `test_status_ledger.py`，新增第 **100** 个 delivered“Cry兼容六项活动additive transition”，parity ID 为 `CRY-ANIM-SIX-ACTIVE-ADDITIVE-001`，只写 source-derived + unit/CTest。14 open、32 kept和9个合同文档不变。

新交付行使用生产提交首次引入的 `engine/src/animation/animation.c` 中 `fill_bind_pose(sixth_pos, sixth_rot, sixth_scl, bc);` 作为当前源锚点，避免下一切片修改激活上限时失效。既有两至五项 additive 行继续使用当前稳定anchor，不再修改激活上限相关历史字面量。合同-only RED必须只有缺失第100行，不得修改验证器或借用历史提交。

仍开放：七至八项 additive 活动、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。网络与 Snowflake pin 不修改，QNX 暂停且不读取连接凭据，长期 goal 不因此 complete。


## 9. Phase A、独立审查与验证精度实测

最终生产提交为 `e2516b3fc3c17d77f0d599a3de5cef66dd9b4357`，Phase A及独立审查HEAD为 `58c0636dfcec67ed15a47adacd8a61bfa934403a`。Clang **23.1.6** 下ASan+UBSan+显式LSan **5/5 PASS（0.11秒）**、TSan **3/3 PASS（0.06秒）**，无诊断且未关闭LSan；直接animation **173/173**、locomotion **10/10**、AIM **5/5**。默认all构建成功；未过滤CTest **704 = 700 PASS + 4 SKIP + 0 FAIL（729.37秒）**，独立fuzz **37/37 PASS（6.64秒）**，七项合同 **7/7 PASS（202.17秒）**。独立whole-branch verdict为 **Ready to merge Yes**、无Critical/Important。

终审三项non-blocking建议已经落实：证据验证器要求精确CTest状态8、manifest对应的174项animation摘要、locomotion/AIM PASS行、精确两文件hash集合和PASS控制完整build/restoration/hash关系，最终 **18项自检（16项负向）**及原始证据均 **13 classes + 22 rounds + 13 exclusions + 0 findings**。类1排除轮未构建/未运行，后续3/3 PASS来自陈旧binaries；SEGFAULT排除轮的 `valid=true` 属于 **false-positive validity**，不是false-negative。既有Lua `tmpnam` linker警告库存为默认all **17行**、fuzz **1行**，不作为新增compiler或sanitizer诊断。原始命令、修正文字、日志路径和后续Steps 4–6实际收据保存在 `.superpowers/sdd/2026-12-31-animation-six-active-additive/task-3-report.md`。


## 10. validation、archive/clean 与普通推送

最终生产SHA保持 `e2516b3fc3c17d77f0d599a3de5cef66dd9b4357`；validation及首次集成推送HEAD为 `ce5bd07594f516809f8f8713d280474a4ff41e15`，其subject精确为 `docs: record six active additive validation`。提交后七项合同 **7/7 PASS（202.38秒）**。同HEAD archive compat/config注册 **0，不记PASS**；clean clone完整SHA一致，nested-`r` compat/config **2/2 PASS（200.63秒）**，identity均为 `ce5bd07594f5`。main从 `077732fc88781e40f55c495e6f4088c8f2b35b0e` fast-forward到该HEAD，focused+七项合同 **12/12 PASS（204.40秒）**，直接 **173/173、10/10、5/5**；普通推送 `077732fc..ce5bd075` 成功并经 `ls-remote` 核对。无rebase或强推，原始日志在 `build-a6additive-task3-logs/steps-4-6/`。


## 11. 实际远端收据

主CI run `52830870650` 为 **completed/failure**：28 jobs中 **21 success + 1 failure + 3 cancelled + 3 skipped + 0 pending**。Windows MSVC `163539985897` 的Build失败，后续测试skipped；Snowflake `163539986043` cancelled且0 steps，未运行。独立Windows run `52830870505` 与Proton run `52834352184` 均 **completed/success**，分别由job `163539984451` 的15个成功步骤和 `163551802220` 的9个成功步骤证明。早期Windows pending及900秒watch timeout保留为中间状态，最终状态以终态快照为准。

QUIC在production SHA上 **NOT TRIGGERED / NOT RUN**（查询 `[]`）。Windows D3D12 runtime、Steam Deck、Proton reference均skipped且0 steps；UNAVAILABLE receipt不是PASS，WARP、Proton、lavapipe及单项Metal成功均不扩展为完整physical real-GPU验收。详细命令、run/job/step状态与原始日志见 `task-3-report.md` 和 `build-a6additive-task3-logs/steps-4-6/`；本纯收据提交自身CI不循环追加，开放边界不变。


## 12. MSVC conversion修复与集成

独立scoped review批准 `4cba3c40b9f16f722a116590766b593b6183cbbb`：四个realloc-counter locals均使用hook真实返回类型 `usize`，无生产行为或公开布局变化。严格Clang `-Werror=conversion` 从四处RED变为0诊断GREEN；main focused+七项合同 **12/12 PASS（201.67秒）**，直接 **173/173、10/10、5/5**。main以fast-forward集成并普通推送 `b427de06..4cba3c40`，`ls-remote`一致。H1主CI run `52840988734` 的MSVC Build和fuzz-target Build已实际成功；独立Windows run `52840988811`。headless与最终run/job/step收据按实际结果追加，原始日志在 `build-a6additive-task3-logs/final-ci-delivery/`。


## 13. H1最终CI收据

主CI run `52840988734` 为 **completed/failure**，28 jobs精确 **21 success + 0 failed jobs + 4 cancelled + 3 skipped + 0 pending**。Windows MSVC `163574305617` **completed/success**，13 steps全部成功，包括Build、fuzz targets和完整headless suite；最终raw log未检出C2220/C4267。Snowflake、Cocoa、native Metal和iOS Metal均cancelled、0 steps，不能记PASS。

独立Windows run `52840988811` 与Proton run `52844185893` 均 **completed/success**，分别由job `163574305160` 的15个成功步骤和 `163585172303` 的9个成功步骤证明。QUIC **NOT TRIGGERED / NOT RUN**；Windows D3D12 runtime、Proton reference和Steam Deck均skipped、0 steps，UNAVAILABLE不记PASS，WARP/Proton/lavapipe不作为physical real-GPU证据。完整开放边界不变，详细证据见 `task-3-report.md` 与 `build-a6additive-task3-logs/final-ci-delivery/`；本纯收据提交自身CI不循环追加。
