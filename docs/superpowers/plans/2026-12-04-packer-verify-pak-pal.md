# Packer Verify Pak PAL Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 完成历史 `feat/platform-abstraction` 中 packer/verify_pak 的有效 PAL 收口，同时保留当前递归、安全与验证能力。

**Architecture:** 阶段一复用现有文件查询和原子 writer；阶段二新增流式单层目录 PAL，再以 PAK 工具专用共享 walker 替换两套递归 OS 代码。通用 PAL 不包含工具隐藏文件策略或递归策略。

**Tech Stack:** C11、CMake/CTest、现有 `platform_fs`、POSIX/Win32、ASan/UBSan、现有 PAK roundtrip。

## Global Constraints

- 基线：`master` = `b3efacb2ea9a6ab9abe70f8ad8bd634ae103ae0d`；执行前同步最新主分支。
- 当前两个工具都递归，POSIX `stat` 跟随文件/目录链接；扫描时跳过所有首字符为 `.` 的名字，显式隐藏输入文件不受此过滤。
- 不改变 `platform_list_dir` 的单层、`lstat` 不跟随链接合同，不恢复历史 `platform/file.*`。
- 保留重名/路径/条目/4GiB 偏移拒绝、孤儿检测、错误传播和失败后旧输出保护。
- 纯重构不得伪称行为 RED；新 API、0600 权限收紧和 fail-closed 缺陷修复分别取得真实 RED。
- 构建/CTest 并行度为 3；不新增依赖，不链接整个 engine，不改变 `TOOL_RUNNER`。
- 遍历 OPENDIR/READDIR/stat 失败的进一步拒绝策略属于后续独立行为修复，不藏在本次重构中。

## File Map

- `engine/tools/packer.c`：输入收集、PAK 写入和原子输出。
- `engine/tools/verify_pak.c`：源文件与 PAK 双向比较。
- `engine/tools/pak_tree.h/.c`：阶段二工具专用递归适配器。
- `engine/src/platform/platform_fs.h/.c`：阶段二路径分类与流式单层枚举。
- `engine/tests/test_packer_roundtrip.cmake`：端到端递归/隐藏/链接/错误/原子性合同。
- `engine/tests/test_packer_write_failure.c`：POSIX RLIMIT 写失败进程夹具。
- `engine/tests/test_pak_tree.c`：共享 walker 合同。
- `engine/tests/test_platform_fs_write.c`：新 PAL API 的跨平台测试。
- `docs/testing/resource_tools_pal.md`：实际 RED/GREEN、变异和平台收据。

---

### Task 1: 固定当前递归、隐藏、链接和失败行为

**Files:**
- Modify: `engine/tests/test_packer_roundtrip.cmake`
- Create: `engine/tests/test_packer_write_failure.c`
- Modify: `engine/CMakeLists.txt`
- Create: `docs/testing/resource_tools_pal.md`

**Interfaces:**
- Produces: 重构前必须通过的 characterization 回归；不声称新行为 RED。

- [ ] **Step 1: 扩展隐藏与递归精确条目合同**

在现有三层树加入 `.hidden-file`、`sub/.hidden-file`、`.hidden-dir/secret`，断言它们及其子树均不出现，原条目集合和总数不变。显式传入一个隐藏文件时仍必须打包，固定两种入口的差异。

- [ ] **Step 2: 添加 POSIX 链接合同**

创建 `real.bin`、指向它的 `file_link` 和 `dir_link -> sub`。除原三项外，精确要求 `real.bin`、`file_link`、`dir_link/b.lua`、`dir_link/deeper/c.bin`，verify_pak 与 orphan 扫描都接受这些跟随链接后的路径。临时把生产 `stat` 改成 `lstat`，合同必须 RED；恢复后 GREEN。

Windows 原生优先以 junction 验证目录递归；文件符号链接权限不可用时记 NOT RUN，不能用 POSIX 结果替代。

- [ ] **Step 3: 添加长路径与替换失败合同**

POSIX 创建绝对路径超过 260 的有效输入，packer 必须非零、已有输出逐字节不变、无 `输出名.tmp*`。最终替换目标是已有目录时，目录内容不变且临时文件清理。4097 项既有失败合同保留。

- [ ] **Step 4: 添加真实 POSIX 写失败夹具**

