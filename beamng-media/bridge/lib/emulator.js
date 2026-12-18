// Gerencia o dispositivo emulado: AVD Android 13 (API 33) com 4 GB de RAM.
// Cria o AVD se não existir, inicia o emulador e prepara o túnel adb reverse
// para o app MediaDeck alcançar o bridge (porta 8377) no host.
'use strict';

const { spawn } = require('child_process');
const fs = require('fs');
const path = require('path');
const os = require('os');
const adb = require('./adb');
const store = require('./state');

const AVD_NAME = process.env.BEAMNG_MEDIA_AVD || 'BeamNGMedia13';
const BRIDGE_PORT = parseInt(process.env.BEAMNG_MEDIA_PORT || '8377', 10);
const PACKAGE = 'br.com.beamngmedia.app';

let emulatorProc = null;
let bootWatcher = null;

function avdConfigPath() {
  const home = os.homedir();
  return path.join(home, '.android', 'avd', `${AVD_NAME}.avd`, 'config.ini');
}

function avdExists() {
  const home = os.homedir();
  return fs.existsSync(path.join(home, '.android', 'avd', `${AVD_NAME}.avd`));
}

// Cria o AVD com 4 GB de RAM, Android 13 e GPU por software (funciona em CI).
async function ensureAvd() {
  const d = adb.detect();
  if (!d.avdmanager || !d.emulator) {
    return { ok: false, error: 'sdkmanager/avdmanager/emulator não encontrados no SDK' };
  }
  if (avdExists()) {
    await applyAvdConfig();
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
  await applyAvdConfig();
  return { ok: true, created: true };
}

// Ajustes do AVD: 4 GB de RAM, Android 13, sem aceleração de hardware obrigatória.
async function applyAvdConfig() {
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

async function refresh() {
  const d = adb.detect();
  store.state.emulator.available = d.available;
  store.state.emulator.adb = !!d.adb;
  store.state.emulator.emulatorBin = !!d.emulator;
  store.state.emulator.avdCreated = avdExists();
  const devices = await adb.listDevices();
  const mine = devices.find((x) => x.serial.startsWith('emulator-'));
  store.state.emulator.running = !!mine;
  store.state.emulator.serial = mine ? mine.serial : null;
  if (mine) {
    const boot = await adb.deviceProp(mine.serial, 'sys.boot_completed');
    store.state.emulator.bootCompleted = boot === '1';
    const model = await adb.deviceProp(mine.serial, 'ro.product.model');
    const api = await adb.deviceProp(mine.serial, 'ro.build.version.sdk');
    const battery = await adb.shell(mine.serial, ['dumpsys', 'battery'], { timeoutMs: 8000 });
    let level = null;
    const m = /level:\s*(\d+)/.exec(battery.stdout || '');
    if (m) level = parseInt(m[1], 10);
    store.state.device.connected = true;
    store.state.device.serial = mine.serial;
    store.state.device.model = model || 'Emulador';
    store.state.device.apiLevel = api ? parseInt(api, 10) : 33;
    store.state.device.battery = level;
    store.state.device.name = `Emulador ${model || 'BeamNG'} (Android ${api || 33}, 4 GB)`;
    // Túnel: app no emulador → http://127.0.0.1:8377 → bridge no host.
    await adb.reverse(mine.serial, BRIDGE_PORT, BRIDGE_PORT);
    const aa = await adb.shell(mine.serial, ['pm', 'list', 'packages'], { timeoutMs: 15000 });
    store.state.androidAuto.appInstalled = (aa.stdout || '').includes('com.google.android.projection.gearhead');
  } else {
    store.state.device.connected = false;
    store.state.device.serial = null;
    store.state.androidAuto.appInstalled = false;
  }
  return store.state.emulator;
}

async function start() {
  const d = adb.detect();
  if (!d.emulator) return { ok: false, error: 'emulator não encontrado no Android SDK' };
  const ensured = await ensureAvd();
  if (!ensured.ok) return ensured;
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
      await maybeLaunchApp();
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
  return { ok: true };
}

async function maybeLaunchApp() {
  const st = store.state.emulator;
  if (!st.serial) return;
  await adb.shell(st.serial, ['am', 'start', '-n', `${PACKAGE}/.MainActivity`], { timeoutMs: 15000 });
}

async function installApk(apkPath) {
  const st = await refresh();
  if (!st.serial) return { ok: false, error: 'emulador não está em execução' };
  const r = await adb.install(st.serial, apkPath);
  if (r.code !== 0) return { ok: false, error: r.stderr.slice(-400) || r.stdout.slice(-400) };
  await maybeLaunchApp();
  return { ok: true };
}

module.exports = { AVD_NAME, PACKAGE, refresh, start, stop, ensureAvd, installApk, maybeLaunchApp };
