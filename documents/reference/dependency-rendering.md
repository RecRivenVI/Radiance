# 渲染与兼容依赖

Minecraft 与加载器组合当前基准为 `1.21.1-neoforge`，Target 依赖的唯一版本事实源是 [target.properties](../../versions/1.21.1-neoforge/target.properties)，公共 Java 库与工具链定义在 [libs.versions.toml](../../gradle/libs.versions.toml)。长期生态隔离策略、发版标准与反腐化门禁见 [第三方生态、隔离与发版规范](../design/architecture-third_party_ecosystem.md)。

## 本体与 Extra 依赖边界

1. 配套开发使用本地 Maven 发布的 `radiance-api`、`Radiance-game` 宿主分类、`Radiance-probe` 与同源访问配置。运行时使用实际发行包。依赖方向和残余桥接见[生态边界](../design/architecture-third_party_ecosystem.md)。
2. **版本同步管理**：联调期通过本地覆盖消费最新里程碑产物，仅在阶段冻结时更新 `../Radiance-Extra/inputs.toml` 的权威单条哈希，停止为同一版本累计数十条迭代 SHA-256。

## 兼容范围与证明方式

本节区分第三方兼容模组、运行库依赖与公开发版边界。过去将所有可选第三方模组死锁在单一补丁版本 `[x.y.z]` 与 `.class` 逐类 SHA-256 的做法已在 [渲染架构宪法](../design/principle-rendering_constitution.md) 中废止：

| 依赖类别 | 现行固定来源 | 终极架构准入与兼容策略 |
| --- | --- | --- |
| NeoForge / Java / Minecraft | `loader_version`、`loader_minimum`、`java_version` | 严格从 `target.properties` 与 `gradle.properties` 取值，支持在合法区间内向上升级与后续跨 MC 1.21.2+ `EntityRenderState` 演进。 |
| Create / Flywheel / Ponder / Sable / Simulated / Aeronautics | 由 `../Radiance-Extra/` `inputs.toml` 与 `target.properties` 定义（不进入本体依赖） | Phase 2–4 从单补丁死锁 `[x.y.z]` 放宽为语义化**次版本兼容区间**；启动期 `ExtraFamilyPreflight` 由 `@Mixin` 自动生成全目标类/方法清单校验，纯 `@Accessor`/`@Invoker` 由 ASM 自动放行，未识别变体局部优雅降级。 |
| Veil (Quasar / Necromancer) | 随 Sable 内嵌版本 | Veil 收缩为面向显式必需着色器的原生替代 / AST 转换；**正式确认不支持 Quasar 与 Necromancer**（仅保留防卸载崩溃安全桩）。 |
| Voxy | Extra `inputs.toml` 独立构建登记（不混入日常基准） | 保留清晰 `LodScene` 边界，并发重构与远景灯光闭合排在独立 **Phase 5 专项**（[Voxy 后端设计](../design/architecture-voxy_pt_backend.md)）。 |
| SnakeYAML / ASM / Gson | `gradle/libs.versions.toml` | 分别服务配置读取与零类加载字节码预检/CI 门禁。 |
| 本地测试输入与 Aftermath | `inputs.toml`（路径只写 `local.toml`） | `newport_city_snapshot`、`epicsawrunner_city_original`、`prism_*`、`nsight_aftermath_sdk` 仅供本地受控验证与诊断，绝不进入产品发行 JAR。光学画质夹具使用 `prism_optics_20261212` 中只读冻结的画面配置和 SPBR Legacy 261207。 |

## 原生运行库与公开发版策略

原生子模块提交固定于 [.gitmodules](../../.gitmodules)，Streamline 与 FidelityFX 下载核验分别集中在 `components/native_renderer/cmake/Streamline.cmake` 与 `FidelityFX.cmake`：

1. **公开二进制默认合法发行策略**：公开正式发行包（`publicDistributionJar`）**默认内置可合法自由分发的开放后端**（Vulkan 路径追踪核心 + 官方 `FSR3` / `XeSS` / 原生降噪路径，使用 Khronos `SPIRV-Reflect` 与 `FidelityFX SSSR` Sobol 表），**严禁捆绑未经分发批准的 NVIDIA Streamline / DLSS 闭源 DLL**。
2. **可选 NVIDIA 运行时动态探测**：Streamline / DLSS / RR / FG 均保持运行时动态加载边界；本地授权验证包或用户侧合法运行时就位时自动激活，缺失或硬件不支持时平滑回退至默认后端，零崩溃风险。第三方运行库法律审阅边界仍保留在 [第三方原生运行库审查](../research/audit-third_party_runtime.md)。
3. **Windows NVIDIA 功能集成**。使用 [Streamline.cmake](../../components/native_renderer/cmake/Streamline.cmake) 锁定的 SDK。开发与验收遵循同版本的 [NVIDIA Streamline 编程指南](https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/docs/ProgrammingGuide.md)及各功能指南，包括 [DLSS SR](https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/docs/ProgrammingGuideDLSS.md)、[RR](https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/docs/ProgrammingGuideDLSS_RR.md)、[FG](https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/docs/ProgrammingGuideDLSS_G.md) 和 [Reflex](https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/docs/ProgrammingGuideReflex.md)。升级 SDK 时同步核对各指南及其 Vulkan 要求。Linux 运行库方案见[项目路线图](../project/roadmap-radiance.md)。
4. **多平台与工具链**：CMake 依赖 `VULKAN_SDK`（含 `glslc`、`spirv-val`、`NRD` 用 `DXC`），由 [构建与本地验证](../development/procedure-build.md) 与 [构建工具依赖](dependency-build_tools.md) 统一规范。
