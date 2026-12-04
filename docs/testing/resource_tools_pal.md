# packer / verify_pak PAL 行为基线

## 性质与范围

本文件记录 `test_packer_roundtrip`、`test_packer_write_failure` 与原生 Windows 专用的 `test_packer_windows_file_symlink` 对现有工具行为的 characterization 约束、Task 2 复用 `platform_file_size` 的纯重构验证，以及 Task 3 收口 `PlatformAtomicWriter` 带来的 0600 权限安全收紧和持久化语义。Task 1 在建立回归时没有修改 `engine/tools/packer.c` 或 `engine/tools/verify_pak.c`；Task 2 只迁移大小查询与 orphan 源文件分类，不定义新行为，也不迁移 `scan_dir` / `verify_dir`。Task 3 不是纯重构。

Task 1 BASE 为 `a5cc340afc3ea689ddcb61968bf5f4e76778c668`，Task 2 BASE 为 `b6fa28d2f5beb1f608e94f8d3f637cc13f5d625f`，Task 3 BASE 为 `67f509f50319be9d799fba8117c0833c82457181`。既有普通全套选择基线为 **487 selected、483 PASS、4 documented SKIP、0 FAIL**；这是 Task 1 开始时的已知基线，不是这些任务重新运行全套得到的结果，也不与下方的聚焦结果混算。

## 固定的行为

- 目录输入递归三层，但任何以 `.` 开头的文件或目录及其子树都跳过。`.hidden-file`、`sub/.hidden-file` 和 `.hidden-dir/secret` 不进入 pak；显式传入隐藏文件时仍以其 basename 打包并可 roundtrip。
- POSIX 链接跟随后的精确集合为 7 项：`a.txt`、`sub/b.lua`、`sub/deeper/c.bin`、`real.bin`、`file_link`、`dir_link/b.lua`、`dir_link/deeper/c.bin`。fresh verify 与 orphan 扫描均接受这些路径；删除 `sub/b.lua` 后同时报告普通路径和 `dir_link/b.lua` orphan。
- 既有 orphan、内容变化、重复 pak name、4097 项溢出及 OLD 输出保留合同继续执行。
- POSIX 绝对输入路径超过 260 字节时 packer 非零退出，已有输出逐字节保持 `OLD`，不存在 `<output>.tmp*`。
- 最终输出路径是已有目录时替换失败，目录条目及 sentinel 内容不变，临时文件清理。
- 原生 POSIX 写失败夹具在子进程中忽略 `SIGXFSZ`、把 `RLIMIT_FSIZE` 设为 64 字节并 `execv` 真实 packer。父进程通过 pipe 捕获 stderr，显式拒绝 signal/setrlimit/dup2/exec 的保留退出码 120/121/122/127。packer 必须正常地非零退出而不是信号死亡，stderr 必须包含实际 payload 写失败的 `failed to write data` 诊断，旧输出保持 `OLD`，且不留下任何 `limited.pak.tmp*`。

roundtrip 继续通过 `TOOL_RUNNER` 使用 `CMAKE_CROSSCOMPILING_EMULATOR`。写失败 helper 仅在 `UNIX AND NOT CMAKE_CROSSCOMPILING` 时构建和注册，交叉 QEMU 不被当作宿主资源限制注入证据。

原生 Windows 的 roundtrip 使用 `mklink /J` 执行 mandatory 目录 junction 递归合同，精确集合为 6 项，不再尝试文件链接；junction 创建失败仍使测试失败。文件符号链接由仅在 `WIN32 AND NOT CMAKE_CROSSCOMPILING` 注册的 `test_packer_windows_file_symlink` 独立验证，成功时精确验证 `real.bin` 与 `file_link` 两项。只有创建错误明确包含权限/策略信息（`A required privilege is not held`、`privilege` 或独立错误码 1314）才输出一次 `PACKER_WINDOWS_FILE_SYMLINK_PRIVILEGE_SKIP`；CTest 以 `SKIP_RETURN_CODE=77` 和该 token 的 `SKIP_REGULAR_EXPRESSION` 记为 Skipped。CMake 3.28 走 token + FATAL_ERROR 回退，不依赖 `cmake_language(EXIT)`；所有非权限创建错误均为 FAIL。非原生 Windows 不注册该测试，也不会用 POSIX 链接结果替代。

## 实际验证（2026-12-04）

环境：Linux x86_64，原生 Debug，OpenGL 配置，构建目录 `build-tools-pal-normal`。

```bash
cmake -S engine -B build-tools-pal-normal -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_RHI_BACKEND=opengl
cmake --build build-tools-pal-normal --parallel 3 --target \
  packer verify_pak test_packer_write_failure
ctest --test-dir build-tools-pal-normal --output-on-failure --no-tests=error -j3 \
  -R '^(test_packer_roundtrip|test_packer_write_failure)$'
```

