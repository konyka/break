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

### 交付（2026-12-14）

`engine/src/movie/movie_spline.{h,c}`：`MovieFloatTrack` 固定 256 个键，求值不分配。按参考移植的部分：`BezierSpline::comp_deriv` 加上 `TrackSplineInterpolator<Vec2>::comp_deriv` 对 ZERO 切线的改写与单调约束（`ConstrainIn/OutTangentsOf`）；`InsertKey` 在区间内用 `interpolate_tangent` 按 u 分配切线、在两端按单键/首键/末键分支，并缩放相邻键切线、置 UNIFIED；`SetKeyAtTime` 的 0.01 时间合并；`search_u` 的牛顿法；`SetFlags` 的 LOOP/CYCLE 映射。

与参考的差异：参考 `std::sort` 对同时间键的顺序未定义，Break 用稳定插入排序；参考在键数组越界时断言，Break 在满时返回失败且不改状态；非有限输入返回失败。

测试 `test_movie_spline` 7/7（期望值的推导写在测试注释里）：两键插入切线与牛顿求值、区间外保持端值、三键中间切线按时间比例 k 分配、STEP 两个方向、LOOP 回绕、乱序插入与 0.01 合并、空/满/非法输入。测试与实现在同一步写成，没有单独的 RED 记录；有效性由变异证明：Bezier 基系数、去掉 k、STEP 分支互换、回绕用错时间、单键插入切线 1→0.5，5 项全部判红。ASan+UBSan 7/7。源文件加入 `-ffp-contract=off` 列表。

## 3. 第二步：TCB 向量轨道（2026-12-14 交付）

参考 `TAnimSplineTrack<Vec3>` 用 `TrackSplineInterpolator<Vec3>`，即 `TCBSpline<Vec3, TCBSplineKeyEx>`（`TCBSpline.h`），Hermite 基，键带 tension/continuity/bias/easeto/easefrom。Break 的 `MovieVec3Track` 移植了：

- `comp_deriv`：两键且不闭合时 `comp2KeyDeriv`（`dd0 = ds1 = (1 − tens)·Δv`）；闭合（LOOP）时每个键都走 `compMiddleDeriv`，首末键用序列范围 `range_end − t_last + t_0 − range_start` 做速度校正并跨首尾取邻居；否则中间键 `compMiddleDeriv`，再 `compFirstDeriv`、`compLastDeriv`（按此顺序，首末键读已算好的相邻切线）。
- `compMiddleDeriv` 的 Kochanek–Bartels 系数：`A = ½(1−t)(1+b)`、`B = ½(1−t)(1−b)`，continuity 修正 `sa = dsA + |c|(1 − dsA)`，切线类型 STEP/ZERO 置零、LINEAR 取整个邻差、CUSTOM 保留。
- `interp_keys`：STEP 两分支，否则 `calc_ease(u, easefrom, easeto)` 后用 Hermite 基。
- `SetKeyAtTime`：0.01 内更新已有键并保留其 flags，否则 `insert_key`（切线为零、flags 为 0）；`SetFlags`/`SetTimeRange` 不标记修改，与参考一致。

测试新增 5 项（共 12/12），期望值由独立的 Python 按参考公式计算后写入注释：两键 Hermite 1.0、tension 0.5 得 0.8125、easefrom 0.5 得 1/3、两端 0.25 缓动得 2/3 与 3.89333；三键中间切线 ds=2、dd=4 与两段中点 0.75、4.5；LOOP 闭合 1.5208333 与回绕；LINEAR 与 STEP；空/合并保留 flags/满/非法。变异 7 项全部判红：Hermite 基一项、bias 系数、两键 tension、`calc_ease` 的 `2 − a − b`（首次未判红，因为测试只用了 easefrom；补两端缓动用例后判红）、闭合判断、`compFirstDeriv` 去掉 `ds1`、LINEAR 出切线方向。ASan+UBSan 12/12。

## 4. 第三步：TCB 旋转轨道（2026-12-14 交付）

参考 `TAnimSplineTrack<Quat>` 用 `TCBQuatSpline`（`TCBSpline.h`），默认值为单位四元数。Break 的 `MovieQuatTrack` 移植了：

- `comp_deriv`：键数大于 1 时每个键都走 `compKeyDeriv`（不区分两键）。邻居取对数差 `LnDif(a, b) = log(!a·b)`，取之前若点积为负先把邻居取反（同半球），开放轨道首键 `qm = qp`、末键 `qp = qm`；中间键或闭合轨道按时间算 `fp`、`fn` 并做 continuity 修正；`ksm/ksp/kdm/kdp` 系数后 `ds = q·exp(vb)`、`dd = q·exp(va)`。
- 求值：`calc_ease` 后 `CreateSquad(p, dd_from, ds_to, q, u)`，即 `slerp(slerp(p,q,u), slerp(a,b,u), 2u(1−u))`，结果归一化。`SetSlerp` 取最短弧，余弦大于 0.9999 时退化为 `SetNlerp`。
- 参考的旋转轨道不看切线类型（`interp_keys` 与 `compKeyDeriv` 都不读 flags），Break 一致，没有 set_key_flags 接口。
- `insert_key` 的零切线对四元数是单位四元数（`Zero(Quat)` 为 `SetIdentity`）。

测试新增 4 项（共 16/16）。期望旋转来自一个独立的双精度 Python 实现，它按参考移植了 `compKeyDeriv`、`CreateSquad`、`SetSlerp`、`exp`、`log`：两键 slerp 22.5°/45° 与缓动后的 15°；三键（z0、z90、x90）中间切线与两段采样，加上 tension/continuity/bias 后的采样，中间键换到另一半球时结果不变；LOOP 闭合与回绕；满/非法。变异 9 项全部判红：squad 系数、半球翻转、`kdp` 的 −1、tension、bias 符号、continuity 修正、闭合判断、ds/dd 互换、slerp 最短弧。ASan+UBSan 16/16。

旧版 `TCBAngleAxisSpline`（相对角轴输入，超过 2π 的 `CreateSquadRev`）已在第五十步交付（见第 51 节）。

## 5. 第四步：离散轨道（2026-12-14 交付）

参考的离散轨道都基于 `TAnimTrack<KeyType>`（`AnimTrack.h`）：键按需排序（`CheckValid`），活动键由有状态的 `GetActiveKey` 求出。Break 的 `engine/src/movie/movie_track.{h,c}` 用一个 `MovieTrack` 加键种类（布尔、离散浮点、事件、控制台、选择）承载，键的字符串长度与参考一致（事件 64、控制台 64、选择 128）。移植的行为：

- `GetActiveKey`：无键时 `m_currKey = -1`；LOOP 或 CYCLE 时时间按“末键时间 + 末键时长”`fmod` 回绕（时长来自 `GetKeyInfo`：选择、序列、声音与角色动画轨道有时长；循环声音/角色键持续到下一键或轨道自身的 `EndTime`），回绕后比上次时间小记为发生回绕；早于首键时，若刚回绕则活动键为末键，否则 −1；先从当前键向后找，找不到再从头找。初值 `m_currKey = 0`、`m_lastTime = -1`。
- `CBoolTrack::GetValue`：无键为真，之后每个不晚于时间的键翻转一次（偶数个为真）。
- `CGototTrack`：默认值 −1；值为最后一个不晚于时间的键；`SetKeyAtTime` 在 0.01 内更新已有键并保留 flags，否则新增。
- 事件、控制台、选择轨道没有自己的求值，由节点通过 `GetActiveKey` 读取，留到节点一步。

与参考的差异：排序稳定；满、非有限时间、未以 0 结尾的字符串返回失败且不改状态（参考 `strncpy` 截断或越界断言）。

测试 `test_movie_track` 5/5：活动键与乱序排序、向后查找从头重找、删除；LOOP 回绕与回绕后保持末键、选择键时长延长循环；布尔翻转；Goto 默认值、保持与 0.01 合并保留 flags；非法输入。变异 8 项全部判红：回绕后保持末键的分支、选择键时长、布尔奇偶、不排序、Goto 不保留 flags、Goto 合并精度、不从头重找、不更新上次时间。ASan+UBSan 5/5。

## 6. 第五步：序列播放（2026-12-14 交付）

参考 `CMovieSystem`（`Movie.cpp`）的播放列表与时间推进。Break 的 `engine/src/movie/movie_playback.{h,c}`：`MoviePlayback` 固定最多 32 个正在播放的序列，序列内容通过回调（Animate、Activate、Deactivate、监听事件）交给调用方。移植的行为：

- `PlaySequence`：已在播放则忽略；`mov_NoCutscenes` 时 CUT_SCENE 或 NO_HUD 序列不启动；起止时间缺省取序列范围（参考的 `-FLT_MAX`，Break 用 NAN 表示）；Activate 后发 START。
- `Update(dt)`：暂停时不动；每个序列先用推进前的时间生成上下文、再加 dt；超出终点时 ORT_LOOP 回到起点（本帧仍按推进前的时间播放），ORT_CONSTANT 继续，否则不播放本帧，非 tracked 的在循环后停止；单帧标志用一次即清。`mov_NoCutscenes` 时遇到正在播的 CUT_SCENE 序列，排队停止并跳出整个循环（参考写的是 `break`），同一帧后面的序列不播放。上下文 fps 固定 60。
- `InternalStopSequence`：移出列表；`m_bLastFrameAnimateOnStop` 为真时按停止行为在终点或起点播放一个单帧（LEAVE_TIME 不播）并 Deactivate；发 STOP 或 ABORTED。默认停止行为为 GOTO_END_TIME。
- `AbortSequence`：NO_ABORT 拒绝；`leave_time` 时不播最后一帧也不 Deactivate。
- `SetPlayingTime`：NO_SEEK 忽略，否则跳转并让下一帧为单帧；与参考一样总返回 false。`GetPlayingTime` 不在播放时为 −1。

不在本步：过场开始/结束时对用户输入与 HUD 的控制（`BeginCutScene`/`EndCutScene`）依赖宿主，留到接入 core_app 时。`ca_eyes_procedural` 的播放/停止切换已在第四十二步交付（见第 43 节），零 dt 同帧去重在第四十七步交付（见第 48 节）。

测试 `test_movie_playback` 7/7（用回调日志比对调用顺序与时间）：推进顺序与到终点停止、LOOP/CONSTANT 与显式起止、tracked、三种停止行为与两种 abort、NO_ABORT、暂停与跳转（含 NO_SEEK）、`mov_NoCutscenes` 的拒绝与跳出循环、满与非法输入。变异 10 项全部判红：先推进后取时间、回绕到序列范围而非播放起点、tracked 也停止、超终点仍播放、停止帧时间、abort 的 leave_time、NO_SEEK、`break` 改 `continue`、单帧不清除、暂停不生效。ASan+UBSan 7/7。

## 7. 第六步：实体节点的变换、可见性与事件（2026-12-14 交付）

参考 `CAnimEntityNode::Animate`（`EntityNode.cpp:229`）。默认的位置与缩放轨道是 `CCompoundSplineTrack`（三条 Bezier 浮点子轨道，空子轨道给 0），旋转是三条欧拉角子轨道（度），经 `Quat::SetRotationXYZ` 变成四元数（`AnimNode.cpp` 的 `CreateTrackInternalVector`）。Break 的 `engine/src/movie/movie_entity_node.{h,c}` 移植了：

- 没有键的轨道跳过（复合轨道的键数为子轨道之和）。
- 修改判断：先与实体当前变换比较，再与节点上次的值比较；Vec3 精确相等，四元数用参考 `operator==` 的 `IsEquivalent(q, 1e-7)`，q 与 −q 相等。
- 缩放任一轴小于 0.01 时忽略（参考发警告）。
- 事件：活动键变了或时间正好落在键上时触发，复位（resetting）时跳过；`Reset` 把上次事件键置 −1。
- 可见性：布尔轨道给出可见，调用 Hide；复位时跳过。
- 有任一变化时节点保存三个值，只把变了的写给实体（参考没有 owner 时的直接写入路径）。

不在本步：噪声轨道、物理速度、声音、角色动画、表情、注视、目标/源实体对齐。这些依赖物理、声音与动画系统的接入。

测试 `test_movie_entity_node` 5/5：位置只在变化时写入、只写变化的那一项、外部改动后写回；旋转的欧拉公式（z90、x90+y90、30/40/50 三角度）与 −q 不写；缩放下限；事件触发条件、复位跳过、Reset 后重新触发；可见性；空节点不写。位置期望值按 Bezier 插入切线手算（首键 dd.x 为参考里的任意值 1，曲线不对称，第一版测试写成 2.0 是错的，按推导改为 1.58368）。变异 10 项全部判红；其中“总写旋转”和欧拉公式 y 分量符号两项首次没被抓到，补“只写变化项”和三角度用例后判红。ASan+UBSan 5/5。

## 8. 第七步：序列（2026-12-14 交付）

参考 `CAnimSequence`（`AnimSequence.cpp`）。Break 的 `engine/src/movie/movie_sequence.{h,c}`，节点目前只有实体节点，最多 64 个，由调用方持有：

- `AddNode` 拒绝重复加入；`RemoveNode` 去掉所有出现。
- `Activate`/`Deactivate` 已处于该状态时不动；`Deactivate` 对每个节点 `Reset`（实体节点的 `Activate` 只准备动画和注视状态，这里没有对应部分）。
- `Animate` 按加入顺序调用每个节点。
- `Reset(bSeekToStart)`：不寻址时只重置节点；寻址时在范围起点播一个复位单帧（事件与可见性跳过），原本未激活则前后激活/停用，原本激活则之后重置节点。
- `ComputeTimeRange`：用每条有键轨道的首末键时间扩大范围，起点大于 0 时置 0。复合轨道的首末键按参考 `GetKeyTime` 的扁平索引取：第一个键是第一个非空子轨道的首键，最后一个键是最后一个非空子轨道的末键。
- `movie_sequence_playback_hooks` 把播放的 Animate/Activate/Deactivate 回调按 id 交给对应序列，播放与序列由此连起来。

测试 `test_movie_sequence` 4/4：端到端播放让实体沿 y 轨道移动、过终点按 GOTO_END_TIME 落在终值 10 并停用；Deactivate 重置节点使事件重新触发、重复激活/停用为空操作；Reset 寻址到起点且不触发事件、Reset(false) 重置事件键；ComputeTimeRange 与起点封顶、负起点保留、移除节点。变异 7 项全部判红：允许重复加入、停用不重置、复位帧不带 resetting、Reset 不停用、起点不封顶、复合末键取错子轨道、播放回调不接停用（首次写法编译失败、重做后判红）。ASan+UBSan 4/4。

## 9. 第八步：导演节点的相机、事件、控制台与 Goto（2026-12-14 交付）

参考里当前相机由导演节点（`CAnimSceneNode`，`SceneNode.cpp`）的相机选择轨道切换，写进 `CMovieSystem` 的相机参数（`SCameraParams`：相机实体、视场角、刚切换标志）。Break 的 `engine/src/movie/movie_scene_node.{h,c}` 移植了：

- `Animate`：复位帧直接返回。若 `mov_overrideCam` 指向一个存在的实体，它优先，且只在不是当前电影相机时才应用；否则相机轨道的活动键变化时应用，包括活动键变为 −1（参考对空选择也调用 `ApplyCameraKey`，结果是没有相机）。
- `ApplyCameraKey`：按名字找实体；若序列中有同名相机节点，视场角取其 FOV（缺省 60°）并转为弧度，否则为 0；`just_activated` 为真；记下本节点当前相机。
- 事件轨道：活动键变为新键时发 `Event_<名字>` 全局事件。控制台轨道：同样的条件，单帧时只在时间正好等于键时间时执行。Goto 轨道：活动键变为新键、值 ≥ 0 且不是单帧时跳转本序列的播放时间。
- `Reset`：电影相机仍是本节点设置的那个时清掉（实体 0、FOV 0、刚切换）；各“上次键”回到 −1。

相机节点自身（`CAnimCameraNode` 的 FOV、近裁剪面、景深、抖动轨道）与子序列不在本步；FOV 通过回调由调用方提供。音乐、TimeWarp、Capture 与 Sound 轨道已分别见第 44、45、46、47 节。

测试 `test_movie_scene_node` 4/4：相机切换（90° 转 π/2、无相机节点 FOV 为 0、键不变不再应用、回到首键前得到空相机）与 Reset 只清自己的相机；覆盖相机优先、已是当前相机不重复、不存在时回落到轨道；事件前缀、控制台单帧规则、复位帧不动作、Reset 后重新触发；Goto 单帧不跳、负值不跳、新键才跳。变异 10 项全部判红（“复位帧也动作”一项首次写法编译失败，重做后判红）。ASan+UBSan 4/4。

## 10. 第九步：相机节点的视场角（2026-12-14 交付）

参考 `CAnimCameraNode`（`AnimCameraNode.cpp`）是实体节点加上 FOV、景深、注视目标与抖动轨道。Break 的 `engine/src/movie/movie_camera_node.{h,c}` 移植了实体部分与 FOV：

- 先执行实体节点的 `Animate`；FOV 取 FOV 轨道的值，没有轨道时用节点自己的 `m_fFOV`（构造时 60°）；只有当节点的实体正是电影相机时，才把 FOV（转为弧度）写进相机参数，实体 id 为 0（没有实体）的节点从不算作电影相机，所以没有电影相机时不会写入；节点保存本帧的 FOV。
- `CreateTrack(APARAM_FOV)` 把新轨道的默认值设成节点当前的 FOV，所以空轨道读出的也是它。
- `GetParamValue(APARAM_FOV)`：有轨道取轨道值，否则节点值。`movie_camera_node_set_fov` 按名字在一组相机节点中查找，作为导演节点的 `camera_fov` 回调，于是导演节点切换相机时的 FOV 来自相机节点本身。

不在本步：景深轨道与后处理参数、注视目标、相机抖动（参考用系统噪声生成器 `Noise1D`）、相机激活时设置触发区标志。

测试 `test_movie_camera_node` 2/2：导演节点选 cam_a 时 FOV 为其轨道在当前时间的值，cam_a 每帧写入自己的 FOV，切到 cam_b 后用 cam_b 的默认 60° 且 cam_a 不再写入；新 FOV 轨道默认取节点 FOV、节点保存 FOV 后再建轨道沿用它。变异 5 项全部判红：不判断是否为当前相机、默认 60° 改 50°、不设轨道默认值、不保存 FOV、不转弧度。ASan+UBSan 2/2。补充：没有实体（id 0）的相机节点在没有电影相机（相机实体 0）时曾把 FOV 写进相机参数，改为不写；测试 `node_without_entity_is_not_the_movie_camera`（3/3），去掉 id 非 0 判断的变异判红。

## 11. 第十步：序列包含多种节点（2026-12-14 交付）

序列的节点表改为带种类的引用（种类值取参考 `EAnimNodeType`：实体 0x01、导演 0x02、相机 0x03），`movie_sequence_add(sequence, kind, node)` 拒绝重复与未知种类，原有 `movie_sequence_add_node` 仍加实体节点。`Animate`、`Reset`、`Deactivate` 按种类分派；导演节点收到单帧标志。`ComputeTimeRange` 也纳入导演节点（相机、事件、控制台、Goto）与相机节点 FOV 轨道的键。

测试新增 `director_and_camera_nodes_play_in_one_sequence`（`test_movie_sequence` 5/5）：一个导演节点和两个相机节点在同一序列中播放，导演在 1.0 从 shot1 切到 shot2（FOV 从默认 60° 变为 shot2 的 40°），shot2 保持当前相机时其 FOV 轨道（40→80）由相机节点自己写入，过终点的停止帧切回 shot1、随后停用重置导演节点并清除相机；时间范围被导演节点的键扩展到 2.5。变异 5 项全部判红：导演不动画、导演不重置、相机节点不动画（首次未判红，补“相机节点自己写 FOV”的断言后判红）、导演键不计入范围、不检查种类。ASan+UBSan 5/5。

## 12. 第十一步：XML 序列加载（2026-12-14 交付）

