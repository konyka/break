# System Extensions：CVar、XML 场景侧车与受控插件

状态：P11 已交付，2026-11-03。实现位于独立 `break_system` 静态库；它不会链入 `engine`、`engine_demo`、`dxx_break` 或 `editor`，并在 `ENGINE_BUILD_TESTS=OFF` 时继续构建。插件需要现有 `BREAK_ENABLE_CRYPTO` / `break_crypto`，不引入新依赖。

## 1. CVar

公开接口：`engine/src/system/break_cvar.h`。实现：`break_cvar.c`；直接测试：`test_break_cvar`。

### 注册与值

- 每个 registry 在 create 时确定 1..256 个槽，并一次分配主表、暂存表和配置缓冲；register/set/load 不分配或扩容。
- 类型为 bool、int64、finite double、UTF-8 string。int/double 各自有闭区间；越界返回 `BREAK_CVAR_OVERLOAD`，非有限 double 和非法 UTF-8/控制字符返回 `INVALID`。
- 名字为 1..63 字节 ASCII 标识符，首字符是字母或 `_`，后续还允许数字、`.`、`-`。字符串值最多 127 字节加 NUL；空串和中间空格合法，首尾空格在注册/set 时拒绝以保证 save/load 可逆。重复名字返回 `REJECTED`，容量满返回 `OVERLOAD`。
- `READONLY` 不允许运行时 set。配置中相同的 readonly 值是幂等 no-op，不同的值整份拒绝；save 不写 readonly 项。`CHEAT` 只有 set/load 的 `allow_cheat=true` 时才可修改。
- 实际值变化才同步调用一次回调。回调执行期间 registry 拒绝重入写；查询仍可使用。回调中的外部副作用不属于 registry 的回滚范围。
- 回调可以请求 destroy：此时只标记 `destroy_pending`，最外层 set/load 通知完成后才实际释放。该次 set/load 返回后调用方不得再使用 registry；load 会在释放前完成当前已提交值的剩余通知。
- get 返回的 string 指针归 registry 所有，只保证到下一次写或 destroy；set 接受指向当前值的偏移指针并以 `memmove` 处理重叠。registry 由创建线程独占，不是并发数据结构。

### 配置文法与事务

每行是 `name=value`。名字和值两侧的 ASCII 空白被 trim；空行和第一个非空白字符为 `#` 的行被忽略。（这是 `break_cvar_load`/`save` 的值文件格式；控制台 `exec` 执行的是命令脚本，语法见第 5 节。）字符串没有引号或反斜杠转义，也不能包含控制字符或首尾空格；其余文本原样保存。bool 只接受 `true` / `false`，int 是完整十进制，double 必须有限且完整消费。

未知名字、重复名字、非法值、NUL、超过 64 KiB 的文件或超过 255 字节的行都会失败。load 先读入创建时分配的缓冲，在暂存表应用并验证所有行，成功后才交换主/暂存表并按注册顺序通知变化；失败不改变值或触发回调。

save 使用现有 `PlatformAtomicWriter`，int 用十进制、double 用 `%.17g`，失败返回 `FAILED`。`engine` 仍是 `platform_fs.c` 的唯一生产 owner；使用 CVar 文件 API 的独立消费者须按现有静态库约定提供 `platform_fs.c`，不能同时重复定义该 PAL。测试目标内联编译它。

## 2. XML 与场景侧车

公开接口：`engine/src/system/break_xml.h`。实现：`break_xml.c`；直接测试：`test_break_xml`。

### 有界 XML 子集

create 接收 `max_input_bytes`、`max_nodes`、`max_attributes`、`max_depth`、`max_text_bytes`，为主/暂存存储一次分配。根深度为 1。每轴都有调用方上限及硬上限：输入 1 MiB、节点 32768、属性 8192（2026-12-13 起，原为 1024、2048）、深度 64、字符 arena 1 MiB。任何超限返回 `OVERLOAD`，不截断。

- 支持单根 element、单/双引号属性、文本节点、注释和 `<?...?>`。mixed content 以有序 element/text 子节点保留。
- 解码 `amp`、`lt`、`gt`、`quot`、`apos` 五个预定义实体和数值字符引用 `&#N;`/`&#xH;`（2026-12-13 起，见文末补充）。DTD、`<!ENTITY`、自定义实体、CDATA 和其它声明均拒绝；没有实体展开器。
- 整个输入先做严格 UTF-8 校验，再按 XML 1.0 字符闭包检查解码后的码点：只接受 TAB/LF/CR、U+0020..U+D7FF、U+E000..U+FFFD、U+10000..U+10FFFF。overlong、surrogate、超出 Unicode、截断序列、NUL、C0 非法字符以及 U+FFFE/U+FFFF 均拒绝。
- 拒绝重复属性、多根、根外非空白、未闭合/错配标签、非法名字和畸形注释。解析使用当前 element 的父索引，不递归、不分配临时栈。
- 解析写入暂存树，只有完整成功才交换；失败保留旧文档。serialize 以父索引迭代遍历树，不递归；对五个特殊字符重新转义，容量不足时 `out_size=0`，失败后的输出缓冲内容不可作为文档使用。
- 注释和处理指令不进入树，序列化不会重建它们；原标签格式、引号风格与空白也不做词法级无损保留。这是受限结构化 XML，不是通用无损 XML 编辑器。

### `break-scene` v1

XML 的场景用途仅是如下侧车，不替代 BSCN 的 World、组件、资源、网格、材质或动画数据：

```xml
<break-scene version="1"><entity index="1" generation="7" class="Player"/><entity index="8" generation="2" class="Enemy.Grunt"/></break-scene>
```

root 只有 `version="1"`；entity 只有非零 decimal `index`、非零 decimal `generation` 和 `class`。class 是 1..63 字节 `[A-Za-z_][A-Za-z0-9_.-]*`。未知元素/属性、entity 非空白内容、整数溢出和重复 `(index,generation)` 整份拒绝。reader 完整验证后才写输出；容量不足返回 `OVERLOAD` 和总条数且不修改行。writer 先验证所有行，最多写 682 个实体（root 与全局 2048 属性容量闭包），683 在修改输出前返回 `OVERLOAD`。输出是 canonical XML，可由通用 parser 和 sidecar reader 读回。BSCN/JSON 仍由既有 `scene_serial` 负责。

## 3. PAL 动态加载与插件

PAL：`engine/src/platform/platform_dynamic.{h,c}`。管理器：`engine/src/system/break_plugin.{h,c}`。真实共享库测试：`test_break_plugin`。

`platform_dynamic_open_verified` 把验证和原生加载收在同一 PAL 原语中，不提供先哈希再按路径打开的替代 API，文件上限 64 MiB。初始大小或累计读取超限返回 `PLATFORM_DYNAMIC_OPEN_OVERLOAD`，由 manager 映射为 `BREAK_PLUGIN_OVERLOAD`；普通打开/读取/写入/哈希失败仍为 `FAILED`，不匹配仍为 `REJECTED`。

- Linux：打开源对象后把字节流式复制到 memfd，同时用现有 `break_crypto` 计算 SHA-256；添加 WRITE/GROW/SHRINK/SEAL seals，digest 匹配后只从 `/proc/self/fd/<fd>` `dlopen`。验证 fd 由库句柄持有到卸载，避免 fd/path 复用把不同库误认为同一对象。
- Windows：源句柄只允许 `FILE_SHARE_READ`，不允许写或删除共享，并拒绝 reparse point；在同一受保护句柄上哈希，digest 匹配后用 `GetFinalPathNameByHandleA` 取得最终路径并在句柄仍打开时 `LoadLibraryA`。该共享模式同时阻止验证后修改、删除和 rename；没有退回不受保护路径的分支。
- 其它平台当前返回 `FAILED`，不执行不受验证对象约束的 loader。测试宏 `BREAK_SYSTEM_TEST_UNSUPPORTED` 在 Linux/Windows loader 实现和 dispatcher 都排除平台分支，因此 Windows 静态 loader 也不会进入编译产物，测试统一覆盖公共零输出句柄/零副作用路径。符号解析和卸载仍使用 PAL 的 `dlsym`/`GetProcAddress` 与 `dlclose`/`FreeLibrary`。

### 加载门与 ABI

