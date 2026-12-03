# 历史分支完成与整合矩阵

日期：2026-12-04

Task 1 基线：`0d6c3167c2ea1a003ce1e108052f6538436be1b9`；提交范围命令中的 `origin/master`：`0c8cfb95c2e813489a3a2446504e3899b427912d`。本文件只固定证据和后续处置，不表示旧补丁应直接进入主分支。

## 判定口径

- IN_MASTER：提交本身是主分支祖先。
- EQUIVALENT：主分支已有相同用户可见行为，列出主分支提交和 focused 测试。
- SUPERSEDED：主线后续设计明确取代旧实现，列出替代 API/移除提交。
- NEGATIVE_CONTROL：故意失败或一次性诊断，只允许留在历史，不作为产品变更。
- PORT：有效行为尚未合入，指向对应 P1–P10 子项目。

测试证据只记录实际执行结果。Task 1 未运行产品测试，其静态项保留 `NOT RUN`；尚未到执行阶段的 QNX/独立工具项目为 `PLANNED`。静态 Git 检查不等于测试通过。Task 2 只把下方 `e9272031265c` 与 `7aacf49c8f4b` 两行更新为本工作树的实际完成状态和 focused 收据；Task 3 只把 `cry-integration` 未提交 structured 注册行更新为本工作树的真实实现提交和实际测试收据；其他分支状态不变；Task 4 已替换 macOS focused 合同的 `NOT RUN`，但实体 Cocoa GL 像素呈现和 hosted CI 仍为 `NOT RUN`，Task 5 仍须替换 Core App 对应项。

## 固定现场

三个源工作树仅以 `git diff --binary` 读取；补丁位于主检出的 `.superpowers/branch-retirement/2026-12-04/`，不属于产品源码。

| 源工作树 | HEAD | 未提交路径 | 归档补丁 | 字节 |
| --- | --- | --- | --- | --- |
| `coreapp-pub-audit` / `docs/coreapp-runtime-publish-design` | `a7b1ae43dd74` | `runtime_world_session.c/.h`、`test_runtime_world_session.c` | `runtime-world-session.patch` | 12185 |
| `cry-integration` | `e07574b69959` | `engine/CMakeLists.txt` | `checkpoint-structured-registration.patch` | 1099 |
| `final-platform-fixes` | `bfd680580f42` | `window_x11.c`、`test_platform_x11_runtime.c` | `superseded-platform-window.patch` | 17443 |

| 引用 | 固定 tip |
| --- | --- |
| `origin/core-app-ci-apfs-red` | `259026df66a5b1cfa63a6ae88c431ae9767208dd` |
| `origin/core-app-ci-validation` | `24df3cdcc77747837ba8c78a18de227c57905133` |
| `origin/feat/platform-abstraction` | `9c580d074a4996bb9577a0de7c03da0a32c484dd` |
| `origin/feat/qnx-compat` | `e4474a5199adf7970221f6e48233a864a9d51971` |
| `origin/macos-cocoa-flushbuffer` | `4318b84457234f511b24bffe571b874619fe461b` |
| `origin/macos-metal-review` | `65cb3ae1761111f343fb9d858d42db085ea4a8c3` |
| 本地 `final-platform-fixes` | `bfd680580f42325bbd7e07be9305ee44b180175a` |
| 本地 `remote-identity-directory` | `0c8cfb95c2e813489a3a2446504e3899b427912d` |

Step 2 共输出 59 个“分支/提交”映射（58 个不同提交；`767f6bfbad1d` 同时出现在两个 Core App 分支）：APFS 3、validation 20、PAL 13、QNX 15、两个 macOS 分支各 1、final-platform 6。下方逐行覆盖全部 59 项；另外列出简报指定的 QNX 五个祖先提交和三个未提交现场。

## 分支处置

