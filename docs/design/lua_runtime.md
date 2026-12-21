# Lua Runtime（`break_lua`）facade 合同

## 1. 文档定位与状态词汇

本文记录 Stage 3 正式可选静态库 `break_lua` 到 Task 4 为止的**已交付** facade 合同，并明确区分仍为**设计-only** 的部分。状态词汇沿用 runtime 设计文档惯例：

- **已交付**：代码、测试与 sanitizer lane 证据齐备的行为（Task 5 closeout 干净树 `build-sdd-l5{,-asan,-tsan}`，报告 `.superpowers/sdd/2026-10-23-lua-runtime/task-{1,2,3,4,5}-report.md`）。
- **设计-only / 未实现**：接口或意图已记录，但当前无任何代码承诺；不得写成已完成。

`break_lua` 是正式可选库：`engine/CMakeLists.txt` 顶层 target（`ENGINE_BUILD_TESTS=OFF` 时同样产出），**不**链入 `engine`、`engine_demo`、`dxx_break`；本条目不构成 engine/demo 集成证据。兼容层 `engine/src/script/script_lua.c/.h` 仅有一处评审修复：host 侧对 `_G` 的访问（hook 探测/调用、加载快照与失败回滚、`set/get_number`）改为 raw 访问并在 `lua_pcall` 内执行，脚本给 `_G` 设置会报错的 `__index`/`__newindex`（strict-globals 守卫）不再触发 Lua panic 终止进程；普通脚本行为不变。`test_script_lua` 在每个 lane 绿灯。

## 2. 已交付合同总览

### 2.1 类型与错误分类法（Task 1）

- `BreakLuaError` 九类：`OK / INVALID / CLOSED / OVERLOAD / OOM / TIMEOUT / STALE / REJECTED / FAILED`，形状镜像 Stage 2 runtime_core 分类法但不依赖其头文件。当前映射现状：`CLOSED` 保留（尚无 close 语义）；`TIMEOUT` 保留（指令预算故障走 FAILED 类记录，不映射 TIMEOUT）。
- 硬上限：`BREAK_LUA_MAX_MODULE_BYTES = 1 MiB`（与 `LUA_SCRIPT_MAX_FILE_BYTES` 同一信任边界）、`BREAK_LUA_MAX_MODULES = 1024`（默认 64）、`BREAK_LUA_MAX_VALUES = 64`（per-call args/returns 上限）、`BREAK_LUA_MAX_MODULE_NAME_BYTES = 128`（module 名与函数名共用该有界扫描）、`BREAK_LUA_VALUE_STRING_CAPACITY = 128`（Task 3，含 NUL）。
- `BreakLuaRuntimeConfig`：`max_modules / max_values / max_module_bytes / instruction_budget`，0 ⇒ 默认值；超硬上限 fail-closed 返回 NULL（INVALID 类，绝不 clamp）。
- opaque `BreakLuaRuntime`；公共 API 永不暴露 `lua_State*` 或任何裸 host 句柄（World/RHI/network/线程）。

### 2.2 生命周期与 owner 线程（Task 1）

- one runtime = one lua_State = one owner thread：create 记录调用线程；无 mutex，多 owner 是合约违规而非支持模式（runtime_coordinator 同一约定）。
- base libs 经 `luaL_openlibs` 在 `lua_pcall` 保护下打开：Lua 侧分配失败 fail-closed 返回 NULL，绝不 panic。
- owner-only 查询 API（`break_lua_runtime_effective_config`）跨线程 → `REJECTED`；`break_lua_runtime_check_owner` 是文档化探针。
- `destroy(NULL)` no-op；double destroy 在 `BREAK_LUA_TESTING` 构建下 fail-stop abort，production 未定义。

### 2.3 模块：加载与版本化 reload（Task 2）

- load：text chunk（拒绝 bytecode）在全新 per-module 环境编译执行；环境全局经 metatable `__index` 解析到固定**白名单沙箱**（§2.7；base 全局表对 module 永不可达）；`state` 全局指向与 chunk 分离的持久 state 表，跨 reload 按身份保留。覆盖语义与代码一致：chunk 把 `state` 覆盖成**另一张 table** 时该新 table 从此按身份保留；仅 nil 化（或替换为非 table 值）才放弃保留，下一次 reload 对全新空表 staging。
- 身份 = 名字 + 单调递增 u32 version（首载 1）；hash = 源字节 FNV-1a-64（签名验证属 Stage 5，仅记录元数据字段）。
- reload 三段式原子提交：staging（新环境 + 保留 state）→ 旧环境可选 `on_unload`（pcall 保护）→ commit（退役旧环境、version+1）。任一失败保持旧版本完整服务（`committed == false`），且 staging 已取得的新环境 registry ref 在任何 commit 失败（含 `on_unload` 查找前的 OOM）后都会释放，不会钉住 registry；只有环境/版本 commit 是原子的，staging 对 `state` 的部分写入不回滚（文档化并测试钉住）。
- 错误面：重复 load → `REJECTED`；source 超字节上限 → `OVERLOAD`（含边界值准入）；registry 满 → `OVERLOAD`；未知名字 reload → `STALE`（绝不隐式 load）；staging/on_unload 失败 → `FAILED`；Lua 侧分配失败 → `OOM`（所有会分配的 Lua C API 均在 pcall 保护的 dispatch 闭包内）；version 达 `UINT32_MAX` → `REJECTED`。`BreakLuaReloadReport` 在每条返回路径完整写回。
- 模块在运行时不得覆盖核心代码、网络协议或安全策略：当前 facade 无任何此类入口（bindings 尚未存在）。

### 2.4 值编组与模块调用（Task 3）

- `BreakLuaValue`：nil / bool / canonical-f32 number（精确加宽存储于既有 f64） / 有界 string / generation-checked host handle / 非 owning 的 opaque lightuserdata 指针 / caller-owned 的 arbitrary-full-userdata registry 引用。标量 lightuserdata 由受信宿主显式提供并以 `lua_pushlightuserdata`/`lua_touserdata` 保留精确身份，详见文末补充。`BREAK_LUA_VALUE_USERDATA` 追加在 `BREAK_LUA_VALUE_LIGHTUSERDATA` 后，对应 `as.userdata_ref`（`u32`）；每个成功返回 occurrence 以 `luaL_ref` 固定原对象并保留其 metatable，经 `break_lua_runtime_unref_userdata` 显式释放。scalar 与 §2.10 的有界表共享每 runtime **16** 个 userdata-ref 槽，function-ref 与 host-handle 容量独立；Lua table/function/thread 仍不可由该标量模型表示，绝不静默映射。
- `break_lua_runtime_call(runtime, module, function, args, arg_count, returns, return_capacity)`：
  - 目标函数必须是 module 活动环境的**原始字段**（chunk 自定义）；仅经 metatable 白名单回落可解析的名字（如 `tostring`）**不可**调用 → `INVALID`。
  - 检查顺序（全部有界）：owner（非 owner → `REJECTED`，最先检查）→ 形状（NULL/空/超长名字、NULL 指针配对 → `INVALID`，畸形调用不触碰 Lua 状态）→ 计数上限（arg_count 或 return_capacity 超 `max_values` → `OVERLOAD`，恰在上限准入）→ 未知 module → `STALE`（与 reload 合同一致）→ 字段缺失或非函数 → `INVALID`。
  - STRING 参数 `len >= 128`（有界缓冲放不下）→ `OVERLOAD`，不发生任何读取；返回串超长 → `OVERLOAD`，绝不溢出。
  - 被调函数抛 Lua 错误 → `FAILED`；路径上任何 Lua 侧分配失败 → `OOM`（整个调用经共享 pcall dispatch，Lua 错误绝不 panic 进程）。
  - 返回缓冲：准入通过后先整体 NIL 预填，再以 exactly `return_capacity` 个期望返回值调用（Lua 自动 nil 补齐不足、丢弃多余），缓冲必然写满、Lua 栈在所有出口平衡；准入前失败不写缓冲。
  - `break_lua_runtime_call` 与 `break_lua_runtime_call_ref` 使用同一 full-userdata 编组合同：有效 USERDATA 参数恢复 registry 中的原对象，越界、空闲或已释放数值句柄在进入 Lua 前 `INVALID`；第 17 个同时存活的 scalar/table 引用 `OVERLOAD`，固定过程分配失败 `OOM`。成功结果的每个引用归调用方所有；失败时清零 userdata-tagged 输出槽并回滚本次新固定引用，保留既有非 userdata 部分转换结果，不暴露已释放引用。
