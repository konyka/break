# 历史分支完成与整合设计

日期：2026-12-04

状态：第一批及 P5 通用正确性已完成实现、独立评审和本地最终矩阵；独立工具 PAL 已完成本地重实现、九项变异与最终矩阵，原生 Windows CI/合入/退役待控制器；P6–P10 仍为后续计划

基线：`origin/master` = `0c8cfb95c2e813489a3a2446504e3899b427912d`

## 1. 背景

当前仓库除 `master` 外还有七个本地分支、六个非主远端分支，以及三个包含未提交修改的工作树。分支年龄、基线和用途差异很大：有些正式修复已经由后续提交接收，有些只保存临时诊断或故意失败的变异，有些仍包含未交付功能。

直接逐个 merge 或 cherry-pick 全部分支会引入以下回归：

- 恢复 Core App reserved-alias 的故意 RED 变异。
- 恢复已被 `_spawnv` 取代的进程启动探针和临时 workflow。
- 恢复已经移除的 X11/GLX 代码。
- 用旧 PAL、网络和工具实现覆盖主线的安全与并发修复。
- 并行引入第二套 World AOI 发布过滤 API。
- 将约 2.3 万行 QNX 差异作为不可审查的单一变更合入。

因此，本设计以“当前有效能力和未完成意图全部得到处理”为完成标准，而不是要求历史分支中的每一行都原样进入主分支。

## 2. 目标与边界

### 2.1 目标

1. 逐项判断所有剩余分支和未提交修改的去向。
2. 对仍有效的功能，基于最新主分支重新实施，并保留 RED→GREEN→重构证据。
3. 对已等价合入或已被取代的内容，记录对应主分支实现和不再移植的原因。
4. 每个子项目完成独立评审、focused 测试、受影响回归矩阵和文档更新后再合入主分支。
5. 有效内容全部处理后，删除冗余本地和远端分支及对应工作树。
6. 所有测试和文档使用实际执行结果，不把条件跳过、静态合同或宿主模拟写成实体平台 PASS。

### 2.2 非目标

- 不恢复 X11/GLX。
- 不恢复故意失败的负对照、一次性诊断插桩或硬编码历史 workflow 哈希的合同。
- 不为了关闭分支而使用强制推送、掩盖失败或跳过冲突。
- 不用进程内剪贴板、测试 IPC、headless surface 或 CPU readback 冒充系统剪贴板、原生 IME、原生 GPU surface 或物理显示验收。
- 不自动扩张为服务发现、多副本、租约/fencing 等与这些分支无关的新项目。

## 3. 分支处置总表

| 分支或工作树 | 审查结论 | 处置 |
| --- | --- | --- |
| `core-app-ci-apfs-red` | 正式修复已在主分支；独有内容包括临时原生验证 lane 和 reserved-alias 故意 RED | 不移植旧实现；验证当前永久合同后退役 |
| `core-app-ci-validation` | Windows 启动、资产、nested CTest、D3D12 gate 和 POSIX Bash 修复已由主分支接收 | 不恢复探针和临时 workflow；验证当前永久合同后退役 |
| `feat/platform-abstraction` | task、网络和 Windows 修复大多已等价；mtime、调用点及 packer/verify_pak PAL 已基于当前主线重实现并完成本地验收 | 不复制旧实现；保留原生 Windows CI 与 OPEN/ENUM/stat fail-closed 后续门禁，再由控制器退役 |
| `feat/qnx-compat` | 含通用正确性修复、Screen/WSI、软件 PAL、Vulkan post 和外部工具链；也含旧接口及 X11 | 拆成多个独立子项目选择性整合 |
| `macos-cocoa-flushbuffer` | 有效补丁已由 `63d7e33b` 接收 | 增加防回退合同；验证后退役 |
| `macos-metal-review` | 与上一分支有效内容相同，主线还接收了扫描 guard | 同上 |
| `final-platform-fixes` | 提交和未提交修改都只涉及 X11 | 不恢复；归档未提交补丁后退役 |
| `cry-integration` | 已提交历史在主分支；六行未提交 CMake 注册了不存在的 structured fuzz 模式 | 完整实现 structured fuzz 后退役 |
| `docs/coreapp-runtime-publish-design` | 未提交 AOI 过滤实现已被主线 `publish_keep`、可靠日志和恢复修复取代 | 验证现有实现；归档旧补丁后退役 |
| `remote-identity-directory` | 代码与主分支相同；工作树保存本地验收记录 | 已完成（2026-12-05）：记录逐字节核对后归入主工作区 `.superpowers/sdd/`，工作树与本地分支已删除；实体平台步骤直接对已验收提交 `git archive` |

