# 项目路线图

本文确立 `Radiance`（含配套 `../Radiance-Extra/`）通往终极架构与公开发版状态的总体演进路线。最高设计边界遵守[渲染架构宪法](../design/principle-rendering_constitution.md)，全部历史 ADR 切换见[终极架构定案](../design/adr-16-final_architecture.md)，文档入口见[文档总览](../design/overview-documentation.md)。

> Phase 0 与 [Phase 1](phase-1.1-native_overhaul.md) 已签收。Phase 2 以[平台里程碑](milestone-java_platform.md)记录实测，再根据剩余成本和玩家体验调整优先级。下面列出的后续目标不代表已实现或已验收。

## 演进路线与检查点

| 阶段 | 阶段定位与核心目标 | 状态与唯一入口 / 依据 | 核心完成判据 |
| --- | --- | --- | --- |
| **Phase 0**（已签收） | **止血立宪与基线归位**：吸收 Stage 0/1A 正当成果、清理 Stage 1B/C/D 冲突原型；修清全部 5 项 P0 正确性与 Spec 缺陷；删除全部零生产调用空壳与退役死代码；上线 7 道反腐化 CI 门禁（配 Phase 1–4 棘轮清单）。 | **2026-12-09 正式签收**：详单见 [Phase 0 任务书](plan-phase0_foundation_and_gates.md) | 零 P0 漏洞、零已知空壳、两仓存储 `<15 GiB`、`check`/`verifyRelease`/`verifyCompliance --strict`/`gpuTest` 与 7 道 CI 门禁全绿、Vulkan Validation 冒烟无错。 |
| **Phase 1**（已签收） | **原生渲染底座**。时间线同步、静态场景分区、配对 SBT、分段上传、界面双附件及重建器改造。 | [原生渲染组件](../design/architecture-native_renderer.md) | 以[签收记录](phase-1.1-native_overhaul.md)中的测量与保留问题为准。 |
| **Phase 2**（开发中） | **Java 渲染平台**。让原版和模组继续执行自己的渲染逻辑，在部件、网格和顶点提交处复用几何。按对象寿命更新数据，缩小公共依赖。 | [三层 Java 平台](../design/architecture-java_platform.md)与[渲染语义](../design/architecture-rendering_semantics.md) | 比对玩家与模组实际渲染。跟踪实体和方块实体的 CPU、分配量、GC、调试线与放置延迟。核心 Java 净减 6,000 行是原定维护性目标，不能以删行替代行为验证。 |
| **Phase 3**（动态大纲） | **画质攻坚、世界空间近似与管线整合**：按 NVIDIA `621.x` SER 限制使用**共享 HitGroup `VkPipeline` + 切换 RayGen SBT** 整合覆盖率与次级光追管线；落地纯世界空间深层反射/折射近似（SHARC + 天空 + Beer-Lambert + 独立开关）；校准 `albedoEmission` 与 PBR 量纲；`imaging_trace` 升级 Sobol 蓝噪声；落地完全与细分选项解耦的质量预设；完成全屏效果与 Darkness/Blindness 世界空间效果补齐。 | **动态规划大纲**：目标设计见[渲染语义体系](../design/architecture-rendering_semantics.md)与[原生渲染组件](../design/architecture-native_renderer.md) | 2K/4K 及重介质玻璃墙均值与 P99 显著改善，预设完全解耦且冷启持久化 100%，独立开启核心原版意图对照第一波审计。 |
| **Phase 4**（动态大纲） | **`Radiance-Extra` 硬隔离、保观感净化与公开发版就绪**：Extra 严格切至仅依赖 `radiance-api`（清零 38+ 内部类与 `accesstransformer.cfg` 解压），`mods.toml` 放宽次版本区间并上线全 `@Mixin` ASM 预检；落实 Create/Flywheel 自定义类型优雅回退、Catnip/Outliner 免锁早退、Sable 停轮询与零镜像、**End Sea 1 层世界空间 48 步解析步进 + 异步高度图**、**Levitite 异步大迟滞接触 + 无空转分派 + 通用核心窄接口（100% 保留重影/HSV 闪烁/接触消融观感）**、Veil 收口并移除 Quasar/Necromancer 虚假宣称；落实开箱合法自由分发的 `publicDistributionJar` 与跨硬件引导。 | **动态规划大纲**：目标设计见[第三方生态与发版规范](../design/architecture-third_party_ecosystem.md) | 7 道反腐化 CI 门禁全绿（Phase 1–4 棘轮清零）、近看 End Sea 与 Levitite 性能质变且观感不降级、常见整合包开箱通过、公开发版清单闭合。 |
| **按需独立审查** | 对有争议的画面和跨项目边界安排第二视角，优先追查能在实机复现的原版或模组行为偏差。 | [原版意图审查](../development/testing-original_intent_audit.md) | 保留对照依据与未覆盖场景。日常开发不以外部审查为前置条件。 |
| **Phase 5**（后置专项） | **Voxy 远景高并发专项**：在 Phases 0–4 稳定封板后单开专项，落实 per-section seqlock、线程局部可复用 `long[32768]` scratch、fastutil 去装箱、2–4 阻塞工作线程与 2 ms 批量模型烘焙并闭合远景发光。 | **独立后置里程碑**：详单见[Voxy 专用路径追踪后端](../design/architecture-voxy_pt_backend.md) | 大视距 Voxy 摄入与网格线程零全局锁停顿、分配锐减且近远景交接与发光完整闭合。 |

