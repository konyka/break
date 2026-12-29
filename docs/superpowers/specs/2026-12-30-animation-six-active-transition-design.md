# Animation 六项活动 Override Transition 设计

日期：2026-12-30
状态：已实施、独立审查并普通推送。
基线：`9e761625af5736a84800f4cb85b053b5d2bdfe7d`。

## 1. 目标与参考证据

本切片把最多五项活动 Override Transition 扩为最多六项，保持现有 `anim_layer_queue_transition` API、公开结构布局、二至五项行为和普通顺序 FIFO，不同时跳到八项。第六项具有独立 time/speed/loop/event、priority/weight 和真实 TRS 采样。

参考仍为 CryENGINE v3.1.2 Build 1742：

- `AnimationBase.h:24` 的八项活动上限，本切片只交付六项。
- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立 priority 及 trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放所有先前项，再分别 shaping 和归一化。
- `CommandBuffer_Create.cpp:176-238` 连续活动项均建立播放命令。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0 标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。

## 2. 方案比较

1. **采用：第六项存入 `queued_tail[3]`，保留既有二至五项分支。** 复用 `AnimQueuedClip` 元数据和原子扩容，提升时左移 tail；旧公式与浮点运算顺序不变，回归面最小。
2. 立即把活动队列泛化到八项。会同时改写所有既有权重、采样和提升路径，范围及浮点回归风险过大，不采用。
3. 在 `AnimationLayer` 增加第六项专用字段。改变公开布局且不可扩展，后续仍需重写，不采用。

## 3. 数据布局、激活与原子拒绝

`AnimQueuedClip` 已包含第六项所需的全部字段：`time`、`transition_priority`、`transition_weight`、`transition_time`、`transition_active`。本切片不改变公开结构布局、动态 FIFO 所有权或容量复用策略。

当内联第二项已经活动时：

- `queued_tail_count==0`、count 1且 tail 0 active、count 2且 tail 0/tail 1 active分别沿用第三、第四、第五项激活。
- 只有 `count==3 && tail[0..2].transition_active` 才允许第六项；当前 mode 必须为 OVERRIDE，同层无 crossfade，transition_time 必须有限。
- 第六项通过既有 `grow_queued_tail` 原子扩容后写 tail 3，`time/priority/weight` 为0，`transition_time` 保存原始有限参数，`transition_active=true`。
- 成功后 queue count/active count 为6；第七项、已有额外 tail、其他冲突调用和普通 `anim_layer_queue_clip` 均原子失败。

普通第六项激活不得无谓 realloc，指针和 capacity 保持不变。测试另将逻辑 capacity 设为当前 count 3，以覆盖第六项确实需要扩容时的 OOM：完整 state、旧指针/capacity/内容均不得改变，恢复后第六项可成功。原子性快照必须深复制 tail 字节，不能浅复制 `AnimBlendState` 后比较指针别名。

`anim_layer_queue_active_count` 分别统计当前、内联第二项及有效 tail 0/tail 1/tail 2/tail 3，最大为6。普通顺序尾项的 `transition_active` 为0，不计入活动数。原“五项后的第六项拒绝”测试改为锁定普通 FIFO 冲突，第七项拒绝由六项测试接管。

## 4. Priority 与六项权重

第二至第六项 priority 分别为 p1、p2、p3、p4、p5，各自按自己的 trans time 和 `fabs(dt)` 推进并 clamp [0,1]；负 time 默认1秒，0使用0.0001下限。

六项原始权重：

```text
raw0 = (1-p1)(1-p2)(1-p3)(1-p4)(1-p5)
raw1 = p1(1-p2)(1-p3)(1-p4)(1-p5)
raw2 = p2(1-p3)(1-p4)(1-p5)
raw3 = p3(1-p4)(1-p5)
raw4 = p4(1-p5)
raw5 = p5
```

分别执行既有 shaping：

```text
S(w) = (clamp(w,0,1)-0.5)/(0.5+2*(w-0.5)^2)+0.5
weight_i = S(raw_i) / sum(S(raw_0..5))
```

结果写回当前、内联第二项和 tail 0..3 的 `transition_weight`。只有有效第六项进入新分支；无第六项时严格执行现有二至五项公式和运算顺序，不得提前 advance 不存在的 p5。

手算 p1=p2=p3=p4=p5=0.5：

```text
raw      = 1/32, 1/32, 1/16, 1/8, 1/4, 1/2
shaped   = 1/962, 1/962, 1/226, 1/50, 1/10, 1/2
sum      = 851309/1358825
weights  = 2825/1702618, 2825/1702618, 12025/1702618,
           54353/1702618, 271765/1702618, 1358825/1702618
```

