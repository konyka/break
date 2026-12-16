# 文字排版（对应参考 CryFont）

日期：2026-12-14

## 1. 范围

参考 `Code/CryEngine/CryFont`（约 3,900 行 .cpp）：`CFFont` 的文字尺寸与长度（`GetTextSizeW`、`GetTextLengthW`）、自动换行（`WrapText`）、绘制（`RT_DrawStringW`）、多 pass 效果（`FFontXML.cpp` 读取的 effect/pass）、`CFontTexture` 的字形缓存（FreeType2 光栅化到 16×16 格子纹理，LRU 替换）。

Break 已有自己的 UI 字体（`engine/src/myui/myr/my_font*.h`，FreeType 与位图字体），不移植参考的光栅化与纹理缓存。本模块移植的是与渲染无关、可逐位核对的排版规则，字形宽度由调用方的回调给出（参考为 `CFontTexture::GetCharacterWidth`，即字形像素宽度 + 1）。

## 2. 第一步：尺寸、长度与换行

`engine/src/ui/font_layout.{h,c}`，按参考移植：

- `GetTextSizeW`：字号 `m_vSize` 在 `m_bSizeIn800x600`（默认真）时按 `ScaleCoordX/Y`（`* width/800`、`* height/600`）缩放；比例字体的 x 缩放为 `size.x / 32`（`(1/(512/16)) * size.x`），等宽字体为 `size.x / 16`；每个 pass 从其位置偏移开始累加，换行 `\n`（以及开启 ASCII 多行时的 `\\n`）重置 x 并加一行高，`\r` 只重置 x，`\t` 加 4 个制表宽（比例：`4 * size.x * 0.5`；等宽：`4 * size.x * width_scale`），空格加 `0.5 * size.x`，`$` 后跟一个字符为颜色码（不计宽度），`$$` 为字面 `$`；比例字体字符前进 `(字形宽 + 1) * scale.x`，等宽字体 `size.x * width_scale`；结果为所有 pass 的最大宽与最大高。
- `GetTextLengthW`：去掉控制字符与颜色码后的字符数。
- `WrapText`：整串不超宽则不变；否则逐字符累加宽度，超宽时若最近的空格在 16 个字符以内则在空格处断行，否则在当前字符处插入换行（参考是覆盖该字符而不是插入，Break 一致）。

测试先写失败用例，期望值按上述公式手算。

### 交付（2026-12-14）

`engine/src/ui/font_layout.{h,c}`。参考 `switch` 里 `'\\'` 落到 `'\n'` 的贯穿写法（仓库开启了 `-Wimplicit-fallthrough`）改为在 `switch` 前先把 `\\n` 转成 `\n`，行为相同。

测试 `test_font_layout` 4/4（字形缓存宽度 8，比例字体 16 px 在 800×600 下前进 (8+1)×16/32 = 4.5）：比例前进、空格 8、制表 32；换行、回车、`\\n` 只在多行模式下生效、颜色码与 `$$`、可见长度；等宽前进与制表、按屏幕缩放、多 pass 偏移取最大；换行规则（整串不超宽不变、空格在 16 字符内时在空格断开、否则覆盖溢出字符）。变异 8 项全部判红：去掉字形间距 1、比例缩放改为 /16、制表少乘 4、颜色码计宽、回车不回卷、16 字符阈值改 2（首次未判红，补“空格在 3 个字符之前”的用例后判红）、不按屏幕缩放、只算第一个 pass。补用例时第一次按手写模型推导的期望值有误，用逐步打印的模型复核后改正为参考行为的结果。ASan+UBSan 4/4。

## 3. 第二步：字体描述加载（2026-12-14 交付）

参考 `CXmlFontShader`（`FFontXML.cpp`）以流式解析器按文档顺序回调 `FoundElement`、`FoundAttribute`。Break 的 `engine/src/ui/font_desc_xml.{h,c}` 用仓库的 `break_xml` 解析后按同样的深度优先顺序回放这两个回调，移植的规则：

- `<font>`：`path`、`w`、`h`（`(long)atof`）、`norescale`（非 0 为真）、`smooth`（blur/supersample/none）、`smooth_amount`；参考在下一个元素开始时加载字体文件，此时宽高为 0 则取 512×512。
- `<effect name>`：`default` 复用并清空内置的默认效果，其它名字新建效果；`<pass>` 只在已有效果时新建（参考 `if(m_pEffect)`），默认白色、偏移 0、src-alpha / one-minus-src-alpha。
- `<color r g b a>`：`(uint8)(atof * 255.0f)`，截断；`<pos|offset x y>`：`atoi`；`<blend|blending src dst type>`：`GetBlendModeFromString` 的映射，包括参考的两处特例（未知名字一律返回 `GS_BLSRC_ONE`；四个颜色名不区分 src/dst，`dstcolor` 作为 dst 也返回 src 值），`type` 为 modulate 或 additive。
- 参考只报告名字与值都非空的属性；加载后 `SetEffect("default")`。`SetEffect` 找不到名字时退回第一个效果。
- `font_layout_use_effect` 把当前效果的 pass 偏移交给排版，`font_layout_text_size` 随之按 pass 取最大。

