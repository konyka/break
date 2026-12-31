# Animation 八项活动 Override Transition 设计

日期：2026-12-30
状态：已实施、独立审查并普通推送。
基线：`f9bbb706a9d30dba0f4c366e6b6fd39539f778c9`。

## 1. 目标与参考证据

本切片把最多七项活动 Override Transition 扩为 Cry 参考上限的八项，保持现有 `anim_layer_queue_transition` API、公开结构布局、二至七项行为和普通顺序 FIFO，第九项原子拒绝。第八项具有独立 time/speed/loop/event、priority/weight 和真实 TRS 采样。达到八项活动上限不等于完成 additive、复杂 flags、deferred queue、动态参考差分或完整 CryENGINE parity。

参考仍为 CryENGINE v3.1.2 Build 1742：

- `AnimationBase.h:24` 的八项活动上限，本切片达到该上限，第九项不得激活。
- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立 priority 及 trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放所有先前项，再分别 shaping 和归一化。
- `CommandBuffer_Create.cpp:176-238` 连续活动项均建立播放命令。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0 标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。

## 2. 方案比较

1. **采用：第八项存入 `queued_tail[5]`，保留既有二至七项分支。** 复用 `AnimQueuedClip` 元数据和原子扩容，提升时左移 tail；旧公式与浮点运算顺序不变，回归面最小。
2. 把二至八项一次性泛化重写。会同时改写所有既有权重、采样和提升路径，范围及浮点回归风险过大，不采用。
3. 在 `AnimationLayer` 增加第八项专用字段。改变公开布局且不必要，不采用。

## 3. 数据布局、激活、容量与原子拒绝

`AnimQueuedClip` 已包含第八项所需的 `time/transition_priority/transition_weight/transition_time/transition_active`。本切片不改变公开结构布局、动态 FIFO 所有权或容量复用策略。

当内联第二项已经活动时：

- count 0至 count 3分别沿用第三至第六项激活；count 4且 tail 0..3均 active沿用第七项激活。
- 只有 `count==5 && tail[0..4].transition_active` 才允许第八项；当前 mode 必须为 OVERRIDE，同层无 crossfade，transition_time 必须有限。
- 第八项通过既有 `grow_queued_tail` 检查后写 tail 5，`time/priority/weight` 为0，`transition_time` 保存原始有限参数，`transition_active=true`。
- 成功后 queue count/active count 为8；第九项、已有额外 tail、其他冲突调用和普通 `anim_layer_queue_clip` 均原子失败。

第七项已将默认 capacity 扩到8，因此普通第八项 `count==5` 必须直接复用 pointer/capacity。激活前注入“下一次 realloc 必然失败”仍应成功，证明没有无谓分配；不得要求 realloc 后指针改变或保持不变之外的新分配策略。

测试另将逻辑 capacity 设为当前 count 5，强制第八项扩容：注入 OOM 时完整 state、旧指针/capacity和五项深尾字节均不得改变；恢复后第八项成功且按既有策略扩到10。原子性快照必须深复制 tail 字节，不能浅复制 `AnimBlendState` 后比较指针别名。

`anim_layer_queue_active_count` 分别统计当前、内联第二项及有效 tail 0/tail 1/tail 2/tail 3/tail 4/tail 5，最大为8。普通顺序尾项的 `transition_active` 为0，不计入活动数。原“七项后的第八项拒绝”测试改为锁定普通 FIFO 冲突，第九项拒绝由八项测试接管。

普通 FIFO 兼容必须覆盖：连续加入八个普通 clip 后 count 为8、tail_count 为6且 tail 5存在，active_count 仍只能为1；不得把 tail 5的物理存在误当成第八个活动 transition。

## 4. Priority 与八项权重

第二至第八项 priority 分别为 p1、p2、p3、p4、p5、p6、p7，各自按自己的 trans time 和 `fabs(dt)` 推进并 clamp [0,1]；负 time 默认1秒，0使用0.0001下限。

八项原始权重：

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

分别执行既有 shaping：

```text
S(w) = (clamp(w,0,1)-0.5)/(0.5+2*(w-0.5)^2)+0.5
weight_i = S(raw_i) / sum(S(raw_0..7))
```

