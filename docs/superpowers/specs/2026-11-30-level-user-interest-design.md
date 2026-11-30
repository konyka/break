# core_app 按物理位置裁剪 level users（设计）

状态：已实现（2026-11-30）。先设计后实现，实现采用 TDD。

## 1. 背景

`--level-users` 把每个连接的物理角色位置写入槽实体组件 13（x）、14（y）、15（z）与 16（标志）。`--prediction-interest-radius` 目前按整数预测体的二维环距离裁剪整个槽实体，不看物理位置。`docs/design/runtime_world_aoi_integration.md` 把「按物理位置的裁剪」列为未交付。

## 2. 目标与非目标

目标：

1. 新增 `--level-user-interest-radius M`（整数，1..1000000，单位与关卡坐标一致），需要 `--level-users`（因此也需要 `--world-replication --prediction`）。
2. 设置后，一个连接的 World 视图中，其他槽实体只有在其物理角色处于 live（组件 16 bit0）且与自己的物理角色在 xz 平面上的距离不超过 M 时才保留；自己的槽始终保留。
3. 与 `--prediction-interest-radius` 同用时，两个条件必须同时满足（逻辑与）。
4. 未设置时行为与现在完全一致。

非目标：

- 不改动整数预测体的环距离规则，也不把物理裁剪换成 `break_aoi` 网格（8 个槽逐对比较即可）。
- 不引入按 y 的距离：物理角色在地面移动，xz 平面足够；需要时可再加。

## 3. 设计

- `CoreAppNetTransportConfig.level_user_interest_radius`（u32，0 表示关闭）。
- `net_world_prediction_keep` 增加第二段判定：从快照读自己槽与其他槽的组件 13、15（f32）与 16（标志），双方 live 且 `dx² + dz² <= M²`（f64 计算）才保留。自己槽的位置在首次遇到槽实体时与整数位置一起锁存。
- 缺少组件 13..16 的槽（未开 `--level-users` 或未发布状态）按不 live 处理，因此只有自己的槽可见。
- 谓词仍只读快照，不读 transport 实时状态，可靠日志路径与 publication 路径自动生效。

## 4. 测试

- 进程内：A (0,0)、B (3,4)（距离 5）、C (10,0)（距离 10），半径 5：A 见 B 不见 C；B 移出后离开、移回后进入，NEED_FULL 为 0。
- 与整数半径叠加：物理距离在内但整数距离在外（或相反）时不可见。
- 未 live 的其他槽不可见；自己的槽即使不 live 也可见。
- CLI 与 create 的前提校验；未设置时现有场景断言不变。

## 5. 假设

1. 物理裁剪按 xz 平面欧氏距离，包含边界。
2. 半径用整数配置，与 `--prediction-interest-radius` 的取值风格一致。
