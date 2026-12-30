# Animation 七项活动 Override Transition 设计

日期：2026-12-30
状态：已实施，独立审查并普通推送。
基线：`ba3022c0746b700c303eb96a4ca17079d3fdb817`。

## 1. 目标与参考证据

本切片把最多六项活动 Override Transition 扩为最多七项，保持现有 `anim_layer_queue_transition` API、公开结构布局、二至六项行为和普通顺序 FIFO，不在本切片交付第八项。第七项具有独立 time/speed/loop/event、priority/weight 和真实 TRS 采样。

参考仍为 CryENGINE v3.1.2 Build 1742：

- `AnimationBase.h:24` 的八项活动上限，本切片只交付七项。
- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立 priority 及 trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放所有先前项，再分别 shaping 和归一化。
- `CommandBuffer_Create.cpp:176-238` 连续活动项均建立播放命令。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0 标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。

## 2. 方案比较

1. **采用：第七项存入 `queued_tail[4]`，保留既有二至六项分支。** 复用 `AnimQueuedClip` 元数据和原子扩容，提升时左移 tail；旧公式与浮点运算顺序不变，回归面最小。
2. 立即把活动队列泛化到八项。会同时改写所有既有权重、采样和提升路径，范围及浮点回归风险过大，不采用。
3. 在 `AnimationLayer` 增加第七项专用字段。改变公开布局且不可扩展，后续仍需重写，不采用。

## 3. 数据布局、激活与原子拒绝

`AnimQueuedClip` 已包含第七项所需的 `time/transition_priority/transition_weight/transition_time/transition_active`。本切片不改变公开结构布局、动态 FIFO 所有权或容量复用策略。

当内联第二项已经活动时：

- count 0、count 1且 tail 0 active、count 2且 tail 0/tail 1 active、count 3且 tail 0/tail 1/tail 2 active分别沿用第三至第六项激活。
- 只有 `count==4 && tail[0..3].transition_active` 才允许第七项；当前 mode 必须为 OVERRIDE，同层无 crossfade，transition_time 必须有限。
- 第七项通过既有 `grow_queued_tail` 原子扩容后写 tail 4，`time/priority/weight` 为0，`transition_time` 保存原始有限参数，`transition_active=true`。
- 成功后 queue count/active count 为7；第八项、已有额外 tail、其他冲突调用和普通 `anim_layer_queue_clip` 均原子失败。

第七项对应 tail 4，既有默认容量通常为4，因此正常激活在 `count==capacity==4` 时必须按既有策略单次扩容到8；`realloc` 允许原地扩展，不能断言指针一定改变。成功后 capacity 必须大于旧值且旧 tail 字节保持，不得把必要的这次扩容误判为性能回归；若调用方已有更大 capacity 则直接复用。测试另将逻辑 capacity 设为当前 count 4并注入 OOM：完整 state、旧指针/capacity/内容均不得改变，恢复后第七项可成功且容量按需增长。原子性快照必须深复制 tail 字节，不能浅复制 `AnimBlendState` 后比较指针别名。

`anim_layer_queue_active_count` 分别统计当前、内联第二项及有效 tail 0/tail 1/tail 2/tail 3/tail 4，最大为7。普通顺序尾项的 `transition_active` 为0，不计入活动数。原“六项后的第七项拒绝”测试改为锁定普通 FIFO 冲突，第八项拒绝由七项测试接管。

普通 FIFO 兼容必须单独覆盖：连续加入七个普通 clip 后 count 为7、tail_count 为5且 tail 4存在，active_count 仍只能为1；不得把 tail 4的物理存在误当成第七个活动 transition。

## 4. Priority 与七项权重

第二至第七项 priority 分别为 p1、p2、p3、p4、p5、p6，各自按自己的 trans time 和 `fabs(dt)` 推进并 clamp [0,1]；负 time 默认1秒，0使用0.0001下限。

七项原始权重：

```text
raw0 = (1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)
raw1 = p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)
raw2 = p2(1-p3)(1-p4)(1-p5)(1-p6)
raw3 = p3(1-p4)(1-p5)(1-p6)
raw4 = p4(1-p5)(1-p6)
raw5 = p5(1-p6)
raw6 = p6
```

