# Animation 四项活动 Additive Transition 设计

日期：2026-12-30
状态：已实施、独立审查并普通推送；本地 Phase A、archive/clean 与主工作树集成门禁完成，远端状态按实测收据记录。
基线：`9d82dd958053c1deefce17abd714793b3b9f0f6b`。

## 1. 目标与参考证据

本切片只把同一 additive 层的活动上限从三项扩到四项：第四项使用既有 `queued_tail[1]`，第五项继续原子拒绝。既有 override 二至八项、两项/三项 additive、普通 FIFO、additive_weight、multilayer 和 layer_blend 行为保持。五至八项 additive 不在本切片内。

参考仍为 CryENGINE v3.1.2 Build 1742：

- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立 priority 及 trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放先前项，再分别 shaping 和归一化。
- `CommandBuffer_Create.cpp:82-96,114-116,176-192` additive weight 与层输出组合。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0 标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。
- 既有 R305 及三项 additive 交付：所有 additive 项的未寻址骨骼必须使用 additive-neutral pose，而非 running output。

隔离树已实测基线：focused **5/5（0.05秒）**、animation **152/152**、locomotion **10/10**、AIM **5/5**，CTest 注册 **704**。Snowflake 固定 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。

## 2. 方案比较

1. **采用：第四项写入既有 tail 1，全部使用 additive-neutral seed。** 复用四项 priority/shaping、时间事件、尾项元数据和 4→3→2→1 提升；override 路径不改。
2. 直接泛化到八项 additive。会同时改变全部 tail 路径、缺失 clip 语义和验收范围，不采用。
3. 新建 additive 专用队列/API。会重复现有生命周期并改变公开接口，不采用。

## 3. 激活、OOM 与第五项拒绝

已有第三项且 `queued_tail_count==1` 时允许第四项 additive：

- 激活 guard 改为仅当 additive 且 `queued_tail_count>1u` 时拒绝；既有 OVERRIDE-only 守卫额外接受 `mode==ADDITIVE && queued_tail_count<=1u`。override 原三至八项逻辑不变。
- 第四项复用 `grow_queued_tail` 后写 tail 1，包含 `clip_index/speed/looping/time/transition_priority/transition_weight/transition_time/transition_active`；初始 time/priority/weight 为0，active=true。
- 正常 capacity4 时第四项不触发 realloc，pointer/capacity不变。强制 `capacity=count` 的扩容 OOM 必须保持完整 state、旧 pointer/capacity/count、内联字段和旧 tail 深字节，恢复后可成功。
- 第五项 additive 在分配前原子拒绝，使用两份旧 tail 的深快照、完整 state 和 realloc 调用数验证；普通 FIFO 冲突规则不变。override 第五项仍成功。
- `anim_layer_set_mode` 在已有活动 transition 时只允许保持原 mode；公开 API、结构布局和动态 tail 所有权不变。

第四项成功后 active_count=4、tail_count=2；第五项拒绝后仍保持该状态。

## 4. Priority、独立时间与 4→3→2→1

第二、第三、第四项 priority 分别为 p1、p2、p3，各自按自己的 trans time 和 `fabs(dt)` 推进并 clamp [0,1]；负 time 默认1秒，0使用0.0001下限。

四项 raw 继续使用现有 f32 路径：

```text
raw0 = (1-p1)(1-p2)(1-p3)
raw1 = p1(1-p2)(1-p3)
raw2 = p2(1-p3)
raw3 = p3
```

分别 shaping 后归一化，写回当前、内联 queued、tail 0和tail 1的 transition_weight。p1=p2=p3=.5 时 weights 为 **1/32、1/32、5/32、25/32**。只有有效第四项进入四分支；没有第四项仍走三项路径，不提前 advance p3。

四项分别按自己的 clip/duration/speed/loop 推进 time 和触发事件，完成帧先采样再只提升一次。4→3 时第三项进入内联、第四项左移到 tail 0；随后3→2和2→1保留 time/speed/loop/priority/weight/trans_time 和旧 inactive/layer_blend/layer_blend_time。override 字段处理不变。

主手算场景：

- 基层bone0位置6、scale2、identity；旧 delta 位置2/scale1/identity，第二项6/scale3/90°Z。
- 第三项 duration=.0625、speed=.125、非loop，在 time=.0625 采样位置12.5/scale5/180°Z，事件 `additive_third_mid@0.05`。
- 第四项 duration=.03125、speed=.0625、非loop，在 time=.03125 采样位置20/scale7/45°Z，事件 `additive_fourth_mid@0.02`。
- `additive_weight=.25`、`layer_blend=1`，第一次 dt=.5 后第二项time=.25，第三项time=.0625，第四项time=.03125；第三项事件先于第四项各触发一次，active_count=4。

独立推导结果：

