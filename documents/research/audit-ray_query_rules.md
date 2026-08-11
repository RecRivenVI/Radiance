# 正式路径追踪的射线与图元规则

2026-11-28，核对 `R2.3.2` 的射线真值表，确定分桶、微映射和引导命中复用的前置条件。

## 问题

同一个三角形可能阻挡成像、透过一部分阴影或参与介质接触。硬件根据不透明分类跳过 AnyHit 时，也会跳过该着色器做的归属、面向和水体裁剪。先确定哪些规则已经在实例、光线或图元上等价落实。

## 方法

从 [查询掩码](../../components/native_renderer/src/common/query_policy.hpp)、[WorldPrepare](../../components/native_renderer/src/core/render/modules/world/ray_tracing/submodules/world_prepare.cpp) 和实际内置 `default` 管线追到各分支。以射线用途、命中接受条件和命中后的输出区分路径。下表描述源码合同，目前没有据此扩大不透明分桶。

## 发现

| 射线用途 | 实例或图元 | 接受、拒绝与结果 |
| --- | --- | --- |
| 相机首线与直接透射延续 | 主世界、天气、粒子、云、接收专用手部，第三人称另含自身 | 保留源绘制面向。真实介质的出口仍保留。混合几何逐图元恢复这项区别。相机第一步检查 `uiPrimaryOwner`，光学延续可见两侧过渡世界。 |
| 反射、漫反射等间接传输 | 世界、自身与 Priority，手部作为接收者时可加入接收专用层 | 取消图元硬件正反面剔除标志，继续处理同材质双面薄片归属、表面层选择以及近远景遮罩。常规成像与间接光分别用自己的覆盖采样。 |
| Priority 选择与着色 | 只查询 Priority 掩码，实例 `FORCE_NO_OPAQUE` | 按当前 Pass 匹配优先层，再检查覆盖。普通组执行 `alpha > 0.001`。单独取舍优先层会影响墙后轮廓、隐身发光、名牌和遮挡。 |
| 主线／次级／Priority | Cutout、随机覆盖、物理透射或混合表面层 | 根据足迹 mip、顶点／绘制透明度和源 Alpha 规则采样。覆盖在透明值小于一时可随机拒绝，适用配置可记下覆盖前层。物理边界和其他表面的普通最低接受 Alpha 为 `0.05`。加成在默认组拒绝，真实表现由对应特效组提供。 |
| 天体阴影与定位材质的透光 | 传输掩码和接收者规则，根据云模式决定云是否参与 | 跳过 ClosestHit，保留 Voxy 遮罩、薄片归属、表面层和船内排水。覆盖在 `0 < alpha < 1` 时乘透光量 `1 − alpha` 后继续。文字用自身规则和覆盖抽样，加成与破坏裂纹不阻光。玻璃可累乘染色，FFT 水面还可影响吸收及焦散。 |
| 介质查询与相机介质初始化 | 传输掩码，只遍历非不透明候选；候选须有介质、表面层或 LoD 角色 | 接触排除当前三角形、被覆盖的 Voxy 和双面薄片的隐藏副本。用原路径方向、硬件绕序及必要的变换后水面法线判定进入／离开。遵守 Alpha、PBR 透射和排水。已进入相邻介质时可只查对侧存在性，离开时需要对侧 IOR 与吸收。 |
| 介质命中续接 | 原射线窗口内唯一的已接受几何和图元 | 强制 `NoOpaque`。AnyHit 在普通过滤之前按几何索引和图元 ID 拒绝其他候选。即使某个遮挡物平时等价于不透明，也不能让其截断这次续接。 |
| 反射／透射光学引导 | 由有效首面为两条主光学分支分别构造 | 复用成像追踪及接触续接，按引导自身的光束足迹、光路、退出条件和介质历史选择终点。历史位置、法线、采样与预算都要匹配，才能复用一个主光路命中。显式保留没有命中复用条件的引导分支。 |
| SHaRC 更新 | 初始掩码延续相机可见性，排除接收专用层 | 不让手部物体注入世界照明。后续全局光照仍见自身。材质角色与查询掩码分别处理。 |

具体的拒绝、终止和透光分支见 [成像 AnyHit](../../components/native_renderer/src/shader/world/ray_tracing/internal/default/world/default.rahit)、[阴影 AnyHit](../../components/native_renderer/src/shader/world/ray_tracing/internal/default/world/shadow.rahit)、[介质查询与续接](../../components/native_renderer/src/shader/util/medium_boundary_trace.glsl)、[介质候选](../../components/native_renderer/src/shader/util/medium_probe_hit.glsl) 和 [光学引导](../../components/native_renderer/src/shader/util/reconstruction_raygen.glsl)。源透明度判据包含纹理值、顶点值和绘制值的不同组合，见 [Alpha 规则](../../components/native_renderer/src/shader/util/alpha_mode.glsl)。实现中 `IgnoreIntersection` 与终止的区别会影响阴影和接触透光。

| 图元或实例分类 | 能否扩大跳过 AnyHit 的范围 |
| --- | --- |
| 已分桶、无覆盖、无介质、无表面层的静态实心图元 | 沿用现有规则。侧别由桶和 `ModelRules` 确定，Front/Back 随绕序和变换行列式处理。独立拆开需要软件归属的配对薄片。 |
| Priority、视图归属不同的过渡几何、带裁剪的 LoD、水面、混合表面层和需要配对归属的薄片 | 仅凭 Alpha 或贴图名无法资格化。先证明每条适用规则已等价下沉，再考虑省调用。 |
| 材质图集中的二值 Cutout | 只可验证 UV、有效 mip／过滤足迹、各 Alpha 因子及资源代际均能证明同一结果的区域。微映射的确定透明须对所有能够到达它的射线用途成立，确定不透明还须通过所有非 Alpha 拒绝项。未分类区域继续取原路径。 |
| 随机覆盖或有色透射 | 阴影对非二值覆盖会累乘透光；介质透射还要重建和接触处理。二值不透明分类无法替代这些行为。 |

实际的静态分桶见 [区段图元布局](../../components/native_renderer/src/core/render/chunk_geometry_layout.hpp)、[区段 BLAS 创建](../../components/native_renderer/src/core/render/chunks.cpp)、[静态场景 TLAS 构造](../../components/native_renderer/src/core/render/static_chunk_scene.hpp) 与 [面向与实例标志](../../components/native_renderer/src/core/render/material_faces.hpp)。体素远景按交点覆核近景覆盖与源面向，见 [Voxy 材质](../../components/native_renderer/src/shader/util/voxy_material.glsl)。

## 结论

- 保留已有不透明桶。新组合至少需在介质 20 点位、染色阴影、近远景重叠、辅助视图和多层玻璃连续运动中验证，画质判据分别覆盖光路和重建。
- 当前微映射启用仍限于 [重放诊断路径](../../components/native_renderer/src/core/diagnostics/scene_replay.cpp)。旧室内城市实验在 2,848 个几何上没有世界 PT 净收益，专用显存峰值增加约 `0.31 GiB`。森林测试须另确认实际微映射图元数量与 AnyHit 变化，再用独立相邻窗口比较帧时、构建、上传与显存。旧室内结果见 [原型记录](experiment-resident_ray_execution.md)。
- `4×4×4` 区域合并继续等待遍历主导证据。历史安静窗口的世界 PT 上界约为 `0.24–0.44 ms`，设备分配增加约 `1.33 GiB`。当前世界 PT 总时间含命中材质与传输，不能直接归给遍历。旧布局及对照范围见 [架构实验记录](ledger-architecture_upgrade.md)。
