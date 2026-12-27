# Nora for foobar2000

[English](README.md) | 简体中文

Nora for foobar2000（面板简称 `Nora`）是一款面向 foobar2000 2.x (x64) 的原生 C++20 播放器界面组件，采用 Direct3D 11、DXGI、Direct2D 1.1 与 DirectWrite 原生渲染，同时支持 Columns UI 面板与 Default UI 元素。

播放列表、专辑流、专辑墙、曲目明细、歌词展示、底部波形控制台、实时对数频谱与双声道 VU 表均由原生代码直接绘制，音频分析与播放队列直接对接 foobar2000 SDK。

![专辑流自适应取色](docs/images/coverflow-pulse.jpg)

## 快速下载

| 下载项 | 点击直达下载 | 说明 |
| --- | --- | --- |
| 独立组件包 | [Nora-for-foobar2000-0.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component) | 安装到现有 foobar2000 2.x (x64) |
| 便携整合包 | [foobar2000-portable-x64.zip](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/foobar2000-portable-x64.zip) | 预配置 x64 便携版，解压即用 |
| 全部发布文件 | [Release v0.2.0](https://github.com/ShixSun/foobar2000-nora/releases/tag/v0.2.0) | 含离线预览程序、校验清单与第三方许可声明 |

## 实机截图

| 专辑流（收起侧栏） | 专辑流（展开歌单） |
| --- | --- |
| ![专辑流收起侧栏](docs/images/coverflow-river.jpg) | ![专辑流展开歌单](docs/images/coverflow-classic.jpg) |
| 专辑墙（自适应氛围光晕） | 浅色沉浸歌词 |
| ![专辑墙氛围光晕](docs/images/album-wall-synthwave.jpg) | ![浅色沉浸歌词](docs/images/stage-lyrics-light.jpg) |

## 核心特性

- **无边框氛围画布与自适应取色** 内置浅色（银雾）与深色（墨银）两套外观，支持中英双语界面并同步 foobar2000 与 Columns UI 深浅主题；根据当前播放专辑封面提取主色与氛围光晕，全窗有机融合。
- **专辑流与专辑墙双视图** 专辑流支持 3D 透视切换、滚轮/拖拽切碟与黑胶唱盘预览；专辑墙支持原比例封面排布、快捷播放与**长按拖动实时重排**（真实重排播放列表曲目，支持撤销与锁定保护）。
- **全局搜索与快捷筛选** 支持 `Ctrl+F` 或侧栏搜索图标快速检索曲库、歌单与专辑，内置 `全部`、`Hi-Res` 与 `最近` 筛选标签；空歌单界面提供“添加文件夹”与“添加文件”双入口。
- **平滑过渡与大曲库体验** 专辑流、专辑墙、曲目明细、沉浸歌词及各悬浮弹层均配备平滑交叉淡入与微动过渡；大专辑墙拖动或滚动时自动浮现首字母/年份定位胶囊。
- **曲目明细与原生菜单集成** 支持多碟分组、音频规格与码率展示、Ctrl/Shift 多选、拖拽调序与跨歌单投递、繁简标签批量转换，以及 foobar2000 原生右键命令（属性、转换、播放增益、文件操作等）。
- **沉浸歌词与多源歌词检索** 支持侧栏歌词与全屏专注歌词、双语译文与逐字着色、滚轮临时浏览与定位恢复；内置 WinHTTP 歌词检索（网易云、QQ 音乐、酷狗、LRCLIB）并深度对接 `foo_uie_eslyric`。
- **悬浮透明控制台与音频可视化** 常驻动态波形进度条、悬停时间预览、播放队列与音量弹层、20 Hz 至 20 kHz 对数频谱柱与双声道 RMS 电平表。

## 环境要求

- Windows 10 或 Windows 11 (x64)
- foobar2000 2.0 及以上版本 (x64)
- 组件采用 `/MD` 动态链接，直接使用 foobar2000 2.x x64 自带的 VC++ 运行库（如精简版系统缺失，请安装最新版 Microsoft Visual C++ 2015–2022 Redistributable x64）

## 安装与使用

### 方式一 安装独立组件包

1. 点击下载 [Nora-for-foobar2000-0.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component)。
2. 在 foobar2000 中打开 `Preferences > Components`，选择 `Install...` 并载入组件包，确认重启。
3. 可通过菜单 `View > Nora` 打开独立窗口，或在 Columns UI / Default UI 布局编辑器中添加 `Nora` 面板。
4. 外观模式、启动视图、歌词显示与字号、双语译文、频谱、波形进度、动态效果和 VU 参考电平均可在 `Preferences > Display > Nora` 中调整并实时生效。

### 方式二 使用便携整合包

点击下载 [foobar2000-portable-x64.zip](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/foobar2000-portable-x64.zip)，解压到任意可写目录后直接双击 `foobar2000.exe` 即可使用，默认采用无缝 Columns UI 整窗界面、4 源 ESLyric 歌词检索以及点击关闭最小化至系统托盘。

## 常用交互

- **播放列表与搜索** 单击切换浏览，双击从首曲播放，拖动列表项调整顺序，右键空白或列表项支持新建（`Ctrl+N`）、重命名（`F2`）、刷新封面（`F5`）与排序；点击侧栏搜索图标或按 `Ctrl+F` / `Ctrl+K` 打开快速搜索并可按 `全部`、`Hi-Res`、`最近` 筛选，`Ctrl+L` 定位至正在播放的歌单，左下角设置按钮可打开偏好设置。
- **外观与窗口** 按 `T` 快速切换浅色与深色外观，按 `Ctrl+M` 切换迷你模式，按 `F11` 或 `Alt+Enter` 切换全屏。
- **专辑浏览** 右上角切换专辑流与专辑墙；专辑墙支持直接长按拖动封面卡片手动调整专辑顺序；浏览页直接键入字符可按标题或歌手快速跳转；点击封面进入曲目明细，`Backspace`、`Alt+Left`、`Esc` 或鼠标侧键返回。
- **曲目明细** 单击选中，双击或 `Enter` 播放，支持 `Ctrl` 单选、`Shift` 连选、`Ctrl+A` 全选、`Delete` 移除、`Ctrl+Z` 撤销、`Ctrl+Y` 重做、`Alt+Enter` 查看属性、`Ctrl+C` 复制选区；拖动曲目可调整顺序或投递到左侧歌单。
- **队列与底栏** 右键曲目可选择“下一首播放”或“加入队尾”（快捷键 `Shift+Enter`）；底栏波形支持点击与拖动定位，点击左侧旋转封面可在当前视图定位正在播放的专辑，右下角定位按钮可跨歌单跳转至当前播放曲目。
- **右键原生菜单** 曲目与专辑右键菜单首层直接显示 foobar2000 常用原生命令，按住 `Shift` 再右键或按 `Ctrl+Shift+F10` 可打开完整原生菜单。

## 在线歌词与 ESLyric

当当前曲目缺少本地同名 LRC、内嵌歌词或 profile 缓存歌词时，组件会自动获取在线歌词。

- **内置在线歌词** 通过 WinHTTP 发起 HTTPS 请求，依次匹配 `music.163.com`、`y.qq.com`、`lyrics.kugou.com` 与 `lrclib.net` 的时间轴歌词（网易云与 QQ 音乐源自动合并原词与译文，自动过滤无关现场、伴奏或 DJ 衍生版本）。
- **ESLyric 集成** 安装 x64 版 `foo_uie_eslyric` 并重启播放器后，可在歌词区右键（或无歌词时点击“搜索歌词”按钮）调出 ESLyric 搜索窗口选择歌词，Nora 自动同步更新；无需额外添加 ESLyric 面板、注册 COM 或手动开启脚本控制。独立组件包不包含 ESLyric。
- **离线使用** 无网络环境或未安装 ESLyric 时，本地 LRC、内嵌歌词与手动导入功能均正常工作。

## 项目结构

| 目录 | 说明 |
| --- | --- |
| `component/` | foobar2000 组件入口、Columns UI / Default UI 面板与原生偏好设置页 |
| `core/` | 视图状态、专辑聚合、布局计算、歌词解析、搜索与排序模型 |
| `host/` | foobar2000 SDK 适配、状态持久化、在线歌词检索、ESLyric 桥接与离线预览宿主 |
| `render/` | D3D11 / DXGI / Direct2D 1.1 / DirectWrite 渲染管线、场景与仪表绘制 |
| `views/` | Win32 窗口生命周期、DPI 缩放、键鼠拖拽交互与子控件托管 |
| `tests/` | 核心单测、视图交互测试与隔离 foobar2000 宿主验收组件 |
| `tools/` | 依赖准备、MSVC 构建、快照验收、性能基准、本地便携打包与 ESLyric 歌词源脚本 |
| `docs/` | 文档实机截图 |

## 从源码构建

在 Windows x64 环境下准备 Python 3.12+，运行以下命令（若已在 x64 Native Tools 命令行中，可省略 `--toolchain`，否则脚本会自动拉取并校验项目内隔离 MSVC 工具链与 SDK 依赖）。

```powershell
python -m pip install -r tools/requirements.txt
python -B -X utf8 tools/prepare-deps.py --toolchain
python -B -X utf8 tools/build.py
python -B -X utf8 tools/check-native.py
```

构建完成后，组件包位于 `dist/Nora-for-foobar2000-0.2.0.fb2k-component`，离线交互预览程序位于 `dist/nora_native_preview.exe`。运行期状态与缓存保存在播放器 profile 目录内的 `nora-native`。

### 隔离宿主验收

可传入本机便携版 foobar2000 路径，验收脚本会将播放器复制到工程内 `.runtime` 副本中执行全量宿主交互与路径迁移测试，不会改动源目录。

```powershell
python -B -X utf8 tools/check-native.py --player "path/to/foobar2000.exe"
```

追加 `--eslyric "path/to/foo_uie_eslyric.dll"` 可同步验证 ESLyric 连接、搜索选择与多面板生命周期。

### 打包本地便携整合包

本源码仓库 Git 中不包含 foobar2000 本体或闭源第三方组件。如需基于本机便携版 foobar2000 生成干净的点击即用便携包，可执行本地打包脚本。

```powershell
python -B -X utf8 tools/package-portable.py --player "path/to/foobar2000.exe"
```

脚本只读取源目录，不修改本机配置，自动装配最新构建的 `Nora-for-foobar2000-0.2.0.fb2k-component`、无缝 Columns UI 布局（浅色默认、零顶栏与状态栏、关闭最小化至托盘）、4 源 ESLyric 配置及常见解码/输出组件，同时剔除多余面板与个人数据，输出到 `dist/foobar2000-portable-x64.zip`。支持 `--include-component`、`--minimal`、`--no-eslyric`、`--no-columns-ui` 按需裁剪。公开分发包含 foobar2000 本体的整包前，请自行确认符合 foobar2000 及所含第三方组件的许可协议。

## 开源许可

本仓库源码采用 [MIT License](LICENSE) 开源。构建与发布包随附第三方依赖声明 `third-party-notices.txt`（涵盖 foobar2000 SDK、PFC、Columns UI SDK 与 libwebp）。
