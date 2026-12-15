# 城市性能诊断与游玩回放

## 目标

对冻结城市区分 CPU、GPU 与等待，测量连续输入、区块到达、实体战斗、材质变化与界面切换。原版对照不混入第三方游戏模组。需要子空间的路线单独登记 Extra 和外部输入，不与纯原版计时混用。逐窗记录同期主机负载。

## 运行

从仓库根目录先编译探针；依赖任务可能重包组件，运行器始终使用冻结产品，不使用该重包结果：

```powershell
.\gradlew.bat :version:1.21.1-neoforge:probeClasses :version:1.21.1-neoforge:probeTest
.\gradlew.bat :render_diagnostics:runVanillaPerformance -Pcase=r32-1080
.\gradlew.bat :render_diagnostics:runVanillaPerformance -Pcase=r32-1440
.\gradlew.bat :render_diagnostics:runVanillaPerformance -Pcase=r24-1080
.\gradlew.bat :render_diagnostics:runVanillaPerformance -Pcase=r16-1080
.\gradlew.bat :render_diagnostics:runVanillaPerformance -Pcase=report
```

每次恢复同一个城市 ZIP，保持原相机、模拟距离和画质，只改变窗口尺寸或渲染视距。至少预热 60 秒并要求队列连续平静 10 秒；先 FRAME_ONLY，再 TIMED，最后 JFR_ONLY。详细 native TIMED 限 10 秒，避免先前出现过的原始表容量耗尽；其他窗默认 30 秒。自动实例静音、无焦点控制与输入隔离，关闭 FG 的既有夹具设置保持不变。

原阶段 6 的历史 ABBA 见[替代实验](../../documents/research/experiment-vanilla_renderer_replacement.md)，已被收尾候选取代的旧二进制不再作为可执行默认值。当前产品、基线与探针从下文阶段 3 的冻结清单读取，不继承上次运行的全局路径。每窗仍保留 p95/p99、CPU、GPU、阶段及干扰数据，不把帧数不同的进程拼成一个样本。

2026-10-20 有一次分析任务与 24 视距重叠，已在 `result/analysis-interference.json` 留痕；补充窗口使用以下命令，不是新候选或完整性能矩阵：

```powershell
python -X utf8 components/render_diagnostics/benchmark/vanilla_performance.py r24-1080 --plan throughput
```

JFR 解析在客户端全部关闭后进行，使用 `components/render_diagnostics/benchmark/jfr_cpu.py <录制文件> <输出文件> --skip-allocation --jfr-tool <JDK的jfr.exe>`；录制与工具路径从该案例和启动 JDK 取值。执行样本保留深栈，allocation 不在本轮分析范围，原始 JFR 仍保留。

第一节阶段 3（原阶段 7）先在已正常保存的楼内入口做短窗来源核销，不把计数窗口用于性能结论：

```powershell
python -X utf8 components/render_diagnostics/benchmark/takeover_instancing.py census
python -X utf8 components/render_diagnostics/benchmark/takeover_instancing.py analyze-census
```

候选的限定复核用 `census --product <仓库内发行包路径>`，结束后恢复人工入口原包和设置。来源探针不修改原版 renderer 或 ModelPart；云的单独驻留构建与动态实体提交分别计数。首次原始数据仍保留其计数范围差异。

在 `takeover-instancing/manifest.json` 固定产品与探针、`result/instancing/fixtures.json` 固定输入后，只执行一组楼内 r8／1080p、城市 r32／1080p和1440p的 ABBA：

```powershell
python -X utf8 components/render_diagnostics/benchmark/takeover_instancing.py prepare-fixtures
python -X utf8 components/render_diagnostics/benchmark/takeover_instancing.py pairs
```

基线是阶段 2 收尾验收包；沿用原世界内容、动画、质量和模拟设置，只控制规定的视距／分辨率。每个进程先 FRAME_ONLY 20 秒，再 TIMED 10 秒；并行游戏和整卡遥测逐窗记录。运行器仅跳过清单中已完成的进程，不自动重复失败；自然设备丢失停止整组。冻结输入不在 A／B 之间重新保存。

