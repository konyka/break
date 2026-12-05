# 历史分支完成与整合矩阵

日期：2026-12-04

Task 1 基线：`0d6c3167c2ea1a003ce1e108052f6538436be1b9`；提交范围命令中的 `origin/master`：`0c8cfb95c2e813489a3a2446504e3899b427912d`。本文件只固定证据和后续处置，不表示旧补丁应直接进入主分支。

## 判定口径

- IN_MASTER：提交本身是主分支祖先。
- EQUIVALENT：主分支已有相同用户可见行为，列出主分支提交和 focused 测试。
- SUPERSEDED：主线后续设计明确取代旧实现，列出替代 API/移除提交。
- NEGATIVE_CONTROL：故意失败或一次性诊断，只允许留在历史，不作为产品变更。
- PORT：有效行为尚未合入，指向对应 P1–P10 子项目。

测试证据只记录实际执行结果。Task 1 未运行产品测试，其静态项保留 `NOT RUN`；尚未到执行阶段的 QNX/独立工具项目为 `PLANNED`。静态 Git 检查不等于测试通过。Task 2 只把下方 `e9272031265c` 与 `7aacf49c8f4b` 两行更新为本工作树的实际完成状态和 focused 收据；Task 3 只把 `cry-integration` 未提交 structured 注册行更新为本工作树的真实实现提交和实际测试收据；其他分支状态不变；Task 4 已替换 macOS focused 合同的 `NOT RUN`，但实体 Cocoa GL 像素呈现和 hosted CI 仍为 `NOT RUN`。Task 5 已用本工作树新建的 `build-branch-equivalence` 替换两个 Core App 分支及 World AOI 的对应占位，实际命令和退出码见文末 `T5-WORLD`、`T5-CORE`。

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
| `core-app-ci-apfs-red` / `767f6bfbad1d` native validation lane | NEGATIVE_CONTROL | 不移植临时 lane；当前永久 Core App 合同已核验 | 静态：新增 `core-app-native-validation.yml` 与 `test_core_app_native_validation.cmake`，并改临时 D3D12 lane；T5-CORE 8/8 PASS、exit 0，未恢复临时 lane |
| 同分支 / `8b892cb8be21` reserved-alias RED | NEGATIVE_CONTROL | 不恢复破坏顺序；当前 reserved-word 拒绝由永久资产合同保护 | 静态：修改 `test_core_app_assets.c` 和临时 lane 以保留 reserved-alias 失败变异；T5-CORE 的 `test_core_app_assets` PASS，内部 24/24，包含 reserved/case/trailing-dot alias 拒绝 |
| 同分支 / `259026df66a5` merge RED with Windows fixes | NEGATIVE_CONTROL | 合入节点不移植；正式 POSIX 修复只认主线 `e8512df07ed8` | 静态：第二父 `e8512df07ed8` 为 `origin/master` 祖先（exit 0），第一父仍含 reserved-alias RED；T5-CORE 8/8 PASS、exit 0，正式资产与 POSIX 输入合同均通过 |

