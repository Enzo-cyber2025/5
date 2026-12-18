#!/usr/bin/env node
// MediaDeck Bridge — software de apoio do mod para BeamNG.drive.
//
// Faz a ponte entre:
//   • o mod do BeamNG (UI "celular" no canto da tela)  → REST http://127.0.0.1:8377
//   • o app MediaDeck no dispositivo emulado (Android 13, 4 GB de RAM)
//     que usa o túnel adb reverse para falar com este servidor;
//   • o Android Auto REAL, via Desktop Head Unit (DHU) do Google.
//
// Uso: node server.js   (ou npm start)
// Env: BEAMNG_MEDIA_PORT (8377), AA_DHU_DIR, AA_DHU_URL, BEAMNG_MEDIA_AVD
'use strict';

const http = require('http');
const fs = require('fs');
const path = require('path');
const { URL } = require('url');
const store = require('./lib/state');
const emulator = require('./lib/emulator');
const device = require('./lib/device');
const androidAuto = require('./lib/androidauto');

const PORT = parseInt(process.env.BEAMNG_MEDIA_PORT || '8377', 10);
const WEB_DIR = path.join(__dirname, 'web');
// Bundle embutido (gerado por tools/gen-webbundle.js) — usado no .exe,
// onde a pasta web não existe como arquivo solto.
let webBundle = {};
try { webBundle = require('./lib/webbundle'); } catch (e) { webBundle = {}; }
const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'application/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.json': 'application/json; charset=utf-8'
};

function json(res, code, obj) {
  const body = JSON.stringify(obj);
  res.writeHead(code, {
    'Content-Type': 'application/json; charset=utf-8',
    'Access-Control-Allow-Origin': '*',
    'Access-Control-Allow-Methods': 'GET,POST,OPTIONS',
    'Access-Control-Allow-Headers': 'Content-Type',
    'Cache-Control': 'no-store'
  });
  res.end(body);
}

function readBody(req) {
  return new Promise((resolve) => {
    let data = '';
    req.on('data', (d) => {
      data += d;
      if (data.length > 65536) { req.destroy(); resolve(null); }
    });
    req.on('end', () => {
      try { resolve(data ? JSON.parse(data) : {}); }
      catch (e) { resolve(null); }
    });
    req.on('error', () => resolve(null));
  });
}

function serveStatic(req, res, pathname) {
  let file = pathname === '/' ? '/index.html' : pathname;
  const full = path.normalize(path.join(WEB_DIR, file));
  if (!full.startsWith(WEB_DIR)) { res.writeHead(403); res.end(); return; }
  fs.readFile(full, (err, buf) => {
    if (err && webBundle[file] != null) buf = Buffer.from(webBundle[file], 'utf8');
    if (err && buf == null) {
      res.writeHead(404, { 'Content-Type': 'text/plain' });
      res.end('not found');
      return;
    }
    res.writeHead(200, {
      'Content-Type': MIME[path.extname(full)] || 'application/octet-stream',
      'Access-Control-Allow-Origin': '*'
    });
    res.end(buf);
  });
}