结果写回当前、内联第二项和 tail 0..5 的 `transition_weight`。只有有效第八项进入新分支；无第八项时严格执行现有二至七项公式和运算顺序，不得提前 advance 不存在的 p7。

八项分支的 raw、shaping、sum 和归一化除法必须使用 double 中间精度，最终才写回 f32 weight；二至七项继续使用既有 f32 helper 和运算顺序。`transition_shape` 原函数不得为八项复用 float 消减路径，可新增仅本分支使用的 `transition_shape_f64` 静态 helper。独立 double 验算 `.25^7` 的 shaped 值必须大于0，不得让当前项被错误归零。

数值修复不得给 `transition_done` 增加 `queued_transition_priority==1` 或任何额外完成条件。若 p1<1 而后续 priority 已使 raw0 精确为0，当前项仍必须按原合同在本帧出队；同时，`.25^7` 场景因 shaped>0 不得提前出队。两个方向都必须有正常可见和 no-pose 回归，不能只覆盖所有 priority 同步完成的场景。

手算 p1=p2=p3=p4=p5=p6=p7=0.5：

```text
raw      = 1/128, 1/128, 1/64, 1/32, 1/16, 1/8, 1/4, 1/2
shaped   = 1/16130, 1/16130, 1/3970, 1/962, 1/226, 1/50, 1/10, 1/2
sum      = 544567641814/870138535825
weights  = 107890705/1089135283628, 107890705/1089135283628,
           438356945/1089135283628, 1809019825/1089135283628,
           7700341025/1089135283628, 34805541433/1089135283628,
           174027707165/1089135283628, 870138535825/1089135283628
```

常量姿态4/8/12/16/20/24/28/32输出 **8435512012728/272283820907 = 30.980584834709**（测试使用合理浮点容差）。另一手算 p1=p2=p3=p4=p5=p6=1、p7=0.25：raw 为0/0/0/0/0/0/0.75/0.25，权重为0/0/0/0/0/0/0.9/0.1，常量姿态输出 **28.4**，当前队首 weight 为0。

## 5. 独立时间、事件、TRS 与缺失 clip

八项分别 lookup 自己的 clip/duration，按各自 time/speed/loop 推进，并使用共享事件 helper 处理正向、反向、loop-wrap 和完整周期。第八项在正常、zero-weight 和预淡出 no-pose 路径都必须推进；zero-weight 只跳过不可见采样。旧首项完成帧同样先推进第八项 time/event并采样，再记录单次提升，禁止以当前 `transition_weight==0` 冻结第八项。

位置和缩放按八个归一化 weight 求加权和。旋转沿用累计 weight 归一化 nlerp：加入第八项时，累计基数为 `w0+w1+w2+w3+w4+w5+w6`，插值比例为 `w7/(w0+w1+w2+w3+w4+w5+w6+w7)`。无第八项时不得改变二至七项结果。

第八项数组始终从 `state->local_*` seed，仅 clip 有效时采样，并无条件按 weight 累计；clip 缺失不得跳过第八项贡献。第二至第七项任一缺失时，第八项仍必须独立采样并触发事件，缺失项继续沿用现有 seeded-pose 语义。

手算 TRS 场景：当前至第七项为常量4/8/12/16/20/24/28、identity 旋转、scale1；第八项 time=.5 采样为平移30、scale2、90°Z，weights 同上：

- 位置 **2285840784233/77795377402 = 29.382732760857**，scale **1959273819453/1089135283628 = 1.798926036926**。
- 前七项累计 weight 为218996747803/1089135283628，第八项 nlerp 比例为870138535825/1089135283628；归一化 z/w 约为 **0.59354285/0.80480239**，不得误用 slerp。
- 第二次 `dt=.5` 后所有 priority 到1，第八项仍须推进到time 1，完成帧输出32、scale3、180°Z并触发 `eighth_complete_mid@0.75`，随后仅提升为七项。

缺失 clip 手算至少覆盖：

