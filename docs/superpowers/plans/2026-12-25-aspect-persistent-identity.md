# Aspect 持久身份线上编码实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在保持默认 BRA1 字节和 epoch 语义不变的前提下，让 Aspect 对象能绑定、发布、接收和查询非零 u64 持久身份，并由真实 AOI/BRFG/Session socket 回路验证。

**Architecture:** `BreakAspectStore` 为每个 live 对象保存一次性身份绑定；启用且已绑定的对象使用 BRA2，在 `object_id` 后增加 8 字节身份。既有 handle 查找、pre-adopt、record epoch/hash、AOI scheduler 和 Session drain 保持单一路径，不做隐式跨 handle 迁移。

**Tech Stack:** C11、CMake/CTest、现有 Aspect/AOI/BRFG/Session、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、Clang ASan+UBSan+LSan、GCC TSan。

## Global Constraints

- 工作树为 `.worktrees/aspect-persistent-identity`，规格为 `docs/superpowers/specs/2026-12-25-aspect-persistent-identity-design.md`。
- 基线 focused：`test_break_online_aspect`、`test_break_online_aspect_replication`、`test_break_online_aspect_session`、`test_public_api_cpp20` 已实测 **4/4 PASS**。
- 不修改 `/home/timeshift/opensource/snowflake` 产品源码或 pin，不新增消息 ID，不修改 BRFG/BRWD/BRCE/BRPJ。
- 默认 `BreakAspectStoreConfig.persistent_identity == false`；默认和未绑定对象继续输出原 BRA1。
- BRA2 不改变 schema hash，仍要求既有 pre-adopt 和线传 handle；不得按身份自动改绑 handle或自动创建对象。
- 一个 live 对象的身份不可改绑；显式退休后的 gen2 可以复用同一身份。
- apply 只有整包成功才提交身份、值、active mask 和 record epoch/hash；控制记录也遵守该原子规则。
- AOI 同步路径不分配内存，Session drain 仍是唯一 apply 入口。
- core_app aspect 生产启用、跨 World/跨 handle 迁移、共享 live World、QNX、`#326` 和完整 CryENGINE parity 不属于本切片。
- TDD：每个实现步骤先取得实际 RED，再做最小 GREEN；不得删除既有 BRA1、epoch、重试或 socket 断言。

---

### Task 1: Store 身份绑定、查询与 BRA2 编码

**Files:**
- Modify: `engine/src/network/break_online_aspect.h:37-41,52-61`
- Modify: `engine/src/network/break_online_aspect.c:9-35,234-278,323-429,598-675`
- Test: `engine/tests/test_break_online_aspect.c:15-64,605-619`
- Test: `engine/tests/test_public_api_cpp20.cpp`（已有 Aspect 公共头 include，只运行验证）

**Interfaces:**
- Consumes: 既有 `BreakAspectStoreConfig`、`BreakOnlineHandle`、owner-thread 规则、`break_aspect_encode[_with_epoch]`。
- Produces:
  ```c
  BreakRuntimeError break_aspect_object_bind_identity(
      BreakAspectStore *store, BreakOnlineHandle object, u64 identity);
  u64 break_aspect_object_identity(
      const BreakAspectStore *store, BreakOnlineHandle object);
  BreakRuntimeError break_aspect_object_find_identity(
      const BreakAspectStore *store, u64 identity, BreakOnlineHandle *out);
  ```
  `BreakAspectStoreConfig` 尾部新增 `bool persistent_identity`。后续任务依赖同一函数名和 BRA2 布局。

- [ ] **Step 1: 添加绑定与精确 BRA2 golden RED**

给测试增加 identity store/pair helper，保持现有 `make_store()` 默认关闭。用共同 mode helper 避免复制对象初始化：

