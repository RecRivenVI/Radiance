# 第一阶段性能终局收口与帧时间稳定化

2026-12-06，用户正式批准19:08:30事件恢复并长期调整32/42GiB提交策略。最终B已冻结，120个正式非加载窗、加载三窗和五组sparse画面对照完成；重玻璃稳定夹逼净省1.908ms。五项目标尚未全部达成，不作性能封板；SER扩展独立暂停，不重做已淘汰的GPU-3 #3。

## 问题

以 Step 2 完整构件 A 为对照，保留当前 Step 3.0 目录共享实现，处理 GPU 大头、快速跑图及玻璃墙特写、world_prepare 与加载/同步尖峰。五项目标为 2K Balanced 60 FPS 且尾延迟平稳、4K Performance 60 FPS、4K Balanced 稳定 45–50 FPS、双图快速跑图、玻璃墙特写不明显掉帧。

## 方法

按Wave0→1→2→3顺序，每项实质变化通过单变量A1/B/A2决定留存或撤回；正常后台保持并记录环境。Standard，周额度剩余30%暂停；采用[当前内存策略](../development/debugging-gpu_diagnostics.md#错误收尾)，automaticRetry=false。新故障即保全并停止，不自动重试。

默认 4/3/8、sparse=false、worker=1、slots=3、SER auto（仅 secondary/coverage）、FG 关闭，无 Voxy，基准显式 layered。稀疏间接光作为同构件显式可选对照，默认档位由用户拍板。contact-faces/VQ-02、Voxy、Sable 与后续画质细化延后，原件不动。

完整基线身份沿用 `build/step3-gpu-hotpaths/baseline/identity.json`；原 Step 2 收据与 Step 3 停止证据不改写。本轮流程和中间回执在 `build/phase1-performance-closeout/`，脚本使用仓外 `p1close_*` 前缀。新探针不改变 LoadingChainProbe 的既有阶段与坐标契约。

标准固定/转头沿用S5合同：FRAME_ONLY采12秒，原CityFrameComparisonProbe在vanillaPerformance下将TIMED限制为10秒，均不裁帧；同模式A1/B/A2时长一致，两个模式分表，不能把跨模式差值当作优化收益。新快飞按完整60秒模拟路线，加载按既有360秒安静恢复上限；冻结重放固定warmup20/frames60。每窗原始帧数、实际墙钟、环境与配置随证据保留。

## 发现

### Wave 0 基准与恢复

精确恢复登记和全局停止检查通过，Replay runtime 副本恢复为原 e2aec51d…；原停止收据与现场未改写。9 项内存守卫测试通过。探针构建依赖触发了 Native OFF 构建/安装，另记本轮构建，不将新链接输出冒充旧 DLL/PDB 身份；正式基线 A 仍使用冻结 JAR 内的原 DLL。

新增 PhaseOneRouteProbe，独立 JSON 定义在 `validations/performance-vanilla/task/phase1-routes.json`，不更改 LoadingChainProbe 的阶段号、坐标与时间契约。快飞以服务端20 Hz连续短步推进，60秒模拟时间走完整航线；若服务器降速，记录实际墙钟时长，未完整走完则不接受。每次从同一冻结世界还原，预热先等队列连续安静10秒，最多120秒；快飞可记录为预热超时后开窗，静态玻璃必须安静才采。FRAME_ONLY不加采样期间的每秒详细队列记录，TIMED记录队列与帧token。

| 基准 | 地形核实与固定路径 |
| --- | --- |
| Newport City 快飞 | 冻结存档起点(-94.5,150,182.5)，中心玻璃楼最高采样区段255。航线(-150,275,210)→(130,270,170)→(450,190,220)→(650,150,460)→(460,150,690)→(220,190,650)，先避开楼顶，再经外围水域/植被并转向回望。 |
| RTX Remix 快飞 | 冻结起点(371.5,211,236.5)，城堡采样最高区段223。航线(371.5,245,236.5)→(150,220,240)→(50,220,30)→(-260,160,-150)→(0,150,-450)→(320,220,-310)，含主体、湖岸/外围与回望。 |
| 城市蓝玻璃正常FOV | 离线NBT确认选区蓝玻璃范围x=-53…-24、z=193…224，y=80…175内11020块；北侧机位(-38.5,115,183.5)，yaw=0、pitch=0、FOV70。 |
| 城市蓝玻璃放大 | 机位(-38.5,115,235.5)，yaw=180、pitch=0、FOV30；全尺寸原生画布目检为全屏幕墙，能辨识内部楼层、染色和反射层次。 |

新基准先在完整基线 A 上采集。1% Low采用最慢1%帧平均耗时的倒数，并列P95/P99、Max及大于16.67/20/25/33.3ms帧数，不裁掉尖峰。不将 Step 3.0 离线重放计时当成真实 WorldPrepare CPU 验收。

机位摸底曾出现配置投放遗漏、旧GPU包装器覆盖worker=0/slots=2，以及相机眼睛落入邻楼铁砧；均已定位、保留原件并排除正式基线。原生画布确认黑上半/过亮下半来自铁砧内部机位，不能归为HDR或渲染回归。北侧z=180.5的首个有效TIMED摸底为19.352ms（P95/P99为22.806/24.664），画面可见玻璃后楼层与反射，但占屏不足，因此收近至z=183.5再锁定正式机位。

正式北侧机位已目检，立面占屏约80%以上，能辨识内部楼层、玻璃染色与多层反射。首轮8窗均使用冻结A、同一探针accdeb632bc5…，完成并正常退出；两条快飞均走完1200服务端tick。随后源码核查发现4个TIMED的MCVR_AUDIT_CAPTURE会强制保留可选AOV，并影响needSplitGuides，故其计时只作截图诊断，排除默认性能基线；4个FRAME_ONLY仍有效。旧结果、全尺寸原图、环境及SHA不改写，另存wave0-capture-diagnostic-summary.json与各case的排除说明。

下表旧TIMED不是默认路径性能。修正仅在独立探针采样完成后调用Minecraft Screenshot，capture=false贯穿全窗；不改产品渲染代码。新探针a6e23cdfc774…已补2个玻璃墙TIMED，另2个快飞TIMED因安全停止未完成，后续A1/B/A2统一采用该口径。终点原生画布可见建筑、地形与植被，单张静态终点图不证明沿途全程无闪现。

| 基线A | 模式 | 均值 / P95 / P99 / Max ms | FPS / 1% Low | >16.67 / >25 / >33.3 ms帧 |
| --- | --- | --- | --- | --- |
| City快飞 | FRAME_ONLY | 15.471 / 23.100 / 38.604 / 69.764 | 64.64 / 22.00 | 985 / 141 / 64 |
| City快飞 | TIMED（capture诊断） | 15.747 / 25.574 / 38.343 / 73.102 | 63.50 / 21.93 | 1063 / 209 / 69 |
| 正常FOV玻璃墙 | FRAME_ONLY | 20.911 / 25.255 / 27.630 / 35.534 | 47.82 / 32.94 | 916 / 56 / 2 |
| 正常FOV玻璃墙 | TIMED（capture诊断） | 20.681 / 24.861 / 26.805 / 39.267 | 48.35 / 34.55 | 921 / 42 / 1 |
| 放大玻璃墙 | FRAME_ONLY | 27.200 / 31.637 / 33.778 / 37.330 | 36.76 / 28.63 | 735 / 522 / 14 |
| 放大玻璃墙 | TIMED（capture诊断） | 26.521 / 30.350 / 31.910 / 39.052 | 37.71 / 29.77 | 752 / 478 / 3 |
| Remix快飞 | FRAME_ONLY | 18.040 / 27.995 / 40.821 / 56.956 | 55.43 / 20.92 | 1736 / 319 / 73 |
| Remix快飞 | TIMED（capture诊断） | 19.304 / 31.077 / 42.420 / 54.305 | 51.80 / 21.51 | 1859 / 504 / 105 |

旧capture诊断的正常FOV/放大主队列20.651/26.481ms，secondary9.812/12.566、guides3.374/5.892、primary1.550/1.684、RR2.252/2.318ms，包含额外导出与引导分支，不能作为默认GPU成本。快飞均值不能掩盖尾延迟，尤其城堡FRAME_ONLY已低于60FPS，五项目标均不能据此宣称达标。

| 窗口 | 启动CPU% / 物理GiB / 提交GiB / GPU% / 显存MiB | 正式期CPU% / GPU%均值 | 正式期提交GiB最低 |
| --- | --- | --- | --- |
| City快飞 FRAME_ONLY | 17.2 / 76.06 / 66.76 / 15 / 6676 | 53.4 / 80.6 | 54.46 |
| City快飞 TIMED | 18.5 / 80.94 / 71.64 / 7 / 6755 | 54.9 / 81.1 | 53.32 |
| 正常玻璃 FRAME_ONLY | 8.8 / 81.71 / 72.38 / 4 / 6813 | 21.5 / 100.0 | 57.99 |
| 正常玻璃 TIMED | 14.9 / 80.63 / 71.07 / 6 / 6846 | 22.9 / 100.0 | 53.79 |
| 放大玻璃 FRAME_ONLY | 31.9 / 79.22 / 69.98 / 11 / 6687 | 24.0 / 100.0 | 50.46 |
| 放大玻璃 TIMED | 17.2 / 81.86 / 72.65 / 10 / 6749 | 22.9 / 99.6 | 56.08 |
| Remix快飞 FRAME_ONLY | 16.7 / 80.26 / 70.51 / 13 / 7197 | 49.1 / 79.7 | 54.95 |
| Remix快飞 TIMED | 11.0 / 81.69 / 72.35 / 1 / 6998 | 51.5 / 76.1 | 53.87 |

主机采样原件每0.5秒记录，汇总按METADATA起点与帧间隔总时长限定正式期；CPU/GPU为整机占用，不能归属于单个进程。完整指标/环境范围在build/phase1-performance-closeout/wave0-summary.json，轻量表在live-results.json/CSV。已结束文本明细经逐项SHA校验压入各case的p1close-closed-text.zip，原文件移入回收站，PNG与环境原件保留；本次净省431.72MiB，安全停止目录未动。

两图Top10明细在wave0-city-tail、wave0-remix-tail。按帧间隔末帧n关联前一提交n−1，不能直接将同号GPU/CPU相加；嵌套计时取自身耗时。City的73.102ms和64.603ms帧中runAllTasks分别49.438/47.364ms；其余峰值主要为场景准备及worker首次等待。JMX的GC计数变化只表示区间观察到GC，不等于停顿时长。当前已对齐Top10剩余未归属差值很小，不再把它们泛称为FRAME_OTHER；Wave2继续定位任务突发、分配与槽位等待。

### Wave 1A 诊断准备

Audit扩展采用共享计数布局，不扩大MainRay；区分次级路径按反弹层的入射吞吐与SHaRC更新的局部出射权重，薄壁步数采用前缀计数。介质损耗记录局部衰减亮度损失的千分比，并非全路径能量占比，首次薄壁衰减包含最后物理段。所有新增统计只在Audit=1生效，正式计时仍关闭。

20个Audit=0热点离线编译与spirv-val通过，18个体积不变，成像/次级default.rchit各减少40B至480668/230080B，未触发3%守卫；guide-hit为191856B。Audit变体已另行编译验证，Native计数缓冲必须与160项新布局一起使用，不与旧A运行库混配。当前尚未将诊断结果当作性能收益。

城市与重玻璃的短Audit重放已完成，Replay Native为5d2532585ce4…、CodeView age449，身份在trials/audit-replay-v4/identity.json；两景使用同一Native与audit-v2-source.zip。20预热/60采样，按非预热token筛出58个已退休计数帧，末两帧未在统计关闭前退休，不补零。Native OFF编译同时运行，诊断计时不参与任何性能结论。原始shadow-counts.csv与汇总audit-replay-v4-audit-distribution.json保留。

| Audit指标 | 城市 | 重玻璃 |
| --- | --- | --- |
| 次级段 / 缓存查询 / 命中 | 287417 / 58910 / 46968 | 818055 / 197474 / 193624 |
| 查询命中率 / 命中占段数 | 79.73% / 16.34% | 98.05% / 23.67% |
| 薄壁切入 / 薄壁接触查询 | 91 / 0 | 4265 / 0 |
| coverage发射 / 真正续追 | 984 / 961（97.66%） | 41103 / 38777（94.34%） |
| 相机介质查询 | 0 | 0 |
| 物理段平均局部吸收损失 | 15.06% | 3.66% |
| 薄壁接口平均局部吸收损失 | 13.60% | 6.26% |

以上为固定16×16采样网格的计数，不能直接当作全屏总射线数或总能量占比。每个反弹桶的低/中/高权重之和等于段数，命中不超过查询，计数布局交叉核对通过。城市/重玻璃低入射吞吐段分别仅3.42%/1.53%；较深层权重受既有俄盘重加权影响，不代表没有损耗。薄壁前缀明细与各反弹桶原值见汇总。两景尚未显示值得增加紧凑队列与相机预通行固定成本的空转，需再结合玻璃墙Audit作Wave1C裁决。

Wave1B先在仓外快照试裁剪guide专用高度路径，保留上一帧三角形、几何/材质法线、基础材质与边界。出厂POM开启的离线guide-hit由191856降至167024B（−12.94%），成像和次级hit的SPIR-V哈希不变。但冻结重放及本轮实机设置实际关闭POM，该口径前后均为167024B，不能把出厂配置体积下降当作本轮GPU净收益。尚未写入正式着色器，待单变量重放、运动引导与幕墙对照。

### 修正后的玻璃墙TIMED基线

两窗均为完整A，capture=false、Audit=false，原生诊断flags=10不含capture位；正式采样结束后5秒稳定、清除聊天2秒，再调用一次Minecraft Screenshot读回RGB8。2560×1440原图已目检，保持玻璃染色、多层反射及内部楼层可见，不存在此前铁砧内部机位问题。不得将以下A基线与旧capture诊断计算优化净收益。

| 指标（ms，FPS除外） | 正常FOV | FOV30放大 |
| --- | --- | --- |
| 整帧均值 / P95 / P99 / Max | 20.036 / 23.677 / 25.962 / 44.407 | 25.122 / 28.820 / 31.009 / 35.599 |
| 平均FPS / 1% Low | 49.91 / 34.62 | 39.81 / 30.73 |
| 主队列均值 | 20.017 | 25.087 |
| primary / secondary | 1.536 / 9.362 | 1.626 / 11.801 |
| optical_guides / coverage_background | 3.289 / 0.052 | 5.524 / 0.077 |
| SHaRC update / DLSS-RR | 1.530 / 2.211 | 1.660 / 2.225 |
| >16.67 / >25 / >33.3ms帧 | 951 / 15 / 1 | 793 / 409 / 1 |

启动环境正常/放大分别为CPU11.3%/11.1%、物理79.93/81.20GiB、提交70.26/71.83GiB、GPU1%/0%、显存7034/6992MiB；正式期CPU均值22.2%/24.0%、GPU100%/99.8%、提交最低55.23/54.06GiB。原始0.5秒采样及6个有效窗汇总在wave0-summary.json，未对常规后台占用筛窗。

### 19:08 新X-11安全停止

2026-12-06 19:08:30.481314，City快飞TIMED补采的50GiB硬守卫观测提交49.984130859375GiB、物理65.90097045898438GiB，停止PID85112，automaticRetry=false；未观察到新deviceLost。实际启动前提交65.88GiB，满足55GiB启动建议；触发时仍为warmup-loading、frame=0、flight_tick=0，未产生正式飞行样本。Remix补采未启动，后续所有构建与GPU窗口停止，不自动重试。

原始标记在validations/performance-vanilla/result/phase1-performance-closeout/wave0-clean-city-flight-a-TIMED-r32-1440-20261206-190703/SYSTEM_MEMORY_STOP.json，SHA-256为5d2a21dc9eecb444942a57b106a344571700164a6bdae69f26d7e5a32c0cd678；同级日志、环境、路线进度以及独立p1c失败实例保持在位。新收据为build/phase1-performance-closeout/safety-stop.json，未改写旧Step2/Step3原件，也未将本次故障加入已批准恢复列表。p1close启动门禁同时拦住新的Native构建，防止仅因内存回升就自动恢复。

本轮诊断Native双Pass构建/安装完成，Replay/normal为5d2532585ce4…/d7249f6a5417…，匹配PDB CodeView age449/450及原始PDB哈希在native/audit-v3的两份identity.json和符号归档中；不将它们冒充最终B JAR。出厂20热点与6个Audit变体离线校验已完成，当前88/29总测试、media20、optical-motion、完整性能矩阵与最终发行构建均未完成。

当前没有五项目标的最终B对照或sparse预设裁决。Wave1A尚缺玻璃墙实机Audit；Wave1B裁剪仅离线原型，Wave1C的两个冻结场景暂不支持增加紧凑化/预通行成本，仍待第三场景；Wave1D/E未落地。UI源码已确认ui-buffer涵盖世界颜色复制、主深度恢复及按需别名快照，未凭总计时跳过这些工作。Wave2的目录实机CPU收益、world_prepare、分配/GC、runAllTasks与延迟overlay同步均未实施或验收。

安全收口仅运行文档及静态检查，两仓lintMarkdown、verifyCompliance --strict --offline均0失败/0警告（Radiance 298篇Markdown、2409个仓内文件；Extra 28篇、452个文件）。Radiance首次注入Git环境使枚举失败并回退扫描冻结运行目录，失败日志保留；使用GIT_CONFIG_COUNT=0恢复标准Git清单后通过，未改模板、忽略规则或旧证据。全量check/verifyRelease及88/29不以静态合规替代。

关闭窗口的文本经SHA校验归档后移入回收站，累计清退12501个文件、8.24GiB，无永久删除；文本压缩净省478.30MiB。收口时Radiance/Extra为15.496/0.407GiB，合计15.903GiB，仓外4.884GiB；排除全部.git、Native third_party及链接。20GiB硬线和仓外5GiB满足，15GiB软线尚未达成，保留新失败实例而未强行清理唯一证据。Git短状态为Radiance 110项已跟踪变更+49项未跟踪记录、Extra 2项变更，含开工前改动；两仓diff --check通过，无commit/push/reset。完整资源、身份与停止回执见build/phase1-performance-closeout/closeout-receipt.json。

### 19:08事件批准恢复与32GiB长期策略

用户在2026-12-06正式批准上述SHA对应事件恢复，提交硬线长期改为32GiB、启动建议42GiB，物理硬线20GiB、automaticRetry=false、deviceLost即停不变。登记recovery-190830-32gib.json，原SYSTEM_MEMORY_STOP.json和safety-stop.json不改写；中央memory_guard的9项测试覆盖32GiB边界、旧49.984GiB样本及物理20GiB。现役p1close适配器覆盖旧脚本的启动与运行时阈值，历史脚本/仓外只读构件未改写。

失败p1c实例944个文件逐一SHA核对：336个来自冻结输入的完全相同文件按引用保留，其余字节存入67,249,716B的stopped-instance.zip；原路径、时间戳、链接目标登记于stopped-instance-index.json。原停止证据不动，可重建实例已移入回收站，未永久删除或清理Native增量缓存。该汇总STOP.json亦按其精确SHA在本轮适配器放行，不放行未来新故障。

恢复后capture=false城市TIMED快飞完成：3704帧，均值16.199ms、P95/P99/Max为24.861/38.917/75.087ms。新Top10位于wave0-clean-city-tail，最大帧包含runAllTasks46.268ms、观测GC collection21ms；另有consumerWait32.145ms及world_prepare18.691ms，仍需区分重叠区间，不将GC collection当作暂停。城堡补采继续，后续相对收益必须采用A1/B/A2。

256项Audit布局新增Fresnel区间、首/次lobe、实际trace次数、终止原因、次级生成lobe和各弹缓存拒绝原因；29个离线配置通过SPIR-V校验，其中22个Audit=0比较配置与160项版哈希完全一致。新增计数尚未实机运行，不扩大MainRay或改变正式追踪预算。

### 干净快飞与玻璃墙Audit补齐

干净Wave0共8窗齐全。新增城市/城堡TIMED快飞均值16.199/18.202ms，P95为24.861/27.934ms，P99为38.917/42.354ms，最大75.087/64.758ms；正式期可用提交最低52.69/46.59GiB，无新X-11事件。全部环境分布在wave0-summary.json。新Top10在wave0-clean-city-tail与wave0-clean-remix-tail；城市持久光栅缓冲分配/释放等待8–30ms，纹理寻址配置等待32.145ms，城堡仍见GC观察与GPU空档，不能由JMX累计时间替代JFR暂停事件。

幕墙Audit使用normal 615b5a74d4de…、PDB age451及readerfix包，完整身份在trials/wall-audit256-v3/identity.json。689个已退休计数帧，固定16×16网格得到3396081个引导像素，均为首透射，采样点双lobe为0；全像素入队854342775、追踪分支854396379，比值1.00006，说明采样网格漏过了少量边缘分支，不能把采样0推广为全屏绝对0。

引导实际trace次数1…11的直方图为508880、1490797、239679、163208、250749、268546、79154、212696、34608、136192、11572，平均3.4698次/像素，超过6次占13.96%；anchor/sky结束3311634/84447，无预算耗尽或无效方向。零SHaRC查询的guide变体必须独立观测，现已加入USE_SHARC=0组合；30个离线配置验证通过，22个Audit=0配置哈希不变。前一诊断窗漏启guide计数，次级数据有效，不能将其零值当成真实步数。

首弹段3396073中，生成透射约75%、反射约25%，首弹SHaRC查询0，绝大多数仍属于玻璃前缀；不能用城市已筛选查询的高命中率推断所有玻璃段都适合缓存。coverageJobs=0、cameraQueries=0，薄壁接触查询0；结合冻结续追94–98%和0.052–0.077ms背景成本，Wave1C裁决为“实测数据不支持引入额外复杂度与间接调度开销”，跳过两项实现。

诊断封装曾漏更新runtime.index，在Vulkan初始化前被SHA校验拦截；修复后逐项核验所有索引资源，Java GAME JAR不变。该普通封装失败的日志、原停止收据与实例SHA归档保留，非deviceLost/内存停止。旧诊断JAR的成员逐一核对到冻结A、Native、源包与独立runtime.index后入回收站，未删除唯一故障证据。

### Wave1B预算原型与Wave1E裁决

4+2仅在仓外原型包中替换optical reader预算，coverage保持6+6，尚未修改正式着色器。原型初次在coverage编译组合使用了未定义宏，未进入采样；改为预处理隔离后全部20个热路径编译/校验及3%守卫通过。6窗重放与全尺寸原图在guide-budget42-v2，控制两侧采用同一Replay运行库与未改预算源包，区别只有引导预算。

| 冻结重放净省（ms） | 城市 | 重玻璃 |
| --- | --- | --- |
| 主队列 | 0.148 | −0.285 |
| optical_guides | 0.042 | 0.056 |
| secondary_path | 0.129 | −0.261 |
| A2−A1主队列漂移 | −0.036 | −0.095 |
| B−A1 RGB8均差/最大差 | 0.263/74 | 0.366/69 |
| A2−A1 RGB8均差/最大差 | 0.210/63 | 0.281/28 |

设备本地VMA两侧一致，城市5543649472B、重玻璃5444513584B。并排预览已目检，未见明显玻璃结构缺失；这不能替代运动门禁。两景引导收益很小，重玻璃总队列未获益，继续幕墙A1/B/A2后裁决，未据此留存4+2。

Wave1E源码确认世界颜色复制、主深度恢复和按需别名快照的不同用途；未发现可直接删去的重复整屏操作。延迟深度恢复或直接别名世界颜色会牵涉UI/ScreenEffects/帧别名时序，超出该项低风险时间盒，因此未改UI实现，不宣称其成本已优化。

### Wave1B留存与Wave2定位进展

4+2预算幕墙干净A1/B/A2均值26.843/25.634/27.055ms，P99为33.097/32.417/33.516ms；主队列夹逼净省1.313ms，引导净省1.141ms，A2−A1漂移0.212ms。B−A1与A2−A1的RGB8均差为3.541/2.572。蓝色多层幕墙、楼内结构和高光轮廓并排目检保留；未把未改动的secondary通道波动算作该优化收益。

独立主lobe选择原型保持6+6，城市/重玻璃冻结队列净省0.320/0.541ms、引导净省0.294/1.336ms，A2−A1漂移0.311/0.185ms。合并候选在不消费分离引导的RR路径优先追权重大的一侧，首侧无效时仍回退另一侧；NRD分离lobe选择与coverage的6+6不变。

预算原型完成RR与NRD各四组optical-motion、每组8帧，并查看所有逐帧图；NRD渲染仍1920×1080，仅原生浮点读回采用已有中心半幅选项控制证据体积。原生Capture会强制保留全部可选输出，因此它不能独立证明RR合并引导选择。另用capture=false的Minecraft RGB8截图在真实RR路径录制斜视幕墙8帧A/B序列，已查看，未见新增拖影、撕裂、发黑或内部结构丢失。这些含截图的窗口均为诊断，不列入性能均值。合并候选已进入当前源码，最终单一B画质与性能门禁仍待执行。

城堡独立CPU_SAMPLES诊断录得104次GCPhasePause，总计1336.384ms，最长27.806ms；这是JFR暂停区间，与历史JMX collection观察分开。分配样本指向天空/方块光存储发布的fastutil大映射克隆、实体LocalSurface及小列表；Native诊断文本自身亦造成大量分配，不能把其采样权重当作正式产品分配率。后续使用已有JFR_ONLY关闭Native计时/分配文本，交叉核对调用链。

当前Wave2候选加入3ms的客户端runAllTasks FIFO时间片，至少推进一个任务，不改managedBlock或拆开单个包；相邻光照到达在同一发布批次共享重复邻区通知，批次结束清空；实体均匀LocalSurface复用归属现有SourceBindings槽位，小列表初始容量由默认10降为1。三组定向Java测试已通过。Native仅补充overlay acquire整体/槽位等待及前一提交serial/owner计时，FRAME_ONLY不读取新增时钟；同步边界尚未放宽，CPU收益与360秒收敛未验收。

已结束窗口文本逐字节校验压缩，净省405.48MiB；已审阅原型浮点读回930.10MiB经SHA清单移入回收站，保留PNG、8帧动画、运动统计及原始成员清单。最终A/B构件、故障原件和Native增量缓存未动。

### 统一最终候选与质量门禁

最终B身份唯一登记于build/phase1-performance-closeout/identity.json，Normal/Replay匹配CodeView age455/453；双Pass、spotlessApply check verifyRelease、88/88 Host及29/29 GPU完成。20个热点SPIR-V校验与3%守卫通过，正式包173个文件与已测引导组合逐字节一致，新增条目仅为13个目录。world/default-hit/any-hit/guides/background分别531488/480668/74384/86540/139452B；相对当前A分别0/−40/0/−216/0B。RT栈帧未观察到变化，不能将引导收益归因于驱动栈缩减。

最终B与同链完整A的RR media20自动门禁通过，20点位的两页并排图均已查看。玻璃染色/层次与水下几何保留；流体及实体动画相位不同，尤其water-entity均差8.36/max248，不宣称像素等价。内部介质机位的黑区两侧均存在，不归为新增回归。完整图、RGB8与人工口径记录位于final-v1的media结果目录。

最终B在RR/NRD各完成四组optical-motion、每组8帧，有限运动量与完整帧门禁通过，全部逐帧拼图已查看，未见明显新增拖影/撕裂或透射目标丢失。渲染1920×1080不变，浮点证据仅读中心半幅；原生Capture强制分离引导，因此主lobe合并另以capture=false的真实RR幕墙运动图确认，不能混为同一证据。

深层玻璃反射俄盘cap0.75单变量重放被淘汰：城市/重玻璃主队列净省0.307/0.015ms，但重玻璃secondary反而慢0.028ms；未形成两景稳定共同收益。正式world_secondary俄盘未改，原型包和结果保留为淘汰证据。

最终冻结重放首组城市A1/B/A2主队列12.831/12.719/13.008ms，夹逼净省0.200ms、引导净省0.342ms、漂移0.178ms。重玻璃首组漂移0.784ms，超过0.45ms口径，其2.026ms队列净省只作待复核值；保留原组并只补重玻璃一组。全尺寸并排图已查看，完整RGB8/VMA/环境在final-v1-replay-table.json。

23:30终局快飞首窗因预计20.09GiB在客户端启动前被存储预检拦截，没有新X-11。Replay PDB已与最终符号ZIP逐字节SHA核对，连同重复发行JAR与可重建组件JAR经回收站清退1.258GiB；原存储拦截日志保留。清退后两仓18.320GiB、仓外4.884GiB，继续正式矩阵，15GiB软线尚未达成。

### 终局快飞首组与计时口径

城市2K FRAME_ONLY A1/B/A2均值15.382/15.415/15.322ms、P99为34.801/35.945/36.838ms，夹逼B慢0.063ms、A2−A1为−0.060ms，未显示明确CPU稳定化收益。TIMED均值15.991/17.152/16.331ms、P99为38.160/38.972/37.193ms；一次性本任务缓存清理与该组重叠，干扰单独登记，不把0.991ms回退全部归于产品。FRAME_ONLY组未并行清理，全部尖峰原样保留。

B首个TIMED窗world_prepare包含耗时9.910ms、SBT打包2.291ms、metadata上传1.424ms；这些是包含子段的CPU墙钟，不能与父段相加。profile_quality的stagesMs在CPU域采用自身耗时，最终汇总已改用cpuInclusiveMs表达prepare/等待，保留两种分区，不将0.004ms父段自身耗时误作准备总耗时。

Step3.0在本次持续变更快飞中，目录共享仍产生4份2MiB存活版本分配；A为3槽各2MiB。平均目录上传A/B约1.079/1.058MB每帧，尚未证明该场景的分配缩减或CPU净收益。按既有要求保留不可变共享实现，不宣称3.0已通过性能验收。B的overlay计时已关联槽位、前owner及提交serial；例owner1323等待1322的overlay描述表41.889ms，实际1322的准备50.443ms，不能笼统算作当前帧GPU或槽位fence等待。

已回收完成重放的可再生shader/pipeline缓存与解压临时文件657.59MiB，以及已被最终B替代的诊断Native396.96MiB；每项SHA、路径和体积在退役清单，故障原件、结果明细与Native增量缓存不动。

### 终局快飞18窗与真实RR补充目检

全部18窗沿用同一冻结A/B与Probe，32视距、SER auto实报2、slots3/worker1、capture=false、FG/Reflex/Audit关闭。均未出现新X-11。下表均值和P99按A1/B/A2排列，净省为两侧A均值减B；详细阶段、环境和慢帧比例在final-matrix-report.json。

| 快飞窗口 | 均值A1/B/A2（ms） | P99 A1/B/A2（ms） | 均值净省（ms） | A2−A1（ms） |
| --- | --- | --- | --- | --- |
| City 2K FRAME_ONLY | 15.382/15.415/15.322 | 34.801/35.945/36.838 | −0.063 | −0.060 |
| City 2K TIMED | 15.991/17.152/16.331 | 38.160/38.972/37.193 | −0.991 | 0.340 |
| City 4K Perf TIMED | 19.707/19.800/19.896 | 41.742/41.485/41.805 | 0.001 | 0.189 |
| Remix 2K FRAME_ONLY | 18.874/18.510/19.150 | 40.632/41.629/41.522 | 0.502 | 0.277 |
| Remix 2K TIMED | 19.349/19.549/19.087 | 43.766/41.569/40.871 | −0.331 | −0.262 |
| Remix 4K Perf TIMED | 23.150/23.426/23.387 | 45.229/45.782/44.266 | −0.157 | 0.237 |

首组City TIMED受本任务一次性缓存清理重叠影响，单独标注，未删毛刺或据此判定产品净回退。其余组无该清理干扰，A1/A2均值差均在0.45ms内；城堡纯净均值有改善，但尾帧未改善，两图快飞目标尚未达成。

补充capture=false真实RR近幕墙斜视运动：FOV30、yaw260–264、每侧8张全尺寸RGB8，A/B序列与静态并排均已查看，玻璃蓝染、内部结构和反射楼体轮廓保留，未见明显新增黑片、持续双边或撕裂。该稀疏截图序列不等于连续实时播放验收，未同时开Audit，不能量化Fresnel选择边界覆盖；截图停顿完全不计正式性能。原图、相机/时间记录在final-merged-lobe-motion-a/b结果；原生Capture的RR/NRD四组门禁与此证据分开。

冻结身份元数据修正：生成器曾继承A的“185项shader未变”说明；实比A185/B186项，177个共同项相同、8项改动、1项新增。已仅修正唯一identity及其final-v1副本的说明，旧字段原件与SHA另存identity-metadata-correction.json；四个构件SHA、源码、Probe和所有已跑窗口输入不变。实机退役清单中两处实际安装default.zip均与冻结B的b1943cff…一致。

安全点回收可重建缓存、已被最终包逐成员SHA覆盖的解压资源、旧通过窗口多余图片及旧构件，保留最终A/B、配套符号、全部当前交付原图、Native增量缓存与故障原件；两仓曾收敛至14.989GiB，后续新增证据仍需最终复核。旧19:08实例归档的336个规范引用逐项核验，唯一可变Probe路径已用原SHA匹配的setup-probe-a6e23cdfc774.jar解析，原index/归档/停止标记不改写，解析收据另存stopped-instance-reference-resolution.json。

### 重玻璃稳定复核与最终256项Audit

重玻璃仅补一组，A1/B/A2主队列23.290/21.376/23.279ms、P99为24.849/23.321/24.597ms，漂移−0.011ms。夹逼净省1.908ms，其中引导1.498ms，secondary为0.282ms；后者未单独改算法，不把其全部波动归为引导本身收益。RGB8均差/最大差B−A1为0.628/68，基线自差0.285/37；设备本地VMA三侧5444513584B一致，补采并排图已查看，玻璃和楼内结构保留。原漂移较大组不删除。

最终256项Audit仅作计数，不纳入性能。城市首弹164471段：缓存门禁启用129621、关闭34850，实际查询39356、命中32954；启用但被材质拒绝12307、足迹拒绝25744，余52214包含天空/续追/其他退出，不能当作漏用的有效缓存。重玻璃首弹320456段：启用205849、关闭114607，查询127328、命中126302，材质/足迹拒绝43797/34213，余511。源码门槛同时保护透射/receive-only与距离、粗糙反射足迹，当前数据不足以安全放宽；正式查询条件未改。

城市/重玻璃薄壁切换95/4305次，薄壁接触查询均0、相机查询均0。最终合并引导每个入队像素恰一分支，未计划/触发第二lobe回退；样本网格实际trace最多6步，end-budget计数0。该退出计数不代表未使用4+2的预算上限或保持原路径长度，质量判断仍依赖并排和运动门禁。详细各弹、生成lobe与引导分布见final-v1-audit-audit-distribution.json。

终局城堡B快飞Top10仍有9帧观测GC collection17–23ms，world_render_inclusive多数39–47ms、GPU空档17–50ms，consumerWait均0；不能归咎Native worker，亦不能把JMX collection值直接当暂停。城市B最大99.769ms帧仍含单个不可拆任务导致runAllTasks70.906ms；3ms时间片只能限制任务之间的继续排空，不能保证单任务上限。B独立JFR与360s加载仍待核对。

### 最终B独立JFR归因

最终B的城市/城堡JFR_ONLY均完整完成，采集时不启用Native计时/分配文本；诊断窗及截图窗不计正式性能。下表是各自独立短窗，不是对称性能裁决；暂停为JFR的GCPhasePause，不能与正式TIMED的JMX collection混用或跨进程按同名token关联。

| 场景/构件 | GC暂停次数 | 累计（ms） | 最长（ms） |
| --- | --- | --- | --- |
| City A诊断 | 91 | 1231.679 | 28.866 |
| City B诊断 | 62 | 1152.745 | 37.134 |
| Remix A诊断 | 100 | 1265.058 | 26.770 |
| Remix B诊断 | 120 | 1330.024 | 22.260 |

B两景分配样本前列仍是SkyDataLayerStorageMap.copy、BlockDataLayerStorageMap.copy的大数组与SimpleBitStorage.copy；旧PlayerSectionUpdates装箱不再占城市前列，但不能据采样权重声称精确分配率下降。固定NeoForge21.1.259源码反汇编核对：enableChunkLight未重复runLightUpdates，LevelRenderer每次发布调用一次更新，swapSectionMap在无改动时已跳过；发布copy维护可见不可变映射，直接池化/共享可变数组会破坏读写所有权，未引入该风险改动。完整调用链及逐帧JFR事件在wave2-final-city/remix-b-jfronly-jfr.json与原始JFR。

已完成重放的生成shader缓存在正式固定/转头矩阵启动前回收118.48MiB，保留输入、全部CSV/原图、A/B及PDB；离线JFR解析与清理都在该安全边界完成，不与随后正式窗口重叠。

### 慢帧剩余计时盲区

两景最终B快飞Top10已用interval结束帧n对应owner n−1关联CPU、GPU和Native提交；根段外开销城市0.341–1.397ms、城堡0.259–0.867ms，不是几十毫秒毛刺的主因。FRAME_OTHER是Java根段自身耗时，不是整帧减GPU或父子段求和后的余数。城市owner3265仍有32.298ms的FRAME_OTHER，JMX观测collection增加27ms；同窗未录精确GC暂停起止，不能将32.298ms全部标为GC，也不能拿另一进程JFR同名token填充。

源码盲区在ProfileMinecraftMixin的runTick根段未细分部分，以及FrameProfiler.endFrame在采样结束后执行的Native drain/CSV编码与提交；后者计入下一帧间隔的根外开销。当前JMX只有每帧增量，后续若要唯一归因需同进程GC/safepoint事件起止与token关联。Native worker的prepare计时是包含等待/抢占的墙钟，现有Java线程CPU计数约15.625ms量化，不能用0值断言线程空闲；overlay已补整体、槽位、前owner及submitted serial，未放宽任何在途资源所有权或同步。

### 终局固定与转头矩阵

同一冻结A/B完成36窗，三个内部尺寸均核对双管线、SER enabled=2、slots3/worker1与11/21全尺寸输出；capture=false。固定/转头FRAME_ONLY为12秒、TIMED为10秒，按模式各自比较，不能混用两者的绝对FPS判定目标。每窗启动前及正式采样期的CPU、提交/物理余量、GPU/显存/频率均保留在最终JSON与CSV；未因日常后台占用剔除窗口。

| 窗口 | 均值A1/B/A2（ms） | P99 A1/B/A2（ms） | 均值净省（ms） | A2−A1（ms） |
| --- | --- | --- | --- | --- |
| City 2K FRAME_ONLY | 14.400/14.267/14.403 | 25.144/22.825/25.699 | 0.134 | 0.003 |
| City 2K TIMED | 14.027/13.977/14.421 | 22.178/24.715/24.991 | 0.247 | 0.394 |
| City 4K Perf FRAME_ONLY | 20.931/20.828/21.108 | 26.001/25.743/27.293 | 0.191 | 0.176 |
| City 4K Perf TIMED | 19.697/19.007/19.486 | 24.776/24.533/24.069 | 0.585 | −0.210 |
| City 4K Balanced FRAME_ONLY | 23.954/23.388/23.258 | 28.693/28.351/28.295 | 0.217 | −0.696 |
| City 4K Balanced TIMED | 23.367/23.168/23.877 | 27.980/28.597/28.820 | 0.453 | 0.510 |
| Remix 2K FRAME_ONLY | 13.484/13.499/13.867 | 25.813/27.261/28.838 | 0.177 | 0.383 |
| Remix 2K TIMED | 13.670/13.455/13.600 | 26.527/23.394/25.815 | 0.180 | −0.070 |
| Remix 4K Perf FRAME_ONLY | 19.718/18.990/19.035 | 26.695/25.277/26.342 | 0.386 | −0.683 |
| Remix 4K Perf TIMED | 19.315/19.002/19.009 | 26.014/26.376/25.467 | 0.160 | −0.306 |
| Remix 4K Balanced FRAME_ONLY | 23.563/23.009/23.738 | 34.556/29.349/30.670 | 0.642 | 0.175 |
| Remix 4K Balanced TIMED | 23.304/23.779/23.741 | 29.953/30.856/30.446 | −0.256 | 0.436 |

三组漂移超过0.45ms，各原样复核一次：City Balanced FRAME_ONLY为23.976/23.278/23.279ms，漂移−0.697ms；City Balanced TIMED为23.428/23.381/23.272ms，漂移−0.156ms、净省−0.031ms；Remix Perf FRAME_ONLY为18.975/19.195/19.616ms，漂移0.641ms。仍漂移的两组不作稳定净收益结论，不继续追跑择优。原组和复核全部保留。

City Perf/Balanced静态RGB8 B−A1均差0.726/0.744、最大182/181，自差0.719/0.717、最大221/221；Remix分别1.533/1.681、最大177/249，自差1.443/1.684、最大219/248。四组并排概览已查看，建筑与玻璃结构保留；动画相位差异不作像素等价结论，概览不替代幕墙全尺寸检查。

### 玻璃墙4K预热普通超时保全

final-wall-2160-a1-FRAME_ONLY-r32-2160-20261207-041855在120秒预热上限触发普通异常，正式采样为0。几何与Native队列在最后约7秒才清空，未满足连续10秒安静判据；client.tasks.pending不属于该判据。提交/物理最低58.257/75.627GiB，管线failedCalls=0，无deviceLost或SYSTEM_MEMORY_STOP，不属于新X-11。

根STOP原件SHA为0277002172995a335c49fb808008079de76caf7dfa2bffa1649f8bc97594bb36，副本、日志、环境与939文件的SHA索引原样保留；唯一文件归档76095154B，324文件由冻结输入SHA引用，松散实例经回收站清退。ordinary-wall-timeout-resume.json只登记该普通异常的分析与一次原样重跑，未改120秒/10秒判据、构件或未来故障守卫。

原样重跑再次于预热超时，零正式采样；根STOP的第二个SHA为05fa3ddf4358fe1dfa70ea45095b2ab6c2cfff3a5fcbd8778c4bec0605573ff6，同样完整保全939文件与日志，归档76086677B。源码定位到120秒预算误用首次标题轮询的entered，包含开图、管线创建与定位，路线实际预热不足120秒。仅修正探针warmupStarted，从到达目标机位后计原有120秒；全局540秒、连续10秒安静与正式20秒采样不变，不修改渲染实现。

4K幕墙两侧统一使用独立probe-wall-warmup.jar，唯一变化条目为PhaseOneRouteProbe.class，身份见probe-wall-warmup-identity.json；原Probe及最终四个渲染构件均未改写。spotlessApply与probeTest通过，之前已通过且未消费该路线的media/optical-motion无需重跑。后续仍遇失败就保全并定位，不循环原样重试。

### 终局幕墙对称矩阵与全尺寸检查

4K两侧统一采用修正起算范围的Probe变体。失败两窗均没有正式样本，不混入均值；前三个交付构件和Replay、四个SHA完全不变。2K FRAME_ONLY出现0.624ms漂移，该组只保留观察值，不据其计算稳定净收益。其余三组A1/A2差均在0.45ms内。

| 窗口 | 均值A1/B/A2（ms） | P99 A1/B/A2（ms） | 均值净省（ms） | A2−A1（ms） |
| --- | --- | --- | --- | --- |
| 2K FRAME_ONLY | 25.851/24.458/25.228 | 30.709/29.010/30.946 | 1.082，漂移超线 | −0.624 |
| 2K TIMED | 25.221/24.424/25.440 | 30.371/30.307/31.000 | 0.907 | 0.220 |
| 4K Perf FRAME_ONLY | 39.651/38.191/39.570 | 44.422/43.307/44.458 | 1.419 | −0.082 |
| 4K Perf TIMED | 39.851/37.684/39.494 | 44.875/42.794/44.499 | 1.989 | −0.357 |

2K/4K TIMED主队列净省0.918/2.015ms，引导净省1.106/1.544ms，secondary净省−0.118/0.407ms；未将未单独修改的secondary全部波动归为引导收益。coverage_background净省−0.018/0.004ms，继续支持不引入紧凑派发复杂度的裁决。默认B的FRAME_ONLY约40.89/26.18FPS，玻璃墙目标未达成。

2K/4K B−A1 RGB8均差/最大差3.733/226、3.310/254；A2自差2.542/210、2.400/255。两档全尺寸并排和原尺寸中心局部均已查看，蓝染、多层透射、楼内结构、反射与边框轮廓保留，未见明显新增黑片或结构丢失；局部噪声和亮点相位有差异，不宣称像素等价。原始无损PNG与并排PNG保留，代理目检不等于用户验收。记录见final-wall-visual-reviewed.json。

安全点把173份已通过窗口的重复元数据逐字节SHA校验压缩，净省124.262MiB；退役旧离线原型SPIR-V19.394MiB。结果/分析/设置/当前原图及故障原件未改，Native增量缓存继续保留。新sparse运动输出保留全部8帧全尺寸无损WebP，逐帧核对RGB SHA，首尾另保留PNG；不生成6份重复PNG编码。

### 加载长窗输出容量故障与无损写出修正

原final-city-loading-a1完整361.199秒、24838帧，零丢批/丢事件/容量丢弃；route后偶发1–2个重建/Native批次打断安静，结束未完成持续观察。冻结输入randomTickSpeed=3，昼夜/天气/生物生成关闭；没有具体section变更原因记录，不能把这些批次直接断言为空转或随机tick所致。

原final-city-loading-b于298.618秒正常保存退出且stable=true，但ProfileReport原始文本触及805306368B，recorded/expected为5117/20741、容量丢批20063，CPU采集无效，未用于性能结论。前100万条timing的906125条为overlay-acquire，新增等待诊断在热调用点重复输出，不是设备/内存故障。可用提交/物理最低60.314/75.699GiB，零deviceLost。

无效窗981个实例文件经冻结B引用与109614723B归档保全，原始CSV逐字节校验压缩为31228836B，STATUS、STOP、日志及环境原件不改写。ordinary-loading-cap-resume.json只登记该普通采集故障；根STOP SHA为a9044f1b01d2a0d8252859ffc01225aefd037c58659565ea9aa2f488160e7dc1。

仅修改Probe的ProfileReport，增加可选timings.csv.gz，逐事件保留、不聚合或省略任何调用与token；解码文本容量显式8GiB，三个CSV流的实际存储独立硬限仍768MiB。两项新增测试证明解压后与明文CSV逐字节相同、summary相同、真实存储越线会判无效，spotlessApply及57项Probe测试通过。全部加载三窗改用同一冻结probe-loading-gzip.jar补采，四个渲染交付构件均未变；原有效A1留作对照，不与新写出器B混成正式夹逼。

Probe分工明确：原Probe用于快飞/标准/2K幕墙/复核及sparse；4K幕墙只换预热时钟变体；加载只换无损写出变体，各自夹逼三侧一致。对应SHA分别登记在probe-identity.json、probe-wall-warmup-identity.json、probe-loading-gzip-identity.json，未修改最终B的四构件身份或原停止收据。

### 完整加载矩阵与分析内存控制

三窗均保留完整帧和事件，零写出/Native/容量丢弃，recorded=expected，解码容量8GiB、实际CSV容量768MiB；360秒是既有上限，满足安静10秒后再观察20秒可正常提前结束，不为凑固定时长修改探针。A1/B/A2实际采集330.008/360.294/318.866秒、22712/25045/21826帧。

| 到达期指标 | A1 | B | A2 |
| --- | --- | --- | --- |
| 整帧均值（ms） | 16.748 | 16.634 | 16.813 |
| 整帧P95/P99（ms） | 23.544/33.477 | 22.198/31.017 | 23.592/32.423 |
| 整帧最大（ms） | 54.975 | 45.509 | 50.404 |
| 主队列均值/P99（ms） | 16.032/19.163 | 15.830/18.512 | 16.067/18.951 |
| world_prepare包含均值/P99（ms） | 8.911/13.632 | 8.687/14.163 | 8.300/13.806 |
| 进图/传送最长帧（ms） | 3185.018 | 2966.892 | 2851.154 |
| 初始首次零积压（s） | 35.734 | 35.959 | 36.732 |
| 返回后首次零积压（s） | 4.848 | 4.882 | 5.726 |
| 返回后最终安静确认（s） | 226.635 | 未完成 | 215.836 |
| 安静后20秒观察 | 完成 | 未完成 | 完成 |

整帧夹逼净省0.147ms、漂移0.065ms，P99净改善1.933ms；主队列净省0.219ms，引导0.287ms。world_prepare反而净慢0.082ms，未达4–5ms目标。新增overlay整体/槽位scope在A中不存在，填“不可比较”，不能用缺失项0值计算回退；B到达期相应包含均值3.205/3.114ms，仅为B归因，且与其他Native/Java段重叠。

原分析器物化全部timing字典，B完整生命周期可用提交最低45.803GiB，仍高于32GiB守卫；已改为单次流式按阶段聚合，保留每次worker调用及重叠阶段语义，17项相关测试通过。对真实A1/B全量CSV逐项比较，全部阶段字段与原分析器完全一致，记录在loading-streaming-equivalence.json，未重算或改写原始记录。A1在到达路线结束98.524秒后执行过一次线程栈诊断，所有帧保留，限定说明在loading-gzip-a1-environment-qualification.json；到达期未与该诊断重叠。

完整每窗环境、队列/GPU/CPU、首次零积压、安静中断与Top10在final-loading-report.json、final-loading-windows.csv和final-city-loading-a1/b/a2-tail。FRAME_OTHER仍按Java根段自身耗时解释，JMX collection不是精确暂停；未用另一进程JFR或GPU耗时差值补齐未知归属。加载B已缩小部分尾帧，但持续安静与准备CPU目标未完成。

### 最终候选的 sparse 单变量矩阵

同一最终B运行关闭/开启/关闭，各组自身夹逼；产品四哈希、4/3/8、SER2、slots3/worker1及内部尺寸不变。全部30窗完成，均保留最大帧，不删除GC或背景占用帧。下表为首组原始结果，净省是两侧关闭均值减开启均值；超过0.45ms的组另做一次复核，不覆盖原组。

| 场景/口径 | 关闭A1/开启B/关闭A2均值（ms） | 开启P99（ms） | 净省（ms） | A2−A1（ms） |
| --- | --- | --- | --- | --- |
| City 4K Perf FRAME_ONLY | 19.120/16.809/18.981 | 22.135 | 2.242 | −0.139 |
| City 4K Perf TIMED | 18.756/16.933/19.251 | 22.056 | 2.070 | 0.495，复核见下 |
| City 4K Balanced FRAME_ONLY | 23.155/20.481/23.348 | 24.896 | 2.771 | 0.192 |
| City 4K Balanced TIMED | 23.345/20.588/23.154 | 26.332 | 2.661 | −0.191 |
| Remix 4K Perf FRAME_ONLY | 19.348/16.683/18.975 | 22.992 | 2.479 | −0.372 |
| Remix 4K Perf TIMED | 19.057/16.731/19.052 | 22.862 | 2.323 | −0.005 |
| Remix 4K Balanced FRAME_ONLY | 23.694/20.603/24.332 | 27.033 | 3.411 | 0.638，复核见下 |
| Remix 4K Balanced TIMED | 23.783/20.679/23.719 | 27.698 | 3.072 | −0.064 |
| 幕墙2K FRAME_ONLY | 24.401/23.943/24.278 | 29.356 | 0.397 | −0.123 |
| 幕墙2K TIMED | 24.504/24.056/23.973 | 28.995 | 0.182 | −0.532，复核见下 |

FRAME_ONLY开启后City/Remix 4K Perf为59.49/59.94FPS，仍未严格达到60FPS；City Balanced为48.83FPS，Remix首组48.54FPS但关闭侧漂移超线。两图P99仍高于20–22.22ms，不能据均值宣称稳定甜点基帧。幕墙仅小幅改善，不能解决特写掉帧。默认仍false，是否推荐为4K性能预设由用户决定。

同一B的City Perf关闭窗由原标准组20.828ms变为本批约19.05ms；已核对四构件、姿态、昼夜/天气和尺寸相同，但不能把跨批变化算作优化，也不将新关闭窗替换旧A/B夹逼。完整每窗环境和GPU/CPU/VMA在final-matrix-report.json及最终CSV中，各批独立比较。

| 静态TIMED对照 | 开启vs关闭 RGB8均差/最大差 | 关闭A2vsA1均差/最大差 |
| --- | --- | --- |
| City 4K Perf | 0.865/221 | 0.740/191 |
| City 4K Balanced | 0.861/221 | 0.721/173 |
| Remix 4K Perf | 1.797/255 | 1.520/255 |
| Remix 4K Balanced | 1.937/250 | 1.627/250 |
| 幕墙2K | 2.584/227 | 2.655/207 |

五组全尺寸并排的JPEG审阅副本、三侧总览和逐侧768px的1:1中心裁剪已由Agent查看，4K并排在工具中缩至6000px，数值始终取原始无损PNG。未见明显新增结构缺面、黑玻璃、内部可见度丧失或整层染色坍塌，存在局部间接光/噪声差异，不宣称像素等价。记录见final-sparse-static-reviewed.json；用户目视验收仍待完成。

另完成City/Remix各4K Perf/Balanced及City幕墙2K的关闭/开启运动截图，共10窗80帧。capture=false、同一最终B，全部完整RGB8帧经像素SHA核对无损保留于各case的wall-motion.webp，姿态/时刻在motion-review.json。Agent逐组查看8帧总览及512px的1:1中心裁剪，未见明显新增黑玻璃、结构边缘缺失或内部层次整体坍塌；局部间接光、噪声与姿态相位有差异。final-sparse-motion-reviewed.json明确标为非性能诊断：截图造成约1–3秒读回停顿，不计入正式成绩，不作逐像素运动差值，也不能证明连续实时时序无拖影/闪烁。用户连续运动目视仍待验收。

### 必要复核与干扰限定

幕墙2K FRAME_ONLY原组漂移−0.624ms，仅补一次后A1/B/A2为25.738/24.195/25.561ms，P99为30.719/29.267/29.677ms，漂移−0.177ms、净省1.455ms，B为41.33FPS。保留原组，不择优替换；原组不能用于稳定净收益裁决。

原City 2K TIMED快飞与自身一次性清理重叠，另补一组无清理/构建重叠的同路线对照：14.967/15.428/14.879ms，P95为22.414/24.493/23.444ms，P99为35.074/35.383/33.903ms；漂移−0.088ms，B净慢0.505ms。与FRAME_ONLY近持平共同说明当前CPU候选尚未形成快飞净收益，不能把原受干扰窗的全部差值归于B，也不能因复核较快而隐藏这组回退。

| sparse一次复核 | 关闭A1/开启B/关闭A2均值（ms） | 开启P99（ms） | 净省（ms） | A2−A1（ms） |
| --- | --- | --- | --- | --- |
| City 4K Perf TIMED | 18.789/16.963/19.739 | 22.339 | 2.300，不作稳定裁决 | 0.950，仍超线 |
| Remix 4K Balanced FRAME_ONLY | 24.747/21.800/24.401 | 29.841 | 2.774 | −0.347 |
| 幕墙2K TIMED | 25.733/26.063/25.982 | 32.222 | −0.206 | 0.249 |

Remix Balanced稳定复核开启为45.87FPS，保留首组48.54FPS及漂移，不以较好数字取代复核。幕墙FRAME_ONLY净省0.397ms，但TIMED稳定复核净慢0.206ms，未证明两种口径一致受益；不能据此推荐玻璃墙统一开启。两个TIMED复核的RGB8均差/自差为City 0.907/0.715、幕墙2.678/2.691，复核全图已查看，未见明显新增结构退化。

120个非加载性能窗/40组夹逼与完整加载三窗已归档；final-windows.csv和final-brackets.csv保留原组及全部一次复核。干净City B慢帧在final-city-flight-b-clean-tail及flight-city-b-clean-top10-details.csv，Remix B重导出到flight-remix-b-top10-details.csv，各10帧62列，新增ui/coverage_surface、metadata、overlay和等待owner信息。

干净City最慢owner1713为68.693ms、GPU空档43.488ms、world_render包含65.556ms、prepare15.221ms，同帧JMX collection观察38ms；owner148为57.052ms、runAllTasks41.831ms且collection观察0；owner1882为55.752ms、runAllTasks32.808ms；owner1334的prepare为25.412ms。三类尖峰仍存在，3ms时间片不能切开单个长任务。该窗Top10的FRAME_OTHER自身最大仅1.319ms，主要耗时在已标注父段/等待内；加载窗仍有21.915ms根段自身残差与22ms collection同帧观察，不能把JMX值当作精确GC暂停或用GPU差值补齐。

### 终局安全点退役范围

按X-12登记SHA、原路径和体积后，经Windows回收站清退318.777MiB辅助FRAME_ONLY静态截图；保留相同构件/设置的TIMED三侧原图。这些是不同采样帧的替代视图，不称逐字节重复。清单为final-auxiliary-fo-retirement.json，本轮相应窗口的性能/逐帧记录仍保留。

另清退420.763MiB已被当前矩阵取代的Step2全量timing流、S2.1浮点辅助读回和仅含radiance/cache的旧缓存归档；保留历史汇总、指标、配置/环境及当前完整加载三窗。清单为final-superseded-intermediate-retirement.json，不将退役数据称作重复副本。当前A/B构件/符号、关键TIMED原图、Native增量缓存、contact-faces原图/探针和全部停止/故障原件未选中。

最终常规回收1191项可再生JAR/运行库副本与缓存，共1656.017MiB，清单final-regenerable-retirement.json。例行check重打的算法包仅ZIP元数据不同，173个成员SHA均相同，runtime.index仅相应包哈希变化；被测冻结B四构件完全不变。Native build/v未清理。旧运动PNG中间帧另按无损WebP像素证明回收71.729MiB，旧SPIR-V及原回收流水均以逐字节SHA归档后回收松散副本，不丢弃旧退役记录。

三景Native输入blobs.zip及旧A/S5完整JAR的容器字节合计1743.627MiB，冷归档为cold-frozen-inputs/frozen-inputs-and-prior-jars.tar.xz，601750132B，净省1169.754MiB。完整解压后逐文件SHA与原ZIP/JAR一致，manifest.json记录原路径、体积、时间戳及SHA；原identity与停止收据不改写。最终B、A/B符号、P1-1b及两个实机世界ZIP继续保留，唯一输入仍完整可恢复。重跑旧A/S5或Native三景前，从仓库根目录执行以下命令；恢复前仍检查32/42/20GiB策略与20GiB存储硬线。

```powershell
python -B -X utf8 D:\Workspaces\Scratches\RadianceP01\p1close_restore_cold_inputs.py city glass remix baseline-a s5
```

另回收636.258MiB辅助视图/重复编码与两份精确相同的生成DLL。静态A1/B/A2原始无损PNG全部保留，原派生并排PNG逐像素核对后改由final-fullsize-comparisons.html直接并排显示原图，保持自然尺寸；无需再次编码副本。80帧运动RGB仍完整保留于无损WebP，关键PNG重复编码已核对像素后退役。FRAME_ONLY辅助视图由同构件/设置的TIMED原图替代，属于不同采样帧，不称字节重复。逐项说明在final-auxiliary-view-retirement.json。

最终按项目现役守卫的较严格口径统计：只排除两仓.git及Native的third_party，其他third_party仍计入；修正了早期清单统一排除所有同名目录的范围差异。另退役已被统一gzip补采取代的成功加载A1与10个非正式截图诊断的timings流，净省81.188MiB；所有其他文本成员逐项SHA保留，原索引不改写。当前120个正式非加载窗、加载三窗与Top10源窗的完整timing均保留，旧失败B的容量原件不动。独立JFR则整文件无损ZIP归档，净省42.657MiB，原始每字节及索引均保留，直接分析前按final-independent-jfr-index.json从final-independent-jfr.zip解出对应条目。

安全点两仓约14.955GiB、仓外4.851GiB；最终数值以final-storage-usage.json与final-storage-inventory.json为准。没有永久删除、清空回收站、修改故障原件或牺牲Native增量缓存。

最终源复核执行spotlessApply check verifyRelease --offline，仅排除未变的Native build/install/CTest，全部成功；完整双Pass和88/29项Native结果沿用本次冻结时已通过的记录，不冒充再次重编。Radiance最终lintMarkdown检查298篇、严格合规2411文件，Extra为28篇/452文件，两仓均0失败0警告。19:08停止原件与safety-stop.json的原SHA再次匹配，两个Voxy故障实例仍在，最终B四构件SHA不变。状态页少于100行，保留全部既有未提交变更，未执行commit/push/reset。

### 五项目标的最终数值裁决

以下采用FRAME_ONLY判定帧率，TIMED只在自身夹逼中比较；不将截图读回诊断计入正式均值。A为完整Step2，B为唯一最终候选。表中均值按A1/B/A2排列，超线漂移组及其一次复核均在上文保留。

| 目标/场景 | A1/B/A2均值（ms） | B FPS / P99（ms） | 裁决 |
| --- | --- | --- | --- |
| 2K转头 City | 14.400/14.267/14.403 | 70.09 / 22.825 | 均值过60，尾帧未过16.67ms |
| 2K转头 Remix | 13.484/13.499/13.867 | 74.08 / 27.261 | 均值过60，尾帧未过16.67ms |
| 4K Perf City | 20.931/20.828/21.108 | 48.01 / 25.743 | 距60FPS均值还差4.162ms |
| 4K Perf Remix | 19.718/18.990/19.035 | 52.66 / 25.277 | 漂移超线，复核仍超线；不能裁决稳定净益 |
| 4K Balanced City | 23.954/23.388/23.258 | 42.76 / 28.351 | 原组/复核均漂移，均未进45FPS |
| 4K Balanced Remix | 23.563/23.009/23.738 | 43.46 / 29.349 | 距45/50FPS均值差0.786/3.009ms |
| City快飞2K | 15.382/15.415/15.322 | 64.87 / 35.945 | 均值近持平，未达不掉帧 |
| Remix快飞2K | 18.874/18.510/19.150 | 54.02 / 41.629 | 净省0.502ms，尾帧未达标 |
| 幕墙2K稳定复核 | 25.738/24.195/25.561 | 41.33 / 29.267 | 净省1.455ms，特写仍明显掉帧 |
| 幕墙4K Perf | 39.651/38.191/39.570 | 26.18 / 43.307 | 净省1.419ms，特写仍明显掉帧 |

同一B开启sparse后，City/Remix 4K Perf为59.49/59.94FPS、P99为22.135/22.992ms；City Balanced为48.83FPS，Remix稳定复核45.87FPS、P99为29.841ms。它提供4K性能预设的明确均值收益，但未解决尾帧，幕墙两种模式收益不一致。维持默认false，不静默切换预设，也不宣称五项目标全部达成。

正式120窗每窗启动前与采样期环境均已归档。全体启动CPU为5.91–41.50%、物理余量72.70–83.88GiB、提交余量62.05–75.30GiB、GPU为1–37%、显存5265–7184MiB；采样期提交最低38.218GiB、物理最低56.306GiB，GPU显存峰值15608MiB。逐窗范围与频率见final-windows.csv，聚合见final-delivery-metrics.json；这些是整机占用，不归于单一进程，正常后台与长帧均未剔除。加载三窗另表，分析器全生命周期内存最低不冒充正式采样最低。

## 结论

精确恢复后Wave0缺口与幕墙Audit已补齐；引导组合和CPU候选已冻结，构建及media/运动样本门禁完成，Wave1C/E未增加实现，深层俄盘已淘汰。最终对称矩阵与sparse画面对照已归档；Wave2的准备CPU、快飞尾帧和持续安静目标仍未完成，五项目标不能全部判过，不作第一阶段性能封板。

当前到达需用户拍板的架构边界：继续压低光照大映射克隆需要重新定义不可变快照的发布/所有权，单任务长尾需要拆分可执行粒度；本轮没有放宽资源同步，也没有通过丢弃任务或削减玻璃结构掩盖差距。建议维持当前默认，仅将sparse列为可选4K性能预设，再决定是否进入这两项架构专项。默认4/3/8、sparse=false、两处既有SER不变。[SER扩展待办](../project/backlog-gpu_exploration.md)保持独立暂停，Voxy/contact-faces等延后项未触碰。
