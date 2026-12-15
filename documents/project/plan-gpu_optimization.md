# Native GPU 测量与系统优化（历史归档）

> **历史归档声明（2026-12-08）**：本计划已归档，不再指导当前开发；后续 GPU 与原生优化统一见[项目路线图](roadmap-radiance.md)、[原生渲染组件](../design/architecture-native_renderer.md)与[Phase 0 任务书](plan-phase0_foundation_and_gates.md)。

## 目标

记录 2026-10 至 2026-12 第一阶段 Native GPU 测量、热点分类、队列与静态优化的阶段性任务边界与证据归口。

## 范围

覆盖 `native_renderer` 的阶段子计时、20 变体 SPIR-V 基线、`secondary_path` 分离与既有实验，不含旧 `status-current.md#2026-11-28-r234-断点` 之前的历史未闭环故障扩展。

## 步骤

1. **完成**：建立阶段 GPU 计时与 20 变体 3% 热路径 SPIR-V 体积守卫。
2. **完成**：冻结旧第一阶段性能对比矩阵并将 SER 扩展移入 [GPU 独立探索待办](backlog-gpu_exploration.md)。
3. **放弃**：原计划内的其余零散 GPU 局部补丁全部停止单线推进，整体并入终极架构 Phase 1 与 Phase 3 重造。

## 结果

本计划原目标已完成阶段冻结并正式归档；其既有故障边界保留于 [当前项目状态](status-current.md)，后续 GPU 与 Native 革命由 [终极架构定案](../design/adr-16-final_architecture.md) 统一统筹。
