# Animation 三项活动 Override Transition 设计

日期：2026-12-28
状态：已实施、独立审查并普通推送；最终功能交付为 `cecbf1169cc498e4c2a9eef8a22e6733f66bcb4a`，本地及远端收据见 `docs/Implementation_Status.md`。
基线：`c598266492a0a7e4383b52fc9c6e536a2eebb16e`。

## 1. 目标与参考证据

本切片把两项活动 Override Transition 扩为最多三项，保持现有 `anim_layer_queue_transition` API和两项行为，不一次跳到八项。第三项具有独立time/speed/loop/event、priority/weight和真实TRS采样；普通顺序FIFO保持兼容。

参考仍为CryENGINE v3.1.2 Build 1742：

- `AnimationBase.h:24` 的八项活动上限，本切片只交付三项。
- `SkeletonAnim_BlendMan.cpp:1319-1344` 每项独立priority及trans time。
- 同文件 `:1347-1379` 按队列顺序用 `1-current_weight` 缩放所有先前项，再分别shaping和归一化。
- `CommandBuffer_Create.cpp:176-238` 连续活动项均建立播放命令。
- `SkeletonAnim_BlendMan.cpp:443-446` weight==0标记移除，`SkeletonAnim.cpp:320-343` 每次同步只移除当前队首。

## 2. 方案比较

1. **采用：扩展现有 `AnimQueuedClip` 尾项元数据。** 第三项存入 `queued_tail[0]`，可继续扩到四至八项，顺序尾项默认零元数据。
2. 在AnimationLayer增加第三项专用字段。不可扩展，后续仍需重写，不采用。
3. 一次实现四至八项及additive。范围过大，不采用。

## 3. 数据布局与激活

`AnimQueuedClip` 在原clip/speed/loop后追加：

```c
f32 time;
f32 transition_priority;
f32 transition_weight;
f32 transition_time;
bool transition_active;
```

现有当前项和内联第二项字段不变。公开 `AnimQueuedClip`/`AnimationLayer`/`AnimBlendState` 布局变化要求整体重编译；动态FIFO所有权和容量复用不变。

`anim_layer_queue_active_count` 变为：当前项0/1 + 内联 `queued_transition_active` 0/1 + (`queued_tail_count>0 && queued_tail[0].transition_active`) 0/1。只有有效第三项计入，最大为3。

### 第三项

当内联第二项已经活动时：

- `queued_tail_count` 必须为0，当前mode必须为OVERRIDE，同层无crossfade，transition_time必须有限；
- 通过既有 `grow_queued_tail` 原子扩容，在tail 0保存clip/speed/loop及以下状态：

```text
time=0
transition_priority=0
transition_weight=0
transition_time=原始有限参数
transition_active=true
```

- 成功后count/active_count增加为3；第四项、已有额外tail或其他冲突调用原子失败。

OOM时已有两个活动项、完整state、旧尾指针/capacity/内容均不变。第三项成功后不修改内联第二项。顺序FIFO的 `AnimQueuedClip` 聚合初始化让新增元数据为0，不产生活动项。

既有空层首项和第二项激活规则不变；`anim_layer_queue_clip` 在任一活动transition期间仍拒绝。

## 4. Priority与三项权重

第二项priority为p1，第三项为p2。两者分别按自己的trans time和 `fabs(dt)` 推进并clamp[0,1]，负time默认1秒，0使用0.0001下限。

三项原始权重：

```text
raw0 = (1-p1)(1-p2)
raw1 = p1(1-p2)
raw2 = p2
```

然后分别执行既有：

```text
S(w) = (clamp(w,0,1)-0.5)/(0.5+2*(w-0.5)^2)+0.5
weight_i = S(raw_i) / (S(raw0)+S(raw1)+S(raw2))
```

结果写回当前 `transition_weight`、内联 `queued_transition_weight` 和tail 0 `transition_weight`。无第三项时严格沿用两项公式和旧输出。

手算p1=p2=0.5：

```text
raw      = 0.25, 0.25, 0.5
shaped   = 0.1, 0.1, 0.5
weights  = 1/7, 1/7, 5/7
```

常量姿态4/8/12输出 **72/7≈10.285714**。

另一手算p1=1、p2=0.25：raw为0/0.75/0.25，shaped为0/0.9/0.1，权重总和已为1，常量姿态输出 **8.4**，且当前队首weight为0。

## 5. 独立时间、事件与TRS采样

三项分别lookup自己的clip/duration，按各自time/speed/loop推进，并使用共享事件helper处理正向、反向、loop-wrap和完整周期。第二项lookup缺失但第三项有效时，第三项仍必须独立采样，缺失第二项以现有override seeded pose参与权重；无第三项时的两项缺失行为保持不变。当前4、缺失第二项seed 0、第三项12且weights 1/7/1/7/5/7时，手算输出 **64/7**。第三项lookup缺失时同样以其下层输出seed位置/旋转/缩放并按weight累计：下层位置2、当前4、第二项8时手算 **22/7**，下层scale2、当前/第二项scale1时手算 **12/7**，不得跳过第三项贡献。

