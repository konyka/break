# Animation 动态顺序 FIFO 存储设计

日期：2026-12-28
状态：已实施、独立审查并普通推送；最终本地与远端收据见 `docs/Implementation_Status.md`。
基线：`714904acb697846ca5027e7bd12dab159c956140`。

## 1. 目标与参考证据

本切片只解除当前每层“当前 clip + 一个待播 clip”的存储限制：默认顺序求值保持不变，但允许继续追加两个以上待播 clip，并按 FIFO 顺序逐项推进。不得再把第三项入队失败描述为 Cry 兼容行为。

参考固定为 CryENGINE v3.1.2 Build 1742：

- `CryAnimation/SkeletonAnim_Queue.cpp:470-698` 构造队列项，`:712-719` 通过 `m_arrLayer_AFIFO[nLayer].push_back` 动态追加。
- 同文件 `:719-725` 表明 8 不是 FIFO 总容量上限；超过 16 只产生性能告警，超过 128 仍有额外诊断。
- `CryAnimation/AnimationBase.h:24` 的 `MAX_EXEC_QUEUE=8` 与 `SkeletonAnim_BlendMan.cpp:100-119` 共同表明，8 限制的是本轮参与执行的活动窗口。
- `SkeletonAnim_BlendMan.cpp:58-97` 保留队首激活门，`:1269-1276` 的后续激活还受 transition flags 控制。

因此，本切片只交付动态 FIFO 存储和现有单当前项顺序推进。**八项活动执行窗口、同时活动动画、transition flags/权重、超过 16 项的性能告警和 deferred queue 均保持开放。**

## 2. 方案比较

1. **采用：保留现有内联首待播项，新增动态尾队列。** 前两项总容量路径不分配；第三项起动态扩容。旧字段和大部分测试保持有效，改动集中在队列 helper、生命周期和求值末尾。
2. 用动态数组替换当前项和全部待播项。模型更接近 Cry 内部布局，但会重写 play、fade、crossfade 与全部旧字段访问，风险超出存储切片。
3. 固定八项总容量。实现最小，但第 9 项拒绝仍不符合 Cry 动态 FIFO，不采用。

方案 1 是存储优化的混合布局，不宣称与 Cry 的内部内存布局一致；一致性目标仅限可观察的追加、保存和 FIFO 推进顺序。

## 3. 数据布局与所有权

新增公开尾项类型：

```c
typedef struct {
    u32 clip_index;
    f32 speed;
    bool looping;
} AnimQueuedClip;
```

`AnimationLayer` 在现有 `has_queued_clip` 后追加：

```c
AnimQueuedClip *queued_tail;
u32 queued_tail_count;
u32 queued_tail_capacity;
```

逻辑顺序为：

```text
当前 clip_index/time/speed/looping
    -> 内联 queued_clip_index/queued_speed/queued_looping（has_queued_clip=true）
    -> queued_tail[0]
    -> queued_tail[1]
    -> ...
```

- 当前项仍由 `active || weight>0` 判定；`anim_layer_queue_count` 为当前项 0/1、内联待播项 0/1与 `queued_tail_count` 之和。
- 空层首次入队立即 play；第二次写内联待播项；第三次及以后追加尾队列。
- 尾队列容量从 4 开始几何增长，不设置 8 或 16 的逻辑上限。增长前检查 `u32` 计数和 `usize` 字节数溢出。
- `queued_tail_count<=queued_tail_capacity`；空逻辑队列可以保留已分配容量，count 是唯一有效项边界。
- play、stop 和 locomotion 清逻辑队列但不收缩容量；destroy 释放每层尾指针后清零整个 state。
- `anim_blend_state_init` 只接受未初始化或已 destroy 的状态；重复 init 一个仍持有队列的状态不是隐式 destroy。
- `AnimBlendState` 从本切片起是拥有资源的对象，禁止直接赋值或 `memcpy` 后分别 destroy。树内没有这种拥有状态复制；外部调用方必须整体重编译并遵守所有权约束。深复制 API 不在本切片内。

`animation.h` 顶部“No dynamic memory allocation”约束必须改成“默认前两项无分配；扩展 FIFO 尾队列由 state 拥有并在 destroy 释放”。

## 4. 入队与失败原子性

```mermaid
flowchart TD
    A[anim_layer_queue_clip] --> B{state 与 layer 有效?}
    B -- 否 --> R1[false / count 0，不写状态]
    B -- 是 --> C{存在当前项?}
    C -- 否 --> P[复用 play 启动当前项]
    C -- 是 --> D{已有内联待播项?}
    D -- 否 --> H[写内联 clip/speed/loop]
    D -- 是 --> T{尾容量足够?}
    T -- 否 --> G[溢出检查后几何扩容]
    G -- OOM 或溢出 --> R2[false，旧指针、计数和内容不变]
    T -- 是 --> E[追加 tail[count]]
    G -- 成功 --> E
    P --> S[true]
    H --> S
    E --> S
```

- 临时 `realloc` 指针成功后才提交新指针和容量；失败不丢失旧指针。
- clip index 继续采用延迟 lookup，不在入队时访问 clips。
- OOM、计数/字节溢出、NULL 和非法层均返回 false；失败前不得修改当前项、内联待播项、尾计数或任何有效尾项。
- 测试目标的分配钩子只包裹尾队列 realloc；生产 `engine` 库不编译测试钩子。

## 5. 推进与旧入口

为避免 public play 清空整个队列，拆分内部 `play_current`：只执行现有当前 clip、weight、layer blend、layer count 和 crossfade 重置；public `anim_layer_play` 先清逻辑队列，再调用该 helper。

