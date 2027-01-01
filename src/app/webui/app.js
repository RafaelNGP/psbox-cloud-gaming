let isInitializing = true;

// --- SmartGlass Per-Session Pairing Token (QR 1-click + manual PIN fallback) ---
const PSBOX_TOKEN_KEY = 'psbox_sg_token_' + (typeof location !== 'undefined' ? location.host : 'local');
let psboxSessionToken = '';
let psboxTokenFromQuery = false;
let psboxAuthReady = false;
let pairingModalOpen = false;

function normalizePairingToken(raw) {
  return String(raw || '').replace(/[\s-]+/g, '').toUpperCase();
}

function safeExternalUrl(raw, allowRelative) {
  if (!raw || typeof raw !== 'string') return '';
  const s = raw.trim();
  if (!s) return '';
  if (allowRelative && s.startsWith('/') && !s.startsWith('//') && !s.startsWith('/\\')) return s;
  try {
    const u = new URL(s);
    if (u.protocol === 'https:') return u.href;
  } catch (_) {}
  return '';
}

function normalizeUiLanguage(raw) {
  const c = String(raw || '').trim().toLowerCase().replace(/_/g, '-');
  if (c === 'en' || c === 'en-us' || c === 'en-gb') return 'en';
  if (c === 'pt' || c === 'pt-br' || c === 'pt-pt') return 'pt-BR';
  if (c === 'es' || c === 'es-es' || c === 'es-mx' || c === 'es-419') return 'es';
  if (c === 'fr' || c === 'fr-fr' || c === 'fr-ca') return 'fr';
  if (c === 'de' || c === 'de-de') return 'de';
  if (c === 'it' || c === 'it-it') return 'it';
  if (c === 'ko' || c === 'ko-kr') return 'ko';
  return '';
}

function storePairingToken(tok) {
  const clean = normalizePairingToken(tok);
  psboxSessionToken = clean;
  try {
    // Keep pairing token scoped to the browser session only (never persist in localStorage).
    localStorage.removeItem(PSBOX_TOKEN_KEY);
    if (clean) {
      sessionStorage.setItem(PSBOX_TOKEN_KEY, clean);
    } else {
      sessionStorage.removeItem(PSBOX_TOKEN_KEY);
    }
  } catch (_) {}
}

(function initPairingTokenFromUrlOrStorage() {
  try {
    let fromUrl = '';
    const params = new URLSearchParams(location.search || '');
    if (params.has('token')) {
      fromUrl = params.get('token') || '';
      params.delete('token');
      if (fromUrl) psboxTokenFromQuery = true;
    }
    let hashStr = location.hash || '';
    if (!fromUrl && hashStr.length > 1) {
      const hp = new URLSearchParams(hashStr.slice(1));
      if (hp.has('token')) {
        fromUrl = hp.get('token') || '';
        hp.delete('token');
        hashStr = hp.toString() ? '#' + hp.toString() : '';
      }
    }
    if (fromUrl) {
      storePairingToken(fromUrl);
      if (psboxTokenFromQuery) psboxAuthReady = true;
      if (typeof history !== 'undefined' && history.replaceState) {
        const qs = params.toString();
        const cleanUrl = location.pathname + (qs ? '?' + qs : '') + hashStr;
        history.replaceState(null, '', cleanUrl);
      }
    } else {
      try { localStorage.removeItem(PSBOX_TOKEN_KEY); } catch (_) {}
      const saved = sessionStorage.getItem(PSBOX_TOKEN_KEY) || '';
      if (saved) psboxSessionToken = normalizePairingToken(saved);
    }
  } catch (_) {}
})();

function showPairingModal(show, errMsg) {
  pairingModalOpen = !!show;
  const modal = document.getElementById('pairingModal');
  if (!modal) return;
  modal.classList.toggle('open', pairingModalOpen);
  modal.setAttribute('aria-hidden', pairingModalOpen ? 'false' : 'true');
  const errEl = document.getElementById('pairingError');
  if (errEl) errEl.textContent = errMsg || '';
  if (pairingModalOpen) {
    const inp = document.getElementById('pairingTokenInput');
    if (inp) setTimeout(() => { try { inp.focus(); } catch (_) {} }, 50);
  }
}

function onSmartGlassAuthenticated() {
  psboxAuthReady = true;
  showPairingModal(false, '');
  if (typeof loadAllSettingsFromServer === 'function') loadAllSettingsFromServer();
  if (typeof initWs === 'function') initWs();
  if (typeof pollStreamingState === 'function') pollStreamingState();
  if (typeof pollMinigameState === 'function') {
    if (typeof mgPollTimer !== 'undefined' && mgPollTimer) {
      clearTimeout(mgPollTimer);
      mgPollTimer = null;
    }
    pollMinigameState();
  }
  const qrImg = document.getElementById('dsGamepadQrImg');
  if (qrImg) qrImg.src = '/api/qr/gamepad.svg?t=' + Date.now();
}

function bootstrapSmartGlassAuth() {
  // QR scan via /?token=... already received HttpOnly Set-Cookie on initial HTML GET.
  if (psboxTokenFromQuery && psboxSessionToken) {
    psboxAuthReady = true;
    return;
  }
  // #token=... or stored token: sync HttpOnly cookie (needed for <img> and <a href="/api/log">)
  // and validate before starting background pollers.
  if (psboxSessionToken) {
    fetch('/api/auth/pair', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json', 'X-PSBox-Token': psboxSessionToken },
      body: JSON.stringify({ token: psboxSessionToken })
    }).then(r => {
      if (r.ok) {
        onSmartGlassAuthenticated();
      } else if (r.status === 429) {
        psboxAuthReady = false;
        showPairingModal(true, 'Muitas tentativas. Aguarde alguns segundos.');
      } else {
        psboxAuthReady = false;
        storePairingToken('');
        showPairingModal(true, '');
      }
    }).catch(() => {
      psboxAuthReady = false;
      showPairingModal(true, '');
    });
    return;
  }
  // No JS token: check whether the browser already holds a valid HttpOnly session cookie.
  fetch('/api/auth/status').then(r => (r.ok ? r.json() : null)).then(data => {
    if (data && data.authenticated) {
      onSmartGlassAuthenticated();
    } else {
      psboxAuthReady = false;
      showPairingModal(true, '');
    }
  }).catch(() => {
    psboxAuthReady = false;
    showPairingModal(true, '');
  });
}

(function wrapApiFetchWithToken() {
  if (typeof window === 'undefined' || typeof window.fetch !== 'function') return;
  const origFetch = window.fetch.bind(window);
  window.fetch = function(input, init) {
    const url = typeof input === 'string' ? input : (input && input.url ? input.url : '');
    const isLocalApi = typeof url === 'string' && (url.startsWith('/api/') || url.startsWith(location.origin + '/api/'));
    const isAuthEndpoint = isLocalApi && (url.indexOf('/api/auth/pair') !== -1 || url.indexOf('/api/auth/status') !== -1);
    if (isLocalApi && !isAuthEndpoint && (!psboxAuthReady || pairingModalOpen)) {
      const body = '{"ok":false,"error":"unauthorized"}';
      if (typeof Response === 'function') {
        return Promise.resolve(new Response(body, { status: 401, headers: { 'Content-Type': 'application/json' } }));
      }
      return Promise.resolve({ ok: false, status: 401, json: () => Promise.resolve({ ok: false, error: 'unauthorized' }), text: () => Promise.resolve(body) });
    }
    let nextInit = init;
    if (isLocalApi && psboxSessionToken) {
      nextInit = Object.assign({}, init || {});
      const hdrs = new Headers(nextInit.headers || (typeof input !== 'string' && input && input.headers ? input.headers : undefined));
      if (!hdrs.has('X-PSBox-Token') && !hdrs.has('Authorization')) {
        hdrs.set('X-PSBox-Token', psboxSessionToken);
      }
      nextInit.headers = hdrs;
    }
    return origFetch(input, nextInit).then(res => {
      if (isLocalApi && res && res.status === 401 && !isAuthEndpoint) {
        psboxAuthReady = false;
        storePairingToken('');
        if (typeof ws !== 'undefined' && ws) {
          try { ws.close(); } catch (_) {}
          ws = null;
        }
        if (!pairingModalOpen) showPairingModal(true, '');
      }
      return res;
    });
  };
})();

function submitPairingToken() {
  const inp = document.getElementById('pairingTokenInput');
  const btn = document.getElementById('btnSubmitPairing');
  const errEl = document.getElementById('pairingError');
  const raw = inp ? inp.value : '';
  const clean = normalizePairingToken(raw);
  if (clean.length < 8) {
    if (errEl) errEl.textContent = 'Digite o código completo exibido na TV.';
    return;
  }
  if (btn) btn.disabled = true;
  if (errEl) errEl.textContent = '';
  fetch('/api/auth/pair', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', 'X-PSBox-Token': clean },
    body: JSON.stringify({ token: clean })
  }).then(r => {
    if (btn) btn.disabled = false;
    if (r.ok) {
      storePairingToken(clean);
      if (typeof showToast === 'function') showToast('SmartGlass pareado com sucesso!');
      onSmartGlassAuthenticated();
    } else if (r.status === 429) {
      if (errEl) errEl.textContent = 'Muitas tentativas. Aguarde alguns segundos.';
    } else {
      if (errEl) errEl.textContent = 'Código inválido. Verifique o PIN na TV ou escaneie o QR Code.';
    }
  }).catch(() => {
    if (btn) btn.disabled = false;
    if (errEl) errEl.textContent = 'Falha ao conectar ao PSBox.';
  });
}
const padFunctions = [
  "A (Sul / Cruz)", "B (Leste / Círculo)", "X (Oeste / Quadrado)", "Y (Norte / Triângulo)",
  "LB (L1)", "RB (R1)", "LT (L2)", "RT (R2)", "LS (L3)", "RS (R3)",
  "View (Touchpad / Share)", "Menu (Options)", "D-pad Cima", "D-pad Baixo", "D-pad Esquerda", "D-pad Direita"
];
const padSources = [
  {id: 0, name: "Cruz (South)"}, {id: 1, name: "Círculo (East)"}, {id: 2, name: "Quadrado (West)"}, {id: 3, name: "Triângulo (North)"},
  {id: 4, name: "L1 (LB)"}, {id: 5, name: "R1 (RB)"}, {id: 6, name: "L2 (LT)"}, {id: 7, name: "R2 (RT)"},
  {id: 8, name: "L3 (LS)"}, {id: 9, name: "R3 (RS)"}, {id: 10, name: "Touchpad (View)"}, {id: 11, name: "Options (Menu)"},
  {id: 12, name: "D-pad Cima"}, {id: 13, name: "D-pad Baixo"}, {id: 14, name: "D-pad Esquerda"}, {id: 15, name: "D-pad Direita"}
];

const touchpadTriggers = [
  {key: "swipeUp", label: "Deslizar ↑ (Cima)"},
  {key: "swipeDown", label: "Deslizar ↓ (Baixo)"},
  {key: "swipeLeft", label: "Deslizar ← (Esquerda)"},
  {key: "swipeRight", label: "Deslizar → (Direita)"},
  {key: "clickLeft", label: "Clique Esquerdo"},
  {key: "clickRight", label: "Clique Direito"}
];

const touchpadActions = [
  {id: "none", name: "Desativado"},
  {id: "game_menu", name: "Menu do Jogo"},
  {id: "xbox_button", name: "Botão Xbox (Guia)"},
  {id: "toggle_stats", name: "Alternar Telemetria"},
  {id: "toggle_mic_mute", name: "Silenciar Microfone"},
  {id: "cycle_gyro", name: "Alternar Giroscópio"},
  {id: "cycle_trigger_profile", name: "Alternar Perfil de Gatilho"},
  {id: "view", name: "View"},
  {id: "menu", name: "Menu"},
  {id: "l3", name: "LS (L3)"},
  {id: "r3", name: "RS (R3)"},
  {id: "a", name: "A (Cruz)"},
  {id: "b", name: "B (Círculo)"},
  {id: "x", name: "X (Quadrado)"},
  {id: "y", name: "Y (Triângulo)"},
  {id: "lb", name: "LB (L1)"},
  {id: "rb", name: "RB (R1)"},
  {id: "dpad_up", name: "D-pad Cima"},
  {id: "dpad_down", name: "D-pad Baixo"},
  {id: "dpad_left", name: "D-pad Esquerda"},
  {id: "dpad_right", name: "D-pad Direita"}
];

const defaultTouchpadShortcuts = {
  swipeUp: "xbox_button",
  swipeDown: "game_menu",
  swipeLeft: "game_menu",
  swipeRight: "xbox_button",
  clickLeft: "view",
  clickRight: "view"
};

const keyActionNames = [
  "Analógico Esq. Cima", "Analógico Esq. Baixo", "Analógico Esq. Esquerda", "Analógico Esq. Direita",
  "D-pad Cima", "D-pad Baixo", "D-pad Esquerda", "D-pad Direita",
  "A (Cruz)", "B (Círculo)", "X (Quadrado)", "Y (Triângulo)",
  "LB (L1)", "RB (R1)", "LT (L2)", "RT (R2)", "LS (L3)", "RS (R3)",
  "View (Share / Touch)", "Menu (Options)"
];

const keyList = [
  {id: 0, name: "(Nenhuma)"},
  {id: 87, name: "W"}, {id: 65, name: "A"}, {id: 83, name: "S"}, {id: 68, name: "D"},
  {id: 81, name: "Q"}, {id: 69, name: "E"}, {id: 82, name: "R"}, {id: 70, name: "F"},
  {id: 67, name: "C"}, {id: 86, name: "V"}, {id: 90, name: "Z"}, {id: 88, name: "X"},
  {id: 66, name: "B"}, {id: 71, name: "G"}, {id: 84, name: "T"}, {id: 89, name: "Y"},
  {id: 72, name: "H"}, {id: 74, name: "J"}, {id: 75, name: "K"}, {id: 76, name: "L"},
  {id: 77, name: "M"}, {id: 78, name: "N"}, {id: 79, name: "O"}, {id: 80, name: "P"},
  {id: 85, name: "U"}, {id: 73, name: "I"},
  {id: 48, name: "0"}, {id: 49, name: "1"}, {id: 50, name: "2"}, {id: 51, name: "3"},
  {id: 52, name: "4"}, {id: 53, name: "5"}, {id: 54, name: "6"}, {id: 55, name: "7"},
  {id: 56, name: "8"}, {id: 57, name: "9"},
  {id: 32, name: "Espaço (Space)"},
  {id: 16, name: "Shift"}, {id: 17, name: "Ctrl"}, {id: 18, name: "Alt"},
  {id: 9, name: "Tab"}, {id: 27, name: "Esc"}, {id: 13, name: "Enter"}, {id: 8, name: "Backspace"},
  {id: 38, name: "Seta Cima"}, {id: 40, name: "Seta Baixo"},
  {id: 37, name: "Seta Esquerda"}, {id: 39, name: "Seta Direita"},
  {id: 241, name: "Mouse L (Esq)"}, {id: 242, name: "Mouse R (Dir)"},
  {id: 243, name: "Mouse M (Meio)"}, {id: 244, name: "Mouse 4"}, {id: 245, name: "Mouse 5"}
];

const defaultKeyMap = [
  87, 0,  83, 0,  65, 0,  68, 0,
  38, 0,  40, 0,  37, 0,  39, 0,
  32, 0,  67, 0,  82, 0,  69, 0,
  81, 0,  70, 0, 242, 0, 241, 0,
  16, 0,  86, 243, 9, 0,  27, 0
];

let currentSettings = {
  padMap: [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15],
  keyMap: [...defaultKeyMap],
  touchpadShortcuts: {...defaultTouchpadShortcuts}
};
let lastSettingsVersion = 0;

let currentSearchTab = 'gamepass';
let currentFilters = {
  plan: 0,
  consoleGP: 0,
  consoleLib: 0,
  modeGP: 0,
  modeLib: 0,
  langGP: 0,
  langLib: 0,
  mouseGP: false,
  mouseLib: false,
  wishlist: false,
  free: false,
  cheapest: false
};

function switchTab(name) {
  const pane = document.getElementById('tab-' + name);
  const alreadyActive = pane?.classList.contains('active');
  document.querySelectorAll('.tab-pane').forEach(el => {
    el.style.display = 'none';
    el.classList.remove('active');
  });
  document.querySelectorAll('.nav-tab').forEach(el => el.classList.remove('active'));
  if (pane) {
    pane.style.display = 'block';
    pane.classList.add('active');
    if (!alreadyActive && !document.body.classList.contains('dualscreen')) {
      pane.parentElement.scrollTop = 0;
    }
  }
  const tabBtn = document.getElementById('navTab-' + name);
  if (tabBtn) tabBtn.classList.add('active');
  if (name === 'search') {
    pollStreamingState();
    if (isCurrentlyStreaming && typeof fetchAchievements === 'function') {
      fetchAchievements(false);
    }
  }
  if (name === 'gamepad') {
    sendPadState(true);
    updateGamepadScale();
    setTimeout(updateGamepadScale, 10);
  }
  if (name === 'stream') {
    loadStreamMenuState();
    if (typeof fetchStatsNow === 'function') fetchStatsNow();
    else pollStats();
    if (typeof scheduleFpsChartResizeDraw === 'function') scheduleFpsChartResizeDraw();
  }
  if (name === 'logs' && typeof refreshAccounts === 'function') {
    refreshAccounts(true);
  }
}

function switchRemapSub(mode) {
  document.getElementById('subRemapPad').style.display = mode === 'pad' ? 'block' : 'none';
  document.getElementById('subRemapKey').style.display = mode === 'key' ? 'block' : 'none';
  const subTouch = document.getElementById('subRemapTouch');
  if (subTouch) subTouch.style.display = mode === 'touch' ? 'block' : 'none';
  document.getElementById('btnSubPad').classList.toggle('active', mode === 'pad');
  document.getElementById('btnSubKey').classList.toggle('active', mode === 'key');
  const btnTouch = document.getElementById('btnSubTouch');
  if (btnTouch) btnTouch.classList.toggle('active', mode === 'touch');
  document.getElementById('subRemapGyro').style.display = mode === 'gyro' ? 'block' : 'none';
  document.getElementById('btnSubGyro').classList.toggle('active', mode === 'gyro');
}

function showToast(msg) {
  const t = document.getElementById('toast');
  t.textContent = msg;
  t.classList.add('show');
  setTimeout(() => t.classList.remove('show'), 2500);
}

const searchInput = document.getElementById('searchInput');
let searchDebounce = null;

function applySearchTabUI(tab) {
  currentSearchTab = tab;
  document.getElementById('tabBtnGamePass').classList.toggle('active', tab === 'gamepass');
  document.getElementById('tabBtnLibrary').classList.toggle('active', tab === 'library');
  document.getElementById('filtersGamePass').style.display = tab === 'gamepass' ? 'flex' : 'none';
  document.getElementById('filtersLibrary').style.display = tab === 'library' ? 'flex' : 'none';
}

function setSearchTab(tab) {
  applySearchTabUI(tab);
  sendSearch(true);
}

function toggleChip(id) {
  const el = document.getElementById(id);
  el.classList.toggle('active');
  const active = el.classList.contains('active');
  if (id === 'chipWishlist') currentFilters.wishlist = active;
  if (id === 'chipFree') currentFilters.free = active;
  if (id === 'chipCheapest') currentFilters.cheapest = active;
  if (id === 'chipMouseGP') currentFilters.mouseGP = active;
  if (id === 'chipMouseLib') currentFilters.mouseLib = active;
  sendSearch(true);
}

function onFilterChange() {
  currentFilters.plan = parseInt(document.getElementById('filterPlan').value, 10);
  currentFilters.consoleGP = parseInt(document.getElementById('filterConsoleGP').value, 10);
  currentFilters.consoleLib = parseInt(document.getElementById('filterConsoleLib').value, 10);
  currentFilters.modeGP = parseInt(document.getElementById('filterModeGP').value, 10);
  currentFilters.modeLib = parseInt(document.getElementById('filterModeLib').value, 10);
  currentFilters.langGP = parseInt(document.getElementById('filterLangGP').value, 10);
  currentFilters.langLib = parseInt(document.getElementById('filterLangLib').value, 10);

  document.getElementById('chipSelectPlan').classList.toggle('active', currentFilters.plan > 0);
  document.getElementById('chipSelectConsoleGP').classList.toggle('active', currentFilters.consoleGP > 0);
  document.getElementById('chipSelectConsoleLib').classList.toggle('active', currentFilters.consoleLib > 0);
  document.getElementById('chipSelectModeGP').classList.toggle('active', currentFilters.modeGP > 0);
  document.getElementById('chipSelectModeLib').classList.toggle('active', currentFilters.modeLib > 0);
  document.getElementById('chipSelectLangGP').classList.toggle('active', currentFilters.langGP > 0);
  document.getElementById('chipSelectLangLib').classList.toggle('active', currentFilters.langLib > 0);
  sendSearch(true);
}

function updateSearchStatusText() {
  const q = searchInput.value;
  const isLib = currentSearchTab === 'library';
  let status = isLib ? 'Own Games' : 'Cloud Gaming';
  if (q) status += ' • "' + q + '"';
  const filterNames = [];
  if (isLib) {
    if (currentFilters.wishlist) filterNames.push('Lista de desejos');
    if (currentFilters.free) filterNames.push('Grátis');
    if (currentFilters.cheapest) filterNames.push('Menor preço');
    if (currentFilters.mouseLib) filterNames.push('Teclado e mouse');
    if (currentFilters.consoleLib > 0) {
      const cNames = ['Todos', 'Series X|S', 'Xbox One', 'Xbox 360'];
      filterNames.push(cNames[currentFilters.consoleLib]);
    }
    if (currentFilters.modeLib > 0) {
      const mNames = ['Todos', 'Um jogador', 'Multijogador online', 'Cooperativo online', 'Multijogador local', 'Compatível com o Loft'];
      filterNames.push(mNames[currentFilters.modeLib]);
    }
    if (currentFilters.langLib > 0) {
      const lNames = ['Qualquer', 'Legendas', 'Dublado'];
      filterNames.push(lNames[currentFilters.langLib]);
    }
  } else {
    if (currentFilters.plan > 0) {
      const pNames = ['Meu plano', 'Ultimate', 'Premium', 'Essential', 'Todos os planos'];
      filterNames.push(pNames[currentFilters.plan]);
    }
    if (currentFilters.mouseGP) filterNames.push('Teclado e mouse');
    if (currentFilters.consoleGP > 0) {
      const cNames = ['Todos', 'Series X|S', 'Xbox One', 'Xbox 360'];
      filterNames.push(cNames[currentFilters.consoleGP]);
    }
    if (currentFilters.modeGP > 0) {
      const mNames = ['Todos', 'Um jogador', 'Multijogador online', 'Cooperativo online', 'Multijogador local', 'Compatível com o Loft'];
      filterNames.push(mNames[currentFilters.modeGP]);
    }
    if (currentFilters.langGP > 0) {
      const lNames = ['Qualquer', 'Legendas', 'Dublado'];
      filterNames.push(lNames[currentFilters.langGP]);
    }
  }
  if (filterNames.length > 0) {
    status += ' [' + filterNames.join(', ') + ']';
  }
  document.getElementById('searchStatus').textContent = status;
}

function sendSearch(immediate = false) {
  clearTimeout(searchDebounce);
  const doFetch = () => {
    const q = searchInput.value;
    const isLib = currentSearchTab === 'library';
    const activeFilters = {
      plan: isLib ? 0 : currentFilters.plan,
      console: isLib ? currentFilters.consoleLib : currentFilters.consoleGP,
      mode: isLib ? currentFilters.modeLib : currentFilters.modeGP,
      language: isLib ? currentFilters.langLib : currentFilters.langGP,
      mouseKeyboard: isLib ? currentFilters.mouseLib : currentFilters.mouseGP,
      wishlist: isLib ? currentFilters.wishlist : false,
      free: isLib ? currentFilters.free : false,
      cheapest: isLib ? currentFilters.cheapest : false
    };

    updateSearchStatusText();

    fetch('/api/search', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({
        query: q,
        tab: currentSearchTab,
        filters: activeFilters
      })
    }).catch(e => console.error(e));
  };

  if (immediate) {
    doFetch();
  } else {
    searchDebounce = setTimeout(doFetch, 120);
  }
}

searchInput.addEventListener('input', () => {
  sendSearch(false);
});

function clearSearch() {
  searchInput.value = '';
  sendSearch(true);
}

function renderTouchpadShortcutsGrid(containerId, idPrefix, tsObj, onChangeFn) {
  const grid = document.getElementById(containerId);
  if (!grid) return;
  grid.innerHTML = '';
  const ts = Object.assign({}, defaultTouchpadShortcuts, tsObj || {});
  touchpadTriggers.forEach(trig => {
    const item = document.createElement('div');
    item.className = 'map-item';
    const label = document.createElement('label');
    label.textContent = trig.label;
    const select = document.createElement('select');
    select.id = idPrefix + '_' + trig.key;
    touchpadActions.forEach((act, idx) => {
      const opt = document.createElement('option');
      opt.value = act.id;
      opt.textContent = act.name;
      if (ts[trig.key] === act.id || ts[trig.key] === idx) opt.selected = true;
      select.appendChild(opt);
    });
    select.addEventListener('change', () => {
      currentSettings.touchpadShortcuts = currentSettings.touchpadShortcuts || {...defaultTouchpadShortcuts};
      currentSettings.touchpadShortcuts[trig.key] = select.value;
      syncTouchpadSelects(trig.key, select.value);
      if (onChangeFn) onChangeFn(trig.key, select.value);
    });
    item.appendChild(label);
    item.appendChild(select);
    grid.appendChild(item);
  });
}

function syncTouchpadSelects(trigKey, val) {
  ['tp_remap_'].forEach(prefix => {
    const el = document.getElementById(prefix + trigKey);
    if (el && el.value !== String(val)) el.value = val;
  });
}

function readTouchpadShortcutsFromPrefix(prefix) {
  const out = {...defaultTouchpadShortcuts};
  touchpadTriggers.forEach(trig => {
    const el = document.getElementById(prefix + '_' + trig.key);
    if (el) out[trig.key] = el.value;
  });
  return out;
}

function renderAllTouchpadGrids(tsObj) {
  const ts = Object.assign({}, defaultTouchpadShortcuts, tsObj || currentSettings.touchpadShortcuts || {});
  currentSettings.touchpadShortcuts = ts;
  renderTouchpadShortcutsGrid('remapTouchpadShortcutsGrid', 'tp_remap', ts, null);
}

function resetTouchpadShortcuts() {
  currentSettings.touchpadShortcuts = {...defaultTouchpadShortcuts};
  renderAllTouchpadGrids(currentSettings.touchpadShortcuts);
  saveSettings();
}

function renderPadMap() {
  const grid = document.getElementById('padGrid');
  grid.innerHTML = '';
  const map = Array.isArray(currentSettings.padMap) ? currentSettings.padMap
            : (currentSettings.padMap && Array.isArray(currentSettings.padMap.map)) ? currentSettings.padMap.map
            : [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15];
  padFunctions.forEach((fnName, idx) => {
    const item = document.createElement('div');
    item.className = 'map-item';
    const label = document.createElement('label');
    label.textContent = (typeof sgTr === 'function') ? sgTr(fnName) : fnName;
    const select = document.createElement('select');
    select.id = 'pad_fn_' + idx;
    padSources.forEach(s => {
      const opt = document.createElement('option');
      opt.value = s.id;
      opt.textContent = (typeof sgTr === 'function') ? sgTr(s.name) : s.name;
      if (map[idx] === s.id) opt.selected = true;
      select.appendChild(opt);
    });
    item.appendChild(label);
    item.appendChild(select);
    grid.appendChild(item);
  });
}

function renderKeyMap() {
  const grid = document.getElementById('keyGrid');
  grid.innerHTML = '';
  const kmap = (currentSettings.keyMap && currentSettings.keyMap.length === 40) ? currentSettings.keyMap : defaultKeyMap;
  keyActionNames.forEach((actName, idx) => {
    const item = document.createElement('div');
    item.className = 'map-item';
    const label = document.createElement('label');
    label.textContent = actName;
    const selectsWrap = document.createElement('div');
    selectsWrap.className = 'selects-wrap';
    for (let slot = 0; slot < 2; slot++) {
      const select = document.createElement('select');
      select.id = 'key_act_' + idx + '_' + slot;
      const code = kmap[idx * 2 + slot];
      let hasMatch = false;
      keyList.forEach(k => {
        const opt = document.createElement('option');
        opt.value = k.id;
        opt.textContent = k.name;
        if (code === k.id) { opt.selected = true; hasMatch = true; }
        select.appendChild(opt);
      });
      if (!hasMatch && code > 0) {
        const opt = document.createElement('option');
        opt.value = code;
        opt.textContent = "Key #" + code;
        opt.selected = true;
        select.appendChild(opt);
      }
      selectsWrap.appendChild(select);
    }
    item.appendChild(label);
    item.appendChild(selectsWrap);
    grid.appendChild(item);
  });
}

function resetPadMap() {
  currentSettings.padMap = [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15];
  renderPadMap();
  saveSettings();
}

function resetKeyMap() {
  currentSettings.keyMap = [...defaultKeyMap];
  renderKeyMap();
  saveSettings();
}

function saveSettings() {
  if (isInitializing) return;
  const padMap = [];
  for (let i = 0; i < 16; i++) {
    const sel = document.getElementById('pad_fn_' + i);
    padMap.push(sel ? parseInt(sel.value, 10) : i);
  }
  const keyMap = [];
  for (let i = 0; i < 20; i++) {
    const s0 = document.getElementById('key_act_' + i + '_0');
    const s1 = document.getElementById('key_act_' + i + '_1');
    keyMap.push(s0 ? parseInt(s0.value, 10) : 0);
    keyMap.push(s1 ? parseInt(s1.value, 10) : 0);
  }
  const touchpadShortcuts = readTouchpadShortcutsFromPrefix('tp_remap');
  fetch('/api/settings', {
    method: 'POST',
    headers: {'Content-Type': 'application/json'},
    body: JSON.stringify({ padMap: padMap, keyMap: keyMap, touchpadShortcuts: touchpadShortcuts })
  }).then(r => r.json()).then(res => {
    if (res.ok) {
      showToast('Configurações salvas no console!');
    }
  }).catch(e => showToast('Erro ao salvar configurações'));
}

function onBitrateInput(val) {
  const v = parseInt(val, 10);
  const el = document.getElementById('valBitrate');
  if (el) {
    if (v <= 0 || v >= 76) el.textContent = 'Auto';
    else el.textContent = v + ' Mbps';
  }
}

function onLightBarModeChange() {
  const sel = document.getElementById('selectLightBarMode');
  const colorInput = document.getElementById('inputLightBarColor');
  if (sel && colorInput) {
    colorInput.style.display = (sel.value === '1') ? 'inline-block' : 'none';
  }
}

function markSettingsChanged() {
  if (isInitializing) return;
}

function postSettings(payload) {
  fetch('/api/settings', {
    method: 'POST',
    headers: {'Content-Type': 'application/json'},
    body: JSON.stringify(payload)
  }).then(r => r.json()).then(res => {
    showToast(res.ok ? 'Configurações salvas no console!' : 'Erro ao salvar configurações');
  }).catch(() => showToast('Erro ao salvar configurações'));
}

function saveGeneralSettings() {
  if (isInitializing) return;
  const rawBitrate = parseInt(document.getElementById('inputBitrate').value, 10);
  const fpsEl = document.getElementById('selectFpsLimit');
  const aspectEl = document.getElementById('selectStreamAspect');
  const langEl = document.getElementById('selectLanguage');
  const normLang = langEl ? normalizeUiLanguage(langEl.value) : '';
  const payload = {
    videoDecoder: parseInt(document.getElementById('selectVideoDecoder').value, 10),
    resolution: document.getElementById('selectResolution').value,
    streamAspect: aspectEl ? parseInt(aspectEl.value, 10) : 0,
    upscaler: parseInt(document.getElementById('selectUpscaler').value, 10),
    sharpness: parseInt(document.getElementById('inputCas').value, 10),
    deband: parseInt(document.getElementById('selectDeband').value, 10),
    highRefresh: document.getElementById('check120Hz').checked,
    fpsLimit: fpsEl ? parseInt(fpsEl.value, 10) : 0,
    maxBitrateMbps: (rawBitrate <= 0 || rawBitrate >= 76) ? 0 : Math.min(75, Math.max(5, rawBitrate)),
    queueReadyAlert: document.getElementById('checkQueueAlert').checked,
    voiceRouting: parseInt(document.getElementById('selectVoiceRouting').value, 10),
    uiScale: parseInt(document.getElementById('selectUiScale').value, 10),
    storeCountry: document.getElementById('selectStoreCountry').value
  };
  if (normLang) payload.language = normLang;
  postSettings(payload);
}

// Mapeamento > DualSense: the controller's own settings.
function saveControllerSettings() {
  if (isInitializing) return;
  const rowUsb = document.getElementById('rowUsbControllers');
  const payload = {
    deadzoneLeft: parseInt(document.getElementById('inputDeadzoneL').value, 10),
    deadzoneRight: parseInt(document.getElementById('inputDeadzoneR').value, 10),
    triggerStrength: parseInt(document.getElementById('inputTriggerStrength').value, 10),
    triggerProfile: parseInt(document.getElementById('selectSmartTriggers').value, 10),
    lightBarMode: parseInt(document.getElementById('selectLightBarMode').value, 10),
    lightBarColour: document.getElementById('inputLightBarColor').value,
    padSpeakerVolume: parseInt(document.getElementById('inputPadSpeaker').value, 10)
  };
  if (rowUsb && rowUsb.style.display !== 'none') {
    payload.usbControllers = document.getElementById('checkUsbControllers').checked;
  }
  const rowStrum = document.getElementById('rowGuitarStrum');
  if (rowStrum && rowStrum.style.display !== 'none') {
    payload.guitarStrum = document.getElementById('checkGuitarStrum').checked;
  }
  postSettings(payload);
}

function updateCasLabel(val) {
  const labels = ['Desativada', 'Baixa', 'Média', 'Alta'];
  const el = document.getElementById('valCas');
  if (el) el.textContent = labels[val] !== undefined ? labels[val] : 'Média';
}

function sendStreamAction(action) {
  fetch('/api/stream', {
    method: 'POST',
    headers: {'Content-Type': 'application/json'},
    body: JSON.stringify({ action: action })
  }).then(r => {
    if (!r.ok) throw new Error('HTTP ' + r.status);
    return r.json().catch(() => ({}));
  }).then(() => {
    if (typeof showToast === 'function') {
      if (action === 'xbox_guide') showToast('Guia Xbox acionado');
      else if (action === 'end_session') showToast('Sessão encerrada');
      else showToast('Comando enviado');
    }
    if (action === 'end_session' && typeof pollStreamingState === 'function') {
      setTimeout(() => pollStreamingState(), 250);
    }
  }).catch(() => {
    if (typeof showToast === 'function') showToast('Erro ao enviar comando');
  });
}

// The game's stick response gyro aiming works through (Mapeamento > Giroscópio).
function applyGyroResponse(s) {
  if (s.gyroCurveStart !== undefined) {
    const el = document.getElementById('inputGyroCurveStart');
    if (el) { el.value = s.gyroCurveStart; document.getElementById('valGyroCurveStart').textContent = s.gyroCurveStart + '%'; }
  }
  if (s.gyroCurveExp !== undefined) {
    const el = document.getElementById('inputGyroCurveExp');
    if (el) { el.value = s.gyroCurveExp; document.getElementById('valGyroCurveExp').textContent = (s.gyroCurveExp / 10).toFixed(1); }
  }
  if (s.gyroInvertX !== undefined) {
    const el = document.getElementById('checkGyroInvertX');
    if (el) el.checked = !!s.gyroInvertX;
  }
  if (s.gyroInvertY !== undefined) {
    const el = document.getElementById('checkGyroInvertY');
    if (el) el.checked = !!s.gyroInvertY;
  }
}

function saveGyroSettings() {
  if (isInitializing) return;
  fetch('/api/settings', {
    method: 'POST',
    headers: {'Content-Type': 'application/json'},
    body: JSON.stringify({
      gyroCurveStart: parseInt(document.getElementById('inputGyroCurveStart').value, 10),
      gyroCurveExp: parseInt(document.getElementById('inputGyroCurveExp').value, 10),
      gyroInvertX: document.getElementById('checkGyroInvertX').checked,
      gyroInvertY: document.getElementById('checkGyroInvertY').checked
    })
  }).then(r => r.json()).then(res => {
    if (res.ok) showToast('Configurações salvas no console!');
  }).catch(e => showToast('Erro ao salvar configurações'));
}

function resetGyroResponse() {
  applyGyroResponse({gyroCurveStart: 12, gyroCurveExp: 10, gyroInvertX: false, gyroInvertY: false});
  saveGyroSettings();
}

function loadStreamMenuState() {
  fetch('/api/stream').then(r => r.json()).then(s => {
    if (s.touchpadShortcuts) {
      renderAllTouchpadGrids(s.touchpadShortcuts);
    }
  }).catch(() => {});
}

function renderTelemetry(data) {
  if (!data) return;
  const num = v => (typeof v === 'number' && Number.isFinite(v)) ? v : null;
  const put = (id, text, level) => {
    const el = document.getElementById(id);
    if (!el) return;
    if (el.textContent !== text) el.textContent = text;
    el.classList.toggle('warn', level === 1);
    el.classList.toggle('bad', level === 2);
  };
  const lvl = (v, warn, bad) => v === null ? 0 : (v >= bad ? 2 : (v >= warn ? 1 : 0));
  const pair = (a, b, digits) => (a === null ? '--' : a.toFixed(digits)) + ' / ' + (b === null ? '--' : b.toFixed(digits));
  const fps = num(data.fps), rtt = num(data.rttMs), best = num(data.bestRttMs), mbps = num(data.mbps), loss = num(data.lossPct), qp = num(data.qp);
  const live = fps !== null && fps > 0;
  const stateText = !live ? 'Sem transmissão.' : (data.degraded ? 'Conexão degradada.' : 'Conexão estável.');
  const state = document.getElementById('telState');
  if (state) {
    const trState = typeof sgTr === 'function' ? sgTr(stateText) : stateText;
    if (state.textContent !== trState) state.textContent = trState;
    state.classList.toggle('ok', live && !data.degraded);
    state.classList.toggle('bad', live && !!data.degraded);
  }
  const dsState = document.getElementById('dsTelState');
  if (dsState) {
    const trDsState = typeof sgTr === 'function' ? sgTr(stateText) : stateText;
    if (dsState.textContent !== trDsState) {
      if (typeof setDsText === 'function') setDsText(dsState, stateText);
      else dsState.textContent = trDsState;
    }
    dsState.classList.toggle('ok', live && !data.degraded);
    dsState.classList.toggle('bad', live && !!data.degraded);
  }
  const dsReg = document.getElementById('dsTelRegionChip');
  if (dsReg) {
    const regTxt = data.region ? String(data.region) : '--';
    if (dsReg.textContent !== regTxt) dsReg.textContent = regTxt;
  }
  const resText = (num(data.width) && num(data.height)) ? data.width + 'x' + data.height : '--';
  const fpsText = fps === null ? '--' : String(Math.round(fps));
  const mbpsText = (mbps === null ? '--' : mbps.toFixed(1)) + ' Mbps';
  const hw = data.isHwDecode !== undefined ? (data.isHwDecode ? ' (HW)' : ' (SW)') : '';
  const decText = pair(num(data.decodeMs), num(data.decodePeakMs), 1) + ' ms' + hw;
  const drawText = pair(num(data.drawMs), num(data.drawPeakMs), 1) + ' ms';
  const rttText = ((rtt === null || rtt < 0) ? '--' : Math.round(rtt)) + ' / ' + ((best === null || best < 0) ? '--' : Math.round(best)) + ' ms';
  const lossText = (loss === null ? '--' : loss.toFixed(1)) + '%';
  const secs = num(data.sessionSeconds);
  const timeText = secs === null ? '--' : Math.floor(secs / 60) + ' min ' + (secs % 60) + ' s';

  put('telRes', resText);
  put('telFps', fpsText);
  put('telMbps', mbpsText);
  put('telQp', (qp === null || qp < 0) ? '--' : String(Math.round(qp)), lvl(qp, 32, 38));
  put('telDec', decText, lvl(num(data.decodePeakMs), 12, 16));
  put('telDraw', drawText, lvl(num(data.drawPeakMs), 14, 17));
  put('telOnScreen', pair(num(data.onScreenMs), num(data.onScreenPeakMs), 1) + ' ms');
  put('telGlass', pair(num(data.glassMs), num(data.glassPeakMs), 1) + ' ms');
  const skipNow = num(data.skippedNow);
  put('telSkipped', (skipNow === null ? '--' : skipNow) + ' / ' + (num(data.skippedTotal) === null ? '--' : data.skippedTotal), lvl(skipNow, 1, 5));
  put('telRegion', data.region ? String(data.region) : '--');
  put('telRtt', rttText, lvl(rtt, 60, 100));
  put('telLoss', lossText, lvl(loss, 0.5, 2));
  const gap = num(data.gapMs), burst = num(data.burst);
  put('telGap', (gap === null ? '--' : gap) + ' ms', lvl(gap, 60, 100));
  put('telBurst', burst === null ? '--' : String(burst), lvl(burst, 3, 6));
  put('telFrameLate', (num(data.frameLateMs) === null ? '--' : data.frameLateMs) + ' ms', lvl(num(data.frameLateMs), 50, 100));
  put('telLost', (num(data.rtpLost) === null ? '--' : data.rtpLost) + ' / ' + (num(data.rtpRecovered) === null ? '--' : data.rtpRecovered));
  put('telNacks', num(data.rtpNacks) === null ? '--' : String(data.rtpNacks));
  put('telNetDropped', num(data.rtpDroppedFrames) === null ? '--' : String(data.rtpDroppedFrames), lvl(num(data.rtpDroppedFrames), 1, 10));
  put('telKf', num(data.keyframeRequests) === null ? '--' : String(data.keyframeRequests));
  put('telRemb', (num(data.rembKbps) === null ? '--' : (data.rembKbps / 1000).toFixed(1)) + ' Mbps');
  put('telReconnects', num(data.reconnects) === null ? '--' : String(data.reconnects), lvl(num(data.reconnects), 1, 3));
  put('telTime', timeText);
  put('telBad', num(data.badSeconds) === null ? '--' : String(data.badSeconds), lvl(num(data.badSeconds), 1, 30));
  put('telLate', (num(data.lateFrames) === null ? '--' : data.lateFrames) + ' / ' + (num(data.decodeFailures) === null ? '--' : data.decodeFailures));

  if (typeof isDualScreen !== 'undefined' && isDualScreen) {
    put('dsSumFps', fpsText);
    put('dsSumRes', resText);
    put('dsSumMbps', mbps === null ? '--' : mbps.toFixed(1) + 'M');
    put('dsSumRtt', (rtt === null || rtt < 0) ? '--' : Math.round(rtt) + 'ms', lvl(rtt, 60, 100));
    put('dsSumDec', num(data.decodeMs) === null ? '--' : num(data.decodeMs).toFixed(1) + 'ms', lvl(num(data.decodeMs), 10, 14));
    put('dsSumDraw', num(data.drawMs) === null ? '--' : num(data.drawMs).toFixed(1) + 'ms', lvl(num(data.drawMs), 10, 14));
    put('dsSumLoss', lossText, lvl(loss, 0.5, 2));
    put('dsSumTime', secs === null ? '--' : Math.floor(secs / 60) + 'm ' + (secs % 60) + 's');
  }

  put('sgSumFps', fpsText);
  put('sgSumRes', resText);
  put('sgSumMbps', mbpsText);
  put('sgSumRtt', (rtt === null || rtt < 0) ? '-- ms' : Math.round(rtt) + ' ms', lvl(rtt, 60, 100));
  updateFpsChartFromTelemetry(data, fps, secs, live);
}

// --- R2: SmartGlass Stats Summary FPS Fluctuation Line Chart ---
let fpsHistorySamples = [];
let fpsTargetValue = 60;
let lastFpsSampleSec = -1;
let lastFpsSampleAt = 0;
let fpsChartDirty = false;
let fpsChartResizeObserver = null;

function isFpsChartVisible() {
  const pane = document.getElementById('tab-stream');
  if (!pane || !pane.classList.contains('active') || pane.style.display === 'none') return false;
  if (typeof isDualScreen !== 'undefined' && isDualScreen) {
    if (pane.getAttribute('data-ds-stats-sub') !== 'summary') return false;
  }
  const wrap = document.getElementById('fpsChartWrap');
  if (!wrap) return false;
  return wrap.offsetParent !== null || wrap.clientWidth > 0;
}

function updateFpsChartFromTelemetry(data, fps, secs, live) {
  const tgt = (typeof data.fpsTarget === 'number' && Number.isFinite(data.fpsTarget) && data.fpsTarget > 0)
    ? data.fpsTarget : 0;
  if (tgt > 0) fpsTargetValue = tgt;

  if (!live) {
    if (fpsHistorySamples.length > 0 || lastFpsSampleSec !== -1 || lastFpsSampleAt !== 0) {
      fpsHistorySamples = [];
      lastFpsSampleSec = -1;
      lastFpsSampleAt = 0;
      fpsChartDirty = true;
    }
  } else if (Array.isArray(data.fpsHistory) && data.fpsHistory.length > 0) {
    const incoming = data.fpsHistory
      .map(v => Number(v))
      .filter(v => Number.isFinite(v) && v >= 0)
      .slice(-60);
    if (incoming.length > 0) {
      let changed = incoming.length !== fpsHistorySamples.length;
      if (!changed) {
        for (let i = 0; i < incoming.length; i++) {
          if (incoming[i] !== fpsHistorySamples[i]) { changed = true; break; }
        }
      }
      if (changed) {
        fpsHistorySamples = incoming;
        fpsChartDirty = true;
      }
    }
  } else if (fps !== null) {
    const now = Date.now();
    const shouldAppend = (secs !== null && secs !== lastFpsSampleSec) || (now - lastFpsSampleAt >= 950);
    if (shouldAppend) {
      if (secs !== null) lastFpsSampleSec = secs;
      lastFpsSampleAt = now;
      fpsHistorySamples.push(Math.max(0, Math.round(fps)));
      if (fpsHistorySamples.length > 60) fpsHistorySamples.shift();
      fpsChartDirty = true;
    }
  }

  const minEl = document.getElementById('fpsChartMin');
  const avgEl = document.getElementById('fpsChartAvg');
  const curEl = document.getElementById('fpsChartCur');
  if (fpsHistorySamples.length > 0) {
    let minV = fpsHistorySamples[0], sumV = 0;
    for (let i = 0; i < fpsHistorySamples.length; i++) {
      const v = fpsHistorySamples[i];
      if (v < minV) minV = v;
      sumV += v;
    }
    const avgV = Math.round(sumV / fpsHistorySamples.length);
    const curV = fpsHistorySamples[fpsHistorySamples.length - 1];
    if (minEl) minEl.textContent = String(minV);
    if (avgEl) avgEl.textContent = String(avgV);
    if (curEl) curEl.textContent = String(curV);
  } else {
    if (minEl) minEl.textContent = '--';
    if (avgEl) avgEl.textContent = '--';
    if (curEl) curEl.textContent = fps !== null && live ? String(Math.round(fps)) : '--';
  }

  if (fpsChartDirty && isFpsChartVisible()) {
    fpsChartDirty = false;
    drawFpsChart();
  }
}

function scheduleFpsChartResizeDraw() {
  ensureFpsChartObserver();
  requestAnimationFrame(() => {
    fpsChartDirty = false;
    drawFpsChart();
  });
}

function ensureFpsChartObserver() {
  if (fpsChartResizeObserver || !window.ResizeObserver) return;
  const box = document.getElementById('fpsChartBox');
  if (!box) return;
  fpsChartResizeObserver = new ResizeObserver(() => {
    if (isFpsChartVisible()) drawFpsChart();
  });
  fpsChartResizeObserver.observe(box);
}

function drawFpsChart() {
  const canvas = document.getElementById('fpsChartCanvas');
  const box = document.getElementById('fpsChartBox');
  if (!canvas || !box) return;
  const rect = box.getBoundingClientRect();
  const cssW = Math.floor(rect.width || box.clientWidth || 0);
  const cssH = Math.floor(rect.height || box.clientHeight || 0);
  if (cssW <= 8 || cssH <= 8) return;

  const dpr = Math.min(3, Math.max(1, window.devicePixelRatio || 1));
  const pxW = Math.round(cssW * dpr);
  const pxH = Math.round(cssH * dpr);
  if (canvas.width !== pxW || canvas.height !== pxH) {
    canvas.width = pxW;
    canvas.height = pxH;
  }

  const ctx = canvas.getContext('2d');
  if (!ctx) return;
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, cssW, cssH);

  const samples = fpsHistorySamples;
  let peak = 0;
  for (let i = 0; i < samples.length; i++) {
    if (samples[i] > peak) peak = samples[i];
  }
  const maxY = (fpsTargetValue > 65 || peak > 65) ? 130 : 70;
  const padL = 8, padR = 28, padT = 8, padB = 10;
  const plotW = Math.max(10, cssW - padL - padR);
  const plotH = Math.max(10, cssH - padT - padB);
  const yFor = (val) => padT + plotH - (Math.max(0, Math.min(maxY, val)) / maxY) * plotH;

  // Reference dashed horizontal lines
  const refs = maxY > 70 ? [30, 60, 120] : [30, 60];
  ctx.save();
  ctx.font = '600 10px -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif';
  ctx.textAlign = 'left';
  ctx.textBaseline = 'middle';
  refs.forEach(ref => {
    const ry = Math.round(yFor(ref)) + 0.5;
    ctx.strokeStyle = ref === 60 || ref === 120 ? 'rgba(74, 222, 128, 0.22)' : 'rgba(148, 163, 184, 0.18)';
    ctx.lineWidth = 1;
    ctx.setLineDash([4, 4]);
    ctx.beginPath();
    ctx.moveTo(padL, ry);
    ctx.lineTo(padL + plotW, ry);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.fillStyle = 'rgba(148, 163, 184, 0.65)';
    ctx.fillText(String(ref), padL + plotW + 4, ry);
  });
  ctx.restore();

  if (samples.length === 0) {
    ctx.fillStyle = 'rgba(148, 163, 184, 0.6)';
    ctx.font = '600 11px -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif';
    ctx.textAlign = 'center';
    ctx.textBaseline = 'middle';
    const waitTxt = (typeof sgTr === 'function') ? sgTr('Aguardando dados de FPS...') : 'Aguardando dados de FPS...';
    ctx.fillText(waitTxt, cssW / 2, cssH / 2);
    return;
  }

  const targetRef = fpsTargetValue >= 110 ? 120 : (fpsTargetValue <= 35 && peak <= 35 ? 30 : 60);
  const colorForFps = (v) => {
    if (v >= targetRef - 5) return '#4ade80';
    if (v >= targetRef * 0.7) return '#fbbf24';
    return '#f87171';
  };
  const lastFps = samples[samples.length - 1];
  const lineColor = colorForFps(lastFps);

  const count = samples.length;
  const pts = [];
  for (let i = 0; i < count; i++) {
    const x = count === 1 ? (padL + plotW) : (padL + (i / (count - 1)) * plotW);
    const y = yFor(samples[i]);
    pts.push({ x, y, v: samples[i] });
  }

  // Area fill under smooth curve
  ctx.save();
  ctx.beginPath();
  ctx.moveTo(pts[0].x, padT + plotH);
  ctx.lineTo(pts[0].x, pts[0].y);
  if (pts.length === 1) {
    ctx.lineTo(padL, pts[0].y);
  } else {
    for (let i = 0; i < pts.length - 1; i++) {
      const mx = (pts[i].x + pts[i + 1].x) / 2;
      const my = (pts[i].y + pts[i + 1].y) / 2;
      ctx.quadraticCurveTo(pts[i].x, pts[i].y, mx, my);
    }
    ctx.lineTo(pts[pts.length - 1].x, pts[pts.length - 1].y);
  }
  ctx.lineTo(pts[pts.length - 1].x, padT + plotH);
  ctx.closePath();
  const grad = ctx.createLinearGradient(0, padT, 0, padT + plotH);
  if (lineColor === '#4ade80') {
    grad.addColorStop(0, 'rgba(74, 222, 128, 0.36)');
    grad.addColorStop(0.65, 'rgba(34, 197, 94, 0.12)');
    grad.addColorStop(1, 'rgba(16, 185, 129, 0.01)');
  } else if (lineColor === '#fbbf24') {
    grad.addColorStop(0, 'rgba(251, 191, 36, 0.32)');
    grad.addColorStop(1, 'rgba(251, 191, 36, 0.02)');
  } else {
    grad.addColorStop(0, 'rgba(248, 113, 113, 0.34)');
    grad.addColorStop(1, 'rgba(248, 113, 113, 0.02)');
  }
  ctx.fillStyle = grad;
  ctx.fill();

  // Stroke smooth curve using artifact-free double-pass glow (avoids Mali GPU shadowBlur artifacts)
  const traceCurve = () => {
    ctx.beginPath();
    ctx.moveTo(pts[0].x, pts[0].y);
    if (pts.length === 1) {
      ctx.lineTo(padL, pts[0].y);
    } else {
      for (let i = 0; i < pts.length - 1; i++) {
        const mx = (pts[i].x + pts[i + 1].x) / 2;
        const my = (pts[i].y + pts[i + 1].y) / 2;
        ctx.quadraticCurveTo(pts[i].x, pts[i].y, mx, my);
      }
      ctx.lineTo(pts[pts.length - 1].x, pts[pts.length - 1].y);
    }
  };
  ctx.lineJoin = 'round';
  ctx.lineCap = 'round';
  traceCurve();
  ctx.strokeStyle = lineColor === '#4ade80' ? 'rgba(74, 222, 128, 0.28)'
    : (lineColor === '#fbbf24' ? 'rgba(251, 191, 36, 0.28)' : 'rgba(248, 113, 113, 0.30)');
  ctx.lineWidth = 6;
  ctx.stroke();

  traceCurve();
  ctx.strokeStyle = lineColor === '#4ade80' ? '#86efac' : lineColor;
  ctx.lineWidth = 2.2;
  ctx.stroke();

  // Highlight dipped points + glowing latest point
  for (let i = 0; i < pts.length; i++) {
    const c = colorForFps(pts[i].v);
    if (c !== '#4ade80' || i === pts.length - 1) {
      if (i === pts.length - 1) {
        ctx.beginPath();
        ctx.arc(pts[i].x, pts[i].y, 6.5, 0, Math.PI * 2);
        ctx.fillStyle = c === '#4ade80' ? 'rgba(74, 222, 128, 0.32)' : 'rgba(251, 191, 36, 0.32)';
        ctx.fill();
      }
      ctx.beginPath();
      ctx.arc(pts[i].x, pts[i].y, i === pts.length - 1 ? 3.4 : 2.4, 0, Math.PI * 2);
      ctx.fillStyle = (i === pts.length - 1 && c === '#4ade80') ? '#ecfdf5' : c;
      ctx.fill();
    }
  }
  ctx.restore();
}

let ws = null;
function initWs() {
  if (!psboxAuthReady || pairingModalOpen) return;
  if (ws && (ws.readyState === WebSocket.OPEN || ws.readyState === WebSocket.CONNECTING)) return;
  try {
    const proto = location.protocol === 'https:' ? 'wss:' : 'ws:';
    const wsUrl = proto + '//' + location.host + '/ws' +
      (psboxSessionToken ? ('?token=' + encodeURIComponent(psboxSessionToken)) : '');
    ws = new WebSocket(wsUrl);
    ws.onmessage = (ev) => {
      if (typeof dualSleepActive !== 'undefined' && dualSleepActive) return;
      const streamTab = document.getElementById('tab-stream');
      if (!streamTab || streamTab.style.display === 'none') return;
      try {
        const msg = JSON.parse(ev.data);
        if (msg.type === 'telemetry' && msg.stats) {
          renderTelemetry(msg.stats);
        } else if (msg.fps !== undefined) {
          renderTelemetry(msg);
        }
      } catch (_) {}
    };
    ws.onclose = () => {
      ws = null;
      if (psboxAuthReady && !pairingModalOpen) {
        setTimeout(initWs, 2000);
      }
    };
    ws.onerror = () => {
      try { ws.close(); } catch(_) {}
    };
  } catch (_) {
    ws = null;
  }
}
initWs();

function fetchStatsNow() {
  if (!psboxAuthReady || pairingModalOpen) return;
  const streamTab = document.getElementById('tab-stream');
  if (!streamTab || streamTab.style.display === 'none') return;
  fetch('/api/stats').then(r => {
    if (!r.ok) throw new Error('HTTP ' + r.status);
    return r.json();
  }).then(renderTelemetry).catch(() => {});
}

function pollStats() {
  if (!psboxAuthReady || pairingModalOpen) return;
  if (ws && ws.readyState === WebSocket.OPEN) return;
  fetchStatsNow();
}
setInterval(pollStats, 1000);

function loadLogPreview() {
  const p = document.getElementById('logPreview');
  p.textContent = 'Carregando log...';
  fetch('/api/log').then(r => r.text()).then(text => {
    const lines = text.split('\n');
    p.textContent = lines.slice(-50).join('\n') || 'Log vazio.';
  }).catch(e => {
    p.textContent = 'Erro ao carregar log: ' + e;
  });
}

function getReportParams() {
  const title = (document.getElementById('reportTitle')?.value || '').trim();
  const what = (document.getElementById('reportWhat')?.value || '').trim();
  return { title, what };
}

function openGitHubReport() {
  const { title, what } = getReportParams();
  const btn = document.getElementById('btnOpenReport');
  btn.disabled = true;
  btn.textContent = 'Gerando link...';
  fetch('/api/report-issue', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ title, what })
  }).then(r => r.json()).then(data => {
    btn.disabled = false;
    btn.textContent = '🚀 Abrir Relatório no GitHub';
    const safeReportUrl = safeExternalUrl(data && data.url, false);
    if (safeReportUrl) {
      window.open(safeReportUrl, '_blank', 'noopener,noreferrer');
      showToast('Formulário do GitHub aberto em nova aba!');
    } else {
      showToast('Erro ao obter link do relatório.');
    }
  }).catch(e => {
    btn.disabled = false;
    btn.textContent = '🚀 Abrir Relatório no GitHub';
    showToast('Falha na requisição: ' + e);
  });
}

function fallbackCopyText(text) {
  return new Promise((resolve, reject) => {
    try {
      const ta = document.createElement('textarea');
      ta.value = text;
      ta.readOnly = true;
      ta.setAttribute('aria-hidden', 'true');
      ta.style.position = 'fixed';
      ta.style.top = '0';
      ta.style.left = '0';
      ta.style.width = '2em';
      ta.style.height = '2em';
      ta.style.padding = '0';
      ta.style.border = 'none';
      ta.style.outline = 'none';
      ta.style.boxShadow = 'none';
      ta.style.background = 'transparent';
      ta.style.opacity = '0.01';
      document.body.appendChild(ta);
      ta.focus();
      ta.select();
      if (typeof ta.setSelectionRange === 'function') {
        ta.setSelectionRange(0, text.length);
      }
      let ok = false;
      try {
        ok = document.execCommand('copy');
      } catch (_) {
        ok = false;
      }
      document.body.removeChild(ta);
      if (ok) resolve(); else reject(new Error('execCommand copy failed'));
    } catch (e) { reject(e); }
  });
}

function copyTextToClipboard(text) {
  if (navigator.clipboard && window.isSecureContext && navigator.clipboard.writeText) {
    return navigator.clipboard.writeText(text).catch(() => fallbackCopyText(text));
  }
  return fallbackCopyText(text);
}

function copyQrUrl() {
  const url = (document.getElementById('dsGamepadQrUrl')?.textContent || '').trim();
  if (!url || url === '--') return;
  copyTextToClipboard(url).then(() => {
    showToast('URL copiada!');
  }).catch(() => {
    showToast('Falha ao copiar');
  });
}

function copySanitizedReport() {
  const { title, what } = getReportParams();
  const btn = document.getElementById('btnCopyReport');
  btn.disabled = true;
  fetch('/api/report-issue', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ title, what })
  }).then(r => r.json()).then(data => {
    btn.disabled = false;
    if (data && data.excerpt) {
      const markdown = `### ${data.title || 'Relatório de Erro'}\n\n**Plataforma:** ${data.platform || 'PlayStation 5'}\n**Versão:** v${data.release || '{{XC_APP_VERSION}}'}\n**Firmware:** ${data.firmware || 'N/A'}\n\n**O que aconteceu:**\n${what || 'Relatório enviado via WebUI'}\n\n\`\`\`\n${data.excerpt}\n\`\`\``;
      copyTextToClipboard(markdown).then(() => {
        showToast('Relatório copiado para a área de transferência!');
      }).catch(() => {
        const p = document.getElementById('logPreview');
        if (p) {
          p.textContent = markdown;
          p.scrollIntoView({ behavior: 'smooth', block: 'nearest' });
        }
        if (typeof isDualScreen !== 'undefined' && isDualScreen) {
          showToast('Relatório preparado no campo abaixo para cópia!');
          return;
        }
        try {
          window.prompt('Copie o relatório abaixo (Ctrl+C / Toque longo):', markdown);
          showToast('Relatório preparado!');
        } catch (_) {
          showToast('Relatório preparado no campo abaixo para cópia!');
        }
      });
    } else {
      showToast('Erro ao gerar relatório.');
    }
  }).catch(e => {
    btn.disabled = false;
    showToast('Falha ao copiar: ' + e);
  });
}

function previewReport() {
  const { title, what } = getReportParams();
  const p = document.getElementById('logPreview');
  p.textContent = 'Carregando resumo do relatório sanitizado...';
  fetch('/api/report-issue', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ title, what })
  }).then(r => r.json()).then(data => {
    if (data && data.excerpt) {
      p.textContent = `=== RELATÓRIO PREPARADO ===\nTítulo: ${data.title}\nPlataforma: ${data.platform}\nVersão: v${data.release}\nFirmware: ${data.firmware}\n\n${data.excerpt}`;
    } else {
      p.textContent = 'Nenhum dado retornado.';
    }
  }).catch(e => {
    p.textContent = 'Erro ao carregar pré-visualização: ' + e;
  });
}

function applyPlatformAdaptation(s) {
  const sub = document.getElementById('brandSubtitle');
  if (sub && s.platform) {
    sub.textContent = 'Smartglass WebUI \u00B7 ' + s.platform;
  }
  const rowUsb = document.getElementById('rowUsbControllers');
  if (rowUsb && s.isPS4 !== undefined) {
    rowUsb.style.display = s.isPS4 ? 'flex' : 'none';
  }
  const padName = (s.isPS4 && !s.isPS5) ? 'DualShock 4' : 'DualSense';
  const lblLightBar = document.getElementById('lblLightBar');
  if (lblLightBar) lblLightBar.textContent = 'Barra de Luz do Gamepad';
  const optVoiceAuto = document.getElementById('optVoiceAuto');
  if (optVoiceAuto) {
    const useGenericVoice = (typeof isDualScreen !== 'undefined' && isDualScreen && !s.hasTouchpad && !s.isPS4 && !s.isPS5);
    optVoiceAuto.textContent = useGenericVoice ? 'Auto (Gamepad)' : ('Auto (' + padName + ')');
  }
  const lblPadSpeaker = document.getElementById('lblPadSpeaker');
  if (lblPadSpeaker) lblPadSpeaker.textContent = 'Alto-falante do Gamepad';
  const btnSubPad = document.getElementById('btnSubPad');
  if (btnSubPad) {
    const dsLbl = btnSubPad.querySelector('.ds-sub-lbl');
    if (dsLbl) dsLbl.textContent = 'Gamepad';
    else btnSubPad.textContent = '\uD83C\uDFAE Gamepad';
  }
  const h2RemapPad = document.getElementById('h2RemapPad');
  if (h2RemapPad) h2RemapPad.textContent = '\uD83C\uDFAE Remapeamento de Botões (Gamepad)';
  const h2RemapTouch = document.getElementById('h2RemapTouch');
  if (h2RemapTouch) h2RemapTouch.textContent = '\uD83D\uDC46 Atalhos do Touchpad (Gamepad)';

  const hideSpeaker = (s.isPS5 === false && s.hasLightBar === false) || (typeof isDualScreen !== 'undefined' && isDualScreen && !s.isPS4 && !s.isPS5 && s.hasLightBar === false);
  const rowSpeaker = document.getElementById('rowPadSpeaker');
  if (rowSpeaker) rowSpeaker.style.display = hideSpeaker ? 'none' : '';
  const rowLight = document.getElementById('rowLightBar');
  if (rowLight && s.hasLightBar !== undefined) rowLight.style.display = s.hasLightBar ? '' : 'none';
  const rowTrigVib = document.getElementById('rowTriggerVibration');
  if (rowTrigVib && s.hasTriggerRumble !== undefined) rowTrigVib.style.display = s.hasTriggerRumble ? '' : 'none';
  const rowSmartTrig = document.getElementById('rowSmartTriggers');
  if (rowSmartTrig && s.hasAdaptiveTriggers !== undefined) rowSmartTrig.style.display = s.hasAdaptiveTriggers ? '' : 'none';

  const btnSubTouch = document.getElementById('btnSubTouch');
  const subRemapTouch = document.getElementById('subRemapTouch');
  if (btnSubTouch && s.hasTouchpad !== undefined) {
    const showTouch = !!s.hasTouchpad;
    btnSubTouch.style.display = showTouch ? '' : 'none';
    if (!showTouch && subRemapTouch && subRemapTouch.style.display === 'block') {
      switchRemapSub('pad');
    }
  }
  const btnSubGyro = document.getElementById('btnSubGyro');
  const subRemapGyro = document.getElementById('subRemapGyro');
  if (btnSubGyro && s.hasGyro !== undefined) {
    const showGyro = !!s.hasGyro;
    btnSubGyro.style.display = showGyro ? '' : 'none';
    if (!showGyro && subRemapGyro && subRemapGyro.style.display === 'block') {
      switchRemapSub('pad');
    }
  }
}

function applyLoadedSettings(s) {
  currentSettings = Object.assign(currentSettings, s);
  if (typeof setSmartGlassLanguage === 'function' && (s.resolvedLanguage || s.language)) {
    setSmartGlassLanguage(s.resolvedLanguage || s.language);
  }
  applyPlatformAdaptation(s);
  if (s.settingsVersion !== undefined) lastSettingsVersion = s.settingsVersion;
  if (s.query !== undefined && document.activeElement !== searchInput) searchInput.value = s.query;
  if (s.tab) {
    currentSearchTab = s.tab;
  }
  if (s.filters) {
    if (s.filters.wishlist !== undefined) {
      currentFilters.wishlist = !!s.filters.wishlist;
      const el = document.getElementById('chipWishlist');
      if (el) el.classList.toggle('active', currentFilters.wishlist);
    }
    if (s.filters.free !== undefined) {
      currentFilters.free = !!s.filters.free;
      const el = document.getElementById('chipFree');
      if (el) el.classList.toggle('active', currentFilters.free);
    }
    if (s.filters.cheapest !== undefined) {
      currentFilters.cheapest = !!s.filters.cheapest;
      const el = document.getElementById('chipCheapest');
      if (el) el.classList.toggle('active', currentFilters.cheapest);
    }
    if (s.filters.mouseKeyboard !== undefined) {
      currentFilters.mouseGP = !!s.filters.mouseKeyboard;
      currentFilters.mouseLib = !!s.filters.mouseKeyboard;
      const elGP = document.getElementById('chipMouseGP');
      if (elGP) elGP.classList.toggle('active', currentFilters.mouseGP);
      const elLib = document.getElementById('chipMouseLib');
      if (elLib) elLib.classList.toggle('active', currentFilters.mouseLib);
    }
    if (s.filters.plan !== undefined) {
      currentFilters.plan = s.filters.plan;
      const sel = document.getElementById('filterPlan');
      if (sel) sel.value = s.filters.plan;
      const wrap = document.getElementById('chipSelectPlan');
      if (wrap) wrap.classList.toggle('active', s.filters.plan > 0);
    }
    if (s.filters.console !== undefined) {
      currentFilters.consoleGP = s.filters.console;
      currentFilters.consoleLib = s.filters.console;
      const selGP = document.getElementById('filterConsoleGP');
      if (selGP) selGP.value = s.filters.console;
      const selLib = document.getElementById('filterConsoleLib');
      if (selLib) selLib.value = s.filters.console;
      const wrapGP = document.getElementById('chipSelectConsoleGP');
      if (wrapGP) wrapGP.classList.toggle('active', s.filters.console > 0);
      const wrapLib = document.getElementById('chipSelectConsoleLib');
      if (wrapLib) wrapLib.classList.toggle('active', s.filters.console > 0);
    }
    if (s.filters.mode !== undefined) {
      currentFilters.modeGP = s.filters.mode;
      currentFilters.modeLib = s.filters.mode;
      const selGP = document.getElementById('filterModeGP');
      if (selGP) selGP.value = s.filters.mode;
      const selLib = document.getElementById('filterModeLib');
      if (selLib) selLib.value = s.filters.mode;
      const wrapGP = document.getElementById('chipSelectModeGP');
      if (wrapGP) wrapGP.classList.toggle('active', s.filters.mode > 0);
      const wrapLib = document.getElementById('chipSelectModeLib');
      if (wrapLib) wrapLib.classList.toggle('active', s.filters.mode > 0);
    }
    if (s.filters.language !== undefined) {
      currentFilters.langGP = s.filters.language;
      currentFilters.langLib = s.filters.language;
      const selGP = document.getElementById('filterLangGP');
      if (selGP) selGP.value = s.filters.language;
      const selLib = document.getElementById('filterLangLib');
      if (selLib) selLib.value = s.filters.language;
      const wrapGP = document.getElementById('chipSelectLangGP');
      if (wrapGP) wrapGP.classList.toggle('active', s.filters.language > 0);
      const wrapLib = document.getElementById('chipSelectLangLib');
      if (wrapLib) wrapLib.classList.toggle('active', s.filters.language > 0);
    }
  }
  if (s.maxBitrateMbps !== undefined) {
    const el = document.getElementById('inputBitrate');
    if (el) {
      const sliderVal = (s.maxBitrateMbps <= 0 || s.maxBitrateMbps >= 100) ? 76 : Math.min(75, Math.max(5, s.maxBitrateMbps));
      el.value = sliderVal;
      onBitrateInput(sliderVal);
    }
  }
  if (s.fpsLimit !== undefined) {
    const el = document.getElementById('selectFpsLimit');
    if (el) el.value = s.fpsLimit;
  }
  if (s.highRefresh !== undefined) {
    const el = document.getElementById('check120Hz');
    if (el) el.checked = !!s.highRefresh;
  }
  applyGyroResponse(s);
  if (s.resolution !== undefined) {
    const opt1440 = document.getElementById('optRes1440');
    if (opt1440) opt1440.hidden = opt1440.disabled = (s.allow1440 === false && s.resolution !== '1440p');
    const el = document.getElementById('selectResolution');
    if (el) el.value = s.resolution;
  }
  if (s.streamAspect !== undefined) {
    const el = document.getElementById('selectStreamAspect');
    if (el) el.value = String(s.streamAspect);
  }
  if (s.sharpness !== undefined) {
    const el = document.getElementById('inputCas');
    if (el) { el.value = s.sharpness; updateCasLabel(s.sharpness); }
  }
  if (s.upscaler !== undefined) {
    const el = document.getElementById('selectUpscaler');
    if (el) el.value = s.upscaler;
  }
  if (s.deband !== undefined) {
    const el = document.getElementById('selectDeband');
    if (el) el.value = s.deband;
  }
  if (s.padSpeakerVolume !== undefined) {
    const el = document.getElementById('inputPadSpeaker');
    if (el) { el.value = s.padSpeakerVolume; document.getElementById('valPadSpeaker').textContent = s.padSpeakerVolume + '%'; }
  }
  if (s.triggerProfile !== undefined) {
    const el = document.getElementById('selectSmartTriggers');
    if (el) el.value = s.triggerProfile;
  }
  if (s.deadzoneLeft !== undefined) {
    const el = document.getElementById('inputDeadzoneL');
    if (el) { el.value = s.deadzoneLeft; document.getElementById('valDeadzoneL').textContent = s.deadzoneLeft + '%'; }
  }
  if (s.deadzoneRight !== undefined) {
    const el = document.getElementById('inputDeadzoneR');
    if (el) { el.value = s.deadzoneRight; document.getElementById('valDeadzoneR').textContent = s.deadzoneRight + '%'; }
  }
  if (s.triggerStrength !== undefined) {
    const el = document.getElementById('inputTriggerStrength');
    if (el) { el.value = s.triggerStrength; document.getElementById('valTriggerStrength').textContent = s.triggerStrength; }
  }
  if (s.lightBarMode !== undefined) {
    const el = document.getElementById('selectLightBarMode');
    if (el) el.value = s.lightBarMode;
    onLightBarModeChange();
  }
  if (s.lightBarColour) {
    const el = document.getElementById('inputLightBarColor');
    if (el) el.value = s.lightBarColour;
  }
  if (s.queueReadyAlert !== undefined) {
    const el = document.getElementById('checkQueueAlert');
    if (el) el.checked = !!s.queueReadyAlert;
  }
  if (s.usbControllers !== undefined) {
    const el = document.getElementById('checkUsbControllers');
    if (el) el.checked = !!s.usbControllers;
  }
  {
    const row = document.getElementById('rowGuitarStrum');
    if (row) row.style.display = s.guitarConnected ? 'flex' : 'none';
    const el = document.getElementById('checkGuitarStrum');
    if (el && s.guitarStrum !== undefined) el.checked = !!s.guitarStrum;
  }
  if (s.videoDecoder !== undefined) {
    const el = document.getElementById('selectVideoDecoder');
    if (el) el.value = s.videoDecoder;
  }
  if (s.uiScale !== undefined) {
    const el = document.getElementById('selectUiScale');
    if (el) el.value = String(s.uiScale);
  }
  if (s.language !== undefined || s.resolvedLanguage !== undefined) {
    const el = document.getElementById('selectLanguage');
    const norm = normalizeUiLanguage(s.language) || normalizeUiLanguage(s.resolvedLanguage);
    if (el && norm && Array.from(el.options).some(o => o.value === norm)) {
      el.value = norm;
    }
  }
  if (s.storeCountry !== undefined) {
    const el = document.getElementById('selectStoreCountry');
    if (el) el.value = s.storeCountry;
  }
  if (s.voiceRouting !== undefined) {
    const el = document.getElementById('selectVoiceRouting');
    if (el) el.value = s.voiceRouting;
  }
  applySearchTabUI(currentSearchTab);
  updateSearchStatusText();
  renderPadMap();
  renderKeyMap();
  renderAllTouchpadGrids(s.touchpadShortcuts);
}

function syncFromHost() {
  loadAllSettingsFromServer();
}

function loadAllSettingsFromServer() {
  if (!psboxAuthReady || pairingModalOpen) return;
  fetch('/api/settings').then(r => {
    if (!r.ok) throw new Error('HTTP ' + r.status);
    return r.json();
  }).then(s => {
    applyLoadedSettings(s);
    setTimeout(() => { isInitializing = false; }, 250);
  }).catch(() => {
    renderPadMap();
    renderKeyMap();
    renderAllTouchpadGrids(currentSettings.touchpadShortcuts);
    setTimeout(() => { isInitializing = false; }, 250);
  });
}
loadAllSettingsFromServer();

// --- Virtual Gamepad & Streaming Polling ---
let activePlayer = 1;
const padState = {
  btnA: false, btnB: false, btnX: false, btnY: false,
  dpadUp: false, dpadDown: false, dpadLeft: false, dpadRight: false,
  btnL1: false, btnR1: false, btnL3: false, btnR3: false,
  btnView: false, btnMenu: false, btnNexus: false,
  triggerL2: 0.0, triggerR2: 0.0,
  leftStickX: 0.0, leftStickY: 0.0,
  rightStickX: 0.0, rightStickY: 0.0
};
let padSendScheduled = false;

function setVirtualPlayer(p) {
  const prevSlot = activePlayer - 1;
  activePlayer = p;
  for (let i = 1; i <= 4; i++) {
    const btn = document.getElementById('btnPlayer' + i);
    if (btn) btn.classList.toggle('active', p === i);
  }
  const statusEl = document.getElementById('gamepadStatus');
  if (statusEl) {
    statusEl.textContent = 'Controle ativo para Jogador ' + p + (p === 1 ? ' (Principal)' : ' (Co-op Local)');
  }
  sendPadState(true, prevSlot);
}

function toggleGamepadFullscreen() {
  const card = document.getElementById('gamepadCard');
  if (!card) return;
  const isFs = card.classList.contains('gamepad-fullscreen') || document.fullscreenElement === card || document.webkitFullscreenElement === card;
  if (!isFs) {
    card.classList.add('gamepad-fullscreen');
    if (card.requestFullscreen) {
      card.requestFullscreen().catch(() => {});
    } else if (card.webkitRequestFullscreen) {
      try { card.webkitRequestFullscreen(); } catch (_) {}
    }
    if (screen.orientation && screen.orientation.unlock) {
      try { screen.orientation.unlock(); } catch (_) {}
    }
  } else {
    card.classList.remove('gamepad-fullscreen');
    if (document.fullscreenElement || document.webkitFullscreenElement) {
      if (document.exitFullscreen) document.exitFullscreen().catch(() => {});
      else if (document.webkitExitFullscreen) {
        try { document.webkitExitFullscreen(); } catch (_) {}
      }
    }
    if (screen.orientation && screen.orientation.unlock) {
      try { screen.orientation.unlock(); } catch (_) {}
    }
  }
  setTimeout(updateGamepadScale, 20);
  setTimeout(updateGamepadScale, 150);
}

document.addEventListener('fullscreenchange', () => {
  const card = document.getElementById('gamepadCard');
  if (card && !document.fullscreenElement && !document.webkitFullscreenElement) {
    card.classList.remove('gamepad-fullscreen');
  }
  setTimeout(updateGamepadScale, 30);
});
document.addEventListener('webkitfullscreenchange', () => {
  const card = document.getElementById('gamepadCard');
  if (card && !document.fullscreenElement && !document.webkitFullscreenElement) {
    card.classList.remove('gamepad-fullscreen');
  }
  setTimeout(updateGamepadScale, 30);
});

function sendPadState(activeSwitch = false, prevPlayer = -1) {
  if (!psboxAuthReady || pairingModalOpen) return;
  const payload = { player: activePlayer, activeSwitch: !!activeSwitch, ...padState };
  if (prevPlayer !== null && prevPlayer !== undefined && prevPlayer >= 0 && prevPlayer < 4 && prevPlayer !== (activePlayer - 1)) {
    payload.prevPlayer = prevPlayer;
  }
  if (ws && ws.readyState === WebSocket.OPEN) {
    ws.send(JSON.stringify(payload));
  } else {
    fetch('/api/gamepad', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload)
    }).catch(() => {});
  }
}

function schedulePadSend() {
  if (padSendScheduled) return;
  padSendScheduled = true;
  requestAnimationFrame(() => {
    padSendScheduled = false;
    sendPadState(false);
  });
}

// --- PSBox Web Layout Studio State & Engine ---
const defaultLayoutConfig = {
  hapticMs: 14,
  stickSensitivity: 1.0,
  modules: {
    mod_stick_left: { x: 32, y: 97, scale: 1.3 },
    mod_abxy: { x: 712, y: 97, scale: 1.3 },
    mod_dpad: { x: 205, y: 242, scale: 1.05 },
    mod_stick_right: { x: 545, y: 240, scale: 1.2 },
    mod_btn_lt: { x: 10, y: 10, scale: 1.0 },
    mod_btn_lb: { x: 110, y: 11, scale: 1.0 },
    mod_btn_ls: { x: 192, y: 11, scale: 1.0 },
    mod_btn_rs: { x: 669, y: 11, scale: 1.0 },
    mod_btn_rb: { x: 729, y: 11, scale: 1.0 },
    mod_btn_rt: { x: 811, y: 10, scale: 1.0 },
    mod_center_sys: { x: 342, y: 66, scale: 1.0 }
  }
};

let studioLayout = loadStudioLayout();
let isStudioEditing = false;
let activeStudioModuleId = 'mod_stick_left';

function loadStudioLayout() {
  try {
    const raw = localStorage.getItem('psbox_layout_studio_v1');
    if (raw) {
      const parsed = JSON.parse(raw);
      if (parsed && typeof parsed === 'object') {
        return {
          hapticMs: typeof parsed.hapticMs === 'number' ? Math.max(0, Math.min(50, parsed.hapticMs)) : 14,
          stickSensitivity: typeof parsed.stickSensitivity === 'number' ? Math.max(0.5, Math.min(2.0, parsed.stickSensitivity)) : 1.0,
          modules: (parsed.modules && typeof parsed.modules === 'object') ? parsed.modules : {},
          portraitModules: parsed.portraitModules && typeof parsed.portraitModules === 'object' ? parsed.portraitModules : {}
        };
      }
    }
  } catch (_) {}
  return JSON.parse(JSON.stringify(defaultLayoutConfig));
}

function saveStudioLayout() {
  try {
    localStorage.setItem('psbox_layout_studio_v1', JSON.stringify(studioLayout));
    return true;
  } catch (_) {
    return false;
  }
}

function studioModules() {
  if (window.innerWidth > window.innerHeight) return studioLayout.modules;
  return studioLayout.portraitModules ??= {};
}

function studioPositionBounds(element, width, height) {
  const transform = getComputedStyle(element).transform;
  const scale = transform === 'none' ? 1 : new DOMMatrixReadOnly(transform).a;
  const insetX = (scale - 1) * element.offsetWidth / 2;
  const insetY = (scale - 1) * element.offsetHeight / 2;
  return {
    x: insetX,
    y: insetY,
    width: Math.max(0, width - element.offsetWidth * scale),
    height: Math.max(0, height - element.offsetHeight * scale)
  };
}

function applyStudioLayout() {
  const area = document.getElementById('gamepadArea');
  const modules = studioModules();
  const landscape = modules === studioLayout.modules;
  const baseWidth = landscape ? 915 : 412;
  const baseHeight = landscape ? 428 : 680;
  const width = area.offsetWidth;
  const height = area.offsetHeight;
  const responsive = area.closest('.responsive-gamepad') && width;

  area.querySelectorAll('.gamepad-module:not(#mod_player_bar)').forEach(el => {
    const conf = modules[el.id];
    const scale = conf?.scale;
    if (Number.isFinite(scale)) el.style.setProperty('transform', `scale(${scale})`, 'important');
    else el.style.removeProperty('transform');
    el.style.removeProperty('left');
    el.style.removeProperty('top');
    if (!responsive && !Number.isFinite(conf?.relativeX) && !Number.isFinite(conf?.relativeY)) {
      if (Number.isFinite(conf?.x)) el.style.setProperty('left', `${conf.x}px`, 'important');
      if (Number.isFinite(conf?.y)) el.style.setProperty('top', `${conf.y}px`, 'important');
      return;
    }

    const base = studioPositionBounds(el, baseWidth, baseHeight);
    const bounds = studioPositionBounds(el, width || baseWidth, height || baseHeight);
    const x = conf?.relativeX ?? ((conf?.x ?? el.offsetLeft) - base.x) / (base.width || 1);
    const y = conf?.relativeY ?? ((conf?.y ?? el.offsetTop) - base.y) / (base.height || 1);
    el.style.setProperty('left', `${bounds.x + bounds.width * Math.max(0, Math.min(1, x))}px`, 'important');
    el.style.setProperty('top', `${bounds.y + bounds.height * Math.max(0, Math.min(1, y))}px`, 'important');
  });

  if (responsive && landscape && !isStudioEditing) {
    for (const [innerId, outerId, direction] of [['mod_btn_lb', 'mod_btn_lt', 1], ['mod_btn_rb', 'mod_btn_rt', -1]]) {
      const inner = document.getElementById(innerId);
      const outer = document.getElementById(outerId);
      const a = inner.getBoundingClientRect();
      const b = outer.getBoundingClientRect();
      if (a.bottom <= b.top || b.bottom <= a.top || a.right <= b.left || b.right <= a.left) continue;
      const overlap = direction > 0 ? b.right - a.left : a.right - b.left;
      const scale = area.getBoundingClientRect().width / width;
      const offset = parseFloat(inner.style.left) + direction * (overlap + 4) / scale;
      const limits = studioPositionBounds(inner, width, height);
      inner.style.setProperty('left', `${Math.max(limits.x, Math.min(limits.x + limits.width, offset))}px`, 'important');
    }
  }
}

function toggleLayoutStudio() {
  if (isStudioEditing && !saveStudioLayout()) {
    showToast('Não foi possível salvar o layout neste navegador.');
    return;
  }
  isStudioEditing = !isStudioEditing;
  const toolbar = document.getElementById('studioToolbar');
  const card = document.getElementById('gamepadCard');
  const btn = document.getElementById('btnToggleStudio');
  if (toolbar) toolbar.style.display = isStudioEditing ? 'block' : 'none';
  toolbar?.classList.remove('studio-tools-open');
  document.getElementById('btnStudioTools')?.setAttribute('aria-expanded', 'false');
  if (card) card.classList.toggle('studio-editing', isStudioEditing);
  if (btn) {
    btn.classList.toggle('btn-primary', isStudioEditing);
    btn.classList.toggle('btn-secondary', !isStudioEditing);
    btn.innerHTML = isStudioEditing ? '✓ Concluir Edição' : '🎨 Layout Studio';
  }
  if (isStudioEditing) {
    studioLayout = loadStudioLayout();
    selectStudioModule(activeStudioModuleId);
    syncStudioControls();
  } else {
    document.querySelectorAll('.gamepad-module').forEach(m => m.classList.remove('active-module'));
    if (document.fullscreenElement === card?.closest('.content')) {
      card.classList.add('gamepad-fullscreen');
    }
  }
  updateGamepadScale();
}

function toggleStudioTools() {
  const toolbar = document.getElementById('studioToolbar');
  const button = document.getElementById('btnStudioTools');
  button.setAttribute('aria-expanded', String(toolbar.classList.toggle('studio-tools-open')));
  updateGamepadScale();
}

function toggleStudioFullscreen() {
  const content = document.getElementById('tab-gamepad').parentElement;
  if (document.fullscreenElement === content) {
    document.exitFullscreen().catch(() => {});
  } else {
    content.requestFullscreen?.().catch(() => {});
  }
}

function selectStudioModule(modId) {
  activeStudioModuleId = modId;
  const select = document.getElementById('studioModuleSelect');
  if (select && select.value !== modId) select.value = modId;
  document.querySelectorAll('.gamepad-module').forEach(m => {
    m.classList.toggle('active-module', m.id === modId);
  });
  const conf = studioModules()[modId] || { scale: 1.0 };
  const scale = conf.scale !== undefined ? conf.scale : 1.0;
  const slider = document.getElementById('studioScaleSlider');
  if (slider) slider.value = scale.toFixed(2);
  const lbl = document.getElementById('lblModScale');
  if (lbl) lbl.textContent = 'Escala: ' + scale.toFixed(2) + 'x';
}

function onStudioSelectModule(modId) {
  selectStudioModule(modId);
}

function onStudioScaleChange(scale) {
  scale = Math.max(0.8, Math.min(1.6, scale));
  const config = studioModules()[activeStudioModuleId] ??= {};
  config.scale = Math.round(scale * 100) / 100;
  applyStudioLayout();
  const lbl = document.getElementById('lblModScale');
  if (lbl) lbl.textContent = 'Escala: ' + scale.toFixed(2) + 'x';
  saveStudioLayout();
}

function onStudioSensChange(sens) {
  sens = Math.max(0.5, Math.min(2.0, sens));
  studioLayout.stickSensitivity = Math.round(sens * 10) / 10;
  const lbl = document.getElementById('lblStickSens');
  if (lbl) lbl.textContent = 'Sensibilidade: ' + studioLayout.stickSensitivity.toFixed(1) + 'x';
  saveStudioLayout();
}

function onStudioHapticChange(ms) {
  ms = Math.max(0, Math.min(50, ms));
  studioLayout.hapticMs = ms;
  const lbl = document.getElementById('lblHaptic');
  if (lbl) lbl.textContent = 'Haptic: ' + ms + 'ms';
  saveStudioLayout();
}

function testHaptic() {
  const ms = studioLayout.hapticMs !== undefined ? studioLayout.hapticMs : 14;
  if (ms > 0 && navigator.vibrate) {
    try { navigator.vibrate(ms); } catch (_) {}
  }
}

function exportStudioLayout() {
  const json = JSON.stringify(studioLayout, null, 2);
  const blob = new Blob([json], { type: 'application/json' });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = 'psbox_layout_studio_v1.json';
  document.body.appendChild(a);
  a.click();
  document.body.removeChild(a);
  URL.revokeObjectURL(url);
}

function importStudioLayout(event) {
  const file = event.target.files && event.target.files[0];
  if (!file) return;
  const reader = new FileReader();
  reader.onload = (e) => {
    try {
      const parsed = JSON.parse(e.target.result);
      if (parsed && typeof parsed === 'object') {
        if (typeof parsed.hapticMs === 'number') studioLayout.hapticMs = Math.max(0, Math.min(50, parsed.hapticMs));
        if (typeof parsed.stickSensitivity === 'number') studioLayout.stickSensitivity = Math.max(0.5, Math.min(2.0, parsed.stickSensitivity));
        if (parsed.modules && typeof parsed.modules === 'object') {
          studioLayout.modules = parsed.modules;
        }
        studioLayout.portraitModules = parsed.portraitModules && typeof parsed.portraitModules === 'object' ? parsed.portraitModules : {};
        applyStudioLayout();
        saveStudioLayout();
        syncStudioControls();
      }
    } catch (_) {}
  };
  reader.readAsText(file);
  event.target.value = '';
}

function resetStudioLayout() {
  try { localStorage.removeItem('psbox_layout_studio_v1'); } catch (_) {}
  studioLayout = JSON.parse(JSON.stringify(defaultLayoutConfig));
  document.querySelectorAll('.gamepad-module').forEach(m => {
    m.style.removeProperty('left');
    m.style.removeProperty('top');
    m.style.removeProperty('transform');
  });
  applyStudioLayout();
  saveStudioLayout();
  syncStudioControls();
}

function syncStudioControls() {
  const modId = activeStudioModuleId;
  const conf = studioModules()[modId] || { scale: 1.0 };
  const scale = conf.scale !== undefined ? conf.scale : 1.0;
  const scaleSlider = document.getElementById('studioScaleSlider');
  if (scaleSlider) scaleSlider.value = scale.toFixed(2);
  const lblScale = document.getElementById('lblModScale');
  if (lblScale) lblScale.textContent = 'Escala: ' + scale.toFixed(2) + 'x';

  const sens = studioLayout.stickSensitivity !== undefined ? studioLayout.stickSensitivity : 1.0;
  const sensSlider = document.getElementById('studioSensSlider');
  if (sensSlider) sensSlider.value = sens.toFixed(1);
  const lblSens = document.getElementById('lblStickSens');
  if (lblSens) lblSens.textContent = 'Sensibilidade: ' + sens.toFixed(1) + 'x';

  const haptic = studioLayout.hapticMs !== undefined ? studioLayout.hapticMs : 14;
  const hapticSlider = document.getElementById('studioHapticSlider');
  if (hapticSlider) hapticSlider.value = haptic;
  const lblHaptic = document.getElementById('lblHaptic');
  if (lblHaptic) lblHaptic.textContent = 'Haptic: ' + haptic + 'ms';
}

function initStudioDraggableModules() {
  const area = document.getElementById('gamepadArea');
  const viewport = document.getElementById('gamepadScaleContainer');
  if (!area || !viewport) return;
  let drag = null;

  viewport.addEventListener('pointerdown', event => {
    if (!isStudioEditing || drag || event.button !== 0) return;
    const module = event.target.closest('.gamepad-module:not(#mod_player_bar)');
    event.preventDefault();
    viewport.setPointerCapture(event.pointerId);
    drag = {
      id: event.pointerId, module, x: event.clientX, y: event.clientY,
      left: module?.offsetLeft, top: module?.offsetTop, scroll: viewport.scrollTop
    };
    if (module) selectStudioModule(module.id);
  });

  viewport.addEventListener('pointermove', event => {
    if (!drag || event.pointerId !== drag.id) return;
    const module = drag.module;
    const dy = event.clientY - drag.y;
    if (!module) {
      viewport.scrollTop = drag.scroll - dy;
      return;
    }

    const scale = area.getBoundingClientRect().width / area.offsetWidth;
    const bounds = studioPositionBounds(module, area.offsetWidth, area.offsetHeight);
    const x = Math.max(0, Math.min(1, (drag.left + (event.clientX - drag.x) / scale - bounds.x) / (bounds.width || 1)));
    const y = Math.max(0, Math.min(1, (drag.top + dy / scale - bounds.y) / (bounds.height || 1)));
    module.style.setProperty('left', `${bounds.x + x * bounds.width}px`, 'important');
    module.style.setProperty('top', `${bounds.y + y * bounds.height}px`, 'important');
    const config = studioModules()[module.id] ??= {};
    config.relativeX = x;
    config.relativeY = y;
  });

  viewport.addEventListener('lostpointercapture', event => {
    if (!drag || event.pointerId !== drag.id) return;
    if (drag.module) saveStudioLayout();
    drag = null;
  });
}

function bindPadButtons() {
  document.querySelectorAll('[data-btn]').forEach(el => {
    const key = el.getAttribute('data-btn');
    const isTrigger = key === 'triggerL2' || key === 'triggerR2';
    const activeTouches = new Set();

    const setDown = () => {
      if (isStudioEditing) return;
      if (isTrigger) padState[key] = 1.0;
      else padState[key] = true;
      el.classList.add('pressed');
      const haptic = (studioLayout && studioLayout.hapticMs !== undefined) ? studioLayout.hapticMs : 14;
      if (haptic > 0 && navigator.vibrate) {
        try { navigator.vibrate(haptic); } catch (_) {}
      }
      sendPadState(false);
    };

    const setUp = () => {
      if (isStudioEditing) return;
      if (isTrigger) padState[key] = 0.0;
      else padState[key] = false;
      el.classList.remove('pressed');
      sendPadState(false);
    };

    el.addEventListener('touchstart', (e) => {
      e.preventDefault();
      for (let i = 0; i < e.changedTouches.length; i++) {
        activeTouches.add(e.changedTouches[i].identifier);
      }
      setDown();
    }, { passive: false });

    const onTouchEnd = (e) => {
      e.preventDefault();
      for (let i = 0; i < e.changedTouches.length; i++) {
        activeTouches.delete(e.changedTouches[i].identifier);
      }
      if (activeTouches.size === 0) setUp();
    };

    el.addEventListener('touchend', onTouchEnd, { passive: false });
    el.addEventListener('touchcancel', onTouchEnd, { passive: false });
    el.addEventListener('mousedown', (e) => { e.preventDefault(); setDown(); });
    el.addEventListener('mouseup', (e) => { e.preventDefault(); setUp(); });
    el.addEventListener('mouseleave', () => { if (activeTouches.size === 0 && el.classList.contains('pressed')) setUp(); });
  });
}

function setupStick(zoneId, headId, stickKeyX, stickKeyY) {
  const zone = document.getElementById(zoneId);
  const head = document.getElementById(headId);
  if (!zone || !head) return;
  const modParent = zone.closest('.gamepad-module');

  let activeTouchId = null;
  let activePointerId = null;

  function updateStick(clientX, clientY) {
    if (isStudioEditing) return;
    const rect = zone.getBoundingClientRect();
    const maxR = Math.max(28, (rect.width - head.offsetWidth) / 2);
    const cx = rect.left + rect.width / 2;
    const cy = rect.top + rect.height / 2;
    let dx = clientX - cx;
    let dy = clientY - cy;
    const dist = Math.hypot(dx, dy);
    if (dist > maxR) {
      dx = (dx / dist) * maxR;
      dy = (dy / dist) * maxR;
    }
    head.style.transform = `translate(${dx}px, ${dy}px)`;
    const sens = (studioLayout && studioLayout.stickSensitivity !== undefined) ? studioLayout.stickSensitivity : 1.0;
    let normX = (dx / maxR) * sens;
    let normY = (dy / maxR) * sens;
    normX = Math.max(-1.0, Math.min(1.0, normX));
    normY = Math.max(-1.0, Math.min(1.0, normY));
    padState[stickKeyX] = Math.round(normX * 100) / 100;
    padState[stickKeyY] = Math.round(normY * 100) / 100;
    schedulePadSend();
  }

  function resetStick() {
    head.style.transform = 'translate(0px, 0px)';
    padState[stickKeyX] = 0.0;
    padState[stickKeyY] = 0.0;
    activeTouchId = null;
    activePointerId = null;
    sendPadState(false);
  }

  const onTouchStart = (e) => {
    if (isStudioEditing) return;
    e.preventDefault();
    if (activeTouchId === null && e.changedTouches.length > 0) {
      activeTouchId = e.changedTouches[0].identifier;
      updateStick(e.changedTouches[0].clientX, e.changedTouches[0].clientY);
    }
  };

  zone.addEventListener('touchstart', onTouchStart, { passive: false });
  if (modParent && modParent !== zone) {
    modParent.addEventListener('touchstart', onTouchStart, { passive: false });
  }

  window.addEventListener('touchmove', (e) => {
    if (isStudioEditing || activeTouchId === null) return;
    for (let i = 0; i < e.changedTouches.length; i++) {
      if (e.changedTouches[i].identifier === activeTouchId) {
        e.preventDefault();
        updateStick(e.changedTouches[i].clientX, e.changedTouches[i].clientY);
        break;
      }
    }
  }, { passive: false });

  const onTouchEnd = (e) => {
    if (activeTouchId === null) return;
    for (let i = 0; i < e.changedTouches.length; i++) {
      if (e.changedTouches[i].identifier === activeTouchId) {
        resetStick();
        break;
      }
    }
  };
  window.addEventListener('touchend', onTouchEnd, { passive: false });
  window.addEventListener('touchcancel', onTouchEnd, { passive: false });

  // Pointer events with setPointerCapture for smooth dragging to x = 0 (left screen edge)
  const onPointerDown = (e) => {
    if (isStudioEditing) return;
    if (e.pointerType === 'touch') return;
    if (activePointerId === null) {
      activePointerId = e.pointerId;
      try { zone.setPointerCapture(e.pointerId); } catch (_) {}
      updateStick(e.clientX, e.clientY);
    }
  };

  zone.addEventListener('pointerdown', onPointerDown);
  if (modParent && modParent !== zone) {
    modParent.addEventListener('pointerdown', onPointerDown);
  }

  window.addEventListener('pointermove', (e) => {
    if (isStudioEditing || activePointerId === null) return;
    if (e.pointerId === activePointerId) {
      updateStick(e.clientX, e.clientY);
    }
  });

  const onPointerUp = (e) => {
    if (activePointerId !== null && e.pointerId === activePointerId) {
      resetStick();
    }
  };
  window.addEventListener('pointerup', onPointerUp);
  window.addEventListener('pointercancel', onPointerUp);

  // Mouse fallback
  let isMouseDown = false;
  zone.addEventListener('mousedown', (e) => {
    if (isStudioEditing) return;
    isMouseDown = true;
    updateStick(e.clientX, e.clientY);
  });
  window.addEventListener('mousemove', (e) => {
    if (isMouseDown) updateStick(e.clientX, e.clientY);
  });
  window.addEventListener('mouseup', () => {
    if (isMouseDown) {
      isMouseDown = false;
      resetStick();
    }
  });
}

bindPadButtons();
setupStick('leftStickZone', 'leftStickHead', 'leftStickX', 'leftStickY');
setupStick('rightStickZone', 'rightStickHead', 'rightStickX', 'rightStickY');

applyStudioLayout();
initStudioDraggableModules();
syncStudioControls();

// Android Dual-Screen companion mode (?dualscreen=1)
const isDualScreen = (function() {
  try {
    return new URLSearchParams(window.location.search).get('dualscreen') === '1';
  } catch (e) {
    return false;
  }
})();

function setDsText(el, ptText) {
  if (!el) return;
  const next = String(ptText == null ? '' : ptText);
  if (el.dataset.dsRaw === next) return;
  el.dataset.dsRaw = next;
  el.textContent = next;
}

function formatDsDuration(sec) {
  const s = Math.max(0, Math.floor(Number(sec || 0)));
  if (s <= 0) return '0m';
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  if (h > 0) return h + 'h ' + m + 'm';
  if (m > 0) return m + 'm';
  return s + 's';
}

function switchDsSettingsSub(sub) {
  const norm = (sub === 'system') ? 'system' : 'video';
  const pane = document.getElementById('tab-settings');
  if (pane) pane.setAttribute('data-ds-sub', norm);
  const map = { video: 'btnDsSetVideo', system: 'btnDsSetSystem' };
  Object.keys(map).forEach(k => {
    const btn = document.getElementById(map[k]);
    if (btn) btn.classList.toggle('active', k === norm);
  });
}

const DS_HELP_ENTRIES = {
  decoder: {
    t: ['Decodificador de Vídeo', 'Video Decoder', 'Decodificador de Video', 'Décodeur Vidéo', 'Videodecoder', 'Decoder Video'],
    b: [
      'GPU (Hardware) usa o decodificador dedicado do chip — menor latência e menos bateria. Use CPU apenas se notar artefatos de vídeo.',
      'GPU (Hardware) uses the dedicated video chip for lower latency and better battery life. Switch to CPU only if you see video artifacts.',
      'GPU (Hardware) usa el decodificador dedicado para menor latencia y menos batería. Usa CPU solo si ves artefactos.',
      'GPU (Matériel) utilise la puce vidéo dédiée pour moins de latence et de batterie. Utilisez CPU uniquement en cas d’artefacts.',
      'GPU (Hardware) nutzt den dedizierten Videochip für geringere Latenz und mehr Akku. Nur bei Bildfehlern auf CPU wechseln.',
      'GPU (Hardware) usa il chip video dedicato per minore latenza e consumo. Usa CPU solo in caso di artefatti.'
    ]
  },
  resolution: {
    t: ['Resolução', 'Resolution', 'Resolución', 'Résolution', 'Auflösung', 'Risoluzione'],
    b: [
      'Define a resolução pedida ao servidor Xbox. Em telas 4:3/portáteis, 720p entrega menor latência e usa menos banda; 1080p aumenta a nitidez.',
      'Sets the stream resolution requested from Xbox. On compact handheld screens, 720p gives lower latency and bandwidth; 1080p improves sharpness.',
      'Define la resolución pedida a Xbox. En pantallas portátiles, 720p ofrece menor latencia; 1080p aumenta la nitidez.',
      'Définit la résolution demandée à Xbox. Sur écran portable, 720p réduit la latence ; 1080p améliore la netteté.',
      'Legt die von Xbox angeforderte Auflösung fest. Auf Handhelds bietet 720p geringere Latenz; 1080p mehr Schärfe.',
      'Imposta la risoluzione richiesta a Xbox. Su schermi portatili 720p riduce la latenza; 1080p aumenta la nitidezza.'
    ]
  },
  aspect: {
    t: ['Proporção da Tela (Jogo)', 'Aspect Ratio (Game)', 'Relación de Aspecto (Juego)', 'Format d’Image (Jeu)', 'Seitenverhältnis (Spiel)', 'Proporzioni Schermo (Gioco)'],
    b: [
      '16:9 preserva a imagem original com barras. Esticar preenche toda a tela (pode achatar). Zoom remove as barras recortando um pouco das laterais.',
      '16:9 keeps the original ratio with bars. Stretch fills the screen (may distort). Zoom removes bars by slightly cropping the edges.',
      '16:9 mantiene la proporción original. Estirar llena la pantalla. Zoom quita las barras recortando ligeramente los bordes.',
      '16:9 conserve le ratio d’origine. Étirer remplit l’écran. Zoom supprime les bandes en recadrant légèrement les bords.',
      '16:9 behält das Originalformat. Strecken füllt den Bildschirm. Zoom entfernt Balken durch leichtes Beschneiden.',
      '16:9 mantiene il formato originale. Adatta riempie lo schermo. Zoom rimuove le bande ritagliando leggermente i bordi.'
    ]
  },
  upscaler: {
    t: ['Upscaler de Imagem', 'Image Upscaler', 'Escalador de Imagen', 'Mise à l’Échelle', 'Bild-Upscaler', 'Upscaler Immagine'],
    b: [
      'FSR 1.0 realça detalhes gerais com baixo custo de GPU. Anime4K enfatiza contornos em jogos estilizados/anime. "+ Clean-up" suaviza compressão.',
      'FSR 1.0 sharpens general detail with low GPU cost. Anime4K enhances outlines in stylized/anime games. "+ Clean-up" reduces compression noise.',
      'FSR 1.0 realza detalles generales. Anime4K destaca contornos en juegos estilizados. "+ Clean-up" suaviza la compresión.',
      'FSR 1.0 améliore les détails généraux. Anime4K renforce les contours. « + Clean-up » atténue la compression.',
      'FSR 1.0 schärft allgemeine Details. Anime4K betont Konturen. „+ Clean-up“ reduziert Kompressionsartefakte.',
      'FSR 1.0 migliora i dettagli generali. Anime4K esalta i contorni. "+ Clean-up" attenua la compressione.'
    ]
  },
  deband: {
    t: ['Suavização (Deband)', 'Smoothing (Deband)', 'Suavizado (Deband)', 'Lissage (Deband)', 'Glättung (Deband)', 'Sfumatura (Deband)'],
    b: [
      'Reduz faixas de cor em céus e áreas escuras causadas pela compressão do vídeo. "Auto" ou "Baixa" são recomendados.',
      'Reduces color banding in skies and dark areas caused by video compression. "Auto" or "Low" are recommended.',
      'Reduce las bandas de color en cielos y sombras causadas por la compresión. Se recomienda "Auto" o "Baja".',
      'Réduit les bandes de couleur dans les ciels et zones sombres. « Auto » ou « Faible » sont recommandés.',
      'Reduziert Farbabstufungen in dunklen Bereichen. „Auto“ oder „Niedrig“ werden empfohlen.',
      'Riduce le bande di colore in cieli e aree scure. Consigliato "Auto" o "Bassa".'
    ]
  },
  fps: {
    t: ['Limitador de FPS', 'FPS Limiter', 'Limitador de FPS', 'Limiteur de FPS', 'FPS-Begrenzer', 'Limitatore FPS'],
    b: [
      'Limita a taxa máxima de quadros exibidos. 60 FPS ou Ilimitado é o ideal para a maioria dos jogos; 30 FPS economiza bateria.',
      'Caps the maximum rendered frame rate. 60 FPS or Unlimited is best for most games; 30 FPS saves battery.',
      'Limita los FPS máximos. 60 FPS o Ilimitado es ideal; 30 FPS ahorra batería.',
      'Limite la fréquence d’images. 60 FPS ou Illimité est idéal ; 30 FPS économise la batterie.',
      'Begrenzt die maximale Bildrate. 60 FPS oder Unbegrenzt ist ideal; 30 FPS spart Akku.',
      'Limita gli FPS massimi. 60 FPS o Illimitato è ideale; 30 FPS risparmia batteria.'
    ]
  },
  cas: {
    t: ['Nitidez CAS', 'CAS Sharpness', 'Nitidez CAS', 'Netteté CAS', 'CAS-Schärfe', 'Nitidezza CAS'],
    b: [
      'Controla a intensidade do filtro de nitidez adaptativa (Contrast Adaptive Sharpening) aplicado sobre o vídeo.',
      'Controls the strength of Contrast Adaptive Sharpening applied on top of the video stream.',
      'Controla la intensidad del filtro de nitidez adaptativa aplicado sobre el video.',
      'Contrôle l’intensité de la netteté adaptative (CAS) appliquée à la vidéo.',
      'Steuert die Stärke der adaptiven Nachschärfung (CAS) im Videostream.',
      'Controlla l’intensità della nitidezza adattiva (CAS) applicata al video.'
    ]
  },
  bitrate: {
    t: ['Bitrate Máximo', 'Max Bitrate', 'Bitrate Máximo', 'Débit Maximal', 'Max. Bitrate', 'Bitrate Massimo'],
    b: [
      'Define o teto de bitrate de 5 a 75 Mbps (em passos de 1 Mbps) para otimizar conforme sua rede. A última posição (Auto) usa o teto nativo do serviço.',
      'Sets the bitrate ceiling from 5 to 75 Mbps (1 Mbps steps) to tune for your network. The last position (Auto) uses the service native cap.',
      'Define el tope de bitrate de 5 a 75 Mbps (pasos de 1 Mbps) para tu red. La última posición (Auto) usa el límite nativo del servicio.',
      'Définit le plafond de 5 à 75 Mbps (par pas de 1 Mbps) selon votre réseau. La dernière position (Auto) suit le plafond du service.',
      'Legt die Bitrate von 5 bis 75 Mbps (1-Mbps-Schritte) fest. Die letzte Position (Auto) nutzt das Standardlimit des Dienstes.',
      'Imposta il limite da 5 a 75 Mbps (passi di 1 Mbps) per la tua rete. L’ultima posizione (Auto) usa il limite nativo del servizio.'
    ]
  },
  hz120: {
    t: ['Modo 120 Hz (VRR)', '120 Hz Mode (VRR)', 'Modo 120 Hz (VRR)', 'Mode 120 Hz (VRR)', '120-Hz-Modus (VRR)', 'Modalità 120 Hz (VRR)'],
    b: [
      'Ativa taxa de atualização de 120 Hz em telas compatíveis para menor latência de entrada. Não tem efeito em telas de 60 Hz.',
      'Enables 120 Hz refresh rate on supported displays for lower input latency. Has no effect on 60 Hz panels.',
      'Activa 120 Hz en pantallas compatibles para menor latencia. No afecta pantallas de 60 Hz.',
      'Active 120 Hz sur les écrans compatibles pour réduire la latence. Sans effet sur les écrans 60 Hz.',
      'Aktiviert 120 Hz auf kompatiblen Displays für geringere Latenz. Auf 60-Hz-Displays ohne Wirkung.',
      'Attiva 120 Hz su schermi compatibili per minore latenza. Nessun effetto su pannelli a 60 Hz.'
    ]
  },
  language: {
    t: ['Idioma', 'Language', 'Idioma', 'Langue', 'Sprache', 'Lingua'],
    b: [
      'Define o idioma da interface principal, do catálogo e da tela SmartGlass. "Auto" segue o idioma do sistema.',
      'Sets the language of the main app UI, catalog, and SmartGlass screen. "Auto" follows the system language.',
      'Define el idioma de la app, del catálogo y de SmartGlass. "Auto" sigue el idioma del sistema.',
      'Définit la langue de l’app, du catalogue et de SmartGlass. « Auto » suit la langue du système.',
      'Legt die Sprache von App, Katalog und SmartGlass fest. „Auto“ folgt der Systemsprache.',
      'Imposta la lingua dell’app, del catalogo e di SmartGlass. "Auto" segue la lingua di sistema.'
    ]
  },
  country: {
    t: ['País da loja', 'Store Country', 'País de la tienda', 'Pays de la boutique', 'Store-Land', 'Paese dello store'],
    b: [
      'Altera apenas o catálogo, preços e moeda exibidos na loja. Não muda a região de streaming do xCloud.',
      'Changes only the catalog, prices, and currency shown in the store. Does not change your xCloud streaming region.',
      'Cambia solo el catálogo, precios y moneda de la tienda. No altera la región de streaming.',
      'Change uniquement le catalogue, les prix et la devise. Ne change pas la région de streaming.',
      'Ändert nur Katalog, Preise und Währung im Store. Die Streaming-Region bleibt unverändert.',
      'Cambia solo catalogo, prezzi e valuta nello store. Non cambia la regione di streaming.'
    ]
  },
  uiscale: {
    t: ['Tamanho da Interface', 'UI Scale', 'Tamaño de Interfaz', 'Taille de l’Interface', 'UI-Größe', 'Dimensione Interfaccia'],
    b: [
      'Ajusta o tamanho dos textos e cartões na tela principal do PSBox para melhor leitura em telas pequenas ou TVs.',
      'Scales text and cards on the main PSBox screen for easier reading on compact screens or TVs.',
      'Ajusta el tamaño de textos y tarjetas en la pantalla principal para mejor lectura.',
      'Ajuste la taille des textes et cartes sur l’écran principal pour une meilleure lisibilité.',
      'Skaliert Texte und Kacheln auf dem Hauptbildschirm für bessere Lesbarkeit.',
      'Regola la dimensione di testi e schede sullo schermo principale per una migliore leggibilità.'
    ]
  },
  voice: {
    t: ['Saída do Chat de Voz', 'Voice Chat Output', 'Salida de Chat de Voz', 'Sortie Chat Vocal', 'Sprachchat-Ausgabe', 'Uscita Chat Vocale'],
    b: [
      'Define se o áudio do chat de voz sai automaticamente pelo controle/headset ou forçado para TV/alto-falantes.',
      'Chooses whether voice chat routes automatically to controller/headset or directly to TV/speakers.',
      'Define si el chat de voz sale automáticamente o por TV/altavoces.',
      'Choisit la sortie du chat vocal : automatique ou TV/haut-parleurs.',
      'Legt fest, ob Sprachchat automatisch oder über TV/Lautsprecher ausgegeben wird.',
      'Sceglie se la chat vocale esce in automatico o su TV/altoparlanti.'
    ]
  },
  queuealert: {
    t: ['Aviso Sonoro de Fila', 'Queue Sound Alert', 'Alerta Sonora de Cola', 'Alerte Sonore de File', 'Warteschlangen-Warnton', 'Avviso Sonoro Coda'],
    b: [
      'Emite um alerta sonoro e vibração assim que a fila do xCloud termina e o jogo fica pronto para começar.',
      'Plays a sound and rumble alert as soon as the xCloud queue finishes and your game is ready.',
      'Emite una alerta sonora y vibración cuando termina la cola de xCloud y el juego está listo.',
      'Joue une alerte sonore et une vibration dès que la file xCloud se termine.',
      'Gibt einen Ton und Vibration aus, sobald die xCloud-Warteschlange beendet ist.',
      'Riproduce un avviso sonoro e vibrazione appena termina la coda xCloud.'
    ]
  },
  stat_fps: {
    t: ['FPS (Quadros por Segundo)', 'FPS (Frames Per Second)', 'FPS (Cuadros por Segundo)', 'FPS (Images par Seconde)', 'FPS (Bilder pro Sekunde)', 'FPS (Fotogrammi al Secondo)'],
    b: [
      'Quantos quadros de vídeo estão sendo exibidos a cada segundo. 60 FPS estáveis significam imagem fluida e responsiva; quedas frequentes indicam rede instável ou carga no aparelho.',
      'How many video frames are displayed each second. A steady 60 FPS feels smooth and responsive; frequent drops point to network hiccups or device load.',
      'Cuántos fotogramas de vídeo se muestran cada segundo. 60 FPS estables ofrecen fluidez; caídas frecuentes indican red inestable o carga del dispositivo.',
      'Nombre d’images affichées par seconde. 60 FPS constants assurent une image fluide ; des chutes fréquentes indiquent un réseau instable ou une charge matérielle.',
      'Wie viele Videobilder pro Sekunde angezeigt werden. Stabile 60 FPS sorgen für flüssiges Gameplay; häufige Einbrüche deuten auf Netz- oder Gerätelast hin.',
      'Quanti fotogrammi video vengono mostrati ogni secondo. 60 FPS stabili garantiscono fluidità; cali frequenti indicano rete instabile o carico del dispositivo.'
    ]
  },
  stat_res: {
    t: ['Resolução do Stream', 'Stream Resolution', 'Resolución del Stream', 'Résolution du Flux', 'Stream-Auflösung', 'Risoluzione dello Stream'],
    b: [
      'Resolução real do vídeo enviado pelo servidor Xbox (ex.: 1280×720 ou 1920×1080). Em telas compactas, 720p mantém ótima nitidez com menos latência e calor.',
      'Actual video resolution sent by the Xbox server (e.g. 1280×720 or 1920×1080). On compact handheld screens, 720p stays sharp with lower latency and heat.',
      'Resolución real del vídeo enviado por el servidor Xbox (p. ej. 1280×720 o 1920×1080). En pantallas compactas, 720p mantiene gran nitidez con menor latencia y calor.',
      'Résolution réelle de la vidéo envoyée par le serveur Xbox (ex. 1280×720 ou 1920×1080). Sur petit écran, le 720p reste net avec moins de latence et de chauffe.',
      'Tatsächliche Videoauflösung vom Xbox-Server (z. B. 1280×720 oder 1920×1080). Auf kompakten Handhelds bleibt 720p scharf bei weniger Latenz und Wärme.',
      'Risoluzione video reale inviata dal server Xbox (es. 1280×720 o 1920×1080). Su schermi compatti, il 720p resta nitido con meno latenza e calore.'
    ]
  },
  stat_bitrate: {
    t: ['Bitrate (Taxa de Dados)', 'Bitrate', 'Bitrate (Tasa de Datos)', 'Débit Vidéo (Bitrate)', 'Bitrate (Datenrate)', 'Bitrate'],
    b: [
      'Quantidade de dados de vídeo recebidos por segundo (em Mbps). Valores maiores deixam cenas rápidas menos pixeladas; o servidor ajusta automaticamente conforme sua conexão.',
      'Amount of video data received per second (in Mbps). Higher values keep fast scenes crisp with fewer compression artifacts; the server adapts it to your connection.',
      'Cantidad de datos de vídeo recibidos por segundo (en Mbps). Valores más altos reducen la compresión en escenas rápidas; el servidor lo ajusta según tu conexión.',
      'Quantité de données vidéo reçues par seconde (en Mbps). Des valeurs plus élevées rendent les scènes rapides plus nettes ; le serveur s’adapte à votre connexion.',
      'Menge der pro Sekunde empfangenen Videodaten (in Mbps). Höhere Werte sorgen für klarere schnelle Szenen; der Server passt sie deiner Verbindung an.',
      'Quantità di dati video ricevuti al secondo (in Mbps). Valori più alti riducono la compressione nelle scene veloci; il server la adatta alla tua connessione.'
    ]
  },
  stat_rtt: {
    t: ['RTT / Ping (Latência de Rede)', 'RTT / Ping (Network Latency)', 'RTT / Ping (Latencia de Red)', 'RTT / Ping (Latence Réseau)', 'RTT / Ping (Netzwerklatenz)', 'RTT / Ping (Latenza di Rete)'],
    b: [
      'Tempo de ida e volta entre seu aparelho e o servidor Xbox (em ms). Abaixo de 30 ms é excelente; 30–60 ms é bom; acima de 80 ms já se nota atraso nos comandos.',
      'Round-trip time between your device and the Xbox server (in ms). Under 30 ms is excellent, 30–60 ms is good, and above 80 ms input lag becomes noticeable.',
      'Tiempo de ida y vuelta entre tu dispositivo y el servidor Xbox (en ms). Menos de 30 ms es excelente, 30–60 ms es bueno y más de 80 ms añade retraso perceptible.',
      'Temps d’aller-retour entre votre appareil et le serveur Xbox (en ms). Moins de 30 ms est excellent, 30–60 ms est bon, au-delà de 80 ms la latence se ressent.',
      'Umlaufzeit zwischen Gerät und Xbox-Server (in ms). Unter 30 ms ist hervorragend, 30–60 ms ist gut, über 80 ms wird Eingabeverzögerung spürbar.',
      'Tempo di andata e ritorno tra dispositivo e server Xbox (in ms). Sotto i 30 ms è ottimo, 30–60 ms è buono, oltre 80 ms il ritardo nei comandi si avverte.'
    ]
  },
  stat_decode: {
    t: ['Tempo de Decodificação', 'Decode Time', 'Tiempo de Decodificación', 'Temps de Décodage', 'Dekodierzeit', 'Tempo di Decodifica'],
    b: [
      'Tempo que o chip de vídeo (VPU/GPU) leva para decodificar cada quadro H.264. Abaixo de 8 ms é ótimo; acima de 16 ms pode causar quedas de FPS ou atraso.',
      'Time your video chip (VPU/GPU) takes to decode each H.264 frame. Under 8 ms is great; above 16 ms can cause frame drops or extra input lag.',
      'Tiempo que tarda el chip de vídeo (VPU/GPU) en decodificar cada cuadro H.264. Menos de 8 ms es ideal; más de 16 ms puede causar caídas de FPS.',
      'Temps mis par la puce vidéo (VPU/GPU) pour décoder chaque image H.264. Sous 8 ms c’est excellent ; au-delà de 16 ms des saccades peuvent apparaître.',
      'Zeit, die der Videochip (VPU/GPU) zum Dekodieren jedes H.264-Bildes braucht. Unter 8 ms ist super; über 16 ms können Ruckler oder Latenz entstehen.',
      'Tempo impiegato dal chip video (VPU/GPU) per decodificare ogni fotogramma H.264. Sotto gli 8 ms è ottimo; oltre i 16 ms può causare cali di FPS.'
    ]
  },
  stat_draw: {
    t: ['Tempo de Desenho GPU', 'GPU Draw Time', 'Tiempo de Dibujo GPU', 'Temps de Rendu GPU', 'GPU-Zeichenzeit', 'Tempo Disegno GPU'],
    b: [
      'Tempo que a GPU leva para aplicar escala, nitidez e enviar o quadro para a tela. Valores entre 1 e 4 ms indicam renderização leve e rápida.',
      'Time the GPU spends scaling, sharpening, and submitting each frame to the screen. Values around 1–4 ms mean lightweight, fast rendering.',
      'Tiempo que la GPU tarda en escalar y enviar cada cuadro a la pantalla. Valores de 1–4 ms indican un renderizado muy ligero y rápido.',
      'Temps passé par le GPU à mettre à l’échelle et afficher chaque image. Des valeurs entre 1 et 4 ms indiquent un rendu rapide et léger.',
      'Zeit, die die GPU für Skalierung und Ausgabe jedes Bildes benötigt. Werte zwischen 1 und 4 ms zeigen ein sehr schnelles, leichtes Rendering.',
      'Tempo impiegato dalla GPU per scalare e inviare ogni fotogramma allo schermo. Valori tra 1 e 4 ms indicano un rendering rapido e leggero.'
    ]
  },
  stat_loss: {
    t: ['Perda de Pacotes na Rede', 'Network Packet Loss', 'Pérdida de Paquetes', 'Perte de Paquets Réseau', 'Netzwerk-Paketverlust', 'Perdita di Pacchetti'],
    b: [
      'Porcentagem de dados perdidos no caminho entre o servidor e o aparelho. Ideal é 0.0%; valores acima de 1% podem gerar congelamentos ou artefatos na imagem.',
      'Percentage of data lost between the server and your device. 0.0% is ideal; values above 1% can cause visual glitches or brief freezes.',
      'Porcentaje de datos perdidos entre el servidor y tu dispositivo. Lo ideal es 0.0%; por encima del 1% pueden aparecer cortes o artefactos visuales.',
      'Pourcentage de données perdues entre le serveur et votre appareil. 0.0% est idéal ; au-delà de 1%, des gels ou artefacts visuels peuvent survenir.',
      'Prozentsatz verlorener Daten zwischen Server und Gerät. 0.0% ist ideal; über 1% können Bildfehler oder kurze Aussetzer auftreten.',
      'Percentuale di dati persi tra il server e il dispositivo. L’ideale è 0.0%; oltre l’1% possono comparire artefatti o brevi blocchi.'
    ]
  },
  stat_session: {
    t: ['Tempo de Sessão', 'Session Duration', 'Duración de la Sesión', 'Durée de la Session', 'Sitzungsdauer', 'Durata Sessione'],
    b: [
      'Tempo decorrido desde o início da transmissão atual do jogo.',
      'Elapsed time since your current cloud gaming session started.',
      'Tiempo transcurrido desde el inicio de la sesión actual de juego en la nube.',
      'Temps écoulé depuis le début de votre session de jeu actuelle.',
      'Verstrichene Zeit seit Beginn deiner aktuellen Cloud-Gaming-Sitzung.',
      'Tempo trascorso dall’inizio della sessione di gioco attuale.'
    ]
  },
  stat_fpschart: {
    t: ['Gráfico de Flutuação de FPS (60s)', 'FPS Fluctuation Chart (60s)', 'Gráfico de Fluctuación de FPS (60s)', 'Graphique de Fluctuation FPS (60s)', 'FPS-Verlaufsdiagramm (60s)', 'Grafico Fluttuazione FPS (60s)'],
    b: [
      'Histórico dos últimos 60 segundos de quadros por segundo. Verde indica fluidez máxima, amarelo alerta quedas moderadas e vermelho indica engasgos visíveis.',
      'History of the last 60 seconds of frames per second. Green shows smooth performance, yellow highlights moderate dips, and red marks noticeable stutters.',
      'Historial de los últimos 60 segundos de FPS. Verde indica fluidez óptima, amarillo caídas moderadas y rojo tirones visibles.',
      'Historique des 60 dernières secondes de FPS. Vert = fluide, jaune = baisse modérée, rouge = saccade visible.',
      'Verlauf der letzten 60 Sekunden FPS. Grün bedeutet flüssig, Gelb mäßige Einbrüche und Rot spürbare Ruckler.',
      'Cronologia degli ultimi 60 secondi di FPS. Verde indica fluidità ottimale, giallo cali moderati e rosso scatti visibili.'
    ]
  },
  stat_qp: {
    t: ['QP (Fator de Compressão)', 'QP (Compression Quality)', 'QP (Calidad de Compresión)', 'QP (Qualité de Compression)', 'QP (Kompressionsqualität)', 'QP (Qualità Compressione)'],
    b: [
      'Mede quanta compressão o servidor Xbox está aplicando no vídeo (0 a 51). Quanto MENOR o número, melhor a nitidez da imagem; entre 20 e 35 é o normal em 720p/1080p.',
      'Measures how heavily the Xbox server is compressing the video (0–51). LOWER is sharper: values around 20–35 are normal for clean 720p/1080p streams.',
      'Mide cuánta compresión aplica el servidor Xbox al vídeo (0–51). Cuanto MENOR sea el número, mayor nitidez; entre 20 y 35 es lo habitual.',
      'Mesure le niveau de compression vidéo appliqué par le serveur Xbox (0–51). Plus le chiffre est BAS, plus l’image est nette (20–35 est normal).',
      'Misst, wie stark der Xbox-Server das Video komprimiert (0–51). JE NIEDRIGER, desto schärfer das Bild; 20–35 ist normal.',
      'Misura il livello di compressione video applicato dal server Xbox (0–51). Più il valore è BASSO, più l’immagine è nitida (20–35 è normale).'
    ]
  },
  stat_onscreen: {
    t: ['Chegada até a Tela', 'Arrival to Screen Latency', 'Llegada a Pantalla', 'Réception jusqu’à l’Écran', 'Empfang bis Anzeige', 'Arrivo allo Schermo'],
    b: [
      'Tempo total desde que o quadro completo chega pela rede até aparecer fisicamente na tela (inclui decodificação, GPU e sincronização 60 Hz do display).',
      'Total time from when the complete frame arrives over the network until it physically appears on screen (includes decode, GPU draw, and 60 Hz display VSync).',
      'Tiempo total desde que llega el cuadro completo por red hasta que se muestra físicamente en pantalla (incluye decodificación, GPU y VSync de 60 Hz).',
      'Temps total entre l’arrivée complète de l’image et son affichage physique à l’écran (décodage, GPU et VSync 60 Hz inclus).',
      'Gesamtzeit vom vollständigen Frame-Empfang bis zur physischen Anzeige auf dem Display (inkl. Dekodierung, GPU und 60-Hz-VSync).',
      'Tempo totale dall’arrivo del fotogramma completo fino alla visualizzazione fisica sullo schermo (inclusi decodifica, GPU e VSync 60 Hz).'
    ]
  },
  stat_glass: {
    t: ['1º Pacote até a Tela', 'First Packet to Screen', '1er Paquete a Pantalla', '1er Paquet à l’Écran', 'Erstes Paket bis Anzeige', '1° Pacchetto allo Schermo'],
    b: [
      'Tempo desde o primeiro pedaço (pacote RTP) do quadro chegar até ele aparecer na tela. Se ficar muito maior que "Até a tela", indica atraso na montagem de pacotes do Wi-Fi.',
      'Time from the very first RTP packet of a frame until it appears on screen. A large gap above "Arrival to Screen" means Wi-Fi jitter slowed packet reassembly.',
      'Tiempo desde que llega el primer paquete RTP del cuadro hasta verse en pantalla. Si es mucho mayor que "A pantalla", indica fluctuación en el Wi-Fi.',
      'Temps écoulé du tout premier paquet RTP jusqu’à l’affichage. Un grand écart avec « Jusqu’à l’écran » indique du jitter Wi-Fi.',
      'Zeit vom allerersten RTP-Paket bis zur Anzeige. Eine große Differenz zu „Bis Anzeige“ weist auf WLAN-Jitter hin.',
      'Tempo dal primo pacchetto RTP del fotogramma fino alla visualizzazione. Un forte scarto rispetto a "Allo schermo" indica jitter Wi-Fi.'
    ]
  },
  stat_skipped: {
    t: ['Quadros Pulados', 'Skipped Frames', 'Cuadros Saltados', 'Images Sautées', 'Übersprungene Frames', 'Fotogrammi Saltati'],
    b: [
      'Quadros antigos descartados propositalmente para manter o atraso mínimo quando vários quadros chegam acumulados após uma oscilação rápida do Wi-Fi.',
      'Stale frames intentionally discarded to snap latency back to minimum when multiple frames arrive bunched together after a brief Wi-Fi hiccup.',
      'Cuadros antiguos descartados a propósito para mantener la latencia mínima cuando llegan varios juntos tras una micro-oscilación del Wi-Fi.',
      'Images en retard volontairement ignorées pour maintenir une latence minimale lorsque plusieurs images arrivent groupées après un micro-ralentissement Wi-Fi.',
      'Veraltete Bilder, die absichtlich verworfen werden, um die Latenz minimal zu halten, wenn nach kurzen WLAN-Schwankungen mehrere Frames gebündelt ankommen.',
      'Fotogrammi vecchi scartati intenzionalmente per mantenere minima la latenza quando più fotogrammi arrivano insieme dopo un breve calo del Wi-Fi.'
    ]
  },
  stat_region: {
    t: ['Região do Servidor', 'Server Region', 'Región del Servidor', 'Région du Serveur', 'Serverregion', 'Regione Server'],
    b: [
      'Data center da Microsoft onde o jogo está rodando na nuvem. Regiões mais próximas de você garantem RTT menor e resposta mais rápida.',
      'Microsoft data center currently running your cloud game. Closer regions give lower RTT and snappier controls.',
      'Centro de datos de Microsoft donde corre tu juego en la nube. Regiones más cercanas ofrecen menor RTT y mejor respuesta.',
      'Centre de données Microsoft exécutant votre jeu dans le cloud. Une région plus proche réduit le RTT et améliore la réactivité.',
      'Microsoft-Rechenzentrum, auf dem dein Spiel läuft. Nähere Regionen bieten geringeren RTT und direktere Steuerung.',
      'Data center Microsoft che esegue il tuo gioco nel cloud. Regioni più vicine offrono RTT più basso e comandi più reattivi.'
    ]
  },
  stat_gap: {
    t: ['Maior Pausa Entre Pacotes', 'Max Packet Gap', 'Mayor Pausa Entre Paquetes', 'Écart Max Entre Paquets', 'Größte Paketlücke', 'Pausa Max Pacchetti'],
    b: [
      'Maior intervalo de silêncio (em ms) entre pacotes de vídeo no último segundo. Pausas acima de 100 ms geralmente indicam interferência ou engasgo do Wi-Fi.',
      'Longest silence (in ms) between video packets in the last second. Gaps over 100 ms usually point to Wi-Fi interference or router congestion.',
      'Mayor intervalo sin recibir paquetes de vídeo en el último segundo (en ms). Pausas mayores a 100 ms suelen indicar interferencia Wi-Fi.',
      'Plus long silence (en ms) entre deux paquets vidéo sur la dernière seconde. Au-delà de 100 ms, cela signale souvent une perturbation Wi-Fi.',
      'Längste Pause (in ms) zwischen Videopaketen in der letzten Sekunde. Lücken über 100 ms deuten meist auf WLAN-Störungen hin.',
      'Intervallo di silenzio più lungo (in ms) tra pacchetti video nell’ultimo secondo. Pause oltre 100 ms indicano spesso interferenze Wi-Fi.'
    ]
  },
  stat_burst: {
    t: ['Rajadas de Quadros', 'Frame Bursts', 'Ráfagas de Cuadros', 'Rafales d’Images', 'Frame-Bursts', 'Raffiche Fotogrammi'],
    b: [
      'Quantos quadros chegaram grudados ao mesmo tempo. Ideal é 1; números maiores indicam que o Wi-Fi segurou pacotes e liberou tudo de uma vez.',
      'How many frames arrived back-to-back at the exact same instant. 1 is ideal; higher numbers mean Wi-Fi held packets and flushed them in a burst.',
      'Cuántos cuadros llegaron pegados al mismo instante. Lo ideal es 1; números mayores indican que el Wi-Fi retuvo paquetes y los soltó de golpe.',
      'Nombre d’images arrivées groupées au même instant. 1 est idéal ; des valeurs plus élevées indiquent une mise en mémoire tampon du Wi-Fi.',
      'Wie viele Frames gleichzeitig gebündelt eintrafen. 1 ist ideal; höhere Werte bedeuten, dass das WLAN Pakete kurz zurückhielt.',
      'Quanti fotogrammi sono arrivati raggruppati nello stesso istante. 1 è ideale; valori più alti indicano pacchetti trattenuti dal Wi-Fi.'
    ]
  },
  stat_framelate: {
    t: ['Atraso do Quadro na Rede', 'Network Frame Delay', 'Retraso de Cuadro en Red', 'Retard d’Image Réseau', 'Netzwerk-Frame-Verzögerung', 'Ritardo Fotogramma Rete'],
    b: [
      'Quanto um quadro atrasou para cruzar a rede em relação ao ritmo esperado de 60 FPS (jitter). Valores baixos deixam a imagem constante.',
      'How late a frame arrived across the network compared to the steady 60 FPS cadence (jitter). Lower values keep pacing rock-solid.',
      'Cuánto se retrasó un cuadro al cruzar la red respecto al ritmo de 60 FPS (jitter). Valores bajos mantienen la fluidez constante.',
      'Retard pris par une image sur le réseau par rapport à la cadence de 60 FPS (jitter). Plus c’est bas, plus le rythme est régulier.',
      'Verspätung eines Frames im Netzwerk gegenüber dem 60-FPS-Takt (Jitter). Niedrige Werte sorgen für gleichmäßiges Frame-Pacing.',
      'Ritardo accumulato da un fotogramma sulla rete rispetto al ritmo di 60 FPS (jitter). Valori bassi garantiscono fluidità costante.'
    ]
  },
  stat_lostrec: {
    t: ['Pacotes Perdidos / Recuperados', 'Packets Lost / Recovered', 'Paquetes Perdidos / Recuperados', 'Paquets Perdus / Récupérés', 'Verlorene / Wiederhergestellte Pakete', 'Pacchetti Persi / Recuperati'],
    b: [
      'Total de pacotes que sumiram na rede vs. quantos o PSBox conseguiu recuperar automaticamente antes de afetar a imagem. Quando os dois números são iguais, nada foi perdido!',
      'Total packets lost in transit vs. how many PSBox automatically recovered before affecting video. When both numbers match, recovery was 100%!',
      'Paquetes perdidos en tránsito frente a los recuperados automáticamente por PSBox. Si ambos números coinciden, la recuperación fue del 100%.',
      'Paquets perdus en transit face à ceux récupérés automatiquement par PSBox. Si les deux chiffres sont égaux, la récupération est de 100 % !',
      'Verlorene Pakete im Vergleich zu automatisch wiederhergestellten. Sind beide Zahlen gleich, war die Wiederherstellung 100 % erfolgreich!',
      'Pacchetti persi in transito rispetto a quelli recuperati automaticamente da PSBox. Se i due numeri coincidono, il recupero è al 100%!'
    ]
  },
  stat_nacks: {
    t: ['Reenvios Pedidos (NACK)', 'Retransmit Requests (NACK)', 'Reenvíos Solicitados (NACK)', 'Demandes de Renvoi (NACK)', 'Neuübertragungen (NACK)', 'Richieste Reinvio (NACK)'],
    b: [
      'Quantas vezes o PSBox pediu ao servidor Xbox para reenviar rapidamente pacotes faltantes (mecanismo NACK do WebRTC).',
      'How many times PSBox asked the Xbox server to quickly resend missing video packets (WebRTC NACK recovery).',
      'Cuántas veces PSBox pidió al servidor Xbox reenviar rápidamente paquetes faltantes (recuperación NACK de WebRTC).',
      'Nombre de fois où PSBox a demandé au serveur Xbox de renvoyer rapidement des paquets manquants (WebRTC NACK).',
      'Wie oft PSBox den Xbox-Server bat, fehlende Videopakete sofort erneut zu senden (WebRTC-NACK).',
      'Quante volte PSBox ha chiesto al server Xbox di reinviare subito pacchetti video mancanti (recupero WebRTC NACK).'
    ]
  },
  stat_netdrop: {
    t: ['Quadros Perdidos na Rede', 'Frames Lost on Network', 'Cuadros Perdidos en Red', 'Images Perdues sur le Réseau', 'Im Netzwerk verlorene Frames', 'Fotogrammi Persi in Rete'],
    b: [
      'Quadros que não puderam ser montados a tempo por perda severa de pacotes. 0 significa que a conexão entregou todos os quadros intactos.',
      'Video frames that could not be assembled in time due to heavy packet loss. 0 means every frame arrived intact.',
      'Cuadros que no pudieron ensamblarse a tiempo por pérdida severa de paquetes. 0 significa que todos llegaron intactos.',
      'Images impossibles à reconstruire à temps suite à une forte perte de paquets. 0 signifie que toutes les images sont arrivées intactes.',
      'Frames, die wegen starkem Paketverlust nicht rechtzeitig zusammengesetzt werden konnten. 0 bedeutet, alle Bilder kamen vollständig an.',
      'Fotogrammi non ricomposti in tempo per grave perdita di pacchetti. 0 significa che tutti i fotogrammi sono arrivati integri.'
    ]
  },
  stat_kf: {
    t: ['Pedidos de Keyframe', 'Keyframe Requests', 'Solicitudes de Keyframe', 'Requêtes de Keyframe', 'Keyframe-Anfragen', 'Richieste Keyframe'],
    b: [
      'Quantas vezes o PSBox solicitou um quadro completo (I-frame) ao servidor para limpar instantaneamente a imagem após alguma perda de pacote.',
      'How many times PSBox requested a full refresh frame (I-frame) from the server to instantly clear visual corruption after packet loss.',
      'Cuántas veces PSBox solicitó un cuadro completo (I-frame) al servidor para restaurar la nitidez tras una pérdida de paquetes.',
      'Nombre de fois où PSBox a demandé une image complète (I-frame) pour corriger immédiatement l’image après une perte réseau.',
      'Wie oft PSBox ein vollständiges Schlüsselbild (I-Frame) anforderte, um Bildfehler nach Paketverlust sofort zu beheben.',
      'Quante volte PSBox ha richiesto un fotogramma completo (I-frame) per ripristinare subito l’immagine dopo perdite di rete.'
    ]
  },
  stat_remb: {
    t: ['Banda Estimada (REMB)', 'Estimated Bandwidth (REMB)', 'Ancho de Banda Estimado (REMB)', 'Bande Passante Estimée (REMB)', 'Geschätzte Bandbreite (REMB)', 'Banda Stimata (REMB)'],
    b: [
      'Teto de velocidade que o cliente informa ao servidor Xbox que sua rede aguenta receber no momento (em Mbps).',
      'Maximum video bitrate ceiling reported to the Xbox server based on what your network can currently sustain (in Mbps).',
      'Límite de velocidad que el cliente informa al servidor Xbox que tu red soporta en este momento (en Mbps).',
      'Plafond de débit vidéo communiqué au serveur Xbox selon la capacité actuelle de votre réseau (en Mbps).',
      'Geschätzte maximale Videobitrate, die dem Xbox-Server entsprechend deiner aktuellen Netzwerkkapazität gemeldet wird (in Mbps).',
      'Limite massimo di bitrate comunicato al server Xbox in base a quanto la tua rete riesce a sostenere ora (in Mbps).'
    ]
  },
  stat_reconnects: {
    t: ['Reconexões', 'Reconnections', 'Reconexiones', 'Reconnexions', 'Wiederverbindungen', 'Riconnessioni'],
    b: [
      'Número de vezes que o PSBox precisou reconectar a sessão WebRTC automaticamente durante o jogo sem fechar sua partida na nuvem.',
      'Number of times PSBox automatically reconnected the WebRTC session mid-game without losing your cloud session.',
      'Número de veces que PSBox reconectó automáticamente la sesión WebRTC sin cerrar tu partida en la nube.',
      'Nombre de reconnexions automatiques de la session WebRTC en cours de partie sans perdre votre jeu dans le cloud.',
      'Wie oft PSBox die WebRTC-Sitzung automatisch neu verbinden musste, ohne dein Cloud-Spiel zu beenden.',
      'Numero di riconnessioni automatiche della sessione WebRTC durante la partita senza perdere il gioco nel cloud.'
    ]
  },
  stat_bad: {
    t: ['Segundos com Problema', 'Problem Seconds', 'Segundos con Problemas', 'Secondes avec Problèmes', 'Problemsekunden', 'Secondi con Problemi'],
    b: [
      'Quantos segundos da sessão tiveram engasgo perceptível (quedas bruscas de FPS, atraso alto ou perda severa). Ideal manter em 0.',
      'How many seconds in this session experienced noticeable stutter, heavy drops, or high delay. 0 means a clean session.',
      'Cuántos segundos de la sesión tuvieron tirones o pérdidas notables. 0 indica una sesión limpia.',
      'Nombre de secondes ayant subi des saccades ou pertes notables durant cette session. 0 indique une session parfaite.',
      'Wie viele Sekunden dieser Sitzung spürbare Ruckler oder hohe Verzögerungen hatten. 0 bedeutet eine fehlerfreie Sitzung.',
      'Quanti secondi della sessione hanno avuto scatti o ritardi evidenti. 0 indica una sessione impeccabile.'
    ]
  },
  stat_late: {
    t: ['Quadros Atrasados / Falhas', 'Late Frames / Decode Failures', 'Cuadros Atrasados / Fallos', 'Images en Retard / Échecs', 'Verspätete Frames / Fehler', 'Fotogrammi in Ritardo / Errori'],
    b: [
      'Quadros que perderam o prazo de exibição / falhas do decodificador de vídeo. 0 / 0 indica decodificação em hardware 100% saudável.',
      'Frames that missed their display deadline / video decoder errors. 0 / 0 means your hardware decoder is running 100% cleanly.',
      'Cuadros que perdieron su plazo de dibujo / errores del decodificador. 0 / 0 indica decodificación por hardware al 100%.',
      'Images ayant manqué leur affichage / erreurs du décodeur vidéo. 0 / 0 confirme un décodage matériel parfaitement sain.',
      'Frames, die ihr Anzeigezeitfenster verpassten / Dekodierfehler. 0 / 0 bestätigt einwandfreie Hardware-Dekodierung.',
      'Fotogrammi fuori tempo massimo / errori del decoder video. 0 / 0 indica una decodifica hardware perfetta.'
    ]
  },
  stat_playtime: {
    t: ['Tempo Total de Jogo', 'Total Playtime', 'Tiempo Total de Juego', 'Temps de Jeu Total', 'Gesamtspielzeit', 'Tempo di Gioco Totale'],
    b: [
      'Soma do tempo jogado pelo PSBox neste aparelho (armazenado localmente no histórico do aplicativo).',
      'Cumulative playtime recorded by PSBox on this device (stored locally in app history).',
      'Tiempo acumulado de juego registrado por PSBox en este dispositivo.',
      'Temps de jeu cumulé enregistré par PSBox sur cet appareil.',
      'Gesamte Spielzeit, die PSBox auf diesem Gerät erfasst hat.',
      'Tempo di gioco complessivo registrato da PSBox su questo dispositivo.'
    ]
  },
  stat_gamescount: {
    t: ['Jogos Jogados', 'Games Played', 'Juegos Jugados', 'Jeux Joués', 'Gespielte Spiele', 'Giochi Giocati'],
    b: [
      'Quantidade de títulos diferentes que você já abriu pelo PSBox neste aparelho.',
      'Number of distinct titles you have launched through PSBox on this device.',
      'Cantidad de títulos diferentes que has abierto en PSBox en este dispositivo.',
      'Nombre de jeux différents lancés via PSBox sur cet appareil.',
      'Anzahl verschiedener Spiele, die du über PSBox auf diesem Gerät gestartet hast.',
      'Numero di titoli diversi avviati tramite PSBox su questo dispositivo.'
    ]
  },
  stat_lofttime: {
    t: ['Tempo no Loft', 'Loft Time', 'Tiempo en el Loft', 'Temps dans le Loft', 'Loft-Zeit', 'Tempo nel Loft'],
    b: [
      'Tempo total passado nos minigames e atividades sociais do PSBox Loft (como Kart e TCG) enquanto aguarda filas ou relaxa.',
      'Total time spent in PSBox Loft minigames and social activities (such as Kart and TCG) while waiting in queues or hanging out.',
      'Tiempo total pasado en los minijuegos y actividades del PSBox Loft (como Kart y TCG).',
      'Temps total passé dans les mini-jeux et activités du PSBox Loft (Kart, TCG, etc.).',
      'Gesamtzeit in den PSBox-Loft-Minispielen und Aktivitäten (wie Kart und TCG).',
      'Tempo totale trascorso nei minigiochi e nelle attività del PSBox Loft (come Kart e TCG).'
    ]
  }
};

function showDsHelp(key) {
  const entry = DS_HELP_ENTRIES[key];
  const modal = document.getElementById('dsHelpModal');
  if (!entry || !modal) return;
  const idx = (typeof sgLangIdx === 'number' && sgLangIdx >= 0) ? (sgLangIdx + 1) : 0;
  const tEl = document.getElementById('dsHelpTitle');
  const bEl = document.getElementById('dsHelpBody');
  if (tEl) tEl.textContent = entry.t[idx] || entry.t[1] || entry.t[0];
  if (bEl) bEl.textContent = entry.b[idx] || entry.b[1] || entry.b[0];
  modal.classList.add('open');
  modal.setAttribute('aria-hidden', 'false');
}

function closeDsHelp() {
  const modal = document.getElementById('dsHelpModal');
  if (!modal) return;
  modal.classList.remove('open');
  modal.setAttribute('aria-hidden', 'true');
}

function switchDsStatsSub(sub) {
  const pane = document.getElementById('tab-stream');
  if (pane) pane.setAttribute('data-ds-stats-sub', sub);
  const map = { summary: 'btnDsStatSummary', video: 'btnDsStatVideo', network: 'btnDsStatNetwork', session: 'btnDsStatSession' };
  Object.keys(map).forEach(k => {
    const btn = document.getElementById(map[k]);
    if (btn) btn.classList.toggle('active', k === sub);
  });
  if (sub === 'summary' && typeof scheduleFpsChartResizeDraw === 'function') {
    scheduleFpsChartResizeDraw();
  }
}

function switchDsPadSub(sub) {
  const pane = document.getElementById('tab-remap');
  if (pane) pane.setAttribute('data-ds-pad-sub', sub);
  const btnT = document.getElementById('btnDsPadTuning');
  const btnB = document.getElementById('btnDsPadButtons');
  if (btnT) btnT.classList.toggle('active', sub === 'tuning');
  if (btnB) btnB.classList.toggle('active', sub === 'buttons');
}

function switchDsLogsSub(sub) {
  const pane = document.getElementById('tab-logs');
  if (pane) pane.setAttribute('data-ds-logs-sub', sub);
  const btnS = document.getElementById('btnDsLogsServices');
  const btnL = document.getElementById('btnDsLogsBug');
  if (btnS) btnS.classList.toggle('active', sub === 'services');
  if (btnL) btnL.classList.toggle('active', sub === 'logs');
}

if (isDualScreen && document.body) {
  document.documentElement.classList.add('dualscreen-root');
  document.body.classList.add('dualscreen');
  const hdrTitle = document.querySelector('header h1');
  if (hdrTitle) hdrTitle.textContent = 'PSBox SmartGlass';

  // Replace Controls sub-tab emoji labels with clean inline SVG + 1-word label in dualscreen
  const dsRemapButtons = {
    btnSubPad: ['<svg viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="2" y="6" width="20" height="12" rx="4"/><path d="M6 12h4M8 10v4"/><circle cx="16.5" cy="11" r="1" fill="currentColor" stroke="none"/><circle cx="14.5" cy="13.5" r="1" fill="currentColor" stroke="none"/></svg>', 'Gamepad'],
    btnSubKey: ['<svg viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="2" y="5" width="20" height="14" rx="2"/><line x1="6" y1="9" x2="6.01" y2="9"/><line x1="10" y1="9" x2="10.01" y2="9"/><line x1="14" y1="9" x2="14.01" y2="9"/><line x1="18" y1="9" x2="18.01" y2="9"/><line x1="7" y1="15" x2="17" y2="15"/></svg>', 'Teclado'],
    btnSubTouch: ['<svg viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="5" width="18" height="14" rx="3"/><line x1="12" y1="5" x2="12" y2="19"/></svg>', 'Touchpad'],
    btnSubGyro: ['<svg viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="9"/><polygon points="16.24 7.76 14.12 14.12 7.76 16.24 9.88 9.88 16.24 7.76"/></svg>', 'Giroscópio']
  };
  Object.keys(dsRemapButtons).forEach(id => {
    const el = document.getElementById(id);
    if (el) {
      el.innerHTML = '<span class="ds-action-svg" aria-hidden="true">' + dsRemapButtons[id][0] + '</span><span class="ds-sub-lbl">' + dsRemapButtons[id][1] + '</span>';
    }
  });

  function updateDsClock() {
    const el = document.getElementById('dsChipClock');
    if (!el) return;
    const d = new Date();
    el.textContent = String(d.getHours()).padStart(2, '0') + ':' + String(d.getMinutes()).padStart(2, '0');
  }
  updateDsClock();
  setInterval(updateDsClock, 15000);
  if (navigator.getBattery) {
    navigator.getBattery().then(bat => {
      const renderBat = () => {
        const el = document.getElementById('dsChipBattery');
        if (!el) return;
        const pct = Math.round((bat.level || 0) * 100);
        const iconEl = el.querySelector('.ds-bat-icon');
        const pctEl = el.querySelector('.ds-bat-pct');
        if (iconEl) {
          iconEl.innerHTML = bat.charging
            ? '<svg viewBox="0 0 24 24" width="12" height="12" fill="none" stroke="#4ade80" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><polygon points="13 2 3 14 12 14 11 22 21 10 12 10 13 2"/></svg>'
            : '<svg viewBox="0 0 24 24" width="12" height="12" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="2" y="7" width="18" height="10" rx="2"/><line x1="22" y1="11" x2="22" y2="13"/></svg>';
        }
        if (pctEl) pctEl.textContent = pct + '%';
        else el.textContent = pct + '%';
        el.style.display = 'inline-flex';
      };
      renderBat();
      bat.addEventListener('levelchange', renderBat);
      bat.addEventListener('chargingchange', renderBat);
    }).catch(() => {});
  }
} else {
  // Support direct tab deep-links (e.g. phone scanning QR code -> /?tab=gamepad)
  try {
    const reqTab = new URLSearchParams(window.location.search).get('tab');
    if (reqTab && ['search', 'settings', 'stream', 'remap', 'gamepad', 'logs'].includes(reqTab)) {
      switchTab(reqTab);
    }
  } catch (e) {}
}

let lastDsQrUrl = '';
let dsStatusBusy = false;
function renderDsTopPlayedList(el, topPlayed) {
  if (!el) return;
  if (!Array.isArray(topPlayed) || topPlayed.length === 0) {
    el.innerHTML = '<div class="ds-empty-row">--</div>';
    return;
  }
  let html = '';
  topPlayed.slice(0, 5).forEach(item => {
    const nm = escHtml(item.name || '');
    const tm = formatDsDuration(item.seconds || 0);
    html += '<div class="ds-top-row"><span class="ds-top-name">' + nm + '</span><span class="ds-top-time">' + tm + '</span></div>';
  });
  el.innerHTML = html;
}

function renderDsRttChips(el, regionRtt) {
  if (!el) return;
  if (!regionRtt || typeof regionRtt !== 'object' || Array.isArray(regionRtt)) {
    el.innerHTML = '<span class="ds-empty-row">--</span>';
    return;
  }
  const entries = Object.entries(regionRtt);
  if (entries.length === 0) {
    el.innerHTML = '<span class="ds-empty-row">--</span>';
    return;
  }
  let html = '';
  entries.slice(0, 6).forEach(([reg, msVal]) => {
    const ms = Number(msVal);
    const cls = !Number.isFinite(ms) ? '' : (ms < 50 ? 'good' : (ms < 100 ? 'warn' : 'bad'));
    html += '<span class="ds-rtt-chip ' + cls + '">' + escHtml(reg) + ' ' + (Number.isFinite(ms) ? Math.round(ms) + 'ms' : '--') + '</span>';
  });
  el.innerHTML = html;
}

function updateDualScreenDashboard(data) {
  if (!isDualScreen || !data) return;
  const comp = data.companion || {};
  const chipState = document.getElementById('dsChipState');
  if (chipState) {
    const scr = comp.screen || '';
    if (data.streaming) {
      setDsText(chipState, '● Ao vivo');
      chipState.classList.add('live');
    } else if (scr === 'launching') {
      setDsText(chipState, 'Iniciando');
      chipState.classList.add('live');
    } else if (scr === 'loft') {
      setDsText(chipState, 'Loft');
      chipState.classList.remove('live');
    } else {
      setDsText(chipState, 'Catálogo');
      chipState.classList.remove('live');
    }
  }
  const res = (data.resolution === 'best' || !data.resolution) ? 'Auto' : data.resolution;
  const dec = Number(data.videoDecoder) === 1 ? 'CPU' : 'GPU';
  const chipProfile = document.getElementById('dsChipProfile');
  if (chipProfile) chipProfile.textContent = res + ' · ' + dec;

  const focusTitle = document.getElementById('dsFocusTitle');
  const focusSub = document.getElementById('dsFocusSub');
  const focusDesc = document.getElementById('dsFocusDesc');
  const focusBadges = document.getElementById('dsFocusBadges');
  const fg = comp.focusedGame;
  if (fg && fg.name) {
    if (focusTitle) focusTitle.textContent = fg.name;
    if (focusSub) {
      const parts = [];
      if (fg.publisher) parts.push(fg.publisher);
      if (fg.category) parts.push(fg.category);
      focusSub.textContent = parts.length ? parts.join(' · ') : (comp.gamertag || 'Xbox Cloud');
    }
    if (focusDesc) {
      focusDesc.textContent = fg.description || (comp.subscription ? (comp.gamertag + ' · ' + comp.subscription) : '');
    }
    if (focusBadges) {
      let html = '';
      if (fg.platform) html += '<span class="ds-tag alt">' + escHtml(fg.platform) + '</span>';
      if (fg.mouseKeyboard) html += '<span class="ds-tag alt">⌨️🖱️</span>';
      if (fg.freeInStore && !fg.purchasable) html += '<span class="ds-tag">' + escHtml(sgTr('Grátis')) + '</span>';
      else if (fg.purchasable) html += '<span class="ds-tag alt">' + escHtml(fg.freeInStore ? sgTr('Grátis') : sgTr('Loja')) + '</span>';
      else if (fg.playable) html += '<span class="ds-tag">' + escHtml(sgTr('Pronto')) + '</span>';
      if (fg.favorite) html += '<span class="ds-tag warn">' + escHtml(sgTr('★ Fav')) + '</span>';
      if (fg.wishlist) html += '<span class="ds-tag alt">' + escHtml(sgTr('♥ Desejo')) + '</span>';
      if (Number(fg.playedSeconds || 0) > 0) html += '<span class="ds-tag alt">' + formatDsDuration(fg.playedSeconds) + '</span>';
      if (typeof fg.queueSeconds === 'number' && fg.queueSeconds >= 0) {
        const qMin = Math.floor(fg.queueSeconds / 60);
        html += '<span class="ds-tag warn">' + escHtml(sgTr('Fila')) + ' ' + (qMin > 0 ? (qMin + 'm') : (fg.queueSeconds + 's')) + '</span>';
      }
      focusBadges.innerHTML = html;
    }
  } else {
    if (focusTitle) focusTitle.textContent = comp.gamertag || 'PSBox Cloud Gaming';
    if (focusSub) focusSub.textContent = comp.subscription || 'Xbox Cloud Gaming';
    if (focusDesc) focusDesc.textContent = '';
    if (focusBadges) focusBadges.innerHTML = '';
  }

  const statCatalog = document.getElementById('dsStatCatalog');
  if (statCatalog) {
    const gp = Number(comp.gamePassCount || 0);
    const ow = Number(comp.ownedCount || 0);
    statCatalog.textContent = (gp || ow) ? (gp + ' GP · ' + ow + ' ' + sgTr('Bib')) : '--';
  }
  const statVideo = document.getElementById('dsStatVideo');
  if (statVideo) statVideo.textContent = res + ' · ' + dec;
  const statBitrate = document.getElementById('dsStatBitrate');
  if (statBitrate) {
    const mbps = Number(data.maxBitrateMbps || 0);
    if (mbps <= 0 || mbps >= 100) setDsText(statBitrate, 'Auto');
    else setDsText(statBitrate, mbps + ' Mbps');
  }
  const statSearch = document.getElementById('dsStatSearch');
  if (statSearch) {
    const q = (data.query || '').trim();
    const rc = Number(comp.resultsCount || 0);
    if (q) {
      statSearch.removeAttribute('data-ds-raw');
      statSearch.textContent = rc + ' res.';
    } else {
      setDsText(statSearch, 'Pronto');
    }
  }

  // QR Code & Virtual Pad connection pills
  const qrBase = (data.lanUrl && data.lanUrl.indexOf('http') === 0) ? data.lanUrl : window.location.origin;
  const qrFull = qrBase + '/?tab=gamepad';
  const qrUrlEl = document.getElementById('dsGamepadQrUrl');
  if (qrUrlEl) qrUrlEl.textContent = qrFull;
  if (qrFull !== lastDsQrUrl) {
    lastDsQrUrl = qrFull;
    const qrImg = document.getElementById('dsGamepadQrImg');
    if (qrImg) qrImg.src = '/api/qr/gamepad.svg?t=' + Date.now();
  }
  const vPads = Array.isArray(data.virtualPadsConnected) ? data.virtualPadsConnected : [];
  let connectedCount = 0;
  for (let i = 0; i < 4; i++) {
    const conn = !!vPads[i];
    if (conn) connectedCount++;
    const pill = document.getElementById('dsQrPad' + i);
    if (pill) pill.classList.toggle('connected', conn);
  }
  const connTxt = document.getElementById('dsQrConnText');
  if (connTxt) {
    if (connectedCount === 0) {
      setDsText(connTxt, 'Nenhum celular conectado');
    } else {
      connTxt.removeAttribute('data-ds-raw');
      connTxt.textContent = connectedCount + ' ' + sgTr('Celular(es) conectado(s)');
    }
  }

  // Stats idle & session panels
  const totalSec = Number(comp.totalPlaytimeSeconds !== undefined ? comp.totalPlaytimeSeconds : (data.totalPlaytimeSeconds || 0));
  const gamesCnt = Number(comp.playedGamesCount !== undefined ? comp.playedGamesCount : (data.playedGamesCount || 0));
  const loftSec = Number(comp.activeUsageSeconds || 0);
  const idlePlayEl = document.getElementById('dsIdlePlaytime');
  if (idlePlayEl) idlePlayEl.textContent = formatDsDuration(totalSec);
  const idleGamesEl = document.getElementById('dsIdleGamesCount');
  if (idleGamesEl) idleGamesEl.textContent = String(gamesCnt);
  const idleLoftEl = document.getElementById('dsIdleLoftTime');
  if (idleLoftEl) idleLoftEl.textContent = formatDsDuration(loftSec);
  renderDsTopPlayedList(document.getElementById('dsTopPlayedList'), comp.topPlayed);
  renderDsTopPlayedList(document.getElementById('dsSessionTopPlayed'), comp.topPlayed);
  renderDsRttChips(document.getElementById('dsSessionRttChips'), comp.regionRtt);

  // Services panel
  const svcGt = document.getElementById('dsSvcGamertag');
  if (svcGt) svcGt.textContent = comp.gamertag || '--';
  const svcPlan = document.getElementById('dsSvcPlan');
  if (svcPlan) svcPlan.textContent = comp.subscription || '--';
  const svcCloud = document.getElementById('dsSvcCloudTime');
  if (svcCloud) {
    if (comp.cloudTimeUnlimited) {
      setDsText(svcCloud, 'Ilimitado');
    } else if (typeof comp.cloudTimeRemaining === 'number' && comp.cloudTimeRemaining >= 0) {
      svcCloud.removeAttribute('data-ds-raw');
      const rem = formatDsDuration(comp.cloudTimeRemaining);
      const mx = (typeof comp.cloudTimeMax === 'number' && comp.cloudTimeMax > 0) ? (' / ' + formatDsDuration(comp.cloudTimeMax)) : '';
      svcCloud.textContent = rem + mx;
    } else {
      svcCloud.textContent = '--';
    }
  }
  const svcReg = document.getElementById('dsSvcRegion');
  if (svcReg) svcReg.textContent = data.region || comp.defaultRegion || '--';
  const svcNat = document.getElementById('dsSvcNat');
  if (svcNat) svcNat.textContent = comp.networkNatStatus || '--';
  renderDsRttChips(document.getElementById('dsSvcRegions'), comp.regionRtt);

  const svcCat = document.getElementById('dsSvcCatalog');
  if (svcCat) {
    if (comp.loading) {
      const done = Number(comp.loadingDone || 0);
      const tot = Number(comp.loadingTotal || 0);
      svcCat.textContent = tot > 0 ? (done + '/' + tot) : sgTr('Atualizando...');
    } else {
      const gp = Number(comp.gamePassCount || 0);
      const ow = Number(comp.ownedCount || 0);
      const pu = Number(comp.purchasableCount || 0);
      svcCat.textContent = gp + ' GP · ' + ow + ' ' + sgTr('Bib') + (pu > 0 ? (' · ' + pu + ' ' + sgTr('Loja')) : '');
    }
  }
  const svcLoft = document.getElementById('dsSvcLoft');
  if (svcLoft) {
    svcLoft.textContent = (comp.loftEnabled === false ? 'Off' : 'On') + ' · ' + formatDsDuration(loftSec);
  }
  const svcVer = document.getElementById('dsSvcVersion');
  if (svcVer) {
    const cur = comp.updateCurrent || '{{XC_APP_VERSION}}';
    svcVer.textContent = comp.updateAvailable ? ('v' + cur + ' → v' + comp.updateAvailable) : ('v' + cur);
  }
  const svcConsoles = document.getElementById('dsSvcConsoles');
  if (svcConsoles) {
    const list = Array.isArray(comp.consoles) ? comp.consoles : [];
    if (list.length === 0) {
      svcConsoles.innerHTML = '<div class="ds-empty-row">' + (comp.consolesKnown ? '0 consoles' : '--') + '</div>';
    } else {
      let cHtml = '';
      list.slice(0, 3).forEach(c => {
        cHtml += '<div class="ds-console-row"><span class="ds-console-name">' + escHtml(c.name || c.type || 'Xbox') + '</span><span class="ds-console-pwr">' + escHtml(c.power || '--') + '</span></div>';
      });
      svcConsoles.innerHTML = cHtml;
    }
  }

  const btnSign = document.getElementById('btnSvcSignIn');
  const signStagesEl = document.getElementById('dsSvcSignInStages');
  const signStages = Array.isArray(comp.signInCheckStages) ? comp.signInCheckStages : [];
  if (signStagesEl) {
    if (signStages.length > 0) {
      let sh = '';
      const shortStageName = (raw) => {
        const s = String(raw || '').toLowerCase();
        if (s.includes('storage') || s.includes('armazen')) return 'Storage';
        if (s.includes('oauth') || s.includes('msa')) return 'OAuth';
        if (s.includes('xsts')) return 'XSTS';
        if (s.includes('xbox live') || s.includes('xbl')) return 'XBL';
        if (s.includes('offering') || s.includes('xgpu')) return 'xCloud';
        if (s.includes('preview')) return 'Preview';
        return String(raw || '').replace(/^\d+\.\s*/, '').slice(0, 12);
      };
      signStages.forEach(st => {
        const cls = st.pending ? '' : (st.ok ? ' ok' : ' err');
        const ico = st.pending ? '⏳' : (st.ok ? '✓' : '✗');
        const label = shortStageName(st.name);
        sh += '<span class="ds-stage-pill' + cls + '" title="' + escHtml(st.name + (st.detail ? ': ' + st.detail : '')) + '">' + ico + ' ' + escHtml(label) + '</span>';
      });
      signStagesEl.innerHTML = sh;
      signStagesEl.style.display = 'grid';
    } else {
      signStagesEl.innerHTML = '';
      signStagesEl.style.display = 'none';
    }
  }
  if (window._prevDsSignInRunning && !comp.signInCheckRunning && signStages.length > 0) {
    const okCnt = signStages.filter(st => st.ok).length;
    const failed = signStages.find(st => !st.ok && !st.pending);
    if (failed) {
      showToast('✗ ' + failed.name + (failed.detail ? ': ' + failed.detail : ''));
    } else {
      showToast('✓ Login OK (' + okCnt + '/' + signStages.length + ')');
    }
  }
  window._prevDsSignInRunning = !!comp.signInCheckRunning;
  if (btnSign) {
    btnSign.disabled = !!comp.signInCheckRunning || !!data.streaming;
    setDsText(btnSign, comp.signInCheckRunning ? 'Verificando...' : 'Verificar Login');
  }
  const btnNet = document.getElementById('btnSvcNetTest');
  if (btnNet) {
    btnNet.disabled = !!comp.networkTestRunning || !!data.streaming;
    setDsText(btnNet, comp.networkTestRunning ? 'Testando...' : 'Testar Rede');
  }
  const btnCon = document.getElementById('btnSvcConsoles');
  if (btnCon) btnCon.disabled = !!data.streaming;
  const btnCat = document.getElementById('btnSvcCatalog');
  if (btnCat) {
    btnCat.disabled = !!comp.loading || !!data.streaming;
    setDsText(btnCat, comp.loading ? 'Atualizando...' : 'Atualizar Catálogo');
  }

  dsStatusBusy = !!(comp.networkTestRunning || comp.signInCheckRunning || comp.loading);
  refreshAccounts();
}

let gfnStoreLinkActive = false;

function renderGfnStoresSection(gfn) {
  const sec = document.getElementById('acctGfnStoresSection');
  if (!sec) return;
  const connected = !!gfn.connected;
  const link = (gfn.storeLink && typeof gfn.storeLink === 'object') ? gfn.storeLink : {};
  gfnStoreLinkActive = !!(link.active || link.busy);

  const rawDetails = Array.isArray(gfn.storeDetails) ? gfn.storeDetails : [];
  const linkedList = Array.isArray(gfn.linkedStores) ? gfn.linkedStores : [];
  const fallbackStores = [
    { store: 'steam', displayName: 'Steam', linkingSupported: true, syncSupported: true },
    { store: 'epic', displayName: 'Epic Games', linkingSupported: true, syncSupported: true },
    { store: 'ubisoft', displayName: 'Ubisoft', linkingSupported: true, syncSupported: true },
    { store: 'xbox', displayName: 'Xbox', linkingSupported: true, syncSupported: true },
    { store: 'gog', displayName: 'GOG', linkingSupported: true, syncSupported: true },
    { store: 'battlenet', displayName: 'Battle.net', linkingSupported: true, syncSupported: true },
    { store: 'gaijin', displayName: 'Gaijin', linkingSupported: true, syncSupported: true }
  ];
  const details = rawDetails.length > 0 ? rawDetails : fallbackStores.map(f => ({
    store: f.store,
    displayName: f.displayName,
    linked: linkedList.includes(f.store),
    linkingSupported: f.linkingSupported,
    syncSupported: f.syncSupported,
    syncState: '',
    syncedGames: 0,
    userDisplayName: ''
  }));

  let linkableTotal = Number(gfn.linkableStoreCount || 0);
  if (linkableTotal <= 0) {
    linkableTotal = details.filter(d => d.linkingSupported !== false).length || 7;
  }
  const linkedCount = details.filter(d => d.linkingSupported !== false && d.linked).length;
  let syncedTotal = Number(gfn.syncedGamesTotal || 0);
  if (syncedTotal <= 0) {
    syncedTotal = details.reduce((acc, d) => acc + (d.linked ? Math.max(0, Number(d.syncedGames || 0)) : 0), 0);
  }

  const countEl = document.getElementById('acctGfnStoresCount');
  if (countEl) countEl.textContent = linkedCount + ' / ' + linkableTotal;
  const syncedEl = document.getElementById('acctGfnSyncedTotal');
  if (syncedEl) syncedEl.textContent = syncedTotal + ' ' + sgTr(syncedTotal === 1 ? 'jogo' : 'jogos');

  const syncAllBtn = document.getElementById('acctGfnSyncAllBtn');
  if (syncAllBtn) syncAllBtn.disabled = !connected || gfnStoreLinkActive || linkedCount === 0;
  const refreshBtn = document.getElementById('acctGfnRefreshBtn');
  if (refreshBtn) refreshBtn.disabled = !connected || gfnStoreLinkActive;

  const linkBox = document.getElementById('acctGfnLinkBox');
  if (linkBox) {
    if (link.active) {
      linkBox.style.display = '';
      const titleEl = document.getElementById('acctGfnLinkTitle');
      if (titleEl) {
        const stName = link.store ? String(link.store).toUpperCase() : 'GFN';
        titleEl.textContent = link.cancelling
          ? sgTr('Cancelando...')
          : (sgTr('Vinculando') + ' ' + stName + (link.mode ? ' (' + link.mode + ')' : ''));
      }
      const statusEl = document.getElementById('acctGfnLinkStatus');
      if (statusEl) statusEl.textContent = link.statusText || sgTr('Aguardando autorização...');
      const codeRow = document.getElementById('acctGfnLinkCodeRow');
      const codeEl = document.getElementById('acctGfnLinkCode');
      const urlEl = document.getElementById('acctGfnLinkUrl');
      const targetUrl = safeExternalUrl(link.verificationUriComplete || link.verificationUri || '', false);
      if (codeEl) {
        codeEl.textContent = link.userCode || '';
        codeEl.style.display = link.userCode ? '' : 'none';
      }
      if (urlEl) {
        if (targetUrl) {
          urlEl.href = targetUrl;
          urlEl.style.display = '';
        } else {
          urlEl.removeAttribute('href');
          urlEl.style.display = 'none';
        }
      }
      if (codeRow) codeRow.style.display = (link.userCode || targetUrl) ? 'flex' : 'none';
      const cancelBtn = document.getElementById('acctGfnLinkCancelBtn');
      if (cancelBtn) cancelBtn.disabled = !!link.cancelling;
    } else {
      linkBox.style.display = 'none';
    }
  }

  const errEl = document.getElementById('acctGfnLinkError');
  if (errEl) {
    if (!link.active && link.error) {
      errEl.textContent = link.error;
      errEl.style.display = '';
    } else {
      errEl.textContent = '';
      errEl.style.display = 'none';
    }
  }

  const listEl = document.getElementById('acctGfnStoresList');
  if (!listEl) return;
  listEl.innerHTML = '';
  details.forEach(d => {
    const row = document.createElement('div');
    row.className = 'gfn-store-row' + (d.linked ? ' linked' : '');

    const info = document.createElement('div');
    info.className = 'gfn-store-info';

    const nameEl = document.createElement('span');
    nameEl.className = 'gfn-store-name';
    nameEl.textContent = d.displayName || d.store;
    info.appendChild(nameEl);

    const metaEl = document.createElement('span');
    metaEl.className = 'gfn-store-meta';
    if (d.linkingSupported === false) {
      metaEl.textContent = sgTr('Apenas catálogo');
    } else if (d.linked) {
      const parts = [sgTr('Conectada')];
      if (d.userDisplayName) parts.push(d.userDisplayName);
      if (d.syncState === 'SYNC_IN_PROGRESS') parts.push(sgTr('Sincronizando...'));
      else if (Number(d.syncedGames || 0) > 0) parts.push(String(d.syncedGames) + ' ' + sgTr('jogos'));
      else if (d.syncSupported === false) parts.push(sgTr('Somente login automático'));
      metaEl.textContent = parts.join(' · ');
    } else {
      metaEl.textContent = sgTr('Não conectada');
    }
    info.appendChild(metaEl);
    row.appendChild(info);

    const acts = document.createElement('div');
    acts.className = 'gfn-store-actions';
    if (d.linkingSupported !== false) {
      if (!d.linked) {
        const btnLink = document.createElement('button');
        btnLink.type = 'button';
        btnLink.className = 'btn btn-primary gfn-mini-btn';
        btnLink.textContent = sgTr('Vincular');
        btnLink.disabled = !connected || gfnStoreLinkActive;
        btnLink.onclick = () => linkGfnStoreFromWeb(d.store);
        acts.appendChild(btnLink);
      } else {
        if (d.syncSupported !== false) {
          const btnSync = document.createElement('button');
          btnSync.type = 'button';
          btnSync.className = 'btn gfn-mini-btn';
          btnSync.textContent = sgTr('Sincronizar');
          btnSync.disabled = !connected || gfnStoreLinkActive;
          btnSync.onclick = () => syncGfnStoreFromWeb(d.store);
          acts.appendChild(btnSync);
        }

        const btnUnlink = document.createElement('button');
        btnUnlink.type = 'button';
        btnUnlink.className = 'btn gfn-mini-btn gfn-unlink-btn';
        btnUnlink.textContent = sgTr('Desvincular');
        btnUnlink.disabled = !connected || gfnStoreLinkActive;
        btnUnlink.onclick = () => unlinkGfnStoreFromWeb(d.store);
        acts.appendChild(btnUnlink);
      }
    }
    row.appendChild(acts);
    listEl.appendChild(row);
  });
}

let _lastGfnProviderValue = '';
let _lastGfnConnectedState = false;

function renderAccountsPanel(data) {
  if (!data || typeof data !== 'object') return;
  const xb = data.xbox || {};
  const gfn = data.gfn || {};
  const psb = data.psbox || {};
  _lastGfnConnectedState = !!(gfn.connected || gfn.needsReauth);
  _lastGfnProviderValue = gfn.provider || '';
  const xbEl = document.getElementById('acctXboxStatus');
  if (xbEl) {
    xbEl.textContent = xb.connected ? ((xb.gamertag || xb.xuid || sgTr('Conectado')) + (xb.subscription ? ' (' + xb.subscription + ')' : '')) : sgTr('Desconectado');
  }
  const gfnEl = document.getElementById('acctGfnStatus');
  if (gfnEl) {
    const provLabel = gfn.providerName || '';
    const who = gfn.displayName ? (gfn.displayName + (provLabel ? ' (' + provLabel + ')' : '')) : (provLabel || 'NVIDIA');
    gfnEl.textContent = gfn.connected ? (who + (gfn.tier ? ' (' + gfn.tier + ')' : '')) : sgTr('Desconectado');
  }
  const gfnProvSel = document.getElementById('acctGfnProvider');
  if (gfnProvSel && document.activeElement !== gfnProvSel) {
    const targetProv = gfn.provider || '';
    gfnProvSel.value = targetProv;
  }
  const gfnSignin = document.getElementById('acctGfnSignin');
  if (gfnSignin) gfnSignin.textContent = sgTr(gfn.connected || gfn.needsReauth ? 'Reconectar GFN' : 'Conectar GFN');
  const gfnZoneSel = document.getElementById('acctGfnZone');
  if (gfnZoneSel && document.activeElement !== gfnZoneSel) {
    const zones = Array.isArray(gfn.zones) && gfn.zones.length ? gfn.zones : [''];
    const curSig = Array.from(gfnZoneSel.options).map(o => o.value).join('|');
    const newSig = zones.join('|');
    if (curSig !== newSig) {
      gfnZoneSel.innerHTML = '';
      zones.forEach(z => {
        const opt = document.createElement('option');
        opt.value = z || '';
        opt.textContent = z ? z : sgTr('Automático');
        gfnZoneSel.appendChild(opt);
      });
    }
    const targetZone = gfn.region || '';
    if (zones.includes(targetZone)) gfnZoneSel.value = targetZone;
  }
  const gfnStoreSel = document.getElementById('acctGfnStore');
  if (gfnStoreSel && document.activeElement !== gfnStoreSel) {
    const st = String(gfn.preferredStore || '').toUpperCase();
    gfnStoreSel.value = (st === 'ALL') ? '' : st;
  }
  renderGfnStoresSection(gfn);
  const xboxSignin = document.getElementById('acctXboxSignin');
  if (xboxSignin) xboxSignin.style.display = xb.connected ? 'none' : '';
  const xboxSignout = document.getElementById('acctXboxSignout');
  if (xboxSignout) xboxSignout.style.display = xb.connected ? '' : 'none';
  const gfnSignout = document.getElementById('acctGfnSignout');
  if (gfnSignout) gfnSignout.style.display = gfn.connected || gfn.needsReauth ? '' : 'none';
  const psboxEdit = document.getElementById('acctPsboxEdit');
  if (psboxEdit) psboxEdit.style.display = xb.connected && xb.gamertag ? 'none' : '';
  const psbEl = document.getElementById('acctPsboxName');
  if (psbEl) psbEl.textContent = psb.displayName || '--';
  const psbInp = document.getElementById('acctPsboxDisplayName');
  if (psbInp && document.activeElement !== psbInp && psb.customDisplayName !== undefined && !psbInp.dataset.dirty) {
    psbInp.value = psb.customDisplayName || '';
  }
}

let _lastAcctPollMs = 0;
function refreshAccounts(force) {
  const now = Date.now();
  const minInterval = gfnStoreLinkActive ? 900 : 2500;
  if (!force && now - _lastAcctPollMs < minInterval) return;
  _lastAcctPollMs = now;
  fetch('/api/accounts').then(r => r.ok ? r.json() : null).then(d => {
    if (d) renderAccountsPanel(d);
  }).catch(() => {});
}

function postAccountAction(endpoint, payload) {
  return fetch(endpoint, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(payload || {})
  }).then(r => r.json().catch(() => ({ ok: false }))).then(res => {
    if (res && res.ok) {
      renderAccountsPanel(res);
      showToast('Alterações salvas com sucesso!');
    } else if (res && res.error === 'busy') {
      showToast('Servidor ocupado');
    } else {
      showToast((res && res.error) ? ('Erro: ' + res.error) : 'Erro ao executar ação');
    }
    return res;
  }).catch(() => {
    showToast('Erro ao executar ação');
    return null;
  });
}

function linkGfnStoreFromWeb(store) {
  postAccountAction('/api/accounts/gfn/stores/link', { store: store || '' }).then(res => {
    if (res && res.ok) setTimeout(() => refreshAccounts(true), 400);
  });
}

function syncGfnStoreFromWeb(store) {
  const payload = store ? { store: store } : {};
  postAccountAction('/api/accounts/gfn/stores/sync', payload).then(res => {
    if (res && res.ok) setTimeout(() => refreshAccounts(true), 600);
  });
}

function confirmAccountSignOut(service) {
  const isXbox = service === 'xbox';
  const msg = sgTr(isXbox ? 'Desconectar conta Xbox?' : 'Desconectar conta GeForce NOW?');
  if (typeof window !== 'undefined' && typeof window.confirm === 'function' && !window.confirm(msg)) {
    return;
  }
  postAccountAction(isXbox ? '/api/accounts/xbox/signout' : '/api/accounts/gfn/signout', {});
}

function unlinkGfnStoreFromWeb(store) {
  if (!store) return;
  const msg = sgTr('Desvincular loja GeForce NOW?') + ' (' + String(store).toUpperCase() + ')';
  if (typeof window !== 'undefined' && typeof window.confirm === 'function' && !window.confirm(msg)) {
    return;
  }
  postAccountAction('/api/accounts/gfn/stores/unlink', { store: store }).then(res => {
    if (res && res.ok) setTimeout(() => refreshAccounts(true), 500);
  });
}

function onGfnProviderSelectChange() {
  const provSel = document.getElementById('acctGfnProvider');
  const nextProv = provSel ? provSel.value : '';
  if (_lastGfnConnectedState && nextProv !== _lastGfnProviderValue) {
    const msg = sgTr('Trocar o provedor GeForce NOW vai desconectar a sessão atual. Continuar?');
    if (typeof window !== 'undefined' && typeof window.confirm === 'function' && !window.confirm(msg)) {
      if (provSel) provSel.value = _lastGfnProviderValue;
      return;
    }
  }
  saveGfnSettingsFromWeb();
}

function cancelGfnStoreLinkFromWeb() {
  postAccountAction('/api/accounts/gfn/stores/cancel', {}).then(() => {
    setTimeout(() => refreshAccounts(true), 250);
  });
}

function refreshGfnLibraryFromWeb() {
  postAccountAction('/api/accounts/gfn/refresh', {}).then(res => {
    if (res && res.ok) setTimeout(() => refreshAccounts(true), 600);
  });
}

function saveGfnSettingsFromWeb() {
  const provSel = document.getElementById('acctGfnProvider');
  const zoneSel = document.getElementById('acctGfnZone');
  const storeSel = document.getElementById('acctGfnStore');
  const payload = {
    provider: provSel ? provSel.value : '',
    region: zoneSel ? zoneSel.value : '',
    preferredStore: storeSel ? storeSel.value : ''
  };
  postAccountAction('/api/accounts/gfn/settings', payload);
}

function savePsboxNameFromWeb() {
  const inp = document.getElementById('acctPsboxDisplayName');
  const val = (inp && inp.value || '').trim();
  postAccountAction('/api/accounts/psbox-profile', { displayName: val });
}

function triggerCompanionAction(action) {
  fetch('/api/companion/action', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ action: action })
  }).then(r => {
    if (r.status === 409) {
      showToast('Servidor ocupado');
      return null;
    }
    if (!r.ok) {
      showToast('Erro ao executar ação');
      return null;
    }
    return r.json().catch(() => ({ ok: true }));
  }).then(res => {
    if (!res) return;
    if (action === 'network_test') showToast('Testando...');
    else if (action === 'signin_check') showToast('Verificando...');
    else showToast('Atualizando...');
    dsStatusBusy = true;
    pollStreamingState();
  }).catch(() => {
    showToast('Erro ao executar ação');
  });
}

function swapDualScreens() {
  if (window.AndroidDualScreen && typeof window.AndroidDualScreen.swapScreens === 'function') {
    window.AndroidDualScreen.swapScreens();
  } else if (typeof showToast === 'function') {
    showToast('Disponível apenas no modo Dual-Screen');
  }
}

function setSgDynamicText(el, ptText) {
  if (!el) return;
  const raw = String(ptText == null ? '' : ptText);
  const canMap = (typeof SG_ORIG_NODES !== 'undefined');
  if (canMap && el.firstChild && el.firstChild.nodeType === 3) {
    SG_ORIG_NODES.set(el.firstChild, raw);
  }
  const translated = (typeof sgTr === 'function') ? sgTr(raw) : raw;
  if (el.textContent !== translated) {
    sgApplyingI18n = true;
    el.textContent = translated;
    if (canMap && el.firstChild && el.firstChild.nodeType === 3) {
      SG_ORIG_NODES.set(el.firstChild, raw);
    }
    sgApplyingI18n = false;
  }
}

let streamLeaveArmedTimer = null;
function getStreamLeaveIdlePt() {
  return (typeof isDualScreen !== 'undefined' && isDualScreen) ? 'Sair' : 'Sair do Jogo';
}
function getStreamLeaveArmedPt() {
  return (typeof isDualScreen !== 'undefined' && isDualScreen) ? 'Confirmar?' : '⚠️ Confirmar Sair';
}
function resetStreamLeaveButton() {
  const btn = document.getElementById('btnStreamLeave');
  const lbl = document.getElementById('btnStreamLeaveLbl');
  if (streamLeaveArmedTimer) {
    clearTimeout(streamLeaveArmedTimer);
    streamLeaveArmedTimer = null;
  }
  if (btn) btn.classList.remove('armed');
  if (lbl) setSgDynamicText(lbl, getStreamLeaveIdlePt());
}

function confirmEndStream() {
  const btn = document.getElementById('btnStreamLeave');
  const lbl = document.getElementById('btnStreamLeaveLbl');
  if (!btn) {
    sendStreamAction('end_session');
    return;
  }
  if (!btn.classList.contains('armed')) {
    btn.classList.add('armed');
    if (lbl) setSgDynamicText(lbl, getStreamLeaveArmedPt());
    else btn.textContent = sgTr(getStreamLeaveArmedPt());
    if (streamLeaveArmedTimer) clearTimeout(streamLeaveArmedTimer);
    streamLeaveArmedTimer = setTimeout(() => {
      resetStreamLeaveButton();
    }, 3500);
    return;
  }
  resetStreamLeaveButton();
  sendStreamAction('end_session');
}

// --- R1: SmartGlass Achievement Hunter & TrueAchievements Guide ---
let achFilter = 'all';
let achLastPayload = null;
let achFetchInFlight = false;
let achRetryTimer = null;
let achLoadingPolls = 0;
let currentTaQuery = '';

function isSearchTabVisible() {
  const pane = document.getElementById('tab-search');
  return !!(pane && pane.classList.contains('active') && pane.style.display !== 'none');
}

function setAchievementsFilter(mode) {
  achFilter = (mode === 'locked' || mode === 'unlocked') ? mode : 'all';
  const map = { all: 'sgAchFilterAll', locked: 'sgAchFilterLocked', unlocked: 'sgAchFilterUnlocked' };
  Object.keys(map).forEach(k => {
    const btn = document.getElementById(map[k]);
    if (btn) btn.classList.toggle('active', k === achFilter);
  });
  renderAchievementsPanel();
}

function refreshAchievementsNow() {
  achLoadingPolls = 0;
  fetchAchievements(true);
}

function fetchAchievements(forceRefresh) {
  if (!isCurrentlyStreaming) return;
  if (achFetchInFlight && !forceRefresh) return;
  if (achRetryTimer) {
    clearTimeout(achRetryTimer);
    achRetryTimer = null;
  }
  achFetchInFlight = true;
  const url = forceRefresh ? '/api/achievements?refresh=1' : '/api/achievements';
  fetch(url)
    .then(r => {
      if (!r.ok) throw new Error('HTTP ' + r.status);
      return r.json();
    })
    .then(data => {
      achFetchInFlight = false;
      achLastPayload = data;
      renderAchievementsPanel();
      if (data && data.loading && (!Array.isArray(data.items) || data.items.length === 0) && achLoadingPolls < 10 && isCurrentlyStreaming) {
        achLoadingPolls++;
        achRetryTimer = setTimeout(() => fetchAchievements(false), 1200);
      } else {
        achLoadingPolls = 0;
      }
    })
    .catch(() => {
      achFetchInFlight = false;
      if (!achLastPayload) {
        achLastPayload = { ok: false, streaming: true, available: true, loading: false, error: 'Falha ao carregar conquistas.', items: [] };
      } else {
        achLastPayload = Object.assign({}, achLastPayload, { loading: false, error: achLastPayload.error || 'Falha ao carregar conquistas.' });
      }
      renderAchievementsPanel();
    });
}

function renderAchievementsPanel() {
  const titleEl = document.getElementById('sgAchGameTitle');
  const pillEl = document.getElementById('sgAchSummaryPill');
  const fillEl = document.getElementById('sgAchOverallFill');
  const stateEl = document.getElementById('sgAchState');
  const listEl = document.getElementById('sgAchList');
  if (!titleEl || !pillEl || !fillEl || !stateEl || !listEl) return;

  const data = achLastPayload;
  if (!data) {
    titleEl.textContent = sgTr('Conquistas');
    pillEl.textContent = '-- / -- · -- G';
    fillEl.style.width = '0%';
    listEl.style.display = 'none';
    stateEl.style.display = 'flex';
    stateEl.innerHTML = '<div>' + escHtml(sgTr('Carregando conquistas...')) + '</div>';
    return;
  }

  const gameName = (data.game && data.game.name) ? String(data.game.name) : '';
  titleEl.textContent = gameName || sgTr('Conquistas');

  const items = Array.isArray(data.items) ? data.items : [];
  const totalCount = typeof data.totalCount === 'number' ? data.totalCount : items.length;
  const unlockedCount = typeof data.unlockedCount === 'number' ? data.unlockedCount : items.filter(a => !!a.unlocked).length;
  const totalG = typeof data.totalGamerscore === 'number' ? data.totalGamerscore : 0;
  const unlockedG = typeof data.unlockedGamerscore === 'number' ? data.unlockedGamerscore : 0;
  const pct = totalCount > 0 ? Math.max(0, Math.min(100, Math.round((unlockedCount * 100) / totalCount))) : 0;
  pillEl.textContent = unlockedCount + '/' + totalCount + ' · ' + unlockedG + '/' + totalG + ' G';
  fillEl.style.width = pct + '%';
  fillEl.classList.toggle('has-prog', pct > 0);

  if (data.available === false) {
    listEl.style.display = 'none';
    listEl.innerHTML = '';
    stateEl.style.display = 'flex';
    stateEl.innerHTML = '<div>' + escHtml(sgTr('Conquistas indisponíveis para esta sessão.')) + '</div>';
    return;
  }

  if (data.error && items.length === 0) {
    listEl.style.display = 'none';
    listEl.innerHTML = '';
    stateEl.style.display = 'flex';
    stateEl.innerHTML =
      '<div>' + escHtml(sgTr('Não foi possível carregar as conquistas.')) + '</div>' +
      '<button type="button" class="btn btn-primary" onclick="refreshAchievementsNow()">' + escHtml(sgTr('Tentar novamente')) + '</button>';
    return;
  }

  if (data.loading && items.length === 0) {
    listEl.style.display = 'none';
    listEl.innerHTML = '';
    stateEl.style.display = 'flex';
    stateEl.innerHTML = '<div>' + escHtml(sgTr('Carregando conquistas...')) + '</div>';
    return;
  }

  const filtered = items.filter(a => {
    if (achFilter === 'locked') return !a.unlocked;
    if (achFilter === 'unlocked') return !!a.unlocked;
    return true;
  });

  if (filtered.length === 0) {
    listEl.style.display = 'none';
    listEl.innerHTML = '';
    stateEl.style.display = 'flex';
    const emptyMsg = items.length === 0
      ? sgTr('Nenhuma conquista encontrada para este jogo.')
      : sgTr('Nenhuma conquista neste filtro.');
    stateEl.innerHTML = '<div>' + escHtml(emptyMsg) + '</div>';
    return;
  }

  stateEl.style.display = 'none';
  listEl.style.display = 'flex';
  listEl.innerHTML = '';

  const frag = document.createDocumentFragment();
  filtered.forEach(ach => {
    const unlocked = !!ach.unlocked;
    const isSecret = !!ach.isSecret;
    const rawName = (ach.name || '').trim();
    const dispName = (isSecret && !unlocked)
      ? ('🔒 ' + (rawName || sgTr('Conquista Secreta')))
      : (rawName || sgTr('Conquista'));
    const rawDesc = (!unlocked && ach.lockedDescription) ? ach.lockedDescription : (ach.description || '');
    const gs = Number(ach.gamerscore || 0);
    let pPct = (typeof ach.progressPercent === 'number' && Number.isFinite(ach.progressPercent))
      ? Math.max(0, Math.min(100, Math.round(ach.progressPercent)))
      : (unlocked ? 100 : 0);
    if (unlocked) pPct = 100;
    const hasProg = !!ach.hasProgress && typeof ach.progressTarget === 'number' && ach.progressTarget > 0;
    const progTxt = hasProg
      ? (Math.round(Number(ach.progressCurrent || 0)) + ' / ' + Math.round(Number(ach.progressTarget || 0)) + ' (' + pPct + '%)')
      : (pPct + '%');

    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'sg-ach-item' + (unlocked ? ' unlocked' : '');
    btn.addEventListener('click', () => openAchievementGuide(ach, gameName));

    const iconWrap = document.createElement('div');
    iconWrap.className = 'sg-ach-icon-wrap';
    const safeAchIconUrl = safeExternalUrl(ach.iconUrl, true);
    if (safeAchIconUrl) {
      const img = document.createElement('img');
      img.loading = 'lazy';
      img.alt = dispName;
      img.src = safeAchIconUrl;
      img.onerror = () => {
        iconWrap.textContent = unlocked ? '🏆' : '🔒';
      };
      iconWrap.appendChild(img);
    } else {
      iconWrap.textContent = unlocked ? '🏆' : '🔒';
    }

    const body = document.createElement('div');
    body.className = 'sg-ach-body';

    const top = document.createElement('div');
    top.className = 'sg-ach-top';
    const nameEl = document.createElement('div');
    nameEl.className = 'sg-ach-name';
    nameEl.textContent = dispName;

    const badges = document.createElement('div');
    badges.className = 'sg-ach-badges';
    const gsEl = document.createElement('span');
    gsEl.className = 'sg-ach-gs-badge';
    gsEl.textContent = gs + ' G';
    const stEl = document.createElement('span');
    stEl.className = 'sg-ach-status-ico';
    stEl.textContent = unlocked ? '✓' : '🔒';
    badges.appendChild(gsEl);
    badges.appendChild(stEl);

    top.appendChild(nameEl);
    top.appendChild(badges);

    const descEl = document.createElement('div');
    descEl.className = 'sg-ach-desc';
    descEl.textContent = rawDesc || (isSecret && !unlocked ? sgTr('Conquista secreta.') : '');

    const progRow = document.createElement('div');
    progRow.className = 'sg-ach-progress-row';
    const track = document.createElement('div');
    track.className = 'sg-ach-progress-track';
    const fill = document.createElement('div');
    fill.className = 'sg-ach-progress-fill' + (pPct > 0 ? ' has-prog' : '');
    fill.style.width = pPct + '%';
    track.appendChild(fill);
    const txtEl = document.createElement('span');
    txtEl.className = 'sg-ach-progress-txt';
    txtEl.textContent = progTxt;
    progRow.appendChild(track);
    progRow.appendChild(txtEl);

    body.appendChild(top);
    body.appendChild(descEl);
    body.appendChild(progRow);

    btn.appendChild(iconWrap);
    btn.appendChild(body);
    frag.appendChild(btn);
  });
  listEl.appendChild(frag);
}

const achGuideCache = Object.create(null);
const achArticleCache = Object.create(null);
let activeGuideState = null; // { key, ach, gameName, queryText, taUrl, ytUrl, reqId, mode: 'summary'|'article', data, article }
let guideReqSeq = 0;

function getDsBridge() {
  if (window.DualScreenBridge) return window.DualScreenBridge;
  if (window.AndroidDualScreen) return window.AndroidDualScreen;
  return null;
}

function buildTrueAchievementsQuery(ach, gameName) {
  const g = (gameName || '').trim();
  const n = (ach && ach.name) ? String(ach.name).trim() : '';
  const isGenericSecret = !n || n.toLowerCase() === 'secret achievement' || n.toLowerCase() === 'conquista secreta';
  if (ach && ach.isSecret && !ach.unlocked && isGenericSecret) {
    return (g ? g + ' secret achievements guide' : 'xbox secret achievements guide').trim();
  }
  if (g && n) return g + ' ' + n + ' achievement guide';
  return (n || g || 'xbox') + ' achievement guide';
}

function buildDirectTaQuery(ach, gameName) {
  const g = (gameName || '').trim();
  const n = (ach && ach.name) ? String(ach.name).trim() : '';
  const isGenericSecret = !n || n.toLowerCase() === 'secret achievement' || n.toLowerCase() === 'conquista secreta';
  if (ach && ach.isSecret && !ach.unlocked && isGenericSecret) {
    return g || 'secret achievements';
  }
  return n || g || 'xbox achievements';
}

function buildGuideSearchUrl(queryText) {
  return 'https://duckduckgo.com/?q=' + encodeURIComponent(queryText) +
    '&kae=d&k1=-1&kp=-1&kax=-1&kak=-1&kap=-1&kao=-1';
}

function prettyGuideDomain(domain) {
  const d = String(domain || '').toLowerCase().replace(/^www\./, '');
  if (!d) return sgTr('Guia');
  if (d.includes('trueachievements')) return 'TrueAchievements';
  if (d.includes('xboxachievements')) return 'XboxAchievements';
  if (d.includes('trophieshunter')) return 'TrophiesHunter';
  if (d.includes('exophase')) return 'Exophase';
  if (d.includes('psnprofiles')) return 'PSNProfiles';
  if (d.includes('fandom.com')) return 'Fandom Wiki';
  if (d.includes('ign.com')) return 'IGN';
  if (d.includes('powerpyx')) return 'PowerPyx';
  if (d.includes('gamerant')) return 'GameRant';
  if (d.includes('purexbox')) return 'PureXbox';
  if (d.includes('windowscentral')) return 'Windows Central';
  if (d.includes('eurogamer')) return 'Eurogamer';
  if (d.includes('gamesradar')) return 'GamesRadar';
  if (d.includes('polygon')) return 'Polygon';
  if (d.includes('reddit')) return 'Reddit';
  if (d.includes('youtube') || d.includes('youtu.be')) return 'YouTube';
  if (d.includes('steamcommunity')) return 'Steam Guides';
  return d;
}

function isAutoExtractableGuideDomain(domain) {
  const d = String(domain || '').toLowerCase();
  return d.includes('fandom.com') || d.includes('ign.com') || d.includes('powerpyx.com')
    || d.includes('gamerant.com') || d.includes('purexbox.com') || d.includes('windowscentral.com')
    || d.includes('eurogamer.net') || d.includes('polygon.com') || d.includes('gamesradar.com')
    || d.includes('steamcommunity.com') || d.includes('game8.co') || d.includes('destructoid.com')
    || d.includes('thegamer.com') || d.includes('screenrant.com') || d.includes('pushsquare.com')
    || d.includes('reddit.com');
}

function openExternalGuidePage(url, title) {
  const safeUrl = safeExternalUrl(url, false);
  if (!safeUrl) return;
  const dsBridge = getDsBridge();
  if (dsBridge) {
    try {
      if (typeof dsBridge.openInAppBrowserWithBack === 'function') {
        dsBridge.openInAppBrowserWithBack(safeUrl, title || sgTr('Guia de conquista'), sgTr('← Voltar'));
        return;
      }
      if (typeof dsBridge.openInAppBrowser === 'function') {
        dsBridge.openInAppBrowser(safeUrl, title || sgTr('Guia de conquista'));
        return;
      }
    } catch (_) {}
  }
  window.open(safeUrl, '_blank', 'noopener,noreferrer');
}

function openAchievementGuide(ach, gameName) {
  const queryText = buildTrueAchievementsQuery(ach, gameName);
  const taUrl = 'https://www.trueachievements.com/searchresults.aspx?search=' + encodeURIComponent(buildDirectTaQuery(ach, gameName));
  const ytUrl = 'https://www.youtube.com/results?search_query=' + encodeURIComponent(queryText);
  const cacheKey = ((gameName || '') + '::' + ((ach && (ach.id || ach.name)) || queryText)).toLowerCase();

  activeGuideState = {
    key: cacheKey,
    ach: ach,
    gameName: gameName || '',
    queryText: queryText,
    taUrl: taUrl,
    ytUrl: ytUrl,
    reqId: null,
    enrichReqId: null,
    mode: 'summary',
    data: achGuideCache[cacheKey] || null,
    article: null,
    loading: false
  };

  renderGuideOverlayShell();

  const dsBridge = getDsBridge();
  if (activeGuideState.data) {
    renderNativeGuideSummary(activeGuideState);
    return;
  }

  if (dsBridge && typeof dsBridge.fetchAchievementGuide === 'function') {
    startNativeGuideSearch(activeGuideState, false);
    return;
  }

  // Non-Android SmartGlass fallback: clean direct options without DuckDuckGo branding
  renderNonAndroidGuideFallback(activeGuideState);
}

function renderGuideOverlayShell() {
  const st = activeGuideState;
  const ov = document.getElementById('sgTaOverlay');
  const titleEl = document.getElementById('sgTaTitle');
  const extEl = document.getElementById('sgTaExternalLink');
  const sumEl = document.getElementById('sgTaAchSummary');
  if (!ov || !st) return;

  currentTaQuery = st.queryText;
  if (titleEl) {
    titleEl.textContent = (st.ach && st.ach.name) ? st.ach.name : sgTr('Guia de conquista');
  }
  if (extEl) {
    extEl.href = st.taUrl;
    extEl.textContent = 'TrueAchievements';
  }

  if (sumEl && st.ach) {
    const ach = st.ach;
    const unlocked = !!ach.unlocked;
    let pPct = (typeof ach.progressPercent === 'number' && Number.isFinite(ach.progressPercent))
      ? Math.max(0, Math.min(100, Math.round(ach.progressPercent)))
      : (unlocked ? 100 : 0);
    if (unlocked) pPct = 100;
    const desc = (!unlocked && ach.lockedDescription) ? ach.lockedDescription : (ach.description || '');
    const safeSumIconUrl = safeExternalUrl(ach.iconUrl, true);
    const iconHtml = safeSumIconUrl
      ? '<div class="sg-ach-icon-wrap" style="flex:0 0 34px;width:34px;height:34px;"><img src="' + escHtml(safeSumIconUrl) + '" alt=""></div>'
      : '';
    sumEl.innerHTML =
      '<div style="display:flex;align-items:center;gap:8px;">' +
        iconHtml +
        '<div style="flex:1 1 auto;min-width:0;">' +
          '<div style="display:flex;justify-content:space-between;align-items:center;gap:6px;margin-bottom:2px;">' +
            '<strong style="overflow:hidden;text-overflow:ellipsis;white-space:nowrap;">' + escHtml(ach.name || sgTr('Conquista')) + '</strong>' +
            '<span class="sg-ach-gs-badge">' + Number(ach.gamerscore || 0) + ' G</span>' +
          '</div>' +
          (desc ? '<div style="color:var(--text-dim);font-size:11px;margin-bottom:4px;">' + escHtml(desc) + '</div>' : '') +
          '<div class="sg-ach-progress-row"><div class="sg-ach-progress-track"><div class="sg-ach-progress-fill' + (pPct > 0 ? ' has-prog' : '') + '" style="width:' + pPct + '%"></div></div><span class="sg-ach-progress-txt">' + pPct + '%</span></div>' +
        '</div>' +
      '</div>';
  }

  ov.style.display = 'flex';
  ov.setAttribute('aria-hidden', 'false');
}

function startNativeGuideSearch(st, forceRefresh) {
  const resEl = document.getElementById('sgTaResults');
  const dsBridge = getDsBridge();
  if (!st || !resEl || !dsBridge || typeof dsBridge.fetchAchievementGuide !== 'function') return;

  if (forceRefresh) {
    delete achGuideCache[st.key];
    st.data = null;
    st.article = null;
    st.mode = 'summary';
  }
  const reqId = 'g' + (++guideReqSeq);
  st.reqId = reqId;
  st.enrichReqId = null;
  st.loading = true;
  resEl.innerHTML =
    '<div class="sg-guide-loading">' +
      '<div>' + escHtml(sgTr('Montando guia da conquista...')) + '</div>' +
      '<div class="sg-guide-loading-bar"><div class="sg-guide-loading-fill"></div></div>' +
    '</div>';
  try {
    dsBridge.fetchAchievementGuide(reqId, st.queryText);
  } catch (_) {
    renderNonAndroidGuideFallback(st);
  }
}

function refreshCurrentAchGuide() {
  if (!activeGuideState) return;
  const dsBridge = getDsBridge();
  if (dsBridge && typeof dsBridge.fetchAchievementGuide === 'function') {
    startNativeGuideSearch(activeGuideState, true);
  }
}

window.__onNativeGuideSearch = function (reqId, payload) {
  const st = activeGuideState;
  if (!st || st.reqId !== reqId) return;
  st.loading = false;

  const rawResults = (payload && Array.isArray(payload.results)) ? payload.results : [];
  const results = rawResults.filter(r => r && r.url && r.title && !String(r.domain || '').toLowerCase().includes('duckduckgo'));
  const featured = (payload && typeof payload.featured === 'string') ? payload.featured.trim() : '';

  st.data = {
    featured: featured,
    results: results,
    enrichedBlocks: null,
    enrichedSource: '',
    enrichedUrl: ''
  };
  if (results.length > 0 || featured) {
    achGuideCache[st.key] = st.data;
  }

  renderNativeGuideSummary(st);

  // Silently enrich with full walkthrough steps if a fast non-Cloudflare wiki/guide page is in the top results
  const dsBridge = getDsBridge();
  if (dsBridge && typeof dsBridge.fetchGuideArticle === 'function') {
    const autoCand = results.slice(0, 5).find(r => isAutoExtractableGuideDomain(r.domain));
    if (autoCand && autoCand.url) {
      const enrichId = 'e' + (++guideReqSeq);
      st.enrichReqId = enrichId;
      st._enrichCand = autoCand;
      try {
        dsBridge.fetchGuideArticle(enrichId, autoCand.url);
      } catch (_) {}
    }
  }
};

window.__onNativeGuideArticle = function (reqId, payload) {
  const st = activeGuideState;
  if (!st) return;

  // Case 1: Background auto-enrichment for summary hero card
  if (st.enrichReqId && st.enrichReqId === reqId) {
    st.enrichReqId = null;
    if (payload && payload.ok && Array.isArray(payload.blocks) && payload.blocks.length > 0 && st.data) {
      st.data.enrichedBlocks = payload.blocks.slice(0, 8);
      st.data.enrichedSource = prettyGuideDomain(st._enrichCand ? st._enrichCand.domain : '');
      st.data.enrichedUrl = payload.url || (st._enrichCand ? st._enrichCand.url : '');
      achGuideCache[st.key] = st.data;
      if (st.mode === 'summary') {
        renderNativeGuideSummary(st);
      }
    }
    return;
  }

  // Case 2: Explicit source card tapped -> Reader Mode
  if (st.articleReqId && st.articleReqId === reqId) {
    st.articleReqId = null;
    const item = st._pendingArticleItem || {};
    const url = (payload && payload.url) || item.url || '';
    const art = {
      ok: !!(payload && payload.ok && Array.isArray(payload.blocks) && payload.blocks.length > 0),
      blocked: !!(payload && payload.blocked),
      title: (payload && payload.title) || item.title || sgTr('Guia de conquista'),
      source: prettyGuideDomain(item.domain),
      url: url,
      snippet: item.snippet || '',
      blocks: (payload && Array.isArray(payload.blocks)) ? payload.blocks : []
    };
    if (art.ok && url) achArticleCache[url] = art;
    st.article = art;
    st.mode = 'article';
    renderNativeGuideArticle(st);
  }
};

function renderNativeGuideSummary(st) {
  const resEl = document.getElementById('sgTaResults');
  if (!resEl || !st) return;
  const data = st.data || { featured: '', results: [] };
  const results = Array.isArray(data.results) ? data.results : [];

  if (results.length === 0 && !data.featured) {
    resEl.innerHTML =
      '<div class="sg-ach-state">' +
        '<div>' + escHtml(sgTr('Nenhum guia encontrado automaticamente para esta conquista.')) + '</div>' +
        '<div class="sg-guide-actions" style="justify-content:center;">' +
          '<button type="button" class="btn btn-primary" onclick="refreshCurrentAchGuide()">' + escHtml(sgTr('Tentar novamente')) + '</button>' +
          '<button type="button" class="btn" onclick="openExternalGuidePage(activeGuideState.ytUrl, \'YouTube\')">▶ YouTube</button>' +
        '</div>' +
      '</div>';
    return;
  }

  // Synthesize the Hero "How to Unlock" guide card natively inside PSBox
  let heroBlocksHtml = '';
  let heroSource = '';
  if (Array.isArray(data.enrichedBlocks) && data.enrichedBlocks.length > 0) {
    heroSource = data.enrichedSource || sgTr('Guia completo');
    let stepIdx = 0;
    data.enrichedBlocks.forEach(b => {
      if (!b || !b.v) return;
      if (b.t === 'h') {
        heroBlocksHtml += '<h4>' + escHtml(b.v) + '</h4>';
      } else if (b.t === 'li') {
        stepIdx++;
        heroBlocksHtml += '<div class="sg-guide-step"><span class="sg-guide-step-num">' + stepIdx + '</span><span>' + escHtml(b.v) + '</span></div>';
      } else {
        heroBlocksHtml += '<p>' + escHtml(b.v) + '</p>';
      }
    });
  } else {
    const isBoilerplateSnippet = (txt) =>
      /track every trophy|leaderboard movement|follow completion,\s*rarity|is an achievement in .+?worth \d+\s*(points|gamerscore)|check out our full list of|browse all achievements|sign up to track/i.test(txt);
    const tips = [];
    const seenTips = new Set();
    if (data.featured && !isBoilerplateSnippet(data.featured)) {
      tips.push(data.featured);
      seenTips.add(data.featured.slice(0, 40).toLowerCase());
    }
    results.forEach(r => {
      if (tips.length >= 3) return;
      const sn = (r.snippet || '').trim();
      if (sn.length < 35 || isBoilerplateSnippet(sn)) return;
      const k = sn.slice(0, 40).toLowerCase();
      if (seenTips.has(k)) return;
      seenTips.add(k);
      if (!heroSource) heroSource = prettyGuideDomain(r.domain);
      tips.push(sn);
    });
    if (tips.length === 0 && results.length > 0 && results[0].snippet) {
      heroSource = prettyGuideDomain(results[0].domain);
      tips.push(results[0].snippet.trim());
    }
    if (tips.length === 1) {
      heroBlocksHtml = '<p>' + escHtml(tips[0]) + '</p>';
    } else {
      tips.forEach((txt, idx) => {
        heroBlocksHtml += '<div class="sg-guide-step"><span class="sg-guide-step-num">' + (idx + 1) + '</span><span>' + escHtml(txt) + '</span></div>';
      });
    }
  }

  let html = '';
  if (heroBlocksHtml) {
    html +=
      '<div class="sg-guide-hero">' +
        '<div class="sg-guide-hero-hdr">' +
          '<span class="sg-guide-badge">★ ' + escHtml(sgTr('Como desbloquear')) + '</span>' +
          (heroSource ? '<span class="sg-guide-source-pill">' + escHtml(heroSource) + '</span>' : '') +
        '</div>' +
        '<div class="sg-guide-body">' + heroBlocksHtml + '</div>' +
      '</div>';
  }

  if (results.length > 0) {
    html += '<div class="sg-guide-section-lbl">' + escHtml(sgTr('Guias encontrados')) + '</div>';
    results.forEach((item, idx) => {
      const src = prettyGuideDomain(item.domain);
      html +=
        '<button type="button" class="sg-ta-res-card" onclick="openNativeGuideSource(' + idx + ')">' +
          '<div class="sg-ta-res-top">' +
            '<span class="sg-ta-res-title">' + escHtml(item.title) + '</span>' +
            '<span class="sg-guide-source-pill">' + escHtml(src) + '</span>' +
          '</div>' +
          (item.snippet ? '<div class="sg-ta-res-snippet">' + escHtml(item.snippet) + '</div>' : '') +
        '</button>';
    });
  }

  html +=
    '<div class="sg-guide-actions">' +
      '<button type="button" class="btn" onclick="openExternalGuidePage(activeGuideState.ytUrl, \'YouTube\')">▶ ' + escHtml(sgTr('Ver vídeo no YouTube')) + '</button>' +
    '</div>';

  resEl.innerHTML = html;
}

function openNativeGuideSource(idx) {
  const st = activeGuideState;
  const resEl = document.getElementById('sgTaResults');
  if (!st || !st.data || !Array.isArray(st.data.results) || !st.data.results[idx] || !resEl) return;
  const item = st.data.results[idx];
  const d = String(item.domain || '').toLowerCase();

  // Video guides open directly in the ad-blocked viewer
  if (d.includes('youtube.com') || d.includes('youtu.be')) {
    openExternalGuidePage(item.url, item.title);
    return;
  }

  if (achArticleCache[item.url]) {
    st.article = achArticleCache[item.url];
    st.mode = 'article';
    renderNativeGuideArticle(st);
    return;
  }

  const dsBridge = getDsBridge();
  if (!dsBridge || typeof dsBridge.fetchGuideArticle !== 'function') {
    openExternalGuidePage(item.url, item.title);
    return;
  }

  const reqId = 'a' + (++guideReqSeq);
  st.articleReqId = reqId;
  st.enrichReqId = null;
  st._pendingArticleItem = item;
  st.mode = 'article';
  resEl.innerHTML =
    '<div class="sg-guide-loading">' +
      '<div>' + escHtml(sgTr('Extraindo guia sem anúncios...')) + ' (' + escHtml(prettyGuideDomain(item.domain)) + ')</div>' +
      '<div class="sg-guide-loading-bar"><div class="sg-guide-loading-fill"></div></div>' +
    '</div>';
  const safeItemUrl = safeExternalUrl(item.url, false);
  if (!safeItemUrl) return;
  try {
    dsBridge.fetchGuideArticle(reqId, safeItemUrl);
  } catch (_) {
    openExternalGuidePage(safeItemUrl, item.title);
  }
}

function renderNativeGuideArticle(st) {
  const resEl = document.getElementById('sgTaResults');
  if (!resEl || !st || !st.article) return;
  const art = st.article;

  if (!art.ok) {
    const msg = art.blocked
      ? sgTr('Esta fonte exige verificação externa no navegador. Use o resumo ou escolha outra fonte:')
      : sgTr('Não foi possível extrair o texto completo desta fonte:');
    resEl.innerHTML =
      '<div class="sg-guide-hero">' +
        '<div class="sg-guide-hero-hdr">' +
          '<span class="sg-guide-badge">' + escHtml(art.source || sgTr('Guia')) + '</span>' +
        '</div>' +
        '<div class="sg-guide-body">' +
          (art.snippet ? '<p>' + escHtml(art.snippet) + '</p>' : '') +
          '<p style="color:var(--text-dim);">' + escHtml(msg) + '</p>' +
        '</div>' +
        '<div class="sg-guide-actions">' +
          '<button type="button" class="btn btn-primary" onclick="backToGuideSummary()">← ' + escHtml(sgTr('Voltar aos guias')) + '</button>' +
          (art.url ? '<button type="button" class="btn" onclick="openExternalGuidePage(activeGuideState.article.url, activeGuideState.article.title)">' + escHtml(sgTr('Abrir página')) + '</button>' : '') +
        '</div>' +
      '</div>';
    return;
  }

  let bodyHtml = '';
  let stepIdx = 0;
  art.blocks.forEach(b => {
    if (!b || !b.v) return;
    if (b.t === 'h') {
      bodyHtml += '<h4>' + escHtml(b.v) + '</h4>';
    } else if (b.t === 'li') {
      stepIdx++;
      bodyHtml += '<div class="sg-guide-step"><span class="sg-guide-step-num">' + stepIdx + '</span><span>' + escHtml(b.v) + '</span></div>';
    } else {
      bodyHtml += '<p>' + escHtml(b.v) + '</p>';
    }
  });

  resEl.innerHTML =
    '<div class="sg-guide-hero">' +
      '<div class="sg-guide-hero-hdr">' +
        '<span class="sg-guide-badge">★ ' + escHtml(art.source || sgTr('Guia completo')) + '</span>' +
        '<button type="button" class="sg-guide-source-pill" style="cursor:pointer;" onclick="backToGuideSummary()">← ' + escHtml(sgTr('Outras fontes')) + '</button>' +
      '</div>' +
      '<div class="sg-guide-body">' + bodyHtml + '</div>' +
    '</div>';
  resEl.scrollTop = 0;
}

function backToGuideSummary() {
  if (!activeGuideState) return;
  activeGuideState.mode = 'summary';
  renderNativeGuideSummary(activeGuideState);
}

function renderNonAndroidGuideFallback(st) {
  const resEl = document.getElementById('sgTaResults');
  if (!resEl || !st) return;
  resEl.innerHTML =
    '<div class="sg-ach-state">' +
      '<div>' + escHtml(sgTr('Escolha onde abrir o guia desta conquista:')) + '</div>' +
      '<div style="display:flex;gap:8px;flex-wrap:wrap;justify-content:center;">' +
        '<a class="btn btn-primary" href="' + escHtml(st.taUrl) + '" target="_blank" rel="noopener noreferrer">TrueAchievements</a>' +
        '<a class="btn" href="' + escHtml(st.ytUrl) + '" target="_blank" rel="noopener noreferrer">YouTube</a>' +
        '<button type="button" class="btn" onclick="copyTaQuery()">' + escHtml(sgTr('Copiar busca')) + '</button>' +
      '</div>' +
    '</div>';
}

function closeTaOverlay() {
  if (activeGuideState && activeGuideState.mode === 'article') {
    backToGuideSummary();
    return;
  }
  const dsBridge = getDsBridge();
  if (dsBridge && typeof dsBridge.cancelGuideFetch === 'function') {
    try { dsBridge.cancelGuideFetch(); } catch (_) {}
  }
  activeGuideState = null;
  const ov = document.getElementById('sgTaOverlay');
  if (!ov) return;
  ov.style.display = 'none';
  ov.setAttribute('aria-hidden', 'true');
}

function copyTaQuery() {
  if (!currentTaQuery) return;
  copyTextToClipboard(currentTaQuery).then(() => {
    showToast(sgTr('Busca copiada!'));
  }).catch(() => {
    showToast(sgTr('Falha ao copiar'));
  });
}

setInterval(() => {
  if (isCurrentlyStreaming && !(typeof dualSleepActive !== 'undefined' && dualSleepActive) && isSearchTabVisible()) {
    fetchAchievements(false);
  }
}, 15000);

let dualSleepActive = false;
function toggleDualSleep(on) {
  dualSleepActive = !!on;
  const ov = document.getElementById('dualSleepOverlay');
  if (!ov) return;
  if (dualSleepActive) ov.classList.add('active');
  else ov.classList.remove('active');
}

// Periodic streaming state poll and PS5 <-> WebUI settings version sync
let isCurrentlyStreaming = false;
let statusPollTimer = null;
function scheduleStatusPoll() {
  if (statusPollTimer) clearTimeout(statusPollTimer);
  const delay = isCurrentlyStreaming ? 3000 : (isDualScreen ? (dsStatusBusy ? 750 : 2500) : 1500);
  statusPollTimer = setTimeout(pollStreamingState, delay);
}

function pollStreamingState() {
  if (statusPollTimer) {
    clearTimeout(statusPollTimer);
    statusPollTimer = null;
  }
  if (!psboxAuthReady || pairingModalOpen) return;
  if (dualSleepActive) {
    scheduleStatusPoll();
    return;
  }
  fetch('/api/status').then(r => {
    if (!r.ok) throw new Error('HTTP ' + r.status);
    return r.json();
  }).then(data => {
    if (typeof setSmartGlassLanguage === 'function' && (data.resolvedLanguage || data.language)) {
      setSmartGlassLanguage(data.resolvedLanguage || data.language);
    }
    const streaming = !!data.streaming;
    if (document.body) {
      document.body.classList.toggle('ds-streaming', streaming);
    }
    if (streaming !== isCurrentlyStreaming) {
      isCurrentlyStreaming = streaming;
      const overlay = document.getElementById('searchOverlay');
      if (overlay) overlay.style.display = streaming ? 'flex' : 'none';
      if (searchInput) searchInput.disabled = streaming;
      const stdSearchLbl = document.getElementById('stdNavSearchLabel');
      if (stdSearchLbl) {
        setSgDynamicText(stdSearchLbl, streaming ? '🏆 Troféus' : '🔍 Busca');
      }
      const dsSearchLbl = document.getElementById('dsNavSearchLabel');
      if (dsSearchLbl) {
        setSgDynamicText(dsSearchLbl, streaming ? 'Troféus' : 'Buscar');
      }
      const navSearchTab = document.getElementById('navTab-search');
      if (navSearchTab) {
        navSearchTab.title = sgTr(streaming ? 'Troféus' : 'Buscar');
      }
      resetStreamLeaveButton();
      if (streaming) {
        achLoadingPolls = 0;
        fetchAchievements(false);
      } else {
        achLastPayload = null;
        if (achRetryTimer) {
          clearTimeout(achRetryTimer);
          achRetryTimer = null;
        }
        closeTaOverlay();
      }
      if (isDualScreen) {
        switchTab(streaming ? 'stream' : 'search');
      } else if (streaming && isFpsChartVisible()) {
        fetchStatsNow();
        scheduleFpsChartResizeDraw();
      }
    }
    if (data.settingsVersion !== undefined && data.settingsVersion !== lastSettingsVersion) {
      lastSettingsVersion = data.settingsVersion;
      applyLoadedSettings(data);
      loadStreamMenuState();
    } else {
      applyPlatformAdaptation(data);
    }
    if (isDualScreen) {
      updateDualScreenDashboard(data);
      notifyDsUiReadyOnce();
    } else {
      const logsTab = document.getElementById('tab-logs');
      if ((logsTab && logsTab.classList.contains('active')) || gfnStoreLinkActive) {
        refreshAccounts(false);
      }
    }
  }).catch(() => {
    if (isDualScreen) notifyDsUiReadyOnce();
  }).finally(() => {
    if (psboxAuthReady && !pairingModalOpen) {
      scheduleStatusPoll();
    }
  });
}

let dsUiReadySent = false;
function notifyDsUiReadyOnce() {
  if (dsUiReadySent) return;
  dsUiReadySent = true;
  const dsBridge = getDsBridge();
  if (dsBridge && typeof dsBridge.notifyUiReady === 'function') {
    requestAnimationFrame(() => requestAnimationFrame(() => {
      try { dsBridge.notifyUiReady(); } catch (_) {}
    }));
  }
}
pollStreamingState();

// Gamepad keepalive while gamepad tab is open (300ms ensures held buttons never drop)
setInterval(() => {
  if (isDualScreen) return;
  const gpPane = document.getElementById('tab-gamepad');
  if (gpPane && gpPane.style.display !== 'none') {
    sendPadState(false);
  }
}, 300);

const compactGamepadQuery = window.matchMedia('(max-width: 1024px), (hover: none) and (pointer: coarse)');
compactGamepadQuery.addEventListener?.('change', () => updateGamepadScale());

function updateGamepadScale() {
  const container = document.getElementById('gamepadScaleContainer');
  const card = document.getElementById('gamepadCard');
  if (!container || !card) return;
  const isFs = card.classList.contains('gamepad-fullscreen') || document.fullscreenElement === card || document.webkitFullscreenElement === card;
  const isLandscape = window.innerWidth > window.innerHeight;
  const compact = compactGamepadQuery.matches && !isDualScreen && !isFs && !isStudioEditing;
  const players = card.querySelector('.player-bar-container');
  const fullscreenToolbar = document.getElementById('gamepadFullscreenToolbar');
  const useFullscreenToolbar = isFs && !isDualScreen;
  const playersHome = useFullscreenToolbar ? fullscreenToolbar :
    document.getElementById(isStudioEditing ? 'studioToolbarPlayers' : compact ? 'gamepadToolbarPlayers' : 'mod_player_bar');
  if (players && playersHome && players.parentElement !== playersHome) playersHome.append(players);
  const exit = document.getElementById('btn_exit_fs');
  const exitHome = useFullscreenToolbar ? fullscreenToolbar : document.querySelector('#mod_center_sys .center-sys-container');
  if (exitHome && exit.parentElement !== exitHome) exitHome.append(exit);
  card.classList.toggle('compact-gamepad', compact);

  const responsive = !isDualScreen && (isFs || compact || isStudioEditing);
  card.classList.toggle('responsive-gamepad', responsive);
  if (responsive && container.clientWidth && container.clientHeight) {
    const width = isLandscape ? 915 : 412;
    const height = isLandscape ? 428 : 680;
    const availableWidth = Math.max(1, container.clientWidth - (isStudioEditing ? 12 : 0));
    const widthScale = availableWidth / width;
    const heightScale = container.clientHeight / height;
    const scale = Math.min(1, widthScale, isStudioEditing && !isLandscape ? 1 : heightScale);
    card.style.setProperty('--gp-layout-width', `${Math.floor(availableWidth / scale)}px`);
    card.style.setProperty('--gp-layout-height', `${Math.max(height, Math.floor(container.clientHeight / scale))}px`);
    document.documentElement.style.setProperty('--gp-scale', String(scale));
    applyStudioLayout();
    return;
  }

  if (isFs) {
    const w = window.innerWidth;
    const h = window.innerHeight;
    const availW = container.clientWidth ? Math.max(200, container.clientWidth - 8) : (w - 28);
    const availH = container.clientHeight ? Math.max(150, container.clientHeight - 8) : (h - 20);
    if (!isLandscape) {
      const scale = Math.min(1.2, Math.max(0.4, Math.min(availW / 412, availH / 680)));
      document.documentElement.style.setProperty('--gp-fs-scale', scale.toFixed(3));
      document.documentElement.style.setProperty('--gp-scale', scale.toFixed(3));
    } else {
      const scale = Math.min(1.2, Math.max(0.4, Math.min(availW / 915, availH / 412)));
      document.documentElement.style.setProperty('--gp-fs-scale', scale.toFixed(3));
      document.documentElement.style.setProperty('--gp-scale', scale.toFixed(3));
    }
    applyStudioLayout();
    return;
  }

  let availW = container.clientWidth;
  if (!availW) {
    const padding = window.innerWidth <= 600 ? 16 : 32;
    availW = Math.max(0, window.innerWidth - padding);
  }

  if (!isLandscape) {
    const targetW = Math.max(0, availW - 16);
    const scale = Math.min(1, Math.max(0.4, targetW / 412));
    document.documentElement.style.setProperty('--gp-scale', scale.toFixed(3));
  } else {
    const targetW = Math.max(0, availW - 16);
    const availH = window.innerHeight;
    const targetH = Math.max(120, availH - 78);
    const scale = Math.min(1, Math.max(0.35, Math.min(targetW / 915, targetH / 412)));
    document.documentElement.style.setProperty('--gp-scale', scale.toFixed(3));
  }
  applyStudioLayout();
}
window.addEventListener('resize', updateGamepadScale);
window.addEventListener('storage', event => {
  if (event.key !== 'psbox_layout_studio_v1' || isStudioEditing) return;
  studioLayout = loadStudioLayout();
  applyStudioLayout();
});
window.addEventListener('orientationchange', () => setTimeout(updateGamepadScale, 50));
window.addEventListener('DOMContentLoaded', updateGamepadScale);
if (window.ResizeObserver) {
  const ro = new ResizeObserver(() => updateGamepadScale());
  const cardEl = document.getElementById('gamepadCard');
  if (cardEl) ro.observe(cardEl);
  const viewport = document.getElementById('gamepadScaleContainer');
  if (viewport) {
    const fitObserver = new ResizeObserver(() => {
      if (cardEl?.classList.contains('responsive-gamepad')) updateGamepadScale();
    });
    fitObserver.observe(viewport);
  }
}

// Hash & route navigation support: #gamepad, #gamepad-fs, #logs, #settings, /boost, /gamepad, etc.
function checkHashNav() {
  const p = (location.pathname || '').toLowerCase();
  if (p.includes('/boost')) {
    switchTab('stream');
  } else if (p.includes('/gamepad')) {
    switchTab('gamepad');
  }
  const h = (location.hash || '').replace('#', '');
  if (!h) return;
  if (h === 'gamepad-fs') {
    switchTab('gamepad');
    const card = document.getElementById('gamepadCard');
    if (card && !card.classList.contains('gamepad-fullscreen')) {
      toggleGamepadFullscreen();
    }
  } else if (document.getElementById('tab-' + h)) {
    switchTab(h);
  }
}
window.addEventListener('hashchange', checkHashNav);
checkHashNav();


// === Dual-Screen Minigame Companion (TCG Inspector + Touch Hand) ===
let mgMinimized = false;
let mgLastMode = 'none';
let mgLastJson = '';
let mgPollTimer = null;

function escHtml(s) {
  return String(s == null ? '' : s)
    .replace(/&/g, '&amp;').replace(/</g, '&lt;')
    .replace(/>/g, '&gt;').replace(/"/g, '&quot;');
}

function setMinigameMinimized(min) {
  mgMinimized = !!min;
  const ov = document.getElementById('minigameOverlay');
  const fab = document.getElementById('mgRestoreFab');
  if (!ov || !fab) return;
  const isTcg = mgLastMode === 'tcg';
  const isLoftSg = mgLastMode === 'loft_smartglass';
  ov.classList.toggle('active', isTcg && !mgMinimized);
  fab.style.display = ((isTcg && mgMinimized) || isLoftSg) ? 'inline-flex' : 'none';
  fab.textContent = isLoftSg ? '🏠 Loft' : 'TCG';
}

function restoreCompanionView() {
  if (mgLastMode === 'loft_smartglass') {
    sendMinigameAction({ action: 'loft_restore_native' });
  } else {
    setMinigameMinimized(false);
  }
}

function sendMinigameAction(payload) {
  fetch('/api/minigame/action', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(payload || {})
  }).then(() => pollMinigameState()).catch(() => {});
}

function tcgCardUrl(c, liveStats) {
  const foil = c.foil ? 1 : 0;
  const fa = c.fullArt ? 1 : 0;
  const atk = (liveStats && c.isCreature && c.atk !== undefined) ? c.atk : -1;
  const hp = (liveStats && c.isCreature && c.hp !== undefined) ? c.hp : -1;
  const mhp = (liveStats && c.isCreature && c.maxHp !== undefined) ? c.maxHp : -1;
  return '/api/tcg/card/' + encodeURIComponent(c.id) + '/' + foil + '/' + fa + '/' + atk + '/' + hp + '/' + mhp + '.png';
}

let mgLastHandKey = '';

function renderTcgCompanion(data) {
  const stage = document.getElementById('mgRealStage');
  const focusImg = document.getElementById('mgFocusCardImg');
  const focusEmpty = document.getElementById('mgFocusEmpty');
  const handCol = document.getElementById('mgHandCol');
  const handEl = document.getElementById('mgTcgHand');

  const duel = data.duel || null;
  if (duel) {
    stage.classList.add('duel-mode');
    handCol.style.display = 'flex';
    const hand = duel.hand || [];
    const handKey = JSON.stringify({ myTurn: !!duel.myTurn, hand });
    if (handKey !== mgLastHandKey) {
      mgLastHandKey = handKey;
      // Compute full-card width so up to 6 cards fit side-by-side without scrolling, and >6 scroll horizontally.
      const count = hand.length;
      const maxW = count > 0 ? Math.min(101, Math.max(76, Math.floor((616 - Math.max(0, count - 1) * 6) / count))) : 101;
      const maxH = Math.round(maxW * 1.4);
      let hHtml = '';
      hand.forEach(c => {
        const cls = 'mg-hand-slot' +
          (c.selected ? ' selected' : (c.playable ? ' playable' : '')) +
          (duel.myTurn && !c.playable ? ' dimmed' : '');
        const url = tcgCardUrl(c, false);
        hHtml += '<div class="' + cls + '" style="width:' + maxW + 'px;height:' + maxH + 'px" onclick="onTcgHandTap(' + c.index + ',' + (c.selected ? 'true' : 'false') + ')">' +
          '<img src="' + url + '" alt="' + escHtml(c.name) + '"></div>';
      });
      handEl.style.justifyContent = count > 7 ? 'flex-start' : 'center';
      handEl.innerHTML = hHtml || '<div class="mg-empty">Mão vazia</div>';
      const selEl = handEl.querySelector('.mg-hand-slot.selected');
      if (selEl && selEl.scrollIntoView) {
        selEl.scrollIntoView({ behavior: 'smooth', inline: 'center', block: 'nearest' });
      }
    }
  } else {
    stage.classList.remove('duel-mode');
    handCol.style.display = 'none';
    mgLastHandKey = '';
  }

  const fc = data.focusedCard || null;
  if (fc && fc.id) {
    const url = tcgCardUrl(fc, !!duel);
    if (focusImg.getAttribute('src') !== url) focusImg.setAttribute('src', url);
    focusImg.style.display = 'block';
    focusEmpty.style.display = 'none';
  } else {
    focusImg.style.display = 'none';
    focusEmpty.style.display = 'block';
  }
}

function onTcgHandTap(index, alreadySelected) {
  sendMinigameAction({ action: 'select_hand', index: index, play: !!alreadySelected });
}

function pollMinigameState() {
  if (!psboxAuthReady || pairingModalOpen) return;
  if (document.hidden || isCurrentlyStreaming || (document.body && document.body.classList.contains('dual-asleep'))) {
    mgPollTimer = setTimeout(pollMinigameState, isCurrentlyStreaming ? 4000 : 1500);
    return;
  }
  fetch('/api/minigame')
    .then(r => r.ok ? r.json() : null)
    .then(data => {
      if (!data) {
        if (psboxAuthReady && !pairingModalOpen) {
          mgPollTimer = setTimeout(pollMinigameState, 2000);
        }
        return;
      }
      const mode = data.mode || 'none';
      if (mode !== mgLastMode) {
        mgLastMode = mode;
        mgMinimized = false;
        setMinigameMinimized(false);
        // During TCG on dual-screen handhelds, ensure Battle (MainActivity) is on the TOP display
        // and Hand + Inspector (SmartGlassActivity) is on the BOTTOM display (Display 0 on RG DS).
        if (window.AndroidDualScreen && window.AndroidDualScreen.getDisplayId && window.AndroidDualScreen.swapScreens) {
          try {
            const sgDisp = window.AndroidDualScreen.getDisplayId();
            if (mode === 'tcg' && sgDisp !== 0) {
              sessionStorage.setItem('psboxTcgAutoSwapped', '1');
              window.AndroidDualScreen.swapScreens();
            } else if (mode !== 'tcg' && sessionStorage.getItem('psboxTcgAutoSwapped') === '1') {
              sessionStorage.removeItem('psboxTcgAutoSwapped');
              window.AndroidDualScreen.swapScreens();
            }
          } catch (_) {}
        }
      }
      if (mode === 'tcg') {
        const raw = JSON.stringify(data);
        if (raw !== mgLastJson) {
          mgLastJson = raw;
          renderTcgCompanion(data);
        }
        mgPollTimer = setTimeout(pollMinigameState, 120);
      } else {
        mgLastJson = '';
        mgPollTimer = setTimeout(pollMinigameState, 1200);
      }
    })
    .catch(() => {
      mgPollTimer = setTimeout(pollMinigameState, 2000);
    });
}
setTimeout(pollMinigameState, 800);


// === SmartGlass WebUI Localization (PT-BR, EN, ES, FR, DE, IT) ===
const SG_I18N_DICT = {"🔍 Busca": ["🔍 Search", "🔍 Buscar", "🔍 Recherche", "🔍 Suche", "🔍 Cerca"], "⚙️ Configurações": ["⚙️ Settings", "⚙️ Ajustes", "⚙️ Paramètres", "⚙️ Einstellungen", "⚙️ Impostazioni"], "📺 Jogo Atual": ["📺 Current Game", "📺 Juego Actual", "📺 Jeu Actuel", "📺 Aktuelles Spiel", "📺 Gioco Attuale"], "🎮 Mapeamento": ["🎮 Mapping", "🎮 Mapeo", "🎮 Mappage", "🎮 Belegung", "🎮 Mappatura"], "🕹️ Controle": ["🕹️ Gamepad", "🕹️ Mando", "🕹️ Manette", "🕹️ Controller", "🕹️ Controller"], "📋 Logs": ["📋 Logs", "📋 Registros", "📋 Journaux", "📋 Protokolle", "📋 Log"], "Trocar tela superior e inferior": ["Swap top and bottom screens", "Intercambiar pantalla superior e inferior", "Inverser écran supérieur et inférieur", "Oberen und unteren Bildschirm tauschen", "Scambia schermo superiore e inferiore"], "Apagar tela inferior": ["Turn off bottom screen", "Apagar pantalla inferior", "Éteindre l'écran inférieur", "Unteren Bildschirm ausschalten", "Spegni schermo inferiore"], "Toque para acordar a tela SmartGlass": ["Tap to wake SmartGlass screen", "Toca para activar la pantalla SmartGlass", "Touchez pour réveiller l'écran SmartGlass", "Tippen zum Aufwecken des SmartGlass-Bildschirms", "Tocca per riattivare lo schermo SmartGlass"], "⚙️ Configurações Gerais": ["⚙️ General Settings", "⚙️ Ajustes Generales", "⚙️ Paramètres Généraux", "⚙️ Allgemeine Einstellungen", "⚙️ Impostazioni Generali"], "Ajuste a imagem, a transmissão e o comportamento do aplicativo. Os ajustes do controle ficam em Mapeamento.": ["Adjust image, streaming, and app behavior. Controller settings are in Mapping.", "Ajusta la imagen, la transmisión y el comportamiento de la aplicación. Los ajustes del mando están en Mapeo.", "Ajustez l'image, le streaming et le comportement de l'application. Les réglages manette sont dans Mappage.", "Passe Bild, Streaming und App-Verhalten an. Controller-Einstellungen findest du unter Belegung.", "Regola immagine, streaming e comportamento dell'app. Le impostazioni controller sono in Mappatura."], "Decodificador de Vídeo": ["Video Decoder", "Decodificador de Video", "Décodeur Vidéo", "Videodecoder", "Decoder Video"], "GPU (Hardware)": ["GPU (Hardware)", "GPU (Hardware)", "GPU (Matériel)", "GPU (Hardware)", "GPU (Hardware)"], "CPU (Software)": ["CPU (Software)", "CPU (Software)", "CPU (Logiciel)", "CPU (Software)", "CPU (Software)"], "Resolução": ["Resolution", "Resolución", "Résolution", "Auflösung", "Risoluzione"], "Auto (melhor)": ["Auto (best)", "Auto (mejor)", "Auto (meilleure)", "Auto (beste)", "Auto (migliore)"], "1440p (experimental)": ["1440p (experimental)", "1440p (experimental)", "1440p (expérimental)", "1440p (experimentell)", "1440p (sperimentale)"], "Proporção da Tela (Jogo)": ["Aspect Ratio (Game)", "Relación de Aspecto (Juego)", "Format d'Image (Jeu)", "Seitenverhältnis (Spiel)", "Proporzioni Schermo (Gioco)"], "16:9 (Padrão)": ["16:9 (Default)", "16:9 (Predeterminado)", "16:9 (Par défaut)", "16:9 (Standard)", "16:9 (Predefinito)"], "Esticar (Tela Cheia)": ["Stretch (Fullscreen)", "Estirar (Pantalla Completa)", "Étirer (Plein Écran)", "Strecken (Vollbild)", "Adatta (Schermo Intero)"], "Zoom (Sem Barras)": ["Zoom (No Bars)", "Zoom (Sin Barras)", "Zoom (Sans Bandes)", "Zoom (Ohne Balken)", "Zoom (Senza Bande)"], "Upscaler de Imagem": ["Image Upscaler", "Escalador de Imagen", "Mise à l'Échelle", "Bild-Upscaler", "Upscaler Immagine"], "Suavização (Deband)": ["Smoothing (Deband)", "Suavizado (Deband)", "Lissage (Deband)", "Glättung (Deband)", "Sfumatura (Deband)"], "Baixa": ["Low", "Baja", "Faible", "Niedrig", "Bassa"], "Média": ["Medium", "Media", "Moyenne", "Mittel", "Media"], "Alta": ["High", "Alta", "Élevée", "Hoch", "Alta"], "Limitador de FPS": ["FPS Limiter", "Limitador de FPS", "Limiteur de FPS", "FPS-Begrenzer", "Limitatore FPS"], "Ilimitado": ["Unlimited", "Ilimitado", "Illimité", "Unbegrenzt", "Illimitato"], "Nitidez CAS": ["CAS Sharpness", "Nitidez CAS", "Netteté CAS", "CAS-Schärfe", "Nitidezza CAS"], "Bitrate Máximo": ["Max Bitrate", "Bitrate Máximo", "Débit Maximal", "Max. Bitrate", "Bitrate Massimo"], "Sem Limite": ["Unlimited", "Sin Límite", "Sans Limite", "Kein Limit", "Senza Limite"], "Automático:": ["Auto:", "Automático:", "Automatique :", "Automatisch:", "Automatico:"], "usa o teto nativo do perfil Xbox (720p ~12 Mbps, 1080p ~25–30 Mbps, 1440p ~40 Mbps).": ["uses the native Xbox profile cap (720p ~12 Mbps, 1080p ~25–30 Mbps, 1440p ~40 Mbps).", "usa el tope nativo del perfil Xbox (720p ~12 Mbps, 1080p ~25–30 Mbps, 1440p ~40 Mbps).", "utilise le plafond natif Xbox (720p ~12 Mbps, 1080p ~25–30 Mbps, 1440p ~40 Mbps).", "nutzt das native Xbox-Limit (720p ~12 Mbit/s, 1080p ~25–30 Mbit/s, 1440p ~40 Mbit/s).", "usa il limite nativo Xbox (720p ~12 Mbps, 1080p ~25–30 Mbps, 1440p ~40 Mbps)."], "Sem Limite:": ["Unlimited:", "Sin Límite:", "Sans Limite :", "Kein Limit:", "Senza Limite:"], "remove a trava do app até o limite real do servidor Xbox. *Valores acima de 15 Mbps são experimentais.": ["removes the app cap up to the real Xbox server limit. *Values above 15 Mbps are experimental.", "elimina el límite de la app hasta el tope real del servidor Xbox. *Valores sobre 15 Mbps son experimentales.", "supprime la limite de l'app jusqu'au plafond serveur Xbox. *Au-delà de 15 Mbps est expérimental.", "entfernt das App-Limit bis zum echten Xbox-Serverlimit. *Werte über 15 Mbit/s sind experimentell.", "rimuove il limite dell'app fino al tetto del server Xbox. *Valori sopra 15 Mbps sono sperimentali."], "Modo 120 Hz (VRR)": ["120 Hz Mode (VRR)", "Modo 120 Hz (VRR)", "Mode 120 Hz (VRR)", "120-Hz-Modus (VRR)", "Modalità 120 Hz (VRR)"], "Aviso Sonoro de Fila": ["Queue Sound Alert", "Alerta Sonora de Cola", "Alerte Sonore de File", "Warteschlangen-Warnton", "Avviso Sonoro Coda"], "Saída do Chat de Voz": ["Voice Chat Output", "Salida de Chat de Voz", "Sortie Chat Vocal", "Sprachchat-Ausgabe", "Uscita Chat Vocale"], "Tamanho da Interface": ["UI Scale", "Tamaño de Interfaz", "Taille de l'Interface", "UI-Größe", "Dimensione Interfaccia"], "Normal (100%)": ["Normal (100%)", "Normal (100%)", "Normale (100%)", "Normal (100%)", "Normale (100%)"], "Grande (115%)": ["Large (115%)", "Grande (115%)", "Grande (115%)", "Groß (115%)", "Grande (115%)"], "Extra Grande (130%)": ["Extra Large (130%)", "Extra Grande (130%)", "Très Grande (130%)", "Sehr Groß (130%)", "Extra Grande (130%)"], "País da loja": ["Store Country", "País de la tienda", "Pays de la boutique", "Store-Land", "Paese dello store"], "Auto (conta)": ["Auto (account)", "Auto (cuenta)", "Auto (compte)", "Auto (Konto)", "Auto (account)"], "Brasil": ["Brazil", "Brasil", "Brésil", "Brasilien", "Brasile"], "Japão": ["Japan", "Japón", "Japon", "Japan", "Giappone"], "Coreia do Sul": ["South Korea", "Corea del Sur", "Corée du Sud", "Südkorea", "Corea del Sud"], "Polônia": ["Poland", "Polonia", "Pologne", "Polen", "Polonia"], "Estados Unidos": ["United States", "Estados Unidos", "États-Unis", "Vereinigte Staaten", "Stati Uniti"], "Define o catálogo, os preços e as ofertas. Não altera a região de streaming.": ["Sets catalog, prices, and deals. Does not change streaming region.", "Define el catálogo, precios y ofertas. No cambia la región de streaming.", "Définit le catalogue, les prix et les offres. Ne change pas la région de streaming.", "Bestimmt Katalog, Preise und Angebote. Ändert nicht die Streaming-Region.", "Imposta catalogo, prezzi e offerte. Non cambia la regione di streaming."], "Salvar Configurações": ["Save Settings", "Guardar Ajustes", "Enregistrer les Paramètres", "Einstellungen speichern", "Salva Impostazioni"], "Abrir Guia Xbox": ["Open Xbox Guide", "Abrir Guía Xbox", "Ouvrir le Guide Xbox", "Xbox-Guide öffnen", "Apri Guida Xbox"], "Encerrar Transmissão": ["End Stream", "Finalizar Transmisión", "Terminer le Stream", "Stream beenden", "Termina Streaming"], "🟢 Botão Xbox": ["🟢 Xbox Button", "🟢 Botón Xbox", "🟢 Bouton Xbox", "🟢 Xbox-Taste", "🟢 Tasto Xbox"], "🔴 Sair do Jogo": ["🔴 Leave Game", "🔴 Salir del Juego", "🔴 Quitter le Jeu", "🔴 Spiel verlassen", "🔴 Esci dal Gioco"], "⚠️ Confirmar Sair": ["⚠️ Confirm Leave", "⚠️ Confirmar Salida", "⚠️ Confirmer Quitter", "⚠️ Verlassen bestätigen", "⚠️ Conferma Uscita"], "📺 Jogo Atual & Telemetria": ["📺 Current Game & Telemetry", "📺 Juego Actual y Telemetría", "📺 Jeu Actuel et Télémétrie", "📺 Aktuelles Spiel & Telemetrie", "📺 Gioco Attuale e Telemetria"], "Métricas da transmissão em tempo real, atualizadas a cada segundo. Somente leitura.": ["Real-time stream metrics, updated every second. Read-only.", "Métricas de transmisión en tiempo real, actualizadas cada segundo. Solo lectura.", "Métriques de stream en temps réel, actualisées chaque seconde. Lecture seule.", "Echtzeit-Stream-Metriken, jede Sekunde aktualisiert. Schreibgeschützt.", "Metriche di streaming in tempo reale, aggiornate ogni secondo. Sola lettura."], "Imagem": ["Video", "Imagen", "Image", "Bild", "Immagine"], "QP (Qualidade)": ["QP (Quality)", "QP (Calidad)", "QP (Qualité)", "QP (Qualität)", "QP (Qualità)"], "Decodificação (média / pico)": ["Decode (avg / peak)", "Decodificación (prom. / pico)", "Décodage (moy. / pic)", "Dekodierung (Ø / Spitze)", "Decodifica (media / picco)"], "Desenho GPU (média / pico)": ["GPU Draw (avg / peak)", "Render GPU (prom. / pico)", "Rendu GPU (moy. / pic)", "GPU-Zeichnen (Ø / Spitze)", "Rendering GPU (media / picco)"], "Chegada até a tela (média / pico)": ["Arrival to screen (avg / peak)", "Llegada a pantalla (prom. / pico)", "Arrivée à l'écran (moy. / pic)", "Ankunft bis Bildschirm (Ø / Spitze)", "Arrivo a schermo (media / picco)"], "1º pacote até a tela (média / pico)": ["1st packet to screen (avg / peak)", "1.er paquete a pantalla (prom. / pico)", "1er paquet à l'écran (moy. / pic)", "1. Paket bis Bildschirm (Ø / Spitze)", "1° pacchetto a schermo (media / picco)"], "Quadros pulados (agora / total)": ["Dropped frames (now / total)", "Cuadros omitidos (ahora / total)", "Images sautées (actuel / total)", "Übersprungene Frames (jetzt / gesamt)", "Fotogrammi saltati (ora / totale)"], "Rede": ["Network", "Red", "Réseau", "Netzwerk", "Rete"], "Região": ["Region", "Región", "Région", "Region", "Regione"], "RTT (atual / melhor)": ["RTT (current / best)", "RTT (actual / mejor)", "RTT (actuel / meilleur)", "RTT (aktuell / best)", "RTT (attuale / migliore)"], "Perda de pacotes": ["Packet loss", "Pérdida de paquetes", "Perte de paquets", "Paketverlust", "Perdita pacchetti"], "Maior pausa entre pacotes": ["Max packet gap", "Mayor pausa entre paquetes", "Plus grande pause paquets", "Größte Paketpause", "Pausa massima tra pacchetti"], "Quadros chegando juntos": ["Frame bursts", "Cuadros llegando juntos", "Rafales d'images", "Frame-Bursts", "Raffica di fotogrammi"], "Atraso do quadro na rede": ["Network frame delay", "Retraso de cuadro en red", "Délai d'image réseau", "Netzwerk-Frame-Verzögerung", "Ritardo fotogramma rete"], "Pacotes perdidos / recuperados": ["Lost / recovered packets", "Paquetes perdidos / recuperados", "Paquets perdus / récupérés", "Verlorene / wiederhergestellte Pakete", "Pacchetti persi / recuperati"], "Reenvios pedidos (NACK)": ["Retransmits requested (NACK)", "Reenvíos solicitados (NACK)", "Retransmissions (NACK)", "Erneute Anfragen (NACK)", "Ritrasmissioni (NACK)"], "Quadros perdidos na rede": ["Frames lost on network", "Cuadros perdidos en red", "Images perdues sur réseau", "Frames im Netzwerk verloren", "Fotogrammi persi in rete"], "Pedidos de keyframe": ["Keyframe requests", "Solicitudes de keyframe", "Demandes de keyframe", "Keyframe-Anfragen", "Richieste keyframe"], "Banda estimada (REMB)": ["Estimated bandwidth (REMB)", "Ancho de banda estimado (REMB)", "Bande passante estimée (REMB)", "Geschätzte Bandbreite (REMB)", "Banda stimata (REMB)"], "Reconexões": ["Reconnects", "Reconexiones", "Reconnexions", "Neuverbindungen", "Riconnessioni"], "Sessão": ["Session", "Sesión", "Session", "Sitzung", "Sessione"], "Tempo de jogo": ["Play time", "Tiempo de juego", "Temps de jeu", "Spielzeit", "Tempo di gioco"], "Segundos com problema": ["Stutter seconds", "Segundos con problemas", "Secondes perturbées", "Problemsekunden", "Secondi con problemi"], "Quadros atrasados / falhas": ["Late frames / glitches", "Cuadros atrasados / fallos", "Images en retard / erreurs", "Verspätete Frames / Fehler", "Fotogrammi in ritardo / errori"], "Como ler:": ["How to read:", "Cómo leer:", "Comment lire :", "Lesehilfe:", "Come leggere:"], "pausas entre pacotes acima de ~100 ms com vários quadros chegando juntos indicam engasgo de rede (Wi-Fi ou rota). Decodificação ou desenho com pico alto indicam o console. \"Agora\" é o último segundo.": ["packet gaps above ~100 ms with bursty frames indicate network stutter (Wi-Fi or route). High decode or draw spikes point to the device. \"Now\" is the last second.", "pausas de paquetes superiores a ~100 ms con cuadros juntos indican fallo de red (Wi-Fi o ruta). Picos altos de decodificación o GPU indican el dispositivo. \"Ahora\" es el último segundo.", "des pauses > ~100 ms avec rafales indiquent un souci réseau (Wi-Fi ou route). Des pics de décodage ou GPU indiquent l'appareil. « Actuel » correspond à la dernière seconde.", "Paketpausen über ~100 ms mit Frame-Bursts deuten auf Netzwerkprobleme (WLAN/Route) hin. Hohe Dekodier-/GPU-Spitzen deuten auf das Gerät hin. \"Jetzt\" ist die letzte Sekunde.", "pause tra pacchetti sopra ~100 ms con raffiche indicano problemi di rete (Wi-Fi o rotta). Picchi alti di decodifica o GPU indicano il dispositivo. \"Ora\" è l'ultimo secondo."], "Sem transmissão.": ["Not streaming.", "Sin transmisión.", "Pas de stream.", "Kein Stream aktiv.", "Nessuno streaming."], "Conexão degradada.": ["Degraded connection.", "Conexión degradada.", "Connexion dégradée.", "Verbindung beeinträchtigt.", "Connessione degradata."], "Conexão estável.": ["Stable connection.", "Conexión estable.", "Connexion stable.", "Verbindung stabil.", "Connessione stabile."], "🔒 Desativado enquanto jogando": ["🔒 Disabled while playing", "🔒 Desactivado mientras juegas", "🔒 Désactivé en jeu", "🔒 Beim Spielen deaktiviert", "🔒 Disattivato durante il gioco"], "🔍 Teclado Remoto para Busca": ["🔍 Remote Search Keyboard", "🔍 Teclado Remoto de Búsqueda", "🔍 Clavier de Recherche à Distance", "🔍 Fern-Suchtastatur", "🔍 Tastiera Remota di Ricerca"], "Digite no celular para atualizar a pesquisa ativa na TV em tempo real sem precisar do controle.": ["Type here to update the active search on the main screen in real time without using a controller.", "Escribe aquí para actualizar la búsqueda en la pantalla principal en tiempo real sin usar el mando.", "Tapez ici pour mettre à jour la recherche sur l'écran principal en temps réel sans manette.", "Tippe hier, um die Suche auf dem Hauptbildschirm in Echtzeit ohne Controller zu aktualisieren.", "Digita qui per aggiornare la ricerca sullo schermo principale in tempo reale senza usare il controller."], "☁️ Cloud Gaming": ["☁️ Cloud Gaming", "☁️ Cloud Gaming", "☁️ Cloud Gaming", "☁️ Cloud Gaming", "☁️ Cloud Gaming"], "Cloud Gaming": ["Cloud Gaming", "Cloud Gaming", "Cloud Gaming", "Cloud Gaming", "Cloud Gaming"], "📚 Own Games": ["📚 Own Games", "📚 Juegos propios", "📚 Jeux possédés", "📚 Eigene Spiele", "📚 Giochi posseduti"], "Own Games": ["Own Games", "Juegos propios", "Jeux possédés", "Eigene Spiele", "Giochi posseduti"], "Central de Contas": ["Account Center", "Centro de cuentas", "Centre des comptes", "Kontocenter", "Centro account"], "Conectar Xbox": ["Connect Xbox", "Conectar Xbox", "Connecter Xbox", "Xbox verbinden", "Collega Xbox"], "Desconectar Xbox": ["Disconnect Xbox", "Desconectar Xbox", "Déconnecter Xbox", "Xbox trennen", "Scollega Xbox"], "Conectar GFN": ["Connect GFN", "Conectar GFN", "Connecter GFN", "GFN verbinden", "Collega GFN"], "Desconectar GFN": ["Disconnect GFN", "Desconectar GFN", "Déconnecter GFN", "GFN trennen", "Scollega GFN"], "Enviar Token": ["Submit Token", "Enviar Token", "Envoyer le Jeton", "Token senden", "Invia Token"], "Nome no PSBox Loft": ["PSBox Loft Name", "Nombre PSBox Loft", "Nom PSBox Loft", "PSBox-Loft-Name", "Nome PSBox Loft"], "Salvar Nome": ["Save Name", "Guardar Nombre", "Enregistrer", "Namen speichern", "Salva Nome"], "Desconectado": ["Disconnected", "Desconectado", "Non connecté", "Nicht verbunden", "Non connesso"], "Cole código OAuth ou token GFN...": ["Paste OAuth code or GFN token...", "Pega código OAuth o token GFN...", "Collez le code OAuth ou jeton GFN...", "OAuth-Code oder GFN-Token einfügen...", "Incolla codice OAuth o token GFN..."], "Nome de exibição no PSBox...": ["PSBox display name...", "Nombre visible en PSBox...", "Nom d'affichage PSBox...", "PSBox-Anzeigename...", "Nome visualizzato PSBox..."], "Digite o nome de um jogo...": ["Type a game name...", "Escribe el nombre de un juego...", "Tapez le nom d'un jeu...", "Spielnamen eingeben...", "Digita il nome di un gioco..."], "Limpar": ["Clear", "Limpiar", "Effacer", "Leeren", "Cancella"], "Filtros da pesquisa:": ["Search filters:", "Filtros de búsqueda:", "Filtres de recherche :", "Suchfilter:", "Filtri di ricerca:"], "👑 Plano:": ["👑 Plan:", "👑 Plan:", "👑 Offre :", "👑 Abo:", "👑 Piano:"], "Meu plano": ["My plan", "Mi plan", "Mon offre", "Mein Abo", "Il mio piano"], "Todos os planos": ["All plans", "Todos los planes", "Toutes les offres", "Alle Abos", "Tutti i piani"], "🎮 Console:": ["🎮 Console:", "🎮 Consola:", "🎮 Console :", "🎮 Konsole:", "🎮 Console:"], "Todos": ["All", "Todos", "Tous", "Alle", "Tutti"], "⌨️🖱️ Teclado e mouse": ["⌨️🖱️ Keyboard & mouse", "⌨️🖱️ Teclado y ratón", "⌨️🖱️ Clavier et souris", "⌨️🖱️ Tastatur & Maus", "⌨️🖱️ Tastiera e mouse"], "👤 Modo:": ["👤 Mode:", "👤 Modo:", "👤 Mode :", "👤 Modus:", "👤 Modalità:"], "Um jogador": ["Single player", "Un jugador", "Solo", "Einzelspieler", "Giocatore singolo"], "Multijogador online": ["Online multiplayer", "Multijugador online", "Multijoueur en ligne", "Online-Mehrspieler", "Multigiocatore online"], "Cooperativo online": ["Online co-op", "Cooperativo online", "Coop en ligne", "Online-Koop", "Cooperativa online"], "Multijogador local": ["Local multiplayer", "Multijugador local", "Multijoueur local", "Lokaler Mehrspieler", "Multigiocatore locale"], "🌐 Idioma:": ["🌐 Language:", "🌐 Idioma:", "🌐 Langue :", "🌐 Sprache:", "🌐 Lingua:"], "Qualquer": ["Any", "Cualquiera", "Toutes", "Beliebig", "Qualsiasi"], "Legendas": ["Subtitles", "Subtítulos", "Sous-titres", "Untertitel", "Sottotitoli"], "Dublado": ["Dubbed", "Doblado", "Doublé", "Synchronisiert", "Doppiato"], "💖 Lista de desejos": ["💖 Wishlist", "💖 Lista de deseos", "💖 Liste de souhaits", "💖 Wunschliste", "💖 Lista desideri"], "🎁 Grátis": ["🎁 Free", "🎁 Gratis", "🎁 Gratuit", "🎁 Kostenlos", "🎁 Gratis"], "🏷️ Menor preço": ["🏷️ Lowest price", "🏷️ Menor precio", "🏷️ Prix le plus bas", "🏷️ Niedrigster Preis", "🏷️ Prezzo più basso"], "Pronto para pesquisar": ["Ready to search", "Listo para buscar", "Prêt à rechercher", "Bereit zum Suchen", "Pronto per la ricerca"], "⌨️ Teclado": ["⌨️ Keyboard", "⌨️ Teclado", "⌨️ Clavier", "⌨️ Tastatur", "⌨️ Tastiera"], "🧭 Giroscópio": ["🧭 Gyroscope", "🧭 Giroscopio", "🧭 Gyroscope", "🧭 Gyroskop", "🧭 Giroscopio"], "🎮 Remapeamento de Botões (DualSense)": ["🎮 Button Remapping (DualSense)", "🎮 Remapeo de Botones (DualSense)", "🎮 Mappage des Boutons (DualSense)", "🎮 Tastenbelegung (DualSense)", "🎮 Rimappatura Tasti (DualSense)"], "🎮 Remapeamento de Botões (DualShock 4)": ["🎮 Button Remapping (DualShock 4)", "🎮 Remapeo de Botones (DualShock 4)", "🎮 Mappage des Boutons (DualShock 4)", "🎮 Tastenbelegung (DualShock 4)", "🎮 Rimappatura Tasti (DualShock 4)"], "Ajuste os botões do controle para o jogo na nuvem. Suas alterações são sincronizadas e salvas automaticamente.": ["Customize controller buttons for cloud gaming. Your changes sync and save automatically.", "Ajusta los botones del mando para el juego en la nube. Tus cambios se sincronizan y guardan automáticamente.", "Personnalisez les boutons de la manette pour le cloud gaming. Vos changements sont enregistrés automatiquement.", "Passe Controller-Tasten für Cloud Gaming an. Änderungen werden automatisch synchronisiert und gespeichert.", "Personalizza i tasti del controller per il cloud gaming. Le modifiche vengono salvate automaticamente."], "Salvar no Console": ["Save to Device", "Guardar en Dispositivo", "Enregistrer", "Speichern", "Salva sul Dispositivo"], "Restaurar Controle Padrão": ["Reset Default Controller", "Restaurar Mando Predeterminado", "Réinitialiser la Manette", "Controller zurücksetzen", "Ripristina Controller"], "🎛️ Ajustes do Controle": ["🎛️ Controller Settings", "🎛️ Ajustes del Mando", "🎛️ Réglages Manette", "🎛️ Controller-Einstellungen", "🎛️ Impostazioni Controller"], "Zonas mortas, gatilhos, barra de luz e alto-falante do controle.": ["Deadzones, triggers, light bar, and controller speaker.", "Zonas muertas, gatillos, barra de luz y altavoz del mando.", "Zones mortes, gâchettes, barre lumineuse et haut-parleur.", "Totzonen, Trigger, Lichtleiste und Controller-Lautsprecher.", "Zone morte, grilletti, barra luminosa e altoparlante."], "Zona Morta": ["Deadzone", "Zona Muerta", "Zone Morte", "Totzone", "Zona Morta"], "Esquerda (L)": ["Left (L)", "Izquierda (L)", "Gauche (L)", "Links (L)", "Sinistra (L)"], "Direita (R)": ["Right (R)", "Derecha (R)", "Droite (R)", "Rechts (R)", "Destra (R)"], "Alto-falante DualSense": ["DualSense Speaker", "Altavoz DualSense", "Haut-parleur DualSense", "DualSense-Lautsprecher", "Altoparlante DualSense"], "Alto-falante DualShock 4": ["DualShock 4 Speaker", "Altavoz DualShock 4", "Haut-parleur DualShock 4", "DualShock 4-Lautsprecher", "Altoparlante DualShock 4"], "Vibração dos Gatilhos": ["Trigger Vibration", "Vibración de Gatillos", "Vibration des Gâchettes", "Trigger-Vibration", "Vibrazione Grilletti"], "Gatilho Inteligente": ["Adaptive Triggers", "Gatillos Adaptativos", "Gâchettes Adaptatives", "Adaptive Trigger", "Grilletti Adattivi"], "Padrão": ["Default", "Predeterminado", "Par défaut", "Standard", "Predefinito"], "Tiro (Shooter)": ["Shooter", "Disparos (Shooter)", "Tir (Shooter)", "Shooter", "Sparatutto (Shooter)"], "Corrida (Racing)": ["Racing", "Carreras (Racing)", "Course (Racing)", "Rennen (Racing)", "Corse (Racing)"], "Barra de Luz DualSense": ["DualSense Light Bar", "Barra de Luz DualSense", "Barre Lumineuse DualSense", "DualSense-Lichtleiste", "Barra Luminosa DualSense"], "Barra de Luz DualShock 4": ["DualShock 4 Light Bar", "Barra de Luz DualShock 4", "Barre Lumineuse DualShock 4", "DualShock 4-Lichtleiste", "Barra Luminosa DualShock 4"], "Cor do Jogo": ["Game Color", "Color del Juego", "Couleur du Jeu", "Spielfarbe", "Colore del Gioco"], "Cor Personalizada": ["Custom Color", "Color Personalizado", "Couleur Personnalisée", "Benutzerdefinierte Farbe", "Colore Personalizzato"], "Desativada": ["Disabled", "Desactivada", "Désactivée", "Deaktiviert", "Disattivata"], "Guitarra USB: palhetada (o traste só toca ao palhetar)": ["USB Guitar: strumming (frets only play on strum)", "Guitarra USB: rasgueo (el traste solo suena al rasguear)", "Guitare USB : médiator (les frettes jouent au grattage)", "USB-Gitarre: Anschlag (Bünde klingen nur beim Anschlagen)", "Chitarra USB: pennata (i tasti suonano solo alla pennata)"], "Controles USB (Driver OneFamily integrado)": ["USB Controllers (Built-in OneFamily driver)", "Mandos USB (Controlador OneFamily integrado)", "Manettes USB (Pilote OneFamily intégré)", "USB-Controller (Integrierter OneFamily-Treiber)", "Controller USB (Driver OneFamily integrato)"], "⌨️ Remapeamento de Teclado (WASD / Teclas)": ["⌨️ Keyboard Remapping (WASD / Keys)", "⌨️ Remapeo de Teclado (WASD / Teclas)", "⌨️ Mappage Clavier (WASD / Touches)", "⌨️ Tastaturbelegung (WASD / Tasten)", "⌨️ Rimappatura Tastiera (WASD / Tasti)"], "Mapeie teclas e botões do mouse para os comandos do Xbox na nuvem. Cada ação possui tecla Primária e Secundária.": ["Map keyboard keys and mouse buttons to Xbox cloud controls. Each action has Primary and Secondary bindings.", "Mapea teclas y botones del ratón a los controles de Xbox en la nube. Cada acción tiene tecla Primaria y Secundaria.", "Associez clavier et souris aux commandes Xbox Cloud. Chaque action dispose d'une touche Principale et Secondaire.", "Belege Tastatur- und Maustasten für Xbox Cloud. Jede Aktion hat eine primäre und sekundäre Taste.", "Mappa tasti di tastiera e mouse ai comandi Xbox Cloud. Ogni azione ha tasto Primario e Secondario."], "Restaurar Teclado Padrão": ["Reset Default Keyboard", "Restaurar Teclado Predeterminado", "Réinitialiser le Clavier", "Tastatur zurücksetzen", "Ripristina Tastiera"], "👆 Atalhos do Touchpad (DualSense)": ["👆 Touchpad Shortcuts (DualSense)", "👆 Atajos del Touchpad (DualSense)", "👆 Raccourcis Touchpad (DualSense)", "👆 Touchpad-Kürzel (DualSense)", "👆 Scorciatoie Touchpad (DualSense)"], "👆 Atalhos do Touchpad (DualShock 4)": ["👆 Touchpad Shortcuts (DualShock 4)", "👆 Atajos del Touchpad (DualShock 4)", "👆 Raccourcis Touchpad (DualShock 4)", "👆 Touchpad-Kürzel (DualShock 4)", "👆 Scorciatoie Touchpad (DualShock 4)"], "Configure o que cada gesto (deslizar) ou clique físico (lado esquerdo/direito) no touchpad faz durante o streaming.": ["Configure what each swipe gesture or left/right touchpad click does during streaming.", "Configura qué hace cada gesto (deslizar) o clic físico (izquierdo/derecho) del touchpad durante el streaming.", "Configurez l'action de chaque geste (glisser) ou clic gauche/droit du pavé tactile en streaming.", "Lege fest, was jede Wischgeste oder ein Links-/Rechtsklick auf dem Touchpad beim Streaming auslöst.", "Configura cosa fa ogni gesto (scorrimento) o clic sinistro/destro del touchpad durante lo streaming."], "permanece sempre fixo para abrir o Menu do Jogo.": ["always remains fixed to open the In-Game Menu.", "siempre permanece fijo para abrir el Menú del Juego.", "reste toujours fixe pour ouvrir le Menu du Jeu.", "bleibt immer fest zum Öffnen des Spielmenüs.", "rimane sempre fisso per aprire il Menu di Gioco."], "Restaurar Touchpad Padrão": ["Reset Default Touchpad", "Restaurar Touchpad Predeterminado", "Réinitialiser le Touchpad", "Touchpad zurücksetzen", "Ripristina Touchpad"], "🧭 Giroscópio (Resposta do jogo)": ["🧭 Gyroscope (In-Game Response)", "🧭 Giroscopio (Respuesta del juego)", "🧭 Gyroscope (Réponse en jeu)", "🧭 Gyroskop (Spielreaktion)", "🧭 Giroscopio (Risposta di gioco)"], "Ajuste como a mira por giroscópio compensa a resposta do analógico no jogo. Vale para os jogos sem ajuste próprio.": ["Adjust how gyro aiming compensates for in-game stick response. Applies to games without a custom profile.", "Ajusta cómo el giroscopio compensa la respuesta del stick en el juego. Aplica a juegos sin perfil propio.", "Ajustez la compensation du stick par le gyroscope. S'applique aux jeux sans profil dédié.", "Passe an, wie Gyro-Zielen die Stick-Reaktion im Spiel ausgleicht. Gilt für Spiele ohne eigenes Profil.", "Regola come la mira con giroscopio compensa la risposta della levetta. Vale per giochi senza profilo proprio."], "Início da resposta": ["Response start", "Inicio de respuesta", "Début de réponse", "Ansprechbeginn", "Inizio risposta"], "Curva": ["Curve", "Curva", "Courbe", "Kurve", "Curva"], "Inverter horizontal": ["Invert horizontal", "Invertir horizontal", "Inverser horizontal", "Horizontal invertieren", "Inverti orizzontale"], "Inverter vertical": ["Invert vertical", "Invertir vertical", "Inverser vertical", "Vertikal invertieren", "Inverti verticale"], "Restaurar Giroscópio Padrão": ["Reset Default Gyro", "Restaurar Giroscopio Predeterminado", "Réinitialiser le Gyroscope", "Gyroskop zurücksetzen", "Ripristina Giroscopio"], "⛶ Tela Cheia": ["⛶ Fullscreen", "⛶ Pantalla Completa", "⛶ Plein Écran", "⛶ Vollbild", "⛶ Schermo Intero"], "✓ Concluir Edição": ["✓ Finish Editing", "✓ Finalizar Edición", "✓ Terminer l'Édition", "✓ Bearbeitung beenden", "✓ Fine Modifica"], "Módulo:": ["Module:", "Módulo:", "Module :", "Modul:", "Modulo:"], "Alavanca Esquerda (LS)": ["Left Stick (LS)", "Stick Izquierdo (LS)", "Stick Gauche (LS)", "Linker Stick (LS)", "Levetta Sinistra (LS)"], "Direcional (D-Pad)": ["D-Pad", "Cruceta (D-Pad)", "Croix (D-Pad)", "Steuerkreuz (D-Pad)", "Croce Direzionale (D-Pad)"], "Botões ABXY": ["ABXY Buttons", "Botones ABXY", "Boutons ABXY", "ABXY-Tasten", "Tasti ABXY"], "Alavanca Direita (RS)": ["Right Stick (RS)", "Stick Derecho (RS)", "Stick Droit (RS)", "Rechter Stick (RS)", "Levetta Destra (RS)"], "Gatilho LT (L2)": ["LT Trigger (L2)", "Gatillo LT (L2)", "Gâchette LT (L2)", "LT-Trigger (L2)", "Grilletto LT (L2)"], "Botão LB (L1)": ["LB Button (L1)", "Botón LB (L1)", "Bouton LB (L1)", "LB-Taste (L1)", "Tasto LB (L1)"], "Clique LS (L3)": ["LS Click (L3)", "Clic LS (L3)", "Clic LS (L3)", "LS-Klick (L3)", "Clic LS (L3)"], "Clique RS (R3)": ["RS Click (R3)", "Clic RS (R3)", "Clic RS (R3)", "RS-Klick (R3)", "Clic RS (R3)"], "Botão RB (R1)": ["RB Button (R1)", "Botón RB (R1)", "Bouton RB (R1)", "RB-Taste (R1)", "Tasto RB (R1)"], "Gatilho RT (R2)": ["RT Trigger (R2)", "Gatillo RT (R2)", "Gâchette RT (R2)", "RT-Trigger (R2)", "Grilletto RT (R2)"], "Sistema (View/Xbox/Menu)": ["System (View/Xbox/Menu)", "Sistema (View/Xbox/Menu)", "Système (View/Xbox/Menu)", "System (View/Xbox/Menu)", "Sistema (View/Xbox/Menu)"], "Barra de Jogadores (P1..P4)": ["Player Bar (P1..P4)", "Barra de Jugadores (P1..P4)", "Barre Joueurs (P1..P4)", "Spielerleiste (P1..P4)", "Barra Giocatori (P1..P4)"], "Testar": ["Test", "Probar", "Tester", "Testen", "Testa"], "📥 Exportar JSON": ["📥 Export JSON", "📥 Exportar JSON", "📥 Exporter JSON", "📥 JSON exportieren", "📥 Esporta JSON"], "📤 Importar JSON": ["📤 Import JSON", "📤 Importar JSON", "📤 Importer JSON", "📤 JSON importieren", "📤 Importa JSON"], "↺ Restaurar Padrão": ["↺ Reset Default", "↺ Restaurar Predeterminado", "↺ Réinitialiser", "↺ Standard zurücksetzen", "↺ Ripristina Predefinito"], "✓ Salvar e Fechar": ["✓ Save & Close", "✓ Guardar y Cerrar", "✓ Enregistrer et Fermer", "✓ Speichern & Schließen", "✓ Salva e Chiudi"], "✕ Sair": ["✕ Exit", "✕ Salir", "✕ Quitter", "✕ Beenden", "✕ Esci"], "Controle ativo para Jogador 1 (Principal)": ["Active controller for Player 1 (Primary)", "Mando activo para Jugador 1 (Principal)", "Manette active pour Joueur 1 (Principal)", "Aktiver Controller für Spieler 1 (Haupt)", "Controller attivo per Giocatore 1 (Principale)"], "🐛 Enviar Relatório de Erro (GitHub)": ["🐛 Send Bug Report (GitHub)", "🐛 Enviar Reporte de Error (GitHub)", "🐛 Envoyer un Rapport de Bug (GitHub)", "🐛 Fehlerbericht senden (GitHub)", "🐛 Invia Segnalazione Bug (GitHub)"], "Gere um relatório completo da sessão atual com logs sanitizados (sem dados privados, e-mails ou tokens) formatado automaticamente para o repositório oficial no GitHub.": ["Generate a complete session report with sanitized logs (no private data, emails, or tokens), automatically formatted for the official GitHub repository.", "Genera un informe completo de la sesión con registros sanitizados (sin datos privados, correos ni tokens) formateado para GitHub.", "Générez un rapport complet avec journaux nettoyés (sans données privées, e-mails ni jetons) formaté pour GitHub.", "Erstelle einen vollständigen Sitzungsbericht mit bereinigten Logs (ohne private Daten, E-Mails oder Tokens) für GitHub.", "Genera un report completo con log sanitizzati (senza dati privati, email o token) formattato per GitHub."], "Título do Problema (Opcional):": ["Issue Title (Optional):", "Título del Problema (Opcional):", "Titre du Problème (Optionnel) :", "Problemtitel (Optional):", "Titolo del Problema (Opzionale):"], "Ex: Queda de transmissão ou erro de áudio": ["e.g. Stream disconnect or audio glitch", "Ej.: Caída de transmisión o error de audio", "Ex. : Coupure de stream ou bug audio", "z. B. Stream-Abbruch oder Tonfehler", "Es.: Disconnessione stream o errore audio"], "O que aconteceu? (Opcional):": ["What happened? (Optional):", "¿Qué ocurrió? (Opcional):", "Que s'est-il passé ? (Optionnel) :", "Was ist passiert? (Optional):", "Cosa è successo? (Opzionale):"], "Descreva brevemente o que você estava fazendo quando o erro ocorreu...": ["Briefly describe what you were doing when the error occurred...", "Describe brevemente qué estabas haciendo cuando ocurrió el error...", "Décrivez brièvement ce que vous faisiez lorsque l'erreur s'est produite...", "Beschreibe kurz, was du getan hast, als der Fehler auftrat...", "Descrivi brevemente cosa stavi facendo quando si è verificato l'errore..."], "🚀 Abrir Relatório no GitHub": ["🚀 Open Report on GitHub", "🚀 Abrir Reporte en GitHub", "🚀 Ouvrir le Rapport sur GitHub", "🚀 Bericht auf GitHub öffnen", "🚀 Apri Segnalazione su GitHub"], "📋 Copiar Relatório": ["📋 Copy Report", "📋 Copiar Reporte", "📋 Copier le Rapport", "📋 Bericht kopieren", "📋 Copia Report"], "🔍 Pré-visualizar": ["🔍 Preview", "🔍 Previsualizar", "🔍 Aperçu", "🔍 Vorschau", "🔍 Anteprima"], "📋 Download de Logs Cru": ["📋 Raw Logs Download", "📋 Descarga de Logs", "📋 Téléchargement des Journaux", "📋 Roh-Logs herunterladen", "📋 Download Log Grezzi"], "Baixe o arquivo": ["Download the file", "Descarga el archivo", "Téléchargez le fichier", "Lade die Datei", "Scarica il file"], "sanitizado (sem tokens ou dados privados) para inspeção local ou envio manual.": ["sanitized (no tokens or private data) for local inspection or manual sharing.", "sanitizado (sin tokens ni datos privados) para inspección local o envío manual.", "nettoyé (sans jetons ni données privées) pour inspection locale ou envoi manuel.", "bereinigt (ohne Tokens oder private Daten) zur lokalen Prüfung oder manuellen Weitergabe.", "sanitizzato (senza token o dati privati) per ispezione locale o invio manuale."], "⬇️ Baixar xcloud.log (Atual)": ["⬇️ Download xcloud.log (Current)", "⬇️ Descargar xcloud.log (Actual)", "⬇️ Télécharger xcloud.log (Actuel)", "⬇️ xcloud.log herunterladen (Aktuell)", "⬇️ Scarica xcloud.log (Attuale)"], "⬇️ Baixar xcloud.prev.log (Anterior)": ["⬇️ Download xcloud.prev.log (Previous)", "⬇️ Descargar xcloud.prev.log (Anterior)", "⬇️ Télécharger xcloud.prev.log (Précédent)", "⬇️ xcloud.prev.log herunterladen (Vorherig)", "⬇️ Scarica xcloud.prev.log (Precedente)"], "Visualizar Últimas Linhas": ["View Latest Lines", "Ver Últimas Líneas", "Voir les Dernières Lignes", "Letzte Zeilen anzeigen", "Visualizza Ultime Righe"], "Clique em \"Visualizar Últimas Linhas\" ou \"Pré-visualizar\" para inspecionar os dados...": ["Click \"View Latest Lines\" or \"Preview\" to inspect the data...", "Haz clic en \"Ver Últimas Líneas\" o \"Previsualizar\" para inspeccionar los datos...", "Cliquez sur « Voir les Dernières Lignes » ou « Aperçu » pour inspecter les données...", "Klicke auf \"Letzte Zeilen anzeigen\" oder \"Vorschau\", um die Daten zu prüfen...", "Clicca su \"Visualizza Ultime Righe\" o \"Anteprima\" per ispezionare i dati..."], "Alterações salvas com sucesso!": ["Changes saved successfully!", "¡Cambios guardados con éxito!", "Modifications enregistrées !", "Änderungen erfolgreich gespeichert!", "Modifiche salvate con successo!"], "Configurações salvas no console!": ["Settings saved!", "¡Ajustes guardados!", "Paramètres enregistrés !", "Einstellungen gespeichert!", "Impostazioni salvate!"], "Erro ao salvar configurações": ["Error saving settings", "Error al guardar los ajustes", "Erreur lors de l'enregistrement", "Fehler beim Speichern", "Errore nel salvataggio"], "Guia Xbox acionado": ["Xbox Guide opened", "Guía Xbox abierta", "Guide Xbox ouvert", "Xbox-Guide geöffnet", "Guida Xbox aperta"], "Sessão encerrada": ["Session ended", "Sesión finalizada", "Session terminée", "Sitzung beendet", "Sessione terminata"], "Carregando log...": ["Loading log...", "Cargando registro...", "Chargement du journal...", "Log wird geladen...", "Caricamento log..."], "Log vazio.": ["Empty log.", "Registro vacío.", "Journal vide.", "Log ist leer.", "Log vuoto."], "Gerando link...": ["Generating link...", "Generando enlace...", "Génération du lien...", "Link wird erstellt...", "Generazione link..."], "Formulário do GitHub aberto em nova aba!": ["GitHub form opened in a new tab!", "¡Formulario de GitHub abierto en nueva pestaña!", "Formulaire GitHub ouvert dans un nouvel onglet !", "GitHub-Formular in neuem Tab geöffnet!", "Modulo GitHub aperto in una nuova scheda!"], "Erro ao obter link do relatório.": ["Error getting report link.", "Error al obtener enlace del reporte.", "Erreur lors de la création du lien.", "Fehler beim Abrufen des Berichtslinks.", "Errore nel generare il link del report."], "Relatório copiado para a área de transferência!": ["Report copied to clipboard!", "¡Reporte copiado al portapapeles!", "Rapport copié dans le presse-papiers !", "Bericht in die Zwischenablage kopiert!", "Report copiato negli appunti!"], "Relatório preparado!": ["Report ready!", "¡Reporte preparado!", "Rapport prêt !", "Bericht bereit!", "Report pronto!"], "Relatório preparado no campo abaixo para cópia!": ["Report prepared in the box below to copy!", "¡Reporte listo en el campo de abajo para copiar!", "Rapport prêt dans le champ ci-dessous !", "Bericht im Feld unten zum Kopieren bereit!", "Report pronto nel campo sotto per la copia!"], "Erro ao gerar relatório.": ["Error generating report.", "Error al generar reporte.", "Erreur de génération du rapport.", "Fehler beim Erstellen des Berichts.", "Errore nella generazione del report."], "Carregando resumo do relatório sanitizado...": ["Loading sanitized report preview...", "Cargando vista previa del reporte...", "Chargement de l'aperçu du rapport...", "Bereinigte Berichtsvorschau wird geladen...", "Caricamento anteprima report..."], "Nenhum dado retornado.": ["No data returned.", "No se devolvieron datos.", "Aucune donnée renvoyée.", "Keine Daten zurückgegeben.", "Nessun dato restituito."], "Disponível apenas no modo Dual-Screen": ["Only available in Dual-Screen mode", "Solo disponible en modo Dual-Screen", "Disponible uniquement en mode Double Écran", "Nur im Dual-Screen-Modus verfügbar", "Disponibile solo in modalità Dual-Screen"], "Botão Xbox enviado": ["Xbox button sent", "Botón Xbox enviado", "Bouton Xbox envoyé", "Xbox-Taste gesendet", "Tasto Xbox inviato"], "Comando enviado": ["Command sent", "Comando enviado", "Commande envoyée", "Befehl gesendet", "Comando inviato"], "Passe o cursor sobre uma carta": ["Hover over a card", "Pasa el cursor sobre una carta", "Survolez une carte", "Fahre über eine Karte", "Passa il cursore su una carta"], "Mão vazia": ["Empty hand", "Mano vacía", "Main vide", "Leere Hand", "Mano vuota"], "Deslizar ↑ (Cima)": ["Swipe ↑ (Up)", "Deslizar ↑ (Arriba)", "Glisser ↑ (Haut)", "Wischen ↑ (Hoch)", "Scorri ↑ (Su)"], "Deslizar ↓ (Baixo)": ["Swipe ↓ (Down)", "Deslizar ↓ (Abajo)", "Glisser ↓ (Bas)", "Wischen ↓ (Runter)", "Scorri ↓ (Giù)"], "Deslizar ← (Esquerda)": ["Swipe ← (Left)", "Deslizar ← (Izquierda)", "Glisser ← (Gauche)", "Wischen ← (Links)", "Scorri ← (Sinistra)"], "Deslizar → (Direita)": ["Swipe → (Right)", "Deslizar → (Derecha)", "Glisser → (Droite)", "Wischen → (Rechts)", "Scorri → (Destra)"], "Clique Esquerdo": ["Left Click", "Clic Izquierdo", "Clic Gauche", "Linksklick", "Clic Sinistro"], "Clique Direito": ["Right Click", "Clic Derecho", "Clic Droit", "Rechtsklick", "Clic Destro"], "Desativado": ["Disabled", "Desactivado", "Désactivé", "Deaktiviert", "Disattivato"], "Menu do Jogo": ["In-Game Menu", "Menú del Juego", "Menu du Jeu", "Spielmenü", "Menu di Gioco"], "Botão Xbox (Guia)": ["Xbox Button (Guide)", "Botón Xbox (Guía)", "Bouton Xbox (Guide)", "Xbox-Taste (Guide)", "Tasto Xbox (Guida)"], "Alternar Telemetria": ["Toggle Telemetry", "Alternar Telemetría", "Afficher Télémétrie", "Telemetrie umschalten", "Mostra/Nascondi Telemetria"], "Silenciar Microfone": ["Mute Microphone", "Silenciar Micrófono", "Couper le Micro", "Mikrofon stummschalten", "Disattiva Microfono"], "Alternar Giroscópio": ["Toggle Gyroscope", "Alternar Giroscopio", "Activer/Désactiver Gyro", "Gyroskop umschalten", "Attiva/Disattiva Giroscopio"], "Alternar Perfil de Gatilho": ["Cycle Trigger Profile", "Cambiar Perfil de Gatillo", "Changer Profil Gâchette", "Trigger-Profil wechseln", "Cambia Profilo Grilletto"], "D-pad Cima": ["D-pad Up", "D-pad Arriba", "Croix Haut", "Steuerkreuz Hoch", "D-pad Su"], "D-pad Baixo": ["D-pad Down", "D-pad Abajo", "Croix Bas", "Steuerkreuz Runter", "D-pad Giù"], "D-pad Esquerda": ["D-pad Left", "D-pad Izquierda", "Croix Gauche", "Steuerkreuz Links", "D-pad Sinistra"], "D-pad Direita": ["D-pad Right", "D-pad Derecha", "Croix Droite", "Steuerkreuz Rechts", "D-pad Destra"], "(Nenhuma)": ["(None)", "(Ninguna)", "(Aucune)", "(Keine)", "(Nessuna)"], "Espaço (Space)": ["Space", "Espacio (Space)", "Espace (Space)", "Leertaste (Space)", "Spazio (Space)"], "Seta Cima": ["Arrow Up", "Flecha Arriba", "Flèche Haut", "Pfeil Hoch", "Freccia Su"], "Seta Baixo": ["Arrow Down", "Flecha Abajo", "Flèche Bas", "Pfeil Runter", "Freccia Giù"], "Seta Esquerda": ["Arrow Left", "Flecha Izquierda", "Flèche Gauche", "Pfeil Links", "Freccia Sinistra"], "Seta Direita": ["Arrow Right", "Flecha Derecha", "Flèche Droite", "Pfeil Rechts", "Freccia Destra"], "Mouse L (Esq)": ["Left Mouse", "Ratón Izq.", "Souris Gauche", "Linke Maustaste", "Mouse Sinistro"], "Mouse R (Dir)": ["Right Mouse", "Ratón Der.", "Souris Droite", "Rechte Maustaste", "Mouse Destro"], "Mouse M (Meio)": ["Middle Mouse", "Ratón Medio", "Souris Milieu", "Mittlere Maustaste", "Mouse Centrale"], "Analógico Esq. Cima": ["Left Stick Up", "Stick Izq. Arriba", "Stick G. Haut", "Linker Stick Hoch", "Levetta Sin. Su"], "Analógico Esq. Baixo": ["Left Stick Down", "Stick Izq. Abajo", "Stick G. Bas", "Linker Stick Runter", "Levetta Sin. Giù"], "Analógico Esq. Esquerda": ["Left Stick Left", "Stick Izq. Izquierda", "Stick G. Gauche", "Linker Stick Links", "Levetta Sin. Sinistra"], "Analógico Esq. Direita": ["Left Stick Right", "Stick Izq. Derecha", "Stick G. Droite", "Linker Stick Rechts", "Levetta Sin. Destra"]};
const SG_ORIG_NODES = new WeakMap();
Object.assign(SG_I18N_DICT, {
  "📚 Jogos próprios": ["📚 Own Games", "📚 Juegos propios", "📚 Jeux possédés", "📚 Eigene Spiele", "📚 Giochi posseduti"],
  "Jogos próprios": ["Own Games", "Juegos propios", "Jeux possédés", "Eigene Spiele", "Giochi posseduti"],
  "Reconectar GFN": ["Reconnect GFN", "Reconectar GFN", "Reconnecter GFN", "GFN neu verbinden", "Ricollega GFN"],
  "Região GFN": ["GFN Zone", "Zona GFN", "Zone GFN", "GFN-Zone", "Zona GFN"],
  "Loja GFN": ["GFN Store", "Tienda GFN", "Boutique GFN", "GFN-Store", "Store GFN"],
  "Todas as lojas": ["All stores", "Todas las tiendas", "Toutes les boutiques", "Alle Stores", "Tutti gli store"],
  "Automático": ["Auto", "Automático", "Auto", "Auto", "Auto"],
  "Conectado": ["Connected", "Conectado", "Connecté", "Verbunden", "Connesso"],
  "Compatível com o Loft": ["Compatible with Loft", "Compatible con Loft", "Compatible avec le Loft", "Mit Loft kompatibel", "Compatibile con Loft"],
  "A (Sul / Cruz)": ["A (South / Cross)", "A (Sur / Cruz)", "A (Sud / Croix)", "A (Süd / Kreuz)", "A (Sud / Croce)"],
  "B (Leste / Círculo)": ["B (East / Circle)", "B (Este / Círculo)", "B (Est / Rond)", "B (Ost / Kreis)", "B (Est / Cerchio)"],
  "X (Oeste / Quadrado)": ["X (West / Square)", "X (Oeste / Cuadrado)", "X (Ouest / Carré)", "X (West / Quadrat)", "X (Ovest / Quadrato)"],
  "Y (Norte / Triângulo)": ["Y (North / Triangle)", "Y (Norte / Triángulo)", "Y (Nord / Triangle)", "Y (Nord / Dreieck)", "Y (Nord / Triangolo)"],
  "Cruz (South)": ["Cross (South)", "Cruz (Sur)", "Croix (Sud)", "Kreuz (Süd)", "Croce (Sud)"],
  "Círculo (East)": ["Circle (East)", "Círculo (Este)", "Rond (Est)", "Kreis (Ost)", "Cerchio (Est)"],
  "Quadrado (West)": ["Square (West)", "Cuadrado (Oeste)", "Carré (Ouest)", "Quadrat (West)", "Quadrato (Ovest)"],
  "Triângulo (North)": ["Triangle (North)", "Triángulo (Norte)", "Triangle (Nord)", "Dreieck (Nord)", "Triangolo (Nord)"],
  "Vídeo & Performance": ["Video & Performance", "Video y Rendimiento", "Vidéo & Performance", "Video & Leistung", "Video e Prestazioni"],
  "Sistema & Idioma": ["System & Language", "Sistema e Idioma", "Système & Langue", "System & Sprache", "Sistema e Lingua"],
  "Idioma": ["Language", "Idioma", "Langue", "Sprache", "Lingua"],
  "🎮 Gamepad": ["🎮 Gamepad", "🎮 Mando", "🎮 Manette", "🎮 Gamepad", "🎮 Gamepad"],
  "🎮 Remapeamento de Botões (Gamepad)": ["🎮 Button Remapping (Gamepad)", "🎮 Remapeo de Botones (Mando)", "🎮 Mappage des Boutons (Manette)", "🎮 Tastenbelegung (Gamepad)", "🎮 Rimappatura Tasti (Gamepad)"],
  "Alto-falante do Gamepad": ["Gamepad Speaker", "Altavoz del Mando", "Haut-parleur Manette", "Gamepad-Lautsprecher", "Altoparlante Gamepad"],
  "Barra de Luz do Gamepad": ["Gamepad Light Bar", "Barra de Luz del Mando", "Barre Lumineuse Manette", "Gamepad-Lichtleiste", "Barra Luminosa Gamepad"],
  "👆 Atalhos do Touchpad (Gamepad)": ["👆 Touchpad Shortcuts (Gamepad)", "👆 Atajos del Touchpad (Mando)", "👆 Raccourcis Touchpad (Manette)", "👆 Touchpad-Kürzel (Gamepad)", "👆 Scorciatoie Touchpad (Gamepad)"],
  "Auto (Gamepad)": ["Auto (Gamepad)", "Auto (Mando)", "Auto (Manette)", "Auto (Gamepad)", "Auto (Gamepad)"],
  "Gamepad": ["Gamepad", "Mando", "Manette", "Gamepad", "Gamepad"],
  "Teclado": ["Keyboard", "Teclado", "Clavier", "Tastatur", "Tastiera"],
  "Touchpad": ["Touchpad", "Touchpad", "Pavé tactile", "Touchpad", "Touchpad"],
  "Giroscópio": ["Gyroscope", "Giroscopio", "Gyroscope", "Gyroskop", "Giroscopio"],
  "Ajustes do controle": ["Tuning", "Ajustes", "Réglages", "Feintuning", "Regolazioni"],
  "Botões": ["Buttons", "Botones", "Boutons", "Tasten", "Tasti"],
  "Jogos": ["Games", "Juegos", "Jeux", "Spiele", "Giochi"],
  "Buscar": ["Search", "Buscar", "Chercher", "Suchen", "Cerca"],
  "Ajustes": ["Display", "Ajustes", "Affichage", "Anzeige", "Video"],
  "⚙️ Ajustes": ["⚙️ Display", "⚙️ Ajustes", "⚙️ Affichage", "⚙️ Anzeige", "⚙️ Video"],
  "Stats": ["Stats", "Stats", "Stats", "Stats", "Stats"],
  "Mapear": ["Mapping", "Mapear", "Mappage", "Belegung", "Mappatura"],
  "🎮 Mapear": ["🎮 Mapping", "🎮 Mapear", "🎮 Mappage", "🎮 Belegung", "🎮 Mappatura"],
  "Ajuste a imagem, a transmissão e o comportamento do aplicativo. Os ajustes do controle ficam em Mapear.": ["Adjust image, streaming, and app behavior. Controller settings are in Mapping.", "Ajusta la imagen, la transmisión y el comportamiento de la aplicación. Los ajustes del mando están en Mapear.", "Ajustez l’image, le streaming et le comportement de l’application. Les réglages de la manette sont dans Mappage.", "Passe Bild, Streaming und App-Verhalten an. Controller-Einstellungen findest du unter Belegung.", "Regola immagine, streaming e comportamento dell’app. Le impostazioni del controller sono in Mappatura."],
  "Controle": ["Gamepad", "Mando", "Manette", "Gamepad", "Gamepad"],
  "🎮 Controle": ["🎮 Gamepad", "🎮 Mando", "🎮 Manette", "🎮 Gamepad", "🎮 Gamepad"],
  "Celular": ["Phone", "Móvil", "Mobile", "Handy", "Telefono"],
  "Serviços": ["Services", "Servicios", "Services", "Dienste", "Servizi"],
  "Ferramentas": ["Tools", "Herramientas", "Outils", "Werkzeuge", "Strumenti"],
  "Tela cheia": ["Fullscreen", "Pantalla completa", "Plein écran", "Vollbild", "Schermo intero"],
  "Não foi possível salvar o layout neste navegador.": ["Could not save the layout in this browser.", "No se pudo guardar el diseño en este navegador.", "Impossible d’enregistrer la disposition dans ce navigateur.", "Das Layout konnte in diesem Browser nicht gespeichert werden.", "Impossibile salvare il layout in questo browser."],
  "Relatório de erro": ["Bug report", "Informe de error", "Rapport de bug", "Fehlerbericht", "Segnalazione bug"],
  "Logs": ["Logs", "Registros", "Journaux", "Protokolle", "Log"],
  "Desempenho": ["Perf", "Rendimiento", "Perf.", "Leistung", "Prestazioni"],
  "Sistema": ["System", "Sistema", "Système", "System", "Sistema"],
  "Resumo": ["Summary", "Resumen", "Résumé", "Übersicht", "Riepilogo"],
  "Logs & Bug": ["Logs & Bug", "Logs y Bug", "Journaux & Bug", "Logs & Bug", "Log & Bug"],
  "Botão Xbox": ["Xbox Button", "Botón Xbox", "Bouton Xbox", "Xbox-Taste", "Tasto Xbox"],
  "Sair do Jogo": ["Leave Game", "Salir del Juego", "Quitter le Jeu", "Spiel verlassen", "Esci dal Gioco"],
  "Copiar URL": ["Copy URL", "Copiar URL", "Copier l'URL", "URL kopieren", "Copia URL"],
  "URL copiada!": ["URL copied!", "¡URL copiada!", "URL copiée !", "URL kopiert!", "URL copiato!"],
  "Controle no Celular": ["Phone Gamepad", "Mando en el Móvil", "Manette sur Mobile", "Handy-Gamepad", "Gamepad su Telefono"],
  "🕹️ Controle no Celular": ["🕹️ Phone Gamepad", "🕹️ Mando en el Móvil", "🕹️ Manette sur Mobile", "🕹️ Handy-Gamepad", "🕹️ Gamepad su Telefono"],
  "Escaneie o QR Code para abrir o controle virtual direto no navegador do celular.": ["Scan the QR Code to open the virtual gamepad directly on your phone's browser.", "Escanea el código QR para abrir el mando virtual en el navegador de tu móvil.", "Scannez le QR Code pour ouvrir la manette virtuelle sur votre téléphone.", "Scanne den QR-Code, um das virtuelle Gamepad auf dem Handy zu öffnen.", "Scansiona il QR Code per aprire il gamepad virtuale sul tuo telefono."],
  "xCloud & Conta": ["xCloud & Account", "xCloud y Cuenta", "xCloud & Compte", "xCloud & Konto", "xCloud & Account"],
  "Rede & Latência": ["Network & Latency", "Red y Latencia", "Réseau & Latence", "Netzwerk & Latenz", "Rete & Latenza"],
  "Consoles & Catálogo": ["Consoles & Catalog", "Consolas y Catálogo", "Consoles & Catalogue", "Konsolen & Katalog", "Console & Catalogo"],
  "Tempo de Nuvem": ["Cloud Time", "Tiempo en Nube", "Temps Cloud", "Cloud-Zeit", "Tempo Cloud"],
  "Verificar Login": ["Check Sign-In", "Verificar Sesión", "Vérifier Connexion", "Login prüfen", "Verifica Accesso"],
  "Testar Rede": ["Test Network", "Probar Red", "Tester le Réseau", "Netzwerk testen", "Testa Rete"],
  "Atualizar Consoles": ["Refresh Consoles", "Actualizar Consolas", "Actualiser Consoles", "Konsolen aktualisieren", "Aggiorna Console"],
  "Atualizar Catálogo": ["Refresh Catalog", "Actualizar Catálogo", "Actualiser Catalogue", "Katalog aktualisieren", "Aggiorna Catalogo"],
  "Mais Jogados": ["Top Played", "Más Jugados", "Plus Joués", "Meistgespielt", "Più Giocati"],
  "Tempo Total": ["Total Playtime", "Tiempo Total", "Temps Total", "Gesamtspielzeit", "Tempo Totale"],
  "Jogos Jogados": ["Played Games", "Juegos Jugados", "Jeux Joués", "Gespielte Spiele", "Giochi Giocati"],
  "Nenhum celular conectado": ["No phones connected", "Ningún móvil conectado", "Aucun mobile connecté", "Kein Handy verbunden", "Nessun telefono connesso"],
  "Celular(es) conectado(s)": ["Phone(s) connected", "Móvil(es) conectado(s)", "Mobile(s) connecté(s)", "Handy(s) verbunden", "Telefono/i connesso/i"],
  "Atualizando...": ["Refreshing...", "Actualizando...", "Actualisation...", "Aktualisiere...", "Aggiornamento..."],
  "Testando...": ["Testing...", "Probando...", "Test en cours...", "Teste...", "Test in corso..."],
  "Verificando...": ["Checking...", "Verificando...", "Vérification...", "Prüfe...", "Verifica..."],
  "Servidor ocupado": ["Server busy", "Servidor ocupado", "Serveur occupé", "Server beschäftigt", "Server occupato"],
  "Erro ao executar ação": ["Action failed", "Error al ejecutar", "Échec de l'action", "Aktion fehlgeschlagen", "Azione fallita"],
  "Erro ao enviar comando": ["Command failed", "Error al enviar comando", "Échec de la commande", "Befehl fehlgeschlagen", "Comando fallito"],
  "Falha ao copiar": ["Copy failed", "Error al copiar", "Échec de la copie", "Kopieren fehlgeschlagen", "Copia fallita"],
  "Decodificação": ["Decode", "Decodif.", "Décodage", "Dekod.", "Decodifica"],
  "Desenho GPU": ["GPU Draw", "Render GPU", "Rendu GPU", "GPU-Draw", "Render GPU"],
  "Até a tela": ["To screen", "A pantalla", "À l'écran", "Bis Bild", "A schermo"],
  "1º pacote": ["1st packet", "1.er paq.", "1er paq.", "1. Paket", "1° pacc."],
  "Pulados": ["Skipped", "Omitidos", "Sautés", "Überspr.", "Saltati"],
  "Pausa máx.": ["Max gap", "Pausa máx.", "Pause max", "Max Pause", "Pausa max"],
  "Rajadas": ["Bursts", "Ráfagas", "Rafales", "Bursts", "Raffiche"],
  "Atraso rede": ["Net delay", "Retraso red", "Délai rés.", "Netz-Verz.", "Rit. rete"],
  "Perd. / Rec.": ["Lost / Rec.", "Perd. / Rec.", "Perd. / Réc.", "Verl. / Wdh.", "Persi / Rec."],
  "NACKs": ["NACKs", "NACKs", "NACKs", "NACKs", "NACK"],
  "Perda pct.": ["Packet loss", "Pérd. paq.", "Perte paq.", "Paketverl.", "Perd. pacc."],
  "Quadros perd.": ["Net drops", "Cuadros perd.", "Im. perdues", "Netz-Drops", "Fot. persi"],
  "Perda rede": ["Net loss", "Pérd. red", "Perte rés.", "Netzverl.", "Perd. rete"],
  "0 consoles": ["0 consoles", "0 consolas", "0 consoles", "0 Konsolen", "0 console"],
  "Keyframes": ["Keyframes", "Keyframes", "Keyframes", "Keyframes", "Keyframe"],
  "Banda REMB": ["REMB BW", "Banda REMB", "Bande REMB", "REMB-Bandbr.", "Banda REMB"],
  "Problemas": ["Stutters", "Problemas", "Perturb.", "Probleme", "Problemi"],
  "Atrasos / Falhas": ["Late / Fails", "Atrasos / Fallos", "Retards / Échecs", "Spät / Fehler", "Ritardi / Errori"],
  "Catálogo": ["Catalog", "Catálogo", "Catalogue", "Katalog", "Catalogo"],
  "Vídeo": ["Video", "Video", "Vidéo", "Video", "Video"],
  "Busca": ["Search", "Búsqueda", "Recherche", "Suche", "Ricerca"],
  "Pronto": ["Ready", "Listo", "Prêt", "Bereit", "Pronto"],
  "Grátis": ["Free", "Gratis", "Gratuit", "Gratis", "Gratis"],
  "Loja": ["Store", "Tienda", "Boutique", "Store", "Store"],
  "Bib": ["Lib", "Bib", "Bib", "Bibl.", "Libr."],
  "Plano": ["Plan", "Plan", "Offre", "Abo", "Piano"],
  "Fila": ["Queue", "Cola", "File", "Warteschl.", "Coda"],
  "★ Fav": ["★ Fav", "★ Fav", "★ Fav", "★ Fav", "★ Pref"],
  "♥ Desejo": ["♥ Wish", "♥ Deseo", "♥ Souhait", "♥ Wunsch", "♥ Desid."],
  "Iniciando": ["Launching", "Iniciando", "Lancement", "Startet", "Avvio"],
  "● Ao vivo": ["● Live", "● En vivo", "● En direct", "● Live", "● Live"],
  "🔍 Busca": ["🔍 Search", "🔍 Buscar", "🔍 Recherche", "🔍 Suche", "🔍 Cerca"],
  "🎮 Jogo": ["🎮 Game", "🎮 Juego", "🎮 Jeu", "🎮 Spiel", "🎮 Gioco"],
  "Troféus": ["Trophy", "Trofeos", "Trophées", "Trophäen", "Trofei"],
  "🏆 Troféus": ["🏆 Trophy", "🏆 Trofeos", "🏆 Trophées", "🏆 Trophäen", "🏆 Trofei"],
  "Guia": ["Guide", "Guía", "Guide", "Guide", "Guida"],
  "Sair": ["Leave", "Salir", "Quitter", "Verlassen", "Esci"],
  "Confirmar?": ["Confirm?", "¿Confirmar?", "Confirmer ?", "Bestätigen?", "Confermi?"],
  "Controles da Sessão": ["Session Controls", "Controles de Sesión", "Contrôles de Session", "Sitzungssteuerung", "Controlli Sessione"],
  "Flutuação de FPS (60s)": ["FPS Fluctuation (60s)", "Fluctuación de FPS (60s)", "Fluctuation FPS (60s)", "FPS-Verlauf (60s)", "Fluttuazione FPS (60s)"],
  "Mín": ["Min", "Mín", "Min", "Min", "Min"],
  "Méd": ["Avg", "Prom", "Moy", "Ø", "Med"],
  "Atual": ["Now", "Actual", "Actuel", "Aktuell", "Attuale"],
  "Aguardando dados de FPS...": ["Waiting for FPS data...", "Esperando datos de FPS...", "En attente des données FPS...", "Warte auf FPS-Daten...", "In attesa dei dati FPS..."],
  "Conquistas": ["Achievements", "Logros", "Succès", "Erfolge", "Obiettivi"],
  "Todas": ["All", "Todos", "Tous", "Alle", "Tutti"],
  "Bloqueadas": ["Locked", "Bloqueados", "Verrouillés", "Gesperrt", "Bloccati"],
  "Desbloqueadas": ["Unlocked", "Desbloqueados", "Débloqués", "Freigeschaltet", "Sbloccati"],
  "Atualizar conquistas": ["Refresh achievements", "Actualizar logros", "Actualiser les succès", "Erfolge aktualisieren", "Aggiorna obiettivi"],
  "Filtro de conquistas": ["Achievements filter", "Filtro de logros", "Filtre des succès", "Erfolgsfilter", "Filtro obiettivi"],
  "Carregando conquistas...": ["Loading achievements...", "Cargando logros...", "Chargement des succès...", "Lade Erfolge...", "Caricamento obiettivi..."],
  "Conquistas indisponíveis para esta sessão.": ["Achievements unavailable for this session.", "Logros no disponibles para esta sesión.", "Succès indisponibles pour cette session.", "Erfolge für diese Sitzung nicht verfügbar.", "Obiettivi non disponibili per questa sessione."],
  "Não foi possível carregar as conquistas.": ["Could not load achievements.", "No se pudieron cargar los logros.", "Impossible de charger les succès.", "Erfolge konnten nicht geladen werden.", "Impossibile caricare gli obiettivi."],
  "Tentar novamente": ["Retry", "Reintentar", "Réessayer", "Erneut versuchen", "Riprova"],
  "Nenhuma conquista encontrada para este jogo.": ["No achievements found for this game.", "No se encontraron logros para este juego.", "Aucun succès trouvé pour ce jeu.", "Keine Erfolge für dieses Spiel gefunden.", "Nessun obiettivo trovato per questo gioco."],
  "Nenhuma conquista neste filtro.": ["No achievements in this filter.", "Ningún logro en este filtro.", "Aucun succès dans ce filtre.", "Keine Erfolge in diesem Filter.", "Nessun obiettivo in questo filtro."],
  "Conquista Secreta": ["Secret Achievement", "Logro Secreto", "Succès Secret", "Geheimer Erfolg", "Obiettivo Segreto"],
  "Conquista secreta.": ["Secret achievement.", "Logro secreto.", "Succès secret.", "Geheimer Erfolg.", "Obiettivo segreto."],
  "Conquista": ["Achievement", "Logro", "Succès", "Erfolg", "Obiettivo"],
  "← Voltar": ["← Back", "← Volver", "← Retour", "← Zurück", "← Indietro"],
  "Copiar": ["Copy", "Copiar", "Copier", "Kopieren", "Copia"],
  "Copiar busca": ["Copy search", "Copiar búsqueda", "Copier la recherche", "Suche kopieren", "Copia ricerca"],
  "Busca copiada!": ["Search copied!", "¡Búsqueda copiada!", "Recherche copiée !", "Suche kopiert!", "Ricerca copiata!"],
  "Abrir TrueAchievements": ["Open TrueAchievements", "Abrir TrueAchievements", "Ouvrir TrueAchievements", "TrueAchievements öffnen", "Apri TrueAchievements"],
  "Guia de conquista": ["Achievement Guide", "Guía de logro", "Guide de succès", "Erfolgsleitfaden", "Guida obiettivo"],
  "Guia": ["Guide", "Guía", "Guide", "Leitfaden", "Guida"],
  "Guia completo": ["Full Guide", "Guía completa", "Guide complet", "Vollständiger Leitfaden", "Guida completa"],
  "Como desbloquear": ["How to Unlock", "Cómo desbloquear", "Comment débloquer", "So schaltest du es frei", "Come sbloccare"],
  "Guias encontrados": ["Guides Found", "Guías encontradas", "Guides trouvés", "Gefundene Leitfäden", "Guide trovate"],
  "Montando guia da conquista...": ["Building achievement guide...", "Preparando guía del logro...", "Préparation du guide...", "Erstelle Erfolgsleitfaden...", "Preparazione guida obiettivo..."],
  "Extraindo guia sem anúncios...": ["Loading ad-free guide...", "Cargando guía sin anuncios...", "Chargement du guide sans pub...", "Lade werbefreien Leitfaden...", "Caricamento guida senza pubblicità..."],
  "Nenhum guia encontrado automaticamente para esta conquista.": ["No guide found automatically for this achievement.", "No se encontró guía automáticamente para este logro.", "Aucun guide trouvé automatiquement pour ce succès.", "Kein Leitfaden automatisch für diesen Erfolg gefunden.", "Nessuna guida trovata automaticamente per questo obiettivo."],
  "Ver vídeo no YouTube": ["Watch on YouTube", "Ver vídeo en YouTube", "Voir sur YouTube", "Auf YouTube ansehen", "Guarda su YouTube"],
  "Esta fonte exige verificação externa no navegador. Use o resumo ou escolha outra fonte:": ["This source requires external browser verification. Use the summary or pick another source:", "Esta fuente requiere verificación externa del navegador. Usa el resumen o elige otra fuente:", "Cette source demande une vérification du navigateur. Utilisez le résumé ou une autre source :", "Diese Quelle erfordert eine Browser-Verifizierung. Nutze die Zusammenfassung oder eine andere Quelle:", "Questa fonte richiede verifica nel browser. Usa il riepilogo o scegli un'altra fonte:"],
  "Não foi possível extrair o texto completo desta fonte:": ["Could not extract full text from this source:", "No se pudo extraer el texto completo de esta fuente:", "Impossible d'extraire le texte complet de cette source :", "Volltext konnte aus dieser Quelle nicht extrahiert werden:", "Impossibile estrarre il testo completo da questa fonte:"],
  "Voltar aos guias": ["Back to guides", "Volver a las guías", "Retour aux guides", "Zurück zu den Leitfäden", "Torna alle guide"],
  "Outras fontes": ["Other sources", "Otras fuentes", "Autres sources", "Andere Quellen", "Altre fonti"],
  "Abrir página": ["Open page", "Abrir página", "Ouvrir la page", "Seite öffnen", "Apri pagina"],
  "Atualizar guia": ["Refresh guide", "Actualizar guía", "Actualiser le guide", "Leitfaden aktualisieren", "Aggiorna guida"],
  "Buscar Guia": ["Search Guide", "Buscar guía", "Chercher un guide", "Leitfaden suchen", "Cerca guida"],
  "Escolha onde abrir o guia desta conquista:": ["Choose where to open this achievement guide:", "Elige dónde abrir la guía de este logro:", "Choisissez où ouvrir le guide de ce succès :", "Wähle, wo der Leitfaden für diesen Erfolg geöffnet werden soll:", "Scegli dove aprire la guida di questo obiettivo:"],
  "Buscando no TrueAchievements...": ["Searching TrueAchievements...", "Buscando en TrueAchievements...", "Recherche sur TrueAchievements...", "Suche auf TrueAchievements...", "Ricerca su TrueAchievements..."],
  "O TrueAchievements exigiu verificação do navegador. Abra diretamente ou copie a busca:": ["TrueAchievements requested browser verification. Open directly or copy the search:", "TrueAchievements solicitó verificación del navegador. Ábrelo directamente o copia la búsqueda:", "TrueAchievements demande une vérification du navigateur. Ouvrez directement ou copiez la recherche :", "TrueAchievements erfordert Browser-Verifizierung. Direkt öffnen oder Suche kopieren:", "TrueAchievements richiede verifica del browser. Apri direttamente o copia la ricerca:"],
  "Nenhum resultado embutido retornado. Abra diretamente no TrueAchievements:": ["No embedded results returned. Open directly on TrueAchievements:", "No hay resultados integrados. Ábrelo directamente en TrueAchievements:", "Aucun résultat intégré. Ouvrez directement sur TrueAchievements :", "Keine eingebetteten Ergebnisse. Direkt auf TrueAchievements öffnen:", "Nessun risultato integrato. Apri direttamente su TrueAchievements:"],
  "Não foi possível consultar agora. Abra diretamente no TrueAchievements:": ["Could not query right now. Open directly on TrueAchievements:", "No se pudo consultar ahora. Ábrelo directamente en TrueAchievements:", "Impossible de consulter maintenant. Ouvrez directement sur TrueAchievements :", "Abfrage derzeit nicht möglich. Direkt auf TrueAchievements öffnen:", "Impossibile consultare ora. Apri direttamente su TrueAchievements:"],
  "Desconectar conta Xbox?": ["Sign out of Xbox account?", "¿Cerrar sesión de la cuenta de Xbox?", "Déconnecter le compte Xbox ?", "Xbox-Konto abmelden?", "Disconnettere l'account Xbox?", "Xbox 계정에서 로그아웃할까요?"],
  "Desconectar conta GeForce NOW?": ["Sign out of GeForce NOW account?", "¿Cerrar sesión de GeForce NOW?", "Déconnecter le compte GeForce NOW ?", "GeForce NOW-Konto abmelden?", "Disconnettere l'account GeForce NOW?", "GeForce NOW 계정에서 로그아웃할까요?"],
  "Desvincular loja GeForce NOW?": ["Unlink GeForce NOW store?", "¿Desvincular tienda de GeForce NOW?", "Dissocier la boutique GeForce NOW ?", "GeForce NOW-Store trennen?", "Scollegare il negozio GeForce NOW?", "GeForce NOW 스토어 연결을 해제할까요?"],
  "Trocar o provedor GeForce NOW vai desconectar a sessão atual. Continuar?": ["Changing GeForce NOW provider will disconnect the current session. Continue?", "Cambiar el proveedor de GeForce NOW desconectará la sesión actual. ¿Continuar?", "Changer de fournisseur GeForce NOW déconnectera la session actuelle. Continuer ?", "Ein Wechsel des GeForce NOW-Anbieters trennt die aktuelle Sitzung. Fortfahren?", "Cambiare provider GeForce NOW disconnetterà la sessione attuale. Continuare?", "GeForce NOW 제공업체를 변경하면 현재 세션이 종료됩니다. 계속할까요?"]
});
const SG_ORIG_ATTRS = new WeakMap();
let sgLangIdx = -1; // -1 = PT-BR, 0 = EN, 1 = ES, 2 = FR, 3 = DE, 4 = IT, 5 = KO

function sgResolveLangIdx(code) {
  const c = String(code || '').toLowerCase();
  if (c.startsWith('pt')) return -1;
  if (c.startsWith('es')) return 1;
  if (c.startsWith('fr')) return 2;
  if (c.startsWith('de')) return 3;
  if (c.startsWith('it')) return 4;
  if (c.startsWith('ko')) return 5;
  if (c.startsWith('en')) return 0;
  return 0;
}

function sgTr(str, translationKey) {
  if (str == null) return '';
  const raw = String(str);
  if (sgLangIdx < 0) return raw;
  const trimmed = raw.trim();
  if (!trimmed) return raw;
  const entry = SG_I18N_DICT[translationKey || trimmed];
  const localized = entry ? (entry[sgLangIdx] || entry[0]) : null;
  if (localized) {
    const lead = raw.slice(0, raw.indexOf(trimmed));
    const tail = raw.slice(raw.indexOf(trimmed) + trimmed.length);
    return lead + localized + tail;
  }
  // Dynamic pattern translations
  const prefixes = [
    ['Escala: ', ['Scale: ', 'Escala: ', 'Échelle : ', 'Skala: ', 'Scala: ', '배율: ']],
    ['Sensibilidade: ', ['Sensitivity: ', 'Sensibilidad: ', 'Sensibilité : ', 'Empfindlichkeit: ', 'Sensibilità: ', '감도: ']],
    ['Controle ativo para Jogador ', ['Active controller for Player ', 'Mando activo para Jugador ', 'Manette active pour Joueur ', 'Aktiver Controller für Spieler ', 'Controller attivo per Giocatore ', '활성 컨트롤러 플레이어 ']],
    ['Buscando em ', ['Searching in ', 'Buscando en ', 'Recherche dans ', 'Suche in ', 'Ricerca in ', '검색 중: ']],
    ['Filtrando ', ['Filtering ', 'Filtrando ', 'Filtrage ', 'Filtere ', 'Filtro ', '필터링: ']],
    ['Erro ao carregar log: ', ['Error loading log: ', 'Error al cargar registro: ', 'Erreur chargement journal : ', 'Fehler beim Laden des Logs: ', 'Errore caricamento log: ', '로그 로드 오류: ']],
    ['Erro ao carregar pré-visualização: ', ['Error loading preview: ', 'Error al cargar vista previa: ', 'Erreur chargement aperçu : ', 'Fehler beim Laden der Vorschau: ', 'Errore caricamento anteprima: ', '미리보기 로드 오류: ']],
    ['Falha na requisição: ', ['Request failed: ', 'Error en la solicitud: ', 'Échec de la requête : ', 'Anfrage fehlgeschlagen: ', 'Richiesta fallita: ', '요청 실패: ']],
    ['Falha ao copiar: ', ['Copy failed: ', 'Error al copiar: ', 'Échec de la copie : ', 'Kopieren fehlgeschlagen: ', 'Copia fallita: ', '복사 실패: ']],
  ];
  for (const [ptPre, arr] of prefixes) {
    if (trimmed.startsWith(ptPre)) {
      let rest = trimmed.slice(ptPre.length);
      const primaryTok = ['(Primary)', '(Principal)', '(Principal)', '(Haupt)', '(Principale)', '(기본)'];
      const coopTok = ['(Local Co-op)', '(Co-op Local)', '(Coop Locale)', '(Lokaler Koop)', '(Co-op Locale)', '(로컬 협동)'];
      const ownTok = ['Own Games', 'Juegos propios', 'Jeux possédés', 'Eigene Spiele', 'Giochi posseduti', '보유 게임'];
      rest = rest.replace('(Principal)', primaryTok[sgLangIdx] || primaryTok[0]);
      rest = rest.replace('(Co-op Local)', coopTok[sgLangIdx] || coopTok[0]);
      rest = rest.replace('Own Games', ownTok[sgLangIdx] || ownTok[0]);
      return (arr[sgLangIdx] || arr[0]) + rest;
    }
  }
  return raw;
}

let sgApplyingI18n = false;
function sgTranslateSubtree(root) {
  if (!root || sgApplyingI18n) return;
  sgApplyingI18n = true;
  try {
    const walker = document.createTreeWalker(root, NodeFilter.SHOW_TEXT, null);
    let node;
    while ((node = walker.nextNode())) {
      const p = node.parentElement;
      if (!p || p.tagName === 'SCRIPT' || p.tagName === 'STYLE') continue;
      let orig = SG_ORIG_NODES.get(node);
      if (orig === undefined) {
        orig = node.nodeValue || '';
        if (orig.trim()) SG_ORIG_NODES.set(node, orig);
        else continue;
      }
      const next = sgTr(orig, p.dataset.sgI18nKey);
      if (node.nodeValue !== next) node.nodeValue = next;
    }
    const attrs = ['placeholder', 'title', 'aria-label'];
    const els = root.querySelectorAll ? root.querySelectorAll('[placeholder],[title],[aria-label]') : [];
    els.forEach(el => {
      let map = SG_ORIG_ATTRS.get(el);
      if (!map) {
        map = {};
        SG_ORIG_ATTRS.set(el, map);
      }
      attrs.forEach(a => {
        if (el.hasAttribute(a)) {
          if (map[a] === undefined) map[a] = el.getAttribute(a);
          const next = sgTr(map[a]);
          if (el.getAttribute(a) !== next) el.setAttribute(a, next);
        }
      });
    });
  } finally {
    sgApplyingI18n = false;
  }
}

function setSmartGlassLanguage(code) {
  const nextIdx = sgResolveLangIdx(code);
  const leaveBtn = document.getElementById('btnStreamLeave');
  if (leaveBtn && !leaveBtn.classList.contains('armed')) {
    const leaveLbl = document.getElementById('btnStreamLeaveLbl');
    if (leaveLbl) setSgDynamicText(leaveLbl, getStreamLeaveIdlePt());
  }
  if (nextIdx === sgLangIdx && document.body && document.body.dataset.sgI18nInit === '1') return;
  sgLangIdx = nextIdx;
  if (document.body) {
    document.body.dataset.sgI18nInit = '1';
    sgTranslateSubtree(document.body);
  }
  if (typeof renderAchievementsPanel === 'function' && isCurrentlyStreaming && achLastPayload) {
    renderAchievementsPanel();
  }
}

// Initialize immediately from browser locale (overridden as soon as /api/status returns app language)
if (document.readyState === 'loading') {
  document.addEventListener('DOMContentLoaded', () => setSmartGlassLanguage(navigator.language || 'en'));
} else {
  setSmartGlassLanguage(navigator.language || 'en');
}

// Automatically translate any dynamically inserted or updated text (toasts, grids, telemetry, buttons)
const sgObserver = new MutationObserver(muts => {
  if (sgApplyingI18n || sgLangIdx < 0) return;
  for (const m of muts) {
    if (m.type === 'characterData' && m.target) {
      const cur = m.target.nodeValue || '';
      const tr = sgTr(cur);
      if (tr !== cur) {
        sgApplyingI18n = true;
        SG_ORIG_NODES.set(m.target, cur);
        m.target.nodeValue = tr;
        sgApplyingI18n = false;
      }
    } else if (m.type === 'childList') {
      m.addedNodes.forEach(n => {
        if (n.nodeType === 1) sgTranslateSubtree(n);
        else if (n.nodeType === 3) {
          const cur = n.nodeValue || '';
          const tr = sgTr(cur);
          if (tr !== cur) {
            sgApplyingI18n = true;
            SG_ORIG_NODES.set(n, cur);
            n.nodeValue = tr;
            sgApplyingI18n = false;
          }
        }
      });
    }
  }
});
if (document.body) {
  sgObserver.observe(document.body, { childList: true, subtree: true, characterData: true });
}

bootstrapSmartGlassAuth();