“退役”表示不再需要该开发分支，不表示改写公开历史。选择性移植后，分支可以不是主分支祖先；此时必须用提交映射和实际代码/测试证明无遗漏，不能只依赖 `git branch --merged`。

## 4. 子项目划分与顺序

每个子项目均需要自己的实施计划；较大子项目先补充分设计。除共享构建基线外，不将多个独立能力捆成一个提交。

### P0：整合基线与处置证据

1. 固定上述基线和分支 tip，记录本地未提交修改。
2. 在移除工作树前，把需要保留的未提交补丁和本地验收记录保存到忽略的本地归档目录；归档不作为主分支产品源码。
3. 对“已等价”分支运行当前主分支 focused 测试，而不是仅比较提交标题。
4. 在 `docs/testing/` 或对应设计文档追加处置结果，保留历史文档原文并纠正当前状态。

完成条件：每个历史提交均有“已合入、等价、取代、故意不移植或待移植”的归类。

### P1：现有 PAL 收口

以 `engine/src/platform/platform_fs.h/.c` 为唯一文件 PAL 入口，不引入旧的 `platform/file.c` 并行实现。

1. 新增 `platform_file_mtime`：
   - 保留当前脚本 `stat` 跟随符号链接的行为。
   - 返回 Unix 秒；NULL、空路径、超长路径、缺失路径和系统调用失败返回 0。
   - POSIX 与 Win32 使用相同的单位和错误语义，Win32 FILETIME 转换必须检查范围。
2. `engine/src/script/script.c` 删除本地 `stat` helper，迁移到 PAL。
3. 将仍存在的目录创建调用点收口到 `platform_mkdir`，包括现位于 `engine/tests/rhi_oracle.c` 的调用。
4. 对 packer/verify_pak 的 PAL 收口单独制定计划：两者当前已经递归遍历，必须保留现有路径/重名/溢出拒绝、孤儿检测、错误传播和原子替换语义，不在 mtime 子项目中混入递归遍历或链接语义变更。
5. 不引入旧递归 walker，不扩大 `.peer` 或资源包的信任范围。若未来调整递归、隐藏文件或链接行为，另立设计和安全测试。

TDD：mtime API 先因声明/链接缺失而 RED；覆盖普通文件、目录、符号链接、缺失/非法路径、确定性时间戳和脚本重载。已有行为重构使用现有测试作为回归门，并通过变异检查证明测试能捕获破坏，不伪称重构本身具有新行为 RED。

### P2：结构化 checkpoint fuzz

保留未提交 CMake 注册的意图，但在当前主分支完整实现。

1. CLI 明确定义为 `--structured <iterations> <seed>`；普通位置参数和 libFuzzer 入口保持兼容。
2. 未知选项、缺失参数、越界值必须失败，不能回退成普通随机 smoke。
3. 结构化 smoke 与 `LLVMFuzzerCustomMutator` 共用同一个有界变异实现，遵守输出容量。
4. 固定种子可复现；每次运行分别统计 `ok`、`nofind`、`invalid`、`overload`，缺任一类即非零退出。
5. 只有实际达到迭代和覆盖要求后才输出成功标记；CTest 同时检查退出码、覆盖统计和输出。
6. 保留普通随机、分类 corpus replay 和 libFuzzer 三类现有入口。

TDD：先让参数解析、确定性、容量边界、覆盖缺失和成功输出测试失败，再实现共享 mutator。运行 focused fuzz、完整 fuzz 标签及 ASan/UBSan；支持时运行 libFuzzer smoke。

### P3：macOS 呈现防回退

主分支已经包含 `[g_gl_ctx flushBuffer]`、双缓冲和 Apple `m` 链接处理，不重复移植旧提交。

1. 增加 Linux 可运行的 Cocoa explorer 源码合同，要求双缓冲和 `flushBuffer`，拒绝旧 `flush`。
2. 为 `test_no_hidden_gl_fallback` 增加正反夹具：构建目录归档副本被忽略，真实源码违规仍失败。
3. 保留现有 macOS hosted 构建和 Metal 测试；静态合同通过不等于 Cocoa GL 像素已呈现。

