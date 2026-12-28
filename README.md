<div align="center">

# Nora for foobar2000

Native Direct2D / D3D11 UI component for foobar2000

English | [简体中文](README.zh-CN.md)

[![Release](https://img.shields.io/github/v/release/ShixSun/foobar2000-nora?style=flat-square&color=27272a&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/ShixSun/foobar2000-nora/release.yml?branch=main&style=flat-square&label=build&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/actions)
[![Windows](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-27272a?style=flat-square&labelColor=18181b)](#requirements)
[![License](https://img.shields.io/github/license/ShixSun/foobar2000-nora?style=flat-square&color=27272a&labelColor=18181b)](LICENSE)

[![Download Component](https://img.shields.io/badge/Download-.fb2k--component-fafafa?style=for-the-badge&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component)
[![Download Portable ZIP](https://img.shields.io/badge/Download-Portable%20ZIP-d4d4d8?style=for-the-badge&labelColor=27272a)](https://github.com/ShixSun/foobar2000-nora/releases/latest/download/foobar2000-portable-x64.zip)

<br>

![Nora for foobar2000 CoverFlow](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-nora@main/docs/images/coverflow-main.jpg)

</div>

## Visual Showcase

### Album Wall

Native cover aspect ratios, quick play, press-and-drag live album reordering with undo and lock protection, and instant jump pills for large libraries.

![Album Wall](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-nora@main/docs/images/album-wall-main.jpg)

### Track Details

Multi-disc grouping, lossless audio specs and bitrates, drag reordering, cross-playlist drop, batch Simplified/Traditional Chinese tag conversion, and first-level native foobar2000 context menus.

![Track Details](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-nora@main/docs/images/track-detail-main.jpg)

### Stage Lyrics & Audio Meters

Synced and bilingual lyrics with built-in online lookup and `foo_uie_eslyric` integration, paired with a waveform scrub dock, 20 Hz to 20 kHz logarithmic spectrum, and dual-channel RMS VU meters.

![Stage Lyrics](https://cdn.jsdelivr.net/gh/ShixSun/foobar2000-nora@main/docs/images/stage-lyrics-main.jpg)

## Capabilities

| Area | Details |
| --- | --- |
| Rendering | Native C++20 with Direct3D 11, DXGI, Direct2D 1.1, DirectWrite, WIC, and static libwebp |
| UI Hosts | Columns UI panel, Default UI element, and standalone window (`View > Nora`) |
| Appearance | Light (Silver Fog) and Dark (Graphite Silver) themes, cover-adaptive palette, host dark mode sync |
| Language | English and Chinese UI (follows Windows automatically, switchable in `Preferences > Display > Nora`) |
| Search & Filters | Global search with `All`, `Hi-Res`, and `Recent` filter tabs |
| Lyrics | Local `.lrc`, embedded lyrics, built-in HTTPS lookup (NetEase, QQ Music, Kugou, LRCLIB), and `foo_uie_eslyric` |

## Install

### Standalone Component

1. Download [Nora-for-foobar2000-0.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component).
2. In foobar2000, open `Preferences > Components > Install...`, load the file, click `Apply`, and restart.
3. Open Nora in any of these ways
   - **Standalone window** `View > Nora`
   - **Default UI** `View > Layout > Enable layout editing mode`, then replace a container with `Nora`
   - **Columns UI** `Preferences > Display > Columns UI > Layout`, then insert `Panels > Nora`
4. Customize appearance, language, start view, lyric sizes, spectrum, waveform, and VU reference level under `Preferences > Display > Nora`.

### Portable Bundle

Download [foobar2000-portable-x64.zip](https://github.com/ShixSun/foobar2000-nora/releases/latest/download/foobar2000-portable-x64.zip), extract to any writable folder, and run `foobar2000.exe` for a pre-configured seamless Columns UI layout with 4-source ESLyric searchers and minimize-to-tray on close (right-click tray icon to exit).

See all releases on the [Releases](https://github.com/ShixSun/foobar2000-nora/releases) page.

## Requirements

- Windows 10 or Windows 11 (x64)
- foobar2000 2.0 or newer (x64)

## License

Licensed under the [MIT License](LICENSE). Release packages include `third-party-notices.txt` covering the foobar2000 SDK, PFC, Columns UI SDK, and libwebp.
