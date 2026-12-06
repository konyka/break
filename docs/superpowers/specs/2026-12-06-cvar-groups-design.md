# CVar 组（CrySystem 补齐 · 子项目 9）设计

## 1. 背景与目标

CrySystem 的 `CXConsoleVariableCVarGroup`（`XConsoleVariable.cpp`）是一个整数 CVar。启动时从 `Config/CVarGroups/*.cfg` 读入，文件名就是 CVar 名（如 `sys_spec_shadows`）。文件格式：

```
[default]
=3            ; 组本身的默认值
e_shadows=1
e_gsm_lods_num=5

[1]
e_gsm_lods_num=3

[2]
...
```

把组设成 N 时，先写入 `[N]` 段的每一项，再写入 `[default]` 中 `[N]` 没覆盖的项。`GetRealIVal` 反查当前其他 CVar 的值对应哪个等级，都不匹配时返回 -1。`[N]` 段里出现 `[default]` 没有的 key 时报错。

Break 现状：`break_cvar` 注册表与 `break_console` 已经完成（子项目 1），但没有“一个值切换一组设置”的机制。编辑器视口的网格、统计、线框、吸附四个开关只能通过菜单、快捷键或命令面板逐个切换，控制台里也没有对应的 CVar。

**目标**：实现 CVar 组，生产使用方是编辑器控制台：把四个视口开关注册为 CVar，再加一个从资源文件读入的组 `view.preset`，在控制台里一条命令切换整套视口状态。

## 2. 组件

### 2.1 `break_cvar_group`（`engine/src/system/break_cvar_group.{h,c}`，编进 `break_console`）

文件格式沿用 `.cfg` 的值规则：

```
# comment
[default]
= 1
view.grid = true
view.stats = true

[0]
view.grid = false

[2]
view.wireframe = true
```

- 段名是 `default` 或 0..15 的十进制等级。`[default]` 必须出现且在最前。
- `= N` 只能出现在 `[default]` 中，给出组的初始值，省略时为 `[default]` 之后出现的最小等级。
- key 必须是注册表里已有的 CVar，等级段里的 key 必须也出现在 `[default]`。同一段里 key 重复、等级重复、未知段名、值按目标 CVar 类型解析失败，都会使整个文件被拒绝，错误写成 `line N: 原因`。
- 文件最大 16 KiB，每组最多 32 个 key、16 个等级。

实现时为了在不改值的情况下比较和校验，`break_cvar` 新增 `break_cvar_check_text(registry, name, text, &matches)`：按 `parse_set` 的规则解析并做类型与范围检查，返回是否已等于该值。

```c
typedef struct BreakCVarGroupSet BreakCVarGroupSet;

BreakCVarGroupSet *break_cvar_group_set_create(BreakCVarRegistry *cvars);   /* 借用 cvars */
void break_cvar_group_set_destroy(BreakCVarGroupSet *groups);

/* flags: 0 或 BREAK_CVAR_GROUP_KEEP_MEMBERS */
BreakCVarStatus break_cvar_group_load(BreakCVarGroupSet *groups, const char *name,
                                      const char *path, u32 flags, char *error, usize error_capacity);
BreakCVarStatus break_cvar_group_load_memory(BreakCVarGroupSet *groups, const char *name,
                                             const char *text, usize size, u32 flags,
                                             char *error, usize error_capacity);
BreakCVarStatus break_cvar_group_apply_pending(BreakCVarGroupSet *groups);
BreakCVarStatus break_cvar_group_apply(BreakCVarGroupSet *groups, const char *name);
i32 break_cvar_group_real_level(const BreakCVarGroupSet *groups, const char *name);
u32 break_cvar_group_count(const BreakCVarGroupSet *groups);
const char *break_cvar_group_name(const BreakCVarGroupSet *groups, u32 index);
```