```c
static BreakAspectStore *make_store_mode(u32 max_objects, bool persistent_identity)
{
    BreakAspectStoreConfig config;
    BreakAspectStore *store = NULL;
    memset(&config, 0, sizeof(config));
    config.max_objects = max_objects;
    config.max_value_bytes = 16u;
    config.max_packet_bytes = 256u;
    config.persistent_identity = persistent_identity;
    if (break_aspect_store_create(&config, &store) != BREAK_RUNTIME_OK) return NULL;
    return store;
}

static bool make_pair_mode(AspectPair *pair, bool persistent_identity)
{
    memset(pair, 0, sizeof(*pair));
    pair->authoritative = make_store_mode(2u, persistent_identity);
    pair->remote = make_store_mode(2u, persistent_identity);
    if (!pair->authoritative || !pair->remote ||
        !register_defaults(pair->authoritative) || !register_defaults(pair->remote) ||
        break_aspect_object_create(pair->authoritative, &pair->object) != BREAK_RUNTIME_OK ||
        break_aspect_object_adopt(pair->remote, pair->object) != BREAK_RUNTIME_OK) return false;
    return true;
}

static bool make_pair(AspectPair *pair) { return make_pair_mode(pair, false); }
static bool make_identity_pair(AspectPair *pair) { return make_pair_mode(pair, true); }
```

新增 `aspect_identity_binding_and_bra2_golden_packet`：

```c
TEST(aspect_identity_binding_and_bra2_golden_packet)
{
    AspectPair pair;
    BreakOnlineHandle found = {0, 0};
    u8 packet[64];
    usize packet_size = 88u;
    const u64 id = UINT64_C(0x0102030405060708);
    ASSERT_TRUE(make_identity_pair(&pair));
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, 0u),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, id),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, id),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, 9u),
              BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_object_identity(pair.authoritative, pair.object), id);
    ASSERT_EQ(break_aspect_object_find_identity(pair.authoritative, id, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == pair.object.index &&
                found.generation == pair.object.generation);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 300u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(pair.authoritative, pair.object,
                  UINT64_C(1) << 1u, BREAK_ASPECT_DIRTY, 1u,
                  packet, sizeof(packet), &packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(packet_size, 33u);
    ASSERT_TRUE(memcmp(packet, "BRA2", 4u) == 0);
    ASSERT_EQ(packet[20], 0x08u);
    ASSERT_EQ(packet[27], 0x01u);
    ASSERT_EQ(packet[28], 1u);
    ASSERT_EQ(packet[29], BREAK_ASPECT_DIRTY);
    ASSERT_EQ(packet[30], 2u);
    ASSERT_EQ(packet[31], 0xacu);
    ASSERT_EQ(packet[32], 0x02u);
    destroy_pair(&pair);
}
```

另断言默认 store 的非零绑定返回 REJECTED、第二个 live 对象占用相同 id 返回 REJECTED、`find_identity(..., 0, ...)` 返回 INVALID。现有 health 用例继续要求 BRA1 为 25 字节。

- [ ] **Step 2: 运行编译 RED**

Run:
```bash
TMPDIR=/dev/shm cmake --build build-aspect-identity --parallel 3 \
  --target test_break_online_aspect
```
Expected: 缺 `persistent_identity` 字段或三个新函数而编译失败；不得用空 stub 直接取得 GREEN。

- [ ] **Step 3: 实现最小绑定、查询和编码**

在 `AspectObject` 增加 `u64 persistent_id`，在 store 增加 `bool persistent_identity`。create/adopt 的既有 `memset` 必须清除身份，destroy 的 `used=false` 使旧代不再参与查询或冲突检查。

实现一个内部只读扫描：

```c
static AspectObject *find_live_identity(
    BreakAspectStore *store, u64 identity, u32 *out_index)
{
    u32 i;
    for (i = 0u; i < store->max_objects; ++i) {
        AspectObject *object = &store->objects[i];
        if (object->used && object->persistent_id == identity) {
            if (out_index) *out_index = i;
            return object;
        }
    }
    return NULL;
}
```

`bind_identity` 按规格区分 REJECTED/INVALID/STALE；相同绑定幂等，改绑和 live 冲突 REJECTED。`object_identity` 失败返回 0；`find_identity` 未找到返回 STALE，成功写完整 handle。

编码仍使用同一个 writer 和 packet hash：

```c
bool bra2 = store->persistent_identity && object->persistent_id != 0u;
if (!write_bytes(&writer, bra2 ? "BRA2" : "BRA1", 4u) ||
    !write_u64(&writer, break_aspect_schema_hash(store)) ||
    !write_u64(&writer, break_aspect_aoi_id(handle)) ||
    (bra2 && !write_u64(&writer, object->persistent_id)) ||
    !write_varint(&writer, record_epoch) || !write_u8(&writer, kind) ||
    !write_varint(&writer, mask)) return BREAK_RUNTIME_OVERLOAD;
```