常量姿态4/8/12/16/20/24输出 **19547474/851309 = 22.961667267702**（测试使用合理浮点容差）。另一手算 p1=p2=p3=p4=1、p5=0.25：raw 为0/0/0/0/0.75/0.25，权重为0/0/0/0/0.9/0.1，常量姿态输出 **20.4**，当前队首 weight 为0。

## 5. 独立时间、事件、TRS 与缺失 clip

六项分别 lookup 自己的 clip/duration，按各自 time/speed/loop 推进，并使用共享事件 helper 处理正向、反向、loop-wrap 和完整周期。第六项在正常、zero-weight 和预淡出 no-pose 路径都必须推进；zero-weight 只跳过不可见采样。旧首项完成帧同样先推进第六项 time/event并采样，再记录单次提升，禁止以当前 `transition_weight==0` 冻结第六项。

位置和缩放按六个归一化 weight 求加权和。旋转沿用累计 weight 归一化 nlerp：加入第六项时，累计基数为 `w0+w1+w2+w3+w4`，插值比例为 `w5/(w0+w1+w2+w3+w4+w5)`。无第六项时不得改变二至五项结果。

第六项数组始终从 `state->local_*` seed，仅 clip 有效时采样，并无条件按 weight 累计；clip 缺失不得跳过第六项贡献。第二至第五项任一缺失时，第六项仍必须独立采样并触发事件，缺失项继续沿用现有 seeded-pose 语义。

手算 TRS 场景：当前至第五项为常量4/8/12/16/20、identity 旋转、scale1；第六项 time=.5 采样为平移22、scale2、90°Z，weights 同上：

- 位置 **18188649/851309 = 21.365507706367**，scale **3061443/1702618 = 1.798079780667**。
- 前五项累计 weight 为343793/1702618，第六项 nlerp 比例为1358825/1702618；归一化 z/w 约为 **0.59301102/0.80519435**，不得误用 slerp。
- 第二次 `dt=.5` 后所有 priority 到1，第六项仍须推进到time 1，完成帧输出24、scale3、180°Z并触发 `sixth_complete_mid@0.75`，随后仅提升为五项。

缺失 clip 手算至少覆盖：

1. 第二项缺失：当前4、第二项 seed 0、其余12/16/20/24，输出 **19536174/851309**。
2. 第三项缺失：当前4、第二项8、第三项 seed 0、其余16/20/24，输出 **19475324/851309**。
3. 第四项缺失：当前4/8/12、第四项 seed 0、其余20/24，输出 **19112650/851309**。
4. 第五项缺失：当前4/8/12/16、第五项 seed 0、第六项24，输出 **16829824/851309**。
5. 第六项缺失：基层位置2、90°Z、scale2，层2当前4/8/12/16/20，第六项99缺失；位置 **4600399/851309 = 5.403912093024**、scale **3061443/1702618**，旋转 z/w 与上述累计 nlerp 相同。

前四种场景都必须断言第六项 time 和事件独立推进。六项采样后再进入既有 layer weight、mask、additive_weight、multilayer 和 layer_blend 路径；additive 活动模式仍拒绝。

## 6. 每次求值最多移除一个队首

当前帧先完成六项 priority/time/event 和加权采样，再沿用 `transition_done = 当前 transition_weight==0 或（当前active、非loop、有效duration>0且到尾）`。正常、zero-weight 和 no-pose 路径每层只记录一个 `promote_mask` 位，活动状态不走普通顺序 FIFO 的完成条件。

六项到五项提升时：

1. 保存旧第二项 clip/speed/loop/time 作为下一当前项。
2. 保存 tail 0第三项、tail 1第四项、tail 2第五项和 tail 3第六项的全部 POD 元数据。
3. 清逻辑队列并复用 `play_current`，恢复旧第二项 time 和旧 inactive/layer_blend/layer_blend_time。
4. 将第三项全部元数据移入内联槽。
5. 第四项、第五项、第六项分别完整左移到 tail 0、tail 1、tail 2，`queued_tail_count=3`。
6. 当前 `transition_weight=1`，count/active_count 为5；tail pointer/capacity 保留。

后续五到四、四到三、三到二、二到一沿用既有路径；所有 priority 到1时，五次独立提升分别留下旧第二至第六项、第三至第六项、第四至第六项、第五至第六项、仅第六项。不得在一次求值内连续提升。

独立 time 手算：speed 为1/.5/.25/.125/.0625/.03125，第一次 `dt=.5` 后 time 为 `.5/.25/.125/.0625/.03125/.015625`；第二次后第六项为 `.03125`；后续 `dt=0` 保持；最后第六项单独存在时再以 `dt=.5` 推进到 `.046875`。不得以任何槽位冻结或重置替代这些值。

