# Shared Identity Directory Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让同一本地文件系统中的多个 core_app 服务端实例通过共享文件原子协调“设备身份 → 偏好槽”，并在真实 TLS + AUTH v2 多进程场景中保持重连槽连续性。

**Architecture:** 新增独立的 `core_app_identity_shared` C11 模块，使用稳定 sidecar 锁、严格不可变记录和 `PlatformAtomicWriter` 完成锁内读改写。transport 只在显式共享模式下接入该模块；既有单实例目录、默认分配和文件格式保持原样。先交付库与进程竞争，再接 transport/CLI，最后做真实双实例及故障恢复验收。

**Tech Stack:** C11、CMake、CTest、POSIX `flock`、Win32 `LockFileEx`、Snowflake TCP/TLS、AUTH v2、ASan+UBSan、TSan、确定性 mutation fuzz。

设计规格：`docs/superpowers/specs/2026-12-01-shared-identity-directory-design.md`。

## Global Constraints

- 引擎代码使用 C11；不引入第三方依赖，不改变现有 C++ 边界。
- 新选项为 `--identity-directory-shared-file PATH`，与 `--identity-directory-file` 互斥并要求 `--keyring-file`；未设置时不分配共享目录状态，既有 trace、schema、连接分配和文件不变。
- 共享记录是“身份 → 偏好槽”，不是连接所有权或租约。不同身份可共享偏好槽；每个实例独立执行本地 8 槽限制，不引入全局 8 连接上限。
- 文件最多 1024 个身份；不同身份可以有相同偏好槽，同一身份必须唯一，全零身份无效。记录只新增，断开和本地迁移不改写。
- 锁文件为 `<identity-directory-shared-file>.lock`，不能锁会被 rename 替换的数据文件。每次写入必须在锁内重新读取、校验并合并，禁止直接覆盖进程内旧快照。
- 运行期锁获取不得阻塞；待同步登记至多每 60 tick 重试一次。提交失败保留最后确认快照；rename 后持久性未知必须单独报告。
- 不实现 TLS 目录服务、跨机器共享、World/物理状态交接、连接租约、实例 ID、fencing token 或历史身份自动驱逐。
- 遵循现有命名合同和 Google 风格，不使用用户禁止的命名与描述。文档用中文、按日期追加、不覆盖历史，不含 U+FFFD。
- 所有行为测试先 RED 后 GREEN；关键防护至少做一次可观察变异。测试钩子只在测试目标编译，不进入正式 core_app 导出。
- 构建树为 `build-aoi-net`、`build-aoi-asan`、`build-aoi-tsan`，并行度使用 `-j2`。真实 core_app 进程的既有 Lua/TSan 限制不得写成通过。
- 不创建 PR。完成独立评审、全量验证和文档后直接提交并推送 `origin/master`，随后检查主 CI、Windows D3D12 和适用的兼容工作流。

## File Structure

- `engine/src/platform/keyring_lock.{h,c}`：增加非阻塞三态锁获取，保留既有阻塞 API。
- `engine/apps/core_app/core_app_identity_shared.{h,c}`：共享目录唯一所有者；固定容量快照、严格解析、不可变合并、原子登记和测试结果。
- `engine/apps/core_app/core_app_net_transport.{h,c}`：配置、启动/销毁、认证后登记、周期刷新、偏好槽迁移和诊断。
- `engine/apps/core_app/main.c`：命令行解析、help 和互斥/前提检查。
- `engine/tests/test_keyring_lock.c`、`engine/tests/test_keyring_lock_windows.cmake`：锁行为及 Win32 源码合同。
- `engine/tests/test_core_app_identity_shared.c`：目录单元、故障与 POSIX 多进程测试。
- `engine/tests/fuzz_core_app_identity_shared.c`：严格解析器的确定性 mutation fuzz。
- `engine/tests/test_core_app_identity_shared_process.c`：独立锁持有者与登记进程，供真实 CMake 场景使用。
- `engine/tests/test_core_app_net_transport.c`：transport 配置、重连、异步关闭和恢复测试。
- `engine/tests/test_core_app_target_contract.cmake`：CLI help、前提与互斥合同。
- `engine/tests/test_core_app_net_client.c`：新增 `world-slot` 客户端，按自身 `key_id` 从 World 报告实际槽。
- `engine/tests/test_core_app_network_shared_identity.cmake`：双实例迁移与占用释放场景。
- `engine/tests/test_core_app_network_shared_identity_faults.cmake`：真实锁忙、写失败、损坏刷新与恢复场景。
- `engine/CMakeLists.txt`：正式源、测试目标、fuzz smoke 和 CTest 注册。
- `docs/Implementation_Status.md`、`docs/design/core_app_integration.md`、`docs/design/security_threat_model.md`、`docs/cross_engine/missing_capabilities.md`、`docs/testing/cross_platform_matrix.md`：交付与平台证据边界。

---

### Task 1: 非阻塞三态文件锁

**Files:**
- Modify: `engine/src/platform/keyring_lock.h`
- Modify: `engine/src/platform/keyring_lock.c`
- Test: `engine/tests/test_keyring_lock.c`
- Test: `engine/tests/test_keyring_lock_windows.cmake`

**Interfaces:**
- Consumes: 现有 `BreakKeyringLock`、`break_keyring_lock_acquire`、`break_keyring_lock_release`。
- Produces:

```c
typedef enum BreakKeyringLockTryResult {
    BREAK_KEYRING_LOCK_TRY_OK = 0,
    BREAK_KEYRING_LOCK_TRY_BUSY,
    BREAK_KEYRING_LOCK_TRY_FAILED
} BreakKeyringLockTryResult;

BreakKeyringLockTryResult break_keyring_lock_try_acquire(BreakKeyringLock *lock, int fd);
```

- [ ] **Step 1: 先写行为测试。**

在 `test_keyring_lock.c` 增加一个工作线程，用第二个独立 fd 调用 `try_acquire`。主线程持有阻塞锁时必须得到 `BUSY`；另一个无线程竞争的用例必须得到 `OK` 并成功释放。另测 `NULL`、负 fd 和未持锁释放：

```c
static PLATFORM_THREAD_RET keyring_lock_try_thread_main(PLATFORM_THREAD_ARG user) {
    KeyringLockThreadArgs *args = (KeyringLockThreadArgs *)user;
    BreakKeyringLock lock;
    int fd;
    memset(&lock, 0, sizeof(lock));
    fd = TEST_OPEN(args->path, TEST_OPEN_FLAGS & ~O_CREAT, TEST_OPEN_MODE);
    test_atomic_store(&args->started, 1);
    args->result = fd >= 0 ? (int)break_keyring_lock_try_acquire(&lock, fd)
                           : (int)BREAK_KEYRING_LOCK_TRY_FAILED;
    if (fd >= 0) TEST_CLOSE(fd);
    return PLATFORM_THREAD_RETURN;
}

TEST(keyring_lock_try_acquire_reports_busy_when_another_fd_holds_the_lock) {
    char path[256];
    BreakKeyringLock first;
    KeyringLockThreadArgs args;
    PlatformThread thread;
    int fd;
    test_tmp(path, sizeof(path), "keyring_try_lock");
    fd = TEST_OPEN(path, TEST_OPEN_FLAGS, TEST_OPEN_MODE);
    ASSERT_TRUE(fd >= 0);
    memset(&first, 0, sizeof(first));
    memset(&args, 0, sizeof(args));
    args.path = path;
    ASSERT_TRUE(break_keyring_lock_acquire(&first, fd));
    ASSERT_TRUE(platform_thread_create(&thread, keyring_lock_try_thread_main, &args));
    while (!test_atomic_load(&args.started)) test_sleep_ms(1u);
    platform_thread_join(thread);
    ASSERT_EQ(args.result, BREAK_KEYRING_LOCK_TRY_BUSY);
    ASSERT_TRUE(break_keyring_lock_release(&first));
    ASSERT_EQ(TEST_CLOSE(fd), 0);
    ASSERT_EQ(remove(path), 0);
}
```

