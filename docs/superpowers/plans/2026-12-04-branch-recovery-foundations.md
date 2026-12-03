# Branch Recovery Foundations Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 完成历史分支审查后的第一批有效改动，并用可复现测试证明已等价分支可以退役。

**Architecture:** 所有实现以最新 `master` 为基线，不合并旧分支整体。文件时间收口进入现有 `platform_fs`；结构化 checkpoint 变异抽成普通 smoke 与 libFuzzer 共用的测试 helper；macOS 修复已经存在，只增加带正反夹具的防回退合同；Core App 与 World AOI 只核验当前永久实现。

**Tech Stack:** C11、CMake/CTest、现有 Core App checkpoint reader、现有 PAL、libFuzzer（Clang 可用时）、Python 3（现有 Core App 场景）。

## Global Constraints

- 总设计：`docs/superpowers/specs/2026-12-04-branch-completion-design.md`。
- 不恢复 X11/GLX、Core App 故意 RED 变异、临时 process probe 或临时 workflow。
- Vulkan 保持默认，OpenGL 保留最终降级和渲染对照。
- 新名称沿用当前模块约定；不新增依赖，不改变 C/C++ 语言标准。
- 每个编码任务先保存 RED，再实现 GREEN；重构不得伪称新行为 RED。
- 构建和 CTest 并行度固定为 3；不隐藏失败，不把 SKIP/NOT RUN 写成 PASS。
- packer/verify_pak 当前为递归遍历；本计划不修改它们，其 PAL 收口由后续独立计划完成。
- 每个任务在工作树中提交，但不直接 push；主会话完成评审和合入验证后统一推送主分支。

## File Map

- `engine/src/platform/platform_fs.h/.c`：唯一文件 PAL；新增 `u32 platform_file_mtime(const char *path)`。
- `engine/src/script/script.c`：通过 PAL 获取脚本修改时间。
- `engine/tests/test_platform_fs_write.c`、`engine/tests/test_script.c`：时间 API 与热加载行为测试。
- `engine/tests/rhi_oracle.c`：复用 `platform_mkdir`，不保留本地平台分支。
- `engine/tests/fuzz_core_app_checkpoint_mutator.h/.c`：有界、确定性的结构化字节变异。
- `engine/tests/test_core_app_checkpoint_mutator.c`：变异 helper 的独立单元测试。
- `engine/tests/fuzz_core_app_checkpoint.c`：structured CLI、覆盖分类与 libFuzzer custom mutator 接线。
- `engine/tests/test_core_app_checkpoint_cli.cmake`：CLI 拒绝非法参数及固定种子复现合同。
- `engine/tests/test_cocoa_explorer_present_contract.cmake`：Cocoa explorer 双缓冲与 `flushBuffer` 静态合同。
- `engine/tests/test_cocoa_explorer_present_contract_selftest.cmake`：当前源码 GREEN，旧呈现和缺双缓冲变异 RED。
- `engine/tests/test_no_hidden_gl_fallback_contract.cmake`：扫描器忽略构建归档但仍拒绝真实源码违规。
- `engine/CMakeLists.txt`：仅增加上述目标的源文件和测试注册。
- `docs/testing/branch_completion_matrix.md`：逐分支处置、实际验证收据与剩余工作。
- `docs/Build_Guide.md`、`docs/Implementation_Status.md`：追加当前提交的使用和验证信息，不覆盖历史记录。

---

### Task 1: 固定证据并建立逐分支处置矩阵

**Files:**
- Create: `docs/testing/branch_completion_matrix.md`
- Modify: `docs/superpowers/specs/2026-12-04-branch-completion-design.md`
- Local ignored archive: `.superpowers/branch-retirement/2026-12-04/`

**Interfaces:**
- Consumes: 当前三个未提交工作树和总设计。
- Produces: 可供最终分支清理逐项核对的提交映射；本任务不改产品代码。

- [ ] **Step 1: 保存未提交修改的二进制补丁**

```bash
mkdir -p .superpowers/branch-retirement/2026-12-04
git -C .worktrees/coreapp-pub-audit diff --binary \
  --output="$PWD/.superpowers/branch-retirement/2026-12-04/runtime-world-session.patch"
git -C .worktrees/cry-integration diff --binary \
  --output="$PWD/.superpowers/branch-retirement/2026-12-04/checkpoint-structured-registration.patch"
git -C .worktrees/final-platform diff --binary \
  --output="$PWD/.superpowers/branch-retirement/2026-12-04/superseded-platform-window.patch"
test -s .superpowers/branch-retirement/2026-12-04/runtime-world-session.patch
test -s .superpowers/branch-retirement/2026-12-04/checkpoint-structured-registration.patch
test -s .superpowers/branch-retirement/2026-12-04/superseded-platform-window.patch
```

归档只用于避免清理时丢失现场，不代表这些补丁应进入主分支。

- [ ] **Step 2: 固定所有分支 tip 和提交清单**

```bash
git fetch --prune origin
for ref in core-app-ci-apfs-red core-app-ci-validation feat/platform-abstraction \
           feat/qnx-compat macos-cocoa-flushbuffer macos-metal-review; do
  git log --reverse --format='%H %s' origin/master.."origin/$ref"
done
git -C .worktrees/final-platform log --reverse --format='%H %s' origin/master..HEAD
```

- [ ] **Step 3: 写处置矩阵**

文档必须包含以下固定分类，不用“已检查”代替具体映射：

