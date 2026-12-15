# 原生渲染组件

`components/native_renderer` 是随 `Radiance` 一同演进与发版的 C++/Vulkan/GLSL 核心产品组件，统一负责加速结构管理、世界路径追踪调度、Vulkan GUI/离屏光栅合成、重建超分后端与资源生命周期。跨语言整数常量与布局唯一定义在 `components/native_renderer/src/common/render_abi.def`。

## 架构层次与现行锚点

```text
Java 宿主胶水 & 同级公共平台 API (radiance-api)
  ↓ JNI（render_abi.def 单一事实源 + verifyJniHeaders）
SceneService（PublishedSceneSnapshot 槽位录制门禁）
  ├── 静态/动态分区 GPU 场景表 + 静态配对 Hit SBT (O(HitGroups), stride = 0)
  ├── 三通道实例与几何：Static Retained / Transient Instanced / Dynamic Batched + LodScene
  └── ChunkBuildScheduler（Arena 切片 + 桶/canonical HitGroup 分区 BLAS 压缩 + 队列 Timeline 同步 + GPU 预算闭环）
  ↓ PublishedSceneSnapshot（只读）
PathTracingModule（Built-in C++ Stage 编排器 │ ExternalAdapter v1 外部算法包）
  ↓ 输出裁剪掩码（1x1 未消费替换）+ 双附件 UI MRT + 重建后处理
FrameExecution（1-deep 异步提交与呈现重叠 + Streamline/FSR3/XeSS 后端边界）
```

现行核心中**必须永久保留的高水准基础设施**：

- **值契约与小对象克制**：`common/render_abi.def`、`core/render/view_frame.hpp`、`core/render/scene_space.hpp`、`common/final_position.hpp`、`ui_coverage.hpp`。
- **生命周期与碎片防护**：`FrameRetention`（`frameSerial` 双条件锁外安全退役）、`VMA::smallResourcePool`（`<= 256 KiB` 独立 4 MiB 池防止钉死 256 MiB 大块）、`ChunkBuildWorker::Pause` RAII 重建/卸载护栏、`World::releaseScene` 有序停机链。
- **独立远景边界**：`LodScene` + `LodFrameTables` + `WorldUBO.lodGeometry`（与 `ChunkProxy` 槽位彻底解耦，C++ 零解析 Voxy 位布局）。
- **区块后台调度**：`VmaVirtualBlock` Arena、按遍历桶和 canonical HitGroup 的静态 BLAS 拆分（确定不透明桶启用 `VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR`）、`FrameGpuBudget` 2 ms GPU 时间戳反馈限流与背压闭环。

## 已定案的底层演进架构（Phase 0–3 执行基准）

### 1. Vulkan 同步、显存安全与 Spec 绝对合规（Phase 0–1）

| 问题根源（现状实查） | 终极架构裁决 |
| --- | --- |
| 帧生成深度与界面透明度输入已按录制槽分配独立图像 | Phase 0 使用每槽 `std::vector`、绑定表与 `frameIndex` 选择，生命周期由同步空闲边界保护。 |
| 离屏图像使用附件、采样、传输或 `GENERAL` 布局，厂商宏已移除 | Phase 0 仅允许实际 Swapchain 图像进入 `PRESENT_SRC_KHR`，由零豁免 Spec 门禁守卫。 |
| 可选 SDK 代理会启用 `VK_NV_low_latency2` | 平台可选扩展表同时登记受设备支持的 `VK_KHR_present_id` 依赖；低延迟仍可选，核心 Timeline 已在 Phase 1 无条件启用。 |
| 缓冲区读回已按实际 `offset` 拷贝；默认 staging 已改为每队列暂存环 | Phase 0 修复偏移与边界检查；Phase 1 使用每队列 32 MiB Ring Staging，按实际提交完成回收，溢出和读回保留独立分配。 |
| `BufferArena::Slice` 保存真实范围与切片拥有者身份 | Phase 0 的 census、场景元数据及在途孤儿审计按切片/BLAS 实际字节数计量，同一背板的不同切片不互相遮蔽。 |
| `Device` 仅在可选原生低延迟路径开启时才启用核心 Vulkan 1.2 `timelineSemaphore`，迫使 Chunk 队列每批新建 binary `VkSemaphore` 并让 `ChunkBuildWorker` 每 1 ms 忙轮询；单队列 GPU 被禁用 BLAS 压缩 | **Phase 1 根治**：无条件启用核心 `timelineSemaphore`；Chunk 后台队列以单调 timeline 值信号通知主队列（清零 per-batch binary semaphore 创建与 1 ms 轮询）；解耦 BLAS 压缩与 `useSecondaryQueue_`，单队列 GPU 在帧尾按 `FrameGpuBudget` 预算完成压缩以保留 40–50% 显存节省。 |
| 热路径遍布 `VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT` 重屏障；`WorldResources::transition` 每阶段堆分配 `std::unordered_map` | **Phase 1 根治**：将 `WorldResources::transition` 改为栈上固定 `std::array` + 精确前驱/后继阶段掩码辅助器，清理 `WorldResources`、`DlssFrameGeneration`、`DLSSModule`、`recordPresentCopy` 中的全管线停顿屏障。 |

