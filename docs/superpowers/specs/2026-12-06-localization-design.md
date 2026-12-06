# 本地化字符串表（CrySystem 补齐 · 子项目 8）设计

## 1. 背景与目标

CrySystem 的 `CLocalizedStringsManager`（`LocalizedStringManager.cpp`，1744 行）从 Excel XML 表格加载多语言字符串。主要接口：`SetLanguage`、`LocalizeLabel("@key")`、`LocalizeString`（把文本里每个 `@key` 替换成译文）、`GetEnglishString`、`FormatStringMessage`（`%1`..`%4` 位置参数）、`LocalizeDuration`。缺失的 key 原样返回。

Break 现状：
- 编辑器有 `editor_i18n`：key 是编译期枚举，en-US/zh-CN 两张表编进二进制。它适合编辑器自身的界面，但运行时内容无法使用，也不能不重新编译就增加语言。
- `engine_demo` 的设置面板（`main.c` 里的 `imui_*` 调用）全部是硬编码英文。

**目标**：提供一个运行时字符串表，从内存或磁盘文件加载按语言分的 UTF-8 文本文件，支持语言切换、缺失回退、`@key` 文本替换和位置参数。生产使用方是 `engine_demo` 的设置面板：用 `BREAK_LANG` 选择语言，在中文下使用仓库里已有的 Noto Sans SC 字体。

## 2. 组件

### 2.1 文件格式（`*.strings`）

```
# comment
break-strings 1
lang zh-CN
settings.title = 设置（按 ` 关闭）
settings.vsync = 垂直同步
greeting.fmt = 你好，%1！已用时 %2
```

- 开头可以有 UTF-8 BOM。第一条非注释行必须是 `break-strings 1`，第二条必须是 `lang <标签>`（`lang` 后可以是空格或制表符）。标签 1..15 字节，取自 `[A-Za-z0-9-]`。
- 其余每行是 `key = value`。key 取自 `[a-z0-9._]`，1..63 字节。value 去掉首尾空格，转义只有 `\n`、`\\`、`\t`。`#` 开头的行是注释，空行忽略，接受 `\r\n` 换行。
- 文件最大 256 KiB，每种语言最多 1024 条，value 解码后最长 1023 字节，必须是合法 UTF-8。
- 下面几种情况整个文件拒绝加载：key 重复、头部缺失、未知转义、非法 UTF-8、超出上述限制。拒绝时已加载的状态不变。

### 2.2 `localization`（`engine/src/core/localization.{h,c}`，编进 `engine`）

```c
typedef struct Localization Localization;

Localization *localization_create(void);
void localization_destroy(Localization *loc);

/* 解析并加入（或替换）一种语言；失败时不改动已有状态。 */
LocalizationStatus localization_load_memory(Localization *loc, const char *bytes, usize size,
                                            char *error, usize error_capacity);
LocalizationStatus localization_load_file(Localization *loc, const char *path,
                                          char *error, usize error_capacity);

bool localization_set_language(Localization *loc, const char *tag);   /* 未加载的标签返回 false */
const char *localization_language(const Localization *loc);           /* 未设置时为 "" */
bool localization_set_fallback(Localization *loc, const char *tag);   /* 默认 "en-US" */

/* 先查当前语言，再查回退语言；都没有时返回 key 本身并计入 missing_count，
 * 所以 loc 不是 const。返回的指针在下一次 load、destroy 之前有效。 */
const char *localization_get(Localization *loc, const char *key);
bool localization_has(const Localization *loc, const char *key);       /* 只查当前语言 */

/* 把文本中每个 @key（key 字符集同上）替换为译文，找不到的保留 "@key"；"@@" 输出 "@"。
 * 输出总是以 NUL 结尾，截断时不会切断 UTF-8 字符，并返回 false。 */
bool localization_expand(Localization *loc, const char *text, char *out, usize capacity);

/* 把 %1..%9 替换为 args[0..8]；"%%" 输出 "%"；超出 arg_count 的编号原样保留。 */
bool localization_format(const char *pattern, const char *const *args, u32 arg_count,
                         char *out, usize capacity);

u32 localization_missing_count(const Localization *loc);   /* get 回退到 key 的次数 */
```

