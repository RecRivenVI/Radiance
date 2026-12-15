# 渲染语义、管线与界面体系

本文是 `Radiance` 渲染物理语义、世界路径追踪管线、外部算法包契约与全屏/GUI 渲染体系的唯一权威设计文档，统一并取代此前分散在旧 `adr-1..6`、`adr-15` 与多份 `mechanism-*.md` 中的设计说明。

## 核心渲染语义合同

### 可见性与查询状态机

世界内几何必须显式区分成像与传光责任，禁止通过修改材质透明度或粗暴使用 `bounce == 0` 代替查询身份：

1. **连续查询分类（`common/query_policy.hpp`）**：保留 `queryDirect`（直接成像，仅在连续镜面折射 `lobe == 2u` 上延续）、`queryTransport`（反射、漫反射与 SHARC 缓存更新）及 `queryPriority`（置顶优先级叠层）三态状态机。
2. **第一人称物理一致性**：
   - 第一人称自身玩家模型与衍生轮廓在直接成像与 `priority` 掩码下隐藏（仅当灵魂出窍或睡眠脱离相机时显现），但仍完整参与 `queryTransport` 与阴影遮挡。
   - 第一人称手部及手持物仅在主视觉位置使用 `queryReceiveOnly` 接收环境与光源照明，不向世界其他表面投射阴影、反射或写入 SHARC 缓存。
3. **单向表面与薄片配对**：`acceptsMaterialFace` 仅在直接成像下按原始单向剔除面规则裁剪，`queryTransport` 下全部转为双面响应；介质薄片（玻璃窗格等）在 `Entity` / `Chunk` 构建阶段完成配对并标记同材质孪生归属，消除虚假双面空气夹层。
4. **全水面与介质统一起点偏移（Phase 0/1 修正）**：`default.rchit` 必须对**所有**水面与介质出射表面统一调用 `offsetQueryOrigin`，取消当前仅对近水平真实波浪水面调用、普通原版水面仍硬编码 `+ 0.0002` 的分裂分支，并移除无任何读者的 `rayStoreAux` / `rayLoadAux`。
5. **船体排水**。原版渲染器决定是否发出 `BOAT_WATER_MASK`。捕获后在创建底层加速结构前分出控制几何，按本帧位置和空间变换生成水面排除体积，供 `waterExclusion` 查询。排水控制面不占可见实例。不能据此推断任意倾斜的自定义船体已通过目视验证。
6. **置顶优先级几何单次直通着色（Phase 2/3 修正）**：名称牌、实线框与高亮轮廓经独立的 `priority` 通道渲染，统一改为**单次直接读取贴图/自发光颜色合成**，不再为每一层置顶文字或线框重复追两遍光线并运行完整多跳路径追踪。

### 材质、发光、线条与重合表面层