### 可重复的游玩路线

[路线定义](task/playthroughs.json)只包含动作、时长与相机参数。每次从同一份世界归档解包，在隔离的单人服务器里按键移动、切换视角、生成实体或搭建结构。所有动作和采集代码只在探针及验证工具中。计时包含真实游戏逻辑，生物 AI、区块到达次序和服务器刻不保证逐帧相同。

| 路线 | 夹具 | 实际动作 |
| --- | --- | --- |
| `city` | Newport City | 静止、转头、玻璃幕墙、放大、快速飞越 |
| `remix` | RTX Remix Castle | 城堡、转向塔楼、跨区块飞行 |
| `arena` | Newport City | 冲刺跳跃、20 只旋风人及特写、混战、逐段搭建玻璃廊道 |
| `packs` | Newport City | 从 SPBR 切换到 RTX Remix 再恢复，重载与稳态分别计时 |
| `parallax` | Newport City | 在砖墙、玻璃和远景同机位依次测视差开、关、恢复 |
| `sunrise` | 倾斜子空间存档 | 转头回看、街景、放大及玻璃内机位 |

从仓库根目录执行。下例使用本机 2026-12-15 冻结的输入。换机后将变量指向本仓的已验证发行包、以 `world/` 为根的冻结存档 ZIP 及含 `options.txt`、`radiance/` 和 `resourcepacks/` 的独立设置 ZIP。测试期间不改这些输入。资源包路线用同目录的 `b1ssx.zip`，须提供两套材质。城堡用 `remix-dense-world.zip`。子空间用 `result/sunrise/newport-sunrise.zip`，另传 `--extra` 和对应发行包，使用登记的依赖。

```powershell
.\gradlew.bat :version:1.21.1-neoforge:probeClasses :version:1.21.1-neoforge:preparePackagedClientRun :render_diagnostics:benchmarkAgentJar
.\gradlew.bat -I components/render_diagnostics/benchmark/takeover_classpath.init.gradle dumpTakeoverLaunchClasspath
$Product = 'build/release/0.1.5-alpha/radiance-1.21.1-neoforge-0.1.5-alpha.jar'
$Fixture = 'validations/performance-scene_replay/result/execution150/inputs/city-dense-world.zip'
$Settings = 'build/playground/input/b1ss.zip'
python -B components/render_diagnostics/benchmark/playthrough.py city --product $Product --fixture $Fixture --settings $Settings --mode FRAME_ONLY --height 1440
python -B components/render_diagnostics/benchmark/playthrough.py city --product $Product --fixture $Fixture --settings $Settings --mode TIMED --height 1440
python -B components/render_diagnostics/benchmark/playthrough.py city --product $Product --fixture $Fixture --settings $Settings --mode FRAME_ONLY --height 2160 --rr-mode performance
python -B components/render_diagnostics/benchmark/playthrough.py compare $A1 $B $A2
```

视距 32，输出高度可选 1440 或 2160。首段预热至少 15 秒，每段不少于 120 帧，采样结束后再截图。工具校验每张 PNG 的结构和输出尺寸，拒绝混入菜单的游玩段。窗口失焦的帧数单列在 `unfocusedFrames`，仍计入统计。`FRAME_ONLY` 测体验，`TIMED` 用于拆分开销。性能比较按同路线、同输入、同采集模式做 A1 / B / A2。不要拼接切换前后的 FPS。

每行启动命令独立执行，先检查[内存守卫与停测记录](../../documents/development/debugging-gpu_diagnostics.md)。本机的 `b1ss.zip` 使用 SPBR、半透明随机覆盖、介质随机采样、视差开启、反射 12 次、折射 8 次、关闭插帧与垂直同步。`--rr-mode` 只改隔离实例内的重建档位，省略时沿用输入。

默认使用项目 JDK 21。要复核玩家使用的运行时，可用 `--java system` 选择当前环境 `PATH` 中的 `java.exe`。对照前检查 `console.log` 的 JVM 名称和版本。工具拒绝把不同运行时、垃圾回收器或 Java 环境参数混为同条件对照。

