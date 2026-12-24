# Lua 调试、受限表值与 Actor 脚本适配设计

日期：2026-11-02

## 1. 目标与边界

本子项目实现总设计 P9：默认关闭的断点与单步、真实调用栈和局部变量检查、与指令预算共存的调试 hook、有递归/节点/字符串上限的表值、带 generation 的稳定 host 句柄，以及 Actor 类 `lua_module` 到 `on_actor_tick` 的真实接线。

不实现远程调试协议、socket 监听、网络命令面或阻塞式调试会话。宿主若未来增加远程调试，必须在独立应用中显式启用并完成授权；本设计不新增任何入口。`break_lua`、`break_kernel`、`engine`、`engine_demo`、`dxx_break` 不因调试器或 Actor 适配器而相互耦合。

## 2. 方案取舍

### 采用：同步暂停回调 + 私有执行 hook 组合层

独立 `break_lua_debug` 库注册运行时内部的执行观察者。暂停发生在 Lua line hook 内，宿主回调同步读取仍然存活的帧与局部变量，并返回继续或下一步动作。VM 不带状态返回宿主事件循环，因此不存在“恢复一份已退栈上下文”的假象，也不需要跨线程控制 `lua_State`。

`break_lua` 内部组合预算 count hook 与调试 line hook。预算布防/撤防统一经过组合层，二者不会互相覆盖；count trip 仍抛宿主私有 sentinel，脚本不可捕获。

### 不采用：公开 `lua_State` 或脚本 `debug` 库

直接暴露 `lua_State` 会破坏稳定 ABI、owner 线程和 pcall 边界；把 Lua `debug`/`package` 加入白名单会让沙箱模块绕过预算、读取其他模块或加载未审查代码。调试库仅包含项目私有头并使用 C API，公开消费者只接触 opaque runtime/debugger 和有界 POD。

### 不采用：阻塞轮询或本轮实现远程调试

在 hook 内自旋等待另一线程既违反单 owner 线程约束，也会与 TSan/预算语义冲突。同步回调足以覆盖确定性断点、步进和检查，且不扩大攻击面。

## 3. 调试器合同

### 3.1 生命周期与默认状态

- `break_lua_debug_create(runtime, config)` 创建一个 runtime 至多一个的调试器；runtime 与 debugger 均为单 owner 线程对象，debugger 必须先于 runtime 销毁。
- 创建后 `enabled == false`。可以预设有界断点，但禁用时不安装 line hook、不产生暂停，也不改变既有执行结果。
- `break_lua_debug_set_enabled` 显式启停。断点表容量固定为 32；断点 id 单调分配，清除未知 id 返回 `STALE`，容量满返回 `OVERLOAD`。
- `STEP_INTO` 在下一条 Lua 行事件暂停；`STEP_OVER` 只在不超过请求时调用深度的行事件暂停；`STEP_OUT` 只在更浅调用深度暂停。继续执行会清除一次性步进请求，已启用断点继续有效。

### 3.2 暂停与检查

暂停回调收到原因（断点/步进）、模块名和行号。只有回调执行期间检查 API 有效；其他时刻返回 `REJECTED`，避免保存 Lua 内部帧指针。

- 调用栈按当前帧到最外帧排列，每项含有界模块名、函数名、当前行和定义行。最多捕获 32 帧；更深或调用方输出容量不足显式返回 `OVERLOAD`，不静默截断。
- 局部变量通过 `lua_getlocal` 在暂停现场读取。名字最多 63 字节；字符串值最多 127 字节；超出显式返回 `OVERLOAD`。nil/bool/number/string 保留值，其他 Lua 类型以 `OTHER` 和有界类型名报告，不伪装成 nil。
- 回调返回 `CONTINUE`、`STEP_INTO`、`STEP_OVER` 或 `STEP_OUT`。检查过程不调用 runtime 重入 API，不分配内存，不修改脚本变量。

### 3.3 与预算协作及沙箱

统一 hook 分派 count 事件给既有预算回调、line 事件给调试观察者。预算在模块加载/reload、`on_unload`、frame hook、直接 call/call_ref 中都按单次受保护执行记账；调试启停不改变预算计数，也不会清除 budget trip。直接 call/call_ref 因而不再是无预算逃逸口。

调试器只存在于宿主 C 侧。启用前后模块中的 `debug`、`package`、`require`、`coroutine`、`load` 均保持缺席；既有白名单和只读 proxy 不增加字段。

## 4. 受限表值与稳定 host 句柄

### 4.1 表构建与调用

新增不透明 `BreakLuaTable`，创建时指定并预分配节点容量（硬上限 256）、最大递归深度（硬上限 16）和最大字符串 payload（硬上限 127）。根节点在建表时存在。构建器只允许新增子节点，不允许回指，因此宿主构造的图天然无环；每个节点记录深度，超深、节点满、字符串超界分别返回 `OVERLOAD`，不截断。

表键支持有界字符串和整数；值支持 nil、bool、number、string、子表和 host 句柄。`break_lua_runtime_call_table` 以一个表为参数并以一个表接收返回值：

- Lua → host 遍历设有总节点与深度预算；共享表按新节点展开，环由深度上限有界拒绝。
- 不支持的 key/value 类型返回 `FAILED`；唯一的值类型例外是返回表中的 `LUA_TTHREAD`，它按后文合同成功结束当前表遍历。超长字符串、节点或深度超限返回 `OVERLOAD`。
- 输出先写入创建时预分配的 scratch 节点区，完整成功或 thread 提前终止路径提交；其它失败保持原输出表不变。
- 调用仍使用既有模块 raw-field 查找、owner 检查、pcall 和指令预算。Lua 栈在所有出口恢复。