| 子域 | 现行实现基线与待修正问题 | 终极权威方案 |
| --- | --- | --- |
| **世界表面材质** (`SurfaceMaterial`, `SourceAlpha`) | Java 入口剥离光栅 AO、固定面向明暗与 lightmap 预调制；支持 `ALPHA_OPAQUE`、`ALPHA_CUTOUT`、`ALPHA_COVERAGE`、`ALPHA_TRANSMISSION` 及 7 种丢弃阶段。`MaterialFaces.captureSnapshot` 仍对未声明厂商的批次调用真实 GL `setupRenderState/clearRenderState`；`VanillaMaterialAdapter` 存在非 `CompositeRenderType` 强转风险。 | 正式否决旧 `adr-5` 未知程序全面拒收提案。Phase 0 立刻补齐 `instanceof RenderType.CompositeRenderType` 防护；Phase 2 将 `MaterialFaces` 升级为直接读取不可变 `RenderStateShard` 状态字段推导默认材质与面规则，仅对真实定制动态 shard 保留回退，彻底清零热路径 GL 状态备份与 JNI FBO 往返。 |
| **物理全亮发光与量纲** (原 `adr-6`) | 世界内全亮几何（眼睛、信标、闪电、能量层、发光线）已参与次级光线与 SHARC；但 `albedoEmission` (1×) 与 PBR `mat.emission` (默认 16×) 存在量纲割裂，且小面积全亮体全靠盲撞采样，第一人称手部交点文档长期悬空。 | 正式闭环规则：**① 手部永久只收不投**（手持照明由玩家世界空间光源承载）；**② 世界边界发光归属（`D-022`）标为 `[待定]`**（Phase 0–2 暂保持现行代码行为不动，留待独立审查看图拍板）；**③ 在 Phase 3 统一校准 `albedoEmission` 与 PBR `mat.emission` 物理辐射量纲**，并让高频世界线照明语义归口清晰（`Entity` 普通线默认受光，调试/选框按规则显式发光）。 |
| **世界几何化线条** | 默认 `OPAQUE`，保留源 RGBA，可选 `SOURCE_ALPHA`。双端透明时断线。每个端点记录一次，按布局和目标组织批次。 | `F3+B` 的兼容轮廓分组，视线、眼高、区块线与空间归属仍需独立核验。 |
| **重合表面层与眼睛合成** | `surface_layers` 按有向三角形建立临时索引。覆盖层可与加法眼睛共存，保留提交顺序和遮挡。反向面、不同 UV 或不匹配的颜色不能强行合并。 | 这一步只改 CPU 归组和实体输入，GPU 的 Any-Hit 与 Closest-Hit 仍各自判定。跨阶段复用遮挡判定留待实测。 |
| **最终位置与图元历史** | 共享头文件 `common/final_position.hpp` 统一 CPU/GPU 法线偏移公式；`samePrimitiveHistory` 在 4 处现役着色器核验三角形身份（原 8 处说法已随第二套 PT 退役失效）。 | 保持单一共享头与 `samePrimitiveHistory` 历史合同；清理所有关于“两套 PT”的过时表述。 |

### 天空大气与随机远景淡出

保留旧 `adr-15` 奠定的完整纯世界空间环境模型：

- 彻底移除传统距离、维度、浸没与状态光栅雾以及空气体积雾；保留真实液体/半透明介质体积与相机覆盖。
- 维持全穹线性群系染色大气（地平线以下保留真实大气与遮挡，已废除老式高度压黑与雾色衰减）、8 日连续月相轨道、双天体 MIS 采样与 Weather 光学系数。
- 地形远景淡出沿用 `max(horiz, vert)` 圆柱范围 + 原版 10% (`4..64` 格) 解析 smoothstep 逆 CDF 概率截断，同一像素在连续折射链中复用同一截断阈值，使远处地形渐隐融入真实物理天空且不增加 Any-Hit 穿透代价。
- **Phase 3 精进与 Phase 0 清理**：Phase 0 立即删除名不副实的全分辨率 `out:fog_image` 及其 `raySkipFogBit`（消除每帧写死 `(0,0,0,-1)` 的带宽浪费，优先叠加改走独立的轻量按需通道）；Phase 3 将 `imaging_trace.glsl` 中的像素静态 `xxhash32` 升级为 `coverageSobol` 时空蓝噪声序列，抑制远景淡出边界与 NRD/DLSS RR 的时序闪烁。

## 世界路径追踪管线、外部算法包与解耦预设

### 内置单一 `default` 执行器 vs 外部自定义算法包边界

原 `vanilla-pt.zip` / `advanced.zip` / `wavefront*.zip` / `restir-di.zip` 多包生态已正式退役。内置渲染管线与外部包采用严格隔离的双轨边界：

| 管线模式 | 调度与执行方 | 场景输入与输出契约 | 配置与校验边界 |
| --- | --- | --- | --- |
| **内置默认管线 (`default`)** | `PathTracingModule` 内由 C++ 固定 Stage 编排器驱动（`AtmosphereStage` → `SharcStage` active-page compaction + `vkCmdDispatchIndirect` → `PrimaryHitStage` → `SecondaryPathStage` → `OpticalGuidesStage` → `Clouds` → `PriorityStage`）。 | 直接读取 `PublishedSceneSnapshot` 与分区场景表，受输出消费掩码（未使用图像降为 1×1 占位）与 20 变体 3% 热路径 SPIR-V 守卫保护。 | `default/configs.json` **仅作为面向用户的选项元数据 schema**；Phase 0 清理内部未被执行的冗余 `passes`/`execution` JSON 段及 `ADV_*`、`decodeSurfaceGeometryTag`、`rayCaptureSurface*`、`raySurfaceCache*` 等退役死代码。 |
| **外部自定义算法包 (`ExternalAdapter`)** | `PathTracingModule::ExternalAdapter` 按算法包声明的 `FullScreenPass` / `RayTracingPass` / `ComputePass` 顺序执行（支撑未来风格化渲染与传送门等玩法驱动自定义着色器）。 | 只读消费统一 `PublishedSceneSnapshot`（TLAS、设备地址与几何偏移表、`WorldUBO`、`Spaces` 层次与相机历史、标准纹理集）；只能向框架约定的标准世界输出图像槽位写入（`out:radiance` 及可选降噪引导纹理），禁止绕过快照触碰核心内部状态。 | 启用前必须通过 `PathTracingModule::preflightExternalPack`（严格加载解析 + v1 外部合同验证 + 设备特性/扩展核对 + 离线/构建期 SPIR-V 编译验证）；校验失败时优雅退回内置 `default` 管线并明确提示。 |

