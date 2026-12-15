let isInitializing = true;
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
  document.querySelectorAll('.tab-pane').forEach(el => {
    el.style.display = 'none';
    el.classList.remove('active');
  });
  document.querySelectorAll('.nav-tab').forEach(el => el.classList.remove('active'));
  const pane = document.getElementById('tab-' + name);
  if (pane) {
    pane.style.display = 'block';
    pane.classList.add('active');
  }
  const tabBtn = document.getElementById('navTab-' + name);
  if (tabBtn) tabBtn.classList.add('active');
  if (name === 'search') pollStreamingState();
  if (name === 'gamepad') {
    sendPadState(true);
    updateGamepadScale();
    setTimeout(updateGamepadScale, 10);
  }
  if (name === 'stream') {
    loadStreamMenuState();
    pollStats();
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
  let status = isLib ? 'Meus jogos' : 'Game Pass';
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
      const mNames = ['Todos', 'Um jogador', 'Multijogador online', 'Cooperativo online', 'Multijogador local'];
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
      const mNames = ['Todos', 'Um jogador', 'Multijogador online', 'Cooperativo online', 'Multijogador local'];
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
    label.textContent = fnName;
    const select = document.createElement('select');
    select.id = 'pad_fn_' + idx;
    padSources.forEach(s => {
      const opt = document.createElement('option');
      opt.value = s.id;
      opt.textContent = s.name;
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
    if (v === 0) el.textContent = 'Auto';
    else if (v === 55 || v === -1 || v >= 100) el.textContent = 'Sem Limite';
    else if (v > 15) el.textContent = v + ' Mbps*';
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
  postSettings({
    videoDecoder: parseInt(document.getElementById('selectVideoDecoder').value, 10),
    resolution: document.getElementById('selectResolution').value,
    streamAspect: aspectEl ? parseInt(aspectEl.value, 10) : 0,
    upscaler: parseInt(document.getElementById('selectUpscaler').value, 10),
    sharpness: parseInt(document.getElementById('inputCas').value, 10),
    deband: parseInt(document.getElementById('selectDeband').value, 10),
    highRefresh: document.getElementById('check120Hz').checked,
    fpsLimit: fpsEl ? parseInt(fpsEl.value, 10) : 0,
    maxBitrateMbps: (rawBitrate === 55) ? -1 : rawBitrate,
    queueReadyAlert: document.getElementById('checkQueueAlert').checked,
    voiceRouting: parseInt(document.getElementById('selectVoiceRouting').value, 10),
    uiScale: parseInt(document.getElementById('selectUiScale').value, 10),
    storeCountry: document.getElementById('selectStoreCountry').value
  });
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
  }).then(r => r.json()).then(res => {
    if (action === 'xbox_guide') showToast('Guia Xbox acionado');
    if (action === 'end_session') showToast('Sessão encerrada');
  }).catch(() => {});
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
    el.textContent = text;
    el.classList.toggle('warn', level === 1);
    el.classList.toggle('bad', level === 2);
  };
  const lvl = (v, warn, bad) => v === null ? 0 : (v >= bad ? 2 : (v >= warn ? 1 : 0));
  const pair = (a, b, digits) => (a === null ? '--' : a.toFixed(digits)) + ' / ' + (b === null ? '--' : b.toFixed(digits));
  const fps = num(data.fps), rtt = num(data.rttMs), best = num(data.bestRttMs), mbps = num(data.mbps), loss = num(data.lossPct), qp = num(data.qp);
  const live = fps !== null && fps > 0;
  const state = document.getElementById('telState');
  if (state) {
    state.textContent = !live ? 'Sem transmissão.' : (data.degraded ? 'Conexão degradada.' : 'Conexão estável.');
    state.classList.toggle('ok', live && !data.degraded);
    state.classList.toggle('bad', live && !!data.degraded);
  }
  put('telRes', (num(data.width) && num(data.height)) ? data.width + 'x' + data.height : '--');
  put('telFps', fps === null ? '--' : String(Math.round(fps)));
  put('telMbps', (mbps === null ? '--' : mbps.toFixed(1)) + ' Mbps');
  put('telQp', (qp === null || qp < 0) ? '--' : String(Math.round(qp)), lvl(qp, 32, 38));
  const hw = data.isHwDecode !== undefined ? (data.isHwDecode ? ' (HW)' : ' (SW)') : '';
  put('telDec', pair(num(data.decodeMs), num(data.decodePeakMs), 1) + ' ms' + hw, lvl(num(data.decodePeakMs), 12, 16));
  put('telDraw', pair(num(data.drawMs), num(data.drawPeakMs), 1) + ' ms', lvl(num(data.drawPeakMs), 14, 17));
  put('telOnScreen', pair(num(data.onScreenMs), num(data.onScreenPeakMs), 1) + ' ms');
  put('telGlass', pair(num(data.glassMs), num(data.glassPeakMs), 1) + ' ms');
  const skipNow = num(data.skippedNow);
  put('telSkipped', (skipNow === null ? '--' : skipNow) + ' / ' + (num(data.skippedTotal) === null ? '--' : data.skippedTotal), lvl(skipNow, 1, 5));
  put('telRegion', data.region ? String(data.region) : '--');
  put('telRtt', ((rtt === null || rtt < 0) ? '--' : Math.round(rtt)) + ' / ' + ((best === null || best < 0) ? '--' : Math.round(best)) + ' ms', lvl(rtt, 60, 100));
  put('telLoss', (loss === null ? '--' : loss.toFixed(1)) + '%', lvl(loss, 0.5, 2));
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
  const secs = num(data.sessionSeconds);
  put('telTime', secs === null ? '--' : Math.floor(secs / 60) + ' min ' + (secs % 60) + ' s');
  put('telBad', num(data.badSeconds) === null ? '--' : String(data.badSeconds), lvl(num(data.badSeconds), 1, 30));
  put('telLate', (num(data.lateFrames) === null ? '--' : data.lateFrames) + ' / ' + (num(data.decodeFailures) === null ? '--' : data.decodeFailures));
}

let ws = null;
function initWs() {
  try {
    const proto = location.protocol === 'https:' ? 'wss:' : 'ws:';
    ws = new WebSocket(proto + '//' + location.host + '/ws');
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
      setTimeout(initWs, 2000);
    };
    ws.onerror = () => {
      try { ws.close(); } catch(_) {}
    };
  } catch (_) {
    ws = null;
  }
}
initWs();

