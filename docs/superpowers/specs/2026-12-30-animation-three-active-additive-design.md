# Animation 三项活动 Additive Transition 设计

日期：2026-12-30
状态：已实施、独立 whole-branch 审查通过并普通推送；实际远端状态与开放边界见收据。
基线：`814094ffcaf304af739c94cd28babb426c3411b4`。

## 1. 目标与参考证据

本切片只把同一 additive 层的活动上限从两项扩到三项：第三项使用 `queued_tail[0]` 的现有元数据，第四项继续原子拒绝。既有 override 的二至八项、两项 additive、普通 FIFO、additive_weight、multilayer 和 layer_blend 行为保持。四至八项 additive 不在本切片内。

参考仍为 CryENGINE v3.1.2 Build 1742：

- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立 priority 及 trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放先前项，再分别 shaping 和归一化。
- `CommandBuffer_Create.cpp:82-96,114-116,176-192` additive weight 与层输出组合。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0 标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。
- 现有 R305：additive 未寻址骨骼必须使用 additive-neutral pose，而非 running output。

## 2. 方案比较

1. **采用：第三项写入既有 tail 0，全部使用 additive-neutral seed。** 复用三项 priority/shaping、时间事件、尾项元数据和 3→2→1 提升；override 路径不改。
2. 直接泛化到八项 additive。会同时改变所有 tail 路径和缺失 clip 语义，回归面过大，不采用。
3. 新建 additive 专用队列/API。会重复现有生命周期并改变公开接口，不采用。

## 3. 激活、OOM 与第四项拒绝

已有第二项且 `queued_tail_count==0` 时，允许第三项 additive：

- 第三项复用 `grow_queued_tail` 后写 tail 0，包含 `clip_index/speed/looping/time/transition_priority/transition_weight/transition_time/transition_active`；初始 time/priority/weight 为0，active=true。
- 第三项只在 OVERRIDE 或 ADDITIVE mode、同层无 crossfade、有限 transition_time 下接受。既有 OVERRIDE-only 守卫只额外接受 `mode==ADDITIVE && queued_tail_count==0`，不得放开已有 tail 的 additive。
- 第四项及以后在已有 tail 时直接 `return false`，不得写入 tail；普通 FIFO 的 tail 存在时仍按原冲突规则拒绝。
- 首次扩容 OOM 必须在提交前保持完整 state、旧 pointer/capacity/count 和内联字段，恢复后可成功；第四项拒绝使用旧 tail 深快照验证。
- `anim_layer_set_mode` 在已有活动 transition 时只允许保持原 mode；override 第三项及以后行为完全不变。

第三项成功后 queue count/active count 为3。第四项 additive 不得触发扩容；override 第四项仍可成功。

## 4. Priority、Shaping 与独立时间

第二项和第三项 priority 分别为 p1、p2，各自按自己的 trans time 和 `fabs(dt)` 推进并 clamp [0,1]；负 time 默认1秒，0使用0.0001下限。

三项 raw 继续使用现有 f32 路径：

```text
raw0 = (1-p1)(1-p2)
raw1 = p1(1-p2)
raw2 = p2
```

分别 shaping 后归一化，写回当前 transition_weight、内联 queued_transition_weight 和 tail 0 transition_weight。p1=p2=.5 时 weights 为 **1/7、1/7、5/7**。只有有效第三项进入三分支；没有第三项时仍走两项路径，不提前 advance p2。

三项分别按自己的 clip/duration/speed/loop 推进 time 和触发事件，完成帧先采样再只提升一次。3→2 时第三项全部元数据移入内联；2→1 时保留 time/speed/loop/priority/weight/trans_time 和旧 inactive/layer_blend/layer_blend_time。override 字段处理不变。

## 5. Additive-neutral seed 与 delta 混合

主项、内联第二项和 tail 0 第三项都必须从 additive-neutral pose 开始：位置0、identity旋转、scale1。不得从 `state->local_*` seed。

先按 weights 形成 delta：

```text
delta_pos   = old_pos*w0 + queued_pos*w1 + third_pos*w2
delta_rot   = nlerp(old_rot, queued_rot, third_rot, 累计weight)
delta_scale = old_scale*w0 + queued_scale*w1 + third_scale*w2
```

旋转先按前两项累计 weight 形成中间姿态，再以“前两项累计 weight : 第三项 weight”加入第三项，保持现有 nlerp 顺序。delta 完成后才应用 layer weight、additive_weight、layer_blend 和 multilayer gate。

任一 clip 缺失都使用 neutral pose 并参与 weight；`queued_clip || three_active` 的快速条件不得跳过 additive 缺失项。override 的缺失 clip 条件和顺序保持不变。

手算场景：基层位置6、scale2、identity；旧 delta 位置2/scale1/identity，第二项6/scale3/90°Z，第三项 clip duration=.0625、非 loop，在 time=.0625 采样位置12.5/scale5/180°Z，`additive_weight=.25`、`layer_blend=1`，p1=p2=.5：

