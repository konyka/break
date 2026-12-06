# VFS 挂载管理（CrySystem 补齐 · 子项目 5）设计

## 1. 背景与目标

CrySystem 的 `CryPak` 支持按优先级打开/关闭 pak、mod 路径、从 pak 或磁盘打开文件、CRC/MD5 校验和文件访问记录。Break 的 `engine/src/asset/vfs.{h,c}`：

- 支持目录与自定义 PAK 挂载（最多 16 个，后挂载者优先），枚举 PAK 条目，写 PAK。
- **不能卸载**：`core_app` 换关卡根目录时直接改 `app->vfs->mount_count = 0u`（`apps/core_app/core_app.c:691-697`），只在“恰好一个目录挂载”的前提下成立，绕过了 VFS 的 API。
- 没有显式优先级：顺序只取决于挂载先后，无法把 mod/补丁层插到基础资源之下或之上。
- PAK 条目没有内容校验；`verify_pak` 只能逐字节和源目录比较，不能单独校验一个已发布的 pak。

**目标**：给 VFS 加可卸载的挂载句柄与显式优先级，`core_app` 改用正式 API；PAK 格式 v2 增加每条目 CRC32，`vfs_open` 读取时校验，`packer` 写 v2，`verify_pak` 可以不依赖源目录校验一个 pak。

## 2. 组件

### 2.1 挂载句柄与优先级（`vfs.h`，只增不改）

```c
/* 0 = invalid. Ids come from a per-VFS serial counter that skips 0 and any id
 * still mounted (only possible after the counter wraps), so an unmounted id
 * stays dead until the serial comes back round to it. */
typedef u32 VFSMountId;

VFSMountId vfs_mount_dir_priority(VFS *vfs, const char *dir_path, i32 priority);
VFSMountId vfs_mount_pak_priority(VFS *vfs, const char *pak_path, i32 priority);
bool       vfs_unmount(VFS *vfs, VFSMountId id);
u32        vfs_mount_count(const VFS *vfs);
```

- 查找顺序：优先级高者先；优先级相同时后挂载者先（与现有 `vfs_mount_*` 行为一致）。
- 现有 `vfs_mount_dir`/`vfs_mount_pak` 等价于优先级 0 的挂载，返回 bool 不变。
- `vfs_unmount` 释放该挂载的 PAK 资源并压缩挂载表；旧 id 失效（序号递增，不复用仍挂载的 id）。
- 线程规则沿用现状：挂载/卸载不得与 `vfs_open` 并发（`vfs.h` 已有此约定）。`core_app` 只在 IO 停止时换根（现有代码已如此）。
- 挂载表仍是内嵌数组（16 项），只是顺序按（优先级，挂载序号）保持有序。`VFS` 结构体字段 `mounts`/`mount_count` 的直接访问方（`core_app`）改用 API；其他直接访问方实现时逐个核对。

### 2.2 PAK v2：每条目 CRC32

- 格式：`VFS_PAK_VERSION` 升到 2。头部不变；条目表每项在现有 16 字节后增加 `u32 crc32`（IEEE 802.3，多项式 0xEDB88320），即 v2 条目 20 字节。名字表与数据布局不变。
- `vfs_mount_pak` 接受 v1 与 v2；v1 条目没有校验值。
- `vfs_open`：v2 条目读入数据后计算 CRC32，不匹配则返回 NULL 并计入 `vfs_crc_failures(const VFS *)` 计数，不记日志以外的副作用（`LOG_WARN` 一次，带路径）。
- `vfs_pak_write` 写 v2。`engine/tools/packer.c` 写 v2（每条目 CRC 在打包时按块计算，不需要整文件读入内存）。
- CRC32 实现：新增 `engine/src/core/crc32.{h,c}`（表驱动，`crc32_update(u32 crc, const void *data, usize size)` / `crc32_compute`），供 VFS、packer 使用；仓库里 `anim_compression.c` 与 `runtime_metrics.c` 各有私有 CRC 实现，本项目不改它们。

### 2.3 `verify_pak`

- 现有用法 `verify_pak <file.pak> <source_dir>` 不变。
- 新增 `verify_pak --self <file.pak>`：不需要源目录，逐条目读出并校验 CRC；v1 pak 报告 `no checksums (v1)` 并以 2 退出；任何条目 CRC 不符以 1 退出并列出条目名。

### 2.4 `core_app` 接线

- 关卡根目录挂载保存 `VFSMountId`；换根时 `vfs_unmount` 旧挂载再挂新根，删除直接改 `mount_count` 的代码。行为不变。

### 2.5 编辑器

- 资源浏览器列出 PAK 内容时（`editor_panel_assets.c` 的 `assets_list_pak`）显示格式版本；对 v2 pak 提供校验结果（`N entries, M checksum failures`），通过对每条目 `vfs_open` 计数实现。

## 3. 测试（先写失败测试再实现）

- `test_crc32`：已知向量（`""` → 0，`"123456789"` → 0xCBF43926），分块更新与一次计算一致。
- `test_vfs`：
  - 优先级：低优先级目录与高优先级目录有同名文件时读到高优先级；同优先级后挂载者胜；卸载高优先级后读到低优先级。
  - 卸载：旧 id 失效、重复卸载返回 false、卸载 PAK 后其文件不可读、挂满 16 个后卸载一个可再挂。
  - 现有 `vfs_mount_*` 行为不变（现有用例全部通过）。
  - v2：写出后读回成功；篡改一个数据字节后 `vfs_open` 返回 NULL、`vfs_crc_failures` 加一；v1 pak（手工构造，现有测试已有构造代码）仍可挂载读取。
  - 截断的 v2 条目表被拒绝。
- `fuzz_vfs_pak`：覆盖 v2 头部与条目表。
- `test_packer_roundtrip`：生成的 pak 是 v2，`verify_pak --self` 通过；篡改后 `--self` 以 1 退出并点名条目；v1 pak 以 2 退出。
- `core_app` 生命周期测试（换关卡根目录的场景）全部通过；新增源码契约：`core_app.c` 不再直接写 `mount_count`。
- `test_editor_shell`：列出 v2 pak 时显示版本与校验结果。
- 验证：普通 Debug 全量、ASan+UBSan（`test_vfs`、`test_crc32`、fuzz smoke）、zig Windows 交叉编译 `vfs.c`/`crc32.c`/`packer.c`/`verify_pak.c`、命名契约、原生 CI（Windows lane 跑 `test_packer_roundtrip` 与 `test_vfs`）。

## 4. 不在范围

压缩（需要新依赖）、加密与签名（签名已由 `break_update` 的 manifest 负责）、目录通配枚举、文件访问记录、关卡缓存 pak 预加载。

## 5. 假设（自动模式下的默认决定）

- PAK 升级为 v2 而不是另开格式；v1 继续可读，`packer` 只写 v2。
- CRC32 用于发现损坏，不是安全校验；安全性由更新系统的签名 manifest 负责，文档写明。
- 优先级为 `i32`，默认 0；挂载表上限仍为 16。