不得改变 schema hash、epoch 比较或自动 encoder 提交位置。

- [ ] **Step 4: 运行 GREEN 与默认兼容**

Run:
```bash
TMPDIR=/dev/shm ctest --test-dir build-aspect-identity --output-on-failure \
  --no-tests=error -R '^(test_break_online_aspect|test_public_api_cpp20)$'
```
Expected: 2/2 PASS；旧 BRA1 golden、容量和 epoch 用例不回归。

- [ ] **Step 5: 提交**

```bash
git add engine/src/network/break_online_aspect.h \
  engine/src/network/break_online_aspect.c engine/tests/test_break_online_aspect.c
git commit -m "feat: add persistent identities to aspect records"
```

### Task 2: BRA2 原子 apply、控制记录与 gen2 生命周期

**Files:**
- Modify: `engine/src/network/break_online_aspect.c:737-822`
- Test: `engine/tests/test_break_online_aspect.c`
- Test: `engine/tests/test_public_api_cpp20.cpp`（运行验证）

**Interfaces:**
- Consumes: Task 1 的 `persistent_identity`、对象 `persistent_id`、三个公共 API 和 BRA2 编码。
- Produces: `break_aspect_apply()` 同时接受合法 BRA1/BRA2；BRA2 只在启用 store 上应用，未绑定 pre-adopt 对象可学习身份，但不自动换 handle。

- [ ] **Step 1: 添加接收、原子失败和生命周期 RED**

新增 `aspect_bra2_apply_binds_identity_and_rejects_mismatch_atomically`，至少覆盖：

```c
ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), 0u);
ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), id);
ASSERT_EQ(break_aspect_object_find_identity(pair.remote, id, &found), BREAK_RUNTIME_OK);
ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 1u);

memcpy(conflict, dirty, dirty_size);
conflict[20] ^= 0x80u; /* persistent_id 位于 BRA2 的 20..27 */
ASSERT_EQ(break_aspect_apply(pair.remote, conflict, dirty_size), BREAK_RUNTIME_INVALID);
ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), id);
ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 1u);
ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health), BREAK_RUNTIME_OK);
ASSERT_EQ(health, 300u);
```

另加独立用例覆盖：

- 未启用 remote 收到 BRA2 返回 INVALID，身份和 record epoch 保持 0；
- BRA2 零 id、截断、尾随、非法 mask/value 和另一个 live 对象已占用 id 均不改变占位对象；
- 首包 malformed 后身份仍为 0；合法重发后一次性提交；
- stale 和同 epoch 不同 hash 返回 STALE，身份/值/epoch 不变；
- 同一 BRA2 包重复 apply 返回 OK 且只产生相同记录；
- BRA2 DORMANT/DESTROY 也可在合法首记录中提交身份，后续 BRA1 不清除身份；
- 显式 destroy remote/authoritative 后，双方 create/adopt gen2，同一 id 可重新绑定并应用，旧 gen1 仍 STALE。

构造 BRA1 兼容包时，从合法 BRA2 复制前 20 字节，把 28 字节之后的 record epoch/kind/mask/values 移到 20 字节处并将 magic 改为 BRA1；使用更大 epoch，不手写业务值。

- [ ] **Step 2: 运行行为 RED**

Run:
```bash
TMPDIR=/dev/shm cmake --build build-aspect-identity --parallel 3 \
  --target test_break_online_aspect && \
TMPDIR=/dev/shm ctest --test-dir build-aspect-identity --output-on-failure \
  -R '^test_break_online_aspect$'
```
Expected: 当前 BRA1-only parser 在 BRA2 magic 处 INVALID，新增用例失败；既有用例不应被改写绕过。

- [ ] **Step 3: 实现双版本解析和暂存身份**

先读 4 字节 magic，再按版本读取公共头：

```c
bool bra2 = memcmp(magic, "BRA2", 4u) == 0;
if (!bra2 && memcmp(magic, "BRA1", 4u) != 0) return BREAK_RUNTIME_INVALID;
if (bra2 && (!store->persistent_identity ||
             !read_u64(&reader, &persistent_id) || persistent_id == 0u)) {
    return BREAK_RUNTIME_INVALID;
}
```

