# 第三方生态、隔离与发版规范

本文确立 `Radiance` 与同级配套仓 `../Radiance-Extra/` 之间的硬性编译与工程边界、各第三方模组家族的终极架构定案、面向真实玩家与公开发版的工程最低标准，以及防止后续开发迭代重蹈覆辙的 **7 道机械反腐化 CI 门禁**。

## 同级独立仓与编译边界

按仓库规范（`L-01`、`L-06`、`X-13`），`Radiance` 与 `../Radiance-Extra/` 继续保持同级独立双仓与独立发行 JAR（确保纯原版用户完全不携带第三方适配器与兼容 Mixin），但必须用**硬工程隔离彻底终结“分布式单体”**：

1. 主仓发布 `radiance-api` 供编译。纯协议来自 `components/render_api`，游戏入口来自 `com.radiance.api`。运行时只装配套的发行包。见[公共 API](../reference/api-render_platform.md)。
2. 配套仓用 `verifyPublicAdapters` 移除宿主类路径后重新编译非桥接源码。少量 Veil 桥接目前仍需单独的 `Radiance-game` 宿主分类构件。验证用的游戏访问转换配置独立发布。保留的内部引用受[依赖棘轮](../../components/render_diagnostics/benchmark/architecture_gate_ratchet.json)限制，最终目标是清除此编译依赖。
3. 发行验证以配套仓登记的当前主包 SHA-256 为准，本地覆盖不替代冻结包验证。
4. **公共兼容性准入**：
   - Phase 2–4 将 `Radiance-Extra` 的 `neoforge.mods.toml` 可选模组范围从单补丁锁死 `[x.y.z]` 放宽为语义化**次版本兼容区间**（如 `[6.0,6.1)`）；
   - `ExtraMixinPlugin` 彻底废除 `SimulatedDiagramModelCacheAccessor.class` 自校验及 24 条 `.class` 级脆弱 SHA-256；由 `ExtraFamilyPreflight` 在构建期从所有 `@Mixin` 注解**自动提取全量目标类与方法描述符**执行零类加载预检（取代人工手选 1–3 个金丝雀类），并配合纯 `@Accessor` ASM 自动放行与局部降级策略，做到面对真实整合包开箱可用。

## 第三方模组家族终极定案

核心原则：**`Radiance` 核心仓库 Java / C++ / GLSL 严禁出现任何第三方模组 ID 或单模组专有数据布局（零硬编码如 `"simulated:lock"` 或 `"contacts"`/`"noise"`/`"field"`）**。