function pollStats() {
  if (ws && ws.readyState === WebSocket.OPEN) return;
  const streamTab = document.getElementById('tab-stream');
  if (!streamTab || streamTab.style.display === 'none') return;
  fetch('/api/stats').then(r => r.json()).then(renderTelemetry).catch(() => {});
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
    if (data && data.url) {
      window.open(data.url, '_blank');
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
  if (lblLightBar) lblLightBar.textContent = 'Barra de Luz ' + padName;
  const optVoiceAuto = document.getElementById('optVoiceAuto');
  if (optVoiceAuto) optVoiceAuto.textContent = 'Auto (' + padName + ')';
  const lblPadSpeaker = document.getElementById('lblPadSpeaker');
  if (lblPadSpeaker) lblPadSpeaker.textContent = 'Alto-falante ' + padName;
  const btnSubPad = document.getElementById('btnSubPad');
  if (btnSubPad) btnSubPad.textContent = '\uD83C\uDFAE ' + padName;
  const h2RemapPad = document.getElementById('h2RemapPad');
  if (h2RemapPad) h2RemapPad.textContent = '\uD83C\uDFAE Remapeamento de Botões (' + padName + ')';
  const h2RemapTouch = document.getElementById('h2RemapTouch');
  if (h2RemapTouch) h2RemapTouch.textContent = '\uD83D\uDC46 Atalhos do Touchpad (' + padName + ')';
}

function applyLoadedSettings(s) {
  currentSettings = Object.assign(currentSettings, s);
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
      const sliderVal = (s.maxBitrateMbps === -1 || s.maxBitrateMbps >= 100) ? 55 : s.maxBitrateMbps;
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
  fetch('/api/settings').then(r => r.json()).then(s => {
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
    mod_center_sys: { x: 342, y: 66, scale: 1.0 },
    mod_player_bar: { x: 381, y: 12, scale: 1.0 }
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
          modules: (parsed.modules && typeof parsed.modules === 'object') ? parsed.modules : {}
        };
      }
    }
  } catch (_) {}
  return JSON.parse(JSON.stringify(defaultLayoutConfig));
}

function saveStudioLayout() {
  try {
    localStorage.setItem('psbox_layout_studio_v1', JSON.stringify(studioLayout));
  } catch (_) {}
}

function applyStudioLayout() {
  const isLandscape = window.innerWidth > window.innerHeight;
  if (!isLandscape) {
    document.querySelectorAll('.gamepad-module').forEach(m => {
      m.style.removeProperty('left');
      m.style.removeProperty('top');
      m.style.removeProperty('transform');
    });
    return;
  }
  if (!studioLayout || !studioLayout.modules) return;
  for (const [modId, conf] of Object.entries(studioLayout.modules)) {
    const el = document.getElementById(modId);
    if (el && conf) {
      if (typeof conf.x === 'number' && typeof conf.y === 'number') {
        el.style.setProperty('left', conf.x + 'px', 'important');
        el.style.setProperty('top', conf.y + 'px', 'important');
      }
      if (typeof conf.scale === 'number') {
        el.style.setProperty('transform', 'scale(' + conf.scale + ')', 'important');
      }
    }
  }
}

function toggleLayoutStudio() {
  isStudioEditing = !isStudioEditing;
  const toolbar = document.getElementById('studioToolbar');
  const card = document.getElementById('gamepadCard');
  const btn = document.getElementById('btnToggleStudio');
  if (toolbar) toolbar.style.display = isStudioEditing ? 'block' : 'none';
  if (card) card.classList.toggle('studio-editing', isStudioEditing);
  if (btn) {
    btn.classList.toggle('btn-primary', isStudioEditing);
    btn.classList.toggle('btn-secondary', !isStudioEditing);
    btn.innerHTML = isStudioEditing ? '✓ Concluir Edição' : '🎨 Layout Studio';
  }
  if (isStudioEditing) {
    selectStudioModule(activeStudioModuleId);
    syncStudioControls();
  } else {
    saveStudioLayout();
    document.querySelectorAll('.gamepad-module').forEach(m => m.classList.remove('active-module'));
  }
}