分别执行既有 shaping：

```text
S(w) = (clamp(w,0,1)-0.5)/(0.5+2*(w-0.5)^2)+0.5
weight_i = S(raw_i) / sum(S(raw_0..6))
```

结果写回当前、内联第二项和 tail 0..4 的 `transition_weight`。只有有效第七项进入新分支；无第七项时严格执行现有二至六项公式和运算顺序，不得提前 advance 不存在的 p6。

手算 p1=p2=p3=p4=p5=p6=0.5：

```text
raw      = 1/64, 1/64, 1/32, 1/16, 1/8, 1/4, 1/2
shaped   = 1/3970, 1/3970, 1/962, 1/226, 1/50, 1/10, 1/2
sum      = 675361351/1078907050
weights  = 271765/675361351, 271765/675361351, 1121525/675361351,
           4773925/675361351, 21578141/675361351,
           107890705/675361351, 539453525/675361351
```

常量姿态4/8/12/16/20/24/28输出 **18218740720/675361351 = 26.976285647711**（测试使用合理浮点容差）。另一手算 p1=p2=p3=p4=p5=1、p6=0.25：raw 为0/0/0/0/0/0.75/0.25，权重为0/0/0/0/0/0.9/0.1，常量姿态输出 **24.4**，当前队首 weight 为0。

## 5. 独立时间、事件、TRS 与缺失 clip

七项分别 lookup 自己的 clip/duration，按各自 time/speed/loop 推进，并使用共享事件 helper 处理正向、反向、loop-wrap 和完整周期。第七项在正常、zero-weight 和预淡出 no-pose 路径都必须推进；zero-weight 只跳过不可见采样。旧首项完成帧同样先推进第七项 time/event并采样，再记录单次提升，禁止以当前 `transition_weight==0` 冻结第七项。

位置和缩放按七个归一化 weight 求加权和。旋转沿用累计 weight 归一化 nlerp：加入第七项时，累计基数为 `w0+w1+w2+w3+w4+w5`，插值比例为 `w6/(w0+w1+w2+w3+w4+w5+w6)`。无第七项时不得改变二至六项结果。

第七项数组始终从 `state->local_*` seed，仅 clip 有效时采样，并无条件按 weight 累计；clip 缺失不得跳过第七项贡献。第二至第六项任一缺失时，第七项仍必须独立采样并触发事件，缺失项继续沿用现有 seeded-pose 语义。

手算 TRS 场景：当前至第六项为常量4/8/12/16/20/24、identity 旋转、scale1；第七项 time=.5 采样为平移26、scale2、90°Z，weights 同上：

- 位置 **17139833670/675361351 = 25.378760043969**，scale **1214814876/675361351 = 1.798762801871**。
- 前六项累计 weight 为135907826/675361351，第七项 nlerp 比例为539453525/675361351；归一化 z/w 约为 **0.59344030/0.80487801**，不得误用 slerp。
- 第二次 `dt=.5` 后所有 priority 到1，第七项仍须推进到time 1，完成帧输出28、scale3、180°Z并触发 `seventh_complete_mid@0.75`，随后仅提升为六项。

缺失 clip 手算至少覆盖：

1. 第二项缺失：当前4、第二项 seed 0、其余12/16/20/24/28，输出 **18216566600/675361351**。
2. 第三项缺失：当前4/8、第三项 seed 0、其余16/20/24/28，输出 **18205282420/675361351**。
3. 第四项缺失：当前4/8/12、第四项 seed 0、其余20/24/28，输出 **18142357920/675361351**。
4. 第五项缺失：当前4/8/12/16、第五项 seed 0、其余24/28，输出 **17787177900/675361351**。
5. 第六项缺失：当前4/8/12/16/20、第六项 seed 0、第七项28，输出 **15629363800/675361351**。
6. 第七项缺失：基层位置2、90°Z、scale2，层2当前4/8/12/16/20/24，第七项99缺失；位置 **4192949070/675361351 = 6.208452799071**、scale **1214814876/675361351**，旋转 z/w 与上述累计 nlerp 相同。

