# Break Engine 核心模块详解

本文档详细描述 Break Engine 各模块的职责、核心接口、数据结构及模块间关系。引擎采用纯 C 编写（C11 标准），模块化设计，通过头文件暴露最小化接口。

---

## 1. Core 基础设施 (`engine/src/core/`)

核心模块为整个引擎提供底层原语，所有其他模块均依赖此模块。

### 1.1 类型系统 (`types.h`)

定义统一的固定宽度类型别名，避免平台差异：

```c
typedef float  f32;
typedef double f64;

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

typedef int8_t  i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;

typedef size_t    usize;
typedef ptrdiff_t isize;
```

**设计意图**：所有模块统一使用这些类型，保证跨平台一致性，杜绝隐式宽度假设。

### 1.2 内存管理 (`alloc.h` / `alloc.c`)

#### 三层分级分配器

| 分配器 | 用途 | 性能 |
|--------|------|------|
| **Heap Allocator** | 通用分配，包装 `malloc/free` | 冷路径，vtable 间接调用 |
| **Arena Allocator** | 帧/阶段级批量分配，线性增长 | 热路径，内联零开销 |
| **Debug Allocator** | 包装任意分配器，跟踪峰值/泄漏 | 仅调试构建 |

#### vtable 接口设计

```c
struct Alloc {
    void *(*alloc)(Alloc *self, usize size, usize align);
    void  (*free)(Alloc *self, void *ptr, usize size);
    void *(*realloc)(Alloc *self, void *ptr, usize old_size, usize new_size, usize align);
};
```

所有分配器共享此接口，可在运行时替换，支持依赖注入。

#### 类型安全宏

```c
#define alloc_new(a, T)        ((T *)(a)->alloc((a), sizeof(T), alignof(T)))
#define alloc_array(a, T, n)   ((T *)(a)->alloc((a), sizeof(T) * (n), alignof(T)))
#define alloc_free(a, p, T)    ((a)->free((a), (p), sizeof(T)))
#define alloc_free_array(a, p, T, n) ((a)->free((a), (p), sizeof(T) * (n)))
```

#### Arena 使用示例

```c
// 初始化 Arena（使用外部缓冲区，零堆分配）
u8 buffer[1024 * 1024]; // 1MB 栈/静态缓冲
Arena arena;
arena_init(&arena, buffer, sizeof(buffer));

// 通过 Alloc 接口分配
Alloc *a = &arena.base;
Vec3 *positions = alloc_array(a, Vec3, 1000);

// 帧末尾一次性释放所有
arena_free_all(&arena);
```

#### 模块关系
- 被所有模块依赖
- Debug Allocator 可包装任意分配器用于泄漏检测

**单元测试：** `tests/test_alloc.c` (15 测试用例，覆盖 Heap/Arena/Debug 分配器、NULL 安全、零大小分配、重分配)

覆盖：Heap alloc/free/realloc/alignment、Arena basic/free_all/overflow/alignment/realloc、DebugAlloc 跟踪。

### 1.3 日志系统 (`log.h` / `log.c`)

#### 6 级日志

```c
typedef enum {
    LOG_TRACE,  // 最详细追踪信息
    LOG_DEBUG,  // 调试信息
    LOG_INFO,   // 常规运行信息
    LOG_WARN,   // 非致命警告
    LOG_ERROR,  // 可恢复错误
    LOG_FATAL,  // 不可恢复，通常触发退出
} LogLevel;
```

#### 基于文件行号的宏封装

```c
// 自动注入 __FILE__ 和 __LINE__
#define LOG_TRACE(...) log_write(LOG_TRACE, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_DEBUG(...) log_write(LOG_DEBUG, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_INFO(...)  log_write(LOG_INFO,  __FILE__, __LINE__, __VA_ARGS__)
#define LOG_WARN(...)  log_write(LOG_WARN,  __FILE__, __LINE__, __VA_ARGS__)
#define LOG_ERROR(...) log_write(LOG_ERROR, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_FATAL(...) log_write(LOG_FATAL, __FILE__, __LINE__, __VA_ARGS__)
```

#### 核心 API

```c
void log_set_level(LogLevel level);  // 设置最低输出级别（默认 LOG_INFO）
void log_write(LogLevel level, const char *file, int line, const char *fmt, ...);
```

#### 模块关系
- 被所有模块使用
- 依赖 Core 类型系统

### 1.4 其他核心组件

| 文件 | 职责 |
|------|------|
| `profiler.h/c` | 作用域性能计时器，基于 `time_microseconds()`；Chrome trace 导出仅在写入和关闭均成功后报告成功 |

**单元测试：** `tests/test_profiler.c` (13 测试用例，覆盖初始化状态、启用/禁用、帧环形缓冲区、溢出环绕、region push/pop、region 溢出钳制、空 pop 安全、计时验证)
| `string.h/c` | 安全字符串操作（copy、format、hash） |

**单元测试：** `tests/test_string.c` (19 测试用例)

覆盖：Str 构造/比较/切片/查找/哈希/复制。
| `assert.h/c` | 条件断言，失败时输出文件/行号并中止 |

---

## 2. Platform 平台抽象层 (`engine/src/platform/`)

将操作系统差异封装在统一接口之后，使上层模块无需关心底层平台细节。

### 2.1 平台接口设计 (`platform.h`)

```c
typedef struct {
    u32 width;
    u32 height;
    const char *title;
} PlatformConfig;

typedef enum {
    PLATFORM_EVENT_NONE,
    PLATFORM_EVENT_QUIT,
} PlatformEventResult;

Platform           *platform_create(const PlatformConfig *cfg);
void                platform_destroy(Platform *p);
PlatformEventResult platform_poll(Platform *p);
InputState         *platform_input(Platform *p);
void               *platform_window_native(Platform *p);   // OpenGL/EGL 目标
void               *platform_display_native(Platform *p);  // 原生显示连接
void               *platform_surface_native(Platform *p);  // Vulkan WSI 目标
void                platform_get_size(Platform *p, u32 *w, u32 *h);
void                platform_toggle_fullscreen(Platform *p);

/* 鼠标控制 */
void                platform_mouse_capture(Platform *p, bool capture);
void                platform_mouse_set_visible(Platform *p, bool visible);
void                platform_mouse_set_relative(Platform *p, bool relative);

/* 高 DPI 与多显示器 */
f32                 platform_get_dpi(Platform *p);
i32                 platform_get_scale_factor(Platform *p);
u32                 platform_get_monitor_count(Platform *p);
bool                platform_get_monitor_info(Platform *p, u32 index, MonitorInfo *out);
```

**设计意图**：三个 native 接口返回 `void*`，由对应 RHI 后端转换为具体类型。
`platform_window_native` 专用于 OpenGL/EGL（Wayland 返回 `wl_egl_window*`），
`platform_surface_native` 专用于 Vulkan WSI（Wayland 返回 `wl_surface*`）；两者不能
互换。Win32 返回 `HWND`/`HINSTANCE`，Cocoa 的两个窗口目标都返回 `CAMetalLayer*`。

`platform_config_valid()` 是所有平台创建路径的统一前置契约：配置、标题必须非空，标题
必须是合法 UTF-8 且包含 NUL 在内不超过 `PLATFORM_MAX_WINDOW_TITLE_BYTES`（4096 字节），
宽高必须为非零且不超过 `PLATFORM_MAX_WINDOW_DIMENSION`（16384）。
各 backend 在调用 Wayland/Win32/Cocoa 原生 API 之前执行该检查，避免把非法输入
带入平台库。标题校验按字符串已知长度逐字节检查剩余 continuation byte，截断序列、
非法 lead、overlong、surrogate 和超出 Unicode 上限的码点均拒绝；因此 malformed UTF-8
不会触发越界读取。调用方仍须提供以 NUL 结尾的 C 字符串，这是该 API 的输入边界。

IME 文本事件统一从 `platform_poll_text` 取出。常见文本使用 64 字节内联存储，长文本
由事件拥有动态 UTF-8 缓冲；消费方必须调用 `platform_text_event_destroy`。单事件上限
为 16 MiB，队列总 payload 上限为 32 MiB、事件数上限为 4096，超限时非阻塞丢弃，
相邻 preedit 更新合并。Break PAL 的 `run()` 不是阻塞 OS 主循环；嵌入式宿主必须每帧
先调用 `platform_poll`，再调用 UI pump 和 RHI frame 生命周期。

### 2.2 输入系统 (`input.h` / `input.c`)

```c
#define INPUT_MAX_KEYS        512
#define INPUT_MAX_PADS    4
#define INPUT_MAX_AXES        6
#define INPUT_MAX_PAD_BUTTONS 16

/* 鼠标按键（复用 keys[] 数组槽位）*/
#define INPUT_MOUSE_LEFT    300
#define INPUT_MOUSE_RIGHT   301
#define INPUT_MOUSE_MIDDLE  302
#define INPUT_MOUSE_4       303  /* 侧键后退 */
#define INPUT_MOUSE_5       304  /* 侧键前进 */

typedef struct {
    f32  axes[INPUT_MAX_AXES];           /* 归一化 -1.0 ~ 1.0 */
    u8   buttons[INPUT_MAX_PAD_BUTTONS]; /* bit0=当前, bit1=上帧 */
    bool connected;
    char name[128];
} PadState;

typedef struct {
    u8  keys[INPUT_MAX_KEYS];      // 512 键位状态（bit0=当前, bit1=上帧）
    f32 mouse_x, mouse_y;          // 鼠标绝对位置
    f32 mouse_dx, mouse_dy;        // 鼠标帧间偏移
    f32 scroll_dx, scroll_dy;      // 滚轮偏移
    u64 frame_number;              // 当前帧号
    PadState pads[INPUT_MAX_PADS];
} InputState;
```

#### 便捷查询宏

```c
#define input_key_down(s, k)     ((s)->keys[(k)] & 1)       // 当前按下
#define input_key_pressed(s, k)  (((s)->keys[(k)] & 3) == 3) // 本帧刚按下
#define input_key_released(s, k) (((s)->keys[(k)] & 3) == 1) // 本帧刚释放

#define input_pad_button_down(s, p, b)     ((s)->pads[(p)].buttons[(b)] & 1)
#define input_pad_button_pressed(s, p, b)  (((s)->pads[(p)].buttons[(b)] & 3) == 3)
```

#### 手柄轴与按键常量

按键：`PAD_BTN_SOUTH/EAST/WEST/NORTH`、`LB/RB`、`BACK/START/GUIDE`、`LSTICK/RSTICK`、`DPAD_UP/DOWN/LEFT/RIGHT`。
轴：`PAD_AXIS_LEFT_X/Y`、`RIGHT_X/Y`、`LTRIGGER`、`RTRIGGER`。

### 2.3 时间系统 (`time.h` / `time.c`)

```c
void  time_init(void);                  // 初始化高精度时钟基准
f64   time_seconds(void);               // 自初始化以来的秒数
u64   time_microseconds(void);          // 微秒级时间戳
f64   time_delta_since(u64 last_us);    // 计算距 last_us 的秒数
void  time_sleep_us(u64 microseconds);  // 高精度休眠
```

基于 `clock_gettime(CLOCK_MONOTONIC)` 实现，精度达纳秒级。

### 2.4 文件监视 (`filewatch.h` / `filewatch.c` / `filewatch_backend.c`)

```c
#define FILEWATCH_MAX_PATH    256
#define FILEWATCH_MAX_ENTRIES 64

typedef enum {
    FW_EVENT_MODIFIED,
    FW_EVENT_CREATED,
    FW_EVENT_DELETED
} FileWatchEventType;

typedef struct {
    char path[256];
    FileWatchEventType type;
} FileWatchEvent;

typedef struct {
    FileWatchEntry entries[FILEWATCH_MAX_ENTRIES];
    u32            count;
    /* 平台句柄按编译平台选择 */
} FileWatcher;

/* 兼容 API：单文件/单目录监视（回调风格） */
void filewatch_init(FileWatcher *fw);
void filewatch_shutdown(FileWatcher *fw);
void filewatch_add(FileWatcher *fw, const char *path,
                   void (*callback)(const char *path, void *user), void *user);
void filewatch_poll(FileWatcher *fw);

/* 增强 API：递归目录监视 + 结构化事件 */
FileWatch *filewatch_create_dir(const char *dir_path);
bool filewatch_poll_event(FileWatch *fw, FileWatchEvent *out_event);
void filewatch_destroy(FileWatch *fw);
```

- **Linux**: 基于 `inotify` 内核子系统，支持递归挂载子目录与新建目录的自动追加监视；事件解析为 MODIFIED/CREATED/DELETED 三类，环形队列消费。
- **Windows**: 基于 `ReadDirectoryChangesW`（`bWatchSubtree=TRUE`），递归监视目录树。
- **macOS**: 基于 `kqueue` 与 `FSEvents` 自适应。初始化时对目录树做有界统计：小/浅且精确事件更重要的树使用 `kqueue`（默认不超过 256 个 watch）；文件数 ≥512、深度 ≥8 或 watch 数超限时使用 `FSEvents`。任一后端初始化失败会运行期回退到另一后端。FSEvents 使用 dispatch queue 回调、互斥锁保护事件队列，并归一化绝对/相对回调路径；遇到 `MustScanSubDirs`、`UserDropped`、`KernelDropped`、`RootChanged`、`Mount`、`Unmount` 会生成全树重扫事件，避免丢事件。
- **用途**: 驱动 Shader/纹理/脚本热重载。
- **兼容性**: 增强 API 与原有回调 API 共存，已有调用方零改动。
- **路径契约**: 文件监视仅接收能完整保存于 `FILEWATCH_MAX_PATH`（256 字节含终止符）的路径；超长请求不会占用条目或创建内核监视，避免轮询截断后的其他文件。

### 2.5 窗口后端实现

窗口层通过 CMake 选项在编译时选择具体后端实现，统一暴露 `Platform *` 抽象。2.0.0 起 Wayland 是 **Linux 唯一窗口后端**；旧 `ENGINE_ENABLE_WAYLAND=OFF` 和 `MYUI_PAL=x11` 配置明确失败。

#### 2.5.1 Wayland 后端 (`window_wayland.c`)

Linux 原生窗口后端，默认通过 `ENGINE_ENABLE_WAYLAND=ON` 启用且不可关闭。实现要点：
- 核心对象：`wl_display` / `wl_compositor` / `wl_surface` / `xdg_surface` / `xdg_toplevel` / `wl_seat` / `wl_output`
- 注册表回调按需绑定 compositor、xdg_wm_base、seat、output
- XDG Shell 生命周期：`configure` 确认、`close` 退出、`ping/pong` 心跳
- 键盘：`xkbcommon` 通过 mmap 加载 keymap，处理按键事件与修饰键状态
- 指针：`motion` / `button` / `axis` 事件，侧键映射至 `INPUT_MOUSE_4/5`
- OpenGL 上下文：通过 EGL（`mesa-libEGL`）创建
- Vulkan：使用 `VK_KHR_wayland_surface` 扩展
- 协议代码：CMake 通过 `wayland-scanner` 自动从 `wayland-protocols` 生成 `xdg-shell` 客户端代码

#### 2.5.2 Win32 后端 (`window_win32.c`)

Windows 平台实现要点：
- 通过 `RegisterClassEx` + `CreateWindowEx` 创建窗口
- WGL 上下文管理（OpenGL）/ `VK_KHR_win32_surface`（Vulkan）
- 高 DPI：动态加载 `SetProcessDpiAwarenessContext` 启用 Per-Monitor V2，`WM_DPICHANGED` 中按建议矩形 `SetWindowPos` 并刷新尺寸缓存
- 鼠标：`SetCapture` + `ShowCursor` + 相对模式桩

### 2.6 手柄 (Linux: `pad_linux.c` / `pad_linux.h`)

Linux 平台基于 evdev 的手柄输入实现。

```c
bool pad_linux_init(void);
void pad_linux_poll(InputState *state);
void pad_linux_shutdown(void);
```

**特性**：
- 扫描 `/dev/input/event*`，通过 `EVIOCGBIT` 过滤具备摇杆/扳机/按键能力的设备
- 通过 `EVIOCGABS` 读取轴的最小/最大/死区，并归一化到 -1.0 ~ 1.0
- 基于 `inotify` 监听 `/dev/input` 实现热插拔（设备插入/移除自动追加/释放）
- 按键映射至统一抽象常量（XBox/SDL 风格的 `PAD_BTN_*` 与 `PAD_AXIS_*`）
- 权限/设备异常仅日志告警，不崩溃；最多支持 `INPUT_MAX_PADS = 4` 个手柄
- D-Pad 来自 `ABS_HAT0X/Y`，分解为四个独立按钮事件

#### 模块关系
- **被依赖**: Engine、RHI
- **依赖**: Core（类型、日志）

---

## 3. RHI 渲染硬件接口 (`engine/src/rhi/`)

RHI (Rendering Hardware Interface) 是对 OpenGL/Vulkan 的统一抽象，上层渲染器通过该接口操作 GPU 资源，无需关心具体图形 API。

### 3.1 句柄系统