### `core-app-ci-validation`

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| `core-app-ci-validation` / `767f6bfbad1d` native validation lane | NEGATIVE_CONTROL | 不移植临时 lane；当前永久合同已核验 | 静态：新增临时 native-validation workflow/CMake 合同；T5-CORE 8/8 PASS、exit 0，未恢复临时 lane |
| 同分支 / `34a2552f1c52` Windows diagnostics | NEGATIVE_CONTROL | 一次性诊断留在历史 | 静态：只改临时 native-validation/D3D12 workflow 及其诊断合同；T5-CORE 的 `test_core_app_baker_diagnostics` PASS，旧诊断设置不移植 |
| 同分支 / `434d56b849a6` preserve diagnostic failures | NEGATIVE_CONTROL | 不恢复故意保留失败的诊断设置 | 静态：只改上述临时 workflow/诊断合同；T5-CORE 的 `test_core_app_baker_diagnostics` PASS，未恢复失败保留设置 |
| 同分支 / `f9f6f9be1ac8` combine diagnostics merge | EQUIVALENT | 不移植 merge 节点；上游对应 `c3d2a4bb1060` | 静态：第二父 `c3d2a4bb1060` 为主线祖先（exit 0），第一父诊断已单列 NEGATIVE_CONTROL；T5-CORE 的 `test_core_app_baker_diagnostics` PASS |
| 同分支 / `38c63e016ee3` launch probe plan | NEGATIVE_CONTROL | 一次性 probe 计划不进入产品文档 | 静态：仅新增 `2026-11-11-core-app-windows-launch-probe.md`，历史计划本身无产品测试；当前永久合同由 T5-CORE 8/8 PASS、exit 0 核验，不恢复该计划 |
| 同分支 / `6effef3cb6eb` process launch probe | NEGATIVE_CONTROL | 不恢复 probe；正式修复由 `987121d96e08` 承担 | 静态：新增 `test_core_app_process_launch.c/.cmake` 并接入临时 lane；T5-CORE 的 baker diagnostics 与 compat 均 PASS，旧 probe 未恢复；Win32 `_spawnv` 分支未在 Linux 执行 |
| 同分支 / `d5ca72d618cc` preserve launch probe failures | NEGATIVE_CONTROL | 不恢复保留 probe 失败的设置 | 静态：只改临时 lane 和 probe 合同；T5-CORE 8/8 PASS、exit 0，旧 probe 与保留失败设置均未恢复 |
| 同分支 / `bf234c927ddf` validate launch repair merge | EQUIVALENT | `987121d96e08` Windows 启动参数引用修复 | 静态：第二父 `987121d96e08` 为主线祖先（exit 0）；T5-CORE 的 `test_core_app_baker_diagnostics`、`test_ci_image_fix2` 与 compat 均 PASS |
| 同分支 / `f457e6100007` verify launch repair | EQUIVALENT | `987121d96e08`；不移植临时验证 lane | 静态：该提交只改临时 lane；其第一父链已纳入主线 `987121d96e08` 启动修复；T5-CORE 的 baker diagnostics 与 compat 均 PASS，临时 lane 未恢复 |
| 同分支 / `1dc92a7e3d5e` asset byte diagnostics | NEGATIVE_CONTROL | 一次性资产字节诊断留在历史 | 静态：只改临时 native-validation workflow/合同；T5-CORE 的 `test_core_app_assets` 内部 24/24、baker diagnostics PASS，旧临时诊断不移植 |
| 同分支 / `038c594ec87b` asset checkout merge | EQUIVALENT | `a1504864f798` dangling Git metadata 拒绝 | 静态：第二父 `a1504864f798` 为主线祖先（exit 0）；T5-CORE 两项 checkout 合同均 PASS，12 个正式资产分类完整，dangling `.git` 对 checkout/formal/naming 均 fail-closed |
| 同分支 / `281bfe15dfba` nested CTest merge | EQUIVALENT | `8f12b057ad62` nested CTest 配置 | 静态：第二父 `8f12b057ad62` 为主线祖先（exit 0）；T5-CORE 的 `test_core_app_ctest_config_contract` PASS，含真实 nested configure/build/CTest |
| 同分支 / `0559e661047b` real D3D12 SDK merge | EQUIVALENT | `27748559d50c` 归档真实 D3D12 SDK | 静态：第二父 `27748559d50c` 为主线祖先（exit 0）；T5-CORE 的 `test_core_app_contract_compat` PASS；本次不是原生 D3D12/WARP 运行 |
| 同分支 / `ec8741771cec` upstream Core App merge | EQUIVALENT | `c6e8b80adda7`；不复制 merge 节点 | 静态：第二父 `c6e8b80adda7` 为主线祖先（exit 0）；T5-CORE 8/8 PASS、exit 0 |
| 同分支 / `10af9b0df1f6` D3D12 gate restoration | EQUIVALENT | `27748559d50c`、`c6e8b80adda7` 的永久 D3D12 gate | 静态：主线保留 `.github/workflows/windows-d3d12.yml`，旧 native-validation lane 不保留；T5-CORE 的 compat 与 CTest config 合同 PASS，未宣称原生 D3D12 执行 |
| 同分支 / `cf19d8a1e064` native D3D12 evidence | EQUIVALENT | 当前 `test_core_app_contract_compat.cmake`；临时 lane 不移植 | 静态：主线存在永久 contract-compat 合同，`c6e8b80adda7` 为祖先；T5-CORE compat PASS，旧临时 lane 未恢复，原生 D3D12 证据不由本次 Linux 运行替代 |
| 同分支 / `73e1e267a680` reject missing nested fixtures | EQUIVALENT | 当前 `test_core_app_contract_compat.cmake` 与 nested 合同 | 静态：主线存在对应永久合同，旧 native-validation lane 不保留；T5-CORE compat 与 CTest config 合同均 PASS，包含 nested 正负合同 |
| 同分支 / `a258e088e1f7` final Core App contracts merge | EQUIVALENT | `8c4570933220` Core App gate acceptance | 静态：第二父 `8c4570933220` 为主线祖先（exit 0）；T5-CORE assets、checkout/dangling、compat 与 CTest config 均 PASS |
| 同分支 / `0ce1c8a8c513` portable toolchains merge | EQUIVALENT | `501dacf66943` nested compiler 保全 | 静态：第二父 `501dacf66943` 为主线祖先（exit 0）；T5-CORE compat 与 CTest config 均 PASS，真实编译器、generator、`-C` 和正负 nested 路径被执行 |
| 同分支 / `24df3cdcc777` POSIX Bash/UTF-8 | EQUIVALENT | `e8512df07ed8` POSIX Bash/UTF-8 | 静态：`e8512df07ed8` 为同主题主线提交且 ancestry exit 0；T5-CORE 的 `test_ci_image_fix2`、`test_rollback_input_contract` 均 PASS，后者注入 payload 无副作用 |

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
| `docs/coreapp-runtime-publish-design` 未提交 `publish_filter` | SUPERSEDED | `8aacfc870696` `publish_keep`、`c091604c9fb7` 重复 OVERLOAD 恢复修正、`fd0225093d35` reliable-log 过滤；旧补丁在 clean/ACK gate 之前过滤且不保留永久实现的身份对账语义，不进入主分支，当前 `publish_keep` 不被替换 | 静态：三个主线提交 ancestry 均 exit 0；归档 `runtime-world-session.patch`（12185 字节）引入第二套 `publish_filter`，当前 `runtime_world_session.c/.h` 使用 `publish_keep`；T5-WORLD 9/9 PASS、exit 0，filtered full/delta、重复 OVERLOAD、ACK-held 与真实双连接 reliable interest 均实际执行 |
| `cry-integration` / `e07574b69959` 及已提交历史 | IN_MASTER | `e07574b69959` 本身即主分支祖先 | 静态：`git merge-base --is-ancestor e07574b69959 origin/master` exit 0；本任务无产品测试，NOT RUN |
| `cry-integration` 未提交 structured 注册 | PORT | Task 3 / P2 已完成：实现提交 `26aa4bf3c5e70aa4c26500e000380ba3693a82a2`；完整 structured 驱动、共享 custom mutator、严格 CLI 与 CTest 已落地，不是旧 6 行注册的直接覆盖 | Task 3 当时 Linux/GCC 普通 focused 5/5（并行 3）；Task 6 当前普通 focused **6/6**（并行 3，新增 wrapper selftest），helper 直接 5/5、849920 组容量/尺寸/seed canary+确定性组合，独立 Clang ASan/UBSan helper 本 fix 重跑 1/1；structured CTest 已由 wrapper 执行真实 4000/41，先检查 exit 0，再检查完整输出、iterations/seed、四类非零计数及总和；late-exit 与 missing-category double 均被拒绝，真实正例接受；4000 次 `ok=61 nofind=80 invalid=3394 overload=465`；Task 3 only-ok 变异 structured+CLI 0/2（exit 8），恢复当时 5/5；Clang 23.1.6 ASan/UBSan libFuzzer 已识别 custom mutator 并实际完成 50000 runs、1/1，该证据属于 Task 3，本 fix 未重跑；Windows/macOS NOT RUN |