function selectStudioModule(modId) {
  activeStudioModuleId = modId;
  const select = document.getElementById('studioModuleSelect');
  if (select && select.value !== modId) select.value = modId;
  document.querySelectorAll('.gamepad-module').forEach(m => {
    m.classList.toggle('active-module', m.id === modId);
  });
  const conf = (studioLayout.modules && studioLayout.modules[modId]) || { scale: 1.0 };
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
  if (!studioLayout.modules[activeStudioModuleId]) {
    studioLayout.modules[activeStudioModuleId] = {};
  }
  studioLayout.modules[activeStudioModuleId].scale = Math.round(scale * 100) / 100;
  const el = document.getElementById(activeStudioModuleId);
  if (el) el.style.setProperty('transform', 'scale(' + scale + ')', 'important');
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
  const conf = (studioLayout.modules && studioLayout.modules[modId]) || { scale: 1.0 };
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
  if (!area) return;

  document.querySelectorAll('.gamepad-module').forEach(mod => {
    const modId = mod.id;
    let startX = 0, startY = 0, origLeft = 0, origTop = 0;
    let isDragging = false;
    let dragTouchId = null;

    const onDragStart = (clientX, clientY, touchId) => {
      if (!isStudioEditing) return;
      selectStudioModule(modId);
      isDragging = true;
      dragTouchId = touchId;
      startX = clientX;
      startY = clientY;
      origLeft = parseFloat(mod.style.left) || mod.offsetLeft;
      origTop = parseFloat(mod.style.top) || mod.offsetTop;
    };

    const onDragMove = (clientX, clientY) => {
      if (!isDragging || !isStudioEditing) return;
      const rect = area.getBoundingClientRect();
      const scaleX = rect.width / (area.offsetWidth || 1);
      const scale = scaleX > 0 ? scaleX : 1.0;
      const dx = (clientX - startX) / scale;
      const dy = (clientY - startY) / scale;
      const maxW = area.offsetWidth || 915;
      const maxH = area.offsetHeight || 412;
      const minX = modId === 'mod_stick_left' ? -25 : 0;
      const newX = Math.max(minX, Math.min(maxW - 40, origLeft + dx));
      const newY = Math.max(0, Math.min(maxH - 30, origTop + dy));
      mod.style.setProperty('left', Math.round(newX) + 'px', 'important');
      mod.style.setProperty('top', Math.round(newY) + 'px', 'important');
      if (!studioLayout.modules[modId]) studioLayout.modules[modId] = {};
      studioLayout.modules[modId].x = Math.round(newX);
      studioLayout.modules[modId].y = Math.round(newY);
    };

    const onDragEnd = () => {
      if (!isDragging) return;
      isDragging = false;
      dragTouchId = null;
      saveStudioLayout();
    };

    mod.addEventListener('mousedown', (e) => {
      if (isStudioEditing) {
        e.preventDefault();
        e.stopPropagation();
        onDragStart(e.clientX, e.clientY, null);
      }
    });

    mod.addEventListener('touchstart', (e) => {
      if (isStudioEditing) {
        e.preventDefault();
        e.stopPropagation();
        if (e.changedTouches.length > 0) {
          const t = e.changedTouches[0];
          onDragStart(t.clientX, t.clientY, t.identifier);
        }
      }
    }, { passive: false });

    window.addEventListener('mousemove', (e) => {
      if (isDragging && dragTouchId === null) {
        e.preventDefault();
        onDragMove(e.clientX, e.clientY);
      }
    });

    window.addEventListener('touchmove', (e) => {
      if (isDragging && dragTouchId !== null) {
        for (let i = 0; i < e.changedTouches.length; i++) {
          if (e.changedTouches[i].identifier === dragTouchId) {
            e.preventDefault();
            onDragMove(e.changedTouches[i].clientX, e.changedTouches[i].clientY);
            break;
          }
        }
      }
    }, { passive: false });

    window.addEventListener('mouseup', () => {
      if (isDragging && dragTouchId === null) onDragEnd();
    });

    window.addEventListener('touchend', (e) => {
      if (isDragging && dragTouchId !== null) {
        for (let i = 0; i < e.changedTouches.length; i++) {
          if (e.changedTouches[i].identifier === dragTouchId) {
            onDragEnd();
            break;
          }
        }
      }
    });

    window.addEventListener('touchcancel', (e) => {
      if (isDragging && dragTouchId !== null) {
        for (let i = 0; i < e.changedTouches.length; i++) {
          if (e.changedTouches[i].identifier === dragTouchId) {
            onDragEnd();
            break;
          }
        }
      }
    });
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
if (isDualScreen && document.body) {
  document.body.classList.add('dualscreen');
  // Icon-only bottom tabs in Android dual-screen mode so icons stay large and uncluttered
  const iconOnlyTabs = {
    'navTab-search': ['🔍', 'Busca'],
    'navTab-settings': ['⚙️', 'Configurações'],
    'navTab-stream': ['📺', 'Jogo Atual'],
    'navTab-remap': ['🎮', 'Mapeamento'],
    'navTab-gamepad': ['🕹️', 'Controle'],
    'navTab-logs': ['📋', 'Logs']
  };
  Object.keys(iconOnlyTabs).forEach(id => {
    const el = document.getElementById(id);
    if (el) {
      el.textContent = iconOnlyTabs[id][0];
      el.title = iconOnlyTabs[id][1];
    }
  });
}

function swapDualScreens() {
  if (window.AndroidDualScreen && typeof window.AndroidDualScreen.swapScreens === 'function') {
    window.AndroidDualScreen.swapScreens();
  } else if (typeof showToast === 'function') {
    showToast('Disponível apenas no modo Dual-Screen');
  }
}

let dualLeaveArmedTimer = null;
function sendStreamAction(action) {
  fetch('/api/stream', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ action: action })
  }).then(() => {
    if (typeof showToast === 'function') {
      showToast(action === 'xbox_guide' ? 'Botão Xbox enviado' : 'Comando enviado');
    }
  }).catch(() => {});
}

function confirmEndStream() {
  const btn = document.getElementById('btnDualLeave');
  if (!btn) {
    sendStreamAction('end_session');
    return;
  }
  if (!btn.classList.contains('armed')) {
    btn.classList.add('armed');
    btn.textContent = '⚠️ Confirmar Sair';
    if (dualLeaveArmedTimer) clearTimeout(dualLeaveArmedTimer);
    dualLeaveArmedTimer = setTimeout(() => {
      btn.classList.remove('armed');
      btn.textContent = '🔴 Sair do Jogo';
      dualLeaveArmedTimer = null;
    }, 3500);
    return;
  }
  if (dualLeaveArmedTimer) {
    clearTimeout(dualLeaveArmedTimer);
    dualLeaveArmedTimer = null;
  }
  btn.classList.remove('armed');
  btn.textContent = '🔴 Sair do Jogo';
  sendStreamAction('end_session');
}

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
function pollStreamingState() {
  if (dualSleepActive) return;
  fetch('/api/status').then(r => r.json()).then(data => {
    const streaming = !!data.streaming;
    if (streaming !== isCurrentlyStreaming) {
      isCurrentlyStreaming = streaming;
      const overlay = document.getElementById('searchOverlay');
      if (overlay) overlay.style.display = streaming ? 'flex' : 'none';
      if (searchInput) searchInput.disabled = streaming;
      if (isDualScreen) {
        switchTab(streaming ? 'stream' : 'search');
      }
    }
    if (data.settingsVersion !== undefined && data.settingsVersion !== lastSettingsVersion) {
      lastSettingsVersion = data.settingsVersion;
      applyLoadedSettings(data);
      loadStreamMenuState();
    }
  }).catch(() => {});
}
setInterval(pollStreamingState, isDualScreen ? 2500 : 1500);
pollStreamingState();

// Gamepad keepalive while gamepad tab is open (300ms ensures held buttons never drop)
setInterval(() => {
  const gpPane = document.getElementById('tab-gamepad');
  if (gpPane && gpPane.style.display !== 'none') {
    sendPadState(false);
  }
}, 300);

