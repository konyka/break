# Animation 两项活动 Override Transition 设计

日期：2026-12-28
状态：已实施、独立审查并普通推送；最终本地与远端收据见 `docs/Implementation_Status.md`。
基线：`d13c304151a9a5f90a03508c5523b7f3e9f2844b`。

## 1. 目标与参考证据

本切片是八项活动执行窗口的第一个真实混合子集：每层最多两个同时活动的 clip，仅支持 `ANIM_BLEND_OVERRIDE`，具有独立播放时间、事件和 Cry transition priority/weight 公式。现有动态顺序 FIFO API 保持兼容，不将本切片写成八项活动窗口已完成。

参考固定为 CryENGINE v3.1.2 Build 1742：

- `CryAnimation/AnimationBase.h:24` 定义 `MAX_EXEC_QUEUE=8`；本切片只实现其中两项。
- `SkeletonAnim_BlendMan.cpp:1101-1120,1205-1276` 表明已激活项保持激活，无 transition-delay flag 的后继立即激活。
- 同文件 `:1319-1344` 将队首 priority 固定为1，后继以 `fabs(dt)/m_fTransTime` 增加；负 transition time 默认1秒，0使用0.0001下限。
- 同文件 `:1347-1379` 先令原始权重为 `1-p` 与 `p`，再执行 shaping 和归一化。
- `CommandBuffer_Create.cpp:176-192,211-238` 对连续活动项建立播放命令，`:323-364` 使用每项 transition weight。
- `SkeletonAnim_BlendMan.cpp:323-367,443-446` 在旧项到尾或 weight==0 时标记移除；`SkeletonAnim.cpp:320-343` 在同步阶段移除队首。
- `CryCommon/CryCharAnimationParams.h:653-674,814-880` 定义每项独立 anim time、transition priority/weight、activated 和 trans time。

## 2. 方案比较

1. **采用：新增两项活动 API，保留顺序 FIFO。** 有真实双采样和混合，旧调用方不变，可独立验证。
2. 改变现有 `anim_layer_queue_clip` 默认顺序语义。会破坏刚交付 API，且无法单独限定风险，不采用。
3. 一次实现八项活动、additive、复杂 flags 和 deferred queue。范围过大，不采用。

## 3. 数据布局与公开 API

`AnimationLayer` 在现有 `queued_tail_capacity` 后追加：

```c
f32 transition_weight;
f32 queued_time;
f32 queued_transition_priority;
f32 queued_transition_weight;
f32 queued_transition_time;
bool queued_transition_active;
```

新增：

```c
bool anim_layer_queue_transition(AnimBlendState *state, u32 layer,
                                 u32 clip_index, f32 speed, bool loop,
                                 f32 transition_time);
u32 anim_layer_queue_active_count(const AnimBlendState *state, u32 layer);
```

- 有效层0–15；NULL或非法层 transition 返回false，active_count返回0。
- 当前项仍由 `active || weight>0` 判定。active_count为当前项0/1加 `queued_transition_active` 0/1；普通顺序待播项不计活动项。
- init/current play将当前 `transition_weight` 设1；其余新增字段清零。destroy继续全清零。
- 公开 `AnimationLayer`/`AnimBlendState` 布局变化，所有树内和外部调用方必须整体重编译；动态FIFO所有权规则不变。

### 空层首项

无当前项、无任何内联/尾待播项时，transition复用play启动首项，count/active_count为1，不创建第二项，不分配内存。

### 第二项激活

已有当前项时，仅当以下条件全部满足才激活第二项：

- 当前无 `queued_transition_active`；
- 当前项符合既有evaluate `had_pose` 规则（层0要求active，非基础层要求active或layer_blend>0）；weight>0但无pose的残留状态原子拒绝；
- 无内联顺序待播项且 `queued_tail_count==0`；
- 当前mode为 `ANIM_BLEND_OVERRIDE`；
- 同层没有进行中的全局crossfade；
- `transition_time` 为有限值。

满足时，第二项写入既有内联clip/speed/loop字段，`has_queued_clip=true`，并设置：

```text
queued_time=0
queued_transition_priority=0
queued_transition_weight=0
queued_transition_time=原始有限参数
queued_transition_active=true
当前 transition_weight=1
```

任何条件不满足均返回false且完整state不变。成功路径不分配、不修改tail pointer/capacity。

## 4. 冲突入口与清理

- 活动期间，同层 `anim_layer_queue_clip` 和再次 `anim_layer_queue_transition` 返回false且状态不变，禁止第三项覆盖。
- 同层 `anim_layer_fade_in/fade_out` 返回false；同层 `anim_crossfade` 为no-op；其他层不受影响。
- 活动期间 `anim_layer_set_mode(..., ANIM_BLEND_ADDITIVE)` 为no-op；设置OVERRIDE无副作用。additive活动混合不在本切片内。
- play/stop清第二项和全部活动字段；play复用当前项即时语义并设当前transition_weight=1，stop设当前transition_weight=0。locomotion清覆盖层对的第二项、活动字段和计时，并将有当前项的覆盖层transition_weight设1。
- 其他既有weight、additive_weight、mask、multilayer和layer_blend接口保持；它们作用于混合后的层姿态，不提供每项独立flags。

这些显式拒绝是首切片兼容性边界，不宣称Cry的fade/crossfade组合已完整交付。

## 5. Priority、Shaping 与独立时间

活动期间每次evaluate先更新第二项priority：

```c
f32 blend_time = L->queued_transition_time;
if (blend_time < 0.0f) blend_time = 1.0f;
if (blend_time == 0.0f) blend_time = 0.0001f;
f32 p = L->queued_transition_priority + fabsf(dt) / blend_time;
p = clampf(p, 0.0f, 1.0f);
```

