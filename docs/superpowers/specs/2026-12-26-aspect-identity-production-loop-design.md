# 生产双端 Aspect BRA2 身份回路设计

日期：2026-12-26

## 目标

复用现有 `test_core_app_remote_projectile_production.cmake` 三进程拓扑，为生产 core_app 服务端与生产 `core_app --connect` 客户端之间的 Aspect BRA2 持久身份增加独立验收。

拓扑为：生产服务端 + 生产 remote 接收端 + 独立开火客户端。独立开火端只驱动真实战斗，不代替生产接收端。服务端两个固定 Aspect 对象绑定 id 1/2，生产 remote 只 pre-adopt，必须从真实 BRFG/BRA2 学习 source/target id 1/2。

## 现状修正

现有生产 projectile 测试已经断言生产双端 BRA1 Aspect 的 apply/drain、health 和 BRCE 收敛。因此开放缺口准确说是“该生产双端拓扑的 BRA2 身份验收”，不是“没有任何生产双端 Aspect 回路”。

## 方案

### 采用：参数化现有三进程脚本

给共享 driver 增加默认 `ASPECT_IDENTITY=0`：

- 为 1 时，向服务端 launcher 传递 `ASPECT_IDENTITY=ON`，向生产 remote launcher 传递 `CLIENT_ASPECT_IDENTITY=ON`；
- 服务端 launcher 只在 opt-in 时追加 `--aspect-identity`；
- 新 CTest 使用独立 work directory，保留原 default/reload/inflight/lethal 四项不变；
- 新场景最终统计必须含 `aspect_source_identity=1 aspect_target_identity=2`，原场景必须含 0/0；
- 既有 projectile、BRCE、Aspect apply/drain、序列和 convergence 断言全部复用，不降低任何条件。

### 不采用：复制独立三进程脚本

会复制 559 行场景、统计和收敛检查，后续容易产生判定漂移。

### 不采用：把原 default 场景改为 BRA2

会失去生产双端 BRA1 回归，不能证明默认兼容。

## 范围

本切片只修改测试 driver、CTest 注册、CI 选择和文档，不修改产品 C/C++、Snowflake、协议、消息 ID、BRCE、AOI 或 epoch。

不交付动态对象身份分配、跨 World/跨 handle 迁移、共享 live World、跨机或完整 CryENGINE parity。

## TDD 与验收

1. 新鲜基线 `test_core_app_network_remote_projectile_production` 已实测 **1/1 PASS（1.36 秒）**。
2. 先添加新注册和身份统计断言，但暂不接 launcher 参数；新 CTest 必须因实际身份为 0/0 而 RED。
3. 最小接通两个 launcher 的既有生产开关，新场景 GREEN；原 default 仍为 BRA1 且身份 0/0。
4. 临时省略生产 remote 的身份开关时，新场景必须因 BRA2 拒绝而 RED；恢复后 GREEN，证明不是只检查配置文本。
5. 新 CTest 加入 Snowflake CI 正则，唯一选择和执行计数由 79 改为 80，执行语义合同先 RED 后 GREEN。
6. 运行新旧生产场景、canonical identity 场景、Clang ASan+UBSan+LSan focused、完整 OpenGL/fuzz CTest、七项合同和最终 HEAD archive。实际数量按新差集记录，不预写远端结果。

## 文档

更新 `online_session_network.md`、`core_app_integration.md`、`missing_capabilities.md`、`cryengine_parity_status.md` 和 `Implementation_Status.md`，明确 BRA1 既有证据、BRA2 新证据和仍开放的迁移/共享 World 边界。测试证据不新增产品能力交付行。