每次 load 的参数 `(path, build_id, expected_sha256)` 是一项 allowlist 记录。顺序固定为：

1. manager 验证参数、重复 path 和可用槽；PAL 对将实际加载的验证对象计算并比较 SHA-256。mismatch 在任何 loader 调用前返回，不会运行 constructor。
2. PAL 从上述不可替换对象完成原生加载；manager 再查找 `break_plugin_entry`，缺入口返回 `FAILED`。
3. descriptor 的 `struct_size` 必须精确等于当前 `BreakPluginDescriptor`，`abi_version == 1`；名字和 build id 都是 1..63 字节可打印 ASCII，build id 与 allowlist 精确匹配，插件名字不能与已加载项重复。
4. 最后调用可选 register。其 false 返回值表示插件已自行清理部分外部注册，manager 关闭库且不留下活动槽。constructor 和 register 的外部副作用不属于 manager 回滚保证。
5. 成功后才提交槽和 load-order，输出 `(index,generation)` 句柄。任何失败关闭已打开的库并清零输出句柄。

哈希 allowlist 是**完整性检查，不是签名或发布者认证**。验证对象机制消除“哈希后按原路径替换”的窗口，但不能抵抗能修改 allowlist 的本地攻击者；依赖库没有逐项哈希，合法共享库及其构造函数仍以进程全部权限执行原生代码。Linux memfd 的 `$ORIGIN` 和依赖搜索语义不等同原目录，需要宿主显式管理依赖。

### 注册、引用与卸载

- A 后 B 加载产生 register A、register B；单插件 unload 按调用者显式顺序，`unload_all` 严格按 load-order 逆序产生 unregister B、unregister A。
- acquire/release 使用 generation 句柄；引用计数溢出/下溢拒绝。卸载后旧句柄返回 `STALE`，槽复用递进到非零 generation；generation 到达 `UINT32_MAX` 后槽永久退休，不再分配，身份耗尽返回 `OVERLOAD`，不回绕复活旧句柄。
- 单个 unload 在引用非零时返回 `REJECTED` 且不调用 unregister、不关闭库。`unload_all` 在任何回调之前预检全部插件，只要一个被引用就整体拒绝。
- destroy 先执行同样的引用预检，再逆序卸载并释放 manager；存在引用时 manager 保持可用。
- 回调期间 manager 拒绝重入生命周期操作，防止注册顺序被重入改变。管理器只由创建线程使用。

## 4. 验证入口

- focused：`test_break_cvar`、`test_break_xml`、`test_break_plugin`、`test_break_plugin_unsupported`、`test_break_system_target_contract`。成功加载 fixture 只在 Linux/Windows 注册；`test_break_plugin_unsupported` 在所有主机运行，以测试宏强制走生产 fail-closed 分支，断言 `FAILED`、零输出 handle、零注册和零 constructor 副作用，不跳过安全断言。
- 相关既有回归：`test_platform_fs_write`、`test_scene_serial`、`test_break_integrity`。
- 六套真实 CMake `SHARED` fixture 分别覆盖正常 A/B、bad ABI、register failure、no entry 和 constructor 攻击体。替换竞态 fixture 在验证后、加载前替换输入路径，断言攻击 constructor 标记从未出现且加载的是原批准对象；64 MiB+1 sparse 文件验证超限状态。
- normal、ASan+UBSan、TSan 命令与最终通过数见 `.superpowers/sdd/system-extensions-report.md`。Linux 之外的 PAL 分支尚未在本机执行；Windows 结果不提前声称。

## 2026-11-16 追加：editor 插件加载

`break_system` 仍不直接链接进 `editor`。可选 CMake 选项 `BREAK_EDITOR_PLUGINS`（默认 OFF）会构建 `break_editor_plugin_loader`（`src/editor/editor_plugin_loader.c`，链接 `break_editor` 与 `break_system`），并只在该选项内链接进 editor，用于加载 `--plugin-manifest` 列出的插件。`test_break_system_target_contract` 检查选项默认 OFF，以及该链接只出现一次且位于选项块内。设计与验证见 `docs/superpowers/plans/2026-11-16-editor-plugin-loader.md`。

## 2026-11-16 追加：插件文本多语言

`BreakEditorPluginApi`（`api_version` 仍为 1，只在末尾追加字段）新增 `set_command_label`、`set_section_title` 和 `lang_tag`。前两个按语言标签登记命令标签和区块标题，遵守与 `add_command` 相同的加载窗口规则，并且只能修改本插件登记的条目；`lang_tag` 返回编辑器当前语言。插件在 `register` 中检查这些函数指针非空后再使用。设计与验证见 `docs/superpowers/plans/2026-11-16-editor-plugin-i18n.md`。

## 2026-11-16 追加：插件组件类型

`BreakEditorPluginApi` 末尾追加 `add_component`：插件在加载窗口内向宿主挂接的 doc 注册可编辑组件类型（`break_editor_doc_register_component`，id 66..119）。注册表复制名字、字段表和默认字节；加载失败时宿主用 `break_editor_doc_truncate_components` 撤回该窗口内注册的类型。检查器、撤销、BSCN 保存/加载、Lua 和远程协议按注册表工作，无需为插件类型增加代码。设计与验证见 `docs/superpowers/plans/2026-11-16-editor-plugin-components.md`。

## 2026-11-16 追加：插件面板

`BreakEditorPluginApi` 末尾追加 `add_panel` 与 `set_panel_title`。插件注册的面板显示在底部工具窗口第四个标签页「Plugins / 插件」：每个面板一个标题和一段只读文本（最多 1 KiB），页面可见时最多每 250 ms 重建一次，切换语言时标题随之切换；没有面板时显示提示。规则与检查器区块相同（加载窗口、owner、`release` 与加载失败时移除）。插件只能通过 API 表访问编辑器：`break_plugin` 用 `RTLD_NOW` 加载，直接调用编辑器函数会留下未定义符号导致加载失败。设计与验证见 `docs/superpowers/plans/2026-11-16-editor-plugin-panels.md`。

### 补充（2026-11-16）：插件卸载时移除组件类型

新增 `break_editor_doc_unregister_component(doc, id)`：从注册表任意位置移除一个非内置类型，其余类型保持顺序和默认字节；内置的 Transform、Light、未注册的 id、以及仍在存活实体上的类型都拒绝（返回 false，不做改动）。与 truncate 一样，World 保留该 id 的尺寸直到下次 reset，撤销历史可能把字节加回来，由按注册表工作的 API 忽略。插件宿主为每个经 `add_component` 注册的类型记录所属 owner，`break_editor_plugin_host_release(owner)` 卸载前移除该 owner 未被使用的类型，并计入返回值；仍被实体使用的类型保留，同一 owner 的下一次 release 会再试。`set_doc` 换成另一个 doc 时清空记录，release 不会动旧 doc 的类型。编辑器退出时 `break_editor_plugin_loader_destroy` 已经对每个插件调用 release。设计与验证见 `docs/superpowers/plans/2026-11-16-plugin-component-unload.md`。

### 插件面板按钮（2026-11-16）

每个插件面板最多 4 个按钮（`BREAK_EDITOR_PLUGIN_PANEL_BUTTONS_MAX`），按添加顺序显示在面板文本下方的一行里。插件通过 `BreakEditorPluginApi` 末尾新增的 `add_panel_button` 和 `set_panel_button_label` 添加按钮和翻译标签，规则与 `add_panel`、`set_panel_title` 相同：必须在加载窗口内，只能加在自己的面板上，面板移除时按钮一起移除。点击时用 shell 的 doc 调用回调 `bool fn(void *user, BreakEditorDoc *doc)`；返回 false 时控制台记录「plugin button '<面板>.<按钮>' failed」。之后 shell 刷新视图和插件页，回调对 doc 的修改立即可见。没有按钮的面板不加按钮行。设计与验证见 `docs/superpowers/plans/2026-11-16-plugin-panel-buttons.md`。

### 插件面板输入框（2026-11-16）

