# Animation 两项顺序动画队列设计

日期：2026-12-28
状态：已实施、独立审查并普通推送；最终本地与远端收据见 `docs/Implementation_Status.md`。
基线：`a067a42583d107040132ef546cabe5bfdbcc96c0`。

## 1. 目标与参考证据

长期目标是与 CryENGINE 行为一致。本切片只交付每层“当前 clip + 一个待播 clip”的真实顺序队列：首次入队启动、第二次入队等待、默认无延迟时非循环到尾或淡出到零后推进。八项活动队列、同时活动动画、delay/repeat/start flags、独立 transition 和 deferred queue 不在本切片内。

参考固定为 CryENGINE v3.1.2 Build 1742：

- `CryAnimation/AnimationBase.h:23-24` 将活动执行队列容量 `MAX_EXEC_QUEUE` 定义为 8。
- `CryAnimation/SkeletonAnim_Queue.cpp:470` 的 AnimationToQueue、`:712-719` 的 AppendAnimationToQueue 提供真实 FIFO 入口。
- `CryAnimation/SkeletonAnim_BlendMan.cpp:58-97` 要求队首激活后才能处理，`:101-124` 处理活动队列。
- 同文件 `:1269-1276` 表明无 transition-delay flag 时后继动画立即激活。
- 同文件 `:298-307` 在层淡出到零后标记队首移除，`:363-372,423-431` 展示 loop/repeat 对结束移除的不同处理。
- `CryAnimation/CommandBuffer_Create.cpp:176-192,211-238` 对各层活动队列建立播放命令。

这些路径还包含复杂 flags 和多动画 transition。本项是默认顺序推进的两项子集，不声称完整 Cry FIFO。

## 2. 方案比较

1. **采用：复用现有 AnimationLayer 作为当前项，每层只增加一个固定待播项和队列查询；在 evaluate 末尾执行推进。** 有真实播放行为且改动有界。
2. **一次实现八项活动队列和全部 flags。** 需要独立 per-animation transition、repeat/start-after 和延迟激活，超出独立切片。
3. **只做存储/访问 API。** 没有求值和推进，不构成真实播放能力，不采用。

选择方案 1。本项不使用动态内存，也不把两项容量写成 Cry 的八项完整容量。

## 3. 数据布局与 API

`AnimationLayer` 新增：

```c
u32 queued_clip_index;
f32 queued_speed;
bool queued_looping;
bool has_queued_clip;
```

新增：

```c
bool anim_layer_queue_clip(AnimBlendState *state, u32 layer,
                           u32 clip_index, f32 speed, bool loop);
u32 anim_layer_queue_count(const AnimBlendState *state, u32 layer);
```

- 有效层为 0–15；NULL 或非法层 queue 返回 false，count 返回 0。
- 当前项由 `active || weight>0` 判定存在；count 为当前项 0/1 加待播项 0/1，因此只可能是 0、1、2。
- 空层首次 queue 调用现有 play 语义，立即启动 clip。
- 已有当前项且无待播项时，保存 clip/speed/loop 并置 has_queued_clip。
- 已有待播项时 queue 返回 false，整个 state 字节不变；非法调用同样原子。
- clip index 不在入队时验证，与现有 play 的延迟 clip lookup 一致。
- 无动态分配、I/O、线程所有权或新依赖。

公开 `AnimationLayer` 和 `AnimBlendState` 固定布局变化，树内及外部调用方必须整体重编译；不承诺旧二进制 ABI 兼容。

## 4. 旧入口与队列生命周期

- `anim_layer_play` 是显式替换入口：取消并清零目标层待播元数据，再启动新 clip。
- `anim_layer_stop` 是整层清空入口：active=false、weight=0、blend=0，并清除待播项；count 变为 0。
- `anim_layer_fade_in` 保留待播项：保存待播元数据和当前 blend，调用 play 后恢复二者，再写 fade duration。
- `anim_layer_fade_out` 保留待播项；淡出到零后按第 5 节推进。没有待播项时，到零最后采样后 weight=0，当前项视为移除，count 变为 0。
- clip crossfade 保留待播项；from/to 仍属于当前项，queue 推进不得被全局 fade-done 覆写。
- `anim_loco1d_apply` 覆盖相邻层的 clip/active/weight，因此清除这两个层的待播项。
- init/destroy 将所有待播元数据清零。

默认无待播项时，除新 fade-out 完成后的 count/weight 清理外，全部旧输出和 golden 不变；fade-out 是上一切片新增 API，其最终停止语义不变。

## 5. 默认推进规则与顺序

待播项只在以下默认条件推进：

