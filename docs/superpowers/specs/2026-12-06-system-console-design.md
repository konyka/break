# 系统控制台核心（CrySystem 补齐 · 子项目 1）设计

## 1. 背景与目标

对照 CryENGINE 3.1 的 CrySystem（`Code/CryEngine/CrySystem/`），Break 的系统层有零件，但大多没接进真正运行的程序。差距按依赖顺序拆成 6 个子项目，各自单独走设计 → 计划 → TDD：

1. **控制台核心**（本文）：CVar + 命令 + exec cfg + 命令行覆盖 + 编辑器控制台输入，接入 `core_app` 与 `editor`。
2. 日志 sink：回调、文件、时间戳、分频道，让编辑器控制台收到 `LOG_*`。
3. 计时器：时间缩放、暂停、平滑、可配置最大步长（替换 `engine.c` 写死的 0.1 s 截断）。
4. 内存统计：按子系统打标签计数、RSS 采样、预算告警，接入 `runtime_metrics`。
5. VFS 补强：卸载 pak、单条目校验、挂载优先级；压缩需要新增依赖，届时另行决定。
6. 硬件规格探测 → 质量预设 → 一组渲染 CVar。

先做 1，因为 3、5、6 的可调参数都通过 CVar 暴露，2 的日志级别也要由 CVar 控制。

**本项目的目标**：用户可以在 `core_app` 启动时通过 cfg 文件和命令行 `+` 参数设置 CVar、执行命令，在编辑器里输入控制台命令并得到结果与补全。CrySystem 对应物是 `XConsole.cpp`、`XConsoleVariable.cpp`、`ConsoleBatchFile.cpp`、`SystemCFG.cpp`、`CmdLine.cpp`。

## 2. 现状

- `engine/src/system/break_cvar.{h,c}`：注册、类型化 get/set、整数/浮点范围、`READONLY` 与 `CHEAT` 标志、变更回调、事务式 `load`/`save`（`name=value` 行格式，64 KiB 上限）、最多 256 项。测试 `test_break_cvar`。
- 它编在 `break_system` 里。`break_system` 只在 `TARGET break_integrity` 存在（即 `BREAK_ENABLE_CRYPTO`）时生成，并链接 `break_crypto`（`engine/CMakeLists.txt:736-747`）。`break_cvar.c` 自身只依赖 `platform_fs.c` 与 `break_system_internal.h`（UTF-8 校验），不用 crypto。
- 生产目标都不链接 `break_system`：`core_app` 的参数是 `apps/core_app/main.c` 里手写的 `--xxx` 分支；编辑器有共享控制台环（`editor_panels.c` 的 `console_ring`，64 行 × 128 字节）和 Lua 控制台，没有 CVar 控制台。

## 3. 方案取舍

- **采用：把 CVar 拆成独立的 `break_console` 库，在上面加命令层，接入生产目标。** 复用已测过的注册表和事务式 load/save，ABI 不变，改动最小。
- **不采用：把 CVar 并入 `engine`。** `engine` 被 `engine_demo`、`dxx_break` 等所有目标链接，`break_system` 也明确约定 engine 不链接系统扩展；控制台属于应用层装配。
- **不采用：重写一套控制台。** 会重复事务式 load/save 与校验逻辑，旧测试也无法复用。

## 4. 组件

### 4.1 `break_console` 静态库

- 源文件：`src/system/break_cvar.c`（移入）与新增的 `src/system/break_console.c`。库本身**不**编入 `src/platform/platform_fs.c`：`engine` 已经包含它，`core_app` 与 `editor` 都链接 `engine`，再编一份会重复定义符号。`break_console` 不声明任何 `platform_fs` 依赖：它用到的 `platform_fs` 符号由链接 `engine`（`platform_fs.c` 的唯一 owner）的消费方提供；独立测试可执行文件像现有 `test_break_cvar` 一样自行编入 `platform_fs.c`。`break_system` 仍按现状自带 `platform_dynamic.c`。
- C11，不依赖 crypto、Lua、RHI。`BREAK_ENABLE_CRYPTO=OFF` 时也生成。
- `break_system` 改为 `break_xml.c`、`break_plugin.c`、`platform_dynamic.c`，并 `PUBLIC` 链接 `break_console`，对现有使用方（插件、编辑器插件加载器、测试）保持同样的符号。
- 链接方：`core_app_runtime`（进而 `core_app`）、`editor`。`engine`、`engine_demo`、`dxx_break` 不链接，由目标契约测试钉住。

### 4.2 CVar 扩展（`break_cvar.h`，只增不改）

