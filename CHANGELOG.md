# Changelog

## 1.3.1

- Added a 128-track playback history back/forward stack so Previous (`|<`) in Random and Shuffle modes returns directly to the exact song previously played instead of stopping playback, and Next (`>|`) steps forward through visited history before picking a new random track
- Fixed hardware keyboard media keys (`Play/Pause`, `Stop`, `Next`, `Previous`) being swallowed when the panel had keyboard focus, while letting system volume keys pass through cleanly
- Fixed clicking Play on the dock when stopped with an empty playing playlist so playback starts immediately from the currently viewed playlist
- Streamlined keyboard handling by removing extra lyric-offset hotkeys (keeping the clean on-screen floating `- / +` offset pill) and updated offset toast feedback to show the cumulative offset

## 1.3.0

- Renamed the project, component, and packages to `foobar2000-shix` (`foo_uie_shix.dll`, `foobar2000-shix-1.3.0.fb2k-component`, `foobar2000-shix.zip`, panel name `Shix`, state folder `shix-native`)
- Expanded List Mode to 13 customizable columns (`Cover`, `Artist`, `Album`, `Genre`, `Composer`, `Track`, `Format`, `Spec`, `Bitrate`, `Size`, `Favorite`, `Duration`, `Year`) with balanced defaults (`Artist`, `Album`, `Format`, `Favorite`, `Duration`) and clickable column header ascending/descending sorting
- Added Romaji lyric support (NetEase `romalrc` parsing, dual-line Kana/Romaji auto-detection, independent toggle in menu and preferences) and a non-intrusive floating lyric timing offset control
- Completed full English UI localization audit across menus, status notices, preferences, and popovers
- Enhanced crystal-clear Liquid Glass translucency, redesigned CoverFlow floating circular glass navigation buttons, and redrew the five top-right header icons on half-pixel centers inside the dual-layer glass capsule and circular discs
- Improved multi-display responsive layout adaptation from 320px narrow windows and 1000x700 / 1280x720 scaled screens up to 2K, 4K, and 3440x1440 ultrawide monitors

## 1.2.0

- Added borderless editorial List Mode for flat playlist browsing with customizable columns (Album, Format, Favorite, Duration, Year via header right-click or sort menu), track-level sorting, multi-select, drag reordering, cross-playlist drag-and-drop, and startup view persistence
- Redesigned top-right header controls with unified 1.5px Swiss-precision icons, individual frosted utility discs, and a recessed monochrome segmented view switcher (CoverFlow, Album Wall, List)
- Fixed CoverFlow playback synchronization so track changes reliably follow playback and preserve multi-selection and focus integrity across views
- Overhauled Light mode (Silver Fog) with a calm alabaster mist backdrop and softened high-legibility typography across lists, album details, favorites, and sidebar
- Replaced dotted background grids in CoverFlow and Album Wall with graduated acoustic resonance arcs and flowing multi-strand silk contours
- Simplified the empty playlist / first-run startup page to a minimalist open-air layout with dual frosted glass import controls

## 1.1.0

- Added OLE external file/folder drag-and-drop hover feedback with direct sidebar playlist targeting across expanded rows and collapsed rail tokens
- Unified Queue, Volume, Signal Path, Search, and Toast popovers with Liquid Ambient Glass backdrop blur, skylight gloss, and Fresnel bevel rims
- Removed the CoverFlow horizontal horizon divider and separated Play/Pause, Tracks, and Shuffle actions into independent Liquid Glass pills
- Refined Stage Lyrics by removing the spectrum baseline and harmonizing resting corner button capsules across Light and Dark modes
- Default startup appearance now follows Windows system Light/Dark color mode automatically across both standalone component and portable bundle
- Streamlined first-run / empty playlist onboarding while keeping default UI chrome intact and setting a balanced 1440x880 initial portable window
- Renamed the all-in-one bundle archive to `foobar2000-Nora.zip` and excluded `汉化说明.txt` from the package

## 1.0.0

- Upgraded visual engine combining Liquid Glass cards and controls with luminous Stage Aura cover-adaptive palettes
- Redesigned Light (Silver Fog) and Dark (Graphite Silver) themes with seamless DWM titlebar canopy sync and instant theme switching
- Refined 3D CoverFlow bilateral symmetry, sculpted studio-lit 180g vinyl peek, and compact segmented Liquid Glass action controls
- Enhanced Album Wall open-air optical radiosity fusion, feathered shelf reflections, and refined micro-dot / hairline backdrops
- Upgraded Playlist Sidebar to a continuous frosted edge drawer with smooth expand/collapse transitions and layered top header glass controls
- Harmonized translucent crystal spectrum analyzer and satin floating playback dock

## 0.2.0

- Initial release for Columns UI, Default UI, and standalone window (`View > Nora`)
- CoverFlow, Album Wall with live drag reordering, Track Details, and Stage Lyrics
- Light (Silver Fog) and Dark (Graphite Silver) themes with adaptive artwork palette and English / Chinese UI
- Built-in online lyrics, `foo_uie_eslyric` integration, waveform dock, spectrum analyzer, and dual VU meters
