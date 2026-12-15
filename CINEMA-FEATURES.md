# Cinema 6: desktop controls and playback sync

## Playback sync status and offline retries

Open **Settings → Services → Tracking**. The Playback sync card shows each provider's connection, pending final playback updates and last acknowledged final update for the current account. You can retry now or explicitly confirm discarding this profile's pending updates. Reconnect the original provider account to resume updates held for it.

Windows saves Trakt/Simkl final playback updates before their first delivery attempt. Failed uploads survive app restart. The worker checks every 15 seconds and retries transient failures with backoff from 15 seconds to 15 minutes. Authentication and other permanent HTTP failures require attention/manual retry. A provider's existing HTTP client may also retry individual requests. There is a 200-entry limit, surfaced in the card when full.

Entries are bound to profile index, provider, public app client ID and provider account identity. They are never replayed into another account. Movie/show identity and exact season/episode distinguish entries. Newer final progress replaces older pending progress for that same item; a new start/pause supersedes its stale queued stop. Acknowledging an older in-flight request cannot remove a newer pending update. Storage failure prevents an unpersisted final update from being sent; unreadable queue data is preserved and reported.

This queue covers **final playback uploads**, including normal end/close updates. It does not queue watchlist edits, manual library/history mutations, transient start/pause presence, seek stop/start pairs, or Nuvio cloud synchronization. Existing provider refresh and library behavior remain separate. Retries are at-least-once: a response lost after server acceptance can cause a repeat attempt. They do not offer an exactly-once or historical timestamp guarantee from the provider.

The queue contains media metadata, progress and public account/app identifiers in local Cinema storage. It contains no access/refresh tokens or playback headers. Poster URLs are excluded; catalogue identifiers are retained for correct episode mapping. Do not share the actual local queue or account files as a diagnostic report.

## Stream filters, Search & Library

The desktop manual stream picker offers **Quality**, **Audio**, **HDR**, **Codec**, **Cached only**, and **Sort** (`Default`, `Quality`, `Size (largest)`, `Size (smallest)`, `Cached first`), plus a matching count and **Reset filters**. Resolution groups include `2160p / 4K`, `1440p`, `1080p`, `720p`, `SD` and `Unknown` when reported. Filters persist per profile on desktop and run on loaded results without making extra network requests; they do not change automatic-play preferences. When playback fails, the error overlay also offers **Try next stream** to fall back to the next playable source.

Quality uses parsed resolution first, then advertised file/release metadata. Audio uses explicit parsed language tags first, otherwise recognizable release tags in filenames (including `Bahasa Melayu` / `may` and ISO-3 codes after release anchors). Subtitle languages and free-form descriptions are not interpreted as audio languages. Untagged streams remain selectable through `Unknown` or `Any`.

Search results include **All / Movies / Series** filter chips with item counts, and Saved Library supports inline **Filter saved titles**, a persisted **Hide watched** toggle, and explicit refresh for remote tracking sources.

## Keyboard controls

| Shortcut | Action |
|---|---|
| Ctrl+1 / Ctrl+2 / Ctrl+3 / Ctrl+4 | Home / Search / Library / Settings |
| Ctrl+F | Open or focus Search |
| Ctrl+B | Collapse or expand sidebar |
| F1 | Show app shortcut help |
| Tab / Shift+Tab | Move keyboard focus |
| Enter / Space | Activate focused controls |
| F8 during Windows playback | Toggle playback diagnostics |
| ? during Windows playback | Show playback shortcut help |
| Alt+V during Windows playback | Toggle Video & Audio panel (picture, GPU shaders, audio normalization, delay, screenshot) |
| , / . during Windows playback | Step backward / forward 1 frame |
| Shift+L during Windows playback | Set / clear A-B loop points |
| Hardware / Headset Media Keys | Play, Pause, Next/Previous Seek via Windows SMTC (even when minimized/unfocused) |

The app shortcuts apply on the main tabs. Native playback keeps its existing controls, including Space for pause, arrows for seek/volume and F/F11 for fullscreen. Existing subtitle-opacity shortcut I and plain slash speed reset are retained. Overlays (`#cinemaDiagnostics`, `#cinemaAvPanel`, and modals) trap focus and prevent underlying player shortcuts from firing until closed with Escape. Text-entry controls retain ordinary typing behavior. Sidebar items and native player controls show a visible focus outline.

## Playback diagnostics

Use the **i** button in the Windows player's top actions or F8. The local panel shows video dimensions, codec, hardware decoder, output/decoder dropped frames, buffer ahead, first playing observation and buffering transitions. Unavailable measurements are labelled rather than fabricated. It uses player properties and does not send telemetry or display source URLs, tokens or request headers.

Startup timing begins when the native controls initialize, not when the app launches or source discovery starts. It is an observation, not exact first-frame or display timing. Buffering transitions can include seeks. This panel is not a GPU FPS meter, throughput measurement or full performance benchmark. Measurements reset when the player controls are recreated.

## Validation and setup

The release's validation summary distinguishes real UI/playback checks from fault-injected offline tests. Trakt/Simkl registrations are still needed for live authorization, refresh and cloud-sync verification. Follow TRACKING-SETUP.md and approve login yourself on the service website. Nuvio login is separate.

Reproduce checks with `scripts/build-windows-local.ps1`, `scripts/test-windows-native.ps1`, `node scripts/test-dual-subtitles.cjs`, and `node scripts/player-ui-tests/test.cjs`. See the release's desktop test report and validation summary for results.
