<div align="center">

# Nora for foobar2000

A foobar2000 UI component featuring CoverFlow, Album Wall, synced lyrics, and live audio meters

English | [简体中文](README.zh-CN.md)

[![Release](https://img.shields.io/github/v/release/ShixSun/foobar2000-nora?style=flat-square&color=27272a&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/ShixSun/foobar2000-nora/release.yml?branch=main&style=flat-square&label=build&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/actions)
[![Windows](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-27272a?style=flat-square&labelColor=18181b)](#requirements)
[![License](https://img.shields.io/github/license/ShixSun/foobar2000-nora?style=flat-square&color=27272a&labelColor=18181b)](LICENSE)

[![Download Component](https://img.shields.io/badge/Download-.fb2k--component-fafafa?style=for-the-badge&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/releases/download/v1.2.0/Nora-for-foobar2000-1.2.0.fb2k-component)
[![Download Bundle ZIP](https://img.shields.io/badge/Download-foobar2000--Nora%20ZIP-d4d4d8?style=for-the-badge&labelColor=27272a)](https://github.com/ShixSun/foobar2000-nora/releases/latest/download/foobar2000-Nora.zip)

![Nora for foobar2000 CoverFlow](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-nora@v1.2.0/docs/images/coverflow-main.jpg)

</div>

## Screenshots

![Track Details, Stage Lyrics, Album Wall, and List Mode](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-nora@v1.2.0/docs/images/views-showcase.jpg)

<p align="center">
  <a href="docs/images/coverflow-main.jpg">CoverFlow</a> |
  <a href="docs/images/track-detail-main.jpg">Track Details</a> |
  <a href="docs/images/album-wall-main.jpg">Album Wall</a> |
  <a href="docs/images/list-mode-main.jpg">List Mode</a> |
  <a href="docs/images/stage-lyrics-main.jpg">Stage Lyrics</a>
</p>

## Features

| Feature | Highlights |
| --- | --- |
| Views | Symmetric 3D CoverFlow with studio vinyl peek, open-air Album Wall with drag reordering, editorial List Mode with track sorting, Track Details, and Stage Lyrics |
| Visuals | Liquid Glass cards and controls, Stage Aura cover-adaptive palettes, seamless DWM titlebar sync, and continuous frosted sidebar |
| Lyrics | Local `.lrc`, embedded tags, built-in HTTPS lookup (NetEase, QQ Music, Kugou, LRCLIB), and `foo_uie_eslyric` |
| Audio | Waveform scrub dock, 20 Hz to 20 kHz translucent crystal spectrum, and dual RMS VU meters |
| Library | Global search (`All`, `Hi-Res`, `Recent`), cross-playlist drag-and-drop, native context menus, and CJK tag conversion |
| Themes | Silver Fog (Light) and Graphite Silver (Dark), host dark mode sync, and English / Chinese UI |
| Hosts | Columns UI panel, Default UI element, and standalone window (`View > Nora`) |
| Engine | Native C++20 with Direct3D 11, DXGI, Direct2D 1.1, DirectWrite, WIC, and static libwebp |

## Install

### Standalone Component

For users who already have **foobar2000 2.0+ (x64)** installed and want to add Nora without replacing their setup.

#### 1. Install or Upgrade

1. Download [Nora-for-foobar2000-1.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v1.2.0/Nora-for-foobar2000-1.2.0.fb2k-component).
2. Install using either method
   - Double-click the `.fb2k-component` file directly and confirm in foobar2000
   - Or open `File > Preferences > Components`, click `Install...` (or drag the file into the list), select the package, click `Apply`, and restart foobar2000
3. To upgrade later, repeat the same step — existing settings, favorites, and lyric offsets are preserved automatically.

#### 2. Open Nora in Your UI Host

Choose any of the three supported modes

- **Standalone Window (quickest, keeps your current layout intact)**
  - Click `View > Nora` in the top menu bar. Window size and position are saved automatically.
- **Default UI (built-in foobar2000 UI)**
  1. Click `View > Layout > Enable layout editing mode`.
  2. Right-click the main area and choose `Replace UI Element...` (or add a split container first).
  3. Select `Nora` under `Utility` and click `OK`.
  4. Uncheck `View > Layout > Enable layout editing mode` to lock the layout.
- **Columns UI (recommended for the seamless full-window look)**
  1. Ensure `foo_ui_columns` (x64) is installed and selected in `Preferences > Display > User interface module`.
  2. Open `Preferences > Display > Columns UI > Layout`.
  3. Click `New` to create a clean layout preset (or clear the current root), right-click the root item, choose `Insert panel > Panels > Nora`, and click `Apply`.
  4. Optional zero-chrome setup — in `Preferences > Display > Columns UI > Main window`, uncheck `Show toolbars` and `Show status bar`. You can still open Preferences anytime via `Ctrl+P` or the gear button in Nora's bottom-left corner.

#### 3. Preferences and Everyday Controls

- **Settings** — Click the bottom-left gear icon or open `Preferences > Display > Nora` to configure appearance (`System`, `Light`, `Dark`, `Follow Host`), language, startup view (`CoverFlow`, `Album Wall`, `List`, `Album`, `Stage Lyrics`), lyrics, spectrum, waveform, and VU reference level.
- **Import Music** — Drag and drop audio files or folders onto the main view or directly onto any playlist in the left sidebar, or use the top-right `+` button.
- **Customize List Columns** — In List Mode, right-click the column header bar (or open the top-right sort menu > `Visible Columns`) to toggle `Album`, `Format`, `Favorite`, `Duration`, and `Year`.
- **Lyrics** — Works out of the box with local `.lrc`, embedded tags, and built-in online search; if `foo_uie_eslyric` is installed, Nora syncs with it automatically.

### Portable Bundle

Download [foobar2000-Nora.zip](https://github.com/ShixSun/foobar2000-nora/releases/latest/download/foobar2000-Nora.zip), extract to any writable folder, and run `foobar2000.exe`. Pre-configured with a seamless Columns UI layout, 4-source ESLyric searchers, and minimize-to-tray on close (right-click the tray icon to exit).

## Requirements

- Windows 10 / 11 (x64)
- foobar2000 2.0+ (x64)

## License

Released under the [MIT License](LICENSE). Distribution packages include `third-party-notices.txt` covering the foobar2000 SDK, PFC, Columns UI SDK, and libwebp.

[Changelog](CHANGELOG.md) | [Contributing](CONTRIBUTING.md) | [Security](SECURITY.md)