前五种场景都必须断言第七项 time 和事件独立推进。七项采样后再进入既有 layer weight、mask、additive_weight、multilayer 和 layer_blend 路径；additive 活动模式仍拒绝。

## 6. 每次求值最多移除一个队首

当前帧先完成七项 priority/time/event 和加权采样，再沿用 `transition_done = 当前 transition_weight==0 或（当前active、非loop、有效duration>0且到尾）`。正常、zero-weight 和 no-pose 路径每层只记录一个 `promote_mask` 位，活动状态不走普通顺序 FIFO 的完成条件。

七项到六项提升时：

1. 保存旧第二项 clip/speed/loop/time 作为下一当前项。
2. 保存 tail 0第三项、tail 1第四项、tail 2第五项、tail 3第六项和 tail 4第七项的全部 POD 元数据。
3. 清逻辑队列并复用 `play_current`，恢复旧第二项 time 和旧 inactive/layer_blend/layer_blend_time。
4. 将第三项全部元数据移入内联槽。
5. 第四至第七项分别完整左移到 tail 0/tail 1/tail 2/tail 3，`queued_tail_count=4`。
6. 当前 `transition_weight=1`，count/active_count 为6；tail pointer/capacity 保留。

后续六到五、五到四、四到三、三到二、二到一沿用既有路径；所有 priority 到1时，六次独立提升分别留下旧第二至第七项、第三至第七项、第四至第七项、第五至第七项、第六至第七项、仅第七项。不得在一次求值内连续提升。

独立 time 手算：speed 为1/.5/.25/.125/.0625/.03125/.015625，第一次 `dt=.5` 后 time 为 `.5/.25/.125/.0625/.03125/.015625/.0078125`；第二次后第七项为 `.015625`；后续 `dt=0` 保持；最后第七项单独存在时再以 `dt=.5` 推进到 `.0234375`。不得以任何槽位冻结或重置替代这些值。

## 7. Zero-weight、no-pose 与预淡出

- layer weight=0时，七项 priority/time/event 和完成判断继续，仅跳过不可见采样；完成帧也直接断言第七项 time `.015625`。
- 已预淡出层在 layer_blend 到零后，旧 time 冻结，第二至第七项 priority/time/event 继续；no-pose 只允许当前 transition_weight==0时记录提升，不得按普通 FIFO 提前提升。
- 七到六及后续提升都保留旧 inactive/layer_blend/layer_blend_time，不得复活层。
- 普通顺序 FIFO 的 no-pose 行为保持不变。

play/stop/locomotion 通过现有 `queued_tail_count=0` 和内联清理同时清除第三至第七项逻辑状态并保留容量，不需新增公开清理路径；fade/crossfade/additive 冲突拒绝规则不变。

## 8. TDD 设计

先修改现有 `test_animation`/`test_anim_locomotion`，在第七项尚未实现时取得 RED，再实现最小七项路径。新增 CTest 注册为0；隔离树已实测基线 focused **5/5（0.04秒）**、animation **124/124**、locomotion **10/10**、AIM **5/5**，CTest 注册 **704**。测试 fixture `g_clips` 先扩为7项以合法访问 clip 6，不等待 sanitizer 发现测试数组越界。

新增七个现有测试可执行体内的用例：

1. **激活、OOM与第八项拒绝**：第七项成功、active_count=7、默认容量4到8的必要单次增长及旧尾字节保留、强制扩容 OOM 完整深快照原子、第八项和普通 FIFO 拒绝；另覆盖七个普通clip的 tail 4存在但active_count=1。
2. **18218740720/675361351手算、独立time与六次出队**：验证七个 weight/time，p全部到1后每次求值只移除一个队首，第七项全部元数据在提升中保留。
3. **前六项先完成**：p1=p2=p3=p4=p5=1、p6=.25输出24.4，本帧只移除当前项；后续继续单项出队。
4. **第七项TRS与事件**：非零time平移/缩放/旋转、完成帧28/scale3/180°Z及事件、正反向wrap和完整周期。
5. **zero-weight和预淡出**：不可见时七项继续；no-pose不提前提升、不复活，提升保留淡出状态。
6. **第二至第六项缺失仍采样第七项**：分别锁定18216566600/675361351、18205282420/675361351、18142357920/675361351、17787177900/675361351、15629363800/675361351，以及第七项独立time/event。
7. **第七项缺失使用非空seeded pose**：锁定4192949070/675361351、1214814876/675361351和累计nlerp分量。