- Lua 栈纪律：测试用 test-only VM accessor 断言每次 call/frame 后 `lua_gettop == 0`。
- **指令预算覆盖范围**：帧 hook、load/reload staging、`on_unload`、`runtime_call`、`call_ref` 和 table call 均按单次受保护执行布防。已知边界：预算按 VM 指令计数，单个 C 调用内部的循环不计入——白名单内的 `string.rep` 一次调用即可完成大额分配/拼接而不触发预算；allocator 级内存预算仍适用。

### 2.5 帧生命周期（Task 3）

- hook 名（测试钉住）：`on_frame_begin(dt)` 原样收到 `delta_seconds`（Lua number）；`on_frame_end()` 无参。hook 必须是环境的原始函数字段；无 hook 的 module 直接跳过（非错误）。hook 返回值丢弃。
- `begin_frame` / `end_frame` 是两次相互独立的 dispatch：配对是 host 的责任，单独调用任一个都合法；`begin_frame` 递增 u64 帧序号（诊断用）。
- **稳定 registry 快照**：每次 dispatch 先把每个占用 slot 的活动环境用 **Lua 栈引用** pin 住（ref-based，绝不持 registry slot 指针），连同名字与 hooks-disabled 标志一起快照；dispatch 只服务该快照：
  - module 在 dispatch 中途被 reload：本次仍以被 pin 的旧环境服务（pin 保活已退役表），新版本从下一次 dispatch 起服务。Task 3 中脚本尚无法触发 reload（bindings 属 Task 4），该路径经 test-only `_test_reload_now` binding 验证；host 在 begin/end 之间调 reload 则两次 dispatch 各自独立快照。
  - 快照时刻被禁用的 module 整个 dispatch 保持跳过，即使中途 reload。
- **hook 错误策略**：每个 hook 在各自的 `lua_pcall` 下运行。失败的 hook 产生一条**有界错误记录**（module 名、hook 名、127 字节截断 + NUL 的消息、帧序号、生命周期计数器；本任务经 `BREAK_LUA_TESTING` 探针观测），其余 module 继续运行。普通 hook 错误**不**禁用 module，下一帧照常服务。
- **指令预算**（`config.instruction_budget`，0 = 禁用）：启用时每次 hook 调用在独立的 Lua 计数钩子（`lua_sethook LUA_MASKCOUNT`）下运行；超过 2³¹-1 的预算 clamp 到 2³¹-1。记账是**每次 hook 调用**独立的，不跨 module、不跨帧累计。**coroutine 逃逸已在 Task 4 关闭（已交付）**：Lua 5.4 hook 是 per-coroutine 的（lstate.c: `lua_newthread` → `resethookcount`，加载期线程 hook mask 为 0），故 Task 4 沙箱**不向 module 环境暴露 `coroutine` 全局**（§2.7）——module 代码只能跑在主 coroutine 上，预算 hook 内的一切嵌套 Lua 执行（pcall 链、test-only reloader、`brk.ecs`/`brk.config` 闭包等）都递减同一 armed countdown。测试钉住：预算 hook 内尝试 `coroutine.wrap` 得到的是全局缺失（有界普通 hook 错误，非 budget trip，不标记禁用 module）。**pcall 逃逸通道已在 Stage 4 Phase 3 Task 2 评审修复中关闭（NEW-C4）**：计数钩子在触发前会重置 countdown（ldebug.c `resethookcount`）且错误落到**最近的** pcall——若 trip 是普通字符串错误值，脚本自己的 pcall 就能捕获它，每轮 pcall 烧满一次预算后自我续命（实测 `while true do pcall(function() while true do end end) end` 永不返回）。现 trip 抛出的是 **host 持有的 sentinel 值**（lightuserdata，指向 runtime 自有字段地址——脚本没有获得该 sentinel 的路径；普通 lightuserdata 只能经受信宿主通过标量调用或有界表显式注入，见 §2.6），且沙箱版 `pcall`/`xpcall` 是对该 sentinel **透明重抛**的 C 包装（普通错误仍按原样返回 `(false, err)`；xpcall 的脚本 handler 由包装器在调用返回后（post-unwind）自行调用——仅对普通错误；handler 自身抛出的普通错误被 xpcall 吸收，返回 `(false, "error in error handling")`，与 base 5.4 的 LUA_ERRERR 语义逐字节一致——Stage 4 Phase 3 Task 2 评审轮 5 修复实证；handler 内触发的 trip 仍被穿透重抛，不可捕获。post-unwind 相对 base 的 pre-unwind（经 VM errfunc）有一处**纯外观**残余差异：沙箱内唯一可及的栈相关操作是 `error(msg, level)` 的位置前缀（debug 库缺席）。解析到 handler 帧及其直接调用者的 level 在两侧一致（该帧两侧都是 C 帧——base 侧是触发 handler 的 error() C 帧，wrapper 侧是包装器自身）；第一个**不同**的帧再深一层：base 沿尚未退栈的错误链走到被调函数的出错行，wrapper 则落到 xpcall 的调用点——差异仅限位置前缀内容，消息文本、结果值与可捕获性均与 base 逐比特一致，`test_break_lua_binding` 轮 5 用例钉住）；**脚本无法在任何嵌套深度捕获 trip，也永远观测不到 sentinel 值**。一次 trip 必然传播到 host 侧捕获点（per-hook pcall / staging pcall / commit pcall）并终止该次受保护执行。残余事实：单轮 pcall 最多可烧满一次预算才触发 trip，但 trip 不可捕获 ⇒ 恰好一次 trip 即终止，界限成立。超预算 → hook 以 sentinel 错误中止：错误文本捕获统一映射为规范文本 "break_lua: instruction budget exceeded"（sentinel 为 lua_error 裸抛，**从不带位置前缀**，error_line 为 0），记录带 budget 标志的错误记录，并**标记**该 module——后续 dispatch 跳过其帧 hook，直到下一次成功提交的 reload 清除标记（fail-closed 的失控 module 确定性策略）；其余 module 不受影响。生命周期 trip 计数经 `break_lua_runtime_budget_trip_count()` 公开（owner-only，NULL/非 owner 返回 0）——host 借此区分 trip 与 dispatch 级故障。另：staging 执行（load/reload 的 chunk 运行）与 commit 路径 `on_unload` 同样在预算布防之下（同次评审修复——此前这两条路径无预算，死循环 chunk 会挂死 host 线程；跳闸=有界 FAILED/staging 失败+旧版本保留/有界 veto）。P9 起 `call`/`call_ref`/table call 同样布防；直接调用跳闸只失败该调用，不设置 frame-hook runaway 标记。
- owner 线程：`call` 非 owner → `REJECTED`；`begin_frame`/`end_frame` 返回 void，非 owner 调用是合约违规——test 构建 fail-stop abort（double-destroy 同一先例），production 构建忽略（no-op）；NULL runtime 对 begin/end 是 no-op。

### 2.6 host bindings：有界 ECS batch 命令与 config（Task 4）

