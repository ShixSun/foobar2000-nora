<div align="center">

# foobar2000-shix

A native foobar2000 UI component with CoverFlow, Album Wall, List Mode, synced lyrics, and live audio meters

English | [简体中文](README.zh-CN.md)

[![Release](https://img.shields.io/github/v/release/ShixSun/foobar2000-shix?style=flat-square&color=27272a&labelColor=18181b)](https://github.com/ShixSun/foobar2000-shix/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/ShixSun/foobar2000-shix/release.yml?branch=main&style=flat-square&label=build&labelColor=18181b)](https://github.com/ShixSun/foobar2000-shix/actions)
[![Windows](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-27272a?style=flat-square&labelColor=18181b)](#requirements)
[![License](https://img.shields.io/github/license/ShixSun/foobar2000-shix?style=flat-square&color=27272a&labelColor=18181b)](LICENSE)

[![Download Component](https://img.shields.io/badge/Download-.fb2k--component-fafafa?style=for-the-badge&labelColor=18181b)](https://github.com/ShixSun/foobar2000-shix/releases/download/v1.3.0/foobar2000-shix-1.3.0.fb2k-component)
[![Download Bundle ZIP](https://img.shields.io/badge/Download-foobar2000--shix%20ZIP-d4d4d8?style=for-the-badge&labelColor=27272a)](https://github.com/ShixSun/foobar2000-shix/releases/latest/download/foobar2000-shix.zip)

![foobar2000-shix CoverFlow](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-shix@v1.3.0/docs/images/coverflow-main.jpg)

</div>

## Screenshots

![Track Details, Stage Lyrics, Album Wall, and List Mode](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-shix@v1.3.0/docs/images/views-showcase.jpg)

<p align="center">
  <a href="docs/images/coverflow-main.jpg">CoverFlow</a> |
  <a href="docs/images/track-detail-main.jpg">Track Details</a> |
  <a href="docs/images/album-wall-main.jpg">Album Wall</a> |
  <a href="docs/images/list-mode-main.jpg">List Mode</a> |
  <a href="docs/images/stage-lyrics-main.jpg">Stage Lyrics</a>
</p>

## Features

| Area | Highlights |
| --- | --- |
| Views | 3D CoverFlow, Album Wall, List Mode, Track Details, Stage Lyrics |
| Visuals | Frosted glass UI, cover-adaptive palette, titlebar sync, collapsible sidebar |
| Lyrics | Local `.lrc`, embedded tags, bilingual translations & Romaji, timing offset, online lookup (NetEase, QQ Music, Kugou, LRCLIB), `foo_uie_eslyric` |
| Audio | Waveform progress dock, logarithmic spectrum, dual VU meters |
| Library | Global search, drag-and-drop to playlists, 13 customizable List Mode columns with clickable header sorting, CJK tag conversion |
| Themes | Light and Dark modes, system or host sync, English / Chinese |
| Hosts | Columns UI, Default UI, standalone window |
| Engine | Native C++20 (Direct3D 11 / Direct2D / DirectWrite) |

## Install

### Portable Bundle (Ready to Use)

Download [foobar2000-shix.zip](https://github.com/ShixSun/foobar2000-shix/releases/latest/download/foobar2000-shix.zip), extract it, and run `foobar2000.exe`. Pre-configured with a borderless layout and 4-source lyrics; closing minimizes to the system tray (right-click the tray icon to exit).

### Standalone Component (Existing foobar2000 x64)

1. Download [foobar2000-shix-1.3.0.fb2k-component](https://github.com/ShixSun/foobar2000-shix/releases/download/v1.3.0/foobar2000-shix-1.3.0.fb2k-component) (requires 64-bit foobar2000 2.0+).
2. Double-click to install, or drop it into `File > Preferences > Components`, click `Apply`, and restart.
3. Open Shix in your preferred host

| Host | Steps |
| --- | --- |
| Standalone Window | `View > Shix` |
| Default UI | Enable `View > Layout > Enable layout editing mode`, right-click the main area > `Replace UI Element... > Utility > Shix`, then turn off editing mode |
| Columns UI (Recommended) | Open `Preferences > Display > Columns UI > Layout`, right-click the root > `Insert panel > Panels > Shix`, click `Apply` |

- **Borderless window (optional)** — Uncheck `Show toolbars` and `Show status bar` under `Columns UI > Main window` (`Ctrl+P` or the bottom-left gear opens Preferences anytime).
- **Quick customization** — Click the bottom-left gear icon for theme, language, startup view, and meters; right-click the List Mode header to toggle columns.

## Requirements

- Windows 10 / 11 (x64)
- foobar2000 2.0+ (x64)

## License

Released under the [MIT License](LICENSE). Distribution packages include `third-party-notices.txt` covering the foobar2000 SDK, PFC, Columns UI SDK, and libwebp.

[Changelog](CHANGELOG.md) | [Contributing](CONTRIBUTING.md) | [Security](SECURITY.md)
