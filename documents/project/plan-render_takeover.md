# 完整绘制体系接管推进计划（历史归档）

> **历史归档声明（2026-12-08）**：本历史阶段计划（原阶段 0–7 及 `adr-11`/`adr-13`/`adr-14` 旧接管编排）已正式封存归档。9,000 行手抄原版替代与 24 条 SHA-256 路线已废止，终极重构路线见[三层 Java 平台与接管架构](../design/architecture-java_platform.md)与[项目路线图](roadmap-radiance.md)。

## 目标

记录早期按能力/来源双轴推进原版与第三方绘制接管的阶段划分、原版 155 项来源验证入口及阶段 0–3 冻结历程。

## 范围

覆盖早期 `1.21.1-neoforge` 原版接管阶段 0–3、[绘制接管覆盖表](../reference/registry-takeover_coverage.md)、[渲染与兼容依赖](../reference/dependency-rendering.md#兼容范围与证明方式)及[持久实例实际范围](../design/architecture-native_renderer.md#已定案的底层演进架构phase-03-执行基准)的演进前阶段证据。

## 步骤

1. **完成**：完成阶段 0–2 冻结候选与阶段 3 实体/烘焙/绘画接入对照（见[合并视觉验收](../../validations/visual-takeover_stages/validation.md)）。
2. **完成**：将第三方源码边界拆出至 `../Radiance-Extra/` 并在历史记录[原版收尾前项目记录](phase-1-before_vanilla_closeout.md)留存过程证据。
3. **放弃**：继续沿用旧 9,000 行手抄替代与末端 216B 暴力 Diff 扩张后续阶段；改为在终极架构 Phase 0–4 中逐段重构替换。

## 结果

历史过程证据已由[原版收尾前项目记录](phase-1-before_vanilla_closeout.md)与[场景重放入口](../development/debugging-scene_replay.md)保留；[当前覆盖边界](../reference/registry-takeover_coverage.md#逐项保留的原版执行路径)与后续 3 漏斗平替方案以[终极架构定案](../design/adr-16-final_architecture.md)为唯一权威。