`engine/src/movie/movie_xml.{h,c}` 用仓库已有的 `break_xml` 解析器，按参考的加载路径读取：

- `<Sequence Name Flags StartTime EndTime>`，`<Nodes>` 下每个 `<Node Id Type Name>`；没有 `Type` 的节点跳过（参考同样 `continue`）；加载后 `Deactivate`。
- `<Track ParamId Type Flags>`：实体与相机节点的位置（ParamId 1、Type 5）、旋转（2、6）、缩放（3、5）为三个 `<NewSubTrack>`，可见性（5、7）、事件（4、8），相机节点的 FOV（0、4）；导演节点的相机（6、9）、事件（4、8）、控制台（17、13）、Goto（19、21）。
- Bezier 浮点轨道：`Flags`、`defaultValue`，键的 `time`、`value`、`flags`、`ds`、`dd` 全部必需（参考缺失时整条轨道失败）；数值按参考 `getAttr` 的 `atoi`/`atof`/`sscanf("%f,%f")` 解析。离散键：`time`，事件的 `event`/`eventValue`/`anim`/`length`，控制台的 `command`，选择的 `node`，Goto 的 `value`/`flags`；字符串按参考 `strncpy` 后截断。
- 载入的 flags 为 0 时，下一次求值的 `comp_deriv` 用默认切线覆盖保存的 ds/dd；flags 为 UNIFIED（73）时保留保存值，与参考一致。
- 导演节点的 FOV 查询接到本序列的相机节点（`MovieSceneNodeHooks.camera_fov_user`，不占用其它回调的 `user`）；实体节点与相机节点各用自己的实体回调。

未移植的内容一律报告而不猜测（`MOVIE_XML_UNSUPPORTED` 并在 `error` 中写明）：其它节点种类、其它轨道、没有 `Type` 的 CryEngine 2 旧轨道、旧格式 `<SubTrack>`（TCB 浮点）。另外修正了导演节点的种类值：参考 `ANODE_SCENE` 是 0x02，上一步误写为 0x07。

测试 `test_movie_xml` 3/3：按参考编辑器保存格式写的序列（实体位置与事件、相机 FOV、导演相机与控制台、一个无 Type 节点）加载后播放——导演选中 cam1 且 FOV 为轨道默认 75°，空子轨道默认值给出 y = 1.5，控制台键与事件键按时触发，flags 0 的键被默认切线覆盖后 x(0.75) = 1.5；未移植与畸形输入各给出确切错误；UNIFIED 键保留保存的切线（y(0.75) = 1.5，与 `test_movie_spline` 同一条曲线）。测试期望中两处初写有误并按推导改正：一处以为空轴不写回，实际是实体回调被相机节点共用导致覆盖，改为分开的回调；一处忽略了 flags 0 会重算切线。变异 8 项全部判红：不读键 flags、不读 defaultValue、不拒绝旧子轨道、无 Type 节点不跳过、不读 eventValue、FOV 查询不接相机节点、加载后不停用、相机节点不取实体 id。ASan+UBSan 3/3。

补充：实体与相机节点的 `<Node>` 还按参考 `CAnimEntityNode::Serialize` 读取起始 `Pos`、`Rotate`（w,x,y,z）、`Scale`，缺失或解析失败时保留默认值。测试 `entity_node_reads_its_starting_transform`（`test_movie_xml` 4/4）。第一版测试用了对称四元数、零位置和恰好等于默认的值，三项变异（四元数分量顺序、相机节点不读、解析失败不保留）都没被抓到；改用非对称的值后三项判红。

补充（2026-12-15 复查）：`atof` / `sscanf("%f")` 接受 `nan`、`inf` 与溢出值。节点的 `Pos`、`Rotate`、`Scale`，以及相机节点的 `FOV`、`DepthOfField` 和两组抖动属性，读出非有限值时整个序列判为 INVALID（`node N transform not finite` / `node N camera attributes not finite`），不再把 NaN 写给实体、视图 FOV 或噪声相位；参考不检查。`movie_noise_1d` 在 |x| ≥ 2^23 或 x 非有限时返回 0（此范围的 float 都是整数，噪声本来就是 0），避免 `(i32)floorf(x)` 越界转换的未定义行为。测试 `non_finite_node_attributes_are_refused`（`test_movie_xml`）、`noise_is_zero_for_huge_and_non_finite_input`（`test_movie_camera_node`），去掉检查后均判红。

## 13. 第十二步：core_app 过场模块（2026-12-14，未接入主循环）

`engine/apps/core_app/core_app_movie.{h,c}`（新静态库 `core_app_movie`，与固定的 `core_app_runtime` 源列表分开，自带 `break_xml.c`，因为 `break_system` 只在有 `break_integrity` 时才构建）：从参考 XML 字节加载一个序列，由 `MoviePlayback` 播放；名为 `User`、`Chaser` 的实体节点给出这两个 Actor 的位置（只在变化时报告）；导演节点选中的相机节点给出视图（相机节点的位置、旋转与 FOV），供替换跟随相机。节点的实体 id 为序列内同名节点的序号 + 1（参考 `FindEntityByName`，这里只在本序列的节点里找）。序列结束时由导演节点的 Reset 清除电影相机，视图随之失效。

测试 `test_core_app_movie` 3/3：User 与 Chaser 被驱动、空子轨道默认值、控制台键在推进后的帧触发、视图跟随相机节点；序列结束后视图失效、再次播放恢复；未移植与畸形内容拒绝。修正了两处初版问题：XML 限制的属性数超过硬上限导致创建失败（ASan 之外直接得到 OOM 码，改用硬上限常量）；播放回调引用了栈上的序列表（ASan 报 stack-use-after-return，改为保存在模块内）。变异：不识别 Chaser、视图不按相机实体匹配、相机节点不取实体 id、导演节点 Reset 不清相机，均判红；包装层多余的“结束时清相机”删去，由参考行为负责。ASan+UBSan 3/3。

## 14. 第十三步：接入 core_app 主循环（2026-12-14 交付）

`core_app --movie PATH`（`CoreAppConfig.movie_path`）：启动时读取并加载序列，读取失败或内容未移植时在 `stage=movie` 回滚并在 stderr 写明原因（如 `--movie x.xml: node Type 4`）。关卡的第一个 tick 开始播放（参考 `PLAY_ONRESET` 对应的场景），每 tick 在 Chaser 更新之后按固定步长推进；序列正在播放且移动了 User 时用 `core_app_simulation_place_user` 放置 User，移动了 Chaser 时直接设定 Chaser 位置并重建其角色控制器（参考实体节点直接 `SetPos`），再输出一行 `event=sim` 反映该位置。`app_publish_world` 在序列相机有效时用相机节点的位置、按其旋转后的 +y 方向（参考相机前向）与 FOV 代替跟随相机。每 tick 输出 `event=movie tick playing camera frames events console`。`core_app_runtime` 链接 `core_app_movie`，固定链接清单同步更新；`--movie` 加入取值选项表与帮助文本合同。

测试 `test_core_app_runtime` 新用例 `movie_drives_the_chaser_and_the_camera`（先因配置字段不存在编译失败）：120 tick 场景加 1 s 序列，Chaser 在播放期间沿轨道移动且 z 保持 5，相机在播放期间为导演所选，结束后 `playing=0 camera=0`。变异：不调用推进（首次写法编译失败、重做后判红）、不写 Chaser 位置、不开始播放，均判红。真实 CLI 手工核对：带 `--movie` 的 50 tick 运行写出 49 行 `event=movie`，第 30 tick 起 `playing=0`；不存在的文件与未移植节点均被拒绝。

补充：scenario 事件 `movie-play`、`movie-stop`（无参数，序列由 `--movie` 给出）。scenario 里出现 `movie-play` 时序列不在关卡首个 tick 自动开始，而是在该 tick 开始（参考由触发器调用 `PlaySequence`）；`movie-stop` 调用 `StopSequence`（在终点播放最后一帧，随后停用重置节点，导演节点清除相机）；正在播放时再次 `movie-play` 被忽略。没有 `--movie` 时这两个事件写一行 `event=movie_rejected reason=no_movie`。测试 `scenario_parses_movie_play_and_stop` 与 `scenario_movie_play_and_stop_control_the_sequence`（第 20 tick 开始、第 39 tick 是最后一个 playing=1 的 tick，其余 tick 相机为 0）先编译失败为 RED；三项变异（不推迟自动开始、stop 不调用、允许带参数）判红。

补充：过场标志。参考 `CMovieSystem::PlaySequence` 只对 CUT_SCENE 序列调用 `BeginCutScene(seq, GetCutSceneFlags())`，`StopSequence` 对其调用 `EndCutScene`；`CViewSystem::BeginCutScene`（`ViewSystem.cpp:450`）按标志隐藏控制对象（NO_PLAYER）、置 `es_UpdatePhysics 0`（NO_PHYSICS）、`ai_systemupdate 0`（NO_AI）、`es_disabletriggers 1`（NO_TRIGGERS），EndCutScene 反向恢复。`CoreAppMovieStats.cut_scene_flags` 给出播放中 CUT_SCENE 序列的这些位（`GetCutSceneFlags` 的掩码，无父序列），否则为 0。core_app 先接 NO_AI：标志生效时跳过 Chaser 的 AI 更新，Chaser 留在原处，结束后恢复追逐。测试 `cut_scene_no_ai_stops_the_chaser_while_it_plays`（Flags 136 = CUT_SCENE|NO_AI 时第 10 与第 50 tick 位置相同、第 65 到 95 tick 恢复移动；Flags 128 只有 NO_AI 不生效）先 RED 后 GREEN；三项变异（不要求 CUT_SCENE、不要求正在播放、判错位）判红。补充：控制对象标志（参考 `NO_PLAYER`，Break 记为 `MOVIE_SEQUENCE_NO_CONTROLLED_ACTOR`）。参考 `HidePlayer(true)`（`ViewSystem.cpp:626`）隐藏控制对象实体并置 `ai_ignoreplayer 1`；`CAIActor::IsHostile`（`AIActor.cpp:782`）此时对 `AIOBJECT_PLAYER` 返回 false，感知遍历（`PerceptionManager.cpp:215` 起）在视线判定前跳过非敌对目标。core_app 每个关卡 tick 按该标志设置 `ai_ignores_user`，Chaser 的视线查询跳过 User，因此在过场期间不会发现 User；结束后照常发现并追逐。实体隐藏：参考 `CEntity::Hide`（`Entity.cpp:1013`）发出 `ENTITY_EVENT_HIDE`，渲染代理停止绘制，物理代理 `EnablePhysics(false)`。core_app 在标志生效时把 User 的世界对象（场景节点 1，对象 id 2）移出该帧的可见集合，过场期间不绘制、结束后恢复。测试 `cut_scene_controlled_actor_flag_hides_the_user_object`（第 1–59 帧的 `kind=world` 不含对象 2，第 62 帧起含）先 RED 后 GREEN；变异“从不隐藏”“只要有序列就隐藏”“隐藏错对象”判红。物理停用尚未接入（User 是角色控制器，由序列或输入驱动，core_app 没有可单独停用的刚体）。

实现时发现：首个 tick 的自动开始原先在 Chaser 更新之后才执行，过场标志从第 2 个 tick 才生效，Chaser 在第 1 个 tick 已看到 User；改为在每个关卡 tick 开头开始序列（参考 `PlaySequence` 在任何更新之前调用 `BeginCutScene`）。测试 `cut_scene_controlled_actor_flag_hides_the_user_from_the_chaser`（Flags 40 = CUT_SCENE|控制对象：第 10 与第 50 tick 位置相同，第 65 到 95 tick 恢复移动；普通 CUT_SCENE 正常追逐）先 RED，修正开始时机后 GREEN；三项变异（不跳过、判错位、开始推迟到第 2 tick）判红，其中最后一项首次写法编译失败、重做后判红。NO_PHYSICS 在参考中只写 `es_UpdatePhysics` CVar，实体系统未读取它（参考源码中只有注册与 `ViewSystem` 的写入），因此不改变行为，Break 不实现。

补充：NO_TRIGGERS。参考 `es_DisableTriggers` 为真时，`CEntity::SendEvent`（`Entity.cpp:185`）对 `ProximityTrigger` 与 `AreaTrigger` 类实体丢弃 ENTERAREA/LEAVEAREA。core_app 每个关卡 tick 开始时按过场标志设置 `triggers_disabled`，区域回调对触发区域（`trigger_area`）的进入直接丢弃；Chaser 的视线区域属于 AI 感知，不是触发器实体，不受影响。测试 `cut_scene_no_triggers_drops_the_area_enter`（User 约在第 30 tick 走入触发区域；3 s 的 CUT_SCENE|NO_TRIGGERS 序列下 flow post 为 0 次，普通 CUT_SCENE 下为 1 次）先 RED 后 GREEN；变异“不丢弃”“判错位”判红；“视线区域也被丢弃”的变异最初未被现有测试抓到；已补充同一场景的 `nav_version` 断言：NO_TRIGGERS 吞掉触发区域的 flow post 时，视线区域的进入仍生成动态墙，该变异现在判红。

补充：世界声音标志（参考 IAnimSequence 的 0x0200 位，Break 记为 `MOVIE_SEQUENCE_NO_WORLD_SOUNDS`）。参考 `BeginCutScene`（`ViewSystem.cpp:515`）对带该位的过场调用 `SetMovieFadeoutVolume(0)`，`EndCutScene`（`ViewSystem.cpp:602`）设回 1；`CSound::CalcSoundVolume`（`Sound.cpp:1332`）对所有不带 `FLAG_SOUND_MOVIE` 的声音乘上这个值，并在每次声音属性更新时重算，所以正在播放的声音也随之变化。core_app 新增音频命令 `CORE_APP_AUDIO_WORLD_VOLUME`（`core_app_audio_set_world_volume`，取值 [0, 1]，越界返回 INVALID）：device 模式下排空时设置主总线增益（`audio_bus_set_gain(AUDIO_BUS_MASTER)`，对已在播放的音源立即生效），record 模式写 `event=audio kind=world_volume sequence=N volume=V`。关卡 tick 开头（开始序列之后）和推进序列之后各同步一次：过场标志含该位时写 0，不含时写回 1，只在变化时入队。core_app 目前只有关卡声音（Chaser 与物品），没有带 `FLAG_SOUND_MOVIE` 的过场声音，所以主总线就是参考中被淡出的那部分。

测试：`audio_world_volume_sets_the_master_fader`（FAKE 后端：排空前主总线仍为 1，排空后为 0，再设回 1；-1、2 与空指针返回 INVALID；停止接收后返回 CLOSED；trace 两行按队列序号）与 `cut_scene_no_world_sounds_mutes_the_world_while_it_plays`（Flags 520 = CUT_SCENE|世界声音的 1 s 序列：第 1 个 tick 写 volume=0，第一个 playing=0 的 tick 写 volume=1，各一次；Flags 8 与不带 CUT_SCENE 的 Flags 512 都不写）先因函数不存在编译失败为 RED，后 GREEN。测试初版把恢复写死在第 60 tick，实际第 60 tick 仍在播放、第 61 tick 才停止，改为按 `playing=0` 定位。变异 5 项判红：不看标志、恢复时也写 0、推进后不同步、排空不设主总线、上界不检查。另外首轮变异脚本用 `grep -q` 截断了链接输出，产生 0 字节的测试程序，结果作废并重做。ASan+UBSan 114/114。真实 CLI：`--audio record` 与 `--audio device`（PulseAudio）各跑一次，第 1 tick 写 volume=0，第 61 tick（playing=0）写 volume=1。

参考中 `BeginCutScene` 的按键屏蔽与切换 ActionMap、暂停与恢复、重置屏幕特效都是注释掉的 TODO，参考引擎本身不执行，Break 也不实现。

## 15. 第十四步：视图系统的相机交接与混合（2026-12-14 交付，未接入 core_app）

`engine/src/movie/movie_view.{h,c}` 移植参考视图系统里与序列相机有关的部分：
- `SViewParams` 的混合（`IViewSystem.h`）：构造默认值（blend 开，位置速度 5，旋转速度 10）、`BlendFrom`、`SaveLast`、`UpdateBlending`。视图 id 变化后的第一帧，偏移取“旧位置 − 新位置”和 `!新旋转 * 旧旋转`，视图停在旧处；之后每帧位置偏移减去 `min(1, 速度 × dt)` 的比例，旋转偏移向单位四元数 slerp `min(1, dt × 旋转速度)`（与位置一样钳制，长帧不越过新旋转）。
- `CView::Update`（`View.cpp:48`）：只更新活动视图，顺序为 SaveLast、取链接实体的位置和旋转、UpdateBlending；实体不存在时解除链接。`CViewSystem::Update` 把 `justActivated` 交给相机一帧后清掉。
- `CViewSystem::SetActiveCamera`（`ViewSystem.cpp:360`）：相机实体非 0 时取或建该实体的视图，填入 FOV；第一次从自有视图切走时记下 `m_preSequenceViewId`，两个混入速度都大于 0 才从原视图混入。实体为 0 时交还给记下的视图：`PerformBlendOut` 为真时新视图从序列相机混出，否则直接切换并把序列相机的参数复制给它（参考的写法）。之后清除记录。
- `BeginCutScene` / `EndCutScene` 的计数，`GetActiveViewId` 在过场期间优先返回过场相机视图，`ClearCutsceneViews`（`ViewSystem.cpp:667`）交还视图并删除过场期间创建的视图，`SetBlendParams`（PlaySequence 流节点的 BlendPosSpeed / BlendRotSpeed / PerformBlendOut 端口，默认 0、0、false）。

Break 的差异：视图表固定 16 个，满时不建视图，相机请求不改变状态；参考在交还分支里活动视图为空时会解引用空指针，Break 跳过。

测试 `test_movie_view` 15/15（先因实现不存在链接失败为 RED）：混合的逐帧数值（位置 0、2.5、4.375，旋转 0°、45°、67.5°，按公式手算）、大步长不越过、blend 关闭清零偏移、非交换旋转下第一帧保持旧旋转；默认参数下切入切出都是硬切、两个速度都要大于 0 才混入、混出从序列相机开始、同一序列内第二个相机不改变记录且不再混入、重复请求当前相机不再置 `justActivated`、过场结束交还并只删除过场期间的视图、过场之外不覆盖活动视图、实体消失解除链接、表满。变异 16 项判红（其中“结束时不删除视图”首次写法编译失败、重写后判红；“旋转偏移左右乘反”“过场外也覆盖活动视图”两项首次未被抓到，补了 `blend_rotation_offset_keeps_a_non_commuting_old_rotation` 与 `sequence_camera_overrides_the_active_view_only_in_a_cut_scene` 后判红）。ASan+UBSan 15/15。

这一步本身没有接入 core_app，接入见第十五步。

## 16. 第十五步：core_app 经视图系统交接相机（2026-12-15 交付）

