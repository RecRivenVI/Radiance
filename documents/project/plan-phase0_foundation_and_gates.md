# Phase 0 止血立宪与基线归位计划

## 目标

在不改写核心 Java 业务大模型与第三方架构大搬家之前，完成当前未提交工作树的安全分拣与吸收，清零全库已暴露的 **P0 级正确性与 Vulkan Spec 缺陷**，彻底删除全部**零生产调用空壳基建与已退役死代码**，并上线 **7 道机械反腐化 CI 门禁**（配严格“只减不增” Phase 1–4 棘轮清单），使两仓达到极净、合规、验证全绿的工程基线，为 Phase 1 Native 革命扫清障碍。

## 范围

- **作用仓库**：`Radiance` 与同级 `../Radiance-Extra/`。
- **包含工作**：工作树手术级去留整理与 `<15 GiB` 存储收敛、5 项 P0 缺陷修复、全量零调用空壳与死代码清除、反腐化检查工具脚本接入与严格检查通过。
- **明确不做**：Phase 1（Timeline Semaphore、静态置前场景表、静态配对 Hit SBT、UI MRT 与 NRD 门控）、Phase 2（`radiance-api` 拆分与 9,000 行 3 漏斗平替）、Phase 3（画质近似与管线整合）、Phase 4（Extra 大净身）及 Phase 5（Voxy 并发重造）的生产实现代码均不在本阶段提前动工。
- **参考基线**：[渲染架构宪法](../design/principle-rendering_constitution.md)、[终极架构定案](../design/adr-16-final_architecture.md)、[第三方生态与门禁规范](../design/architecture-third_party_ecosystem.md)。

## 步骤

1. [完成] **存储收敛与故障证据冻结检查**：核对 `build/phase1-grand-closeout/*`、冷归档清单与 X-11 停测证据原封不动（遵守 X-10/X-11）；仅通过回收站清理可重建旧缓存产物，将两仓合计占用压回 X-12 软线 `< 15 GiB` 以下（遵守 X-12）。
2. [完成] **分拣吸收与干净回退当前未提交工作树（不得执行 `git reset --hard` 误伤正当成果）**：
   - **保留吸收**：① Stage 0 TDR、队列静默与显存守卫修复（`fsr3_upscaler.cpp`、`loading_renderer.cpp`、`chunk_build_worker.hpp`、`chunks.*`、`render_framework.cpp`、`renderer.*`、`world.cpp`、`device.cpp`、`as.cpp`、`scene_replay.cpp`、`com_radiance_client_proxy_vulkan_BufferProxy.cpp`、`CMakeLists.txt`、`chunk_build_worker_test.cpp`、`verify_persistent_buffer_ownership.py`、`verify_queue_quiescence.py`、`memory_guard.py`、`test_memory_guard.py`、`windows_gpu_events.py`）；② Stage 0 设置持久化修复（`Options.java`、`Module.java`、`Pipeline.java`、`TranslucencySettingsScreen.java`、`VideoOptionsScreenMixins.java`、`WindowMixins.java`、`world_options.cpp`、`configs.json`、`world_options_test.cpp`、`VsyncOwnershipTest.java`、`ModuleAttributeRefreshTest.java`、`SettingsPersistenceProbe.java`）；③ Stage 1A 光照页与真实 `PalettedContainer` COW（`SectionLightPages.java`、`SectionLightSnapshot*`、`SectionPaletteSnapshot*`、`SectionPaletteMixins.java`、`ChunkProxy.java`、`SectionBuildQueue.java`、`accesstransformer.cfg`、`radiance.mixins.json` 中的 `SectionLightSnapshotMixins` 条目、`SectionLightOwnershipTest.java`、`SectionLightPagesTest.java`、`SectionPaletteSnapshotTest.java`、`SectionPaletteOwnershipTest.java`、`LightIndexOracle*`、`LightSnapshotProbe.java`、`PaletteSnapshotProbe.java`、`RebuildStressProbe.java`、`AuditMixinPlugin.java`、`PhaseOneRouteProbe.java`、`WorldMaterialsProbe.java`、`radiance-audit.mixins.json`）；④ 干净零分配与流优化（`VanillaEmissionAdapter.java` 静态 `Policy` 常量、`TakeoverSubmission.java` 显式循环替代 `.stream()`、`EntityProxy.java` 第 621 行 `() -> 0` lightmap 跳过，注意与下述第 1239–1250 行的局部回退严格分离）；⑤ 两仓本次定型的全部 `.md` 文档、删除清单与 `backlog-gpu_exploration.md`（含 `Radiance-Extra/documents/` 新旧文档及移除 `backlog-ser_expansion.md`）。
   - **干净回退并删去未追踪代码文件**：① Stage 1B/C Java 重复线条实例原型（删除未追踪的 `DebugLineInstances.java`、`ChunkBorderInstances.java`、`LinePrismTransform.java`、`LinePrismTransformTest.java`；仅局部回退 `EntityProxy.java` 第 1239–1250 行 `DebugLineInstances.hitboxes` 调用块与 `RigidModelCapture.java` 第 168 行 `DebugLineInstances.invalidate()`；完整回退 `ChunkBorderEmissionMixins.java` 与 `DebugEmissionScope.java` 的 Stage 1B/C 改动，后续统一在 Phase 2 进 Native 合批棱柱流）；② Stage 1D 未编译原型（`DrawLayers.java`、`LocalModel.java`、`RenderResources.java`、`WorldScene.java`、`SourceCompatibility.java` 的 Stage 1D 变更）；③ **`Radiance-Extra` 当前全部 7 项未提交代码变动**（回退已追踪文件 `RadianceOutlinerRenderer.java`、`OutlineIntegration.java`、`ExtraMixinPlugin.java`、`OutlineParamsAccessor.java`、`ExtraFamilyPreflightTest.java`，删除未追踪文件 `OutlinerPublications.java` 与测试目录 `src/test/java/com/radiance/extra/compatibility/outliner/`，**保留** `Radiance-Extra` 已定型文档改动）。