每个插件面板最多 2 个单行输入框（`BREAK_EDITOR_PLUGIN_PANEL_INPUTS_MAX`），显示在面板文本和按钮行之间。插件通过 `BreakEditorPluginApi` 末尾的 `add_panel_input` 和 `set_panel_input_hint` 添加输入框和翻译提示文字，规则与按钮相同。注册表为每个输入框保存草稿（最多 1023 字节，不允许控制字符），页面重建后草稿保留；编辑框限制 255 个码点，保证能放进草稿。输入时（"changed"）保存草稿；回车（"activate"）时保存并用 shell 的 doc 调用回调 `bool fn(void *user, BreakEditorDoc *doc, const char *text)`，返回 false 时控制台记录「plugin input '<面板>.<输入框>' failed」，然后刷新视图和插件页，并把焦点交回重建后的编辑框。插件页的定时刷新在焦点位于该页内时跳过，避免打断输入；显式刷新不受影响。设计与验证见 `docs/superpowers/plans/2026-11-16-plugin-panel-inputs.md`。

## 5. 控制台核心（break_console，2026-12-06）

设计：`docs/superpowers/specs/2026-12-06-system-console-design.md`；计划：`docs/superpowers/plans/2026-12-06-system-console.md`。对应 CrySystem 的控制台（`XConsole.cpp`、`XConsoleVariable.cpp`、`ConsoleBatchFile.cpp`、`SystemCFG.cpp`、`CmdLine.cpp`）。

### 目标与链接

- `break_console`（`src/system/break_cvar.c` + `src/system/break_console.c`）是顶层静态库，C11，不依赖 crypto、Lua、RHI、myui，`BREAK_ENABLE_CRYPTO=OFF` 时也生成。库本身不编入 `platform_fs.c`：链接 `engine` 的消费者由 `engine` 提供，独立测试内联编译它。
- 链接方：`core_app_runtime`（进而 `core_app`）与 `editor`。`break_system` 不再自带 `break_cvar.c`，改为 `PUBLIC` 链接 `break_console`，插件路径的符号不变。
- `engine`、`engine_demo`、`dxx_break` 不链接它：`test_break_console_target_contract` 检查源码结构，配置期另有递归遍历这三个目标 `LINK_LIBRARIES`/`INTERFACE_LINK_LIBRARIES` 的检查，传递链接也会让配置失败。

### CVar 扩展（只增不改）

- 新标志 `BREAK_CVAR_ARCHIVE = 1u << 3`、`BREAK_CVAR_REQUIRE_RESTART = 1u << 4`。bit 2 刻意保持未知，原有测试用 `flags=4u` 期望 `INVALID`。
- `BreakCVarDesc.help`（≤127 字节 UTF-8，注册时拷贝），`break_cvar_describe` 读回名字、类型、标志、帮助和范围。
- `break_cvar_lock_startup` 不可撤销；锁定后对 `REQUIRE_RESTART` 项的 `set`/`reset`/`parse_set`/`load` 返回 `REJECTED`（设成当前值不算修改），`load` 仍是事务式，被拒时不改任何值。
- `break_cvar_reset` 恢复注册默认值；`break_cvar_parse_set` 按文本赋值，bool 接受 `true/false/1/0`；值文件 `load` 仍只接受 `true/false`。
- `break_cvar_format`：bool 输出 `true/false`，float 取 `%.15g`～`%.17g` 中最短且能精确读回的写法，放不下返回 `OVERLOAD`。
- `break_cvar_enumerate` 按名字前缀、字典序回调，返回总匹配数；`break_cvar_save_archived` 只写带 `ARCHIVE` 的非只读项；`break_cvar_exists`。

### 命令语法与执行

- 一行最长 1023 字节、最多 32 个参数；空白分隔；双引号内支持 `\"` 与 `\\`；未加引号的 `#` 或 `//` 结束整行（包括其后的 `;`），参数里要保留 `//` 时加引号；未加引号的 `;` 分隔多条命令。
- 首个词是命令就执行命令；是 CVar 时，一个词打印 `name = value`，两个词赋值；否则 `NOT_FOUND`。每个失败输出一行 `error: <STATUS>: <原因>`，一行的返回值取最坏的状态，排序 `OK < NOT_FOUND < INVALID < OVERLOAD < REJECTED < FAILED`。状态名大写：`OK/INVALID/OVERLOAD/REJECTED/FAILED/NOT_FOUND`。
- 内置命令：`set`、`reset`、`find [prefix]`（最多 64 行，多出部分只打印数量）、`help [name]`、`exec <path>`、`echo`。命令最多 128 个（含 6 个内置），与 CVar 共用命名空间。`CHEAT` 的 CVar 与命令在 `allow_cheat` 关闭时 `REJECTED`。
- `exec`：文件最大 64 KiB，必须是合法 UTF-8、不含 NUL，开头的 UTF-8 BOM 被跳过；嵌套最多 8 层；按规范化路径（POSIX `realpath`，Windows `_fullpath` 后不区分大小写比较）检测环，环返回 `REJECTED`；单行失败不中断，结束时报告失败行数和第一个失败行号。
- 补全：`break_console_complete` 返回 CVar 名与命令名中以前缀开头的有序候选和总数；`break_console_common_prefix` 给 Tab 用。
- 输出逐行经调用方回调送出，每行最多 255 字节，截断时在 UTF-8 字符边界处以 `...` 结尾。
- 只在 owner 线程同步调用，不加锁；`execute` 不做堆分配，每层嵌套有独立的行缓冲和参数数组，命令回调可以再调用 `execute`/`exec_file`。

### 命令行

`break_console_apply_args` 处理 `+name=value`、`+name value` 和 `+exec path`；单独的 `+` 与不以 `+` 开头的参数留给调用方。`+name=` 只对字符串 CVar 合法。失败时返回该 `+` 参数自身的下标（两参数形式也是 `+name` 的下标）。

### core_app

- 新选项 `--config PATH`（只能给一次）和 `+` 参数。启动顺序：注册 CVar → 执行 `--config` → 按 argv 顺序处理其余参数 → `break_cvar_lock_startup` → 读回配置 → 原有初始化。
- CVar：`app.max_frames`（0..4294967295，0 表示不限）、`app.fixed_step`（`REQUIRE_RESTART`）、网络传输构建中另有 `net.poll_ms`（0..100）。`--frames`、`--fixed-step`、`--net-poll-ms` 保留原有校验和报错，并写入对应 CVar，因此与 `+` 参数之间按 argv 中的先后决定，cfg 文件最先应用。
- `net.poll_ms` 一旦不等于默认值，与 `--net-poll-ms` 一样要求 `--network`。
- `--config` 预扫描会跳过取值选项（由 `kValueOptions[]` 表列出）和 `+name`/`+exec` 的值；合同测试扫描 `main.c`，表与 `take_value` 调用不一致时失败。
- 锁定后在 stderr 输出一行 `core_app: event=console cvars=<n> commands=<m> config=<path|none>`。失败的 `+` 参数输出 `core_app: console argument <i> (<arg>) failed: <STATUS>` 并以 2 退出；`--config` 失败输出 `could not apply --config <path>: <STATUS>`。
- 运行期间没有控制台输入通道。

### 编辑器

- 控制台页签在日志下方有一个命令输入框（`editor-console-edit`），只在该页签显示。Enter 执行，回显 `> <命令>`，输出写进共享控制台环；Tab 补全到公共前缀，多个候选时全部前 8 个按行宽分多行写出；Up/Down 浏览 32 条历史。Tab 只在控制台核心可用时被输入框截住，Shift+Tab 仍移动焦点。
- 注册命令：`scene.save`（等同 Ctrl+S，没有场景路径时输出同样提示并返回 `FAILED`）、`console.clear`。当时没有注册编辑器 CVar；`view.*` 四个 CVar、`view.preset` 组与 `group.status` 命令见第 10 节。
- 控制台环每行 128 字节，写入时在 UTF-8 边界截断。新文字有 en-US 与 zh-CN 两套。

### 测试与证据

