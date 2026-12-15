# Phase 1 Native 底层改造记录

2026-12-09 启动，2026-12-11 按用户批准正式签收完成。签收构件为 38b7fa26bafd8691，Phase 1.1 三处热路径修复、聚焦复测与存储收口已完成；下述已知边界不阻断本阶段签收，不设 Phase 1.2。停在 Phase 1 签收完成点，等待 Phase 2 开工提示词。当前状态见[交接锚点](status-current.md)，范围见[执行计划](plan-phase1_native_overhaul.md)。

## 目标

在已签收 Phase 0 上建立可比基线，完成 Native 同步、上传、场景表、SBT 与重建器资源管理改造，分别交付结构证据、正确性结果和实机量化结果。

## 范围

- 只涉及 Native、最小重定位 JNI、对应内置着色器寻址、测试、门禁和文档。
- 保持现有画质与默认值；不提前实施 Phase 2–5，不改 D-015/D-022/D-024 和名称牌语义，不增加禁区内 Streamline 依赖。
- 不提交、推送或重置 Git，不操作 Prism。Phase 0、grand-closeout、历史冷归档保留；Native 增量缓存仅按用户精确批准将 28 个已归档链接 PDB 原位副本移入回收站，其余缓存保留。
- 32/42/20 GiB 守卫和 `automaticRetry=false` 不变，七天额度暂停线为 30%。

## 步骤

1. 已在首行功能代码改动前采集签收包的 Step 0 基线，冻结 JAR/DLL/默认包、PDB、输入、探针与环境记录。
2. Batch A 独立通过 93 项 Native、31 项 GPU、两仓检查、JNI 对照和七道门禁。
3. Batch B 独立通过 96 项 Native、32 项 GPU、20 个 SPIR-V 变体、两仓检查和 JNI 对照。
4. Batch C 最终普通构件通过 97 项 Native、35 项 GPU、两仓完整检查、JNI 对照与七道门禁。
5. 同一最终普通构件完成十个上游 VVL 1.4.370 隔离功能窗口；正式性能采集关闭 VVL、FG、Reflex 和 Audit，按 P0 A1 / 最终候选 B / P0 A2 对称执行。
6. 完成 27 个主矩阵窗口、1 个同卡单队列参考窗和 12 个有界对称复测窗；保留未收敛结果，停在 Phase 1 验收点，不继续改代码。

## 结果

### Phase 1.1 回归止血与聚焦复测

三处热路径修复、最终双 Pass 构件、两仓完整检查、六个聚焦 VVL 窗及五组对称性能矩阵均已完成。用户已批准 28 个链接 PDB 的精确归档例外，清退后两仓合计 14.902 GiB，小于 15 GiB；Phase 1 正式签收完成。worker、短加载 CPU 分项、GUI 长帧及人工体验边界按用户决定作为非阻断已知项保留，不作 Phase 1.2。

#### 核心改动与构件

- 常规内置管线不构造捕获布局或拷贝静态 HitGroup；已 intern 的 Id 直接读取无锁整数配对偏移。contacts.publish 后立即切换 profile 区间，实例转换不再误记到介质接触。
- SceneTable 目录支持显式目标偏移与不可变子目录；静态前缀、动态尾部稳定放置，空洞不上传。offsets/keys 分页常驻，静态历史走 GPU 跳过路径，删除整表重排临时向量。
- ContactPublication 仅比较/修补 dirty 切片；回收版本通过脏日志、代次行索引和连续旧值块追平。proof 句柄组成不可变快照，每帧一次 keep；索引与日志容量计入 CPU 驻留。
- 分段暂存一次保留租约、一次 vkCmdCopyBuffer 提交所有区域，返回真实描述符字节数。增加 sparse gap、无锁 Id、三槽 dirty 重叠/回退/扩缩、48 B GPU 未改行、范围与生命周期检查；遥测守卫新增假计数、提前释放、缺失保留和错误区域数负例，未加豁免。
- 相对上一 Phase 1 为 9 个 Native 生产文件、6 个 Native 测试、2 个门禁/门禁测试、3 个探针和 Extra 输入哈希更新；探针只加强跨区块方块与相机就绪判定，未改产品 Java。完整逐文件差异见 source-delta-vs-prior-phase1.json。