3. [完成] **清零全部 5 项 P0 正确性与 Vulkan Spec 缺陷**：
   - 修复 `dlss_frame_generation.cpp`：将 `depth_` 与 `uiAlpha_` 改造为按 `slots` 分配的数组，消除 `eValidUntilPresent` 多槽并行写读竞态。
   - 修复 `pipeline.cpp` 与 `ui_module.cpp`：清除所有非 Swapchain 离屏 VMA 图像向 `VK_IMAGE_LAYOUT_PRESENT_SRC_KHR` 的非法布局转换并彻底移除 `#ifdef USE_AMD`。
   - 修复 `components/native_renderer/src/core/vulkan/buffer.cpp` 中 `DeviceLocalBuffer::downloadFromStagingBuffer` 缺失 `+ offset` 的内存拷贝偏移 Bug。
   - 修复 `components/native_renderer/src/core/vulkan/buffer_arena.hpp` 与 `chunks.cpp`：封装携带真实 `offset` 与 `size` 的 `BufferArena::Slice`，修正 `census()`/`sceneMetadata()` 将每个区块错算为 32–64 MiB 及 `orphanCensus` 泄漏盲区问题。
   - 修复 `versions/1.21.1-neoforge/src/main/java/com/radiance/adapter/vanilla/VanillaMaterialAdapter.java` 无保护强转 `CompositeRenderType` 的潜在 `ClassCastException`。
4. [完成] **清零已知伪增量遥测与无用 BLAS 浪费边界（最小安全手术）**：
   - 立即删除 `world_prepare.cpp` 与 `medium_contact_publication.hpp` 中忽略 `dirty` 参数却伪造 `uploadedBytes`/`copiedBytes` 增量遥测的欺骗逻辑（Phase 1 再换上真实 `VkBufferCopy` 分段增量），并将默认闭合状态如实呈现。
   - 对全仓确认的零读者 `rayStoreAux` / `rayLoadAux` 做同步清理。