### 半透明、光学引导、深层世界空间近似与选项解耦

1. **普通半透明与光学引导**：保留随机覆盖（Sobol 蓝噪声）作为高性价比基准、`layered` 作为高精度分层重建选项（拆分首层与未加权背景输出至 `ColorBeforeTransparency` 与 NRD 独立背景历史），后续与反射/透射引导通过共享 HitGroup `VkPipeline` 收敛派发路径。
   - 随机覆盖在每对相邻 Sobol 样本内按蓝噪声改变取样次序，避免半覆盖与相机抖动的奇偶帧绑定。分层覆盖的显式前景合成保持独立。
   - 内置“交错选一路”（`balanced`）每个首交点只追踪一路光照。粗糙度不高于 0.08，且法向反射率不低于 0.03 或从高折射率侧出射的透射界面，按 2×2 分层均分反射和折射样本。菲涅耳权重与实际选择概率分别参与估计，全反射只选反射。“同时算两路”（`deterministic`）才从同一份不可变首交点分别追踪两路光照。
   - 成像与 SHaRC 更新共用全反射判定。仅当微表面菲涅耳计算确认无法折射、介质深度为 1、尚未计入折射且已计入一次反射时，后续全反射才可沿用这次反射。实际步号须在 1 到 8 内，且与反射预算之和不超过 12。每段照常求交、计算吸收并推进步号，总事件上限不变。可透射时随机抽中的反射仍计次。
   - 在分阶段、独立次级追踪与合并引导下，上述光滑界面选中透射时，沿镜面方向单独测距，沿用可见性、面规则及材质裁剪，不提交另一份介质状态。光学引导追踪复用本阶段闲置的散射字段返回材质，逐跳消除暂存图像往返。
   - 均衡模式在解码次级任务时把首界面是否选中介质反射写入光线状态。首次命中结算后才对剩余的小权重光路做俄罗斯轮盘抽样。重排后的当前散射类型可能已经改变，不能用它反推入队时的反射类型。诊断模式在使用标记时对照不可变任务的像素索引、分支和采样密度。
   - 区段边界的保守标记可能指向空气。仅当没有介质邻接候选、只需核实不透明贴面时，最近命中阶段在同一平面距离附近查询不透明几何。查询不剔除背面，空结果可以直接继续着色。有候选时仍由射线生成阶段按原始范围、面规则和双精度共面测试裁决。
   - 光线从介质界面出发时兼顾相机相对位置与吸附原点相对位置的浮点精度。重建虚像时从当前帧、前一帧两套变换中扣除射线起点偏移。计算界面位移时先按 TLAS 构建顺序加回场景偏移，再与实例平移相减，保留真实的相机和物体运动。
   - 镜面折射的历史重投影保留界面切向位移，按折射率之比与入射、出射的法向分量换算虚像深度。平行玻璃的内段因此产生表观厚度，横移时不会把整段背景误当作与玻璃共面的内容。
2. **纯世界空间深层反射/折射近似（Phase 3 上线）**：
   - 当镜面反射或透射连续链达到可配置的深度阈值时，不再继续昂贵的逐级次级射线跟踪，直接在**纯世界空间**收尾：基于当前命中点的真实法线、粗糙度、介质栈与光程，查询世界 SHARC 辐射缓存与解析物理天空近似间接光照，并严格叠乘剩余路径上按真实介质距离计算的 Beer-Lambert 吸收系数与 Fresnel 权重。
   - **红线约束**：严禁使用屏幕空间深度、屏幕重投影或 G-buffer 近似替代物理光线。设置项放于半透明/光路设置页，依据实测画质与性能决定出厂默认开启或关闭。