| 构件 | SHA-256 |
| --- | --- |
| JAR | `38b7fa26bafd8691a6101346a7b8ab11f6db17a4a1e4c911340781d2aa24ed3b` |
| core.dll | `15441ec1b8fe0ac283fb0cac9d91775ec8182a29efe98720c455e8aa0cd72991` |
| scene_replay_core.dll | `67c89b4fd7c37cbd11577a6d3ed9d01103e2360d9c0858f4a7797048c8925310` |
| default.zip | `b18d8dd46e44cd14465d2e61bb4f67f9e3020ce4a9aba66f1995e7cbd15723c2` |

普通/重放 PDB age 为 502/501，GUID 与模块匹配；保留 normal-symbols-r6.7z、replay-symbols-r5.7z 及要求保留的 r3。28 个链接 PDB 原位副本已按精确清单回收，符号完整内容仍在 normal-symbols-r6.7z 与 validated-test-link-symbols.7z，归档与逐文件 SHA 清单保留；任何后续 Native 构建前须按清单恢复至原路径并核对 SHA，禁止覆盖不同内容的新文件。原冻结身份 final-identity.json 保持不改，当前符号存储位置与签收状态登记在 accepted-identity.json。2,277 个实际源码/工具文件已冻结，4 份生成字节码单列。169 个默认包内容条目与前一候选逐字节相同，SDK 310.9.16 字节不变。身份、源码与逐文件差异位于 build/phase1-native-overhaul/phase11-stabilization/。

#### 检查与隔离运行

| 检查 | 最终结果 |
| --- | --- |
| 双 Pass Native、两仓 spotlessApply/check/verifyRelease/严格合规、JNI | 通过；普通收据 normal-final-r8，重放 replay-build-r7，Extra extra-final-r6 |
| Native 常规 / GPU Validation | 97 / 35 通过 |
| 七道门禁 / SPIR-V | 全通过；20 变体 spirv-val，最大体积增长 0.46%，原基线未放宽 |
| Streamline 禁区 | 34 文件 0 引用、0 新增耦合；未改 SDK |
| 上游 VVL 1.4.370 聚焦六窗 | 设置写入/冷启、palette、media 20、frame-execution、optical-motion 四组全部通过；0 Validation Error、0 deviceLost、0 GPU 事件 |
| 性能期间 GPU 事件 | 18 个正式/诊断实例覆盖区间为 0 系统 GPU 事件、0 LiveKernelEvent |

普通 GPU 测试首次曾受覆盖层注入影响，原件保留；最终仅对测试进程设置 Windows 扩展点隔离并关闭隐式层，显式上游 VVL 与同步校验开启、消息未过滤。正式性能窗口不使用该隔离，也不启用 VVL。optical-motion 本轮首次遇到并发回收读回暂存的 SHFileOperationW=120，整个失败实例与原停止标记已归档校验，零 GPU/VVL 故障；只给仓外读回工具增加串行 STA 回收，重跑该窗后原 64 帧断言通过，未重编产品。

DLSS-RR 310.9.16 的两条 nv.ngx.dlssd.resource 私有 WAW 错误按用户决定单列为上游闭源 SDK 阻断，不阻断 Phase 1 签收；原始证据保留，后续 NGX 拆分或 SDK 演进时处理，不调查/升级 SDK，不屏蔽消息，不记为 RR VVL 零错误通过。

#### 五组同期对照

固定 FG/Reflex/Audit/VVL 关闭、32 视距、1485×835→2560×1440 Balanced、layered、4/3/8、sparse=false、SER auto(enabled=2)、worker=1/slots=3。A1/A2 使用签收 P0 包 b08974fa75e80007，B 使用 38b7fa26bafd8691；同源输入、参数与探针固定。每格为均值/P99 ms；净差为 B 减两侧 A 的算术平均，未把跨窗分位数当成合并分位数。

| 窗口 | A1 | B | A2 | 均值净差 | P99 净差 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 零透射 NRD FRAME_ONLY | 14.155/17.898 | 13.662/17.349 | 14.224/18.027 | -0.527 | -0.613 |
| 零透射 NRD TIMED | 14.342/18.299 | 13.651/17.887 | 14.233/18.286 | -0.637 | -0.406 |
| RR 稳态 FRAME_ONLY | 11.815/14.703 | 11.729/14.992 | 11.800/15.033 | -0.079 | 0.124 |
| RR 稳态 TIMED | 11.825/15.464 | 11.747/15.441 | 11.788/15.480 | -0.059 | -0.031 |
| GUI TIMED | 12.116/16.326 | 12.171/16.691 | 12.005/15.514 | 0.110 | 0.771 |
| 完整加载 streaming-route | 16.471/27.770 | 15.504/26.289 | 16.343/27.956 | -0.903 | -1.574 |
| 短加载 TIMED 拆因 | 17.059/29.161 | 15.780/29.522 | 16.489/28.704 | -0.995 | 0.590 |