```markdown
# 历史分支完成与整合矩阵

## 判定口径

- IN_MASTER：提交本身是主分支祖先。
- EQUIVALENT：主分支已有相同用户可见行为，列出主分支提交和 focused 测试。
- SUPERSEDED：主线后续设计明确取代旧实现，列出替代 API/移除提交。
- NEGATIVE_CONTROL：故意失败或一次性诊断，只允许留在历史，不作为产品变更。
- PORT：有效行为尚未合入，指向对应 P1–P10 子项目。

## 分支处置

| 分支/提交 | 分类 | 主分支对应或后续任务 | 实际证据 |
| --- | --- | --- | --- |
| `core-app-ci-apfs-red` / `767f6bfb` | NEGATIVE_CONTROL | 永久 CI 已覆盖；不移植临时 lane | Task 5 |
| 同分支 / `8b892cb8` | NEGATIVE_CONTROL | reserved-alias 负对照；不恢复破坏顺序 | Task 5 |
| `core-app-ci-validation` / `24df3cdc` | EQUIVALENT | `e8512df0` POSIX Bash/UTF-8 | Task 5 |
| `core-app-ci-validation` 其余诊断、probe 和 merge 节点 | EQUIVALENT 或 NEGATIVE_CONTROL | 正式修复均在主分支；逐提交列出，不合并临时文件 | Task 5 |
| `macos-cocoa-flushbuffer` / `4318b844` | EQUIVALENT | `63d7e33b` | Task 4 |
| `macos-metal-review` / `65cb3ae1` | EQUIVALENT | `63d7e33b` | Task 4 |
| `final-platform-fixes` 六个提交和未提交修改 | SUPERSEDED | `39f27b4c` 移除该窗口后端 | 归档补丁路径 |
| `docs/coreapp-runtime-publish-design` 未提交修改 | SUPERSEDED | `8aacfc87`、`c091604c`、`fd022509` | Task 5 |
| `cry-integration` 已提交历史 | IN_MASTER | `e07574b6` 是主分支祖先 | Git ancestry |
| `cry-integration` 未提交注册 | PORT | Task 3 完整 structured fuzz | Task 3 |
| `feat/platform-abstraction` / `e9272031` | PORT | Task 2 mtime 与脚本迁移 | Task 2 |
| `feat/platform-abstraction` / `7aacf49c` | PORT | Task 2 `rhi_oracle.c` | Task 2 |
| `feat/platform-abstraction` / `4a137307`、`2ce714d5` | PORT | 独立工具 PAL 计划，保持当前递归和安全行为 | 后续计划 |
| `feat/platform-abstraction` 其余提交 | EQUIVALENT 或 SUPERSEDED | 按 Task 1 审查逐提交写明主线文件/提交 | Task 2/5 |
| `feat/qnx-compat` 早期五个已合入提交 | IN_MASTER | `dff3de1d`、`6be46bd1`、`0b90056f`、`84cce458`、`f9879ee2` | Git ancestry |
| `feat/qnx-compat` 其余八个非 merge 提交 | PORT | 逐文件映射到 P5–P10；禁止恢复旧窗口后端 | QNX 后续计划 |
| `remote-identity-directory` | EQUIVALENT | 与基线同 commit；本地验收记录另行保留 | Git ancestry |
```

不能用上述汇总行替代实际逐提交清单：执行时把 Step 2 输出的每个提交都填入相应分组。证据列在测试执行前写 `NOT RUN`，执行后只允许写实际命令、退出码和数量；Task 4/5 完成后必须替换对应 Core App/macOS 的 `NOT RUN`，QNX 后续项写 `PLANNED`。

- [ ] **Step 4: 校验文档和补丁仍在**

```bash
git diff --check
test -s .superpowers/branch-retirement/2026-12-04/runtime-world-session.patch
test -s .superpowers/branch-retirement/2026-12-04/checkpoint-structured-registration.patch
test -s .superpowers/branch-retirement/2026-12-04/superseded-platform-window.patch
```

- [ ] **Step 5: 提交矩阵与设计事实修正**

```bash
git add docs/testing/branch_completion_matrix.md \
  docs/superpowers/specs/2026-12-04-branch-completion-design.md
git commit -m "docs: map historical branch completion"
```

---

### Task 2: PAL mtime、脚本热加载与 oracle 目录创建收口

**Files:**
- Modify: `engine/src/platform/platform_fs.h`
- Modify: `engine/src/platform/platform_fs.c`
- Modify: `engine/src/script/script.c:1-9,300-325`
- Modify: `engine/tests/test_platform_fs_write.c`
- Modify: `engine/tests/test_script.c`
- Modify: `engine/tests/rhi_oracle.c:7-19,49-60`
- Modify: `engine/CMakeLists.txt:3991-3997,8020-8033,8741-8745`
- Modify: `docs/Build_Guide.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Produces: `u32 platform_file_mtime(const char *path)`。
- Contract: 返回 1 到 `UINT32_MAX` 的 Unix 秒；NULL、空路径、达到 `PLATFORM_FS_PATH_CAPACITY` 的路径、缺失路径、系统失败、非正时间和溢出返回 0。目录是合法输入。POSIX `stat` 与 Win32 `CreateFileA` 默认行为均跟随链接。

- [ ] **Step 1: 添加会编译失败的 PAL 测试**

在 `test_platform_fs_write.c` 增加跨平台时间设置 helper；POSIX 使用 `utime`，Windows 使用 `_utime64`：

```c
#if defined(_WIN32)
#include <sys/utime.h>
static bool set_mtime(const char *path, u32 seconds) {
    struct __utimbuf64 times;
    times.actime = (__time64_t)seconds;
    times.modtime = (__time64_t)seconds;
    return _utime64(path, &times) == 0;
}
#else
#include <utime.h>
static bool set_mtime(const char *path, u32 seconds) {
    struct utimbuf times;
    times.actime = (time_t)seconds;
    times.modtime = (time_t)seconds;
    return utime(path, &times) == 0;
}
#endif

