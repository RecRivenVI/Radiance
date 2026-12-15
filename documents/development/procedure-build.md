# 构建与本地验证

## 适用范围

构建 1.21.1 NeoForge Radiance。本仓库同时包含原生渲染组件，外部 MCVR 不再是构建依赖。

## 步骤

1. 安装 Java 25（Gradle），Java 21（Target）、CMake、Visual Studio C++、完整 Vulkan SDK 与 Python，通用环境要求见[开发环境](../../gradle/conventions/specification/development/setup-environment.md)，项目工具版本见[构建工具依赖](../reference/dependency-build_tools.md)。
   `clangFormatCheck` 在任务执行时先从 PATH 查找 clang-format；Windows 上找不到时，调用 `${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe -latest -products * -find VC\Tools\Llvm\x64\bin\clang-format.exe`，使用最新 Visual Studio 安装中的工具。两处都找不到时任务失败；安装 Visual Studio 的“C++ Clang 工具”组件或把 clang-format 加入 PATH 后重试。工具路径不在配置阶段固定，支持该任务的配置缓存复用。
   Windows 下 CMake 调用暂时映射仓库到 `R:`，规避第三方着色器工具的路径长度限制，每次调用结束即解除映射。若盘符已占用，传入 `-Pnative.cmakeDrive=<未使用的大写盘符>`；产物仍在组件 `build/` 内。
2. 初始化固定子模块。

   ```powershell
   git submodule update --init --recursive
   python -m pip install -r components/render_diagnostics/benchmark/requirements.txt
   ```

3. 按 `inputs.toml` 下载固定兼容发行包，在 ignored `local.toml` 的 `[inputs]` 指定本机文件；窗口尺寸也写入 `local.toml`，不擅自接受 EULA。
4. 执行格式、测试和发行包结构校验。

   ```powershell
   .\gradlew.bat spotlessApply
   .\gradlew.bat check
   .\gradlew.bat verifyRelease
   .\gradlew.bat :native_renderer:gpuTest
   ```

5. 启动日常客户端或打包客户端；只用仓库内实例，画面由使用者验收。

   ```powershell
   .\gradlew.bat :version:1.21.1-neoforge:runClient
   .\gradlew.bat :version:1.21.1-neoforge:runPackagedClient
   ```

## 验收

`mcvr.shaders` 用当前 Vulkan SDK 的 `glslc -O` 编译内置算法包的 20 个热路径变体，并用 `spirv-val` 校验。体积检查固定使用[版本目录](../../gradle/libs.versions.toml)中 `spirv-reference-sdk` 对应的编译器。任一变体超过 [SPIR-V 基线](../../components/native_renderer/tests/hot_path_spirv_baseline.json) 3% 即失败。

本机编译器与基线一致时只编译一次。工具版本不符时，将环境变量 `SPIRV_REFERENCE_GLSLC` 指向参考 SDK 的 `Bin/glslc.exe`，再执行检查。两套编译器使用同一份源码、宏和参数，两份输出都须通过校验。升级参考编译器时先用同一份已验收的包核对差异并确认实际性能，再同步更新编译器标识和基线。

发行 JAR 位于 `versions/1.21.1-neoforge/build/libs/`；GAME JAR 位于 Target 的 `build/intermediates/`。目标是 `check`、`verifyRelease` 与显式 GPU 测试成功，标题界面日志包含 Radiance 且无崩溃报告。

启动画面有两项按需 GPU 测试。普通构建缺少运行库环境变量时会跳过。先完成本地原生构建，确认 `<runtime>` 里有本次的 `core.dll`、XeSS 库与 `shaders` 目录。每项使用独立的 JVM，以下命令在仓库根目录分别执行。

```powershell
$env:RADIANCE_PARITY_RUNTIME = (Resolve-Path '<runtime>').Path
.\gradlew.bat :version:1.21.1-neoforge:bootstrapTest --rerun --tests '*LoadingSceneGpuParityTest'
$env:RADIANCE_HANDOFF_RUNTIME = $env:RADIANCE_PARITY_RUNTIME
.\gradlew.bat :version:1.21.1-neoforge:bootstrapTest --rerun --tests '*LoadingHandoffGpuTest'
```

第一项逐像素比较官方 OpenGL 参考画布与 Vulkan 画布。第二项覆盖窗口尺寸变化、线程所有权与首个游戏帧的交接。结果默认写入 Target 的 `build/test-artifacts/bootstrap/`，可分别用 `RADIANCE_PARITY_OUTPUT` 和 `RADIANCE_HANDOFF_OUTPUT` 指定空目录。画布测试不覆盖实际菜单的淡出观感。

联调同级配套仓时先执行以下任务。它只发布到本机 Maven 仓库。

```powershell
.\gradlew.bat :version:1.21.1-neoforge:publishToMavenLocal
```

核对 `radiance-api`、`Radiance-game` 的 `host` 分类、`Radiance-probe` 及其 `access` 配置同源后，再在配套仓运行 `check verifyRelease`。开发构件不作为游戏模组安装。