const server = http.createServer(async (req, res) => {
  const u = new URL(req.url, `http://127.0.0.1:${PORT}`);
  const p = u.pathname;

  if (req.method === 'OPTIONS') { json(res, 204, {}); return; }

  try {
    // ---- estado agregado (usado pelo mod BeamNG e pela web) ----
    if (p === '/api/health' && req.method === 'GET') {
      json(res, 200, { ok: true, version: store.VERSION, uptimeMs: Date.now() - store.state.bridge.startedAt });
      return;
    }

    if (p === '/api/state' && req.method === 'GET') {
      const snap = store.snapshot();
      snap.emulator = store.state.emulator;
      json(res, 200, snap);
      return;
    }

    if (p === '/api/tracks' && req.method === 'GET') {
      json(res, 200, { tracks: store.state.tracks });
      return;
    }

    // ---- veículo do BeamNG: velocidade/posição → Android Auto ----
    if (p === '/api/vehicle' && req.method === 'GET') {
      json(res, 200, store.state.vehicle);
      return;
    }

    // ---- comandos: mod/web → fila → app Android (ou mock) ----
    if (p === '/api/command' && req.method === 'POST') {
      const body = await readBody(req);
      if (!body || !body.action) { json(res, 400, { ok: false, error: 'action obrigatória' }); return; }
      const known = ['play', 'pause', 'toggle', 'stop', 'next', 'previous', 'seek', 'select', 'volume'];
      if (!known.includes(body.action)) {
        json(res, 400, { ok: false, error: `ação desconhecida: ${body.action}` });
        return;
      }
      const cmd = store.pushCommand(body.action, body.args || {});
      // Sem dispositivo conectado, o mock executa na hora (demo sem emulador).
      if (!store.state.device.connected) {
        store.applyMockCommand(body.action, body.args || {});
      }
      json(res, 200, { ok: true, queued: cmd });
      return;
    }

    if (p === '/api/commands' && req.method === 'GET') {
      const after = parseInt(u.searchParams.get('after') || '0', 10);
      json(res, 200, { commands: store.commandsAfter(after), serverTime: Date.now() });
      return;
    }

    // ---- eventos: app Android → estado ----
    if (p === '/api/events' && req.method === 'POST') {
      const body = await readBody(req);
      if (!body || !body.type) { json(res, 400, { ok: false, error: 'type obrigatório' }); return; }
      store.logEvent(body.type, body);
      if (body.type === 'player' && body.player) {
        store.state.source = 'device';
        Object.assign(store.state.player, body.player);
      } else if (body.type === 'vehicle' && body.vehicle) {
        // Velocidade/posição vinda do mod BeamNG — repassada ao Android Auto.
        const v = body.vehicle;
        const trail = Array.isArray(v.trail) ? v.trail.slice(-80) : store.state.vehicle.trail;
        store.state.vehicle = Object.assign({}, store.state.vehicle, {
          speedKmh: typeof v.speedKmh === 'number' ? v.speedKmh : 0,
          x: typeof v.x === 'number' ? v.x : 0,
          y: typeof v.y === 'number' ? v.y : 0,
          z: typeof v.z === 'number' ? v.z : 0,
          heading: typeof v.heading === 'number' ? v.heading : 0,
          mapName: v.mapName || 'BeamNG',
          trail,
          updatedAt: Date.now()
        });
      } else if (body.type === 'tracks' && Array.isArray(body.tracks)) {
        store.state.tracks = body.tracks;
      } else if (body.type === 'device' && body.device) {
        // O aparelho (celular real ou emulador) reporta a própria presença;
        // o refresh via adb não pode apagar isso imediatamente — o evento
        // vale por ~15 s (ver lib/device.js).
        const d = body.device;
        store.state.device = Object.assign({}, store.state.device, d, {
          connected: true,
          name: d.name ||
            ((d.kind === 'real' ? 'Celular real' : 'Emulador') +
              (d.model ? ' ' + d.model : '') +
              (d.apiLevel ? ` (Android ${d.apiLevel})` : '')),
          _lastEventAt: Date.now()
        });
      } else if (body.type === 'androidAuto' && body.androidAuto) {
        Object.assign(store.state.androidAuto, body.androidAuto);
      }
      json(res, 200, { ok: true });
      return;
    }

    // ---- dispositivo ativo: celular real (preferido) ou emulador ----
    if (p === '/api/device' && req.method === 'GET') {
      json(res, 200, await device.refresh());
      return;
    }
    if (p === '/api/device/connect' && req.method === 'POST') {
      const body = await readBody(req);
      json(res, 200, await device.connect(body && body.address));
      return;
    }
    if (p === '/api/device/disconnect' && req.method === 'POST') {
      json(res, 200, await device.disconnect());
      return;
    }
    if (p === '/api/device/app' && req.method === 'POST') {
      json(res, 200, await device.startApp());
      return;
    }

    // ---- emulador (Android 13, 4 GB) — fallback quando não há celular real ----
    if (p === '/api/emulator' && req.method === 'GET') {
      json(res, 200, await emulator.refresh());
      return;
    }
    if (p === '/api/emulator/start' && req.method === 'POST') {
      json(res, 200, await emulator.start());
      return;
    }
    if (p === '/api/emulator/stop' && req.method === 'POST') {
      json(res, 200, await emulator.stop());
      return;
    }
    if (p === '/api/emulator/install' && req.method === 'POST') {
      const body = await readBody(req);
      const apk = (body && body.apk) || path.join(__dirname, '..', 'dist', 'MediaDeck.apk');
      json(res, 200, await device.installApk(apk));
      return;
    }

    // ---- Android Auto real (Desktop Head Unit) ----
    if (p === '/api/android-auto' && req.method === 'GET') {
      json(res, 200, androidAuto.refresh());
      return;
    }
    if (p === '/api/android-auto/install' && req.method === 'POST') {
      json(res, 200, await androidAuto.install());
      return;
    }
    if (p === '/api/android-auto/start' && req.method === 'POST') {
      json(res, 200, await androidAuto.start());
      return;
    }
    if (p === '/api/android-auto/stop' && req.method === 'POST') {
      json(res, 200, await androidAuto.stop());
      return;
    }

    // ---- eventos de log/diagnóstico ----
    if (p === '/api/log' && req.method === 'GET') {
      json(res, 200, { events: store.getEvents() });
      return;
    }

    // ---- web (espelho do celular no navegador) ----
    if (req.method === 'GET') { serveStatic(req, res, p); return; }

    json(res, 404, { ok: false, error: 'rota não encontrada' });
  } catch (e) {
    json(res, 500, { ok: false, error: String(e && e.message || e) });
  }
});

// Descobre aparelhos (celular real > emulador) em segundo plano.
setInterval(() => {
  device.refresh().catch(() => {});
  emulator.refresh().catch(() => {});
}, 5000);
device.refresh().catch(() => {});
emulator.refresh().catch(() => {});
androidAuto.refresh();

server.listen(PORT, '0.0.0.0', () => {
  log(`[MediaDeck] bridge em http://127.0.0.1:${PORT} (web: / , API: /api/*)`);
  // No .exe (subsystem GUI, sem terminal) a UI é o navegador: abre sozinho.
  // BEAMNG_MEDIA_NO_OPEN=1 desliga (testes/CI/servidor em background).
  if (!process.env.BEAMNG_MEDIA_NO_OPEN) openBrowser();
});

// Logs tolerantes: em modo GUI não há stdout e um EPIPE não pode derrubar
// o servidor.
function log(msg) {
  try { console.log(msg); } catch (e) { /* sem console */ }
}

function openBrowser() {
  const url = `http://127.0.0.1:${PORT}`;
  try {
    const { spawn } = require('child_process');
    let cmd, args;
    if (process.platform === 'win32') {
      cmd = 'cmd'; args = ['/c', 'start', '', url];
    } else if (process.platform === 'darwin') {
      cmd = 'open'; args = [url];
    } else {
      cmd = 'xdg-open'; args = [url];
    }
    const child = spawn(cmd, args, { detached: true, stdio: 'ignore' });
    child.unref();
  } catch (e) { /* sem navegador — a UI continua em / */ }
}

server.on('error', (e) => {
  if (e.code === 'EADDRINUSE') {
    log(`[MediaDeck] porta ${PORT} em uso — encerre o processo anterior ou defina BEAMNG_MEDIA_PORT.`);
    process.exit(1);
  }
  throw e;
});