```c
typedef struct { u32 index; u32 generation; } RHIHandle;

#define RHI_HANDLE_NULL ((RHIHandle){0, 0})
#define rhi_handle_valid(h) ((h).generation != 0)
```

**特性**：
- **代际计数（Generation）**: 资源句柄使用进程级单调代际序号；销毁后旧句柄失效，且不同设备不会生成相同的索引/代际组合
- **4096 槽位资源池**: 固定大小池分配，O(1) 创建/销毁
- **强类型别名**: `RHIBuffer`, `RHIShader`, `RHIPipeline`, `RHITexture`, `RHIFramebuffer` 等
- **统一快速失败契约**: 所有后端在创建前拒绝 NULL 设备/描述符、零尺寸、未知 usage 位和无效格式；资源句柄查询对 NULL 设备及 generation 为 0 的句柄无副作用
- **有界资源**: drawable/纹理边长上限为 `RHI_MAX_DRAWABLE_DIMENSION`（16384），mip 链最多 16 层，2D 数组最多 2048 层；不会把非法尺寸交给 GL/Vulkan API
- **运行时类型验证**: 后端的资源访问同时检查 slot type、generation 和存活状态；将 texture 传给 buffer/pipeline/cubemap API 等类型混淆会在 O(1) 内安全失败，不会把错误 payload 转换为后端对象
- **设备生命周期隔离**: 后端入口在使用 backend 状态前检查设备和 `backend_data`；销毁或未完成初始化的设备不会进入 GL/Vulkan API。句柄属于创建它的 `RHIDevice`，不能跨设备复用；进程级代际命名空间会让此类误用在 typed lookup 中失败。

### 3.2 资源类型

| 资源类型 | 句柄类型 | 描述符结构 | 主要属性 |
|----------|----------|-----------|---------|
| **Buffer** | `RHIBuffer` | `RHIBufferDesc` | usage(Vertex/Index/Uniform/Storage/Texel), size, initial_data |
| **Shader** | `RHIShader` | — | source, len, is_fragment/is_compute |
| **Pipeline** | `RHIPipeline` | `RHIPipelineDesc` | vert/frag shader, vertex_stride, 深度/混合/剔除状态 |
| **Texture** | `RHITexture` | `RHITextureDesc` | width, height, format, mip_levels, data |
| **Sampler** | `RHISampler` | `RHISamplerDesc` | min/mag filter, wrap mode (U/V/W) |

资源描述符可先通过 `rhi_buffer_desc_validate()`、`rhi_texture_desc_validate()` 和
`rhi_cubemap_desc_validate()` 做无分配、无锁校验。更新/读回接口同样拒绝 NULL 数据、零
长度和越界范围；GL 与 Vulkan 使用相同的边界语义，后端只负责执行已验证的请求。
离屏与 MRT 目标分别通过 `rhi_offscreen_fbo_desc_validate()` 和
`rhi_mrt_desc_validate()` 校验；颜色 attachment、尺寸及 attachment 数量在进入图形 API
前完成边界检查，NULL 格式数组和深度格式误用直接返回空目标。

| **Framebuffer** | `RHIFramebuffer` | — | 离屏渲染目标(color + depth) |
| **Cubemap** | `RHICubemap` | `RHICubemapDesc` | size, faces[6] |

### 3.3 命令缓冲

#### 帧生命周期

```c
RHICmdBuffer *rhi_frame_begin(RHIDevice *dev);  // 获取本帧命令缓冲
void          rhi_frame_end(RHIDevice *dev);    // 提交命令
void          rhi_present(RHIDevice *dev);      // 交换链呈现
```

帧入口遵循统一的失败安全契约：传入 `NULL` 设备时，`rhi_frame_begin()` 返回 `NULL`，
`rhi_frame_end()` 和 `rhi_present()` 无副作用，`rhi_frame_index()` 返回 0。有效设备
必须按 `begin -> command recording -> end -> present` 顺序使用；若 `begin` 返回 `NULL`，
调用方不得记录命令，也不得调用后续帧提交操作。GL、Wayland/EGL 和 Vulkan 共享该
边界行为，damage 帧接口在输入非法时退化为安全的普通全屏帧。

命令入口以当前帧设备为显式前置条件：命令句柄必须是本次 `rhi_frame_begin()` 返回的
设备绑定句柄，且对应设备仍是当前设备、帧仍处于 active 状态。在尚未成功
`rhi_frame_begin()`、切换设备、帧已结束或当前设备为空时，绑定、绘制、清除、
viewport/scissor、FBO、纹理/image、barrier 和 dispatch 命令均安全返回，绝不直接调用
后端驱动。GL 与 Vulkan 都在入口执行 O(1) 句柄/设备/帧状态检查；不分配、不加锁，也不
改变有效帧的热路径。显式设备参数的间接绘制同样要求设备是当前 active frame 的 owner。
texture/image 绑定单元限制在 `RHI_MAX_TEXTURE_UNITS`（16，编号
0..15）；GL 与 Vulkan 共享该上限，超限请求安全
丢弃，避免 GL/Vulkan 描述符语义分歧。Vulkan 的 image/texture 事务遵循“先验证设备、
句柄、单元和 mip，再挂起 render pass 并写 barrier/descriptor”的顺序；失败输入不改变
当前 pass 状态。

`rhi_device_create()` 在进入原生图形 API 前拒绝错误 backend、NULL 原生句柄、零尺寸和
超过 `RHI_MAX_DRAWABLE_DIMENSION`（16384）的 drawable。`rhi_device_resize()` 对 NULL、
零宽、零高或超限尺寸无副作用；`rhi_set_vsync()` 对 NULL 设备无副作用。有效设备的
resize 仍由各后端执行交换链/默认 framebuffer 重建。

当前 `g_current_device` 仍是进程级渲染上下文选择器，RHI 命令录制契约因此是单线程、单
active device；它不是可在多个线程或多个设备之间并行录制的同步原语。需要并行录制时，
应先设计显式 command-context/queue ownership，再扩展 ABI，不能绕过当前句柄检查。

#### 渲染命令

```c
void rhi_cmd_begin_render_pass(RHICmdBuffer *cmd);
void rhi_cmd_end_render_pass(RHICmdBuffer *cmd);
void rhi_cmd_bind_pipeline(RHICmdBuffer *cmd, RHIPipeline pipe);
void rhi_cmd_bind_vertex_buffer(RHICmdBuffer *cmd, RHIBuffer buf, usize offset);
void rhi_cmd_bind_index_buffer(RHICmdBuffer *cmd, RHIBuffer buf, usize offset);
void rhi_cmd_set_viewport(RHICmdBuffer *cmd, f32 x, f32 y, f32 w, f32 h);
void rhi_cmd_draw(RHICmdBuffer *cmd, u32 vertex_count, u32 instance_count);
void rhi_cmd_draw_indexed(RHICmdBuffer *cmd, u32 index_count, u32 instance_count);
```

#### 计算着色器

```c
RHIShader rhi_shader_create_compute(RHIDevice *dev, const char *source, usize len);
void      rhi_cmd_dispatch(RHICmdBuffer *cmd, u32 x, u32 y, u32 z);
void      rhi_cmd_bind_storage_buffer(RHICmdBuffer *cmd, RHIBuffer buf, u32 binding);
void      rhi_cmd_memory_barrier(RHICmdBuffer *cmd);
```

#### Cubemap Image Binding（IBL 计算用）

```c
/* 绑定 cubemap 单面为可写 image（用于 compute shader 写入）*/
void rhi_cmd_bind_image_cubemap_face(RHICmdBuffer *cmd, RHICubemap cm,
                                      u32 face, u32 unit, bool write_only);

/* 绑定 cubemap 采样器到计算管线（用于 compute shader 读取）*/
void rhi_cmd_bind_cubemap_sampler(RHICmdBuffer *cmd, RHICubemap cm,
                                   RHISampler sampler, u32 unit);
```

**用途**: IBL split-sum 预计算 — irradiance cubemap 和 prefilter cubemap 的逐面 compute dispatch。
- GL 后端: `glBindImageTexture` 使用 `layer` 参数选择 cubemap face
- VK 后端: cubemap 创建时包含 `VK_IMAGE_USAGE_STORAGE_BIT`，通过 per-face `VkImageView` + descriptor set 绑定

#### 材质 + IBL 纹理绑定

```c
/* 材质纹理绑定 (0-5): albedo, shadow, mr, normal, emissive, ssao */
void rhi_cmd_bind_material_textures(RHICmdBuffer *cmd,
    RHITexture albedo, RHITexture mr, RHITexture normal, RHITexture emissive,
    RHITexture shadow, RHITexture ssao, RHISampler sampler);

/* 材质 + IBL 纹理绑定 (0-5 + 7-9): 在一次调用中绑定材质和 IBL 纹理 */
void rhi_cmd_bind_material_textures_ibl(RHICmdBuffer *cmd,
    RHITexture albedo, RHITexture mr, RHITexture normal, RHITexture emissive,
    RHITexture shadow, RHITexture ssao, RHISampler sampler,
    RHITexture brdf_lut, RHICubemap irradiance_map, RHICubemap prefilter_map);
```

**设计意图**: PBR 着色器需要同时访问材质纹理和 IBL 纹理。VK 后端的描述符集是不可变绑定，因此必须在单次 `vkCmdBindDescriptorSets` 中提交所有 9 个绑定。`_ibl` 变体避免多次描述符集替换的开销。

#### GPU 性能计时

```c
RHIGPUTimer *rhi_gpu_timer_create(RHIDevice *dev);
void         rhi_gpu_timer_begin(RHIGPUTimer *t);
void         rhi_gpu_timer_end(RHIGPUTimer *t);
f64          rhi_gpu_timer_elapsed_ms(RHIGPUTimer *t);
```

### 3.4 后端实现

#### OpenGL 后端 (`rhi_gl.c`, ~1647 行)

- Wayland EGL / Win32 WGL 上下文初始化与交换链
- VAO/VBO/IBO 管理
- Uniform Buffer Object 绑定
- 纹理单元管理（最多 16 个纹理单元）
- FBO 离屏渲染（MRT 深度缓冲使用纹理 + `glBindImageTexture` 格式追踪）
- 计算着色器 (GL 4.3+)
- GPU 实例化渲染 (`glDrawArraysInstanced` / `glDrawElementsInstanced`)
- Cubemap face image binding（`glBindImageTexture` layer 参数）

#### Vulkan 后端 (`rhi_vk.c`, ~4037 行)

- Instance/Physical Device/Logical Device 创建
- 交换链（Swapchain）管理与重建
- 描述符集（Descriptor Set）布局与池（storage_image_layout + sampler_mip_layout）
- 内存屏障（Pipeline Barrier）与同步
- 命令池（Command Pool）与命令缓冲
- 动态 UBO 偏移
- 多帧飞行（Frames in Flight）
- Cubemap `VK_IMAGE_USAGE_STORAGE_BIT` + per-face `VkImageView` 懒创建
- IBL compute push constants 映射（u_roughness/u_face/u_face_size/u_mip_size）
- 截图功能（`rhi_screenshot`）

#### 模块关系
- **被依赖**: Renderer、Asset、Animation、UI
- **依赖**: Platform（原生窗口句柄）、Core

---

## 4. Math 数学库 (`engine/src/math/`)

纯数学运算库，零外部依赖（仅标准 `<math.h>`）。

### 4.1 数据结构

```c
typedef struct { f32 e[2]; }    Vec2;
typedef struct { f32 e[3]; }    Vec3;
typedef struct { f32 e[4]; }    Vec4;
typedef struct { f32 e[4][4]; } Mat4;  // 列主序 4×4 矩阵
typedef struct { f32 e[4]; }    Quat;  // 四元数 (x, y, z, w)

_Static_assert(sizeof(Vec4) == 16, "Vec4 must be 16 bytes");
_Static_assert(sizeof(Mat4) == 64, "Mat4 must be 64 bytes");
```

### 4.2 内联向量操作 (`math.h`)

高频操作内联于头文件：

```c
static inline Vec3 vec3_add(Vec3 a, Vec3 b);
static inline Vec3 vec3_sub(Vec3 a, Vec3 b);
static inline Vec3 vec3_scale(Vec3 v, f32 s);
static inline f32  vec3_dot(Vec3 a, Vec3 b);
static inline Vec3 vec3_cross(Vec3 a, Vec3 b);
static inline f32  vec3_len(Vec3 v);
static inline Vec3 vec3_normalize(Vec3 v);
```

### 4.3 矩阵操作 (`math.c`)

较复杂的矩阵运算放在 `.c` 文件中：

```c
Mat4 mat4_identity(void);
Mat4 mat4_perspective(f32 fov_rad, f32 aspect, f32 near, f32 far);
Mat4 mat4_ortho(f32 left, f32 right, f32 bottom, f32 top, f32 near, f32 far);
Mat4 mat4_lookat(Vec3 eye, Vec3 target, Vec3 up);
Mat4 mat4_mul(Mat4 a, Mat4 b);
Mat4 mat4_inverse(Mat4 m);
Mat4 mat4_translation(f32 x, f32 y, f32 z);
Mat4 mat4_scaling(f32 x, f32 y, f32 z);
Mat4 mat4_from_quat(Quat q);
```

#### 模块关系
- **被依赖**: Renderer、Physics、Animation、Audio、Asset
- **依赖**: Core 类型系统

**单元测试：** `tests/test_math.c` (36 测试用例，覆盖 Vec3/Mat4/Quat 运算、插值、归一化、零向量、奇异矩阵、四元数乘法/旋转、结合律)

---

## 5. ECS 实体组件系统 (`engine/src/ecs/`)

基于 Archetype 的实体组件系统，SoA (Structure of Arrays) 布局，高缓存命中率。

### 5.1 Archetype 存储设计

```c
#define ECS_CHUNK_SIZE     (16 * 1024)  // 16KB 块大小
#define ECS_MAX_ARCHETYPES 1024

struct Archetype {
    ArchetypeKey    key;           // 组件类型集合
    Chunk          *chunks;        // 链表头
    Chunk          *chunk_tail;    // 链表尾
    u32            *offsets;       // 各组件在块内的偏移
    u32             chunk_capacity;// 每块可容纳的实体数
    u32             entity_offset; // Entity ID 在块内的偏移
    u32             total_count;   // 总实体数
    u32             stride;        // 单实体总字节数
    ArchetypeEdge  *edges_add;     // 添加组件时的原型转移边
    ArchetypeEdge  *edges_remove;  // 移除组件时的原型转移边
};
```

**关键设计**：
- **16KB 块（Chunk）**: 对齐 L1 缓存行，链表串联
- **SoA 布局**: 同类组件连续存储，SIMD 友好
- **原型转移图（ArchetypeEdge）**: 缓存组件增删后的目标原型，避免重复查找

### 5.2 系统限制

| 限制项 | 值 |
|--------|-----|
| 最大组件类型 | 128 |
| 最大实体数 | 64K (65,536) |
| 最大原型数 | 1,024 |
| 块大小 | 16KB |

### 5.3 实体管理

```c
typedef struct {
    u32 index;
    u32 generation;
} Entity;

#define ENTITY_NULL ((Entity){0, 0})
#define entity_valid(e) ((e).generation != 0)

Entity world_create_entity(World *w);
void   world_destroy_entity(World *w, Entity e);
```

实体采用与 RHI 相同的 index + generation 模式，销毁后通过 free stack 回收槽位。

### 5.4 组件操作

```c
void  world_register_component(World *w, ComponentType id, u32 size);
void *world_add_component(World *w, Entity e, ComponentType id);
void *world_get_component(World *w, Entity e, ComponentType id);
void  world_remove_component(World *w, Entity e, ComponentType id);
```

组件 ID 必须小于 `ECS_MAX_COMPONENTS`；注册与增、取、删操作都会在访问固定
`component_sizes[128]` 表之前拒绝越界 ID，避免无效调用破坏 archetype 布局。

`world_query_cached()` 以 FNV-1a 哈希选择缓存槽，同时保存 128 位组件集合键做精确
命中确认；不同集合发生哈希碰撞时会重新构建查询，绝不会复用错误的 archetype 列表。

### 5.5 查询迭代接口

```c
// 创建查询（匹配包含指定组件集的所有原型）
Query *world_query(World *w, const ComponentType *types, u32 count);

// 迭代
QueryIter it = query_begin(q);
while (query_next(&it)) {
    Vec3 *pos = chunk_get_component(it.chunk, it.index, pos_offset, sizeof(Vec3));
    // 处理组件数据...
}
query_done(q);
```

**注意**: `chunk_get_component` 需要 `component_size` 参数用于计算正确的 SoA 偏移：`(u8 *)chunk + component_offset + index * component_size`。

### 5.6 查询过滤（Exclude / Optional）(R103)

R103 新增 Exclude/Optional 组件过滤，使用位掩码 O(1) 判定原型匹配：

```c
// 排除包含指定组件的原型（如：查询所有不含 Disabled 组件的实体）
void ecs_query_exclude(Query *q, const ComponentType *types, u32 count);

// 标记可选组件（匹配包含该组件的原型，但不排除不含的原型）
void ecs_query_optional(Query *q, const ComponentType *types, u32 count);

// 查询失效时（原型增删导致匹配列表过期）重建匹配原型列表
void ecs_query_refresh(World *w, Query *q);
```