`playthrough-pauses.json` 按帧起点和下一帧起点之间的区间，对齐各段最慢十帧与 `pg-pauses.log` 中的 JVM 安全点，同时保留非垃圾回收的暂停原因。只计重叠时长，时钟分辨率为 1 ms。安全点总时长包含线程到达安全点的时间，不能将它全部归因于回收器，也不能与帧内的 CPU 等待直接相加。

`render-path.json` 记录实际 SER 和 RR 视口。标题界面可能先按桌面工作区建立窗口。以 `CITY_COMPARISON world-ready` 时生效的视口和此后全部视口为准，逐帧核对输出，完整日志中不能有 RR 求值失败。平衡档要求内部尺寸 1485×835 或 2227×1253，性能档要求 1280×720 或 1920×1080。

比较命令只读三个完整结果目录，不启动游戏。`$A1` 和 `$A2` 使用同一基准构件，`$B` 使用待测构件。按时间顺序传入。工具复核存档和探针哈希、设置、资源包、路线、实测镜头、诊断开关和帧表，拒绝混入中断或换过配置的结果。输出中 `BMinusMidpoint` 是 B 耗时减去两侧基准的平均值，`A2MinusA1` 标出两侧漂移，单位均为毫秒。资源包重载耗时单列在 `runs` 的各段 `reload` 中。

也可以在同一个发行包上比较内置 Default 的一项设置。例如在三次运行中依次选择“随机覆盖”“分层合成”“随机覆盖”，然后执行下面的命令。`variation` 会给出实际生效的值、设置文件和输入归档的哈希。只有指定属性及其所在文件、归档的哈希允许不同，且三者都必须变化。两侧的设置仍须完全相同。每次运行都要在进图时及其后观察到唯一的成像路径，两侧路径一致。查看每轮的 `imaging` 识别分开处理主次光线的 `primary-secondary` 和合并处理的 `unified`。即使设备的 SER 等级相同，改档也可能切换路径。

```powershell
python -B components/render_diagnostics/benchmark/playthrough.py compare $A1 $B $A2 --attribute coverage_mode
```

用 `playthrough.jsonl` 核查实际位置、动作与切换。`playthrough-report.json` 记录平均帧率、帧间隔分布、最差完整滑动一秒内的帧数、超过两倍中位数、超过 1/30 秒及超过 50 ms 的帧数。按帧起点统计，首帧之前的空档不计。同步列出主队列时间、整机 CPU 和 GPU 负载、显存使用与最低可用物理和提交内存。整卡负载包括其他程序，主队列按完整的完成时间桶汇总。

`view.fovY` 记录渲染器收到的垂直视角范围。飞行和冲刺会改变它。`viewDeltas` 按每秒中点起的第一帧比较相机位置、朝向和视角，并给出采样时差。先核对这些偏差，再解读帧率差。

每段的 `slowIntervals` 列出最长的 10 个起点间隔和对应机位。第 N 行的工作对应第 N+1 行的 `start_interval_ns`。在 `TIMED` 中，`waits` 按实际等待者和工作帧号关联两侧的唤醒延迟、执行耗时、场景准备总时长及最慢准备分项。`module` 同时记录工作帧中 CPU 自耗时最长的管线模块及其同帧 GPU 耗时。CPU 侧计时含等待，区间可能重叠，不可相加。空值表示没有对应记录，`FRAME_ONLY` 不作细分归因。

### 接管层增量工作续项

2026-10-24 的来源登记候选只比较未安装来源的重复探测，保持原有模型、动画与完整场景。先完成 GAME／probe 自动测试和 distributedJar，再冻结实际构建与探针，执行一次 32 视距 1080p ABBA：

```powershell
python -X utf8 components/render_diagnostics/benchmark/takeover_incremental.py prepare
python -X utf8 components/render_diagnostics/benchmark/takeover_incremental.py pairs
python -X utf8 components/render_diagnostics/benchmark/takeover_incremental.py report
```