| 模组家族 | 终极架构定案（Phase 0 / Phase 4 分步落实） | 明确的删除/重构动作与性能收益 |
| --- | --- | --- |
| **Create / Flywheel** | 保留持久后端，在 Native 侧并入统一持久实例引擎（通过 `PersistentInstanceScene` + `RenderSpace` 消费）。对未知附属模组注册的自定义 `InstanceType` 或自定义光影着色器，通过返回 `supportsVisualization = false` 或安全降级为原版捕获平滑处理，**严禁抛出 `UnsupportedOperationException` 导致玩家客户端崩溃**；在解码器使用复用 scratch 缓冲消除脏实例分配。 | 删除空壳 `FlywheelVisualizationManagerMixins`；消除 Flywheel 每帧全量新建向量与 `std::stable_sort`。 |
| **Catnip / Outliner / Ponder** | 保留 `TemplateMesh` 直交与 Ponder Vulkan 离屏光栅（明确不恢复 Ponder PT）。所有 Outliner 轮廓（含动态动画 `ChasingAABBOutline`、`BlockClusterOutline` 与淡出轮廓）统一进入免锁 `DynamicBatchStream` 瞬态合批线/面流；`GhostBlocks` 与 `Outliner` 增加 `O(1)` 空世界早退。 | **Phase 0 立即删除 4 个 373 行已归档 Ponder PT 死文件**；Phase 2–4 废除 `OutlinerPublications` 每框每帧 5 把全局 `synchronized` 锁及 3 条 Catnip SHA-256。 |
| **Sable** | 保留 `RenderSpace`、`SectionScene`、`SectionHandoff` 与 `WaterVolume`（作为公共 API 一等公民与主世界同级调度）。`SableSingleModel` 改为由区块/情节变动事件触发脏标记（停止静置时每帧分配包装器/流/集合与键轮询）；`Entry.update()` 复用 scratch 对象且非交接时跳过 8 角点包围盒循环；去掉 `ModList.isLoaded` 热路径重复查询；消除 `SableBufferBridge` 的整份堆 `byte[]` CPU 镜像与零散 `memAlloc` 拷贝。 | 彻底清除空世界与多子世界巡航时的冗余 GC 压力，并打通统一公共 API 消费。 |
| **Simulated End Sea（保观感重构）** | **完整保留当前 48 层视差、配色层次、实心几何遮挡与阴影观感，零观感降级**。在 Radiance 核心用零模组语义的通用 **`AnalyticalLayeredVolume`** 原语取代当前专有接口；Extra 端将注入 TLAS 的 **48 张全屏重叠巨大透明面片**合并为 **1 个包围盒/顶面片**，在 `layered_surface` 命中着色器内于射线区间 `[tEnter, min(tExit, tSolid)]` 解析步进全部 48 个等距虚拟水平层（提前至 `throughput < 1e-3` 终止）；阴影高度图从主线程同步 `SectionCompiler.compile()` 改由 MC 现成 `Heightmap.Types.MOTION_BLOCKING` + 子世界占用在后台增量生成。 | 射线与透明 TLAS 相交次数从 **48 次骤降至 1 次**，彻底解决放大近看 End Sea 掉帧，同时消除主线程区块同步重编译尖刺。 |
| **Aeronautics Levitite（保观感重构与窄接口解耦）** | **完整保留 3D 波动重影、速度驱动 HSV 闪烁与方块接触消融观感，零观感降级**。将核心侧带 `contacts`/`noise`/`field` 硬编码的 `ComputedSurface` 与 `5×5` `quadColourField` 重构为完全与模组无关的通用 **`ComputeGeometryPipeline`**（任意声明的只读 SSBO/采样器绑定 → 通用 Compute Shader → 动态 BLAS/场纹理）。在 Extra 内部完成全部性能手术：① 将 `LevititeContacts` 体素扫描迁出主渲染线程到后台工作线程异步更新，迟滞缓冲带从 ~2 格扩大至 **8–16 格**，跳过全空气区段，并对超大旋转体启用**围绕晶体核心的滑动窗口限幅**（根治超过 200 万格直接抛 `IllegalStateException` 崩客户端问题），空世界用 `fastutil` 原始长整型零装箱早退；② 拆解 `levitite.comp`：主体闪烁改为 **`local_size_x = 32` 消除 61% 线程空转**，静止状态下 (`fullness == 0`) 直接跳过动态重影 Compute 与动态 BLAS 构建，并在 `clearance()` 3×3×3 循环前增加粗粒占用位掩码跳过与自适应 `2×2` / `4×4` 细分。 | 保留全套高端特效表现，同时消除主线程卡顿、200 万格硬崩溃与 61% GPU 算力空转，并让核心代码 100% 脱离 Aeronautics 耦合。 |
| **Veil** | **诚实收口并正式下架 Quasar（0 行）与 Necromancer（仅 24 行防崩）支持宣称**（保留极简 `glDeleteBuffers` 防崩溃安全桩）。大幅精简 6,169 行臃肿的正则 GLSL OpenGL 模拟层，将其收缩为仅覆盖 Simulated 图解、弹簧/激光/绳索等实际所需少数着色器的**显式原生替代 / 已有 Veil `GlslParser` AST 转换层**，删除 3,000+ 行脆弱正则重写与冗余 FBO/VAO 模拟代码及多处强行擦除自身方法的 Mixin 黑客逻辑。 | 终结 1/3 Extra 仓库只服务 ~6 个着色器的畸形比重，显著降低跨 Veil 版本崩溃面。 |
| **Voxy** | 保持 `LodScene` + 16B 紧凑面清晰架构，**维持 Phase 5 独立后置专项不变**（不提前混入 Phases 0–4）。按[Voxy 专用路径追踪后端设计](architecture-voxy_pt_backend.md)预先固化的并发方案，待核心与其余家族全部稳定后集中释放高视距远景性能。 | 隔离风险，防止在核心基线未稳前污染内存与性能归因。 |

## 公开发版就绪标准（面向真实玩家、跨硬件与长期运行）

1. **公开发行与可选运行库**
   - `publicDistributionJar`（公开正式包）**绝不内嵌未经分发许可的闭源 NVIDIA 运行库 DLL**；
   - 默认开箱即用可合法自由分发的后端组合（Vulkan 路径追踪核心 + `FSR3` / `XeSS` / 原生原生时间累积与降噪）；Streamline/DLSS/RR/FG 严格采用运行时动态探测（本地开发环境或后续独立授权包/扩展就位即自动解锁）；
   - Windows 的 NVIDIA 功能按 [Streamline 集成要求](../reference/dependency-rendering.md)开发。公开包的分发范围与运行时功能支持分别核验。
2. **全硬件与任意整合包鲁棒性**：
   - 覆盖 NVIDIA RTX、AMD RDNA2+、Intel Arc 及仅暴露单一队列族的 Vulkan 硬件（保证单队列 GPU 同样享有预算内 BLAS 压缩）；面对不支持光追扩展或驱动过旧的环境，在启动阶段弹出友好的中文/英文定位提示而非黑屏或静默崩溃；
   - 兼容任意包含常见优化/辅助模组（如给原版类添加 `@Accessor`、监听 `RenderNameTagEvent`、注册自定义 `ShaderStateShard`、添加 Create 附属视觉类型）的常规玩家整合包，保证局部降级不停机、加速不全局熔断。
