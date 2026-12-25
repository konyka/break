# Aspect AOI Real 两阶段退休设计

日期：2026-12-26

## 目标

为 `BreakAspectReplication` 增加显式、可重试的权威 Real 对象退休原语。退休必须先从 AOI 删除并阻止旧 AOI 结果重新引入对象，再让已经收到 baseline 的连接通过既有 sync 路径收到 DESTROY；只有全部相关 Ghost 清理后，才退休本地 Store generation 并释放 Real 槽位。

这是后续显式跨 handle 持久身份迁移的生命周期前置能力，不是迁移本身。

## 为什么需要本切片

当前只有 `break_aspect_object_register`，没有对应注销/退休接口。直接调用 Store 的 `break_aspect_object_destroy` 会留下：

- spatial index 中的 Real 条目；
- replication 的 Real/record epoch；
- 每连接 Ghost/baseline/dirty/pending-leave；
- 远端 active aspect 和持久身份。

因此不能通过一个简单的 Store“改 id/删对象”API安全实现迁移。

## 方案比较

### 采用：两阶段退休，复用 sync/pending-leave

`retire` 先标记 retiring 并安排控制记录，后续每次 sync/disconnect 尝试推进和完成。发送失败、带宽不足和断线都有明确边界，运行路径不分配内存。

### 不采用：retire 内立即向所有连接广播

一旦前一连接发送成功、后一连接失败，就无法原子回滚；还会绕过每连接预算、分片和 pending-leave 规则。

### 不采用：只包一层 Store destroy

实现最短，但会造成上述 AOI/Ghost/远端悬挂，不能作为迁移基础。

## 公共 API

在 `break_online_aspect_replication.h` 增加：

```c
BreakRuntimeError break_aspect_object_retire(
    BreakAspectReplication *replication, BreakOnlineHandle object);
bool break_aspect_object_retirement_pending(
    const BreakAspectReplication *replication, BreakOnlineHandle object);
```

`retire` 规则：

- 非 owner 返回 REJECTED；非法 handle 返回 INVALID；未知、已最终退休或 generation 不匹配返回 STALE。
- 首次对 active Real 调用：从 spatial index 删除，标记 retiring，安排每连接收尾，返回 OK。
-  retiring 期间重复调用同 handle 幂等返回 OK，不重复安排或发送。
- 没有可见 Ghost 时可以立即完成；否则 pending query 为 true，直到后续 sync/disconnect 完成。
- spatial index 删除意外失败返回 FAILED，保持调用前状态。

`retirement_pending` 只在 owner、handle 合法且对应 Real 正在 retiring 时返回 true；NULL、非 owner、非法、未知和已完成情况均返回 false，不修改状态。

## Real/Ghost 状态

`AspectReal` 增加 `bool retiring`。

开始退休时：

1. `break_spatial_index_remove(index, entity_id)` 成功后才继续；
2. `real->retiring=true`；
3. 对每个已连接 Ghost：
   - 已发送 baseline：把 `pending_leave` 设为 `BREAK_ASPECT_DESTROY`。若原 pending 是 DORMANT，必须升级为 DESTROY；
   - 尚未发送 baseline：直接清零，不为不可见对象发送控制记录；
4. 扫描是否可以立即最终完成。

`find_real_id` 不再向 AOI enter/stay/leave 返回 retiring Real；pending-leave 循环仍直接通过 Real 发送控制。普通 setter/set_flags 对 retiring handle 返回 STALE，不能增加 revision 或 dirty mask。

## 最终完成条件

一个 retiring Real 只有在所有已连接槽位中都不存在 `baseline_sent` 或 `pending_leave` Ghost 时才能完成。开始退休时已清空的不可见 Ghost 不阻塞。

最终完成：

```text
break_aspect_object_destroy(store, real->handle)
memset(real, 0)
```

Store 因而按现有规则推进 generation；之后 register 可复用槽位并得到 gen2，旧 gen1 setter/sync 不得重新生效。

完成扫描在以下位置执行：