## 7. Zero-weight、no-pose 与预淡出

- layer weight=0时，六项 priority/time/event 和完成判断继续，仅跳过不可见采样；完成帧也直接断言第六项 time `.03125`。
- 已预淡出层在 layer_blend 到零后，旧 time 冻结，第二至第六项 priority/time/event 继续；no-pose 只允许当前 transition_weight==0时记录提升，不得按普通 FIFO 提前提升。
- 六到五及后续提升都保留旧 inactive/layer_blend/layer_blend_time，不得复活层。
- 普通顺序 FIFO 的 no-pose 行为保持不变。

play/stop/locomotion 通过现有 `queued_tail_count=0` 和内联清理同时清除第三至第六项逻辑状态并保留容量，不需新增公开清理路径；fade/crossfade/additive 冲突拒绝规则不变。

## 8. TDD 设计

先修改现有 `test_animation`/`test_anim_locomotion`，在第六项尚未实现时取得 RED，再实现最小六项路径。新增 CTest 注册为0；隔离树已实测基线 focused **5/5（0.04秒）**、animation **117/117**、locomotion **10/10**、AIM **5/5**，CTest 注册 **704**。测试 fixture `g_clips` 先扩为6项以合法访问 clip 5，不等待 sanitizer 发现测试数组越界。

新增七个现有测试可执行体内的用例：

1. **激活、OOM与第七项拒绝**：第六项成功、active_count=6、普通容量复用、强制扩容 OOM 完整深快照原子、第七项和普通 FIFO 拒绝。
2. **19547474/851309手算、独立time与五次出队**：验证六个 weight/time，p全部到1后每次求值只移除一个队首，第六项全部元数据在提升中保留。
3. **前五项先完成**：p1=p2=p3=p4=1、p5=.25输出20.4，本帧只移除当前项；后续继续单项出队。
4. **第六项TRS与事件**：非零time平移/缩放/旋转、完成帧24/scale3/180°Z及事件、正反向wrap和完整周期。
5. **zero-weight和预淡出**：不可见时六项继续；no-pose不提前提升、不复活，提升保留淡出状态。
6. **第二至第五项缺失仍采样第六项**：分别锁定19536174/851309、19475324/851309、19112650/851309、16829824/851309，以及第六项独立time/event。
7. **第六项缺失使用非空seeded pose**：锁定4600399/851309、3061443/1702618和累计nlerp分量。

原 `animation_five_active_oom_and_sixth_reject` 改名并移除已过时的第六项拒绝断言，保留第五项 OOM、tail 元数据和普通 FIFO 冲突。locomotion 既有清理用例在两个层都建立六项并先断言 active_count=6，再验证 apply 后 count/active=1、tail count=0和旧2.625姿态不变。

至少实际执行并恢复以下十三类变异：

1. 先前项漏乘 `1-p5`。
2. 六项不归一化。
3. 第六项 time 不推进。
4. 漏第六项事件。
5. 一帧连续移除两项。
6. 提升丢第六项 priority/time。
7. 第七项覆盖 tail，深快照必须观察真实 heap 字节。
8. 第六项扩容 OOM 破坏旧状态。
9. no-pose 第六项停止或复活。
10. active_count 漏 tail 3。
11. 第六项缺失时跳过 seeded pose/weight。
12. 第二至第五项任一缺失时错误阻断第六项采样/event。
13. 旧首项完成帧以 `transition_weight==0` 冻结第六项 time/event或旧时间采样；visible TRS/event和zero-weight time都必须RED。

兼容性必须保留二至五项手算、完整周期、动态 FIFO、告警、locomotion、16层、255关节和旧 golden。临时变异或探针必须精确恢复，并再次确认生产及正式测试无临时 diff；逐轮日志保留到独立审查完成，无效探针结果不得计入证据。

## 9. 验证、文档与开放边界

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。普通基线704、fuzz37，新增注册0；实际结果不预写。若新增七个用例且无其他变化，animation预期124项，但最终只记录真实输出。

同步八份当前文档及 `test_status_ledger.py`，新增第93个 delivered“Cry兼容六项活动override transition”，使用生产提交首次引入的 `engine/src/animation/animation.c` 中 `u32 sixth = (L->queued_tail_count > 3u &&` 源锚点；`cryengine_parity.md` 新增对应 source-derived + unit/CTest 条目。14 open、32 kept 和9个合同文档不变。合同-only RED必须只有缺失该交付行，不能用历史五项 anchor 或修改验证器规避。

仍开放：七到八项活动窗口、additive 活动混合、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。网络与 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 不修改，QNX 暂停且不读取连接凭据，长期 goal 不因此 complete。

## 10. 实施与本地验证记录

