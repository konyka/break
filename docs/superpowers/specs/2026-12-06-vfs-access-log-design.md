# VFS 文件访问记录与按清单打包（CrySystem 补齐 · 子项目 10）设计

## 1. 背景与目标

CryPak 有 `RecordFileOpen`：开启后，进程把每次成功打开的文件写入列表。关卡流程用这份列表生成 `level.pak` 之外的关卡缓存 pak，比如 `startup` 段与 `level` 段。目的是把真正用到的文件放进一个顺序读取的包里，缩短加载时间，也能发现资源里没被引用的文件。

Break 现状：
- `vfs_open` 不留任何记录。
- `packer` 只能把整个目录或给定的文件打包，不能按列表挑选。

**目标**：
1. VFS 能记录每次成功打开的相对路径。
2. `core_app` 用 `--vfs-access-log FILE` 把一次运行打开过的路径写成清单。
3. `packer` 用 `--list FILE` 只打包清单里列出的文件。

这三步合起来，就是“运行一次 → 得到清单 → 打出只含所需文件的 pak”。关卡缓存 pak 的预加载调度不在本项。

## 2. 组件

### 2.1 VFS 访问回调（`engine/src/asset/vfs.{h,c}`）

```c
typedef enum VFSAccessSource { VFS_ACCESS_DIR = 0, VFS_ACCESS_PAK } VFSAccessSource;
typedef void (*VFSAccessFn)(const char *path, VFSAccessSource source, usize size, void *user);

/* NULL fn 关闭。装、清、暂停都会取 pak_lock，因此可以与 vfs_open 并发调用，
 * 并会等到正在执行的回调返回。 */
void vfs_set_access_log(VFS *vfs, VFSAccessFn fn, void *user);
/* 只暂停 vfs_open 的上报；vfs_note_access 照常。 */
void vfs_set_access_log_paused(VFS *vfs, bool paused);
```

- `vfs_open` 成功返回前调用回调，参数为调用方传入的相对路径、来源与文件大小。`vfs_read_all` 经由 `vfs_open`，所以也会记录。失败的打开（包括不存在、超出大小、CRC 不符）不记录。
- 异步 IO worker 会并发调用 `vfs_open`，所以回调在 `pak_lock` 下串行执行。`pak_lock` 不可重入：回调里不得再调用 `vfs_open`、`vfs_note_access`、`vfs_read_all`、`vfs_crc_failures`、`vfs_set_access_log` 或 `vfs_set_access_log_paused`。
- 后续修订（实现阶段加入，见 `docs/design/system_extensions.md` 第 11 节）：回调多带一个 `mount` 参数；新增 `vfs_set_access_log_paused`，供 `core_app` 在同步的检查点 stage 期间排除检查点自己的 `scene_N.bscn`，同时保留该 stage 直读的 lua/动画文件。

### 2.2 访问清单（`engine/src/asset/vfs_access_list.{h,c}`，编进 `engine`）

```c
typedef struct VFSAccessList VFSAccessList;
VFSAccessList *vfs_access_list_create(void);
void vfs_access_list_destroy(VFSAccessList *list);
/* 直接用作 VFSAccessFn，user 为 list。 */
void vfs_access_list_record(const char *path, VFSAccessSource source, usize size, void *user);
u32 vfs_access_list_count(const VFSAccessList *list);
/* 首次打开的顺序；同一路径只记一次，并累计打开次数。 */
const char *vfs_access_list_path(const VFSAccessList *list, u32 index);
u32 vfs_access_list_opens(const VFSAccessList *list, u32 index);
u32 vfs_access_list_dropped(const VFSAccessList *list);   /* 因超出上限或路径过长而丢弃的打开次数（不是不同路径数） */
/* 写清单：头部 "break-vfs-access 1"，每行 "<opens> <size> <dir|pak> <path>"，原子写入。 */
bool vfs_access_list_write(const VFSAccessList *list, const char *path);
```

- 最多记录 `VFS_MAX_PAK_ENTRIES`（4096）个不同路径，与一个 pak 能容纳的条目数相同。超出的路径不分配内存，每次打开都计入 `dropped`，所以 `dropped` 是丢弃的打开次数，不是丢弃的不同路径数。
- 查重使用 FNV-1a 加开放寻址，与 VFS 的 pak 表做法一致。
- 线程：由 VFS 的锁串行调用，本身不加锁。

### 2.3 `core_app`

- 新增选项 `--vfs-access-log FILE`。`core_app_run` 在 `vfs_create` 之后挂上清单，关卡销毁、VFS 销毁之前把清单写出。正常结束和回滚两种情况都写出，以便分析失败的运行。
- trace 增加一行 `COREAPPTRACE version=1 event=vfs_access files=<不同路径数> opens=<总次数> dropped=<n>`，放在 `runtime_stopped` 之前。只在给了选项时才写，所以现有 trace 比较不受影响。
- 写出失败时 `stderr` 输出一行原因，退出码不变。这份清单是诊断产物，不是运行结果。

### 2.4 `packer --list FILE`

- 用法：`packer [--list FILE] <output.pak> <input_dir_or_file> [...]`。
- 带 `--list` 时，只保留清单里出现的 pak 名，其余文件跳过。
- 清单里有、但输入里没有的路径视为错误：报出路径并中止，旧的目标文件不变。
- 清单格式与 2.2 的输出相同。只读取最后一列路径，`#` 开头的行与头部忽略。路径要通过 VFS 的相对路径安全检查（不含 `..`、不以 `/` 开头）。
- 条目在 pak 中的顺序与清单顺序一致，即首次打开的顺序，便于顺序读取。没有 `--list` 时保持原有的扫描顺序。

## 3. 测试

- `test_vfs`：
  - 回调对目录挂载与 pak 挂载各调用一次，带正确的来源与大小。
  - 失败的打开不调用。
  - `vfs_read_all` 会触发回调。
  - 设为 NULL 后不再调用。
- `test_vfs_access_list`：
  - 去重并累计次数，顺序为首次打开的顺序。
  - 超出上限计入 dropped。
  - 写出的格式正确；写入失败时返回 false。
  - 多线程经 VFS 并发打开时不丢计数（4 个线程各开 1000 次）。
- `test_core_app_target_contract`：
  - `--vfs-access-log` 写出清单，其中包含 `level.bscn` 等关卡文件。
  - trace 有 `event=vfs_access` 行。
  - 不带选项时没有这一行。
- `test_packer_roundtrip`：
  - `--list` 只打包列出的文件，顺序与清单一致，`verify_pak --self` 通过。
  - 清单里有、输入里没有的路径会让 packer 中止，旧目标不变。
  - 清单路径含 `..` 时拒绝。
- 端到端：用 `core_app` 的清单驱动 `packer --list` 打包 `assets/core_app`，再用这个 pak 作为关卡根目录运行 `core_app`。这需要 `core_app` 支持 pak 关卡根，目前不支持，所以本项不做这一步，只验证清单与 pak 的内容一致。

## 4. 不做

- 关卡缓存 pak 的预加载与 `startup`/`level` 分段。
- 记录读取偏移与时间。
- 编辑器的访问记录界面。