推进时：

1. 取内联待播项作为下一个当前项。
2. 若尾队列非空，将 `queued_tail[0]` 移到内联槽，memmove 剩余尾项并减少 tail count；否则清内联槽。
3. 调用 `play_current`，保留剩余内联/尾队列，不分配内存。
4. 每次 evaluate 每层最多推进一次，新 clip 仍从下一次 evaluate 可见。

旧结尾事件、旧采样和混合仍先完成，全局 crossfade fade-done 仍先于 promotion。active 非循环到尾才推进；inactive fade-out 等 blend 到零；zero-weight 有待播项时继续时间/事件与完成处理。looping 当前项不自动推进。

生命周期规则：

- play/stop：清内联项和 tail count，保留尾容量。
- fade-in/fade-out：保留完整内联项、尾项和顺序；fade-in 在复用 play 前后保存并恢复逻辑队列。
- clip crossfade：保留完整队列，fade-done 不得覆写新当前项。
- locomotion：清两个目标层的完整逻辑队列。
- init/destroy：分别建立空所有权、释放全部尾容量。

```mermaid
sequenceDiagram
    participant C as Caller
    participant Q as Layer FIFO
    participant E as Evaluate
    C->>Q: queue clip 1（当前）
    C->>Q: queue clip 2（内联待播）
    C->>Q: queue clip 3..N（动态尾）
    C->>E: evaluate(dt)
    E->>E: 旧 clip 时间、事件、采样、混合
    E->>E: 全局 fade-done
    E->>Q: 队首 2 提升，3..N 左移
    Q->>Q: play_current(2)，保留剩余 FIFO
    Note over E: 本帧仍输出 clip 1 结尾
    C->>E: 下一次 evaluate
    E->>E: 从 time=0 采样 clip 2
```

## 6. TDD 与变异验证

先在现有 `test_animation`/`test_anim_locomotion` 增加真实行为测试，在缺字段、helper 或测试钩子时取得编译 RED，再实现最小存储与推进。保留现有 78 个 animation 和 9 个 locomotion 用例；其中旧“第三项因满队列而拒绝”的断言必须改为成功并检查首尾顺序，这是本切片有意改变的能力边界，其他旧断言不放宽。不新增 CTest 注册。

新增覆盖：

1. **超过旧容量**：同一层连续接受至少 17 个 clip，count 随入队递增，第 3、9、17 项不再因旧满队列 guard 失败。
2. **真实 FIFO 顺序**：为各项保存可区分的 clip/speed/loop；逐次到尾只提升原队首，检查旧结尾事件、新项 time=0、下一次求值姿态及剩余 count。
3. **loop/fade/zero-weight**：长 fade-out 不提前推进，到零提升；looping 保持；zero-weight 待播路径不跳过完成处理。
4. **生命周期**：play/stop/locomotion 清全部逻辑队列；fade/crossfade 保留 3 项以上顺序；容量清理后复用，destroy 后指针与状态归零。
5. **OOM 原子性**：测试钩子失败下一次尾扩容，比较失败前后 state、有效尾项和当前姿态；恢复分配后同一调用成功。另覆盖增长算术溢出保护。
6. **兼容性**：16 层、255 关节、mask、additive weight、multilayer、layer fade、locomotion 和两个旧 golden 哈希不变。

至少实际执行并恢复以下变异：第三项仍拒绝、tail 追加覆盖索引 0、count 漏算 tail、promotion 不左移、一次 evaluate 连续清空多项、play/fade-in 丢失 tail、destroy 不释放、OOM 覆盖旧指针、locomotion 只清内联项。每个有效行为变异必须取得预期 RED，并核对生产与功能测试恢复后无差异。

## 7. 验证与文档

 focused 包括 animation、locomotion、公开 C++20 API 和 core_app locomotion；完整门禁包括默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式 LSan、库级 TSan、七项合同、最终 HEAD archive/clean。当前基线为普通 **703 registered**、fuzz **37**；实际 PASS/SKIP/耗时按输出记录，不预写。

需要同步：

- `docs/design/animation_extended.md`、`core_style_runtime.md`、`core_app_integration.md`；
- `docs/design/cryengine_parity.md` 与 `docs/Engine_Modules.md` 的所有权和当前队列说明；
- `docs/cross_engine/cryengine_parity_status.md` 新增第 87 个 delivered 行；
- `docs/cross_engine/missing_capabilities.md` 将“八项活动队列容量”精确写成“八项活动执行窗口及 transition 权重”，不得因动态存储而关闭；
- `docs/Implementation_Status.md` 记录真实 RED/GREEN、OOM/变异、测试、审查和远端收据。

不修改网络或固定 Snowflake `/home/timeshift/opensource/snowflake-pin`。真实 GPU、动态 Cry 可执行差分、QNX 和 `#326` 不属于本切片验收。

## 8. 完成标准与非目标

完成必须具有：字段/钩子编译 RED、超过两项的 FIFO GREEN、跨多次求值顺序、OOM/非法输入原子性、生命周期和事件兼容、有效变异 RED 后精确恢复、完整验证、独立审查无剩余 Critical/Important、最终 HEAD 合同、普通推送和实际远端核对。远端前进时正常集成，禁止强推。

本切片不交付八项活动执行窗口、同时活动动画、delay/repeat/start-after flags、独立 per-animation transition、deferred queue、Cry 超 16 项性能告警、完整多 crossfade、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 或完整 CryENGINE parity。长期 goal 不因此标记 complete。
