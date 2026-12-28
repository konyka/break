# Animation FIFO 超 16 项性能告警设计

日期：2026-12-28
状态：已实施、独立审查并普通推送；最终本地与远端收据见 `docs/Implementation_Status.md`。
基线：`b4bb1f95590c010fc68d3b8b20e0dbf56471e891`。

## 1. 目标与参考证据

本切片只交付动态顺序 FIFO 超过 16 项后的性能诊断，不改变队列容量、顺序、所有权或求值行为。

参考固定为 CryENGINE v3.1.2 Build 1742：

- `CryAnimation/SkeletonAnim_Queue.cpp:712-718` 先 `push_back`，再读取完整 FIFO 条数。
- 同文件 `:719-725` 在 `numAnimsInQueue>0x10` 时调用 `AnimFileWarning`，因此第 17、18…次成功追加都会告警。
- 同文件 `:722-725` 的 `>0x80` 分支只有注释，没有额外运行时 fatal、拒绝或移除行为。

Break 的 `AnimBlendState` 不持有 Cry model/asset 路径，因此本项对齐队列阈值、次数、级别和队列条数消息；`AnimFileWarning` 的模型资源路径前缀不在本切片内，不能伪造。日志仍由 `animation.c` 的真实 LogRecord 提供源码位置。

## 2. 方案比较

1. **采用：成功追加后按完整逻辑条数 `LOG_WARN`。** 与参考触发点和次数一致，改动只在队列成功出口。
2. 每层只告警一次。减少日志但改变参考次数，不采用。
3. 在扩容 helper 中按 capacity 告警。capacity 不是有效条数且扩容晚于第 17 项，阈值错误，不采用。

## 3. 行为与接口

不新增公开 API、字段或 CTest 注册。现有 `anim_layer_queue_clip` 保持所有返回和状态语义。

成功追加后：

```c
u32 count = anim_layer_queue_count(state, layer);
if (count > 16u) {
    LOG_WARN("Animation-queue overflow. More then %u entries. This is a serious performance problem.",
             (unsigned)count);
}
```

- 条数为当前项 0/1、内联首待播项 0/1 与有效尾项之和，与 Cry 完整 FIFO 计数对应。
- 前两个逻辑入队路径最多产生两项，数学上不可能超过 16；尾队列成功路径必须执行上述检查。
- 日志在状态成功提交后写入；OOM、计数/字节溢出、NULL 和非法层失败不得告警。
- 第 16 项无告警，第 17、18…项每次各一条 WARN，不去重、不跨层抑制。
- 129 项及以后仍只产生同一 WARN，不新增 ERROR/FATAL，不拒绝入队。
- 保留参考文本中的 `More then`，避免无依据改写可观察诊断。

## 4. TDD 设计

先在现有 `test_animation` 添加真实 `LogSink` 测试，生产尚无告警时取得行为 RED。测试目标已链接 `core/log.c`，不需要新库、mock 或日志测试钩子。

捕获器以 `LOG_TRACE` 注册，分别统计 WARN、ERROR、FATAL，并保存最后一条 WARN 消息。测试暂时关闭 stderr，结束前移除 sink 并恢复原 stderr 设置。既有 17 项存储/推进测试只隔离 stderr，不断言日志；新测试断言真实日志行为。

单一新用例覆盖：

1. 入队至总数 16，WARN/ERROR/FATAL 全为 0。
2. 第 17 项产生一条 WARN，消息精确包含 17；第 18 项再产生一条，不能只在首次告警。
3. 在下一次需要扩容时注入 OOM，入队 false 且警告计数不变；恢复后成功入队 19，新增一条包含 19 的 WARN。
4. 继续入队至 129，成功返回且最终 WARN 总数为 **113**（17..129 闭区间），最后消息包含 129，ERROR/FATAL 仍为 0。
5. 移除 sink、恢复 stderr、destroy，确认没有遗留拥有状态。

至少实际执行并恢复四类变异：`>16` 改为 `>=16`、只在 count==17 告警、扩容失败前也告警、count>128 时额外 LOG_ERROR。分别由 16 项静默、18 项次数、OOM 静默和 129 项无 ERROR 断言判红。

最终预期 animation **83/83**、locomotion **9/9**、focused **4/4**，CTest 注册保持 **703**；旧姿态、FIFO 顺序和两个 golden 不变。

## 5. 验证与文档

完整门禁包括默认全部目标、未过滤普通 CTest、独立 fuzz、ASan+UBSan+显式 LSan、库级 TSan、七项合同、最终 HEAD archive/clean、独立逐任务和 whole-branch 审查、普通推送及实际远端收据。未运行平台不计 PASS。

同步当前文档：

- `docs/design/animation_extended.md`、`core_style_runtime.md`、`core_app_integration.md`；
- `docs/design/cryengine_parity.md` 新增 `CRY-ANIM-FIFO-OVERFLOW-WARNING-001`；
- `docs/Engine_Modules.md` 更新当前诊断与测试计数；
- `docs/cross_engine/cryengine_parity_status.md` 新增第 88 个 delivered 行；
- `docs/cross_engine/missing_capabilities.md` 当前开放边界移除“超16项性能告警”，保留模型路径上下文差异；
- `docs/Implementation_Status.md` 记录真实 RED/GREEN、变异、测试、审查和远端收据。

日期历史不改写；14 open、32 kept 和 9 个合同文档不变。不修改网络或 Snowflake pin。

## 6. 完成标准与非目标

完成必须具有：无告警时的行为 RED、真实 sink GREEN、阈值/次数/OOM/129 项覆盖、有效变异 RED 后精确恢复、完整验证、独立审查无剩余 Critical/Important、最终 HEAD 合同、普通推送和实际远端核对。禁止强推。

本切片不交付模型资源路径前缀、八项活动执行窗口、同时活动动画、delay/repeat/start-after flags、独立 transition、deferred queue、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 或完整 CryENGINE parity。长期 goal 不因此标记 complete。
