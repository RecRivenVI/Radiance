# GPU 独立探索待办

SER扩展与ReSTIR DI/GI均为独立跨阶段探索任务，不属于Phase1/2/3。2026-12-07用户决定本轮终局任务不新增SER管线、不引入ReSTIR原型；SER暂停至驱动或相关运行环境更新后另行评估，ReSTIR待独立授权。

## 当前保留边界

`RADIANCE_SER_MODE=auto` 仅保留已验证的 `secondary_path` 与 `coverage_background` NV SER，RTX 4080 SUPER 设备实报 `enabled=2`。`primary_hit`、`coverage_surface`、`sharc_update` 与 `optical_guides` 不扩展 SER。保留单操作数 `reorderThreadNV(hit)` 和完整 MainRay 跨重排保存恢复。

## 暂停项与证据

- `sharc_update`：Step 3B.1 仅离线包试验。驱动 621.40 于 2026-12-06 15:26:32 首个城市 B 窗设备丢失，随后触发提交内存守卫；没有进入正式 C++/GLSL。现场与限制见[实验记录](../research/experiment-step3_gpu_hotpaths.md#新安全停止)，原始停止收据和匹配符号保留。
- `optical_guides`：`components/native_renderer/src/core/world_pipeline/optical_guides_stage.cpp` 保留已有驱动规避注释。纯命中着色器瘦身可以独立评估，但不接入 SER。
- 其他光线追踪阶段：没有新启用项，不因本次恢复许可自动扩大范围。

## 重开条件

1. 登记升级后的 NVIDIA 驱动或运行环境及重新评估授权。
2. 每条管线独立冒烟、画质与 A1/B/A2 对照；不复用历史收益作为新环境验收。
3. 使用[当前内存守卫策略](../development/debugging-gpu_diagnostics.md#错误收尾)与automaticRetry=false；新设备丢失或守卫事件按X-11保全并停测。

## ReSTIR DI 与 GI

当前没有进入本轮产品路径或原型。后续先独立确定候选复用的世界空间、可见性、材质与动态失效合同，再分别验证直接光和间接光的无偏性/可见差异、历史稳定性、显存与整帧收益。不能将SHaRC、sparse或本轮深层世界空间近似称作ReSTIR，也不能以此待办授权屏幕空间替代传输。