### `feat/platform-abstraction`

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| `feat/platform-abstraction` / `61a77c6291c3` ignore/spec/plan | SUPERSEDED | 当前总设计 `2026-12-04-branch-completion-design.md`；ignore 对应 `104664284b26` | 静态：`104664284b26` 已加入 worktree ignore；旧并行 PAL 设计不作为当前实施依据；文档检查 NOT RUN（Task 5） |
| 同分支 / `77e82566ee49` GCC 16 baseline | EQUIVALENT | 主线 `023fee7c750a` 及当前 `test_hotreload.c`、`test_profiler.c` | 静态：当前 hotreload 已有 `sys/stat.h`、建目录和长度修正，profiler 保留有效嵌套断言而非旧恒真断言；Task 2 Linux/GCC 已通过 `test_hotreload` 7/7、`test_profiler` 28/28，Task 5 未重跑；原生 Windows/macOS NOT RUN |
| 同分支 / `af77e6eb97b7` platform_file test scaffold | SUPERSEDED | 当前 `platform_fs` 入口；Task 2 只补缺失行为 | 静态：旧 `test_platform_file.c` 在主线不存在，当前测试为 `test_platform_fs_write.c`；Task 2 Linux/GCC 已通过 PAL focused `test_platform_fs_write` 12/12，Task 5 未重跑；原生 Windows/macOS NOT RUN |
| 同分支 / `d40c222395e1` cross-platform file API | SUPERSEDED | `c9f71e349aee` 所在主线的 `platform_fs.h/.c`，不引入旧并行 `platform/file.*` | 静态：主线 `file.c/file.h` 均不存在，`platform_fs.c/.h` 存在；Task 2 Linux/GCC 已通过 PAL focused `test_platform_fs_write` 12/12，Task 5 未重跑；原生 Windows/macOS NOT RUN |
| 同分支 / `f73143a3bbb3` net_replication PAL | EQUIVALENT | `ceed156707cd` 的 Windows mkdir/scan/load/save 行为；不恢复旧 walker | 静态：`ceed156707cd` ancestry exit 0 且直接实现 Win32 目录与 peer 持久化，当前主线未采用旧 `platform_dir_foreach`；focused `test_net_replication` NOT RUN（Task 5） |
| 同分支 / `e9272031265c` script hot-reload mtime | PORT | Task 2 / P1 已完成：共享 `platform_file_mtime`，`script.c` 已迁移 | Linux/GCC focused `test_platform_fs_write` 12/12、`test_script` 21/21；真实重写与固定 mtime 覆盖同时间不重载、变化重载、坏 replacement 保留旧内容和时间；固定 `return 1u` 变异使两者分别降为 11/12、20/21，恢复后通过；Windows/macOS NOT RUN |
| 同分支 / `7aacf49c8f4b` mkdir call-site | PORT | Task 2 / P1 已完成：`engine/tests/rhi_oracle.c` 使用共享 `platform_mkdir` | Linux/GCC focused `test_rhi_oracle` 3/3，独立目标已直接链接 `platform_fs.c`；目录已存在语义保持忽略返回值；同组 `test_hotreload` 7/7、`test_profiler` 28/28；Windows/macOS NOT RUN |
| 同分支 / `4a137307e2a3` packer PAL | PORT | 本地重实现完成：`67f509f5` 共享大小查询、`3bba0875` 原子输出、`1cb427a7` 共享递归 walker、`7ddcac43` 覆盖补强；不复制旧直接写输出或不安全 walker | Linux Task 5 九项变异均 RED/恢复 GREEN，normal/ASan/UBSan focused 各 4/4；普通全套 489 selected、485 PASS、4 SKIP、0 FAIL；旧安全行为经重实现保留，原生 Windows NOT RUN；OPEN/ENUM/stat 进一步 fail-closed 仍 OPEN |
| 同分支 / `2ce714d51d56` verify_pak PAL | PORT | 本地重实现完成：`67f509f5` 共享大小查询、`1cb427a7` 共享 walker、`7ddcac43` 精确 PATH 覆盖；保留 orphan/逐字节比较，旧忽略 walker 错误及不安全特殊文件行为不移植 | Linux Task 5 orphan、链接、PATH 等变异均捕获；normal/ASan/UBSan focused 各 4/4，普通全套 489 selected、485 PASS、4 SKIP、0 FAIL；原生 Windows NOT RUN；ENUM/分类/stat 进一步 fail-closed 仍 OPEN |
| 同分支 / `66c7958b6fd5` task thread wrappers | EQUIVALENT | `ceed156707cd` 复用 `core/platform_thread.h` | 静态：该主线提交删除 task 本地线程/mutex wrappers；当前 `task.h` 直接包含 `core/platform_thread.h`；focused task 测试 NOT RUN（Task 5） |
| 同分支 / `e9ad2bb5a057` milestone docs | SUPERSEDED | 当前总设计及 `platform_fs`/`platform_thread` 实际路径 | 静态：旧 milestone 描述的是已取代的并行 file API；不恢复旧文档结论；文档检查 NOT RUN（Task 5） |
| 同分支 / `21ba5d12e62d` Windows demo/async wait | EQUIVALENT | `ceed156707cd` 的 `CAM_PATH_CAPACITY`；`8e543060df05` 的 monotonic deadline waits | 静态：两个主线提交均存在且分别覆盖 Windows 宏冲突与 async-loader 有界等待；focused `test_async_loader` 和 Windows demo build NOT RUN（Task 5） |
| 同分支 / `9c580d074a49` Windows shaderc link | EQUIVALENT | `2262c3ef5a61` 的 `engine_rhi_vulkan` 目标链接 | 静态：当前 `engine/CMakeLists.txt` 的 Vulkan target 链接 `Vulkan::Vulkan ${SHADERC_LIB}`；focused Windows Vulkan configure/build NOT RUN（Task 5） |

### `feat/qnx-compat`

