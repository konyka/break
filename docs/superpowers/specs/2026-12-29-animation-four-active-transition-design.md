# Animation 四项活动 Override Transition 设计

日期：2026-12-29
状态：已实施、独立审查并普通推送。
基线：`5c7bf0efc3f898adf257298cf13222f0a769e63c`。

## 1. 目标与参考证据

本切片把最多三项活动 Override Transition 扩为最多四项，保持现有 `anim_layer_queue_transition` API、公开结构布局、两项/三项行为和普通顺序 FIFO，不同时跳到八项。第四项具有独立 time/speed/loop/event、priority/weight 和真实 TRS 采样。

参考仍为 CryENGINE v3.1.2 Build 1742：

- `AnimationBase.h:24` 的八项活动上限，本切片只交付四项。
- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立 priority 及 trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放所有先前项，再分别 shaping 和归一化。
- `CommandBuffer_Create.cpp:176-238` 连续活动项均建立播放命令。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0 标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。

## 2. 方案比较

1. **采用：第四项存入 `queued_tail[1]`，保留既有二、三分支。** 复用 `AnimQueuedClip` 元数据和原子扩容，提升时左移 tail；旧公式与浮点运算顺序不变，回归面最小。
2. 立即把活动队列泛化到八项。会同时改写所有既有权重、采样和提升路径，范围及浮点回归风险过大，不采用。
3. 在 `AnimationLayer` 增加第四项专用字段。改变公开布局且不可扩展，后续仍需重写，不采用。

## 3. 数据布局、激活与原子拒绝

`AnimQueuedClip` 已包含第四项所需的全部字段：

```c
f32 time;
f32 transition_priority;
f32 transition_weight;
f32 transition_time;
bool transition_active;
```

本切片不改变公开结构布局、动态 FIFO 所有权或容量复用策略。

当内联第二项已经活动时：

- `queued_tail_count==0` 沿用既有第三项激活，写 tail 0。
- `queued_tail_count==1 && queued_tail[0].transition_active` 才允许第四项；当前 mode 必须为 OVERRIDE，同层无 crossfade，transition_time 必须有限。
- 第四项通过既有 `grow_queued_tail` 原子扩容后写 tail 1，`time/priority/weight` 为0，`transition_time` 保存原始有限参数，`transition_active=true`。
- 成功后 queue count/active count 为4；第五项、已有额外 tail、其他冲突调用和普通 `anim_layer_queue_clip` 均原子失败。

第三项首次扩容的默认容量通常已能容纳第四项，因此普通第四项激活不得无谓 realloc，指针和 capacity 保持不变。测试另将逻辑 capacity 设为当前 count 1，以覆盖第四项确实需要扩容时的 OOM：完整 state、旧指针/capacity/内容均不得改变，恢复后第四项可成功。

`anim_layer_queue_active_count` 在当前项和内联第二项之外，分别统计有效 tail 0/tail 1 活动项，最大为4。普通顺序尾项的 `transition_active` 为0，不计入活动数。

既有空层首项、第二项和第三项激活规则不变；原“三项后的第四项拒绝”测试改为锁定普通 FIFO 冲突，第五项拒绝由四项测试接管。

## 4. Priority 与四项权重

第二、第三、第四项 priority 分别为 p1、p2、p3，各自按自己的 trans time 和 `fabs(dt)` 推进并 clamp [0,1]；负 time 默认1秒，0使用0.0001下限。

四项原始权重：

```text
raw0 = (1-p1)(1-p2)(1-p3)
raw1 = p1(1-p2)(1-p3)
raw2 = p2(1-p3)
raw3 = p3
```

分别执行既有 shaping：

```text
S(w) = (clamp(w,0,1)-0.5)/(0.5+2*(w-0.5)^2)+0.5
weight_i = S(raw_i) / sum(S(raw_0..3))
```

结果写回当前 `transition_weight`、内联 `queued_transition_weight`、tail 0 和 tail 1 的 `transition_weight`。只有有效第四项进入新分支；无第四项时严格执行现有两项/三项公式和运算顺序。

手算 p1=p2=p3=0.5：

```text
raw      = 0.125, 0.125, 0.25, 0.5
shaped   = 0.02, 0.02, 0.1, 0.5
weights  = 1/32, 1/32, 5/32, 25/32
```

