<div align="center">

# Nora for foobar2000

foobar2000 界面组件，提供专辑流、专辑墙、沉浸歌词与实时音频仪表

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

| 模块 | 说明 |
| --- | --- |
| 核心视图 | 双侧对称 3D 专辑流与黑胶预览、开放式自然融合专辑墙（支持拖拽重排）、无框列表模式（支持曲目排序与多选拖拽）、多碟曲目明细与沉浸歌词舞台 |
| 视觉界面 | 液态磨砂玻璃卡片与分段控件、封面自适应氛围取色、顶栏无痕 DWM 协同变色与连续渐变柔雾侧栏 |
| 同步歌词 | 本地 `.lrc`、内嵌歌词、内置 HTTPS 检索（网易云、QQ 音乐、酷狗、LRCLIB）与 `foo_uie_eslyric` |
| 音频仪表 | 底部波形进度控制台、20 Hz 至 20 kHz 透亮对数频谱与双声道 RMS VU 表 |
| 曲库搜索 | 全局搜索（`全部`、`Hi-Res`、`最近`）、跨歌单拖拽投递、原生右键菜单与繁简标签批量转换 |
| 主题语言 | 浅色（银雾）与深色（墨银）双外观、同步宿主深浅模式与中英双语自动切换 |
| 面板宿主 | Columns UI 面板、Default UI 元素与独立窗口（`View > Nora`） |
| 原生引擎 | C++20 + Direct3D 11、DXGI、Direct2D 1.1、DirectWrite、WIC 与静态 libwebp |

## 安装

### 独立组件包

1. 下载 [Nora-for-foobar2000-1.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v1.2.0/Nora-for-foobar2000-1.2.0.fb2k-component)（需 64 位 foobar2000 2.0+）。
2. 双击安装，或在 `File > Preferences > Components` 拖入组件包后点击 `Apply` 重启（升级直接覆盖安装，配置自动保留）。
3. 任选一种方式打开
   - **独立窗口** — `View > Nora`
   - **Default UI** — `View > Layout > Enable layout editing mode`，右键主区域选 `Replace UI Element... > Utility > Nora`，再关闭编辑模式
   - **Columns UI（推荐整窗）** — `Preferences > Display > Columns UI > Layout`，清空或新建布局后右键根节点选 `Insert panel > Panels > Nora` 并 `Apply`；如需无边框整窗，在 `Columns UI > Main window` 取消勾选 `Show toolbars` 与 `Show status bar`（按 `Ctrl+P` 或点左下角齿轮可随时打开设置）
4. 点击左下角齿轮图标或进入 `Preferences > Display > Nora` 调整外观、语言、启动视图、歌词与仪表；列表模式下右键表头可自定义显示列。

### 便携整合包

点击下载 [foobar2000-Nora.zip](https://github.com/ShixSun/foobar2000-nora/releases/latest/download/foobar2000-Nora.zip)，解压到任意可写目录并运行 `foobar2000.exe`。预配置无缝 Columns UI 整窗界面、4 源 ESLyric 歌词检索与关闭最小化至托盘（右键托盘图标退出）。

## 环境要求

- Windows 10 / 11 (x64)
- foobar2000 2.0+ (x64)

## 开源许可

本仓库源码采用 [MIT License](LICENSE) 开源。发布包随附第三方依赖声明 `third-party-notices.txt`（涵盖 foobar2000 SDK、PFC、Columns UI SDK 与 libwebp）。

[Changelog](CHANGELOG.md) | [Contributing](CONTRIBUTING.md) | [Security](SECURITY.md)