位置和缩放按三个归一化weight求加权和。旋转采用累计weight归一化的nlerp：加入每项时以 `next_weight/(accumulated_weight+next_weight)` 插值；若累计weight为0且下一项非零，直接取下一项旋转。无第三项时退化为原两项nlerp。手算必须使用分量线性插值后归一化，不得把nlerp误当作角度线性的slerp。

三项采样后再进入既有layer weight、mask、additive_weight、multilayer和layer_blend路径；additive活动模式仍拒绝。

至少使用第三项时间变化的平移/缩放clip，证明第三项不是固定time=0采样；旋转累计路径用可手算角度验证。

## 6. 每次求值最多移除一个队首

当前帧先完成三项priority/time/event和加权采样，再计算：

```text
transition_done = 当前 transition_weight==0
                  或（当前active、非loop、有效duration>0且到尾）
```

正常和zero-weight路径都只记录一个promote_mask。活动状态不走普通顺序FIFO的完成条件。

### 三项到两项

提升时：

1. 保存第二项clip/speed/loop/time作为下一当前项；
2. 保存tail 0第三项全部元数据；
3. 清逻辑队列并复用 `play_current`，恢复第二项time和旧inactive/layer_blend状态；
4. 将第三项clip/speed/loop/time/priority/weight/trans_time/active移入内联槽，tail count归零；
5. 当前transition_weight设1，count/active_count为2。

tail pointer/capacity保留。不得在一帧内继续移除第二项。

### 两项到一项

沿用现有两项提升和预淡出保留逻辑。以p1=p2=1为例：第二次求值输出第三项姿态后只移除原队首，仍有第二项+第三项；下一次求值才移除第二项，第三项单独活动。

第二项在成为队首前到尾不单独移除；提升后的单当前项沿用Break既有结尾行为。

## 7. Zero-weight、no-pose与预淡出

- layer weight=0时，三项priority/time/event和完成判断继续，仅跳过不可见采样。
- 已预淡出层在layer_blend到零后，旧time冻结，第二和第三项priority/time/event继续；no-pose分支只允许当前transition_weight==0时按双活动规则记录提升，不得按普通FIFO仅因存在待播项而提前提升。
- 三项到两项、两项到一项提升都保留旧inactive/layer_blend/layer_blend_time，不得复活层。
- 普通顺序FIFO的no-pose行为保持不变。

play/stop/locomotion清当前、内联和tail活动逻辑状态并保留容量；fade/crossfade/additive冲突拒绝规则不变。

## 8. TDD 设计

先在现有 `test_animation`/`test_anim_locomotion` 增加字段/行为测试，在缺字段或第三项未实现时取得RED，再实现最小三项路径。新增CTest注册为0。

至少覆盖：

1. **72/7手算与独立time**：p1=p2=.5验证weights、输出和旧/第二/第三time；p1=p2=1验证两次求值才剩第三项。
2. **p1先完成**：p1=1、p2=.25输出8.4，仅移除当前项，第三项保留p/time并成为内联第二项。
3. **OOM和第四项拒绝**：第三项分配失败完整原子，恢复后成功；第四项和顺序queue均原子失败。
4. **第三项TRS与事件**：非零time平移/缩放/旋转、第三项独立事件及loop/reverse-wrap。
5. **zero-weight和预淡出**：不可见时三项继续；no-pose不提前提升、不复活，提升保留淡出状态。
6. **兼容性**：两项手算、完整周期、动态FIFO、告警、locomotion、16层、255关节和两个旧golden保持。

至少实际执行并恢复变异：漏对先前项乘1-p2、未归一化、第三项time不推进、漏第三项事件、一帧移除两项、提升丢第三项priority/time、第四项覆盖、第三项OOM破坏旧状态、no-pose第三项停止或复活、active_count漏tail。

## 9. 验证、文档与开放边界

完整门禁包括focused、默认全部目标、未过滤普通CTest、独立fuzz、ASan+UBSan+显式LSan、库级TSan、七项合同、最终HEAD archive/clean、独立逐任务和whole-branch审查、普通推送及实际远端收据。普通基线703、fuzz37，新增注册0；实际结果不预写。

同步八份当前文档及 `test_status_ledger.py`，新增第90个delivered“Cry兼容三项活动override transition”，锚定 `bool transition_active;`。`cryengine_parity.md` 新增对应source-derived + unit/CTest条目；14 open、32 kept和9个合同文档不变。

仍开放：四到八项活动窗口、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity。网络与Snowflake pin不修改，长期goal不因此complete。
