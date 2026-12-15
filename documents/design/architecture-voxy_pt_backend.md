# Voxy 专用路径追踪后端设计

> **阶段定位（2026-12-08 终极架构定案）**：本文保持 `LodScene` 紧凑 16 字节远景几何与独立近远景覆盖交接边界作为核心设计，并将其正式列为 **Phase 5 独立后置专项**（待 Phases 0–4 核心重造与基准稳固完成后再行启动，避免提前混入主线干扰基线归因）。长期演进规划与触发节点见[项目路线图](../project/roadmap-radiance.md)；全局权威文档见[文档总览](overview-documentation.md)。

本设计以 2026-10-28 当前 Voxy 工作区、登记构建及 Radiance Extra 适配为依据：在 Radiance 侧替换 Voxy 的 GL 渲染后端，复用其存储、摄入、模型归并和 CPU 压缩网格；按变化上传紧凑面，由 Vulkan 生成位置并建立持久 BLAS。当前配套 B 已修正全局光源索引，并通过限定七阶段功能验证，见[修复记录](../research/incident-voxy_lod_selector.md)；前期发现见[静态评估](../research/survey-voxy_pt_integration.md)。

## Phase 5 并发与分配优化锁定蓝图

在完全不突破下文既有 `LodScene` 16 字节紧凑面与近远景 RLE 覆盖合同的前提下，Phase 5 启动时必须在 Extra 侧解决当前遗留的并发锁竞争与分配热点：

| 现存瓶颈（2026-12-08 代码审计实证） | Phase 5 定向重构方案 |
| --- | --- |
| `VoxyCaptureLock` 单把全局 `ReentrantReadWriteLock` 包裹全部 `WorldSection.set()` 与递归 `WorldUpdater.insertUpdate()`，串行化全部 Voxy 多线程摄入；每个网格化节点克隆 `7 × 256 KiB = 1.75 MiB` 堆数组并装箱 `Long` 版本 | 替换为**按区段细粒度 seqlock / 原子递增版本号**（彻底消除全局写锁）；在网格化工作线程持有可复用线程局部 `long[32768]` scratch 缓冲，清零 `1.75 MiB`/节点 GC 分配。 |
| `VoxyPtSession` 仅有 1 个 CPU 网格工作线程、`ArrayBlockingQueue<>(4)` + `Thread.sleep(1/10)` 轮询、`ConcurrentHashMap<Long, Node>` 大量装箱，以及每帧仅烘焙 2 个模型却触发整张模型表 `O(N²)` 重传 | 升级为 **2–4 个阻塞队列工作线程**（`take()` 零轮询休眠），将八叉树节点/缺席表迁为 fastutil 原始类型 `Long2ObjectMap` / `LongSet`；以 **2 ms 帧时间预算批量烘焙 16–32 个缺失模型**后再批量 `models.publish()`。 |
| `VoxyAtlasSnapshot` 永久驻留整张高分辨率方块图集 `int[]` 并伴随 16–64 MiB 克隆峰值 | 收紧烘焙快照生命周期，仅按按需激活与资源代际持有紧凑切片。 |
| 远景面积光采样仍标记为“Advanced 灯光待闭合” | 随内置单一 `default` 管线与 [核心宪法](principle-rendering_constitution.md) 完成远景面积光最终闭合验证，不再引用已退役的 `Advanced` 词条。 |

## 核查身份与测试输入

| 项目 | 当前核查结果 |
| --- | --- |
| Radiance／Extra | Phase 0–4 期间暂不扩写 Voxy 生产集成，Phase 5 启动前重新锁定两仓与输入构建身份 |
| Voxy 输入 | `inputs.toml` 的 `voxy`（`0.2.20-beta.1+1.21.1-neoforge`） |
| 来源 | 本地 Voxy 参考构建 |
| 对应检查 | 401 个项目类与当前编译输出一致，待 Phase 5 重新核对最新构建与许可证边界 |

本机路径只在 ignored `local.toml`。不修改 Voxy 上游源码，Phase 5 启动前所有性能基准实验暂不开启 Voxy 混测。

## 真实接入边界

以下 Voxy 路径相对只读上游实现；来源解释与条件 Mixin 位于 `../Radiance-Extra/`，Native 只处理公共 `LodScene` 格式：