- `test_break_cvar` 18 例、`test_break_console` 18 例、`test_editor_shell` 201 例（新增 8 例与 1 处 zh-CN 断言），`test_core_app_target_contract` 新增控制台进程用例，`test_break_console_target_contract`、`test_break_system_target_contract` 更新。
- 审查发现的 16 项问题都先写失败测试再修复；纯测试强度项用临时变异证明有效（变异未提交）。
- 本机 Linux：普通 Debug 全量 538/538（4 个既有 SKIP）；`BREAK_ENABLE_SNOWFLAKE=ON` + `CORE_APP_ENABLE_NETWORK=ON` 树的相关子集 108/108；`BREAK_ENABLE_CRYPTO=OFF` 下 `break_console` 及其测试通过；ASan+UBSan 下三个测试与 `core_app` 手动运行无报告；libFuzzer 对执行器、exec 与补全跑 80 秒（约 338 万输入）无崩溃。
- 原生 CI：一次性验证分支 `system-console-validation` 的 run `47580582604` 为 **25 success、3 skipped、0 failure**（skipped 为 D3D12 GPU runtime、Steam Deck 实机 GPU、Proton 参考 lane），Windows MSVC/Clang/Clang ASan/MinGW 与 macOS lane 均 success。CI 中 Snowflake lane 无凭证，网络树只在本机运行。
- `zig cc -target x86_64-windows-gnu -Werror` 编译 `break_cvar.c`、`break_console.c`、`core_app/main.c`、编辑器两个源文件通过（COMPILED）；Windows 上的 `_fullpath`/`_stricmp` 路径未运行（NOT RUN）。

### 不在范围

`core_app` 运行中的终端控制台、远程控制台命令、CVar 组（规格预设）、把 `core_app` 全部 `--xxx` 参数迁成 CVar。后续子项目依次是日志 sink、计时器、内存统计、VFS 补强和规格预设。

## 6. 日志 sink（2026-12-06）

设计：`docs/superpowers/specs/2026-12-06-log-sinks-design.md`；计划：`docs/superpowers/plans/2026-12-06-log-sinks.md`。对应 CrySystem 的 `Log.cpp`（详细级别、日志文件、回调、输出到控制台）。

### 核心（`engine/src/core/log.{h,c}`）

- 最多 8 个 sink（`log_add_sink(fn, user, min_level)`），每个 sink 有自己的最低级别，与全局级别（只控制 stderr）相互独立。句柄带代际，注销后旧句柄失效。
- 每条消息只格式化一次，送给 sink 的是不带颜色的 `LogRecord`（级别、源文件 basename、行号、消息、单调时钟微秒）。超过 1023 字节在 UTF-8 边界截断并以 `...` 结尾；stderr 仍输出完整消息。
- 没有 sink 时 stderr 输出与之前逐字节相同。`log_set_stderr_enabled` 可以关闭 stderr。
- 互斥用 C11 `atomic_flag` 自旋锁（与 `profiler.c` 相同），锁覆盖整次分发（包括 stderr），所有 sink 收到的顺序一致。等待者自旋 64 次后让出 CPU（POSIX `sched_yield`，Win32 `SwitchToThread`），持锁线程卡在 stderr 或 sink 里时不占满一个核。sink 必须快、不能阻塞，也不能拿其他线程可能在调用 `LOG_*` 时持有的锁。`log_remove_sink` 返回后，该 sink 的回调不会在任何线程上运行。`log.c` 没有新增链接依赖（无 pthread、无 libm；`sched_yield` 在 libc，`SwitchToThread` 在 kernel32），被约 93 个目标直接编入。
- sink 回调里再写日志会被丢弃，计入 `log_dropped_reentrant()`；在回调里注销 sink 或关闭文件 sink 会被拒绝。目前没有信号处理函数调用 `LOG_*`。
- 文件 sink：`log_file_sink_open(path, level)` / `_open_limited(path, level, max_bytes)`，追加写入，每行 `<秒>.<微秒> [LEVEL] file:line message`，不带颜色；每条 `fflush`，`FATAL` 后 `fsync`/`_commit`；上限计入文件里已有的字节，在文件将要超过上限前停止写记录，之后可能再写一行 `[log truncated at N bytes]`；打开时已达到上限的文件什么都不写（反复重开不会重复写截断行）；超长的一行在 UTF-8 边界截断；写失败只计数。
- 测试：`test_log`（16 例），Linux 另有 `test_log_threads`（17 例，含 4 线程经同一起跑闸门各写 10 万条、逐线程顺序与回调不重叠检查；去掉分发锁时该例失败）。

### core_app

- CVar `log.level`（字符串，默认 `info`，启动锁定后用 `log_parse_level` 校验，非法值 `invalid log.level '<v>'` 退出 2，存为小写）与 `log.file`（字符串，`REQUIRE_RESTART`）。参数 `--log-level LEVEL`、`--log-file PATH` 与 `+log.level=`、`+log.file=` 按 argv 先后决定。`--log-level` 在出现处立即校验，所以 `--log-level loud +log.level=info` 也以 2 退出。
- `--log-file` 的路径不受 CVar 127 字节字符串容量限制（保存在 CVar 之外）；`+log.file=` 的值受该容量限制。后面的 `+log.file` 会覆盖 `--log-file`；后面的 `+exec` 脚本若改了 `log.file`（与最后一次 `--log-file` 时记下的值不同）也会覆盖它。`--config` 在 argv 之前执行，所以它设置的 `log.file` 总被 `--log-file` 覆盖。
- 文件打不开时输出 `could not open --log-file <path>` 并退出 2；sink 在所有退出路径上关闭。

### 编辑器

- 每个 shell 注册一个 sink（默认 INFO）。回调可能在任意线程运行，只在 `atomic_flag` 保护下把记录复制进 64 条暂存环（文件名最多 63 字节、消息最多 127 字节，都在 UTF-8 边界截断），不碰控件；满了丢弃最旧的一条并计数。
- `break_editor_shell_tick` 最后一步（以及 `break_editor_shell_drain_log`）在 owner 线程把记录写进控制台环，格式 `[LEVEL] file:line message`；有丢弃时在这批之后写一行 `[log] dropped N line(s)`。
- shell 销毁时第一步注销 sink；sink 表已满时 shell 正常工作但不路由日志，并在控制台写一行提示。
- 控制台命令 `log.level [name]`（全局级别）与 `log.console_level [name]`（该 shell 的 sink 级别），无参数时打印当前值，未知名字返回 `INVALID`。
- 现在会出现在编辑器控制台里的引擎日志主要是 `vfs.c` 的挂载 INFO 与 `editor_scene.c` 的侧车 WARN。
- 测试：`test_editor_shell` 新增 9 例（共 210 例），包括跨线程用例与 sink 表已满的降级。

### 证据

- 本机 Linux：普通 Debug 全量 540/540（4 个既有 SKIP）；网络传输树 `test_editor_shell` 258/258、`test_core_app_target_contract` 通过；ASan+UBSan 下 `test_log`、`test_log_threads`、`test_editor_shell` 无报告；TSan 下 `test_log_threads` 无报告；`test_editor_shell` 的日志相关用例单独在 TSan 下无报告。完整 TSan `test_editor_shell` 在本机 Fedora 因既有 Lua `longjmp` 问题中止，由 Ubuntu CI lane 运行。
- `zig cc` 交叉编译 `log.c`（Windows、macOS 两种架构、arm64、musl）、`core_app/main.c`、编辑器两个源文件通过（COMPILED）；Windows/macOS 运行 NOT RUN。

- 原生 CI：一次性验证分支 `log-sinks-validation` 前两次 run（`47598156514`、`47602039934`）的 Windows 4 条 headless lane 失败：`test_log` 的 stderr 用例按 `\n` 逐字节比较，而 Windows 文本模式 stderr 写出 `\r\n`（第一次 run 中 `test_core_app_nested_contract` 的失败也随之出现）。测试改为比较前去掉 `\r` 后，run `47605658946` 为 **25 success、3 skipped、0 failure**。另外把长 `--log-file` 用例在 Windows 上限制在 MAX_PATH 之内。

### 不在范围

分频道过滤、日志轮转、远程日志上传、结构化 JSON 日志、改写现有 `LOG_*` 调用点。

## 7. 进程内存统计（platform_memory，2026-12-06）

设计：`docs/superpowers/specs/2026-12-06-memory-stats-design.md`。对应 CrySystem 的 `MemoryManager` 进程级统计；`CrySizer`、`MemReplay`、`BudgetingSystem` 不在本项。

### platform_memory