core_app 不再每帧直接在序列相机与跟随相机之间二选一，而是把两者作为视图交给 `movie_view`：
- `CoreAppMovie` 持有一个 `MovieViewSystem`。加载时创建跟随视图（链接到一个不与节点冲突的实体 id）并设为活动视图，它在任何过场之前就存在，所以 `ClearCutsceneViews` 不会删掉它（参考里游戏自己的视图同样早于过场创建）。
- 参考 `CMovieSystem::SetCameraParams` 每次被节点调用都转给 `CViewSystem::SetActiveCamera`：相机节点在自己是当前相机时每帧写一次 FOV，导演节点在换相机或复位时写一次。Break 在每次播放、停止、推进之后，只要当前或上一次的相机实体非 0 就调用 `movie_view_system_set_active_camera`，把相机实体、FOV 与 `just_activated` 交过去；相机从非 0 变为 0 时就是交还。
- `PlaySequence` 对 CUT_SCENE 序列调用 `BeginCutScene`；序列停止（`movie-stop` 或播放到终点）后调用 `EndCutScene`，与参考 `InternalStopSequence` 的顺序一致（先停用节点复位相机，再结束过场）。
- 视图更新（`CView::Update`）：跟随视图取 core_app 给的眼点与目标，旋转为把相机前向 +y 转到视线方向的最短弧，FOV 置 0（默认，参考里链接对象的 `UpdateView` 每帧自己设置）；相机视图取相机节点的位置与旋转。
- 新接口 `core_app_movie_camera(movie, dt, follow_eye, follow_target, out)` 返回本帧的视图 id、眼点、单位前向、FOV 与 `just_activated`；`core_app_movie_set_blend_params` 对应 `SetBlendParams`。
- scenario 的 `movie-play` 可带三个参数 `movie-play <BlendPosSpeed> <BlendRotSpeed> <PerformBlendOut>`（速度取值 [0, 1000]，第三个为 0 或 1），对应 PlaySequence 流节点的三个端口，在序列开始时设置；不带参数时为端口默认值 0、0、0，即硬切。参数个数不是 0 或 3、越界、NaN 或 `movie-stop` 带参数都判为无效。
- 带 `--movie` 时每个关卡 tick 写一行 `event=view tick=N view=ID eye_x= eye_y= eye_z= just_activated=0|1`。

参考行为的一个细节：`PerformBlendOut` 为假而 `justActivated` 为真时，参考把序列相机视图的参数（包括尚未消化的混入偏移）复制给交还的视图，所以交还后第一帧仍带着剩余偏移，再按跟随视图的速度衰减。Break 照此实现，测试按该数值核对。

测试（先因 `CoreAppMovieCamera`、`core_app_movie_camera` 与 `movie_blend` 字段不存在而编译失败为 RED）：
- `test_core_app_movie` 新增 6 项，共 9/9：默认参数下切入切出都是硬切、跟随视图 FOV 为 0、交还时 `just_activated`；`SetBlendParams(5, 10, true)` 在 dt 0.1 下的逐帧眼点（混入 (0,6,-10)、(5,4.5,5)、(7.5,3.75,12.5)，混出 (7.5,3.75,12.5)、(3.75,4.875,1.25)）；只有一个混入速度为正时不混入；`PerformBlendOut` 为假时交还带剩余偏移 (-1.25, 6.375, -13.75)；CUT_SCENE 结束删除相机视图、普通序列保留；播放到终点也交还；跟随视图四个方向（含正后方）的前向；空指针与负 dt 返回 INVALID。
- `test_core_app_runtime` 新增 2 项并扩展解析用例，共 116/116：第 20 tick 切到 z=30 的相机、第 40 tick 交还到原视图；`movie-play 5 10 1` 第 20 tick 停在跟随眼点、第 21 tick 前进 5/60 的距离、第 40 tick 从相机视图最后眼点混出、第 45 tick 介于两者之间；`movie-play 5 10 0` 交还时跳回跟随相机附近。
- 变异 11 项全部判红：不调用 EndCutScene、丢掉 justActivated、跟随视图不设 FOV、跟随旋转符号取反、相机变 0 时不交还、不调用 BeginCutScene、位置速度不传、混出忽略标志、接受 2 个参数、混出标志上界放宽、视图更新用 dt 0。其中“跟随旋转符号取反”和“混出忽略标志”首轮未被抓到，补了 `the_follow_view_looks_at_its_target` 与 `movie-play 5 10 0` 的检查后判红。
- 首轮完整 ctest 中 `test_core_app_naming_contract` 等 4 项契约失败，原因是新注释里出现了命名契约禁止的词；改写注释后这 4 项与其余相关测试 17/17 通过。
- ASan+UBSan：`test_core_app_movie` 9/9、`test_core_app_runtime` 116/116。
- 真实 CLI（record 模式）：`movie-play 5 10 1` 在第 20 tick 切到视图 1001 且眼点不动，第 21 tick 眼点 z 从 -10 到 -6.67，第 40 tick 回到视图 1000 且眼点保持 z≈22.34，第 45 tick 为 10.93。

多序列同时播放时的过场计数已由 `movie_view_system_begin_cut_scene/end_cut_scene` 实现，子序列与父序列过场标志合并见第二十五步。GPU 实拍见第十六步，震屏见第十七步，视锥见第二十步。

## 17. 第十六步：真实设备上核对相机交接（2026-12-15 交付）

record 模式只证明视图系统给出的眼点与混合数值；`test_core_app_movie_gpu_<backend>`（`engine/tests/test_core_app_movie_gpu.cmake`，标签 `gpu;core_app;movie`，在已选 Vulkan 或 OpenGL 的构建中注册）证明设备确实按这个视图绘制。它在真实设备上（`--render=<backend> --require-device`，禁止回退）跑同一个 `--movie` 序列五次、每次截一张 640×480：
- follow：第 15 tick，`movie-play` 之前，跟随相机；
- shot：第 35 tick，序列相机（眼点 (0, 3, 12)，`Rotate` 把 +y 转到 -z，从另一侧看关卡；默认端口即硬切）；
- back：第 55 tick，第 40 tick `movie-stop` 交还之后；
- blend_start：`movie-play 5 10 1`，第 20 tick（序列开始的那一帧）；
- narrow：同一相机加 20° 的 FOV 轨道，第 35 tick。

昼夜会改变两个 tick 之间的着色，所以比较的是覆盖（不等于清屏色的像素）。判据：每张都有几何；shot 与 follow 的覆盖差至少 1%；back、blend_start 与 follow 的覆盖差不超过 shot 差的十分之一；narrow 覆盖更多且与 shot 的覆盖差至少 1%。每次运行还要求 trace 中有真实设备（`result=ready`）、一张截图，以及截图 tick 的 `event=view`。无显示或设备时报告 UNAVAILABLE。

本机结果（Intel UHD TGL GT1，Mesa）：Vulkan 与 OpenGL 均通过，覆盖 follow 6240、shot 4830、back 6240、narrow 更多；follow/shot 覆盖差 11070、follow/back 0、shot/narrow 10050。follow/blend_start 在 Vulkan 为 0，在 OpenGL 为 624：第一帧混合把跟随旋转经过 `rotation * (!rotation * last)` 重建，只在舍入范围内等于原旋转，OpenGL 上一块几乎掠射的薄顶面因此少画了 624 像素（推测是舍入翻转了这块掠射面；不带过场的第 15 与第 20 tick 截图覆盖差为 0，排除了场景本身的变化）。判据因此取 shot 差的十分之一而不是 0。

变异：渲染不用视图系统的眼点与前向、不用序列的 FOV，两项都使 Vulkan 与 OpenGL 用例判红（第二项是在加入 narrow 一轮之后才判红，此前未覆盖）。

脚本初版把截图事件放在 `movie-stop` 之后的行里，scenario 要求按 tick 排序，运行以 `stage=scenario` 失败，已按 tick 插入。初版序列相机放在 (0, 40, 60) 且看向关卡之外，shot 截图只有清屏色，无法区分“设备按序列相机绘制”与“什么都没画”，改为从另一侧看关卡。

sanitizer 树：新用例与既有 `test_core_app_gpu_*` 一起挂上同样的第三方 suppression。本机 ASan 树里既有的 `test_core_app_gpu_vulkan` 与新用例都因 `libdbus` 与已卸载驱动模块（unknown module）的泄漏失败，与本步无关，未处理。CI 仍用 `-LE "graphics|fuzz|gpu"` 排除 GPU 用例，本步证据只来自本机。

## 18. 第十七步：视图震屏（2026-12-15 交付，未接入 core_app）

`movie_view` 移植参考 `CView` 的震屏（`View.cpp` 的 `SetViewShake`、`SetViewShakeEx`、`ProcessShaking`、`ProcessShake` 及其三个子步骤、`StopShake`、`ResetShaking`，参数结构 `IViewSystem.h` 的 `SShakeParams`）：
- 每个视图最多 8 个震屏（参考是不限长的 vector，Break 满时忽略新 id）。同一 id 复用并把已用时间清零；`update_only` 只改频率；频率下限 0.00001；`c_shakeMult`（`movie_view_system_set_shake_mult`，默认 1）在设置时乘到角度与位移上，小于 0.001 时整次调用被忽略。`SetViewShake` 等于淡入 0、持续 0、淡出为给定时长。
- 每帧（`CView::Update` 的 SaveLast 之后、取实体位置之前）：未结束的震屏按淡入 / 持续 / 淡出算幅度（被 `StopShake` 打断后每秒降 2，常驻震屏淡入后保持 1）；到达下一次的时间就生成新目标（角度 `SetRotationXYZ`、翻转、随机扰动，再按 `1 - ratio²` 向单位衰减），以 `min(1, dt / 频率)` 向目标 slerp / lerp。超过总时长或打断后幅度低于 0.05 时进入最终衰减：每帧按 `5 × dt` 回到单位，四元数在 0.0001 内且位移长度平方低于 0.01 时停止。
- 合成结果写入 `MovieViewParams` 的 `current_shake_quat`、`current_shake_shift`、`shaking_ratio`（取最大）与 `ground_only`。位移先乘以本帧更新前的视图旋转（参考 `currentShakeShift = rotation * currentShakeShift` 在取实体变换之前），混合之后视图旋转为 `rotation * shake` 并 `NormalizeSafe`，位置加上位移。实体消失时本帧的震屏与随机数状态一并回退。
- 随机数：参考 `RANDOM()` 取自参考的 rand 函数（模块级 `CMTRand_int32`，即 MT19937，默认种子 5489，`ESYSTEM_EVENT_RANDOM_SEED` 时重设）按 `RAND_MAX`（PC 上 0x7fff）取低位后映射到 [-1, 1]。Break 在视图系统里保存一份同样的生成器（`movie_view_system_seed`）。参考 `Ang3(RANDOM(), RANDOM(), RANDOM())` 的三个参数求值顺序未定义，参考 PC 构建（MSVC）从右到左，所以 z 分量先取；Break 按此顺序，测试用 Python 实现的 MT19937 算出的第 4–6 个值核对。

测试 `test_movie_view` 新增 10 项，共 25/25（先因类型不存在编译失败为 RED）：构造默认值；位移 2、淡出 1 s、频率 0.5、dt 0.25 的逐帧位置 0.5625、0.84375、0.359375、0.1171875，进入最终衰减后过冲到 -0.029296875 再停止，幅度 0.75、0.5、0.25、0；常驻震屏在转 90° 的实体上旋转为 `rotation * shake`，第二帧位移按上一帧震过的旋转转动；打断后幅度 1、0.5、0 再停止，未知 id 不受影响；同 id 复用、`update_only`、乘数与其下限、频率下限、`SetViewShake` 的淡出、`ground_only`、`ResetShaking`；随机扰动按参考生成器与取值顺序，换种子后不同；表满；最终衰减每 0.1 s 减半；大步长不越过目标；震屏旋转在视图自身坐标系内（手算 `z90 * x0.5`）。

变异 22 项全部判红：不翻转、线性衰减、不钳制 `dt / 频率`、最终衰减速度 4、停止阈值、打断衰减速度、打断进入最终衰减的阈值、忽略常驻、位移不随视图旋转、乘法顺序反、随机掩码 0xffff、随机取值顺序、`ground_only` 不传、去掉乘数下限、复用时不清零时间、去掉频率下限、`StopShake` 不看 id、`SetViewShake` 忽略时长、默认种子。其中“不钳制”“最终衰减速度”“乘法顺序”首轮未被抓到，补了后三项测试后判红；另有三项首轮因变异文本写错而编译失败，重写后判红。ASan+UBSan 25/25。

core_app 尚未调用视图震屏：参考里触发它的是流图节点（`FlowCameraNodes.cpp` 的 ViewShake 与 ViewShakeEx，移植见第二十一步）与游戏代码（武器、爆炸、`Environment/Shake.cpp`，更新逻辑移植见第 55 节）。相机节点的 Shake 轨道是另一条路径，见第十八步。

## 19. 第十八步：相机节点的 Shake 轨道（2026-12-15 交付）

参考 `CAnimCameraNode`（`AnimCameraNode.cpp`）的 Shake 轨道不经过视图系统，而是直接转动相机实体：
- 轨道 `APARAM_SHAKEMULT`（ParamId 27，类型 `ATRACK_CAMERASHAKE` 19）是四个 Bezier 子轨道的复合轨道：振幅 A、B 与频率 A、B 的乘数。`CreateTrack` 用节点的乘数作子轨道默认值（`movie_camera_node_create_shake_track`）；从 XML 加载时 `SerializeAnims` 用的是 `CreateTrackInternal`，所以子轨道默认 0，只有写了 `defaultValue` 才不同。节点属性 `FOV`、`AmplitudeA/B`、`AmplitudeA/BMult`、`FrequencyA/B`、`FrequencyA/BMult`、`NoiseA/BAmpMult`、`NoiseA/BFreqMult`、`TimeOffsetA/B` 照 `Serialize` 读取，两组相位都置为重设。
- 每帧（`Animate` 在实体轨道与 FOV 之后，`movie_camera_node_animate_shake`）：轨道在当前时间的值替换节点的四个乘数，变化即算节点被动画。有轨道、有实体、不是单帧（停止时的最后一帧、复位、跳转），且任一振幅乘数非 0 时：取实体旋转的 `GetAnglesXYZ`（换算为度），对每个振幅乘数非 0 的震动调用 `ApplyCameraShake`，再 `SetRotationXYZ` 写回节点与实体。`ApplyCameraShake` 第一次按 `(t + 15, t + 55.1, t + 101.2) × 频率 × 乘数`（噪声相位为 70、10、30.5，`t` 为帧开始时间加时间偏移）设相位，之后每帧加 `(time − prevTime) × 频率 × 乘数`；角度加上 `Noise1D(相位) × 振幅 × 乘数` 与噪声项。因为写回的是实体旋转，下一帧在已震过的旋转上继续叠加。
- 帧开始时间：参考读 `gEnv->pTimer->GetFrameStartTime()`，Break 由宿主写入 `MovieSequence.frame_time` 并在节点动画时传给相机节点；core_app 用已播放的固定步长累计秒数。
- 噪声：参考 `CSystem::GetNoiseGen()` 是首次调用时构造的 `CPNoise3`（`PNoise3.h`）：用模块生成器做 256 次 `rand32 & 255` 置换，再取 256 组 `frand − 0.5` 三维梯度并归一化（`isqrt_safe_tpl`，加 `FLT_MIN`）。新模块 `engine/src/movie/movie_noise.{h,c}` 移植 `CMTRand_int32`（MT19937）与 `CPNoise3::Initialize`、`Noise1D`，视图震屏也改用这个生成器。core_app 以种子 5489（生成器默认值）建一张表交给所有相机节点；参考的表取决于首次调用前生成器已被取用多少次，这一点 Break 不复现。

测试（先因 `MovieNoise` 等不存在编译失败为 RED）：
- `test_movie_camera_node` 新增 7 项，共 10/10：噪声表与 `Noise1D` 的数值（置换 92、78，梯度 -0.403209627 等，`Noise1D(0.25) = -0.146643639`，由 Python 移植的参考生成器与噪声按 float 算出）；单个震动连续三帧的旋转四元数（在已震过的旋转上叠加）；转 90° 的实体；两组震动加噪声乘数与时间偏移；无轨道、乘数为 0、单帧、无实体时不转动；`CreateTrack` 的默认值；相位按每帧的乘数推进、乘数为 0 的震动不推进。
- `test_movie_sequence` 新增 1 项（6/6）：序列把帧时间交给相机节点（相位 x = 25），之后按时间差推进，停止时的单帧不转动。
- `test_movie_xml` 新增 1 项（5/5）：轨道与全部节点属性读入，缺默认值的子轨道为 0，子轨道不是 4 个、旧式 `<SubTrack>`、实体节点上的该轨道都被拒绝；去掉加载代码后判红。
- `test_core_app_movie` 新增 1 项（10/10）：带 Shake 轨道的序列相机视图前向逐帧变化，两次运行逐位相同；去掉 core_app 的接线后判红。
- 变异 25 项全部判红（不置换、不归一化、线性权重、同一梯度、浮点比例、相位偏移、时间偏移、推进不乘乘数、从不推进、噪声振幅与频率不按乘数缩放、不保存 prevTime、单帧也转动、乘数为 0 的震动也执行、不查实体、忽略实体角度、乘数变化不算动画、节点旋转不更新、轨道取时间 0、序列不传单帧、序列传动画时间、两个属性不读、不置轨道标志、子轨道数检查放宽）。其中“从不推进”“乘数为 0 的震动也执行”“轨道取时间 0”首轮未被抓到，补了 `the_phase_advances_with_each_frames_multiplier` 后判红；另有两项首轮变异文本不能编译，重写后判红。ASan+UBSan 下五个相关测试全部通过，GPU 用例 `test_core_app_movie_gpu_*` 仍通过。

Shake 轨道以外的 `SHAKEAMP*`/`SHAKEFREQ*`/`SHAKENOISE`/`SHAKEWORKING` 不是独立轨道，参考只在 `SetParamValue` 中处理；这些参数读写已在第三十八步交付（见第 39 节）。

## 20. 第十九步：相机节点的景深轨道与焦点实体（2026-12-15 交付）

参考 `CAnimCameraNode::Animate` 的其余两条轨道：
- 景深轨道 `APARAM_DEPTH_OF_FIELD`（ParamId 30，类型 `ATRACK_DEPTH_OF_FIELD` 20，三个子轨道：对焦距离、对焦范围、模糊量）。节点的实体是电影相机时，有该轨道就调用 `SetPostEffectParam("Dof_Active", 1)` 并写入 `Dof_FocusDistance`、`Dof_FocusRange`、`Dof_BlurAmount` 在当前时间的值；没有该轨道就写 `Dof_Active` 为 0（参考注释：没有景深轨道的相机不做景深）。不是电影相机时不写。节点保存本帧的值（`m_fDOF`），XML 属性 `DepthOfField` 读入它。Break 用节点上的 `post_effect` 回调代替 `p3DEngine->SetPostEffectParam`。
- 焦点实体轨道 `APARAM_FOCUS_ENTITY`（相机节点的 `APARAM_USER`，即 ParamId 100，选择轨道）：当前有效键变化时（单帧时只认恰好落在当前时间的键）按名字找实体，空名或找不到时为 0；`Reset` 把上一个键清回 -1。参考随后只有一条“`SetCameraFocus` 不支持”的断言，没有其它效果，Break 同样只记录焦点实体。
- core_app：相机节点的 `post_effect` 写入 `CoreAppMovieStats` 的 `dof_active`、`dof_focus_distance`、`dof_focus_range`、`dof_blur_amount`，当前电影相机的焦点实体写入 `focus_entity`（序列内节点的 id）。core_app 的渲染没有景深通道（景深只在 `main.c` 的旧渲染路径里），所以这些值目前到此为止，不影响画面。

测试（先因字段不存在编译失败或断言失败为 RED）：`test_movie_camera_node` 12/12（是电影相机时的四个后处理参数及其按时间插值的值，没有轨道时只写 0，不是相机时不写；焦点键按时间、单帧只认恰好的键、复位、空名与未知名清零）；`test_movie_xml` 6/6（两条轨道与 `DepthOfField` 属性读入，子轨道不是 3 个、实体节点上的两条轨道被拒绝）；`test_movie_sequence` 7/7（序列推进焦点轨道，停止时复位）；`test_core_app_movie` 11/11（第二次推进时相机已被导演选中才写景深，焦点在 0.5 s 指向 Chaser 节点，换到无景深轨道的相机后 `dof_active` 为 0）。变异 17 项全部判红，其中“模糊量取时间 0”“焦点不先清零”首轮未被抓到，补了按时间变化的模糊量与空名键后判红；“单帧也换焦点”首轮变异文本不能编译，重写后判红。ASan+UBSan 下四个测试全部通过。

## 21. 第二十步：视图的视锥（2026-12-15 交付，未接入 core_app）