早期五项逐提交 ancestry 均为 exit 0；它们不是 Step 2 的剩余输出，但按简报单独固定。

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| `feat/qnx-compat` / `dff3de1dfaa8` headless compat | IN_MASTER | `dff3de1dfaa8` | 静态：ancestry exit 0；P10 已在 `docs/qnx_compat.md` §0 标为 HISTORICAL TARGET（当前主线目标机 NOT RUN） |
| 同分支 / `6be46bd18768` on-target receipts | IN_MASTER | `6be46bd18768` | 静态：ancestry exit 0；P10：收据只对应该历史提交，§0 标为 HISTORICAL TARGET，之后 QNX 路径另有 42 个主线提交 |
| 同分支 / `0b90056f911b` aarch64 receipts | IN_MASTER | `0b90056f911b` | 静态：ancestry exit 0；P10：aarch64le 仅历史 COMPILED，当前主线 NOT RUN（§0） |
| 同分支 / `84cce458685b` Screen window | IN_MASTER | `84cce458685b` | 静态：ancestry exit 0；P10 收据核验 PLANNED |
| 同分支 / `f9879ee224d4` keyboard/wheel | IN_MASTER | `f9879ee224d4` | 静态：ancestry exit 0；P10 收据核验 PLANNED |
| 同分支 / `55c4949d8992` Screen Vulkan WSI | PORT | P6 Screen/WSI 已由 `c6b9da64` 重实现；P9 shaderc、P10 文档/收据保留 | P6 宿主收据：可取消关闭、属性失败清理、`SCREEN_USAGE_VULKAN`、WSI backend 6、`VK_QNX_screen_surface`、宿主 ABI、描述符与 QNX 配置门 normal/ASan/UBSan focused 各 14/14；P6b 剩余项已完成：显式 `BREAK_VK_HEADLESS_SURFACE` 开关（`c3186e3a`，`VK_EXT_headless_surface` + headless sType 宿主 ABI 钉死），CPU readback/Screen post 归 P8，normal/ASan/UBSan focused 各 27/27；Xlib 分支未移植；P9/P10 PLANNED，真实 QNX NOT RUN |
| 同分支 / `628e7c28e18c` master merge | PORT | 不移植 merge 节点；第一父内容按 P6/P9/P10 | 静态：第二父 `8eee4a5819d5` 为主线祖先（exit 0），第一父 `55c4949d8992` 已单列 PORT；PLANNED |
| 同分支 / `29edc295e5bb` QNX receipts | PORT | P10 已按主线 `6aeda412` 重写能力矩阵（`docs/qnx_compat.md` §0），历史收据保留并标为历史 | 静态：历史收据不当作当前 PASS；重新取得目标机收据的步骤见 §0.1，执行需 SDP 与目标机，BLOCKED |
| 同分支 / `7347d01f6fb4` timer correctness/perf | PORT | P5 `time.c`、`my_timer.c` 已由 `1c225a49`、`8a6c0fc6`、`a0898226`、`af6c7d88`、`02ad80e6` 重实现；P10 真实目标/性能收据保留 | P5 时钟 normal/ASan/UBSan/TSan 各 2/2；timer normal/ASan/UBSan 各 3/3，64 active 头删 64→0，OOM/lease 重入及提交期 fire 回归通过；旧 workflow 不移植，真实 QNX NOT RUN |
| 同分支 / `26e137322e89` master merge | PORT | 不移植 merge 节点；第一父内容按 P5/P10 | 静态：第二父 `2584a56e024b` 为主线祖先（exit 0），第一父链的 WSI/timer 项已逐行映射；PLANNED |
| 同分支 / `6c3efb7e7853` native Screen PAL | PORT | P5 软件 canvas/正确性由 `c265b6eb`、`d26a72ae`、`2f3f1462` 重实现；P6 Screen 窗口部分由 `c6b9da64` 重实现，P6b 剩余项由 `5f263fee`、`879f1a36`、`20d2279c`、`50be5a06` 重实现；P7 最小软件 myui Screen PAL（生命周期/清理、RGBA8888 双 buffer + CPU shadow + dirty 并集、非阻塞 dequeue/post 与恢复、事件循环、输入）由 `84f4846d`、`d561b28c`、`2ea2c40b`、`153337c4` 重实现；P10 文档保留 | P5 soft raster/chart normal/ASan/UBSan focused 通过；P6 Screen 窗口宿主模拟 normal/ASan/UBSan 各 9/9；P6b 宿主模拟两个变体各 21/21；P7 六个 `*_sim` 套件（假 Screen 服务）加 RGBA8888/dirty 并集测试 normal/ASan/UBSan 各 8/8、TSan 3/3，12 个 PAL 变异全被捕获，normal 全量 524/524（4 既有 SKIP）；连接真实服务的六个 P7 套件仅 QNX 注册，真实 QNX NOT RUN，P10 PLANNED |
| 同分支 / `02c68b7e0617` master merge | PORT | 不移植 merge 节点；第一父内容按 P5–P7/P10 | 静态：第二父 `7b6e7738b6f4` 为主线祖先（exit 0），第一父 `6c3efb7e7853` 已单列 PORT；PLANNED |
| 同分支 / `71049ed0e20f` master merge | PORT | 不移植 merge 节点；继承项仍按 P5–P10 | 静态：第二父 `e92ac1bcd251` 为主线祖先（exit 0），本节点无新的非 merge 提交，第一父链已逐项映射；PLANNED |
| 同分支 / `d5b811ee2a08` portability/validation | PORT | P5 crash 由 `b4a733b7`、`e602795a` 重实现；P9 target/toolchain、P10 文档保留 | QNX crash HOST SIM 0/4 RED→4/4 GREEN，五次 IGN/mask/fd/宏隔离变异门通过；normal/ASan/UBSan 各 3/3，正式库 1TU/0依赖/39符号；真实 QNX 与 P9/P10 NOT RUN/PLANNED |
| 同分支 / `a5e5cda7ebc9` master merge | PORT | 不移植 merge 节点；第一父内容按 P5/P9/P10 | 静态：第二父 `a647cc8e1b09` 为主线祖先（exit 0），第一父 `d5b811ee2a08` 已单列 PORT；PLANNED |
| 同分支 / `e3dcadbb8b11` master merge | PORT | 不移植 merge 节点；继承项仍按 P5–P10 | 静态：第二父 `b8a36b65dca0` 为主线祖先（exit 0），本节点无新的非 merge 提交；PLANNED |
| 同分支 / `463d717fe333` Windows clock for timer tests | PORT | P5 timer 使用当前跨平台 clock/测试设施；P10 目标主机边界保留 | Linux wrap pending/stress/window_manager 均通过；旧专用 QNX timer Windows 接线不原样移植。主 CI run `47274105539` 的 Windows lanes 已成功，覆盖当前共享测试路径；真实 QNX 与其他目标性能 NOT RUN |
| 同分支 / `678797648ae3` compat gates | PORT | P5 async/GL/FPS 由 `21cf4d34`、`bea856f8`、`25adb930` 重实现；P6 Vulkan 配置门由 `c6b9da64` 重实现；P7 部分（KEY_CAP Unicode、相对指针、进程内剪贴板、非原生 IME 状态、mutex 队列与有界批处理）由 `153337c4` 重实现；P8 引擎侧 Vulkan CPU readback→Screen post 与 present 恢复由 `78424755`、`a07c93a1`、`ddbaf8d7`、`ba440c4e` 重实现，P8/P9c myui Vulkan canvas→Screen 挂载由分支 `qnx-p9c-vk-lcd` 的 `af21adc8`、`436170da`、`0218aad9`、`f7322365` 重实现（未合入；历史 `VK_EXT_headless_surface` 暗号改为 0 扩展 provider）；P9a 软件 cursor 由 `fcd7b8ee`、`43c873ca` 与评审修复 `62ce3dd2`、`1f5494ec`、`45e78ae6`、`a2d29311`、`f84f66fe` 重实现（原生 pointer session deferred）；P9 GLES/ANGLE、IPC 与工具链、P10 文档保留 | async 四配置各 3/3（257 RED→1024 GREEN）；真实 GL 三配置各 2/2、32/32 生命周期；FPS 三配置各 2/2；P6 `test_qnx_rhi_backend_gate` normal/ASan/UBSan 均通过；P7 部分见上一行 `6c3efb7e7853`（宿主模拟）；lod 优化和降低日志级别不移植，X11 测试不移植，P8 引擎部分宿主模拟：post 模块 23/23、present 严重度 8/8、窗口 usage 24/24，focused normal 39/39、ASan/UBSan 38/39（`glad` 既有 clang 23 失败致 1 项未构建）；myui Vulkan 挂载宿主真实 Vulkan（Intel/NVIDIA/lavapipe）`test_mypal_screen_vulkan_sim` 19/19、fallback 5/5、helper 8/8（含评审修复 `0942a99b`、`4f37d666`）；P9 其余与 P10 PLANNED，真实 QNX NOT RUN |
| 同分支 / `ebf2cb76f676` Windows clock merge | PORT | P5/P10；不移植 merge 节点 | 静态：第二父 `463d717fe333` 是本表 PORT 提交而非主线祖先，第一父 `678797648ae3` 已单列；PLANNED |
| 同分支 / `e4474a5199ad` QNX tests on Windows | PORT | P9 测试兼容层；P10 主机/目标边界 | 静态：只改 crash/Lua 测试、`test_qnx_arm_runtime.py`、`test_qnx_spawn.h`；P9/P10 PLANNED，不能写成 QNX 目标 PASS |

### `remote-identity-directory`

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| 本地 `remote-identity-directory` / `0c8cfb95c2e8` | EQUIVALENT，已退役 | 代码与主线相同；工作树中的 99 个本地验收记录已逐字节核对复制到主工作区 `.superpowers/sdd/`（git 忽略目录） | 2026-12-05：`git rev-list --count master..remote-identity-directory` 为 0，`merge-base --is-ancestor` exit 0；99 个记录文件逐个 `cmp` 一致后删除工作树与本地分支（远端从未存在）。实体 macOS/Windows 验收步骤改为直接对已验收提交执行 `git archive`，不依赖该分支 |

## 覆盖与后续门禁