- 应用方式：组 CVar 注册时带 `changed` 回调。`break_cvar` 在回调期间不允许修改注册表（`notifying` 标志），所以回调只记下“待应用”，真正的写入由 `break_cvar_group_apply_pending(groups)` 完成。使用方在 `break_cvar_set` 返回后调用它；控制台输入则在 `break_console` 的语句钩子里调用（见 2.2）。
- 写入时对每个成员调用 `break_cvar_parse_set`。某一项失败（如成员被设为 READONLY）时继续写其余项，返回第一个错误。
- 组的值不在等级范围内时由 `break_cvar` 的 INT 范围检查拒绝。等级之间可以有空缺；值落在空缺上时只写 `[default]`。
- 只在所属线程使用，不加锁。

### 2.2 编辑器接线

- `editor_panel_console` 注册 4 个 BOOL CVar：`view.grid`、`view.stats`、`view.wireframe`、`view.snap`。每个 CVar 的 `changed` 回调经新增的 `editor_shell_set_view_toggle` 调用 shell 现有的 `shell_set_grid` 等函数，并由这个包装函数保存设置。
- 菜单、快捷键、命令面板、远程 `apply_view` 改了这些状态后，shell 回写对应 CVar，保证两边一致。回写期间要忽略 CVar 回调，避免循环。
- 组文件 `engine/assets/editor/view.preset.cfg` 定义三个等级：
  - 0 = minimal：全部关闭。
  - 1 = default：网格与统计打开，线框与吸附关闭，与编辑器默认设置相同。
  - 2 = debug：全部打开。
  
  `[default]` 写入 `= 1`。
- 控制台面板创建时（此时 shell 仍是默认状态，设置尚未应用）按 `break_editor_bundled_asset_path` 的候选位置（与字体相同）找到这个文件，用 `BREAK_CVAR_GROUP_KEEP_MEMBERS` 加载：只把组值设为成员已经匹配的等级，不写成员。随后应用保存的设置时，组值保持不变，`group.status` 的 real 列反映实际状态。
- `break_console` 新增语句钩子 `break_console_set_statement_hook`：每条语句（`;` 分隔的每一段、exec 文件的每一行）执行后调用。编辑器在钩子里调用 `break_cvar_group_apply_pending`，所以同一行后面的语句仍能覆盖组刚写入的值。
- 新增命令 `group.status`：每组输出一行 `<name> = <值> (real <real_level>)`。`group.apply <name>` 按当前等级重写成员：把组设成它已有的值不会触发回调，这条命令用来重新应用。

## 3. 测试

- `test_break_cvar_group`（C）：
  - 解析：注释、空行、`= N`、等级段、类型。
  - 拒绝：缺 `[default]`、`[default]` 不在最前、未知段、key 不在注册表、等级 key 不在 `[default]`、重复 key 或等级、值解析失败、超出上限。拒绝时不注册组，成员不变。
  - 应用：设为 N 写入 `[N]` 与 `[default]` 剩余项；空缺等级只写 `[default]`；超出范围被拒；回调期间只标记待应用。
  - `real_level`：匹配当前值、匹配其他等级、无匹配返回 -1。
  - `KEEP_MEMBERS`：加载后成员不变，组值等于 `real_level`；无匹配时组值为初始值，成员仍不变。
  - 成员 READONLY 时继续写其余项，返回第一个错误。
- `test_editor_shell`：
  - `view.grid false` 关闭网格，shell 状态与保存的设置一致。
  - 快捷键或命令面板切换网格后，`view.grid` 跟着变化。
  - `view.preset 2` 打开全部四项；`view.preset 0` 全部关闭。
  - `group.status` 的输出。
  - 启动时加载组不改变已保存的视口设置。
- 运行证据：本机编辑器 `--remote` 或测试中的控制台执行序列。

## 4. 不做

- `sys_spec_*` 的硬件上限钳制（CrySystem 用 `GetMaxConfigSpec` 限制等级）。`engine_demo` 的画质由 `spec_preset` 决定，不走 CVar。
- 目录扫描自动注册：本项只加载一个指定文件。
- `GetDetailedInfo` 式的帮助表格与 `DebugLog`。