原 `animation_six_active_oom_and_seventh_reject` 改名并移除已过时的第七项拒绝断言，保留第六项 OOM、tail 元数据和普通 FIFO 冲突。locomotion 既有清理用例在两个层都建立七项并先断言 active_count=7，再验证 apply 后 count/active=1、tail count=0和旧2.625姿态不变。

至少实际执行并恢复以下十四类变异：

1. 先前项漏乘 `1-p6`。
2. 七项不归一化。
3. 第七项 time 不推进。
4. 漏第七项事件。
5. 一帧连续移除两项。
6. 提升丢第七项 priority/time。
7. 第八项覆盖 tail，深快照必须观察真实 heap 字节。
8. 第七项扩容 OOM 破坏旧状态。
9. no-pose 第七项停止或复活。
10. active_count 漏 tail 4。
11. 第七项缺失时跳过 seeded pose/weight。
12. 第二至第六项任一缺失时错误阻断第七项采样/event。
13. 旧首项完成帧以 `transition_weight==0` 冻结第七项 time/event或旧时间采样；visible TRS/event和zero-weight time都必须RED。
14. active_count 仅凭 tail_count>4 而不检查 `transition_active` 就计入第七项；普通FIFO七项场景必须RED。

兼容性必须保留二至六项手算、完整周期、动态 FIFO、告警、locomotion、16层、255关节和旧 golden。临时变异或探针必须精确恢复，并再次确认生产及正式测试无临时 diff；逐轮日志保留到独立审查完成，无效探针结果不得计入证据。

## 9. 验证、文档与开放边界

完整门禁包括 focused、默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。普通基线704、fuzz37，新增注册0；实际结果不预写。若新增七个用例且无其他变化，animation预期131项，但最终只记录真实输出。

同步八份当前文档及 `test_status_ledger.py`，新增第94个 delivered“Cry兼容七项活动override transition”，使用生产提交首次引入的 `engine/src/animation/animation.c` 中 `u32 seventh = (L->queued_tail_count > 4u &&` 源锚点；`cryengine_parity.md` 新增对应 source-derived + unit/CTest 条目。14 open、32 kept 和9个合同文档不变。合同-only RED必须只有缺失该交付行，不能用历史六项 anchor 或修改验证器规避。

仍开放：第八项活动窗口、additive 活动混合、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity。网络与 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 不修改，QNX 暂停且不读取连接凭据，长期 goal 不因此 complete。

## 10. 实施、独立审查与本地验证

- Task 1生产提交为 `294b59f2d273fcef0fcf030e343a373813147d9c`，Task 2文档提交为 `7801b741207e61f52fd5a74b18f23c0523bdf098`。第8节七个新增animation用例和两层七项locomotion清理均已实现；第七项在 `count==capacity==4` 时必要地单次扩容 **4→8** 并保留旧四项tail字节，普通FIFO七个clip物理占用tail 4时 `active_count=1`。
- 十四类共 **16个有效变异轮**均实际目标RED并精确恢复，逐轮脚本和有效/无效原始日志保留在 `build-animation-seven-active/task2-mutations/`，无效探针排除且不计证据。部分新增覆盖首次运行即GREEN的历史执行顺序限制如实保留，不伪造逐用例先行RED。
- focused **5/5 PASS**，ASan树直接animation **131/131**、locomotion **10/10**、AIM **5/5**，CTest注册保持 **704**。Clang **23.1.6** ASan+UBSan+显式 `ASAN_OPTIONS=detect_leaks=1` focused **5/5 PASS（0.11秒）**、TSan **3/3 PASS（0.04秒）**，均0诊断且未关闭LSan。
- 默认全部目标构建成功；未过滤CTest **704 = 700 PASS + 4 SKIP + 0 FAIL（731.94秒）**，独立fuzz **37/37 PASS（6.50秒）**，七项合同 **7/7 PASS（196.68秒）**。四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行PASS；既有外部Lua `tmpnam`链接警告保留。
- 台账保持 **94 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **94 rows + 0 findings**。独立whole-branch审查结论 **Ready to merge Yes**，Critical/Important/Minor均无；审查未重跑测试，上述本地门禁是独立实施者实际run。
- 本validation状态不预写精确最终HEAD archive/clean、master合并、推送或远端结果。**第八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；Snowflake pin保持 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，QNX暂停且不读取连接凭据，长期goal不complete。