- 位置 **2677/256 = 10.45703125**，scale **75/16 = 4.6875**。
- 四项 delta 旋转 raw z/w 为 **0.5072843890/0.7885437057**，归一化 delta 为 **0.5410318304/0.8410021157**。
- 再经 additive_weight=.25 的 identity-to-delta nlerp 后，公开输出 z/w 为 **0.1394800533/0.9902248809**；不得把门控前 delta 当作公开输出，也不得改成角度线性 slerp。
- 第二次 dt=.5 后只4→3，随后两次独立 dt=0 依次3→2、2→1。第四项time `.03125`、speed `.0625`、非loop及priority/weight/trans_time保留。
- 最终 active_count=1，位置 **11**、scale **5**，公开 rotation z/w 为 **0.0970662752/0.9952779201**。

bone1使用位置6、scale2、90°Z基层姿态，而四个 additive clip 均只写bone0；输出必须保持该非identity姿态，直接区分 additive-neutral seed 与错误的 state-local seed。

## 5. 缺失 clip 与层权重

当前、第二、第三和第四项均从 additive-neutral pose 开始：位置0、identity旋转、scale1。任一 clip 缺失都使用 neutral pose 并参与 weight；NULL clip 不得阻断 time 推进或其他项的事件。缺失项本身不虚构 clip event。

主场景继续以 .25 有效层 weight 计算：

1. 第四项99缺失：位置 **1677/256**、scale **75/32**。
2. 第三项99缺失：位置 **319/32**、scale **35/8**。
3. 第二项99缺失：位置 **2665/256**、scale **149/32**。
4. 当前项99缺失：位置 **2673/256**、scale **75/16**。
5. 四种场景均要求第四项time独立推进；当前、第二或第三项缺失时第四项event继续，第四项缺失时明确断言没有第四项event。

`additive_weight` 和 `layer_blend` 必须在 delta 已混合后相乘，不能在 seed 前混入 running output。例：additive_weight=.5、layer_blend=.25，总有效 weight=.125，主场景输出位置 **4213/512 = 8.228515625**、scale **107/32 = 3.34375**。层0 `disable_multilayer` 继续屏蔽 additive 层输出，基层不变。

## 6. zero-weight、no-pose、loop 与清理

- layer weight=0时只跳过可见采样，四项time/priority/event和完成判断继续。
- 预淡出 no-pose 时旧time冻结，第二、第三、第四项time/priority/event继续；inactive/layer_blend0保持，4→3→2→1不复活。
- 第四项loop/reverse-wrap、完整周期事件和active_count=4独立验证。
- 零/负transition time与反向dt下，所有priority/weight/time均有限，每次求值最多提升一次。
- 普通顺序FIFO、no-pose、locomotion清理和旧additive/crossfade未寻址骨骼回归保持。

## 7. TDD 设计

先修改现有 `test_animation`，在第四项 additive 仍被拒绝时取得 RED，再实现最小路径。新增 CTest 注册为0，新增七个现有 `test_animation` 可执行体内的用例；若无其他变化，animation预期 **159/159**，最终只记录真实输出。

七类正式用例：

1. **激活、正常复用capacity、强制扩容OOM与第五项拒绝**：第四项成功且active_count=4，OOM完整原子，第五项和普通FIFO拒绝，override第五项仍成功。
2. **2677/256、75/16手算、独立time/TRS/event与提升**：验证weights、位置/scale/nlerp、第四项time/event和4→3→2→1元数据。
3. **当前/第二/第三/第四项缺失使用neutral seed**：分别锁定2673/256、2665/256、319/32、1677/256及对应scale，验证第四项time/event不被NULL clip阻断。
4. **zero-weight和预淡出**：不可见时四项继续，no-pose不提前提升、不复活，提升保留淡出状态。
5. **第四项loop/reverse-wrap和完整周期**：第四项事件正反向绕回、完整周期和active_count保持4。
6. **additive_weight/layer_blend与multilayer**：总weight=.125时输出4213/512和107/32，层0禁用multilayer后 additive 输出消失且基层不变。
7. **零/负transition time与反向dt**：负duration默认1秒，零duration下限，所有weight/time有限且每次求值最多提升一次。

原第四项 additive 激活拒绝断言迁移为第五项拒绝，保留旧三项 additive、override 激活与所有既有回归。至少实际执行并恢复以下十三类变异：

1. 保留第四项 additive 激活拒绝。
2. 第四项错误从 `state->local_*` seed；非identity bone1必须取得旋转RED，position/scale同步验证。
3. 四项不归一化或漏乘 `1-p3`。
4. 第四项 time 不推进。
5. 漏第四项事件。
6. 一帧连续提升两项或 p1<1 提前提升。
7. 提升或左移丢第四项 time/speed/loop/priority/weight/trans_time，同时验证override清零不变。
8. 第四项 clip 缺失时跳过 neutral seed/weight；使用能使position/scale/time区分的transition-drop变异，弱变异的不敏感PASS不冒充RED。
9. no-pose 第四项停止或复活。
10. 接受第五项 additive；完整state/count/deep-tail必须RED，pointer/capacity等天然不敏感字段单列PASS不变量，强制扩容时以realloc调用和capacity补证。
11. 第四项扩容 OOM 预提交状态；完整state和独立count/retry子变异取得RED，未触及字段不要求在同一变异中失败。
12. additive_weight/layer_blend顺序或 multilayer gate 错用。
13. 零duration产生NaN/Inf或反向dt未使用 `fabs(dt)`。

