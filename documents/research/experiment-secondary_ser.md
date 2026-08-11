# 次级光路 SER Batch 1 实装与多卡分发验证

2026-12-03，实装 `SecondaryPathStage` 的 `GL_NV_shader_invocation_reorder` 硬件重排、`MainRay` 零占位整结构 SSA 保存恢复，以及三档多显卡运行时分发。

## 问题

此前 `GL_EXT_shader_invocation_reorder` 在 `glslc --target-env=vulkan1.4 -O` 下会触发 `spirv-opt` 的 SROA/mem2reg 退化，导致 `world_secondary.rgen` 体积暴涨约 `152%–157%`；同时 NVIDIA 驱动在未填充大 `RayPayloadKHR` 跨越 `OpHitObjectTraceRayNV` 与 `OpReorderThreadWithHitObjectNV` 时会导致 `MainRay` 尾部介质边界状态异常，必须避免在全部 8 个光追阶段为 `serPayloadReserve` 额外支付栈税与占位体积。此外主射线阶段 SER（`PrimaryHitStage`）会影响透明折射光学结果，需要永久隔离，并确保非 NVIDIA RTX 40/50 显卡零开销回退 `traceRayEXT`。

## 方法

- 设备与多卡能力分发（[device.cpp](../../components/native_renderer/src/core/vulkan/device.cpp)）：`RADIANCE_SER_MODE` 未设置或为 `auto` 时，仅当设备同时支持 `VK_NV_ray_tracing_invocation_reorder` 且 `rayTracingInvocationReorderReorderingHint == VK_RAY_TRACING_INVOCATION_REORDER_MODE_REORDER_NV` 时自动启用 `rayReorderMode_ = 2`（RTX 40/50 开启）；其余显卡（RTX 20/30、AMD、无硬件 SER 的 Intel）保持 `rayReorderMode_ = 0` 并编译为标准 `traceRayEXT`。显式设置 `RADIANCE_SER_MODE=0` 可作为全局强制关闭开关，`1–4` 保留诊断覆盖语义。
- 阶段隔离与零占位整结构保存恢复：
  - 从 `PrimaryHitStage` 移除 `RADIANCE_SER_MODE` 编译宏传递；仅在 `SecondaryPathStage::appendShaderRequests` 向 `world/world_secondary.rgen` 传递编译宏 `RADIANCE_SER_MODE`；
  - 从 `path_tracing_module.cpp` 与 [ray_payloads.glsl](../../components/native_renderer/src/shader/util/ray_payloads.glsl) 彻底移除 `RADIANCE_SER_PAYLOAD_RESERVE` 及 `serPayloadReserve[4]`；
  - 在 [medium_boundary_trace.glsl](../../components/native_renderer/src/shader/util/medium_boundary_trace.glsl) 仅于 `#if VPT_SECONDARY_RAYGEN && RADIANCE_SER_MODE > 0 && !SHARC_UPDATE` 路径内无分叉执行 SER，并在 `hitObjectTraceRayNV` 之前保存 `MainRay _savedMainRay = mainRay;`，在 `reorderThreadNV(hit)` 之后、`hitObjectExecuteShaderNV(hit, 0)` 之前恢复 `mainRay = _savedMainRay;`。
- 外部包冷编译探针超时容限：因新驱动冷编译 5 条外部包光追管线约 `64.55 s`，将 `AlgorithmPackContractProbe.checkTimeout` 从 `60 s` 放宽至 `120 s`。
- 验证流程：离线以 `glslc --target-env=vulkan1.4 -O` 与 `spirv-val` 校验 19 个热路径 SPIR-V；使用非发行 `mcvr_scene_replay.exe` + `scene_replay_core.dll` 在 `RTX 4080 SUPER`（驱动 `621.40`）运行 4 组干净 `A1(SER=0) / B(SER=auto) / A2(SER=0)`（`warmup=20, frames=60`）及 2 组 120 帧 Aftermath 诊断；随后切回默认 `sceneReplay=false` 编译生产 `core.dll` 与发行包，执行 `check`、`gpuTest`、`verifyRelease`、`Radiance-Extra` `verifyInputs` 及无 Voxy 实机 Smoke 客户端核验。

## 发现

### 热路径 SPIR-V 与测试检查

- `world_secondary.rgen (SER NV)` 为 `150,564 B`（仅比同基线无 SER `150,420 B` 增加 `144 B` / `+0.10%`），`world_secondary.rgen (deterministic, SER NV)` 为 `244,748 B`（比无 SER `244,552 B` 增加 `196 B` / `+0.08%`）；其余 17 条热路径保持零增长，[hot_path_spirv_baseline.json](../../components/native_renderer/tests/hot_path_spirv_baseline.json) 已更新登记全部 19 个变体。
- `:native_renderer:nativeTest`（88/88 项，含 `mcvr.shaders` 与 `mcvr.algorithm-pack-contract`）、`:native_renderer:gpuTest`（29/29 项，RTX 4080 SUPER 默认 `SER=auto` 运行）、`:native_renderer:clangFormatCheck`、Java 全部测试、`verifyRelease`（168 个必需条目）与 `Radiance` 严格合规均通过。