参考 `CView::Update`（`View.cpp:99`）在混合之后给视图相机设视锥：FOV 小于 0.001 时用 `DEFAULT_FOV`（75°，`Cry_Camera.h`），视图参数的 `nearplane` 大于 0.01 时用它，否则用 `cl_camera_nearz`（默认 `DEFAULT_NEAR` 0.25），远平面为 3D 引擎的最远视距。Break 在 `MovieViewParams` 加 `nearplane`，视图记录本次更新设下的 `camera_fov`、`camera_near`、`camera_far`；`movie_view_system_set_default_near` 对应 `cl_camera_nearz`，`movie_view_system_set_max_view_distance` 对应 `GetMaxViewDistance`（未设置时取 `DEFAULT_FAR` 1024）。实体消失的那次更新不改视锥。

测试 `test_movie_view` 26/26（新增一项先因字段不存在编译失败）：两个阈值的两侧（FOV 0.0009 与 0.001，近平面 0.01 与 0.011）、默认值、设置默认近平面与远距离、实体消失时不变。变异 6 项判红（近平面阈值改为 0、FOV 阈值含等号、默认 FOV 60°、默认近平面 0.1、默认远距离 1000、不设远平面）。ASan+UBSan 26/26。

core_app 的投影仍是自己的（FOV 默认 1 弧度、近 0.1、远 200，只在序列相机给出 FOV 时替换 FOV）。改成参考的 75° 与 0.25 会改变所有关卡画面，不只是过场，所以本步不接入，留待单独评估。

## 22. 第二十一步：Camera:ViewShake 与 Camera:ViewShakeEx 流图节点逻辑（2026-12-15 交付；运行时与 core_app 接入见第 53、54 节）

`engine/src/movie/movie_view_shake_node.{h,c}` 移植参考 `CFlowNode_CameraViewShake` 与 `CFlowNode_CameraViewShakeEx`（`FlowCameraNodes.cpp`）的 `ProcessEvent`：
- 输入端口与默认值照 `GetConfiguration`：ViewShake 为时长 1、频率 10、随机 0.1、RangeMax 30；ViewShakeEx 为角度 (0.7, 0.7, 0.7)°、位移 0.01、频率 12、随机 1、淡出 3、预设 0。
- 激活时：节点实体必须是本地控制对象（`InputEntityIsLocalPlayer`）。ViewShakeEx 的 Stop 端口对节点的视图调用 `StopShake(24)`。其余情况只有 Trigger 或 Frequency 端口激活时才动作；只有 Frequency 激活时是 `bUpdateOnly`（只改频率）。视图取第一人称（客户端角色的视图，按 Restrict 端口要求在载具内或不在载具内）或当前活动视图，且必须就是活动视图。角度由度换为弧度，频率端口取倒数作为周期（0 原样传入，由视图下限 0.00001 处理），角度与位移乘以 `clamp((RangeMax − Distance) / (RangeMax − RangeMin), 0, 1)`，id 为 `FLOWGRAPH_SHAKE_ID` 24，翻转开。ViewShake 走 `SetViewShake`（淡出为时长，其余为 0），ViewShakeEx 走 `SetViewShakeEx`（持续、淡入、淡出，持续 −1 为常驻）。
- ViewShakeEx 的预设 1–4（DistantExplosion、CloseExplosion、SmallTremor、SmallTremor2）替换全部参数端口（含 Restrict 与 View，均为默认值），越界的预设值使用端口。
- 节点向宿主询问的部分（本地控制对象、客户端角色、所乘载具、控制对象的视图、活动视图）由 `MovieViewShakeNodeHost` 给出。本步只提供节点逻辑；非 Ex 节点随后注册到 `break_flow` 并接入 core_app，见第 53 节。

测试 `test_movie_view` 新增 4 项，共 30/30（先因类型不存在编译失败为 RED）：两种节点的端口默认值；Trigger 的角度换算、频率取倒数、距离衰减的三种情况、`ground_only`、只改频率、频率 0；本地控制对象、活动视图、第一人称与当前视图、无客户端角色、两种载具限制、无控制对象的视图；ViewShakeEx 的持续 / 淡入 / 淡出、常驻、Stop、预设 2、3、4 与越界预设。变异 16 项全部判红，其中“预设上界去掉”首轮未被抓到，补了越界预设循环后判红。ASan+UBSan 30/30。

## 23. 第二十二步：导演节点的 Sequence 轨道（2026-12-15 交付，未接入 core_app）

参考 `CAnimSceneNode` 的 Sequence 轨道（`APARAM_SEQUENCE` 13，`CSequenceTrack`，类型 `ATRACK_SEQUENCE` 18）在导演节点里播放子序列：
- 键 `ISequenceKey`（`AnimKey.h`）：序列名、时长、覆盖起止时间、`bDoNotStop`。XML 照 `CSequenceTrack::SerializeKey` 读 `node`、`overridetimes`、`donotstop`（`getAttr(bool)` 为 `atoi != 0`），只有 `overridetimes` 为真时才读 `starttime` / `endtime`（缺省 0），否则两者为 0。轨道的键时长（`GetKeyInfo`）参与 LOOP / CYCLE 的回绕长度。
- `Animate`：当前有效键变化，或该键的序列没有在播放时，调用 `ApplySequenceKey`（参考把“单帧只认恰好的键”的判断注释掉了，所以单帧也执行）：键不带 `bDoNotStop` 时先停止上一个键的序列；有效键且名字非空时，找到序列就把键的时长设为序列时间范围长度（覆盖时为 `max(0, end − start)`，并用覆盖起止时间播放）并写回键，然后以导演所在序列为父序列、`bResetFx` 与 tracked 都为真调用 `PlaySequence`；找不到的名字仍按名字调用（参考里由 `PlaySequence` 记录“未找到”）。键没变但子序列已自己结束时，“上一个键”就是同一个键，所以会先停止再重新播放（停止一个未在播放的序列在参考中没有效果）。
- `Reset`：上一个键有效时停止它的序列，然后清除所有上一个键。
- Break 由节点钩子 `find_sequence`、`sequence_is_playing`、`play_sequence`、`stop_sequence` 访问电影系统。编辑器模式下按导演时间直接驱动子序列的分支（`IsEditorMode`）不移植。

测试（先因字段不存在编译失败或加载失败为 RED）：`test_movie_scene_node` 7/7（播放与停止顺序、子序列结束后重播、时长写回、复位停止；覆盖时间、负区间时长为 0、不停止上一个、未知名字不改时长、复位期间不执行；空名键只停止上一个、LOOP 回绕长度含时长）；`test_movie_xml` 7/7（四种键的属性读取）。变异 14 项全部判红，其中“空名也播放”“回绕长度不含时长”首轮未被抓到，补了 `sequence_track_empty_key_and_loop_length` 后判红；“子序列结束不重播”首轮变异文本不能编译，重写后判红。ASan+UBSan 下相关测试全部通过。

子序列与父序列的过场标志合并（`GetCutSceneFlags` 的 `m_pParentSequence` 分支）和多序列播放已在第二十四至二十六步接入 core_app 的 `<SequenceData>` 序列库；过场计数由视图系统实现，编辑器子序列预览见第四十九步。

同时修正上一步文档中的用词以满足仓库命名契约（`test_repo_naming_contract` 禁止的词），上一步的提交 `7fda5ac3` 在推送时没有跑该契约。

## 24. 第二十三步：序列库（`<SequenceData>`，2026-12-15 交付，未接入 core_app）

参考 `CMovieSystem::Serialize`（`Movie.cpp:763`）读取根下 `<SequenceData>` 的每个子元素为一个序列，`LoadSequence`（`Movie.cpp:143`）在加入列表前删除同名旧序列（`FindSequence` 用 `stricmp`，不区分大小写），新序列 `push_back` 到末尾；第一个加载失败就返回。`movie_xml_library_load`（`engine/src/movie/movie_xml.{h,c}`）照此加载，根是 `<Sequence>` 时视为一个序列（对应对单个文件的 `LoadSequence`）。每个序列单独分配（一个序列块约 235 MiB 的虚拟地址，固定容量的节点与轨道数组），地址不变；库加载用 `calloc` 得到的零页直接加载，不再整块 `memset`，只有实际加载的节点占用物理内存（32 个空序列约 3 MiB，先前约 7.5 GiB）；序列 id 按加载顺序 1、2、3……分配，被替换的 id 不复用。列表上限 `MOVIE_XML_LIBRARY_MAX` 32，超出返回 OVERLOAD 且不保留任何序列（参考是不限长的 list）；任一序列失败时同样不保留，错误为 `sequence N: ` 加上该序列的加载错误（参考在失败处返回，已加载的部分留在列表里，Break 改为全部丢弃，以免半个库被使用）。查询：`movie_xml_library_count`、`_at`（列表顺序）、`_find`（不区分大小写）、`_by_id`。

测试 `test_movie_xml` 新增 3 项，共 10/10（先因类型不存在编译失败为 RED）：`<SequenceData>` 三个序列中大小写不同的同名序列替换前者并排到末尾、按名查找不区分大小写、按 id 查找；单个 `<Sequence>` 根；第二个序列失败时报 `sequence 2: node Type 4` 且不返回库；没有 `<SequenceData>` 的根；替换后 id 继续递增（a、b、c、A 中新的 a 为 4；a、A、b 中 b 为 3）；恰好 32 个可加载、`_at(32)` 为空，33 个为 OVERLOAD。变异 8 项全部判红（区分大小写、替换时不释放（ASan 报泄漏）、不替换、id 按列表长度复用、不认单个根、错误序号差一、按 id 查找错位、`_at` 越界），其中“id 复用”与“`_at` 越界”首轮未被抓到，补了 id 与容量用例后判红。ASan+UBSan 10/10。

core_app 接入见第二十五步。

## 25. 第二十四步：在 Animate 中播放与停止序列（2026-12-15 交付）

导演节点的 Sequence 轨道在 `Animate` 里调用 `PlaySequence` / `StopSequence`，所以 `CMovieSystem::Update`（`Movie.cpp:672`）的遍历会在回调里被修改。参考的播放列表是 `std::list`：新序列 `push_back` 到末尾，迭代器在后续继续走到它，所以子序列在同一次 Update 里就被推进；停止的是别的序列时只删掉那个元素，当前迭代器不受影响，删掉排在后面的序列则这一轮不再推进它；序列在自己的 `Animate` 里停止自己时参考是未定义行为（删除了正在迭代的元素）。Break 的播放列表是连续数组，原先删除前面的元素会让后一个序列被跳过、停止自己会跳过下一个。`movie_playback_update` 改为在每次 `Animate` 后按 id 重新定位当前序列：仍在播放时从它新的位置继续，被移除时从顶替它的元素继续；停止自己定义为“移除后继续推进下一个”，即使同一次 `Animate` 又播放了别的序列、列表长度不变也是如此。

测试 `test_movie_playback` 新增 3 项，共 10/10（修改前两项失败：删除前面的序列后第三个序列未被推进，停止自己后下一个未被推进）：在 Animate 中播放的序列同一次 Update 里被推进；停止前面的序列不跳过下一个，停止后面的序列这一轮不再推进它；停止自己后下一个仍被推进。变异 2 项（不按新位置定位、移除后不回退下标）判红。ASan+UBSan 10/10。

## 26. 第二十五步：core_app 播放序列库与子序列（2026-12-15 交付）

`--movie` 改为加载序列库（`<SequenceData>`，或单个 `<Sequence>` 根，后者行为与之前相同），播放并停止库中第一个序列。`engine/apps/core_app/core_app_movie.c`：
- 实体按名字在整个库里查找（`FindEntityByName` 只有一个实体表）：库中第一个同名节点就是该实体，id 为 `序列位置 × 64 + 节点序号 + 1`，所以第一个序列的 id 与之前相同。相机节点的实体 id 在整个库加载完后再查一次（加载某个序列时还看不到后面序列里的名字）。
- 导演节点的 Sequence 轨道钩子在库中查找（不区分大小写）、判断是否在播放、播放与停止子序列；子序列以 tracked 方式播放（参考 `ApplySequenceKey` 传 `bTrackedSequence = true`），超过自己的终点后留在播放列表里、不再推进，直到导演停止它。参考 `CAnimSceneNode::Activate(true)`（`SceneNode.cpp:134`）在序列激活时就按子序列设置每个键的时长，这一步之前没有移植，导致 LOOP 轨道在第一次应用键之前用 0 时长回绕；本步在 `movie_sequence_activate` 中调用新的 `movie_scene_node_activate` 补上。
- 过场：播放事件 START 时，CUT_SCENE 序列记下父序列（`SetParentSequence`，由发起播放的导演所在序列给出），以 `GetCutSceneFlags()`（自己的位加父序列链的位）设置过场标志并调用视图系统 `BeginCutScene`；STOP / ABORTED 时以 `GetCutSceneFlags(true)`（自己的位减去父序列的位）清除并 `EndCutScene`，再清除父序列。参考 `BeginCutScene` / `EndCutScene` 设置与清除 CVar，并不计数，所以 Break 的标志也是“置位 / 清位”而非计数：子序列结束时只清掉父序列没有的位。视图系统的过场计数随 Begin / End 增减。
- 每个序列只在本次推进中被动画时上报其 User / Chaser 节点的位置：序列开始后的第一帧总是上报，之后只在变化时上报；同一帧多个序列都写同一角色时，库中靠后的序列的值生效。
- `CoreAppMovieStats.playing_sequences` 给出播放列表长度，`playing` 仍只表示第一个序列。

测试 `test_core_app_movie` 新增 9 项，共 20/20（先因字段不存在编译失败为 RED；一项已有测试的错误串改为 `sequence 1: node Type 4`）：导演在 0.5 播放子序列、子序列驱动 Chaser、空键在 2 停止它（停止时跳到子序列终点 x = 10），未播放的序列不影响角色；子序列过场标志与父序列合并、结束时保留父序列也有的位，非过场子序列不加标志；停止主序列会复位导演从而停止子序列；跨序列按名字共享实体 id；子序列过了自己的终点仍留在列表中直到被停止；重新播放后第一帧再次上报角色；LOOP 的 Sequence 轨道按子序列长度回绕（这一项发现了上面的 `Activate` 缺口）；被别处停止的子序列在其键仍有效时下一帧重新播放；每次播放主序列都重新建立父子关系。`test_movie_scene_node` 新增 1 项（8/8，`Activate` 设置键时长）。真实 CLI（record 模式）：库中主序列在 0.25 s 播放 NO_TRIGGERS 子序列，Chaser 沿子序列轨道移动（z = 5，x 增大），主序列结束时一并停止。

变异 15 项中 14 项判红（不合并父序列、局部标志不减父序列、不传父序列、非 tracked、不停止、把非过场序列也当过场、上报未被动画的序列、实体 id 不含序列位置、重新播放不重置上报、播放列表长度、子序列长度、`Activate` 不设时长、序列不调用节点 `Activate`）；其中“非 tracked”“重新播放不重置上报”“子序列长度”首轮未被抓到，补了相应用例后判红，“判断是否播放总为真”在补了被别处停止的用例后判红。“结束后不清除父序列”存活：参考每次 `PlaySequence` 都会重新设置父序列，所以残留的父序列在下一次 START 前不会被读到，是等价变异。ASan+UBSan 下 `test_core_app_movie` 20/20、`test_core_app_runtime` 116/116 及相关 movie 测试全部通过；GPU 用例 `test_core_app_movie_gpu_*` 仍通过。

补充（2026-12-15 复查）：父序列链可以成环。主序列停止时只停止导演上一个键的子序列，带 `donotstop` 的键会让更早的子序列继续播放并保留父序列；该子序列的导演再次播放主序列时，两者互为父序列，原先递归的 `GetCutSceneFlags` 会无限递归、栈溢出。现在沿父序列链迭代，每个序列只计一次，成环时到已访问的序列为止。另外 `<SequenceData>` 为空的库在加载时判为 INVALID（`no sequence`），否则 play/stop/update 会对第一个序列的 NULL 解引用；`core_app_movie_update` 对非有限 dt 返回 INVALID（与 `core_app_movie_camera` 一致），不再让 `inf` 写进时钟。测试 `a_parent_cycle_keeps_the_cut_scene_flags_finite`、`an_empty_sequence_library_is_refused`、`a_non_finite_step_is_refused`（`test_core_app_movie` 37/37），去掉对应修正后分别为段错误、断言失败、断言失败。

## 27. 第二十六步：控制台变量节点（CVar node，2026-12-15 交付）

参考 `CAnimCVarNode`（`CVarNode.cpp`，节点类型 `ANODE_CVAR` 4）：节点名就是控制台变量名，唯一的 Value 轨道（`APARAM_FLOAT_1` 19，Bezier 浮点）在播放时设置该变量。`engine/src/movie/movie_cvar_node.{h,c}`：
- 构造时 `m_value = -1e-20`，`SetName` 时若变量存在则取其当前值（`GetFVal`）；`Reset` / `Resume` 把 `m_value` 设回 -1e-20，所以复位后下一帧即使值相同也会再设一次。
- `Animate`：取轨道在当前时间的值（没有轨道时为节点的值），与 `m_value` 不同时先更新 `m_value`，再在变量存在时 `Set(float)`；变量不存在时什么也不设，也不创建变量。
- 变量经节点钩子 `get` / `set` 访问。序列把该节点纳入 Animate / Reset / `ComputeTimeRange`；XML 加载 `Type="4"` 节点及其 `ParamId 19 Type 4` 轨道，其他轨道报 UNSUPPORTED（参考 `CreateTrackInternalFloat` 对非 TCB 类型都建 Bezier 轨道，Break 只接受 Bezier 类型 4，其它类型报告而不猜测）。原先用作“未移植节点”示例的类型 4 在测试中改为类型 5（脚本变量节点，仍未移植）。
- core_app：`CoreAppConfig.cvars`（`main.c` 传入控制台的变量表）给出时，`core_app_movie_set_cvar_hooks` 把库中所有 CVar 节点接到这些变量上，此时各节点重新读取变量当前值（对应参考在节点命名时的 `SetName`）。float 变量直接取值，int 变量取截断值，bool 变量取“非 0”（参考 `ICVar::Set(float)` 的转换）；越界或只读被变量表拒绝时不设，int 变量遇到 i64 表示不了的值（如 1e30）也不设、trace 记 `set=0`（原先 `(i64)` 转换是未定义行为，变量范围为整个 i64 时会写入任意值；测试 `movie_cvar_node_value_outside_i64_is_not_set`，去掉检查后判红）。每次设置写一行 `event=movie_cvar tick name value set`。

测试：`test_movie_cvar_node` 3/3（新文件，先因源文件不存在配置失败为 RED）：命名时读取当前值、缺失变量保持 -1e-20；值变化才设置、复位后同值再设、空轨道取默认 0；缺失变量不设置但节点仍记下新值。`test_movie_xml` 新增 1 项（11/11）：加载、命名时读值、时间范围扩展、播放设置、停用复位后再设、两种错误轨道。`test_core_app_movie` 新增 1 项（21/21）：经 core_app 的钩子在平坦段不设置、下降段设置、停止帧设为最后一个键。`test_core_app_runtime` 新增 1 项（117/117）：真实 `core_app_run` 中 float 变量跟随轨道、停止帧取最后一个键 0.75、缺失变量不被创建且从不进入设置钩子。真实 CLI：`app.max_frames`（int 变量）由序列设为 30.7，trace 记 `set=1`；不存在的 `nope.var` 没有记录。

变异 15 项全部判红：节点总是设置、不记值、不复位、命名时不读、未设值改为 0、无轨道也读轨道；序列不推进、不复位、不扩展时间范围；XML 不置轨道标志、不检查轨道类型；core_app 不写变量、写错值、不接钩子；core_app_movie 不转交钩子。ASan+UBSan 下五个相关测试全部通过。

## 28. 第二十七步：事件节点与序列的轨道事件（2026-12-15 交付）