- **安全边界（验收标准）**：scripts 永不可达裸 RHI/physics/network 句柄——`break_lua` 内**不存在任何 World 指针**，受信宿主不得经任何 API 注入这些地址。host handle userdata 只含 slot/generation 整数；唯一命令接触面仍是脚本可见的 `break` 表链。标量 `BreakLuaValue` 与有界表 API 均允许受信宿主显式注入**非地址敏感**的 lightuserdata：脚本可比较它，也可经 `tostring` 观察 `%p` 地址；宿主必须保证 pointee 在 Lua 保留该值期间及后续宿主使用期间有效，绑定不拥有或延长其生命周期。脚本仍无构造或解引用入口。预算 sentinel lightuserdata 由 host pcall 捕获且沙箱包装会重抛，脚本不可观测，不因上述例外而改变。
- **`break` 名字与 Lua 关键字冲突（合同决策）**：`break` 是 Lua 保留字，brief 字面的 `break.ecs.spawn()` 不是合法 Lua 语法。host 表以字面名 `"break"` 注册于白名单，**并**以别名 `brk` 注册同一 proxy；脚本写 `brk.ecs.spawn()` 或 `_G["break"].ecs.spawn()`（测试同时钉住两种形式与 `_G['break'] == brk` 同一性）。
- **ECS batch**：opaque `BreakLuaEcsBatch` 是 **host 所有**的有界 FIFO 命令缓冲（`break_lua_ecs_batch_create(capacity)`，0 ⇒ 默认 256，硬上限 4096 与 checked multiply 超限 fail-closed 返回 NULL；`break_lua_ecs_batch_destroy`）；runtime 经 `break_lua_runtime_bind_ecs_batch` **借用**（一对一、一次性；任一侧已绑定 → `REJECTED`；runtime destroy 或 batch destroy 都会解除借用，永不悬垂）。脚本 `brk.ecs.spawn()` / `brk.ecs.set(component, field, value)` enqueue 记录；host 以 `break_lua_ecs_batch_drain(batch, out, capacity)` 按 FIFO 取出（返回条数；NULL/零容量/非 owner 线程 → 有界 0）。facade **从不自行 apply**——无 World 存在，apply 完全是 host 的事。
  - **记录格式（drain 线格式）**：`BreakLuaEcsRecord` 定长 POD——`u16 kind`（SPAWN=1/SET=2）+ 有界 payload：`u16 value_type`（NONE/NUMBER/BOOL/STRING）、NUL 结尾的 component/field（各 ≤ 63 字节，`BREAK_LUA_ECS_NAME_CAPACITY 64` 含 NUL；SPAWN 为零化）、值 union（f64 / bool / ≤ 63 字节 NUL 结尾 string）。
  - **有界失败**：batch 满 → 脚本得 `(false, "break.ecs: batch full")`——绝不阻塞、绝不 raise；未绑定 batch → `(false, "break.ecs: no batch bound")`；参数形状错误（component/field 非 string、空、超 63 字节；value 非 number/bool/string 或 string 超 63 字节）→ 同样有界 `(false, message)`，且**先于** batch 检查、不入队任何记录。
- **config**：`break_lua_runtime_bind_config(runtime, entries, count)` 注册 `{key, min, max, initial}`；`brk.config.get(key)` 返回 Lua number。**clamp 在 bind 时**（initial 越界存 clamp 后边界），脚本读恒在界内；未知/畸形 key → `(nil, message)`，绝不 raise。校验 all-or-nothing（拒绝则一条不注册）：NULL/空/≥128 字节 key、NaN 或 min>max → `INVALID`；重复 key（调用内或已绑定）→ `REJECTED`；累计超 `BREAK_LUA_MAX_CONFIG_BINDINGS 256` → `OVERLOAD`；entry_count 0 → OK no-op；store 分配失败 → `OOM`。动态 host 侧更新本任务不交付（值在 destroy 前固定）。
- **owner 线程**：全部新 API 先查 owner——bind 两个 API 非 owner → `REJECTED`（runtime 与 batch 各自的 owner 都查）；drain 非 batch owner → 有界 0；batch destroy 非 owner：test 构建 fail-stop abort、production no-op；double destroy/外来指针：test 构建按值查 registry 先 fail-stop abort（**绝不先解引用**，ASan lane 实证），production 未定义。

### 2.7 module 沙箱（Task 4，已交付）

- module chunk 在全新 per-module 环境执行，其 metatable `__index` 指向**每 runtime 固定白名单表**（create 时构建于 registry，脚本不可达；`break_lua_binding_bootstrap`）。白名单：base 函数 `assert/error/ipairs/pairs/select/tonumber/tostring/type/print` 与 `_VERSION` 字符串；`pcall`/`xpcall` 以**预算透明 C 包装**安装（普通错误语义不变；budget-trip sentinel 一律重抛，脚本不可捕获——见 §2.5）；库表 `string/table/math/utf8`（全量，经只读 proxy 暴露）；**os 子集恰为 `os.clock`/`os.time`/`os.date`**（重建表）；`break`/`brk` host 表；`env._G` 指向 module 自身环境。
- **按构造缺席**（白名单不复制即不存在）：`io`、`debug`、`package`、`require`、**`coroutine`**（per-coroutine hook 预算逃逸向量，见 §2.5）、`load`/`loadstring`/`loadfile`/`dofile`（**整体丢弃**而非限制——module 只由 host 喂源，无脚本侧编译路径需要监管）、`collectgarbage`、`warn`、`unpack`、`next`、`rawget`/`rawset`/`rawequal`/`rawlen`、`setmetatable`/`getmetatable`。raw/metatable 变更类函数的排除是代理不可伪造的前提：没有它们，脚本无任何路径绕过 proxy 的 `__newindex` 守卫。
- **只读表**：所有脚本可见的绑定/stdlib 表（`break`/`brk` 链、`string`/`table`/`math`/`utf8`、os 子集）是每 runtime 一份的**读穿 proxy**——空表 + metatable `__index` 指向 registry 持有的 impl 表 + `__newindex` raise（"attempted to mutate a read-only table"）+ 锁定 metatable。赋值（`brk.ecs.spawn = f`）以有界 Lua 错误失败；`pairs(proxy)` 为空（proxy 无 raw 字段，枚举找不到任何 userdata）；单 module 无法毒化兄弟 module 的 stdlib 视图（测试钉住：A 的 mutation 尝试全部被 trap，B 的 `string.rep`/`os.clock` 完好）。
- 脚本可达面即 `break.*`/`brk.*` 的 spawn/set/get 三个 C 闭包：不 raise、不阻塞、不触碰 Lua 栈之外的状态；闭包只在既有 dispatch pcall 壳内运行（chunk staging、module call、per-hook pcall、on_unload），新增的公开 bind/drain API 是纯 C（不触碰 Lua 状态），Lua 栈在全部出口平衡（测试断言 `lua_gettop == 0`）。

### 2.8 测试钩子（test-only，`BREAK_LUA_TESTING`）

`break_lua_test` 变体编译同一批 TU 并加入：分配故障注入（单一 budget 同时覆盖 struct calloc 与 Lua allocator）、runtime 与 ECS batch 两个 double-destroy fail-stop registry（均按值查询、绝不先解引用）、类型擦除 VM accessor、module registry/env/state 探针、帧错误记录与 hooks-disabled 探针、`_test_reload_now` mid-frame reload binding。production `libbreak_lua.a` 经 nm 验证 0 个 test-hook 符号。

### 2.7 内存预算（2026-10-30）

- `BreakLuaRuntimeConfig.memory_budget`（字节，0 = 不限）：VM 分配器统计交给 Lua 的全部字节，任何会让总量超过预算的增长请求返回 NULL；Lua 先做一次紧急 GC，仍不够则抛 LUA_ERRMEM，load/reload/call/帧钩子因此以 `BREAK_LUA_OOM` 失败而不是 abort，垃圾回收后 VM 继续可用。缩小与释放总是成功。预算小到连标准库都打不开时 `create` 返回 NULL。
- `break_lua_runtime_memory_in_use(rt)` 返回当前字节数（owner-only，NULL/非 owner 返回 0）；`effective_config` 回报 `memory_budget`。
- 测试：`test_break_lua_runtime` 新增 `memory_budget_caps_vm_allocation_and_fails_closed`（默认不限、过小预算 create 失败、1 MiB 预算下小请求成功、10 万元素请求 OOM 且用量不超预算、之后 VM 仍可用）；去掉预算判断后该例变红；ASan 树下 4 个 break_lua 二进制全绿。
- 使用方：编辑器 Lua console 的两个 VM 各设 64 MiB（`BREAK_EDITOR_LUA_MEMORY_BUDGET`，`editor_lua.h`）。

### 2.8 host 侧 config 更新（2026-10-30）