无争用用例直接创建 `BreakKeyringLock second = {0}`，断言 `break_keyring_lock_try_acquire(&second, fd) == BREAK_KEYRING_LOCK_TRY_OK`，随后调用 release。参数校验断言为 `BREAK_KEYRING_LOCK_TRY_FAILED`，不能复用布尔真假。

- [ ] **Step 2: 运行并确认 RED。**

```bash
cmake --build build-aoi-net -j2 --target test_keyring_lock && \
  ctest --test-dir build-aoi-net --output-on-failure -R '^test_keyring_lock$'
```

预期：编译因 `BREAK_KEYRING_LOCK_TRY_BUSY` 和 `break_keyring_lock_try_acquire` 未定义而失败，`&&` 阻止继续运行旧二进制。

- [ ] **Step 3: 实现最小非阻塞 API。**

POSIX 使用 `flock(fd, LOCK_EX | LOCK_NB)`，仅 `EWOULDBLOCK` 返回 `BUSY`，`EINTR` 重试，其余错误为 `FAILED`。Win32 使用 `LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY`，仅 `ERROR_LOCK_VIOLATION` 返回 `BUSY`，其余错误为 `FAILED`。成功时设置 `locked=true`；所有失败路径保持 `locked=false`，调用者仍负责关闭 fd。既有阻塞函数不改签名或行为。

```c
BreakKeyringLockTryResult break_keyring_lock_try_acquire(BreakKeyringLock *lock, int fd) {
    if (!lock || fd < 0) return BREAK_KEYRING_LOCK_TRY_FAILED;
    memset(lock, 0, sizeof(*lock));
    lock->fd = fd;
#if defined(_WIN32)
    HANDLE handle = (HANDLE)_get_osfhandle(fd);
    if (handle == INVALID_HANDLE_VALUE) return BREAK_KEYRING_LOCK_TRY_FAILED;
    if (!LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                    0u, MAXDWORD, MAXDWORD, &lock->overlapped)) {
        return GetLastError() == ERROR_LOCK_VIOLATION ? BREAK_KEYRING_LOCK_TRY_BUSY
                                                      : BREAK_KEYRING_LOCK_TRY_FAILED;
    }
#else
    while (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        if (errno == EINTR) continue;
        return errno == EWOULDBLOCK ? BREAK_KEYRING_LOCK_TRY_BUSY
                                    : BREAK_KEYRING_LOCK_TRY_FAILED;
    }
#endif
    lock->locked = true;
    return BREAK_KEYRING_LOCK_TRY_OK;
}
```

- [ ] **Step 4: 扩展 Win32 源码合同。**

在 `test_keyring_lock_windows.cmake` 新增必需 token：`LOCKFILE_FAIL_IMMEDIATELY`、`ERROR_LOCK_VIOLATION`；另读取 POSIX 分支要求 `LOCK_NB` 与 `EWOULDBLOCK`。合同输出继续明确“不是 Windows 构建或运行证据”。

- [ ] **Step 5: 运行普通与 sanitizer 定向测试。**

```bash
cmake --build build-aoi-net -j2 --target test_keyring_lock
ctest --test-dir build-aoi-net --output-on-failure -R '^test_keyring_lock'
cmake --build build-aoi-asan -j2 --target test_keyring_lock
ctest --test-dir build-aoi-asan --output-on-failure -R '^test_keyring_lock$'
cmake --build build-aoi-tsan -j2 --target test_keyring_lock
ctest --test-dir build-aoi-tsan --output-on-failure -R '^test_keyring_lock$'
```

预期：三树通过，无 sanitizer 报告。

- [ ] **Step 6: 做变异并恢复。**

临时把 Win32 `LOCKFILE_FAIL_IMMEDIATELY` 删除，运行源码合同必须失败；临时删除源码合同要求的 `LOCK_NB` token，合同也必须失败。再临时把 `EWOULDBLOCK` 映射为 `FAILED`，行为测试必须失败。全部恢复后重跑 Step 5 的普通测试，不在主线程中制造永久阻塞变异。

- [ ] **Step 7: 提交。**

```bash
git add engine/src/platform/keyring_lock.h engine/src/platform/keyring_lock.c \
  engine/tests/test_keyring_lock.c engine/tests/test_keyring_lock_windows.cmake
git commit -m "platform: add nonblocking keyring lock acquisition"
```

---

### Task 2: 严格共享快照、刷新与解析 fuzz

**Files:**
- Create: `engine/apps/core_app/core_app_identity_shared.h`
- Create: `engine/apps/core_app/core_app_identity_shared.c`
- Create: `engine/tests/test_core_app_identity_shared.c`
- Create: `engine/tests/fuzz_core_app_identity_shared.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1 的 `break_keyring_lock_try_acquire` 和 `break_keyring_lock_release`；`PlatformAtomicWriter` 本任务只用于后续接口定义。
- Produces: 后续任务共用的公共接口。

```c
#define CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES 1024u
#define CORE_APP_IDENTITY_SHARED_MAX_SLOTS 8u

typedef enum CoreAppIdentitySharedResult {
    CORE_APP_IDENTITY_SHARED_OK = 0,
    CORE_APP_IDENTITY_SHARED_BUSY,
    CORE_APP_IDENTITY_SHARED_FAILED,
    CORE_APP_IDENTITY_SHARED_CONFLICT,
    CORE_APP_IDENTITY_SHARED_OVERLOAD,
    CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN
} CoreAppIdentitySharedResult;

typedef enum CoreAppIdentitySharedStage {
    CORE_APP_IDENTITY_SHARED_STAGE_NONE = 0,
    CORE_APP_IDENTITY_SHARED_STAGE_OPEN,
    CORE_APP_IDENTITY_SHARED_STAGE_LOCK,
    CORE_APP_IDENTITY_SHARED_STAGE_READ,
    CORE_APP_IDENTITY_SHARED_STAGE_PARSE,
    CORE_APP_IDENTITY_SHARED_STAGE_WRITE,
    CORE_APP_IDENTITY_SHARED_STAGE_COMMIT,
    CORE_APP_IDENTITY_SHARED_STAGE_UNLOCK,
    CORE_APP_IDENTITY_SHARED_STAGE_CLOSE
} CoreAppIdentitySharedStage;

typedef struct CoreAppIdentitySharedOutcome {
    CoreAppIdentitySharedResult result;
    CoreAppIdentitySharedStage stage;
    bool changed;
} CoreAppIdentitySharedOutcome;

typedef struct CoreAppIdentitySharedConfig {
    const char *path;
    u32 slot_capacity;
} CoreAppIdentitySharedConfig;

typedef struct CoreAppIdentityShared CoreAppIdentityShared;

CoreAppIdentityShared *core_app_identity_shared_create(
    const CoreAppIdentitySharedConfig *config, CoreAppIdentitySharedOutcome *outcome);
void core_app_identity_shared_destroy(CoreAppIdentityShared *shared);
CoreAppIdentitySharedOutcome core_app_identity_shared_refresh(CoreAppIdentityShared *shared);
CoreAppIdentitySharedOutcome core_app_identity_shared_resolve(
    CoreAppIdentityShared *shared, const u8 key_id[8], u32 candidate_slot,
    u32 *preferred_slot);
bool core_app_identity_shared_lookup(const CoreAppIdentityShared *shared,
                                     const u8 key_id[8], u32 *preferred_slot);
