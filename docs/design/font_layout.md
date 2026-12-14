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

## 3. 后续步骤

1. `FFontXML.cpp` 的字体描述（effect、pass 的颜色与偏移、字号）加载。
2. 绘制：按 pass 生成字形四边形（`RT_DrawStringW`），接到 myui 的字体纹理。
