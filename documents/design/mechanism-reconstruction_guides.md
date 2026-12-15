# 反射、透射与覆盖的重建引导

> **历史归档声明（2026-12-08）**：本文为历史分阶段光学引导机制归档（原文档中所写默认关闭与 JSON pass 图驱动均已随系统演进失效），不再作为现行权威。当前定案、默认值边界与 NVIDIA `621.x` 驱动限制下的管线整合策略，以 [终极架构定案](adr-16-final_architecture.md)、[渲染语义体系](architecture-rendering_semantics.md) 与 [原生组件架构](architecture-native_renderer.md) 为准。

## 历史机制摘要

- 原机制借鉴 [RTXPT 的分层引导](https://github.com/NVIDIA-RTX/RTXPT/blob/main/Docs/Design.md)，通过平面镜像反射展开与方向旋转透射展开导出 6 张引导图像与 `material_factor` 去调制/重调制信号，并为分层覆盖提供背景命中复用（见[普通半透明归档](mechanism-ordinary_translucency.md)）。
- 现行生产架构已迁移为 C++ 硬编码 Stage 编排，`optical_guides` / `staged_optical_guides` 默认值与预设解耦策略、`NRD` 透射活跃门控及共享 HitGroup 多 RayGen SBT 整合路线，现均统一收口于终极架构权威文档。