- Step 2 输出覆盖：59/59 个分支/提交映射；QNX 早期五个祖先提交也已逐项列出。
- 三个未提交现场均有二进制补丁；归档不代表合入，未提交内容没有应用到当前工作树。
- Task 5 已替换两个 Core App 分支与 World AOI 的对应 `NOT RUN`：World/AOI 9/9、Core App 8/8，均为 0 SKIP、0 FAIL、0 Not Run，命令和退出码如下。Task 4 实体 Cocoa GL 像素呈现与 hosted CI、QNX、独立工具 PAL 和其他未执行平台边界保持原状。
- 不恢复 X11/GLX、故意 RED、一次性 probe/workflow；不改变 packer/verify_pak 当前递归与安全语义；不引入第二套 `publish_filter` API。

## Task 5 实际命令与退出码

测试源码 HEAD 为 `859ad833b73a943ff8d1b881ffd69418e67e3506`，保留 Task 2/3/4 当前提交。配置、构建和 CTest 均在本工作树执行；构建并行度固定为 3。

```bash
cmake -S engine -B build-branch-equivalence -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_BUILD_FUZZ_SMOKE=ON \
  -DENGINE_RHI_BACKEND=vulkan -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DCORE_APP_ENABLE_NETWORK=ON
cmake --build build-branch-equivalence --parallel 3 --target \
  test_runtime_world_session test_world_snapshot_filter test_world_session_recovery \
  test_world_session_loopback test_core_app_net_transport test_core_app_assets \
  test_core_app_assets_launch_diagnostic test_core_app_net_client core_app
```

配置 exit 0，实际使用固定 Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、`snow::net`、OpenSSL 和 Vulkan；构建 exit 0，只有既有 Lua `tmpnam`/`mkstemp` 链接警告。

### T5-WORLD

先执行 `ctest -N`，精确列出 9 项（exit 0），再运行：

```bash
ctest --test-dir build-branch-equivalence --output-on-failure --no-tests=error -j3 \
  -R '^(test_runtime_world_session|test_runtime_world_session_target_contract|test_world_snapshot_filter|test_world_session_recovery|test_world_session_loopback|test_core_app_net_transport|test_core_app_network_world|test_core_app_network_world_reliable|test_core_app_network_world_reliable_prediction_interest)$'
```

exit 0；**9 PASS、0 SKIP、0 FAIL、0 Not Run**，总测试时间 28.79 秒。逐项为 `test_core_app_network_world`、`test_core_app_network_world_reliable`、`test_core_app_network_world_reliable_prediction_interest`、`test_core_app_net_transport`、`test_world_snapshot_filter`、`test_world_session_recovery`、`test_world_session_loopback`、`test_runtime_world_session`、`test_runtime_world_session_target_contract` 全部 PASS。日志包含 filtered full/delta、`publish_repeated_overload_resume_keeps_e1_epoch_and_sends_e2`、`publish_waits_for_ack_holds_until_ack_or_need_full`，以及 reliable interest 两客户端认证、A 逐包读取并 ACK、B 移动确认和 `full`/`delta` 视图变化。

### T5-CORE

先执行 `ctest -N`，精确列出 8 项（exit 0），再运行：

```bash
ctest --test-dir build-branch-equivalence --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_assets|test_core_app_baker_diagnostics|test_core_app_checkout_attributes|test_core_app_checkout_attributes_dangling|test_core_app_contract_compat|test_core_app_ctest_config_contract|test_ci_image_fix2|test_rollback_input_contract)$'
```

exit 0；**8 PASS、0 SKIP、0 FAIL、0 Not Run**，总测试时间 149.08 秒。`test_core_app_assets` 内部 24/24；checkout 验证 12 个正式资产，dangling `.git` 三条路径均 fail-closed；compat 和真实 nested CTest 配置合同均 PASS。CTest config 的 `intentional_no_nm` 正合同故意固定 `CMAKE_NM=FALSE`，nested symbol scan 因此产生一次设计的 `UNVERIFIED`/skip 并验证其成功转发；外层测试及 archived nested CTest 均 PASS，这不是宿主工具缺失、配置失败或本集合的顶层 SKIP。

## 第一批最终本地门禁（2026-12-04）

被测代码为 `cbb2663747eb36160f6347167f3e4bfe1db71c73`，全分支总审及修复后的限定复审均通过。

- 普通非图形/非 fuzz/非 GPU/非音频设备：**531 selected、527 PASS、4 documented SKIP、0 FAIL、0 意外 Not Run**，303.21 秒。跳过仅为 D3D12 依赖门和三个 Core App nm 工具能力合同。
- 完整 fuzz 标签：**32/32 PASS**，6.91 秒。
- 独立 ASan+UBSan+leak focused：**13/13 PASS**，0.61 秒，无 sanitizer 报告。
- Clang libFuzzer 50000 次：**1/1 PASS**，2.20 秒。
- structured 4000/41：`ok=61 nofind=80 invalid=3394 overload=465`；wrapper 同时检查进程退出码、完整输出、四类非零及计数总和，late-exit 与 missing-category 负例均拒绝。

本批结果不将 Linux 证据扩展为原生 Windows/macOS、实体 Cocoa GL、D3D12/WARP、QNX 或跨机 PASS。工具 PAL、QNX P5–P10 和实体平台事项继续保持后续计划或 NOT RUN。

## 第一批远端 CI 与退役收据（2026-12-04）

最终主分支代码 `7bc69a2ea75824a8395a25eeb64ce569234a5dc3`：主 CI run `47228004294` success（25 success＋3 条件跳过），Windows D3D12 run `47228003952` success，Proton run `47230173930` success。初版 Windows 目录 `set_mtime` 失败已由测试夹具的 Win32 `SetFileTime` 修复闭环；生产 PAL 未改。QUIC run `47223863577` 因私有依赖不可用，四个场景均未执行，只记 UNAVAILABLE。

本地已删除两个 Core App 临时分支、`cry-integration`、World AOI 文档分支和旧窗口修复分支；远端已删除两个 Core App 临时分支及两个 macOS 历史分支。三个未提交现场均在移除前核对归档补丁 SHA-256。工具 PAL、QNX P5–P10 和实体平台边界不因本批清理而消失。

## 工具 PAL Task 5 本地最终门禁（2026-12-04）

本节更新前述 PAL `PLANNED` 占位和第一批的历史“后续计划”描述；它不表示远端 CI、merge 或退役已经完成。