- `break_lua_runtime_set_config(rt, key, value)`：更新一个已绑定的 config 值，按该项 `[min, max]` 夹紧（与 bind 相同）；脚本下一次 `break.config.get` 即读到新值。owner-only（非 owner → REJECTED）；NULL runtime、NULL/空/超长 key、NaN → INVALID；未绑定的 key → STALE；失败不改动已存值。
- 测试：`test_break_lua_binding` 新增 `set_config_updates_bound_value_clamped`；去掉上限夹紧后该例变红；ASan 树 33/33。

### 2.9 batch 记录施加到运行时 ECS World（2026-10-30）

- `engine/src/script/break_lua_ecs_apply.{h,c}`：`break_lua_ecs_apply(world, schema, n, records, count, &report)`。host 用 schema 声明脚本可写的字段（组件名 + 字段名 → `ComponentType` + f32 偏移），drain 后调用。SPAWN → `world_create_entity`，成为本次调用中后续 SET 的目标；SET 写一个 f32 字段，实体缺该组件时先添加（零初始化；`world_add_component` 自 2026-10-30 起保证清零，见下）。值可为有限数、bool（1/0）或可完整解析为有限 f32 的字符串。以下情况记为 rejected 且不写入：本次调用里之前没有 SPAWN、schema 中无此组件/字段、组件未在 World 注册或尺寸放不下该字段、值无法转换、未知记录类型。不分配内存，不终止于单条失败。
- 不属于 `break_lua` 目标（该库按契约不依赖 ECS）；host 自行把这个 TU 加入构建。编辑器 Lua console 仍走自己的文档路径（`console_apply_records`，可撤销）。
- 测试：`test_break_lua_ecs_apply` 3 例（真实 Lua 模块 spawn/set 进 World，含 bool/字符串值和两次调用目标隔离；九类非法记录全部拒绝且不写入；复用 chunk 内存时新加组件被清零）。变异：去掉尺寸检查使一例变红；ASan 树 3/3。这条清零测试暴露了 ECS 本身的问题：`world_add_component` 返回的是复用行里被销毁实体的旧字节——已在 `ecs.c` 修复（新加组件 `memset` 清零），`test_ecs` 新增 `ecs_added_component_is_zeroed_on_reused_slot`（修复前失败：读到 11.0）。
- 2026-10-30 补充（修复）：字符串值原来直接交给 `strtod`，结果受 `LC_NUMERIC` 影响：宿主切到 de_DE 等逗号小数点的 locale 后，`"-2.25"` 只能解析出前半段，会被拒绝。现在先按 C 语法 `[+-]digits[.digits][e[+-]digits]` 校验，再把 `.` 换成当前 locale 的小数点后交给 strtod。这样 `"1.5"` 在任何 locale 下结果都一样，`"1,5"` 一律拒绝；多字节小数点的 locale 下，字符串值直接判失败。测试 `string_values_parse_independently_of_the_locale` 在 de_DE.UTF-8 下运行，修复前为红；本机装有 de_DE，没有装逗号 locale 的机器只能覆盖 C locale。4/4，ASan 4/4。

### 2.10 P9 调试、表值、host 句柄与 Actor 适配（2026-11-02）

- 独立可选 `break_lua_debug` 默认关闭。断点、INTO/OVER/OUT 和局部变量/调用栈检查均在同步 line-hook 暂停回调内执行；栈最多 32 个 Lua 帧，断点最多 32 个，检查输出不足或名字/字符串超长返回 `OVERLOAD`，回调外检查返回 `REJECTED`。组合 hook 同时保留 count 预算与 line 观察者。
- `break_lua_host_handle_*` 提供 64 个固定槽的 `{slot, generation}` 身份；release/复用后旧值 `STALE`。Lua 侧 full userdata 只保存整数并由锁定 metatable 标识，marshal 时重新查 registry，不包含 host 地址。
- `break_lua_table.h` 提供预分配节点树和 `runtime_call_table`：节点上限 256、表递归上限 16、字符串 payload 上限 127，实际创建参数可更小。Lua 返回先写 scratch，完整成功或 thread 提前终止路径提交；超深/节点/字符串、循环表和除返回表值中 `LUA_TTHREAD` 外的不支持类型均有界失败且旧输出不变。thread 只成功结束当前表并保留有效前缀，nested parent 继续遍历，scalar `BreakLuaValue` 仍拒绝 thread，详见文末补充。表中的 function 值固定为调用方持有的函数引用句柄（`BREAK_LUA_TABLE_FUNCTION`），失败时释放本次固定的句柄，见 `lua_debug_binding.md`“表中的 function 值”。
- 独立 `break_kernel_lua` 经 `break_kernel` 通用脚本桥把类 `lua_module` 接到 `on_actor_tick(handle, dt)`。每个 Actor 的句柄跨 tick 稳定，despawn 立即 release；模块错误、缺失 hook 或预算失败只记录 `BreakKernelLuaFault`，不阻断其他 Actor。
- 调试器不改变模块白名单，`debug/package/require/coroutine/load` 仍缺席。本轮没有远程调试、socket 或监听入口；未来远程功能必须在独立应用中显式启用并完成授权。

### 2.11 host 侧模块数值写入（2026-12-15）

- `break_lua_runtime_set_module_number(rt, module, name, value)` 原始写活动模块环境中的全局；`break_lua_runtime_set_module_table_number(rt, module, table, key, value)` 只在环境已有同名 table 时原始写字段，不沿白名单 metatable 回落，也不创建缺失表。模块、变量、表和键名非空且按 128 字节上限有界检查；未知模块 `STALE`，缺失/非 table 目标与畸形名字 `INVALID`，非 owner `REJECTED`，Lua 分配失败 `OOM`。
- 两种写入都经共享 `BREAK_LUA_OP_SET_NUMBER` 受保护 dispatch，公共 API 不暴露 `lua_State`；测试用真实模块函数回读全局和表字段，并覆盖缺失表、非 table、未知模块、非法名字、非 owner、OOM 后原值不变与栈平衡。`test_break_lua_module` 26/26，ASan+UBSan 同数通过；14 项相关变异（含 core_app 接线）全部判红。
- core_app 的 Track View ScriptVar 节点使用该 API 写当前关卡的 `director` 模块，详见 `movie_sequence.md` 第 38 节。写入的是该模块的私有环境，不是跨模块共享的 base 全局表。

## 3. 设计-only / 未实现

- **LuaJIT**：Stage 3.5 延期项，本计划不交付（gating 条件见 roadmap）。
- LuaJIT 评估结论（已评估，不采纳）：见 [`luajit_evaluation.md`](luajit_evaluation.md)。
- **engine/demo 集成**：未做（§2.9 提供了施加到 World 的 helper，但 demo 未接入）。
- **CLOSED/TIMEOUT 语义**：枚举保留，无 API 映射。

## 4. 验证证据索引

- focused ctest：`test_break_lua_runtime`（9，含 §2.7 内存预算）+ `test_break_lua_module`（19）+ `test_break_lua_value`（27）+ `test_break_lua_binding`（22）+ `test_break_lua_target_contract` + 兼容层 `test_script_lua`，在 Task 5 closeout 干净树 `build-sdd-l5`（normal）、`build-sdd-l5-asan`（ASan+UBSan，零报告；per-task lane 曾抓到并已修复 batch double-destroy 的一例真实 UAF——registry 按值查询必须先于任何解引用）、`build-sdd-l5-tsan`（TSan，四个 break_lua 二进制各连跑 10 次零报告）三树各自 6/6 全绿；`ENGINE_BUILD_TESTS=OFF` 树（`build-sdd-l5-notests`）独立构建 `break_lua` 且 nm 验证 0 个 test-hook 导出符号（仅 26 个 `break_lua_*` production 导出）。
- 全量套件（`ctest -LE 'graphics|fuzz'`，`build-sdd-l5`）：共 180 项，179 通过 + 1 项 platform-skip（`test_d3d12_dependency_gate`，Windows-only 门）、0 失败；兼容层 `engine/src/script/script_lua.c/.h` 与 `engine/tests/test_script_lua.c` 在 `master..HEAD` 全分支逐字节未动（diff 0 行）。
- 任务报告：`.superpowers/sdd/2026-10-23-lua-runtime/task-{1,2,3,4,5}-report.md`。