**实现要点**：
- `Query` 结构扩展 `exclude_mask`/`optional_mask` 两个 `u64` 位域，与 `key.mask` 做位运算一次判定
- `query_matches_archetype` 逻辑：`(key.mask & q->include_mask) == q->include_mask && !(key.mask & q->exclude_mask)` + optional 修饰
- `ecs_query_refresh` 在世界新增/删除原型导致查询结果可能过期时调用，重新扫描所有原型重建匹配列表
- 典型用法：查询所有 `Position + Velocity` 且不含 `Static` 标记的实体

```c
ComponentType inc[] = { COMP_Position, COMP_Velocity };
Query *q = world_query(world, inc, 2);
ComponentType exc[] = { COMP_Static };
ecs_query_exclude(q, exc, 1);
ecs_query_refresh(world, q);
```

#### 模块关系
- **被依赖**: 应用逻辑层
- **依赖**: Core（类型、内存）

**单元测试：** `tests/test_ecs.c` (28 测试用例，覆盖实体创建/销毁/回收、generation 安全句柄、组件增删/数据完整性、并发查询、多组件迁移周期、Exclude 过滤、Optional 匹性匹配、查询刷新)

> **修复记录**: `world_query()` 原先始终使用 `queries[0]` 槽位，导致多次并发查询相互覆盖。已改为轮转槽位索引 (`query_next_slot`)，支持最多 256 个并发查询。

---

## 6. Asset 资源管理 (`engine/src/asset/`)

负责外部资源的加载、管理与热重载，连接文件系统与 RHI。

目录与 PAK 挂载路径必须完整容纳内部 `VFS_MAX_PATH`（260 字节含终止符）字段；超长路径会在打开文件或占用挂载槽位前拒绝，避免后续资源查找或诊断身份落到截断路径。每次目录 mount 查找还要求根路径与相对资源路径的完整组合容纳内部 512-byte I/O 缓冲；不能组合的高优先级 mount 会跳过并继续尝试较低优先级挂载，绝不打开截断前缀文件。

### 6.1 架构

```c
typedef struct {
    RHIDevice *device;  // GPU 资源上传目标
    VFS       *vfs;     // 虚拟文件系统
} AssetCtx;

void       asset_ctx_init(AssetCtx *ctx, RHIDevice *dev);
RHITexture asset_load_texture(AssetCtx *ctx, const char *path);
bool       asset_load_gltf(AssetCtx *ctx, const char *path, Scene *out_scene);
```

`asset_ctx_init()` 会初始化全部字段；未显式绑定 VFS 时 `vfs == NULL`，资源加载将使用普通文件路径，调用方不需要也不应预先清零 `AssetCtx`。

Mipmap 流注册会保留完整的源路径；超过内部 255 字节存储上限的路径会在登记前被拒绝，不会截断后异步读取其他文件。

异步资源加载的全部提交入口同样要求路径完整容纳于内部 256-byte（含终止符）请求记录；超长路径不会占用异步槽位或排队。

纹理热重载也保留完整的受监视源路径；超过内部 255 字节存储上限的路径会在创建 watcher 前拒绝，避免后续重载命中截断后的其他文件。初始化失败的纹理/着色器热重载对象可安全调用 shutdown，不会把零值 watcher 误当成已打开的系统描述符。着色器热重载对顶点和片段路径采用相同约束，并让 watcher 使用已校验的内部副本。glTF 外部纹理 URI 与模型目录组合后也必须完整容纳内部路径缓冲；过长组合会跳过该纹理，不会加载截断名称的其他文件。

**支持格式**：
- **模型**: glTF 2.0（通过 cgltf 解析）
- **纹理**: PNG / JPG（通过 stb_image 解码）
- **字体**: TTF（通过 stb_truetype 光栅化）

### 6.2 Scene 数据结构

```c
typedef struct {
    RHITexture albedo;
    RHITexture metallic_roughness;
    RHITexture normal_map;
    RHITexture emissive;
    float      base_color[4];
    float      metallic_factor;
    float      roughness_factor;
    float      emissive_strength;
    AlphaMode  alpha_mode;       // OPAQUE / MASK / BLEND
    float      alpha_cutoff;
} Material;

typedef struct {
    RHIBuffer vertex_buf;
    RHIBuffer index_buf;
    u32       index_count;
    u32       material_idx;
    Vec3      aabb_min, aabb_max;  // 包围盒
} Mesh;

typedef struct {
    Mat4    local_transform;
    Mat4    world_transform;
    u32     parent_index;
    u32     mesh_index;
    u32     material_idx;
    bool    has_mesh;
    bool    skinned;
} SceneNode;

typedef struct {
    Material     *materials;      u32 material_count;
    Mesh         *meshes;         u32 mesh_count;
    SkinnedMesh  *skinned_meshes; u32 skinned_mesh_count;
    SceneNode    *nodes;          u32 node_count;
    AnimClip     *anim_clips;     u32 anim_clip_count;
    u32          *joint_parents;
    Mat4         *inverse_bind;
} Scene;
```

### 6.3 场景序列化 (`scene_serial.h` / `scene_serial.c`)

场景支持二进制和 JSON 两种序列化格式，以及 prefab 实例化：

```c
/* 二进制格式 — 快速加载，用于运行时资源 */
bool scene_save_binary(const World *w, const Scene *s, const char *path);
bool scene_load_binary(World *w, Scene *s, const char *path);

/* JSON 格式 — 可读可编辑，用于编辑器/调试 */
bool scene_save_json(const World *w, const Scene *s, const char *path);
bool scene_load_json(World *w, Scene *s, const char *path);

/* Prefab 实例化 — 加载 prefab 并应用位置偏移 */
bool scene_instantiate_prefab(World *w, Scene *s, const char *path, Vec3 position);
```

二进制、JSON 与 prefab 保存仅在全部写入且 `fclose` 成功后返回成功；BSCN 与 prefab 在打开输出前均拒绝超过加载端 64 MiB 限制的完整文件，缓冲区延迟报告的 I/O 错误会向调用者返回失败，避免将不完整或不可重新加载的场景当作已持久化数据。

**特性**：
- JSON 反序列化支持 materials、meshes、skinned_meshes、nodes、anim_clips 全字段解析
- `scene_instantiate_prefab` 加载后自动对新节点应用 `position` 偏移（修改 `local_transform` 平移列）
- 二进制格式与 JSON 格式数据对称，保证 save/load 往返一致性
- 二进制与 JSON 导入及导出都限制为最多 64K `SceneNode`；BSCN 保存器在打开目标文件前以 `u64` 汇总完整格式大小、JSON 保存器在内存文档构造完成后检查实际字节数，二者都拒绝超过加载端 64 MiB 输入上限的输出，且拒绝超额图或计数非零但存储为空的场景。资源清单同样拒绝计数非零但 `meshes`/`materials` 存储为空、超过固定 256 个不同材质纹理句柄或资源条目总数 `u32` 溢出的场景，避免崩溃、静默丢失纹理引用或成功写出随后必被加载器拒绝的文件；JSON 导入仍在扩容 staging 数组前拒绝超额节点，避免紧凑恶意文档造成无界堆增长
- BSCN 资源内联描述符与场景节点矩阵的全部浮点在保存与加载时均要求有限；二进制或 JSON 节点矩阵中出现 NaN/Inf 会在写出或载入时拒绝整个候选并保留既有 `Scene`，包括调用方不请求节点输出而仅丢弃节点时，避免污染渲染变换与资源边界计算或让格式有效性依赖输出目标。BSCN probe/load 在任何解析前校验全部 chunk payload 均位于 chunk table 之后、处于文件范围内且彼此不重叠；`ENTITIES`、`COMPONENTS`、`RESOURCES`、`SCENE_NODES` 各只能出现一次，已解析的四类 chunk 必须精确消费各自完整 payload，不能把未解释尾部当作有效格式；未知/HIERARCHY chunk 仍为前向或历史兼容而整体跳过，但也不能重解释表字节。BSCN 实体 generation 与 JSON 中显式的 `gen` 均必须非零，避免把无效句柄静默替换成新建实体的 generation；保存的 generation 仅在严格大于新建实体当前 generation 时才恢复（空 World 中即原值往返），否则保留新建值，使载入非空 World（`scene_instantiate_prefab`、向活动 World 加载）时不会让已销毁实体的旧句柄重新生效；v1 资源 flags 仅允许内联描述符的 bit 0，节点 flags 仅允许 `has_mesh`/`skinned` 的低两位；JSON 节点完整保存 BSCN 对称的 parent、mesh、material、skin_mesh、flags 与 local，显式空 `nodes` 数组也会替换既有图为零节点，已知键按 JSON 解码后的字符匹配以防 `\\uXXXX` 逃逸重复字段限制，组件 `data` 只可位于决定其 hex 长度的 `size` 之后，且 v1 组件记录必须含 `type`、`size`、`data` 三元组；安装本地兼容组件失败（如 ECS archetype 已达容量）会拒绝整个候选而不会静默丢弃 payload。顶层的 `version`、`entities`、`nodes`、实体内的 `gen`、`components`、组件内的 `type`、`size`、`data` 与节点内这些字段均最多出现一次，所有对象成员与节点数组元素必须以一个非尾随逗号分隔，未知字段的标量值必须是标准 JSON number、boolean 或 null，未知字符串必须使用合法 JSON 转义，未知复合值以固定 256 层非递归状态机验证嵌套 `{}`/`[]` 及其对象/数组语法，根对象结束后只允许空白而不能忽略追加值，缺失旧字段仍保留兼容默认值。每个 `ENTITIES` archetype key 中本版本可表示的 128 个组件 ID 均只能出现一次；JSON 的每个实体 `components` 数组同样至多 128 项，所有完整 `u32` 类型 ID（包括未知 ID）只能出现一次。`COMPONENTS` chunk 的类型记录数最多为 `ECS_MAX_COMPONENTS`，所有完整 `u32` 类型 ID（包括未知 ID）均只能出现一次，并在进入记录循环前校验固定头部字节数；每个类型记录的保存实体索引都必须唯一，即使类型未知或尺寸不匹配而被兼容跳过也不例外。已知且尺寸匹配的每个实例还必须对应实体 archetype 已声明的组件，不能由组件块隐式改变实体结构。对这种本地兼容类型，`ENTITIES` 声明与 `COMPONENTS` 实例必须构成一一对应：类型记录不能缺失、实例数必须精确相等；不同尺寸的同 ID 记录仍整体跳过以保持前向兼容。每种类型的实例数不得超过保存实体数且其索引/payload 最小字节数须完整可容纳，每个实例还必须引用 `ENTITIES` chunk 中的有效索引，拒绝不可能由写入端产生的膨胀、悬空或重复 owner 记录。对应检查仅在显式加载时执行，使用固定的 128 项声明计数、128 项类型列表和每类型复用的 64K 位实体位图；额外工作为 O(类型记录数平方 + 类型记录数 * 1024 + 实例数)，上限为 8,128 次类型比较，无堆分配或帧内成本

### 6.4 VFS 虚拟文件系统 (`vfs.h` / `vfs.c`)

```c
#define VFS_MAX_MOUNTS  16
#define VFS_PAK_MAGIC   0x54415045  // 'TAPE'

VFS    *vfs_create(void);
bool    vfs_mount_dir(VFS *vfs, const char *dir_path);  // 挂载目录（优先级 0）
bool    vfs_mount_pak(VFS *vfs, const char *pak_path);  // 挂载打包文件（优先级 0）
VFSMountId vfs_mount_dir_priority(VFS *vfs, const char *dir_path, i32 priority);
VFSMountId vfs_mount_pak_priority(VFS *vfs, const char *pak_path, i32 priority);
bool    vfs_unmount(VFS *vfs, VFSMountId id);           // 卸载，旧 id 失效
u32     vfs_pak_version(const VFS *vfs, VFSMountId id); // 1 或 2
u32     vfs_crc_failures(const VFS *vfs);               // v2 CRC 不符次数

VFSFile *vfs_open(VFS *vfs, const char *path);
u8      *vfs_read_all(VFS *vfs, const char *path, usize *out_size);
void     vfs_close(VFSFile *f);
```

**特性**：
- 多挂载点优先级查找：优先级高者先，同优先级后挂载的优先；`vfs_unmount` 释放 PAK 资源并压缩挂载表
- PAK 打包格式（自定义，含 FNV-1a 哈希索引）；挂载前必须匹配 magic 且版本为 1 或 2，条目表按版本取 16/20 字节，避免将不同条目布局的归档按错误格式解析
- PAK v2 每条目带 CRC-32，`vfs_open` 校验不符返回 NULL 并计入 `vfs_crc_failures`；CRC-32 只用于发现损坏，不是安全校验
- PAK 名称表条目必须在声明的名称表范围内以 NUL 结束；未终止名称仅在挂载期跳过为查找 miss，不会借助内存分配的哨兵字节错误匹配路径。检查仅在构建索引时执行，不增加 `vfs_open()` 热路径开销或常驻分配
- 统一接口，上层无需区分目录/PAK 来源
- `vfs_read_all()` 对目录和 PAK 中的合法空文件返回可由 `free()` 释放的非空 owned buffer，并将 `out_size` 设为零；文件不存在或分配失败仍返回 NULL。返回值不依赖 `malloc(0)` 的平台差异

**单元测试：** `tests/test_vfs.c` (46 测试用例，覆盖目录/PAK 挂载、文件读写（含空文件）、PAK v1/v2 二进制格式、CRC 篡改检测、版本与未终止名称拒绝、挂载优先级与卸载、边界条件)

### 6.5 Packer 打包工具 (`engine/tools/packer.c`)

跨平台资源打包工具，将目录树打包为 `.pak` 格式供 VFS 挂载。

**POSIX 实现**：标准 `readdir` 递归遍历 + `fread/fwrite` 数据拷贝。

**Windows 实现 (R103)**：
- `CreateFileMapping` + `MapViewOfFile` 零拷贝打包——内存映射直读文件数据，无额外 `memcpy`
- `FindFirstFile`/`FindNextFile` 递归遍历目录树
- 与 POSIX 版输出二进制兼容（相同 `VFS_PAK_MAGIC` + 小端字节序 + 4 字节对齐）

**验证工具**：`engine/tools/verify_pak.c` — 与源目录逐字节比较，或用 `--self` 只校验 v2 条目 CRC。

```c
// 打包命令行用法（packer 写 PAK v2）
packer [--list access.txt] <output.pak> <input_dir_or_file> [...]
verify_pak <output.pak> <source_dir>
verify_pak --self <output.pak>   // 0 通过，1 有条目损坏，2 为 v1（无校验值）
```

### 6.6 热重载 (`hotreload.h` / `hotreload.c`)

```c
typedef struct {
    RHIDevice  *device;
    RHIPipeline pipeline;
    char        vert_path[256];
    char        frag_path[256];
    FileWatcher watcher;
} HotReloadPipeline;

bool  hotreload_pipeline_init(HotReloadPipeline *hr, RHIDevice *dev,
                               const char *vert_path, const char *frag_path,
                               RHIPipelineDesc *out_desc);
void  hotreload_pipeline_poll(HotReloadPipeline *hr);
```

- 基于 FileWatcher 监控 Shader/纹理文件变更
- 自动重编译管线或重新加载纹理

#### 模块关系
- **被依赖**: Renderer、Animation
- **依赖**: RHI、VFS、Core、Platform（FileWatch）

---

## 7. Animation 动画系统 (`engine/src/animation/`)

骨骼动画系统，支持 glTF 骨骼导入与实时播放。

### 7.1 骨骼（Skeleton）

```c
#define SKELETON_MAX_JOINTS    255u
#define SKELETON_MAX_CHANNELS  64
#define SKELETON_MAX_KEYFRAMES 256

typedef struct {
    u32       joint_count;
    u32       joint_parents[SKELETON_MAX_JOINTS];    // 父关节索引
    Mat4      inverse_bind[SKELETON_MAX_JOINTS];     // 逆绑定姿态矩阵
    Mat4      current_pose[SKELETON_MAX_JOINTS];     // 当前变换（CPU 端）
    RHIBuffer joint_buf;                             // GPU 缓冲（上传用）
    RHIDevice *device;
} Skeleton;
```

### 7.2 动画片段（AnimClip）

```c
typedef enum {
    ANIM_PATH_TRANSLATION,
    ANIM_PATH_ROTATION,
    ANIM_PATH_SCALE,
} AnimPathType;

typedef struct {
    AnimPathType path;
    u32          joint_index;
    u32          keyframe_count;
    f32          times[SKELETON_MAX_KEYFRAMES];
    f32          values[SKELETON_MAX_KEYFRAMES][4];  // 平移3/旋转4/缩放3
} AnimChannel;

typedef struct {
    f32         duration;
    f32         time;
    bool        playing;
    bool        loop;
    u32         channel_count;
    AnimChannel channels[SKELETON_MAX_CHANNELS];
} AnimClip;
```

### 7.3 工作流