u32 core_app_identity_shared_count(const CoreAppIdentityShared *shared);

typedef struct CoreAppIdentitySharedRecord {
    u8 key_id[8];
    u32 preferred_slot;
} CoreAppIdentitySharedRecord;
```

记录类型供生产快照和测试解析共同使用；只有下列解析、编码和故障入口是测试专用，并只在 `CORE_APP_IDENTITY_SHARED_TESTING` 下声明：

```c
CoreAppIdentitySharedResult core_app_identity_shared_parse_for_test(
    const void *data, usize size, u32 slot_capacity,
    CoreAppIdentitySharedRecord *records, u32 *count);
bool core_app_identity_shared_encode_for_test(
    const CoreAppIdentitySharedRecord *records, u32 count,
    char *text, usize capacity, usize *size);
void core_app_identity_shared_fault_for_test(CoreAppIdentityShared *shared, u32 fault_mask);
```

故障位从 bit0 依次表示 sidecar open、lock、read、atomic open、atomic write、commit not committed、commit durability unknown、unlock、close；正式 core_app 不定义 `CORE_APP_IDENTITY_SHARED_TESTING`。

- [ ] **Step 1: 写严格读取和刷新测试。**

至少新增以下用例，断言结果、stage、count 和最后确认快照；每个名称都对应一个带完整夹具和断言体的独立测试实现，不能只声明函数名：

- `shared_identity_first_open_is_empty_but_refresh_missing_fails`：首次 `create` 返回非 NULL、`OK/NONE`、count=0；`refresh` 返回 `FAILED/READ`，count 仍为0。
- `shared_identity_loads_sorted_records_and_allows_duplicate_slots`：两条身份都可查询且槽均为1，count=2，第二次 refresh 为 `OK/changed=false`。
- `shared_identity_rejects_duplicate_identity_and_noncanonical_order`：分别放入重复身份和逆序身份文件，`create` 返回 NULL、`FAILED/PARSE`。
- `shared_identity_rejects_zero_identity_bad_slot_and_bad_lines`：全零身份、槽8、缺换行、两个空格、大写 hex、额外字段和超长行逐一拒绝，不能把合法前缀提交到内存。
- `shared_identity_refresh_adds_only_new_records`：refresh 后 count 从2到3，新身份可查询，两个旧身份的槽不变。
- `shared_identity_refresh_rejects_changed_or_removed_records`：删除第二条或修改第一条槽均返回 `CONFLICT/PARSE`，count/lookup 与刷新前完全一致。
- `shared_identity_busy_open_returns_busy_without_snapshot`：另一 fd 持有 sidecar 时 create/refresh 返回 `BUSY/LOCK`，不读取或修改数据文件。
- `shared_identity_read_fault_preserves_last_good_snapshot`：先加载两条合法记录，再注入 read fault，返回 `FAILED/READ`，count/lookup 保持两条。

夹具写入的合法文件必须精确为：

```text
# core_app shared identity directory 1
6465766963653061 1
6465766963653062 1
```

`refresh` 新增第三条后 count 从 2 变 3；删除第二条或将首条槽改为 2 必须返回 `CONFLICT` 且 count/lookup 不变。首次 `ENOENT` 创建为空对象，随后 `refresh` 对仍不存在的数据文件返回 `FAILED/READ`。

- [ ] **Step 2: 写 fuzz 入口并注册 smoke。**

`fuzz_core_app_identity_shared.c` 复用现有 `fuzz_prediction_wire.c` 的 RNG 和 standalone/libFuzzer 双模式，使用种子 97。合法种子为上述两条记录。每次迭代随机翻转、插入、删除、截断，并覆盖槽号、hex 和记录顺序。

不变量：

```c
u32 count = 0u;
CoreAppIdentitySharedResult result = core_app_identity_shared_parse_for_test(
    mutated, mutated_size, 8u, records, &count);
if (result != CORE_APP_IDENTITY_SHARED_OK) {
    if (count != 0u) return 1;
    return 0;
}
if (!core_app_identity_shared_encode_for_test(records, count, encoded,
                                               sizeof(encoded), &encoded_size)) {
    return 1;
}
return encoded_size == mutated_size && memcmp(encoded, mutated, mutated_size) == 0 ? 0 : 1;
```

在 CMake 增加 `EXCLUDE_FROM_ALL` 目标和：

```cmake
add_test(NAME fuzz_core_app_identity_shared_smoke
         COMMAND fuzz_core_app_identity_shared 2000 97)
set_tests_properties(fuzz_core_app_identity_shared_smoke PROPERTIES LABELS "fuzz")
```

- [ ] **Step 3: 运行并确认 RED。**

```bash
cmake --build build-aoi-net -j2 --target test_core_app_identity_shared fuzz_core_app_identity_shared
```

预期：新头文件/实现不存在或符号未定义，构建失败。先建测试目标不是伪造行为 RED；实现后还必须用 Step 7 的行为变异证明测试有效。

- [ ] **Step 4: 实现固定容量快照和严格解析。**

`CoreAppIdentityShared` 内嵌 1024 条记录、路径与有界读缓冲；创建后不再按身份数分配。解析先写临时记录数组，全部成功才替换快照。只接受小写 hex、一个空格、0..`slot_capacity-1` 的一位槽号、LF、精确头部、严格升序身份和最多 1024 条。拒绝内嵌 NUL、超长文件、重复身份、全零身份和非规范顺序；允许重复槽。

`create` 校验 `slot_capacity` 为 1..8、路径非空且 `.lock` 可放入固定缓冲。首次数据文件 `ENOENT` 返回空对象；其他错误返回 NULL 和具体 outcome。`lookup` 只读最后确认快照，零身份和空指针返回 false。

- [ ] **Step 5: 实现 sidecar 读取协议和刷新。**

每次 create/refresh 都打开 `<path>.lock`，用 Task 1 三态锁获取，在锁内读取最新文件。运行期刷新要求旧快照是新快照的不可变子集；发现删除/修改返回 `CONFLICT/PARSE`，不得部分提交。所有出口都释放锁并关闭 fd；本任务遇到 unlock/close 故障返回 `FAILED` 对应 stage，不把它误记为成功刷新。`BUSY` 不读数据文件。

- [ ] **Step 6: 运行单元、fuzz 和三树测试。**

```bash
cmake --build build-aoi-net -j2 --target test_core_app_identity_shared fuzz_core_app_identity_shared
ctest --test-dir build-aoi-net --output-on-failure \
  -R '^(test_core_app_identity_shared|fuzz_core_app_identity_shared_smoke)$'
cmake --build build-aoi-asan -j2 --target test_core_app_identity_shared fuzz_core_app_identity_shared
ctest --test-dir build-aoi-asan --output-on-failure \
  -R '^(test_core_app_identity_shared|fuzz_core_app_identity_shared_smoke)$'
cmake --build build-aoi-tsan -j2 --target test_core_app_identity_shared
ctest --test-dir build-aoi-tsan --output-on-failure -R '^test_core_app_identity_shared$'
if test -x build-aoi-asan/engine/fuzz_core_app_identity_shared; then
  build-aoi-asan/engine/fuzz_core_app_identity_shared 20000 97
else
  test -x build-aoi-asan/fuzz_core_app_identity_shared && \
    build-aoi-asan/fuzz_core_app_identity_shared 20000 97
