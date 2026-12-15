# 文档总览与权威导航

本文是 `Radiance`（含同级配套仓 `../Radiance-Extra/`）架构文档体系的唯一总入口。所有架构原则、技术裁决、模块边界、施工路线与独立审查基准，以下表登记的**现行权威文档**为唯一事实源。

## 现行权威文档

| 领域 | 权威文档 | 职责与适用范围 |
| --- | --- | --- |
| 文档导航 | 本文 | 区分现行权威文档与历史归档文档，消除双份真理源 |
| 核心宪法 | [渲染架构宪法](principle-rendering_constitution.md) | 6 条永久设计铁律、6 条已废止历史执念、5 项锁定校准原则 |
| 总裁决书 | [终极架构定案](adr-16-final_architecture.md) | 取代 `adr-1` 至 `adr-15`，汇总终极架构切换裁决与映射表 |
| 渲染语义与管线 | [渲染语义、管线与界面体系](architecture-rendering_semantics.md) | 可见性查询、材质/表面层、天空与淡出、外部算法包边界、全屏/GUI 统一架构 |
| Native 底层 | [原生渲染组件](architecture-native_renderer.md) | `native_renderer`、`render_abi.def`、Vulkan 同步/显存、静态配对 SBT、场景表与 RT 整合 |
| Java 平台与接管 | [三层 Java 平台与接管架构](architecture-java_platform.md) | 核心胶水 / 7 域公共 API / 同级适配器、3 漏斗接管、三分提交通道、横切基建 |
| 第三方生态与发版 | [第三方生态、隔离与发版规范](architecture-third_party_ecosystem.md) | `radiance-api` 编译隔离、Extra 各模组最终方案、公开发版标准与 7 道反腐化 CI 门禁 |
| Voxy 远景后端 | [Voxy 专用路径追踪后端设计](architecture-voxy_pt_backend.md) | Phase 5 独立后置专项：`LodScene` 边界、并发锁与分配重构蓝图 |
| Phase 0 任务书 | [Phase 0 止血立宪与基线归位](../project/plan-phase0_foundation_and_gates.md) | **唯一已定版可直接执行**的近期任务书（含工作树处置、P0 修复、空壳清理、CI 门禁） |
| 长期演进路线 | [项目路线图](../project/roadmap-radiance.md) | Phase 0 定版入口、Phase 1–5 动态滚动大纲、独立审查触发点与远期探索项 |
| 当前状态 | [当前项目状态](../project/status-current.md) | 最新 Git 基线、停测交接锚点、工作树摘要与下一步人工拍板入口 |
| 原版意图审查 | [原版意图对照独立审查](../development/testing-original_intent_audit.md) | 核心架构稳固后由独立 GPT 线程执行的 8 域原版/源模组语义普查清单 |
| 公共 API 参考 | [渲染平台公共接入](../reference/api-render_platform.md) | 7 域同级公共 API 精确合同、`render_abi.def` 布局与演进态对照 |
| 语义决策索引 | [原版语义调整决策索引](../reference/registry-semantic_decisions.md) | 已定案视觉语义与原版意图对照待复认项的快速索引 |
| 接管覆盖表 | [绘制接管能力与来源覆盖表](../reference/registry-takeover_coverage.md) | 各绘制来源在现行与演进态下的真实通道与覆盖边界 |
| 依赖与环境 | [渲染与兼容依赖](../reference/dependency-rendering.md) | 运行库、Vulkan/Native 依赖、Windows Streamline 集成与兼容范围证明边界 |

## 历史记录边界

下列文档仅作为历史追溯或某时刻证据保留，**不再作为当前架构或施工权威**：

- **已取代的决策记录**：`documents/design/adr-1` 至 `adr-15`（保留原决策文本，状态已按规范链路汇聚至 `adr-16`）。
- **已归档的机制与旧计划**：保留给研究文档引用的历史 `mechanism-*`、`plan-*`（仅存摘要归档或重定向头），以及 [原版收尾前项目记录](../project/phase-1-before_vanilla_closeout.md)。
- **研究与实验快照**：`documents/research/` 中的所有调研、审计、实验与故障复盘保持不可变原始记录，不改写当时发现。

## 配套仓导航

第三方专项适配文档位于同级独立仓库 `../Radiance-Extra/`（由 Extra 自身的构建与合规任务独立校验）：

| 文档 | 说明 |
| --- | --- |
| `../Radiance-Extra/documents/design/architecture-extra_adapters.md` | Extra 同级消费者定位、`radiance-api` 编译边界与各模组家族定案 |
| `../Radiance-Extra/documents/development/setup-development.md` | Extra 本地构建与 Phase 0–4 隔离迁移路径 |
| `../Radiance-Extra/documents/reference/dependency-rendering.md` | Extra 兼容目标版本策略与 ASM 准入过渡边界 |