与参考的差异：效果最多 16 个、每个效果最多 8 个 pass，超出时返回 `FONT_DESC_OVERLOAD`（参考为 `std::vector`）；超出容量的效果下的 pass 被丢弃，不再并入上一个效果。数值超出字段范围时截到范围内（颜色 0–255，宽高、`smooth_amount` 与偏移为 i32，NaN 为 0），参考的强制转换在这些输入上是未定义行为。字体文件本身由 myui 的字体后端加载，不在本模块。`font_layout_text_size`、`font_layout_use_effect` 与 `font_draw_string` 拒绝超过 8 的 pass 数。

测试 `test_font_desc_xml` 2/2：参考格式的描述（字体属性、替换 default、带两个 pass 的 shadow、颜色截断 0.5→127 与 0.75→191、偏移 atoi 3.9→3、blend 名映射、additive），效果偏移交给排版，未知效果名退回第一个；缺省 512、未知 blend 名、效果外的 pass 被丢弃、颜色名作 dst 的特例、pass 超限。变异 8 项全部判红（`dstcolor` 作 dst 的特例首次未判红，补用例后判红）。ASan+UBSan 2/2。

## 4. 第三步：字形四边形（2026-12-14 交付）

`engine/src/ui/font_draw.{h,c}` 移植 `SFontRenderContext::RT_DrawStringW`，输出每个 pass 每个字形的四边形（位置、纹理坐标、颜色、混合方式），字形槽由调用方回调给出（参考 `CFontTexture::GetTextureCoord`）：

- 基点按 800×600 缩放后取整；缩放小于 0.9 时 x 加 0.5、y 加 0.25；渲染器不需要半像素偏移时四个角各加 0.5。
- pass 从最后一个画起，各自从偏移开始；只取前两个 pass 的颜色（第 2 个以后用第 1 个的）；先画的 pass 的透明度乘以 pass 0 的透明度（大于 128 时加 1，`>> 8`），pass 0 用完整透明度。
- 纹理坐标：起点减一个纹素，终点加字形宽高；四边形大小为（字形尺寸 + 1）× 缩放，比例字体忽略字形 x 偏移；未缓存字形为退化四边形，前进 1 × 缩放。
- 颜色码：`$0`–`$9` 只在 pass 0 换成参考颜色表的颜色并保留透明度，`$O` 恢复，`$$` 画一个 `$`；其它 `$x` 的跳过在参考中被注释掉，所以 `$` 本身被画出。
- 裁剪：完全在外的字形跳过；部分可见的裁到裁剪矩形并按参考公式移动纹理坐标（参考用 `width = 字形宽 × rcp_cell_width` 与行高作为分母，而不是四边形的实际宽高，Break 照搬）。
- 边框：最后一个 pass 之前加一个深灰 65% 的背景四边形，用未缩放的基点和 `GetTextSizeW`，计入每个 pass 682 个四边形的上限。

测试 `test_font_draw` 3/3（7×9 字形、16 px 比例字体、512 纹理，期望值按上述公式手算）：位置、纹理坐标、半像素偏移开关、未缓存字形；两个 pass 的顺序、偏移、颜色与透明度（255×201>>8 = 200）、`$4` 只改 pass 0 并保留透明度、`$O`、`$$` 与 `$x`；裁剪与纹理坐标调整、边框四边形、容量不足。变异 11 项全部判红（“透明度加 1”首次未判红，因为 100×201 与 100×200 右移 8 位结果相同，改用透明度 255 后判红）。测试初版忘了给排版设字形宽度回调，边框宽度因此算成 0，补上后通过。ASan+UBSan 3/3。

## 5. 第四步：纹理槽缓存（2026-12-14 交付）

`engine/src/ui/font_cache.{h,c}` 移植 `CFontTexture`（`FontTexture.cpp`）中与光栅化无关的部分，字形位图由调用方回调给出（参考 `CGlyphCache::GetGlyph`，在 Break 中由 myui 的 FreeType 或位图字体提供）：