结果：**2 selected、2 PASS、0 FAIL、0 SKIP**。另一次 `-V` 运行确认：

- POSIX 文件和目录符号链接：RUN，精确 7 项。
- POSIX 长绝对输入路径：RUN，实际 399 字节。
- 真实 packer 在资源限制下报告 `failed to write data`；helper 捕获并确认该 payload 诊断、非零正常退出、OLD 保留和无 tmp 残留。
- round1 负向证明：修复前不存在的 packer 与 `/bin/false` 都曾被误判 PASS；修复后分别因保留退出码 127 和缺少 payload 诊断被拒绝，真实 packer 仍 PASS。
- Linux `ctest -N -R packer` 仅列出 roundtrip 与 write_failure 两项，Windows 独立测试未注册。
- Windows junction：NOT RUN（无原生 Windows 环境）。
- Windows 独立文件符号链接测试：NOT RUN，等待原生 Windows CI；本机没有权限 SKIP 或其他分支的实测结果。
- 交叉编译写失败 helper：NOT RUN（按注册条件排除）。

这些 NOT RUN 是平台边界记录，不计入聚焦 CTest 的 PASS 或 SKIP。

## 变异敏感性与恢复

初始交付及 round1 评审修正后均执行了该变异：临时把 `engine/tools/packer.c` 的 4 处 `stat(` 改为 `lstat(`；为在严格 C11 下取得 `lstat` 原型，变异期间同时定义 `_POSIX_C_SOURCE=200809L`。重建后 `test_packer_roundtrip` 按预期 RED：pak 仅含 4 项，`file_link`、`dir_link/b.lua` 和 `dir_link/deeper/c.bin` 均无法从 pak 打开。

恢复全部临时改动后，源文件 blob hash 与变异前同为 `b7748be91d7d4ccbdb17609c6486c3a9c6cd0c8d`，`git diff --exit-code -- engine/tools/packer.c` 通过。重新构建后的聚焦测试恢复 **2/2 PASS**；变异没有进入提交。

## Task 2 纯重构与变异（2026-12-04）

`packer` 改为使用 `<core/types.h>` 与 `platform_file_size`，删除本地整数 typedef 和 `get_file_size`。绝对输入路径的 260 字节检查位于 PAL 调用之前，查询失败不能抢先静默跳过长路径并绕过 `g_path_error`。`verify_pak` 的磁盘大小查询及 orphan 源文件分类均复用同一 API；POSIX 仍通过 `stat` 跟随链接并要求普通文件，Win32 仍接受非目录。64 KiB 内容比较、`vfs_enumerate_pak` 计数、递归扫描和既有错误策略未迁移或改写。

两个工具都在各自 target 中显式编译 `src/platform/platform_fs.c` 并设置 src include；没有链接整个 `engine`。迁移前先跑 Task 1 回归，结果 **2 selected、2 PASS、0 FAIL**。迁移后及变异恢复后均执行：

```bash
cmake -S engine -B build-tools-pal-normal -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_RHI_BACKEND=opengl
cmake --build build-tools-pal-normal --parallel 3 --target \
  packer verify_pak test_packer_write_failure test_platform_fs_write
ctest --test-dir build-tools-pal-normal --output-on-failure --no-tests=error -j3 \
  -R '^(test_packer_roundtrip|test_packer_write_failure|test_platform_fs_write)$'
```

两次 GREEN 均为 **3 selected、3 PASS、0 FAIL、0 SKIP**。迁移前与迁移后各 configure 一次；恢复后重建四个 target 并重跑同一 CTest 选择。

最终有效变异临时修改 POSIX `platform_file_size`：超过 PAL path capacity 或 `stat` 失败时错误返回 `true`，即丢弃查询失败状态。重建后 **3 selected、2 expected FAIL、1 PASS**：`test_packer_roundtrip` 因 verify 接受缺失源文件而 RED；`test_platform_fs_write` 内部 **12 total、9 passed、3 failed**，明确命中 dangling link、missing file 和 `long_path` 三处断言；`test_packer_write_failure` 仍 PASS。该 RED 是迁移完成后的测试敏感性证明，不是为新行为伪造的测试先行失败。

变异前 `platform_fs.c` blob hash 为 `45b9be1f182cddd95bdcfca5bd4f9958a4a0a553`，逐字恢复后相同，`git diff --exit-code -- engine/src/platform/platform_fs.c` 为空；`packer.c` / `verify_pak.c` hash 也分别保持 `043b46cf5fd1ddca96b5a6d4b58d78d9c17dc5e6` / `63613f121bfabca5a7229392ef30d1596a0b406a`。变异未进入产品提交；恢复重建后的聚焦测试为 3/3 PASS。