## 补充（2026-11-20）：arm64 Lua Runtime 验证

arm64 lane 新增全部十个 `break_lua` 标签测试：九个可执行目标共 126 例，以及宿主 CMake 目标结构契约，统一选择达到五十二项。原生与交叉 focused 均为 10/10，九组汇总为 9/24/34/33/4/5/9/4/4，无新增 skip 或驱动适配。

覆盖模块版本化热加载与旧版本保留、值/帧分发、沙箱和指令预算、稳定句柄、有界表、默认关闭的调试、内核集成和 ECS 记录应用。选择使用局部结尾锚定的显式名称，不包含旧版 `test_script_lua`；本项证据也不代表 LuaJIT 或全量 arm64 验证。


## 补充（2026-12-17）：有界表 NUMBER 的 canonical f32 存储

`BreakLuaTableValue.as.n` 的公开类型和内部节点 union 的对应类型仍是 `f64`，但表 NUMBER 的存储值恒为 `(f64)(f32)n`。builder 入口 `break_lua_table_add_node` 执行 `node->as.n = (f64)(f32)value->as.n`；Lua 返回表入口 `break_lua_table_take_children` 执行 `value.as.n = (f64)(f32)lua_tonumber(L, -1)`，嵌套值复用同一提取路径。`break_lua_table_push_node` 继续压入已规范化存储值；公共字段、布局、签名和 enum 均未改变。在本节日期，scalar `BreakLuaValue`、`BreakLuaPathValue`、模块 path 查询和模块 number setter/getter 仍使用各自原有 f64 路径，不经过这两个表存储转换；这是该表切片的时点边界，当前 scalar/path/debug 合同见文末 2026-12-18 补充。

手算并直接写入测试字面量的期望为：builder 输入 `16777217.0` 和 `0.1` 分别读出 `16777216.0` 与 `0.100000001490116119384765625`；真实 Lua 模块直接返回 `16777217`、`0.1`、`-16777219` 分别得到 `16777216.0`、`0.100000001490116119384765625`、`-16777220.0`，并保持 Lua 栈为空。其中 `0.1` 的 f32 值是 `13421773 × 2^-27`，加宽到 f64 不引入第二次舍入；两个整数按 f32 的 ties-to-even 规则舍入。期望值不是调用生产转换生成的。

TDD 先在旧实现得到 **9 passed / 2 failed**，随后普通树 table **11/11**、value **34/34**、module **28/28**。本步重建 Snowflake+ASan+UBSan 目标，并以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 运行，三组同为 **11/11、34/34、28/28**，无 sanitizer/leak 诊断。

本项只关闭表 NUMBER 表示差异。任意 full userdata 的有界表引用表示见文末后续补充，scalar `BreakLuaValue` 仍拒绝它；除 thread 专用的成功提前终止外，其它遍历转换失败仍使 Break 整体失败并保留旧输出。scalar/path 调用、生产资产和 Snowflake 未改；动态 Cry 对照、原生 Windows/macOS、完整 CTest、最终合同和远端交付不属于本步证据。


## 补充（2026-12-17）：Lua thread 只结束当前表遍历

参考 `CScriptSystem::ToAny` 对 `LUA_TTHREAD` 返回 false，所以 scalar 转换仍拒绝 thread；但 `CScriptTable::MoveNext`（`ScriptTable.cpp:427-470`）在 `PopAny` 失败时调用 `EndIteration`，保留已经取得的项并结束当前表。Break 现在只对返回表值中的 thread 对齐这个遍历边界，不把任意转换失败都改成成功。`break_lua_table_take_children` 的专用分支执行 `lua_pop(L, 2)` 后返回 `BREAK_LUA_OK`，删除 thread value 和它的当前迭代 key，不为 thread 建立节点。scratch 中已有的有效前缀随成功调用提交并替换旧输出，同表后续 siblings 不访问；nested table 只结束 child，父表恢复自己的迭代并继续，公开调用结束时 Lua 栈为空。scalar `BreakLuaValue` 的 thread 转换仍为 `FAILED`，没有新增 coroutine 构造或公开 API，thread 仅由测试环境注入。

直接证据使用 `thread_prefix = {[1]=1, [2]=thread_userdata, [3]=3, [4]=4}`。当前 vendored Lua 的 raw `lua_next` 顺序为 key **3、1、2（thread）、4**；raw witness 直接确认 key **4** 在 thread 之后被访问。转换结果为三个节点（root 加两个 children），实际顺序是 **3=3，然后 1=1**；thread 和 post-thread **4=4** 都不在输出中。`thread_nested` 保留 `first=7`、child 内同样的 **3=3，然后 1=1** 前缀以及 parent 后续的 `last=8`，总计六个节点（含 root），证明 nested-parent continuation。

两处栈相关修正均有明确记录：生产分支由 `lua_pop(L, 1)` 改为 `lua_pop(L, 2)`，同时移除 value 与当前 key，避免 nested parent 因残留 key 在下一次 `lua_next` 报 `invalid key to 'next'`；raw `lua_next` witness 在 `lua_pcall` 失败和正常结束两个出口都执行 `lua_settop(L, base)`，恢复到进入时高度。`thread_prefix`、raw witness 和 `thread_nested` 之后都断言 `lua_gettop(L) == 0`，stale host-handle 与已释放 userdata-ref 参数的失败路径也保持空栈。

`table_call_preserves_full_userdata_and_stops_at_threads` 覆盖 arbitrary full userdata 的引用身份往返、显式 unref、double-unref `INVALID`、已释放参数在 Lua 前拒绝，以及旧输出和空栈保持。无效 key 类型、失效 host handle、其它不支持的值、字符串/节点/深度超限、分配失败、指令预算跳闸和 Lua 调用错误继续使用各自既有错误码及旧输出/引用回滚。成功前缀中已固定的 function/userdata 引用仍归调用方所有，不执行 failure-only 回滚；真正的失败路径仍恢复旧输出并释放本次固定的引用。

本步重建 Snowflake+ASan+UBSan 的 table/value/module 三目标，并以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 分别执行，结果为 table **11/11**、value **34/34**、module **28/28**，无 sanitizer/leak 诊断。本步只完成 focused sanitizer 与文档同步；本切片的完整 CTest、最终合同、后续独立验收和远端交付尚未执行，长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：有界分数 number 表键转换

参考 `CScriptTable::MoveNext`（`ScriptTable.cpp:451-455`）的 number-key 转换为 `iter.nKey = (int)lua_tonumber(L, -1)`。`break_lua_table_take_children` 现在分两条路径处理：`lua_isinteger(L, -2)` 为真时，既有 `(i64)lua_tointeger(L, -2)` 完全不变，C `int` 范围外的 Lua integer-subtype 值仍保留为 i64；其它 `LUA_TNUMBER` 先经 `lua_tonumber` 读取，只有 finite 且处于闭区间 `[-2147483648.0, 2147483647.0]` 才接受，并执行 `(i64)(i32)number`。i32 转换向零截断，故 **`1.5 -> 1`**、**`-1.5 -> -1`**，随后加宽到既有 `integer_key` 并设置 `key_is_integer`。该标志描述转换后的 key，不再意味着原值必定具有 Lua integer subtype；host builder 的 i64 key 路径未改。

NaN、正负 Inf 和 C `int` 范围外的 number 在任何浮点转整数 cast 前拒绝，返回 `BREAK_LUA_FAILED`，旧输出经 scratch rollback 原子保留，公开调用恢复空栈。范围检查只覆盖参考 cast 有定义行为的输入，不推断参考对非有限或越界值的结果。其它 key 类型仍走原有拒绝路径；字符串 key、函数/lightuserdata 值、full-userdata 引用和 thread 专用成功提前终止合同均不因本项改变。