5. [完成] **彻底删除全部零生产调用空壳基建与退役死代码**：
   - **Java + JNI + C++ 空壳**：删除 `PoseEndpoint`、`pose_interpolation.hpp`、`RenderSpace.motion/sample/lighting` 及对应 JNI；删除 `WorldScene.submitDeformingQuads`；删除 `ScreenEffects.SpirvProgram` 与 C++ 仅服务它的 `effect_spirv` SPIRV-Reflect 校验链路；删除 `OutputOwnership`、`SceneOwnership` 及 `OutputTransaction` 的全部零调用事务/认领代码（仅保留精简的 `isDeviceLostFailure` 与失败去重工具）；删除 `TakeoverSubmission` 的 7 个零调用子记录与 `MeshSubmission`；删除 `SourceCompatibility.evaluateStateContract`、`PersistentInstances.selectOwner`、`ChunkProxy` 死队列/空 `completePendingBuilds`（同步移除 `SectionHandoff` 中对空壳函数的无效维护）及死代理 `PonderProxy` / `UiPathTracingProxy`。
   - **Native 与 Shader 退役残余**：删除不可达死代码 `DlssFrameGeneration::blurHudless` 与 `PathTracingModule::setSparseOpticalConsumer` / `NrdModule::specularSamplePhase`；删除退役 Advanced PT 遗留符号（`decodeSurfaceGeometryTag`、`ADV_*`、`rayCaptureSurface*`、`raySurfaceCache*`）；删除借壳 `out:fog_image` 与 `raySkipFogBit`（让 `priority/composite.comp` 使用轻量按需缓冲）；删除死 hit group `water_mask` 与废弃枚举 `StagePermissions.Producer.SIMULATED_END_SEA`、`DrawTargetContract.ScopeKind.UNSUPPORTED_OPENGL`；清理内置 `default/configs.json` 中未被 C++ 执行器消费的冗余 `passes`/`execution` JSON（保留供用户读取的 `attributes` 与 `ExternalAdapter` 外部包解析能力）。
   - **Extra 死文件**：删除 `Radiance-Extra` 中 4 个 373 行已归档不进编译配置的 Ponder PT 死代码及空壳 `FlywheelVisualizationManagerMixins`（连带从 `radiance_extra.mixins.json` 摘除）。
6. [完成] **落地并接入 7 道机械反腐化 CI 门禁（配 Phase 1–4 只减不增棘轮清单）**：
   - 在工具组件与 `native_renderer/tools` 落地 `verify_no_dead_public_api.py`、`verify_core_purity.py`、`verify_vulkan_spec_hygiene.py`、`verify_config_and_doc_sync.py`，并与既有 `verify_hot_path_spirv.py`、`verify_queue_quiescence.py`、`verify_persistent_buffer_ownership.py` 一同接入两仓 `check` 任务链。
   - 建立受控版本化的 Phase 1–4 棘轮允许清单 JSON（仅登记尚未抵达重造阶段的明确存量项，如 Phase 1 待迁出的 S4/S2/部分屏障与 Phase 4 待清退的 Extra 内部类引用/Levitite 核心特化，凡 Phase 0 本轮应删尽的项零豁免），确保门禁自身不会在 Phase 0 形成死锁且绝不允许任何新增退化。
7. [完成] **完整构建、静态门禁与冒烟收口验证**：
   - 在两仓依次执行 `.\gradlew.bat spotlessApply`、`.\gradlew.bat check`、`.\gradlew.bat verifyRelease`、`.\gradlew.bat verifyCompliance --strict` 与 `.\gradlew.bat :native_renderer:gpuTest`。
   - 启动项目内受控隔离验证与 Vulkan Validation Smoke（验证无 `PRESENT_SRC_KHR` / 跨槽竞态 Validation Error，验证 Stage 0 设置持久化与 Stage 1A COW 在瘦身清理后依然完全通过）。

## 结果

Phase 0 工程收口已完成，等待用户验收。七步范围内的分拣、正确性修复、死代码删除、门禁、构建与隔离运行验证均已闭合；Phase 1–5 未开工。

