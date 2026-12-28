<div align="center">

# Nora for foobar2000

GPU-accelerated native UI component for foobar2000 with CoverFlow, Album Wall, synced lyrics, and live audio meters

English | [简体中文](README.zh-CN.md) | [Install](#install) | [Releases](https://github.com/ShixSun/foobar2000-nora/releases)

[![Release](https://img.shields.io/github/v/release/ShixSun/foobar2000-nora?style=flat-square&color=27272a&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/ShixSun/foobar2000-nora/release.yml?branch=main&style=flat-square&label=build&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/actions)
[![Windows](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-27272a?style=flat-square&labelColor=18181b)](#requirements)
[![License](https://img.shields.io/github/license/ShixSun/foobar2000-nora?style=flat-square&color=27272a&labelColor=18181b)](LICENSE)

[![Download Component](https://img.shields.io/badge/Download-.fb2k--component-fafafa?style=for-the-badge&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component)
[![Download Portable ZIP](https://img.shields.io/badge/Download-Portable%20ZIP-d4d4d8?style=for-the-badge&labelColor=27272a)](https://github.com/ShixSun/foobar2000-nora/releases/latest/download/foobar2000-portable-x64.zip)

![Nora for foobar2000 CoverFlow](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-nora@main/docs/images/coverflow-main.jpg)

</div>

## Screenshots

### Album Wall

Native cover aspect ratios, quick play, drag-and-drop reordering with undo and lock protection, and index jump pills.

![Album Wall](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-nora@main/docs/images/album-wall-main.jpg)

### Track Details

Multi-disc grouping, lossless specs and bitrates, drag reordering, cross-playlist drop, and native context menus.

![Track Details](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-nora@main/docs/images/track-detail-main.jpg)

### Stage Lyrics

Synced and bilingual lyrics with online lookup, waveform scrub dock, logarithmic spectrum analyzer, and dual RMS VU meters.

![Stage Lyrics](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-nora@main/docs/images/stage-lyrics-main.jpg)

## Features

| Feature | Highlights |
| --- | --- |
| Views | CoverFlow with vinyl preview, Album Wall with drag reordering, Track Details, and Stage Lyrics |
| Lyrics & Visuals | Local `.lrc`, embedded tags, built-in HTTPS lookup (NetEase, QQ Music, Kugou, LRCLIB), `foo_uie_eslyric`, waveform dock, 20 Hz to 20 kHz spectrum, and dual RMS VU meters |
| Library & Search | Global search (`All`, `Hi-Res`, `Recent`), cross-playlist drag-and-drop, native context menus, and Simplified/Traditional tag conversion |
| Themes & Language | Silver Fog (Light) and Graphite Silver (Dark), cover-adaptive palette, host dark mode sync, and automatic English / Chinese UI |
| UI Hosts | Columns UI panel, Default UI element, and standalone window (`View > Nora`) |
| Native Engine | C++20 with Direct3D 11, DXGI, Direct2D 1.1, DirectWrite, WIC, and static libwebp |

## Install

### Standalone Component

1. Download [Nora-for-foobar2000-0.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component).
2. Open `Preferences > Components > Install...` in foobar2000, load the package, click `Apply`, and restart.
3. Open Nora in any supported host
   - **Standalone window** — `View > Nora`
   - **Default UI** — `View > Layout > Enable layout editing mode`, replace a container with `Nora`
   - **Columns UI** — `Preferences > Display > Columns UI > Layout`, insert `Panels > Nora`
4. Configure theme, language, start view, lyrics, spectrum, waveform, and VU reference in `Preferences > Display > Nora`.

### Portable Bundle

Download [foobar2000-portable-x64.zip](https://github.com/ShixSun/foobar2000-nora/releases/latest/download/foobar2000-portable-x64.zip), extract to any writable folder, and run `foobar2000.exe`. Pre-configured with a seamless Columns UI layout, 4-source ESLyric searchers, and minimize-to-tray on close (right-click the tray icon to exit).

## Requirements

- Windows 10 / 11 (x64)
- foobar2000 2.0+ (x64)

## License

Released under the [MIT License](LICENSE). Distribution packages include `third-party-notices.txt` covering the foobar2000 SDK, PFC, Columns UI SDK, and libwebp.

[Changelog](CHANGELOG.md) | [Contributing](CONTRIBUTING.md) | [Security](SECURITY.md)