```c
// 1. 初始化骨骼
skeleton_init(&sk, dev);
skeleton_set_joints(&sk, count, parents, inv_bind);

// 2. 配置动画
anim_clip_init(&clip, duration, true);
anim_clip_add_channel(&clip, joint_idx, ANIM_PATH_ROTATION,
                       keyframe_count, times, values);

// 3. 每帧更新
skeleton_evaluate(&sk, &clip, dt);  // 插值计算当前姿态
skeleton_upload(&sk);               // 上传 joint 矩阵到 GPU
```

### 7.4 动画混合系统 (`animation.h` / `animation.c`)

多层动画混合引擎，支持 Override/Additive 模式、骨骼遮罩与交叉淡入淡出：

```c
#define ANIM_MAX_LAYERS  16
#define ANIM_MAX_JOINTS  255

typedef enum { ANIM_BLEND_OVERRIDE, ANIM_BLEND_ADDITIVE } AnimBlendMode;

typedef struct {
    u32    clip_index;
    f32    time, speed, weight, additive_weight;
    bool   disable_multilayer; /* 默认 false；仅层 0 屏蔽层 1–15 */
    f32    layer_blend, layer_blend_time;
    AnimBlendMode mode;
    u64    bone_mask;   /* 0 = 不过滤；非 0 时低 0..63 按位过滤，高关节直通 */
    u8     joint_enabled[ANIM_MAX_JOINTS]; /* 默认 1；按层显式禁用 0..254 */
    bool   looping;
    bool   active;
    u32    queued_clip_index;
    f32    queued_speed;
    bool   queued_looping;
    bool   has_queued_clip;
    AnimQueuedClip *queued_tail;
    u32    queued_tail_count;
    u32    queued_tail_capacity;
    f32    transition_weight;
    f32    queued_time;
    f32    queued_transition_priority;
    f32    queued_transition_weight;
    f32    queued_transition_time;
    bool   queued_transition_active;
} AnimationLayer;

typedef struct {
    AnimationLayer layers[ANIM_MAX_LAYERS];
    u32          layer_count;
    Vec3         local_positions[ANIM_MAX_JOINTS];
    Quat         local_rotations[ANIM_MAX_JOINTS];
    Vec3         local_scales[ANIM_MAX_JOINTS];
    /* ... */
} AnimBlendState;
```

**重要语义：** `bone_mask = 0` 表示「不过滤」= 包含所有骨骼。多层混合时必须显式设置 `bone_mask`，否则上层会覆盖下层未动画化的骨骼为绑定姿态。2026-12-10 新增的 `anim_layer_set_joint_enabled`/`anim_layer_joint_enabled` 提供每关节、每层的显式启用位；最终包含条件是该位与旧掩码的逻辑与，旧零值语义不变。每层增加 128 字节、整个 `AnimBlendState` 增加 1024 字节，后续字段偏移随布局改变；树内为静态链接，任何旧二进制调用方都必须重编译，不能把本项称为二进制 ABI 兼容。

当前最终包含条件仍是逐关节启用位与旧掩码的逻辑与；旧零值、低关节位选择和高关节直通语义不变。

当前固定容量为 **16层（0–15）× 255关节（0–254）**，层16和关节255及更大索引拒绝且状态不变。16个层本体仍定长嵌入公开 `AnimBlendState`，所有树内与外部调用方必须整体重编译；扩展FIFO动态尾队列由state拥有，见下文。直接测试覆盖高层override顺序、additive、单槽crossfade、事件和locomotion层14/15，从层15启动locomotion因需要层16而原子失败。动态顺序FIFO存储见下文；完整virtual-layer的**八项活动执行窗口及transition权重、同时活动多动画、完整五因子权重链中的其余Cry权重和动态参考差分**仍开放。

`b89a83e5` 新增 `bool anim_layer_set_all_joints_enabled(AnimBlendState *state, u32 layer, u8 value)`，复用上述既有布局而不改变struct。有效层0–15返回 `true`，按 `value & 1u` 将0/2设为禁用、1/3设为启用，只写当前 `bone_count` 项；空骨架成功且状态不变，较小状态的容量尾部保留。NULL或非法层返回 `false` 且原子不写。整层位与旧mask逻辑与并隔离其他层；真实姿态覆盖关节0/63/64/254及相邻层14。

`755268d3` 在现有 `weight` 后增加 `f32 additive_weight` 和 `anim_layer_set_additive_weight`，仅接受有限 **[0,1]**；NULL、非法层、负数、大于1、NaN和±Inf原子失败，有效调用只写目标层。层0默认 **0** 且不乘，层1–15默认 **1** 并乘到clamp后的现有weight上，override/additive都生效。真实手算姿态为 **4.5/5**、crossfade为 **1.5/2**，play/stop保持0.25。该新增字段再次改变公开struct布局，所有调用方必须整体重编译；默认旧行为和golden不变。

`d26b0bd0` 在 `additive_weight` 后增加 `bool disable_multilayer` 和 `anim_layer_set_multilayer_disabled`。全部层默认 **false**；有效层0–15只写目标层，NULL或非法层原子失败。只有层0 flag在additive-weight乘法后把层1–15有效权重置0，层0基础层保留，其他层flag不参与门控。真实override/additive在允许、禁用、恢复时为 **5/4/5** 与 **6/4/6**；play重置目标flag，stop/crossfade保持，crossfade中点/完成后为 **6/8**。公开struct再次改变布局，所有调用方必须整体重编译；默认输出和两个旧golden不变。

`22fb2500` 在 `disable_multilayer` 后增加 `f32 layer_blend`、`f32 layer_blend_time` 和 `anim_layer_fade_in`/`anim_layer_fade_out`。仅层1–15与有限非负duration有效，非法输入原子失败；fade-in保留先前blend，fade-out到零当帧仍采样、后续冻结time。求值使用 `max(duration,0.00001)`、active方向 `±dt/time` 和 `[0,1]` clamp，零duration在dt=0不变、正dt到端点。手算覆盖 **4/5/6/8**、**7/6**、恢复 **0.75/7**、clip-crossfade **9.25→4** 和零duration additive **6→4**。layer/additive weight后乘layer blend再经multilayer门控，override/additive共用，层0豁免；旧play/stop、fresh crossfade和locomotion迁移为即时1/0与time=0。公开struct再次改变布局，所有调用方必须整体重编译，默认输出和两个旧golden不变。

`4db9474d` 在 `active` 后增加 `queued_clip_index`、`queued_speed`、`queued_looping`、`has_queued_clip` 和 `anim_layer_queue_clip`/`anim_layer_queue_count`。当前项按 `active || weight>0` 判定，count只报告0/1/2；首次入队启动、第二次等待、第三次原子拒绝。looping保持；非循环旧结尾或fade-out到零在旧事件/采样及全局fade-done后推进，新项time=0且下次求值可见，无待播项fade-out到零移除。play/stop清待播项，fade-in/fade-out/crossfade保留，locomotion清除层对。公开struct再次改变布局，所有调用方必须整体重编译，默认输出和两个旧golden不变。

`415341cc` 随后保留上述内联首待播项并新增 `AnimQueuedClip` 动态尾队列，第三项起几何扩容，不再拒绝第3/9/17项。count包含当前、内联和有效尾项；每次求值只推进一项，tail 0连同speed/loop补入内联并左移余项。OOM和计数/字节溢出原子失败，play/stop/locomotion清逻辑队列并复用容量，fade/crossfade保留，destroy释放全部尾指针。`AnimBlendState` 成为拥有状态，禁止浅拷贝后分别destroy；公开布局变化要求整体重编译。前两项、求值和容量复用路径不分配，生产库无测试分配钩子。

`9bf9ffd8` 在动态尾队列成功追加后按完整逻辑条数执行 `count>16` 告警：第16项静默，第17、18…项各一条参考文本WARN；OOM、溢出和非法调用不告警，129项成功且不增加ERROR/FATAL或新容量限制。真实LogSink验证17..129共 **113** 条WARN和最后129条消息。模型资源路径前缀不在本项交付内。

`ea621756` 新增 `anim_layer_queue_transition` 和 `anim_layer_queue_active_count`，交付最多两项同时活动的override clip。第二项立即活动并独立推进time/event，priority按fabs(dt)、负/零trans time规则和Cry shaping计算，手算4.4/6/8；双TRS采样后，p完成或旧项到尾提升且保留新time。普通顺序待播不计active_count，第三项、additive、无pose和冲突fade/crossfade原子拒绝，play/stop/locomotion清理。完整周期事件修复为 `a247d3c4`。

`80f90312` 随后以 `AnimQueuedClip` 尾项元数据交付三项override活动。三项raw按1-p2缩放先前项后shaping/归一化，手算72/7和8.4；三项独立time/event/TRS，每次求值只移除一个队首，第三项完整元数据移入内联。OOM、第四项、zero-weight和预淡出不复活均覆盖；`beb48383` 修复第二项lookup缺失时第三项独立采样，缺失项按seeded pose参与，手算64/7。

`6a201d32` 复用既有尾项元数据，以tail 1交付四项override活动，active_count最大4且第五项原子拒绝。第四项容量复用/强制OOM、四项raw/shaping/归一化、14.75和12.4、独立time/event/TRS、逐帧单项出队和第四项左移元数据均有回归；zero-weight/no-pose继续且不复活，缺失第二至第四项clip保持独立采样或seeded pose。`1d0c8528` 以深快照补强第五项及OOM原子性观测，不是另一能力行。

`00f440e5` 以tail 2交付五项override活动，active_count最大5且第六项原子拒绝；`86d0ee8d` 修正完成帧第五项time推进。第五项容量复用/强制OOM深尾快照、五项raw/shaping/归一化、67196/3553和16.4、独立time/event/TRS、逐帧单项出队及第四/第五项左移元数据均有回归；zero-weight/no-pose继续且不复活，第二至第四项clip缺失仍采样第五项，第五项缺失以seeded pose和weight参与。旧两项、三项、四项和普通FIFO保持通过。

`66825c69` 以tail 3交付六项override活动，active_count最大6且第七项原子拒绝。第六项容量复用/强制OOM三项深尾heap快照、六项raw/shaping/归一化、19547474/851309和20.4、独立time/event/TRS、逐帧单项出队及第四至第六项左移元数据均有回归；zero-weight/no-pose继续且不复活，第二至第五项clip缺失仍采样第六项，第六项缺失以seeded pose和weight参与。完成帧覆盖24、scale 3和180°Z，旧两项至五项和普通FIFO保持通过。

`294b59f2` 以tail 4交付七项override活动，active_count最大7且第八项原子拒绝。第七项容量4到8必要增长保留旧尾字节，强制OOM四项真实深尾heap快照、七项raw/shaping/归一化、18218740720/675361351和24.4、独立time/event/TRS、逐帧单项出队及第四至第七项左移元数据均有回归；zero-weight/no-pose继续且不复活，第二至第六项clip缺失仍采样第七项，第七项缺失以seeded pose和weight参与。完成帧覆盖28、scale 3和180°Z，普通FIFO七项active_count=1，旧两项至六项和普通FIFO保持通过。

**IK 系统：** 内置 Two-Bone IK 解析求解器（余弦定理），支持 `weight` 渐变与 `pole_vector` 方向控制。

**单元测试：** `tests/test_animation.c`（2026-12-10 为 45 个测试用例，覆盖 AnimBlendState 层级混合、bone_mask 兼容、全关节逐层启用、交叉淡入淡出、Two-Bone IK 求解与既有金标准）

**当前单元测试：** `tests/test_animation.c` **131/131**、locomotion **10/10**、aim **5/5**；包含animation、locomotion、`test_anim_aim`、公共C++20 API和core_app生命周期的五项focused CTest **5/5 PASS**。九类动态FIFO变异、三项审查补测变异、四类FIFO告警变异、九类两项活动transition变异、十类三项活动transition变异、十一类四项活动transition变异、十二类五项活动transition变异、十三类六项活动transition变异和十四类七项活动transition变异均RED并精确恢复。七项override活动已交付；**第八项活动窗口、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**仍开放；动态参考差分与真实GPU未验收。

**八项活动当前补充（2026-12-30）：** `5e7ce59f` 以tail 5交付最多八项override活动，第九项原子拒绝；`bbea92c2` 仅对八项raw/shaping使用double中间精度，二至七项不变。capacity 8直接复用及下一次realloc故障注入、强制capacity 5 OOM五项真实深尾heap快照、八项raw/shaping/归一化、8435512012728/272283820907和28.4、独立time/event/TRS、逐帧单项出队、第四至第八项左移及元数据、所有缺失clip seed、zero-weight/no-pose均有直接测试。`.25^7` shaped>0，raw0精确为0仍出队；完成帧为32、scale 3和180°Z，普通FIFO八项active_count=1，旧两项至七项保持通过。`tests/test_animation.c` 当前 **138/138**、locomotion **10/10**、aim **5/5**，focused CTest **5/5 PASS**；十七类共19个有效变异轮均RED并精确恢复。**additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**仍开放；动态参考差分与真实GPU未验收。

**两项additive活动当前补充（2026-12-30）：** `94079efc` 复用 `anim_layer_queue_transition` 和既有公开布局，允许additive层第二项活动，active_count最大2，第三项原子拒绝。两项独立time/speed/loop/event/TRS，additive-neutral seed只用于additive，override state-local seed不变；当前或第二项clip缺失仍求值。直接回归覆盖手算 **7/2.5/7.5/6.25/6.75/6.5**、scale **2.25**、独立nlerp分量、逐帧单项提升、zero-weight/no-pose、零duration/反向dt以及layer/additive/blend/multilayer顺序。`tests/test_animation.c` 当前 **145/145**、locomotion **10/10**、aim **5/5**，focused CTest **5/5 PASS**；十二类有效变异均目标RED并精确恢复，生产与Task 1正式测试diff为0。**三至八项additive、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**仍开放；动态参考差分与真实GPU未验收。

**三项additive活动当前补充（2026-12-30）：** `72fa4f86` 以空tail例外交付最多三项ADDITIVE活动，第四项原子拒绝，OVERRIDE-only守卫不变。三项独立time/speed/loop/event/TRS，第三项使用additive-neutral seed；weights **1/7、1/7、5/7**，输出 **477/56、25/7**，逐帧 **3→2→1** 后为 **73/8、4**。缺失场景覆盖 **44/7、15/7**，**465/56、24/7**，**473/56、25/7**；首次扩容OOM深尾快照、zero-weight/no-pose、loop/reverse-wrap和零duration/反向dt均有回归。layer/additive/blend/multilayer输出 **813/112、39/14**，旋转按独立nlerp分量计算，旧两项ADDITIVE、OVERRIDE及FIFO不变。`tests/test_animation.c` 当前 **152/152**、locomotion **10/10**、aim **5/5**，focused CTest **5/5 PASS**；十三类所需RED目标均逐项取得，天然不敏感项与未触及字段单列PASS不变量并精确恢复，生产与Task 1正式测试diff为0。**四至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**仍开放；动态参考差分与真实GPU未验收。

**四项additive活动当前补充（2026-12-30）：** `e4980f11` 以tail 1交付最多四项ADDITIVE活动，第五项ADDITIVE原子拒绝且完整state与两项深尾字节不变，OVERRIDE-only守卫不变。正常第四项复用capacity 4且realloc为0；强制第四项扩容OOM保持完整state、pointer/capacity/count和旧尾字节，重试成功，OVERRIDE第五项仍接受。四项独立time/speed/loop/event/TRS，第四项使用additive-neutral seed；weights **1/32、1/32、5/32、25/32**，输出 **2677/256、75/16**，逐帧 **4→3→2→1** 后为 **11、5**。第四/第三/第二/当前项缺失分别为 **1677/256、75/32**，**319/32、35/8**，**2665/256、149/32**，**2673/256、75/16**，第四项time均为 `.03125`。bone1保持 **6/2/90°Z**，公开nlerp首帧z/w **0.1394800533/0.9902248809**、最终 **0.0970662752/0.9952779201**。逐帧单项提升保留第四项全部metadata；zero-weight/no-pose、loop/reverse-wrap和零duration/反向dt均有回归。layer/additive/blend/multilayer输出 **4213/512、107/32**，基层保持 **6/2**、identity及bone1旋转；旧两项/三项ADDITIVE、OVERRIDE及FIFO不变。`tests/test_animation.c` 当前 **159/159**、locomotion **10/10**、aim **5/5**，focused CTest **5/5 PASS**，注册 **704**；十三类27个有效变异轮均目标RED并精确恢复，两轮弱变异PASS与两轮排除探针单列，生产与Task 1正式测试diff为0。**五至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**仍开放；动态参考差分与真实GPU未验收。

