# Animation 五项活动 Override Transition 设计

日期：2026-12-30
状态：已实施、独立审查并普通推送。
基线：`1a3c55826293588629db67eaf300dbe15ca394f8`。

## 1. 目标与参考证据

本切片把最多四项活动 Override Transition 扩为最多五项，保持现有 `anim_layer_queue_transition` API、公开结构布局、二至四项行为和普通顺序 FIFO，不同时跳到八项。第五项具有独立 time/speed/loop/event、priority/weight 和真实 TRS 采样。

参考仍为 CryENGINE v3.1.2 Build 1742：

- `AnimationBase.h:24` 的八项活动上限，本切片只交付五项。
- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立 priority 及 trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放所有先前项，再分别 shaping 和归一化。
- `CommandBuffer_Create.cpp:176-238` 连续活动项均建立播放命令。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0 标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。

## 2. 方案比较

1. **采用：第五项存入 `queued_tail[2]`，保留既有二、三、四项分支。** 复用 `AnimQueuedClip` 元数据和原子扩容，提升时左移 tail；旧公式与浮点运算顺序不变，回归面最小。
2. 立即把活动队列泛化到八项。会同时改写所有既有权重、采样和提升路径，范围及浮点回归风险过大，不采用。
3. 在 `AnimationLayer` 增加第五项专用字段。改变公开布局且不可扩展，后续仍需重写，不采用。

## 3. 数据布局、激活与原子拒绝

`AnimQueuedClip` 已包含第五项所需的全部字段：

```c
f32 time;
f32 transition_priority;
f32 transition_weight;
f32 transition_time;
bool transition_active;
```

本切片不改变公开结构布局、动态 FIFO 所有权或容量复用策略。

当内联第二项已经活动时：

- `queued_tail_count==0` 沿用第三项激活，写 tail 0；`count==1 && tail[0].transition_active` 沿用第四项激活，写 tail 1。
- 只有 `count==2 && tail[0].transition_active && tail[1].transition_active` 才允许第五项；当前 mode 必须为 OVERRIDE，同层无 crossfade，transition_time 必须有限。
- 第五项通过既有 `grow_queued_tail` 原子扩容后写 tail 2，`time/priority/weight` 为0，`transition_time` 保存原始有限参数，`transition_active=true`。
- 成功后 queue count/active count 为5；第六项、已有额外 tail、其他冲突调用和普通 `anim_layer_queue_clip` 均原子失败。

此前激活形成的默认容量通常已能容纳第五项，因此普通第五项激活不得无谓 realloc，指针和 capacity 保持不变。测试另将逻辑 capacity 设为当前 count 2，以覆盖第五项确实需要扩容时的 OOM：完整 state、旧指针/capacity/内容均不得改变，恢复后第五项可成功。原子性快照必须深复制 tail 字节，不能浅复制 `AnimBlendState` 后比较指针别名。

`anim_layer_queue_active_count` 在当前项和内联第二项之外，分别统计有效 tail 0/tail 1/tail 2 活动项，最大为5。普通顺序尾项的 `transition_active` 为0，不计入活动数。

既有空层首项及二至四项激活规则不变；原“四项后的第五项拒绝”测试改为锁定普通 FIFO 冲突，第六项拒绝由五项测试接管。

## 4. Priority 与五项权重

第二、第三、第四、第五项 priority 分别为 p1、p2、p3、p4，各自按自己的 trans time 和 `fabs(dt)` 推进并 clamp [0,1]；负 time 默认1秒，0使用0.0001下限。

五项原始权重：

```text
raw0 = (1-p1)(1-p2)(1-p3)(1-p4)
raw1 = p1(1-p2)(1-p3)(1-p4)
raw2 = p2(1-p3)(1-p4)
raw3 = p3(1-p4)
raw4 = p4
```

分别执行既有 shaping：

```text
S(w) = (clamp(w,0,1)-0.5)/(0.5+2*(w-0.5)^2)+0.5
weight_i = S(raw_i) / sum(S(raw_0..4))
```

结果写回当前 `transition_weight`、内联 `queued_transition_weight`、tail 0、tail 1 和 tail 2 的 `transition_weight`。只有有效第五项进入新分支；无第五项时严格执行现有二至四项公式和运算顺序，不得提前 advance 不存在的 p4。

手算 p1=p2=p3=p4=0.5：

```text
raw      = 1/16, 1/16, 1/8, 1/4, 1/2
shaped   = 1/226, 1/226, 1/50, 1/10, 1/2
sum      = 3553/5650
weights  = 25/3553, 25/3553, 113/3553, 565/3553, 2825/3553
```