### `core-app-ci-apfs-red`

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| `core-app-ci-apfs-red` / `767f6bfbad1d` native validation lane | NEGATIVE_CONTROL | 不移植临时 lane；Task 5 核验永久 Core App 合同 | 静态：新增 `core-app-native-validation.yml` 与 `test_core_app_native_validation.cmake`，并改临时 D3D12 lane；focused Core App 合同 NOT RUN（Task 5） |
| 同分支 / `8b892cb8be21` reserved-alias RED | NEGATIVE_CONTROL | 不恢复破坏顺序；Task 5 只验证当前 reserved-word 拒绝 | 静态：修改 `test_core_app_assets.c` 和临时 lane 以保留 reserved-alias 失败变异；focused `test_core_app_assets` NOT RUN（Task 5） |
| 同分支 / `259026df66a5` merge RED with Windows fixes | NEGATIVE_CONTROL | 合入节点不移植；正式 POSIX 修复只认主线 `e8512df07ed8` | 静态：第二父 `e8512df07ed8` 为 `origin/master` 祖先（exit 0），第一父仍含 reserved-alias RED；focused 合同 NOT RUN（Task 5） |

### `core-app-ci-validation`

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| `core-app-ci-validation` / `767f6bfbad1d` native validation lane | NEGATIVE_CONTROL | 不移植临时 lane；Task 5 核验永久合同 | 静态：新增临时 native-validation workflow/CMake 合同；focused Core App 合同 NOT RUN（Task 5） |
| 同分支 / `34a2552f1c52` Windows diagnostics | NEGATIVE_CONTROL | 一次性诊断留在历史 | 静态：只改临时 native-validation/D3D12 workflow 及其诊断合同；focused 永久合同 NOT RUN（Task 5） |
| 同分支 / `434d56b849a6` preserve diagnostic failures | NEGATIVE_CONTROL | 不恢复故意保留失败的诊断设置 | 静态：只改上述临时 workflow/诊断合同；focused 永久合同 NOT RUN（Task 5） |
| 同分支 / `f9f6f9be1ac8` combine diagnostics merge | EQUIVALENT | 不移植 merge 节点；上游对应 `c3d2a4bb1060` | 静态：第二父 `c3d2a4bb1060` 为主线祖先（exit 0），第一父诊断已单列 NEGATIVE_CONTROL；focused `test_core_app_baker_diagnostics` NOT RUN（Task 5） |
| 同分支 / `38c63e016ee3` launch probe plan | NEGATIVE_CONTROL | 一次性 probe 计划不进入产品文档 | 静态：仅新增 `2026-11-11-core-app-windows-launch-probe.md`；无产品测试，NOT RUN |
| 同分支 / `6effef3cb6eb` process launch probe | NEGATIVE_CONTROL | 不恢复 probe；正式修复由 `987121d96e08` 承担 | 静态：新增 `test_core_app_process_launch.c/.cmake` 并接入临时 lane；focused 当前启动合同 NOT RUN（Task 5） |
| 同分支 / `d5ca72d618cc` preserve launch probe failures | NEGATIVE_CONTROL | 不恢复保留 probe 失败的设置 | 静态：只改临时 lane 和 probe 合同；focused 当前启动合同 NOT RUN（Task 5） |
| 同分支 / `bf234c927ddf` validate launch repair merge | EQUIVALENT | `987121d96e08` Windows 启动参数引用修复 | 静态：第二父 `987121d96e08` 为主线祖先（exit 0）；focused `test_ci_image_fix2.py` 与 Core App 合同 NOT RUN（Task 5） |
| 同分支 / `f457e6100007` verify launch repair | EQUIVALENT | `987121d96e08`；不移植临时验证 lane | 静态：该提交只改临时 lane；其第一父链已纳入主线 `987121d96e08` 启动修复；focused 当前启动合同 NOT RUN（Task 5） |
| 同分支 / `1dc92a7e3d5e` asset byte diagnostics | NEGATIVE_CONTROL | 一次性资产字节诊断留在历史 | 静态：只改临时 native-validation workflow/合同；focused 当前资产合同 NOT RUN（Task 5） |
| 同分支 / `038c594ec87b` asset checkout merge | EQUIVALENT | `a1504864f798` dangling Git metadata 拒绝 | 静态：第二父 `a1504864f798` 为主线祖先（exit 0），主线存在 `test_core_app_checkout_attributes*.cmake`；focused 两项 checkout 合同 NOT RUN（Task 5） |
| 同分支 / `281bfe15dfba` nested CTest merge | EQUIVALENT | `8f12b057ad62` nested CTest 配置 | 静态：第二父 `8f12b057ad62` 为主线祖先（exit 0）；focused `test_core_app_ctest_config_contract` NOT RUN（Task 5） |
| 同分支 / `0559e661047b` real D3D12 SDK merge | EQUIVALENT | `27748559d50c` 归档真实 D3D12 SDK | 静态：第二父 `27748559d50c` 为主线祖先（exit 0）；focused `test_core_app_contract_compat` NOT RUN（Task 5） |
| 同分支 / `ec8741771cec` upstream Core App merge | EQUIVALENT | `c6e8b80adda7`；不复制 merge 节点 | 静态：第二父 `c6e8b80adda7` 为主线祖先（exit 0）；focused Core App 合同组 NOT RUN（Task 5） |
| 同分支 / `10af9b0df1f6` D3D12 gate restoration | EQUIVALENT | `27748559d50c`、`c6e8b80adda7` 的永久 D3D12 gate | 静态：主线保留 `.github/workflows/windows-d3d12.yml`，旧 native-validation lane 不保留；focused D3D12 合同 NOT RUN（Task 5） |
| 同分支 / `cf19d8a1e064` native D3D12 evidence | EQUIVALENT | 当前 `test_core_app_contract_compat.cmake`；临时 lane 不移植 | 静态：主线存在永久 contract-compat 合同，`c6e8b80adda7` 为祖先；focused D3D12 gate 证据 NOT RUN（Task 5） |
| 同分支 / `73e1e267a680` reject missing nested fixtures | EQUIVALENT | 当前 `test_core_app_contract_compat.cmake` 与 nested 合同 | 静态：主线存在对应永久合同，旧 native-validation lane 不保留；focused missing-fixture 合同 NOT RUN（Task 5） |
| 同分支 / `a258e088e1f7` final Core App contracts merge | EQUIVALENT | `8c4570933220` Core App gate acceptance | 静态：第二父 `8c4570933220` 为主线祖先（exit 0）；focused assets/naming/nested/CTest 合同 NOT RUN（Task 5） |
| 同分支 / `0ce1c8a8c513` portable toolchains merge | EQUIVALENT | `501dacf66943` nested compiler 保全 | 静态：第二父 `501dacf66943` 为主线祖先（exit 0）；focused target/nm/CTest/nested 合同 NOT RUN（Task 5） |
| 同分支 / `24df3cdcc777` POSIX Bash/UTF-8 | EQUIVALENT | `e8512df07ed8` POSIX Bash/UTF-8 | 静态：`e8512df07ed8` 为同主题主线提交且 ancestry exit 0；focused `test_ci_image_fix2.py`、`test_rollback_input_contract.py` NOT RUN（Task 5） |

