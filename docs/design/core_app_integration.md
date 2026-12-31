# Core App 真实集成

日期：2026-11-06

## 生产远端客户端 Task 6：评审修复与验收边界（2026-12-10，进行中）

可控 TLS 对端已覆盖 TLS 1.2 Finished+CHALLENGE 合并、非 SESW/非法 SESW、合法 full 后截断、full 后 ACK 发送时真实 RST、失败后重跑及只读 `FILE*` trace 故障。握手完成会排空 OpenSSL rbio；每次 `SnowSslRead()` 后清空 Snowflake 内部明文镜像。截断在 raw EOF 上返回 INVALID，失败后的 run 一律 FAILED，握手协议错误只计一次。发送边界的 CLOSED 归为 FAILED，ACK RST 用例确认应用 1 包、ACK 0 且两次运行失败；clock 诊断回复只在已知终态丢弃，正常结束仍由后续读取证明。trace 失败是 post-commit fatal：保留已验证的 presentation/stats、不发 ACK，不声称回滚。

World 驱动用独立组件 1..6 registry 对 target 1/2/3 和最终 level 2 presentation 重建并核对 snapshot。当前 pin 的同步 DNS 不受 `io_timeout_ms` 限制，单独 close-notify 也不等同于 raw EOF/HUP/ERROR。独立复审确认末尾 stats 故障后的重跑缺陷已修复，且无剩余 Critical/Important；全部 fuzz、适用 sanitizer 和完整本地回归已通过。实现提交 `7394606b` 的 647 项完整 CTest 为 0 失败（643 PASS + 4 个既有条件 SKIP）；最终文档 HEAD 合同与远端交付按实际结果另记。

## 生产远端客户端 Task 5：`core_app --connect`（2026-12-10）

正式发布入口现在是：

```text
core_app --network --connect HOST:PORT --world-replication \
  --client-ca PATH --psk-env NAME [--client-cert PATH --client-key PATH] \
  [--client-key-id-hex 16_HEX_DIGITS] [--frames N] --trace PATH
```

endpoint 支持 DNS、IPv4 和 bracket IPv6。client cert/key 必须成对，key id 精确为 8 字节 hex，缺省 `coreapp1`。缺 network/world/CA/PSK/trace、非法 endpoint/key id 及 bind/port-file/prediction/level-users/combat 等 server-only 冲突均在打开 socket 前退出 2。`--net-poll-ms` 也属于 server-only，显式 0/2 的 RED→GREEN 合同均在读取 PSK 和创建 trace 前拒绝；非零 `net.poll_ms` CVar 同样拒绝。无传输构建明确报 unavailable。

远程分支不创建 `CoreAppNetTransport`，不调用 `core_app_run()`，也不启动本地关卡、音频/GPU/物理。secret 经 `core_app_net_take_secret_env()` 读取并移除环境变量，随后 create/run/destroy 只有一条生命周期；`--frames N` 在实际应用 N 个 World 包后结束，省略则持续到对端正常关闭。trace/json 和日志仍走现有公共路径。

`test_core_app_network_remote_world` 现在先跑库级换代，再由测试 launcher 等待 port 文件并启动真实生产 `core_app --connect`；等待参数只在测试脚本，生产 CLI 无此后门。实测生产客户端 level 2、applied=46、rebased=1、acks=46、errors=0，实体数为 2。联合回归 11/11，no-tests 构建通过。该结果是只读生产 World 接收器，不是完整客户端、预测输入或伤害授权。

## 生产远端客户端 Task 4：同连接换代（2026-12-10）

`core_app_remote` 分离 accepted level 与 presentation level。更高 CSNP 调用真实 `break_world_session_rebaseline()`，现有内部连接 key 保持 open，不重复 open；只清接收基线/history/completion。可见 World、stats 的 snapshot id/tick 在新 full 验证前不前进。换代 trace 会从实际 presentation 构建 snapshot，包含 accepted、presented、snapshot 和实体数，而不是只回报预期状态。

生产发送允许新 full 先于对应 CSNP。组件用固定 64 片、每片 64 字节 fragment 的预算暂存同一未知 epoch/delta 的分片，按到达顺序去重保存；更高 CSNP 到达并 rebaseline 后，经同一真实 BRFG handler 回放并走原 drain/验证/ACK 路径。不同 delta/epoch 混入、重复片内容改变、错误 epoch 或回放失败均 fail-closed，不改变已呈现 World。

`run(0)` 持续到对端结束；只有 poller HUP/ERROR 或 raw EOF 证据才把 I/O 结果归为 CLOSED，至少已应用一个 World 包的正常结束才映射 OK。无证据的 TLS/socket 错误仍 FAILED。连续运行和真实换级记录见 `Implementation_Status.md`，CLI 仍未接入。

## 生产远端客户端 Task 3：World 重建（2026-12-10）

`core_app_remote` 在首个合法 CSNP 后创建基本组件 1..6 的 schema registry、空 presentation World 和单连接 World Session。Session 与服务端一致从 initial level 0 开始，open 内部 key 后对首个 CSNP level 执行 rebaseline，因此控制使用带 level 的 BRWC v2；这次初始化不计入后续 level_rebaselines。

BRFG 经真实 `break_replication_session_handle_message()` 重组，收包本身不写 World。每个 completion 先深拷贝 presentation 为 staging，调用一次有界 `break_world_session_drain()`，再核对 baseline id/tick 与 staging snapshot 的 id/tick/schema。全部成功后用 `world_replace_contents()` 原子提交，更新 stats/trace，最后轮询并发送 ACK/NEED_FULL。提交前失败不提交 presentation、不发 ACK；被拒且需要恢复的 completion 保留旧 World 并发送 NEED_FULL。trace 的 post-commit fatal 例外见上方 Task 6，不回滚已可见提交。

`core_app_remote_run()` 支持按实际应用包数结束和 target=0 的持续接收，trace 使用现有 core_app writer。`core_app_remote_world()` 只读借用 presentation，不导出权威可写对象。当前尚未实现更高 CSNP 的换代和 CLI，完整客户端仍未完成。

## 生产远端客户端 Task 2：配置与认证（2026-12-10）

新增正式 `core_app_remote` 静态库，仅在 `CORE_APP_ENABLE_NETWORK && BREAK_ENABLE_SNOWFLAKE` 时生成。它直接使用固定 Snowflake 的 SnowSocket、SnowPoller、SnowNetworkBuffer 与 SnowSsl，支持 DNS、IPv4 和 `[IPv6]:port` 的 endpoint 解析；组件复制 host/CA/cert/key、key id 与 PSK，不拥有或修改服务端状态。

连接使用非阻塞 socket 和有共同 deadline 的有限 I/O；TLS 强制显式 CA 与 `verify_peer=true`，可选客户端证书必须 cert/key 成对。CHALLENGE 的解码 payload 保存 server nonce，AUTH-v2 使用随机客户端 nonce 与 `BRKAUTH2 || server_nonce || client_nonce`，只有唯一合法 SESW 后才发布 connected/stats。错误 CA、错误 PSK、重复 sequence、welcome 前应用消息均失败，不能触发本地权威模拟。

TDD 自测和真实进程回路见 `test_core_app_remote_driver.c`、`test_core_app_remote.cmake`。当前只交付配置、TLS/AUTH 和 welcome 准入；`core_app_remote_world()` 尚无 World 实例，BRWD 应用、换代、CLI 和完整生产客户端仍由后续任务实现。

## 角色预测的提交 tick 与生产生命周期（2026-12-10）

- level-users 的 `net_prediction_apply()` 不再执行 24 字节整数步进，而是先校验三个编码轴均在限制内，再把输入字节和 prediction tick 同步存入既有 8 项 FIFO。非法输入或满队列立即返回 false，inbox 不推进，后续批次可用同一 tick 重试；满队列增加 `queue_dropped`，`Session.apply_failed` 保持可见。普通 prediction 仍走原整数步进和 last-tick 发送路径。
- `CoreAppNetworkHooks.character_prediction` 在真实 `core_app_level_users_apply()` 成功后、原 network tick 前运行，借用当前 `CoreLevel.level_users` 与 `physics`。transport 只保存弹出队列项的实际输入 tick，并从当前真实角色与物理 fingerprint 编码 76 字节 BRLC；仅入队但未执行的输入不得确认。
- 初始真实出生状态允许 tick 0。相同 tick 若角色因后续 owner tick 改变，完整 76 字节比较不同则重发；发送失败不更新 last-sent，下一回调重试。close/reopen 清 tick 队列、committed tick、有效状态与 last-sent。旧 level 的 unbind 还释放其预测连接，要求新连接/session 从 tick 1 重建，防止不带 level 的旧 BRPI 被新 inbox 误收；新连接仍须经过认证与 welcome。
- World 的组件 13..16 继续承载公开角色位置和 flags；旧整数位置/速度组件保持 0，不把 BRLC 前 24 字节错误解码。槽位占用和身份组件仍用于 World 过滤，不因角色协议切换而删除实体。
- `core_app_character_prediction` 是正式独立静态库；只有实际网络消费者链接它，runtime 固定八源列表和离线链接边界不变。本步先验证服务端提交；独立客户端的真实 correction/replay 已在 2026-12-10 的 `test_core_app_network_character_prediction` 中补齐，完整生产客户端仍未接入。
- 验证：Session 显式 tick、transport、runtime、普通 prediction 和 target 合同 **5/5 CTest PASS**，transport 内部 **160/160**；no-tests `core_app` 构建通过。把发送 tick 改成 inbox-last-tick 的变异在“已入队未执行”断言处 RED，恢复后通过。远端与其他平台未由此新增证据。

## 角色回放碰撞上下文的生产发布（2026-12-09）

- **范围与开关**：`core_app_prediction_context.{h,c}` 提供每连接的 canonical 碰撞上下文发布驱动。只有 `--level-users` 的既有 world+prediction 组合创建它并导出成对 hook；普通 network、world-only、普通 prediction 和 combat 不创建驱动，也不输出新的统计行。消息使用已注册的 `0x4022` BRCC/v1，不改变 `level_user_states` 格式。
- **所有权与顺序**：`CoreAppNetworkHooks` 新增 `prediction_context` / `prediction_context_unbind`。`app_network_publish()` 在原 network tick 之后、网络事件 drain 之前，以当前 `CoreLevel.physics` 在 CoreAppThread 上调用发布回调，不向 network worker 借出关卡指针。`app_destroy_level()` 在旧 level 销毁前调用 unbind；运行时在创建 trace 前拒绝只配置半个 hook 对。
- **每连接时序**：transport 使用该连接实际 `committed_tick+1` 计算下一适用输入 tick，初始为 1；不再把已收但尚未提交的 inbox-last-tick 当作已执行。以 `net_slot_sendable()` 同时要求已认证、已欢迎且会话仍匹配。同一物理内容共享 revision，但每个连接写入自己的 `effective_input_tick`。首次发布 revision 为 1，canonical 内容变化才递增；溢出拒绝且计错，新 level 要求新连接/session 并从 1 重建。
- **有界重试**：每连接只有一个 5840 字节固定 pending 缓冲。OVERLOAD 保留原字节，下一回先重试，不能被之后的输入 tick 或物理变化改写；reactor 接受后才记 sent。连接关闭清该槽，level reset 清所有 pending/sent 状态。驱动只依赖物理 codec 和回调，`BreakNetSendResult` 到驱动结果的转换留在 transport，不把 Snowflake 类型泄漏进驱动库。
- **观测与验证**：level-users 销毁时输出 `event=network_prediction_context_stats`，字段为 `published`、`sent`、`send_failed`、`rejected`、`pending`。本机 focused CTest **5/5 PASS**；其中 transport 为 **159/159**、驱动为 **5/5**、物理上下文为 **9/9**。target/naming 合同另 **2/2 PASS**。重写 pending tick、绕过未就绪门禁、允许 revision 溢出三个变异均实际判红并恢复。测试修正复用了带 world adapter 的 level-users fixture，没有为求绿启用无关的 aspect。no-tests 真实构建先复现驱动库缺失，将库移出 `ENGINE_BUILD_TESTS` 作用域后同一 `core_app` 目标构建通过。
- **后续状态**：Task 4 已在真实 Snowflake 进程与独立测试客户端间验证 BRCC 收包、显式应用、重连和 stale 拒绝，详见 `online_session_network.md` 的 2026-12-09 闭环记录。Task 5 的 fuzz、sanitizer、评审与完整回归结果统一见 `Implementation_Status.md`；角色预测/回放与远端 CI 不由本步证据宣称完成。

## 语音处理链接线边界（2026-11-18）

`audio_voice_processor` 已提供经过逐位参考验证的五级采集处理库，但 `core_app` 尚未创建或调用它。后续接入仍需单独完成：真实播放参考的延迟对齐、`AudioCapture` owner 生命周期、处理后 PCM 的分帧/编码和网络发送。库级测试不构成真实设备、生产管线或听感证据。设计见 `docs/superpowers/specs/2026-11-18-audio-voice-processor-design.md`。

## Core App Task 2 数据格式与命名边界（2026-11-11）

本步在 Task 1 命名边界上一次性迁移 P12 数据格式：checkpoint magic 为固定 8 字节 `CORECKPT`（无额外 NUL），manifest 文件名为 `manifest.core`，trace 首字段为 `COREAPPTRACE version=1`，scenario 首行为 `core-app-scenario 1`。reader 只接受这些新标识并拒绝旧标识，不存在双格式或旧格式回退。manifest 的字段宽度、序列化偏移、FNV-1a-64、generation、错误码、三态提交结果与原子提交语义不变；事务加载、mount 隔离、commit fatal、IO quiescence、sticky FAILED 和逆序销毁行为不变。

当前映射为：可执行应用 `core_app`、静态库 `core_app_runtime`、离线 baker `core_app_asset_bake`；应用、测试和资产根目录分别为 `engine/apps/core_app`、`engine/tests/test_core_app_*`、`engine/assets/core_app`；新构建目录为 `build-core-integration-*`，测试环境变量采用 `CORE_APP_*`。runtime 的 configure-time `SOURCES` property 必须恰好等于 `core_app.c`、`core_app_audio.c`、`core_app_render.c`、`core_app_checkpoint.c` 四个新源文件，不能通过追加 `target_sources` 绕过。

真实 nm 支持且返回成功时，输出缺少 `core_app_run` 是合同 FAIL，不是 SKIP；`test_core_app_nm_symbol_missing` 用真实二进制和只过滤该符号的 wrapper 锁定这一负例。仅 NM 缺失或工具/格式不支持时沿用两个原 nm SKIP 合同。

合同先在 Task 1 实现上取得预期 RED：assets 为 18/22，旧 scenario 实际退出 0，旧 trace 与旧 manifest/magic 被接受。最小迁移后 focused 4/4 通过，`test_core_app_assets` 为 22/22。临时恢复旧 magic 后 assets 降为 20/22 且命名合同失败；恢复新 magic 后 assets/naming/lifecycle 3/3 再次通过。

最终 baker 以同一 `--output` 接口分别生成空构建目录和正式目录，11 个文件逐字节一致；BSCN+sidecar、Flow、BANM、WAV 和 Lua 均由真实 readers 验证。HEAD archive 独立配置/构建后，Core App 9 项入选为 6 PASS、3 个 nm 合同 SKIP、0 失败。普通和 ASan+UBSan 非图形/非 fuzz 均为 351 项入选、347 PASS、4 个文档化 SKIP、0 失败；TSan lifecycle 为 1/1，no-tests 完整构建仍生成三个应用 target。所有构建和并行 CTest 使用 `-j3`，完整命令、hash 和变异记录见 `.superpowers/sdd/2026-11-11-core-app-naming/task-2-report.md`。

本步验证仍为 Linux CPU/record 证据；record/null 不构成 GPU、声卡或听测证据，native GPU/声卡/听测、网络、非 Linux runtime 和远程 CI 未验证。Task 3 的第二次 bounded IO wait 失败与 `io_quiesced` trace EIO 注入仍未覆盖；Task 9 的 256 项声音 FIFO、过载和 drain recovery 未提前实现，当前仍为 16 项 record FIFO；baker 的 Flow user identity 与 exec-link source port 专项断言仍留在后续台账。

## 跨平台合同补充（2026-11-11）

Core App nested 测试现在传递父配置的有效后端与非空真实 `Vulkan_LIBRARY`、`Vulkan_INCLUDE_DIR`、`SHADERC_LIB`、`SHADERC_INCLUDE_DIR`，wrapped 第二跳使用同一组定义。只有错误集合恰好为缺少 `core_app_run` 时才产生 `CORE_APP_NM_ONLY_MISSING_SYMBOL`；nested configure 失败与缺符号文本同时出现仍是 FAIL。原生 macOS Metal run `43004390668` 的 job `130468130703` 实际通过 assets 17/17 和 Core App 9 项合同的 6 PASS＋3 个明确 nm SKIP；target、nested、wrapped、compat、正式资产与命名均执行通过，不构成 GPU 运行证据。

reserved-manifest-alias 用例不再于 writer 调用前预写 alias payload。POSIX 使用 `link` 与 `stat` 的 device/inode 身份检查覆盖真实文件别名，保留调用前哈希并增加完整 manifest 字节比较；`BREAK_RUNTIME_INVALID`、probe 成功和原 `runtime_1.bin` 断言均保留，checkpoint writer 未修改。原生 APFS 的修复后 assets 为 17/17。独立变异 run `43004881342` 的 macOS job `130469756286` 恢复旧预写后在同一旧哈希断言处得到 16 PASS＋1 FAIL，验证了原生 RED 与恢复 GREEN 的因果关系。Windows 与 D3D12 的剩余失败不在这两节中宣称已修复。

## 合并前历史：Windows 进程启动与资产检出（2026-11-11）

本节仅保留合并前方案与当时证据，完整命令外层引用和 generic binary 均不是最终实现。

Windows 测试启动 baker 时，`system()` 的完整命令在 `_WIN32` 下使用 `""<exe>" --output "<output>""`，exe 与输出路径分别引用，完整字符串再包一层引号；非 Windows 保留原格式。原始格式和反斜杠变体在真实 probe 中失败，完整命令外层引用成功并生成 `level.bscn`，因此未采用无空格路径才能工作的无引号方案。原始返回、A/B 短路与诊断保持原合同。baker 生成、PAL、序列化和公共 API 未因此改变。

正式资产使用 `engine/assets/core_app/* binary`，避免 Git 在 Windows checkout 将文本 LF 改写为 CRLF。原生哈希证明七个文本文件曾被逐行增加一个字节，而 BSCN/BANM/FG/WAV 与 baker 完全一致；未通过归一化或重写资产掩盖差异。`test_core_app_checkout_attributes` 对全部 11 个正式资产执行真实 `git check-attr`，悬空 `.git` symlink 在 `rev-parse` 失败时必须 FAIL，只有真实无元数据或 Git 工具缺失才允许明确 UNVERIFIED。

原生 run `43041968171` 的 Windows job `130595842235` 实际得到 direct baker 退出 0、assets **16/16**、完整 diagnostics 通过，probe outcome/final gate 为 success；macOS job `130595841519` 也通过。当前本机非图形为 **357 项入选、353 PASS、4 个文档化 SKIP、0 FAIL**，所有构建和并行 CTest 使用 `-j3`。D3D12 compat 的 generator/`-C` 配置与真实 Agility 归档暂存仍按独立计划执行，sanitizer、no-tests、fuzz 和最终 master CI 不在本节中宣称完成。

## 最终同步行为与验收记录（2026-11-12）

最终实现中，Windows 以 `_spawnv(_P_WAIT)` 直接启动真实 baker，executable 与 output 参数分别按 CRT 规则引用，并保留 A/B slot、`launch.command` 与原始 `launch.spawnv` 返回诊断；POSIX 仍使用 `system()` 和 `launch.system`。七个文本资产分别由 Lua、scenario、actors.sidecar 规则指定 `text eol=lf`，`level.banm`、`level.bscn`、`level.fg`、`tone.wav` 四个二进制资产显式指定 `binary`。checkout 合同对全部 11 个资产逐一执行真实 `git check-attr -a` 分类检查，不再采用 generic binary。

控制器提供的原生 run `43138732673` 记录 direct baker 退出 0、assets **17/17**、完整 diagnostics 与最终 gate success；Windows job `130920254174` 和 macOS job `130920254617` 均成功。原生 run `43138732792` 的 job `130920254336` 记录 compat **1/1**、WARP runtime **1/1**，push-constant gate、Agility deployment 和七个 D3D12-labelled 测试均在 WARP runner 上通过。WARP 是软件光栅化证据，不是独立显卡或真实 GPU 驱动证明。

原始 `43138732792` 日志没有直接显示 `D3D12Core.dll missing` 文本，因此后续仅在临时 validation 分支增加受真实断言门控的证据输出。独立临时提交 `73e1e267` 的 run `43150345368`、job `130957761304` 现已明确记录 `D3D12Core.dll missing rejected; restored; SHA-256 verified`，八个嵌套夹具无未运行项，compat **1/1**、WARP runtime **1/1** 和 Agility 部署通过；CPU run `43150345348` 的 Windows/macOS 均成功。临时辅助实现及其 workflow 不合入 master，WARP 仍不是独立显卡证明。最终交付提交的 Windows/D3D12 复跑仍由 controller 验收。

终审修复 `253ce949` 的普通与 ASan+UBSan `detect_leaks=1` 非图形均为 **358 selected、354 PASS、4 个文档化 SKIP、0 FAIL**；TSan focused 为 7/7、assets 为 23/23，no-tests 完整构建通过且注册测试为 0，五个显式 fuzz smoke 全部通过。`45fe548d` 仅修改 CMake 测试脚本，使 intentional no-NM 真实传播到 archived configure，并在实际验证后转发 SKIP 证据；其完整普通非图形同为 358/354/4/0。两项 scoped 复审均 PASS，无遗留 Critical/Important。所有构建和并行 CTest 使用 `-j3`；完整命令、RED/GREEN、变异和既有 Lua `tmpnam` 警告另记于 final-review-fix-report。

最终 CPU run `43155806374` 的 macOS job `130975331228` 揭示了 CTest 成功摘要格式回归：archived nested 的自身成功 marker 和 1/1 Passed 均真实出现，摘要却是 `100% tests passed out of 1`，导致只接受 `100% tests passed, 0 tests failed out of 1` 的 compat 单独失败。macOS assets 为 **18/18**；同 run 的 Windows job `130975330900` 已记录 direct baker exit 0、assets **17/17** 和 diagnostics/probe success。实际 archived 断言现在通过共享精确整行 predicate 仅接受这两种成功格式，零测试、多测试、失败、未运行及 `out of 10` 前缀陷阱均拒绝；本地 CMake 3.28.3 的另一种格式只作对照，不用于猜测 macOS CTest 版本。修正后的原生 Windows/macOS/D3D12 复跑仍由 controller 获取，本节不提前宣称通过。

最终 D3D12 run `43155806382`、job `130975331060` 进一步证明工具链传播是独立根因：parent 明确使用 `C:/Program Files/LLVM/bin/clang.exe`，新 archived target build 却实际使用 `C:/mingw64/bin/cc.exe`，并在 MinGW D3D12 headers 上编译失败，不能归为上一项摘要格式问题，也不能删除归档构建或改成 SKIP。现在 parent 的 `NESTED_CMAKE_C_COMPILER` 沿现有显式链条进入 archived configure 和 target/nm 第二跳，实际 configure 同步接收 `CMAKE_C_COMPILER`；archive 与 positive/wrapped no-tests cache 以 REALPATH 断言真实 parent 路径，防止用另一编译器假绿。两种 CTest 成功格式、intentional no-NM、Agility DLL/hash、backend、Vulkan/shaderc 和 generator/config 均保留。修正后的原生 D3D12/WARP 复跑仍由 controller 获取，本节不提前宣称通过。

### 修正后的最终原生验收

临时集成 `0ce1c8a8` 包含最终交付 `501dacf6` 与 CTest 格式修复，并已通过独立 scoped 集成复审。CPU run `43162667419` 的 Windows job `130997246369` 实测 direct baker exit 0、assets **17/17**、diagnostics/probe success；macOS job `130997246678` 实测 assets **18/18**，九项 Core App 合同为 **6 PASS＋3 个既有 nm SKIP、0 FAIL**，包含 compat。成功步骤使用 `--output-on-failure`，不打印 archived nested 原始摘要；这里不虚构观察到的格式，实际 compat predicate 已验证捕获日志。

D3D12 run `43162667434`、job `130997246493` 的完整日志显示 archive 与第二跳均接收 `NESTED_CMAKE_C_COMPILER=C:/Program Files/LLVM/bin/clang.exe`，实际 cache 断言与归档构建均通过，不再落入 MinGW 工具链。`D3D12Core.dll missing rejected; restored; SHA-256 verified`、八夹具无未运行、compat **1/1**、WARP runtime **1/1**、Agility 部署和七个 D3D12-labelled 测试均通过。此前待验收表述由这些新结果更新；临时 workflow、process probe 与插桩均不合入 master，WARP 仍不证明独立显卡。本地 master 合并结果及主 CI 另行验收。

主 CI run `43164552740` 的 clean-room job `131003571447` 在真实无 `.git` 的导出树上暴露了另一种标准 Git 诊断：`fatal: not a git repository (or any parent up to mount point /)`，后接 `Stopping at filesystem boundary (GIT_DISCOVERY_ACROSS_FILESYSTEM not set).`。formal、checkout、naming 因旧的单一 parent-directories 文本假设而错误 FAIL，dangling 仍正确拒绝；352 selected 中其余 349 项通过。三个真实 probe 现在共用同一判定：仅当 `<root>/.git` 的 `EXISTS=FALSE`、`IS_SYMLINK=FALSE` 且完整诊断等于该 alternate 文本或原标准文本时才 UNVERIFIED；权限、unsafe ownership、工具执行错误、corrupt/invalid HEAD 和 dangling 均保持 nonzero/non77 且无 UNVERIFIED。修正后的 fresh full CI 与 D3D12 run 仍由 controller 获取，本节不提前宣称通过。

### master 最终验收

合并提交 `a9c25224` 的主工作树完整构建通过，非图形为 **358 selected、354 PASS、4 个文档化 SKIP、0 FAIL**。主 CI run `43186135276` 的全部可执行 job 成功；macOS Cocoa job `131073643195` 的 `test_break_online_nat` 实际通过。clean-room job `131073947704` 为 **352 selected、0 FAIL**，三个缺库合同按预期 UNVERIFIED/SKIP，dangling 仍 fail-closed。D3D12 run `43186135119`、job `131073642817` 的 headless、WARP runtime **1/1**、push-constant、Agility 部署和七个 D3D12-labelled 测试均成功。此前待验收表述由这些新 run 更新；硬件专用 lane 的调度跳过不视为通过或硬件证明，WARP 仍不证明独立显卡。

第二次 bounded IO wait 失败与 `io_quiesced` trace EIO 注入、256 项音频 FIFO/过载/drain recovery、Flow user identity 与 exec-link source-port 永久断言仍留在后续台账；Compose 和 P12 Task 4–13 不在本批次中宣称实现。

## P12 Task 5：Actor/Lua 与 Flow 同帧接线（2026-11-13）

### 每 tick 顺序

固定步内的顺序改为：`break_kernel_tick` → `break_flow_runtime_tick` → `core_app_simulation_tick` → `break_kernel_area_tick` → 位置 trace → 处理本 tick 累计的 Area enter → haptic → `event=actors` trace。AI、动画和 `physics_step` 仍由 Task 6 接入，本任务不把它们算作已实现。

`event=actors` 记录 User 和 Chaser 的脚本计数、用户物品数和 Flow pending 数：

```text
event=actors tick=<n> generation=<g> user_ticks=<n> user_failures=<n> \
    chaser_ticks=<n> chaser_failures=<n> items=<n> flow_pending=<n>
```

### 脚本

`stage_lua` 以 `instruction_budget = 1000000`、`memory_budget = 8 MiB` 创建 runtime，并加载 `director`、`user`、`chaser`。User 类绑定 `user`，Chaser 类绑定 `chaser`。`user.lua` 的 `on_actor_tick` 只累加 `state.ticks`；`chaser.lua` 可以加载，但 `on_actor_tick` 每次都 `error`。一个 actor 的错误只记入 `break_kernel_lua_last_fault` 和该 actor 的 `failures`，不阻止同 tick 的其他 actor。

`break_kernel_lua_actor_stats(adapter, entity, out)` 返回该 actor 的 `ticks`、`failures`、`skipped`、`last_error` 和 `disabled`。despawn 清零计数，之后查询旧 entity 返回 `BREAK_LUA_STALE`，复用同 index 的新 generation 从 0 开始。一次调用使 `break_lua_runtime_budget_trip_count` 增加时，adapter 只禁用这个 module：它的所有 actor 之后记入 `skipped`，其他 module 继续运行。普通 Lua 错误不会禁用 module。

### Flow

烘焙的 `level.fg` 事件键从 1 改为 1001，add-item 节点的数量字段 `a` 明确为 1（之前是 0，运行时会以 `BREAK_FLOW_INVALID` 拒绝）。用户前方 Area 的 enter 调用 `break_flow_runtime_post(flow, 1001, user, 1.0)`，trace 记 `event=flow kind=post key=1001 … tick=<n>`。延迟 30 tick 后动作把物品 1 加到 User，trace 记 `event=item … entity=2 item=1 count=1`。`break_flow_runtime_tick` 的非 OK 结果记 `event=flow kind=tick_failed … status=<n>`，本 tick 的其余步骤继续。Flow runtime 在失败时把队列和 `now_tick` 回滚到该次调用之前，所以同一事件会在下一个应用 tick 被再次尝试，应用自己不另做补偿。

替换关卡或卸载时，应用先 trace `event=flow kind=discarded generation=<g> pending=<n>`（pending 为 0 则不记），再销毁该 generation 的 Flow runtime。新关卡不继承旧队列，所以旧事件不能作用到同 index 的新 generation。

### 验证

- `test_break_kernel_lua` 4/4：原有的失败隔离和缺失 hook 用例，加上 60 tick 的 per-actor 计数、despawn 后 STALE、预算 trip 只禁用一个 module。
- `test_core_app_assets` 23/23：事件键 1001、add-item 数量 1、`user` 的 `on_actor_tick` 返回 OK、`chaser` 可加载但 `on_actor_tick` 返回 `BREAK_LUA_FAILED` 且不影响再次调用 `user`。
- 真实进程 `test_core_app_lifecycle_script_flow`：持续行走时 tick 30 投递且 `flow_pending=1`、物品仍为 0，tick 61 物品变为 1 且 pending 归零，tick 180 仍为 1；User 180 次成功、Chaser 180 次失败。中途卸载报告 `discarded pending=1` 且全程没有 `event=item`；第二关卡在 tick 42 从 0 开始计数，到 tick 99 物品仍为 0，也没有新的投递（用户停在原地，不再进入 Area）。
- 变异：任何 Lua 错误都禁用 module 时 `test_break_kernel_lua` 为 2/4；首个错误跳过后续 actor 时 `script_flow` 失败；删除 Area→Flow 投递时 `script_flow` 失败。三处恢复后 `cmp` 确认字节一致。
- 回归：普通非图形 374 项入选，370 PASS，4 个既有文档化 SKIP，0 FAIL。ASan+UBSan focused 8/8，TSan 6/6，均无 sanitizer 报告。

### 限制

AI、动画和 `physics_step` 没有接入，tick 顺序里这三步仍是空位。Flow 动作失败只记 trace；重试来自 Flow runtime 的回滚，应用不另做补偿。证据仍是 Linux CPU/record，没有真实窗口、手柄或 GPU。

## P12 Task 6（slice 1）：追踪者的视野、行为树、当前版本路径与动态墙（2026-11-13）

### 每 tick 顺序

固定步内的顺序扩展为：`break_kernel_tick` → `break_flow_runtime_tick` → `core_app_simulation_tick` → `app_tick_chaser` → `break_kernel_area_tick` → 位置 trace → Area enter 处理 → haptic → `event=actors` trace → `event=sim` trace。追踪者的移动意图由行为树产生，由 `CharacterController` 执行；应用自身不直接写世界位置。

### 导航场与 AI 接线

`stage_ai` 把导航高度场从 4x4 扩到 8x8（cell 1.0，`origin_x/origin_z = -1.0`），`break_nav_bake_heightfield` 的结果作为 `BreakAiRuntime` 的输入，并给场景实体 index 3 注册半径 0.4、最大速度 3 的 agent。加载期不再寻路：寻路只发生在 tick 内。

### 视野

`stage_simulation` 在用户实体周围注册一个半尺寸 (6, 3, 6) 的 Area 作为 `sight_area`；`app_area_event` 命中该区域时置 `target_in_sight`，命中 `trigger_area` 时保留 Task 5 的 Flow 触发计数。每 tick 用 `break_sight_query` 做一次射线检测：眼睛取自身位置，前向 (-0.7071, 0, -0.7071)，距离 12，半角 1.2 rad；遮挡回调只在命中动态墙刚体时判定为不可见，地面命中不遮挡。命中后写入 `BreakBlackboard` 的 `seen`、`last_seen` 和 `target`。

### 行为树与当前版本路径

每 tick 构建 SELECTOR 根 + CHASE 叶的行为树，`break_behavior_tick` 读取黑板与 `BreakNavFollower` 给出 `wish` 位移。除首次寻路外，只有当 `break_ai_nav_version` 与上次记录的版本不同才重新寻路；查询使用当前版本号，因此动态墙 add/remove 之后旧路径立即失效（`break_ai_path_is_current` 返回假）并在下一次 tick 用新版本重建。`BREAK_NAV_FAILED`（目标不可达）被容忍，不中断该 tick。

### 动态墙

当 `target_in_sight` 成立且尚未加墙时，`break_ai_obstacle_add` 加入矩形 (1, 1, 4, 2)，同时 `physics_body_create` 建立对应的静态刚体（质量 0）。追踪者的位置进入 x < 1.0 且 z < 1.5 的区域后，`break_ai_obstacle_remove` 移除障碍，nav 版本再次递增，路径重新可查询，追踪者继续接近目标。移除只撤掉导航障碍，刚体保留，视线遮挡仍以它为准。

### trace

```text
event=sim tick=<n> generation=<g> chaser_x=<f> chaser_z=<f> nav_version=<u> path_current=<0|1>
```

### 验证

- 真实进程 `test_core_app_lifecycle_simulation`（600 tick）：tick 1 的路径是当前版本（`path_current=1`，nav 版本 1）；tick 2 加墙后版本前进且路径过期（`path_current=0`）；tick 200 重新寻路后 `path_current=1` 且 z 已向目标下降；tick 500 版本再次前进（墙已移除）、路径当前、z 继续下降、x < 0.5。同一场景重复运行两次，全部 `event=sim` 行逐字节一致。
- 变异（改代码 → 断言必须红 → 恢复）：去掉 `break_ai_obstacle_remove` → 报“tick 500 nav version 未前进”；寻路时传旧版本号 → 失败；跳过加墙分支 → 报“tick 2 版本未前进”。
- 证据仍限 Linux CPU/record：没有真实窗口、手柄、GPU 或音频设备。

### 限制

本 slice 只覆盖追踪者的感知、决策、寻路与移动；locomotion/morph/facial→skinning、载具进出与 throttle、布娃娃与 IK 互斥仍属 Task 6 后续 slice。导航场是静态高度场烘焙，动态障碍只通过 `break_ai_obstacle_*` 影响可达性，不重建网格。

## P12 Task 6（slice 2a）：按水平速度混合步行与跑步（2026-11-13）

### 接线

`stage_simulation` 初始化一维 locomotion：阈值 0 对应步行剪辑 0，阈值 4 对应跑步剪辑 1，混合写进 `AnimBlendState` 的前两层。每个固定步在用户位置 trace 之后，用相邻 tick 的水平位移除以 `CORE_APP_FIXED_DT` 得到速度，竖直位移不计入。`anim_loco1d_apply` 把权重大的样本放在主层、小的放在次层，trace 按 `clip_index` 取值，不按层号取值。2026-12-15 起，取完权重后把两层的剪辑索引都映射到唯一的 `level.banm`，以三关节状态调用 `anim_blend_evaluate`，不再只更新权重；trace 末尾的 `px/py/pz` 来自关节 0 的局部平移、`qy` 来自关节 1 的局部旋转、`sx` 来自关节 2 的局部缩放。这是实际 CPU 姿势求值与可观察输出，Track View 的接管见本文 2026-12-15 后续补充；GPU 是否使用这份姿势不由此证明。

### trace

```text
event=loco tick=<n> generation=<g> speed=<f> walk_weight=<f> run_weight=<f>
```

### 验证

- 真实进程 `test_core_app_lifecycle_locomotion`：按住 W 时跑步权重超过步行权重；tick 1 无位移，`speed=0 walk_weight=1 run_weight=0`；只按空格跳跃时跑步权重保持 0。
- 变异：跑步阈值改到 100 → “run weight never exceeded walk weight”红；速度改回三维 → “a vertical jump raised the run weight”红。两处均已恢复并复测。

### 限制

本 slice 只接一维速度混合，不接 morph、facial 或 skinning。scenario 文法为此新增 `key space`，对应键码 32；其余单字符键不变。

## P12 Task 6（slice 2b）：表情曲线 → morph → 蒙皮（2026-11-13）

### 接线

`stage_simulation` 建一个单顶点 `AnimMorphSet`，目标 `lift` 的位移为 (0, 2, 0)；`AnimFacialLibrary` 里的表情 `lift` 有一条曲线，在 0 s 到 1 s 之间把权重从 0 线性升到 1。绑定顶点是 64 字节的 `SkinnedVertex`，位置为原点，权重 (1, 0, 0, 0)。三者都在加载期分配，tick 内不扩容。

每个固定步在 locomotion trace 之后依次执行：`anim_facial_evaluate`（时间为 tick × `CORE_APP_FIXED_DT`，上限 1 s）→ `anim_morph_evaluate_skinned`（变形后的 64 字节顶点，法线、UV、关节和权重原样保留）→ `lod_skin_positions`（单关节蒙皮矩阵，平移 x = 3）。

### trace

```text
event=facial tick=<n> generation=<g> x=<f> y=<f>
```

### 验证

- 真实进程 `test_core_app_lifecycle_facial`（scenario 在 tick 30 退出，最后一次模拟是 tick 29）：tick 1 的 y 小于 0.1；tick 29 的 y 在 (0.9, 1.0] 内；tick 29 的 x 在 [2.9, 3.1] 内，证明蒙皮矩阵作用在变形后的顶点上。断言按数值区间比较，不依赖 `%.9g` 的字符串形式。
- 变异：把 morph 位移改成 0 → “expression did not lift the skinned vertex, y1=0 y29=0”红，恢复后通过。
- lifecycle 8/8。

### 限制

这是一条单顶点、单关节的接线证据，不是正式资产：关卡 BSCN 里还没有蒙皮网格或骨骼，表情和 morph 目标在应用内构造。把 `level.bscn` 换成带蒙皮网格的资产、由 `skeleton_apply_local_trs` 产生真实蒙皮矩阵，留给后续 slice 与 Task 7 的渲染接线。

## P12 Task 6（slice 3）：载具上车、油门与下车（2026-11-13）

### 接线

`stage_physics` 的物理世界容量从 16 提到 32，并在场景节点 4（Vehicle，位置 (-4, 0.75, 2)）上方 0.25 m 处 `vehicle_create`，加载期先空载推进 120 个固定步让悬挂落稳。`core_app_level_destroy` 在销毁物理世界前调用 `vehicle_destroy`。

每个固定步的顺序变为：`break_kernel_tick` → `break_flow_runtime_tick` → `app_tick_vehicle` → 用户未乘车时 `core_app_simulation_tick` → `app_tick_chaser` → `physics_step` → 乘车时把用户放到底盘位置 → `event=vehicle` trace → `break_kernel_area_tick` → 其余 trace。`physics_step` 由此第一次进入应用的固定步。

`app_tick_vehicle` 读取 interact 动作（E 键或手柄西键），只在按下的那一 tick 触发：未乘车时，用户与底盘的水平距离不超过 3 m 才调用 `vehicle_enter`；已乘车时调用 `vehicle_exit`，成功后用新增的 `core_app_simulation_place_user` 把角色控制器和 ECS 位置放到下车点，并清零速度。乘车期间 forward 映射为油门、strafe 映射为转向，不乘车时三项控制都为 0，每个固定步都调用 `vehicle_step`。

### trace

```text
event=vehicle_enter tick=<n> generation=<g> ok=<0|1>
event=vehicle_exit tick=<n> generation=<g> ok=<0|1>
event=vehicle tick=<n> generation=<g> occupied=<0|1> throttle=<f> grounded=<0..4> x=<f> z=<f>
```

### 验证

- 真实进程 `test_core_app_lifecycle_vehicle`（90 tick）：tick 1 在出生点按 E，距离约 4.5 m，上车被拒绝；按 A 走到 x ≈ -2.55 后 tick 40 上车成功；按住 E 的下一 tick 不会再次切换；按住 W 时 tick 60 油门为 1、四轮着地、底盘 z 增大，用户位置与底盘一致；松开 W 后 tick 74 油门为 0；tick 76 下车成功，用户落在底盘右侧 x ≈ -2.3。
- 变异：油门不映射、去掉按键边沿检测、去掉距离检查、乘车时不移动用户，四处都让断言变红，恢复后通过。
- lifecycle 9/9；ASan+UBSan 9/9、TSan 9/9，无 sanitizer 报告；`test_vehicle`、命名合同、资产与 runtime 测试通过。

### 限制

载具只有底盘刚体，没有渲染接线，也没有把场景节点 4 的变换跟随底盘更新。下车点仍由 `vehicle_exit` 的侧向 sweep 决定，被挡住时返回 `ok=0`，用户留在车上。

## P12 Task 6（slice 4）：布娃娃与 IK 互斥（2026-11-13）

### 接线

`stage_physics` 在创建载具之后建一条三关节链（世界位置 (6, 3, -4)、(6, 2, -4)、(6, 1, -4)，父子依次相连，逆绑定矩阵为对应平移的逆），并给 `IKSystem` 设置一个两骨 IK 目标 (6.6, 1.6, -4)，权重 1。骨架不绑定 RHI 设备，只用于 CPU 姿态。

每个固定步在 `event=vehicle` trace 之后调用 `app_tick_ragdoll`：R 键按下的那一 tick 切换布娃娃（未激活时 `ragdoll_activate(&chain, &ik)`，激活时 `ragdoll_deactivate`）。布娃娃激活期间由 `ragdoll_write_local_trs` 从刚体读出局部姿态；未激活时恢复绑定姿态。随后统一调用 `anim_ik_solve_unless_ragdoll`，布娃娃激活时它不修改姿态并返回 false。`ragdoll_activate` 通过 `anim_ik_physics_acquire` 持有 IK，`ragdoll_deactivate` 释放，因此即使调用方忘了传标志，`anim_ik_solve` 也会因为持有计数而跳过。

`core_app` 现在显式链接 `engine`，排在 RHI 后端库之前：布娃娃会拉入 `skeleton.o`，后者引用 `rhi_buffer_*`，只有 engine 在后端库前面时这些符号才能解析（与 `engine_demo` 的链接顺序一致）。

### trace

```text
event=ragdoll tick=<n> generation=<g> active=<0|1> ok=<0|1>
event=ik tick=<n> generation=<g> ragdoll=<0|1> solved=<0|1> owned=<u> tip_x=<f> tip_y=<f>
```

### 验证

- 真实进程 `test_core_app_lifecycle_ragdoll`（90 tick）：tick 5 IK 求解、末端 x ≈ 6.6；tick 10 按 R 激活布娃娃，按住期间不会再次切换；tick 11 起 IK 不求解且持有计数为 1，tick 40 末端 y 已从约 1.6 降到约 0.57；布娃娃激活期间没有任何一行 `ragdoll=1 solved=1`；tick 60 再按 R 解除，tick 61 IK 恢复求解、末端回到 x ≈ 6.6、持有计数为 0。
- 变异：IK 忽略布娃娃标志、布娃娃不持有 IK、去掉按键边沿检测、姿态不由布娃娃驱动，四处都让断言变红，恢复后通过。
- lifecycle 10/10；ASan+UBSan 12/12、TSan 12/12（含 `test_ragdoll`、`test_core_app_runtime`），无 sanitizer 报告；普通构建非图形全量 379/379。

### 限制

关节链是应用内构造的，不是正式资产，也没有渲染。布娃娃只在三关节链上演示所有权互斥，没有接到用户的角色控制器。

## P12 Task 7（slice 1）：record 模式的世界快照（2026-11-13）

### 接线

加载流程在 `crossref` 之后新增 `presentation` 阶段（`stage_presentation`），失败时以 `stage=presentation` 拒绝候选关卡，旧关卡不变。该阶段：

- 用 `scene_rebuild_materials_from_manifest` 从 BSCN 资源清单重建材质（BSCN 只保存清单，不保存 `Material` 数组），`core_app_level_destroy` 负责释放；
- 为 7 个场景节点各建一个 `WorldObject`（id = 节点序号 + 1），顶点/索引数取 `scene.mesh_geometry`（无设备加载时 `scene.meshes` 为空）；`has_mesh` 为假的节点 7（HiddenColor）不进入 VisArea 的 outdoor 列表；
- 用 `world_presentation_stream_mesh` 迁移一块 4 顶点的 V1 stream tile（平移到 (6, 0, -6)），作为对象 100，`stream=true`；
- 用 `vegetation_build` 在 2×2 密度图上生成 3 个植被实例，原型 1 个 LOD。

每个 tick 在 `core_app_render_record_frame` 之后调用 `app_publish_world`：相机跟在用户后上方，昼夜由 `time_of_day_eval(tick × 1/60, 2 s)` 计算，`world_presentation_snapshot` 写入两个快照槽之一（按 tick 奇偶交替），写完不再修改，再由 `core_app_render_record_world` 输出一行 canonical trace。

### record 句柄

record 模式没有 GPU，但 `world_presentation_snapshot` 要求句柄有效。因此每个对象的 vertex/index 句柄是 `{对象 id, level generation}`，只用来在 trace 里标识资源及其代际，从不交给 RHI 设备。`core_app_render_record_world` 拒绝 generation 与当前关卡不符的句柄（`STALE`），所以卸载后重载的关卡不能发布旧代际的对象。这些结果只属于 CPU/record 证据，不是 GPU 证据。

### trace

```text
event=render kind=world frame=<n> generation=<g> draws=<u> stream=<u> batches=<u> instances=<u> objects=<id,...> sun_y=<f>
```

### 验证

- 真实进程 `test_core_app_lifecycle_render_record`（tick 1 加载、30 卸载、31 重载、60 退出）：两个关卡各 29 帧，共 58 行世界快照；frame 1 为 `draws=7 stream=1 batches=1 instances=3 objects=1,2,3,4,5,6,100`；任何帧都不含隐藏对象 7；frame 31 起 generation 为 2，frame 30/31 不出现 generation 1；`sun_y` 从 frame 1 的约 -1 升到 frame 29 的约 -0.05。
- 变异：隐藏对象进入可见列表、重载关卡沿用 generation 1 句柄、不发布世界快照、昼夜时间冻结，四处都让断言变红，恢复后通过。
- lifecycle 11/11；ASan+UBSan 14/14、TSan 14/14（含 `test_world_presentation`），无 sanitizer 报告；非图形全量 380/380。

### 限制

本 slice 只做 record 世界快照。角色 skinned 命令、Runtime IO 迟到完成的 `STALE` 丢弃、第 65 个资源请求的 `OVERLOAD`，以及真实 RHI 消费者（`world_presenter_submit`）仍未做，分别留给 Task 7 slice 2 和 Task 11。

## P12 Task 7（slice 2a）：资源表的代际与容量合同（2026-11-13）

### 接口

`core_app_render.h` 新增固定容量的 `CoreAppResourceTable`：64 个槽（`CORE_APP_RESOURCE_SLOTS`），每槽最多 256 字节（`CORE_APP_RESOURCE_MAX_BYTES`），在 create 时随表一起分配，tick 内不扩容。每槽记录 request id、level generation、状态（EMPTY/PENDING/LIVE）、版本号和拥有的字节。

- `core_app_resource_request`：取第一个空槽，分配新的非零 request id，状态置为 PENDING。没有空槽时返回 `OVERLOAD`，`overloads` 加 1，输出参数和所有槽都不变。
- `core_app_resource_reload`：对 LIVE 槽发起一次重载，换新 request id，旧字节在完成前保持可用。
- `core_app_resource_complete`：只有槽正在等待、request id 与 generation 都匹配时才接受。不匹配返回 `STALE`，`stale_completions` 加 1，槽不变。字节先完整复制到 staging，校验通过后才替换并递增版本；长度超限返回 `INVALID`，旧的 LIVE 字节和版本保持不变。
- `core_app_resource_retire_generation`：卸载时清空属于该 generation 的全部槽，同一槽之后可以被新 generation 复用。

### 验证

- `test_core_app_runtime` 新增三个用例：卸载后重载，旧请求 A 的完成和新请求带旧 generation 的完成都返回 `STALE`，新槽保持 PENDING、字节为空，只有新 generation 的完成才写入；重载时 staging 失败，旧字节和版本 1 保持不变；64 个槽占满后第 65 个请求返回 `OVERLOAD`，64 个槽逐字节不变。
- 行为 RED：先用不做事的桩实现编译，三个用例都在断言处失败，之后才写实现。
- 变异：完成时不比较 generation、容量满时覆盖第 0 个槽、staging 失败时清空旧字节，三处都让对应用例变红，恢复后通过。
- `test_core_app_` 26/26；ASan+UBSan 与 TSan 下 `test_core_app_runtime` 和全部 lifecycle 各 12/12，无 sanitizer 报告。

### 限制

这是资源表本身的合同测试，表还没有接到 `CoreLevel` 的加载/卸载和 Runtime IO 完成路径上，也没有在真实进程 trace 里体现。角色 skinned 命令也还未做。两者留给 Task 7 slice 2b。

## P12 Task 7（slice 2b）：资源表接入关卡生命周期与角色 skinned 命令（2026-11-13）

### 接线

`CoreApp` 持有一张 `CoreAppResourceTable` 和一个 8 项的延迟完成队列（`CoreAppIoCompletion`）。队列模拟异步 IO：提交时复制字节并记下到期 tick（当前 tick + 2），每个 tick 开头 `app_io_drain` 把到期项交给 `core_app_resource_complete`，并写 `event=resource kind=complete` trace（`result=ok|stale|invalid`）。`STALE` 只记录不报错，其他失败结束运行。

- 关卡提交成功后，`app_request_skins` 为两个角色（对象 0 = 用户的表情变形顶点，对象 1 = 追踪者位置）各申请一个槽并提交首个上传。
- 每个 tick 在世界快照之后调用 `app_publish_skins`：槽为 LIVE 且 generation 等于当前关卡时，才输出 `event=render kind=skinned`；PENDING 的槽不出命令。当前姿态字节与槽内字节不同、且没有进行中的重载时，用 `core_app_resource_reload` 发起一次新上传。旧字节在完成前继续使用，版本号只在完成时递增。
- 卸载（`core_app_unload_level`）和替换关卡（提交新关卡时销毁旧关卡）都会先调用 `core_app_resource_retire_generation` 清空旧 generation 的槽。之后到期的旧完成，因为 request id 或 generation 不匹配而被丢弃。

### trace

```text
event=resource kind=complete tick=<n> slot=<u> request=<u> generation=<g> result=<ok|stale|invalid>
event=render kind=skinned frame=<n> generation=<g> object=<0|1> slot=<u> resource_generation=<g> version=<u>
```

### 验证

- 真实进程 `test_core_app_lifecycle_render_record`（tick 1 加载，tick 30 先卸载再加载，tick 100 退出）：
  - 两个槽在 tick 30 各收到一次 generation 1 的 `result=stale`，出现在 `level_loaded generation=2` 之后；
  - 每个 skinned 命令的 `resource_generation` 都等于关卡 generation，共 100 条以上；
  - frame 1 和 frame 30 没有 skinned 命令，因为资源还在 PENDING；
  - frame 2 用户对象 version 1；重载后 frame 31 复用槽 0，从 version 1 重新开始；
  - 动画期间 version 递增（frame 35 → 40），表情曲线结束后保持不变（frame 90 = 95）。
- 变异：卸载不清 generation、姿态变化后不重新上传、PENDING 时也发 skinned 命令，三处都让断言变红，恢复后通过。
- lifecycle 11/11、`test_core_app_` 26/26；ASan+UBSan 13/13、TSan 13/13，无 sanitizer 报告；非图形全量 380/380。

### 限制

延迟完成队列是应用内的确定性模拟，没有经过 Runtime IO 的 worker 线程；skinned 命令只是 record trace，没有 RHI skinned pipeline 或 GPU 上传（Task 11）。字节内容是 64 字节变形顶点和追踪者位置，不是正式蒙皮网格资产。

## P12 Task 8（slice 1）：运行时 POD checkpoint、加载拒绝与保存失败（2026-11-13）

### 接线

`--checkpoint DIR` 现在被接受。场景中的 `save`/`load` 事件只在给了 checkpoint 目录时有效，否则整份场景在启动时被拒。事件在 tick 开头、模拟之前处理，因此 tick N 的 `save` 记录的是 tick N-1 结束时的状态。

- `save`：`app_capture_state` 读取用户位置/速度、追踪者位置/速度、黑板 last_seen 和四个标志（墙已加、墙已移除、目标进入视野、已看见）。`runtime_<g>.bin` 是 80 字节的小端文件：8 字节 `CORERUN1`、版本、正文长度、64 字节正文，经 `PlatformAtomicWriter` 写入；随后 `core_app_checkpoint_write_manifest_ex` 提交 manifest（kind = `CORE_APP_CHECKPOINT_RUNTIME`）。manifest 提交成功后 `save_generation` 才递增，上一代 runtime 文件被删除。任何一步失败都写 `event=save ... result=failed`，删除本代新文件，运行继续，旧 manifest 不变。
- `load`：新函数 `core_app_checkpoint_find` 读取 manifest、逐个校验 payload 的长度和 FNV-1a，并返回唯一的 runtime 记录。文件再按 manifest 长度/哈希核对一次，然后解码；非有限值、未知标志位、“墙已移除但未添加”都返回 `INVALID`。校验全部通过后才调用 `app_apply_state` 修改当前关卡：恢复用户位置和速度（`core_app_simulation_restore_user`）、按标志补加或移除动态墙（旧导航缓存不继承，路径和跟随器清零，nav version 重新读取）、重建追踪者角色控制器并同步 AI agent。任何失败都写 `event=load_rejected ... stage=checkpoint|state`，当前关卡继续运行。
- 当前 checkpoint 只保存 runtime POD。Flow pending 队列、Lua VM、AI 缓存、输入瞬态和资源槽都不保存；加载前的 `level` 事件已经重建了它们。

### trace

```text
event=save tick=<n> generation=<g> save_generation=<s> result=ok state_hash=<hex> user_x=<f> user_z=<f> chaser_x=<f> chaser_z=<f>
event=save tick=<n> generation=<g> save_generation=<s> result=failed
event=load tick=<n> generation=<g> save_generation=<s> result=ok state_hash=<hex> ...
event=load_rejected tick=<n> generation=<g> stage=<checkpoint|state>
```

### 验证

真实进程 `test_core_app_lifecycle_roundtrip` 包含三段：

- roundtrip：tick 2 按住 W，tick 90 保存，tick 120 松开，tick 121 卸载，tick 122 重新加载，tick 123 加载 checkpoint。断言包括：
  - 保存记录的用户和追踪者坐标与 tick 89 的 trace 一致；
  - 保存后用户继续移动；tick 122 的新关卡与保存状态不同；
  - tick 123 加载到 generation 2，`state_hash` 和四个坐标与保存时逐字相同；
  - tick 124 追踪者从恢复的位置继续（x < 3.3、z < 3.8，新关卡出生点约为 4,4），用户 z 在 7–8 之间；
  - `manifest.core` 和 `runtime_1.bin` 存在。
- load_corrupt：在同一目录把 `runtime_1.bin` 改坏后加载，写 `load_rejected stage=checkpoint`，没有 `event=load`，用户在 tick 39 → 41 之间继续前进。
- save_fail：checkpoint 路径是一个普通文件，保存写 `result=failed`，tick 11 模拟继续，那个文件内容不变。

变异：加载不恢复用户、加载保留新关卡的追踪者、保存失败时结束运行、加载被拒时修改用户位置，四处都让断言变红，恢复后通过。其中“保留新追踪者”第一次与测试修改并行执行而误报存活，按顺序重跑后被杀死。

`test_core_app_` 27/27；ASan+UBSan 14/14、TSan 14/14，无 sanitizer 报告；非图形全量 381/381。

### 限制

本 slice 只覆盖 runtime POD。BSCN/Flow/Actor/scene_state 侧车、背包、相机和昼夜时间还没有进 checkpoint；“加载创建完整候选关卡后再交换”目前由场景里先 `level` 再 `load` 两步完成，而不是 `load` 单独完成。uninterrupted 对照、第二次保存中途失败、错误 Actor generation 等失败矩阵项仍未做。

## P12 Task 8（slice 2a）：背包进 checkpoint，第二次保存失败保留上一份（2026-11-13）

### 变化

- `runtime_<g>.bin` 升到版本 2，正文 68 字节，在标志之后加 4 字节的背包物品 1 数量。版本 1 的文件现在按 `INVALID` 拒绝。
- `save` 用 `break_kernel_inventory_count` 记录数量，trace 多一个 `items=<u>` 字段。
- `load` 只允许补足：当前数量大于保存数量时以 `REJECTED` 拒绝；小于时用 `break_kernel_inventory_add` 补差。这一步和其他校验一样，在修改用户与追踪者之前完成。
- 第二次保存失败时（例如 `runtime_2.bin` 位置已有同名目录），上一代 `runtime_1.bin` 和 manifest 保持不变，`save_generation` 不递增；之后的 `load` 恢复第一次保存的状态。

### 验证

- roundtrip：tick 62 Flow 拾取 1 个物品，tick 90 保存 `items=1`；卸载、重新加载后背包为 0，加载 checkpoint 后 tick 124 的 actors 行为 `items=1`，并且加载后没有新的 `event=item`（数量不是 Flow 重新触发得到的）。
- second_save：tick 20 保存成功，tick 40 因目录占位而失败，trace 为 `save_generation=1 result=failed`；tick 60 加载得到 tick 20 的 `state_hash`；`runtime_1.bin` 仍在，占位目录也没被动。
- 变异：加载不补背包、保存时写 0、保存失败时删除上一代文件，三处都让断言变红，恢复后通过。
- `test_core_app_` 27/27；ASan+UBSan 14/14、TSan 14/14，无 sanitizer 报告；非图形全量 381/381。

### 仍未做

BSCN/Flow/Actor/scene_state 侧车、相机、昼夜时间；uninterrupted 对照；错误 Actor generation、截断 BSCN、错误 Flow 引用等失败矩阵项。

## P12 Task 8（slice 2b）：与不中断运行的对照（2026-11-13）

### 做法

同一份场景跑两次：A 在 tick 90 保存后一直跑到 tick 149；B 在 tick 90 保存、tick 91 立刻加载，一直跑到 tick 150。B 因为加载多占一个 tick，所以比较的是 A 的 tick k 和 B 的 tick k+1（k = 90..149）的 trace 正文（去掉 tick 和 generation）。

### 发现与修复

第一次对照时，用户、载具、IK、表情都逐字一致，但 locomotion 在加载后的第一帧不同：A 的速度 5.1、跑步权重 1，B 的速度 0、步行权重 1。原因是 `app_apply_state` 把 `previous_user_position_valid` 置为 false，加载后第一帧的速度因此算成 0。现在加载会把上一帧位置设成恢复的用户位置并标记为有效。修复后 user/vehicle/loco/facial/ik 60 行全部逐字一致。

追踪者不逐字一致。加载会丢弃旧路径和跟随器游标（这是计划要求的“旧 nav cache 不继承”），并在下一 tick 按当前 nav version 重新寻路，所以轨迹会分叉；60 tick 后两次运行相差约 0.55 m。测试对追踪者只断言：加载后每一 tick 都有当前版本的路径（`path_current=1`），并且 tick 92 → 150 之间 z 继续减小。

### 验证

- `test_core_app_lifecycle_roundtrip` 新增 continuation 段：B 在 tick 91 加载成功；五类事件各 60 行，与 A 逐字一致；追踪者有当前路径并持续接近。
- 变异：加载时不保留上一帧用户位置，continuation 段报告 loco 不一致，恢复后通过。
- `test_core_app_` 27/27；ASan+UBSan 14/14、TSan 14/14，无 sanitizer 报告；非图形全量 381/381。

### 仍未做

相机和昼夜目前由 tick 推导（相机跟随用户，昼夜按 tick），不是独立状态，所以没有单独保存；只有将来它们变成可变状态时才需要进 checkpoint。BSCN/Flow/Actor/scene_state 侧车，以及错误 Actor generation、截断 BSCN、错误 Flow 引用等失败矩阵项仍未做。

## P12 Task 8（slice 2c）：load 自己构建候选关卡再交换（2026-11-13）

### 变化

`core_app_level_load` 拆成两步：`core_app_level_stage` 从 BSCN 起逐阶段构建候选关卡（到 presentation 为止，不触碰当前关卡），`core_app_level_commit` 负责交换、停旧关卡音频、退役旧 generation 的资源槽、写 level_loaded 并申请 skin 槽。场景里的 `level` 事件仍然是 stage + commit。

`load` 现在不再修改当前关卡：

1. 读取 manifest、校验 payload 哈希并解码 runtime 文件；失败写 `load_rejected stage=checkpoint`。
2. 用上一次成功加载关卡的资产根（没有则用 `--assets`）构建新的候选关卡；构建失败写 `load_rejected stage=<阶段>`，候选被销毁。
3. 把保存的状态写进候选（`app_apply_state`）；失败写 `load_rejected stage=state`，候选被销毁。
4. 以上都成功才 commit：候选得到新的 generation，旧关卡按正常卸载顺序退出。

因此当前没有关卡时也能 `load`，失败的加载对当前关卡没有任何影响。

### 验证

- roundtrip：tick 123 的加载构建 generation 3，并在报告前卸载 generation 2；tick 150 再次加载同一份 checkpoint，构建 generation 4，`state_hash` 相同。
- cold_load：tick 40 保存后卸载，tick 41 没有关卡在运行；tick 42 加载构建 generation 2，用户位置等于保存值。
- load_corrupt：坏文件被拒，没有构建 generation 2，当前关卡继续前进。
- continuation、second_save 改为期望加载产生新 generation，其余断言不变。
- 变异：候选不写入保存状态、加载被拒时扰动当前关卡、直接修改当前关卡而不建候选，三处都让断言变红，恢复后通过。其中第二处第一次因隐式声明编译失败，结果作废，换成可编译写法重做。
- `test_core_app_` 27/27；ASan+UBSan 14/14、TSan 14/14，无 sanitizer 报告；非图形全量 381/381。

### 仍未做

BSCN/Flow/Actor/scene_state 侧车；错误 Actor generation、截断 BSCN、错误 Flow 引用等失败矩阵项（构建阶段的失败已经走同一条 `load_rejected stage=<阶段>` 路径，但还没有针对 checkpoint 加载的专门用例）。

## P12 Task 8（slice 3）：场景、Flow、Actor 文件进 checkpoint 与失败矩阵（2026-11-13）

### 变化

- 关卡构建时保留实际读入的字节：BSCN（来自 Runtime IO 完成消息）、`level.fg`、`actors.sidecar`。`CoreAppLevelSource` 描述每份文件的目录和文件名，`core_app_level_stage` 按它构建，场景里的 `level` 事件仍从资产目录读 `level.bscn` / `level.fg` / `actors.sidecar`。
- `save` 写四个 payload：`scene_<g>.bscn`、`flow_<g>.fg`、`actors_<g>.sidecar`、`runtime_<g>.bin`，各自经原子写入，再由一份 manifest 一次提交（kind 分别为 SCENE、FLOW、ACTORS、RUNTIME）。任何一步失败都删除本代已写的文件，旧 manifest 和上一代文件不动；成功后删除上一代的四个文件。
- `load` 先用 `core_app_checkpoint_find` 取出四条记录（每次都校验 manifest 里全部 payload 的长度和哈希），再从 checkpoint 目录构建候选关卡：场景、Flow、Actor 文件来自 checkpoint，Lua、动画和音频仍来自资产目录。因此资产目录里的 `level.bscn`、`level.fg`、`actors.sidecar` 被删除后，checkpoint 仍能单独重建关卡。

### 验证

`test_core_app_lifecycle_roundtrip` 新增或扩展：

- roundtrip：checkpoint 目录含四个 payload，三份侧车与加载时的资产 SHA-256 相同。
- 失败矩阵：每项都从同一份有效 checkpoint 复制出一个目录，用 Python 改坏其中一份文件；除最后一项外同时更新 manifest 的长度和哈希，使它通过 manifest 校验、在构建阶段失败：

  | 用例 | 改动 | 期望 |
  |---|---|---|
  | truncated_scene | `scene_1.bscn` 截到 64 字节 | `load_rejected stage=bscn` |
  | bad_flow | `flow_1.fg` 换成非法内容 | `load_rejected stage=flow` |
  | unknown_actor | `actors_1.sidecar` 中 `2 User` 改为 `2 UnknownUser` | `load_rejected stage=actor` |
  | manifest_hash | 截断 `scene_1.bscn`，manifest 不改 | `load_rejected stage=checkpoint` |

  每项都断言没有 `event=load`、没有构建 generation 2、当前关卡在 tick 39 → 41 继续前进、运行正常停止。
- second_save：第二次保存失败后，`runtime_1.bin` 和 `scene_1.bscn` 仍在，`scene_2.bscn`、`flow_2.fg`、`actors_2.sidecar` 没有残留。
- standalone：从资产副本运行并保存，删除副本里的场景、Flow、Actor 文件，再用 `1 load` 启动，checkpoint 重建 generation 1，`state_hash` 与用户位置等于保存值。
- 变异：find 不校验 payload、加载忽略 checkpoint 里的文件、保存失败不清理新文件，三处都让断言变红，恢复后通过。另一处“不经 manifest 查找、按 generation 拼场景文件名”没有被杀死：runtime 记录的查找已经校验 manifest 中全部 payload，损坏的场景文件仍在 checkpoint 阶段被拒，这是等价变异。
- `test_core_app_` 27/27；ASan+UBSan 14/14、TSan 14/14，无 sanitizer 报告；非图形全量 381/381。

### 仍未做

`scene_state_save`（物理体等场景运行态）没有写进 checkpoint（车辆和布娃娃后来已补上），动态墙由 runtime 标志重建，后经确认与直跑等价；错误 Actor generation 与 GPU/record 资源 staging 失败两项失败矩阵用例未做。

### 补充：失效 Actor 行与 render 资源 staging 失败（2026-11-14）

上面两项失败矩阵用例已补到 `test_core_app_lifecycle_roundtrip`（矩阵代码在 `engine/tests/test_core_app_lifecycle.cmake` 的 `SIM_MODE=roundtrip` 分支）。实现未改。

| 用例 | 改动 | 期望 |
|---|---|---|
| stale_actor | `actors_1.sidecar` 中 `2 User` 改为 `99 User` | `load_rejected stage=actor` |
| render_resource | `scene_1.bscn` RESOURCES chunk 第一个资源的 guid 写成 0 | `load_rejected stage=render` |

两项同样同步更新 manifest 的长度和哈希，并沿用矩阵的其余断言：没有 `event=load`、没有构建 generation 2、当前关卡在 tick 39 → 41 继续前进、运行正常停止。

- “错误 Actor generation”的含义：sidecar 每行只有“实体序号 类名”，不带 generation。实体的代际由 `parse_sidecar`（`engine/src/kernel/break_kernel_level.c`）按候选关卡自己的 world 核对，序号越界或槽位不是存活实体就返回 `BREAK_KERNEL_STALE`；`break_kernel_adopt` 再用 `world_entity_exists` 检查一次。用例让 sidecar 指向本代 world 不存在的实体。
- render staging：BSCN 没有内容校验和，guid 为 0 的资源能通过解码，由 `core_app_render_stage_level` 以 `INVALID` 拒绝。这是 record 资源表的 staging；GPU 上传失败走的是 commit 阶段的 `gpu_upload`，属于运行时致命错误，不在失败矩阵内。
- 变异：
  - `core_app_render_stage_level` 不检查 `id == 0`，render_resource 判红。
  - 只去掉 `parse_sidecar` 的越界和存活判定时没有判红，因为 `break_kernel_adopt` 的存活检查仍会拒绝，这是等价变异。两处判定同时去掉后，stale_actor 判红：拒绝阶段变成 `stage=state`。
- `test_core_app_lifecycle` 12/12 通过；ASan+UBSan 与 TSan 树的 `test_core_app_` 中，非 GPU 用例全部通过。GPU 用例（`test_core_app_gpu_*`，标签 `gpu`）在 sanitizer 树中失败，与本节无关：ASan 报 swapchain 重建路径 `vk_retire_push`（`engine/src/rhi/rhi_vk.c`）分配的退役记录泄漏，TSan 报的竞争位于 Vulkan validation layer 内部线程。这两项作为下一项单独处理。

### 补充：GPU 用例在 sanitizer 树中通过（2026-11-14）

上一段记下的 sanitizer 树 GPU 失败已经处理，计划见 `docs/superpowers/plans/2026-11-14-core-app-gpu-sanitizer-lanes.md`。

- 引擎缺陷：`vk_retire_collect_budget`（`engine/src/rhi/rhi_vk.c`）在 `retired_count == 0` 时提前返回，所以帧内回收把计数降到 0 以后，`vk_shutdown` 的全量回收不会释放 `retired` 数组本身。启动时 `rhi_set_vsync` 重建 swapchain 会分配这个数组（64 项，1536 字节），之后每次运行都泄漏。修复后，全量回收在数组仍存在时继续执行，并释放数组。
- 第三方 suppression 只加在 `test_core_app_gpu_*` 上，并且只在 Linux 的 sanitizer 树中生效：
  - ASan：`VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1`，`LSAN_OPTIONS` 指向 `engine/tests/core_app_gpu_lsan.supp`（`libnvidia-glcore.so`、`libnvidia-glsi.so`、`libEGL_nvidia.so`），并设置 `fast_unwind_on_malloc=0`。OpenGL 走 glvnd 时，NVIDIA 的 GL 模块在退出前已被卸载，泄漏栈顶只显示 unknown module；改用慢速回溯后才能回溯到仍处于映射状态的 `libEGL_nvidia.so` 帧。
  - TSan：`TSAN_OPTIONS` 指向 `engine/tests/core_app_gpu_tsan.supp`，只匹配 `libVkLayer_khronos_validation.so`。报告中的竞争发生在 validation layer 自己的队列线程与 `DestroyFence` 之间。Debug 构建默认打开 validation。
- 验证：ASan+UBSan 与 TSan 树的 GPU 用例都是 3/3，trace 中有 `result=ready` 和 `frames=64 screenshots=1`。撤掉引擎修复后，Vulkan 用例在 suppression 下仍判红，报告 `vk_retire_push` 的 1536 字节泄漏，说明 suppression 没有掩盖引擎代码。
- 边界：CI 仍用 `-LE "graphics|fuzz|gpu"` 排除这些用例，本节的证据只来自本机（Intel UHD TGL GT1 + NVIDIA 驱动并存）。

### 补充：车辆物理运行态进 checkpoint（2026-11-14）

上面“仍未做”中的场景物理运行态，本节补上车辆部分，计划见 `docs/superpowers/plans/2026-11-14-core-app-checkpoint-vehicle-state.md`。`main.c` 的 `scene_state_save` 保存相机、太阳角，以及按槽位顺序排列的全部刚体，和分代 checkpoint 不是同一种格式，这里不直接复用。

- 发现：之前读档会按场景重建车辆，底盘回到出生点，乘坐状态丢失。用户在车里时存档，读档后 `occupied=0`，轨迹和不中断的运行不一致。
- `runtime_<g>.bin` 升到版本 3，正文从 68 字节扩到 124 字节，偏移 68 起依次是：底盘 position（12 字节）、velocity（12）、orientation（16，4×f32）、angular_velocity（12）、rest_frames（4）。标志新增三位：`VEHICLE_OCCUPIED`（16）、`VEHICLE_SLEEPING`（32）、`INTERACT_DOWN`（64）。保存交互键的按住状态，是因为不保存时，存档那一刻按着的 E 会在读档后再触发一次上车或下车。控制量（throttle/steer/brake）不保存，因为 `vehicle_step` 每个 tick 都按输入重写。版本 2 的文件按版本号拒绝。
- 解码要求车辆字段全部是有限值，orientation 的长度平方必须在 (0.5, 2) 之内；不满足返回 `INVALID`，结果为 `load_rejected stage=checkpoint`。`app_apply_state` 解析底盘句柄（失效返回 STALE，结果为 `stage=state`），写回位置（同时写 `step_start_position`）、速度、朝向、角速度、静止帧数和休眠标志，以及 `vehicle.occupied` 和 `interact_was_down`。`state_hash` 覆盖新的正文，roundtrip 的哈希相等断言因此也覆盖车辆字段。
- 验证（`test_core_app_lifecycle_roundtrip`）：
  - 新增 `vehicle_continuation`：同一输入序列（走到车旁、tick 40 上车、tick 43 按住 W、tick 60 存档）跑两次，一次直跑到 tick 99，一次在 tick 61 读档后跑到 tick 100。读档后 tick 61 为 `occupied=1 throttle=1`，之后 40 个 tick 的 vehicle 行和 user 行与直跑逐字一致。改代码前这三条断言都判红。
  - 失败矩阵新增 `vehicle_nan`（底盘 position.x 写入 NaN）和 `vehicle_quat`（orientation 全写 0），两项都同步更新 manifest，期望 `stage=checkpoint`。
- 变异：不写回 occupied、不写回 position、去掉 position 的有限值检查、去掉四元数长度检查，四处都判红，恢复后 `cmp` 确认与备份逐字节一致。
- lifecycle 在 ASan+UBSan 与 TSan 树中各 12/12，normal 树非 fuzz 全量 400/400。
- 仍未做：布娃娃骨骼刚体不保存（R 键状态不进存档，读档后布娃娃为未激活）。动态墙仍由标志重建。（布娃娃已在下一小节补上；动态墙经确认按标志重建即等价，见“动态墙读档等价性”小节。）

### 补充：布娃娃运行态进 checkpoint（2026-11-14）

计划见 `docs/superpowers/plans/2026-11-14-core-app-checkpoint-ragdoll-state.md`。

- 发现：版本 3 不保存布娃娃。R 键激活后存档，读档得到的是未激活的链条，IK 立即重新求解，轨迹与不中断的运行不同。
- `runtime_<g>.bin` 升到版本 4，正文从 124 字节扩到 496 字节，文件总长 512 字节。新标志 `RAGDOLL_ACTIVE`（128）。偏移 124 起是 3 个关节的 pose 矩阵（每个 64 字节，按列主序 `c*16 + r*4` 排列）；偏移 316 + j×60 起是第 j 块骨骼刚体：position（+0）、velocity（+12）、orientation（+24，4×f32）、angular_velocity（+40）、rest_frames（+52）、body_flags（+56，bit0 = sleeping）。版本 3 的文件按版本号拒绝。
- 保存：`app_tick_ragdoll` 在布娃娃激活前把链条的 `current_pose` 复制到 `CoreLevel.ragdoll_pose`；`app_capture_state` 在激活时置标志，要求骨骼数为 3，复制 pose，并经 `physics_body_resolve` 逐块复制刚体状态。未激活时整段写 0。
- 解码：pose 和所有向量分量必须是有限值；四元数长度平方在 (0.5, 2) 之内的检查只在 `RAGDOLL_ACTIVE` 置位时做，所以未激活时的全零段能通过；`body_flags` 大于 1 时拒绝。失败一律 `INVALID`，结果为 `load_rejected stage=checkpoint`。
- 读档：`app_apply_state` 在车辆写回之后执行。候选关卡里布娃娃已激活时返回 `REJECTED`；否则把 pose 写回链条和 `ragdoll_pose`，调用 `ragdoll_activate`（失败返回 `FAILED`），再逐块写回 position（同时写 `step_start_position`）、velocity、orientation、angular_velocity、rest_frames 和 sleeping。`state_hash` 覆盖新正文。
- 不保存的部分：骨骼之间的约束没有 warm-start 冲量，由 `ragdoll_activate` 在读档时重建即可；contact 字段每个物理步都会清零。
- 验证（`test_core_app_lifecycle_roundtrip`）：
  - 新增 `ragdoll_continuation`：tick 10 按 R、tick 30 存档，一次直跑到 tick 69，一次 tick 31 读档后跑到 tick 70，两次都在存档后再按一次 R 收起布娃娃。读档后 tick 31 为 `ragdoll=1 solved=0 owned=1`，tick 30..69 与 31..70 的 ik、user、ragdoll 行逐字一致。改代码前判红。
  - 失败矩阵新增 `ragdoll_nan`（第二个 pose 矩阵的平移 x 写入 NaN）和 `ragdoll_quat`（置 `RAGDOLL_ACTIVE`，三块骨骼四元数全写 0），期望 `stage=checkpoint`。vehicle 两项的长度检查同步改为 512。
- 变异：不写回 pose、不写回骨骼刚体、去掉四元数长度检查、去掉 pose 有限值检查，四处都判红，恢复后 `cmp` 确认与备份逐字节一致。
- lifecycle 在 ASan+UBSan 与 TSan 树中各 12/12，normal 树非 fuzz 全量 400/400。
- 动态墙的处理见下一小节。

### 补充：动态墙读档等价性（2026-11-14）

计划见 `docs/superpowers/plans/2026-11-14-core-app-checkpoint-wall-state.md`。

- 结论：墙不需要额外的存档字段。墙由一个导航障碍和一个质量为 0 的静态刚体组成，刚体没有速度、休眠或接触累积，位置和形状固定；障碍只有在场和已移除两种状态。`WALL_ADDED`/`WALL_REMOVED` 两个标志就是它的全部运行态，`app_apply_state` 按标志以相同参数执行 add/remove，结果与 tick 路径一致。`runtime_<g>.bin` 保持版本 4。
- 验证（`test_core_app_lifecycle_roundtrip` 新增 `wall_continuation`）：
  - 原 continuation 在 tick 91 读档，此时墙已在场；断言读档后 tick 92 为 `nav_version=2 path_current=1`。
  - 新增一对运行，tick 380 存档，此时墙已加入并已移除（tick 379 为 `nav_version=3`）。一次直跑到 tick 439，一次在 tick 381 读档后跑到 tick 440，两次的 60 条 sim 行和 60 条 user 行逐字一致。
- 变异：让 `app_apply_state` 跳过加墙、跳过移墙，两处都判红；恢复后 `cmp` 确认与备份逐字节一致。

## P12 Task 4：ActionMap、触摸与固定步长用户控制（2026-11-13）

Task 2 节记录的 `SOURCES` 合同在本任务扩展为七个文件：原四个加 `scenario.c`、`core_app_input.c`、`core_app_simulation.c`，命名合同同步检查。

### scenario 文法

`engine/apps/core_app/scenario.h/.c` 取代 Task 3 的 `frame N load|unload|end` 子集。首行固定为 `core-app-scenario 1`，随后是 `seed N` 和非零 `fixed-dt-ns N`，之后每行一个事件：

```text
<tick> key <a-z|0-9|space> <0|1>
<tick> touch <source-id> <down|move|up|cancel> <x> <y>    # x、y ∈ [0, 1]
<tick> pad <0-3> <axis 0-5> <value ∈ [-1, 1]>
<tick> flow <event-key> <value>
<tick> save | load | unload | screenshot | quit
<tick> save-to <relative-path> | load-from <relative-path>
<tick> audio-device [<device name, rest of line>]   # 2026-11-19 补充，见文末「运行中切换播放设备」
<tick> level [asset-root]
```

tick 是不带符号的十进制，范围 1..1048576，且不得回退；`quit` 恰好出现一次，并且必须是最后一个事件。上限为 64 KiB、4096 个事件、每行 511 字节、路径 255 字节。任何违规都使整份文件 `INVALID`，输出结构清空，不执行已解析的前缀。事件数组在堆上按需扩容，不再使用约 1 MB 的栈对象。

`level [asset-root]` 是对计划文法的补充：计划中的 `load`/`load-from` 表示 Task 8 的 checkpoint 恢复，资产关卡加载需要一个独立命令。三个正式 scenario 由 baker 按新文法重新生成。当前 `core_app_run` 只执行 `key`、`touch`、`pad`、`level`、`unload` 和 `quit`，并要求 `fixed-dt-ns` 等于 16666667；`flow`、`save`、`load`、`screenshot` 等由 Task 5、8、11 接入，在此之前出现时以 `stage=scenario` 拒绝，不会被静默忽略。

### 输入与模拟

`core_app_input` 拥有自己的 `InputState` 和 `InputExtended`，`InputExtended` 初始化后不再复制。每个 tick 先推进按键边沿和触摸帧状态，再应用该 tick 的事件；对外只导出 POD 帧，包含按键、触摸点、手势和 haptic 状态。

`core_app_simulation` 在创建时绑定 9 个动作：forward、back、left、right、jump、interact、fire、save、load。键盘使用 W/S/A/D、空格、E、鼠标左键、F5、F9，手柄使用左摇杆和按钮。每个 tick 依次执行：`break_kernel_eval_actions`；把活动触摸映射成虚拟摇杆（纵向位移除以 0.1 作为 forward，横向作为 strafe，钳制到 [-1, 1]，release/cancel 的触摸不计入）；`break_kernel_move_wish`（yaw 为 0）；`character_update(CORE_APP_FIXED_DT)`；最后把位置写回 `BREAK_KERNEL_POSITION_COMPONENT`。模拟结果不读取墙钟。`core_app_accumulator_advance` 每次最多产生 8 个 substep，超出的时间计入 `dropped_ns`，不改变步长；由于应用目前只支持 fixed-step，它暂时只有单元测试。

### 关卡接线与 trace

`stage_simulation` 位于 physics 之后、AI 之前。它给 User（实体 index 2，对应场景节点 1）添加位置组件，脚底高度取节点中心减去半高。原来代表用户的 70 kg 动态 box 已删除，角色控制器是用户唯一的碰撞体，否则控制器会把自己的 box 推开。用户出生点前方 3 m 处有一个 AABB Area。Area 回调只累加计数（上限 8，溢出另计）；tick 结束后由主循环为 pad 0 请求一次 haptic。没有手柄时，trace 记录 `status=disconnected request=0`，移动不受影响。

Task 4 当时每个 tick 的顺序为：开始输入帧 → 应用本 tick 事件（遇到 `quit` 则结束）→ 模拟 → Area → `event=user tick=… x=… y=… z=…`（`%.9g`）→ `event=haptic …` → render record → audio listener。

### 验证

- `test_core_app_runtime` 共 22 项：解析器拒绝 tick 回退、tick 0 和超限 tick、4097 个事件（tick 从 1 开始，恰好 4096 个事件为 OK）、64 KiB+1、未知命令、NaN 坐标、重复 quit 和 quit 之后的事件；解析 `level`；三个正式 scenario 都能解析；输入覆盖触摸 id 复用后 generation 改变、cancel 不产生手势、按键按住与释放，以及 haptic 的 DISCONNECTED/UNSUPPORTED/排队后断开不执行、执行时携带 pad generation、换 serial 重连后旧请求为 STALE；`core_app_input_snapshot` 复制平台触摸且不修改源，ABI 版本或结构大小不符时 INVALID；模拟覆盖键盘与触摸位置一致、release/cancel 后停止、两次运行逐位相同、8 ms 与 33 ms 墙钟步进结果逐位相同，以及 accumulator 计算。每组都先在 stub 上取得 RED。
- 真实进程 CTest `test_core_app_lifecycle_input_key`、`_touch`、`_cancel`（key 模式另把 `deterministic.scenario` 运行两次并要求 trace 完全相同）：W 键 180 tick 与触摸上拖 180 tick 在 tick 180 的 trace 都是 `x=0 y=6.51925802e-08 z=15.3000059`；release/cancel 后 tick 10、11、20 的 x 和 z 不变（z=0.850000143）；Area haptic 恰好记录一次 disconnected。同一 `deterministic.scenario` 运行两次，trace 逐字节相同。
- 生产变异全部被杀死，恢复后用 `cmp` 确认字节一致：cancel 映射为 MOVE 时单元测试 13/15、进程级 cancel 用例失败；固定 dt 改为墙钟时 14/15；UNSUPPORTED 映射为 OK 时 9/10；Area enter 不计数时进程级 key/touch 用例失败；删除 4096 事件上限时单元测试 21/22。
- 回归：普通构建非图形 373 项入选，369 PASS，4 个既有文档化 SKIP（D3D12 dependency gate 与 3 个 nm 合同），0 FAIL。ASan+UBSan focused 10/10，TSan runtime+lifecycle 5/5，均无 sanitizer 报告。

### 限制

证据仍是 Linux CPU/record。没有真实 Wayland 键盘或触摸注入，没有手柄硬件或 haptic 执行，没有 GPU 和音频设备。`core_app_input_snapshot(InputState, InputExtended, frame)` 已提供从 `platform_input()`/`platform_input_extended()` 一次复制 POD 快照的入口，并校验 ABI 版本与结构大小（单元测试覆盖），但 record 模式没有窗口，`core_app_run` 尚未调用它；真实窗口后端接线与交互模式 accumulator 主循环要等 Task 11，本任务不宣称已实现。Haptic 请求的任何非 INVALID 结果只写入 trace，不终止运行；应用尚未执行 haptic pump，因为没有真实手柄后端。

## Core App Task 9：有界音频命令、null/record/device 三模式与代际隔离（2026-11-14）

### 变化

`CoreAppAudio` 从 Task 3 的 16 条 record 占位队列扩展为本任务合同：命令队列 256 条、source 槽 8 个，命令种类为 `LISTENER`、`PLAY_3D`、`POSITION`、`STOP`。入队只复制 POD 并推进序号，队列满返回 `BREAK_RUNTIME_OVERLOAD` 且计数 `overloads`，不覆盖最老命令；drain 后同一队列可再次入队。

source 槽带 generation。只有 `PLAY_3D` 认领槽位；`POSITION` 和 `STOP` 只按本代 generation 查找已有槽位，查不到即视为上一代遗留命令，计入 `stale_commands` 且不写 trace、不触碰任何槽。`STOP` 成功消费后释放该槽，使同一 index 在下一代可以被重新认领。这样“关卡 1 的迟到 STOP”永远不会停掉关卡 2 复用同 index 的 source。

启动有三种模式：`core_app_audio_start`（record，写 trace）、`core_app_audio_start_null`（无 trace sink，drain 只消费状态）、`core_app_audio_start_device`。设备路径（Task 9 slice 2 起）打开默认播放设备；只打开到 miniaudio Null 后端或没有设备时如实报告 `event=audio mode=device result=unavailable backend=<名称> fallback=null|none`：普通 `--audio=device` 降级为 null 泵并计数 `device_fallbacks`，`--audio=device --require-device` 返回 `BREAK_RUNTIME_UNAVAILABLE` 并让进程以退出码 77 结束。`core_app_run` 的 drain 调用点统一走 `app_audio_drain`，按已启动模式分派 record/null。

`BREAK_RUNTIME_UNAVAILABLE` 是新增的运行时错误值，语义是“可选外部设施缺失”，与“设施存在但行为异常”的 `BREAK_RUNTIME_FAILED` 区分；`break_runtime_error_name` 同步给出该名字。

### 验证

`test_core_app_runtime` 新增 8 项：

| 用例 | 断言 |
|---|---|
| `audio_queue_admits_two_hundred_fifty_six_commands` | 容量恰为 256，256 条全部 OK 且 `overloads=0` |
| `audio_full_queue_reports_overload_and_keeps_oldest` | 第 257 条 OVERLOAD、`overloads=1`、队头序号仍为 1；drain 1 条后可再入队 |
| `audio_record_trace_keeps_command_order_and_generation` | listener→play_3d→position→stop 的 `sequence` 与 `source` 逐行吻合 |
| `audio_source_generation_rejects_late_stop_for_new_level` | 同代 STOP 释放槽；下一代复用同 index；旧代 STOP 计入 `stale_commands` 且不动新代槽 |
| `audio_shutdown_drains_and_refuses_new_commands` | 关闭 admission 后入队 CLOSED；未 drain 时 join TIMEOUT；drain 后 join/destroy OK |
| `audio_null_mode_accepts_commands_without_a_trace` | null 模式无 trace 也能完整走完入队→drain→停止 |
| `audio_device_mode_reports_unavailable_and_degrades_to_null` | 可选设备不可用时降级 null、`device_fallbacks=1`、trace 记录 fallback |
| `audio_device_required_mode_fails_when_no_device_exists` | 必需设备不可用时返回 UNAVAILABLE 且不降级 |

真实进程用例 `test_core_app_lifecycle_load_unload` 的音频断言同步为带 `sequence`/`source` 的完整行。设备路径没有启用 `test_core_app_audio_device` 的专用 CTest：本机没有音频设备，新增该用例只会得到 UNAVAILABLE，因此不把环境缺失写成 PASS。

### 仍未做

256 条满队列的进程级压力用例。设备的打开、探测播放与关闭已在 Task 9 slice 2 补上，命令队列驱动设备已在 slice 3 补上，关卡播放事件已在 slice 4 补上，device 模式的独立音频 owner 线程已在 slice 5 补上。record/null 路径的证据是单元与真实进程 trace，不是听感验证。

## Core App Task 10：可选认证网络通道的边界层与客户端权威防火墙（2026-11-14）

### 变化

新增独立的 `core_app_network` 静态库（`engine/apps/core_app/core_app_network.c`），不改动被契约固定为七个源文件的 `core_app_runtime`。该库提供一条默认关闭的 snapshot 通道的“无状态两半”：

- **出站 snapshot**：固定小端布局，32 字节头（magic `CSNP`、version、header_bytes、frame_id、level_generation、schema_hash、entity_count）+ 每实体 24 字节（index、generation、x、y、z、flags）。`core_app_snapshot_encode` 在容量不足时不写任何字节；`core_app_snapshot_decode` 先按声明数量与 payload 长度校验再索引，未知 magic/version 直接拒绝。`core_app_snapshot_schema_hash` 对字段布局做 FNV-1a，布局不同的对端在解释任何字段前就被拒。
- **权威防火墙**：`core_app_snapshot_inbox_admit` 只把对端消息当作诊断数据消费，从不返回仿真可应用的值。未认证、未知 message id、schema 不符、level generation 与本地实时值不一致的 snapshot 分别计数并丢弃；它不持有任何关卡指针。
- **有界出站**：`core_app_snapshot_outbox` 容量 8，满则计数 `dropped` 并丢弃最年轻的一帧，绝不阻塞或回滚调用方的帧。

`core_app` 现链接 `core_app_network`（命名契约与链接契约同步更新）。`--network` 的编译开关 `CORE_APP_ENABLE_NETWORK` 仍默认关闭，真实传输路径（reactor/Session/TLS/acceptor）不在本步。

### 验证

`test_core_app_network` 10/10：

| 用例 | 断言 |
|---|---|
| `snapshot_build_rejects_entity_count_over_capacity` | 超过 64 实体返回 OVER_LIMIT |
| `snapshot_roundtrip_preserves_fields` | 字段逐位往返，编码长度等于 32+n*24 |
| `snapshot_encode_rejects_small_buffer_without_writing` | 缓冲不足时返回 OVER_LIMIT 且不写缓冲、不改 `out_size` |
| `snapshot_decode_rejects_bad_magic` | 改 magic 返回 BAD_MAGIC |
| `snapshot_decode_rejects_unknown_version` | 改 version 返回 BAD_VERSION |
| `snapshot_decode_rejects_truncated_and_over_limit_payloads` | 缺一字节 TRUNCATED；声明数量超容量 OVER_LIMIT |
| `snapshot_schema_hash_is_stable_and_layout_sensitive` | 两次调用一致且非 0 |
| `snapshot_inbox_drops_unauthenticated_and_unknown_messages` | 未认证/未知消息分别计数且 `accepted_snapshots=0` |
| `snapshot_inbox_drops_schema_mismatch_and_stale_level` | schema 不符、generation 过期分别计数，匹配时恰好接受一次 |
| `snapshot_outbox_is_bounded_and_counts_drops` | 容量 8 满后 OVER_LIMIT 且 `dropped=1`，FIFO 弹出顺序正确 |

变异：让 inbox 放行未认证消息被 `snapshot_inbox_drops_unauthenticated_and_unknown_messages` 杀死。

### 认证传输（2026-11-15）

只有 `CORE_APP_ENABLE_NETWORK=ON` 且 `BREAK_ENABLE_SNOWFLAKE=ON` 时，CMake 才编译 `apps/core_app/core_app_net_transport.c`、链接 `break_net` 并定义 `CORE_APP_NET_TRANSPORT=1`。这条路径要求 `BREAK_ENABLE_CRYPTO=ON`（AUTH-v2 需要 HMAC），否则配置期 `FATAL_ERROR`。其他组合定义 `CORE_APP_NET_TRANSPORT=0`，离线 `core_app` 不含任何 `break_net_`/`break_session_`/`snow_`/`Snow*` 符号（`test_core_app_network_offline` 用 `nm` 检查）。

命令行（仅 transport 构建接受，help 也只在该构建列出）：

```text
core_app --network --bind HOST:PORT --tls-cert PATH --tls-key PATH
         (--psk-env NAME | --keyring-file PATH) --port-file PATH
         [--net-poll-ms 0..100]
```

- 缺任一项，或 `--psk-env` 与 `--keyring-file` 同时给出或都没给，退出 2：`--network requires --bind, --tls-cert, --tls-key, --port-file and exactly one of --psk-env and --keyring-file`（2026-11-28 前的文本是 `--network requires --bind, --tls-cert, --tls-key, --psk-env and --port-file`）；
- 给了这些参数但没有 `--network`：`network options require --network`；
- `HOST:PORT` 非法：主机必须是点分十进制 IPv4，`localhost:0` 这类非数字主机和 65536 这类端口都退出 2，`invalid --bind value`；
- `--net-poll-ms` 是每 tick 等待 reactor 的毫秒数，默认 0（不阻塞 tick）。只接受 1 到 3 位十进制数字且值不超过 100（`00` 合法，`0001` 和 `101` 不合法），否则退出 2：`--net-poll-ms requires 0..100`；
- PSK 只从 `--psk-env` 指定的环境变量读取，必须是 64 位 hex，不写入 trace；全零 key 视为未设置，启动以 `stage=psk` 拒绝；key id 固定为 `coreapp1`；
- `--keyring-file PATH`（2026-11-28）：按设备发 key，替代单一 PSK。文件格式与限制是 `break_keyring` 的（每行 `<16 hex key id> <64 hex psk>`，`#` 注释、空行、CRLF，id 不重复，最多 512 KiB），服务器容量 `CORE_APP_NET_KEYRING_CAPACITY` = 1024 个 key，用 `break_keygen --max-keys 1024 <keyring> <key id> <device psk file>` 逐台添加（容量不同的 ring 在服务器上会以 `TOO_LARGE` 加载失败）。启动时文件读不到、格式错、为空或超过容量都以 `stage=keyring` 拒绝，不写 port file。启动后安装 `break_session_set_auth(break_keyring_resolve, ring)`，客户端用自己的 key id 和 PSK 做 AUTH v2；`--psk-env` 路径（`net_auth_key`，固定 `coreapp1`）不变；
- 运行中每 `CORE_APP_NET_KEYRING_RELOAD_TICKS` = 60 个 tick 重读一次文件（计数在 transport 内，level 重载导致 tick 归零不影响）。加载是全有或全无：成功时文件里删掉或改了 PSK 的 key 立即从查找中移除，revoked 回调对每个这样的 id 调 `break_session_manager_close_key_id`，把该 id 的已认证会话移到 CLOSING，同一 tick 的 `net_sync_sessions` 再用 `net_close_slot` 关闭连接；之后用该 id 的 AUTH 失败，其他 key 的会话不受影响。加载失败时保留当前 ring，并且只在状态从“已接受”变为“已拒绝”时写一行 `COREAPPTRACE version=1 event=keyring result=rejected`，文件一直坏着也只写这一行；之后第一次成功加载写 `event=keyring result=reloaded keys=N`。trace 从不包含 key 或 PSK；
- 更新 keyring 文件时必须整体替换：先写临时文件，再 `rename` 到原路径。重载可能在文件改写到一半时读取它，截断处正好落在行尾时读到的是一个合法的前缀，加载会成功，截断处之后的设备因此被当作已删除而吊销（会话被关闭）。`break_keygen` 是在文件末尾原地追加一行，读到半行时该次加载因格式错被拒、ring 不变，不会误吊销；删除或改写已有行（吊销、轮换）则应先在副本上完成再 `rename`；
- 重载间隔按 tick 计（60 个 tick），不是按时间。帧率受限时约 1 s 一次；record 车道或其他不限速的运行每秒可能有上千个 tick，重载（每次读取并解析整个文件，最多 512 KiB）也随之变得频繁；
- `event=keyring` 行与 `event=network*` 行一样属于网络诊断，比较网络运行与离线运行的 trace 时也要过滤掉（`test_core_app_network.cmake` 的 `read_core_lines` 同时排除 `event=network` 与 `event=keyring`）；
- 销毁顺序遵守 `break_keyring.h` 的约定：只有 `break_session_set_auth(NULL, NULL)` 返回 true 后才销毁 ring；清除失败（进程里还有别的会话不是 NEW）时 destroy 返回 `FAILED`，ring 与 transport 一起保留（与 PSK 相同的泄漏路径）。所有 load 与会话轮询都在 core_app 的 tick 线程上；
- 监听成功后用 `platform_atomic_writer_*` 把实际端口写入 `--port-file`（`--bind 127.0.0.1:0` 因此可用于测试），进程退出时删除该文件。

运行时：`CoreAppNetworkHooks` 把传输对象挂到 `core_app` 生命周期。`network_start` 阶段位于 audio 之后、coordinator 之前；每 tick 在 audio listener 之后最多处理 64 个 reactor 事件（等待 `--net-poll-ms`，最多 8 个连接），并只向已认证会话发送 snapshot（user `flags=1`，chaser `flags=2`）。`SEND_DRAINED` 只是流控通知，直接释放，不交给会话层。连接打开 3000 ms 内仍未认证即关闭，计入 `auth_timeouts`，空闲的 TLS 对端因此不能占满连接槽。期限按单调时钟（`time_microseconds()`，POSIX 上为 `CLOCK_MONOTONIC`，Windows 上为 QPC）计算，与 tick 无关：record 车道默认不限速，1500 tick 只需约 0.05 s，按 tick 计的期限（原先 180 tick）在这种情况下只有几毫秒。

发送前的防护：只有 reactor 事件队列为空时才发送，并且目标槽必须满足：未在关闭中、会话状态为 `AUTHENTICATED`、会话层报告的 session id 等于该槽认证时记录的 id。connection key 随传输槽复用，队列里还没处理的 close 事件对应的 key 可能已经分配给一个未认证的新连接；这两条检查防止新连接收到旧会话的 snapshot。这一竞态没有进程级复现，只靠代码审查和上述条件保证。收到的 snapshot 只进入 `core_app_snapshot_admit` 并改变计数，decode 失败或带尾部字节计为 `decode_failed`；网络输入从不写回仿真。

停止顺序：stop admission → stop producers → drain → destroy。drain 先在同一 1000 ms 单调时钟期限内以最多 10 ms 的 `break_net_reactor_drain` 时间片和既有 `net_pump` 交替执行有界半关闭，再执行核心槽位关闭和原有每轮 1 ms、最多 8 轮的事件泵；期限未完成时由 destroy 的原强制 stop 兜底。`app_rollback` 在 audio 之前调用这四个钩子。`net_destroy` 幂等：只有已经进入监听状态时才写一行 `event=network_stats`；只要 reactor 存在就调用 stop，不管启动失败停在哪个阶段（已启动的 reactor 上 `break_net_reactor_destroy` 不做任何事，acceptor 也不能在 reactor 仍持有它时销毁）。stop 成功后依次销毁 session manager、reactor、acceptor。stop 超时时写 `event=network result=stop_timeout`，有意保留 reactor 和 acceptor（泄漏），置 `leaked` 并返回 `TIMEOUT`；之后再调用 destroy 直接返回 `TIMEOUT`，不再触碰仍被泄漏 reactor 持有的 acceptor。`core_app_net_transport_free` 在 destroy 返回非 `OK` 时不释放内存（运行中的 reactor 或全局 auth 回调仍指向它）。随后清除 auth 回调；清除失败时保留 PSK（全局回调仍指向它）并返回 `FAILED`，成功时清零 PSK。最后删除 port file。

启动阶段依次为 `psk`（`--keyring-file` 时为 `keyring`）、`reactor`、`bind`、`tls`、`acceptor`、`auth`、`listen`、`port_file`。任一阶段失败写 `event=network result=rejected stage=<阶段>`，走同一清理路径，进程退出 2。

消息注册表新增 `BREAK_NET_MESSAGE_ID_CORE_SNAPSHOT = 0x4001`（v1..1，`AUTHENTICATED` phase，`IDEMPOTENT`，payload 上限 `32 + 64 × 24` 字节）。transport 用 `#error`/`_Static_assert` 锁定 id 和上限与 `core_app_network.h` 一致。

SIGPIPE：transport 构建在 `--network` 生效时调用 `signal(SIGPIPE, SIG_IGN)`，对端关闭后的写入返回 `EPIPE`，由会话层计数，进程不会被杀。离线进程不改信号处理。修复前 loopback 约 1/7 失败（`server=SIGPIPE`），修复后连续 15 次通过。

`event=network_stats` 字段按顺序为：`opened`、`closed`、`refused`（停止接入后或无空槽时被拒的连接）、`authenticated`、`snapshots_sent`、`send_overloads`、`send_closed`、`outbox_overloads`（tick 侧 outbox 满）、`auth_timeouts`、`decode_failed`、`admitted`、`rejected_unknown`、`rejected_unauthenticated`、`rejected_schema`、`rejected_stale`，以及会话层的 `session_applied`、`session_phase_rejected`、`session_invalid`、`session_handler_failed`。

### 测试

- `test_core_app_network_offline`（所有构建）：同一 scenario 离线跑两次，SHA256 相同；trace 无 network 行；无 transport 时 `nm` 扫描为 0 个网络符号。`nm` 读不了的二进制格式（`_core_app_nm_capable` 为假，即 MSVC/Clang 的 Windows PE）走 UNVERIFIED 并以 77 跳过，与其他 nm 合同一致。此前 Windows 车道在这里报 `nm output lacks core_app_run`。
- `test_core_app_network_loopback`（transport 构建且非 WIN32；客户端使用 POSIX socket）：真实 `core_app`（`--net-poll-ms 16`）与 `test_core_app_net_client` 并发运行，scenario 为 `engine/tests/data/core_app_network_loopback.scenario`（1500 tick）。客户端场景：
  - A：认证后收到 snapshot，再发旧 generation、伪造 schema、伪造位置加 16 字节尾部，以及一条可被 admit 的伪造位置包，会话不断、帧号继续增加；
  - B：不认证就发 snapshot，永远收不到 snapshot，连接保持打开；
  - C：未知 id `0x7777`，连接被关闭；
  - D：错误 PSK，连接被关闭；
  - E：只完成 TLS、不发 AUTH，认证期限到后被服务器关闭；
  - F：第二个认证对端到最后仍能收到 snapshot，证明 C/D/E 的关闭是服务器针对单个连接的动作，不是整体停止。
  - A 发完敌意包后，要等到帧号比第一帧至少大 60 的 snapshot 才关闭。原先只等下一帧，outbox 里可能已有敌意包到达前生成的帧，A 关闭时服务器还没读到最后那条可 admit 的包，`close()` 引发的 RST 会把它丢掉：连跑 9 次出现 1 次 `admitted=0`。

  驱动脚本断言 trace 不含 secret、`authenticated==2`、`opened>=6`、`snapshots_sent>=2`、`auth_timeouts>=1`、`admitted>=1`、各拒绝计数至少 1、`session_handler_failed>=2`，退出后不残留 port file，并且过滤 network 行（`event=network*` 与 `event=keyring`）后与离线 trace 逐字节相同，snapshot generation 等于 `level_loaded` generation。本机一次运行的 stats：`opened=6 closed=6 authenticated=2 snapshots_sent=6 auth_timeouts=1 decode_failed=1 admitted=1 rejected_schema=1 rejected_stale=1 session_applied=15 session_phase_rejected=1 session_invalid=0 session_handler_failed=2`。
- `test_core_app_network_start_failure`（transport 构建且非 WIN32）：缺 PSK 环境变量与全零 PSK（`stage=psk`）、坏证书（`stage=tls`）、port file 指向不存在的目录（`stage=port_file`）、格式错与不存在的 keyring 文件（`stage=keyring`）。每项断言 rc=2、无 Sanitizer 输出、无 `listening` 与 `network_stats` 行、不留 port file。另外 `--psk-env` 与 `--keyring-file` 同时给出或都没给时退出 2 并打印上面的用法错误，`--keyring-file` 不带 `--network` 报 `network options require --network`。
- `test_core_app_network_keyring`（2026-11-28，注册条件同 loopback）：真实 `core_app --keyring-file`（文件列出客户端的 `coreapp1` 和另一台设备）与 `single` 模式的客户端，断言一次认证、收到 welcome 与 snapshot、trace 不含 key 也没有 `event=keyring` 变化行。
- `test_core_app_net_transport` 的 keyring 用例（进程内真实 TLS + AUTH v2 客户端，每次读之前 tick 一次 transport）：两台设备都能认证；重载去掉 A 后 A 的连接被关闭、槽位释放、A 再连被拒、B 新老连接都正常；坏文件重载两次只写一行 `result=rejected` 且 ring 不变，修好后写 `result=reloaded keys=2`；tick 在第 60 个 tick 重读、第 59 个不读；坏文件与缺文件启动失败（`stage=keyring`、无 port file、auth 未安装）；另一 manager 持有非 NEW 会话时 destroy 返回 `FAILED` 且 ring 保留，放开后 destroy 成功并释放 ring；`create` 在 `psk_env` 与 `keyring_file` 同时给出或都没给时返回 NULL。
- `test_core_app_network_late_auth`（注册条件同 loopback）：服务器 `--net-poll-ms 1`，scenario `engine/tests/data/core_app_network_late_auth.scenario`（6000 tick），客户端以 `late-auth` 模式只运行场景 G：完成 TLS 后静默 1 s 再发 AUTH，必须收到 snapshot；驱动脚本断言 `authenticated==1`、`auth_timeouts==0`。按 tick 计期限时 RED（`g_receives_snapshot_after_late_auth` FAIL），改为毫秒期限后通过。
- `test_core_app_target_contract` 覆盖 `--net-poll-ms 101` 与 `0001` 的错误文本，并要求 `00` 不被当作 CLI 错误（参数解析接受后，因缺少 `--scenario`/`--fixed-step` 在 config 阶段以 `stage=config unsupported lifecycle configuration` 退出 2）。
- 变异：去掉“只发给已认证会话”检查 → B/C/D 三项 FAIL；把对端 snapshot 位置写进 user → `network input changed the simulation`；`net_destroy` 只在 started/listening 时调用 stop → ASan 树 start_failure 的 port_file 用例 rc=1 并报 LeakSanitizer 泄漏。三处恢复后 `cmp` 一致。评审修复前的 RED：loopback 因 `--net-poll-ms` 未知报 `unknown or malformed argument`，start_failure 报 `zero_psk: rc=0, want 2`。

### 边界

- OVERLOAD 在进程级触发不到：reactor 队列容量 256 且每 tick 都会 drain，只由 outbox 单元测试（容量 8 满后 OVER_LIMIT 且计数）和 `network_stats` 可观察性覆盖。
- CI 当前没有开启 `CORE_APP_ENABLE_NETWORK` + `BREAK_ENABLE_SNOWFLAKE` 的 job，loopback 只在本地 Fedora 网络树、ASan 树和 TSan 树验证。
- 之前典型运行中 `session_invalid` 为 16，来源是交给会话层的 `SEND_DRAINED` 事件；现在跳过该事件，值为 0。

### 物理状态哈希报告（2026-11-15）

`CoreAppNetworkHooks.tick` 新增参数 `u64 physics_hash`，由 `app_network_publish` 传入 `physics_state_hash(level->physics)`（`physics_step` 之后）。transport 持有一个 `PhysicsSyncTracker`：每个 producing tick 先 `physics_sync_record(tick, hash)`；tick 不递增导致记录被拒时（例如关卡重载后 tick 重新开始）重置 tracker 和 desync 标记再记录。随后编码一份 16 字节报告，在 snapshot 之后、同样等事件队列为空时，发给每个 `net_slot_sendable` 的槽（id `0x4002`，v1）。未认证连接收不到报告。

对端发来的 `0x4002` 由 `net_on_physics_report` 处理：`physics_sync_decode_report` 失败计 `physics_decode_failed` 并返回 false（会话层记为 handler_failed，连接不关闭）；否则 `physics_sync_check` 的结果计入 `physics_matched` / `physics_desynced` / `physics_unknown`。第一次 DESYNC 写一行 `COREAPPTRACE version=1 event=network_physics_sync result=desync tick=N`，之后的 DESYNC 只计数。处理函数不持有关卡指针，报告不会修改物理世界；修正包 `0x4003` 的发送还没接入。

`event=network_stats` 在原有字段之后追加 `physics_reports_sent`、`physics_matched`、`physics_desynced`、`physics_unknown`、`physics_decode_failed`。

测试：loopback 场景 A 在发完敌意 snapshot 后读取下一份报告（客户端按 PSYN/tick/hash 布局手工解码，不依赖 `physics_sync.c`），原样回发一次（MATCH），翻转哈希后发两次（DESYNC），再发 15 字节载荷（解码失败）。驱动脚本断言 `physics_reports_sent>=2`、`physics_matched>=1`、`physics_desynced>=2`、`physics_decode_failed>=1`，desync 行恰好一行且 tick 等于客户端收到的报告 tick，离线 trace 对比仍逐字节相同（`event=network` 前缀的行被过滤）。本机一次运行：`physics_reports_sent=64 physics_matched=1 physics_desynced=1 physics_unknown=0 physics_decode_failed=1`（重复 DESYNC 测试加入前）。9 项变异全部被捕获。验证树为 `build-core-app-net`（Snowflake + CRYPTO + `CORE_APP_ENABLE_NETWORK=ON`，全量 414/414）；CI 仍没有开启该组合的 job。
- 发送前的 key 复用防护（队列为空才发送、session id 必须一致）没有进程级复现。
- PSK 环境变量在 start 读取后立即从进程环境删除，见下方「PSK 读取后删除环境变量」。

### 补充：PSK 读取后删除环境变量（2026-11-15）

- 新函数 `core_app_net_take_secret_env(name, out, size)` 位于 `core_app_network`（带单元测试的库），替换 transport 内原来的 `net_hex_decode(getenv(...))`。它要求值恰好是 `2*size` 位 hex（大小写均可）且不全为 0，解码后无论成功与否都调用 `unsetenv`（Windows 为 `_putenv_s(name, "")`）删除该变量；失败时用 volatile 写把 `out` 清零。之后的 `getenv` 和子进程都看不到这个密钥。
- 时机是 `net_start` 的 `psk` 阶段，也就是读取的同时删除，而不是等到退出。这样即使进程异常终止，运行期间也不会再有代码读到它。
- 边界：内核在 exec 时给出的初始环境块（`/proc/<pid>/environ`）不会被改写；同用户的其他进程仍能从那里读到启动时的值。这和 editor `--remote` 推荐用文件传 PSK 的理由相同。
- 测试：`test_core_app_network` 新增 2 项（共 12 项），覆盖正确值解码并删除变量、再次调用失败，以及全零、63 位、65 位、非 hex 四种坏值都返回失败、删除变量并清零输出，参数为空时失败。先链接 RED（未定义符号），再 GREEN。变异：只在成功时删除变量，坏值用例判红（`getenv(...) == NULL is false`），恢复后 `cmp` 一致。network 树 `test_core_app_network*` 5/5（含 loopback、late_auth、start_failure），ASan 树 3/3，libFuzzer network 1/1，normal 树 `-L core_app` 非 GPU 31/31。

## Core App Task 12：确定性 fuzz、三棵验证树与 no-tests 真实进程（2026-11-14）

### 变化

新增两个显式 fuzz target（`EXCLUDE_FROM_ALL`，只在 fuzz lane 构建）：

- `fuzz_core_app_checkpoint`：经真实 writer 造出一份有效 checkpoint，每轮从干净状态重建 `valid` 与 `sentinel` 两棵树，对 manifest 做五类变异（截断、单比特翻转、4 字节全 1、清零连续区、随机字节）。每次变异后调用真实 `core_app_checkpoint_probe`，接受则再走 `core_app_checkpoint_find`；同时断言 `sentinel` 目录字节不变且仍能 probe，证明被拒的变异不会污染无关 state。200 次固定 seed 得到 `accepted=45 rejected=155`，重复运行逐位一致。
- `fuzz_core_app_scenario`：对合法 scenario 文本做四类变异（整行替换为敌意变体、任意字节截断、控制字符注入、追加数字），每次调用真实解析器。断言解析成功时事件数不超过上限，解析失败时 `event_count == 0`（拒绝的文档不得留下部分事件）。

fuzz smoke 在 `ENGINE_BUILD_FUZZ_SMOKE=ON` 下注册为 `fuzz_core_app_checkpoint_smoke`（200 次，seed 31）与 `fuzz_core_app_scenario_smoke`（500 次，seed 37），同其余七个 fuzz smoke 一样带 `fuzz` 标签。

### 验证

- 普通树 fuzz lane：9/9 PASS（新增两项 + 既有七项）。
- ASan+UBSan 树：`fuzz_core_app` 两项 + `test_core_app_runtime`、`test_core_app_network` 与 12 项 lifecycle 共 16/16 PASS，无 sanitizer 报告。
- TSan 树：`test_core_app_runtime`、`test_core_app_network`、lifecycle 全绿，无 TSan 报告。
- no-tests 树：`core_app` 在无测试构建下仍可构建并跑完整个生命周期。

### 仍未做

fuzz corpus 不落盘、无 libFuzzer 结构感知；`fuzz_core_app_network` 未做（snapshot 编解码已有确定性单元测试覆盖边界，但没有对应变异 fuzzer；已在 2026-11-14 补上，见下一小节）。Task 11 的真实 GPU 像素证据不在本步。

### 补充：`fuzz_core_app_network`（2026-11-14）

新增 `engine/tests/fuzz_core_app_network.c`，只链接 `core_app_network m`，参数为迭代次数和 seed，同一 seed 输出逐位一致。

每轮先用 `core_app_snapshot_build` 生成 0..64 个实体的快照（坐标有 1/4 概率取 NaN、±Inf、非规格化数或 -0 的位型），用 `core_app_snapshot_encode` 编码，再以 7/8 概率做五类变异之一：翻转任意字节；截断到任意长度；改写偏移 28 的 count（0、1、63、64、65、`UINT32_MAX` 或随机值）；改写 magic、version 或 header_bytes；尾部追加最多 64 个随机字节。变异后的字节复制到恰好 `size` 字节的堆块再解码，越界读会被 ASan 抓到。

断言：

- 解码结果与独立的参考模型一致：size<32 → TRUNCATED；magic 不符 → BAD_MAGIC；version≠1 或 header_bytes≠32 → BAD_VERSION；count>64 → OVER_LIMIT；size<32+24·count → TRUNCATED；其余 → OK。
- 拒绝时 `out` 与调用前填入的 0xA5 哨兵逐字节相同。`core_app_network.h` 的 decode 注释已写明这一约定。
- 接受时重新编码的字节等于 payload 的前 `needed` 字节（尾部垃圾被忽略，不被解释）。
- 接受的快照送入随机初始化的 inbox（authenticated、admission id、peer schema 各自随机）调用 1..4 次 `core_app_snapshot_admit`，结果与参考模型（unauth → unknown message → schema → stale → admitted）一致，五个计数之和等于调用次数。
- 再推入长期存在的 outbox，与影子环形队列比较：容量 8，`enqueued+dropped` 等于推入次数，弹出按 FIFO 返回 frame_id。

注册为 `fuzz_core_app_network_smoke`（2000 次，seed 41，`fuzz` 标签）。CI 的 ASan fuzz 列表和两个 “Build fuzz targets” 步骤都已加入该目标；`test_wayland_ci_migration_contract` 现在要求三个 core_app fuzz 目标在 ci.yml 中各出现至少 3 次，改 ci.yml 前该契约 RED。

证据：

- seed 41：`accepted=1050 rejected=950 admitted=138 truncated=399 bad_magic=115 bad_version=182 over_limit=254 enqueued=1018 dropped=32`；50000 次 seed 7 通过。
- ASan+UBSan 树 20000 次无报告。
- 三处变异都判红：去掉 decode 的 `size < needed` 检查（第 0 轮）；去掉 header_bytes 检查（第 31 轮）；admit 跳过 generation 检查（第 12 轮）。
- normal 树全量非 fuzz 400 项通过。

仍未做：没有落盘 corpus，也没有 libFuzzer 覆盖率引导；fuzzer 不经过真实 socket 或 `break_net` 会话层。（落盘 corpus 已在下一小节补上。）

### 补充：`fuzz_core_app_network` 落盘 corpus（2026-11-14）

计划见 `docs/superpowers/plans/2026-11-14-fuzz-core-app-network-corpus.md`。

- 仓库新增 `engine/tests/data/core_app_network_corpus/`，17 个 `.bin` 文件，每个是一份 snapshot 线上字节。文件名前缀是期望的解码结果：`ok`（空、1 个、64 个实体、NaN/Inf/非规格化坐标、尾部多 16 字节）、`truncated`（0 字节、头少 1 字节、实体少 1 字节、满载少一个实体、count=1 但没有实体）、`bad_magic`、`bad_version`（version 0、version 2、header_bytes 31）、`over_limit`（count 65、count `UINT32_MAX`）。
- `fuzz_core_app_network --emit-corpus <dir>` 用固定构造重新生成这些文件，不用随机数；重新生成的结果与仓库中的文件逐字节相同。
- `fuzz_core_app_network --replay <file>...` 逐个检查：解码结果等于文件名前缀，也等于参考模型；拒绝时 `out` 保持 0xA5 哨兵；接受时重新编码等于 payload 前 `needed` 字节，`schema_hash` 等于当前布局的哈希（布局变化后必须重新生成 corpus），并且认证 inbox 在 generation 相同时 ADMITTED、不同时 STALE_LEVEL。前缀未知或五种结果有任何一种缺失都失败，避免目录为空时假通过。
- CMake 在 `ENGINE_BUILD_FUZZ_SMOKE=ON` 下用 `file(GLOB CONFIGURE_DEPENDS)` 把文件作为参数注册 `fuzz_core_app_network_corpus`（`fuzz` 标签）。目录通过参数传入，不依赖 dirent，Windows 通道也能跑。CI 已构建该 target 并运行 `-L fuzz`，ci.yml 不需要改。

证据：

- RED：目录为空时测试失败（`corpus has no 'ok' file`）。
- GREEN：`replayed=17 ok=5 truncated=5 bad_magic=2 bad_version=3 over_limit=2`。
- 变异：去掉 decode 的 `size < needed` 检查，`truncated-count_without_entities` 判红；去掉 header_bytes 检查，`bad_version-header_bytes` 判红。恢复后通过，源文件与备份逐字节一致。
- normal 树：非 fuzz 400/400（4 个既有 SKIP），fuzz 11/11。ASan+UBSan 树：三个 core_app fuzz target 共 4 项全部通过，无报告。

仍未做：libFuzzer 覆盖率引导与结构感知变异；checkpoint 和 scenario fuzzer 还没有落盘 corpus（scenario 已在下一小节补上）。

### 补充：`fuzz_core_app_scenario` 落盘 corpus 与 pad 范围修复（2026-11-14）

计划见 `docs/superpowers/plans/2026-11-14-fuzz-core-app-scenario-corpus.md`。

- 仓库新增 `engine/tests/data/core_app_scenario_corpus/`，40 个 `.scenario` 文件，前缀 `accept-`（10 个）或 `reject-`（30 个）写明期望的解析结果。覆盖：全部命令、CRLF、注释与空行、无结尾换行、tick 上限 1048576、同 tick 多事件、u64 最大 seed；恰好 4096 事件与 4097 事件；恰好 511 字节行与 512 字节行；超过 64 KiB；NUL 与控制字节；quit 之后的事件、重复 quit、缺 quit；tick 为 0、超限、倒退；`..` 与绝对路径；touch 越界、NaN、未知 phase；pad 序号与轴越界；flow key 溢出与值越界；key 状态与键名非法；多余字段与未知命令。
- `fuzz_core_app_scenario --emit-corpus <dir>` 用固定文本重新生成，结果与仓库文件逐字节相同。`--replay <file>...` 经真实 `core_app_scenario_load` 读文件：reject 必须返回 INVALID 且 `event_count == 0`、`events == NULL`；accept 必须返回 OK，事件数 1..4096，最后一个事件是 QUIT，tick 单调不减且在 1..1048576 内。前缀未知或缺少任一前缀都失败。注册为 `fuzz_core_app_scenario_corpus`（`fuzz` 标签）。`.gitattributes` 把该目录标为 binary，CRLF 与控制字节样例在任何平台检出都不变。
- **真实缺陷**：`decimal_u64` 的溢出判断 `value > (limit - digit) / 10` 在 `digit > limit` 时无符号下溢，因此单个数字超过上限也被接受：`pad 4 …` 与 `pad 0 6 …` 原本解析成功，违反上方文法 `pad <0-3> <axis 0-5>`。`core_app_input.c` 在使用前还会按 `INPUT_MAX_PADS`/`INPUT_MAX_AXES` 再检查，所以没有越界访问，但应用会把一份不合法的文档当成合法。修复为先判断 `digit > limit`。`test_core_app_runtime` 新增 `scenario_rejects_pad_index_and_axis_beyond_limit`，修复前判红，修复后 49/49。

证据：

- RED：目录为空时测试失败；生成后 `reject-pad_axis` 判红，暴露上述缺陷。GREEN：`replayed=40 accept=10 reject=30`。
- 变异（每次恢复后源文件与备份逐字节一致）：撤销 digit 修复，`reject-pad_axis` 判红；允许 quit 之后的事件，`reject-event_after_quit` 判红；去掉 4096 事件上限，`reject-over_max_events` 判红；允许 `..` 路径，`reject-parent_path` 判红。
- normal 树：非 fuzz 400/400，fuzz 12/12。ASan+UBSan 树：三个 core_app fuzz target 与 `test_core_app_runtime` 共 6 项通过，无报告。TSan 树：`test_core_app_runtime` 49/49，无报告。

仍未做：checkpoint fuzzer 的落盘 corpus；libFuzzer 覆盖率引导。（checkpoint corpus 已在下一小节补上。）

### 补充：`fuzz_core_app_checkpoint` 落盘 corpus（2026-11-14）

计划见 `docs/superpowers/plans/2026-11-14-fuzz-core-app-checkpoint-corpus.md`。

- 仓库新增 `engine/tests/data/core_app_checkpoint_corpus/`，39 个 `.core` 文件，每个是一份 `manifest.core` 字节。文件名前缀写明期望结果：
  - `ok-`（4 个）：基本 4 条记录、generation 为 u64 最大值、RUNTIME 排在第一条、只有 RUNTIME 一条。probe 与 find(RUNTIME) 都返回 OK，find 返回的 generation、kind、size、hash、name 与样例字节中的 RUNTIME 记录一致。
  - `nofind-`（3 个）：缺 RUNTIME、两条记录都是 RUNTIME kind、RUNTIME 记录改成未知 kind 99。probe 返回 OK，find(RUNTIME) 返回 INVALID。
  - `invalid-`（28 个）：magic、version、header_bytes、size 字段（含高 32 位）、保留字、generation 为 0、count 为 0、count 与长度不符、截断一字节、name_len 为 0、偏短、偏长、名字填充非 0、kind 为 0、payload 哈希错、payload 大小错、payload 文件不存在、名字以 `.` 结尾、含 `..`、`/`、`\`、空格、名字为 `MANIFEST.CORE`、大小写不同的重名、完全相同的重名、不足 40 字节、空文件。probe 与 find 都返回 INVALID。
  - `overload-`（4 个）：count 为 17、name_len 为 64、payload 大小超过 64 MiB、文件超过 1448 字节。probe 与 find 都返回 OVERLOAD。
- `fuzz_core_app_checkpoint --emit-corpus <dir>` 用测试内独立的编码器生成样例，不调用生产 writer，所以 corpus 固定的是磁盘格式本身。重新生成的结果与仓库文件逐字节相同。
- `fuzz_core_app_checkpoint --replay <file>...` 在临时目录写入 fuzzer 固定的 4 个 payload（scene、flow、actors、runtime），把每个样例复制成 `manifest.core` 后调用真实的 `core_app_checkpoint_probe` 与 `core_app_checkpoint_find`。全部样例跑完后检查 4 个 payload 字节未变，再删除临时目录。前缀未知或四种前缀缺任何一种都失败。注册为 `fuzz_core_app_checkpoint_corpus`（`fuzz` 标签）。`.gitattributes` 把该目录标为 binary。
- 随机变异模式结束时现在会删除 `valid`、`sentinel` 和根临时目录。之前只删 `manifest.core`，每次运行都在构建目录里留下一个 `fuzz_core_app_ckpt_<pid>` 目录。

证据：

- RED：目录为空时测试失败。GREEN：`replayed=39 ok=4 nofind=3 invalid=28 overload=4`。
- 变异（每次恢复后源文件与备份逐字节一致）：去掉 `duplicate_name` 检查，第一版 corpus 没有判红。原因是大小写不同的重名样例让第二条记录指向不存在的文件，在 payload 校验处就被拒绝了。补上 `invalid-name_duplicate_exact`（同一 payload 以同名列出两次）后判红。去掉保留字检查，`invalid-reserved_word` 判红；find 不拒绝重复 kind，`nofind-duplicate_runtime_kind` 判红；去掉 payload 哈希比较，`invalid-payload_hash` 判红。
- normal 树：非 fuzz 400/400，fuzz 13/13。ASan+UBSan 树：三个 core_app fuzz target 共 6 项通过，无报告。

仍未做：libFuzzer 覆盖率引导。

### 补充：libFuzzer 覆盖率引导（2026-11-15）

- `engine/tests/fuzz_core_app_network.c` 把逐 payload 的检查提取为 `check_payload`：精确大小的堆拷贝、与参考模型比较 decode 结果、拒绝时 `out` 不变、接受时重新编码逐字节一致并以 live/stale 各过一次准入防火墙。`--replay` 与 libFuzzer 入口共用它。
- 以 `CORE_APP_LIBFUZZER=1` 编译时文件导出 `LLVMFuzzerTestOneInput`（不含 `main`），任何检查失败即 `abort()`。新选项 `ENGINE_BUILD_LIBFUZZER`（默认 OFF，仅 Clang）构建 `libfuzz_core_app_network`，注册 `libfuzz_core_app_network_run`（标签 `fuzz;libfuzzer`）：`-runs=200000 -seed=1 -max_len=2048`，种子为已提交 corpus，新输入写入构建树。
- CI 新增 `lane-libfuzzer-linux-clang`（clang-18 + ASan/UBSan），失败时上传 `crash-*`/`leak-*`/`timeout-*`。镜像加装 `libclang-rt-18-dev`，候选 smoke 链接并运行一个空 fuzzer。

证据：

- RED：加入 `-fsanitize=fuzzer` 后链接失败（`multiple definition of main`、`undefined reference to LLVMFuzzerTestOneInput`）。GREEN：本机 clang 22.1.8，种子 16 个文件，`INITED cov: 53 ft: 72`，200000 次约 1 s 完成。
- 变异：把 decode 的截断判断放宽一个实体（`size + CORE_APP_SNAPSHOT_ENTITY_BYTES < needed`），未加载种子 corpus 的 libFuzzer 运行报 `heap-buffer-overflow` 并退出 1。恢复后源文件与备份 `cmp` 一致。
- normal 树 `fuzz_core_app_network_smoke`、`_corpus` 2/2；CI 合同 10/10（`test_ci_image_contract` 与 `test_ci_image_fix2` 的使用方数量改为 11，并要求新车道与镜像 smoke 存在）。

仍未做：结构感知变异（自定义 mutator）。scenario 与 checkpoint 的入口见下两节。

### 补充：scenario 解析器的 libFuzzer 入口与被测模块插桩（2026-11-15）

- `engine/tests/fuzz_core_app_scenario.c` 新增 `check_accepted`：接受的场景必须有事件、不超过 `CORE_APP_SCENARIO_MAX_EVENTS`、`has_quit` 且最后一个事件是 QUIT，tick 在 1..`CORE_APP_SCENARIO_MAX_TICK` 内且不递减。`parse_and_check`（变异运行与 libFuzzer）和 `--replay` 共用它，所以变异运行现在也检查 tick 顺序，之前只检查事件上限。
- `CORE_APP_LIBFUZZER=1` 时导出 `LLVMFuzzerTestOneInput`：把输入拷到精确大小的堆缓冲区（不补 NUL，size 为 0 也分配），检查失败即 `abort()`。目标 `libfuzz_core_app_scenario`，测试 `libfuzz_core_app_scenario_run`：`-runs=200000 -seed=1 -max_len=70000`（大于 64 KiB 上限，能走到大小拒绝路径），种子为 `tests/data/core_app_scenario_corpus`。
- 修正：两个 libFuzzer 目标都把被测源文件直接编进目标（`apps/core_app/scenario.c`、`apps/core_app/core_app_network.c`），不再链接 `core_app_runtime`/`core_app_network` 归档。归档是用普通选项编译的，没有 `-fsanitize=fuzzer` 的覆盖插桩，上一节的 `cov: 53` 只统计了测试文件本身。改后 `nm` 显示两个被测 .o 都含 `__sancov` 符号。
- CI 车道 `lane-libfuzzer-linux-clang` 同时构建两个目标，`ctest -L libfuzzer` 跑两项。

证据：

- RED：只加 CMake 目标时链接失败（`multiple definition of main`、`undefined reference to LLVMFuzzerTestOneInput`）。
- GREEN（clang 22，ASan/UBSan）：scenario `INITED cov: 349 ft: 790`，200000 次后 `cov: 386 ft: 1566`，约 9 s；network 改为插桩后 `INITED cov: 226`，`DONE ft: 716`。
- 变异：把 `scenario.c` 的 tick 递减判断改成恒假（`... && tick == 0u`），libFuzzer 报 `fuzz_core_app_scenario: parse: event 1 has tick 4` 并 `deadly signal`。恢复后 `git diff` 为空，重跑 4/4。
- normal 树与 ASan 树 `fuzz_core_app_{scenario,network}_{smoke,corpus}` 各 4/4；CI 合同 10/10。

仍未做：结构感知变异。checkpoint 的入口见下一节。

### 补充：checkpoint 读取器的 libFuzzer 入口（2026-11-15）

- `engine/tests/fuzz_core_app_checkpoint.c` 新增 `check_manifest`：把输入写成 `manifest.core`，放在四个固定载荷旁边，调用 `core_app_checkpoint_probe` 与 `core_app_checkpoint_find(RUNTIME)`，检查对任何输入都成立的不变量：
  - probe 与 find 只返回 OK、INVALID、OVERLOAD，出现 FAILED（文件 IO 失败）视为缺陷；
  - probe 不是 OK 时，find 返回同一个错误；
  - probe 是 OK 时，find 不会是 OVERLOAD；find 是 INVALID 时，manifest 字节里 RUNTIME 记录必须不是恰好一条（缺失或重复）；
  - find 是 OK 时，manifest 字节里恰好一条 RUNTIME 记录，且 find 返回的 kind、size、hash、name 与 generation 和它一致（沿用 `check_found_record`）。
- `--replay` 复用 `check_manifest`，再按文件名前缀（ok/nofind/invalid/overload）精确比较结果，因此回放现在也检查上面的不变量。
- `CORE_APP_LIBFUZZER=1` 时导出 `LLVMFuzzerTestOneInput`：首个输入时在工作目录建 `fuzz_core_app_ckpt_<pid>/libfuzz/` 并写入四个载荷，之后复用；每个输入拷到精确大小的堆缓冲区再检查，失败即 `abort()`；每 256 个输入重读一次载荷，读取器若改写载荷即 `abort()`；`atexit` 删除临时目录。
- 目标 `libfuzz_core_app_checkpoint` 把 `apps/core_app/core_app_checkpoint.c`、`src/platform/platform_fs.c`、`src/core/log.c` 直接编进目标（都带覆盖插桩，后两者只依赖 libc）。测试 `libfuzz_core_app_checkpoint_run`：`-runs=50000 -seed=1 -max_len=2048`（大于 1448 字节的 manifest 上限，能走到 OVERLOAD），种子为 `tests/data/core_app_checkpoint_corpus` 的 39 个文件，`WORKING_DIRECTORY` 为构建树。CI 车道 `lane-libfuzzer-linux-clang` 同时构建三个目标。

证据：

- RED：只加 CMake 目标时链接失败（`multiple definition of main`、`undefined reference to LLVMFuzzerTestOneInput`）。
- GREEN（clang 22，ASan/UBSan）：50000 次 `DONE cov: 338 ft: 776`，约 2 s；结束后构建树不残留 `fuzz_core_app_ckpt_*`。另跑 400000 次，RSS 稳定在约 412 MB，没有持续增长。
- 变异：让 `core_app_checkpoint_find` 不再拒绝重复 kind（`if (found && kind == 0u)`），libFuzzer 报 `find OK with 2 RUNTIME records` 并 `deadly signal`。恢复后 `git diff` 为空。
- libfuzzer 树 `ctest -L libfuzzer` 3/3；normal 与 ASan 树 `fuzz_core_app_{checkpoint,scenario,network}_{smoke,corpus}` 各 6/6；CI 合同 10/10。

历史时点仍未做结构感知变异；载荷文件本身不参与 libFuzzer 变异（固定四个载荷，只变异 manifest）。checkpoint 的结构化变异由下一节补齐。

### 补充：结构化 checkpoint fuzz 与共享 custom mutator（2026-12-04）

- 新公共测试入口 `core_app_checkpoint_mutate(uint8_t *data, size_t size, size_t max_size, unsigned int seed)` 是普通 fuzzer 和 libFuzzer 共用的唯一有界实现。局部 LCG 不读写普通 fuzzer 的 `rng_state`；操作固定为 bit flip、敌意小端 word、zero run、truncate、insert byte、delete byte、duplicate run，以及空输入写入容量受限的 `CORECKPT` 前缀。NULL、零容量和 `size > max_size` 返回 0；插入/复制前先检查完整增量，容量不足退化为原位 bit flip。索引按 `size_t` 边界生成，大于 32 位的范围使用两次 LCG 合成 64 位值，不做可能截断为零的 `size_t`→`uint32_t` 模数转换。
- `fuzz_core_app_checkpoint --structured <iterations> <seed>` 在普通随机解析之前严格处理参数：迭代范围 1–1000000，种子范围 0–`UINT_MAX-1`，只接受完整十进制数字；非法 structured 参数和未知 `--` 选项退出 2，不回退到随机 smoke。每轮以 `iteration % 4` 选择独立 encoder 生成的基本、缺 RUNTIME、坏 magic、count=17 四种起点之一，复制到 `CORPUS_MAX_BYTES` 工作区后以 `seed + iteration` 变异，再经 `check_manifest` 分类为 `ok/nofind/invalid/overload`。invariant 失败立即失败；成功必须恰好执行请求轮数、四个 payload 不变且四个计数都非零。合法但太短的运行也可能因覆盖不足退出 1，这与参数解析拒绝不同。所有 structured 成功/失败出口都删除 `fuzz_core_app_ckpt_<pid>/structured` 及其根目录。
- `CORE_APP_LIBFUZZER=1` 导出只转发上述 helper 的 `LLVMFuzzerCustomMutator`；普通和 libFuzzer 目标都编译 `fuzz_core_app_checkpoint_mutator.c`，没有第二份 switch。新增 `test_core_app_checkpoint_mutator`（`headless;fuzz`）、`fuzz_core_app_checkpoint_structured`（4000、seed 41）、`fuzz_core_app_checkpoint_cli` 和 `fuzz_core_app_checkpoint_structured_wrapper_selftest`。structured CTest 通过 wrapper 执行真实 CLI，先断言进程 exit 0，再要求 stderr 为空、stdout 完整匹配 iterations/seed 与四类非零计数并校验计数总和，全部通过才输出成功标记，不再使用 `PASS_REGULAR_EXPRESSION`。selftest 只在 binary tree 生成 CMake test double，验证完整成功行后非零退出被诊断拒绝、exit 0 但缺类别被拒绝以及真实 4000/41 正例；`CHECKPOINT_TEST_DOUBLE` 是与正式 `CHECKPOINT_FUZZER` 互斥的 selftest 专用入口。CLI 合同继续覆盖参数边界、确定性、短运行覆盖失败、普通随机模式和临时目录清理。

实际 RED/GREEN 与数量：

- helper 尚未创建时，配置 generate 按预期以缺少 `tests/fuzz_core_app_checkpoint_mutator.c` 失败（exit 1）。最小实现后普通和独立 Clang ASan/UBSan 的 helper CTest 各 1/1 PASS，直接测试 5/5；其中容量 1–80、每个合法输入尺寸和 256 个 seed 共执行 849920 组有界/canary/确定性组合，另有 NULL、零容量、空输入和不同 seed 用例。
- 旧 structured CLI 对 `--structured 20 41` 退出 0，却打印普通随机 `iterations=500 accepted=156 rejected=344`，没有 structured 输出，构成驱动 RED。实现后普通 focused **5/5 PASS**（并行 3），4000 次固定种子实际输出 `ok=61 nofind=80 invalid=3394 overload=465 seed=41`，总和恰好 4000；200 次两次输出逐字一致。
- 临时把覆盖门改为只检查 `ok`，并把每轮改成未变异的合法基本起点后，200 次输出 `ok=200 nofind=0 invalid=0 overload=0`，structured 与 CLI CTest **0/2 PASS、2 FAIL**（exit 8）。从备份逐字恢复后 focused 再次 **5/5 PASS**；变异未提交。
- Clang 23.1.6 + ASan/UBSan 的真实 `libfuzz_core_app_checkpoint_run` 明确打印 `found LLVMFuzzerCustomMutator`，完成 `Done 50000 runs`，最终 `cov: 338 ft: 765`，CTest **1/1 PASS**，无 sanitizer 报告和 scratch 残留。本组证据仅覆盖当前 Linux 构建；Windows/macOS 原生运行不在本任务收据内。

评审加固（Task 6）：最小临时 CTest 项目用原 structured 正则和真实格式的成功行复现了子进程 exit 1 仍被 CTest 判 PASS。新增的 wrapper selftest 先因 wrapper 不存在而 RED；实现后，late-exit double 在打印完全匹配的成功行后 exit 1，wrapper 以包含 `exit code 1` 的诊断拒绝，missing-category double 虽 exit 0 也因 `nofind=0` 被拒绝，真实 4000/41 正例被接受。最终普通 focused 精确六项 **6/6 PASS、0 SKIP、0 FAIL、0 Not Run**，helper 直接 **5/5**；独立 Clang ASan/UBSan helper 本 fix 重跑 **1/1 PASS**，无 sanitizer/leak 诊断。上述 50000-run libFuzzer 是 Task 3 保留证据，本 fix 未重跑，也未运行普通全量。

### 补充：stop 超时 `leaked` 路径的单元测试（2026-11-15）

- 新增 `test_core_app_net_transport`（仅在 transport 编译且非 Windows 时构建）。它把 `core_app_net_transport.c`、`platform_fs.c`、`time.c` 直接编进测试，并链接 `break_net_test`，以便使用 `break_net_reactor_step_delay_for_test`。
- transport 新增两个只在 `CORE_APP_NET_TRANSPORT_TESTING` 下编译的函数：
  - `core_app_net_transport_reactor_for_test` 返回当前 reactor；
  - `core_app_net_transport_reclaim_for_test` 在阻塞的 step 返回后停止并销毁保留的 reactor 和 acceptor，然后释放 transport。
  正式 `core_app` 不定义这两个宏，`nm` 中 `_for_test` 符号数为 0。生产行为没有改动，stop 超时仍为 1000 ms。
- 测试流程：用 Snowflake fixture 证书在 `127.0.0.1:0` 启动 transport，给下一次 step 注入 1500 ms 延迟，在另一线程调用 `break_net_reactor_step`，主线程调 `destroy`。断言如下：
  - 返回 `TIMEOUT`；
  - trace 中有 `event=network result=stop_timeout`；
  - port file 已删除；
  - reactor 指针保留且 `stop_pending`；
  - 第二次 `destroy` 仍返回 `TIMEOUT`；
  - `core_app_net_transport_free` 不释放内存。
  step 线程 join 后，由 reclaim 清理，因此 ASan 不报泄漏。
- 并发安全：`net_destroy` 在 stop 超时后才销毁 session manager。正在运行的 step 只调用 `break_net_drain_outbound` 和 `SnowNetThreadStep`，不回调 manager（manager 只在 `net_pump` 中被读取，而 `net_pump` 运行在调用 destroy 的同一线程）。TSan 树运行该测试没有报告。

证据：

- RED：只加测试与声明时链接失败（`undefined reference to core_app_net_transport_reactor_for_test`）。
- GREEN：network 树 1/1，约 1.5 s；ASan 与 TSan 树各 1/1。
- 变异各自判红，恢复后 `cmp` 一致：不置 `leaked`；改掉 `stop_timeout` trace；超时时保留 port file；超时返回 `OK`。
- network 树 `core_app|break_net|break_session` 41/41（3 项按设计 Skipped）；normal 树 CI 合同、release config 与 `test_core_app_network` 12/12。

## Core App Task 11（slice 1）：真实窗口设备通道、截图写盘与截图事件（2026-11-14）

### 变化

新增 `engine/apps/core_app/core_app_gpu.c/.h`，只链接进 `core_app` 可执行文件，`core_app_runtime` 的七个源文件契约不变。record lane 完全不触碰它，所以无显示器的机器仍是合法的 record 宿主。

- `--render=vulkan|opengl` 现在被接受（`--render=record` 仍是默认）。`--screenshot` 只在 GPU lane 允许，record lane 传它会明确退出 2。
- `core_app_gpu_create` 走 `platform_create` → 平台原生窗口/surface → `rhi_device_create`，读 `rhi_device_get_info` 与 `rhi_runtime_active_backend` 记录真实 `backend`/`device`。设备或窗口缺失时返回 `UNAVAILABLE`，trace 写 `event=gpu result=unavailable`；`--require-device` 时进程以环境不可用收场而不是假装成功。
- 每帧在 `app_publish_world` 之后经 `core_app_gpu_render` 提交：`rhi_frame_begin` → 清屏 → `world_presenter_submit` → `rhi_frame_end` →（可选）`rhi_screenshot` → `rhi_present`。截图把 RGBA8 明确翻成顶层向下并做 R/B 直接写入（RHI 已是 RGBA 顺序，因此只翻行序），写标准 P6 PPM；路径含 `%u` 时替换为帧号，否则只允许单次截图。
- 场景 `screenshot` 事件现在被接受：GPU lane 下一次渲染写图；无设备时写 `event=screenshot_rejected stage=device` 而不让运行失败。
- 关闭顺序：GPU 在 `runtime_stopped` 之前 `rhi_device_idle` → 销毁 presenter → 销毁设备 → 销毁平台，并写 `event=gpu result=stopped frames=N screenshots=M`；`app_rollback` 同样先销毁 GPU。

### 本机真实设备证据（Intel UHD Graphics TGL GT1，Vulkan 1.4）

```
COREAPPTRACE version=1 event=gpu result=ready backend=vulkan device=Intel(R) UHD Graphics (TGL GT1) width=320 height=240
COREAPPTRACE version=1 event=gpu backend=vulkan device=Intel(R) UHD Graphics (TGL GT1) frame=1 generation=1 draws=8 instances=3
...
COREAPPTRACE version=1 event=gpu result=stopped frames=N screenshots=1
```

截图落到 320×240 PPM（230415 字节），真实设备创建、帧提交、截图读回、PPM 写盘均成功。

## Core App Task 11（slice 2）：真实网格上传、双后端对照与像素证据（2026-11-14）

### 变化

- 关卡提交时，GPU lane 为本关卡每个可见网格调用 `core_app_gpu_upload_mesh`：场景顶点布局（pos3+normal3+uv2，32 字节）恰好等于 `MeshVertex`，因此按 stride 直接拷入 `MeshBuffer` 上传；句柄写入 `WorldObject.gpu/draw`，并记录到关卡自己的 `gpu_meshes[]`。植被原型同样上传 `scene->mesh_geometry[0]`，否则实例化绘制会绑定无效索引缓冲。
- 设备句柄归关卡所有：`CoreLevel` 保存 `mesh_device`，销毁关卡时先释放网格；回滚与成功路径都调整为先销毁/卸载关卡再销毁设备，避免使用已销毁设备的句柄。
- record-only 校验（`draws[i].gpu.vertex.generation == 关卡代际`）在 GPU lane 不再适用，因为真实句柄里没有这个字段；GPU lane 跳过该检查，证据改由 `event=gpu` 提供。
- GPU lane 提交的是对象-only 的 snapshot 副本（`instance_count=0`、`batch_count=0`）：record snapshot 里的植被批次携带的是 record 假句柄，真实后端会在实例化绘制上撞到无效缓冲（OpenGL 直接 SIGSEGV）。
- 创建设备后立即 `rhi_set_vsync(device, false)`。应用自己按固定步长驱动循环；再让交换链节流会让主机循环阻塞在 present 上（实测 GL 卡在第 4 帧）。
- 截图必须发生在 `rhi_frame_begin` 与 `rhi_frame_end` 之间，因此提前分配读回缓冲，清屏/绘制后立即 `rhi_screenshot`，再 `rhi_frame_end`、写 PPM、`rhi_present`。

### 验证

新增 `test_core_app_gpu_vulkan` 与 `test_core_app_gpu_opengl`（标签 `gpu`，`RUN_SERIAL`，超时 420s）。它们只在构建实际选择了对应后端时注册（`ENGINE_RHI_BACKEND_EFFECTIVE` 为该后端或 `ENGINE_RHI_MULTI_BACKEND_ACTIVE`），并在 CI 的 headless 套件里通过 `-LE "graphics|fuzz|gpu"` 排除——没有 GPU 的 runner 不应把“设备不存在”测成失败。本地用 `ctest -L gpu` 显式运行。每个用例：真实 `core_app --render=<backend> --require-device`，断言 trace 有 `event=gpu result=ready backend=<b> device=...`、存在 `draws>0` 的帧、`event=gpu result=stopped frames=N screenshots=1`，再用 Python 解析 PPM 头与像素数，要求除最频繁颜色外还有其它像素。设备/显示器缺失时 `--require-device` 退出 77，用例报 UNAVAILABLE 跳过而不是判 PASS；设备已创建后的失败一律 FAIL。`test_core_app_gpu_opengl` 还与该次构建中 vulkan 的截图比较绘制采样数，作为跨后端不变量。

本机实测（Intel UHD TGL GT1）：

| 后端 | device | 帧 | PPM | 采样 |
|---|---|---|---|---|
| vulkan | Intel(R) UHD Graphics (TGL GT1) | 64 | 921615 B | 背景 (13,15,20)，drawn_samples=101 |
| opengl | Mesa Intel(R) UHD Graphics (TGL GT1) | 64 | 921615 B | 同上，两后端一致 |

640×480 全帧统计：两后端都是 3797 个非背景像素、同背景色。Vulkan validation（`BREAK_VK_VALIDATION=1`）VUID 计数为 0（此前 slice 1 有两条未绑定缓冲告警）。

变异：把 GPU snapshot 的 `draw_count` 置 0，`test_core_app_gpu_vulkan` 以 “no frame with draws was rendered” 变红；恢复后转绿。

### 仍未做

`scene_state_save`、GPU 侧真实骨架蒙皮绘制（创建期降级已在 slice 3 补上）、以及“用户/追踪者/植被各自语义像素”的分项断言。当前证据是“设备真实、几何真实到达目标、两后端一致”，不是逐对象影像回归。

## Core App Task 13（slice 1）：独立评审发现的缺陷与修复（2026-11-14）

一次独立评审（只读、逐提交）指出两处真实缺陷，均已修复并加回归测试：

1. **顶点步长错位**。场景网格契约是 32 字节（pos3+normal3+uv2），而渲染器的 `MeshVertex` 是 36 字节（多 `material`）。slice 2 的上传按 32 字节拷入 `MeshVertex` 数组，导致第二个顶点起全部错位。修复：新增纯函数 `core_app_mesh_convert_vertices`（`core_app_mesh.c/.h`），逐字段转换并把 `material` 置 0；`test_core_app_mesh` 三个用例覆盖字段顺序、容量溢出不写、空源。变异“步长改用 `sizeof(MeshVertex)`”被第一个用例杀死。修复后同一场景的绘制像素从 3797 变为 6240，`draws` 从 8 变为 6。
2. **stream 对象仍带 record 假句柄**。`rhi_handle_valid` 只检查 `generation != 0`，所以 record 假句柄能通过校验并在真实后端绑定错误缓冲。修复：GPU lane 构造对象-only snapshot 时剔除 `stream` 绘制，`draws` 由 8 降为 6。

同时修正两处对外契约：

- GPU 设备不可用（`stage=gpu_start` 返回 `UNAVAILABLE`）此前仍以退出码 2 收场，现与音频设备一致走 77；真实设备已创建后的失败仍一律退出 2。变异“截图恒失败”被 `test_core_app_gpu_vulkan` 判为 FAIL（exited 2），证明失败没有被误报成 skip。
- `core_app_gpu.h` 不再引用 `rhi_runtime.h`；后端名改从 `RHIDeviceInfo.backend` 读取。原写法在单后端嵌套构建里产生 `undefined reference to rhi_runtime_active_backend`，使 `test_core_app_contract_compat` 与 `test_core_app_ctest_config_contract` 失败。

本轮修复后：`test_core_app_mesh` 3/3、GPU 两用例通过、`test_core_app_gpu`/`naming`/`target` 契约 5/5；全量含 GPU 405/405。

## Core App Task 9 补充：满队列多生产者压测（2026-11-14）

Task 9 原边界写的“256 条满队列的进程级压测未做”，本节补上进程内多线程部分。`core_app_audio.c` 未改。

- 用例 `audio_owner_thread_survives_concurrent_full_queue_producers`（`test_core_app_runtime`）：FAKE 后端加 owner 线程；4 个生产者线程各以自己的 generation（1..4）入队 4096 条 LISTENER，遇到 `OVERLOAD` 就计数、`platform_thread_yield` 后重试同一条；主线程同时调用 2000 次不等待的 `core_app_audio_drain_device(&audio, 0)`。
- 断言：
  - `device_listener_updates == 16384`，命令不丢也不重复执行。
  - `audio.overloads` 等于各生产者看到的 OVERLOAD 次数之和。
  - `device_calls_off_owner == 0`。
  - trace 中 listener 行恰好 16384 行，sequence 依次为 1..16384（FIFO，序号在锁内分配），每个 generation 各 4096 行。
- 本机 20 次运行中 OVERLOAD 次数为 53432–114181；绑到单核（`taskset -c 0`）时为 57。两种情况下队列都被真正打满。
- 变异：满队列时只计一半 overload，判红（计数不等）；owner 模式 enqueue 不加锁，判红（命令丢失）；owner 出队的 head/count 更新移到锁外，判红（命令丢失）。
- TSan 树连跑 10 次零报告，ASan+UBSan 树 48/48。

同一提交修复 `audio_owner_thread_keeps_the_stale_stop_check` 的时序依赖。CI run 43570966229 的 Windows MinGW 任务报 `stale_commands != 1u`。原用例先入队 STOP(1)，再入队抢占槽位的 PLAY_3D(9)。STOP 在入队时就解析出槽位；如果 owner 在 PLAY_3D 入队前先消费了 STOP，槽位仍属于第 1 代，STOP 是合法的，结果取决于调度。本机在两次入队之间插入 20000 次 yield 可稳定复现。修复后先入队 PLAY_3D(9) 再入队 STOP(1)：STOP 入队时第 1 代已经没有槽位，无论 owner 何时消费都判为 stale。“STOP 先解析槽位、随后槽位被抢占”的情形仍由同步 drain 的 `audio_device_stale_stop_never_reaches_a_reclaimed_slot` 覆盖。插入 yield 后新顺序 48/48；去掉 `sound_admit` 的代际判定后该用例仍判红；本机连跑 300 次无失败。

仍未做：经过 `core_app` 进程、真实设备的满队列压测；应用每 tick 产生的命令数远低于 256，没有自然路径能撞满队列。

## Core App Task 9（slice 6）：按事件选择声音资源（2026-11-14）

### 交付

- `core_app_audio.h` 新增 `CoreAppAudioSound`，取值为 `NONE`、`CHASER`、`ITEM`，另有 `CORE_APP_AUDIO_SOUND_COUNT`。`CoreAppAudioCommand` 和 `CoreAppAudioSlot` 各增加一个 `sound` 字段。
- 新接口 `core_app_audio_enqueue_sound(audio, kind, generation, sound, position)`：
  - `LISTENER` 只能配 `NONE`，`PLAY_3D`、`POSITION`、`STOP` 只能配 `CHASER` 或 `ITEM`。
  - 不合规的组合返回 `INVALID`，不入队，也不占用 sequence。
  - 原有的 `enqueue` 和 `enqueue_at` 签名不变：LISTENER 用 `NONE`，其余命令用 `CHASER`。
- 声源按 `(generation, sound)` 寻址。`PLAY_3D` 为该组合占用一个槽位，`POSITION` 和 `STOP` 只作用于同一组合的槽位。因此同一关卡可以同时播放追踪者循环声和拾取声，`STOP item` 不会停掉追踪者声源。
- `sound_path` 改为 `sound_paths[3]`：`CHASER` 播放 `<root>/tone.wav`，`ITEM` 播放 `<root>/chime.wav`，`NONE` 为空。设备探测音仍用 `tone.wav`。
- 设备每次成功播放都按 sound 计数，记在 `device_plays_by_sound[]`。`result=stopped` 行在 `evictions=` 之后、`owner_thread=` 之前加入 ` item_plays=N`。
- trace 行末尾加 ` sound=none|chaser|item`。
- 应用侧：
  - 背包物品数增加时（Flow 延迟 30 tick 后，在 tick 61 加物品），在用户当前位置入队一次 `PLAY_3D sound=item`，并设置 `CoreLevel.item_sound_live`。
  - 卸载和切关统一走 `app_audio_stop_level`。它对 chaser 声源始终发一条 `STOP`（没有槽位的 STOP 会按 stale 丢弃）；item 声源只在已播放时发 `STOP`。随后按实际入队条数 drain。
- 资产：baker 新增 `bake_chime`，确定性生成 44100 Hz、单声道、PCM16 的方波，共 2205 个样本（50 ms），周期 40 个样本，振幅 ±8192。正式资产从 11 个增加到 12 个，`.gitattributes` 和 `.gitignore` 都登记了 `chime.wav binary`。

### 验证

- RED：`test_core_app_runtime` 新增 3 个用例（双声源互不干扰、sound 与 kind 不匹配时拒绝、设备按事件播放对应文件），实现前编译失败。资产测试新增 `chime_wav_is_canonical_44100_hz_mono_pcm16`。formal、naming、checkout、baker、compat 五个契约都改为 12 个资产。lifecycle 要求 script_walk 恰好一条 `source=2 sound=item` 的 PLAY_3D，script_discard 在拾取前卸载，所以 item 计数为 0。
- GREEN：normal 树全量中，除提交前必然失败的两个 HEAD archive 契约外全部通过。真实 PulseAudio 设备的 trace 为 `plays=2 moves=49 stops=2 item_plays=1`（场景改为 tick 80 才卸载，因此会经过 tick 61 的拾取）。TSan 下 `test_core_app_runtime` 零报告。
- 变异检查：ITEM 改用 `tone.wav`、claim 只按 generation 匹配、拾取时不入队，三处变异都被测试判红。

### 边界

- 仍然没有听感验证，进程测试只证明设备打开并播放了被选中的文件。
- 拾取声不随用户移动：只发 PLAY_3D，不发 POSITION。
- slice 2–5 中“声源固定使用 `tone.wav`”和“11 个正式资产”的描述是当时状态，保持原文不改。

## Core App Task 9（slice 5）：音频 owner 线程（2026-11-14）

### 交付

- `--audio=device` 接上真实设备后，`core_app_audio_start_device_backend` 启动一个独立的音频 owner 线程。启动之后的每一次 `AudioSystem` 调用（listener、play_3d、位置、停止、探测等待与 `audio_system_destroy`）都在这个线程上执行。
- 线程、mutex 和两个条件变量放在 `core_app_audio.c` 私有的堆块 `CoreAppAudioOwner` 里，`CoreAppAudio` 只多一个不透明的 `owner` 指针，头文件不引入平台线程头。线程原语来自 `engine/src/core/platform_thread.h`。
- 生产侧（应用主线程）：`core_app_audio_enqueue_at` 在锁内做原有的准入、溢出和槽位分配，然后唤醒 owner。`core_app_audio_drain_device` 在 owned 模式下只唤醒 owner 并返回 owner 的第一个错误，帧不等待设备。
- owner 循环：锁内弹出一条命令，做代际检查和 STOP 的槽位回收；锁外调用设备并写 trace 行。只有收到停止请求且队列为空才退出，退出时执行原有的关闭步骤，并写 `result=stopped` 行。出错后剩余命令只出队，不再调用设备。
- `core_app_audio_join` 设置停止标志、唤醒并 join 线程；`core_app_audio_destroy` 返回 owner 的关闭结果并释放堆块。`core_app.c` 未改：协调器的停止顺序（停准入、停生产、关队列、drain、join、destroy）已满足要求。
- 新增 `core_app_audio_flush`（等待队列清空且没有正在处理的命令；无 owner 时有积压返回 TIMEOUT）和 `core_app_audio_start_system_owned`。`core_app_audio_start_system` 保持同步，原有 FAKE 单测不变。
- 证据计数 `device_calls_on_owner`/`device_calls_off_owner`；`result=stopped` 行末尾追加 ` owner_thread=0|1`（关闭步骤是否在 owner 线程上执行）。

### 边界

- record 与 null 模式仍由应用主线程同步 drain，record trace 内容与顺序不变。
- device 模式下 trace 行由 owner 线程写入，与主线程写的帧行之间的交错顺序不再固定；进程测试只断言计数与 `owner_thread=1`，不断言行序。
- 声源仍固定为 `tone.wav`，没有按事件选择资源，也没有听感验证。

### 验证

- RED：`test_core_app_runtime` 新增 5 个用例在实现前编译失败（缺 `core_app_audio_start_system_owned`、`core_app_audio_flush`、`owner` 与计数字段）；`test_core_app_audio_device.cmake` 新增 `owner_thread=1` 断言。
- GREEN：`test_core_app_runtime` 44/44，连跑 20 次无失败；真实设备（PulseAudio）trace：`listener_updates=58 plays=1 moves=10 stops=1 evictions=0 owner_thread=1`；normal 树全量 400/400。
- TSan 树 `test_core_app_runtime` 连跑 10 次零报告，`core_app|audio` 中只有本机 GPU 用例失败（Mesa/VVL，与本改动无关）；ASan 树 `core_app|audio` 同样只有 3 个 GPU 用例失败。

## Core App Task 9（slice 4）：关卡声音事件（2026-11-14）

### 变化

- `CoreLevel` 增加 `sound_live`。`app_tick_level` 处理第一个 Area enter 时，以追踪者当前位置入队一条 `PLAY_3D`（本关卡 generation），并置 `sound_live`。同一关卡再次进入 Area 不再开新声源。
- `sound_live` 之后的每个 tick，在处理 Area enter 之前入队 `POSITION`，位置为追踪者在本 tick 移动后的位置，所以声源跟随追踪者。
- 声源的结束沿用已有路径：卸载与切关时入队本 generation 的 `STOP`，它按代际找到同一个槽位并停止该声源。新关卡从 `sound_live=false` 开始，不会继承旧声源。
- 帧末 drain 的预算从 1 改为 `CORE_APP_AUDIO_QUEUE_CAPACITY`（256）。一个 tick 现在最多产生 LISTENER、POSITION、PLAY_3D 三条命令，预算 1 会留下积压并让 drain 返回 TIMEOUT。
- record 模式 trace 新增 `event=audio kind=play_3d|position …` 行；位置本身仍不写入 trace，相同场景的 record 输出仍逐字节确定。

### 第三方修复

ASan/TSan 在 `test_audio` 的 `play_3d_source_reports_failure_as_zero` 中报告 miniaudio 0.11.25 的 heap-use-after-free：`ma_resource_manager_data_buffer_node_acquire` 在失败路径 `ma_free` 节点后又读 `pDataBufferNode->isDataOwnedByResourceManager`。已把上游 0.11.26 对 `done:` 块的修复（先读出该字段，释放后置 NULL）回港到 `engine/external/miniaudio.h`，其余代码仍为 0.11.25。

### 边界

`AudioSystem` 仍由应用主线程持有，没有独立 owner 线程（slice 5 起 device 模式改由独立 owner 线程持有）。声源固定使用 `tone.wav`，没有按事件选择资源，也没有听感验证。

### 验证

- RED：`test_core_app_lifecycle_script_flow` 新增断言在实现前失败（`script_discard: stop=-1`，record trace 中没有 play_3d/position）。
- GREEN：
  - script_walk：tick 30 的 Flow post 之后恰好 1 条 `play_3d generation=1 source=1`，之后 150 条 `position`（tick 31..180）；
  - script_discard：10 条 `position`（tick 31..40），1 条 `stop generation=1 source=1`，且在 `level_unloaded generation=1` 之前；generation 2 没有任何声音命令。
- `test_core_app_audio_device` 场景改为前进 40 tick、卸载、重载、60 tick 退出，要求 `plays=1`、`moves>=5`、`stops>=1`、`listener_updates>=40`。本机 PulseAudio 实测 `listener_updates=58 plays=1 moves=10 stops=1`。
- `test_audio` 在 ASan 树中由 heap-use-after-free 变为通过。

## Core App Task 9（slice 3）：命令队列驱动音频设备（2026-11-14）

### 变化

- `CoreAppAudioCommand` 增加 `position`。新入口 `core_app_audio_enqueue_at(audio, kind, generation, position)`：LISTENER 用作听者位置，PLAY_3D/POSITION 用作声源位置，STOP 忽略。旧的 `core_app_audio_enqueue` 以原点调用它。
- 新增 `core_app_audio_drain_device`：每条命令先过与 record 相同的代际检查，通过后再调用设备：
  - LISTENER → `audio_set_listener`；
  - PLAY_3D → `audio_play_3d_source(asset_root/tone.wav, position)`，句柄存入 `device_sources[slot-1]`；
  - POSITION → `audio_source_set_position`；
  - STOP → `audio_stop` 并清空句柄。
  代际不符的 POSITION/STOP 只计 `stale_commands`，从不触达设备。
- 槽位满后 PLAY_3D 复用槽位时，先 `audio_stop` 被挤出的旧句柄并计 `device_evictions`，避免设备上残留无人可寻址的声源。
- 引擎新增 `audio_play_3d_source`：与 `audio_play_3d` 相同，但返回句柄（失败返回 0）。`audio_play_3d` 改为调用它并丢弃句柄，现有调用方不变。
- 新增 `core_app_audio_start_system`：接管一个已创建的 `AudioSystem`，不播放探测音，单测用它注入 FAKE 系统。
- `core_app_run` 的 `app_audio_drain` 在设备模式且系统存在时走 `drain_device`。每个固定 tick 的 LISTENER 现在带用户位置（`core_app_simulation_user_position`）。位置不写入 trace，record 运行的 trace 保持逐字节不变。
- 关闭时的 `result=stopped` 行增加 `failures listener_updates plays moves stops evictions` 计数。销毁 `AudioSystem` 会释放所有仍在槽位里的声源。

### 边界

slice 3 时关卡只产生 LISTENER 与卸载时的 STOP，真实进程里 `plays=0`；slice 4（上一节）起 Area enter 产生 PLAY_3D/POSITION。PLAY_3D/POSITION/STOP/挤出路径的设备证据来自 FAKE 系统单测。`AudioSystem` 仍由应用主线程持有，没有独立 owner 线程（slice 5 起 device 模式改由独立 owner 线程持有）。

### 验证

- `test_audio` 24/24（+2）：`audio_play_3d_source` 返回可停止的句柄；路径缺失或参数为 NULL 时返回 0。
- `test_core_app_runtime` 39/39（+4）：
  - FAKE 系统上 listener 位置、play/move/stop 计数与句柄一一对应；
  - 槽位复用时挤出源被停止；
  - 槽位在 STOP 排出前被新代际回收时，旧 STOP 不停新源；
  - 无设备时 `drain_device` 返回 INVALID。
- `test_core_app_audio_device` 额外要求 30 tick 的运行里 `listener_updates >= 20` 且 `failures == 0`。本机 PulseAudio 实测 `listener_updates=29 failures=0`。
- 变异（均已恢复）：
  - 不停挤出源 → `device_evictions` 断言变红；
  - 代际不符仍触达设备 → 回收槽位用例 `device_stops != 0` 变红；
  - listener 不调设备 → 位置断言变红；
  - `app_audio_drain` 不走设备分支 → 进程级用例以 “drove the device listener only 0 times” 变红。
- 恢复后全量 408/408。

## Core App Task 9（slice 2）：真实音频播放设备（2026-11-14）

### 变化

- 引擎 `audio.h` 新增两个只读查询：`audio_system_backend_name`（miniaudio 实际打开的后端名，如 `PulseAudio`、`ALSA`、`WASAPI`、`Null`；FAKE 系统报 `fake`，NULL 指针报 `none`）与 `audio_system_device_name`（播放设备名，无设备时写 `none` 并返回 false）。
- `core_app_audio_start_device(audio, trace, require_device, asset_root)` 用 `AUDIO_BACKEND_DEFAULT` 打开默认播放设备。后端名是 `Null`、`fake` 或 `none` 时不算设备：销毁系统，写 `result=unavailable backend=<名称> fallback=null|none`，required 时返回 UNAVAILABLE（进程退出 77），optional 时降级为 null 泵。
- 打开到真实后端后，以 0.25 音量播放一次 `asset_root/tone.wav` 作为探测源，写 `result=ready backend=<后端> device=<设备> probe_source=<id>`。`tone.wav` 无法播放时返回 FAILED，不降级。backend 字段是机器解析的单 token（空格归一化为 `_`，与运行时设备切换行同名设备字段的约定一致）：miniaudio 原生名 `Core Audio` 落 trace 为 `Core_Audio`，保证 `backend=[^ \n]+` 类契约在 macOS 上成立（2026-11-19 修复，两个 core_app 音频契约用例）。设备名字段保留原始空格。
- `core_app_audio_destroy`（停机最后一步，在 join 之后）最多轮询 400×5 ms 等探测音结束，记录游标秒数，停止源并销毁 `AudioSystem`，写 `result=stopped backend=<后端> probe_complete=0|1 probe_seconds=<s>`。
- `core_app_audio_start_device_backend` 是同一合同、显式传引擎后端的入口，单测用 NULL/FAKE 确定性地走 unavailable 分支。
- config 校验不再拒绝 `--audio=device --require-device`。

### 边界

- `AudioSystem` 由应用主线程持有，不是独立 owner 线程；miniaudio 自己的设备线程只运行它的混音回调。slice 5 起 device 模式改由独立 owner 线程持有。
- slice 2 时命令队列只更新槽位与 trace；slice 3（下一节）起 drain 会调用 `AudioSystem`。关卡目前仍不产生 PLAY_3D。
- 不包含听感验证。

### 验证

- `test_audio` 22/22：后端名（Null/fake/none）与设备名（Null 设备有名、FAKE 与 NULL 无名）5 个新用例。
- `test_core_app_runtime` 35/35：两条既有设备用例改为强制 Null 后端，并断言 trace 里的 `backend=Null`；新增 FAKE 后端用例断言 `backend=fake fallback=none`。
- 新增 `test_core_app_audio_device`（标签 `audio_device`，`SKIP_RETURN_CODE 77` 与 `SKIP_REGULAR_EXPRESSION "CORE_APP_AUDIO_DEVICE_UNAVAILABLE"`，CI 的 headless 套件经 `-LE` 排除）：以 `--render=record --audio=device --require-device` 运行真实进程，要求非 Null 后端、非空设备名、`probe_seconds > 0`，以及 trace 顺序 ready → `runtime_running` → stopped → `runtime_stopped`。
- 本机实测：`backend=PulseAudio device=内置音频 模拟立体声 probe_complete=1 probe_seconds=0.100`。
- 变异：把 Null 当作设备时 `test_core_app_runtime` 3 条用例变红；探测源播放后立即停止时进程级用例以 “the device never played the probe (cursor 0.000s)” 变红。恢复后全量 408/408。
- cmake < 3.29 的主机（clean-room lane 用 3.28.3）没有 `cmake_language(EXIT)`，脚本因此在跳过点先打印 `CORE_APP_AUDIO_DEVICE_UNAVAILABLE` 再失败；`SKIP_REGULAR_EXPRESSION` 只匹配该 token（产品代码从不输出它），所以“已打开设备后又退出 77”仍是硬失败。用一个桩进程验过两条路径：无设备 → Skipped，ready 后退出 77 → Failed。

## Core App Task 11（slice 3）：创建期 Vulkan→OpenGL 降级（2026-11-14）

### 变化

- `--render=auto` 进入 GPU lane（此前在 config 阶段被拒绝），对应 `CORE_APP_GPU_AUTO`。它调用 `rhi_device_create_compiled`，走编译期链：多后端构建中是 Vulkan 优先、Vulkan 创建失败时以 OpenGL 作最后降级；单后端构建中就是那一个后端。
- `--render=vulkan|opengl` 保持显式语义：调用 `rhi_device_create(backend, ...)`，不会降级。GPU 测试对显式后端额外设置 `BREAK_RHI_BACKEND=<b>` 与 `BREAK_RHI_NO_FALLBACK=1`，并断言 trace 里的 `backend=` 就是请求的那个。
- 设备创建成功后的 device loss 不切换后端，仍按 RHI 合同失败退出。

### 验证

新增 `test_core_app_gpu_fallback`（标签 `gpu`，只在 `ENGINE_RHI_MULTI_BACKEND_ACTIVE` 时注册）：以 `BREAK_RHI_FAIL_VULKAN=1 core_app --render=auto --require-device` 运行，要求：

1. trace 出现 `event=gpu result=ready backend=opengl device=...`；
2. 进程输出含 `RHIEVT {"event":"fallback","backend":"vulkan",...}`，证明链确实先拒绝了 Vulkan；
3. 进程输出含 `RHIEVT {"event":"backend_selected","backend":"opengl","reason":"config-fallback",...}`；
4. 与显式用例相同的 draws、干净关闭与 PPM 像素检查。

本机实测（Intel UHD TGL GT1）：Vulkan entry 被钩子跳过，OpenGL（Mesa）以 `config-fallback` 选中，640×480 捕获、`drawn_samples=172`。

变异：测试侧去掉 `BREAK_RHI_FAIL_VULKAN` 时用例以 “no real opengl device was created for --render=auto” 变红（链直接选中 Vulkan）；实现侧让 `auto` 改走显式 Vulkan 时同样变红。两处恢复后 GPU 三个用例全绿，全量 407/407。

## Core App Task 13（slice 2）：交付门与证据总览（2026-11-14）

### 累计交付

| Task | 内容 | 提交 |
|---|---|---|
| 8 slice 3 | 场景/Flow/Actor 侧车进 checkpoint，失败矩阵 | `12bd170b` |
| 9 | 256 条有界音频命令、代际槽、record/null/device 三模式 | `8bedf0d6` |
| 10 | snapshot 编解码、schema hash、权威防火墙 inbox、有界 outbox | `c632aaf6` |
| 12 | checkpoint/scenario 两个确定性 fuzz target、三棵验证树 | `064f018d` |
| 11 slice 1 | 真实设备通道、帧提交、截图写盘、`screenshot` 事件 | `7d9fe204` |
| 11 slice 2 | 真实网格上传、双后端对照、像素证据 | `5baa2b24` |
| 13 slice 1 | 独立评审：顶点步长与 stream 假句柄修复 | `6f40829e` |
| 13 slice 2 | 设备创建失败报 UNAVAILABLE（CI 暴露） | `392edfa1` |

### 验证矩阵

| 树 | 结果 |
|---|---|
| 普通构建全量（含 GPU lane） | 405/405 |
| ASan + UBSan（core_app + fuzz） | 16/16，无报告 |
| TSan（core_app） | 14/14，无报告 |
| fuzz lane（9 个 smoke） | 9/9 |
| no-tests 真实进程 | 完整生命周期，退出 0 |
| Vulkan validation | VUID 计数 0 |
| 真实设备 | Intel UHD TGL GT1；Vulkan 与 Mesa GL 各 64 帧、背景色与绘制像素一致 |

### 命名

新增的 `core_app_gpu.*`、`core_app_mesh.*`、`core_app_network.*`、两个 fuzz 源、`test_core_app_gpu.cmake`、`test_core_app_mesh.c` 均通过命名契约扫描；标识符、文件名、注释与提交信息都不含命名契约禁止的历史领域词与角色词。

### 仍未做

真实网络传输（TLS/Session/reactor 接线与 loopback 客户端）、关卡声音事件（PLAY_3D/POSITION 的产生方）、GPU 侧骨架蒙皮、逐对象影像回归。创建期降级用例已在 Task 11 slice 3 补上，设备音频的打开/探测/关闭与命令队列驱动设备已在 Task 9 slice 2–3 补上。这些在计划里属于后续 Task，不在本轮交付范围，也未在文档中宣称完成。

以下区域完整保留 Core App Task 1 命名边界及 2026-11-06 至 2026-11-13 已执行设计、命令和证据原文。历史名称只按上述当前映射理解，不把历史命令当作当前可执行路径。

<!-- CORE_APP_HISTORY_BEGIN -->
## Core App Task 1 命名边界（2026-11-11）

本步只迁移尚未进入 master 的 P12 应用及真实引用，应用、target、接口、测试和 11 个正式资产路径统一使用 `core_app`/`CoreApp`/`CORE_APP` 体系；P0–P11 公共 API/ABI 与链接关系不变。数据格式在本步不变：`CORECKPT`、`manifest.core`、`COREAPPTRACE` 和 `core-app-scenario 1` 仅作为既有格式声明/使用暂时保留，Task 2 将一次性迁移并拒绝旧格式，本步不增加双格式兼容路径。命名合同中的上述格式豁免与既有兼容 API、原型字符串、当前工作树/分支名均按精确字面量审计，历史报告不进入扫描。

# Application App 真实集成

日期：2026-11-06

## 当前状态

P12 Task 1 已建立独立 `core_app` 可执行应用及 `core_app_runtime` 静态库，并交付严格命令行入口和真实进程合同测试。完整关卡、输入、模拟、渲染、音频命令、checkpoint 和卸载生命周期尚未实现；当前 `core_app_run()` 对合法配置明确返回 `BREAK_RUNTIME_FAILED`，真实诊断含 `runtime returned FAILED`，进程退出 2，不以空壳返回成功。

## Target 与依赖边界

- `core_app_runtime` 是顶层 C11 静态库，独立于 `ENGINE_BUILD_TESTS`，当前拥有 `apps/core_app/core_app.c`。
- `core_app` 是真实可执行目标，拥有 `apps/core_app/main.c`，链接 `core_app_runtime` 并经 `engine_link_rhi_backend(core_app)` 使用现有 RHI 选择链。
- `core_app_runtime` 显式链接 `engine`、`break_kernel`、`break_ai`、`break_flow`、`break_lua`、`break_kernel_lua` 和 `runtime_core`。
- `engine`、`engine_demo`、`dxx_break` 不链接上述新增集成层。Actor/Lua 适配器使用 `engine/src/kernel/break_kernel_lua.h`；世界呈现 API 位于 `engine/src/renderer/world_presentation.h`。
- `CORE_APP_ENABLE_NETWORK` 默认 `OFF`，CMake 始终把数值 `0` 或 `1` 传给 `core_app` 的同名预处理条件。OFF 时 `--network` 被真实进程拒绝；ON 时该选项可以进入运行时，但本任务仍只返回 `BREAK_RUNTIME_FAILED`，没有网络实现或伪成功。（Task 10 之后：NETWORK=ON 而 SNOWFLAKE=OFF 的构建仍是这一行为；NETWORK 与 SNOWFLAKE 都开启时走认证传输，见 Task 10「认证传输」。）

配置末尾直接检查实际 target 的 `LINK_LIBRARIES`：锁定 `core_app_runtime` 依赖、legacy consumer 的直接链接集合和网络 0/1 定义。多行命令与变量展开因此由实际 target property 验收，而不是只扫描命令首行。合同还实际执行 `ENGINE_BUILD_TESTS=OFF` configure，防止 target 被移入测试作用域。

## 命令行合同

```text
core_app --help
core_app [--render record|auto|vulkan|opengl]
         [--audio record|null|device]
         [--voice off|fake|device] [--voice-null-capture]
         [--voice-aligner-sinc] [--voice-aligner-crossfade FRAMES]
         [--voice-bypass LIST]
         [--assets DIR] [--scenario PATH] [--checkpoint DIR]
         [--trace PATH] [--screenshot PATH]
         [--fixed-step] [--frames N] [--require-device] [--network]
```

带值选项同时接受 `--name value` 和 `--name=value`。默认资产目录为 `assets/core_app`，渲染为 `auto`，音频为 `device`。`--frames` 的精确词法是先满足 `[0-9]+`，再检查数值范围 1..4294967295；前导空白、`+`、负数、0、非数字、空值和溢出均退出 2，并报告 `--frames requires a positive 32-bit integer`。未知参数、非法枚举、缺值和 `--help` 后额外参数也退出 2，并使用各自的 CLI 错误诊断。

上面的概要是本任务交付时的选项集合；后续任务增加的选项（`--config`、`--log-*`、`--vfs-access-log`、`--input-bindings`、网络与 level user 相关选项等）以 `core_app --help` 的输出为准。`--input-bindings PATH` 读取 `engine/src/input/input_bindings.h` 描述的文本绑定资产：文件解析失败、不可读或含有 core_app 不认识的动作名时退出 2，并且这一检查发生在打开 `--level-users-replay` / `--level-users-record` 之前，所以已有的 record 文件不会因为绑定文件写错而被截断；文件中出现的动作替换内置绑定，未出现的保留默认。注意 `fire`、`save`、`load` 三个动作目前只被绑定、没有被 core_app 读取（存档与读档由 scenario 驱动），重绑定它们不改变运行结果。

`--help` 单独使用退出 0 并输出 `Usage: core_app` 及全部选项。合法默认配置、完整 record 配置和合法 `--frames 4294967295` 都必须到达运行时并报告 `runtime returned FAILED`；不得提前落入 CLI 错误或 `BREAK_RUNTIME_INVALID`。后续真实设备不可用证据码 77 将在对应图形/音频任务接入，本任务不伪造该证据。

## 验证

`test_core_app_target_contract` 检查 configure-time target/链接边界，执行真实 no-tests configure，并启动真实进程覆盖帮助、运行时 FAILED、非法类别、network OFF/ON 和全部数字边界；有能力的 `nm` 扫描还必须找到 `core_app_run`，再排除 `_for_test`/`test_hook`。

nm 扫描仅对非 Windows 或 MinGW 且实际支持 `--defined-only` 的工具/二进制格式启用。无 NM、不支持该参数或无法识别输出格式时返回 77 并标记 `UNVERIFIED`，不输出完整合同 PASS。`test_core_app_nm_missing` 与 `test_core_app_nm_unsupported` 分别锁定这两条路径；CTest 中显示为 Skipped，而不是符号扫描通过。

从工作树根运行：

```bash
cmake -S engine -B build-core-integration-normal \
  -DCMAKE_BUILD_TYPE=Debug -DENGINE_ENABLE_IPO=OFF \
  -DENGINE_RHI_BACKEND=auto -DBREAK_ENABLE_SNOWFLAKE=OFF
cmake --build build-core-integration-normal -j3 --target core_app
ctest --test-dir build-core-integration-normal \
  -R '^test_core_app_(target_contract|nm_missing|nm_unsupported)$' \
  --output-on-failure

cmake -S engine -B build-core-integration-no-tests \
  -DCMAKE_BUILD_TYPE=Debug -DENGINE_BUILD_TESTS=OFF \
  -DENGINE_ENABLE_IPO=OFF -DENGINE_RHI_BACKEND=auto \
  -DBREAK_ENABLE_SNOWFLAKE=OFF
cmake --build build-core-integration-no-tests -j3 --target core_app
```

网络开关的 ON 配置可独立验证，但仍不提供网络：

```bash
cmake -S engine -B build-core-integration-network-flag \
  -DCMAKE_BUILD_TYPE=Debug -DENGINE_ENABLE_IPO=OFF \
  -DENGINE_RHI_BACKEND=auto -DBREAK_ENABLE_SNOWFLAKE=OFF \
  -DCORE_APP_ENABLE_NETWORK=ON
cmake --build build-core-integration-network-flag -j3 --target core_app
ctest --test-dir build-core-integration-network-flag \
  -R '^test_core_app_target_contract$' --output-on-failure
```

当前证据仅为 Linux CPU 构建、configure 和真实进程 CLI。没有运行真实场景、真实 Vulkan/OpenGL 窗口、音频设备或网络；record/headless 也不能解释为 GPU 画面。后续任务必须分别提供这些证据。

## P12 Task 2：离线资产与 checkpoint v1

### 固定关卡与 baker

`core_app_asset_bake --output DIR` 是独立 C11 离线工具；目标在 `ENGINE_BUILD_TESTS=OFF` 时也存在。它不调用 `core_app_run()`，不创建 RHI 设备、音频设备、网络或跨线程所有权。源树正式资产只由该命令显式生成，测试使用 per-process 临时目录。

`level.bscn` 由真实 `scene_save_binary` 写出并由 `scene_probe_binary`/`scene_load_binary` 回读。固定实体顺序为 Ground、User、Chaser、DynamicWall、Vehicle、VisibleColor、HiddenColor；`actors.sidecar` 逐行使用 P1 已有的 `entity-index class-name` 格式。七个实体共享一份真实 CPU cube 几何（24 vertices、36 indices），通过 `SerializeOptions.read_mesh_geometry` 交给 BSCN writer；没有 GPU readback。七个节点使用各自的变换和颜色材质，隐藏颜色节点保留 mesh/material 引用但初始 `has_mesh=false`。场景实体和 Flow 目标只保存 `(index, generation)`，没有持久化 C 指针。

`level.fg` 由 `break_flow_serialize` 生成，包含 enter → delay(30 ticks) → add-item 的两条 exec link。`director.lua` 和 `user.lua` 可由真实 `break_lua` 加载，`chaser.lua` 是明确的语法错误 fixture；本任务不建立运行时 VM 生命周期。`level.banm` 由 `anim_codec_encode` 生成，含 translation/rotation/scale 三个通道，测试用 `anim_codec_decode`、`anim_codec_time_error_bound`、`anim_codec_scalar_error_bound` 和旋转误差界验收。`tone.wav` 是固定 seed 的 44100 Hz、mono、16-bit PCM，4410 个样本；没有音频设备或听测证据。

三个 `.scenario` 文件是版本化固定输入资产，由同一 baker 生成；场景脚本解析和生命周期执行属于后续任务，本任务没有声称它们已运行。

### checkpoint v1 格式与事务

`manifest.core` 为显式小端二进制：40 字节头加每条 88 字节记录。头依次是固定 8 字节 `CORECKPT`（无额外 NUL）、version=1、header_bytes=40、exact_total_size(u64)、generation(u64)、file_count(u32)、reserved(u32)。记录依次是 kind(u32)、name_length(u32)、size(u64)、FNV-1a-64(u64)、64 字节以 NUL 结尾并零填充的 basename。FNV 只用于损坏检测，不是安全认证。

每代 1..16 个文件，每文件最多 64 MiB，basename 最多 63 字节且只允许 ASCII 字母数字、`_.-`；路径分隔符、绝对路径、`..`、`.` 和 `manifest.core` 均被拒绝。容量或长度超限返回 `BREAK_RUNTIME_OVERLOAD`，不静默截断。读取先验证完整 manifest 和所有记录，再逐文件以固定 4096 字节缓冲 staging 校验精确长度和 hash，无需按 payload 大小分配。

调用者先以新 generation 名写 payload，避免覆盖旧 manifest 引用的文件。`core_app_checkpoint_write_manifest_ex` 先重新读取并校验所有新 payload，再用一个 `PlatformAtomicWriter` 提交 manifest。write、file-fsync、close 或 rename 在目标替换前失败时返回 `BREAK_RUNTIME_FAILED`，结果为 `CORE_APP_CHECKPOINT_COMMIT_NOT_COMMITTED`，旧 manifest 不变，并按既有安全规则清理新 payload。rename 成功后 directory open/fsync 失败时返回逻辑 `BREAK_RUNTIME_OK`，结果为 `CORE_APP_CHECKPOINT_COMMIT_VISIBLE_DURABILITY_UNKNOWN`，新 manifest 与 payload 保留，不执行恢复 rename。旧 `core_app_checkpoint_write_manifest` 保留逻辑提交 API，OK 也可能表示 unknown；需要 durability 区分的调用必须使用 `_ex`。`core_app_checkpoint_probe` 不修改任何 World/Level；真实运行状态反序列化、资源重建和事务 load 属于后续任务。

### 已执行的 Task 2 证据

Linux 上 `test_core_app_assets` 为 9/9，通过两回 baker 逐字节比较、BSCN+P1 sidecar、Flow、BANM、WAV、Lua、manifest 格式、payload/manifest 损坏、非法名称/容量和 RLIMIT_FSIZE 中途写失败回滚。相关 `test_scene_serial`、`test_break_flow_serial`、`test_anim_compression`、`test_break_kernel_level`、`test_platform_fs_write`、`test_break_lua_module` 与新增测试合计 7/7 通过。

生产变异临时删除 payload hash 比较后，篡改用例如期失败（8 通过、1 失败）；恢复后 9/9。正式 `engine/assets/core_app` 的 11 个文件均由最终 baker 生成，并与第二回独立输出逐 `cmp` 一致。关键 SHA-256 为：`level.bscn` `85c1f349f8fc50fd916d3aa74797c337ee34d2c5ae65f723d10df2def6e0537e`，`level.fg` `9be4ca42a7bbd0e3ccd7f663a9d372b15b0daaaaeac08a8f876e15d0a57fb473`，`level.banm` `f3181920a4cdf26267b0aaeefb29664b9fae582ddaef9d39558403e236788873`，`tone.wav` `f0e63c5eb3adef364e73e3113573b104a372bad25425819684ee1d0a695e2682`。

这些证据仅为 Linux CPU/文件系统证据。未运行 Windows 写路径、真实运行时循环、GPU、音频设备、听测或网络；`core_app_run()` 对合法配置仍按 Task 1 合同返回 `BREAK_RUNTIME_FAILED`。

### 最终回归补充（2026-11-09）

完整构建使用 `cmake --build build-core-integration-normal -j3` 成功。任务的非图形验收命令为 `ctest --test-dir build-core-integration-normal -j3 -LE 'graphics|fuzz' -E 'fuzz' --output-on-failure`，结果 330/330 通过；`test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported` 三个测试按各自既有合同跳过，未把跳过写成设备或符号扫描通过。

曾先用名称过滤 `-E 'graphics|fuzz'` 运行 341 项；该方式不排除 `graphics` 标签，因而执行了图形/平台测试，并出现既有 `test_platform_x11_runtime` 的 `start_fullscreen window does not cover the monitor` 一项失败。本任务未修改该 X11 行为，也不将此运行计为非图形通过证据；正确标签过滤后的 330 项结果才是上述验收结果。

`ENGINE_BUILD_TESTS=OFF` 的独立构建树已成功构建 `core_app` 和 `core_app_asset_bake`，该 baker 的 11 个输出也与源树正式资产逐字节一致。`test_core_app_target_contract` 再次通过；两个 nm negative-path 测试仍按合同跳过。合法 `core_app` 配置的真实进程仍返回 FAILED/退出 2，未被资产交付改成伪成功。

## P12 Task 2 独立评审 fix round 1

### 正式资产追踪与读取

根目录 `.gitignore` 仅对 `engine/assets/core_app/tone.wav` 增加例外，避免通用 `*.wav` 规则继续漏掉正式资产。`test_core_app_formal_asset_tracking` 对 Git 索引要求恰好 11 个指定路径；`test_core_app_assets` 另要求正式目录恰好含这 11 个非空文件，并与 fresh baker 输出逐字节一致。BSCN、Flow、BANM、WAV 和 Lua reader 测试现在读取正式目录，而不是只读临时 baker 输出。`CORE_APP_FORMAL_ASSET_DIR` 测试环境变量可把同一套 reader/比较测试指向干净 Git archive 的解压目录。

### basename 长度与规范化别名

63 字节 basename 合法；API 中 64 字节无 NUL 的名称和磁盘记录 `name_length>=64` 都返回 `BREAK_RUNTIME_OVERLOAD`，非法字符、内嵌 NUL、非零 padding 等结构损坏仍为 `BREAK_RUNTIME_INVALID`。

为保证同一 checkpoint 在大小写敏感与不敏感文件系统间移动时仍不破坏旧代，v1 采用保守的统一规则，而不是按当前宿主改变接受策略：保留名、重复名和旧 payload 名都按 ASCII 大小写折叠比较；`MANIFEST.CORE` 等保留名变体被拒绝；尾随点被拒绝，避免 Windows 规范化别名；新记录与旧 manifest 中 payload 的大小写变体或尾随点变体也被拒绝。该策略会在大小写敏感系统上额外拒绝一些本来可共存的名称，是有意的可移植性格式约束。Linux 用例验证的是该格式策略，不是 Windows/NTFS 实机行为。

### 当前 checkpoint 提交与 durability 协议

`PlatformAtomicCommitResult` 区分 `SUCCESS_DURABLE`、`NOT_COMMITTED_TARGET_UNCHANGED` 和 `RENAMED_DURABILITY_UNKNOWN`；旧 `platform_atomic_writer_commit()` 仅对第一种返回 true，保持 bool 兼容。write、file-fsync、close 或 rename 在目标替换前失败时，checkpoint 返回 `BREAK_RUNTIME_FAILED`，旧 manifest 不变并安全清理新 payload，实际 rename 次数为 0。

rename 成功后 directory open/fsync 失败时，新 manifest 已经可见。checkpoint 返回逻辑 `BREAK_RUNTIME_OK` 和 `CORE_APP_CHECKPOINT_COMMIT_VISIBLE_DURABILITY_UNKNOWN`，保留新 manifest 与 payload，不执行恢复 rename，并发出 fsync 警告。独立旧备份只用于恢复证据，不改变同目录提交结果。`CORE_APP_CHECKPOINT_COMMIT_DURABLE` 仅表示平台要求的步骤完成，不声称掉电、崩溃或硬件故障下持久性已保证。

故障测试只在 `test_core_app_assets` 和 `test_platform_fs_write` 的 Linux 测试进程内使用 linker wrappers 注入 write、file-fsync、rename 和 directory-fsync 失败，同时检查返回状态、实际 rename 次数、manifest 字节/generation、payload 和 probe；生产代码没有 test hook。

已执行的新套件为 18/18，覆盖恢复成功、恢复写失败、损坏旧 manifest、名称边界和规范化别名；资产/FS/Flow/动画/P1/Lua 定向集合为 8/8。生产变异临时无视恢复结果并无条件清理，恢复写失败用例如期从 18/18 降为 17/18，恢复后回到 18/18。Windows 实机、GPU、音频设备、听测和网络仍未验证。

### fix round 1 最终验证

完整 `cmake --build build-core-integration-normal -j3` 成功，`ctest --test-dir build-core-integration-normal -j3 -LE 'graphics|fuzz' -E 'fuzz' --output-on-failure` 为 331/331 通过，三个既有 D3D12/nm 合同测试按规则跳过。`ENGINE_BUILD_TESTS=OFF` 下 `core_app` 和 `core_app_asset_bake` 构建成功，no-tests baker 的 11 个输出与正式资产一致；`test_core_app_target_contract` 通过，两个 nm negative-path 测试仍按合同跳过。

提交前从 Git 索引执行 `git write-tree`，对该干净 tree 的 `engine/assets/core_app` 做 `git archive`，确认恰好 11 个路径且包含 8864 字节 `tone.wav`，解压到全新临时目录后以 `CORE_APP_FORMAL_ASSET_DIR` 指向归档资产。完整 18/18 再次通过，其中正式目录与 fresh baker 比较以及 BSCN/Flow/BANM/WAV/Lua readers 均实际读取归档文件，而不是当前源树。

## 同步、命名迁移与 fix round 2（2026-11-10）

### master 同步与命名边界

实施前 WIP diff 保存在 `.superpowers/sdd/2026-11-03-core-app-integration/task-2-fix2-before-master.diff`，独立 stash 为 `cef5784afeb52a37b1064d417a3fedc742e15162`。同步 merge 为 `0f2b137384fdc41f44509cc5a40b26c098213007`，双亲分别是 Task 2 fix1 与 master `ffdd2e865ec1e34568588404e69ae8c1716cafb4`；X11 移除、C++20/QUIC 和 Task 1/2 改动均保留，既有其它 stash 未使用或删除。

应用、核心库、baker、目录和测试现使用 `core_app`、`core_app_runtime`、`core_app_asset_bake`、`test_core_app_*`；checkpoint 文件/API/类型使用 `core_app_checkpoint`/`CoreAppCheckpoint*`。资产位于 `engine/assets/core_app`，设计文档为 `docs/design/core_app_integration.md`，新结果只使用 `build-core-integration-*`。P12 计划 Task 1–13 的后续 `scenario`、`core_app_input`、`core_app_simulation`、`core_app_render`、`core_app_audio`、`core_app_network`、`core_app_script` 名称同步更新。P0–P11 的 `break_kernel`、`BreakRuntimeError`、`test_core_style_prototype` 等既有公共名称未迁移。

`test_core_app_naming_contract` 防止新集成源码、资产、目标、测试和当前设计/计划重新引入旧前缀；只对明确的 P0 既有测试/文档引用豁免。`manifest.core` 的 magic 为固定 8 字节 `CORECKPT`，reader 只接受该标识，不双格式兼容。scenario 首行同步为 `core-app-scenario 1`，正式文件由重命名后的真实 baker 重新生成。

### 可区分提交结果

`PlatformAtomicCommitResult` 区分 `SUCCESS_DURABLE`、`NOT_COMMITTED_TARGET_UNCHANGED` 和 `RENAMED_DURABILITY_UNKNOWN`。旧 `platform_atomic_writer_commit()` 保留 bool 兼容，只在 `SUCCESS_DURABLE` 时返回 true；需要区分 rename 后状态的调用方使用 `platform_atomic_writer_commit_status()`，writer 仍在所有结果下被消费。POSIX 记录 rename 是否实际发生，Win32 保留 `MoveFileEx(WRITE_THROUGH)` 分支，未以 POSIX 证据代替 Windows 实机验证。

`core_app_checkpoint_write_manifest_ex()` 额外返回 `CoreAppCheckpointCommitResult`。只有 rename 前的失败返回普通 `BREAK_RUNTIME_FAILED`，保持旧 manifest 并按既有安全规则清理新 payload。rename 已成功而 directory open/fsync 失败时，不恢复新 manifest，不删除新 payload，返回逻辑 `BREAK_RUNTIME_OK` 和 `CORE_APP_CHECKPOINT_COMMIT_VISIBLE_DURABILITY_UNKNOWN`，同时发出明确 fsync 警告。旧 `core_app_checkpoint_write_manifest()` 保留逻辑提交 API，OK 也可能表示 unknown；需要 durability 区分的调用必须使用 `_ex`。`CORE_APP_CHECKPOINT_COMMIT_DURABLE` 仅表示平台要求的 file/directory 步骤完成，不声称任意崩溃、掉电或硬件故障下持久性已证明。

真实故障矩阵同时检查返回值、实际 rename 次数、manifest 字节/generation、旧新 payload 和 probe：write/file-fsync/rename 失败为 FAILED+NOT_COMMITTED，directory-fsync 失败为逻辑 OK+UNKNOWN；旧 manifest 损坏时的独立备份仍可用。rename 后没有恢复 writer 或第二次恢复 rename。

### 已执行的迁移后证据

新构建树的真实 `core_app` CLI/target、资产、命名和 reader focused 集合为 12/12（两个 nm negative-path 按既有合同跳过），`test_core_app_assets` 为 20/20，`test_platform_fs_write` 为 11/11。ASan+UBSan 和 TSan focused 均 4/4，无 sanitizer 报告。旧 scenario 数据标识曾使正式目录与 fresh baker 比较出现 19/20，使用最终 `core_app_asset_bake` 重生成后恢复 20/20。生产变异把 unknown 错映射为 FAILED，三个 rename 后协议用例按预期降为 17/20；恢复后再次 20/20。

正式 `engine/assets/core_app` 的 11 个文件均由最终 baker 生成，fresh 第二回逐字节一致。未运行 Windows/NTFS 实机、真实运行时主循环、GPU、音频设备/听测或网络；这些结果不构成崩溃持久性证明。

### 全量与交付验证补充

完整 `cmake --build build-core-integration-normal -j3` 成功，`ctest --test-dir build-core-integration-normal -j3 -LE 'graphics|fuzz' -E 'fuzz' --output-on-failure` 为 346/346 通过；`test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported` 按既有合同跳过。`ENGINE_BUILD_TESTS=OFF` 的 `build-core-integration-no-tests` 成功构建 `core_app` 与 `core_app_asset_bake`，no-tests baker 的 11 个输出与正式资产逐文件一致；`test_core_app_target_contract` 再次通过，两个 nm negative-path 仍按合同跳过。

master 的 X11 removal 合同和 C++20 public API/QUIC 相关测试均包含在上述全量结果中，没有为 Task 2 回退或排除这些既有行为。


## P12 Task 3：事务式 level 与 record 生命周期（2026-11-10）

本节是当前生命周期状态；上方 Task 1 的“合法配置始终 FAILED”和 Task 2 的“主循环尚未运行”仅保留为当时历史。同步 master `737ccc8b4227f2d53039119caf1a2b6066e2871e` 的独立 merge 为 `30c9285d9605ff07157f8563cda60279082f6269`，也是本任务 review BASE。合并没有冲突，X11 移除、CI 修复、Task 2 命名/资产/checkpoint 三态协议及双方文档均保留。

### 所有权与加载事务

`core_app --render=record --audio=record --fixed-step` 现在执行真实场景文件。主线程即 LogicThread，独占 `World`、`BreakKernel`、Lua/adapter、Flow、AI 和 physics 的可变状态；Runtime IO worker 只通过 VFS 返回有界字节，不接触这些对象。render/audio 分别只消费固定大小的 `CoreAppRender*`/`CoreAppAudio*` POD 快照与命令。

每次 load 都分配独立 `CoreLevel` candidate，顺序为：注册 ECS 组件并创建 World → Runtime IO 读取 BSCN、`scene_load_binary_memory` 在 candidate World/Scene 上完成 CPU staging → Flow 反序列化/实体引用验证、两个正式 Lua module 加载和 adapter 创建 → `break_kernel_level_open` 验证正式 actor sidecar 并 adopt → physics ground/user body → 8x8 CPU navmesh、AI runtime/Chaser agent → BANM decode → record resource POD staging → World/Scene/Flow/resource 交叉引用。只有全部成功后才执行一次 `application->level = candidate` 并递增非零 u64 generation。

candidate 的任一模态资源或验证失败都走统一逆序销毁，不修改当前 level 指针或 `next_generation`。已有 level 时 replacement 失败会写 `load_rejected` 并继续旧 level；没有已提交 level 的启动失败退出 2。显式 unload 先使当前指针失效，再销毁旧 generation。正常 replacement 成功时也先完成 candidate，再提交新代并释放旧代。

`break_kernel_level_open` 的 load hook 不重复读取 BSCN：它只确认先前 `scene_load_binary_memory` 已填充同一 candidate 的 World/Scene。这样 P1 的 sidecar/adopt/close 生命周期是真实执行路径，同时避免第二次替换 World。

### Runtime IO 与 shutdown

整个进程只调用一次 `break_runtime_io_init`。BSCN completion 的字节被 Scene 复制后先释放 request，再进行后续 staging 或下一次 VFS mount/load；旧 request 不跨 level 保留。正常 shutdown 按 network→audio→render→level 注册 coordinator 回调：关闭 admission/producers 和 audio queue、drain、join、render idle/destroy，level drain 后执行一次 Runtime IO shutdown，确认 `active=0`，最后销毁 level/VFS。network 本任务只有生命周期占位，没有传输实现。

启动失败或 coordinator sticky FAILED 不调用 coordinator stop；`app_rollback` 显式执行 audio drain/join/destroy、render idle/destroy、candidate/current level destroy、Runtime IO shutdown 和 VFS destroy。失败 trace 写 `runtime_failed`，不会伪写正常 `runtime_stopped`。

### record 边界与场景

`core_app_render.c` 只记录 BSCN manifest 的非零 resource id、generation 和 frame id；没有 RHI device、GPU restore 或 `engine_rhi_headless` 链接。Task 1 已存在的 `core_app` 目标仍按配置链接 Vulkan/OpenGL runtime，但 record 路径不创建设备，不能解释为 GPU 证据。`core_app_audio.c` 是 16 项固定容量 FIFO，记录 listener/stop 的命令顺序；没有声卡 worker、source 控制或听测。

Task 2 的正式 `load_unload.scenario` 无需修改：frame 1 load、frame 2 unload、frame 3 load、frame 4 unload、frame 5 end。实际 trace 包含有序的 runtime_running → level_loaded 1 → frame 1 → audio listener 1 → level_unloaded 1 → level_loaded 2 → runtime_stopped，也记录第二代 frame/unload 和最终 `io_stopped active=0`。场景 parser 是 Task 3 内部的有界生命周期子集，另外允许 `load ROOT` 以测试跨资产 root 的失败 replacement；Task 4 的输入/移动语义不在此实现。

热帧路径只做固定数组 POD 拷贝、固定 FIFO 操作和 trace 输出，没有堆分配。堆分配限于进程启动和 level staging，固定上限为 64 个 scenario step、64 个 render resource、16 个 audio command、4 个 Runtime IO request 和 1 个 IO worker。

### 验证与限制

真实进程 CTest 先对 stub 观察到退出 2 和完整事件缺失，再对实现 GREEN。正常流程、缺失 BSCN、损坏 Flow、未知 Actor class、缺失 Lua module、以及“有效 load → 坏 Flow replacement → 旧 generation frame 2”均由 `test_core_app_lifecycle_load_unload` 启动真实 `core_app`，没有库 substitute。四个启动失败均退出 2，有各自 stage 诊断，没有 level/frame commit，并以 `io_stopped active=0` 结束。

生产变异曾在 Flow 验证前插入 `application->level = candidate`；正常与 replacement 进程发生段错误，失败 fixture 也无法保持合同，测试按预期 RED。删除该变异行后恢复 GREEN。focused Runtime/BreakKernel/Scene 回归 5/5、core_app 既有合同 6/6（两个 nm negative-path 按合同跳过）、全量非图形 348/348 通过。ASan+UBSan 和 TSan 生命周期各 1/1 通过；no-tests 的 `core_app`/`core_app_asset_bake` 均构建成功。

这些证据仅是 Linux CPU/record 生命周期证据。没有输入/用户模拟、GPU `asset_scene_restore`、窗口或像素、音频设备/听测、网络、完整 checkpoint 状态恢复或完整 device worker；Windows 和其他平台未运行。VFS 的 16 mount 上限和 Runtime IO/VFS 路径上限仍是当前有界配置，超长路径或超过 mount 预算会明确拒绝 load。


## P12 Task 3 独立评审 fix round 1/5（2026-11-10）

本轮只修复 Task 3 的事务、Runtime IO/VFS 和真实进程测试，不改变 Task 4+ 范围。评审 BASE 为 `da5d475aa97823c01de2e90af351ad17b4ab2bff`；两个 Critical、三个 Important 和两个 Minor 均按下述机制闭合。

### mount namespace 与 candidate 一致性

应用拥有的 VFS 只用于 candidate BSCN，且始终只有一个 DIR mount slot。每次 `stage_bscn` 在提交新 request 前清空上一 candidate 的 DIR namespace，再 mount 本次 `asset_root`；不会从新 root 回退到旧 root。上一 level 的 World/Scene/record resource 已全部 CPU staging，不依赖旧 mount，因此丢弃旧 namespace 不影响已提交 level，也不会累积 16 个 mount。应用不允许其他 mount 类型或多 slot 状态进入该路径。

真实测试先 load good，再执行 17 次缺失 BSCN replacement，最后再次 load good。17 次都以 generation 1 reject，旧 level 持续逐帧，最后一次以 generation 2 成功 replacement，覆盖失败配额和 valid→valid 分支。修复前同一 fixture 连续错误提交到 generation 15，随后才因 mount 上限拒绝。

### commit 尾部与双代所有权

`core_app_level_load` 现在分别返回 `committed` 和 `runtime_fatal`。所有 staging 阶段失败（包括 render/crossref）在已有 level 时统一写 `load_rejected` 并继续旧代；只有无旧代可回退时才终止。commit 后的 audio/drain/trace/render 错误写 `runtime_fault stage=commit`，不会再写 `load_rejected` 或继续下一帧。

成功 replacement 在指针/generation 提交期间把 previous 保存在 `CoreApp.retired_level`，直到实际销毁后才清空。rollback 分别清理 current 和 retired，覆盖 commit 尾部任意失败点。`level_destroyed` 只在实际销毁已提交 level 后记录；成功 replacement、commit 尾部和 sticky shutdown 测试都要求每个 generation 恰好出现一次。销毁前保存 generation，避免事件读取已释放对象。

Linux 测试用独立 `LD_PRELOAD` 库对 `level_unloaded` trace 的一次 `fflush` 注入 EIO。实际 trace 为 `runtime_fault commit → destroyed 2 → destroyed 1 → io_stopped active=0 → runtime_failed`，没有伪 reject/伪停止。对 `io_stopped` 注入同类错误则覆盖 coordinator callback 进入 sticky FAILED 后的应用级显式 rollback。

### IO timeout quiescence

首次 `wait_completion` 的 TIMEOUT 不再直接允许后续 mount，也不使用只统计 caller request 的 `stats.active` 误判 worker 已停止。代码对同一个 request 再做一次有界等待；真实 completion 只在 worker 的 VFS read 完成后发布，因此消费 completion、释放 message/request 并记录 `io_quiesced` 后，后续 mount 才安全。第二次等待失败或 quiescence trace 失败属于 runtime fatal，candidate 清理后由 shutdown/join 收尾，不再继续 scenario。

测试的 preload `fread` 在 timeout replacement 的 BSCN 上延迟 6 秒，scenario 随后再次 load good。修复前 TSan 实际报告主线程 mount 与 IO worker `vfs_open` 的数据竞争；修复后普通和 TSan 均完成 reject→旧代 frame→generation 2 replacement→正常停止。生产代码没有 test hook，测试库不替换 application/runtime 库。

### 其他覆盖与 Minor

- 将正式 BSCN 的 `MESH_DATA` chunk 标为未知类型，保留可解析 Scene 但缺少 geometry，真实触发 crossref reject；旧 generation 继续，不再因 stage 特判退出进程。
- 成功 valid→valid replacement、17 次 mount reject、commit 尾部、sticky FAILED、IO timeout、crossref 均进入同一个真实进程 CTest，因此 ASan+UBSan/TSan 执行相同路径而非只跑旧主路径。
- 删除未使用的 `old_request`；`retired_level` 具有明确所有权。
- `CORE_APP_AUDIO_QUEUE_CAPACITY=16` 仍仅为 Task 3 临时 record 容量。源码注释和 Task 9 计划均明确：Task 9 必须扩展为 256，并实际测试超过 256 个未消费命令的 OVERLOAD 与 drain 后恢复，不能把 16 当成最终常量。

mount 清空、commit 分类和第二次 completion 等待分别做了独立生产变异；三者都取得针对性 RED 后恢复 GREEN。最终全量非图形为 348/348，no-tests 的 `core_app`/`core_app_asset_bake` 构建成功，ASan+UBSan 和 TSan 的完整 lifecycle 各 1/1，无 sanitizer 报告。证据仍限 Linux CPU/record；LD_PRELOAD 故障注入在非 Linux 平台标为 UNVERIFIED，不声称跨平台覆盖。

## P12 剩余验证登记关闭（2026-11-15）

### 有界 IO 等待的故障结果

- `stage_bscn` 第一次 5 s completion 等待超时后再等一次。第二次等待失败，或 `io_quiesced` trace 写入失败，都会设置 `runtime_fatal`，主循环随后写 `runtime_fault stage=bscn` 并以 2 退出，不会降级为 `load_rejected`。
- `io_quiesced_eio` 用 `CORE_APP_TEST_FAIL_QUIESCED_FLUSH` 在 `io_quiesced` 行后注入 `fflush` `EIO`。`io_second_wait_fail` 让读取阻塞 25 s，超过两次等待和 5 s shutdown 的总和。
- `break_runtime_io_shutdown` 超时返回 `BREAK_RUNTIME_TIMEOUT`，facade 保持 STOPPING，不释放任何对象。因此 `core_app_stop_io` 不写 `io_stopped active=0`，测试断言 trace 中没有这一行。

### Baker 的 Flow 身份与端口

`test_core_app_assets` 断言 add-item 节点的目标实体正好是 `{2, 1}`（sidecar 中的 `User`），并断言两条 exec link 的 source port 依次为 `BREAK_FLOW_EVENT_EXEC_OUT`、`BREAK_FLOW_DELAY_EXEC_OUT`。

### 物理修正包（2026-11-15）

`CoreAppNetworkHooks` 新增两个可选钩子 `physics_correction_wanted` 和 `physics_correction`。对端报告 DESYNC 时，transport 把该连接的槽标为 `correction_pending`。`app_network_publish` 在 `tick` 之后询问 `physics_correction_wanted`，为真时按 `physics_sync_correction_size` 分配缓冲、`physics_sync_encode_correction` 编码当前物理世界，再交给 `physics_correction`（字节只在调用期间借用，调用后释放）。超过 `CORE_APP_PHYSICS_CORRECTION_MAX_BYTES`（64 KiB，与网络载荷上限用 `_Static_assert` 锁定）的修正不编码。transport 只发给仍在等待且可发送的槽（id `0x4003`，v1），发送成功或连接已关闭时清除标记，OVERLOAD 时保留到下一 tick。同一 tick 前的多次 DESYNC 合并为一次修正。`network_stats` 末尾追加 `physics_corrections_sent`。

测试：loopback 场景 A 在发出 DESYNC 报告后等待 `0x4003`，客户端手工校验 PSNP 魔数、长度字段和 FNV-1a 校验和；新增第二个认证对端 A2，它从不报告 desync，读到比修正 tick 更新的报告之前不得收到修正。驱动脚本断言 `authenticated==3`、`physics_corrections_sent>=1` 且不超过 `physics_desynced`，离线 trace 对比仍逐字节相同。本机一次运行：修正 10644 字节，`physics_desynced=2`，`physics_corrections_sent=1`。8 项变异全部被捕获（其中「不标记 pending」因未使用变量在编译期失败，同一行为由「wanted 恒为假」变异在运行期覆盖）。

### trace 转换为 break.trace（2026-11-15）

`core/trace_core_app.h` 的 `break_trace_core_app_to_chrome` 读取 `--trace` 写出的文本，生成 Chrome trace-event JSON：每条有效 `COREAPPTRACE version=1` 行变为 `cat=core_app`、`ph=i` 的事件，`name` 取 `event=` 的值，`ts` 为序号，其余字段进 `args`。文本格式本身没有改变。不合格的行（前缀错误、版本不是 1、缺 `event=`、字段没有 `=`、空键、重复键、超过 32 个字段）被跳过并计入 `skipped`。

补充（2026-11-16）：行内可带可选字段 `ts_us=<微秒>`（规范十进制、最多 18 位）。有该字段时它成为事件的 `ts`，不再进入 `args`，并计入 `BreakTraceCoreAppReport.timestamped`；`ts_us` 不是规范十进制时整行跳过。没有 `ts_us` 的行仍以序号为 `ts`，旧 trace 转换结果逐字节不变。约定生产方要么每行都写 `ts_us`，要么都不写。见 `docs/superpowers/plans/2026-11-16-core-app-trace-timestamps.md`。

补充（2026-11-16）：`core_app --trace-timestamps`（需要 `--trace`）让每条 trace 行在 `COREAPPTRACE version=1 ` 之后带 `ts_us=<单调时钟微秒>`，配合 `--trace-json` 得到真实时间轴。core_app 的全部写入点（`app_trace`、渲染、音频、GPU、网络传输）都经 `core/trace_core_app.h` 的 `break_trace_core_app_fprintf` / `vfprintf` / `write`；时钟由 `break_trace_core_app_set_clock` 进程级设置，默认未设置时直接调用 `vfprintf`，输出与 libc 调用和以前完全一致。时钟是本机单调时钟，同一台机器上多个进程的 trace 可直接由 `trace_merge` 对齐；不同机器之间仍需时钟对齐。见 `docs/superpowers/plans/2026-11-16-core-app-trace-ts-writer.md`。

补充（2026-11-16）：`core/clock_offset.h` 提供不同机器之间的时钟偏移估计。一个样本是 NTP 式的四个微秒时间戳（A 发送 t0、B 接收 t1、B 回复 t2、A 接收 t3），`offset = floor(((t1-t0)+(t2-t3))/2)` 为 B 减 A，`delay = (t3-t0)-(t2-t1)`。t2 < t1、往返短于 B 的停留时间（含 t3 < t0）或时间戳超过 2^61 的样本被拒绝并计数。估计器保留最近 8 个样本，取 delay 最小者（相同时取最新），误差上界 `ceil(delay/2)`，无论两个方向如何分配延迟都成立。`clock_offset_merge_shifts` 把偏移换算成 `trace_merge --offset-us` 所需的两个非负平移量。探测包在 core_app 会话协议上的收发尚未实现。见 `docs/superpowers/plans/2026-11-16-clock-offset-estimator.md`。

补充（2026-11-16）：探测包线格式。消息 `0x4004`（`BREAK_NET_MESSAGE_ID_CLOCK_PROBE`）只在 AUTHENTICATED 阶段接受，载荷恰好 32 字节，小端：`[0]` u32 magic `CLKP`（`0x504b4c43`）、`[4]` u8 kind（1 请求 / 2 回复）、`[5..7]` 保留须为 0、`[8]` t0、`[16]` t1、`[24]` t2（微秒）。`core_app_clock_probe_decode` 依次报告 TRUNCATED/OVER_LIMIT（长度不是 32）、BAD_MAGIC、BAD_VERSION（kind 非法）、INVALID（保留字节非 0，或请求带了 t1/t2），失败时不写输出。`core_app_clock_probe_encode` 对非法 kind 或带 t1/t2 的请求返回 INVALID，容量不足返回 OVER_LIMIT，失败不碰缓冲区。`core_app_clock_probe_answer` 只接受请求且要求 t2 >= t1，回复回显 t0。A 端用 `t0, t1, t2` 加本地接收时间 t3 即可喂给 `clock_offset_add`。见 `docs/superpowers/plans/2026-11-16-clock-probe-wire.md`。

补充（2026-11-16）：服务端应答时钟探测。transport 为 `0x4004` 注册处理函数，进入处理函数时先取 `t1 = time_microseconds()`，解码失败或收到的不是请求时 `clock_probe_decode_failed` 加一并返回失败（会话层计为 handler_failed，连接不关闭）。合法请求按连接槽保存（同一 tick 内只保留最新一个），`net_send_pending` 在发送前取 `t2 = time_microseconds()` 组装回复，因此停留时间包含等待下一 tick 的时间，不影响偏移估计的正确性，只放大误差界。槽不可发送时丢弃待答请求，连接关闭时清除。`network_stats` 末尾追加 `clock_probes_answered` 和 `clock_probe_decode_failed`。loopback 测试中对端 A 先发 31 字节探测、带 t1 的请求和一个回复（三者都不得被应答），再发 4 个请求并把回复喂给 `ClockOffsetEstimator`；两端在同一台机器上读 CLOCK_MONOTONIC，真实偏移为 0，测试要求估计值在 `error_us` 之内（本机一次运行 `offset_us=8 error_us=71`），驱动脚本要求 `clock_probes_answered == 4`、`clock_probe_decode_failed >= 3`。见 `docs/superpowers/plans/2026-11-16-clock-probe-responder.md`。

补充（2026-11-16）：服务端主动探测。每个连接槽有一个 `ClockOffsetEstimator` 和至多一个未答请求。`net_send_pending` 在 producing 且事件队列为空时，对每个可发送槽每 8 个 tick 发一个请求（t0 取发送前的 `time_microseconds()`）；32 个 tick 无回复则丢弃并计入 `clock_probes_lost`。间隔和超时按 tick 计而不是墙钟，因为无窗口运行时 1500 tick 只需约 0.1 秒。处理函数收到 REPLY 时先取 t3，t0 与未答请求一致才成为样本（`clock_replies_matched`），否则计入 `clock_replies_unmatched` 并返回失败；样本被估计器拒绝时计入 `clock_samples_rejected`。估计器首次积累 4 个样本时写一行 `COREAPPTRACE version=1 event=network_clock_offset session=<id> offset_us=<对端减服务端> error_us=<误差界> samples=4`，该行以 `event=network` 开头，离线对比时被过滤。loopback 测试中对端 A 应答服务端请求，故意留一个不答、发一个 t0 错误的回复和一个重复回复；驱动脚本要求 `clock_probes_sent>=4`、`clock_replies_matched>=4`、`clock_replies_unmatched>=3`、`clock_probes_lost>=1`、`clock_samples_rejected==0`，trace 中恰好一行 `network_clock_offset` 且 `|offset_us| <= error_us`。把该偏移交给 `trace_merge` 见下一段。见 `docs/superpowers/plans/2026-11-16-clock-probe-initiator.md`。

补充（2026-11-16）：`trace_merge --clock-offset SERVER_TRACE` 从服务端文本 trace 读取偏移。`break_trace_core_app_clock_offset`（`core/trace_core_app.h`）用转换器的同一行解析器扫描合法行，只看事件为 `network_clock_offset` 的行：恰好一行且 `offset_us` 为可带负号的规范十进制（无前导零、无 `-0`、无 `+`、至多 18 位）、`error_us` 为规范十进制时返回 OK；没有该行返回 NOT_FOUND，多行（多个对端）返回 AMBIGUOUS，字段缺失或格式不规范返回 MALFORMED，输出只在 OK 时写入。工具要求恰好两个输入（第 1 个为服务端 JSON，第 2 个为对端 JSON），不能与 `--offset-us` 同用；偏移经 `clock_offset_merge_shifts` 换算成两个非负平移量，分别作用于两个输入，并在 stdout 打印 `trace_merge: clock offset offset_us=N error_us=M`。读取或解析失败退出 1，用法错误退出 2。多个对端时仍需手动用 `--offset-us`。见 `docs/superpowers/plans/2026-11-16-trace-merge-clock-offset.md`。

补充（2026-11-17）：多个对端的自动对齐。`trace_merge --clock-offset SERVER_TRACE SERVER.json --session N PEER.json [--session M PEER2.json ...]`：`--session` 只作用于下一个输入，第 1 个输入是服务端，不能带 `--session`；一旦使用，其余每个输入都必须带，且必须与 `--clock-offset` 同用；不带 `--session` 时保持原来的两输入用法。每个对端的偏移由 `break_trace_core_app_clock_offset_for_session` 读取：只统计 `session=` 为规范十进制（无符号、无前导零、不超过 u64）且等于 N 的 `network_clock_offset` 行，其他会话的行（即使格式错误）被忽略；时钟行缺少规范 `session` 时返回 MALFORMED，同一会话多行返回 AMBIGUOUS。平移量由 `clock_offset_merge_shifts_many`（`core/clock_offset.h`）计算：offset_i 为对端 i 减服务端，base = max(0, max offset_i)，服务端平移 base，对端 i 平移 base − offset_i，全部非负且放在同一时间轴上；单个对端时与 `clock_offset_merge_shifts` 结果相同。stdout 对每个对端打印 `trace_merge: clock offset session=N offset_us=... error_us=...`，失败信息带 `for session N`。见 `docs/superpowers/plans/2026-11-17-trace-merge-multi-peer.md`。

`core_app --trace-json PATH`（需同时给出 `--trace`）在运行结束后调用上述转换并写出 JSON；写入失败时退出码为 2。

## 补充（2026-11-17）：物理增量修正包

`physics_sync` 新增增量修正包（magic `0x444e5350`，"PSND"）。完整修正包每次都带整个 `physics_snapshot_save` 负载；增量包只带相对一个双方都持有的基线快照发生变化的字节。

- 头部 28 字节：tick、基线 tick、基线字节数、基线 FNV-1a 32、目标字节数、目标 FNV-1a 32。之后是若干区段 `(offset u32, len u32, bytes)`。
- 基线按目标长度零扩展或截断，所以 body 数量变化时也能编码；目标只增长时，新增部分的零字节不需要发送。
- 编码端把不超过 8 字节（一个区段头的大小）的未变化间隙并入相邻区段，避免区段头开销超过它节省的字节。
- `physics_sync_delta_ticks` 只读两个 tick，接收方据此选择基线。
- `physics_sync_decode_delta` 依次校验 magic、基线校验和、目标容量、每个区段（非空、升序、不重叠、在目标范围内、不越过包尾，偏移和长度按 64 位相加防止回绕），最后校验重建结果的校验和。基线字节数字段只作说明，长度不同的基线校验和必然不同。
- `physics_sync_apply_delta` 在调用方提供的 scratch 缓冲区里重建快照，校验通过并且 `physics_snapshot_restore` 成功后才重置 tracker；任何失败都不改世界、tracker 和 `*out_tick`，与完整修正包一致。

core_app 还没有接入增量包：权威端需要为每个对端保存最近确认的基线，并决定发送增量还是完整包。这是下一个切片。

## 补充（2026-11-17）：core_app 发送增量物理修正

transport 为每个连接槽保存一个 `PhysicsSyncBaseline`：这个对端最近一次成功发送的修正对应的快照及其 tick。规则如下：

- 对端回报某 tick 的 MATCH，且该 tick 不早于基线 tick 时，基线标为已确认。已应用修正的对端会匹配，丢掉修正的对端会保持分歧，永远不会确认。
- `net_physics_correction` 先用 `physics_sync_correction_payload` 从 core_app 交来的完整包中取出快照，再逐槽调用 `physics_sync_baseline_encode`：基线已确认且增量严格更小时发增量包，否则发完整包。
- 发送成功后，把该快照存为新的基线，确认标记清零。所以对端如果丢了基线，在下一次确认之前最多只会收到一个增量包。
- 连接关闭、槽复用和 transport 销毁时都会释放基线。
- `network_stats` 末尾追加 `physics_delta_corrections_sent`，它也计入 `physics_corrections_sent`。

接收端使用 `physics_sync_apply_received`：按 magic 分派完整包或增量包。增量包按自己持有的基线解码，分配目标缓冲区之前先用世界容量限制目标长度。成功后，恢复的快照成为新的持有基线；失败时世界、tracker 和基线都不变。

loopback 场景 A 收到第一个完整修正（本机 10644 字节）后，用自己世界的哈希回报持有基线的 tick（与权威端一致，属于 MATCH），再发一次 desync。第二个修正必须是增量包（本机 28 字节）、基线 tick 等于客户端持有的 tick，并且应用后与权威端回报的哈希一致。

场景 A 先发了两次 desync，第一个修正发出前它们会合并；但第二次可能在第一个修正发出之后才被处理，于是再触发一个针对未确认基线的完整修正。所以客户端最多重试 3 轮：收到额外的完整包就应用并重新确认。驱动脚本要求额外完整包也收敛，而且 `physics_delta_corrections_sent` 恰好为 1。

变异测试：transport 的 4 项中 3 项被捕获。存活的 1 项删掉了完整包解析失败时的提前返回；这种情况下快照为 NULL，`physics_sync_baseline_encode` 同样拒绝，两者行为等价。`physics_sync` 的 19 项中 18 项被捕获。存活的 1 项把接收端的目标长度上限放宽一个 body，这个上限只约束分配大小，超长目标随后也会被解码和 `physics_snapshot_restore` 拒绝，同样等价。

## 补充（2026-11-17）：认证 trace 行带会话号，loopback 稳定性修正

服务端认证成功时写的行改为 `network_session result=authenticated session=S tick=N`。`S` 与 `network_clock_offset session=S` 使用同一个 `break_session_manager_session_id`。这样只看服务端 trace 就能列出所有认证过的会话，并把时钟偏移对应到其中一个，`trace_merge --session` 的取值有了依据。

驱动脚本（loopback 与 late_auth）新增断言：
- 每条认证行都带规范的十进制 `session=`；
- 会话号互不重复；
- 认证行条数等于 `network_stats` 的 `authenticated`；
- loopback 中唯一一条 `network_clock_offset` 的会话号属于已认证会话。

改格式前两个用例都失败（RED），改后通过。

为排查稳定性，本次把 loopback 连续跑了 20 多次，发现两处与时序有关的偶发失败，都在测试客户端，已修正：
- `a_answered_server_clock_probes`：原来要求累计应答 6 次服务端时钟探测，但前面各阶段已经应答了多少次取决于时序。跳过的那一次可能出现在累计已满 6 次之后，于是判定失败。现在改为：等到跳过的请求出现后，再应答 2 次，并且累计不少于 6 次。
- `a_received_delta_physics_correction`：第一次修正前重复发出的 desync 可能晚到，每次都触发一个新的完整修正，把服务端基线移到客户端正在确认的 tick 之后。三轮重试都可能落空。现在每轮先读到比持有基线新 4 个 tick 的报告，并在此之前应用途中收到的所有修正，确认的就是服务端最新的基线。修改后连续 15 次通过，每次都在第 1 轮拿到增量包。

## 补充（2026-11-17）：服务端告知对端会话号

认证成功后，服务端给对端发一条会话欢迎消息 `0x4005`（`BREAK_NET_MESSAGE_ID_SESSION_WELCOME`，v1，只在 AUTHENTICATED 阶段接受，`IDEMPOTENT`）。载荷恰好 16 字节，小端：`[0]` u32 magic `SESW`（`0x57534553`）、`[4]` u32 保留须为 0、`[8]` u64 会话号（非 0）。会话号与服务端 trace 里 `network_session result=authenticated session=S` 和 `network_clock_offset session=S` 的 `S` 相同，对端把它写进自己的 trace，`trace_merge --session S PEER.json` 就不再需要人工对应。

- `core_app_session_welcome_encode`：会话号为 0 或指针为 NULL 返回 INVALID，容量不足返回 OVER_LIMIT，失败不碰缓冲区。
- `core_app_session_welcome_decode`：长度不足返回 TRUNCATED，超长返回 OVER_LIMIT，magic 错返回 BAD_MAGIC，保留字节非 0 或会话号为 0 返回 INVALID，失败不写输出。
- transport：每个连接槽有 `welcomed` 标志。`net_send_pending` 先发欢迎，再发时钟应答、时钟请求、snapshot、物理报告；在欢迎发出之前该槽不算可发送（`net_slot_sendable` 要求 `welcomed`），所以欢迎是对端认证后收到的第一条应用消息。发送失败时下一次 pump 重试。槽复用、关闭、销毁时清零。`network_stats` 末尾追加 `session_welcomes_sent`。
- 服务端不为 `0x4005` 注册处理函数。对端发来的欢迎消息被会话层计为 `handler_failed`，连接不关闭。

loopback 测试：对端 A、A2、F（late_auth 模式下为 G）各自恰好收到一条合法欢迎，且在任何其他应用消息之前；A 与 A2 的会话号不同；被拒绝的对端（未认证、未知 id、错误 PSK、认证超时）收不到欢迎。A 还向服务端发一条欢迎，之后会话仍可用。驱动脚本要求 `session_welcomes_sent` 等于 `authenticated`，客户端报告里的每个会话号都是服务端 trace 里的已认证会话，且互不重复。见 `docs/superpowers/plans/2026-11-17-session-welcome.md`。

变异测试 16 项，加上一项组合变异：
- 编解码 8 项全部被捕获。
- transport 中“不发欢迎”“重复发送”“不计数”“会话号错误”被捕获。
- 槽复用时和关闭时的两处清零单独去掉都不变红，两者互为冗余；同时去掉时被捕获（复用槽的新对端收不到欢迎）。
- 去掉 `net_slot_sendable` 对 `welcomed` 的要求不变红：欢迎在同一次 pump 中最先发出，只有欢迎发送失败（过载）时顺序才会被打乱，loopback 不会出现这种情况。
- 把“槽已认证且会话号一致”放宽为“槽非空”不变红：未认证槽的会话号为 0，编码器拒绝 0，所以仍然不会发出。这两条是纵深防御，没有测试单独钉住。

本机 loopback 与 late_auth 连续 12 次通过。

仍缺：core_app 运行时本身还没有作为客户端运行，所以没有哪个发布二进制会把会话号写进对端 trace；目前只有测试客户端读取它。



## Core App 语音 PCM 泵（2026-11-18）

`core_app_voice.{h,c}` 已进入正式 `core_app_runtime`。本节描述组件本身；它在 `core_app.c` 中的 CLI 与协调器接线见下文「Core App 语音通道」（2026-11-18 补充，早先本节写的“尚未由 core_app.c 调用”已不再成立）。组件固定 48 kHz 单声道、480 帧/包，使用真实采集、播放参考、`AudioVoiceAligner` 和 `AudioVoiceProcessor`，通过 16 项 SPSC 队列把 `BreakVoiceFrame` 交给消费者。手动与 worker 驱动共用 pump；worker 仅使用 reference 专用接口，不直接调用 mixer、网络或模拟状态。

生命周期顺序是 create → reference/capture start → worker，停止时先 join worker，再停 capture/reference，队列不清空。`worker_ready` 握手发布线程 id，外部 pump 在 worker 活跃时返回 REJECTED。满队丢最新包且 sequence 继续推进；统计包含 produced/dropped 和采集/参考 overrun。

`test_core_app_voice` 以 FAKE 设备完成独立处理链逐样本对照、容量/序号、分别缺输入和真实 worker 启停，普通、ASan+UBSan、TSan 均 5/5。九个变异（含队列 relaxed 发布与跳过 join）均判红。

仍缺：CLI 与协调器生命周期、网络 hook/编码/发送、设备丢失恢复、处理尾部排空、漂移补偿及真实声学验证。不得把该组件称为已完成在线语音。

## Core App 语音通道（2026-11-18）

`core_app --voice off|fake|device` 把上节的 `CoreAppVoice` 接入真实可执行程序。默认 `off`，现有 trace 逐字节不变。设计与计划见 `docs/superpowers/specs/2026-11-18-core-app-voice-lane-design.md`、`docs/superpowers/plans/2026-11-18-core-app-voice-lane.md`。

- **fake**：通道自带一个 FAKE 播放 `AudioSystem` 作参考源，采集也是 FAKE。CoreAppThread 每个固定 tick 注入 800 帧 440 Hz、幅度 0.25 的正弦，渲染 800 帧 FAKE 播放，再手动 `pump(4)`。没有 worker 线程，所以 record trace 保持确定性。
- **device**：必须同时给 `--audio=device`，否则 CLI 退出 2。通道借用已打开播放设备的 `AudioSystem`，采集用默认设备并启动 worker。播放通道已降级为 null、采集打不开或启动失败（组件把 `AUDIO_FAILED` 映射为 `BREAK_RUNTIME_UNAVAILABLE`），或采集只落到 miniaudio Null 后端时，trace 写 `event=voice mode=device result=unavailable reason=playback|capture fallback=none|off`：带 `--require-device` 时退出 77，否则通道关闭、运行继续。其他启动错误按普通启动失败处理。`--voice-null-capture` 强制 Null 采集后端，用来在有麦克风的主机上测试这条分支；它只能和 `--voice=device` 一起使用，否则 CLI 退出 2。FAKE 模式的启动错误即使是 UNAVAILABLE 也按 FAILED 处理，不会变成 77。
- **ready 行**：`event=voice mode=<m> result=ready frames=480 capture=<name>`，FAKE 为 `capture=fake`。设备名中的空格、制表符和换行替换成 `_`，因为 trace 按空格分字段；拿不到名字时写 `none`。
- **每个 tick**：所有模式都在音频 drain 之后弹出全部队列帧，检查序号是否逐一递增（不连续计入 `sequence_gaps`），并记录绝对值峰值。DEVICE 模式还检查 worker 错误：worker 在运行中出错（例如采集丢失）时写 `result=failed reason=worker`，以 `stage=voice`、`BREAK_RUNTIME_FAILED` 结束运行，不映射为 77，因为启动时设备是存在的。
- **协调器**：子系统 `voice` 位于 index 1（容量改为 5，audio、render、level 依次后移）。`stop_producers` 停止组件并 join worker（UNAVAILABLE 转为 FAILED），`drain` 弹出剩余帧，`join` 写 `stopped` 行并销毁组件与私有 FAKE 播放。销毁必须放在 join 阶段：audio 的 owner 线程在 audio 自己的 join 回调里关闭借出的设备，而 voice 的 index 更小、先执行。把销毁挪到 destroy 阶段会在 ASan 设备测试中报 heap-use-after-free。启动失败的 rollback 也按 voice 先于 audio 的顺序执行。
- **stopped 行**：`produced consumed dropped sequence_gaps peak capture_overruns reference_overruns`，位于 `runtime_running` 之后、`runtime_stopped` 之前。

测试：

- `test_core_app_voice_lane`（headless）：fake 100 tick，要求 produced≥160、consumed==produced、dropped=0、gaps=0、peak>0、两种 overrun 为 0、ready/stopped 顺序正确；两次运行 trace 逐字节一致；不带 `--voice` 时无 `event=voice`；非法取值、`--voice=device --audio=record`、以及不带 `--voice=device` 的 `--voice-null-capture` 都退出 2，且 stderr 必须是 CLI 诊断而不是 `runtime returned`。这是接线冒烟检查：FAKE 参考静音时处理链近似直通，不衡量回声消除质量。
- `test_core_app_voice_device`（`audio_device`，跳过码 77）：真实设备，要求 capture 名不为 none、produced≥1、consumed==produced、gaps≤dropped，且 voice stopped 先于 audio stopped。本机 PulseAudio「内置音频 模拟立体声」通过。
- `test_core_app_voice_null`（`audio_device`，跳过码 77）：强制 Null 采集，带 `--require-device` 退出 77 且 `fallback=none`，不带时退出 0 且 `fallback=off`，两种情况都不出现 ready 或 stopped 行。没有播放设备的主机上 trace 先出现 `event=audio mode=device result=unavailable`，此时测试报告跳过而不是失败。
- `test_core_app_voice` 第 7 项：采集设备无法启动时 start 与 start_threaded 返回 UNAVAILABLE（先 RED 后 GREEN）。
- TSan：真实 PulseAudio 设备在 libpulse 内部有竞争（栈顶是 libtsan 的 memcpy/recvmsg 拦截器，调用方为 `pa_*`）。`tests/core_app_audio_device_tsan.supp` 只用 `called_from_lib:libpulsecommon-*.so` 与 `called_from_lib:libpulse.so.0`；实测不加 suppress 和改用 `race_top` 都仍报告。
- TSan 补充（2026-11-18）：`test_core_app_voice_null` 虽然采集是 Null 后端，但播放仍打开真实 PulseAudio 设备，在 TSan 树里以同样的 libpulse 竞争失败（未改动的 HEAD 也一样）。现在它与 `test_core_app_audio_device`、`test_core_app_voice_device` 共用这份 suppress 文件，TSan 下 6 项相关测试全部通过。

残余风险：CI 没有音频设备，借用设备的关闭顺序只由本机 ASan 设备测试覆盖（voice/audio 顺序调换的变异只在本机判红）；voice 仍 live 时的 rollback 路径未测。仍缺：编码与通过网络 hook 发送、处理尾部排空、漂移补偿、设备丢失自动恢复和真实声学验收。

## 补充（2026-11-18）：语音帧经网络发送

设计与计划见 `docs/superpowers/specs/2026-11-18-core-app-voice-send-design.md`、`docs/superpowers/plans/2026-11-18-core-app-voice-send.md`。上节「仍缺」里的“编码与通过网络 hook 发送”由此交付（只覆盖服务端发往对端）。

- **消息**：`0x4006` `BREAK_NET_MESSAGE_ID_CORE_VOICE`，v1，只在 AUTHENTICATED 阶段接受，`IDEMPOTENT`，上限 `BREAK_NET_CORE_VOICE_MAX_PAYLOAD`（976 B，一帧 480 样本 BRV1）。载荷是一帧 `break_online_voice.h` 格式；core_app 发 BRV2（IMA ADPCM），单声道 480 样本为 `BREAK_VOICE_ADPCM_SIZE(1, 480)` = 260 B。注册表 count 27 / 26。
- **hook**：`CoreAppNetworkHooks` 新增可选 `voice_frame(user, frame)`，传一帧 PCM（`BreakVoiceFrame *`，只在调用期间借出，没有返回值）。为 NULL 时行为不变，`start` 校验不要求它。编码在传输层做，所以运行时库不链接编解码器。
- **调用点**：`app_voice_consume`（CoreAppThread，每个 tick 和 voice drain）弹出每帧后统计序号与峰值，再在网络子系统 live 时把 PCM 帧交给 hook。没有 hook 时不调用，离线 trace 不变。
- **传输**：`net_voice_frame` 先检查 `started && producing` 且 reactor 事件队列为空，不满足时整帧丢弃并计 `voice_frames_skipped`（不编码）；满足时用 `break_voice_encode_adpcm` 编成 BRV2（单声道 480 样本 260 B）发给每个已欢迎的存活连接。NULL 帧也计为 `voice_frames_invalid`。语音是实时数据，不排队、不重发。编码失败（上游缺陷）计 `voice_frames_invalid` 并丢弃。发送结果计入 `voice_frames_sent`（按对端计）、`send_overloads`、`send_closed`。`network_stats` 末尾追加 `voice_frames_sent=N voice_frames_skipped=M voice_frames_invalid=X`。
- **顺序**：network 是 index 0，在每个阶段都先于 voice（index 1）。network `stop_producers` 之后 voice drain 弹出的帧只会被计为 skipped；network destroy 之后 `app_network()` 返回 NULL，hook 不再被调用。
- **服务端只发不收**：对端发来的 `0x4006` 没有处理函数，会话层计为 `handler_failed`，连接不关闭。voice 模式测试覆盖：对端回发一条语音后仍能收到下一个 snapshot（`v_session_survives_voice_sent`）。`session_handler_failed` 本身不作判据，因为其他流量已经会让它大于 1。
- **链接**：编码器只在传输层使用，因此 `core_app_runtime` 的链接列表保持不变（`_core_app_runtime_expected` 仍是 HEAD 版本），只有 `core_app` 在启用传输时额外链接 `break_online`。这样离线 `core_app` 和 `core_app_asset_bake` 都不会被传递拉到 `break_crypto`/libcrypto。`net_recvfrom` 由 engine 的 `network.c` 在最终链接时提供。离线合同测试除了 `break_net_`/`break_session_`/snow，还检查二进制里没有 `break_voice_`/`break_crypto_` 符号（已确认 `readelf -d core_app | grep libcrypto` 为空）。

验证：

- `test_break_session`：`0x4006` 的字段与 count（先 RED：宏未定义）。
- `test_core_app_network_voice`（transport 构建、非 WIN32）：真实 core_app `--voice=fake --network` 跑 loopback 场景，对端 V 认证后收 30 条语音消息，逐条检查 v1、`BRV2`、48000 Hz、单声道、480 样本、恰好 260 B、序号连续，再经真实 `BreakVoiceReceiver` 解码。客户端用按序号驱动的虚拟播放时钟（`(sequence - first) × 10 ms`），网络抖动不会触发补帧；服务端跳过的帧会被补一次，其后的帧照常播放。要求报告 `voice frames=30 malformed=0 played=30`、`gaps <= voice_frames_skipped`（传输层按设计会丢弃来不及发送的帧，例如时钟回复还在排队时）、峰值 ≥ 4000（0.25 幅度音调约 8191，实测 8208），`voice_frames_sent >= 30`，voice ready/stopped 行正常，且非 network trace 与离线 `--voice=fake` 运行逐行相同。先 RED（收到 0 帧）后 GREEN。
- `test_core_app_net_transport` 新增 `voice_frame_counts_invalid_and_skipped_frames`：生产中传 NULL 与 `sample_count=0` 得 invalid=2，`stop_producers` 后两帧得 skipped=2。删掉跳过检查的变异判红。
- `test_break_online_voice` 新增 `voice_sequence_clock_conceals_a_skipped_frame_and_plays_the_next`：序号 7、8、10、11 在序号时钟下播放 4 帧、补 1 帧（序号 9）。
- 变异：删掉 hook 调用、改发 BRV1，都让 `test_core_app_network_voice` 失败。

仍缺：服务端接收与混音对端语音、按对端路由或静音、真实对端上的抖动与漂移处理、尾部排空、设备恢复、Opus。

## 补充（2026-11-18）：服务端接收对端语音

设计与计划见 `docs/superpowers/specs/2026-11-18-core-app-voice-receive-design.md`、`docs/superpowers/plans/2026-11-18-core-app-voice-receive.md`。上节「仍缺」里的“服务端接收对端语音”和“尾部排空”由此交付（只接收与统计，不混音、不转发）。

- **处理函数**：`net_start` 为 `0x4006` 注册 `net_on_voice`。它在 CoreAppThread（会话层 poll）上运行，会话层已保证只有 AUTHENTICATED 阶段的消息能到达。找不到槽位或槽位正在关闭时返回 false（会话层计 `handler_failed`）。这里不用 `net_slot_live`：`authenticated[slot]` 要等本批事件处理完后的 `net_sync_sessions` 才置位，和 AUTH 同一批到达的语音会被误拒。空载荷计入 `voice_frames_dropped` 并返回 true。其余情况把载荷推入该连接的 `BreakVoiceReceiver` 并立刻 pump 一次，所以接收器的 inbox 最多只存一条。
- **每连接抖动缓冲**：接收器在该连接第一条语音到达时创建：48 kHz、单声道、480 样本，`jitter_delay_ms = 40`，`jitter_capacity = 64`（接收器上限，TLS 是有序流，突发到达的帧不会溢出），`queue_capacity = 4`。创建失败时这条消息被拒绝，下一条重试。
- **播放**：`net_tick` 在 `net_pump` 之后按单调时钟弹出到期帧，每个槽位每 tick 最多 16 帧，只要 tick 不超过 160 ms 就能跟上一路 10 ms 帧流；服务端更慢时会落后，接收器随后计 overload。上限的作用是：如果对端发来序号跳得很远的一帧，接收器不会在一次循环里补出中间所有缺失帧。播放出的帧只更新 `voice_peak`（最大绝对样本值），补帧计入 `voice_frames_concealed`。对端语音不会到达关卡、模拟、音频设备或语音通道。
- **尾部排空**：连接关闭或传输出错时释放槽位，`net_destroy` 也会释放所有槽位，都在输出统计之前完成。释放时先用 `now = UINT64_MAX` 弹出剩余帧（最多 128 帧），对端关闭前发出的帧按序播放或补帧，然后把接收器统计加到总数里，再销毁接收器。排空上限没覆盖到的已接收帧（例如对端在播放开始前送来序号相差很远的两帧）计入 dropped。释放必须在创建接收器的线程（传输层所属线程）上进行，否则接收器拒绝 stats 和 destroy。
- **统计**：`network_stats` 末尾追加 `voice_frames_received`（接收器 accepted）、`voice_frames_played`、`voice_frames_concealed`、`voice_frames_dropped`（invalid + duplicate + stale + overload）和 `voice_peak`。格式错误、格式不符、重复、过期或溢出的帧只计数，连接保持打开。统计行缓冲从 1024 扩到 1536 字节。

验证：

- `test_break_online_voice` 新增 `voice_pop_at_max_time_flushes_buffered_frames_in_order`：40 ms 延迟下缓冲 3 帧，`now = 0` 时没有帧到期；之后用 `UINT64_MAX` 按序弹出 5、6、7，都不是补帧，然后没有剩余帧。这条测试固定了尾部排空依赖的接收器行为。
- `test_core_app_network_voice`：对端 V 解码完服务端的 30 帧后，一次性回发 20 帧 0.25 幅度方波 BRV2（序号 0..19），再发序号 19 的重复帧和一帧声明 16 kHz 的帧，然后发一个时钟探测。同一会话的消息按序处理，所以探测回复证明服务端已经处理完全部语音，对端收到回复后立即关闭。由于 40 ms 播放延迟，对端关闭时大部分帧还在缓冲里，只能靠尾部排空播放。driver 要求 `voice_frames_received=20 voice_frames_played=20 voice_frames_concealed=0 voice_frames_dropped=2`、`voice_peak >= 4000`（实测 9334），并且非 network trace 仍与离线运行一致。
- 先 RED（统计里没有新字段）后 GREEN。第一版测试按 10 ms 间隔发送且没有屏障，只统计到 1 帧丢弃，因为对端关闭时服务端还没读到最后一条消息。之后加了时钟探测屏障，并改为突发发送。
- `test_core_app_net_transport` 的统计行断言加上五个新字段（全部为 0）。
- 变异：不注册处理函数、去掉尾部排空、不更新峰值，三者都让 `test_core_app_network_voice` 失败。

仍缺：混音或播放对端语音、对端之间转发、按对端静音、漂移补偿、语音专用限速（目前只有会话层通用限速）、采集设备恢复、Opus。

## 补充（2026-11-18）：语音采集设备自动恢复

设计与计划见 `docs/superpowers/specs/2026-11-18-core-app-voice-recovery-design.md`、`docs/superpowers/plans/2026-11-18-core-app-voice-recovery.md`。前几节「仍缺」里的“设备恢复”由此交付（只覆盖采集设备）。

- **组件**：`CoreAppVoiceConfig.reopen_interval_ms` / `max_reopen_failures`。`max_reopen_failures = 0` 时行为不变。否则 `core_app_voice_pump` 发现采集丢失时，每次调用最多尝试一次 `audio_capture_reopen(capture, NULL)`（重开默认输入），两次尝试至少间隔 `reopen_interval_ms`（单调时钟）。成功：`capture_recoveries++`，连续失败计数清零，丢弃丢失期间渲染的播放参考（没有对应的采集，留着会让回声消除错位），重置 voice processor，同一次调用继续处理。失败：`capture_reopen_failures++`，未到上限时 pump 返回 OK 且不出包；连续失败达到上限后返回 UNAVAILABLE，worker 以该错误退出（与原行为一致）。
- **线程**：`audio_capture_reopen` 是 owner 线程调用。threaded 模式只有 worker 调 pump，所以由 worker 重开；manual 模式由泵线程重开。设备回调仍只写环形缓冲和 lost 标志。
- **core_app**：device 模式配置 100 ms 间隔、50 次（约 5 s）。fake 模式不启用（其采集不会丢失）。voice `result=stopped` 行末尾追加 `capture_recoveries=N capture_reopen_failures=M`；`test_core_app_voice_lane.cmake` 要求 fake 模式两者为 0，`test_core_app_voice_device.cmake` 接受任意值。设备 lane 只有在恢复用尽后才以 `reason=worker` 失败。
- **测试钩子**：`AUDIO_CAPTURE_EVENT_REOPEN_REFUSED`（FAKE/NULL 后端）让下一次 reopen 返回 FAILED 且保持丢失状态，每个事件只拒绝一次；DEFAULT 后端返回 REJECTED。

验证：

- `test_audio_capture` 新增 `a_refused_reopen_keeps_the_device_lost_once_per_event`（先 RED：枚举未定义）：FAKE 两次拒绝后第三次成功；拒绝事件本身不算丢失也不算 reroute；NULL 设备拒绝一次后重开并恢复实时采集。
- `test_core_app_voice` 新增五项（先 RED：配置与统计字段不存在）：丢失期间渲染 3 包参考后恢复，积压降到一包以下且序号连续；两次拒绝后第三次恢复、恢复后计数清零（再拒绝三次才 UNAVAILABLE，累计 failures=5）；10 s 间隔内不重试；worker 在运行中恢复且 worker error 保持 OK。原有 `worker_error_and_capture_backend_are_visible_while_running`（未启用恢复）仍得到 UNAVAILABLE。
- 新增 `a_reopened_capture_processes_like_a_fresh_pipeline`：重开后第一包与新建 aligner + processor 处理同一输入逐样本一致；去掉 processor 重置或去掉旧采集帧丢弃都会失败。
- 变异：不调用 reopen（3 项失败）、恢复后不清零（1 项）、不丢弃积压（1 项）。

仍缺：按名称切换到其他输入设备、播放参考设备恢复、漂移补偿、真实声学验证、Opus。

## 补充（2026-11-18）：播放设备自动恢复

设计与计划见 `docs/superpowers/specs/2026-11-18-core-app-playback-recovery-design.md`、`docs/superpowers/plans/2026-11-18-core-app-playback-recovery.md`。上一节「仍缺」里的“播放参考设备恢复”由此交付。

- **AudioSystem**：新增 `audio_system_lost`、`audio_system_reopen`、`audio_system_simulate_event`（`AUDIO_SYSTEM_EVENT_DEVICE_LOST`、`AUDIO_SYSTEM_EVENT_REOPEN_REFUSED`，仅 FAKE/NULL）。模拟丢失事件，或真实设备持续处于非 started 状态至少 250 ms（`AUDIO_DEVICE_LOSS_GRACE_US`，用于容忍 PulseAudio 挂起、WASAPI 重路由等后端自行停启），才算丢失；不再依赖 stop 通知。重开在同一块内存里关闭旧设备、以相同声道数和采样率打开默认输出并启动；后端已自行重启的设备不动、不计恢复。声源、总线、听者和播放参考环都在 node graph 里，不受影响。`audio_system_recoveries` 返回真正替换设备的次数。
- **上下文归属**：`audio_system_create_ex` 现在为所有设备后端自建并持有 context（以前只有 NULL 后端这样做）。默认后端原来由设备持有 context，而 engine 和 resource manager 一直引用该 context 的 log，重开时会被一起释放。创建时按 `ma_get_enabled_backends` 顺序逐个尝试后端（与 miniaudio 自身回退一致），iOS 上 context 使用 playback session category。
- **core_app**：device 模式 start 时设为 100 ms × 50 次。同步 drain 在处理命令前检查一次；有 owner 线程时，owner 在应用每条命令前检查。丢失期间命令照常送到系统，设备恢复后，期间启动的声源会继续播放。连续拒绝达到上限后 drain（或 owner 错误）为 `BREAK_RUNTIME_FAILED`，与其他设备错误一样让当帧失败。`max_reopen_failures = 0` 时第一次丢失就失败。
- **trace**：device 模式 `result=stopped` 行在 `owner_thread` 之后追加 `device_recoveries=N device_reopen_failures=M`。`test_core_app_audio_device.cmake` 要求这两个字段。
- **语音通道**：参考环属于系统，重开不会释放它，但重开期间参考帧中断。voice pump 每次先比较 `audio_system_recoveries`，变化时丢弃超出参考积压的最旧采集帧并 reset processor，避免回声消除把新采集与旧参考配对。`CoreAppVoiceStats.playback_recoveries` 计数，voice `result=stopped` 行在 `capture_reopen_failures` 之后追加 `playback_recoveries=N`（fake 合同要求 0）。
- **阻塞代价**：每次重开尝试会阻塞 owner 线程，时长等于后端打开设备的耗时；100 ms × 50 次约 5 s 只是下限，期间队列满时生产方收到 OVERLOAD。

验证：

- `test_audio` 共 36 项，新增七项（先 RED：API 未定义）：NULL 后端丢失后重开，参考环重新收到帧；NULL 设备停止超过宽限期后判定丢失并重开；后端自行重启的设备不判丢失、不重开；重开失败关闭的设备不报告名称；FAKE 两次拒绝后第三次成功；参数校验；真实默认输出重开后继续渲染（无后端主机跳过）。
- `test_core_app_voice` 共 13 项，新增 `a_playback_reopen_drops_capture_that_has_no_reference`。
- `test_core_app_runtime` 新增四项（先 RED：字段不存在）：同步 drain 恢复；两次拒绝后恢复、恢复后计数清零，再拒绝三次第三次 drain 返回 FAILED；10 s 间隔内不重试；owner 线程恢复且所有设备调用仍在 owner 上。原有四条 stopped 行断言追加两个字段。
- 变异：不调用 reopen（3 项失败）、恢复后不清零（1 项）、忽略间隔（1 项）；pump 不跟随播放重开（`test_core_app_voice` 失败）；reopen 不跳过已启动设备（`a_device_restarted_by_the_backend_is_not_lost_or_reopened` 失败）。
- `build-core-app-net` 全量 446/446；ASan+UBSan 与 TSan 树中 9 项音频/语音测试全部通过；真实 PulseAudio 合同输出 `device_recoveries=0 device_reopen_failures=0`。

仍缺：按名称切换输出或输入设备、漂移补偿、真实声学验证、对端语音混音与转发、Opus。


## 补充（2026-11-18）：按名称选择音频设备

设计与计划见 `docs/superpowers/specs/2026-11-18-named-audio-devices-design.md`、`docs/superpowers/plans/2026-11-18-named-audio-devices.md`。上一节「仍缺」里的“按名称切换输出或输入设备”由此交付。

- **AudioSystem**：`audio_system_list_devices(backend, out, capacity)` 与采集列表同一约定（NULL 后端为 "NULL Playback Device"，FAKE 为 0）。`audio_system_create_named` 空串等同 NULL；FAKE 带名称、名称不存在为 REJECTED，打开失败为 FAILED，`*out` 只在成功时写入。`audio_system_switch_device` 先分配并初始化新设备（停止状态），失败或模拟拒绝时释放新设备、旧设备继续播放并返回 FAILED；成功后关闭旧设备、替换、启动并计一次恢复。名称 ≥ 128 字节为 REJECTED。`audio_system_reopen` 打开已选名称，名称消失时打开默认并保留选择。
- **语音**：`CoreAppVoiceConfig.capture_device_name` 在 create 时复制。采集恢复时先重开该名称；返回 REJECTED（设备已移除）时同一次尝试改开默认输入，不计拒绝。
- **core_app**：`core_app_audio_start_device_named`，原有 start 函数传 NULL。`CoreAppConfig.audio_device_name`、`voice_capture_device_name`；CLI `--audio-device NAME`（需 `--audio=device`）、`--voice-capture-device NAME`（需 `--voice=device`，与 `--voice-null-capture` 冲突）。未知名称写 `COREAPPTRACE version=1 event=audio mode=device result=rejected reason=device_name`（或 `event=voice ...`），返回 REJECTED，即使没有 `--require-device` 也不降级为 null，最终 exit 2（不是 77）。
- **合同**：`test_core_app_named_device.cmake` 在任何主机上检查未知播放名称（两种 require 组合）exit 2 与 rejected 行、两个 CLI 依赖错误；有播放设备时再检查未知采集名称，并从默认 ready 行解析设备名、按名称重开，要求 ready 行为同一设备；无设备时报告跳过。

验证：`test_audio` 47 项（含名称长度一致拒绝、切换启动失败恢复旧设备、旧设备也启动失败时由 reopen 修复、无 context 的 reopen、按选择重开）、`test_core_app_voice` 14 项、`test_core_app_runtime` 55 项，新增项均先 RED。变异判红（见 spec Result）。本机 PulseAudio "内置音频 模拟立体声" 按名称重开成功。

补充：
- `audio_system_switch_device` 的启动失败不再留下未播放的设备：关闭新设备、还原选择，在同一块内存重开旧设备（名称或默认）后返回 FAILED，旧输出继续播放，不计恢复。旧设备也打不开或启动不了时，设备块仍留在 engine 上（清零或已打开未启动），之后的 `audio_system_reopen` 能修复，`engine->pDevice` 不会变成 NULL。
- `create_named` 与 `switch_device` 对 ≥128 字节的名称给出同样的 REJECTED，不再静默截断。
- `audio_reopen_device` 在 `context_initialized` 为假时不查名称，直接开默认设备。
- rejected trace 行写入失败时返回 FAILED（与 ready 行一致），不再 exit 2 却没有原因行。

仍缺：运行中通过命令或 UI 切换设备、漂移补偿、对端语音混音与转发、按对端静音、Opus、真实声学验证。

## 补充（2026-11-19）：服务端语音转发

- **协议**：`0x4007` core_app voice relay，服务端发往对端，v1..1，`AUTHENTICATED`，`IDEMPOTENT`，上限 `BREAK_NET_CORE_VOICE_RELAY_MAX_PAYLOAD` = 992 B。小端布局：`[0]` u32 magic `0x594C5256`（"VRLY"），`[4]` u32 保留 0，`[8]` u64 来源会话号（非零，即来源对端在 welcome 中收到的号），`[16]` 来源发来的原样帧（1..976 B，一帧 BRV1 或 BRV2）。`core_app_voice_relay_decode` 只检查长度、magic、保留字段和来源号，返回指向载荷内的帧指针，不解析帧；失败时不写输出。transport 用 `#error` / `_Static_assert` 绑定 id、总上限和帧上限与注册表一致。单独用新 id 而不复用 `0x4006`，因为不同来源的序号互相独立，客户端需要按来源分开抖动缓冲。
- **服务端**：`--voice-relay`（`CoreAppNetTransportConfig.voice_relay`）默认关闭，属于网络选项，没有 `--network` 时报 "network options require --network"。`net_on_voice` 在 push/pump 前后读取接收器 stats，只有 `accepted` 增加时才把帧复制进 32 项转发环；来源号取 `break_session_manager_session_id`，因为语音可能与 AUTH 同批应用，此时槽位自己的 session id 还没记录。处理函数本身不发送；`net_send_pending` 在事件队列为空时，于 welcome 之后、时钟回复之前，把每帧编码一次，发给每个 `net_slot_sendable` 且会话号不等于来源的槽位。每次成功发给一个接收方计一次 `voice_frames_relayed`（3 个对端时 20 帧计 40），overload / closed 计入已有计数；环满、编码失败或销毁时仍在环中的帧计 `voice_relay_dropped`。服务端自身抖动缓冲判为 overload（64 槽已满）或 stale（播放开始后才到）的合法帧不转发，尽管接收方有自己的缓冲；排队时尚未 welcome 的对端被 welcome 后仍会收到环中最多 32 帧旧帧。服务端不为 `0x4007` 注册处理函数：对端发来的 `0x4007` 记为 `handler_failed`，连接保持。
- **确定性**：转发只改 transport 状态，非网络 trace 与离线运行一致；编解码是纯字节打包，离线构建不引入语音编解码或 crypto（已有 nm 检查）。
- **合同**：`test_core_app_network.cmake` 新增 MODE=voice_relay（服务端加 `--voice-relay`）和 MODE=voice_relay_off。对端 A、B 认证；A 发 20 帧音调、1 帧重复、1 帧错误采样率，再用时钟探测作屏障；B 发一条 `0x4007` 给服务端后用时钟探测作屏障，途中统计转发消息并用真实接收器解码。开启时要求 B 收到 `received=20 foreign=0 gaps=0 malformed=0 played=20`、peak ≥ 4000，A 收到 0 条，`voice_frames_relayed=20`；关闭时 B 收到 0 条，`voice_frames_relayed=0`。两种模式都要求 `authenticated=2`、`voice_frames_received=20`、`voice_frames_dropped=2`、`voice_relay_dropped=0`、`session_handler_failed ≥ 1`，以及非网络 trace 与离线一致。

验证：全量 449/449；开启网络传输的 ASan+UBSan 树（`build-voice-relay-asan`）中网络相关 11 项通过。变异（不排除来源、不受开关控制、不看 accepted 计数）分别使 voice_relay、voice_relay_off、voice_relay 判红。

仍缺：对端语音混音、按对端静音、语音专用限速、漂移补偿、运行中通过命令切换设备、Opus、真实声学验证。

## 补充（2026-11-19）：按用户屏蔽语音

- **协议**：`0x4008` core_app voice mute，对端发往服务端，v1..1，`AUTHENTICATED`，`IDEMPOTENT`，恰好 `BREAK_NET_CORE_VOICE_MUTE_PAYLOAD` = 16 B。小端布局：`[0]` u32 magic `0x54554D56`（"VMUT"），`[4]` u32 flags（bit 0 = 屏蔽，0 = 取消屏蔽，其余位必须为 0），`[8]` u64 目标会话号（非零，与转发头里的来源号相同）。decode 检查长度、magic、未知 flag 位和零目标，失败时不写输出。transport 用 `#error` / `_Static_assert` 绑定 id 和大小。
- **服务端**：`net_on_voice_mute` 在 CoreAppThread 上运行。槽位不存在或正在关闭时返回 false（会话层计 `handler_failed`）；载荷过短、magic 错误、含未知 flag 位或目标为零时计 `voice_mute_rejected`，连接保持；超过 16 字节的载荷在会话层的 payload 上限检查处就关闭连接，到不了处理函数。每个解码成功的请求计 `voice_mute_requests`。每个槽位最多保存 `CORE_APP_NET_VOICE_MUTE_CAPACITY` = 16 个来源号：屏蔽时不存在才加入，取消屏蔽时移除，两者都幂等；列表已满时再屏蔽新来源计 `voice_mute_rejected`。会话号不复用，已离开的用户的号留在列表里无害。槽位释放（连接关闭或传输错误）和复用时清空列表，新连接不会继承屏蔽。`net_send_voice_relay` 对列表中含该帧来源的接收方跳过发送并计 `voice_frames_muted`（每个被跳过的接收方计一次）；屏蔽在发送时检查，因此也作用于转发环中已排队的帧。未开 `--voice-relay` 时屏蔽请求照常处理，只改计数。
- **合同**：`test_core_app_network.cmake` MODE=voice_mute（服务端加 `--voice-relay`）。B 发一条 flags=3 的畸形请求，再屏蔽 A 两次，用时钟探测作屏障；A 发第一组（序号 0..19 加 1 帧重复、1 帧错误采样率）并作屏障，B 的屏障途中不得收到转发；B 取消屏蔽一次（重复屏蔽没有存两份），再屏蔽 17 个不存在的会话号（第 17 个因列表已满被拒），然后作屏障；A 发第二组（序号 20..39）并作屏障，B 必须收到 20 条、来源为 A、从 20 开始连续、全部解码、peak ≥ 4000。服务端要求 `voice_frames_received=40`、`voice_frames_dropped=4`、`voice_frames_relayed=20`、`voice_frames_muted=20`、`voice_mute_requests=20`、`voice_mute_rejected=2`、`voice_relay_dropped=0`，非网络 trace 与离线一致。

验证：全量 450/450；`build-voice-relay-asan`（ASan+UBSan，网络开启）相关 12 项通过。变异（转发忽略屏蔽、取消屏蔽不移除、解码不查未知 flag 位）都使 voice_mute 判红。

仍缺：对端语音混音、语音专用限速、漂移补偿、运行中通过命令切换设备、Opus、真实声学验证。

## 补充（2026-11-19）：语音限速

- **限额**：`CORE_APP_NET_VOICE_RATE_PER_SEC` = 120 帧/秒（一路 10 ms 语音 100 帧/秒，加 20% 抖动余量），`CORE_APP_NET_VOICE_RATE_BURST` = 64 帧（与抖动缓冲容量相同）。字节桶为每秒 120 × 976 B、突发 64 × 976 B，任何合法帧都不会先触发字节限制。时钟用 transport 的 `time_microseconds() / 1000`，与抖动缓冲一致。
- **服务端**：每个槽位一个 `BreakMsgRate`（`src/network/break_msg_rate.h`）和就绪标志。`net_on_voice` 在槽位检查与空载荷检查之后、接收器 push 之前初始化（第一条语音时）并检查限速；超限时计 `voice_frames_rate_limited` 并返回 true，帧不进入接收器，因此不计入 received、dropped，也不会被转发。`net_voice_release` 复位就绪标志，连接关闭或复用后桶重新装满。会话层的 `break_session_manager_set_message_rate` 保持关闭，因为它会同时限制快照、物理和时钟消息，而这些消息的速率不同。`network_stats` 追加 `voice_frames_rate_limited`。突发上限 64 帧大于 32 项的转发环：一次 pump 内集中到达的 64 帧最多转发 32 帧，其余计 `voice_relay_dropped`；按 100 帧/秒正常到达的语音流不会这样集中。
- **合同**：`test_core_app_network.cmake` MODE=voice_flood（服务端加 `--voice-relay`）。A 以 TLS 能达到的最快速度连续发 200 帧，然后 A 和 B 各用时钟探测作屏障。要求 `voice_frames_rate_limited ≥ 1`、`voice_frames_received ≥ 64`、received + rate_limited ≤ 200 且 received + dropped + rate_limited ≥ 200、`voice_frames_relayed ≥ 1` 且 relayed + relay_dropped ≤ received，B 收到的转发数恰好等于 `voice_frames_relayed`，A 收不到自己的帧，非网络 trace 与离线一致。voice、voice_relay、voice_relay_off、voice_mute 合同要求 `voice_frames_rate_limited=0`。

验证：本机一次运行为 received=64、rate_limited=136、relayed=64，B 收到 64 条。全量 451/451；`build-voice-relay-asan` 相关 13 项通过。变异（不检查限速、每条消息都重置限速器）都使 voice_flood 判红。

仍缺：对端语音混音、漂移补偿、运行中通过命令切换设备、Opus、真实声学验证。

## 补充（2026-11-19）：网络合同的验证范围

`test_core_app_network_*`（loopback、late_auth、voice、voice_relay、voice_relay_off、voice_mute、voice_flood、start_failure）只在 `_core_app_net_transport AND NOT WIN32` 时注册（`engine/CMakeLists.txt`），而 `CORE_APP_ENABLE_NETWORK` 默认关闭，`.github/workflows` 中没有任何 lane 打开它或 `BREAK_ENABLE_SNOWFLAKE`。所以远程 CI 的绿灯不覆盖这些网络合同，它们只在本机开启网络的构建树（`build-core-app-net`，以及 ASan+UBSan 的 `build-voice-relay-asan`）中运行。增加 CI lane 需要能拉取固定提交的 Snowflake 源码，而 `konyka/snowflake` 是私有仓库：没有凭据时匿名克隆和 API 都被拒绝。需要仓库所有者添加只读 deploy key 或 token 作为 Actions secret，之后才能加一个 Linux lane（`-DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON -DBREAK_ENABLE_CRYPTO=ON -DSNOWFLAKE_SOURCE_DIR=...`，运行 `ctest -L network`）。

## 补充（2026-11-19）：运行中切换播放设备

- **scenario 文法**：`<tick> audio-device <name>` 与 `<tick> audio-device`。名称取命令后一个空格之后的整行，因此可以含空格（如 "NULL Playback Device"）；长度 1..`CORE_APP_SCENARIO_DEVICE_NAME_MAX`（127）字节，不能以空格开头或结尾，不能含 0x00–0x1F 或 0x7F，否则整个 scenario 无效。没有名称表示切回默认设备。新事件类型 `CORE_APP_SCENARIO_AUDIO_DEVICE`，名称存入 `event.path`。`app_scenario_supported` 接受它。
- **音频层**：`core_app_audio_request_device(audio, name)` 排入 `CORE_APP_AUDIO_SWITCH_DEVICE` 命令（`CoreAppAudioCommand.device_name`，容量 128）。只有 device 模式且系统已打开时接受；record / null 模式和 ≥128 字节的名称返回 REJECTED，队列满返回 OVERLOAD，停止接收后返回 CLOSED，这些情况都不入队。命令不带 generation，不经过 slot 检查。owner 线程（或没有 owner 时调用 drain 的线程）调用 `audio_system_switch_device`：OK 计 `device_switches` 并更新记录的设备名，写 `event=audio_device result=switched device=<name>|default`；REJECTED 计 `device_switch_rejected`，写 `result=rejected reason=device_name`；其余结果计 `device_switch_failures`，写 `result=failed`。只有 trace 写入失败才让 drain 失败；切换失败后若没有设备在播放，由已有的播放设备自动恢复处理。切换调用计入 `device_calls_on_owner` / `device_calls_off_owner`。
- **世界音量**：`core_app_audio_set_world_volume(audio, v)` 排入 `CORE_APP_AUDIO_WORLD_VOLUME`（`CoreAppAudioCommand.volume`，取值 [0, 1]，越界返回 INVALID，队列满 OVERLOAD，停止接收后 CLOSED）。命令不带 generation，不经过 slot 检查。device 模式下设置主总线增益，record 模式写 `event=audio kind=world_volume sequence=N volume=V`。过场的世界声音标志用它静音与恢复，见 `docs/design/movie_sequence.md`。
- **过场轨道事件**：序列中的事件节点触发轨道事件时写 `event=movie_track_event`（`docs/design/movie_sequence.md` 第二十七步）。
- **过场控制台变量**：`CoreAppConfig.cvars`（`main.c` 传入控制台变量表）给出时，序列中的 CVar 节点设置这些变量，每次写 `event=movie_cvar`（`docs/design/movie_sequence.md` 第二十六步）。
- **序列库**：`--movie` 接受 `<SequenceData>` 序列库或单个 `<Sequence>`，播放库中第一个序列，导演的 Sequence 轨道播放其它序列（`docs/design/movie_sequence.md` 第二十五步）。
- **过场相机**：带 `--movie` 时，渲染用的相机由 `core_app_movie_camera` 经参考视图系统给出（跟随视图与序列相机视图之间的切换与混合），每个关卡 tick 写 `event=view`；scenario 的 `movie-play` 可带 `BlendPosSpeed BlendRotSpeed PerformBlendOut` 三个参数，见 `docs/design/movie_sequence.md` 第十五步。
- **core_app**：scenario 事件调用该请求；请求被拒时写 `event=audio_device result=rejected tick=N reason=mode|overload|closed` 并继续运行。
- **trace**：device 模式 `result=stopped` 行在 `device_reopen_failures` 之后追加 `device_switches=N device_switch_rejected=M device_switch_failures=K`。
- **合同**：`test_core_app_named_device.cmake` 在任何主机上检查 record 模式下 `audio-device no such speaker` 被拒（`reason=mode`）且 exit 0；有播放设备时运行切到默认设备名称、切到未知名称、切回默认的 scenario，要求三行按顺序出现、stopped 行为 `device_switches=2 device_switch_rejected=1 device_switch_failures=0`、exit 0。

- **评审后的修改**：switched 行里名称中的空白（空格、制表符、换行）替换成 `_`，让 trace 仍按空格切分；合同比较前对 ready 行的名称做同样替换。切换成功后把 `consecutive_reopen_failures` 清零，避免旧的重开失败计数影响新设备。请求参数无效（NULL audio 等）时 core_app 写 `reason=invalid`。`fuzz_core_app_scenario` 的替换表加入 6 条 audio-device 变体（带空格名称、无名称、首尾空格、控制字符、超长名称）。
- **已知限制**：ready 行的 `device=<name>` 仍原样输出，名称含空格时按空格切分会截断。这是按名称选择设备时就有的格式，named_device 合同依赖原样名称，本切片不改。

验证：`test_core_app_runtime` 59 项、`test_core_app_named_device`（本机 PulseAudio 运行中切换成功）；全量 451/451；ASan+UBSan 与 TSan 树相关 10 项通过。变异（未知名称当作切换、record 模式接受、切换不在 owner 线程）都判红。

仍缺：运行中切换采集设备、UI 或控制台入口、对端语音混音、漂移补偿、Opus、真实声学验证。

## 补充（2026-11-19）：运行中切换采集设备

- **scenario 文法**：`<tick> voice-capture-device <name>` 与 `<tick> voice-capture-device`，名称规则与 `audio-device` 相同（命令后一个空格之后的整行，1..127 字节，首尾不能是空格，不能含 0x00–0x1F 或 0x7F）。没有名称表示切回默认输入。新事件类型 `CORE_APP_SCENARIO_VOICE_CAPTURE_DEVICE`，名称存入 `event.path`。
- **语音层**：`core_app_voice_request_capture_device(voice, name)` 把名称写入单槽请求（名称缓冲 + `atomic_bool switch_pending`）。NULL voice 返回 INVALID；未启动或名称 ≥128 字节返回 REJECTED；上一个请求还没处理返回 OVERLOAD。只允许一个请求线程。`core_app_voice_pump` 在丢失检查之前处理请求，调用 `audio_capture_reopen(capture, name)`，不退回默认设备：OK 时更新保存的设备名（之后的丢失恢复重开这个名称），丢弃过期的采集和参考帧，重置处理器，清零连续重开失败计数，计 `capture_switches`；REJECTED 计 `capture_switch_rejected`，旧设备继续采集；其他结果计 `capture_switch_failures`，若因此丢失采集，由已有的恢复逻辑重开原名称。计数更新之后才以 release 顺序释放槽位。`CoreAppVoiceStats` 增加这三个计数。
- **core_app**：scenario 事件调用该请求。没有 voice lane 时写 `event=voice_capture_device result=rejected tick=N reason=mode`；名称过长 `reason=name`，有未出结果的请求或 OVERLOAD 时 `reason=overload`，参数无效 `reason=invalid`。被接受的请求在 `app_voice_tick` 泵之后（以及 join 时）检查三个计数，变化时写 `result=switched device=<name>|default`、`result=rejected reason=device_name` 或 `result=failed`，名称中的空白替换为 `_`。fake 模式在同一 tick 内泵，trace 确定；device 模式在 worker 处理后的下一个 tick 出现。
- **trace**：voice `result=stopped` 行在 `playback_recoveries` 之后追加 `capture_switches=N capture_switch_rejected=M capture_switch_failures=K`。
- **合同**：`test_core_app_voice_lane.cmake` 在 fake 模式下切到默认（switched）再切到未知名称（rejected），两行按顺序出现，stopped 行为 1/1/0，帧没有丢失，两次运行逐字节相同；不带 `--voice` 时两次请求都写 `reason=mode`。`test_core_app_voice_device.cmake` 在真实设备上先请求未知名称再切回默认，两行按顺序出现，stopped 行为 1/1/0，produced 等于 consumed。

- **评审后的修改**：被接受但在停止前没有被泵处理的请求（fake 模式下与 `quit` 同一 tick，或 device 模式下 worker 被 join 前没来得及处理），在 join 时写 `event=voice_capture_device result=failed reason=stopped`，因此每个被接受的请求恰好有一行结果；`test_core_app_voice_lane.cmake` 增加该场景。`core_app_voice.c` 用 `_Static_assert` 固定请求名缓冲与保存名缓冲大小相同。
- **已知限制**：结果行不带 `tick=`；`reason=name` 与 `reason=invalid` 是防御分支，scenario 解析已限制名称长度，正常运行到不了。真实设备合同两次请求相隔约 2900 个固定步 tick，如果一次真实重开慢于这段时间，第二个请求会被记为 `reason=overload` 而让合同失败；本机运行没有出现。

验证：`test_core_app_voice` 16 项（新增 2 项），`test_core_app_runtime` 60 项（新增 1 项），本机真实设备切换通过。变异（未知名称退回默认、待处理请求被覆盖、槽位不释放）都判红。

仍缺：UI 或控制台入口、对端语音混音、漂移补偿、Opus、真实声学验证。

## 补充（2026-11-19）：对端语音混音

- **组件**：`src/network/break_voice_mixer.h/.c`，编入 `break_online`。`BreakVoiceMixerConfig` 包含所有来源共用的 `stream`（`BreakVoiceStreamConfig`）、`max_sources`（1..16）和 `idle_timeout_ms`（0 表示从不淘汰）。create 用一个临时接收器校验流格式，并分配来源表；每个来源的接收器在其第一帧时创建。只允许创建线程调用（其他线程 REJECTED）。
- **push**：`break_voice_mixer_push(mixer, source, bytes, size, now_ms)`，source 为非零会话号（与 `0x4007` 转发头中的来源一致）。新来源占用空位；没有空位时淘汰空闲时间至少为超时且空闲最久的来源（计 `sources_evicted`），否则返回 OVERLOAD 并计 `sources_refused`。帧交给该来源的接收器 push + pump；畸形帧返回 OK，由接收器计 `invalid`。
- **pop**：`break_voice_mixer_pop` 从每个来源最多取一帧到期的播放帧，按插入顺序以 i32 累加，饱和到 i16 并计 `clipped_samples`。没有来源出帧时 `ready=false`；`sequence` 是混音器自己的帧计数；只有所有参与的帧都是补偿帧时 `concealed=true`。
- **stats**：`sources`、`sources_created`、`sources_evicted`、`sources_refused`、`mixed_frames`、`clipped_samples`，以及当前来源接收器的 `accepted`/`played`/`concealed`/`invalid` 之和（被淘汰来源的计数随其接收器一起丢弃）。
- **测试**：`test_break_voice_mixer` 6 项：两路精确相加；饱和与计数；仅全部补偿时标记 concealed；参数、配置与线程校验；来源上限、空闲淘汰与超时 0 不淘汰；一路畸形帧不影响其他来源。变异（不饱和、淘汰忽略超时、任一补偿就标记 concealed）都判红。

- **评审后的修改**（独立评审结论 Ready，无 Critical）：被移除来源的接收器计数在移除时累加进混音器，`accepted`/`played`/`concealed`/`invalid` 改为统计全部来源、不再随淘汰减少；超过 `BREAK_VOICE_MAX_DATAGRAM_SIZE` 的帧在占用来源表之前返回 INVALID；destroy 在 owner 线程以外调用时什么都不做（与接收器一致，不再泄漏接收器）；内部函数改名为 `mixer_find_or_add`。头文件补充说明：`idle_timeout_ms` 应大于 `stream.jitter_delay_ms`，pop 每个帧周期调用一次，畸形帧仍会为新来源占用一个位置。新增 5 项测试（共 11 项）：淘汰空闲最久的来源、淘汰后计数保留、超长帧不占位置、stats 与 destroy 的线程校验、16 路同时混音。四个变异（移除时不累加、不检查长度、destroy 不检查线程、淘汰第一个空闲来源）都判红。

仍缺：core_app 没有客户端模式，混音器尚未接入应用；每来源增益；漂移补偿；Opus；真实声学验证。

## 补充（2026-11-19）：语音漂移补偿

- **配置**：`CoreAppVoiceConfig` 新增 `drift_enabled`、`drift`（`AudioDriftCompensatorConfig`）和 `drift_observe_packets`（1..1000）。启用时，补偿器拒绝的配置或超出范围的观测周期让 create 返回 INVALID。关闭时泵的行为与之前逐字节相同。core_app 在 `app_voice_config` 中启用：窗口 32，`min_samples` 32，最大修正 300 ppm，增益 0.5，每 10 个包观测一次。
- **泵**：启用时，原始播放参考经补偿器重采样后进入一个 4096 帧的 FIFO，对齐器每次取最旧的 480 帧。FIFO 不足 480 帧时从参考环读一个包补充。只要采集够 480 帧，并且 FIFO 够 480 帧或参考环能读出 480 帧，包就可以处理。
- **测量**：每个包之后，如果对齐器的更新次数增加且处于锁定状态，并且距上次观测已满 `drift_observe_packets` 个包，就调用 `audio_drift_compensator_observe`，传入累计采集帧数、对齐器延迟和 `audio_voice_aligner_correlation`。每累计 `min_samples` 个被接受的测量调用一次 update。成功更新后跳过下一次测量，因为它的窗口里还有旧比率重采样的样本。
- **重置**：采集恢复、运行中切换采集设备和播放设备重开都会把比率归 1，并清空 FIFO 与测量。新设备有自己的时钟。修正次数保留。
- **统计与 trace**：`CoreAppVoiceStats` 新增 `drift_corrections` 和 `drift_correction_ppb`（`correction_ppm × 1000` 四舍五入，有符号）。voice `result=stopped` 行在 `capture_switch_failures` 之后追加 `drift_corrections=N drift_ppb=M`。
- **测试**：`test_core_app_voice` 新增 2 项，共 18 项。
  - 第一项让 fake 播放设备每个采集包少渲染 100 ppm 的帧，采集信号是渲染参考在采集时钟上的插值。4000 个包后有修正，`drift_ppb` 与 100000 相差不到 10000；采集恢复后归 0，修正次数不变。
  - 第二项关闭补偿时同样的运行没有修正；增益为 0 或观测周期为 0 时 create 返回 INVALID。
  - `test_audio_voice_aligner` 覆盖新访问器。
  - `test_core_app_voice_lane.cmake` 与 `test_core_app_voice_device.cmake` 匹配新增的 trace 字段。
  - 四个变异都判红：绕过 FIFO 直接对齐原始参考、恢复时不重置、从不调用 update、create 不检查观测周期。

- **评审后的修改**：独立评审给出 Not ready，有一个 Critical 问题。补偿比率大于 1（播放时钟比采集时钟慢）时，一次原始读取只能重采样出 479 帧。原来的就绪检查只要求参考环有 480 帧，于是第二次补充读不到整包，泵返回 FAILED，device 模式下整个运行因此失败。修复后，就绪检查按 `ceil(缺少帧数 × 比率) + 2` 换算成整包数，要求参考环里有这么多帧，不够时等待；补充读取以整包循环进行。上文“FIFO 不足 480 帧时从参考环读一个包补充”一句以此为准。新增 2 项测试，共 20 项：
  - 播放时钟慢 200 ppm 时运行 4000 个包不出错，修正收敛到 -200 ppm 附近；
  - 切换采集设备与播放重开都让比率归 1。

  原有的漂移用例还对比了回声消除效果：补偿时最后四分之一的残余回声能量比不补偿时至少低 6 dB（本机约 10.3 dB）。新增的三个变异都判红：旧的就绪检查、切换时不重置、播放重开时不重置。

- **第二轮评审**：结论 Ready。遗留一个 Important 问题：按整包换算的就绪检查在比率 ≤ 1 时要求 482 帧，向上取整成两个包，补偿开启时每个语音包多等一个包，即 10 ms 延迟。
  - **改法**：就绪检查改为只要参考环有整包、FIFO 又不足一个包，就把参考环中的整包逐个重采样进 FIFO，FIFO 满一个包即就绪。原始帧一旦读出就进入 FIFO，不会丢；读取发生在采集读取之前，参考不足时不会消耗采集包。上文“就绪检查按 `ceil(缺少帧数 × 比率) + 2` 换算”一句以此为准。
  - **新增测试**：每次给一个包的参考和采集就产出一个语音包，与关闭补偿时相同；共 21 项。
  - **单次补充的变异**：只补充一次的写法与循环等价，因为每处理一个包前都会再补充，所以它存活、没有判红。
  - **TSan 超时**：漂移用例在 TSan 下约需 97 秒，`test_core_app_voice` 的 ctest 超时由 60 秒改为 300 秒。

仍缺：Opus、真实声学验证（真实设备上的回声消除深度尚未测量）。


## 补充（2026-11-20）：arm64 core_app 网络单元与离线证据

arm64 lane 新增 `test_core_app_network`（25/25）和 `test_core_app_network_offline`，统一选择达到三十三项。离线 driver 通过可选 `CORE_APP_RUNNER` 启动真实 core_app；原生为空直接执行，交叉使用既有 QEMU emulator。`NETWORK_TRANSPORT=OFF` 时目标 `aarch64-linux-gnu-nm` 的无网络符号扫描和两次确定性 trace 契约均实际通过，没有 skip 77。

选择使用 `test_core_app_network($|_offline)`，只包含单元和 offline，不包含 Snowflake 依赖的 loopback、single-session、late-auth、voice、start-failure 或 net-transport。NM、NET_CLIENT、trace 工具与宿主 CMake 不使用 core_app runner；这些后续传输场景仍需独立 Snowflake 依赖项目。

## 补充（2026-11-23）：语音对齐器模式

- **配置**：`CoreAppVoiceConfig` 新增 `aligner_sinc` 与 `aligner_crossfade_frames`（0..48000）。create 在创建对齐器后依次调用 `audio_voice_aligner_set_sinc` 和 `audio_voice_aligner_set_crossfade_frames`；对齐器拒绝的淡化时长让 create 返回 INVALID，并按创建逆序销毁对齐器与采集。零初始化（`app_voice_config` 与测试均先 `memset`）保持线性、立即切换；命令行开关见下文「语音对齐器模式命令行开关」。泵内不重建对齐器，采集恢复、设备切换与播放重开都不影响这两项设置。
- **与漂移补偿的关系**：漂移观测读取 `audio_voice_aligner_delay`，sinc 模式下该值包含固定 8 帧延迟，常数偏移不影响斜率。两种情况会削弱测量：sinc 下测得延迟小于 8 帧时线延迟被截到 0，报告值停在 8 帧；淡化时长大于 `update_period_frames`（core_app 为 480）时，淡化中到达的更新被跳过但更新计数仍增加，观测会读到未变化的延迟。默认两项都关闭。
- **测试**：`test_core_app_voice` 新增 `aligner_modes_match_an_independent_pipeline`，共 25 项。先确认 48001 帧淡化被拒且 `*out` 不变；再启用 sinc 与 480 帧淡化，驱动 6 个带 20 帧回声的包，逐包与同配置独立对齐器 + 处理器逐样本比较，并断言独立对齐器已锁定且延迟在 20±1 帧。线性/sinc、淡化 0/480 都会改变输出，任一设置未应用即判红。

## 补充（2026-11-23）：语音对齐器模式命令行开关

- **CLI**：`--voice-aligner-sinc` 与 `--voice-aligner-crossfade FRAMES`（1..48000 的十进制整数，也接受 `=` 形式）写入 `CoreAppConfig.voice_aligner_sinc`/`voice_aligner_crossfade_frames`，再由语音通道创建时写入 `CoreAppVoiceConfig`。两者都要求 `--voice=fake|device`；未给 `--voice`、帧数为 0、超过 48000 或含非数字时为 CLI 错误（退出 2，诊断以 `core_app: invalid`/`--voice` 开头）。
- **查询**：`core_app_voice_aligner_sinc`、`core_app_voice_aligner_crossfade_frames` 报告私有对齐器的实际设置，NULL 返回 false/0。
- **trace**：只有给出任一开关时，在 ready 行之后追加 `COREAPPTRACE version=1 event=voice_aligner sinc=0|1 crossfade=N`，数值取自上述查询而不是命令行；不给开关时 trace 逐字节不变。
- **测试**：`test_core_app_voice` 增加查询的 NULL、默认与启用值断言；`test_core_app_voice_lane.cmake` 第 6 部分在 `--voice=fake` 下验证 sinc + 480 帧淡化写出 trace 行且紧跟 ready、仍消费全部包、两次运行逐字节一致，仅 sinc 时 `crossfade=0`，无开关时无该行；新增五个错误组合。

## 补充（2026-11-23）：语音处理链 bypass 命令行开关

- **CLI**：`--voice-bypass LIST`（也接受 `=` 形式）。LIST 为逗号分隔的 `echo`、`noise`、`gate`、`agc`，可重复、顺序无关，映射为 `AUDIO_VOICE_PROCESSOR_STAGE_*` 后写入 `CoreAppConfig.voice_bypass_stages`，语音通道启动时写入 `CoreAppVoiceConfig.processor.bypass_stages`。未知名、空项（`gate,,agc`、`gate,`、`,`）和不带 `--voice=fake|device` 均为 CLI 错误（退出 2）。名称区分大小写；重复给出该开关时以最后一次为准，与 `--voice-aligner-crossfade` 相同。
- **查询**：`audio_voice_processor_bypass_stages` 返回处理链创建时固定的位，`core_app_voice_bypass_stages` 转发它，NULL 返回 0。
- **trace**：给出开关时，在 ready 行与可选的 `event=voice_aligner` 行之后写 `COREAPPTRACE version=1 event=voice_bypass echo=0|1 noise=0|1 gate=0|1 agc=0|1`，数值取自查询；不给开关时 trace 不变。
- **测试**：`test_core_app_voice` 新增 `processor_bypass_matches_an_independent_pipeline`（共 26 项）：非法位让 create 返回 INVALID；bypass echo+noise 时泵出的 4 个包与同配置独立对齐器 + 处理链逐样本一致，且至少一个包与完整链不同。测试配置的噪声门与 AGC 近似直通，因此选 echo 与 noise 才能观察到差异。`test_core_app_voice_lane.cmake` 第 7 部分验证 `gate,agc` 的 trace 行紧跟 ready、与 aligner 开关同时给出时顺序固定且重复名合并、仍消费全部包、两次运行一致，并新增五个错误组合。


## 补充（2026-11-24）：可选 aspect replication 与真实 loopback

- **配置**：`core_app --network ... --aspect-replication` 开启诊断 aspect 复制；该开关默认关闭，单独使用会走既有 `network options require --network` 错误。关闭时不创建 store/AOI/session，也不输出 aspect trace。
- **对象与发送**：transport 持有同 schema 的 authoritative/inbound store，固定 handle 为 `{index=1,generation=1}` 和 `{index=2,generation=1}`，字段为 index、generation、x/y/z、flags。authoritative 保留槽 0；两个对象 always-relevant，AOI scope 按连接维护。welcome 先于 BRFG/BRA1 流量，发送错误保持 OVERLOAD 语义。
- **接收与权威**：0x4009 handler 只重组入队，CoreAppThread 在 tick/shutdown drain 最多 64 包；apply 只写 diagnostic inbound store，不写 simulation/World。连接 open/rollback/close/destroy 都清理 replication、session 和 AOI scope，没有新增线程或锁。
- **trace**：仅开启时写 `event=network_aspect_stats opened=N closed=N applied=N rejected=N drained=N sent_fragments=N queue_depth=N dropped=N duplicates=N pending_bytes=N`；既有 `network_stats` 不变。

`test_core_app_net_client aspect` 与 `test_core_app_network_aspect` 使用真实 TLS/AUTH。客户端先经 BRFG decode、本地重组和 apply 验证两个 handle 的全部值，再反序发 3 个有效片、重复其中 1 片，并反序发 3 个 BRA1 schema-mismatch 片，最后用时钟回复作 drain barrier。CMake 要求服务端 opened=1、closed=1、applied=1、rejected=1、drained=2、sent_fragments≥2、queue_depth=0、dropped=0，并要求非网络 trace 与离线一致。一次运行为 sent_fragments=12；客户端计数的精确值为 valid=3、duplicates=1、mismatch=3。

负对照临时移除 0x4009 handler，case **0/1** 且 applied/rejected/drained=0/0/0；恢复后 **1/1**。所有默认关闭的 network 模式显式禁止 aspect trace，network/offline **12/12**、lifecycle **12/12**。ASan+UBSan（detect_leaks=1）focused **9/9**；TSan 直接目标 **7/7**，正常服务端 + TSan 客户端 loopback **1/1**。core_app 自身在 TSan 下的 target/aspect 两个场景命中既有 Lua `longjmp buf` 环境失败，未计为通过。

仍未完成：**World delta、inbound 到 simulation、level rebaseline、可靠恢复**；本项不预写远端或其他平台结果。


## 补充（2026-11-24）：可选 World replication 的真实 loopback

- **配置与范围**：`core_app --network ... --world-replication` 默认关闭，单独使用仍走 network-option 依赖错误。两个固定 POD 实体只进入 transport 的 authoritative World 表示；每连接 diagnostic World 独立，drain 不写 simulation。默认关闭不创建 World session 状态，也不输出 `network_world_stats`。
- **真实验收**：新增 `test_core_app_net_client world` 和 `test_core_app_network_world`。客户端重建服务端 full/delta target，验证 drain 前不变和 drain 后 snapshot id；首个 ACK 后的 delta 由真实 `hooks.tick` 自动发布。客户端再回传 full、base mismatch delta、恢复 full，服务端以 ACK、NEED_FULL、ACK 应答。一次通过运行的接收计数为 target_matches=2、pre_drain=2、duplicates=2，发送计数为 full=2、delta=1、fragments=36、duplicates=1、need_full=1、recovered=1；服务端 sent_fragments=9，其余统计为 applied=2、need_full=1、rejected=1、full_publishes=1、delta_publishes=1、queue_depth=0、dropped=0。
- **负对照**：临时移除 0x400A 注册后，客户端在首个入站 full 的 ACK 处失败，服务端 applied/need_full/rejected=0/0/0；恢复后重新通过且 transport diff 为空。首次完整用例还暴露了测试把既有故意时钟错误回复计入 World handler 失败的错误断言，修正该测试断言后才形成 GREEN，没有为此修改生产代码。
- **回归与限制**：普通 network/offline **13/13**、lifecycle **12/12**、相关 focused **13/13**；ASan+UBSan/LSan **14/14**。TSan 相关库 **12/12** 与正常服务端 + TSan 客户端 **1/1** 通过；TSan core_app target/离线 record 的既有 Lua longjmp 环境问题仍失败，不声称 TSan 服务端真实 loopback 通过。

仍未完成：**生产 level rebaseline、跨连接共享 live World、Runtime Core 映射、权威 simulation 合并、完整资产链**。本项不预写远端或其他平台验收。


### 最终 HEAD 验证补充（2026-11-24）

代码与测试提交 `13d74092e52b084e8036c9d0324abd99079f584c` 的完整 CTest 实际结果：OpenGL 注册 **477**，**473 执行通过、4 条件 skip、0 失败**（310.06 s）；Vulkan 注册 **479**，**475 执行通过、4 条件 skip、0 失败**（297.11 s）。两项 skip 均为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行通过。World loopback、clean-room 与两个 core_app archive 契约在两套后端均实际通过。后续仅追加验证文档，最终文档 HEAD 的 naming 门禁为 **2/2**；不重跑已完整通过的套件，不预写远端结果。



## 补充（2026-11-25）：World adapter 的生产注册、控制与回滚

- **两个不同 subsystem**：既有 `"network"` 仍负责 transport 的 stop/drain/destroy；新增 `runtime_world_session` 由可选 network hooks 调用 `core_app_net_transport_world_adapter_register` 显式创建并先注册，runtime library 不直接链接 concrete transport。两个 hooks 必须成对提供，半对配置在容量计算和实际 register/query 之前以 INVALID 拒绝；两个 NULL 选择原五子系统，world-off 成对注册后返回空 adapter 同样回退原五项。无 concrete transport 的构建不静默忽略 hooks：半对和任何非 NULL 成对配置均为 INVALID，且不新增链接依赖。world on 的顺序为 adapter→network→voice→audio→render→level，共六项；world off 不创建 adapter/kind/subscription，保留原五项和 trace。
- **首 tick 与控制路径**：首次实际 level 只对原 World Session rebaseline，不替换 session。OPEN/CLOSE 使用保存 key/epoch 经 adapter 对账，本地 ACK/NEED_FULL 保留 delta/target/tick/level 和首轮完整 cid，drain 前无副作用，重试不重复提交。入站 0x400B 仍直接裁剪 history/设置 force_full，不能再发 ACK。
- **真实 loopback**：客户端已改用带当前 level 的 BRWC/v2，仍以 correlation=0 入站；服务端 ACK/NEED_FULL/ACK 使用非零唯一 envelope correlation。测试同时检查 pre-drain 不变、drain 后 target、每个控制恰好一次和离线/联网非 network trace 一致；等待服务端 full/delta 时，任何 WORLD_CONTROL 都作为禁止回复立即失败，不会被 delta 等待循环吞掉。没有放宽服务端 v1/v2 校验。
- **组合关闭**：正常停止先 adapter，后 network/session/reactor，最后 net_bus。pending 或 adapter drain TIMEOUT 阻断 network destroy；`on_destroy` 只在成功销毁后清指针。CREATED/FAILED 回滚先 abandon、close、手动 drain 到 pending=0 并 destroy adapter，再回收 network。

仍未实现 snapshot/lease/BRWD/BRFG Runtime 数据面、自动后续换级、共享 live World、权威 simulation 合并、默认全局公平调度和完整资产链。诊断 World 的恢复不等于 inbound 已合并到生产权威 World；本节不预写远端结果。


## 终审集中修复（2026-11-25）：同 key 代际与延迟拒绝所有权

- **全槽 key 代际所有权**：旧槽仍持有某 key 的 OPEN、CLOSE 或补偿 CLOSE 时，其他槽的同 key
  World admission 保持 pending，不得抢先进入 Runtime queue；旧槽完成关闭并释放后才提交新
  OPEN。保存的 transition key 只在命令完成对账后释放；若 CLOSE 已同步失败、随后断连清理把槽位
  key 清零，已符合“完成对账”条件。OPEN 对账要求非零 epoch
  相对提交前发生变化，不能仅凭 key 当前存在 epoch 就认领别的连接。
- **同 key 跨槽回归**：pending CLOSE→OPEN 与取消 OPEN→同 key OPEN 均检查旧槽
  key/epoch/transition/diagnostic 全部释放、新槽独立 epoch 和 diagnostic World，以及
  opened/closed/open_count。移除全槽门禁后两条用例分别因旧槽未释放和最终 epoch 缺失
  判红，恢复后通过。
- **延迟拒绝完整清理**：OPEN 延迟期间认证和 voice 接收仍可发生；随后拒绝必须复用正常断连
  的 voice→aspect→World→字段释放路径，并额外关闭 session/reactor。voice receiver/rate/
  mute、clock probe、physics baseline/correction 和 session/auth/welcome 均不得留给下一
  槽位使用者。回归强制 epoch 耗尽后检查资源释放、同槽复用和新 receiver 的独立统计；
  移除共享释放后判红，恢复后通过。
- **离线 hooks 合同**：成对校验只读取函数指针，在所有构建生效。离线半对和任何非 NULL
  成对 hooks 均明确 INVALID；两个 NULL 保持五项，离线不新增链接依赖。transport-enabled
  world-off 成对注册返回空 adapter 时同样回退五项，真实 world on 六项不变。


## 补充（2026-11-26）：生产侧 Runtime 发布接线

- **归属**：`--world-replication` 下的 `BreakWorldSnapshotPublication` 由 transport 拥有，与 `world_authoritative`/`world_schemas` 同生命周期。它以 level 0 创建，之后接受任何更高 level 的发布，lease 自带发布时的 level，因此关卡换代不需要重建 publication。创建失败即 `net_world_create` 失败并走既有回滚。
- **前置缺口**：此前的生产 adapter 没有接 publication，`submit_publish_current` 只会返回 REJECTED；生产路径也从未调用它。本切片补上这条接线。
- **tick 顺序**：发布点仍在原 legacy 位置（pump 与 `net_world_tick_drain` 之后，且 reactor 事件队列为空）。每个 world_open 槽先按 `net_slot_sendable()` 同步就绪状态，只有某个就绪槽确实能接新目标（history 为空或 force_full，且没有进行中的 attempt）时才构建快照、publish、提交 notice，再 drain adapter。未认证连接不会收到 World 包，也不会让 World 包先于 welcome 到达。
- **快照 tick**：使用 transport 内单调计数 `max(current_tick, publish_tick + 1)`。核心 tick 在关卡重载时可能从头计数，而 publication 会拒绝同 level 下不递增的 tick；不这样做发布会永久停住。
- **流控**：adapter 新增两个默认关闭的开关。`publish_requires_ready` 让新连接默认不就绪，由 transport 按认证状态开启；未就绪连接不参与 fanout、continuation 与脏计账，attempt 标量保持不动。`publish_waits_for_ack` 在 fanout 时按当时 Session 状态判断——没有进行中的 attempt、history 非空且无 force_full 就记为 held，不再发新目标。这正是 legacy 的停等规则。真实 loopback 对 `opened=1 closed=1 applied=2 need_full=1 rejected=1 full_publishes=1 delta_publishes=1 queue_depth=0 dropped=0` 做相等断言，这些计数在默认 Runtime 路径下与 legacy 相同；`sent_fragments` 只断言下限。
- **依赖**：Session 的 `BreakWorldSessionSenderState` 追加 `force_full`，如实反映内部强制全量标志（NEED_FULL 或 rebaseline 置位，全量发出后清除）。此前该标志不可观测，外部无法区分"history 非空等 ACK"与"必须发全量"。
- **回退位**：`CoreAppNetTransportConfig.world_use_legacy_publish`（默认 false）打开后回到逐槽 `net_world_publish_slot`，不提交 notice。
- **失败计数**：`snapshot_build_failures`（构建失败）、`publish_rejected`（publication 拒绝）与 `notice_overloads`（notice 队列满）计入 transport，经测试视图暴露；`sent_fragments` 在 Runtime 路径上改为整条路径前后的 reactor 出站增量，因为分片是在 adapter drain 中离开 reactor 的；同一次 drain 发出的控制重试也会计入，所以它不是精确的分片数。
- **重开与通知溢出**：重开的连接拿到新的 connection epoch，adapter 在 OPEN 时把就绪位复位为 false，需重新同步才会发送（`world_publication_reopen_starts_unready_with_new_epoch`）。notice 队列满时只计 `notice_overloads`；下一次 tick 仍有就绪连接需要新目标，于是重新构建、发布并提交（`world_publication_notice_overload_recovers_next_tick`）。等待 ACK 的连接本就不需要新 epoch。
- **已知边界**：`world_level_generation` 在首 tick 锁定后不再变化，生产路径没有其他换级入口，所以"换级后 publication 拒绝旧 level"目前不可达；将来接入自动换级时必须同步更新它，否则发布会持续被拒（`publish_rejected` 递增）。
- **关闭顺序**：`net_destroy` 先销毁 adapter，失败即返回，因此 publication 一定保留；publication 在 `net_world_destroy` 中 close+destroy。
- **验证**：`test_core_app_net_transport` 由 36 增至 **44**，覆盖默认关闭、认证门控与 ACK 停等、构建失败计数与恢复、核心 tick 回绕仍单调、legacy 开关、adapter destroy TIMEOUT 后 publication 仍可 acquire、重开后需重新就绪、notice 溢出后下一 tick 恢复。`test_runtime_world_session` 由 52 增至 **56**，`test_world_session_recovery` 由 22 增至 **23**。八项 transport 变异与七项 adapter 变异全部实际判红（其中一个变异等价、一个被编译错误挡住，未计入）。真实进程 `test_core_app_network_world` 与 `test_core_app_network_single_session` 在默认 Runtime 路径下通过。

仍未完成：**权威 simulation 合并、inbound apply 到权威 World、预测/回滚、共享 live World、跨 World 持久身份、AOI 裁剪、自动换级、完整资产链、可靠每 epoch 广播、指标协议与告警**。本项不预写远端或其他平台验收。

更新（2026-11-26）：指标协议与告警已在 `runtime_core` 交付（注册表、六处子系统导出、阈值/持续/边沿告警、历史与窗口增量、严格解码、HTTP 推送与告警投递，见 `docs/design/runtime_metrics.md`）；跨 World 持久身份的映射表已在 `break_ecs_replication` 交付（见 `docs/design/ecs_snapshot_replication_aoi.md`「跨 World 持久身份」），但二者都尚未接入 core_app。其余各项不变。

## 补充（2026-11-27）：可选的客户端预测通道 `--prediction`

- **配置**：`core_app --network ... --prediction` 开启，默认关闭。单独使用会走既有 `network options require --network` 错误，`--help` 列出该选项。关闭时不创建预测会话，也不输出 `network_prediction_stats`。
- **模型**：每个连接对应一个由服务端拥有的物体，状态为 8 字节（i32 位置、i32 速度，小端），输入为 4 字节（i32 加速度）。step 函数 `core_app_prediction_step` 位于 `core_app_network`，客户端和服务端共用，规则见 `core_app_network.h`「Prediction channel」：速度加上加速度后限制在 ±1000，位置按 u32 回绕累加。加速度超出 ±8 时 step 返回 false，服务端在这里拒绝对端不可能合法发送的输入。这个物体不是关卡实体，所以不会改变 simulation trace。
- **服务端接线**（`core_app_net_transport.c`）：
  - 启动时创建 `break_prediction_session` 并挂到会话管理器上，消息为 `0x400c`。
  - 连接打开时，在 aspect 之后、World 之前打开预测槽，物体清零，第一个输入 tick 为 1；关闭、释放、销毁时依次关闭。
  - 收件箱按 tick 顺序把新输入交给 `net_prediction_apply`，由它对该连接的物体执行 step。
  - 每个 tick，对已认证且收到过欢迎消息的连接，只要物体在上次快照后前进过，就发送一个 `0x400d` 快照；发送被拒绝时下一个 tick 重试。
- **安全**：快照里的状态对客户端来说是不可信数据。测试 `prediction_step_clamps_a_hostile_stored_velocity` 发现，存储的速度接近 i32 上限时，加法会发生有符号溢出（UBSan 报告）。现在先把存储的速度限制在范围内再相加。
- **trace**：`network_prediction_stats` 包含 opened、closed、batches、applied、rejected、apply_failed、duplicates、gaps、snapshots_sent。

**测试**：
- `test_core_app_network` 新增 4 例，共 29 例，先以链接失败为 RED：
  - golden 字节。
  - 越界输入不写输出。
  - 速度限制与位置回绕。
  - 恶意存储速度。
- `test_core_app_target_contract` 检查 `--prediction` 需要 `--network`，并出现在 `--help` 中。
- 新增真实 loopback `test_core_app_network_prediction`（MODE=prediction），客户端预测 40 个 tick，每 4 个 tick 发一次批次，批次彼此重叠。在这些批次之前，先发一个无法解码的批次和一个唯一输入越界的批次；结束后整批重发第 8 tick 时的旧批次。驱动脚本检查：
  - opened=1、closed=1、applied=40、rejected=1、apply_failed=1。
  - 至少 1 个重复输入、至少 1 个快照，快照数不超过被接受的批次数。
  - 客户端报告 `inputs=40 matched=snapshots mispredicted=0 last_tick=40`，即每个快照都与客户端自己预测的该 tick 状态逐字节相等。
  - 联网 trace 与离线 trace 相同。

实测为 batches=11、duplicates=28、snapshots_sent=9、matched=9。

**变异**：
- step 函数 17 项，16 项判红。存活的一项只交换两次写出的先后顺序，属于等价变异。
- 传输层：
  - 判红：apply 忽略 step 的结果、第一个输入 tick 改为 2、去掉 tick 驱动的快照发送、关闭计数不增。
  - 存活后补断言判红：去掉「物体未前进则不发送」的检查。现在要求快照数不超过批次数。
  - 等价变异，检查已删除：apply 中检查 `prediction_open`。会话只对 `net_prediction_open` 打开过的连接调用 apply。
  - 等价变异，检查保留：
    - 发送前检查 `net_slot_sendable`：未认证的连接收不到输入，物体不会前进，也就不会触发发送。保留它，是为了让「只向已认证且已欢迎的连接发送」不依赖这条间接推理，这与其他通道的规则一致。
    - `slot < 0` 时返回 false（已加注释）：会话只对已打开的连接调用 apply，这些连接一定有槽。

**验证**：
- 联网构建（`CORE_APP_ENABLE_NETWORK=ON`、Snowflake、crypto）下 `-R test_core_app` 55/55。
- `build-current-vk` 非 fuzz 465/465，fuzz 24/24。
- Snowflake ASan 构建：相关标签 69/72。失败的 3 项（lifecycle_load_unload、gpu_vulkan、crash_context）报 `ASan runtime does not come first`，在不带本改动的 HEAD 上同样失败。
- Windows 实机 MSVC 全量构建通过，`test_core_app_network` 29/29，相关测试 62/62。Windows 构建未开联网 `core_app`，loopback 不在其中运行。

仍未完成：客户端侧的表现 World 与镜像 World 接线（库层能力见 `docs/design/client_prediction.md` 第 9 节）；把预测物体换成关卡中真实的用户实体，这需要先完成权威 simulation 合并。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-27）：可靠的 World 发布 `--world-reliable`

- **配置**：`core_app --network ... --world-replication --world-reliable`，默认关闭。缺少 `--network` 时走既有 network-option 错误；缺少 `--world-replication` 时报 `--world-reliable requires --world-replication`。开启后优先于 `world_use_legacy_publish`。`--help` 列出该选项。
- **行为**（2026-11-27 之前的 `net_world_publish_reliable`，当前已被下节替换）：
  - 每个 tick 都构建权威 World 的快照，写入 `BreakWorldSnapshotLog`，同时对每个就绪连接调用 `break_world_session_publish_from_log` 依次发送尚未发送的 epoch。
  - 连接就绪时在 transport 层直接 `add_reader`；关闭时 `remove_reader`；destroy 时 `memset` reader 状态。
- **两条发送节流规则**（world session 语义）：
  - **full 未 ACK 时暂停**；
  - **未 ACK 的包最多 `CORE_APP_NET_WORLD_RELIABLE_IN_FLIGHT` = 4 个**。

## 补充（2026-11-27）：`--world-reliable` 改走 Runtime adapter 日志模式

之前的实现由 transport 自己持有日志读者并直接调用 `publish_from_log`；现在改为通过 Runtime World Session adapter 的日志发布路径，让 adapter 管理读者生命周期和节流规则，与非 reliable 路径对齐。

**注册变化**（`core_app_net_transport_world_adapter_register`）：
- 非 reliable：传 `publication`、`publish_waits_for_ack=true`，与原先相同。
- reliable：传 `log=world_log`、`publish_log_max_unacked=CORE_APP_NET_WORLD_RELIABLE_IN_FLIGHT`、`publish_connection_budget=64`，不传 publication 和 waits_for_ack。

**`net_world_publish_reliable` 新逻辑**：
1. 对每个 open 连接调用 `break_runtime_world_session_set_publish_ready`（与 runtime 路径相同）。
2. 构建快照，写入 `world_log`，计 `reliable_published`/`reliable_refused`。
3. 通过 `break_runtime_world_session_connection_snapshots` 读取每个就绪连接的 `log_backlog`，更新 `reliable_backlog_max`。
4. 提交 `break_runtime_world_session_submit_publish_current`（`OVERLOAD` 计 `notice_overloads`，其余错误计 `terminal_errors`）。
5. pending 时 `net_world_adapter_drain`；统计 `sent_fragments`。

**transport 中移除的字段**：`world_log_readers[]`、`world_log_reader_open[]`；`net_world_close` 中的读者移除；`net_world_destroy` 中的 `memset`。  
Adapter 在连接 OPEN 时（`apply` 阶段）自动加读者，CLOSE/destroy 时移除。

**新增 adapter 诊断字段**（`BreakRuntimeWorldConnectionSnapshot`）：
- `log_backlog`：当前连接在日志中尚未发送的 epoch 数（无日志或无读者时为 0）。  
  实现在 `break_runtime_world_session_connection_snapshots`：持有 adapter 锁时调用 `break_world_snapshot_log_backlog`（日志有自己的锁，调用安全）。

**变异**：
- 传输层 15 项：
  - 12 项判红，1 项编译失败。
  - 初轮存活的 in-flight 上限、full 等待 ACK、发布计数、关闭时移除读者、tick 递增，都已补测试后判红。
  - 1 项等价，检查已删除：「挂起的 attempt 不受节流」。该 attempt 发起时两项检查都已通过，而 ACK 只会让历史变短。
  - 1 项等价：`config.world_reliable` 同时要求 `world_replication`。没有 World 复制时不会创建 World 状态，路径本来就不会运行；保留它是为了让 trace 不报告 reliable=1。
- `publish_from_log` 跳到最新：4 项中 3 项判红，1 项编译失败。

**验证**：
- 联网构建 `-R test_core_app` 56/56。
- Windows 实机 MSVC 全量构建通过，相关测试 63/63。Windows 构建未开联网 core_app。
- `build-current-vk` 非 fuzz 466/466，fuzz 24/24。
- ASan+UBSan 与 TSan 下，`test_world_snapshot_log`、`test_world_session*`、`test_break_prediction*` 均为 8/8。

仍未完成：Runtime adapter 的发布路径改用日志；权威 simulation 合并。

本提交自身的远端工作流结果不在此预写。


## 补充（2026-11-27）：关卡加载的资产依赖图阶段 `deps`

关卡加载在 `render` 之后、`crossref` 之前新增 `deps` 阶段（`stage_deps`）。它用 `break_scene_manifest_graph_build` 把候选关卡 BSCN 的资源 manifest 声明进一个属于该关卡的 `BreakAssetGraph`（`CoreLevel.deps`，随关卡销毁），场景节点 id 取所有条目 guid 中最大值加 1；最大值是 u64 上限时，从 1 开始找第一个未用的 id。图的容量按条目数计算：节点为条目数加 1，边为条目数乘 6 加 1，因为场景最多依赖每个条目，一个材质最多依赖 5 个纹理槽。条目数超出图的上限时返回 OVERLOAD。

- 图建不起来（例如两个材质占用同一个材质槽，网格对它的链接会有歧义）时，以 `stage=deps` 拒绝候选关卡，旧关卡继续运行，与其他 staging 阶段一致。
- 提交成功时，在 `level_loaded` 之前写一行 `COREAPPTRACE version=1 event=deps generation=G nodes=N edges=E textures=T materials=M meshes=S dangling=D`。正式关卡为 `nodes=9 edges=9 textures=0 materials=7 meshes=1 dangling=0`：1 个网格、7 个材质，场景节点依赖这 8 个条目，网格依赖它的材质。

**TDD**：先在 `test_core_app_lifecycle_load_unload` 中加入 `deps` trace 行的检查和 `deps_bscn` 夹具（把第二个材质的 ref_index 改成与第一个相同），确认测试失败后再实现。夹具最初把 guid 改成重复，结果在 `render` 阶段就被拒绝（渲染资源要求 id 唯一），因此改为重复的 ref_index，它只在 `deps` 阶段被拒绝。实现后，把 `stage_deps` 的建图失败检查改为永不失败，测试再次变红（`deps_bscn` 未被拒绝），恢复后通过。

**验证**：
- `build-current-vk` 非 fuzz 470/470，fuzz 24/24。
- 联网构建 `build-core-app-net` 中 `-R test_core_app` 56/56。
- ASan 构建的 12 个 lifecycle 测试中 11 个通过。`load_unload` 只有 LD_PRELOAD 故障注入的几个子场景失败（ASan 运行时不在 preload 首位）；改动前的同一提交也是这些子场景失败，属已有的环境限制，与本切片无关。
- Windows 实机 MSVC 全量构建通过，`core_app_lifecycle|asset` 18/18；`load_unload` 在 Windows 上执行了 `deps_bscn`，只跳过仅限 Linux 的 LD_PRELOAD 故障注入。

仍未完成：图建好后还没有接到热重载协调器；core_app 不监视资产文件，也没有使用 `runtime_reload_deps`。

本提交自身的远端工作流结果不在此预写。


## 补充（2026-11-29）：一次性注册码在线签发设备密钥

在既有认证传输上新增可选参数：

```text
core_app --network --bind HOST:PORT --tls-cert PATH --tls-key PATH
         --keyring-file PATH --port-file PATH
         [--enroll-codes-file CODES]
         [--enroll-per-ip-per-minute N]
```

`--enroll-codes-file` 必须搭配 `--keyring-file`，否则在参数解析阶段退出 2，不创建 transport 或 port file。codes 文件每行是 `<32 hex code> <expires unix ms>`，允许空行和 `#` 注释。设备在 NEW 会话的 TLS 连接上发送 16 字节 ENROLL，收到 41 字节 ENROLL_RESULT 后连接关闭；成功时后 40 字节是新 key_id/PSK，设备用一条新 TLS 连接完成 CHALLENGE/AUTH v2。拒绝统一为 status 1 和 40 个零字节，不泄露未知、已用、过期或签发失败原因。过期判断用 UTC 毫秒；读取 UTC 失败时时钟返回 `UINT64_MAX`，所有码都按过期拒绝，不签发、不写 keyring（2026-11-29 终审 I3）。

**持久化顺序。** 新 key 在成功回复入队前追加到 keyring，格式与 `break_keygen` 相同。写入前同时检查内存与当前磁盘环容量；外部已追加第 1024 个 key 时拒绝下次注册，不写出第 1025 行。POSIX 使用 `O_APPEND`、`flock`、no-follow/普通文件/path-inode 检查与 `fsync`，Windows 使用 `_O_APPEND`、`_commit`，以及 core_app 与 `break_keygen` 共用的 `_get_osfhandle` + `LockFileEx(LOCKFILE_EXCLUSIVE_LOCK)`：从 offset 0 覆盖 `MAXDWORD`，在 validate/read/EOF/write-or-restore/commit/close 全程持有，close 前检查 `UnlockFileEx`。Win32 字节范围锁是强制锁，同一进程用另一个句柄读同一范围也会失败，所以持锁期间的磁盘环读取经同一个 fd 完成（`net_keyring_load_locked`，2026-11-30 修正：此前经 `break_keyring_load_file` 另开句柄，Windows 上每次注册都回滚为 FAILED_ROLLED_BACK）；`break_keygen` 持锁期间 core_app 的定期 reload 在 Windows 上会被拒绝一次，下个周期重试。因此两个平台按该协议的 writer 都被串行化；本 Linux 主机没有 Windows 实机或交叉编译证据。可选前导 LF 与 82 字节记录共用一个缓冲区，只有一次 write，且仅 `write == -1 && errno == EINTR` 时重试。redeem 与 append 都在 transport 线程同步完成，60-tick 重载不会插入两者之间。

失败分三态，不再一概宣称三方不变。`FAILED_ROLLED_BACK` 包括 open/load/capacity/collision 等尚未写入的安全失败，以及写入后 truncate 与第二次 sync 都成功的已验证恢复：删除内存 key、code 保持未用并允许重试。任一恢复步骤失败为 `FAILED_UNKNOWN`：客户端仍得到统一拒绝与全零输出，但 code 和 issued key 保持 redeemed，后续 enrollment 被禁用，`persist_unknown`/`disabled`/`rollback_failed` 高可见；必须运维检查或修复 keyring 后重启。回复未入队时，cancel 先 resolve issued key 并擦除临时 PSK，不存在则 rollback 次数为 0；存在时也仅在 rollback 成功后恢复 code。单次 append+fsync 只缩小崩溃窗口，不构成完整崩溃原子事务。I/O fault seams 覆盖短写、EINTR、首次/第二次 sync、truncate 与 rollback；两个遵守锁协议的 writer 与一次 ENROLL 真实交错，最终 34 个 key 行完整且签发行位于外部行之间。

**重载与限速。** codes 与 keyring 共用 60-tick cadence；解析失败全有或全无，进程内已 redeemed 的哈希在 reload 和重新 add 后仍不可再用。已用状态不写盘，因此重启前运维必须删除 codes 文件中的已用码；已追加的设备 key 在重启后仍可认证。启用注册时，reactor 在 CREATED 状态安装 per-IP 滑窗，默认 60 次/IP/分钟；`--enroll-per-ip-per-minute N` 接受正 u32。global 字段和未启用注册时的行为都保持既有默认。真实 loopback 以 1 次/分钟验证第二连接被拒绝、admission denied 计数为 1，而非只检查 setter。

**连接复用。** 同 key 的 CLOSING session 只有在 OPENED 时当前 live identity nonce 与旧 nonce 不同、能够证明旧 identity 已 retire 时才原地 reclaim；core_app 随后释放旧槽资源且不向新连接发送旧关闭。nonce 相同或无法核对仍按 stale 处理。ENROLL slot 另以 `issued_valid` 防止 reload 后 all-zero cancel 误删 key。

**验证。** `test_core_app_network_enrollment` 驱动真实 core_app：ENROLL→关闭→新 key AUTH→keyring 恰好追加一行→同 code 拒绝→缺 keyring CLI error→进程重启后 AUTH。normal 与 ASan+UBSan 通过；TSan 的该进程场景停在既有 Lua `longjmp` 中止，未写成通过。`test_core_app_net_transport` 80/80、`test_break_session` 68/68、`test_break_enroll` 23/23、`test_keyring_lock` 2/2 在三棵树通过。首轮六项、fix round 1 的四项及 fix round 2 的锁获取/lock_held mutation 均实测变红；Win32 锁另有源码级调用点合同，但没有本机 Windows 实机或交叉编译证据。完整命令和全量/archive 结果见 `.superpowers/sdd/2026-11-29-device-enrollment/task-3-report.md`。

本提交自身的远端工作流结果不在此预写。


## 补充（2026-11-29）：组合模式下每连接预测体进入权威 World

同时启用 `--world-replication` 与 `--prediction` 时，权威 World 除 2 个固定物体外，还包含 `CORE_APP_NET_MAX_CONNECTIONS`（8）个预测槽实体，与连接槽一一对应。设计见 `docs/superpowers/specs/2026-11-29-core-app-world-prediction-bodies-design.md`。

- **槽布局**：槽实体在 `net_world_create` 中、2 个固定物体之后按槽号一次性创建（索引 3..10，generation 1），运行中不创建、不销毁。组件只在组合模式注册：7 `prediction_position`（i32，预测状态字节 0..3 小端）、8 `prediction_velocity`（i32，字节 4..7）、9 `prediction_slot_flags`（u32，bit0 = 该槽的预测连接已打开且已认证）。固定物体不带 7..9，槽实体只带 7..9。只启用其中一个选项时实体数仍为 2，不注册 7..9，schema hash 与 epoch 不变。
- **写入顺序**：`net_tick` 中为 `net_world_update` → `net_pump`（预测输入在其中应用）→ `net_world_update_prediction` → world 发布，因此本 tick 已应用的输入进入本 tick 发布的快照。未打开预测或连接尚未认证的槽写 0/0/0：预测在 TLS 连接打开、AUTH 之前就已打开，若按「已打开」置 bit0，已认证的对端会在认证期限内把认证前的连接看成已占用槽（终审修订，2026-11-29）。`net_prediction_close` 在槽实体存在时也立即把该槽写为 0/0/0：pump 之后的 drain 仍可能拒绝一个待定的 World open 并释放该槽，若只靠下一 tick 的同步，同一 tick 发布的快照会把已释放的槽显示为 flag 1（Task 1 评审 M1）。关停时的 `net_drain` 不发布 World，也不同步。
- **大小（实测）**：真实 TLS 场景中，服务端发出的第一个 full 为 16 个分片、986 B 有效载荷（每片 64 B，上限 64 片 ≈ 4 KB）；客户端报告行 `world_prediction full fragments=16 bytes=986 occupied=1 slot=0`。随后的 delta 只含组件变化，服务端统计 `sent_fragments=20`（含 full；该计数是 reactor 出站增量，不是精确分片数）。
- **测试**：
  - `test_core_app_net_transport`（87 例）：Task 1 的三例（只在组合模式存在、两个连接分别镜像、关闭后清零且句柄不变），终审修订新增的 `world_prediction_unauthenticated_slot_syncs_as_empty`（已连接未认证、物体已前进的槽同步为 0/0/0、flag 0，认证后同一槽为物体状态、flag 1；修复前 RED），以及本次新增的两例：`world_prediction_tick_publishes_inputs_applied_before_it` 经 apply seam 应用 2、2、-1 后只调用真实 tick、不调用 sync seam，从发布的 full 中读出该槽为位置 9、速度 3、flag 1，其余槽为 0/0/0（M2）；`world_prediction_rejected_pending_open_publishes_a_cleared_slot` 让一个已认证、已打开预测并前进过的待定 World open 在 tick 的 drain 中被拒绝，同一 tick 发给观察连接的 full 中该槽为 0/0/0（M1，修复前 RED：位置非 0）。
  - 真实 TLS loopback `test_core_app_network_world_prediction`（MODE=world_prediction，客户端模式 `world-prediction`）：客户端收到第一个 full 后暂不 ACK，发送加速度 2、2、-1 的一个批次，等服务端确认第 3 个输入的 0x400d 快照，再 ACK 并继续重建 World 包，直到自己的槽显示本地 `core_app_prediction_step` 推算的状态。实测 `packets=1 full=1 delta=1 occupied=1 position=9 velocity=3`。为防止空通过，客户端先检查本地参考状态正是位置 9、速度 3，驱动脚本也拒绝已占用槽的位置为 0（终审修订：把 `core_app_prediction_step` 临时改为不动物体后两项检查分别判红）；驱动脚本还检查 world 统计 opened/closed=1/1、rejected=0、full_publishes=1、delta_publishes≥1，prediction 统计 applied=3、rejected=0、apply_failed=0，full 不超过 64 片 / 4096 B，联网与离线 trace 相同。客户端的 world peer 只在该场景注册组件 7..9（`world_peer_init` 新参数），`world`、`world_reliable`、`prediction` 三个模式的断言不变。
  - RED：临时让 `net_tick` 跳过 `net_world_update_prediction` 后，该场景只在槽断言处失败（`world_prediction_full_shows_one_open_slot_at_rest`、`exactly_one_occupied_slot`、`slot_matches_local_prediction_step`，报告 `occupied=0`），重组、schema 与 delta 应用均通过；恢复后 GREEN。

关于旧条目的说明（2026-11-29）：本文件 2026-11-24「可选 World replication 的真实 loopback」写的「两个固定 POD 实体」进入权威 World、2026-11-27「可选的客户端预测通道」写的每个连接的物体经 `0x400d` 快照发回该连接，在只启用其中一个选项时仍准确；两者同时启用时，权威 World 为 2 + 8 个实体，每个连接的预测体也经 world 快照与 delta 发给所有连接。旧条目保留原文。

仍未完成：关卡中的多用户 simulation（每个连接一个由其输入驱动的关卡用户实体）、物理角色、AOI 裁剪、槽实体与 `net_entity_map` 或持久身份的绑定；客户端预测校正仍只用 0x400d 快照。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-29）：可靠 World 路径上的预测槽经真实 TLS 验证

同时启用 `--world-replication --world-reliable --prediction` 时，`net_world_update_prediction` 在 `net_pump` 之后、`net_world_publish_reliable` 之前运行，可靠路径每个 tick 的快照从同一个权威 World 构建，因此槽实体（组件 7..9）也进入日志中的每个 epoch。此前只有非可靠路径（`test_core_app_network_world_prediction`）有真实 TLS 覆盖；本次没有修改生产代码。

- **场景**：新增 `test_core_app_network_world_reliable_prediction`（MODE=world_reliable_prediction，客户端模式 `world-reliable-prediction`，标签与超时同 `test_core_app_network_world_reliable`）。客户端读到第一个 full 后暂不 ACK（可靠发送在 full 等待 ACK 时暂停），发送加速度 2、2、-1 的一个批次，等服务端确认第 3 个输入的 `0x400d` 快照，再 ACK 该 full；之后每个 World 包完整到达即 ACK，共 60 个，逐个检查目标 tick 连续、delta 的 base 等于上一个包的 target。关闭连接后再把 60 个包按序经 `break_world_session` 重建进客户端 World，读取槽实体。
- **为何先 ACK 后重建**：最初的版本在读循环里逐包重建（每包约 0.5 ms），服务端 tick 比客户端快，日志读者落后超过 `CORE_APP_NET_WORLD_LOG_CAPACITY`（32）个 epoch 被驱逐，下一包为 full、tick 跳跃（实测 `reliable_evictions=1`、`reliable_backlog_max=32`、`gaps=1`、`full=2`）。这是已记录的慢读者驱逐行为，不是槽同步的问题；`world_reliable` 场景只解码包头，所以不受影响。为此把客户端 `world_receive_attempt` 拆成 `world_read_attempt`（读取并解码包头）与 `world_apply_attempt`（交给 World session、drain、校验目标快照），原有调用方行为不变。
- **实测**：`world_reliable_prediction packets=60 full=1 delta=59 gaps=0 broken_chain=0 occupied=1 position=9 velocity=3 expected_position=9 expected_velocity=3`，槽在第 8 个包收敛（`converged_at=8`，tick 1..60）；服务端 `reliable=1 reliable_published=1499 reliable_evictions=0 reliable_backlog_max=9`，prediction 统计 `applied=3 rejected=0 apply_failed=0`；联网与离线 trace 相同。驱动脚本还要求恰好 60 个包、恰好 1 个 full、至少 1 个 delta、槽位置不为 0，以及 `reliable_published` 不少于包数。
- **RED**：临时把 `net_tick` 中的调用改为 `if (0) net_world_update_prediction(t);`（直接删除会让静态函数未使用、`-Werror` 编译失败而沿用旧二进制；已确认 `core_app` 重新链接），新场景只在槽断言处失败（`exactly_one_occupied_slot`、`slot_matches_local_prediction_step`，报告 `occupied=0 position=0`），可靠顺序检查 `gaps=0 broken_chain=0` 仍通过；恢复后 GREEN。
- **验证**：`build-aoi-net` 中新场景、`_world_reliable`、`_world_prediction`、`_world`、`_prediction` 与 `test_repo_naming_contract`、`test_core_app_naming_contract` 7/7；`build-aoi-asan` 中前五项 5/5。TSan 下真实 core_app 进程场景受既有 Lua longjmp 限制，未计为通过。

仍未完成：与上一条补充相同（关卡多用户 simulation、物理角色、AOI 裁剪、槽实体身份绑定；客户端预测校正仍只用 0x400d 快照）。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：预测槽带上设备 key_id（组件 10）

同时启用 `--world-replication` 与 `--prediction` 时，8 个槽实体除组件 7..9 外还带组件 10 `prediction_slot_identity`（u64）：该槽已认证连接的 AUTH v2 `key_id`，8 字节 `k[0]..k[7]` 按小端组成 u64（`k[0]` 为最低字节，服务端用显式移位组装）。其他连接因此能从重建的 World 中按设备识别每个占用槽；同一设备重连后 `key_id` 相同，槽号可能不同。设计见 `docs/superpowers/specs/2026-11-30-world-prediction-slot-identity-design.md`。

- **来源与写入**：`net_sync_sessions` 在槽首次进入 AUTHENTICATED 时经 `break_session_manager_key_id`（2026-11-30 新增，见 `docs/design/session_protocol.md`）读一次 `key_id`，存入 `slot_key_ids[slot]`。`net_world_write_prediction_slot` 与组件 7..9 使用同一条件（`prediction_open && authenticated`）写组件 10，否则写 0。`net_close_slot`、`net_release_slot`、`net_slot_add` 与连接打开失败的回滚都把 `slot_key_ids[slot]` 清零；`net_prediction_close` 经 `net_world_write_prediction_slot` 把组件 10 与 7..9 一起写为 0。
- **schema**：组件 10 只在组合模式下与 7..9 一起注册，只在槽实体上。只启用其中一个选项时不注册 7..10，schema hash 与 epoch 不变（`world_prediction_slots_exist_only_in_combined_mode` 断言 world-only 的 hash 等于 6 个基础组件的 hash）。组合模式的 schema hash 因组件 10 改变，客户端 world peer 必须同样注册 10（`test_core_app_net_client.c` 的 `world_peer_init(..., true)`）。
- **`--psk-env` 模式**：所有设备用同一个固定 `key_id` `coreapp1` 认证，组件 10 照实写这个值（`0x3170706165726f63`），此时它不区分设备。只有 `--keyring-file`（逐设备密钥，可配合注册码签发）下组件 10 才是逐设备身份。
- **非 crypto 构建**：`core_app_net_transport.c` 在没有 `BREAK_ENABLE_CRYPTO` 时以 `#error` 拒绝编译，CMake 也要求联网的 core_app 开启 crypto，因此不存在不带 AUTH v2 的组合模式构建，访问器调用没有另加 `#ifdef`。
- **安全**：组合模式下已认证对端可见彼此的设备 `key_id`，见 `docs/design/security_threat_model.md` §5 同日条目。
- **测试**：
  - `test_core_app_net_transport`（88 例）：`world_prediction_slots_exist_only_in_combined_mode` 增加组件 10 已注册（大小 8）、固定物体不带 10、world-only 未注册 10；`world_prediction_slot_is_zero` 同时要求组件 10 存在且为 0，因此镜像、关闭、未认证三例也检查组件 10。新增 `world_prediction_slot_identity_is_the_device_key_id`：用 `--keyring-file` 夹具和进程内真实 TLS + AUTH v2 客户端，两个设备分别以 `device0a`、`device0b` 认证，第三个连接只完成 TLS 不发 AUTH；两个已认证槽的组件 10 分别等于各自 `key_id`、flag 为 1，未认证槽与其余槽为 0；A 断开后其槽回到 0、全部槽句柄不变，B 的槽仍为 B；A 重连后有且只有一个槽显示 A 的 `key_id`，且不是 B 的槽。
  - 真实 TLS `test_core_app_network_world_prediction` 与 `test_core_app_network_world_reliable_prediction`：客户端 schema 只在这两个场景加组件 10，断言占用槽的组件 10 等于客户端自己的 `k_key_id` 按小端组成的值；报告行新增 `identity=… expected_identity=…`，驱动脚本要求两者相等且不为 0。实测两场景均为 `identity=3170706165726f63 expected_identity=3170706165726f63`。`world`、`world_reliable` 场景的 schema 与断言不变。
  - RED：单元测试先于实现运行，5 例失败（schema 缺 10、槽缺组件 10、按 `key_id` 找不到槽）。TLS 场景的 RED 为临时让服务端对组件 10 写 0（确认 `core_app` 重新链接），两个场景只在 `slot_identity_is_own_key_id` 处失败，报告 `identity=0000000000000000`；恢复后通过。

仍未完成：关卡多用户 simulation、物理角色、AOI 裁剪、跨进程身份目录、匿名模式；槽号仍按连接顺序分配，不按 `key_id` 固定。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：预测槽按连接可见半径发布

`--prediction-interest-radius N`（N 为 1..1000000）只在同时启用 `--world-replication` 与 `--prediction` 时允许。它与 `--world-reliable` 同用是 CLI 错误；`world_use_legacy_publish` 下 `core_app_net_transport_create` 拒绝。设置后，每个连接的 World 视图只含 2 个固定物体、自己的槽，以及与自己槽位置差的绝对值不超过 N 的其他已占用槽（含边界）。设计见 `docs/superpowers/specs/2026-11-30-core-app-prediction-slot-interest-design.md`。

- **实现**：判定函数 `core_app_prediction_slot_in_interest`（`core_app_network.c`，差值按 i64 计算）。过滤器 `net_world_prediction_keep` 与钩子 `net_world_prediction_keep_user`（`core_app_net_transport.c`）只挂在运行时发布路径上（`491ffa02`）。钩子每次发布按连接 key 重置固定上下文；没有槽的 key 得到只保留固定物体的上下文。过滤器在本次过滤遇到第一个槽实体时从快照读出自己槽的位置与占用，不读实时状态。`01737156` 删除了上下文中从不生效的 `snapshot_id` 比较。
- **单元与进程内测试**：`test_core_app_network` 的判定边界用例；`test_core_app_net_transport` 的视图内容、未设半径、可靠路径不裁剪、legacy 拒绝、只读快照各例，以及三设备真实 TLS 的 `world_prediction_interest_enter_leave_reenter_travel_as_deltas`。该例中 C 在 100 与 10（恰为半径 10）之间往返，判定改成 `<` 时在 `near_view` 处判红。
- **真实进程场景**：`test_core_app_network_world_prediction_interest`（MODE=world_prediction_interest，客户端模式 `world-prediction-interest`）。服务端读两设备 keyring（`coreapp1` 与 `device02`），半径 5。
  - 流程：A 收到第一个 full 后 B 才认证。B 每步发两个输入（先移动后停下），等服务端预测快照确认后 A 才 ACK 上一包。服务端在 A 未 ACK 时不发新包，所以每个包反映 B 已确认的位置。
  - 实测 A 的 6 个包：full（B 未连接）；B 在 0 出现；B 到 8 消失；B 到 5 出现，位置 5；B 到 13 消失；B 到 5 出现。1 full、5 delta，离开 2 次、再进入 2 次，全部为 delta，A 端 `need_full_packets=0`。
  - 服务端 `network_world_stats` 为 `opened=2 closed=2 need_full=0 rejected=0 full_publishes=2 delta_publishes=5`，prediction `applied=8`，联网与离线 trace 相同。
  - RED：过滤器临时改为保留全部实体（确认 `core_app` 重新链接）时，场景在 `b_present_exactly_within_radius` 与 `leave_and_reenter_as_deltas` 判红，报告 `b_present=5 leaves=0 mismatches=6`；判定改为 `<` 时同样两处判红，报告 `b_present=1 mismatches=2`。恢复后通过。
- **`network_world_stats` 的 `need_full`**：它是服务端自己 World session 拒绝入站 BRWD 包的计数，不是客户端发来的 NEED_FULL 控制数。场景同时断言 `full_publishes=2`（每个连接只有初始 full），客户端发出 NEED_FULL 会让服务端多发 full。

仍未完成：可靠日志路径的裁剪、多维空间索引、按身份的裁剪范围、关卡多用户 simulation、物理角色。TSan 下真实 core_app 进程场景受既有 Lua longjmp 限制，未计为通过。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：预测槽裁剪拒绝可靠发布，距离按位置环测量

上文同日补充「预测槽按连接可见半径发布」中，半径与 `--world-reliable` 同用只在 CLI 层报错，`core_app_net_transport_create` 会接受该组合并按未裁剪发布。现在 create 对 `prediction_interest_radius != 0` 且 `world_reliable_publish` 返回 NULL，与 `world_use_legacy_publish` 的拒绝并列；半径 0 加可靠发布不变。

- **距离**：`core_app_prediction_step` 让位置按 u32 回绕，所以位置在 2^32 个值的环上。`core_app_prediction_slot_in_interest` 不再按 i64 线性差计算，而是取 `d = (u32)other_position - (u32)viewer_position`，距离为 `min(d, 2^32 - d)`（u64），比较仍为 `<= radius`；自己的槽始终保留、两槽都须占用的规则不变。INT32_MAX 与 INT32_MIN 相距 1；对径点相距 2^31，半径不超过 1000000 时总在范围外。上文「差值按 i64 计算」一句由本补充取代，旧文保留。
- **无槽回退**：新测试接口 `core_app_net_transport_world_prediction_view_for_test`（仅 `CORE_APP_NET_TRANSPORT_TESTING`）用 `net_world_prediction_keep_user` 取上下文，再用 `net_world_prediction_keep` 调 `break_world_snapshot_filter`，与运行时发布路径同一钩子与过滤器。已发布的连接总有槽，所以测试经这一接口传入一个 `net_slot_find` 找不到的 key。
- **测试**：`test_core_app_network` 新增 `prediction_slot_in_interest_measures_distance_around_the_position_ring`（跨回绕点恰为半径在内、半径 + 1 在外、对径点在外），`..._compares_i32_extremes_without_overflow` 中 INT32_MIN 与 INT32_MAX 在半径 1000000 下改为在内。`test_core_app_net_transport` 新增 `world_prediction_interest_refuses_the_reliable_publish` 与 `world_prediction_interest_unslotted_key_sees_only_the_fixed_objects`；原 `world_prediction_interest_leaves_the_reliable_path_unfiltered` 改名为 `world_prediction_interest_unset_leaves_the_reliable_path_unfiltered`，用半径 0 验证可靠路径仍发布全部 10 个实体。
- **变异**：恢复线性距离、`<=` 改 `<`、去掉可靠拒绝、无槽上下文保留全部实体，各自使至少一个测试判红，恢复后通过。

仍未完成：可靠日志路径的裁剪、多维空间索引、按身份的裁剪范围。本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：可靠 World 路径同样裁剪预测槽

上文同日两节补充中「它与 `--world-reliable` 同用是 CLI 错误」与「create 对 `prediction_interest_radius != 0` 且 `world_reliable_publish` 返回 NULL」两条规则现已撤销；它们当时只是因为日志路径不能按连接裁剪。旧文保留。设计 `docs/superpowers/specs/2026-11-30-reliable-log-filtering-design.md`。

- **行为**：`--world-replication --world-reliable --prediction --prediction-interest-radius N` 下，可靠日志路径的每个 epoch 都按连接裁剪成 2 个固定物体、自己的槽与距离不超过 N 的其他已占用槽，逐 tick 发送、不合并。未设半径时可靠路径仍发布全部 10 个实体；legacy 发布下半径仍被拒绝，半径的前提（`--world-replication` 与 `--prediction`）不变。
- **实现**：`core_app_net_transport_world_adapter_register` 把 `publish_keep = net_world_prediction_keep`、`publish_keep_user_for = net_world_prediction_keep_user`、`publish_keep_ctx = transport` 移出 publication 分支，半径非 0 时两条路径都设置。Runtime adapter 每发一个 epoch 前都调用 `net_world_prediction_keep_user`，该钩子重置该槽的上下文，过滤器再从这个 epoch 的快照锁存观察者位置（依赖 `8dd053a6`）。`core_app_net_transport_create` 去掉 `world_reliable_publish` 的拒绝；`main.c` 去掉「--prediction-interest-radius conflicts with --world-reliable」。
- **测试**：
  - `world_prediction_interest_refuses_the_reliable_publish` 改为 `world_prediction_interest_accepts_the_reliable_publish`：可靠发布加半径 10 与上限都被接受，上限 + 1、缺 `--prediction`、可靠加 legacy 仍被拒绝。
  - 新增 `world_prediction_interest_reliable_culls_every_epoch_per_connection`：三个连接（0、5、100，半径 10），C 在 100 与 10 之间往返。每个连接 16 个 tick 各收一包，从记录起点起每包的目标 id 都等于服务端该 tick 快照按该连接视图裁剪后的 id；每个 tick 的当前包中各槽出现与否与半径判定一致；1 个 full、无跳号、NEED_FULL 为 0、无驱逐。A 看 C 离开 2 次、进入 3 次（tick 2 时所有物体都在 0），全部为 delta。同一日程在 publication 路径上运行，最后视图相同。
  - 命令行合同：`interest_radius_with_world_reliable` 拒绝断言改为 `interest_radius_with_world_reliable_reaches_runtime`（走到运行时，不是 CLI 错误）。
- **真实进程场景**：`test_core_app_network_world_reliable_prediction_interest`（MODE=world_reliable_prediction_interest，客户端模式 `world-reliable-prediction-interest`，服务端 `--world-replication --world-reliable --prediction --prediction-interest-radius 5`，两设备 keyring）。
  - 流程：可靠服务端的 tick 远快于对端重建，日志读者落后超过 `CORE_APP_NET_WORLD_LOG_CAPACITY` 会被驱逐，所以 A 与 `world_reliable_prediction` 一样逐包读完即 ACK，连接关闭后再按序重建并逐包检查槽的出现。A 读完第 3 包后 B 认证；B 依次移动到 8、5、13、5，每次确认后 A 再读 40 包。
  - 实测（build-aoi-net）：171 包，1 full、170 delta，无跳号、无断链。该次运行 A 的第一包是 tick 1 的 full；起始 tick 并不固定：A 的日志读者从其连接打开那一 tick 发布的 epoch 开始，客户端连接与 core_app 最初几个 tick 存在竞争，场景只要求 A 的包从首个 tick 起连续覆盖（`last_tick - first_tick + 1 == packets`）。A 的槽在 TLS 握手与 AUTH 之后才占用，晚于连接打开，所以无论从哪个 tick 开始，最初几包（该次为 4 包）都只有固定物体与 A 未占用的槽实体，场景并断言该实体就是 A 自己的槽；之后每包都有 A 自己的槽（位置 0）。折叠重复后视图依次为 unopened、absent、b0、absent、b5、absent、b5：B 出现 1 次、离开 2 次、再进入 2 次，全部为 delta，A 端 `need_full_packets=0`。
  - 服务端 `network_world_stats` 为 `opened=2 closed=2 need_full=0 rejected=0 full_publishes=2 reliable=1 reliable_evictions=1`，prediction `applied=8`，联网与离线 trace 相同。被驱逐的是 B 的读者：B 从不读自己的 World 包；B 从不 ACK 首个 full，`publish_log_max_unacked` 门控使其读者停在日志中，约 170 个 tick 后被驱逐且只计一次，所以场景要求恰好 1 次驱逐（`reliable_evictions=1`、`reliable_backlog_max=32`）；A 若被驱逐，计数会变为 2，且 A 会收到第二个 full。
  - RED：过滤器临时改为保留全部实体（确认 `core_app` 重新链接）时，场景在 `b_present_exactly_within_radius`、`leave_and_reenter_as_deltas` 等处判红，视图为 `other8,other7`；进程内新测试与原有 4 个裁剪测试同时判红。只在可靠分支不设裁剪字段时，场景同样判红，进程内只有新测试判红。恢复后通过。

仍未完成：多维空间索引、按身份的裁剪范围、关卡多用户 simulation、物理角色。TSan 下真实 core_app 进程场景受既有 Lua longjmp 限制，未计为通过。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：预测体二维化，预测槽按二维环距离裁剪

设计 `docs/superpowers/specs/2026-11-30-prediction-body-2d-design.md`。上文各节中预测状态「`[0] i32 位置`、`[4] i32 速度`」、输入「`[0] i32 加速度`」与「按 u32 位置环上的一维距离裁剪」的描述由本补充取代，旧文保留。

- **状态与输入**：`CORE_APP_PREDICTION_STATE_BYTES` 为 16：`[0] i32 x`、`[4] i32 vx`、`[8] i32 y`、`[12] i32 vy`（小端）。`CORE_APP_PREDICTION_INPUT_BYTES` 为 8：`[0] i32 ax`、`[4] i32 ay`。前 8 字节的含义与旧布局相同。
- **推进**：`core_app_prediction_step` 每轴独立按旧规则推进：先把存储的速度钳制到 ±`CORE_APP_PREDICTION_MAX_SPEED`，`v += a` 后再钳制，`p += v`（u32 回绕）。任一轴加速度超出 ±`CORE_APP_PREDICTION_MAX_ACCEL` 时整次拒绝，不写输出；两个加速度与四个状态值都在第一次写之前读完，所以 `out_state` 与 `state` 以任意方式重叠都安全（终审修正，见文末同日条目）。
- **槽组件**：`--world-replication --prediction` 下预测槽实体新增组件 11（y，i32）与 12（vy，i32），schema 标志与组件 7、8 相同（`DETERMINISTIC_POD | RAW_BYTES`），只在创建预测槽时注册，所以单独启用任一选项时 schema 哈希不变。写入规则与 7、8 相同：槽的预测连接已打开且已认证时写机体的 y、vy，否则写 0。测试客户端 `world_peer_init` 同步注册 11、12。
- **裁剪**：`core_app_prediction_slot_in_interest` 改为接收 `const i32 viewer_position[2]` 与 `const i32 other_position[2]`。自己的槽恒为 true，任一方未占用为 false；否则每轴取 u32 环距离 `min(d, 2^32 - d)`（u64），`dx*dx + dy*dy <= radius*radius` 时保留，全部 u64 整数运算（每轴不超过 2^31，平方和不超过 2^63）。两侧 y 相同时结果与一维规则相同。`net_world_prediction_read` 从组件 7 读 x、组件 11 读 y（缺失为 0），publication 与可靠日志路径都经 `net_world_prediction_keep` 使用。半径取值范围、CLI 规则与固定诊断对象不变。
- **测试**：
  - `test_core_app_network`：两轴黄金字节与原地推进、单轴推进与旧规则一致、只有 ay 越界（含 INT32_MIN）整次拒绝且不写输出、两轴反向钳制与回绕、两轴的恶意存储速度钳制；判定在半径 5 下 (3,4) 在内、(4,4) 在外、(0,5) 在内、(0,6) 在外，两轴同时跨回绕点，两轴 i32 两端（双对径点平方和 2^63，半径 3037000499 在外、3037000500 在内）。原一维用例改为分别放在 x、y 与另一轴同值非 0 三种布局下运行。
  - `test_core_app_net_transport`：`WorldAttempt` 读组件 7..12；`world_prediction_full_carries_the_y_axis_of_each_slot`（ay 为 -3、1、-4，full 中 y -11、vy -6，未打开的槽 11、12 为 0）；`world_prediction_interest_full_culls_by_the_2d_distance`（半径 5，A (0,0)、B (3,4)、C (4,4)：A 看到 B 不看到 C，C 看到 B 不看到 A）；`world_prediction_interest_diagonal_enter_travels_as_a_delta`（三设备真实 TLS，同一布局，C 移到 (3,4) 后以 delta 进入 A 的视图，x 3、y 4，A 只有 1 个 full，NEED_FULL 为 0）。组合模式 schema 测试要求 11、12 存在，仅 World 模式要求不存在。
  - 真实进程场景 `test_core_app_network_world_prediction`：输入改为 ax 2、2、-1 与 ay -3、1、-4，槽检查同时要求组件 11、12 等于本地 `core_app_prediction_step` 的 y -11、vy -6，报告行新增 `y`、`vy`、`expected_y`、`expected_vy`，cmake 断言 y 等于本地结果且不为 0。`world_reliable_prediction` 的输入 ay 为 0，要求所有槽在每包后都带 7..12，最终 y、vy 为 0。既有 interest 场景 y 恒为 0，断言不变，作为一维回归。
- **变异**：只校验 ax、比较改为 `dx+dy`、y 轴去掉环距离（i64 差），各自使 `test_core_app_network` 判红；组件 11 写 0 使上述三个 transport 新测试判红，y 改从组件 7 读使两个既有 interest 测试判红；服务端组件 11 写 0、服务端忽略 ay，各自使 `test_core_app_network_world_prediction` 在 `world_prediction_slot_matches_local_prediction_step` 判红。每次都确认重新链接，恢复后通过。

仍未完成：三维、`break_aoi` 网格在 core_app 中的接线（8 个槽逐对比较即可，`break_aoi` 的 f32 坐标在 u32 环上超过 2^24 后失去精度且无法表达回绕，见设计 §2）、按身份的裁剪范围、固定诊断对象的裁剪、关卡多用户 simulation、物理角色。TSan 下真实 core_app 进程场景受既有 Lua longjmp 限制，未计为通过。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：二维预测体终审修正

- **重叠**：`core_app_prediction_step` 现在先读出两个加速度与四个状态值，再写任何输出，所以 `out_state` 与 `state` 以任意方式重叠都安全（上一节「两轴都先校验再写」的原因已改写为此）。新单元测试 `prediction_step_reads_every_input_before_writing_an_overlapping_output` 在 24 字节缓冲中以 `out_state == state + 8`、`state == out_state + 8` 以及输入与输出重叠推进，结果与独立缓冲的参照一致；按轴读写的旧实现在第一种情况下判红。
- **关闭与未认证的槽的 y 轴**：`world_prediction_two_bodies` 的输入改为 (3,-2)、(3,-2) 与 (-2,5)，`world_prediction_unauthenticated_slot_syncs_as_empty` 与 `world_prediction_rejected_pending_open_publishes_a_cleared_slot` 的输入改为 (3,-2)。已认证的槽断言 y、vy 等于本地推进结果；关闭、未认证与被拒绝的槽断言组件 11、12 为 0。去掉组件 11、12 写入的 `open ?` 条件时这三个测试判红（`net_prediction_close` 不清空机体）。
- **TLS 只有 ay 越界**：`scenario_prediction` 在 x 越界批次之后再发一个只有 ay 越界（ax 0、ay 9）的批次，cmake 要求 `apply_failed=2`。服务端只校验 ax 时该场景判红（`apply_failed=1`）。
- **二维裁剪覆盖**：`world_prediction_interest_full_culls_by_the_2d_distance` 增加 D (5,0)，四个连接的视图分别核对；y 改从组件 7 读时 D 变为 (5,5)，离开 A 的视图，测试判红。新测试 `world_prediction_interest_reliable_path_culls_by_the_2d_distance` 在可靠日志路径上用同一布局：各连接的首个 full 是连接打开那一 tick 的 epoch（机体尚未移动），所以各连接在接收端 World session 中逐包应用并 ACK，追到当前 tick 后视图等于服务端该 tick 快照按二维视图裁剪的结果，NEED_FULL 为 0，A 的 World 中 D 在 x 5、y 0。
- **full 大小**：组件 11、12 加入后 World prediction full 实测 1522 B / 24 片，记录见 `docs/design/ecs_snapshot_replication_aoi.md` 同日补充。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：关卡多用户 simulation 与物理角色（--level-users）

`core_app --world-replication --prediction --level-users` 下，每个已认证且预测已打开的连接在权威关卡 simulation 中驱动一个物理角色。

- **输入链**：`net_prediction_apply` 在推进整数预测体的同时，把通过的输入压入该槽 8 项 FIFO（满则丢最新并计入 `queue_dropped`）。`CoreAppNetworkHooks.level_user_intents` 每个关卡 tick 按槽号升序返回每个已占用槽一条意图，每槽最多弹出一个输入，无输入时加速度为 0；`session` 取该连接的 `session_ids`。
- **应用**：`app_tick_level_users` 在本机用户 tick 之后、chaser 与 `physics_step` 之前调用 `core_app_level_users_apply`（`core_app_simulation.c`）。`strafe = ax/8`、`forward = ay/8`、`jump = false`，经 `break_kernel_move_wish` 与 `character_update`，与本机用户同一路径、同一固定步长。加入时在本地出生点沿 x 偏移 `0.9 × (slot+1)` 生成角色，离开或会话变化时移除；关卡重载时按新 generation 重新加入。
- **可重放**：app 在信任边界再次校验意图（槽越界、非升序、present 但 session 为 0、加速度越界均丢弃），只把实际应用的意图写入 `--level-users-record` 指定的文件（`core-app-level-users 1` 头 + `<generation> <tick> <slot> <session> <has_input> <ax> <ay>`）。离线 `--level-users-replay` 用同一路径重放，核心 trace 与联网运行逐行相同。这把「网络永不回灌」的合同改成仅此一条有界、已校验、可重放的通道，且只在 `--level-users` 下生效。
- **发布**：`level_user_states` 把每 tick 的 live 槽状态交给 transport；槽实体新增组件 13（x）、14（y）、15（z，均 f32）与 16（u32 标志：bit0 live、bit1 grounded），只在 `--level-users` 下注册，因此其他模式的 schema 哈希不变。仅在槽已打开、已认证且状态会话与当前会话一致时写值，否则写 0，重连不会看到上一会话的角色。组件随槽实体一起受 `--prediction-interest-radius` 裁剪。
- **trace**：`event=level_user_join`、`event=level_user_leave`、每 live 槽每 tick 一行 `event=level_user`（在 `event=user` 之后）；停止时 `event=network_level_user_stats accepted= queue_dropped=`。
- **边界**：远端角色只有 `CharacterController`，不是关卡 World 实体、不注册 kernel actor、没有刚体，不触发区域、物品、flow、chaser、载具，不渲染、不存档；客户端不预测物理角色（浮点与关卡几何无法跨平台逐位复现），整数预测体与 `0x400d` 校正不变。
- **测试**：`test_core_app_runtime` 的表与解析、钩子对接、记录与重放、非法输入；`test_core_app_net_transport` 的意图顺序与 FIFO、未认证缺席、组件写入与会话匹配、schema 不变、队列溢出统计；真实 TLS 场景 `test_core_app_network_world_level_users`（8 个 ax=8 输入，角色 x 由 0.9 增至 1.58，`accepted=8 queue_dropped=0`，记录重放逐行一致，普通离线 trace 不同）。

## 补充（2026-11-30）：level-users 独立评审修复

- **重放改为流式**：`core_app_level_user_log_stream_open/next/close`（`scenario.{h,c}`）逐行读取并校验，规则与整块解析器相同，但没有 4096 条 / 64 KiB 上限。此前 8 槽约 8.6 秒后记录就超过整块解析上限、再也无法重放；现在 `level_users_replay_streams_beyond_the_whole_file_cap` 以 4104 条记录（8 槽 × 513 tick，超过 4096 条上限，文件不到 64 KiB）验证重放逐行一致。
- **重放严格消费**：早于当前 (generation, tick) 的条目使运行失败（不再静默跳过）；成功退出前要求记录全部消费，否则 `stage=replay_incomplete` 且退出码 2。用例 `level_users_replay_rejects_stale_entries`、`level_users_replay_rejects_unconsumed_entries`。
- **关闭与多槽**：`core_app_net_transport_prediction_close_for_test` 模拟断开；`level_users_two_slots_publish_and_close_clears_state` 验证两槽各自状态、关闭后清零并缺席。

## 补充（2026-11-30）：预测槽匿名模式（--prediction-anonymous）

`core_app --world-replication --prediction --prediction-anonymous` 下，预测槽实体不注册、不携带组件 10（AUTH v2 的 `key_id`），因此任何连接都无法从 World 中读到任何设备的 `key_id`。认证、keyring、`session_ids` 的使用不变；组件 7..12 与 `--level-users` 的 13..16 行为不变，schema 哈希因缺少组件 10 而不同。选择「全局不公开」而不是「只对自己的槽可见」，是因为后者需要视图层的组件级重写，而客户端自己的 `key_id` 本来就由自己持有，无需从 World 读回。进程内 `prediction_anonymous_omits_the_key_id_component` 验证组件 10 不存在且运动组件正常；真实 TLS 场景 `test_core_app_network_world_prediction_anonymous` 复用 world_prediction 流程，断言组件 10 缺失、其余状态与本地推进一致。设计见 `docs/superpowers/specs/2026-11-30-prediction-anonymous-design.md`。

## 补充（2026-11-30）：按物理位置裁剪（--level-user-interest-radius）

`--level-user-interest-radius M`（1..1000000，需 `--level-users`）在 `--prediction-interest-radius` 之外再加一条物理规则：其他槽实体只有在其物理角色 live（组件 16 bit0）且与观察者自己的物理角色在 xz 平面上距离不超过 M 时才保留，自己的槽始终保留。两条规则是逻辑与，任一不满足即不可见；整数半径为 0 表示该规则不参与，因此只用物理半径也可以。谓词仍只读快照（组件 13、15、16），可靠日志路径与 publication 路径都生效，未设置时行为不变。进程内 `level_user_interest_culls_by_physics_distance` 用 A(0,0)、B(3,4)、C(10,0)、半径 5 验证 A 见 B 不见 C、C 不见 A/B、B 不 live 后从 A 的视图消失。设计见 `docs/superpowers/specs/2026-11-30-level-user-interest-design.md`。

## 补充（2026-11-30）：身份目录——重连回到原槽

`slot_key_ids` 现在兼任身份目录：`net_release_slot`、`net_close_slot` 与打开失败的回滚不再清零它，因此一个槽记得自己最后服务的设备 `key_id`（组件 10 仍只在槽已打开且已认证时发布，空闲槽不泄露旧身份）。`net_sync_sessions` 末尾的 `net_reclaim_identity_slots` 扫描已认证连接：若其 `key_id` 与某个空闲槽的目录一致，则用 `net_slot_move` 把这条连接的全部每槽状态迁到该槽。于是同一设备重连时回到原槽，预测槽实体、level users 角色与调试输出都保持连续；目录槽被占用时不迁移，全零 `key_id`（例如 PSK 下无法区分设备）不参与。迁移覆盖连接 key、认证状态、session、voice、physics baseline、clock、aspect、world、预测体、level user FIFO 与状态；含堆指针的字段按所有权转移（赋值后源槽清零），`world_prediction_slots`（槽→实体映射）不迁移。目录只在进程内存中，进程重启即失效；跨实例共享与磁盘持久化仍未交付。设计见 `docs/superpowers/specs/2026-11-30-slot-identity-directory-design.md`，验证 `identity_directory_returns_a_reconnecting_device_to_its_slot`（B 先占槽 0、A 占槽 1，双双断开后 A 重连仍回槽 1，而不是默认的最低空闲槽 0）。

### 身份目录修正（2026-11-30）：目录与当前身份分离

初版用 `slot_key_ids` 兼任「当前连接身份」与「目录」，迁移时清零源槽会顺带擦除其他设备的历史。现改为独立数组 `identity_directory`：认证只写 `slot_key_ids`（组件 10 的当前身份），释放/关闭/打开失败回滚时由 `net_slot_record_identity` 把非零的当前身份记入目录后再清零；未认证槽的释放不更新目录。`net_reclaim_identity_slots` 比较当前身份与空闲槽目录，`net_slot_move` 不搬运目录，因此一个设备只是「路过」别人的旧槽（随后迁走）不会擦除原主的记录；而正常断开该槽时目录更新为最后身份，这是预期语义。用例 `identity_directory_survives_another_device_passing_through`：B 的旧槽先被 A 路过，再被一个未认证连接占用，B 暂居第三槽，未认证连接离开后 B 迁回原槽；若迁移时清空源槽目录，该用例判红。

## 补充（2026-11-30）：固定诊断对象也可按物理半径裁剪

`--interest-cull-fixed-objects`（需 `--level-user-interest-radius`）让 2 个固定诊断对象也按观察者的物理位置（组件 13、15）与同一半径裁剪：距离超过 M 的固定对象不再出现在该连接的视图中，未开启时它们仍始终发布。观察者位置在每次过滤时从快照锁存，因此不依赖 transport 实时状态。`interest_cull_fixed_objects_drops_distant_diagnostic_objects` 用半径 5 验证 (1.5, 3.25)（约 3.58）保留而 (-4, 6)（约 7.21）被裁掉。

## 补充（2026-11-30）：按身份组裁剪（--prediction-interest-same-group）

`--prediction-interest-same-group` 在现有半径规则之外再加一条身份规则：其他槽实体只有在其 `key_id` 的前 4 字节（部署约定的组号）与观察者一致时才发布；没有身份（未认证、`key_id` 全零）的其他槽不共享，自己的槽始终可见。与 `--prediction-anonymous` 互斥（匿名时没有 `key_id` 可比较）。进程内 `prediction_interest_same_group_hides_slots_without_identity` 验证无身份时不共享；RingClient 三设备 `prediction_interest_same_group_shares_only_within_the_group` 验证同组（`key_id` 前 4 字节相同）互相可见、不同组不可见。注意组号取 `key_id` 的前 4 字节（小端组装的低 32 位），不是后 4 字节。

## 补充（2026-11-30）：身份目录的磁盘持久化

`--identity-directory-file PATH` 让身份目录跨服务端重启保留：启动时读取该文件（缺失视为首次运行，格式错误拒绝启动），运行中每 60 tick 用 `platform_atomic_writer` 原子写入一次。文件按槽记录 `slot key_id_hex`，保存时取「槽当前身份（若在用）否则释放时记录的最后身份」，因此活跃连接与已断开连接都能恢复。重启后同一 `key_id` 的设备仍回到原槽。`identity_directory_persists_across_a_restart` 验证文件包含两台设备的 `key_id`，并在完整停止→启动后两台设备都回到原槽。

## 补充（2026-11-30）：预测体三维化

预测状态扩为 24 字节（x、vx、y、vy、z、vz），输入扩为 12 字节（ax、ay、az），前 16/8 字节与二维布局相同。三轴各自按原规则推进，任一轴加速度越界整次拒绝，先读完全部输入再写输出，输出与输入可任意重叠。预测槽实体新增组件 17（z）与 18（vz），始终随组合模式注册（不属于 `--level-users` 的可选组件 13..16）。`--prediction-interest-radius` 改为三维环距离 `dx² + dy² + dz² <= N²`（每轴 u32 环距离，u64 累加，最大 3 × 2^62，不溢出）；z 为 0 时与二维一致。设计见 `docs/superpowers/specs/2026-11-30-prediction-body-3d-design.md`。
- **测试**：`test_core_app_network` 41/41（z 黄金字节、az 单独越界不写、三维距离边界 (1,2,2)/(2,2,2)/(0,0,3)/(0,0,4)、二维回归）；`test_core_app_net_transport` 120/120；真实 TLS `world_prediction` 场景 az = {1,-2,3}，组件 17/18 与本地推进一致（z = vz = 2），匿名场景共用同一实现。
- **变异**：只校验 ax/ay、距离忽略 z、把 y 当 z 发布，分别使 az 用例、三维距离用例、TLS 场景判红。


## 补充（2026-12-01）：组裁剪与身份目录独立评审修复

- **异步关闭槽不参与回收**：新增 `net_slot_reusable`，正常分配与 `net_reclaim_identity_slots` 共用同一判断。除 `keys == 0` 外，还要求 World 未打开、transition kind/key 均为零且没有 admission pending；旧槽的 World diagnostics、transition 与堆所有权在完成关闭前不会被新连接覆盖。`identity_directory_defers_reclaim_until_pending_close_finishes` 先以真实 TLS 断开建立目录，再用既有 World 接缝保持 pending close，最后只泵送真实 AUTH 事件并在 drain 前检查迁移被推迟。把回收条件改回只查 `keys` 的变异使该用例单独判红。
- **目录加载完整且原子**：文件必须是精确头部 `# core_app identity directory 1` 加换行，记录必须包含唯一槽号、一个空格和恰好 16 个 hex 字符及行尾；有效前缀后的垃圾、非法 hex、额外字段、重复槽、超长/截断行、伪装头部、读取或关闭错误均拒绝启动。解析先写临时目录，全部成功后才替换运行目录。只有 `ENOENT` 表示首次运行，`ENOTDIR` 等其他打开错误以 `stage=identity_directory` 拒绝。
- **保存结果可观测**：每 60 tick 的保存现在检查 atomic writer 的 open、write 与 commit。失败分别记录 `event=identity_directory_save result=failed stage=open|write|commit`；已 rename 但目录持久性未知记录 `result=durability_unknown`，完整成功记录 `result=saved`。`identity_directory_save_commit_failure_is_visible` 用目录作为 rename 目标，验证第 59 tick 尚无保存事件、第 60 tick 记录 commit 失败且原目标不变。
- **组裁剪不再绕过**：`prediction_interest_same_group` 与 `world_use_legacy_publish` 在配置创建层互斥，包括同时启用 reliable publish 的组合，因为 legacy 发布没有逐连接过滤。公开头文件同步三维组件 7/11/17、位置数组长度与所有兴趣规则的说明。
- **验证**：普通构建与 ASan 的 `test_core_app_net_transport` 均 125/125，`test_core_app_network` 41/41。新增格式、打开错误、commit 失败、legacy 拒绝与 pending-close 用例均先 RED 后 GREEN；最终 pending-close 用例经再次变异验证。


## 补充（2026-12-01）：迁移时机、重复保存与 legacy 互斥

- **只在认证后迁移**：身份回收只处理刚认证、带 `reclaim_pending` 的连接；当前槽目录已是自己的 `key_id` 时不迁；目录里该 key 的槽都忙时保持 pending，空闲后再迁。共享 psk-env 下同一 `key_id` 的连接不会在会话中途被挪到别人刚释放的槽。
- **保存**：内容与上次提交成功的内容相同时跳过；destroy 时再保存一次。
- **legacy 互斥**：`prediction_interest_radius`、`level_user_interest_radius`、`prediction_interest_same_group` 任一与 `world_use_legacy_publish` 同用都被 create 拒绝。
- **匿名模式**：目录让同一设备回到同一个槽实体编号，其他连接可以据此关联它的各次会话，但读不到 `key_id`。


## 补充（2026-12-01）：本地共享文件系统的多实例身份偏好目录

### 配置与兼容边界

`CoreAppNetTransportConfig` 在 `identity_directory_file` 后新增字段 `identity_directory_shared_file`，命令行对应：

```text
core_app --network --keyring-file PATH \
  --identity-directory-shared-file PATH [其他既有选项]
```

共享路径必须非空且能容纳 `.lock` 后缀；库层和 CLI 都要求其不能与 `identity_directory_file` 同时启用，并要求逐设备 `keyring_file`。共享 PSK 不能区分设备，因此不能替代 keyring。该模式不要求 prediction 或 World replication。未设置共享路径时不分配 `CoreAppIdentityShared`，原 `--identity-directory-file` 的启动读取、60 tick 保存、重连偏好与 trace 完全走原路径。

### 文件模型

共享文件与原单实例“槽到身份”文件是不同格式，二者不会互相读取或改写：

```text
# core_app shared identity directory 1
6465766963653061 1
6465766963653062 1
```

每条记录固定为 16 个小写 hex 字符的非零 `key_id`、一个空格、一个 0..7 的十进制偏好槽和 LF。头部必须精确匹配；空文件、截断行、额外字段、非法 hex、越界槽、重复身份、乱序及超过 1024 条均拒绝。身份按 8 字节无符号字典序严格递增，规范写出保持稳定排序；不同身份允许相同偏好槽。记录只新增，不因断开或本地槽迁移删除或改写。

创建时只有数据文件 `ENOENT` 表示首次使用并产生空快照，其他打开、读取、解析或锁错误拒绝启动。创建成功后文件消失属于 `failed/read`，不能重新解释为空目录。刷新先在 scratch 中完整读取和解析，只有全部成功且最后确认记录仍原样存在时才替换快照；新增身份被接受，删除或修改已知身份返回 `CONFLICT/PARSE`，损坏和失败不会产生部分更新。

### sidecar 锁与原子登记

锁文件是 `<identity-directory-shared-file>.lock`，始终锁定这个稳定 sidecar，而不是会被 rename 替换的数据文件。`break_keyring_lock_try_acquire` 将竞争区分为 `BUSY`、其他获取错误 `FAILED` 和成功 `OK`；BUSY 时不读取数据文件。

新身份登记的锁内顺序为：

1. 打开 sidecar 并非阻塞获取独占锁。
2. 完整重读最新数据文件、严格解析，并确认最后确认快照是新文件的不可变子集。
3. 若身份已经存在，采用磁盘上首次提交的偏好，不写文件；否则把新身份按排序并入最新记录，而不是用旧内存快照覆盖。
4. 合并超过 1024 条返回 `OVERLOAD/WRITE`。容量允许时，经 `PlatformAtomicWriter` 执行 open、write、commit，再检查 unlock 和 close；所有路径都尝试实际清理。
5. 只有最终 `OK` 或 `DURABILITY_UNKNOWN` 写出 `preferred_slot`。提交前失败保持 `changed=false`、目标文件和最后确认快照不变。rename 后 `DURABILITY_UNKNOWN` 表示新内容可见但目录持久性未知；rename 后 unlock/close 失败返回对应 `FAILED` 阶段且保留 `changed=true`，不能把已发生的 rename 伪装成未发生，后续同步必须重读对账。

### 偏好、占用与迁移

文件记录长期偏好，不是连接租约，也不是任何实例的当前占用证明。未知非零 `key_id` 首次认证时以当前本地槽作为候选；并发首次登记由锁内重读保证 first-commit-wins。已知身份暂居其他槽不会改写其记录。

每个服务端仍独立执行本地 8 槽限制。`net_reclaim_identity_slots` 查询偏好后，只有目标通过完整 `net_slot_reusable`——连接键清零、World 已关闭、transition 清空且无 admission pending——才调用 `net_slot_move`。目标被占用或仍在异步关闭时留在当前槽，不抢占；同一偏好槽也不构成跨实例互斥。`net_slot_move` 只迁移本进程的连接和 World 状态，不迁移其他实例状态，也不修改共享记录。

### 周期同步、故障恢复与诊断

新认证槽可立即执行一次 resolve，并把 candidate/pending 挂到该槽。`net_tick` 只在每 60 tick 设置一次同步请求，`net_sync_sessions` 消费时严格按 refresh、pending resolve、reclaim 排列。refresh 非 OK 时本周期跳过 pending 写入；BUSY、FAILED、CONFLICT、OVERLOAD 保留 pending，OK 与 DURABILITY_UNKNOWN 清除。关闭、释放和槽移动分别清理或转移每槽 pending/candidate，避免旧连接状态泄漏到新连接。

共享目录失败不改变 TLS/AUTH 结果，也不强制断开已认证连接。锁释放或父目录恢复后，后续周期从最新磁盘状态重读并继续；损坏或冲突刷新继续使用最后确认快照，不用未确认内容替换。共享对象只在 reactor 已停止且全局 AUTH 已清除后销毁，停止超时或 AUTH 清理失败时保留其生命周期。

`event=identity_directory_shared` 记录 result、stage 和 operation；恢复事件使用 `result=recovered` 并保留实际 `outcome`。相同持续失败不重复刷 trace，首次失败、失败元组变化、恢复及 durability unknown 会记录。停止时 `event=network_identity_shared_stats` 输出 busy/conflict/overload/failed/durability_unknown/saved/loaded/recovered 八项实际 API 计数。两类诊断均不包含 key_id、PSK、keyring 内容或环境变量值。

2026-12-01 最终普通全量、ASan+UBSan focused、TSan 库级和命名/兼容结果见 `docs/Implementation_Status.md` 同日条目。Windows 原生多写者与真实 TLS、跨机器目录服务、跨实例状态交接和历史身份回收仍未交付。


### 共享目录终审修正（2026-12-01）

- 初始 `ENOENT` 产生的空快照携带独立的首次创建许可。首次 BUSY 或 rename 前 open/write/commit 失败不会消耗许可，因此后续 60 tick 周期在文件仍缺失时 refresh 为 OK，并继续执行 pending resolve；其他 refresh 失败依旧跳过本周期的 pending 写入。成功打开数据文件或成功 rename 会消耗许可。
- 许可消耗后，无论已确认的是 header-only 还是非空文件，后来删除都使 refresh 和 resolve 返回 `FAILED/READ`，不创建文件、不改变最后确认快照。真实 RingClient 用例覆盖无文件首次 BUSY 和原子 write 故障后的下一合格周期恢复；模块用例分别覆盖两种删除。
- create、refresh、resolve 的 sidecar 打开统一经过 `shared_open_sidecar`。POSIX 使用 `O_NOFOLLOW|O_CLOEXEC`、0600 和锁前 `fstat` 普通文件检查；Win32 使用 `_O_NOINHERIT`，并在同一 OS handle 上要求 disk 文件、通过 `FileAttributeTagInfo` 拒绝目录/reparse point/device。异常 sidecar 在数据读写前返回 `FAILED/OPEN`。Windows 运行仍未验证。
- 全零 `key_id` 只在认证时记录一次 `FAILED/WRITE`，不再设置 pending；延长 120 tick 的回归以 stop stats 要求失败总数保持 1。BUSY/FAILED 锁状态和有效后关闭 fd 的通用失败也已补测；有效记录前缀后的 malformed tail 刷新保留两条旧记录。
- 普通 focused 复验：共享目录 26/26、transport 135/135、锁 5/5。完整验证与 RED/GREEN 证据见 `docs/Implementation_Status.md` 同日终审条目及最终修复报告。


### Win32 sidecar no-follow 终审修正（2026-12-01）

上文终审修正中 Win32 以 CRT `_open`/`_get_osfhandle` 再检查 target attributes 的描述由本补充取代。CRT `_open` 可以跟随指向普通文件的符号链接，post-open `FILE_TYPE_DISK` 和 reparse 检查因此不足以建立 no-follow 边界。

create、refresh、resolve 仍只经 `shared_open_sidecar`。Win32 现在先用 `MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS)` 转换既有有界 UTF-8 路径，失败在数据 I/O 前返回 `FAILED/OPEN`；再以 `CreateFileW` 配合 `OPEN_ALWAYS`、读写访问、读写共享和 `FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT` 打开 reparse point 本身。只有该 HANDLE 通过 `FILE_TYPE_DISK`、成功的 `FileAttributeTagInfo` 查询以及 DIRECTORY/REPARSE_POINT/DEVICE 排除后，才用 `_open_osfhandle` 转为 fd 并复用原非阻塞 `BreakKeyringLock`。验证或 fd 转换失败关闭 HANDLE；成功转换后由 fd 拥有 HANDLE，既有 `_close` 是唯一关闭入口。

POSIX 的 `O_NOFOLLOW|O_CLOEXEC`、0600、`fstat` 普通文件检查与既有清理行为不变。新源码合同只检查上述 helper 的 Win32 分支，并先在旧实现得到预期 RED；Zig 0.16.0 的 x86_64-windows-gnu C11 实际源编译在全部警告视为错误时通过。普通、ASan+UBSan、TSan、两个真实场景、10 项合同及 530 项普通全量的实际计数见 `docs/Implementation_Status.md` 同日条目。Windows 原生运行仍未执行，不能把该编译与 Linux 场景结果写成 Windows 安全验收。

### 补充（2026-12-02）：共享身份目录数据文件

`--identity-directory-shared-file` 的数据文件在 POSIX 上以非阻塞方式打开，并且必须是普通文件。FIFO、目录或设备文件会使 refresh/resolve 返回 `FAILED/READ`，transport 保留上次快照，并按现有规则在下一个 60 tick 周期重试，不会卡住 owner 线程。`fuzz_core_app_identity_shared_smoke` 现在要求种子被接受、且至少接受一个变异输入，否则判失败。


## 补充（2026-12-03）：远程身份目录的真实多进程、恢复与缓存 Fuzz 验收

### 场景入口与 RED

`test_core_app_network_identity_directory_remote` 和 `test_core_app_network_identity_directory_recovery` 均由 `engine/tests/test_core_app_identity_directory_remote.py` 驱动，CTest 标签为 `network;snowflake;core_app;identity_directory`，各限时 180 秒。缓存入口为 `fuzz_break_identity_directory_cache`，另有 `fuzz_break_identity_directory_cache_smoke`。

先重新生成 `build-aoi-net`，`ctest --test-dir build-aoi-net -N -R '^test_core_app_network_identity_directory_(remote|recovery)$'` 明确列出 2 项而非空匹配。场景占位分别因 remote preference/recovery revision 断言尚未实现而退出非零，CTest 为 0/2、退出 8；缓存目标实际编译后因独立参考模型尚未实现退出 1。没有把旧可执行文件或零匹配当作 RED。

实际构建使用既有 Task 5 证书生成器和真实 Task 8 可执行文件：

```sh
cmake --build build-aoi-net -j2 --target \
  core_app_identity_directory_test_certs core_app_identity_directory \
  core_app_identity_directory_test core_app test_core_app_net_client \
  fuzz_break_identity_directory_cache
ctest --test-dir build-aoi-net --output-on-failure \
  -R '^test_core_app_network_identity_directory_(remote|recovery)$'
./build-aoi-net/fuzz_break_identity_directory_cache --seed 97 --iterations 20000
```

GREEN 为 2/2、0 失败，联合运行 24.29 秒；remote 9.52 秒，recovery 14.76 秒。直接相关的 store/store_process/server/cache/client/Remote/transport/wire/adapter/session/TLS、既有 shared-identity、loopback/World 和 fuzz smoke 共 20/20 通过，0 失败，51.46 秒。

### remote 的进程拓扑与 trace 断言

一个正式 `core_app_identity_directory` 先以 `--initialize` 和独立存储启动；core A、core B 是先后运行的两个正式 `core_app` 进程，设备则是多个独立 `test_core_app_net_client ... world-slot EXPECTED_SLOT HOLD_FILE` 进程。目录与 core 之间是真实 mTLS FULL/RESOLVE；目录与 core 不共享 SessionManager 或进程全局 AUTH 域。core 与设备之间实际执行 TLS、AUTH v2、World FULL/delta 重建，槽结论来自客户端 World 组件 9/10，而非目录文件推断。

严格顺序如下：

1. core A 中 B 占本地槽 0、C 占 1、A 占 2，每个均取得匹配的 `.initial` 与 `.ready`；持久化首次形成 revision 3、A→2，B→0、C→1。随后释放并回收三个设备和 core A。
2. core B 中 D 占 0、B 占 1、C 占 2。A 的持久化偏好仍为 2，但本地首个 World 必须是槽 3；只有 `.progress` 保持 A/槽 3 且至少 72 包后才释放 C。C 完全退出后，A 的 `.ready` 必须为槽 2，`.initial` 不得从 3 改写。
3. 目录最终为 revision 4；A→2、D→0，且 B/C 继续保存首次提交的 0/1，不被第二实例的本地 1/2 覆盖。所有剩余 HOLD_FILE 在 `finally` 中释放，所有子进程按 terminate、5 秒等待、必要时 kill 回收；正式 core 和目录自然/优雅退出后 port file 均不存在。
4. core A/B 的 trace 都要求 `listening tls=1 auth=v2`、实际认证设备数分别恰为 3/4，远程 `resolve_ok` 分别恰为 3/1，且无 content conflict、capacity terminal 或 protocol failure。过滤 `network*`、`keyring` 与 `identity_directory_remote` 后，两个实例的其余 COREAPPTRACE 均与同一固定场景离线运行逐行相同，证明目录和设备流量没有改变非网络模拟。

`world-slot` 的参数与报告格式未变。新增 `<HOLD_FILE>.progress` 是测试专用控制文件：存在时才在 HOLD 期间继续 ACK/重建 World 并更新 `.progress`，用于证明宕机期间已认证设备仍在推进；不存在时保留旧的等待行为。

### recovery 的提交、重试与容量终态

恢复分成三个短的真实 core 阶段，避免 10000 帧固定场景在较慢目录恢复前自然退出：

- **post-commit/pre-response**：仅测试编译域的 `core_app_identity_directory_test --test-crash-after-commit` 在 A/candidate 0 的 durable commit 后、响应前 `_exit(70)`。存储必须成为 revision 1、A→0。替代正式目录以同端口、同存储启动后，原 Remote operation 使用同 candidate 重试；必须出现第三个事件顺序所要求的 degraded→resolve_ok→recovered，revision 仍为 1，随后运行期 `snapshot_ok` 证明 FULL 已收敛。该 core 停止统计为 `resolve_ok=1 snapshots=2 reconnect=1`，无 protocol/content 错误。
- **运行期中断与正常重启**：A 已从存储命中，B 的真实新提交使测试目录 `_exit(70)`。A 保持已认证连接，`<HOLD_FILE>.progress` 开启后必须看到严格增加的 World 包；随后 B 以 candidate 1 重试，revision 2 不得再次增加，恢复后再次 FULL。该 core 同样为 `resolve_ok=1 snapshots=2 reconnect=1`，最终 A→0、B→1。这里的“正常重启”指重启正式目录二进制并复用 durable store；故障注入符号仍只在测试目标。
- **capacity terminal**：目录停止后，夹具按公开格式和独立 SHA-256 构造合法、排序的 1024 记录存储；随后仍由真实目录解析并通过 mTLS 提供 FULL。新 D 得到 CAPACITY_FULL，core 锁存一次 `capacity_terminal`，D 的 World 连接继续有效。普通目录停止/重启后，恢复同步不新增设备 pending/resolve，停止统计为 `resolve_ok=0 capacity_terminal=1 connections=2 reconnect=1`。既有 Remote 直接测试另行核对终端集合跨刷新/重启的有界性。

为消除不限速 10000 帧与网络退避之间的宿主机速度竞态，驱动只在故障已发生或目录替换所需的调度边界使用 SIGSTOP/SIGCONT；运行期 World 增长断言始终在 core 已恢复执行的窗口内完成。清理会先 SIGCONT 所有暂停子进程，再执行统一终止序列。日志、trace、报告均在各自 WORK_DIR；自动扫描拒绝 PSK、`CORE_APP_TEST_PSK` 标记和私钥文本。

### 缓存独立模型与变异覆盖

`fuzz_break_identity_directory_cache.c` 的参考实现独立序列化 `BRIDIR1` 并调用 SHA-256，维护严格排序的不可变身份映射、base 记录和 overlay revision。每个用例执行空 FULL bootstrap、1..4 个有效 RESOLVE、合法部分或完整 FULL、一个变异以及最终覆盖 FULL。模型逐条核对 lookup、base hash/epoch/revision/count 与 overlay 数；所有拒绝操作要求整个 cache 逐字节不变。overlay 只有在合法 FULL 确实覆盖对应记录后才允许减少，缺 base/已到期 overlay 的 FULL 必须为 CONFLICT。

固定 seed 97、20000 次退出 0，实际计数为 `valid_full=60000 valid_resolve=50126 truncation=3334 wrong_epoch=6667 wrong_revision=3333 wrong_hash=3333 missing_record=3333 overlays_reduced=50126`。变异包括线协议截断、错 epoch、错 revision、错 hash、缺确认记录和错 epoch RESOLVE；没有通过放宽模型取得绿色。

### 平台与警告边界

本节结果来自 Fedora Linux x86-64 的普通 `build-aoi-net`，不是 macOS 或 Windows 运行证据。完整平台步骤与 2026-12-03 的未执行原因见 `docs/testing/cross_platform_matrix.md` 同日条目。Windows 只规划为 POSIX 目录的原生客户端，不作 Windows 目录服务端或强持久性声明。

构建仍只有既有 vendored Lua `loslib.c:174` 的 `tmpnam`/`mkstemp` 链接警告。没有运行或宣称 full-process TSan 通过：既有 Fedora GCC 16/glibc 2.44 限制是在 Lua longjmp CHECK 处以 66 退出，该限制与本普通构建结果分开保留。


### 提交前全套件实据（2026-12-03）

执行 `cmake --build build-aoi-net -j2`、显式 `cmake --build build-aoi-net -j2 --target fuzz_break_identity_directory_cache`，随后仅一次提交前 `ctest --test-dir build-aoi-net --output-on-failure -j2`。结果为 567 项注册、563 项实际执行通过、0 失败、4 项既有条件 skip、0 个意外 Not Run，总测试时间 448.00 秒；完整命令（含构建）本地日志耗时 453.573 秒。skip 仍为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。所有非 skip 项均实际执行，包括两个新进程场景和新 cache fuzz smoke。日志为 `build-aoi-net/task9-full-precommit.log`，其中既有 Lua `tmpnam`/`mkstemp` 警告出现 6 次，没有被隐藏或改为其他诊断。


### existing-key 诊断补强（2026-12-03）

首次把已有-key RESOLVE 的响应改为后到 candidate 时，remote 场景一度未判红；根因是 core B 的初始 FULL 已覆盖 A，正常运行只发生 cache lookup，不能覆盖该服务分支。没有将这次运行计为变异通过。现有 `test_core_app_net_client` 因此新增独立 `directory-resolve EXPECTED_SLOT CANDIDATE_SLOT CA CERT KEY` 诊断模式（world-slot 参数不变）：先真实 mTLS bootstrap FULL，确认 A 已是槽 2，再以 candidate 3 发送同 key RESOLVE，严格检查 preferred=2、原 revision/epoch/key/correlation。remote 在该探针前后均要求 revision 4 不变。目标补入该 client 既有依赖的 `src/platform/time.c` 和 `_POSIX_C_SOURCE=200809L`，没有新增库依赖。最终变异重跑及补强后的全套件结果另见任务报告；本节不把中间一次旧二进制运行当作生产 RED/GREEN 证据。

补强后重新执行相同完整构建和全量 CTest，结果仍为 567 registered、563 执行通过、0 failed、4 个同名条件 skip、0 个意外 Not Run；CTest 446.66 秒，完整命令 456.903 秒。remote（含 existing-key probe）8.88 秒，recovery 13.72 秒，cache smoke 实际执行通过。日志为 `build-aoi-net/task9-full-precommit-strengthened.log`，既有 Lua 警告仍为 6 次。该次是上述变异暴露覆盖缺口后的重新验证，不覆盖或改写前一次 448.00 秒记录。


## 补充（2026-12-03）：恢复验收的请求级证据

Task 9 fix round 1 在既有 `CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING` 域加入 `--test-request-journal PATH`。该选项的解析、路径字段、写入函数和 setter 全部受同一宏保护；正式目录以 usage/2 拒绝此选项，正式二进制不含选项文本或 journal 符号。测试目录在有效、当前 epoch 的真实 RESOLVE 进入 store 前写入一行 `resolve <16 位小写 key_id> <candidate>`。路径使用既有有界复制，行缓冲为 32 字节，文件为无缓冲写入；每个进程使用 WORK_DIR 中独立文件，崩溃和重启不互相覆盖。日志不含 PSK、私钥或证书内容。

两个恢复阶段分别要求原始/重试 journal 都恰有一条相同 key+candidate：A=0 与 B=1。驱动在崩溃时记录 core trace 字节偏移，恢复后要求该偏移后的首个 `resolve_ok` 位于首个 `recovered` 之前；若 `recovered` 先出现或只伴随 snapshot/unchanged，则立即失败，并把两个绝对偏移写入 `*.recovery-order`。容量阶段要求初始目录恰有 D/candidate 0 一条，重启目录 journal 为空，因此跨进程线上总数恰为 1，而不是仅依赖 pending/terminal 统计。

新断言先在既有测试目录上因缺少 journal 接口得到 recovery RED（退出 2、CTest 退出 8），实现后两场景 2/2（23.99 秒）。另将 resolve_ok 诊断故意改写为 unchanged，recovery 以 `recovered without a preceding post-crash RESOLVE` 判红，证明 snapshot/unchanged-only 不能满足顺序断言；恢复后重新通过。cache fuzz seed 97/20000 与 12 项直接相关回归均通过。上述证据仍只属 Fedora loopback，不改变外部平台 NOT RUN 边界。

### 补充（2026-12-03）：level 用户兴趣半径为 0

不传 `--level-user-interest-radius` 时 `level_radius` 为 0，物理位置完全不参与裁剪：非 live 或任意远的 level 用户仍会出现在他人的预测视图中，只有 `--prediction-interest-radius` 的整数半径和同组规则生效。CLI 拒绝显式传 0，所以这只在该选项缺省时出现。该语义由 `level_user_interest_zero_radius_does_not_cull_by_physics` 钉住。


### 2026-12-03 终审修复：运行中恢复、bootstrap 期限与并发首登记

- rename 后持久性未知现在由后续有效 RESOLVE 在目录服务 owner 线程触发恢复；每个请求最多调用一次既有 `store_recover`，仍要求可见字节与 pending 完全一致并重新 durable commit。重提交失败、旧内容或合法第三方内容均保留 pending；SNAPSHOT 在恢复前只含 last_confirmed。服务级回归还覆盖了首响应 drain、新 correlation、原 candidate、不同新身份及恢复后 revision 1。
- bootstrap 的 TCP/TLS/request 检查改用各自 attempt 开始时的 5000 ms 总预算剩余量，不再继承运行期 2000 ms 期限。fake-clock 证明 2500 ms 初始 FULL 单连接成功、5000 ms 边界 TIMEOUT 且输出不变；运行期 2001 ms 超时不变。独立目录进程被 SIGSTOP 到 fake 2500 ms 的 core 接线测试，在开始和 2001 ms 两次确认 core listener 连接失败且 port file 不存在。
- 独立目录服务新增 initialization、lock、read、commit、recovery、response_send、stop 的阶段/结果计数和变化限流事件。standalone 在正常及失败收尾打印最终计数；stop timeout 保留对象与锁，后续成功停止另计。回调同步运行于 owner 调用路径，CLI 默认值未增加新选项。
- 新 `test_core_app_network_identity_directory_concurrent` 使用同一目录及两个同时存活的正式 core_app。两个设备进程对同一未知 A 分别形成 initial slot 1/2；目录从已有三条记录的 revision 3 只增至 4，A 只有一条 durable 记录，两个 World 报告随后采用同一实际胜者并继续推进。测试专用 `world-slot` 的 expected=8 仅表示等待 `<HOLD_FILE>.slot` 给出动态偏好，不是产品协议或 CLI 扩展。

本轮 `build-aoi-net -j2` 的 store/store_process/server/wire/client/cache/Remote/transport/adapter/session/TLS 与 remote/recovery/concurrent 共 15/15 通过（24.08 秒）。并发正确实现一次实测 durable A=1，两份 initial 为同一 key 的 1/2，两份 ready/progress 均收敛到 1；故意让已有 key 响应采用后到 candidate 的另一次运行中 durable A=2，core A 客户端退出 1、场景判红。该结果只是 Fedora 本机 loopback，不是跨机器、sanitizer 或 CI 结论。


## 补充（2026-12-03）：远程身份目录最终实现与三项真实场景收口

### 默认兼容、缓存与 core 生命周期

远程目录是显式 default-off 模式：只有配置六个对应 CLI/config 字段中的远程字段时才进入完整性校验，address/port/CA/client cert/key 必需，server-name 可选；未配置时不创建 Remote、目录 socket、SSL_CTX、缓存或新增 trace，既有本地目录和设备路径不变。模式要求 `--network`、逐设备 keyring，排斥共享 PSK 与两个既有本地目录选项。

客户端只让完整且通过 epoch/revision/hash/规范记录校验的 FULL 替换 base，RESOLVE 只合并对应当前 generation/correlation/key/请求形状的 overlay。同 epoch 不允许 revision 回退，同 revision 必须 hash 和规范记录一致；更高 revision 的 FULL 必须保留全部不可变 base 记录，并覆盖所有 `overlay.revision <= full.revision` 的 key/value，否则整份拒绝。接受 FULL 只清除已覆盖 overlay，较新 overlay 保留并迫使下一次 SNAPSHOT 使用 FORCE_FULL；UNCHANGED 仅在完整 base、无未合并 overlay、未强制 FULL 且三元组完全一致时接受。错误、超时、容量满、断线、旧 generation/correlation 均不清空或改写旧缓存；epoch 改变或内容分叉进入停止新请求的内容冲突状态。

调度以 **8/8/1/1024** 为明确边界：8 个本地槽、最多 8 个身份 RESOLVE 和 1 个 SNAPSHOT 待处理，overlay 也最多 8 项，线上最多一个 outstanding；连续发送 8 个 RESOLVE 后必须让已到期的 SNAPSHOT 先发，目录最多 1024 条记录。运行期连接与请求期限各 2000 ms，冷启动则是共享的 5000 ms 总预算；初始 FULL 必须早于设备 AUTH 安装、core acceptor bind/listen 和 port file 发布。2500 ms 初始 FULL 已验证单连接成功，5000 ms 边界保持失败且输出不变，2001 ms 前实际 core listener 连接失败且无 port file。

迁移只在目标通过 `net_slot_reusable` 后调用 `net_slot_move`，目标占用或异步关闭未完成时不抢占。close/release 在清 key/session 前以相同 key+session 调用 Remote cancel；旧响应可以按不可变内容规则合并缓存，但不能完成新 session 的 watch、清其 pending 或触发迁移。目录故障不绕过设备 TLS/AUTH，也不停止本地 tick/World；stop timeout 保留 Remote/reactor，正常停止后才销毁。standalone 的 initialization、lock、read、commit、recovery、response_send、stop 诊断累计每次结果，持续相同结果只按变化发事件；日志不含 key_id、凭据、证书/私钥内容或配置路径。

### remote：两个先后运行的 core 与不可变首次偏好

进程拓扑是一个正式独立目录、先后运行的正式 core A/core B，以及分别连接所属 core 的独立 `world-slot` 设备进程；core A 与 B 不是本场景中的同时存活进程。目录↔core 是真实 mTLS FULL/RESOLVE，设备↔core 是真实 TLS+AUTH v2 和 World FULL/delta，槽结论来自客户端重建 World 的组件 9/10。

1. core A 的 B=0、C=1、A=2 均从 initial 到 ready；存储首次达到 revision 3，保存 A→2、B→0、C→1，随后三个设备和 core A 完整退出。
2. core B 的 D=0、B=1、C=2。A 的持久偏好虽为 2，但 initial 必须为本地槽 3；`.progress` 在槽 3 达到至少 72 包后才释放 C，C 完全关闭后 final ready 为 2，initial 记录不被改写。
3. 最终 revision 4、四条记录：A→2、D→0，B/C 仍为第一次提交的 0/1，而不是第二 core 的 candidate 1/2。额外 existing-key 真实 mTLS 探针以 A/candidate 3 请求，必须返回原偏好 2 且 revision 4 不变，证明 first-commit-wins。
4. core A/B 认证设备数分别为 3/4，remote resolve_ok 分别为 3/1，无 content conflict、capacity terminal 或 protocol failure。剔除 `network*`、`keyring` 与 `identity_directory_remote` 后，两份 COREAPPTRACE 均与同一固定场景的离线运行逐行相同。

### recovery：提交判账、同 candidate 重试与容量终态

每个阶段均由独立正式 core_app、独立目录进程和独立设备进程组成。目录的 crash/journal 阶段使用包含同一生产 server/store 源码的 `core_app_identity_directory_test`，测试编译域选项只用于确定性 crash 和请求 journal；正式可执行程序对这些选项的拒绝另行验证，不能把测试程序写成正式二进制证据。

- **commit 后、响应前崩溃**：A/candidate 0 的目录在 durable commit 后 `_exit(70)`，磁盘为 revision 1、A→0。同端口/同存储重启后，原 Remote 以相同 key+candidate 和新 correlation 重试，A initial/final 均为 0，revision 保持 1；原/重试目录 journal 各恰有一条 A/0。崩溃偏移后的首个 `resolve_ok` 必须早于 `recovered`，随后 FULL `snapshot_ok`；只用 snapshot/unchanged 不能满足该顺序。
- **运行期中断与普通重启**：A→0 已确认，B/candidate 1 的真实新提交触发目录 exit 70；目录不可用期间 A 保持认证并在槽 0 取得严格增加的 World progress。重启后 B final 为 1，revision 2 不重复增加，原/重试 journal 各恰有一条 B/1，同样满足 resolve_ok→recovered→FULL。
- **capacity terminal**：以公开格式和独立 SHA-256 构造合法 1024 记录存储，真实目录完成解析并提供 mTLS FULL。D/candidate 0 留在本地槽 0 而不取得 durable 偏好，产生一次 CAPACITY_FULL/capacity_terminal，revision 1024 不变。普通停止/重启后，初始目录恰有一条 D/0 线上 RESOLVE，重启目录 journal 为空，pending 与 capacity_terminal 事件均不再次增加；因此“跨重启零重试”由实际线上请求证明，而不是只看终态统计。

rename-after-unknown 的 **pending 不发布** 是另一项真实 server handler/store 服务级证据：首提交返回 RETRY_LATER 后，SNAPSHOT 只能看到 last_confirmed，重提交失败、换身份或新 correlation 均不得提前发布 pending；可见旧内容或合法第三方内容必须冲突且不被覆盖。恢复 pending 原字节后，只有相同 key+candidate 的 identical-byte durable recommit 才能发布原偏好。该项不是物理断电或跨机器证明。

### concurrent：两个同时存活 core 的并发首登记

一个正式目录下同时启动正式 core A 和 core B，二者在整个竞争期间都保持运行。A 核先以 B 占槽 0，B 核先以 C=0、D=1；等待磁盘基线严格达到 revision 3、记录 B→0/C→0/D→1 后，再同时启动两个连接同一未知 A 的独立设备。A 核的 target initial/candidate 为 1，B 核为 2，两个 initial 都绑定相同 key。

目录只能从 revision 3 增至 4 恰好一次，最终恰有四条不同记录且 A 仅一条，durable winner 只能是 1 或 2；这就是 first-commit-wins。测试以原子控制文件把实际 winner 交给两个测试设备，两端 ready 必须都等于 winner，并各自继续取得严格增加的 World progress，最终 revision/记录集合保持不变。若 winner 为 1，先释放 B 核占槽 1 的 D 并等待异步关闭，迁移仍不得抢占。正确实现的一次运行 durable A=1、两端 ready=1；把已有 key 响应改为后到 candidate 的变异运行 durable A=2，使 candidate 1 的一端退出 1、CTest 判红，拒绝 later-candidate-wins。

以上 remote/recovery/concurrent 全部只是 **Fedora 本机独立进程 loopback**。最终普通 focused 16/16 与 ASan+UBSan focused 13/13 均包含三项场景；TSan focused 10/10 不包含真实 core_app/Lua 进程。未发生物理 Fedora↔macOS、Windows→POSIX 或 CI 执行，完整结果和外部阻塞见 `docs/testing/cross_platform_matrix.md` 同日追加。


## 补充（2026-12-03）：`b9e01021` 的 CI 实际收据与目录覆盖边界

本节只追加提交 `b9e0102142aec6435c0da75bf7c8e4d14a450bb7` 对应的实际 GitHub 结果，不改写此前“未推送/CI PENDING”的历史时点。新收据文档提交自身的 run/result 不在此预写。

- **主 CI**：[run 47095677874](https://github.com/konyka/break/actions/runs/47095677874) 的 head 为 `b9e01021`，completed/success；共 28 个 job，25 success、3 个条件 skip、0 failure、0 cancelled。三个 skip 为 `lane-gpu-runtime-windows-d3d12`、`lane: proton compatibility`（仅参考）和 Steam Deck / Linux Wayland real-GPU Vulkan benchmark。相关成功 job 包括 macOS native Metal `144215874770`、macOS Cocoa+MoltenVK `144215874481`、Linux GCC TSan `144216289821`、Linux GCC ASan+UBSan `144216289935`、Windows Clang ASan `144215874882` 和 Windows MinGW `144215874568`；它们只证明各自既有范围，不能推断每个 job 都运行了新的目录客户端测试。
- **macOS Snowflake 目录覆盖仍未执行**：job `144215874406` 仅为 job-level success。私有 Snowflake 访问门控不可用，因此钉版依赖 checkout、安装、configure、build、24 个 focused、3 个身份真实进程步骤和 wire/cache 两个 fuzz 步骤全部 skipped；只有 Record unavailable dependency boundary 成功。`f10a53b1` 的新覆盖已存在，但实际状态是 **UNAVAILABLE / not executed，不是 PASS**，29 个目标和 24+3+fuzz 门禁没有取得运行证据。
- **Windows 与兼容通道**：windows-d3d12 run `47095677601` 在 `b9e01021` 上 completed/success，job `144215872538` 完成 build、headless+contract、WARP floor/push-offset、Agility 与 artifact 步骤；它未启用新的 Snowflake 身份客户端，不是 Windows 原生目录客户端证据。proton-d3d12 run `47097914134` completed/success，job `144223700332` 完成 install/contract/receipt/upload，只证明兼容通道，不是原生 D3D12 或目录客户端证明。首次本地 `gh watch` 遇到 API EOF 时该 run 仍为 in_progress；重试正常完成，这是本地 API 读取中断，不是 workflow failure。
- **QUIC 私有依赖边界**：run `47095677579` 在 `b9e01021` 上 completed/success，job `144215873008`；Snowflake 私有依赖不可用，四个 weak-network 场景均 skipped，记为 **UNAVAILABLE**，不记为场景 PASS。

直接外部主机仍为 NOT RUN。macOS 与 Windows 最新脱敏 verbose 诊断都只证明 TCP 已建立，随后在未收到远端 SSH banner 时连接关闭、rc=255；KEX/auth 未开始，未报告 host-key failure。没有发送凭据，也没有 archive、远端构建/测试或进程，不能据此推断认证或主机密钥结论。物理 Fedora↔macOS 和 Windows→POSIX 目录验证仍待执行，本机 loopback 与上述 CI 结果均不能替代它们。


## 补充（2026-12-04）：远程身份目录加固、证据更正与并发夹具复验

### 协议、TLS 与 core 接线

`8a3104af` 要求所有状态的 SNAPSHOT 响应都使用非零 epoch，零 epoch 的初始 SNAPSHOT 请求例外保持不变；INVALID/CAPACITY_FULL 不再被当作可重试状态，cache 分别映射 INVALID/CONFLICT，并经 Remote 既有入口进入 content conflict。只有 RETRY_LATER 保留原 cache、backoff 和后续 SNAPSHOT 重试。`5b938a6c` 将 FULL 的非零 epoch 准入下沉到共享 validator，直接 bootstrap 空 cache/已有 base 与 apply_snapshot 都拒绝零 epoch 且原 cache 逐字节不变。

`cbd82562` 在 READY 的真实 `SSL_read`/`SSL_get_error` 路径中把 `SSL_ERROR_SSL` 送入既有 `directory_fail(TLS_FAILED)`：当前 generation 的 FAULT/DISCONNECTED 和 `tls_failures` 只记一次，connections/reconnects、timeout、protocol、clock 计数不变；干净 EOF 和其他 socket 错误保持原分类。测试观察缝只在 `BREAK_NET_TESTING`，正式库与 core 不导出它。

`2eb12132` 的实际生产修正只有 `break_net_selected_registry` 对 NULL reactor/registry 回退默认 registry；其余多为测试和证据补强：

- wrong-server-CA 用例只改变客户端信任 CA，保留服务端信任的 client cert/key；独立 wrong-client-cert 用例则使用正确 CA、只换客户端 cert/key。两者均真实执行 mTLS bootstrap，要求 TLS_FAILED、revision/resolve_ok 为零，不再用双变量夹具冒充单一 CA 验证。
- 异步关闭测试在 target 的 World transition/admission 仍 pending 时连续 pump，source slot/key/authenticated/world_open 均不动；只有 drain 完成关闭后才允许迁移到偏好槽。
- default-off 用例直接检查默认 registry、四个目录消息未混入、CORE_SNAPSHOT/WORLD_CONTROL schema、World 未创建，以及既有 listening 与全零 network_stats 的完整 trace；未改变生产默认值。
- core 接线以真实 TLS+AUTH v2、当前 generation/correlation 和实际 wire 响应覆盖 CAPACITY_FULL、CONTENT_CONFLICT 与临时 OVERLOAD。前两者清 watch/pending 且不反复请求；OVERLOAD 保持 core pending，释放一个既有 watch 后才建立新 operation。
- `97025450` 在测试 view 中直接读出真实 `reclaim_pending`：响应前为 true，CAPACITY_FULL/CONTENT_CONFLICT 首次处理后及后续四 tick 均为 false。CONTENT_CONFLICT 专用 skip-clear mutation 实际判红，不再以 Remote 聚合计数或限频 trace 代替 core slot 证据。
- cache fuzz 在非空 base 后执行合法新键 RESOLVE，并对已确认 key 构造同 epoch、当前 revision、不同 preferred_slot 的响应；后者必须为 CONFLICT，reference 与整个 cache 都保持不变。最终 `post_base_resolve=20000 changed_preference=20000`，不是空覆盖。

agent-622 的整分支终审无 Critical/Important，Ready to merge Yes。其唯一 Minor 由 `f316a1e4` 修复：独立 wire fuzz reference 同样拒绝零 epoch 响应，五种状态都有确定性 model-agreement 和非零 epoch 正控制，`zero_epoch_coverage=5`；复审 clean。

### lone-port 0 的证据更正

旧结论若写成“基线存在单独 port 0 绕过”是不准确的。基线 `parse_frames` 在数值分支中已有 `parsed == 0u` 拒绝，端口解析先调用它，因此单独 `--identity-directory-port 0` 在新局部 guard 之前就以 usage 2 和既有 `requires 1..65535` 消息退出。

当前显式 `port == 0u` 仅为局部可读性保留。新 lone-port 用例是对既有行为的 characterization；提交后删除该局部项仍通过，属于 **equivalent mutation**，不是产品功能验收失败，也不是可以隐瞒的缺失 RED。没有为制造失败而修改通用 parser 或其他无关语义。

### 并发夹具的中间 ASan RED 与最终修正

第一轮最终矩阵的普通 focused/full 已通过，但 ASan focused 停在 **14/15**：concurrent 的实际报告为 D initial=0、C initial=1，C 因固定 expected=0 退出。旧驱动连续启动 C 和 D 后才等待任一 ready，D 可先完成 TLS+AUTH v2 并占槽 0。这是夹具认证顺序竞态，不是目录 first-commit-wins 生产缺陷；该中间 RED 保留，不被最终绿色覆盖成“从未失败”。

`3456084a` 只调整测试驱动：启动 C 后，必须等其 `.initial/.ready` 都确认 slot 0，才创建 expected slot 1 的 D；没有 sleep、重试或放宽 expected。为让序列化后的两个 core 活到全部最终断言完成，仅 concurrent 使用 **40000 帧**有界场景，remote/recovery/offline 的默认 10000 不变。两个 core 仍同时存活并自然退出，保留最终 trace、统计和 port-file 清理；A initial/candidate 1/2、revision 3→4 恰好一次、唯一 durable A、两端动态 winner 收敛及后续 progress 全部保留。独立评审认定该修正 clean。

最终普通/ASan concurrent 各连续 3/3 通过，最终完整矩阵为普通 focused 16/16（36.64 s）、全量 568 项中 564 执行通过加四个既有 skip（462.16 s），ASan+UBSan 15/15（64.01 s），TSan 10/10（9.43 s），无 sanitizer/leak 诊断。精确 fuzz 计数和外部边界见跨平台矩阵同日追加；这些仍是本机证据，不是物理跨机器或新 hardening HEAD 的 CI PASS。


## 补充（2026-12-04）：`301e1cc7` 的加固 CI 实际收据

本节所有 run 均属于 `301e1cc713ac3409f887dff1ec835c7de4772eb2`，与此前 `b9e01021` 的 run 及其后 `0a74d975` 文档提交严格区分。新收据文档提交自身的 CI 不在此预写。

- **主 CI**：[run 47162336137](https://github.com/konyka/break/actions/runs/47162336137) completed/success，共 **28 jobs = 25 success + 3 conditional skipped，0 failure，0 cancelled**。三个 skip 为 `lane-gpu-runtime-windows-d3d12`、`lane: proton compatibility`（参考项）和 Steam Deck / Linux Wayland real-GPU Vulkan benchmark。该 run 实际包含并通过当前源码的既有测试范围，但不能据此推断每个 job 都启用了 Snowflake 目录测试。
- **macOS Snowflake 覆盖仍未执行**：job `144452969593` 仅为 job-level success。私有依赖访问不可用，钉版 checkout、install、configure、build、24 项 focused、remote/recovery/concurrent 三项真实身份场景及 wire/cache fuzz 全部 skipped；只有 `Record unavailable dependency boundary` 成功。29-target/24+3/fuzz 覆盖已经配置，但实际状态为 **UNAVAILABLE / not executed，不是 PASS**。
- **Windows**：windows-d3d12 run `47162336083` completed/success，job `144452969978` 完成全部 build、headless+contract、WARP floor/push-offset、Agility 和 artifact 步骤。该工作流仍在 Snowflake 目录客户端范围之外，不能写成 Windows 原生目录客户端证据。
- **兼容通道**：proton-d3d12 run `47166323246` completed/success，job `144467284119` 完成 install/contract/receipt/upload；这只是兼容性证据，不是原生 D3D12 或目录客户端证明。
- **QUIC 未触发**：本提交没有改变 QUIC path filters 覆盖的路径，因此状态是 **not applicable / not triggered**，不是 run result。上一阶段 QUIC run 不复用为本轮证据，也不虚构四个 weak-network 场景的新结果。

两台物理主机仍由用户确认不可用，本次 follow-up 未继续 SSH 重试。物理 Fedora↔macOS、macOS 原生 focused、Windows 原生客户端和 Windows→POSIX mTLS 全部保持 **NOT RUN**，既没有 waived 也没有 passed；上述 CI 收据不能替代这些直接主机验收。


## 补充（2026-12-04）：历史 Core App 分支的永久实现复验

在 `859ad833b73a943ff8d1b881ffd69418e67e3506` 上新建 `build-branch-equivalence`，以固定 `/home/timeshift/opensource/snowflake-pin`、Vulkan、`CORE_APP_ENABLE_NETWORK=ON` 配置并完成指定目标构建，构建并行度为 3。此次只核验既有 `_spawnv`、checkout、compat 与网络实现，没有恢复旧 process probe、故意 RED 或临时 workflow，也没有修改产品代码。

`T5-CORE` 的精确 CTest 集合为 **8 PASS、0 SKIP、0 FAIL、0 Not Run，exit 0**：`test_core_app_assets`、`test_core_app_baker_diagnostics`、两项 checkout、`test_core_app_contract_compat`、`test_core_app_ctest_config_contract`、`test_ci_image_fix2`、`test_rollback_input_contract`。资产测试内部为 24/24，包含 reserved/case/trailing-dot alias 拒绝；checkout 实际分类 12 个正式资产，dangling `.git` 对 checkout/formal/naming 均保持 fail-closed。compat 与 CTest config 合同实际执行 nested configure/build/CTest 和 generator、编译器、`-C`、nm 正负路径。

`test_core_app_ctest_config_contract` 的 `intentional_no_nm` 夹具故意固定 `CMAKE_NM=FALSE`，其 nested symbol scan 因该显式能力边界产生设计的 `UNVERIFIED`/skip，随后 archived nested CTest 和外层合同均 PASS。这不是本次宿主配置失败，也不是 focused 集合的顶层 SKIP。

同一构建的 `T5-WORLD` 为 **9/9 PASS、exit 0**。其中 `test_core_app_network_world_reliable_prediction_interest` 实际运行两个 TLS/AUTH v2 客户端：A、B 均认证并取得独立 session，A 逐包读取并 ACK，B 的移动得到确认；日志出现可靠 World 的 full/delta 与 interest 视图变化。精确命令、逐项结果和场景收据见 `docs/testing/branch_completion_matrix.md` 与 Task 5 报告。

本次证据来自 Linux loopback 和静态/嵌套合同：没有执行 Win32 `_spawnv` 分支、原生 D3D12/WARP 或其他外部主机。既有原生证据不被本次结果替代，也不把上述未执行平台记为 PASS。

## 补充（2026-12-06）：远程身份目录客户端的两处运行时修正

core_app 使用的目录客户端在 bootstrap 失败时不再空转（每次重试间隔 20 ms），并在每次 TLS 调用前清除线程的 OpenSSL 错误队列，避免同线程 World/传输层的 TLS 失败被误记到目录连接上。复用构建树中的目录测试证书改为 30 天有效、临近过期自动重建。细节与回归用例见远程身份目录设计 §17。失败的 `--initialize` 仍按既有设计保留 `<storage>.lock`（`random_failure_and_zero_epoch_fail_closed` 断言其存在），重新初始化前需手工删除该 sidecar。

## 补充（2026-12-08）：可选权威即时命中战斗接线

`--combat` 默认关闭，只有与 `--network --aspect-replication` 同时出现才接受；缺少前提在打开 socket 前以 usage/2 拒绝。`CoreAppConfig.combat` 与 `CoreAppNetTransportConfig.combat` 分别表达应用与 transport 配置。默认配置不创建 combat runtime、不注册 BRCF handler、不增加 Aspect schema 或 combat trace。

- `CoreAppCombatRuntime` 复用当前关卡的 `actor_runtime`、physics、user 和 chaser，不另造一套战斗域。runtime 自己拥有两项持久 Entity 映射、命中历史和 Session；Aspect/manager/reactor 都是借用指针。持久 id 使用两个既有 Aspect 对象的 `break_aspect_aoi_id()`，不是把局部 Entity index 当作跨 World 身份。
- 首次绑定时，为 user/chaser 配置本切片的武器 1：伤害 7、弹匣 32、间隔 0、装填 1 tick，并装填 32 发。这是测试场景配置，不是所有 Cry 武器的通用默认值。同代重复 bind 不重置弹药。失败路径回收已装备状态与库存变更，不把半初始化 Session 留给后续分派。
- 两个同步 capsule 代理使用 collision layer=2、mask=0，可被 mask 2 的 raycast 命中但不参与普通碰撞对；真实位置每 tick 从 World 同步。Actor 历史保留 65 tick，允许最多 64 tick 的回溯；65 是必要的 `max_rewind_ticks < history_ticks` 约束。
- 射线入口统一归一化非零有限方向，当前与回溯的 `max_distance`/命中距离均为世界单位；当前查询用下一个可表示浮点上限包含精确边界，BVH 与回溯均只对精确零使用平行轴分支。另有同 tick 的遮挡体历史，容量等于物理世界上限且受 `BREAK_LAG_COMP_MAX_ENTITIES` 限制。它记录非 Actor 代理的有效 AABB，排除 layer 0、retired 和 parked body；回溯中遮挡距离不大于 Actor 命中距离时不产生伤害。墙在 view tick 尚未创建、存在和已 park 的状态分别有回归。
- 认证后的第一个战斗连接绑定当前 user，chaser 为目标；第二个并发绑定被拒绝并关闭，不代表完整多人 Actor 分配已经完成。close/release、key 复用、换关卡都会清对应授权和待发请求。旧关卡销毁前调用 `combat_unbind`，新关卡重新绑定并重置历史；旧 level 队列不进入新 kernel。
- owner 顺序为当前关卡 bind → 既有网络 drain/认证 → 代理与历史同步 → Session pump → emit 回调写 Aspect 并发送 BRCE → 既有 Aspect sync/drain。Aspect 7 为 I32 health，Aspect 8 为 U32 flags，bit0 表示死亡，其余位为零。Aspect 写失败计数且不回滚已提交伤害。停止顺序保持停止生产、drain、销毁 combat，再销毁 manager。
- combat 模式输出 `event=network_combat_stats`，字段含 accepted/rejected/duplicates、events_sent/send_failed、aspect_errors 和 bind/tick_errors。`core_app_combat_stats()` 提供同一运行时只读快照。

已执行：`test_core_app_combat` **8/8**（真实物理、15 次伤害死亡、Aspect 写回/失败、重连、换关卡与代理创建失败回收）；`test_core_app_net_transport` **156/156**（真实 reactor 入站、认证绑定、BRCE 出站、第二连接拒绝和销毁）；`test_core_app_runtime` **90/90**；真实 CLI `test_core_app_target_contract` 通过；`test_core_app_lifecycle_load_unload` 通过。缺 runtime 接口与配置字段分别取得编译 RED，空桩下初始 Aspect/合法请求分别行为 RED；history=rewind=64 的 bind 失败经调试器定位后修复。跳过 Aspect 写回的变异使三个用例判红，恢复后通过。

真实进程闭环随后以 `test_core_app_network_combat` 验收：生产 `core_app --network --aspect-replication --combat` 与独立 `test_core_app_net_client combat` 使用真实 TLS/AUTH-v2、snapshot、Aspect 重组、BRCF 与 BRCE。首枪后为 93，再重发已提交的应用序号不多扣血；前两枪为 86；第 15 次伤害后生命为 -5、dead=1，DEATH 恰好一次，死亡后的请求不新增伤害；未认证第二连接不改变状态。客户端报告 accepted=16、duplicates=1、damage=15、death=1、last_event_id=32、两个事务均为 15、protocol_errors=0；服务端同样为 accepted=16、duplicates=1、events_sent=32，其余战斗错误计数为零。重复窗口与跳过 Aspect 写回的变异分别判红，恢复后 combat、既有 Aspect、普通 loopback 联合 8/8。

修复了一项单测未覆盖的生产差异：真实 chaser 位置由 `CoreLevel.chaser_position` 维护，未必有 World position 组件；`CoreAppCombatBinding` 现在随 owner tick 携带真实 user/chaser 位置，缺组件时使用该值，新增回归证明仍可命中。没有把测试坐标硬编码为关卡事实。该 POD binding 定义位于公共 `core_app.h`，使通用 hook 在无 Snowflake 的构建中也有完整类型；Session 实现与依赖仍只进入真实传输目标。

`core_app_combat_reload.scenario` 进一步让同一已认证连接实际换到 level 2：旧 level 请求无效果，新 level 合法请求经重新授权后 health=93，source/target 持久 id 不变，新 level 的伤害事务重新从 1 开始，而 event id 保持不复用。最终服务端为 accepted=17、rejected=1、duplicates=1、events_sent=34，phase_rejected=1，战斗错误计数为零。换关卡后不重开 Session 授权的评审变异在真实场景中判红。

**仍缺**：完整生产客户端、projectile/近战/爆炸、完整多人 Actor 分配、公网/跨机、真实 GPU 和其他实体平台。当前证据不能记为完整 CryENGINE 或 CryNetwork parity。


## 补充（2026-12-10）：匀速点弹丸的真实物理与生产 tick

`--combat-projectile` 是 `--combat` 之外的显式开关，缺 combat 时以 usage/2 拒绝；原 `--combat --aspect-replication --network` 前提不变。不开启新开关时仍走原即时命中。`CoreAppCombatTransport.projectile` 与 `CoreAppNetTransportConfig.combat_projectile` 默认 false。

- `CoreAppCombatRuntime` 为本验收场景配置固定容量 64、speed=120、speed_scale=1、lifetime=1 秒；这些是宿主场景参数，不是 Cry 某武器的通用默认值。客户端不能提供伤害、弹速、寿命或继承速度。
- 复用 `BreakKernelProjectileSystem` 和 `BreakCombatSession`，不为网络回调新增第二套传输。真实位置/遮挡 history 同步后，先以 `CORE_APP_FIXED_DT` 和 `tick * CORE_APP_FIXED_DT_NS` 推进已有弹丸，再消费新 BRCF；新弹丸不在同一 tick 先出生再运动。tick 乘法溢出在场景变更前拒绝，空队列的 pump 返回 0 不是 tick 错误。
- 射手继承速度由同 owner 的相邻真实 user 位置除以固定 dt 得到，首次绑定为 0。非有限结果使 tick 失败；不从报文继承速度。Scene 的当前物理命中、shooter 排除、持久身份和历史遮挡规则保持不变，新增 `blocked` 区分普通世界碰撞与无碰撞 miss。
- 同代重复 bind 不重置弹丸、弹药或计时。换代先清 Session 的请求、通知上下文和旧域，再销毁域/场景并绑定新 kernel/physics，旧弹丸不能进入新关卡。
- `network_combat_stats` 在旧字段后追加 `projectiles_launched/projectile_impacts/projectile_blocked/projectile_expired/projectile_errors`，原计数语义不变。

实际验证：缺配置字段与旧 CLI 均先 RED；保留旧即时命中时新增 runtime 用例 RED。恢复后 `test_core_app_combat` **18/18**、`test_break_combat_session` **24/24**，包含 transport/runtime/CLI/lifecycle/旧真实战斗回路的 focused CTest **8/8**。顺序、重复 advance、继承速度与换代清理变异均实际 RED 后恢复。

本条目不是完整 projectile 或完整生产客户端收据。新的真实进程 projectile 回路、完整普通回归、sanitizer、远端 CI、实体平台、跨机、参考引擎动态差分、弹丸实体/位置复制、客户端弹道预测和真实 GPU 表现仍为后续验收，不在本节预写通过。


## 补充（2026-12-10）：真实 projectile 客户端回路

紧接上一条生产 tick 接线，新增独立 `test_core_app_network_combat_projectile`。生产服务端使用 `--combat-projectile`，独立客户端复用真实 TLS/AUTH-v2、BRCF/BRCE、Aspect 与 snapshot 位置。首枪 SHOT 后经过一个实际 snapshot 帧仍无伤害，再收到后续命中；重复序号不新增弹丸或伤害，15 次生命变化后只产生一个 DEATH，死亡目标的后续命中不重复扣血。

实际报告为 accepted=16、duplicates=1、damage=15、death=1、health=-5、dead=1、delayed_hits=15、quiet_frames=1、protocol_errors=0；服务端 projectiles_launched=16、impacts=16、blocked=0、expired=0、errors=0。`impacts` 包含死亡目标上的最后一次碰撞，不要求它等于 DAMAGE 数。联网与离线的非 network trace 逐行一致。

即时命中、去重绕过、Aspect 跳过和真实 blocked 清除均取得实际 RED，恢复后新旧回路/场景/协议/registry/CI 合同为 **6/6**，fuzz 为 **35/35**。CI 配置中的 macOS Snowflake 选择式增加本场景，合同计数为 30；没有远端执行记录时不声称 CI PASS。

完整回归、sanitizer 和最终远端收据由收尾任务另行记录。弹丸模型/位置复制、预测、完整生产客户端、跨机与实体平台仍未完成。

合同补强：`--combat-projectile` 的帮助在所有构建中列出；无 transport 构建明确返回 `--combat-projectile is unavailable in this build`，而不是 unknown。联网构建仍执行原 combat/network/Aspect 校验，直接 `core_app_net_transport_create` 也拒绝 projectile=true 而 combat=false。无 transport 嵌套、联网 CLI 和命名合同均实际通过；命名白名单只增加参考源码的精确 `Game/GameDll` 路径，不放行通用命名。

## 补充（2026-12-10）：projectile 距离衰减生产配置

`CoreAppCombatTransport` 与 `CoreAppNetTransportConfig` 末尾依次追加 `f32 projectile_damage_drop_per_meter`、`f32 projectile_damage_drop_min_distance`，默认均为 0。两个 create 入口分别在任何分配或状态提交前拒绝非有限值、最小距离平方溢出，以及非 projectile 模式下任一非零值；既有 combat、Aspect、network 前提不变。net transport 按值保存并转发给 combat transport，runtime 的 weapon prepare 再把两项写入可信 `BreakKernelWeaponDesc`；没有新增客户端控制面、wire 字段或 CLI 参数。

真实 `test_core_app_combat` 以 drop=1000、minimum=0 使用原有 capsule、binding/open/deliver 和 raycast provider：tick 1/2 health=100，tick 3 health=95、ammo=31、impacts=1、errors=0，tick 4 仍为 95 且只有一次 impact。当前直接测试为 combat **20/20**、net transport **167/167**；Task 3 的 focused CTest 为 **8/8**，三组生产变异均先 RED、精确恢复后 GREEN。

这里只证明公共 C 配置到达真实物理命中并产生最小伤害 5。**衰减专用 loopback、CLI、动态参考差分、实体硬件和跨机验收均 NOT RUN**；默认旧回路通过不能替代这些证据，完整 projectile 与完整 CryENGINE 仍未完成。

## 补充（2026-12-10）：距离衰减的生产 CLI 与真实回路

正式 `core_app` 新增 `--combat-projectile-damage-drop-per-meter F` 和 `--combat-projectile-damage-drop-min-distance F`，支持分离值和 `=F`，写入既有 `CoreAppNetTransportConfig` 尾字段，不改变公共结构布局。两个选项要求 `--combat-projectile`，并继承 combat 的 network/Aspect 前提；无 transport 构建明确返回 `--combat-projectile-damage-drop is unavailable in this build`，帮助仍在所有构建中列出。

`parse_finite_f32` 使用 `strtof`，只在完整消费、无 ERANGE 且结果有限时写输出；minimum 另要求平方有限。缺值、NaN、Inf、尾随字符和平方溢出均退出 2。有限负 drop 由既有比较禁用，有限负 minimum 继续按平方语义处理。

新增 `test_core_app_network_combat_projectile_drop` 使用独立工作目录。服务端 drop=1000、minimum=0，使每发有效伤害为 5；独立客户端实测 accepted=21、duplicates=1、DAMAGE=20、DEATH=1、health=0、dead=1、delayed_hits=20、quiet_frames=1、protocol_errors=0。服务端 events_sent=42、launched=21、impacts=21，其余战斗/发送错误均为 0。旧 projectile 的 accepted=16、DAMAGE=15、health=-5 等报告未改。

参数化前的移动场景诊断证明不能把静态 runtime 的命中距离当成逐发固定非钳制伤害；因此专用进程场景选择最小值钳制，非钳制公式仍由手算领域/Session 用例承担。临时命中点/方向诊断已删除。

CI 配置中的 macOS Snowflake 选择式加入新场景，注册/执行合同为 **31** 项；本地合同通过不代表远端 CI 已运行。完整门禁与远端状态在收尾完成后记录，不在此预写。

## 补充（2026-12-10）：弹丸复制库尚未接入 core_app

`break_projectile_replica` 新增固定 BRPJ codec 与只读出生/退役镜像存储。该基础库切片没有进入 `core_app`、`core_app_remote` 或 engine 主库，也没有新增 CLI、网络 trace 或生产配置；当前后续 Session 切片已在 `BREAK_ENABLE_SNOWFLAKE=ON` 时让生产 `break_combat` 目标链接该库，因此“没有任何生产目标链接”已不再成立。这个链接只提供 Session producer/publisher 使用的 canonical codec，不等于 `core_app` 自动接线；基础库当时的直接测试和 fuzz 只证明 canonical 数据与本地状态边界。

后续接入必须明确 Snowflake 可靠投递、BRCE 顺序、连接生命周期、跨代身份和只读 World/表现映射，不得把本 focused/test-only 库当作已经可用的生产弹丸复制。实测完整本地门禁和首轮远端状态见 `Implementation_Status.md` 的本切片记录；这些证据不是远端 CI 通过或生产接入声明。


## 补充（2026-12-10）：BRPJ Session 能力不等于 core_app 自动接线

当前 `BREAK_ENABLE_SNOWFLAKE=ON` 的 `break_combat` 目标通过 PUBLIC 链接使用既有 `break_projectile_replica`，以支持 Session 的 typed 事件和 canonical publisher；这修正了上节可能被理解为“仍无任何生产链接方”的旧状态。在该 Session producer 切片时点，除这个库级生产依赖外，core_app 没有新增 BRPJ CLI、配置、trace、receive handler 或 store 所有权。

尤其是，在该 producer 切片时点，core_app 的 `BreakCombatSessionConfig` 仍未设置 `emit_projectile`/`emit_projectile_user`。因此即使 `--combat-projectile` 继续产生权威弹丸与既有 BRCE/Aspect 流量，也不会因新 Session API 自动产生或广播 BRPJ。后续 core_app 已按此要求显式接线，见文末 2026-12-11 记录；publisher 本身仍是独立显式入口，`BREAK_NET_SEND_OK` 只表示 Snowflake-backed queue 接受，不是对端接收或应用。

该 Session producer 切片没有向 `core_app` 或 `core_app_remote` 交付 BRPJ 接收、客户端 store 生命周期、远端实体/表现、位置/物理状态复制、预测或远端 Launch，当时也没有 BRPJ socket loopback、动态 Cry、跨机或实体平台证据。该切片的现有证据为 Session unit、真实 reactor outbound queue、全部 fuzz、库级 sanitizer 和实测 **652 项 0 FAIL** 的本地完整回归。首轮验证提交 `1d2bb0b9b518ca434eb3315d160ab09500f050eb` 的三项最终 HEAD 合同已通过并 fast-forward 推送；最终状态提交的完整 SHA 由最终 `ls-remote` 与交付回复记录。后续独立 receiver 库不改变本节的历史证据等级；当前 core_app producer 与真实 socket 回路由文末 2026-12-11 记录单独证明。


## 补充（2026-12-10）：独立 BRPJ 接收库仍不等于 core_app 集成

后续 Tasks 1–2 已新增 Snowflake 条件的 `break_projectile_session` 生产源码库。它拥有真实 `BreakProjectileReplicaStore`，能把单个已认证上游的 canonical BRPJ SPAWN/RETIRE 经真实 `BreakSessionManager` handler 同步 decode/apply 到镜像。因此“仓库完全没有 BRPJ 接收 handler 或客户端 store 生命周期”已过时；但“core_app/core_app_remote 已接入接收”仍是错误推论。

截至该 receiver 切片，core_app 没有创建、attach、open、close、rebaseline、查询或销毁 `BreakProjectileSession`，也没有设置 `BreakCombatSessionConfig.emit_projectile/emit_projectile_user`。当前生产 core_app 服务端已仅在后文所述 projectile 模式配置 producer，但 core_app/core_app_remote 的 receiver/store 生命周期仍未接入；独立测试客户端的接收适配不冒充这些正式宿主。上层若未来接入 receiver，必须显式拥有 receiver/store，并保证 manager 先销毁或永久停止 dispatch，再由 receiver 的原 owner destroy。

库级合同为：一个对象终身只能成功 open 一个 AUTHENTICATED 非零 connection；close 不清槽、不重置高水位/统计且不可 reopen；错误、未开或已关闭上游不能改状态。handler 使用既有 codec/store，OK 计 spawned/retired，STALE 幂等返回 true 且只计 stale，OVERLOAD 返回 false、只计 overloaded 且不覆盖旧槽。const store 仅支持 `get`/`active_count`，last_result/stats 暴露接收与 rebaseline 结果。失败原子性、RETIRE 容量释放及显式换代保留 event 高水位均由真实 store 测试覆盖。

这些结果来自真实 manager 的 adapter-event 注入，不是 socket。相同 transport sequence 的 manager 重放抑制、换 sequence 后的 event STALE、handler decoder 的 INVALID/rejected，以及 handler 前的 registry/phase 拒绝分别验证；receiver 统计不会把四者混算。publisher outbound queue 接受、receiver handler true 与 core_app remote presentation 是三个不同阶段，最后一阶段没有新增实现。

实现提交为 `67b2586b90d438d757f8967466671f73052062b2`、`636fad7125f59f0c0207d5a5241196f826bcfdfa`。实际任务证据仅为 receiver **10/10**、既有 replica **10/10**、focused CTest **5/5** 和六项行为变异 RED/精确恢复。`CRY-NETWORK-PROJECTILE-RECEIVE-001` 仅使用 **source-derived + unit + real Session/store handler** 证据。该 receiver 切片当时没有新增 core_app 接线或 BRPJ socket loopback；后续 2026-12-11 回路不回溯改变这一证据边界。远端实体/表现、位置/物理复制、预测和远端 Launch 仍未交付。该 receiver 的整分支评审及 `c57ed542` 的 NULL stats 修复复审已完成，无开放发现。本 receiver 的 focused **11/11**、全部 fuzz **36/36**、库级 sanitizer 与 **653 项 = 649 PASS + 4 SKIP + 0 FAIL** 的完整本地回归已实测；首轮验证提交 `ec8b0b650ab91fbea260fdf99e14e30d74463522` 的三项最终 HEAD 合同已通过并 fast-forward 推送；最终状态提交不预写自身 SHA。


## 补充（2026-12-11）：core_app 的可选 BRPJ producer 与真实接收回路

实现提交 `a74da4b0a72ec5652987f12d3177037c1e056010` 已在 `core_app_combat.c` 配置 `runtime_emit_projectile`：只有 `runtime->transport.projectile=true` 才把 `emit_projectile/emit_projectile_user` 写入 `BreakCombatSessionConfig`，回调显式调用 `break_combat_session_publish_projectile_all`。hitscan/default-off 的回调保持 NULL，不产生 BRPJ 或其 event id，两个新增生产计数均为零；既有 BRCE、Aspect、权威弹丸和回滚边界不变。

`core_app_net_transport.c` 的生产 `network_combat_stats` 在既有 `projectile_errors` 后追加 `projectile_events_sent/projectile_send_failed`，值直接来自 `CoreAppCombatStats.session`，不是客户端预期值。publisher 的 OK 仍只表示 outbound queue 接受，不表示对端已应用。

两条既有 projectile CTest 的独立 `test_core_app_net_client` 现在拥有真实 `BreakSessionManager`、`BreakProjectileSession` 和其 store。初始化发生在真实 TLS/AUTH-v2、初始快照/健康和 session welcome 之后，connection key 使用 welcome 的实际 session id；实际 `0x4023` socket envelope 经 manager adapter 同步进入真实 receiver/store，不直接 apply store。本地 manager 认证推进只是独立客户端的 dispatch 适配，不是生产客户端 transport；core_app/core_app_remote 仍未拥有正式 receiver 生命周期，也不是完整生产客户端。

客户端验证 SPAWN 字段与保存请求、BRPJ/BRCE 共享高水位、SHOT/SPAWN transaction、RETIRE IMPACT、重复请求和最终 active=0；socket close 后 manager 先于 receiver 销毁。本切片没有新增 receiver 换代场景。

最终普通报告为 `accepted=16 spawned=16 retired=16 active=0 protocol_errors=0`，服务端 BRPJ `sent=32 failed=0`；drop 报告为 `accepted=21 spawned=21 retired=21 active=0 protocol_errors=0`，服务端 BRPJ `sent=42 failed=0`。两者 stale/rejected/overloaded 均为零，旧战斗/伤害/死亡/duplicate/offline 断言均保留。主实现 focused **9/9 PASS（23.22 秒）**，controller 独立复验 **9/9 PASS（22.89 秒）**；省略回调与跳过 RETIRE 的生产变异均 RED，精确恢复后 GREEN。

新 parity id 为 `CRY-NETWORK-PROJECTILE-LOOPBACK-001`，证据仅限 **source-derived + unit + real production-server/independent-client loopback**；旧 SPAWN/SESSION/RECEIVE 证据不回溯升级。whole-branch 终审发现 RETIRE 前置顺序与 hitscan 计数漏洞，已由 `bd6ba271` 修复并通过 scoped 复审，无开放发现。本切片的 focused **12/12**、全部 fuzz **36/36**、真实回路 ASan+UBSan/LSan **8/8** 与 **653 项 = 649 PASS + 4 SKIP + 0 FAIL** 的完整本地回归均已实测。没有新增 CTest；首轮验证提交 `aafc1ba113495a783349663e978b49e0938c8c1e` 的三项最终 HEAD 合同已通过并 fast-forward 推送；最终状态提交不预写自身 SHA。远端实体/表现、位置/物理复制、预测、应用层 ACK/重试、远端 Launch、动态 Cry、跨机和实体平台仍未交付。


## 补充（2026-12-11）：独立 projectile 客户端的换代与重连验收

计划 `44de7936` 的 Tasks 1–2 已由 `949f408f3870cfefa07ecad950f3bb9a846e5077` 和 `07057c8ae93d0c2247280784d46aaa2db5b50567` 实现。新增 CTest `test_core_app_network_combat_projectile_lifecycle`、scenario `engine/tests/data/core_app_projectile_lifecycle.scenario` 和测试客户端模式 `combat-projectile-lifecycle`。它启动真实 core_app projectile 服务端并使用 TLS/AUTH-v2，但接收端仍是独立测试客户端；没有向正式 `core_app --connect`、`core_app_remote` 或完整生产客户端接入 projectile receiver。

`combat_process` 在新 snapshot 的协议/decode/shape 全部成功且 level 变化时，于替换旧 snapshot 前执行真实 receiver rebaseline；同 level 不调用，失败只增加 protocol error 并返回。store 清活跃槽与代内 projectile 高水位而保留 event 高水位。scenario 保留 tick 500 换级，原弹丸序列完成且 active=0 后才进入 level 2，再等待 25 个实际 fixture frames；没有宣称在飞取消。

生命周期重连先 `client_close` 实际 socket，再调用断开 helper：旧 spawned/retired 恰好一次加入 base，清 request/spawn 有效标志，manager 先于 receiver 销毁。`has_snapshot=false`、`health_valid=false` 强制等待新连接自己的初始状态；新 TLS/AUTH-v2 必须取得 fresh snapshot/health 和不同非零 welcome session，再以新实际 session id 创建新 manager/receiver。没有重用一次性 open 对象。最终统计成功时使用 base+current，普通换级和最终 destroy 不重复累计；查询失败不再包装为正常报告。

新代与重连后的 request sequence 分别为 **17、18**，只负责全局请求去重。对应新 kernel 的 projectile id/BRCE SHOT transaction 为 **1、2**，来自 `shot.fire.sequence`；driver 分别断言两种编号，未把它们错误等同。

真实 Linux loopback 报告为 `accepted=18 duplicates=1 damage_events=17 death_events=1 health=86 dead=0 delayed_hits=17 quiet_frames=1 protocol_errors=0 projectile_spawned=18 projectile_retired=18 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_rebaselines=1 projectile_initializations=2`。服务端 `accepted=18 rejected=0 duplicates=1 events_sent=36 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=18 projectile_impacts=18 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=36 projectile_send_failed=0`。实际有两个不同非零 welcome/session；旧 projectile/drop 计数、双进程退出和离线 non-network trace 比较未弱化。

implementer 最初观察到真实新代 STALE RED，但原始 STALE 行未保留；parent 后续在本机 `build-baseline/projectile-lifecycle-tdd/` 留存 CI selection、no-rebaseline、retained-old-receiver 的受控 RED/恢复 GREEN 日志。它们是构建产物而非提交内测试。当前证据是 implementer 报告的计划精确 regex **11/11 PASS**、parent 生命周期 **1/1 PASS** 及恢复结果；规格/质量评审在 Minor 修正后为 **SPEC PASS**/**QUALITY PASS**。

新增 `CRY-NETWORK-PROJECTILE-LIFECYCLE-001`，只声明 source-derived、unit/focused 和真实生产服务端/独立客户端 Linux loopback，不回溯升级旧 parity 行。macOS Snowflake workflow 的 **32** 项仅为注册配置，远端未运行；parent 已实测 focused **13/13 PASS（24.00 秒）**、全部 fuzz **36/36 PASS（6.61 秒）**、ASan+UBSan/LSan **9/9 PASS（23.78 秒）**、TSan 直接 receiver/Session/replica **10/10、35/35、10/10**，no-tests `core_app` 构建通过；未过滤 CTest 实测 **654 项 = 650 PASS + 4 SKIP + 0 FAIL（375.29 秒）**，仓库合同 **3/3 PASS（3.51 秒）**；验证提交 `7193ac3d60c4010b819ccca791da3de99ce40f65` 的最终 HEAD 合同 **3/3 PASS（176.39 秒）**，已 fast-forward 推送；CI **NOT RUN**（Actions 为空），PR 为 `[]`。最终状态提交不预写自身 SHA。在飞取消、跨连接旧包重放注入、完整生产客户端、远端实体/表现、位置/物理复制、预测、远端 Launch、动态 Cry 差分、跨机、实体平台/GPU 与全进程 Lua/core_app TSan 仍是剩余边界，长期精确 CryENGINE v3.1.2 Build 1742 parity 未完成。


## 补充（2026-12-11）：正式 `core_app --connect` 的 projectile receiver 生命周期

实现提交 `f69bbbfa820c97c108abdbe3fbb451a3e7038658` 收窄了上文“正式 core_app/core_app_remote 没有 receiver 宿主生命周期”的历史边界。生产 `core_app --connect --world-replication` 现直接拥有 `BreakSessionManager *projectile_manager` 和 `BreakProjectileSession *projectile_receiver`，`core_app_remote` 与 `core_app_remote_test` 链接既有 `break_projectile_session`。没有新增生产 CLI 选项、公共 receiver API、wire 格式或 Snowflake 修改。真实回路仍由 canonical `test_core_app_remote_peer` 作服务端测试对端，不能称为生产服务端/生产客户端组合；完整组合仍受唯一 combat slot 与独立开火端前置设计约束。

初始化是惰性且单上游的：welcome session 与 `accepted_level` 均非零、当前无 manager/receiver 时，才创建容量 64 的 receiver 和 manager，依次 attach、以 welcome session id bind、本地 begin_auth/auth_succeeded 并完成一次性 open。该认证推进仅是真实 TLS/AUTH-v2 后的本地 dispatch 适配。任一步失败按 manager→receiver 回收并恢复 NULL，不增加 init；成功后设置 projectile level 并计一次初始化。BRPJ 早于首个 CSNP 时增加 `protocol_errors` 并返回 REJECTED，不猜 level 或把 CLOSED 当作正确拒绝。

`remote_dispatch()` 的 BRPJ 分支把实际 envelope 转为同步 borrowed-payload `BreakNetEvent`，经 `break_session_manager_apply_adapter_event()` 进入真实 receiver/store，不直接写 store。adapter 返回与 `last_result==OK` 必须同时成立；STALE/OVERLOAD/INVALID/false 刷新真实统计、增加协议错误并 REJECTED。成功后 canonical decoder 只重读本次事件用于 `network_client_projectile` trace，不二次 apply；decode/active/trace 失败均传播。

严格更高 CSNP 分支在既有 World rebaseline 成功后、更新 `accepted_level` 与 pending replay 前调用 projectile rebaseline；同 level 不进入，receiver 不存在时不预创建，已有对象不重开。rebaseline 清活跃槽与代内 projectile 高水位、保留 event 高水位和统计，刷新后 active 必须为 0，并写专用 trace。World/projectile 不声称跨资源回滚；第二调用失败进入 terminal failed。target-limited World run 不 close/reset receiver，destroy 在 World/TLS/socket 清理前先销毁 manager 再销毁 receiver并清指针，失败标记 failed，早期无 receiver 路径同样安全。

`CoreAppRemoteStats` 尾部按 spawned、retired、stale、rejected、overloaded、active、level、initializations、rebaselines 顺序追加九个 `u64`。五个 Session 计数与 active 来自真实查询，level/init/rebaseline 来自宿主状态；没有 receiver 时五个计数和 active 清零。refresh 在 dispatch/rebaseline 后（含失败）以及 run 收尾执行，公开 void getter 不隐藏查询失败；最终 `network_client_stats` 在原 `entities` 后追加同序字段，原 remote auth/world 字段不变。

`test_core_app_network_remote_projectile` 实测 **1/1 PASS**，内含正常与早期拒绝两个真实生产 CLI 用例。正常用例 peer/client 均 0，严格顺序为 spawn(event=1,id=1,level=1,active=1)、retire(event=2,id=1,level=1,active=0)、rebaseline(level=2,active=0)、spawn(event=3,id=1,level=2,active=1)、retire(event=4,id=1,level=2,active=0)。最终 `session=1 level=1 tick=1 applied=1 rebased=1 acks=1 need_full=0 errors=0 entities=1 projectile_spawned=2 projectile_retired=2 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=2 projectile_initializations=1 projectile_rebaselines=1`，明确分离 World level=1 与 projectile level=2。早期用例 peer=0、CLI=2、`applied=0 errors=1`，九个 projectile 字段全零；两个 port 文件均清理。clock reply 只提供有序处理屏障，不是 BRPJ ACK。

首轮 GREEN 前发现唯一夹具问题：既有 `peer_send_full()` 的 World snapshot ID 是内容 hash，实际为 `9089082597983675954`，不是字面量 1。只把无关 matcher 改为 `snapshot=[1-9][0-9]*`；所有 BRPJ 事件、九项 projectile 统计和其它原 stats 断言仍精确，没有删除断言或改变生产 snapshot。CI registration 0/1→1/1，生产初始缺 BRPJ dispatch 的 0/1 是真实行为 RED；省略 dispatch 和跳过 rebaseline 两项生产变异均 RED，SHA-256 精确恢复后均 1/1 GREEN。Tasks 1–2 focused 实测 **16/16 PASS（28.27 秒）**，本次 Task 3 文档同步没有重跑。

新增 `CRY-NETWORK-REMOTE-PROJECTILE-001`，证据仅为 **source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback**，不回溯升级旧 parity 条目。macOS Snowflake **33** 项是注册配置而非远端运行。whole-branch 评审无 Critical/Important，唯一 launcher Minor 已由 `ffe48ee984f54689f1ff86f1543d50a974be5404` 修复并复审关闭。parent 实测 focused **16/16（28.31 秒）**、fuzz **36/36（6.70 秒）**、ASan+UBSan/LSan **12/12（24.28 秒）**、TSan 直接库 **10/10 + 35/35 + 10/10** 和真实 remote projectile TSan **1/1**；两种 no-tests 及完整普通/显式 fuzz 构建通过。未过滤全量实测 **655 项 = 651 PASS + 4 SKIP + 0 FAIL（372.49 秒）**，全量后 no-tests 复建与仓库合同 **3/3 PASS（3.62 秒）** 通过；验证提交 `230d0461eed48135204e4f3c2388c2991f061a2b` 的最终 HEAD 合同 **3/3 PASS（166.62 秒）**，已 fast-forward 推送；CI **NOT RUN**（Actions 为空），PR 为 `[]`。最终状态提交不预写自身 SHA；前序切片的 654 项或远端结果不作为本切片证据。完整生产客户端、远端实体/表现、位置/物理复制、预测、在飞取消、远端 Launch、动态 Cry、跨机、实体平台/GPU 与全进程 Lua/core_app TSan 仍未交付或未验证。


## 补充（2026-12-11）：生产 BRPJ 服务端/生产客户端组合回路

实现提交 `7b7661900861912e6099ef26fb64a12f3f33c34a`、Tasks 1–2 评审修复 `d18439fa52e8a43a67706595632912c1940c7867` 和最终 whole-branch 修复 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 收窄上文“生产服务端/生产客户端组合仍受唯一 combat slot 限制”的历史边界。新增 `test_core_app_network_remote_projectile_production`，实际运行生产 core_app 服务端、由既有 remote launcher 启动的正式 `core_app --connect --world-replication`，以及独立 fire-only `test_core_app_net_client`。生产客户端是实际 BRPJ 接收端；fire-only 只负责触发一次 BRCF，二者不能互换。本记录使用任务报告和 final 原始日志，本次文档同步未重跑。

### core_app combat 的真实双连接变化

`CoreAppCombatRuntime` 创建 Session 时 `config.max_connections=2`，scalar `runtime->connection` 及其 open/close/unbind 状态全部移除。open 直接委托 `break_combat_session_open(runtime->session, connection, runtime->user)`；两个连接在本切片有意共享同一 User、弹匣、共享 kernel 的 fire/projectile id 和继承速度。它不是通用多人身份，两个代理、Aspect 对象和 entity/lag-compensation 映射仍对应 User/Chaser，没有按连接复制。

合法 close 直接委托 Session，独立 close 由 Session 处理；但 wrapper 保留基础 null/zero guard，因为真实非 combat transport 会以 null combat runtime 进入 `core_app_combat_close()`。删除该 guard 的调试中实际复现 transport segfault，恢复后 focused transport 1/1 GREEN；该修复不是旧单连接守卫。

Session 生产源码保持不变。新增直接表征证明两个 key 可同时打开、各自接受相同 request sequence、一次 pump accepted=2 且 projectile/fire id 不同，并验证关闭一个 key 不影响另一个；直接 Session **36/36 PASS**。测试示例只在测试内修正为传 `fixture.session`，launch/pump 的 health=100，伤害由后续 advance 产生。

有意改变的旧合同只有：`test_core_app_combat` 的第二连接 open 由 false 改为 true，同时保留重复 open 拒绝、第三连接容量拒绝和独立 close/reopen；`test_core_app_net_transport` 第二 session 从 CLOSING 改为 AUTHENTICATED。普通/drop/lifecycle、remote 早期拒绝及既有单连接统计未改。

### READY、单次开火和直接 launcher EOF

fire-only 必须先看到服务端 trace 中生产接收 session 的精确 `network_clock_offset samples=4`，才能打开并认证第二连接。该有界 READY 条件只提供 CSNP 先于 BRPJ 的有序处理证据，不是 BRPJ ACK 或通用 readiness API。客户端随后只解码/校验 CSNP，从首帧起等待 25 个实际 fixture frames，复用既有 `combat_aim()`/canonical encoder/`combat_send()` 发一次；只有实际 `fire_sent=1` 才把正常 socket close 当成功。

该模式不调用 `combat_process()`，不初始化 AspectPeer 或 projectile receiver，收到 BRPJ/BRCE/Aspect/World 只丢弃，绝不输出伪造的 receiver 统计。评审修复加入溢出安全的 frame 比较：`100→99` 回归必须拒绝，`100→125` 边界必须接受；空 `SERVER_TRACE`、零、负数、非数字和溢出 session 均实际退出 2。

关闭顺序为观察到 fire socket 对端关闭/EOF → server `runtime_stopped` → 有界 `poll()`/`read()` drain 中间 launcher stdin 至真实 EOF。server stop 不蕴含 launcher 最后一条 stdout 已写完，直接 EOF 才证明 launcher 退出；成功 fire 报告因此追加并断言 `launcher_eof=1`。正常和错误 PSK 拒绝路径都执行该同步，无固定 sleep 或无界读取。

### 实际结果、RED 与评审修复

最终两个不同 session 为生产 receiver=1、fire-only=2，均 authenticated/welcomed。生产 receiver 事件严格为 SPAWN `event_id=1 projectile=1 level=1 active=1` 和 RETIRE `event_id=4 projectile=1 level=1 active=0`，中间 BRCE SHOT/DAMAGE 为 event 2/3。

服务端精确计数为 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2 accepted=1 rejected=0 duplicates=0 events_sent=4 send_failed=0 projectiles_launched=1 projectile_impacts=1 projectile_events_sent=4 projectile_send_failed=0`，aspect/bind/tick、blocked/expired/projectile errors 全为 0。生产接收端为 `errors=0 applied=acks>0 spawned=1 retired=1 active=0 stale=0 rejected=0 overloaded=0 level=1 initializations=1 rebaselines=0`。fire-only 为 `session=2 fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`。BRCE/BRPJ 的 4/4 是两个接收者各一份的双份发送统计。

旧生产合同的初始 focused RED 为 **1/3 PASS**，分别命中第二 open=false 与第二 session=CLOSING；有效旧生产组合 RED 为 server/receiver=0/0、fire-only=1、`fire_sent=0`、welcomes=1、无 BRPJ/launch/impact。首次尝试的 receiver SIGPIPE 仅由测试等待修正处理。CI 选择配置缺新测试/34 计数也先 RED 后 GREEN，34 仅是 macOS Snowflake 配置。

三项必需生产变异均实际 RED 后精确恢复：仅容量回到 1，直接/transport/production RED、Session GREEN，3/4 failed，恢复 4/4；仅恢复 scalar guard，同样 3/4 failed 且 `fire_sent=0`，恢复 4/4；仅让 BRPJ publisher 在首个成功发送后 break，生产 `projectile_events_sent=2` 而非 4，恢复后 production+Session 2/2。恢复均由 SHA-256 校验。

初始精确 focused 为评审修复前 **17/17 PASS（29.28 秒）**。评审随后确认 launcher EOF Important 和 frame 下溢、空 `SERVER_TRACE` 两个 Minor；新检查先 RED，修复后 production 1/1 GREEN。skip-EOF 变异使 `launcher_eof=0` 并 RED，恢复后 1/1 GREEN；错误 PSK 路径实测 `closed=1 fire_sent=0 protocol_errors=1 launcher_eof=1`，server/receiver 正常退出。覆盖修复的后续回归为 **8/8 PASS（22.75 秒）**，不与初始 17/17 混写。

新增 `CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001`，证据仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级旧 parity 行。该 BRPJ 组合切片不交付当时的生产客户端 BRCF/BRCE/Aspect 战斗处理、通用多人身份、远端实体/表现、位置/物理复制、预测或远端 Launch；后续窄 BRCE 接收不回溯改变本条目，当前事实见文末，长期 CryENGINE parity 继续 active。

### Task 3 最终评审与集成门禁

最终 whole-branch 评审无 Critical/Important；null-open、非 EOF 分类和 peer-close 措辞三个 Minor 由 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 修复，scoped 复审全部 ADDRESSED，无残余发现。`core_app_combat_open(NULL, ...)` 的旧实现实际 SIGSEGV，最小 `!runtime` guard 后通过；非 EOF 接收失败现在增加 `protocol_errors` 且不算 clean close，真实 EOF 仍保留精确 fire 报告。关闭措辞和事实顺序均为 peer close/EOF observed → server stop → launcher EOF → local `client_close()`。容量、共享 User 和事件/计数合同没有改变。

最终代码 direct/production/remote **6/6 PASS（7.17 秒）**，精确 focused **17/17 PASS（29.57 秒）**。此前 17/17（29.28 秒）和 fix-only 8/8（22.75 秒）保留为不同历史记录。fuzz-final **36/36 PASS（6.71 秒）**；ASan+UBSan/LSan **13/13 PASS（23.95 秒）**，无 sanitizer/leak 诊断。

TSan 直接 receiver/Session/replica 为 **10/10、36/36、10/10**，canonical production-client/canonical-peer 为 **1/1 PASS（0.27 秒）**。真实 production-server/production-client TSan **NOT RUN（无通过证据）**：GCC 16 和新 Clang 23.1.6 都在 server Lua `longjmp` 报 `can't find longjmp buf`、exit 66，receiver READY 前中止。这是已知 Fedora/glibc 全进程边界，不是 BRPJ 断言失败、SKIP 或 PASS；不宣称所有本地 sanitizer 或全进程 Lua/core_app 通过。

默认与 Snowflake-enabled no-tests、完整普通构建和显式 fuzz targets 通过，仅有既有 Lua `tmpnam` 警告；默认 no-tests 在全量后复建成功。未过滤 CTest 实测 **656 = 652 个执行 PASS + 4 个既有 SKIP + 0 FAIL（372.63 秒）**；SKIP 为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计 PASS。仓库命名/源码编码/CI 语义 **3/3 PASS（3.60 秒）**，`git diff --check` 通过。

首轮验证提交 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b` 的 crash-build/contract-compat/CTest-config **3/3 PASS（166.44 秒）**，见 `build-baseline/production-loopback-final/14-final-head-contract-11883279.log`。推送前远端 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a` 为本地祖先且工作区干净，fast-forward 后远端为 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b`；没有强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR=`[]`，没有创建 PR。macOS Snowflake 34 项仅为选择配置。

当前最终状态文档事务不预写该提交自身 SHA；必须在最终状态提交上重跑同一三项合同后再 fast-forward，最终完整 SHA 由最终 `ls-remote` 和交付回复记录。前序切片的 655 项及其它门禁数字不转记为本切片结果。


## 补充（2026-12-11）：生产组合 reload 的 RETIRE 屏障与代内 frame 基线

Tasks 1–2 实现提交为 `75c9bb3291e17d5f9ef34c8768afd0cadae84320`，只增加测试 sibling、`RELOAD=1` driver 分支、CTest 注册和 CI 选择；`core_app_net_transport.c`、`core_app_remote.c`、`break_projectile_replica.c` 等生产文件在临时变异后均精确恢复，最终提交**没有生产代码变化**。新 `test_core_app_network_remote_projectile_production_reload` 复用真实生产 core_app 服务端、正式 `core_app --connect --world-replication` 和独立 fire-only 端，共享 lifecycle scenario 但使用独立 WORK_DIR；原单发 CTest 不变。共享 User 不是通用多人身份。

### quiescent-before-reload 与接收证据归属

新 `combat-projectile-fire-only-reload` 首发 sequence=1 后必须等待 level-1 RETIRE(projectile=1)，才可用 snapshot-only 循环等待 level 2；若先看到 level 2 立即失败，覆盖的是完成后续接换代而不是在飞取消。RETIRE 等待使用 30 秒 deadline、既有 `client_recv()` 和 snapshot processor，只调用 canonical decoder 判定时序，不创建/应用 manager/store/receiver，不调用 `projectile_process()`，不产生 receiver stats。因此 RETIRE 只证明 fire-only 的调度屏障，生产 `core_app --connect` trace/stats 才是唯一接收端证据。

level-2 首个 snapshot 会建立该代新的 `first_frame`，等待 25 个该代实际 fixture frames 后才发 sequence=2 并等第二 RETIRE；不把 level-1 frame 与 level-2 重置 frame 混算。新 kernel 每代 projectile id 和 BRCE transaction 从 1 开始，request sequence 则只按连接递增到 2。正常关闭仍是 peer EOF → server stop → launcher EOF，只有两次真实发送和全部检查成功才接受。

### 实测事件、双份统计和 RED/变异

原 production 与 reload 实测 **2/2 PASS**。生产端事件顺序为 event=1 spawn(id=1,level=1,active=1)、event=4 retire(active=0)、level=2 rebaseline(active=0)、event=5 spawn(id=1,level=2,active=1)、event=8 retire(active=0)。最终 `session=1 level=2`，该次实际 `applied=203 acks=203`，`rebased=1 need_full=0 errors=0`，spawned/retired=2/2，stale/rejected/overloaded/active=0，projectile level=2，initializations/rebaselines=1/1。203 只是本次观测；driver 仍动态捕获并要求 applied==acks>=2。

server 为 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2 accepted=2 rejected=0 duplicates=0 events_sent=8 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=2 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=8 projectile_send_failed=0`。BRCE/BRPJ 的 8/8 来自两代、每代两个接收者各一份，不与生产端应用次数混写。fire-only 报告精确为 `fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`，真实 welcome 为 session 2，三进程均 0。

作为证据的初始 RED 暂用既有单发行为：单发正常完成并关闭，`fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`，server/receiver/fire-only 先全部返回 0；server 只有 accepted/events/launched/impacts=1/4/1/1，生产端只有 event 1/4，rebaseline 后无 event 5/8、spawned/retired=1/1，最终新 receiver stats 断言 RED。更早两次 `protocol_errors=1` 运行不具 qualifying 正常关闭基线。CI 执行语义也因缺新测试和旧 34 计数 RED，workflow 更新并改 35 后 GREEN；macOS 35 仅为配置。

四项实际变异为：

- 只跳过第二 send：`fire_only_two_requests`/正常关闭 RED，`fire_sent=1`，server 1/4/1/1，无 event 5/8，生产 1/1。
- 只删除 unbind 与换代 bind 两处 combat key reset：`fire_sent=2` 但第二 RETIRE RED，server accepted/rejected=1/1、events=4、launch/impact=1/1，无 event 5/8。bind-only memset 探针因 unbind 已清 key 而 GREEN，不计入四项。
- 只跳过生产 remote projectile rebaseline：fire-only 两发及 RETIRE 完成，生产第二代 id=1 STALE，stale=1/errors=1、REJECTED，无已应用 event 5/8，生产 1/1。
- 只保留 replica 的 `largest_projectile_id`：server accepted=2、launch/impact=2/2，生产仍以 stale=1/errors=1 拒绝第二代 id=1 并 REJECTED，证明 id 重启断言有效。

每项都经 SHA-256 精确恢复，并在下一项前 reload **1/1 GREEN**。Tasks 1–2 任务级评审为 **spec compliant + quality Approved，无 findings**；当时精确 focused **18/18 PASS**，不是 Task 3 复跑。

新增 `CRY-NETWORK-PROJECTILE-PRODUCTION-RELOAD-001`，仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级旧条目。

Task 3 Steps 1–3 已完成。final whole-branch 独立评审 **Ready=Yes，zero Critical/Important/Minor**；精确 focused **18/18 PASS（28.44 秒）**（`build-baseline/production-reload-final/01-focused.log`），fuzz-final **36/36 PASS（6.58 秒）**（同目录 `02-fuzz.log`），ASan+UBSan/LSan **14/14 PASS（25.13 秒）**且无 sanitizer/leak 诊断（`build-combat-asan/production-reload-final/02-asan-ubsan-lsan.log`）。直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**，canonical remote TSan CTest **1/1 PASS（0.28 秒）**，原始日志在 `build-combat-tsan/production-reload-final/`。

默认与 Snowflake-enabled no-tests、完整普通构建及显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。默认 no-tests `core_app` 在全量后复建成功（`build-baseline/production-reload-final/09-no-tests-after-full.log`），Snowflake-enabled no-tests 此前已通过。

未过滤 CTest 实测 **657 total = 653 executed PASS + 4 个既有 SKIP + 0 FAIL（371.83 秒）**，见 `build-baseline/production-reload-final/07-full-ctest.log`；四个 SKIP 为 D3D12 dependency gate 和 `test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported` 三个 core_app NM 能力合同，不计 PASS。仓库 naming/source-encoding/CI semantics **3/3 PASS（3.58 秒）**，见 `build-baseline/production-reload-final/08-repo-contracts.log`。

首轮验证提交 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4` 的 crash-build/contract-compat/CTest-config **3/3 PASS（173.26 秒）**，见 `build-baseline/production-reload-final/10-final-head-contract-218d50f9.log`。推送前远端 `f8f6a823049c3f3ac4db72c84c78ab3199e3bc4f` 为本地祖先且工作区干净，fast-forward 后远端为 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4`；没有强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR=`[]`，没有创建 PR。

Step 6 正在执行最终状态事务：最终状态提交不预写自身 SHA，必须在该提交重跑同一三项合同后再 fast-forward；最终完整 SHA 由最终 `ls-remote` 和交付回复记录。macOS 35 仅为配置。

生产 reload full-process TSan 因已知 Lua `longjmp` 边界 **NOT RUN（无通过证据）**；未为制造失败而重跑，不是 PASS，也不构成全进程 Lua/core_app TSan 证据。


## 补充（2026-12-11）：生产组合 INFLIGHT 的 SPAWN 屏障与无早退换代

Tasks 1–2 实现提交为 `49c106b17e1ede1f2ee319d0c8bca79a13585ae1`，只增加测试 sibling、`INFLIGHT=1` driver 分支、CTest 注册和 CI 选择；`break_projectile_replica.c`、`break_combat_session.c`、`core_app_net_transport.c` 等生产文件在临时变异后均精确恢复，最终提交**没有生产代码变化**。新 `test_core_app_network_remote_projectile_production_inflight` 复用真实生产 core_app 服务端、正式 `core_app --connect --world-replication` 和独立 fire-only 端，共享 lifecycle scenario 但使用独立 WORK_DIR；原单发与 quiescent RELOAD 不变，INFLIGHT/RELOAD 互斥。共享 User 不是通用多人身份。

### frame-450、第一 SPAWN 与接收证据归属

新 `combat-projectile-fire-only-inflight` 在 clock-offset READY、TLS/AUTH-v2/welcome 和初始 25 帧后，必须等到 level-1 CSNP `frame_id>=450` 才发送 sequence=1，不靠固定 sleep。首发之后必须实际收到 canonical SPAWN(event=1,projectile=1,level=1)，才允许 snapshot-only 等待 level 2；level 2 先到或任何 level-1 RETIRE 先到都失败。首发的真实 SPAWN 是存在性屏障，而不是把写入 socket 当成弹丸已出生。

进入 level 2 后，从该代首个 snapshot 建立局部 `first_frame` 并等待 25 个该代实际 fixture frames，再发 sequence=2 并等待 level-2/id=1 RETIRE。fire-only 只以 canonical decode 驱动调度，不创建/应用 manager/store/receiver，不调用 `projectile_process()`，不输出 receiver stats；生产 `core_app --connect` 的 trace/stats 才是唯一接收端证据。新 kernel 每代 projectile id 和 BRCE transaction 从 1 开始，request sequence 则按连接到 2。正常关闭仍是 peer EOF → server `runtime_stopped` → launcher EOF，只有两次真实发送和全部检查成功才接受。

### 实测事件、清理和同容量证明

生产端严格事件为 event=1 spawn(id=1,level=1,active=1)、level=2 rebaseline(active=0)、event=3 spawn(id=1,level=2,active=1)、event=6 retire(active=0)；rebaseline 前没有旧代 RETIRE。共享 Session 事件为 BRPJ SPAWN=1/3、BRCE SHOT=2/4、BRCE DAMAGE=5、BRPJ RETIRE/IMPACT=6。旧 domain/pending 清槽不触发完成回调；receiver 清 active 槽、重置代内 projectile 高水位而保留 event 高水位。

最终 `session=1 level=2`，该次实际 `applied=219 acks=219`，`rebased=1 need_full=0 errors=0`，spawned/retired=2/1，stale/rejected/overloaded/active=0，projectile level=2，initializations/rebaselines=1/1。219 只是本次观测；driver 仍动态捕获并要求 applied==acks>=2。server 为 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2 accepted=2 rejected=0 duplicates=0 events_sent=6 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=1 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=6 projectile_send_failed=0`。BRCE/BRPJ 6/6 来自三条对应事件、每个两个接收者各一份，不与生产端应用次数混写。fire-only 精确为 `fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`，有真实 session-2 welcome；三进程均 0，port 文件清理由 driver 检查。

直接 `projectile_replica_new_kernel_can_restart_projectile_ids` 将 replacement domain 容量从 2 收紧为 1，第二次 launch 仍成功且 projectile id=1，直接证明同容量下旧 pending 槽已释放；加强前基线也通过，未因此引入生产修复。

### 有效旧 RELOAD RED、四项变异与当前门禁

Qualifying RED 暂让 INFLIGHT 使用既有 `combat-projectile-fire-only-reload`：server/receiver/fire-only 三进程均先返回 0，旧行为实际为 event 1/4→rebaseline→5/8、spawned/retired=2/2，server accepted/events/launched/impacts/BRPJ=2/8/2/2/8，最后由新 INFLIGHT receiver stats 断言 RED；没有使用 unknown CLI、构建失败或提前退出。首次暂存 attempt 的 fire-only receive failure **当时根因未确立（后续证据见文末）**，未用作 qualifying RED，未改代码掩盖，也不声称已修复。CI 执行语义因缺新测试和旧 35 计数先 RED，workflow 更新并改 36 后 GREEN；macOS 36 仅为配置。

四项实际变异为：

- 删除 receiver rebaseline 清 active 槽的 `memset`：直接 active=0 检查与生产 transition active=0 均 RED，生产残留 active=1；恢复后 INFLIGHT+replica **2/2 GREEN**。
- 旧代 unbind/clear 额外发 canonical RETIRE：成为旧代 event=3，在第二发前被无早退断言拒绝；server 只 accepted=1/events=2/launched=1。后续 receiver SIGPIPE 为 fire-only 退出后的次级现象。恢复后 INFLIGHT **1/1 GREEN**。
- 保留 replica `largest_projectile_id`：第二代 id=1 STALE，生产 spawned/retired=1/0、stale/errors=1/1，server/fire-only 仍完成第二发；恢复后 INFLIGHT **1/1 GREEN**。
- 删除 transport unbind/bind 两处 combat key reset：第二请求 rejected，server accepted/rejected=1/1、只有一代 launch，第二 RETIRE RED；恢复后 INFLIGHT **1/1 GREEN**。

每项都经 SHA-256 精确恢复，最终生产 diff 为空。Tasks 1–2 integration/direct **4/4 PASS**，当时最终精确 focused **19/19 PASS**，不是 Task 3 复跑。Tasks 1–2 任务级评审为 **spec compliant + quality Approved，无 findings**。

新增 `CRY-NETWORK-PROJECTILE-INFLIGHT-RELOAD-001`，仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级旧条目。

Task 3 Step 1 final whole-branch 独立评审为 **Ready=Yes，zero Critical/Important/Minor**。Step 2 精确 19 项 focused 复跑 **19/19 PASS（28.61 秒）**（`build-baseline/inflight-final/01-focused.log`），fuzz-final **36/36 PASS（6.60 秒）**（`build-baseline/inflight-final/02-fuzz.log`），ASan+UBSan/LSan **15/15 PASS（24.71 秒）**且无 sanitizer/leak 诊断（`build-combat-asan/inflight-final/02-asan-ubsan-lsan.log`）。直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**，canonical remote TSan **1/1 PASS（0.28 秒）**，原始日志在 `build-combat-tsan/inflight-final/`。

默认和 Snowflake-enabled no-tests、完整普通构建及显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。Step 3 首轮完整 **658** 项实际 **3 FAIL**；修正后的复跑以最终记录为准。**658 = 654 PASS + 4 个既有 SKIP + 0 FAIL** 仍为 projection，不是实测完成结果，SKIP 不计 PASS。仓库合同、文档 commits、最终 HEAD 合同和远端交付均为 **PENDING**，Steps 3–6 未完成；不转记上一 reload 切片的数字。macOS Snowflake 36 项仅为选择配置。

生产 INFLIGHT full-process TSan 因已知 Lua `longjmp` 边界 **NOT RUN（无通过证据）**；未为制造失败而重跑，永不写成 PASS，也不构成全进程 Lua/core_app TSan 证据。该 INFLIGHT 切片当时的通用取消协议、自动重连、通用多人身份、生产客户端 BRCF/BRCE/Aspect/伤害/死亡、远端实体/资源/表现、远端 Launch、位置/物理复制、预测、动态 Cry、跨机和实体平台/GPU 仍未交付或未验证；后续窄 BRCE 接收不回溯改变该历史边界，当前事实见下文，长期 CryENGINE parity 继续 active。


## 追加：网络生产组合门禁修正（2026-12-11）

首轮完整 658 项为 **3 FAIL**，第二轮为 **1 FAIL**；没有把串行重试当作通过。随后定位并修正测试客户端的停止后 `ECONNRESET` 分类、预测旧 90-tick 终点竞态、同 tick 等待匹配指纹，以及旧 tick 的实际保留前驱/fresh-World 前提。真实 RST、错误指纹和旧 revision 仍按边界拒绝；没有生产源码或 Snowflake 改动。错误的容量/FULL-retry 方案已撤回。

修正后并行压力 **60/60 轮 PASS（114.52 秒）**，focused **19/19 PASS（24.60 秒）**，fuzz **36/36 PASS（6.55 秒）**，ASan+UBSan/LSan **16/16 PASS（26.58 秒）**。最新 scoped 独立评审 **Ready=Yes，零 Critical/Important/Minor**。完整日志与 RED/撤回证据见 `docs/superpowers/specs/2026-12-11-core-app-projectile-inflight-reload-design.md` 末节及 `docs/design/client_prediction.md` §12。最终未过滤全量实测 **658 = 654 PASS + 4 个既有 SKIP + 0 FAIL（377.02 秒）**（`20-full-final-code.log`），修正提交为 `d6f96c74eceff505a466939f5fb1e6e3637578fa`；首轮文档提交与最终 HEAD 合同 **3/3 PASS（185.70 秒）**；fast-forward 远端为 `1523f33649054c2918113fad1d56277909e44304`，Actions **NOT RUN**、PR=`[]`，最终状态事务见状态页；生产 INFLIGHT full-process TSan 继续 NOT RUN。

## 补充（2026-12-11）：`core_app --connect` 的 BRCE 镜像与换代生命周期

实际提交为 Task 1 `22131d34289b30d6014192ca03441c33416de4c0`、Task 2 `723444ce1497fd3fa152c9ae75bd7f183cb35d10` 和评审修复 `64ff9290f68243310d740c35061bb6fa8f3a34b1`。这收窄了此前“正式生产客户端没有 BRCE receive”的历史边界，但不把独立 `test_core_app_net_client combat_process()` 的手写状态冒充为生产实现；现在实际生产宿主是 `core_app_remote`。

### 值所有权、固定身份与只读 API

`CoreAppRemoteClient` 直接以值嵌入 `CoreAppRemoteCombatMirror combat`，事件热路径不分配堆内存，mirror 不拥有 socket、World 或权威 kernel。source/target 只覆盖既有 core_app combat fixture：分别由 `BreakOnlineHandle {1,1}`、`{2,1}` 经 `break_aspect_aoi_id()` 得到持久网络 id，不使用 ECS 局部 Entity index，也不提供通用多人/NPC/跨 World 路由。

公开查询保持同步只读：

```c
bool core_app_remote_combat_state(const CoreAppRemoteClient *client,
                                  BreakNetEntityId target,
                                  CoreAppRemoteCombatState *out);
```

`CoreAppRemoteCombatState` 是 target、level、transaction、health、dead、valid 的值拷贝。NULL client/out 或未知 target 返回 false 并清零非 NULL out；已知固定 target 在无健康时返回 true、保留 target 且 valid=0。`CoreAppRemoteStats` 尾部依次追加 shots、damage/death/revive、duplicates、event highwater、target、health level、health、dead、valid 共十一项；前六项是连接生命周期诊断，无效健康时 target/level/health/dead/valid 全零而真实计数保留。最终 `network_client_stats` 在原 projectile 字段后追加这些值，既有字段和顺序不变。

### dispatch、原子状态与 CSNP 顺序

`remote_dispatch()` 的 `BREAK_NET_MESSAGE_ID_COMBAT_EVENT` 分支要求已接受非零 CSNP，再检查 outer `BREAK_COMBAT_WIRE_VERSION` 并调用既有 80 字节 canonical decoder。pre-CSNP、version/decode、level/身份/事务/状态、低 id 和同号异内容错误均不提交镜像并沿 terminal failed 传播；宿主只计一次 protocol error。最新完全相同 canonical 事件只增加 duplicates，不写第二条业务 trace。

SHOT 不写健康或健康 transaction；DAMAGE 采用权威健康但不自行设置 dead；DEATH 检查已观察 DAMAGE 前驱或独立死亡事务规则；REVIVE 要求已死亡、weapon=0、正健康和更大 transaction。所有 kind 先完整预检，再一次性提交 last_event/highwater、对应计数与可选 target 状态。业务 trace 包含 kind/event/level/transaction/source/target/weapon 及应用后 health/dead/valid；trace 写失败是 post-commit FAILED，保留镜像且不加 protocol error。`core_app_remote_combat_state()` 与缓存 stats 在该失败后保持一致。

首个合法 CSNP 的 World 初始化成功后接受 combat level 1。严格更高 CSNP 的顺序是：既有 World rebaseline → 既有 projectile receiver rebaseline → combat `accept_level` → 刷新 stats/写 `network_client_combat_rebaseline level=N health_valid=0` → 更新 remote accepted level 并 replay pending World。combat 只清当前代 level/health/dead/transaction/valid/origin，保留固定身份、累计 kind/duplicate 计数、event 高水位和最近事件；同代不清，旧代事件先被 level 门槛拒绝。不存在 World/BRPJ/BRCE 跨资源回滚。target-limited run 不 reset combat；destroy 对值镜像无额外释放，不改变既有 TLS/socket/World/projectile 销毁顺序。

### 实际证据与未完成事项

Task 1 的合法 DAMAGE 在 apply 桩上取得直接行为 RED（1/10 PASS），实现后 10/10；Task 2 的旧生产 canonical 和真实单发回路分别因没有 BRCE trace/stats 而 RED。五项变异覆盖 apply 省略、换代保留 valid、最新重放分支删除、重复 DEATH 接受和 DAMAGE transaction 放宽，均 RED 后按 SHA-256 恢复 GREEN。reload/inflight 的四个 transaction=2 oracle 字符串按真实 trace 修正为 1，未改生产代码。Task 2 最终 focused **10/10 PASS（5.67 秒）** 见 `build-baseline/task-2-evidence/final-green.log`；评审修复的 canonical+auth **2/2 PASS（5.73 秒）** 见 `fix-round1-tests.log`。完整 RED/GREEN、fixture 和 mutation 路径见规格 §10 及 Tasks 1–2 报告，本次文档同步未重跑。

canonical peer 到真实生产 CLI 的正常、早期/冲突拒绝、四类无效输入和 level 2 换代证明全部四种 kind、完全相同重放及 INVALID 错误矩阵；四类无效输入均为实际 CLI=2、errors=1、业务镜像全零且无业务 trace。`combat_trace_failure` 明确只是 `test_core_app_remote_driver` 的组件证据：两次 run 都 FAILED、errors=0、已提交 health=93/valid=1 保留，不属于上述生产 CLI 证据。真实 core_app 生产服务端到生产客户端的三个三进程组合只证明 SHOT/DAMAGE，单发/reload/inflight 的 shots/damage/highwater 为 `1/1/3`、`2/2/7`、`2/1/5`。不得把 canonical DEATH/REVIVE 写成生产服务端证据。

`CRY-NETWORK-REMOTE-COMBAT-001` 不回溯升级旧条目。生产 BRCF、战斗 Aspect、通用身份、真实远端 Actor 实体/资源/动画/布娃娃/音频/死亡表现及动态 Cry 仍开放；macOS Snowflake **37** 仅配置。Task 3 whole-branch 最终评审与 final-code 门禁见下文；验证提交的最终 HEAD 合同由 Task 3 report 记录。首轮 Step 5 已普通 fast-forward 至 `201271a53977d30eab8b2783689c8d4ec8f166d8` 并经 post-push `ls-remote` 确认；CI NOT RUN（无 Actions 行，不是 PASS），PR=`[]` 且未创建。最终状态 HEAD 不预写自身 SHA，须重跑三项合同后再由 controller fast-forward，后续 Step 6 交付 PENDING。生产三进程 full-process Lua/core_app TSan 继续 NOT RUN，长期精确 CryENGINE parity 继续 active。


### BRCE remote 宿主的最终评审和验证（2026-12-11）

修复提交 `750b1d321b810f8b89e9162b847fc1eb33055986` 后，agent-787 scoped 复审确认三项发现全部 **ADDRESSED**、无新破坏、deferred Minor 已解决，零未关闭 Critical/Important/Minor。生产 CLI 现对 wrong outer version、截断、尾随零字节、非法 canonical 字段和早期输入证明 errors=1、零业务镜像及无业务 trace；组件另证明 INVALID→sticky FAILED。`combat_trace_failure` 继续只作为组件 post-commit 证据，保留 health=93 且 errors=0。

Task 3 新鲜结果为 focused **10/10（5.60 秒）**、fuzz **36/36（6.64 秒）**、ASan+UBSan/LSan **19/19（26.75 秒）**；TSan 直接 mirror/projectile Session/combat Session/replica **10/10、10/10、36/36、10/10**，canonical remote-combat **1/1（1.06 秒）**。适用 sanitizer 无诊断；生产三进程 full-process Lua/core_app TSan NOT RUN。两种 no-tests、完整普通构建和全部显式 fuzz targets 均通过，既有 Lua `tmpnam` 警告不变。

首轮完整 **660 = 655 执行 PASS + 4 SKIP + 1 FAIL（377.74 秒）**，唯一失败是规格中性命名合同。仅把“受限角色称谓”改为“角色生命”，1/1 覆盖 GREEN 后完整复跑为 **660 = 656 执行 PASS + 4 个既有 SKIP + 0 FAIL（378.59 秒）**；SKIP 不计 PASS。全量后 no-tests 和 naming/source-encoding/CI semantics **3/3（3.54 秒）**通过。两次 sanitizer 构建的初次 exit 2 均已定位为自动 regeneration 前的陈旧 Makefile 目标规则，单项 probe 与原完整构建留档通过，没有生产或测试改动。

证据根为 `build-baseline/task3-final-20261211-163524/`、`build-combat-asan/task3-final-20261211-163524/`、`build-combat-tsan/task3-final-20261211-163524/`。完整命令/时间、验证提交 SHA 和该 HEAD 的最终合同输出见 Task 3 report；不预写自身提交结果。首轮 Step 5 已到 `201271a53977d30eab8b2783689c8d4ec8f166d8` 并经 `ls-remote` 确认，CI NOT RUN、PR=`[]`；Step 6 最终状态 HEAD 不预写自身 SHA 或声称已推送，其合同和后续 fast-forward 按实际结果记录，长期 CryENGINE parity 继续 active。


## 补充（2026-12-11）：`core_app --connect` 的独立 combat Aspect receiver 与有序收敛

Tasks 1–2 实现为 `48ab8edd3238e59a2e372012d25f7c250ee88d02` 和 `796b1ece81a9766d018857b5e706c43281c88059`，容量校正为 `8108073ec288a4415a1c780f3818253a5d020123`，Task 2 评审修复为 `b0db0936b4d6aad5eb7cd7d9643bedcd66f418ce`。这是上文 BRCE 镜像之后的独立追加，不回溯升级 `CRY-NETWORK-REMOTE-COMBAT-001`。

### 宿主所有权、公开观察面与销毁

`CoreAppRemoteClient` 新增 `CoreAppRemoteAspectReceiver *aspect` 和 `combat_health_sequence`。receiver 独立拥有固定 combat 8-schema store、receive-only Aspect session/bridge 和本地 manager，不与 projectile manager 共享所有权，不创建 socket 或重复认证。store 是 **3 slots / 2 logical objects**：保留 index 0，adopt User `{1,1}` 与 Chaser `{2,1}`；Aspect 7=I32 health、8=U32 flags，首片 base 必须等于 canonical schema hash。

首个合法 CSNP 前 BRFG 返回 REJECTED、一个 protocol error 且不创建 receiver；World-only 不分配，非 combat schema/base mismatch 为 INVALID。真实 envelope 以 borrowed payload 同步进入 manager→bridge，owner 每次 `break_aspect_session_drain(session,1)` 并排空当前 completion；不直接调用 store apply。只有目标 record epoch 前进才更新公开投影和 observed sequence，User/duplicate 不制造目标变化。缺 7/8、DORMANT/DESTROY 使 health/flags/valid 失效。

公开 `CoreAppRemoteAspectState` 含 target、record_epoch、observed_sequence、health、flags、valid；`core_app_remote_aspect_state()` 对 NULL/unknown/no-receiver 清零并失败，已知 target 可返回 valid=0。`CoreAppRemoteStats` 尾部十六项依次暴露初始化、applied/rejected/drained、duplicate/pending、目标投影、BRCE health sequence、converged 和 false→true 次数。无 receiver/BRCE-only 的新字段为零。

只有新提交 DAMAGE/DEATH/REVIVE 推进 health sequence，SHOT/duplicate 不推进。`core_app_remote_combat_aspect_converged()` 要求两个有效状态、相同 target/health、flags 只有 bit0 且等于 dead、非零 sequence 和严格 `observed_sequence > combat_health_sequence`。未知 flags 或暂时 health mismatch 只令 converged=0，不增加协议错误；只有 false→true 增加累计边沿。post-commit trace failure 返回 FAILED、保留观察且不加协议错误。

更高 CSNP 顺序为既有 World→projectile→combat 成功后，清 health sequence/converged 并调用 Aspect invalidate，再写实际 valid 的 rebaseline trace、提交 accepted level/pending replay。bridge/store 高水位、record/observed 诊断和累计计数保留，不做 Aspect bridge rebaseline；同代不清，旧代 STALE。run(target) 不 reset receiver。destroy 在 projectile/World/TLS/socket 前按 manager→session→store 销毁并无条件清指针，NULL/半初始化安全。

### 初始 CSNP 评审回归和 per-slot 修复

真实服务端最初在 welcome 后以 BRFG sequence 3 先于 CSNP，触发 receiver 的正确 REJECTED。`796b1ece` 的 transport-wide one-pump skip 使生产组合可运行，但 Task 2 评审发现：CSNP pop 后 encode/send 失败会在恢复 pump 发 pre-CSNP BRFG；另一 session welcome 还会抑制或 coalesce 既有 peer 的 Aspect 更新。

三个新 `test_core_app_net_transport` 用例分别在真实 reactor send 边界注入一次性 OVERLOAD、让真实 `core_app_snapshot_encode()` 零容量失败一次、并建立两个 session 验证既有 peer 更新隔离。旧实现均为行为 RED：两个失败用例恢复时 `snapshot=1 brfg=2 brfg_before_snapshot=1`，two-session 用例缺第一 peer 的一次新 BRFG；最终 RED **167 passed / 3 failed / 170 total**。早期 segfault、synthetic identity 和多余 empty-pump 期望是夹具历史，不冒充额外产品缺陷。

`b0db0936` 删除全局 skip，加入 per-slot `aspect_initial_csnp_sent[]`：真实 CSNP encode+send OK 后才置位；OVERLOAD/encode/CLOSED/其它失败不置位；release/add 清零，move 随连接转移，后续 level 不清。Aspect sync 对同槽检查该 flag，无 BRFG buffering 或 receiver 早期放宽。修复后 transport **1/1 PASS（7.22 秒）**，最终 focused **15/15 PASS（24.56 秒）**，包含旧 Aspect 精确两初始记录/value 与 combat reload 回归。

### 实际证据、变异和剩余门禁

Task 1 的 getter 与 receiver/predicate 分别先 RED（**12/13 passed**；**0/8 cases、12 failed assertions**），实现后 **13/13、8/8**，focused **6/6（0.02 秒）**。修正三槽 fixture、include/指针/DTO、wire buffer 和 borrowed packet 生命周期，没有把构建错误当行为 RED。Task 2 CI 选择 RED→GREEN；旧 canonical `expected six target projections, got 0` 与旧真实单发缺新 stats 是 qualifying RED。故意 health=92 mismatch 的独立 Aspect/BRCE 列表及实际 valid rebaseline trace 为夹具修正。

五项变异均 RED、SHA-256 精确恢复并 GREEN：跳过 dispatch、epoch `>`→`>=`、sequence `>`→`<=`、invalidate 保留有效状态、忽略 BRA1 rejected delta，对应覆盖集合分别恢复为 **2/2、1/1、2/2、3/3、1/1**。Task 2 实现后的 **12/12（5.61 秒）** 不与修复后的 15/15 合并。

新 **`CRY-NETWORK-REMOTE-COMBAT-ASPECT-001`** 的证据分层为：

- **source-derived + unit/focused**：真实 getter/store/session/manager、严格 predicate、失败原子性、DORMANT/DESTROY、invalidate/reproject 和查询/stats；不是 socket 证据。
- **real production-client/canonical-test-peer Linux loopback**：六次目标投影、五次 false→true，覆盖乱序/duplicate、92 暂时不匹配、DEATH/REVIVE 和 level 2；最终 epoch=6、observed=25、health sequence=23、health=93/flags=0/valid=1/converged=1。early/schema 由真实 CLI=2，trace failure 只属组件。**canonical DEATH/REVIVE 不是生产服务端 DEATH/REVIVE。**
- **real core_app production-server/production-client Linux loopback**：single/reload/inflight 的 applied/drained=`2920/2920`、`2900/2900`、`2910/2910`，epoch=`2828/2810/2819`，严格 sequence=`6535>552`、`6551>2183`、`6515>2190`，最终均 health=93/flags=0/converged=1；reload/inflight 证明 level-2 invalid→新 BRCE→再收敛。fire-only 只读有界 trace，不是接收端。

本段首版只同步 Tasks 1–2 事实；后续 whole-branch 最终评审、fresh 门禁及 deferred Minor 关闭结果见末节。macOS Snowflake **39** 仅配置，生产 full-process Lua/core_app TSan NOT RUN。生产 BRCF、通用 Aspect schema/身份、远端 Actor 表现和动态 Cry 仍开放，CI/远端交付 PENDING，长期精确 CryENGINE parity 保持 active。


### combat Aspect 宿主最终评审与验证（2026-12-11）

最终修复提交 `b7fe43812181f6bca0ae60ad797724b4335a5222` 仅把 peer INVALID/REJECTED 计入 `protocol_errors`，本地 OOM/FAILED 原样进入既有 terminal/sticky 路径；真实 `PlatformThread` 非 owner getter 查询证明 epoch 不泄漏且 owner 状态不变。agent-793 scoped 复审将两项发现标为 **ADDRESSED**，无新破坏，deferred Minor 关闭。host 故障用例是组件 driver 的一次性本地结果注入，不是实际 allocator exhaustion 或生产 CLI 注入。

最终代码 fresh 门禁：focused **15/15（24.58 秒）**、全部 fuzz **36/36（6.55 秒）**、默认/Snowflake no-tests 构建通过；ASan+UBSan/LSan **22/22（26.49 秒）**；TSan 直接 **8/8、13/13、12/12、10/10、36/36、10/10** 和 canonical socket **1/1（0.54 秒）**，无 sanitizer 诊断。完整普通构建和全部 29 个显式 fuzz targets 通过。

首轮未过滤 **662 = 657 PASS + 4 SKIP + 1 FAIL（373.20 秒）** 唯一失败是规格中性命名；仅改一行文档措辞，覆盖 **1/1 GREEN（3.56 秒）** 后完整复跑 **662 = 658 PASS + 4 SKIP + 0 FAIL（370.31 秒）**。全量后默认 no-tests 和仓库合同 **3/3（3.56 秒）**通过。原始失败、修正、复跑及 sanitizer 重配置日志均保留在 `task3-final-b7fe438-20261211-202816/` 证据根。

验证文档提交后的 crash-build/contract-compat/CTest-config 在精确 HEAD 上执行，完整 SHA/输出及任何文档 HEAD 改变后的复跑由 Task 3 report 记录。首轮 Step 5 推送与 CI/PR 实际收据见末节；Step 6 最终状态提交须 fresh 合同并由 controller 最终推送，此前 PENDING。macOS 39 仅配置，生产 full-process Lua/core_app TSan NOT RUN。长期非目标和完整 CryENGINE parity 不因此关闭。


### combat Aspect 首轮 Step 5 收据与 Step 6 本地事务（2026-12-11）

实际首轮推送将 `origin/cryengine-behavior-parity` 从 `9cf0398b407e5418d73554e0d36a35edfffa915f` 普通 fast-forward 到 `00ec0ebfcde816ac0d4825e2215abbb95d17f969`，post-push `ls-remote` 精确一致。Actions 无行，CI **NOT RUN**，不是 PASS；PR=`[]`，未创建。没有强推或 master 合并，Step 5 已完成。

Step 6 本地状态提交仅记录这一首轮事实，不包含自身 SHA、不声称自身已推送。其精确 HEAD 须重新通过三项合同，再由 controller 普通 fast-forward 并以 `ls-remote` 确认；最终完整 SHA 仅由 controller 的最终远端输出/回复记录，Step 6 在此之前 PENDING。

这不改变本地 OOM/FAILED 用例的一次性组件本地结果注入性质，不合并 canonical 与生产拓扑。macOS 39 仅配置，生产 full-process Lua/core_app TSan NOT RUN，所有长期非目标保持开放。


## 补充（2026-12-11）：正式生产客户端的 projectile 致死组合验收

实现提交 `7f6afba85ec39f1ea0db8ef33ea0f3d0328d8199` 和三项评审合同修复 `83ea4b7062f03fbaa078856948a32cb71c9c3317` 在既有生产 core_app 服务端、正式 `core_app --connect` 与独立 fire-only 端上新增 LETHAL 验收。Task 1 与合同修复的独立 scoped 评审清洁。永久差异只在测试、CTest 注册和 CI 选择；`core_app` 权威伤害、remote receiver、wire/id/registry、CLI、Snowflake pin 和源 scenario 没有永久改动。

### 实际宿主行为与屏障

fire-only 以 sequence/projectile id 1..16 逐发触发，等待同 level/id 的 IMPACT RETIRE。第 15 发后必须读到生产 receiver 的 DAMAGE 59、DEATH 60、RETIRE 61 和 Chaser Aspect health=-5/flags=1/valid=1/converged=1，且 observed sequence 严格大于 BRCE health sequence，才允许第 16 发。完整行读取的共同 30 秒 deadline 覆盖外循环与内循环；fire-only 不创建或应用 receiver，证据归于正式生产宿主。

最终 receiver 应用 16 个 SHOT、15 个 DAMAGE、唯一 DEATH、零 REVIVE，health=-5/dead=1，Aspect health=-5/flags=1/converged=1，projectile spawned/retired/active=16/16/0。关键顺序为 59/60/61→62/63/64，DEATH 后无新伤害；BRCE-only highwater=63 与 projectile RETIRE 64 分开断言。14 个普通 true 收敛边沿加 1 个 coalesced 致死对边沿精确为 15，而不是把 SHOT 16 错算为第 16 个健康边沿。

加强后的 driver 对真实 trace 同时检查 14 个 pre-59 边沿、15 个总边沿、致死对之间无目标 Aspect/true 收敛以及之后的严格有序致死收敛。两个 validator-only 负副本覆盖中间 Aspect 和 pre-59 计数位置错误。`prepare_lethal_scenario()` 另验证唯一插入点、零预存 key-up、结果唯一性、长度/位置及移除插入后逐字节还原；两个负夹具在生产启动前执行并通过。

### 变异收据与未关闭事项

三项变异都实际 RED、反向 Edit 后以 SHA-256 恢复并 GREEN：漏 DEATH 使 BRCE dead=0 而 Aspect flags=1、converged=0，pre-16 屏障在界内失败；删除 dead-target early return 使 server events_sent=66，但正式 receiver 的 `(next.valid && next.dead)` DAMAGE 准入规则在提交前 REJECTED，driver RED，未观察到 health=-12 的客户端提交；fire-only 上限改 15 使 fire/shots/BRCE highwater=15/15/60，缺 SPAWN 62/SHOT 63/RETIRE 64，RETIRE 61 仍存在，后续 SIGPIPE 只是次级进程症状。

最终 lethal+single+reload+inflight+CI semantics 为 **5/5 PASS（0.56 秒）**，verbose lethal **1/1 PASS（0.27 秒）**。server BRCE/BRPJ 64/64 为双份发送，fire-only `fire_sent=16 closed=1 protocol_errors=0 launcher_eof=1`，三进程正常关闭且 port 文件清理。原始证据仅在排除目录 `build-baseline/projectile-lethal-task2-*`。

新增 **`CRY-NETWORK-PROJECTILE-PRODUCTION-LETHAL-001`** 仅含 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级旧条目。canonical REVIVE 与本切片无关；生产 BRCF、生产 REVIVE、remote presentation、动态 Cry 和通用身份不因此交付。该段为前半快照时点；clean whole-branch/scoped 评审与 fresh 本地门禁见末节，精确 HEAD 合同见 Task 2 report。Step 6/CI/远端交付 PENDING；macOS **40** 仅配置，生产 full-process Lua/core_app TSan NOT RUN。


### LETHAL 最终评审和 fresh 集成门禁（2026-12-11）

whole-branch 无实现侧缺陷；agent-797 对 TSan 计划修复为 **ADDRESSED、无新破坏**。本轮 focused **22/22（38.10 秒）**、fuzz-label **36/36（6.86 秒）**、ASan+UBSan+LSan **21/21（50.82 秒）**、direct/component TSan 七项 **99/99**，无 sanitizer/leak/race 诊断；构建分别 **11.74/10.04 秒**。

两种 no-tests **4.67/5.26 秒**，完整普通构建 **4.66 秒**，29 个 fuzz targets **3.99 秒**。未过滤 **663 = 659 PASS + 4 SKIP + 0 FAIL（375.63 秒）**；四个 SKIP 不计 PASS。全量后 no-tests **0.20 秒**，仓库合同 **3/3（3.75 秒）**。

证据根为 `build-baseline/projectile-lethal-final-20261211-230516/`、`build-combat-asan/projectile-lethal-final-20261211-230516/`、`build-combat-tsan/projectile-lethal-final-20261211-230516/`。Step 5 已完成：验证提交 `526a5b04dc74c4b912501edb50eaedfb9097b533` 的三项合同 **3/3 PASS（168.93 秒）**。首轮交付已将 `origin/cryengine-behavior-parity` 从 `f5ca92f34c992f43bf010e435b9a385fce24f280` 普通 fast-forward 到该 SHA，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**，PR=`[]` 且未创建，无强推或 master 合并。本次最终状态提交不包含自身 SHA、不声称已推送；其精确 HEAD 须 fresh 三项合同，再由 controller fast-forward，最终 SHA 由 controller 的 `ls-remote`/最终回复给出，Step 6 在此之前 PENDING。production-lethal TSan CTest 和 full three-process Lua/core_app TSan 未执行，继续 NOT RUN；direct/component 结果不外推。63/15、14+coalesced-1、正式宿主与 fire-only 的证据边界不变。


## 补充（2026-12-12）：scenario 鼠标左键、pad-button 与可重建 corpus

scenario 文法新增：

```text
<tick> key mouse-left <0|1>
<tick> pad-button <pad 0-3> <button 0-15> <0|1>
```

`mouse-left` 只接受这个精确名称，对应 `INPUT_MOUSE_LEFT`（300）与 `CORE_APP_SCENARIO_MOUSE_BUTTON`；原有 `key w`、`space`、单数字键仍使用 `CORE_APP_SCENARIO_KEYBOARD`。`pad-button` 使用 `CORE_APP_SCENARIO_PAD_BUTTON`，pad/button/down 分别存入 `pad`、`key_code`、`key_down`，不把 button 写入 `axis`。负数、越界、down 非 0/1、缺字段或多字段均使整份 scenario 为 INVALID，并保持无部分事件的失败原子性。

`core_app_input_apply()` 对鼠标左键调用既有 `input_set_key()`，对 pad-button 调用既有 `input_set_pad_button()`。pad 轴事件仍会令对应 pad connected；单独的 pad-button 不改变 connected，即使它更新了 disconnected pad 的按钮槽。状态机没有新增伪造 pressed 的行为：同 tick down/up 的最终状态是 released，逐事件 apply 前后的快照仍能观察中间按下，供后续真实边沿消费。这里只交付本地语法和 InputState 应用，不表示远端 BRCF 调度或网络发送已经接入。离线 `core_app` 的 scenario 支持检查与 tick 循环最初漏了 `pad-button`（离线运行 rc=2），终审修复轮已接入，离线 scenario 现可使用 `pad-button`。

`fuzz_core_app_scenario` 的合法基准、`accept-every_command` 和 `accept-same_tick` 覆盖新语法；接受检查逐事件验证 KEY source/鼠标 300 对应关系以及 PAD_BUTTON 的 pad、button、down 和未复用 axis 约束。敌意替换和固定 reject 样本覆盖非法 pad/button/down、负值、缺/多字段及未知 mouse 名。corpus 现为 50 份（10 accept、40 reject），只能由同一生成器重建并回放：

```bash
cmake --build build-baseline --target fuzz_core_app_scenario -j3
build-baseline/fuzz_core_app_scenario --emit-corpus engine/tests/data/core_app_scenario_corpus
build-baseline/fuzz_core_app_scenario --replay engine/tests/data/core_app_scenario_corpus/*
```

生成器仍以二进制模式写全部样例；既有 CRLF、NUL、控制字节和边界样本不能用文本转换或手工重写。

## 补充（2026-12-12）：`core_app --connect` 的 scenario 输入与 BRCF 发送

正式远端客户端现在把既有 `--scenario`/`--input-bindings` 传入 `CoreAppRemoteConfig`（深拷贝路径，所有权与 host/CA 一致）：

```bash
core_app --network --connect 127.0.0.1:PORT --world-replication \
  --client-ca CERT --psk-env CORE_APP_TEST_PSK --trace client.trace \
  --scenario engine/tests/data/core_app_remote_fire_production.scenario \
  --input-bindings engine/tests/data/core_app_remote_fire.bindings
```

- `core_app_remote_open()`（`core_app_remote_create()` 为其包装）在联网前加载 scenario 与 bindings；文件缺失或无效、`fixed-dt-ns` 不等于 `CORE_APP_FIXED_DT_NS`、未知 action 或 remote 不支持的命令（如 `level`）直接失败，不建立连接，stderr 输出 `core_app: --scenario|--input-bindings PATH: 原因`，返回 `BREAK_RUNTIME_INVALID`。
- `CoreAppRemoteInput` 拥有 `CoreAppInput`、`BreakKernelActionMap`、scenario 游标和固定上限（`CORE_APP_SCENARIO_MAX_EVENTS`）的 fire 队列，不拥有 socket、World、权威 kernel 或 combat runtime。`core_app_remote.c` 仍是唯一 Snowflake 发送点。
- 只有通过既有 `remote_core_snapshot()` 的 CSNP 才进入输入适配器；非零 frame 必须严格递增。BRCE 只在 mirror 接受且 duplicates 未增长时以 `last_event` 做 SHOT 回执。
- 视图门控、身份（CSNP ECS User `(2,1,1)`/Chaser `(3,1,2)` 与 BRCE AOI `4294967297` 分域）、quit/EOF/timeout 和 origin 信任边界见 `online_session_network.md` 2026-12-12 节。
- `network_client_stats` 只在行尾追加 `fire_edges fire_requests_sent fire_shot_acks fire_view_waits fire_timeouts fire_pending fire_quit_requested`；每次发送前后各写一条 `event=network_client_fire phase=send|sent sequence level view_tick`；`phase=send` 行尾另有 BRCF 的 `origin direction max_distance`。每个收到的 SPAWN 在 `network_client_projectile` 之后另写一条 `event=network_client_projectile_geometry event_id projectile level position direction inherited`。旧字段和顺序不变。

测试：`test_core_app_remote_input`（组件）、`test_core_app_network_remote_input_fire_{peer,reload,timeout,eof}`（canonical TLS/AUTH 对端驱动 `core_app_remote_run`）和 `test_core_app_network_remote_input_fire`（生产 core_app 服务端 + 正式 `core_app --connect` 两进程，不启动 fire-only）。生产 fixture `core_app_remote_fire_production.scenario` 为 `120 key mouse-left 1`、`120 key mouse-left 0`、`400 quit`；选 tick 120 是因为服务端 User 约在 tick 185 后下坠，tick 300 开火会被阻挡，而 launcher 的 50 ms 轮询下认证约在 server tick 37–55。某次运行观测到真实回路 BRCF view_tick=122（随认证时点变化，测试不断言），edges/sent/acks=1/1/1、health=93。旧 single/reload/inflight/lethal 三进程 fire-only 测试保持原拓扑和断言。Task 6 fresh 门禁通过，验证提交 `d20f6febe51f061e8213e017da60b96390a032cb` 已首轮 fast-forward 推送（自 `1b8a23f34fb6887be9f406f5f65ba9fda235c2bf`，`ls-remote` 一致）；CI NOT RUN（Actions 无行），PR=`[]`；最终状态提交不含自身 SHA，须重跑三项合同后由主代理 fast-forward，此前 PENDING。证据见 `CRY-NETWORK-REMOTE-INPUT-FIRE-001`。

## 补充（2026-12-12）：死亡 Chaser 停止追逐

`app_tick_chaser` 每 tick 先读 Chaser 的 Actor 生命；生命 ≤ 0 时不再执行视线查询、寻路、行为树、转向和 `character_update`，只按原格式写本 tick 的 `event=sim`（位置保持最后一个活着的值）。读取生命失败返回 `BREAK_RUNTIME_STALE`。动态墙（User 进入视线区后出现）抽成 `app_add_sight_wall`，死亡分支也会调用，所以墙的出现不依赖 Chaser 存活。活着时 trace 与之前逐字节相同；离线运行不开 combat，Chaser 不会死亡，离线 trace 不变。

Chaser 位置同时是 object 1 皮肤资源的内容，冻结后不再触发 reload，因此 combat 模式下死亡 tick 之后的 slot 1 reload 完成行、skinned `version` 和共享 `request` 编号会与离线运行不同。`test_core_app_network.cmake` 的 `combat`、`combat_projectile`、`combat_projectile_drop`、`combat_projectile_lifecycle` 四种模式原先要求联网与离线 trace 完全相同，现改用 `expect_dead_chaser_trace`：generation-1 sim tick 序列相同；Chaser 冻结 tick 之前的全部行与离线逐字节相同；之后 Chaser 位置每行都等于最后一个活着的值，去掉上述差异（只对 resource 完成行去掉 `request`）后其余行必须相同。其它 MODE 的“联网与离线 trace 相同”断言不变。

这同时修复了 `test_core_app_network_remote_projectile_production_lethal` 的偶发失败：之前死亡 Chaser 继续移动，偶尔离开第 16 发的路径，弹丸撞动态墙后 RETIRE 为 BLOCKED。证据和 Cry 参考见 `docs/design/cryengine_parity.md` 的 `CRY-AI-DEAD-AGENT-001`。

## 补充（2026-12-12）：`--combat-weapon-spread` 参考步枪散布

正式 `core_app` 新增 `--combat-weapon-spread`（要求 `--combat`）与 `--combat-weapon-spread-seed N`（要求前者，十进制无符号整数，支持分离值和 `=N`）。开启后 User 与 Chaser 的 combat 武器取参考 `SCAR.xml` 的散布参数：min 1.5°、max 3°、attack 0.8°、speed_m 1.5、recoil decay 1.25 s；`core_app_combat_tick` 在 Session pump 之后对 User 调用 `break_kernel_weapon_spread_update(CORE_APP_FIXED_DT)`，种子写入 `BreakCombatSessionConfig.spread_seed`。启用散布时 runtime 每个 combat tick 测量 User 速度，并作为 `shooter_velocity` 回调交给 Session，hitscan 散布因此包含 `speed_m` 速度项（2026-12-12 后续）。字段追加在 `CoreAppCombatTransport` 与 `CoreAppNetTransportConfig` 尾部；transport 校验拒绝没有 combat 的散布配置和没有散布的非零种子。默认关闭，既有 combat/projectile loopback 不变。无 transport 构建返回 `--combat-weapon-spread is unavailable in this build`，帮助在所有构建中列出两个选项。

验证：`test_core_app_combat` 新增 SCAR 参数与每 tick 推进、默认关闭两例（25/25），后续又加 User 速度测量一例（26/26）；`test_core_app_target_contract` 覆盖帮助与参数错误；真实两进程 `test_core_app_network_combat_spread`（服务端 `--combat-weapon-spread`）发两发瞄准 Chaser 中心的 hitscan，要求两发都命中。当前版本用种子 394，客户端从匹配快照与前一帧测得 User 速度 5.1 m/s，首发偏离 1.14722°，与按“最小散布 + speed_m × 速度”和种子前两个偏移的小角度近似值 1.14705° 相差不超过 0.02°；第二发只检查参考上界。（历史：hitscan 速度项接入前该测试用种子 710，首发 1.0468°，速度项不计入。）Session 只创建一次，换关卡不重置随机流（与参考全局随机流一致）。去掉 SCAR 参数或每 tick 推进的变异分别使 loopback 与 component 用例 RED。CI Snowflake 选择由 51 增至 52，只是配置。证据见 `docs/design/cryengine_parity.md` 的 `CRY-ACTION-WEAPON-SPREAD-001` 后续小节。

另有真实两进程 `test_core_app_network_combat_projectile_spread`（`--combat-projectile` 加散布，种子 394）：SPAWN 方向偏离服务端眼位→声称点 1.14705°，与期望值一致；继承速度沿散布后方向；弹丸命中。CI Snowflake 选择增至 53。

`test_core_app_network_combat_projectile_spread_tamper` 把 BRCF 起点侧移 2 m 并重新指向同一声称点，客户端方向与服务端方向相差约 20°；SPAWN 仍按服务端方向散布（偏离服务端线 1.14722°，与期望一致）。CI Snowflake 选择增至 54。

`test_core_app_network_remote_input_fire_spread` 是生产回路的散布证据：生产 core_app 服务端加 `--combat-weapon-spread --combat-weapon-spread-seed=394`，正式 `core_app --connect --input-bindings` 客户端按键开火。`test_core_app_remote_fire_spread.py` 读取客户端 trace 中的 BRCF 几何与 SPAWN 几何、服务端 trace 中的 User 位置，找到 SPAWN 起点对应的服务端 tick，由该 tick 与前一 tick 的位置差算出 User 速度，要求 SPAWN 方向偏离“服务端眼位→声称点”与种子 394 的期望偏角相差 ≤0.02°，继承速度符合 `v·max(0, dot(v̂, dir))`。CI Snowflake 选择增至 55。

散布空中倍率：`CoreAppSimulation` 记录 User 离地时间（未着地的每个 tick 加固定步长，着地或 `place_user` 时清零），`app_network_publish` 经 `CoreAppCombatBinding.user_in_air` 交给 combat runtime；启用散布时 runtime 向 Session 注册 `shooter_in_air`，武器 `spread_jump_m` 为 1.5。`test_core_app_network_remote_input_fire_spread_jump` 用 `core_app_remote_fire_jump_server.scenario`（第 112 帧按空格起跳）让服务端 User 在开火窗口内离地，校验脚本以 `--in-air` 要求 SPAWN 帧及之前 3 帧都离地、散布乘 1.5。CI Snowflake 选择增至 56。

`--ai-occupancy-steering`（默认关）：Chaser 在既有转向之后用参考径向占用图绕开 User，见 `ai_dynamic.md` 2026-12-13“core_app Chaser 接入占用图转向”。

散布载具座位：启用散布时，combat runtime 经 `CoreAppCombatBinding.user_in_vehicle`（`level->vehicle.occupied`）向 Session 报告 User 是否在载具中，在载具中时散布不按空中计。

`--combat-auto-revive`（需 `--combat`，默认关）：Chaser 死亡超过 150 tick 后由服务端复活并广播 REVIVE，见 `cryengine_parity.md`“core_app 自动复活规则”。复活后 Chaser 回到关卡出生点并清空路径与避障状态，见“复活回到出生点”。

## 补充（2026-12-14）：scenario `mouse-move`

```
<tick> mouse-move <dx> <dy>
```

`dx`、`dy` 为有限数，绝对值不超过 100000，表示该 tick 的相对鼠标位移；同一 tick 的多条累加到 `InputState.mouse_dx/mouse_dy`，下一 tick 由 `input_new_frame` 清零，与平台鼠标事件一致。参数个数不对或越界时整个 scenario 拒绝。离线 `core_app` 与 `--connect` 客户端都接受它，后者用于驱动视角动作 `rotate_yaw`（`input_extended.md` 2026-12-14）。

测试 `scenario_mouse_move_reaches_the_frame_delta` 先编译失败为 RED：两条同 tick 的 `12 -3`、`4 0` 得到 `mouse_dx = 16`、`mouse_dy = -3`，下一 tick 归零；越界与参数个数错误被拒绝。`test_core_app_runtime` 105/105，core_app runtime/lifecycle/remote/合同/scenario/input/命名相关 64/64。把累加改成覆盖的变异 RED。


## 补充（2026-12-15）：locomotion 实际求值与动画时间进 checkpoint

`app_tick_level` 现在在 `anim_loco1d_apply` 后实际调用 `anim_blend_evaluate`。两个 locomotion 样本索引共享现有 `level.banm`，因此求值前统一映射到剪辑 0，walk/run 权重仍在映射前读取；骨骼状态改为三个关节，匹配烘焙剪辑的平移、旋转和缩放通道。`event=loco` 在原字段后追加 `px py pz qy sx`，只读字段顺序不变。本项证明 CPU 局部 TRS 求值，为下节的 Track View 接管提供实际目标，不宣称 GPU 姿势输出。

首次完整 core_app 回归暴露两处问题：locomotion 生命周期旧正则要求 `run_weight=0` 后立即换行，已扩展到新增姿势字段；roundtrip 则发现剪辑时间在读档后从 0 重启。为此 `runtime_<g>.bin` 升到版本 5，正文从 496 扩到 504 字节、文件总长 520 字节，偏移 496 和 500 各保存一个 locomotion 层的 `time`。`app_capture_state` 保存两层时间，`app_apply_state` 恢复，解码拒绝非有限值；旧版本仍按版本号拒绝。只保存时间是因为剪辑索引、权重和激活状态每 tick 都由 `anim_loco1d_apply` 重建，当前 core_app 没有交叉淡入状态需要迁移。

验证：`test_core_app_runtime` 新增 `locomotion_evaluates_the_loaded_animation_clip`，先因没有姿势字段而 RED；闲置首帧和两层同时激活的移动帧分别得到 dt、2dt 的平移/旋转/缩放，证明第二层不会落入缺失剪辑的衰减路径。roundtrip 的 60 行严格逐行比较恢复通过，损坏矩阵新增 `loco_nan`，NaN 动画时间在 `stage=checkpoint` 拒绝。变异共 10 项全部判红：不求值、dt 为 0、不做共享剪辑映射、只初始化一个关节、读错旋转/缩放通道、删除姿势 trace、不保存、不恢复和不检查时间有限值。完整 core_app 标签无失败（3 个既有 nm 用例跳过），ASan+UBSan 下 runtime 120/120。


## 补充（2026-12-15）：Track View 角色轨道接管 locomotion 姿势

`core_app_movie_set_character_hooks` 在既有启动/定位/停止统计之外增加可选宿主转发。core_app 的 `walk`、`run` 名称都映射到现有 `level.banm`，其时长同时供 `PrepareAnimations` 和启动时写回；未知名称不接管姿势。该映射是当前资源边界，不是两个独立动画剪辑。

首次有效启动保存普通 locomotion 两层时间并停用各层，随后由轨道层启动对应动画：使用键的混合时间建立 crossfade，层速度设为 0，权重为 1，循环标志取自键。每次 seek 按 `normalized * duration` 写参考要求的 `layer..layer+2` 时间。独占期间不再调用 `anim_loco1d_apply`，但 `anim_blend_evaluate` 仍接收固定 dt，因而 crossfade 正常完成而速度为 0 的剪辑不会额外前进。最后停止时清除 crossfade，恢复普通两层的时间与速度 1，下一帧由普通 locomotion 接管。`event=loco` 末尾新增 `fade` 表示 crossfade 是否仍在进行。

端到端 `movie_character_track_drives_the_pose_and_restores_locomotion` 先 RED：普通移动一帧后在 tick 2 启动电影，依次观察到普通 dt 姿势、电影 0/dt/2dt 姿势和停止后的普通续播；混合在第二帧结束。播放期间使用半轴输入制造普通混合权重，证明普通 locomotion 不会覆盖 Track View；停止前释放轴以便严格断言恢复值。未知 `nobody` 动画的两帧仍走普通 locomotion。首轮还抓到停止时漏恢复速度（普通动画停在绑定姿势），已修复并由同一用例覆盖。

验证：runtime 121/121、core_app movie 29/29，完整 core_app 标签无失败（3 个既有 nm 用例跳过），ASan+UBSan 两者同数通过。变异 13 项全部判红：不转发启动/时长/定位/停止、不保存宿主钩子、接受未知名、不建 crossfade、速度不为 0、不保存/恢复普通状态、不清独占、仍执行普通 locomotion 权重更新、core_app 不接钩子。其中最后一项在怠速场景首轮存活，补半轴混合权重后判红。


## 补充（2026-12-16）：显式 Environment Shake 源

`CoreAppConfig.environment_shake` 默认关闭；开启时会创建视图系统（无 `--movie` 时使用同样的空序列），以配置的位置、Radius、Shake 在每 tick 最终 User 定位后驱动 `movie_environment_shake_update`，follow view 为活动视图时，同一 tick 的 `event=view` 与渲染提交包含效果；序列相机激活时只更新活动序列视图，非活动 follow view 上保存的震屏不影响该帧。CLI `--environment-shake X,Y,Z` 使用参考默认 30/0.05 并拒绝非有限分量；`--environment-shake-radius R` 与 `--environment-shake-amount A` 可覆盖属性并启用源，顺序无关。该入口不改正式关卡资产，不等于 Shake 实体类、Lua Properties 或 checkpoint 接线。真实 core_app 运行时对照、变异和 CLI 结果见 `docs/design/movie_sequence.md` 第 58 节。


## 补充（2026-12-16）：Environment Shake 显式源状态进 checkpoint

`runtime_<g>.bin` 现为版本 6，正文 528 字节、文件 544 字节。正文偏移 504 起保存显式源位置 xyz，516 为 Radius，520 为 Shake，524 为启用标志（0/1）。加载后每 tick 使用关卡里恢复的启用状态，不再读取启动配置决定是否更新。启用源在加载端没有 `--movie`、启动源或 Camera 视图时，首个关卡 tick 复用空序列创建路径；禁用源不创建 MovieView。v5 的 504 字节正文、520 字节文件继续可读，新字段为零，不恢复显式源。读取器先检查 16 字节头部，再要求实际总长等于头部长度加声明正文长度，避免截断输入越界。参考 `CShake::FullSerialize` 只保存 Radius/Shake；位置和启用标志用于 Break 的显式配置源，正式 Shake 实体类和 MovieView 瞬态续播仍未由此交付。字段、TDD 对照及消毒器验证见 `docs/design/movie_sequence.md` 第 65 节。

## 补充（2026-12-16）：Camera 流图节点与活动系统相机

含 Camera/CameraYPR 的图可用 scalar/vector 输入激活和定期 Update 驱动活动系统相机；无序列路径时按需创建空序列视图。`core_app_movie_get/set_system_camera` 在活动视图和 YPR 宿主之间转换，只有成功激活才锁存持久覆盖，未激活或非本地节点不冻结跟随相机。数学、适配、运行时、真实 CLI 与 Vulkan/OpenGL 对照见 `docs/design/flow_graph.md` 第 13–15 节和 `docs/design/movie_sequence.md` 第 59 节。


## 补充（2026-12-16）：Track View 命名材质目标

材质节点经 `core_app_movie_set_material_hooks` 写入七个 baker 命名材质；opacity、diffuse、specular、emission、shininess 和 9 个自定义参数均有明确运行时目标。diffuse 同步 WorldObject，其他字段不虚构 PBR 映射或 BSCN 格式变化，emissive 已进入 WorldObject 着色器；opacity 已支持普通物体→植被→透明的提交顺序、由远及近排序和透明禁用深度写入。真实 Ground 红/蓝 GPU 对照见 `docs/design/movie_sequence.md` 第 61 节。

## 补充（2026-12-16）：正式 Shake 场景实体

正式场景在 node 7/entity id 8 注册单个 `Shake`，sidecar 为 `8 Shake`，无绘制并复用隐藏材质 6；位置为 `(0,1,-32)`，默认出生点超出 Radius 30。初始化通过 kernel actor slot 核对类 id，错误类映射不会被当作 Shake 源。含流式对象的对象容量为 9，七种命名材质与可见 draw 不变。`shake.lua` 提供参考 `Shake.Properties`；正式路径通过 Lua 嵌套值查询直接读取，显式配置源仍优先并保留旧包装函数。

属性表缺失/非表按初始化失败拒绝；表内字段缺失/非数值保留参考默认 30/0.05。正式源在客户端进入半径时才按需创建 MovieView，因此默认无 `--movie` 运行不额外套用视图生命周期。`environment_shake_from_level` 只用于当前关卡的来源/视图创建，不进入 checkpoint；v6 的源位置、Radius、Shake 和 enabled 继续负责恢复。多源、代理扩展体系和 MovieView 瞬态续播不在本切片。详见 `docs/design/movie_sequence.md` 第 66 节。


## 补充（2026-12-16）：姿态动作到 combat 散布

`crouch`（默认 `c`）和 `prone`（默认 `z`）已加入 core_app 共享 ActionMap 与 `input_bindings_default_text()`，未列出新动作的既有绑定文件保持默认键。`CoreAppMoveIntent.stance` 按 prone > crouch > stand 计算；`app_network_publish` 收到本 tick `input_frame` 后把该 stance 写入 `CoreAppCombatBinding.user_stance`。初次/同 level combat bind 都更新该值，回调不再恒报站立。

启用 `--combat-weapon-spread` 时，武器还补齐参考默认 rotation 0.35、crouch 0.85、prone 0.75、zeroG 1.0；速度、空中、载具和 zero-g 公式未改。`test_core_app_network_remote_input_fire_crouch` 在 tick 1 按住 c、tick 60 开火，独立 Python 校验 0.85 倍率。普通和 Snowflake+ASan+UBSan 的 combat 32/32、相关真实回路均通过，CI 选择 60。这里只接通信散布，不包含姿态物理、胶囊或动画。


## 补充（2026-12-17）：占用避障的 linked User 与底盘

`app_chaser_occupancy_steer` 将真实 level 状态转交公共生产步骤 `core_app_occupancy_steer`，后者经 `core_app_occupancy_candidates` 取得最多两个真实候选。步行 User 为第一项，底盘为第二项；seated User 经 `break_steer_nav_interaction` 排除后仅保留底盘。转换函数 `core_app_occupancy_user_candidate`、`core_app_vehicle_occupancy_candidate` 分别处理角色 linked 状态和底盘 OBB；组合的失效/非法输入不会作为部分列表进入 gather。

底盘转换使用实际 position、velocity、orientation 和 half extent，非零四元数归一化，零朝向按物理约定视为 identity。right/forward/up 分别来自旋转的 X/Z/Y 世界轴，局部盒按参考 y 前向、z 向上排列。这保留已有车辆矩形、速度外扩和避障算法，不新造 RVO 或通用 AI 代理。默认 `--ai-occupancy-steering` 仍关闭，未改 Snowflake、网络格式、导航网格或 checkpoint。

`test_core_app_runtime` 新增三例，总计 **148/148**：seated 过滤与组合数量、真实生产步骤的 walking/seated gather、90° yaw 底盘的坐标映射和矩形绕行，以及 45° roll 的世界高度过滤。yaw 后近边端点 `(0.8,±1.3)`，真实 step 选择 `atan2(1.3,0.8)` 的边缘方向；roll 使用 `|right.y|*hx + |forward.y|*hz + |up.y|*hy` 计算世界 Y 半范围。强制包含 seated User、组合省略底盘、生产步骤丢弃底盘 count 的变异均 RED，恢复后 GREEN；ASan+UBSan/LSan 同数通过。focused runtime/occupancy/vehicle **3/3**，既有场景 2631 条非内存行为事件逐行一致。初始底盘在现有导航网格外，本证据不表述为完整近距离车辆追逐场景。


## 补充（2026-12-17）：远端视角开火请求

`build_request` 把本地 `view_yaw/view_pitch` 转成 BRCF 方向，Y-up 下 yaw 0 朝 +Z，正 yaw 朝 +X，正 pitch 向上；`max_distance` 使用参考 2000，而不是“到 Chaser 的距离+1”。不再自动锁定 Chaser，但固定身份/呈现门控和有限位置校验保留。独立视角在 Actor 位置重合时仍有效，服务端继续负责起点、散布、命中和伤害。

直接 `test_core_app_remote_input` 为 **26/26**：基线后输入 `(1,1)` 产生 yaw/pitch=-0.14985，验证公式及 2000 范围。生产客户端 tick 55 输入 72°，tick 60 开火；jump 与 vehicle 分别使用 -19°/-7° pitch。view server 前 30 tick 前进，之后显式释放旧方向再交替移动，保持速度和墙后视线。crouch 从 tick 1，jump 从 tick 60，载具 tick 40 上车不变。

普通和 Snowflake+ASan+UBSan 的全部 remote-input/peer 测试均 **13/13**。服务端 launch count 变化时追加 `network_projectile_launch tick/count` 诊断，spread 校验据其计算速度并核对眼位，不猜测重复位置的 tick。恢复自动目标方向的变异使直接测试和真实 spread 都 RED，恢复后 GREEN。canonical peer 同步接受参考 2000 距离。无客户端伤害授权、自动瞄准回退、动态 Cry 或跨机/原生 Windows/macOS 验收。


### 复审修正：换代诊断与生产场景时序（2026-12-17）

`core_app_net_transport` 在战斗 bind/unbind 时保存当前代际和累计弹丸发射数；`net_tick` 仅在同代际计数增加时追加诊断。回归按生产换级销毁并重建 World/Kernel，验证解绑、第二代空帧不重放第一代发射，第二代真实首发恰好新增一次。第二条 BRCF 的测试网络序号按 session 合同递增，新增的序号注入函数仅供 `BREAK_NET_TESTING` 使用，不改生产协议或 Snowflake。普通与 ASan+UBSan 的 `test_core_app_net_transport` 均 **175/175**。

生产载具回路现从服务端 `network_projectile_launch` 读取实际发射 tick，再核对同 tick 的 `event=vehicle ... occupied=1`；客户端 tick-60 输入与服务端发射不再混为同一时点。一次实测发射 tick 为 88。2 ms 轮询使认证和首快照先于 tick-55 输入；首快照前跳过输入、72° yaw、-7° pitch、health 93 与 impact 1 等断言均保留。普通与 Snowflake+ASan+UBSan 的 remote-input/peer 各 **13/13**。


## 补充（2026-12-17）：正式远端 REVIVE 验收接线

`test_core_app_remote_input_fire.cmake` 新增独立 `EXPECT_REVIVE` 分支：只在该模式向服务端附加 `--combat-auto-revive`，并调用 `test_core_app_remote_revive.py` 后提前返回；既有单发 fire/spread/jump/crouch/vehicle 断言未改。启动仍使用 `test_core_app_remote_launch.cmake`、生产服务端与正式 `core_app --connect`，没有引入新的测试传输或生产代码。

`core_app_remote_revive.scenario` 在 tick 60、80 各产生 8、7 个独立点击，适配 Session 的 8 项队列。Python 检查器验证完整健康序列、15 SHOT、15 DAMAGE、唯一 DEATH/REVIVE、transaction 15→16、health 100/dead 0、Aspect flags 0、共享 BRCE/BRPJ mirror high-water 62、15 个弹丸退休及最终收敛。时间检查使用死亡前最后 World 快照与复活后首个 World 快照，要求至少 150 tick；不把之前快照的近似时间当作精确边界。

禁用自动复活时检查器实际因 `combat_revive_events=0` 失败，恢复后普通相关测试 **15/15**。新增回路的 Snowflake+ASan+UBSan 运行通过，CI 选择由 60 改为 61。独立复审指出旧 `test_core_app_net_client` 未重建后，已补齐全部选中目标；普通与 sanitizer 相关测试均 **15/15**，此前的过期二进制失败不计为当前缺陷。退出载具、朝向、出生点选择、自动武器、跨机和原生平台仍不在本切片范围内。


## 补充（2026-12-17）：combat 按请求推进散布

`core_app_combat_tick` 在 combat session pump 后以 `CORE_APP_FIXED_DT` 调用 `break_kernel_weapon_spread_update_if_required`。该入口仅在有效开火请求或同装备周期的冷却期间，每 tick 最多执行一次既有 spread 更新。合法空闲不执行计算且返回 OK/false，真实错误才令 `tick_ok=false`。

零冷却射击后只执行一次更新，生产组件 tick 2/3 均由旧连续衰减的 2.26 修正为 2.28。三 tick 冷却在首次调度后允许继续更新至就绪，换枪清调度历史且不重启冷却更新。显式 `break_kernel_weapon_spread_update` 的单步合同不变，其他宿主不受影响；没有新增网络字段或配置。

TDD 包括 API 编译 RED、生产实际 2.26 对期望 2.28 的 RED、零/正冷却、同 tick 去重、换枪、非法参数与非 owner。普通及 Snowflake+ASan+UBSan 的 kernel **27/27**、core_app combat **32/32**、Session **57/57**、remote-input/revive **14/14** 均通过，现有单发 spread、跳跃、蹲伏、载具和 REVIVE 回路保持通过。


### 复审修正：生产武器时钟与多射击（2026-12-17）

`core_app_combat_tick` 现在在 projectile advance 和 fire pump 之前，对绑定 User 调用一次 `break_kernel_weapon_tick(1)`，使 accepted shot、冷却和 spread scheduler 使用真实推进的 `now_tick`。独立复审发现此前只完成初始装填时钟，导致第二次射击无法调度；新增 hitscan/projectile 三发用例先复现第二发后与 3.0 相差 0.72，再证明修复后第二发钳制到 3.0、第三发被接受。

冷却状态在活动中、到期已处理、完成之间转换，冷却到期和随后一次更新都执行，与参考 `keepUpdating` 一致。新的 kernel 测试还覆盖同 tick 批次与推迟、pending 的错误原子性、非 owner 及显式单步不修改调度历史。普通及 sanitizer 的 kernel **29/29**、combat **33/33**、Session **57/57**、remote-input/revive **14/14**。`core_app_combat.h` 与 kernel 公共注释已改为实际调度规则。


## 补充（2026-12-17）：连续远端散布序列

`test_core_app_remote_input_fire.cmake` 新增 `EXPECT_SPREAD_SEQUENCE` 早退分支，复用现有生产双进程 launcher 与 `--combat-weapon-spread-seed=394`，不进入原单发 stats 路径。`core_app_remote_fire_sequence.scenario` 在 tick 60、80 各产生一次点击，Python 检查器要求两个不同的服务端 launch tick，避免第二发落在首次调度之前。

`test_core_app_remote_fire_spread.py --sequence` 新增独立计算：首发基底 1.5，次发基底 2.28，均加 1.5 倍实际速度；逐发核对服务端眼位、seeded rotation 和继承速度。最终 health 86、Aspect flags 0、两个 ACK、两个退休、server events 4+4、combat mirror high-water 7。普通及 sanitizer 的相关测试 **15/15**，既有单发 spread、跳跃、蹲伏、载具和 REVIVE 未改。

恢复旧连续衰减的变异未超过容差，已如实记录；完全跳过发后更新得到 0.636899° 对期望 0.691193°，验证检查器能捕获缺失的发后更新。CI Snowflake 选择由 61 改为 62，不表示 macOS 已执行。


### 复审修正：launch 身份诊断与精确事件顺序（2026-12-17）

`BreakCombatSessionStats` 尾部新增 `last_projectile_id`，在成功 projectile launch 时写入。`net_tick` 在单个发射计数增加的 tick 追加 `network_projectile_launch_shot tick/projectile/transaction`，用于直接关联服务端时点与真实射击，原 `network_projectile_launch tick/count` 和协议不变。

`test_core_app_remote_fire_spread.py --sequence` 现要求精确八事件顺序和 event id、geometry id 1/5、至少一个 idle tick，以及独立 signed rotation 的全三分量。退休 event id 错误、SHOT 事务交换、rx/rz 交换和相邻发射 tick 的真实 trace 变异均被拒绝；第二发 SHOT 的合法 health 93 保留。普通及 sanitizer 的 Session **57/57**、net transport **175/175**、remote-input/revive **15/15** 均通过。


## 补充（2026-12-17）：乘座角速度进入 spread state

`runtime_user_spread_state` 在当前 `scene->shooter_vehicle` 有效时，经 `physics_body_resolve` 读取刚体实际 `angular_velocity` 并复制给 `BreakCombatSpreadState`。无效链接不填值，非有限分量返回 INVALID。`runtime_scene_vehicle` 继续负责当前链接生命周期，未增加 binding 字段或历史状态。

直接组件验证三分量、0.35 系数、NaN 拒绝和离座归零，普通及 sanitizer 的 combat **34/34**、Session **57/57**、remote-input/revive **15/15** 均通过。此前“所有角速度不可用”的注释已改为独立角色朝向不可用、乘座刚体提供真实角速度。载具射击、遮挡与协议保持原行为。


## 补充（2026-12-17）：Lua 表中的 lightuserdata

`break_lua_table` 新增尾部 `BREAK_LUA_TABLE_LIGHTUSERDATA` 和 `void *light_userdata` 联合成员。builder 与内部 `BreakLuaTableNode` 同步保存该字段；`break_lua_table_add_node`、节点读取和 scratch 交换保持原结构复制。构造表参数时压入 lightuserdata，读取返回表时按 lightuserdata 提取，不走 full-userdata host-handle 检查。

该值仅作不透明身份传递，pointee 由宿主管理，不解引用、不释放，也不新增脚本构造或解引用能力。受信宿主显式注入的非敏感值可被 Lua 比较及经 `tostring` 观察地址；宿主须保证 pointee 在 Lua 保留及后续宿主使用期间有效，预算 sentinel 仍不可观察。`BreakLuaHostHandle` 与函数引用仍是独立类型。当时的表切片未改 scalar `BreakLuaValue`，后续标量 lightuserdata 支持见文末补充；core_app 资产、场景、协议和 Snowflake 均未改。

新增真实 `echo` 往返用例，先编译 RED 后验证类型与指针完全一致；`inspect` 覆盖 Lua 地址字符串化。当时的直接表调用另覆盖任意 full userdata 拒绝、旧输出保留与空栈。普通及 sanitizer 的 table **9/9**、value **34/34**、module **28/28** 均通过，无 sanitizer/leak 报告。返回表中的 thread 后续按专用提前终止合同处理，现行成功前缀与 nested-parent 证据见文末补充。


## 补充（2026-12-17）：Lua 表 NUMBER 使用 canonical f32

`break_lua_table_add_node` 现在以 `node->as.n = (f64)(f32)value->as.n` 规范化宿主 builder NUMBER；`break_lua_table_take_children` 以 `value.as.n = (f64)(f32)lua_tonumber(L, -1)` 规范化每个 Lua 返回 NUMBER，嵌套遍历复用同一入口。公开 `BreakLuaTableValue.as.n` 和内部节点 union 仍是 f64，只把 canonical f32 精确加宽后存入，公共布局、签名、enum 和 push 路径未改。在本节日期，scalar `BreakLuaValue`、`BreakLuaPathValue`、模块 path 查询和模块 number API 保持原有 f64 语义；这是该表切片的时点边界，当前合同见文末 2026-12-18 补充。core_app 资产、场景、协议和 Snowflake 均未改。

测试使用手算的直接字面量，而非生产转换生成期望：builder 输入 `16777217.0`、`0.1` 得到 `16777216.0`、`0.100000001490116119384765625`；真实 Lua 模块返回 `16777217`、`0.1`、`-16777219` 得到 `16777216.0`、`0.100000001490116119384765625`、`-16777220.0`，并验证空栈。`0.1f = 13421773 × 2^-27`，整数按 f32 ties-to-even 舍入，f64 加宽保持该值精确。

旧实现先得到 **9 passed / 2 failed**，实现后普通树 table **11/11**、value **34/34**、module **28/28**。本步 Snowflake+ASan+UBSan 目标重建及带 leak detection、UBSan halt 的复跑同为 **11/11、34/34、28/28**，无 sanitizer/leak 诊断。

边界仍是只交付表 NUMBER 表示：任意 full userdata 的后续有界表引用对齐见文末补充，scalar `BreakLuaValue` 仍拒绝它。除 thread 专用的成功提前终止外，其它遍历转换失败仍整体失败并保留旧输出，未把参考的保留前缀行为泛化。动态 Cry、原生 Windows/macOS、完整 CTest、最终合同和远端交付不在本步证据内。


## 补充（2026-12-17）：remote-input 的 SHOT ACK 背压

生产 REVIVE 场景在高负载下证明 8+7 输入分批不足以保护 8 项服务端 FIFO。tick-80 七发到达时，tick-60 八发仅两发已 dequeue，剩余六发占用队列，两个空位只够接受第二批中的两发，其余五发被拒绝。最终 `accepted=10 rejected=5`，客户端 15 个请求仅 10 个 SHOT ACK、五个 pending，目标 health 30 且无死亡/复活。

提交 `58b01ad2462d02f5222e3d3c256bc7ccaef3c770` 让 remote input 与服务端共享 `BREAK_COMBAT_FIRE_QUEUE_CAPACITY=8`。`core_app_remote_input_prepare` 在原有输出清零和 disabled 检查之后、unsent 槽选择之前，计算现有槽中 `sent && !acknowledged` 的数量；达到 8 时返回 `BREAK_RUNTIME_OK`，request 保持全零且 `ready=false`。`remote_pump_input` 因此结束本轮发送，后续精确 SHOT ACK 释放预算并继续下一 unsent sequence。重复 prepare-before-send、序号分配、精确 ACK、前缀 compaction、view gating 和退出统计保持既有语义。

服务端 pump 先推进 queue head 并递减 count，再产生 SHOT，故 SHOT ACK 是“服务端队列槽已释放”的证据；客户端至多八个 sent-unacknowledged 请求即可避免上述溢出。`fire_pending` 仍是全部未 ACK 本地边沿（含 unsent），不是背压计数：15 边沿用例在发送 1..8 后暂停，ACK sequence 1 后发送 sequence 9，最终 `edges=15 sent=9 acks=1 pending=14`。没有丢弃 unsent 输入，也没有新增通用 rejected-shot retry。BRCF/BRCE 字段、长度、版本、消息 id 和 Snowflake wire 未改变。

直接 RED 为 **26 passed / 1 failed**，在 `ASSERT_FALSE(ready)`；GREEN 为 remote-input **27/27**、Session **57/57**、生产 revive **1/1**。本步相关 CTest **16/16**、生产 revive 连续 **20/20**；Snowflake+ASan+UBSan/LSan 的 remote-input **27/27**、Session **57/57**、生产 revive **1/1**，无 sanitizer/leak 诊断。本步未执行完整 CTest、最终合同或远端交付，不作动态 Cry 验证声明。


## 补充（2026-12-17）：remote fire 服务端 scenario 的 1500-tick 包络

一次完整 `-j16` 的 sequence 失败中，两发均 accepted 并 launch，却都 EXPIRED、没有 DAMAGE；客户端 2/2 SHOT ACK 且 pending=0，孤立运行通过。成功轨迹的实际 launch tick 为 **76/123**，User z≈2.5；失败轨迹 `fire_view_waits` 从 62 增至 309。旧 view-server scenario 只在 tick 120 前交替 W/S，之后持续 W，使延迟发射时的权威 User 已离开近距区域。真实位置从 tick 31–120 的 y≈0、z=2.465/2.55，在 **tick 121 变为 y=-8.38190317e-09、z=2.63500094**，tick 300 为 y=-1.17199063、z=17.8500252，tick 396 为 y=-37.7053299、z=26.0099373。服务端眼位到客户端声称点的几何因此合法 miss，属于 fixture 根因。

`test_core_app_remote_fire_spread.py --sequence` 在既有射击检查前，对 tick **31–1500** 的真实 `event=user` 轨迹逐项要求记录存在、`abs(y)<=0.001`、`2.4<=z<=2.6`。旧 fixture 的确定性 RED 为 `fixture User left envelope at tick 121: y=-8.38190317e-09 z=2.63500094`，不是 `combat_damage_events=0`。独立复审发现旧 Y 比较会放过 NaN；`cc80cd0d` 改为 `not abs(y)<=0.001` 后 NaN/Inf 均拒绝，探针从 `old_envelope_rejects_nan=False`（exit 1）变为 `new_envelope_rejects_nan=True`（exit 0），sequence 复跑 **1/1 PASS**。

最终 scenario 保留原 214 行前缀，包含实际顺序 `120 key s 0`、`120 key w 1`；tick **121–1500** 奇数为 `w=0,s=1`、偶数为 `w=1,s=0`，最后是 **`1501 quit`**，物理行数精确 **2975**。中间 2973 行版本在四场景中 3/4，sequence 报 `fixture missing User tick 1500`，真实 trace 止于 tick 1499；只把 quit 改到 1501 又报 tick 1500 z=2.38000083 越界。根因是 scenario quit 在 `app_tick_level` 前处理并终止该 tick，所以最终必须同时添加 tick-1500 偶数 W/S 输入和 1501 quit，不能削弱 tick-1500 断言。Task 1 最终 sequence **1/1**、共享 fixture 四场景 **4/4**、相关选择 **16/16**。

本步按 brief 原样执行 sequence 循环 **20/20 PASS（50.04 秒）**；Snowflake+ASan+UBSan 四场景在 `detect_leaks=1` 和 UBSan halt 下 **4/4 PASS（CTest 2.85 秒）**，无 sanitizer/leak 诊断。变更仅为测试 validator、共享服务端 scenario 和文档，生产 C/C++、客户端 scenario、协议、Snowflake、武器/瞄准/散布与资产未改。本步不宣称生产瞄准变化或所有时序问题已解决，完整 CTest、最终合同和远端交付尚未执行。


## 补充（2026-12-17）：Lua thread 只结束当前表遍历

参考 `CScriptSystem::ToAny` 对 `LUA_TTHREAD` 返回 false，所以 scalar 转换仍拒绝 thread；但 `CScriptTable::MoveNext`（`ScriptTable.cpp:427-470`）在 `PopAny` 失败时调用 `EndIteration`，保留已经取得的项并结束当前表。Break 现在只对返回表值中的 thread 对齐这个遍历边界，不把任意转换失败都改成成功。`break_lua_table_take_children` 的专用分支执行 `lua_pop(L, 2)` 后返回 `BREAK_LUA_OK`，删除 thread value 和它的当前迭代 key，不为 thread 建立节点。scratch 中已有的有效前缀随成功调用提交并替换旧输出，同表后续 siblings 不访问；nested table 只结束 child，父表恢复自己的迭代并继续，公开调用结束时 Lua 栈为空。scalar `BreakLuaValue` 的 thread 转换仍为 `FAILED`，没有新增 coroutine 构造或公开 API，thread 仅由测试环境注入。

直接证据使用 `thread_prefix = {[1]=1, [2]=thread_userdata, [3]=3, [4]=4}`。当前 vendored Lua 的 raw `lua_next` 顺序为 key **3、1、2（thread）、4**；raw witness 直接确认 key **4** 在 thread 之后被访问。转换结果为三个节点（root 加两个 children），实际顺序是 **3=3，然后 1=1**；thread 和 post-thread **4=4** 都不在输出中。`thread_nested` 保留 `first=7`、child 内同样的 **3=3，然后 1=1** 前缀以及 parent 后续的 `last=8`，总计六个节点（含 root），证明 nested-parent continuation。

两处栈相关修正均有明确记录：生产分支由 `lua_pop(L, 1)` 改为 `lua_pop(L, 2)`，同时移除 value 与当前 key，避免 nested parent 因残留 key 在下一次 `lua_next` 报 `invalid key to 'next'`；raw `lua_next` witness 在 `lua_pcall` 失败和正常结束两个出口都执行 `lua_settop(L, base)`，恢复到进入时高度。`thread_prefix`、raw witness 和 `thread_nested` 之后都断言 `lua_gettop(L) == 0`，stale host-handle 与已释放 userdata-ref 参数的失败路径也保持空栈。

`table_call_preserves_full_userdata_and_stops_at_threads` 覆盖 arbitrary full userdata 的引用身份往返、显式 unref、double-unref `INVALID`、已释放参数在 Lua 前拒绝，以及旧输出和空栈保持。无效 key 类型、失效 host handle、其它不支持的值、字符串/节点/深度超限、分配失败、指令预算跳闸和 Lua 调用错误继续使用各自既有错误码及旧输出/引用回滚。成功前缀中已固定的 function/userdata 引用仍归调用方所有，不执行 failure-only 回滚；真正的失败路径仍恢复旧输出并释放本次固定的引用。

本步重建 Snowflake+ASan+UBSan 的 table/value/module 三目标，并以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 分别执行，结果为 table **11/11**、value **34/34**、module **28/28**，无 sanitizer/leak 诊断。本步只完成 focused sanitizer 与文档同步；core_app 资产、场景、协议和 Snowflake 未改，本切片的完整 CTest、最终合同、后续独立验收和远端交付尚未执行，长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：Lua 分数 number 表键转换

参考 `CScriptTable::MoveNext`（`ScriptTable.cpp:451-455`）对 number key 使用 `iter.nKey = (int)lua_tonumber(L, -1)`。Break 的 `lua_isinteger` 分支仍是 `(i64)lua_tointeger(L, -2)`，不改变 integer subtype 的 i64 转换，也不将 C `int` 范围限制套到这些值。其它 number key 必须经 `lua_tonumber` 得到 finite 且位于 `[-2147483648.0, 2147483647.0]` 闭区间的值，再以 `(i64)(i32)number` 向零截断到 i32 并加宽，所以 **`1.5 -> 1`**、**`-1.5 -> -1`**。转换后设置既有 `key_is_integer`，host builder 的 i64 key 不变。

NaN、正负 Inf 和超出 C `int` 范围的值在 cast 前失败，返回 `BREAK_LUA_FAILED` 并经原 scratch rollback 保留旧输出、恢复空 Lua 栈。该检查避免未定义转换，不推断参考对这些输入的结果。非 number key 类型维持原行为；任意 full userdata 的有界表引用见文末后续补充，scalar 仍拒绝它，字符串 key、函数/lightuserdata 值和 thread 专用提前终止不因本项改变。core_app 资产、场景、协议和 Snowflake 未改。

真实模块用例返回 `{[1.5]=1, [-1.5]=2}`，要求三个节点（含 root）。`integer_child` 在全部 siblings 中按整数 key 查找，分别核对 key `1`/`-1` 和值 `1.0`/`2.0`，使命中与值断言不依赖 sibling 顺序，并检查调用后的 Lua 栈为空。`[1/0]` 与 `[1e20]` 在重置旧输出 marker 后均验证 `BREAK_LUA_FAILED`、marker 不变和空栈；后续补充的 `[-1/0]` 与 `[-1e20]` 同样直接验证 `BREAK_LUA_FAILED`、marker 不变和空栈；NaN 共用相同的前置拒绝与回滚路径。

Task 1 先 RED **11 passed / 1 failed**，后 GREEN table **12/12**、value **34/34**、module **28/28**，独立复审清洁。本步重建 Snowflake+ASan+UBSan 三目标，并以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 分别运行，结果同为 **12/12、34/34、28/28**，无 sanitizer/leak 诊断。本步未执行完整 CTest、最终合同或远端交付，长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：Lua full userdata 表引用、释放与回滚

`break_lua_table` 在 lightuserdata 后追加 `BREAK_LUA_TABLE_USERDATA` 和 `u32 userdata_ref`。任意非 host full userdata 通过 `luaL_ref` 固定原 Lua 对象，保留身份和既有 metatable，并在调用方释放前避免 GC 回收；每个返回 occurrence 独立占用槽位，同一对象重复出现也得到独立引用。参数 USERDATA 节点恢复原对象，可由脚本直接比较身份。引用不暴露裸对象地址，runtime 销毁时由 `lua_close` 清理剩余 registry 引用。

每 runtime 的 **16** 个 userdata-ref 槽与 function-ref 的 16 槽、host-handle 的 64 槽独立。有效 `BreakLuaHostHandle` 仍使用 `BREAK_LUA_TABLE_HOST_HANDLE`，不占新槽；host metatable 的 registry 校验失败传播原错误（stale 为 `STALE`），不会作为 arbitrary userdata 绕过检查。`break_lua_runtime_unref_userdata` 对 NULL runtime 返回 `INVALID`、非 owner 返回 `REJECTED`，越界、空闲和 double-unref 返回 `INVALID`。槽释放后可复用，调用方须废弃旧数值句柄；已释放/越界参数在 Lua 运行前 `INVALID`，旧输出不变且栈为空。

容量耗尽返回 `OVERLOAD`，`luaL_ref` 分配失败返回 `OOM`。失败调用恢复旧输出、释放本次固定的全部 function/userdata 引用并恢复空栈，旧输出已有引用不由调用自动释放。成功调用（包括 thread 当前表成功前缀）将本次所有新引用交给调用方逐个释放，成功前缀不做 failure-only 回滚，输出替换也不隐式释放旧引用。新增回归注入 17 个不同对象并扫描分配预算，直接核对容量/OOM 后 marker、零 used slots 和空栈，以及最终成功引用的释放。

`break_lua_test_userdata_ref_count` 仅在 `BREAK_LUA_TESTING` 编译；production `libbreak_lua.a` 无此 nm 符号，`libbreak_lua_test.a` 导出它。scalar `BreakLuaValue` 继续拒绝 arbitrary full userdata，只有有界表提供引用表示。测试对象来自 test-only 环境注入，没有新增脚本构造器、metatable 创建或公开 `lua_State`。

普通与 Snowflake+ASan+UBSan 的 table **13/13**、value **34/34**、module **28/28** 均通过，无 sanitizer/leak 诊断。该切片只改变 Lua 库和有界表测试，不表示全部 `IScriptTable` 方法或脚本构造器已交付；core_app 资产、场景、协议和 Snowflake 未改，本步未执行完整 CTest、最终合同或远端交付，长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：Lua 标量调用中的 lightuserdata

参考 `CScriptSystem::ToAny` 将 lightuserdata 映射为 `ANY_THANDLE` 并保存精确的 `lua_topointer`，`PushAny` 以 `lua_pushlightuserdata` 发回该指针（`ScriptSystem.cpp:1508-1510,1557-1560,1610-1615`）。`BreakLuaValueType` 在 `BREAK_LUA_VALUE_HOST_HANDLE` 后追加 `BREAK_LUA_VALUE_LIGHTUSERDATA`，旧 enumerator 数值不变；`BreakLuaValue.as` 新增 `void *light_userdata`。

宿主通过新 type 与 `as.light_userdata` 构造标量参数。`break_lua_push_value` 使用 `lua_pushlightuserdata`，`break_lua_take_value` 在 full-userdata 分支前使用 `lua_touserdata` 并标记新 type，因此 host-built scalar → push → Lua → extraction 全链保留同一指针。有界表 builder 的字段复制及表 push/take 继续形成独立的对称路径；标量与表均不将指针转换为 `BreakLuaHostHandle`、full userdata 或 registry 引用。

该身份为非 owning：绑定不解引用、不校验、不保留、不释放 pointee。只有受信宿主可显式注入非地址敏感值；Lua 可比较该值并通过 `tostring` 观察地址，宿主须保证 pointee 在 Lua 保留及后续宿主使用期间有效。特权 World/RHI/physics/network/OS 句柄仍禁止注入，没有新增脚本构造、解引用或公开 `lua_State`，预算 sentinel 仍不可观察。

scalar arbitrary full userdata 和 thread 的既有拒绝保持不变，有效 host-handle full userdata 仍走原 registry 校验。有界表的 arbitrary-full-userdata 引用与返回表 thread 的当前表成功提前终止规则不变，scalar 与 table 的支持范围和生命周期边界继续分离。core_app 资产、场景、协议和 Snowflake 未改，本项只扩展 Lua 标量值编组。

直接标量 `echo` 用例先编译 RED，再验证非 NULL token 的返回类型、精确指针一致性和空栈。普通树 value/table/module 为 **35/35、13/13、28/28**。本步按 brief 重建 Snowflake+ASan+UBSan 三目标，在 leak detection 与 UBSan halt 下分别运行，结果同为 **35/35、13/13、28/28**，无 sanitizer/leak 诊断。本步只完成 focused sanitizer 与文档同步；完整 CTest、最终合同、后续独立验收和远端交付尚未执行，长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：Lua 标量 full userdata 与编辑器引用清理

当前标量 `BreakLuaValue` 追加 `BREAK_LUA_VALUE_USERDATA` 和 `u32 userdata_ref`，以 registry 引用保留 arbitrary full userdata 的原对象、metatable 与 Lua 生命周期。参考依据是 `CScriptSystem::ToAny` 的 attached-object 与 `CScriptTable::Attach` 的 `lua_ref`（`ScriptSystem.cpp:1569-1578`、`ScriptTable.cpp:73-80`），证据等级为 **source-derived + unit/focused/sanitizer**。每个成功 occurrence 独立持有引用，参数恢复原对象；有效 host handle 仍优先成为 HOST_HANDLE，匹配 host metatable 的 stale/invalid 身份传播原错误而不走 arbitrary fallback。

scalar 与有界表共享 **16** 个 userdata-ref 槽，第 17 个并存引用 `OVERLOAD`，pin OOM 为 `OOM`。调用方必须显式 `break_lua_runtime_unref_userdata`；越界、空闲和 double-unref 为 `INVALID`，非 owner 为 `REJECTED`，释放后的数值句柄因槽复用必须废弃。`break_lua_runtime_call` 与 `break_lua_runtime_call_ref` 的成功引用归调用方；失败清零 userdata-tagged 输出并回滚本次新引用，保留既有非 userdata 部分转换结果。table 真正失败恢复旧输出树，thread 成功前缀则提交其有效前缀并把新引用交给调用方，不做 failure-only 回滚。

编辑器 console 将 USERDATA 与 HOST_HANDLE/LIGHTUSERDATA 同样映射为恰好一行有界 `error: console: result not representable`，不输出对象地址。`console_release_userdata_values` 只在对应 print/result `break_lua_runtime_call_ref` 成功后运行：print 在完整缓冲处理后释放全部槽，single 在结果 switch 后释放，均清零值并随后清理函数引用。预准入或 admitted failure 都绕过编辑器清理，由 scalar rollback 负责，避免未初始化缓冲读取和 double-unref。测试 fixture 将对象放入跨 reload 保留的 `state.pending_full_userdata`，而不是会在 reload 退役的直接 env 字段。

Task 1 `840ad5c56ac68e99dbf4bbfb451e9a46c6592531` 的编译 RED、行为 **35/2** 后，focused CTest **4/4**，value **37/37**、table **13/13**、module **28/28**、handle **4/4**。OOM sweep 以 name/ref 各自 fresh VM 避免 registry freelist 复用掩盖分配失败。Task 2 `32e096fa225bf54b6f5b735968d4ad382ed49fa4` 加修复 `c36392217eb41dfdf2358d4e97d3f5a30800a25e`：有效持久-state fixture 的 diagnostic mutation **39/40** 并有 `break_lua_pin_userdata` conversion backtrace，success-only 修复后普通及 sanitizer editor 均 **40/40**。Snowflake+ASan+UBSan 顺序合计 **122/122**，无 sanitizer/leak 诊断；production archive 无 used-ref test hook，test archive 导出它。`agent-886` 和 `agent-889` 分别批准 Task 1 与 Task 2 fix round。

本节 Task 1/2 阶段只改变 Lua scalar/table 编组和编辑器核心所有权；当时尚未执行完整 CTest、whole-slice 独立评审或远端交付。后续 fix wave 另修正 core_app 的成功结果所有权，见下节。core_app 资产、场景、协议、Snowflake 与网络仍未改；全部 `ScriptAnyValue`/`IScriptTable`、动态 Cry、原生 Windows/macOS、真实 GPU 和 CI 不在本项验收内，长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：core_app 成功结果所有权与当前完整证据

whole-slice reviewer `agent-892` 返回 **Ready to merge: Yes**、无 Critical/Important，四项 Minor 由 `255159bee29b1f118aebf6cb9831803ec1c642f2` 修复；`agent-894` scoped 复审将四项全部判为 **ADDRESSED**，无新破坏或范围外观测。`agent-891` 的审计 trail Minor 已由 `progress.md` 与 `final-review-fix-report.md` 的精确搜索路径、regex 和 triage 关闭。

`app_shake_properties` 的 scalar `shake.get_radius/get_shake` 成功返回 arbitrary full userdata 时会把一个 owned ref 转交给 `result`。现有非 number 拒绝分支现在仅在 `error == BREAK_LUA_OK && result.type == BREAK_LUA_VALUE_USERDATA` 时调用 `break_lua_runtime_unref_userdata`，随后保持原 `BREAK_RUNTIME_FAILED` 返回；failed scalar call 仍由事务 rollback 清理，numeric NaN/Inf/out-of-range 不进入该 unref 分支。

真实 `core_app_run` 配置、资产、模块加载和拒绝路径上的回归在修复前为 **148 passed / 1 failed**，于 `stage=simulation` 拒绝后观测到 used ref 非零；修复后为 **149/149**，used refs 为 0 且 Lua 栈为空。测试 variant `core_app_runtime_test` 以 `CORE_APP_TESTING=1` 编译同一组 core_app 源并链接 `break_lua_test`，两个窄 hook 在真实模块加载后注入对象并在拒绝点采样。production `libcore_app_runtime.a` 无 `core_app_test_lua_hooks_set`/`g_core_app_test_lua_hooks`，test archive 导出 setter；production `libbreak_lua.a` 无 `break_lua_test_lua_state`/`break_lua_test_userdata_ref_count`，test archive 保留二者。没有新增测试可执行文件或 CTest 注册。

共享容量的直接回归持有一个 table ref + 14 个 scalar ref，pair 第二 pin 尝试合并第 17 槽，要求 `OVERLOAD`、两个 NIL 输出、原 15 个引用保留、空栈和显式释放后归零。metatable 以 `lua_rawequal` 验证精确身份；stale host 返回用例要求 `STALE`、NIL、零 arbitrary ref 和空栈。对应 capacity/metatable/stale-fallback mutations 分别得到 table **12/2**、value **37/1**、value **37/1**，精确恢复后 table **14/14**、value **38/38**。

当前普通及 Snowflake+ASan+UBSan 各 **273/273**：value **38/38**、table **14/14**、module **28/28**、handle **4/4**、editor **40/40**、core_app_runtime **149/149**；focused CTest **6/6（0.69 秒）**，无 sanitizer/leak 诊断。上节 **37/13/122** 为 Task 1/2 历史。

Controller 在 clean committed HEAD `255159bee29b1f118aebf6cb9831803ec1c642f2` 完整构建成功并实测 **684 = 680 PASS + 4 configuration SKIP + 0 FAIL（233.88 秒）**，skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`；三项仓库合同 **3/3（48.61 秒）**，`git diff --check` 与 `git status --short` 干净。这是首次完整验证，不是 documentation HEAD 最终复验；最终 documentation HEAD 门禁和远端交付仍未执行。既有 vendored-Lua `tmpnam` 警告保持非阻断。

证据范围为 **source-derived + unit/focused/sanitizer + HEAD 255159be 本机完整 CTest/合同**，不声称完整 CryENGINE parity、全部 `ScriptAnyValue`/`IScriptTable`、动态 Cry、原生 Windows/macOS、真实 GPU 或 CI。


## 补充（2026-12-17）：生产 remote movement 的服务端步预测与完成排空

`core_app --connect --level-users` 的真实移动输入、服务端模拟步和碰撞上下文 tick 是三个不同坐标。`P` 是最后确认的 BRPI 输入 tick，`Q` 是最后确认的服务端 `sim_step`；预测器自己的 tick 表示模拟步。每产生一个真实输入 `T`，客户端仍在本地立即预测，但应用位置是 `break_prediction_predicted_tick()+1`，对应元数据为 `{sim_step,T+1}`。服务端在无新输入的模拟步沿用最后消费输入 `P`，客户端只根据后续 BRPS 报告补这些历史，重复步使用 `P+1`，不是新输入的 `T+1`，也不是客户端本地 frame/tick。容量 64 的元数据同时核对绝对模拟步，应用/插入失败恢复槽或完整双数组。

对指纹匹配的新 BRPS `(T,S,state)`：`T==P` 时插入 `S-Q` 个重复步；`T==P+1` 时，除 pre-ack 首项为 `T` 和 predictor pending 非空，还要求 entry 0 的模拟步为 `Q+1`、绝对元数据/context 为 `T+1` 且输入字节与 `move_inputs[0]` 完全一致，才在真实输入 `T` 前插入 `S-Q-1` 个重复步。任一身份条件不符都 reset 到 `(T,S)`，只回放 `>T` 的输入且不给 exact/convergence credit。两种合法精确分支都以 `S` 而非 `T` reconcile，idle 重复步的上下文均为 `P+1`。通用 `break_prediction_insert_steps` 连同重复输入字节、移位历史、状态和 count 原子提交并覆盖环回绕；它在验证后先将 source 保存到有界 4096-byte 本地存储，使 `pending_input` borrowed alias 在 callback 和环移动后仍返回同一字节。新确认输入的字节只在 reconcile 成功后采用。`S<Q` 增加 `predict_failures` 并保留较新历史。其它缺映射、超容量或步进/reconcile 失败走权威 reset，只回放原 wire 输入 tick 严格大于 `T` 的项，避免 post-snapshot drop 前重复执行已确认输入。完整状态机和失败语义见 `client_prediction.md` §14。

scenario 输入完成后，level-users 客户端不再生成新移动输入，只重发既有 8 项窗口的剩余部分。成功退出和 EOF-to-OK 均要求 `move_last_tick==move_acked_tick`、wire pending 为 0、predictor pending 为 0；既有 quit `io_timeout_ms` 限制等待，提前 EOF/超时不会变成成功。这样最终普通精确 reconcile 可以诚实增加 `predict_converged`，而无需放宽“无 pending 且状态逐字节一致”的定义。`predict_idle_steps` 只计成功插入的服务端重复步，`predict_timing_resyncs` 只计权威时序 reset，`predict_deferred` 不再由 same-input 分支增加，`predict_inputs` 仍只计真实输入。

实现提交为 `4b0a0cd0`、`f7b4ee1b`、`5e7b6bd6` 和 `973efe69`。Task 1/2 分别经 agent-896/897、agent-899/900 接受；controller 独立复验 prediction **19/19** 和最终 focused **6/6（8.18 秒）**。生产服务端/生产客户端 Linux loopback 保留 transport、碰撞指纹、连续 `ax=8`、最终位置等旧断言，并要求 `last==acked`、非零 idle/converged、零 corrections/failures/deferred/timing resyncs。最终恢复实现的一次 focused 为 **6/6（8.09 秒）**，`last=acked=33 reconciles=599 idle=566`；额外重复和 sanitizer 具有各自不同的调度计数，完整记录见 `Implementation_Status.md` 与 Task 1/2 reports。BRPI/BRPS、Snowflake/pin、活动输入产生和 wire drop 顺序未变。

本项只校正已报告历史，不交付 target-step scheduling、任意网络条件下的零校正、预测渲染或通用多人。此处仍是 whole-slice 前的阶段记录；最新评审/门禁如下。可选 reset-filter/drain 故障 fixture 和预存 Lua `tmpnam` 警告仍为 deferred minor。

### Whole-slice 修复与完整代码 HEAD 证据

`agent-903` 的 wrong-pending-input 和 aliased-input 两项 Important 均在 `e593bee5fccd251645bfe4e0d7481a82bae91c72` 修复，`agent-905` scoped 复审两项 ADDRESSED、无新破坏。错误 entry 的确定性回归先看到旧实现 `reconciles=1 corrections=1 converged=1 timing_resyncs=0` 且没有 replay/pending；当前不匹配路径 reset 到 `(T,S)` 并只回放下一真实输入。alias ring fixture 先以 tick-9 byte 4/expected 8 取得 **18/19 RED**，当前保存 source 后 bytes 8/4/8、state/reconcile 均精确。这些是生产修复。

普通 focused **6/6（8.13 秒）** 的 loopback 为 `last=acked=33 reconciles=586 corrections=0 replayed=0 converged=1 failures=0 deferred=0 aligned=33 idle=553 timing_resyncs=0`；Snowflake ASan+UBSan **6/6（11.18 秒，无诊断）** 为 `reconciles=780 idle=747`，其余关键计数相同。一次 concurrent-lane sanitizer 另以 25 inputs、`client_x=1.58000028` 未过既有 x 阈值，孤立 **1/1（0.85 秒）** 和顺序 6/6 随后通过；不据此消除网络时序敏感性。

首次完整门禁在 `e593bee5` 为 **684 = 679 PASS + 4 SKIP + 1 FAIL（226.60 秒）**，turn-move 的 `moved_z>3` 在约 8:1 x/z 轨迹下孤立可复现。drain-bypass 同样失败，证明旧 final-sample 测量受连接时长影响，drain 并非唯一原因。当时的 bounded-window 测试专用 `6ea4ebe04907cfa46e9843ac65a12f8fd189c84c` 固定至少 255 samples 的 indices 0/254，保留全部 wire 和原位移断言；该方案为历史阶段，当前 ratio 合同见文末 2026-12-18 补充。`agent-906` 确认 ADDRESSED。普通 turn/level **2/2（1.61 秒）**、turn **20/20（15.62 秒）**、sanitizer turn/level **2/2（2.02 秒，无诊断）**；端点为 `x=0.984343588 -> 22.4075928`、`z=0.0105429534 -> 2.6884501`。

最终 clean code HEAD `6ea4ebe` 的完整结果为 **684 = 680 PASS + 4 configuration SKIP + 0 FAIL（235.65 秒）** 和三项合同 **3/3（48.41 秒）**，`git diff --check`/`git status --short` 干净。Task 3 Step 2/3 已完成；最终 documentation HEAD Step 4 复验与 Step 5 远端身份仍未执行。可选 move-drain EOF/timeout fixtures 继续 deferred Minor，tmpnam 仍为预存警告；没有全 CryENGINE parity、任意延迟、动态 Cry、原生平台、跨机或 CI 结论。


## 补充（2026-12-17）：生产 remote client 的 prediction presentation mirror

前述服务端步预测与完成排空仍负责生成并校正本地角色状态。`6875776f6ae39f54785479fac05936660dd4e6e0` 现在把成功解码的完整预测状态保存到 `CoreAppRemoteClient`，并在所有 level schemas 注册后从权威 `presentation_world` 深拷贝独立的 `prediction_world`。两个 World 分别拥有和销毁；level 变化及 predictor teardown 使保存状态失效。

本地表现消费者可调用只读借用 API `core_app_remote_prediction_world()`。只有 predictor、有效保存状态、prediction mirror 和唯一 `remote_own_slot` 同时有效时才返回 prediction mirror，否则返回权威 `core_app_remote_world()` 所指的 presentation World。唯一身份也是 projection 的唯一实体来源；缺失或重复 AUTH 身份不会改写其它实体或继续暴露旧 prediction mirror，恢复唯一身份并成功 projection 后才恢复 prediction view。

每次预测输入或 BRPS 校正产生有效状态后，仅本地实体的组件 **13/14/15** 被写为预测位置。组件 16 flags、身份、session、schema、其它组件和其它实体不变。权威 World 提交成功后，先 clone/replace prediction mirror，再重应用保存预测；clone 返回 OOM、replace/schema-storage/trace 返回 FAILED，临时对象被销毁且 remote step 失败，已提交权威状态保持。独立 `refresh_result` 成功时保留 commit block 的 FAILED sentinel，使后续 world trace 失败在 controls 前返回，不会错误发送 ACK。

trace 中 `authoritative=` 始终读 presentation World。持久 observation 保存 `(entity,predicted,authoritative,valid)`，跨 mirror replacement 保留，每个实际 tuple 变化都更新，包括 predicted==authoritative；只有 pair-change 且二者不同才发射，equality update 使后续 re-divergence 可观察。旧 mirror 位置只控制是否写组件。真实 loopback 验证每条完整 triple 不同，不再要求 last emitted x == final `predict_x`，最终统计和收敛断言保持。

权威 snapshot、协议和 outbound 边界不变：`remote_send_view` 仍 clone presentation World，snapshot id/tick/schema hash/entity count 不由预测写入改变，BRPI/BRPS/BRWD/BRCC、registry、Snowflake/pin 不变。任务评审修复 `2c7bf93a6f0c103bcd53d1d8ff2fe88a029582e8` 将 authoritative trace 来源改为 presentation，并给 getter 增加唯一身份资格；`agent-908` 发现两项 Important，`agent-909` scoped 复审均 ADDRESSED。

普通 direct self-tests、生产 turn/level **2/2**、相关回归 **5/5** 和额外 level repeat **5/5** 已通过，Controller 独立复验两个 self-tests 与 turn/level **2/2**。ASan+UBSan direct **380/380**、真实 turn/level **2/2**，无 sanitizer/leak 诊断。普通修正回路观测 620 present records、`present_x=predict_x=23.935257`、616 reconciles/617 matched/583 idle，sanitizer 为 726 present records、`present_x=predict_x=26.8252258`；这些是调度观测而非 canonical 计数。中间 **246/255** turn sample observation 保留，未据此宣称时序问题消失。

**本地 projection 不等于实际渲染：当前 `--connect` 没有 renderer/render loop。** 本步只提供 prediction-facing World/API 和 trace/unit/真实生产 loopback 证据，没有 GPU 或屏幕呈现声明。本段保留 Step 1 时点记录；whole-slice 与 code-HEAD 结果见下节，最终 documentation-HEAD 门禁和远端交付仍待 Step 4–5。预存 vendored-Lua `tmpnam` 警告及可选 failure-injection/reset-filter/drain fixtures 保持 deferred/pre-existing。


## 补充（2026-12-18）：presentation 评审收尾与完整代码 HEAD 验证

`agent-912` 的 whole-slice 评审发现 trace pair-change/equality defect，`a43bd93b915e063b10653f93b75d54c8684e1f07` 引入持久 last-observed tuple 并由 `agent-913` 确认 ADDRESSED。确定性三记录 fixture 覆盖 identical-refresh suppression、authoritative-only change、equality suppression 和 re-divergence。真实 loopback 每条 triple 均不同；最终相等状态不发射，所以 last emitted x 可以早于 final `predict_x`，原 final stats/convergence/transport/ack 检查不变。

GDB 定位的 ACK 生产回归来自初始 presentation 实现：`result = remote_prediction_refresh(client)` 覆盖 FAILED sentinel，使 world trace 失败后仍发 ACK。`320e6c212e9af7fc1f07e552137f030fc2ba4117` 改用独立 `refresh_result`，`agent-915` 确认 ADDRESSED；`remote_auth` **1/1 PASS（5.28 秒）**，`first=FAILED second=FAILED applied=1 acks=0 errors=0`。

独立的 full-suite projectile 失败是 fixture 中 shooter 下落导致 `projectile_blocked=1` 和缺 RETIRE。Test-only `fd244292e3351ed04729e9dce5189dda1838bda1` 仅改变 `test_core_app_network_remote_projectile_production` 选择的既有 scenario，最初 25 个输入状态、全部生产断言和 sibling registrations 保持；`agent-916` 确认这是 fixture stabilization，不是生产 projectile 修复。production+siblings **4/4**、changed test **20/20（5.33 秒）**、sanitizer **1/1（0.75 秒，无诊断）**。

此前 Controller 在 clean committed code HEAD `fd244292` 完成构建与未过滤 CTest：**684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（234.70 秒）**；三项最终 contracts **3/3 PASS（49.35 秒）**，diff/status 干净。四个 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，Task 2 Step 2/3 完成。一次中间 full run 的 fire-sequence 缺 damage、孤立 rerun 通过；与 246/255 turn observation 一并保留，不宣称时序敏感性消失。

Step 4 最终 documentation-HEAD 完整门禁与 Step 5 push/remote identity 尚未执行。可选 failure-injection/reset-drain hardening 和预存 tmpnam 警告保持 deferred；当前 `--connect` 仍无 renderer/render loop，无 GPU、完整 CryENGINE parity、任意延迟、动态 Cry、原生平台、跨机或 CI 结论。


## 补充（2026-12-18）：turn direction ratio 与最新完整代码 HEAD 验证

早期 `6ea4ebe` 的至少 255 samples/indices 0/254 是 bounded-window 历史。最终 documentation-HEAD full gate 的 `only 144 rotated forward frames; need 255` 失败中，轨迹 x `0.984343588 -> 13.0454912`、z `0.0105429534 -> 1.51818609` 约 8:1，`moved_x=12.061147612 > 5` 且 `2 * abs(moved_z)=3.0152862732 < moved_x`，证明固定窗口仍受连接时长影响。

当前 test-only `4757c8a4b1bc71dba1fdd6971d4d9b6e4c2fe201` 使用至少 8 个 rotated samples、first/last full-trajectory `moved_x>5` 和 **`2 * abs(moved_z) < moved_x`**，保留全部 rotated/no-unrotated wire 断言。`agent-917` 确认 ADDRESSED、无新破坏；这是测量修正，不是生产变化或削弱方向要求。普通 turn/level **2/2（0.58/0.62 秒）**、turn **20/20（12.92 秒）**、Snowflake ASan+UBSan turn/level **2/2（0.94/0.79 秒，无诊断）**。

Controller 随后在 clean committed HEAD `4757c8a4` 完整构建与未过滤 CTest：**684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（227.91 秒）**；四个 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。三项最终 contracts **3/3 PASS（48.18 秒）**，diff/status 干净，Task 2 Step 3 在该最新 code HEAD 完成。

Prediction mirror、tuple trace、`refresh_result`、stable projectile fixture 和此前 gate 证据保留。中间 fire-sequence 缺 damage、246/255 turn sample 和其它时序观察继续保留，不宣称时序敏感性消失。Step 4 最终 documentation-HEAD 门禁与 Step 5 push/remote identity 仍 PENDING；可选 failure-injection/reset-drain hardening 与预存 tmpnam 警告保持 deferred，无 renderer/GPU、CI、动态 Cry、原生平台、跨机或完整 CryENGINE parity 结论。


## 补充（2026-12-18）：Lua scalar/path/debug NUMBER 的 canonical f32 与 core_app 边界

前文 2026-12-17 表 NUMBER 节的 scalar/path 原 f64 描述是当时历史。当前五个既有生产转换点为：scalar push `break_lua_push_value`: `(lua_Number)(f32)value->as.n`；scalar take `break_lua_take_value`: `(f64)(f32)lua_tonumber(L, idx)`；模块全局/既有表字段 setter 共用 `break_lua_set_number_impl`: `(lua_Number)(f32)ctx->value`；最终 path NUMBER `break_lua_get_path_value_impl`: `(double)(f32)lua_tonumber(L, -1)`；debug numeric local `break_lua_debug_local_value`: `(f64)(f32)lua_tonumber(L, index)`。core_app 的 Track View ScriptVar setter 与 Shake scalar/path 读取因此看到同一 canonical host representation，资产、场景、checkpoint、网络协议和 Snowflake 没有配套格式变化。

`BreakLuaValue.as.n` 和 `BreakLuaDebugValue.as.n` 仍为 `f64`，`BreakLuaPathValue.number` 与 setter 参数仍为 `double`，公开布局、enum 和签名不变；字段中是 canonical f32 的精确加宽值，而非 32 位 ABI。raw lookup、失败写入保留、path NIL/zero-on-error、owner/budget/pcall、userdata/function 所有权和栈平衡保持。既有表 NUMBER 存储、frame `delta_seconds`/`dt`、raw VM probes、ECS/config records、legacy `script_lua`、table keys/vector/raw diagnostics、core_app scene/physics 数值及其它 numeric protocols 均不因本切片转换。

测试使用独立精确字面量 `16777217.0 -> 16777216.0`、`0.1 -> 0.100000001490116119384765625`、`-16777219.0 -> -16777220.0`；`0.1f = 13421773 × 2^-27`，整数按 f32 ties-to-even，f64 widening 不二次舍入。Task 1 `0da34ef10b045a517785af662fd640285fc4bda4` 为 **38/1 RED → value 39/39、table 14/14**。Task 2 `cee81909759cbca9a440766c2c8281c785cbb47f` 为 **28/1 RED → module 29/29、value 39/39**，首个 RED 由未经 scalar readback 的 raw setter witness 检出。fix round `c77de1ea45bebeb919b709183e1ade12b8e22a7e` 增加未经过 setter 的 raw chunk `literal_fraction = 0.1` path；path-only mutation **28/1**，恢复后 **29/29、39/39**，raw probe 实现未改。

Task 3 `6bace1e1596cb4be04309041f8cbfce2a3f2ad9f` 最初以 host `0.1` 调用 paused `inner(value)`，但 Task 1 scalar push 已先规范化参数，旧 debug 代码意外 **10/10**，所以初始 fixture 不能证明 debug conversion。当前 fixture 无 host 参数，chunk-defined `raw_number` 执行 `local value = 0.1` 后在 `return value` 断点检查真实 local；修正后 **9/1 RED**，local 与 returned NUMBER 精确等于 `0.100000001490116119384765625`。普通 GREEN 为 value **39/39**、table **14/14**、module **29/29**、debug **10/10**、handle **4/4**、editor **40/40**、core_app_runtime **149/149**，focused CTest **7/7**。

Task 4 Stage A 在 `build-aoi-asan`（Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，实际 C flags `-fsanitize=address,undefined -fno-omit-frame-pointer`）重建七目标，并以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 顺序运行。实际七组同为 **39/39、14/14、29/29、10/10、4/4、40/40、149/149**，合计 **285/285**，无 sanitizer/leak 诊断。production `libbreak_lua.a` 的 nm 检查不含 `break_lua_test_lua_state` 或 `break_lua_test_userdata_ref_count`，test archive 正对照导出二者；预存 vendored-Lua `tmpnam` warning 未改。

Whole-slice review（2026-12-20）返回 **With fixes**，无 Critical。Important：named/pinned `echo` 的结果由返回端 take 规范化，单独移除 scalar push cast 时原测试仍绿。修复在既有 scalar 测试中加入 chunk `capture(value)`，用未改动的 raw VM probe 直接观察 Lua 实际收到的 named 与 pinned 参数；仅移除 push cast 为 **38/1**，逐字节恢复后 value **39/39**、table **14/14**，Snowflake+ASan+UBSan value **39/39** 且无诊断。Minor：两处新引用目录更正为 `CryCommon/IScriptSystem.h`。fix wave 不含生产改动；全新独立 reviewer `agent-926` 的 scoped rereview 判定两项均 **ADDRESSED**、无新破坏。Step 4 完整 ordinary build/unfiltered CTest/三项最终合同已在 code HEAD `1a04f1af` 通过（684 项 0 失败、4 项按配置跳过，三项合同 3/3），随后在最终 documentation HEAD 复验并交付：最终 documentation HEAD `2b47fb9a34b154fcc4e65c68f399f4f328ca9534` 上复跑同一组命令：build、ctest、contracts 退出码均为 0，未过滤 CTest **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（459.35 秒）**，四个 skip 不变，三项合同 **3/3 PASS（46.57 秒）**，门禁后 HEAD 未变。`git fetch origin` 后领先 `origin/master` 10 个提交、落后 0 个；`git push origin master` 退出码 0（`2676320c..2b47fb9a`）；再次 fetch 后工作区干净，本地与 `origin/master` 均为 `2b47fb9a34b154fcc4e65c68f399f4f328ca9534`，左右计数 **0 0**。 证据不扩展为动态 Cry、原生 Windows/macOS、真实 GPU、完整 core_app 行为或完整 CryENGINE parity。


## 补充（2026-12-20）：远端客户端视角俯仰按姿态夹取

`remote_input_integrate_yaw`（`engine/apps/core_app/core_app_remote_input.c:48-79`）在每个被接受的快照帧把本 tick 的 `rotate_pitch` 增量加到本地俯仰之后，按本 tick 求值出的 held 动作夹取：站立与蹲伏 −80°..80°，趴下 −35°..45°。姿态顺序是参考 crouch-first：先 `crouch`，再 `prone`，否则站立——参考 `FigureOutStance`（`Game/GameDll/PlayerInput.cpp:779-792`）先测 `ACTION_CROUCH` 再测 `ACTION_PRONE`，`OnActionProne`（`:1229-1262`）不清 `ACTION_CROUCH`，所以蹲伏与趴下同时按住保持蹲伏范围（±80°），单独趴下才收窄到 −35°..45°。本段此前的“趴下优先于蹲伏（与 `core_app_simulation_intent` 相同）”已被 2026-12-20 的 crouch-first 更正取代。常量在同文件 38-42 行：`CORE_APP_REMOTE_VIEW_PITCH_STAND_LIMIT`、`CORE_APP_REMOTE_VIEW_PITCH_PRONE_UP_LIMIT`、`CORE_APP_REMOTE_VIEW_PITCH_PRONE_DOWN_LIMIT`（弧度），原固定 `CORE_APP_REMOTE_VIEW_PITCH_LIMIT` 已删除。夹取对象是已存俯仰加本 tick 增量，因此收窄姿态会把已存俯仰拉回最近的合法值（+80° 在只剩趴下、蹲伏已松开后的下一帧 +45°，无鼠标输入；二者同时按住期间保持 +80°），松开姿态不移动已在更宽范围内的俯仰（−35° 保持 −35°）。

切片外 open item：`core_app_simulation_intent` 仍按 prone > crouch > stand 求值并只喂武器散布（`CoreAppMoveIntent.stance` → `CoreAppCombatBinding.user_stance`），与 `FigureOutStance` 的 crouch-first 不一致；它不在本切片内，未改动。

未改变：`core_app_remote_input_view_pitch` 的签名和单位（弧度，正值向上看）、偏航积分、`0.00333 × 45` 比例、`cl.invert_mouse`、组件 19/20 编码、BRCF 布局、BRWD full、Snowflake 与网络代码。服务端组件 20 合并门仍是固定 ±80°（`|值| ≤ 14564`，`core_app_net_transport.c:114,1399`）。2026-12-16 的“该 stance 当前只用于武器散布，不改变移动、触摸、视角、跳跃、载具或角色姿态”是当日历史；移动、触摸、跳跃、载具和角色姿态仍不受 stance 影响。

实测（2026-12-20 crouch-first 更正后）：Task 3 RED（更正前，先改测试期望、夹取仍是 prone 优先）**27 passed / 1 failed / 28 total**，失败在二者同时按住的期望 `engine/tests/test_core_app_remote_input.c:902: fabs(pitch - stand) < 1e-9 is false`；GREEN（`d64af166`）`test_core_app_remote_input` **28/28**、`test_core_app_actions` **4/4**，相关 CTest 选择 17/17、注册数 684 不变。Task 4 Step 1 Snowflake+ASan+UBSan（`build-aoi-asan`，`BREAK_ENABLE_SNOWFLAKE=ON`，Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，`-fsanitize=address,undefined -fno-omit-frame-pointer`，`ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`）在更正后的代码上重建两个目标并运行，为 **28/28** 与 **4/4**，退出码 0，无 sanitizer/leak 诊断。切片最初一轮（prone 优先版本）的 RED 为 27/1、失败在 `test_core_app_remote_input.c:900`，属于已更正的历史。

剩余边界：梯子（−40°..80°）、抓重物把下限抬到 −35°、趴下圆柱限制未实现，因为远端客户端没有梯子、持物或 `raise_distance` 状态；参考的姿态状态机与有效性守卫（`Player.cpp:1298-1310`）也未实现，远端客户端只读本 tick 的 held 动作、没有既往姿态状态。

**完整门禁（2026-12-20）**：在 `a44bcd8d` 上首跑失败——未过滤 CTest 为 684 项中 4 项失败（452.05 秒），三项合同中 2 项失败；失败项为 `test_core_app_checkout_attributes_dangling`、`test_core_app_naming_contract`、`test_core_app_contract_compat`、`test_core_app_ctest_config_contract`。门禁日志显示单一原因：本切片在 `core_app_remote_input.c` 的两处注释里写了参考源文件名，而 `core_app` 中性角色命名合同禁止 `core_app` 源码出现旧角色词；不是时序失败，也不是既有缺陷。`8e552312` 把两处注释改为引用参考函数名 `GetStanceAngleLimits` 与 `FigureOutStance`（仅注释，合同与测试未改）；`d660def8` 改写了计划 Task 5 段落里一处引用合同 CJK 违禁词的句子。全新独立评审 `agent-936` 核验该修复波：生产改动仅注释、去注释后的对象代码与基线逐字节相同、扫描范围内无违禁词、合同通过、无新破坏。在 `d660def8` 上复跑：构建退出码 0，未过滤 CTest **684 项全部通过、0 失败（570.04 秒）**，4 项按配置跳过，三项合同 **3/3（54.30 秒）**。本段改变了文档 HEAD，推送前在该 HEAD 上再跑一次完整门禁，其结果不在仓库内回写。

## 补充（2026-12-20）：连续两发夹具的第二发边沿移至 tick 90

`test_core_app_network_remote_input_fire_sequence` 的客户端夹具 `engine/tests/data/core_app_remote_fire_sequence.scenario` 只移动了第二发边沿：tick 80 的按下与松开改为 tick 90。tick 55 的视角输入、tick 60 的第一发边沿和 tick 400 的 quit 不变。上节 2026-12-17 的“tick 60、80 各产生一次点击”是该日的历史。

检查器、其驱动、共享服务端场景、绑定文件和 CMake 注册均未改动，没有放宽任何断言：仍要求两个不同的权威发射 tick、其间至少一个 idle tick、精确八事件顺序、seeded 散布值和继承速度；生产代码未改动。Task 1 实测：顺序 60/60 通过，三个并行 worker 36/36 通过且 36 次里两个请求的 `view_tick` 都不相同，共用服务端场景的四个兄弟测试 4/4，注册数仍为 684。

旧间距失败的原因：客户端只把场景事件应用到已呈现的快照帧，早期帧稀疏，20 tick 间距下两个边沿有时落进同一帧，服务端在同一或相邻 tick 发射两发，共享 event id 交错，检查器判红；这些运行里生产行为本身正确。

残余风险：如果 tick 60 之后的第一帧在 tick 90 或更晚才到达，两个边沿仍可能合并；Task 1 的 36 次与任务前的 60 次候选测量中都没有出现。这样的运行会在检查器里显式失败，不会被静默接受。

本切片只改一个测试夹具。切片级独立评审已完成：whole-slice 评审返回 Ready to merge: Yes，无 Critical/Important，六项 Minor，其中三项文档问题已修复，修复波经 scoped 复审逐项核验。完整门禁在包含本切片的 `6864fd19` 上通过：未过滤 CTest 为 **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（503.94 秒，`-j3`）**，四项 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，随后三项仓库合同 **3/3 PASS（56.04 秒）**。本段改变了文档 HEAD；推送前在该 HEAD 上再运行一次完整门禁，其结果不在仓库内回写。远端交付尚未执行。

## 现状核对（2026-12-22）

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-23）：生产客户端混音对端语音

- **接收**：`core_app --connect` 的 `remote_dispatch` 处理 `0x4007` 语音转发（`remote_voice_envelope`，`engine/apps/core_app/core_app_remote.c`）。信封版本必须为 1（信封编解码对 `0x4007` 已只接受 v1，此检查是防御）且 `core_app_voice_relay_decode` 成功，否则计 `voice_relay_invalid` 并继续；语音是尽力而为，坏转发不计 `protocol_errors`、不结束会话。转发头合法但帧本身畸形时由混音器的来源接收器计 `invalid`。
- **混音**：第一条合法转发时创建 `BreakVoiceMixer`，参数与服务端接收器相同（48 kHz 单声道 480 样本、抖动延迟 40 ms、容量 64、队列 4），最多 16 个来源、空闲 1000 ms 淘汰。帧按转发头中的来源会话号推入，`now_ms` 取 `SnowNowMonotonicMs()`；来源表满（OVERLOAD）由混音器计 `sources_refused`。混音器每次 pop 从每个来源取一帧到期的帧，按头文件要求每个 10 ms 帧周期只 pop 一次：客户端维护下一个帧时刻，每个 `core_app_remote_step` 补齐已到期的周期，最多 16 个（服务端每 tick 的上限）；循环 pop 会让先到期的来源与稍后到期的来源错开一帧。`core_app_remote_run` 写统计行之前以 `now_ms = UINT64_MAX` 最多 pop 128 帧，把抖动缓冲中剩余的帧混完，与服务端连接关闭时的尾部冲刷相同。
- **trace**：`network_client_stats` 行末尾追加 `voice_relays voice_relay_invalid voice_sources voice_sources_refused voice_accepted voice_invalid voice_mixed_frames voice_mixed_concealed voice_clipped voice_peak`；追加在末尾，已有匹配该行的合同不受影响。
- **合同**：`test_core_app_network_remote_voice_mix`（`engine/tests/test_core_app_remote_voice.cmake`，测试对端模式 `voice_mix`）。对端发快照后，交替发来源 7 与来源 9 各 20 帧 1 kHz、幅度 3000 的 ADPCM 音调，再发 1 条 magic 错误的转发和 1 条帧被破坏的转发，最后用时钟探测作屏障。要求 `errors=0`、`voice_relays=42`、`voice_relay_invalid=1`、`voice_sources=2`、`voice_sources_refused=0`、`voice_accepted=40`、`voice_invalid=1`、`voice_clipped=0`、`voice_mixed_frames ≥ 20`、`voice_peak ≥ 5000`（单一来源约 3000，超过 5000 说明两路相加）。本机一次运行为 mixed=21、peak=5972。
- **TDD**：测试先于实现提交（`60d66a57`），在未改动的客户端上因统计行缺 `voice_relays=42` 判红；实现 `c578e208` 后通过。复审后 pop 改按帧时钟。五个变异（全部转发按同一来源推入、pop 一律不出帧、只去掉结束前冲刷、跳过转发解码检查、不推入混音器）都使该测试判红。
- **已知限制**：结束前冲刷在每次 `core_app_remote_run` 返回前执行；生产 `main.c` 只调用一次，测试 driver 多次调用时之后到达的帧不再经过抖动延迟。

仍缺：混音结果不经音频设备播放（`--connect` 不打开音频系统）；每来源增益；Opus；真实声学验证。

## 补充（2026-12-23）：远端关卡用户进出载具

- **输入**：远端关卡用户（`--level-users`）的 BRPI 输入第三轴 `az` 此前两端只做 ±8 校验、无人读取。现在约定它承载按住的按键：客户端 `core_app_remote_input_move` 在交互动作按住时写 1，否则写 0；服务端 `net_prediction_apply` 只接受 0 或 1，其它值与越界轴一样拒收；`net_level_user_intents` 把它填入 `CoreAppLevelUserIntent.buttons`（bit 0 = `CORE_APP_LEVEL_USER_BUTTON_INTERACT`）。BRPI 布局、大小与预测步骤不变。
- **关卡层**：`core_app_level_users_apply` 与轴一样保存每个槽的上次按键；本次有输入且交互由未按变为按住时，把槽号写入 `CoreAppLevelUserEvents.interact_slots`；新会话从未按开始；未知按键位拒收该 intent。`seated` 的槽保留输入、列入 `states`，但人物不步进。
- **载具**：`app_level_users_vehicle`（`core_app.c`）按槽号顺序处理按键，规则与本地 `app_tick_vehicle` 相同：车空且水平距离不超过 3 m 时上车，该槽成为司机；司机再按在下车点下车（人物置于下车点、速度清零）；车上有人时别的槽按键被拒。trace 为 `event=level_user_vehicle_enter|exit tick generation slot ok`。远端司机的 `ax/ay` 作为转向与油门；每个物理 tick 把司机放到底盘位置；司机的连接离开时车被释放。本地用户在远端用户驾驶时按键写 `event=vehicle_enter ... ok=0`。原来把 `vehicle.occupied` 当作"本地用户在车上"的读取点（追踪者占位转向、战斗绑定、视角抖动宿主、本地人物步进与贴底盘、关卡检查点标志）改为只看本地司机。
- **记录与回放**：关卡用户记录行末尾追加按键字段，解析接受 7 或 8 列（7 列按键为 0）；上文 2026-11 小节的 7 列格式描述是当日记录。
- **会话交换**：同一 tick 内槽位离开又以新会话加入时，`app_level_users_vehicle` 比较记下的司机会话与槽位当前会话，不同即释放载具；新会话的按键只会是上车，不会对一辆它没进过的车执行下车。
- **合同**：`test_core_app_level_users_vehicle` 用记录格式的输入回放驱动槽 0：第 1–50 帧左移靠近载具，第 80 帧按键上车，第 140 帧下车，第 160–190 帧右移离开，第 200 帧再按因超出 3 m 被拒；随后走回、第 250 帧上车并前进（第 269 帧载具 throttle=1），第 270 帧槽位换会话，载具当帧释放，新会话第 275 帧的按键是上车且因超出范围被拒。要求五条事件完全按此顺序、第 80–139 帧载具 occupied=1、第 140 帧为 0、下车后位置在底盘右侧、第 270 帧 occupied=0。未选用两进程端到端测试：生产客户端每收到一个 World 快照才产生一条移动输入，快照间隔几十到上百帧，按键无法落在指定帧。单元测试：`level_users_report_interact_presses_as_edges`、`level_users_seated_slot_keeps_input_but_does_not_step`（`test_core_app_runtime`）、`level_users_third_axis_carries_the_interact_button`（`test_core_app_net_transport`）、`move_input_sends_the_held_interact_button`（`test_core_app_remote_input`）。各测试先于实现提交并判红。六个变异（去掉距离检查、司机按键不下车、按键不按边沿、在车上仍步进、第三轴不校验、客户端不发按键）都使对应测试判红。

- **已知限制**：
  - 按键按"每条被消费的输入"取边沿，而生产客户端每收到一个 World 快照才产生一条移动输入。同日后续修复（见下一小节）让客户端锁存两条输入之间的按下，此条限制已解除。
  - 远端司机在车上时服务端不推进其人物步数，客户端的人物预测仍按 ax/ay 步进，每个确认了新输入、而步数未推进的快照都会重置预测（计入 `predict_timing_resyncs`）；同一输入 tick 的快照正常对账。同日后续修复：在车上的槽仍计步数（人物不移动），客户端的步数对齐检查因此成立，快照把预测校正到底盘位置而不是重置（`level_users_seated_slot_keeps_input_and_counts_but_does_not_move`）。客户端仍按 ax/ay 预测人物走动，每个快照都会产生一次校正；没有两进程测试证明 `predict_timing_resyncs` 保持为 0。
  - 关卡检查点只记录本地司机；远端司机与关卡用户一样不进入检查点：保存时若是远端用户在驾驶，恢复后载具为空。

仍缺：远端 trigger 的通用 Flow 目标映射、完整物品实体拾取与表现、chaser 的交互；远端司机的客户端预测；用户间碰撞；远端用户的渲染与存档。

## 补充（2026-12-23）：客户端锁存两条移动输入之间的交互按下

- **问题**：上一小节的客户端只写本条输入时交互键是否按住。移动输入每个 World 快照才产生一条，快照间隔几十到上百帧，于是两条输入之间的点按丢失，按住跨过多条输入也只被服务端认作一次，联网时上下车不可靠。
- **改动**：`core_app_remote_input` 在应用 scenario 键事件时用 `core_app_actions_interact_pressed`（与开火的 `core_app_actions_fire_pressed` 同一套 `break_kernel_action_map_event_pressed` 判定）计数交互按下。`core_app_remote_input_move` 每有一次未发送的按下就输出一条 `az = 1`，紧接着的一条输出 `az = 0`，使服务端每次按下都看到一个"未按→按住"的边沿；两次按下排队时依次为 1、0、1、0。按住不放不再重复发送；发出按下的下一条输入即报告松开，即使键仍按着。`core_app_remote_input_done` 要求所有按下及其后的松开都已产生，客户端的移动排空才开始，结束前的最后一次上下车不会丢失。锁存只在产生移动输入的客户端开启（`core_app_remote_input_set_latch_interact`，`core_app_remote_open` 按 `--level-users` 设置）：其它客户端没有东西会消费锁存，若照样计数，scenario 里一次 `e` 点按就会让 done 永不成立、运行以 quit 超时失败（复审第二轮指出，补测 `interact_presses_do_not_hold_a_client_without_movement_inputs` 先判红）。关卡切换期间的按下在下一个关卡接受后作为第一次按下发出。服务端与 BRPI 不变。`core_app_remote_input_move` 的输入参数因此不再是 const。
- **合同**：`move_input_latches_an_interact_press_between_inputs`（`test_core_app_remote_input`）：两个快照之间的点按在下一条输入为 1、再下一条为 0；跨多个快照的按住只产生一次 1；同一快照前的两次点按依次输出 1、0、1、0。先提交并判红（`de5ecf7e`），实现 `32476e9c` 后 30/30。复审（`agent-948`）指出 quit 前的按下被丢弃：客户端在 scenario 结束即进入排空，不再产生输入；补测"quit 前一帧的点按"（`09c7b338`，RED）并让 `core_app_remote_input_done` 等待按下发完。三个变异（不计数按下、发送后不插入松开、done 不等待按下）各使该测试判红。


## 补充（2026-12-23）：远端关卡用户接入 kernel Area

- **Actor 投影**：`CoreAppLevelUserActors`（`core_app_simulation.{h,c}`）按槽号和 session 对齐 World Entity 与 kernel Actor。join 创建带 `Position` 的实体，leave 销毁，session swap 先销毁旧实体再创建新实体，关卡销毁在 `break_kernel_level_close` 前清理。使用无 `lua_module` 的 `RemoteUser` class，避免远端 Actor 进入本地 User 脚本 tick；网络 World schema 和 Snowflake 不变。
- **位置时序**：人物与上下车更新后同步一次；物理步把远端司机放到底盘后、Area tick 前再同步一次。区域包含与 0.25 m 滞后继续只由 `break_kernel_area_tick` 计算，没有第二套区域查询。
- **trace**：本地用户以外的精确 Entity 匹配进入固定容量队列，`break_kernel_area_tick` 后按回调顺序写 `event=level_user_area tick=N generation=G slot=S area=trigger|sight kind=enter|leave`；despawn 的 leave 也在同一批写出。远端 enter 不设置本地 `target_in_sight`、不产生 `key=1001` Flow post、区域音效或 haptic。远端 trigger 的通用 Flow 语义仍是独立后续决策。
- **TDD**：三个直接测试先因投影 API 缺失编译失败，随后覆盖位置、join/leave、session swap 和 clear/rejoin。真实 replay 在旧生产代码上正常退出但没有任何 `level_user_area`，以此取得行为 RED；现在精确要求八条事件：gen1 sight enter、trigger enter/leave、tick 80 session swap 的 sight leave/enter，gen2 sight enter、trigger enter/leave。replay 同时要求本地 Flow/音效/haptic 次数为零。删除 sight 接线的变异使合同只剩四条 trigger 事件并判红，恢复后通过。
- **实测**：`test_core_app_runtime` 154/154；普通 focused（Area、载具、runtime、lifecycle）4/4；完整普通 CTest 619 项为 615 PASS + 4 个既有条件 SKIP + 0 FAIL；Clang ASan+UBSan+LSan focused 3/3，无诊断。固定 Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 的生产移动、World level-users、角色预测三条真实回路 3/3。

仍缺：远端 trigger 到 Flow 的通用映射、物品拾取、chaser 对远端用户的感知/目标选择、用户间碰撞、渲染与存档。上文 2026-11-30 的“不是 World 实体、不注册 kernel actor”是该日历史边界；完整 CryENGINE parity、其它实体平台和远端 CI 不由本切片声明。


## 补充（2026-12-23）：simulation 姿态优先级与参考一致

`core_app_simulation_intent` 现按 **crouch > prone > stand** 计算 `CoreAppMoveIntent.stance`，实现提交 `029f58c3`。参考 `FigureOutStance` 先测 `ACTION_CROUCH` 再测 `ACTION_PRONE`，且 `OnActionProne` 不清 `ACTION_CROUCH`，因此二者同时按住必须返回 CROUCH；先松开 crouch 才返回 PRONE，二者都松开返回 STAND。共享 ActionMap、武器散布输入、远端视角 crouch-first 夹取及全部网络协议保持不变。

测试先改合同并在未改生产代码时得到 **153/154**，唯一失败是同时按下未返回 CROUCH；最小修改后 runtime、weapons、projectile、core_app combat **4/4 PASS**，ASan+UBSan **4/4**，完整普通 CTest **619 项 0 FAIL（615 PASS + 4 个既有 SKIP）**。上文 2026-12-16 的 prone-first 和 2026-12-20 的切片外 open item 是历史记录；姿态胶囊、动画、移动速度、梯子/持物限制和完整姿态状态机不在本切片。


## 补充（2026-12-23）：远端关卡用户经 Area/Flow 获得物品

- **行为**：`55d49a12` 让 trigger Area enter 经 `break_flow_runtime_post_targeted` 复用现有事件 `1001`、30 tick DELAY 和 AddItem，把物品 1 加入对应远端 Actor 的权威 kernel 背包。普通本地 post 与固定节点目标不变；这不是交互键直接加物品，也不是新的客户端背包请求。`NO_TRIGGERS` 抑制 Flow/物品效果，既有 `level_user_area` 诊断仍保留。
- **生命周期**：待处理 Area 事件保存精确 Entity。`app_sync_level_user_actors` 包装原有两个 Actor 同步点，在移除或 session swap 后按旧 `(index,generation)` 调用 `break_flow_runtime_discard_entity`，避免旧事件 `STALE` 回滚重试或进入新会话。新 Actor 的物品观察从 0 开始。共享 Flow tick 先于远端 intent/session 变更；同 tick 到期事件可先提交给旧 Actor 再销毁，但绝不能转给新 session。
- **trace 与本地隔离**：远端 `event=level_user_flow kind=post|post_failed|discarded` 与 `event=level_user_item` 记录服务端结果，不是新复制协议。远程 enter 不产生本地 `event=item`、本地 Flow post、拾取/chaser 音效、haptic 或 `target_in_sight`。本地 `user_items`、checkpoint、BRPI/BRWD/BRCE、消息 ID 和 Snowflake 源码未改。
- **TDD**：三个 slot 的 replay 先确认都进入 trigger，再以 0 个远端 post 判红；真实 Snowflake 以 0 个远端物品判红；CI 选择以缺新场景判红。实现后 replay 为 slot 0 post 34 → item 65、slot 1 post 47 → item 78、slot 2 post 60 → tick 80 换 session 时 `pending=1` 取消且后两代均无物品。一次真实生产 server/client 观测为 post 357 → item 388，该 tick 只是观测，不作固定网络时序合同。
- **回归与变异**：focused **8/8**（replay、Area、载具、runtime、本地 Flow、真实 item/move 网络和 CI 语义）；CI 语义、命名、CTest 配置、编码 **4/4**。普通 post、忽略 NO_TRIGGERS、跳过旧事件取消、误入本地 pending-enter 均被判红；Task 2 已用永久同 index/不同 generation 测试覆盖身份变异。恢复后 focused 再次 8/8。

仍缺：远端 trigger 的通用 Flow 目标映射、完整物品实体 `PickUp`（武器/附件选择、拾取物移除/respawn）、拾取音效与 RMI 表现、客户端背包复制/预测/渲染/存档、chaser 目标选择、用户间碰撞。完整普通 CTest、sanitizer 和远端工作流结果以 `Implementation_Status.md` 的实际交付记录为准，本段不预写。长期完整 CryENGINE parity 继续 active。


## 补充（2026-12-23）：prediction slot 的生产持久身份 scope 校验

- **映射生命周期**：`f2ba9066` 将 slot id 映射创建和绑定移入 `net_world_create_prediction_slots`，在 `world_prediction_slots_created=true` 前为全部 8 个槽绑定 `world_key=1` 的持久 id。无 `--world-client-view` 也有映射；client-view merge 只复用它，`net_client_view_destroy` 统一释放并清空 id 数组。测试视图只借用 `prediction_ids`，不新增生产身份命名空间。
- **最终过滤顺序**：`81234a93` 在每次 `net_world_prediction_keep_user` 中设置当前连接的 `BreakNetEntityScope`。`net_world_prediction_keep` 的固定对象、距离、同组、level-user 和未分配槽等既有规则保持原顺序，slot 通过全部物理规则后才调用 `break_net_entity_scope_keep`。legacy 与 reliable 共用该校验；未绑定、错误 world 或已释放 id 被裁掉，正常可见实体的 delta/wire 不变。
- **TDD**：映射存在性合同先因测试视图缺 `prediction_ids` 编译 RED，随后 direct **177/177**。真实解绑的 legacy/reliable 两例在旧实现上为 **177 PASS + 2 FAIL**，实现后 **179/179**，相关网络回归 **5/5**。测试助手先释放 snapshot 和 fixture 再统一断言，避免首个 RED 干扰后续用例。
- **变异**：临时把最后一步改成 `return true`，精确恢复 **177 PASS + 2 FAIL**；还原 scope 调用后重新取得 **179/179** 与网络 **5/5**。

仍不接 `break_aoi_compute` 或空间网格，不修改 Snowflake、BRWD/aspect 持久身份编码、消息 ID、schema 或客户端权限，也不交付跨 World 换级身份迁移。完整普通构建、sanitizer、全量 CTest 与远端工作流以 `docs/Implementation_Status.md` 的实际结果为准。长期完整 CryENGINE parity 继续 active。


## 补充（2026-12-23）：生产客户端对端语音 PCM 播放

- **配置与生命周期**：`5325c6f1` 在 `CoreAppRemoteConfig` 增加借用 `AudioSystem *voice_playback`，默认 NULL 保持统计-only。`7ba567b5` 在第一条合法 relay 时以 48 kHz 单声道 master bus 懒创建 PCM stream，client destroy 先关 stream 再销毁 mixer。`f536d925` 让生产 `run_remote_client` 在 `--connect --voice-relay` 时拥有 AudioSystem，并保证 client/stream 先销毁、AudioSystem 后销毁。服务端 `--voice-relay` 行为不变。
- **CLI**：`--audio=null` 创建明确的 null 后端用于确定性回路；`--audio=device` 使用默认或 `--audio-device` 指定输出，创建失败、未知名称或 miniaudio `Null` 后端都拒绝，不静默退回统计-only；remote `--audio=record` 明确拒绝。`test_core_app_remote_voice_options` 还用 `NULL Playback Device` 证明 Null 后端不能冒充真实设备。
- **播放与背压**：普通和 concealment 帧都写入 `audio_pcm_stream_write_i16`。部分写入继续等待，每 1 ms 检查一次，单帧上限 2000 ms；超时或音频错误增加 `voice_playback_write_failures` 并经 tick/flush 传播，不把部分帧计作成功。`voice_playback_frames/samples/write_failures` 只追加在既有统计末尾。
- **TDD**：self-test 先链接 RED，合法 48 kHz 夹具下覆盖四帧及 concealed 输出和满 ring 约 2 秒超时。真实 peer 初版为 42 relays、`playback_frames=0`、`render_peak=0`，lazy open 后 FAKE render 出现两路混合峰值。生产 null 初版为 server-only CLI 冲突，接线后 unit/FAKE/null/options/legacy/auth/world **7/7 PASS**。跳过写入、跳过 concealed、接受部分写入、移除 lazy open、恢复 server-only、允许 record、接受 Null 后端均 RED 并恢复；提前销毁 AudioSystem 在 ASan 下精确报 `heap-use-after-free`。

真实听测、声卡、Opus、空间化及完整 CryENGINE parity 不在本切片。Snowflake、wire、ADPCM、抖动和混音规则未改；完整 sanitizer、完整 CTest 与远端结果以 `Implementation_Status.md` 的实际记录为准。


## 补充（2026-12-23）：生产客户端播放服务端原生语音

- **数据面**：`b480f844` 让 `--connect` 接收已有 `0x4006`，由独立 `BreakVoiceReceiver` 做 BRV1/BRV2 校验、40 ms jitter、排序与 concealment；`5ec11149` 以同样 48 kHz 单声道参数创建 `voice_server_stream`。`254fabba` 增加零值关闭的 `voice_server_receive`，只有 `--voice-relay` 或统计-only 测试显式开启，未开启时同一 peer 的 relay 行为保持而原生统计为零。原生语音没有 session id，不伪造成 `0x4007` 或 mixer 的来源 0。AudioSystem 同时混合原生 stream 和 relay mixer stream，二者不能串接。
- **统计与兼容**：行末新增 `voice_server_accepted/invalid/frames/concealed/peak`，只描述原生通道；原 relay/mixer 字段不变。无原生输入时五项为零，无播放配置时仍统计-only，playback 计数是两个 stream 的总和。普通和 concealment 帧共用原 1 ms/2000 ms 有界写入；销毁仍是两个 client stream 先于 AudioSystem。
- **TDD**：先以 relay 正常而原生统计全零取得 RED，再以原生统计存在但 PCM 为零取得第二阶段 RED。`voice_server_mix` 含 20 个有效原生帧、一个缺序号和两个畸形 BRV2，并保留旧 42 个 relay。FAKE 要求三路叠加峰值；真实 `core_app --voice=fake` 到生产 `--connect --audio=null` 回路要求原生接收、非零峰值和完整 playback 计数。移除 dispatch/pop/stream、共享 stream、跳过 concealment 均判红并恢复；提前销毁 AudioSystem 在 ASan 下报 use-after-free。
- **证据**：普通 focused **10/10 PASS**，Clang ASan+UBSan/LSan 同样 **10/10 PASS**。`f2e6912b` 把三项新测试加入 Snowflake 选择；独立审查后按真实 CTest 集合把实际执行合同修正为 69 项，不能把配置数写成远端通过数。

生产客户端采集上行、Opus、空间化、真实听测与声卡仍开放。完整 CTest、最终文档 HEAD 与远端结果不在本段预写；长期完整 CryENGINE parity 继续 active。


## 补充（2026-12-24）：生产客户端语音上行

- **共享与所有权**：`core_app_voice_default_config` 统一普通 core_app 和 remote 的语音处理参数。`CoreAppRemoteConfig` 借用 `voice_capture`、`voice_reference` 和 `voice_capture_threaded`，生产 runner 拥有这些对象。fake 使用独立 FAKE reference，device 复用真实输出作为参考并启动 worker；默认 off 不创建任何上行对象。
- **协议与统计**：welcome 后才启动 capture，PCM 经现有处理链后编码 BRV2，以 `0x4006`/v1 发送。`voice_capture_frames` 取 produced，`voice_frames_sent` 仅计成功发送，另记 sequence gaps 与 send failures。编码失败、实际发送失败和正常 CLOSED 分开处理，失败不增加 sent，停止时仅 OK 才 drain。
- **CLI**：`--voice=fake|device` 必须同时指定 `--voice-relay`，否则连接前明确拒绝。真实采集名称或 Null 后端失败，不静默退回 fake；显式 fake/null 输入仅用于确定性验证。
- **TDD 与证据**：真实 peer 验证 threaded worker 和独立 BRV2 解码，真实三进程验证 sender→server relay→receiver 的完整生产路径。发送端 capture/sent、服务端 received/relayed、接收端 relays/mixed/playback/peak 均直接断言，发送端 relays=0。普通与 ASan+UBSan focused **13/13 PASS**，真实上传回路各 20 次连续通过。runner 不建 capture、跳过启动/注入/发送、失败计成功、提前销毁 capture/输出均分别 RED；恢复后通过。

真实麦克风/扬声器、听测、跨机、Opus 与空间化仍开放。完整 CTest 和远端结果以 `Implementation_Status.md` 的实际记录为准，长期完整 CryENGINE parity 继续 active。


## 补充（2026-12-24）：预测槽 `key_id` 的按连接视图过滤

`CoreAppNetTransportConfig.prediction_identity_self_only` 与 CLI `--prediction-identity-self-only` 默认关闭。启用后 `net_world_prediction_keep_component` 对非组件 10 一律保留；组件 10 只在解析出的 prediction slot 等于当前连接自己的已分配槽时保留。规则在既有实体谓词之后作用于联合视图，不改变权威 World、schema 或线上格式。未知连接、未分配槽、非预测槽的组件 10 都不公开。

transport 创建要求 world replication + prediction，并拒绝 anonymous 与 `world_use_legacy_publish`，包括 reliable 与 legacy fallback 同时设置的情况。resolver 对打开连接返回该槽固定上下文；迁槽后按新 connection key 重新解析，不共享另一个连接的可见身份。测试辅助视图也调用同一个 `break_world_snapshot_filter_view`，没有单独绕过组件谓词的实现。

TDD 的 transport RED 先因配置成员不存在而编译失败，CLI RED 为未知参数。实现后 `test_core_app_net_transport` **184/184**，transport/CLI/兼容/命名相关 CTest **4/4**。覆盖双连接、AOI/同组组合、逐 reliable epoch、重连迁回原槽和非法配置；全部保留、误删自己的身份、不安装 resolver、测试 helper 绕过过滤、legacy 未拒绝的变异均判红后恢复。

两个真实生产回路分别验证 publication 与 reliable 的双设备对称身份、AOI、full/delta 和恢复。测试不能通过隐藏组件 10 推断实体是否存在：B 实体存在性仍由 slot 1 的位置与 live flags 判定。B 在认证后立即建立 WorldPeer，读取并 ACK 初始 full，再以同一持久 inspector 接受后续 full/delta；等待身份与移动均走实际 accept 路径，不按 prediction tick 猜 World tick。每次成功应用 B attempt 后都执行身份回调；首次看到自己的身份后，后续缺失、重复或错槽均计 mismatch，而不是只检查泵送后的最终 World。恢复后两项 **2/2 PASS**，旧默认、匿名、interest 与两项新场景合计 **7/7 PASS**。

这只是 Break 的 opt-in 隐私策略，不宣称 CryENGINE 有同名字段/选项，也不提供通用 ACL。仅验证 Linux 本机回路；原生平台、跨机、公网、远端 Snowflake 和完整 parity 不在本切片交付范围，最终门禁与远端结果见 `docs/Implementation_Status.md` 的实际记录。

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。
## 补充（2026-12-24）：上传失败、语音分段与实体范围审查修正

- **普通 level load**：候选关卡在首次 GPU 上传前就记录 mesh 设备与清理所有权，任一后续上传失败都会销毁已上传的部分网格；`core_app_level_commit` 未提交而失败时，普通加载负责销毁整个 candidate，checkpoint 原有清理路径不变。第二次上传注入失败连续执行两次，创建/销毁计数各为 4，runtime **155/155**。测试替换的是设备边界，未冒充真实驱动故障。
- **分段语音运行**：客户端记录 capture active；connect、公开 step 和后续 run 都按需幂等启动，stop 后清状态。同一客户端 `run(...,1)` 后 `run(...,2)` 在手动和 threaded 下都成功，发送帧数继续增长，gaps/send_failures 为 0。测试使用真实服务端与两个连续 World 包，不再由测试手动重启 capture 掩盖生命周期。
- **最终实体 scope**：level-user 的物理距离通过只表示继续检查，不再提前返回 true；距离失败或 NaN 才直接拒绝，最终仍执行 `break_net_entity_scope_keep`。Runtime 与 reliable 两种配置均覆盖“近距离其他 slot 的持久 id 已释放仍必须裁掉”，net_transport 内部 **186/186**。

## 补充（2026-12-25）：蒙皮法线中间值与震屏断言完整性

- **大法线**：`core_app_mesh_transform_normal` 在有限输入变换后的单精度长度平方溢出时，以 double 重算逆缩放、旋转和归一化，避免返回零法线。普通路径及零缩放/低长度回退不变；`test_core_app_mesh` **6/6**，关联 runtime 回归通过。
- **震屏合同**：七组 CLI 运行分别提取视图轨迹后，每组都必须恰有 **11 条 `event=view`**，然后才比较参数顺序、独立覆盖、显式零值及默认轨迹。这样缺视图输出不会被空列表比较误判为通过；CLI 配置行为没有变化。

## 补充（2026-12-25）：RELOAD 夹具与生产接收端退出

- **夹具几何**：RELOAD 不再直接复用持续前进的 lifecycle scenario，而是在已有近距 `core_app_remote_fire_view_server.scenario` 上插入 tick-500 换级，并在换级后前 30 tick 重复首代的连续前进。两发前另等待 User 位于 `z=2.4..2.6`、目标位于 `z>2`，防止地形与 `DynamicWall` 遮挡。原 lifecycle、INFLIGHT、LETHAL 场景不变；命中、退休、伤害、换代和关闭断言不放宽。
- **停止路径**：reactor close 先完成当前输出，在写缓冲为空时关闭写方向，再执行 close；stop 在 driver 退出后、后端连接句柄销毁前对有效连接兜底关闭写方向，让生产接收端获得确定的 TCP EOF，同时避免与关闭回调或 fd 复用并发。Snowflake 源码和 pin 未改。临时诊断和依赖侧试验均已清理，主仓库实现的 RELOAD 连续 **100/100 PASS**，不把结果外推为所有环境下的永久稳定性。

## 补充（2026-12-25）：分段语音停机时的 TCP 复位修复

- **根因**：`net_drain` 在 `net_destroy` 之前执行，旧实现先逐槽调用立即 close。持续上行语音使服务端 socket 仍带未读输入，销毁时产生 `ECONNRESET`；客户端可在第二 World 包前失败。后补于 `net_destroy` 的排空太晚，不能替代这一阶段的正确行为。
- **实现**：`net_drain` 现在在同一 1000 ms 期限内以最多 10 ms 的 `break_net_reactor_drain` 时间片与既有 `net_pump` 交替执行。适配器拒绝新发送、排空已有输出、执行写方向半关闭并继续读取上行帧，直到对端收到最终数据和 EOF 后关闭；随后仍执行既有 `net_close_slot` 与最多 8 轮 `net_pump`。若对端等待服务端先退出，普通 close 会清除半关闭等待标志并完成剩余连接；最终仍由 `net_destroy` 的强制 stop 兜底。
- **启动器竞态**：`test_core_app_remote_launch.cmake` 不再向多进程管道输出成功消息。失败时仍返回真实客户端 rc 和输出；没有任何产品断言依赖该消息。此前可出现远端 core_app 已返回 0，而包装 CMake 在下游先退出后写成功消息、以 SIGPIPE 结束的假产品失败。
- **验证**：适配器真实 TCP 用例覆盖持续上行、最终 PING 完整到达和干净 EOF，提前 `SetClose` 的变异实际判红。生产语音 `run(...,1)` → `run(...,2)` 仍要求两个 World 包、手动/threaded capture 均继续发送且 gaps/send_failures=0，最终连续 **20/20 PASS**。完整时序图见 `runtime_network.md`；全量、sanitizer 与远端结果不在本段预写。


## 补充（2026-12-25）：`--world-identity` 的独立权威映射与生产验收

`CoreAppNetTransportConfig.world_identity` 默认 false，启用要求 `world_replication`。`net_world_identity_create` 在两个固定 World 对象和全部预测槽创建后，另建 `BreakNetEntityMap`：固定对象 id 1/2，预测槽 id 3–10，world_key=1。它不复用也不迁移 `client_view_ids` 的 1–8；publisher 在 `net_world_destroy` 中后于 World Session 销毁。`CoreAppRemoteConfig.world_identity` 以同一 CLI 开关启用每连接接收 map，默认不分配。

Session 发布端把该 map 当作借用权威源，每个 attempt clone 并按本连接 target 视图过滤，World 与身份共用同一历史基线。隐藏 id 不进入目标 hash；隐藏为 UNBIND、恢复为 BIND。clone/编码/容量失败不产生 attempt，OVERLOAD resume 保留原 World/map/payload，ACK 和 full/rebaseline/close 同时推进或释放对应快照。未启用时仍走 v1，既有 CLI、快照和生产场景保持原行为。

TDD 先得到配置/测试视图及四个 CLI 场景的 RED，再取得 transport **187/187**、CLI 合同和默认 World/remote-world/reliable **3/3 PASS**。Session 历史、过滤、空身份变化、pending 后源映射改变、clone/delta/分片失败、位置交换与空 full 分别覆盖；普通 loopback 最终 **18/18**，recovery **52/52**，ASan+UBSan+LSan 的 recovery/loopback/map/生产场景合计 **5/5 PASS**。

两个生产 CTest 使用不同设备身份和真实 TLS/AUTH-v2：固定对象与可见槽位正反映射、B 断开 UNBIND、重连 BIND、仅 A 的 hash 失败与 full 恢复，B 不共享 A 的 rejected/NEED_FULL。publication 精确检查迁移，reliable 允许逐出后的 full 重同步。普通关联 **7/7 PASS**，两项生产场景与 loopback 的 sanitizer **3/3 PASS**。不同实体改绑仅由 Session 层覆盖；aspect、跨代迁移、共享 live World、跨机和完整 parity 继续开放。独立 scoped review（含最终测试环境修正复核）为 **Ready: Yes**，无未关闭发现；完整门禁与远端结果以 `Implementation_Status.md` 为准。


## 补充（2026-12-26）：`--aspect-identity` 的服务端绑定与生产 remote 学习

`962d3576` 增加独立、默认关闭的 `--aspect-identity`。服务端要求同时开启 `--aspect-replication`，否则在启动前报告 `--aspect-identity requires --aspect-replication`；开启后 authoritative/inbound Store 都为固定 `{1,1}`、`{2,1}` 绑定持久 id **1/2**，失败沿用 transport 启动回收。它与 `--world-identity` 无关。CLI help 明确标为 `server: requires --aspect-replication; --connect: independent`，目标合同精确检查该限定。零初始化、未指定开关和默认 `aspect` 场景继续保持 **BRA1** 及零身份统计。

`39dfa21a` 将同一开关转发到生产 `core_app --connect`。remote 只 pre-adopt 两个固定 handle，不预绑期望身份；首个及后续合法 BRA2 经既有 BRFG/Session/owner-drain 路径应用后，才从 Store 读到实际身份。canonical peer 正例的自定义 source id 是 `0x1122334455667788` = **1234605616436508552**，target id 是 `0x2233445566778899` = **2464388554683811993**。state/stats 均从 Store 查询，health 失效保留身份，NULL receiver 的两个 stats 字段为 0。

必须区分两组端到端证据：

- `test_core_app_network_aspect_identity`：真实生产服务端 + 独立 `test_core_app_net_client`，学习 id 1/2，并保留反序片、重复片、schema mismatch、上传和服务端 drain 统计。默认旧回路与新回路 **2/2 PASS（48.47 秒）**。
- `test_core_app_network_remote_combat_aspect_identity`：保留 canonical 测试 peer + 生产 remote CLI 丰富正例和公共组件 driver 正例，并增加 `combat_aspect_identity_ready` 的启用/未启用生产 CLI 配对。丰富正例 applied/drained=3/3、rejected=0、duplicates=1、epoch=2、health=92、flags=0、convergences=1。ready 配对先建立相同 level/combat source/target，再发同一完整 BRA2 baseline 和合法重复首片；启用方 applied/drained=1/1、duplicates=1、source identity=0、target identity=2464388554683811993、epoch=1、health=93、convergences=1，未启用方 rc=2、`errors=1`，保留 World applied=1、combat shots=1、damage=1、health=93，而 Aspect initializations/applied/rejected/drained/projection/identities 全为 0。首个 completed packet 在任何 Aspect commit 前被拒绝会回收半初始化 receiver。direct **10/10**，Task 3 当时 focused **10/10 PASS（32.08 秒）**；最终修正门禁见状态记录。Task 1 transport 另为 **190/190**，focused **2/2 PASS（10.84 秒）**。

Aspect persistent id 不改变 BRCE：正例 combat/Aspect target 仍为 **4294967298**，用 persistent target id 查询两种状态均失败。disabled direct open 返回 INVALID 且 receiver=NULL。CI 精确正则本地注册 **79**，新增两项注册为 **2**，语义 **1/1 PASS**，不表示远端执行。Tasks 1–3 的完整仓库门禁留到 Task 4，实际结果见 `docs/Implementation_Status.md`；本切片远端 CI/Windows/Proton/QUIC/Snowflake 与全进程 core_app TSan **NOT RUN**。

剩余边界是动态 Aspect id 分配、跨 World/跨 handle 迁移、共享 live World 和权威合并。上述两组测试没有运行生产服务端/生产客户端专用 Aspect 回路，不能据组合证据声称该拓扑已通过；跨机、公网、实体平台、QNX、`#326` 和完整 CryENGINE parity 仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：生产服务端/生产客户端的 Aspect 身份验收

新增 `test_core_app_network_remote_projectile_production_aspect_identity` 直接复用生产 projectile 三进程拓扑，而不是组合独立测试证据。生产服务端与生产 remote 都显式使用 `--aspect-identity`，独立 fire-only 客户端负责真实开火；最终同一 stats 行必须同时满足原 projectile/BRCE/Aspect/convergence 条件和 `aspect_source_identity=1 aspect_target_identity=2`。remote 仍只 pre-adopt，id 来自实际 BRA2 apply。

原生产 default 已覆盖 BRA1 Aspect，现与 reload/inflight/lethal 一样额外要求默认身份 0/0。新场景未接 launcher 时因 0/0 RED，接线后与 default **2/2 PASS**；省略 remote opt-in 的敏感性变异因 BRA2 拒绝 RED，恢复后 **2/2 PASS（2.69 秒）**。没有修改产品 C/C++ 或协议。Snowflake CI 选择为 **80** 项，实际远端执行不预写。动态身份分配、跨 World/跨 handle 迁移和共享 live World 不在本切片。

## 补充（2026-12-27）：远端载具进入的权威视角目标门

Task 1 `ff666dd2` 在 `CoreAppLevelUserIntent` 尾部携带 `view_flags/view_direction`。transport 只在当前连接的权威视角查询有效时设置 REQUIRED|VALID；启用 client-view 但尚无有效快照时只有 REQUIRED，进入 fail-closed。未启用 client-view 时 flags/方向全零，保留 legacy reach。视角与 interact 来自**同一服务端应用 tick**，不是客户端按键瞬间的关联 revision。

Task 2 `f5f9dbbf` 让真实 remote enter 消费 `core_app_level_user_view_target_allows`。CryENGINE v3.1.2 参考为默认 `CInteractor` 的 `"p"` 邻近查询和 `PerformViewCenterAndDotFilteredProximityQuery`（`Interactor.cpp:32-36,255-325`、`WorldQuery.cpp:108-123`、`CryActionCVars.cpp:14`），初始阈值 0.8 且接受条件严格为 `dotToItem > bestDotResult`。Break 当前唯一载具候选先走原 **3 m 水平 reach**，再以人物位置加 **0.25 m 眼高**为 eye、权威 chassis body position 为 target；两个三维方向归一化后仅 **dot > 0.8** 才允许进入。缺失 applied intent、REQUIRED 无 VALID、零长度或非有限方向均失败；flags=0 只做原 reach。remote/local exit、local enter、驾驶、session leave 和载具物理不变。

录像 whole-file/streaming 均接受旧 **7/8** 字段和新 **12** 字段；旧行补零 view，新行保存 buttons、flags 和三个 f32 的无符号十进制 bit pattern。新 record 总是写 12 字段，replay 直接消费记录的方向，不重新查询网络或按当前几何重算。旧五事件 fixture 保持原样。

Task 3 `a12e50d8` 使用真实 core_app server、正式 remote、TLS/AUTH-v2 和固定 Snowflake：legacy 精确为 enter1/exit1/enter1/exit1，view 组为 enter0/enter1/exit1/enter0；服务端 12 字段 record 的离线 replay 与网络 enter/exit 完整行逐字一致。`d4d4021f` 以 Python supervisor 取代外部 fractional sleep，加入进程组清理、Linux PDEATHSIG 和 120/150/180 秒分层超时。内层超时、STOP 状态外层 SIGKILL、真实 CTest 一秒硬超时均实际注入并确认 server/guardian/supervisor 无残留；非 Linux 的 PDEATHSIG 兜底与 `select` 计时粒度未实测，不作全 POSIX 保证。

两处 fixture 证据修正均不放宽事件期望：离线 tick 60 的 +X 在实际几何下 dot 约 **-0.332**，改为 +Z 后约 **0.913**；正式 remote 首次鼠标改为 **0.1**，保留后续转向及 enter/exit 期望。完整 CInteractor、多候选、世界 AABB/AABB fallback、物理 LOS、BRCF 视角约束和共享 live World 不在本项；原“交互与视线”开放行保留。

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-27）：远端载具视线段/AABB fallback

Task 1 `576f0ed7` 交付两个纯几何接口。`vehicle_chassis_world_aabb` 使用 chassis 的完整 position、half extent 和 orientation，将三个旋转局部轴投影到世界轴，得到旋转后的紧致世界 AABB；零四元数沿用 identity 约定，非法、负尺寸、溢出和非有限结果均失败并清零输出。`core_app_level_user_view_segment_aabb_allows` 使用眼位到 `eye + normalize(view_direction) * CORE_APP_VEHICLE_REACH` 的线段（生产为 3 m）和六轴 SAT。方向单位化在线段构造前完成；无除法约束仅指后续 SAT 计算。三个盒轴及三个 `t×ld` 叉积轴都以严格 `>` 判定分离，无 epsilon。面/边/角接触与盒内起点算相交；三轴同时精确 `min==max` 的点盒、反向 bounds、NaN/Inf、非法 reach/方向和非有限中间值均拒绝，平面或线形退化盒仍走 SAT。

真实生产 Task 2 `8f8a4270` 只接现有唯一 chassis 的 remote enter，顺序固定为 **reach → 中心 dot → box**。原 3 m 水平 reach 先短路；严格中心 `dot > 0.8` 成功立即允许，不再被 AABB 否决。只有 dot 失败且 applied intent 精确为 REQUIRED|VALID 时才计算世界 AABB 并测试线段；任一步失败都 fail-closed。legacy 已由原 dot helper 放行，REQUIRED/no-VALID 和缺 applied intent 不进入 fallback。local enter、所有 exit、驾驶、session leave、车辆物理和原 12 字段 record/replay 均不变。

录像 fixture 只把 tick60–69 的方向改为 bits **3210656048 1050693244 1052966569**；相同 eye/chassis 下目标在盒内但非中心，目标距离 **1.837998**，中心 dot **0.710799**，所以旧 dot helper 为 false 而新 segment helper 为 true。原 tick1=0、enter60=1、exit70=1、enter80=0、enter90=1、100 条数据记录及 101 quit 全部不变，legacy 五事件也不变。

本项不交付完整 Interactor、多候选排序、物理遮挡 LOS、OBB/render bounds、BRCF 视角约束或共享 live World；原“交互与视线”开放行保留。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-27）：255关节容量的core_app构建边界

最终生产 `467bfb17be81e99a4769299a40ed370d1966a1aa` 把 `SKELETON_MAX_JOINTS` 统一扩为 **255u**，最高有效索引 **254**。旧0–63逐关节选择缺口此前已由0–127 API关闭；本项扩的是Skeleton/Blend/LOD/资产/GPU容量，旧函数签名、8层、64 channels、64位 `bone_mask`、64字节顶点、wire及Snowflake不变。公开定长struct布局变化，core_app及所有树内/外部旧二进制调用方必须**整体重编译**，不声称ABI兼容。

BANM/BSCN分别接受255/254并拒绝256/255；glTF保留源Scene、告警、Skeleton截断255和顶点索引clamp254策略。`370a8600` 明确断言256源关节的 `scene.joint_count=256` 与第256个源parent为 `UINT32_MAX`，避免加载器提前截断逃过测试。CPU侧65/128/254混合、254 parent/socket/IK及LOD255/256直接覆盖保持。

每GPU slot双姿态为 **32640 bytes**，previous byte offset **16320**、texel base **1020**。Task 3 `17bd6ff7` 的通用RHI测试在真实Intel/Mesa OpenGL以joint254非单位current、不同previous、`FORWARD_MRT+LOD_FADE` 验证current、previous/MRT和LOD fade；Vulkan、D3D12、Metal **NOT RUN**。该证据不宣称core_app正式关卡已经包含255关节资产。16 virtual layers、255以上关节、完整CryAnimation、多平台真实GPU、QNX、`#326` 和完整CryENGINE parity保持开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：16层CPU混合容量的core_app重编译边界

最终生产 `7f2f1c39c2330964c792a343cec915e4feb67429` 将 `ANIM_MAX_LAYERS` 从8扩为 **16**，有效层索引 **0–15**，并沿用255关节、有效索引 **0–254**。层16和关节255及更大索引被拒绝且状态不变；旧低层API、golden与64位掩码不变。上一节的“8层不变”是该255关节切片的交付时点历史。

`AnimBlendState` 公开定长布局现包含16个 `AnimationLayer`，core_app及所有树内/外部调用方必须整体重编译；没有新增动态分配、core_app CLI或资产配置。直接测试覆盖高层override顺序、additive、单槽crossfade、事件及locomotion层14/15；从层15启动locomotion需要层16，因而原子失败。该容量交付不表示正式core_app关卡已经使用16层或包含新动画资产。

恢复五项独立生产变异后，animation/locomotion两项CTest **2/2 PASS**，加入 `test_public_api_cpp20` 与 `test_core_app_lifecycle_locomotion` 的focused **4/4 PASS**；直接animation **56/56**、locomotion **8/8**。每层FIFO、多动画队列、额外Cry权重、完整virtual-layer调度、动态参考差分和完整CryAnimation/CryENGINE parity仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：整层关节遮罩的core_app兼容边界

最终生产 `b89a83e5ef2ac826dcdfc9f9e6f8bf77b05fc333` 新增 `bool anim_layer_set_all_joints_enabled(AnimBlendState *state, u32 layer, u8 value)`，复用16层各自的既有 `joint_enabled[255]`。非NULL状态的层 **0–15** 调用（含空骨架）均返回 `true`；0/1/2/3经低位归一化为0/1/0/1，只写当前 `bone_count` 个关节（容量索引 **0–254**），空骨架和较小状态的未用容量尾部不变。NULL或层16及更大索引原子失败并返回 `false`。

本切片不改变 `AnimationLayer`/`AnimBlendState` 的公开struct布局，也不新增core_app CLI、资产配置或动态分配。旧mask与整层位逻辑与，其他层隔离；真实求值验证层15禁用后关节0/63/64/254均为0，启用后为4/6/8/10，旧mask仅选bit 0时为4/0/8/10，层14关节1始终为12。六项安全变异均RED并精确恢复，随后包含core_app生命周期与公共C++20的focused **4/4 PASS**、直接animation **58/58**。

该CPU动画API交付不表示正式core_app关卡新增资产或改用整层遮罩。每层FIFO、多动画队列、额外Cry权重、完整virtual-layer调度、动态参考差分和完整CryAnimation/CryENGINE parity仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：单位区间additive weight的core_app重编译边界

最终生产 `755268d38ac79bea4b4ea2bd71cd4f300c4839bf` 在每个 `AnimationLayer` 的既有 `weight` 后增加 `f32 additive_weight`，并新增 `anim_layer_set_additive_weight`。有效层 **0–15** 仅接受有限 **[0,1]**；NULL、非法层、负数、大于1、NaN和±Inf返回 `false` 且完整状态不变，有效调用只修改目标层的该字段。

层0初始化为 **0** 且求值不乘，层1–15初始化为 **1** 并在现有clamp后的layer weight上乘算，override和additive均覆盖。手算姿态为 **4.5/5**，crossfade为 **1.5/2**；play、stop和crossfade保持0.25。公开 `AnimationLayer`/`AnimBlendState` 布局变化要求core_app及所有树内/外部调用方整体重编译；`test_public_api_cpp20` 和 `core_app` 均重新构建，旧golden不变。本切片没有新增core_app CLI、资产配置或动态分配，也不表示正式关卡已使用该乘子。

Task 2七类变异（第4类双向）均RED并精确恢复，恢复后包含core_app locomotion生命周期的focused **4/4 PASS**、直接animation **61/61**。**原始越界/NaN/±Inf数值parity、每层FIFO/多动画队列、完整五因子权重链（含全局multilayer、动态blending和transition）、动态参考差分和完整CryAnimation/CryENGINE parity**仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：二值multilayer门控的core_app重编译边界

最终生产 `d26b0bd0afc668cc51838cf957cd37d9f68bda46` 在 `AnimationLayer.additive_weight` 后增加 `bool disable_multilayer`，并新增 `anim_layer_set_multilayer_disabled`。全部层默认false；有效层 **0–15** 只写目标层，NULL或非法层返回false且完整状态不变。只有层0 flag屏蔽层1–15，层0基础层和其他层自身flag均不改变其权重。

真实override/additive姿态在允许、禁用、恢复时为 **5/4/5** 与 **6/4/6**，门控位于additive-weight乘法之后，并与mask和crossfade组合。play重置目标flag，stop/crossfade保持；crossfade中点/完成后基础姿态为 **6/8**。公开struct布局变化要求core_app及全部树内/外部调用方整体重编译；`test_public_api_cpp20` 和 `core_app` 均已重新构建。本切片没有新增core_app CLI、资产配置、动态分配或正式关卡接线。

Task 2八类变异（第4类双向）均RED并精确恢复，恢复后包含core_app locomotion生命周期的focused **4/4 PASS**、直接animation **64/64**，默认行为和两个旧golden不变。**多基础动画分数汇总、from/to独立flags、任意浮点multilayer setter、动态blending、transition/FIFO与多动画队列、动态参考差分和完整CryAnimation/CryENGINE parity**仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：线性layer blend包络的core_app重编译边界

最终生产 `22fb25004f305dd0b4896a2621d5633b3bb0a5e2` 在 `AnimationLayer.disable_multilayer` 后增加 `f32 layer_blend` 和 `f32 layer_blend_time`，公开 `anim_layer_fade_in`/`anim_layer_fade_out`。有效层为 **1–15**，duration必须有限且非负；NULL、基础层、层16/17/`UINT32_MAX`、负数、NaN和±Inf返回false且完整状态不变。公开 `AnimationLayer`/`AnimBlendState` 布局变化要求core_app及所有树内/外部调用方整体重编译；`test_public_api_cpp20` 和 `core_app` 均已重新构建，本切片没有新增core_app CLI、资产配置或动态分配。

非基础层按 `max(duration,0.00001)` 计算线性 `±dt/time` 并clamp **[0,1]**，最终权重在layer/additive weight后乘layer blend，再经multilayer门控，override/additive共用。fade-out到零当帧继续采样，后续帧time冻结；零duration在dt=0不变、正dt到端点。手算覆盖 **4/5/6/8**、fade-out **7/6**、中途恢复 **0.75/7**、clip-crossfade组合 **9.25→4** 和零duration additive **6→4**。

旧play/stop设即时blend 1/0与time=0，fresh crossfade只在blend≤0时设1/0，locomotion按active同步1/0并清time；旧调用方和正式关卡无需增加字段初始化，旧golden不变。Task 2九类变异（第7类双向、第8类play/fresh-crossfade/locomotion分别）均RED并精确恢复，恢复后focused **4/4 PASS**、animation **68/68**、locomotion **8/8**。**基础层fade、负duration、per-animation transition、多动画FIFO/到零队列移除、动态参考差分和完整CryAnimation/CryENGINE parity**仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：两项顺序动画队列的core_app重编译边界

最终生产 `4db9474d6242617b9db76bea57bd7e3c7329f10d` 在每个 `AnimationLayer` 尾部增加 `queued_clip_index`、`queued_speed`、`queued_looping`、`has_queued_clip`，公开 `anim_layer_queue_clip` 和 `anim_layer_queue_count`。公开 `AnimationLayer`/`AnimBlendState` 布局变化要求core_app及所有树内/外部调用方整体重编译；`test_public_api_cpp20` 和 `core_app` 均已重新构建。本切片没有新增core_app CLI、资产配置、动态分配或正式关卡队列接线。

count按当前项 `active || weight>0` 加一个待播项报告0/1/2；首次入队启动、第二次等待、第三次原子失败。非循环旧结尾和fade-out到零在旧采样/事件及全局fade-done之后推进，新项time=0且下次求值可见；looping保持，无待播项fade-out到零移除。play/stop清队列，fade-in/fade-out/crossfade保留，locomotion清除层对队列，旧golden不变。

Task 2九类变异均RED并精确恢复，恢复后focused **4/4 PASS**、animation **72/72**、locomotion **9/9**。**八项活动队列容量、同时活动多动画、delay/repeat/start-after flags、独立per-animation transition、deferred queue、动态参考差分和完整CryAnimation/CryENGINE parity**仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：动态FIFO的core_app所有权与重编译边界

生产 `415341cc9ca84ffffb5f6c84b8affb1e540e5d8c` 将第三项及以后的顺序待播clip存入 `AnimationLayer` 拥有的动态尾队列，前两项保持无分配。`AnimBlendState` 因而成为拥有资源的对象：调用方必须整体重编译，使用既有init/destroy生命周期，不得浅拷贝后分别destroy。`test_public_api_cpp20`、`core_app` 和core_app locomotion focused均已重新构建并通过。

本切片没有新增core_app CLI、资产配置或正式关卡动画队列接线，也没有修改网络/Snowflake。动态存储只扩展库内FIFO容量；每次求值仍是单当前项顺序推进，八项活动执行窗口和transition权重未交付。最终focused **4/4 PASS**、animation **82/82**、locomotion **9/9**，OOM、容量复用和destroy由直接测试及ASan/LSan覆盖。

**八项活动执行窗口、同时活动多动画、复杂flags、独立transition、deferred queue、动态参考差分和完整CryAnimation/CryENGINE parity**仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：FIFO性能告警的core_app边界

`9bf9ffd8fe103489ab3098eff21495544b0d6a12` 只在动画FIFO成功超过16项后增加WARN诊断，不改变core_app CLI、资产、正式关卡接线、网络或队列所有权。`core_app`、公开C++20 API和core_app locomotion已整体重编译并通过；最终focused **4/4 PASS**、animation **83/83**、locomotion **9/9**。

第16项静默，17项起每次成功追加一条WARN；失败入队不告警，129项无ERROR/FATAL或新容量限制。Break不持有Cry模型路径，资源路径前缀不在本项交付内。八项活动执行窗口、复杂flags、独立transition、deferred queue和完整parity仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：两项活动transition的core_app重编译边界

`ea62175676b1b1fac10ce0459203a0fc0c1d6fcb` 扩展公开 `AnimationLayer`/`AnimBlendState` 布局，新增两项活动override transition及查询API。core_app、公开C++20 API和core_app locomotion均已整体重编译并通过；最终focused **4/4 PASS**、animation **88/88**、locomotion **10/10**。动态FIFO所有权不变，没有新增core_app CLI、资产、正式关卡或网络接线。

新路径只覆盖库内两项override活动，完整八项活动窗口、additive、复杂flags和deferred queue未交付；fade/crossfade冲突在首切片显式拒绝，不宣称Cry完整组合行为。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：三项活动transition的core_app重编译边界

`80f903124745ba5b162281a0889f5ff8ef288987` 扩展公开 `AnimQueuedClip` 和相关状态布局，交付最多三项override活动；动态FIFO所有权不变。core_app、公开C++20 API和core_app locomotion已整体重编译并通过，最终focused **4/4 PASS**、animation **95/95**、locomotion **10/10**。

本项没有新增core_app CLI、资产、正式关卡或网络接线。完整八项窗口、additive、复杂flags、fade/crossfade完整组合和deferred queue未交付。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-29）：四项活动transition的core_app重编译边界

`6a201d32ee987be17bd087ed7b0679b1f521dfa4` 复用既有 `AnimQueuedClip` 和公开布局，以tail 1交付最多四项override活动；动态FIFO所有权不变。第四项容量复用/强制OOM、raw/shaping/归一化、14.75和12.4、独立TRS/event、逐帧单项出队、第四项左移元数据、缺失clip seed及zero-weight/no-pose均由库内直接测试覆盖。core_app、公开C++20 API和core_app locomotion已整体重编译并通过，最终focused **4/4 PASS**、animation **103/103**、locomotion **10/10**。

本项没有新增core_app CLI、资产、正式关卡、网络或Snowflake接线。完整八项窗口中的**五到八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**未交付或NOT RUN。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。
## 补充（2026-12-29）：Aspect 换级 CSNP 顺序与 slot 水位

`core_app_net_transport.c` 为每个连接槽增加 `aspect_csnp_level`。CSNP 只有在编码成功且该 slot 发送 OK 后才推进此值；encode/OVERLOAD/CLOSED 都保留最后成功 level。已有当前 level CSNP 的普通 sync 继续在 outbox 前执行，保持首次 baseline 与同 level dirty 的旧顺序；只有旧 `aspect_synced_level` 非零且落后的 slot，在当前 level CSNP 成功后才走 outbox 后的换级 sync。由此新 level CSNP 严格先于 full BRA，失败 slot 不抢跑，成功恢复只增加一次 `level_baselines`，随后同值 tick 不产生 DIRTY。

`net_slot_move` 除既有首包标志、scope 和 AOI 外，同步迁移 `aspect_synced_level` 与 `aspect_csnp_level` 并清源；close/release/destroy/add 都清理新水位。新增真实 reclaim 回归使用既有 keyring/TLS 身份路径：A 的原槽由未认证 blocker 暂占，A 在临时槽完成初始 baseline；释放 blocker 后同一 tick 换到更高 level 且值不变，实际 `net_slot_move` 后发出恰好两个对象的 full，源槽水位为零。另一身份随后复用源槽只走自己的初始 baseline，不增加换级请求计数。

四项新增回归在旧实现得到 **195 PASS + 4 FAIL / 199**，最终直接 **199/199 PASS**。聚焦 CTest **4/4 PASS**：`test_core_app_net_transport`、`test_core_app_remote_aspect`、`test_core_app_network_aspect`、`test_core_app_network_remote_aspect_level`；transport 后续重复 3 次均通过，指定生产换级回路实际记录 `level_baselines=1`。没有新增 wire、CLI、共享 World 或自动跨 Store handoff；本次未运行全量构建/CTest，不改写历史证据或状态总账。

## 补充（2026-12-29）：权威客户端视角发送与快照新鲜度

`remote_send_view` 不再依赖 `remote_own_slot`，也不再要求本地量化 yaw/pitch 与 presentation 中的值不同。每次 `remote_drain_world` 成功提交并呈现一个实际新应用的服务端 World 包后，该路径最多调用一次发送：clone presentation，遍历固定 prediction handles `{3+i,1}`，只对实际同时存在组件 19/20 的槽写入当前量化值，然后沿用原有 BRWD full、`view_delta_id`、stream epoch、64 字节分片和 envelope 发送。初始 0/0、换代同值与重连同值不会再被本地 equality gate 吞掉。

这不是客户端自选槽位。客户端 full 中所有候选槽都带当前视角，服务端现有 authority merge 仍只给当前连接拥有的一槽授权；共享 PSK 导致重复 key-id、匿名 slot 缺组件 10 或身份目录迁移 slot 时都不需要客户端猜槽。通用 `world_merge`、welcome、schema、组件权限和 pitch 门不变。`remote_prediction_project` 与 `core_app_remote_prediction_world` 仍独立要求唯一 `remote_own_slot`，缺失/重复身份时仍回退权威 presentation；本次没有解除本地 prediction 的这一限制。

服务端每连接 World drain 前后比较 `stats.applied_packets`，仅实际增加时执行 client-view merge/publish；`drained` 数量不作为 applied 证据。原 `written!=0` 成功路径不变，完整 unchanged 路径另要求 `entities==1、skipped==0、written==0、unchanged+kept==2`。无新包、malformed、rejected 或旧 diagnostic 不推进快照；close、session 重连和 rebaseline 仍先失效，必须由新代 fresh merge 恢复。缺 19/20、非法 pitch、越权写和 record/replay 拒绝保持原样。

unchanged 也会发送意味着每个呈现的 World 包都承担 clone/full 编码、分片、带宽及服务端 merge/trace 成本，这是有意的合同而非 merge 节流。`view_sent` 只记全部分片成功经过发送入口的 full 数，既不是服务端已合并计数，也不是 merge ACK；BRWC ACK 仍只确认 World Session 包。测试分为发送边界 self-test、真实 BRWD full 的 transport direct，以及真实 core_app server/正式 remote 生产回路；双正式 remote 共享 PSK 的双向值由 `test_core_app_network_remote_client_view_shared_psk` 覆盖，匿名缺组件 10 的发送编码与 direct 合并覆盖不冒充匿名正式 remote 生产验收。

## 补充（2026-12-30）：五项活动transition的core_app重编译边界

`00f440e5fd30f47377603a171075bafdc5d07a76` 复用既有 `AnimQueuedClip` 和公开布局，以tail 2交付最多五项override活动；动态FIFO所有权不变，`86d0ee8d4ac3cb6ca9daf8bacc4b86ba85565861` 修正完成帧第五项time推进。第五项容量复用/强制OOM深尾快照、raw/shaping/归一化、67196/3553和16.4、独立TRS/event、逐帧单项出队、第四/第五项左移元数据、所有缺失clip seed及zero-weight/no-pose均由库内直接测试覆盖。core_app、公开C++20 API和core_app locomotion已整体重编译并通过，最终focused **5/5 PASS**、animation **117/117**、locomotion **10/10**、AIM **5/5**。

本项没有新增core_app CLI、资产、正式关卡、网络或Snowflake接线。完整八项窗口中的**六到八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**未交付或NOT RUN；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：六项活动transition的core_app重编译边界

`66825c6912fde0d64b7c8bcbb060e0808c7ad1ad` 复用既有 `AnimQueuedClip` 和公开布局，以tail 3交付最多六项override活动；动态FIFO所有权不变。第六项容量复用/强制OOM三项深尾heap快照、六项raw/shaping/归一化、19547474/851309和20.4、独立TRS/event、逐帧单项出队、第四至第六项左移元数据、所有缺失clip seed及zero-weight/no-pose均由库内直接测试覆盖。完成帧覆盖24、scale 3和180°Z。core_app、公开C++20 API和core_app locomotion已整体重编译并通过，最终focused **5/5 PASS**、animation **124/124**、locomotion **10/10**、AIM **5/5**。

本项没有新增core_app CLI、资产、正式关卡、网络或Snowflake接线。完整八项窗口中的**七到八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**未交付或NOT RUN；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：七项活动transition的core_app重编译边界

`294b59f2d273fcef0fcf030e343a373813147d9c` 复用既有 `AnimQueuedClip` 和公开布局，以tail 4交付最多七项override活动；动态FIFO所有权不变。第七项容量4到8必要增长与旧尾字节保留、强制OOM四项真实深尾heap快照、七项raw/shaping/归一化、18218740720/675361351和24.4、独立TRS/event、逐帧单项出队、第四至第七项左移元数据、所有缺失clip seed及zero-weight/no-pose均由库内直接测试覆盖。完成帧覆盖28、scale 3和180°Z，普通FIFO七项active_count=1。core_app、公开C++20 API和core_app locomotion已整体重编译并通过，最终focused **5/5 PASS**、animation **131/131**、locomotion **10/10**、AIM **5/5**。

本项没有新增core_app CLI、资产、正式关卡、网络或Snowflake接线。完整八项窗口中的**第八项、additive活动、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**未交付或NOT RUN；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-30）：八项活动transition的core_app重编译边界

`5e7ce59f177340171ff2d77706413ada9929f66b` 复用既有 `AnimQueuedClip` 和公开布局，以tail 5交付最多八项override活动；动态FIFO所有权不变。`bbea92c28b075986d1f7fb2b52230940061534f6` 仅将八项raw/shaping中间精度改为double，二至七项不变。第八项capacity 8直接复用及故障注入、强制capacity 5 OOM五项真实深尾heap快照、八项raw/shaping/归一化、8435512012728/272283820907和28.4、独立TRS/event、逐帧单项出队、第四至第八项左移元数据、所有缺失clip seed及zero-weight/no-pose均由库内直接测试覆盖。`.25^7` shaped>0且raw0精确为0仍出队；完成帧覆盖32、scale 3和180°Z，普通FIFO八项active_count=1。core_app、公开C++20 API和core_app locomotion已整体重编译并通过，最终focused **5/5 PASS**、animation **138/138**、locomotion **10/10**、AIM **5/5**。

本项没有新增core_app CLI、资产、正式关卡、网络或Snowflake接线。**additive活动、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**未交付或NOT RUN；动态参考差分和真实GPU未验收，QNX暂停且不读取凭据，Snowflake pin保持 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。八项活动窗口不等于完整CryAnimation/CryENGINE parity。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：两项活动additive transition的core_app兼容边界

`94079efc97348dfcb3f60cf24cbf227f2c329391` 复用既有公开结构和 `anim_layer_queue_transition`，交付库内最多两项additive活动，第三项原子拒绝。两项独立time/event/TRS并使用additive-neutral seed，缺失当前或第二项clip仍求值；手算覆盖 **7/2.5/7.5/6.25/6.75/6.5**、scale **2.25**、nlerp、逐帧单项提升、zero-weight/no-pose和零duration/反向dt。旧override、动态FIFO所有权和公开API兼容语义不变。

core_app、公开C++20 API和core_app locomotion focused均通过，最终focused **5/5 PASS**、animation **145/145**、locomotion **10/10**、AIM **5/5**。Task 2十二类有效变异均目标RED并恢复，生产与Task 1正式测试diff为0。本项没有新增core_app CLI、资产、正式关卡、网络或Snowflake接线；**三至八项additive、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**未交付或NOT RUN。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据，Snowflake pin保持 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-30）：三项活动additive transition的core_app兼容边界

`72fa4f869df48b1df9f4805d00f2e6b532448eb5` 复用既有公开结构和 `anim_layer_queue_transition`，以空tail例外交付最多三项ADDITIVE活动，第四项原子拒绝，OVERRIDE-only守卫不变。三项独立time/event/TRS并使用additive-neutral seed；手算覆盖 **1/7、1/7、5/7**、**477/56、25/7**、最终 **73/8、4**，缺失场景 **44/7、15/7**，**465/56、24/7**，**473/56、25/7**，层权重 **813/112、39/14** 及独立nlerp分量。逐帧 **3→2→1**、首次扩容OOM深尾快照、zero-weight/no-pose、loop/reverse-wrap和零duration/反向dt均由库内直接测试覆盖，旧两项ADDITIVE、OVERRIDE、动态FIFO所有权和公开API兼容语义不变。

core_app、公开C++20 API和core_app locomotion focused均通过，最终focused **5/5 PASS**、animation **152/152**、locomotion **10/10**、AIM **5/5**。Task 2十三类所需RED目标均逐项取得，天然不敏感项与未触及字段单列PASS不变量并恢复，生产与Task 1正式测试diff为0。本项没有新增core_app CLI、资产、正式关卡、网络或Snowflake接线；**四至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**未交付或NOT RUN。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据，Snowflake pin保持 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。



## 补充（2026-12-30）：四项活动additive transition的core_app兼容边界

`e4980f11e4789e464bf42345aa683aa6c7c3736f` 复用既有公开结构和 `anim_layer_queue_transition`，以tail 1交付最多四项ADDITIVE活动，第五项ADDITIVE原子拒绝且完整state与两项深尾字节不变，OVERRIDE第五项仍接受。正常第四项复用capacity 4且不realloc；强制第四项扩容OOM保持完整state、pointer/capacity/count和旧尾字节，重试成功。四项独立time/event/TRS并使用additive-neutral seed；weights **1/32、1/32、5/32、25/32**，输出 **2677/256、75/16**，逐帧 **4→3→2→1** 后为 **11、5**。

四类缺失场景依次为第四项 **1677/256、75/32**、第三项 **319/32、35/8**、第二项 **2665/256、149/32**、当前项 **2673/256、75/16**，第四项time均为 `.03125`。层权重组合 **4213/512、107/32**，bone1保持 **6/2/90°Z**，公开nlerp首帧z/w **0.1394800533/0.9902248809**、最终 **0.0970662752/0.9952779201**。逐帧单项提升保留第四项全部metadata，zero-weight/no-pose、loop/reverse-wrap、零duration/反向dt均由库内直接测试覆盖；旧两项/三项ADDITIVE、OVERRIDE、动态FIFO所有权和公开API兼容语义不变。

core_app、公开C++20 API和core_app locomotion focused均通过，最终focused **5/5 PASS**、animation **159/159**、locomotion **10/10**、AIM **5/5**，注册 **704**。Task 2十三类27个有效变异轮均目标RED并恢复，两个弱变异PASS及两个排除探针单列，生产与Task 1正式测试diff为0。本项没有新增core_app CLI、资产、正式关卡、网络或Snowflake接线；**五至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**未交付或NOT RUN。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据，Snowflake pin保持 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-30）：五项活动additive transition的core_app兼容边界

`dc8c3f056e3bf2fabf75b98a61b3ec334b27d86c` 复用既有公开结构和 `anim_layer_queue_transition`，以tail 2交付最多五项ADDITIVE活动，第六项ADDITIVE在分配前原子拒绝且完整state与三项深尾字节不变，OVERRIDE第六项仍接受。正常第五项复用capacity 4且不realloc；强制第五项扩容OOM保持完整state、pointer/capacity/count和两项深尾字节，重试成功。五项独立time/event/TRS并使用additive-neutral seed；weights **25/3553、25/3553、113/3553、565/3553、2825/3553**，输出 **43968/3553、20352/3553**，逐帧 **5→4→3→2→1** 后为 **103/8、6**。

五类缺失场景依次为第五项 **196369/28424、9052/3553**、第四项 **41143/3553、18657/3553**、第三项 **348919/28424、20126/3553**、第二项 **87861/7106、20327/3553**、当前项 **87911/7106、20352/3553**，第五项time均为 `.015625`。层权重组合 **32643/3553、13729/3553**，bone1保持 **6/2/90°Z**，公开nlerp首帧z/w **0.2420905894/0.9702536506**、最终 **0.2634702856/0.9646675120**。逐帧单项提升保留第五项全部metadata，zero-weight/no-pose、loop/reverse-wrap、零duration/反向dt均由库内直接测试覆盖；旧两项至四项ADDITIVE、OVERRIDE、动态FIFO所有权和公开API兼容语义不变。

core_app、公开C++20 API和core_app locomotion focused均通过，最终focused **5/5 PASS**、animation **166/166**、locomotion **10/10**、AIM **5/5**，注册 **704**。Task 2十三类19个有效变异轮均目标RED并恢复，PASS不变量与有效RED分组记录；类6的 **5→4→3→2** 中间active_count/current clip均为RED，终端 `step5.active_count` 和 `step5.current_clip` 的1/clip 5收敛为PASS不变量；普通第六项acceptor的旧三项深尾PASS，独立提交覆盖旧tail子变异取得深尾RED；一个崩溃的count-precommit版本保留并排除，替换轮覆盖count/retry且正常结束。生产与Task 1正式测试diff为0，日志在 `build-animation-five-active-additive/task2-mutations/`。本项没有新增core_app CLI、资产、正式关卡、网络或Snowflake接线；**六至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**未交付或NOT RUN。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据，Snowflake pin保持 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：六项活动additive transition的core_app兼容边界

`e2516b3fc3c17d77f0d599a3de5cef66dd9b4357` 复用既有公开结构和 `anim_layer_queue_transition`，以tail 3交付最多六项ADDITIVE活动，第七项ADDITIVE在分配前原子拒绝且完整state与四份深尾字节不变，OVERRIDE第七项仍接受。正常第六项复用capacity 4且不realloc；强制第六项扩容OOM保持完整state、pointer/capacity/count和三份深尾字节，重试成功。六项独立time/event/TRS并使用additive-neutral seed；weights **2825/1702618、2825/1702618、12025/1702618、54353/1702618、271765/1702618、1358825/1702618**，输出 **97155217/6810472、11476355/1702618**，逐帧 **6→5→4→3→2→1** 后为 **59/4、7**。

六类缺失场景依次为第六项 **24798171/3405236、2341115/851309**、第五项 **179363359/13620944、611135/100154**、第四项 **96068157/6810472、332744/50077**、第三项 **194009809/13620944、673665/100154**、第二项 **97138267/6810472、5736765/851309**、当前项 **97149567/6810472、11476355/1702618**，第六项time均为 `.0078125`。层权重组合 **138018049/13620944、14881591/3405236**，bone1保持 **6/2/90°Z**，公开nlerp首帧z/w **0.1526471599/0.9882807519**、最终 **0.1282635287/0.9917401208**。逐帧单项提升保留第六项全部metadata，zero-weight/no-pose、loop/reverse-wrap、零duration/反向dt均由库内直接测试覆盖；旧两至五项ADDITIVE、OVERRIDE、动态FIFO所有权和公开API兼容语义不变。

core_app、公开C++20 API和core_app locomotion focused均通过，最终focused **5/5 PASS**、animation **173/173**、locomotion **10/10**、AIM **5/5**，注册 **704**。Task 2十三类22个有效变异轮均目标RED并恢复，PASS不变量与有效RED分组记录；类6的 **6→5→4→3→2** 中间active_count/current clip均为RED，最终active_count 1/current clip 6收敛为PASS不变量；正确第七项拒绝的旧四份深尾与未移动pointer为PASS，独立覆盖旧tail子变异取得深尾RED；一个后续SEGFAULT的retry-corruption保留并排除，限定第六项ADDITIVE OOM路径的替换轮完整结束。生产与Task 1正式测试diff为0，日志在 `build-animation-six-active-additive/task2-mutations/`，显式manifest验证器实测 **13 classes + 22 rounds + 13 exclusions + 0 findings**。本项没有新增core_app CLI、资产、正式关卡、网络或Snowflake接线；**七至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**未交付或NOT RUN。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据，Snowflake pin保持 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：七项活动additive transition的core_app兼容边界

`ea2c5654ef701f2a18618286c3d2fd9233b5952b` 复用既有公开结构和 `anim_layer_queue_transition`，以tail 4交付最多七项ADDITIVE活动，第八项ADDITIVE在分配前原子拒绝且完整state与五份深尾字节不变，OVERRIDE第八项仍接受。自然第七项从4/4单次扩容4→8且realloc为1，旧四项字节保留；强制第七项扩容OOM保持完整state、pointer/capacity/count和四份深尾字节，重试成功。七项独立time/event/TRS并使用additive-neutral seed；weights **271765/675361351、271765/675361351、1121525/675361351、4773925/675361351、21578141/675361351、107890705/675361351、539453525/675361351**，输出 **87233384943/5402890808、5230046531/675361351**，逐帧 **7→6→5→4→3→2→1** 后为 **133/8、8**。

七类缺失场景依次为第七项 **20689917659/2701445404、1993325381/675361351**、第六项 **79681035593/5402890808、4690593006/675361351**、第五项 **21511646797/1350722702、5143733967/675361351**、第四项 **87042427943/5402890808、5215724756/675361351**、第三项 **43602673409/2701445404、5227803481/675361351**、第二项 **87230123763/5402890808、5229774766/675361351**、当前项 **87232297883/5402890808、5230046531/675361351**，第七项time均为 `.00390625`。层权重组合 **119650729791/10805781616、6580769233/1350722702**，bone1保持 **6/2/90°Z**，公开nlerp首帧z/w **0.0830484342/0.9965455120**、最终 **0.0651221584/0.9978772993**。逐帧单项提升保留第七项全部metadata，zero-weight/no-pose、loop/reverse-wrap、零duration/反向dt均由库内直接测试覆盖；旧两至六项ADDITIVE、OVERRIDE、动态FIFO所有权和公开API兼容语义不变。

core_app、公开C++20 API和core_app locomotion focused均通过，最终focused **5/5 PASS**、animation **180/180**、locomotion **10/10**、AIM **5/5**，注册 **704**。Task 2十三类23个有效变异轮均目标RED并恢复，显式manifest验证 **13 classes + 23 rounds + 1 exclusion + 8 PASS invariant groups + 0 findings**，24项负向自测通过；class 2同一state-local-seed变异在缺失第七项时另取得neutral position **20689917659/2701445404**、scale **1993325381/675361351** RED；主场景全通道bone0 TRS、首末公开旋转及缺失场景time/event均为PASS不变量。类6的 **7→6→5→4→3→2** 中间active_count/current clip均为RED，最终active_count 1/current clip 7为PASS。class 10普通acceptor的旧五份深尾与未移动pointer为PASS，独立覆盖旧tail子变异另取得五份深尾RED；class 11未触及字段及OVERRIDE清零单列PASS，position-only弱变异单独排除，有效transition-drop取得position/scale/time RED。生产与Task 1正式测试diff为0，日志在 `build-animation-seven-active-additive/task2-mutations/`。本项没有新增core_app CLI、资产、正式关卡、网络或Snowflake接线；**八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**未交付或NOT RUN。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据，Snowflake pin保持 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：八项活动additive transition的core_app兼容边界

`824ef510390e8111fb91e142adb6ef1acae761e6` 复用既有公开结构和 `anim_layer_queue_transition`，以tail 5交付最多八项ADDITIVE活动，第九项ADDITIVE在分配前原子拒绝且完整state与六份深尾字节不变，第九项OVERRIDE仍拒绝。正常第八项复用capacity 8且不realloc；强制capacity 5的第八项OOM保持完整state、pointer/capacity/count和五份深尾字节，重试成功并增长到capacity 10。公开布局和动态FIFO所有权不变，旧两至七项ADDITIVE、二至八项OVERRIDE及普通FIFO保持兼容。

八项独立time/event/TRS并使用additive-neutral seed；weights **107890705/1089135283628、107890705/1089135283628、438356945/1089135283628、1809019825/1089135283628、7700341025/1089135283628、34805541433/1089135283628、174027707165/1089135283628、870138535825/1089135283628**，输出 **157029654930259/8713082269024、2381161824089/272283820907**，公开nlerp首帧z/w **0.0430188721/0.9990742598**，逐帧 **8→7→6→5→4→3→2→1** 后为 **37/2、9** 与 **0.0326840182/0.9994657348**。bone1保持 **6/2/90°Z**。第八/第七/第六/第五/第四/第三/第二/当前项缺失分别为 **70015801347759/8713082269024、3433677545581/1089135283628**，**71118649910617/4356541134512、605748646669/77795377402**，**154593267029949/8713082269024、9350619589191/1089135283628**，**39151534043471/2178270567256、339065926152/38897688701**，**22422470591037/1244726038432、9519220236881/1089135283628**，**11215621143331/622363019216、680269327319/77795377402**，**157028360241799/8713082269024、9524539405651/1089135283628**，**157029223367439/8713082269024、2381161824089/272283820907**，第八项time均为 `.001953125`。层权重组合 **209308148544403/17426164538048、2925729465903/544567641814**，基层保持 **6/2**、identity及bone1旋转。逐帧单项提升保留第八项metadata；zero-weight/no-pose、loop/reverse-wrap和零duration/反向dt均由库内直接测试覆盖。

core_app、公开C++20 API和core_app locomotion focused均通过，最终focused **5/5 PASS**、animation **187/187**、locomotion **10/10**、AIM **5/5**，注册 **704**。Task 2十三类19个有效变异轮均目标RED并恢复，9个命名exclusions不计证据；显式manifest验证 **13 classes + 19 rounds + 9 exclusions + 0 findings**，34项自测（33项负向及1个有效fixture）通过。每轮探针加正式测试为188项且CTest exit 8，恢复控制188/188。class 6终态1/clip 8为PASS；class 8缺失neutral position为PASS而scale/time及主输出取得RED；class 10普通acceptor深尾为PASS，独立第九项提交覆盖取得六份深尾RED；class 11 count/retry及未触及字段分别记录。生产与Task 1正式测试diff为0，日志在 `build-animation-eight-active-additive/task2-mutations/`。

新anchor `fill_bind_pose(eighth_pos, eighth_rot, eighth_scl, bc);` 由上述Task 1生产提交首次引入，既有两至七项ADDITIVE anchor未改。合同-only RED唯一finding为缺 `824ef510` 第102行，计数 **101 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **102 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **102 rows + 0 findings**。本项没有新增core_app CLI、资产、正式关卡、网络或Snowflake接线，只有source-derived与unit/CTest证据；**复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity**未交付或NOT RUN。未运行完整704、sanitizer、fuzz、Task 3或远端门禁，QNX暂停且不读取凭据，Snowflake pin保持 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


八项活动additive实际恢复记录验证修正（2026-12-31，fix 1/5）：runner恢复后实测两文件SHA-256，分别写入status和独立 `restoration.json` 并保持一致；19个既有status已同步实测值。validator现在逐轮读取实际记录，校验精确顶层键、两个受保护文件hash键、baseline/status相等、`matches_baseline=true` 和当前文件hash相等，拒绝缺失、部分/额外键、错误轮名、错误hash、false与文件漂移。8个直接破坏实际记录而不改status的负向用例证明fail closed；自测 **33/33（32负向+1有效fixture）**，真实证据 **13 classes + 19 rounds + 9 exclusions + 0 findings**。core_app、生产与Task 1正式测试未改，focused/direct/registration及102行两半台账复验通过。


八项活动additive容量修复后证据再生成（2026-12-31）：原始19轮包未改写，历史完整保留在 `build-animation-eight-active-additive/task2-mutations-pre-capacity-fix/`；再生成前current-file验证为 **19 stale-hash findings**。新 `task2-mutations/` 基于 `9f17d121b2a97fc49f5d35f0aca690bd1ff2e606` 和 `g_clips[9]`，`engine/src/animation/animation.c` SHA-256为 `e6832339bf876eb8580a25ec6f174289f28924e2ea16e25be2406d28e8b8a751`，`engine/tests/test_animation.c` 为 `0f3ac306e1d4531e58795c5fb9d94df828dd9a18a05d07d8e47ce2c705b30530`。无 `--only` 过滤重跑19轮（55.02秒）均取得目标RED、CTest exit 8、PASS-control 188/188并精确恢复；当前validator输出 `validated_classes=13 validated_rounds=19 exclusions=9 findings=0`，34项自测（33项负向及1个有效fixture）全部OK。当前证据保留在 `build-animation-eight-active-additive/task2-mutations/`。


## 补充（2026-12-31）：repeat-last-key 的 core_app 重编译边界

最终生产 `c28becc788c7467df19921cf45e60386f2a32ac3` 在公开 `AnimationLayer` 尾部增加 `repeat_last_key` 与 `repeat_count`，提供逐层显式opt-in setter，默认false/0，非法输入原子拒绝。正向严格越过非循环正duration尾端保持最后key，反向严格越过首端保持第一key并锁存1；恰好端点不锁存，loop优先清count，零/负duration、缺失clip和零speed/dt不虚构完成。普通FIFO与活动transition旧尾端保持，fade-out和transition weight=0仍提升或移除；play/stop/提升/crossfade/locomotion清count且保留配置。core_app、`test_public_api_cpp20` 及所有树内和外部静态/二进制调用方必须整体重编译；本次focused构建已重建这两个本地消费目标，未新增core_app CLI、资产、正式关卡、网络或Snowflake接线。

七项新测试覆盖API、正反向/loop、生命周期、FIFO/fade、transition和精确端点。Task 3八类共18个有效变异轮均目标RED并精确恢复，覆盖FIFO两条路径、fade释放、transition两类完成、play/提升、三种crossfade、两层locomotion、setter/default和无效duration；临时非中断探针均已撤除。最终直接animation **195/195**、locomotion **10/10**、AIM **5/5**，focused **5/5 PASS**，四文件与Task 2 diff为0；每轮locomotion/AIM及四个非animation focused CTest均PASS。证据在 `build-animation-repeat-last-key/task3-mutations/`。合同-only RED唯一finding为缺第103行，输出 **102 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **103 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **103 rows + 0 findings**。

本项只有source-derived与unit/CTest证据，未运行完整CTest、sanitizer、fuzz、archive、Task 4或远端门禁。**repeat-last-key已交付；start-after仍开放**。自动flags、独立per-animation flags、deferred queue、动态Cry参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity未交付或NOT RUN；Snowflake pin保持 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：start-after 的 core_app 整体重编译边界

最终生产 `467d227be51e3ebbfdbcec4030fc1aa6e8dc9b27` 在公开 `AnimationLayer` 尾部增加 `queued_start_after` 并公开 `anim_layer_queue_start_after`。非空层内联后继pending期间计queue_count、不计active_count，后继time/priority/event冻结；前项loop或已有非零repeat_count时，下一次evaluate帧首激活。本帧刚形成count不提前激活，loop避免永久等待，激活后清count不退回；无repeat非循环前项到尾按既有FIFO提升新队首。普通FIFO、即时transition、重复start-after、fade/mode/crossfade与pending原子冲突，play/stop/locomotion清pending，旧无delay和活动tail不变。core_app、`test_public_api_cpp20`以及所有树内和外部静态/二进制调用方必须因公开定长布局变化整体重编译；本次最终focused构建包含这两个本地消费目标，未新增core_app CLI、资产、正式关卡、网络或Snowflake接线。

六项新测试覆盖API/计数、正反向repeat、loop、无repeat回退、ADDITIVE neutral-seed/shaping和清理。Task 2十类 **24** 个有效变异轮均目标RED并精确恢复，每轮build成功、animation exit 1、三项CTest exit 8，locomotion **10/10**与AIM **5/5**保持PASS；逐轮diff、直接/CTest原始输出和状态、PASS不变量及四文件SHA恢复在 `build-animation-start-after/task2-mutations/`。最终直接animation **201/201**、locomotion **10/10**、AIM **5/5**，focused **5/5 PASS**，四文件与Task 1一致。合同-only RED唯一finding为缺第104行，输出 **103 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **104 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **104 rows + 0 findings**。

本项只有source-derived与unit/CTest证据，未运行完整CTest、sanitizer、fuzz、archive、Task 3完整门禁、动态Cry参考差分或远端门禁。**内联start-after已交付；tail链start-after和通用逐动画flags仍开放**。start-at-keytime、idle/move flags、deferred queue、自动flags默认策略、真实GPU、多平台实体机、QNX、`#326` 和完整parity未交付或NOT RUN；`g_clips[9]`与Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`保持不变，QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：start-at-keytime 的 core_app 整体重编译边界

最终生产 `b2a5a79d97138a0aaab4e2186932bfadf9f75157` 在公开 `AnimationLayer` 尾部增加 `queued_start_at_keytime` 和 `queued_keytime`，提供 `anim_layer_queue_start_at_keytime`。pending后继计queue_count而不计active_count，time/priority/event冻结；帧首物化后继keytime seek，并按前项归一化位置进行严格近端比较。精确等于、大步进和反向不命中；激活后从keytime位置推进time/event/TRS。无repeat非循环前项到尾按既有FIFO提升并保留time3。普通FIFO、即时transition、start-after、重复keytime、fade/mode/crossfade与活动tail冲突均原子拒绝，play/stop/locomotion清理，ADDITIVE复用neutral-seed/shaping，旧start-after与无delay入口不变。

core_app、`test_public_api_cpp20`以及所有树内和外部静态/二进制调用方必须因公开定长布局变化整体重编译；本次最终focused构建已重建这两个本地消费目标。未新增core_app CLI、资产、正式关卡、网络或Snowflake接线，`g_clips[9]`保持不变。

六项新测试覆盖API/计数、严格端点/大步进/反向、后继seek与事件、loop/零speed、无repeat回退、ADDITIVE和清理。Task 2十类 **24** 个有效变异轮均目标RED并精确恢复，每轮build成功、animation exit 1、三项CTest exit 8，locomotion **10/10**与AIM **5/5**保持PASS；逐轮diff、直接/CTest原始输出和状态、PASS不变量及四文件SHA恢复在 `build-animation-start-at-keytime/task2-mutations/`。最终直接animation **207/207**、locomotion **10/10**、AIM **5/5**，focused **5/5 PASS**，四文件与Task 1一致。

合同-only RED唯一finding为缺第105行，输出 **104 delivered + 14 open + 32 kept + 9 documents + 1 finding**。其后误选不存在的 `&&` anchor形式，两半各出现一次literal-not-found finding；根因是文档anchor选择错误，并非生产行为缺失。现统一采用实际稳定条件 `if (L->queued_start_at_keytime) {`，pickaxe仅返回Task 1 `b2a5a79d97138a0aaab4e2186932bfadf9f75157`；更正后树半 **105 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **105 rows + 0 findings**，生产、正式测试、四文件hash和两个validators未改。内联keytime已交付；**空层首项seek、tail链和通用逐动画flags仍开放**。idle/move、deferred queue、自动flags默认策略、动态Cry参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity未交付或NOT RUN；Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：initial keytime 的 core_app 整体重编译边界

最终生产 `11e80d363091a532babf90c3d9a825330d9aa83d` 交付 `CRY-ANIM-INITIAL-KEYTIME-001`。空层start-at-keytime建立立即active的首项，queue_count/active_count为1且无queued clip；独立initial字段与queued后继、delay/transition计数隔离，非空keytime、start-after和无delay旧路径保持。首次evaluate只物化一次 `keytime*当前正duration` 并清状态，物化后的 `prev_time` 使dt=0不伪造pre-key事件、正dt只发key后实际跨越事件。缺失clip或duration<=0在time=0消费pending，后续clip不继承旧seek；ADDITIVE首项沿用neutral-seed，输出8及8.25。

公开play/fade-in/普通提升、stop、instant crossfade、gradual fade_done、另一层旧fade提交和locomotion两层都清initial状态；未提交fade仍可物化from clip，tail capacity/repeat配置保持。新增两个公开字段改变定长 `AnimationLayer/AnimBlendState` 布局，core_app、`test_public_api_cpp20` 以及所有树内和外部静态/二进制调用方必须整体重编译；本次最终五目标构建已重建这两个本地消费目标。未新增core_app CLI、资产、正式关卡、网络或Snowflake接线，`g_clips[9]`保持不变。

四项新测试覆盖上述行为。Task 2六类 **20** 个有效变异轮按类 **2/2/3/2/7/4**，每轮build成功、animation命名目标RED/exit 1、三项CTest exit 8，locomotion **10/10**与AIM **5/5**及其CTest保持PASS；逐轮diff、直接/CTest原始输出和状态、RED/PASS目标及四文件SHA恢复在 `build-animation-initial-keytime/task2-mutations/`。一个影响普通no-delay的宽泛inactive探针被排除并保留原始证据。最终直接animation **211/211**、locomotion **10/10**、AIM **5/5**，focused **5/5 PASS**，四文件与Task 1一致。

合同-only RED唯一finding为缺第106行，输出 **105 delivered + 14 open + 32 kept + 9 documents + 1 finding**。anchor `if (L->initial_keytime_pending) {` 的pickaxe仅返回Task 1；同步文档后树半 **106 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **106 rows + 0 findings**。本项只有source-derived与unit/CTest证据，完整Task 3门禁、动态Cry参考差分和远端验收未执行。**空层首项seek已交付；tail链start-after/keytime和通用逐动画flags仍开放**。idle/move、deferred queue、自动flags默认策略、真实GPU、多平台实体机、QNX、`#326` 和完整parity未交付或NOT RUN；Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。
