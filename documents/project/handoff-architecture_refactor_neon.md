# Radiance 架构分析、重构方案与第一轮执行交接

- 交接日期：2026-11-20
- 接收者：Sol
- 目标分支与工作区现状：直接在当前未提交脏工作区接续（起点本体 `bf67c6c`、Extra `8fdbe21`，叠加 Sol 于 2026-11-18 至 2026-11-19 的 `wavefront` / `optical_guides` / `compact_material` 改动及本轮 2026-11-20 改动；未执行任何 `git commit`、`git push` 或 `git reset`）
- 关联仓内文档：[项目规范](../AGENTS.md)、[构建与本地验证](../development/procedure-build.md)、[跨层执行减负与介质静止重建](../research/experiment-renderer_followthrough.md)、[建议词表](../../gradle/conventions/specification/reference/glossary-vocabulary.md)
- 关联仓外只读资料（位于 `D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/`）：
  - Neon 原始外部原型探索：`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/docs/00-INDEX.md`（及同目录 `01`–`05`）
  - Sol 四轮复测与 Wavefront 集成记录：`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/radiance-recheck-20261119/RESULTS.md`、`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/architecture-gate-20261119/RESULTS.md`、`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/production-query-20261119/RESULTS.md`、`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/integrated-wavefront-20261119/RESULTS.md`
  - 架构门槛复测入口：`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/architecture-gate-20261119/run-gate.py`。按场景从仓内冻结快照生成 `build/neon-scene-cache/`，首次生成前检查存储预算。
  - 本轮直接实测脚本与汇总：`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/neon-direct-20261120/ablation_summary.md`、`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/neon-direct-20261120/phase1/phase1_summary.md`、`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/neon-direct-20261120/phase1_v2/phase1_v2_summary.md`、`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/neon-direct-20261120/run_phase1_v2.py`

> 按[建议词表](../../gradle/conventions/specification/reference/glossary-vocabulary.md)约定，本交接文档在 Sol 接手并完成相应工作闭环后应予以删除。

## 一、结合 Neon 实验与 Sol 半成品分析得出的 Radiance 架构问题

### 1.1 Neon 原型与 Sol 四轮复测分歧的综合诊断

1. **Neon 外部原型（`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/docs/00-INDEX.md`）证实了硬件执行天花板，但高估了单一机制切换的迁移收益**：
   - Neon 原型在 RTX 4080 SUPER 上实测出：32 视距下 Primary RayQuery 相比硬件光栅 Visibility Buffer 快 1.7×–6.55×（4K DLSS-RR Balanced 主命中 `0.33 / 0.51 / 0.87 ms`），简化 RayQuery + TLAS + 独立 DLSS-RR Preset-F 在 1440p Bal 合计 `3.86 / 4.26 / 4.11 ms`、4K Bal 合计 `7.39 / 7.96 / 8.17 ms`。
   - 但该原型尚未接入完整生产级 LabPBR 材质、多层嵌套介质与重建引导全部状态，因此原型帧时与生产路径之间存在巨大语义差额。
2. **Sol 在 2026-11-19 的四轮严格受控复测精准证伪了三个容易误判的优化方向**：
   - **仅靠压缩队列本身无稳定提速**：在等工作量下（`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/radiance-recheck-20261119/RESULTS.md`），虽然复现了 4K 简化核心合计约 `7.0 / 7.8 / 7.8 ms` 的量级，但压缩队列相对常规多通道在城市与重玻璃仅差 `0.2–0.9%`，Remix 上反而慢 `4.0–4.7%`（1485×835 常规 `1.788 ms` vs 压缩 `1.872 ms`；2227×1253 常规 `3.041 ms` vs 压缩 `3.163 ms`）。
   - **遍历 API 切换（RayQuery vs RT Pipeline）不是大头，盲目内联巨型材质反致暴退**：在同 TLAS 与材质下（`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/architecture-gate-20261119/RESULTS.md`），2227×1253 双分支测试中 RayQuery 相对 RT Pipeline 仅省 `0.030–0.110 ms`（城市 `0.428 / 0.483 ms`，Remix `0.547 / 0.657 ms`，重玻璃 `2.104 / 2.134 ms`）。而在生产引导路径中把完整材质求值直接内联进 `raygen` 的 RayQuery 后（`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/production-query-20261119/RESULTS.md`），重玻璃 World PT 从 `37.28` / `35.94 ms` 暴退至 `49.72 ms`，主队列退步 `+12.5～13.7 ms`。
   - **CPU 桥接瓶颈在于批量增量更新而非 FFI 语法**：同工作量配对下 JNI 与 FFM 无稳定差距（`radiance-recheck-20261119/RESULTS.md`），真正决定 CPU 端开销的是静态场景按页增量与减少逐行复制。
