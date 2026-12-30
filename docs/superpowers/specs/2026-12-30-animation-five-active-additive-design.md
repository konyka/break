# Animation 五项活动 Additive Transition 设计

日期：2026-12-30
状态：已实施、独立 whole-branch 审查 Ready to merge Yes，并已普通推送；最终本地、集成与远端收据见实测记录。
基线：`f4b365859b52e6c4c2a3900c62a47cb1a673b464`。

## 1. 目标与参考证据

本切片只把同一 additive 层的活动上限从四项扩到五项：第五项使用既有 `queued_tail[2]`，第六项继续原子拒绝。既有 override 二至八项、两至四项 additive、普通 FIFO、additive_weight、multilayer 和 layer_blend 行为保持。六至八项 additive 不在本切片内。

参考仍为 CryENGINE v3.1.2 Build 1742：

- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立 priority 及 trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放先前项，再分别 shaping 和归一化。
- `CommandBuffer_Create.cpp:82-96,114-116,176-192` additive weight 与层输出组合。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0 标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。
- 既有 R305 及二至四项 additive 交付：所有 additive 项的未寻址骨骼必须使用 additive-neutral pose，而非 running output。

隔离树已实测基线：focused **5/5（0.04秒）**、animation **159/159**、locomotion **10/10**、AIM **5/5**，CTest 注册 **704**。Snowflake 固定 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。

## 2. 方案比较

1. **采用：第五项写入既有 tail 2，全部使用 additive-neutral seed。** 复用五项 priority/shaping、时间事件、尾项元数据和 5→4→3→2→1 提升；override 路径不改。
2. 直接泛化到八项 additive。会同时改变全部 tail 路径、缺失 clip 语义和验收范围，不采用。
3. 新建 additive 专用队列/API。会重复现有生命周期并改变公开接口，不采用。

## 3. 激活、OOM 与第六项拒绝

已有第四项且 `queued_tail_count==2` 时允许第五项 additive：

- 激活 guard 改为仅当 additive 且 `queued_tail_count>2u` 时拒绝；既有 OVERRIDE-only 守卫额外接受 `mode==ADDITIVE && queued_tail_count<=2u`。override 原三至八项逻辑不变。
- 第五项复用 `grow_queued_tail` 后写 tail 2，包含 `clip_index/speed/looping/time/transition_priority/transition_weight/transition_time/transition_active`；初始 time/priority/weight 为0，active=true。
- 正常 capacity4 时第五项不触发 realloc，pointer/capacity不变。强制 `capacity=count` 的扩容 OOM 必须保持完整 state、旧 pointer/capacity/count、内联字段和两份旧 tail 深字节，恢复后可成功。
- 第六项 additive 在分配前原子拒绝，使用三份旧 tail 的深快照、完整 state 和 realloc 调用数验证；普通 FIFO 冲突规则不变。override 第六项仍成功。
- `anim_layer_set_mode` 在已有活动 transition 时只允许保持原 mode；公开 API、结构布局和动态 tail 所有权不变。

第五项成功后 active_count=5、tail_count=3；第六项拒绝后仍保持该状态。

## 4. Priority、独立时间与 5→4→3→2→1

第二至第五项 priority 分别为 p1、p2、p3、p4，各自按自己的 trans time 和 `fabs(dt)` 推进并 clamp [0,1]；负 time 默认1秒，0使用0.0001下限。

五项 raw 继续使用现有 f32 路径：

```text
raw0 = (1-p1)(1-p2)(1-p3)(1-p4)
raw1 = p1(1-p2)(1-p3)(1-p4)
raw2 = p2(1-p3)(1-p4)
raw3 = p3(1-p4)
raw4 = p4
```

分别 shaping 后归一化，写回当前、内联 queued、tail 0、tail 1和tail 2的 transition_weight。p1=p2=p3=p4=.5 时 raw 为1/16、1/16、1/8、1/4、1/2（含当前项），shaping/归一化 weights 为 **25/3553、25/3553、113/3553、565/3553、2825/3553**，与既有 OVERRIDE 五项回归一致。只有有效第五项进入五分支；没有第五项仍走四项路径，不提前 advance p4。