### 修复与保留边界

- FG 的深度与 UI alpha 图像按录制槽分配，实际描述符和标签均选择当前 `frameIndex`；GPU 测试覆盖三槽六图像隔离。
- 非 Swapchain 的 `PRESENT_SRC_KHR` 与 `USE_AMD` 已清零；缓冲读回按 `offset` 加边界检查，GPU 测试核验非零偏移。
- `BufferArena::Slice` 保存真实范围及租约身份；区块、BLAS 与孤儿 census 按实际切片计量，不把整页重复算到每个区块。
- `VanillaMaterialAdapter` 对非 `CompositeRenderType` 安全回退，Minecraft 初始化后的两项回退测试通过。
- 介质目录当前实际全量上传：`transportBytes=uploadedBytes=bytes`、`copiedBytes=0`；S2/S4 默认关闭，真实分段增量留待 Phase 1。
- 指定 Java/JNI/Native/Shader 空壳与 Extra 的四个 Ponder PT 文件、空 Flywheel mixin 已删除；有效外部算法包解析、计算表面反射依赖、间接派发硬件回退保留。
- Stage 0 队列静默、设置持久化、Stage 1A 光照页与调色板 COW，以及 D-015/D-022/D-024 和名称牌现行语义保留。

### 机械门禁

两仓 `check` 均接入七道门禁；主仓先发布当前 GAME 与 probe 开发构件到本机 Maven，再编译 Extra 的生产、探针和契约测试消费者。没有产品反向依赖或 API 拆分。四项新增扫描器的八项负例测试与十一项内存守卫测试通过。

| 门禁 | 本轮结果 |
| --- | --- |
| 公共 API/JNI 真实消费者 | 通过；产品 API 零调用失败，独立诊断清单双向校验 |
| 核心纯度与 Extra 内部引用 | 通过；227 条明确存量项只减不增 |
| Vulkan Spec、槽隔离与真实遥测 | 通过；五项 P0 零豁免，23 个文件/符号维度的宽屏障条目与 4 个关闭开关纳入 Phase 1 棘轮 |
| 配置、ABI 与权威文档同步 | 通过；51 项属性与 234 项 ABI 常量，内置冗余图 JSON 已删除 |
| 队列静默 | 通过；渲染模块禁止裸设备空闲等待 |
| 持久缓冲拥有权 | 通过 |
| 热路径 SPIR-V | 20 个变体校验通过，均无增长，原有 +3% 基线未调整 |

`architecture_gate_ratchet.json` 另保留 5 个 Phase 2 `WorldView` 防御性复制访问器。棘轮检查新增、数量增加、延期和已修复却未移除的条目，不允许静默扩大。

用户批准的 `diagnostic_only_api.json` 共 21 项：8 个 JNI（stencil、三项 chunk 观测、三项 line/ABI 检查、canvas 读回），11 个 Java 只读观测（BlockEntity 的五项统计、平台集成、batch 两项视图、section 数量、运行目录、loading 计数），2 个既有审计观察者注册/注销契约。每项均核对精确编译签名与真实探针或 ABI 单测，后两项仅管理诊断 sink，不修改世界或渲染状态；没有新增虚假生产消费者。

### 构建与隔离验证