3. **Sol 当前 Wavefront 半成品为何尚未带来整帧收益**：
   - 根据 `D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/integrated-wavefront-20261119/RESULTS.md`，当前半成品处于**新旧双栈混跑**状态：Wavefront 计算只接管了等价纯不透明首面和部分面积光可见性，而复杂材质、二级介质、特殊图层、次级弹射与完整光路仍退回原有 RT Pipeline；同时四像素队列、首面记录与间接光中间输出新增了 `68 B/像素` 逻辑缓冲与带宽开销（1485×835 约 `80.4 MiB`，2227×1253 约 `181.0 MiB`）。
   - 反观 Sol 已落地的独立光学引导着色器 `components/native_renderer/src/shader/world/ray_tracing/internal/vanilla-pt/world/optical_guides.rgen`（`staged_optical_guides`），在生产路径补测中已在三场景拿到稳定净收益（`production-query-20261119/RESULTS.md` 主队列 P50：重玻璃 `-2.819 ms`、城市 `-1.756 ms`、Remix `-0.577 ms`），且除运动向量底/侧缘极少数局部偏移外（1485×835 下内视缩放无异常）与基线高度接近，但当前默认仍关闭。
   - 此外半成品中存在 3 处实现缺口（均已在本轮修复并验证）：Set 1 描述符阶段标志缺少 `VK_SHADER_STAGE_COMPUTE_BIT`；`nativeLowLatencyEnabled()` 与 `wavefrontSceneEnabled()` 强绑定导致 2-slot + `VK_NV_low_latency2` 无法独立验证；`compact_material` 的 `UNORM8/255` 编解码存在舍入漂移。

### 1.2 本轮 Round 1A 生产 Vanilla PT 毫秒级消融数据

为量化当前生产路径每一毫耗时的去向，本轮在固定基线（2560×1440 输出 / 1485×835 内部、DLSS-RR `model=6`、`warmup=40`、`frames=90`、`route=turn`、`RADIANCE_SER_MODE=0`、`RADIANCE_NATIVE_FRAME_WORKER=0`）上完成了三场景消融（`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/neon-direct-20261120/ablation_summary.md`）：

| 场景 | 测试窗口 | world P50（ms） | guides P50（ms） | sharc-upd P50（ms） | DLSS-RR P50（ms） | main-queue P50（ms） | 相对 `w0_staged` main 变化 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- |
| city | `w0_start`（未开 `staged_optical_guides`） | 19.620 | 0.000 | 1.339 | 2.387 | 24.832 | 基准（未剥离引导，且首窗含系统波动） |
| city | `w0_staged`（开启 `staged_optical_guides`） | 14.758 | 0.930 | 1.329 | 2.187 | 20.648 | 基准 `0.000` |
| city | `a_prim_only`（仅首面，去掉次级弹射） | 1.700 | 0.938 | 1.388 | 2.507 | 7.996 | `-12.652 ms`（`world+guides -13.050 ms`） |
| city | `a_force_opaque_sec`（次级射线强行 `OPAQUE` 跳过 AnyHit） | 11.202 | 0.940 | 1.331 | 2.188 | 17.017 | `-3.631 ms`（`world+guides -3.546 ms`） |
| city | `a_no_contact`（关闭介质接触追踪） | 14.491 | 0.880 | 1.302 | 2.182 | 20.081 | `-0.567 ms` |
| city | `a_sharc_50k` / `a_no_pom` / `w0_end` | 14.562 / 14.603 / 17.815 | 0.928 / 0.938 / 0.000 | 1.334 / 1.317 / 1.333 | 2.186 / 2.183 / 2.187 | 20.412 / 20.560 / 22.723 | `-0.236 / -0.088 / +2.075 ms` |
| remix | `w0_start` | 14.727 | 0.000 | 1.492 | 2.200 | 19.704 | 未剥离引导基准 |
| remix | `w0_staged` | 13.550 | 0.352 | 1.438 | 2.197 | 18.763 | 基准 `0.000` |
| remix | `a_prim_only` | 2.423 | 0.362 | 1.551 | 2.402 | 8.221 | `-10.543 ms`（`world+guides -11.117 ms`） |
| remix | `a_force_opaque_sec` | 11.953 | 0.356 | 1.500 | 2.531 | 17.966 | `-0.797 ms`（`world+guides -1.594 ms`，DLSS 升至 2.531） |
| remix | `a_no_contact` | 13.310 | 0.297 | 1.161 | 2.203 | 18.643 | `-0.120 ms`（`world+guides -0.295 ms`） |
| remix | `a_sharc_50k` / `a_no_pom` / `w0_end` | 13.938 / 13.927 / 15.472 | 0.355 / 0.354 / 0.000 | 1.468 / 1.506 / 1.529 | 2.401 / 2.195 / 2.405 | 19.634 / 19.272 / 20.773 | `+0.871 / +0.509 / +2.010 ms` |
| glass | `w0_start` | 43.370 | 0.000 | 3.426 | 2.192 | 50.172 | 未剥离引导基准 |
| glass | `w0_staged` | 31.664 | 3.791 | 3.335 | 2.198 | 42.992 | 基准 `0.000` |
| glass | `a_prim_only` | 2.089 | 4.388 | 3.385 | 2.191 | 13.219 | `-29.773 ms`（`world+guides -28.979 ms`） |
| glass | `a_force_opaque_sec` | 22.075 | 3.788 | 3.395 | 2.196 | 33.422 | `-9.571 ms`（`world+guides -9.592 ms`） |
| glass | `a_no_contact` | 26.669 | 2.846 | 2.281 | 2.195 | 35.706 | `-7.287 ms`（`world+guides -5.940 ms`，`sharc-upd -1.054 ms`） |
| glass | `a_sharc_50k` / `a_no_pom` / `w0_end` | 29.652 / 30.469 / 39.712 | 3.804 / 3.788 / 0.000 | 3.376 / 3.404 / 3.414 | 2.195 / 2.190 / 2.197 | 40.026 / 40.806 / 46.380 | `-2.967 / -2.187 / +3.388 ms` |