每次只改一个概念性缺陷，先取得目标RED再精确恢复；早期断言短路时增加不中断探针。对当前变异数学或实现上不敏感的断言明确记录为PASS不变量，不能计入RED，也不得为追求全字段失败引入无效setup或危险探针。逐轮日志保留到独立审查完成，无效探针不计证据。

## 8. 合同、文档与开放边界

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。普通注册704、fuzz37，新增注册0；实际结果不预写。

同步八份当前文档及 `test_status_ledger.py`，新增第 **98** 个 delivered“Cry兼容四项活动additive transition”，parity ID 为 `CRY-ANIM-FOUR-ACTIVE-ADDITIVE-001`，只写 source-derived + unit/CTest。14 open、32 kept和9个合同文档不变。

新交付行使用生产提交首次引入的 `engine/src/animation/animation.c` 中 `fill_bind_pose(fourth_pos, fourth_rot, fourth_scl, bc);` 作为当前源锚点，避免下一切片修改激活上限时失效。既有三项 additive 行同步迁移到 `fill_bind_pose(third_pos, third_rot, third_scl, bc);`，并用 `git log --reverse -S` 证明该字面量首次由 `72fa4f86` 引入；两项 additive 的现有稳定anchor不变。合同-only RED必须只有缺失第98行，不得修改验证器或借用历史提交。

仍开放：五至八项 additive 活动、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。网络与 Snowflake pin 不修改，QNX 暂停且不读取连接凭据，长期 goal 不因此 complete。

## 9. Phase A 与独立审查实测

- 审查/本地证据 HEAD：`395176ef1637c3e27b20ded48a0f7c76e913a43b`；Clang **23.1.6**。ASan+UBSan+显式LSan **5/5 PASS（0.11秒）**，TSan **3/3 PASS（0.05秒）**，无sanitizer诊断且未关闭LSan；直接animation **159/159**、locomotion **10/10**、AIM **5/5**。
- 默认all构建成功（80.383秒）；未过滤CTest **704 = 700 PASS + 4 SKIP + 0 FAIL（725.30秒）**，独立fuzz **37/37 PASS（7.18秒）**，七项合同 **7/7 PASS（202.05秒）**。SKIP为D3D12依赖门及三个core_app NM能力合同，不计执行PASS。原始日志在 `build-a4additive-task3-logs/phase-a/`。
- 独立whole-branch审查 **Ready to merge Yes**，无Critical/Important；既有Lua `tmpnam`警告non-blocking。两个documentation-only Minor已修正：`09b` 仅第四项 `queued_tail[1].time` 和 `queued_tail[1].transition_priority` 为PASS，current-item time及原始日志其它RED字段仍为RED；两个弱轮统一描述为行为不敏感，`08b` 是逻辑冗余guard，`12d` 是测试取值下乘法顺序不敏感。生产与mutation原始证据未修改，也未为这些wording correction重跑mutant。
- 本节的本地结果不预写archive/clean、主工作树集成、普通推送、远端CI或真实GPU验收。


## 10. Archive、集成与远端收据

- 生产SHA `e4980f11e4789e464bf42345aa683aa6c7c3736f`；独立审查SHA `395176ef1637c3e27b20ded48a0f7c76e913a43b`；validation/首轮功能HEAD `49d2ecebc7ebdf3745030e78ec476f5941fedfd1`。validation后七项合同 **7/7 PASS（202.67秒）**。
- Archive identity `49d2ecebc7eb`，compat/config注册 **0，不记PASS**；同HEAD clean nested-`r` identity一致，compat/config **2/2 PASS（203.23秒）**，固定临时目录已删除。
- Main ordinary fast-forward到 `49d2eceb`，focused+七项合同 **12/12 PASS（202.47秒）**，直接animation **159/159**、locomotion **10/10**、AIM **5/5**；普通推送完成并经 `ls-remote` 核对完整SHA，无rebase或force-push。
- H1主CI run `52762621901` 在validation HEAD `49d2ecebc7ebdf3745030e78ec476f5941fedfd1` 为 **completed/failure**，**24 success + 1 cancelled + 3 skipped + 0 failed jobs + 0 pending**，不称全绿。唯一cancelled为macOS Cocoa/MoltenVK `163306971329`，零步骤、runner/group为空，started/completed分别为 `2026-12-30T13:44:56Z`/`2026-12-30T13:59:57Z`，不计PASS。Windows `52762621765` 与Proton `52765406289` 保持completed/success，WARP/Proton只作各自兼容证据。Snowflake仅UNAVAILABLE且测试NOT RUN，QUIC未触发；macOS native Metal `163306971123` succeeded但不构成physical real-GPU验收，主CI GPU/reference/Steam Deck任务skipped，lavapipe为软件渲染。最终快照为 `59-h1-terminal-snapshot.log`。
- 五至八项ADDITIVE及其它第8节开放边界保持开放。本收据提交自身CI不循环追加，长期goal不complete。
