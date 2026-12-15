# 渲染平台公共接入

适配器编译时使用 `com.radiance:radiance-api`。契约和入口均由玩家安装的主模组提供。不要把开发用的 JAR 再打进适配器或放入游戏模组目录。现有适配器与主模组按版本配套，尚未承诺跨版本二进制兼容。

## 编译与加载

- `components/render_api` 只依赖 `java.base`，包含 `com.radiance.render.contract` 与生成的 `RenderAbi`。这里没有 Minecraft 类型、原生入口或第三方依赖。
- `radiance-api` 同时包含纯契约与 `com.radiance.api` 的公开类。后者可以引用 Minecraft 类型。开发时需要相同的 Minecraft 与加载器编译环境。独立构件只用于编译，运行时契约由外层模块提供，游戏入口由内层 GAME 模块提供。
- `Radiance-game` 的 `host` 分类构件只供仍需宿主实现的适配代码编译。它不提供公共类或访问转换器。开发验证单独加载与游戏同源的访问转换配置。发行检查对照实际的内外层 JAR，逐类验证 API 字节一致，且 GAME 中每个类只归属一个开发构件。
- 构建次序见[构建规程](../development/procedure-build.md)。配套仓的 `verifyPublicAdapters` 只带必要的 Veil 桥接同伴类二次编译其余源码，显式排除 GAME 与宿主构件。

## 现行公共 ABI 与平台铁律

1. **单一事实源**：所有布局尺寸、位域与协议常量来自 `render_abi.def`（当前已演进至 `RIGID_INPUT_VERSION = 5`、`RIGID_RECORD_BYTES = 216`、`RIGID_SURFACE_OFFSET = 160`、`LOD_QUAD_BYTES = 16`），由构建期自动生成与 `verifyJniHeaders` / `EntityProxy.inspectRenderAbi` 双端核验。
2. **零生产调用禁令**：产品公共接口与 JNI 必须在两仓 `src/main` 存在真实消费者。用户批准的既有只读观测/ABI 检验入口单列于[诊断域清单](../../components/render_diagnostics/benchmark/diagnostic_only_api.json)，逐项校验真实探针或有效 JNI/ABI 契约测试的完整编译签名；既有观测者挂载/卸载仅管理诊断接收器，不修改世界或渲染状态，限制为清单中两个固定 ABI；清单只减不增，消费者消失即失败。禁止将废弃产品入口登记为诊断，禁止虚假生产调用。内部依赖与阶段开关由[架构棘轮](../../components/render_diagnostics/benchmark/architecture_gate_ratchet.json)双向校验。
3. **零单模组特化**：公共 API 绝不暴露或命名具体第三方模组（如 `"simulated"`、`"levitite"`、`"end_sea"`、`contacts`/`noise`/`field`）。已有单个来源特性正从旧专用签名向下列通用底层原语收口。
4. **快照单向契约**：世界渲染消费只读 `PublishedSceneSnapshot` 与线程安全的场景提交句柄，不允许适配器绕过公共边界触碰核心可变纹理表、录制槽上下文或原生设备地址。

## 七大公共 API 域目标边界与现行映射

下表按使用场景索引实际类型。游戏入口主要在 `com.radiance.api.render`，无需为七个职责另建包名或适配器。

| 责任 | 可用类型 | 使用边界 |
| --- | --- | --- |
| 场景 | `RenderSpace`、`WorldScene`、`WorldView`、`SectionScene`、`SectionHandoff`、`SectionMeshes` | 空间、场景采集、区段发布与交接。消费者不直接驱动区块代理。 |
| 几何 | `LocalModel`、`LocalModelBatch`、`LocalGeometry`、`PersistentInstances`、`InstanceScene`、`WorldLines` | 按模型与实例寿命选择提交方式。缓存、驻留判定和打包均由宿主负责。 |
| 表面 | `SurfaceMaterial`、`SourceAlpha`、`SourceEmission`、`LayeredWorldMaterial`、`DrawLayers`、`ComputedSurface` | 保留源材质、混合、发光与几何语义。 |
| 远景 | `LodScene` | 传递几何、覆盖与区段范围。该接口不保证具体远景模组可用。 |
| 覆盖与离屏 | `DrawTargetContract`、`StagePermissions`、`RasterPass`、`RasterPreviewScope`、`ScreenEffects` | 成对保存与恢复读写目标和视口。像素读回会同步，避免在常规绘制中逐帧调用。 |
| 资源 | `RenderResources`、`TextureHandle` | 资源句柄受所有者及重载代次约束。 |
| 准入与事件 | `BytecodePreflight`、`SourceIntegration`、`SourceHooks`、`RenderPlatform` | 登记被支持的调用点，在实际生效的层与事件上作出选择。 |

## 已正式移除或禁用的历史废弃条目（严禁恢复）

下列此前出现在旧版文档中的接口已确认**零生产调用或已掏空**，在 Phase 0 彻底从源码删除并由 `verify_no_dead_public_api.py` 永久封禁：

- `PoseEndpoint`、`RenderSpace.motion()`、`RenderSpace.sample()`、`RenderSpace.lighting()`
- `WorldScene.submitDeformingQuads()`
- `ScreenEffects.SpirvProgram`（以及 C++ 侧仅服务它的 SPIRV-Reflect 反射校验通道）
- `OutputOwnership` / `SceneOwnership` / `OutputTransaction` 事务认领与回滚核心（仅保留最小失败去重与 `DeviceLost` 辅助工具）
- `TakeoverSubmission` 的 7 个零调用子记录与 `MeshSubmission`
- `SourceCompatibility.evaluateStateContract()`、`PersistentInstances.selectOwner()`、`ChunkProxy.completePendingBuilds()`（空实现）与 `PonderProxy` / `UiPathTracingProxy`
- 任何暴露给外部测试但生产 `src/main` 零消费的测试替身接口