### 4.2 host 句柄

`BreakLuaHostHandle` 为 `{slot, generation}`，不含 C 指针。每个 runtime 有 64 个固定句柄槽；acquire 关联一个宿主定义的 `u64 token`（禁止把地址作为 token），resolve 验证槽、占用和 generation，release 使旧 generation 立即失效。越界、已释放或槽复用前的句柄均返回 `STALE`，双重释放也是 `STALE`。

句柄压入 Lua 时使用只含两个整数的 full userdata 和锁定 metatable，绝不压入宿主地址。模块无法构造或修改该 userdata；marshal 回 host 时重新执行 registry 校验，不能靠伪造字节绕过 stale 检查。现有标量 `BreakLuaValue` 增加 `HOST_HANDLE` 类型，Actor 与表绑定共用同一身份机制。

## 5. Actor 适配边界

新增独立可选库 `break_kernel_lua`，链接 `break_kernel` 与 `break_lua`；两者本身不互链。`break_kernel` 只增加一个不依赖 Lua 的通用脚本桥回调，实际适配由 `BreakKernelLuaAdapter` 完成。

- 创建 adapter 时登记脚本桥；`break_kernel_tick` 对每个存活 Actor，在其类配置了非空 `lua_module` 时调用 adapter。已有原生 class tick 保持原行为。
- adapter 首次见到 Actor 时 acquire 一个稳定句柄，token 编码 Entity index/generation；同一 Actor 后续 tick 复用。despawn 桥回调 release 句柄，防止代际复用继承身份。
- 每次 Actor tick 经 `break_lua_runtime_call(module, "on_actor_tick", {handle, dt})`。普通脚本错误、预算跳闸、缺失模块/函数和句柄容量失败只记录该 Actor 的有界诊断，循环继续服务其他 Actor；不会中止 `break_kernel_tick`，也不会回滚其他 Actor 已完成的脚本状态。
- adapter 保存最近错误和累计失败数，测试可读取诊断而不依赖 stdout。adapter 必须先于 application/runtime 销毁，销毁时注销自己的桥并释放全部句柄。

## 6. 错误与线程

沿用 `BreakLuaError`/`BreakKernelError`：畸形输入 `INVALID`，失效句柄或断点 `STALE`，容量/深度/字符串上限 `OVERLOAD`，owner 违规 `REJECTED`，Lua 普通错误或不支持类型 `FAILED`，Lua 分配失败 `OOM`。调试检查和 Actor 脚本均在 LogicThread/owner 上同步运行；不引入 mutex、后台线程或热路径分配。

## 7. 验证与变异

严格先写目标行为测试并看到 RED，再实现 GREEN。focused 范围包括全部 `break_lua` 测试、新调试/表/Actor 适配测试、既有 `break_kernel` 与 `core_style` 回归，以及 target contract；构建并行度固定 `-j3`。

必须分别变异并确认测试变红后恢复：断点命中、三种步进深度、调用栈内容、局部变量值、表深度、表节点数、表字符串长度、stale generation、Actor 单脚本失败隔离，以及预算与调试 hook 共存。normal、ASan+UBSan、TSan 三棵独立构建树运行 focused CTest；TSan 下不新增跨线程 VM 使用。生产 no-tests 树确认可选库可独立构建且核心应用没有新增链接。

本机测试不证明 Windows、真机编辑器或远程调试授权流程；本轮没有远程调试实现，因此也不声称其已验证。

## 补充（2026-12-13）：“不支持的类型返回失败”与参考的对照

参考 `CScriptSystem::ToAny`（`CryScriptSystem/ScriptSystem.cpp:1539-1595`）把 Lua 值转成 `ScriptAnyValue`：nil/boolean/number/string 直接转换（number 截成 float），lightuserdata 转成 `ANY_THANDLE`，table 与 userdata 都转成 `ANY_TTABLE` 并附着为表对象，function 经 `lua_ref` 转成 `ANY_TFUNCTION` 引用；`LUA_TTHREAD` 和其它类型返回 false。表遍历 `CScriptTable::MoveNext`（`ScriptTable.cpp:427-470`）用 `PopAny` 取值，取值失败时把结果当作遍历结束并 `EndIteration`。

因此标量转换“遇到不支持的类型就失败”本身与参考一致（coroutine/thread 在参考里同样转换失败），但标量拒绝不能直接描述表遍历。支持范围与遍历边界如下：
- 参考接受 function 值（成为可调用引用）。Break 已对齐（见下节）：表中的 function 值成为函数引用句柄。
- 参考把非 host 的 userdata 当表；Break 的有界表先通过独立 registry 引用保留 arbitrary full userdata 的对象身份与生命周期，scalar `BreakLuaValue` 在本节日期仍拒绝它。当前 scalar 与 table 已共享同一 registry 引用所有权模型，见文末“标量 full userdata 的当前合同”。
- 参考 number 存为 float；Break 表 NUMBER 现也在两个存储入口转换为 canonical f32，再精确加宽到既有 f64 字段，大于 2^24 的整数和分数不再保留额外 double 精度（见文末 2026-12-17 补充）。
- 参考遍历中途取值失败只是提前结束遍历（已取得的项保留）。Break 当前只对返回表值中的 `LUA_TTHREAD` 以成功前缀提前结束当前表，nested parent 继续；其它转换失败仍使整个调用失败并保持旧输出，见文末 thread 补充。
有界表和标量的 full-userdata 对象表示现均按各自有界 API 对齐；全部 `IScriptTable`/`ScriptAnyValue` 方法与脚本构造器仍是不同的范围边界。

### 后续：表中的 function 值