### 1.3 Radiance 优化困难的五大结构性根因

综合上述分析与 Round 1A 数据，当前 Radiance 难以跑快的核心结构性债务有五项：

1. **单着色器状态爆炸（`world.rgen` 负载过重）**：默认模式下光学引导与主成像耦合在同一个 `world.rgen` 中，`rt-stack pass=world update=0 raygen` 栈开销高达 `1120 B`。仅启用 `staged_optical_guides` 将首面引导剥离后，`raygen` 栈立即降至 `384 B`（降幅 65.7%），三场景均直接获得显著正收益。
2. **约 90% 的世界 GPU 耗时发生在次级弹射与光路遍历**：去掉次级弹射后，城市 / Remix / 重玻璃的 `world` 耗时分别只剩 `1.700 / 2.423 / 2.089 ms`。只改造首面或只加速 CPU-GPU 桥接无法撼动次级弹射大头。
3. **静态区块 BLAS 混装强迫硬件退出、全量走软件 AnyHit（最大无损红利）**：[chunks.cpp](../../components/native_renderer/src/core/render/chunks.cpp) 将同一区块内的纯不透明几何、镂空（cutout）、半透几何（translucent）以及带有 `FACE_PAIRED_BIT` 的双面成对薄片合并在单一 BLAS 中。受 `ModelRules` 背面剔除、薄片成对配对与镂空语义约束，整个区块实例无法设置 `VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR`，导致哪怕射线命中纯石头或砖墙，也要在 BVH 遍历中频繁中断唤醒 `default.rahit` 进行软件判定。Round 1A 实测次级射线跳过 AnyHit 的理论无损上界为：城市 `-3.631 ms`、Remix `-1.594 ms`（`world+guides`）、重玻璃 `-9.571 ms`。
4. **两趟式介质接触续接导致重复遍历与状态重算**：现有 [medium_boundary_state.glsl](../../components/native_renderer/src/shader/util/medium_boundary_state.glsl) 与 [medium_boundary_trace.glsl](../../components/native_renderer/src/shader/util/medium_boundary_trace.glsl) 在检测到 `potentialMediumContact` 后，不直接在本地处理，而是设置 `mediumContactPending` 回到 `rgen`，再用 `gl_RayFlagsNoOpaqueEXT` 对同一线段整段重追一次。重玻璃上该机制导致 `7.287 ms` 开销（并连带放大 `sharc-upd` `+1.054 ms`、`guides` `+0.945 ms`）。
5. **区块级海量未压缩 BLAS 造成的显存膨胀与着色器变体敏感度极高**：每个区块独立建未压缩 BLAS 占用 `1.36–1.47 GB`（约 `16.9k–19.0k` 个 BLAS）；若在未做 Compaction 时启用 `PREFER_FAST_TRACE`（扩至 `1.48–1.67 GB`），直接引发 L2/显存抖动退化。同时 `default.rchit` 栈深与寄存器极为紧张，增加全局 SBT 命中组或向其中塞入额外逻辑极易触发跨图发散与占用率滑坡。

## 二、经第一轮实测修正后的分阶段重构方案

### 2.1 第一阶段（Round 1B 与 Round 1B-2）对照实验与四条硬设计定论

围绕“静态区块 BLAS 拆分 + `PREFER_FAST_TRACE`/压缩 + 内联介质接触（用 `findContactBoundary` 的局部短距 `rayQueryEXT` 取代两趟重追）”，本轮先后执行了两套独立受控实验：