3. **功能与稳定性底线**：
   - 全部视频、光路、半透明、深层世界空间近似与预设选项 100% 持久化冷启一致；
   - 活跃加载期高频切换开关/升频器/重载资源包 0 GPU TDR、0 Vulkan Validation Error；
   - 默认推荐预设下 2K 稳态与快飞 P99 收敛平滑，[原版意图对照独立审查](../development/testing-original_intent_audit.md)发现的偏差已完成用户复认闭合。

## 7 道机械反腐化 CI 门禁（防 AI 多代开发退化防线）

为杜绝后续迭代再次堆回零调用空壳、伪增量统计、Spec 违规和文档漂移，将以下 **7 道自动化检查永久接入两仓 `check` 任务链**（任何新增违规直接导致构建失败）：

| 门禁脚本（工具位置） | 机械拦截规则 | Phase 0 防自锁策略（严格“只减不增”棘轮） |
| --- | --- | --- |
| 1. **`verify_hot_path_spirv.py`** (`native_renderer/tests`) | 校验内置默认包 20 个热点着色器变体的 `spirv-val` 合规性与 +3% 体积预算上限。 | 已内置并即刻保持永久生效，Phase 3 合并管线时只允许显式论证收益后更新基线。 |
| 2. **`verify_queue_quiescence.py`** (`native_renderer/tools`) | 校验重建/卸载/资源更新链路的队列静默护栏与热路径无裸 `vkDeviceWaitIdle`。 | 已有脚本直接永久生效，零豁免。 |
| 3. **`verify_persistent_buffer_ownership.py`** (`native_renderer/tools`) | 校验持久映射缓冲、Slot 生命周期隔离与释放所有权安全边界。 | 已有脚本直接永久生效，零豁免。 |
| 4. **`verify_no_dead_public_api.py`** (`render_diagnostics`, Phase 0 新增) | 扫描两仓公共 API（`api.render` / `render_api`）全部 `public` 成员与全部 JNI 函数，跨 `Radiance` + `Extra` 的 `src/main` 检查真实生产调用数（**严格排除 `src/test` 与 `src/probe`**）；调用数为 `0` 即构建失败。 | Phase 0 清理完成后应直接实现 0 豁免；若极少数接口明确排期至 Phase 2–4 接线，仅允许登记于受控 JSON **“只减不增棘轮清单”**——清单外任何新增零调用直接失败，已被接管或删除但未从清单剔除同样失败！ |
| 5. **`verify_core_purity.py`** (`render_diagnostics`, Phase 0 新增) | 扫描 `Radiance` 核心 Java / C++ / GLSL，全面封杀第三方模组 ID 或专有符号（`simulated:`、`aeronautics`、`levitite`、`flywheel`、`sable`、`veil` 等）及 `Radiance-Extra` 对 `com.radiance.client.*` 等内部包的越界引用。 | 排期在 Phase 1 / Phase 4 才迁出的存量条目（如 `"simulated:lock"`、`ComputedSurface`、Extra 内部类旧引用）暂入棘轮清单；**任何新引入的跨域污染立即阻断失败，Phase 4 结束时棘轮清零废除**。 |
| 6. **`verify_vulkan_spec_hygiene.py`** (`native_renderer/tools`, Phase 0 新增) | 静态扫描 C++ 渲染器，禁止：① 对非 Swapchain 图像转换 `VK_IMAGE_LAYOUT_PRESENT_SRC_KHR` 或新增 `#ifdef USE_AMD`；② 在热路径（`world_pipeline/`、`render/modules/`）新增 `ALL_COMMANDS_BIT` 全管线停顿屏障；③ `eValidUntilPresent` 绑定非 `slots` 数组化的单实例图像；④ 默认关闭且无阶段登记的 `RADIANCE_*` 幽灵开关或忽略 `dirty` 参数的伪增量统计。 | `PRESENT_SRC_KHR` / `#ifdef USE_AMD` / `eValidUntilPresent` / S2 假遥测在 Phase 0 当场清零（**零豁免**）；存量热路径 `ALL_COMMANDS_BIT` 与 S4 默认开关通过 Phase 1 棘轮在 Phase 1 结束前清零。 |
| 7. **`verify_config_and_doc_sync.py`** (`render_diagnostics`, Phase 0 新增) | 机械比对 `render_abi.def` 字节数与版本、内置 `default/configs.json` 属性默认值与精炼权威文档（[渲染语义](architecture-rendering_semantics.md)、[原生组件](architecture-native_renderer.md)）一致，且禁止在内置包中再出现未被 C++ 执行的冗余图声明或过期计划条目；配合 `rumdl` 与全仓链接/锚点检查保障文档与代码永不分裂。 | Phase 0 上线即全量生效，**零豁免**。 |