对应参考 `ToAny` 对 `LUA_TFUNCTION` 的 `lua_ref`。`BreakLuaTableValueType` 新增 `BREAK_LUA_TABLE_FUNCTION`，值是函数引用句柄（与 `break_lua_runtime_ref_function` 共用 16 个槽位）：

- 返回表里的每个 function 值都固定到一个新句柄，调用方持有，用 `break_lua_runtime_call_ref` 调用、`break_lua_runtime_unref_function` 释放；同一个函数出现两次得到两个句柄。
- 参数表里的 FUNCTION 节点必须是已固定的句柄，否则在 Lua 运行前返回 `INVALID`；有效句柄以原函数压入 Lua。
- 调用失败时保留旧输出，并释放本次已固定的全部句柄：槽位用尽返回 `OVERLOAD`，后续字符串超长、分配失败（包括 `luaL_ref` 内部的分配错误展开整个 op）都不泄漏槽位。旧输出持有的句柄不由新调用释放。

与参考的差异：参考的引用由脚本表对象的生命周期管理，Break 的句柄要调用方显式释放，且同时最多 16 个。证据为 **unit**：`table_call_pins_function_values_as_callable_refs` 与 `table_call_function_pins_roll_back_on_failure`（逐次分配失败注入到成功为止）先编译失败 RED，`test_break_lua_table` 7/7；三项变异（失败不释放句柄、失败不恢复旧输出、参数不检查已释放句柄）RED 后恢复。

## 补充（2026-12-16）：嵌套模块值只读查询

`break_lua_runtime_get_module_path_value(runtime, module, path, path_count, &out)` 在 live 模块环境中做 1–16 段 raw-field 查询，每段必须非空且小于 `BREAK_LUA_MAX_MODULE_NAME_BYTES`（含结尾 NUL）。例如 `{"Shake", "Properties", "Radius"}` 读取参考 Shake 属性，`{"Shake", "Properties"}` 检查表本身是否存在。接口不向应用暴露 `lua_State`，也不增加包装脚本函数。

`BreakLuaPathValue.type` 区分：缺失或 nil 的 `BREAK_LUA_PATH_NIL`、`BREAK_LUA_PATH_NUMBER`、`BREAK_LUA_PATH_TABLE`、其它类型的 `BREAK_LUA_PATH_OTHER`；非 NUMBER 时 number 为 0。在本节日期 NUMBER 返回原始 double；当前公开字段仍为 double，但保存 canonical f32 的精确加宽值，见文末 2026-12-18 补充。中间非表、空路径、超过 16 段、空或超长组件均为 `INVALID`，未知模块为 `STALE`。owner 检查先于模块和路径查询，非 owner 即使传 NULL 输出也为 `REJECTED`。有输出对象时失败统一恢复 NIL/0。raw 查询不走 metatable 白名单，不调用 Lua 回调；所有访问复用受保护 op dispatch，正常、错误和 OOM 都恢复栈。

TDD：先因类型和函数不存在而编译 RED，随后正常与 ASan+UBSan 下 `test_break_lua_module` 均为 28/28。覆盖嵌套数值、表/nil/其它类型、raw 与脚本白名单的差异、非法路径、未知模块、非 owner（含 NULL 输出）、OOM 和栈平衡。真实嵌套表链验证 16 段成功、17 段拒绝，组件长度验证 127 字节成功、128 字节拒绝；旧的 NULL 组件数组在复审中被确认不能保护上限，已替换。raw 改 metatable 查询、删除中间表检查、删除 owner 检查、错误 nil 映射四项变异均判红并恢复；删除路径上限及误写 `>=16` 两种变异也均判红并恢复。非 owner 且 NULL 输出的顺序问题先 RED 后修复。ASan 启用 leak 检测。首轮全量只有设计文档命名合同失败，修正引用后通过；之后两次全量分别出现 `test_core_app_network_remote_world` 与 `test_core_app_network_remote_projectile_production_lethal` 单项失败，两个用例单独重跑均通过，未修改网络模块。最终完整 CTest 为 679 项 0 失败、4 项按配置跳过。独立复审最终无遗留 Critical/Important/Minor 项。本切片没有修改 core_app 资产、场景、runtime 或 checkpoint，正式 Shake 场景实体仍未交付。


## 补充（2026-12-17）：表绑定保留 lightuserdata

`BreakLuaTableValueType` 在既有 FUNCTION 后追加 `BREAK_LUA_TABLE_LIGHTUSERDATA`，`BreakLuaTableValue.as` 增加非 owning 的 `void *light_userdata`。`break_lua_table_push_node` 使用 `lua_pushlightuserdata`，`break_lua_table_take_children` 使用 `lua_touserdata`，builder 与 `break_lua_table_node` 原样复制该指针，与参考 `CScriptSystem::ToAny` 将 lightuserdata 转成 `ANY_THANDLE` 并保存 `lua_topointer` 一致。

该值不是 `BreakLuaHostHandle`：后者继续负责 generation-checked Actor 身份。lightuserdata 只做不透明身份传递，不解引用、不持有、不释放 pointee，也没有新增脚本侧指针构造或解引用 API。受信宿主经有界表显式注入是“宿主地址不进入 Lua”的明确例外：脚本可以比较该值，也可通过 `tostring` 看到 `%p` 地址。因此宿主不得传入地址敏感值，并须负责 pointee 在 Lua 保留期间及后续宿主使用期间的生命周期。预算 sentinel 仍不可被脚本观察。scalar `BreakLuaValue` 仍拒绝 thread 与 arbitrary full userdata；标量 lightuserdata 的后续对齐见文末补充，有界表对 arbitrary full userdata 的现行 registry 引用合同另见文末补充。返回表中的 thread 按专用遍历合同处理，不与 scalar 转换拒绝混述。

