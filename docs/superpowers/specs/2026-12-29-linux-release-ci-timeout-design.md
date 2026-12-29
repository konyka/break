# Linux Release CI 时限修正设计

日期：2026-12-29

## 目标

消除 `lane-headless-linux-clang` 在完整测试仍正常推进时被作业级 20 分钟上限取消的问题，保持原有构建、测试范围和失败判定不变。

## 证据与根因

主 CI [run 52458685650](https://github.com/konyka/break/actions/runs/52458685650) 的 Linux Release 作业 `162282490759` 于 05:46:16 启动，06:06:16 在 `Test (headless suite)` 阶段取消。日志在 06:06:12 已执行到 **540/568**，已显示用例全部通过，没有测试断言失败。

作业 API 给出各阶段耗时：

- checkout：05:46:41 → 05:55:08，约 **8 分 27 秒**；
- Configure + Build：05:55:08 → 05:58:57，约 **3 分 49 秒**；
- Test：05:58:57 → 06:06:16，约 **7 分 19 秒**后被 20 分钟上限取消。

相同产品源码 `cecbf116` 的此前成功作业 `161731953438` 总耗时约 9 分 49 秒，其中 checkout 约 5 秒、测试约 6 分 30 秒。本次新增的主要耗时是 checkout 网络延迟，同时构建和测试也有正常波动。当前 `ci.yml:46` 的 `timeout-minutes: 20` 没有为这些合法耗时留下余量。

## 方案比较

### 采用：将该 lane 的时限调整为 30 分钟

只把 `lane-headless-linux-clang` 的 `timeout-minutes` 从 `20` 改为 `30`，与现有 MSVC 和 MinGW 重型 Windows lane 的时间预算一致。测试命令、headless 排除标签、失败重跑、证据收据和产物上传全部保持原样。

### 不采用：只重跑取消的作业

重跑可以利用较快的网络条件暂时通过，但相同的 checkout 延迟与测试波动叠加时，20 分钟上限仍会取消正常作业。保留当前配置不能消除已确认的容量问题。

## 验证

1. 运行 `test_ci_execution_semantics` 和 `test_status_ledger`，确认既有 CI 执行语义及文档合同保持通过。
2. 执行 `git diff --check`，只保留预期的时限和文档差异。
3. 推送后检查新主 CI 的 `lane-headless-linux-clang`，要求 Configure、Build、完整 headless CTest、证据收据和上传步骤实际完成；不能把 UNAVAILABLE 收据记作测试通过。
4. 同时核对 Windows D3D12 和 Proton 工作流。主 CI 中其它平台的条件跳过或 runner 取消单独记录，不与本 lane 的产品测试结果混合。

## 文档

在 `docs/testing/cross_platform_matrix.md` 追加取消根因、时限修正及实际验证结果。设计文档只记录已确认的证据，不预写新工作流的成功状态。