TEST(file_mtime_uses_unix_seconds_and_follows_links) {
    char root[512];
    test_tmp(root, sizeof(root), "fsw_mtime");
    ASSERT_TRUE(mk_dir(root));
    char file[600];
    join2(file, sizeof(file), root, "value.bin");
    ASSERT_TRUE(put_file(file, "value", 5));
    ASSERT_TRUE(set_mtime(file, 1700000000u));
    ASSERT_EQ(platform_file_mtime(file), 1700000000u);
    ASSERT_TRUE(set_mtime(root, 1700000001u));
    ASSERT_EQ(platform_file_mtime(root), 1700000001u);
#if !defined(_WIN32)
    char link[600];
    join2(link, sizeof(link), root, "value-link");
    ASSERT_EQ(symlink("value.bin", link), 0);
    ASSERT_EQ(platform_file_mtime(link), 1700000000u);
    remove(link);
#endif
    remove(file);
    ASSERT_TRUE(TEST_RMDIR(root) == 0);
}
```

在 `null_and_error_matrix` 中加入：

```c
ASSERT_EQ(platform_file_mtime(NULL), 0u);
ASSERT_EQ(platform_file_mtime(""), 0u);
ASSERT_EQ(platform_file_mtime(long_path), 0u);
ASSERT_EQ(platform_file_mtime("definitely-missing-break-file"), 0u);
```

把新测试注册到 `TEST_MAIN_BEGIN()` 列表。

- [ ] **Step 2: 运行 RED**

```bash
cmake -S engine -B build-pal-mtime -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_BUILD_FUZZ_SMOKE=ON
cmake --build build-pal-mtime --parallel 3 --target test_platform_fs_write
```

Expected: FAIL，原因是 `platform_file_mtime` 未声明/未定义；不能通过添加测试本地 stub 变绿。

- [ ] **Step 3: 实现 PAL 两端**

头文件在 `platform_file_size` 后添加：

```c
/* Unix seconds; 0 means invalid, missing, failed or outside the u32 range.
 * Files and directories are accepted; links are followed. */
