# 终极架构定案：重构与唯一权威切换

## 状态

已接受

## 背景

`Radiance` 与同级仓库 `../Radiance-Extra/` 此前在多轮增量迭代与多代开发交替中，围绕局部需求先后制定了 `adr-1` 至 `adr-15` 与多份机制/计划文档。2026-12-08 的全仓源码与文档实证审计发现：多项历史设计与生产现实之间出现严重分裂——既包含 9,000 行高度耦合 MC 1.21.1 原版渲染器的副本、24 条极脆弱的 `.class` SHA-256 白名单、数千行“仅单元测试调用、零生产消费”的跨语言空壳，也包含默认关闭的 GPU 静态装配、伪造增量统计的介质目录开关、跨录制槽单实例竞态与单模组特征倒置侵入核心引擎等问题。

为在公开发版上限、跨版本可维护性、运行帧时间稳定性与真实路径追踪画质之间建立不再反复翻修的终极基线，项目决定正式停止“在历史包袱上打补丁”的模式，由[渲染架构宪法](principle-rendering_constitution.md)与以下四份架构总书共同取代过往分散权威，并以本文一次性完成决策体系切换。

## 决策

1. **终结历史决策链路并正式生效终极架构**：以本文（`adr-16`）作为唯一现行决策记录，取代仍在活跃态的 `adr-1` 至 `adr-6`、`adr-9` 至 `adr-11`、`adr-13` 至 `adr-15`（此前已被取代的 `adr-7`、`adr-8`、`adr-12` 维持既定取代链自然收口于此）。
2. **确立唯一权威文档体系**：渲染语义与管线权威转移至[渲染语义、管线与界面体系](architecture-rendering_semantics.md)；Native C++ 与 Vulkan 底层权威保留在重新定版的[原生渲染组件](architecture-native_renderer.md)；Java 三层平台、同级公共 API 聚合与横切客户端基建权威确立于[三层 Java 平台与接管架构](architecture-java_platform.md)；第三方生态、隔离边界、公开发版标准与反 AI 腐化机械门禁权威确立于[第三方生态、隔离与发版规范](architecture-third_party_ecosystem.md)；Voxy 独立后置专项保留于[Voxy 专用路径追踪后端设计](architecture-voxy_pt_backend.md)。
3. **锁定全量架构裁决**：全面执行[渲染架构宪法](principle-rendering_constitution.md)规定的 6 条永久铁律、6 项废止清单与 5 项校准原则，包括外部自定义算法包边界保留、三层同级消费者隔离、`radiance-api` 轻编译构件、End Sea 与 Levitite 的保观感重构、全屏效果与 GUI 双附件 MRT 统一、[Windows 的 Streamline 集成与 Linux 独立规划](../reference/dependency-rendering.md)、独立“原版意图对照审查”机制，以及接入构建检查的 7 道机械防腐化门禁。
4. **先止血清理再逐阶段重构**：立即按 [Phase 0 任务书](../project/plan-phase0_foundation_and_gates.md) 处置当前工作树（吸收 Stage 0 修复与 Stage 1A 真实 COW，回退 Stage 1B/C/D 冲突原型），修清全部 P0 正确性与 Vulkan Spec 缺陷，删除全部零生产调用空壳，再按[项目路线图](../project/roadmap-radiance.md)的动态阶段路线推进 Phases 1–5。

### 历史决策对照映射表