新增 `table_call_round_trips_light_userdata` 先因 enum/字段不存在而编译 RED，再经真实模块 `echo` 验证返回节点类型和精确指针一致；`inspect` 直接验证 Lua `type == "userdata"` 与 `tostring` 的地址可见性。当时的直接表调用通过测试专用环境注入覆盖任意 full userdata 的 `FAILED`、旧输出保留与空 Lua 栈。普通与 ASan+UBSan 的 table **9/9**、value **34/34**、module **28/28**，无 sanitizer/leak 报告。没有动态 Cry 对照或生产资产改动；现行 thread 用例和成功前缀证据见文末补充。


## 补充（2026-12-17）：表 NUMBER 与参考 float 表示对齐

`BreakLuaTableValue.as.n` 的公开类型和内部节点 union 的对应类型仍是 `f64`，但存储的 NUMBER 恒为 canonical f32 的精确 f64 加宽值。两个转换点分别是 builder 的 `break_lua_table_add_node`：`node->as.n = (f64)(f32)value->as.n`，以及 Lua 返回表提取的 `break_lua_table_take_children`：`value.as.n = (f64)(f32)lua_tonumber(L, -1)`；嵌套返回值复用同一提取路径。`break_lua_table_push_node` 继续压入已规范化值，公共字段类型、布局、签名和 enum 不变。在本节日期，scalar `BreakLuaValue`、`BreakLuaPathValue`、模块 path 查询和模块 number API 仍是各自原有 f64 路径，不套用表 NUMBER 转换；这是该表切片的时点边界，当前 scalar/path/debug 合同见文末 2026-12-18 补充。

手算期望以直接字面量写入测试：builder 输入 `16777217.0`、`0.1` 后直接节点读取分别为 `16777216.0`、`0.100000001490116119384765625`；真实 Lua 模块返回 `16777217`、`0.1`、`-16777219` 后分别为 `16777216.0`、`0.100000001490116119384765625`、`-16777220.0`，Lua 栈为空。`0.1f = 13421773 × 2^-27`，整数按 f32 ties-to-even 舍入，f64 加宽不发生第二次舍入；这些期望不是由生产转换计算得到。

TDD 先在旧实现实际得到 **9 passed / 2 failed**，再于普通树取得 table **11/11**、value **34/34**、module **28/28**。本步重建 Snowflake+ASan+UBSan 三个目标，并以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 分别执行，结果同为 **11/11、34/34、28/28**，无 sanitizer/leak 诊断。

本项只替换“表 number 保留额外 double 精度”的旧合同。任意 full userdata 的有界表引用表示见文末后续补充，scalar `BreakLuaValue` 仍拒绝它；除 thread 专用的成功提前终止外，其它遍历转换失败仍使 Break 整体失败并保留旧输出。scalar/path 调用、生产资产和 Snowflake 未改；动态 Cry 对照、原生 Windows/macOS、完整 CTest、最终合同和远端交付留待后续验收。


## 补充（2026-12-17）：Lua thread 只结束当前表遍历

参考 `CScriptSystem::ToAny` 对 `LUA_TTHREAD` 返回 false，所以 scalar 转换仍拒绝 thread；但 `CScriptTable::MoveNext`（`ScriptTable.cpp:427-470`）在 `PopAny` 失败时调用 `EndIteration`，保留已经取得的项并结束当前表。Break 现在只对返回表值中的 thread 对齐这个遍历边界，不把任意转换失败都改成成功。`break_lua_table_take_children` 的专用分支执行 `lua_pop(L, 2)` 后返回 `BREAK_LUA_OK`，删除 thread value 和它的当前迭代 key，不为 thread 建立节点。scratch 中已有的有效前缀随成功调用提交并替换旧输出，同表后续 siblings 不访问；nested table 只结束 child，父表恢复自己的迭代并继续，公开调用结束时 Lua 栈为空。scalar `BreakLuaValue` 的 thread 转换仍为 `FAILED`，没有新增 coroutine 构造或公开 API，thread 仅由测试环境注入。

直接证据使用 `thread_prefix = {[1]=1, [2]=thread_userdata, [3]=3, [4]=4}`。当前 vendored Lua 的 raw `lua_next` 顺序为 key **3、1、2（thread）、4**；raw witness 直接确认 key **4** 在 thread 之后被访问。转换结果为三个节点（root 加两个 children），实际顺序是 **3=3，然后 1=1**；thread 和 post-thread **4=4** 都不在输出中。`thread_nested` 保留 `first=7`、child 内同样的 **3=3，然后 1=1** 前缀以及 parent 后续的 `last=8`，总计六个节点（含 root），证明 nested-parent continuation。

两处栈相关修正均有明确记录：生产分支由 `lua_pop(L, 1)` 改为 `lua_pop(L, 2)`，同时移除 value 与当前 key，避免 nested parent 因残留 key 在下一次 `lua_next` 报 `invalid key to 'next'`；raw `lua_next` witness 在 `lua_pcall` 失败和正常结束两个出口都执行 `lua_settop(L, base)`，恢复到进入时高度。`thread_prefix`、raw witness 和 `thread_nested` 之后都断言 `lua_gettop(L) == 0`，stale host-handle 与已释放 userdata-ref 参数的失败路径也保持空栈。

`table_call_preserves_full_userdata_and_stops_at_threads` 覆盖 arbitrary full userdata 的引用身份往返、显式 unref、double-unref `INVALID`、已释放参数在 Lua 前拒绝，以及旧输出和空栈保持。无效 key 类型、失效 host handle、其它不支持的值、字符串/节点/深度超限、分配失败、指令预算跳闸和 Lua 调用错误继续使用各自既有错误码及旧输出/引用回滚。成功前缀中已固定的 function/userdata 引用仍归调用方所有，不执行 failure-only 回滚；真正的失败路径仍恢复旧输出并释放本次固定的引用。

