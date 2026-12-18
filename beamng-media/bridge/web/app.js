// MediaDeck — espelho do celular: mesmo contrato REST do mod BeamNG.
(function () {
  'use strict';
  var lastCommandId = 0;

  function $(id) { return document.getElementById(id); }
  function fmt(ms) {
    if (!ms || ms < 0) return '0:00';
    var s = Math.floor(ms / 1000), m = Math.floor(s / 60), r = s % 60;
    return m + ':' + (r < 10 ? '0' : '') + r;
  }

  async function refreshVehicle() {
    try {
      var res = await fetch('/api/vehicle');
      var v = await res.json();
      $('veh-speed').textContent = Math.round(v.speedKmh || 0);
      $('veh-map').textContent = v.mapName || 'BeamNG';
      var fresh = v.updatedAt && (Date.now() - v.updatedAt < 4000);
      var live = $('veh-live');
      live.textContent = fresh ? 'ao vivo' : 'aguardando jogo';
      live.className = 'live' + (fresh ? ' on' : '');
    } catch (e) {}
  }

  async function refresh() {
    try {
      var res = await fetch('/api/state');
      var data = await res.json();
      $('status').textContent = 'Bridge online v' + data.bridge.version +
        ' · origem: ' + (data.source === 'device' ? 'dispositivo emulado' : 'mock local');
      var p = data.player;
      $('title').textContent = p.title || 'Sem faixa';
      $('artist').textContent = p.artist || '—';
      $('art').textContent = p.playing ? '🎵' : '♪';
      $('seek').max = p.durationMs || 0;
      if (document.activeElement !== $('seek')) $('seek').value = p.positionMs || 0;
      $('pos').textContent = fmt(p.positionMs);
      $('dur').textContent = fmt(p.durationMs);
      $('play').textContent = p.playing ? '⏸' : '▶';
      if (document.activeElement !== $('vol')) $('vol').value = p.volume;
      $('vol-label').textContent = p.volume + '%';
      var pd = $('pill-device');
      var kind = data.device.kind || 'none';
      pd.textContent = kind === 'real' ? 'celular real'
        : kind === 'emulated' ? 'emulador' : 'sem dispositivo';
      pd.className = 'pill' + (kind === 'real' ? ' on real' : kind === 'emulated' ? ' on' : '');
      $('pill-aa').style.opacity = data.androidAuto.dhuRunning ? '1' : '0.55';
      $('pill-aa').textContent = data.androidAuto.dhuRunning ? 'Android Auto ativo' : 'Android Auto';
      var list = $('tracks');
      list.innerHTML = '';
      (data.tracks || []).forEach(function (t) {
        var li = document.createElement('li');
        if (t.id === p.trackId) li.className = 'active';
        var a = document.createElement('span'); a.textContent = t.title;
        var b = document.createElement('span'); b.className = 'dur'; b.textContent = fmt(t.durationMs);
        li.appendChild(a); li.appendChild(b);
        li.onclick = function () { cmd('select', { trackId: t.id }); };
        list.appendChild(li);
      });
      // Fila de comandos lida apenas quando há dispositivo real conectado;
      // sem dispositivo o bridge já aplica no mock.
      if (data.device.connected) drainCommands();
    } catch (e) {
      $('status').textContent = 'Bridge offline — inicie com: node beamng-media/bridge/server.js';
    }
  }

  async function drainCommands() {
    try {
      var res = await fetch('/api/commands?after=' + lastCommandId);
      var data = await res.json();
      (data.commands || []).forEach(function (c) {
        lastCommandId = Math.max(lastCommandId, c.id);
        // Repassa ao app do emulador via evento (o app também faz polling).
      });
    } catch (e) {}
  }

  async function cmd(action, args) {
    await fetch('/api/command', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(Object.assign({ action: action }, args || {}))
    });
    refresh();
  }

  $('play').onclick = function () { cmd('toggle'); };
  $('prev').onclick = function () { cmd('previous'); };
  $('next').onclick = function () { cmd('next'); };
  $('seek').onchange = function () { cmd('seek', { positionMs: parseInt(this.value, 10) || 0 }); };
  $('vol').onchange = function () { cmd('volume', { volume: parseInt(this.value, 10) || 0 }); };
  $('btn-emulator').onclick = function () {
    fetch('/api/emulator/start', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: '{}' })
      .then(function (r) { return r.json(); })
      .then(function (d) { $('status').textContent = d.ok ? 'Emulador iniciando (Android 13, 4 GB)…' : 'Erro: ' + (d.error || ''); });
  };
  // Android Auto direto do celular real (ou emulador, como fallback).
  $('btn-aa').onclick = function () {
    fetch('/api/android-auto/start', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: '{}' })
      .then(function (r) { return r.json(); })
      .then(function (d) {
        $('status').textContent = d.ok
          ? 'Android Auto: ' + (d.device || 'dispositivo') + ' — abra o app e conecte ao PC'
          : 'Erro: ' + (d.error || '');
      });
  };
  $('btn-app').onclick = function () {
    fetch('/api/device/app', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: '{}' })
      .then(function (r) { return r.json(); })
      .then(function (d) { $('status').textContent = d.ok ? 'App MediaDeck aberto no aparelho' : 'Erro: ' + (d.error || ''); });
  };
  $('btn-connect').onclick = function () {
    var address = $('wifi').value.trim();
    fetch('/api/device/connect', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ address: address })
    })
      .then(function (r) { return r.json(); })
      .then(function (d) {
        $('status').textContent = d.ok
          ? 'Celular conectado: ' + (d.device ? d.device.name : address)
          : 'Erro: ' + (d.error || '');
      });
  };

  refresh();
  refreshVehicle();
  setInterval(refresh, 1200);
  setInterval(refreshVehicle, 700);
})();