常量姿态4/8/12/16/20输出 **67196/3553 = 18.912468336617**（测试使用合理浮点容差）。另一手算 p1=p2=p3=1、p4=0.25：raw 为0/0/0/0.75/0.25，权重为0/0/0/0.9/0.1，常量姿态输出 **16.4**，当前队首 weight 为0。

## 5. 独立时间、事件、TRS 与缺失 clip

五项分别 lookup 自己的 clip/duration，按各自 time/speed/loop 推进，并使用共享事件 helper 处理正向、反向、loop-wrap 和完整周期。第五项在正常、zero-weight 和预淡出 no-pose 路径都必须推进；zero-weight 只跳过不可见采样。

位置和缩放按五个归一化 weight 求加权和。旋转沿用累计 weight 归一化 nlerp：加入第五项时，累计基数为 `w0+w1+w2+w3`，插值比例为 `w4/(w0+w1+w2+w3+w4)`。无第五项时不得改变二至四项结果。

第五项数组始终从 `state->local_*` seed，仅 clip 有效时采样，并无条件按 weight 累计；clip 缺失不得跳过第五项贡献。第二、第三或第四项缺失时，第五项仍必须独立采样并触发事件，缺失项继续沿用现有 seeded-pose 语义。

至少使用第五项时间变化的平移/缩放/旋转 clip，证明不是固定 time=0 采样。手算场景：当前至第四项为常量4/8/12/16、identity 旋转、scale1；第五项 time=.5 采样为平移18、scale2、90°Z，weights 为25/3553、25/3553、113/3553、565/3553、2825/3553：

- 位置 **61546/3553 = 17.322262876442**，scale **6378/3553 = 1.795102730087**。
- 前四项累计 weight 为728/3553，第五项 nlerp 比例为2825/3553；归一化 z/w 约为 **0.59113665/0.80657142**，不得误用 slerp。

缺失 clip 手算至少覆盖：

1. 第二项缺失：当前4、第二项 seed 0、第三项12、第四项16、第五项20，输出 **66996/3553**。
2. 第三项缺失：当前4、第二项8、第三项 seed 0、第四项16、第五项20，输出 **65840/3553**。
3. 第四项缺失：当前4、第二项8、第三项12、第四项 seed 0、第五项20，输出 **58156/3553**。
4. 第五项缺失：基层位置2、90°Z、scale2，层2当前4、第二项8、第三项12、第四项16，第五项99缺失；位置 **16346/3553 = 4.600619195046**、scale **6378/3553**，旋转 z/w 与上述累计 nlerp 相同。

前三种场景都必须断言第五项 time 和事件独立推进，不能只在输出恰好可见时证明采样。五项采样后再进入既有 layer weight、mask、additive_weight、multilayer 和 layer_blend 路径；additive 活动模式仍拒绝。

## 6. 每次求值最多移除一个队首

当前帧先完成五项 priority/time/event 和加权采样，再沿用：

```text
transition_done = 当前 transition_weight==0
                  或（当前active、非loop、有效duration>0且到尾）
```

正常、zero-weight 和 no-pose 路径每层只记录一个 `promote_mask` 位，活动状态不走普通顺序 FIFO 的完成条件。

### 五项到四项

提升时：

1. 保存旧第二项 clip/speed/loop/time 作为下一当前项。
2. 保存 tail 0第三项、tail 1第四项和 tail 2第五项的全部 POD 元数据。
3. 清逻辑队列并复用 `play_current`，恢复旧第二项 time 和旧 inactive/layer_blend/layer_blend_time。
4. 将第三项全部元数据移入内联槽。
5. 将第四项完整 `AnimQueuedClip` 左移到 tail 0，第五项完整左移到 tail 1，`queued_tail_count=2`。
6. 当前 `transition_weight=1`，count/active_count 为4；tail pointer/capacity 保留。

不得在一帧内继续移除旧第三项。后续四到三、三到二、二到一沿用既有路径；p1=p2=p3=p4=1时，四次独立求值分别留下旧第二至第五项、第三至第五项、第四至第五项、仅第五项。每次先完成当帧采样，不得在一次求值内连续提升。

## 7. Zero-weight、no-pose 与预淡出

- layer weight=0时，五项 priority/time/event 和完成判断继续，仅跳过不可见采样。
- 已预淡出层在 layer_blend 到零后，旧 time 冻结，第二至第五项 priority/time/event 继续；no-pose 只允许当前 transition_weight==0时记录提升，不得按普通 FIFO 提前提升。
- 五到四及后续提升都保留旧 inactive/layer_blend/layer_blend_time，不得复活层。
- 普通顺序 FIFO 的 no-pose 行为保持不变。

