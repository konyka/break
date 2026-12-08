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

原生 Windows 的 roundtrip 使用 `mklink /J` 执行 mandatory 目录 junction 递归合同，精确集合为 6 项，不再尝试文件链接；junction 创建失败仍使测试失败。文件符号链接由仅在 `WIN32 AND NOT CMAKE_CROSSCOMPILING` 注册的 `test_packer_windows_file_symlink` 独立验证，成功时精确验证 `real.bin` 与 `file_link` 两项均为 **12 bytes**；初次 verify 后把目标从 `linked bytes` 改为同长度的 `linked BYTES`，要求两项 verify 都因 content mismatch 失败，然后清理工作目录。只有创建错误明确包含权限/策略信息（`A required privilege is not held`、`privilege` 或独立错误码 1314）才输出一次 `PACKER_WINDOWS_FILE_SYMLINK_PRIVILEGE_SKIP`；CTest 以 `SKIP_RETURN_CODE=77` 和该 token 的 `SKIP_REGULAR_EXPRESSION` 记为 Skipped。CMake 3.28 走 token + FATAL_ERROR 回退，不依赖 `cmake_language(EXIT)`；所有非权限创建错误均为 FAIL。非原生 Windows 不注册该测试，也不会用 POSIX 链接结果替代。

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

## Task 4：流式目录 PAL 与共享递归 walker（2026-12-04）

### API RED / GREEN

Task 4 BASE 为 `3bba0875c906489801ed2eb1dd256e1142767d43`，Task 1–3 的链接跟随、精确条目、0600、原子替换、写失败诊断及 OLD/tmp 合同均保留。先在 `test_platform_fs_write` 中加入新 API 测试而未声明接口，实际构建得到编译 RED：缺少 `platform_path_kind`、`PlatformPathKind`、`PlatformDirReader`、`PlatformDirStatus` 及对应枚举值。实现声明和 POSIX/Win32 分支后，该测试构建并通过；round1 增补直接 open PATH_TOO_LONG 覆盖后，Linux 内部最终为 **20 passed、0 failed**。

`platform_path_kind` 是可信工具输入的即时分类，不是不可信路径的安全认证；分类和之后打开之间仍可能竞争。POSIX 使用 `stat` 跟随文件/目录链接，**POSIX dangling 为 ERROR**，FIFO 等非普通非目录对象为 OTHER。Win32 使用 `GetFileAttributesA` 分类链接自身：存在的非目录项为 REGULAR，目录及 junction 为 DIRECTORY；dangling 链接也可保留该自身分类，目标是否存在由后续打开确定。不可访问/缺失路径和无效参数为 ERROR。1024 字节上限由递归适配器执行，而不是把该分类 API 当作安全边界。

流式 `PlatformDirReader` 不排序、不递归、不分类，保持 OS 顺序，仅排除精确的 `.` 和 `..`，其他 dotfile 照常返回。小输出缓冲返回 `PATH_TOO_LONG` 且当前项已消费，下一次继续后续项；无效 NULL/零容量参数为 ERROR 且不消费。文件、缺失、NULL/空路径 open 失败并清空输出指针；round1 另以 1025 字节纯内存路径直接调用 open，覆盖 walker 无法抵达的 `PATH_TOO_LONG` 分支并断言输出指针清空。close 消耗 reader，`close(NULL)` 为 no-op。POSIX 每次 `readdir` 前清 `errno`；Linux 用链接器 `--wrap=readdir` 注入一次 EIO，确认 ERROR 与 END 可区分，之后恢复真实实现。Win32 明确把 `ERROR_NO_MORE_FILES` 映射 END，其他 `FindNextFileA` 错误映射 ERROR。所有打开/分配失败路径关闭已取得的句柄，ASan/UBSan focused 运行无发现。

空目录在两个平台行为一致：open 成功、next 返回 END。Win32 的 `FindFirstFileA("<dir>/*")` 对空目录仍返回 `.` 与 `..`，reader 跳过这两项后得到 END；只有连 `.`/`..` 都没有的目录（如部分卷根）才得到 `ERROR_FILE_NOT_FOUND` 并使 open 返回 ERROR。最初的合同曾假设 Win32 空目录 open 返回 ERROR，原生 CI run `47294759682` 证明该假设错误（见下文“原生 CI 修正”）。旧 verify 同样基于 `FindFirstFileA`，因此 packer 与 verify 对空目录的行为均未改变。`platform_list_dir` 的 bounded/no-follow 合同及实现均未修改。

### walker RED / GREEN 与路径边界

先提供 `pak_tree.h` 接口和 `test_pak_tree`，target 暂不含实现文件，实际链接得到多处 `undefined reference to pak_tree_walk` RED。随后实现 `pak_tree.c` 并接入测试，最终 Linux 内部 **5 passed、0 failed**。覆盖：