- `engine/src/platform/platform_memory.{h,c}`，编进 `engine`。`platform_memory_query` 填写 `resident_bytes`（RSS / 工作集）、`peak_resident_bytes`（峰值，未知为 0）、`virtual_bytes`（VmSize / 私有字节，未知为 0）；失败时清零并返回 false。线程安全，不写日志。
- Linux：读 `/proc/self/status` 的 `VmRSS`、`VmHWM`、`VmSize`，用 4 KiB 栈缓冲流式读取，不分配；超过缓冲的长行（如很长的 `Groups:`）整行跳过。`VmRSS` 缺失或格式错误时返回 false；另两项格式错误或换算后超过 `UINT64_MAX` 字节时记为 0。
- Windows：`K32GetProcessMemoryInfo`（kernel32，不新增 `psapi` 链接）配 `PROCESS_MEMORY_COUNTERS_EX`，取 `WorkingSetSize`、`PeakWorkingSetSize`、`PrivateUsage`。
- macOS：`task_info(mach_task_self(), MACH_TASK_BASIC_INFO, ...)`，取 `resident_size`、`resident_size_max`、`virtual_size`。
- 其他平台（QNX 等）返回 false。
- `platform_memory_format_bytes` 输出 `512 B`、`12.3 KiB`、`45.6 MiB`、`1.2 GiB`（1024 进制，KiB 起一位小数，四舍五入；进位到 1024.0 时换下一个单位，`UINT64_MAX` 为 `16.0 EiB`），放不下时返回 false 且不写。
- 解析函数 `platform_memory_parse_proc_status` 只在 `BREAK_PLATFORM_MEMORY_TESTING` 下声明和编译，任何宿主都能跑解析用例。

### core_app

- `core_app_run` 在 `runtime_running` 之后、`runtime_stopped` 之前各写一行：`COREAPPTRACE version=1 event=memory stage=start|stop rss=<字节> peak=<字节> virtual=<字节>`；采样失败写 `event=memory stage=... result=unavailable`。只采样这两次，没有周期采样。
- RSS 每次运行都不同，所以比较两次运行完整 trace 的测试（lifecycle 确定性、voice lane、network offline 与 `read_core_lines`、`test_core_app_runtime` 的 `level_user_core_trace`，以及只在网络构建中注册的 `test_core_app_network_identity_directory_remote`）改为去掉 `event=memory` 行后比较，其余行仍要求逐字节一致。

### 编辑器

- 控制台命令 `mem` 输出 `process rss <x> (peak <y>), virtual <z>`；采样失败时输出 `process memory unavailable` 并返回 `FAILED`。Lua 面板有控制台核心时再输出 `lua <x> in use`，核心降级时省略。文字走 `break_editor_tr`，有 en-US 与 zh-CN 两套（`LOG_MEM_*`）。
- `break_editor_lua_memory_in_use` 对控制台的求值 runtime 和 probe runtime 求和（`break_lua_runtime_memory_in_use`）；非 owner 线程或 NULL 返回 0。控制台面板经 `editor_shell_lua_core` → `editor_panel_lua_core` 取得核心，不直接访问面板结构体。

### 测试与证据

- `test_platform_memory`（新，`headless;platform`）11 例：Linux 上 `query` 成功、`peak >= rss`；分配并 memset 64 MiB 后 RSS 至少增加 32 MiB，释放后峰值仍高于基线 32 MiB 以上；解析器（缺字段、非法数字、超大值、无尾换行、`\r\n`）；格式化边界（0、1023、1024、1536、1 MiB−1、1 GiB、`UINT64_MAX`、容量不足）。
- 发现：Linux 的 `VmHWM` 来自按 CPU 近似的 RSS 计数，释放后读到的峰值可能比释放前低几百 KiB，所以测试不断言严格不减。
- `test_core_app_target_contract` 新增 `memory_trace` 用例：每个 stage 一行、`rss` 为正整数、Linux 上 `peak >= rss`，且两行紧邻运行标记。`test_editor_shell` 新增 2 例（含 zh-CN 断言与 Lua 核心降级），`test_editor_lua` 新增 1 例。
- 每部分都先看到 RED 再实现。本机 Linux 普通 Debug 全量、ASan+UBSan（`test_platform_memory`、`test_editor_shell`、`test_editor_lua`）、命名契约通过；`zig cc -Werror` 对 `x86_64-windows-gnu`、`aarch64-macos`、`x86_64-macos` 编译 `platform_memory.c`（含测试宏）通过，并能链接 `test_platform_memory`（COMPILED）。Windows 与 macOS 上的实际运行 NOT RUN，需要原生 CI lane。

### 不在范围

按子系统打标签的分配统计、分配记录/回放、内存预算告警、GPU 显存统计、`runtime_metrics` 接入。

## 8. 系统事件分发器（break_system_event，2026-12-06）

设计：`docs/superpowers/specs/2026-12-06-system-events-design.md`。对应 CrySystem 的 `CSystemEventDispatcher` 与 `ESystemEvent`。

### 分发器

- `engine/src/system/break_system_event.{h,c}`，编进 `break_console`（`engine`、`engine_demo`、`dxx_break` 不链接）。
- 事件：`FOCUS_CHANGED`、`RESIZE`、`LEVEL_LOAD_START`、`LEVEL_LOAD_END`、`LEVEL_UNLOAD`、`LEVEL_POST_UNLOAD`、`LANGUAGE_CHANGED`、`SHUTDOWN`，以及使用方自定义的 `0x1000..0xFFFF`。每个事件带两个 `u64` 参数 `a`、`b`，含义写在头文件的枚举注释里。其他编号不分发，计入 `break_system_event_dropped`。
- 最多 32 个监听者，内嵌数组，创建后不再分配。同一 (`fn`, `user`) 不能重复注册。监听者 id 是每个分发器的递增序号，不复用。
- 按注册顺序同步调用。分发开始时先复制当前的 id 列表，调用每个监听者前按 id 重新查找。因此回调里移除任何监听者都安全，被移除者在本次分发中不会再被调用；回调里新注册的监听者从下一次分发开始接收。嵌套分发最多 4 层，更深的计入 dropped。回调里不得销毁分发器。
- 只在所属线程使用，不加锁。跨线程投递用 `runtime_bus`。CrySystem 原实现在分发中移除监听者会让迭代器失效，这里不存在这个问题。

### core_app

- `core_app_run` 打开 trace 后创建分发器，并注册一个日志监听者，按 `LOG_DEBUG` 输出 `system event: <名字> a=<a> b=<b>`。默认 INFO 级别下看不到，加 `--log-level DEBUG` 可见。
- 关卡加载：场景 `level` 与 checkpoint `load` 两条路径都在暂存前发 `LEVEL_LOAD_START`（a 为本次使用的 generation），返回前发 `LEVEL_LOAD_END`（成功 b=1，失败 b=0）。失败既包括被拒绝，也包括提交后才出错、随后进入回滚的情况。checkpoint 文件本身读不出或校验不符（trace `stage=checkpoint`）时还没开始暂存，不发加载事件。
- 关卡销毁：凡是销毁已成为 `app->level`（或待退役）的关卡，都经 `app_destroy_level`，在 `core_app_level_destroy` 前后各发 `LEVEL_UNLOAD` 与 `LEVEL_POST_UNLOAD`。调用点有四处：提交时替换旧关卡、`core_app_unload_level`（场景 `unload` 与协调器停止时的关卡子系统 destroy 回调都走这里）、协调器停止后的 GPU 分支（正常运行时关卡已被 destroy 回调销毁，这里通常不会触发）、回滚。从未提交的候选关卡直接销毁，不发事件。替换旧关卡时，这两个事件夹在新关卡的 `LEVEL_LOAD_START` 与 `LEVEL_LOAD_END` 之间。
- `SHUTDOWN` 在场景结束、`break_runtime_coordinator_stop` 之前发出，只在正常结束时发。结束时仍有关卡的话，它的 `LEVEL_UNLOAD`/`LEVEL_POST_UNLOAD` 在 `SHUTDOWN` 之后，由协调器停止时发出。
- trace 内容不变，现有逐字节比较 trace 的测试不受影响。

### 测试与证据