### macOS 呈现

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| `macos-cocoa-flushbuffer` / `4318b8445723` | EQUIVALENT | `63d7e33b0e57`；Task 4 防回退合同已落地 | 静态：`63d7e33b0e57` ancestry exit 0；两提交的 `engine/tools/ex_platform_macos.m` 差异为空；Task 4 Linux 宿主 focused CTest 4/4 PASS（两项 Cocoa 合同、`test_no_hidden_gl_fallback` 及其正反合同）；legacy flush 与缺双缓冲变异分别命中专门诊断，原文件 GREEN；实体 Cocoa GL 像素呈现与 macOS hosted CI NOT RUN |
| `macos-metal-review` / `65cb3ae17611` | EQUIVALENT | `63d7e33b0e57`；Task 4 防回退及扫描 guard 已落地 | 静态：`63d7e33b0e57` ancestry exit 0；`ex_platform_macos.m` 与 `test_no_hidden_gl_fallback.cmake` 同主线对应内容，后续 CMake 变化不回退；Task 4 同组 focused CTest 4/4 PASS；`build-archive` 坏副本被忽略，真实 `src/actual.c` 违规带路径失败，删除后恢复 GREEN；实体 Cocoa GL 像素呈现与 macOS hosted CI NOT RUN |

### `final-platform-fixes`

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| `final-platform-fixes` / `3c59be51ed92` defer fullscreen | SUPERSEDED | `39f27b4c616b` 移除 X11 窗口/输入后端 | 静态：仅改 `window_x11.c` 与状态文档；主线 `window_x11.c` 不存在；NOT RUN（禁止恢复 X11） |
| 同分支 / `c31686233964` EWMH transitions | SUPERSEDED | `39f27b4c616b` | 静态：仅改 X11 后端、X11 runtime 测试与状态文档；主线对应后端/测试均不存在；NOT RUN（禁止恢复 X11） |
| 同分支 / `89837915cbdb` deferred mode requests | SUPERSEDED | `39f27b4c616b` | 静态：改动路径为 X11 后端和 X11 测试；主线移除提交 ancestry exit 0；NOT RUN（禁止恢复 X11） |
| 同分支 / `0e0b432b8319` user geometry | SUPERSEDED | `39f27b4c616b` | 静态：改动路径为 X11 后端和 X11 测试；主线对应路径不存在；NOT RUN（禁止恢复 X11） |
| 同分支 / `89e4ac68b181` restore generations | SUPERSEDED | `39f27b4c616b` | 静态：改动路径为 X11 后端和 X11 测试；主线对应路径不存在；NOT RUN（禁止恢复 X11） |
| 同分支 / `bfd680580f42` restore ownership | SUPERSEDED | `39f27b4c616b` | 静态：仅改 `window_x11.c`、`test_platform_x11_runtime.c`；主线对应路径不存在；NOT RUN（禁止恢复 X11） |
| 同工作树未提交修改 | SUPERSEDED | `39f27b4c616b`；不恢复 TRACE probe 或 X11 | 静态：`superseded-platform-window.patch`（17443 字节）仅含 X11 实现/测试，含临时 TRACE 输出；NOT RUN（禁止恢复 X11/GLX） |