fi
```

两个候选路径都不存在时命令必须失败，不能跳过。预期：测试全绿，20,000 次 ASan+UBSan fuzz 无诊断。

- [ ] **Step 7: 做关键变异并恢复。**

分别临时：允许重复身份、误拒重复槽、忽略非规范顺序、刷新时部分替换、刷新不重新读取、`BUSY` 仍继续读。每项必须使至少一个单元测试失败；解析长度少检查一项必须使 fuzz 或坏文件用例失败。恢复后重跑 Step 6 的普通测试。

- [ ] **Step 8: 提交。**

```bash
git add engine/apps/core_app/core_app_identity_shared.h \
  engine/apps/core_app/core_app_identity_shared.c \
  engine/tests/test_core_app_identity_shared.c \
  engine/tests/fuzz_core_app_identity_shared.c engine/CMakeLists.txt
git commit -m "core_app: add strict shared identity snapshots"
```

---

### Task 3: 原子登记、容量与真实写进程竞争

**Files:**
- Modify: `engine/apps/core_app/core_app_identity_shared.c`
- Modify: `engine/tests/test_core_app_identity_shared.c`
- Create: `engine/tests/test_core_app_identity_shared_process.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 2 的全部类型和解析实现。
- Produces: 完整 `core_app_identity_shared_resolve`；独立进程命令协议：

```text
test_core_app_identity_shared_process hold DATA_FILE READY_FILE RELEASE_FILE
test_core_app_identity_shared_process register DATA_FILE KEY_ID_HEX CANDIDATE_SLOT
```

`hold` 锁 `DATA_FILE.lock`，原子写 READY 后等待 RELEASE，最长 15 秒；`register` 调用真实 create/resolve，只有 `OK` 或 `DURABILITY_UNKNOWN` 返回 0。

- [ ] **Step 1: 写登记与容量测试。**

新增独立测试并实现完整断言体：

- `shared_identity_resolve_persists_new_identity`：登记 A/槽1返回 `OK/changed=true/preferred=1`，重建对象后 lookup 仍为1，文件恰有一条规范记录。
- `shared_identity_resolve_adopts_first_committed_preference`：第一进程提交 A/槽1后，第二进程以 A/槽0登记，返回 `OK/changed=false/preferred=1`，文件不重写。
- `shared_identity_resolve_allows_same_slot_for_different_identities`：A、B 都登记槽1成功，count=2且身份严格升序。
- `shared_identity_resolve_rejects_zero_identity_and_bad_candidate`：全零身份和槽8均返回 `FAILED/WRITE`，目标文件不变。
- `shared_identity_resolve_full_returns_overload_without_writing`：1024条后登记新身份返回 `OVERLOAD/WRITE`，文件 SHA-256 不变。
- `shared_identity_resolve_precommit_faults_keep_target_and_snapshot`：atomic open/write/not-committed 三类故障均为 `FAILED/changed=false`，目标与最后确认快照不变。
- `shared_identity_resolve_durability_unknown_exposes_value_and_changed`：返回 `DURABILITY_UNKNOWN/changed=true`，preferred 与 lookup 为新值，诊断不是完整持久化成功。
- `shared_identity_resolve_unlock_failure_requires_refresh`：rename 后注入 unlock fault，返回 `FAILED/UNLOCK/changed=true`，下一次写入前必须重新读取判账。

断言 `preferred_slot` 只在 `OK` 或 `DURABILITY_UNKNOWN` 有效。`changed` 只在实际 rename 后为 true；已知身份无重写为 false。容量夹具直接生成 1024 条规范记录，再登记第 1025 个身份，必须 `OVERLOAD` 且文件 SHA-256 不变。

- [ ] **Step 2: 写确定性多进程 RED 测试。**

POSIX 用 `fork`、pipe 和 `test_fork.h` 的 deadline helper：父、子都在空文件时创建对象。子先登记 B/槽1，父收到通知后登记 A/槽0；父的正确实现必须在锁内读到 B 并合并。随后子 refresh 必须看到 A 和 B。第二个场景子先登记 A/槽1，父以同一 A/槽0登记，父必须采用 1，最终只有一条 A。

```c
if (pid == 0) {
    u32 preferred = 99u;
    CoreAppIdentitySharedOutcome outcome = core_app_identity_shared_resolve(
        child, k_key_b, 1u, &preferred);
    int ok = outcome.result == CORE_APP_IDENTITY_SHARED_OK && preferred == 1u;
    (void)write(child_to_parent[1], &ok, sizeof(ok));
    (void)read(parent_to_child[0], &ok, sizeof(ok));
    _exit(ok && core_app_identity_shared_count(child) == 2u ? 0 : 1);
}
```

所有 pipe 读写和 `waitpid` 都使用 deadline helper，失败时 kill/reap 子进程并清理 `.lock`、数据文件和临时文件。

- [ ] **Step 3: 运行并确认 RED。**

```bash
cmake --build build-aoi-net -j2 --target test_core_app_identity_shared && \
  ctest --test-dir build-aoi-net --output-on-failure -R '^test_core_app_identity_shared$'
```

预期：`core_app_identity_shared_resolve` 链接失败，或首版 stub 对新身份返回 `FAILED`，登记和并发用例失败；`&&` 阻止编译失败后运行旧二进制。

- [ ] **Step 4: 实现锁内原子登记。**

`resolve` 不调用会丢更新的“保存整个旧快照”。固定流程为：校验输入 → sidecar try lock → 锁内读取 → 检查旧快照不可变子集 → 查询身份 → 已存在则采用其槽并返回 `OK/changed=false` → 不存在则合并排序并检查容量 → atomic open/write/commit_status → 检查 unlock/close → 更新最后确认快照。

先定义两个文件内 helper，后续代码不得另起同名不同义函数：

```c
static CoreAppIdentitySharedOutcome shared_outcome(
    CoreAppIdentitySharedResult result, CoreAppIdentitySharedStage stage, bool changed) {
    CoreAppIdentitySharedOutcome outcome;
    outcome.result = result;
    outcome.stage = stage;
    outcome.changed = changed;
    return outcome;
}

static void shared_replace_confirmed(CoreAppIdentityShared *shared,
                                     const CoreAppIdentitySharedRecord *records, u32 count) {
    memcpy(shared->records, records, count * sizeof(shared->records[0]));
    shared->count = count;
}
```

提交段使用同一结果类型：

```c
PlatformAtomicCommitResult committed = platform_atomic_writer_commit_status(writer);
writer = NULL;
if (committed == PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED) {
    return shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                          CORE_APP_IDENTITY_SHARED_STAGE_COMMIT, false);
}
shared_replace_confirmed(shared, merged, merged_count);
if (committed == PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN) {
    return shared_outcome(CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN,
                          CORE_APP_IDENTITY_SHARED_STAGE_COMMIT, true);
}
return shared_outcome(CORE_APP_IDENTITY_SHARED_OK,
                      CORE_APP_IDENTITY_SHARED_STAGE_NONE, true);
```

atomic open/write 失败必须 abort writer 并保留目标。unlock/close 在 rename 后失败时返回 `FAILED` 对应 stage、`changed=true`，本次不得直接把待登记状态当成完整成功；下一次调用先重新读取判账。所有故障位只在测试编译生效，真实清理仍执行。

- [ ] **Step 5: 实现独立进程工具。**

`hold` 使用 Task 1 的阻塞锁 API，READY/RELEASE 只做测试同步；READY 通过同目录临时文件加 rename 发布，避免 CMake 读到半行。`register` 解析恰好 16 个 hex 和 0..7 的十进制槽，调用公共 API；遇 `BUSY` 时每 1ms 重试、1 秒后失败，其余结果立即返回。输出 result/stage/changed/preferred，不输出任何 PSK。只有最终 `OK` 或 `DURABILITY_UNKNOWN` 返回进程码0。将工具加入 UNIX 测试构建，供 Task 5/6 的真实场景使用；本任务自己的 fork 测试已经提供确定性双进程竞争证据。

