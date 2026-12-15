# GUI 分类补帧实施计划（历史归档）

> **历史归档声明（2026-12-08）**：本计划已完成历史基线工程收口并归档。当前界面、背景调制 MRT 重构、删除 `blurHudless` 与恢复帧线程重叠的终极架构方案见 [终极架构定案](../design/adr-16-final_architecture.md) 与 [原生渲染组件](../design/architecture-native_renderer.md)。

## 目标

落实基于图形混合状态分类的 GUI / FG 输入语义（保留反色准星、保留背景变暗且世界合法时不关 FG、实际全屏菜单模糊关闭 FG，放弃复杂的模糊 `hudless` 续跑）。

## 范围

`ui_coverage.hpp` 状态分类、`ui_module.cpp` 背景调制镜像、UI Alpha 覆盖掩码与 Streamline `eValidUntilPresent` 边界（含后续审计暴露的 `depth_`/`uiAlpha_` 单实例竞态修复项）。

## 步骤

1. **完成**：建立 `DrawComposition` 与 `GuiRole` 分类，并在全屏菜单模糊时直接关闭 FG。
2. **完成**：保留暗化与反色准星并通过机器及 SDK 计数验证。
3. **放弃**：将遗留不可达 `blurHudless` 与 3-RenderPass 深度拷贝方案留存，转入 Phase 0（删死代码、修 `depth_`/`uiAlpha_` 竞态）与 Phase 1（双附件 MRT 与 `producerOverlay`）。

## 结果

旧阶段工程交付归档完成；全屏与 GUI 参数原版等价性待在核心稳定后交由 [原版意图对照独立审查](../development/testing-original_intent_audit.md) 正式核验。