五项分别按自己的 clip/duration/speed/loop 推进 time 和触发事件，完成帧先采样再只提升一次。5→4 时第三项进入内联、第四/第五项左移；随后4→3、3→2和2→1保留 time/speed/loop/priority/weight/trans_time 和旧 inactive/layer_blend/layer_blend_time。override 字段处理不变。

主手算场景：

- 基层bone0位置6、scale2、identity；旧 delta 位置2/scale1/identity，第二项6/scale3/90°Z。
- 第三项 duration=.0625、speed=.125、非loop，在 time=.0625 采样位置12.5/scale5/180°Z，事件 `additive_third_mid@0.05`。
- 第四项 duration=.03125、speed=.0625、非loop，在 time=.03125 采样位置20/scale7/45°Z，事件 `additive_fourth_mid@0.02`。
- 第五项 duration=.015625、speed=.03125、非loop，在 time=.015625 采样位置27.5/scale9/135°Z，事件 `additive_fifth_mid@0.01`。
- `additive_weight=.25`、`layer_blend=1`，第一次 dt=.5 后第二项time=.25，第三项time=.0625，第四项time=.03125，第五项time=.015625；第三、第四、第五项事件依次各触发一次，active_count=5。

独立推导结果：

- 位置 **43968/3553 = 12.374894455390**，scale **20352/3553 = 5.728117084154**。
- 五项 delta 旋转 raw z/w 为 **0.8453656255/0.4766363431**，归一化 delta 为 **0.8710827650/0.4911362505**。
- 再经 additive_weight=.25 的 identity-to-delta nlerp 后，公开输出 z/w 为 **0.2420905894/0.9702536506**；不得混用门控前 delta 或角度线性 slerp。
- 第二次 dt=.5 后只5→4，随后三次独立 dt=0 依次4→3、3→2、2→1。第五项time `.015625`、speed `.03125`、非loop及priority/weight/trans_time保留。
- 最终 active_count=1，位置 **103/8 = 12.875**、scale **6**，公开 rotation z/w 为 **0.2634702856/0.9646675120**。

bone1使用位置6、scale2、90°Z基层姿态，而五个 additive clip 均只写bone0；输出必须保持该非identity姿态，直接区分 additive-neutral seed 与错误的 state-local seed。

## 5. 缺失 clip 与层权重

当前、第二、第三、第四和第五项均从 additive-neutral pose 开始：位置0、identity旋转、scale1。任一 clip 缺失都使用 neutral pose 并参与 weight；NULL clip 不得阻断 time 推进或其他项的事件。缺失项本身不虚构 clip event。

主场景继续以 .25 有效层 weight 计算：

1. 第五项99缺失：位置 **196369/28424**、scale **9052/3553**。
2. 第四项99缺失：位置 **41143/3553**、scale **18657/3553**。
3. 第三项99缺失：位置 **348919/28424**、scale **20126/3553**。
4. 第二项99缺失：位置 **87861/7106**、scale **20327/3553**。
5. 当前项99缺失：位置 **87911/7106**、scale **20352/3553**。
6. 五种场景均要求第五项time独立推进；当前、第二、第三或第四项缺失时第五项event继续，第五项缺失时明确断言没有第五项event。

`additive_weight` 和 `layer_blend` 必须在 delta 已混合后相乘，不能在 seed 前混入 running output。例：additive_weight=.5、layer_blend=.25，总有效 weight=.125，主场景输出位置 **32643/3553 = 9.187447227695**、scale **13729/3553 = 3.864058542077**。层0 `disable_multilayer` 继续屏蔽 additive 层输出，基层不变。

## 6. zero-weight、no-pose、loop 与清理

- layer weight=0时只跳过可见采样，五项time/priority/event和完成判断继续。
- 预淡出 no-pose 时旧time冻结，第二至第五项time/priority/event继续；inactive/layer_blend0保持，5→4→3→2→1不复活。
- 第五项loop/reverse-wrap、完整周期事件和active_count=5独立验证。
- 零/负transition time与反向dt下，当前项time/transition_weight及queued/tail的time/transition_priority/transition_weight/transition_time均有限，每次求值最多提升一次。`AnimationLayer`不新增当前项priority或trans_time字段。
- 普通顺序FIFO、no-pose、locomotion清理和旧additive/crossfade未寻址骨骼回归保持。