u32 platform_file_mtime(const char *path);
```

POSIX 实现放在 `platform_file_size` 后：

```c
u32 platform_file_mtime(const char *path) {
    if (!path) return 0u;
    usize path_len = strlen(path);
    if (path_len == 0u || path_len + 1u > PLATFORM_FS_PATH_CAPACITY) return 0u;
    struct stat st;
    if (stat(path, &st) != 0 || st.st_mtime <= 0) return 0u;
    u64 seconds = (u64)st.st_mtime;
    return seconds <= 0xFFFFFFFFu ? (u32)seconds : 0u;
}
```

Win32 使用同一路径检查，并打开文件或目录以跟随链接：

```c
u32 platform_file_mtime(const char *path) {
    if (!path) return 0u;
    usize path_len = strlen(path);
    if (path_len == 0u || path_len + 1u > PLATFORM_FS_PATH_CAPACITY) return 0u;
    HANDLE handle = CreateFileA(path, 0,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (handle == INVALID_HANDLE_VALUE) return 0u;
    FILETIME write_time;
    BOOL ok = GetFileTime(handle, NULL, NULL, &write_time);
    CloseHandle(handle);
    if (!ok) return 0u;
    ULARGE_INTEGER ticks;
    ticks.LowPart = write_time.dwLowDateTime;
    ticks.HighPart = write_time.dwHighDateTime;
    u64 seconds = ticks.QuadPart / 10000000ULL;
    if (seconds < 11644473600ULL) return 0u;
    seconds -= 11644473600ULL;
    return seconds > 0u && seconds <= 0xFFFFFFFFu ? (u32)seconds : 0u;
}
```

- [ ] **Step 4: 添加脚本确定性热加载测试**

`test_script.c` 是独立二进制，因此也要定义自己的静态 helper（使用 `bool` 和 `u32`，与现有测试类型一致）：

```c
#if defined(_WIN32)
#include <sys/utime.h>
static bool set_mtime(const char *path, u32 seconds) {
    struct __utimbuf64 times;
    times.actime = (__time64_t)seconds;
    times.modtime = (__time64_t)seconds;
    return _utime64(path, &times) == 0;
}
#else
#include <utime.h>
static bool set_mtime(const char *path, u32 seconds) {
    struct utimbuf times;
    times.actime = (time_t)seconds;
    times.modtime = (time_t)seconds;
    return utime(path, &times) == 0;
}
#endif
```

测试依次写入 value=1、同 mtime 的 value=2、不同 mtime 的 value=2、不同 mtime 的非法脚本：

```c
ASSERT_TRUE(set_mtime(path, 1700000100u));
script_reload_if_changed(&se, path);
ASSERT_EQ(se.last_mtime, 1700000100u);
/* 重写 value=2 后恢复同一 mtime。 */
script_reload_if_changed(&se, path);
ASSERT_TRUE(fabsf(script_get_global(&se, "value") - 1.0f) < 0.001f);
/* mtime 前进一秒后才重新加载。 */
ASSERT_TRUE(set_mtime(path, 1700000101u));
script_reload_if_changed(&se, path);
ASSERT_TRUE(fabsf(script_get_global(&se, "value") - 2.0f) < 0.001f);
/* 非法 replacement 保留旧内容与 last_mtime。 */
ASSERT_TRUE(set_mtime(path, 1700000102u));
script_reload_if_changed(&se, path);
ASSERT_EQ(se.last_mtime, 1700000101u);
ASSERT_TRUE(fabsf(script_get_global(&se, "value") - 2.0f) < 0.001f);
```

helper 必须实际重写文件并设置时间，不能把 `last_mtime=0` 当作 mtime 测试。此测试在迁移前也应通过，用作迁移回归门；新 API 的 RED 已由 Step 2 提供。

- [ ] **Step 5: 迁移脚本和 oracle**

`script.c` 用 `#include <platform/platform_fs.h>` 替换 `<sys/stat.h>`，删除 `file_mtime`，并改为：

```c
u32 mt = platform_file_mtime(path);
```

`rhi_oracle.c` 用同一 PAL 头替换 `_mkdir/mkdir` 宏，保留原忽略目录已存在的调用语义：

```c
(void)platform_mkdir("tests");
(void)platform_mkdir("tests/golden");
```

在独立链接目标中补源文件：

```cmake
add_executable(test_rhi_oracle tests/test_rhi_oracle.c tests/rhi_oracle.c
    src/core/log.c src/platform/platform_fs.c)
add_executable(test_script tests/test_script.c src/script/script.c src/core/log.c
    src/core/string.c src/platform/platform_fs.c)
```

- [ ] **Step 6: 构建并运行 GREEN**

```bash
cmake --build build-pal-mtime --parallel 3 --target \
  test_platform_fs_write test_script test_rhi_oracle test_hotreload test_profiler
ctest --test-dir build-pal-mtime --output-on-failure --no-tests=error -j3 \
  -R '^(test_platform_fs_write|test_script|test_rhi_oracle|test_hotreload|test_profiler)$'
```

Expected: 5/5 PASS，无新警告。

- [ ] **Step 7: 证明测试能捕获回归**

只在工作树临时把 POSIX `platform_file_mtime` 的 `stat` 成功路径改为固定 `return 1u`，重跑 `test_platform_fs_write` 和 `test_script`，两者必须 RED；恢复实现后再跑到 GREEN。保存变异前后的实际输出，不把变异提交。

- [ ] **Step 8: 更新文档并提交**

在 Build Guide 的 PAL/脚本章节添加新 API 合同和上述 focused 命令，在 Implementation Status 追加实际 RED/GREEN、测试数量和实体 Windows NOT RUN 边界。提交：

```bash
git add engine/src/platform/platform_fs.h engine/src/platform/platform_fs.c \
  engine/src/script/script.c engine/tests/test_platform_fs_write.c \
  engine/tests/test_script.c engine/tests/rhi_oracle.c engine/CMakeLists.txt \
  docs/Build_Guide.md docs/Implementation_Status.md
git commit -m "feat(platform): share file modification time"
```

---

### Task 3: 实现结构化 checkpoint fuzz 与共享 custom mutator

**Files:**
- Create: `engine/tests/fuzz_core_app_checkpoint_mutator.h`
- Create: `engine/tests/fuzz_core_app_checkpoint_mutator.c`
- Create: `engine/tests/test_core_app_checkpoint_mutator.c`
- Create: `engine/tests/test_core_app_checkpoint_cli.cmake`
- Modify: `engine/tests/fuzz_core_app_checkpoint.c`
- Modify: `engine/CMakeLists.txt:8984-8991,9195,9258-9274,9340-9357`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Build_Guide.md`

**Interfaces:**
- Produces:

```c
size_t core_app_checkpoint_mutate(uint8_t *data, size_t size,
                                  size_t max_size, unsigned int seed);
```

- Produces: `fuzz_core_app_checkpoint --structured <iterations> <seed>`。
- Consumes: 现有 `corpus_encode`、`corpus_default_records`、`check_manifest`、固定四个 payload。
- Preserves: `[iterations] [seed]`、`--emit-corpus`、`--replay`、`LLVMFuzzerTestOneInput`。

- [ ] **Step 1: 写 helper 单元测试并注册目标**

测试至少覆盖：NULL、零容量、空输入、所有容量 1–80、返回尺寸不超过容量、canary 不变、同 seed/input 完全相同、不同 seed 至少一个输出不同。

核心夹具形式：

```c
unsigned char left[112];
unsigned char right[112];
memset(left, 0xA5, sizeof(left));
memset(right, 0xA5, sizeof(right));
for (unsigned int seed = 0u; seed < 256u; ++seed) {
    memcpy(left + 16, "CORECKPT deterministic payload", 30);
    memcpy(right + 16, "CORECKPT deterministic payload", 30);
    size_t left_size = core_app_checkpoint_mutate(left + 16, 30, 80, seed);
    size_t right_size = core_app_checkpoint_mutate(right + 16, 30, 80, seed);
    ASSERT_EQ(left_size, right_size);
    ASSERT_TRUE(left_size <= 80u);
    ASSERT_EQ(memcmp(left, right, sizeof(left)), 0);
    for (size_t i = 0u; i < 16u; ++i) ASSERT_EQ(left[i], 0xA5u);
    for (size_t i = 96u; i < sizeof(left); ++i) ASSERT_EQ(left[i], 0xA5u);
}
```

创建独立 `test_core_app_checkpoint_mutator` 目标，源为测试和 `fuzz_core_app_checkpoint_mutator.c`，标签 `headless;fuzz`。

- [ ] **Step 2: 运行 helper RED**

```bash
cmake -S engine -B build-checkpoint-structured -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_BUILD_FUZZ_SMOKE=ON
cmake --build build-checkpoint-structured --parallel 3 \
  --target test_core_app_checkpoint_mutator
```

Expected: FAIL，新头文件/实现尚不存在。

- [ ] **Step 3: 实现有界确定性 mutator**

头文件只声明上述函数。实现使用局部 LCG，不读写 fuzzer 的全局 `rng_state`：

```c
static uint32_t next_random(uint32_t *state) {
    *state = *state * 1664525u + 1013904223u;
    return *state;
}
```

`core_app_checkpoint_mutate` 的操作集合固定为：bit flip、hostile little-endian word、zero run、truncate、insert byte、delete byte、duplicate run、空输入写入 `CORECKPT` 前缀。所有索引由 `size` 限定；插入/复制前先检查 `size < max_size` 和所需增量，容量不足时退化为原位 bit flip。空输入在 `max_size > 0` 时写入不超过容量的前缀；`data == NULL`、`max_size == 0` 或 `size > max_size` 返回 0。

插入和复制的内存移动必须采用以下有界形式，不能直接调用未检查长度的 `strcpy`：

```c
if (size < max_size) {
    size_t at = (size_t)(next_random(&state) % (uint32_t)(size + 1u));
    memmove(data + at + 1u, data + at, size - at);
    data[at] = (unsigned char)next_random(&state);
    return size + 1u;
}
data[next_random(&state) % (uint32_t)size] ^= 1u;
return size;
```

所有 switch 分支都必须显式 `return`，函数末尾不得存在未定义尺寸路径。

- [ ] **Step 4: 运行 helper GREEN 和 ASan/UBSan**

```bash
cmake --build build-checkpoint-structured --parallel 3 \
  --target test_core_app_checkpoint_mutator
ctest --test-dir build-checkpoint-structured --output-on-failure \
  -R '^test_core_app_checkpoint_mutator$'
```

Expected: 1/1 PASS。后续最终矩阵在独立 ASan/UBSan 构建重跑同一测试。

- [ ] **Step 5: 先记录旧 structured CLI 的 RED**

```bash
cmake --build build-checkpoint-structured --parallel 3 --target fuzz_core_app_checkpoint
set +e
output=$(build-checkpoint-structured/fuzz_core_app_checkpoint --structured 20 41 2>&1)
rc=$?
set -e
printf '%s\n' "$output" | tee build-checkpoint-structured/structured-red.log
if [ "$rc" -eq 0 ]; then
  case "$output" in
    *"structured iterations=20"*) printf '旧实现意外通过 structured 合同\n' >&2; exit 1 ;;
  esac
