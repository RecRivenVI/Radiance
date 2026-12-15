# Phase 1 Native 底层改造

## 目标

在签收 Phase 0 上锁定同条件基线，依次实现 Batch A/B/C，分别交付结构、正确性与性能证据。完整结果见[阶段记录](phase-1.1-native_overhaul.md)，当前状态见[交接锚点](status-current.md)。

## 范围

- 仅 Native、最小重定位 JNI、内置 SBT 寻址及对应门禁、测试、文档；不进入 Phase 2–5。
- 保持 D-015/D-022/D-024、名称牌与默认画质语义，不增加非 FG 禁区的 Streamline 依赖。
- 保护 Phase 0、grand-closeout、历史冷归档、模板、研究记录及 Native 增量缓存；不操作 Prism，不提交、推送或重置 Git。
- 维持 32/42/20 GiB、automaticRetry=false 和七天额度 30% 暂停线。

## 步骤

1. 已在首行功能改动前冻结 Step 0 身份与基线：稳态、NRD 零透射/玻璃、RR、准备/SBT、GUI、加载及交互。
2. Batch A 已实现 Timeline、预算压缩、Ring Staging、精确屏障、Spaces COW 与批量重定位，独立通过 93 Native / 31 GPU 及七道门禁。
3. Batch B 已实现四源单类 BLAS、静态配对 SBT、静态前缀、256 格原点、S4/S2 转正与持久引擎共享，独立通过 96 Native / 32 GPU / 20 SPIR-V。
4. Batch C 已实现延迟覆盖命令、抽象 UI MRT、NRD 门控、DLSS 合并调度与帧快照，最终普通构件通过 97 Native / 35 GPU、两仓完整检查、JNI 与七道门禁。
5. 同一最终构件的十个进程级 VVL 1.4.370 功能窗通过；另将两条 RR 私有 SDK 错误原样保留为阻断，不冒称 RR 零错误通过。
6. 已完成 27 个主矩阵、1 个同卡单队列参考及 12 个有界复测窗；原窗全部保留，性能及安静收敛回归如实登记。
7. 已回收可证明副本并保留 SHA；小于 15 GiB 的存储收口仍未满足，完成文档严格核验后停留验收点，等待用户裁定，不继续改代码。

## 结果

- 最终普通 JAR 为 fd73377c01d665dd，core 为 22caf38a164d7e25；完整 SHA、PDB、源码及重放身份见 build/phase1-native-overhaul/final-identity.json。
- 12 类 canonical HitGroup，构建期配对 SBT 768 B，运行期 Hit SBT 上传为 0；原 SPIR-V 体积基线不变，最大增长 0.46%。
- 棘轮：公共 API 5→5、核心/Extra 边界 227→179、宽屏障 23→0、阶段开关 4→2；独立诊断 21 项不增豁免。
- 受限 Native 文件新增 Streamline 引用为 0；SDK 310.9.16 不变，RR 私有资源两条同步错误单独交接。
- 静态复测只有小收益；CPU 准备、GUI 等待、交互和完整路线尾延迟存在回归，不提交性能达标结论。
- 两仓约 17.400 GiB，仓外约 4.878 GiB；存储仍未达收口线。旧读回预留不足曾导致 23.943 GiB，保留事件，不以最终清理覆盖违规事实。
- 实际 FG、人工目视和手感仍待验收；未 commit/push/reset，未触碰 Prism，Phase 2 未开工。