- `test_break_system_event`（新，`headless;system`）11 例：注册校验与去重、表满、id 不复用、顺序与参数、非法事件与 USER 区间、回调中移除自己/后面的/前面的监听者、回调中注册、满表时在回调里先移除再注册、嵌套深度上限、名字表。桩实现下 11/11 失败，实现后 11/11 通过。
- `test_core_app_target_contract` 新增 5 个用例：两次加载加一次卸载的场景在 DEBUG 日志里得到完整的 9 个事件序列；INFO 级别日志中没有 `system event:`；加载不存在的目录得到 `level_load_end a=2 b=0`；`save`/`load` checkpoint 场景得到含 `SHUTDOWN` 之后卸载的 9 个事件；flow 图损坏（manifest 已同步）的 checkpoint 被拒绝时得到 `level_load_end a=2 b=0`，旧关卡保留到关停；首次加载失败回滚时只有 `level_load_start`/`level_load_end b=0`。接线前失败，接线后通过；checkpoint 用例在去掉 checkpoint 路径的事件后失败，被拒绝用例在把 b 改成按返回值判断后失败。该用例需要 Python，测试命令传入 `Python3_EXECUTABLE`。

### 不在范围

`FOCUS_CHANGED`、`RESIZE`、`LANGUAGE_CHANGED` 暂无生产分发：`core_app` 没有窗口，编辑器的语言切换已经直接重翻译。跨线程投递、优先级、事件过滤掩码也不做。

## 9. 本地化字符串表（localization，2026-12-06）

设计：`docs/superpowers/specs/2026-12-06-localization-design.md`。对应 CrySystem 的 `CLocalizedStringsManager`。不含 Excel XML、语音字幕字段、`@cc_` 按键名、日期与时长本地化。

### 字符串表

- `engine/src/core/localization.{h,c}`，编进 `engine`。每种语言一个 UTF-8 `.strings` 文件（开头的 BOM 会跳过）：头部 `break-strings 1` 与 `lang <标签>`，之后每行 `key = value`。key 取自 `[a-z0-9._]`、1..63 字节；转义只有 `\n`、`\t`、`\\`；`#` 开头为注释，接受 `\r\n`。
- 上限：文件 256 KiB，每种语言 1024 条，value 解码后 1023 字节，最多 8 种语言。UTF-8 严格校验，拒绝过长编码、代理区、超出 U+10FFFF 与 NUL。出错时整个文件拒绝，错误写成 `line N: 原因`（重复 key 报第二次出现的行），已加载的语言不变。同一标签再次加载时整体替换。
- 查找：当前语言 → 回退语言（默认 `en-US`）→ key 本身，最后一种计入 `localization_missing_count`。key 排序后二分查找，key 与 value 存在每种语言自己的一块内存里。
- `localization_expand` 把文本中的 `@key` 替换为译文（找不到的保留 `@key` 并计入缺失数，`@@` 输出 `@`，key 末尾的 `.` 不算进 key）；`localization_format` 替换 `%1`..`%9`（`%%` 输出 `%`，超出参数个数的编号原样保留）。两者截断时返回 false，输出总以 NUL 结尾，且不会停在半个 UTF-8 字符上。
- 只在所属线程使用。排序用 `qsort` 加一个文件内静态指针，因此即使是不同的 `Localization` 对象，加载也不能并发（头文件已写明）。

### engine_demo

- 资源 `engine/assets/strings/en-US.strings`、`zh-CN.strings`，覆盖设置面板的 11 条文字。
- 启动时 `engine_demo_load_strings` 用工作目录相对路径（不经 VFS）读入两个文件，先设为 `en-US`，再按 `BREAK_LANG` 切换；值不是已加载的语言时写 `LOG_WARN` 并保持当前语言（英文表也没加载时注明标签会显示 key）。随后输出 `lang: current=<标签> fallback=en-US keys=<条数>`。文件加载失败只写警告，面板显示 key。
- 设置面板的标签全部经 `localization_get`。zh-CN 时面板字体为 LiberationSans + NotoSansSC 回退链（`font_renderer_init_fonts`，每个字体都用 stb_truetype 加载，Latin 字形与单字体时一致），其他语言只用 LiberationSans。
- `BREAK_SETTINGS=1` 在启动时打开设置面板，供脚本截图；面板打开时手动相机输入暂停（原有行为）。只在启动时选择语言，不支持运行中切换。

### 测试与证据