1. 第二项缺失：当前4、第二项 seed 0、其余12/16/20/24/28/32，输出 **8435296231318/272283820907**。
2. 第三项缺失：当前4/8、第三项 seed 0、其余16/20/24/28/32，输出 **8434196941893/272283820907**。
3. 第四项缺失：当前4/8/12、第四项 seed 0、其余20/24/28/32，输出 **8428275933428/272283820907**。
4. 第五项缺失：当前4/8/12/16、第五项 seed 0、其余24/28/32，输出 **8397010307603/272283820907**。
5. 第六项缺失：当前4/8/12/16/20、第六项 seed 0、其余28/32，输出 **8226678764130/272283820907**。
6. 第七项缺失：当前4/8/12/16/20/24、第七项 seed 0、第八项32，输出 **7217318062573/272283820907**。
7. 第八项缺失：基层位置2、90°Z、scale2，层2当前4/8/12/16/20/24/28，第八项99缺失；位置 **545563712583/77795377402 = 7.012803726934**、scale **1959273819453/1089135283628**，旋转 z/w 与上述累计 nlerp 相同。

前六种场景都必须断言第八项 time 和事件独立推进。八项采样后再进入既有 layer weight、mask、additive_weight、multilayer 和 layer_blend 路径；additive 活动模式仍拒绝。

## 6. 每次求值最多移除一个队首

当前帧先完成八项 priority/time/event 和加权采样，再沿用 `transition_done = 当前 transition_weight==0 或（当前active、非loop、有效duration>0且到尾）`。正常、zero-weight 和 no-pose 路径每层只记录一个 `promote_mask` 位，活动状态不走普通顺序 FIFO 的完成条件。

八项到七项提升时：

1. 保存旧第二项 clip/speed/loop/time 作为下一当前项。
2. 保存 tail 0第三项、tail 1第四项、tail 2第五项、tail 3第六项、tail 4第七项和 tail 5第八项的全部 POD 元数据。
3. 清逻辑队列并复用 `play_current`，恢复旧第二项 time 和旧 inactive/layer_blend/layer_blend_time。
4. 将第三项全部元数据移入内联槽。
5. 第四至第八项分别完整左移到 tail 0/tail 1/tail 2/tail 3/tail 4，`queued_tail_count=5`。
6. 当前 `transition_weight=1`，count/active_count 为7；tail pointer/capacity 保留。

后续七到六、六到五、五到四、四到三、三到二、二到一沿用既有路径；所有 priority 到1时，七次独立提升分别留下旧第二至第八项、第三至第八项、第四至第八项、第五至第八项、第六至第八项、第七至第八项、仅第八项。不得在一次求值内连续提升。

独立 time 手算：speed 为1/.5/.25/.125/.0625/.03125/.015625/.0078125，第一次 `dt=.5` 后 time 为 `.5/.25/.125/.0625/.03125/.015625/.0078125/.00390625`；第二次后第八项为 `.0078125`；后续 `dt=0` 保持；最后第八项单独存在时再以 `dt=.5` 推进到 `.01171875`。不得以任何槽位冻结或重置替代这些值。

## 7. Zero-weight、no-pose 与预淡出

- layer weight=0时，八项 priority/time/event 和完成判断继续，仅跳过不可见采样；完成帧也直接断言第八项 time `.0078125`。
- 已预淡出层在 layer_blend 到零后，旧 time 冻结，第二至第八项 priority/time/event 继续；no-pose 只允许当前 transition_weight==0时记录提升，不得按普通 FIFO 提前提升。
- 八到七及后续提升都保留旧 inactive/layer_blend/layer_blend_time，不得复活层。
- 普通顺序 FIFO 的 no-pose 行为保持不变。

play/stop/locomotion 通过现有 `queued_tail_count=0` 和内联清理同时清除第三至第八项逻辑状态并保留容量，不需新增公开清理路径；fade/crossfade/additive 冲突拒绝规则不变。

## 8. TDD 设计

先修改现有 `test_animation`/`test_anim_locomotion`，在第八项尚未实现时取得 RED，再实现最小八项路径。新增 CTest 注册为0；隔离树已实测基线 focused **5/5（0.04秒）**、animation **131/131**、locomotion **10/10**、AIM **5/5**，CTest 注册 **704**。测试 fixture `g_clips` 先扩为8项以合法访问 clip 7，不等待 sanitizer 发现测试数组越界。