play/stop/locomotion 通过现有 `queued_tail_count=0` 和内联清理同时清除第三至第五项逻辑状态并保留容量，不需新增公开清理路径；fade/crossfade/additive 冲突拒绝规则不变。

## 8. TDD 设计

先修改现有 `test_animation`/`test_anim_locomotion`，在第五项尚未实现时取得 RED，再实现最小五项路径。新增 CTest 注册为0；隔离树已实测基线 focused **5/5（0.04秒）**、animation **110/110**、locomotion **10/10**、aim **5/5**，CTest 注册 **704**。测试 fixture `g_clips` 先扩为5项以合法访问 clip 4，不等待 sanitizer 发现测试数组越界。

新增七个现有测试可执行体内的用例：

1. **激活、OOM与第六项拒绝**：第五项成功、active_count=5、普通容量复用、强制扩容 OOM 完整深快照原子、第六项和普通 FIFO 拒绝。
2. **67196/3553手算、独立time与四次出队**：验证五个 weight/time，p全部到1后每次求值只移除一个队首，第五项全部元数据在提升中保留。
3. **前四项先完成**：p1=p2=p3=1、p4=.25输出16.4，本帧只移除当前项；后续帧继续单项出队。
4. **第五项TRS与事件**：非零time平移/缩放/旋转、第五项独立事件及正向/反向wrap和完整周期。
5. **zero-weight和预淡出**：不可见时五项继续；no-pose不提前提升、不复活，提升保留淡出状态。
6. **第二/第三/第四项缺失仍采样第五项**：分别锁定66996/3553、65840/3553、58156/3553，以及第五项独立time/event。
7. **第五项缺失使用非空seeded pose**：锁定16346/3553、6378/3553和累计nlerp分量。

原 `animation_four_active_oom_and_fifth_reject` 改名并移除已过时的第五项拒绝断言，保留第四项 OOM、tail 元数据和普通 FIFO 冲突。locomotion 既有清理用例在两个层都建立五项并先断言 active_count=5，再验证 apply 后 count/active=1、tail count=0和旧2.625姿态不变。

至少实际执行并恢复以下十二类变异：

1. 先前项漏乘 `1-p4`。
2. 五项不归一化。
3. 第五项 time 不推进。
4. 漏第五项事件。
5. 一帧连续移除两项。
6. 提升丢第五项 priority/time。
7. 第六项覆盖 tail，深快照必须观察真实 heap 字节。
8. 第五项扩容 OOM 破坏旧状态。
9. no-pose 第五项停止或复活。
10. active_count 漏 tail 2。
11. 第五项缺失时跳过 seeded pose/weight。
12. 第二、第三或第四项缺失时错误阻断第五项采样/event。

兼容性必须保留二至四项手算、完整周期、动态 FIFO、告警、locomotion、16层、255关节和旧 golden。临时变异或探针必须精确恢复，并再次确认生产及正式测试无临时 diff。

## 9. 验证、文档与开放边界

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。普通基线704、fuzz37，新增注册0；实际结果不预写。若新增七个用例且无其他变化，animation预期117项，但最终只记录真实输出。

同步八份当前文档及 `test_status_ledger.py`，新增第92个 delivered“Cry兼容五项活动override transition”，使用生产提交首次引入的 `engine/src/animation/animation.c` 中 `u32 fifth = (L->queued_tail_count > 2u &&` 源锚点；`cryengine_parity.md` 新增对应 source-derived + unit/CTest 条目。14 open、32 kept 和9个合同文档不变。合同-only RED必须只有缺失该交付行，不能用历史四项 anchor 或修改验证器规避。

仍开放：六到八项活动窗口、additive 活动混合、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。网络与 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 不修改，QNX 暂停且不读取连接凭据，长期 goal 不因此 complete。

## 10. 实施、独立审查与本地验证