TDD：在旧实现变异上证明合同 RED，在当前实现上 GREEN。实体 macOS Cocoa GL 一帧截图或 present 调用验证在主机不可用时保持 NOT RUN。

### P4：World AOI 与 Core App 已等价实现核验

不引入 `publish_filter` 第二套 API。当前 `publish_keep`、Session 回传 target id/tick、重复 OVERLOAD epoch 修复和可靠日志过滤是唯一实现。

1. 运行 World Session、过滤、恢复、loopback、core app transport 和真实双连接场景。
2. 对 clean、ACK-held、active-resume 不重复构建视图的现有行为做回归检查。
3. 记录旧未提交补丁被取代的具体原因，不恢复旧 API 或删除主线后续代码。

仅当现有测试暴露缺口时才另立 RED 修复，不为制造工作而重写已通过实现。

### P5：QNX 通用正确性修复

按行为分别提交，不直接覆盖当前文件：

- `time.c`：绝对 deadline 睡眠、EINTR 续睡、未来时间戳下溢保护；保留当前 Windows checked clock。
- `my_timer.c`：pending 队列单次扫描/压缩，保持取消、嵌套和顺序语义。
- `async_loader.c`：堆容量与最大请求数一致。
- `rhi_gl.c`：depth cubemap 按 cubemap 资源类型销毁；回归测试放在现存非 X11 GL 路径。
- 软件光栅和 chart：极端浮点、插值和尺寸计算 UB 防护。
- QNX crash 线程 ID、信号掩码保存/恢复。
- `lod_skin`、FPS 和日志改动分别评审；无正确性或明确性能证据的部分不自动移植。

每项先建立能在当前主分支失败的测试或可重复变异，再实施最小修复。普通、ASan/UBSan 和适用时 TSan 分开验证。

### P6：QNX 引擎 Screen 与 Vulkan WSI

1. 只修改当前 QNX 构建分支，保持默认 headless、显式 Vulkan 和缺依赖 fail-closed。
2. 移植 Screen 属性检查、资源清理、输入来源过滤、manager close、resize、显示器枚举和 DPI。
3. 合并 `window_screen.c` 时必须保留主线 `InputExtended`、cancel-close 和 title API。
4. 移植 `VK_QNX_screen_surface` ABI、入口分派和显式 headless surface 环境开关。
5. 不复制旧 workflow、explorer 或平台整文件，不恢复任何 X11 token。

测试依次为宿主模拟、交叉编译、QNX 目标和真实 GPU。后两层缺少环境时明确记录依赖与 NOT RUN。

### P7：QNX 最小软件 Screen PAL

先交付不含 ANGLE、IPC、cursor 和 Vulkan mount 的最小闭环：

1. Screen context/window 生命周期与错误清理。
2. RGBA8888 双 buffer、CPU shadow、dirty bounding box。
3. 非阻塞 dequeue/post、`MY_RET_PENDING`、damage 合并与 OOM/resize 恢复。
4. run/quit/post_event/timer/command、wake 合并、嵌套命令、有界批处理和有限 drain。
5. 键盘、Unicode、指针、滚轮和 close。
6. 明确进程内剪贴板与非原生 IME 状态的能力边界。

依次通过 runtime、failures、concurrency、present、E2E 和 stability，再做 QNX ASan/UBSan。宿主无法注册的 QNX-only 测试不得写成已执行。

### P8：QNX Vulkan post 与 present 恢复

1. 将 readback→Screen buffer、首帧像素比较、post/enqueue 生命周期与当前 present-region/damage 实现手工合并。
2. Screen post 失败后仍推进 Vulkan present 生命周期；同时发生 ERROR 与 OUT_OF_DATE 时保留更严重错误。
3. 不移植永久 `UINT64_MAX` 等待；fence/readback 必须有可测试的超时和设备失效处理。
4. resize、damage 保存/合并和 buffer 释放必须有独立回归。

该路径定位为兼容与正确性路径，不以历史 CPU readback 数据宣称硬件性能。

### P9：QNX 可选能力与工具链

每一项独立设计、提交和验收：

- 软件/原生 cursor。
- 应用级 Unix-socket clipboard/IME 测试服务。
- GLES/ANGLE。
- offscreen Vulkan canvas→LCD。
- TLS/ASan 测试兼容层和 cleanup helper。
- AArch64 QEMU、部署脚本及外部补丁。
- shaderc、SwiftShader、ANGLE 固定 revision 和可重放构建。

