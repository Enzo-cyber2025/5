// Gerencia APENAS o emulador (AVD BeamNGMedia13 — Android 13, 4 GB de RAM).
// O dispositivo ativo (celular real > emulador) é cuidado por lib/device.js;
// este módulo cria/inicia/para o AVD e reporta seu status em state.emulator.
'use strict';

const { spawn } = require('child_process');
const fs = require('fs');
const path = require('path');
const os = require('os');
const adb = require('./adb');
const device = require('./device');
const store = require('./state');

const AVD_NAME = process.env.BEAMNG_MEDIA_AVD || 'BeamNGMedia13';

let emulatorProc = null;
let bootWatcher = null;

function avdConfigPath() {
  return path.join(os.homedir(), '.android', 'avd', `${AVD_NAME}.avd`, 'config.ini');
}

function avdExists() {
  return fs.existsSync(path.join(os.homedir(), '.android', 'avd', `${AVD_NAME}.avd`));
}

// Cria o AVD com 4 GB de RAM, Android 13 e GPU por software (funciona em CI).
async function ensureAvd() {
  const d = adb.detect();
  if (!d.avdmanager || !d.emulator) {
    return { ok: false, error: 'sdkmanager/avdmanager/emulator não encontrados no SDK' };
  }
  if (avdExists()) {
    applyAvdConfig();
    return { ok: true, created: false };
  }
  const create = await adb.run(d.avdmanager, [
    'create', 'avd', '-n', AVD_NAME,
    '-k', 'system-images;android-33;google_apis;x86_64',
    '-d', 'pixel_5', '--force'
  ], { timeoutMs: 120000 });
  if (create.code !== 0) {
    return { ok: false, error: 'falha ao criar AVD (instale a system image android-33): ' + create.stderr.slice(-400) };
  }
  applyAvdConfig();
  return { ok: true, created: true };
}

// Ajustes do AVD: 4 GB de RAM, Android 13, sem aceleração obrigatória.
function applyAvdConfig() {
  const cfg = avdConfigPath();
  if (!fs.existsSync(cfg)) return;
  const wanted = {
    'hw.ramSize': '4096',
    'hw.keyboard': 'yes',
    'disk.dataPartition.size': '6G',
    'sdcard.size': '512M',
    'tag.id': 'google_apis',
    'image.sysdir.1': 'system-images/android-33/google_apis/x86_64/'
  };
  let text = '';
  try { text = fs.readFileSync(cfg, 'utf8'); } catch (e) { return; }
  const lines = text.split('\n').filter(Boolean);
  const out = [];
  const seen = new Set();
  for (const line of lines) {
    const i = line.indexOf('=');
    const key = i > 0 ? line.slice(0, i).trim() : line;
    if (wanted[key]) { out.push(`${key}=${wanted[key]}`); seen.add(key); }
    else out.push(line);
  }
  for (const [k, v] of Object.entries(wanted)) {
    if (!seen.has(k)) out.push(`${k}=${v}`);
  }
  try { fs.writeFileSync(cfg, out.join('\n') + '\n'); } catch (e) { /* somente aviso */ }
}

/** Status do AVD (sem mexer no dispositivo ativo). */
async function refresh() {
  const d = adb.detect();
  const devices = d.adb ? await adb.listDevices() : [];
  const emu = devices.find((x) => x.serial.startsWith('emulator-'));
  store.state.emulator.available = d.available;
  store.state.emulator.adb = !!d.adb;
  store.state.emulator.emulatorBin = !!d.emulator;
  store.state.emulator.avdCreated = avdExists();
  store.state.emulator.running = !!emu;
  store.state.emulator.serial = emu ? emu.serial : null;
  if (emu) {
    const boot = await adb.deviceProp(emu.serial, 'sys.boot_completed');
    store.state.emulator.bootCompleted = boot === '1';
  } else {
    store.state.emulator.bootCompleted = false;
  }
  return store.state.emulator;
}

async function start() {
  const d = adb.detect();
  if (!d.emulator) return { ok: false, error: 'emulator não encontrado no Android SDK' };
  const ensured = await ensureAvd();
  if (!ensured.ok) return ensured;
  // Se já há um celular real, o emulador é opcional — mas pode rodar junto.
  const args = [
    '-avd', AVD_NAME,
    '-no-snapshot', '-no-boot-anim', '-gpu', 'swiftshader_indirect',
    '-no-audio', '-memory', '4096'
  ];
  emulatorProc = spawn(d.emulator, args, { stdio: ['ignore', 'ignore', 'pipe'], detached: false });
  emulatorProc.stderr.on('data', () => {});
  emulatorProc.on('close', () => { emulatorProc = null; });
  store.state.emulator.running = true;
  if (bootWatcher) clearInterval(bootWatcher);
  bootWatcher = setInterval(async () => {
    const st = await refresh();
    if (st.bootCompleted) {
      clearInterval(bootWatcher);
      bootWatcher = null;
      await device.refresh();
      await device.startApp();
    }
  }, 3000);
  return { ok: true, avd: AVD_NAME, pid: emulatorProc.pid };
}

async function stop() {
  const st = await refresh();
  if (st.serial) await adb(['-s', st.serial, 'emu', 'kill']);
  if (emulatorProc) { try { emulatorProc.kill('SIGTERM'); } catch (e) {} emulatorProc = null; }
  if (bootWatcher) { clearInterval(bootWatcher); bootWatcher = null; }
  await refresh();
  await device.refresh();
  return { ok: true };
}

module.exports = { AVD_NAME, refresh, start, stop, ensureAvd };