- 真实提交链为Task 1生产 `00f440e5fd30f47377603a171075bafdc5d07a76`、完成帧time/event及当帧采样修复 `86d0ee8d4ac3cb6ca9daf8bacc4b86ba85565861`、Task 2十二类变异与文档 `eef2cfd9ff97804acc489d2a56c1957ae2c5e829`。第8节七个新增用例全部实现，locomotion既有清理用例扩为两层各五项；第8节十二类定向变异均由Task 2报告记录实际RED并精确恢复。
- 首次即GREEN的历史限制保留：first-four修正测试槽位后的首次有效运行，以及TRS/event、zero/prefade、缺失clip和locomotion首次运行即GREEN，不伪造先行RED，由Task 2定向变异补证。mutation原始脚本/log未保留，现存依据为Task 2报告、正式测试和恢复后静态断言；本validation不声称独立重跑mutation。
- focused **5/5 PASS**；ASan树直接animation **117/117**、locomotion **10/10**、AIM **5/5**，CTest注册保持 **704**。Clang **23.1.6** ASan+UBSan+显式 `ASAN_OPTIONS=detect_leaks=1` focused **5/5 PASS（0.11秒）**、TSan **3/3 PASS（0.04秒）**，均0诊断且未关闭LSan。
- 默认全部目标构建成功；未过滤CTest **704 = 700 PASS + 4 SKIP + 0 FAIL（732.13秒）**，独立fuzz **37/37 PASS（6.48秒）**，七项合同 **7/7 PASS（202.16秒）**。四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行PASS；既有外部Lua `tmpnam`链接警告保留。
- 树半 **92 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **92 rows + 0 findings**。独立whole-branch审查结论 **Ready to merge Yes**，Critical/Important/Minor均无。审查未重跑测试；上述门禁是独立实施者实际run，不冒充审查轮次run。
- 本validation提交不预写精确最终HEAD archive/clean、master合并、推送或远端结果。**六到八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；Snowflake pin保持 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，QNX暂停且不读取连接凭据，长期goal不complete。

## 11. 最终集成、普通推送与远端收据（2026-12-30）

- 提交链为生产 `00f440e5fd30f47377603a171075bafdc5d07a76`、完成帧修复 `86d0ee8d4ac3cb6ca9daf8bacc4b86ba85565861`、Task 2 `eef2cfd9ff97804acc489d2a56c1957ae2c5e829`、validation/功能HEAD `5994ed1bbfa8c7ba6aca9dfc6657f5e1e19bc57d`。Task 1完成帧问题经TDD修复和scoped复审关闭，whole-branch终审无剩余finding。
- 本地focused **5/5**、animation **117/117**、locomotion **10/10**、AIM **5/5**；ASan+UBSan+显式LSan **5/5（0.11秒）**、TSan **3/3（0.04秒）**，0诊断且未关闭LSan；完整 **704 = 700 PASS + 4 SKIP + 0 FAIL（732.13秒）**、fuzz **37/37（6.48秒）**、七项合同 **7/7（202.16秒）**。四个既有SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。首次即GREEN的历史限制和mutation原始脚本/log未保留的证据边界保持第10节原文，不冒充独立mutation重跑。
- Validation文档后七项合同 **7/7 PASS（197.63秒）**。精确HEAD archive `core_app` 构建成功，identity `5994ed1bbfa8`，compat/config注册 **0，不记PASS**；同HEAD clean nested-`r` compat/config **2/2 PASS（197.01秒）**，identity相同，临时目录已删除。
- 主工作树fast-forward后focused+合同 **12/12 PASS（200.42秒）**，直接 **117/117、10/10、5/5**。`1a3c5582..5994ed1b` 普通推送成功，当时 `ls-remote` 与本地完整SHA一致，未强推。树半 **92 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **92 rows + 0 findings**。
- 主CI run `52588940749` 为 **completed/failure**，28 jobs为 **21 success + 4 cancelled + 3 skipped + 0 failed job**，不称全绿。零步骤取消为iOS native Metal `162725061922`、macOS Cocoa/MoltenVK `162725062225`、macOS native Metal `162725062316`、macOS Snowflake `162725062355`，相关验收 **NOT RUN**；arm64/QEMU `162725061712` 本次成功。Windows D3D12 GPU runtime `162725064482`、Steam Deck `162725065228`、Proton reference `162725065874` 均为零步骤skipped，不计PASS。
- 独立Windows run `52588940747`、job `162725061268` 均为 **completed/success**；headless/合同、WARP、push-constant、Agility和artifact上传实际成功，Real GPU只是placeholder。独立Proton run `52592442250`、job `162737140361` 均为 **completed/success**；安装、Proton/vkd3d合同及收据实际成功，不冒充真实GPU。
- Snowflake零步骤cancelled=**NOT RUN**；`5994ed1b` 未触发QUIC=**NOT RUN**。**六到八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；QNX暂停且不读取连接凭据，长期goal不complete。本纯收据提交自身的CI不循环追加文档。