常量姿态4/8/12/16输出 **14.75**。另一手算 p1=1、p2=1、p3=0.25：raw 为0/0/0.75/0.25，权重为0/0/0.9/0.1，常量姿态输出 **12.4**，当前队首 weight 为0。

## 5. 独立时间、事件、TRS 与缺失 clip

四项分别 lookup 自己的 clip/duration，按各自 time/speed/loop 推进，并使用共享事件 helper 处理正向、反向、loop-wrap 和完整周期。第四项在正常、zero-weight 和预淡出 no-pose 路径都必须推进；zero-weight 只跳过不可见采样。

位置和缩放按四个归一化 weight 求加权和。旋转沿用累计 weight 归一化 nlerp：加入第四项时，累计基数为 `w0+w1+w2`，插值比例为 `w3/(w0+w1+w2+w3)`。无第四项时不得改变两项/三项结果。

第四项数组始终从 `state->local_*` seed，仅 clip 有效时采样，并无条件按 weight 累计；clip 缺失不得跳过第四项贡献。第二项或第三项缺失时，第四项仍必须独立采样，缺失项继续沿用现有 seeded-pose 语义。

至少使用第四项时间变化的平移/缩放/旋转 clip，证明不是固定 time=0 采样。手算场景：当前/第二/第三项为常量4/8/12、identity 旋转、scale1；第四项 time=.5 采样为平移14、scale2、90°Z，weights 为1/32、1/32、5/32、25/32：

- 位置 **211/16 = 13.1875**，scale **57/32 = 1.78125**。
- 前三项累计 weight 为7/32，第四项 nlerp 比例为25/32；归一化 z/w 为 **0.58234495/0.81294179**，不得误用 slerp。

缺失 clip 手算至少覆盖：

1. 第二项缺失：当前4、第二项 seed 0、第三项12、第四项16，输出 **29/2**。
2. 第三项缺失：layer 0 初始输出 seed 为0，当前4、第二项8、第四项16，输出 **103/8**。
3. 第四项缺失：基层位置2、90°Z、scale2，层2当前4、第二项8、第三项12，第四项99缺失；位置 **61/16 = 3.8125**、scale **57/32**，旋转 z/w **0.58234495/0.81294179**。

四项采样后再进入既有 layer weight、mask、additive_weight、multilayer 和 layer_blend 路径；additive 活动模式仍拒绝。

## 6. 每次求值最多移除一个队首

当前帧先完成四项 priority/time/event 和加权采样，再沿用：

```text
transition_done = 当前 transition_weight==0
                  或（当前active、非loop、有效duration>0且到尾）
```

正常、zero-weight 和 no-pose 路径每层只记录一个 `promote_mask` 位，活动状态不走普通顺序 FIFO 的完成条件。

### 四项到三项

提升时：

1. 保存旧第二项 clip/speed/loop/time 作为下一当前项。
2. 保存 tail 0 第三项和 tail 1 第四项的全部 POD 元数据。
3. 清逻辑队列并复用 `play_current`，恢复旧第二项 time 和旧 inactive/layer_blend/layer_blend_time。
4. 将第三项全部元数据移入内联槽。
5. 将第四项完整 `AnimQueuedClip` 左移到 tail 0，`queued_tail_count=1`。
6. 当前 `transition_weight=1`，count/active_count 为3；tail pointer/capacity 保留。

不得在一帧内继续移除旧第三项。三项到两项、两项到一项沿用既有路径；p1=p2=p3=1时，第一次求值移除旧第一项并留下旧第二/第三/第四项，第二次移除旧第二项并留下旧第三/第四项，第三次才留下旧第四项单独活动。每次先完成当帧采样，不得在一次求值内连续提升。

## 7. Zero-weight、no-pose 与预淡出

- layer weight=0时，四项 priority/time/event 和完成判断继续，仅跳过不可见采样。
- 已预淡出层在 layer_blend 到零后，旧 time 冻结，第二、第三、第四项 priority/time/event 继续；no-pose 只允许当前 transition_weight==0时记录提升，不得按普通 FIFO 提前提升。
- 四项到三项及后续提升都保留旧 inactive/layer_blend/layer_blend_time，不得复活层。
- 普通顺序 FIFO 的 no-pose 行为保持不变。