| 历史 ADR | 原主题与历史状态 | 终极架构裁决 | 权威继承去向 |
| --- | --- | --- | --- |
| `adr-1` | 成像、传光与几何参与规则 | **吸收并修正**：保留查询状态机、第一人称与单向规则；全水面统一 `offsetQueryOrigin`；船水掩码改纯体积通道停建无用 BLAS；置顶层改单次直接着色 | [渲染语义、管线与界面体系](architecture-rendering_semantics.md) |
| `adr-2` | 世界后置光栅权限 | **吸收并简化**：保持默认拒绝，收口 Permit 发放，删除废弃 `SIMULATED_END_SEA` | [渲染语义、管线与界面体系](architecture-rendering_semantics.md) |
| `adr-3` | End Sea 世界层传光归属 | **实质取代**：废除旧 `WORLD_RASTER` 暂存提案，定为 1 层世界空间解析步进 + 异步高度图阴影，保留全部 48 层观感与传光 | [第三方生态规范](architecture-third_party_ecosystem.md) |
| `adr-4` | 世界几何线默认不透明 | **全文吸收**：保持默认不透明、保留原始 RGBA，收敛为 Native 唯一动态合批棱柱流 | [渲染语义、管线与界面体系](architecture-rendering_semantics.md) |
| `adr-5` | 未登记表面程序接收策略 | **正式否决严禁拒收提案**：改以不可变 `RenderStateShard` 状态推导为主，辅以修净强转隐患的保守默认材质合同 | [渲染语义、管线与界面体系](architecture-rendering_semantics.md) |
| `adr-6` | 显示全亮与世界照明贡献 | **吸收并正式闭环**：世界全亮贡献照明；第一人称手部保持只收不投；世界边界发光归属标为 **`[待定]`**（Phase 0–2 暂保持现行代码行为不动，留待独立审查看图拍板）；统一校准 `albedoEmission` 与 PBR 量纲 | [渲染语义、管线与界面体系](architecture-rendering_semantics.md) |
| `adr-7` | 有界渲染接管（原被 `adr-8` 取代） | **精神复归**：肯定其早年对热路径边界的克制，避免在长尾冷门来源上无限扩张 | [三层 Java 平台与接管架构](architecture-java_platform.md) |
| `adr-8` | 完整绘制体系接管（原被 `adr-11` 取代） | **清理空壳部分**：保留统一公共消费方向，删除零调用 `OutputOwnership`/`OutputTransaction` | [三层 Java 平台与接管架构](architecture-java_platform.md) |
| `adr-9` | 可移植合同与来源自动退回 | **核心留存、形式废止**：保留纯值 `render_api` 理念与零类加载预检；删除盆景式 `TakeoverSubmission` 死记录、24 条 SHA-256 与全局一票否决 | [三层 Java 平台与接管架构](architecture-java_platform.md) |
| `adr-10` | 原版优先与已知修改者变体 | **原则吸收、机制重造**：保留纯原版独立可测性；以 ASM 自动识别纯 `@Accessor` 与次版本区间替代单补丁死锁 | [第三方生态规范](architecture-third_party_ecosystem.md) |
| `adr-11` | 全绘制范围与统一负责方 | **落到真统一**：7 域公共 API 收口 5+ 条平行提交链与 7 套缓存；Extra 与内置原版适配器同级消费 | [三层 Java 平台与接管架构](architecture-java_platform.md) |
| `adr-12` | 原版渲染器替代（原被 `adr-13` 取代） | **纠偏废止副本**：在 Phase 2 以 3 个极薄漏斗替换约 9,000 行 MC 1.21.1 手抄渲染器副本 | [三层 Java 平台与接管架构](architecture-java_platform.md) |
| `adr-13` | 接管阶段与实例化边界 | **重写执行模型**：拆分为静态保留、瞬态实例流、动态合批流三通道；废除瞬态 216B 末端暴力 Diff | [三层 Java 平台与接管架构](architecture-java_platform.md) |
| `adr-14` | 来源维护持久场景与通用平台 | **留精华去空壳**：强化 COW 光照/调色板与统一区段队列；废除盲猜 64 帧 BER 休眠、零调用插值空壳与核心单模组后门 | [三层 Java 平台与接管架构](architecture-java_platform.md) |
| `adr-15` | 天空环境与随机远景淡出 | **全文吸收并精进**：保留全穹大气、8 日月轨、圆柱逆 CDF 截断；升级 Sobol 蓝噪声序列并删除借壳 `out:fog_image` | [渲染语义、管线与界面体系](architecture-rendering_semantics.md) |

## 后果

- **正面后果**：代码仓库获得清晰的三层同级边界与单一事实源，Phase 0–4 逐阶段清理 P0 漏洞、死代码、伪增量与单模组耦合后，CPU/GC 与 GPU 热路径上限、MC 未来版本可移植性、任意整合包开箱兼容性及公开发版准备度全面质变；7 道反腐化 CI 门禁将永久阻断未来回合中的空壳再生与文档漂移。
- **阶段代价与可控风险**：Phase 2 拆除手抄原版渲染器与 Phase 4 收口 End Sea / Levitite / Veil 需要配合独立视觉回归与[原版意图对照独立审查](../development/testing-original_intent_audit.md)重新核验，短期工期将围绕清晰边界稳步展开而非速战速决。
- **既有实证保护**：历史实测、故障原件与 `documents/research/` 审计证据不改写、不抹除，继续作为长期性能与稳定性基线参照。