- 三层递归、root/nested dotfile、隐藏目录子树过滤，以及显式 `rel_prefix`。
- POSIX 文件链接、目录链接和 FIFO；Win32 原生 junction 测试分支。
- PATH/OPEN/ENUM callback；ENUM 使用真实 PAL 加 Linux readdir 链接 wrap，故障后再次真实遍历成功。
- 1024 字节容量包含 NUL：1023 字节 directory 可进入 OPEN，1024 字节在 `directory` 拼接处 PATH；真实 POSIX 深树（根目录先经 `realpath` 解析，夹具文件以相对路径创建）中 1023 字节文件路径触发文件 callback，1024 字节路径触发 `full` PATH callback，不截断后误打包。

walker 对每个 `snprintf` 检查负返回值及 `>= capacity`，只递归 DIRECTORY、只对 REGULAR 调用文件 callback，分类失败和 POSIX special-file 当时仍静默跳过（分类失败现报告为 `PAK_TREE_ERROR_STAT`，special file 仍忽略）。工具层继续以 `name[0]=='.'` 过滤；未加入排序、inode 集合或去重，也未改变链接策略。

### packer / verify 错误语义

两个工具已删除各自的 `dirent`/`FindFirstFileA` 扫描分支及重复输入分类，均显式编译 `tools/pak_tree.c` 和 `src/platform/platform_fs.c`。packer Windows mmap 输入、Task 3 原子输出及 commit 三态保持不变。

- packer：PATH 设置 `g_path_error` 并非零退出；OPEN、ENUM、`platform_path_kind`/`platform_file_size` 查询失败当时仍按旧策略静默跳过（已由文末“遍历与大小失败全部 fail-closed”一节收紧）。已有条目溢出、重复名、260 字节绝对输入和 OLD/tmp 保护不变。
- verify：OPEN、PATH 和任一文件打开/查询/大小/内容比较失败使 `all_ok=0`；ENUM 与 stat/分类失败当时仍不传播（已由文末一节收紧）。orphan 扫描行为不变。
- verify 初始 `base_dir`/`rel_prefix` 现在先经 walker 的受检拼接，不再把未检查的 search-pattern/path 截断交给 OS。roundtrip 以 1100 字节路径组件验证非零退出；round1 将断言收紧为精确查找 `FAIL: path too long under '${verify_long_source}'`，与 orphan 扫描的 `FAIL: path too long for pak entry` 完全区分，固定 checked fail-closed，不声称旧版本在该夹具上曾错误返回成功。

round1 变异临时删除 `verify_walk_error` 的整个 PATH 分支，保留 orphan 扫描。`test_packer_roundtrip` 按预期 RED：stderr 仍有 orphan 的 `FAIL: path too long for pak entry '.hidden-file'`，verify 也仍非零，但缺少带完整 `verify_long_source` 的初始 walker 诊断，精确断言因此失败。恢复 PATH 分支后 `verify_pak.c` blob hash 回到 `86121455f6c8bba282782d67061b33c126b36248`，`git diff --exit-code` 通过，roundtrip 恢复 GREEN；变异未进入提交。

### 三配置 focused 验证

环境为 Linux x86_64、Debug、tests ON、OpenGL；normal 使用现有 `/usr/bin/cc`，ASan/UBSan 新目录分别使用 Clang 23.1.6，且互斥设置 sanitizer 选项。构建均 `--parallel 3`，CTest 均 `-j3`：

```bash
CC=clang CXX=clang++ cmake -S engine -B build-tools-pal-asan \
  -DCMAKE_BUILD_TYPE=Debug -DENGINE_BUILD_TESTS=ON \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=OFF
CC=clang CXX=clang++ cmake -S engine -B build-tools-pal-ubsan \
  -DCMAKE_BUILD_TYPE=Debug -DENGINE_BUILD_TESTS=ON \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_ASAN=OFF -DENGINE_USE_UBSAN=ON
for b in build-tools-pal-normal build-tools-pal-asan build-tools-pal-ubsan; do
  cmake --build "$b" --parallel 3 --target \
    packer verify_pak test_platform_fs_write test_pak_tree test_packer_write_failure
  ctest --test-dir "$b" --output-on-failure --no-tests=error -j3 \
    -R '^(test_platform_fs_write|test_pak_tree|test_packer_roundtrip|test_packer_write_failure)$'
done
```

每个配置均为 **4 selected、4 PASS、0 FAIL、0 SKIP**；最终合计为三次独立运行的 **12/12**，不是新增十二项测试。roundtrip 实际覆盖 POSIX 精确 7 项、链接、隐藏过滤、verify 初始截断、0600、长输入、orphan/content 负向及原子输出；write_failure 继续验证真实 RLIMIT_FSIZE payload 诊断和 OLD/tmp。

平台边界：本机没有 native Windows，也没有 MinGW 交叉编译器。Win32 reader 的非目录 REGULAR、junction DIRECTORY、walker junction 递归均有条件测试/实现，当时均为 **NOT RUN**（Windows 空目录与 dotfile 合同已由后文原生 CI 修正）；POSIX 结果不替代 native Windows CI。**Win32 `FindNextFileA` 的非 `ERROR_NO_MORE_FILES` 错误分支只有实现与静态审查，动态故障注入为 NOT RUN**，不声称条件测试已覆盖该分支。普通全套 487 项基线未在本任务重跑。

## Task 5：本地最终变异与完整矩阵（2026-12-04）

