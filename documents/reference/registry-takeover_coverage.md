# 绘制接管能力与来源覆盖表

本表按 Minecraft 1.21.1 NeoForge 的实际调用路径列出接管位置。可用入口见[公共 API](api-render_platform.md)，证据和未覆盖组合见[平台里程碑](../project/milestone-java_platform.md)。

## 演进期状态说明

是否执行原版或模组的渲染函数、在哪里取得几何、能否跨帧复用是三个独立问题。例如活体走实际渲染器和附加层，几何在模型部件提交时取得。渲染器改写并不自动取消同屏其他对象的复用。

## 双仓来源与目标覆盖对照

| 来源 | 当前接管位置 | 决定何时重算的条件 |
| --- | --- | --- |
| 区段 | `ChunkProxy`、光照页、调色板写时复制、静态场景分区 | 几何和光照失效后重新发布。区段交接前先完成积累的槽位重定位。 |
| 活体及附加层 | 实际渲染器、`VanillaLayerAdapter`、`ModelPart.compile` | 姿态随帧更新。附加层替换、装备与外部事件只影响相关对象。 |
| 方块实体 | 实际方块实体渲染器、`BlockEntityPublications` | 有完整失效依据才复用，动画、裂纹和条件不明的渲染继续采集。 |
| 物品与展示物 | 实际物品渲染器、`BakedModelTakeover`、`PaintingModelCapture` | 保留源模型替换、材质、每次变换、闪光与自定义缓冲。 |
| 名称牌与世界文字 | 原版名称事件、`GlyphLocalModel` | 保留字形、背景、装饰与生成顺序。发光策略沿用当前产品。 |
| 粒子 | `ParticleQuadTakeover` 与材质批次 | 单面粒子根据整张粒子表的规模选择实例或动态顶点。自定义与嵌套绘制保留源回调。 |
| 世界线条 | `WorldLines`、`CapturedLineVertexConsumer`、`WorldHitboxes` | 端点只写一次，拆分兼容的实体碰撞箱批次。独立线条的宽度与空间归属仍随来源传递。 |
| GUI、HUD 与离屏 | `RasterPass`、`ScreenEffects`、Vulkan 图形管线 | 主画面、预览与独立读写目标分别恢复。主动读回只提交当前已录制的命令段。 |
| 引导 | `RadianceImmediateWindowProvider`、SERVICE 与 GAME 模块 | 资源准备、窗口接管和常驻渲染分阶段执行。 |
| Create、Flywheel、Catnip | 配套仓将实例、世界几何和轮廓送至平台 | 只覆盖已适配的模型与实例语义。不能据此推断任意附属着色器已兼容。 |
| Sable | 空间、区段、交接、排水与世界线条入口 | 以每个参与方的实际区段发布为准，取消和卸载不得留下重复实例。 |
| Simulated、Aeronautics | 配套仓的装配图预览、世界表面与计算几何 | 装配图单独走光栅目标。漂浮水晶仍由配套仓解释，未改写末地海的渲染方式。 |
| Veil | 已适配的着色器、帧缓冲、顶点数组与后处理 | 仍有一组适配类直接需要宿主实现。保留的最小兼容代码不表示完整支持 Quasar 或 Necromancer。 |
| Voxy | `LodScene` | 远景交接和大并发摄入单独验证，本轮未启用。 |

## 来源边界

### 逐项保留的原版执行路径

名称事件、装备、手部动画、活塞与下落方块的生成、粒子嵌套、世界文字和自定义附加层均有各自的可观察行为。捕获几何时不能省略这些副作用，也不能以进入缓存代替画面核查。具体路径见[三层 Java 平台](../design/architecture-java_platform.md)。

### 已发现的来源修改者

主仓对当前变换中的纯访问器检查类和方法结构，执行代码、重定向与附加层按实际来源处理。配套仓的第三方家族预检仍单独执行，不能用主仓的准入结果替代。对照方法见[原版意图审查](../development/testing-original_intent_audit.md)和[依赖说明](dependency-rendering.md)。