参考 `CAnimEventNode`（`EventNode.cpp`，节点类型 `ANODE_EVENT` 7）的 Track Event 轨道（`APARAM_TRACKEVENT` 22，`CTrackEventTrack`，类型 `ATRACK_TRACKEVENT` 17）在有效键变成某个键时调用 `CAnimSequence::TriggerTrackEvent(event, eventValue)`，序列把它转给监听者（`ITrackEventListener::OnTrackEvent`，原因 `TER_TRIGGERED`，参考里的监听者是流图 TrackEvent 节点）。参考 `Animate` 不看单帧与 `bResetting`，`CAnimSequence::Reset(bSeekToStart)` 在起点以 `bResetting` 推进一帧时同样会触发起点处的键；`Reset` 把上一个键设回 -1。`engine/src/movie/movie_event_node.{h,c}` 照此实现；序列增加一个监听者（`movie_sequence_set_track_event_listener`，参考可有多个，Break 一个），节点按序列 id 通知。XML 加载 `Type="7"` 节点及其 `ParamId 22 Type 17` 轨道（键读 `event` 与 `eventValue`，`CTrackEventTrack::SerializeKey`），其他轨道报 UNSUPPORTED；序列的 `<Events><Event Name/>` 名单按顺序读入 `event_names`（参考加载时还以 `TER_ADDED` 通知监听者，Break 只保存名单）。事件节点的键参与 `ComputeTimeRange`。

core_app：每个序列的监听者把事件计入 `CoreAppMovieStats.track_events` 并记下最后一个事件与值；有事件的 tick 写一行 `event=movie_track_event tick count name value`（同一 tick 多个事件时写最后一个，值为空时写 `-`）。core_app 还没有流图 TrackEvent 节点，事件到此为止。

测试：`test_movie_event_node` 2/2（新文件，先因类型不存在编译失败为 RED）：键变化时触发、同一键不重复、单帧也触发、回到首键之前为 -1 再进入时重新触发、停用复位后再触发、无监听者不出错、复位推进触发起点的键。`test_movie_xml` 新增 1 项（12/12）：加载、事件名单、时间范围由键扩展到 1、播放触发两次、两种错误轨道。`test_core_app_movie` 新增 1 项（22/22）、`test_core_app_runtime` 新增 1 项（118/118，真实 `core_app_run` 中 0.5 s 的键在第 31 tick 写出唯一一行 `count=1 name=bell value=ring`）。变异 11 项全部判红（每帧触发、对 -1 触发、不复位、丢掉值、序列不复位节点、序列 id 不传、不扩展时间范围、不检查轨道类型、不读事件名单、core_app 不接监听者、不写 trace）；其中“不检查轨道类型”首轮未被抓到，补了 `ParamId 22 Type 8` 用例后判红。ASan+UBSan 下四个相关测试全部通过。

## 29. 第二十八步：脚本变量节点（2026-12-15 交付，core_app 接线见第 38 节）

参考 `CAnimScriptVarNode`（`ScriptVarNode.cpp`，节点类型 `ANODE_SCRIPTVAR` 5）与 CVar 节点结构相同：节点名是脚本变量，Value 轨道（`APARAM_FLOAT_1` 19，Bezier）在值变化时 `SetScriptValue`；`m_value` 起始与复位后为 -1e-20，但不像 CVar 节点那样在命名时读取当前值。`SetScriptValue`：名字里没有点时 `SetGlobalValue(name, value)`；有点时第一个点之前是全局表名，之后（可再含点）是表内键，`GetGlobalValue(table)` 失败时什么也不设。`engine/src/movie/movie_script_var_node.{h,c}` 照此实现，脚本经钩子 `set_global` / `set_in_table` 访问；序列纳入 Animate / Reset / `ComputeTimeRange`，XML 加载 `Type="5"` 节点及 `ParamId 19 Type 4` 轨道，其他轨道报 UNSUPPORTED。测试中的“未移植节点”示例改为类型 6（材质节点）。

测试：`test_movie_script_var_node` 2/2（新文件，先因源文件不存在配置失败为 RED）：起始值、全局变量、只按第一个点拆分表名与键、值变化才设、复位后再设；无轨道不设、缺表不设但记下值、前导点为空表名。`test_movie_xml` 新增 1 项（13/13）。变异 10 项全部判红（总是设、不复位、按最后一个点拆、不记值、无轨道也读轨道、序列不推进、不复位、不扩展时间范围、不置轨道标志、不检查轨道类型），其中“无轨道也读轨道”首轮未被抓到，补了无轨道用例后判红。ASan+UBSan 下相关测试全部通过。

未接入 core_app：Break 的 Lua 运行时把模块放在沙箱环境里，没有给宿主设置脚本全局变量或全局表字段的接口（只有 `break_lua_runtime_set_config` 的配置项，脚本经 `break.config.get` 读取，语义不同），core_app 的脚本也没有绑定配置项。要接入需要先给 Lua 运行时增加按名字写模块全局的宿主接口，这一步没有做。

## 30. 第二十九步：组节点与父节点关系（2026-12-15 交付）

参考 `CAnimNodeGroup`（`AnimNode.h`，节点类型 `ANODE_GROUP` 8）没有参数，只作为 Track View 树中的文件夹；任何节点的 `ParentNode` 属性在所有节点加载完后由 `CAnimNode::PostLoad`（`AnimNode.cpp:604`）按 `FindNodeById` 解析为父节点，只有非 0 的 id 才解析，找不到时没有父节点。Break 增加节点种类 `MOVIE_NODE_GROUP`（`MovieGroupNode`，Animate / Reset 不做任何事），`MovieXmlSequence.parents[i]` 给出第 i 个节点的父节点序号（-1 为无），按加载顺序取第一个 id 匹配的节点；没有 `Type` 而被跳过的节点不能做父节点。组节点上的轨道：参考 `CreateTrackInternal` 找不到参数信息时返回空并丢弃该轨道，Break 报 UNSUPPORTED（`group track ParamId P Type T`）而不是静默丢弃。

实现时发现：`movie_sequence_compute_time_range` 对没有实体轨道的节点种类会解引用空指针（加入组节点后第一次出现），改为跳过这些节点。

测试 `test_movie_xml` 新增 2 项，共 15/15（先因种类与字段不存在编译失败为 RED；加入时间范围调用后段错误为第二次 RED）：组节点加载、父节点链（a → Folder → Root）、无 Type 节点不能做父节点、未知 id 无父节点、组节点的 Animate / Reset / 时间范围、组节点上的轨道被拒绝；`ParentNode="0"` 即使有 Id 为 0 的节点也不解析，同 id 取第一个。变异 6 项全部判红（按序号而非 id 解析、0 也解析、取最后一个匹配、组节点轨道静默接受、不读 `ParentNode`、去掉空轨道保护），其中“0 也解析”“取最后一个匹配”首轮未被抓到，补了第二项用例后判红。ASan+UBSan 下相关测试全部通过。

父节点关系目前只被记录：参考里父节点用于编辑器树和实体节点的参考矩阵（`GetReferenceMatrix` 对基类返回单位矩阵），播放时不改变行为。

## 31. 第三十步：材质节点（2026-12-15 交付，未接入 core_app）

参考 `CAnimMaterialNode`（`MaterialNode.cpp`，节点类型 `ANODE_MATERIAL` 6）：节点名是材质名，`Name.[n]` 表示其第 n 个子材质（`n - 1` 为下标，`atoi` 解析；`.[` 之前的名字复制进 64 字节，Break 对 64 字节及以上的名字直接不处理；n 超出 1 到 INT32_MAX 时也不处理，不会回绕成小下标）。参数为 Opacity 101、Ambient 102、Diffuse 103、Specular 104、Emission 105、Shininess 106 与 Shader Param 1–9（200–208）；浮点参数是 Bezier 轨道，颜色是三个子轨道的复合轨道。`Animate`：没有轨道时直接返回；找材质（或子材质，下标越界、小于 0 时返回），没有着色器资源时返回；然后按轨道顺序写透明度、漫反射 / 高光 / 自发光颜色（x、y、z 作 r、g、b）、高光指数与着色器参数（下标超过该材质的参数个数时跳过）。Ambient 在参考中可以建轨道但 `Animate` 没有对应分支，从不写入，Break 照此保留。

`engine/src/movie/movie_material_node.{h,c}`：材质经钩子 `find`（返回着色器参数个数）、`set_float`、`set_color` 访问；每个节点最多 16 条轨道。序列纳入 Animate 与 `ComputeTimeRange`（复合轨道按三个子轨道），Reset 不做任何事（参考没有覆盖）。XML 加载 `Type="6"` 节点：浮点参数接受 Type 4，颜色参数接受 Type 5（三个 `<NewSubTrack>`），不支持的参数或轨道类型报 UNSUPPORTED。测试中的“未移植节点”示例改为类型 9（`ANODE_ANYTRACK`，参考 `CreateNodeInternal` 不创建它）。

测试：`test_movie_material_node` 3/3（新文件，先因源文件不存在配置失败为 RED）：各参数按轨道顺序写入、Ambient 不写、超出参数个数的着色器参数跳过、空子轨道为 0；子材质 `.[2]` 取下标 1，`.[0]`、`.[3]`、`.[`、`.[x]`、未知材质、无着色器资源都不写，没有轨道时不查找材质，超长材质名不查找；支持的参数范围、颜色参数、轨道容量。`test_movie_xml` 新增 1 项（16/16）：加载、时间范围、播放写入三个参数、三种错误轨道。变异 13 项全部判红（写 Ambient、不检查着色器参数个数、子材质下标差一、负下标、超长名字、无轨道也查找、着色器参数范围、Ambient 不算颜色、容量差一、序列不推进、不扩展时间范围、不检查轨道类型）；“`.[` 后为空”的单独检查是等价变异（`atoi("") - 1` 为 -1，下标检查已覆盖），已删去。ASan+UBSan 下相关测试全部通过。

未接入 core_app：core_app 的世界表现以每个对象的 `MeshMaterial`（`engine/src/renderer/mesh_gpu.h`：底色、粗糙度、反照率贴图）为单位，没有按名字查找的材质库、子材质或着色器参数表，所以没有可接的目标。

至此参考 `CreateNodeInternal` 的八种节点（实体、导演、相机、控制台变量、脚本变量、材质、事件、组）都已移植。

## 32. 第三十一步：实体节点的 Noise 轨道（2026-12-15 交付）

参考 `CAnimEntityNode` 的 Noise 轨道（`APARAM_NOISE` 35，类型 `ATRACK_NOISE` 23，四个子轨道：位置振幅、位置频率、旋转振幅、旋转频率；`EntityNode.cpp:283` 与 `:455`）：轨道有键时（参考对每条轨道先检查 `GetNumKeys`）取四个值；位置振幅非 0 时位置加 `Noise::Get(time)`，旋转振幅非 0 时把旋转的 XYZ 角（度）加上同一形式的噪声后 `SetRotationXYZ`。`Noise::Get` 为 `Noise1D(time·freq + (15, 55.1, 101.2)·freq) · amp`。因为加的是节点上一次写出的位置与旋转（没有位置 / 旋转轨道时），噪声逐帧累积，Break 照此实现。

`movie_entity_node` 增加 `tracks.noise[4]` 与 `noise` 生成器指针（无生成器时不加噪声）；`Ang3::GetAnglesXYZ` 从相机节点移到 `movie_noise` 作为共用的 `movie_angles_xyz`。XML 在实体与相机节点上加载 `ParamId 35 Type 23`（四个 `<NewSubTrack>`，个数不对为 INVALID）；`ComputeTimeRange` 计入它的键；core_app 给所有实体与相机节点接上同一张噪声表（种子 5489）。

测试：`test_movie_entity_node` 新增 2 项（7/7，先因字段不存在编译失败为 RED）：位置与旋转噪声连续两帧的数值（由 Python 移植的参考噪声算出，位置 (0.82625729, 1.96311259, 3.03065085) 等），只有默认值没有键时跳过，振幅为 0 不写，无生成器不写。`test_movie_xml` 新增 1 项（17/17），`test_core_app_movie` 新增 1 项（23/23：Chaser 逐帧被噪声移开，两次运行逐位相同）。变异 11 项中 10 项判红（相位偏移、相位不乘频率、不检查键、旋转不以当前角为底、旋转单位、旋转用位置频率、XML 不置标志、子轨道数、不扩展时间范围、core_app 不接生成器），其中“不检查键”首轮未被抓到，补了“只有默认值”的用例后判红；“位置振幅为 0 也加”存活，是等价变异（振幅 0 时加的正是 0）。ASan+UBSan 下四个相关测试全部通过。

## 33. 第三十二步：实体节点的 LookAt 轨道（2026-12-15 交付）

参考 `CAnimEntityNode::AnimateLookAt`（`EntityNode.cpp:1468`）与 `CLookAtTrack`（`LookAtTrack.cpp`，`APARAM_LOOKAT` 21，类型 `ATRACK_LOOKAT` 16）：每帧（复位时不执行，轨道没有键时跳过）取有效键；有键时取其“附加变换”（XML `relative`，缺省 false）与骨骼集（XML `boneSet`，缺省或越界为 HeadEyes；参考的检查是 `> COUNT`，所以值 3 本身能通过），目标名与上次不同、或上次的名字非空但没有找到实体时按名字查找实体，否则沿用上次的实体；没有有效键时清空目标并恢复 HeadEyes 与“允许附加变换”。然后对目标设置角色的 look IK（`SetLookIK(true, 120°, pos, blends, allow)`，AI 实体为 `SetLookAtPointPos`），没有目标时关闭。骨骼集权重 `SelectLookIKBlends`：Eyes 全 0，HeadEyes `(0, 0, 0, 0, 0.6)`，SpineHeadEyes `(0.04, 0.06, 0.08, 0.15, 0.6)`，其他值按 HeadEyes。`Reset` 与 `Activate` 清空 LookAt 状态。

Break：`MovieKey` 增加 look-at 键，实体节点增加 `tracks.look_at`、LookAt 状态与钩子 `MovieLookAtHooks`（`find_entity`、`look_at(target, allow, blends[5])`）；序列激活时调用实体节点的 `movie_entity_node_activate`；`ComputeTimeRange` 计入它的键。目标的位置（参考取目标角色的头骨或实体世界位置）由宿主按实体 id 决定，不在节点里。core_app：User / Chaser 节点的 LookAt 写入 `CoreAppMovieStats.look_at[角色]` 与 `look_at_bone_set[角色]`（库内按名字共享的实体 id）；core_app 的角色没有 look IK，值到此为止。

测试：`test_movie_entity_node` 新增 3 项（10/10，先因字段不存在编译失败为 RED）：键前关闭、按键顺序瞄准不同目标与权重、未知目标关闭、复位期间不执行；只在名字变化时查找、复位与激活清空、未知骨骼集按 HeadEyes；找不到的目标逐帧重试直到存在、回到键前忘记名字。`test_movie_xml` 新增 1 项（18/18，五种 `boneSet` 与 `relative`），`test_core_app_movie` 新增 1 项（24/24）。变异 14 项全部判红（每帧都查找、不重试、离开键时保留名字、两组权重、附加变换、复位期间执行、复位与激活不清空、COUNT 边界、`relative`、XML 标志、时间范围、core_app 目标），其中“不重试”“离开键时保留名字”首轮未被抓到，补了 `look_at_retries_a_missing_target` 后判红。ASan+UBSan 下五个相关测试全部通过。

## 34. 第三十三步：实体节点的 Sound 轨道（2026-12-15 交付）

参考 `CAnimEntityNode` 的 Sound 轨道（`APARAM_SOUND1` 7，`CSoundTrack`，类型 `ATRACK_SOUND` 11，可有多条；`EntityNode.cpp:336` 与 `ApplySoundKey` `:940`）：
- 每帧（复位时不执行，空轨道跳过）取有效键；不循环的键在 `time + duration < 当前时间` 后视为无效。键变化、恰好在键时间、无效或单帧时调用 `ApplySoundKey`，否则对正在播放的 3D 声音做逐帧位置更新。
- `ApplySoundKey`：无效键停止当前声音；同一键直接返回；否则停止当前声音，文件名非空时按键的循环 / 语音 / 3D 设置创建声音（加载失败则没有声音），有长度时把键的时长设为 `(长度 + 10) / 1000` 并写回键；然后按键设置音量、3D 位置与半径或 2D 声像，偏移 `(当前时间 − 键时间) × 1000` 毫秒大于 30 且小于长度时从该处开始，不循环且偏移超过长度时不播放（声音已创建）。空文件名的键只用来停止上一个声音。
- `Reset`（`ReleaseSounds`）停止所有声音并把上一个键设回 -1。
- 键 `ISoundKey`：XML 照 `CSoundTrack::SerializeKey` 读 `filename volume pan duration InRadius OutRadius Stream Is3D Loop Voice LipSync desc`，缺省为构造值（音量 1、声像 127、LipSync 真）；参考对语音文件名经声音系统生成对话键，Break 保留原名。

Break：`MovieKey` 增加声音键，实体节点最多 4 条 Sound 轨道（`movie_entity_node_add_sound_track`），每条有 `MovieEntitySound` 状态，声音系统经 `MovieSoundHooks`（`create` 返回声音 id 与长度、`stop`、`start(offset 或 -1, play)`、`update`）访问。实体节点新增 `movie_entity_node_animate_frame` 接收单帧标志，序列把它传给实体节点。core_app：User / Chaser 节点的声音计入 `CoreAppMovieStats.sounds_started` / `sounds_stopped` 与 `last_sound`；core_app 的音频只有固定的关卡声音（Chaser、物品），所以序列声音只计数、不播放，长度为 0。

测试：`test_movie_entity_node` 新增 4 项（14/14，先因字段不存在编译失败为 RED）：进入键创建并播放、时长写回 1.0、3D 逐帧更新、过了时长停止、下一键先停后放、2D 不更新；循环键带偏移开始且不结束；时长未知的键过时间即无效、偏移小于 30 ms 不定位、超过真实长度时创建但不播放；空名键只停止、创建失败、单帧同键不重放、复位停止并清除、复位后再放、轨道容量；单帧走 `ApplySoundKey` 不做逐帧更新、复位期间跳过。`test_movie_xml` 新增 1 项（19/19，全部属性与缺省值）；“未移植轨道”示例改为角色动画轨道（ParamId 10 Type 10）。`test_movie_sequence` 新增 1 项（8/8，序列传递单帧标志），`test_core_app_movie` 新增 1 项（25/25）。变异 16 项中 15 项判红（不判断结束、忽略循环、不认单帧、2D 也更新、同键重放、时长公式、过长仍播放、偏移阈值、空名也创建、复位不释放、复位期间执行、XML 循环、LipSync 与声像缺省、序列不传单帧），其中“复位期间执行”“序列不传单帧”首轮未被抓到，补了两项用例后判红；“core_app 也计入不播放的开始”存活，在 core_app 中是等价的（声音长度为 0，`play` 总为真）。ASan+UBSan 下五个相关测试全部通过。

## 35. 第三十四步：实体节点的 Expression 轨道（2026-12-15 交付）

参考 `CAnimEntityNode::AnimateExpressionTrack`（`EntityNode.cpp:1341`，`APARAM_EXPRESSION1` 14，`CExprTrack` 类型 `ATRACK_EXPRESSION` 12，可有多条）：每帧（复位时不执行）遍历所有键（表情可重叠）；第一个名字为空的键结束整个遍历（参考在此 `return`）；键时间之后且 `偏移 < 淡入 + 保持 + 淡出` 的键先 `StopMorph` 再以振幅、淡入、保持、淡出与起始时间 = 偏移 `StartMorph`，并 `SetMorphSpeed(0)` 由序列驱动；未到或已结束的键跳过。`StopExpressions`（`Animate` 开头）只停止记下的表情，而记录的代码在参考中已注释掉，从不停止任何表情，Break 不移植。键 `IExprKey`：`name amp blendin hold blendout`，缺省 1、0.5、1、0.5（`CExprTrack::SerializeKey`）。