新增七个现有测试可执行体内的用例：

1. **激活、容量复用、OOM与第九项拒绝**：第八项成功、active_count=8、当前capacity 8在下一次realloc故障注入下仍成功、强制capacity 5的OOM完整深快照原子、第九项和普通 FIFO 拒绝；另覆盖八个普通clip的 tail 5存在但active_count=1。
2. **8435512012728/272283820907手算、独立time与七次出队**：验证八个 weight/time，p全部到1后每次求值只移除一个队首，第八项全部元数据在提升中保留。
3. **前七项先完成**：p1=p2=p3=p4=p5=p6=1、p7=.25输出28.4，本帧只移除当前项；后续继续单项出队。
4. **第八项TRS与事件**：非零time平移/缩放/旋转、完成帧32/scale3/180°Z及事件、正反向wrap和完整周期。
5. **zero-weight和预淡出**：不可见时八项继续；no-pose不提前提升、不复活，提升保留淡出状态。另覆盖 `.25^7` 数值稳定，以及 p1<1、p2=1使 raw0 精确为0时正常可见和no-pose仍各只提升一次；禁止用priority==1 guard替代稳定shaping。
6. **第二至第七项缺失仍采样第八项**：分别锁定8435296231318/272283820907、8434196941893/272283820907、8428275933428/272283820907、8397010307603/272283820907、8226678764130/272283820907、7217318062573/272283820907，以及第八项独立time/event。
7. **第八项缺失使用非空seeded pose**：锁定545563712583/77795377402、1959273819453/1089135283628和累计nlerp分量。

原 `animation_seven_active_oom_and_eighth_reject` 改名并移除已过时的第八项拒绝断言，保留第七项容量增长、OOM、tail 元数据和普通 FIFO 冲突。locomotion 既有清理用例在两个层都建立八项并先断言 active_count=8，再验证 apply 后 count/active=1、tail count=0和旧2.625姿态不变。

至少实际执行并恢复以下十七类变异：

1. 先前项漏乘 `1-p7`。
2. 八项不归一化。
3. 第八项 time 不推进。
4. 漏第八项事件。
5. 一帧连续移除两项。
6. 提升丢第八项 priority/time。
7. 第九项覆盖 tail，深快照必须观察真实 heap 字节。
8. 第八项扩容 OOM 破坏旧状态。
9. no-pose 第八项停止或复活。
10. active_count 漏 tail 5。
11. 第八项缺失时跳过 seeded pose/weight。
12. 第二至第七项任一缺失时错误阻断第八项采样/event。
13. 旧首项完成帧以 `transition_weight==0` 冻结第八项 time/event或旧时间采样；visible TRS/event和zero-weight time都必须RED。
14. active_count 仅凭 `queued_tail_count>5` 而不检查 `transition_active` 就计入第八项；普通FIFO八项场景必须RED。
15. capacity 8足够时仍无条件 realloc；下一次realloc故障注入下普通第八项必须仍成功，证明直接复用既有容量。
16. 八项 shaping 使用 f32 中间精度而让 `.25^7` 错误归零；正常和no-pose的“.75不出队”断言必须RED，恢复double后旧time冻结且队列保持八项。
17. 八项 weight-zero 出队额外要求 `queued_transition_priority==1`；p1<1、p2=1使 raw0 精确为0时，正常可见和no-pose必须分别取得 active_count未按7提升的RED，证明不能用条件掩盖数值问题。

兼容性必须保留二至七项手算、完整周期、动态 FIFO、告警、locomotion、16层、255关节和旧 golden。临时变异或探针必须精确恢复，并再次确认生产及正式测试无临时 diff；逐轮日志保留到独立审查完成，无效探针结果不得计入证据。

## 9. 验证、文档与开放边界

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。普通基线704、fuzz37，新增注册0；实际结果不预写。若新增七个用例且无其他变化，animation预期138项，但最终只记录真实输出。

