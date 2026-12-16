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
- 不支持的 key/value 类型返回 `FAILED`；超长字符串、节点或深度超限返回 `OVERLOAD`。
- 输出先写入创建时预分配的 scratch 节点区，完整成功后一次提交；失败保持原输出表不变。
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

因此“遇到不支持的类型就失败”本身与参考一致（coroutine/thread 在参考里同样转换失败）。差异在支持的范围：
- 参考接受 function 值（成为可调用引用）。Break 已对齐（见下节）：表中的 function 值成为函数引用句柄。
- 参考把非 host 的 userdata 当表；Break 只接受自己的 host 句柄 userdata，其它 userdata 返回 `FAILED`。
- 参考 number 存为 float；Break 表 NUMBER 现也在两个存储入口转换为 canonical f32，再精确加宽到既有 f64 字段，大于 2^24 的整数和分数不再保留额外 double 精度（见文末 2026-12-17 补充）。
- 参考遍历中途取值失败只是提前结束遍历（已取得的项保留）；Break 整个调用失败且输出表保持调用前内容。
其余几项是已核实的行为差异，尚未对齐。

### 后续：表中的 function 值

对应参考 `ToAny` 对 `LUA_TFUNCTION` 的 `lua_ref`。`BreakLuaTableValueType` 新增 `BREAK_LUA_TABLE_FUNCTION`，值是函数引用句柄（与 `break_lua_runtime_ref_function` 共用 16 个槽位）：

- 返回表里的每个 function 值都固定到一个新句柄，调用方持有，用 `break_lua_runtime_call_ref` 调用、`break_lua_runtime_unref_function` 释放；同一个函数出现两次得到两个句柄。
- 参数表里的 FUNCTION 节点必须是已固定的句柄，否则在 Lua 运行前返回 `INVALID`；有效句柄以原函数压入 Lua。
- 调用失败时保留旧输出，并释放本次已固定的全部句柄：槽位用尽返回 `OVERLOAD`，后续字符串超长、分配失败（包括 `luaL_ref` 内部的分配错误展开整个 op）都不泄漏槽位。旧输出持有的句柄不由新调用释放。

与参考的差异：参考的引用由脚本表对象的生命周期管理，Break 的句柄要调用方显式释放，且同时最多 16 个。证据为 **unit**：`table_call_pins_function_values_as_callable_refs` 与 `table_call_function_pins_roll_back_on_failure`（逐次分配失败注入到成功为止）先编译失败 RED，`test_break_lua_table` 7/7；三项变异（失败不释放句柄、失败不恢复旧输出、参数不检查已释放句柄）RED 后恢复。

## 补充（2026-12-16）：嵌套模块值只读查询

`break_lua_runtime_get_module_path_value(runtime, module, path, path_count, &out)` 在 live 模块环境中做 1–16 段 raw-field 查询，每段必须非空且小于 `BREAK_LUA_MAX_MODULE_NAME_BYTES`（含结尾 NUL）。例如 `{"Shake", "Properties", "Radius"}` 读取参考 Shake 属性，`{"Shake", "Properties"}` 检查表本身是否存在。接口不向应用暴露 `lua_State`，也不增加包装脚本函数。

`BreakLuaPathValue.type` 区分：缺失或 nil 的 `BREAK_LUA_PATH_NIL`、返回原始 double 的 `BREAK_LUA_PATH_NUMBER`、`BREAK_LUA_PATH_TABLE`、其它类型的 `BREAK_LUA_PATH_OTHER`；非 NUMBER 时 number 为 0。中间非表、空路径、超过 16 段、空或超长组件均为 `INVALID`，未知模块为 `STALE`。owner 检查先于模块和路径查询，非 owner 即使传 NULL 输出也为 `REJECTED`。有输出对象时失败统一恢复 NIL/0。raw 查询不走 metatable 白名单，不调用 Lua 回调；所有访问复用受保护 op dispatch，正常、错误和 OOM 都恢复栈。

TDD：先因类型和函数不存在而编译 RED，随后正常与 ASan+UBSan 下 `test_break_lua_module` 均为 28/28。覆盖嵌套数值、表/nil/其它类型、raw 与脚本白名单的差异、非法路径、未知模块、非 owner（含 NULL 输出）、OOM 和栈平衡。真实嵌套表链验证 16 段成功、17 段拒绝，组件长度验证 127 字节成功、128 字节拒绝；旧的 NULL 组件数组在复审中被确认不能保护上限，已替换。raw 改 metatable 查询、删除中间表检查、删除 owner 检查、错误 nil 映射四项变异均判红并恢复；删除路径上限及误写 `>=16` 两种变异也均判红并恢复。非 owner 且 NULL 输出的顺序问题先 RED 后修复。ASan 启用 leak 检测。首轮全量只有设计文档命名合同失败，修正引用后通过；之后两次全量分别出现 `test_core_app_network_remote_world` 与 `test_core_app_network_remote_projectile_production_lethal` 单项失败，两个用例单独重跑均通过，未修改网络模块。最终完整 CTest 为 679 项 0 失败、4 项按配置跳过。独立复审最终无遗留 Critical/Important/Minor 项。本切片没有修改 core_app 资产、场景、runtime 或 checkpoint，正式 Shake 场景实体仍未交付。