- Task 1生产提交为 `66825c6912fde0d64b7c8bcbb060e0808c7ad1ad`，Task 2文档提交为 `4857bb6a1f9b6fe818d47b7e1907553a85a30ddf`。七个新增animation用例和两层六项locomotion清理覆盖第8节行为；十三类共 **15个有效变异轮**均实际目标RED并恢复，脚本及有效/无效日志保留在 `build-animation-six-active/task2-mutation-logs/`，无效探针不计证据。
- 最终focused **5/5 PASS**，直接animation **124/124**、locomotion **10/10**、AIM **5/5**。Clang **23.1.6** ASan+UBSan+显式LSan **5/5 PASS（0.11秒）**、TSan **3/3 PASS（0.04秒）**，均0诊断且未关闭LSan。
- 默认全部目标构建成功；未过滤CTest **704 = 700 PASS + 4 SKIP + 0 FAIL（733.24秒）**，独立fuzz **37/37 PASS（6.50秒）**，七项合同 **7/7 PASS（199.16秒）**。四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`；既有Lua `tmpnam`链接警告保留。
- 台账保持 **93 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **93 rows + 0 findings**。独立whole-branch审查为 **Ready to merge Yes**，无Critical/Important或合并阻断项，生产、正式测试和提交文档无阻断问题。两个Task 2 Minor仅为未提交SDD报告措辞：runner接受任意非零但15个有效日志全部exit=8；无效轮缺diff日志且已排除，15个有效轮和最终正式diff均clean，controller已记录parked理由。
- 部分新增覆盖首次运行即GREEN的历史执行顺序限制如实保留，不伪造逐用例先行RED；无效探针排除，whole-branch审查未重跑测试。本状态不预写精确最终HEAD archive/clean、master合并、推送或远端结果，第9节全部开放边界继续有效。

## 11. 最终收据

- 生产为 `66825c6912fde0d64b7c8bcbb060e0808c7ad1ad`，Task 2为 `4857bb6a1f9b6fe818d47b7e1907553a85a30ddf`，validation/功能HEAD为 `e0f186c5798af4f0600c2be4242ac133579bd3ae`。whole-branch终审为 **Ready to merge Yes**；两个SDD报告措辞Minor已按15个有效日志和最终正式diff证据parked，无生产、正式测试或提交文档阻断问题。
- 本地focused **5/5**、animation **124/124**、locomotion **10/10**、AIM **5/5**；ASan+UBSan+显式LSan **5/5（0.11秒）**、TSan **3/3（0.04秒）**，0诊断且未关闭LSan；完整 **704 = 700 PASS + 4 SKIP + 0 FAIL（733.24秒）**、fuzz **37/37（6.50秒）**、七项合同 **7/7（199.16秒）**。四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。首次即GREEN历史限制不改写，无效探针排除，变异原始脚本及有效/无效日志保留，既有Lua `tmpnam`警告保留。
- validation文档后七项合同 **7/7 PASS（198.58秒）**。Archive `core_app`构建成功，identity `e0f186c5798a`，compat/config注册0不记PASS；同HEAD clean nested-`r` compat/config **2/2 PASS（195.72秒）**，compat **48.21秒**、config **195.71秒**，identity相同，临时目录已删除。
- 主工作树fast-forward后focused+合同 **12/12 PASS（200.21秒）**，直接animation **124/124**、locomotion **10/10**、AIM **5/5**。`9e761625..e0f186c5` 普通推送成功，当时 `ls-remote` 与本地完整SHA均为 `e0f186c5798af4f0600c2be4242ac133579bd3ae`，未强推。树半 **93 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **93 rows + 0 findings**。
- 主CI run `52618070601` 为 **completed/failure**，28 jobs为 **22 success + 3 cancelled + 3 skipped + 0 failed job**，不称全绿。零步骤取消为macOS Redis `162825207567`、macOS Cocoa/MoltenVK `162825207709`、Snowflake `162825207868`，相关验收 **NOT RUN**；零步骤skipped为Steam Deck `162825211030`、Proton reference `162825211068`、Windows D3D12 GPU runtime `162825211441`，不计PASS。Snowflake为 **NOT RUN**；`e0f186c5` 未触发QUIC，**NOT RUN**。
- Windows run `52618070402`、job `162825206253` 均为 **completed/success**，headless/合同、WARP、push-constant、Agility和artifact上传实际成功，Real GPU仅为placeholder。Proton run `52621442703`、job `162836710918` 均为 **completed/success**，安装、Proton/vkd3d合同和收据实际成功，不冒充真实GPU或多平台实体机。
- 第9节全部开放边界继续有效：七到八项、additive、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity。QNX暂停且不读取连接凭据，长期goal不complete；本收据提交自身的CI不循环追加。
