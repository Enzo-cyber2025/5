// Estado compartilhado do bridge + "player espelho" local.
// Quando o app MediaDeck (emulador) conecta, ele assume o estado do player;
// enquanto isso o mock mantém o mod BeamNG vivo para demonstração.
'use strict';

const VERSION = '1.0.0';
const startedAt = Date.now();

// Faixas de demonstração usadas pelo mock (e como fallback do app Android).
const DEMO_TRACKS = [
  { id: 'demo-1', title: 'Arranque', artist: 'MediaDeck Demo', durationMs: 9000 },
  { id: 'demo-2', title: 'Curva', artist: 'MediaDeck Demo', durationMs: 12000 },
  { id: 'demo-3', title: 'Reta', artist: 'MediaDeck Demo', durationMs: 8000 },
  { id: 'demo-4', title: 'Box', artist: 'MediaDeck Demo', durationMs: 10000 },
  { id: 'demo-5', title: 'Bandeirada', artist: 'MediaDeck Demo', durationMs: 7000 }
];

const state = {
  bridge: { version: VERSION, startedAt },
  // Origem do estado do player: 'mock' (local) ou 'device' (app no emulador).
  source: 'mock',
  player: {
    playing: false,
    title: DEMO_TRACKS[0].title,
    artist: DEMO_TRACKS[0].artist,
    trackId: DEMO_TRACKS[0].id,
    positionMs: 0,
    durationMs: DEMO_TRACKS[0].durationMs,
    volume: 80
  },
  tracks: DEMO_TRACKS.slice(),
  device: {
    // 'real' = celular físico (ADB USB/Wi-Fi) · 'emulated' = AVD · 'none' = demo
    kind: 'none',
    connected: false,
    serial: null,
    model: null,
    apiLevel: null,
    name: 'Nenhum dispositivo (modo demo)',
    battery: null,
    address: null,
    usb: false
  },
  // Estado do veículo no BeamNG — informado ao Android Auto (velocidade!)
  vehicle: {
    speedKmh: 0,
    x: 0,
    y: 0,
    z: 0,
    heading: 0,
    mapName: 'BeamNG',
    trail: [],
    updatedAt: 0
  },
  androidAuto: {
    dhuInstalled: false,
    dhuRunning: false,
    dhuPath: null,
    appInstalled: false,
    status: 'aguardando DHU do Android Auto'
  },
  emulator: {
    available: false,
    adb: false,
    emulatorBin: false,
    avdCreated: false,
    running: false,
    serial: null,
    bootCompleted: false
  }
};

// Fila de comandos enviados pelo mod (ou pela web) e lidos pelo app Android.
let nextCommandId = 1;
const commandQueue = [];
const eventLog = [];

function pushCommand(action, args) {
  const cmd = { id: nextCommandId++, action, args: args || {}, ts: Date.now() };
  commandQueue.push(cmd);
  if (commandQueue.length > 200) commandQueue.shift();
  return cmd;
}

function commandsAfter(id) {
  return commandQueue.filter((c) => c.id > id);
}

function logEvent(type, payload) {
  eventLog.push({ ts: Date.now(), type, payload });
  if (eventLog.length > 100) eventLog.shift();
}

// Mock: avança a posição da faixa enquanto "tocando".
function tickMock() {
  if (state.source !== 'mock' || !state.player.playing) return;
  const now = Date.now();
  if (!tickMock.last) tickMock.last = now;
  const delta = now - tickMock.last;
  tickMock.last = now;
  state.player.positionMs += delta;
  if (state.player.positionMs >= state.player.durationMs) {
    state.player.positionMs = 0;
    advanceMock(1);
  }
}

function trackIndex(id) {
  return state.tracks.findIndex((t) => t.id === id);
}

function advanceMock(dir) {
  const i = trackIndex(state.player.trackId);
  const n = state.tracks.length;
  if (n === 0) return;
  const next = state.tracks[(Math.max(i, 0) + dir + n) % n];
  state.player.trackId = next.id;
  state.player.title = next.title;
  state.player.artist = next.artist;
  state.player.durationMs = next.durationMs;
  state.player.positionMs = 0;
}

// Aplica um comando ao mock (usado quando não há dispositivo conectado).
function applyMockCommand(action, args) {
  const p = state.player;
  switch (action) {
    case 'play': p.playing = true; break;
    case 'pause': p.playing = false; break;
    case 'toggle': p.playing = !p.playing; break;
    case 'stop': p.playing = false; p.positionMs = 0; break;
    case 'next': advanceMock(1); break;
    case 'previous': advanceMock(-1); break;
    case 'seek':
      if (args && typeof args.positionMs === 'number') {
        p.positionMs = Math.max(0, Math.min(args.positionMs, p.durationMs));
      }
      break;
    case 'select': {
      const t = state.tracks.find((x) => x.id === (args && args.trackId));
      if (t) {
        p.trackId = t.id; p.title = t.title; p.artist = t.artist;
        p.durationMs = t.durationMs; p.positionMs = 0; p.playing = true;
      }
      break;
    }
    case 'volume':
      if (args && typeof args.volume === 'number') {
        p.volume = Math.max(0, Math.min(100, args.volume));
      }
      break;
    default: return false;
  }
  return true;
}

function snapshot() {
  return JSON.parse(JSON.stringify(state));
}

setInterval(tickMock, 500);

function getEvents() {
  return eventLog.slice();
}

module.exports = {
  VERSION,
  state,
  snapshot,
  pushCommand,
  commandsAfter,
  logEvent,
  getEvents,
  applyMockCommand,
  DEMO_TRACKS
};
