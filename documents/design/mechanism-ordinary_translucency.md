# 普通半透明的覆盖与分层重建

> **历史归档声明（2026-12-08）**：本文为历史上“两套内置 PT（Vanilla + Advanced）”时期的机制说明归档，因两套 PT 并存架构已退役，且传统雾与旧管道假设已变更，本文不再作为现行权威。当前定案见 [终极架构定案](adr-16-final_architecture.md) 与 [渲染语义、管线与界面体系](architecture-rendering_semantics.md)。

## 历史设计摘要

- 历史阶段以 `coverage_mode`（`stochastic` 随机覆盖、`layered` 分层重建、对比态 `blend` 8 层混合）确立了基于 FidelityFX SSSR Sobol 的覆盖采样、复用 `rayMaterialStateImage` 暂存首层 alpha、线性 HDR 递推合成以及 NRD/RR 背景分离输出（`ColorBeforeTransparency`），历史决定与边界索引见[语义决策索引](../reference/registry-semantic_decisions.md)与[引导归档](mechanism-reconstruction_guides.md)。
- 现行统一单一 `default` 管线、预设与开关完全解耦原则及 Phase 3 共享 HitGroup `VkPipeline` 整合路径，统一由 [渲染语义、管线与界面体系](architecture-rendering_semantics.md) 规范。