- 被测 BASE：`87d921730c1a658682894f9a80697f1c3bc49313`。`4a137307` / `2ce714d5` 的有效意图已分别由当前共享大小查询、原子输出、流式 PAL/递归 walker、orphan/内容验证及测试补强重实现；提交映射见上方两行。
- 九项要求变异均被对应 roundtrip/write_failure/PAL/walker 运行时测试捕获，成功构建后才 RED；每项恢复后 blob/SHA-256/diff 一致并同组 GREEN。没有漏检、编译失败冒充 RED 或变异提交。
- normal、ASan `detect_leaks=1`、UBSan `halt_on_error` focused 各 **4/4 PASS**，三独立运行 12/12，无 sanitizer 报告；普通 PAL 20/20、walker 5/5。
- 完整普通 engine 构建成功；`-LE 'graphics|fuzz|gpu|audio_device'` 为 **502 registered、489 selected、485 PASS、4 documented SKIP、0 FAIL、0 unexpected Not Run**，147.67 秒。四项 skip 与上一批同类门禁一致：D3D12 依赖门及三个 Core App NM 能力合同。
- 旧直接写输出、旧 walker 错误忽略和不安全特殊文件行为不移植。`TOOL_RUNNER` 和 ARM64 QEMU 条件构建/选择保留，本 Task 5 未新跑 ARM；原生 Windows MSVC/Clang ASan/MinGW、junction、文件链接权限均为 **NOT RUN**。
- **4GiB 总偏移未动态覆盖**，不得由小文件或 RLIMIT 测试推断。**OPEN/ENUM/stat 进一步 fail-closed 保持 OPEN**：packer 的 OPEN/ENUM/分类/大小查询失败仍可静默跳过，verify 的 ENUM/分类失败仍不传播；该限制在后续独立项目及任何分支退役后都必须保留。

本地未 push、未 merge、未删除 `feat/platform-abstraction`。控制器仍须取得原生 Windows focused 和全分支评审结果，之后才按总设计执行普通合入、实际 CI 记录和退役；QNX 分支门禁不被本节替代。

## 工具 PAL 合入与 `feat/platform-abstraction` 退役（2026-12-05）

- 原生 CI 首次 run `47294759682` 暴露三类测试合同错误（旧 CMake 的 `IN_LIST`、macOS `/tmp` 符号链接导致的 1023 字节夹具、Windows 不可创建的 `...` 文件名与错误的空目录假设），由 `e878d654` 修正，详见 `docs/testing/resource_tools_pal.md`“原生 CI 修正”。
- 修正后验证 run `47372887804`：25 success、3 skipped、0 failure；Windows MSVC/Clang/Clang ASan/MinGW 与 macOS Metal/MoltenVK 全部 success。本机普通全套 502 项 0 失败（4 个既有 SKIP）。
- 正式分支 `resource-tools-pal` 以普通 merge 进入 `master`；一次性 workflow 提交 `bbcec2f0` 只存在于已删除的验证分支，未进入主线。
- `4a137307` / `2ce714d5` 的有效意图由 `67f509f5`、`3bba0875`、`1cb427a7`、`7ddcac43`、`85bf24ab`、`e878d654` 重实现，`feat/platform-abstraction` 其余提交已在上表标为 EQUIVALENT/SUPERSEDED/PORT 完成，因此本地与远端历史分支删除。
- 保留限制：**4GiB 总偏移未动态覆盖**；**OPEN/ENUM/stat 进一步 fail-closed 仍为 OPEN**；`test_packer_windows_file_symlink` 实测为 PASS 还是权限 SKIP 未知；Win32 `FindNextFileA` 动态故障注入 NOT RUN。

## QNX P6 合入（2026-12-05）

- `55c4949d8992` 的 Screen/WSI 部分及 `6c3efb7e7853`、`678797648ae3` 中属于 P6 的 Screen 窗口与 Vulkan 配置门部分，已由 `c6b9da64` 与评审修复 `6a2738da` 在主线重实现，并以普通 merge 合入 `master`。
- 证据：本地 normal 全量 509/509（4 个既有 SKIP），ASan/UBSan 相关 24/24；原生 CI run `47384304211` 23 success，run `47388358337` 补齐 macOS MoltenVK 与 iOS success（详见 `docs/qnx_compat.md` §12.y）。
- `feat/qnx-compat` 远端分支继续保留：P7（myui Screen PAL）、P8（post/recovery）、P9（shaderc 与工具链）、P10（收据重写）仍为 PLANNED；真实 QNX SDP/qcc/目标机 NOT RUN。

## QNX P6b 合入（2026-12-05）

- P6 剩余项（输入/关闭来源过滤与外窗句柄释放、项目私有 manager close、resize→WSI、显示器与 DPI、`BREAK_VK_HEADLESS_SURFACE` 显式开关）由 `5f263fee`、`879f1a36`、`20d2279c`、`50be5a06`、`c3186e3a` 与评审修复 `70899431` 重实现，`master` 以 fast-forward 合入。
- 证据：本地 normal 518/518（4 个既有 SKIP），ASan/UBSan focused 27/27；原生 CI run `47402746030` 25 success、3 skipped、0 failure。
- 真实 QNX 仍 NOT RUN；首要目标机核对项是事件 `SCREEN_PROPERTY_WINDOW` 对本窗口是否返回同一句柄（见 `docs/qnx_compat.md` §12.z）。

## QNX P7 本地完成（2026-12-05，分支 `qnx-p7-screen-pal`，未 push/merge）

- `6c3efb7e7853` 的最小 myui Screen PAL 与 `678797648ae3` 中的 P7 部分已由 `84f4846d`、`d561b28c`、`2ea2c40b`、`153337c4` 重实现；GLES/ANGLE、IPC、cursor 仍属 P9，Vulkan post/recovery 属 P8，收据重写属 P10。
- 证据：宿主模拟 focused normal/ASan/UBSan 各 8/8、TSan 3/3，normal 全量 524/524（4 个既有 SKIP）；连接真实 screen 服务的套件与 QNX 交叉编译 NOT RUN（详见 `docs/qnx_compat.md` §13）。
- 独立评审修复（`a99490ac`…`fd32b3c2`，详见 `docs/qnx_compat.md` §13.6）：sim 与 `MYUI_PAL` 解耦（wayland 配置树 0/6→6/6）；QNX 真实服务只注册 runtime/E2E；像素改为 RGBX8888 + `MY_PIXEL_FORMAT_BGRA8888` 并撤回共享 `MY_PIXEL_FORMAT_RGBA8888`（revert `84f4846d`）；外窗句柄释放、SYM/CAP 键盘、标准 manager close subtype 与滚轮取反（后两项同时改 `window_screen.c`）、SOURCE_POSITION、原生事件排空、按 buffer 缺失 damage 恢复。focused（`mypal_screen|myui_screen_e2e|vgcanvas_backend|myui_window_manager|screen_simulated`）normal/ASan/UBSan/TSan 各 10/10。语义基于 Qt QNX 插件源码，目标机 NOT RUN。

## QNX P7 合入（2026-12-05）

- 最小软件 myui Screen PAL 由 `2ea2c40b`、`153337c4` 与评审修复（`a99490ac` 至 `364e7b65`）以及 CI 修正 `e5f7d077` 重实现，以普通 merge 合入 `master`。共享 myr 的 RGBA8888 改动 `84f4846d` 已由 `aa6caa48` 完整回退，共享 myr 文件与主线一致。
- 证据：本地 normal 全量 524/524（4 个既有 SKIP），normal/ASan/UBSan/TSan focused 各 10/10；原生 CI run `47431464166` 25 success、3 skipped、0 failure（首轮 `47428466574` 的两条 macOS 失败为宿主定时精度预算，已改为仅 Linux 强制）。
- 字节序、SYM/CAP、滚轮方向、manager subtype 依据 Qt QNX 插件源码，真实 QNX NOT RUN；GLES/ANGLE、IPC、cursor 属 P9，myui Vulkan 挂载属 P8。