**五项additive活动当前补充（2026-12-30）：** `dc8c3f05` 以tail 2交付最多五项ADDITIVE活动，第六项ADDITIVE在分配前原子拒绝且完整state与三项深尾字节不变，OVERRIDE-only守卫不变。正常第五项复用capacity 4且realloc为0；强制第五项扩容OOM保持完整state、pointer/capacity/count和两项深尾字节，重试成功，OVERRIDE第六项仍接受。五项独立time/speed/loop/event/TRS，第五项使用additive-neutral seed；weights **25/3553、25/3553、113/3553、565/3553、2825/3553**，输出 **43968/3553、20352/3553**，逐帧 **5→4→3→2→1** 后为 **103/8、6**。第五/第四/第三/第二/当前项缺失分别为 **196369/28424、9052/3553**，**41143/3553、18657/3553**，**348919/28424、20126/3553**，**87861/7106、20327/3553**，**87911/7106、20352/3553**，第五项time均为 `.015625`。bone1保持 **6/2/90°Z**，公开nlerp首帧z/w **0.2420905894/0.9702536506**、最终 **0.2634702856/0.9646675120**。逐帧单项提升保留第五项全部metadata；zero-weight/no-pose、loop/reverse-wrap和零duration/反向dt均有回归。layer/additive/blend/multilayer输出 **32643/3553、13729/3553**，基层保持 **6/2**、identity及bone1旋转；旧两项至四项ADDITIVE、OVERRIDE及FIFO不变。`tests/test_animation.c` 当前 **166/166**、locomotion **10/10**、aim **5/5**，focused CTest **5/5 PASS**，注册 **704**；十三类19个有效变异轮均目标RED并精确恢复，PASS不变量单列；类6的 **5→4→3→2** 中间active_count/current clip均为RED，终端 `step5.active_count` 和 `step5.current_clip` 的1/clip 5收敛为PASS不变量；一个崩溃的count-precommit版本保留并排除，生产与Task 1正式测试diff为0。**六至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**仍开放；动态参考差分与真实GPU未验收。

**六项additive活动当前补充（2026-12-31）：** `e2516b3f` 以tail 3交付最多六项ADDITIVE活动，第七项ADDITIVE原子拒绝且完整state与四份深尾字节不变，OVERRIDE-only守卫不变。正常第六项复用capacity 4且realloc为0；强制第六项扩容OOM保持完整state、pointer/capacity/count和三份深尾字节，重试成功，OVERRIDE第七项仍接受。六项独立time/speed/loop/event/TRS，第六项使用additive-neutral seed；weights **2825/1702618、2825/1702618、12025/1702618、54353/1702618、271765/1702618、1358825/1702618**，输出 **97155217/6810472、11476355/1702618**，逐帧 **6→5→4→3→2→1** 后为 **59/4、7**。第六/第五/第四/第三/第二/当前项缺失分别为 **24798171/3405236、2341115/851309**，**179363359/13620944、611135/100154**，**96068157/6810472、332744/50077**，**194009809/13620944、673665/100154**，**97138267/6810472、5736765/851309**，**97149567/6810472、11476355/1702618**，第六项time均为 `.0078125`。bone1保持 **6/2/90°Z**，公开nlerp首帧z/w **0.1526471599/0.9882807519**、最终 **0.1282635287/0.9917401208**。逐帧单项提升保留第六项全部metadata；zero-weight/no-pose、loop/reverse-wrap和零duration/反向dt均有回归。layer/additive/blend/multilayer输出 **138018049/13620944、14881591/3405236**，基层保持 **6/2**、identity及bone1旋转；旧两至五项ADDITIVE、OVERRIDE及FIFO不变。`tests/test_animation.c` 当前 **173/173**、locomotion **10/10**、aim **5/5**，focused CTest **5/5 PASS**，注册 **704**；十三类22个有效变异轮均目标RED并精确恢复，显式manifest验证 **13 classes + 22 rounds + 13 exclusions + 0 findings**，PASS不变量单列，一个后续SEGFAULT的retry-corruption保留并排除，生产与Task 1正式测试diff为0。**七至八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**仍开放；动态参考差分与真实GPU未验收。

#### 模块关系
- **被依赖**: Renderer（蒙皮渲染）
- **依赖**: RHI（GPU Buffer）、Math（矩阵/四元数）

---

## 8. Physics 物理系统 (`engine/src/physics/`)

轻量级刚体物理引擎，聚焦应用常见场景。

### 8.1 刚体（RigidBody）

```c
typedef struct {
    Vec3  position;
    Vec3  velocity;
    Vec3  acceleration;
    Vec3  half_extent;      // AABB 半尺寸
    f32   mass;
    f32   restitution;      // 弹性系数
    bool  is_static;
    u32   rest_frames;      // 静止帧计数（休眠优化）
} RigidBody;
```

### 8.2 碰撞检测

```c
typedef struct {
    Vec3  point;
    Vec3  normal;
    f32   depth;
    u32   body_a;
    u32   body_b;
} Contact;

AABB  aabb_from_body(const RigidBody *b);
bool  aabb_overlap(AABB a, AABB b);
Vec3  aabb_overlap_depth(AABB a, AABB b);
```

- **宽相**: AABB-AABB 重叠检测
- **窄相**: 接触约束求解
- **射线检测**: `physics_raycast()` 支持最大距离与命中体返回；底层 `bvh_raycast()` 的命中记录为可选输出，调用方可只查询是否命中

### 8.3 物理世界

```c
PhysicsWorld *physics_world_create(u32 max_bodies);
u32           physics_body_create(PhysicsWorld *pw, Vec3 pos, Vec3 half_ext,
                                   f32 mass, bool is_static, u32 frame);
void          physics_body_apply_impulse(PhysicsWorld *pw, u32 body_id, Vec3 impulse);
void          physics_step(PhysicsWorld *pw, f32 dt);
bool          physics_raycast(const PhysicsWorld *pw, Vec3 origin, Vec3 dir,
                               f32 max_dist, u32 *out_body, f32 *out_t);
```

### 8.4 角色控制器 (`character.h` / `character.c`)

```c
typedef struct {
    Vec3  position;
    Vec3  velocity;
    f32   radius;
    f32   height;
    f32   slope_limit;    // 最大可行走坡度
    f32   step_height;    // 自动上阶高度
    bool  grounded;       // 是否在地面
    bool  jump_requested;
} CharacterController;

CharacterController character_create(Vec3 pos, f32 radius, f32 height);
void    character_update(CharacterController *cc, PhysicsWorld *pw, f32 dt,
                          Vec3 move_input, bool jump);
bool    character_is_grounded(const CharacterController *cc);
```

**特性**：
- 自动地面检测（sweep test）
- 跳跃请求与空中状态管理
- 坡度限制与阶梯攀登

### 8.5 BVH 宽相加速 (`bvh.h` / `bvh.c`)

BVH (Bounding Volume Hierarchy) 用于物理碰撞的宽相检测：

- **SAH 构建**: `bvh_build()` 使用 Surface Area Heuristic 优化树结构
- **增量更新**: `bvh_refit()` 仅更新移动的叶节点，避免重建
- **碰撞对查询**: `bvh_query_pairs()` 通过回调返回所有重叠对
- **射线检测**: `bvh_raycast()` 返回最近命中的对象和距离
- **AABB 查询**: `bvh_query_aabb()` 返回与给定 AABB 重叠的所有对象

`PhysicsWorld` 内部使用 BVH：首次 `physics_step()` 时构建，后续帧仅 refit。

**单元测试：** `tests/test_physics.c` (16 测试用例)

覆盖：AABB 计算/重叠/接触、World 创建/销毁、刚体创建/静态、重力下落、冲量/静态忽略、碰撞检测、地面重生、射线检测命中/未中、BVH 构建查询/射线。

**角色控制器测试：** `tests/test_character.c` (10 测试用例)

覆盖：创建基本属性、重力下落、移动输入、地面碰撞、跳跃、位置查询、初始状态、sweep test 命中/未中/忽略。

#### 模块关系
- **被依赖**: 应用逻辑
- **依赖**: Math

---

## 9. Audio 音频系统 (`engine/src/audio/`)

基于 miniaudio 的跨平台音频播放。

### 9.1 核心结构

```c
typedef struct {
    void       *engine;          // miniaudio engine 实例
    AudioSource *sources;        // 活跃音源列表
    u32         source_count;
    u32         source_cap;
    Vec3        listener_pos;    // 监听器位置
    Vec3        listener_forward;
    Vec3        listener_up;
} AudioSystem;
```

### 9.2 接口

```c
AudioSystem *audio_system_create(void);
void         audio_system_destroy(AudioSystem *as);
void         audio_system_update(AudioSystem *as, Vec3 listener_pos,
                                  Vec3 forward, Vec3 up);

u32          audio_play(AudioSystem *as, const char *path, f32 volume, bool looping);
void         audio_play_3d(AudioSystem *as, const char *path, Vec3 position,
                            f32 volume, bool looping);
void         audio_stop(AudioSystem *as, u32 source_id);
void         audio_set_listener(AudioSystem *as, Vec3 pos, Vec3 forward, Vec3 up);
```

**特性**：
- 2D 播放（背景音乐、UI 音效）
- 3D 空间音效（基于监听器位置的距离衰减与声像定位）
- 支持循环播放
- 固定 8 槽混音总线：源音量、路由总线与 master 增益合成；调整 master 会立即重算所有路由（包括 sfx/music 等子总线）的活跃音源增益

### 9.3 设备枚举与选择

基于 miniaudio `ma_context` 的设备发现，Linux 平台递归枚举 ALSA/PulseAudio 设备。

```c
#define AUDIO_MAX_DEVICES 16

typedef struct {
    char  name[256];
    bool  is_default;
} AudioDeviceInfo;

u32              audio_get_device_count(AudioSystem *as);
bool             audio_get_device_info(AudioSystem *as, u32 index, AudioDeviceInfo *out);
u32              audio_get_current_device(AudioSystem *as);
bool             audio_set_device(AudioSystem *as, u32 index);
```

**设计**：
- 采用 index-as-id 策略，最多缓存 16 个播放设备
- `audio_set_device` 返回 `false`（miniaudio 不支持运行时热切换），仅记录设备名供下次 `audio_system_create` 重初始化时生效
- 完全向后兼容原有初始化路径（默认设备路径未变）

#### 模块关系
- **被依赖**: 应用逻辑
- **依赖**: Math（Vec3）、Core

---

## 10. Task 任务系统 (`engine/src/task/`)

多线程任务调度，用于并行化计算密集工作。

### 10.1 核心结构

```c
typedef void (*TaskFn)(void *ctx);

typedef struct {
    TaskQueue  queues[64];       // 64 条无锁任务队列
    i32        worker_count;     // 工作线程数
    bool       running;
    void     **threads;          // 线程句柄数组
    TaskQueue *local_queues;     // 每线程本地队列
    i32       *worker_ids;
    u64        completed_tasks;  // 已完成任务计数
} TaskSystem;
```

### 10.2 接口

```c
TaskSystem *task_system_create(i32 worker_count);
void        task_system_destroy(TaskSystem *ts);
void        task_submit(TaskSystem *ts, TaskFn fn, void *ctx);        // 提交单任务
void        task_submit_n(TaskSystem *ts, TaskFn fn, void **ctxs, i32 count); // 批提交
void        task_wait(TaskSystem *ts);                                 // 等待所有完成
i32         task_worker_id(TaskSystem *ts);                            // 获取当前 worker ID
```

**特性**：
- **64 条队列**: 减少锁竞争
- **工作窃取**: 空闲线程从其他队列偷取任务
- **批提交**: `task_submit_n` 一次性提交多任务，减少调度开销

#### 模块关系
- **被依赖**: Renderer（视锥剔除、粒子更新）、Physics
- **依赖**: Core、Platform（线程原语）

---

## 11. Script 脚本系统 (`engine/src/script/`)

自定义轻量脚本语言，用于快速迭代应用逻辑。

### 11.1 核心结构

```c
#define SCRIPT_MAX_CALLBACKS 64
#define SCRIPT_MAX_GLOBALS   128

typedef enum {
    SCRIPT_OP_SET,    // 设置变量
    SCRIPT_OP_ADD,    // 累加变量
    SCRIPT_OP_SPAWN,  // 生成实体
    SCRIPT_OP_PRINT,  // 调试输出
} ScriptOpType;

typedef struct {
    ScriptOpType type;
    char         target[64];
    f32          value;
    f32          args[3];
} ScriptOp;

typedef struct {
    ScriptFunc    funcs[SCRIPT_MAX_CALLBACKS];
    u32           func_count;
    ScriptGlobal  globals[SCRIPT_MAX_GLOBALS];
    u32           global_count;
    char         *source;
    bool          loaded;
} ScriptEngine;
```

### 11.2 接口

```c
void  script_engine_init(ScriptEngine *se);
void  script_engine_shutdown(ScriptEngine *se);
bool  script_load(ScriptEngine *se, const char *path);
void  script_set_global(ScriptEngine *se, const char *name, f32 value);
f32   script_get_global(ScriptEngine *se, const char *name);
void  script_call(ScriptEngine *se, const char *func_name);
void  script_reload_if_changed(ScriptEngine *se, const char *path);
```

脚本加载采用事务式替换：新文件完整读取和解析成功前，运行中的脚本、全局变量与回调保持不变；热重载的瞬态 I/O 失败不会清空上一份有效逻辑。

脚本文本的数值字面量属于不可信输入。加载器拒绝 `var`、`set`、`add` 与 `spawn` 中的 NaN/Inf；任一非法数值令候选加载失败并保留上一份有效脚本，避免非有限值传播到应用逻辑。验证只发生在加载或热重载期间，不增加每帧 `script_call()` 的开销或常驻分配。

数值字面量始终以 `.` 作为小数点，与宿主进程的 `LC_NUMERIC` 无关：解析器用 `break_strtod_c`（`core/string.h`）代替 `sscanf("%f")`，即使在 `de_DE` 等逗号小数 locale 下 `var speed = 5.5` 也读为 5.5。

### 11.3 使用示例（脚本文件）

```
# init.script 示例
on_update:
  SET speed 5.0
  ADD score 1.0
  PRINT "frame updated"

on_spawn:
  SPAWN enemy 10.0 0.0 5.0
```

**特性**：
- **热重载**: `script_reload_if_changed` 检测文件变更并重新解析
- **事件钩子**: `on_update`, `on_spawn` 等命名函数绑定引擎事件
- **全局变量**: 引擎与脚本间双向数据传递
- **Lua 物理句柄**: `engine.*` 的 body id 为 1-based，必须可表示为 `u32`；0、负值和超范围整数均安全拒绝，绝不截断别名到其他刚体
- **Lua 文件路径与重载**: 需要热重载的脚本路径必须完整容纳在内部 256-byte（含终止符）字段；过长路径在加载前拒绝，避免首次加载与后续重载指向不同文件。候选脚本仅在编译和执行成功后提交路径和 mtime，失败文件不会夺取上一份有效脚本的热重载身份，且保持可在下一次轮询重试；若候选在执行中报错，其顶层全局变量和 hooks 会回滚，既有逻辑不被部分替换。

**单元测试：** `tests/test_script.c` (20 测试用例)

覆盖：init/shutdown、set/get global、global 覆盖、缺失 global、多 global、文件加载+函数执行、不存在函数调用、不存在文件、失败替换状态保持、NaN/Inf 数值拒绝、注释忽略、每引擎热重载、空文件、操作数与文件大小上限、逗号小数 locale 下的数值解析。

#### 模块关系
- **被依赖**: 应用逻辑
- **依赖**: Core（IO、字符串）

---

## 12. UI 系统 (`engine/src/ui/`)

调试界面与文本渲染。

### 12.1 FontRenderer (`font.h` / `font.c`)

```c
#define FONT_ATLAS_SIZE  512   // 512×512 像素纹理图集
#define FONT_GLYPH_COUNT 96   // ASCII 32-127

typedef struct {
    RHIDevice  *device;
    RHITexture  atlas_tex;       // 字形图集纹理
    RHISampler  sampler;
    RHIPipeline pipeline;        // 字体渲染管线
    RHIBuffer   vbo;             // 动态顶点缓冲
    f32         font_size;
    f32         ascent, descent, line_gap;
    GlyphInfo   glyphs[FONT_GLYPH_COUNT];
    u8         *quad_data;       // CPU 端四边形缓存
    u32         quad_count;
    u32         quad_capacity;
} FontRenderer;

bool font_renderer_init(FontRenderer *fr, RHIDevice *dev, const char *ttf_path, f32 font_size);
void font_renderer_begin(FontRenderer *fr);
void font_renderer_draw(FontRenderer *fr, const char *text, f32 x, f32 y,
                         f32 screen_w, f32 screen_h, f32 r, f32 g, f32 b, f32 a);
void font_renderer_end(FontRenderer *fr, RHICmdBuffer *cmd, f32 screen_w, f32 screen_h);
```

**工作流**：TTF 加载 → stb_truetype 光栅化 → 512×512 图集上传 GPU → 逐帧批量提交四边形

### 12.2 DebugUI (`debug_ui.h` / `debug_ui.c`)

```c
typedef struct {
    char   lines[32][128];   // 32 行文本缓冲，每行 128 字符
    u32    line_count;
    bool   visible;          // 运行时切换显隐
    bool   initialized;
    FontRenderer font;
    RHIDevice   *device;
} DebugUI;

void debug_ui_init(DebugUI *ui);
void debug_ui_init_renderer(DebugUI *ui, RHIDevice *dev);
void debug_ui_begin(DebugUI *ui);
void debug_ui_text(DebugUI *ui, const char *fmt, ...);   // printf 风格写入
void debug_ui_end(DebugUI *ui);
void debug_ui_render(DebugUI *ui, RHICmdBuffer *cmd, u32 screen_w, u32 screen_h);
void debug_ui_toggle(DebugUI *ui);   // 热键切换显隐
```