同步八份当前文档及 `test_status_ledger.py`，新增第95个 delivered“Cry兼容八项活动override transition”，使用生产提交首次引入的 `engine/src/animation/animation.c` 中 `u32 eighth = (L->queued_tail_count > 5u &&` 源锚点；`cryengine_parity.md` 新增对应 source-derived + unit/CTest 条目。14 open、32 kept 和9个合同文档不变。合同-only RED必须只有缺失该交付行，不能用历史七项 anchor 或修改验证器规避。

仍开放：additive 活动混合、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。网络与 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 不修改，QNX 暂停且不读取连接凭据，长期 goal 不因此 complete。

## 10. 实施、独立审查与本地门禁验收（2026-12-30）

- 实施锚点：生产 `5e7ce59f177340171ff2d77706413ada9929f66b`、数值修复 `bbea92c28b075986d1f7fb2b52230940061534f6`、Task 2 `04e177b64e051c719c5549d80074ca6e8aa33759`、术语修复 `e382d63f502960afdfc4dd6d95f03c737ec5b3d8`。唯一术语Minor经scoped复审ADDRESSED，whole-branch审查通过且无剩余finding。
- §8七类正式测试均已实施；十七类共19个有效变异轮均实际目标RED并精确恢复，原始脚本及有效/无效日志保留在 `build-animation-eight-active/task2/`。普通第八项直接复用capacity 8，强制capacity 5 OOM保持完整state和五项真实深尾heap快照；double中间精度仅用于八项raw/shaping/sum/归一化，二至七项不变。
- raw0精确为0时正常与no-pose仍出队，`.25^7` shaped>0时两个方向均不提前出队；raw `.25^7=1/16384`、shaped `1/268402690≈3.72574507e-09`，日志值 `3.90898069e-09` 明确为归一化 `transition_weight`。
- focused **5/5 PASS**，直接animation **138/138**、locomotion **10/10**、AIM **5/5**。ASan+UBSan+显式LSan **5/5 PASS（0.11秒）**、0诊断且未关闭LSan；TSan **3/3 PASS（0.05秒）**、0诊断。
- 默认全部目标构建成功；未过滤完整CTest **704 = 700 PASS + 4 SKIP + 0 FAIL（730.11秒）**，独立fuzz **37/37 PASS（6.67秒）**，七项合同 **7/7 PASS（194.43秒）**。
- 四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行PASS。树半 **95 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **95 rows + 0 findings**。
- 首次即GREEN历史限制不改写，无效探针排除且不计证据，既有Lua `tmpnam`链接警告保留。本地门禁原始日志保留在 `build-a8active-task3-logs/`；开放边界仍按§9执行，长期goal不complete。

## 11. 最终推送与远端收据（2026-12-30）