测试 IPC 不升级为未经设计的公网服务，不承诺认证、加密或系统 IME。私有 TLS ABI interpose 只能显式 opt-in，不作为通用 runtime 修复。外部补丁只在一次性外部 checkout 应用，不能修改用户已有依赖树。

### P10：QNX 文档与外部验收

按当前提交重写实际能力矩阵，保留历史记录但纠正“已合并”等过期状态。每个收据记录源码提交、架构、SDP、命令、日志和退出码。

真实 QNX SDK、物理 Screen/HID/显示器、支持 `VK_QNX_screen_surface` 的 ICD、validation layer 或 AArch64 目标不可用时，相应任务保持 blocked 或 NOT RUN。宿主全绿不能关闭这些验收项。

## 5. 共用工程规则

### 5.1 命名与兼容性

- 新名称沿用当前仓库模块约定，不恢复历史引擎前缀。
- C 代码保持 C11，应用框架维持现有 C++ 标准；本批分支不引入新的语言标准或第三方框架。
- Vulkan 保持默认，OpenGL 保留最终降级和渲染对照；不恢复 X11。
- 新代码不能依赖旧临时 workflow、诊断 API 或已废弃接口。

### 5.2 错误处理

- 平台依赖缺失、非法输入、资源分配失败和超时必须明确返回错误，不能静默成功。
- 资源创建失败按已登记资源逆序清理；重试和恢复必须保持 epoch、buffer、timer 和发布链一致。
- 新 API 的 NULL、空值、长度、溢出和并发所有权规则必须在头文件和测试中固定。

### 5.3 文档

- 不整文件覆盖现有长文档；追加当前日期和提交的验证结果，必要时修正与代码冲突的旧描述。
- 每个子项目更新对应设计、实施状态和测试矩阵。
- 测试收据区分 PASS、FAIL、SKIP、NOT RUN 和 UNAVAILABLE。

## 6. 验证与合入门禁

每个子项目按顺序执行：

1. 从最新 `origin/master` 建立短生命周期工作树。
2. 写能失败的测试并保存 RED 输出。
3. 最小实现使测试 GREEN，再重构并重复 focused 测试。
4. 对重要修复做等效变异或独立代码评审，防止测试只验证实现表面。
5. 运行受影响模块回归；合入前运行当前标准普通全量矩阵。涉及内存或并发时另跑独立 ASan/UBSan 和 TSan 构建。
6. 更新文档和实际收据。
7. 解决与最新主分支的冲突后重跑受影响测试。
8. 合入本地 `master`，验证合入结果，再使用非强制 push 更新远端主分支；不创建 PR。

普通全量结果必须说明注册数、实际执行数、失败数、Not Run 和条件跳过。既有环境性跳过不能改写成 PASS，已知第三方 TSan 限制不能被 focused TSan 结果替代。

## 7. 分支清理门禁

只有满足以下条件才删除分支：

- 所有有效提交已通过 merge、cherry-pick 或基于当前主分支的重实现进入主分支；或
- 每个剩余差异都有明确、经过复核的等价/取代/故意不移植记录；
- 当前主分支 focused 和受影响回归已通过；
- 未提交修改已经整合，或已保存到本地忽略归档且总设计允许退役；
- 工作树没有未归档修改，远端删除使用普通 `git push origin --delete`，不强推。

清理后再次执行 `fetch --prune`，核对本地和远端分支、工作树、主工作树状态及 `HEAD == origin/master`。

## 8. 外部依赖与完成定义

当前已确认没有可用的实体 macOS/Windows 双向测试主机；QNX SDP、qcc/q++ 和 QNX 目标环境也未提供。因此：

- 可以完成并合入宿主可实现、可测试且由现有 CI 覆盖的内容。
- hosted macOS/Windows CI 可以提供其真实 runner 证据，但不能替代指定实体矩阵。
- QNX 交叉、目标和物理 GPU 验收在依赖可用前不能宣称完成。
- 如果外部依赖仍不可用，最终报告必须明确剩余阻塞项；不能为了宣称“全部分支完成”而降低验收标准。

本任务只有在所有有效分支内容均已处理、可在现有环境完成的测试全部通过、文档同步、主分支推送完成且冗余分支清理完成后才可标记完成。实体平台验收若仍是原始目标的必需部分，则原始目标继续保持 blocked。