Task 5 从同步 master 后的 BASE `87d921730c1a658682894f9a80697f1c3bc49313` 开始。当前重实现由 `ff0b3d10`、`b6fa28d2`、`67f509f5`、`3bba0875`、`1cb427a7`、`7ddcac43` 构成；旧 `4a137307` / `2ce714d5` 不直接覆盖到当前源码，旧直接写输出、忽略 walker 错误及不安全特殊文件行为均不移植。

### 九项变异敏感性

每项均先成功构建真实工具/测试，再取得运行时 RED；随后用变异前副本逐字恢复，核对 Git blob/SHA-256 和空 diff，并重跑同组测试恢复 GREEN。没有以编译失败充当 RED，也没有未捕获项或变异提交。

| # | 临时变异 | 实际 RED 与恢复 |
|---|---|---|
| 1 | 删除 walker 递归调用 | walker 内部 3/5、roundtrip 仅 3 项而非 7 项；恢复后 2/2 CTest GREEN |
| 2 | POSIX `platform_path_kind` `stat→lstat` | PAL 19/20、walker 4/5、roundtrip 仅 4 项；恢复后 3/3 GREEN |
| 3 | 删除工具层 dot 过滤 | walker 4/5，roundtrip 得到 11 项并包含 hidden 路径；恢复后 2/2 GREEN |
| 4 | 删除重名分支的 `g_path_error=1` | roundtrip 报告 `packer accepted duplicate pak names`；恢复后 1/1 GREEN |
| 5 | 第 4097 项不再置错 | packer 错误成功写出 4096 项，roundtrip 在 4097 项场景 RED；恢复后 1/1 GREEN |
| 6 | 删除 orphan 回调的源文件存在性检查，保留枚举计数 | roundtrip 精确在 `verify_pak accepted a pak with an entry missing on disk` RED；恢复后 1/1 GREEN |
| 7 | POSIX payload 忽略 atomic writer write false | 真实 RLIMIT_FSIZE helper 因缺少 `failed to write data` payload 诊断 RED；恢复后 1/1 GREEN |
| 8 | POSIX writer 直接 `O_TRUNC` 写目标 | PAL 17/20，abort/rename 失败保护失效；write_failure 明确发现 OLD 被改；恢复后 2/2 GREEN |
| 9 | 同时删除 walker rel/full 长度检查 | 真实深树 walker 4/5，1024 字节 full path 不再产生 PATH callback；恢复后 1/1 GREEN |

四个变异涉及的产品源文件恢复后 SHA-256 分别为：`pak_tree.c` `f9d4bb3ee63c2c7e48685ee8076e8723dd4add80702b03ad766f3f619d520598`，`packer.c` `e2557df2eded731d82f44625f1df16bc3779a7d9e678ce418e23d2fbf90f8bc8`，`verify_pak.c` `c8418a07aedeb500e0987875e60ad4c526009da9b75789e041bb5a169cc5ea02`，`platform_fs.c` `f99153b206be2d16086d7d9d109ea1788968778a456808b38abaeca671bf4dd5`。

### 最终 focused 与普通完整矩阵

normal 使用本机 GCC Debug/OpenGL；ASan、UBSan 使用 Clang 23.1.6 Debug/OpenGL。ASan 环境为 `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`，UBSan 为 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`。三配置均构建五个 focused target，并选择相同四项 CTest：

| 配置 | selected | PASS | FAIL | SKIP | 实际时间 |
|---|---:|---:|---:|---:|---:|
| normal | 4 | 4 | 0 | 0 | 0.23 s |
| ASan | 4 | 4 | 0 | 0 | 0.29 s |
| UBSan | 4 | 4 | 0 | 0 | 0.24 s |

这是三个独立运行合计 **12/12**，不是十二项注册测试；ASan/LeakSanitizer/UBSan 均无报告。普通直接二进制的内部结果为 PAL **20/20**、walker **5/5**。

普通完整 `cmake --build build-tools-pal-normal --parallel 3` 成功，仅有既有 vendored Lua `tmpnam` 链接警告。随后原样运行：

```bash
ctest --test-dir build-tools-pal-normal --output-on-failure --no-tests=error -j3 \
  -LE 'graphics|fuzz|gpu|audio_device'
```

结果为 **502 registered、489 selected、485 PASS、4 documented SKIP、0 FAIL、0 unexpected Not Run**，147.67 秒。四个 SKIP 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`；CTest 的 “did not run” 列表仅包含这四项，不另计为意外 Not Run。

### 保留条件与未完成边界