- 新标志：
  - `BREAK_CVAR_ARCHIVE`：`break_cvar_save` 只写带此标志的项。为兼容现有调用方，新增 `break_cvar_save_archived`，原 `break_cvar_save` 行为不变。
  - `BREAK_CVAR_REQUIRE_RESTART`：调用新增的 `break_cvar_lock_startup(registry)` 之后修改返回 `REJECTED`；锁定前（cfg 与命令行阶段）允许修改。锁定不可撤销，`break_cvar_load` 在锁定后遇到此类项同样返回 `REJECTED` 且不改动任何值（沿用 load 的事务语义）。
- 新增 `BreakCVarDesc.help`（`const char *`，可为 NULL，最长 127 字节，注册时拷贝）。在结构体末尾追加字段；现有调用方都用指定初始化器或 `memset` 零初始化（实现时逐个核对 `break_cvar_register` 调用点），不受影响。
- 新增按名字前缀的有序枚举：`break_cvar_enumerate(registry, prefix, callback, user)`，按名字字典序回调。
- 新增 `break_cvar_format(registry, name, buffer, capacity)`：把当前值格式化成文本（bool 为 `true/false`，与 cfg 文件格式一致；`break_cvar_parse_set`（控制台赋值与 `+` 参数）也接受 `1/0`，`break_cvar_load` 读 cfg 时只接受 `true/false`；float 用最短可往返表示），供 `name` 查询与补全显示使用。

### 4.3 命令注册表与执行器（`break_console.h`）

- `BreakConsole` 持有一个 `BreakCVarRegistry *`（借用，调用方负责其生命周期）和一张命令表。
- 命令：名字（规则与 CVar 名相同，两者共享命名空间，重名注册返回 `REJECTED`）、回调 `BreakConsoleStatus (*)(BreakConsole *, u32 argc, const char *const *argv, void *user)`、帮助文本、`CHEAT` 标志。上限 128 个命令。
- 输出：执行器不直接打印，经调用方注册的输出回调 `void (*)(const char *line, void *user)` 逐行送出（每行最多 255 字节，超长截断并以 `...` 结尾）。
- 内置命令：
  - `set <name> <value>`；`<name> <value>` 是它的简写。
  - `<name>`：输出 `name = value`。
  - `reset <name>`：恢复默认值。
  - `find <prefix>`：列出匹配的 CVar 与命令，最多 64 行，多出部分只输出数量。
  - `help [name]`：无参数时列出全部命令；有参数时输出该 CVar 或命令的帮助、类型、范围、标志。
  - `exec <path>`：逐行执行文件。
  - `echo <text...>`。
- 分词：空白分隔；双引号包住含空白的参数，`\"` 与 `\\` 为转义；`//` 与 `#` 开始的注释结束整行，其后 `;` 分隔的命令也不执行（引号内除外；出现在参数中间时同样生效，例如 `a//b` 只得到 `a`，需要保留时加引号）。一行内 `;` 分隔多条命令（引号内的 `;` 不分隔）。单行最多 1024 字节、32 个参数。
- `exec`：
  - 文件最大 64 KiB，内容必须是合法 UTF-8；开头的 UTF-8 BOM 被跳过。
  - 嵌套深度上限 8；对正在执行的文件再次 `exec`（按规范化后的路径比较）返回 `REJECTED`，用于检测环。
  - 一行失败不终止整个文件；结束时汇总失败行数，第一个失败行号写进输出。整个 exec 的返回值为最坏的一条状态。
- 状态码 `BreakConsoleStatus`：`OK / INVALID / OVERLOAD / REJECTED / FAILED / NOT_FOUND`。`NOT_FOUND` 表示未知的命令或 CVar。CVar 层的状态按名一一映射。
- 补全：`break_console_complete(console, prefix, out, capacity, &count)` 返回 CVar 名与命令名中以 prefix 开头的、按字典序排列的前 `capacity` 个候选，`count` 为总匹配数；另提供 `break_console_common_prefix` 给 Tab 补全用。
- 权限：控制台带一个 `allow_cheat` 开关（默认 false）。`CHEAT` 的 CVar 与命令在关闭时返回 `REJECTED`。
- 线程：所有接口只在 owner 线程同步调用，不加锁；执行路径只用固定大小的栈/对象内缓冲，不做堆分配（`exec` 读文件除外，读完即释放）。

### 4.4 命令行

- `break_console_apply_args(console, argc, argv, &consumed_mask)`：从左到右扫描，处理 `+<name>=<value>`、`+<name> <value>`（下一个参数作值）和 `+exec <path>`；其他参数原样保留给调用方。
- 解析或执行失败时返回第一个失败参数的下标，调用方据此报错并以非零码退出。

### 4.5 `core_app` 接线