- `Create`：缺省 16×16 个格子，格宽 = 纹理宽 / 格数；`CreateSlotList` 中每个槽的纹理原点为格子原点加半个纹素。
- `CreateGradientSlot`：槽 0 为不可回收（使用计数 0xffff）的竖向渐变，大小为格子减 2，第 y 行为 `y * 255 / (h - 1)`，供边框四边形取色。
- `PreCacheString`：每次调用取下一个使用计数（从 1 开始，后置递增）；已缓存字符只更新计数；新字符取 `GetLRUSlot`（有计数 0 的空槽先用，否则计数最小者、同值取先出现者），`UpdateSlot` 写入字形尺寸与偏移并把覆盖率拷进格子；有新填充返回 1，全部命中返回 2，无槽或字形失败返回 0。
- `GetCharacterWidth`：字形宽 + 1，未缓存为 0；与 `FontLayout` 和 `FontDrawState` 的回调签名对接，三步串起来。

与参考的差异：槽表用线性查找（参考为 hash_map），最多 1024 个槽；字形大于格子时 `UpdateSlot` 失败（参考 `BlitTo8` 不检查）；字形失败时槽恢复为空，不再留下一个查得到、却没有位图的字符。16 位使用计数在到达 0（空槽）或 0xffff（渐变的不可回收值）之前整体下移并保持先后顺序（大于 0x8000 的减 0x7fff，其余为 1，计数从 0x8000 继续），否则长时间运行后新字形会变成不可回收或被当作空槽。`FONT_CACHE_NO_CHAR`（空槽标记）从不命中，预缓存时跳过。格子高为 3 时渐变只有 1 行，取 0，不再除以 0。

测试 `test_font_cache` 3/3（64×32 纹理、4×2 个 16×16 格子）：槽纹理原点、渐变内容与不可回收；填充顺序、格子内拷贝位置、命中只更新计数、返回 1/2/0、写满后替换计数最小者、替换后旧字符查不到；缓存接入排版宽度与四边形纹理坐标。变异 9 项中 8 项判红（半纹素、渐变可回收、渐变公式、命中不更新计数、恒返回 1、计数前置递增、字符宽不加 1、拷贝不按列偏移；最后一项首次写法编译失败、重做后判红）；“空槽优先返回”是等价变异：计数 0 本身就是最小值，按顺序取先出现者，结果相同。ASan+UBSan 3/3。

## 6. 第五步：用 myui 字体给缓存光栅化（2026-12-14 交付）

`engine/src/ui/font_cache_myui.{h,c}` 是 `FontCacheRasterFn` 的 myui 实现，对应参考 `CGlyphCache::GetGlyph`：以格子高度为字号调用 `my_font_get_glyph`，把覆盖率从字体租约中复制出来交给缓存，`offset_x` 取 bearing，`offset_y` 取“字体 ascent − 字形 bearing_y”（字形顶部离格子顶的距离，参考的格子布局）。myui 的位图字体、FreeType 与 stb 后端都可用。

测试 `test_font_cache_myui` 2/2：内置 8×8 位图字体的 'A'、'B' 写入缓存后格子内像素与字体位图逐字节一致、尺寸与偏移、字符宽 9；字形大于格子、无字体、字号为 0 时失败。变异：不复制覆盖率、`offset_y` 错一个像素，判红（后者首次写法编译失败、重做后判红）；“不检查字号 0”未判红，因为 myui 自己对字号 0 返回错误，检查是冗余的。现有 ASan+UBSan 构建（`build-aoi-asan`）下五个字体测试全部通过。

## 7. 第六步：CPU 合成，整条链逐像素核对（2026-12-14 交付）

`engine/src/ui/font_raster.{h,c}` 在 CPU 上把四边形画进 RGBA8 图像：按像素中心采样缓存纹理（最近纹素，覆盖率作 alpha），按 pass 的混合方式与图像合成。现支持 8 种源因子与 8 种目标因子的全部 64 种组合，包括源/目标颜色和目标 alpha。它是渲染器字体 pass 的软件替身，用来核对“myui 字体 → 槽缓存 → 排版 → 参考四边形”整条链，并为直接 GPU 绘制提供独立期望值。

测试 `test_font_raster` 3/3：16 px 等宽字体、宽度缩放 1（每个字形纹素对应一个像素），内置位图字体的 'A' 画到 (10, 20)，图像中 8×8 区域的 alpha 与字体位图逐字节一致，四边形之外没有像素被写；四边形从格子前一个纹素开始（参考纹理坐标的填充），因此第 x 个像素取字形第 x 列。混合覆盖 additive、zero/one、源/目标颜色与 alpha 组合、像素中心覆盖规则；`DSTCOL` 的独立手算锚点为 `100*(150/255)+150*(100/255)=117.647...`，按既有规则取 118。超出 i32 范围的四边形坐标与纹理坐标先截到图像与纹理范围再转成整数。普通及 ASan+UBSan 均为 3/3。