冻结验收包时，在所有会触发 Native 构建的检查结束后重新打包，并核对 JAR 内 DLL 的 CodeView GUID／age 与保留 PDB 一致，再同时固定 JAR、符号和源码身份。后续检查可能再次链接 Native；不能用更新后的 PDB 解释旧 JAR。重包若只改变链接调试信息或着色器 ZIP 容器信息，也应保留差异核验与实际包运行回执，启动缓存与性能数据按各自产物身份记录。

二进制云噪声资源由 `.gitattributes` 的 `*.raw binary` 登记，合规检查跳过其文本编码检查。具体执行证据见[当前状态](../project/status-current.md)。Windows CI 安装固定版本的 Python、渲染诊断工具依赖与完整 Vulkan SDK 后执行 `checkRepository`。SDK 位于托管运行器的临时目录；CI 只上传合规报告，不上传原生运行库或发行包。本地验证与实际 GitHub Actions 结果分别记录。

## 日常运行与自动化边界

参考 Target 为 `1.21.1-neoforge`。`runClient` 加载 Radiance 与下表的手工辅助模组；`runClientCreate`、`runClientSable`、`runClientAeronautics` 分别加载登记的兼容组合，来源以 `instances.toml` 与本机覆盖为准。实例采用以下默认配置；已有历史测量不按新分辨率重写。

| 用途 | 分辨率 | 主音量 | 音乐 | 玩家名 | 辅助模组 |
| --- | --- | --- | --- | --- | --- |
| 自动验证、自动化打包客户端及基准工具默认值 | 1920×1080 | 0% | 关闭 | 验证角色配置 | 不加载手工辅助模组 |
| 日常手工实例、`runManualBase` 与 `runManualFull` | 2560×1440 | 50% | 关闭 | `RecRivenVI` | CustomSkinLoader、Zume |

窗口与名称读取 `instances.toml` 或 `validation.toml`，本机覆盖写在 `local.toml`；音量由 Target 的准备任务写入。准备任务采用窗口模式并清除旧 `overrideWidth` / `overrideHeight`，使窗口尺寸按启动参数生效，避免旧 `options.txt` 覆盖标准尺寸。手工辅助模组从 Modrinth 查找当前 Target 的适配发行版，缺少适配版本时跳过，不用其他加载器版本替代。本轮仅下载并核验输入，不据此声称已在游戏中验证皮肤、缩放或渲染兼容；Prism 不由这些准备任务修改。

```powershell
.\gradlew.bat :version:1.21.1-neoforge:runClientAeronautics
```

日常运行供手工操作。自动采样使用项目内验证实例与 `radiance_probe`，遵守[项目规范](../AGENTS.md)的资源与故障保护要求。smoke 验证会自动停止客户端。`runPackagedClient` 使用 Target 的 `build/run/`，发行验证使用完整发行 JAR。

### Prism 实例维护

Prism 实例由使用者手工启动，Agent 的自动运行使用项目内实例。使用者已授权持续投放的开发实例，每次交付经过验证的新构件前先检查游戏进程。实例已退出时直接更新模组，旧 JAR 移入回收站，核对目标 JAR 的 SHA-256。游戏仍在运行或无法确认时保留现状，说明尚未投放。投放不改存档和设置，不代为启动或关闭游戏。日常操作无需实例锁、Agent 运行记录或回滚目录。

早期 Prism Agent 指南和投放回执归档在 `D:/Workspaces/Archives/PrismLauncherAgentSystem_20261202/`，供历史查询。

## 测试环境与清理

启动前核对物理内存、系统提交余量及目标 GPU 可用显存。日常桌面、其他项目构建和其他程序的 CPU／GPU 活动可以并存。保留本任务实例互斥和运行中资源保护，避免覆盖拥有中的测试存档或结果。

对正式性能窗口记录同期主机负载、显存、可察觉的进程竞争、构件和路线设置。功能结果按实际观察记录。性能窗口如果受明显干扰，保留原始数据并标明不足以判断收益，继续不依赖这组计时的工作。全卡采样无法独立归属各进程时，保留这一限制。

启动大构建或测试前，按项目规范 X-12 检查两仓合计与本次预留。超过软线时做到当前工作的安全点，然后校验证据并清理。预计超过硬线时先清理再启动。验证目录在合计内统计，仓外单列。启动器报告占用与预计预留。临时放宽只用于该次获准任务。

用回收站退役可重建的产物，保留有效构件及对应符号、冻结输入、必要验证与故障证据和 Native 增量缓存。角色重合时共用一套完整构件。退役清单记录原路径、体积和 SHA-256。涉及唯一证据或清理后仍超限时报告。历次证据见[保留与退役记录](../research/audit-storage_cleanup.md)。

## 人工验收交接

普通实现和小修完成自动检查后继续。遇到可见画面变化、真实操作手感或会改变后续方向的取舍时，先完成能自动确认的部分。准备可启动的已授权验收构件和实例，标记产品与探针的验证差异。交接给使用者时给出实际包身份、启动入口、复现起点、观察重点和已知限制。通知后停在当前验收点，收到反馈再推进。

通用命令与参数来源查询见[日常工作流程](../../gradle/conventions/specification/development/workflow-daily.md)。Git 操作须遵守[项目规范](../AGENTS.md)；Check 执行 `checkRepository`，Specification 独立核对模板文件，云端只上传合规报告。本地仍执行完整 `check` 与受影响的 `verifyRelease`。