读取顺序必须是 magic、schema hash、object id、BRA2 id、record epoch、kind、mask。随后仍调用既有 `find_object(store, handle, &object)`，不得用 persistent id 选择另一个 handle。

在修改 staging 前计算并验证：

```c
bool bind_after = bra2 && object->persistent_id == 0u;
if (bra2 && !bind_after && object->persistent_id != persistent_id) {
    return BREAK_RUNTIME_INVALID;
}
if (bra2) {
    AspectObject *other = find_live_identity(store, persistent_id, NULL);
    if (other && other != object) return BREAK_RUNTIME_INVALID;
}
```

把 `bind_after` 与值提交放在同一成功路径。DESTROY/DORMANT 分支也必须在设置 record epoch/hash 的同一时刻提交身份；任何提前 return 都不得写 `object->persistent_id`。值路径只有在所有 decode、精确包结束和 epoch/hash 检查成功后才提交。

- [ ] **Step 4: 运行 GREEN 和完整 direct 回归**

Run 同 Step 2，再运行：
```bash
TMPDIR=/dev/shm ctest --test-dir build-aspect-identity --output-on-failure \
  --no-tests=error -R '^(test_break_online_aspect|test_public_api_cpp20)$'
```
Expected: 2/2 PASS，无 malformed 部分提交。

- [ ] **Step 5: 提交**

```bash
git add engine/src/network/break_online_aspect.c engine/tests/test_break_online_aspect.c
git commit -m "feat: apply aspect identities atomically"
```

### Task 3: AOI 调度与真实 Session BRA2 验收

**Files:**
- Modify: `engine/src/network/break_online_aspect_replication.c`（仅在真实 RED 证明需要时做最小修改）
- Test: `engine/tests/test_break_online_aspect_replication.c:140-181,229-299`
- Test: `engine/tests/test_break_online_aspect_session.c:634-673,744-782,821-874,943-1092`
- Test: `engine/tests/test_break_online_aspect_session_link.c`（运行验证）

**Interfaces:**
- Consumes: Task 1/2 的绑定、编码和 apply。
- Produces: 既有 AOI 和真实 socket 的 BRA2 证据；不新增 scheduler/session API，不直接注入 completion 作为主验收。

- [ ] **Step 1: 添加 AOI identity fixture 与 RED**

给 replication 测试增加 `fixture_init_mode(fixture, bool persistent_identity)`，现有 `fixture_init` 委托 false；identity 模式三个 store 全部开启开关。

`consume_one_packet` 的测试 kind 解析必须支持两个版本：

```c
usize position = packet_size >= 4u && memcmp(packet, "BRA2", 4u) == 0 ? 28u : 20u;
```

新增 `aspect_replication_identity_survives_baseline_dirty_and_leave`：绑定 id `0x1020304050607080`，真实 AOI enter 产生 baseline，stay 修改 health 产生 dirty，leave 产生 DORMANT；每次 `consume_*` 后都断言 remote 可按 id 找到原 handle，DORMANT 后 active mask 为 0 但身份不变。默认 fixture 的既有 BRA1 测试原样运行。

Run:
```bash
TMPDIR=/dev/shm cmake --build build-aspect-identity --parallel 3 \
  --target test_break_online_aspect_replication && \
TMPDIR=/dev/shm ctest --test-dir build-aspect-identity --output-on-failure \
  -R '^test_break_online_aspect_replication$'
```
Expected: Task 2 之前为 BRA2 拒绝；若在 Task 2 后直接 GREEN，记录它是集成 GREEN，不伪造产品 RED。只有实际 scheduler 失败才修改其产品代码。

- [ ] **Step 2: 扩展真实 socket fixture，但保留默认路径**

给 `AspectSocketFixture` 增加 `persistent_identity`、`sent_bra2_fragments`、`duplicate_next_send` 和 `mutate_identity`。把 store/start 改为显式 mode：

```c
static bool test_aspect_socket_start_mode(
    AspectSocketFixture *fixture, bool persistent_identity);
static bool test_aspect_socket_start(AspectSocketFixture *fixture)
{
    return test_aspect_socket_start_mode(fixture, false);
}
```