- **Round 1B（全量不透明 Sub-geometry 拆分 + 未压缩 `PREFER_FAST_TRACE` + 单体 `default.rchit` 内联接触）**，详见 `D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/neon-direct-20261120/phase1/phase1_summary.md`：
  - **city**（`chunkInst 16698→25170, opaqueGeoms 10062→15670, splitPairedGeoms=2119`, `ext_during=9`）：`P0_start 22.015`（DLSS `2.391`，pre `sm_clock=300`）→ `P1_fast_trace 20.447`（`builtBytes 1.367G→1.485G`）→ `P2_split_opaque 19.638`（`world 13.942`, `-0.809 ms` vs `P1`）→ `P3_inline_contact 20.333`（`+0.696 ms` vs `P2`, `world +0.397 ms`）→ `P0_end 19.932`（DLSS `2.183`）。
  - **remix**（`chunkInst 18838→29499`, `ext_during=8`）：`P0_start 18.970` → `P1_fast_trace 20.511`（`+1.541 ms`, `builtBytes 1.475G→1.595G`）→ `P2_split_opaque 20.460` → `P3_inline_contact 22.030`（`+1.570 ms` vs `P2`）→ `P0_end 18.749`。
  - **glass**（`chunkInst 16835→25007`, `ext_during=1`）：`P0_start 47.442` → `P1_fast_trace 44.949` → `P2_split_opaque 35.842`（`world 25.839`, **`-9.107 ms`** vs `P1`）→ `P3_inline_contact 32.964`（`world 23.656`, **`-2.878 ms`** vs `P2`, `sharc-upd -0.533 ms`）→ `P0_end 41.096`。
  - **固定视角图像对拍（`2560×1440 RGBA16F, route=fixed, warmup=16, frame=3`）**：`P2_split_vs_P3_inline` 在城市与重玻璃均 **Bit-identical**（`non_finite=0`, `clamped01_mae=0.000000`, `PSNR=999.00 dB`）；`P0_vs_P2_split` 均无 NaN/Inf，城市 `PSNR=47.37 dB`（`MAE=0.001375`）、重玻璃 `PSNR=52.75 dB`（`MAE=0.001425`）。
- **Round 1B-2（选择性仅拆毒化区块 + `FAST_BUILD` + `solid`/`cutout`/`cutout_mipped` 专用 HitGroup vs 单体 + Compaction 对照）**，`ext_during=0` 全程干净，详见 `D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/neon-direct-20261120/phase1_v2/phase1_v2_summary.md`：

| 场景 | 变体 | BLAS 统计 / activeBytes | world P50（ms） | DLSS-RR P50（ms） | main P50（ms） | 关键对照结论 |
| --- | --- | --- | ---: | ---: | ---: | --- |
| city | `B0_start` | 16,896 / `1.367 GB` | 14.412 | 2.183 | 20.124 | 起点基线（`B0_end 19.359`） |
| city | `B1_sel_split_fb` | `chunkInst 5646→11254`, `pureOpaqueForced=7198` | 14.652 | 2.384 | 21.022 | 同进程基准（DLSS 时钟低档） |
| city | `B2_sel_split_fb_inline_hg` | 同 `B1` + 3 个非透射 HitGroup | 19.494 | 2.401 | **26.374** | vs `B1`: **`+5.352 ms`**（严重退化） |
| city | `B3_sel_split_fb_inline_mono` | 同 `B1` + 单体 `default.rchit` 内联 | 15.096 | 2.385 | **21.623** | vs `B2`: **`-4.751 ms`**；vs `B1`: `+0.601 ms` |
| city | `B4_sel_split_ft_compact` | 22,504 BLAS 压缩至 `498.3 MB` | 18.459 | 2.190 | 24.901 | 仍用 `inline_hg`，vs `B2` 快 `1.473 ms` |
| remix | `B0_start` | 19,038 / `1.475 GB` | 12.879 | 2.191 | 18.028 | 起点基线（`B0_end 18.018`） |
| remix | `B1_sel_split_fb` | `chunkInst 4684→9339`, `pureOpaqueForced=6338` | 12.783 | 2.190 | **17.871** | vs `B0_start`: `-0.156 ms` |
| remix | `B2_sel_split_fb_inline_hg` | 同 `B1` + 3 个非透射 HitGroup | 13.687 | 2.188 | **18.784** | vs `B1`: **`+0.912 ms`** |
| remix | `B3_sel_split_fb_inline_mono` | 同 `B1` + 单体 `default.rchit` 内联 | 14.628 | 2.414 | 20.235 | 窗口内 DLSS-RR 跳升（降频） |
| remix | `B4_sel_split_ft_compact` | 23,693 BLAS 压缩至 `526.4 MB` | 14.708 | 2.386 | 20.253 | 活跃显存压缩约 69% |
| glass | `B0_start` | 16,968 / `1.359 GB` | 34.432 | 2.404 | 46.647 | 起点基线（`B0_end 40.941`） |
| glass | `B1_sel_split_fb` | `chunkInst 5565→11092`, `pureOpaqueForced=7563` | 34.009 | 2.428 | **46.870** | 选择性拆分丢失了 `P2` 的 `-9 ms` 增益 |
| glass | `B2_sel_split_fb_inline_hg` | 同 `B1` + 3 个非透射 HitGroup | 37.566 | 2.203 | **49.246** | vs `B1`: **`+2.376 ms`** |
| glass | `B3_sel_split_fb_inline_mono` | 同 `B1` + 单体 `default.rchit` 内联 | **27.224** | 2.202 | **37.924** | vs `B2`: **`-11.322 ms`**；vs `B1`: **`-8.946 ms`** |
| glass | `B4_sel_split_ft_compact` | 22,495 BLAS 压缩至 `495.1 MB` | 36.932 | 2.385 | 47.797 | vs `B2`: `-1.449 ms` |