直接用例 `table_call_converts_fractional_number_keys` 从真实模块取得 `{[1.5]=1, [-1.5]=2}`，断言三个节点（含 root），由 `integer_child` 遍历 siblings 按整数 key 查找并分别核对值 `1.0`/`2.0`，不依赖 Lua sibling 迭代顺序，且最终 `lua_gettop == 0`。恢复旧输出 marker 后，正 Inf（`[1/0]`）和正向越界（`[1e20]`）都验证失败原子性与空栈；后续补充的 `[-1/0]` 与 `[-1e20]` 同样直接验证失败原子性和空栈；NaN 由同一个转换前 guard 拒绝。

Task 1 的预期 RED 为 **11 passed / 1 failed**，GREEN 为普通树 table **12/12**、value **34/34**、module **28/28**，独立复审清洁。本步 Snowflake+ASan+UBSan 目标重建成功，在 `ASAN_OPTIONS=detect_leaks=1` 与 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 下三组分别为 **12/12、34/34、28/28**，无 sanitizer/leak 诊断。本步没有执行完整 CTest、最终合同或远端交付；长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：有界表的 full-userdata registry 引用

`BreakLuaTableValueType` 尾部追加 `BREAK_LUA_TABLE_USERDATA`，`BreakLuaTableValue.as` 增加 `u32 userdata_ref`。有界表提取 arbitrary full userdata 时通过 `luaL_ref` 固定原对象，保留对象身份和既有 metatable，并使对象存活到引用释放或 runtime 的 `lua_close`。同一对象在返回表中出现多次时，每个 occurrence 都有独立的调用方所有引用；参数 USERDATA 节点以 `lua_rawgeti` 恢复原对象，Lua 中的身份比较因此成立。公共 API 不导出原对象地址。

每 runtime 有 **16** 个 `BREAK_LUA_MAX_USERDATA_REFS` 槽，和 function-ref 的 16 槽、host-handle 的 64 槽互不消耗。有效 `BreakLuaHostHandle` full userdata 继续成为 `BREAK_LUA_TABLE_HOST_HANDLE`；带 host metatable 但 registry 身份失效的值传播原校验错误（stale 为 `STALE`），不会落入 arbitrary-userdata 固定路径。

`break_lua_runtime_unref_userdata` 释放调用方引用：NULL runtime `INVALID`、非 owner `REJECTED`，越界/空闲/double-unref `INVALID`。释放后的槽可以复用，旧数值句柄不得继续保存使用。参数引用越界或指向空闲槽时，在模块运行前返回 `INVALID` 并保留旧输出、恢复空栈；占用中的引用则压入原 full userdata。

userdata-ref 容量耗尽为 `OVERLOAD`，`luaL_ref` 分配失败为 `OOM`。失败调用通过既有 scratch/transaction 路径恢复旧输出，回滚本次新固定的 function 与 userdata 引用并恢复空栈；不会释放旧输出已经持有的引用。成功提交（含 thread 成功前缀）后，所有新固定引用由调用方逐个释放，成功前缀引用不执行 failure-only 回滚，替换输出本身也不隐式 unref。

used-slot 探针 `break_lua_test_userdata_ref_count` 仅存在于 `BREAK_LUA_TESTING`；nm 验证 production `libbreak_lua.a` 无该符号，而 `libbreak_lua_test.a` 导出它。scalar `BreakLuaValue` 继续拒绝 arbitrary full userdata，表引用支持不改变 §2.4 的标量模型。测试经 test-only 模块环境注入对象，未增加脚本构造器、metatable 创建或公开 `lua_State`。

`table_call_preserves_full_userdata_and_stops_at_threads` 覆盖身份往返、unref、double-unref 和释放后参数拒绝；`table_full_userdata_ref_capacity_and_oom_roll_back` 覆盖 17 个对象的容量失败、逐分配预算 OOM、旧输出/marker、零占用槽、空栈和最终成功释放。普通与 Snowflake+ASan+UBSan 的 table **13/13**、value **34/34**、module **28/28**，无 sanitizer/leak 诊断。证据仅限上述有界表表示与 focused suites，不包括全部 `IScriptTable` 方法、脚本构造器、完整 CTest、最终合同或远端交付。


## 补充（2026-12-17）：标量 lightuserdata 保留精确指针身份

参考 `CScriptSystem::ToAny` 将 `LUA_TLIGHTUSERDATA` 映射为 `ANY_THANDLE` 并原样保存 `lua_topointer`，`PushAny` 以 `lua_pushlightuserdata` 发回同一指针（`ScriptSystem.cpp:1508-1510,1557-1560,1610-1615`）。Break 的标量 `BreakLuaValueType` 现在在 `BREAK_LUA_VALUE_HOST_HANDLE` 后追加 `BREAK_LUA_VALUE_LIGHTUSERDATA`，既有 enumerator 的顺序和数值不变；`BreakLuaValue.as` 新增 `void *light_userdata`。证据等级为 **source-derived + unit**。

宿主以 `type = BREAK_LUA_VALUE_LIGHTUSERDATA` 和 `as.light_userdata` 构造标量参数。`break_lua_push_value` 使用 `lua_pushlightuserdata`，`break_lua_take_value` 在 full-userdata 分支前识别 `LUA_TLIGHTUSERDATA`，以 `lua_touserdata` 提取并标记同一新类型，因此 host-built value → push → Lua → extraction 全链保留精确 `void *` 身份。有界表 builder 继续原样复制其 `light_userdata` 字段，表 push/take 路径与标量路径对称但相互独立；没有把指针转换成 `BreakLuaHostHandle`、full userdata、registry 引用或数值。

该指针是 opaque、非 owning 身份：绑定不解引用、不校验、不保留也不释放 pointee。只有受信宿主可以显式注入非地址敏感值；Lua 可以比较该值并通过 `tostring` 观察地址，宿主必须保证 pointee 在 Lua 保留期间及后续宿主使用期间有效。该例外不开放 World/RHI/physics/network/OS 等特权句柄，不新增脚本构造器、解引用、metatable 或公开 `lua_State`，预算 sentinel 的不可观察性保持不变。

scalar 与 table 的边界保持独立：标量 arbitrary full userdata 和 thread 仍不可表示并按原路径返回 `FAILED`，有效 host-handle full userdata 仍走既有 registry 校验；有界表的 arbitrary-full-userdata registry 引用，以及返回表遇到 thread 时只成功结束当前表的专用遍历合同均不变。本项没有把这些表语义扩展到标量，也没有改变函数引用、host handle、number/string 或预算行为。

直接 `call_round_trips_light_userdata` 先因 enum/字段缺失编译 RED，再经真实标量 `echo` 模块核对返回类型、非 NULL token 的精确指针一致性和空 Lua 栈。普通树 value/table/module 为 **35/35、13/13、28/28**。本步按 brief 重建 Snowflake+ASan+UBSan 三目标，并分别以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 运行，结果同为 **35/35、13/13、28/28**，无 sanitizer/leak 诊断。本步只完成 focused sanitizer 与文档同步；完整 CTest、最终合同、后续独立验收和远端交付尚未执行，长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：标量 full userdata 的引用身份、共享所有权与回滚

本节给出当前标量合同；前文各 dated section 中“当时 scalar 仍拒绝 arbitrary full userdata”的文字保留为该切片时点的历史。参考 `CScriptSystem::ToAny` 把 `LUA_TUSERDATA` 附着为脚本表对象，而不是提取 payload 指针，`CScriptTable::Attach` 再以 `lua_ref` 保留对象（`ScriptSystem.cpp:1569-1578`、`ScriptTable.cpp:73-80`）。Break 以公开 `BREAK_LUA_VALUE_USERDATA` + `as.userdata_ref` 的受限 registry 引用对齐这一 attached-object 身份与 Lua 生命周期，证据等级为 **source-derived + unit/focused/sanitizer**，不表示参考数据结构逐字节兼容。

`BREAK_LUA_VALUE_USERDATA` 追加在 `BREAK_LUA_VALUE_LIGHTUSERDATA` 后，既有 enumerator 不变，`BreakLuaValue.as` 增加 `u32 userdata_ref`。转换通过 `luaL_ref` 固定原 full userdata，保留身份和既有 metatable；同一对象的每个成功返回 occurrence 都取得独立数值句柄，参数压栈时经 `lua_rawgeti` 恢复同一 Lua 对象，所以直接身份比较成立。公共 API 不导出 payload 地址，也不新增脚本构造器、metatable 创建或公开 `lua_State`。