fi
```

当前旧入口会把选项错误解析为普通随机模式，因此若退出码为 0 但缺少 structured 输出，同样是 RED；记录该事实，不用放宽断言让旧行为通过。

- [ ] **Step 6: 实现 structured 驱动**

新增 `run_structured(long iterations, unsigned int seed)`：

1. 用 `scratch_root` 下的 `structured` 子目录和 `write_default_payloads` 建夹具，所有退出路径清理目录。
2. 每轮由 `corpus_default_records`/`corpus_encode` 生成合法基线，并按 `iteration % 4` 选择基本、缺 RUNTIME、坏 magic、count=17 四类起点。
3. 把基线复制到 `unsigned char working[CORPUS_MAX_BYTES]`，调用共享 mutator，`seed + (unsigned int)iteration` 为当轮种子，容量为 `sizeof(working)`。
4. 调用 `check_manifest`，按 `(probe, find)` 分类：`OK/OK→ok`、`OK/INVALID→nofind`、`INVALID/*→invalid`、`OVERLOAD/*→overload`；其他组合或 invariant 失败立即返回 1。
5. 迭代必须恰好执行请求数量，payload 必须不变，四个计数都必须大于 0。
6. 成功才打印：

```c
printf("fuzz_core_app_checkpoint: structured iterations=%ld "
       "ok=%d nofind=%d invalid=%d overload=%d seed=%u\n",
       iterations, counts[0], counts[1], counts[2], counts[3], seed);
```

CLI 在普通随机解析前处理：

```c
if (argc > 1 && strcmp(argv[1], "--structured") == 0) {
    if (argc != 4) return 2;
    /* strtol/strtoul 同时检查 errno、end pointer、完整字符串和范围。 */
    return run_structured(iterations, seed);
}
if (argc > 1 && strncmp(argv[1], "--", 2u) == 0 &&
    strcmp(argv[1], "--replay") != 0 && strcmp(argv[1], "--emit-corpus") != 0) {
    return 2;
}
```

`iterations` 合法范围为 1–1000000，`seed` 合法范围为 0–`UINT_MAX-1`；非法 structured 参数不能回退成随机 smoke。

- [ ] **Step 7: 添加 CLI/CTest 合同**

`test_core_app_checkpoint_cli.cmake` 使用 `execute_process` 和显式参数函数，避免 CMake 分号列表歧义：

```cmake
function(expect_reject)
    execute_process(COMMAND "${CHECKPOINT_FUZZER}" ${ARGV}
                    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(result EQUAL 0)
        message(FATAL_ERROR "invalid arguments accepted: ${ARGV}")
    endif()
endfunction()
expect_reject("--structured")
expect_reject("--structured" "0" "41")
expect_reject("--structured" "10" "bad")
expect_reject("--unknown")
execute_process(COMMAND "${CHECKPOINT_FUZZER}" --structured 200 41
                RESULT_VARIABLE first_result OUTPUT_VARIABLE first ERROR_VARIABLE first_err)
execute_process(COMMAND "${CHECKPOINT_FUZZER}" --structured 200 41
                RESULT_VARIABLE second_result OUTPUT_VARIABLE second ERROR_VARIABLE second_err)
if(NOT first_result EQUAL 0 OR NOT second_result EQUAL 0 OR NOT first STREQUAL second)
    message(FATAL_ERROR "structured run is not successful and deterministic")
endif()
```

注册 `fuzz_core_app_checkpoint_structured`（4000、41）和上述 CLI 测试，均带 `fuzz` 标签。成功正则必须同时要求四个非零计数：

```cmake
set_tests_properties(fuzz_core_app_checkpoint_structured PROPERTIES
    LABELS "fuzz"
    PASS_REGULAR_EXPRESSION
    "structured iterations=4000 ok=[1-9][0-9]* nofind=[1-9][0-9]* invalid=[1-9][0-9]* overload=[1-9][0-9]*")
```

- [ ] **Step 8: 运行 structured GREEN 和变异 RED**

```bash
cmake --build build-checkpoint-structured --parallel 3 --target \
  fuzz_core_app_checkpoint test_core_app_checkpoint_mutator
ctest --test-dir build-checkpoint-structured --output-on-failure --no-tests=error \
  -R '^(test_core_app_checkpoint_mutator|fuzz_core_app_checkpoint_smoke|fuzz_core_app_checkpoint_corpus|fuzz_core_app_checkpoint_structured|fuzz_core_app_checkpoint_cli)$'
```

Expected: 5/5 PASS。临时把四个计数非零检查改为只检查 `ok`，再构造只生成 ok 的 structured 驱动，CLI/structured CTest 必须 RED；恢复后 GREEN。不得提交该变异。

- [ ] **Step 9: 接入 libFuzzer custom mutator**

在 `CORE_APP_LIBFUZZER` 区域导出：

```c
size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size, size_t max_size,
                               unsigned int seed) {
    return core_app_checkpoint_mutate(data, size, max_size, seed);
}
```

把 `fuzz_core_app_checkpoint_mutator.c` 加入 `fuzz_core_app_checkpoint` 和 `libfuzz_core_app_checkpoint` 源列表。普通 fuzzer 与 libFuzzer 必须调用同一个实现，不复制 switch。

```bash
CC=clang cmake -S engine -B build-checkpoint-libfuzz -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DENGINE_BUILD_LIBFUZZER=ON
cmake --build build-checkpoint-libfuzz --parallel 3 --target libfuzz_core_app_checkpoint
ctest --test-dir build-checkpoint-libfuzz --output-on-failure \
  -R '^libfuzz_core_app_checkpoint_run$'
