<div align="center">

# Nora for foobar2000

Native C++20 Direct2D / D3D11 UI component for foobar2000 2.x (x64)

English | [简体中文](README.zh-CN.md)

[![Release](https://img.shields.io/github/v/release/ShixSun/foobar2000-nora?style=flat-square&color=27272a&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/ShixSun/foobar2000-nora/release.yml?branch=main&style=flat-square&label=build&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/actions)
[![foobar2000](https://img.shields.io/badge/foobar2000-2.x%20x64-27272a?style=flat-square&labelColor=18181b)](https://www.foobar2000.org/)
[![Windows](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-27272a?style=flat-square&labelColor=18181b)](#requirements)
[![License](https://img.shields.io/github/license/ShixSun/foobar2000-nora?style=flat-square&color=27272a&labelColor=18181b)](LICENSE)

[![Download Component](https://img.shields.io/badge/Download-.fb2k--component-fafafa?style=for-the-badge&labelColor=18181b)](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component)
[![Download Portable ZIP](https://img.shields.io/badge/Download-Portable%20ZIP-d4d4d8?style=for-the-badge&labelColor=27272a)](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/foobar2000-portable-x64.zip)

<br>

<img src="docs/images/coverflow-main.jpg" alt="Nora for foobar2000 CoverFlow" width="100%">

</div>

## Visual Showcase

### Album Wall

Native cover aspect ratios, quick play, press-and-drag live album reordering with undo and lock protection, plus instant jump pills for large libraries.

<img src="docs/images/album-wall-main.jpg" alt="Album Wall" width="100%">

### Track Details

Multi-disc grouping, lossless audio specs and bitrates, `Ctrl`/`Shift` multi-select, drag reordering and cross-playlist drop, batch Simplified/Traditional Chinese tag conversion, and first-level native foobar2000 context menus.

<img src="docs/images/track-detail-main.jpg" alt="Track Details" width="100%">

### Stage Lyrics & Audio Meters

Synced and bilingual lyrics with wheel browsing, built-in HTTPS lookup and `foo_uie_eslyric` integration, paired with a persistent waveform dock, 20 Hz to 20 kHz logarithmic spectrum, and dual-channel RMS VU meters.

<img src="docs/images/stage-lyrics-main.jpg" alt="Stage Lyrics" width="100%">

## Capabilities

| Area | Details |
| --- | --- |
| Rendering | Native C++20 with Direct3D 11, DXGI, Direct2D 1.1, DirectWrite, WIC, and static libwebp |
| UI Hosts | Columns UI panel, Default UI element, and standalone window (`View > Nora`) |
| Appearance | Light (Silver Fog) and Dark (Graphite Silver) themes, cover-adaptive ambient palette, foobar2000 / Columns UI dark mode sync |
| Language | English and Chinese UI (follows Windows automatically, switchable in `Preferences > Display > Nora`) |
| Search & Filters | Global search (`Ctrl+F` / `Ctrl+K`) with `All`, `Hi-Res`, and `Recent` filter tabs |
| Online Lyrics | Local `.lrc`, embedded lyrics, built-in HTTPS lookup (`music.163.com`, `y.qq.com`, `lyrics.kugou.com`, `lrclib.net`), and `foo_uie_eslyric` search dialog sync |

## Download & Install

| Package | Direct Download | Target |
| --- | --- | --- |
| Standalone Component | [Nora-for-foobar2000-0.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component) | Existing foobar2000 2.x (x64) |
| Portable Bundle | [foobar2000-portable-x64.zip](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/foobar2000-portable-x64.zip) | Extract and run |
| All Release Files | [Release v0.2.0](https://github.com/ShixSun/foobar2000-nora/releases/tag/v0.2.0) | Preview executable, SHA-256 manifest, third-party notices |

### Standalone Component

1. Download [Nora-for-foobar2000-0.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component).
2. In foobar2000, open `Preferences > Components > Install...`, pick the file, click `Apply`, and restart.
3. Open Nora via `View > Nora` (standalone window), `View > Layout > Enable layout editing mode` (Default UI), or `Preferences > Display > Columns UI > Layout` (Columns UI).
4. Adjust appearance, language, start view, lyric sizes, spectrum, waveform, and VU reference level under `Preferences > Display > Nora`.

### Portable Bundle

Download [foobar2000-portable-x64.zip](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/foobar2000-portable-x64.zip), extract to any writable folder, and launch `foobar2000.exe` for a pre-configured zero-chrome Columns UI layout with 4-source ESLyric searchers and minimize-to-tray on close (right-click tray icon to exit). Press `T` anytime to toggle Light and Dark themes.

## Shortcuts

| Shortcut | Action |
| --- | --- |
| `T` | Toggle Light / Dark appearance |
| `Ctrl+F` / `Ctrl+K` | Global search (`All`, `Hi-Res`, `Recent`) |
| `Ctrl+L` | Jump to currently playing playlist |
| `Ctrl+M` | Toggle mini mode |
| `F11` / `Alt+Enter` | Toggle fullscreen (or track properties when track focused) |
| `Ctrl+N` / `F2` / `F5` | New playlist / Rename playlist / Refresh artwork |
| `Shift+Enter` | Add selected track to queue |
| `Ctrl+Z` / `Ctrl+Y` | Undo / Redo playlist edits |
| `Backspace` / `Alt+Left` / `Esc` | Return to previous view |
| `Shift + Right-Click` / `Ctrl+Shift+F10` | Open full native foobar2000 context menu |

## Requirements

- Windows 10 or Windows 11 (x64)
- foobar2000 2.0 or newer (x64)
- Reuses the VC++ runtime bundled with foobar2000 2.x x64 (install Microsoft Visual C++ 2015–2022 Redistributable x64 if missing on stripped systems)

## License

Licensed under the [MIT License](LICENSE). Release packages include `third-party-notices.txt` covering the foobar2000 SDK, PFC, Columns UI SDK, and libwebp.