Break：`MovieKey` 增加表情键；实体节点最多 4 条 Expression 轨道（`movie_entity_node_add_expression_track`），变形经钩子 `MovieExpressionHooks.morph(key, start_time)`（一次调用对应 Stop + Start + SetMorphSpeed 0）；`ComputeTimeRange` 计入键。core_app：User / Chaser 的变形计入 `CoreAppMovieStats.morphs`、`last_morph`、`last_morph_time`（core_app 的角色没有变形目标，只计数）。

`MovieXmlSequence` 每多一种轨道就变大（现约 140 MB），`test_movie_xml` 里 17 个静态实例超过了 2 GB 的 `.bss`，链接失败；改为文件内共用一个实例。

测试：`test_movie_entity_node` 新增 1 项（15/15，先因字段不存在编译失败为 RED：两个重叠表情各自的起始时间、结束点不含、空名键终止遍历、复位期间不执行、轨道容量）；`test_movie_xml` 新增 1 项（20/20，属性与缺省值）；`test_core_app_movie` 新增 1 项（26/26，0.25–1 的键在 0.25、0.5、0.75 三帧变形，最后起始时间 0.5）。变异 10 项全部判红（空名继续、结束点包含、未到的键也执行、长度不含淡出、起始时间用绝对时间、复位期间执行、两项 XML、时间范围、core_app 起始时间）。ASan+UBSan 下五个相关测试全部通过。

## 36. 第三十五步：实体节点的 Facial Sequence 轨道（2026-12-15 交付）

参考 `CAnimEntityNode::AnimateFacialSequence`（`EntityNode.cpp:1424`，`APARAM_FACE_SEQUENCE` 20，`CFaceSeqTrack` 类型 `ATRACK_FACESEQ` 15）：实体没有角色或角色没有面部实例时直接返回；否则取当前有效键，`LoadFacialSequence(键名)` 成功后把键时长写成序列时间范围的长度（`SetKey` 写回），`t = 时间 - 键时间`；`t <= 时长` 时若 Track View 层没有在播这个序列就 `PlaySequence` 再 `PauseSequence(true)`，然后 `SeekSequence(t)`；超过时长且仍在播则 `StopSequence`。没有有效键或加载失败时不做事；复位时不执行。键 `IFaceSeqKey` 只读 `node` 属性（`CFaceSeqTrack::SerializeKey`）。

Break：轨道沿用选择键（`MOVIE_KEY_SELECT`，`selection` 与 `duration`）；面部实例经 `MovieFaceHooks`（`load`、`is_playing`、`play_paused`、`seek`、`stop`）；`ComputeTimeRange` 计入键。core_app 的角色没有面部实例，按参考的早返回不接钩子，轨道加载后什么也不做。

测试：`test_movie_entity_node` 新增 1 项（16/16，先因字段不存在编译失败为 RED：键前不动、首帧先播放暂停再定位并写回时长 2、时长端点仍定位、超过后停止一次、停止后不再停止、加载失败不动、复位期间不执行）；`test_movie_xml` 新增 1 项（21/21，先因不支持而失败为 RED：键名、时间范围、错误类型被拒）；`test_core_app_movie` 新增 1 项（27/27，没有面部实例时播放不影响角色）。变异 10 项全部判红（端点不含、不写回时长、绝对时间、总是播放、总是停止、复位期间执行、忽略加载失败、时间范围、两项 XML）。

## 37. 第三十六步：实体节点的角色动画轨道（2026-12-15 交付）

参考 `CAnimEntityNode::AnimateCharacterTrack`（`EntityNode.cpp:1173`，`APARAM_CHARACTER1` 10，`CCharacterTrack` 类型 `ATRACK_CHARACTER` 10）：活动键变化、时间恰好落在键时间或时间倒退时，计算 `t = start + (time - key.time) * speed`；动画名非空且 `t < length`（循环键不受此限）时启动动画。启动使用键的混合时间、循环与原地标志和轨道层号，随后按动画集把实际时长写回键。每帧在活动键且时长非零时把动画速度设为 0，循环键对时长取模；`dt > 0.0001` 且时长大于同阈值时先手动定位 FIFO 以触发动画事件，再把层 `layer` 到 `layer + 2` 的时间设为 `t / length`。只有前三条非空角色动画轨道执行，分别使用层 0、1、2。活动键失效时停止；参考的 `m_nPlayingAnimations` 在同层重复启动时累加、层结束只减一次，因此可能直到 Reset 才做最终停止，Break 保留这个计数行为。Reset 清活动键缓存，并在有播放计数时停止全部层一次、恢复首次启动前的根运动，同时停止 Track View 面部序列。Activate 的 `PrepareAnimations` 在有动画集时预写角色键时长和面部序列键长度。

XML 只接受 `ParamId 10 Type 10`；11/12 仅在无 `Type` 的旧格式分支折叠为 10，而 Break 对旧格式仍明确报 UNSUPPORTED。`CCharacterTrack::SerializeKey` 读 `anim length blend speed loop unload inplace start`，缺省时长、混合、起始为 0、速度 1、三个布尔为 false（不是 `ICharacterKey` 构造器的混合 0.2）。每条离散轨道也读自己的 `StartTime/EndTime`；`GetKeyInfo` 的非循环角色键时长为 `(length - start) / speed`，循环角色/声音键持续到下一键或该轨道 `EndTime`，参与 LOOP/CYCLE 回绕。相机节点没有角色动画参数，拒绝该轨道。

Break：新增 `MOVIE_KEY_CHARACTER`、`MovieCharacterHooks`，每个实体节点最多存四条轨道、只执行前三条；序列把 `MovieAnimContext.dt` 传入实体节点，`ComputeTimeRange` 计入角色轨道。core_app 起初只把启动、归一化定位、手动定位标志与停止计入 `CoreAppMovieStats.character_starts/character_seeks/character_stops` 及最后一项动画信息；第四十步已通过宿主钩子接管实际 locomotion 姿势（见第 40 节），未装宿主钩子的独立 `core_app_movie` 仍保持只统计、键长度保持 XML 值的行为。

测试：`test_movie_track` 6/6（角色/声音键时长与轨道范围，先因接口不存在编译失败）；`test_movie_entity_node` 20/20（先编译失败：启动门控、精确键时间重启、倒退、时长写回、归一化定位、手动定位阈值、循环取模、三层与第四层不执行、参考计数、正常停止与 Reset 恢复根运动、面部序列准备与复位）；`test_movie_xml` 22/22（先有两项失败：全部键属性与缺省、轨道时间范围、错误类型、相机节点、旧参数 11）；`test_movie_sequence` 9/9（上下文 dt 传递）；`test_core_app_movie` 28/28（先因统计字段不存在编译失败：一次启动、三次定位、结束时一次停止）。变异共 37 项，35 项判红、2 项等价：在已经 `!resetting` 的块内再给空轨道判断加 `!resetting`；把循环时长的“下一键或范围末”改成只用范围末（唯一调用方只查询末键）。首轮存活的精确键时间、起始偏移、速度门控、正常停止根运动和相机类型检查补测试后均判红；零长度循环的期望按参考修正为“启动、无定位、同帧停止”。movie 标签 16 项、命名契约与 `test_core_app_runtime` 共 3 项通过，ASan+UBSan 下五个相关测试全部通过。

## 38. 第三十七步：脚本变量节点接入 core_app Lua（2026-12-15 交付）

第二十八步的 ScriptVar 节点此前只有库内钩子，core_app 没有宿主写入接口。本轮在 `break_lua` 增加 `break_lua_runtime_set_module_number` 与 `break_lua_runtime_set_module_table_number`：分别原始写活动模块环境的全局和已有表字段；缺失表或非 table 返回 `INVALID`，不创建表、不走白名单 metatable 回落；未知模块 `STALE`、非 owner `REJECTED`、Lua 分配失败 `OOM`，所有 Lua 访问在共享受保护 dispatch 中执行。

`core_app_movie_set_script_hooks` 把钩子应用到库内全部 ScriptVar 节点。core_app 将其接到当前关卡的 `director` 模块，回调在每次写入时读取 `app->level->lua`，避免持有旧关卡的运行时。参考的脚本系统有全局命名空间，而 Break 的模块环境彼此私有，因此对应目标是 `director` 的私有环境及其中的表（包括持久 `state`）。全局写入结果和表写入是否成功逐笔输出 `event=movie_script tick name key value set`；缺失表按参考不设置任何值。

测试：`test_break_lua_module` 26/26（先因两个 API 不存在编译失败；真实 Lua 函数回读全局与表字段、缺失/非 table、非法名字、未知模块、非 owner、OOM 后原值不变、栈平衡）；`test_core_app_movie` 29/29（先因接线函数不存在编译失败；全局、首点拆表且余下点保留在键中、相同值不重复写）；`test_core_app_runtime` 119/119（先因没有 trace 得到 0 笔写入而失败；真实 `director` 的全局 `movie_speed=1.5` 与 `state.movie_time=2.5` 成功，`missing.value` 失败且总笔数恰为 3）。变异 14 项全部判红；其中表检查的首个变异锚点误中同文件较早的同形判断，收窄到本函数后也判红。`break_lua` 标签 10 项、movie 标签 16 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下三个新增/修改测试全部通过。

## 39. 第三十八步：相机 Shake 的非轨道参数（2026-12-15 交付）

参考 `CAnimCameraNode::SetParamValue/GetParamValue`（`AnimCameraNode.cpp:298-427`）：Vec3 重载读写 `APARAM_SHAKEAMPA/B`（23/24）的振幅和 `APARAM_SHAKEFREQA/B`（25/26）的频率；频率写入把对应 `resetPhase` 设为 true，振幅写入不重置。Vec4 重载读写 `APARAM_SHAKEMULT`（27）的振幅/频率倍率、`APARAM_SHAKENOISE`（28）的噪声振幅/频率倍率，均不重置相位；`APARAM_SHAKEWORKING`（29）只写两个时间偏移并把两路 `resetPhase` 都设为 true，读取时 z/w 固定为 0。参考 setter 修改这些值后仍返回实体节点的 `SetParamValue` 结果，因此这些参数均返回 false；getter 对支持的参数返回 true。Break 对任一分量为 NaN 或无穷的值整次忽略（不写入、不重置相位），避免它进入 Shake 帧写到实体旋转。它们不是 XML 中的独立轨道。

Break：`MovieCameraParam` 固定上述参数值，新增 `movie_camera_node_{set,get}_param_vec{3,4}`；状态直接写入既有 `MovieCameraShake`，后续 Shake 帧按既有相位逻辑使用，不增加 core_app 调用方。

测试：`test_movie_camera_node` 13/13（先因类型、参数和函数不存在编译失败）：默认读取、四种 Vec3、三种 Vec4、setter false/getter true、频率与工作参数重置、其余不重置、working 的 z/w 为 0、未知参数与 NULL。变异 14 项全部判红；首轮两个存活分别是 A/B 被设为同值导致读错路不可见，以及缺少 NULL getter 用例，补不同值和 NULL 后均判红。movie 标签 16 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下该测试 13/13。

## 40. 第三十九步：core_app 执行 Track View 角色动画（2026-12-15 交付）

第三十六步已完成轨道行为，但 core_app 当时只统计请求。本轮新增 `core_app_movie_set_character_hooks`，在统计之外把启动、动画集时长、归一化定位、根运动查询与停止转发给宿主。core_app 的 `walk` / `run` 都映射到现有 `level.banm`，时长用于 Activate 和启动写回；未知动画不接管。共享剪辑是当前资源限制，不是完整的分名动画集。

首次有效启动保存普通 locomotion 两层时间并停用各层；键的混合时间建立 crossfade，轨道层速度为 0、权重为 1，循环取键值。seek 按参考同时写 `layer..layer+2` 的绝对时间。独占期间跳过 `anim_loco1d_apply`，但混合求值仍推进 dt，使 crossfade 完成而剪辑不被额外推进。最后停止后清除 crossfade，恢复普通两层时间与速度 1。`event=loco` 追加 `fade` 显示混合状态。这里交付的是实际 CPU 局部 TRS 接管，不是 GPU 蒙皮验收。

测试：`test_core_app_runtime` 121/121（先因没有 `fade` 字段而 RED，随后因停止时漏恢复速度而找到并修复真实缺陷）：普通先运行一帧，电影依次输出 0、dt、2dt 姿势，crossfade 完成后停止并恢复普通续播；播放期间半轴输入制造普通混合权重，停止前释放以严格检查恢复；未知动画不接管。`test_core_app_movie` 29/29 保持无宿主钩子时的只统计路径。变异 13 项全部判红，其中“独占期间仍执行普通 locomotion”在怠速下首轮不可见，补半轴场景后判红。完整 core_app 标签无失败（3 个既有 nm 用例跳过），ASan+UBSan 下 runtime 与 movie 同数通过。

## 41. 第四十步：实体动画的物理速度写回（2026-12-15 交付）

参考 `CAnimEntityNode::Animate` 末尾（`EntityNode.cpp:484-507`）：非复位、非单帧时，实体有物理体且未隐藏，并且 `time - m_time < 0.1f`，就执行 `pe_action_set_velocity`。线速度为 `(pos - m_pos) / dt`，角速度为 `(rotate * !m_rotate).v * (2 / dt)`；`dt <= 1E-5` 时倒数取 0，因此零时间差和倒退都写零速度。调用不依赖本帧变换是否变化。

Break：`MovieEntityNodeHooks` 新增可选 `set_velocity` 与 `is_hidden`；没有 `set_velocity` 表示没有物理实体，没有 `is_hidden` 时使用节点可见性。速度在轨道求值之后、更新节点时间与旧变换之前计算，四元数乘法保留参考的分量顺序。core_app 的 User/Chaser 是角色控制器而不是这里的刚体物理实体，且电影放置 User 会清空控制器速度，本轮不把该钩子伪装成刚体写回，因此 core_app 行为不变。

测试：`test_movie_entity_node` 21/21（先因两个钩子字段不存在编译失败）：1 秒不调用、0.05 秒的线速度和四元数角速度精确值、隐藏/单帧/复位跳过、0.1 秒严格边界、倒退和零时间差写零、无 `is_hidden` 时使用节点可见性。变异 7 项全部判红；严格边界首轮因 `1.20f - 1.10f > 0.1f` 没有覆盖端点，改用 `0.0f -> 0.1f` 后判红。movie 标签 16 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下实体节点与 core_app movie 测试全部通过。

## 42. 第四十一步：StillUpdate 的 LookAt 重算（2026-12-15 交付）

参考 `CAnimEntityNode::StillUpdate`（`EntityNode.cpp:201`）只按 `m_time` 再执行一次 `AnimateLookAt`，不推进时间、不执行其他轨道；`CAnimSequence::StillUpdate` 转发给所有节点，`CMovieSystem::StillUpdate` 在非编辑器直接返回，否则遍历正在播放的序列（暂停不妨碍，停止后离开列表）。另行核对目标/源实体对齐：`IAnimNode::SetTarget` 在参考中为空实现，`m_target` 只在构造时置 NULL，因此没有可移植的对齐行为。

Break：新增 `movie_entity_node_still_update`、`movie_sequence_still_update` 和 `movie_playback_still_update(playback, editor)`；实体与相机节点只重算 LookAt，序列只转发这两类节点，playback 使用新增的可选 `MoviePlaybackHooks.still_update`。core_app 不是编辑器宿主，不接该钩子，现有运行行为不变。

测试：`test_movie_entity_node` 22/22（目标在首次查找失败后出现，StillUpdate 找到它；时间与事件不变；空轨道不调用）；`test_movie_sequence` 10/10（实体和相机都重算且时间不变）；`test_movie_playback` 11/11（非编辑器不调用、按播放顺序、暂停仍调用、停止后不再调用）。均先因函数/钩子不存在编译失败为 RED。变异 5 项全部判红；相机分支的首个锚点误中同文件较早分支，改用 StillUpdate 独有调用后判红。movie 标签 16 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下三个测试同数通过。

## 43. 第四十二步：Play/StopSequence 的 procedural 动画开关（2026-12-15 交付）

参考 `CMovieSystem::PlaySequence`（`Movie.cpp:339`）在序列存在且未播放时先读 `ca_eyes_procedural` 到 `m_nProceduralAnimation` 并写 0，再检查 `mov_NoCutscenes`，所以被过滤的 CUT_SCENE / NO_HUD 序列也会留下 0；重复播放不重复写。`InternalStopSequence` 在停止流程后写 1（不是保存的原值），即使序列本来不在播放；NO_ABORT 的提前拒绝不经过恢复。保存的 `m_nProceduralAnimation` 在参考中也没有再使用。

Break：`MoviePlaybackHooks` 新增可选 `procedural_get/set`，`MoviePlayback.procedural_animation` 保存读取值；Play 在有效输入和重复检查后写 0，再做过场过滤，InternalStop 无论是否找到都写 1，NO_ABORT 仍提前返回。core_app 在 `core_app_movie_set_cvar_hooks` 保存宿主 CVar 接口并接到 playback，未提供注册表时不写。

测试：`test_movie_playback` 12/12（先因钩子与状态字段不存在编译失败）：普通播放写 0、重复不写、停止写 1、过滤拒绝也写 0、未知停止写 1、NO_ABORT 不恢复。`test_core_app_runtime` 121/121：真实注册表初值 7 在自动播放时写 0、自动停止写 1，两个 `movie_cvar` trace 各一次。变异 9 项全部判红（不读/不写、允许重复写、只在找到停止对象时恢复、允许 NO_ABORT 中止、core_app 不接读写）。完整 core_app 标签无失败（3 个既有 nm 用例跳过），movie 标签 16 项通过，ASan+UBSan 下 playback、runtime 与 core_app movie 同数通过。

## 44. 第四十三步：导演节点的 Music 轨道（2026-12-15 交付）

参考 `CAnimSceneNode::Animate` 与 `ApplyMusicKey`（`SceneNode.cpp:311-321,676`）：活动音乐键变为有效键时执行（单帧只接受时间恰好相等的键，但无论是否执行都更新 `m_lastMusicKey`）。`eMusicKeyType_SetMood`（0）先 `EnableEventProcessing(false)` 再 `SetMood`，并记下 `m_bMusicMoodSet`；`eMusicKeyType_VolumeRamp`（1）在 Animate 中不做任何事。Reset 只在设置过 mood 后 `EnableEventProcessing(true)` 并清除标志，同时把最后音乐键设回 -1。`CMusicTrack::SerializeKey` 读 `type`（缺省 0）、`mood`、`volramp_time`（缺省 0）；只有 VolumeRamp 的 `volramp_time` 作为 `GetKeyInfo` 时长参与 LOOP/CYCLE。

Break：新增 `MOVIE_KEY_MUSIC` 与 `MovieSceneNode.music/has_music/last_music_key/music_mood_set`，钩子 `music_enable_events` 和 `music_set_mood`；XML 为导演节点 `ParamId 18 Type 14`，`ComputeTimeRange` 计入键。core_app 没有音乐系统，只在 `CoreAppMovieStats` 保留 `music_event_processing`（初始 true）和 `last_music_mood`，不宣称有声音输出。

测试：`test_movie_scene_node` 9/9（先因字段不存在编译失败）：SetMood、相同键不重复、VolumeRamp 无动作、Reset 恢复且未设置 mood 时不恢复、单帧不匹配也更新最后键、循环时长。`test_movie_xml` 23/23（属性、缺省、时间范围、错误类型）；`test_core_app_movie` 30/30（状态关闭/mood/停止恢复）。core_app 用例还抓到场景钩子误把 `NodeContext*` 当 `CoreAppMovie*` 的接线错误，已修正。变异 14 项全部判红。movie 标签 16 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下三个测试同数通过。

## 45. 第四十四步：导演节点的 TimeWarp 轨道（2026-12-15 交付）

参考 `CAnimSceneNode::Animate` 的 `APARAM_TIMEWARP`（36，Bezier 浮点轨道 Type 4）：每帧读取轨道值，小于 0 时钳为 0，再 `ITimer::SetTimeScale`。轨道没有键时也读取默认值，因此会写 0。Reset 在该参数轨道存在时恢复时间缩放 1。