host 分类先于 arbitrary fallback：metatable 匹配且 registry 身份有效的 host userdata 仍成为 `BREAK_LUA_VALUE_HOST_HANDLE`，不消耗 userdata-ref；匹配 host metatable 但身份 stale/invalid 时传播原校验错误（stale 为 `STALE`），绝不降级成 arbitrary userdata 绕过检查。只有 metatable 缺失或不匹配的值才进入 arbitrary-full-userdata 固定路径。table 提取继续以 NULL transaction 保留 host-handle-only 分类，并只在其既有 `FAILED` fallback 中使用共享 pin helper。

scalar 与有界表共享每 runtime **16** 个 `BREAK_LUA_MAX_USERDATA_REFS` 槽；它们与 16 个 function-ref、64 个 generation-checked host-handle 槽互不消耗。第 17 个同时存活的 scalar/table userdata 引用返回 `OVERLOAD`，`luaL_ref` 分配失败返回 `OOM`。调用方以 `break_lua_runtime_unref_userdata` 显式释放：NULL runtime 为 `INVALID`，非 owner 为 `REJECTED`，越界、空闲和 double-unref 为 `INVALID`。释放后槽可复用，旧数值句柄没有 generation 保护，必须废弃；越界、空闲或已释放参数在进入 Lua 前 `INVALID`。runtime 销毁时的 `lua_close` 清理仍未释放的 registry 对象。

`break_lua_runtime_call` 与 `break_lua_runtime_call_ref` 各自持有 zero-initialized `BreakLuaUserdataTxn`。成功时每个返回引用转归调用方，绝不自动 unref；失败时先把 userdata-tagged 返回槽清零为 NIL，再释放本次事务固定的全部引用，包括 allocator longjmp 后的 OOM 路径。准入前错误仍不写返回缓冲；准入后仍先 NIL-prefill，失败只清除上述 userdata 槽，既有非 userdata 成功前缀不被改成 whole-buffer transaction。公开出口恢复 Lua 栈。table 的真正失败仍先恢复旧输出树，再回滚本次新固定的 function/userdata 引用；thread 导致的成功前缀则提交 scratch，前缀中的新引用归调用方所有，不执行 failure-only 回滚，替换输出也不隐式 unref 旧输出引用。

编辑器把 `BREAK_LUA_VALUE_USERDATA` 与 HOST_HANDLE/LIGHTUSERDATA 一样显式分类为有界 `error: console: result not representable`，不格式化对象地址。只有对应 print/result `break_lua_runtime_call_ref` 返回 `BREAK_LUA_OK` 时，编辑器才在处理完其缓冲后逐个 unref 并清零 USERDATA 槽，随后释放函数引用；失败调用绕过编辑器清理并依赖上述 scalar rollback，避免读取准入前尚未初始化的缓冲或 double-unref。

Task 1 实现提交为 `840ad5c56ac68e99dbf4bbfb451e9a46c6592531`。先取得缺少 enum/union member 的编译 RED，再在只补公共形状后取得行为 **35 passed / 2 failed**；conversion mutation 复现 **35/2**，rollback mutation 得到 **36/1**。最终 focused CTest **4/4**，直接 value **37/37**、table **13/13**、module **28/28**、handle **4/4**（合计 **82/82**）。原单 VM OOM sweep 会因 `luaL_unref` 建立 registry freelist、后续 `luaL_ref` 无分配复用而漏掉预算零 OOM；实际测试改为 name/ref 两个 sweep 各用独立 fresh VM，capacity 另用独立 VM，sweep 与断言未变。`agent-886` 独立批准 Task 1。

Task 2 实现提交为 `32e096fa225bf54b6f5b735968d4ad382ed49fa4`，success-only 清理修复为 `c36392217eb41dfdf2358d4e97d3f5a30800a25e`。持久 `state.pending_full_userdata` fixture 下的 diagnostic mutation 取得 **39/40**，GDB backtrace 经过 `break_lua_pin_userdata`、`break_lua_take_value` 和 `break_lua_call_ref_impl`，证明有效对象确实进入 scalar 转换；修复后普通与 Snowflake+ASan+UBSan editor 均 **40/40**。Snowflake+ASan+UBSan 顺序运行还记录 value **37/37**、table **13/13**、module **28/28**、handle **4/4**、editor **40/40**，合计 **122/122**，无 sanitizer/leak 诊断。production `libbreak_lua.a` 无 `break_lua_test_userdata_ref_count`，test `libbreak_lua_test.a` 导出该符号。`agent-889` 对 Task 2 fix round 的两项发现均判定 ADDRESSED。

本节 Task 1/2 阶段只交付上述标量身份/生命周期、共享容量、失败回滚和编辑器所有权切片；当时尚未执行完整 CTest、whole-slice 独立评审或远端交付。后续复审加固、core_app 所有权修正和首次完整验证见下节；长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：whole-slice 复审、所有权加固与首次完整验证

whole-slice reviewer `agent-892` 返回 **Ready to merge: Yes**，无 Critical/Important，提出四项 Minor 加固/审计事项。修复提交 `255159bee29b1f118aebf6cb9831803ec1c642f2`（`lua: harden scalar userdata ownership`）后，scoped reviewer `agent-894` 将四项全部判为 **ADDRESSED**，无新破坏或范围外观测。`agent-891` 的文档审计 Minor 也由 `progress.md` 与 `final-review-fix-report.md` 中精确的 Grep 路径、regex 和 match triage 关闭。既有 vendored-Lua `tmpnam` 链接警告保持非阻断。

直接混合容量用例 `table_and_scalar_full_userdata_share_capacity_and_rollback` 先持有一个 table ref 和 14 个 scalar ref，再调用两结果 scalar pair：第一个结果占用合并第 16 槽，第二个 pin 尝试合并第 17 槽。实际要求 `BREAK_LUA_OVERLOAD`、两个失败输出 NIL、既有 15 个引用全部保留、栈为空，并在显式释放后计数归零。移除 full-slot 拒绝的 mutation 得到 table **12 passed / 2 failed**，精确恢复后 **14/14**，证明 scalar/table 的共享容量不是两个独立预算。

标量身份测试现在以 `lua_rawequal` 直接比较原对象与 pin 后对象的 metatable；替换 metatable 的 mutation 得到 value **37/1**，恢复后 **38/38**。`call_stale_host_handle_return_is_stale_not_arbitrary_userdata` 经真实 scalar 调用验证已释放 host 的返回为 `BREAK_LUA_STALE`、NIL 输出、零 arbitrary-userdata ref 和空栈；把 resolver 错误改成 arbitrary pin 的 mutation 同样得到 **37/1**，恢复后 **38/38**。

core_app 的 `app_shake_properties` 在非 number 拒绝分支中只释放 `error == BREAK_LUA_OK && result.type == BREAK_LUA_VALUE_USERDATA` 的成功结果；failed scalar call 仍由事务回滚拥有清理责任，numeric NaN/Inf/out-of-range 不进入该 unref 分支。真实 `core_app_run` 路径在修复前得到 **148 passed / 1 failed**，观测到成功转换后的 ref 泄漏；修复后 **149/149**，拒绝点 used refs 为 0 且 Lua 栈为空。两个窄 core_app Lua hook 只编进 `core_app_runtime_test`；production `core_app_runtime` 与 `break_lua` 均无测试符号，对应 test libraries 保留这些符号，CTest 注册数未增加。

当前普通与 Snowflake+ASan+UBSan 直接证据各为 **273/273**：value **38/38**、table **14/14**、module **28/28**、handle **4/4**、editor **40/40**、core_app_runtime **149/149**；focused CTest **6/6（0.69 秒）**，无 sanitizer/leak 诊断。前文的 **37/13/122** 等数字保留为 Task 1/2 阶段历史，当前证据以本段为准。