## 11. 最终集成、普通推送与远端收据（2026-12-30）

- 提交链为生产 `294b59f2d273fcef0fcf030e343a373813147d9c`、Task 2 `7801b741207e61f52fd5a74b18f23c0523bdf098`、validation/功能HEAD `7ae857963dd0aa372e13643b132d2566a94c3266`。独立whole-branch终审为 **Ready to merge Yes**，Critical/Important/Minor均无，无finding。
- 本地focused **5/5 PASS**，直接animation **131/131**、locomotion **10/10**、AIM **5/5**；ASan+UBSan+显式LSan **5/5 PASS（0.11秒）**、TSan **3/3 PASS（0.04秒）**，均0诊断且未关闭LSan；完整 **704 = 700 PASS + 4 SKIP + 0 FAIL（731.94秒）**、独立fuzz **37/37 PASS（6.50秒）**、七项合同 **7/7 PASS（196.68秒）**。四个SKIP为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行PASS；既有Lua `tmpnam`链接警告保留。
- 首次即GREEN历史限制不改写，无效探针排除，十四类共16个有效变异轮的原始脚本及有效/无效日志保留在 `build-animation-seven-active/task2-mutations/`。台账保持 **94 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **94 rows + 0 findings**。
- Validation文档后七项合同 **7/7 PASS（198.85秒）**。精确 `7ae85796` archive的 `core_app` 构建成功，identity `7ae857963dd0`，compat/config注册 **0，不记PASS**；同HEAD clean nested-`r` compat/config **2/2 PASS（199.86秒）**，identity相同，临时目录已删除。
- 主工作树fast-forward后focused+合同 **12/12 PASS（201.05秒）**，直接animation **131/131**、locomotion **10/10**、AIM **5/5**。`ba3022c0..7ae85796` 普通推送成功，当时 `ls-remote` 与本地完整SHA均为 `7ae857963dd0aa372e13643b132d2566a94c3266`，未强推。台账 **94 delivered + 14 open + 32 kept + 9 documents，0 findings**。
- 主CI run `52640908168` 为 **completed/failure**，28 jobs为 **24 success + 1 cancelled + 3 skipped + 0 failed job**，不称全绿。唯一零步骤取消为iOS native Metal `162902183389`，相关验收 **NOT RUN**；Steam Deck `162902185159`、Windows D3D12 GPU runtime `162902185538`、Proton reference `162902185563` 均为零步骤skipped，不计PASS。
- Snowflake job `162902183285` 虽为 **completed/success**，但Snowflake checkout、dependencies、configure、build、socket、identity和fuzz步骤全部skipped，仅记录unavailable dependency boundary；Snowflake **NOT RUN**，不因job success写通过。`7ae85796` 未触发QUIC，**NOT RUN**。
- Windows run `52640908288`、job `162902182802` 均为 **completed/success**，headless/合同、WARP、push-constant、Agility和artifact上传实际成功，Real GPU仅为placeholder。Proton run `52643429513`、job `162910616926` 均为 **completed/success**，安装、Proton/vkd3d合同和收据实际成功，不冒充真实GPU或多平台实体机。
- 第9节全部开放边界继续有效：**第八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**继续开放；QNX暂停且不读取连接凭据，长期goal不complete。本收据提交自身的CI不循环追加。
