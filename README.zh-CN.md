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

适合已安装 **foobar2000 2.0+（64 位 x64）**、希望在不改动现有曲库与插件环境的前提下接入 Nora 的用户。

#### 1. 安装或更新组件

1. 点击下载 [Nora-for-foobar2000-1.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v1.2.0/Nora-for-foobar2000-1.2.0.fb2k-component)。
2. 任选以下一种方式安装
   - 直接双击 `.fb2k-component` 文件，在 foobar2000 弹窗中确认安装并重启
   - 或打开 `File > Preferences > Components`，点击 `Install...`（也可直接将文件拖入组件列表），选择组件包后点击 `Apply` 并重启 foobar2000
3. 后续升级直接覆盖安装新版本即可，外观设置、我喜欢列表与单曲歌词偏移会自动保留。

#### 2. 在界面中启用 Nora

根据你当前使用的界面模块任选一种方式

- **独立窗口（最快捷，不改动现有布局）**
  - 点击顶部菜单 `View > Nora` 即可打开独立窗口，窗口大小与位置会自动记忆。
- **Default UI（foobar2000 默认界面）**
  1. 点击顶部菜单 `View > Layout > Enable layout editing mode` 开启布局编辑模式。
  2. 右键点击主区域，选择 `Replace UI Element...`（或先新建分栏容器）。
  3. 在 `Utility` 分类下选择 `Nora` 并点击 `OK`。
  4. 再次点击 `View > Layout > Enable layout editing mode` 关闭编辑模式以锁定布局。
- **Columns UI（推荐，可实现截图中的无缝整窗效果）**
  1. 确认已安装 64 位 `foo_ui_columns`，并在 `Preferences > Display > User interface module` 中切换为 `Columns UI`。
  2. 打开 `Preferences > Display > Columns UI > Layout`。
  3. 点击 `New` 新建一套干净预设（或清空当前根节点下的旧面板），右键根节点选择 `Insert panel > Panels > Nora`，点击 `Apply` 生效。
  4. 如需隐藏外部原生边框以获得整窗观感，可在 `Preferences > Display > Columns UI > Main window` 中取消勾选 `Show toolbars` 与 `Show status bar`（隐藏后仍可随时按 `Ctrl+P` 或点击 Nora 左下角齿轮按钮打开设置）。

#### 3. 常用设置与操作

- **面板设置** — 点击左下角齿轮图标或打开 `Preferences > Display > Nora`，可实时切换外观（跟随系统 / 浅色 / 深色 / 跟随宿主）、界面语言、启动视图（专辑流 / 专辑墙 / 列表 / 曲目明细 / 专注歌词）、歌词、频谱、波形与 VU 基准电平。
- **导入音乐** — 将音乐文件或文件夹直接拖入主区域，或精准拖放到左侧歌单栏的任意目标播放列表；也可点击顶栏 `+` 按钮添加。
- **自定义列表列** — 在列表模式下右键点击表头栏（或点击顶栏排序按钮菜单中的 `显示列`），即可自由勾选 `专辑`、`格式`、`喜爱`、`时长`、`年份`。
- **歌词来源** — 内置本地 `.lrc`、内嵌标签与在线歌词检索；若同时安装了 `foo_uie_eslyric`，Nora 会自动联动读取其同步歌词。

### 便携整合包

点击下载 [foobar2000-Nora.zip](https://github.com/ShixSun/foobar2000-nora/releases/latest/download/foobar2000-Nora.zip)，解压到任意可写目录并运行 `foobar2000.exe`。预配置无缝 Columns UI 整窗界面、4 源 ESLyric 歌词检索与关闭最小化至托盘（右键托盘图标退出）。

## 环境要求

- Windows 10 / 11 (x64)
- foobar2000 2.0+ (x64)

## 开源许可

本仓库源码采用 [MIT License](LICENSE) 开源。发布包随附第三方依赖声明 `third-party-notices.txt`（涵盖 foobar2000 SDK、PFC、Columns UI SDK 与 libwebp）。

[Changelog](CHANGELOG.md) | [Contributing](CONTRIBUTING.md) | [Security](SECURITY.md)