- [ ] **Step 6: 运行普通、ASan、TSan 与独立进程复核。**

```bash
cmake --build build-aoi-net -j2 --target test_core_app_identity_shared test_core_app_identity_shared_process
ctest --test-dir build-aoi-net --output-on-failure -R '^test_core_app_identity_shared$'
cmake --build build-aoi-asan -j2 --target test_core_app_identity_shared
ctest --test-dir build-aoi-asan --output-on-failure -R '^test_core_app_identity_shared$'
cmake --build build-aoi-tsan -j2 --target test_core_app_identity_shared
ctest --test-dir build-aoi-tsan --output-on-failure -R '^test_core_app_identity_shared$'
```

预期：父子进程用例在三树通过；独立工具可以构建。不得以工具未直接接入 CTest 为由跳过 fork 竞争用例。

- [ ] **Step 7: 做更新丢失变异并恢复。**

临时把锁内读取替换为直接使用旧快照，Step 2 的父子用例必须因子 refresh 检测到 B 被删除或最终丢 B 而失败。再分别变异：第二个相同身份覆盖第一个偏好、提交失败后清除 pending、atomic write 失败仍替换快照、误拒相同槽、unlock 失败仍返回完整成功。每项必须判红。恢复后重跑普通与 ASan。

- [ ] **Step 8: 提交。**

```bash
git add engine/apps/core_app/core_app_identity_shared.c \
  engine/tests/test_core_app_identity_shared.c \
  engine/tests/test_core_app_identity_shared_process.c engine/CMakeLists.txt
git commit -m "core_app: atomically register shared identity slots"
```

---

### Task 4: transport 与 CLI 的共享偏好槽接线

**Files:**
- Modify: `engine/apps/core_app/core_app_identity_shared.h`（仅补 transport 所需注释，不改接口）
- Modify: `engine/apps/core_app/core_app_net_transport.h`
- Modify: `engine/apps/core_app/core_app_net_transport.c`
- Modify: `engine/apps/core_app/main.c`
- Modify: `engine/tests/test_core_app_net_transport.c`
- Modify: `engine/tests/test_core_app_target_contract.cmake`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: `core_app_identity_shared_create/destroy/resolve/lookup`。
- Produces:

```c
const char *identity_directory_shared_file;
```

实际编辑时把该字段加入 `CoreAppNetTransportConfig`，放在 `identity_directory_file` 后，不重排既有字段。命令行为 `--identity-directory-shared-file PATH`。本任务只接即时登记和偏好迁移；周期故障恢复与完整诊断在 Task 6 增量完成。

- [ ] **Step 1: 写配置和 CLI RED 测试。**

transport 用例：

- `shared_identity_requires_keyring_and_rejects_local_directory`：共享加 PSK、共享加本地目录分别返回 NULL，共享加 keyring 创建成功并正常释放。
- `shared_identity_reconnect_uses_recorded_slot_after_restart`：B先占槽0、A占槽1，完整停止并启动后，A从默认槽0最终迁回槽1。
- `shared_identity_reclaim_waits_for_pending_close`：复用现有 World transition seam，目标异步关闭未完成时不迁移，完成后迁移且旧堆资源不泄漏。
- `shared_identity_default_off_preserves_local_directory_behavior`：不设置共享路径时既有本地目录重连用例、文件和 trace 保持不变。

配置用例分别验证：共享加 PSK 返回 NULL；共享加本地目录返回 NULL；共享加 keyring 创建成功。重连用例沿用现有 `RingFixture`：B 先占槽0、A 占槽1，完整停止并启动后，A 初始最低空闲槽为0，最终必须回槽1。pending-close 用例复制现有 World transition seam，证明目标槽完全释放前不迁移，释放后迁移且旧堆资源不泄漏。

CLI 用例：

```cmake
expect_exit(shared_identity_empty 2 --identity-directory-shared-file=)
expect_last_error(shared_identity_empty
    "--identity-directory-shared-file requires a nonempty path")
expect_exit(shared_identity_requires_keyring 2 ${interest_network}
    --identity-directory-shared-file shared.dir)
expect_last_error(shared_identity_requires_keyring
    "--identity-directory-shared-file requires --keyring-file")
expect_exit(shared_identity_conflicts_local 2 ${interest_network}
    --identity-directory-file local.dir --identity-directory-shared-file shared.dir)
expect_last_error(shared_identity_conflicts_local
    "--identity-directory-shared-file conflicts with --identity-directory-file")
```

另定义并验证合法 keyring 组合，在 help 中断言新选项存在。CLI 先检查两个目录选项互斥，再检查共享模式的 keyring 前提，因此上述 conflict 用例不会被错误短路成 keyring 错误：

```cmake
set(shared_keyring_network --network --bind 127.0.0.1:0 --tls-cert c.pem --tls-key k.pem
    --keyring-file shared.keyring --port-file port.txt)
expect_runtime_failed(shared_identity_reaches_runtime ${shared_keyring_network}
    --identity-directory-shared-file shared.dir)
if(NOT help_out MATCHES "--identity-directory-shared-file PATH")
    record_error("help does not list --identity-directory-shared-file PATH: ${help_out}")
endif()
```

- [ ] **Step 2: 运行并确认 RED。**

```bash
cmake --build build-aoi-net -j2 --target test_core_app_net_transport core_app && \
  ctest --test-dir build-aoi-net --output-on-failure \
    -R '^(test_core_app_net_transport|test_core_app_target_contract)$'
```

预期：配置字段和 CLI 未定义导致编译/断言失败；`&&` 阻止编译失败后运行旧二进制，不得把旧二进制的 unknown option 当作 transport RED 的全部证据。

- [ ] **Step 3: 接入配置、启动与销毁。**

在 transport 增加共享对象指针、512 字节路径、60 tick 计数、同步周期标志，以及每槽 `identity_shared_pending` 和 `identity_shared_candidate`。create 检查互斥/keyring 并复制路径；`net_start` 在既有本地目录加载位置改用 `identity_directory_shared` stage 创建共享对象，失败走同一回滚。`net_destroy` 只在 reactor 已停止且全局 AUTH 已清除后销毁共享对象；失败保留 transport 时不得留下悬空指针。

将 `apps/core_app/core_app_identity_shared.c` 加入 core_app 与 `test_core_app_net_transport` 源列表，测试目标增加 `CORE_APP_IDENTITY_SHARED_TESTING=1`，正式 core_app 不增加该宏。

- [ ] **Step 4: 实现认证后即时登记和偏好迁移。**

新认证时保存首次槽为 candidate，非零 `key_id` 调用 `resolve`。只有 `OK` 或 `DURABILITY_UNKNOWN` 清除 pending；其余结果保留 candidate，后续同步周期重试。`net_slot_add`、关闭/释放初始化和清理 pending；`net_slot_move` 搬移这两个每槽字段。

偏好查询统一走一个 helper：共享模式用 `lookup`，本地模式使用原数组。共享分支目标仍必须经 `net_slot_reusable`，目标等于当前槽时不移动。零身份沿用现有不参与回收规则。

- [ ] **Step 5: 接 CLI 和 help。**

在 `main.c` 复制本地目录选项的解析模式，新增非空错误、keyring 前提和互斥错误；`net_option_seen` 规则不变。CLI 前提检查在 `core_app_net_transport_create` 之前执行，库层仍独立拒绝非法直接调用。

- [ ] **Step 6: 运行 transport、CLI 与默认回归。**