## 7. TDD 设计

先修改现有 `test_animation`，在第五项 additive 仍被拒绝时取得 RED，再实现最小路径。新增 CTest 注册为0，新增七个现有 `test_animation` 可执行体内的用例；若无其他变化，animation预期 **166/166**，最终只记录真实输出。

七类正式用例：

1. **激活、正常复用capacity、强制扩容OOM与第六项拒绝**：第五项成功且active_count=5，OOM完整原子，第六项和普通FIFO拒绝，override第六项仍成功。
2. **43968/3553、20352/3553手算、独立time/TRS/event与提升**：验证weights、位置/scale/nlerp、第五项time/event和5→4→3→2→1元数据。
3. **当前/第二/第三/第四/第五项缺失使用neutral seed**：分别锁定87911/7106、87861/7106、348919/28424、41143/3553、196369/28424及对应scale，验证第五项time/event不被NULL clip阻断。
4. **zero-weight和预淡出**：不可见时五项继续，no-pose不提前提升、不复活，提升保留淡出状态。
5. **第五项loop/reverse-wrap和完整周期**：第五项事件正反向绕回、完整周期和active_count保持5。
6. **additive_weight/layer_blend与multilayer**：总weight=.125时输出32643/3553和13729/3553，层0禁用multilayer后 additive 输出消失且基层不变。
7. **零/负transition time与反向dt**：负duration默认1秒，零duration下限，所有weight/time有限且每次求值最多提升一次。

原第五项 additive 激活拒绝断言迁移为第六项拒绝，保留旧四项 additive、override 激活与所有既有回归。至少实际执行并恢复以下十三类变异：

1. 保留第五项 additive 激活拒绝。
2. 第五项错误从 `state->local_*` seed；非identity bone1必须取得旋转RED，position/scale同步验证。
3. 五项不归一化或漏乘 `1-p4`。
4. 第五项 time 不推进。
5. 漏第五项事件。
6. 一帧连续提升两项或 p1<1 提前提升。
7. 提升或左移丢第五项 time/speed/loop/priority/weight/trans_time，同时验证override清零不变。
8. 第五项 clip 缺失时跳过 neutral seed/weight；使用能使position/scale/time区分的transition-drop变异，弱变异的不敏感PASS不冒充RED。
9. no-pose 第五项停止或复活。
10. 接受第六项 additive；完整state/count/deep-tail必须RED，pointer/capacity等天然不敏感字段单列PASS不变量，强制扩容时以realloc调用和capacity补证。
11. 第五项扩容 OOM 预提交状态；完整state和独立count/retry子变异取得RED，未触及字段不要求在同一变异中失败。
12. additive_weight/layer_blend顺序或 multilayer gate 错用。
13. 零duration产生NaN/Inf或反向dt未使用 `fabs(dt)`。

每次只改一个概念性缺陷，先取得目标RED再精确恢复；早期断言短路时增加不中断探针。对当前变异数学或实现上不敏感的断言明确记录为PASS不变量，不能计入RED，也不得为追求全字段失败引入无效setup或危险探针。逐轮日志保留到独立审查完成，无效探针不计证据。

## 8. 合同、文档与开放边界

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。普通注册704、fuzz37，新增注册0；实际结果不预写。

同步八份当前文档及 `test_status_ledger.py`，新增第 **99** 个 delivered“Cry兼容五项活动additive transition”，parity ID 为 `CRY-ANIM-FIVE-ACTIVE-ADDITIVE-001`，只写 source-derived + unit/CTest。14 open、32 kept和9个合同文档不变。

新交付行使用生产提交首次引入的 `engine/src/animation/animation.c` 中 `fill_bind_pose(fifth_pos, fifth_rot, fifth_scl, bc);` 作为当前源锚点，避免下一切片修改激活上限时失效。既有两至四项 additive 行继续使用当前稳定anchor，不再修改激活上限相关历史字面量。合同-only RED必须只有缺失第99行，不得修改验证器或借用历史提交。