## QNX P8 引擎侧本地完成（2026-12-05，分支 `qnx-p8-vk-screen-post`，未 push/merge）

- `678797648ae3` 中属于 P8 引擎 RHI 的部分（CPU readback→Screen buffer、首帧像素比较、post/enqueue 生命周期、post 失败后的 present 恢复）已由 `78424755`、`a07c93a1`、`ddbaf8d7`、`ba440c4e` 重实现，与主线现有 present damage 实现合并；历史分支的 `UINT64_MAX` 等待未移植，readback fence 等待上限 1 秒。myui Vulkan canvas→Screen 挂载仍为 PLANNED。
- 证据：宿主模拟与编译，详见 `docs/qnx_compat.md` §14；QNX 交叉编译、QNX Vulkan ICD readback、真实 screen 服务下的 post/enqueue NOT RUN。
- 独立评审修复（merge `557975bb` 之后，`ff5b59a0`、`409021f1`、`823dd034`，详见 `docs/qnx_compat.md` §14.6）：每 swapchain image 一个 readback-done semaphore 并经 `VK_RETIRE_PRESENT` 退役；Screen readback 与 `rhi_screenshot` 加 `TRANSFER_WRITE → HOST_READ` 屏障；布局屏障改为 `TRANSFER`、无源访问；只接受 8 位 RGBA/BGRA；`screen_read_window` 失败只跳过首帧校验（最多 3 次）；dequeue `EAGAIN` 跳过 post 并保留 damage；日志按状态变化打印；嵌套构建测试共享 `RESOURCE_LOCK`。post 模块 29/29、纯逻辑 13/13；Vulkan readback 侧只编译未运行。

## QNX P8 引擎侧合入（2026-12-05）

- Vulkan CPU 回读 → Screen post 与 present 恢复（`BREAK_VK_SCREEN_POST=1`，需同时 `BREAK_VK_HEADLESS_SURFACE=1`）由 `78424755`、`a07c93a1`、`ddbaf8d7`、`ba440c4e` 与评审修复 `ff5b59a0`、`409021f1`、`823dd034` 重实现，以普通 merge 合入 `master`；未移植历史 `UINT64_MAX` 等待。
- 证据：本地 normal 全量 528/528（4 个既有 SKIP），宿主真实 Vulkan `ctest -L graphics` 12/12；原生 CI run `47459422337` 25 success、3 skipped、0 failure。
- 真实 QNX Vulkan ICD 回读、Screen post/enqueue 与首帧比较 NOT RUN；myui Vulkan canvas → Screen 挂载仍 PLANNED（P9）。

## QNX P9a 软件 cursor 本地完成（2026-12-05，分支 `qnx-p9-screen-cursor`，未 push/merge）

- 设计规格 §P9 的 cursor 一项：`my_pal_screen_cursor.{h,c}` 与 Screen PAL 的 opt-in 软件 cursor 由 `fcd7b8ee`、`43c873ca` 重实现（cursor 只进 post buffer、shadow 保持干净，damage = 旧 ∪ 新 cursor 矩形，post 失败与 resize 已覆盖）。原生 Screen pointer session/`SCREEN_PROPERTY_CURSOR` 因假服务不模拟而 deferred。
- 证据：focused（`test_screen_cursor` + 七个 `*_sim`）normal/ASan/UBSan/TSan 与 `-DMYUI_PAL=wayland` 树各 8/8，7 个 PAL 变异全被捕获；normal 全量 526/526（4 个既有 SKIP）。详见 `docs/qnx_compat.md` §15。
- 评审修复 `62ce3dd2`…`f84f66fe`（详见 `docs/qnx_compat.md` §15.5）：myui 子项目 Screen 源列表补 `my_pal_screen_cursor.c`（契约 RED→GREEN）、忙 buffer 后由 loop 重试、cursor post 合并与 16 ms 节流、失败应用 post 后的 damage 用例；focused 各树 8/8，12 个变异全捕获，normal 全量 526/526。
- P9 其余项（GLES/ANGLE、IPC、shaderc 与工具链）仍为 PLANNED；真实 QNX NOT RUN。

## QNX P9a 软件光标合入（2026-12-05）

- myui Screen PAL 软件 cursor 由 `fcd7b8ee`、`43c873ca` 与评审修复 `62ce3dd2`、`1f5494ec`、`45e78ae6`、`a2d29311`、`f9acaebe`、`f84f66fe` 重实现，以普通 merge 合入 `master`。
- 证据：本地 normal 全量 530/530（4 个既有 SKIP），ASan/UBSan/TSan focused 各 8/8，12 项变异全部捕获；原生 CI run `47463355319` 25 success、3 skipped、0 failure。
- 原生 Screen pointer session 光标 deferred；P9 其余项（IPC 剪贴板/IME 测试服务、GLES/ANGLE、offscreen Vulkan canvas→LCD、TLS/ASan 兼容层、AArch64 QEMU 与部署、工具链固定版本）仍 PLANNED；真实 QNX NOT RUN。

## QNX P9b 剪贴板/IME 测试 IPC 本地完成（2026-12-05，分支 `qnx-p9b-screen-ipc`，未 push/merge）

- 设计规格 §P9 的“应用级 Unix-socket clipboard/IME 测试服务”：`my_pal_screen_ipc.{h,c}` 由 `ef800952` 选择性重实现（参考 `origin/feat/qnx-compat`，未 merge/cherry-pick）。显式 opt-in、只用 AF_UNIX 的应用内测试服务；不是 OS 剪贴板/系统 IME，不监听网络，不承诺认证或加密。Screen PAL 不使用它，P7 的进程内剪贴板与非原生 IME 不变；`test_myr_dependency_config` 断言它不进入 `mypal`/`myui_core` 源列表。
- 证据：`test_mypal_screen_ipc` 19/19（链接失败 RED→GREEN），22 个安全/健壮性变异全部捕获；focused（`screen_ipc|mypal_screen|screen_cursor|myr_dependency`）normal/ASan/UBSan/TSan 各 9/9，TSan 整套连跑 20/20；spawn 子进程用例在 TSan 下显式 SKIP。zig 编译 aarch64/x86_64 macOS、musl、arm64 Linux 通过。详见 `docs/qnx_compat.md` §16。
- 真实 QNX、macOS 原生运行 NOT RUN；PAL 集成 deferred；P9 其余项（GLES/ANGLE、offscreen Vulkan canvas→LCD、TLS/ASan 兼容层、AArch64 QEMU 与部署、工具链固定版本）仍 PLANNED。
- 独立评审修复（`0dad5f36`…`ab367859`，详见 `docs/qnx_compat.md` §16.7）：qcc（`QCC`）下注册；依赖契约覆盖 `set(MYUI_CORE_SOURCES` 与全部 myui 构建文件；server/client 都要求私有父目录（外 uid 用例在 root 拥有的 0700 目录上实际运行）并核对对端 uid；`SO_NOSIGPIPE` 只在 Apple 必需；HELLO 1 秒宽限、半关闭排空、反压、poll 失败快速失败、Linux `accept4`/`pipe2`、spawn 用例改为独立 ctest SKIP。focused 四树各 10/10，TSan 连跑 20/20，32 个变异全部捕获，normal 全量 532/532（4 个既有 SKIP）。§0 行改为“已实现 / HOST SIM（Linux 实际运行真实 socket）+ COMPILED（macOS）”。