```bash
cmake --build build-aoi-net -j2 --target test_core_app_net_transport core_app
ctest --test-dir build-aoi-net --output-on-failure \
  -R '^(test_core_app_net_transport|test_core_app_target_contract|test_core_app_network)$'
cmake --build build-aoi-asan -j2 --target test_core_app_net_transport
ctest --test-dir build-aoi-asan --output-on-failure -R '^test_core_app_net_transport$'
cmake --build build-aoi-tsan -j2 --target test_core_app_net_transport
ctest --test-dir build-aoi-tsan --output-on-failure -R '^test_core_app_net_transport$'
```

预期：既有 125 项 transport 和 41 项 network 用例无回归，新增用例通过，ASan 无泄漏。

- [ ] **Step 7: 做迁移变异并恢复。**

临时让共享 helper 永远查不到偏好，重连测试必须在槽号断言失败；临时恢复只检查 `keys==0` 的目标复用条件，pending-close 用例必须失败；临时允许共享加 PSK，配置和 CLI 用例必须失败。恢复后重跑 Step 6 普通测试。

- [ ] **Step 8: 提交。**

```bash
git add engine/apps/core_app/core_app_identity_shared.h \
  engine/apps/core_app/core_app_net_transport.h \
  engine/apps/core_app/core_app_net_transport.c engine/apps/core_app/main.c \
  engine/tests/test_core_app_net_transport.c \
  engine/tests/test_core_app_target_contract.cmake engine/CMakeLists.txt
git commit -m "core_app: connect shared identity slots to transport"
```

---

### Task 5: 真实双实例 World 槽迁移

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c`
- Create: `engine/tests/test_core_app_network_shared_identity.cmake`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 4 的真实 core_app 共享模式；现有 `client_auth_with_key`、`world_peer_init_ex`、`world_receive_attempt`、`world_send_control`。
- Produces: 客户端调用与文件协议：

```text
test_core_app_net_client PORT_FILE REPORT_FILE world-slot EXPECTED_SLOT HOLD_FILE
CORE_APP_TEST_PSK=<64 hex> CORE_APP_TEST_KEY_ID=<16 hex>
```

`world-slot` 在 `${REPORT_FILE}.initial` 原子写入首个完整 World 中的自身槽，在 `${REPORT_FILE}.ready` 原子写入达到 EXPECTED_SLOT 的自身槽；内容均含 `slot`、16 位小写 identity 和 `packets`。随后等待 HOLD_FILE 出现再关闭。报告发布使用临时文件加 rename，CMake 不读半行。

- [ ] **Step 1: 注册真实场景并先得到 RED。**

添加 `test_core_app_network_shared_identity`，传入 `CORE_APP`、`NET_CLIENT`、keyring、TLS fixture、资产和独立工作目录。第一版脚本启动 Task 4 的共享服务端，再以 `world-slot` 调客户端；当前客户端因不识别该模式退出 2，这就是新端到端行为的 RED。运行：

```bash
cmake --build build-aoi-net -j2 --target core_app test_core_app_net_client
ctest --test-dir build-aoi-net --output-on-failure -R '^test_core_app_network_shared_identity$'
```

- [ ] **Step 2: 实现 `world-slot` 客户端。**

仅在该模式读取 `CORE_APP_TEST_KEY_ID` 并调用 `client_auth_with_key`，其他模式继续使用默认 `coreapp1`。收到第一个 full 后，以组件10匹配本客户端身份并记录槽；写 `.initial` 后 ACK 每个 World 包并继续接收，直到自身槽等于预期值。读取必须使用 World 重建结果，不能使用服务端日志或本地分配猜测。

定义且只定义一个自身槽查找 helper，要求身份唯一且 flag bit0 已占用：

```c
static bool world_slot_find_own(const WorldPeer *peer, const u8 key_id[8], u32 *out_slot) {
    const u64 wanted = le64(key_id);
    bool found = false;
    *out_slot = 0u;
    for (u32 i = 0u; i < NET_CLIENT_WORLD_PREDICTION_SLOTS; ++i) {
        const Entity entity = {3u + i, 1u};
        const u32 *flags = (const u32 *)world_get_component(peer->world, entity, 9u);
        const u64 *identity = (const u64 *)world_get_component(peer->world, entity, 10u);
        if (!flags || !identity || (*flags & 1u) == 0u || *identity != wanted) continue;
        if (found) return false;
        found = true;
        *out_slot = i;
    }
    return found;
}

while (!done && packets++ < 64u) {
    WorldAttempt attempt;
    check(world_send_control(&client, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, &last) &&
          world_receive_attempt(&client, &peer, &attempt),
          "world_slot_packet_progress");
    last = attempt;
    done = world_slot_find_own(&peer, key_id, &actual_slot) &&
           actual_slot == expected_slot;
}
```

若首包即目标，仍要写 initial/ready，但至少保留完整 World 校验和组件10身份校验。`HOLD_FILE` 等待采用现有 `now_ms` 加 `nanosleep`，15 秒超时失败；所有退出路径释放 World peer 和客户端。

- [ ] **Step 3: 实现可控后台进程驱动。**

CMake 脚本提供 `start_process(tag, command...)`、`wait_file(path)`、`wait_report(path, expected_slot)`、`wait_process(tag)` 和失败清理。后台包装进程把真实退出码写入 `${tag}.rc`，不能从另一个 shell 对非子进程使用 `wait PID` 并取得状态。服务端使用 `--frames 10000 --net-poll-ms 1`，自然到时退出；所有 client/helper 也有独立超时，失败路径 kill/reap，不留下后台任务。

```cmake
function(start_process tag)
    set(command_text "")
    foreach(arg IN LISTS ARGN)
        string(REPLACE "'" "'\"'\"'" quoted_arg "${arg}")
        string(APPEND command_text "'${quoted_arg}' ")
    endforeach()
    file(REMOVE "${WORK_DIR}/${tag}.pid" "${WORK_DIR}/${tag}.rc"
                "${WORK_DIR}/${tag}.out" "${WORK_DIR}/${tag}.err")
    execute_process(COMMAND sh -c
        "{ ${command_text}> '${WORK_DIR}/${tag}.out' 2> '${WORK_DIR}/${tag}.err'; rc=\$?; echo \$rc > '${WORK_DIR}/${tag}.rc'; exit \$rc; } & echo \$! > '${WORK_DIR}/${tag}.pid'"
        RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "could not start ${tag}")
    endif()
endfunction()

function(wait_process tag)
    wait_file("${WORK_DIR}/${tag}.rc")
    file(READ "${WORK_DIR}/${tag}.rc" rc)
    string(STRIP "${rc}" rc)
    if(NOT rc MATCHES "^[0-9]+$" OR NOT rc EQUAL 0)
        file(READ "${WORK_DIR}/${tag}.out" out)
        file(READ "${WORK_DIR}/${tag}.err" err)
        message(FATAL_ERROR "${tag} exited ${rc}:\n${out}${err}")
    endif()
endfunction()
```

`wait_file` 每 50ms 检查一次，15 秒超时；`wait_report` 在文件存在后要求完整匹配 `slot=<期望值>` 和调用方预期的 identity，超时同样终止并清理全部 PID。

场景 A：

1. 实例 A 启动共享目录和 World prediction。
2. 启动 B（device0b，期望槽0），等待 ready；保持 B 连接。
3. 启动 C（device0c，期望槽1），等待 ready；保持 C 连接。
4. 启动 A（device0a，期望槽2），等待 ready。共享文件必须含 A→2，且默认分配与目录证据可区分。
5. 创建三个 HOLD 释放文件，等待客户端和实例 A 正常结束。

场景 B：

1. 实例 B 使用同一共享目录、不同端口文件启动。
2. D 占槽0、B 占槽1、C 占槽2，三者保持连接。
3. 启动 A，预期最终槽2；等待 `.initial` 必须为槽3，证明偏好槽被占用时没有抢占，也没有把默认槽当成迁移成功。
4. 只释放 C。C 完成真实关闭后，A 的 World 视图必须从3迁到2并写 ready。
5. 释放其余客户端，等待实例 B 正常结束。最终文件仍只有 A 的一条偏好2记录。

每个 keyring PSK 都是测试固定值，经环境传给对应进程，不出现在命令行、报告或文档中。

- [ ] **Step 4: 运行真实场景并确认 GREEN。**

```bash
cmake --build build-aoi-net -j2 --target core_app test_core_app_net_client
ctest --test-dir build-aoi-net --output-on-failure -R '^test_core_app_network_shared_identity$'
cmake --build build-aoi-asan -j2 --target core_app test_core_app_net_client
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-aoi-asan --output-on-failure \
  -R '^test_core_app_network_shared_identity$'