- weights 为1/7、1/7、5/7；输出位置 **477/56 = 8.517857142857**，scale **25/7 = 3.571428571429**。
- 三项 delta 的旋转 raw z/w 为 **0.8236238378/0.2639655807**，归一化 delta 为 **0.9522878055/0.3052014670**；再经 `additive_weight=.25` 的 identity-to-delta nlerp 门控后，公开输出 z/w 为 **0.2768558238/0.9609114698**。全部使用实际 nlerp 而非角度线性 slerp。
- 第二项 time 为 `.25`，第三项 time 为 `.0625`（speed=.125），第三项 `additive_third_mid@0.05` 触发一次，active_count=3。
- 下一次 `dt=.5` 后 p1=p2=1，先提升为 active_count=2，再独立求值两次降至1；第三项 time `.0625` 保留。最终输出位置 **73/8 = 9.125**、scale **4**，rotation z/w 为 **0.31622777/0.94868330**。

缺失场景继续以 .25 有效层 weight 计算：

1. 第三项99缺失：输出位置 **44/7**、scale **15/7**。
2. 第二项99缺失：输出位置 **465/56**、scale **24/7**。
3. 当前项99缺失：输出位置 **473/56**、scale **25/7**。
4. 三种场景均要求第三项 time 独立推进；当前或第二项缺失时第三项 event 继续，第三项缺失时不虚构 clip event。任何 NULL clip 都不得跳过 neutral seed 或 weight。

## 6. 层权重、zero-weight、no-pose 与清理

`additive_weight` 和 `layer_blend` 必须在 delta 已混合后相乘，不能在 seed 前混入 running output。例：additive_weight=.5、layer_blend=.25，总有效 weight 为 .125，主手算场景输出位置 **813/112 = 7.258928571429**、scale **39/14 = 2.785714285714**。层0 `disable_multilayer` 继续屏蔽 additive 层输出，基层不变。

- layer weight=0时只跳过可见采样，三项 time/priority/event 和完成判断继续。
- 预淡出 no-pose 时旧 time 冻结，第二、第三项 time/priority/event 继续；inactive/layer_blend0保持，3→2→1不复活。
- 普通顺序 FIFO、no-pose、locomotion 清理和旧 additive/crossfade 未寻址骨骼回归保持。

## 7. TDD 设计

先修改现有 `test_animation`，在第三项 additive 仍被拒绝时取得 RED，再实现最小路径。新增 CTest 注册为0；隔离树已实测基线 focused **5/5（0.04秒）**、animation **145/145**、locomotion **10/10**、AIM **5/5**，CTest 注册 **704**。

新增七个现有测试可执行体内的用例：

1. **激活、首次扩容OOM与第四项拒绝**：第三项成功且 active_count=3，首次扩容 OOM 完整原子，第四项和普通 FIFO 拒绝；override 第四项仍成功。
2. **477/56、25/7手算、独立time/TRS/event与提升**：验证 weights、位置/scale/nlerp、第三项 time/event 和3→2→1提升元数据。
3. **当前/第二/第三项缺失使用 neutral seed**：分别锁定44/7、465/56、473/56及对应scale，验证第三项 time 不被 NULL clip 阻断；当前或第二项缺失时继续验证第三项 event。
4. **zero-weight和预淡出**：不可见时三项继续，no-pose不提前提升、不复活，提升保留淡出状态。
5. **第三项loop/reverse-wrap和完整周期**：第三项事件正反向绕回、完整周期和active_count保持3。
6. **additive_weight/layer_blend与multilayer**：总 weight .125时输出813/112和39/14，层0禁用multilayer后 additive 输出消失且基层不变。
7. **零/负transition time与反向dt**：负duration默认1秒，零duration下限，所有 weight/time 有限且提升一次。

原第三项 additive 激活拒绝断言迁移为第四项拒绝，保留旧 override 激活与所有既有回归。至少实际执行并恢复以下十三类变异：

1. 保留第三项 additive 激活拒绝。
2. 第三项错误从 `state->local_*` seed，导致未寻址骨骼重复叠加。
3. 三项不归一化或漏乘 `1-p2`。
4. 第三项 time 不推进。
5. 漏第三项事件。
6. 一帧连续提升两项或 p1<1提前提升。
7. 提升丢第三项 time/speed/loop/priority/weight/trans_time。
8. 第三项 clip 缺失时跳过 neutral seed/weight。
9. no-pose 第三项停止或复活。
10. 接受第四项 additive。
11. 第三项扩容 OOM 预提交 pointer/capacity/count 或旧尾内容。
12. additive_weight/layer_blend顺序或 multilayer gate 错用。
13. 零duration产生 NaN/Inf 或反向dt未使用 `fabs(dt)`。

