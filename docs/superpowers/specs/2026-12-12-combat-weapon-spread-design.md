# 武器散布（Cry `CSingle` spread）设计

日期：2026-12-12

状态：kernel（`e928161d`）与 Session（`a1099090`）已实现并本地验证；评审、fresh 门禁与推送见 `docs/Implementation_Status.md`。实现与验证记录在 `docs/design/cryengine_parity.md` 的 `CRY-ACTION-WEAPON-SPREAD-001`。不是长期 CryENGINE parity 完成声明。

## 1. 参考源码

参考根 `/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code`，cp1252，用 `iconv -f cp1252 -t utf-8` 读取。

- `Game/GameDll/Single.cpp:2115-2126`（`ApplySpread`）：`angles = Ang3::GetAnglesXYZ(Matrix33::CreateRotationVDir(dir))`；`angles.x += (Random()-0.5)*DEG2RAD(spread)`，`angles.z += (Random()-0.5)*DEG2RAD(spread)`；返回 `CreateRotationXYZ(angles).GetColumn(1).normalized()`。`Random()` 是 `Random()` 底层的引擎随机函数，闭区间 [0,1]（`CryEngine/CryCommon/Cry_Math.h:918-926`）。
- `CryEngine/CryCommon/Cry_Matrix.h:405-415,487-506`（`SetRotationXYZ`、`SetRotationVDir`）与 `CryEngine/CryCommon/Cry_Vector3.h:1502-1516`（`Ang3(Matrix33)`）：上述旋转的精确公式，其中 `SetRotationVDir` 把 `l`、`xl`、`yl` 存为 f64（平方和按 f32 计算）。
- `Game/GameDll/Single.cpp:2461-2506`（`GetSpread`）：`(speedSpread + rotationSpread + m_spread) * stanceScale`，`speedSpread = |v| * speed_m`；AI 持有者直接返回 `m_spread`。
- `Game/GameDll/Single.cpp:2606-2646`（`UpdateRecoil` 散布部分）：`attack > 0` 时 `m_spread += (fired ? attack : 0) - frameTime*(max-min)/m_recoilparams.decay`，再 `CLAMP(m_spread, min, max)`（`CryCommon/TArray.h:8` 的宏，`min > max` 时结果为 `max`）；否则 `m_spread = min`。注意减量用的是 **recoil** 的 `decay`，spread 自己的 `decay` 只出现在调试显示里。
- `Game/GameDll/Single.cpp:300-310`：每帧先 `UpdateRecoil(frameTime)` 再 `m_fired = false`；`:1567,2842`：`Shoot`/`NetShootEx` 置 `m_fired = true`。因此一发子弹用的是本帧更新前的 `m_spread`，下一次 Update 才加上 attack。
- `Game/GameDll/Single.cpp:2758-2765,843`（`ResetRecoil`）：激活时 `m_spread = min`。
- `Game/GameDll/Single.cpp:2773-2780`（`NetShoot`）：服务端 `dir = ApplySpread(NetGetFiringDir(hit, pos), GetSpread())`，随后 `vel = NetGetFiringVelocity(dir)`。

## 2. Break 范围

对齐：每把武器的 `m_spread` 状态（attack、按 recoil decay 衰减、`CLAMP` 宏语义、装备时重置为 min、开火后下一次更新才累加）、`speed_m` 速度项、`ApplySpread` 的旋转公式，以及服务端 `NetShoot` 中“方向 → 散布 → 继承速度”的顺序。

不对齐：recoil `maxx`、`maxy` 都不大于 0 时每次更新末尾的 `ResetRecoil()`（`Single.cpp:2691,2742-2743`）；`CSingle::Update` 只在 fire-mode 更新被要求期间运行（`:2893`），Break 假定宿主每帧推进；stance 倍率（Break 没有 stance，按站立 1.0）、角速度项 `rotation_m`、双持、`m_recoilMultiplier`（固定 1）、zoom 修正、AI 持有者例外、后坐力视角偏移。随机数不是 参考随机函数 `frand`，而是 Session 内可配置种子的确定性 splitmix64，取高 24 位映射到闭区间 [0,1]。散布为 0 时不做旋转往返，方向逐位不变（Cry 会有浮点舍入级差异）。

坐标：Cry Z 向上、前向 +Y；Break Y 向上。映射 `cry = (bx, -bz, by)` 是行列式为 1 的旋转，上方向映射到上方向，所以 pitch/yaw 含义不变。

## 3. 接口

- `BreakKernelWeaponDesc` 尾部新增 `spread_min`、`spread_max`、`spread_attack`、`spread_speed_m`、`recoil_decay`（全部 f32，默认 0 即关闭）。校验：全部有限且非负；`spread_attack > 0` 时要求 `recoil_decay > 0`。
- `break_kernel_weapon_spread_update(kernel, entity, frame_seconds)`：执行一次 `UpdateRecoil` 散布部分并清除 fired 标记。
- `break_kernel_weapon_spread(kernel, entity, shooter_velocity, &out)`：返回 `m_spread + |v| * speed_m`。
- `break_kernel_apply_spread(direction, spread_degrees, rx, rz, &out)`：纯函数，`rx`、`rz` 已减去 0.5。
- `BreakCombatSessionConfig` 尾部新增 `spread_seed`。hitscan 与 projectile 分支在方向确定后、继承速度之前施加散布；散布为 0 时不消耗随机数。速度项在 projectile 分支使用可信继承速度回调的射手速度；hitscan 分支没有速度回调，速度项按 0 计（已知偏差）。
- 散布状态的推进（`break_kernel_weapon_spread_update`）由宿主每帧调用；Session 不调用它。

core_app 本切片不启用散布（武器参数保持 0），生产 loopback 行为不变。

## 4. 测试

- kernel：`ApplySpread` 与按参考公式用 Python 双精度算出的方向逐分量相差 ≤ 1e-6；状态机覆盖首发用 min、开火后下一次更新加 attack、按 recoil decay 衰减、`CLAMP` 下限/上限及 `min > max`、attack=0 时恒为 min、重新装备重置、非法参数拒绝。
- Session：固定种子下 hitscan 与 projectile 的方向等于用同一随机数调用 `break_kernel_apply_spread` 的结果；继承速度沿散布后方向缩放；散布为 0 时与之前逐位相同。
