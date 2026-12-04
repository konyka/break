# packer / verify_pak PAL 行为基线

## 性质与范围

本文件记录 `test_packer_roundtrip`、`test_packer_write_failure` 与原生 Windows 专用的 `test_packer_windows_file_symlink` 对现有工具行为的 characterization 约束，以及 Task 2 复用 `platform_file_size` 的纯重构验证。Task 1 在建立回归时没有修改 `engine/tools/packer.c` 或 `engine/tools/verify_pak.c`；Task 2 只迁移大小查询与 orphan 源文件分类，不定义新行为，也不迁移 `scan_dir` / `verify_dir`。

Task 1 BASE 为 `a5cc340afc3ea689ddcb61968bf5f4e76778c668`，Task 2 BASE 为 `b6fa28d2f5beb1f608e94f8d3f637cc13f5d625f`。既有普通全套选择基线为 **487 selected、483 PASS、4 documented SKIP、0 FAIL**；这是 Task 1 开始时的已知基线，不是这两个任务重新运行全套得到的结果，也不与下方的聚焦结果混算。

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