随后按参考计算两项权重：

```c
raw0 = 1.0f - p;
raw1 = p;
S(w) = (clampf(w,0,1)-0.5f) /
       (0.5f + 2.0f*(clampf(w,0,1)-0.5f)^2) + 0.5f;
weight0 = S(raw0) / (S(raw0)+S(raw1));
weight1 = S(raw1) / (S(raw0)+S(raw1));
```

两项权重存入 `transition_weight` 和 `queued_transition_weight`。priority也保存，供直接断言。

当前项和第二项分别以自己的time/speed/loop推进；第二项duration由自己的clip lookup获得。事件按各自prev/current time和播放方向触发，不能共用当前项时间。两项采样后以weight0/weight1做override位置、旋转和缩放混合，再进入既有layer weight、mask、multilayer、layer_blend和全局输出路径。

手算常量姿态旧4、新8：

| priority | 旧权重 | 新权重 | 输出 |
|---|---:|---:|---:|
| 0 | 1 | 0 | 4 |
| 0.25 | 0.9 | 0.1 | 4.4 |
| 0.5 | 0.5 | 0.5 | 6 |
| 1 | 0 | 1 | 8 |

`dt=0` 不推进priority或两个time；初始输出保持旧4，活动项仍为2。本切片不模拟Cry第二项在weight==0时设置remove-flag、但仅队首被同步移除的特殊副作用。

## 6. 完成、旧项到尾与提升

当前帧仍完成两项时间推进、事件和加权采样。随后：

- `p>=1`：旧项weight为0，移除旧项；
- 当前旧项active、非loop、有效duration>0且到尾：即使 `p<1`，也按参考队首移除规则提升第二项；
- 其他情况保持两项活动。

提升复用 `play_current` 的新动画默认清理，再恢复第二项已经推进的 `queued_time`，不得重置为0。新当前项保留其speed/loop和层weight/additive_weight，清第二项及全部活动字段，当前transition_weight恢复1，count/active_count变为1。新姿态在本次加权采样中已经可见，不套用顺序FIFO“下次evaluate才显示”的规则。

第二项在成为队首前到尾不单独触发移除；提升后单一当前项沿用Break既有非循环结尾行为。repeat/start-after及完整移除flags仍开放。

若第二项激活前旧层已经inactive/fade-out，layer_blend到零后的no-pose路径不得按普通FIFO立即提升或复活层：旧time冻结，第二项priority/time/event继续推进，p<1保持两项活动；p=1提升时也须恢复旧inactive/layer_blend/layer_blend_time，之后按无队列no-pose规则清理。普通顺序FIFO的no-pose行为不变。

## 7. TDD 设计

先在现有 `test_animation` 和 `test_anim_locomotion` 添加字段/API测试，在缺字段/符号时取得编译RED，再实现最小双活动路径。新增CTest注册为0。

至少覆盖：

1. **Shaping与独立time**：负transition_time默认1秒；dt依次0.25/0.25/1.0，旧speed1、新speed0.5，断言4.4/6/8及旧time0.25/0.5/1.5、新time0.125/0.25/0.75；第三次同时覆盖priority过冲夹取，提升后保留0.75。
2. **事件与旧项到尾**：旧duration1、新duration4、transition4，新事件放在0.5以落入既有半开事件区间，dt=1时p=0.25，两项事件均触发且旧结尾仍采样，随后因旧到尾提升，新time=1。
3. **dt=0、零duration和反向dt**：dt=0保持两项；transition_time=0先以dt=0显式断言priority和输出均为有限值，再断言priority=0、旧姿态4和active_count=2，随后以正dt经0.0001下限一次到1；负dt使用fabs推进priority而播放时间按符号推进/夹取，反向姿态测试使用基础层以隔离既有非基础层layer_blend包络。layer weight=0时仍推进两项time/priority并在完成时提升。
4. **active_count与原子拒绝**：普通顺序队列count=2/active_count=1；双活动为2/2。已有待播/tail、第三项、additive、同层crossfade、weight>0但无pose、NaN/±Inf transition_time均原子失败。
5. **清理和兼容**：play/stop/locomotion清活动字段；同层fade/crossfade冲突拒绝，且拒绝前不得提交其他层旧fade；16层、255关节、mask、additive_weight、multilayer、动态FIFO、告警和两个旧golden保持。另以时间变化TRS验证第二项非零time的位置/旋转/缩放采样，并覆盖第二项正向/反向loop-wrap及完整周期事件。

至少实际执行并恢复变异：线性lerp替代shaping、priority不用fabs、提升重置新time、漏第二项事件、旧项到尾不提升、提升先于本帧事件/采样、第三项覆盖、active_count把普通待播算活动、零duration无下限。

## 8. 验证、文档与开放边界

完整门禁包括focused、默认全部目标、未过滤普通CTest、独立fuzz、ASan+UBSan+显式LSan、库级TSan、七项合同、最终HEAD archive/clean、独立逐任务和whole-branch审查、普通推送及实际远端收据。当前普通基线703、fuzz37，新增注册0；实际结果不预写。

同步八份当前文档及 `test_status_ledger.py`，新增第89个 delivered“Cry兼容两项活动override transition”，锚定 `anim_layer_queue_transition`。`cryengine_parity.md` 新增对应source-derived + unit/CTest条目；14 open、32 kept和9个合同文档不变。

仍开放：三到八项活动窗口、additive活动混合、同时多项复杂flags、独立per-animation flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity。网络与Snowflake pin不修改，长期goal不因此complete。