Round 1B-2 固定视角对拍同样确认：`B1_vs_B2_inline_hg` 在 `city` 与 `glass` 均 **Bit-identical**（`MAE=0.000000`, `PSNR=999.00 dB`, `non_finite=0`）；`B0_vs_B1_sel_split` 为 `0` NaN/Inf、`city 47.37 dB`（`MAE=0.001372`）、`glass 52.75 dB`（`MAE=0.001425`）。

**由实测锁定的四条硬定论（Phase 1-v2 门禁未通过，须据实调整方案）**：

1. **禁止将 `default` HitGroup 拆分为 `solid` / `cutout` / `cutout_mipped`**：`rt-stack` 实测所有命中组栈深均保持 `320/0` 丝毫未降，但新增三个命中组变体导致 `city` 暴退 `+4.751 ms`、`glass` 暴退 `+11.322 ms`（相较单体 `B3_inline_mono`），原因是 SBT 命中组数量膨胀及相邻射线间 HitGroup 发散破坏了调度与指令缓存局部性。
2. **`PREFER_FAST_TRACE` 必须绑定运行态 BLAS Compaction**：未压缩 `PREFER_FAST_TRACE` 让 Remix 退步 `+1.541 ms`；启用 Compaction 后静态 BLAS 活跃显存从 `1.38–1.67 GB` 骤降至 `495–526 MB`（节省近 69%），且 `B4` 比同着色器未压缩 `B2` 快 `1.45–1.47 ms`。
3. **静态 BLAS 拆分不能用过保守的 `chunkNeedsBlasSplit` 跳过普通 `solid + cutout` 混合区块**：Phase 1-v2 的 `B1` 在重玻璃仅得 `46.870 ms`（因为大量无毒化 `solid + cutout` 区块整块保持非不透明），丢掉了 Phase 1 `P2`（`35.842 ms`，单独拆分不透明桶并置 `FORCE_OPAQUE`）拿到的 `-9.1 ms` 核心收益。因此后续应恢复基于全不透明桶拆分（配合 `P2`），并由后续阶段通过区域合并把实例数压下来。
4. **单体 `inline_mono` 内联接触在重玻璃大胜（`-2.88`～`-8.95 ms`）但在不透明场景存在 `+0.4`～`+1.5 ms` 常驻代价**：需先回撤 HitGroup 拆分并在“全拆分（`P2`）+ `FAST_TRACE` + Compaction”基线上对 `old_contact` vs 单体 `inline_mono` 做干净同进程对比；如若不透明场景税仍高于收益门槛，可将内联接触限定于独立/专用透射路径或仅由主命中透射分流触发，避免无谓拖慢城市和 Remix。

### 2.2 修正后的四阶段演进路线图

| 阶段 | 核心目标 | 关键手段与门禁 | 预计收益重点 |
| --- | --- | --- | --- |
| Phase 1 收口 | 在三场景无退化前提下兑现 BLAS 分桶 + 压缩 + 介质接触净收益 | 回撤 `configs.json` 命中组拆分；验证“全不透明桶拆分（`P2`）+ `PREFER_FAST_TRACE` + Compaction”下 `old_contact` vs `inline_mono`；过门禁后按 G-02 清理死代码并验证全部 SPIR-V | 重玻璃 `-9～-14 ms`，显存活跃 BLAS 降 ~`880 MB` |
| Phase 2（GPU-1） | 消除全拆分导致的 TLAS 实例膨胀并合并区域静态 BLAS | 将分散区段按 `4×4×4` 区块区域合并为紧凑静态 BLAS（[chunks.cpp](../../components/native_renderer/src/core/render/chunks.cpp) 配合异步 Compaction），实测 `pt-pass/world`、TLAS 构建与实例增量刷新 | 城市 & Remix 遍历与 TLAS 开销收口，控住实例数增长 |
| Phase 3（GPU-2 & 运行链） | 降低引导/缓存/提交底座固定开销 | 1) 完成 `staged_optical_guides`（`components/native_renderer/src/shader/world/ray_tracing/internal/vanilla-pt/world/optical_guides.rgen`）残余侧缘运动排查与默认化；2) `sharc-resolve-gpu` 稀疏/紧凑派发替代固定 `2^23` 空转；3) 基于已拆出的 `nativeLowLatencyEnabled()` 独立实测 2-slot + Reflex 2；4) 治理 `BannerBlockEntity`/静态页 CPU 上传 | 城市 `-1.8～-3 ms`，整帧系统延迟大幅下降 |
| Phase 4（Wavefront 抉择） | 按数据决定 Wavefront 演进或简化退场 | 仅当 Phase 1–3 后仍无法满足目标帧率且次级光路（如重玻璃多弹射/大光影）需要 GPU 队列重排时，才保留 Wavefront 算力路线；否则吸收其紧凑场景页、2-slot timeline 与显存页管理器后移除双栈冗余 | 彻底消除维护成本与 `68 B/px` 双栈中间件开销 |