入口复用上面的正常保存、源资格、产物身份、队列平静、干扰记录及失败停止机制。冻结清单已存在时拒绝替换；不把缺席来源判定写成完整增量实例已完成。当前来源与归因窗的结果见[本轮研究](../../documents/research/experiment-takeover_incremental_work.md)。

已撤回生产集成的静态区段 CPU 记录原型保留独立清单 `takeover-incremental-scene/manifest.json`。当前工具只重算历史证据，不再运行旧包；完整源码、实验测试及当时的运行器在[研究记录](../../documents/research/experiment-takeover_incremental_work.md)引用的快照中，恢复实验需单独授权：

```powershell
python -X utf8 components/render_diagnostics/benchmark/takeover_incremental.py report-scene
```

当时 verify-scene 每帧比较缓存与原生成器的完整实例记录及历史，保留正常 F3+T／保存关闭门槛；正式 ABBA 关闭双执行检查。同一个发行包通过单进程环境 `MCVR_STATIC_INSTANCE_CACHE=0/1` 选择 A/B，缺席来源修正两边始终保留，不混入第一组收益。该原型仅省 CPU 记录生成，未消除完整 TLAS 输入、GPU 构建或全部元数据比较。

最终候选在完整构建／自动检查后冻结并执行一次不计时的城市加载、F3+T 与保存关闭。此入口拒绝覆盖已有最终清单，不重跑性能对照：

```powershell
python -X utf8 components/render_diagnostics/benchmark/takeover_incremental.py final
```

### 使用者配置的加载全链路

2026-10-24 新基准使用 `prism_rendering_baseline`，保留实际视距、模拟距离、DLSS SR、SHARC、独立着色器参数和调度设置。世界沿用已冻结的纯原版城市，不复制或修改正在使用的世界。产品使用已验证的最终候选，探针单独构建并固定：

```powershell
.\gradlew.bat :version:1.21.1-neoforge:probeClasses :version:1.21.1-neoforge:probeTest
python -X utf8 components/render_diagnostics/benchmark/loading_chain.py prepare --distance 32 --resolution 2160 --runtime --manifest validations/performance-vanilla/result/loading-chain-runtime-manifest.json
python -X utf8 components/render_diagnostics/benchmark/loading_chain.py run --manifest validations/performance-vanilla/result/loading-chain-runtime-manifest.json
```

从打开世界开始连续记录，进入后在逻辑服务端执行 `tp @s 0 512 0 facing 0 0 0`，按原版命令语义落在 `(0.5,512,0.5)`、朝向目标点，保持夹具原有创造飞行，不移动。使用者追加要求将本轮调整为 32 视距、3840×2160，其他画质与调度配置保留；自动实例继续覆盖主音量 0、失焦不暂停和窗口模式。先前 16／1080p 运行按使用者决定作废，不参与性能结论；其中发现的探针坐标判定和异步写盘收尾缺口在重测前修正。所有 Java/native 队列为空、磁盘读取／生成／客户端到达计数持续 10 秒无变化后，记录另外 20 秒平静窗口；最多 240 秒，未取得平静明确报告未取得。停止采集按帧边界执行，等待统计写盘后正常退出。平静不等于视觉收敛或完整显示证明。打开世界时嵌套加载帧合入外层墙钟，不覆盖外层计时；初始加载与传送的边界帧不作为固定视角稳态帧。

保留完整时间轴、帧与工作线程计时、异步 GPU 返回样本、区块批次墙钟与进度。逐区段 trace 会改变场景准备，正式性能入口保持关闭；批次提交至完成包含排队和轮询，不作为纯 GPU 构建。每区段首次使用身份、服务端请求／I/O／解码精确拆分仍是覆盖缺口。JFR 仅采样、上限 32 MiB，不将样本比例当作精确独占耗时。正常保存关闭、来源资格与完整 STATUS 分别检查；设备丢失保全并停止，不自动重试。