| 指标（ms；上传量为 B/帧） | A1 | B | A2 | B 净差 / 边界 |
| --- | ---: | ---: | ---: | --- |
| 零透射 world_prepare | 5.581 | 5.006 | 5.595 | -0.582 |
| 零透射 worker execute | 7.530 | 6.479 | 7.474 | -1.024 |
| RR 稳态 world_prepare | 4.781 | 4.095 | 4.740 | -0.665 |
| 短加载 TIMED world_prepare | 8.205 | 10.749 | 8.331 | 2.481 |
| 短加载目录运输 | 0.127 | 1.065 | 0.136 | 0.933 |
| 短加载 metadata-upload | 0.992 | 1.787 | 0.999 | 0.792 |
| GUI producer-blocked P99 | 0.694 | 0.399 | 0.860 | -0.379 |
| 空闲目标完成延迟（12 操作） | 62.651 | 61.706 | 61.030 | -0.134 |
| 空闲场景记录→完成观测（6 非空） | 47.722 | 45.648 | 45.789 | -1.108 |
| 加载目标完成延迟（12 操作） | 80.791 | 80.744 | 78.250 | 1.223 |
| 加载场景记录→完成观测（6 非空） | 61.198 | 61.151 | 60.174 | 0.465 |

旧 Phase 1 的零透射 world_prepare 为 8.748 ms，本轮 B 为 5.006 ms；旧加载路线均值/P99 为 17.756/41.115 ms，本轮为 15.504/26.289 ms；旧空闲/加载目标完成为 84.522/104.623 ms，本轮为 61.706/80.744 ms。跨时段数字仅描述回归收回，净收益判断使用上述同期 A1/B/A2。

短加载 TIMED 的 metadata.host-upload 为 1,128,989/934,232/1,144,736 B/帧，B 满足不超过 1 MB；medium.directory.host-upload 为 323,789 B/帧，proof-retain 为 0.0013 ms/帧，运行期 Hit SBT 由静态配对不变量证明恒为 0。FRAME_ONLY 的 nativeFlags=0，上传量和 Native 分项标记为未采集，未把缺失样本填作测得的 0。

36 条非空交互链均在后续两次提交后观测到完成；render_framework.cpp 的 frame-complete 位于同槽位 waitFrameCompletion 成功之后。P0 与 B 一致，未发现本轮多排一帧证据，未移动打点或改 Timeline 等待来压低延迟。此值包含完成观测延迟，不等于显示扫描输出或确切手感帧数。

完整加载 A1/B 均以 bounded-timeout 结束，A2 完成二十秒安静观察。三窗均有首次零积压，不冒称三窗完整收敛；原路线与时间上限保持，报告 streaming-route 实测。正式加载 A1/A2 均值差 0.129 ms；短 TIMED 拆因差 0.570 ms，短窗不代替正式收益结论。

非阻断已知边界：零透射 worker 6.479 ms 与短加载 TIMED 的 world_prepare、目录运输及 metadata-upload 留作已知基线，正式持续加载 streaming-route 已净快 0.903 ms、P99 净快 1.574 ms。GUI 整帧均值/P99 净增 0.110/0.771 ms，最大间隔 170.416 ms、最大 producer-blocked 10.488 ms；只把阻塞 P99 门槛记为通过。约 170 ms 单帧尖刺落在 Java FRAME_OTHER/GAME_RENDER_OTHER 计时桶，移交 Phase 2 Java 平台重构，不据此断言已定位到特定 Java 函数或 GC。实际 FG、人工运动目视与真实交互手感留待用户抽检；这些边界不作 Phase 1.2，本次不启动 Phase 2。

#### 同期环境与数据保留

主机后台正常保留，未因此跳过窗口。下表为各组小窗采样均值/最低值；交互为完整捕获范围，GPU 占用与显存为整卡，不能归属单一进程。完整启动前快照、0.5 秒环境采样、P50/P95/P99、GPU 分项和 VMA 在 comparison-summary.json / comparison-core.csv 与各实例中。