identity 模式两个 store 都开启开关，authoritative 注册后绑定固定 id，remote 仍只 pre-adopt、身份为 0。发送回调识别 BRA2 并计数；默认 BRA1 计数保持原样。

当 `duplicate_next_send` 为 true 时，对首个合法 BRA2 片段用同一 BRFG bytes 再写一帧，随后清除标志；当 `mutate_identity` 为 true 时，复制单片 BRA2、翻转 `mutated[20]`、重算既有 checksum，其他字段不变。

- [ ] **Step 3: 添加真实 AUTH/AOI/BRFG 身份 RED/GREEN**

复用 `test_aspect_socket_loopback_run` 的默认实现，提取 mode 版本；默认 wrapper 继续 false。identity 模式执行同一真实 socket 流程，并额外断言：

- baseline 尚未 drain 时 remote identity=0、值不可读；drain 后 identity 为固定 id，`find_identity` 返回原 handle；
- 首个 BRFG 分片重复只产生一个 completion，bridge duplicate 计数增加，applied 不重复；
- 第二包使用 `mutate_identity`，drain 后 rejected=1，身份、health、signed value 和 record epoch 保持 baseline last-good；
- close/reopen 后既有 delta 1 被接受，最终 health=84、signed=-34，身份不变；
- identity 模式三个发送片段均为 BRA2，默认模式仍三个 BRA1；
- `drained == applied + rejected`，completion/consumer/Session stats 与原断言一致。

Run:
```bash
TMPDIR=/dev/shm cmake --build build-aspect-identity --parallel 3 \
  --target test_break_online_aspect_session test_break_online_aspect_session_link && \
TMPDIR=/dev/shm ctest --test-dir build-aspect-identity --output-on-failure \
  --no-tests=error -R '^(test_break_online_aspect_session|test_break_online_aspect_session_link)$'
```
Expected: 新 BRA2 身份断言通过且原 BRA1 socket 用例继续通过；若失败，先区分测试计数与产品问题，不放宽统计。

- [ ] **Step 4: 运行 Task 3 全部 focused**

Run:
```bash
TMPDIR=/dev/shm ctest --test-dir build-aspect-identity --output-on-failure \
  --no-tests=error -j3 -R '^(test_break_online_aspect|test_break_online_aspect_replication|test_break_online_aspect_session|test_break_online_aspect_session_link|test_public_api_cpp20)$'
```
Expected: 5/5 PASS。

- [ ] **Step 5: 提交**

```bash
git add engine/src/network/break_online_aspect_replication.c \
  engine/tests/test_break_online_aspect_replication.c \
  engine/tests/test_break_online_aspect_session.c
git commit -m "test: verify aspect identities over AOI and Session"
```
若 scheduler 无产品改动，提交中不强制加入该文件。

### Task 4: 文档、独立审查与最终门禁

**Files:**
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/runtime_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`

**Interfaces:**
- Consumes: Tasks 1–3 实际提交和测试输出。
- Produces: 以 `break_aspect_object_bind_identity` 为代码锚点的交付行；开放项只保留 core_app aspect 生产启用、跨 World/跨 handle 迁移和共享 live World。

- [ ] **Step 1: 同步设计和状态**

记录 BRA2 精确布局、默认 BRA1、live 对象一次性绑定、pre-adopt 学习身份、控制记录原子提交、gen2 复用以及“不做隐式迁移”。状态台账先因交付/开放行不一致 RED，再同步到 0 findings。不得把本切片写成 core_app 生产验收或完整 parity。

- [ ] **Step 2: 独立 scoped 审查**

让独立 reviewer 检查 BRA1 字节兼容、BRA2 offset、绑定冲突、控制记录原子性、gen2、scheduler epoch、重复 BRFG、真实 socket 和文档边界。Critical/Important 必须先 RED/GREEN 修复；最终取得 scoped `Ready: Yes`。

- [ ] **Step 3: 配置并运行 sanitizer focused**

```bash
CC=clang CXX=clang++ TMPDIR=/dev/shm cmake -S engine -B build-aspect-identity-asan \
  -DCMAKE_BUILD_TYPE=Debug -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DENGINE_RHI_BACKEND=opengl -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