- retire 首次调用安排 Ghost 后；
- 每次 sync 成功处理全部输入后；
- disconnect 清空该连接 Ghost 后。

若 sync 中途返回错误，不提前完成；下一次 sync/disconnect 再扫描。完成扫描不分配内存。

## 重试与每连接语义

- 控制编码、分片、预算和发送继续走现有 `publish/sync_record`。
- 预算不足：不发送、不推进 Real epoch，pending 保持。
- callback 失败：沿用既有 epoch/delta 和重试语义，pending 保持；已成功发送的连接不重复 DESTROY。
- 多连接独立推进：A 完成不妨碍 B；A 完成后再次 sync 不重复控制，B 失败或断线才决定何时最终完成。
- disconnect 清 Ghost 后可能立即使退休完成，不要求对端收到 DESTROY。
- 多个 retiring Real 可同帧按索引和预算逐个推进，最终完成互不影响。

## 线上与身份边界

现有 BRA1/BRA2 DESTROY 只清远端 active mask，不退休远端 generation，也不清 persistent id。本切片不改此语义。

因此本切片不交付：

- 远端 gen2 自动 adopt；
- live persistent id 改绑或跨 handle 自动迁移；
- 跨 World 状态导出/导入；
- core_app 自动退休或对象替换；
- 共享 live World、权威 simulation 合并或完整 CryENGINE parity。

调用方若之后要创建 gen2/迁移身份，必须在后续明确协议中处理远端 adopt、identity 和 epoch。

## 数据流

```mermaid
sequenceDiagram
    participant O as Authority owner
    participant R as AspectReplication
    participant I as SpatialIndex
    participant S as AspectStore
    participant C as Remote connection

    O->>R: retire(handle)
    R->>I: remove(entity_id)
    R->>R: retiring=true; arm DESTROY for visible ghosts
    alt no visible ghost
        R->>S: destroy(handle); clear Real
    else visible ghost
        loop each connection sync until resolved
            R->>C: existing BRFG + BRA1/BRA2 DESTROY
            C->>C: owner drain; active_mask=0
            R->>R: clear only that ghost on successful send
        end
        R->>S: destroy(handle); clear Real after last ghost
    end
```

## TDD 与验收

### Task 1：直接 Real/Ghost 生命周期

先添加编译/行为 RED，再最小 GREEN：

- 无连接立即退休、幂等、非法/stale/non-owner；
- 一个可见连接：pending、零预算、成功 DESTROY、active mask=0、最终 gen2 复用；
- 旧 AOI enter/stay 不得让 retiring Real 重新 baseline；setter 必须 STALE；
- 未见 baseline 的连接不收到控制；
- DORMANT pending 升级为 DESTROY。

### Task 2：多连接和故障

- A/B 独立 DESTROY，A 不重复，B callback 失败后重试；
- B disconnect 可完成退休；
- 多 Real 预算耗尽与后续恢复；
- BRA2 下远端身份在 DESTROY 后保留，本地 gen2 不通过旧 gen1 包复活。

### Task 3：真实 Session 与公共 API

- 真实 AUTH/AOI/BRFG/socket 先 baseline，再退休；drain 前远端值不变，drain 后 active mask=0；
- pending query 与真实发送/多连接进度一致；
- close/disconnect 的完成边界；
- C++20 public header；默认 BRA1 与既有 Session 测试不回归。

### 最终门禁

直接/真实 Session focused、Clang ASan+UBSan+LSan、纯库 TSan、完整 CTest/fuzz、七项合同、状态台账和最终 HEAD archive。独立审查无开放 Critical/Important 后普通推送；实际远端结果单独记录。

## 文档与状态

更新 `online_session_network.md`、`ecs_snapshot_replication_aoi.md`、`runtime_network.md`、`missing_capabilities.md`、`cryengine_parity_status.md` 和 `Implementation_Status.md`。新增退休能力交付行，但保留跨 handle/World 迁移与共享 live World 开放行，不将本前置能力写成完整迁移。