| 组 / 角色 | CPU 均值 % | 可用物理最低 GiB | 可用提交最低 GiB | GPU 均值 % | 整卡显存峰值 MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| opaque-zero-nrd / A1 | 12.802 | 85.981 | 77.204 | 100.000 | 12106.000 |
| opaque-zero-nrd / B | 12.762 | 85.589 | 77.042 | 99.356 | 11848.000 |
| opaque-zero-nrd / A2 | 13.425 | 84.584 | 75.825 | 99.559 | 12102.000 |
| steady-rr / A1 | 13.723 | 85.995 | 77.329 | 99.034 | 11713.000 |
| steady-rr / B | 13.288 | 85.652 | 77.493 | 100.000 | 11460.000 |
| steady-rr / A2 | 13.096 | 85.908 | 77.445 | 99.655 | 11713.000 |
| gui-rr / A1 | 19.173 | 86.098 | 77.794 | 95.895 | 11623.000 |
| gui-rr / B | 20.783 | 86.133 | 78.062 | 100.000 | 11399.000 |
| gui-rr / A2 | 21.453 | 85.566 | 77.243 | 99.105 | 11683.000 |
| interactions / A1 | 14.967 | 85.755 | 77.199 | 96.231 | 12005.000 |
| interactions / B | 15.347 | 85.453 | 76.887 | 96.479 | 11875.000 |
| interactions / A2 | 15.651 | 85.958 | 77.404 | 96.174 | 11941.000 |
| loading / A1 | 32.161 | 86.278 | 77.345 | 96.281 | 12097.000 |
| loading / B | 30.235 | 85.653 | 76.853 | 99.625 | 12103.000 |
| loading / A2 | 29.551 | 85.435 | 76.666 | 98.281 | 12101.000 |
| loading-route-timed / A1 | 29.768 | 85.616 | 77.014 | 97.645 | 12007.000 |
| loading-route-timed / B | 34.270 | 85.453 | 76.790 | 95.531 | 11945.000 |
| loading-route-timed / A2 | 30.738 | 85.546 | 76.785 | 97.781 | 12007.000 |

授权历史清退首批 43 文件共 2.610 GiB，容器内 42 份轻量原件另存；保护件清单 7,610 项保持。健康中间实验在最终复测后退役重建副本和原始包，1,542 份轻量文件复核未变；当前 p11b 完整原始数据、所有失败原件和 r3 保留。字节去重均验证完整 SHA；运动预览重编码验证全部八帧 RGB SHA，关键 PNG 与数值元数据保留。没有清空回收站，也没有永久删除。

2026-12-11 用户精确批准 proposed-exact-link-pdb-compaction.json（SHA-256 c86ee87b97a84df5a5e3b1e5a2e057b2bcbb0c7f09cc4983e734e1bea930170b）。已仅将清单内 28 个链接 PDB 原位副本共 1.133 GiB 移入 Windows 回收站，逐文件核对回收站原路径与内容 SHA；两份无损符号归档及 SHA 清单未变，其余 7,925 个 Native 缓存文件 SHA 未变，包含 obj/lib/ILK、编译器 PDB、DLL 与跟踪状态。两仓合计 14.902 GiB、仓外 4.879 GiB，满足小于 15 GiB 收口。批准、逐文件回收路径与结果分别见 exact-link-pdb-compaction-approved.json、retired-exact-link-pdb-copies.json、exact-link-pdb-compaction-result.json；均位于本轮 build 目录。

未修改研究记录、模板、保护的 Phase 0/grand-closeout 与 X-10/X-11 原件；32/42/20 GiB 和 automaticRetry=false 不变。未 commit/push/reset，未触碰 Prism。终局文档 docs-final-main-r1 / docs-final-extra-r1 均为 0 失败、0 警告；final-identity-and-protection-check.json 确认 2,277 个源码、1,276 个保护文件与 7,610 项退役保护条目 SHA 未变，另外 2 份用户明确授权退役的旧中间产物单列核对。

### Phase 1 既有实现与机械门禁

| 批次 | 已落地内容 | 证据边界 |
| --- | --- | --- |
| A | 无条件 Timeline、区块完成通知、每实际队列 32 MiB Ring Staging、单队列预算压缩、精确屏障、Spaces COW、批量重定位 | GPU 验证环绕回收和压缩；同卡强制单队列整景附测已采；不能代替另一种硬件队列拓扑 |
| B | 12 类 canonical HitGroup、静态配对 Hit SBT、静态前缀场景表、256 格原点、S4/S2 唯一路径、共享持久实例引擎实现 | 内置配对 SBT 为 768 B；外部别名 GPU 用例为 832 B；运行期打包路径删除 |
| C | 延迟覆盖命令、抽象能力驱动 UI MRT、NRD 透射门控/延迟分配、DLSS 三项上采样合并、PublishedSceneSnapshot 消费 | GPU 与冻结的原三项上采样输出逐字节相同；未开启真实 FG |