play/stop/locomotion 通过现有 `queued_tail_count=0` 和内联清理同时清除第三、第四项逻辑状态并保留容量，不需新增公开清理路径；fade/crossfade/additive 冲突拒绝规则不变。

## 8. TDD 设计

先修改现有 `test_animation`/`test_anim_locomotion`，在第四项尚未实现时取得 RED，再实现最小四项路径。新增 CTest 注册为0；当前基线为 focused 4/4、animation 96/96、locomotion 10/10，实际结果不预写。

新增七个现有测试可执行体内的用例：

1. **激活、OOM与第五项拒绝**：第四项成功、active_count=4、普通容量复用、强制扩容 OOM 完整原子、第五项和普通 FIFO 拒绝。
2. **14.75手算、独立time与三次出队**：验证四个 weight/time，p全部到1后每次求值只移除一个队首，第四项全部元数据在提升中保留。
3. **前两项先完成**：p1=1、p2=1、p3=.25输出12.4，本帧只移除当前项；后续帧继续单项出队。
4. **第四项TRS与事件**：非零time平移/缩放/旋转、第四项独立事件及正向/反向wrap和完整周期。
5. **zero-weight和预淡出**：不可见时四项继续；no-pose不提前提升、不复活，提升保留淡出状态。
6. **第二/第三项缺失仍采样第四项**：分别锁定29/2和103/8，第四项time和事件独立推进。
7. **第四项缺失使用非空seeded pose**：锁定61/16、57/32和累计nlerp分量。

原 `animation_three_active_oom_and_fourth_reject` 改名并移除已过时的第四项拒绝断言，保留第三项 OOM、tail 0 元数据和普通 FIFO 冲突。locomotion 既有清理用例在两个层都建立四项并先断言 active_count=4，再验证 apply 后 count/active=1、tail count=0和旧2.625姿态不变。

至少实际执行并恢复以下变异：漏乘 `1-p3`、四项未归一化、第四项 time 不推进、漏第四项事件、一帧移除两项、提升丢第四项 priority/time、第五项覆盖、第四项扩容 OOM 破坏旧状态、no-pose 第四项停止或复活、active_count 漏 tail 1、第四项缺失时跳过 seeded pose。

兼容性必须保留两项/三项手算、完整周期、动态 FIFO、告警、locomotion、16层、255关节和旧 golden。

## 9. 验证、文档与开放边界

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。普通基线703、fuzz37，新增注册0；实际结果不预写。

同步八份当前文档及 `test_status_ledger.py`，新增第91个 delivered“Cry兼容四项活动override transition”，使用 `engine/src/animation/animation.c` 的 `u32 fourth = (L->queued_tail_count > 1u &&` 源锚点；`cryengine_parity.md` 新增对应 source-derived + unit/CTest 条目。14 open、32 kept 和9个合同文档不变。

仍开放：五到八项活动窗口、additive 活动混合、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。网络与 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 不修改，QNX 暂停且不读取连接凭据，长期 goal 不因此 complete。

## 10. 实施、独立审查与整合验证

- 生产提交为 `6a201d32ee987be17bd087ed7b0679b1f521dfa4`；Task 2测试补强为 `1d0c8528d3496746b4850bc300c4a48c0e9ce570`，Task 3测试容量修复为 `17ecd6f2c5505f10c0311b79fe56ca5a375858d6`，`g_clips` 保持4项容量。
- 旧基线独立whole-branch审查完整读取1210行diff，Ready to merge，Critical/Important/Minor均无。该审查未新增构建或测试；修复后ASan/UBSan/显式LSan **4/4**、直接animation **103/103** 和locomotion **10/10** 是调用方确认的同内容证据，不计作审查轮次新run。旧基线703项及720.11秒只作历史。
- 普通merge为 `5d51cf27a88d37c665538ca1ff238ab40fff06fc`，父提交为 `17ecd6f2c5505f10c0311b79fe56ca5a375858d6` 与 `9e1155ae85a2a126b9df7f205bafc12e07b697b2`，未rebase。两个预期文档冲突均完整保留双方章节；代码同时保留远端FIFO/多圈事件/高关节IK与本分支四项活动。
- 合并后普通focused **5/5**，直接animation **110/110**、locomotion **10/10**、aim **5/5**，CTest注册 **704**；14.75/12.4、多圈事件、高关节IK与零weight FIFO均通过。ASan/UBSan/显式LSan **5/5（0.11秒）**、TSan **3/3（0.04秒）**，0诊断且 `detect_leaks=1` 未关闭。
- 默认全部目标构建 **PASS（18.43秒）**；未过滤完整CTest **704 = 700 PASS + 4 SKIP + 0 FAIL（725.61秒）**。独立fuzz配置/构建 **1.45/11.84秒**，fuzz **37/37（7.02秒）**；七项合同 **7/7（187.03秒）**，compat **51.25秒**、config **187.02秒**。四个SKIP为D3D12依赖门和三个core_app NM能力合同。
- 本validation提交不预写精确最终HEAD archive/clean、合并到master、推送或远端结果。五到八项活动窗口、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放；QNX暂停且不读取连接凭据，长期goal不complete。

