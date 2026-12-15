# 第一阶段 CPU 与 GPU 终局联合实验

2026-12-07，已核对Radiance dfce7f12与Radiance-Extra 6b87be8，开工双仓均干净。本轮在Stage0第五个实机窗遇到新X-11：守卫采样心跳过期，独立环境记录证实提交余量降至7.663GiB；受影响工作暂停，原件已保全。以下区分源码实现、自动验证、实机表现与用户验收。

## 问题

修复VSync与半透明设置持久化，处理光照快照、单长任务、场景准备/overlay和世界线条的CPU瓶颈，闭合原版及已有第三方接管；随后逐项验证五项重建画质调整、End Sea解析传输、纯世界空间深层近似与sparse产品设置，最终统一验收原五项目标及线条/End Sea目标。

## 方法

基线为build/phase1-performance-closeout/identity.json中的上一轮冻结B。本轮脚本使用仓外p1grand前缀，收据在build/phase1-grand-closeout。Standard、周剩余30%暂停线；提交32GiB硬线/42GiB启动建议、物理20GiB、automaticRetry=false，新X-11保全即停。不触碰Prism，不执行commit/push/reset；仅回收站清理。

每个子项先核查权威源码与真实可达路径，做直接相关单测/场景；CPU里程碑后直接进入GPU，最终冻结单一候选做完整A1/B/A2与双仓检查。完整世界几何及线条保留全部PT参与；深层近似仅用世界空间传输，保留关闭近似的物理对照。SER仅secondary/coverage，ReSTIR、Voxy、contact-faces不进入本轮。

优先验证三项风险：光照发布与旧快照并发读取是否隔离；线条复用是否冻结姿态/宽度或漏掉传光；透明路径是否丢失吸收、内部几何或历史运动。

## 发现

### Stage 0 状态归属

VSync界面原先持有独立OptionInstance，只写Radiance文件；冷启动原版enableVsync又经Window覆盖它。本轮改由原版enableVsync/options.txt唯一持久化，Window只同步原生呈现状态，不再另存一份Radiance的VSync值。原版选项界面保存/冷启链路待实机核验。

半透明界面原先两次读取属性，第二次合并会使首次coverage编辑对象失去活跃引用。界面现一次获取；同包、同名同类型的属性刷新保留对象身份，切包/类型变化仍更新定义。内置包原生选项不再无条件覆盖optical_guides和staged_optical_guides，声明默认改为true以匹配原先实际强制运行状态；显式false现在按用户选择生效。4项直接Java回归及原生world-options测试通过。

本轮功能候选身份集中在build/phase1-grand-closeout/stage0-identity.json，未混入上一轮冻结B。1920×1080、独立小世界、不装Extra/Voxy、不注入桌面输入。探针调用真实Vanilla选项回调与半透明页面按钮/Apply；4份实际配置文件串入下一冷启动，检测原生呈现日志。尚不代表设置页面人工目检或正式性能验收。

| 窗口 | coverage | optical_guides | VSync | 最终原生present mode | 结果 |
| --- | --- | --- | --- | --- | --- |
| 写入/Apply | layered | false | false | 1（MAILBOX） | 通过 |
| 冷重启读取 | layered | false | false | 1（MAILBOX） | 通过 |
| 写入/Apply | blend | true | true | 2（FIFO） | 通过 |
| 冷重启读取 | blend | true | true | 2（FIFO） | 通过 |
| 写入/Apply | stochastic | true | false | 1，未完成结算 | 新X-11停止，不计通过 |
| 冷重启读取 | stochastic | true | false | 未运行 | 保留待测 |

逐窗启动前与期间环境已保存在build/phase1-grand-closeout/environment-stage0-*；4窗结果及实际配置包见stage0-settings-progress.json。首次探针参数错误发生在创建进程前，已单列NOT_LAUNCHED与回收清单，未算成实机失败或通过。

SER与ReSTIR已合并至[独立探索待办](../project/backlog-gpu_exploration.md)，旧文档链接同步更新。

### Stage 1A 光照所有权实现与验证边界