- roundtrip 仍通过 `TOOL_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}` 启动工具；ARM64 CI workflow 仍显式构建 `packer verify_pak` 并把 roundtrip 纳入 QEMU 选择。本 Task 5 没有新跑 ARM64 QEMU，不能把既有路径保留写成新 ARM PASS。
- 本机没有原生 Windows、MinGW 或 Wine。Windows MSVC `/W4 /WX`、Clang ASan、MinGW、Win32 PAL/walker、junction 和文件链接权限分支均为 **NOT RUN**，等待控制器推送后的原生 CI；未推送、未退役分支。
- **4GiB 总偏移 guard 未动态覆盖。** 当前小文件 roundtrip、1 MiB writer 测试和 8 KiB/RLIMIT_FSIZE 写失败测试都没有构造累计数据偏移超过 `0xFFFFFFFF` 的归档；`packer.c` 的 u64 累加及超限拒绝只有代码审阅证据，不能声称上述小文件测试覆盖它。
- 历史错误策略尚未全面 fail-closed：packer 的 OPEN/ENUM、`platform_path_kind` / `platform_file_size` 失败仍可能静默跳过；verify 的 ENUM/分类失败仍不传播。进一步收紧是独立后续项目，必须在分支矩阵保留，不能由本轮 PASS 或未来分支退役消除。
- 本轮只执行本地最终验证、文档和自审；远端 Windows CI、普通 merge/push 及 `feat/platform-abstraction` 退役仍由控制器执行。

## 最终总审唯一 fix wave（2026-12-04）

BASE 为 `5196aa1575a366374eb13e780eef27cf64cb6583`。Critical 根因是 Microsoft 的 [GetFileAttributesExA](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getfileattributesexa) 合同明确返回符号链接自身属性；旧 Win32 `platform_file_size` 因而可能给 `file_link` 报告 0 或错误大小。packer 对 size 0 不写 payload，verify 又通过同一 API 得到 0 并跳过内容循环，旧的 `[0-9]+ bytes` 测试会把两个 `OK` 当成成功。

Win32 现在按 [CreateFileA](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilea) 默认 reparse-point 行为打开目标：零 desired access、`FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE`、`FILE_FLAG_BACKUP_SEMANTICS`，不使用 `FILE_FLAG_OPEN_REPARSE_POINT`。`GetFileInformationByHandle` 拒绝目录，`GetFileSizeEx` 读取目标大小；取得句柄后的信息查询、目录拒绝和大小查询失败路径均关闭句柄。NULL、空路径、容量上限和 u64 输出不变，公共签名不变。

原生 `test_packer_windows_file_symlink` 固定 `real.bin` 与 `file_link` 都是 `linked bytes` 的 **12 bytes**，再把目标改成同长度 `linked BYTES`，要求两项都报告 content mismatch。权限分支仍只接受明确 privilege/1314，其他创建错误 FAIL。

测试敏感性使用宿主语义模拟，而非冒充 Windows：临时让 POSIX PAL 仅对 `file_link` 返回 size 0，实际得到 `real.bin` 12 bytes、`file_link` 0 bytes 且 verify 成功的共同假绿，新测试在精确 12-byte 断言处 RED。恢复后 blob 回到 `f2bc87db99d0bcbd4e90ab46b3fd30782af1cfcc`，同一脚本包括 content-mismatch 负向检查转 GREEN。真实旧/新 Win32 二进制均为 **NOT RUN**。

Minor 同步收口：`platform_path_kind` 的 dangling ERROR 仅指 POSIX，Win32 分类链接自身并由后续打开确定目标；Win32 `FindNextFileA` 非结束错误只有实现/静态审查，动态故障注入 NOT RUN；0600 和唯一临时名明确为本切片新增收紧。

| 验证 | 结果 |
|---|---|
| Linux normal focused | **4/4 PASS**，0 FAIL、0 SKIP，0.23 s |
| Linux Clang ASan focused | **4/4 PASS**，0 FAIL、0 SKIP，0.30 s；无 ASan/LSan 报告 |
| Linux Clang UBSan focused | **4/4 PASS**，0 FAIL、0 SKIP，0.23 s；无 UBSan 报告 |
| Zig 0.16.0 `x86_64-windows-gnu` | 真实 `platform_fs.c`、`test_platform_fs_write.c`、`packer.c`、`verify_pak.c` 以 `-Wall -Wextra -Werror` 编译通过；仅编译，不运行 |

**原生 Windows junction、文件链接目标大小/content、dangling、权限 SKIP、MSVC/MinGW 和 FindNext 动态故障注入均 NOT RUN，直到控制器执行手动原生 Windows CI。** Zig 和 POSIX 宿主模拟都不能关闭这些验收项。

## 原生 CI 修正（2026-12-04）

一次性验证分支 `resource-tools-pal-validation` 的 CI run `47294759682` 在原生环境中暴露三处测试合同错误，均已按 RED→GREEN 修正，产品代码行为未改变：