- 主仓 `main-final-r9`：`check verifyRelease verifyCompliance --strict`、JNI 头对照、90 项 Native 常规测试、30 项 GPU 测试通过。GPU 测试永久开启 Khronos 与同步校验，Validation 错误直接判失败。
- 主仓 Java/Bootstrap/Probe：468 项，0 失败，2 项专用 Loading GPU 条件测试未启用；不能将条件跳过写成实机通过。
- Extra `extra-final-r5`：135 项测试、`check verifyRelease verifyCompliance --strict` 通过。
- 开发宏专用 replay 翻译单元另行编译通过，未替换最终 release DLL；不声称执行了开发 replay 全矩阵。
- 首次 Smoke 的重复 `--username` 属启动参数错误，原日志和崩溃报告已 SHA 校验归档；只在仓外启动适配脚本去重，产品构件未改。
- 安装的 1.4.341.1 校验层在 Reflex=1/0 各报告三条/一条 NV latency marker 并发告警，原始失败保留。规范允许 marker 与非销毁操作并发，参见 [Vulkan 规范](https://docs.vulkan.org/refpages/latest/refpages/source/vkSetLatencyMarkerNV.html)。进程级改用上游 1.4.370 校验层后，发现并修复了 SDK 代理启用 `low_latency2` 却漏列 `present_id` 依赖的真实违规；只补设备已支持的可选扩展，未切换 Timeline。最终恢复 Reflex=1，全部 Validation 断言保留且八窗零错误；没有修改 SDK 安装或屏蔽消息。

原始保护件快照、精确恢复授权、回收站逐文件 SHA 清单、构件身份与本轮验证日志位于 `build/phase0-foundation/` 和 `validations/conformance-takeover/result/phase0-foundation/`。原有 `build/phase1-grand-closeout/`、研究记录与模板保持不动。

### 最终隔离 Smoke 与交接

全部窗口加载同一发行 JAR，1920×1080、worker=1、三槽、FG 关闭、无 Extra/Voxy；Khronos 校验层与同步校验均有实际加载日志。写入窗调用真实选项回调与 Apply，读取窗为独立 JVM 冷启。

| 窗口 | 断言 | Validation 错误 |
| --- | --- | --- |
| `settings-persistence-write-stochastic-true-false` | 通过 | 0 |
| `settings-persistence-read-stochastic-true-false` | 通过 | 0 |
| `settings-persistence-write-blend-false-true` | 通过 | 0 |
| `settings-persistence-read-blend-false-true` | 通过 | 0 |
| `settings-persistence-write-layered-true-false` | 通过 | 0 |
| `settings-persistence-read-layered-true-false` | 通过 | 0 |
| `palette-snapshot` | 通过 | 0 |
| `media` | 通过 | 0 |

COW 窗同时执行客户端/服务端光照对照与真实 `PalettedContainer` 并发、扩容、普通深拷贝及网络读取隔离；media 按既有 20 点位判据执行。原有 `contact-faces` 探针保留，本阶段未作为阻断门禁运行。FG SDK 插帧与人工目视验收不在这些自动结果的证明范围。

本轮光照对照每侧核验 3,872 个值，调色板以四个并发读者核验 5,283,840 个单元。media 自动检查针对真实生产、法线、相机介质及 20 个视角完成；另在同一构件与配置下补跑真实截图窗，20 张 1920×1080 PNG 均可解码且与证据归档哈希一致，零 Validation 错误。完整图像保留在补图窗 `client-evidence.zip`，直接保留三张关键图；不把图片存在当作像素回归或玩家目视通过。

最终 JAR SHA-256 `b08974fa75e80007c26eeea564e9224c8e352c75afed8653ab3d8efffe1c4182`，core `c60140c49375f86037dfdb7980bc0eb9c94752582c4ee3bd56f405e320d835d8`，默认包 `9ee32f6aa07719bfbc028ce72115eea9e281fe7e708b161327589d5c7e9e19e9`；JAR 内 DLL 与保留 PDB 的 CodeView GUID/age 一致。完整文件与两仓源码身份见 `build/phase0-foundation/final-identity.json`、`source-identity.json`。

两仓最终占用：Radiance 14.54043 GiB，Extra 0.32900 GiB，合计 14.86943 GiB；仓外 4.87720 GiB。清理仅通过回收站并保留逐文件 SHA-256 清单；保留最终构件/PDB、Native 增量缓存、冻结输入与故障证据。
已结束且通过窗口的散落大文本另作无损冷归档 `build/phase0-foundation/closed-text-evidence.tar.xz`，逐文件 SHA 读回后仅回收重复散落件；`closed-text-evidence-manifest.json` 保存完整原路径、mtime 与 SHA，所有原始字节可恢复。汇总 JSON、现有冷归档、X-10/X-11 停止原件与当前运行日志保持原位。