四处构建入口均按 canonical 类拆分：区块使用遍历桶和类的组合，实体、刚体、Flywheel 使用共享几何构建器的连续同类段。单类输入不额外拆分；A/B/A 多类输入保留三个连续段，维护原几何索引。旧重放在内存中规范化，外部算法包保留原始名称并在私有场景中细分，不改写冻结输入。

Flywheel 与刚体共用 `PersistentInstanceEngine` 实现和变更缓存；来源专有适配与类型化存储仍分开，不宣称合并成一个全局注册表。S2 的分段 GPU 用例验证两段实际 `VkBufferCopy` 共 48 B、未改行不变；实机 CPU 写入与 GPU 拷贝计数分别保留。

| 棘轮 | Phase 0 签收 | Phase 1 当前 |
| --- | ---: | ---: |
| 公共 API | 5 | 5 |
| 核心/Extra 边界 | 227 | 179 |
| 宽屏障 | 23 | 0 |
| 阶段开关 | 4 | 2 |

边界棘轮先剔除 47 条普通标识符/公开包误报，再移除核心来源锁硬编码。阶段开关仅剩 Phase 2/3 两项；没有新增豁免。20 变体 `spirv-val` 和体积守卫通过，最大增长 0.46%，原体积基线未放宽。SDK 边界守卫同时覆盖 NRD 的全部实现与头文件。

### Phase 1 修复前运行验证与上游阻断

最终普通构件的三种覆盖模式写入/冷启六窗、光照/调色板 COW、media 20 点位、GUI/异步帧执行、四组光学运动共十窗通过。进程级上游 VVL 1.4.370 与同步校验实际加载，无消息屏蔽；十窗 0 Validation Error、0 deviceLost、0 同期 GPU 事件。64 份光学运动读回逐帧校验，流式原始文件驻留峰值 281.25 MiB，原捕获数量和断言保留。

DLSS-RR 独立诊断保留两条 `nv.ngx.dlssd.resource` 的 `SYNC-HAZARD-WRITE-AFTER-WRITE`。它们位于 SDK 私有图像，与公开资源句柄不相交；签收包与最终包使用同一签名 SDK 310.9.16。按用户决定，登记为“上游闭源 DLSS-RR SDK 私有资源同步阻断（非 Radiance 侧问题，后续 NGX 拆分/SDK 演进再处理）”；不升级二进制、不屏蔽错误，不将该 RR 诊断记为 VVL 零错误通过。

### Phase 1 修复前同条件性能矩阵

所有窗口固定最终普通构件或签收 P0 对照构件：FG=OFF、Reflex/Audit/VVL 关闭、32 视距、1485×835→2560×1440 Balanced、layered、4/3/8、sparse=false、SER auto（enabled=2）、worker=1/slots=3。场景、视角、时间、天气、预热和冻结探针保持一致；普通后台负载照常记录，不据此放弃采样。

以下均为毫秒。前后跨时段表只作 Step 0 归位；收益判断采用同期 A1/B/A2。P50/P95/P99 是各窗实际分位数，不能把跨窗分位数平均后当作合并样本分位数。

| 场景 | 构件 | 平均 FPS | 均值 | P50 | P95 | P99 |
| --- | --- | --- | --- | --- | --- | --- |
| 城市 RR 稳态 | Step 0 | 80.83 | 12.371 | 12.348 | 14.483 | 15.448 |
| 城市 RR 稳态 | 最终 B | 89.01 | 11.235 | 11.083 | 13.597 | 14.855 |
| NRD 零透射 | Step 0 | 72.85 | 13.727 | 13.649 | 16.658 | 18.511 |
| NRD 零透射 | 最终 B | 74.42 | 13.437 | 13.351 | 15.860 | 16.879 |
| NRD 玻璃 | Step 0 | 62.64 | 15.965 | 15.658 | 20.407 | 23.369 |
| NRD 玻璃 | 最终 B | 67.17 | 14.887 | 14.751 | 17.485 | 18.441 |
| RR 零透射 | Step 0 | 67.71 | 14.770 | 14.601 | 17.813 | 19.116 |
| RR 零透射 | 最终 B | 73.12 | 13.676 | 13.535 | 16.247 | 17.280 |
| RR 玻璃 | Step 0 | 74.69 | 13.388 | 13.309 | 16.257 | 17.724 |
| RR 玻璃 | 最终 B | 77.10 | 12.970 | 12.863 | 15.299 | 16.345 |

主矩阵中每格为“均值/P99”；净差为 B 均值减两侧 A 均值的平均。正值为回归。

