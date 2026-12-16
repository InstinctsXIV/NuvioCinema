# Nuvio Cinema

An independent, Windows-first desktop media player built around **native dual subtitles** and **smooth, low-overhead playback performance** — powered by Kotlin Multiplatform, Compose Multiplatform, native `libmpv`, and a WebView2 playback HUD.

[Releases](https://github.com/InstinctsXIV/NuvioCinema/releases) · [Features & Shortcuts](./CINEMA-FEATURES.md) · [Dual Subtitles](./DUAL_SUBTITLES.md) · [Tracking Setup](./TRACKING-SETUP.md) · [Fork Notes](./FORK.md) · [Maintenance Guide](./LONGEVITY-MAINTENANCE.md)

## Core Strengths

### Native Dual Subtitles
- Simultaneous Primary and Secondary subtitle rendering powered directly by `libmpv` (`sid` + `secondary-sid`).
- Mix any embedded text track, fetched add-on subtitle, or local SRT/VTT/ASS file on the Secondary track without interrupting Primary playback.
- Independent ±60 s timing offset (100 ms steps), Top / Center / Above Primary positioning presets, and persistent font, color, outline, shadow, and background styling with safe plain-text rendering ([DUAL_SUBTITLES.md](./DUAL_SUBTITLES.md)).

### Windows Desktop Performance
- **Hardware-Accelerated Decode & RAM-Aware Buffering:** D3D11VA hardware decoding with a `libmpv` packet cache sized dynamically from total and available system RAM (up to 576 MiB combined, scaled down safely on lower-RAM or busy systems).
- **Responsive, Lock-Free UI & Startup:** Asynchronous MPV command queue and isolated STA Windows SMTC thread keep the AWT EDT and WebView2 UI thread unblocked across playback start, seeking, and track switches.
- **Lean Rendering & Scraping:** Posters decode at display size instead of oversized 1536 px bitmaps, QuickJS add-ons run on 4 isolated thread-confined worker lanes, and visual effects pause automatically during playback.

## Additional Features

- **Video & Audio Panel (`Alt+V`):** Picture adjustments, three HDR-safe GLSL shaders (`Anime Enhance`, `CAS Sharpen`, `Cinema Clarity`), Audio Normalization / Night Mode, audio delay controls, and screenshot capture.
- **Smart Skip Intro:** Intro, outro, and recap detection powered by IntroDB, TheIntroDB v2 (supporting both IMDb and TMDB catalogs), and MKV chapters, plus `F8` Playback Diagnostics.
- **Desktop Cinema UI & Themes:** Editorial spotlight hero, frosted desktop navigation, live-themed Windows 11 DWM titlebar and window border, and a selectable **Christmas** (Cozy & Festive) theme under **Settings → Appearance** with toggleable snowfall and fairy-light nav accents.
- **Library, Search & Stream Picker:** Persisted per-profile stream filters (`Quality`, `Audio`, `HDR`, `Codec`, `Cached only`, `Sort`), **Try next stream** error fallback, Search media-type filter chips, inline Saved Library search, and a persisted **Hide watched** toggle.
- **Offline-Resilient Tracking Sync:** Local retry queue for Trakt and Simkl final playback updates ([TRACKING-SETUP.md](./TRACKING-SETUP.md)), plus hardware/headset media key control via Windows SMTC.

## Installation (Windows x64)

1. Download the latest `NuvioCinema-Windows-x64-*.msi` installer and `SHA256SUMS.txt` from [GitHub Releases](https://github.com/InstinctsXIV/NuvioCinema/releases).
2. Close any running instance of Nuvio Cinema before running the MSI to upgrade in place cleanly.

Nuvio Cinema installs under its own application identity and stores local data in `%APPDATA%\NuvioCinema` and `%LOCALAPPDATA%\NuvioCinema`.

## Build & Verify from Source (Windows x64)

Prerequisites: Temurin JDK 17, Visual Studio 2022 C++ Build Tools + Windows SDK, WebView2 SDK, Node.js (for player UI tests), and Git LFS.

```powershell
git clone https://github.com/InstinctsXIV/NuvioCinema.git
cd NuvioCinema
git lfs pull
```

Run checks, desktop tests, and build the Windows distributable or MSI:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\test-windows-native.ps1
node scripts/test-dual-subtitles.cjs
node scripts/player-ui-tests/test.cjs
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\build-windows-local.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\build-windows-local.ps1 -Tasks ':composeApp:packageMsi'
```

See [LONGEVITY-MAINTENANCE.md](./LONGEVITY-MAINTENANCE.md) and [FORK.md](./FORK.md) for toolchain pins and packaging details.

## Credits & Upstream Attribution

**Nuvio Cinema** is an independent Windows desktop fork (not an official Nuvio release) built on top of:

- **Official Nuvio Desktop** ([NuvioMedia/NuvioDesktop](https://github.com/NuvioMedia/NuvioDesktop)) — original open-source codebase, core player architecture, and multiplatform foundation.
- **Nuvio Arc** by **ysosrs** ([ysosrs123/NuvioTV-Fork](https://github.com/ysosrs123/NuvioTV-Fork)) — design, visual theming, and feature/UX inspiration.

All upstream copyright, attributions, and GPL-3.0 licensing terms are retained.

## License

[GNU General Public License v3.0](./LICENSE)