### `docs/coreapp-runtime-publish-design` 与 `cry-integration`

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| `docs/coreapp-runtime-publish-design` 未提交 `publish_filter` | SUPERSEDED | `8aacfc870696` `publish_keep`、`c091604c9fb7` epoch 修复、`fd0225093d35` reliable-log 过滤；Task 5 核验 | 静态：三个主线提交 ancestry 均 exit 0；归档 `runtime-world-session.patch`（12185 字节）引入第二套 `publish_filter`，当前 `runtime_world_session.c/.h` 使用 `publish_keep`；World Session/filter/resume/loopback focused NOT RUN（Task 5） |
| `cry-integration` / `e07574b69959` 及已提交历史 | IN_MASTER | `e07574b69959` 本身即主分支祖先 | 静态：`git merge-base --is-ancestor e07574b69959 origin/master` exit 0；本任务无产品测试，NOT RUN |
| `cry-integration` 未提交 structured 注册 | PORT | Task 3 / P2 已完成：实现提交 `26aa4bf3c5e70aa4c26500e000380ba3693a82a2`；完整 structured 驱动、共享 custom mutator、严格 CLI 与 CTest 已落地，不是旧 6 行注册的直接覆盖 | Linux/GCC 普通 focused 5/5（并行 3）；helper 直接 5/5、849920 组容量/尺寸/seed canary+确定性组合，独立 Clang ASan/UBSan helper 1/1；4000 次 `ok=61 nofind=80 invalid=3394 overload=465`；only-ok 变异 structured+CLI 0/2（exit 8），恢复 5/5；Clang 23.1.6 ASan/UBSan libFuzzer 已识别 custom mutator 并实际完成 50000 runs，1/1；Windows/macOS NOT RUN |