Swapchain 首次布局转换即使丢弃旧内容，也必须衔接 acquire 信号量的 transfer 等待阶段。记录器以共享阶段常量登记已获取图像的前驱访问；门禁同时校验等待点与记录点，真实 WSI GPU 用例覆盖双提交与重复呈现，不引入全管线屏障。

### 2. 场景表分区、静态配对 Hit SBT 与原点吸附（Phase 1）

每个视图由 SceneService 管理场景准备和在途帧槽。区块、分区与光源在同一发布边界取快照，后续准备只读已发布数据。SceneMetadataLayout 依据实例和几何分区生成六列地址及历史的布局，上传代码独立负责设备表复用、拷贝和屏障。空表也会使上次发布的列目录失效，避免缩到零再增长时沿用旧地址。

默认管线从分区直接取得命中组。外部包和单次场景捕获需要按名称映射，复用同一份紧凑几何顺序。冻结文件中的阴影行只在序列化时生成。

1. **静态置前、动态置后分区场景表**：设备常驻场景表固定划为静态区间 `[0, StaticCap)` 与动态区间 `[StaticCap, ...)`。动态实体数量任意增减不再引起静态区块索引与 `blasOffsets` 偏移漂移，彻底消除整表缀尾 GPU 拷贝与 `std::map` 重排，只对脏页执行 Ring Staging 分段上传。
2. **静态配对 Hit SBT（$O(\text{HitGroups})$ 常量级，每帧零上传）**：
   - 合并 `PrimaryHitStage` 中 17 个完全相同的 `priority_outline_*` HitGroup（并移出硬编码的 `"simulated:lock"`）、6 个相同文本组与 6 个相同 `transparent_only` 组，内置固定为 **12 类**；外部包保留自己的命名程序映射。
   - SBT 表组织为固定 $M$ 对 `[shadow_k, hitGroup_k]`（共 $2M$ 条记录、约 1–2 KiB，随管线构建**一次性静态上传**，运行期零拷贝零重传）。
   - TLAS 每个实例的 `instanceShaderBindingTableRecordOffset = 2 * hitGroupIndex`；所有阴影射线维持 `(offset = 0, stride = 0)`，**所有成像/次级/引导/优先级射线统一切换为 `(offset = 1, stride = 0)`**。
   - **架构不变量（单一 BLAS 单一 HitGroup）**：同一个 BLAS 内所有子几何统一使用同一个 HitGroup；多材质区块 BLAS 仍继续通过 `gl_GeometryIndexEXT` 查询设备常驻表 `blasOffsets[gl_InstanceCustomIndexEXT] + gl_GeometryIndexEXT`；若极少数实体/模型包含不同 HitGroup，则在构建期按 HitGroup 拆分 BLAS。
3. **256 格区块原点吸附 + S4 GPU 静态装配永久转正**：
   - 采用每移动 256 格才切换一次区域浮点参考原点，将相机局部偏移存入 `WorldUBO`。常规漫游帧中全部已发布静态区块的 `VkAccelerationStructureInstanceKHR` 矩阵逐字节保持不变；将 `RADIANCE_S4_STATIC_ASSEMBLY` 转正为默认唯一实现并删除旧 CPU 静态矩阵循环回退。
   - 为 `S2` 介质接触目录实现基于提交 `VkBufferCopy` 列表的真实分段增量上传，遥测字节数严格由实际提交的拷贝描述符累加，删除虚假遥测。
