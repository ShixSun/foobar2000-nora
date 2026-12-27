<div align="center">

# Nora for foobar2000

面向 foobar2000 2.x (x64) 的原生 C++20 Direct2D / D3D11 播放器界面组件

[English](README.md) | 简体中文

[![Release](https://img.shields.io/github/v/release/ShixSun/foobar2000-nora?style=flat-square&color=27272a&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/ShixSun/foobar2000-nora/release.yml?branch=main&style=flat-square&label=build&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/actions)
[![foobar2000](https://img.shields.io/badge/foobar2000-2.x%20x64-27272a?style=flat-square&labelColor=18181b)](https://www.foobar2000.org/)
[![Windows](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-27272a?style=flat-square&labelColor=18181b)](#环境要求)
[![License](https://img.shields.io/github/license/ShixSun/foobar2000-nora?style=flat-square&color=27272a&labelColor=18181b)](LICENSE)

[![下载独立组件](https://img.shields.io/badge/%E4%B8%8B%E8%BD%BD-.fb2k--component-fafafa?style=for-the-badge&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component)
[![下载便携整合包](https://img.shields.io/badge/%E4%B8%8B%E8%BD%BD-%E4%BE%BF%E6%90%BA%E6%95%B4%E5%90%88%E5%8C%85%20ZIP-d4d4d8?style=for-the-badge&labelColor=27272a)](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/foobar2000-portable-x64.zip)

<br>

<img src="docs/images/coverflow-main.jpg" alt="Nora for foobar2000 专辑流" width="100%">

</div>

## 实机展示

### 专辑墙

保留封面原比例排布，支持快捷播放、**长按拖动实时重排专辑**（带撤销与锁定保护），大曲库滚动自动浮现首字母/年份定位胶囊。

<img src="docs/images/album-wall-main.jpg" alt="专辑墙" width="100%">

### 曲目明细

多碟分组、无损规格与码率展示、`Ctrl`/`Shift` 多选、拖拽调序与跨歌单投递、繁简标签批量转换，首层直出 foobar2000 常用原生右键命令。

<img src="docs/images/track-detail-main.jpg" alt="曲目明细" width="100%">

### 沉浸歌词与音频仪表

侧栏与全屏沉浸歌词，支持双语译文、滚轮临时浏览、内置多源在线检索与 `foo_uie_eslyric` 联动，搭配底部常驻波形控制台、20 Hz 至 20 kHz 对数频谱与双声道 RMS VU 表。

<img src="docs/images/stage-lyrics-main.jpg" alt="沉浸歌词" width="100%">

## 核心规格

| 模块 | 说明 |
| --- | --- |
| 原生渲染 | C++20 + Direct3D 11、DXGI、Direct2D 1.1、DirectWrite、WIC 与静态 libwebp |
| 面板宿主 | 同时支持 Columns UI 面板、Default UI 元素与独立窗口（`View > Nora`） |
| 主题与取色 | 浅色（银雾）与深色（墨银）双外观，封面自适应氛围取色，同步宿主深浅模式 |
| 界面语言 | 中英双语（默认跟随 Windows，可在 `Preferences > Display > Nora` 切换） |
| 搜索与筛选 | 全局快速搜索（`Ctrl+F` / `Ctrl+K`），内置 `全部`、`Hi-Res` 与 `最近` 筛选标签 |
| 歌词来源 | 本地 `.lrc`、内嵌歌词、内置 HTTPS 检索（网易云、QQ 音乐、酷狗、LRCLIB）与 `foo_uie_eslyric` |

## 下载与安装

| 发布包 | 点击直达下载 | 适用场景 |
| --- | --- | --- |
| 独立组件包 | [Nora-for-foobar2000-0.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component) | 已有 foobar2000 2.x (x64) |
| 便携整合包 | [foobar2000-portable-x64.zip](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/foobar2000-portable-x64.zip) | 解压即用 |
| 全部发布文件 | [Release v0.2.0](https://github.com/ShixSun/foobar2000-nora/releases/tag/v0.2.0) | 离线预览程序、SHA-256 校验清单、第三方声明 |

### 安装独立组件包

1. 点击下载 [Nora-for-foobar2000-0.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component)。
2. 在 foobar2000 中打开 `Preferences > Components > Install...`，载入组件包并点击 `Apply` 重启。
3. 通过 `View > Nora` 打开独立窗口，或在 Default UI（`View > Layout > Enable layout editing mode`）/ Columns UI（`Preferences > Display > Columns UI > Layout`）中添加 `Nora` 面板。
4. 外观、语言、启动视图、歌词字号、频谱、波形与 VU 参考电平均可在 `Preferences > Display > Nora` 中实时调整。

### 使用便携整合包

点击下载 [foobar2000-portable-x64.zip](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/foobar2000-portable-x64.zip)，解压到任意可写目录并双击 `foobar2000.exe` 即可使用。默认预配置无缝 Columns UI 整窗界面、4 源 ESLyric 歌词检索与关闭最小化至托盘（右键托盘图标退出），按 `T` 即可切换深浅外观。

## 常用快捷键

| 快捷键 | 功能 |
| --- | --- |
| `T` | 切换浅色 / 深色外观 |
| `Ctrl+F` / `Ctrl+K` | 打开全局搜索（`全部` / `Hi-Res` / `最近`） |
| `Ctrl+L` | 定位到当前正在播放的歌单 |
| `Ctrl+M` | 切换迷你模式 |
| `F11` / `Alt+Enter` | 切换全屏（曲目聚焦时 `Alt+Enter` 查看属性） |
| `Ctrl+N` / `F2` / `F5` | 新建歌单 / 重命名歌单 / 刷新封面 |
| `Shift+Enter` | 将选中曲目加入队尾 |
| `Ctrl+Z` / `Ctrl+Y` | 撤销 / 重做歌单编辑 |
| `Backspace` / `Alt+Left` / `Esc` | 返回上一视图 |
| `Shift + 右键` / `Ctrl+Shift+F10` | 打开完整原生 foobar2000 右键菜单 |

## 环境要求

- Windows 10 或 Windows 11 (x64)
- foobar2000 2.0 及以上版本 (x64)
- 直接复用 foobar2000 2.x x64 自带 VC++ 运行库（精简版系统如缺失，请安装最新版 Microsoft Visual C++ 2015–2022 Redistributable x64）

## 开源许可

本仓库源码采用 [MIT License](LICENSE) 开源。发布包随附第三方依赖声明 `third-party-notices.txt`（涵盖 foobar2000 SDK、PFC、Columns UI SDK 与 libwebp）。
