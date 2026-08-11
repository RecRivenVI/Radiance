# 当前项目状态

## 当前交接锚点

- 2026-12-06，用户正式批准19:08:30事件精确恢复，允许继续构建/重放/实机；新登记recovery-190830-32gib.json，原标记与safety-stop.json不改写。长期策略改为提交硬线32 GiB、启动建议42 GiB，物理硬线20 GiB、automaticRetry=false及deviceLost即停不变。
- 原件在performance-vanilla/result/phase1-performance-closeout/wave0-clean-city-flight-a-TIMED-r32-1440-20261206-190703；本次许可只覆盖该SHA对应事件，不批准未来新故障。见[本轮实验](../research/experiment-phase1_performance_closeout.md)。
- [SER扩展](backlog-ser_expansion.md)为独立跨阶段任务，不属于Phase1/2/3，暂停至驱动或相关运行环境更新后另行评估。本轮禁止SHaRC、optical-guides和其他新管线SER，只保留secondary/coverage。Step3原始故障现场与safety-stop.json不改写。
- 3.0目录共享保留：按视图不可变版本、有界退休池、无外部引用才复用持久staging/设备缓冲。每槽独立SBT解析快照和区域视图不改；media20通过，动态快飞未证实CPU/分配缩减（A三份、B四份2MiB）。
- 3A两原型已完成18窗中的12窗对照，但无两景共同收益；三份着色器精确恢复到开工状态，新增helper已回收，P0/P1-1b/Step2旧改动保留。SHaRC SER仅离线包试验，未进入正式默认。

## 构件与验证

- Step2为基线A，原 `build/step2-frametime-stability/identity.json`、safety-stop.json不变；新位置见 `build/step3-gpu-hotpaths/baseline-relocation.json`。
- 3.0原离线收据retained-runtime-identity.json保留不改；其中normal路径为可变链接输出，不将其当作冻结身份。原件与停止证据继续保留。
- 最终候选B已冻结于build/phase1-performance-closeout/identity.json，JAR/DLL/算法包/Probe完整SHA与符号以该文件为准；Normal/Replay为PDB age455/453，均256项Audit。双Pass、spotlessApply check verifyRelease、88/88 Host及29/29 GPU通过，20热点SPIR-V与3%守卫通过。旧160项Replay只用于已结束Audit=0原型，不混用布局。
- 最终B与同链A的RR media20均通过，20点位并排已查看；RR/NRD optical-motion各四组8帧通过并逐帧目检。流体/实体动画相位有差异，不宣称逐像素等价。最终120个非加载正式窗/40组夹逼、完整加载三窗及五组sparse运动截图已完成。
- closeout-receipt.json保留19:08停止时状态，后续恢复不改写该收据。失败实例944文件经SHA核对保存在stopped-instance.zip或冻结输入引用，原标记/日志不动；可重建实例已入回收站，Native增量缓存保留。
- 新32/42守卫9项测试通过。8个干净Wave0窗齐全：城市/城堡TIMED快飞16.199/18.202ms，P99为38.917/42.354ms，提交最低52.69/46.59GiB。新Top10把主要等待进一步定位到持久光栅缓冲分配/释放及纹理寻址配置，尚未改动其同步。
- 幕墙Audit完成689帧：引导平均3.47次trace/像素、最长11次，全像素分支/入队1.00006；coverageJobs/cameraQueries/薄壁接触均0，Wave1C跳过。4+2预算幕墙队列净省1.313ms、漂移0.212ms；独立主lobe原型两景队列净省0.320/0.541ms。两项已进入候选，coverage仍6+6、NRD仍分离lobe，待最终门禁。
- RR/NRD各四组8帧预算运动门禁及capture=false真实RR斜视幕墙运动图已查看，样本未见明显新增撕裂/发黑；原生Capture强制输出分离引导，不用于证明RR主lobe选择。CPU候选含3ms FIFO时间片、同批光照邻区通知合并、均匀材质属性复用及原生long键；未形成稳定快飞CPU净益，单个长任务仍可超过预算。
- 最终B两图独立JFR已齐，光照大映射克隆仍居Render thread分配前列；城市/城堡GC暂停62/120次，最长37.134/22.260ms。未改光照发布并发边界或Native同步；诊断不计正式性能。原型浮点重复读回已回收，关键图/统计、冻结A及故障原件保留。
- 重放显式使用identity中的冻结Replay路径，runtime重复Replay DLL/PDB已回收；normal runtime为可变链接输出，不能当冻结身份。Native增量缓存、最终A/B、配套符号、P1-1b、S5及故障原件保留。

## 默认与既有边界