function updateGamepadScale() {
  const container = document.getElementById('gamepadScaleContainer');
  const card = document.getElementById('gamepadCard');
  if (!container || !card) return;
  const isFs = card.classList.contains('gamepad-fullscreen') || document.fullscreenElement === card || document.webkitFullscreenElement === card;
  const isLandscape = window.innerWidth > window.innerHeight;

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
window.addEventListener('orientationchange', () => setTimeout(updateGamepadScale, 50));
window.addEventListener('DOMContentLoaded', updateGamepadScale);
if (window.ResizeObserver) {
  const ro = new ResizeObserver(() => updateGamepadScale());
  const cardEl = document.getElementById('gamepadCard');
  if (cardEl) ro.observe(cardEl);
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

const LOFT_I18N = {
  en: {
    hub: 'PSBox Loft', inventory: 'Inventory', design: 'Room Design', shop: 'Loft Shop',
    avatar: 'Edit Avatar', wheel: 'Daily Wheel', settings: 'Settings', feedback: 'Feedback',
    support: 'Support', leave: 'Leave Loft', place: 'Place', use: 'Open', sell: 'Sell',
    equip: 'Equip', apply: 'Apply',
    buy: 'Buy', owned: 'Owned', equipped: 'Equipped', free: 'Free', emptyInv: 'No items in inventory.',
    carrying: 'Placing', carryHint: 'D-Pad: move furniture · Stick: walk · A: place · X: rotate · B: cancel',
    invHint: 'Tap an item to place · Y: store nearby furniture · B: back',
    floor: 'Floor', wall: 'Wall', winDecor: 'Window',
    body: 'Body', hair: 'Hair', eye: 'Eyes', mouth: 'Mouth', outfit: 'Outfit',
    pants: 'Pants', shoe: 'Shoes', accessory: 'Accessory', colors: 'Colors',
    spin: 'Spin Wheel!', spinning: 'Spinning...', nextSpin: 'Next spin in',
    offlineWheel: 'Connect online to spin.', streak: 'Streak',
    roomLight: 'Room Lighting', lightOn: 'Overhead Light', lightOff: 'Dynamic Mood',
    openSmartglass: 'Open SmartGlass (Video & Audio)',
    fbBug: 'Bug', fbIdea: 'Suggestion', fbPraise: 'Praise', fbOther: 'Other',
    fbPlaceholder: 'Write your message here...', send: 'Send Feedback',
    supportMsg: 'PSBox Cloud Gaming is an open-source project. Support development to help keep Loft servers online!',
    supportBtn: 'Open Support Page', leaveQ: 'Leave PSBox Loft and return to Home?',
    leaveYes: 'Leave Loft', stay: 'Stay'
  },
  'pt-BR': {
    hub: 'PSBox Loft', inventory: 'Inventário', design: 'Decorar Sala', shop: 'Loja do Loft',
    avatar: 'Editar Avatar', wheel: 'Roleta Diária', settings: 'Configurações', feedback: 'Feedback',
    support: 'Apoiar', leave: 'Sair do Loft', place: 'Colocar', use: 'Abrir', sell: 'Vender',
    equip: 'Equipar', apply: 'Aplicar',
    buy: 'Comprar', owned: 'Possuído', equipped: 'Em uso', free: 'Grátis', emptyInv: 'Nenhum item no inventário.',
    carrying: 'Posicionando', carryHint: 'D-Pad: mover móvel · Analógico: andar · A: colocar · X: girar · B: cancelar',
    invHint: 'Toque em um item para colocar · Y: guardar móvel próximo · B: voltar',
    floor: 'Piso', wall: 'Parede', winDecor: 'Janela',
    body: 'Corpo', hair: 'Cabelo', eye: 'Olhos', mouth: 'Boca', outfit: 'Roupa',
    pants: 'Calça', shoe: 'Calçado', accessory: 'Acessório', colors: 'Cores',
    spin: 'Girar Roleta!', spinning: 'Girando...', nextSpin: 'Próximo giro em',
    offlineWheel: 'Conecte-se online para girar.', streak: 'Sequência',
    roomLight: 'Iluminação da Sala', lightOn: 'Luz Geral Acesa', lightOff: 'Luz Dinâmica',
    openSmartglass: 'Abrir SmartGlass (Vídeo e Áudio)',
    fbBug: 'Bug', fbIdea: 'Sugestão', fbPraise: 'Elogio', fbOther: 'Outro',
    fbPlaceholder: 'Escreva sua mensagem aqui...', send: 'Enviar Feedback',
    supportMsg: 'PSBox Cloud Gaming é um projeto open-source. Apoie o desenvolvimento para manter os servidores do Loft no ar!',
    supportBtn: 'Abrir Página de Apoio', leaveQ: 'Sair do PSBox Loft e voltar ao menu inicial?',
    leaveYes: 'Sair do Loft', stay: 'Continuar'
  },
  es: {
    hub: 'PSBox Loft', inventory: 'Inventario', design: 'Decorar Sala', shop: 'Tienda',
    avatar: 'Editar Avatar', wheel: 'Ruleta Diaria', settings: 'Ajustes', feedback: 'Comentarios',
    support: 'Apoyar', leave: 'Salir del Loft', place: 'Colocar', use: 'Abrir', sell: 'Vender',
    equip: 'Equipar', apply: 'Aplicar',
    buy: 'Comprar', owned: 'En posesión', equipped: 'En uso', free: 'Gratis', emptyInv: 'Sin objetos en el inventario.',
    carrying: 'Colocando', carryHint: 'D-Pad: mover mueble · Stick: caminar · A: colocar · X: girar · B: cancelar',
    invHint: 'Toca un objeto para colocar · Y: guardar mueble cercano · B: volver',
    floor: 'Suelo', wall: 'Pared', winDecor: 'Ventana',
    body: 'Cuerpo', hair: 'Cabello', eye: 'Ojos', mouth: 'Boca', outfit: 'Ropa',
    pants: 'Pantalón', shoe: 'Calzado', accessory: 'Accesorio', colors: 'Colores',
    spin: '¡Girar Ruleta!', spinning: 'Girando...', nextSpin: 'Próximo giro en',
    offlineWheel: 'Conéctate en línea para girar.', streak: 'Racha',
    roomLight: 'Iluminación', lightOn: 'Luz General', lightOff: 'Luz Dinámica',
    openSmartglass: 'Abrir SmartGlass (Vídeo y Audio)',
    fbBug: 'Error', fbIdea: 'Sugerencia', fbPraise: 'Elogio', fbOther: 'Otro',
    fbPlaceholder: 'Escribe tu mensaje aquí...', send: 'Enviar',
    supportMsg: 'PSBox Cloud Gaming es un proyecto open-source. ¡Apoya el desarrollo para mantener los servidores activos!',
    supportBtn: 'Abrir Página de Apoyo', leaveQ: '¿Salir del PSBox Loft y volver al inicio?',
    leaveYes: 'Salir', stay: 'Quedarse'
  },
  fr: {
    hub: 'PSBox Loft', inventory: 'Inventaire', design: 'Décorer', shop: 'Boutique',
    avatar: 'Avatar', wheel: 'Roue du Jour', settings: 'Paramètres', feedback: 'Avis',
    support: 'Soutenir', leave: 'Quitter', place: 'Placer', use: 'Ouvrir', sell: 'Vendre',
    equip: 'Équiper', apply: 'Appliquer',
    buy: 'Acheter', owned: 'Possédé', equipped: 'Équipé', free: 'Gratuit', emptyInv: 'Inventaire vide.',
    carrying: 'Placement', carryHint: 'Croix: déplacer · Stick: marcher · A: placer · X: pivoter · B: annuler',
    invHint: 'Touchez un objet pour le placer · Y: ranger un meuble · B: retour',
    floor: 'Sol', wall: 'Mur', winDecor: 'Fenêtre',
    body: 'Corps', hair: 'Cheveux', eye: 'Yeux', mouth: 'Bouche', outfit: 'Tenue',
    pants: 'Pantalon', shoe: 'Chaussures', accessory: 'Accessoire', colors: 'Couleurs',
    spin: 'Tourner !', spinning: 'En cours...', nextSpin: 'Prochain tour dans',
    offlineWheel: 'Connectez-vous pour tourner.', streak: 'Série',
    roomLight: 'Éclairage', lightOn: 'Lumière globale', lightOff: 'Ambiance dynamique',
    openSmartglass: 'Ouvrir SmartGlass (Vidéo & Audio)',
    fbBug: 'Bug', fbIdea: 'Idée', fbPraise: 'Bravo', fbOther: 'Autre',
    fbPlaceholder: 'Écrivez votre message ici...', send: 'Envoyer',
    supportMsg: 'PSBox Cloud Gaming est un projet open-source. Soutenez le développement !',
    supportBtn: 'Ouvrir la page de soutien', leaveQ: 'Quitter le PSBox Loft ?',
    leaveYes: 'Quitter', stay: 'Rester'
  },
  de: {
    hub: 'PSBox Loft', inventory: 'Inventar', design: 'Raum-Design', shop: 'Loft-Shop',
    avatar: 'Avatar', wheel: 'Glücksrad', settings: 'Einstellungen', feedback: 'Feedback',
    support: 'Unterstützen', leave: 'Verlassen', place: 'Platzieren', use: 'Öffnen', sell: 'Verkaufen',
    equip: 'Ausrüsten', apply: 'Anwenden',
    buy: 'Kaufen', owned: 'Im Besitz', equipped: 'Aktiv', free: 'Gratis', emptyInv: 'Keine Gegenstände im Inventar.',
    carrying: 'Platzieren', carryHint: 'Steuerkreuz: Möbel bewegen · Stick: gehen · A: platzieren · X: drehen · B: abbrechen',
    invHint: 'Tippe auf ein Objekt · Y: nahes Möbel einlagern · B: zurück',
    floor: 'Boden', wall: 'Wand', winDecor: 'Fenster',
    body: 'Körper', hair: 'Haare', eye: 'Augen', mouth: 'Mund', outfit: 'Outfit',
    pants: 'Hose', shoe: 'Schuhe', accessory: 'Accessoire', colors: 'Farben',
    spin: 'Drehen!', spinning: 'Dreht...', nextSpin: 'Nächster Dreh in',
    offlineWheel: 'Für das Glücksrad online gehen.', streak: 'Serie',
    roomLight: 'Raumlicht', lightOn: 'Deckenlicht', lightOff: 'Dynamisches Licht',
    openSmartglass: 'SmartGlass öffnen (Video & Audio)',
    fbBug: 'Fehler', fbIdea: 'Vorschlag', fbPraise: 'Lob', fbOther: 'Sonstiges',
    fbPlaceholder: 'Nachricht hier eingeben...', send: 'Senden',
    supportMsg: 'PSBox Cloud Gaming ist Open-Source. Unterstütze das Projekt!',
    supportBtn: 'Unterstützungsseite öffnen', leaveQ: 'PSBox Loft verlassen?',
    leaveYes: 'Verlassen', stay: 'Bleiben'
  },
  it: {
    hub: 'PSBox Loft', inventory: 'Inventario', design: 'Arreda Stanza', shop: 'Negozio',
    avatar: 'Modifica Avatar', wheel: 'Ruota Giornaliera', settings: 'Impostazioni', feedback: 'Feedback',
    support: 'Supporta', leave: 'Esci dal Loft', place: 'Posiziona', use: 'Apri', sell: 'Vendi',
    equip: 'Equipa', apply: 'Applica',
    buy: 'Acquista', owned: 'Posseduto', equipped: 'In uso', free: 'Gratis', emptyInv: 'Nessun oggetto in inventario.',
    carrying: 'Posizionamento', carryHint: 'D-Pad: sposta mobile · Stick: cammina · A: posiziona · X: ruota · B: annulla',
    invHint: 'Tocca un oggetto per posizionarlo · Y: riponi mobile vicino · B: indietro',
    floor: 'Pavimento', wall: 'Parete', winDecor: 'Finestra',
    body: 'Corpo', hair: 'Capelli', eye: 'Occhi', mouth: 'Bocca', outfit: 'Abito',
    pants: 'Pantaloni', shoe: 'Scarpe', accessory: 'Accessorio', colors: 'Colori',
    spin: 'Gira la Ruota!', spinning: 'Girando...', nextSpin: 'Prossimo giro tra',
    offlineWheel: 'Connettiti online per girare.', streak: 'Serie',
    roomLight: 'Illuminazione', lightOn: 'Luce Generale', lightOff: 'Luce Dinamica',
    openSmartglass: 'Apri SmartGlass (Video e Audio)',
    fbBug: 'Bug', fbIdea: 'Suggerimento', fbPraise: 'Elogio', fbOther: 'Altro',
    fbPlaceholder: 'Scrivi qui il tuo messaggio...', send: 'Invia',
    supportMsg: 'PSBox Cloud Gaming è un progetto open-source. Supporta lo sviluppo!',
    supportBtn: 'Apri Pagina di Supporto', leaveQ: 'Uscire dal PSBox Loft?',
    leaveYes: 'Esci', stay: 'Resta'
  }
};

let loftLang = 'en';
let loftPanel = 'hub';
let loftData = null;
let loftShopTab = 0;
let loftDesignTab = 'floor';
let loftAvatarTab = 'hair';
let loftFbCat = 0;
let loftWasInInvMode = false;

function lt(k) {
  const dict = LOFT_I18N[loftLang] || LOFT_I18N.en;
  return dict[k] || LOFT_I18N.en[k] || k;
}

function loftIconUrl(keyOrId) {
  return '/api/loft/icon/' + encodeURIComponent(String(keyOrId || '')) + '.png';
}

function openLoftPanel(panel) {
  const prev = loftPanel;
  loftPanel = panel || 'hub';
  if (loftPanel === 'inventory' && prev !== 'inventory') {
    loftWasInInvMode = false;
    sendMinigameAction({ action: 'loft_enter_inventory' });
  } else if (prev === 'inventory' && loftPanel !== 'inventory') {
    loftWasInInvMode = false;
    sendMinigameAction({ action: 'loft_exit_inventory' });
  }
  renderLoftView();
}

function setMinigameMinimized(min) {
  mgMinimized = !!min;
  const ov = document.getElementById('minigameOverlay');
  const loftOv = document.getElementById('loftTouchOverlay');
  const fab = document.getElementById('mgRestoreFab');
  if (!ov || !fab) return;
  const isTcg = mgLastMode === 'tcg';
  const isLoft = mgLastMode === 'loft';
  ov.classList.toggle('active', isTcg && !mgMinimized);
  if (loftOv) loftOv.classList.toggle('active', isLoft && !mgMinimized);
  fab.style.display = ((isTcg || isLoft) && mgMinimized) ? 'inline-flex' : 'none';
  fab.textContent = isTcg ? 'TCG' : 'Loft';
}

function renderLoftCompanion(data) {
  loftData = data;
  if (data.lang && LOFT_I18N[data.lang]) loftLang = data.lang;
  else if (data.lang && data.lang.startsWith('pt')) loftLang = 'pt-BR';
  else if (data.lang && LOFT_I18N[data.lang.slice(0, 2)]) loftLang = data.lang.slice(0, 2);

  // If the user pressed physical B on the controller to exit real Mode::Inventory,
  // automatically return the bottom screen back to the Loft menu!
  if (loftPanel === 'inventory') {
    if (data.inInventoryMode) {
      loftWasInInvMode = true;
    } else if (loftWasInInvMode) {
      loftWasInInvMode = false;
      loftPanel = 'hub';
    }
  } else {
    loftWasInInvMode = false;
  }

  const goldEl = document.getElementById('loftGoldVal');
  if (goldEl && data.gold !== undefined) goldEl.textContent = String(data.gold);

  // Translate Hub buttons dynamically
  document.querySelectorAll('[data-li18n]').forEach(el => {
    el.textContent = lt(el.getAttribute('data-li18n'));
  });
  const wheelEl = document.getElementById('lt-wheel');
  if (wheelEl) wheelEl.classList.toggle('ready', !!data.wheelReady);

  renderLoftView();
}

function renderLoftView() {
  const hub = document.getElementById('loftHubGrid');
  const body = document.getElementById('loftPanelBody');
  const back = document.getElementById('loftBackBtn');
  const title = document.getElementById('loftHeaderTitle');
  if (!hub || !body || !back || !title) return;

  if (loftPanel === 'hub') {
    hub.style.display = 'grid';
    body.style.display = 'none';
    back.style.display = 'none';
    title.textContent = '🏠 ' + lt('hub');
    return;
  }

  hub.style.display = 'none';
  body.style.display = 'flex';
  back.style.display = 'inline-block';
  title.textContent = lt(loftPanel);

  const d = loftData || {};
  if (loftPanel === 'inventory') {
    const inv = d.inventory || [];
    const c = d.carrying || {};
    let html = '';
    if (c.active) {
      html += '<div class="loft-carry-hint">' +
        '<div class="loft-icon-wrap" style="width:44px;height:44px;flex:0 0 44px"><img class="loft-icon-img" style="width:40px;height:40px" src="' + loftIconUrl(c.id || '') + '" alt=""></div>' +
        '<div style="min-width:0;flex:1">' +
          '<div style="font-weight:800;font-size:0.86rem;color:#fff">' + escHtml(lt('carrying')) + ': ' + escHtml(c.name || '') + '</div>' +
          '<div class="loft-carry-hint-text">🎮 ' + escHtml(lt('carryHint')) + '</div>' +
        '</div></div>';
    } else {
      html += '<div style="font-size:0.78rem;color:#94a3b8;padding:2px 4px">🎮 ' + escHtml(lt('invHint')) + '</div>';
    }
    if (!inv.length) {
      html += '<div class="loft-center-card"><div>🎒 ' + escHtml(lt('emptyInv')) + '</div></div>';
      body.innerHTML = html;
      return;
    }
    html += '<div class="loft-list">';
    inv.forEach(it => {
      const k = escHtml(it.key).replace(/'/g, '&#39;');
      const isBooster = it.id === 'tcg_booster_pack';
      const isSelected = c.active && c.id === it.id;
      html += '<div class="loft-item-card' + (isSelected ? ' active' : '') + '">' +
        '<div class="loft-item-row">' +
          '<div class="loft-icon-wrap"><img class="loft-icon-img" src="' + loftIconUrl(it.key) + '" alt=""></div>' +
          '<div class="loft-item-info">' +
            '<div class="loft-item-head"><span>' + escHtml(it.name) + '</span><span class="loft-item-badge">×' + it.qty + '</span></div>' +
          '</div>' +
        '</div>' +
        '<div class="loft-item-acts">' +
          '<button type="button" class="loft-btn loft-btn-primary" onclick="sendMinigameAction({action:\'loft_place_inv\',key:\'' + k + '\'})">' + escHtml(isBooster ? lt('use') : lt('place')) + '</button>' +
          (it.refund > 0 ? '<button type="button" class="loft-btn loft-btn-gold" onclick="sendMinigameAction({action:\'loft_sell_inv\',key:\'' + k + '\'})">' + escHtml(lt('sell')) + ' +' + it.refund + 'G</button>' : '') +
        '</div></div>';
    });
    html += '</div>';
    body.innerHTML = html;
  } else if (loftPanel === 'design') {
    const des = d.design || {};
    const tabs = [
      { id: 'floor', label: '🪵 ' + lt('floor'), list: des.floors || [], activeId: des.floorPattern, colorKind: 'floorColor', activeColor: des.floorColor },
      { id: 'wall', label: '🧱 ' + lt('wall'), list: des.walls || [], activeId: des.wallPattern, colorKind: 'wallColor', activeColor: des.wallColor },
      { id: 'winDecor', label: '🪟 ' + lt('winDecor'), list: des.winDecors || [], activeId: des.windowDecor, colorKind: 'curtainColor', activeColor: des.curtainColor }
    ];
    const cur = tabs.find(t => t.id === loftDesignTab) || tabs[0];
    let html = '<div class="loft-subtabs">';
    tabs.forEach(t => {
      html += '<button type="button" class="loft-chip ' + (cur.id === t.id ? 'active' : '') + '" onclick="loftDesignTab=\'' + t.id + '\';renderLoftView()">' + escHtml(t.label) + '</button>';
    });
    html += '</div>';

    const palette = (d.outfitPalette && d.outfitPalette.length) ? d.outfitPalette : ['#d8c4a4','#8b5a3c','#2c3648','#3c5a46','#6d4534','#c8b89a','#f1f5f9','#1e293b'];
    html += '<div class="loft-swatches">';
    palette.forEach(hex => {
      const on = (cur.activeColor || '').toLowerCase() === hex.toLowerCase();
      html += '<button type="button" class="loft-swatch ' + (on ? 'active' : '') + '" style="background:' + hex + '" onclick="sendMinigameAction({action:\'loft_design_apply\',kind:\'' + cur.colorKind + '\',color:\'' + hex + '\'})"></button>';
    });
    html += '</div><div class="loft-list">';
    cur.list.forEach(s => {
      const active = cur.activeId === s.id;
      const canBuy = s.owned || s.price === 0 || (d.gold || 0) >= s.price;
      const sid = escHtml(s.id).replace(/'/g, '&#39;');
      const badge = active ? lt('equipped') : (s.owned || s.price === 0 ? lt('free') : ('🪙 ' + s.price + 'G'));
      html += '<div class="loft-item-card' + (active ? ' active' : '') + '">' +
        '<div class="loft-item-head"><span>' + escHtml(s.name) + '</span><span class="loft-item-badge">' + escHtml(badge) + '</span></div>' +
        '<button type="button" class="loft-btn ' + (active ? '' : 'loft-btn-primary') + '" ' + (canBuy ? '' : 'disabled') + ' onclick="sendMinigameAction({action:\'loft_design_apply\',kind:\'' + cur.id + '\',id:\'' + sid + '\'})">' +
        escHtml(active ? lt('equipped') : (s.owned || s.price === 0 ? lt('apply') : (lt('buy') + ' ' + s.price + 'G'))) + '</button></div>';
    });
    html += '</div>';
    body.innerHTML = html;
  } else if (loftPanel === 'shop') {
    const tabs = d.shopTabs || [];
    let html = '<div class="loft-subtabs loft-subtabs-scroll">';
    tabs.forEach(t => {
      html += '<button type="button" class="loft-chip ' + (loftShopTab === t.idx ? 'active' : '') + '" onclick="loftShopTab=' + t.idx + ';renderLoftView()">' + escHtml(t.label) + '</button>';
    });
    html += '</div><div class="loft-list">';
    const items = (d.shop || []).filter(it => loftShopTab === 0 || it.tab === loftShopTab);
    items.forEach(it => {
      const canBuy = (d.gold || 0) >= it.price;
      const id = escHtml(it.id).replace(/'/g, '&#39;');
      html += '<div class="loft-item-card">' +
        '<div class="loft-item-row">' +
          '<div class="loft-icon-wrap"><img class="loft-icon-img" src="' + loftIconUrl(it.id) + '" alt=""></div>' +
          '<div class="loft-item-info">' +
            '<div class="loft-item-head"><span>' + escHtml(it.name) + '</span><span class="loft-item-badge">🪙 ' + it.price + 'G</span></div>' +
            (it.desc ? '<div class="loft-item-desc">' + escHtml(it.desc) + '</div>' : '') +
          '</div>' +
        '</div>' +
        '<div class="loft-item-acts"><button type="button" class="loft-btn loft-btn-primary" ' + (canBuy ? '' : 'disabled') + ' onclick="sendMinigameAction({action:\'loft_shop_buy\',id:\'' + id + '\'})">' +
        escHtml(lt('buy')) + (it.owned > 0 ? ' (' + it.owned + ')' : '') + '</button></div></div>';
    });
    html += '</div>';
    body.innerHTML = html;
  } else if (loftPanel === 'avatar') {
    const av = d.avatar || {};
    const cat = d.avatarCatalog || [];
    const pal = (d.outfitPalette && d.outfitPalette.length) ? d.outfitPalette : ['#283246','#dc2626','#16a34a','#2563eb','#9333ea','#d97706','#f8fafc','#111827'];
    const skinPal = ['#fde0c8','#f5cfa8','#e4b082','#c4885a','#965e38','#653a20'];
    const hairPal = ['#1c1917','#442b1c','#7c4a21','#d97706','#b91c1c','#e2e8f0','#2563eb','#9333ea','#16a34a','#ec4899'];
    const tabs = [
      { key: 'hair', field: 'hairStyle', color: 'hairColor', swatches: hairPal, fromCat: true },
      { key: 'outfit', field: 'outfitStyle', color: 'outfitColor', swatches: pal, fromCat: true },
      { key: 'eye', field: 'eyeStyle', color: null, swatches: [], fromCat: true },
      { key: 'shoe', field: 'shoeStyle', color: 'shoeColor', swatches: pal, fromCat: true },
      { key: 'body', field: 'bodyType', color: 'skinColor', swatches: skinPal, list: ['male','female'] },
      { key: 'mouth', field: 'mouthStyle', color: null, swatches: [], list: ['calm','smile','happy','smirk','surprised'] },
      { key: 'pants', field: 'pantsStyle', color: 'pantsColor', swatches: pal, list: ['jeans','shorts','skirt','cargo','none'] },
      { key: 'accessory', field: 'accessoryStyle', color: 'accessoryColor', swatches: pal, list: ['none','glasses','headset','cap'] }
    ];
    let html = '<div class="loft-subtabs loft-subtabs-scroll">';
    tabs.forEach(t => {
      html += '<button type="button" class="loft-chip ' + (loftAvatarTab === t.key ? 'active' : '') + '" onclick="loftAvatarTab=\'' + t.key + '\';renderLoftView()">' + escHtml(lt(t.key)) + '</button>';
    });
    html += '</div>';
    const cur = tabs.find(t => t.key === loftAvatarTab) || tabs[0];
    if (cur.color && cur.swatches.length) {
      html += '<div class="loft-swatches">';
      cur.swatches.forEach(hex => {
        const on = (av[cur.color] || '').toLowerCase() === hex.toLowerCase();
        html += '<button type="button" class="loft-swatch ' + (on ? 'active' : '') + '" style="background:' + hex + '" onclick="sendMinigameAction({action:\'loft_avatar_set\',field:\'' + cur.color + '\',value:\'' + hex + '\'})"></button>';
      });
      html += '</div>';
    }
    if (cur.fromCat) {
      const opts = cat.filter(o => o.category === cur.key);
      html += '<div class="loft-list">';
      opts.forEach(o => {
        const active = av[cur.field] === o.id;
        const canUse = o.owned || o.price === 0 || (d.gold || 0) >= o.price;
        const oid = escHtml(o.id).replace(/'/g, '&#39;');
        const badge = active ? lt('equipped') : (o.owned || o.price === 0 ? lt('free') : ('🪙 ' + o.price + 'G'));
        html += '<div class="loft-item-card' + (active ? ' active' : '') + '">' +
          '<div class="loft-item-head"><span>' + escHtml(o.name) + '</span><span class="loft-item-badge">' + escHtml(badge) + '</span></div>' +
          '<button type="button" class="loft-btn ' + (active ? '' : 'loft-btn-primary') + '" ' + (canUse ? '' : 'disabled') + ' onclick="sendMinigameAction({action:\'loft_avatar_set\',field:\'' + cur.field + '\',value:\'' + oid + '\'})">' +
          escHtml(active ? lt('equipped') : (o.owned || o.price === 0 ? lt('equip') : (lt('buy') + ' ' + o.price + 'G'))) + '</button></div>';
      });
      html += '</div>';
    } else {
      html += '<div class="loft-subtabs">';
      (cur.list || []).forEach(v => {
        const on = av[cur.field] === v;
        html += '<button type="button" class="loft-chip ' + (on ? 'active' : '') + '" onclick="sendMinigameAction({action:\'loft_avatar_set\',field:\'' + cur.field + '\',value:\'' + v + '\'})">' + escHtml(v) + '</button>';
      });
      html += '</div>';
    }
    body.innerHTML = html;
  } else if (loftPanel === 'wheel') {
    const spinning = d.wheelPhase === 'spinning' || d.wheelPhase === 'requesting';
    const ready = !!d.wheelReady && !spinning;
    const sec = d.wheelResetSec || 0;
    const h = Math.floor(sec / 3600), m = Math.floor((sec % 3600) / 60);
    let msg = d.wheelError || '';
    if (!msg && d.wheelReward) {
      msg = '🎁 ' + (d.wheelReward.amount ? ('+' + d.wheelReward.amount + ' ' + (d.wheelReward.kind || 'Gold')) : (d.wheelReward.rewardId || 'Reward'));
    }
    body.innerHTML = '<div class="loft-wheel-wrap">' +
      '<div class="loft-wheel-disc ' + (spinning ? 'spinning' : '') + '"></div>' +
      '<div style="display:flex;flex-direction:column;gap:10px;max-width:280px;flex:1">' +
        '<div style="font-weight:800;font-size:1.05rem">🔥 ' + escHtml(lt('streak')) + ': ' + (d.wheelStreak || 0) + '</div>' +
        (msg ? '<div style="color:#fde68a;font-weight:700">' + escHtml(msg) + '</div>' : '') +
        (ready
          ? '<button type="button" class="loft-btn loft-btn-gold" style="padding:14px;font-size:1rem" onclick="sendMinigameAction({action:\'loft_spin_wheel\'})">🎡 ' + escHtml(lt('spin')) + '</button>'
          : '<div style="color:#94a3b8;font-size:0.9rem">' + escHtml(spinning ? lt('spinning') : (d.online ? (lt('nextSpin') + ' ' + h + 'h ' + m + 'm') : lt('offlineWheel'))) + '</div>') +
      '</div></div>';
  } else if (loftPanel === 'settings') {
    body.innerHTML = '<div class="loft-center-card">' +
      '<div style="font-weight:800;font-size:1rem">💡 ' + escHtml(lt('roomLight')) + '</div>' +
      '<button type="button" class="loft-btn ' + (d.roomLightOn ? 'loft-btn-primary' : '') + '" style="flex:0;min-width:260px;padding:12px" onclick="sendMinigameAction({action:\'loft_toggle_light\'})">' +
        escHtml(d.roomLightOn ? lt('lightOn') : lt('lightOff')) + '</button>' +
      '<button type="button" class="loft-btn" style="flex:0;min-width:260px;padding:12px" onclick="setMinigameMinimized(true)">⚙ ' + escHtml(lt('openSmartglass')) + '</button>' +
      '</div>';
  } else if (loftPanel === 'feedback') {
    const existingText = (document.getElementById('loftFbText') || {}).value || '';
    const cats = ['fbBug', 'fbIdea', 'fbPraise', 'fbOther'];
    let html = '<div class="loft-subtabs">';
    cats.forEach((ck, i) => {
      html += '<button type="button" class="loft-chip ' + (loftFbCat === i ? 'active' : '') + '" onclick="loftFbCat=' + i + ';renderLoftView()">' + escHtml(lt(ck)) + '</button>';
    });
    html += '</div>' +
      '<textarea id="loftFbText" class="loft-textarea" placeholder="' + escHtml(lt('fbPlaceholder')) + '">' + escHtml(existingText) + '</textarea>' +
      (d.feedbackStatus ? '<div style="font-size:0.85rem;color:' + (d.feedbackError ? '#f87171' : '#4ade80') + '">' + escHtml(d.feedbackStatus) + '</div>' : '') +
      '<button type="button" class="loft-btn loft-btn-primary" style="flex:0;padding:12px" ' + (d.feedbackPending ? 'disabled' : '') + ' onclick="submitLoftFeedback()">' + escHtml(lt('send')) + '</button>';
    if (!document.getElementById('loftFbText') || document.activeElement !== document.getElementById('loftFbText')) {
      body.innerHTML = html;
    }
  } else if (loftPanel === 'support') {
    body.innerHTML = '<div class="loft-center-card">' +
      '<div style="font-size:2.4rem">💖</div>' +
      '<div style="max-width:460px;line-height:1.4;color:#e2e8f0">' + escHtml(lt('supportMsg')) + '</div>' +
      '<button type="button" class="loft-btn loft-btn-gold" style="flex:0;min-width:260px;padding:13px;font-size:0.95rem" onclick="sendMinigameAction({action:\'loft_open_support_url\'})">' + escHtml(lt('supportBtn')) + '</button>' +
      '</div>';
  } else if (loftPanel === 'leave') {
    body.innerHTML = '<div class="loft-center-card">' +
      '<div style="font-size:2.4rem">🚪</div>' +
      '<div style="font-size:1.05rem;font-weight:800">' + escHtml(lt('leaveQ')) + '</div>' +
      '<div style="display:flex;gap:12px;width:100%;max-width:340px">' +
        '<button type="button" class="loft-btn" style="padding:13px" onclick="openLoftPanel(\'hub\')">' + escHtml(lt('stay')) + '</button>' +
        '<button type="button" class="loft-btn loft-btn-danger" style="padding:13px" onclick="sendMinigameAction({action:\'loft_leave\'})">' + escHtml(lt('leaveYes')) + '</button>' +
      '</div></div>';
  }
}

function submitLoftFeedback() {
  const el = document.getElementById('loftFbText');
  if (!el || !el.value.trim()) return;
  sendMinigameAction({ action: 'loft_send_feedback', category: loftFbCat, message: el.value.trim() });
  el.value = '';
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
  if (document.hidden || (document.body && document.body.classList.contains('dual-asleep'))) {
    mgPollTimer = setTimeout(pollMinigameState, 1500);
    return;
  }
  fetch('/api/minigame')
    .then(r => r.ok ? r.json() : null)
    .then(data => {
      if (!data) return;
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
      } else if (mode === 'loft') {
        const raw = JSON.stringify(data);
        if (raw !== mgLastJson) {
          mgLastJson = raw;
          renderLoftCompanion(data);
        }
        mgPollTimer = setTimeout(pollMinigameState, 400);
      } else {
        mgLastJson = '';
        mgPollTimer = setTimeout(pollMinigameState, 1500);
      }
    })
    .catch(() => {
      mgPollTimer = setTimeout(pollMinigameState, 2000);
    });
}
setTimeout(pollMinigameState, 800);