## 11. 最终整合、普通推送与远端收据（2026-12-29）

- 提交链：生产 `6a201d32ee987be17bd087ed7b0679b1f521dfa4`，测试补强 `1d0c8528d3496746b4850bc300c4a48c0e9ce570`，fixture修复 `17ecd6f2c5505f10c0311b79fe56ca5a375858d6`，首次普通merge `5d51cf27a88d37c665538ca1ff238ab40fff06fc`，计数修复 `28e726f55d18d6a8e6045a207dca44a8c65e9f52`，最终普通merge/功能HEAD `f65ab34c969f87be802a0833363bd6acd694dbb8`。原Minor经独立scoped复审为 **ADDRESSED**，无剩余Critical/Important/Minor。
- `5d51cf27` 组合树历史实测为focused **5/5**、animation **110/110**、locomotion **10/10**、aim **5/5**；ASan/UBSan/显式LSan **5/5（0.11秒）**、TSan **3/3（0.04秒）**0诊断；fuzz **37/37（7.02秒）**；七项合同 **7/7（187.03秒）**，validation文档后 **7/7（195.51秒）**。这些不是 `f65ab34c` 的重跑结果。
- `f65ab34c` 默认完整构建成功，未过滤CTest **704 = 700 PASS + 4 SKIP + 0 FAIL（727.45秒）**；SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。主工作树fast-forward后focused+合同 **12/12（182.51秒）**，直接 **110/110、10/10、5/5**，台账 **91 delivered + 14 open + 32 kept + 9 documents，0 findings**。
- 精确HEAD archive `core_app` 构建成功，identity `f65ab34c969f`，compat/config注册0不记PASS；同HEAD clean nested-`r` identity相同，compat/config **2/2（182.67秒，48.97/182.66秒）**，固定临时目录已删除。`f779a1f2..f65ab34c` 普通推送成功，当时 `ls-remote` 与本地完整SHA一致，未强推。
- 主CI run `52553295986` 为 **completed/failure**，28 jobs为 **19 success + 6 cancelled + 3 skipped + 0 failed job**，不称全绿。零步骤取消为macOS Cocoa/MoltenVK `162601001308`、Snowflake `162601001415`、macOS native Metal `162601001497`、macOS Redis `162601001503`、iOS native Metal `162601001585`；arm64/QEMU `162601001459` 在Build arm64 targets步骤cancelled，confirm objects和QEMU skipped，相关验收NOT RUN且不归因产品失败。Proton reference `162601003541`、Steam Deck `162601004104`、Windows D3D12 GPU runtime `162601004281` 均为零步骤skipped，不计PASS。
- Windows run `52553296157`、job `162601000224` 为 **completed/success**，headless/合同、WARP runtime、push-constant、Agility及artifact上传实际成功，Real GPU只是placeholder。Proton run `52556359405`、job `162611736021` 为 **completed/success**，安装、Proton/vkd3d合同和收据实际成功，不冒充真实GPU。Snowflake零步骤cancelled=NOT RUN；`f65ab34c` 未触发QUIC Weak Network=NOT RUN。
- 五到八项、additive、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放；QNX暂停且不读取凭据，长期goal不complete。本纯收据提交自身的CI不循环追加。