- 保持4/3/8、sparse_diffuse_indirect=false、worker=1、slots=3、SER auto；正式默认仍只启用已保留的secondary/coverage路径。出厂coverage=stochastic，对照显式layered，FG/Reflex/Audit关闭，无Voxy。
- Step2 FRAME_ONLY城市/城堡均值净省0.707/0.496 ms；加载准备9.193 ms、P99净差−0.683 ms、持续安静未达等残余已并入本轮Wave2，不能以旧结果宣称终局达标。
- contact-faces/VQ-02经用户批准撤出Step2及架构定版前阻断门禁。旧Step1 A和flags=3右半条同样缺面，旧阈值漏检；原图与探针不删，未宣称修复。
- 第一阶段S5不含Voxy已于12-03封板，见[终局验收](../research/experiment-final_render_matrix.md)。Voxy近远景/LoD、两份故障原件、Sable残差入口、三景输入继续保留。
- 无commit/push/reset，不触碰Prism；周额度常规30%暂停线、Standard、[当前守卫策略](../development/debugging-gpu_diagnostics.md#错误收尾)，不自动重试。

## 下一顺位

1. 统一B已冻结；深层玻璃俄盘原型已淘汰。最终冻结城市队列净省0.200ms、漂移0.178ms；重玻璃仅补一组后净省1.908ms、漂移−0.011ms，原漂移组保留，不择优替换原记录。
2. 终局快飞18窗完成：城市2K FRAME_ONLY净慢0.063ms，城堡净省0.502ms，但P99未改善，未达“不掉帧”；首组城市TIMED清理干扰单列。两图4K Perf快飞均无明确收益。真实RR玻璃墙各8帧及静态A/B已目检，无明显新增发黑/重影；截图停顿不计性能。
3. 标准36窗及3组漂移各一次复核齐：B两图2K均值14.267/13.499ms、P99为22.825/27.261ms，尾帧未达16.67ms。幕墙2K TIMED净省0.907ms，4K FRAME_ONLY/TIMED净省1.419/1.989ms；4K两侧Probe仅修预热起算范围。三档尺寸证实双管线/SER2及11/21输出，部分漂移组不裁决稳定收益。
4. 360s加载统一gzip Probe补采三窗齐：整帧16.748/16.634/16.813ms、P99为33.477/31.017/32.423ms，净省0.147ms；B的持续安静仍未完成，prepare未获净益。全部帧完整，旧容量无效窗原件保留。57项Probe/17项分析测试通过，流式分析与真实A1/B旧结果逐项一致，四个交付构件不变。
5. sparse及必要一次复核齐：City/Remix 4K Perf FRAME_ONLY开启为16.809/16.683ms；City Balanced为48.83FPS，Remix稳定复核45.87FPS，尾帧均未达标。幕墙FO稳定复核净省1.455ms，City干净TIMED快飞净慢0.505ms。静态和五组80帧均已查看，无明显新增结构缺面或染色层次坍塌；截图停顿不作连续运动或用户验收证明，默认false不变。

## 当前交付与决策点

- 交付为同一冻结B及完整实测矩阵，五项性能目标未全部达成，不作性能封板。2K普通均值70.09/74.08FPS，但P99为22.825/27.261ms；默认4K Perf约48/53FPS，Balanced约43FPS；快飞1% Low仅23.70/21.10FPS，幕墙2K/4K约41/26FPS。
- 更改光照大映射的不可变发布所有权或拆分单个长任务，涉及新的架构边界，需用户拍板；3ms排队预算不能抢占包内工作。未用降低玻璃透明度、采样预算或改默认来凑指标。sparse仅作为可选4K性能预设候选，连续运动及预设定义待用户验收。
- 完整全尺寸静态原图、80帧无损WebP、指标、环境和慢帧仍保留。三景Native输入及旧A/S5 JAR转为逐字节SHA验证冷归档，重跑前按本轮实验的恢复命令取回；最终B及符号可直接使用。Native增量缓存和全部故障原件未清退，详见[本轮收尾记录](../research/experiment-phase1_performance_closeout.md#终局安全点退役范围)。
- 两仓最终Markdown/严格离线合规均0失败0警告，状态页少于100行；现役存储口径两仓约14.955GiB、仓外4.851GiB。最终最小源检查通过，未重编未变的Native；四构件SHA及19:08停止原件SHA再次核对不变。

## 2026-11-28 R2.3.4 断点

22:13内存守卫与22:28设备丢失原件保留在 `validations/conformance-takeover/result/r234-contact-faces-20261128/`。旧批准按原始标记登记，本次新停止按当前交接锚点执行。