## 独立远期探索待办（核心定型后再启动）

以下工作明确不属于 Phases 0–5 阻塞路径，在核心架构稳固且相应前置条件成熟后按需独立开题：

1. **GPU 前沿探索专项**：全阶段 SER 扩展与 ReSTIR 等高级采样探索，保留在 [GPU 独立探索待办](backlog-gpu_exploration.md)。
2. **Linux 原生运行库支持**。保留 Linux 直连 NGX 与用户自放 `.so` 目录的远期规划，独立于 [Windows Streamline 路线](../reference/dependency-rendering.md)。

### 第二阶段 / 远期待定探索池（不阻塞当前架构与性能主线）

1. **管理员不可见光源方块 `Blocks.LIGHT` 支持**：研究如何在光线追踪管线中优雅呈现编辑态辅助可视化而不破坏无伪光源物理基线。
2. **按规则与材质特征生成 PBR 与发光等级映射**：探索依据材质特征、命名或数据规则自动派生法线、粗糙度与自发光映射。
3. **真 3D 模型雕刻与体素级凹凸细节模式**：探索高度图或体素置换驱动的近景真三维几何雕刻表现。
4. **纯物理体积散射与参与介质研究**：明确区分[渲染宪法](../design/principle-rendering_constitution.md)永久禁止的“光栅化深度/假空气雾”与远期可独立研究的“严格遵循物理相函数与单次/多次散射光路的真实物理体积参与介质”。
5. **外部算法包高自由度验证灵感**：基于公共场景视图与外部算法包注入契约，探索相对论/低光速光线追踪与射线平移传送门等风格化或机制级实验。

## 历史路线锚点索引

为保持[研究记录](../research/audit-renderer_work_precision_lifetime.md)中的不可变相对锚点连续可读，下方保留历史阶段锚点指针并对应归档至[原版收尾前项目记录](phase-1-before_vanilla_closeout.md)与[终极架构定案](../design/adr-16-final_architecture.md)：

### 区块加载共享锁修复与剩余长帧

2026-10 期间已完成拓扑准备移出共享锁与统一区段轮转调度，后续场景表静态置前、批量 `relocateBatch`、COW 光照/调色板与 `LocalGeometryCache` 收口已统一并入上表 **Phase 0–2**。

### 可切换半透明的保留边界

普通半透明默认保留 `stochastic` 覆盖，并允许独立切换 `layered` 重建与后续世界空间深层反射/折射近似，且与画质预设彻底解耦；历史背景记录保留于[半透明历史存档](phase-1-before_vanilla_closeout.md#普通半透明候选)。

### 本轮验收新增的优先开发

2026-10 至 2026-12 期间先后展开的半透明、原版云、折射适配、光源与原版无 PBR 发光专项，已整体由新架构下的 **Phase 1–4** 及[原版意图对照独立审查](../development/testing-original_intent_audit.md)统一吸收接管。
