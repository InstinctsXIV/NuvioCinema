/* Modular Windows Desktop Video & Audio Quick Panel + Screenshot Capture. */
(function (root) {
  'use strict';

  const TONE_MAPPINGS = ['bt.2390', 'hable', 'reinhard', 'clip', 'auto'];
  const AUDIO_PROFILES = ['off', 'loudnorm', 'night'];
  const SHADER_PRESETS = ['off', 'cas', 'anime', 'clarity'];

  function clampAvValue(key, value) {
    const num = Number(value);
    if (!Number.isFinite(num)) {
      if (key === 'deband') return true;
      return 0;
    }
    if (key === 'audioDelayMs') return Math.max(-5000, Math.min(5000, Math.round(num / 50) * 50));
    if (['brightness', 'contrast', 'saturation', 'gamma'].includes(key)) {
      return Math.max(-100, Math.min(100, Math.round(num)));
    }
    return num;
  }

  function normalizeAvState(input = {}) {
    const src = input && typeof input === 'object' ? input : {};
    const tone = typeof src.toneMapping === 'string' && TONE_MAPPINGS.includes(src.toneMapping)
      ? src.toneMapping
      : 'bt.2390';
    const audioProfile = typeof src.audioProfile === 'string' && AUDIO_PROFILES.includes(src.audioProfile)
      ? src.audioProfile
      : 'off';
    const shaderPreset = typeof src.shaderPreset === 'string' && SHADER_PRESETS.includes(src.shaderPreset)
      ? src.shaderPreset
      : 'off';
    return {
      brightness: clampAvValue('brightness', src.brightness),
      contrast: clampAvValue('contrast', src.contrast),
      saturation: clampAvValue('saturation', src.saturation),
      gamma: clampAvValue('gamma', src.gamma),
      deband: src.deband === undefined ? true : Boolean(src.deband),
      toneMapping: tone,
      shaderPreset,
      audioProfile,
      audioDelayMs: clampAvValue('audioDelayMs', src.audioDelayMs),
      abLoopA: typeof src.abLoopA === 'string' ? src.abLoopA : 'no',
      abLoopB: typeof src.abLoopB === 'string' ? src.abLoopB : 'no',
    };
  }

  if (typeof module === 'object' && module.exports) {
    module.exports = { TONE_MAPPINGS, AUDIO_PROFILES, SHADER_PRESETS, clampAvValue, normalizeAvState };
  }
  if (!root.document) return;

  const doc = root.document;
  const actions = doc.querySelector('.header-actions');
  if (!actions) return;

  const trigger = doc.createElement('button');
  trigger.type = 'button';
  trigger.id = 'cinemaAvButton';
  trigger.className = 'header-button';
  trigger.textContent = 'AV';
  trigger.hidden = true;
  trigger.setAttribute('aria-label', 'Video & audio adjustments (Alt+V)');
  trigger.title = 'Video & audio adjustments (Alt+V)';

  const infoButton = actions.querySelector('button[aria-label*="diagnostics"]');
  if (infoButton) {
    actions.insertBefore(trigger, infoButton);
  } else {
    actions.prepend(trigger);
  }

  const panel = doc.createElement('section');
  panel.id = 'cinemaAvPanel';
  panel.hidden = true;
  panel.setAttribute('role', 'dialog');
  panel.setAttribute('aria-label', 'Video & audio adjustments');
  panel.innerHTML = `
    <div class="av-header">
      <div><span class="av-kicker">PICTURE &amp; SOUND</span><h2>Video &amp; Audio</h2></div>
      <button type="button" class="panel-button" id="cinemaAvClose">Close · Esc</button>
    </div>
    <div class="av-section">
      <h3>Picture</h3>
      <label class="av-field"><span class="av-field-row"><span>Brightness</span><output data-av-out="brightness">0</output></span><input type="range" min="-100" max="100" step="1" value="0" data-av="brightness"></label>
      <label class="av-field"><span class="av-field-row"><span>Contrast</span><output data-av-out="contrast">0</output></span><input type="range" min="-100" max="100" step="1" value="0" data-av="contrast"></label>
      <label class="av-field"><span class="av-field-row"><span>Saturation</span><output data-av-out="saturation">0</output></span><input type="range" min="-100" max="100" step="1" value="0" data-av="saturation"></label>
      <label class="av-field"><span class="av-field-row"><span>Gamma</span><output data-av-out="gamma">0</output></span><input type="range" min="-100" max="100" step="1" value="0" data-av="gamma"></label>
      <label class="av-check"><input type="checkbox" data-av="deband" checked> Deband (reduce color banding)</label>
      <label class="av-field">
        <span>HDR tone mapping</span>
        <select data-av="toneMapping">
          <option value="bt.2390">BT.2390 (Recommended)</option>
          <option value="hable">Hable</option>
          <option value="reinhard">Reinhard</option>
          <option value="clip">Clip</option>
          <option value="auto">Auto</option>
        </select>
      </label>
      <label class="av-field">
        <span>GPU shader preset</span>
        <select data-av="shaderPreset">
          <option value="off">Off</option>
          <option value="cas">Sharpen (CAS)</option>
          <option value="anime">Anime Line Enhance</option>
          <option value="clarity">Cinema Clarity</option>
        </select>
      </label>
      <div class="av-actions-row">
        <button type="button" class="panel-button" id="cinemaAvResetVideo">Reset picture</button>
      </div>
    </div>
    <div class="av-section">
      <h3>Audio</h3>
      <label class="av-field">
        <span>Audio normalization</span>
        <select data-av="audioProfile">
          <option value="off">Off (Original dynamics)</option>
          <option value="loudnorm">Loudness normalization (EBU R128)</option>
          <option value="night">Night mode (Boost dialogue)</option>
        </select>
      </label>
      <label class="av-field"><span class="av-field-row"><span>Audio delay (ms)</span><output data-av-out="audioDelayMs">0 ms</output></span><input type="range" min="-5000" max="5000" step="50" value="0" data-av="audioDelayMs"></label>
      <div class="av-actions-row">
        <button type="button" class="panel-button" id="cinemaAvDelayMinus">-100 ms</button>
        <button type="button" class="panel-button" id="cinemaAvDelayPlus">+100 ms</button>
        <button type="button" class="panel-button" id="cinemaAvResetAudio">Reset audio</button>
      </div>
    </div>
    <div class="av-section">
      <h3>Playback tools &amp; capture</h3>
      <div class="av-actions-row">
        <button type="button" class="panel-button" id="cinemaAvFrameBack">-1 Frame (,)</button>
        <button type="button" class="panel-button" id="cinemaAvFrameForward">+1 Frame (.)</button>
        <button type="button" class="panel-button" id="cinemaAvAbLoop">A-B Loop (Shift+L)</button>
      </div>
      <div class="av-actions-row">
        <button type="button" class="panel-button primary" id="cinemaAvScreenshot">Save screenshot (PNG)</button>
      </div>
      <p id="cinemaAvStatus" class="av-status" role="status"></p>
    </div>
  `;
  doc.body.appendChild(panel);

  let avSupported = false;
  let avState = normalizeAvState();
  let returnFocus = null;
  let lastSliderPosted = {};
  let lastAvStatusSeq = -1;
  let awaitNewAvStatusSeq = null;

  const postAv = (action, value = 0, payload = '') => {
    root.chrome?.webview?.postMessage({ type: 'cinemaAv', action, value, payload });
  };

  function formatOutput(key, val) {
    if (key === 'audioDelayMs') {
      return (val > 0 ? '+' : '') + val + ' ms';
    }
    return String(val);
  }

  function formatAbSeconds(raw) {
    if (!raw || raw === 'no') return null;
    const sec = Number(raw);
    if (!Number.isFinite(sec) || sec < 0) return null;
    const total = Math.floor(sec);
    const h = Math.floor(total / 3600);
    const m = Math.floor((total % 3600) / 60);
    const s = total % 60;
    const pad = n => String(n).padStart(2, '0');
    return h > 0 ? `${h}:${pad(m)}:${pad(s)}` : `${m}:${pad(s)}`;
  }

  function syncUi() {
    panel.querySelectorAll('[data-av]').forEach(el => {
      const key = el.dataset.av;
      if (doc.activeElement === el) return;
      if (el.type === 'checkbox') {
        el.checked = Boolean(avState[key]);
      } else {
        el.value = String(avState[key]);
      }
      const out = panel.querySelector(`[data-av-out="${key}"]`);
      if (out) out.textContent = formatOutput(key, avState[key]);
    });
    const abBtn = doc.getElementById('cinemaAvAbLoop');
    if (abBtn) {
      const a = formatAbSeconds(avState.abLoopA);
      const b = formatAbSeconds(avState.abLoopB);
      if (a && b) abBtn.textContent = `Clear A-B (${a}-${b})`;
      else if (a) abBtn.textContent = `Set B (A: ${a})`;
      else abBtn.textContent = 'A-B Loop (Shift+L)';
    }
  }

  function hide() {
    if (panel.hidden) return;
    panel.hidden = true;
    if (returnFocus && returnFocus.isConnected) returnFocus.focus();
  }
  root.cinemaHideAvPanel = hide;

  function toggle() {
    const playerEl = doc.getElementById('playerRoot');
    if (!avSupported || playerEl?.classList.contains('error-active') || playerEl?.classList.contains('pip-locked')) return;
    if (!panel.hidden) {
      hide();
      return;
    }
    if (typeof root.cinemaHideDiagnostics === 'function') {
      root.cinemaHideDiagnostics();
    }
    if (typeof closePlayerModal === 'function') {
      closePlayerModal(false);
    }
    returnFocus = doc.activeElement;
    const cancelBoost = typeof clearSpaceHoldTimerAndStopSpeedBoost === 'function'
      ? clearSpaceHoldTimerAndStopSpeedBoost
      : root.clearSpaceHoldTimerAndStopSpeedBoost;
    if (typeof cancelBoost === 'function') {
      cancelBoost();
    }
    panel.hidden = false;
    syncUi();
    doc.getElementById('cinemaAvClose')?.focus();
  }

  trigger.addEventListener('click', toggle);
  doc.getElementById('cinemaAvClose').addEventListener('click', hide);

  for (const type of ['keydown', 'keyup']) {
    panel.addEventListener(type, event => {
      if (!panel.hidden) {
        event.stopPropagation();
      }
    });
  }

  panel.querySelectorAll('input[type="range"][data-av]').forEach(slider => {
    const key = slider.dataset.av;
    const action = key === 'audioDelayMs' ? 'audioDelay' : key;
    const updateVal = () => {
      const clamped = clampAvValue(key, slider.value);
      avState = { ...avState, [key]: clamped };
      const out = panel.querySelector(`[data-av-out="${key}"]`);
      if (out) out.textContent = formatOutput(key, clamped);
      if (lastSliderPosted[action] === clamped) return;
      lastSliderPosted[action] = clamped;
      postAv(action, clamped);
    };
    slider.addEventListener('input', updateVal);
    slider.addEventListener('change', updateVal);
  });

  const debandEl = panel.querySelector('[data-av="deband"]');
  debandEl.addEventListener('change', () => {
    avState = { ...avState, deband: debandEl.checked };
    postAv('deband', debandEl.checked ? 1 : 0);
  });

  const toneEl = panel.querySelector('[data-av="toneMapping"]');
  toneEl.addEventListener('change', () => {
    const next = TONE_MAPPINGS.includes(toneEl.value) ? toneEl.value : 'bt.2390';
    avState = { ...avState, toneMapping: next };
    postAv('toneMapping', 0, next);
  });

  const shaderEl = panel.querySelector('[data-av="shaderPreset"]');
  shaderEl.addEventListener('change', () => {
    const next = SHADER_PRESETS.includes(shaderEl.value) ? shaderEl.value : 'off';
    avState = { ...avState, shaderPreset: next };
    postAv('shaderPreset', 0, next);
  });

  const audioProfileEl = panel.querySelector('[data-av="audioProfile"]');
  audioProfileEl.addEventListener('change', () => {
    const next = AUDIO_PROFILES.includes(audioProfileEl.value) ? audioProfileEl.value : 'off';
    avState = { ...avState, audioProfile: next };
    postAv('audioProfile', 0, next);
  });

  doc.getElementById('cinemaAvResetVideo').addEventListener('click', () => {
    for (const k of ['brightness', 'contrast', 'saturation', 'gamma']) delete lastSliderPosted[k];
    avState = { ...avState, brightness: 0, contrast: 0, saturation: 0, gamma: 0, deband: true, toneMapping: 'bt.2390', shaderPreset: 'off' };
    syncUi();
    postAv('resetVideo');
  });

  doc.getElementById('cinemaAvDelayMinus').addEventListener('click', () => {
    const next = clampAvValue('audioDelayMs', avState.audioDelayMs - 100);
    lastSliderPosted.audioDelay = next;
    avState = { ...avState, audioDelayMs: next };
    syncUi();
    postAv('audioDelay', next);
  });

  doc.getElementById('cinemaAvDelayPlus').addEventListener('click', () => {
    const next = clampAvValue('audioDelayMs', avState.audioDelayMs + 100);
    lastSliderPosted.audioDelay = next;
    avState = { ...avState, audioDelayMs: next };
    syncUi();
    postAv('audioDelay', next);
  });

  doc.getElementById('cinemaAvResetAudio').addEventListener('click', () => {
    delete lastSliderPosted.audioDelay;
    avState = { ...avState, audioDelayMs: 0, audioProfile: 'off' };
    syncUi();
    postAv('resetAudio');
  });

  doc.getElementById('cinemaAvFrameBack').addEventListener('click', () => postAv('frameBackStep'));
  doc.getElementById('cinemaAvFrameForward').addEventListener('click', () => postAv('frameStep'));
  doc.getElementById('cinemaAvAbLoop').addEventListener('click', () => postAv('abLoop'));

  doc.getElementById('cinemaAvScreenshot').addEventListener('click', () => {
    const status = doc.getElementById('cinemaAvStatus');
    if (status) status.textContent = 'Saving screenshot...';
    awaitNewAvStatusSeq = lastAvStatusSeq >= 0 ? lastAvStatusSeq : 0;
    postAv('screenshot');
  });

  doc.addEventListener('keydown', event => {
    const target = event.target;
    if (!panel.hidden && event.key === 'Escape') {
      event.preventDefault();
      event.stopImmediatePropagation();
      hide();
      return;
    }
    if (!panel.hidden && event.key === 'Tab') {
      const focusables = Array.from(
        panel.querySelectorAll('button:not([disabled]), input:not([disabled]), select:not([disabled])')
      ).filter(el => !el.hidden);
      if (focusables.length > 0) {
        event.preventDefault();
        event.stopImmediatePropagation();
        const index = focusables.indexOf(doc.activeElement);
        const delta = event.shiftKey ? -1 : 1;
        const nextIndex = index < 0 ? 0 : (index + delta + focusables.length) % focusables.length;
        focusables[nextIndex].focus();
        return;
      }
    }
    const isTextEntry = target && (target.isContentEditable || /^(TEXTAREA)$/.test(target.tagName) ||
      (target.tagName === 'INPUT' && !['range', 'checkbox', 'button'].includes(target.type)));
    if (isTextEntry) {
      return;
    }
    const playerEl = doc.getElementById('playerRoot');
    if (event.altKey && !event.ctrlKey && !event.metaKey && event.code === 'KeyV' && avSupported &&
        !playerEl?.classList.contains('error-active') && !playerEl?.classList.contains('pip-locked')) {
      event.preventDefault();
      event.stopImmediatePropagation();
      if (!event.repeat) toggle();
      return;
    }
    if (!panel.hidden && !panel.contains(target)) {
      event.stopImmediatePropagation();
    }
  }, true);

  doc.addEventListener('keyup', event => {
    if (!panel.hidden && !panel.contains(event.target)) {
      event.stopImmediatePropagation();
    }
  }, true);

  const originalPlayerUpdate = root.playerUpdate;
  root.playerUpdate = function (update) {
    if (typeof originalPlayerUpdate === 'function') {
      originalPlayerUpdate(update);
    }
    if (update && update.avSupported) {
      avSupported = true;
      root.cinemaAvSupported = true;
      trigger.hidden = false;
      avState = normalizeAvState(update);
      syncUi();
      const status = doc.getElementById('cinemaAvStatus');
      const seq = Number.isFinite(Number(update.avStatusSeq)) ? Number(update.avStatusSeq) : null;
      if (status && typeof update.avStatus === 'string') {
        if (awaitNewAvStatusSeq !== null && seq !== null && seq <= awaitNewAvStatusSeq) {
          return;
        }
        if (seq === null || seq !== lastAvStatusSeq) {
          if (seq !== null) {
            lastAvStatusSeq = seq;
            awaitNewAvStatusSeq = null;
          }
          status.textContent = update.avStatus;
        }
      }
    }
  };
})(typeof window === 'object' ? window : globalThis);