- 提交链：生产 `5e7ce59f177340171ff2d77706413ada9929f66b`、数值修复 `bbea92c28b075986d1f7fb2b52230940061534f6`、Task 2 `04e177b64e051c719c5549d80074ca6e8aa33759`、术语修复 `e382d63f502960afdfc4dd6d95f03c737ec5b3d8`、validation `720326757383a32821f363299df3bdc5dee3f303`、普通merge `cdfa22fbeed5cc4d846bb3249f7e045cbb127789`、最终MSVC修复/功能HEAD `a0b74ef4764b7817635ef66c3bee396b0371c81b`。whole-branch终审及scoped复审全部关闭，台账 **95 delivered + 14 open + 32 kept + 9 documents，0 findings**。
- 本地实测：focused **5/5 PASS**，直接animation **138/138**、locomotion **10/10**、AIM **5/5**；ASan+UBSan+显式LSan **5/5 PASS（0.11秒）**、0诊断且未关闭LSan，TSan **3/3 PASS（0.05秒）**、0诊断；完整 **704 = 700 PASS + 4 SKIP + 0 FAIL（730.11秒）**、fuzz **37/37 PASS（6.67秒）**、七项合同 **7/7 PASS（194.43秒）**。四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行PASS。首次即GREEN历史限制不改写，无效探针排除；十七类共19个有效变异轮原始日志保留在 `build-animation-eight-active/task2/`，既有Lua `tmpnam`链接警告保留。
- 分阶段验证：validation文档后七项合同 **7/7 PASS（189.20秒）**，merge后 **7/7 PASS（190.04秒）**，MSVC修复后 **7/7 PASS（190.66秒）**。最终 `a0b74ef4` clean nested-`r` identity为 `a0b74ef4764b`，compat/config **2/2 PASS（180.10秒）**；archive compat/config注册 **0，不记PASS**，固定临时目录已删除。
- 主工作树与普通推送：MSVC修复后focused+合同 **12/12 PASS（181.13秒）**，直接animation **138/138**、locomotion **10/10**、AIM **5/5**。普通推送 `cdfa22fb..a0b74ef4` 成功，当时 `ls-remote` 与本地完整SHA均为 `a0b74ef4764b7817635ef66c3bee396b0371c81b`，未强推。
- 主CI：run `52676531157` 为 **completed/failure**，28 jobs精确 **22 success + 3 cancelled + 3 skipped + 0 failed job**，不称全绿。零步骤取消为macOS Snowflake `163020072594`、iOS native Metal `163020072611`、macOS Redis `163020072923`，相关验收 **NOT RUN**；零步骤skipped为Windows D3D12 GPU runtime `163020074461`、Steam Deck `163020074713`、Proton reference `163020074730`，均不计PASS。原始收据为 `build-a8active-task3-logs/remote-main-final.json`。
- MSVC实际修复验证：Windows MSVC job `163020072174` 为 **completed/success**，Build、Build fuzz targets、Test (headless suite) 和Emit evidence receipt均实际成功。此前 `cdfa22fb` 的 `/WX` C4244八处double到f32隐式转换失败由 `a0b74ef4` 的八处显式f32写回修复，保留该历史。
- 独立Windows：run `52676531209`、job `163020071843` 均为 **completed/success**；headless/合同、WARP、push-constant、Agility和artifact上传实际成功，Real GPU仅为placeholder。原始收据为 `build-a8active-task3-logs/remote-windows-final.json`。
- 独立Proton及未执行边界：run `52679316455`、job `163029306014` 均为 **completed/success**；安装、Proton/vkd3d合同和收据实际成功，不冒充真实GPU或多平台实体机，原始收据为 `build-a8active-task3-logs/remote-proton-final.json`。macOS Snowflake零步骤cancelled，Snowflake **NOT RUN**；`a0b74ef4` 未触发QUIC，QUIC **NOT RUN**。
- **additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；QNX暂停且不读取连接凭据，长期goal不complete。本收据提交自身的CI不循环追加。

## 12. 后续 shaping 消减修正（2026-12-31）

后续独立审查补充发现：七个 priority 均为 `15/16` 时，`raw0=2^-28`，旧 `x/(0.5+2x²)+0.5` 会在 `x≈-0.5` 附近消减，使首项非零权重错误变成零并提前出队。前述 `.25^7` 用例覆盖不到这一边界。`transition_shape` 与 double 版本现统一使用数学等价的 `w²/(2w²-2w+1)`；分母 `2(w-0.5)²+0.5>=0.5`，端点0/1及单调性不变。

新增 `animation_eight_active_shaping_keeps_tiny_current_weight`，分别以八个有效 looping clip、`transition_time=16`、`dt=15` 覆盖普通路径，并以 `fade_out(1s)` 后 `dt=1`、`dt=14` 覆盖 no-pose。两者都要求首项权重非零且 `active_count==8`，防止提升后权重被重置为1造成假阳性。修改前实际 **173 PASS + 1 FAIL / 174**；修改后普通和ASan/UBSan三项focused均 **3/3 PASS**，现有两个golden哈希继续通过。原审查者复核公式、端点及两条路径后给出scoped ready，无新增finding。

该修正提交时直接animation为 **174**；随后普通merge七项ADDITIVE后为 **181**，shaping公式和上述两项回归均保留。合并 `f28f2ae76a7e5a9b80d0acfa7e917f94b69ef26b` 经独立复审无新增finding。完整macOS、Snowflake、远端结果和Apple `detect_leaks=0` 的无LSan边界按 `docs/Implementation_Status.md` 的当日实际记录，不预写；§9的开放边界不因此改变。