## 8. 第七步：真实 GPU 核对（2026-12-14 交付）

测试 `test_font_gpu`（标签 graphics，没有显示设备或 GPU 时返回 77 跳过）：用整条链在 CPU 上合成 "Hi"（16 px 等宽、白字黑底、不透明），经 myui 的 Break RHI canvas（`my_vgcanvas_draw_image`，最近邻缩放）1:1 画进 64×32 的离屏 FBO，再回读与 CPU 图像逐像素比较。本机 Vulkan（NVIDIA RTX A5000 Laptop GPU，Wayland）结果：点亮像素 20，RGB 最大差值 0。

回读结果是底行在前：canvas 的视口是 RHI 左下原点视口，所以 canvas 第 y 行对应回读的第 H-1-y 行。初版按顶行在前比较，得到 max_diff=255；把两幅图打印出来后看到 GPU 图像只是上下翻转，像素本身正确，按此改正比较。变异 2 项判红：去掉 `font_raster_quads`（点亮像素为 0），目标矩形右移 1 像素（max_diff=255）。

这一步证明的是“CPU 合成的字体图像经 RHI 上传并绘制后与 CPU 结果一致”。直接按字形四边形采样缓存纹理由下一步的独立 `FontGpu` 路径交付，CPU 合成路径仍保留作参考。

## 9. 第八步：直接 GPU 字形四边形（2026-12-16 交付）

`engine/src/ui/font_gpu.{h,c}` 消费现有 `FontQuad` 顺序和单通道缓存覆盖率，不再先把文字合成成整张 CPU 图像。覆盖率扩展为白 RGB 加 alpha，纹理使用最近邻采样；每个四边形展开为六个 `(x,y,u,v,r,g,b,a)` 浮点顶点，坐标转换为 RHI NDC。只在连续混合对变化时切换 pipeline，64 种组合按需创建并共享顶点/片元 shader，不按 pass 或混合方式重排。

每次调用使用独立且不可变的纹理和 VBO，完整数据经 `initial_data` 创建，避免后续调用或在途帧覆盖先前命令的输入。8 个有界资源槽只在观察到帧槽变化时增加年龄，第三个变化后回收；D3D12/Metal 的奇偶帧槽不会被误当作绝对帧号。槽耗尽返回失败，不覆盖仍在使用的资源。销毁在帧录制或独占设备操作期间保留所有权，其余时候先等待设备空闲；忙或等待失败都可在 present/owner release 完成、设备静止后重试。尺寸、计数、字节数、输入浮点和计算后的 NDC 都在资源创建前检查。

Vulkan 初始上传不再吞掉 staging 分配、持久映射、queue wait 或 texture fence wait 失败：这些路径会清理已分配对象并返回空句柄。测试专用故障钩子只编进 `engine_rhi_vulkan_alloc_fault`，等待钩子先完成真实等待再返回合成错误，避免故障测试自己留下在途提交。

RHI 增加可配置源/目标混合因子，旧描述符的零默认值仍是 `SRC_ALPHA / ONE_MINUS_SRC_ALPHA`。D3D12 的 RGB 槽保留颜色因子，alpha 槽通过 `rhi_d3d12_alpha_blend_factor` 把颜色因子换成相应 alpha 因子，避免 SDK 禁止的 `D3D12_BLEND_*_COLOR` 用法。

验证 `test_font_gpu` 7/7：保留原 CPU 图像上传；真实 "Hi" 字形直接采样为 20 个点亮像素、RGB 最大差值 0；64 种混合组合与 CPU 参考的逐通道差值均不超过 2；同一命令缓冲两次调用差值 0；跨帧两次调用差值均为 0；录制中销毁保留所有权、present/owner release 后可重试；有限输入产生无穷 NDC 时拒绝。Vulkan（NVIDIA RTX A5000 Laptop GPU）和 OpenGL 4.6（Mesa Intel UHD Graphics TGL GT1）的普通及 ASan+UBSan 运行均为 7/7，GPU sanitizer 运行仅因系统驱动使用 `detect_leaks=0`。`test_rhi_vk_alloc_fault` 在普通及 ASan+UBSan 下覆盖四类初始上传失败与恢复。`test_rhi_d3d12_blend` 为 1/1，但只是纯映射合同；D3D12 与 Metal 的真实设备绘制均未运行。

## 10. 边界与后续

- 该切片没有接入统一 canvas 图集或生产批处理，也不证明完整 CryFont 或跨后端逐位一致。
- 资源策略优先保证正确性和有界生命周期，不是性能优化；超过 8 个同时保留的调用会失败。
- Windows/macOS 实体机、D3D12/Metal 真机画面和生产场景集成仍需单独验收。
