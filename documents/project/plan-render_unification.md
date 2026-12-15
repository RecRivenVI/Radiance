# 渲染接管与翻译统一计划（历史归档）

> **历史归档声明（2026-12-08）**：本计划（阶段 A–D 渲染统一工程）已完成历史交付并归档。所有长期有效的设计合同已吸收、纠偏或重构进[渲染语义、管线与界面体系](../design/architecture-rendering_semantics.md)与[终极架构定案](../design/adr-16-final_architecture.md)。

## 目标

记录早期将世界线条、表面材质、颜色、发光、几何位置历史及视图帧契约从零散原型收口为统一工程路径的阶段推进记录。

## 范围

阶段 A（线条与字体生命周期）、阶段 B–D（表面合同、坐标空间与视图帧），对应历史测试[统一验收清单](../development/testing-render_unification.md)与[阶段记录](phase-1-before_vanilla_closeout.md)。

## 步骤

1. **完成**：实施阶段 A 线条统一与字体图集代际修复，通过[2026-10-17 手工验收](../development/testing-render_unification.md#2026-10-17-手工反馈)。
2. **完成**：实施阶段 B、C、D 表面材质/颜色/发光/空间/视图帧收敛及集中查询修复，见[阶段记录](phase-1-before_vanilla_closeout.md#集中修复后的部分手工反馈)。
3. **完成**：全量合并入当前终极架构权威基线（[语义决策索引](../reference/registry-semantic_decisions.md)与[渲染架构宪法](../design/principle-rendering_constitution.md)）。

## 结果

阶段 A–D 工程历史收口完成；原计划所指代的残余技术债（如顶点翻倍、CH 重复层采样、旧 64 帧猜测休眠等）均已列入[项目路线图](roadmap-radiance.md) Phase 0–2 清理清单。