4. **统一持久实例引擎 + 瞬态/合批双流**：合并重复的 `InstanceScene`（Flywheel）与 `RigidSceneNative` 为单一 Native 持久实例引擎（消除 Flywheel 每帧新建 `std::vector` + 272B 全量解包 + `std::stable_sort`）；瞬态实例流与动态合批棱柱/粒子 BLAS 流留待 Phase 2；Phase 1 补齐 `ChunkProxy.relocateBatch(long[])` 批量 JNI；将 `render_framework.cpp` 中每帧深拷贝整棵 `Spaces` 空间树改为不可变写时复制快照 `shared_ptr<const SpacesState>`。

### 3. RT 管线整合、重建器门控与 UI MRT（Phase 1–3）

1. **驱动约束感知的 RT 管线整合（Phase 3）**：
   - 当前 Default 的主次分离要求分阶段引导生效。次级光线也会从表面种子读取入射介质与分裂起点。每个内部像素为种子和引导队列分别预留 112 与 12 字节，独立次级队列另需 64 字节。关闭光学引导或选择直接混合都会切换到合并追踪。比较开销时检查进图后的 `imaging` 日志，设备 SER 级别相同也可能走不同的追踪流程。
   - 实证确认 `optical_guides_stage.cpp` 存在 NVIDIA `621.x` 驱动稳定性约束：`OpReorderThreadWithHitObjectNV` (SER) 与完整 `!VPT_SECONDARY_ONLY` 的 `default.rchit` 同管线组合会引发驱动崩溃，而 `VPT_GUIDE_HIT_ONLY` 的 `optical_guides.rgen` 在 SER 下亦会异常。
   - 因此，整合 `coverage_surface` / `coverage_background` 等管线时**严禁重新把逻辑塞回主/次级 raygen 造成寄存器与 SPIR-V 膨胀**；改采用**共享同一 HitGroup 集合的单一 `VkPipeline` + 多条 RayGen SBT 记录**（例如 `secondary_path` 与 `coverage_background` 共用同一个 `VPT_SECONDARY_ONLY` + SER `VkPipeline`，`primary_hit` 与 `coverage_surface` 共用非 SER 完整 Hit `VkPipeline`），同时压低管线数量、显存与 SBT 维护成本，并持续受 20 变体 3% 热路径 SPIR-V 体积门禁守卫。
2. **NRD / DLSS / Snapshot（Phase 1 已实现，终局运行验证中）**：
   - NRD 从已有透射引导做分块 GPU 归约，统计有效透射像素；光学候选队列计数不冒充有效透射计数。设备本地计数通过间接调度关闭零透射帧的第二次 `prepare` 与 `REBLUR_SPECULAR` 工作。完成帧槽只回读 4 字节，以延迟创建第二套全分辨率输入、输出和历史；创建前保留原始透射颜色。首次使用后保留资源至管线销毁，避免反复分配。
   - GPU 透射重新活跃时按当前 NRD SPIR-V 反射得到的字段偏移，应用与 REBLUR 公开重置模式一致的四项历史参数；连续活跃帧正常累积。主视角、前一帧视角和天空参数统一读取当前 `PublishedSceneSnapshot`。
   - DLSS 将 `firstHitDepth`、`motionVector`、`normalRoughness` 三项引导上采样合并为一次调度，图像描述符仅在资源绑定时更新。FSR3/XeSS 的独立消费者继续使用对应单项着色器，共用滤波实现。