核查当前NeoForge 21.1.259实际字节码：Sky/Block的copy整图克隆Long2ObjectOpenHashMap；LayerLightSectionStorage在区段首次写入时复制DataLayer，通过volatile visibleSectionData发布，并禁用读侧两项可变缓存。本轮只对ClientChunkCache所属存储启用256页区段索引；发布复制小型页引用表，首次改页才复制该页哈希表。保留原版DataLayer写时复制、volatile发布和读侧缓存禁用，服务器仍走原版。Sky列高度表暂保留原版独立克隆。

实现已编译，3项随机增删/历史版本/四读者并发及DataLayer值隔离测试通过；2项权威字节码测试确认当前上游直接索引访问均被覆盖、读侧缓存先禁用再发布。尚未在带此实现的客户端启动，也无本轮JFR或性能结论；未写stage1-cpu-milestone.json。

上一轮B的独立JFR明确区分两类分配：Sky/Block整图克隆与SimpleBitStorage.copy；后者实际来自RenderChunk的PalettedContainer快照，不是光照页表。该残余未修改，后续须独立验证，不能将页表单测等同于GC问题已解决。

### 新X-11停止证据

停止用例为conformance-takeover/result/phase1-grand-closeout/stage0r1-settings-persistence-write-stochastic-true-false-20261207-130919。原始SYSTEM_MEMORY_STOP.json不改写，SHA-256为`c33a6f801582535ec22a9afeda8aaf65147b58c3d901e95a99b8d68df76d8fd5`，对应索引在build/phase1-grand-closeout/safety-stop.json；本事件未登记为已批准恢复。

| 时间（北京时间） | 证据 | 提交余量GiB | 物理余量GiB |
| --- | --- | --- | --- |
| 13:09:10.359 | 启动前独立环境快照 | 53.018 | 74.384 |
| 13:09:56.217 | 守卫最后有效读数 | 47.359 | 72.524 |
| 13:09:59.322 | 独立环境采样 | 14.804 | 40.071 |
| 13:10:03.543 | 独立环境最低读数 | 7.663 | 32.715 |

守卫超过1.25秒无新采样，以memory sampler heartbeat expired停止，终止等待另有TimeoutExpired记录。独立采样证实随后明显越过32GiB硬线，不能认定仅为误停。同期日志有chunk worker failed with VkResult=1，未检出VK_ERROR_DEVICE_LOST；进程归属采样超时，瞬时占用来源未知，不将事后进程快照当作事发归因。已核对无本轮客户端残留，未自动重试、未调整守卫或操作用户进程。

停测后保留Stage0原生符号归档，CodeView age456与功能包内DLL匹配，完整PDB/ZIP哈希见stage0-symbols.json。两处生成缓存共581,757,560B逐文件匹配冻结JAR后移入Windows回收站，清单为stage0-cache-retirement-plan.json与完成回执；未清理Native增量缓存、故障实例或历史原件。

双仓Markdown及严格离线合规均0失败/0警告，检查Radiance 2420文件、Extra 452文件。首次主仓检查因进程注入的Git配置导致Git清单失败、退回全目录扫描而报42项；保留失败日志，随后仅在该命令进程设置GIT_CONFIG_COUNT=0，按标准Git清单核验通过，未改模板、忽略规则或冻结证据。此为静态收尾，不是Stage3全矩阵已完成。

### 精确恢复与同步修复

用户批准原始标记c33a6f80…f76d8fd5对应事件，新增recovery-130959.json并核对停止回执SHA，未改原始停止文件。只读复核System日志13:09:56.152–.153的3条nvlddmkm Event13与1条153；用户另提供WER LKD_0x141/Watchdog转储归因。本次线程40秒Application查询未取得WER条目，不把该项记为自行复核通过，也不再将瞬时40GiB占用猜作应用泄漏。