## 9. Task 1 证据固定记录（2026-12-04）

Task 1 在执行工作树基线 `0d6c3167c2ea1a003ce1e108052f6538436be1b9` 上完成证据归档；本设计的提交范围基线 `origin/master` 仍为 `0c8cfb95c2e813489a3a2446504e3899b427912d`。逐提交分类、主线对应和 focused 测试状态见[历史分支完成与整合矩阵](../../testing/branch_completion_matrix.md)。

三个源工作树只执行了 `git diff --binary`，未应用、暂存或清理其修改。归档位于主检出的 `.superpowers/branch-retirement/2026-12-04/`：

- `runtime-world-session.patch`：12185 字节，对应 `docs/coreapp-runtime-publish-design` HEAD `a7b1ae43dd74` 的未提交 World Session 修改。
- `checkpoint-structured-registration.patch`：1099 字节，对应 `cry-integration` HEAD `e07574b69959` 的未提交 CMake 注册。
- `superseded-platform-window.patch`：17443 字节，对应 `final-platform-fixes` HEAD `bfd680580f42` 的未提交 X11 修改。

矩阵覆盖 Step 2 的 59/59 个分支/提交输出，并单列 QNX 五个已合入祖先提交、`cry-integration` 祖先 tip、三个未提交现场和本地 `remote-identity-directory`。本任务只执行 Git 静态检查和文档检查；所有产品测试保持 `NOT RUN`，QNX 与独立工具 PAL 后续项保持 `PLANNED`，不得据此宣称实体平台或产品测试 PASS。

P1 第 4 项的工具事实保持不变：packer/verify_pak 当前均递归遍历，PAL 收口另立计划，并保留现有路径校验、重名/溢出拒绝、孤儿检测、错误传播和原子替换语义。Task 1 未修改产品代码，未恢复 X11/GLX、故意 RED 或临时 probe/workflow。

## 10. 工具 PAL 本地完成状态与剩余门禁（2026-12-04）

P1 第 4 项现已由独立计划完成本地重实现：旧 `4a137307` 映射到 `67f509f5`（共享大小查询）、`3bba0875`（原子输出）、`1cb427a7`（共享递归 walker）和 `7ddcac43`（覆盖补强）；旧 `2ce714d5` 映射到共享大小查询、walker、orphan/内容校验及精确 PATH 回归。测试基线提交 `ff0b3d10`、`b6fa28d2` 保留。旧直接写输出、忽略 walker 错误和不安全特殊文件行为不移植，也不恢复旧 `platform/file.*`。

Task 5 在 BASE `87d921730c1a658682894f9a80697f1c3bc49313` 上实际完成九项运行时 RED/逐字恢复 GREEN；normal、ASan+leak、UBSan focused 各 4/4，普通完整 engine 构建及排除矩阵为 **502 registered、489 selected、485 PASS、4 documented SKIP、0 FAIL、0 unexpected Not Run**。普通直接 PAL/walker 为 20/20、5/5，详细命令、数量和 hash 见 `docs/testing/resource_tools_pal.md`。

这仍不是整个历史分支目标的完成声明，以下门禁继续有效：

1. 原生 Windows MSVC `/W4 /WX`、Clang ASan、MinGW 及 junction/文件链接条件测试必须由控制器在实际 Windows CI 运行；本机结果为 NOT RUN。仅交叉编译不能关闭验收。
2. `TOOL_RUNNER` 与 ARM64 QEMU 构建/roundtrip 选择保留；本 Task 5 未产生新的 ARM 运行收据。
3. **4GiB 总偏移未动态覆盖**，现有小文件和 RLIMIT 写失败测试不构成该 guard 的运行证据。
4. **OPEN/ENUM/stat 进一步 fail-closed 保持 OPEN。** packer 的目录 OPEN/ENUM、路径分类/大小查询失败仍可能按历史策略静默跳过；verify 的 ENUM/分类失败仍不传播。若另立收紧项目，必须保留本段和分支矩阵记录，不能因删除历史分支而丢失。
5. 本任务没有 push、普通 merge 或删除本地/远端 `feat/platform-abstraction`。控制器须在原生 Windows focused、全分支评审和合入结果满足门禁后执行这些步骤；QNX 分支与工具 PAL 的退役仍互不替代。