| RED | 根因 | 修正 |
|---|---|---|
| 所有 Linux、ARM64 QEMU、clean-room lane：`test_packer_roundtrip.cmake:171` “Unknown arguments specified” | `cmake -P` 脚本没有 `cmake_minimum_required`，CMP0057 未设置，`IN_LIST` 不被识别 | 改用 `list(FIND)`，不依赖策略 |
| macOS Metal / MoltenVK：`test_pak_tree.c:305` 无法创建 1023 字节夹具 | macOS `/tmp` 是指向 `/private/tmp` 的符号链接，内核解析后的路径多 8 字节，超过 `MAXPATHLEN`（1024，含 NUL）；1024 字节夹具本身也无法以绝对路径创建 | 根目录先 `realpath`，使被遍历的路径长度等于内核解析长度；两个夹具文件先 `chdir` 到最深目录再以相对名创建/删除 |
| Windows MSVC、Clang、Clang ASan、MinGW：`test_platform_fs_write.c:223` 无法创建 `...` | Win32 会去掉文件名尾部的点，`...` 不是合法文件名 | Windows 使用 `..triple`，POSIX 仍使用 `...`；两平台都验证只排除精确的 `.`/`..` |
| 同上：`test_platform_fs_write.c:341` 空目录 open 不是 ERROR | 原合同假设错误：`FindFirstFileA` 对空目录返回 `.`/`..`，open 成功 | 测试改为 `dir_reader_empty_directory_opens_then_ends`，两平台都断言 open OK 后 next END；`platform_fs.h` 注释同步 |

macOS 根因来自 CI 报错位置与 macOS `/tmp` 布局的推断；本机无法登录实体 macOS（SSH 连接被对端关闭），因此以重跑的原生 macOS lane 作为确认。本机 Linux normal、ASan、UBSan 的 `test_pak_tree`、`test_platform_fs_write`、`test_packer_roundtrip`、`test_packer_write_failure` 均为 4/4 PASS。

### 修正后的原生 CI 结果

验证分支提交 `978b170a`（正式修复 `e878d654` 加一次性 workflow 触发提交，后者不进入主线）触发 CI run `47372887804`：**25 success、3 skipped、0 failure**。三个 skipped 与主线 P5 CI 相同（Steam Deck 实机 GPU、D3D12 GPU runtime、Proton 参考 lane）。前一次 run `47369331689` 中 Windows 四条 lane 与 macOS Metal 已转绿，但 macOS MoltenVK、iOS 和 macOS Redis 三条 lane 未分配到 runner、零步骤即被取消，因此重新触发而不是引用该次结果。

| lane | job | 结果 |
|---|---|---|
| Windows + MSVC (headless) | `145180199044` | success |
| Windows + Clang (headless) | `145180199381` | success |
| Windows + Clang ASan (headless) | `145180199882` | success |
| Windows + MinGW GCC (headless) | `145180199551` | success |
| Windows + Clang (win32 native surface) | `145180200000` | success |
| macOS native Metal (Clang) | `145180199812` | success |
| macOS Cocoa + MoltenVK (Clang) | `145180199340` | success |

Windows headless lane 运行 `ctest -LE "graphics|gpu|audio_device"`，包含 `test_platform_fs_write`、`test_pak_tree`、`test_packer_roundtrip`、`test_packer_write_failure` 和原生专用 `test_packer_windows_file_symlink`。CI 只输出失败项，收据也不含逐项结果，所以 **`test_packer_windows_file_symlink` 是实际 PASS 还是权限 SKIP 无法从本次证据区分**；可以确认的是它没有 FAIL。Win32 `FindNextFileA` 非结束错误的动态故障注入仍为 NOT RUN。4GiB 总偏移和 OPEN/ENUM/stat 进一步 fail-closed 两项限制当时保持不变，已由文末一节关闭。

## 遍历与大小失败全部 fail-closed，4GiB 动态覆盖（2026-12-05）

本节取代上文“packer / verify 错误语义”中的“静默跳过 / 不传播”条目，以及原生 CI 一节末尾“4GiB 总偏移和 OPEN/ENUM/stat 进一步 fail-closed 两项限制保持不变”的说法。

### 新行为

- `pak_tree`：新增 `PAK_TREE_ERROR_STAT`。条目无法分类（`platform_path_kind` 返回 ERROR，例如悬空链接或 `stat` 失败）时，以 operation `classify` 和完整条目路径回调，然后继续遍历。POSIX FIFO 等 special file（OTHER）保持静默忽略。
- packer：PATH、OPEN、ENUM、STAT 回调一律设置 `g_path_error`，main 在打开输出前 abort。以下情况也由 WARN 改为 ERROR 并 abort：命令行输入不存在或不可访问、输入既非普通文件也非目录、`platform_file_size` 查询失败、单个文件超过 4GiB、名字表溢出。名字表溢出在当前限制下不可达（绝对路径最多 259 字节，相对名是其后缀，单个名字含 NUL 最多 260 字节，最多 4096 项正好等于 4096×260 的容量），只作防御，无动态测试。已有输出保持原样，不留 `.tmp*`。
- verify_pak：PATH、OPEN、ENUM、STAT 回调一律使 `all_ok=0`，并输出 `FAIL: cannot enumerate` / `FAIL: cannot classify` 等诊断。

### 测试