- `test_localization`（新，`headless;core`）14 例；桩实现下 10/10 失败，实现后通过。其中一例加载仓库里的两个资源文件，检查每个 key 都存在且非空（把 `lang` 改成 `zh_CN` 或清空一条中文值都会失败）。ASan+UBSan 无报告；libFuzzer（ASan+UBSan）覆盖加载、展开与格式化，评审时 150 秒约 2000 万次、修复后 60 秒约 400 万次，无报告；zig `x86_64-windows-gnu -Werror` 编译通过。
- `test_main_localization_contract`（新）：key 集合一致、`main.c` 与资源文件的 key 互相覆盖、面板没有字面量标签、字符串在字体创建前加载。接线前失败；把一个标签改回 `"VSync"`、删掉一条中文 key、把加载挪到字体创建之后，三个变异都会失败。
- `test_imgui_compat` 新增字体链用例：函数不存在时链接失败，实现后通过。
- 本机 `engine_demo`（Wayland/Vulkan）`BREAK_FRAMES=40` 三次运行均 rc=0：`BREAK_LANG=zh-CN` 输出 `current=zh-CN keys=11`；默认为 `current=en-US`；`BREAK_LANG=xx` 输出警告并保持 `en-US`。截图对比（二值化后逐像素平均差，越小越像）：中文标题行与 Noto Sans SC 18px 渲染的“设置（按 ` 关闭）”差 10.3，与英文标题差 20.3；去掉 Noto 回退后同一行只剩 1 列有墨迹，说明没有回退链时汉字不显示。这个指标对英文截图区分不开（与英文、中文参考分别为 26.1、22.4），英文路径仍是未改动的单字体加载。截图由脚本比对，未经人工目视。

## 10. CVar 组（break_cvar_group，2026-12-06）

设计：`docs/superpowers/specs/2026-12-06-cvar-groups-design.md`。对应 CrySystem 的 `CXConsoleVariableCVarGroup`（`sys_spec_*` 所用的机制）。不含硬件上限钳制与目录扫描。

### 组

- `engine/src/system/break_cvar_group.{h,c}`，编进 `break_console`。组是一个 INT CVar，范围为文件里出现的最小到最大等级。文件由 `[default]` 段（必须最先出现，列出全部成员与默认值，可用 `= N` 给出初始等级，省略时取最小等级）和若干 `[0]`..`[15]` 段组成，等级段只写与默认值不同的成员。
- 设为 N 时先写 `[N]` 的成员，再写 `[default]` 中 `[N]` 没覆盖的成员；已经等于目标值的成员跳过，不触发它的 changed 回调。等级号在最小与最大之间但没有对应段时只写 `[default]`；这种空缺等级不参与 `real_level` 与 `KEEP_MEMBERS` 的匹配，只在它就是组当前值时才算。
- 值按 `break_cvar_parse_set` 的规则解析，所以布尔成员也接受 `1`/`0`（`.cfg` 加载只接受 `true`/`false`）。段名不区分大小写，方括号内可以有空格；文件中任何位置出现 NUL 都会拒绝。
- 组可以把更早加载的组列为成员；`apply_pending` 在一次调用里反复处理，直到没有待应用的组（成员必须先存在，所以不会出现环）。非 `KEEP_MEMBERS` 的加载与 `break_cvar_group_apply` 结束时也会调用它，因此会顺带处理其他待应用的组。
- `break_cvar_load` 或 `break_console_apply_args` 的 `+name=value` 列表同时设置组与成员时，不经过语句钩子，以组的写入为准。
- 把组设成它已经有的值不会触发回调；`break_cvar_group_apply` 按当前值重写成员。
- 组 CVar 保存着指向组的指针，而 `break_cvar` 没有注销接口：集合只能在注册表之前销毁，两者之间不能再设置组 CVar。
- `break_cvar` 在 changed 回调中禁止修改注册表，所以组的回调只标记“待应用”，写入由 `break_cvar_group_apply_pending` 完成。
- 某个成员拒绝新值（如 READONLY）时保留旧值、继续写其余成员，返回第一个错误。
- `break_cvar_group_real_level`：先试组的当前值，再从小到大试各等级，返回成员实际匹配的等级，都不匹配时返回 -1。
- 解析错误写成 `line N: 原因`（行号指向出错的行；缺少等级时指向 `[default]` 所在行），整个文件拒绝，不注册组、不改任何成员。上限：文件 16 KiB、每组 32 个成员、16 个等级、每个集合 16 个组；每个组约 72 KiB。
- `break_cvar` 新增 `break_cvar_check_text`：按 `parse_set` 的规则解析并检查类型与范围，不改值，同时报告是否已等于该值。组用它在加载时校验成员值，在 `real_level` 中做比较。

### 编辑器

- 控制台面板注册 `view.grid`、`view.stats`、`view.wireframe`、`view.snap` 四个 BOOL CVar。在控制台里设置它们会调用 shell 的同一组 setter，并像菜单切换一样保存设置。
- 菜单、快捷键、命令面板、远程 VIEW、加载设置改变这些状态后，`editor_panel_console_sync_view` 把 shell 的状态写回 CVar。写回期间面板忽略 CVar 回调，不会形成循环。
- `engine/assets/editor/view.preset.cfg` 定义组 `view.preset`：0 = 全部关闭，1 = 编辑器默认（网格与统计开），2 = 全部打开。面板创建时按字体相同的候选位置查找并以 `KEEP_MEMBERS` 加载：此时 shell 还是默认状态，组值为 1；之后应用保存的设置不会被组覆盖。文件不存在时只是没有这个组；文件有误时在控制台记一行错误。
- `break_console` 新增语句钩子 `break_console_set_statement_hook`，每条语句（`;` 的每一段、exec 文件的每一行）执行后调用。编辑器在钩子里调用 `break_cvar_group_apply_pending`，因此 `view.preset 2; view.grid false` 的结果是网格关闭。
- 新增命令 `group.status`：每组一行 `<name> = <值> (real <等级>)`；`group.apply <name>`：按当前等级重写成员。

### 测试与证据

- `test_break_cvar_group`（新，`headless;system`）20 例；初版 14 例在桩实现下 14/14 失败，评审后新增 6 例（写入顺序、嵌套组、空缺等级、`group_apply`、段名大小写）中 4 例先失败、实现后通过。覆盖解析、22 种格式错误（拒绝后组未注册、成员未变、没有触发回调）、应用顺序、范围、待应用、`real_level`、`KEEP_MEMBERS`、上限、READONLY 成员、从临时目录的文件加载。交换写入顺序、去掉“跳过已匹配成员”、关闭 KEEP 扫描、忽略 KEEP 标志、去掉 `real_level` 的当前值优先、去掉 KEEP 扫描或 `real_level` 的空缺等级过滤、去掉加载或 `group_apply` 之后的嵌套处理，这些变异都会失败。ASan+UBSan 无报告；libFuzzer（ASan+UBSan）评审时 150 秒约 850 万次、修复后 60 秒约 220 万次，无报告；zig `x86_64-windows-gnu -Werror` 编译通过。
- `test_break_console` 新增语句钩子用例（`;`、空语句、exec 每行、失败语句、移除钩子），桩实现下失败、实现后通过。
- `test_break_cvar` 新增 `check_text` 用例，“总报告匹配”与“不做范围检查”两个变异都会让它失败。
- `test_editor_shell` 新增 3 例：控制台设置 `view.*` 驱动视口并持久化，命令面板与远程 VIEW 改动后 CVar 跟着变；`view.preset 2/0` 切换全部四项，偏离后 `group.status` 报 `real -1`，重启后保存的状态保留且 real 列与之匹配，`view.preset 2; view.grid false` 中后一句生效，`group.apply` 重新应用；用 `BREAK_ASSET_DIR` 指向临时目录里初始等级为 0 的组文件，确认启动时不写成员。前两例通过 `BREAK_ASSET_DIR` 使用仓库里的文件，与构建目录位置无关。去掉写回、把 `KEEP_MEMBERS` 换成立即应用、把语句钩子换成每行一次，三个变异各自让一例失败。

## 11. VFS 文件访问记录与按清单打包（2026-12-06）

设计：`docs/superpowers/specs/2026-12-06-vfs-access-log-design.md`。对应 CryPak 的文件打开记录（关卡缓存 pak 的输入）；预加载与分段不在本项。

### VFS 与清单

- `vfs_set_access_log(vfs, fn, user)`：`vfs_open` 每次成功（目录挂载或 pak 挂载）返回前调用一次 `fn(path, source, size, user)`；`vfs_read_all` 经由 `vfs_open`，也会记录。失败的打开不报告。异步 IO worker 并发打开，所以回调在 VFS 的锁下串行执行；那把锁不可重入，回调里不得再调用 `vfs_open`、`vfs_note_access`、`vfs_read_all`、`vfs_crc_failures`、`vfs_set_access_log`、`vfs_set_access_log_paused` 等任何取同一把锁的入口。与之相对，装、清、暂停这三个写入方会取同一把锁，所以可以和 `vfs_open` 并发调用，并且会等到正在执行的回调返回。
- `vfs_note_access`：调用方绕过 VFS、直接从挂载根读取的文件，用它补报，同一把锁。
- `vfs_set_access_log_paused(vfs, paused)`：暂时只停 `vfs_open` 的上报，`vfs_note_access` 照常；同一把锁，所以暂停会等到正在执行的回调返回。`core_app` 在同步的检查点 stage 期间用它，既排除检查点自己的 `scene_N.bscn`，又保留该 stage 从关卡根直读的 lua/动画文件。
- VFS 接受的相对路径与 pak 条目名同一套规则（无前导 `/`、无 `\`、无盘符、无空段/`.`/`..`、无控制字符）；`gltf_uri_safe` 用同一套组件规则并同样拒绝 `\` 与盘符，所以引擎能打开的路径一定能写进清单并被 `packer --list` 读回。
- `asset/vfs_access_list`（编进 `engine`）：可直接作为回调使用。同一路径只记一次并累计次数，按首次打开排序；最多 4096 个不同路径（与一个 pak 的条目上限相同），超出的和 `VFS_MAX_PATH` 字节及以上的路径计入 dropped。`vfs_access_list_write` 原子写出：首行 `break-vfs-access 1`，之后每行 `<次数> <大小> <dir|pak> <路径>`。

### core_app

- `--vfs-access-log PATH`：VFS 创建后挂上清单，运行结束（包括回滚）时写出；写出失败只在 stderr 报一行，不改退出码。trace 在 `runtime_stopped` 之前多一行 `event=vfs_access files=<n> opens=<n> dropped=<n>`，不带选项时没有这一行。
- `core_app` 只有场景（`.bscn`）走 VFS，flow 图、Lua 模块、actor sidecar、动画是直接读文件。这些文件来自关卡资源根时，经 `vfs_note_access` 补记；checkpoint 文件不记。默认关卡的一次运行得到 7 个文件：`level.bscn`、`level.fg`、`director.lua`、`user.lua`、`chaser.lua`、`actors.sidecar`、`level.banm`。record 音频模式不读 wav，所以不在清单中。

### packer --list

- `packer [--list FILE] <output.pak> <input>...`：只打包清单中列出的 pak 名，顺序与清单相同；没有 `--list` 时行为不变。
- 清单格式即 `vfs_access_list_write` 的输出：必须有头部，`#` 开头为注释，路径取每行第 4 列，可以含空格，接受 `\r\n`。路径规则与 VFS 相同，不能为空，不能以 `/` 开头，不能含 `\`、`:`、空段、`.` 或 `..`。
- 清单里有而输入里没有的名字、不安全的名字、格式错误的行、重复名字、缺少头部、文件里有 NUL 或超过 4 MiB，都会在打开输出之前中止，旧目标不变。

### 测试与证据