**特性**：
- 即时模式（Immediate Mode）文本 UI
- 32 行滚动缓冲区
- 用于显示 FPS、内存使用、ECS 统计等

#### 模块关系
- **被依赖**: Engine 主循环（调试覆盖层）
- **依赖**: RHI、Font 渲染器

---

## 13. 引擎入口 (`engine/src/engine.c` / `engine.h`)

顶层生命周期管理，集成各子系统。

### 13.1 配置与状态

```c
typedef struct {
    u32         width;
    u32         height;
    const char *title;
    f64         target_fps;    // 0 = 不限帧率；必须为有限非负数
} EngineConfig;

typedef struct {
    Platform *platform;       // 平台抽象
    f64       delta_time;     // 模拟步长（秒），最大 0.1 秒
    f64       raw_delta_time; // 原始墙钟帧间隔（秒），不钳制
    u64       frame_count;    // 累计帧数
    f64       fps;            // 当前 FPS
    f64       target_fps;     // 目标帧率
    u64       last_frame_us;  // 上帧时间戳
    f64       fps_accum;      // FPS 统计的原始墙钟累计秒数
    u64       fps_frames;     // FPS 帧数累积
} Engine;
```

`delta_time` 是传给模拟更新的步长，单次最多 0.1 秒，以避免暂停或长时间卡顿造成物理穿透和动画跳变；
`raw_delta_time` 保留同一帧未经钳制的原始墙钟间隔。FPS 统计按 `raw_delta_time` 累加，
因此低帧率不会被模拟步长的 0.1 秒上限高估；帧率限制器与既有 `%.0f FPS` 日志格式不变。

### 13.2 生命周期

```c
bool engine_init(Engine *e, const EngineConfig *cfg);
// → time_init() → platform_create() → 初始化帧计时

bool engine_frame(Engine *e);
// → platform_poll() → 输入检测 → delta_time 计算 → FPS 统计 → 帧率限制

void engine_shutdown(Engine *e);
// → platform_destroy() → 清理
```

`EngineConfig.target_fps` 必须为有限非负数；`0` 表示不限帧率。`Engine` 应先以
`Engine engine = {0}` 初始化，并检查 `engine_init()` 的返回值。初始化
失败会留下 `platform == NULL`；此时 `engine_frame()` 返回 `false`，`engine_shutdown()`
仍可安全调用且可重复调用。活动平台不允许重复 `engine_init()`，以避免覆盖窗口和 RHI
关联的原生资源。

### 13.3 典型主循环

```c
int main(void) {
    Engine engine = {0};
    EngineConfig cfg = { .width = 1280, .height = 720,
                          .title = "Break Engine", .target_fps = 60.0 };

    if (!engine_init(&engine, &cfg)) return 1;

    while (engine_frame(&engine)) {
        // 应用逻辑更新
        // 渲染提交
    }

    engine_shutdown(&engine);
    return 0;
}
```

#### 模块关系
- **依赖**: Platform、Core（日志、时间、内存）
- **集成**: 作为顶层入口协调所有子系统

---

## 11. Scene 场景序列化 (`engine/src/scene/`)

**实现文件：** `scene_serial.c` (893行), `scene_serial.h`

### 11.1 BSCN 二进制格式

场景序列化采用自定义分块二进制格式（BSCN），支持 ECS World + Scene 场景图的完整保存与加载。

| 块类型 | 说明 |
|----------|------|
| `BSCN_CHUNK_ENTITIES` | ECS 实体列表（generation + 组件类型） |
| `BSCN_CHUNK_COMPONENTS` | 组件实例数据（按类型分组） |
| `BSCN_CHUNK_HIERARCHY` | 场景层级结构（父子关系） |
| `BSCN_CHUNK_RESOURCES` | 资源引用表（网格/纹理/材质） |
| `BSCN_CHUNK_SCENE_NODES` | 场景节点变换 + 网格引用 |
| `BSCN_CHUNK_MESH_DATA` | 可选（R612）：静态网格几何载荷（顶点 32B/个 + u32 索引）。仅当保存端提供几何源（`SerializeOptions.read_mesh_geometry`，生产接线 `asset_mesh_geometry_reader` = GPU 缓冲回读）时发出；旧读取端按未知 chunk 跳过，故不升版本。加载进 `Scene.mesh_geometry` CPU 存储，`asset_scene_rebuild_meshes` 重建 GPU 缓冲（清单网格条目=槽位权威，AABB 从几何重算） |
| `BSCN_CHUNK_SKIN_MESH_DATA` | 可选（R613）：蒙皮网格几何载荷——MESH_DATA 的蒙皮对应物（同记录布局，顶点 64B/个 = pos3+nrm3+uv2 f32 + joints u32x4 + weights f32x4，槽位空间独立）。生产接线 `asset_skinned_mesh_geometry_reader`；加载进 `Scene.skinned_mesh_geometry`，`asset_scene_rebuild_skinned_meshes` 重建（清单 `BSCN_RES_SKINNED_MESH` 条目=槽位权威，蒙皮网格无 AABB）。RESOURCES 清单同步覆盖蒙皮条目（u0/u1/u2 = index/vertex 计数 + material_idx，旧加载端对未知资源类型惰性保留） |
| `BSCN_CHUNK_SKELETON` | 可选（R614）：骨架本体——u32 joint_count（1..255）+ 每关节 u32 parent（< count 或 ~0u=根/非关节父）+ 每关节 16×f32 inverse_bind（全有限）。CPU 常驻数据，场景有合法骨架即发射（无需 reader 回调）；不合规骨架（超限/父索引越界/inverse_bind 非有限）告警跳过，不产出加载端会拒的文件。加载进 `Scene.joint_parents/inverse_bind`（glTF 加载端同款单分配布局，一次 free 覆盖） |
| `BSCN_CHUNK_ANIMS` | 可选（R614）：动画片段——u32 clip_count（1..64）+ 每片段 {duration, loop, 通道×{joint_index, path(0..2), interp(0..1), keyframes×{time, value[4]}}, 事件×{time, name}}。仅随 SKELETON 发射（通道索引关节；孤儿 ANIMS 文件拒载）；写出端校验与加载端一致（时长/关键帧时间与值/事件时间全有限、每通道 1..256 关键帧、path/interp 合法），不合规片段集告警跳过 ANIMS；加载后交叉校验 joint_index < joint_count；运行态（time/playing）不入盘，载入片段如 glTF 新载（time 0、playing） |

**核心 API：**

```c
/* 保存为 BSCN 二进制 */
bool scene_save_binary(const World *w, const Scene *s,
                       const char *path, const SerializeOptions *opts);

/* 加载 BSCN 二进制 */
bool scene_load_binary(World *w, Scene *s, const char *path);

/* 导出为 JSON（调试用） */
bool scene_save_json(const World *w, const Scene *s,
                     const char *path, const SerializeOptions *opts);

/* 加载 JSON */
bool scene_load_json(World *w, Scene *s, const char *path);

/* Prefab 保存 + 实例化 */
bool scene_save_prefab(const World *w, const Entity *entities,
                       u32 count, const char *path);
bool scene_instantiate_prefab(World *w, Scene *s,
                              const char *path, Vec3 position);
```

**恢复消费（R615）：** 加载得到的 Scene 经 `asset_scene_restore(ctx, scene, texture_base_dir)` 一次调用重建全部 GPU 面存储——按依赖序组合：清单材质（R606）→ 静态网格缓冲（R612）→ 蒙皮网格缓冲（R613）→ 纹理重绑（R607，尽力而为）；骨架/片段为 CPU 数据已在 Scene 中就位（R614），调用方传 `skeleton_set_joints`。任一重建步报腐败即 false（场景保持有效但可能部分重建，应 `asset_scene_free` 丢弃而非渲染）；无清单老文件空转为诚实空场景。demo N 键由此替换渲染场景（temp-scene-move，镜像 R381 temp-world；失败保旧场景）。

### 11.2 集成策略

主循环中的场景存储采用双文件策略：

| 文件 | 格式 | 内容 |
|------|------|------|
| `scene_save.bscn` | BSCN 二进制 | ECS 实体 + 组件 + 场景图 |
| `scene_state.bin` | 原始二进制 | 相机/太阳/曝光/物理体状态 |

`scene_state_save()` 仅在完整写入且关闭文件成功后返回成功，关闭阶段才发现的缓冲 I/O 错误会返回给调用方，避免将未持久化的运行时状态当作有效存档；写入前还会验证实际序列化的相机、全局和刚体浮点字段均有限，非法运行时值会在打开目标文件前失败，从而保留已有可恢复检查点。该校验仅在显式保存时按刚体数线性执行，不增加帧内成本或分配。

`scene_state_load()` 将二进制存档中的全部浮点字段视为不可信输入：完整 `Camera`、太阳/曝光/渲染倍率、各版本刚体的位置/速度/质量/半尺寸/弹性与可选水位必须均为有限值；任一 NaN/Inf 都拒绝整个存档并恢复加载前运行时状态，避免污染渲染、物理或诊断计算。水位开关固定编码为一个 `u8`，只接受 `0` 或 `1`，不把任意磁盘字节直接写入 C `bool`。检查只在显式加载时线性执行，不增加帧内成本或分配。

快捷键：`B` 保存 / `N` 加载 / `Shift+B` 导出 JSON

**单元测试：** `tests/test_scene_serial.c` (92 测试用例，覆盖 BSCN 魔数/版本、加载回滚、截断/溢出、组件类型计数与非有限浮点边界、资源清单、prefab、JSON 格式)

---

## 12. GPU-Driven 渲染管线 (`engine/src/renderer/`)

### 12.0 Camera 与 CPU 视锥剔除 (`camera.c` / `cull.c` / `frustum_cull.c`)

Camera 模块提供视角/投影矩阵计算；CPU 视锥剔除提供 Gribb-Hartmann 平面提取、AABB/球体/点测试以及批量剔除 API：

```c
typedef struct { Vec4 planes[6]; } Frustum;
typedef struct { Vec3 min, max; } CullAABB;

Frustum frustum_from_vp(Mat4 vp);
bool    frustum_test_aabb(const Frustum *f, Vec3 mn, Vec3 mx);
u32     frustum_cull_batch(const Frustum *f, const CullAABB *aabbs, u32 count, u32 *vis);
```

**单元测试：** `tests/test_camera_frustum.c` (14 测试用例，覆盖 Camera 初始化/投影矩阵、Frustum 平面提取、点/AABB/球体测试、批量剔除)

**单元测试：** `tests/test_lighting.c` (11 测试用例，覆盖点光/方向光添加、溢出钳制、清除、空场景剔除、单光可见性、背后相机剔除、多光可见性筛选、网格偏移结构验证)

### 12.1 Indirect Draw (`indirect_draw.c` / `indirect_draw.h`)

GPU 驱动的间接绘制系统，通过单次 GPU 调用执行所有可见对象的绘制。

**核心结构：**

```c
typedef struct {
    u32 index_count;
    u32 instance_count;
    u32 first_index;
    i32 vertex_offset;
    u32 first_instance;
} DrawIndexedIndirectCmd;

typedef struct {
    RHIBuffer   all_draws_buf;      /* 全部 draw 命令 */
    RHIBuffer   visible_draws_buf;  /* 压缩后可见 draw 命令 */
    RHIBuffer   draw_count_buf;     /* 原子计数器 */
    RHIBuffer   visibility_buf;     /* 每对象可见性标志 */
    RHIPipeline compact_pipeline;   /* 压缩 compute shader */
    u32         max_draws;
    u32         current_draw_count;
    bool        ready;
} IndirectDrawSystem;
```

**API：**

| 函数 | 说明 |
|------|------|
| `indirect_draw_init(sys, dev, max)` | 初始化缓冲区 + compact 管线 |
| `indirect_draw_upload(sys, dev, cmds, n)` | 上传 draw 命令到 GPU |
| `indirect_draw_upload_visibility(sys, dev, flags, n)` | 上传可见性标志 |
| `indirect_draw_compact(sys, dev, cmd)` | dispatch 压缩 shader |
| `indirect_draw_execute(sys, dev)` | 单次间接绘制 |
| `indirect_draw_destroy(sys, dev)` | 释放资源 |

### 12.2 GPU Frustum Culling (`gpucull.c` / `gpucull.h`)

GPU 视锥剔除系统，使用 compute shader 并行测试对象可见性。

**核心结构：**

```c
typedef struct {
    RHIDevice  *device;
    RHIPipeline cull_pipe;       /* 视锥剔除 compute 管线 */
    RHIBuffer   object_ssbo;     /* 对象位置 + 包围球半径 */
    RHIBuffer   visible_ssbo;    /* 可见对象索引输出 */
    RHIBuffer   count_buf;       /* 可见对象计数 */
    u32         object_count;
    bool        ready;
} GPUCullSystem;
```

| 常量 | 值 |
|------|------|
| `GPUCULL_MAX_OBJECTS` | 4096 |

**API：**

| 函数 | 说明 |
|------|------|
| `gpucull_init(gc, dev)` | 初始化 compute 管线 + 缓冲区 |
| `gpucull_update_objects(gc, pos, radii, n)` | 上传对象位置 + 半径 |
| `gpucull_dispatch(gc, cmd, vp)` | dispatch 视锥剔除 compute |
| `gpucull_get_results(gc, &count)` | 获取可见对象数 |
| `gpucull_shutdown(gc)` | 释放资源 |

### 12.3 Mega-Buffer 构建

主循环初始化时将场景 mesh 合并为单一 VBO/IBO：

1. 遍历所有场景节点，统计总顶点数 / 索引数
2. 映射每个 mesh 的 VBO/IBO，变换顶点到世界空间
3. 重映射索引（加顶点偏移）
4. 生成 `DrawIndexedIndirectCmd` 条目
5. 创建组合 GPU 缓冲区 + 初始化 IndirectDraw 系统
6. **按材质分组：** 相同 `material_idx` 的 draw commands 收集到独立的 `IndirectDrawSystem` 实例（最多 64 个材质组）

**优势：** 消除每对象 `u_model` 矩阵更新，配合间接绘制实现单 draw call 渲染全部静态场景 mesh。
静态节点在 bake 阶段已预变换到 world space；动态/skinned 节点不进入该批次，继续使用 direct
路径。当前不为静态批次引入逐节点 transform indirection，避免每顶点矩阵读取和额外的双后端
descriptor/上传成本。

**Per-Material 批量应用范围：**

| 渲染通道 | 优化方式 |
|------|------|
| CSM 阴影 | 单次间接绘制（全场景共享深度管线） |
| 点光源阴影 | 每面单次间接绘制（6L 次 draw call） |
| Deferred G-Buffer | 每材质单次间接绘制（M 次 draw call）；R560 另以 64B skinned 顶点变体覆盖 procedural/glTF 蒙皮，并写 RT3 逐骨骼 NDC velocity |
| 前向场景 | 每材质单次间接绘制（M 次 draw call） |

### 12.4 Occlusion Culling 遮挡剔除 (`occlusion_cull.c` / `occlusion_cull.h`)

Hi-Z 遮挡剔除系统，通过深度金字塔纹理实现 GPU 端对象可见性查询，CPU 端提供 1 帧延迟的可见性读back。

**核心结构：**

```c
#define OCCLUSION_MAX_OBJECTS 16384

typedef struct {
    Vec3 min;
    f32  _pad0;
    Vec3 max;
    f32  _pad1;
} ObjectAABB;

typedef struct {
    RHITexture  hi_z_texture;       /* Hi-Z 深度金字塔纹理 (R32F, mipchain) */
    u32         hi_z_width;
    u32         hi_z_height;
    u32         hi_z_levels;
    RHIBuffer   aabb_buffer;        /* SSBO: ObjectAABB[max_objects] */
    RHIBuffer   visibility_buffer;  /* SSBO: u32[max_objects] (0=occluded, 1=visible) */
    RHIPipeline hi_z_pipeline;      /* Hi-Z 生成 compute 管线 */
    RHIPipeline cull_pipeline;      /* 遮挡剔除 compute 管线 */
    RHISampler  hi_z_sampler;
    RHIDevice  *device;
    u32         object_count;
    bool        enabled;
    u32        *visibility_readback; /* CPU 读back（上一帧结果） */
} OcclusionCullSystem;
```

**API：**

| 函数 | 说明 |
|------|------|
| `occlusion_cull_init(sys, dev, w, h)` | 初始化 Hi-Z 纹理 + compute 管线 |
| `occlusion_cull_upload_aabbs(sys, aabbs, n)` | 上传对象 AABB 到 GPU |
| `occlusion_cull_generate_hi_z(sys, cmd, depth)` | 生成 Hi-Z 深度金字塔 |
| `occlusion_cull_dispatch(sys, cmd, vp, n)` | dispatch 遮挡剔除 compute |
| `occlusion_cull_is_visible(sys, idx)` | CPU 端查询对象可见性（1 帧延迟） |
| `occlusion_cull_visible_count(sys)` | 统计可见对象数量 |
| `occlusion_cull_shutdown(sys)` | 释放资源 |