正式基准另读 `prism_runtime_baseline`，使用源实例继承的 512 MiB 初始／16 GiB 最大堆；Java 同为 Eclipse Adoptium 21.0.11，源额外 JVM 参数为空。首个有效 32／4K 案例沿用了项目默认 8 GiB，只作为独立初测，不与对齐运行混合。`prepare` 拒绝覆盖已有冻结清单；重复测量只能在明确授权后使用同一清单显式运行，不自动重试失败。

### 区块流水线的 1080p 对照

当前完整加载比较采用全程 FRAME_ONLY，短热点采集才使用 TIMED／JFR。平静判据还要求 native 区段输入、批次准备、提交与完成的区间计数无变化，防止短批次在两个空队列采样间漏过。既有 4K 历史结果不重写。

先按上面的 Gradle 命令构建探针和发行包，再使用未占用的清单名和运行标签；下面的 `<name>`、`<case>` 与 `<product>` 分别为本轮新名称、唯一进程标签和仓库内已构建发行 JAR 路径，冻结后不得覆盖：

```powershell
python -X utf8 components/render_diagnostics/benchmark/chunk_pipeline.py freeze-probe <name>
python -X utf8 components/render_diagnostics/benchmark/chunk_pipeline.py freeze <name> --product <product>
python -X utf8 components/render_diagnostics/benchmark/chunk_pipeline.py run <name> --label <case>
```

`freeze --detail` 是最长 60 秒的独立 TIMED 热点窗，不作为完整加载时间。`freeze --movement` 则在初次平静观察后，从 `(0.5,512,0.5)` 沿 X 方向每 250 毫秒请求一个 8 格步点，到 256 格处返回，再等待平静；最多 360 秒。只保留一个未完成的原版服务端传送，并等待客户端确认，不阻塞渲染线程或跳过步点。此路线是受控流式加载负载，不是玩家步行视觉或输入延迟验收。分析将初始加载、平静、路线和返回后平静分开。

`freeze --interactions` 为独立交互窗：先平静后在区段边界交替正常放置／挖掘石头、玻璃、海晶灯及树叶，再移动 256 格后重复。只修改还原后的验证世界；不强制全区块刷新，不切换游戏模式，不以程序直接改块代替玩家操作。每次记录当时队列，第二窗是否真正处于后台加载按实测状态判断。依赖标脏、修订、原生构建／发布、场景记录与完成帧关联；空几何删除对应完成帧的缺席记录。Java/native 时钟用 JNI 调用前后夹定，保留校准区间和缺失／被合并的操作。追踪会增加槽位巡检，只用于延迟及正确性，不用于正式 FPS 收益；每窗 12 次不足以估计可靠的长期 p99。

每次从同一世界 ZIP 还原；不复用上次已生成的世界。保留随机世界活动、后台干扰和操作系统缓存的局限。工具失败停止且保留 STOP，不自动重试。客户端正常保存关闭后归档原始文本并回收其复制环境。

## 通过标准

游玩回放要求预热、场景顺序、计时模式、镜头、动作证据、截图和正常停机齐全。开场和收尾的渲染设置、资源包顺序均须与输入一致。冲刺要有跳跃，快飞要实际移动，混战要有受伤或死亡，搭建必须完成 36 排并改变至少 720 个方块。通过只表示回放有效，性能是否改善另看原始帧间隔、尖峰和同侧重复误差。

每窗有完整 STATUS 和连续帧号，真实帧间隔、线程 CPU 与 CPU 墙钟分别记录；GPU 以同窗返回的完整帧取分布，不补零，不相加嵌套区间。生产者 profiling Mixin 不得让 PARTS／BAKED／STATIC_STATE 退回；JFR_ONLY 不开启 native 阶段计时。原始表、JFR、进程与整卡遥测归并后，只保留报告引用的数据和摘要。

其他游戏进程与 GPU 占用随窗口对齐，整卡读数不冒充本进程占用。正常保存关闭后回收客户端副本；自然设备丢失先保全并停止，不自动重试，不操作其他项目或 Prism。