### 离线场景重放与光学一致性（无 Voxy）

| 场景与预设 | 控制组 `A1/A2` 均值 (`SER=0`) | 实验组 `SER=auto` (`enabled=2`) | 主队列变化 | 次级光路变化 | `B vs A1` RGB8 Diff（`mean / gt20 / max`） | `A2 vs A1` 本底（`mean / gt20`） |
| --- | --- | --- | ---: | ---: | --- | --- |
| City Balanced (`1485×835`) | `14.595 ms` (`sec 7.131`) | `11.886 ms` (`sec 4.398`) | `-2.709 ms` | `-2.734 ms` | `0.1337 / 42 / 57` | `0.2104 / 84` |
| Glass Balanced (`1485×835`) | `33.943 ms` (`sec 20.032`) | `23.620 ms` (`sec 9.567`) | `-10.324 ms` | `-10.466 ms` | `0.2785 / 12 / 92` | `0.2806 / 12` |
| Glass Quality (`1707×960`, `4/4/8`, `sparse=false`) | `45.494 ms` (`sec 28.508`) | `31.742 ms` (`sec 13.907`) | `-13.752 ms` | `-14.602 ms` | `0.2537 / 4 / 76` | `0.2559 / 11` |
| City NRD Balanced (`1485×835`, `sparse=false`) | `17.951 ms` (`sec 10.236`) | `15.776 ms` (`sec 7.093`) | `-2.176 ms` | `-3.143 ms` | `0.1876 / 15 / 42` | `0.1662 / 8` |

- 全 4 组 `A1/A2` 均精确记录 `SER requested=0 enabled=0`，实验组均精确记录 `SER requested=auto enabled=2`，`mean_signed_ch` 最大绝对漂移不超过 `0.0169 RGB8`，玻璃折射边缘零异常。
- 2 组 120 帧 Aftermath + `MCVR_DEVICE_LOSS_TRACE=1` + `RADIANCE_RT_STACK_REPORT=1` 诊断全部通过：`diag-city-bal` 主队列 `11.562 ms`（`sec 4.318 ms`），`diag-glass-bal` 主队列 `24.190 ms`（`sec 9.774 ms`）；`0` 次设备丢失、`0` 份 `.nv-gpudmp`、`0` 个 `NaN/Inf`；光追栈实测 `primary_hit=320 B`、`secondary_path=224 B`（零占位成功消除非 SER 阶段 `+32 B` 栈税）。

### 生产构建与实机 Smoke 核验

- 非回放生产构件：`radiance-1.21.1-neoforge-0.1.5-alpha.jar`（`SHA-256: cb023df1206a8acb4687373959d80f1e6650895b2112fb39308907c958c615c0`，`190,898,521 B`）、`core.dll`（`SHA-256: 44f5767cc1ff99c709e96be286aa6eeedf0d1f9e32dd3ffe43791d01a55e4cd3`，`31,243,776 B`）与 `default.zip`（`SHA-256: 4e57b6cd37516c4143fa02bf50513186784e67bec3ccd0ba056ff117c3dbaf89`，`2,638,725 B`）；已同步更新至同级仓库 `Radiance-Extra/inputs.toml` 并通过 `verifyInputs`。
- 实机 `smoke-render_diagnostics`（`RADIANCE_SER_MODE` 未设置，无 Voxy）通过：日志实证 `SER requested=auto enabled=2`、`Default world pipeline: 1114x626, 11/21 full-size output images, imaging=primary-secondary`、`Native diagnostic collector attached`、`AUDIT_SMOKE title-ready` 与正常停机退出（`dumps=0`）。

## 结论

次级光路 `GL_NV` SER 与 `0 B` 整结构保存/恢复方案已安全实装并通过全套离线、重放、Aftermath 稳定性与实机初始化验收。本轮验证基于 NVIDIA 驱动 `621.40` 与无 Voxy 场景完成；面向宽范围玩家分发前仍须补充主流 Game Ready 驱动复测，并在下一阶段 Voxy 交接与减面优化后补全 `SER + Voxy` 实机回归以及第一阶段遗留的 7 个持续到达窗口。详细重放原始汇总见 `build/ser-batch1/verify_summary.json`，先导预研及根因对照可与[终局验收](experiment-final_render_matrix.md)配合查阅。