仍开放：六至八项 additive 活动、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。网络与 Snowflake pin 不修改，QNX 暂停且不读取连接凭据，长期 goal 不因此 complete。

## 9. Phase A 与独立审查实测（2026-12-31）

验证HEAD为 `47de4b9d2ea4d68e669cf7b2209b1850d5bb529a`，Clang **23.1.6**。ASan+UBSan+显式LSan focused **5/5 PASS（CTest 0.11秒，wrapper 0.117374秒）**，TSan **3/3 PASS（CTest 0.05秒，wrapper 0.062663秒）**，均无诊断且未关闭LSan；ASan直接animation **166/166**、locomotion **10/10**、AIM **5/5**。ASan/TSan配置分别为 **5.976632/4.692970秒**，目标构建分别为 **20.464256/1.545693秒**。

默认all构建 **82.538457秒**。完整套件只以 `build-a5additive-task3-logs/phase-a/11b-default-full-ctest-final.log` 为验收日志：**704 registered = 700 PASS + 4 SKIP + 0 FAIL（CTest 720.96秒，wrapper 720.971592秒）**。首次300.013秒尝试被harness中断，明确为interrupted/non-final且不计验收。独立fuzz配置/31个显式目标构建 **4.950815/27.918376秒**，fuzz **37/37 PASS（CTest 6.82秒，wrapper 6.829508秒）**；七项合同首轮 **7/7 PASS（CTest 205.60秒，wrapper 205.610221秒）**。四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计PASS。既有Lua `tmpnam`警告在默认/fuzz构建分别出现18/1次，普通CTest registration与可选能力配置noise按原输出保留。

独立whole-branch审查同一HEAD返回 **Ready to merge Yes**，无Critical/Important；validator hardcoding及既有build/registration noise为non-blocking，本切片未扩范围修改。精确validation HEAD的archive/clean、主工作树集成、普通推送与远端run/job/step结果在后续实测后补录，不预写。第8节开放边界继续保持。

## 10. 最终交付、集成与远端收据（2026-12-31）

最终生产SHA为 `dc8c3f056e3bf2fabf75b98a61b3ec334b27d86c`，validation/功能HEAD为 `bb45499eeab875c234feba5b8d0f8f7e26934bb7`。validation后七项合同 **7/7 PASS（204.63秒）**。archive configure/build成功、identity `bb45499eeab8`，compat/config注册0不记PASS；同HEAD clean nested-`r` configure/build成功，compat/config **2/2 PASS（201.89秒）**，日志保存后仅删除三个固定临时目录。

main从 `f4b365859b52e6c4c2a3900c62a47cb1a673b464` fast-forward到validation HEAD，focused+七项合同 **12/12 PASS（201.51秒）**，直接animation **166/166**、locomotion **10/10**、AIM **5/5**。普通推送成功，`ls-remote`与本地完整SHA一致，未rebase或强推。

主CI run `52794539403` 在validation HEAD `bb45499eeab875c234feba5b8d0f8f7e26934bb7` 的H1终态为 **completed/failure**，28 jobs精确 **21 success + 4 cancelled + 3 skipped + 0 failed jobs + 0 pending**，不称全绿。macOS native Metal `163416144012`、macOS Redis `163416144276` 和Snowflake `163416144413` 均零步骤cancelled，Snowflake NOT RUN。arm64/QEMU `163416144218` 的checkout/setup成功，依赖安装于 `2026-12-30T17:08:52Z` cancelled，Configure、Build、arm64-object确认和QEMU tests均skipped，不记产品测试失败或PASS。Windows run `52794539273` / job `163416142090` 保持completed/success，15步全success；Proton run `52796947724` / job `163424376018` 保持completed/success，9步全success。Windows Real GPU仅placeholder，WARP/Proton/lavapipe不冒充physical real-GPU。该SHA的QUIC查询为空，NOT TRIGGERED / NOT RUN；主CI Windows D3D12 runtime、Steam Deck和Proton reference均零步骤skipped，不计PASS。单次终态快照为 `59-h1-terminal-snapshot.log`，本地汇总为 `60-h1-terminal-summary.log`，未启动新的watch。第8节全部开放边界继续保持，本纯收据提交自身CI不循环追加。