## 三、目前已部分执行的改动清单与现状分类

本轮（2026-11-20）在工作区共修改 26 个文件，均未提交。按当前验证状态分为三类：

### 3.1 A 类：已验证通过、建议保留（9 个文件）

- `ray_tracing_module.cpp`：为 Set 1 描述符补齐 `VK_SHADER_STAGE_COMPUTE_BIT` 阶段标志。
- `wavefront_scene.hpp`、[device.cpp](../../components/native_renderer/src/core/vulkan/device.cpp)、[render_framework.cpp](../../components/native_renderer/src/core/render/render_framework.cpp)、[streamline_runtime.cpp](../../components/native_renderer/src/core/render/streamline_runtime.cpp)：新增并接入 `nativeLowLatencyEnabled()`，解耦低延迟 2-slot 管线与 `wavefrontSceneEnabled()`。
- [compact_material.hpp](../../components/native_renderer/src/core/render/compact_material.hpp)、[material_palette.glsl](../../components/native_renderer/src/shader/util/material_palette.glsl)、[material_palette_test.cpp](../../components/native_renderer/tests/material_palette_test.cpp)、[spring_material_gpu_test.cpp](../../components/native_renderer/tests/spring_material_gpu_test.cpp)：精确 IEEE-754 `UNORM8/255` 材质编解码及主机/GPU 契约（`mcvr.material-palette` 与 `mcvr.material-palette-gpu` 已通过）。

### 3.2 B 类：基础设施就绪、拆分与压缩策略待调优（9 个文件）

- [chunk_geometry_layout.hpp](../../components/native_renderer/src/core/render/chunk_geometry_layout.hpp)、[chunk_geometry_layout_test.cpp](../../components/native_renderer/tests/chunk_geometry_layout_test.cpp)：提供多桶 `ChunkTraversalBucket`、`effectiveFaces`、`splitPairedSolidQuads`、多桶 `plan` 及 `chunkNeedsBlasSplit` 与单测（`mcvr.chunk-geometry-layout` 已通过；`chunk_geometry_layout_test.cpp` 已修复 `GEOMETRY_WORLD_SOLID_TRANSPARENT` 误写）。
- [chunk_scene_metadata.hpp](../../components/native_renderer/src/core/render/chunk_scene_metadata.hpp)、[static_chunk_scene.hpp](../../components/native_renderer/src/core/render/static_chunk_scene.hpp)、[chunks.hpp](../../components/native_renderer/src/core/render/chunks.hpp)、[chunks.cpp](../../components/native_renderer/src/core/render/chunks.cpp)：实现多分区 `ChunkBlasPartition`、`blasAddress` 缓存与薄片 `pairedGeometryBit` 恢复。注意当前 `chunks.cpp` 仍处于 Phase 1-v2 的 `chunkNeedsBlasSplit` 选择性拆分与 `VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR`（未接入运行态 BLAS Compaction）。
- [world_prepare.hpp](../../components/native_renderer/src/core/render/modules/world/ray_tracing/submodules/world_prepare.hpp)、[world_prepare.cpp](../../components/native_renderer/src/core/render/modules/world/ray_tracing/submodules/world_prepare.cpp)：修复多分区 Voxy `handoffNear` 与持有页遍历问题。
- [scene_replay.cpp](../../components/native_renderer/src/core/diagnostics/scene_replay.cpp)：增加选择性 `splitOpaqueBlas`、未拆分全不透明实例 `pureOpaqueForced`（`FORCE_OPAQUE`）、`allVerticesAlphaOpaque` 与 `contactFilter.primitives == 0` 保护及日志统计。注意其 `splitOpaqueBlas` 目前同样采用的是 Phase 1-v2 选择性条件。