```

预期：两实例、全部客户端均返回0，initial=3、final=2，端口文件被清理，无 sanitizer 报告。

- [ ] **Step 5: 做端到端变异并恢复。**

临时让 transport 的共享 `lookup` 永远失败，重建 core_app 后场景 B 必须停在 initial=3 并超时，而场景 A 的首次登记仍成功；临时让偏好占用时直接覆盖目标槽，场景 B 必须在 initial/状态所有权断言失败。恢复后重跑普通场景一次，确认不是旧二进制或静态报告造成的假绿。

- [ ] **Step 6: 提交。**

```bash
git add engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_network_shared_identity.cmake engine/CMakeLists.txt
git commit -m "test core app shared identity across server instances"
```

---

### Task 6: 运行期故障、周期恢复与可观测性

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.c`
- Modify: `engine/tests/test_core_app_net_transport.c`
- Create: `engine/tests/test_core_app_network_shared_identity_faults.cmake`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 3 的 outcome/result/stage、Task 5 的客户端和进程工具。
- Produces: `event=identity_directory_shared` trace，至少包含 `result`、`stage`、`operation`；相同持续故障不逐 tick 刷屏，恢复有记录。停止时输出 `event=network_identity_shared_stats`，包含 `busy`、`conflict`、`overload`、`failed`、`durability_unknown`、`saved`、`loaded`、`recovered` 计数，不含凭据；测试直接读取 trace，不新增测试视图。

- [ ] **Step 1: 先写故障场景并确认 RED。**

创建 `test_core_app_network_shared_identity_faults.cmake`，复用 Task 5 的后台函数与就绪文件。先用独立 `register` 进程初始化 A→2，再启动真实共享服务端，覆盖：

1. **锁忙恢复**：服务端启动后，helper 持有共享 sidecar。新设备 E 认证并保持连接，初始 World 可用但目录无 E；trace 必须出现 `result=busy stage=lock`。释放 helper 后，至多一个 60 tick 周期登记成功，文件新增 E，再释放客户端。
2. **同步打开失败恢复**：把包含数据文件和 sidecar 的父目录 `live` 重命名为 `offline`，使原路径的父目录不存在；新设备 F 认证后必须出现 `result=failed stage=open`，该注入不依赖 chmod 在 root 下的行为。认证和 World 不中断。把 `offline` 重命名回 `live` 后，一个周期内保存 F。原子 write/commit 的细粒度故障仍由 Task 3 的测试接缝覆盖。
3. **损坏刷新保留最后确认快照**：备份有效目录后用 `garbage\n` 替换。下一周期必须 `result=failed stage=parse`；设备 A 重连仍按最后确认的偏好2迁移。恢复备份后 trace 出现恢复记录。
4. **刷新吸收新身份**：恢复备份后，用独立 `register` 进程添加 G→1；服务端下一周期加载该记录，G 客户端从默认槽0迁到1。

首先只注册并运行脚本，当前 Task 4 尚无完整诊断/周期恢复，预期在缺少 `event=identity_directory_shared` 或故障后未保存处失败：

```bash
cmake --build build-aoi-net -j2 --target core_app test_core_app_net_client test_core_app_identity_shared_process
ctest --test-dir build-aoi-net --output-on-failure \
  -R '^test_core_app_network_shared_identity_faults$'
```

- [ ] **Step 2: 补 transport 单元故障测试。**

新增 `shared_identity_busy_retry_is_cadenced_and_recovers`、`shared_identity_conflict_does_not_replace_last_good`、`shared_identity_trace_is_rate_limited_and_records_recovery`。用测试锁持有者和既有 RingFixture 证明：同一 60 tick 窗口至多一次登记/刷新尝试，下一窗口才重试；冲突不破坏槽迁移；持续相同错误不新增重复 trace，恢复只记录一次。

- [ ] **Step 3: 实现周期状态机和诊断。**

`net_tick` 每 60 tick 设置一次 `identity_shared_sync_pending`，`net_sync_sessions` 消费并清零该标志，保证失败不会退化成每 tick I/O。周期顺序为 refresh → pending resolve → reclaim；新认证仍可立即 resolve 一次。refresh 失败时本周期不写入，pending 保留下期重试。

实现一个只保存上次 result/stage/operation 的诊断状态：首次非 OK、阶段变化、恢复和持久性未知写 trace；持续相同结果不重复。计数在每次实际 API 结果上更新，不依赖 trace 是否写出。零身份、冲突和容量满均明确记录，但不改变认证结果。

- [ ] **Step 4: 运行真实故障场景和三树定向测试。**

```bash
cmake --build build-aoi-net -j2 --target core_app test_core_app_net_client test_core_app_net_transport
ctest --test-dir build-aoi-net --output-on-failure \
  -R '^(test_core_app_network_shared_identity|test_core_app_network_shared_identity_faults|test_core_app_net_transport)$'
cmake --build build-aoi-asan -j2 --target core_app test_core_app_net_client test_core_app_net_transport
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-aoi-asan --output-on-failure \
  -R '^(test_core_app_network_shared_identity|test_core_app_network_shared_identity_faults|test_core_app_net_transport)$'
cmake --build build-aoi-tsan -j2 --target test_core_app_net_transport
ctest --test-dir build-aoi-tsan --output-on-failure -R '^test_core_app_net_transport$'
```

预期：锁忙/写失败/损坏刷新都有可见诊断和恢复，客户端认证不中断，ASan 无泄漏。TSan 不运行真实 core_app 进程场景，继续记录既有 Lua 限制。

- [ ] **Step 5: 做恢复路径变异并恢复。**

分别临时：pending 永不重试、refresh 永不执行、失败后每 tick 重试、冲突仍替换快照、持续错误每 tick 打日志、恢复不写 trace。每项必须使对应单元或真实故障场景失败。恢复后重跑普通两个场景。

- [ ] **Step 6: 提交。**

```bash
git add engine/apps/core_app/core_app_net_transport.c \
  engine/tests/test_core_app_net_transport.c \
  engine/tests/test_core_app_network_shared_identity_faults.cmake engine/CMakeLists.txt
git commit -m "core_app: recover shared identity synchronization failures"
```

---

### Task 7: 文档、全量验证、独立评审与推送

**Files:**
- Modify: `docs/superpowers/specs/2026-12-01-shared-identity-directory-design.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/security_threat_model.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/testing/cross_platform_matrix.md`
- Review: `git diff 7189e72a...HEAD`

**Interfaces:**
- Consumes: Tasks 1–6 的源码、测试和真实进程证据。
- Produces: 可审计交付记录、最新能力边界、已推送 master 和远端工作流结果。

- [ ] **Step 1: 运行最终普通全量验证。**

```bash
git diff --check
cmake --build build-aoi-net -j2
ctest --test-dir build-aoi-net --output-on-failure -j2
```

预期：构建成功，CTest 0 失败；平台条件 skip 单独列出，不计为执行通过。记录实际总数，不能预写 525 或猜测新增数量。