本步重建 Snowflake+ASan+UBSan 的 table/value/module 三目标，并以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 分别执行，结果为 table **11/11**、value **34/34**、module **28/28**，无 sanitizer/leak 诊断。本步只完成 focused sanitizer 与文档同步；本切片的完整 CTest、最终合同、后续独立验收和远端交付尚未执行，长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：Lua 分数 number 表键的有界转换

参考 `CScriptTable::MoveNext`（`ScriptTable.cpp:451-455`）对每个 `LUA_TNUMBER` key 执行 `iter.nKey = (int)lua_tonumber(L, -1)`。Break 保留既有 integer-subtype 分支：`lua_isinteger(L, -2)` 为真时仍使用 `(i64)lua_tointeger(L, -2)`，包括保留超出 C `int` 范围的 i64 值。其它 number key 读取 `lua_tonumber`，要求值 finite 且位于闭区间 `[-2147483648.0, 2147483647.0]`，再以 `(i64)(i32)number` 截断为 i32 并加宽到既有 i64 key；C 转换向零截断，所以 **`1.5 -> 1`**、**`-1.5 -> -1`**。`key_is_integer` 表示转换后的整数 key，host builder 的 i64 输入不变。

NaN、正负 Inf 和超出上述 C `int` 范围的值在浮点转整数之前返回 `BREAK_LUA_FAILED`，经既有 scratch 路径保持旧输出不变并恢复空 Lua 栈。该范围是避免未定义转换的安全边界，不声称参考对这些输入有定义行为。非 number key 类型、字符串 key、函数/lightuserdata 值、thread 专用遍历和 full-userdata 引用的既有处理均不因本项扩大；scalar `BreakLuaValue` 仍拒绝 arbitrary full userdata。

`table_call_converts_fractional_number_keys` 通过真实模块返回 `{[1.5]=1, [-1.5]=2}`，要求 root 加两个 children，并用 `integer_child` 按 key 搜索全部 siblings，分别核对 key `1`/`-1` 和值 `1.0`/`2.0`，因此断言不依赖 sibling 顺序，调用后栈为空。重新安装旧输出 marker 后，`[1/0]` 与 `[1e20]` 均验证 `BREAK_LUA_FAILED`、marker 原子保留和空栈；后续补充的 `[-1/0]` 与 `[-1e20]` 也直接验证 `BREAK_LUA_FAILED`、marker 原子保留和空栈；NaN 由同一前置 guard 覆盖。

Task 1 先在旧实现取得 **11 passed / 1 failed**，随后普通树 table **12/12**、value **34/34**、module **28/28**，独立复审无遗留发现。本步按 brief 重建 Snowflake+ASan+UBSan 三目标，并以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 分别执行，结果同为 **12/12、34/34、28/28**，无 sanitizer/leak 诊断。本步只完成 focused sanitizer 与文档同步；完整 CTest、最终合同、后续独立验收和远端交付尚未执行，长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：任意 full userdata 的表引用与回滚

`BreakLuaTableValueType` 在 `BREAK_LUA_TABLE_LIGHTUSERDATA` 后追加 `BREAK_LUA_TABLE_USERDATA`，对应 `u32 userdata_ref`。有界表遇到非 host 的 arbitrary full userdata 时，以 `luaL_ref` 将**原对象**固定到 Lua registry；返回值保留对象身份和既有 metatable，并在引用释放前阻止 GC 回收。每个返回 occurrence 都取得独立引用，即使两个字段引用同一对象也得到两个调用方所有的槽位；参数节点再经 `lua_rawgeti` 恢复原对象。没有导出裸 `void *`，runtime 销毁时的 `lua_close` 统一清理仍未释放的 registry 引用。

`BREAK_LUA_MAX_USERDATA_REFS` 为 **16**，与 16 个 function-ref 槽及 64 个 generation-checked host-handle 槽完全分离。带 host metatable 且 registry 身份有效的 full userdata 仍转换为 `BREAK_LUA_TABLE_HOST_HANDLE`，不占用 userdata-ref 槽；host 身份校验失败则传播原错误（stale handle 为 `STALE`），不会降级成 arbitrary userdata 绕过 stale 检查。

调用方以 `break_lua_runtime_unref_userdata` 释放引用：NULL runtime 为 `INVALID`，非 owner 为 `REJECTED`，越界、空闲槽和 double-unref 均为有界 `INVALID`。成功的 unref 使槽可复用，所以调用方释放后必须丢弃旧数值句柄。参数中的 USERDATA 节点必须指向当前占用的槽；越界或已释放槽在 Lua 运行前返回 `INVALID`，旧输出保持不变且栈为空。有效参数则恢复原始 full userdata，可由 Lua 按身份比较。

第 17 个同时存活的 userdata 引用返回 `OVERLOAD`；`luaL_ref` 分配失败返回 `OOM`。任何失败调用都恢复旧输出、释放本次调用新固定的全部 function/userdata 引用并恢复空栈，旧输出已持有的引用不被调用自动释放。成功调用（包括 thread 导致的当前表成功前缀）提交后，本次固定的每个引用都转由调用方持有，成功前缀不会触发 failure-only 回滚；替换旧输出也不会隐式释放旧输出所持有的引用。