| 窗口 | A1 | B | A2 | 净差 |
| --- | --- | --- | --- | --- |
| steady-rr FRAME_ONLY | 11.491/14.350 | 12.882/16.907 | 11.718/14.504 | 1.277 |
| steady-rr TIMED | 11.509/15.249 | 11.652/15.198 | 11.695/15.163 | 0.051 |
| opaque-zero-nrd FRAME_ONLY | 14.561/21.067 | 13.437/16.879 | 14.076/17.901 | -0.881 |
| opaque-zero-nrd TIMED | 14.446/19.006 | 13.501/17.416 | 13.909/18.078 | -0.676 |
| glass-nrd FRAME_ONLY | 17.233/24.418 | 15.307/18.866 | 15.732/19.794 | -1.176 |
| glass-nrd TIMED | 17.023/23.461 | 15.381/19.781 | 15.700/20.638 | -0.981 |
| opaque-zero-rr FRAME_ONLY | 14.506/22.604 | 13.676/17.280 | 14.238/18.089 | -0.695 |
| opaque-zero-rr TIMED | 15.332/20.570 | 13.772/18.368 | 14.666/20.194 | -1.227 |
| glass-rr FRAME_ONLY | 13.613/18.230 | 13.765/17.743 | 14.599/18.808 | -0.341 |
| glass-rr TIMED | 13.286/17.190 | 14.058/18.898 | 14.517/19.119 | 0.157 |
| gui TIMED | 11.857/17.707 | 11.720/15.326 | 11.888/16.228 | -0.153 |

原矩阵存在漂移，按预先登记的计划仅对四类窗口各做一次有界复测。没有覆盖或丢弃原结果；稳态首个 B 的 FRAME_ONLY 回归未复现，原因未得到证明，不归因于冷缓存。

| 复测窗口 | A1 | B | A2 | 净差 |
| --- | --- | --- | --- | --- |
| steady-rr-repeat FRAME_ONLY | 11.389/15.402 | 11.235/14.855 | 11.493/14.568 | -0.206 |
| steady-rr-repeat TIMED | 11.418/16.424 | 11.245/14.765 | 11.497/14.891 | -0.213 |
| glass-nrd-repeat FRAME_ONLY | 14.916/18.603 | 14.887/18.441 | 15.135/19.055 | -0.138 |
| glass-nrd-repeat TIMED | 15.089/19.595 | 14.877/19.465 | 15.141/20.078 | -0.238 |
| glass-rr-repeat FRAME_ONLY | 13.245/17.086 | 12.970/16.345 | 13.264/16.777 | -0.284 |
| glass-rr-repeat TIMED | 13.275/17.458 | 13.001/17.002 | 13.215/17.111 | -0.244 |

### 准备、GUI 与交互的回归

静态配对 SBT 构建时仅上传 768 B；Step 0 变动帧约 15.65 MB 的运行期上传变为 0，约 1.684 ms 的变动帧打包路径删除。不能据此推导完整准备成本下降。零透射 NRD 的第二套透射资源在实机所有采样帧保持未分配，观察计数严格为 0；玻璃复测观察计数均值约 869,812，资源已就绪。

| 指标（同窗 TIMED） | A1 | B | A2 |
| --- | --- | --- | --- |
| 零透射 NRD world_prepare 均值 | 5.635 | 8.748 | 5.721 |
| 零透射 NRD world_prepare P99 | 7.346 | 10.459 | 7.413 |
| 零透射 NRD GPU 阶段均值 | 1.200 | 1.082 | 1.154 |
| 介质目录 CPU 写入 B/帧 | 245319.9 | 68.4 | 276052.5 |
| 介质目录 GPU 拷贝 B/帧 | 0 | 0 | 0 |
| GUI producer-blocked 均值 | 0.035 | 0.259 | 0.031 |
| GUI producer-blocked P99 | 1.322 | 4.962 | 1.006 |
| GUI 最大帧间隔 | 155.660 | 163.578 | 157.828 |
| 交互空闲均值（12 次/侧） | 64.222 | 84.522 | 64.317 |
| 交互加载均值（12 次/侧） | 80.600 | 104.623 | 77.281 |

同视角 TIMED 的重建阶段 GPU 均值如下；NRD 的上采样由 FSR 完成，RR 为合并的 DLSS 模块区间。这是 Step 0 跨时段归位表，净收益仍以同期对称窗为准。