### 3.3 C 类：Phase 1-v2 门禁未通过、须优先回撤或完成决策（8 个文件）

- **必须回撤的 HitGroup 拆分改动**：
  - `vanilla-pt/configs.json` 与 `advanced/configs.json` 中新增的 `solid`、`cutout`、`cutout_mipped` 三个 HitGroup。
  - `vanilla-pt/world/default.rchit`、`advanced/world/default.rchit`、`advanced/primary/default.rchit` 中针对 `RADIANCE_NON_TRANSMISSIVE_HIT` 的条件包含分支（此前顺带修复了 `#extension GL_EXT_ray_query : require` 以便 [labpbr_rain_exposure.glsl](../../components/native_renderer/src/shader/util/labpbr_rain_exposure.glsl) 编译）。
- **待最终决断与清理（G-02）的内联介质接触改动**：
  - [medium_boundary_state.glsl](../../components/native_renderer/src/shader/util/medium_boundary_state.glsl)、[medium_boundary_trace.glsl](../../components/native_renderer/src/shader/util/medium_boundary_trace.glsl)、`advanced/common/primary_surface_hit.glsl`：当前 `MEDIUM_BOUNDARY_INLINE_CONTACT` 默认为 `1`（内联路径），由于门禁未通过，原 `MEDIUM_BOUNDARY_INLINE_CONTACT == 0`、`mediumContactPending`、`mediumContactResume` 及各 `.rahit` 中的 `0x40000000u` 绕过守卫均保留未删。下一步应先回撤 HitGroup 拆分后再测，按实测决定默认取 `0` 或 `1`，确定后按 G-02 删净废止支路。

### 3.4 当前构建与环境核对结果