`break_lua_test_userdata_ref_count` 只在 `BREAK_LUA_TESTING` 下编译，used-slot 计数用于直接证明容量和逐预算 OOM 回滚；production `libbreak_lua.a` 的 nm 检查无此符号，`libbreak_lua_test.a` 保留该测试符号。scalar `BreakLuaValue` 仍不可表示 arbitrary full userdata 并返回 `FAILED`，只有有界表 API 提供上述引用语义；测试对象由 test-only 环境注入，没有新增脚本构造器、metatable 创建或公开 `lua_State`。

直接证据为 `table_call_preserves_full_userdata_and_stops_at_threads` 与 `table_full_userdata_ref_capacity_and_oom_roll_back`。普通及 Snowflake+ASan+UBSan 的 table **13/13**、value **34/34**、module **28/28** 均通过，启用 leak detection 和 UBSan halt，无 sanitizer/leak 诊断。这里交付的是有界表所需的身份、生命周期、round-trip 与回滚，不表示全部 `IScriptTable` 方法或脚本构造器已交付；本步未执行完整 CTest、最终合同或远端交付，长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：标量绑定保留 lightuserdata

参考 `CScriptSystem::ToAny` 把 lightuserdata 转成 `ANY_THANDLE` 并原样保存 `lua_topointer`，`PushAny` 用 `lua_pushlightuserdata` 发回该指针（`ScriptSystem.cpp:1508-1510,1557-1560,1610-1615`）。标量 `BreakLuaValueType` 在 `BREAK_LUA_VALUE_HOST_HANDLE` 后追加 `BREAK_LUA_VALUE_LIGHTUSERDATA`，旧 enum 数值不变；`BreakLuaValue.as` 增加非 owning 的 `void *light_userdata`，与既有表类型是分别追加的表示。

宿主直接以新 type 和 `as.light_userdata` 构造标量值。`break_lua_push_value` 调用 `lua_pushlightuserdata`，`break_lua_take_value` 在 `LUA_TUSERDATA` 分支前调用 `lua_touserdata` 并标记新 type，保证 host-built scalar → push → Lua → extraction 的精确指针身份。有界表 builder 的字段复制、`break_lua_table_push_node` 和 `break_lua_table_take_children` 继续构成独立的表对称路径；两条路径的 lightuserdata 字段转换本身均不分配、不经过 registry，也不转换为 generation-checked `BreakLuaHostHandle`。表中的 function 与 arbitrary full userdata 仍按各自独立引用管理。

该值只做不透明身份传递，绑定不解引用、不校验、不持有、不释放 pointee。受信宿主经标量调用或有界表显式注入非敏感值，是“宿主地址不进入 Lua”的明确例外：脚本可以比较身份，也可通过 `tostring` 看到地址。宿主不得注入地址敏感值或特权 World/RHI/physics/network/OS 句柄，并须负责 pointee 在 Lua 保留期间及后续宿主使用期间的生命周期。没有新增脚本侧指针构造、解引用、metatable 或公开 `lua_State`，预算 sentinel 仍不可观察。

scalar arbitrary full userdata 与 thread 的拒绝保持不变，均不能由 `BreakLuaValue` 表示并仍按原路径失败；host-handle full userdata 的 registry 校验不变。scalar lightuserdata 支持不改变有界表对 arbitrary full userdata 的独立 registry 引用，也不改变返回表 thread 只结束当前表、nested parent 继续的专用遍历规则。表支持不能据此推断标量接受这些类型，标量支持也不扩大表遍历边界。

`call_round_trips_light_userdata` 先编译 RED，再通过真实标量 `echo` 验证非 NULL token 的返回类型、精确指针一致和空栈。普通树 value/table/module 为 **35/35、13/13、28/28**。本步按 brief 重建 Snowflake+ASan+UBSan 三目标，在 `ASAN_OPTIONS=detect_leaks=1` 与 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 下分别运行，结果同为 **35/35、13/13、28/28**，无 sanitizer/leak 诊断。本步只完成 focused sanitizer 与文档同步；完整 CTest、最终合同、后续独立验收和远端交付尚未执行，长期 CryENGINE parity 继续 active。


## 补充（2026-12-17）：标量 full userdata 的当前合同

前文 dated sections 的 scalar 拒绝描述是其切片时点的历史；当前 `BreakLuaValueType` 已在 LIGHTUSERDATA 后追加 `BREAK_LUA_VALUE_USERDATA`，`BreakLuaValue.as` 已增加 `u32 userdata_ref`。参考 `CScriptSystem::ToAny` 的 attached-object 与 `CScriptTable::Attach` 的 `lua_ref` 只提供 source-derived 行为对照；Break 以 `luaL_ref` 固定原对象、保留 metatable 和 Lua 生命周期，不导出 payload 地址。每个成功 occurrence 独立占用一个调用方所有引用，参数经 `lua_rawgeti` 恢复原对象，可用 Lua 身份比较验证。

host metatable 检查保持优先：有效 host handle 仍为 `BREAK_LUA_VALUE_HOST_HANDLE`，不占 userdata-ref；匹配 host metatable 但 stale/invalid 时返回原错误（stale 为 `STALE`），不走 arbitrary fallback。只有缺失或非 host metatable 的 full userdata 才固定为 `BREAK_LUA_VALUE_USERDATA`。scalar/table 共享 **16** 个 userdata-ref 槽，与 function-ref/host-handle 容量独立；第 17 个并存引用 `OVERLOAD`，pin 分配失败 `OOM`。`break_lua_runtime_unref_userdata` 对 NULL runtime、非 owner、越界/空闲/double-unref 分别维持 `INVALID`/`REJECTED`/`INVALID`；槽可复用，已释放数值句柄必须废弃，失效参数在 Lua 入口前 `INVALID`。