- 启动顺序：创建 CVar 注册表与控制台 → 注册 `core_app` 的 CVar → 执行 `--config <path>`（新增，可选）→ 应用命令行 `+` 参数 → `break_cvar_lock_startup` → 把 CVar 值写入 `CoreAppConfig` → 原有初始化。
- 首批 CVar：只覆盖已有的少量运行参数，名字采用 `app.*`、`net.*` 前缀，例如：
  - `app.max_frames`：对应 `--frames`。
  - `app.fixed_step`：对应现有的 fixed_step 开关，标志 `REQUIRE_RESTART`。
  - `net.poll_ms`：对应 `--net-poll-ms`，范围 0..100。与 `--net-poll-ms` 一样需要 `--network`：锁定后值不等于默认值即视为给出了网络参数。

  同一参数同时由 `--xxx` 和 `+` 给出时，以命令行中位置靠后的为准。查找 `--config` 的预扫描跳过带独立值的选项与 `+name`/`+exec` 的值，所以 `--scenario --config` 中的 `--config` 是场景路径。原有 `--xxx` 参数全部保留，帮助文本加入 `--config` 与 `+name=value` 说明。
- 运行中不提供控制台输入通道（没有终端控制台 UI，属于后续）；`core_app` 在启动日志中输出一行 `event=console cvars=N commands=M config=<path|none>`，供进程测试断言。

### 4.6 `editor` 接线

- 编辑器 shell 创建一个控制台，注册：`editor.*` 下少量现有设置（例如视口网格显示、相机速度，按实现时可安全读写的字段选取）与一个 `scene.save` 命令，后者调用现有保存逻辑。
- 底部控制台区域在现有 Lua 输入框旁增加“命令”输入框（`my_edit`）：Enter 执行，输出与错误写进共享 `console_ring`，前缀 `> `；Tab 用 `break_console_common_prefix` 补全，多个候选时把前 8 个写进控制台环；历史最多 32 条，Up/Down 浏览，与 Lua 控制台历史一致。
- 所有新文字经 `break_editor_tr`，en-US 与 zh-CN 同时提供。

## 5. 测试（先写失败测试，再实现）

- `test_break_console`（新，C）：
  - 命令注册：上限、重名、与 CVar 同名冲突。
  - 分词：引号、转义、注释、`;`、长度与参数个数上限。
  - 内置命令：`set`、`reset`、`find`、`help`、`echo`。
  - `exec`：嵌套深度上限、环检测、错误行号汇总、非 UTF-8 拒绝、文件过大。
  - 补全排序、截断与公共前缀。
  - `allow_cheat` 与 `CHEAT` 标志；`REQUIRE_RESTART` 在锁定前后的行为。
  - 命令行 `+` 解析与失败下标。
  - 输出回调的截断。
- `test_break_cvar`：新增 `ARCHIVE` / `save_archived`、`help`、`enumerate`、`format` 用例；原有用例不改，必须继续通过。
- `core_app` 进程测试：`+app.max_frames=3` 使进程跑 3 帧后退出并输出 `event=console`；`--config` 文件生效；未知 `+name` 与非法值以非零码退出且 stderr 带参数下标；`--frames` 与 `+app.max_frames` 同时出现时位置靠后的生效。
- `test_editor_shell`：命令输入执行 `find` 与 `set` 后结果出现在控制台环；Tab 补全；历史浏览。
- 目标契约：`break_console` 在 `BREAK_ENABLE_CRYPTO=OFF` 下生成；`core_app` 与 `editor` 链接它；`engine`、`engine_demo`、`dxx_break` 不链接它；`break_system` 的现有契约测试继续通过。
- 验证：普通 Debug 全量 ctest；ASan+UBSan 与 TSan 树的 focused 目标；`zig cc -target x86_64-windows-gnu -Werror` 编译 `break_console.c` 与 `break_cvar.c`；命名契约；原生 CI（经一次性验证分支）。

## 6. 不在本项目范围

- 日志 sink、计时器、内存统计、VFS、规格预设（子项目 2–6）。
- `core_app` 运行中的终端控制台（CrySystem 的 `UnixConsole`）与远程控制台命令通道。
- CVar 组（CrySystem 的 `sys_spec_*` 分组），留给子项目 6。
- 把 `core_app` 全部 `--xxx` 参数迁移成 CVar：本项目只迁少量示范参数，避免一次性改动所有进程测试。

## 7. 假设（自动模式下未经用户确认的默认决定）

- 子项目拆分与顺序如第 1 节；第一个做控制台核心。
- 采用第 3 节的推荐方案。
- `core_app` 首批只迁 `app.max_frames`、`app.fixed_step`、`net.poll_ms` 三个参数；编辑器首批 CVar 在实现时从可安全读写的设置中选取，不超过 5 个。
- 命名使用 `break_console` / `BreakConsole*`，符合仓库现有 `break_*` 前缀与 Google C 风格，并通过仓库命名契约（`test_repo_naming_contract`）。
