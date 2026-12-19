/*
 * BUSMATE — Self-Contained Live Demo Mode (Presentation Engine)
 * Strictly in-memory: NEVER reads/writes Firebase, Auth, localStorage, or real ESP32 state.
 */
(function () {
  'use strict';

  const VERIFIED_DESTINATIONS = [
    { name: 'Yelahanka', track: '0083' },
    { name: 'Hebbal Ring Road', track: '0084' },
    { name: 'Kengeri', track: '0085' },
    { name: 'Majestic', track: '0086' }
  ];

  // Auto-presentation timings (~2 minutes total across 4 stages -> closing slide)
  const STAGE_DURATION_MS = {
    1: 24000,
    2: 26000,
    3: 32000,
    4: 26000
  };

  const STAGE_META = [
    { num: 1, short: 'Schedule', title: 'Bus Schedule', subtitle: 'Admin configures the timetable once from phone or desktop.' },
    { num: 2, short: 'ESP32 Sync', title: 'ESP32 Connection', subtitle: 'Schedule travels from Firebase Cloud to the roadside ESP32 unit.' },
    { num: 3, short: 'Voice Audio', title: 'Voice Announcement', subtitle: 'At 1 minute prior, modular audio plays automatically on the speaker.' },
    { num: 4, short: 'Notification', title: 'Passenger Notification', subtitle: 'Commuters hear and see a clear alert with time to prepare.' },
    { num: 5, short: 'Summary', title: 'Presentation Complete', subtitle: 'BUSMATE end-to-end timetable reminder concept.' }
  ];

  // Completely isolated in-memory state
  const state = {
    active: false,
    stage: 1, // 1..4 = interactive stages, 5 = final presentation screen
    bus: 'BUS-01',
    destination: 'Yelahanka',
    hour: '06',
    minute: '30',
    ampm: 'PM',
    operatingDays: 'Mon–Sat',
    // Stage 2 sync animation step (0..4)
    syncStep: 0,
    syncTimers: [],
    // Stage 3 speech simulation
    speechState: 'idle', // 'idle' | 'speaking' | 'paused' | 'ended'
    speechFallbackTimer: null,
    speechFallbackInterval: null,
    speechPhraseIdx: -1,
    speechUsingFallback: false,
    activeUtterance: null,
    // Stage 4 notification animation key
    notifKey: 0,
    // Guided presentation auto-advance
    presenting: false,
    presentationPaused: false,
    presentationTimer: null,
    presentationCountdownTimer: null,
    stageDeadlineMs: 0,
    remainingMsOnPause: 0,
    savedScrollY: 0,
    mounted: false
  };

  function escapeHtml(str) {
    return String(str == null ? '' : str)
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;')
      .replace(/'/g, '&#39;');
  }

  function pad2(n) {
    return String(n).padStart(2, '0');
  }

  function to24Hour(hour12, minute, ampm) {
    let h = parseInt(hour12, 10);
    if (ampm === 'AM' && h === 12) h = 0;
    else if (ampm === 'PM' && h !== 12) h += 12;
    return `${pad2(h)}:${pad2(parseInt(minute, 10))}`;
  }

  function to12Hour(hhmm24) {
    const parts = hhmm24.split(':');
    let h = parseInt(parts[0], 10);
    const m = parts[1];
    const ap = h >= 12 ? 'PM' : 'AM';
    h = h % 12 || 12;
    return `${pad2(h)}:${m} ${ap}`;
  }

  function subtractOneMinute(hhmm24) {
    const parts = hhmm24.split(':').map(Number);
    let total = parts[0] * 60 + parts[1] - 1;
    if (total < 0) total += 1440;
    return `${pad2(Math.floor(total / 60))}:${pad2(total % 60)}`;
  }

  function getScheduleView() {
    const dest = (state.destination || '').trim() || 'Yelahanka';
    const arrival24 = to24Hour(state.hour, state.minute, state.ampm);
    const trigger24 = subtractOneMinute(arrival24);
    const arrival12 = to12Hour(arrival24);
    const trigger12 = to12Hour(trigger24);
    const hourNum = parseInt(state.hour, 10);
    const minNum = parseInt(state.minute, 10);
    const spokenTime = minNum === 0
      ? `${hourNum} o'clock ${state.ampm}`
      : `${hourNum}:${pad2(minNum)} ${state.ampm}`;

    return {
      bus: state.bus,
      destination: dest,
      arrival24,
      trigger24,
      arrival12,
      trigger12,
      spokenTime,
      shortSummary: `Bus to ${dest} scheduled for ${arrival12}.`,
      phrases: [
        'Attention please.',
        `The bus to ${dest}`,
        `scheduled for ${spokenTime}`,
        'will arrive in one minute.',
        'Please be ready.'
      ],
      fullAnnouncement: `Attention please. The bus to ${dest} scheduled for ${spokenTime} will arrive in one minute. Please be ready.`
    };
  }

  // Exact track lookup matching verified 86-track manifest (audio/sd_audio_manifest.csv)
  function getTrackSequence(dest, hour12Str, minStr, ampm) {
    const norm = dest.trim().toLowerCase().replace(/\s+/g, ' ');
    const matched = VERIFIED_DESTINATIONS.find(d => d.name.toLowerCase() === norm);
    const h = parseInt(hour12Str, 10);
    const m = parseInt(minStr, 10);
    const seq = [
      { code: '0001', label: 'Attention please' },
      { code: '0002', label: 'The bus to' },
      matched
        ? { code: matched.track, label: matched.name }
        : { code: 'TTS', label: dest, custom: true },
      { code: '0003', label: 'Scheduled for' },
      { code: String(66 + h).padStart(4, '0'), label: `Hour ${h}` }
    ];

    if (m === 0) {
      seq.push({ code: '0081', label: "O'clock" });
    } else if (m < 10) {
      seq.push({ code: '0082', label: 'Oh' });
      seq.push({ code: String(7 + m).padStart(4, '0'), label: `Min ${m}` });
    } else {
      seq.push({ code: String(7 + m).padStart(4, '0'), label: `Min ${m}` });
    }

    seq.push({ code: ampm === 'PM' ? '0080' : '0079', label: ampm });
    seq.push({ code: '0004', label: 'Arrives in 1 min' });
    seq.push({ code: '0005', label: 'Please be ready' });
    return { seq, hasCustomDest: !matched };
  }

  function clearSyncTimers() {
    state.syncTimers.forEach(id => clearTimeout(id));
    state.syncTimers = [];
  }

  function startSyncAnimation() {
    clearSyncTimers();
    state.syncStep = 0;
    renderSyncPanel();

    const schedule = [
      { delay: 300, step: 1 },  // Wi-Fi
      { delay: 950, step: 2 },  // Firebase
      { delay: 1700, step: 3 }, // Schedule Received
      { delay: 2400, step: 4 }  // Speaker Ready
    ];

    schedule.forEach(item => {
      const id = setTimeout(() => {
        if (!state.active || state.stage !== 2) return;
        state.syncStep = item.step;
        renderSyncPanel();
      }, item.delay);
      state.syncTimers.push(id);
    });
  }

  function stopSpeech() {
    if (state.speechFallbackTimer) {
      clearTimeout(state.speechFallbackTimer);
      state.speechFallbackTimer = null;
    }
    if (state.speechFallbackInterval) {
      clearInterval(state.speechFallbackInterval);
      state.speechFallbackInterval = null;
    }
    if (typeof window !== 'undefined' && 'speechSynthesis' in window) {
      try {
        window.speechSynthesis.cancel();
      } catch (_) {}
    }
    state.activeUtterance = null;
    state.speechState = 'idle';
    state.speechPhraseIdx = -1;
    state.speechUsingFallback = false;
    updateAudioUI();
  }

  function startPhraseHighlightCycle(totalMs) {
    if (state.speechFallbackInterval) clearInterval(state.speechFallbackInterval);
    const phraseCount = 5;
    const stepMs = Math.max(850, Math.floor(totalMs / phraseCount));
    state.speechPhraseIdx = 0;
    updateAudioUI();
    state.speechFallbackInterval = setInterval(() => {
      if (state.speechState !== 'speaking') return;
      if (state.speechPhraseIdx < phraseCount - 1) {
        state.speechPhraseIdx += 1;
        updateAudioUI();
      }
    }, stepMs);
  }

  function runVisualFallbackPlayback(durationMs) {
    state.speechUsingFallback = true;
    state.speechState = 'speaking';
    startPhraseHighlightCycle(durationMs);
    updateAudioUI();

    state.speechFallbackTimer = setTimeout(() => {
      if (state.speechFallbackInterval) {
        clearInterval(state.speechFallbackInterval);
        state.speechFallbackInterval = null;
      }
      state.speechState = 'ended';
      state.speechPhraseIdx = -1;
      updateAudioUI();
    }, durationMs);
  }

  function playAnnouncement() {
    const view = getScheduleView();

    // If paused with speechSynthesis, resume cleanly
    if (state.speechState === 'paused' && !state.speechUsingFallback && 'speechSynthesis' in window) {
      try {
        window.speechSynthesis.resume();
        state.speechState = 'speaking';
        updateAudioUI();
        return;
      } catch (_) {}
    }

    stopSpeech();

    const canSpeak = typeof window !== 'undefined' &&
      'speechSynthesis' in window &&
      typeof window.SpeechSynthesisUtterance !== 'undefined';

    if (!canSpeak) {
      runVisualFallbackPlayback(6800);
      return;
    }

    try {
      const utter = new window.SpeechSynthesisUtterance(view.fullAnnouncement);
      utter.lang = 'en-IN';
      utter.rate = 0.94;
      utter.pitch = 1.0;

      // Prefer an Indian English voice if available, else any English voice
      const voices = window.speechSynthesis.getVoices ? window.speechSynthesis.getVoices() : [];
      const preferred = voices.find(v => /en[-_]IN/i.test(v.lang)) ||
                        voices.find(v => /^en/i.test(v.lang));
      if (preferred) utter.voice = preferred;

      let started = false;
      utter.onstart = () => {
        started = true;
        if (state.activeUtterance !== utter) return;
        state.speechState = 'speaking';
        state.speechUsingFallback = false;
        startPhraseHighlightCycle(7200);
        updateAudioUI();
      };
      utter.onend = () => {
        if (state.activeUtterance !== utter) return;
        if (state.speechFallbackInterval) {
          clearInterval(state.speechFallbackInterval);
          state.speechFallbackInterval = null;
        }
        state.speechState = 'ended';
        state.speechPhraseIdx = -1;
        state.activeUtterance = null;
        updateAudioUI();
      };
      utter.onerror = () => {
        if (state.activeUtterance !== utter) return;
        if (state.speechFallbackInterval) {
          clearInterval(state.speechFallbackInterval);
          state.speechFallbackInterval = null;
        }
        state.activeUtterance = null;
        runVisualFallbackPlayback(6500);
      };

      state.activeUtterance = utter;
      state.speechState = 'speaking';
      state.speechPhraseIdx = 0;
      updateAudioUI();
      window.speechSynthesis.speak(utter);

      // Guard: some headless or muted browsers never fire onstart/onend
      state.speechFallbackTimer = setTimeout(() => {
        if (!started && state.activeUtterance === utter && state.speechState === 'speaking') {
          try { window.speechSynthesis.cancel(); } catch (_) {}
          state.activeUtterance = null;
          runVisualFallbackPlayback(6500);
        }
      }, 1500);
    } catch (_) {
      runVisualFallbackPlayback(6500);
    }
  }

  function pauseAnnouncement() {
    if (state.speechState !== 'speaking') return;
    if (!state.speechUsingFallback && 'speechSynthesis' in window) {
      try {
        window.speechSynthesis.pause();
        state.speechState = 'paused';
        updateAudioUI();
        return;
      } catch (_) {}
    }
    stopSpeech();
  }

  function clearPresentationTimers() {
    if (state.presentationTimer) {
      clearTimeout(state.presentationTimer);
      state.presentationTimer = null;
    }
    if (state.presentationCountdownTimer) {
      clearInterval(state.presentationCountdownTimer);
      state.presentationCountdownTimer = null;
    }
  }

  function scheduleAutoAdvance(durationMs) {
    clearPresentationTimers();
    if (!state.presenting || state.presentationPaused || state.stage >= 5) {
      updatePresentationControls();
      return;
    }

    state.stageDeadlineMs = Date.now() + durationMs;
    state.presentationTimer = setTimeout(() => {
      if (!state.active || !state.presenting || state.presentationPaused) return;
      if (state.stage < 5) {
        goToStage(state.stage + 1, { keepPresenting: true });
      } else {
        stopPresentation();
      }
    }, durationMs);

    state.presentationCountdownTimer = setInterval(() => {
      updatePresentationCountdown();
    }, 250);
    updatePresentationControls();
    updatePresentationCountdown();
  }

  function startPresentation() {
    state.presenting = true;
    state.presentationPaused = false;
    goToStage(1, { keepPresenting: true });
  }

  function togglePresentationPause() {
    if (!state.presenting) return;
    if (state.presentationPaused) {
      state.presentationPaused = false;
      const resumeMs = Math.max(2000, state.remainingMsOnPause || STAGE_DURATION_MS[state.stage] || 15000);
      scheduleAutoAdvance(resumeMs);
    } else {
      state.presentationPaused = true;
      state.remainingMsOnPause = Math.max(0, state.stageDeadlineMs - Date.now());
      clearPresentationTimers();
      updatePresentationControls();
      updatePresentationCountdown();
    }
  }

  function stopPresentation() {
    state.presenting = false;
    state.presentationPaused = false;
    state.remainingMsOnPause = 0;
    clearPresentationTimers();
    updatePresentationControls();
    updatePresentationCountdown();
  }

  function mountShell() {
    if (state.mounted) return;
    const container = document.createElement('div');
    container.id = 'busmate-demo-view';
    container.hidden = true;
    container.className = 'min-h-screen flex flex-col bg-light-background text-light-on-surface font-body antialiased';
    container.setAttribute('aria-label', 'BUSMATE Live Demo Mode');

    container.innerHTML = `
      <!-- Demo Top Bar -->
      <header class="sticky top-0 z-30 border-b border-light-outline-variant bg-light-surface-container-lowest/95 backdrop-blur-sm">
        <div class="max-w-5xl mx-auto px-4 sm:px-6 min-h-14 py-2 flex flex-wrap items-center justify-between gap-2">
          <div class="flex flex-wrap items-center gap-2.5">
            <span class="w-7 h-7 rounded bg-light-primary text-light-on-primary inline-flex items-center justify-center shrink-0">
              <i data-lucide="bus-front" class="w-4 h-4" aria-hidden="true"></i>
            </span>
            <span class="font-headline text-title-md text-light-on-surface tracking-tight">BUSMATE</span>
            <span class="inline-flex items-center gap-1.5 px-2.5 py-0.5 rounded-full border border-amber-300 bg-warning-container text-on-warning-container font-mono text-[11px] font-semibold tracking-wide uppercase">
              <span class="w-1.5 h-1.5 rounded-full bg-warning" aria-hidden="true"></span>
              DEMO MODE — SIMULATED DATA
            </span>
          </div>

          <div class="flex items-center gap-2">
            <button id="demo-start-pres-btn" type="button" class="inline-flex items-center gap-1.5 px-3 py-1.5 rounded bg-light-primary text-light-on-primary hover:opacity-95 font-body text-label-sm transition-opacity duration-state-change whitespace-nowrap">
              <i data-lucide="play" class="w-3.5 h-3.5" aria-hidden="true"></i>
              <span id="demo-start-pres-label">Start Presentation</span>
            </button>
            <button id="demo-exit-btn" type="button" class="inline-flex items-center gap-1.5 px-3 py-1.5 rounded border border-light-outline-variant bg-light-surface-container-lowest text-light-on-surface hover:bg-light-surface-container-low font-body text-label-sm transition-colors duration-state-change whitespace-nowrap">
              <i data-lucide="x" class="w-3.5 h-3.5" aria-hidden="true"></i>
              <span>Exit Demo</span>
            </button>
          </div>
        </div>

        <!-- Stepper & Progress Bar -->
        <div class="border-t border-light-outline-variant bg-light-surface-container-lowest">
          <div class="max-w-5xl mx-auto px-4 sm:px-6 py-2.5 flex flex-col gap-2">
            <nav aria-label="Demo stages" id="demo-stepper" class="flex items-center gap-1 sm:gap-2 overflow-x-auto pb-0.5">
              <!-- Populated by JS -->
            </nav>
            <div class="w-full h-1 bg-light-surface-container rounded-full overflow-hidden" role="progressbar" aria-valuemin="0" aria-valuemax="100" id="demo-progress-track">
              <div id="demo-progress-fill" class="h-full bg-light-primary rounded-full transition-all duration-300 ease-out" style="width: 25%"></div>
            </div>
          </div>
        </div>
      </header>

      <!-- Active Stage Viewport -->
      <main class="flex-1 max-w-5xl w-full mx-auto px-4 sm:px-6 py-6 sm:py-8 flex flex-col gap-5">
        <!-- Active Presentation Status Strip (visible only during Start Presentation) -->
        <div id="demo-pres-strip" hidden class="flex flex-wrap items-center justify-between gap-2 px-3.5 py-2 rounded-md border border-blue-200 bg-light-primary-container/60 text-light-on-primary-container">
          <div class="flex items-center gap-2 text-label-sm font-body">
            <span class="demo-pulse-dot text-light-primary" aria-hidden="true"></span>
            <span id="demo-pres-status-text">Guided Presentation Active</span>
            <span id="demo-pres-countdown" class="font-mono text-mono-sm opacity-80 tabular-nums"></span>
          </div>
          <div class="flex items-center gap-2">
            <button id="demo-pres-pause-btn" type="button" class="px-2.5 py-1 rounded border border-blue-300 bg-white text-light-primary hover:bg-blue-50 font-body text-label-sm">Pause Auto-Advance</button>
            <button id="demo-pres-stop-btn" type="button" class="px-2.5 py-1 rounded border border-blue-200 text-light-on-primary-container hover:bg-blue-100/70 font-body text-label-sm">Stop</button>
          </div>
        </div>

        <section id="demo-stage-container" class="flex-1"></section>
      </main>

      <!-- Bottom Presentation Controls -->
      <footer class="border-t border-light-outline-variant bg-light-surface-container-lowest">
        <div class="max-w-5xl mx-auto px-4 sm:px-6 py-3 flex items-center justify-between gap-3">
          <button id="demo-prev-btn" type="button" class="inline-flex items-center gap-1.5 px-3.5 py-2 rounded border border-light-outline-variant bg-light-surface-container-lowest text-light-on-surface hover:bg-light-surface-container-low disabled:opacity-40 disabled:cursor-not-allowed font-body text-label-lg transition-colors duration-state-change">
            <i data-lucide="chevron-left" class="w-4 h-4" aria-hidden="true"></i>
            <span>Previous</span>
          </button>

          <div class="text-center">
            <span id="demo-stage-counter" class="font-mono text-mono-sm text-light-on-surface-variant tabular-nums">Stage 1 of 4</span>
            <p class="hidden sm:block font-body text-[12px] text-light-on-surface-variant">Local simulation only · No real Firebase writes</p>
          </div>

          <button id="demo-next-btn" type="button" class="inline-flex items-center gap-1.5 px-3.5 py-2 rounded bg-light-primary text-light-on-primary hover:opacity-95 font-body text-label-lg transition-opacity duration-state-change">
            <span id="demo-next-label">Next</span>
            <i data-lucide="chevron-right" class="w-4 h-4" aria-hidden="true"></i>
          </button>
        </div>
      </footer>
    `;

    document.body.appendChild(container);
    state.mounted = true;

    document.getElementById('demo-exit-btn').addEventListener('click', exit);
    document.getElementById('demo-start-pres-btn').addEventListener('click', () => {
      if (state.presenting) {
        stopPresentation();
      } else {
        startPresentation();
      }
    });
    document.getElementById('demo-pres-pause-btn').addEventListener('click', togglePresentationPause);
    document.getElementById('demo-pres-stop-btn').addEventListener('click', stopPresentation);

    document.getElementById('demo-prev-btn').addEventListener('click', () => {
      if (state.stage > 1) {
        goToStage(state.stage - 1, { keepPresenting: false });
      }
    });

    document.getElementById('demo-next-btn').addEventListener('click', () => {
      if (state.stage < 5) {
        goToStage(state.stage + 1, { keepPresenting: false });
      } else {
        goToStage(1, { keepPresenting: false });
      }
    });

    document.getElementById('demo-stepper').addEventListener('click', (e) => {
      const btn = e.target.closest('button[data-stage]');
      if (!btn) return;
      const target = parseInt(btn.dataset.stage, 10);
      if (target >= 1 && target <= 5) {
        goToStage(target, { keepPresenting: false });
      }
    });
  }

  function refreshIcons() {
    if (window.lucide && typeof window.lucide.createIcons === 'function') {
      window.lucide.createIcons();
    }
  }

  function renderStepper() {
    const nav = document.getElementById('demo-stepper');
    if (!nav) return;

    nav.innerHTML = STAGE_META.map(meta => {
      const isCurrent = state.stage === meta.num;
      const isDone = state.stage > meta.num;
      const cls = isCurrent
        ? 'border-light-primary bg-light-primary-container text-light-on-primary-container'
        : isDone
          ? 'border-blue-200 bg-white text-light-primary hover:bg-light-surface-container-low'
          : 'border-light-outline-variant bg-white text-light-on-surface-variant hover:bg-light-surface-container-low';
      const badge = isDone
        ? '<span class="w-4 h-4 rounded-full bg-light-primary text-white inline-flex items-center justify-center text-[10px]">✓</span>'
        : `<span class="w-4 h-4 rounded-full ${isCurrent ? 'bg-light-primary text-white' : 'bg-light-surface-container text-light-on-surface-variant'} inline-flex items-center justify-center font-mono text-[10px]">${meta.num <= 4 ? meta.num : '★'}</span>`;

      return `
        <button type="button" data-stage="${meta.num}" aria-current="${isCurrent ? 'step' : 'false'}" class="inline-flex items-center gap-1.5 px-2.5 py-1.5 rounded-full border font-body text-label-sm whitespace-nowrap transition-colors duration-state-change shrink-0 ${cls}">
          ${badge}
          <span>${meta.short}</span>
        </button>
      `;
    }).join('');

    const pct = state.stage === 5 ? 100 : (state.stage / 4) * 100;
    const fill = document.getElementById('demo-progress-fill');
    const track = document.getElementById('demo-progress-track');
    if (fill) fill.style.width = `${Math.min(100, Math.round(pct))}%`;
    if (track) track.setAttribute('aria-valuenow', String(Math.round(pct)));

    const prevBtn = document.getElementById('demo-prev-btn');
    const nextLabel = document.getElementById('demo-next-label');
    const counter = document.getElementById('demo-stage-counter');
    if (prevBtn) prevBtn.disabled = state.stage <= 1;
    if (nextLabel) nextLabel.textContent = state.stage === 4 ? 'Finish' : state.stage === 5 ? 'Restart' : 'Next';
    if (counter) counter.textContent = state.stage <= 4 ? `Stage ${state.stage} of 4` : 'Summary';
  }

  function updatePresentationControls() {
    const strip = document.getElementById('demo-pres-strip');
    const startBtn = document.getElementById('demo-start-pres-btn');
    const startLabel = document.getElementById('demo-start-pres-label');
    const pauseBtn = document.getElementById('demo-pres-pause-btn');
    const statusText = document.getElementById('demo-pres-status-text');

    if (strip) strip.hidden = !state.presenting;
    if (startLabel) startLabel.textContent = state.presenting ? 'Restart Presentation' : 'Start Presentation';
    if (startBtn) {
      startBtn.setAttribute('aria-pressed', state.presenting ? 'true' : 'false');
    }
    if (pauseBtn) pauseBtn.textContent = state.presentationPaused ? 'Resume Auto-Advance' : 'Pause Auto-Advance';
    if (statusText) {
      statusText.textContent = state.stage === 5
        ? 'Presentation Complete'
        : state.presentationPaused
          ? 'Guided Presentation Paused'
          : `Auto-guiding Stage ${state.stage} of 4`;
    }
  }

  function updatePresentationCountdown() {
    const el = document.getElementById('demo-pres-countdown');
    if (!el) return;
    if (!state.presenting || state.stage >= 5) {
      el.textContent = '';
      return;
    }
    const ms = state.presentationPaused
      ? state.remainingMsOnPause
      : Math.max(0, state.stageDeadlineMs - Date.now());
    el.textContent = `· Next in ${Math.ceil(ms / 1000)}s`;
  }

  function renderStage1(container) {
    const view = getScheduleView();
    const minuteOptions = Array.from({ length: 60 }, (_, i) => {
      const val = pad2(i);
      return `<option value="${val}" ${val === state.minute ? 'selected' : ''}>${val}</option>`;
    }).join('');
    const hourOptions = Array.from({ length: 12 }, (_, i) => {
      const val = pad2(i + 1);
      return `<option value="${val}" ${val === state.hour ? 'selected' : ''}>${val}</option>`;
    }).join('');

    const destChips = VERIFIED_DESTINATIONS.map(d => {
      const active = view.destination.toLowerCase() === d.name.toLowerCase();
      return `<button type="button" data-quick-dest="${escapeHtml(d.name)}" class="px-2.5 py-1 rounded-full border text-label-sm font-body transition-colors duration-state-change ${
        active
          ? 'border-light-primary bg-light-primary text-white'
          : 'border-light-outline-variant bg-white text-light-on-surface-variant hover:bg-light-surface-container-low'
      }">${escapeHtml(d.name)}</button>`;
    }).join('');

    container.innerHTML = `
      <div class="demo-stage-enter flex flex-col gap-5">
        <div class="flex flex-col gap-1">
          <span class="font-mono text-mono-sm text-light-primary uppercase tracking-wider">Stage 01 · Timetable Configuration</span>
          <h1 class="font-headline text-headline-lg text-light-on-surface">Configure a Bus Schedule</h1>
          <p class="font-body text-body-lg text-light-on-surface-variant max-w-2xl">
            In BUSMATE, an administrator schedules bus arrival times once using the web dashboard. Change the destination or arrival time below to update the entire live demo.
          </p>
        </div>

        <div class="grid grid-cols-1 lg:grid-cols-12 gap-5">
          <!-- Interactive Controls -->
          <div class="lg:col-span-6 border border-light-outline-variant rounded-md bg-white p-5 sm:p-6 shadow-sm flex flex-col gap-4">
            <div class="flex items-center justify-between pb-3 border-b border-light-outline-variant">
              <div class="flex items-center gap-2">
                <span class="font-mono text-mono-sm px-2 py-0.5 rounded bg-light-surface-container-low border border-light-outline-variant text-light-on-surface">${escapeHtml(view.bus)}</span>
                <span class="font-body text-label-md text-light-on-surface">Sample Schedule</span>
              </div>
              <span class="inline-flex items-center px-2 py-0.5 rounded-full bg-success-container text-on-success-container font-body text-label-sm">Active (simulated)</span>
            </div>

            <div class="flex flex-col gap-1.5">
              <label for="demo-dest-input" class="font-body text-label-md text-light-on-surface">Destination</label>
              <input id="demo-dest-input" type="text" maxlength="40" value="${escapeHtml(state.destination)}" placeholder="Enter destination" class="rounded border border-light-outline-variant bg-white text-light-on-surface font-body text-body-md px-3 py-2 focus:border-light-primary focus:ring-light-primary">
              <div class="flex flex-wrap gap-1.5 pt-1" id="demo-dest-chips">
                ${destChips}
              </div>
            </div>

            <div class="flex flex-col gap-1.5">
              <span class="font-body text-label-md text-light-on-surface">Scheduled Arrival Time (IST)</span>
              <div class="grid grid-cols-3 gap-2">
                <select id="demo-hour-select" aria-label="Hour" class="rounded border border-light-outline-variant bg-white text-light-on-surface font-mono text-mono-md py-2 px-2.5 focus:border-light-primary focus:ring-light-primary">${hourOptions}</select>
                <select id="demo-min-select" aria-label="Minute" class="rounded border border-light-outline-variant bg-white text-light-on-surface font-mono text-mono-md py-2 px-2.5 focus:border-light-primary focus:ring-light-primary">${minuteOptions}</select>
                <select id="demo-ampm-select" aria-label="AM or PM" class="rounded border border-light-outline-variant bg-white text-light-on-surface font-mono text-mono-md py-2 px-2.5 focus:border-light-primary focus:ring-light-primary">
                  <option value="AM" ${state.ampm === 'AM' ? 'selected' : ''}>AM</option>
                  <option value="PM" ${state.ampm === 'PM' ? 'selected' : ''}>PM</option>
                </select>
              </div>
            </div>

            <p class="text-[12px] text-light-on-surface-variant font-body pt-1 flex items-center gap-1.5">
              <i data-lucide="shield-check" class="w-3.5 h-3.5 text-light-primary shrink-0" aria-hidden="true"></i>
              Stored in browser memory only — nothing is sent to Firebase.
            </p>
          </div>

          <!-- Live Schedule Summary Card -->
          <div class="lg:col-span-6 border border-light-outline-variant rounded-md bg-white p-5 sm:p-6 shadow-sm flex flex-col justify-between gap-5">
            <div class="flex flex-col gap-4">
              <div class="flex items-center justify-between pb-3 border-b border-light-outline-variant">
                <span class="font-body text-label-sm uppercase tracking-wider text-light-primary">Live Preview</span>
                <span class="font-mono text-mono-sm text-light-on-surface-variant">Asia/Kolkata</span>
              </div>

              <dl class="grid grid-cols-2 gap-4">
                <div>
                  <dt class="font-body text-label-sm text-light-on-surface-variant">Bus</dt>
                  <dd class="font-mono text-title-lg text-light-on-surface mt-0.5">${escapeHtml(view.bus)}</dd>
                </div>
                <div>
                  <dt class="font-body text-label-sm text-light-on-surface-variant">Destination</dt>
                  <dd id="demo-s1-dest" class="font-headline text-title-lg text-light-on-surface mt-0.5 break-words">${escapeHtml(view.destination)}</dd>
                </div>
                <div>
                  <dt class="font-body text-label-sm text-light-on-surface-variant">Scheduled Time</dt>
                  <dd id="demo-s1-arrival" class="font-mono text-title-lg text-light-on-surface tabular-nums mt-0.5">${escapeHtml(view.arrival12)}</dd>
                </div>
                <div>
                  <dt class="font-body text-label-sm text-light-on-surface-variant">Voice Trigger (-1 min)</dt>
                  <dd id="demo-s1-trigger" class="font-mono text-title-lg text-light-primary tabular-nums mt-0.5">${escapeHtml(view.trigger12)}</dd>
                </div>
              </dl>
            </div>

            <div class="rounded-md border border-light-outline-variant bg-light-surface-container-low p-4">
              <p class="font-body text-label-sm text-light-on-surface-variant uppercase tracking-wide">Announcement</p>
              <p id="demo-s1-announcement" class="font-body text-body-lg font-semibold text-light-on-surface mt-1">${escapeHtml(view.shortSummary)}</p>
              <p class="font-body text-[12px] text-light-on-surface-variant mt-2">
                Timetable-driven reminder (not GPS tracking). Operates ${escapeHtml(state.operatingDays)}.
              </p>
            </div>
          </div>
        </div>
      </div>
    `;

    const refreshPreview = () => {
      const v = getScheduleView();
      const destEl = document.getElementById('demo-s1-dest');
      const arrEl = document.getElementById('demo-s1-arrival');
      const trgEl = document.getElementById('demo-s1-trigger');
      const annEl = document.getElementById('demo-s1-announcement');
      if (destEl) destEl.textContent = v.destination;
      if (arrEl) arrEl.textContent = v.arrival12;
      if (trgEl) trgEl.textContent = v.trigger12;
      if (annEl) annEl.textContent = v.shortSummary;

      document.querySelectorAll('#demo-dest-chips button[data-quick-dest]').forEach(btn => {
        const isActive = v.destination.toLowerCase() === btn.dataset.quickDest.toLowerCase();
        btn.className = `px-2.5 py-1 rounded-full border text-label-sm font-body transition-colors duration-state-change ${
          isActive
            ? 'border-light-primary bg-light-primary text-white'
            : 'border-light-outline-variant bg-white text-light-on-surface-variant hover:bg-light-surface-container-low'
        }`;
      });
    };

    document.getElementById('demo-dest-input').addEventListener('input', (e) => {
      state.destination = e.target.value;
      refreshPreview();
    });
    document.getElementById('demo-dest-chips').addEventListener('click', (e) => {
      const btn = e.target.closest('button[data-quick-dest]');
      if (!btn) return;
      state.destination = btn.dataset.quickDest;
      document.getElementById('demo-dest-input').value = state.destination;
      refreshPreview();
    });
    document.getElementById('demo-hour-select').addEventListener('change', (e) => {
      state.hour = e.target.value;
      refreshPreview();
    });
    document.getElementById('demo-min-select').addEventListener('change', (e) => {
      state.minute = e.target.value;
      refreshPreview();
    });
    document.getElementById('demo-ampm-select').addEventListener('change', (e) => {
      state.ampm = e.target.value;
      refreshPreview();
    });
  }

  function renderStage2(container) {
    const view = getScheduleView();
    container.innerHTML = `
      <div class="demo-stage-enter flex flex-col gap-5">
        <div class="flex flex-wrap items-end justify-between gap-3">
          <div class="flex flex-col gap-1">
            <span class="font-mono text-mono-sm text-light-primary uppercase tracking-wider">Stage 02 · Cloud to Hardware Sync</span>
            <h1 class="font-headline text-headline-lg text-light-on-surface">ESP32 Connection &amp; Sync</h1>
            <p class="font-body text-body-lg text-light-on-surface-variant max-w-2xl">
              The ESP32 polls Firebase Realtime Database every 15 seconds, syncs time via NTP (<code>Asia/Kolkata</code>), and caches the schedule locally in NVS memory.
            </p>
          </div>
          <button id="demo-replay-sync-btn" type="button" class="inline-flex items-center gap-1.5 px-3 py-1.5 rounded border border-light-outline-variant bg-white text-light-on-surface hover:bg-light-surface-container-low font-body text-label-sm">
            <i data-lucide="rotate-cw" class="w-3.5 h-3.5" aria-hidden="true"></i>
            <span>Replay Sync</span>
          </button>
        </div>

        <!-- Animated Signal Flow Diagram -->
        <div class="border border-light-outline-variant rounded-md bg-white p-5 sm:p-6 shadow-sm">
          <div class="flex flex-col md:flex-row md:items-center justify-between gap-2 md:gap-3" id="demo-flow-diagram">
            <!-- Node 1: Dashboard -->
            <div class="flex-1 rounded-md border border-light-outline-variant bg-light-surface-container-low p-3.5 text-center">
              <div class="w-8 h-8 mx-auto rounded bg-white border border-light-outline-variant text-light-primary flex items-center justify-center mb-1.5">
                <i data-lucide="layout-dashboard" class="w-4 h-4" aria-hidden="true"></i>
              </div>
              <p class="font-headline text-label-lg text-light-on-surface">Web Dashboard</p>
              <p class="font-mono text-[11px] text-light-on-surface-variant mt-0.5">${escapeHtml(view.bus)} · ${escapeHtml(view.arrival12)}</p>
            </div>

            <div class="hidden md:block w-10 lg:w-14 shrink-0">
              <div id="demo-conn-1-h" class="demo-connector-h"><span class="demo-packet"></span></div>
            </div>
            <div class="md:hidden">
              <div id="demo-conn-1-v" class="demo-connector-v"><span class="demo-packet"></span></div>
            </div>

            <!-- Node 2: Firebase Cloud -->
            <div class="flex-1 rounded-md border border-light-outline-variant bg-light-surface-container-low p-3.5 text-center transition-colors duration-200" id="demo-node-cloud">
              <div class="w-8 h-8 mx-auto rounded bg-white border border-light-outline-variant text-light-primary flex items-center justify-center mb-1.5">
                <i data-lucide="cloud" class="w-4 h-4" aria-hidden="true"></i>
              </div>
              <p class="font-headline text-label-lg text-light-on-surface">Firebase Cloud</p>
              <p class="font-mono text-[11px] text-light-on-surface-variant mt-0.5">asia-southeast1 (sim.)</p>
            </div>

            <div class="hidden md:block w-10 lg:w-14 shrink-0">
              <div id="demo-conn-2-h" class="demo-connector-h"><span class="demo-packet"></span></div>
            </div>
            <div class="md:hidden">
              <div id="demo-conn-2-v" class="demo-connector-v"><span class="demo-packet"></span></div>
            </div>

            <!-- Node 3: ESP32 -->
            <div class="flex-1 rounded-md border border-light-outline-variant bg-light-surface-container-low p-3.5 text-center transition-colors duration-200" id="demo-node-esp">
              <div class="w-8 h-8 mx-auto rounded bg-white border border-light-outline-variant text-light-primary flex items-center justify-center mb-1.5">
                <i data-lucide="cpu" class="w-4 h-4" aria-hidden="true"></i>
              </div>
              <p class="font-headline text-label-lg text-light-on-surface">ESP32 DevKit V1</p>
              <p class="font-mono text-[11px] text-light-on-surface-variant mt-0.5">NTP IST · NVS Cache</p>
            </div>

            <div class="hidden md:block w-10 lg:w-14 shrink-0">
              <div id="demo-conn-3-h" class="demo-connector-h"><span class="demo-packet"></span></div>
            </div>
            <div class="md:hidden">
              <div id="demo-conn-3-v" class="demo-connector-v"><span class="demo-packet"></span></div>
            </div>

            <!-- Node 4: Speaker -->
            <div class="flex-1 rounded-md border border-light-outline-variant bg-light-surface-container-low p-3.5 text-center transition-colors duration-200" id="demo-node-spk">
              <div class="w-8 h-8 mx-auto rounded bg-white border border-light-outline-variant text-light-primary flex items-center justify-center mb-1.5">
                <i data-lucide="volume-2" class="w-4 h-4" aria-hidden="true"></i>
              </div>
              <p class="font-headline text-label-lg text-light-on-surface">MP3 Speaker</p>
              <p class="font-mono text-[11px] text-light-on-surface-variant mt-0.5">MP3-TF-16P · 8Ω 3W</p>
            </div>
          </div>
        </div>

        <!-- Status Panel & Simulated Log -->
        <div class="grid grid-cols-1 lg:grid-cols-12 gap-5">
          <div class="lg:col-span-6 border border-light-outline-variant rounded-md bg-white p-5 shadow-sm">
            <h2 class="font-headline text-title-md text-light-on-surface pb-3 border-b border-light-outline-variant">ESP32 Device Status (Simulated)</h2>
            <ul id="demo-sync-list" class="divide-y divide-light-outline-variant mt-1">
              <!-- Populated by renderSyncPanel() -->
            </ul>
          </div>

          <div class="lg:col-span-6 border border-light-outline-variant rounded-md bg-light-on-surface text-slate-100 p-5 shadow-sm flex flex-col gap-3">
            <div class="flex items-center justify-between border-b border-slate-700 pb-2.5">
              <span class="font-mono text-[12px] text-slate-300">Simulated Serial Monitor (115200 baud)</span>
              <span class="font-mono text-[11px] text-blue-300">DEMO</span>
            </div>
            <pre id="demo-sync-log" class="font-mono text-[12px] leading-relaxed text-slate-200 whitespace-pre-wrap break-words min-h-[120px]"></pre>
          </div>
        </div>
      </div>
    `;

    document.getElementById('demo-replay-sync-btn').addEventListener('click', startSyncAnimation);
    startSyncAnimation();
  }

  function renderSyncPanel() {
    const list = document.getElementById('demo-sync-list');
    const log = document.getElementById('demo-sync-log');
    if (!list || !log) return;

    const view = getScheduleView();
    const s = state.syncStep;

    const rows = [
      { key: 'Wi-Fi', okText: 'Connected (simulated)', pending: 'Connecting...', meta: '2.4 GHz station · -58 dBm', done: s >= 1 },
      { key: 'Firebase', okText: 'Connected (simulated)', pending: 'Authenticating...', meta: 'RTDB REST · asia-southeast1', done: s >= 2 },
      { key: 'Schedule', okText: 'Received', pending: 'Waiting for payload...', meta: `${view.bus} → ${view.destination} @ ${view.arrival12}`, done: s >= 3 },
      { key: 'Speaker', okText: 'Ready (simulated)', pending: 'Initializing UART2...', meta: 'MP3-TF-16P V3.0 · 86-track manifest', done: s >= 4 }
    ];

    list.innerHTML = rows.map(r => `
      <li class="demo-status-row ${r.done ? 'is-active' : ''} py-3 flex items-center justify-between gap-3">
        <div>
          <p class="font-body text-label-lg text-light-on-surface">${r.key}</p>
          <p class="font-mono text-[11px] text-light-on-surface-variant">${escapeHtml(r.meta)}</p>
        </div>
        <span class="inline-flex items-center gap-1.5 px-2.5 py-1 rounded-full font-body text-label-sm whitespace-nowrap ${
          r.done
            ? 'bg-success-container text-on-success-container'
            : 'bg-light-surface-container text-light-on-surface-variant'
        }">
          <span class="w-1.5 h-1.5 rounded-full ${r.done ? 'bg-success' : 'bg-slate-400'}" aria-hidden="true"></span>
          ${r.done ? r.okText : r.pending}
        </span>
      </li>
    `).join('');

    const setConn = (num, mode) => {
      ['h', 'v'].forEach(dir => {
        const el = document.getElementById(`demo-conn-${num}-${dir}`);
        if (!el) return;
        el.classList.remove('is-active', 'is-done');
        if (mode === 'active') el.classList.add('is-active');
        else if (mode === 'done') el.classList.add('is-done');
      });
    };

    setConn(1, s >= 2 ? 'done' : s === 1 ? 'active' : 'idle');
    setConn(2, s >= 3 ? 'done' : s === 2 ? 'active' : 'idle');
    setConn(3, s >= 4 ? 'done' : s === 3 ? 'active' : 'idle');

    const lines = ['[SIM] Booting BUSMATE ESP32 demo node...'];
    if (s >= 1) lines.push('[WIFI] Connected (simulated), NTP synced IST-5:30.');
    if (s >= 2) lines.push('[FB]   Connected (simulated) to /busReminder/schedules.');
    if (s >= 3) lines.push(`[SCHED] Received ${view.bus} -> ${view.destination} (arrival ${view.arrival12}, armed ${view.trigger12}).`);
    if (s >= 4) lines.push('[AUDIO] MP3-TF-16P ready (simulated). Global-index mode 0x03.');
    log.textContent = lines.join('\n');

    const nodeHighlights = [
      { id: 'demo-node-cloud', on: s >= 2 },
      { id: 'demo-node-esp', on: s >= 3 },
      { id: 'demo-node-spk', on: s >= 4 }
    ];
    nodeHighlights.forEach(n => {
      const el = document.getElementById(n.id);
      if (!el) return;
      el.classList.toggle('border-light-primary', n.on);
      el.classList.toggle('bg-blue-50/40', n.on);
    });
  }

  function renderStage3(container) {
    const view = getScheduleView();
    const { seq, hasCustomDest } = getTrackSequence(view.destination, state.hour, state.minute, state.ampm);

    const bars = Array.from({ length: 18 }, (_, i) => {
      const dur = (0.68 + ((i * 19) % 7) * 0.08).toFixed(2);
      const delay = ((i % 6) * 0.09).toFixed(2);
      return `<span class="demo-wave-bar" style="--wave-dur:${dur}s;--wave-delay:${delay}s" aria-hidden="true"></span>`;
    }).join('');

    const phraseSpans = view.phrases.map((p, idx) =>
      `<span data-phrase-idx="${idx}" class="inline-block rounded px-1 py-0.5 transition-colors duration-150">${escapeHtml(p)}</span>`
    ).join(' ');

    const trackPills = seq.map(t => `
      <div class="px-2 py-1 rounded border ${t.custom ? 'border-amber-300 bg-warning-container text-on-warning-container' : 'border-light-outline-variant bg-light-surface-container-low text-light-on-surface'} text-center">
        <div class="font-mono text-[11px] font-semibold">${escapeHtml(t.code)}</div>
        <div class="font-body text-[10px] text-light-on-surface-variant whitespace-nowrap">${escapeHtml(t.label)}</div>
      </div>
    `).join('<span class="text-slate-400 self-center text-xs" aria-hidden="true">→</span>');

    container.innerHTML = `
      <div class="demo-stage-enter flex flex-col gap-5">
        <div class="flex flex-col gap-1">
          <span class="font-mono text-mono-sm text-light-primary uppercase tracking-wider">Stage 03 · Automatic Audio Output</span>
          <h1 class="font-headline text-headline-lg text-light-on-surface">Voice Announcement Playback</h1>
          <p class="font-body text-body-lg text-light-on-surface-variant max-w-2xl">
            Exactly one minute before arrival (${escapeHtml(view.trigger12)} IST), BUSMATE plays the assembled voice announcement through the roadside speaker.
          </p>
        </div>

        <div class="border border-light-outline-variant rounded-md bg-white p-5 sm:p-6 shadow-sm flex flex-col gap-5">
          <div class="flex flex-wrap items-center justify-between gap-2 pb-3 border-b border-light-outline-variant">
            <div class="flex items-center gap-2">
              <i data-lucide="volume-2" class="w-4 h-4 text-light-primary" aria-hidden="true"></i>
              <span class="font-headline text-title-md text-light-on-surface">Simulated Voice Playback</span>
            </div>
            <span id="demo-audio-state-pill" class="inline-flex items-center gap-1.5 px-2.5 py-0.5 rounded-full bg-light-surface-container text-light-on-surface-variant font-body text-label-sm">
              Ready
            </span>
          </div>

          <!-- Animated Speaker Visualiser -->
          <div class="rounded-md border border-light-outline-variant bg-light-surface-container-low px-4 py-6 flex flex-col items-center gap-4">
            <div id="demo-visualizer" class="demo-visualizer flex items-center justify-center gap-1.5 h-10" aria-hidden="true">
              ${bars}
            </div>
            <p id="demo-audio-caption" class="font-body text-[12px] text-light-on-surface-variant text-center">
              Simulated voice playback using your browser's text-to-speech engine (not the physical ESP32 speaker).
            </p>
          </div>

          <!-- Visible Announcement Transcript -->
          <div class="rounded-md border border-light-outline-variant bg-white p-4">
            <p class="font-body text-label-sm text-light-on-surface-variant uppercase tracking-wide mb-1.5">Announcement Transcript</p>
            <p id="demo-transcript" class="font-headline text-title-lg text-light-on-surface leading-relaxed">
              &ldquo;${phraseSpans}&rdquo;
            </p>
          </div>

          <!-- Playback Controls -->
          <div class="flex flex-wrap items-center gap-2.5">
            <button id="demo-play-btn" type="button" class="inline-flex items-center gap-1.5 px-4 py-2 rounded bg-light-primary text-light-on-primary hover:opacity-95 font-body text-label-lg transition-opacity duration-state-change">
              <i data-lucide="play" class="w-4 h-4" aria-hidden="true"></i>
              <span id="demo-play-label">Play Announcement</span>
            </button>
            <button id="demo-pause-btn" type="button" class="inline-flex items-center gap-1.5 px-3.5 py-2 rounded border border-light-outline-variant bg-white text-light-on-surface hover:bg-light-surface-container-low font-body text-label-lg">
              <i data-lucide="pause" class="w-4 h-4" aria-hidden="true"></i>
              <span>Pause / Stop</span>
            </button>
            <button id="demo-replay-btn" type="button" class="inline-flex items-center gap-1.5 px-3.5 py-2 rounded border border-light-outline-variant bg-white text-light-on-surface hover:bg-light-surface-container-low font-body text-label-lg">
              <i data-lucide="rotate-ccw" class="w-4 h-4" aria-hidden="true"></i>
              <span>Replay</span>
            </button>
          </div>

          <!-- Modular SD Manifest Strip -->
          <div class="pt-3 border-t border-light-outline-variant">
            <div class="flex flex-wrap items-center justify-between gap-2 mb-2.5">
              <span class="font-body text-label-sm text-light-on-surface-variant">Hardware Playback Sequence (Verified 86-Track Manifest)</span>
              <span class="font-mono text-[11px] text-light-on-surface-variant">Global Index 0x03</span>
            </div>
            <div class="flex flex-wrap items-center gap-1.5">
              ${trackPills}
            </div>
            ${hasCustomDest ? '<p class="text-[12px] text-on-warning-container bg-warning-container rounded px-2.5 py-1.5 mt-2.5 font-body">Note: This custom destination is spoken using demo TTS. On hardware, add an MP3 clip to the 86-track manifest before announcing it.</p>' : ''}
          </div>
        </div>
      </div>
    `;

    document.getElementById('demo-play-btn').addEventListener('click', playAnnouncement);
    document.getElementById('demo-pause-btn').addEventListener('click', () => {
      if (state.speechState === 'speaking') pauseAnnouncement();
      else stopSpeech();
    });
    document.getElementById('demo-replay-btn').addEventListener('click', () => {
      stopSpeech();
      playAnnouncement();
    });

    updateAudioUI();
  }

  function updateAudioUI() {
    const viz = document.getElementById('demo-visualizer');
    const pill = document.getElementById('demo-audio-state-pill');
    const playLabel = document.getElementById('demo-play-label');
    const caption = document.getElementById('demo-audio-caption');

    if (viz) {
      viz.classList.remove('is-speaking', 'is-paused');
      if (state.speechState === 'speaking') viz.classList.add('is-speaking');
      else if (state.speechState === 'paused') viz.classList.add('is-paused');
    }

    if (pill) {
      if (state.speechState === 'speaking') {
        pill.className = 'inline-flex items-center gap-1.5 px-2.5 py-0.5 rounded-full bg-light-primary-container text-light-on-primary-container font-body text-label-sm';
        pill.textContent = 'Playing (simulated)';
      } else if (state.speechState === 'paused') {
        pill.className = 'inline-flex items-center gap-1.5 px-2.5 py-0.5 rounded-full bg-warning-container text-on-warning-container font-body text-label-sm';
        pill.textContent = 'Paused';
      } else if (state.speechState === 'ended') {
        pill.className = 'inline-flex items-center gap-1.5 px-2.5 py-0.5 rounded-full bg-success-container text-on-success-container font-body text-label-sm';
        pill.textContent = 'Completed';
      } else {
        pill.className = 'inline-flex items-center gap-1.5 px-2.5 py-0.5 rounded-full bg-light-surface-container text-light-on-surface-variant font-body text-label-sm';
        pill.textContent = 'Ready';
      }
    }

    if (playLabel) {
      playLabel.textContent = state.speechState === 'paused' ? 'Resume' : 'Play Announcement';
    }

    if (caption) {
      caption.textContent = state.speechUsingFallback
        ? 'Browser speech synthesis unavailable — showing simulated visual playback (not the physical ESP32 speaker).'
        : "Simulated voice playback using your browser's text-to-speech engine (not the physical ESP32 speaker).";
    }

    document.querySelectorAll('#demo-transcript [data-phrase-idx]').forEach(el => {
      const idx = parseInt(el.dataset.phraseIdx, 10);
      const isLit = state.speechState === 'speaking' && idx === state.speechPhraseIdx;
      el.classList.toggle('bg-light-primary-container', isLit);
      el.classList.toggle('text-light-on-primary-container', isLit);
    });
  }

  function renderStage4(container) {
    const view = getScheduleView();
    state.notifKey += 1;

    container.innerHTML = `
      <div class="demo-stage-enter flex flex-col gap-5">
        <div class="flex flex-wrap items-end justify-between gap-3">
          <div class="flex flex-col gap-1">
            <span class="font-mono text-mono-sm text-light-primary uppercase tracking-wider">Stage 04 · Commuter Experience</span>
            <h1 class="font-headline text-headline-lg text-light-on-surface">Passenger Notification</h1>
            <p class="font-body text-body-lg text-light-on-surface-variant max-w-2xl">
              Hearing the announcement one minute early gives commuters at the bus stop clear, calm preparation time before the scheduled bus arrives.
            </p>
          </div>
          <button id="demo-replay-notif-btn" type="button" class="inline-flex items-center gap-1.5 px-3 py-1.5 rounded border border-light-outline-variant bg-white text-light-on-surface hover:bg-light-surface-container-low font-body text-label-sm">
            <i data-lucide="bell-ring" class="w-3.5 h-3.5" aria-hidden="true"></i>
            <span>Replay Notification</span>
          </button>
        </div>

        <div class="grid grid-cols-1 lg:grid-cols-12 gap-5 items-center">
          <!-- Simulated Passenger Notification Card -->
          <div class="lg:col-span-7">
            <div id="demo-notif-card" class="demo-notif-card is-revealed border border-light-outline-variant rounded-xl bg-white shadow-md overflow-hidden">
              <div class="bg-light-on-surface text-white px-5 py-3 flex items-center justify-between gap-2">
                <div class="flex items-center gap-2">
                  <span class="demo-pulse-dot text-blue-300" aria-hidden="true"></span>
                  <span class="font-mono text-[12px] tracking-wide uppercase">Simulated Stop Alert</span>
                </div>
                <span class="font-mono text-[12px] text-slate-300 tabular-nums">${escapeHtml(view.trigger12)} IST</span>
              </div>

              <div class="p-6 flex flex-col gap-4">
                <div class="flex items-start gap-3.5">
                  <span class="w-11 h-11 rounded-lg bg-light-primary text-white flex items-center justify-center shrink-0">
                    <i data-lucide="bus-front" class="w-5 h-5" aria-hidden="true"></i>
                  </span>
                  <div class="flex flex-col gap-1 min-w-0">
                    <p class="font-headline text-headline-md text-light-on-surface break-words">${escapeHtml(view.bus)} — ${escapeHtml(view.destination)}</p>
                    <p class="font-body text-body-lg text-light-on-surface">Your bus is scheduled for <strong class="font-mono">${escapeHtml(view.arrival12)}</strong>.</p>
                    <p class="font-body text-body-md text-light-on-surface-variant">Please be ready. The bus will arrive in one minute.</p>
                  </div>
                </div>

                <!-- 1-Minute Lead Time Bar -->
                <div class="pt-3 border-t border-light-outline-variant">
                  <div class="flex items-center justify-between font-mono text-[11px] text-light-on-surface-variant mb-1.5 tabular-nums">
                    <span>Alert ${escapeHtml(view.trigger12)}</span>
                    <span>1 min window</span>
                    <span>Arrival ${escapeHtml(view.arrival12)}</span>
                  </div>
                  <div class="w-full h-2 rounded-full bg-light-surface-container overflow-hidden">
                    <div id="demo-countdown-fill" class="demo-countdown-fill is-running h-full bg-light-primary rounded-full"></div>
                  </div>
                </div>
              </div>
            </div>
          </div>

          <!-- Context / Key Points -->
          <div class="lg:col-span-5 flex flex-col gap-3">
            <div class="border border-light-outline-variant rounded-md bg-white p-4 flex items-start gap-3">
              <i data-lucide="clock" class="w-4 h-4 text-light-primary mt-0.5 shrink-0" aria-hidden="true"></i>
              <div>
                <p class="font-body text-label-lg text-light-on-surface">Predictable 1-minute lead</p>
                <p class="font-body text-body-md text-light-on-surface-variant mt-0.5">Driven by the configured timetable in <code>Asia/Kolkata</code> IST, never dependent on GPS trackers inside buses.</p>
              </div>
            </div>
            <div class="border border-light-outline-variant rounded-md bg-white p-4 flex items-start gap-3">
              <i data-lucide="accessibility" class="w-4 h-4 text-light-primary mt-0.5 shrink-0" aria-hidden="true"></i>
              <div>
                <p class="font-body text-label-lg text-light-on-surface">Accessible voice guidance</p>
                <p class="font-body text-body-md text-light-on-surface-variant mt-0.5">Helps commuters with visual impairments or busy waiting passengers stay informed hands-free.</p>
              </div>
            </div>
            <div class="border border-light-outline-variant rounded-md bg-white p-4 flex items-start gap-3">
              <i data-lucide="wifi-off" class="w-4 h-4 text-light-primary mt-0.5 shrink-0" aria-hidden="true"></i>
              <div>
                <p class="font-body text-label-lg text-light-on-surface">Offline-resilient delivery</p>
                <p class="font-body text-body-md text-light-on-surface-variant mt-0.5">Even if Wi-Fi drops temporarily, the ESP32 keeps firing cached schedules with duplicate protection.</p>
              </div>
            </div>
          </div>
        </div>
      </div>
    `;

    document.getElementById('demo-replay-notif-btn').addEventListener('click', () => {
      const card = document.getElementById('demo-notif-card');
      const fill = document.getElementById('demo-countdown-fill');
      if (card) {
        card.classList.remove('is-revealed');
        void card.offsetWidth;
        card.classList.add('is-revealed');
      }
      if (fill) {
        fill.classList.remove('is-running');
        void fill.offsetWidth;
        fill.classList.add('is-running');
      }
    });
  }

  function renderSummaryScreen(container) {
    const view = getScheduleView();
    container.innerHTML = `
      <div class="demo-stage-enter border border-light-outline-variant rounded-xl bg-white p-6 sm:p-10 shadow-sm text-center flex flex-col items-center gap-6">
        <div class="w-12 h-12 rounded-lg bg-light-primary text-white inline-flex items-center justify-center">
          <i data-lucide="bus-front" class="w-6 h-6" aria-hidden="true"></i>
        </div>

        <div class="flex flex-col gap-2 max-w-2xl">
          <span class="font-mono text-mono-sm text-light-primary uppercase tracking-wider">End of Simulated Demonstration</span>
          <h1 class="font-headline text-display-lg-mobile sm:text-display-lg text-light-on-surface">
            BUSMATE — Smart Bus Stop Voice Reminder System
          </h1>
          <p class="font-body text-body-lg text-light-on-surface-variant">
            A complete, low-cost, timetable-driven bus announcement platform combining an ESP32 DevKit V1, MP3-TF-16P audio module, Firebase Realtime Database, and a mobile-responsive admin dashboard.
          </p>
        </div>

        <div class="w-full max-w-3xl grid grid-cols-2 md:grid-cols-4 gap-3 text-left">
          <div class="rounded-md border border-light-outline-variant bg-light-surface-container-low p-3.5">
            <span class="font-mono text-[11px] text-light-primary">01</span>
            <p class="font-headline text-label-lg text-light-on-surface mt-0.5">Configure</p>
            <p class="font-body text-[12px] text-light-on-surface-variant mt-0.5">${escapeHtml(view.bus)} → ${escapeHtml(view.destination)}</p>
          </div>
          <div class="rounded-md border border-light-outline-variant bg-light-surface-container-low p-3.5">
            <span class="font-mono text-[11px] text-light-primary">02</span>
            <p class="font-headline text-label-lg text-light-on-surface mt-0.5">Sync</p>
            <p class="font-body text-[12px] text-light-on-surface-variant mt-0.5">Firebase RTDB → ESP32</p>
          </div>
          <div class="rounded-md border border-light-outline-variant bg-light-surface-container-low p-3.5">
            <span class="font-mono text-[11px] text-light-primary">03</span>
            <p class="font-headline text-label-lg text-light-on-surface mt-0.5">Announce</p>
            <p class="font-body text-[12px] text-light-on-surface-variant mt-0.5">86-track voice at ${escapeHtml(view.trigger12)}</p>
          </div>
          <div class="rounded-md border border-light-outline-variant bg-light-surface-container-low p-3.5">
            <span class="font-mono text-[11px] text-light-primary">04</span>
            <p class="font-headline text-label-lg text-light-on-surface mt-0.5">Prepare</p>
            <p class="font-body text-[12px] text-light-on-surface-variant mt-0.5">1 min lead before ${escapeHtml(view.arrival12)}</p>
          </div>
        </div>

        <div class="flex flex-wrap items-center justify-center gap-3 pt-2">
          <button id="demo-summary-restart-btn" type="button" class="inline-flex items-center gap-1.5 px-4 py-2 rounded bg-light-primary text-light-on-primary hover:opacity-95 font-body text-label-lg">
            <i data-lucide="rotate-ccw" class="w-4 h-4" aria-hidden="true"></i>
            <span>Restart Demo</span>
          </button>
          <button id="demo-summary-present-btn" type="button" class="inline-flex items-center gap-1.5 px-4 py-2 rounded border border-light-outline-variant bg-white text-light-on-surface hover:bg-light-surface-container-low font-body text-label-lg">
            <i data-lucide="play" class="w-4 h-4" aria-hidden="true"></i>
            <span>Run Guided Presentation</span>
          </button>
          <button id="demo-summary-exit-btn" type="button" class="inline-flex items-center gap-1.5 px-4 py-2 rounded border border-light-outline-variant bg-white text-light-on-surface hover:bg-light-surface-container-low font-body text-label-lg">
            <span>Exit Demo</span>
          </button>
        </div>
      </div>
    `;

    document.getElementById('demo-summary-restart-btn').addEventListener('click', () => goToStage(1, { keepPresenting: false }));
    document.getElementById('demo-summary-present-btn').addEventListener('click', startPresentation);
    document.getElementById('demo-summary-exit-btn').addEventListener('click', exit);
  }

  function goToStage(num, opts) {
    const keepPresenting = Boolean(opts && opts.keepPresenting);
    stopSpeech();
    clearSyncTimers();

    if (!keepPresenting && state.presenting) {
      stopPresentation();
    }

    state.stage = num;
    renderStepper();
    updatePresentationControls();

    const container = document.getElementById('demo-stage-container');
    if (!container) return;

    if (num === 1) renderStage1(container);
    else if (num === 2) renderStage2(container);
    else if (num === 3) renderStage3(container);
    else if (num === 4) renderStage4(container);
    else renderSummaryScreen(container);

    refreshIcons();
    window.scrollTo({ top: 0, behavior: 'smooth' });

    if (state.presenting && !state.presentationPaused && num <= 4) {
      scheduleAutoAdvance(STAGE_DURATION_MS[num] || 20000);
      // During guided presentation, automatically trigger simulated voice playback on Stage 3
      if (num === 3) {
        setTimeout(() => {
          if (state.active && state.stage === 3 && state.presenting && !state.presentationPaused) {
            playAnnouncement();
          }
        }, 700);
      }
    } else if (num === 5 && state.presenting) {
      clearPresentationTimers();
      updatePresentationCountdown();
      updatePresentationControls();
    }
  }

  function open() {
    mountShell();
    state.savedScrollY = window.scrollY || 0;
    state.active = true;

    const appShell = document.getElementById('app-shell');
    const authModal = document.getElementById('auth-modal');
    const busModal = document.getElementById('bus-modal');
    if (authModal && authModal.open) authModal.close();
    if (busModal && busModal.open) busModal.close();
    if (appShell) appShell.hidden = true;

    const demoView = document.getElementById('busmate-demo-view');
    if (demoView) demoView.hidden = false;

    // Reset sample values only if empty
    if (!state.destination || !state.destination.trim()) {
      state.destination = 'Yelahanka';
    }

    goToStage(1, { keepPresenting: false });
  }

  function exit() {
    stopSpeech();
    clearSyncTimers();
    stopPresentation();
    state.active = false;

    const demoView = document.getElementById('busmate-demo-view');
    const appShell = document.getElementById('app-shell');
    if (demoView) demoView.hidden = true;
    if (appShell) appShell.hidden = false;

    refreshIcons();
    window.scrollTo({ top: state.savedScrollY || 0, behavior: 'auto' });
  }

  window.BusMateDemo = { open, exit, startPresentation };

  document.addEventListener('DOMContentLoaded', () => {
    document.querySelectorAll('[data-open-demo]').forEach(btn => {
      btn.addEventListener('click', () => open());
    });
  });
})();
