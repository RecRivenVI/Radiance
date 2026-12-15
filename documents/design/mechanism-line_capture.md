# 显式线请求与姿态接管

> **历史归档声明（2026-12-08）**：本文作为 2026-10 阶段 A–D 统一线条接管的原始机制记录予以归档，不再作为当前工程权威。其有效物理决策（`OPAQUE` 默认、物理粗细、零 alpha 断线）与 Phase 2 消除顶点翻倍、合并至 Native 动态合批棱柱流的重构定案，已统一并入 [终极架构定案](adr-16-final_architecture.md) 与 [渲染语义、管线与界面体系](architecture-rendering_semantics.md)。

阶段 A 仅统一底层的 LINES、LINE_STRIP、DEBUG_LINES、DEBUG_LINE_STRIP。模型框、绳索本体、光束和其他面图元不因此改成线。工程实现不改变[成像与传光决策](adr-1-query_visibility.md)。

## 分层

`render.contract.LineContract` 只包含 JDK 类型：来源、绘制空间、帧戳、线样式、顶点布局和提交状态。`LineSources` 显式登记入口；身份用于追溯与历史。

```text
来源 renderer / 事件
→ Storage 或 WorldLineCapture 复制端点、RGBA、切线和绘制基底
→ LineDrawAdapter 解释来源线宽及混合状态
→ 版本化描述符与现有实体 / 世界帧载体
→ JNI 同步解码并展开棱柱
→ 原有上传、BLAS、TLAS、帧发布与退休
```

## 空间、厚度与权限摘要

- 世界物理厚度政策：普通线每来源单位 `0.005` 方块，调试线 `0.0075` 方块；默认 `OPAQUE` 有效材质（见[不透明决策](adr-4-world_line_opacity.md)），保留原始 RGBA 与 `-Dradiance.lines.sourceAlpha=true` 开关，两端均零 alpha 的连接段不展开。
- 世界后置权限基准见 [adr-2](adr-2-world_raster_permissions.md)；帧与世界状态统一归入 `WorldScene` 与[当前路线图](../project/roadmap-radiance.md)（原关联计划见[统一计划归档](../project/plan-render_unification.md)）。
- 现存历史 72B 捕获顶点原地复制翻倍为 144B 及 Java/C++ 双份棱柱计算冗余，排期在 Phase 2 彻底清理并收敛为单一 Native 动态合批棱柱流。