## QNX P9b 剪贴板/IME 测试服务合入（2026-12-05）

- 应用级 Unix-socket 剪贴板/IME 测试服务由 `ef800952` 与评审修复 `0dad5f36`、`0c57e805`、`84a7edb9`、`37a35c80`、`a33f35b9`、`6b88ebdb`、`ab367859` 重实现，以普通 merge 合入 `master`；未接入 PAL，契约禁止其进入任何 myui 源文件列表。
- 证据：本地 normal 全量 532/532（4 个既有 SKIP），normal/ASan/UBSan/TSan focused 各 10/10，TSan 20 次重复 20/20，32 项变异全部捕获；原生 CI run `47512826601` 25 success、3 skipped、0 failure（含原生 macOS 实际运行）。
- 非目标：认证、机密性、跨用户访问控制、系统 IME。真实 QNX（含 `SO_PEERCRED`/`getpeereid` 可用性）NOT RUN。

## QNX P9c offscreen Vulkan canvas→Screen LCD 本地完成（2026-12-05，分支 `qnx-p9c-vk-lcd`，未 push/merge）

- 设计规格 §P9 的“offscreen Vulkan canvas→LCD”（即 P8 的 myui Vulkan canvas→Screen 挂载）：`af21adc8`（纯逻辑 helper `my_window_vk_lcd.{h,c}`，并入引擎与 myui 子项目源列表）、`436170da`（offscreen begin/end/readback fence 等待上限 1 秒，readback 资源持久化）、`0218aad9`（Screen PAL 注册 0 扩展 Vulkan provider）、`f7322365`（`my_window_enable_gpu(MY_GPU_VULKAN)` 的 offscreen→lcd 挂载）。
- 证据：每项 RED→GREEN 与 4 个变异门见 `docs/qnx_compat.md` §17；宿主真实 Vulkan（Intel Mesa、NVIDIA RTX A5000、lavapipe）像素比较内部 0 不一致、边缘平均差 5；focused normal/ASan/UBSan 各 13/13，`-DMYUI_PAL=wayland` 树 11/11，`ctest -L graphics` 13/13，normal 全量 533/533（4 个既有 SKIP）。
- 真实 QNX Vulkan ICD、真实 screen 服务下的挂载、QNX 交叉编译 NOT RUN。
- 评审修复 `0942a99b`、`4f37d666`（合入 master `486ac29b` 之后，详见 `docs/qnx_compat.md` §17.7）：运行时设备失败回退软件 canvas（一次日志）、超时路径在真实 GPU 上经注入与 0 ns 上限运行（含 readback 在途时销毁/resize）、provider 0 扩展契约写入 `my_pal.h`、Screen PAL 在 provider 注册失败时仍可创建、lcd 拷贝失败保留 damage、逻辑 damage 缩放到 drawable 像素、边缘容差 48→16。三驱动 + validation（含同步校验）`ctest -L graphics` 各 13/13、0 VUID；focused normal 17/17、ASan/UBSan 各 15/15，wayland 树 13/13，normal 全量 535/535（4 个既有 SKIP）。

## QNX P9c 离屏 Vulkan canvas→Screen LCD 合入（2026-12-05）

- 由 `af21adc8`、`436170da`、`0218aad9`、`f7322365` 与评审修复 `0942a99b`、`4f37d666` 重实现，以普通 merge 合入 `master`；显式 `my_window_enable_gpu(MY_GPU_VULKAN)`，无设备或运行期设备丢失时回退软件画布。
- 证据：本地 normal 全量 535/535（4 个既有 SKIP），宿主三驱动真实 Vulkan 像素比对与 Khronos 同步验证 0 冒险；原生 CI run `47522269079` 25 success、3 skipped、0 failure。
- 已知限制：回读仍拷贝整帧；GPU 画布在缩放≠1 时路径填充错误的既有缺陷已于 2026-12-05 修复（`docs/qnx_compat.md` §17.9）；真实 QNX Vulkan ICD 与真实设备丢失 NOT RUN。

## QNX 当前汇总（2026-12-05，主线 `19f08b14`）

上面按日期追加的各节是当时的状态快照，其中“仍 PLANNED”的说法已被后续合入取代；当前能力与证据以 `docs/qnx_compat.md` §0 为准。

- **已在主线重实现并经原生 CI 验证**：P5、P6、P6b、P7、P8 引擎侧、P9a 软件光标、P9b 剪贴板/IME 测试服务、P9c 离屏 Vulkan canvas→Screen LCD、P10 能力矩阵，以及 GPU canvas 路径填充缩放修复。证据等级为 HOST SIM / COMPILED，没有一项是当前主线的 TARGET。
- **DEFERRED**：原生 Screen pointer session 光标（假 SDK 未建模，无法如实测试）。
- **BLOCKED（缺外部条件）**：GLES/ANGLE（需 ANGLE 源码与 QNX EGL）、QNX TLS/ASan 兼容层（依赖 QNX 8.0 x86_64 私有 TLS ABI，源码以 `#error` 限定该平台）、AArch64 QEMU 与部署脚本、shaderc/SwiftShader/ANGLE 固定版本可重放构建、当前主线的 SDP 交叉编译与目标机收据（§0.1）。本机没有 QNX SDP、QNX 目标机或 ANGLE 源码。
- `origin/feat/qnx-compat` 继续保留：其中 BLOCKED 项的历史实现仍是唯一参考，取得 SDP 与目标机后需要据此重实现。

## 资源工具 fail-closed 收口（2026-12-05）

- 上文“工具 PAL 合入”中保留的两项限制已关闭：**4GiB 上限现有动态覆盖**（稀疏文件，单文件超 4GiB 与条目起始偏移超 4GiB 均在写出前 abort）；**OPEN/ENUM/stat 失败现在全部 fail-closed**（packer abort 且保留旧输出，verify_pak 失败）。详见 `docs/testing/resource_tools_pal.md`“遍历与大小失败全部 fail-closed，4GiB 动态覆盖”。
- 仍保留：`test_packer_windows_file_symlink` 实测为 PASS 还是权限 SKIP 未知；Win32 `FindNextFileA` 动态故障注入 NOT RUN；Windows 上新测试只跑缺失输入场景。
- 原生 CI run `47532474452`：25 success、3 skipped、0 failure；本机普通全套 536 项 0 失败（4 个既有 SKIP）。
- Win32 `FindNextFileA` 动态故障注入已由 `test_platform_fs_win32_faults` 关闭，原生 RED/GREEN 见 `docs/testing/resource_tools_pal.md`“Win32 `FindNextFileA` 故障注入”。
- `test_packer_windows_file_symlink` 在四条 Windows headless lane 均实测 **Passed**，不是权限 SKIP：Clang 与 Clang ASan 见 run `47540855284`，MSVC 与 MinGW 见 run `47543535941`。