Break：`MovieSceneNode` 新增 `time_warp/has_time_warp` 和 `set_time_scale` 钩子；XML 接受 `ParamId 36 Type 4`，`ComputeTimeRange` 计入键。core_app 的固定步长时钟没有可变速率入口，因此只在 `CoreAppMovieStats.time_scale` 保存请求值（初始与 Reset 为 1），不改变固定 dt。

测试：`test_movie_scene_node` 10/10（先因字段不存在编译失败，随后补上该目标的 `movie_spline.c` 链接）：空轨道写 0、插值键、负值钳 0、Reset 恢复 1。`test_movie_xml` 24/24（加载、时间范围、错误类型）；`test_core_app_movie` 31/31（初始 1、负值到 0、停止恢复 1）。变异 7 项全部判红（不钳负值、只在有键时写、不复位、XML 类型、时间范围、core_app 不接钩子、初始值错误）。movie 标签 16 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下三个测试同数通过。

## 46. 第四十五步：导演节点的 Capture 轨道（2026-12-15 交付）

参考 `CAnimSceneNode` 的 Capture 分支与 `CCaptureTrack::SerializeKey`：新活动键先结束尚未结束的捕获，再 `StartCapture(key)`；`once == false` 时记为仍在捕获，`once == true` 不留下未结束捕获。`key.time + duration < time`（严格小于，端点不结束）时 `EndCapture`。单帧和编辑器非游玩模式不启动；Reset 结束未完成的捕获并清最后键。XML 参数为 `APARAM_CAPTURE` 34、`ATRACK_CAPTURE` 22，键读 `duration timeStep format folder once`，格式 jpg/bmp/hdr，其他值回退 tga；`timeStep` 缺省 0.033。`folder` 属性即使缺失也会覆盖构造时从 `capture_folder` 读取的默认目录，因此缺失时为空。非 once 的 `duration` 是 LOOP/CYCLE 的键时长，once 为 0。

Break：新增 `MOVIE_KEY_CAPTURE`、`MovieCaptureFormat` 和导演节点的 `capture/has_capture/last_capture_key/capture_ended`，宿主钩子 `capture_start/end`。`MovieAnimContext` 增加 `editor/editor_play_mode`（名称遵循仓库命名契约），序列转发给导演节点。core_app 不编码视频，只统计 `capture_starts/capture_ends` 并保留格式与目录。

测试：`test_movie_scene_node` 11/11（先因字段不存在编译失败）：开始、端点不结束、超过结束、once、再次开始先结束、Reset、单帧与编辑器非游玩模式；`test_movie_xml` 25/25（四种格式与回退、目录覆盖、timeStep、once、时间范围与 LOOP）；`test_movie_sequence` 11/11（编辑器标志转发）；`test_core_app_movie` 32/32（一次开始一次结束，停止不重复结束）。变异 18 项全部判红。movie 标签 16 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下四个测试同数通过。

## 47. 第四十六步：导演节点的 Sound 轨道（2026-12-15 交付）

参考 `CAnimSceneNode::ApplySoundKey`（`SceneNode.cpp:538`）：最多 `SCENE_SOUNDTRACKS` 3 条。活动键为 -1 时停止并清空；文件名变化或当前无声音时先停止旧声音，非空文件名才创建。始终使用 2D / STEREO / 16BITS / MOVIE / UNSCALABLE，时长是 `length_ms / 1000`（不像实体声音加 10ms），并写回键。voice 文件经 `MakeDialogKey` 改写键名。只有新创建且非 FLAG_SOUND_EVENT 的声音才设置优先级 230、音量与声像；偏移小于长度时重定位样本位置，长度非零且偏移大于长度时不启动（等于长度仍允许）。只有新声音才请求播放，CUT_SCENE 在播放前请求 `PlaySubtitles`。Reset 停止全部声音并清状态。

Break：新增 `MovieSceneSoundHooks`、`MovieSceneSound` 和三条 `sounds`；`movie_scene_node_add_sound_track` 管理容量，XML 导演节点接受 `ParamId 7 Type 11`。`MovieAnimContext` 的 CUT_SCENE 标志经序列传入。core_app 复用现有声音开始/停止统计，并新增 `subtitle_sounds`；没有真实音频播放证据。

测试：`test_movie_scene_node` 12/12（先因字段不存在编译失败）：创建/配置/定位/播放/字幕、时长写回、同键不重复、大于和等于长度端点、换文件、空键与离开键停止、voice 键名、event 不配置、非 CUT_SCENE 无字幕、Reset 和容量。`test_movie_xml` 26/26（两条轨道与错误类型）；`test_core_app_movie` 33/33（开始一次、字幕一次、停止一次）。变异 15 项全部判红。movie 标签 16 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下相关测试同数通过。

## 48. 第四十七步：零 dt 的同帧更新去重（2026-12-15 交付）

参考 `CMovieSystem::Update`（`Movie.cpp:676`）：暂停直接返回；`dt == 0` 且当前帧开始时间等于 `m_lastUpdateTime`，并且不在编辑器时，在任何序列求值之前返回。新帧时间的第一次零 dt 仍执行，编辑器不去重。保存的帧时间在每次实际更新前写入。

Break：新增 `movie_playback_update_at(playback, dt, frame_start_time, editor)` 和 `last_update_time/has_last_update_time`。原 `movie_playback_update` 用 NaN 作为不可能相等的帧时间，保留原有每次调用都求值的兼容行为。core_app 以现有 `movie->clock` 在递增前作为帧开始时间并传 `editor=false`；`CoreAppMovieStats.frames` 仍统计宿主调用次数，不是实际求值次数。

测试：`test_movie_playback` 13/13（先因接口不存在编译失败）：首次零 dt 执行、同帧第二次跳过、新时间执行、编辑器重复执行、非零 dt 按序列原时间采样。`test_core_app_movie` 34/34：第一次零 dt 的角色定位增加一次，同帧第二次不增加，下一次非零 dt 再增加。变异 5 项全部判红（不检查 dt、不比较时间、编辑器也跳过、不记录时间、core_app 错用递增后的时间）。movie 标签 16 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下两个测试同数通过。

## 49. 第四十八步：PauseCutScenes / ResumeCutScenes（2026-12-15 交付）

参考 `CMovieSystem::PauseCutScenes`：设置 `m_bCutscenesPausedInEditor` 并对每个播放中的 CUT_SCENE 调 `EndCutScene(GetCutSceneFlags(true))`。`ResumeCutScenes` 在 `mov_NoCutscenes != 0` 时直接返回（标志保持），否则清标志并对每个播放中的 CUT_SCENE 调 `BeginCutScene(..., true)`。Play/StopSequence 在编辑器且暂停时不调用 Begin/End，非编辑器不受该标志抑制；End 在 STOP 监听事件之前。

Break：新增 `MoviePlaybackHooks.cutscene_begin/end`、`movie_playback_set_editor` 和 `movie_playback_pause/resume_cutscenes`。Play 的 `tracked` 参数同时作为 Begin 的 `resetFx`（本模块 Play API 中原有的映射），Resume 固定传 true。`movie_playback_update_at` 同步编辑器状态。core_app 非编辑器且未注册这些视图钩子，现有行为不变。

测试：`test_movie_playback` 14/14（先因钩子与接口不存在编译失败）：普通播放 Begin(reset=false)、Pause 的 End、暂停中 Play 不 Begin、暂停中 Stop 不 End、Resume 的 Begin(reset=true)、恢复后 Stop 先 End 再 STOP、no_cutscenes 阻止恢复且标志保持。变异 7 项全部判红（不保存编辑器状态、Play/Stop 不抑制、Pause 不 End、Resume 不过滤、resetFx 错、Stop 不 End）。movie 标签 16 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下该测试 14/14。

## 50. 第四十九步：编辑器中的子序列预览（2026-12-15 交付）

参考 `CAnimSceneNode::Animate` 的 Sequence 尾部（`SceneNode.cpp:336-365`）：编辑器模式下，活动 Sequence 键名字非空且子序列存在时，除了正常 ApplySequenceKey，还直接调用子序列 `Animate`。子上下文时间为 `parent_time - key.time + (override ? key.startTime : sequence.range.start)`，超过结束（覆盖时为 key.endTime，否则序列 range.end）时钳到结束；dt、fps 和 single_frame 继承父上下文，非编辑器不走这条路径。

Break：`MovieSceneNodeHooks` 新增 `sequence_range` 与 `animate_sequence`，节点保存 dt/fps，序列从 `MovieAnimContext` 一起转发。core_app 实现真实子序列求值与 actor 报告，非编辑器行为不变。

测试：`test_movie_scene_node` 13/13（先因类型和字段不存在编译失败）：普通范围偏移、结束钳制、single_frame、覆盖起止、非编辑器不预览。`test_movie_sequence` 12/12（上下文时间、dt、fps 传递）。`test_core_app_movie` 34/34 保持现有路径。变异 5 项全部判红（非编辑器也预览、忽略范围起点、不钳结束、丢 single_frame、清 dt/fps）。movie 标签 16 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下三个测试同数通过。

## 51. 第五十步：旧版 TCBAngleAxisSpline 与 CreateSquadRev（2026-12-15 交付）

参考 `TCBAngleAxisSpline`（`TCBSpline.h:474`）：每个输入键是相对角轴，先按时间排序，再把 `SetRotationAA(angle, axis)` 归一化后乘到上一键的绝对四元数上。切线沿用 TCBQuatSpline 的系数和时间比例，但当前键角度超过 2π 时上一项改为 `axis * π/2`，不再用上一绝对四元数的 `LnDif`。插值用目标键的角度和轴调用 `Quat::CreateSquadRev` 并归一化。

`CreateSquadRev`：半角小于 π 时退化为普通 squad；超过时先按 π 计算圈数，`s = t * angle / π`。首段用 `p * axis` 构成 squad；中间在大圆上 slerp；末段用 `-q * axis` 构成 squad。`nrevs + omega/π` 是总量，单独删除圈数循环是等价改写。

Break：新增 `movie_quat_squad_rev` 和 `MovieAngleAxisTrack`（键含相对 angle/axis、绝对 value 与 ds/dd），支持默认单位旋转、TCB 控制项、时间合并、有限值校验、LOOP/CYCLE 和范围。没有把这组旧格式角轴键接入当前 XML（旧格式仍明确拒绝）。

测试：`test_movie_angle_axis` 4/4（先因类型和函数不存在编译失败）：普通 squad、超过 2π 的首/中/末三段、非相同切线、相对键累积、超过 2π 的特殊切线、有限值和真正 LOOP 中点。闭合 LOOP 还验证了浮点微小负点积会翻转末端四元数，不能用理想零值近似。变异 10 项中 9 项判红，圈数循环删除为上述等价项；首轮首段切线相同造成的巧合和函数锚点误中，分别通过非相同切线与收窄锚点解决。movie 标签 17 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下该测试 4/4。

## 52. 第五十一步：SAnimContext.trackMask（2026-12-15 交付）

参考各节点的 `Animate` 按 `1 << track->GetType()` 过滤轨道，`trackMask == 0` 表示全部。类型不是 ParamId：位置/缩放 5、旋转 6、可见 7、事件 8、选择 9、角色动画 10、声音 11、表情 12、控制台 13、音乐 14、面部序列 15、LookAt 16、轨道事件 17、Sequence 18、Shake 19、景深 20、Goto 21、Capture 22、Noise 23、普通浮点 4。

Break：`MovieAnimContext` 新增 `track_mask`，`movie_track_type_allowed` 统一判断，序列把它转发到实体、相机、导演、CVar、脚本变量、事件和材质节点。实体物理速度写回不受 mask 影响。相机 FOV/景深在轨道被过滤时保留上一帧值，但 Shake 完全不求值；材质按浮点 4/颜色 5 分开；StillUpdate 不走 Animate 的 mask。playback 主更新路径的 context 现在整结构清零，避免 mask/editor 读到栈上随机值。

测试：实体 23/23（位置、事件、可见与物理速度）、导演 14/14（相机、控制台、音乐）、相机 14/14（FOV 与 Shake）、材质 4/4（浮点与颜色）、CVar 4/4、脚本变量 3/3、事件 3/3、序列 13/13（mask 转发），均先因字段不存在编译失败。变异 13 项全部判红；位置和控制台的首轮存活分别是相同采样值和键已发射导致不可见，补不同时间、不变位置和第二键后判红。movie 标签 17 项、命名契约与 core_app 运行时回归通过，ASan+UBSan 下这些测试同数通过。

## 53. 第五十二步：Camera:ViewShake 注册到 break_flow 并接入 core_app（2026-12-15 交付）

第 22 节的非 Ex 节点逻辑现在由 `BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE` 调用：`a/b/c` 为角度 xyz（度），`d/e/f` 为位移 xyz，`g/h/i` 为时长、频率与随机度，执行输出照原节点触发。ViewShakeEx 的注册见第 54 节。

- 宿主：`BreakFlowRuntimeConfig` 可借用 `MovieViewSystem` 并提供 `MovieViewShakeNodeHost`；`break_flow_runtime_set_view_shake_host` 另接收本地 `Entity`，每个节点按 index 与 generation 判定 `InputEntityIsLocalPlayer`。core_app 每 tick 在 flow 执行前同步 User、客户端角色、载具占用、跟随视图和当前活动视图。
- 失败原子与生命周期：包含 ViewShake 的图在 tick 起点保存视图系统快照，后续输出入队失败或实体动作提交失败时恢复完整视图状态；预算超时的已完成前缀仍提交。`reset` 会重算节点存在标志。所有关卡销毁入口调用 `core_app_movie_reset_shaking`，checkpoint load 与普通关卡替换都不会继承旧震屏。
- 序列化：`BREAKFG` v2 节点记录为 104 字节，新增六个浮点字段，v1 的 80 字节节点继续可读且新增字段为零。正式 `engine/assets/core_app/level.fg` 已用 baker 更新到 v2；跨架构 golden 为 408 字节、FNV-1a `d14246f1196a56fb`。

测试均先 RED：节点执行与 v1/v2 用例；真实 core_app 的 AreaEnter→ViewShake 最初与无 shake 对照的 90 帧轨迹完全相同而失败；save/load 对照在清理前失败；本地实体、两类硬失败和 reset 后新增节点用例分别失败。最终 `test_break_flow_runtime` 18/18、`test_break_flow_serial` 8/8、`test_core_app_runtime` 123/123、`test_core_app_assets` 24/24。真实场景检查每 tick 恰好一条视图记录、触发前轨迹一致、触发后变化且后段衰减，加载后 61..89 tick 与无 shake 对照一致。角度、randomness、宿主视图、本地实体、回滚与加载清理变异均判红。全量构建、普通与 ASan+UBSan focused 回归通过；真实 GPU 画面与 Windows/macOS 实体机不在本次验证范围。

## 54. 第五十三步：Camera:ViewShakeEx 注册到 break_flow 并接入 core_app（2026-12-15 交付）

第 22 节的 Ex 节点逻辑由 `BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX` 调用，端口与字段布局见 `docs/design/flow_graph.md` 第 12 节。Trigger、Frequency（只改频率）与 Stop（`StopShake(24)`）三种激活按事件的目标端口区分，与参考 `ProcessEvent` 中 `IsPortActive` 的判断一致；preset 1–4 与越界预设沿用第 22 节。本地实体判定、视图快照回滚与关卡销毁清理沿用第 53 节。`BREAKFG` 升到 v3（132 字节节点），v1/v2 继续可读，正式 `level.fg` 已重新生成。

core_app 真实场景：AreaEnter→Trigger→delay 5→Frequency(18)→delay 5→Stop，并以“无 Frequency”图对照。断言触发前与无 shake 一致、Frequency 前与对照一致、Frequency 到 Stop 之间与对照不同、峰值大于 1、Stop 后残余小于峰值的四分之一。调试中发现 Ex 节点 RangeMax 默认 0 时衰减系数为 0，用例因此显式设 RangeMax=30，这是参考同样的距离衰减语义，不是生产缺陷。

测试：`test_break_flow_runtime` 22/22、`test_break_flow_serial` 9/9、`test_core_app_runtime` 124/124；flow 与 core_app 级变异均判红。真实 GPU 画面与 Windows/macOS 实体机不在本次验证范围。

## 55. 第五十四步：Environment/Shake.cpp 的视图更新逻辑（2026-12-15 交付）

`engine/src/movie/movie_environment_shake.{h,c}` 移植参考 `CShake::Update`。`MovieEnvironmentShake` 保存源实体的世界位置、Radius 与 Shake，初始化为参考脚本属性读取前的默认值 30 与 0.05；本切片不增加 core_app 的关卡实体类、Lua 属性读取或存档序列化；显式配置源接入见第 58 节。

更新时先算客户端位置到源位置的平方距离，只有严格小于 Radius² 才继续；在视图系统中按客户端实体 id 找它自己的视图，找不到则不动。参考读取了活动视图但没有使用，因此这里不额外要求客户端视图处于活动状态，也不会误用其他实体的活动视图。强度为 `(1 - dist2 / Radius²) * 0.5`，调用 `SetViewShake`：角度为零，位移 `(Shake * strength, 0, Shake * strength)`，时长 0.1、频率 0.0225、随机度 1.5、id 1；接口缺省 flip=true、update_only=false、ground_only=false。震屏倍率、同 id 复用与淡出继续由既有视图层负责。

`test_movie_view` 新增 3 项，共 34/34（先因新头文件不存在编译失败为 RED）：默认值与零距离的全部常量、同 id 重复更新、x 与 y/z 对角距离的平方衰减、边界与界外拒绝且不重置已有震屏、自定义 Radius/Shake、客户端无视图与活动视图属于其他实体。测试初版把运行时交替用的 `flip` 字段当成设置值，已改为检查参考参数对应的 `do_flip`。13 项变异（严格边界、强度系数、距离衰减、位移轴、时长、频率、随机度、id、实体查找、y/z 距离项、两个默认值）全部判红并恢复。

## 56. 第五十五步：CCamera 的 YPR 转换数学（2026-12-15 交付）

`engine/src/movie/movie_camera_math.{h,c}` 移植 `CCamera::CreateOrientationYPR`、矩阵与方向向量两个 `CreateAnglesYPR` 重载以及 `CreateViewdir`，为 `FlowCameraNodes.cpp` 的 Camera:Camera 与 Camera:CameraYPR 做准备；本切片尚未注册这些流图节点，也未接入 core_app 系统相机。

矩阵按参考 m00..m22 布局逐项实现，x/y/z 分别为 yaw/pitch/roll；视线方向为 `(-sin(yaw)cos(pitch), cos(yaw)cos(pitch), sin(pitch))`。两个反向转换都使用平面长度 `l` 与严格 `l > 0.0001`：退化时矩阵版本 yaw/roll 为 0，方向版本 yaw 为 0 但保留传入 roll。没有额外归一化、角度包绕或 epsilon 修正。

`test_movie_camera_math` 4/4：非交换 YPR 的九项独立数值、矩阵与方向往返、坐标轴约定、垂直方向、两个转换的阈值下/等于/上。矩阵测试初版漏置 m20 导致预期错误，按参考公式修正测试。13 项变异（矩阵项、符号、两个阈值、yaw/roll、视线分量）全部判红并恢复。

## 57. 第五十六步：Camera:Camera 与 Camera:CameraYPR 节点事件逻辑（2026-12-16 交付）

`engine/src/movie/movie_camera_flow_node.{h,c}` 移植 `CFlowNode_Camera` 与 `CFlowNode_CameraYPR` 的 Initialize、Activate 和 Update。宿主模型保存当前系统相机的位置、视线与 YPR、本地实体标志、regular-update 状态及 SetViewCamera 次数；应用新相机时用第 56 节的方向矩阵重算 GetViewdir 与 GetAngles。break_flow 注册、BREAKFG 字段和 core_app 系统相机接线仍未交付。

