# Nuvio Cinema — Windows development fork

Working name for an independent Windows-first build of Nuvio Desktop. This is
not an official Nuvio release or an endorsement by Nuvio's maintainers.

Based on NuvioMedia/NuvioDesktop commit
`a021aae1241de0f94267b16163fbe7f6e0bd9061`, branch `Dev`.
All upstream copyright, licence and third-party attribution files are retained.
The application source remains GPL-3.0. The TV fork was reviewed as a design
reference; its Android playback implementation has not been transplanted.

## First development milestone

- Let Coil decode artwork at its displayed size instead of forcing every
  Windows poster request to 1536 pixels. Remove synchronous bitmap allocation
  and resizing from the image painter's draw callback.
- Default desktop animated artwork to hover playback. Existing saved choices
  continue to be respected.
- Use cool charcoal surfaces and warm ivory controls for the default desktop
  theme, retaining user-selectable themes and the existing layout.
- Size the Windows MPV packet cache from total and currently available physical
  RAM on each source open. Maximum combined budget is 576 MiB (512 forward,
  64 back); systems with 4 GiB or less are capped at 128 MiB combined.
  Busy systems receive a smaller budget. Unknown memory uses upstream's
  150/50 MiB limits. This is a packet-cache limit, not a process-memory limit.
- Allow up to 60 seconds of network read-ahead within that byte budget, keep
  MPV's one-second rebuffer threshold, and use a ten-second HTTP/HTTPS timeout.
  The timeout is per network operation; reconnect attempts can take longer.
- Report rejected MPV options without logging option values or stream headers.
- Fix native bridge rebuilds: changing C++ source or the budget header must
  rebuild the DLL even if a previous DLL exists.
- Close uncached resource/JAR handles after native resource installation, fixing
  the Windows file locks exposed by the existing cache tests.
- Run desktop scrapers on four dedicated daemon workers, with evaluation timeouts,
  rather than sharing the coroutine pool used by browsing. The existing 32-way
  scraper concurrency test passes with this change.
- Allow guest-mode startup when a source build has no cloud configuration.

The default theme is an initial visual pass, not a completed screen redesign.
No before/after speedup has been established. Native Android Dolby Vision FEL,
Android audio routing and TV baseline profiles are not Windows capabilities.

## Independent installation and data

The Windows package is `NuvioCinema`, has a separate MSI upgrade identity, and
uses `%APPDATA%/NuvioCinema` and `%LOCALAPPDATA%/NuvioCinema` for its own data.
It does not import your existing Nuvio account, profiles or add-ons. Upstream
in-app updates are replaced by Nuvio Cinema's Windows in-app updater targeting
`InstinctsXIV/NuvioCinema` GitHub Releases with SHA-256 checksum verification.

Official Nuvio account login/sync uses the public client configuration published
by https://api.nuvio.tv/.well-known/nuvio, checked into
`composeApp/Configuration/OfficialService.properties`. Only its public anon key
is included; account passwords and privileged service keys are not included.
Separate third-party OAuth integrations may still require their own configuration.

## Build on Windows x64

Requirements: Temurin JDK 17, Visual Studio 2022 C++ Build Tools plus Windows SDK,
WebView2 SDK 1.0.4078.44, and the bundled MPV runtime materialized by Git LFS.
This checkout uses Gradle 9.4.1 through its wrapper.

Set `JAVA_HOME` and `WEBVIEW2_ROOT`, or place them in sibling `../toolchains/java17`
and `../toolchains/webview2` directories.

```powershell
./scripts/build-windows-local.ps1
./scripts/test-windows-native.ps1
./scripts/build-windows-local.ps1 -Tasks ':composeApp:packageMsi'
```

The local build script limits Gradle to 2 GiB, Kotlin compilation to 4 GiB,
and workers to two so builds stay comfortable on 16 GB Windows systems.
It also applies a process-local Java IPC fallback to avoid AF_UNIX socket
failures on Windows hosts. It does not change Windows network or security settings.

The application image is under `composeApp/build/compose/binaries/main/app`.
The MSI is published under `composeApp/build/compose/release-msis`.

## Target hardware baseline

64-bit Windows 10/11 desktop systems (16 GB RAM recommended) with standard
D3D11VA hardware video decode. RTX-only video processing is not enabled by
default so non-RTX GPUs remain fully supported.

## References

- Upstream: https://github.com/NuvioMedia/NuvioDesktop
- Nuvio Arc (by ysosrs) — design & performance reference: https://github.com/ysosrs123/NuvioTV-Fork
- MPV option semantics: https://mpv.io/manual/stable/
- Java: https://adoptium.net/temurin/releases/?version=17
- Microsoft build tools: https://visualstudio.microsoft.com/downloads/


## Follow-up Windows milestone

Version 0.1.36-cinema.3 resolves the seven reported test failures. Mid/post-credit
story scenes are excluded from chapter skipping; full movie credit rolls may be
longer than four minutes. Linux command tests now compare host-resolved file paths.
Settings tests explicitly distinguish Android/iOS/desktop, and the legacy progress
fixture uses a real-length episode while a new test retains short-placeholder protection.

A repeated scraper stress test exposed a native quickjs-kt 1.0.15 lifecycle race.
The library's JNI instance count is unsynchronized (upstream source commit
`a081755bcdb18ee6afa7ffee25b8fa976f06d31f`, `quickjs/native/jni/jni_globals.c`).
Creation and closure are now serialized, while evaluations remain parallel on four
thread-confined lanes. Five batches of 32 promise-based scraper jobs check isolation.

The Windows entry point selects an intentionally overlong AF_UNIX temporary path
before Java networking initializes. Java 17 then uses its built-in loopback TCP
pipe fallback, avoiding AF_UNIX connect failures on both short and long Windows
profile paths. This does not change Windows networking or security settings.

Hero text has a stronger contrast gradient and navigation glow defaults off on desktop.
Opt-in Home and player probes write local performance metrics without URLs or credentials:
`NUVIO_HOME_BENCHMARK_OUTPUT` and `NUVIO_PLAYBACK_BENCHMARK_OUTPUT`.
The Home probe scrolls the actual Home screen for three passes. Its frame callback
intervals are not GPU presentation timestamps. Player probes observe the real native
player through its normal snapshot callback; startup numbers include snapshot polling delay.

## Cinema desktop redesign (0.1.37-cinema.4)

The desktop Home screen now uses a framed, manually paged spotlight beneath an
editorial heading. It paints one target-sized backdrop and has no perpetual
carousel, parallax or blur. Adaptive sidebar navigation keeps labels visible;
explicit Compact and TopBar preferences remain supported. The sidebar has Cinema
branding and a separate profile trigger. Home posters are denser, shelf headings
are more restrained, detail pages use typographic titles and squared play actions,
and the native player's timeline controls sit on a readable dark panel. The desktop
profile chooser carries the Cinema wordmark. Default Cinema accents are warm amber.

The account/backend configuration, storage identity, native player and cache policy,
QuickJS lifecycle fix and Windows Java networking fallback are retained. QA uses a
separate local profile; no account credentials are bundled or changed.