所有临时变异或探针必须精确恢复，并再次确认生产及正式测试无临时 diff；逐轮日志保留到独立审查完成，无效探针结果不得计入证据。对当前变异在数学或实现上天然不敏感的断言应明确记录为 PASS 不变量，不得冒充 RED；必须用附加场景或独立子变异取得能观察目标行为的证据，而不是要求每个字段在同一变异中都失败。

## 8. 验证、文档与开放边界

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。普通基线704、fuzz37，新增注册0；实际结果不预写。若新增七个用例且无其他变化，animation预期152项，但最终只记录真实输出。

同步八份当前文档及 `test_status_ledger.py`，新增第97个 delivered“Cry兼容三项活动additive transition”，使用生产提交首次引入的 `engine/src/animation/animation.c` 中 `if (L->mode == ANIM_BLEND_ADDITIVE && L->queued_tail_count > 0u) return false;` 源锚点；`cryengine_parity.md` 新增 `CRY-ANIM-THREE-ACTIVE-ADDITIVE-001`，只写 source-derived + unit/CTest。14 open、32 kept 和9个合同文档不变。合同-only RED必须只有缺失该交付行，不能使用历史 anchor 或修改验证器。

仍开放：四至八项 additive 活动、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。网络与 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 不修改，QNX 暂停且不读取连接凭据，长期 goal 不因此 complete。

## 9. Phase A 与独立 whole-branch 审查实测（2026-12-30）

- 验证基线为 `a783bdf9cf7813f53ea3e3c4dd2ec0c742166b11`，Clang **23.1.6**。ASan+UBSan+显式LSan focused **5/5 PASS（0.16秒）**，直接animation **152/152**、locomotion **10/10**、AIM **5/5**；TSan **3/3 PASS（0.06秒）**。无sanitizer诊断，未关闭LSan。
- 默认all构建成功；未过滤CTest **704 registered = 700 PASS + 4 SKIP + 0 FAIL（774.65秒）**，独立fuzz **37/37 PASS（6.64秒）**，七项合同 **7/7 PASS（184.42秒）**。SKIP为D3D12依赖门和三个core_app NM能力合同，不计执行PASS；既有Lua `tmpnam`链接警告保留。原始日志和逐命令耗时在 `build-a3additive-task3-logs/phase-a/` 及Task 3 report。
- 独立whole-branch审查在同一SHA给出 **Ready to merge Yes**，无Critical、Important或新增Minor。三个deferred Minor均为非阻塞assertion-hardening或既有Lua警告，本切片不修改。审查覆盖既定生产路径、旧行为、十三类变异和97-row台账；archive/clean、合并复验、远端CI、真实GPU和实体机仍须分别以实际证据记录。

## 10. 最终交付、archive/clean、合并与远端收据（2026-12-30）

- Task 1生产SHA为 `72fa4f869df48b1df9f4805d00f2e6b532448eb5`，独立审查/Task 2 SHA为 `a783bdf9cf7813f53ea3e3c4dd2ec0c742166b11`，validation/最终功能交付SHA为 `13c72b05d04ac6b57f105311afd670e46d72ebf1`。Phase A与whole-branch结论见第9节；validation后七项合同 **7/7 PASS（194.34秒）**。
- 精确HEAD archive无 `.git`，`core_app`构建成功，identity `13c72b05d04a`，compat/config注册 **0，不是PASS**。同HEAD clean nested-`r` identity相同，compat/config **2/2 PASS（190.53秒）**；三个固定临时目录已删除，原始日志保留。
- 主工作树从 `814094ff` ordinary fast-forward到 `13c72b05`，focused+七项合同 **12/12 PASS（191.87秒）**，直接animation **152/152**、locomotion **10/10**、AIM **5/5**。普通推送后 `ls-remote` 与本地完整SHA一致，未rebase、未强推。
- 主CI run `52733228436` 为 **completed/failure**，28 jobs为 **21 success + 4 cancelled + 3 skipped + 0 failed job**。Snowflake `163207761449`、Cocoa/MoltenVK `163207761530`、macOS Redis `163207761588`、native Metal `163207761751` 均零步骤cancelled，**NOT RUN**；Steam Deck `163207762899`、主CI Proton reference `163207763058`、Windows D3D12 GPU-runtime `163207764353` 均零步骤skipped，不计PASS。
- 独立Windows run `52733228451`、job `163207759930` 和独立Proton run `52735298303`、job `163214754258` 均为 **completed/success**，实际执行各自合同、WARP或Proton/vkd3d及receipt步骤；Real GPU为placeholder，WARP/Proton/lavapipe均不冒充真实GPU。H1未触发QUIC，**NOT RUN**；主CI Windows GPU job `163207761397` 仅发出UNAVAILABLE receipt，iOS `163207761611` 仅Simulator build/verify。实际run/job/step JSON在 `build-a3additive-task3-logs/steps-4-6/`。
- 本切片仍只交付三项活动ADDITIVE；第8节全部开放边界保持，长期goal不complete。本收据提交自身的CI不循环等待或追加。
