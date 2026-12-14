# 过场序列（对应参考 CryMovie）

日期：2026-12-14

## 1. 现状与目标

参考 `Code/CryEngine/CryMovie`（约 12,700 行）提供 Track View 序列：`CAnimSequence` 持有若干节点（实体、相机、CVar、脚本变量、材质、事件、场景），每个节点有若干轨道（Bezier 浮点、Vec3、四元数、布尔、事件、声音、角色动画、Goto、选择相机等），`CMovieSystem` 按时间推进并把值写到目标。Break 目前没有对应模块（`missing_capabilities.md` 2026-12-14 汇总中列为未覆盖）。

目标是逐步移植到与参考相同的求值行为。本文档按依赖顺序拆分，每一步先写失败的测试，并用参考源码推导出的数值作为期望值。

## 2. 第一步：样条与 Bezier 浮点轨道

所有曲线轨道都建立在 `CryCommon/ISplines.h` 的 `TSpline` 上，序列编辑器里的浮点曲线是 `TAnimSplineTrack<Vec2>`（`C2DSplineTrack`，`AnimSplineTrack.h:492`），用 `2DSpline.h` 的 `TrackSplineInterpolator<Vec2>`。要对齐的行为：

- **键**：`SplineKey { time, flags, value, ds, dd }`（`ISplines.h:344`）。Vec2 轨道的 `value = (time, y)`，x 分量是时间扭曲曲线。`flags` 低 3 位是入切线类型，3–5 位是出切线类型（`CUSTOM=1, ZERO=2, STEP=3, LINEAR=4`，`ISplines.h:35-46`），0 为默认平滑。
- **插入与排序**：`insert_key` 插在第一个时间更大的键之前（`ISplines.h:487`），`update()` 在 MODIFIED 时排序并重算切线。
- **切线**：`BezierSpline::comp_deriv`（`ISplines.h:904`）。首键 `ds = 0`、`dd = (v1 − v0)/3`；末键 `ds = (vN − vN−1)/3`、`dd = 0`；中间键 `k = (ti − ti−1)/(ti+1 − ti−1)`，`ds = Δv·k/3`、`dd = Δv·(1−k)/3`，再按切线类型改写（STEP/ZERO 置零，LINEAR 取相邻差的 1/3，CUSTOM 保留）。时间差 ≤ 0 时两条切线都置零。
- **段内插值**：`BezierSpline::interp_keys`（`ISplines.h:982`）。出切线 STEP 取后一键值，入切线 STEP 取前一键值，否则用 Bezier 基 `(-t³+3t²-3t+1, 3t³-6t²+3t, -3t³+3t², t³)` 和控制点 `p0, p0+dd, p3−ds, p3`。
- **区间外**：`TSpline::interpolate`（`ISplines.h:567`）在 `t < time(0)` 时返回首值，`seek_key` 之后到最后一键之外返回末值；`ORT_CYCLE` 与 `ORT_LOOP` 用 `fmod(t, 最后一键时间)` 回绕（`adjust_time`，第 642 行）。
- **时间扭曲求值**：`TrackSplineInterpolator<Vec2>::search_u`（`2DSpline.h`）用牛顿法找 x 分量等于 `time` 的参数 u，ε = 0.001，最多 10 次迭代，任一端 STEP 时不迭代；输出取 y 分量。按参考逐行移植，包括 `time` 先用未夹取值算段、再夹取到首末键之间的顺序。
- **空轨道**：`TAnimSplineTrack<Vec2>::GetValue` 在没有键时返回默认值的 y（`AnimSplineTrack_Vec2Specialization.h:23`）。

Break 的做法：新模块 `engine/src/movie/movie_spline.{h,c}`，C11、固定容量（每条轨道键数有上限，超出返回失败），求值不分配。`f32` 计算，与参考的 `float` 一致。

测试 `test_movie_spline`（先 RED）：

1. 两键默认切线：在若干时间点的值等于按上面公式手算的结果（期望值写在测试注释里，并附推导）。
2. 三键：中间键切线按 `k` 分配。
3. STEP、ZERO、LINEAR、CUSTOM 各一组。
4. 区间外：首键之前、末键之后、`ORT_LOOP` 回绕。
5. 乱序插入后排序。
6. 空轨道返回默认值；键数达到上限时插入失败且不改状态。

变异：基函数改一项系数、切线不乘 `k`、STEP 两分支互换、回绕用末键前一键时间，均应判红。

## 3. 后续步骤（依赖顺序）

1. Vec3 与四元数轨道（`AnimSplineTrack_Vec3Specialization.h`、`_QuatSpecialization.h`，TCB 样条 `TCBSpline.h`）。
2. 离散轨道：布尔、事件、控制台、Goto、选择（`BoolTrack`、`EventTrack`、`ConsoleTrack`、`GotoTrack`、`SelectTrack`）。
3. 节点与序列：`CAnimNode`、`CAnimSequence` 的时间推进、播放范围、循环标志。
4. 实体与相机节点把值写到 Break 实体和相机；`CMovieSystem` 的播放、暂停、停止。
5. XML 序列加载，接入 core_app。

每一步交付时在本文档追加实际的测试与变异结果。