本机证据仍限于 Linux native POSIX；原生 Windows junction、文件链接权限分支和 Win32 非目录运行为 **NOT RUN**，不由 POSIX 结果替代。

## Task 3：原子输出与 0600 安全收紧（2026-12-04）

### 真实行为 RED

Task 3 从 `67f509f50319be9d799fba8117c0833c82457181` 开始，Task 1/2 提交均保留。未修改产品代码前先 configure、构建四个 target 并运行三项聚焦 CTest，结果为 **3 selected、3 PASS、0 FAIL、0 SKIP**。

随后在独立 scratch 目录中实际执行旧 packer，子进程设置 `umask 022`，用 `stat -c %a` 读取新输出：

```bash
umask 022
./build-tools-pal-normal/packer <scratch>/out.pak <scratch>/src/empty.bin
stat -c '%a' <scratch>/out.pak
# 644；新合同要求 600
```

把同一行为加入 roundtrip 后，在旧 packer 上单独运行 `test_packer_roundtrip` 得到真实 **RED**：实际模式字符串为 `-rw-r--r--`，测试明确报告 `fresh pak under umask 022 must be POSIX 0600`。因此本任务包含从 0644 到 0600 的明确安全收紧，不声称纯重构。

### 输出收口与持久化边界

`packer` 的 header、entry table、name table 与 payload 全部改用 `PlatformAtomicWriter`。`write_file_data` 的输出参数为 `PlatformAtomicWriter *`；Windows 输入仍使用 mmap，POSIX 输入仍按 64 KiB `fread` 分块。任一 writer write 返回 false 都立即走 abort；payload 路径在返回主函数 abort 前先关闭 mmap/文件输入资源。open 使用 diagnostic 形式，诊断记录首个 PAL 错误步骤，并在临时名已分配时包含实际临时路径。

输出仍先经过历史 `MAX_PATH_LEN + 8`（268 字节）临时路径容量检查，但以 `.tmpXXXXXX` 计算所需空间，PAL 的更大路径容量不会放宽工具合同。实际临时文件由 PAL 在同目录唯一创建，不再是固定 `output.pak.tmp`。roundtrip 继续用 `${output}.tmp*` glob，RLIMIT helper 继续以 `limited.pak.tmp` 前缀扫描，二者都覆盖唯一后缀并拒绝所有残留。

commit 使用三态 `commit_status`，writer 在所有 commit 结果下都只消费一次：

- 仅 `PLATFORM_ATOMIC_SUCCESS_DURABLE` 打印 Packed 并返回成功。
- `PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED` 非零退出并明确报告 previous target unchanged。
- `PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN` 非零退出并明确报告目标已 replaced、directory durability unknown；不声称旧目标保留，不二次 abort，也不回滚 rename。

### GREEN、故障注入与变异恢复

实现后及变异恢复后均重建四个 target，并运行：

```bash
cmake --build build-tools-pal-normal --parallel 3 --target \
  packer verify_pak test_packer_write_failure test_platform_fs_write
ctest --test-dir build-tools-pal-normal --output-on-failure --no-tests=error -j3 \
  -R '^(test_packer_roundtrip|test_packer_write_failure|test_platform_fs_write)$'
```

两轮结果均为 **3 selected、3 PASS、0 FAIL、0 SKIP**。其中 roundtrip 实际运行 umask 022 0600、POSIX 链接、长输入路径、扫描前 OLD 保留、已有目录替换失败和 tmp 清理；write_failure 实际运行 RLIMIT_FSIZE、payload 诊断、OLD 保留及 tmp 清理；`test_platform_fs_write` 的 file fsync、rename 和 directory fsync 故障注入继续通过，三态结果及 rename 后新内容可见性由该 PAL 测试验证。

敏感性变异前 `packer.c` blob hash 为 `b820eab15a4924986adc53809d5389981656d64b`。临时把 POSIX payload 的 writer write 返回值丢弃后，`test_packer_write_failure` 按预期 **RED**：PAL 最终在 commit 返回未提交，但 helper 正确拒绝缺少 `failed to write data` payload 诊断的运行。恢复原检查后 blob hash 逐字相同，重建并恢复上述 **3/3 PASS**；变异未进入提交。

本任务没有迁移递归扫描、改变 Task 2 大小查询、修改 PAK 格式或链接整个 engine。Linux native POSIX 为实际运行证据；原生 Windows 的 mmap 输入读取、writer 输出、junction、文件链接及 Win32 commit 分支均为 **NOT RUN**，等待 native Windows CI，不由 POSIX 结果替代。普通全套 487 项基线也未在本任务重跑。