### `feat/platform-abstraction`

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| `feat/platform-abstraction` / `61a77c6291c3` ignore/spec/plan | SUPERSEDED | 当前总设计 `2026-12-04-branch-completion-design.md`；ignore 对应 `104664284b26` | 静态：`104664284b26` 已加入 worktree ignore；旧并行 PAL 设计不作为当前实施依据；文档检查 NOT RUN（Task 5） |
| 同分支 / `77e82566ee49` GCC 16 baseline | EQUIVALENT | 主线 `023fee7c750a` 及当前 `test_hotreload.c`、`test_profiler.c` | 静态：当前 hotreload 已有 `sys/stat.h`、建目录和长度修正，profiler 保留有效嵌套断言而非旧恒真断言；focused `test_hotreload`、`test_profiler` NOT RUN（Task 5） |
| 同分支 / `af77e6eb97b7` platform_file test scaffold | SUPERSEDED | 当前 `platform_fs` 入口；Task 2 只补缺失行为 | 静态：旧 `test_platform_file.c` 在主线不存在，当前测试为 `test_platform_fs_write.c`；focused PAL 测试 NOT RUN（Task 2/5） |
| 同分支 / `d40c222395e1` cross-platform file API | SUPERSEDED | `c9f71e349aee` 所在主线的 `platform_fs.h/.c`，不引入旧并行 `platform/file.*` | 静态：主线 `file.c/file.h` 均不存在，`platform_fs.c/.h` 存在；focused PAL 测试 NOT RUN（Task 2/5） |
| 同分支 / `f73143a3bbb3` net_replication PAL | EQUIVALENT | `ceed156707cd` 的 Windows mkdir/scan/load/save 行为；不恢复旧 walker | 静态：`ceed156707cd` ancestry exit 0 且直接实现 Win32 目录与 peer 持久化，当前主线未采用旧 `platform_dir_foreach`；focused `test_net_replication` NOT RUN（Task 5） |
| 同分支 / `e9272031265c` script hot-reload mtime | PORT | Task 2 / P1 已完成：共享 `platform_file_mtime`，`script.c` 已迁移 | Linux/GCC focused `test_platform_fs_write` 12/12、`test_script` 21/21；真实重写与固定 mtime 覆盖同时间不重载、变化重载、坏 replacement 保留旧内容和时间；固定 `return 1u` 变异使两者分别降为 11/12、20/21，恢复后通过；Windows/macOS NOT RUN |
| 同分支 / `7aacf49c8f4b` mkdir call-site | PORT | Task 2 / P1 已完成：`engine/tests/rhi_oracle.c` 使用共享 `platform_mkdir` | Linux/GCC focused `test_rhi_oracle` 3/3，独立目标已直接链接 `platform_fs.c`；目录已存在语义保持忽略返回值；同组 `test_hotreload` 7/7、`test_profiler` 28/28；Windows/macOS NOT RUN |
| 同分支 / `4a137307e2a3` packer PAL | PORT | 独立工具 PAL 后续计划；保持当前递归和安全行为 | 静态：当前 `packer.c::scan_dir` 自我递归，`9a1565b51bbb` 已固定重名/溢出/原子替换；PLANNED（不混入 Task 2，不恢复旧单层 walker） |
| 同分支 / `2ce714d51d56` verify_pak PAL | PORT | 独立工具 PAL 后续计划；保持当前递归和安全行为 | 静态：当前 `verify_pak.c` 明确镜像递归 `scan_dir`，`0eee4283f991` 固定孤儿检测；PLANNED（保留错误传播与递归，不恢复旧单层描述） |
| 同分支 / `66c7958b6fd5` task thread wrappers | EQUIVALENT | `ceed156707cd` 复用 `core/platform_thread.h` | 静态：该主线提交删除 task 本地线程/mutex wrappers；当前 `task.h` 直接包含 `core/platform_thread.h`；focused task 测试 NOT RUN（Task 5） |
| 同分支 / `e9ad2bb5a057` milestone docs | SUPERSEDED | 当前总设计及 `platform_fs`/`platform_thread` 实际路径 | 静态：旧 milestone 描述的是已取代的并行 file API；不恢复旧文档结论；文档检查 NOT RUN（Task 5） |
| 同分支 / `21ba5d12e62d` Windows demo/async wait | EQUIVALENT | `ceed156707cd` 的 `CAM_PATH_CAPACITY`；`8e543060df05` 的 monotonic deadline waits | 静态：两个主线提交均存在且分别覆盖 Windows 宏冲突与 async-loader 有界等待；focused `test_async_loader` 和 Windows demo build NOT RUN（Task 5） |
| 同分支 / `9c580d074a49` Windows shaderc link | EQUIVALENT | `2262c3ef5a61` 的 `engine_rhi_vulkan` 目标链接 | 静态：当前 `engine/CMakeLists.txt` 的 Vulkan target 链接 `Vulkan::Vulkan ${SHADERC_LIB}`；focused Windows Vulkan configure/build NOT RUN（Task 5） |