TMPDIR=/dev/shm cmake --build build-aspect-identity-asan --parallel 3 \
  --target test_break_online_aspect test_break_online_aspect_replication \
  test_break_online_aspect_session test_break_online_aspect_session_link test_public_api_cpp20
TMPDIR=/dev/shm ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-aspect-identity-asan --output-on-failure --no-tests=error \
  -j3 -R '^(test_break_online_aspect|test_break_online_aspect_replication|test_break_online_aspect_session|test_break_online_aspect_session_link|test_public_api_cpp20)$'
```

再配置 GCC TSan，只运行 direct/replication 纯库两项，不把真实 Snowflake socket 伪装成全进程 TSan：

```bash
CC=gcc CXX=g++ TMPDIR=/dev/shm cmake -S engine -B build-aspect-identity-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DENGINE_USE_TSAN=ON \
  -DENGINE_RHI_BACKEND=opengl
TMPDIR=/dev/shm cmake --build build-aspect-identity-tsan --parallel 3 \
  --target test_break_online_aspect test_break_online_aspect_replication
TMPDIR=/dev/shm TSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-aspect-identity-tsan --output-on-failure --no-tests=error \
  -R '^(test_break_online_aspect|test_break_online_aspect_replication)$'
```

- [ ] **Step 4: 完整构建、CTest 与 fuzz**

构建默认目标和全部 29 个显式 fuzz 目标，确保无 Not Run：

```bash
TMPDIR=/dev/shm cmake --build build-aspect-identity --parallel 3
TMPDIR=/dev/shm cmake --build build-aspect-identity --parallel 3 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head
TMPDIR=/dev/shm ctest --test-dir build-aspect-identity --output-on-failure \
  --no-tests=error -j3
TMPDIR=/dev/shm ctest --test-dir build-aspect-identity --output-on-failure \
  --no-tests=error -j3 -L fuzz
```

预期注册总数保持 **728 = 724 PASS + 4 个既有条件 SKIP + 0 FAIL**，fuzz-label **37/37**；若配置变化导致数量不同，按实际差集解释，不能改断言凑数。

- [ ] **Step 5: 仓库合同和台账**

```bash
TMPDIR=/dev/shm ctest --test-dir build-aspect-identity --output-on-failure \
  --no-tests=error -j3 -R '^(test_ci_execution_semantics|test_ci_image_contract|test_ci_image_fix2|test_ci_image_fix2_windows_launch|test_core_app_target_contract|test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
python3 engine/tests/verify_status_ledger.py
TMPDIR=/dev/shm ctest --test-dir build-aspect-identity --output-on-failure \
  --no-tests=error -R '^test_status_ledger$'
git diff --check
git status --short --branch
```

七项合同必须实际选中 7 项；compat/config 在最终提交后再复跑一次，因为它们使用 `git archive HEAD`。

- [ ] **Step 6: 提交文档并普通 fast-forward 推送**

```bash
git add docs/design/online_session_network.md \
  docs/design/ecs_snapshot_replication_aoi.md docs/design/runtime_network.md \
  docs/cross_engine/missing_capabilities.md \
  docs/cross_engine/cryengine_parity_status.md docs/Implementation_Status.md \
  engine/tests/test_status_ledger.py
git commit -m "docs: record aspect persistent identity delivery"
```

提交后复跑 compat/config，确认最终 HEAD archive。核对主仓库和 `origin/master`，只执行普通 fast-forward 和 `git push origin master`，不强推。推送后核对 `git ls-remote origin master` 和该 SHA 的 CI、Windows、Proton、QUIC/Snowflake；取消、缺 token 和 NOT RUN 分开记录。

- [ ] **Step 7: 更新最终收据并保留开放边界**

把实际 focused、sanitizer、完整 CTest、fuzz、合同、reviewer 和远端结果写入 `Implementation_Status.md`，运行 `python3 engine/tests/verify_status_ledger.py` 与 `git diff --check`，提交纯收据文档并再次普通 fast-forward 推送。跟踪最终收据 SHA 的工作流，但不再为收据提交自身预写或循环追加新收据。

保留 core_app aspect 生产启用、跨 World/跨 handle 迁移、共享 live World、QNX、`#326` 和完整 parity 为开放项；长期目标不因本切片完成而标记 complete。最终 `git status --short --branch` 必须干净，本地与 `git ls-remote origin master` 一致。
