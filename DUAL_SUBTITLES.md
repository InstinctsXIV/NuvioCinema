# Windows dual subtitles

Open the player's **Subs** panel. Use the **Primary / Secondary** switch to choose which track to manage. **Tracks** selects subtitles; **Settings** contains grouped Text, Position, Background & effects, and Timing controls. Secondary can use a different embedded text track, a fetched add-on subtitle, or **Open subtitle file**. Off disables only Secondary. Switching pages never changes the selected subtitle tracks. Left/right arrow keys navigate the switch; Tab reaches settings and controls.

Secondary has independent horizontal/vertical positioning, Top/Center/Above Primary presets, size, maximum width, font family presets, alignment, text/background/outline colors, background opacity, outline and shadow sizes, bold/italic, line/letter spacing and a position preview. Appearance is saved locally. Timing is adjustable by ±60 seconds, in 100ms steps, independently of Primary. Delay and track selection are scoped to the current player instance.

SRT, VTT and ASS/SSA text are supported. Secondary is intentionally rendered as plain text: ASS typesetting and animations are stripped, and bitmap subtitles such as PGS/VobSub cannot be used as Secondary. Those remain available in Primary. There is no translation service; both subtitle tracks must already exist.

## Implementation

MPV decodes both tracks using `sid` and `secondary-sid`. Its `secondary-sub-text` property exposes the decoded text even with `secondary-sub-visibility=no`. A property observer requests a bounded UI update on cue changes. Native status collection and secondary loading/settings commands execute on the existing MPV event worker. The WebView message thread never performs those new media reads or loads. Existing single-flight WebView updates remain in place.

The secondary text layer uses `textContent`, never caption HTML, and validates saved style values before applying them. It does not intercept pointer input. Native MPV handles pause, seek, per-track delay, codec decoding and cue clearing. Only the Primary selection is reported as selected in the shared Kotlin subtitle-track model; MPV marks both tracks selected internally. External-secondary tracks are preserved when the Primary subtitle is replaced.

Preferences contain appearance only, stored in the Cinema local app-data Player directory. Subtitle URLs, text and track IDs are not persisted in that file. Selecting a track already used as Primary is rejected. If it subsequently becomes Primary, Secondary is turned off to avoid duplicate rendering.

## Checks

`node scripts/test-dual-subtitles.cjs` checks preference normalization, limits, CSS validation, round trips, codec exclusions and positioning anchors.

`npm ci --prefix scripts/player-ui-tests` followed by `node scripts/player-ui-tests/test.cjs` runs complete controls-page initialization and checks secondary rendering/clearing, range-key isolation, Primary exclusion, add-on dispatch, preference saving, HTML-caption safety and idle-toolbar reveal. Canvas and resize APIs are stubbed in this DOM test; verify appearance with the real Windows app as well.

Use `scripts/build-windows-local.ps1` for desktop tests and Windows packaging. Engine-level QA additionally uses generated local Matroska fixtures with embedded English/Malay cues and local SRT/VTT/ASS files; no user account or private streams are needed.

Reference: [MPV subtitle properties and options](https://mpv.io/manual/stable/).