1. 当前项 active、非 looping、clip 有效且 duration>0，本帧推进后 time>=duration。
2. 当前项因 fade-out inactive，layer_blend 已到 0。
3. 当前项已经 inactive/blend=0 且有待播项，无需再采样旧项。

looping 当前项不自动推进；调用方可 stop/clear 后重新 queue。

推进算法：

1. 在 evaluate 中记录 `promote_mask`，不在层循环内直接调用 play。
2. 到尾当前帧先完成旧 clip 采样、事件、混合和现有全局 crossfade fade-done，保证旧结尾输出和事件不被提前替换。
3. fade-out 到零当帧允许最后一次零权重采样，之后记录推进；后续帧不得重复旧 clip。
4. 全局 fade-done 完成后，再逐层取出并清零待播元数据，以保存的 clip/speed/loop 调用 play。
5. play 使新当前 clip time=0、layer_blend=1/time=0，保留现有层 weight/additive weight，重置新动画默认 disable flag，并取消同层旧 clip crossfade。
6. 新 clip 从下一次 evaluate 开始显示并按新 speed 推进；本帧不会用新 clip 覆盖旧结尾。

该顺序避免 play 取消 crossfade 后又被本帧 fade-done 写回旧 to_clip。

## 6. TDD 设计

先在现有 `test_animation` 和 `test_anim_locomotion` 中加入字段/API和真实队列测试，在缺字段/符号时取得真实编译 RED，再实现最小元数据、API、旧入口规则和 evaluate 末尾推进。不新增 CTest 注册。

1. **首次/追加/满队列**：空层 queue 立即启动，第二次等待，第三次原子失败；count 0/1/2、非法层和 NULL；保存 speed/loop。
2. **Looping 与非循环**：looping 超过 duration 不推进；非循环在到尾旧帧输出后才换项，新项 time=0、下一次求值显示新姿态，事件顺序正确。
3. **Fade-out 推进/移除**：有待播项时到零后推进，无待播项时当前移除/count=0；后续帧不重复旧采样。
4. **旧入口规则**：play/stop 清空，fade-in/fade-out/crossfade 保留，locomotion 覆盖清除；weight/additive weight/disable flag 与 layer_blend 按规格接续。
5. **兼容性**：16 层、255 关节、mask、additive weight、multilayer gate、layer fade、事件和全部旧 golden 不修改期望值。

至少实际验证以下变异判红并精确恢复：第三次入队覆盖待播项、looping 错误推进、在旧结尾前提前推进、fade-done 后又被旧 to_clip 覆写、fade-out 到零不推进/不移除、play/stop 未清队列、fade-in 丢失待播项、locomotion 未清队列、count 错算当前项。

## 7. 验证与文档

实施时执行 focused 动画、locomotion、公开 C++20 API 和 core_app locomotion、完整普通 CTest、独立 fuzz、ASan+UBSan+显式 LSan、库级 TSan、七项合同和最终 HEAD archive/clean。普通基线为 703 个 CTest 注册，fuzz 基线为 37，本切片新增注册数为 0；实际 PASS/SKIP/耗时按输出记录。

真实 GPU、动态 Cry 可执行差分和完整八项 FIFO 不属于本切片交付声明；未运行平台不得写成 PASS。不修改网络或 Snowflake pin。

同步更新：

- `docs/design/animation_extended.md`；
- `docs/design/core_style_runtime.md`；
- `docs/design/core_app_integration.md`；
- `docs/design/cryengine_parity.md`，新增独立两项顺序队列条目；
- `docs/cross_engine/cryengine_parity_status.md`，新增第 86 个 delivered 行；
- `docs/cross_engine/missing_capabilities.md`；
- `docs/Engine_Modules.md`，保留日期历史并更新当前公开布局；
- `docs/Implementation_Status.md`，只记录实际 RED/GREEN、变异、测试、审查和远端收据。

交付行锚定新 API 名称和实际生产提交 SHA；14 open、32 kept 和 9 个合同文档不变。当前文档必须继续列出八项容量、同时活动动画、flags、独立 transition、deferred queue 和完整 parity 缺口。

## 8. 完成标准与非目标

完成必须同时具有：缺字段/符号 RED、真实入队/推进 GREEN、到尾与淡出顺序、旧入口和失败原子性、关键变异判红、完整验证、独立审查无剩余 Critical/Important、最终 HEAD 合同、普通推送和实际远端核对。远端前进时正常集成，禁止强推。

本切片不交付八项容量、同时活动多动画、delay/repeat/start-after flags、独立 per-animation transition、deferred queue、多 crossfade、基础层完整 FIFO flags、255 以上关节、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 或完整 CryENGINE parity。长期 goal 不因此标记 complete。