Controller 随后在 clean committed HEAD `255159bee29b1f118aebf6cb9831803ec1c642f2` 实际执行 `cmake --build build-predict -j16 && ctest --test-dir build-predict --output-on-failure -j16`：完整构建成功，**684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（233.88 秒）**。四个 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。随后三项仓库合同 **3/3 PASS（48.61 秒）**，`git diff --check` 与 `git status --short` 干净。这是代码 HEAD `255159be` 的首次完整验证，不是后续 documentation HEAD 的最终门禁；最终 documentation HEAD 完整复验和远端交付仍未执行。

证据范围为 **source-derived + unit/focused/sanitizer + HEAD 255159be 的本机完整 CTest/合同**。不据此声称完整 CryENGINE parity、全部 `ScriptAnyValue`/`IScriptTable` 行为、动态 Cry、原生 Windows/macOS、真实 GPU 或 CI 验收，长期 parity 继续 active。


## 补充（2026-12-18）：scalar/path/debug NUMBER 的 canonical f32 当前合同

前文 2026-12-17 表 NUMBER 节关于 scalar/path 保留额外 f64 精度的文字只描述当时边界。当前五个既有生产转换点为：

1. `break_lua_push_value` 以 `(lua_Number)(f32)value->as.n` 压入标量 NUMBER，覆盖 named/pinned call 的 host-built 参数，且不修改 caller-owned 输入。
2. `break_lua_take_value` 以 `(f64)(f32)lua_tonumber(L, idx)` 提取标量 NUMBER 结果。
3. `break_lua_set_number_impl` 以 `(lua_Number)(f32)ctx->value` 压入模块全局或既有模块表字段的 setter 值，raw lookup、受保护 dispatch 和失败语义不变。
4. `break_lua_get_path_value_impl` 以 `(double)(f32)lua_tonumber(L, -1)` 提取最终 path NUMBER；中间遍历仍是 table-only raw 查询。
5. `break_lua_debug_local_value` 以 `(f64)(f32)lua_tonumber(L, index)` 提取数值 debug local。

canonical representation 是先把数值经一次 C f32 转换，再精确加宽到既有公开字段；`BreakLuaValue.as.n`、`BreakLuaDebugValue.as.n` 仍为 `f64`，`BreakLuaPathValue.number` 和 number-setter 参数仍为 `double`，不是把公开布局改成 32 位。公共 enum、字段顺序、函数签名、错误分类、NIL 预填、引用所有权、owner/budget/pcall、失败写入保留、path NIL/zero-on-error 和 Lua 栈恢复均不变。既有有界表 NUMBER 两个转换入口保持原实现，scalar fallback 继续复用上述 scalar 转换。

手算并直接写入测试的精确期望为 `16777217.0 -> 16777216.0`、`0.1 -> 0.100000001490116119384765625`、`-16777219.0 -> -16777220.0`；`0.1f = 13421773 × 2^-27`，两个整数使用 f32 ties-to-even，f64 加宽不引入第二次舍入，期望未由生产 cast 生成。

实际 TDD 记录为：Task 1 提交 `0da34ef10b045a517785af662fd640285fc4bda4`，行为 RED **38 passed / 1 failed**，GREEN value **39/39**、table **14/14**。Task 2 提交 `cee81909759cbca9a440766c2c8281c785cbb47f`，RED **28/1** 首先由 raw setter witness 检出，GREEN module **29/29**、value **39/39**。Task 2 fix round 提交 `c77de1ea45bebeb919b709183e1ade12b8e22a7e`，增加未经 setter 的 chunk raw `literal_fraction = 0.1` path；单独移除 path-read cast 的 mutation 再现 **28/1**，精确恢复后回到 **29/29、39/39**，因此 setter 转换不能掩盖 path 转换缺失。`break_lua_test_module_env_number` / `break_lua_test_module_state_number` 等 raw VM probes 未规范化、未改实现。

Task 3 提交 `6bace1e1596cb4be04309041f8cbfce2a3f2ad9f`。最初 host input `0.1` 进入 paused `inner(value)` 的 fixture 无效：Task 1 scalar push 已在暂停前规范化参数，旧 debug extraction 因而已得到目标值，pre-change 运行意外 **10/10**，不能证明 debug cast。当前 fixture 改为无 host 参数的 chunk-defined `raw_number`，执行 `local value = 0.1` 后在下一行 `return value` 断点检查真实 local；raw Lua local 直到 debug extraction 才规范化。修正后 RED **9/1**，随后普通 direct GREEN 为 value **39/39**、table **14/14**、module **29/29**、debug **10/10**、handle **4/4**、editor **40/40**、core_app_runtime **149/149**，focused CTest **7/7**。

Task 4 Stage A 在 `build-aoi-asan`（`BREAK_ENABLE_SNOWFLAKE=ON`，C flags 含 `-fsanitize=address,undefined`，Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`）重建七目标，并以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 顺序执行。实际七组计数同为 **39/39、14/14、29/29、10/10、4/4、40/40、149/149**，合计 **285/285**，无 AddressSanitizer/LeakSanitizer/UBSan 或 leak 诊断。`nm -A -g --defined-only` 确认 production `libbreak_lua.a` 不导出 `break_lua_test_lua_state` 或 `break_lua_test_userdata_ref_count`；test archive 的正对照仍导出二者。既有 vendored-Lua `tmpnam` linker warning 仅记为 pre-existing。

frame `delta_seconds`/`dt` 仍原样传递；raw VM probes、ECS/config 记录、legacy `script_lua`、table keys/vector conversions、raw diagnostics、core_app scene/physics 数值、其它 numeric protocols、网络与 Snowflake 均未因本切片改变。证据为 source-derived + unit/focused/sanitizer。

Whole-slice review（2026-12-20）返回 **With fixes**，无 Critical。Important：named/pinned `echo` 的结果由返回端 take 规范化，单独移除 scalar push cast 时原测试仍绿。修复在既有 scalar 测试中加入 chunk `capture(value)`，用未改动的 `break_lua_test_module_env_number` 直接观察 Lua 实际收到的 named 与 pinned 参数；仅移除 push cast 为 **38/1**，逐字节恢复后 value **39/39**、table **14/14**，Snowflake+ASan+UBSan value **39/39** 且无诊断。Minor：两处新引用目录更正为 `CryCommon/IScriptSystem.h`。fix wave 不含生产改动；全新独立 reviewer `agent-926` 的 scoped rereview 判定两项均 **ADDRESSED**、无新破坏。Step 4 完整门禁已在 code HEAD `1a04f1af` 通过（684 项 0 失败、4 项按配置跳过，随后三项合同 3/3，退出码均为 0），随后在最终 documentation HEAD 复验并交付：最终 documentation HEAD `2b47fb9a34b154fcc4e65c68f399f4f328ca9534` 上复跑同一组命令：build、ctest、contracts 退出码均为 0，未过滤 CTest **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（459.35 秒）**，四个 skip 不变，三项合同 **3/3 PASS（46.57 秒）**，门禁后 HEAD 未变。`git fetch origin` 后领先 `origin/master` 10 个提交、落后 0 个；`git push origin master` 退出码 0（`2676320c..2b47fb9a`）；再次 fetch 后工作区干净，本地与 `origin/master` 均为 `2b47fb9a34b154fcc4e65c68f399f4f328ca9534`，左右计数 **0 0**。 长期完整 CryENGINE parity 继续 active。

## 补充（2026-12-21）：lightuserdata 指针文本按值比较

`0d3952ca`（2026-12-17）把 `table_call_round_trips_light_userdata` 的指针文本断言改为与宿主 `snprintf("userdata: %p")` 的精确字节比较。ISO C 未规定 `%p` 的格式，远端 MinGW 作业因此连续 14 次失败（宿主渲染 `000000884A1FFCC0`，Lua 渲染 `000000884a1ffcc0`）。本切片改为按值比较：要求文本以 `userdata: ` 开头，其余部分只能是可选的 `0x`/`0X` 前缀加十六进制数字，并等于宿主 `%p` 渲染的数值；新增 `pointer_text_parser_accepts_only_hexadecimal_addresses` 直接覆盖解析器（两种大小写、两种前缀、`(nil)`、尾随字符、正负号、空白、溢出）。精确指针身份断言未变，vendored Lua 未修改。第 62 行关于脚本可观察 `%p` 地址的描述仍然成立。
