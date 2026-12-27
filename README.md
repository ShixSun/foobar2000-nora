# Nora for foobar2000

English | [简体中文](README.zh-CN.md)

Nora for foobar2000 (panel name `Nora`) is a native C++20 UI component for foobar2000 2.x (x64), rendered with Direct3D 11, DXGI, Direct2D 1.1, and DirectWrite. It supports both Columns UI panels and Default UI elements.

Playlists, CoverFlow, Album Wall, track details, synced lyrics, waveform playback dock, logarithmic spectrum analyzer, and dual-channel VU meters are all rendered natively and wired directly into the foobar2000 SDK.

![CoverFlow Adaptive Palette](docs/images/coverflow-pulse.jpg)

## Download

| Package | Direct Download | Notes |
| --- | --- | --- |
| Standalone Component | [Nora-for-foobar2000-0.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component) | Install into existing foobar2000 2.x (x64) |
| Portable Bundle | [foobar2000-portable-x64.zip](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/foobar2000-portable-x64.zip) | Pre-configured x64 portable package, extract and run |
| All Release Files | [Release v0.2.0](https://github.com/ShixSun/foobar2000-nora/releases/tag/v0.2.0) | Includes preview executable, checksums, and third-party notices |

## Screenshots

| CoverFlow (Compact Sidebar) | CoverFlow (Expanded Library) |
| --- | --- |
| ![CoverFlow Compact Sidebar](docs/images/coverflow-river.jpg) | ![CoverFlow Expanded Library](docs/images/coverflow-classic.jpg) |
| Album Wall (Adaptive Glow) | Stage Lyrics (Light Theme) |
| ![Album Wall Adaptive Glow](docs/images/album-wall-synthwave.jpg) | ![Stage Lyrics Light Theme](docs/images/stage-lyrics-light.jpg) |

## Highlights

- **Borderless Ambient Canvas & Adaptive Palette** Ships with Light (Silver Fog) and Dark (Graphite Silver) themes, English/Chinese UI, and automatic synchronization with foobar2000 and Columns UI dark mode, tinted smoothly by the playing album cover.
- **CoverFlow & Album Wall** CoverFlow features 3D perspective browsing, wheel/drag flipping, and vinyl preview; Album Wall preserves native aspect ratios and supports quick play plus **press-and-drag live reordering** of playlist albums with undo and lock protection.
- **Global Search & Quick Filters** Press `Ctrl+F` or click the sidebar search icon to search playlists, albums, and tracks with `All`, `Hi-Res`, and `Recent` filter tabs. Empty playlists expose direct `Add Folder` and `Add Files` actions.
- **Fluid Transitions & Large Libraries** Cross-fade and motion transitions across CoverFlow, Album Wall, track details, stage lyrics, and overlays, plus automatic letter/year jump pills when scrolling large album walls.
- **Track Details & Native Menu Integration** Multi-disc grouping, audio spec badges, Ctrl/Shift multi-selection, drag reordering and cross-playlist drop, batch Simplified/Traditional Chinese tag conversion, and first-level native foobar2000 context commands.
- **Stage Lyrics & Multi-Source Online Lookup** Sidebar and full-stage lyrics with bilingual translations, syllable highlighting, temporary wheel scrolling, built-in WinHTTP lookup (NetEase, QQ Music, Kugou, LRCLIB), and seamless `foo_uie_eslyric` integration.
- **Floating Console & Audio Visualization** Persistent waveform scrub bar with hover time preview, queue and volume popovers, 20 Hz to 20 kHz logarithmic spectrum bars, and dual-channel RMS VU meters.

## Requirements

- Windows 10 or Windows 11 (x64)
- foobar2000 2.0 or newer (x64)
- Dynamically linked with `/MD`, reusing the VC++ runtime bundled with foobar2000 2.x x64 (install the latest Microsoft Visual C++ 2015–2022 Redistributable x64 if missing on stripped Windows builds)

## Installation

### Option 1 Standalone Component

1. Download [Nora-for-foobar2000-0.2.0.fb2k-component](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/Nora-for-foobar2000-0.2.0.fb2k-component).
2. In foobar2000, open `Preferences > Components`, click `Install...`, load the package, and restart.
3. Open a standalone window from `View > Nora`, or add the `Nora` panel inside the Columns UI / Default UI layout editor.
4. Configure appearance, language, start view, lyric visibility and font sizes, translations, spectrum, waveform, reduced motion, and VU reference level under `Preferences > Display > Nora`.

### Option 2 Portable Bundle

Download [foobar2000-portable-x64.zip](https://github.com/ShixSun/foobar2000-nora/releases/download/v0.2.0/foobar2000-portable-x64.zip), extract it to any writable directory, and launch `foobar2000.exe` for a pre-configured seamless Columns UI layout with 4-source ESLyric searchers and minimize-to-tray on close.

## Key Interactions

- **Playlists & Search** Click to browse, double-click to play from track 1, drag items to reorder, right-click for New (`Ctrl+N`), Rename (`F2`), Refresh Artwork (`F5`), and sort; press `Ctrl+F` or `Ctrl+K` for quick search, `Ctrl+L` to jump to the playing playlist, and click the bottom-left gear icon to open Preferences.
- **Theme & Window** Press `T` to toggle Light/Dark appearance, `Ctrl+M` for mini mode, and `F11` or `Alt+Enter` for fullscreen.
- **Album Browsing** Switch between CoverFlow and Album Wall in the top-right; press and drag Album Wall cards to reorder albums; type directly to jump by title or artist; click a cover to open tracks and press `Backspace`, `Alt+Left`, `Esc`, or Mouse Back to return.
- **Track Details** Click to select, double-click or press `Enter` to play, `Ctrl`/`Shift` multi-select, `Ctrl+A` select all, `Delete` remove, `Ctrl+Z` undo, `Ctrl+Y` redo, `Alt+Enter` properties, `Ctrl+C` copy selection, and drag to reorder or drop onto sidebar playlists.
- **Queue & Dock** Right-click tracks for Play Next or Add to Queue (`Shift+Enter`); click or drag the waveform to seek; click the bottom-left spinning cover to locate the playing album, or the bottom-right locate button to jump across playlists.
- **Native Context Menu** Common foobar2000 native commands appear directly at top level; hold `Shift` while right-clicking or press `Ctrl+Shift+F10` for the full native menu.

## Online Lyrics & ESLyric

When local `.lrc` files, embedded lyrics, and profile cache have no match, Nora fetches synced lyrics automatically.

- **Built-in Lookup** Queries `music.163.com`, `y.qq.com`, `lyrics.kugou.com`, and `lrclib.net` over HTTPS via WinHTTP, merging original and translated lines when available while filtering out mismatched live/instrumental/DJ variants.
- **ESLyric Integration** With x64 `foo_uie_eslyric` installed, right-click the lyric area (or click Search Lyrics when empty) to open ESLyric's search dialog and sync your selection back to Nora automatically. ESLyric is not bundled in the standalone component package.
- **Offline Mode** Local `.lrc`, embedded tags, and manual lyric import work without network access or ESLyric.

## Repository Layout

| Directory | Purpose |
| --- | --- |
| `component/` | foobar2000 component registration, Columns UI / Default UI hosts, native Preferences page |
| `core/` | Application state, album grouping, layout geometry, lyric parsing, search, and sorting |
| `host/` | foobar2000 SDK adapter, persistence, online lyrics, ESLyric bridge, offline preview host |
| `render/` | D3D11 / DXGI / Direct2D 1.1 / DirectWrite rendering pipeline, scenes, and meters |
| `views/` | Win32 window lifecycle, per-monitor DPI scaling, pointer/keyboard/drag handling |
| `tests/` | Core unit tests, offscreen view interaction tests, isolated foobar2000 host harness |
| `tools/` | Dependency setup, MSVC build system, snapshot verification, benchmarks, portable packager, ESLyric searchers |
| `docs/` | Documentation screenshots |

## Build From Source

On Windows x64 with Python 3.12+, run the commands below. Omit `--toolchain` if already running inside a Visual Studio x64 Native Tools prompt; otherwise the script fetches a verified project-local MSVC toolchain alongside the pinned SDKs.

```powershell
python -m pip install -r tools/requirements.txt
python -B -X utf8 tools/prepare-deps.py --toolchain
python -B -X utf8 tools/build.py
python -B -X utf8 tools/check-native.py
```

Outputs are written to `dist/Nora-for-foobar2000-0.2.0.fb2k-component` and `dist/nora_native_preview.exe`. Runtime state and caches live inside `<profile>/nora-native`.

### Isolated Host Verification

Pass a local portable `foobar2000.exe` path to test full component lifecycle, UI interactions, and portable relocation inside a disposable `.runtime` copy without modifying your source installation.

```powershell
python -B -X utf8 tools/check-native.py --player "path/to/foobar2000.exe"
```

Append `--eslyric "path/to/foo_uie_eslyric.dll"` to verify ESLyric discovery, search selection, and multi-panel lifecycle.

### Local Portable Packaging

This source repository does not store foobar2000 binaries or closed-source third-party components in Git. To build a clean click-and-play portable archive locally from your own x64 portable foobar2000 directory, run the packager below.

```powershell
python -B -X utf8 tools/package-portable.py --player "path/to/foobar2000.exe"
```

Output is written to `dist/foobar2000-portable-x64.zip`. Supports `--include-component`, `--minimal`, `--no-eslyric`, and `--no-columns-ui`. Verify the redistribution licenses of foobar2000 and any bundled third-party components before sharing portable archives publicly.

## License

Source code in this repository is licensed under the [MIT License](LICENSE). Built packages include `third-party-notices.txt` covering the foobar2000 SDK, PFC, Columns UI SDK, and libwebp.