```

若 Clang/libFuzzer 可用，Expected: 1/1 PASS；不可用是明确环境阻塞，不能删除该步骤或把普通 smoke 当作替代。

- [ ] **Step 10: 更新文档并提交**

在 Core App 集成文档记录新 CLI、共享 mutator、四类计数、RED/GREEN 和实际 fuzz 数量；Build Guide 增加可执行命令。提交：

```bash
git add engine/tests/fuzz_core_app_checkpoint_mutator.h \
  engine/tests/fuzz_core_app_checkpoint_mutator.c \
  engine/tests/test_core_app_checkpoint_mutator.c \
  engine/tests/test_core_app_checkpoint_cli.cmake \
  engine/tests/fuzz_core_app_checkpoint.c engine/CMakeLists.txt \
  docs/design/core_app_integration.md docs/Build_Guide.md
git commit -m "test(core_app): add structured checkpoint mutations"
```

---

### Task 4: macOS 呈现和 GL 扫描防回退合同

**Files:**
- Create: `engine/tests/test_cocoa_explorer_present_contract.cmake`
- Create: `engine/tests/test_cocoa_explorer_present_contract_selftest.cmake`
- Create: `engine/tests/test_no_hidden_gl_fallback_contract.cmake`
- Modify: `engine/CMakeLists.txt:3946-3952`
- Modify: `docs/Build_Guide.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/testing/branch_completion_matrix.md`

**Interfaces:**
- Consumes: `engine/tools/ex_platform_macos.m`、`test_no_hidden_gl_fallback.cmake` 和现有 whitelist。
- Produces: 三个 headless/platform_contract CTest；不改变 macOS 产品代码。

- [ ] **Step 1: 写 Cocoa 合同**

输入 `COCOA_EXPLORER_SOURCE`，读取文本并执行四个独立检查：

```cmake
string(FIND "${source}" "[g_gl_ctx flush]" legacy)
if(NOT legacy EQUAL -1)
    message(FATAL_ERROR "legacy NSOpenGLContext flush is not a present operation")