- [ ] **Step 2: 运行最终 sanitizer 与 fuzz 验证。**

```bash
cmake --build build-aoi-asan -j2 \
  --target test_core_app_identity_shared test_core_app_net_transport test_keyring_lock \
           core_app test_core_app_net_client fuzz_core_app_identity_shared
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-aoi-asan --output-on-failure \
  -R '^(test_core_app_identity_shared|test_core_app_net_transport|test_keyring_lock|test_core_app_network_shared_identity|test_core_app_network_shared_identity_faults|fuzz_core_app_identity_shared_smoke)$'
if test -x build-aoi-asan/engine/fuzz_core_app_identity_shared; then
  build-aoi-asan/engine/fuzz_core_app_identity_shared 20000 97
else
  test -x build-aoi-asan/fuzz_core_app_identity_shared && \
    build-aoi-asan/fuzz_core_app_identity_shared 20000 97
fi
cmake --build build-aoi-tsan -j2 \
  --target test_core_app_identity_shared test_core_app_net_transport test_keyring_lock
ctest --test-dir build-aoi-tsan --output-on-failure \
  -R '^(test_core_app_identity_shared|test_core_app_net_transport|test_keyring_lock)$'
```

两个 fuzz 候选路径都不存在时命令必须失败，不跳过。记录真实 core_app 的 TSan 未执行原因，不把库级 TSan 扩展成进程级结论。

- [ ] **Step 3: 运行命名、目标、兼容与既有网络回归。**

```bash
ctest --test-dir build-aoi-net --output-on-failure \
  -R '^(test_repo_naming_contract|test_core_app_naming_contract|test_core_app_target_contract|test_core_app_contract_compat|test_core_app_ctest_config_contract|test_core_app_network|test_core_app_network_world_prediction|test_core_app_network_world_reliable_prediction)$'
```

预期：全部通过；验证新增测试源未把 `*_for_test` 符号带入正式 core_app，默认关闭和单实例目录用例保持通过。

- [ ] **Step 4: 追加文档。**

- 在规格追加“实现记录”，列实际提交、接口、测试和未覆盖边界，不改写已确认设计历史。
- 在 `Implementation_Status.md` 追加 2026-12-01 条目，写真实 RED/GREEN、变异、fuzz、双实例、故障恢复、三树和全量结果，末尾保留“本提交自身的远端工作流结果不在此预写。”。
- 在 `core_app_integration.md` 追加共享模式配置、文件格式、锁内流程、偏好/占用区别和故障恢复。
- 在 `security_threat_model.md` 明确 key_id 非 PSK、sidecar/数据文件的本地信任边界、无连接租约、无跨机器保证、Windows 证据限制。
- 在 `missing_capabilities.md` 只关闭“本地共享文件系统多实例偏好目录”，保留 TLS 目录服务、跨实例状态交接和历史身份回收。
- 在 `cross_platform_matrix.md` 记录 Windows 多写者+rename、OS lock fault 和真实 TLS 的计划、步骤、测试内容与方法；没有执行就不写通过。

- [ ] **Step 5: 独立代码评审并处理发现。**

派遣未参与实现的 reviewer，提示词必须包含：阅读规格和 `git diff 7189e72a...HEAD`，重点检查锁与 rename 的互斥、旧快照覆盖、异步关闭槽所有权、rename 后失败三态、认证全局域、每槽 pending 生命周期、测试是否能识别默认分配造成的假绿、Windows/文档证据是否夸大。要求按 Critical/Important/Minor 报告精确位置并给出 `Ready to merge: Yes/No`。

任何 Critical/Important 都先补能失败的回归测试，再修复并重跑受影响矩阵及 Step 1；Minor 若不改需记录技术理由。不能用“测试已通过”代替逐条回应。

- [ ] **Step 6: 提交文档和评审修复，检查远端后推送。**

评审修复若有改动，先只暂存评审涉及的源文件/测试并单独提交 `fix shared identity review findings`；没有修复时不创建空提交。文档使用精确路径，不用宽泛的 `git add docs engine` 混入无关文件：

```bash
git status -sb
git diff --check
git add docs/superpowers/specs/2026-12-01-shared-identity-directory-design.md \
  docs/Implementation_Status.md docs/design/core_app_integration.md \
  docs/design/security_threat_model.md docs/cross_engine/missing_capabilities.md \
  docs/testing/cross_platform_matrix.md
git commit -m "docs: record shared identity directory delivery"
git fetch origin master
git merge --no-edit origin/master
```

若 merge 报告冲突，逐个读取冲突文件，保留双方有效改动并删除冲突标记，暂存该文件后执行 `git commit` 完成合并；随后重跑受影响测试和 Step 1。不得强推、丢弃他人提交或在冲突未解决时推送。若工作区仍有与本任务无关的文件，保持未暂存并向用户说明，不得顺手提交。

推送：

```bash
git push origin master
```

- [ ] **Step 7: 检查远端工作流并追加实际结果。**

```bash
gh run list --commit "$(git rev-parse HEAD)" --limit 30 \
  --json databaseId,workflowName,status,conclusion,url
for run in $(gh run list --commit "$(git rev-parse HEAD)" --json databaseId --jq '.[].databaseId'); do
  gh run watch "$run" --exit-status
done
```

确认主 CI、Windows D3D12 和适用的 proton/兼容工作流全部 success；若列表尚未出现预期工作流，等其注册后重跑 list，不把缺失当作跳过。失败时读取真实日志、修复并重跑，不能把旧提交成功记录套用到新提交。

最终追加远端结果与本地 `HEAD == origin/master`、干净工作区证据，提交并推送该收据，再检查收据提交触发的适用工作流。只有当前目标切片完成后才从最新文档选择下一个独立开发项。


---

## 终审修正记录（2026-12-01）

最终全分支评审发现首次 ENOENT 恢复、确认后删除、sidecar 稳定普通文件检查和零身份 pending 生命周期问题。实际修正如下；本节是追加记录，不改变 Tasks 1–7 的原始计划。

1. 将“仍允许首次创建”作为独立对象状态。仅初始数据文件 `ENOENT` 建立该许可；成功打开数据文件或 rename 后消耗。许可仍存在时，缺失文件 refresh 返回 OK 空快照，使 60 tick 的 refresh→pending resolve 能恢复首次 BUSY 或 rename 前写失败；其他 refresh 失败仍跳过本周期 pending 写入。
2. 许可消耗后，header-only 和非空确认文件删除都使 refresh/resolve 返回 `FAILED/READ`，不重建文件并保留确认快照。两项真实 RingClient 恢复用例与两种删除用例均先 RED 后 GREEN。
3. create/refresh/resolve 统一经 `shared_open_sidecar`。POSIX 在锁前执行 no-follow、close-on-exec 和 `fstat` 普通文件检查；Win32 在同一 OS handle 上执行 disk/reparse 检查并使用 `_O_NOINHERIT`。符号链接和目录 sidecar 均验证 `FAILED/OPEN`、数据与符号链接目标字节不变；Windows 运行仍未验证。
4. 零 `key_id` 只在认证时写一次显式失败诊断，不再成为 pending；原零 key 用例延长 120 tick，并以 stop stats 证明没有后续 resolve。
5. 非阻断补覆盖同时落地：BUSY/FAILED 后 `locked == false`、有效后关闭 fd 的通用获取错误，以及两条有效记录后带 malformed tail 的 refresh 保留完整旧快照。

最终提交只包含本评审涉及的源码、测试和文档，不推送。实际 RED/GREEN、sanitizer、真实场景、fuzz、合同和全量结果见 `.superpowers/sdd/2026-12-01-shared-identity-directory/final-fix-report.md`。