**单元测试：** `tests/test_occlusion_visibility.c` (13 测试用例，覆盖可见性查询边界条件：全可见、部分遮挡、全遮挡、越界返回可见、禁用返回可见、NULL readback 返回可见、可见对象计数)

### 12.5 GPU 粒子 (`particles.c` / `particles.h`)

粒子更新和存活筛选均在 GPU 上执行。渲染使用一个 `DrawIndirectCommand`
和紧随其后的存活槽位索引表，正常路径只为存活粒子调度顶点着色器，避免
8,192 个空槽位的顶点调用。

当 cull compute 管线不可用时，初始化会预填同一缓冲的 identity 索引及完整
indirect 命令，并继续绑定 `DrawBuf` 后走 indirect draw；因此 fallback 不会
读取未绑定 SSBO，也不会改变顶点着色器的数据契约。indirect 命令缓冲本身是
渲染必需资源，创建失败会使粒子系统初始化失败而非发布半初始化状态。

**单元测试：** `tests/test_particles.c` (2 测试用例，覆盖 fallback indirect
命令头、完整 identity 索引表及短缓冲不修改)

### 12.6 Terrain 地形系统 (`terrain.c` / `terrain.h`)

程序化地形生成、高度查询、编辑与侵蚀系统。

**核心结构：**

```c
typedef struct {
    RHIDevice  *device;
    RHIPipeline pipeline;
    RHIBuffer   vbo;
    RHIBuffer   ibo;
    u32         index_count;
    u32         grid_size;        /* 网格分辨率（正方形） */
    f32         scale;            /* 世界空间尺寸 */
    f32         height_scale;     /* 高度缩放 */
    f32        *heightmap;        /* CPU 高度图 (grid_size²) */
    u32         modify_count;     /* 编辑计数 */
    f32         total_delta;      /* 累计变化量 */
    u32         edit_quadrant[4]; /* 象限编辑计数 */
} Terrain;
```

**CPU API（可独立测试）：**

| 函数 | 说明 |
|------|------|
| `terrain_get_height(t, x, z)` | 双线性插值高度查询 |
| `terrain_modify_height(t, x, z, r, s)` | 半径内高度修改（二次衰减） |
| `terrain_flatten(t, x, z, r)` | 半径内平均化平坦 |
| `terrain_erode(t, x, z, r, iter)` | 水力侵蚀模拟 |
| `terrain_noise_stamp(t, x, z, r, s, seed)` | 程序化噪声图章 |
| `terrain_generate(t, preset)` | 5 种预设地形生成 |

**单元测试：** `tests/test_terrain.c` (18 测试用例，覆盖 NULL 安全、中心采样、均匀高度图、双线性插值、角点铗位、高度修改/衰减、平坦化、侵蚀峰值削减、5 种预设生成、噪声图章、象限跟踪)

### 12.7 Input 输入状态机 (`engine/src/platform/input.c` / `input.h`)

跨平台输入状态管理，支持键盘、鼠标、滚轮、手柄的边沿检测（just pressed / just released / held）。

**状态编码：**

| 值 | 含义 | `key_down` | `key_pressed` | `key_released` |
|------|------|------------|--------------|----------------|
| 0 | 抬起 | ✖ | ✖ | ✖ |
| 1 | 刚释放 | ✖ | ✖ | ✔ |
| 2 | 持续按住 | ✔ | ✖ | ✖ |
| 3 | 刚按下 | ✔ | ✔ | ✖ |

**API：**

| 函数 | 说明 |
|------|------|
| `input_init(s)` | 零初始化 |
| `input_new_frame(s)` | 帧状态衰减 + 增量清除 |
| `input_set_key(s, key, pressed)` | 设置按键状态 |
| `input_set_mouse(s, x, y)` | 更新鼠标位置 + 增量 |
| `input_set_scroll(s, dx, dy)` | 累积滚轮增量 |
| `input_set_pad_button(s, pad, btn, pressed)` | 手柄按键状态 |

**单元测试：** `tests/test_input.c` (20 测试用例，覆盖初始化、状态转换全周期、宏检测、帧衰减、鼠标位置/增量、滚轮累积、越界安全、手柄按键、多键同时)

---

## 13. Render Graph 声明式渲染管线 (`engine/src/renderer/`)

### 13.1 概述

声明式渲染管线图，支持自动依赖推导、死路径剔除、拓扑排序和生命周期别名。

**核心特性：**
- 声明式 pass/resource 图构建
- 自动依赖推导（读访问依赖声明顺序中的最近生产者；若 pass 需读取并覆写同一逻辑资源，必须同时声明 read 与 write）
- 死路径剔除（未消费的输出对应的 pass 被自动裁剪）
- Kahn 拓扑排序保证执行顺序
- 纹理池生命周期别名（相同尺寸/格式的纹理可复用同一 GPU 资源）

**单元测试：** `tests/test_render_graph.c`（覆盖读写链、死路径零资源分配及高 fan-out 拓扑回归）

覆盖：创建/销毁、pass/resource 声明、依赖推导与执行顺序、同资源读写后处理链、死路径剔除与零 GPU 资源分配、执行回调、Reset 复用、资源查找、统计信息。

---

## 14. Command Buffer 命令缓冲区 (`engine/src/renderer/cmd_buffer.c`)

多线程渲染命令录制系统，支持并行录制、排序和 RHI replay。

**核心结构：**

```c
#define CMD_BUFFER_MAX_COMMANDS 4096
#define PARALLEL_RENDERER_MAX_THREADS 16

typedef struct {
    RHICmdBuffer  cmds[CMD_BUFFER_MAX_COMMANDS];
    u32           count;
} CmdBuffer;

typedef struct {
    CmdBuffer thread_buffers[PARALLEL_RENDERER_MAX_THREADS];
    u32       thread_count;
    u32       sort_key_counter;
} ParallelRenderer;
```

**API：**

| 函数 | 说明 |
|------|------|
| `parallel_renderer_init(pr, thread_count)` | 初始化并行录制器 |
| `parallel_renderer_get_buffer(pr, thread_idx)` | 获取线程专属命令缓冲 |
| `parallel_renderer_record_draw/pr/bind_*/push_*` | 录制各类渲染命令 |
| `parallel_renderer_submit(pr, cmd)` | 合并、排序并提交到 RHI |
| `parallel_renderer_frame_reset(pr)` | 帧结束时重置所有缓冲 |

**设计要点：**
- 每线程独立的 `CmdBuffer`，无锁录制
- 命令使用 `sort_key` 排序（插入排序），保证透明对象正确顺序
- `cmd_draw` 的 `first_vertex` 与 indexed draw 的 `first_index`/`vertex_offset` 均在 replay 时 1:1 转交 RHI；非零顶点基址支持 mega-buffer 子网格
- 溢出时静默丢弃（`CMD_BUFFER_MAX_COMMANDS = 4096`）
- `ParallelRenderer` 约 9MB，必须堆分配（栈分配会溢出）

**单元测试：** `tests/test_cmd_buffer.c` (覆盖生命周期、init 参数钳制、null 安全、draw/draw_indexed/bind_pipeline/bind_buffers/bind_uniform_and_texture 录制、非零 `first_vertex` replay、scissor/viewport、push_constants、溢出丢弃、混合命令序列、sort_key 分配)

---

## 15. 异步资源加载器 (`engine/src/asset/async_loader.c/h`)

多线程异步 I/O 系统，支持优先级调度、文件加载回调和解码管线。

**核心 API：**
- `async_loader_init(thread_count, vfs)` — 初始化 I/O 线程池
- `async_loader_request(path, callback, user_data)` — 提交异步加载请求（默认优先级）
- `async_loader_request_priority(path, callback, user_data, priority)` — 提交带优先级的加载请求（priority 越小越优先）
- `async_loader_request_range(path, offset, length, callback, user_data)` — 范围加载；`length == 0` 时从 `offset` 读取至文件末尾
- `async_loader_request_range_priority(...)` — 带优先级的范围加载
- `async_loader_tick()` — 主线程回调分发，每帧调用
- `async_loader_shutdown()` — 关闭线程池

**优先级调度 (R103)：**
- 请求队列从 FIFO 改为最小堆（min-heap），按 `priority` 字段排序
- 高优先级请求（如 mipmap level 0）优先出队，低优先级（如远距离 mipmap）延后
- 堆操作 O(log N) 入队/出队，与 FIFO 的 O(1) 入队相比增加少量开销，但保证关键资源优先加载
- Mipmap 内存预算准入以剩余容量比较，避免 `resident_bytes + level_size` 在 `usize` 极值回绕后错误超额保留；异步 update 与同步 force 路径采用同一 O(1) 检查

**解码管线 (R103/R104/R450)：**

新增 `decode_pipeline.c/h`，2-worker 解码线程池：
- `decode_pipeline_init(worker_count)` — 初始化解码线程池
- `decode_pipeline_submit(data, size, format, callback, user_data)` — 提交解码任务
- `decode_pipeline_tick()` — 主线程轮询已完成的解码结果
- `decode_pipeline_shutdown()` — 关闭解码线程池

解码流程：
1. I/O 线程从磁盘读取原始文件数据
2. 将原始数据提交到解码管线的优先级队列（R104-1：优先级排序插入，低值=高优先级，与异步加载器 min-heap 一致）
3. 解码 worker 调用 `stb_image` 解码 + mipmap 生成
4. 解码完成后将像素数据放入完成队列
5. 主线程 `decode_pipeline_tick()` 取回解码结果，回调上层上传 GPU

**生命周期：**
1. 启动时创建 VFS 并初始化 loader（2 个 I/O 线程）+ 解码管线（2 个解码 worker）
2. 主循环每帧 `tick()` 处理 I/O 完成回调 + `decode_pipeline_tick()` 处理解码完成回调
3. 关闭时 `shutdown()` 等待 I/O/解码线程退出，并同步交付尚未由 `tick()` 分发的最终回调：普通 READY 请求和已完成纹理解码请求均保留数据所有权转交，未完成请求以 `(NULL, 0)` 通知；每个已接受请求至多回调一次

普通整文件请求读取合法空文件时交付一次非 NULL、size 为 0 的 owned buffer，回调仍须释放该 buffer；不能将其与缺失文件的 `(NULL, 0)` 失败通知混淆。纹理解码和 range 请求仍执行各自的格式与边界校验。

**单元测试：** `tests/test_async_loader.c` (18 个用例，覆盖基本加载、空文件成功回调、取消、范围读至文件末尾、优先级出队顺序、解码管线端到端，以及关闭时 queued/READY/decode-ready completion 的一次性回调交付)

---

## 15. 任务并行视锥剔除 (`engine/src/task/task.c/h` + `main.c`)

TaskSystem 提供 Chase-Lev work-stealing 线程池，支持任务依赖和优先级。主循环集成了并行可见性计算：

**生命周期约束 (R451)：**
- 进程中同时只能存在一个 `TaskSystem`；创建操作以原子 compare-and-exchange 取得所有权，第二个 live instance 返回 `NULL`
- `task_system_destroy()` 在所有 worker 退出且任务池释放后归还该所有权，因此后续 engine 生命周期可以重新创建 task system
- 此约束避免全局 task-lifetime registry 指向错误 task pool；只影响创建/销毁边界，不增加提交、窃取或等待热路径开销

**NodeSphere 缓存：**
- 启动时预计算每个场景节点的包围球 `(cx, cy, cz, r)`
- 无效节点标记 `r = -1.0f`，跳过计算

**VisTaskCtx + vis_task_fn：**
- 将节点范围分为 `worker_count` 个 chunk
- 每个 chunk 执行视锥测试 + LOD 距离剔除
- 写入 `node_vis[]`（线程安全，每个索引独立）

**应用：** 前向渲染 + Deferred G-Buffer 的可见性循环

**音频监听者更新：** 主循环每帧调用 `audio_system_update` 同步相机位置和朝向到音频系统

**单元测试：** `tests/test_task.c` (6 测试用例)

覆盖：单任务、批量任务(100)、上下文传递、句柄提交、优先级、worker 计数查询。

---

## 16. 网络包序列化 (`engine/src/network/packet.c/h`)

小端序二进制包序列化协议，用于网络通信。

**包头布局（12 字节）：**
```
[sequence:4 LE][ack:4 LE][size:2 LE][type:1][flags:1]
```

**支持的类型：** `u8`, `u16`, `u32`, `f32`, 原始字节流

**特性：**
- 显式小端编码（主机字节序无关）
- 写边界检查（溢出保护）
- 解析时严格校验 header 声明的 payload 长度与实际 datagram 一致，拒绝截断与隐藏尾随字节
- `PACKET_RELIABLE | PACKET_ORDERED` 标志位
- MTU 安全载荷（最大 1400 字节）
- 可靠窗口的发送序列、累计 ACK 与待回传 ACK 均按 UDP peer 隔离：来自 peer A 的 ACK 只确认发往 A 的 in-flight packet；接收端仅在可靠序列连续时推进 cumulative ACK。发送序列使用独立固定状态表，不受接收重排槽 LRU 回收影响；该表在 replicator 生命周期内不重置已分配目标，第 9 个目标被显式拒绝以避免无 generation 的序列空间歧义

**单元测试：** `tests/test_packet.c` (15 测试用例，覆盖序列化/反序列化、边界检查、NULL 安全、截断处理)

覆盖：header 序列化/反序列化、各类型往返正确性、混合类型、溢出保护、空载荷。

---

## 17. 网络套接字模块 (`engine/src/network/network.c/h`)

跨平台 UDP/TCP 网络层（Linux: BSD sockets + poll, Windows: Winsock2 + WSAPoll）。

**核心 API：**
- `net_init()` / `net_shutdown()` — 平台初始化（Windows WSAStartup）
- `net_udp_create(bind_port)` — 创建 UDP 套接字
- `net_tcp_connect(host, port)` / `net_tcp_listen(port, backlog)` — TCP 连接/监听
- `net_tcp_accept(listener, out_addr)` — TCP 接受连接
- `net_send()` / `net_recv()` — TCP 收发
- `net_sendto()` / `net_recvfrom()` — UDP 收发（带地址）；超长数据报在 POSIX/Winsock 均截断并消费，返回接收缓冲长度，调用方可用最大长度 +1 的缓冲识别超包
- `net_set_nonblocking(s, nonblock)` — 非阻塞模式
- `net_poll(fds, count, timeout_ms)` — I/O 多路复用
- `net_address_resolve(hostname, port, out)` — DNS 解析

NetRep peer 持久化要求每个 `.peer` 输出文件名完整容纳于内部 512-byte 路径缓冲；无法完整表示的目录/主机组合会在创建文件前报告失败，不会写入截断名称。目录基线成功写完当前集合后，会清理陈旧的 `peer_*.peer` 文件，故轮转后已驱逐的 peer 不会在下一次加载时复活。导入会拒绝端口溢出及 NaN/Inf RTT 记录，避免无效文本污染运行时诊断状态。RTT 字段读写与 `LC_NUMERIC` 无关（`break_strtod_c` 解析、`break_c_decimal` 规范化输出），逗号小数 locale 下写出的文件仍使用 `.`，跨主机可移植（`peer_file_decimals_are_locale_independent`）。单文件基线读取会确认读取和关闭成功，失败时恢复原有运行时 peer 表；读取目录时同样只打开能完整组合的 `.peer` 与 `delta.log` 路径，避免把截断前缀文件解析为其他 peer，且目录无法打开或任一已打开 `.peer` 读取/关闭失败时不清空已加载的运行时 peer 基线，成功扫描后才以目录快照替换。全量 checkpoint、目录基线和增量日志均在全部写入及关闭成功后才报告成功；缺失增量日志仍可选，但已打开日志的 I/O 失败会恢复已应用的 delta，供调用者重试。

**特性：**
- 统一跨平台 API（`NetSocket` 不透明句柄）
- 非阻塞模式支持
- poll/WSAPoll 多路复用（小数组栈分配，大数组堆分配）
- IPv4 地址解析（getaddrinfo）

非阻塞 UDP 的 `net_sendto()` 完成不保证对端接收队列立即可读；调用方必须用 `net_poll()` 或协议状态条件等待，不能把一次 `NET_WOULD_BLOCK` 当作永久失败。NAT/voice 的真实 UDP 测试同样遵守该约定，且仍要求合法包送达、伪造/重放包被实际拒绝。

**单元测试：** `tests/test_network.c` (7 测试用例)

覆盖：init/shutdown、UDP 创建/关闭、地址解析、localhost 解析、UDP 回环收发、poll 超时、poll 可读检测。

---

## 模块依赖总览