FSR3销毁上下文两处等待及LoadingRenderer三处等待统一走Framework::waitDeviceIdle，由副队列互斥与提交保持外部同步；Device最终销毁的低层等待也持同一锁。新增静态守卫限定裸等待只能位于Framework与Device的同步边界。[Vulkan规范](https://docs.vulkan.org/refpages/latest/refpages/source/vkDeviceWaitIdle.html)要求设备所建队列的主机访问进行外部同步；静态竞态已核实，测试中零事件仍不能单独证明驱动全部故障已消失。

ChunkBuildWorker新增可嵌套、可移动的暂停护栏：等当前步骤结束，暂停后续步骤；重建窗口在排空两队列后仍持有至swapchain/pipeline完成重建，世界初始化与卸载也覆盖同一边界。未销毁调度器或丢弃待构建队列；暂停等待不持区块发布、pipeline或队列锁，停止可以唤醒暂停中的worker。压缩查询在真实构建栅栏之后使用64_BIT|WAIT_BIT，[查询规范](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetQueryPoolResults.html)说明缺少WAIT_BIT时可返回非错误VK_NOT_READY；真实设备丢失仍沿既有单调错误状态上报。

memory_guard在终止自有进程后有界读取近一分钟nvlddmkm 13/153与Application LiveKernelEvent摘要，查询失败单列，避免阻塞保护线程或覆盖首个停止原因。11项守卫/事件测试、3项相关Native测试、9项Java回归、原生构建及verifyRelease通过；尚未替代最终完整Host/GPU门禁。

恢复功能包只冻结一套，完整身份见recovery-identity.json。新隔离目录p1g0r保留原失败实例；首次恢复登记转接及旧实例边界均在创建客户端前修正，失败日志单列。stochastic写入窗已通过，实际present mode序列2/2/1，FSR3分派已确认，Windows摘要为空；冷启和九轮活跃构建下切换继续验证，不重跑原先已通过的四窗。

### 恢复前存储收敛

两仓先压至14.992GiB、仓外4.851GiB再启动实机。age456 PDB由373.0MB归档无损重压为51.0MB，原始PDB SHA不变；125份closed-text归档全部成员逐SHA核对后重压，原CSV/日志内容和读取路径不变，净省238.97MiB。两个已通过optical-motion旧归档仅退役浮点读回，保留PNG/WebP、日志、SPIR-V和数值结果；结束验证的无用启动JFR及可重建包/SDK副本按清单入回收站。contact-faces只退役启动JFR，其旧缺面原图、配置与日志仍保留，未恢复门禁。

所有替换前的旧容器和缓存均经Windows回收站退役。未动冻结B、P1-1b/S5构件、三景输入、两份Voxy故障原件、原始X-11证据或Native增量缓存。通过窗口产生的owned-cache.zip为可重建编译/管线缓存，退出后仅保留索引并回收，以满足下一窗启动前软线。

### 恢复验证完成与 Stage 1A 续推

恢复后stochastic写入及冷启均通过，present mode均为2/2/1；FSR3活跃区块构建下九轮blend/layered/stochastic及VSync切换通过，busyApplies=9、submittedBatches=156。三窗均确认FSR3分派，无VkResult=1或设备丢失，Windows摘要可读取且未记录到新的13/153或LiveKernelEvent。逐窗环境与完整回执在stage0-recovery-complete.json；不据此声称全部驱动故障已根治。

区段调色板旧弱引用缓存会在源内容未变时被GC回收，造成SimpleBitStorage重复复制。新增GC对照测试先在旧实现失败，改为源区段持有当前版本不可变快照后通过；修改时清除源引用，工作线程已持有的旧快照不变，版本和值同一volatile对象发布。8项调色板/光照所有权测试和Java发行核验通过，尚无本轮快飞GC或性能结论。中间候选stage1a-identity.json复用恢复功能包的原生DLL与着色器包，新增原版服务器逐点光照对照探针，不混称终局B。

专用光照探针前两窗失败保留：第0轮客户端(-20,67,-20)的BLOCK为0、服务器为6，不能将原有单测通过视为实机光照等价。首窗未细分等待原因；第二窗补足差异点记录，仍未收敛。正以安全修复后的旧Java基线运行同一探针，并补查客户端区块/光照数据是否实际加载，尚未裁定为分页索引回归或夹具问题。

随后原版哈希表旁路对照完成19,984,054行索引/旧快照检查，未发现分页索引偏离。该探针只在lightIndexOracle标志开启时织入，不进入性能窗。四轮中后三轮与服务器值一致，首轮仍存在启动发布差异；补上“未修改的初始客户端/服务器光照数组连续2秒一致”屏障后，安全A及当前候选各四轮均严格通过，每侧3,872个值与原版服务器及另一侧完全相同。单轮20秒上限和逐值相等要求未放宽，原失败窗保留。见stage1a-light-validation-summary.json；不能把早期未同步窗口改记为通过。

为避免旧同步缺陷重新进入性能A侧，stage1a-safe-baseline-runtime-identity.json只替换上一轮B的core.dll及对应runtime.index哈希，其余包条目逐字节保持不变。两侧显式开启optical_guides与staged_optical_guides；新旧着色器包逐条目核对，仅configs.json默认值不同，GLSL不变。此A为安全修复派生基线，不声称与上一轮完整B哈希相同。两侧共用修复后的原生DLL，匹配age457 PDB已冻结并逐整流SHA验证，见recovery-symbols.json。

### 当前冷构件与恢复入口

上一轮冻结B、停止时Stage0功能包、恢复功能包、首版Stage1A、高位哈希修正版及安全A的完整JAR已按ZIP原始记录共享冷存储；所有原始JAR整流SHA逐一重建校验通过，原身份JSON、匹配PDB、故障标记及日志不改。当前权威清单为build/phase1-grand-closeout/stage1a-cold-products-v6-relocation.json，独有记录在stage1a-cold-products-v6.zip，共用记录引用不可改写的stage1a-palette-cow-product/radiance.jar。真实调色板COW可直接使用；更换冷存储依赖前不得退役该基底。安全A再次采集前须先恢复safe-baseline。P1-1b原JAR和PDB载荷也逐SHA保存于该索引，未改变匹配身份。

需要旧原路径时按需恢复一个产品；参数baseline、stage0、recovery、stage1a、hashfix、p1b、safe-baseline分别选择上一轮B、停止功能包、恢复功能包、首版Stage1A、高位修正版、P1-1b及安全A JAR。恢复前仍应预估额外约0.18GiB，不重复保留已结束窗口的缓存；P1-1b符号的原始PDB SHA与归档入口单列于索引。

```powershell
python -B -X utf8 D:\Workspaces\Scratches\RadianceP01\p1grand_restore_prior_product.py baseline
```

原大容器及精确重复包装经Windows回收站退役；额外回收四个已通过设置窗的编译/管线缓存70,140,479B，原配置、日志、数值报告与缓存索引保留。未回收失败光照窗的唯一诊断数据，Native增量缓存不动。

### Stage 1A 首轮分配与帧时间结果

首版候选六个独立JFR诊断及六个FRAME_ONLY快飞窗完成，均为安全A1/B/A2。JFR不是正式性能窗；首个分配采样权重包含录制前累计量，统计明确排除每线程首个ObjectAllocationSample，不能误当成FrameProfiler或粒子瞬时分配。六份原始JFR逐整流SHA无损归档至stage1a-independent-jfr.zip，分析JSON保留。

| 场景 | 整图索引A1/A2加权MiB | 分页B加权MiB | GC最大暂停A1/B/A2 ms | FRAME_ONLY均值A1/B/A2 ms | P99 A1/B/A2 ms |
| --- | --- | --- | --- | --- | --- |
| City | 2744.45 / 2576.47 | 831.28 | 27.296 / 26.585 / 25.652 | 16.117 / 16.764 / 15.490 | 38.865 / 40.212 / 34.938 |
| Remix | 4949.35 / 4022.57 | 1697.13 | 26.753 / 27.959 / 27.587 | 19.119 / 19.354 / 18.923 | 41.469 / 40.915 / 40.964 |

这些采样权重仅估算分配量，不是逐类精确计数。City两侧均值漂移0.627ms，不能裁定稳定收益；Remix漂移0.196ms，候选净慢0.333ms。整图复制显著减少，GC暂停尚未改善，不能按分配缩减宣称任务达标。

排查发现首版页号与Fastutil页内桶都取混合哈希低位，造成同页键的线性探测聚簇。新增真实32区块半径、24区段高度网格测试，旧实现平均探测下界61.905次并失败；页号改取高8位后为1.191次并通过，其余随机/并发光照测试也通过。修正仅替换一个GAME类，其他Java/Native/GLSL条目逐一核对不变，身份见stage1a-hashfix-raw-identity.json；实机四轮3,872个光照值全部与服务器一致，Windows GPU事件摘要为空。包装保留原始SDK压缩记录以便冷存储共享，不扩大测试变量。

哈希修正两图夹逼已完成：City均值15.216/15.891/15.457ms，P99为35.134/36.910/36.578ms；两侧漂移0.241ms，候选仍净慢0.554ms。Remix均值19.974/18.548/19.198ms，P99为42.021/40.730/40.295ms，两侧漂移0.776ms，不能裁定稳定收益；修正查找聚簇尚不足以解决全部CPU瓶颈。

### Stage 1B–C 实现中的边界

源区段持有调色板快照虽消除GC后重复复制，仍保留一份重复位存储。本轮实现只在后续首次写入时分离Data，覆盖set/getAndSet、扩容和网络read，普通非渲染copy仍保持深拷贝。所有权静态测试及真实变换容器探针已通过：五种调色板规模、四读线程、旧版本不变、普通深拷贝与网络read共核对5,283,840单元。候选身份stage1a-palette-cow-r2-identity.json，保留原始SDK压缩记录，未混入Stage1B/C改动；与安全A共用同一Probe做新六个JFR及六个FRAME_ONLY夹逼。

首个COW窗仅合成检查通过，随后Minecraft.disconnect/ChunkMap.processUnloads卸载超时；线程栈、超时和完整Windows事件摘要保留，无新GPU事件或内存停测，不将该窗改记通过。探针r2先执行原四轮光照循环再执行同一调色板检查，让世界自然完成加载；产品卸载逻辑与原时间门槛未改。r2窗口正常退出，光照3,872值与调色板检查全部通过，见stage1a-cow-palette-r2-complete.json。

同Probe的COW六个JFR已完成，正式FRAME_ONLY另采，不把诊断窗耗时混入性能：

| 场景 | 索引/天空/调色板采样分配A1 / B / A2 MiB | GC总暂停A1 / B / A2 ms | GC最长暂停A1 / B / A2 ms |
| --- | --- | --- | --- |
| City | 3177.74 / 721.38 / 3366.45 | 1153.616 / 1324.873 / 1248.101 | 39.013 / 32.657 / 26.143 |
| Remix | 6077.50 / 1426.96 / 5989.54 | 1373.908 / 1160.173 / 1283.321 | 49.278 / 27.211 / 29.581 |

分配为排除每线程首个采样后的加权估计；未出现某分配桶不表示实际分配为零。City GC未改善，Remix本组较低，但两侧最长暂停本身波动明显，不能据此宣称已消除GC长帧。全部六窗正常退出，Windows GPU事件摘要均可读取且为空；原始输入与逐窗环境在stage1a-cow-jfr-complete.json登记。

Stage1B源码将邻列失效扫描转入已有有界列队列、合并重复邻列，并保留region版本立即失效；相同优先级档位不再拆建环。持久缓冲名称只操作已加锁的名字空间，绘制包在生产侧持有解析后的shared_ptr，不再为分配/释放名字等待上一帧；其他缓冲写入仍走原所有权边界，新静态合同通过，尚未Native编译或实机计时。

Stage1C源码复用全PT的单位棱柱BLAS，保留端点RGBA、固定物理厚度、端帽、发光、查询mask与源绘制调色；实体调试线仍执行动态来源回调，F3+G按世界/资源代际声明局部网格，跨区块只更新双精度实例位置，源颜色与线宽仍逐帧读取。Stage1A/B/C的34项相关Java测试及Main/Probe编译通过，Native新改动、线条实机计时与目检仍待验，不宣称已验收。

### Stage 1D 当前源码核销与原型

干净基线ExtraMixinPlugin已登记Create 6.0.10 PlayerRendererMixin与HumanoidModelMixin的精确类字节。前者只在CustomArmPoseItem返回非空时覆盖getArmPose；共同玩家路径仍调用原setModelProperties，后者的setupAnim回调仍执行。因此覆盖表的“待翻译、玩家退回”已改为真实源码状态，另补实际输入字节与调用链测试；本轮实机持物姿态尚未核销。

Outliner的实际AABBOutline.renderBox会按相机是否在框内改变膨胀方向和剔除，不能直接缓存任意一帧顶点。新增局部定义原型只接受原确切AABB类，按边界、框内外、颜色/alpha、线宽、纹理和剔除参数判变；动画轮廓和未知子类继续原捕获。局部定义复用共同LocalModel，保留WorldScene既有有序表面alpha与lightning命中组及完整WORLD查询，源DrawState仍实时读取，世界/资源换代和来源移除关闭实例。加载类审计仍拒绝未知修改，参数accessor的本轮精确字节登记待编译后生成。新增原Catnip渲染器几何对照测试；这些新公共API和Extra改动尚未编译或实机验证。

### 本轮安全点存储复核

冻结原压缩记录共享及六份JFR无损归档后，两仓14.977GiB、仓外4.851GiB再启动哈希修正版验证；提交余量71.365GiB。关闭光照探针仅回收可重建的owned-cache.zip，原失败数组、日志、图像和停止原件保留。

一次清理误纳入两份Voxy故障实例的22个SDK副本，随后已全部经Shell回收站按原路径恢复，SHA逐项一致，见stage1a-protected-sdk-restored.json；未改故障日志/转储。通用回收脚本现显式禁止这两份实例路径，后续不再触碰它们。

### 18:42:51 新 X-11 停测

2026-12-07 18:42:51.976，COW City FRAME_ONLY A2触及availableCommit绝对硬线，守卫采样31.795GiB、物理余量50.560GiB。新原始标记位于performance-vanilla/result/phase1-grand-closeout/stage1a-cow-city-frame-a2-FRAME_ONLY-r32-1440-20261207-184027/SYSTEM_MEMORY_STOP.json，SHA-256为a91135abe003d89ec2e1561c3fcaecdaf5f01dc5d197b5d25b26a58577d83c2a。原始停止文件、日志及近一分钟Windows事件摘要不改；新收据为build/phase1-grand-closeout/safety-stop-cow-184251.json，旧13:09标记、safety-stop.json与其恢复登记逐SHA复核未变。

本次摘要可读取，nvlddmkm 13/153与LiveKernelEvent条目为空，控制台未出现VK_ERROR_DEVICE_LOST或chunk worker failed；这只说明本轮有界取证未记录到相应GPU异常，不据此把整机提交增长归因给具体进程。停止前客户端privateBytes峰值约15.68GiB；停止后的内存回升不构成自动恢复依据。没有因为日常后台负载跳过窗口，停止原因是实际越过用户批准的32GiB硬线。

停测后只归档八个成功窗，原JFR/CSV/日志逐SHA验证后移入回收站，净省119.14MiB；新停止结果目录保持原样。故障客户端中146个SDK/算法包副本257,018,226B及303个与冻结城市输入完全相同的文件85,216,487B，按逐文件SHA引用原输入后入回收站，独有世界修改、配置与日志不动。安全A也按原完整JAR流转入冷存储；拆分ZIP头部没有带来进一步空间收益，不作为优化成果。所有冷产品和P1-1b符号逐SHA复原检查通过，COW基底和Native增量缓存不动。

六个JFR及City正式A1/B已完成；正式A1为17.755ms、P99 42.610ms，B为17.939ms、P99 40.509ms。A2没有完成，不能计算可信夹逼净益；Remix三个正式窗未启动。两个仅等待完成标志的后续Native/Java构建控制器已按确切自有PID停止，尚未启动构建。新Stage1B Native、最新Stage1C声明退休与Stage1D公共API/Extra原型均保留源码、未编译或实机验收。按照X-11等待本次新事件明确恢复，未自动重试或调整守卫。

停测静态格式与文档/严格离线合规通过：Radiance检查2433文件、Extra检查454文件，均0失败0警告；不替代新原型的编译、CTest或实机验证。主仓14.740GiB、Extra0.407GiB，合计15.148GiB、仓外4.851GiB；保留故障独有证据后仍超软线0.148GiB，未超过20GiB硬线，实机恢复前须继续收敛。两仓Git状态分别78/7项，源码与未提交改动保留。静态收口环境与状态以stopped-closeout-184251.json为准，周额度常规30%暂停线不变。

## 结论

Stage0恢复验证已闭环。Stage1A光照与真实调色板COW正确性通过，六个JFR和两个正式窗完成；City A2于18:42:51触及32GiB硬线，新X-11已保全并停测，夹逼不完整。Stage1B/C先前相关Java测试通过，最新源码及Native/实机门禁待验；Stage1D及Stage2–3未完成。未写stage1-cpu-milestone.json，不存在新的终局冻结构件或性能达标结论。
