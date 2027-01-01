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

1. Download [Nora-for-foobar2000-1.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v1.2.0/Nora-for-foobar2000-1.2.0.fb2k-component) (requires foobar2000 2.0+ x64).
2. Double-click to install, or drop it into `File > Preferences > Components`, click `Apply`, and restart (upgrades keep existing settings).
3. Open Nora in any host
   - **Standalone window** — `View > Nora`
   - **Default UI** — `View > Layout > Enable layout editing mode`, right-click the main area and select `Replace UI Element... > Utility > Nora`, then turn off editing mode
   - **Columns UI (recommended)** — `Preferences > Display > Columns UI > Layout`, clear or create a preset, right-click the root and select `Insert panel > Panels > Nora`, then click `Apply`; for a borderless window, uncheck `Show toolbars` and `Show status bar` under `Columns UI > Main window` (`Ctrl+P` or the bottom-left gear opens Preferences anytime)
4. Click the bottom-left gear icon or open `Preferences > Display > Nora` for theme, language, start view, lyrics, and meters; right-click the List Mode header to toggle columns.

### Portable Bundle

Download [foobar2000-Nora.zip](https://github.com/ShixSun/foobar2000-nora/releases/latest/download/foobar2000-Nora.zip), extract to any writable folder, and run `foobar2000.exe`. Pre-configured with a seamless Columns UI layout, 4-source ESLyric searchers, and minimize-to-tray on close (right-click the tray icon to exit).

## Requirements

- Windows 10 / 11 (x64)
- foobar2000 2.0+ (x64)

## License

Released under the [MIT License](LICENSE). Distribution packages include `third-party-notices.txt` covering the foobar2000 SDK, PFC, Columns UI SDK, and libwebp.

[Changelog](CHANGELOG.md) | [Contributing](CONTRIBUTING.md) | [Security](SECURITY.md)