`break_lua_runtime_call` 和 `break_lua_runtime_call_ref` 共享事务与完成 helper。成功引用由调用方显式释放；失败时清零 userdata-tagged 输出并回滚本次全部新引用，包含 OOM longjmp，且不改变既有非 userdata 部分转换结果。准入前输出仍保持 untouched，准入后 NIL-prefill 与栈恢复不变。table 失败恢复旧输出树并回滚新引用；thread 成功前缀提交后，其 function/userdata 引用归调用方，不做 failure-only 回滚。

编辑器只处理成功 call_ref 的 print/single 缓冲：结果分类仍只输出有界 `error: console: result not representable`，随后释放并清零其中的 USERDATA 值，再清函数引用。失败调用不进入编辑器清理，由 scalar rollback 负责；这一 success-only 位置同时避免预准入失败时读取未初始化缓冲。

直接证据为 Task 1 编译 RED、行为 **35/2**，最终 value **37/37**、table **13/13**、module **28/28**、handle **4/4** 和 focused CTest **4/4**；有效持久-state fixture 的 editor diagnostic mutation 为 **39/40** 并有 scalar conversion backtrace，success-only 修复后普通及 sanitizer editor 均 **40/40**。Snowflake+ASan+UBSan 顺序合计 **122/122**，无 sanitizer/leak 诊断；production archive 无 used-ref test hook，test archive 导出它。`agent-886` 批准 Task 1，`agent-889` 批准 Task 2 fix round。详细命令、fresh-VM OOM fixture 修正和持久-state fixture 修正见实施计划及 `.superpowers/sdd/2026-12-17-lua-scalar-full-userdata/task-{1,2}-report.md`。

本节直接证据为 Task 1/2 阶段的 **source-derived + unit/focused/sanitizer**；当时尚未执行完整 CTest 或 whole-slice 独立评审。当前复审、补充测试和首次完整验证见下节。完整 `ScriptAnyValue`/`IScriptTable`、动态 Cry、原生 Windows/macOS、真实 GPU 与 CI 仍不在本项验收内。


## 补充（2026-12-17）：当前复审证据与完整本机门禁

`agent-892` 的 whole-slice 评审为 **Ready to merge: Yes**、无 Critical/Important，四项 Minor 由 `255159bee29b1f118aebf6cb9831803ec1c642f2` 修复；`agent-894` scoped 复审将四项全部判为 **ADDRESSED**，无新破坏或范围外观测。`agent-891` 的审计 trail Minor 已由 ledger 和 `final-review-fix-report.md` 中精确的搜索路径、regex 与 triage 关闭。

`table_and_scalar_full_userdata_share_capacity_and_rollback` 直接覆盖一个 table ref + 14 个 scalar ref 后，pair 第二 pin 成为合并第 17 个引用：`OVERLOAD`、两个 NIL 输出、原 15 个引用保留、空栈，显式释放后归零；容量 mutation **12/2**，恢复后 table **14/14**。metatable 以 `lua_rawequal` 做身份比较，替换 metatable mutation 为 value **37/1**，恢复后 **38/38**。`call_stale_host_handle_return_is_stale_not_arbitrary_userdata` 要求 stale host 返回 `STALE`、NIL、零 arbitrary ref 和空栈，错误 fallback mutation **37/1**，恢复后 **38/38**。

core_app 非 number shake 拒绝现在只释放成功转换的 USERDATA 结果，failed scalar call 仍走事务 rollback。真实 `core_app_run` 回归从修复前 **148/1** 的 ref 泄漏变为修复后 **149/149**、零 used refs 和空栈。窄 core_app Lua hooks 仅存在于 `core_app_runtime_test`；production `core_app_runtime`/`break_lua` 无测试符号，test libraries 保留符号，未增加 CTest 注册。

当前普通和 Snowflake+ASan+UBSan 各 **273/273**：value **38/38**、table **14/14**、module **28/28**、handle **4/4**、editor **40/40**、core_app_runtime **149/149**；focused CTest **6/6（0.69 秒）**，无 sanitizer/leak 诊断。上节 **37/13/122** 是 Task 1/2 历史。

Controller 在 clean committed HEAD `255159bee29b1f118aebf6cb9831803ec1c642f2` 完整构建并运行完整 CTest，实测 **684 = 680 PASS + 4 configuration SKIP + 0 FAIL（233.88 秒）**；skip 为 D3D12 dependency gate 和三个 core_app NM 能力合同。仓库合同 **3/3（48.61 秒）**，`git diff --check` 与 `git status --short` 干净。这完成首次完整验证，但不构成 documentation HEAD 的最终复验或远端交付，二者仍待执行。既有 vendored-Lua `tmpnam` 警告保持非阻断。

证据仍为 **source-derived + unit/focused/sanitizer + HEAD 255159be 本机完整门禁**，不声称完整 CryENGINE parity、全部 `ScriptAnyValue`/`IScriptTable`、动态 Cry、原生 Windows/macOS、真实 GPU 或 CI。


## 补充（2026-12-18）：scalar/path/debug NUMBER 的 canonical f32 当前合同

前文表 NUMBER 节中“scalar/path 仍走原有 f64 路径”只保留为该日期历史。当前五个生产边界是：`break_lua_push_value` 压入 `(lua_Number)(f32)value->as.n`；`break_lua_take_value` 保存 `(f64)(f32)lua_tonumber(L, idx)`；`break_lua_set_number_impl` 压入 `(lua_Number)(f32)ctx->value`，同时服务模块全局与既有表字段；`break_lua_get_path_value_impl` 保存 `(double)(f32)lua_tonumber(L, -1)`；`break_lua_debug_local_value` 保存 `(f64)(f32)lua_tonumber(L, index)`。前两处覆盖 named/pinned scalar 参数与结果，path 的中间 raw table 遍历不变，debug 只改变 host-reported numeric local 的表示。

