# Aspect 迁移 automatic-encoder 直接探针设计

日期：2026-12-26

## 目标与边界

补齐 `2026-12-26-aspect-identity-migration-design.md` 终审保留的 Minor：用公开 API 直接验证非零 automatic-encoder 历史在迁移失败时完整保留、成功时在新 handle 上清零。当前代码检查未发现实现缺陷；本切片首先是覆盖补强，只有探针揭示真实缺陷才修改实现。

不改变公共 API、BRA1/BRA2 字节、epoch 规则、AOI/Session 编排或 Snowflake。不实现自动迁移、跨 Store/World、多连接协调或共享 live World；不新增 CTest 注册项或状态台账交付行。

## 方案比较

### 采用：公开 API 直接探针

复用现有迁移 fixture，通过 `break_aspect_encode` 产生真实 automatic high-water/hash，再用只读的 `break_aspect_encode_with_epoch` 生成控制包。断言完整包字节、返回值和 apply 结果，既观察 epoch 顺序，也观察相同 epoch 的 hash 冲突判定。

优点是不增加 test-only getter、不依赖私有结构布局，并直接覆盖调用方可见行为。

### 不采用：增加私有状态 getter

直接读取 `encoder_epoch/hash` 虽然断言较短，却扩大测试专用接口并把测试绑定到内部表示。公开重放和下一包结果已能区分这些状态，不值得增加表面。

### 不采用：只增加 AOI/Session 测试

AOI scheduler 使用自己的显式 per-attempt epoch，无法替代 automatic wrapper 的直接覆盖。真实 Session 的既有迁移验收保持不变。

## 探针设计

### 建立非零历史

在迁移 fixture 的远端对象上，把 health 恢复为已应用 baseline 中的值，然后：

1. 自动编码相同 baseline，得到 epoch 1，并与既有 BRA2 baseline 完整比较；
2. 自动编码 DORMANT，得到 epoch 2，保存完整包作为后续重放控制；
3. 不在本地 apply 自动包，record epoch 保持 1，active mask 和 value revision 只由明确的本地 setter 改变。

### 成功后清零

同槽 gen1→gen2 和异槽 replacement 分别执行。异槽目标在 retire 前也建立非零 automatic 历史，证明清零目标槽残留而非只清 source。

迁移成功后设置新 health，第一次自动 baseline 必须与显式 epoch 1 控制包逐字节相同，apply 返回 OK，record epoch 为 1。若旧 high-water 被搬入，自动编码会生成更高 epoch 或被 hash 检查拒绝，测试必须失败。旧 source 包继续 STALE。

### 失败后保留

先给 source 建立 epoch 2 历史，再分别触发同槽错误下一代和异槽 used-target 拒绝；used target 自身也建立非零历史。

每次失败后：

- 用显式相同 epoch 重编码最近自动包，必须 OK 且逐字节相同，证明 high-water/hash 未丢失；
- 下一次自动编码必须使用严格下一 epoch，并与显式控制包一致；
- source/target 身份、health、active mask、value revision、record epoch 和 schema hash 保持既有测试规定的值；
- 旧 BRA2 重放/冲突语义不变。

```mermaid
sequenceDiagram
    participant T as Direct test
    participant S as Aspect Store public API
    T->>S: automatic baseline + DORMANT (epochs 1,2)
    alt migration rejected
        T->>S: migrate_identity(invalid target)
        S-->>T: STALE or REJECTED, no writes
        T->>S: explicit replay(epoch N) + automatic next
        S-->>T: identical replay; epoch N+1
    else migration accepted
        T->>S: migrate_identity(valid target)
        S-->>T: OK; fresh target
        T->>S: set new value + automatic baseline
        S-->>T: BRA2 epoch 1; apply OK
    end
```

## TDD 与验收

先运行未改代码的 direct 基线，再提交上述探针。若正确实现直接 GREEN，如实记录“覆盖缺口无生产 RED”，随后仅临时变异：

1. 在 `initialize_migrated_object` 中保留目标 automatic epoch/hash，成功探针必须 RED；
2. 在迁移拒绝分支临时清 source/target automatic 历史，失败探针必须 RED。

逐次恢复并核对源码哈希，再运行 GREEN。变异不提交，不把测试敏感性实验描述成真实缺陷。

预期 direct 从 **28** 增至 **30**，focused 仍 **5/5**，CTest 注册总数不变。运行 Clang ASan+UBSan+LSan focused、纯库 TSan direct/replication、未过滤 OpenGL/fuzz CTest、fuzz label、七项合同、两个台账半边和最终 HEAD archive。全部通过后普通推送并记录实际远端结果；取消、skip 和 NOT RUN 分开写。

## 文档与状态

在现有网络/AOI 设计和缺口日志追加探针证据，`docs/Implementation_Status.md` 记录真实命令、计数和变异结果。既有交付行继续锚定 `2591fbec`，台账仍 **70 delivered + 14 open + 32 kept**。自动/跨 World 迁移、多连接协调、共享 live World、QNX、`#326` 和完整 CryENGINE parity 保持开放。