| 视角与 GPU 阶段 | Step 0 ms | 最终 B ms |
| --- | --- | --- |
| 零透射 NRD / FSR | 1.162 / 0.540 | 1.082 / 0.524 |
| 玻璃 NRD / FSR | 1.623 / 0.624 | 1.504 / 0.554 |
| 零透射 DLSS-RR | 2.380 | 2.162 |
| 玻璃 DLSS-RR | 2.208 | 2.218 |

零透射 VMA 采样峰值 A1/B/A2 为 6,129,616,256 / 5,899,777,472 / 6,231,361,792 B；这是分配器总量，不冒称纯设备本地量。实机目录走直接映射写入，GPU 拷贝为 0；分段 GPU 传输另由真实 VkBufferCopy 单测证明，不伪造实机拷贝收益。

GUI 等待增加主要落在“Prepare overlay descriptor table for world composition”，B 均值 0.253 ms；最大墙钟帧的约 163 ms 落在 Java FRAME_OTHER/GAME_RENDER_OTHER，不能全归给约 5 ms 的 Native 等待。CPU 准备分项为包含等待的 inclusive 墙钟，嵌套项不相加。

全部 72 次目标交互与依赖均完整关联，但 B 空闲/加载净增约 20.253/25.683 ms。六个非空目标构建样本的 sceneRecord→完成观测均值，空闲为 A1/B/A2 46.232/67.326/45.836 ms，加载为 60.309/80.490/59.757 ms；GPU 构建完成观测本身反而较短。该诊断扫描帧槽，有探针开销；它证明的是 GPU 已完成场景帧，不是屏幕扫描或一至二个显示帧。

### 持续加载、显存与环境

| 完整路线复测 | 均值 | P50 | P95 | P99 | 最大 | 退出原因 | 完整安静期 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| A1 | 15.875 | 15.437 | 20.560 | 27.436 | 42.600 | bounded-timeout | 否 |
| B | 17.756 | 16.156 | 31.654 | 41.115 | 65.537 | bounded-timeout | 否 |
| A2 | 15.844 | 15.490 | 20.680 | 28.218 | 50.593 | bounded-timeout | 否 |

复测到达列数全部为 5,797（磁盘到达 6,603），B 漫游净回归 1.897 ms，P99 净增 13.287 ms。三窗均在 360 秒结束，B/A2 曾观测安静但未完成完整安静期，A1 未进入安静；不将采集驱动 PASS 冒称收敛通过。首轮仅 B 完成完整安静期；首轮 A2 有 Unity 占用整机约 71.46% 的实证，原窗保留且不作为可靠净收益。

固定 60 秒 TIMED 到达诊断 A1/B/A2 均值为 13.279/13.123/13.076 ms、P99 为 22.045/22.377/21.197 ms；其有界退出是设计口径，不代替完整路线收敛。

同卡强制单队列确实记录 secondary=0、Timeline 完成与 48,200 次累计压缩；当前 BLAS 有效切片合计 599,416,704 B，双队列复测 B 为 592,410,752 B。实例数不同，不能反推整景 40–50% 节省。GPU 单测为 2,560→896 B；同卡强制模式不能代替另一款单队列硬件。

完整 world_prepare GPU 区间、精确逐区段由近到远完成次序及显示扫描延迟仍未具备计时点，保留 TLAS/GPU 分项与聚合进度，不虚构达标。

| 同期窗口 | CPU 均值 % | 物理最小 GiB | 提交最小 GiB | GPU 均值 % | 全卡显存峰值 MiB |
| --- | --- | --- | --- | --- | --- |
| final-steady-rr-repeat a1 | 29.4 | 75.70 | 66.86 | 100.0 | 12590 |
| final-steady-rr-repeat b | 33.9 | 74.63 | 63.66 | 99.9 | 11351 |
| final-steady-rr-repeat a2 | 19.8 | 75.28 | 63.21 | 99.8 | 12394 |
| final-opaque-zero-nrd a1 | 18.6 | 68.01 | 59.06 | 100.0 | 11870 |
| final-opaque-zero-nrd b | 20.4 | 67.84 | 59.26 | 100.0 | 11676 |
| final-opaque-zero-nrd a2 | 19.1 | 67.97 | 58.48 | 99.9 | 12613 |
| final-glass-nrd-repeat a1 | 12.8 | 79.96 | 71.08 | 100.0 | 11814 |
| final-glass-nrd-repeat b | 12.9 | 80.32 | 71.00 | 99.9 | 12494 |
| final-glass-nrd-repeat a2 | 12.2 | 80.55 | 71.89 | 99.1 | 11802 |
| final-glass-rr-repeat a1 | 14.7 | 79.83 | 70.95 | 99.2 | 12008 |
| final-glass-rr-repeat b | 14.0 | 83.06 | 75.11 | 100.0 | 11064 |
| final-glass-rr-repeat a2 | 12.6 | 82.58 | 73.79 | 100.0 | 12010 |
| final-loading-repeat a1 | 30.6 | 84.67 | 76.03 | 99.5 | 12301 |
| final-loading-repeat b | 26.0 | 83.75 | 74.99 | 93.1 | 12267 |
| final-loading-repeat a2 | 28.3 | 84.72 | 75.90 | 99.0 | 12429 |