- `test_pak_tree` 新增 `walk_reports_unclassifiable_entry_and_continues`（POSIX）：悬空链接产生 1 个 STAT 回调，同目录普通文件仍被遍历。去掉 `pak_tree.c` 的新分支时实际 RED：`capture.error_count != 1u`（5 passed、1 failed）。
- 新增 `test_pak_tools_fail_closed`（`engine/tests/test_pak_tools_fail_closed.cmake`），所有平台注册。每个拒绝场景都断言非零退出、stderr 含对应路径或诊断、预置 `OLD` 输出逐字节不变、无 `.tmp*` 残留：
  - 缺失的命令行输入（全平台）。
  - 悬空链接：packer 拒绝、verify 失败；FIFO 仍被两者忽略（POSIX）。
  - `chmod 000` 子目录的 OPEN 失败：packer 拒绝、verify 失败（原生 POSIX 且非 root；root 下记 NOT RUN）。
  - readdir EIO 的 ENUM 失败：packer 拒绝（同时传入一个显式文件，它不经 readdir，因此若 packer 忽略 ENUM 会打出 1 项，测试还断言 stderr 不含 `no files to pack`，防止退化为空目录失败）、verify 失败；输入分类成功但随后大小查询 `stat` 失败：packer 拒绝。这两项使用仅测试构建的 `packer_fault_test` / `verify_pak_fault_test`，它们与正式工具源文件相同，复制正式目标的 include 目录、编译定义和编译选项，额外链接 `engine/tests/pak_tool_fault_shim.c` 并 wrap `readdir`/`readdir64`/`stat`/`stat64` 注入故障（64 位名覆盖 `_FILE_OFFSET_BITS=64` 构建；glibc 2.33 之前 `stat` 走 `__xstat`，wrap 不生效，测试会因缺少注入标记而失败，不会误通过）；每次注入向 stderr 打印 `PAK_TOOL_FAULT_INJECTED`，测试先确认标记出现，防止“故障没发生却通过”。只在 Linux GNU/Clang 非交叉构建注册，正式 `packer` / `verify_pak` 不含 shim。
  - 4GiB 上限：用稀疏文件（`dd if=/dev/null bs=1 seek=N`，Linux 与 macOS 通用）构造单个 4GiB 文件，以及 3×2GiB 使第三个条目起始偏移超过 4GiB。前者在旧实现上 WARN 后跳过并成功打出 1 项（实际 RED），现在 abort；后者旧实现已 abort，现在加入动态覆盖。两种情况都在打开输出之前失败，不写任何 payload。注意该 guard 只检查每个条目的起始偏移：例如 2GiB+3GiB 的总量超过 4GiB，但两个条目的偏移和大小都能用 u32 表示，packer 会正常写出，vfs 以 u64 校验结尾，这是合法 pak。测试先用 4GiB 探针确认文件存在、大小正确且 `du` 小于 1MiB（真正稀疏），否则记 NOT RUN。
- 实现前对旧工具逐项实测的 RED：缺失输入、悬空链接（packer 与 verify）、`chmod 000` 目录（packer）、ENUM（verify 仍报 “All files verified successfully!”）、大小查询失败、单文件超 4GiB 均错误地返回成功。`chmod 000` 下的旧 verify 与 ENUM 下的旧 packer 本就失败（后者只因目录为空而报 “no files to pack”）。

### 验证

- Linux 普通 Debug 构建（本机非 root）：focused `pak_tree|packer|pak_tools|platform_fs` 5/5 PASS，`test_pak_tools_fail_closed` 中 11 个场景全部为 RUN。CI 的 Linux 容器以 root 运行，`chmod 000` 场景在那里记 NOT RUN，只有非 root 主机（如 macOS runner）执行。
- ASan+UBSan（GCC，`-fno-sanitize-recover=undefined`）focused 5/5 PASS。
- `zig cc -target x86_64-windows-gnu -std=c11 -Wall -Wextra -Werror` 编译 `packer.c`、`verify_pak.c`、`pak_tree.c` 通过（COMPILED）。
- Windows 上 `test_pak_tools_fail_closed` 只运行“缺失输入”场景，其余记 NOT RUN；Win32 `FindNextFileA` 动态故障注入当时仍为 NOT RUN（已由下一节关闭）。
- 原生 CI：验证分支 `pak-tools-fail-closed-validation` 的 run `47532474452` 为 **25 success、3 skipped、0 failure**（skipped 为 Steam Deck 实机 GPU、D3D12 GPU runtime、Proton 参考 lane），Windows MSVC/Clang/Clang ASan/MinGW、macOS Metal/MoltenVK、Linux ASan+UBSan/TSan/arm64 QEMU 均 success。CI 日志只输出失败项，因此各 lane 上哪些场景是 RUN、哪些是 NOT RUN 无法从本次证据区分；可以确认 `test_pak_tools_fail_closed` 没有在任何 lane FAIL。
- 敏感性变异：临时让 packer 的 ENUM 分支不置错后，`test_pak_tools_fail_closed` 实际 RED（`enumeration error: packer succeeded (0): Packed 1 files`）；恢复后 GREEN，变异未提交。独立评审另以副本验证了大小查询、单文件 4GiB、STAT 分支和 verify ENUM 四个变异均被捕获。
- 本机普通全套 536 项 0 失败（4 个既有 SKIP）。

## Win32 `FindNextFileA` 故障注入（2026-12-05）

本节关闭前文多处“Win32 `FindNextFileA` 非结束错误的动态故障注入 NOT RUN”。