endif()
foreach(required IN ITEMS "NSOpenGLPFADoubleBuffer" "[g_gl_ctx flushBuffer]")
    string(FIND "${source}" "${required}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "missing Cocoa present contract token: ${required}")
    endif()
endforeach()
```

缺少输入变量或文件不可读必须 `FATAL_ERROR`。

- [ ] **Step 2: 写正反自测，先证明旧实现 RED**

自测把当前源码复制到 `CMAKE_CURRENT_BINARY_DIR/cocoa-present-fixture`，另外生成两个文本变异：`flushBuffer`→`flush`；`NSOpenGLPFADoubleBuffer`→`NSOpenGLPFAAccelerated`。用 `execute_process` 分别调用 Step 1 合同：

```cmake
execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DCOCOA_EXPLORER_SOURCE=${legacy_file}"
    -P "${CONTRACT}" RESULT_VARIABLE legacy_result
    OUTPUT_VARIABLE legacy_out ERROR_VARIABLE legacy_err)
if(legacy_result EQUAL 0)
    message(FATAL_ERROR "legacy flush mutation escaped the contract")
endif()
```

缺双缓冲变异也必须非零；原始当前文件必须为零且输出成功 marker。两个变异的诊断分别匹配对应 token，防止因无关解析错误假 RED。

- [ ] **Step 3: 写 GL 扫描器正反夹具**

在临时 `ENGINE_SOURCE_DIR` 下创建：

```cmake
file(WRITE "${fixture}/build-archive/src/rhi_gl.c" "rhi_gl opengl32 GLX\n")
file(WRITE "${fixture}/src/clean.c" "int clean_value;\n")
```

第一次执行真实扫描器必须 PASS；随后写 `${fixture}/src/actual.c` 为 `rhi_gl`，第二次必须 FAIL 且诊断含 `src/actual.c`。最后删除 actual.c，再跑一次 PASS，证明夹具不是依赖残留失败。

- [ ] **Step 4: 注册并运行合同**

```cmake
add_test(NAME test_cocoa_explorer_present_contract COMMAND ${CMAKE_COMMAND}
    -DCOCOA_EXPLORER_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tools/ex_platform_macos.m
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cocoa_explorer_present_contract.cmake)
add_test(NAME test_cocoa_explorer_present_contract_selftest COMMAND ${CMAKE_COMMAND}
    -DCONTRACT=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cocoa_explorer_present_contract.cmake
    -DCOCOA_EXPLORER_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tools/ex_platform_macos.m
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cocoa_explorer_present_contract_selftest.cmake)
add_test(NAME test_no_hidden_gl_fallback_contract COMMAND ${CMAKE_COMMAND}
    -DSCANNER=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_no_hidden_gl_fallback.cmake
    -DWHITELIST=${CMAKE_CURRENT_SOURCE_DIR}/tests/gl_fallback_whitelist.txt
    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/no-hidden-gl-contract
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_no_hidden_gl_fallback_contract.cmake)
```

三个测试均设置 `LABELS "headless;platform_contract"`，然后运行：

```bash
cmake -S engine -B build-cocoa-contract -DCMAKE_BUILD_TYPE=Debug -DENGINE_BUILD_TESTS=ON
ctest --test-dir build-cocoa-contract --output-on-failure --no-tests=error -j3 \
  -R '^(test_cocoa_explorer_present_contract|test_cocoa_explorer_present_contract_selftest|test_no_hidden_gl_fallback|test_no_hidden_gl_fallback_contract)$'
```

Expected: 4/4 PASS；selftest 日志证明两个旧实现变异和真实源码扫描变异均被拒绝。

- [ ] **Step 5: 文档与提交**

记录静态合同的边界：实体 Cocoa GL 像素呈现仍为 NOT RUN，macOS hosted CI 仍需通过。更新矩阵两个 macOS 分支为 EQUIVALENT，并提交：

```bash
git add engine/tests/test_cocoa_explorer_present_contract.cmake \
  engine/tests/test_cocoa_explorer_present_contract_selftest.cmake \
  engine/tests/test_no_hidden_gl_fallback_contract.cmake engine/CMakeLists.txt \
  docs/Build_Guide.md docs/Implementation_Status.md docs/testing/branch_completion_matrix.md
git commit -m "test(platform): pin Cocoa frame presentation"
```

---

### Task 5: 核验 Core App 与 World AOI 永久实现

**Files:**
- Modify: `docs/testing/branch_completion_matrix.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/runtime_world_aoi_integration.md`

**Interfaces:**
- Consumes: 当前 `publish_keep`、可靠日志、Core App `_spawnv`/checkout/compat 永久实现。
- Produces: 实际测试收据；只有测试暴露缺陷时才新增独立修复计划。

- [ ] **Step 1: 配置完整网络和 Core App 构建**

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

如果固定 Snowflake 路径不存在或配置失败，这是阻塞，不得改用 stub 依赖生成 PASS。

- [ ] **Step 2: 运行 AOI/World focused 与真实场景**

```bash
ctest --test-dir build-branch-equivalence --output-on-failure --no-tests=error -j3 \
  -R '^(test_runtime_world_session|test_runtime_world_session_target_contract|test_world_snapshot_filter|test_world_session_recovery|test_world_session_loopback|test_core_app_net_transport|test_core_app_network_world|test_core_app_network_world_reliable|test_core_app_network_world_reliable_prediction_interest)$'