| 来源类与方法 | 已确认行为 | Radiance 侧处理 |
| --- | --- | --- |
| `client/VoxyClient.initVoxyClient` | 首先查询 GL capabilities，再创建共享 GL 索引并设置实例工厂 | 在任何 GL 初始化前进入专用兼容入口；保留合法的存储实例工厂及启用条件，不伪造 GL 能力 |
| `client/mixin/minecraft/MixinLevelRenderer` | 原地形绘制注入触发异步世界获取和 `VoxyRenderSystem` 创建 | 停止 GL renderer 创建；由 Radiance 明确的主世界边界推进数据生命周期 |
| `commonImpl/VoxyInstance.requestWorld` | LOADING 的 future 只通知就绪；READY 才在锁内取得 `WorldLease` | 就绪后重新请求合法 lease；不能直接把 future 当 world，也不自行打开第二个存储连接 |
| `platform/ClientIngestion` | 已有无 Sodium 的客户端摄入路径 | 保留原摄入、光照就绪和导入，不重复扫描 Minecraft 区块 |
| `client/core/model/ModelStore` | 字段初始化即 `glGenSamplers`，随后分配 GL 缓冲和图集 | 完全不构造该类，不以空 GL 对象、Unsafe 分配或吞异常代替 |
| `ModelFactory` 构造与 `processUploads` | 模型生产主要在 CPU；构造调用 bakery `setupTexture`；上传函数访问 GL 与 `ModelStore` | 条件 Mixin 替换两个 GL 边界，以 Vulkan 模型表接收 CPU 结果 |
| `SoftwareModelTextureBakery.setupTexture` | 使用 GL 查询及回读 Minecraft atlas，交给软件栅格器 | 从受代际保护的图集快照提供像素，不创建 GL context、不作 Vulkan 同步读回 |
| `RenderDataFactory.generateMesh` | 接受真实 `WorldEngine` 与 `ModelFactory`，返回 CPU `BuiltSection` | 复用原算法；每个有界工作槽复用一个 factory，关闭仅服务 GL 的 meshlet／occupancy 输出 |
| `RenderGenerationService`、`ModelBakerySubsystem` | 外围类型与构造绑定 `ModelStore`、GL 服务和单结果消费者 | 只编写小范围任务适配，调用已有生成算法，不复制整个调度器 |

实现使用真实 `ModelFactory(mapper, null)`，上述 GL 边界已替换，输出队列由适配器接管；`VoxyModels` 在同步 native 接收之后释放来源结果。原 `ChunkProxy` 槽位与 Svelte/Sable 外部区段槽位不承担远景节点身份。Voxy 缺席时不加载其类，未知 ABI 在初始化前通过 `BytecodePreflight` 明确拒绝。

## 数据链与所有权合同

```text
原 Voxy 摄入、存储、父级体素更新
→ Radiance PT 驻留／LOD 请求集合
→ 原 ModelFactory 与 RenderDataFactory
→ BuiltSection：8 字节面记录、8 组偏移、模型代际
→ 有界 native 所有权转移／一次复制到自有 staging
→ Vulkan compute 解码位置
→ 持久三角形 BLAS
→ 与精确近景共同发布的世界 TLAS
→ 公共材质、成像／传光、照明与历史合同
```

| 概念接口 | 必须携带的数据与约束 |
| --- | --- |
| `VoxyPtSession` | 连接／维度／`WorldIdentifier`、WorldEngine 与 mapper 身份、资源 epoch、合法 world lease |
| `ModelVersion` | 模型 ID、模型及纹理内容版本、biome 表版本、材质能力；CPU 已生成与 Vulkan 已就绪分开 |
| `FarSectionUpdate` | session、section key、请求代际、中心与邻区修订、模型 epoch、分组与长度、压缩面所有权 |
| `FarSceneSnapshot` | 不可变版本及其 GPU 执行依赖、无重叠 LOD 集合、近景覆盖版本、相对原点与历史身份；同命令缓冲先构建、屏障、再使用 |
| `FarSectionRetirement` | 停止新引用与实际 GPU 最后完成点（由 `frameSerial` + timeline 保护）；不得仅按 Java 对象失效销毁 |

## GPU 表达、图集与近远景交接

- **GPU 布局**：每个面保留 8 字节源压缩记录（`LodScene` 打包为 ABI 16 字节 `LOD_QUAD_BYTES`），只在新增或变化时由 Compute 解码写 4 个位置，BLAS 沿用硬件三角形遍历；每模型按需分配投影图集页并严格约束在 `ModelFactory` 65,536 模型 ID 上限内。
- **不重叠八叉树 LOD Cut 与 RLE `NearCoverageSnapshot`**：维护互不重叠的八叉树节点切面；通过原生发布的近景完成修订号生成不可变 `LodScene.Coverage` RLE 快照，让全覆盖区段跳过细化并直接退出，混合节点在 any-hit 按整数单元精准裁剪近景体积，确保近远景交界零重合 Z-fighting 与零洞缝。
- **材质与原有语义**：遵守 `C-LAW-1` 与[渲染语义、管线与界面体系](architecture-rendering_semantics.md)——Voxy 有意舍弃的 PBR 与动态纹理保持源 LOD 语义（不重烘原版 PBR 细节），但保留已导出颜色、生物群系着色、cutout/流体分类与显式发光并完整参与世界路径追踪、阴影与光学引导。

## 验证门槛

Phase 5 启动与收口需依次通过：

1. 无 GL 后端与孤立压缩区段单测（坐标、负坐标、LOD、cutout/流体、旧 epoch 拒收）。
2. 近远景往返、父子 LOD 切面原子切换、远景水面与物理折射、远景光源采样与资源重载实机验证。
3. Voxy 并发重构前后的 JFR 分配对比、锁竞争消除与大视距帧时间对比验证。