- 虚拟盘与进程状态：虚拟盘 `R:` 已卸载（`Test-Path R:\` 为 `False`）；无后台重放或采样残留；`D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/neon-direct-20261120/phase1_v2/` 内 `*.bin` 计数为 `0`。
- 构建缓存：`components/native_renderer/build/v/CMakeCache.txt` 当前为 `MCVR_BUILD_SCENE_REPLAY:BOOL=OFF`；`components/native_renderer/build/runtime/core.dll`（`2026/11/20 14:30:32`）与 `components/native_renderer/build/runtime/scene_replay_core.dll`（`2026/11/20 14:22:53`）均已成功编译（`core.dll` 与着色器已执行 `cmake --install`）。
- 本轮 CTest 实测（`AvailCommitGiB=65.97`）：以下 7 项定向 Host + GPU 测试 `7/7 Passed`（耗时 `1.35 sec`）：`mcvr.material-palette`、`mcvr.query-policy`、`mcvr.chunk-scene-metadata`、`mcvr.static-chunk-scene`、`mcvr.chunk-geometry-layout`、`mcvr.medium-optics-gpu`、`mcvr.material-palette-gpu`。

## 四、Sol 接手执行步骤与注意事项

### 4.1 接手执行步骤

以下命令全部从仓库根目录 `D:/Workspaces/Repositories/GitHub/RecRivenVI/Radiance` 执行；`<tag>` 替换为本次唯一运行标签。

1. 核对当前 `CMakeCache.txt`、工作区脏文件与可用提交内存，确保 `R:` 未挂载且满足[当前启动余量](../development/debugging-gpu_diagnostics.md#错误收尾)。

   ```powershell
   git status --short
   if (Test-Path R:\) { subst R: /d }
   Select-String -Path components/native_renderer/build/v/CMakeCache.txt -Pattern "^MCVR_BUILD_SCENE_REPLAY:"
   [Math]::Round(((Get-CimInstance Win32_OperatingSystem).FreeVirtualMemory * 1024) / 1GB, 2)
   ```

   验收条件：输出含 `MCVR_BUILD_SCENE_REPLAY:BOOL=OFF`，`R:` 不存在，可用提交内存满足当前启动建议值。
2. 回撤 3.3 节 C 类中的 HitGroup 拆分与 `RADIANCE_NON_TRANSMISSIVE_HIT` 分支（清理 `vanilla-pt/configs.json`、`advanced/configs.json` 的 `solid`/`cutout`/`cutout_mipped` 条目及三个 `default.rchit` 与 [medium_boundary_state.glsl](../../components/native_renderer/src/shader/util/medium_boundary_state.glsl) 中的相关宏分支）。

   验收条件：`Get-ChildItem components/native_renderer/src/shader -Recurse | Select-String "RADIANCE_NON_TRANSMISSIVE_HIT"` 无任何输出。
3. 在 [chunks.cpp](../../components/native_renderer/src/core/render/chunks.cpp) 与 [scene_replay.cpp](../../components/native_renderer/src/core/diagnostics/scene_replay.cpp) 中，恢复 `P2` 粒度的全不透明子几何 BLAS 拆分（而非选择性仅拆毒化区块），并在全不透明场景同步实测与验证 `PREFER_FAST_TRACE` + 真实 BLAS Compaction。
4. 按双 Pass 规范编译（先 `ON` 编 `mcvr_scene_replay_runtime`，禁止执行 `cmake --install`；再 `OFF` 编 `core`、`shaders` 及测试并安装）后执行 7 项定向 CTest。

   ```powershell
   subst R: D:\Workspaces\Repositories\GitHub\RecRivenVI\Radiance
   try {
       cmake -S R:/components/native_renderer -B R:/components/native_renderer/build/v -DMCVR_BUILD_SCENE_REPLAY=ON
       cmake --build R:/components/native_renderer/build/v --config RelWithDebInfo --target mcvr_scene_replay_runtime shaders --parallel 4
       cmake -S R:/components/native_renderer -B R:/components/native_renderer/build/v -DMCVR_BUILD_SCENE_REPLAY=OFF
       cmake --build R:/components/native_renderer/build/v --config RelWithDebInfo --target shaders core mcvr_chunk_geometry_layout_test mcvr_chunk_scene_metadata_test mcvr_static_chunk_scene_test mcvr_material_palette_test mcvr_query_policy_test mcvr_material_palette_shader mcvr_spring_material_gpu_test mcvr_medium_optics_shader mcvr_material_faces_gpu_test --parallel 4
       cmake --install R:/components/native_renderer/build/v --config RelWithDebInfo
       ctest --test-dir R:/components/native_renderer/build/v -C RelWithDebInfo --output-on-failure -V -R "^(mcvr\.chunk-geometry-layout|mcvr\.chunk-scene-metadata|mcvr\.static-chunk-scene|mcvr\.material-palette|mcvr\.query-policy|mcvr\.material-palette-gpu|mcvr\.medium-optics-gpu)$"
   } finally {
       if (Test-Path R:\) { subst R: /d }
   }
   ```

   验收条件：`components/native_renderer/build/v/CMakeCache.txt` 以 `MCVR_BUILD_SCENE_REPLAY:BOOL=OFF` 结束，7 项 CTest 返回 `7/7 Passed` 且无跳过项。
5. 复用或复制 `D:/Workspaces/Artifacts/Radiance/NextGenArchitecture/measurements/neon-direct-20261120/run_phase1_v2.py`，在三场景（`city`、`remix`、`glass`）执行同时钟同进程 A/B/A 对照，比较“全拆分 + `FAST_TRACE` + Compaction + `old_contact`”与“全拆分 + `FAST_TRACE` + Compaction + 单体 `inline_mono`”及“2-slot 低延迟”。

   验收条件：生成带 `<tag>` 的独立结果目录与固定视角对拍表（0 NaN/Inf、无设备丢失），全部中间 `.bin` 通过 Windows 回收站清理。
6. 按第 5 步实测结果落实最终路径后，按 G-02 删净废弃的 `MEDIUM_BOUNDARY_INLINE_CONTACT` 条件支路、完成 `vanilla-pt` 与 `advanced` 全量 SPIR-V 校验，随后按 2.2 节推进 Phase 2（`4×4×4` 静态 BLAS 合并）与 Phase 3。
7. 完成阶段收口后执行全量检查并删除本交接文档：

   ```powershell
   .\gradlew.bat spotlessApply check verifyRelease --offline
   ```

   验收条件：`check` 与 `verifyRelease` 返回退出码 `0`。

### 4.2 强制红线与环境注意事项

- **Git 与 EULA 边界（G-04、X-07）**：未经使用者明确授权，严禁执行 `git commit`、`git push`、`git reset` 或篡改历史，也不得擅自修改 `local.toml` 的 `eula`。
- **路径与构建边界（按 [构建组件脚本](../../components/native_renderer/build.gradle.kts)）**：Windows 下所有 CMake/CTest 必须在 `subst R:` 下执行，确保 `try/finally` 自动卸载；严禁在 `MCVR_BUILD_SCENE_REPLAY=ON` 状态下执行 `cmake --install` 污染产物。
- **GPU 运行保护与并发边界**：遵循[当前守卫策略](../development/debugging-gpu_diagnostics.md#错误收尾)，保留设备丢失即停及不自动重试；SER采用当前任务明确批准的既有路径，不扩展新管线，FG维持冻结。按实机规范将真实GPU与CPU/模拟延时分别记账（X-06）。
- **防安全软件拦截与回收规范（X-12）**：在命令行中禁止嵌套调用 `powershell -ExecutionPolicy Bypass -File ...`，统一使用 `& "<路径>"` 或 `py -3.14 -B`；一切清理（包括采样 `.bin` 与废弃文档）严禁永久删除，必须移入 Windows 回收站并保留退役清单，不得擅删 `STOP*`、`DEVICE_LOST.json`、`third_party/` 与当前在用缓存。