3. **预设与细分选项完全解耦**：
   - 本模组提供的画质/性能预设（如 `Quality` / `Balanced` / `Performance`）仅是**一次性批量模板写入器**——选择预设时一次性写入一组推荐开关值（覆盖模式、`optical_guides`、`staged_optical_guides`、`sparse_diffuse_indirect`、深层反射/折射近似、反弹数与光线上限等）。
   - 预设状态**不锁定、不强覆盖、不回弹**任何单个选项。玩家修改任意单独开关后，UI 自动显示当前预设为“自定义（Custom）”，其余选项及持久化行为完全独立生效并在冷启后严格保持。
   - 当前与长期所有配置默认值必须与 `configs.json` schema 及本文保持单一事实一致（`verify_config_and_doc_sync.py` 强校验）。

## 全屏效果、相机覆盖与 GUI/HUD 渲染体系（开放盘点与统一方案）

经逐文件盘点两仓实现，当前“全屏效果与 GUI/HUD 渲染”存在**四轨并存、局部跨通道拼装与潜在参数/顺序失真**问题，现统一纳入架构定案与后续审查：

### 现状机制盘点与问题诊断

| 机制通道 | 当前生产执行路径与职责 | 实查发现的结构割裂与存疑参数 |
| --- | --- | --- |
| **1. 相机世界空间覆盖 (`camera.*`)** | `CameraOverlayRenderer` 在手部后、GUI 前挂载透视投影与 `CAMERA_OVERLAY` 作用域执行 `ScreenEffectRenderer.renderScreenEffect`，经 `ScreenEffectRendererMixins` / `HdrCameraEffectRenderer` 转为 `RendererProxy.cameraBlockEffect/FluidEffect/FireEffect`，最终在 `tone_mapping.frag` 的 `applyHdrCameraEffects`（**色调映射之前！**）直接合成进 HDR 帧。Veil 通过 `VeilScreenEffectAdapter` 绕过标准屏幕效入口直接调 `captureVeilBlock/Fluid`。自定义流体叠加则落在普通光栅兜底。 | ① HDR 卡方块乘法 `block * 0.1` 发生在**自动曝光与 Tone Mapping 之前**，在极暗或极亮环境中，自动曝光可能将卡方块亮度错误拉高或压爆，未必符合原版固定 10% LDR 遮挡意图；② 自定义流体 fallback 却在 Tone Mapping 之后的 Vulkan UI 层绘制，导致原生流体与第三方流体分处 HDR 前/后两套坐标与颜色空间，渲染顺序与曝光一致度存疑；③ 双手或视角下水下纹理 UV/alpha、火面板投影角度需原版对照核查。 |
| **2. 后置全屏处理** | `ScreenEffectCoordinator` 经 `ScreenEffects` 提交世界效果与菜单模糊。GUI 角色与相应覆盖命令由 `producerOverlay` 记录，按帧顺序消费。 | 界面打开的长帧还需区分 Java 初次装载、着色器编译和显式读回。反色、马赛克及多视图取样仍需对照原版。 |
| **3. Vulkan GUI 与 HUD** | 抽象状态 `hasHudlessTarget` 控制双附件输出。两幅图共享深度，按绘制角色设置写掩码与混合。普通 HUD 不写无 HUD 附件。 | `RasterPass` 分别保护读目标、写目标与视口。主动读回会结束当前命令段。恢复后仍可继续提交。实际插帧须单独验收。 |
| **4. 视野状态效果与世界边界特例** | `WorldRendererMixins`、视角/状态相关入口与 `VanillaViewAdapter` 处理夜视、潮涌、恶心、方块轮廓发光、世界边界；失明/黑暗（Darkness / Blindness）视野压缩此前因移除传统雾被临时拿掉。 | ① 失明与黑暗状态的视野限制缺失需正式确立世界空间光路衰减方案（不能用传统距离雾，应采用以玩家眼点为中心的平滑吸收/散射衰减合同）；② 夜视、潮涌亮度曲线、恶心视角形变，以及世界边界发光/混合归属（`D-022`，`[待定]`）是否符合原版意图均待独立审查看图拍板。 |

