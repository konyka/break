# CryENGINE 行为契约与验证台账

## 口径

参考版本固定为 **CryENGINE v3.1.2 Build 1742**。本表把公开可观察行为映射到 Break 测试；`source-derived` 只表示从参考源码提取，不代表已构建或运行参考引擎。`NOT RUN` 和未知项不计入完成。

## 当前契约

| 合约 id | 参考证据 | 行为契约 | Break 验证状态 |
|---|---|---|---|
| `CRY-ACTOR-HEALTH-001` | 游戏逻辑层 `Actor.cpp` 构造函数 | 初始生命和生命上限均为 100 | `unit`：`test_break_kernel_combat`，11/11 |
| `CRY-ACTOR-HEALTH-002` | `Actor.cpp::SetHealth` | 生命不超过上限；只有实际变化并越过非正阈值才进入死亡边沿 | `unit`：`test_break_kernel_combat`，11/11 |
| `CRY-WEAPON-SERVER-001` | `WeaponClientServer.cpp::SvRequestShoot` | 无绑定 Actor 或生命非正的连接不能请求射击 | `unit` + `loopback`：死亡门控、认证绑定与未认证第二连接均有覆盖；完整所有权迁移未完成 |
| `CRY-HIT-SERVER-001` | `GameRulesClientServer.cpp::ServerHit` | 重入 hit 进入 FIFO，随后按序处理 | `unit`：Session FIFO 与禁止重入 pump 已覆盖；参考可执行差分 NOT RUN |
| `CRY-ACTOR-DEATH-001` | `Actor.cpp::NetKill`、`GameRules.cpp::KillPlayer` | 死亡通知驱动客户端状态和表现；客户端不授予伤害 | `loopback`：`test_core_app_network_combat` 验证唯一 DEATH、Aspect dead bit 与事务；完整生产客户端 NOT RUN |
| `CRY-ANIM-JOINT-MASK-001` | `SkeletonAnim.cpp:203-223`、`CommandBuffer_Create.cpp:671-673` | 每关节/层默认启用，显式 0 禁用；Break 新 API 覆盖 0–127，并与旧 64 位掩码兼容组合 | `source-derived` + `unit`：`test_animation` 45/45，相关 CTest 8/8；参考引擎动态差分、完整 virtual layers 与真实 GPU NOT RUN |
| `CRY-ANIM-LAYER-CAPACITY-001` | `SkeletonAnim.h:27`、`SkeletonAnim.cpp:203-245`、`SkeletonAnim_Queue.cpp:86-87,428-433`、`CommandBuffer_Create.cpp:211-213,631-654,671-674` | Break 提供16个定长CPU混合层（0–15）与255关节（0–254）；层16和关节255拒绝，高层override、additive、单槽crossfade、事件及locomotion 14/15保持既有语义 | `source-derived` + `unit/CTest`：animation **56/56**、locomotion **8/8**、focused **4/4**；每层FIFO、多动画队列、额外Cry权重、完整virtual-layer调度、动态参考差分和完整CryAnimation parity未交付 |
| `CRY-ANIM-WHOLE-LAYER-MASK-001` | `SkeletonAnim.cpp:203-245`、`CommandBuffer_Create.cpp:671-674` | `anim_layer_set_all_joints_enabled` 对有效层0–15按 `value & 1u` 设置当前 `bone_count` 个关节（0–254），0/2禁用、1/3启用；空骨架成功且不改状态，NULL或非法层原子失败。整层位与旧64位mask逻辑与，其他层隔离，公开struct布局不变 | `source-derived` + `unit/CTest`：animation **58/58**、focused **4/4**；六项安全变异均RED并恢复，真实姿态覆盖关节0/63/64/254和相邻层。每层FIFO、多动画队列、额外Cry权重、动态参考差分和完整CryAnimation parity未交付 |
| `CRY-ANIM-ADDITIVE-WEIGHT-001` | `CommandBuffer_Create.cpp:82-96,114-116,176-192,649-654`（层0 `BasePlayback`，层1–15五因子 `w0*w1*w2*w3*w4`，`w1=m_arrAdditiveWeights`）、`SkeletonAnim.cpp:159-169`、`SkeletonAnim_BlendMan.cpp:1064-1071`、`SkeletonAnim_Queue.cpp:415-417`、`CryCharAnimationParams.h:671-674`、`CryAction/AnimationGraph/AGAdditive.cpp:137-158`（layer weight与additive weight独立设置） | `AnimationLayer.additive_weight` 与独立setter只接受有限 `[0,1]`，非法输入原子失败且只写目标层；层0默认0且不乘，层1–15默认1并在现有clamp后weight上乘算。公开struct须整体重编译；play/stop保持，旧默认行为和golden不变 | `source-derived` + `unit/CTest`：animation **61/61**、focused **4/4**；手算override **4.5**、additive **5**、crossfade **1.5/2**，七类变异（第4类双向）均RED并恢复。原始越界/NaN/±Inf数值parity、每层FIFO/多动画队列、全局multilayer、动态blending、transition、完整五因子权重链、动态参考差分和完整CryAnimation parity未交付或NOT RUN |
| `CRY-ANIM-MULTILAYER-GATE-001` | `CommandBuffer_Create.cpp:55-66`（层0活动动画以 `CA_DISABLE_MULTILAYER` 与 `m_fTransitionWeight` 汇总allow）、`:82-96,114-116,176-192`（层0 `BasePlayback` 与层1–15虚拟层路径）、`:649-654`（汇总值作为 `w2`）、`SkeletonAnim.cpp:183`、`SkeletonAnim_Queue.cpp:119-123`、`CryCharAnimationParams.h:654-657`（初始allow=1及flag映射） | `AnimationLayer.disable_multilayer` 与独立setter对有效层0–15只写目标层，NULL/非法层原子失败；全部层默认false，只有层0 flag在additive-weight乘法后把层1–15有效权重置0，基础层保留。play重置目标flag，stop/crossfade保持；公开struct须整体重编译，默认行为和golden不变 | `source-derived` + `unit/CTest`：animation **64/64**、focused **4/4**；override **5/4/5**、additive **6/4/6**、crossfade **6/8**，八类变异（第4类双向）均RED并恢复。多基础动画分数汇总、from/to独立flags、任意浮点multilayer、动态blending、transition/FIFO、多动画队列、动态参考差分和完整CryAnimation parity未交付或NOT RUN |
| `CRY-ANIM-TWO-ENTRY-QUEUE-001` | `AnimationBase.h:23-24`（参考 `MAX_EXEC_QUEUE=8`）、`SkeletonAnim_Queue.cpp:470,712-719`（入队/追加）、`SkeletonAnim_BlendMan.cpp:58-124`（队首激活后处理）、`:1269-1276`（无transition-delay时后继立即激活）、`:298-307,363-372,423-431`（淡出到零及loop/repeat结束移除）、`CommandBuffer_Create.cpp:176-192,211-238`（按层活动队列建立命令） | 每层只交付“当前clip+一个待播clip”：`anim_layer_queue_clip` 首次启动、第二次保存、第三次原子拒绝，`anim_layer_queue_count` 只返回0/1/2；looping保持，非循环到尾或fade-out到零后推进，无待播项fade-out到零移除。旧结尾事件/采样/混合和全局fade-done先于promotion，新项time=0且下次求值可见；play/stop清队列，fade-in/fade-out/crossfade保留，locomotion清除。公开struct须整体重编译，旧golden不变 | `source-derived` + `unit/CTest`：animation **72/72**、locomotion **9/9**、focused **4/4**；九类变异均RED并精确恢复。只实现参考八项队列的两项默认顺序子集；**八项活动容量、同时活动多动画、delay/repeat/start-after flags、独立per-animation transition、deferred queue、动态参考差分和完整CryAnimation/CryENGINE parity**未交付或NOT RUN |
| `CRY-ANIM-DYNAMIC-FIFO-STORAGE-001` | `SkeletonAnim_Queue.cpp:470-698,712-725`（动态FIFO `push_back`，超过8仍允许）、`AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:100-119`（8为活动执行窗口） | Break保留当前项和内联首待播项，第三项起以 `AnimQueuedClip` 动态尾队列追加clip/speed/loop并几何扩容，不设8/16项总容量上限；OOM和溢出原子失败。每次evaluate只推进一项，tail 0补入内联并左移余项，旧事件/采样/fade-done顺序不变；play/stop/locomotion清逻辑队列并复用容量，fade/crossfade保留，destroy释放，拥有状态禁止浅拷贝后分别destroy | `source-derived` + `unit/CTest`：animation **82/82**、locomotion **9/9**、focused **4/4**；17项真实FIFO、OOM/字节上限、完整状态原子性和尾项元数据覆盖，九类变异及三项审查补测变异均RED并恢复。**八项活动执行窗口及transition权重、同时活动动画、复杂flags、独立transition、deferred queue、超16项告警、动态参考差分和完整CryAnimation parity**未交付或NOT RUN |
| `CRY-ANIM-FIFO-OVERFLOW-WARNING-001` | `SkeletonAnim_Queue.cpp:712-725`（成功 `push_back` 后按完整FIFO条数 `>16` 告警；`>128` 仅注释） | 动态尾队列成功提交后按当前、内联和有效尾项总数执行 `count>16`；16项静默，17项起每次成功追加一条参考文本WARN，OOM/溢出/非法调用静默，129项无额外ERROR/FATAL或容量限制。模型资源路径前缀不伪造 | `source-derived` + `unit/CTest`：animation **83/83**、locomotion **9/9**、focused **4/4**；真实LogSink验证17..129共 **113** 条WARN和最后129条消息，四类变异均RED并恢复。模型路径前缀、八项活动执行窗口、复杂flags、独立transition、deferred queue和完整CryAnimation parity未交付或NOT RUN |
| `CRY-ANIM-TWO-ACTIVE-TRANSITION-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1101-1276`（后继激活）、`:1319-1379`（priority/shaping）、`CommandBuffer_Create.cpp:176-238,323-364`、`SkeletonAnim_BlendMan.cpp:323-446`、`SkeletonAnim.cpp:320-343` | Break新API交付最多两项同时活动的override clip；普通待播不计active_count。第二项独立time/speed/loop/event，priority按fabs(dt)及负/零time规则增长，1-p/p经shaping，手算4.4/6/8；双采样后p完成或旧到尾提升并保留新time。第三项、additive、无pose和冲突fade/crossfade原子拒绝，play/stop/locomotion清理 | `source-derived` + `unit/CTest`：animation **88/88**、locomotion **10/10**、focused **4/4**；非零time TRS输出7/1.5/45°Z、正反loop-wrap和完整周期事件、其他层crossfade原子性，九类变异均RED并恢复。**三到八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue和完整CryAnimation parity**未交付或NOT RUN |
| `CRY-ANIM-THREE-ACTIVE-TRANSITION-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1319-1379`（独立priority、先前项缩放、shaping/归一化）、`CommandBuffer_Create.cpp:176-238`、`SkeletonAnim_BlendMan.cpp:443-446`、`SkeletonAnim.cpp:320-343` | Break交付最多三项override活动，第三项tail 0保存独立元数据。raw `(1-p1)(1-p2),p1(1-p2),p2` 经shaping/归一化，手算72/7和8.4；三项独立time/event/TRS，每次求值最多移除一个队首并保留第三项元数据。OOM、第四项、zero-weight、预淡出和第二项缺失seeded-pose均有定义 | `source-derived` + `unit/CTest`：animation **95/95**、locomotion **10/10**、focused **4/4**；第三项非零time TRS、loop-wrap、64/7独立lookup、十类变异均RED并恢复。**四到八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue和完整CryAnimation parity**未交付或NOT RUN |
| `CRY-ANIM-FOUR-ACTIVE-TRANSITION-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1319-1379`（独立priority、先前项缩放、shaping/归一化）、`CommandBuffer_Create.cpp:176-238`、`SkeletonAnim_BlendMan.cpp:443-446`、`SkeletonAnim.cpp:320-343` | Break交付最多四项override活动，第四项tail 1保存独立元数据。raw `(1-p1)(1-p2)(1-p3),p1(1-p2)(1-p3),p2(1-p3),p3` 经shaping/归一化，手算14.75和12.4；四项独立time/event/TRS，每次求值最多移除一个队首，第四项左移并保留元数据。容量复用、强制OOM、第五项原子拒绝、zero-weight/no-pose及第二至第四项缺失时的独立采样/seeded-pose均有定义 | `source-derived` + `unit/CTest`：animation **103/103**、locomotion **10/10**、focused **4/4**；第四项非零time TRS、loop-wrap、61/16与57/32 seeded-pose、十一类变异均RED并恢复。**五到八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue、动态参考差分、真实GPU、多平台实体机和完整CryAnimation parity**未交付或NOT RUN |
| `CRY-ANIM-FIVE-ACTIVE-TRANSITION-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1319-1379`（独立priority、先前项缩放、shaping/归一化）、`CommandBuffer_Create.cpp:176-238`、`SkeletonAnim_BlendMan.cpp:443-446`、`SkeletonAnim.cpp:320-343` | `00f440e5` 以tail 2交付最多五项override活动，第六项原子拒绝，`86d0ee8d` 修正完成帧第五项time推进。五项raw `(1-p1)(1-p2)(1-p3)(1-p4),p1(1-p2)(1-p3)(1-p4),p2(1-p3)(1-p4),p3(1-p4),p4` 经shaping/归一化，手算 **67196/3553** 和 **16.4**；五项独立time/event/TRS，每次求值最多移除一个队首，第四/第五项左移并保留元数据。容量复用、强制OOM深尾快照、zero-weight/no-pose、第二至第四项缺失时独立采样及第五项缺失seeded-pose均有定义 | `source-derived` + `unit/CTest`：animation **117/117**、locomotion **10/10**、AIM **5/5**、focused **5/5**；第五项非零time TRS、mid/loop-wrap、16346/3553与6378/3553 seeded-pose及nlerp、十二类变异均RED并恢复。**六到八项、additive、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation parity**未交付或NOT RUN |
| `CRY-ANIM-SIX-ACTIVE-TRANSITION-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1319-1379`（独立priority、先前项缩放、shaping/归一化）、`CommandBuffer_Create.cpp:176-238`、`SkeletonAnim_BlendMan.cpp:443-446`、`SkeletonAnim.cpp:320-343` | `66825c69` 以tail 3交付最多六项override活动，第七项原子拒绝。六项raw `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5),p1(1-p2)(1-p3)(1-p4)(1-p5),p2(1-p3)(1-p4)(1-p5),p3(1-p4)(1-p5),p4(1-p5),p5` 经shaping/归一化，手算 **19547474/851309** 和 **20.4**；六项独立time/event/TRS，每次求值最多移除一个队首，第四至第六项左移并保留元数据。容量复用、强制OOM三项深尾heap快照、zero-weight/no-pose、第二至第五项缺失时独立采样及第六项缺失seeded-pose均有定义 | `source-derived` + `unit/CTest`：animation **124/124**、locomotion **10/10**、AIM **5/5**、focused **5/5**；第六项非零time TRS、mid/loop-wrap、完成帧24/scale 3/180°Z、4600399/851309与3061443/1702618 seeded-pose及nlerp、十三类变异均RED并恢复。**七到八项、additive、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation parity**未交付或NOT RUN |
| `CRY-ANIM-SEVEN-ACTIVE-TRANSITION-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1319-1379`（独立priority、先前项缩放、shaping/归一化）、`CommandBuffer_Create.cpp:176-238`、`SkeletonAnim_BlendMan.cpp:443-446`、`SkeletonAnim.cpp:320-343` | `294b59f2` 以tail 4交付最多七项override活动，第八项原子拒绝。七项raw `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6),p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6),p2(1-p3)(1-p4)(1-p5)(1-p6),p3(1-p4)(1-p5)(1-p6),p4(1-p5)(1-p6),p5(1-p6),p6` 经shaping/归一化，手算 **18218740720/675361351** 和 **24.4**；七项独立time/event/TRS，每次求值最多移除一个队首，第四至第七项左移并保留元数据。容量4到8必要增长、旧尾字节保留、强制OOM四项深尾heap快照、zero-weight/no-pose、第二至第六项缺失时独立采样及第七项缺失seeded-pose均有定义 | `source-derived` + `unit/CTest`：animation **131/131**、locomotion **10/10**、AIM **5/5**、focused **5/5**；第七项非零time TRS、mid/loop-wrap、完成帧28/scale 3/180°Z、4192949070/675361351与1214814876/675361351 seeded-pose及nlerp、十四类变异均RED并恢复。**第八项、additive、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation parity**未交付或NOT RUN |
| `CRY-ANIM-EIGHT-ACTIVE-TRANSITION-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1319-1379`（独立priority、先前项缩放、shaping/归一化）、`CommandBuffer_Create.cpp:176-238`、`SkeletonAnim_BlendMan.cpp:443-446`、`SkeletonAnim.cpp:320-343` | `5e7ce59f` 以tail 5交付最多八项override活动，第九项原子拒绝；`bbea92c2` 仅对八项raw/shaping使用double中间精度，二至七项不变。八项raw经shaping/归一化，手算 **8435512012728/272283820907** 和 **28.4**；八项独立time/event/TRS，每次求值最多移除一个队首，第四至第八项左移并保留元数据。capacity 8直接复用及下一次realloc故障注入、强制capacity 5 OOM五项真实深尾heap快照、zero-weight/no-pose、第二至第七项缺失时独立采样及第八项缺失seeded-pose均有定义；`.25^7` shaped>0，raw0精确为0仍出队 | `source-derived` + `unit/CTest`：animation **138/138**、locomotion **10/10**、AIM **5/5**、focused **5/5**；完成帧32/scale 3/180°Z、独立TRS/event、缺失clip、普通FIFO active_count=1及十七类共19个有效变异轮均覆盖。**additive、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**未交付或NOT RUN |
| `CRY-ANIM-TWO-ACTIVE-ADDITIVE-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1101-1276`（后继激活）、`:1319-1379`（priority/shaping）、`CommandBuffer_Create.cpp:82-96,176-238,323-364`、`SkeletonAnim_BlendMan.cpp:323-446`、`SkeletonAnim.cpp:320-343` | `94079efc` 复用两项活动API交付最多两项additive clip，第三项additive原子拒绝且完整state不变。两项独立time/speed/loop/event/TRS，priority按fabs(dt)及负/零time规则推进，1-p/p经shaping/归一化；additive两项使用neutral seed，override state-local seed不变，当前或第二项clip缺失仍求值。手算覆盖 **7/2.5/7.5**、缺失场景 **6.25/6.75**、层权重 **6.5/2.25** 和独立nlerp分量；逐帧最多提升一个队首并保留第二项time/metadata，zero-weight/no-pose继续且不复活，零duration与反向dt保持有限状态。layer/additive/blend后由层0 multilayer门控，基层保持 **6/2**；旧override和FIFO不变 | `source-derived` + `unit/CTest`：animation **145/145**、locomotion **10/10**、AIM **5/5**、focused **5/5**；mid/loop-wrap、缺失clip、独立TRS、逐帧单项出队、zero/no-pose和十二类有效变异均目标RED并恢复。**三至八项additive、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**未交付或NOT RUN |
| `CRY-ANIM-THREE-ACTIVE-ADDITIVE-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1101-1276`（后继激活）、`:1319-1379`（priority/shaping）、`CommandBuffer_Create.cpp:82-96,176-238,323-364`、`SkeletonAnim_BlendMan.cpp:323-446`、`SkeletonAnim.cpp:320-343` | `72fa4f86` 以空tail的ADDITIVE例外交付最多三项活动，第四项ADDITIVE原子拒绝，OVERRIDE-only守卫与公开布局不变。三项独立time/speed/loop/event/TRS，第三项使用additive-neutral seed，OVERRIDE保留state-local seed；raw `(1-p1)(1-p2),p1(1-p2),p2` 经shaping/归一化得到 **1/7、1/7、5/7**，输出 **477/56、25/7**，逐帧 **3→2→1** 后为 **73/8、4**。第三项缺失、第二项缺失和当前项缺失分别为 **44/7、15/7**，**465/56、24/7**，**473/56、25/7**；首次扩容OOM深尾快照、第三项metadata、zero/no-pose、mid/loop-wrap及零duration/反向dt均有回归。layer/additive/blend后由层0 multilayer门控，组合 **813/112、39/14**，基层保持 **6/2**，旋转按独立nlerp分量计算；旧两项ADDITIVE、OVERRIDE和FIFO不变 | `source-derived` + `unit/CTest`：animation **152/152**、locomotion **10/10**、AIM **5/5**、focused **5/5**；十三类所需RED目标均逐项取得，天然不敏感项与未触及字段单列PASS不变量并恢复。**四至八项ADDITIVE、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**未交付或NOT RUN |
| `CRY-ANIM-FOUR-ACTIVE-ADDITIVE-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1101-1276`（后继激活）、`:1319-1379`（priority/shaping）、`CommandBuffer_Create.cpp:82-96,176-238,323-364`、`SkeletonAnim_BlendMan.cpp:323-446`、`SkeletonAnim.cpp:320-343` | `e4980f11` 以tail 1交付最多四项ADDITIVE活动，第五项ADDITIVE原子拒绝且完整state与两项深尾字节不变，OVERRIDE-only守卫与公开布局不变。正常第四项复用capacity 4且realloc为0；强制第四项扩容OOM保持完整state、pointer/capacity/count及旧尾字节，重试成功，OVERRIDE第五项仍接受。四项独立time/speed/loop/event/TRS，第四项使用additive-neutral seed，OVERRIDE保留state-local seed；raw `(1-p1)(1-p2)(1-p3),p1(1-p2)(1-p3),p2(1-p3),p3` 经shaping/归一化得到 **1/32、1/32、5/32、25/32**，输出 **2677/256、75/16**，逐帧 **4→3→2→1** 后为 **11、5**。第四项缺失为 **1677/256、75/32**，第三项缺失为 **319/32、35/8**，第二项缺失为 **2665/256、149/32**，当前项缺失为 **2673/256、75/16**，第四项time均为 `.03125`。bone1保持 **6/2/90°Z**；公开nlerp首帧z/w **0.1394800533/0.9902248809**、最终 **0.0970662752/0.9952779201**。逐帧最多提升一个队首并保留第四项全部metadata，OVERRIDE清零语义不变；zero/no-pose、mid/loop/reverse-wrap及零duration/反向dt均有回归。layer/additive/blend后由层0 multilayer门控，组合 **4213/512、107/32**，基层保持 **6/2**、identity及bone1旋转；旧两项/三项ADDITIVE、OVERRIDE和FIFO不变 | `source-derived` + `unit/CTest`：animation **159/159**、locomotion **10/10**、AIM **5/5**、focused **5/5**、注册 **704**；十三类27个有效变异轮均目标RED并恢复，两轮弱变异PASS与两轮排除探针单列，PASS不变量不写成失败。**五至八项ADDITIVE、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**未交付或NOT RUN |
| `CRY-ANIM-FIVE-ACTIVE-ADDITIVE-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1101-1276`（后继激活）、`:1319-1379`（priority/shaping）、`CommandBuffer_Create.cpp:82-96,176-238,323-364`、`SkeletonAnim_BlendMan.cpp:323-446`、`SkeletonAnim.cpp:320-343` | `dc8c3f05` 以tail 2交付最多五项ADDITIVE活动，第六项ADDITIVE在分配前原子拒绝且完整state与三项深尾字节不变，OVERRIDE-only守卫与公开布局不变。正常第五项复用capacity 4且realloc为0；强制第五项扩容OOM保持完整state、pointer/capacity/count及两项深尾字节，重试成功，OVERRIDE第六项仍接受。五项独立time/speed/loop/event/TRS，第五项使用additive-neutral seed，OVERRIDE保留state-local seed；raw `(1-p1)(1-p2)(1-p3)(1-p4),p1(1-p2)(1-p3)(1-p4),p2(1-p3)(1-p4),p3(1-p4),p4` 经shaping/归一化得到 **25/3553、25/3553、113/3553、565/3553、2825/3553**，输出 **43968/3553、20352/3553**，逐帧 **5→4→3→2→1** 后为 **103/8、6**。第五项缺失为 **196369/28424、9052/3553**，第四项缺失为 **41143/3553、18657/3553**，第三项缺失为 **348919/28424、20126/3553**，第二项缺失为 **87861/7106、20327/3553**，当前项缺失为 **87911/7106、20352/3553**，第五项time均为 `.015625`。bone1保持 **6/2/90°Z**；公开nlerp首帧z/w **0.2420905894/0.9702536506**、最终 **0.2634702856/0.9646675120**。逐帧最多提升一个队首并保留第五项全部metadata，OVERRIDE清零语义不变；zero/no-pose、mid/loop/reverse-wrap及零duration/反向dt均有回归。layer/additive/blend后由层0 multilayer门控，组合 **32643/3553、13729/3553**，基层保持 **6/2**、identity及bone1旋转；旧两项至四项ADDITIVE、OVERRIDE和FIFO不变 | `source-derived` + `unit/CTest`：animation **166/166**、locomotion **10/10**、AIM **5/5**、focused **5/5**、注册 **704**；十三类19个有效变异轮均目标RED并恢复，类6的 **5→4→3→2** 中间active_count/current clip均为RED，终端 `step5.active_count` 和 `step5.current_clip` 的1/clip 5收敛为PASS不变量，普通第六项acceptor的旧三项深尾PASS，独立提交覆盖旧tail子变异取得深尾RED，缺失第五项弱drop与有效transition-drop分组举证，一个崩溃的count-precommit版本保留并排除。**六至八项ADDITIVE、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**未交付或NOT RUN |
| `CRY-ANIM-SIX-ACTIVE-ADDITIVE-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1101-1276`（后继激活）、`:1319-1379`（priority/shaping）、`CommandBuffer_Create.cpp:82-96,176-238,323-364`、`SkeletonAnim_BlendMan.cpp:323-446`、`SkeletonAnim.cpp:320-343` | `e2516b3f` 以tail 3交付最多六项ADDITIVE活动，第七项ADDITIVE在分配前原子拒绝且完整state与四份深尾字节不变，OVERRIDE-only守卫与公开布局不变。正常第六项复用capacity 4且realloc为0；强制第六项扩容OOM保持完整state、pointer/capacity/count及三份深尾字节，重试成功，OVERRIDE第七项仍接受。六项独立time/speed/loop/event/TRS，第六项使用additive-neutral seed，OVERRIDE保留state-local seed；raw `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5),p1(1-p2)(1-p3)(1-p4)(1-p5),p2(1-p3)(1-p4)(1-p5),p3(1-p4)(1-p5),p4(1-p5),p5` 经shaping/归一化得到 **2825/1702618、2825/1702618、12025/1702618、54353/1702618、271765/1702618、1358825/1702618**，输出 **97155217/6810472、11476355/1702618**，逐帧 **6→5→4→3→2→1** 后为 **59/4、7**。第六项缺失为 **24798171/3405236、2341115/851309**，第五项缺失为 **179363359/13620944、611135/100154**，第四项缺失为 **96068157/6810472、332744/50077**，第三项缺失为 **194009809/13620944、673665/100154**，第二项缺失为 **97138267/6810472、5736765/851309**，当前项缺失为 **97149567/6810472、11476355/1702618**，第六项time均为 `.0078125`。bone1保持 **6/2/90°Z**；公开nlerp首帧z/w **0.1526471599/0.9882807519**、最终 **0.1282635287/0.9917401208**。逐帧最多提升一个队首并保留第六项全部metadata，OVERRIDE清零语义不变；zero/no-pose、mid/loop/reverse-wrap及零duration/反向dt均有回归。layer/additive/blend后由层0 multilayer门控，组合 **138018049/13620944、14881591/3405236**，基层保持 **6/2**、identity及bone1旋转；旧两至五项ADDITIVE、OVERRIDE和FIFO不变 | `source-derived` + `unit/CTest`：animation **173/173**、locomotion **10/10**、AIM **5/5**、focused **5/5**、注册 **704**；十三类22个有效变异轮均目标RED并恢复，显式manifest验证 **13 classes + 22 rounds + 13 exclusions + 0 findings**；类6的 **6→5→4→3→2** 中间active_count/current clip均为RED，最终active_count 1/current clip 6收敛为PASS不变量，正确第七项拒绝的旧四份深尾与未移动pointer为PASS，独立覆盖旧tail子变异取得深尾RED，缺失第六项弱drop与有效transition-drop分组举证，一个后续SEGFAULT的retry-corruption保留并排除。**七至八项ADDITIVE、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**未交付或NOT RUN |
| `CRY-ANIM-SEVEN-ACTIVE-ADDITIVE-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1101-1276`（后继激活）、`:1319-1379`（priority/shaping）、`CommandBuffer_Create.cpp:82-96,176-238,323-364`、`SkeletonAnim_BlendMan.cpp:323-446`、`SkeletonAnim.cpp:320-343` | `ea2c5654` 以tail 4交付最多七项ADDITIVE活动，active_count最大7；第八项ADDITIVE在分配前原子拒绝且完整state与五份深尾字节不变。自然4/4第七项单次扩容4→8并保留旧四项字节；强制第七项扩容OOM保持完整state、pointer/capacity/count及四份深尾字节，重试成功，OVERRIDE第八项仍接受。七项独立time/speed/loop/event/TRS，第七项使用additive-neutral seed，OVERRIDE保留state-local seed；raw `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6),p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6),p2(1-p3)(1-p4)(1-p5)(1-p6),p3(1-p4)(1-p5)(1-p6),p4(1-p5)(1-p6),p5(1-p6),p6` 经shaping/归一化得到 **271765/675361351、271765/675361351、1121525/675361351、4773925/675361351、21578141/675361351、107890705/675361351、539453525/675361351**，输出 **87233384943/5402890808、5230046531/675361351**，逐帧 **7→6→5→4→3→2→1** 后为 **133/8、8**。第七项缺失为 **20689917659/2701445404、1993325381/675361351**，第六项缺失为 **79681035593/5402890808、4690593006/675361351**，第五项缺失为 **21511646797/1350722702、5143733967/675361351**，第四项缺失为 **87042427943/5402890808、5215724756/675361351**，第三项缺失为 **43602673409/2701445404、5227803481/675361351**，第二项缺失为 **87230123763/5402890808、5229774766/675361351**，当前项缺失为 **87232297883/5402890808、5230046531/675361351**，第七项time均为 `.00390625`。bone1保持 **6/2/90°Z**；公开nlerp首帧z/w **0.0830484342/0.9965455120**、最终 **0.0651221584/0.9978772993**。逐帧最多提升一个队首并保留第七项全部metadata，OVERRIDE清零语义不变；zero/no-pose、mid/loop/reverse-wrap及零duration/反向dt均有回归。layer/additive/blend后由层0 multilayer门控，组合 **119650729791/10805781616、6580769233/1350722702**，基层保持 **6/2**、identity及bone1旋转；旧两至六项ADDITIVE、OVERRIDE和FIFO不变 | `source-derived` + `unit/CTest`：animation **180/180**、locomotion **10/10**、AIM **5/5**、focused **5/5**、注册 **704**；十三类23个有效变异轮均目标RED并恢复，显式manifest验证 **13 classes + 23 rounds + 1 exclusion + 8 PASS invariant groups + 0 findings**，24项负向自测通过；class 2同一state-local-seed变异在缺失第七项时另取得neutral position **20689917659/2701445404**、scale **1993325381/675361351** RED，主场景全通道bone0 TRS、首末公开旋转及缺失场景time/event均为PASS不变量；类6终态active_count 1/current clip 7为PASS，class 10普通acceptor旧五份深尾与未移动pointer为PASS，独立覆盖旧tail子变异另取得五份深尾RED，弱missing-position变异单独排除。**八项ADDITIVE、复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**未交付或NOT RUN |
| `CRY-ANIM-EIGHT-ACTIVE-ADDITIVE-001` | `AnimationBase.h:24`、`SkeletonAnim_BlendMan.cpp:1101-1276`（后继激活）、`:1319-1379`（独立priority、先前项缩放、shaping/归一化）、`CommandBuffer_Create.cpp:82-96,176-238,323-364`、`SkeletonAnim_BlendMan.cpp:323-446`、`SkeletonAnim.cpp:320-343` | `824ef510` 以tail 5交付最多八项ADDITIVE活动，active_count最大8；第九项ADDITIVE在分配前原子拒绝且完整state与六份深尾字节不变，OVERRIDE-only守卫与公开布局不变。正常第八项复用capacity 8且realloc为0；强制capacity 5的第八项OOM保持完整state、pointer/capacity/count和五份深尾字节，重试成功并增长到capacity 10，OVERRIDE第八项仍接受而第九项拒绝。八项独立time/speed/loop/event/TRS，第八项使用additive-neutral seed，OVERRIDE保留state-local seed；raw `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7),p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7),p2(1-p3)(1-p4)(1-p5)(1-p6)(1-p7),p3(1-p4)(1-p5)(1-p6)(1-p7),p4(1-p5)(1-p6)(1-p7),p5(1-p6)(1-p7),p6(1-p7),p7` 经shaping/归一化得到 **107890705/1089135283628、107890705/1089135283628、438356945/1089135283628、1809019825/1089135283628、7700341025/1089135283628、34805541433/1089135283628、174027707165/1089135283628、870138535825/1089135283628**，输出 **157029654930259/8713082269024、2381161824089/272283820907**，公开nlerp首帧z/w **0.0430188721/0.9990742598**，逐帧 **8→7→6→5→4→3→2→1** 后为 **37/2、9** 与 **0.0326840182/0.9994657348**。第八/第七/第六/第五/第四/第三/第二/当前项缺失分别为 **70015801347759/8713082269024、3433677545581/1089135283628**，**71118649910617/4356541134512、605748646669/77795377402**，**154593267029949/8713082269024、9350619589191/1089135283628**，**39151534043471/2178270567256、339065926152/38897688701**，**22422470591037/1244726038432、9519220236881/1089135283628**，**11215621143331/622363019216、680269327319/77795377402**，**157028360241799/8713082269024、9524539405651/1089135283628**，**157029223367439/8713082269024、2381161824089/272283820907**，第八项time均为 `.001953125`。bone1保持 **6/2/90°Z**。逐帧最多提升一个队首并保留第八项全部metadata，OVERRIDE清零语义不变；zero/no-pose、mid/loop/reverse-wrap及零duration/反向dt均有回归。layer/additive/blend后由层0 multilayer门控，组合 **209308148544403/17426164538048、2925729465903/544567641814**，基层保持 **6/2**、identity及bone1旋转；旧两至七项ADDITIVE、二至八项OVERRIDE和FIFO不变 | `source-derived` + `unit/CTest`：animation **187/187**、locomotion **10/10**、AIM **5/5**、focused **5/5**、注册 **704**；十三类19个有效变异轮均目标RED并恢复，显式manifest验证 **13 classes + 19 rounds + 9 exclusions + 0 findings**，34项自测（33项负向及1个有效fixture）通过，包含status不变的字面 `{}` actual-record拒绝；每轮188项且CTest exit 8，恢复控制188/188。runner恢复后实测两文件hash并同步status与 `restoration.json`；validator逐轮要求实际记录精确顶层/两文件键、baseline/status一致、flag为true，并独立重算当前文件hash，缺失、部分/额外键、错误轮名、错误hash、false及文件漂移均fail closed。类6终态1/clip 8为PASS，类8缺失neutral position为PASS而scale/time及主输出取得RED，类10普通acceptor旧六份深尾为PASS且独立第九项提交覆盖取得六份深尾RED，类11 count/retry与未触及字段分别记录。新anchor `fill_bind_pose(eighth_pos, eighth_rot, eighth_scl, bc);` 仅由 `824ef510390e8111fb91e142adb6ef1acae761e6` 首次引入，合同-only RED仅缺第102行，GREEN为树半102 delivered/Git半102 rows且均0 findings。**复杂flags、完整fade/crossfade、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**未交付或NOT RUN |
| `CRY-ANIM-REPEAT-LAST-KEY-001` | `SkeletonAnim_Queue.cpp:104-115,676`、`SkeletonAnim_BlendMan.cpp:335-339,353-373,419-440,443-446`；start-after 参考 `:1197-1199,1220-1225,1272-1276` 仍属后续边界 | `c28becc7` 在 `AnimationLayer` 尾部交付逐层显式 opt-in 的 `repeat_last_key` 与当前项 `repeat_count`，默认 false/0；非循环正 duration 正向严格越过尾端保持最后 key、反向严格越过首端保持第一 key并锁存1，恰好端点不锁存，loop优先且清count。普通FIFO与活动transition旧尾端保持，fade-out及transition weight=0仍移除；play/stop/提升/crossfade/locomotion重置count并保留配置。公开定长布局变化要求整体重编译 | `source-derived` + `unit/CTest`：七项新测试，animation **195/195**、locomotion **10/10**、AIM **5/5**、focused **5/5**；八类共18个有效变异轮均目标RED并精确恢复。自动flags默认策略、start-after、独立per-animation flags、deferred queue、动态Cry参考差分和完整CryAnimation/CryENGINE parity未交付或NOT RUN |
| `CRY-ANIM-START-AFTER-001` | `SkeletonAnim_Queue.cpp:674-676,729-792`、`SkeletonAnim_BlendMan.cpp:58-97,110,180-190,323-373,1116-1125,1197-1199,1220-1225,1269-1276` | `467d227b` 在 `AnimationLayer` 尾部交付 `queued_start_after` 与 `anim_layer_queue_start_after`：非空层内联后继先pending，计queue_count而不计active_count，后继clock/priority/event冻结；下一次evaluate帧首在前项loop或repeat_count非零时激活，本帧新形成count不提前激活，激活后清count不回退。loop避免永久等待，无repeat非循环前项到尾走既有首项提升。普通FIFO/即时transition/重复start-after/fade/mode/crossfade原子冲突，play/stop/locomotion清pending；旧无delay立即激活和活动tail不变。公开布局要求整体重编译 | `source-derived` + `unit/CTest`：六项新测试，animation **201/201**、locomotion **10/10**、AIM **5/5**、focused **5/5**；十类共24个有效变异轮均命名行为RED并精确恢复。**内联start-after后继已交付；tail链start-after、通用逐动画flags、start-at-keytime、idle/move flags、deferred queue、自动flags默认策略、动态参考差分和完整CryAnimation/CryENGINE parity未交付或NOT RUN** |
| `CRY-ANIM-START-AT-KEYTIME-001` | `CryCharAnimationParams.h:110-116,834-869`、`SkeletonAnim_Queue.cpp:662-677,729-792`、`SkeletonAnim_BlendMan.cpp:58-110,1119-1125,1205-1217,1269-1276` | `b2a5a79d` 交付当前项与第一个内联后继之间的归一化start-at-keytime。pending计queue_count而不计active_count，priority/event冻结；帧首物化后继 `keytime*duration` seek，严格 `atold<key && atnew>key` 激活，精确等于、大步进和反向不命中。激活从keytime位置推进time/event/TRS；无repeat非循环前项到尾按FIFO提升并保留time3。冲突守卫、活动tail拒绝、play/stop/locomotion清理、ADDITIVE neutral-seed/shaping及旧start-after/no-delay行为保持；公开布局要求整体重编译 | `source-derived` + `unit/CTest`：六项新测试，animation **207/207**、locomotion **10/10**、AIM **5/5**、focused **5/5**；十类共24个有效变异轮均命名行为RED并精确恢复。**内联keytime已交付；空层首项seek、tail/通用flags、idle/move、deferred queue、自动flags、动态参考差分和完整CryAnimation/CryENGINE parity未交付或NOT RUN** |
| `CRY-ANIM-INITIAL-KEYTIME-001` | `CryCharAnimationParams.h:110-116,834-869`、`SkeletonAnim_Queue.cpp:662-672,712-792`、`SkeletonAnim_BlendMan.cpp:58-97,1205-1217` | `11e80d36` 交付空层首项初始seek：首项立即active且queue/active count均为1，独立initial状态与queued后继隔离；首次evaluate只做一次 `keytime*duration` 物化并清状态，dt=0不伪造pre-key事件，后续只发实际跨过的key后事件。缺失/零duration在time0消费，ADDITIVE沿用neutral-seed；play/stop、三种crossfade提交与locomotion两层清理，公开布局要求整体重编译 | `source-derived` + `unit/CTest`：四项新测试，animation **211/211**、locomotion **10/10**、AIM **5/5**、focused **5/5**；六类共20个有效变异轮均命名行为RED并精确恢复。**空层首项seek已交付；tail/通用flags、idle/move、deferred queue、自动flags、动态参考差分和完整CryAnimation/CryENGINE parity未交付或NOT RUN** |
| `CRY-ANIM-LAYER-BLEND-001` | `SkeletonAnim_BlendMan.cpp:269-310`（LayerBlendManager对非0层按active线性增减、duration下限0.00001、clamp及到零移除参考）、`SkeletonAnim.cpp:628-663`（每层动画更新后调用LayerBlendManager）、`SkeletonAnim_Queue.cpp:415-417,428-447`（start设置active/blend duration，stop清active并设置blend-out duration）、`CommandBuffer_Create.cpp:649-654`（`m_arrLayerBlending` 是独立 `w3`） | 层1–15以 `layer_blend`/`layer_blend_time` 和两个fade API实现独立包络；有限非负duration之外原子拒绝。求值先以 `max(duration,0.00001)` 更新并clamp `[0,1]`，fade-out到零当帧仍采样、后续冻结，零duration在dt=0不变而正dt到端点；layer/additive weight后乘blend再经multilayer门控，层0豁免。play/stop、fresh crossfade和locomotion保持即时旧行为，公开struct须整体重编译，旧golden不变 | `source-derived` + `unit/CTest`：animation **68/68**、locomotion **8/8**、focused **4/4**；手算 **4/5/6/8**、**7/6**、恢复 **0.75/7**、clip-crossfade **9.25→4**、零duration additive **6→4**，九类变异（第7类双向、第8类三个旧入口分别）均RED并恢复。基础层fade、负duration、per-animation transition、FIFO/到零队列移除、动态参考差分和完整CryAnimation parity未交付或NOT RUN |
| `CRY-ACTION-UNIFORM-PROJECTILE-001` | `Single.cpp:1491-1512`、`Projectile.cpp:557-579,625-653`、`EntitySystem.cpp:730-732,1206-1242`、`Bullet.cpp:43-68,147-176` | 匀速点弹丸按方向/弹速/继承速度出生，后续整段扫掠，Actor 命中进入权威伤害/死亡，普通遮挡或帧开始到期退出 | `source-derived` + `unit` + `physics` + `loopback`：domain 18/18、scene 18/18、Session 24/24、真实生产服务端/独立客户端通过；完整 projectile 类型、动态参考差分、实体平台、跨机与真实 GPU NOT RUN |
| `CRY-ACTION-PROJECTILE-DAMAGE-DROP-001` | `Single.cpp:1499-1503`、`Projectile.cpp:405-488,582-590,625-653`、`Projectile.h:31`、`Bullet.cpp:35-81`、`Cry_Math.h:370-375,399-403,425,462,477` | 可信武器配置每米衰减和最小距离；严格越过平方阈值后，以原始未归一化方向平移衰减原点，`floorf` 后把有效伤害钳到至少 5，并让 shot、权威事务和 Session 通知使用同一值 | `source-derived` + `unit` + `physics` + `loopback`：domain **33/33**、Session **25/25**、真实 capsule core_app combat **20/20**、net transport **167/167**；采用可移植 `sqrtf` 分支。正式 CLI 已接入；`test_core_app_network_combat_projectile_drop` 实测 accepted=21、DAMAGE=20、DEATH=1、health=0、delayed_hits=20、quiet_frames=1、protocol_errors=0。MSVC fast-sqrt、动态参考差分、实体硬件、跨机与完整 CryENGINE parity **NOT RUN / 未交付** |
| `CRY-NETWORK-PROJECTILE-SPAWN-001` | `Projectile.cpp:1286-1289,1292-1335,242-245`、`WeaponSystem.cpp:346-405` | BRPJ/v1 保存远端弹丸出生的 owner/host、武器配置 id、初始位置、原始方向和继承速度，并以严格事件/弹丸高水位管理只读退役与换代 | `source-derived` + `unit` + `fuzz`：固定 88 字节 canonical codec、固定 64 上限、单 owner store；直接测试与独立参考模型。该 focused-library 条目证据时点不含 Session、生产 core_app 或 socket loopback，后续独立接收见 `CRY-NETWORK-PROJECTILE-RECEIVE-001`，当前生产服务端/独立客户端回路见 `CRY-NETWORK-PROJECTILE-LOOPBACK-001`；这些后续条目不升级本项证据。完整生产客户端、动态参考、跨机与实体平台仍未交付或 NOT RUN |
| `CRY-NETWORK-PROJECTILE-SESSION-001` | `Projectile.cpp:625-653,1286-1289,1292-1335`、`WeaponSystem.cpp:346-405` | 可选 Session 回调在权威弹丸接受后生成 BRPJ SPAWN、在正常完成后生成 canonical RETIRE；BRPJ/BRCE 共用事件高水位，显式 publisher 经既有 Snowflake reactor 单播/广播 88 字节 BRPJ/v1 | `source-derived` + `unit` + `Snowflake outbound queue`：Session **35/35**、focused CTest **4/4**；真实 reactor 观察接收者、消息/版本、canonical 字节、广播顺序与背压。queue 接受不等于对端应用；该条目证据时点不含接收 handler、core_app 回调配置或 BRPJ socket loopback，后续独立库见 `CRY-NETWORK-PROJECTILE-RECEIVE-001`，当前真实回路见 `CRY-NETWORK-PROJECTILE-LOOPBACK-001`，不回溯提升本项证据。远端实体/Launch、动态参考、跨机与 native/CI 仍未交付或 NOT RUN；本地完整回归已实测；首轮验证提交 `1d2bb0b9` 的三项最终 HEAD 合同通过并已 fast-forward 推送，最终状态提交不预写自身 SHA |
| `CRY-NETWORK-PROJECTILE-RECEIVE-001` | `Projectile.cpp:242-245,1286-1289,1292-1335`、`WeaponSystem.cpp:346-405` | 独立 `BreakProjectileSession` 只绑定一个已认证上游，把 canonical BRPJ SPAWN/RETIRE 同步 decode/apply 到自己拥有的真实 store；以一次性 open、close 不重置且不可重开、显式换代和事件高水位保护只读镜像 | `source-derived` + `unit` + `real Session/store handler`：receiver **10/10**、focused CTest **5/5**；真实 manager/codec/store 覆盖 OK、STALE、OVERLOAD、decode/registry/phase 分层、失败原子性、容量释放和换代。该条目仅为 adapter-event 直接注入，证据时点不含 socket loopback 或 core_app 接线；当前真实回路另见 `CRY-NETWORK-PROJECTILE-LOOPBACK-001`，不回溯提升本项证据。远端实体/表现、位置/物理复制、预测、远端 Launch、动态参考、跨机与 native/CI 未交付或 NOT RUN；整分支评审及 NULL stats 修复复审已完成，无开放发现；本地完整门禁 **653 项 = 649 PASS + 4 SKIP + 0 FAIL** 已实测，首轮验证提交 `ec8b0b65` 的三项最终 HEAD 合同通过并已 fast-forward 推送，最终状态提交不预写自身 SHA |
| `CRY-NETWORK-PROJECTILE-LOOPBACK-001` | `Projectile.cpp:625-653,1286-1289,1292-1335,242-245`、`WeaponSystem.cpp:346-405` | core_app 仅在 projectile 模式配置 typed producer 并显式发布 BRPJ；独立客户端把真实 TLS/AUTH-v2 socket envelope 经真实 manager/receiver/store 接收，核对出生字段、跨流顺序、退役和最终空镜像 | `source-derived` + `unit` + `real production-server/independent-client loopback`：普通 accepted/spawned/retired=16/16/16、BRPJ sent/failed=32/0，drop=21/21/21、42/0；两者 active/stale/rejected/overloaded/protocol_errors 均为 0。主实现 focused **9/9（23.22 秒）**，controller 独立复验 **9/9（22.89 秒）**；两项生产变异均 RED 并精确恢复 GREEN。不是完整生产客户端；无远端实体/表现、位置/物理复制、预测、ACK/重试、远端 Launch、动态参考、跨机或实体平台证据。whole-branch 终审发现 RETIRE 前置顺序和 hitscan 计数漏洞，`bd6ba271` 修复后 scoped 复审均 ADDRESSED，无开放发现；focused **12/12**、fuzz **36/36**、真实回路 ASan+UBSan/LSan **8/8**、完整本地回归 **653 项 = 649 PASS + 4 SKIP + 0 FAIL** 已实测；首轮验证提交 `aafc1ba1` 的三项最终 HEAD 合同通过并已 fast-forward 推送，最终状态提交不预写自身 SHA |
| `CRY-NETWORK-PROJECTILE-LIFECYCLE-001` | `Projectile.cpp:242-245,625-653,1286-1289,1292-1335`、`WeaponSystem.cpp:346-405` | 独立测试客户端在真实 core_app TLS/AUTH-v2 回路中于 level 变化的 snapshot 覆盖前 rebaseline receiver，并在实际 socket 重连后以不同非零 welcome session 创建全新 manager/receiver；保留 event 高水位并累计跨连接 spawned/retired | `source-derived` + `unit/focused CTest` + `real production-server/independent-client Linux loopback`：新 CTest 实测 accepted/spawned/retired=18/18/18、active/stale/rejected/overloaded/protocol_errors=0、rebaselines/initializations=1/2，BRCE/BRPJ sent=36/36，两个不同非零 session。implementer 报告计划精确 regex **11/11 PASS**，parent 生命周期 **1/1 PASS** 及受控变异恢复 GREEN；Minor 修正后 SPEC/QUALITY PASS。不是生产客户端或动态 Cry parity；远端 macOS、跨机、实体平台/GPU 和全进程 Lua/core_app TSan 未执行或未交付，旧条目不升级 |

| `CRY-NETWORK-REMOTE-PROJECTILE-001` | `Projectile.cpp:242-245,625-653,1286-1289,1292-1335`、`WeaponSystem.cpp:346-405` | 正式 `core_app --connect` 在 welcome+非零 CSNP 后惰性拥有单上游 manager/receiver，经真实 envelope adapter 应用 canonical BRPJ；CSNP 前拒绝，严格更高 CSNP 只 rebaseline 既有的一次性-open receiver，并分离 World/projectile level | **source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback**：实现 `f69bbbfa820c97c108abdbe3fbb451a3e7038658`；专用双用例 CTest **1/1 PASS**，正常 spawned/retired=2/2、active/stale/rejected/overloaded=0、projectile level=2、init/rebaseline=1/1，World level=1/applied=1/rebased=1/errors=0；早期 CLI=2、errors=1 且 projectile 字段全零。16 项 focused **16/16 PASS（28.27 秒）**，两项生产变异 RED 后精确恢复 GREEN。canonical peer 不是生产服务端；旧条目不升级。macOS 33 项仅注册配置，whole-branch 已评审且 Minor 修复复审通过，focused/fuzz-final/sanitizer/no-tests 已实测；完整全量实测 655 项 = 651 PASS + 4 SKIP + 0 FAIL；首轮验证提交已 fast-forward 交付，远端 macOS 未运行 |
| `CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001` | `Projectile.cpp:242-245,625-653,1286-1289,1292-1335`、`WeaponSystem.cpp:346-405` | 受控共享 User 的生产 core_app 双连接：正式生产客户端被动接收，独立 fire-only 端在接收端 clock-offset READY 后发一次 BRCF；既有 Session fan-out 向两个接收者发布同一 BRPJ/BRCE 序列 | **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**：实现 `7b766190`、评审修复 `d18439fa`/`adf6f2a778d1fdd725b0b251876f96b4c3f4a404`；生产 session=1、fire-only session=2，SPAWN event=1→RETIRE event=4，BRCE/BRPJ sent=4/4，生产 receiver spawned/retired=1/1、active/errors=0，fire=`fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`。whole-branch 无 Critical/Important，三个 Minor 均 ADDRESSED。最终 direct/production/remote **6/6（7.17 秒）**、focused **17/17（29.57 秒）**；旧 17/17（29.28 秒）和 8/8（22.75 秒）保留历史。fuzz **36/36（6.71 秒）**、ASan+UBSan/LSan **13/13（23.95 秒）**；TSan 直接 10/10 + 36/36 + 10/10、canonical 1/1（0.27 秒），真实生产组合 TSan 因 server Lua longjmp/exit 66 在 READY 前中止，**NOT RUN（无通过证据）**。不是通用多人身份或完整客户端；旧条目不升级。未过滤全量 **656 = 652 执行 PASS + 4 既有 SKIP + 0 FAIL（372.63 秒）**，skip 不计 PASS；仓库合同 **3/3（3.60 秒）**，两种 no-tests 及全量后默认复建通过。首轮验证 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b` 合同 **3/3（166.44 秒）**，远端由 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a` fast-forward 至该 SHA，CI NOT RUN、PR=[]；最终状态事务中，提交不预写自身 SHA，须重跑同三项合同后 fast-forward，最终 SHA 由最终 ls-remote/交付回复记录。macOS 34 仅配置 |
| `CRY-NETWORK-PROJECTILE-PRODUCTION-RELOAD-001` | `Projectile.cpp:242-245,625-653,1286-1289,1292-1335`、`WeaponSystem.cpp:346-405` | 同一受控共享 User 生产组合在 level-1 RETIRE 后换级，以 level-2 新 frame 基线再发一次；两代 projectile id=1、event 高水位连续，fire-only 的 RETIRE 读取只作调度屏障 | **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**：实现 `75c9bb3291e17d5f9ef34c8768afd0cadae84320`，无生产代码变化；原单发+reload **2/2 PASS**，生产事件 1/4→rebaseline→5/8，spawned/retired=2/2、level=2、init/rebaseline=1/1，该次 observed `applied=203 acks=203`（合同为 applied==acks>=2，不固定 203）；server accepted/events/BRPJ sent=2/8/8、launched/impacted=2/2，fire=`fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`。正常关闭单发初始 RED 与四项变异 RED/精确恢复 GREEN 有证据；Tasks 1–2 spec compliant + quality Approved、无 findings，当时 focused 18/18。Task 3 whole-branch **Ready=Yes，zero Critical/Important/Minor**；focused 复跑 **18/18（28.44 秒）**（`build-baseline/production-reload-final/01-focused.log`），fuzz **36/36（6.58 秒）**（同目录 `02-fuzz.log`），ASan+UBSan/LSan **14/14（25.13 秒）**、无诊断（`build-combat-asan/production-reload-final/02-asan-ubsan-lsan.log`）；TSan 直接 10/10 + 36/36 + 10/10、canonical **1/1（0.28 秒）**（`build-combat-tsan/production-reload-final/`）。两种 no-tests、完整普通/显式 fuzz 构建通过，仅既有 Lua tmpnam 警告。未过滤全量实测 **657 total = 653 executed PASS + 4 既有 SKIP + 0 FAIL（371.83 秒）**（`build-baseline/production-reload-final/07-full-ctest.log`），SKIP 为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计 PASS；仓库 naming/source-encoding/CI semantics **3/3（3.58 秒）**（`build-baseline/production-reload-final/08-repo-contracts.log`），默认 no-tests 全量后复建通过（同目录 `09-no-tests-after-full.log`），Snowflake-enabled no-tests 此前已通过。首轮验证提交 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4` 的三项最终 HEAD 合同 **3/3 PASS（173.26 秒）**（`build-baseline/production-reload-final/10-final-head-contract-218d50f9.log`）；远端由本地祖先 `f8f6a823049c3f3ac4db72c84c78ab3199e3bc4f` 在干净工作区 fast-forward 至该 SHA，无强推或 master 合并，CI NOT RUN（Actions 为空，不是 PASS）、PR=[]。Step 6 最终状态事务执行中，提交不预写自身 SHA，须在该提交重跑同三项合同后 fast-forward，最终 SHA 由最终 ls-remote/交付回复记录。macOS 35 仅配置，生产 full-process TSan 因已知 Lua longjmp 边界 **NOT RUN（无通过证据）**，未为制造失败而重跑。不回溯升级旧条目，不是通用多人身份或完整 CryENGINE parity |
| `CRY-NETWORK-PROJECTILE-INFLIGHT-RELOAD-001` | `Projectile.cpp:242-245,625-653,1286-1289,1292-1335`、`WeaponSystem.cpp:346-405` | 同一受控共享 User 生产组合在 level-1 CSNP `frame_id>=450` 后发首发，以真实 SPAWN event=1/id=1/level=1 证明存在，拒绝早到 level 2 或旧代 RETIRE；换级清 active/pending 而不伪造完成，level-2 新 frame 基线后再发并完成新代 | **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**：实现 `49c106b17e1ede1f2ee319d0c8bca79a13585ae1`，无生产代码变化；生产事件 1 spawn→rebaseline(active=0、无旧 RETIRE)→3 spawn→6 retire，spawned/retired=2/1、active/stale/rejected/overloaded=0、level=2、init/rebaseline=1/1，该次 observed `applied=219 acks=219`（合同为 applied==acks>=2，不固定 219）；server accepted/events/launched/impacts/BRCE sent/BRPJ sent=2/6/2/1/6/6，fire=`session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`。fire-only 只 decode 调度，不是接收证据。replacement capacity=1 的直接第二发证明 pending 释放；有效正常退出旧 RELOAD RED 与四项变异 RED/精确恢复 GREEN 有证据，暂存 receive-failure attempt 根因未确立且不作 qualifying RED/修复声明。Tasks 1–2 integration/direct **4/4**、当时 focused **19/19**，任务级 **spec compliant + quality Approved，无 findings**。Task 3 whole-branch **Ready=Yes，zero Critical/Important/Minor**；focused 复跑 **19/19（28.61 秒）**，fuzz **36/36（6.60 秒）**，ASan+UBSan/LSan **15/15（24.71 秒）**且无诊断；直接 TSan **10/10 + 36/36 + 10/10**、canonical **1/1（0.28 秒）**。两种 no-tests、完整普通/显式 fuzz 构建通过，仅既有 Lua tmpnam 警告。修正后完整 **658** 项实测 **654 PASS + 4 个既有 SKIP + 0 FAIL（377.02 秒）**，skip 不计 PASS；追加修正提交 `d6f96c74eceff505a466939f5fb1e6e3637578fa`，最新 scoped 复审 **Ready=Yes、零 findings**。最终 HEAD 合同与远端交付见末节，未实际执行前不写结果。macOS 36 仅配置，生产 full-process TSan 因已知 Lua longjmp **NOT RUN（无通过证据）**，未为制造失败而重跑，永不写成 PASS。不回溯升级旧条目，不是通用取消、通用多人身份或完整 CryENGINE parity |
| `CRY-NETWORK-REMOTE-COMBAT-001` | `WeaponClientServer.cpp:134-164,499-504`、`Actor.cpp:3416-3430,3474-3480`、`Player.cpp:3411-3513,3853-3864` | 正式 `core_app --connect` 在 welcome+非零 CSNP 后 decode/apply canonical BRCE 到固定 User/Chaser 的只读镜像；严格处理 event 高水位、最新完全相同重放、SHOT/DAMAGE/DEATH/REVIVE 状态和更高代健康失效，客户端不裁决伤害/复活 | **source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback**：实现 `22131d34289b30d6014192ca03441c33416de4c0`、`723444ce1497fd3fa152c9ae75bd7f183cb35d10`，评审修复 `64ff9290f68243310d740c35061bb6fa8f3a34b1`；直接 10/10，canonical 生产 CLI 覆盖全部 kind、duplicate、早期/冲突、四类无效输入与 level 2，`combat_trace_failure` 另由 `test_core_app_remote_driver` 组件证据覆盖，最终 shots/damage/death/revive/duplicates/highwater=`1/3/1/1/1/6`、health=93。**另有 real core_app production-server/production-client Linux loopback**：单发/reload/inflight 的 shots/damage/highwater=`1/1/3`、`2/2/7`、`2/1/5`，只证明生产 SHOT/DAMAGE，不证明生产 DEATH/REVIVE。Task 2 focused 10/10，五项变异 RED/恢复 GREEN；macOS 37 仅配置。agent-787 scoped 复审三项 ADDRESSED、deferred Minor 已解决；Task 3 focused 10/10、fuzz 36/36、ASan 19/19、直接/canonical TSan 通过，最终未过滤 660=656 执行 PASS+4 SKIP+0 FAIL；最终 HEAD 合同见 Task 3 report；首轮 Step 5 已 fast-forward 到 `201271a53977d30eab8b2783689c8d4ec8f166d8` 且 ls-remote 一致，CI NOT RUN（无 Actions 行）、PR=[]；最终状态 HEAD 不预写自身 SHA，后续合同/fast-forward PENDING；BRCF、Aspect、通用身份、远端表现和动态 Cry 未交付，旧条目不升级 |
| `CRY-NETWORK-REMOTE-COMBAT-ASPECT-001` | `Player.cpp:3411-3513,3853-3864`、`Player.h:350-357`、`Actor.cpp:3416-3430,3474-3480`、`WeaponClientServer.cpp:134-164,499-504` | 正式 `core_app --connect` 以独立 manager/session/store 接收当前 combat 8-schema BRFG/BRA1；只在目标 record epoch 前进时投影健康/flags，并要求 Aspect 完成 sequence 严格晚于最新 BRCE 健康事件、health/dead 相符且未知 flags 为零；更高 CSNP 使当前投影失效而保留接收高水位 | **source-derived + unit/focused**：实现 `48ab8edd3238e59a2e372012d25f7c250ee88d02`、`796b1ece81a9766d018857b5e706c43281c88059`，评审修复 `b0db0936b4d6aad5eb7cd7d9643bedcd66f418ce`；直接 **13/13 + 8/8**，五项变异 RED/精确恢复 GREEN。**real production-client/canonical-test-peer Linux loopback**：分片/duplicate、暂时 mismatch、DEATH/REVIVE、level 2 和五次 false→true，最终 epoch=6、converged=1；canonical DEATH/REVIVE **不是**生产服务端证据。**real core_app production-server/production-client Linux loopback**：single/reload/inflight 均最终 health=93/flags=0/converged=1，reload/inflight 证明 level-2 失效与再收敛，仅证明生产 SHOT/DAMAGE+Aspect。Task 2 **12/12（5.61 秒）**，修复后 **15/15（24.56 秒）**。最终修复 `b7fe43812181f6bca0ae60ad797724b4335a5222` 的 agent-793 scoped 复审将两项发现标为 ADDRESSED、无新破坏、deferred Minor 关闭；fresh focused **15/15（24.58 秒）**、fuzz **36/36（6.55 秒）**、ASan+UBSan/LSan **22/22（26.49 秒）**、直接/canonical TSan 均通过，未过滤复跑 **662 = 658 执行 PASS + 4 SKIP + 0 FAIL（370.31 秒）**；精确验证 HEAD 合同输出见 Task 3 report；首轮 Step 5 已从 `9cf0398b407e5418d73554e0d36a35edfffa915f` 普通 fast-forward 到 `00ec0ebfcde816ac0d4825e2215abbb95d17f969` 且 `ls-remote` 一致，CI NOT RUN（Actions 无行）、PR=`[]`，无强推/master 合并。Step 6 最终状态提交不包含自身 SHA、不声称已推送，须 fresh 合同后由 controller 最终推送，此前 PENDING。macOS 39 仅配置，生产 full-process Lua/core_app TSan NOT RUN。不回溯升级旧条目；BRCF、通用身份/schema、远端表现和动态 Cry 仍开放 |
| `CRY-NETWORK-PROJECTILE-PRODUCTION-LETHAL-001` | `Actor.cpp:3416-3430,3474-3480`、`GameRules.cpp:1056-1065`、`Player.cpp:3411-3513,3853-3864`、`Projectile.cpp:625-653` | 受控共享 User 的生产 core_app 服务端、正式生产客户端和独立 fire-only 端在同一 level 完成 16 个逐 id canonical 请求；15 次伤害产生唯一 DEATH，致死屏障后才允许死亡后的第 16 发，且不再产生 DAMAGE/DEATH；BRCE highwater=63 与 projectile RETIRE 64 分离，收敛为 14 个普通边沿加 1 个 coalesced 致死对边沿 | **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**：实现 `7f6afba85ec39f1ea0db8ef33ea0f3d0328d8199`、三项合同修复 `83ea4b7062f03fbaa078856948a32cb71c9c3317`，无永久生产差异；最终 lethal/single/reload/inflight/CI **5/5 PASS（0.56 秒）**，verbose lethal **1/1 PASS（0.27 秒）**，三项定向变异均实际 RED、SHA-256 恢复并 GREEN。最终 shots/damage/death=`16/15/1`、health=-5/dead=1、Aspect=-5/flags=1/converged=1、convergences=15，server 双份 BRCE/BRPJ=64/64，fire=16/clean EOF。只增加该窄 DEATH 证据，不回溯升级旧条目；canonical REVIVE 无关，无 BRCF/remote presentation/动态 Cry 声明。whole-branch/scoped 评审零开放发现，fresh full/fuzz/sanitizer 已通过；Step 5 完成且首轮已普通 fast-forward 至 `526a5b04dc74c4b912501edb50eaedfb9097b533`，CI NOT RUN、PR=`[]`；本地最终状态 HEAD 须 fresh 合同并由 controller 最终 fast-forward，Step 6 在此之前 PENDING；macOS 40 仅配置，生产 full-process Lua/core_app TSan NOT RUN；2026-12-12 追加限定：该 lethal 测试并非确定性稳定（`576b8392` 8/120、`34b91b38` 3/190 失败，第 16 发偶为 BLOCKED），见本文件该条目“最终评审与门禁”小节 |
| `CRY-NETWORK-REMOTE-INPUT-FIRE-001` | `CryEngine/CryAction/ActionMap.cpp:234-345`、`Game/GameDll/WeaponInput.cpp:54-69,75-80` | 正式 `core_app --connect --scenario --input-bindings` 以共享 `BreakKernelActionMap` 只在事件前未按下、事件后 just-pressed 的精确绑定源上追加一次开火意图；视图门控（accepted==presented level、presented tick==最新 CSNP frame、唯一 User/Chaser 身份、finite 方向）通过后经既有 remote envelope 发送 canonical BRCF，只有匹配 level+transaction 的 SHOT 才解除 quit 等待；客户端不创建权威 kernel，World/combat/Aspect/projectile 接收仍只读 | **source-derived + unit/canonical + real core_app production-server/production-client Linux loopback**：实现 `552b5b1c`、`876d52d3`、`0c381d17`、`827be58f`、`6fca95c9`；组件 `test_core_app_remote_input` **13/13**（输入游标修复后 **15/15**，补放服务端跳帧时的输入 tick），canonical fire/reload/timeout/EOF 与真实两进程 `test_core_app_network_remote_input_fire` 均 PASS；四项定向变异（忽略 pressed、release 入队、SHOT 不查 transaction、移除 presentation gate）实际 RED 并精确恢复 GREEN。Break 的 BRCF wire、固定 User/Chaser 和固定瞄准不是 Cry 原始协议；无动态 Cry 差分。旧 fire-only 生产条目不升级。Task 6 fresh（代码 HEAD `de0bb8f3`）：未过滤 **673 = 669 PASS + 4 SKIP + 0 FAIL（374.84 秒）**、fuzz **36/36**、ASan+UBSan/LSan **33/33**（真实两进程 ASan 5/5）、TSan 直接 124/124 + canonical fire 7/7、lethal 0/20 失败、两种 no-tests 与仓库合同 6/6 通过；验证提交 `d20f6febe51f061e8213e017da60b96390a032cb` HEAD 合同 3/3，首轮已从 `1b8a23f34fb6887be9f406f5f65ba9fda235c2bf` 普通 fast-forward 至该 SHA 且 `ls-remote` 一致；CI **NOT RUN**（Actions 无行），PR=`[]`；最终状态 HEAD 不预写自身 SHA，须重跑三项合同后由主代理 fast-forward，此前 PENDING；生产 full-process Lua/core_app TSan NOT RUN，macOS 49 仅配置（终审修复轮 46→49） |
| `CRY-NETWORK-HITSCAN-SERVER-ORIGIN-001` | `Game/GameDll/WeaponClientServer.cpp:134-164,418-495`、`Game/GameDll/WeaponSystem.cpp:409-416`、`Game/GameDll/Single.cpp:1632,2058-2105,2773-2818` | 注册服务端起点回调的 `BreakCombatSession` 在 hitscan 分支不再用 BRCF 的 origin 结算：取服务端起点（core_app 为权威 User 位置 + 0.25 眼高），方向指向客户端声称命中点 `origin + normalize(direction) * max_distance`，射线长度为两点距离；回调失败、输出非 finite、方向退化、声称点非 finite 或与服务端起点重合时拒绝，不扣弹、不发事件、不标记 replay，同 sequence 可重投；起点偏差大小不是拒绝条件；本条目交付时 projectile 分支不调用回调、仍用客户端 origin/direction，该缺口已由后续 `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001` 在注册回调时收窄（弹丸同样从服务端起点发射）；`max_distance` 仍来自客户端，射线截断在声称点是 Break 自身限制 | **source-derived + Session unit + core_app component + 测试客户端/真实 core_app 服务端两进程 Linux loopback**：实现 `9affae05`、`a30b8d41`、`40e2fb53`，测试加固 `cf5e3736`（`test(combat): lock hitscan server origin geometry`）；`test_break_combat_session` **42/42**、`test_core_app_combat` **23/23**、`test_core_app_network_combat_origin_tamper` PASS（篡改起点后 hit_distance=6.98566 来自服务端眼位，误差 4.8e-7 ≤ 0.01，命中点在服务端眼位→声称点线段上，偏离 0）；五项定向变异实际 RED 并精确恢复 GREEN。无散布、`weaponPosition`/helper、准星辅助或回溯起点；生产 remote fire 走 projectile 路径，不覆盖 hitscan 分支（弹丸路径自 `19d22cda` 起调用同一回调，其弹丸起点见 `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001`）；origin_tamper 依赖结算帧 CSNP 到达客户端，8 槽 outbox 溢出会误报 FAIL，fresh 重复 ASan 10/10、普通树 0/20 失败；无动态 Cry 差分；旧条目不升级。整分支终审修复 `4b07f149` 后 Ready to merge。fresh 门禁（代码 HEAD `4b07f149`，规格 §9.1）：未过滤 **674 = 670 PASS + 4 SKIP + 0 FAIL（383.48 秒）**，SKIP 不计 PASS；fuzz **36/36**；ASan+UBSan/LSan **36/36（43.47 秒）**，0 诊断；origin_tamper ASan 每次匹配帧 32、误差 4.76837e-07、偏离 0；TSan 直接 **153/153**、canonical fire 7/7；lethal 0/10 失败；两种 no-tests 与仓库合同 6/6 通过。首轮交付已将 `origin/cryengine-behavior-parity` 从 `2b10771de8ff2b38e31f9bba0cd6bdb454d553cc` 普通 fast-forward 到验证提交 `c898552b68c699fcc51e0f698f527768caeaf908`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。验证提交精确 HEAD 三项合同 **3/3 PASS（173.20 秒）**。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。生产 full-process Lua/core_app TSan **NOT RUN**；macOS 50 仅配置 |
| `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001` | `Game/GameDll/WeaponClientServer.cpp:134-164,418-467`、`Game/GameDll/WeaponSystem.cpp:124,409-416`、`Game/GameDll/Single.cpp:1632,2020-2055,2058-2105,2773-2818`、`Game/GameDll/Projectile.cpp:625-653` | 注册服务端起点回调的 `BreakCombatSession` 在 projectile 分支与 hitscan 共用同一 helper：弹丸从服务端起点（core_app 为权威 User 位置 + 0.25 眼高）发射，方向指向客户端声称命中点 `origin + normalize(direction) * max_distance`；速度、继承速度、寿命不变，飞行不在声称点截断（仅此一点与 Cry `Launch` 一致，继承速度见未交付缺口）；BRPJ SPAWN 的 `initial_position/initial_direction` 与 `pending->request` 均为服务端值；回调失败、输出非 finite、方向退化、声称点非 finite 或与起点重合时在占用 pending、继承速度和发射之前拒绝，不扣弹、不发事件、不标记 replay，同 sequence 可重投；未注册回调时与之前逐位相同 | **source-derived + Session unit + 测试客户端/真实 core_app 服务端两进程 Linux loopback**：实现 `19d22cda`、`f3ae4e21`；`test_break_combat_session` **46/46**（含不共线方向用例）；`test_core_app_network_combat_projectile_origin_tamper` PASS（客户端起点放在 Chaser 前 1 m，服务端 SPAWN 位于第 32 帧 User 眼位，误差 0，距篡改起点 2.906 > 1.0，方向与“眼位→声称点”点积 1）；三项定向变异实际 RED（含 tamper 捕获）并精确恢复 GREEN，终审修复波追加第四项（服务端起点+客户端方向），仅新增不共线用例在 Session 中 RED，诚实模式与 tamper 两进程也 RED；SPAWN 方向来源除该单元用例外也由 tamper 区分（点积容差 1e-4，被篡改方向 0.999457，余量约 5 倍）。诚实模式 `test_core_app_network_combat_projectile` 不区分起点来源，只靠 tamper；生产 fire-only/remote fire 路径不检查起点，只靠既有数值回归；无散布、`weaponPosition`/helper、准星辅助或回溯；serverSpawn 弹药在 Break 中无对应类型；无动态 Cry 差分；旧条目不升级。整分支终审修复后 Ready to merge。fresh 门禁（代码 HEAD `34b91b38`，规格 §9）：未过滤 **675 = 671 PASS + 4 SKIP + 0 FAIL（385.10 秒）**，SKIP 不计 PASS；fuzz **36/36**；ASan+UBSan/LSan **37/37（63.48 秒）**，0 诊断，projectile_origin_tamper 与 origin_tamper ASan 各 10/10、`combat_projectile`/`_drop`/`_lifecycle` 各 5/5，结果逐次相同；TSan 直接 **157/157**、canonical fire 7/7；普通树 projectile_origin_tamper 0/20 失败；两种 no-tests、仓库合同 6/6 通过。既有 `test_core_app_network_remote_projectile_production_lethal` 偶发失败（基线 `576b8392` 8/120、HEAD 3/190，含门禁内 1/10；第 16 发 RETIRE 为 BLOCKED 而非 IMPACT），不是本切片引入，留待下一切片修复。首轮交付已将 `origin/cryengine-behavior-parity` 从 `576b839200a8df83eda17a9066988a53b456755f` 普通 fast-forward 到验证提交 `7a80023bf262f56e8e41f0ad01a1a7b833fdceee`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。验证提交精确 HEAD 三项合同 **3/3 PASS（179.01 秒）**。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。生产 full-process Lua/core_app TSan **NOT RUN**；macOS 51 仅配置 |
| `CRY-AI-DEAD-AGENT-001` | `CryEngine/CryAISystem/Puppet.cpp:1521-1550`、`CryEngine/CryAISystem/CAISystem.cpp:3118-3132,3192`、`CryEngine/CryAISystem/CAISystemUpdate.cpp:692-699`、脚本 `BasicActor.lua:1713,1827`（参考包 `Code/` 同级脚本目录下的 `Scripts/Entities/actor/`） | Actor 生命降到 0 或以下后，core_app Chaser 不再感知、规划或转向，保持最后位置；活着时行为不变 | **source-derived + unit + 两进程/三进程 Linux loopback**：`test_core_app_runtime` 新用例 `dead_chaser_stops_chasing`（先 RED 于“死亡后仍移动”，实现后 97/97）；四个会击杀 Chaser 的 combat loopback 改为“除冻结 Chaser 外与离线 trace 一致”并断言死亡后位置不变；`test_core_app_network_remote_projectile_production_lethal` 修复前普通树 2/300 失败、注入 5–20 ms 客户端延迟时 4/5 失败，修复后普通树 0/200、同样延迟 0/30。只对齐“死亡 agent 停止 AI 更新”，不含尸体登记、组/编队释放、`AIEVENT_DISABLE`、布娃娃或 REVIVE 后重新启用；无动态 Cry 差分 |
| `CRY-ACTION-WEAPON-SPREAD-001` | `Single.cpp:300-310,1567,2115-2126,2461-2506,2606-2646,2758-2765,2773-2780,2842`、`Single.h:296-323`、`CryEngine/CryCommon/Cry_Matrix.h:405-415,487-506`、`CryEngine/CryCommon/Cry_Vector3.h:1502-1516`、`CryEngine/CryCommon/TArray.h:8` | 武器可选散布参数（min/max/attack/speed_m 与用于散布衰减的 recoil decay）；装备时散布重置为 min；开火用当前值，下一次更新加 attack、减 `frame*(max-min)/recoil_decay`，按参考 `CLAMP` 宏夹取（`min > max` 时得 max），attack 为 0 时恒为 min；总散布为 `当前值 + |v|*speed_m`；`ApplySpread` 的 VDir→Ang3→XYZ 旋转（Y-up 与 Z-up 以行列式 1 的轴映射互换）；Session 在服务端方向确定后、继承速度之前施加散布，散布为 0 时方向逐位不变 | **source-derived + kernel/Session unit**：`test_break_kernel_weapons` **22/22**（旋转与参考公式双精度结果 ≤2e-6，状态机与 `CLAMP` 反序用例、参数校验）；`test_break_combat_session` **53/53**（hitscan 两发用 min 与 min+attack，projectile 速度项与“先散布后继承速度”，零散布逐位不变且不抽随机数）；kernel 五项、Session 四项定向变异实际 RED 后恢复 GREEN。随机数为 Session 种子 splitmix64，不是参考 `Random()` 的引擎随机流；无 stance/角速度/双持/zoom/`m_recoilMultiplier`/AI 例外；未注册速度回调时速度项按 0（hitscan 经可选 `shooter_velocity`、projectile 经继承速度回调）；recoil maxx/maxy≤0 时的 ResetRecoil 与按需更新未建模；core_app 默认关闭；2026-12-12 后续新增 `--combat-weapon-spread`（SCAR 参数、每 tick 推进）与真实两进程 `test_core_app_network_combat_spread`（seed 394，User 速度 5.1 m/s，两发 hitscan，首发偏离 1.1472° 与含速度项的小角度近似值 1.1471° 相差 ≤0.02°，不含速度项时为 0.188°；第二发在参考上界内）；真实两进程 `test_core_app_network_combat_projectile_spread`（`--combat-projectile --combat-weapon-spread`，seed 394）SPAWN 方向偏离 1.14705° 与期望一致、继承速度沿散布后方向核对、弹丸命中；`_spread_tamper` 把 BRCF 起点侧移 2 m、方向重新指向同一声称点（与服务端方向差 20.1°），SPAWN 偏离服务端线 1.14722° 与期望一致、偏离客户端方向 19.75°，证明散布作用于服务端方向；生产 remote fire 回路无散布证据；无动态 Cry 差分 |
| `CRY-NETWORK-PROJECTILE-INHERITED-VELOCITY-001` | `Single.cpp:2020-2055,2109-2111,2773-2780`、`Projectile.cpp:625-653` | 注册继承速度回调的 projectile Session 只继承射手速度在开火方向上的分量：`v * max(0, dot(normalize(v), dir))`，`|v|² <= 0.01` 时为零；注册 `shooter_origin` 时 `dir` 是服务端结算的发射方向，否则是客户端方向；回调输出非 finite 时在发射前拒绝；BRPJ SPAWN 的 `inherited_velocity` 与实际发射一致 | **source-derived + Session unit + 测试客户端/真实 core_app 服务端两进程 Linux loopback**：`test_break_combat_session` **49/49**（新增缩放规则、服务端方向、kernel 发射失败无副作用三个用例）；独立客户端用匹配帧与最近的更早一帧 User 快照独立测速，对每个 SPAWN（含零值）核对继承速度，`combat_projectile`/`_drop`/`_lifecycle` 分别核对非零 3/3/5、零值 13/18/13，驱动要求两类都 ≥1；“不缩放”“按客户端方向缩放”“始终为零”三项变异实际 RED，恢复后 GREEN。core_app 射手速度仍是相邻 tick 位置差（不是物理体速度）；无 `IWeaponFiringLocator`；|v| 超过约 1.8e19 时点积溢出得零（Cry 不会）；无动态 Cry 差分；旧条目不升级 |
| `CRY-NETWORK-REMOTE-PREDICTION-IDLE-RECONCILE-001` | `NetPlayerInput.cpp:40,181-191`、`Player.cpp:419-422` | 服务端 pre-physics 在无新输入时沿用最近消费输入；生产客户端以 BRPS v2 的 `(input_tick,sim_step)` 插入已经报告的重复步，保持真实输入 `T`/上下文 `T+1` 与 idle 输入 `P`/上下文 `P+1` 分离，以服务端步校正，并在 scenario 完成后有界排空到 wire/predictor 均无 pending | **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**：实现 `4b0a0cd0`、`f7b4ee1b`、`5e7b6bd6`、`973efe69`；prediction **19/19**，最终 focused **6/6（8.09 秒）**，controller **6/6（8.18 秒）**，额外 loopback **5/5（4.01 秒）**。对应普通生产回路分别观测 `last=acked=33`、`corrections/replayed/failures/deferred/timing_resyncs=0`、`converged=1`、`aligned_mispredicted=0`，idle 为 507（8.22 秒 focused）、509（额外重复第五次）、566（8.09 秒最终恢复），属于不同调度观测而非固定值。跳过 idle 和错误 idle 上下文变异均 RED；自测符号仅在 test driver。whole-slice `agent-903` 的两项 Important 由 `e593bee5` 修复，`agent-905` 均确认 ADDRESSED；entry-zero `Q+1`/context/bytes 校验和 bounded alias preservation 均有真实 RED/GREEN。普通 focused **6/6（8.13 秒）** 为 `reconciles=586 idle=553`，Snowflake ASan+UBSan **6/6（11.18 秒，无诊断）** 为 `reconciles=780 idle=747`，均 `last=acked=33 corrections=0 converged=1 timing_resyncs=0`。首次全量 **679 PASS + 4 SKIP + 1 FAIL（226.60 秒）** 暴露 turn-move 的 final-sample 时长测量问题；早期 test-only `6ea4ebe` 固定 255-sample window，`agent-906` 复审 ADDRESSED，其阶段 gate 为 **684 = 680 PASS + 4 SKIP + 0 FAIL（235.65 秒）**、合同 **3/3（48.41 秒）**。后续 144/255 反例证明该窗口仍依赖时长；当前 test-only `4757c8a4` 改为至少 8 samples、full-trajectory `moved_x>5` 和 **`2 * abs(moved_z) < moved_x`**，保留全部 wire 断言，`agent-917` 确认 ADDRESSED。最新 code HEAD **684 = 680 PASS + 4 SKIP + 0 FAIL（227.91 秒）**、合同 **3/3（48.18 秒）**。最终 documentation HEAD 复验和远端交付待后续；不扩展为 target-step scheduling、任意延迟零校正、预测渲染、通用多人、动态 Cry 或 CI |
| `CRY-NETWORK-REMOTE-PREDICTION-PRESENTATION-001` | `NetPlayerInput.cpp:40,181-191`、`Player.cpp:419-422`；仅支持服务端 pre-physics 输入推进与权威模拟边界，本地 mirror/getter/fallback 是 Break 设计 | 生产 level-users 客户端以独立 `prediction_world` 暴露只读预测表现；仅在 predictor、有效保存状态、mirror 和唯一 `remote_own_slot` 齐备时选择它，否则回退权威 `presentation_world`。只写本地 13/14/15；权威提交后 clone/replace 再重应用预测，独立 `refresh_result` 保留 trace-failure sentinel 并在 controls 前返回；权威 trace 来自 presentation，持久 observation 在每个 tuple 变化时更新，仅 pair-change 且 predicted != authoritative 时发射，equality 后 re-divergence 可观察；不要求 last emitted x == final `predict_x`；snapshot/outbound/wire 不变 | **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**：实现 `6875776f`，评审修复 `2c7bf93a`；`agent-908` 两项 Important 经 RED/GREEN 修复，`agent-909` 均 ADDRESSED，Controller 独立两个 self-tests + turn/level **2/2**。普通 turn/level **2/2**、相关 **5/5**、额外 repeat **5/5**；ASan+UBSan direct **380/380** + turn/level **2/2**，无诊断。修正后普通回路 620 present records、`present_x=predict_x=23.935257`、616 reconciles/617 matched/583 idle、`last=acked=33`、`applied=acks=5`、converged=1、关键错误计数为 0；sanitizer 回路 726 present records、`present_x=predict_x=26.8252258`。计数非 canonical；中间 246/255 turn observation 保留。Whole-slice `agent-912` 的 trace 修复为 `a43bd93b`（`agent-913` ADDRESSED），真实 ACK 回归修复为 `320e6c21`（`agent-915` ADDRESSED），独立 test-only projectile fixture 稳定化为 `fd244292`（`agent-916` 确认合理，非生产 projectile 修复）。早期 code HEAD `fd244292` 完整 **684 = 680 PASS + 4 SKIP + 0 FAIL（234.70 秒）**，contracts **3/3（49.35 秒）**。turn-direction test-only `4757c8a4` 以至少 8 samples、full-trajectory `moved_x>5`、`2 * abs(moved_z) < moved_x` 替代固定 255-window，`agent-917` ADDRESSED；最新 code HEAD `4757c8a4` 完整 **684 = 680 PASS + 4 SKIP + 0 FAIL（227.91 秒）**，contracts **3/3（48.18 秒）**，Step 2/3 完成。当前 `--connect` 无 render loop，**无 renderer/GPU/rendered 声明**；Step 4 documentation-HEAD 完整门禁和 Step 5 远端交付 PENDING，不扩展为通用多人、动态 Cry、原生平台、跨机或全进程 Lua/core_app TSan |

## 参考安全发现

参考 `WeaponClientServer.cpp` 的 `CHECK_OWNER_REQUEST` 不能作为 Break 的授权依据。Break 只接受认证连接与其绑定 Actor 一致的开火请求；不得为了表面兼容而复制所有者检查异常。该差异是显式安全边界，不支持无限定的 parity 完成声明。

## 证据等级

- `source-derived`：参考源码中的可读行为。
- `unit`：直接调用真实 Break 生产实现。
- `real Session/store handler`：经真实 `BreakSessionManager` adapter-event 分派、认证/registry/phase、BRPJ decoder 和真实 store 验证接收语义；不经过 socket，不创建远端实体或表现。
- `loopback`：真实 Snowflake socket、认证 Session 和独立对端。
- `real production-server/independent-client loopback`：生产 core_app 服务端与独立 `test_core_app_net_client` 经真实 TLS/AUTH-v2 socket 通信，BRPJ envelope 再经真实 manager/receiver/store；独立客户端的本地 manager 认证适配不等于完整生产客户端 transport。
- `real production-client/canonical-test-peer Linux loopback`：正式 `core_app --connect` 作为生产接收宿主，与使用真实 canonical encoder 的 `test_core_app_remote_peer` 经 Linux TLS/AUTH-v2 socket 通信；测试 peer 不是生产 core_app 服务端，不能据此声称生产服务端/生产客户端组合。
- `real core_app production-server/production-client Linux loopback`：真实生产 core_app 服务端与正式 `core_app --connect` 生产接收端同时参与 Linux TLS/AUTH-v2 回路；独立 fire-only 测试端只触发 BRCF，不计为接收端。受控共享 User 不等于通用多人身份。BRPJ、BRCE、Aspect 和远端表现是分别需要证据的能力：应用 BRPJ 不自动证明 BRCE/Aspect，新增 BRCE 镜像也不自动证明 Aspect 或远端表现。
- `native/CI/hardware`：对应环境实际执行的结果。
- `NOT RUN`：没有执行证据，不推断通过。

## 2026-12-08 实测：Actor 生命事务

Task 1 完成时 `test_break_kernel_combat` 为 **7/7**：默认生命、普通/致死伤害、重复死亡、非法/失效/死亡 shooter、事务耗尽、复活、槽复用和非 owner 拒绝。相关 kernel focused CTest 为 **5/5**，命名合同为 **2/2**。

RED/GREEN 证据：缺少公共头时编译失败；失败桩下普通生命查询和致死伤害分别失败；复活桩下复活及非 owner 用例失败。实际变异中，死亡边沿和事务耗尽分别被判红。despawn 首次变异曾因后续 spawn 重置而存活，补充销毁后、替换前的槽状态断言后判红；恢复后完整 focused 集合通过。

这些只是本机 `unit` 证据，不是网络、参考引擎差分、跨平台或完整 CryENGINE 完成证明。

## 2026-12-08 实测：死亡门控与即时命中编排

新增 `break_kernel_combat_fire()` 及窄命中回调后，`test_break_kernel_combat` 为 **11/11**，`test_break_kernel_weapons` 为 **17/17**。覆盖真实扣弹、命中扣血、未命中、提供者失败保留已提交开火、非法输入原子性和非 owner 拒绝。死亡门控在实现前单独失败，实现后通过。

当前仍无生产网络接线，本结果不关闭真实战斗回路缺口。

## 2026-12-08 实测：当前物理与回溯命中

新增 `physics_raycast_filtered_ignore()`，按 body slot 与当前 generation 忽略射手，不改变旧 filtered raycast 的掩码语义。`CoreAppCombatScene` 将当前 tick 的真实 BVH 命中和较早 tick 的 `BreakLagComp` 命中映射到 Actor/持久 id，并校验未来、过老、失效和非法查询。

实际结果：`test_physics` **92/92**、`test_core_app_combat` **4/4**、`test_break_lag_compensation` **10/10**，联合 CTest **3/3**。删除射手过滤使物理用例判红；强制旧 view tick 走当前物理使回溯用例判红。恢复后联合测试通过。

这是库级真实几何与历史证据，不是生产 `core_app` 接线、公网延迟或实体跨机验收。

## 2026-12-08 实测：战斗线协议

新增 BRCF/BRCE codec 与两个默认 registry 项。`test_break_combat_wire` 为 **5/5**，registry 与 Session 联合 CTest 为 **3/3**。验证含固定字节 golden、全部截断、尾随、非法枚举/浮点/保留字段、完整输出原子性及 registry 上限。清零删除和尾随接受两个变异均分别判红，恢复后通过。

registry 旧自定义测试原先使用刚分配的 0x4010，已把测试专用 id 移到未注册的 0x7fff。后续全量 transport 回归发现 0x4010/0x4011 已被身份目录 wire 占用，因此战斗生产 id 最终迁移到 0x4020/0x4021，并通过两个 registry 的组合测试。通用 Session 和 `core_app` 的可选 runtime/transport 接线已完成直接测试；真实进程回路证据见下一节。

## 2026-12-08 实测：真实 Snowflake 战斗闭环

`test_core_app_network_combat` 使用生产 `core_app --network --aspect-replication --combat` 和独立 `test_core_app_net_client combat`，不是生产客户端。客户端从真实 snapshot 读取 level/frame/位置，从真实 BRFG/BRA1 重组取得 Aspect，不硬编码关卡坐标。

实测：首枪 health=93，提交后重复序号不再扣血，前两枪 health=86；第 15 次伤害 health=-5、dead=1，DEATH 恰好一次，死亡后请求没有新伤害，未认证第二连接不改变状态。客户端 `accepted=16 duplicates=1 damage_events=15 death_events=1 last_event_id=32 damage_transaction=15 death_transaction=15 protocol_errors=0`；服务端 `accepted=16 rejected=0 duplicates=1 events_sent=32 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0`。

回放窗口接受已提交重复序号时服务端变为 accepted=17、duplicates=0，场景判红；跳过 Aspect 写回时客户端停留在 health=100，场景判红。恢复后 combat、既有 Aspect、普通 loopback、Session、transport、registry 和命名联合 **8/8**。首次重复变异因 pending-queue 去重而存活，改为首枪提交后再重发才取得 RED；不是把存活变异省略。

这些仍是本机 loopback 证据，不是参考引擎动态差分、公网、实体 Windows/macOS 或真实 GPU 验收。

同连接换关卡也已实际执行：`core_app_combat_reload.scenario` 中旧 level 请求被拒绝，新 level 合法请求 health=93，持久 id 不变，新 level 的伤害事务从 1 开始。服务端最终 accepted=17、rejected=1、duplicates=1、events_sent=34、phase_rejected=1；缺换关卡重开授权的变异判红。普通非 combat 认证也有直接存活回归，避免可选功能破坏默认路径。

## 2026-12-08 实测：验证矩阵与 CI 注册边界

完整普通回归为 **638 项、0 失败**，四个既有条件 skip 逐项记录于 `docs/Implementation_Status.md`，33/33 fuzz 已显式构建并实际运行。修复后的 Clang ASan+UBSan（含真实战斗进程）为 **10/10**；GCC TSan 的库、Session 与 transport 为 **7/7**，不宣称真实 Lua/core_app 进程通过 TSan。无 Snowflake 构建合同发现公共 binding 类型错误后，类型已移到 `core_app.h`，三个独立/archive 构建合同在提交后的源码上通过。

macOS Snowflake CI 的既有选择式已加入 `test_core_app_network_combat`，本机注册检查为 25 项；只有凭证可用且该 job 实际成功才能记为远端执行证据。真实 GPU、实体 Windows/macOS、公网/跨机和参考引擎动态差分仍不是本轮证据，本切片不关闭完整 CryENGINE 行为 parity 目标。

## 2026-12-09 实测：终审命中语义修正

终审发现非单位方向的距离分叉和回溯忽略墙，均以新测试先判红再修复。方向在战斗适配入口归一化，当前/回溯共享世界距离与包含式射程边界；同 tick 遮挡体历史覆盖墙存在、尚未存在和已 park，遮挡先于或等于 Actor 命中时不伤害。没有通过 actor-only 掩码隐藏世界遮挡。

真实 fixture 原先依赖缺失的墙历史。改为左移并对真实 snapshot 加相同 0.25 高度偏移后，15 次伤害、唯一死亡、未认证拒绝、同连接换关卡仍全部通过；地面和载具遮挡没有被禁用。`test_core_app_combat` 为 13/13，另含近平行非零轴的 current/rewind 一致性；BVH 与回溯均只对精确零采用平行轴分支。ASan+UBSan 10/10，TSan 仍仅库/Session/transport 7/7；两者均在最后行为修正后重新执行通过。修复后的全量普通回归已实际取得 **638 项、0 失败**（四个既有条件 skip、无 Not Run）；远端 CI 不由本地结果推断：分支已推送，但 PR 创建和主 CI 手动 dispatch 均被当前 PAT 以 403 拒绝，实际 run 查询为空，故远端工作流为 NOT RUN。


## 2026-12-10 实测：Projectile Session 的有限生产/发布证据

`CRY-NETWORK-PROJECTILE-SESSION-001` 是新增条目，不改写或关闭 `CRY-NETWORK-PROJECTILE-SPAWN-001` 的 focused-library 记录。实现提交 `584c0b22`、`4eed466b`、`46928436` 分别提供 registry、Session producer 和显式 publisher。可选回调与 BRCE 共用 event 高水位；SPAWN 先于 SHOT，有效 IMPACT 的 DAMAGE（以及致死时的 DEATH）先于 RETIRE，BLOCKED/EXPIRED 也产生各自的 canonical RETIRE。close 不改写原 owner/source，rebaseline 保留事件高水位；同 kernel projectile id 继续递增，新 kernel/system 才可重启。

默认 registry 的 0x4023/v1 已注册为 AUTHENTICATED、IDEMPOTENT、88 字节上限，但该 producer 切片当时没有内置接收 handler；后续独立接收库见下节。单播/广播经真实 `BreakNetReactor` 和既有 Snowflake 路径提交 canonical 88 字节；直接 queue 观察覆盖 recipient、顺序、消息/版本、解码字段、CLOSED/OVERLOAD 与独立 BRPJ 统计。已有最终任务结果为 Session **35/35**、focused CTest **4/4（0.02 秒）**；此前 Task 1/2 focused 分别为 **5/5（7.11 秒）**、**3/3（0.02 秒）**。

这些证据只支持 **source-derived + unit + Snowflake outbound queue**。该 producer 切片时点的 core_app 未配置 `emit_projectile`；`break_combat` 对 replica 库的生产链接不表示当时的 core_app 自动接线。该 producer 切片没有 socket peer application 或 core_app 客户端 store 生命周期；后续独立 receiver 的真实 handler/store application 不等于远端表现。远端实体/表现、位置/物理复制、预测和远端 Launch 仍未交付；BRPJ socket loopback 在该时点尚未取得，当前证据另见 `CRY-NETWORK-PROJECTILE-LOOPBACK-001`，不回溯提升本条目。该切片库级 sanitizer 和 **652 项 = 648 PASS + 4 SKIP + 0 FAIL** 的完整本地回归已实测；native/CI、跨机和实体平台仍 NOT RUN。首轮验证提交 `1d2bb0b9` 的三项最终 HEAD 合同已通过并 fast-forward 推送；最终状态提交不预写自身 SHA，最终 SHA 由 `ls-remote` 和交付回复记录。

参考 `Projectile.cpp:1286-1289` 的 `PostRemoteSpawn()` 实际文本是 `Launch(m_initial_pos, m_initial_vel, m_initial_dir)`。第二、第三实参的顺序不得在后续实现中按字段名自行“修正”；本切片只复制 spawn 字段并记录该约束，没有执行参考引擎或 Break 的远端 Launch。


## 2026-12-10 实测：Projectile 单上游接收与真实 store 应用

`CRY-NETWORK-PROJECTILE-RECEIVE-001` 是追加条目，保留而不是替换 `CRY-NETWORK-PROJECTILE-SPAWN-001` 的 codec/store 证据和 `CRY-NETWORK-PROJECTILE-SESSION-001` 的 producer/outbound queue 证据。实现提交 `67b2586b90d438d757f8967466671f73052062b2` 交付生命周期，`636fad7125f59f0c0207d5a5241196f826bcfdfa` 交付真实 receive/apply。参考源码只支持弹丸绑定网络、出生字段与远端职责划分；单上游一次性 open、STALE 幂等、统计和换代规则是 Break 设计，不冒充 Cry 原始协议或动态 parity。

独立 `BreakProjectileSession` 拥有真实 store，只接受一个 AUTHENTICATED 非零 connection 的一次成功 open。close 只关闭接收，不清镜像、统计或高水位，之后同/异 key 均不可 reopen。manager/handler 为 borrowed，manager 必须先销毁或永久停止 dispatch，再由原 owner destroy receiver；非 owner destroy 不释放。调用方通过 const borrowed store 做 `get`/`active_count`，通过 last_result 和 spawned/retired/stale/rejected/overloaded 统计观察结果。

真实 handler 同步调用既有 BRPJ decoder 和 store apply。OK SPAWN/RETIRE 才增加 spawned/retired；STALE 返回 true 但只增加 stale，不伪造新效果；OVERLOAD 返回 false、只增加 overloaded 且不覆盖旧槽；其它失败为 rejected。decode、store 和 rebaseline 失败均保持镜像原子性，RETIRE 释放容量，显式换代清活跃槽/代内 projectile 高水位而保留 event 高水位。

证据分层为：相同 transport sequence 由 manager 在 handler 前吞掉；新 sequence 的重复/旧 event 才由 store 判 STALE；通过 registry/phase 的畸形 payload 由 handler decoder 判 INVALID/rejected；over-limit、错误 envelope version 和未认证 phase 在 handler 前拒绝，不改变 receiver 统计。outbound queue 接受、handler OK/STALE 接受和远端表现提交是不同概念，本项没有最后一层。

任务最终报告记录 receiver **10/10**、既有 replica **10/10**、focused CTest **5/5（0.02 秒）**。错误连接接受、STALE 错计 SPAWN、满容量覆盖、换代清 event 高水位、非 owner 释放、RETIRE 补 owner 六项实际行为变异均 RED，精确恢复后回到 10/10。该条目只允许 **source-derived + unit + real Session/store handler**；其证据时点没有 BRPJ socket loopback 或 core_app 接线，当前真实回路另见 `CRY-NETWORK-PROJECTILE-LOOPBACK-001`，不回溯升级本条目。远端实体/表现、位置/物理复制、预测、远端 Launch、动态 Cry、跨机或 native/CI 证据仍未取得。

whole-branch 终审及 `c57ed542` 的 NULL stats 修复复审已完成，无开放发现。Task 3 实测 focused **11/11**、全部 fuzz **36/36**、ASan+UBSan/LSan **6/6**，TSan 为 receiver **10/10**、Session **35/35**、BRPJ **10/10**；完整未过滤 CTest 为 **653 项 = 649 PASS + 4 SKIP + 0 FAIL**（372.79 秒）。首轮验证提交 `ec8b0b650ab91fbea260fdf99e14e30d74463522` 的三项最终 HEAD 合同已通过并 fast-forward 推送；最终状态提交不预写自身 SHA，最终 SHA 由 `ls-remote` 和交付回复记录；上述数字不是完整 CryENGINE parity、跨机或实体平台声明。


## 2026-12-11 实测：Projectile 生产服务端/独立客户端 loopback

`CRY-NETWORK-PROJECTILE-LOOPBACK-001` 是追加条目，保留而不替换 SPAWN 的 codec/store、SESSION 的 producer/outbound queue 和 RECEIVE 的 adapter-event handler 证据。实现提交为 `a74da4b0a72ec5652987f12d3177037c1e056010`。参考源码只支持网络绑定、出生字段和远端职责划分；本地 manager 适配、精确场景计数和完成条件是 Break 的验证设计，不冒充 Cry 原始协议或动态 parity。

core_app 现在只在 projectile 模式设置 `emit_projectile/emit_projectile_user`，并通过既有显式 publisher 广播真实 SPAWN/RETIRE；hitscan/default-off 不产生 BRPJ，新生产计数为零。`network_combat_stats` 追加真实 `projectile_events_sent/projectile_send_failed`。独立客户端使用真实 TLS/AUTH-v2 socket envelope 和 welcome session id，在初始快照/健康后建立真实 manager/receiver/store；payload 只在同步 manager 调用中借用，receiver 执行既有 decode/apply，测试客户端不直接写 store。该本地认证适配不是生产客户端 transport。

断言覆盖 SPAWN owner/host/weapon/level/id 和请求原始位置/方向、BRPJ/BRCE 共享高水位、SHOT/SPAWN transaction、RETIRE IMPACT、重复请求、精确 spawned/retired 和最终 active=0。raw socket 关闭后 manager 先于 receiver 销毁；没有新增 receiver 换代场景。

普通回路的实际报告为 accepted=16、spawned=16、retired=16、BRPJ sent=32、failed=0、active=0；drop 为 accepted=21、spawned=21、retired=21、BRPJ sent=42、failed=0、active=0。两者 stale/rejected/overloaded/protocol_errors 均为零，旧 combat/damage/death/duplicate/offline 断言保留。未接线 core_app 的两条回路先因缺 BRPJ 而 RED；实现后 2/2 GREEN。省略 producer 回调和跳过 RETIRE 两项生产变异均实际 RED，后者报告 retired=0、active=1；精确恢复后均 GREEN。主实现 focused **9/9 PASS（23.22 秒）**，controller 独立复验 **9/9 PASS（22.89 秒）**。任务级独立规格/质量评审无 Critical/Important/Minor。

本切片没有新增 CTest；前序 receiver 的 653 项结果没有转记为本切片证据。whole-branch 终审发现 RETIRE 前置顺序与 hitscan 计数漏洞，`bd6ba271` 修复后 scoped 复审均 ADDRESSED，无开放发现。本切片实测 focused **12/12**、全部 fuzz **36/36**、真实回路 ASan+UBSan/LSan **8/8**，完整未过滤 CTest **653 项 = 649 PASS + 4 SKIP + 0 FAIL**（365.80 秒）。首轮验证提交 `aafc1ba1` 的三项最终 HEAD 合同通过并已 fast-forward 推送，最终状态提交不预写自身 SHA。本条目不声称完整生产客户端、远端实体/表现、位置/物理复制、预测、应用层 ACK/重试、远端 Launch、动态 Cry、跨机或实体平台结果，长期 CryENGINE parity 继续 active。


## 2026-12-11 实测：Projectile receiver 换代与重连生命周期

`CRY-NETWORK-PROJECTILE-LIFECYCLE-001` 是追加条目，不替换或回溯升级 SPAWN、SESSION、RECEIVE、LOOPBACK 的原始证据。计划提交为 `44de7936`，实现提交为 `949f408f3870cfefa07ecad950f3bb9a846e5077` 和 `07057c8ae93d0c2247280784d46aaa2db5b50567`。参考源码只提供网络绑定、出生字段与远端职责划分；snapshot 驱动 rebaseline、独立客户端重连所有权和精确统计是 Break 的验证设计，不是 Cry 原始协议或动态差分结果。

新 `test_core_app_network_combat_projectile_lifecycle` 使用 `core_app_projectile_lifecycle.scenario` 和独立 `combat-projectile-lifecycle` 模式，在真实 core_app TLS/AUTH-v2 上运行。snapshot decode/shape 成功且 level 变化时，在覆盖旧 snapshot 前才 rebaseline；同 level 不调用。store 清活跃槽和代内 projectile 高水位，保留 event 高水位。scenario 保留 tick 500，在原序列完成/active=0 后换级并等待 25 个 fixture frames，不覆盖在飞取消。

重连先关闭实际 socket，随后恰好一次累计旧 spawned/retired base、清 request/spawn 有效标志，并按 manager→receiver 销毁。fresh snapshot/health 是必需条件；新 welcome 必须实际非零且不同于旧 session，随后创建全新的 manager/receiver，绝不重用一次性 open 对象。成功统计使用 base+current，失败诊断不再包装。request sequence 为 **17→18**，而代内 projectile id/BRCE SHOT transaction 因源自新 kernel 的 `shot.fire.sequence` 为 **1→2**，两者不可混同。

实际 Linux loopback 客户端为 accepted=18、duplicates=1、damage/death=17/1、health=86、dead=0、delayed/quiet=17/1、spawned/retired=18/18、active/stale/rejected/overloaded/protocol_errors=0、rebaselines/initializations=1/2。服务端 accepted=18、launched/impacted=18/18、combat/projectile events sent=36/36，rejected/send_failed/aspect_errors/bind_errors/tick_errors/blocked/expired/projectile_errors/projectile_send_failed 全为 0；两个真实 welcome 对应不同非零 session。

implementer 最初观察到真实新代 STALE RED，但原始 STALE 行未保留。parent 后来以受控 CI selection、no-rebaseline、retained-old-receiver 变异取得原始 RED，并在精确恢复后 GREEN；日志只在本机 `build-baseline/projectile-lifecycle-tdd/`，不是提交内测试。任务阶段 focused 证据为 implementer 报告的计划精确 regex **11/11 PASS**、parent 生命周期 **1/1 PASS** 和受控恢复；最终 parent focused 为 **13/13 PASS（24.00 秒）**。规格/质量评审在 Minor 修正后分别为 **SPEC PASS**/**QUALITY PASS**；whole-branch 为 **WHOLE-BRANCH PASS**，无 Critical/Important，唯一 Minor 措辞已修正并确认 ADDRESSED。

macOS Snowflake workflow 选择式配置为 **32** 项，只有注册覆盖，没有远端 macOS 运行。parent 已实测 focused **13/13 PASS（24.00 秒）**、全部 fuzz **36/36 PASS（6.61 秒）**、ASan+UBSan/LSan **9/9 PASS（23.78 秒）**、TSan 直接 receiver/Session/replica **10/10、35/35、10/10**，no-tests `core_app` 构建通过；未过滤 CTest 实测 **654 项 = 650 PASS + 4 SKIP + 0 FAIL（375.29 秒）**，仓库合同 **3/3 PASS（3.51 秒）**；验证提交 `7193ac3d60c4010b819ccca791da3de99ce40f65` 的最终 HEAD 合同 **3/3 PASS（176.39 秒）**，已 fast-forward 推送；CI **NOT RUN**（Actions 为空），PR 为 `[]`。最终状态提交不预写自身 SHA。本条目不覆盖跨连接旧包重放注入、完整生产客户端、远端实体/表现、位置/物理复制、预测、远端 Launch、动态 Cry 差分、跨机、实体平台/GPU 或全进程 Lua/core_app TSan；长期精确 CryENGINE v3.1.2 Build 1742 parity 继续 active。


## 2026-12-11 实测：生产 remote client 的 BRPJ 接收生命周期

`CRY-NETWORK-REMOTE-PROJECTILE-001` 是追加条目，不替换或回溯升级 SPAWN、SESSION、RECEIVE、LOOPBACK、LIFECYCLE。实现提交为 `f69bbbfa820c97c108abdbe3fbb451a3e7038658`。参考源码只提供网络绑定、出生字段和远端职责划分；本地 manager 适配、惰性宿主生命周期、早期拒绝和精确统计是 Break 的设计与验证，不冒充 Cry 原始协议或动态 parity。

实际测试拓扑只有正式 `core_app --connect --world-replication` 生产客户端和 canonical `test_core_app_remote_peer` 测试服务端，证据为 **source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback**。它不是 real production-server/production-client；真实生产组合仍受单 combat slot 被开火端占用、尚无双连接与独立开火端设计的约束。

生产宿主只在 welcome session 与 accepted level 非零时惰性创建 manager/receiver，attach/bind/本地认证适配后一次性 open。CSNP 前 BRPJ 增加 protocol error 并 REJECTED；真实 socket envelope 以同步 borrowed payload 经 manager adapter 和既有 decoder/store 应用，成功后的 decode 只用于 trace。严格更高 CSNP 在 World rebaseline 后、accepted level/pending replay 更新前 rebaseline 既有 receiver，不重开；store 清活跃槽与代内 projectile id 高水位而保留 event 高水位。World/projectile 无跨资源回滚，target-limited run 不 close/reset，destroy 在 World/TLS/socket 清理前按 manager→receiver 执行，早期无 receiver 路径也安全。

stats 尾部依次追加 spawned、retired、stale、rejected、overloaded、active、level、initializations、rebaselines 九个 `u64`。Session 五计数与 active 来自真实查询，level/init/rebaseline 由宿主维护；dispatch/rebaseline 含失败和 run 收尾均刷新，void getter 不隐藏失败。正常双代用例的严格事件顺序为 spawn(event=1,id=1,level=1,active=1) → retire(event=2,active=0) → rebaseline(level=2,active=0) → spawn(event=3,id=1,level=2,active=1) → retire(event=4,active=0)。最终 `session=1 level=1 tick=1 applied=1 rebased=1 acks=1 need_full=0 errors=0 entities=1 projectile_spawned=2 projectile_retired=2 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=2 projectile_initializations=1 projectile_rebaselines=1`。早期用例 CLI=2、peer=0、`applied=0 errors=1`、九个 projectile 字段全零；正常 peer/client 均 0，两个 port 文件均清理。clock reply 仅为有序处理屏障，不是 BRPJ ACK。

专用 `test_core_app_network_remote_projectile` 实测 **1/1 PASS**。初始生产行为在真实 TLS/AUTH/World 已成功后因 BRPJ 被忽略而 **0/1 PASS**，CI registration 也先 0/1 后 1/1。省略 dispatch 的变异因缺事件/统计 RED；跳过 projectile rebaseline 使第二代 id=1 STALE、CLI=2 并 RED。两项都按 SHA-256 精确恢复并重跑 1/1 GREEN。Tasks 1–2 的 16 项 focused 为 **16/16 PASS（28.27 秒）**；本次 Task 3 文档同步未重跑。

既有 World full 的 snapshot ID 是非零内容 hash，本次实际 `9089082597983675954`。首轮接受仅因 `snapshot=1` 夹具期望失败，故只将该无关 matcher 改为 `[1-9][0-9]*`；所有 BRPJ 事件、九项 projectile 统计及其它原 stats 断言均保持精确，没有删除断言或改变生产 snapshot 语义。

Tasks 1–2 规格/质量评审已通过；whole-branch 独立评审无 Critical/Important，唯一 launcher Minor 已由 `ffe48ee984f54689f1ff86f1543d50a974be5404` 修复并经 scoped 复审 ADDRESSED。parent 实测 focused **16/16（28.31 秒）**、fuzz **36/36（6.70 秒）**、ASan+UBSan/LSan **12/12（24.28 秒）**、TSan 直接库 **10/10 + 35/35 + 10/10** 和真实 remote projectile TSan **1/1（0.28 秒）**，两种 no-tests 及完整普通/显式 fuzz 构建通过。macOS Snowflake **33** 项只是注册配置，没有远端 macOS 运行。未过滤全量实测 **655 项 = 651 PASS + 4 SKIP + 0 FAIL（372.49 秒）**，全量后 no-tests 复建与仓库合同 **3/3 PASS（3.62 秒）** 通过；验证提交 `230d0461eed48135204e4f3c2388c2991f061a2b` 的最终 HEAD 合同 **3/3 PASS（166.62 秒）**，已 fast-forward 推送；CI **NOT RUN**（Actions 为空），PR 为 `[]`。最终状态提交不预写自身 SHA；前序切片的 654 项或远端结果没有转记到本切片。完整生产客户端、远端实体/表现、位置/物理复制、预测、在飞取消、远端 Launch、动态 Cry、跨机、实体平台/GPU 和全进程 Lua/core_app TSan 仍未交付或未验证，长期 CryENGINE parity 继续 active。


## 2026-12-11 实测：受控生产服务端/生产客户端 BRPJ loopback

`CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001` 是追加条目，不替换或回溯升级 SPAWN、SESSION、RECEIVE、LOOPBACK、LIFECYCLE、REMOTE-PROJECTILE。实现提交为 `7b7661900861912e6099ef26fb64a12f3f33c34a`，Tasks 1–2 评审修复为 `d18439fa52e8a43a67706595632912c1940c7867`，最终 whole-branch 修复为 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404`。参考源码只支持弹丸出生字段、网络绑定和远端职责划分；共享 User 双连接、READY、精确计数与关闭合同是 Break 的受控验证设计，不是 Cry 原始协议或动态差分结果。本节数字来自任务报告和 final 原始日志，本次文档同步未重跑。

### 拓扑与生产语义

专用 CTest 同时运行生产 core_app 服务端、经既有 launcher 启动的正式 `core_app --connect --world-replication` 生产接收端，以及独立 fire-only 测试端。生产 combat `max_connections=2`，scalar `runtime->connection` 及其 open/close/unbind 单连接行为删除；基础 null/zero close guard 因真实非 combat transport 路径保留。`BreakCombatSession` 生产实现不变，既有每连接 replay/FIFO/close 和 fan-out 被复用。

两个连接有意共享同一 `runtime->user`、弹匣、共享 kernel 的 fire/projectile id 与继承速度；request sequence/replay 和 FIFO 是每连接状态。这不是通用多人身份或按账号分配 Actor。直接 Session 表征证明相同 request sequence 可分别接受、两次 projectile/fire id 不同、单连接 close 不影响另一个，最终 **36/36 PASS**。测试转录只修正 pump 参数为 `fixture.session` 和 launch health=100；damage 在后续 advance 才发生，没有修改库去迁就 86 示例。

旧 `test_core_app_combat` 现在要求第二 open 成功，并继续拒绝重复 open/第三连接、验证独立 close/reopen；旧 `test_core_app_net_transport` 第二 session 从 CLOSING 改为 AUTHENTICATED。其它普通/drop/lifecycle、remote 早期拒绝和单连接精确断言不改。

### READY、fire-only 和关闭证据

fire-only 在连接前等待指定生产接收 session 的服务端 `network_clock_offset` trace 达到 `samples=4`，使用 1 KiB 追加读取缓冲与 30 秒 deadline。READY 仅说明有序 TLS 流已处理足够的早期消息，让 CSNP 先于 BRPJ；不是 BRPJ ACK、World-full 或通用 readiness API。

第二连接经真实 TLS/AUTH-v2/welcome 后，只解码/校验 CSNP 并等待首帧后的 25 个实际 fixture frames，再以既有 `combat_aim()`/canonical BRCF/`combat_send()` 发射一次。它不调用 `combat_process()`，不创建 AspectPeer/projectile receiver，BRPJ/BRCE/Aspect/World 只丢弃；生产 `core_app --connect` 才是唯一接收证据。

评审修复后，frame 比较先拒绝回退，`100→99` 必须拒绝而 `100→125` 接受；空 `SERVER_TRACE` 与零、负数、非数字、溢出 session 均退出 2。关闭时先观察到 fire socket 对端关闭/EOF并等待 server `runtime_stopped`，再以有界 `poll()`/`read()` 直接 drain launcher stdin 到真实 EOF。server stop 不等于 launcher 最后状态已写完，成功报告必须 `launcher_eof=1`；没有固定 sleep 或无界 read。

### 初始 RED、变异和精确结果

旧合同 deliberate focused RED 为 **1/3 PASS**：Session GREEN、combat 第二 open=false、transport 第二 session=CLOSING。断言宏提前返回造成的清理级联不算独立生产失败。CI 执行语义先因缺新 CTest 和 34 计数 RED，配置后 GREEN；macOS Snowflake **34** 项只是选择配置，不是远端运行。

有效旧生产 RED 的 server/receiver 均 0、fire-only=1；接收端四样本 clock-offset 已出现，两个 session authenticated 但第二连接无 welcome，`fire_only session=0 fire_sent=0 closed=1 protocol_errors=1`。server welcomes=1，accepted/events/launched/impacts/BRPJ sent 全为 0，生产 receiver 无 BRPJ。首次尝试的 receiver SIGPIPE 只促使测试等待修正；GREEN 前 fire-only poll 从 20 ms 调为 1 ms，保留 event 4/impact 断言，null close 修复也有真实回归。

三项生产变异均实际 RED 并 SHA-256 精确恢复：

1. 仅 max connections=1：直接第二 open、transport 第二 session 和 production RED，Session GREEN，整体 3/4 failed；恢复后 4/4 PASS。
2. 仅恢复 scalar guard（容量仍为 2，unbind 不改）：同类 RED 且 `fire_sent=0`，整体 3/4 failed；恢复后 4/4 PASS。
3. 仅 BRPJ 广播在首个成功发送后 break：production 以 `projectile_events_sent=2` 而非 4 RED；恢复后 production+Session 2/2 PASS。

最终生产 receiver=session 1、fire-only=session 2，两个不同 session 均 authenticated/welcomed。生产 receiver 依次得到 `SPAWN event_id=1 projectile=1 level=1 active=1` 与 `RETIRE event_id=4 projectile=1 level=1 active=0`，中间为 BRCE SHOT=2、DAMAGE=3。

服务端为 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2 accepted=1 rejected=0 duplicates=0 events_sent=4 send_failed=0 projectiles_launched=1 projectile_impacts=1 projectile_events_sent=4 projectile_send_failed=0`，aspect/bind/tick、blocked/expired/projectile errors 全为 0。生产 receiver 为 `errors=0 applied=acks>0 spawned=1 retired=1 active=0 stale=0 rejected=0 overloaded=0 level=1 initializations=1 rebaselines=0`。fire-only 为 `session=2 fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`。BRCE/BRPJ 的 4/4 是两个接收者各一份的双份发送计数。

### 验证归属与未完成门禁

初始精确 17 项 focused 在评审修复前实测 **17/17 PASS、0 FAIL（29.28 秒）**。Tasks 1–2 评审随后确认 launcher EOF Important 和 frame 下溢、空路径两个 Minor；新增检查先 RED，修复后 production 1/1 GREEN，scoped 复审 clean。skip-EOF 变异以 `launcher_eof=0` RED，恢复后 1/1 GREEN；错误 PSK 拒绝路径实测 server/receiver 正常退出，fire-only=1 且 `closed=1 fire_sent=0 protocol_errors=1 launcher_eof=1`。覆盖评审修复的后续回归为 **8/8 PASS、0 FAIL（22.75 秒）**，它是另一个较小集合，不是初始 17/17 或 Task 3 focused 复跑。

本条目证据严格限于 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**。

最终 whole-branch 评审无 Critical/Important；null-open、非 EOF 分类和 peer-close 措辞三个 Minor 由 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 修复，scoped reviewer 全部 **ADDRESSED**，无残余发现。null-open 先以真实 SIGSEGV RED，再由最小 null guard 修复；非 EOF 接收失败现在计 protocol error 且不冒充正常关闭，真实 EOF 保持原有精确报告；peer close/EOF observed → server stop → launcher EOF → local `client_close()` 的顺序措辞已统一。共享 User、双份计数和生产拓扑不变。

最终代码 direct/production/remote 为 **6/6 PASS（7.17 秒）**，精确 focused 为 **17/17 PASS、0 FAIL（29.57 秒）**。上述初始 17/17（29.28 秒）和 fix-only 8/8（22.75 秒）不被覆盖或合并。fuzz-final **36/36 PASS（6.71 秒）**；ASan+UBSan/LSan **13/13 PASS（23.95 秒）**，无 sanitizer/leak 诊断。

TSan 直接 receiver/Session/replica 为 **10/10、36/36、10/10**，canonical production-client/canonical-peer CTest **1/1 PASS（0.27 秒）**。真实 production-server/production-client TSan **NOT RUN（无通过证据）**：GCC 16 与新 Clang 23.1.6 均在 server Lua `longjmp` 以 `can't find longjmp buf`、exit 66 中止于 receiver READY 前，见 `build-combat-tsan/production-loopback-final/05-remote-ctest.log` 和 `build-baseline/production-loopback-final/06-clang-tsan-production.log`。这是既有 Fedora/glibc 全进程边界，不是 BRPJ 断言失败、SKIP 或 PASS；不得宣称所有本地 sanitizer 或全进程 Lua/core_app 通过。

两种 no-tests、完整普通构建与显式 fuzz targets 通过，仅有既有 Lua `tmpnam` 警告；默认 no-tests 在全量后复建成功。未过滤 CTest 实测 **656 = 652 个执行 PASS + 4 个既有 SKIP + 0 FAIL（372.63 秒）**；四个 SKIP 为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计 PASS。仓库命名/源码编码/CI 语义 **3/3 PASS（3.60 秒）**，`git diff --check` 通过。

首轮验证提交 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b` 的 crash-build/contract-compat/CTest-config **3/3 PASS（166.44 秒）**，原始日志为 `build-baseline/production-loopback-final/14-final-head-contract-11883279.log`。推送前远端 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a` 为本地祖先且工作区干净；fast-forward 后远端为 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b`，没有强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR 查询为 `[]`，未创建 PR。macOS Snowflake 34 项仅配置。

当前执行最终状态事务：最终状态提交不得包含自身 SHA，必须在该提交上重跑同一 crash-build/contract-compat/CTest-config 三项合同后再 fast-forward；最终完整 SHA 仅由最终 `ls-remote` 和交付回复记录。既有切片的 655 项、36 fuzz、sanitizer 或远端收据不转记为本切片结果。

该 BRPJ 生产组合切片仍不交付通用多人身份、当时的生产客户端 BRCF/BRCE/Aspect/伤害/死亡、远端实体/资源/表现、Cry `PostRemoteSpawn()` 或远端 Launch、位置/物理复制、预测/回滚、共享可变权威 World、在飞取消、自动重连、跨连接旧包注入、BRPJ ACK/重试或 late-join 历史。后续 `CRY-NETWORK-REMOTE-COMBAT-001` 只收窄窄 BRCE 镜像缺口，不回溯升级本条目。动态 Cry、跨机、实体平台/GPU 与全进程 Lua/core_app TSan 未交付或未验证，长期精确 CryENGINE v3.1.2 Build 1742 parity 继续 active。


## 2026-12-11 实测：生产组合的 quiescent projectile reload

`CRY-NETWORK-PROJECTILE-PRODUCTION-RELOAD-001` 是追加条目，不替换或回溯升级 SPAWN、SESSION、RECEIVE、LOOPBACK、LIFECYCLE、REMOTE-PROJECTILE 或 PRODUCTION-LOOPBACK。实现提交为 `75c9bb3291e17d5f9ef34c8768afd0cadae84320`。参考源码仍只支持弹丸出生、网络绑定和远端职责划分；共享 User 双连接、RETIRE 屏障、fresh frame 基线与精确统计是 Break 的受控验证设计，不是 Cry 原始协议或动态 parity。本节的实现、初始 RED 与变异证据来自 Tasks 1–2 报告；后续 final-code 门禁采用 controller 提供的实际结果和原始日志，本次文档同步未重跑。

实际拓扑是生产 core_app 服务端、正式 `core_app --connect --world-replication` 生产接收端和独立 `test_core_app_net_client combat-projectile-fire-only-reload` 的 Linux TLS/AUTH-v2 loopback。新 CTest 复用同一 driver/scenario 并有独立 WORK_DIR，原单发保持不变；两个连接共享同一 User，不是通用多人身份。最终提交只改测试/CMake/CI 选择，**没有生产代码变化**。

fire-only 先发 sequence=1，并以既有 `client_recv()`/snapshot processor 等待 level-1 RETIRE(projectile=1)。该读取只作 30 秒有界调度屏障：fire-only 不创建或应用 receiver、不调用 `projectile_process()`、不产生 receiver stats；生产客户端才是唯一接收证据。level 2 若先到立即失败，不覆盖在飞取消。RETIRE 后才接受 level 2，从该代首个 snapshot 建立新的 `first_frame` 并等待 25 个实际 fixture frames，再发 sequence=2、等待第二 RETIRE。每代新 kernel 的 projectile id/BRCE transaction 从 1 开始，与 request sequence 不混用。

原 production 与 reload 实测 **2/2 PASS**。生产端严格事件为 spawn event=1/id=1/level=1/active=1 → retire event=4/active=0 → rebaseline level=2/active=0 → spawn event=5/id=1/level=2/active=1 → retire event=8/active=0。最终 `session=1 level=2`，该次 observed `applied=203 acks=203`，`rebased=1 need_full=0 errors=0`，spawned/retired=2/2，stale/rejected/overloaded/active=0，projectile level=2、initializations/rebaselines=1/1。断言要求 applied==acks>=2，**不把 observed 203 固定为 expected**。

服务端 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2 accepted=2 rejected=0 duplicates=0 events_sent=8 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=2 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=8 projectile_send_failed=0`。BRCE/BRPJ 的 8/8 是两代 × 两个接收者各一份的双份发送统计。fire-only 真实 welcome session=2，报告 `fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`，三进程均返回 0。

作为证据的初始 RED 暂用正常单发：fire-only `fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`，三个进程均先正常返回 0；server 只有 accepted/events/launch/impact=1/4/1/1，生产只有 event 1/4，换代后无 event 5/8、spawned/retired=1/1，最终 receiver stats 断言 RED。更早两次 `protocol_errors=1` 的尝试未用作 qualifying RED。CI selection 也因缺测试和旧 34 计数先 RED，更新为 35 后 GREEN；这只是 macOS 配置。

四项变异均实际 RED、SHA-256 精确恢复并各自恢复 reload 1/1 GREEN：跳过第二 send 得 `fire_sent=1`、server 1/4/1/1、无 event 5/8；删除 unbind 与换代 bind 两处 key reset 得 `fire_sent=2` 但第二 RETIRE 失败、server accepted/rejected=1/1、一次 launch/impact（bind-only memset 校准 GREEN，不计数）；跳过生产 projectile rebaseline 使第二代 id=1 STALE、stale/errors=1/1、REJECTED；保留 replica `largest_projectile_id` 时 server 两发完成而生产仍 stale/errors=1/1、REJECTED。最终没有生产变异残留。

Tasks 1–2 为 **spec compliant + quality Approved，无 findings**，当时精确 focused **18/18 PASS**；该历史结果与下述 Task 3 final-code 复跑分开保留。

Task 3 whole-branch 独立评审为 **Ready=Yes，zero Critical/Important/Minor**。精确 focused 复跑 **18/18 PASS（28.44 秒）**，见 `build-baseline/production-reload-final/01-focused.log`；fuzz-final **36/36 PASS（6.58 秒）**，见同目录 `02-fuzz.log`；ASan+UBSan/LSan **14/14 PASS（25.13 秒）**，无 sanitizer/leak 诊断，见 `build-combat-asan/production-reload-final/02-asan-ubsan-lsan.log`。直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**，canonical remote TSan CTest **1/1 PASS（0.28 秒）**，原始日志在 `build-combat-tsan/production-reload-final/`。

默认与 Snowflake-enabled no-tests、完整普通构建及显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。默认 no-tests `core_app` 在全量后复建成功（`build-baseline/production-reload-final/09-no-tests-after-full.log`），Snowflake-enabled no-tests 此前已通过。

未过滤 CTest 实测 **657 total = 653 executed PASS + 4 个既有 SKIP + 0 FAIL（371.83 秒）**，见 `build-baseline/production-reload-final/07-full-ctest.log`。四个 SKIP 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计 PASS。仓库 naming/source-encoding/CI semantics **3/3 PASS（3.58 秒）**，见 `build-baseline/production-reload-final/08-repo-contracts.log`。

首轮验证提交 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4` 的 crash-build/contract-compat/CTest-config **3/3 PASS（173.26 秒）**，原始日志为 `build-baseline/production-reload-final/10-final-head-contract-218d50f9.log`。推送前远端 `f8f6a823049c3f3ac4db72c84c78ab3199e3bc4f` 是本地祖先且工作区干净；fast-forward 后远端为 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4`，没有强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR 查询为 `[]`，未创建 PR。

Step 6 正在执行最终状态事务：最终状态提交不得包含自身 SHA，必须在该提交重跑同一 crash-build/contract-compat/CTest-config 三项合同后再 fast-forward；最终完整 SHA 仅由最终 `ls-remote` 和交付回复记录。macOS 35 仅配置。生产 full-process TSan 因已知 Lua `longjmp` 边界 **NOT RUN（无通过证据）**，未为制造失败而重跑，永不写成 PASS。


## 2026-12-11 实测：生产组合的首发在飞换级

`CRY-NETWORK-PROJECTILE-INFLIGHT-RELOAD-001` 是追加条目，不替换或回溯升级 SPAWN、SESSION、RECEIVE、LOOPBACK、LIFECYCLE、REMOTE-PROJECTILE、PRODUCTION-LOOPBACK 或 PRODUCTION-RELOAD。实现提交为 `49c106b17e1ede1f2ee319d0c8bca79a13585ae1`，评审 BASE 为 `eb9119b201d092b772cf93d26eb59d0037fe15bb`。参考源码只支持弹丸出生、网络绑定和远端职责划分；共享 User 双连接、frame-450 条件、SPAWN 存在性屏障、无早退和精确统计是 Break 的受控验证设计，不是 Cry 原始协议或动态 parity。本节的实现、初始 RED 与变异证据来自同切片 Tasks 1–2 报告和原始日志；后续 final-code 门禁采用实际 final 日志，本次文档更新未重跑。

实际拓扑是生产 core_app 服务端、经 remote launcher 启动的正式 `core_app --connect --world-replication` 生产接收端和独立 `test_core_app_net_client combat-projectile-fire-only-inflight` 的 Linux TLS/AUTH-v2 loopback。新 CTest 复用同一 driver/scenario 并有独立 WORK_DIR，原单发与 quiescent RELOAD 保持不变，INFLIGHT/RELOAD 互斥；两个连接共享同一 User，不是通用多人身份。最终提交只改测试、CMake/CI 选择，**没有生产代码变化**，也没有新 wire、公共 API 或生产 CLI。

fire-only 在 READY、真实认证/welcome 和初始 25 帧后等待 level-1 CSNP `frame_id>=450`，再发 request sequence=1；必须实际收到 canonical SPAWN event=1/projectile=1/level=1 才能接受 level 2，level 2 先到或任何 level-1 RETIRE 先到均失败。level 2 从该代首帧重新等待 25 帧，再发 sequence=2、等 level-2/id=1 RETIRE。SPAWN/RETIRE decode 只作调度，fire-only 不创建或应用 receiver、不调用 `projectile_process()`、不输出 receiver stats；生产客户端才是唯一接收证据。新 kernel 每代 projectile id/BRCE transaction 从 1 开始，与 request sequence 不混用。关闭保持 peer EOF → server `runtime_stopped` → launcher EOF，三进程均 0，port 文件清理由 driver 检查。

生产端严格事件为 spawn event=1/id=1/level=1/active=1 → rebaseline level=2/active=0、无旧代 RETIRE → spawn event=3/id=1/level=2/active=1 → retire event=6/active=0；共享 Session 的 BRPJ SPAWN/BRCE SHOT/BRCE DAMAGE/BRPJ RETIRE 编号分别为 1/3、2/4、5、6。旧 domain/pending 清槽不执行完成回调，receiver 清 active 槽、重置代内 projectile 高水位而保留 event 高水位。最终 `session=1 level=2`，该次 observed `applied=219 acks=219`，rebased=1、need_full/errors=0，spawned/retired=2/1，stale/rejected/overloaded/active=0，projectile level=2、initializations/rebaselines=1/1。断言要求 applied==acks>=2，**不把 observed 219 固定为 expected**。

服务端 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2 accepted=2 rejected=0 duplicates=0 events_sent=6 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=1 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=6 projectile_send_failed=0`。BRCE/BRPJ 的 6/6 是三条对应事件 × 两个接收者各一份的双份发送统计。fire-only 真实 welcome session=2，报告 `fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`，没有 receiver stats。

直接 `projectile_replica_new_kernel_can_restart_projectile_ids` 将 replacement domain 容量从 2 收紧到 1，第二发仍成功 launch 为 projectile 1，证明同容量下旧 pending 槽释放；加强前直接基线已通过，没有借此制造生产修复。

Qualifying 行为 RED 暂用已工作的 `combat-projectile-fire-only-reload`：三进程均先正常返回 0，旧行为产生 level-1 SPAWN=1/RETIRE=4、level-2 SPAWN=5/RETIRE=8，receiver spawned/retired=2/2，server accepted/events/launched/impacts/BRPJ=2/8/2/2/8，最终由 INFLIGHT receiver stats 断言 RED。原始证据为 `build-baseline/inflight-evidence/initial-behavioral-red-attempt2.log` 和 `behavioral-red/`。更早 `initial-behavioral-red.log` 的 receive-failure attempt 被丢弃，**root cause unestablished at that time（当时根因未确立；后续定位见文末）**，未作为 qualifying RED，未改代码掩盖，也不声称已修复；unchanged RELOAD comparison 通过后，同一临时 dispatch 重跑得到有效 RED。CI selection 因缺测试和旧 35 计数先 RED，更新 36 后 GREEN；这只是 macOS 配置。

四项变异均实际 RED、SHA-256 精确恢复并各自 GREEN：receiver 不清 active 槽使直接 active=0 和生产 transition active=0 失败、生产 active=1，恢复后 INFLIGHT+replica 2/2；旧代 unbind/clear 额外 canonical RETIRE 成为 event=3、在第二发前失败，server 只 accepted=1/events=2/launched=1，恢复后 INFLIGHT 1/1；保留代内 projectile 高水位使新代 id=1 STALE、生产 spawned/retired=1/0、stale/errors=1/1，恢复后 INFLIGHT 1/1；删除 transport unbind/bind 两处 combat key reset 使 accepted/rejected=1/1、第二 RETIRE 失败，恢复后 INFLIGHT 1/1。变异 2 随后的 receiver SIGPIPE 只是 fire-only 退出后的次级现象。最终所有 before-file hash 复核通过，生产 diff 为空。

Tasks 1–2 integration/direct 为 **4/4 PASS**，变异恢复后的精确 focused 为 **19/19 PASS**，分别见 `initial-green.log`、`focused-final.log`；任务级评审为 **spec compliant + quality Approved，无 findings**。该 19/19 与 Task 3 focused 复跑严格分开。

Task 3 Step 1 final whole-branch 独立评审为 **Ready=Yes，zero Critical/Important/Minor**。Step 2 精确 19 项 focused 复跑 **19/19 PASS（28.61 秒）**，见 `build-baseline/inflight-final/01-focused.log`；fuzz-final **36/36 PASS（6.60 秒）**，见 `build-baseline/inflight-final/02-fuzz.log`；ASan+UBSan/LSan **15/15 PASS（24.71 秒）**，无 sanitizer/leak 诊断，见 `build-combat-asan/inflight-final/02-asan-ubsan-lsan.log`。直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**，canonical remote TSan CTest **1/1 PASS（0.28 秒）**，原始日志位于 `build-combat-tsan/inflight-final/`。

默认与 Snowflake-enabled no-tests、完整普通构建和显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。Step 3 首轮完整 **658** 项实际 **3 FAIL**；修正后的复跑以最终记录为准。**658 = 654 PASS + 4 个既有 SKIP + 0 FAIL** 仍为 projection，不是实测完成结果，SKIP 不计 PASS。仓库合同、文档 commits、最终 HEAD 三项合同、push/`ls-remote`/Actions/PR 与最终状态交付均为 **PENDING**，Steps 3–6 未完成，没有转记前序切片的数字或远端收据。macOS Snowflake **36** 项仅为配置，不是远端执行。

生产 INFLIGHT full-process TSan 因已知 Lua `longjmp` 边界为 **NOT RUN（无通过证据）**，未为制造失败而重跑，永不写作 PASS，也不外推为全进程 Lua/core_app TSan。该 INFLIGHT 条目不覆盖通用取消协议、自动重连、通用多人身份、当时的生产客户端 BRCF/BRCE/Aspect/伤害/死亡、远端实体/资源/表现、远端 Launch、位置/物理复制、预测、跨连接旧包注入、BRPJ ACK/重试、late-join、动态 Cry、跨机或实体平台/GPU；后续 BRCE 镜像条目只收窄其明确证据范围，不回溯升级本条目，长期精确 CryENGINE v3.1.2 Build 1742 parity 继续 active。


## 追加：网络生产组合门禁修正（2026-12-11）

首轮完整 658 项为 **3 FAIL**，第二轮为 **1 FAIL**；没有把串行重试当作通过。随后定位并修正测试客户端的停止后 `ECONNRESET` 分类、预测旧 90-tick 终点竞态、同 tick 等待匹配指纹，以及旧 tick 的实际保留前驱/fresh-World 前提。真实 RST、错误指纹和旧 revision 仍按边界拒绝；没有生产源码或 Snowflake 改动。错误的容量/FULL-retry 方案已撤回。

修正后并行压力 **60/60 轮 PASS（114.52 秒）**，focused **19/19 PASS（24.60 秒）**，fuzz **36/36 PASS（6.55 秒）**，ASan+UBSan/LSan **16/16 PASS（26.58 秒）**。最新 scoped 独立评审 **Ready=Yes，零 Critical/Important/Minor**。完整日志与 RED/撤回证据见 `docs/superpowers/specs/2026-12-11-core-app-projectile-inflight-reload-design.md` 末节及 `docs/design/client_prediction.md` §12。最终未过滤全量实测 **658 = 654 PASS + 4 个既有 SKIP + 0 FAIL（377.02 秒）**（`20-full-final-code.log`），修正提交为 `d6f96c74eceff505a466939f5fb1e6e3637578fa`；首轮文档提交与最终 HEAD 合同 **3/3 PASS（185.70 秒）**；fast-forward 远端为 `1523f33649054c2918113fad1d56277909e44304`，Actions **NOT RUN**、PR=`[]`，最终状态事务见状态页；生产 INFLIGHT full-process TSan 继续 NOT RUN。

## 2026-12-11 实测：正式生产客户端的 BRCE 权威镜像

`CRY-NETWORK-REMOTE-COMBAT-001` 是独立追加条目，不替换或回溯升级 `CRY-ACTOR-DEATH-001`、REMOTE-PROJECTILE 或任何 PRODUCTION 条目。实现提交为 `22131d34289b30d6014192ca03441c33416de4c0` 和 `723444ce1497fd3fa152c9ae75bd7f183cb35d10`，Task 2 评审修复为 `64ff9290f68243310d740c35061bb6fa8f3a34b1`；本节的测试数字转录自 Tasks 1–2 报告及原始日志，本次文档同步未重跑。

参考源码只支持职责方向：`WeaponClientServer.cpp:134-164,499-504` 的远端 `ClShoot`/`NetShoot` 消费射击表现而非授予伤害，`Actor.cpp:3416-3430,3474-3480` 的 `NetKill`/`NetSimpleKill` 驱动客户端死亡，`Player.cpp:3411-3513,3853-3864` 在 `SetHealth` 后标记并序列化 `ASPECT_HEALTH`。BRCE 80 字节格式、固定 User/Chaser 身份、event 高水位、只读 DTO、trace 和测试拓扑均为 Break 设计；没有动态 Cry 证据，也不把这些字段冒充 Cry 原始协议。

### 实际生产行为

`CoreAppRemoteClient` 以值拥有固定 `CoreAppRemoteCombatMirror`，source/target 由 handle `{1,1}`/`{2,1}` 经 `break_aspect_aoi_id` 得到。公开面是只读 `core_app_remote_combat_state()`、包含 target/level/transaction/health/dead/valid 的值 DTO，以及 `CoreAppRemoteStats` 尾部十一项。初始 stats 全零；已知 target 可无有效健康，未知 id 查询失败。客户端没有权威伤害/复活调用或本地 combat kernel。

BRCE 需要 welcome session 和非零 CSNP，随后检查 outer version、canonical decode、当前 level、固定身份和语义状态。event id 可因共享 BRPJ 编号而跳过，但低于高水位或同号异内容拒绝；只有最新事件的完全相同 canonical 重放增加 duplicate，不重复健康、kind 计数或业务 trace。SHOT 不写健康，DAMAGE 不自行设置 dead，DEATH/REVIVE 使用权威事务状态。所有业务失败在提交前原子拒绝；trace 写失败是 post-commit FAILED，不加 protocol error，stats 和公开 state 保留已提交结果。

更高 CSNP 先完成 World/projectile rebaseline，再清 combat 当前代健康/transaction/dead/valid，写 `health_valid=0`，最后才提交 remote accepted level 和 pending World replay。固定身份、累计计数、event 高水位和最近事件保留；同代 CSNP 不重复清状态，旧代 BRCE 不能借重放绕过 level 门槛。没有跨资源事务或回滚声明。

### 证据一：source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback

Task 1 直接测试使用真实 canonical encode→decode。apply 桩成功构建后取得 **1 passed / 9 failed / 10 total** 的行为 RED，实现后 **10/10 PASS**；覆盖全部 kind、跳号、最新完全相同/同号冲突/低 id、失败原子性、独立 DEATH、REVIVE、查询和换代。初始宿主 self-test `failures=0`，指定 CTest 2/2，既有 remote projectile 加入后的回归 3/3。证据为 `build-baseline/remote-combat-task1-red-test.log`、`remote-combat-task1-green-test.log`、`remote-combat-task1-self-test.report`、`remote-combat-task1-green-ctest.log`、`remote-combat-task1-regression-ctest.log`。

`test_core_app_network_remote_combat` 的 canonical peer 使用真实 encoder、TLS/AUTH-v2、CSNP、World full/ACK 和 clock REPLY 屏障，正式 `core_app --connect` 是唯一生产接收端。正常业务顺序为：

```text
SHOT event=1 level=1
DAMAGE event=2 level=1 transaction=1 health=93
DAMAGE event=2 identical replay -> duplicate only, no business trace
DAMAGE event=3 level=1 transaction=2 health=0
DEATH event=4 level=1 transaction=2 health=0 dead=1
REVIVE event=5 level=1 transaction=3 health=100 dead=0
combat rebaseline level=2 health_valid=0
DAMAGE event=6 level=2 transaction=1 health=93
```

最终 shots/damage/death/revive/duplicates/highwater=`1/3/1/1/1/6`，target=4294967298、health level=2、health=93、dead=0、valid=1，projectile stats 全零。正常、早期、冲突及 `combat_wrong_outer_version`、`combat_truncated`、`combat_trailing_zero`、`combat_illegal_field` 都运行正式 `core_app --connect`：早期和四类无效输入的实际 CLI=2、applied=0/errors=1、战斗字段全零且没有业务行；同号 health=92 冲突的实际 CLI=2、保留首个 health=93，damage=1/highwater=1/duplicates=0，没有 health=92 业务行。四类无效输入还分别由 `combat_invalid` 组件调用证明 first=INVALID、rerun=FAILED 且恰好一个 protocol error。`combat_trace_failure` 仅为 `test_core_app_remote_driver` 组件证据：两次 run 都 FAILED，errors=0，stats/state 都保留 health=93/valid=1，不属于生产 CLI 证据。canonical peer 不是生产 core_app 服务端。

### 证据二：real core_app production-server/production-client Linux loopback

既有 `test_core_app_network_remote_projectile_production`、`_reload`、`_inflight` 同时运行生产 core_app 服务端、正式 `core_app --connect` 和独立 fire-only 触发端。fire-only 不应用 BRCE/BRPJ，不是接收证据；共享 User 也不是通用多人身份。

- 单发：生产客户端实际接收 SHOT event=2、DAMAGE event=3 health=93，shots/damage/death/revive/duplicates=`1/1/0/0/0`，highwater=3，health level=1、target=4294967298、valid=1；既有 BRPJ SPAWN/RETIRE event=1/4 保留。
- quiescent reload：两代 SHOT/DAMAGE 都应用，shots/damage=`2/2`，highwater=7，新代 health=93/valid=1，death/revive/duplicates=0。
- 首发在飞换级：旧代 DAMAGE 不进入新代，shots/damage=`2/1`，highwater=5，新代 health=93/valid=1，death/revive/duplicates=0。

这些结果只证明真实生产服务端到正式生产客户端的 SHOT/DAMAGE。**真实生产服务端 DEATH/REVIVE NOT RUN / 未交付**；上面的 DEATH/REVIVE 证据仅属于直接测试和 canonical test peer。

### RED/GREEN、fixture 与变异证据

Task 2 的 CI 执行语义先因 workflow 缺新测试/37 计数 RED，修改后 GREEN，仅证明 macOS 选择配置。旧生产 canonical combat 与真实单发分别完成旧有网络流程后因 BRCE trace/stats 缺失而 RED，见 `build-baseline/task-2-evidence/old-production-combat-red.log`、`old-production-projectile-red.log`；CI 日志为同目录 `ci-contract-red.log`、`ci-contract-green.log`。

首次 combined GREEN 尝试为 8/10，只有 reload/inflight 失败。真实 trace 证明新代 SHOT/DAMAGE transaction=1，新增 oracle 却写成 2；只修正 `test_core_app_remote_projectile_production.cmake` 的四个 fixture 字符串，生产代码不变。定向 2/2 GREEN（0.29 秒）见 `fixture-transaction-correction-green.log`，随后完整 Task 2 focused 10/10。

五项定向变异均实际 RED、精确恢复并重跑 GREEN：dispatch 不 apply（canonical+真实单发 2/2）、换代保留 target.valid（直接+canonical 2/2）、删除最新 canonical replay 分支（直接+canonical 2/2）、DEATH 接受 already-dead（直接 1/1）、DAMAGE transaction `<=`→`<`（直接 1/1）。`build-baseline/task-2-evidence/mutation1-*` 至 `mutation5-*` 保留 before/mutated SHA-256、build/RED/recovery/GREEN；最终 `final-build.log`、`final-green.log` 通过且没有变异残留。

Task 2 最终精确 focused 为 **10/10 PASS、0 FAIL（5.67 秒）**，见 `build-baseline/task-2-evidence/final-green.log`。评审修复只补 stats trace 的显式整数 varargs cast；其构建通过，canonical combat+remote auth 另为 **2/2 PASS（5.73 秒）**，见 `fix-round1-build.log`、`fix-round1-tests.log`。两次运行不合并，也都不是 Task 3 focused 复跑。

### 最终评审与本地门禁

原 deferred Minor 已由本轮 focused 覆盖关闭：wrong outer version、truncated、trailing zero 和非法 canonical 字段均经真实 TLS/AUTH-v2 进入正式生产 CLI 与组件 driver，早期拒绝也显式断言没有业务 trace；临时移除 decode/error guard 的受控变异在 truncated 组件用例 RED，精确恢复后 GREEN。尾随零字节由既有 envelope/registry 限制拒绝，没有为深入 decoder 修改 registry。

生产 BRCF、战斗 Aspect、通用身份、真实远端 Actor 实体/资源/动画/布娃娃/音频/死亡画面、Cry `PostRemoteSpawn()`/远端 Launch 和动态 Cry 继续开放。macOS Snowflake **37** 项仅为配置，远端 macOS NOT RUN。whole-branch 最终评审和 Task 3 final-code 门禁已有下文实际结果；验证提交的最终 HEAD 合同只在执行后写入 Task 3 report。首轮 Step 5 已普通 fast-forward 至 `201271a53977d30eab8b2783689c8d4ec8f166d8` 且 post-push `ls-remote` 一致；CI NOT RUN（无 Actions 行，不是 PASS），PR=`[]` 且未创建。最终状态 HEAD 不预写自身 SHA，须重跑三项合同后再由 controller fast-forward，后续 Step 6 交付 PENDING；生产三进程 full-process Lua/core_app TSan 继续 NOT RUN。前序切片结果不转记为本条目门禁，长期精确 CryENGINE v3.1.2 Build 1742 parity 继续 active。


### `CRY-NETWORK-REMOTE-COMBAT-001` 最终评审与 final-code 证据

最终代码 HEAD `750b1d321b810f8b89e9162b847fc1eb33055986` 的 scoped 复审由 agent-787 给出：首轮三个 delivery-blocking Minor 全部 **ADDRESSED**，无新破坏，deferred Minor 已解决，零未关闭 Critical/Important/Minor。生产 CLI 的 normal/early/conflict/四类无效输入与组件 trace-failure 的证据归属已分别记录；没有将 canonical DEATH/REVIVE 或组件结果升级为真实生产服务端/生产 CLI 的其它能力。

本切片重新取得而非继承的门禁为：

- focused **10/10 PASS、0 FAIL（5.60 秒）**；全部 fuzz **36/36 PASS、0 FAIL（6.64 秒）**。
- ASan+UBSan/LSan **19/19 PASS、0 FAIL（26.75 秒）**，显式 `detect_leaks=1`，无 sanitizer/leak 诊断。
- TSan 直接 mirror/projectile Session/combat Session/replica 分别 **10/10、10/10、36/36、10/10**（0.009/0.015/0.110/0.009 秒），canonical remote-combat **1/1 PASS（1.06 秒）**，无 TSan 诊断。生产三进程 full-process Lua/core_app TSan **NOT RUN**。
- 默认与 Snowflake-enabled no-tests、完整普通构建和全部显式 fuzz targets 通过。ASan/TSan 的初次构建各因旧生成规则缺新 direct target 而 exit 2，自动 regeneration 后的单项 probe 与原精确构建通过；不是行为 RED，没有修改源码或测试。
- 首轮未过滤 **660 = 655 执行 PASS + 4 SKIP + 1 FAIL（377.74 秒）**。唯一失败为原规格“受限角色称谓”违反中性命名合同；只改为“角色生命”，覆盖测试 1/1 GREEN 后，完整复跑为 **660 total = 656 执行 PASS + 4 个既有 SKIP + 0 FAIL（378.59 秒）**。SKIP 为 D3D12 dependency gate 与三个 core_app NM 能力合同，不计 PASS。
- 全量后默认 no-tests 复建通过；naming/source-encoding/CI semantics **3/3 PASS（3.54 秒）**，`git diff --check` 通过。

所有新日志位于 `build-baseline/task3-final-20261211-163524/`、`build-combat-asan/task3-final-20261211-163524/`、`build-combat-tsan/task3-final-20261211-163524/`；逐命令与 RED/GREEN 证据见规格 §11 和 Task 3 report。验证文档提交和该确切 HEAD 的 crash-build/contract-compat/CTest-config 结果只在实际产生后写入 report，不预写自身 SHA。首轮 Step 5 已到 `201271a53977d30eab8b2783689c8d4ec8f166d8` 并经 `ls-remote` 确认，CI NOT RUN、PR=`[]`；Step 6 最终状态 HEAD 不预写自身 SHA 或声称已推送，其合同和后续 fast-forward 按实际结果记录，长期精确 CryENGINE parity 继续 active。


## 2026-12-11 实测：正式生产客户端的 combat Aspect/BRCE 收敛

`CRY-NETWORK-REMOTE-COMBAT-ASPECT-001` 是独立追加条目，不替换或回溯升级 `CRY-NETWORK-REMOTE-COMBAT-001`、`CRY-ACTOR-DEATH-001` 或任何 projectile/production 条目。本节转录 Tasks 1–2 报告和原始日志，本次文档同步未重跑。

参考源码只支持职责方向：`Player.cpp::SetHealth/NetSerialize` 标记并序列化健康，`Actor.cpp::NetKill/NetSimpleKill` 驱动远端死亡，`WeaponClientServer.cpp::ClShoot` 消费射击而非授予伤害。Break 的 Aspect 7/8、BRCE、schema hash、record epoch、envelope sequence、DTO、统计和收敛 predicate 都不是 Cry 原始协议；动态 Cry 差分 NOT RUN。

### 实现与生命周期事实

实现提交为 Task 1 `48ab8edd3238e59a2e372012d25f7c250ee88d02`、Task 2 `796b1ece81a9766d018857b5e706c43281c88059`；计划容量校正为 `8108073ec288a4415a1c780f3818253a5d020123`，Task 2 评审修复为 `b0db0936b4d6aad5eb7cd7d9643bedcd66f418ce`。Snowflake 固定 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，wire/id/registry/CLI 未改。

独立 receiver 拥有 manager、receive-only session/bridge 和固定 combat 8-schema store；三槽保留 index 0，两个逻辑对象为 User `{1,1}`、Chaser `{2,1}`。首片 schema hash 和 CSNP 前置严格检查，World-only 不分配。每个真实 envelope 经 manager/bridge 并逐条 drain；只有目标 record epoch 前进才更新健康/flags 和 observed sequence，不能用本地 value revision 代替。

收敛要求 health 相同、flags 只有 bit0 且等于 BRCE dead、当前代状态有效、sequence 非零且 **Aspect observed sequence 严格大于最新 BRCE DAMAGE/DEATH/REVIVE sequence**。SHOT/duplicate 不推进健康顺序，未知 flags/暂时 mismatch 不是协议错误，边沿统计只计 false→true。更高 CSNP 使当前健康/flags/converged 失效而保留接收高水位、record/observed 诊断和累计计数；同代不清，旧代拒绝，不做 Aspect bridge rebaseline。destroy 为 manager→session→store，并先于 projectile/World/TLS/socket。

评审发现的 transport-wide one-pump skip 缺陷由 per-slot `aspect_initial_csnp_sent[]` 修复：只有同槽真实初始 CSNP encode+send OK 才允许 Aspect sync，失败保持关闭，slot release/add/move 有明确生命周期。真实 send OVERLOAD、真实 encode failure 和 two-session 隔离三个回归在旧实现 RED（**167 passed / 3 failed / 170 total**），修复后 transport **1/1（7.22 秒）**、focused **15/15（24.56 秒）**。

### 证据一：source-derived + unit/focused

Task 1 的可编译 getter 桩在合法 epoch-1 baseline 后仍为 0（**12 passed / 1 failed / 13 total**）；receiver/predicate 桩不能产生合法投影/收敛（**0 passed、12 failed assertions、8 cases**）。最终实现直接 **13/13、8/8 PASS**，focused **6/6（0.02 秒）**。覆盖 epoch/本地 revision 分离、幂等/stale/conflict、DORMANT/DESTROY、User/duplicate 隔离、缺字段、严格 sequence/health/dead/flags、invalidate/reproject、失败原子性和查询边界。

两槽 fixture 改三槽、头/指针/DTO 修正、wire buffer 隔离和 borrowed `encoded_packet` 生命周期均保留为夹具历史，未冒充产品 RED。公共 C++20 头合同通过。首版 deferred Minor 已由 `b7fe43812181f6bca0ae60ad797724b4335a5222` 的真实 `PlatformThread` 非 owner 查询关闭：worker 得 0，owner epoch/revision/value 不变；该覆盖直接 PASS，agent-793 复审标为 ADDRESSED，无新破坏。

### 证据二：real production-client/canonical-test-peer Linux loopback

canonical peer 使用真实三槽/8-schema source、显式 epoch 的 canonical encoder 和 17-byte BRFG fragmenter，正式 `core_app --connect` 是唯一生产接收宿主。覆盖 CSNP 前/schema 拒绝、真实乱序/incomplete duplicate、DAMAGE 后收敛、health=92 暂时未收敛再 93 收敛、DEATH/REVIVE 的 health/flags、level 2 invalid→新 BRCE→Aspect 再收敛和 clock 有序处理屏障。

六个精确投影的 health/flags/converged 为 `93/0/1`、`92/0/0`、`93/0/1`、`0/1/1`、`100/0/1`、`93/0/1`；最终 applied/rejected/drained=`6/0/6`、duplicate=1、pending=0、epoch=6、observed=25、BRCE health sequence=23、false→true=5。early/schema 的真实 CLI=2，组件另区分 REJECTED/INVALID；post-commit trace failure 只属组件，保留 health=93/valid=1、errors=0。**canonical DEATH/REVIVE 不是生产服务端 DEATH/REVIVE。**

Task 2 CI 配置先 RED 后 GREEN，旧 canonical 因零目标投影 RED；故意 mismatch 的独立 Aspect/BRCE 精确列表是夹具修正。上述证据不属于真实生产服务端。

### 证据三：real core_app production-server/production-client Linux loopback

既有 single、quiescent reload、inflight 三进程组合同时运行真实生产 core_app 服务端、正式生产接收端和独立 fire-only 端。fire-only 仅以 30 秒有界完整行 trace 读取作调度屏障，不创建/应用 receiver。最终三者均 target=4294967298、health=93、flags=0、valid=1、converged=1，rejected/pending=0：

| 模式 | applied/drained | record epoch | Aspect seq > BRCE seq | false→true |
|---|---:|---:|---:|---:|
| single | 2920 / 2920 | 2828 | 6535 > 552 | 1 |
| reload | 2900 / 2900 | 2810 | 6551 > 2183 | 2 |
| inflight | 2910 / 2910 | 2819 | 6515 > 2190 | 1 |

reload/inflight 分别观察 level-2 valid=0/converged=0、新代 BRCE、随后再收敛。这里只证明真实生产服务端 SHOT/DAMAGE 与 Aspect 收敛，不证明生产服务端 DEATH/REVIVE。

### RED/GREEN、变异与当前状态

Task 2 旧真实单发因缺新 Aspect stats RED，最终三项生产组合 GREEN。五项定向变异均 RED、SHA-256 精确恢复并 GREEN：跳过 dispatch（0/2→2/2）、epoch `>`→`>=`（直接 RED→1/1）、sequence `>`→`<=`（0/2→2/2）、invalidate 保留有效状态（0/3→3/3）、忽略 rejected delta（直接 RED→1/1）。Task 2 实现后的精确 focused **12/12（5.61 秒）** 与评审修复后的 **15/15（24.56 秒）** 是不同运行。

本段首版以 focused 结果收窄正式客户端 combat Aspect 接收/收敛缺口；后续最终评审、deferred Minor 关闭和 fresh 本地门禁见末节，不继承旧 660 项或远端收据。macOS Snowflake **39** 仅配置、远端 NOT RUN；生产三进程 full-process Lua/core_app TSan **NOT RUN**。BRCF、通用 Aspect schema/身份、自动重连、远端表现和动态 Cry 继续开放，CI/远端交付 PENDING，长期精确 CryENGINE parity 保持 active。


### `CRY-NETWORK-REMOTE-COMBAT-ASPECT-001` 最终评审与 fresh 门禁

最终代码 `b7fe43812181f6bca0ae60ad797724b4335a5222` 修复本地 OOM/FAILED 被误计为 peer protocol error，并以真实 `PlatformThread` 覆盖非 owner record-epoch 查询。agent-793 scoped 复审将两项均标为 **ADDRESSED**，无新破坏，deferred Minor 关闭，无开放 findings。host OOM/FAILED 是真实 TLS 组件 driver 的本地结果注入，不是实际 allocator exhaustion 或生产 CLI fault injection；非 owner 新增覆盖直接 PASS，不伪造 RED。

本切片新取得：focused **15/15（24.58 秒）**、全部 fuzz-label **36/36（6.55 秒）**、两种 no-tests 构建通过；ASan+UBSan/LSan **22/22（26.49 秒）**、无诊断；TSan 直接 receiver/Aspect/Aspect Session/projectile Session/combat Session/replica **8/8、13/13、12/12、10/10、36/36、10/10** 与 canonical **1/1（0.54 秒）**、无诊断。完整普通构建及全部 29 个显式 fuzz targets 通过。

首轮未过滤全量为 **662 = 657 执行 PASS + 4 SKIP + 1 FAIL（373.20 秒）**，唯一失败是规格中性命名；仅改一行规格措辞后，覆盖合同 **1/1 GREEN（3.56 秒）**，复跑为 **662 = 658 执行 PASS + 4 个既有 SKIP + 0 FAIL（370.31 秒）**。SKIP 为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计 PASS。全量后 no-tests 复建通过；naming/source-encoding/CI semantics **3/3（3.56 秒）**。

验证文档提交及每个精确 HEAD 的最终合同输出由 Task 3 report 记录，文档 HEAD 改变时重跑。该结果不升级旧条目，不证明 canonical DEATH/REVIVE 是生产服务端能力。首轮 Step 5 推送与 CI/PR 实际收据见末节；Step 6 最终状态提交须 fresh 合同并由 controller 最终推送，此前 PENDING。macOS 39 仅配置，生产 full-process Lua/core_app TSan NOT RUN。BRCF、通用身份/schema、远端表现和动态 Cry 继续开放，长期精确 CryENGINE parity 保持 active。


### combat Aspect 首轮 Step 5 交付收据（2026-12-11）

`origin/cryengine-behavior-parity` 已普通 fast-forward 从 `9cf0398b407e5418d73554e0d36a35edfffa915f` 到 `00ec0ebfcde816ac0d4825e2215abbb95d17f969`，post-push `ls-remote` 精确一致。Actions 无行，CI **NOT RUN**，不是 PASS；PR=`[]`，未创建。无强推或 master 合并。Step 5 已完成，但不回溯升级任何 parity 条目或证据等级。

Step 6 本地状态提交只记录这一首轮收据，不包含自身 SHA、不声称自身已推送。该精确 HEAD 须 fresh 通过 crash-build/contract-compat/CTest-config，再由 controller 最终 fast-forward 并以 `ls-remote` 核对；最终 SHA 仅由 controller 的最终远端输出/回复记录，Step 6 在此之前 PENDING。

canonical DEATH/REVIVE 仍不是生产服务端 DEATH/REVIVE，host 本地结果注入仍不是 allocator exhaustion/CLI 注入；macOS 39 仅配置，生产 full-process Lua/core_app TSan NOT RUN，长期精确 CryENGINE parity 继续 active。


## 2026-12-11 实测：真实生产 projectile 致死与死亡后第 16 发

`CRY-NETWORK-PROJECTILE-PRODUCTION-LETHAL-001` 是独立追加，不替换或回溯升级 `CRY-ACTOR-DEATH-001`、REMOTE-COMBAT、REMOTE-COMBAT-ASPECT 或旧 projectile/production 条目。参考源码只支持权威首次碰撞、死亡通知和健康 Aspect 的职责方向；Break 的 BRCF/BRCE/BRPJ、固定 User/Chaser、事件编号、trace 和测试屏障不是 Cry 原始 wire，也没有动态 Cry 差分。

实现提交为 `7f6afba85ec39f1ea0db8ef33ea0f3d0328d8199`，三项评审合同修复为 `83ea4b7062f03fbaa078856948a32cb71c9c3317`；Task 1 与修复已独立 scoped 评审清洁。Task 2 从后者开始，永久差异只含测试/CTest/CI。Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、生产行为、wire/id/registry、CLI、武器和源 scenario 均未改变。

### 实际回路和精确证明

真实 Linux TLS/AUTH-v2 回路由生产 core_app 服务端、正式 `core_app --connect` 生产接收端和独立 fire-only 端组成。fire-only 逐发执行 sequence/projectile id 1..16 的 canonical BRCF 与匹配 IMPACT RETIRE；在第 15 发后、第 16 发前只读生产 trace，要求 DAMAGE 59、DEATH 60、RETIRE 61 以及 health=-5/flags=1/valid=1/converged=1 且 sequence 严格有序的目标 Aspect。共同 30 秒 deadline 覆盖内外读取，fire-only 不创建/应用 receiver。

生产 trace 严格为 **DAMAGE 59 → DEATH 60 → RETIRE 61 → SPAWN 62 → SHOT 63 → RETIRE 64**，DEATH 后无新 DAMAGE/DEATH。最终 shots/damage/death/revive=16/15/1/0，spawned/retired/active=16/16/0，health=-5/dead=1，Aspect=-5/flags=1/converged=1。BRCE-only highwater=63；最后 RETIRE 64 属于共享 Session/projectile 编号并单独验证，不写进 BRCE 镜像。

收敛为 **14+coalesced-1=15**：14 个普通 DAMAGE 各一个 false→true，致死 DAMAGE 59/DEATH 60 在下一次目标 Aspect 前共用一个未收敛区间。位置敏感 validator 要求 14 个 pre-59、15 个总边沿、致死对之间无目标 Aspect/true 边沿以及之后的致死收敛。两个负副本分别插入中间 Aspect、移动 pre-59 边沿而保持总数 15，均被拒绝；它们不冒充生产证据。派生 scenario 的 exactly-once/原文恢复检查和两个 pre-launch 负夹具同样通过。

### 实际变异、focused 和交付状态

- 漏 DEATH：15 DAMAGE/0 DEATH，BRCE dead=0/highwater=59，Aspect flags=1/converged=0，有界 pre-16 屏障 RED；SHA-256 恢复后 1/1 GREEN。
- 放开死亡目标扣血：server events_sent=66，生产 receiver 对 already-dead DAMAGE REJECTED、errors=1，driver RED；没有观察到客户端 health=-12 提交。恢复后 1/1 GREEN。
- 停在 15：fire/shots/highwater=15/15/60，RETIRE 61 存在而 62/63/64 缺失，正常关闭断言 RED；receiver SIGPIPE 仅为次级症状。恢复后 1/1 GREEN。

三项都先构建成功、反向 Edit 精确恢复再重跑。最终 before hash 全匹配且 tracked source diff 为空；lethal+single+reload+inflight+CI semantics **5/5 PASS（0.56 秒）**，verbose lethal **1/1 PASS（0.27 秒）**。server BRCE/BRPJ sent=64/64 是双份发送；fire-only=16/clean EOF，三进程均 0。逐命令/hash/log 见 Task 2 report 的排除目录引用。

本条目不交付生产 BRCF、生产 REVIVE、通用身份、remote presentation、远端 Launch、动态 Cry、跨机或实体平台。该段为前半快照时点；clean whole-branch/scoped 评审与 fresh 本地门禁见末节，精确 HEAD 合同见 Task 2 report。最终状态、Step 6 和 push 均 PENDING；macOS **40** 仅配置，生产 full-process Lua/core_app TSan NOT RUN，长期精确 parity 继续 active。


### `CRY-NETWORK-PROJECTILE-PRODUCTION-LETHAL-001` 最终评审与门禁

whole-branch 评审未发现实现侧缺陷；agent-797 对 TSan 计划修复为 **ADDRESSED、无新破坏**，零开放发现。fresh 结果为 focused **22/22（38.10 秒）**、fuzz **36/36（6.86 秒）**、ASan+UBSan+LSan **21/21（50.82 秒）**、direct/component TSan **99/99**；无 sanitizer/leak/race 诊断，ASan/TSan 构建为 **11.74/10.04 秒**。

两种 no-tests **4.67/5.26 秒**、完整构建 **4.66 秒**、29 个 fuzz targets **3.99 秒**。未过滤全量 **663 = 659 PASS + 4 SKIP + 0 FAIL（375.63 秒）**，SKIP 为 D3D12 dependency gate 与三个既有 NM 合同；全量后 no-tests **0.20 秒**，仓库合同 **3/3（3.75 秒）**。日志位于 `build*/projectile-lethal-final-20261211-230516/` 三个对应树。

Step 5 已完成：验证提交 `526a5b04dc74c4b912501edb50eaedfb9097b533` 的三项合同 **3/3 PASS（168.93 秒）**。首轮交付已将 `origin/cryengine-behavior-parity` 从 `f5ca92f34c992f43bf010e435b9a385fce24f280` 普通 fast-forward 到该 SHA，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**，PR=`[]` 且未创建，无强推或 master 合并。本次最终状态提交不包含自身 SHA、不声称已推送；其精确 HEAD 须 fresh 三项合同，再由 controller fast-forward，最终 SHA 由 controller 的 `ls-remote`/最终回复给出，Step 6 在此之前 PENDING。production-lethal TSan CTest 与 full three-process Lua/core_app TSan **NOT RUN**。本项仍是 source-derived + unit/focused + real core_app production-server/production-client Linux loopback，不升级旧条目，不改变 63/15、14+coalesced-1 或长期非目标。

2026-12-12 追加限定（不改写上述历史证据）：上述 lethal PASS 是单次或少量运行结果，不代表该测试确定性稳定。`test_core_app_network_remote_projectile_production_lethal` 在 `576b8392` 上实测 8/120 失败、在 `34b91b38` 上 3/190 失败：第 16 发（死亡后）RETIRE 偶为 BLOCKED 而非 IMPACT（服务端 `projectile_impacts=15 projectile_blocked=1`），测试只等待 IMPACT。变量为第 16 发发射 tick（受墙钟影响），遮挡原因未证实；列为待修复的既有测试稳定性问题，见 `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001` 的 fresh 门禁记录。根因已在 2026-12-12 查明并修复，见下文 `CRY-AI-DEAD-AGENT-001` 小节：死亡后的 Chaser 仍在追逐，偶尔偏离第 16 发的路径，弹丸改撞动态墙。

## 2026-12-12 实测：正式 core_app 远端输入发送 BRCF

`CRY-NETWORK-REMOTE-INPUT-FIRE-001` 是独立追加条目，不替换或回溯升级 `CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001`、RELOAD、INFLIGHT、LETHAL 等 fire-only 生产条目，也不升级 REMOTE-COMBAT/REMOTE-COMBAT-ASPECT。那些条目的开火端仍是独立 fire-only 测试客户端。

### 参考源码与 Break 边界

- `CryEngine/CryAction/ActionMap.cpp:234-345`：输入事件按 activation mode（`eAAM_OnPress`/`eAAM_OnRelease`/hold）与动作当前状态分发，press、down 与 release 是不同事件。Break 只取“按下边沿产生一次动作”这一方向：`break_kernel_action_map_event_pressed()` 只匹配刚处理事件的 source/code/pad，要求事件前不是 down、事件后 just-pressed；release、held、重复 down、轴和未连接手柄都不触发。完整 activation mode、修饰键、hold 时间和 XML ActionMap 不交付。
- `Game/GameDll/WeaponInput.cpp:54-69,75-80`：`attack1` 通过 action handler 分发给武器，游戏动作与武器行为分离。Break 对应为 `fire` 动作只产生开火意图；武器、命中、伤害和死亡仍由服务端 `BreakCombatSession` 裁决。
- BRCF/v1 64 字节、BRCE、`mouse-left`/`pad-button` scenario 语法、受控 User/Chaser 拓扑和“User 眼位连线到 Chaser”的固定瞄准都是 Break 本地设计，**不是 Cry 原始协议或通用瞄准**。没有动态 Cry 差分。

### 实际实现

- 共享 ActionMap：`552b5b1c` 把 kernel 绑定存储/求值抽出为无 World 的 `BreakKernelActionMap`，原 `break_kernel_bind_actions()`/`break_kernel_eval_actions()` 委托它；`core_app_actions` 是离线和远端唯一默认绑定表。
- scenario：`876d52d3` 新增 `<tick> key mouse-left <0|1>` 和 `<tick> pad-button <pad> <button> <0|1>`；pad-button 不设置 connected，因此没有 pad 轴/后端连接时不会触发 fire。
- `CoreAppRemoteInput`：`0c381d17` 实现无 socket 的输入游标、逐事件边沿、有界队列、视图门控、sequence 与 SHOT 回执；身份修正 `827be58f` 使用正式 CSNP ECS 身份 User `(2,1,flags=1)`、Chaser `(3,1,flags=2)`。BRCE SHOT 的 source 是持久 handle 1 的 AOI id `4294967297`，与 ECS index 属于不同编号域，不得互换。
- 正式客户端：`827be58f` 把 `--scenario`/`--input-bindings` 转发到 remote 配置，联网前校验文件和不支持命令；BRCF 只经既有 `remote_send_envelope` 发送，发送成功后才提交 sequence；`6fca95c9` 修复 timeout 统计被 Aspect stats 清零并新增 timeout/EOF canonical 用例。
- 回执与退出：只有通过 BRCE mirror 高水位/去重、source=`4294967297`、level 与 transaction 均匹配已发送 sequence 的 SHOT 才确认；quit 后在 `io_timeout_ms` 内等待全部回执，超时返回 TIMEOUT（`fire_timeouts=1`），活动 scenario 未完成时的 EOF 返回失败，不伪造成功。
- 信任边界：BRCF 的 origin/direction/max_distance 仍由客户端提供，服务端只从认证连接选择 shooter；本条目不扩大该边界。后续 `CRY-NETWORK-HITSCAN-SERVER-ORIGIN-001` 收窄 hitscan 路径（起点由服务端结算），`CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001` 再收窄 projectile 路径：本条目的生产回路走 projectile 路径，core_app 已注册回调，发射 origin/direction 现由服务端结算（服务端眼位→客户端声称点），`max_distance` 仍来自客户端并决定声称点位置。生产回路只按 id/level 识别 SPAWN、不检查起点，本条目证据不因此升级。

### 实际验证

- 组件：`test_core_app_remote_input` **13/13**（含旧 ECS 身份 `(1,1,1)/(2,1,2)` 不匹配的负回归）；输入游标修复（`fix(core_app): replay remote input across skipped frames`）后 **15/15**，新增服务端帧跳跃时补放跳过 tick 的两例回归，修复前实际 RED。
- canonical TLS/AUTH 对端：`fire`（错误 transaction=2 SHOT 及其重复不解除等待，正确 transaction=1 才 ack）、`fire_reload`（seq/level/view tick=1/2，sequence 跨换代不重置）、`fire_timeout`（result=5、timeouts=1、pending=1）、`fire_eof`（result=CLOSED/FAILED、pending=1）均 PASS。
- 真实两进程：`test_core_app_network_remote_input_fire` 只启动生产 core_app 服务端和正式 `core_app --connect --scenario core_app_remote_fire_production.scenario --input-bindings core_app_remote_fire.bindings`，不启动 fire-only。某次运行观测到 BRCF `sequence=1 level=1 view_tick=122`（view_tick 随认证时点变化，测试不断言），客户端 `fire_edges/requests_sent/shot_acks=1/1/1`、pending=0、timeouts=0、health=93、BRCE highwater=3、Aspect converged=1；server `accepted=1 rejected=0 events_sent=2 projectiles_launched=1 projectile_impacts=1`。
- fixture 在 tick 120 开火：tick 300 时 User 已下坠导致弹道 blocked（Task 4 扫描 tick 185/190/200/300 均 blocked，tick 90/120/150/170/180 均命中）；tick 120 在 50 ms launcher 轮询下的认证点（server tick 37–55）之后、下坠点之前。
- 四项定向变异均实际构建运行：忽略 pressed（组件 8/13 FAIL、生产与 canonical RED）、release 也入队（组件 9/13 FAIL、edges=2/4，生产与 canonical RED）、SHOT 不查 transaction（组件 3/13 FAIL，canonical 在 transaction=2 SHOT 后提前退出 RED）、移除 presentation gate（组件 2/13 FAIL，canonical 在 World 可见前发 BRCF RED）。每项反向 Edit 恢复，SHA-256 与 before 一致后 GREEN；散列与日志在未提交的 `build-baseline/remote-input-fire/`。
- Task 5 focused+合同 **19/19 PASS**。

### 未交付与 PENDING

不交付完整 Cry ActionMap、通用相机/瞄准、射程的服务端约束（hitscan 与 projectile 起点后续分别见 `CRY-NETWORK-HITSCAN-SERVER-ORIGIN-001`、`CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001`）、自动武器节奏、预测/回滚、通用多人身份、生产 REVIVE、远端表现或动态 Cry 差分。Task 6 fresh 门禁已实测（代码 HEAD `de0bb8f3`，详见规格 11.5）：未过滤 **673 = 669 PASS + 4 SKIP + 0 FAIL（374.84 秒）**，SKIP 不计 PASS；fuzz **36/36（6.63 秒）**；ASan+UBSan/LSan **33/33（40.54 秒）**，真实两进程 ASan 5/5（首个 World tick 34–39，BRCF view_tick 123–132）；TSan 直接 124/124、canonical fire 7/7；lethal 0/20 失败；两种 no-tests、仓库合同 6/6 通过。验证提交 `d20f6febe51f061e8213e017da60b96390a032cb` 的精确 HEAD 三项合同 **3/3 PASS（183.50 秒）**。首轮交付已将 `origin/cryengine-behavior-parity` 从 `1b8a23f34fb6887be9f406f5f65ba9fda235c2bf` 普通 fast-forward 到该 SHA，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。生产 full-process Lua/core_app TSan **NOT RUN**；macOS Snowflake 选择 **49** 项（终审修复轮由 46 增加 `test_core_app_network_remote_input_fire_{trace_sent,stale,zero_frame}`）只是配置，未运行。长期 CryENGINE v3.1.2 Build 1742 parity 继续 active。

## 2026-12-12 实测：hitscan 起点由服务端结算

`CRY-NETWORK-HITSCAN-SERVER-ORIGIN-001` 是独立追加条目，不回溯升级 `CRY-NETWORK-REMOTE-INPUT-FIRE-001`、REMOTE-COMBAT 或任何 projectile 生产条目。

### 参考源码与 Break 边界

- `WeaponClientServer.cpp:134-164`（`RequestShoot`）：`:143,151` 按 `IsServerSpawn(pAmmoType) || forceExtended` 选择 RMI。`WeaponSystem.cpp:409-416` 的 `IsServerSpawn` 读弹药参数 `serverspawn`；`Single.cpp:1632` 传 `forceExtended=false`。`Bullet.xml` 没有 `serverspawn`，设为 1 的是 Rocket、ExplosiveGrenade、SCARGrenade、C4Explosive、HomingMissile 等。因此普通子弹走 `SvRequestShoot(pos, dir, hit, ph)`，只有 serverSpawn 弹药走 `SvRequestShootEx(pos, dir, vel, hit, ...)`。
- `WeaponClientServer.cpp:418-467`（`SvRequestShoot`）：服务端检查开火者存活，客户端 pos/dir 只用于其他客户端的表现射线，结算调用 `NetShoot(params.hit, ph)`。`:470-495`（`SvRequestShootEx`）对 serverSpawn 弹药直接使用客户端 pos/dir/vel，不校验。
- `Single.cpp:2773-2780`（`NetShoot`）：`pos = NetGetFiringPos(hit)`，`dir = ApplySpread(NetGetFiringDir(hit, pos))`。`Single.cpp:2058-2105`：`NetGetFiringPos` 取服务端角色的 `weaponPosition` 或武器 helper，`NetGetFiringDir` 为 `(probableHit - firingPos).normalized()`。`NetShoot` 随后调用 `NetShootEx`（`Single.cpp:2783`），后者 `SpawnAmmo` 并 `Launch(pos, dir, vel)`（`:2804,2818`）；`WeaponSystem.cpp:124` 把 Bullet 注册为 `CBullet`。所以 Cry 中 hitscan 与子弹同走 `NetShoot` 弹丸路径，普通子弹在服务端也从服务端起点生成弹丸。`hit` 是客户端 `GetProbableHit`（`Single.cpp:1437`）的命中点，弹丸会飞过它。
- Break 对齐的范围：hitscan 只对齐“服务端起点 + 指向客户端声称命中点的方向”，起点偏差不作为拒绝条件。Break 把射线截断在声称点 `origin + dir * max_distance`，这是 Break 自身限制，Cry 弹丸不在 hit 处停下。Break projectile 建模的正是 CBullet（见 `CRY-ACTION-UNIFORM-PROJECTILE-001`）；本条目交付时它仍用客户端起点，生产 remote fire 恰走该路径。该缺口已由后续 `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001` 在注册回调时收窄。BRCF 字节、固定 User/Chaser 与 0.25 眼高是本地设计。不实现散布（`ApplySpread`）、`weaponPosition`/武器 helper、准星辅助或回溯起点；没有动态 Cry 差分。

### 实际实现

- `9affae05`：`BreakCombatSessionConfig` 尾部新增可选 `shooter_origin`/`origin_user`。未注册时行为与之前逐位相同。注册后 hitscan 分支以服务端起点、`normalize(claimed - server_origin)`、`|claimed - server_origin|` 调用 `break_kernel_combat_fire()`，`view_tick` 不变。回调失败、输出非 finite、声称点非 finite 或与服务端起点重合时 `rejected++`。所有拒绝都发生在 replay 标记之前，因此不扣弹、不发事件，同 sequence 修正后可以重投。projectile 分支当时不调用回调（后续 `19d22cda` 改为共用同一 helper，见 `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001`）。
- `a30b8d41`：`normalize(direction)` 为零向量（过短或溢出）时拒绝，同样不标记 replay。
- `40e2fb53`：core_app 的 `runtime_shooter_origin` 只对 index 和 generation 都匹配的 `runtime->user` 返回 `user_position + (0, 0.25, 0)`，其它实体返回 `BREAK_KERNEL_INVALID`。换关卡 rebaseline 不清除回调。
- `max_distance` 仍来自客户端，替换后的射线长度可能大于客户端值；服务端射程上限是保留缺口。

### 实际验证

- Session unit：`test_break_combat_session` **42/42**。覆盖起点替换并指向声称点、篡改起点无法绕过服务端遮挡、未注册时原值不变、回调失败/NaN/重合与退化方向的拒绝（之后同 sequence 重投被接受且 duplicates=0）、projectile 不调用回调（该用例后续已反转为 `projectile_launches_from_server_origin_toward_claimed_hit`）。
- core_app component：`test_core_app_combat` **23/23**。新增两个用例。`runtime_hitscan_eye_height_reaches_a_target_the_feet_line_misses` 设置 User (3,2,-4)、Chaser (3,3.15,-2)，客户端声称点 (3,2.25,6)。场景 raycast 按 BVH AABB 判定，Chaser 代理 AABB y∈[2.15,4.15]；眼位 y=2.25 在盒内而命中，脚底 y=2.0 在盒外而擦过。`runtime_shooter_origin_accepts_only_the_bound_user` 断言返回 (-1.5,2.25,4)，并断言 Chaser、generation 不匹配、空实体、空 runtime、空输出均为 INVALID 且不写输出。`test_core_app_combat` 直接包含 `core_app_combat.c` 来调用 static 回调，生产代码没有新增后门。
- 两进程 Linux loopback：`test_core_app_network_combat_origin_tamper` 由测试客户端 `test_core_app_net_client` 连接真实 core_app 服务端。客户端把起点放到 Chaser 前 1 m，`max_distance=2`，声称点不变。服务端 SHOT 的 hit_distance=6.98566，等于第 32 帧 User 眼位到命中点的距离，误差 4.8e-7，阈值 0.01。命中点在该眼位→声称点线段上（along=0.815，偏离 0，阈值 0.01）。连续 5 次结果相同。该检查依赖结算帧的 CSNP 到达客户端，服务端 8 槽 outbox 溢出会丢帧并误报 FAIL；Task 4 fresh 在 ASan 下重复 10/10 通过、普通树重复 0/20 失败，每次匹配帧均为 32、误差 4.76837e-07。
- 定向变异，每项都记录了 SHA-256 并用反向 Edit 恢复到 before 散列后 GREEN，日志在未提交的 `build-baseline/server-origin/task3-mutation-*.log`：
  - 删除替换：Session 2 例、组件 3 例、origin_tamper 3 项检查 RED。
  - 回调失败退回客户端起点：拒绝用例 RED。
  - projectile 分支调用回调：projectile 用例 RED。
  - 眼高改为 0：两个新组件用例 RED。
  - 方向改为客户端方向：origin_tamper 的共线检查 RED。
- 覆盖限制：生产 remote fire（`core_app --connect` 客户端）的服务端带 `--combat-projectile`，走弹丸路径，不覆盖 hitscan 分支（弹丸路径自 `19d22cda` 起调用同一回调）。生产客户端 + hitscan 服务端组合没有 CTest。

### 未交付与 PENDING

不交付射程上限、散布、准星辅助、`weaponPosition`/helper/动画枪口、回溯起点、预测/回滚或通用多人身份。projectile 服务端起点当时列为后续切片缺口，现已由 `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001` 在注册回调时收窄。Task 4 fresh 门禁已在代码 HEAD `4b07f149` 实测（规格 §9.1）：未过滤 **674 = 670 PASS + 4 SKIP + 0 FAIL（383.48 秒）**，SKIP 不计 PASS；fuzz **36/36（6.68 秒）**；ASan+UBSan/LSan **36/36（43.47 秒）**，0 诊断；TSan 直接 **153/153**、canonical fire 7/7；lethal 0/10 失败；两种 no-tests、仓库合同 6/6 通过。首轮交付已将 `origin/cryengine-behavior-parity` 从 `2b10771de8ff2b38e31f9bba0cd6bdb454d553cc` 普通 fast-forward 到验证提交 `c898552b68c699fcc51e0f698f527768caeaf908`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。验证提交精确 HEAD 三项合同 **3/3 PASS（173.20 秒）**。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。生产 full-process Lua/core_app TSan **NOT RUN**。macOS Snowflake 选择由 49 增至 **50**（新增 `test_core_app_network_combat_origin_tamper`），只是配置，未运行。长期 CryENGINE v3.1.2 Build 1742 parity 继续 active。

## 2026-12-12 实测：projectile 发射起点由服务端结算

`CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001` 是独立追加条目，不回溯升级 `CRY-NETWORK-HITSCAN-SERVER-ORIGIN-001`、`CRY-NETWORK-REMOTE-INPUT-FIRE-001` 或任何 projectile 生产条目。

### 参考源码与 Break 边界

行号用 `iconv -f cp1252` 读取参考源码后核实。

- `WeaponClientServer.cpp:134-164`（`RequestShoot`）：`:143,151` 按 `IsServerSpawn(pAmmoType) || forceExtended` 选择 RMI；`Single.cpp:1632` 传 `forceExtended=false`。`WeaponSystem.cpp:124` 把 Bullet 注册为 `CBullet`，`Bullet.xml` 没有 `serverspawn`，所以普通子弹走 `SvRequestShoot`。
- `WeaponClientServer.cpp:418-467`（`SvRequestShoot`）：服务端检查开火者存活后调用 `NetShoot(params.hit, params.predictionHandle)`（`:463`）。
- `Single.cpp:2773-2780`（`NetShoot`）：起点为 `NetGetFiringPos(hit)`，方向为 `ApplySpread(NetGetFiringDir(hit, pos))`，随后调用 `NetShootEx`。`Single.cpp:2783-2818`（`NetShootEx`）`SpawnAmmo` 后 `pAmmo->Launch(pos, dir, vel, m_speed_scale)`（`:2818`），子弹按速度飞行，不在 hit 处截断。
- `Single.cpp:2058-2105`：`NetGetFiringPos` 取服务端角色的 `weaponPosition` 或武器 helper；`NetGetFiringDir` 为 `(probableHit - firingPos).normalized()`。
- `WeaponSystem.cpp:409-416`（`IsServerSpawn`）：返回 `pAmmoParams->serverSpawn != 0`，决定 `RequestShoot` 走 `SvRequestShoot` 还是 `SvRequestShootEx`。
- `Single.cpp:2020-2055`（`GetFiringVelocity`）与 `Projectile.cpp:625-653`（`Launch`）：继承速度为 `sv.v * max(0, dot(v̂, dir))`，`Launch` 把它作为 `velocity` 参数使用。
- Break 对齐的范围：弹丸从服务端起点、朝客户端声称命中点发射，飞行不截断；继承速度不在对齐范围内。Break 的起点是固定 0.25 眼高，不是 `weaponPosition`/helper/动画枪口；不实现散布（`ApplySpread`）、准星辅助或回溯起点。Cry 的 serverSpawn 弹药（Rocket、ExplosiveGrenade 等）经 `SvRequestShootEx` 沿用客户端 pos/dir/vel，Break 目前没有对应弹药类型，因此也没有这条分支。没有动态 Cry 差分。

### 实际实现

- `19d22cda`：`break_combat_session.c` 提取文件内 `resolve_server_aim()`，hitscan 与 projectile 共用。projectile 分支仅在 `shooter_origin != NULL` 时调用它，调用位置在 `find_pending_free`、继承速度回调和 `break_kernel_projectile_fire` 之前。失败时 `rejected++`，不占 pending、不扣弹、不发事件、不标记 replay。成功时把本地 request 的 origin/direction 替换为服务端值，于是 launch、`pending->request` 和 BRPJ SPAWN 使用同一组服务端发射参数。声称点距离被丢弃，飞行距离只由速度和寿命决定。未注册回调时代码路径与之前一致。
- core_app 在上一切片已注册 `runtime_shooter_origin`，本切片没有新增接线。
- `f3ae4e21`：独立客户端 `test_core_app_net_client` 不再要求 SPAWN 与客户端请求逐位相等，改为服务端规则校验：SPAWN 位置与发送后某帧快照的 User 眼位相距 ≤ 0.01，方向为单位向量且与“匹配眼位→声称点”的点积 ≥ 1−1e-4。RETIRE 时仍未通过校验即记为协议错误。

### 实际验证

- Session unit：`test_break_combat_session` **46/46**。覆盖弹丸从服务端起点射向声称点（回调调用一次，SPAWN 与射线起点为服务端值）、四种拒绝（回调失败、NaN、声称点与起点重合、方向退化）无副作用且同 sequence 可重投、未注册回调时 SPAWN 与客户端值逐位相等、`projectile_completion_uses_server_launch_origin`（drop 2/m，服务端起点使衰减为 10，health 90；若用客户端起点应为 98，射线长度 5，不在声称点 0.5 截断）。`pending->request` 的 origin/direction 当前没有读取者，该用例证明的是发射起点。`projectile_direction_points_from_server_origin_to_claimed_hit` 用不共线几何固定方向来源：server_origin=(1,0,0)、客户端 origin=(0,0,4)、direction=(0,0,1)、max=100，声称点 (0,0,104)；断言 SPAWN 位置为 (1,0,0)，方向与 normalize(声称点−服务端起点) 点积 ≥ 1−1e-6、`|direction.x|` > 1e-3（实际约 −0.0096）、与客户端方向点积 < 1−1e-5。
- 两进程 Linux loopback：`test_core_app_network_combat_projectile_origin_tamper` 由测试客户端连接真实 core_app 服务端（`--combat-projectile`）。客户端把 origin 放在 Chaser 前 1 m、`max_distance=2`。服务端 SPAWN 位于 `0,0.25,2.72`，即第 32 帧 User 眼位（误差 0），距篡改起点 2.906，方向与“眼位→声称点”点积 1；随后一次延迟命中 health 93，RETIRE IMPACT 通过校验。Task 2 中连续 5 次数值相同。
- 定向变异，每项都记录 SHA-256，并用精确反向替换恢复到 before 散列后 GREEN，日志在未提交的 `build-baseline/projectile-origin/task3-mutation-*.log`：
  - 删除弹丸替换（始终用客户端起点）：Session 3 例 RED，tamper 3 项检查 RED。
  - 回调失败时退回客户端起点：拒绝用例 RED。
  - 只替换 hitscan（弹丸分支不调用 helper）：Session 3 例 RED，tamper 3 项检查 RED。
  - 三项中诚实模式 `test_core_app_network_combat_projectile` 都保持 PASS，因为诚实客户端的起点本来就接近服务端眼位，诚实模式无法区分起点来源，这一区分只由 tamper 承担。
  - `pending->request` 保存客户端副本：实际运行 Session 与 9 项 projectile 两进程测试全部 PASS，记为不可观测。
  - 终审修复波第四项“服务端起点 + 客户端方向”（`request.origin = server_origin` 保留，`direction` 取 `normalize(request.direction)`）：Session 46 例中仅 `projectile_direction_points_from_server_origin_to_claimed_hit` RED（45 通过 / 1 失败，其余 projectile 用例共线而无法区分）；`test_core_app_network_combat_projectile` 与 `_origin_tamper` 也 RED（SPAWN 方向对 claimed 点积 0.999457 < 1−1e-4，`protocol_errors=1`）。变异前、变异后、恢复后 SHA-256 分别为 `c1708d6d…`、`38060c3d…`、`c1708d6d…`，反向 Edit 精确恢复后 46/46 GREEN；日志在未提交的 `build-baseline/projectile-origin/final-f3-*.log`。
- 覆盖限制：
  - 生产 fire-only 与 `core_app --connect` remote fire 路径只按 id/level 识别 SPAWN，不检查起点；它们对本改动的证据只是既有数值断言不变（命中、伤害、死亡计数）。
  - 独立客户端按“一次一发”配对：SPAWN 与最后发送的请求配对。校验要求发射帧的 CSNP 先于 RETIRE 到达客户端；服务端在 reactor 事件队列非空时暂缓发送 snapshot（`core_app_net_transport.c:3564`），8 槽 outbox 溢出时丢帧（`core_app_network.c:398`），两种情况都会让 RETIRE 时的校验失败而误报。该校验同时覆盖 `combat_projectile`、`_drop`、`_lifecycle`（每次 16–21 发）。core_app 每 tick 先 advance 后 pump，命中最早在下一 tick，不存在同帧发射并命中。

### 未交付与 PENDING

不交付射程上限（`max_distance` 仍来自客户端并决定声称点）、散布、准星辅助、`weaponPosition`/helper/动画枪口、回溯起点、serverSpawn 弹药类型及其客户端发射参数语义、预测/回滚或通用多人身份。继承速度未按开火方向点积缩放：Cry `CSingle::GetFiringVelocity`（`Single.cpp:2020-2055`，点积在 `:2041-2048`）返回 `sv.v * max(0, dot(v̂, dir))`，并经 `NetGetFiringVelocity`（`:2109-2111`）供 `NetShoot`（`:2777`）传入 `Launch`（`Projectile.cpp:625-653`）；Break 把射手完整位置差速度作为继承速度（`engine/apps/core_app/core_app_combat.c:705-714`），不按方向缩放也不丢弃反向分量。（2026-12-12 后续已修复，见 `CRY-NETWORK-PROJECTILE-INHERITED-VELOCITY-001`。）Task 4 fresh 门禁已在代码 HEAD `34b91b38` 实测（规格 §9）：未过滤 **675 = 671 PASS + 4 SKIP + 0 FAIL（385.10 秒）**，SKIP 不计 PASS；fuzz **36/36（6.74 秒）**；ASan+UBSan/LSan **37/37（63.48 秒）**，0 诊断；ASan 重复 projectile_origin_tamper 10/10（每次 SPAWN 匹配第 32 帧眼位、误差 0、距篡改起点 2.90581）、origin_tamper 10/10、`combat_projectile`/`_drop`/`_lifecycle` 各 5/5；TSan 直接 **157/157**、canonical fire 7/7；普通树 projectile_origin_tamper 0/20 失败；两种 no-tests、仓库合同 6/6 通过。既有测试稳定性问题：`test_core_app_network_remote_projectile_production_lethal` 门禁内 1/10 失败；该测试在本切片基线 `576b8392` 上 8/120 失败、HEAD 上 3/190 失败。失败时第 16 发（Chaser 死后）RETIRE 为 BLOCKED 而非 IMPACT（服务端 `projectile_impacts=15 projectile_blocked=1`），测试只等待 IMPACT；变量为第 16 发的发射 tick（受墙钟影响），几何遮挡原因是未证实假设。本切片未修改该测试，列为下一切片待修复。首轮交付已将 `origin/cryengine-behavior-parity` 从 `576b839200a8df83eda17a9066988a53b456755f` 普通 fast-forward 到验证提交 `7a80023bf262f56e8e41f0ad01a1a7b833fdceee`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。验证提交精确 HEAD 三项合同 **3/3 PASS（179.01 秒）**。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。生产 full-process Lua/core_app TSan **NOT RUN**。macOS Snowflake 选择由 50 增至 **51**（新增 `test_core_app_network_combat_projectile_origin_tamper`），只是配置，未运行。长期 CryENGINE v3.1.2 Build 1742 parity 继续 active。

## 2026-12-12 实测：死亡 Chaser 停止 AI 更新

`CRY-AI-DEAD-AGENT-001` 是独立追加条目。它修复 `CRY-NETWORK-PROJECTILE-PRODUCTION-LETHAL-001` 的偶发失败，但不回溯升级该条目或任何 combat/projectile 条目。

### 根因

修复前 `app_tick_chaser`（`engine/apps/core_app/core_app.c`）不看 Actor 生命，Chaser 死后仍每 tick 感知、寻路和移动。lethal 测试的第 16 发在死亡收敛之后才发送，发射 tick 取决于墙钟。临时诊断（已移除）记录了服务端每发子弹在当前 tick 的射线：前 15 发和通过运行的第 16 发都在第一个 tick 命中 Chaser（body 3）；两次失败运行的第 16 发在 tick 314/316 发射，此时 Chaser 已移到 x≈0.67，而弹丸在 Chaser 原 x 坐标附近飞行，横向偏差约 0.52 m，大于胶囊半径 0.4 m，于是弹丸在约 0.74 m 处撞上动态墙（body 4，中心 (2.5,1,1.5)、半尺寸 (1.5,1,0.5)），RETIRE 为 BLOCKED。在第 15 发后人为加 5–20 ms 客户端延迟可把失败率推到 4/5，证实变量就是发射时机。

### 参考源码与 Break 边界

行号用 `iconv -f cp1252` 读取后核实。

- 脚本 `BasicActor.lua:1713,1827`（参考包 `Code/` 同级脚本目录下的 `Scripts/Entities/actor/`）：`BasicActor:Kill` 最后触发 `AIEVENT_AGENTDIED`。
- `CryEngine/CryAISystem/Puppet.cpp:1521-1550`：`CPuppet` 处理 `AIEVENT_AGENTDIED` 时 `m_bEnabled = false`、`NotifyEnableState`、`CancelAnyPathsFor`、清空信号、登记尸体，并 `Reset(AIOBJRESET_SHUTDOWN)`。
- `CryEngine/CryAISystem/CAISystem.cpp:3118-3132,3192`：完整更新只遍历 enabled puppet 集合并调用 `Update(AIUPDATE_FULL)`；`CAISystemUpdate.cpp:692-699` 的 dry update 对 disabled puppet 只调用 `UpdateDisabled`。
- Break 只对齐“死亡 agent 不再感知、规划、移动”。不实现尸体登记、组/编队/信号清理、`AIEVENT_DISABLE`、布娃娃，也不实现 REVIVE 后重新启用（core_app 当前没有生产 REVIVE）。没有动态 Cry 差分。

### 实际实现

- `app_tick_chaser` 先用 `break_kernel_combat_health` 读取 Chaser 生命，读取失败返回 `BREAK_RUNTIME_STALE`；生命 ≤ 0 时只写本 tick 的 `event=sim` 行（位置不变）后返回。trace 格式抽成 `app_trace_chaser`，活着时输出与之前逐字节相同。动态墙由 User 进入视线区触发，属于关卡逻辑，抽成 `app_add_sight_wall` 并在死亡分支也调用，所以 Chaser 先死也不会让墙缺失；活着时调用位置与之前相同。
- 离线运行不开 combat，Chaser 永不死亡，所以离线 trace 不变；lifecycle、checkpoint 等离线合同不受影响。
- `engine/tests/test_core_app_network.cmake` 新增 `expect_dead_chaser_trace`。原先 `combat`、`combat_projectile`、`combat_projectile_drop`、`combat_projectile_lifecycle` 四种模式要求 network 与离线 trace 完全相同；现在它们会击杀 Chaser，因此改为：generation-1 sim 的 tick 序列必须相同；找到 Chaser 位置第一次与离线不同的 tick（冻结 tick），此后每行都等于最后一个活着的位置；冻结 tick 之前的全部 trace 行必须与离线逐字节相同；冻结 tick 之后，去掉 generation-1 Chaser 的 sim 行、slot 1 generation-1 的皮肤 reload 完成行、generation-1 object 1 的 skinned `version`，以及 resource 完成行的 `request` 编号后，其余行必须相同。用真实 trace 的改动副本核对过：冻结前任意行变化、冻结后其它行变化（含 generation-2 slot 0 完成结果）、冻结后 Chaser 再移动都会被拒绝。

### 实际验证

- TDD：`dead_chaser_stops_chasing` 先跑活着的对照（tick 1 到 39 位置有变化），再跑受伤对照（第一次 combat bind 时造成 99 点伤害，未死亡，每 tick 位置与活着时相同），最后造成 100 点伤害；实现前在“死亡后位置不变”的断言 RED，实现后 `test_core_app_runtime` **97/97**。受伤对照在评审后加入：把条件改成“生命低于上限即冻结”时它实际 RED。
- 四个 combat loopback 在实现后、改合同前 RED（“changed the non-network trace”），改合同后 PASS；差异全部集中在死亡 tick 之后的 Chaser sim、皮肤 reload 和 skinned version。
- lethal：普通树修复前同一循环 2/300 失败，修复后 **0/200**（终版 `ff8f013d` 上 **0/1000**，另有一次 1/100 失败未能复现、现场被覆盖，原因未知），服务端 `projectile_impacts=16 projectile_blocked=0`；注入 5/10/20 ms 延迟各 **0/10**（修复前 4/5）。
- 未覆盖：在第 15 发后人为加入 ≥100 ms 忙等时，测试仍以另一种形态失败（`closed=0 protocol_errors=1`、服务端 16/16 IMPACT），诊断显示等待第 16 发 RETIRE 时 `client_recv` 返回 −1、`receive_failed=1`、`errno=0`，具体失败点（TLS 读或时钟探测应答）未查明。它只在人为阻塞测试客户端时出现，普通树 200 次运行未出现，本切片未处理。

## 2026-12-12 实测：projectile 继承速度按开火方向缩放

`CRY-NETWORK-PROJECTILE-INHERITED-VELOCITY-001` 是独立追加条目，关闭 `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001` 记下的继承速度缺口，不回溯升级其它条目。

### 参考源码与 Break 边界

- `Single.cpp:2020-2055`（`CSingle::GetFiringVelocity`）：没有 firing locator 时取射手物理体 `pe_status_dynamics.v`；`len2 > 0.01` 时返回 `v * max(0, dot(normalize(v), dir))`，否则返回零。
- `Single.cpp:2109-2111` 与 `:2773-2780`：服务端 `NetShoot` 先算方向，再经 `NetGetFiringVelocity(dir)` 取速度，传给 `Launch`（`Projectile.cpp:625-653`）。
- Break 对齐缩放规则与“方向先于速度结算”。射手速度仍由 core_app 提供，是相邻 tick 的 User 位置差除以固定步长，不是物理体速度；没有 `IWeaponFiringLocator`；|v| 超过约 1.8e19 时 `vec3_dot` 溢出、结果为零，与 Cry 不同；没有动态 Cry 差分。

### 实际实现

- `222fbfe2`：`break_combat_session.c` 新增文件内 `firing_velocity()`。projectile 分支取得回调速度后先检查 finite（非 finite 则 `rejected++`，不扣弹、不占 pending、不发事件），再按开火方向缩放。注册 `shooter_origin` 时方向是服务端起点指向声称点的方向，否则是客户端方向。发射、`pending` 与 BRPJ SPAWN 使用同一缩放结果。由于缩放后沿开火方向的速度分量不会为负，合成发射速度不再可能为零。
- 评审修复：独立客户端 `test_core_app_net_client` 的 `projectile_inherited_verify()` 对每个 SPAWN 由匹配帧与该 level 内最近的更早一帧 User 快照测出射手速度，按同一规则算出期望继承速度，要求与 SPAWN 值相差不超过测得速率的 0.1% 加 1e-5；该 level 没有更早帧时要求为零。帧间隔取 scenario 的 `fixed-dt-ns 16666667`。报告行 `projectile_inherited checked=N zero_checked=M`，`test_core_app_network.cmake` 的三个 projectile 模式要求 N、M 都 ≥ 1。

### 实际验证

- TDD：缩放用例和修改后的 SPAWN 用例先 RED（未缩放时 x 分量差 0.6），实现后通过。原“继承速度 (0,0,-10) 抵消弹速而被拒绝”的用例在新规则下不再成立，改为 NaN 回调值验证发射前拒绝；它原本覆盖的“kernel 发射失败”分支由新用例 `projectile_kernel_launch_failure_has_no_side_effects`（卸下武器后发射失败：不扣弹、无事件、无 SPAWN、同 sequence 重新装备后可再投）覆盖。新增 `projectile_inherited_velocity_uses_server_direction`（服务端起点 (10,0,0)、射手速度 (-3,0,0)，按服务端方向缩放）。`test_break_combat_session` **49/49**。
- 两进程 loopback：`combat_projectile`、`_drop`、`_lifecycle` 分别核对非零 3/3/5、零值 13/18/13 个继承速度并通过；实测射手速率 5.100002，隐含速率误差约 2e-7。`_origin_tamper` 与其它 projectile 测试保持通过。
- 定向变异（均恢复后 GREEN）：
  - 不缩放（方向参数换成射手速度自身）：SHA-256 `5b45d419…` → `42955a0e…`，Session 2 例 RED，三个 loopback RED。第一次直接赋值的尝试因 `-Werror=unused-function` 没编译成功，那次结果无效，未计入。
  - 按客户端方向缩放：`projectile_inherited_velocity_uses_server_direction` RED。
  - 继承速度恒为零：三个 loopback RED（`checked=0 zero_checked=0`）。
- 评审发现第一版的 N ≥ 1 断言被误插到 `world_reliable` 模式，导致该测试确定性失败；已移到三个 projectile 模式并实测。

## 2026-12-12 核实：服务端射程上限不是 Cry 行为

此前多处把“射程上限（`max_distance` 来自客户端）”列为与 Cry 的保留缺口。核对参考源码后，这一条不是 parity 缺口：

- `WeaponClientServer.cpp:418-467`（`SvRequestShoot`）只检查开火者存活，随后 `NetShoot(params.hit, ph)`，不检查声称命中点的距离；`:434-437` 的 4096 m 射线只用于向其他客户端广播命中实体的表现。
- `Single.cpp:2773-2780`（`NetShoot`）直接用 `params.hit` 求方向，也不限制距离。
- `Single.h:31` 的 `WEAPON_HIT_RANGE`（2000）只是客户端 `GetProbableHit`（`Single.cpp:1437`）的探测长度，服务端不复核。
- 子弹实际能飞多远由弹药速度和寿命决定（`Projectile.cpp:257-259,279-281` 的寿命计时器）。

Break 的 projectile 路径同样由速度和寿命决定射程，与此一致。hitscan 路径在声称点截断射线，这是 Break 自身的设计（Cry 普通子弹没有 hitscan 结算），声称距离没有服务端上限。若要加服务端上限，应作为 Break 的防作弊加固单独设计，不能记为 Cry parity。后文各条目“未交付”中的“射程上限”应按本节理解。

## 2026-12-12 实测：武器散布（CSingle spread）

`CRY-ACTION-WEAPON-SPREAD-001` 是独立追加条目。设计见 `docs/superpowers/specs/2026-12-12-combat-weapon-spread-design.md`。

### 参考源码与 Break 边界

- `Single.cpp:2115-2126`（`ApplySpread`）：方向转成 `CreateRotationVDir` 矩阵后取 XYZ 欧拉角，x、z 分别加 `(Random()-0.5)*DEG2RAD(spread)`，再取 `CreateRotationXYZ` 的第 1 列。`CryEngine/CryCommon/Cry_Matrix.h:405-415,487-506` 与 `CryEngine/CryCommon/Cry_Vector3.h:1502-1516` 给出精确公式。
- `Single.cpp:2606-2646`（`UpdateRecoil`）：散布减量使用 **recoil** 的 `decay`（spread 自己的 `decay` 只在调试显示中出现，`:355`），夹取用 `TArray.h:8` 的 `CLAMP` 宏。`:300-310` 每帧先更新再清除 fired，因此一发子弹用的是开火前的散布。
- `Single.cpp:2461-2506`（`GetSpread`）：`(speed + rotation + m_spread) * stance`。
- `Single.cpp:2773-2780`（`NetShoot`）：服务端方向先散布，再取继承速度。
- 原切片另有两处参考行为未建模：`Single.cpp:2691,2742-2743` 在 recoil 参数 `maxx`、`maxy` 都不大于 0 时每次更新末尾 `ResetRecoil()`，把散布钉在 min；这一分支已由 2026-12-16 的显式 recoil-max 切片补齐，见文末对应条目。参考的 `CSingle::Update` 只在 fire-mode 更新被要求期间运行（开火后 `RequireUpdate(eIUS_FireMode)`，`Single.cpp:2893`），Break 假定宿主每帧推进，这一限制仍未关闭。
- `SetRotationVDir` 中参考只把 `l` 存为 f64，平方和按 f32 计算；Break 用 f64 乘积求和，归一化用除法而非 `1/sqrt` 乘法，二者都是约 1 ulp 的差异。万向锁分支因 `m20` 恒为 0 实际不可达，与参考一致。
- 该原切片不实现 stance 倍率、角速度项、双持、zoom、`m_recoilMultiplier`（固定 1）、AI 持有者例外和视角后坐力；kernel stance/rotation 与其 Session/core_app 输入分别由后文后续切片交付，core_app 独立角速度仍未交付。随机数是 Session 种子的 splitmix64（取高 24 位映射到 [0,1]），不是参考 `Random()` 的引擎随机流，因此只对齐分布区间而非具体序列。

### 实际实现

- `e928161d`（kernel）：`BreakKernelWeaponDesc` 尾部新增 `spread_min`、`spread_max`、`spread_attack`、`spread_speed_m`、`recoil_decay`，全部有限且非负，`spread_attack > 0` 时要求 `recoil_decay > 0`。Actor 新增 `spread` 与 `fired`；`break_kernel_weapon_equip` 设为 min，`break_kernel_weapon_fire` 置 fired。新增 `break_kernel_weapon_spread_update`、`break_kernel_weapon_spread` 与纯函数 `break_kernel_apply_spread`。既有所有 `BreakKernelWeaponDesc` 位置初始化补齐 5 个 0。
- `a1099090`（Session）：`BreakCombatSessionConfig` 尾部新增 `spread_seed`。hitscan 在 `resolve_server_aim` 后、projectile 在取得可信射手速度后、继承速度缩放前施加散布；散布读取或旋转失败时 `rejected++`，不扣弹、不发事件。散布为 0 时不抽随机数。随机数在 kernel 发射之前抽取，因此之后被拒绝的请求（冷却、空弹匣、未装备、方向非法）也会消耗两个值；这不改变弹药、pending、replay 或事件，但重投同一 sequence 会得到不同散布，这与参考 `Random()` 先于 `NetShootEx` 调用一致。速度项只在 projectile 分支且注册了继承速度回调时使用射手速度，hitscan 或未注册回调时按 0。`spread_speed_m` 为 0 时不读取速度，所以速度分量溢出也不会让无散布武器被拒绝（评审发现的回归，已修复并加用例）。
- core_app 未配置散布参数，生产行为不变；散布推进需要宿主每帧调用 `break_kernel_weapon_spread_update`，core_app 本切片没有接线。

### 实际验证

- TDD：kernel 与 Session 新用例先因 API 不存在编译失败（RED），实现后 `test_break_kernel_weapons` **22/22**、`test_break_combat_session` **52/52**；kernel/combat/projectile/public_api/命名/编码相关 CTest **37/37**。
- `ApplySpread` 的五组期望值由 Python 双精度按参考公式（含 Z-up 映射）独立计算，C 实现逐分量误差 ≤2e-6。
- 零散布：hitscan 方向与引入散布前的代码逐位相同（同一输入下均为 `(0, 0, 0x1.fffffep-1)`，后者是 `(0,0,104)*(1/104)` 的 f32 结果）。
- 评审修复：`spread_speed_m` 为 0 时跳过速度项（否则 |v| 溢出为 inf、乘 0 得 NaN，会让原本接受的射击被拒绝）；新增“无散布武器 + 溢出速度仍返回 0”、“开火后卸下再装备不保留 fired”与 `zero_spread_shot_draws_no_random_numbers`（先零散布一发、再散布一发，第二发仍得到流的前两个值）。修复后 `test_break_kernel_weapons` **22/22**、`test_break_combat_session` **53/53**；“零散布也抽随机数”与“总是计算速度项”两项变异分别使对应用例 RED。
- 定向变异（均恢复后 GREEN）：kernel——`CLAMP` 改为先比较上限、衰减系数减半、Z-up 映射符号取反、fire 不置 fired，各 1 例 RED；Session——hitscan 不施加散布、projectile 先取继承速度再散布、速度项置零，各 1 例 RED。
- 未覆盖：真实 core_app 两进程回路没有散布证据（core_app 未启用）；TSan/ASan 未针对本改动运行。

### 后续：core_app 启用散布（`--combat-weapon-spread`）

- `--combat-weapon-spread` 让 core_app 的 combat 武器使用参考武器脚本 `SCAR.xml:179-206`（参考包 `Code/` 同级脚本目录下的 `Scripts/Entities/Items/XML/Weapons/`）的参数：spread min 1.5、max 3.0、attack 0.8、speed_m 1.5，recoil decay 1.25（参考用 recoil decay 衰减散布）。`core_app_combat_tick` 在 Session pump 后每 tick 以固定步长推进 User 的散布，对应参考每帧 `UpdateRecoil`；`--combat-weapon-spread-seed N` 设置 Session 随机流种子。默认关闭。
- 真实两进程 `test_core_app_network_combat_spread`：测试客户端在第 25 帧后两次把 BRCF 瞄准 Chaser 中心，服务端以自己的眼位和散布方向结算。客户端从 SHOT 的命中点与距离反推服务端眼位（误差 ≤0.01），计算命中方向与“眼位→声称点”的夹角：第一发 1.0468°（种子 710 的偏移 rx=-0.49107、rz=0.49586 在 1.5° 下的理论值为 1.04679°），第二发例如 1.1376°（评审 8 次中 1 次为 1.1271°，因其衰减依赖服务端开火 tick），都不超过参考上界（各欧拉角偏移至多散布的一半：1.0605°、1.6262°）。第二发的散布已包含第一发的 attack，但其衰减后的精确值依赖服务端开火 tick，测试只检查上界。
- 变异：去掉 SCAR 参数时 loopback RED；去掉每 tick 推进时 component 用例 RED；均恢复后 GREEN。
- Chaser 的武器也带散布参数但从不推进；它不经 Session 开火，散布只在开火时读取，因此无影响（参考对 AI 持有者把散布置 0）。Session 只创建一次，换关卡不重新播种，随机流跨关卡连续。
- 未覆盖：projectile 路径与生产 remote fire 回路未开启散布；hitscan 速度项按 0（已由下文“hitscan 散布速度项”收窄）；core_app 没有 stance 或角速度输入。

### 后续：hitscan 散布速度项

- 参考 `CSingle::GetSpread`（`Single.cpp:2461-2506`）对每一发都加 `|v| * speed_m`，与射击类型无关。此前 Break hitscan 分支没有射手速度来源，速度项按 0。
- 实现：`BreakCombatSessionConfig` 尾部新增可选 `shooter_velocity`/`shooter_velocity_user`。hitscan 分支在散布前调用它，回调失败或结果非 finite 时 `rejected++`，不扣弹、不发事件；未注册时速度为 0，与之前一致。core_app 在启用散布时每个 combat tick 都测量 User 速度（此前只在 projectile 模式测量），并注册该回调；新增只读 `core_app_combat_user_velocity()`。
- 验证：Session 新用例 `hitscan_spread_speed_term_uses_trusted_shooter_velocity`（速度 (3,0,4)、speed_m 0.5，散布 1+2.5；回调失败与 NaN 各拒绝一次且不扣弹，之后同 sequence 可重投），`test_break_combat_session` **54/54**；core_app component 新用例 `runtime_hitscan_spread_uses_measured_user_velocity`，`test_core_app_combat` **26/26**。真实两进程 `test_core_app_network_combat_spread` 改用种子 394：客户端从匹配快照与前一帧测得 User 速度 5.1 m/s，首发偏离 1.14722°，含速度项的期望值 1.14705°（`acos(cos ax·cos az)`，俯仰为 0 时精确，俯仰 10° 内误差 ≤0.002°、12° 时约 0.003°）；不含速度项时约 0.188°。连续 3 次数值相同。
- 变异：core_app 不注册 hitscan 速度回调时 loopback 实测首发 0.1877°，`combat_spread_first_shot_matches_seed_and_speed` RED；Session 散布不传速度时新单元用例 RED；均恢复后 GREEN。

### 后续：projectile 散布的真实回路

- `test_core_app_network_combat_projectile_spread`：服务端 `--combat --combat-projectile --combat-weapon-spread --combat-weapon-spread-seed=394`，独立测试客户端发一发瞄准 Chaser 中心的 projectile BRCF。客户端的 SPAWN 校验在散布模式下把方向容差放宽到 7°（本场景理论最大偏角 6.47°）（其余仍要求起点为服务端眼位、继承速度按 `v·max(0, dot(v̂, dir))` 沿 SPAWN 方向与测得速度一致），再单独计算 SPAWN 方向与“服务端眼位→声称点”的夹角：实测 1.14705°，与由测得 User 速度 5.1 m/s 和种子前两个偏移算出的期望值 1.14705° 一致（容差 0.02°），连续 3 次相同；弹丸随后命中，health 93。
- 变异：projectile 分支不施加散布时偏角为 0，用例 RED；先取继承速度再散布时继承速度与 SPAWN 方向不一致，SPAWN 校验失败、RETIRE 记协议错误，用例 RED；均恢复后 GREEN。
- CI Snowflake 选择由 52 增至 53，只是配置。生产 remote fire 回路仍未开启散布。

### 后续：散布作用于服务端方向的真实回路

- `test_core_app_network_combat_projectile_spread_tamper`：与上一场景相同的服务端参数，但客户端把 BRCF 起点沿水平垂直方向侧移 2 m，并把方向重新指向同一个声称点（Chaser 中心），因此客户端方向与“服务端眼位→声称点”方向相差 20.0959°。服务端 SPAWN 方向偏离服务端线 1.14722°，与由测得 User 速度 5.1 m/s 和种子 394 前两个偏移算出的期望值 1.14705° 一致（容差 0.02°）；偏离客户端方向 19.7495°。弹丸命中，health 93。
- 变异：把散布施加在客户端方向上时，SPAWN 方向偏离客户端方向 1.14688°、偏离服务端线 45.25°，SPAWN 校验失败、RETIRE 记协议错误，用例 RED；恢复后 GREEN。另一次变异先在客户端方向上做散布旋转，再把得到的偏移向量加到服务端方向上，结果仍通过：偏离服务端线 1.14107°，与期望值相差 0.006°，在 0.02° 容差之内。原因是同一组欧拉角偏移在两个相近方向上产生的偏转量几乎相同。所以本场景能区分“以客户端方向为基准旋转”，不能区分这种把偏移平移到服务端方向的等效实现；后者给出的结果近似等于在服务端方向施加散布，不视为缺口。
- CI Snowflake 选择由 53 增至 54，只是配置。

### 后续：生产 remote fire 回路的散布

- `test_core_app_network_remote_input_fire_spread`：生产 core_app 服务端（`--combat --combat-projectile --combat-weapon-spread --combat-weapon-spread-seed=394`）与正式 `core_app --connect --scenario --input-bindings` 客户端两进程，客户端第 120 帧按下鼠标左键，由 ActionMap 产生一次开火意图并发出 BRCF。不启动独立测试客户端。
- 为了在生产客户端一侧拿到几何，`core_app_remote.c` 的 `network_client_fire phase=send` 行尾追加 BRCF 的 origin、direction、max_distance，并为每个 SPAWN 追加一行 `network_client_projectile_geometry`（起点、方向、继承速度）。只增加 trace，不改变收发行为。
- 校验脚本 `engine/tests/test_core_app_remote_fire_spread.py`：在服务端 trace 中找到与 SPAWN 起点重合的唯一 User 眼位 tick，用该 tick 与前一 tick 的位置差得到 User 速度 5.1 m/s；实测 SPAWN 偏离“服务端眼位→声称点” 1.14715°，期望 1.14716°（容差 0.02°）；继承速度与 `v·max(0, dot(v̂, dir))` 的误差为 0（本场景 User 速度与开火方向夹角大于 90°，结果为零向量）。服务端开火 tick 依赖墙钟，所以起点与速度每次从 trace 读取，不写死。
- 变异：projectile 分支不施加散布时偏差为 0，用例 RED；按 SHA-256 恢复后 GREEN。
- 该场景的继承速度恒为零，非零继承速度只由独立测试客户端的 projectile 回路覆盖。CI Snowflake 选择由 54 增至 55（合同先改实际 RED），只是配置。

### 后续：散布空中倍率

- 参考 `CSingle::GetSpread`（`Single.cpp:2461-2506`）：射手 `inAir >= 0.05` 且不在载具上时，`(speedSpread + rotationSpread + m_spread) * spread_jump_m`；`SSpreadParams` 默认 `spread_jump_m = 1.5`（`Single.h:309`），参考武器脚本 `SCAR.xml:199-206`（参考包 `Code/` 同级脚本目录下的 `Scripts/Entities/Items/XML/Weapons/`）没有覆盖它。`CPlayer::UpdateStats`（`Player.cpp:2633,2684`）离地时 `inAir += frameTime`，着地时清零。
- 实现：`BreakKernelWeaponDesc` 尾部新增 `spread_jump_m`（0 表示不缩放，负值或非 finite 定义失败）；新增 `break_kernel_weapon_spread_in_air(kernel, entity, v, in_air_seconds, out)`，在原散布上按 `in_air_seconds >= 0.05` 乘倍率。`BreakCombatSessionConfig` 尾部新增可选 `shooter_in_air` 回调，hitscan 与 projectile 两条路径在散布前调用；回调失败、非 finite 或负值时拒绝，不扣弹、不抽随机数。core_app 的 `CoreAppSimulation` 按参考规则累计 User 离地时间，经 `CoreAppCombatBinding.user_in_air` 传给 combat runtime，启用散布时注册回调，武器 `spread_jump_m` 取 1.5。
- 验证：kernel `weapon_spread_in_air_scales_by_jump_multiplier`（0.049 s 不缩放、0.05 s 缩放、倍率 0 不缩放、非法输入不写输出），`test_break_kernel_weapons` **23/23**；Session `spread_in_air_scales_hitscan_and_projectile`（两条路径各一发，失败与 NaN 各拒绝一次且不消耗随机流），**55/55**；core_app component `runtime_spread_uses_bound_user_in_air_time` **27/27**；runtime `simulation_user_in_air_accumulates_and_resets_on_landing` **98/98**。真实两进程 `test_core_app_network_remote_input_fire_spread_jump`：服务端 User 在开火前起跳，SPAWN 帧及之前 3 帧离地，3 次实测偏差 1.71836°/1.73071°/1.71837°，期望 1.72072°/1.73296°/1.72072°（含倍率 1.5，误差约 0.0024°，容差 0.02°）；地面场景 `_spread` 仍为 1.14715°。
- 变异：Session 忽略离地时间时新单元用例 RED；core_app 回调恒返回 0 时真实回路偏差 1.21689°、期望 1.82738°，RED；均按 SHA-256 恢复后 GREEN。第一次 core_app 变异（不注册回调）因 `-Werror=unused-function` 未编译成功，结果无效，未计入。
- 差异：空中时 Break 的垂直速度来自相邻 tick 位置差，起跳瞬间与参考物理体速度不同，校验脚本按 trace 位置差计算，所以误差约 0.0024°；该时点 Break 没有载具内射击、零重力、蹲伏/卧倒姿态与角速度项（`rotation_m`）；载具座位状态及后续乘员的权威弹丸自遮挡修复见 2026-12-16 条目，其余输入边界不因该修复而改变。CI Snowflake 选择由 55 增至 56（合同先改实际 RED）。

## 2026-12-13 实测：参考径向占用避障（库级）

`CRY-AI-RADIAL-OCCUPANCY-001` 是独立追加条目。参考 `CPuppet::NavigateAroundObjects`（`Puppet.cpp:2614-2850`）用 `CAIRadialOccypancy`（`AIRadialOcclusion.cpp:159-388`）做局部避障，不是 RVO。Break 在 `break_ai` 中逐行移植了占用图（reset、圆/线段/方向登记、区间合并、最近未占方向与 bias），证据为 **source-derived + unit + 与参考代码 Python 转写的 400 组随机对比**（区间数与 bias 全同，最大差 5.1e-6）。四项定向变异 RED 后恢复。邻居收集、更新周期、载具外扩、半径缩放、减速与 core_app 接入均未交付；无动态 Cry 差分。详见 `docs/design/ai_dynamic.md` 2026-12-13 补充。arm64 lane 选择 261→262 项，只是配置。

### 后续：占用图转向步骤

`break_steer_occupancy_step` 移植 `NavigateAroundObjects` 地面 puppet 分支的占用图使用部分（自身半径随 `m_steeringAdjustTime` 缩放、邻居圆与速度预测圆、bias 记忆、减速与调整时间）。证据为 **source-derived + unit**：`test_break_steer_occupancy` 15/15，期望值按参考公式手算；六项定向变异 RED 后恢复。邻居收集、载具、路径前移和 core_app 接入未交付；无动态 Cry 差分。

### 后续：转向邻居收集

`break_steer_occupancy_gather` 移植 `NavigateAroundObjects` 的邻居收集周期（0.5 s 或刚启用）、圆柱半径 `min(2.5, 到终点距离)`、2.5 m 高度、跳过自身与 10 个上限。证据为 **source-derived + unit**（17/17，四项变异 RED 后恢复）。圆柱与实体几何的物理求交改为“竖直范围重叠 + XZ 距离 ≤ 半径和”的近似，敌我/体型过滤由调用方负责；core_app 未接入；无动态 Cry 差分。

### 后续：载具矩形障碍

`break_steer_occupancy_step` 支持载具邻居：按 `GetFloorRectangleFromOrientedBox` 求地面矩形，按速度 1/4 外扩并加自身半径，0.1 容差内登记半平面、否则登记四边。证据为 **source-derived + unit**（21/21，三项变异 RED 后恢复，v 轴取反为等价变异）。core_app 未接入；无动态 Cry 差分。

### 后续：绕行判定表

`break_steer_nav_interaction` 移植 `GetNavInteraction`/`GetObjectType` 的判定表。证据为 **source-derived + unit**（22/22，三项变异 RED 后恢复）。实体 active/enabled 判断（`NavigateAroundObjectsBasicCheck`）与敌对关系的来源仍由调用方提供；core_app 未接入；无动态 Cry 差分。

### 后续：core_app Chaser 接入

`core_app --ai-occupancy-steering` 让 Chaser 用占用图绕开 User。证据为 **source-derived + unit + core_app runtime + 真实 CLI**：默认最近距离 0.1995 m，开启后 0.400009 m（与参考的 `m_steeringAdjustTime` 半径收缩一致）；三项变异 RED 后恢复。默认关闭；只有 User 一个邻居；无动态 Cry 差分。

## 2026-12-13 实测：XML 开头 UTF-8 BOM

`CRY-SYSTEM-XML-BOM-001`：参考 XML 读取经 Expat，接受开头 UTF-8 BOM；Break 修复前拒绝，导致参考 `LevelNames.xml` 与 Sandbox `manifest.xml` 解析失败。现在跳过开头一个 BOM。证据为 **source-derived + unit + 参考 XML 语料解析**（56 个文件中 OK 由 46 增至 48）；`test_break_xml` 新用例先 RED，两项变异（不跳过、跳过多个）RED 后恢复。仍有 6 个因节点硬上限 OVERLOAD、2 个工具文件因数值实体 INVALID，见 `system_extensions.md` 2026-12-13 补充。

### 后续：XML 数值字符引用

`CRY-SYSTEM-XML-CHARREF-001`：参考 Expat 解码 `&#N;`/`&#xH;`；Break 现在同样解码并按 XML 字符闭包校验。证据为 **source-derived + unit + 参考 XML 语料**（OK 48→50，剩余 6 个仅为节点硬上限）。四项变异 RED 后恢复。序列化写原字节、不重建引用，见 `system_extensions.md`。

### 后续：XML 硬上限

参考 XML 资源最多 22322 节点、3112 属性；Break 硬上限放宽到 32768/8192 后，参考包 56 个 XML 全部可解析（BOM、数值字符引用与上限三项合计由 46 增至 56）。证据为 **unit + 参考 XML 语料**；场景侧车实体上限保持 682。

### 后续：散布的角速度与姿态倍率（kernel）

参考 `CSingle::GetSpread`（`Single.cpp:2461-2506`）完整公式为 `(|v|*speed_m + clamp(|w|*rotation_m, 0, 3) + m_spread) * stanceScale`；`inAir = inAir >= 0.05 && !GetLinkedVehicle()`；stanceScale 依次取：蹲伏且不在空中 `spread_crouch_m`、卧倒且不在空中 `spread_prone_m`、在空中且非零重力 `spread_jump_m`、零重力 `spread_zeroG_m`，否则 1。默认值见 `Single.h:300-310`（rotation 0.35、crouch 0.85、prone 0.75、jump 1.5、zeroG 1.0）。

实现：`BreakKernelWeaponDesc` 尾部新增 `spread_rotation_m/crouch_m/prone_m/zero_g_m`（0 表示该项不生效或不缩放，负值/非 finite 定义失败）；新增 `BreakKernelStance`、`BreakKernelSpreadInput` 与 `break_kernel_weapon_spread_full`，`break_kernel_weapon_spread_in_air` 改为它的包装（行为不变）。证据为 **source-derived + unit**：`weapon_spread_full_matches_reference_get_spread`（站立 9.7、角速度项钳到 3、蹲伏 ×0.85、卧倒 ×0.75、空中蹲伏用 jump、载具内取消空中、零重力在地面和空中都用 zeroG、零重力下蹲伏优先、包装与完整形式一致、非法输入不写输出）先编译失败 RED，`test_break_kernel_weapons` 24/24；四项变异（不钳制、忽略载具、空中仍用蹲伏、空中忽略零重力）RED 后恢复。相关 43 项 CTest（含散布真实回路）通过，新字段默认 0 不改变既有行为。

该时点 Session 仍只传速度与离地时间，core_app 没有姿态、角速度、载具射击和零重力输入；后续已接入完整散布状态和载具座位，乘员权威弹丸见 2026-12-16 条目。参考 AI 持有者不使用这些修正（`GetSpread` 对非 player AI 直接返回 `m_spread`），Break 的 Chaser 不经 Session 开火，不受影响。

### 后续：Session 接入完整散布输入

`BreakCombatSessionConfig` 尾部新增可选 `shooter_spread_state` 回调，返回可信的 `BreakCombatSpreadState`（角速度、姿态、是否在载具内、是否零重力）。Session 的散布改用 `break_kernel_weapon_spread_full`，hitscan 与 projectile 共用；回调失败或姿态非法时拒绝，不扣弹、不抽随机数；未注册时为站立、无角速度、步行、正常重力，与之前逐位相同。证据为 **unit**：`spread_state_callback_feeds_rotation_and_stance`（蹲伏 + |w|=2、rotation_m 0.5 得 (1+1)×0.85；失败与非法姿态各拒绝一次；之后站立一发取随机流第二对）先编译失败 RED，`test_break_combat_session` 56/56；三项变异（丢姿态、丢角速度、忽略回调失败）RED 后恢复；相关 41 项 CTest 通过。core_app 没有这些输入，未注册回调。

### 后续：core_app 接入载具座位

core_app 启用散布时注册 `shooter_spread_state`：`CoreAppCombatBinding.user_in_vehicle` 取 `level->vehicle.occupied`，User 坐在载具里时散布不按空中计（参考 `inAir` 要求没有 linked vehicle）。core_app 没有姿态、角速度与零重力，这三项固定为站立、0、否。证据为 **unit + component**：`runtime_spread_state_reports_bound_vehicle_seat`（在空 0.25 s 但在载具中散布为 1.5 而非 2.25）先编译失败 RED，`test_core_app_combat` 28/28；两项变异（恒报不在载具、同 level 重绑不更新）RED 后恢复；相关 41 项 CTest 通过。该组件切片的真实两进程回路中 User 不上载具，没有覆盖载具内开火；2026-12-16 的永久生产回路已补该验收并修复其自遮挡。

## 2026-12-13 核实：插件加载不是 parity 缺口

参考 `CSystem::LoadDynamiclibrary`（`SystemInit.cpp:366-395`）直接 `LoadLibrary`，既不验签也不验哈希。Break 的 SHA-256 白名单加载比参考严格，属于有意的安全边界（与 `CHECK_OWNER_REQUEST` 一节同理），不为对齐参考而放宽。详见 `system_extensions.md` 2026-12-13 补充。

## 2026-12-13 核实：CryInput 平台范围

参考 PC 版 CryInput 只有 Windows（DirectInput + XInput）和 Linux（SDL 键鼠，无手柄）两条后端（`CryInput.cpp:36-56`），另有 PS3/Xenon 主机后端。Break 的 Linux/Windows 范围与参考 PC 版相同，Linux 手柄和触摸超出参考；不是 parity 缺口。详见 `input_extended.md` 2026-12-13 补充。

## 2026-12-13 实测：扩展物理模块的跨架构逐位一致

原表“跨平台浮点逐位一致没有完全保证”：此前只有 `test_physics_replay` 的三组刚体/旋转/铰链场景有跨架构 golden。新增 `test_physics_extended_golden`，为布料（4×4）、绳索（8 段）、软体（12 点，带体积刚度）、破坏（两次冲击后 64 块）、载具（油门 1、转向 0.3）和角色控制器（带跳跃与台阶）各跑 180 步，固定 `physics_state_hash` 或位置的位模式。

测量：x86-64 上 GCC 16 与 Clang（-O2）结果相同；Ubuntu 24.04 容器中 arm64 GCC 13 交叉编译、QEMU 运行，-O0 与 -O2 都与 x86-64 相同，测试 6/6 通过。反证：arm64 上改用 `-ffp-contract=fast`（允许 FMA 融合）时 6 例全部失败，说明这些哈希对 FMA 等末位差异敏感，项目统一的 `-ffp-contract=off` 是一致性的必要条件。这是本机与 QEMU 的证据；远端 arm64 lane（已加入选择，264 项）仍 NOT RUN，实体 arm64 硬件、MSVC/Windows 与 macOS 的逐位一致性也未测。该测试先测量后写入，初次即绿；有效性由上述 FMA 反证支撑。

### 后续：Windows 跨平台尝试（NOT RUN）

在 Fedora 42 MinGW 容器中，`x86_64-w64-mingw32-gcc` 14.2（-O2、`-ffp-contract=off`）成功编译 `test_physics_extended_golden` 与 `test_physics_replay`（分别 215543 与 199057 字节）。用容器内安装的 wine 10.20 运行时，无显示环境下 `wineboot --init` 300 秒超时（rc 124），测试进程随后挂起，两次尝试都没有输出结果。因此 Windows（MinGW/wine、MSVC、实体机）的逐位一致仍为 **NOT RUN**，不从编译成功推断通过。CI 的 Windows MSVC/MinGW lane 会运行这些测试，但远端 Actions 至今为空。

## 2026-12-13 实测：服务端复活事件（Session）

`CRY-NETWORK-REVIVE-SESSION-001`：参考 `CGameRules::RevivePlayer`（`GameRules.cpp:849-899`）在服务端退出载具、停用架设武器、恢复满血（多人 100）、设置位置朝向、可选清空库存，然后 `NetReviveAt` 并以 `ClRevive` RMI 通知所有客户端；触发者是规则脚本（如 `InstantAction.Server:RequestRevive` 要求死亡超过 2.5 s，参考包 `Code/` 同级脚本目录下的 `Scripts/GameRules/InstantAction.lua:1084-1092`）。

Break 新增 `break_combat_session_revive(session, target)`：目标必须在实体映射中（否则 STALE，kernel 不变），kernel `break_kernel_combat_revive` 恢复满血并推进 combat transaction（活着返回 REJECTED），随后发出 REVIVE 事件（weapon 0、source 0、target 为目标 id、health 为满血、事件 id 继续递增）。客户端镜像早已能接收 REVIVE（`core_app_remote_combat.c`），此前只有 canonical 测试对端会发。证据为 **source-derived + unit**：`revive_restores_a_dead_target_and_emits_revive` 先编译失败 RED，`test_break_combat_session` 57/57；三项变异（target 置 0、transaction 置 0、跳过映射检查）RED 后恢复，第三项最初未被抓到，补了“kernel 中存在但映射中没有的死亡 Actor”用例后 RED。

未交付：core_app 没有复活规则（谁、何时触发，参考的 2.5 s 与重生点选择）、位置与朝向重置、库存清空、退出载具；生产服务端到生产客户端的 REVIVE 回路 NOT RUN。

### 后续：core_app 自动复活规则

`core_app --combat-auto-revive`（需 `--combat`，默认关）：combat runtime 在 DEATH 事件指向 Chaser 时记下当前 tick，此后第一个距死亡超过 150 tick（60 Hz 下 2.5 s，对应参考 `InstantAction.Server:RequestRevive` 的 `_time - death_time > 2.5`）的 combat tick 调用 `break_combat_session_revive`，恢复满血、写回 Aspect 并广播 REVIVE；换关卡（unbind）清除死亡状态。参考的复活由客户端请求或旁观模式切换触发，Break 由服务端计时直接触发，这一点不同；重生点选择、位置朝向重置、清空库存、退出载具都未实现，Chaser 复活后留在死亡位置（位置重置后来由“复活回到出生点”补上）。

证据为 **unit + component**：`runtime_auto_revive_revives_the_chaser_after_two_and_a_half_seconds`（第 150 tick 仍为 -5，第 151 tick 为满血且 Aspect 一致；关闭时保持 -5）先编译失败 RED，`test_core_app_combat` 29/29；两项变异（`>` 改 `>=`、忽略开关）RED 后恢复；help 合同先 RED 后 GREEN。生产服务端到生产客户端的 REVIVE 真实回路仍 NOT RUN。

### 后续：服务端复活的真实回路

`test_core_app_network_combat_revive`：生产 core_app 服务端（`--combat --combat-auto-revive`）与独立测试客户端两进程。客户端 15 发击杀 Chaser 后，在同一 level 内收到一个 REVIVE（transaction 16，距死亡 151 帧，满足 > 150 tick），Aspect 回到 health 100、flags 0；随后第 16 发被服务端接受，死亡计数仍为 1。连续 3 次结果相同。这一发在本场景里没有命中（hit=0、health 100），因为 2.5 s 后 User 已走远、视线墙可能已挡在中间，测试接受命中（93）或未命中（100）两种结果，只要求不产生第二次死亡。

做真实回路时发现 Session 的第一版 REVIVE 事件 source 为 0，而 BRCE 线格式要求 source 非零，`break_combat_session_publish` 编码失败，客户端什么都收不到（单元测试只检查了回调里的事件，没有走编码）。修复：`break_combat_session_revive` 增加 `source` 参数（core_app 传唯一的射手 User），并在单元测试里对 REVIVE 事件调用 `break_combat_event_encode` 断言成功。变异：把复活阈值乘 100 时真实回路 RED，恢复后 GREEN。CI Snowflake 选择 56→57（合同先改实际 RED）。

仍未交付：重生点选择与位置朝向重置、库存清空、退出载具；正式 `core_app --connect` 客户端的 REVIVE 回路（此处是独立测试客户端）。

### 后续：复活回到出生点

参考 `CGameRules::RevivePlayer` 复活时设置位置与朝向（重生点）。core_app 的 Chaser 复活后，第一个存活的 AI tick 把位置和角色控制器放回关卡出生点（`stage_ai` 记下的 agent 初始位置），并清空旧路径、路径跟随器和占用避障状态，从出生点重新追击；感知黑板保留。Break 只有一个固定出生点，没有参考的重生点选择（队伍、距离敌对者的打分）。

证据为 **component**：`revived_chaser_returns_to_its_spawn` 在第 15 次 bind 击杀、第 25 次 bind 复活，断言死亡期间位置冻结、复活后第一帧与存活对照的第 1 帧逐位相同（同为出生点起步），第二帧也与对照第 2 帧相同，且离冻结位置超过 0.1 m。实现先写、测试第一版因为设计错误（第一帧就击杀，冻结点与出生点无法区分）失败，改为延后击杀后通过；变异（去掉位置重置）RED 后恢复 GREEN。仍未交付：重生点选择、朝向、库存清空（后由“复活清空库存”补上）、退出载具。

### 后续：复活清空库存

参考 `CGameRules::RevivePlayer` 的 `clearInventory` 销毁全部物品实体并 `CInventory::Clear`（槽位、弹药、当前物品清零）；规则脚本在角色已死亡时强制 `keepEquip = false`（`DeathMatch.lua:510-512`、`Coop.lua:582-584`，参考包 `Code/` 同级脚本目录下的 `Scripts/GameRules/`），所以死亡后的复活总是清空库存，之后再由规则发放出生装备。

Break 新增 `break_kernel_inventory_clear(kernel, entity)`：该 Actor 所有备弹归零，已装备武器和弹匣余弹一起丢弃（不退回备弹）。`break_combat_session_revive` 在 kernel 复活后调用它；Actor 仍活着或不在实体映射中时不清空。core_app 的 Chaser 没有物品，行为不变；出生装备的重新发放没有实现。

证据为 **unit**：`inventory_clear_drops_reserves_and_the_equipped_weapon` 先编译失败 RED，`test_break_kernel_weapons` 25/25；Session 复活用例补"目标备弹 5 → 复活后 0，射手弹匣仍 31；活着时被拒且备弹保持 5"，在实现前 RED，之后 57/57。三项变异（去掉武器清空、去掉备弹清空、Session 不调用清空）均 RED 后恢复。

## 2026-12-13 实测：Lua 表中的 function 值

参考 `CScriptSystem::ToAny` 把 function 经 `lua_ref` 转成 `ANY_TFUNCTION`。Break 的 `break_lua_runtime_call_table` 此前遇到 function 值整体失败，现在把它固定为函数引用句柄（`BREAK_LUA_TABLE_FUNCTION`），参数方向也可传入。句柄由调用方显式释放，上限 16 个，这一点与参考的对象生命周期管理不同。详见 `lua_debug_binding.md`“表中的 function 值”。证据为 **unit**，`test_break_lua_table` 7/7，三项变异 RED 后恢复。

### 后续：生产客户端发送移动输入

参考的客户端把本地移动作为输入发给服务端，由服务端模拟权威角色，客户端预测后校正。Break 的 `core_app --connect --level-users` 现在会把 scenario 的移动发成 BRPI，服务端的 level user 按它移动。真实两进程回路 `test_core_app_network_remote_level_user_move` 通过。此前生产客户端连这种服务端时根本收不到 World（schema 不一致），但仍返回 0。本地预测、回滚重放和表现仍未接入。详见 `client_prediction.md` 第 13 节。

## 2026-12-16：载具乘员的权威弹丸自遮挡修复

这是现有 core_app 固定 User/Chaser 拓扑的行为修复，不是新增 Cry 协议或载具武器模型。此前服务端从座位眼位生成弹丸，但当前射线只忽略射手代理，底盘成为最近遮挡，真实生产服务端/客户端得到 SPAWN 后 BLOCKED、没有伤害。

`CoreAppCombatBinding.vehicle_body` 只来自服务器 `level->vehicle.chassis`。`CoreAppCombatScene` 在 occupied 且句柄可解析时保存该 linked handle；当前射线通过 `physics_raycast_filtered_ignore_pair` 同时排除射手与该底盘，历史 occluder 以 index+generation 排除同一句柄。未 occupied 或句柄不可用时不增加忽略对象。另一堵墙仍阻挡，未乘座后底盘也恢复阻挡。没有修改碰撞 layer/mask、客户端输入、BRPJ/BRCE 或 Snowflake。

证据为 source-derived + unit/component + real production-server/production-client Linux loopback：组件三发合同最终 launched/impacts/blocked=3/1/2，普通及 Snowflake+ASan+UBSan 都 31/31；永久 `test_core_app_network_remote_input_fire_vehicle` 普通及 ASan+UBSan 都 1/1，tick 40 seated、tick 120 fire，客户端 health 93，服务端 impact 1、blocked 0。屏蔽 linked handle 的定向变异在两处均 RED，恢复后 GREEN。CI Snowflake 选择 59 仅表示注册配置，不能写成 macOS 已运行。

不交付 `weaponPosition`/动画枪口、载具武器、多乘员、通用 linked-entity 层级、动态 Cry 差分或跨机/原生 Windows/macOS 验收。


## 2026-12-16：core_app 姿态散布输入

参考 `CSingle::GetSpread` 的 stanceScale 在蹲伏时为 0.85、卧倒时为 0.75；inAir、linked vehicle 和 zero-g 的优先级已在 `break_kernel_weapon_spread_full` 中实现。此前 `runtime_user_spread_state` 恒报站立，且 SCAR 初始化没有填 crouch/prone 参数，因此这些分支在生产不可达。

现在 `crouch`/`prone` 进入共享 ActionMap（本地默认 `c`/`z`，可重绑定）。simulation 按 prone > crouch > stand 计算当前 stance，经 `CoreAppCombatBinding.user_stance` 传给 Session。SCAR 初始化补齐 rotation 0.35、crouch 0.85、prone 0.75、zeroG 1.0，不改变既有空中/载具/零重力规则。默认站立的输入与既有测试保持兼容。

证据为 source-derived + unit/component + real production-server/production-client Linux loopback：动作 4/4、input bindings 13/13、combat 32/32；crouch 0.85、prone 0.75、stand 1.0；永久 crouch 回路普通和 Snowflake+ASan+UBSan 都 1/1，health 93，impact 1/blocked 0。恒站立变异在组件与真实回路均 RED，恢复后 GREEN。CI Snowflake 选择 60 仅为配置，不是 macOS 执行。

不交付姿态状态机、胶囊/动画/移动速度、独立角速度或零重力输入，也没有动态 Cry 差分或跨机验收。


## 2026-12-16：非正 recoil 最大值控制散布重置

参考 `Single.cpp:2691-2693,2742-2765`：当 `m_recoilparams.max.x <= 0` 且 `.y <= 0` 时，`UpdateRecoil` 末尾执行 `ResetRecoil()`，把 `m_spread` 恢复为 `m_spreadparams.min`。该重置在攻击、衰减和 `CLAMP` 之后，因此反向 min/max 的中间结果也不能保留。

实现 `0f53ae27`：`BreakKernelWeaponDesc` 尾部追加 `recoil_max_x`、`recoil_max_y`、`has_recoil_max`。显式启用时两项必须有限；两项均非正时 `break_kernel_weapon_spread_update` 在现有计算后写入 `spread_min`，成功路径仍清 fired。任一项大于零保留既有结果，不据此伪造视角后座力。未启用时不读取最大值，旧零初始化配置保持原行为；各位置初始化只补零和 false。证据限定为 **source-derived + unit/component + 既有生产回归**，不是新生产场景。

TDD 先缺字段编译 RED，再于仅声明字段时得到重置值 2.18（期望 1.5）及非有限值未拒绝。实现后 `test_break_kernel_weapons` **26/26**，覆盖 `(0,0)`、`(-1,0)`、`(0,-1)`、`(8,0)`、`(0,4)`、反向 min/max、NaN/Inf 和 legacy flag-false；Session **57/57**、core_app combat **32/32**、projectile **33/33**、kernel combat **11/11**。临时去掉末尾重置使新用例 RED，恢复后 GREEN。独立复审后补验 flag-false 的 NaN/Inf 被忽略并保持 2.3，非法更新时间保留非最小 spread 和 fired；相应变异均 RED，恢复后普通与 sanitizer 仍为 26/26。Snowflake+ASan+UBSan/LSan 下 kernel/Session/core_app combat 分别 **26/26、57/57、32/32**，无诊断；既有 kernel 和 spread/spread_jump/crouch/vehicle 真实回路 **5/5**。参考 SCAR 的 recoil max 为 30/0，但本轮 core_app 描述符保持 `has_recoil_max == false`，通过兼容路径保持生产散布不变，未声称正 max 运行时接线；不新增 CTest/Snowflake 选择项。

仍不交付完整 recoil attack/decay、视角偏移、方向 hints/randomness、双持、`m_recoilMultiplier`、AI 例外和按需 fire-mode 更新。另经源码核实，Cry 的角速度项取 `pe_status_dynamics.w`（`Single.cpp:2486-2499`）；Break `CharacterController` 没有角色物理朝向/角速度，World 19/20 是客户端视角而非角色角速度，本轮没有用视角差分或鼠标增量冒充。core_app 独立角速度、零重力输入、动态 Cry、跨机及原生 Windows/macOS 仍未交付或未运行。

独立 agent-849 首轮未发现 Critical/Important；其三个 Minor（兼容/原子性覆盖、SCAR 运行时路径表述、测试步长）已按上述补测和文档修正处理。最终复审确认三项均 ADDRESSED，新的 Critical/Important/Minor 均为 0，代码审查维度 Ready to merge: Yes。最终代码全量和交付 HEAD 合同另见 `Implementation_Status.md`，不以审查替代测试。


## 2026-12-17：core_app 占用避障的 linked User 与底盘

参考 `CPuppet::GetNavInteraction` 在 obstacle 的 `linkedVehicleEntity` 非空时返回 `NI_IGNORE`（`Puppet.cpp:2476-2494`）；`NavigateAroundObjectsBasicCheck` 特别允许未启用的车辆继续参与（`:2526-2549`），`NavigateAroundObjects` 对 `AIOBJECT_VEHICLE` 使用真实局部盒和世界变换（`:2614-2765`）。此前 core_app 只传 User 且 linked 标志恒 false，未使用已经移植的底盘矩形能力。

初版实现 `9f77ad64`：User 的 `linked_vehicle` 改为真实 `level->vehicle.occupied`；新增真实底盘 `RigidBody` 到候选的转换和最多两项的组合入口。步行 User+底盘按此顺序传入原有 gather/step，seated 只传底盘。怠速底盘保留车辆候选；不新增 AI driver、RVO 或通用代理。四元数旋转的 X/Z/Y 世界轴映射 right/forward/up，局部 y 前向、z 向上，位置/速度/垂向范围均来自真实刚体。默认配置、导航范围、网络、Snowflake 和 checkpoint 未改。

证据为 **source-derived + unit/component + 既有场景回归**：`test_core_app_runtime` **148/148**，步行组合 2 项、seated 仅底盘 1 项；真实 Vehicle 旋转 90° 后近边端点 `(0.8,±1.3)`，实际 step 选择 `atan2(1.3,0.8)` 的方向。NaN 半尺寸拒绝；强制纳入 seated User 和省略底盘的变异均 RED，恢复后 GREEN。普通及 ASan+UBSan/LSan runtime 均 148/148，runtime/occupancy/vehicle focused **3/3**。原 600 tick occupancy 用例保持旧边界，deterministic 场景的 2631 条非内存行为事件逐行相同，只有 start/stop RSS/virtual 内存统计不同。

初次测试把近边误算为 `(1.7,±2.2)`，实际失败说明前向半长 1.8、横向半宽 0.9 加 0.4 半径后应是 `(0.8,±1.3)`；已按独立几何修正测试，未为通过而改生产实现。现有导航网格从 x=-1 起而初始底盘在 x=-4，未为测试扩大网格，因此这不是近距离车辆追逐的整关验收。其它 AI、独立身体朝向、通用代理、精确圆柱求交、动态 Cry 和原生 Windows/macOS 仍不在证据范围内。

独立 agent-850 初审为 With fixes，指出两项 Important：任意 roll/pitch 下仅用未旋转 Y 半尺寸错误，及 helper 测试未穿过生产调用点。新增 45° roll 用例先因 bottom 差 0.533884 失败，再改用世界 OBB 半范围 `|right.y|*hx + |forward.y|*hz + |up.y|*hy` 并通过；新增 `core_app_occupancy_steer` 及其上下文，将真实生产 gather/step 暴露给组件测试，静态关卡适配层只转发真实状态。新生产用例验证 walking 2 邻居、seated 仅底盘，调用点丢弃 count 的变异 RED，恢复后普通及 sanitizer 均 **148/148**。首轮全量的 x11_removal/myui_subproject/remote_world/Vulkan 四项失败含文件描述符和嵌套构建异常，单独 -j1 复跑 **4/4** 通过；最终全量和复审仍单独记录，不把该局部复跑当作全量通过。


## 2026-12-17：远端按本地视角请求开火

参考 `CSingle::GetProbableHit` 从 Actor 的瞄准/视图方向求 probable hit，使用 `WEAPON_HIT_RANGE=2000`（`Single.cpp:1771-1824`）；`NetGetFiringDir` 随后从权威射击位置指向声称命中点（`:2093-2105`）。Break 的旧 `build_request` 却恒定 `normalize(chaser-user_eye)` 并以目标距离+1 为射程，是自动锁定而非输入驱动。

实现 `b36ec634`：BRCF 方向为 `(sin(yaw)*cos(pitch), sin(pitch), cos(yaw)*cos(pitch))`，yaw 0 朝 +Z，正 yaw 朝 +X，正 pitch 向上，范围固定 2000。快照只负责固定身份、呈现和有限位置校验；独立视角不因角色位置重合被拒绝。服务端起点、散布、命中、弹药、伤害和 Snowflake 协议均未改变，无自动瞄准回退。

证据为 **source-derived + unit/component + real production-server/production-client Linux loopback**：`test_core_app_remote_input` **26/26**，基线后 `(1,1)` 产生 yaw/pitch=-0.14985，逐分量匹配公式和 2000 范围。生产场景 tick 55 输入 72° yaw、tick 60 开火，jump/vehicle 分别 -19°/-7° pitch。前 30 tick 前进后显式释放旧方向交替移动，保持速度与墙后视线；crouch 从 tick 1，jump 从 tick 60。普通与 Snowflake+ASan+UBSan 的全部 remote-input/peer CTest 均 **13/13**。`network_projectile_launch tick/count` 提供权威发射 tick，spread 校验据其计算速度并核对眼位，不被往返位置重复干扰。恢复自动目标方向的变异在直接测试和真实 spread 均 RED，恢复后 GREEN。

这些仍是固定两 Actor 拓扑和本地回路证据，不是通用瞄准系统、角色物理角速度、动态 Cry、跨机或原生 Windows/macOS 验收。全量、最终合同和独立复审按实际结果记录。


### 本切片的独立复审修正（2026-12-17）

发射诊断现在在 bind/unbind 重置代际基线，只在同代际 launch count 增加时输出，换代本身不再制造发射事件。新增真实换代回归以新 World/Kernel 复现生产关卡重建；第二条测试网络消息使用递增序号穿过 session 幂等去重，第二代才实际发射。普通与 Snowflake+ASan+UBSan 的传输测试均 **175/175**，测试序号 helper 只在 `BREAK_NET_TESTING` 下编译。

载具测试从权威 launch 记录取得实际发射 tick（本轮一次为 88）并验证该 tick 仍在座位内，不再假定客户端 tick-60 输入即服务端发射。服务端 2 ms 轮询保证固定视角输入发生在初始快照之后，未改变输入跳过规则、命中条件或俯仰角。普通和 sanitizer 的 remote-input/peer 均 **13/13**，remote input 均 **26/26**。这些修正没有扩展为通用目标选择、动态 Cry 或跨平台实机证据。


## 2026-12-17：正式生产客户端 REVIVE 回路

新增 `CRY-NETWORK-PRODUCTION-REMOTE-REVIVE-001`，证据限定为 **source-derived + real core_app production-server/production-client Linux loopback**。`test_core_app_network_combat_revive` 继续使用独立测试客户端，canonical REVIVE 继续只证明对端协议与本机镜像；本项不把三者合并。

真实服务端自动复活经 canonical BRCE 到达正式 `core_app --connect`：15 个独立输入边沿产生 15 次伤害、唯一 DEATH（transaction 15、health -5），随后同代 REVIVE（transaction 16、health 100）。客户端 mirror high-water 62，来自共享 BRCE/BRPJ event id，而服务端 `events_sent=32` 仅统计 BRCE；Aspect 最终 health 100/flags 0 且收敛。输入按 8+7 分批，尊重 8 项 Session 队列，不宣称自动开火。

检查器要求死亡前最后快照与复活后首个快照至少相隔 150 tick，并逐一验证健康序列、事务、来源/目标、武器、事件顺序及 15 个 projectile 退休。禁用自动复活的变异实际 RED，恢复后普通相关测试 **15/15**；新生产回路的 ASan+UBSan/LSan 验收通过。独立复审发现旧 `test_core_app_net_client` 未重建，补齐全部选中目标后相关测试在普通与 sanitizer 构建中均 **15/15**；此前“既有 sanitizer 缺陷”的分类已按实际证据撤回。检查器还直接要求事件种类顺序为 15 DAMAGE→DEATH→REVIVE，交换最后 DAMAGE 与 DEATH 的 trace 变异按预期 RED。

没有新增生产逻辑或协议，未实现载具退出、朝向、重生点选择、自动武器或动态 Cry 对照，也不声称跨机、原生 Windows/macOS 或完整 CryENGINE parity 已完成。


## 2026-12-17：散布更新遵循 fire-mode 请求边界

新增 `CRY-ACTION-WEAPON-SPREAD-SCHEDULING-001`。参考 `CSingle::Update` 仅在 fire-mode 更新仍被请求时继续工作，开火通过 `RequireUpdate(eIUS_FireMode)` 启动这一过程；Break 此前每 tick 无条件衰减，现新增调度包装而不是改变显式单步原语。

接受的射击建立 pending 请求。零冷却只更新一次，冷却在同装备周期的首次调度后继续按 tick 驱动更新，就绪停止，同 tick 不重复。换枪清请求和调度历史但保留原冷却字段，不重启散布更新。合法空闲为 `OK/false`，生产 runtime 不把它当错误；hitscan/projectile 都经权威 `break_kernel_weapon_fire` 进入该调度，网络协议与客户端权限不变。

证据为 **source-derived + unit/component + existing production regression**：零冷却 0.1 s 更新后为 2.18，继续 idle 保持；三 tick 冷却为 2.18、2.06、1.94，第四个 tick 不执行。core_app 旧实现第二 tick 为 2.26，修正后 tick 2/3 都是 2.28。kernel 调度用例先编译 RED，生产组件先在旧调用下得到 0.02 的期望差，再实现和接线。普通与 Snowflake+ASan+UBSan 的 kernel **27/27**、combat **32/32**、Session **57/57**、remote-input/revive **14/14** 均通过。

这不对齐自动开火、其他 muzzle/spinup 计时器、后座视角或 AI/双持分支，也没有动态 Cry 差分或跨机/原生平台证据。另经核对，骨骼旧 `bone_mask` 已支持 64 位任意位组合，`joint_enabled` 已覆盖 0–127 逐层启停，原始“只能单独选择 0–63”的描述不再代表现状，无需重复新增接口。


### 复审修正：武器时钟与到期后续更新（2026-12-17）

初版调度在生产只覆盖首发，原因是 core_app 没有在绑定初始装填之后推进武器时钟。现在每个 combat tick 在请求 pump 前推进一次 User 武器时钟，第二次射击能正常调度，第三次使用钳制后的 3.0；hitscan/projectile 的三发生产组件用例在修复前均复现 0.72 差距，修复后通过。

参考 `Single.cpp:248-254,307-325` 在冷却到期的那次更新仍令 `keepUpdating=true`，下一次也执行 recoil。Break 用 active→expiry-processed→none 阶段保留到期和随后一次更新，不再把 readiness 截断描述为 Cry 原行为。三 tick 冷却的序列扩展为 2.18、2.06、1.94、1.82、1.70。新 pending 请求不被同 tick 历史吞掉，错误调用原子性、非 owner、显式单步与换枪清理也有直接回归。

普通及 Snowflake+ASan+UBSan 的 kernel **29/29**、combat **33/33**、Session **57/57**、remote-input/revive **14/14**。公共注释已同步为 accepted-shot/cooldown 调度。这里仍未实现自动开火、其他 CSingle 计时器或动态 Cry 差分；修复后的完整 CTest 与最终合同另行记录。


## 2026-12-17：真实第二发使用更新后的散布

新增 `CRY-NETWORK-REMOTE-SPREAD-SEQUENCE-001`，证据为 **source-derived + real core_app production-server/production-client Linux loopback**。tick 60/80 两个独立开火输入形成不同权威发射 tick，第一发基底 1.5 加攻速项，第二发基底 2.28 加攻速项。seed 394 的两组随机偏移按生产 splitmix64 顺序计算，逐发独立验证眼位、方向偏差和继承速度。

最终 DAMAGE transaction 1/2 对应 health 93/86，Aspect flags 0 且收敛，两个弹丸退休。BRCE 为 4 项，BRPJ 为 4 项，最终 combat mirror high-water 7，不能误写成 BRCE 条数或最后 RETIRE 的 event 8。普通与 sanitizer 的 remote-input/revive **15/15**，kernel **29/29**、combat **33/33**、Session **57/57**。

完全跳过发后更新时，第二发偏差 0.636899° 对独立期望 0.691193°，检查器 RED；恢复调度后 GREEN。旧连续衰减在相邻 combat tick 只差一步，本场景的 0.02° 容差不能稳定区分，未把该变异写成 RED，也不声称此测试替代组件 idle 断言。自动武器、后座视角和动态 Cry 不在本切片范围，CI 选择 62 仅为配置。


### 复审修正：发射关联与 signed spread 几何（2026-12-17）

连续两发验收现在逐事件核对 id 1..8、SPAWN/SHOT/DAMAGE/RETIRE 顺序、projectile、transaction 和 health，不再以聚合计数代替关联证明。服务端成功发射时记录 `last_projectile_id`，单发 tick 输出对应 `network_projectile_launch_shot`，直接绑定 tick/projectile/transaction；至少一个 idle tick 隔开两次发射。原累计日志、BRPJ/BRCE 和 Snowflake 均未修改。

Python 独立复现参考 Z-up 变换和 signed Euler rotation，逐分量比较到 1e-5，交换 rx/rz 或符号不能再借相同角度大小通过。退休 id 错误、SHOT 事务交换、偏移交换和相邻 tick 四类真实 trace 变异均 RED。普通与 sanitizer 的 Session **57/57**、net transport **175/175**、remote-input/revive **15/15** 均通过。此前首轮全量结果早于这些诊断和断言修正，需重新执行后记录。


## 2026-12-17：散布使用乘座物理角速度

参考 `CSingle::GetSpread` 从 `pe_status_dynamics.w` 读取角速度。Break 的 `RigidBody` 已有同名字段，现由有效 linked chassis 直接提供给 `runtime_user_spread_state`，与既有 `clamp(|w|*rotation_m, 0, 3)` 公式连接。非乘座或无效句柄保持零，非有限值拒绝；不使用鼠标或视角差分伪造角色朝向。

直接测试设置 `(0.25,-0.5,1.0)`，逐项验证来源和 `sqrt(1.3125)*0.35` 的独立散布期望，覆盖 NaN 与离座恢复零值。实现前在首个分量失败，普通及 Snowflake+ASan+UBSan 的 combat **34/34**、Session **57/57**、remote-input/revive **15/15** 均通过。

本项只关闭 linked-chassis 的物理角速度输入，不声称独立角色姿态、通用乘座动力学或完整 Cry parity。无动态 Cry 差分、跨机或原生 Windows/macOS 证据。


## 2026-12-17：Lua lightuserdata 表表示

参考 `ScriptSystem.cpp:1557-1560,1610-1615` 直接把 lightuserdata 指针保存为 `ANY_THANDLE`。Break 表绑定现追加 `BREAK_LUA_TABLE_LIGHTUSERDATA` 与 `void *light_userdata`，builder 和内部节点使用同一不透明值，Lua 构造/提取分别为 `lua_pushlightuserdata` 和 `lua_touserdata`，保持精确身份。

这不是将指针换成稳定 Actor handle，也不是 full userdata 包装。pointee 不归绑定所有，不解引用、不注册、不释放，未新增脚本指针构造或解引用入口。受信宿主显式注入的值可被 Lua 比较和经 `tostring` 字符串化地址；宿主不得注入地址敏感值，并负责 pointee 在 Lua 保留及后续宿主使用期间的生命周期。预算 sentinel 仍不可被脚本观察。scalar `BreakLuaValue` 仍拒绝 thread 与 arbitrary full userdata；标量 lightuserdata 的后续对齐见文末补充。host handle、函数引用和有界表的 full-userdata 引用是各自独立的类型与槽位，返回表中的 thread 按专用提前终止合同处理。

直接 `echo` 用例先因类型不存在编译 RED，再验证非 NULL token 逐位一致；`inspect` 覆盖 Lua 类型和地址字符串化。当时的另一直接表调用用例覆盖任意 full userdata 拒绝、旧输出保留与空栈。普通与 ASan+UBSan 的 table **9/9**、value **34/34**、module **28/28**，无 sanitizer/leak 报告。没有动态 Cry 对照或生产资产变更，长期完整 parity 继续 active；现行 thread 成功前缀证据见后文补充。


## 2026-12-17：Lua 表 NUMBER 的 float 表示

参考 `ScriptAnyValue` 的 `ANY_TNUMBER` 是 float（`CryCommon/IScriptSystem.h:101-124`），自动和 typed `CScriptSystem::ToAny` 都把 `lua_tonumber` 转成 float（`ScriptSystem.cpp:1561-1563,1617-1621`）。Break 现对表 NUMBER 的两个存储入口采用同一表示：`break_lua_table_add_node` 保存 `(f64)(f32)value->as.n`，`break_lua_table_take_children` 保存 `(f64)(f32)lua_tonumber(L, -1)`；嵌套返回值复用该提取路径，push 继续使用已规范化值。证据等级为 **source-derived + unit**。

公开 `BreakLuaTableValue.as.n` 和内部节点字段仍为 f64，保存的是 canonical f32 的精确加宽值；没有改变公共布局、签名或 enum。在本节日期，scalar `BreakLuaValue`、`BreakLuaPathValue`、模块 path 查询与模块 number API 仍是原有 f64 行为，本项保留当时的 scalar/path 与表存储区别；当前五边界合同见文末 2026-12-18 补充。

手算期望以直接字面量写入测试：builder 的 `16777217.0`/`0.1` 分别存为 `16777216.0`/`0.100000001490116119384765625`；Lua 直接返回 `16777217`/`0.1`/`-16777219` 分别存为 `16777216.0`/`0.100000001490116119384765625`/`-16777220.0`，栈恢复为空。`0.1f = 13421773 × 2^-27`，整数按 f32 ties-to-even 舍入；加宽不再次舍入，期望未由生产转换计算。

严格 TDD 先取得 **9 passed / 2 failed**，再取得普通树 table **11/11**、value **34/34**、module **28/28**。Snowflake+ASan+UBSan 重建后，在 leak detection 和 UBSan halt 下复跑同为 **11/11、34/34、28/28**，无 sanitizer/leak 诊断。

任意 full userdata 的有界表对象表示由后文独立 registry 引用对齐，scalar `BreakLuaValue` 仍拒绝它。除 thread 专用的成功提前终止外，其它遍历转换失败仍整体失败并保持旧输出，未把参考对所有 `PopAny` 失败的 `EndIteration` 处理泛化到其它类型。本项没有修改 scalar/path 调用、生产资产或 Snowflake，也没有动态 Cry、原生 Windows/macOS、完整 CTest、最终合同或远端交付的新证据；长期完整 parity 继续 active。


## 2026-12-17：remote fire SHOT ACK 背压的直接证据

这是 Break 既有 `CRY-NETWORK-REMOTE-INPUT-FIRE-001` 与 `CRY-NETWORK-PRODUCTION-REMOTE-REVIVE-001` 的可靠性修正记录，不新增动态 parity 结论。原始高负载失败中，REVIVE 的 tick-60 八发只有两发在 tick-80 七发到达前 dequeue；队列还剩六发、只有两个空位，第二批因此两发接受、五发拒绝。服务端 `accepted=10 rejected=5`，客户端 15 个请求只有 10 个 SHOT ACK 并遗留五个 pending，目标 health 30 且没有死亡/REVIVE。该 8+7、two-free、five-rejected 算术直接对应所有计数。

实现 `58b01ad2462d02f5222e3d3c256bc7ccaef3c770` 以共享 `BREAK_COMBAT_FIRE_QUEUE_CAPACITY=8` 约束客户端：prepare 每次只统计现有槽中的 `sent && !acknowledged`，达到 8 时返回 OK、全零 request 和 `ready=false`，并在 unsent 槽选择前停止；`remote_pump_input` 等精确 SHOT ACK 后再发送下一 unsent sequence。服务端先 dequeue、后 emit SHOT，因此 ACK 证明队列槽已释放，最多八个 sent-unacknowledged 请求的不变量不依赖调度时序。`fire_pending` 保持全部未 ACK 本地边沿（含 unsent）的原义，15 边沿、发送九个、ACK 一个时仍为 14，不能拿它作门控。

BRCF/BRCE payload、版本、消息 id、认证 phase 和 Snowflake wire 不变；没有通用 rejected-shot retry，也没有丢弃输入或伪造服务端拒绝。证据等级仍为 **unit/component + real core_app production-server/production-client Linux loopback**：Task 1 RED **26/1**（`ASSERT_FALSE(ready)`），GREEN remote-input **27/27**、Session **57/57**、生产 revive **1/1**。本步相关 CTest **16/16**，生产 revive 连续 **20/20**；Snowflake+ASan+UBSan/LSan 的 remote-input **27/27**、Session **57/57**、revive **1/1**，无 sanitizer/leak 诊断。

本步未执行完整 CTest、最终合同或远端交付，不声称一般 rejected-shot retry、动态 Cry 差分、跨机或原生 Windows/macOS 验证；长期 CryENGINE parity 继续 active。


## 2026-12-17：remote spread sequence 的 fixture-envelope 稳定性

这是 `CRY-NETWORK-REMOTE-SPREAD-SEQUENCE-001` 的测试夹具修正，不提升证据等级。一次完整 `-j16` 运行中两发均 accepted/launch 后 EXPIRED、无 DAMAGE，客户端 2/2 SHOT ACK、pending=0，孤立运行通过。成功轨迹 launch tick 为 **76/123** 且 User z≈2.5；失败轨迹 `fire_view_waits` 从 62 增至 309。旧服务端 scenario 在 tick 120 后持续 W，使 User 在延迟发射前离开近距区域：tick 31–120 为 y≈0、z=2.465/2.55，**tick 121 为 y=-8.38190317e-09、z=2.63500094**，tick 300 为 y=-1.17199063、z=17.8500252，tick 396 为 y=-37.7053299、z=26.0099373。服务端眼位到客户端声称点因此合法 miss；该证据不支持改变生产瞄准或散布公式。

sequence validator 新增 fixture 不变量：tick **31–1500** 每项真实 User 记录必须满足 `abs(y)<=0.001` 且 `2.4<=z<=2.6`，缺记录独立失败。旧 fixture 的确定性 RED 精确指向 tick 121/z=2.63500094，即使两发碰巧通过也不会掩盖包络破坏。独立复审的 NaN Minor 已由 `cc80cd0d` 修复：Y 拒绝使用 `not abs(y)<=0.001`，从而拒绝 NaN/Inf；一次性探针由 `old_envelope_rejects_nan=False`（exit 1）变为 `new_envelope_rejects_nan=True`（exit 0），随后 sequence **1/1 PASS**。既有 launch、signed rotation、继承速度、伤害和精确事件顺序检查未削弱。

最终共享 scenario 保留原 214 行前缀及 `120 key s 0`→`120 key w 1` 顺序，tick **121–1500** 继续奇数 `w=0,s=1`、偶数 `w=1,s=0`，以 **`1501 quit`** 结束，精确 **2975 行**。非零移动继续覆盖 `speed_m`。中间 2973 行版本四场景为 3/4，sequence 缺 User tick 1500；仅移动 quit 到 1501 又在 tick 1500 得到 z=2.38000083 越界。quit 先于 `app_tick_level`，因此 tick-1500 输入和 1501 quit 共同构成最终边界。Task 1 最终 sequence **1/1**、fire/spread/revive/sequence **4/4**、相关选择 **16/16**。

本步实测 sequence **20/20 PASS（50.04 秒）**，Snowflake+ASan+UBSan 四场景 **4/4 PASS（CTest 2.85 秒）**，启用 leak detection/UBSan halt 且无诊断。生产 C/C++、协议、Snowflake、客户端 scenario、武器/瞄准/散布和资产未改，只改 validator、服务端 fixture 与文档。证据仍限于固定 Linux loopback，不表示所有网络时序问题已解决或动态 Cry parity 已完成；本步未执行完整 CTest、最终合同或远端交付，长期目标继续 active。


## 2026-12-17：Lua thread 只结束当前表遍历

参考 `CScriptSystem::ToAny` 对 `LUA_TTHREAD` 返回 false，所以 scalar 转换仍拒绝 thread；但 `CScriptTable::MoveNext`（`ScriptTable.cpp:427-470`）在 `PopAny` 失败时调用 `EndIteration`，保留已经取得的项并结束当前表。Break 现在只对返回表值中的 thread 对齐这个遍历边界，证据等级为 **source-derived + unit**，不把任意转换失败都改成成功。`break_lua_table_take_children` 的专用分支执行 `lua_pop(L, 2)` 后返回 `BREAK_LUA_OK`，删除 thread value 和它的当前迭代 key，不为 thread 建立节点。scratch 中已有的有效前缀随成功调用提交并替换旧输出，同表后续 siblings 不访问；nested table 只结束 child，父表恢复自己的迭代并继续，公开调用结束时 Lua 栈为空。scalar `BreakLuaValue` 的 thread 转换仍为 `FAILED`，没有新增 coroutine 构造或公开 API，thread 仅由测试环境注入。

直接证据使用 `thread_prefix = {[1]=1, [2]=thread_userdata, [3]=3, [4]=4}`。当前 vendored Lua 的 raw `lua_next` 顺序为 key **3、1、2（thread）、4**；raw witness 直接确认 key **4** 在 thread 之后被访问。转换结果为三个节点（root 加两个 children），实际顺序是 **3=3，然后 1=1**；thread 和 post-thread **4=4** 都不在输出中。`thread_nested` 保留 `first=7`、child 内同样的 **3=3，然后 1=1** 前缀以及 parent 后续的 `last=8`，总计六个节点（含 root），证明 nested-parent continuation。

两处栈相关修正均有明确记录：生产分支由 `lua_pop(L, 1)` 改为 `lua_pop(L, 2)`，同时移除 value 与当前 key，避免 nested parent 因残留 key 在下一次 `lua_next` 报 `invalid key to 'next'`；raw `lua_next` witness 在 `lua_pcall` 失败和正常结束两个出口都执行 `lua_settop(L, base)`，恢复到进入时高度。`thread_prefix`、raw witness 和 `thread_nested` 之后都断言 `lua_gettop(L) == 0`，stale host-handle 与已释放 userdata-ref 参数的失败路径也保持空栈。

`table_call_preserves_full_userdata_and_stops_at_threads` 覆盖 arbitrary full userdata 的引用身份往返、显式 unref、double-unref `INVALID`、已释放参数在 Lua 前拒绝，以及旧输出和空栈保持。无效 key 类型、失效 host handle、其它不支持的值、字符串/节点/深度超限、分配失败、指令预算跳闸和 Lua 调用错误继续使用各自既有错误码及旧输出/引用回滚。成功前缀中已固定的 function/userdata 引用仍归调用方所有，不执行 failure-only 回滚；真正的失败路径仍恢复旧输出并释放本次固定的引用。

本步重建 Snowflake+ASan+UBSan 的 table/value/module 三目标，并以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 分别执行，结果为 table **11/11**、value **34/34**、module **28/28**，无 sanitizer/leak 诊断。本步只完成 focused sanitizer 与文档同步；本切片的完整 CTest、最终合同、后续独立验收和远端交付尚未执行，长期 CryENGINE parity 继续 active。


## 2026-12-17：Lua 分数 number 表键的有界截断

参考 `CScriptTable::MoveNext`（`ScriptTable.cpp:451-455`）接受 `LUA_TNUMBER` key 并执行 `iter.nKey = (int)lua_tonumber(L, -1)`。Break 对既有 Lua integer subtype 仍原样执行 `(i64)lua_tointeger(L, -2)`，包括保留 C `int` 范围外的 i64 值；其它 number key 要求 `lua_tonumber` 的结果 finite 且在闭区间 `[-2147483648.0, 2147483647.0]`，再以 `(i64)(i32)number` 截断到 i32 并加宽到既有 i64 整数 key。C cast 向零截断，直接结果为 **`1.5 -> 1`**、**`-1.5 -> -1`**。证据等级为 **source-derived + unit**；host builder 的 i64 输入和公共节点布局不变，`key_is_integer` 现在表示转换后的整数 key。

NaN、正负 Inf 和越界 number 在 cast 前返回 `BREAK_LUA_FAILED`，使用既有 scratch rollback 保持旧输出并恢复空栈。有限 C `int` 范围是避免未定义浮点转整数行为的安全边界，不为参考在 NaN/Inf/越界输入上的行为主张 parity。非 number key 类型没有新增接受路径；任意 full userdata 的有界表引用见后文，scalar 仍拒绝它，字符串 key、函数/lightuserdata 值及 thread 专用遍历行为不由本项扩大。

`table_call_converts_fractional_number_keys` 使用真实模块 `{[1.5]=1, [-1.5]=2}`，要求 root 加两个 children，并以 `integer_child` 按 key 搜索所有 siblings 后核对 key `1`/`-1` 与值 `1.0`/`2.0`，不依赖 sibling 顺序，最后断言空栈。旧输出 marker 恢复后，`[1/0]` 和 `[1e20]` 分别直接验证非有限与越界输入的 `BREAK_LUA_FAILED`、旧输出原子保留和空栈；后续补充的 `[-1/0]` 与 `[-1e20]` 也直接验证失败、旧输出原子保留和空栈；NaN 由同一前置 guard 覆盖。

Task 1 先取得预期 RED **11 passed / 1 failed**，再取得普通树 table **12/12**、value **34/34**、module **28/28**，独立复审无遗留发现。本步重建 Snowflake+ASan+UBSan 三目标，在 leak detection 与 UBSan halt 下分别执行为 **12/12、34/34、28/28**，无 sanitizer/leak 诊断。本步仅完成 focused sanitizer 与文档同步，未执行完整 CTest、最终合同或远端交付；动态 Cry、原生 Windows/macOS 和完整 CryENGINE parity 仍不在本项证据内，长期目标继续 active。


## 2026-12-17：Lua full userdata 的引用身份与有界生命周期

参考 `CScriptSystem::ToAny` 将 full userdata 附着为脚本表对象，`CScriptTable::Attach` 以 `lua_ref` 保留其身份和 Lua 生命周期。Break 的有界表以 `BREAK_LUA_TABLE_USERDATA` + `u32 userdata_ref` 表达这一对象表示：arbitrary full userdata 经 `luaL_ref` 固定原对象，保留既有 metatable 并防止 GC 提前回收；每个 occurrence 独立占用一个调用方所有槽位，同一对象出现两次也得到两个引用。参数节点经 registry 恢复原对象，直接 Lua `a == b` 验证身份往返。证据等级为 **source-derived + unit**，没有导出裸对象指针；runtime `lua_close` 清理剩余引用。

`BREAK_LUA_MAX_USERDATA_REFS=16`，与 function-ref 和 generation-checked host-handle 槽分别独立。有效 host-handle userdata 仍返回 `BREAK_LUA_TABLE_HOST_HANDLE`，不消耗新槽；host metatable 的 registry 校验失败会传播原错误（stale handle 为 `STALE`），不会改走 arbitrary-userdata 路径。`break_lua_runtime_unref_userdata` 对 NULL runtime 返回 `INVALID`、非 owner 返回 `REJECTED`，越界、空闲槽和 double-unref 返回 `INVALID`。释放后槽可复用，旧数值句柄必须废弃；释放/越界参数在模块运行前 `INVALID`，旧输出和空栈保持，占用中的参数则恢复原对象。

第 17 个并存引用产生 `OVERLOAD`，`luaL_ref` OOM 产生 `BREAK_LUA_OOM`。失败调用原子恢复旧输出，释放本次新固定的 function/userdata 引用并恢复空栈，旧输出已有引用仍归原调用方。成功提交包括 thread 成功前缀在内，都把本次新固定引用留给调用方逐个 unref；成功前缀不执行失败回滚，输出替换也不隐式释放旧引用。17-object 用例直接证明容量回滚，按 0..63 上限逐预算扫描至首次成功，要求每个 OOM 都保持 marker、零 used slots 和空栈，最终成功引用可正常释放。

`break_lua_test_userdata_ref_count` 仅由 `BREAK_LUA_TESTING` 提供；production `libbreak_lua.a` nm 无该 test-hook 符号，`libbreak_lua_test.a` 导出它。scalar `BreakLuaValue` 继续拒绝 arbitrary full userdata，表引用与 scalar/path 转换边界不同。对象仅由测试环境注入，未新增脚本构造器或 metatable 创建。

普通与 Snowflake+ASan+UBSan 的 table **13/13**、value **34/34**、module **28/28** 均通过，启用 leak detection 和 UBSan halt，且无 sanitizer/leak 诊断。本项对齐有界表所需的 attached-object 身份与生命周期，不覆盖全部 `IScriptTable` 方法、脚本构造器、remote-proxy 或动态 Cry 差分；本步未执行完整 CTest、最终合同或远端交付，长期 CryENGINE parity 继续 active。


## 2026-12-17：Lua 标量 lightuserdata 表示

参考 `ScriptSystem.cpp:1557-1560,1610-1615` 将 lightuserdata 映射为 `ANY_THANDLE` 并原样保存 `lua_topointer`，`ScriptSystem.cpp:1508-1510` 的 `PushAny` 以 `lua_pushlightuserdata` 发回同一指针。Break 标量 `BreakLuaValueType` 在 `BREAK_LUA_VALUE_HOST_HANDLE` 后追加 `BREAK_LUA_VALUE_LIGHTUSERDATA`，既有 enum 数值不变，`BreakLuaValue.as` 增加 `void *light_userdata`。证据等级为 **source-derived + unit**。

宿主以新 type 和 `as.light_userdata` 构造标量参数；`break_lua_push_value` 使用 `lua_pushlightuserdata`，`break_lua_take_value` 在 full-userdata 分支前使用 `lua_touserdata` 并标记新 type，host-built value → push → Lua → extraction 因而保留精确 `void *` 身份。有界表 builder 仍复制对应字段，表 push/take 是独立的对称路径；两种表示都不把该指针换成 host handle、full userdata 或 registry 引用。

pointee 非 owning，绑定不解引用、不校验、不保留、不释放。受信宿主只能显式注入非地址敏感值；Lua 可比较该值并通过 `tostring` 观察地址，宿主负责 pointee 在 Lua 保留及后续宿主使用期间的生命周期。该例外不允许注入特权 World/RHI/physics/network/OS 句柄，不新增脚本构造器、解引用或公开 `lua_State`，预算 sentinel 仍不可观察。

scalar arbitrary full userdata 和 thread 仍不可表示并按原路径失败，host-handle 校验不变。有界表的 full-userdata registry 引用及返回表 thread 的当前表成功前缀合同保持独立，未因标量 lightuserdata 支持而改变；标量与表的表示、生命周期和失败边界不能互相推导。

`call_round_trips_light_userdata` 先因 enum/字段缺失编译 RED，再经真实标量 `echo` 验证返回类型、非 NULL token 的精确身份和空 Lua 栈。普通树 value/table/module 为 **35/35、13/13、28/28**。本步重建 Snowflake+ASan+UBSan 三目标，并分别以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 运行，结果同为 **35/35、13/13、28/28**，无 sanitizer/leak 诊断。本步只完成 focused sanitizer 与文档同步；没有动态 Cry 对照，完整 CTest、最终合同、后续独立验收和远端交付尚未执行，长期完整 parity 继续 active。


## 2026-12-17：Lua 标量 full userdata 的 attached-object 身份与有界生命周期

本节追加当前证据，不回溯提升前文 dated entries。参考 `CScriptSystem::ToAny` 将 `LUA_TUSERDATA` 附着为脚本表对象，`CScriptTable::Attach` 以 `lua_ref` 保留其身份和 Lua 生命周期（`ScriptSystem.cpp:1569-1578`、`ScriptTable.cpp:73-80`）。Break 的标量 `BreakLuaValueType` 现追加 `BREAK_LUA_VALUE_USERDATA`，`BreakLuaValue.as` 增加 `u32 userdata_ref`，以 `luaL_ref` 固定原 full userdata 并保留 metatable。每个成功 occurrence 都有独立调用方所有引用；参数经 registry 恢复原对象，直接 Lua 身份比较成立，公共 API 不暴露 payload 地址。证据等级为 **source-derived + unit/focused/sanitizer**。

分类顺序维持 host 优先：有效 host-handle userdata 仍为 `BREAK_LUA_VALUE_HOST_HANDLE`，不占新槽；匹配 host metatable 但 stale/invalid 时传播原校验错误（stale 为 `STALE`），不会改走 arbitrary-userdata 路径。只有缺失或不匹配 host metatable 的对象才进入 arbitrary 固定路径。scalar 与有界表共享每 runtime **16** 个 userdata-ref 槽，和 function-ref/host-handle 容量分离；第 17 个并存引用 `OVERLOAD`，分配失败 `OOM`。显式 `break_lua_runtime_unref_userdata` 维持 NULL/non-owner/越界/空闲/double-unref 的既有错误分类；槽释放后可复用，旧数值句柄必须废弃，失效参数在 Lua 入口前 `INVALID`。

`break_lua_runtime_call` 与 `break_lua_runtime_call_ref` 都使用同一事务合同。成功引用归调用方；失败时清零 userdata-tagged 输出槽并释放本次全部新引用，包括 OOM longjmp，既有非 userdata 成功前缀、准入前 untouched-output 和准入后 NIL-prefill 行为保持。table 真正失败恢复旧输出树并回滚新引用；thread 成功前缀提交后，其新 function/userdata 引用归调用方，不执行 failure-only 回滚。编辑器对成功 print/single 缓冲在处理后释放并清零 USERDATA 值，输出仅有界 `error: console: result not representable`；失败调用绕过编辑器清理并依赖 scalar rollback。

Task 1 `840ad5c56ac68e99dbf4bbfb451e9a46c6592531` 先得到缺 enum/member 的编译 RED 和行为 **35 passed / 2 failed**，最终 focused CTest **4/4**，直接 value **37/37**、table **13/13**、module **28/28**、handle **4/4**。conversion/rollback mutation 分别为 **35/2**、**36/1** 并精确恢复。实际 OOM 修正让 name/ref sweep 各自使用 fresh VM，避免 Lua registry freelist 在预算零下复用旧 ref 而跳过分配；capacity 使用另一 VM，sweep 和断言不变。`agent-886` 独立批准 Task 1。

Task 2 `32e096fa225bf54b6f5b735968d4ad382ed49fa4` 加 `c36392217eb41dfdf2358d4e97d3f5a30800a25e` 的持久-state fixture 与 success-only 清理证据为：有效 fixture diagnostic mutation **39/40**，GDB backtrace 确认 `break_lua_pin_userdata` 经 scalar `call_ref` 转换到达；最终普通与 Snowflake+ASan+UBSan editor 均 **40/40**。Snowflake+ASan+UBSan 顺序运行为 value **37/37**、table **13/13**、module **28/28**、handle **4/4**、editor **40/40**，合计 **122/122**，无 sanitizer/leak 诊断。production `libbreak_lua.a` 无 `break_lua_test_userdata_ref_count`，test `libbreak_lua_test.a` 导出它。`agent-889` 对 Task 2 fix round 两项发现均判 ADDRESSED。

本节 Task 1/2 阶段只收窄 scalar full-userdata 身份、生命周期、容量和编辑器所有权差距；当时尚未执行完整 CTest、whole-slice 独立评审或远端交付。后续 core_app 所有权修复、复审与首次完整验证见下节。全部 `ScriptAnyValue`/`IScriptTable` 行为、脚本构造器、remote-proxy、动态 Cry、原生 Windows/macOS、真实 GPU 和 CI 仍不在证据范围内，长期 CryENGINE parity 继续 active。


## 2026-12-17：Lua scalar userdata 的复审加固与首次完整验证

whole-slice reviewer `agent-892` 返回 **Ready to merge: Yes**，无 Critical/Important，四项 Minor 加固/审计事项由 `255159bee29b1f118aebf6cb9831803ec1c642f2` 处理；scoped reviewer `agent-894` 将四项全部判为 **ADDRESSED**，无新破坏或范围外观测。`agent-891` 的文档审计 Minor 由 `progress.md` 和 `final-review-fix-report.md` 中精确的搜索路径、regex 和 match triage 关闭。证据仍为 **source-derived + unit/focused/sanitizer**，下段另附本机完整门禁，不提升为动态 Cry parity。

混合容量回归 `table_and_scalar_full_userdata_share_capacity_and_rollback` 使用一个 table ref + 14 个 scalar ref，pair 的第一项占合并第 16 槽、第二项尝试第 17 槽，要求 `OVERLOAD`、两个 NIL 失败输出、原 15 个引用保持、空栈和显式清理后零引用；capacity mutation **12/2**，精确恢复后 table **14/14**。原对象与 pin 后对象的 metatable 由 `lua_rawequal` 直接比较，替换 metatable 的 mutation 为 value **37/1**，恢复后 **38/38**。`call_stale_host_handle_return_is_stale_not_arbitrary_userdata` 直接验证 stale host 返回 `STALE`、NIL、零 arbitrary ref 和空栈，错误 arbitrary fallback mutation **37/1**，恢复后 **38/38**。

core_app 非 number shake 拒绝只释放 `BREAK_LUA_OK` 且 USERDATA 的成功结果，失败标量调用继续由事务 rollback 清理。真实 `core_app_run` 用例修复前为 **148/1** 并观测到 ref 泄漏，修复后 **149/149**、used refs 0 且栈为空。两个窄 core_app Lua hook 只编进 `core_app_runtime_test`；production `core_app_runtime` 和 `break_lua` 没有测试符号，对应 test libraries 保留它们，CTest 注册未增加。此修复属于成功结果所有权，不改变参考 attached-object 的 source-derived 对照等级。

当前普通及 Snowflake+ASan+UBSan 各 **273/273**：value **38/38**、table **14/14**、module **28/28**、handle **4/4**、editor **40/40**、core_app_runtime **149/149**；focused CTest **6/6（0.69 秒）**，无 sanitizer/leak 诊断。前文 **37/13/122** 数字保留为 Task 1/2 阶段历史。

Controller 在 clean committed HEAD `255159bee29b1f118aebf6cb9831803ec1c642f2` 实际运行完整构建与 `ctest --test-dir build-predict --output-on-failure -j16`，得到 **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（233.88 秒）**。四个 skip 精确为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。随后 `test_core_app_contract_compat`、`test_core_app_naming_contract`、`test_source_encoding` **3/3 PASS（48.61 秒）**，`git diff --check` 和 `git status --short` 干净。该结果完成代码 HEAD 的首次完整验证，不冒充 documentation HEAD 的最终复验；后者及远端交付仍未执行。

本机完整门禁不表示完整 CryENGINE parity、全部 `ScriptAnyValue`/`IScriptTable`、动态 Cry、原生 Windows/macOS、真实 GPU 或 CI 验收。既有 vendored-Lua `tmpnam` 警告仍为预存非阻断项，长期 parity 继续 active。


## 2026-12-17：生产 remote prediction 的服务端 idle 历史校正

`CRY-NETWORK-REMOTE-PREDICTION-IDLE-RECONCILE-001` 是独立追加条目，不回溯升级旧 prediction/projectile/combat 条目。参考依据仅为 `CNetPlayerInput` 在 `NetPlayerInput.cpp:40` 的 pre-physics 输入推进，以及 `NetPlayerInput.cpp:181-191` 的最近输入/可选 timeout 规则和 `Player.cpp:419-422` 的调用点。BRPI/BRPS、容量 64 元数据、确定性自测和完成排空是 Break 的实现与验证设计；没有动态 Cry 执行证据。

### 当前行为合同

生产客户端保存 `(P,Q)`：最后确认输入 tick 与最后确认模拟步。真实输入 `T` 在下一预测模拟步执行、使用上下文 `T+1`；idle 重复输入 `P` 使用上下文 `P+1`。对 BRPS `(T,S,state)`，同输入分支插入 `S-Q`；一个新输入分支除 `T==P+1` 外，还要求 predictor entry 0 位于 `Q+1`、绝对元数据/context 为 `T+1` 且字节等于 pre-ack `move_inputs[0]`，然后才插入 `S-Q-1` 并以 `S` reconcile。任一身份条件不符都 reset 到 `(T,S)`，只回放 `>T`，不给 exact/convergence credit。通用插入连同输入字节、移位状态和 pending count 原子提交，远程双数组元数据同事务回滚，并覆盖物理环回绕；验证后先把 source 保存到有界 4096-byte 本地存储，插入 callback 和重复字节提交共用保存值，因此 `pending_input` borrowed alias 不会被环移动覆盖。

`S<Q` 保留较新历史并计 `predict_failures`。其它不可证明映射使用最新权威状态，只回放原输入 tick 严格大于 `T` 的 pending wire 输入。完成阶段停止新移动输入，复用原 timeout，要求 `last==acked`、wire pending 为 0 且 predictor pending 为 0 才允许成功/EOF-to-OK。`predict_idle_steps` 和 `predict_timing_resyncs` 分别只计实际成功插入与权威时序 reset；`predict_deferred` 的旧 same-input defer 路径已移除。wire、消息 id、registry、Snowflake/pin、活动八输入窗口和 resend/drop 顺序未改变。

### source-derived + unit/focused 证据

Task 1 `4b0a0cd0` 的 controller-approved 初版 fixture 在 tick 10/state 9 验证确认边界；`agent-896` 指出插入本身未回绕后，`f7b4ee1b` 将最终 fixture 改为从 head 2 插入两步，逻辑输入 idle/idle/real-3 位于 tick 9/10/11，插入物理槽覆盖 2、3、0，再以 tick 11/state 12 精确 reconcile。缺 API 编译 RED、重复输入字节 RED、参数/容量与插入/移位失败原子性、count/scratch/输入槽变异均有记录，恢复后 **19/19**；`agent-897` scoped 复审通过，controller 独立 **19/19**。

Task 2 `5e7b6bd6` 的旧算法 counters-only RED 观测 `corrections=25 converged=0 idle=0 timing_resyncs=0`。跳过 idle 插入的变异 RED 为 `corrections=14 replayed=27 converged=152 aligned=176 aligned_mispredicted=7 idle=270 timing_resyncs=21`。`P+1`→`T+1` 在单 BRCC 网络场景会假绿，因此 test-only 自测以 `P=1,Q=7,T=2,S=9` 要求 `(8,2)/(9,3)`，对该变异 RED。`973efe69` 另将 NULL guard 提到所有 predictor accessor 前，并验证完整元数据回滚和成功重试；`nm` 确认自测符号不在生产 `core_app`。`agent-899/900` 分别完成任务接受和 scoped 复审。

最终恢复实现的 focused **6/6 PASS（8.09 秒）**，controller 在 follow-up 后独立 **6/6 PASS（8.18 秒）**；直接计数包括 prediction **19/19**、transport **175/175**、runtime **149/149**、remote input **27/27**、session **10/10**。这些是任务级/focused 证据，不是本切片 whole-slice 终审或完整 CTest 结果。

### real core_app production-server/production-client Linux loopback 证据

`test_core_app_network_remote_level_user_move` 保留真实 TLS/AUTH、生产服务端、正式生产客户端、scenario、碰撞指纹、连续 `ax=8`、transport 和最终位置断言，并新增 `last==acked`、非零 idle/converged、零 corrections/failures/deferred/timing resyncs。drain 后首个 focused **6/6（8.22 秒）** 的生产 trace 为 `last=acked=33 reconciles=540 corrections=0 replayed=0 converged=1 failures=0 deferred=0 aligned=33 idle=507 timing_resyncs=0`；额外 **5/5（4.01 秒）** 的第五次为 `reconciles=542 idle=509`；最终恢复的 **6/6（8.09 秒）** 为 `reconciles=599 idle=566`，其余上述关键计数相同。不同 idle/reconcile 数是各自调度观测，没有选择单一“标准”值。

本条目只证明该生产 Linux loopback 中已报告 idle 历史的逐字节校正与完成收敛，不证明 target-step scheduling、任意延迟/丢拍零校正、预测渲染、通用多人、动态 Cry、原生平台、跨机或全进程 Lua/core_app TSan。此处保留 whole-slice 前的阶段边界；当前评审和代码 HEAD 结果如下。可选 reset-filter/drain 故障 fixture 与预存 vendored-Lua `tmpnam` 警告保持 deferred。

### Whole-slice 两项 Important 生产修复与 scoped 复审

`agent-903` 找到 wrong-pending-input exact reconciliation 和 aliased-input corruption。`e593bee5fccd251645bfe4e0d7481a82bae91c72` 是两项生产修复的单一 fix wave，`agent-905` 确认均 ADDRESSED、无新破坏。第一项的确定性回归先让输入 `T` 的预测失败、`T+1` 随后成功，再对 `T` 的 BRPS 复现旧实现错误 exact/correction/convergence credit；当前 predicate 不符时 reset 到 `(T,S)`，只回放 `T+1` 且仅增加 timing resync。第二项沿用 19-case ring test，直接从 `break_prediction_pending_input` 借出 pending 8；旧实现 tick-9 写入 4 而 **18/19 RED**，当前 bounded preserved source 使 bytes 8/4/8、状态和 tick-11 reconcile 精确。两项都有实现前的真实 focused RED。

最终普通 focused **6/6（8.13 秒）** 为 `last=acked=33 reconciles=586 corrections=0 replayed=0 converged=1 failures=0 deferred=0 aligned=33 aligned_mispredicted=0 idle=553 timing_resyncs=0`；Snowflake ASan+UBSan focused **6/6（11.18 秒）** 含真实 loopback/self-test、无 sanitizer/leak 诊断，为 `last=acked=33 reconciles=780 corrections=0 replayed=0 converged=1 failures=0 deferred=0 aligned=33 aligned_mispredicted=0 idle=747 timing_resyncs=0`。这些是新观测，不回写早期 idle 数。

一次独立 concurrent-lane sanitizer invocation 曾以 25 produced/acked inputs、`client_x=1.58000028` 未过既有 `client_x>5`，同时 corrections=0、converged=1、failures=0、timing_resyncs=0；孤立 loopback **1/1（0.85 秒）** 和顺序 focused 6/6 随后通过。该 observation 不升级为生产 prediction defect，也不被隐藏或用来宣称所有时序敏感性消失。

### 首次全量失败、test-only turn 测量修正与最终代码 HEAD

Controller 在 `e593bee5` 的首次完整门禁为 **684 registered = 679 PASS + 4 configuration SKIP + 1 FAIL（226.60 秒）**，失败项 `test_core_app_network_remote_turn_move` 孤立可复现，`moved_z>3` 但 x/z 轨迹约 8:1。正常实现最后样本为 `x=47.9635086 z=5.88293982`，drain-bypass 为 `x=38.8544693 z=4.7443099`，两者都失败且都约 8:1；bypass 虽缩短连接，仍未满足 z cap，证明 drain 不是唯一原因，旧 final-sample 测量依赖可变连接时长。

当时的 bounded-window 测试专用修正 `6ea4ebe04907cfa46e9843ac65a12f8fd189c84c` 要求至少 255 rotated samples，使用 indices 0/254，保留原 `moved_x>5`、`moved_z<3` 与全部 wire/no-unrotated 断言，生产、scenario、Snowflake 不变。该方案是历史阶段，当前 ratio 合同见文末 2026-12-18 turn direction 记录。`agent-906` 确认 ADDRESSED、无新破坏。普通 turn/level **2/2（1.61 秒）**、turn **20/20（15.62 秒）**、Snowflake ASan+UBSan turn/level **2/2（2.02 秒，无诊断）**；有界端点 `x=0.984343588 -> 22.4075928`、`z=0.0105429534 -> 2.6884501` 符合原代表意图。此项是 test measurement correction，与上述两个生产 Important 分开。

Controller 最终在 clean committed code HEAD `6ea4ebe` 完整重建并运行未过滤 CTest：**684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（235.65 秒）**，skip 精确为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。三项最终合同 **3/3 PASS（48.41 秒）**，diff/status 干净。Task 3 Step 2/3 已完成；Step 4 最终 documentation HEAD 完整复验与 Step 5 push/remote identity 未执行。没有全 CryENGINE parity、任意延迟、动态 Cry、原生平台、跨机或 CI 结论；可选 move-drain EOF/timeout fixtures 继续 deferred Minor，tmpnam 保持预存。


## 2026-12-17：生产 remote prediction presentation mirror

`CRY-NETWORK-REMOTE-PREDICTION-PRESENTATION-001` 是追加条目，不回溯升级 `CRY-NETWORK-REMOTE-PREDICTION-IDLE-RECONCILE-001` 或任何 projectile/combat 条目。参考 `CNetPlayerInput` 的 pre-physics 推进与最近输入规则（`NetPlayerInput.cpp:40,181-191`、`Player.cpp:419-422`）只用于对照服务端权威输入推进；本地 prediction presentation mirror、双 World、唯一 AUTH 身份、getter fallback、提交顺序、trace 格式和测试拓扑是 Break 设计，没有动态 Cry 执行证据。

### 当前 mirror/API 合同

`CoreAppRemoteClient` 独立拥有权威 `presentation_world`、预测 `prediction_world`、完整 76 字节保存状态及有效标志。prediction mirror 在全部 level schemas 注册后从权威 World 深拷贝，初始化和销毁路径分别管理两个 World；level 变化和 predictor teardown 使保存预测失效。

`core_app_remote_prediction_world(client)` 只在 predictor、有效保存状态、prediction mirror 和唯一 `remote_own_slot` 同时成立时返回 prediction mirror，否则返回权威 presentation；NULL client 返回 NULL。返回的是 client 所有的 const borrowed World，调用方不取得所有权。`core_app_remote_world` 继续只返回权威 World。

projection 仅写唯一 AUTH 身份实体的位置组件 **13/14/15**，保留组件 16、身份、session、schema、其它组件和其它实体。缺失/重复身份返回有界 no-op、不得写另一个实体且 getter 回退；恢复唯一身份并成功 projection 后才恢复 prediction view。保存状态无效或 predictor 不存在也回退，旧预测字节不能使失效身份继续暴露 stale mirror。

每次成功权威提交后，客户端深拷贝已提交的 presentation World，原子替换 prediction mirror，然后重应用保存预测。clone 失败返回 OOM，replace/schema-storage/trace 失败返回 FAILED，临时 clone 被销毁且错误沿预测输入、快照、提交/drain 路径传播；权威提交保持，但 remote step 失败。独立 `refresh_result` 成功时保留 commit block 的 FAILED sentinel，使后续 world trace 失败在 controls 前返回，不会错误发送 ACK。`remote_send_view` 和出站编码仍 clone presentation World，权威 snapshot id/tick/schema hash/entity count、BRPI/BRPS/BRWD/BRCC、registry 和 Snowflake/pin 不变。

`network_client_prediction_present` 的 `authoritative=` 只读 presentation World。持久 observation 保存 `(entity,predicted,authoritative,valid)`，跨 mirror replacement 保留，在 level/predictor reset 时清零；每个实际 tuple 变化都更新，包括 predicted==authoritative，只有 pair-change 且 predicted != authoritative 才发射。Equality update 保证之后 re-divergence 可观察。Previous mirror position 只控制本地组件是否写入，不再控制 trace。真实 loopback 验证每条完整 triple 不同，不要求 last emitted x == final `predict_x`；最终统计、收敛和原网络断言保持。

### unit/focused、评审修复与变异

实现提交为 `6875776f6ae39f54785479fac05936660dd4e6e0`。test-only deterministic self-test 使用真实 World/schema/snapshot/predictor/helper，覆盖预测前回退、本地精确 `7/8/9`、其它组件/实体和权威 snapshot 不变、提交后预测重应用、缺失/重复身份的 distinct-state fallback/recovery、无效保存状态和 predictor teardown。生产 `core_app` 无 self-test symbol，test driver 有一个对应 `T` symbol；没有新增 CTest registration。

`agent-908` 独立任务评审发现两项 Important：旧代码从 prediction mirror 读取 authoritative trace，以及身份失效仍保留 prediction getter 资格。第一项以连续 `17/18/19`→`27/28/29` projection fixture 先 RED，修复后恰好两条 `authoritative=1,2,3` 且重复第二状态无第三条；第二项以 `30/40/50` 和 `60/70/80` 的 missing/duplicate distinct-state 回退/恢复先 RED。`2c7bf93a6f0c103bcd53d1d8ff2fe88a029582e8` 修复后，`agent-909` scoped 复审两项均 ADDRESSED、无新 Critical/Important；Controller 独立运行两个 self-tests 和生产 turn/level **2/2**。

普通 direct view/context self-tests 均 exit 0，真实 turn/level **2/2 PASS**，相关 prediction/remote-input/transport/runtime/session **5/5 PASS**，额外 level-user `--repeat until-fail:5` **5/5 PASS**。一次中间 turn run 为 **246/255 rotated forward samples**，未过既有阈值；turn-only、紧接着的 pair 和最终 pair 均通过，未改 turn 代码或阈值，不据此宣称网络时序敏感性消失。

两项变异在修复轮重新验证：projection 改写到权威 World 得 `authoritative_snapshot_invariance failed`；跳过提交后的重应用得 `refresh_local_prediction failed`。二者均 exit 1、精确恢复，再完成普通和 sanitizer GREEN。

### real core_app production-server/production-client Linux loopback

修正后的普通 loopback 保留真实 TLS/AUTH、生产服务端、正式生产客户端、scenario、碰撞指纹、ack/drain/convergence 和原位置断言，并验证 prediction 确实与权威位置不同。该次最后一条完整记录为：

```text
COREAPPTRACE version=1 event=network_client_prediction_present entity=3 predicted=23.935257,-23.7678242,0 authoritative=23.000267,-18.4511547,0
```

对应观测为 620 present records，`present_x=predict_x=23.935257`，`last=acked=33`，`applied=acks=5`，616 reconciles、617 matched contexts、583 idle steps，`converged=1`，corrections/failures/aligned mispredictions/timing resyncs 均为 0。最终 sanitizer level 为 `strafes=305`、`applied=acked=33`、723 matched contexts、722 reconciles、726 present records、`present_x=predict_x=26.8252258`、一次 exact convergence，corrections/failures/timing resyncs 为 0。这些数字属于不同调度运行，不设 canonical idle/present count。

Snowflake ASan+UBSan 以 `detect_leaks=1` 和 UBSan halt-on-error 运行两个 self-tests、直接 prediction **19/19**、remote input **27/27**、transport **175/175**、runtime **149/149**、session **10/10**（合计 **380/380**）以及真实 turn/level **2/2 PASS**，未发现 AddressSanitizer/LeakSanitizer/UBSan 或 leak 诊断。

**当前 `--connect` 没有 renderer 或 render loop，本条目不包含 GPU、窗口、截图或 rendered-remote 证据。** 它只交付 presentation-facing mirror/API 及以上 source-derived + unit/focused + 真实生产双进程 Linux loopback 证据。本段保留 Task 2 Step 1 时点的门禁记录；whole-slice/scoped reviews 与 code-HEAD 结果见下节，最终 documentation-HEAD 复验（Step 4）和远端身份（Step 5）仍 PENDING。既有可选 failure-injection/reset-filter/drain fixtures 和 vendored-Lua `tmpnam` 警告保持 deferred/pre-existing；通用多人、动态 Cry、原生平台、跨机及全进程 Lua/core_app TSan 不在本条目证据范围，长期完整 CryENGINE parity 继续 active。


## 2026-12-18：presentation whole-slice 修复与 code-HEAD 门禁

`CRY-NETWORK-REMOTE-PREDICTION-PRESENTATION-001` 的证据等级仍为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**。本节追加独立评审和本机完整代码 HEAD 结果，不提升为动态 Cry 或 rendered parity。

### Tuple trace 与真实 loopback 合同

`agent-912` 发现 mirror-delta-only emission 会重复 identical refresh 并发射相等对。`a43bd93b915e063b10653f93b75d54c8684e1f07` 引入持久 last-observed `(entity,predicted,authoritative)` tuple：所有实际 tuple 变化都更新观察值，只有 pair-change 且 predicted != authoritative 才发射；equality update 使后续 re-divergence 能再次发射。`agent-913` scoped 复审确认 ADDRESSED、无新破坏。

确定性 fixture 先以 `refresh_tuple_trace failed` RED，修复后精确三条记录：`7,8,9`/`100,101,102`、`7,8,9`/`110,111,112`，以及 equality transition 后再次出现的 `7,8,9`/`110,111,112`。它覆盖 identical-refresh suppression、authoritative-only change、equality suppression 和 re-divergence。既有 two-successive-predictions/no-duplicate、identity fallback/recovery、snapshot invariance 和 mutation 证据保留。

真实 loopback 逐条验证 predicted/authoritative 完整三元组不同，不再要求 last emitted x == final `predict_x`；最终 predicted/authoritative stats、exact convergence、transport、ack、snapshot、collision 和 correction/failure/resync 断言不变。五次额外 level 运行分别观测 650、685、614、529、621 条全差异 records；sanitizer level 为 811 条全差异 records、`applied=acked=33`、一次 exact convergence、无 sanitizer/leak 诊断。早期 `present_x=predict_x` 只是各自运行观测。

### ACK 生产回归与 test-only fixture 的独立分类

GDB 证明初始 `6875776f` 引入的共享 `result` 赋值可让 refresh OK 覆盖 FAILED sentinel，使只读 world trace 失败后仍发送 WORLD_CONTROL ACK。`320e6c212e9af7fc1f07e552137f030fc2ba4117` 使用独立 `refresh_result`，成功保留 sentinel、失败在 controls 前返回；`agent-915` 确认 ADDRESSED。`remote_auth` **1/1 PASS（5.28 秒）**，实际 `first=FAILED second=FAILED applied=1 acks=0 errors=0`，修复前同一路径为 `acks=1` 并 RED。这是生产 ACK 回归修复。

另一组 full-suite projectile 失败为 `projectile_blocked=1` 和缺 RETIRE，原因是 forward-only fixture 的 shooter 在 tick 208 仍下落并离开战斗区域。Test-only `fd244292e3351ed04729e9dce5189dda1838bda1` 只把既有 `core_app_remote_fire_view_server.scenario` 用于 `test_core_app_network_remote_projectile_production`，保留最初 25 个 W-held input states 和全部生产断言，siblings 注册不变。受控 A/B 得到 spawn/SHOT/DAMAGE/RETIRE 和 `projectile_blocked=0`；`agent-916` 确认 fixture stabilization 合理。production+siblings **4/4**、changed test **20/20（5.33 秒）**、Snowflake ASan+UBSan **1/1（0.75 秒，无诊断）**。这不是生产 projectile 修复，也不扩大本 parity 条目的 projectile 证据。

### 完整代码 HEAD 验证与未交付门禁

此前 Controller 在 clean committed code HEAD `fd244292e3351ed04729e9dce5189dda1838bda1` 完整构建并运行未过滤 CTest：**684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（234.70 秒）**。四个 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。`test_core_app_contract_compat`、`test_core_app_naming_contract`、`test_source_encoding` **3/3 PASS（49.35 秒）**；`git diff --check` 与 `git status --short` 干净。Task 2 Step 2 whole-slice/scoped reviews 与 Step 3 code-HEAD verification 完成。

一次中间 full run 另有 `test_core_app_network_remote_input_fire_sequence` 缺 damage event，孤立 rerun 通过；与此前 246/255 turn sample 一起保留，不宣称所有网络时序敏感性消失。可选 clone/replace/trace failure-injection、reset-filter/drain hardening 和预存 vendored-Lua `tmpnam` 警告继续 deferred/pre-existing。

Step 4 最终 documentation-HEAD 完整门禁与 Step 5 push/remote identity 尚未执行。当前 `--connect` 无 renderer/render loop，无 GPU、完整 CryENGINE parity、任意延迟、动态 Cry、原生平台、跨机或 CI 结论；长期完整 parity 继续 active。


## 2026-12-18：turn direction ratio 测量修正与最新 code-HEAD 门禁

`6ea4ebe` 的至少 255 samples、indices 0/254 是保留的 bounded-window 历史。最终 documentation-HEAD full gate 以 `only 144 rotated forward frames; need 255` 失败时，轨迹却为 x `0.984343588 -> 13.0454912`、z `0.0105429534 -> 1.51818609`（约 8:1，`moved_x>5`）。其 `moved_x=12.061147612`、`abs(moved_z)=1.5076431366`，因此 `2 * abs(moved_z)=3.0152862732 < moved_x`。固定窗口本身仍依赖连接时长，不是有效方向 oracle。

Test-only `4757c8a4b1bc71dba1fdd6971d4d9b6e4c2fe201` 将当前合同改为至少 **8** 个 rotated samples、first/last full-trajectory `moved_x>5` 和直接 **`2 * abs(moved_z) < moved_x`**，保留所有 rotated/no-unrotated wire 断言。`agent-917` 确认 ADDRESSED、无新破坏。这是测量修正，不是生产改动或削弱方向要求。普通 turn/level **2/2（0.58/0.62 秒）**、turn **20/20（12.92 秒）**、Snowflake ASan+UBSan turn/level **2/2（0.94/0.79 秒，无诊断）**。

Controller 随后在 clean committed HEAD `4757c8a4b1bc71dba1fdd6971d4d9b6e4c2fe201` 完整构建并运行未过滤 CTest：**684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（227.91 秒）**。四个 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。三项最终 contracts **3/3 PASS（48.18 秒）**，diff/status 干净，Task 2 Step 3 在该最新 code HEAD 完成。

Prediction mirror、tuple trace、`refresh_result`、stable projectile fixture 和此前 gate 证据不回写。中间 fire-sequence 缺 damage、246/255 turn sample 和其它时序观察继续保留，不宣称所有网络时序敏感性消失；可选 failure-injection/reset-drain hardening 与预存 tmpnam 警告保持 deferred/pre-existing。

Step 4 最终 documentation-HEAD 完整门禁和 Step 5 push/remote identity 仍 PENDING。当前 `--connect` 无 renderer/render loop，无 GPU、CI、动态 Cry、原生平台、跨机或完整 CryENGINE parity 结论，长期 parity 继续 active。


## 2026-12-18：Lua scalar/path/debug NUMBER 的 canonical f32

参考 `CryCommon/IScriptSystem.h:101-124` 的 `ScriptAnyValue::number` 为 float，`ScriptSystem.cpp:1561-1563,1617-1621` 在 `ToAny` 两个分支把 `lua_tonumber` 转为 float，`ScriptSystem.cpp:1511-1513` 的 `PushAny` 再压入存储 float。Break 当前在五个既有边界对齐该 host representation：`break_lua_push_value` 的 `(lua_Number)(f32)value->as.n`、`break_lua_take_value` 的 `(f64)(f32)lua_tonumber(L, idx)`、`break_lua_set_number_impl` 的 `(lua_Number)(f32)ctx->value`、`break_lua_get_path_value_impl` 的 `(double)(f32)lua_tonumber(L, -1)`、`break_lua_debug_local_value` 的 `(f64)(f32)lua_tonumber(L, index)`。setter 同时覆盖模块全局与既有模块表字段，scalar 同时覆盖 named/pinned 参数与结果；path 中间遍历仍 raw/table-only。

这是 source-derived host representation 对齐，不是动态 Cry 或全部 typed overload/debugger 行为声明。公开 `BreakLuaValue.as.n`、`BreakLuaDebugValue.as.n` 仍为 `f64`，`BreakLuaPathValue.number` 和 setter 参数仍为 `double`，只保存 canonical f32 的精确加宽值；布局、enum、签名与错误合同不变。前文 2026-12-17 表 NUMBER 节的 scalar/path f64 文字是当时历史，当前合同以本节为准。既有表 NUMBER 两个转换点未重写，scalar fallback 复用上述 scalar 路径。

独立手算期望 `16777217.0 -> 16777216.0`、`0.1 -> 0.100000001490116119384765625`、`-16777219.0 -> -16777220.0` 直接写入测试；`0.1f = 13421773 × 2^-27`，两个整数遵循 f32 ties-to-even，f64 widening 不二次舍入。Task 1 `0da34ef10b045a517785af662fd640285fc4bda4` 实测 **38/1 RED → value 39/39、table 14/14**；Task 2 `cee81909759cbca9a440766c2c8281c785cbb47f` 实测 **28/1 RED → module 29/29、value 39/39**。Task 2 fix `c77de1ea45bebeb919b709183e1ade12b8e22a7e` 以 chunk raw `literal_fraction = 0.1` 在 setter 前直接读取 path，path-only mutation **28/1**、恢复 **29/29、39/39**，使 raw path 转换不能被 setter 预先规范化掩盖；raw VM probes 本身未改。

Task 3 `6bace1e1596cb4be04309041f8cbfce2a3f2ad9f` 的最初 `inner(value)` host-input fixture 在旧代码意外 **10/10**，因为 Task 1 已在 debug pause 前规范化 host 参数，该测试对 debug cast 无效。当前无 host 参数的 `raw_number` fixture 在 chunk 内执行 raw `local value = 0.1`，于赋值后的 `return value` 断点检查真实 local，得到 **9/1 RED**；local 和 returned NUMBER 都要求 `0.100000001490116119384765625`，随后普通 direct **39/39、14/14、29/29、10/10、4/4、40/40、149/149**（value/table/module/debug/handle/editor/core_app_runtime）及 focused CTest **7/7**。

Task 4 Stage A 在 Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、实际 `-fsanitize=address,undefined` 的 `build-aoi-asan` 重建七目标，以 leak detection 和 UBSan halt-on-error 顺序运行，以上七组同为 **285/285**，无 sanitizer/leak 诊断。production `libbreak_lua.a` 经 `nm -A -g --defined-only` 不含 `break_lua_test_lua_state`/`break_lua_test_userdata_ref_count`，test archive 正对照包含二者；既有 `tmpnam` linker warning 仅为 pre-existing。

frame `dt`/`delta_seconds`、raw VM probes、ECS/config binding records、legacy `script_lua`、table keys、vector/raw diagnostics、core_app scene/physics 数值、其它 numeric protocols、网络和 Snowflake 均未改变。证据等级为 **source-derived + unit/focused/sanitizer**。

Whole-slice review（2026-12-20）返回 **With fixes**：无 Critical，一项 Important、一项 Minor。Important 是 named/pinned `echo` 结果会被返回端 take 规范化，只移除 scalar push cast 时原测试仍绿；修复在既有 scalar 测试中加入 chunk `capture(value)`，以未改动的 raw VM probe 直接观察 Lua 实际收到的 named 与 pinned 参数。仅移除 push cast 得到 **38/1**（失败在 raw captured 值），生产文件逐字节恢复（SHA-256 `85df5ae0e7e16106c73bce0bf58cdf50bcdcc438891938c536262930a245f32c`）后 value **39/39**、table **14/14**；Snowflake+ASan+UBSan 的 value 目标重建后 **39/39** 且无 sanitizer/leak 诊断，前述七程序 **285/285** 未因这一 test-only 变更重跑。Minor 是两处新引用目录由 `CryScriptSystem/IScriptSystem.h` 更正为已核实的 `CryCommon/IScriptSystem.h`。fix wave 不含生产改动。全新独立 reviewer `agent-926` 的 scoped rereview 判定两项均 **ADDRESSED**、无新破坏，可进入最终全量门禁；复审未自行执行 push-only mutation，38/1 为 controller 实测。Step 4 完整门禁已在 code HEAD `1a04f1af` 实际通过：未过滤 CTest 为 **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（485.59 秒，`-j3`）**；四个 skip 精确为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。随后 `test_core_app_contract_compat`、`test_core_app_naming_contract`、`test_source_encoding` **3/3 PASS（47.21 秒）**；build、ctest、contracts 退出码均为 0，`git diff --check` 与 `git status --short` 干净。 该结果之后已在最终 documentation HEAD 复验并交付：最终 documentation HEAD `2b47fb9a34b154fcc4e65c68f399f4f328ca9534` 上复跑同一组命令：build、ctest、contracts 退出码均为 0，未过滤 CTest **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（459.35 秒）**，四个 skip 不变，三项合同 **3/3 PASS（46.57 秒）**，门禁后 HEAD 未变。`git fetch origin` 后领先 `origin/master` 10 个提交、落后 0 个；`git push origin master` 退出码 0（`2676320c..2b47fb9a`）；再次 fetch 后工作区干净，本地与 `origin/master` 均为 `2b47fb9a34b154fcc4e65c68f399f4f328ca9534`，左右计数 **0 0**。 没有动态 Cry、原生 Windows/macOS、真实 GPU 或完整 CryENGINE parity 的新声明，长期目标继续 active。没有动态 Cry、原生 Windows/macOS、真实 GPU 或完整 CryENGINE parity 的新声明，长期目标继续 active。


## 2026-12-20：远端视角俯仰的站立/蹲伏/趴下限制

参考 `CPlayerRotation::GetStanceAngleLimits`（`PlayerRotation.cpp:146-173`）：站立与蹲伏 −80°..80°，趴下 −35°..45°，梯子 −40°..80°，抓重物把下限抬到 −35°，之后 `g_proneAimAngleRestrict_Enable` 再按物理圆柱收窄趴下下限；`ClampAngles`（`PlayerRotation.cpp:465-480`）夹 `currentViewPitch + m_deltaAngles.x`，`OnActionRotatePitch`（`PlayerInput.cpp:1059-1078`）本身不夹取，鼠标增量每帧清零（`PlayerInput.cpp:773`）。

Break 现在在客户端集成点对齐站立/蹲伏/趴下三项（`engine/apps/core_app/core_app_remote_input.c:38-42,48-79`）：常量 `CORE_APP_REMOTE_VIEW_PITCH_STAND_LIMIT`（80°）、`CORE_APP_REMOTE_VIEW_PITCH_PRONE_UP_LIMIT`（45°）、`CORE_APP_REMOTE_VIEW_PITCH_PRONE_DOWN_LIMIT`（−35°），弧度；姿态由本 tick 求值的 held `crouch`/`prone` 决定，按参考 crouch-first 顺序：先 `crouch`，再 `prone`，否则站立。参考 `FigureOutStance`（`Game/GameDll/PlayerInput.cpp:779-792`）先测 `ACTION_CROUCH` 再测 `ACTION_PRONE`，`OnActionProne`（`:1229-1262`）不清 `ACTION_CROUCH`，所以蹲伏与趴下同时按住保持蹲伏范围（±80°），单独趴下才收窄到 −35°..45°。本段此前的“趴下优先于蹲伏，与 `core_app_simulation_intent` 相同”已被 2026-12-20 的 crouch-first 更正取代；`core_app_simulation_intent` 自身仍是 prone > crouch > stand，只喂武器散布，是本切片外的 open item，未改动。夹取作用于已存俯仰加本 tick 增量：收窄姿态把已存俯仰拉回最近的合法值（+80° 在只剩趴下、蹲伏已松开后 → +45°，无鼠标输入；二者同时按住期间保持 +80°），松开姿态不移动已在更宽范围内的俯仰（−35° 保持 −35°）。固定 ±80° 的旧宏已删除。

未改变：偏航积分、`0.00333 × 45` 比例、`cl.invert_mouse`、公开 `core_app_remote_input_view_pitch` 签名与单位、组件 19/20 编码、BRCF 布局、Snowflake 和网络代码；服务端组件 20 合并门仍是 Break 自己的固定 ±80°（`|值| ≤ 14564`），参考服务端不夹取俯仰，这是既有差异且未改。

实测（2026-12-20 crouch-first 更正后）：测试 `view_pitch_clamps_to_the_prone_limits_and_reclamps_on_stance_change`（`engine/tests/test_core_app_remote_input.c:877-932`，fixture `engine/tests/data/core_app_remote_view_pitch_stance.scenario`）Task 3 RED **27 passed / 1 failed / 28 total**（更正前，先改测试期望、夹取仍是 prone 优先，失败在二者同时按住的期望 `test_core_app_remote_input.c:902: fabs(pitch - stand) < 1e-9 is false`），GREEN（`d64af166`）`test_core_app_remote_input` **28/28**、`test_core_app_actions` **4/4**，相关 CTest 选择 17/17、注册数 684 不变；Task 4 Step 1 Snowflake+ASan+UBSan（`build-aoi-asan`，`BREAK_ENABLE_SNOWFLAKE=ON`，Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，`ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`）在更正后的代码上重建两个目标并运行，**28/28** 与 **4/4**，退出码 0，无 sanitizer/leak 诊断。切片最初一轮（prone 优先版本）的 RED 为 27/1、失败在 `test_core_app_remote_input.c:900`，属于已更正的历史。

未实现：梯子下限、抓重物下限、趴下圆柱限制，因为 Break 的远端客户端没有梯子、持物或 `raise_distance` 状态；参考的姿态状态机与有效性守卫（`Player.cpp:1298-1310`）也未实现，Break 在集成点只读本 tick 的 held 动作、没有既往姿态状态。证据等级为 source-derived + unit/focused/sanitizer；不含姿态状态机、胶囊、动画、移动速度、服务端姿态、渲染相机、动态 Cry 对照、跨机或原生 Windows/macOS 验证，长期 CryENGINE parity 目标继续 active。

**完整门禁（2026-12-20）**：在 `a44bcd8d` 上首跑失败——未过滤 CTest 为 684 项中 4 项失败（452.05 秒），三项合同中 2 项失败；失败项为 `test_core_app_checkout_attributes_dangling`、`test_core_app_naming_contract`、`test_core_app_contract_compat`、`test_core_app_ctest_config_contract`。门禁日志显示单一原因：本切片在 `core_app_remote_input.c` 的两处注释里写了参考源文件名，而 `core_app` 中性角色命名合同禁止 `core_app` 源码出现旧角色词；不是时序失败，也不是既有缺陷。`8e552312` 把两处注释改为引用参考函数名 `GetStanceAngleLimits` 与 `FigureOutStance`（仅注释，合同与测试未改）；`d660def8` 改写了计划 Task 5 段落里一处引用合同 CJK 违禁词的句子。全新独立评审 `agent-936` 核验该修复波：生产改动仅注释、去注释后的对象代码与基线逐字节相同、扫描范围内无违禁词、合同通过、无新破坏。在 `d660def8` 上复跑：构建退出码 0，未过滤 CTest **684 项全部通过、0 失败（570.04 秒）**，4 项按配置跳过，三项合同 **3/3（54.30 秒）**。本段改变了文档 HEAD，推送前在该 HEAD 上再跑一次完整门禁，其结果不在仓库内回写。


## 2026-12-20：连续两发夹具的第二发边沿移至 tick 90

`CRY-NETWORK-REMOTE-SPREAD-SEQUENCE-001` 对应的客户端夹具 `engine/tests/data/core_app_remote_fire_sequence.scenario` 只移动了第二发边沿：tick 80 的按下与松开改为 tick 90。tick 55 的视角输入、tick 60 的第一发边沿和 tick 400 的 quit 不变。

没有放宽任何断言，也没有改动生产代码：检查器 `engine/tests/test_core_app_remote_fire_spread.py`、它的 driver、共享服务端 scenario、bindings 和 CMake 注册都相同。测试仍要求两个不同的权威发射 tick 且二者之间至少有一个 idle tick、八事件顺序、seeded 散布值和继承速度。

Task 1 的执行证据：注册测试顺序运行 **60/60** 通过；三个并行 worker 的 **36/36** 通过，并且这 36 次里两个请求的 `view_tick` 都不相同（最小间隔 9 tick）；共享同一服务端 scenario 的四个测试 **4/4** 通过；注册测试数保持 684。

旧间隔失败的原因：客户端只把 scenario 事件应用到已呈现的快照帧为止，连接早期的帧很稀疏，20 tick 的间隔下两个边沿有时被应用在同一帧里。这些运行中服务端在同一 tick 或相邻 tick 发射了两个弹丸，共享的 event id 交错，检查器拒绝该次运行。这些运行里的生产行为是正确的。

残余风险：如果 tick 60 之后的第一帧在 tick 90 或更晚才到达，两个边沿仍可能合并；Task 1 的 36 次与任务前的 60 次候选测量中都没有出现。这样的运行会在检查器里显式失败，不会被静默接受。

本切片只改一个测试夹具。切片级独立评审已完成：whole-slice 评审返回 Ready to merge: Yes，无 Critical/Important，六项 Minor，其中三项文档问题已修复，修复波经 scoped 复审逐项核验。完整门禁在包含本切片的 `6864fd19` 上通过：未过滤 CTest 为 **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（503.94 秒，`-j3`）**，四项 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，随后三项仓库合同 **3/3 PASS（56.04 秒）**。本段改变了文档 HEAD；推送前在该 HEAD 上再运行一次完整门禁，其结果不在仓库内回写。远端交付尚未执行。


## 后续（2026-12-23）：simulation 的 crouch-first 对齐

`core_app_simulation_intent` 不再使用 prone-first。`029f58c3` 将其 stance 选择改为 **crouch > prone > stand**，对应参考 `FigureOutStance` 的顺序；`OnActionProne` 不清 `ACTION_CROUCH`，所以同时按住返回 CROUCH。该修正与 2026-12-20 的远端视角夹取使用同一姿态顺序，但只改变武器散布的输入，不扩展到姿态状态机、动画、胶囊或网络协议。

TDD 证据：旧生产代码在更正后的 both-held 用例上为 **153 PASS / 1 FAIL**，最小修改后 runtime、weapons、projectile、core_app combat **4/4 PASS**；Clang ASan+UBSan **4/4** 无诊断；完整普通 CTest **619 项 = 615 PASS + 4 个既有条件 SKIP + 0 FAIL**。本切片不预写远端 CI 或完整 CryENGINE parity 结论。


八项活动additive容量修复后证据再生成（2026-12-31）：原始19轮包未改写，历史完整保留在 `build-animation-eight-active-additive/task2-mutations-pre-capacity-fix/`；再生成前current-file验证为 **19 stale-hash findings**。新 `task2-mutations/` 基于 `9f17d121b2a97fc49f5d35f0aca690bd1ff2e606` 和 `g_clips[9]`，`engine/src/animation/animation.c` SHA-256为 `e6832339bf876eb8580a25ec6f174289f28924e2ea16e25be2406d28e8b8a751`，`engine/tests/test_animation.c` 为 `0f3ac306e1d4531e58795c5fb9d94df828dd9a18a05d07d8e47ce2c705b30530`。无 `--only` 过滤重跑19轮（55.02秒）均取得目标RED、CTest exit 8、PASS-control 188/188并精确恢复；当前validator输出 `validated_classes=13 validated_rounds=19 exclusions=9 findings=0`，34项自测（33项负向及1个有效fixture）全部OK。当前证据保留在 `build-animation-eight-active-additive/task2-mutations/`。


## 2026-12-31：repeat-last-key 当前合同证据

`CRY-ANIM-REPEAT-LAST-KEY-001` 对应生产 `c28becc788c7467df19921cf45e60386f2a32ac3`。Break以逐层显式opt-in提供 `repeat_last_key` 与当前项 `repeat_count`，默认false/0；正向严格越过非循环正duration尾端保持最后key，反向严格越过首端保持第一key并锁存1，恰好端点不锁存。loop优先清count；普通FIFO及活动transition旧尾端保持，fade-out/transition weight=0仍释放；play/stop/提升/crossfade/locomotion清count并保留配置。零/负duration、缺失clip、零speed/dt不虚构完成，公开定长布局变化要求整体重编译。

七项新测试和八类18个有效定向变异轮覆盖API默认/原子性、正反向、loop、visible/zero-weight FIFO、fade-out、transition旧尾端与weight=0、play/提升、三种crossfade、两层locomotion、setter/default及精确/无效duration。每轮目标RED后四文件SHA-256精确恢复；最终animation **195/195**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，生产与正式测试diff为0。合同-only RED只有缺第103行一个finding，输出 **102 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **103 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **103 rows + 0 findings**。证据在 `build-animation-repeat-last-key/task3-mutations/`。

本项证据等级仅为source-derived + unit/CTest；未运行动态Cry参考差分、完整CTest、sanitizer、fuzz、archive、Task 4或远端门禁。**repeat-last-key已交付；start-after仍开放**。Cry非零层自动flags默认策略、独立per-animation flags、deferred queue、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity保持开放，Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 2026-12-31：内联 start-after 当前合同证据

`CRY-ANIM-START-AFTER-001` 对应生产 `467d227be51e3ebbfdbcec4030fc1aa6e8dc9b27`。Break以 `queued_start_after` 和 `anim_layer_queue_start_after` 交付当前项后的第一个内联pending后继：它计queue_count、不计active_count，time/priority/event冻结；前项loop或已有非零repeat_count时，下一次evaluate帧首激活。本帧刚形成count不提前激活，loop避免永久等待，激活后清count不退回；无repeat非循环前项到尾按普通FIFO提升新队首。普通FIFO、即时transition、重复start-after、fade/mode/crossfade原子冲突，play/stop/locomotion清理，旧无delay与活动tail保持，ADDITIVE复用neutral-seed/shaping。公开布局变化要求整体重编译。

六项新测试与Task 2十类 **24** 个有效定向变异轮覆盖上述行为；每轮build成功并取得命名animation RED/exit 1，三项CTest exit 8，locomotion **10/10**、AIM **5/5**保持PASS。每轮diff、原始输出/退出状态、PASS不变量和四文件SHA-256恢复证据在 `build-animation-start-after/task2-mutations/`；最终animation **201/201**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，生产与正式测试相对Task 1 diff为0。稳定anchor `L->queued_start_after &&` 仅由该Task 1提交首次引入；合同-only RED只有缺第104行一个finding，输出 **103 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **104 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **104 rows + 0 findings**。

本项证据等级仅为source-derived + unit/CTest；未运行动态Cry参考差分、完整CTest、sanitizer、fuzz、archive、Task 3完整门禁或远端验收。**内联start-after后继已交付；tail链start-after与通用逐动画flags仍开放**。start-at-keytime、idle/move flags、deferred queue、Cry自动flags默认策略、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity保持开放，`g_clips[9]`、Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 2026-12-31：内联 start-at-keytime 当前合同证据与 anchor 修正

`CRY-ANIM-START-AT-KEYTIME-001` 对应生产 `b2a5a79d97138a0aaab4e2186932bfadf9f75157`。Break以 `queued_start_at_keytime/queued_keytime` 和 `anim_layer_queue_start_at_keytime` 交付当前项后的第一个内联pending后继：queue_count包含它而active_count不包含，time/priority/event冻结。帧首物化后继keytime seek，前项归一化 `atnew` 与 `atold=atnew-0.000001f` 仅在 `atold<key && atnew>key` 时激活；精确等于、大步进和反向不命中。激活后从keytime位置推进time/event/TRS，无repeat非循环前项到尾按FIFO提升并保留time3。普通FIFO、即时transition、start-after、重复keytime、fade/mode/crossfade和活动tail冲突原子拒绝，play/stop/locomotion清理，ADDITIVE复用neutral-seed/shaping，旧start-after/no-delay不变。公开布局要求整体重编译。

六项新测试与Task 2十类 **24** 个有效变异轮覆盖上述行为；每轮build成功并取得命名animation RED/exit 1，三项CTest exit 8，locomotion **10/10**、AIM **5/5**保持PASS。逐轮diff、原始输出/退出状态、RED/PASS目标和四文件SHA-256恢复证据在 `build-animation-start-at-keytime/task2-mutations/`；最终animation **207/207**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，生产与正式测试相对Task 1 diff为0。合同-only RED只有缺第105行一个finding，输出 **104 delivered + 14 open + 32 kept + 9 documents + 1 finding**。

其后误选不存在的 `&&` anchor形式，两半各出现一次literal-not-found finding；根因是文档anchor选择错误，并非生产行为缺失。现统一采用实际稳定条件 `if (L->queued_start_at_keytime) {`，pickaxe仅返回Task 1 `b2a5a79d97138a0aaab4e2186932bfadf9f75157`；更正后树半 **105 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **105 rows + 0 findings**，生产、正式测试、四文件hash和两个validators未改。内联keytime已交付；**空层首项keytime seek、tail链start-after/keytime和通用逐动画flags仍开放**。idle/move、deferred queue、Cry自动flags默认策略、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity保持开放，`g_clips[9]`、Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 2026-12-31：空层首项 initial keytime 当前合同证据

`CRY-ANIM-INITIAL-KEYTIME-001` 对应生产 `11e80d363091a532babf90c3d9a825330d9aa83d`。空层start-at-keytime复用play建立立即active的首项，`has_queued_clip=false`，queue_count/active_count均为1；独立 `initial_keytime_pending/initial_keytime` 与queued后继隔离，不进入delay/transition计数。非空层仍走queued keytime，start-after与无delay首项保持initial=false/0。首次evaluate仅物化一次 `keytime*当前正duration` 并清pending/value，后续从key位置推进；`prev_time` 在物化后取得，dt=0只采样key姿态而不伪造pre-key事件，正dt只发实际跨过的key后事件。key=0/1及repeat端点沿用既有规则。

缺失clip或duration<=0保持time=0并消费pending，后续有效clip不继承陈旧seek；ADDITIVE首项复用neutral-seed，基层6加delta 2得到8，随后为8.25。公开play/fade-in/普通提升、stop、instant crossfade、gradual fade_done、跨层旧fade提交及locomotion primary/secondary均清initial；未提交fade的from clip仍可物化，tail capacity和repeat配置保持。两个公开字段改变定长 `AnimationLayer/AnimBlendState` 布局，所有调用方必须整体重编译；最终构建覆盖core_app和 `test_public_api_cpp20`，`g_clips[9]`未变。

四项新测试与Task 2六类 **20** 个有效变异轮按类 **2/2/3/2/7/4** 覆盖上述行为。每轮build成功并取得命名animation RED/exit 1，三项CTest exit 8，locomotion **10/10**、AIM **5/5**及其CTest保持PASS。逐轮diff、原始输出/退出状态、RED/PASS目标和四文件SHA-256恢复证据在 `build-animation-initial-keytime/task2-mutations/`；一个同时改变普通no-delay的宽泛inactive探针被排除并保留。最终animation **211/211**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，生产与正式测试相对Task 1 diff为0。ADDITIVE neutral-seed轮的新首项用例因通道覆盖seed保持PASS，由既有未寻址骨骼用例取得目标RED。

稳定anchor `if (L->initial_keytime_pending) {` 仅由Task 1首次引入；合同-only RED只有缺第106行一个finding，输出 **105 delivered + 14 open + 32 kept + 9 documents + 1 finding**。同步文档后树半 **106 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **106 rows + 0 findings**。本项证据等级仅为source-derived + unit/CTest，完整Task 3门禁、动态Cry参考差分和远端验收未执行。**空层首项keytime seek已交付；tail链start-after/keytime和通用逐动画flags仍开放**。idle/move、deferred queue、Cry自动flags默认策略、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity保持开放，Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 2027-01-01：keytime边界修正

循环时钟零位移不再取模，initial/FIFO looping的key=1在dt=0不再伪回绕。start-at-keytime保留严格近端比较：反向整段跨越不命中，但帧首已在窗口内时即使负speed也命中。缺失/非正duration的initial-keytime不seek并清pending，time=0仅为已验证的首次dt=0，正dt沿用旧时钟。本段取代上文相应无条件简写，不新增能力delivered行。
