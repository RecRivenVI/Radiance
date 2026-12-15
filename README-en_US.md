# Radiance

English | [简体中文](README.md)

Radiance moves Minecraft world rendering to a hardware-accelerated Vulkan C++ path tracing backend, connecting a thin Java host platform and peer rendering adapters through a unified public API.

## Target

| Target | Loader | Java |
| --- | --- | --- |
| `1.21.1-neoforge` | NeoForge 21.1.259 | 21 |

## Quick start

Install the complete distribution JAR (`GAME` / `radiance-api` Maven artifacts are for developer integration only). PBR resource packs and open/permissible denoiser/upscaler paths work out of the box; public binary redistribution for proprietary NVIDIA runtime DLLs remains gated by [third-party runtime review](documents/research/audit-third_party_runtime.md), and current packages target local validation and development.

## Authoritative Documentation

- [Documentation Overview & Hub](documents/design/overview-documentation.md)
- [Rendering Architecture Constitution](documents/design/principle-rendering_constitution.md) & [Final Architecture Decision](documents/design/adr-16-final_architecture.md)
- [Native Renderer Architecture](documents/design/architecture-native_renderer.md) & [Three-Layer Java Platform](documents/design/architecture-java_platform.md)
- [Project Roadmap](documents/project/roadmap-radiance.md) & [Current Project Status](documents/project/status-current.md)
- [Installation and Limitations](documents/usage/guide-installation.md) & [Build and Local Verification](documents/development/procedure-build.md)
- [License](LICENSE)

This community project is not affiliated with Mojang, Microsoft or NVIDIA.