- `test_vfs` 新增访问回调用例：目录与 pak 来源和大小、`vfs_read_all`、失败的打开、`vfs_note_access`、清除回调后不再调用。桩实现下失败，实现后 48/48。
- `test_vfs_access_list`（新，`headless;asset`）4 例：去重与顺序、容量与超长路径、写出格式与原子性、4 个线程经同一个 VFS 各打开 1000 次后计数为 4000。桩实现下 4/4 失败，实现后通过；ThreadSanitizer 无报告。
- `test_core_app_target_contract` 新增 7 个用例：清单含 `level.bscn`、`level.fg`、`actors.sidecar`，trace 行的 `files` 与清单行数一致且紧邻 `runtime_stopped`；不带选项时没有该行；选项缺值；清单写不进去时 stderr 报错、退出码 0；检查点加载后清单不含 `scene_N.bscn`；从检查点启动的运行仍记下 `director.lua`、`level.banm` 且不含 scene。`test_core_app_lifecycle_load_unload` 新增 `io_second_wait_fail_access_log`：IO 关停超时、VFS 仍存活时清单照常写出，进程以 2 退出。接线前失败。
- `test_vfs` 另断言 VFS 拒绝 `foo//bar.txt`、`foo/./bar.txt`、`./hello.txt`、`foo\\bar.txt`、`C:hello.txt` 与含换行的路径；`test_asset_gltf` 53/53，新增 `gltf_rejects_backslash_buffer_uri`（`..\\x.bin`、`C:evil.bin`）。
- `packer --list` 另拒绝前三列非法的行（`opens`/`size` 非十进制、来源不是 `dir`/`pak`）。
- `test_packer_roundtrip` 新增 `--list` 用例：只写入两个列出的条目、顺序与清单一致、`verify_pak --self` 通过；缺失、`..`、绝对路径、格式错误、缺少头部、重复名字 6 种清单都被拒绝且旧目标不变；`--list` 缺值与清单不存在。实现前失败。
- ASan+UBSan 下 packer 处理 `\r\n` 清单与含空格路径无报告；zig `x86_64-windows-gnu -Werror` 编译 `vfs.c`、`vfs_access_list.c`、`packer.c` 通过；命名契约通过。
- 端到端用清单打出的 pak 作为关卡根运行 `core_app` 不在本项：`core_app` 的关卡根只能是目录。

## 补充（2026-12-13）：UTF-8 BOM 与参考 XML 语料

参考 CrySystem 的 XML 读取经 Expat（`CrySystem/XML/Expat`），Expat 把开头的 UTF-8 BOM（EF BB BF）当作编码签名。`break_xml_parse` 现在跳过输入开头的一个 BOM；BOM 出现在其它位置仍是字符数据（根外即拒绝，元素内作为文本保留），连续两个 BOM 拒绝。

用一次性程序以硬上限（输入 1 MiB、节点 1024、属性 2048、深度 64、文本 1 MiB）解析参考包中全部 56 个 `.xml`：修复前 46 个 OK、4 个 INVALID、6 个 OVERLOAD；修复后 48 个 OK。仍拒绝的 8 个：
- OVERLOAD 6 个：`Scripts/Network/wrld.xml`（453 KB）、`Scripts/Entities/Vehicles/def_vehicle.xml`、`HMMWV.xml`、`SCARTutorial.xml` 与两个 `Cover3.xml` 行为树，元素数 460–600，加上空白文本节点后超过 1024 节点硬上限。这是 Break 有意设定的有界资源上限，不是解析规则差异；需要读这类资源时应提高硬上限。
- INVALID 2 个：Max 导出工具的 `AnimManager_export.xml`/`AnimManager_import.xml` 使用 `&#xA;`、`&#xD;` 数值字符引用，Break 不支持数值实体。它们是编辑器工具数据，不是运行时资源。
以上路径相对参考包 `Code/` 同级的脚本目录与工具目录。

## 补充（2026-12-13）：数值字符引用

Expat 解码 XML 1.0 的 CharRef。`break_xml_parse` 现在在文本与属性值中解码 `&#` 十进制 `;` 和 `&#x` 十六进制 `;`（标记必须是小写 `x`，十六进制数字大小写均可），以 UTF-8 写出。码点必须满足与输入相同的 XML 字符闭包（TAB/LF/CR、U+0020..U+D7FF、U+E000..U+FFFD、U+10000..U+10FFFF）；空数字、非数字字符、缺少 `;`、`&#X`、超过 U+10FFFF（逐位累加时检查，避免 u32 回绕后误判为合法码点）均拒绝且保留旧文档。UTF-8 编码最多 4 字节，而最短的引用 `&#9;` 也是 4 字节，所以原地解码不会越过源长度。序列化不重建引用：解码后的 LF/CR 作为原字节写出，Break 解析时不做属性值空白规范化，往返保持字节相同（Expat 解析序列化结果时会把属性中的原始换行规范化为空格，这是 Break 序列化与参考读取之间的已知差异）。

参考 XML 语料 56 个文件：OK 由 48 增至 50，两个 Max 导出工具文件（`AnimManager_*.xml`）现在可解析；只剩 6 个因 1024 节点硬上限 OVERLOAD。`test_break_xml` 新用例 `xml_decodes_character_references` 先 RED，15/15；四项变异（不检查码点闭包、不检查范围、接受大写 X、UTF-8 三/四字节边界错位）RED 后恢复，其中范围检查最初未被抓到，补了回绕到合法码点的 `&#4294967361;`、`&#x100000041;` 后 RED。

## 补充（2026-12-13）：XML 解析 fuzz

新增 `fuzz_break_xml`（`engine/tests/fuzz_break_xml.c`，`ENGINE_BUILD_FUZZ_SMOKE` 下注册 `fuzz_break_xml_smoke`，4000 次、种子 79；定义 `BREAK_XML_LIBFUZZER` 时导出 libFuzzer 入口）。种子含 BOM、注释、预定义实体与数值字符引用；变异含字节翻转/插入/删除、插入 XML 记号（`<![CDATA[`、`&#xD800;`、`&#4294967361;` 等）和复制片段。不变式：解析不改输入；拒绝时旧文档的序列化不变；接受时遍历全部访问器，并且序列化结果再解析后序列化相同。普通树 4000 次 476 接受/3524 拒绝，ASan+UBSan 下 20000 次无诊断。

变异：解析失败后仍交换文档时 fuzz 第 1 次迭代即报“rejected parse changed the document”。字符引用扫描去掉长度边界时 fuzz 没有抓到（变异输入里 `;` 总在缓冲内），于是在 `xml_decodes_character_references` 中补了截断在输入末尾的 `&#65`（从精确大小的堆拷贝解析），ASan 报 heap-buffer-overflow。三个 CI fuzz 构建列表（Linux ASan、Windows MSVC、MinGW）加入该目标，`test_ci_execution_semantics` 先改并实际 RED。

## 补充（2026-12-13）：硬上限按参考资源放宽

参考包中最大的 XML 资源：网络对象表 `Scripts/Network/wrld.xml` 有 7441 个元素、14881 个文本节点（共 22322 节点，443 KB）；载具定义 `def_vehicle.xml` 有 3112 个属性；行为树、教程武器与 HMMWV 在 1135–1336 节点之间。节点硬上限由 1024 提到 32768，属性由 2048 提到 8192，输入、深度与文本上限不变。存储仍按调用方给定的 limits 在 create 时分配，硬上限只限定可接受的配置，既有调用方内存不变。`BREAK_SCENE_XML_HARD_MAX_ENTITIES` 原由属性上限推导（(2048-1)/3 = 682），现写成字面量 682，场景侧车边界不变。

参考 XML 语料 56 个文件按硬上限全部解析成功（此前 50）。`test_break_xml` 新用例 `xml_hard_caps_fit_reference_resources`（22001 节点、8190 属性的文档可解析；32769 节点或 8193 属性的 limits 在 create 时拒绝；场景实体上限仍为 682）先 RED，16/16；两项变异（节点上限 32767、属性上限 8193）RED 后恢复。

## 补充（2026-12-13）：插件加载与参考的对照

参考 `CSystem::LoadDynamiclibrary`/`LoadDLL`（`CrySystem/SystemInit.cpp:366-395`）经 `CryLoadLibrary`（`CryCommon/CryLibrary.h:44`，Windows 上即 `::LoadLibrary`）按名字直接加载模块，可选切换到二进制目录；没有签名校验，也没有哈希校验（`CrySystem` 中没有 `WinVerifyTrust` 或其它验签调用）。Break 的插件加载要求清单中的 SHA-256 与文件内容一致、对已校验的副本加载（Linux 上为 memfd），并在不支持的平台上 fail-closed。所以“只做哈希白名单，不是签名认证”不是对参考行为的缺口，而是比参考更严格的安全加固；为了对齐参考而去掉校验会降低安全性，不做。签名认证（证书链、吊销）是 Break 自身可选的后续加固，与 Cry parity 无关。
