<div align="center">

# Nora for foobar2000

原生 foobar2000 界面组件，提供专辑流、专辑墙、列表模式、沉浸歌词与实时音频仪表

[English](README.md) | 简体中文

[![Release](https://img.shields.io/github/v/release/ShixSun/foobar2000-nora?style=flat-square&color=27272a&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/ShixSun/foobar2000-nora/release.yml?branch=main&style=flat-square&label=build&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/actions)
[![Windows](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-27272a?style=flat-square&labelColor=18181b)](#环境要求)
[![License](https://img.shields.io/github/license/ShixSun/foobar2000-nora?style=flat-square&color=27272a&labelColor=18181b)](LICENSE)

[![下载独立组件](https://img.shields.io/badge/%E4%B8%8B%E8%BD%BD-.fb2k--component-fafafa?style=for-the-badge&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/releases/download/v1.2.0/Nora-for-foobar2000-1.2.0.fb2k-component)
[![下载整合包](https://img.shields.io/badge/%E4%B8%8B%E8%BD%BD-foobar2000--Nora%20ZIP-d4d4d8?style=for-the-badge&labelColor=27272a)](https://github.com/ShixSun/foobar2000-nora/releases/latest/download/foobar2000-Nora.zip)

![Nora for foobar2000 专辑流](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-nora@v1.2.0/docs/images/coverflow-main.jpg)

</div>

## 实机截图

![曲目明细、沉浸歌词、专辑墙与列表模式](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-nora@v1.2.0/docs/images/views-showcase.jpg)

<p align="center">
  <a href="docs/images/coverflow-main.jpg">专辑流</a> |
  <a href="docs/images/track-detail-main.jpg">曲目明细</a> |
  <a href="docs/images/album-wall-main.jpg">专辑墙</a> |
  <a href="docs/images/list-mode-main.jpg">列表模式</a> |
  <a href="docs/images/stage-lyrics-main.jpg">沉浸歌词</a>
</p>

## 核心特性

| 类别 | 说明 |
| --- | --- |
| 视图 | 3D 专辑流、专辑墙、列表模式、曲目明细、沉浸歌词 |
| 视觉 | 毛玻璃界面、封面自适应配色、标题栏协同变色、可折叠侧栏 |
| 歌词 | 本地 `.lrc`、内嵌歌词、在线检索（网易云、QQ 音乐、酷狗、LRCLIB）、`foo_uie_eslyric` 联动 |
| 音频 | 波形进度条、对数频谱、双声道 VU 表 |
| 曲库 | 全局搜索、拖拽添加至指定歌单、列表自定义列与排序、繁简标签转换 |
| 外观 | 浅色与深色模式、跟随系统或宿主主题、中英双语 |
| 宿主 | Columns UI、Default UI、独立窗口 |
| 架构 | C++20 原生构建（Direct3D 11 / Direct2D / DirectWrite） |

## 安装

### 便携整合包（开箱即用）

下载 [foobar2000-Nora.zip](https://github.com/ShixSun/foobar2000-nora/releases/latest/download/foobar2000-Nora.zip)，解压后直接运行 `foobar2000.exe`。已预置无边框界面与多源歌词脚本，关闭窗口默认最小化到托盘（右键托盘图标退出）。

### 独立组件包（已有 foobar2000 x64）

1. 下载 [Nora-for-foobar2000-1.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v1.2.0/Nora-for-foobar2000-1.2.0.fb2k-component)（需 64 位 foobar2000 2.0+）。
2. 双击安装，或拖入 `File > Preferences > Components` 后点 `Apply` 重启（升级直接覆盖，配置自动保留）。
3. 按你使用的界面选择以下任意入口打开

| 方式 | 操作路径 |
| --- | --- |
| 独立窗口 | `View > Nora` |
| Default UI | 开启 `View > Layout > Enable layout editing mode`，右键主区域选 `Replace UI Element... > Utility > Nora`，再关闭编辑模式 |
| Columns UI（推荐） | 打开 `Preferences > Display > Columns UI > Layout`，右键根节点选 `Insert panel > Panels > Nora` 并点 `Apply` |

- **无边框整窗（可选）** — 在 `Columns UI > Main window` 取消勾选 `Show toolbars` 与 `Show status bar`（按 `Ctrl+P` 或点左下角齿轮可随时打开设置）。
- **常用自定义** — 点左下角齿轮调整外观、语言、启动视图与仪表；列表模式下右键表头可开关显示列。

## 环境要求

- Windows 10 / 11 (x64)
- foobar2000 2.0+ (x64)

## 开源许可

本仓库源码采用 [MIT License](LICENSE) 开源。发布包随附第三方依赖声明 `third-party-notices.txt`（涵盖 foobar2000 SDK、PFC、Columns UI SDK 与 libwebp）。

[Changelog](CHANGELOG.md) | [Contributing](CONTRIBUTING.md) | [Security](SECURITY.md)