### 验证边界

1. 界面附件与覆盖命令的实现见[原生渲染组件](architecture-native_renderer.md)。离屏图在改尺寸和重进世界后也须可读。异常恢复要检查真实像素，不能只核对目标编号。
2. 预览与世界后处理的公共入口见[渲染平台](../reference/api-render_platform.md)。仅允许在声明的阶段延后提交，不持有调用方的临时顶点或缓冲。
3. **参数精确性对齐与黑暗/失明补全**：在 Phase 3/4 结合[原版意图对照独立审查](../development/testing-original_intent_audit.md)核实并按需修复 `invert.frag`（`0.8` vs `1.0`）、`camera.block`（HDR 前自动曝光交互与原版 LDR 对照）、`creeper`/`spider` 参数、十字准星反色与第三方流体覆盖通道一致性，并基于纯世界空间吸收实现 Darkness / Blindness 状态视觉效果。

## 当前出厂属性基线

下表核对当前源码事实，由 `verify_config_and_doc_sync.py` 逐项守卫；后续阶段设计不改变本表的当前默认值。

<!-- radiance-default-attributes -->

| 标识 | 值 |
| --- | --- |
| `optical_guides` | `true` |
| `staged_optical_guides` | `true` |
| `coverage_mode` | `stochastic` |
| `num_reflections` | `3` |
| `num_refractions` | `8` |
| `pbr_sampling_mode` | `nearest` |
| `labpbr_normal_strength` | `1.0` |
| `labpbr_texture_ao` | `false` |
| `enable_parallax` | `true` |
| `parallax_depth` | `0.2` |
| `cloud_mode` | `vanilla` |
| `capture_volumetric_cloud_indirect` | `true` |
| `volumetric_cloud_temporal_accumulation` | `false` |
| `indirect_volumetric_cloud_view_steps` | `20` |
| `indirect_volumetric_cloud_light_steps` | `5` |
| `indirect_volumetric_cloud_ambient_steps` | `3` |
| `indirect_volumetric_cloud_reflection_max_roughness` | `0.12` |
| `volumetric_cloud_bottom_height` | `3000.0` |
| `volumetric_cloud_top_height` | `11000.0` |
| `volumetric_cloud_base_scale` | `0.30` |
| `volumetric_cloud_detail_scale` | `0.60` |
| `volumetric_cloud_coverage` | `0.50` |
| `volumetric_cloud_clear_amount` | `medium` |
| `volumetric_cloud_density` | `1.00` |
| `volumetric_cloud_view_steps` | `64` |
| `volumetric_cloud_light_steps` | `12` |
| `volumetric_cloud_cast_shadow` | `false` |
| `volumetric_cloud_shadow_softness` | `0.50` |
| `volumetric_cloud_ambient_steps` | `8` |
| `volumetric_cloud_ambient_strength` | `1.0` |
| `volumetric_cloud_powder_strength` | `1.0` |
| `volumetric_cloud_weather_scale` | `0.020` |
| `water_surface_mode` | `realistic` |
| `transparent_split_mode` | `balanced` |
| `sparse_diffuse_indirect` | `false` |
| `direct_light_strength` | `1.0` |
| `indirect_light_strength` | `16.0` |
| `sun_radiance` | `8.0,8.0,8.0` |
| `moon_radiance` | `0.000016,0.00002,0.00004` |
| `atmosphere_planet_radius` | `6360.0` |
| `atmosphere_top_radius` | `6460.0` |
| `rayleigh_scale_height` | `8.0` |
| `mie_scale_height` | `1.2` |
| `rayleigh_scattering_coefficient` | `0.000005802,0.000013558,0.0000331` |
| `mie_anisotropy` | `0.8` |
| `mie_scattering_coefficient` | `0.000021,0.000021,0.000021` |
| `minimum_view_cosine` | `0.02` |
| `post_enable_motion_blur` | `false` |
| `post_motion_blur_strength` | `1.35` |
| `post_motion_blur_samples` | `10` |
| `celestial_tilt` | `10.0` |

<!-- /radiance-default-attributes -->