MSVC 没有链接期 wrap，因此新增仅在 `WIN32` 注册的 `test_platform_fs_win32_faults`（`engine/tests/test_platform_fs_win32_faults.c`）：测试 TU 先定义一个计数假函数，再以 `#define FindNextFileA fault_find_next_file_a` 直接 `#include` `platform_fs.c`，并链接 `tools/pak_tree.c`。假函数未布防时转发真实 API，布防后在第 N 次调用失败一次并设置指定错误码。产品 `platform_fs.c` 未修改。覆盖：

1. `platform_dir_next` 遇到 `ERROR_ACCESS_DENIED` 返回 ERROR（不是 END），且保留 `GetLastError()`。
2. `ERROR_NO_MORE_FILES` 仍映射为 END。
3. 未布防时 reader 正常列出 2 个文件后 END。
4. `platform_list_dir` 在第 2 次 `FindNextFileA` 失败时返回 false 且 `out_count=0`；撤防后同目录列出 2 项。
5. `pak_tree_walk` 把该失败报告为恰好 1 次 `PAK_TREE_ERROR_ENUM`，无其他错误种类。

每个用例都断言假函数确实注入了 1 次。

- 本机：`zig cc -target x86_64-windows-gnu -Werror` 编译并链接通过（COMPILED）；本机没有 Windows 运行环境。
- 原生 RED：验证分支 `win32-findnext-fault-validation` 上临时提交一个变异，把 `platform_dir_next` 与 `platform_list_dir` 的所有 `FindNextFileA` 失败都当作结束。CI run `47534414832` 的 Windows + Clang (headless) lane 实际 FAIL，失败项正好是用例 1、4、5（`status != PLATFORM_DIR_STATUS_ERROR`、`ok is true`、`counts.enum_errors != 1`），用例 2、3 通过。该次 run 随后取消，变异提交从验证分支删除，没有进入正式分支。
- 原生 GREEN：去掉变异后的 CI run `47535702896` 为 24 success、3 skipped、1 failure。Windows MSVC/Clang/Clang ASan/MinGW headless 与 win32 native surface 均 success。唯一失败是 Linux + GCC (TSan) 的 `test_mypal_screen_cursor_sim` 用例 `cursor_posts_are_spaced_and_late_motion_still_lands`，与本改动无关：master 上的 run `47534029651` 同一 lane、同一断言（`first != 1`）已失败过；本机把测试与 3 个忙循环绑在同一 CPU 上可 30/30 复现，该时序问题单独修复。
- 本机普通全套 536 项 0 失败（4 个既有 SKIP）；新测试只在 Windows 注册。

## Windows 逐项结果证据（2026-12-06）

前文多处记录“`test_packer_windows_file_symlink` 实测为 PASS 还是权限 SKIP 无法区分”，因为 CI 只输出失败项。一次性证据分支 `win-evidence-validation` 只在 Windows Clang 与 Clang ASan 两条 headless lane 的 ctest 之后追加 `grep -E "test_packer|test_pak_|test_platform_fs"`（该提交不进入主线，分支已删除）。run `47540855284` 中五条 Windows lane 全部 success，逐项结果：

| lane | job | 结果 |
|---|---|---|
| Windows + Clang (headless) | `145738571244` | `test_packer_roundtrip`、`test_packer_windows_file_symlink`、`test_pak_tools_fail_closed`、`test_pak_tree`、`test_platform_fs_write`、`test_platform_fs_win32_faults` 均 **Passed** |
| Windows + Clang ASan (headless) | `145738570998` | 同上 6 项均 **Passed** |

因此在 GitHub Windows runner 上，文件符号链接合同是**实际 PASS**，不是权限 SKIP。

MSVC 与 MinGW lane 使用另一段 ctest 脚本，由第二个一次性分支 `win-evidence2-validation` 在其 ctest 之后（保存退出码之后）追加同样的 grep。run `47543535941` 中两条 lane 均 success：

| lane | job | 结果 |
|---|---|---|
| Windows + MSVC (headless) | `145746943562` | 同上 6 项均 **Passed** |
| Windows + MinGW GCC (headless) | `145746943722` | 同上 6 项均 **Passed** |

四条 Windows headless lane（MSVC、Clang、Clang ASan、MinGW）都有逐项 PASS 证据。

## PAK v2 每条目 CRC-32 与 `verify_pak --self`（2026-12-06）

设计 `docs/superpowers/specs/2026-12-06-vfs-mounts-design.md` §2.2–2.3。

### 格式

| 区域 | v1 | v2 |
|---|---|---|
| 头部 | 16 字节：`magic` `0x54415045`、`version`、`entry_count`、`name_table_size` | 相同，`version = 2` |
| 条目表 | 每项 16 字节：`name_hash`（FNV-1a）、`name_offset`、`data_offset`、`size` | 每项 20 字节：v1 四项 + `crc32` |
| 名字表、数据 | 紧随条目表，布局不变 | 相同 |

`crc32` 是该条目数据字节的 CRC-32（IEEE 802.3，反射多项式 `0xEDB88320`，初值与终值异或 `0xFFFFFFFF`，即 zlib/PNG 所用算法；实现 `engine/src/core/crc32.{h,c}`）。**CRC-32 只用于发现意外损坏，不是安全校验**：任何人都能改数据后重算校验值。防篡改由 `break_update` 的签名 manifest 负责。

