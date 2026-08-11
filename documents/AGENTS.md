# 项目规范

## 项目信息

| 项 | 值 |
| --- | --- |
| 产品显示名 | Radiance |
| 模组 ID | `radiance` |
| Java 包 | `com.radiance` |
| 入口类 | `Radiance` |
| 业务 | Vulkan 渲染与路径追踪 |
| 文档主语言 | 简体中文 |
| 首页语言 | 简体中文 |
| 参考 Target | `1.21.1-neoforge` |

## Target

| Target | 加载器版本 | Java |
| --- | --- | --- |
| `1.21.1-neoforge` | 21.1.259 | 21 |

## 补充规则

- **X-01 [判断]** `bootstrap`：SERVICE 窗口、原生加载及 GAME 定位；`bootstrapTest`：边界测试。
- **X-02 [判断]** `probeTest` 测探针；空源码集 `packagedLaunch` 验发行 JAR，禁用开发 MOD_CLASSES。
- **X-03 [判断]** 自动客户端静音，探针仅限项目内。性能实验另授权。资源安全时允许后台负载，记录干扰。见[构建规程](development/procedure-build.md)。
- **X-04 [判断]** 外部实例按[维护规程](development/procedure-build.md#prism-实例维护)操作。`run/`、`dev/`、`logs/` 冻结不写，仅留证据、清单及校验归档。
- **X-05 [判断]** `verifyRelease` 仅核对本地包，不授权发布；原生分发许可未闭合。
- **X-06 [判断]** 构建、自动测试、运行、目视与 GPU 根因分开报告。
- **X-07 [判断]** 保留上游历史，仅维护 `Initial port`，改动折入；作者、提交者、邮箱、两时间戳及时区、消息及上游父提交不变，commitdate=authordate，重签并验证 SSH。Git 操作与公开二进制发布须明确授权。
- **X-08 [判断]** 开发/验证禁用 Computer-Use；用命令行、构建、进程信息和日志；游戏手工操作由使用者完成。
- **X-09 [判断]** 只在 Radiance 开发，原生位于 `components/native_renderer`；旧 MCVR 只读，Git 另需授权。
- **X-10 [判断]** 恢复备份仅留未闭合操作，远端同步确认后回收；X-12 保护唯一证据。不动 `refs/codex/*`、reflog，不强制 GC 或清空回收站。
- **X-11 [判断]** 项目客户端默认轻量 GPU 诊断事件及本地 Aftermath。设备丢失或内存水位守卫触发即保全并停受影响部分，恢复待确认。普通异常先排查再重试。见[GPU 诊断配置](development/debugging-gpu_diagnostics.md)。
- **X-12 [判断]** 两仓合计 20 GiB，含验证目录，排除 `.git/` 和 `components/native_renderer/third_party/`。超过 15 GiB 在安全点清理，预计超过 20 GiB 先清理再启动。X-04 目录最多 2 GiB。
  - 仓外 `D:/Workspaces/Artifacts/Radiance/` 与 `D:/Workspaces/Scratches/Radiance*` 合计 5 GiB，临时文件仅写这两处。
  - 可重建产物回收，保留有效构件、冻结输入、证据和 Native 增量缓存。见[清理规程](development/procedure-build.md#测试环境与清理)。
  - 只留当前和最近验收各一套完整候选及配套符号。已结束验证只留轻量结论、关键指标、少量图片及单份冻结输入集。退役清单记录原路径、体积和 SHA-256。
- **X-13 [判断]** Extra 为同级独立仓库 `../Radiance-Extra/`，不登记组件/子模块、不内嵌或反向依赖；两仓库合计执行 X-12，Git 另需授权。
- **X-14 [判断]** 临时授权仅当轮有效。需要使用者判断时，完成自动检查、准备体验入口并等待反馈。见[人工验收交接](development/procedure-build.md#人工验收交接)。