每窗预检及 0.5 秒环境采样原件保留。全卡显存含其他进程，不能归属游戏单进程。全部 40 窗、115 个分析区间的完整分位数、VMA、GPU 阶段、上传量和环境见 build/phase1-native-overhaul/final-comparison-summary.json、final-comparison-core.csv 与 final-measured-tables.md；GUI Top 10 及交互链见 final-special-summary.json。

### Phase 1 修复前身份、存储与交接纪律

修复前 JAR `fd73377c01d665dd0b079b7916f7d2dfe7589e18d2c851cfdfedc6c0257f04f4`；core `22caf38a164d7e259225c94d9ca826d0665e69b94344b015f841bb4d1a362260`；default ZIP `806f3e7addb4660f0ab9fbdeeeca0f6ef1084ae8b3567fc441e67e9f0d6fe488`；重放 DLL `f5ff0b58b63248f08dd2b81b4d272717ab30483d504cda9ba7ee999cfcd985d0`。普通 DLL/PDB age 490、重放 age 489，GUID 一致且匹配。

2,281 份冻结源码和 1,278 份受保护模板/研究/Phase 0/grand-closeout 证据 SHA 不变；初始清单中的 396 份 Gradle 自动缓存单列，不当作模板源码。34 个受限 Native 文件中 sl::/StreamlineRuntime 引用前后均为 0。主仓与 Extra 完整自动检查通过，终局文档严格复核回执位于 final-docs-main-r3 / final-docs-extra。

一次补表后的直接命令未沿用既有 GIT_CONFIG_COUNT=0 环境隔离，Git 文件枚举失败后退回目录扫描，错误纳入忽略的历史文件并报 44 项；原失败日志保留在 final-docs-main/after-gpu-table.log。恢复原有运行流程后为 0 失败、0 警告，未修改合规规则、忽略文件或断言。

已将重复解包、缓存、JAR 内逐字节相同的运行时副本及无损归档后的松散帧表经回收站清退，保留逐文件 SHA。旧 Phase 1 交接时两仓约 17.400 GiB，尚未达到小于 15 GiB 的收口要求；仓外约 4.878 GiB。剩余原始性能时序、历史唯一证据、冻结输入及 Native 增量缓存未擅自删除。存储未达标必须交接裁定，不能写成已通过。

本阶段一次旧光学读回预留不足达到 23.943 GiB，违反 20 GiB 硬线；原事件 smoke/storage-preestimate-incident.json 保留。此后使用逐帧 SHA/数值校验与回收，原始驻留峰值降为 281.25 MiB。最终清理不能抹去该超线事实。

所有主动清退均用回收站与 SHA 清单。首窗清单编号复用已修正并从回收站原件核实补齐；没有恢复或修改原实例。

### 验收边界与复现入口

- Phase 1 于 2026-12-11 正式签收完成；加载安静观察为一窗完成、两窗到时，原始结果保留。已知残余按用户决定不阻断签收、不作 Phase 1.2；Phase 2 等待另行开工提示词。
- 当前发行包位于 versions/1.21.1-neoforge/build/libs/，冻结身份与源码由 build/phase1-native-overhaul/phase11-stabilization/final-identity.json 登记，签收状态及归档符号位置由同目录 accepted-identity.json 登记；签收 P0 保留在 build/phase1-native-overhaul/baseline/accepted-phase0-artifacts.7z。
- 功能复现沿用 validations/conformance-takeover/validation.md 的隔离入口，复核三覆盖模式冷启、COW、media、GUI 和 optical-motion；性能入口沿用 validations/performance-vanilla/validation.md，同场景及参数见各窗配置原件。
- 人工运动目视、真实操作手感和实际 FG 插帧均待用户验收；本轮 FG 始终关闭，UI MRT GPU 用例不代替 FG SDK 端到端验证。
- 未 commit/push/reset，未触碰 Prism，32/42/20 GiB 与 automaticRetry=false 不变；SDK 310.9.16 保持原样。