```

Expected: 0 FAIL、0 意外 Not Run。日志必须包含 filtered full/delta、重复 OVERLOAD 恢复、ACK-held 和可靠 interest 场景；若注册名不同，先用 `ctest -N` 找出当前精确名称，不能用空正则得到假绿。

- [ ] **Step 3: 运行 Core App 永久合同**

```bash
ctest --test-dir build-branch-equivalence --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_assets|test_core_app_baker_diagnostics|test_core_app_checkout_attributes|test_core_app_checkout_attributes_dangling|test_core_app_contract_compat|test_core_app_ctest_config_contract|test_ci_image_fix2|test_rollback_input_contract)$'
```

记录实际 PASS/SKIP/FAIL/Not Run。仅既有工具能力 SKIP 可保留；配置、编译或真实合同错误不能转为 SKIP。

- [ ] **Step 4: 更新处置矩阵和现有文档**

矩阵两个 Core App 分支的所有提交必须完成分类，World 未提交补丁标 SUPERSEDED，并附实际命令、退出码、测试数量。明确旧 AOI patch 在 clean/ACK gate 之前过滤的问题不进入主分支，当前 `publish_keep` 不被替换。

```bash
git add docs/testing/branch_completion_matrix.md \
  docs/design/core_app_integration.md docs/design/runtime_world_aoi_integration.md
git commit -m "docs: verify permanent branch replacements"
```

若测试失败，停止本任务的完成声明，按 systematic-debugging 找根因并新增 TDD 修复，不提交 PASS 文档。

---

### Task 6: 独立评审、合入与第一批完整验证

**Files:**
- Modify only when evidence requires: `docs/testing/branch_completion_matrix.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1–5 的提交和报告。
- Produces: 更新并推送的 `master`、第一批最终测试收据；QNX 和工具 PAL 分支继续保留。

- [ ] **Step 1: 逐任务两阶段评审**

每个编码任务先由独立 reviewer 检查 spec/计划符合性，再检查代码质量、资源释放、跨平台语义和测试是否捕获真实缺陷。Critical/Important 必须回到对应任务修复并重跑；不要由实现者自评替代。

- [ ] **Step 2: 同步并按依赖顺序合入**

```bash
git fetch --prune origin
git merge --ff-only origin/master
```

若主分支已前进，各任务工作树先同步并解决冲突、重跑 focused。主会话按 Task 1、Task 2、Task 3、Task 4、Task 5 顺序合入，每次使用普通 merge，不强推、不创建 PR。每合入一个代码任务，运行其 focused 集合。

- [ ] **Step 3: 在最终合入树运行普通完整矩阵**

```bash
cmake -S engine -B build-branch-recovery-final -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_BUILD_FUZZ_SMOKE=ON \
  -DENGINE_RHI_BACKEND=vulkan -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DCORE_APP_ENABLE_NETWORK=ON
cmake --build build-branch-recovery-final --parallel 3
ctest --test-dir build-branch-recovery-final --output-on-failure --no-tests=error -j3 \
  -LE 'graphics|gpu|audio_device'
```

记录注册数、selected、PASS、SKIP、FAIL 和 Not Run；不能沿用任何旧 568/564 数量作为本轮结果。

- [ ] **Step 4: 运行最终 ASan/UBSan focused 和 fuzz 标签**

```bash
cmake -S engine -B build-branch-recovery-asan -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_BUILD_FUZZ_SMOKE=ON \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON
cmake --build build-branch-recovery-asan --parallel 3 --target \
  test_platform_fs_write test_script test_rhi_oracle \
  test_core_app_checkpoint_mutator fuzz_core_app_checkpoint
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
ctest --test-dir build-branch-recovery-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_platform_fs_write|test_script|test_rhi_oracle|test_core_app_checkpoint_mutator|fuzz_core_app_checkpoint_smoke|fuzz_core_app_checkpoint_corpus|fuzz_core_app_checkpoint_structured|fuzz_core_app_checkpoint_cli|test_cocoa_explorer_present_contract|test_cocoa_explorer_present_contract_selftest|test_no_hidden_gl_fallback_contract)$'
```

同时保留 Task 3 的 libFuzzer 实际结果；普通 fuzz 成功不能代替它。

- [ ] **Step 5: 检查合入结果并推送**

```bash
git diff --check origin/master..HEAD
git status --short
git log --oneline --no-decorate origin/master..HEAD
git push origin HEAD:master
```

push 前工作树必须干净，最终普通和 sanitizer 命令必须已成功。远端若前进导致 non-FF，停止 push，同步后重跑受影响矩阵。

- [ ] **Step 6: 追加真实收据并清理已完成分支**

文档提交若改变 HEAD，只追加实际 CI/测试信息，不形成无限“收据的收据”。第一批只清理已满足总设计门禁的 Core App、macOS、World AOI、旧窗口后端和 structured fuzz 分支；`feat/platform-abstraction` 尚有工具 PAL 工作、`feat/qnx-compat` 尚有 P5–P10，均保留。实体 `remote-identity-directory` 记录未归档前也保留。

```bash
git fetch --prune origin
git status --short --branch
git branch --format='%(refname:short)|%(worktreepath)'
git branch --remotes --format='%(refname:short)'
```

最终报告逐项列出合入提交、测试、文档、已删除和仍保留分支，不宣称 QNX 或全部历史分支已经完成。