3. **UI MRT 双附件与帧重叠（Phase 1 已实现，实际 FG 待人工验收）**：
   - GUI 角色与 `ScreenEffects` 的生成查询、提交走 `producerOverlay`，使用显式帧槽的覆盖命令和 uniform；菜单模糊由同一 `ScreenEffects` 路径提交。
   - UI 通过 `hasHudlessTarget` 能力状态选择双颜色附件单 RenderPass；`overlayColor` 与 `hudlessColor` 共享深度附件，分别设置混合方程和颜色写入掩码。普通 HUD 不写入无 HUD 附件，支持的背景混合同时作用于两附件；已移除镜像绘制、镜像深度拷贝和成员指针递归替换。
   - 无 HUD 目标按需创建，UI 与通用重建路径不引入 Streamline 类型。实际 FG 的捕获和 SDK 资源声明仍只在既有 FG 边界中完成。
   - 每槽的临时覆盖缓冲按编号保留到槽复用。录制时只上传当段新增的载荷。离屏读回后可以继续引用先前编号，已消费的暂存范围不再上传。重复读回与异常恢复由 `frame-execution` 核对。

### 4. 重建后端与 Windows Streamline 集成

- **公开版默认后端与运行时解耦**：Native 后端通过清晰的重建/插帧能力接口隔离实现，确保缺失 NVIDIA 运行时、非 NVIDIA GPU 或公开版无 DLL 包装时自然采用 `FSR3` / `XeSS` / 内置原生抗锯齿与降噪路径启动，不强制要求 Streamline 初始化成功才能运行。
- Windows 以 Streamline 统一接入 DLSS SR、RR、FG 与 Reflex。按[当前 SDK 对应的 NVIDIA 指南](../reference/dependency-rendering.md)逐项核对 Vulkan 初始化、设备功能支持、帧标识、资源状态与生命周期、功能调用顺序和呈现时序。通用渲染路径继续向各后端提供所需的帧数据。

## 开发者构建与验证命令

本组件构建规则、Submodule、`hot_path_spirv_baseline.json` 守卫与静态安全检查命令见[构建与本地验证](../development/procedure-build.md)。

```powershell
.\gradlew.bat :native_renderer:check
.\gradlew.bat :native_renderer:gpuTest
.\gradlew.bat :version:1.21.1-neoforge:verifyJniHeaders
```

## 当前跨语言字节数与版本基线

下表核对当前源码事实，由 `verify_config_and_doc_sync.py` 逐项守卫；后续阶段设计不改变本表的当前默认值。

全部 ABI 常量的数值摘要由门禁核对；表格列出尺寸与版本，位标记及偏移同样受摘要约束。

<!-- radiance-abi-sha256: 2bb23dd48741079a8ef17a0bb287bf9e5e1f7857b65ee3f8fa84e3eb97b45b3d -->

<!-- radiance-abi-facts -->

| 标识                          | 值    |
| ----------------------------- | ----- |
| `LOD_INPUT_VERSION`           | `2`   |
| `EFFECT_PLAN_VERSION`         | `1`   |
| `LOD_QUAD_BYTES`              | `16`  |
| `LOD_MODEL_BYTES`             | `224` |
| `PLATFORM_API_VERSION`        | `16`  |
| `CANONICAL_INSTANCE_VERSION`  | `1`   |
| `CANONICAL_INSTANCE_BYTES`    | `272` |
| `BOUND_INSTANCE_HEADER_BYTES` | `32`  |
| `PBR_CANONICAL_BYTES`         | `128` |
| `PBR_COMPACT_BYTES`           | `100` |
| `POSITION_VERTEX_BYTES`       | `16`  |
| `MATERIAL_VERTEX_BYTES`       | `80`  |
| `LINE_VERSION`                | `1`   |
| `LINE_STYLE_BYTES`            | `64`  |
| `LINE_VERTEX_BYTES`           | `72`  |
| `SOURCE_CANONICAL_VERSION`    | `0`   |
| `SOURCE_COMPACT_VERSION`      | `1`   |
| `ENTITY_INPUT_VERSION`        | `3`   |
| `RIGID_INPUT_VERSION`         | `5`   |
| `RIGID_RECORD_BYTES`          | `216` |
| `RIGID_BINDING_VERSION`       | `2`   |
| `RIGID_BINDING_BYTES`         | `80`  |
| `WORLD_UNIFORM_WIRE_BYTES`    | `704` |
| `WORLD_UNIFORM_BYTES`         | `736` |

<!-- /radiance-abi-facts -->