## 补充（2026-12-17）：表绑定保留 lightuserdata

`BreakLuaTableValueType` 在既有 FUNCTION 后追加 `BREAK_LUA_TABLE_LIGHTUSERDATA`，`BreakLuaTableValue.as` 增加非 owning 的 `void *light_userdata`。`break_lua_table_push_node` 使用 `lua_pushlightuserdata`，`break_lua_table_take_children` 使用 `lua_touserdata`，builder 与 `break_lua_table_node` 原样复制该指针，与参考 `CScriptSystem::ToAny` 将 lightuserdata 转成 `ANY_THANDLE` 并保存 `lua_topointer` 一致。

该值不是 `BreakLuaHostHandle`：后者继续负责 generation-checked Actor 身份。lightuserdata 只做不透明身份传递，不解引用、不持有、不释放 pointee，也没有新增脚本侧指针构造或解引用 API。受信宿主经有界表显式注入是“宿主地址不进入 Lua”的明确例外：脚本可以比较该值，也可通过 `tostring` 看到 `%p` 地址。因此宿主不得传入地址敏感值，并须负责 pointee 在 Lua 保留期间及后续宿主使用期间的生命周期。预算 sentinel 仍不可被脚本观察。scalar `BreakLuaValue` 不变；任意 full userdata 仍按原 host-handle 校验失败，coroutine/thread 仍拒绝，与参考一致。

新增 `table_call_round_trips_light_userdata` 先因 enum/字段不存在而编译 RED，再经真实模块 `echo` 验证返回节点类型和精确指针一致；`inspect` 直接验证 Lua `type == "userdata"` 与 `tostring` 的地址可见性。`table_call_rejects_full_userdata_and_threads_atomically` 通过测试专用环境注入直接覆盖任意 full userdata 和 thread 的 `FAILED`、旧输出保留与空 Lua 栈。普通与 ASan+UBSan 的 table **9/9**、value **34/34**、module **28/28**，无 sanitizer/leak 报告。没有动态 Cry 对照或生产资产改动。


## 补充（2026-12-17）：表 NUMBER 与参考 float 表示对齐

`BreakLuaTableValue.as.n` 的公开类型和内部节点 union 的对应类型仍是 `f64`，但存储的 NUMBER 恒为 canonical f32 的精确 f64 加宽值。两个转换点分别是 builder 的 `break_lua_table_add_node`：`node->as.n = (f64)(f32)value->as.n`，以及 Lua 返回表提取的 `break_lua_table_take_children`：`value.as.n = (f64)(f32)lua_tonumber(L, -1)`；嵌套返回值复用同一提取路径。`break_lua_table_push_node` 继续压入已规范化值，公共字段类型、布局、签名和 enum 不变。scalar `BreakLuaValue`、`BreakLuaPathValue`、模块 path 查询和模块 number API 仍是各自原有 f64 路径，不套用表 NUMBER 转换。

手算期望以直接字面量写入测试：builder 输入 `16777217.0`、`0.1` 后直接节点读取分别为 `16777216.0`、`0.100000001490116119384765625`；真实 Lua 模块返回 `16777217`、`0.1`、`-16777219` 后分别为 `16777216.0`、`0.100000001490116119384765625`、`-16777220.0`，Lua 栈为空。`0.1f = 13421773 × 2^-27`，整数按 f32 ties-to-even 舍入，f64 加宽不发生第二次舍入；这些期望不是由生产转换计算得到。

TDD 先在旧实现实际得到 **9 passed / 2 failed**，再于普通树取得 table **11/11**、value **34/34**、module **28/28**。本步重建 Snowflake+ASan+UBSan 三个目标，并以 `ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 分别执行，结果同为 **11/11、34/34、28/28**，无 sanitizer/leak 诊断。

本项只替换“表 number 保留额外 double 精度”的旧合同。任意 full userdata 仍按 host-handle 校验失败，不参照参考行为当作脚本表；参考遍历取值失败会保留已取得项并提前结束，Break 仍整体失败且保留旧输出。scalar/path 调用、生产资产和 Snowflake 未改；动态 Cry 对照、原生 Windows/macOS、完整 CTest、最终合同和远端交付留待后续验收。
