/* Local-only metrics. No URLs, headers, tokens or network calls. */
(function () {
  "use strict";
  const number = value => Number.isFinite(Number(value)) && value !== null && value !== "" ? Number(value) : null;
  class PlaybackMetrics {
    constructor(started) { this.started = started; this.firstPlaying = null; this.buffering = false; this.bufferEvents = 0; this.bufferStarted = null; this.bufferMs = 0; }
    update(update, now) {
      if (this.firstPlaying === null && !update.paused && !update.loading && number(update.position) > 0) this.firstPlaying = Math.max(0, now - this.started);
      const buffering = this.firstPlaying !== null && Boolean(update.loading) && !update.paused;
      if (buffering && !this.buffering) { this.bufferEvents++; this.bufferStarted = now; }
      if (!buffering && this.buffering) { this.bufferMs += Math.max(0, now - this.bufferStarted); this.bufferStarted = null; }
      this.buffering = buffering;
    }
    text(update, now) {
      const dimension = value => number(value) > 0 ? String(value) : "—";
      const drops = value => number(value) !== null && number(value) >= 0 ? String(value) : "Unavailable";
      const buffer = Math.max(0, (number(update.bufferedPosition) || 0) - (number(update.position) || 0));
      const elapsedBuffer = this.bufferMs + (this.bufferStarted === null ? 0 : Math.max(0, now - this.bufferStarted));
      return [
        `Video: ${dimension(update.videoWidth)} × ${dimension(update.videoHeight)}`,
        `Codec: ${update.videoCodec || "Unknown"}`,
        `Hardware decoder: ${update.hardwareDecoder || "Unknown"}`,
        `Output dropped frames: ${drops(update.droppedFrames)}`,
        `Decoder dropped frames: ${drops(update.decoderDroppedFrames)}`,
        `Buffered ahead: ${buffer.toFixed(1)} s`,
        `First playing observation: ${this.firstPlaying === null ? "Waiting…" : (this.firstPlaying / 1000).toFixed(2) + " s"}`,
        `Buffering transitions: ${this.bufferEvents} · ${(elapsedBuffer / 1000).toFixed(1)} s`,
        ...(update.skipDiagnostics ? [`Skip segments: ${update.skipDiagnostics}`] : []),
        "", "Startup is measured from controls initialization, not exact first frame or source discovery. Buffering transitions can include seeks. Counters are reported by the player."
      ].join("\n");
    }
  }
  if (typeof module !== "undefined") module.exports = { PlaybackMetrics };
  if (typeof document === "undefined") return;
  const actions = document.querySelector(".header-actions");
  if (!actions) return;
  const info = document.createElement("button");
  info.type = "button"; info.className = "header-button"; info.textContent = "i";
  info.setAttribute("aria-label", "Playback diagnostics (F8)"); info.title = "Playback diagnostics (F8)";
  const help = document.createElement("button");
  help.type = "button"; help.className = "header-button"; help.textContent = "?";
  help.setAttribute("aria-label", "Keyboard shortcuts (?)"); help.title = "Keyboard shortcuts (?)";
  actions.prepend(info, help);
  const panel = document.createElement("section");
  panel.id = "cinemaDiagnostics"; panel.hidden = true; panel.setAttribute("role", "dialog"); panel.setAttribute("aria-label", "Playback information");
  const title = document.createElement("h2"); const text = document.createElement("pre"); const close = document.createElement("button");
  close.type = "button"; close.textContent = "Close · Escape"; close.className = "panel-button";
  panel.append(title, text, close); document.body.append(panel);
  let mode = null, returnFocus = null, last = {};
  const metrics = new PlaybackMetrics(performance.now());
  const formatHelpText = () => [
    "Space / K · Play / pause (hold Space for speed boost)",
    "Left / Right · Seek ±10 s  |  Shift+Left / Right · Fine seek ±1 s",
    "J / L · Seek ±10 s  |  Shift+N · Next episode",
    "Up / Down · Volume  |  M · Mute",
    "F / F11 · Fullscreen  |  P · Picture-in-Picture",
    "S · Subtitles  |  A · Audio  |  B · Cycle audio",
    "V · Toggle subtitles  |  G / H · Subtitle delay ±100 ms",
    "O / I · Subtitle opacity  |  E · Episodes  |  Q · Sources",
    "` · Speed menu  |  < / > · Speed step  |  / · Reset 1.0x",
    "F8 · Playback diagnostics  |  ? · This help",
    ...(last && last.avSupported ? [
      "Alt+V · Video & audio panel (picture, shaders, audio norm, screenshot)",
      ", / . · Frame step  |  Shift+L · A-B loop"
    ] : []),
    "Tab / Shift+Tab · Move focus  |  Escape · Close / exit / back",
    "",
    "Shortcuts are ignored while typing in a text field."
  ].join("\n");
  function render() {
    if (!panel.hidden) {
      text.textContent = mode === "help"
        ? formatHelpText()
        : metrics.text({ ...last, skipDiagnostics: window.cinemaSkipDiagnostics || "" }, performance.now());
    }
  }
  window.cinemaRefreshDiagnostics = render;
  function hide() { panel.hidden = true; mode = null; if (returnFocus && returnFocus.isConnected) returnFocus.focus(); }
  window.cinemaHideDiagnostics = hide;
  function show(next) {
    if (!panel.hidden && mode === next) { hide(); return; }
    if (typeof window.cinemaHideAvPanel === "function") window.cinemaHideAvPanel();
    if (typeof closePlayerModal === "function") closePlayerModal(false);
    if (panel.hidden) returnFocus = document.activeElement;
    if (typeof clearSpaceHoldTimerAndStopSpeedBoost === "function") clearSpaceHoldTimerAndStopSpeedBoost();
    mode = next; title.textContent = next === "help" ? "Playback shortcuts" : "Playback diagnostics";
    panel.hidden = false; render(); close.focus();
  }
  info.onclick = () => show("info"); help.onclick = () => show("help"); close.onclick = hide;
  window.cinemaToggleDiagnostics = () => {
    const target = document.activeElement;
    if (target && (target.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(target.tagName))) return;
    show("info");
  };
  const original = window.playerUpdate;
  window.playerUpdate = update => { original(update); last = update; metrics.update(update, performance.now()); render(); };
  document.addEventListener("keydown", event => {
    const target = event.target;
    if (target && (target.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(target.tagName))) return;
    if (event.ctrlKey || event.altKey || event.metaKey) return;
    if (!panel.hidden && event.key === "Escape") { event.preventDefault(); event.stopImmediatePropagation(); hide(); return; }
    if (!panel.hidden && event.key === "Tab") { event.preventDefault(); event.stopImmediatePropagation(); close.focus(); return; }
    if (event.code === "F8" || event.key === "?") {
      event.preventDefault();
      event.stopImmediatePropagation();
      if (!event.repeat) show(event.key === "?" ? "help" : "info");
      return;
    }
    if (!panel.hidden) event.stopImmediatePropagation();
  }, true);
  document.addEventListener("keyup", event => { if (!panel.hidden) event.stopImmediatePropagation(); }, true);
  document.querySelectorAll("button[aria-label]").forEach(button => { if (!button.title) button.title = button.getAttribute("aria-label"); });
})();
