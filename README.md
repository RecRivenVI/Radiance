# Radiance

[English](README-en_US.md) | 简体中文

Radiance 将 Minecraft 世界渲染交给基于 Vulkan 的 C++ 硬件路径追踪后端，在 Java 宿主层与原生组件之间构建统一的物理渲染与跨模组兼容平台。

## Target

| Target | Loader | Java |
| --- | --- | --- |
| `1.21.1-neoforge` | NeoForge 21.1.259 | 21 |

## 快速开始

安装完整发行 JAR（`GAME` / `radiance-api` Maven 构件仅供开发者集成）。可合法分发的 PBR 资源包与开放超分/降噪后端随产品就绪；闭源 NVIDIA 运行库的公开二进制再分发授权仍受[第三方原生运行库审查](documents/research/audit-third_party_runtime.md)门禁约束，当前打包用于本地开发与验证。

## 权威文档入口

- [权威文档总览与导航](documents/design/overview-documentation.md)
- [渲染架构宪法](documents/design/principle-rendering_constitution.md)与[终极架构定案](documents/design/adr-16-final_architecture.md)
- [原生组件架构](documents/design/architecture-native_renderer.md)与[三层 Java 平台架构](documents/design/architecture-java_platform.md)
- [项目路线图](documents/project/roadmap-radiance.md)与[当前项目状态](documents/project/status-current.md)
- [安装与已知限制](documents/usage/guide-installation.md)与[构建与本地验证](documents/development/procedure-build.md)
- [许可](LICENSE)

本项目不隶属于 Mojang、Microsoft 或 NVIDIA。