`test_packer_write_failure.c` 子进程忽略 `SIGXFSZ`、设置低 `RLIMIT_FSIZE`、exec 真实 packer；已有输出先写 `OLD`。要求非零退出而非信号死亡、输出仍为 `OLD`、无 `输出名.tmp*`。仅 native POSIX 注册，交叉 QEMU 不冒充宿主注入。

- [ ] **Step 5: 运行基线 GREEN 并提交**

```bash
cmake -S engine -B build-tools-pal-normal -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_RHI_BACKEND=opengl
cmake --build build-tools-pal-normal --parallel 3 --target \
  packer verify_pak test_packer_write_failure
ctest --test-dir build-tools-pal-normal --output-on-failure --no-tests=error -j3 \
  -R '^(test_packer_roundtrip|test_packer_write_failure)$'
```

记录实际数量与链接/权限边界，提交 `test(tools): pin pak traversal and failure behavior`。

---

### Task 2: 复用文件大小与源文件分类 PAL

**Files:**
- Modify: `engine/tools/packer.c`
- Modify: `engine/tools/verify_pak.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `docs/testing/resource_tools_pal.md`

**Interfaces:**
- Consumes: `bool platform_file_size(const char *path, u64 *out_size)`。
- Preserves: 本 Task 不迁移递归扫描。

- [ ] **Step 1: 先运行 Task 1 回归**

所有 Task 1 测试必须在迁移前通过；这是纯重构基线，不制造功能 RED。

- [ ] **Step 2: 迁移 packer 查询**

引入 `<core/types.h>` 和 `<platform/platform_fs.h>`，删除本地类型 typedef 与 `get_file_size`。把 `abs_path` 的 260 字节检查移到 `platform_file_size` 之前，避免 PAL 先拒绝长路径后静默跳过，绕过 `g_path_error`。重名、条目数、名字缓冲、4GiB 和总偏移代码不改。

- [ ] **Step 3: 迁移 verify_pak 查询**

用 `platform_file_size` 替代 `fseek/ftell` 测大小；继续按 64KiB 比较。orphan 源文件判断也复用该 API，保留 POSIX 跟随链接及 Win32 非目录语义和 `vfs_enumerate_pak` 计数。

- [ ] **Step 4: 显式链接 PAL**

```cmake
add_executable(packer tools/packer.c src/platform/platform_fs.c)
target_include_directories(packer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_executable(verify_pak tools/verify_pak.c src/asset/vfs.c src/core/log.c
    src/platform/platform_fs.c)
```

- [ ] **Step 5: 回归与提交**

重跑 Task 1 加 `test_platform_fs_write`。临时丢弃 size 查询失败状态，长路径/大小比较测试必须 RED；恢复后 GREEN。提交 `refactor(tools): share pak file size queries`。

---

### Task 3: 输出收口到 PlatformAtomicWriter

**Files:**
- Modify: `engine/tools/packer.c`
- Modify: `engine/tests/test_packer_roundtrip.cmake`
- Modify: `docs/Build_Guide.md`
- Modify: `docs/testing/resource_tools_pal.md`

**Interfaces:**
- Consumes: `platform_atomic_writer_open_diagnostic`、`platform_atomic_writer_write`、`platform_atomic_writer_commit_status`、`platform_atomic_writer_abort`。
- Produces: 唯一临时名、文件/目录持久化和 POSIX 0600 输出权限。

- [ ] **Step 1: 为权限收紧取得行为 RED**

在 `umask(022)` 下运行旧 packer，记录输出为 0644；新合同要求 0600，因此当前测试 RED。该变化是明确安全收紧，不声称纯重构。临时文件名由固定 `.tmp` 改为唯一 `.tmpXXXXXX` 也写入文档。

- [ ] **Step 2: 迁移所有输出写路径**

`write_file_data` 输出参数改为 `PlatformAtomicWriter *`；Windows 输入 mmap 和 POSIX 分块 fread 可保留。header、entry table、name table、payload 每次写都检查 bool，失败立即 abort。

- [ ] **Step 3: 提交并区分持久化结果**

使用 `commit_status`：只有 `SUCCESS_DURABLE` 成功；`NOT_COMMITTED_TARGET_UNCHANGED` 报告旧目标未变；`RENAMED_DURABILITY_UNKNOWN` 必须报告已替换但目录持久性未知，不得声称旧目标仍存在。保留原输出路径 268 字节兼容检查，避免 PAL 的更大路径上限放宽旧合同。

- [ ] **Step 4: 验证失败与清理**

所有临时文件断言改为 glob `target.pak.tmp*`。RLIMIT 写失败、目标目录替换失败、扫描前失败均通过；`test_platform_fs_write` 的 fsync/rename 故障注入也通过。临时忽略 writer write 失败，RLIMIT 合同必须 RED。

- [ ] **Step 5: 文档与提交**

Build Guide 记录 0600、唯一临时名和持久化语义。提交 `refactor(tools): commit pak output atomically`。

---

### Task 4: 流式目录 PAL 与共享 PAK 递归 walker

**Files:**
- Modify: `engine/src/platform/platform_fs.h/.c`
- Modify: `engine/tests/test_platform_fs_write.c`
- Create: `engine/tools/pak_tree.h/.c`
- Create: `engine/tests/test_pak_tree.c`
- Modify: `engine/tools/packer.c`
- Modify: `engine/tools/verify_pak.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `docs/testing/resource_tools_pal.md`

**Interfaces:**

```c
typedef enum PlatformPathKind {
    PLATFORM_PATH_KIND_ERROR = 0,
    PLATFORM_PATH_KIND_REGULAR,
    PLATFORM_PATH_KIND_DIRECTORY,
    PLATFORM_PATH_KIND_OTHER
} PlatformPathKind;
PlatformPathKind platform_path_kind(const char *path);

typedef struct PlatformDirReader PlatformDirReader;
typedef enum PlatformDirStatus {
    PLATFORM_DIR_STATUS_OK = 0,
    PLATFORM_DIR_STATUS_END,
    PLATFORM_DIR_STATUS_ERROR,
    PLATFORM_DIR_STATUS_PATH_TOO_LONG
} PlatformDirStatus;
PlatformDirStatus platform_dir_open(const char *path, PlatformDirReader **out_reader);
PlatformDirStatus platform_dir_next(PlatformDirReader *reader, char *out_name, usize out_capacity);
void platform_dir_close(PlatformDirReader *reader);
```

- [ ] **Step 1: 新 PAL API 测试与真实 RED**

路径分类覆盖普通文件、目录、NULL/空/缺失、POSIX 文件/目录链接、dangling、FIFO；Win32 存在的非目录项归入 REGULAR，junction 为 DIRECTORY。POSIX 使用 `stat` 跟随链接。显式说明该 API 不用于不可信输入安全认证，递归适配器仍执行 1024 字节路径上限。

流式 reader 覆盖 OS 顺序、精确排除 `.`/`..` 但返回其他 dotfile、小缓冲 PATH_TOO_LONG 后消费并继续、文件/缺失路径 open 失败、NULL 矩阵、空目录、readdir/FindNextFile 错误区分和 close(NULL)。声明/定义缺失时先编译或链接 RED。

- [ ] **Step 2: 实现 POSIX 与 Win32 reader**

`next` 不排序、不递归、不分类。POSIX 每次 readdir 前清 errno；Win32 区分 ERROR_NO_MORE_FILES 与其他错误。输出缓冲不足返回 PATH_TOO_LONG 并消费当前项。close 消耗 reader，所有错误路径无句柄泄漏。若统一空目录行为会改变 Windows verify 结果，必须单独记录原生行为 RED，不能藏进重构。

- [ ] **Step 3: 写工具专用共享 walker**

```c
typedef enum PakTreeErrorKind {
    PAK_TREE_ERROR_PATH, PAK_TREE_ERROR_OPEN, PAK_TREE_ERROR_ENUM
} PakTreeErrorKind;
typedef void (*PakTreeFileFn)(const char *rel, const char *full, void *user);
typedef void (*PakTreeErrorFn)(PakTreeErrorKind kind, const char *operation,
                               const char *path, void *user);
void pak_tree_walk(const char *base_dir, const char *rel_prefix,
                   PakTreeFileFn on_file, PakTreeErrorFn on_error, void *user);
```

所有拼接检查 snprintf；工具层继续跳过 `name[0]=='.'`；`platform_path_kind` 决定递归或文件 callback。不加排序/inode 集合，不改链接或 POSIX special-file 策略。先以 `test_pak_tree` 固定递归、隐藏、链接、PATH/OPEN/ENUM callback 和 1024 边界。

- [ ] **Step 4: 替换两个工具的 OS 扫描分支**

packer PATH 错误设置 `g_path_error`，保持当前 OPEN/ENUM/查询失败策略；verify 保持 OPEN/PATH/文件比较失败的 `all_ok=0`。本 Task 修复 verify 初始 search-pattern/path 拼接遗漏的截断检查，测试固定 fail-closed，但不虚构旧版本一定错误成功的 RED。

删除两套 `dirent.h/sys/stat.h` 和 `FindFirstFileA/FindNextFileA` 扫描实现；packer Windows mmap 输入可保留。packer/verify 都显式编译 `pak_tree.c` 和 `platform_fs.c`。

- [ ] **Step 5: 三配置 focused 与提交**

```bash
for b in build-tools-pal-normal build-tools-pal-asan build-tools-pal-ubsan; do
  cmake --build "$b" --parallel 3 --target \
    packer verify_pak test_platform_fs_write test_pak_tree test_packer_write_failure
  ctest --test-dir "$b" --output-on-failure --no-tests=error -j3 \
    -R '^(test_platform_fs_write|test_pak_tree|test_packer_roundtrip|test_packer_write_failure)$'
done
```

提交 `refactor(tools): share recursive pak traversal`。若 ASan/UBSan 目录尚未建立，按 Task 5 命令配置，不得跳过。

---

### Task 5: 变异、完整矩阵、独立评审与退役证据

**Files:**
- Modify: `docs/testing/resource_tools_pal.md`
- Modify: `docs/testing/branch_completion_matrix.md`
- Modify: `docs/testing/cross_platform_matrix.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/specs/2026-12-04-branch-completion-design.md`

- [ ] **Step 1: 执行九个回归变异**

分别在临时工作树/源码副本验证并恢复：删除递归、`stat→lstat`、删除 dot 过滤、删除重名拒绝、4097 项不置错、删除 orphan 扫描、忽略 writer write 失败、写回固定 tmp/直接目标、删除 rel/full 长度检查。每项必须有对应测试 RED；4GiB 总偏移未动态覆盖时明确限制，不能声称小文件测试覆盖它。

- [ ] **Step 2: 配置 sanitizer 并运行 focused**

```bash
cmake -S engine -B build-tools-pal-asan -DCMAKE_C_COMPILER=clang \
  -DCMAKE_BUILD_TYPE=Debug -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=OFF \
  -DENGINE_BUILD_TESTS=ON -DENGINE_RHI_BACKEND=opengl
cmake -S engine -B build-tools-pal-ubsan -DCMAKE_C_COMPILER=clang \
  -DCMAKE_BUILD_TYPE=Debug -DENGINE_USE_ASAN=OFF -DENGINE_USE_UBSAN=ON \
  -DENGINE_BUILD_TESTS=ON -DENGINE_RHI_BACKEND=opengl
```

使用 `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1` 和 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`，要求 sanitizer 零报告。

- [ ] **Step 3: 普通完整矩阵与原生 Windows**

```bash
cmake --build build-tools-pal-normal --parallel 3
ctest --test-dir build-tools-pal-normal --output-on-failure --no-tests=error -j3 \
  -LE 'graphics|fuzz|gpu|audio_device'
```

记录注册数、selected、PASS/SKIP/FAIL/Not Run。推送后 hosted Windows MSVC、Clang ASan、MinGW 必须实际构建并运行 PAL/walker/roundtrip；MSVC `/W4 /WX` 零新警告。junction 可用时执行，文件链接无权限保持 NOT RUN。仅交叉编译不能关闭 Windows 验收。

- [ ] **Step 4: 独立评审**

每任务做规格+质量评审，最后做全分支评审。Critical/Important 修复后 scoped re-review；不能只依赖 roundtrip 汇总。

- [ ] **Step 5: 文档映射与合入**

矩阵 `4a137307`、`2ce714d5` 分别映射到本次重实现提交，明确旧直接写输出、忽略 walker 错误和不安全特殊文件行为不移植。更新 Build Guide、跨平台矩阵和实际收据，纠正任何“单层/不跟随链接”的旧描述。同步 master、重跑受影响测试、独立评审通过后普通 merge 并 `git push origin HEAD:master`，记录实际 CI。

- [ ] **Step 6: 退役整个 PAL 历史分支**

只有两阶段都完成、Windows focused 实际通过、九个变异均被捕获、文档和评审齐全后，才删除本地/远端 `feat/platform-abstraction`。OPEN/ENUM/stat 进一步 fail-closed 若留作独立后续项目，必须在矩阵明确列出，不能因分支删除而丢失该限制。QNX 分支与工具 PAL 退役互不替代。