- `vfs_mount_pak` 接受 v1 与 v2，按版本取条目大小（16/20 字节），在任何分配之前用文件长度检查条目表与名字表；R160/R388/R412/R499 的加固对两个版本相同。
- 挂载时名字偏移越界、名字没有结尾 NUL 或数据越过文件末尾（例如被截断的 pak）的条目会被丢弃：查不到，`vfs_enumerate_pak` 也跳过；`vfs_pak_rejected_entries(vfs, id)` 返回这类条目的个数（不是 pak 挂载或 id 无效时为 0）。
- `vfs_open` 读 v2 条目后重算 CRC，不符时返回 NULL、`LOG_WARN` 一次（带路径）并让 `vfs_crc_failures` 加一；v1 条目原样返回。
- `packer` 只写 v2。条目表写在数据之前，所以在 4 GB 检查之后、打开原子输出之前先做一次校验遍历：每个输入按 64 KiB 分块读一遍（Windows 走 mmap），不整文件读入内存；任何读失败都中止，已有目标保持不变。随后写数据时再读一遍输入并重算 CRC；与校验遍历的值不同就输出 `input changed during packing: <path>` 并中止，已有目标保持不变。两次读取都按扫描时记录的大小读取；读完后文件若还有剩余字节（输入在扫描之后变长，空文件也一样检查），输出 `'<path>' grew since it was scanned` 并中止，避免只打包旧长度的前缀。
- `vfs_pak_write` 同样写 v2。

### `verify_pak --self <file.pak>`

不需要源目录：逐个可服务条目经 `vfs_open` 读出并校验 CRC。

| 情况 | 输出 | 退出码 |
|---|---|---|
| v2，全部一致 | 每条 `OK: '<name>' (<n> bytes)`，末尾 `<N> entries, 0 checksum failures` | 0 |
| v2，有条目不符 | stderr 每条 `FAIL: checksum mismatch for '<name>'`，摘要 `<N> entries, <M> checksum failures` | 1 |
| v2，条目无法读出（非校验原因） | stderr `FAIL: cannot read '<name>' from pak` | 1 |
| v2，挂载时丢弃了条目（如文件被截断） | 摘要之后 `<K> entries rejected at mount`（`<N>` 只计可服务条目） | 1 |
| v1 | `'<pak>': no checksums (v1)` | 2 |
| 打不开或不是合法 pak | stderr `FAIL: cannot mount pak` | 1 |

原有用法 `verify_pak <file.pak> <source_dir>` 不变，v1 与 v2 都可比较。

### 测试

- `test_packer_roundtrip`：新打出的 pak 头部版本字节为 `02000000`，`--self` 以 0 通过并逐条列出；用 `pak_test_fixture flip` 翻转最后一个数据字节后 `--self` 以 1 退出并只点名 `b.lua`，源目录比较模式也拒绝该条目；用 `pak_test_fixture truncate` 截掉最后 1 字节后 `b.lua` 的数据越过文件末尾，`--self` 以 1 退出并输出 `1 entries rejected at mount`；`pak_test_fixture write-v1` 写出的 v1 pak 以 2 退出且源目录比较仍通过；pak 不存在时以 1 退出，缺少参数为用法错误。`pak_test_fixture`（`engine/tests/pak_test_fixture.c`）只是字节级夹具，因为 CMake 字符串不能含 NUL。
- `test_pak_tools_fail_closed`：新增“能查到大小但不可读的输入文件”（`chmod 000`，非 root 的原生 POSIX），packer 拒绝、旧输出保持 `OLD`、无临时文件。改动前的 packer 在写数据阶段同样拒绝该输入，所以这一项固定的是保持不变的行为，不是 RED。另有“打包期间输入被改动”：测试专用的 `packer_fault_test` 经 `-Wl,--wrap=fopen/fopen64/fread` 链接 `pak_tool_fault_shim.c`，设置 `PAK_TOOL_FAULT_CHANGE_PATH=<输入>` 时让该文件第二次打开后的第一次 `fread` 返回首字节异或 0x01 的数据；packer 必须以 `input changed during packing: <输入>` 拒绝，旧输出保持 `OLD`、无临时文件（仅 Linux GNU/Clang 原生构建；该副本以 `-U_FORTIFY_SOURCE` 编译，避免 `fread` 被改写成 `__fread_chk` 而绕过 wrap）。同一副本的 `PAK_TOOL_FAULT_GROW_PATH=<输入>` 在该文件第一次 `fopen` 之前向它追加一个字节（大小已在扫描时记录），packer 必须以 `grew since it was scanned` 拒绝，旧输出保持 `OLD`、无临时文件；改动前的 packer 在这一用例下成功打包旧长度的前缀。
- `test_vfs`：手工构造的 fixture 保留为 v1 覆盖；新增 v2 写出读回、篡改计数、截断的 v2 条目表、v2 继承加固、截断数据与无结尾名字计入 `vfs_pak_rejected_entries` 等用例。`fuzz_vfs_pak` 对 v1 与 v2 两个种子做变异。