### `feat/qnx-compat`

早期五项逐提交 ancestry 均为 exit 0；它们不是 Step 2 的剩余输出，但按简报单独固定。

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| `feat/qnx-compat` / `dff3de1dfaa8` headless compat | IN_MASTER | `dff3de1dfaa8` | 静态：ancestry exit 0；P10 收据核验 PLANNED |
| 同分支 / `6be46bd18768` on-target receipts | IN_MASTER | `6be46bd18768` | 静态：ancestry exit 0；P10 收据核验 PLANNED |
| 同分支 / `0b90056f911b` aarch64 receipts | IN_MASTER | `0b90056f911b` | 静态：ancestry exit 0；P10 收据核验 PLANNED |
| 同分支 / `84cce458685b` Screen window | IN_MASTER | `84cce458685b` | 静态：ancestry exit 0；P10 收据核验 PLANNED |
| 同分支 / `f9879ee224d4` keyboard/wheel | IN_MASTER | `f9879ee224d4` | 静态：ancestry exit 0；P10 收据核验 PLANNED |
| 同分支 / `55c4949d8992` Screen Vulkan WSI | PORT | P6 Screen/WSI；P9 shaderc；P10 文档 | 静态：涉及 `window_screen.c`、`platform_vk_surface*`、QNX ABI/runtime 测试和工具链；P6/P9/P10 PLANNED，禁止恢复 X11 |
| 同分支 / `628e7c28e18c` master merge | PORT | 不移植 merge 节点；第一父内容按 P6/P9/P10 | 静态：第二父 `8eee4a5819d5` 为主线祖先（exit 0），第一父 `55c4949d8992` 已单列 PORT；PLANNED |
| 同分支 / `29edc295e5bb` QNX receipts | PORT | P10 按当前提交重写收据 | 静态：只改 `Implementation_Status.md`、`qnx_compat.md`，历史收据不能直接当当前 PASS；PLANNED |
| 同分支 / `7347d01f6fb4` timer correctness/perf | PORT | P5 `time.c`、`my_timer.c`；P10 性能收据 | 静态：改动含 timer/time 实现和 concurrency/stress/time 测试，也含旧 workflow（不移植）；P5/P10 PLANNED |
| 同分支 / `26e137322e89` master merge | PORT | 不移植 merge 节点；第一父内容按 P5/P10 | 静态：第二父 `2584a56e024b` 为主线祖先（exit 0），第一父链的 WSI/timer 项已逐行映射；PLANNED |
| 同分支 / `6c3efb7e7853` native Screen PAL | PORT | P5 软件 canvas/正确性；P6 Screen；P7 最小 PAL；P10 文档 | 静态：涉及 `my_pal_screen.*`、Screen runtime/failures/concurrency/present/E2E 和 `window_screen.c`；P5–P7/P10 PLANNED |
| 同分支 / `02c68b7e0617` master merge | PORT | 不移植 merge 节点；第一父内容按 P5–P7/P10 | 静态：第二父 `7b6e7738b6f4` 为主线祖先（exit 0），第一父 `6c3efb7e7853` 已单列 PORT；PLANNED |
| 同分支 / `71049ed0e20f` master merge | PORT | 不移植 merge 节点；继承项仍按 P5–P10 | 静态：第二父 `e92ac1bcd251` 为主线祖先（exit 0），本节点无新的非 merge 提交，第一父链已逐项映射；PLANNED |
| 同分支 / `d5b811ee2a08` portability/validation | PORT | P5 crash/通用正确性；P9 target/toolchain；P10 文档 | 静态：涉及 `break_crash.c`、FS/target 合同和 QNX suite；P5/P9/P10 PLANNED |
| 同分支 / `a5e5cda7ebc9` master merge | PORT | 不移植 merge 节点；第一父内容按 P5/P9/P10 | 静态：第二父 `a647cc8e1b09` 为主线祖先（exit 0），第一父 `d5b811ee2a08` 已单列 PORT；PLANNED |
| 同分支 / `e3dcadbb8b11` master merge | PORT | 不移植 merge 节点；继承项仍按 P5–P10 | 静态：第二父 `b8a36b65dca0` 为主线祖先（exit 0），本节点无新的非 merge 提交；PLANNED |
| 同分支 / `463d717fe333` Windows clock for timer tests | PORT | P5 timer 测试可移植性；P10 主机边界 | 静态：只改 `engine/CMakeLists.txt`，将 QNX timer 测试接到 Windows clock；P5/P10 PLANNED |
| 同分支 / `678797648ae3` compat gates | PORT | P5 通用修复；P7 Screen；P8 post/recovery；P9 可选能力/工具链；P10 文档 | 静态：涉及 async/time/lod/rhi_gl、Screen cursor/GLES/IPC、`rhi_vk_screen_post.*`、TLS/ARM/外部补丁；P5/P7–P10 PLANNED；其中 `test_rhi_x11_runtime.c` 明确不移植 |
| 同分支 / `ebf2cb76f676` Windows clock merge | PORT | P5/P10；不移植 merge 节点 | 静态：第二父 `463d717fe333` 是本表 PORT 提交而非主线祖先，第一父 `678797648ae3` 已单列；PLANNED |
| 同分支 / `e4474a5199ad` QNX tests on Windows | PORT | P9 测试兼容层；P10 主机/目标边界 | 静态：只改 crash/Lua 测试、`test_qnx_arm_runtime.py`、`test_qnx_spawn.h`；P9/P10 PLANNED，不能写成 QNX 目标 PASS |

### `remote-identity-directory`

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| 本地 `remote-identity-directory` / `0c8cfb95c2e8` | EQUIVALENT | 与总设计基线 `origin/master` 同 commit；本地验收记录另行保留 | 静态：两个 ref 均解析为 `0c8cfb95c2e8`，ancestry exit 0；本任务未读取或归档本地验收记录，focused 测试 NOT RUN |

## 覆盖与后续门禁

- Step 2 输出覆盖：59/59 个分支/提交映射；QNX 早期五个祖先提交也已逐项列出。
- 三个未提交现场均有二进制补丁；归档不代表合入，未提交内容没有应用到当前工作树。
- 仍标 `NOT RUN` 的 Core App 项由 Task 5 后续执行并替换；Task 4 macOS focused 静态合同已执行，实体 Cocoa GL 像素呈现与 hosted CI 边界见两个 macOS 行；Task 2/3 的移植测试已在对应行记录实际收据；QNX 和独立工具 PAL 项保持 `PLANNED`。
- 不恢复 X11/GLX、故意 RED、一次性 probe/workflow；不改变 packer/verify_pak 当前递归与安全语义。
