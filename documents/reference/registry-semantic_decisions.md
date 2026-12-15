# 原版语义调整决策索引

本索引汇总 `Radiance` 在路径追踪化、世界可见性、材质/发光、环境、界面后处理与第三方接管上的**最终裁决状态与待复认边界**。此前各分散决策记录（`adr-1` 至 `adr-15`）已统一收敛并由 [终极架构定案](../design/adr-16-final_architecture.md) 取代，完整宪法与设计依据见 [渲染架构宪法](../design/principle-rendering_constitution.md) 与 [渲染语义、管线与界面体系](../design/architecture-rendering_semantics.md)。

## 已定案并锁定的渲染语义裁决

| 语义主题 | 最终定案要点 | 权威来源 |
| --- | --- | --- |
| 成像与传光查询规则 | 放弃 `bounce == 0`，统一由 `queryDirect`（仅连续镜面折射保持）/`queryTransport`/`queryPriority` 状态机驱动；第一人称自身仅传光不成像（隐藏自身衍生轮廓），单向面只约束直接成像；全水面与介质统一 `offsetQueryOrigin`；船内水面改纯数据 `WaterExclusion`（停建无用 `BOAT_WATER_MASK` BLAS） | [渲染语义体系](../design/architecture-rendering_semantics.md#可见性与查询状态机) |
| 第一人称手部边界 | 正式闭环：手部永久遵守只收不投（`queryReceiveOnly`）；即使手持全亮物品也不让相机变形网格向世界照明（手持光由世界空间光源机制承载） | [渲染架构宪法](../design/principle-rendering_constitution.md) |
| 世界后置光栅权限 | 默认禁止事件把世界几何偷渡回光栅，仅通过 `radiance.api.overlay` 白名单许可管理合法离屏、预览与有限后处理（删除废弃枚举 `SIMULATED_END_SEA`） | [渲染语义体系](../design/architecture-rendering_semantics.md) |
| 未登记自定义表面程序 | **正式否决原 `adr-5` 严格拒收提案**：改由不可变 `RenderStateShard`（混合/深度/剔除/纹理）推导保守默认材质合同，局部优雅兼容整合包 | [渲染架构宪法](../design/principle-rendering_constitution.md) |
| 世界线几何与不透明策略 | 世界 3D 线（普通 `0.005` / 调试 `0.0075`）完整参与世界 PT，默认 `OPAQUE` 保留原始 RGBA 与 `SOURCE_ALPHA` 开关，双端零 alpha 自动断线；Phase 2 统一进入 Native 动态合批棱柱流 | [渲染语义体系](../design/architecture-rendering_semantics.md#材质发光线条与重合表面层) |
| 物理全亮与世界边界 | 世界内真实全亮（眼睛、能量层、信标、闪电、火球等）必须贡献次级传光与 SHARC；**Phase 3 统一校准 `albedoEmission` 与 PBR `mat.emission` 物理量纲**；世界边界发光归属 **`[待定]`**（Phase 0–2 暂保持现行代码行为不动，留待独立审查看图拍板） | [渲染语义体系](../design/architecture-rendering_semantics.md#材质发光线条与重合表面层) |
| 剥离光栅照明污染 | 世界 PT 入口严格剥离原版光栅 AO、固定面向明暗与 lightmap 预调制（满亮 UV2 不作通用发光依据）；GUI 与 3D 预览保留原版光栅照明 | [渲染架构宪法](../design/principle-rendering_constitution.md) |
| 天空、环境与随机远景淡出 | 彻底废除传统光栅雾、空气体积雾与地平线高度压黑；采用全穹大气、8 日连续月轨、双天体 MIS 与圆柱 smoothstep 逆 CDF 随机截断；Phase 3 升级为 Sobol 蓝噪声序列 | [渲染语义体系](../design/architecture-rendering_semantics.md#天空大气与随机远景淡出) |
| 半透明、近似与解耦预设 | 默认 `stochastic`（Sobol）并支持 `layered` 高精度选项；Phase 3 增加纯世界空间深层反射/折射近似及独立开关；画质预设仅作一次性模板且与所有细分开关完全解耦 | [渲染语义体系](../design/architecture-rendering_semantics.md#半透明光学引导深层世界空间近似与选项解耦) |
| 外部自定义算法包 | 内置收敛为单一 `default` 执行器；永久保留通过 `PublishedSceneSnapshot` 与标准世界输出的外部算法包适配边界 (`ExternalAdapter`) | [渲染语义体系](../design/architecture-rendering_semantics.md#内置单一-default-执行器-vs-外部自定义算法包边界) |
| 全屏效果与 GUI/FG 策略 | 保留暗化与反色准星、全屏模糊菜单关闭 FG、UI Alpha 单独计算；Phase 1 改用 MRT 双附件背景调制；参数精确性与暴露失真纳入独立原版意图审查 | [渲染语义体系](../design/architecture-rendering_semantics.md#全屏效果相机覆盖与-guihud-渲染体系开放盘点与统一方案) |
| 第三方保观感重构与取舍 | **保留 100% 观感**：End Sea 改 1 层世界空间 48 步解析体步进、Levitite 改异步大迟滞接触+无空转计算+窄通用核心接口；**正式退回/下架**：Ponder PT 保持封存（仅 Vulkan 离屏光栅），Veil 正式下架 Quasar 与 Necromancer 支持 | [第三方生态规范](../design/architecture-third_party_ecosystem.md) |

## 待通过“原版意图对照独立审查”复认事项

以下项目不再作为悬空未定待办堆积，在核心架构稳固（Phases 3–4 后）统一由独立 GPT 线程按[原版意图对照独立审查](../development/testing-original_intent_audit.md)对照原版/源模组源码与实机表现提交用户复认：

1. **全屏与后处理参数等价性**：`invert.frag` (`0.8` vs `1.0`)、`camera.block` 0.1× 置于自动曝光与色调映射前 HDR 空间是否过度亮化/压暗、`creeper.frag` / `spider.frag` 参数、自定义流体前后空间割裂、十字准星 `ONE_MINUS_DST_COLOR` 在 sRGB 下的表现。
2. **视野状态、天空、手部与世界边界待定/待复认项**：暂时移除的 `Darkness` / `Blindness` 视野衰减恢复（纯世界空间吸收曲线）、夜视/潮涌、方块云、雨雪与原版无 PBR 发光条目分类；**世界边界发光归属（`D-022`）`[待定]`**（Phase 0–2 暂不改动现行行为）、**第一人称手部局部自照明细节（`D-024`）`[待复认]`**、**下半球天空观感（`D-015`）`[待复认]`**。
3. **线条逐来源照明归类**：实体/BER 普通线默认受光 vs 选框/调试线显式发光的具体边界是否严格符合用户视觉意图。
4. **Extra 改写与重建观感**：End Sea 1 层解析步进与 Levitite 重构后的实际观感等价性、Veil 水下/卡方块覆盖、Create 持物姿态与 Sable 内部实体受光剥离。