```
┌─────────────────────────────────────────────────────┐
│                    Application Logic                         │
├─────────┬──────────┬──────────┬──────────┬──────────┤
│ Script  │  ECS     │ Physics  │  Audio   │  Task    │
├─────────┴──────────┴──────────┴──────────┴──────────┤
│              Renderer (56 files)                      │
├──────────────┬───────────────────────────────────────┤
│  Animation   │   Asset / VFS / Async Loader         │
├──────────────┴───────────────────────────────────────┤
│              Audio (miniaudio + 3D Spatial)          │
├──────────────────────────────────────────────────────┤
│              UI (Font + DebugUI)                      │
├──────────────────────────────────────────────────────┤
│              RHI (OpenGL / Vulkan)                    │
├──────────────────────────────────────────────────────┤
│              Network (UDP/TCP + Packet Serialization) │
├──────────────────────────────────────────────────────┤
│              Task System (Work-Stealing Pool)        │
├──────────────────────────────────────────────────────┤
│              Math                                     │
├──────────────────────────────────────────────────────┤
│              Platform (Window / Input / Time / FS)    │
├──────────────────────────────────────────────────────┤
│              Core (Types / Alloc / Log / Assert)      │
└──────────────────────────────────────────────────────┘
```


**七项additive活动当前补充（2026-12-31）：** `ea2c5654` 以tail 4交付最多七项ADDITIVE活动，第八项ADDITIVE在分配前原子拒绝且完整state与五份深尾字节不变，OVERRIDE-only守卫不变。自然第七项从4/4单次扩容4→8且realloc为1，旧四项字节保留；强制第七项扩容OOM保持完整state、pointer/capacity/count和四份深尾字节，重试成功，OVERRIDE第八项仍接受。七项独立time/speed/loop/event/TRS，第七项使用additive-neutral seed；weights **271765/675361351、271765/675361351、1121525/675361351、4773925/675361351、21578141/675361351、107890705/675361351、539453525/675361351**，输出 **87233384943/5402890808、5230046531/675361351**，逐帧 **7→6→5→4→3→2→1** 后为 **133/8、8**。第七/第六/第五/第四/第三/第二/当前项缺失分别为 **20689917659/2701445404、1993325381/675361351**，**79681035593/5402890808、4690593006/675361351**，**21511646797/1350722702、5143733967/675361351**，**87042427943/5402890808、5215724756/675361351**，**43602673409/2701445404、5227803481/675361351**，**87230123763/5402890808、5229774766/675361351**，**87232297883/5402890808、5230046531/675361351**，第七项time均为 `.00390625`。bone1保持 **6/2/90°Z**，公开nlerp首帧z/w **0.0830484342/0.9965455120**、最终 **0.0651221584/0.9978772993**。逐帧单项提升保留第七项全部metadata；zero-weight/no-pose、loop/reverse-wrap和零duration/反向dt均有回归。layer/additive/blend/multilayer输出 **119650729791/10805781616、6580769233/1350722702**，基层保持 **6/2**、identity及bone1旋转；旧两至六项ADDITIVE、OVERRIDE及FIFO不变。`tests/test_animation.c` 当前 **180/180**、locomotion **10/10**、aim **5/5**，focused CTest **5/5 PASS**，注册 **704**；十三类23个有效变异轮均目标RED并精确恢复，显式manifest验证 **13 classes + 23 rounds + 1 exclusion + 8 PASS invariant groups + 0 findings**，24项负向自测通过。class 2同一state-local-seed变异在缺失第七项时另取得neutral position **20689917659/2701445404**、scale **1993325381/675361351** RED，主场景全通道bone0 TRS、首末公开旋转及缺失场景time/event均为PASS不变量；类6终态active_count 1/current clip 7、class 10普通acceptor的旧五份深尾和未移动pointer为PASS，独立覆盖旧tail子变异另取得五份深尾RED；class 11未触及字段及OVERRIDE清零均为PASS，position-only弱变异单独排除，生产与Task 1正式测试diff为0。**八项ADDITIVE、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**仍开放；动态参考差分与真实GPU未验收。


**八项additive活动当前补充（2026-12-31）：** `824ef510` 以tail 5交付最多八项ADDITIVE活动，active_count最大8，第九项ADDITIVE在分配前原子拒绝且完整state与六份深尾字节不变，第九项OVERRIDE仍拒绝。正常第八项复用capacity 8、pointer不变且realloc为0；强制capacity 5的第八项OOM保持完整state、pointer/capacity/count和五份深尾字节，重试成功并增长到capacity 10。八项独立time/speed/loop/event/TRS，第八项使用additive-neutral seed；weights **107890705/1089135283628、107890705/1089135283628、438356945/1089135283628、1809019825/1089135283628、7700341025/1089135283628、34805541433/1089135283628、174027707165/1089135283628、870138535825/1089135283628**，输出 **157029654930259/8713082269024、2381161824089/272283820907**，公开nlerp首帧z/w **0.0430188721/0.9990742598**，逐帧 **8→7→6→5→4→3→2→1** 后为 **37/2、9** 与 **0.0326840182/0.9994657348**。bone1保持 **6/2/90°Z**。第八/第七/第六/第五/第四/第三/第二/当前项缺失分别为 **70015801347759/8713082269024、3433677545581/1089135283628**，**71118649910617/4356541134512、605748646669/77795377402**，**154593267029949/8713082269024、9350619589191/1089135283628**，**39151534043471/2178270567256、339065926152/38897688701**，**22422470591037/1244726038432、9519220236881/1089135283628**，**11215621143331/622363019216、680269327319/77795377402**，**157028360241799/8713082269024、9524539405651/1089135283628**，**157029223367439/8713082269024、2381161824089/272283820907**，第八项time均为 `.001953125`。layer/additive/blend/multilayer输出 **209308148544403/17426164538048、2925729465903/544567641814**，基层保持 **6/2**、identity及bone1旋转。逐帧单项提升保留第八项全部metadata；zero-weight/no-pose、loop/reverse-wrap和零duration/反向dt均有回归，旧两至七项ADDITIVE、二至八项OVERRIDE及FIFO不变。`tests/test_animation.c` 当前 **187/187**、locomotion **10/10**、aim **5/5**，focused CTest **5/5 PASS**，注册 **704**；十三类19个有效变异轮均目标RED并精确恢复，显式manifest验证 **13 classes + 19 rounds + 9 exclusions + 0 findings**，34项自测（33项负向及1个有效fixture）通过。每轮临时探针加正式套件为188项且CTest exit 8，恢复控制188/188。class 6终态active_count 1/current clip 8为PASS；class 8缺失neutral position为PASS，scale/time及主输出取得RED；class 10普通acceptor的旧六份深尾为PASS，独立第九项提交覆盖取得六份深尾RED；class 11 count/retry与未触及字段分别记录，OVERRIDE清零为PASS。新anchor `fill_bind_pose(eighth_pos, eighth_rot, eighth_scl, bc);` 仅由Task 1生产 `824ef510390e8111fb91e142adb6ef1acae761e6` 首次引入，既有两至七项ADDITIVE anchor不变。合同-only RED唯一finding为缺第102行，输出 **101 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **102 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **102 rows + 0 findings**，生产与Task 1正式测试diff为0。证据在 `build-animation-eight-active-additive/task2-mutations/`，仅source-derived与unit/CTest，未运行完整704、sanitizer、fuzz、Task 3或远端门禁。**复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**仍开放，QNX暂停且不读取凭据。


**八项additive实际恢复记录验证修正（2026-12-31，fix 1/5）：** runner恢复后实测两文件SHA-256并同步status和 `restoration.json`；validator逐轮读取实际记录，要求精确顶层键、精确两文件hash键、baseline/status一致、`matches_baseline=true`，并独立重算当前文件hash。缺失、部分/额外键、错误轮名、错误hash、false及文件漂移均记finding。既有19轮已同步实测值，新增8个保持status不变的负向用例后自测 **33/33（32负向+1有效fixture）**，真实证据 **13 classes + 19 rounds + 9 exclusions + 0 findings**。生产与Task 1正式测试未改，长期开放边界不变。


八项活动additive容量修复后证据再生成（2026-12-31）：原始19轮包未改写，历史完整保留在 `build-animation-eight-active-additive/task2-mutations-pre-capacity-fix/`；再生成前current-file验证为 **19 stale-hash findings**。新 `task2-mutations/` 基于 `9f17d121b2a97fc49f5d35f0aca690bd1ff2e606` 和 `g_clips[9]`，`engine/src/animation/animation.c` SHA-256为 `e6832339bf876eb8580a25ec6f174289f28924e2ea16e25be2406d28e8b8a751`，`engine/tests/test_animation.c` 为 `0f3ac306e1d4531e58795c5fb9d94df828dd9a18a05d07d8e47ce2c705b30530`。无 `--only` 过滤重跑19轮（55.02秒）均取得目标RED、CTest exit 8、PASS-control 188/188并精确恢复；当前validator输出 `validated_classes=13 validated_rounds=19 exclusions=9 findings=0`，34项自测（33项负向及1个有效fixture）全部OK。当前证据保留在 `build-animation-eight-active-additive/task2-mutations/`。


**repeat-last-key 当前补充（2026-12-31）：** `c28becc7` 交付逐层显式opt-in的 `repeat_last_key`、当前项 `repeat_count` 和setter，默认false/0。非循环正duration正向严格越过尾端保持最后key、反向严格越过首端保持第一key并锁存1；恰好端点不锁存，loop优先清count，零/负duration、缺失clip、零speed/dt不虚构完成。普通FIFO与活动transition旧尾端保持，fade-out/transition weight=0仍释放；play/stop/提升/crossfade/locomotion清count且保留配置。公开定长布局变化要求所有调用方整体重编译。

`tests/test_animation.c` 新增七项测试，覆盖API/原子性、正反向与loop、生命周期、FIFO/fade、transition和精确边界。Task 3八类共18个有效变异轮均目标RED并精确恢复，覆盖visible/zero-weight FIFO、fade释放、transition、play/提升、三种crossfade、两层locomotion、setter/default及无效duration；每轮locomotion/AIM和四个非animation focused CTest均PASS。恢复后animation **195/195**、locomotion **10/10**、aim **5/5**，focused CTest **5/5 PASS**，四文件与Task 2 diff为0；证据在 `build-animation-repeat-last-key/task3-mutations/`。合同-only RED为 **102 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **103 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **103 rows + 0 findings**。

本项只有source-derived与unit/CTest证据，未运行完整CTest、sanitizer、fuzz、archive、Task 4或远端门禁。**repeat-last-key已交付；start-after仍开放**。自动flags、独立per-animation flags、deferred queue、动态Cry参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity仍开放；Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


**start-after 当前补充（2026-12-31）：** `467d227b` 在 `AnimationLayer` 尾部交付 `queued_start_after` 和 `anim_layer_queue_start_after`。非空层内联后继pending时计queue_count而不计active_count，time/priority/event冻结；前项loop或已有非零repeat_count时在下一次evaluate帧首激活，本帧刚形成count不提前激活，loop防永久等待，激活后清count不回退。无repeat非循环前项到尾沿用普通FIFO提升新队首；空层首项和旧无delay入口仍立即激活，活动tail语义不变。pending与普通FIFO、即时transition、重复start-after、fade-in/out、mode和crossfade原子冲突，play/stop/locomotion清pending；ADDITIVE复用neutral-seed/shaping。公开定长布局变化要求所有调用方整体重编译，`g_clips[9]`未变。

`tests/test_animation.c` 新增六项测试，覆盖API/计数与原子拒绝、正反向repeat与冻结clock、loop、无repeat回退、ADDITIVE及生命周期。Task 2十类共 **24** 个有效变异轮均目标RED并精确恢复，覆盖两个repeat时序、三个pending推进字段、loop、激活退回、FIFO回退、两个计数、七个守卫、三个清理入口、活动tail/旧无delay和ADDITIVE两条路径；每轮build成功、animation exit 1、三项CTest exit 8，locomotion **10/10**和AIM **5/5**始终PASS。恢复后animation **201/201**、locomotion **10/10**、aim **5/5**，focused CTest **5/5 PASS**，四文件与Task 1一致；逐轮diff、原始日志/退出状态、PASS不变量与SHA恢复在 `build-animation-start-after/task2-mutations/`。合同-only RED为 **103 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **104 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **104 rows + 0 findings**。

本项只有source-derived与unit/CTest证据，未运行完整CTest、sanitizer、fuzz、archive、Task 3完整门禁、动态参考差分或远端门禁。**内联start-after后继已交付；tail链start-after与通用逐动画flags仍开放**。start-at-keytime、idle/move flags、deferred queue、Cry自动flags默认策略、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity仍开放；Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


**start-at-keytime 当前补充（2026-12-31）：** `b2a5a79d` 在 `AnimationLayer` 尾部交付 `queued_start_at_keytime/queued_keytime` 和 `anim_layer_queue_start_at_keytime`。非空层第一个内联后继pending时计queue_count而不计active_count，priority/event冻结；帧首物化后继 `keytime*duration` seek，并以前项归一化位置执行严格 `atold<key && atnew>key`，其中 `atold=atnew-0.000001f`。精确等于、大步进和反向不激活，loop可等待近端命中，零speed/key=0不伪造完成。激活后从keytime位置推进time/event/TRS，无repeat非循环前项到尾按FIFO提升并保留time3。普通FIFO、即时transition、start-after、重复keytime、fade/mode/crossfade及活动tail冲突原子拒绝，play/stop/locomotion清理，ADDITIVE复用neutral-seed/shaping，旧start-after/no-delay不变。公开定长布局变化要求所有调用方整体重编译，`g_clips[9]`未变。

`tests/test_animation.c` 新增六项测试，覆盖API/计数与原子拒绝、精确端点/近端激活/seek/event/promote、大步进/反向、loop/零speed、无repeat回退、ADDITIVE及生命周期。Task 2十类共 **24** 个有效变异轮按类为 **2/2/2/2/2/3/4/3/2/2**，均目标RED并精确恢复；每轮build成功、animation exit 1、三项CTest exit 8，locomotion **10/10**和AIM **5/5**始终PASS。恢复后animation **207/207**、locomotion **10/10**、aim **5/5**，focused CTest **5/5 PASS**，四文件与Task 1一致；逐轮diff、原始日志/退出状态、RED/PASS目标与SHA恢复在 `build-animation-start-at-keytime/task2-mutations/`。

合同-only RED为 **104 delivered + 14 open + 32 kept + 9 documents + 1 finding**，仅缺第105行。其后误选不存在的 `&&` anchor形式，两半各出现一次literal-not-found finding；根因是文档anchor选择错误，并非生产行为缺失。现统一采用实际稳定条件 `if (L->queued_start_at_keytime) {`，pickaxe仅返回Task 1 `b2a5a79d97138a0aaab4e2186932bfadf9f75157`；更正后树半 **105 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **105 rows + 0 findings**，生产、正式测试、四文件hash和两个validators未改。内联keytime已交付；**空层首项seek、tail链start-after/keytime与通用逐动画flags仍开放**。idle/move、deferred queue、自动flags、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity仍开放；Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


**initial-keytime 当前补充（2026-12-31）：** `11e80d36` 交付 `CRY-ANIM-INITIAL-KEYTIME-001`。空层首项立即active且queue/active count均为1，`has_queued_clip=false`；独立 `initial_keytime_pending/initial_keytime` 与queued后继、delay/transition计数隔离，非空keytime、start-after和无delay路径保持。首次evaluate只做一次 `keytime*当前正duration` 物化并清flag/value，物化后的 `prev_time` 保证dt=0不伪造pre-key事件、正dt只发实际跨过的key后事件。缺失clip或duration<=0在time=0消费pending，后续有效clip不再次seek；ADDITIVE首项沿用neutral-seed，手算输出8和8.25。play/fade-in/普通提升、stop、instant crossfade、gradual fade_done、跨层旧fade提交及locomotion primary/secondary都清initial，未提交fade仍可物化，tail capacity/repeat配置不变。公开定长布局变化要求所有调用方整体重编译，最终构建包含core_app与 `test_public_api_cpp20`，`g_clips[9]`未变。

`tests/test_animation.c` 新增四项测试。Task 2六类共 **20** 个有效变异轮按类为 **2/2/3/2/7/4**，均目标RED并精确恢复；每轮build成功、animation exit 1、三项CTest exit 8，locomotion **10/10**和AIM **5/5**及其CTest始终PASS。一个波及普通no-delay的宽泛inactive探针保留为排除项，不计有效轮。恢复后animation **211/211**、locomotion **10/10**、aim **5/5**，focused CTest **5/5 PASS**，四文件与Task 1一致；逐轮diff、原始日志/退出状态、RED/PASS目标与SHA恢复在 `build-animation-initial-keytime/task2-mutations/`。

合同-only RED为 **105 delivered + 14 open + 32 kept + 9 documents + 1 finding**，仅缺第106行。稳定anchor `if (L->initial_keytime_pending) {` 仅由Task 1首次引入；同步文档后树半 **106 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **106 rows + 0 findings**。本项只有source-derived与unit/CTest证据，完整Task 3门禁、动态参考差分和远端验收未执行。**空层首项seek已交付；tail链start-after/keytime与通用逐动画flags仍开放**。idle/move、deferred queue、自动flags、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity仍开放；Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

**keytime边界修正（2027-01-01）：** 循环时钟零位移不再取模，initial/FIFO looping的key=1在dt=0不再伪回绕。start-at-keytime保留严格近端比较：反向整段跨越不命中，但帧首已在窗口内时即使负speed也命中。缺失/非正duration的initial-keytime不seek并清pending，time=0仅为已验证的首次dt=0，正dt沿用旧时钟。本段取代上文相应无条件简写，不新增能力delivered行。