公开 `BreakLuaValue.as.n` 与 `BreakLuaDebugValue.as.n` 仍为 `f64`，`BreakLuaPathValue.number` 和 setter 参数仍为 `double`；字段保存 canonical f32 的精确加宽值，公开布局、enum、签名、debug 类型/容量/callback-only 检查和局部变量 Lua 值均不变。既有表 NUMBER 存储、引用/函数所有权、预算、pcall、栈恢复和失败分类不变。

精确手算字面量仍是 `16777217.0 -> 16777216.0`、`0.1 -> 0.100000001490116119384765625`、`-16777219.0 -> -16777220.0`，其中 `0.1f = 13421773 × 2^-27`，整数按 ties-to-even；期望独立书写，未调用生产转换生成。

实际提交与 RED/GREEN：Task 1 `0da34ef10b045a517785af662fd640285fc4bda4` 为 **38/1 RED → value 39/39、table 14/14 GREEN**。Task 2 `cee81909759cbca9a440766c2c8281c785cbb47f` 为 **28/1 RED → module 29/29、value 39/39 GREEN**；raw VM setter witness 首先失败，避免 Task 1 scalar readback 掩盖 setter 缺陷。fix round `c77de1ea45bebeb919b709183e1ade12b8e22a7e` 加入不经过 setter 的 chunk raw `literal_fraction = 0.1` path，path-only mutation **28/1**、恢复后 **29/29、39/39**。raw VM probe 实现保持 raw。

Task 3 `6bace1e1596cb4be04309041f8cbfce2a3f2ad9f` 的最初 paused `inner(value)` + host input `0.1` fixture 在旧实现上意外 **10/10**：Task 1 scalar push 已先规范化 host 参数，所以该 fixture 无法区分旧 debug extraction 与新 cast，不能作为有效 RED。当前真实 fixture 是 chunk-defined `raw_number`，无 host 参数，在 `local value = 0.1` 已执行的下一行 `return value` 断点，通过 `break_lua_debug_locals` 检查真实 `value` local；local 与 scalar returned NUMBER 均要求 `0.100000001490116119384765625`，call stack 至少一帧且完成后 Lua 栈为空。修正后取得 **9/1 RED**，再取得 value **39/39**、table **14/14**、module **29/29**、debug **10/10**、handle **4/4**、editor **40/40**、core_app_runtime **149/149** 和 focused CTest **7/7**。

Task 4 Stage A 使用 Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 的 `build-aoi-asan`（实际 C flags 含 `-fsanitize=address,undefined`）重建七目标，以 `ASAN_OPTIONS=detect_leaks=1` 和 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 顺序运行，七组分别为 **39/39、14/14、29/29、10/10、4/4、40/40、149/149**，合计 **285/285**，无 sanitizer/leak 诊断。production `libbreak_lua.a` 的 `nm -A -g --defined-only` 检查无 `break_lua_test_lua_state` 与 `break_lua_test_userdata_ref_count`，test archive 正对照导出二者。预存 vendored-Lua `tmpnam` linker warning 未修改。

frame `dt`/`delta_seconds` 仍逐字传递，raw VM probes、ECS/config、其它 numeric protocols、table keys/vector/raw diagnostics、core_app 资产/场景/物理值、网络和 Snowflake 均保持原合同。

Whole-slice review（2026-12-20）返回 **With fixes**，无 Critical。Important：named/pinned `echo` 的结果由返回端 take 规范化，单独移除 scalar push cast 时原测试仍绿。修复在既有 scalar 测试中加入 chunk `capture(value)`，用未改动的 raw VM probe 直接观察 Lua 实际收到的 named 与 pinned 参数；仅移除 push cast 为 **38/1**，逐字节恢复后 value **39/39**、table **14/14**，Snowflake+ASan+UBSan value **39/39** 且无诊断。Minor：两处新引用目录更正为 `CryCommon/IScriptSystem.h`。fix wave 不含生产改动；全新独立 reviewer `agent-926` 的 scoped rereview 判定两项均 **ADDRESSED**、无新破坏。Step 4 full gate 已在 code HEAD `1a04f1af` 通过（684 项 0 失败、4 项按配置跳过，随后三项合同 3/3），随后在最终 documentation HEAD 复验并交付：最终 documentation HEAD `2b47fb9a34b154fcc4e65c68f399f4f328ca9534` 上复跑同一组命令：build、ctest、contracts 退出码均为 0，未过滤 CTest **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（459.35 秒）**，四个 skip 不变，三项合同 **3/3 PASS（46.57 秒）**，门禁后 HEAD 未变。`git fetch origin` 后领先 `origin/master` 10 个提交、落后 0 个；`git push origin master` 退出码 0（`2676320c..2b47fb9a`）；再次 fetch 后工作区干净，本地与 `origin/master` 均为 `2b47fb9a34b154fcc4e65c68f399f4f328ca9534`，左右计数 **0 0**。 动态 Cry、原生 Windows/macOS 与完整 CryENGINE parity 不由本证据宣称。

补充（2026-12-24）：编辑器控制台 `ecs.set` 的 NUMBER 分支在写文档前同时检查 double 有限性和 f32 舍入边界，`abs(value) >= FLT_MAX + 0x1p103` 直接拒绝，避免 `1e300` 先通过 double 检查再转成 inf。`break_editor_doc_set_field_f32` 底层允许逐位保存 NaN 的合同未改。`test_editor_lua` **41/41**，覆盖 ±1e300 不隐式添加组件、不覆盖旧值，以及正负最大有限边界仍写为 ±FLT_MAX。