- `LocalizationStatus`：`OK`、`INVALID`（参数）、`PARSE`（格式，`error` 中写 `line N: 原因`）、`IO`、`LIMIT`。
- 最多 8 种语言。同一标签再次加载时整体替换原有内容。
- key 查找用排序数组加二分。value 与 key 存在每种语言自己的一块连续内存里。
- 只在所属线程使用，不加锁。

### 2.3 `engine_demo` 接线

- 新增资源 `engine/assets/strings/en-US.strings`、`zh-CN.strings`，覆盖设置面板的全部文字：标题、两个分组、VSync、Wireframe、两个太阳角度、三档 FXAA、SSAO。
- 启动时，`main.c` 用 `localization_load_file` 按工作目录相对路径读入 `assets/strings/` 下这两个文件（不经 VFS），回退语言用默认的 `en-US`，再按 `BREAK_LANG` 选择语言；未设置时为 `en-US`。语言非法或未加载时写一条 `LOG_WARN`，保持当前语言（英文表也没加载时注明标签会显示 key）。随后输出一行 `lang: current=<标签> fallback=en-US keys=<条数>`。
- 设置面板的每个标签改为 `localization_get(loc, "settings.xxx")`。字符串表加载失败时 `get` 返回 key，面板显示 key，用户能看出问题所在。
- 语言为 zh-CN 时，面板字体改成一条回退链：LiberationSans 在前，`assets/fonts/NotoSansSC-VF.ttf` 在后。`ui/imgui.h` 新增 `font_renderer_init_fonts` 与 `imui_font_create`（每个路径都用 stb_truetype 加载，失败的跳过，再用 `my_font_create_chain_from_fonts` 组成回退链，因此 Latin 字形与单字体时一致），`font_renderer_init` 改为调用它。英文时仍只加载 LiberationSans。
- 新增 `BREAK_SETTINGS=1`：启动时打开设置面板，供脚本截图。面板打开时手动相机输入照常暂停。

## 3. 测试

- `test_localization`（C）：
  - 解析：头部、注释、`\r\n`、转义、首尾空格、空值。
  - 拒绝：key 重复、key 含非法字符、未知转义、非法 UTF-8、超长 value、超出条数、超大文件、缺少头部。拒绝后原有语言仍然可用。
  - 查找：当前语言、回退语言、缺失时返回 key 并计数。
  - 同一语言重新加载后整体替换。`set_language` 对未加载的标签返回 false。
  - `expand`：`@key` 后紧跟标点、`@@`、未知 key、截断。
  - `format`：`%1`..`%9`、`%%`、超出 arg_count、截断。
  - 从文件加载与 IO 错误。
  - UTF-8 BOM、`lang` 后的制表符、只有头部的文件。
  - 截断不切断 UTF-8 字符，游离的续字节不会让前面的有效内容被丢掉。
  - 加载仓库里的两个资源文件，每个 key 存在且非空。
- `test_main_localization_contract`（CMake 源码与资源合同）：两个资源文件的 key 集合一致；`main.c` 用到的每个 `settings.*` key 都在文件里，文件里的每个 `settings.*` key 都被用到；设置面板不再出现硬编码英文标签；`engine_demo_load_strings()` 在 imui 字体创建之前调用。资源文件能否真正加载、每个 key 是否非空由 `test_localization` 的资源用例检查。
- `test_imgui_compat` 新增字体链用例：只有 Liberation 时没有“设”字的字形，加上 Noto 后有；第一个路径不存在时跳过它。
- 运行证据：本机 `engine_demo` 分别在 `BREAK_LANG=zh-CN` 与默认语言下运行并截图，确认中文正常显示；`BREAK_LANG=xx` 写出警告。

## 4. 不做

- Excel XML 导入、语音与字幕字段、`@cc_` 按键名控制码、日期与时长本地化、复数规则、从右到左语言。
- 编辑器继续使用 `editor_i18n` 的编译期枚举，不迁移。
- 运行中切换语言：本项只在启动时选择。