- 本地实体：两种节点的 Activate 与 Update 都要求 InputEntityIsLocalPlayer；非本地不应用相机也不输出。
- Camera：Initialize 按 active 端口（默认 true）设置 regular update。Activate 只读取激活的 pos/dir/roll，active 端口独立控制 regular update。方向平方长度严格大于 0 才先按参考 `Vec3::Normalize`（`1/sqrt(len2 + FLT_MIN)` 乘各分量）归一化，再生成 YPR 并设置位置和矩阵；零方向连本帧选择的位置/roll 也不写回，但 active 端口仍生效。Update 输出当前位置、方向和 roll。
- YPR：Initialize 永远启用 regular update。Activate 只替换激活的 yaw/pitch/roll，保留当前位置，即使没有激活端口也应用相机。Update 输出当前 yaw/pitch/roll。

`test_movie_camera_flow_node` 8/8（先因头文件不存在编译失败为 RED）：两种 Initialize、本地实体、部分端口回退、归一化、零方向原子性、active 独立端口、YPR 无端口激活、Update 输出。实现初版直接改宿主导致零方向误写位置，以及把矩阵 column1 错取负号，分别由新增断言和数值核对抓到；测试初版对 +x 输入的期望符号写反，已按参考 `CreateAnglesYPR` 修正。变异首轮 active 端口映射与“省略归一化”存活，补独立 active 用例及极小方向阈值用例后，15 项变异全部判红并恢复。

## 58. 第五十七步：core_app 显式 Environment Shake 源（2026-12-16 交付）

`CoreAppConfig` 新增 `environment_shake`、位置、Radius 与 Shake 字段，默认关闭。`--environment-shake X,Y,Z` 用参考默认值 30/0.05 创建一个源，三个分量必须齐全且有限；`--environment-shake-radius R` 与 `--environment-shake-amount A` 可覆盖两个属性，也会启用源，顺序无关且单独使用时位置为原点（target contract 对这三种真实 CLI 运行逐行比较，重置属性的变异判红）；这不是新增正式关卡实体，资产、Lua Properties 与 checkpoint 格式均不变。

开启时会创建 core_app 视图系统（即使没有 `--movie`，也用同样的空序列），每 tick 在 User/载具/过场定位完成、`event=user` 与 `app_publish_world` 之前调用第 55 节的更新。这里先按 follow view id 取视图，再把它的 `entity_id` 传给节点逻辑；初版误把 view id 当 entity id，真实轨迹测试以 0 差异判红，修正后 89 帧全部有差异。follow view 为活动视图时，同一 tick 的记录与 GPU 提交因此看到震屏；序列相机激活期间，参考同样只更新活动视图，震屏仍保存在非活动 follow view 上，不影响该帧的序列相机。

`test_core_app_runtime` 127/127：90 tick 真实场景中关闭与开启对照，开启后 89 个 view 帧的 x/z 均不同，首帧即生效，峰值约 0.03456；屏蔽 core_app 调用的变异判红后恢复。既有 ViewShake 用例全部传 false，默认路径不变。`test_core_app_target_contract` 覆盖帮助与取值表；真实 CLI 有效值运行 11 个 view 帧全部与对照不同，`0,nan,0` 以 2 拒绝；Radius 0 的真实 CLI 轨迹与无 Shake 对照逐值相同，Amount 0.1 的 11 帧均与默认不同，NaN 半径同样以 2 拒绝；不带 `--movie` 的运行与带空序列逐帧一致；占位序列不改变 `movie-play/stop` 的 `reason=no_movie` 拒绝，创建失败诊断也不再把空路径交给 `%s`。正式关卡实体类、Lua Properties 与 checkpoint 序列化仍未交付。真实 Vulkan（NVIDIA RTX A5000 Laptop GPU）640×480 截图已核对：默认 Shake 与对照有 849 个像素通道字节不同，Amount 1 时增至 13269，中央物体位置发生可见偏移；OpenGL 4.6（Mesa Intel UHD Graphics TGL GT1）同场景 Amount 1 对照另有 5207 个通道字节不同，中央物体同样偏移。两后端均证明该配置的 GPU 路径，不代表全部过场画面验收，也不要求跨后端逐像素相同。三次运行在截图提交前均报告同一条 swapchain acquire-signal 未等待的 validation 警告，普通对照也存在，本切片未修改该无关渲染问题。

每一步交付时在本文档追加实际的测试与变异结果。

## 59. 第五十八步：Camera 流图节点接入 core_app 系统相机（2026-12-16 交付）

第 56、57 节的数学和节点逻辑现由第 13–15 节（`docs/design/flow_graph.md`）的 VECTOR 激活、定期 Update 和系统相机适配完整调用。`movie_camera_math` 另移植 `GetQuatFromMat33` 的四个分支与四元数列向量，活动视图可无损往返位置、方向和 YPR。`test_movie_camera_math` 6/6、`test_core_app_movie` 39/39、`test_break_flow_runtime` 36/36、`test_core_app_runtime` 129/129。

核心语义：未激活端口保留当前相机值，而不是把端口默认值当成新值；只有成功 SetViewCamera 才启用持久系统相机覆盖。序列实体更新先于视图更新，流图读取更新前系统相机，覆盖在视图更新后重新应用。无 `--movie` 时按需创建空序列视图，scenario 的 `reason=no_movie` 拒绝保持不变。

真实 GPU：同一张 CameraYPR 图、同一 FOV，只有节点实体 generation 不同。Vulkan 本地/非本地截图有 33774 个通道字节不同，OpenGL 为 31357；非本地跟随正常，本地三角度激活改变画面取景。该结果只覆盖本场景，不扩展为全部 Camera 图或其他平台验收。

## 60. 系统相机覆盖保留视图震屏（2026-12-16）

`core_app_movie_camera` 在链接视图更新后应用系统相机覆盖时，不再直接丢弃 shake：位置为覆盖位置加已转换到世界空间的 `current_shake_shift`，旋转为 `normalize(覆盖方向 * current_shake_quat)`。`movie_camera_math` 新增与现有视图实现同式的四元数乘法和 `1e-8` 安全归一化。`core_app_movie_get_system_camera` 仍返回未加 shake 的宿主值，避免把震屏反馈成下一次流图输入；重复覆盖不会累积 shake。

`test_core_app_movie` 40/40：非交换方向下同时有位移和角度 shake，位置逐项及最终前向均按组合结果核对。删除位移、删除旋转组合、交换四元数乘法顺序三项变异均判红并恢复。


组合 GPU 验收：同一 Camera roll 激活图，Radius 0 与 Amount 1 只有震屏属性不同，其他视角、FOV 和激活状态一致。Vulkan 有 5874 个通道字节不同，OpenGL 有 24231 个不同，画面中的物体位置随 shake 偏移。只激活 yaw 或三角全激活时物体离开视野，不能作为像素证据，未计入。

## 61. 第五十九步：材质节点接入 core_app 命名材质（2026-12-16 交付）

`core_app_movie_set_material_hooks` 把已加载序列的材质节点接到 CoreApp：Ground、User、Chaser、DynamicWall、Vehicle、VisibleColor、HiddenColor 按 baker 顺序映射，子材质没有目标并拒绝。普通 `--movie` 和 Camera 惰性创建都注册。

- 直接状态：opacity 写 `base_color[3]`，diffuse 写 base color RGB 并同步对应 `WorldObject`，specular 写运行时 `specular_factor`，emission 写 `emissive_factor`，shininess 与 9 个自定义参数写独立运行时字段。
- 不虚构渲染语义：specular、shininess 和自定义参数只保留状态，不序列化进 BSCN，也不映射成不同的 PBR 模型。alpha 的独立 WorldObject 语义见第 63 节，emissive 见第 62 节。
- `event=movie_material` 记录名称、子索引、参数、自定义 index 和值。自定义参数按参考接口统一为 param=200，index 0–8。

`test_core_app_runtime` 130/130，覆盖 101–106 和 200–208 的全部九槽；不注册 hook 的变异判红。真实 Ground 红/蓝序列在 Vulkan 与 OpenGL 下各有 12480 个通道字节不同。User 的蒙皮路径与不在视野的 VisibleColor 不作为 WorldObject 证据。测试初版 XML 漏闭合 Track 和对 float 文本形式的错误预期已修正。

## 62. 材质 emissive 进入 WorldObject 渲染（2026-12-16）

`MeshMaterial` 新增 emissive：WorldObject 初始化时读取 `emissive_factor`，材质节点的 Emission 同时更新场景材质和 WorldObject。GL/Vulkan 着色器在雾计算前加入 emissive，Vulkan push offset 208，GL uniform location 12；没有对应 specular/shininess 的推断映射。普通材质 emissive 为零，既有画面不变。

`world_presentation_snapshot` 与 `world_presenter_submit` 都拒绝非有限 emissive，world fake 记录并核对实际上传的三个分量。测试：world presentation 5/5、presenter fake 5/5、mesh fake 4/4、core_app runtime 130/130。独立 emission-only Ground 红/蓝 XML 在 Vulkan 和 OpenGL 下各有 12480 个通道字节不同；删除着色器 emissive 项后同输入差异为 0。初版只加 resolve 而漏写着色器声明由 gpu_start 不可用定位并修正，临时生成的空材质 XML 不作为 RED 证据。

## 63. 材质 opacity 与透明提交顺序（2026-12-16）

`MeshMaterial` 新增 opacity 与 has_opacity，旧 fixture 回退为 1；WorldObject 从 base_color alpha 初始化，材质节点的 Opacity 同步更新。GL/Vulkan 输出 alpha 并启用混合（GL location 13、Vulkan offset 224），零 alpha fragment 直接 discard。

提交分三层：普通不透明物体按输入顺序，随后不透明植被，最后透明物体按相机距离平方由远及近排序；透明 pipeline 禁用深度写入，避免透明前景遮住后面的物体。普通/透明 pipeline 的 depth_write_disable 都有断言，排序用例同时覆盖植被、远透明和近透明。WorldObject 与快照保存中心位置，非有限 opacity 在 snapshot 和 submit 均被拒绝。

测试：world presentation 5/5、presenter fake 6/6、mesh fake 4/4、core_app runtime 130/130。Opacity 0 的 Ground 不再通过深度写入遮住后方角色，Opacity 0/1 在 Vulkan 和 OpenGL 下各有 18720 个通道字节不同。独立复审指出的透明深度、透明排序和植被顺序问题均已修复并复验。

## 64. 分名动画 clip 与 run.banm（2026-12-16）

正式资产新增 `run.banm`，与 `level.banm` 同步由 baker 生成且初始逐字节一致，因此普通 locomotion 的 golden 不变。core_app 启动时分别解码两个 clip，Character 轨道按 `anim="walk"` / `anim="run"` 选择索引，duration 和 seek 按各层 clip 计算，最终 blend 同时接收两 clip。只有非 movie locomotion 保留旧的共享 clip 索引重置；movie 激活期间 crossfade 完成后也不会被重置回 walk。

正式资产合同、checkout 属性、baker 诊断和 `.gitattributes` 均要求 13 项。新测试在临时资产中把 run.banm 的平移改为 +10，验证 Character run 在 crossfade 期间和之后都使用该数据，而不是共享 walk clip。独立复审发现的 fade 后重置问题已补断言并修复。`test_core_app_runtime` 131/131，assets 24/24。

## 补充（2026-12-16）：Shake 的 Lua Properties

`shake.lua` 是第 14 项正式资产，提供 `Properties.Radius=30`、`Properties.Shake=0.05` 和 `get_radius/get_shake`。`app_shake_properties` 先应用配置默认值，再在启用 Environment Shake 时读取 Lua 数值并覆盖，未启用时不调用脚本。每个 CoreLevel 保存读取结果，普通与惰性 movie 创建共用同一模块加载路径。

非有限值或绝对值超过 FLT_MAX 的 Lua 数值在 `stage=simulation` 拒绝，避免 f32 溢出进入视图。`test_core_app_runtime` 133/133：`Properties.Shake=0.2` 的真实轨迹峰值大于默认值，`1e39` 的拒绝阶段和变异均已验证。baker、正式资产、checkout 与命名合同均同步为 14 项。

## 65. Environment Shake 显式源进入 checkpoint（2026-12-16）

参考 `CShake::FullSerialize` 保存 Radius 和 Shake，不保存 MovieView 的随机相位或累计时间。core_app 尚无正式 Shake 关卡实体类，因此这里只持久化现有显式配置源，不宣称实体生命周期已经移植。源位置也一并保存，使显式配置的三个分量完整恢复；启用标志表示 Break 的可选源是否存在，不是虚构的 Cry 脚本属性。

`runtime_<g>.bin` 升到版本 6，正文 528 字节，文件 544 字节。相对正文的偏移为：504 源位置 xyz、516 Radius、520 Shake、524 enabled（只能为 0 或 1）。保存和加载分别经过 `app_capture_state`、`app_apply_state`；每 tick 是否更新由恢复后的 `level->environment_shake_enabled` 决定，不再被加载进程的启动配置重新启用。恢复的源已启用但没有 `--movie`、启动源或 Camera 视图时，首个关卡 tick 先复用现有空序列路径创建视图系统；未启用源不因此创建 MovieView。非有限源位置或属性、未知 enabled 值均拒绝。版本 5 的 504 字节正文、520 字节文件继续可读，新增字段清零，即旧存档没有可恢复的显式源。文件总长必须等于 16 字节头部加声明的正文长度；不足 16 字节先拒绝，不读取版本字段。

沿用第 53 节的加载清理，MovieView 随机相位、累计时间、播放时钟和既有震屏瞬态不随本切片序列化。本切片验证的是源属性与启用状态恢复，不把不同视图历史下的轨迹差异误报为属性错误，也不宣称完整过场续播已经交付。

测试采用先 RED 后 GREEN：真实 checkpoint 中逐项核对位置、`Radius=30`、`Shake=0.2`、enabled。保存源位置为 `(4,1,0)`，加载源位置为 `(0,1,0)`，加载脚本另取 `Radius=4`、`Shake=0.05`。用户保持静止，在首个模拟 tick 前加载，以不执行 load 的连续运行 89 帧为独立对照；删除属性恢复、覆盖保存位置或 Radius 的变异均判红。两个加载进程互相作对照的初版会漏掉统一写错 Radius 的变异，已因此改成连续轨迹对照。

v5 夹具按 writer 约束生成第二代 payload 和 manifest，固定只接受 v6 文件总长的实现判红，按声明长度读取后通过。非零参数但 disabled 的 v6 源在启用 Shake 的加载进程中仍与无 Shake 对照一致；忽略启用标志时该项判红。保存时启用源、没有 `--movie`，加载时也没有 `--movie` 且关闭启动源的用例先因没有 view 帧判红，补视图创建后与启用对照一致。8 字节 runtime 的有效 manifest 夹具在修复前触发 ASan `heap-buffer-overflow`（9 字节分配、读取版本越界），加头部检查后只写 `load_rejected stage=checkpoint`，不提交 load。

验证：普通及 ASan+UBSan 下 `test_core_app_runtime` 均为 138/138，ASan 启用 leak 检测。首轮全量 679 项只有 lifecycle roundtrip 失败：五个损坏夹具仍要求 v5；更新到 v6 后，普通及 ASan+UBSan 的该 lifecycle 测试均通过。修正后的完整 CTest 为 679 项 0 失败、4 项按配置跳过；最终独立复审无遗留 Critical/Important/Minor 项。未新增真实 GPU 截图，Windows/macOS 实体机不在本次运行范围；既有第 58 节的 GPU 证据不扩展为这些 checkpoint 分支的验收。正式 Shake 关卡实体类仍未交付。

## 66. 正式 Shake 场景实体（2026-12-16）

正式资产新增一个 `Shake` 类实例：BSCN node index 7、Entity id 8、sidecar `8 Shake`。节点 `has_mesh=false`，复用 mesh 0 与隐藏材质 6，位置 `(0,1,-32)`；没有第八个命名材质，也不增加可见 draw。`CORE_APP_WORLD_OBJECTS` 为 9，容纳八个场景对象和一个流式对象。baker 是 BSCN/sidecar/脚本的生成来源，正式资产仍为 14 项。

`shake.lua` 采用参考 `Shake` 表及默认 `Properties.Radius=30`、`Shake=0.05`，保留旧显式配置需要的 `get_radius/get_shake` 包装。正式实体路径通过 `break_lua_runtime_get_module_path_value` 直接读取 `Shake.Properties`，所以不含包装函数的参考脚本也能工作。属性表缺失或不是表时按 `CShake::Init` 失败处理；表存在但字段缺失或不是数值时保留 30/0.05，非有限或超出 f32 的数值拒绝。

显式 `CoreAppConfig.environment_shake` 继续优先于场景源，维持已有配置和测试行为。没有显式源时，id-8 节点位置与脚本属性成为源。正式源启用但没有 MovieView 时，只在客户端严格进入半径后才复用空序列创建视图并在同一 tick 更新，避免无 `--movie` 的默认运行额外套用视图生命周期。`movie_environment_shake_in_range` 与更新函数共享严格距离判定，原更新公式不变。

checkpoint 仍使用 v6，不保存额外的来源标记；选中的位置、Radius、Shake 和 enabled 已足够恢复，来源在场景/配置 staging 时重新确定。正式源保存后用默认脚本加载，Radius 35/Shake 0.2 的存档仍覆盖加载端 30/0.05 并按需创建视图。禁用源测试改为真实 v6 disabled payload（第二代 manifest），v5 脚本同时包含正式表和旧包装函数，避免把测试夹具差异误当成生产兼容问题。

验证：资产与类注册 24/24；movie_view 35/35，新增严格范围查询。runtime 普通及 ASan+UBSan 均 144/144，覆盖无 MovieView 基线、无包装函数的属性驱动、首 tick 按需视图、缺失字段默认值、缺失属性表拒绝、错误类登记拒绝、正式 checkpoint 和既有显式源优先级。id-8 必须通过现有 kernel actor slot 核对为 `Shake` 类，不能只凭节点索引接受。真实 CLI、lifecycle roundtrip、资产及命名合同通过。最终完整 CTest 为 679 项 0 失败、4 项按配置跳过。独立复审无遗留问题；对默认值测试参数位置的初审误报已核对源码并撤回。未新增真实 GPU 截图或 Windows/macOS 实机验收；多源、代理扩展体系和 MovieView 瞬态续播不在本切片。

## 67. CLI 显式震屏覆盖与大数归一化（2026-12-24）

`CoreAppConfig` 新增 Radius/Shake 两个显式覆盖标志；只有对应 CLI 选项实际出现时才置位，包括显式 `0`。`app_shake_properties` 只用 Lua 填充未显式覆盖的属性，不再把 `--environment-shake-radius 0` 或 `--environment-shake-amount 0` 改回脚本的 30/0.05。未置标志的 programmatic 配置仍沿用脚本属性。target contract 增加脚本默认轨迹对照，以及 Radius 15、Shake 0.2、两个显式零值的真实运行。

Camera 方向与安全四元数归一化保留普通单精度公式，只在有限分量的平方和溢出时改用 double 计算长度。`(1e30,0,0)` 方向归一化为 `+X`，`{FLT_MAX,0,0,0}` 四元数归一化为有限单位四元数，不再落入零向量或错误 `+Y`。Camera 激活先计算候选宿主，非有限结果不做部分提交。直接测试为 flow node **11/11**、camera math **8/8**。

## 68. 极小 Camera 方向与震屏轨迹合同（2026-12-25）

Camera 激活现在区分精确零方向和“分量非零但单精度平方和下溢为零”的方向。后者复用 double 长度回退，`1e-30` 的 X 方向能归一化并更新 YPR；精确零方向仍保留旧相机、只应用其他激活端口。普通有限方向继续走原单精度路径。直接 flow node **12/12**、Flow Runtime **52/52**，同时覆盖真实 `post_vector` 事件路径。

震屏 target contract 对默认、参数前后顺序、独立 Radius、Amount 和两个显式零值共七条轨迹统一要求 **11 条 `event=view`**，再进行逐项比较。某个运行缺失全部视图记录时不再因空列表“不相等”或“同时为空”而假通过；原生产覆盖标志和轨迹比较不变。
