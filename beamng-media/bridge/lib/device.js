// Gerencia o dispositivo ATIVO do MediaDeck.
//
// Dois modos (o real substitui o emulador quando está conectado):
//   • 'real'    — celular físico via ADB (USB ou Wi-Fi `adb connect ip:5555`);
//                 o Android Auto roda direto nele e se conecta ao DHU/PC.
//   • 'emulated'— AVD BeamNGMedia13 (Android 13, 4 GB) — fallback de demo.
//   • 'none'    — sem aparelho: o bridge mantém o mock local.
//
// Em qualquer modo o túnel `adb reverse tcp:8377` faz o aparelho alcançar o
// bridge, que é o mesmo endereço que o mod do BeamNG usa.
'use strict';

const adb = require('./adb');
const store = require('./state');

const BRIDGE_PORT = parseInt(process.env.BEAMNG_MEDIA_PORT || '8377', 10);
const PACKAGE = 'br.com.beamngmedia.app';
const AA_PACKAGE = 'com.google.android.projection.gearhead';

function classify(serial) {
  return serial.startsWith('emulator-') ? 'emulated' : 'real';
}

function isEmulatorBuild(model, fingerprint, product, hardware) {
  const blob = [model, fingerprint, product, hardware].filter(Boolean).join(' ').toLowerCase();
  return /emulator|sdk_gphone|sdk_x86|goldfish|ranchu|generic|android sdk|cuttlefish/.test(blob);
}

async function refresh() {
  const d = adb.detect();
  const devices = d.adb ? await adb.listDevices() : [];
  const real = devices.find((x) => classify(x.serial) === 'real');
  const emu = devices.find((x) => classify(x.serial) === 'emulated');
  const active = real || emu || null;

  if (!active) {
    // Se o app reportou presença há menos de 15 s (evento /api/events), o
    // refresh não zera o estado — o aparelho pode estar sem adb no host.
    const dev = store.state.device;
    const reported = dev && dev.connected && dev._lastEventAt &&
      (Date.now() - dev._lastEventAt < 15000);
    if (reported) return dev;
    store.state.device = {
      kind: 'none',
      connected: false,
      serial: null,
      model: null,
      apiLevel: null,
      name: 'Nenhum dispositivo (modo demo)',
      battery: null,
      address: null
    };
    store.state.androidAuto.appInstalled = false;
    return store.state.device;
  }

  const serial = active.serial;
  const kind = classify(serial);
  const [model, api, batteryDump, packages] = await Promise.all([
    adb.deviceProp(serial, 'ro.product.model'),
    adb.deviceProp(serial, 'ro.build.version.sdk'),
    adb.shell(serial, ['dumpsys', 'battery'], { timeoutMs: 8000 }).catch(() => ({ stdout: '' })),
    adb.shell(serial, ['pm', 'list', 'packages'], { timeoutMs: 15000 }).catch(() => ({ stdout: '' }))
  ]);

  let level = null;
  const m = /level:\s*(\d+)/.exec(batteryDump.stdout || '');
  if (m) level = parseInt(m[1], 10);

  const label = kind === 'real' ? 'Celular real' : 'Emulador';
  store.state.device = {
    kind,
    connected: true,
    serial,
    model: model || (kind === 'real' ? 'Celular' : 'Emulador'),
    apiLevel: api ? parseInt(api, 10) : null,
    name: `${label} ${model || ''}`.trim() +
      (api ? ` (Android ${api}${kind === 'emulated' ? ', 4 GB' : ''})` : ''),
    battery: level,
    address: kind === 'real' && serial.includes(':') ? serial : null,
    usb: kind === 'real' && !serial.includes(':')
  };

  // Túnel: aparelho → http://127.0.0.1:8377 → bridge no PC.
  await adb.reverse(serial, BRIDGE_PORT, BRIDGE_PORT).catch(() => {});
  store.state.androidAuto.appInstalled =
    (packages.stdout || '').includes(AA_PACKAGE);
  return store.state.device;
}

/** Conecta um celular real pela rede: `adb connect 192.168.0.10:5555`. */
async function connect(address) {
  if (!address || typeof address !== 'string' || !/^[\w.\-]+:\d{2,5}$/.test(address.trim())) {
    return { ok: false, error: 'endereço inválido — use ip:porta (ex.: 192.168.0.10:5555)' };
  }
  const d = adb.detect();
  if (!d.adb) return { ok: false, error: 'adb não encontrado (instale o Android SDK / platform-tools)' };
  const r = await adb.adb(['connect', address.trim()], { timeoutMs: 15000 });
  const out = (r.stdout + r.stderr).trim();
  await refresh();
  if (/connected to|already connected/i.test(out) && store.state.device.kind === 'real') {
    return { ok: true, address: address.trim(), device: store.state.device };
  }
  return { ok: false, error: out || 'falha ao conectar — habilite Depuração USB/Wi-Fi no celular' };
}

/** Desconecta o celular real (mantém emulador intacto). */
async function disconnect() {
  const dev = store.state.device;
  if (dev.kind !== 'real' || !dev.serial) return { ok: false, error: 'nenhum celular real conectado' };
  const r = await adb.adb(['disconnect', dev.serial], { timeoutMs: 10000 });
  await refresh();
  return { ok: r.code === 0, serial: dev.serial };
}

/** Abre o Android Auto NO aparelho ativo — direto do celular real. */
async function launchAndroidAuto() {
  const dev = store.state.device;
  if (!dev.connected || !dev.serial) {
    return { ok: false, error: 'conecte um celular real (ou emulador) antes de abrir o Android Auto' };
  }
  const tries = [
    ['am', 'start', '-a', 'android.intent.action.MAIN',
      '-c', 'android.intent.category.APP_CAR_MODE', '-p', AA_PACKAGE],
    ['monkey', '-p', AA_PACKAGE, '-c', 'android.intent.category.LAUNCHER', '1']
  ];
  for (const args of tries) {
    const r = await adb.shell(dev.serial, args, { timeoutMs: 15000 });
    if (r.code === 0 && !/Error|Unable to start|Exception/i.test(r.stdout + r.stderr)) {
      return { ok: true, device: dev.name, serial: dev.serial };
    }
  }
  return {
    ok: false,
    error: 'Android Auto não está instalado neste aparelho — instale-o pela Play Store'
  };
}

/** Instala o APK no aparelho ativo (real ou emulador). */
async function installApk(apkPath) {
  const dev = store.state.device;
  if (!dev.connected || !dev.serial) {
    return { ok: false, error: 'nenhum aparelho conectado (celular real ou emulador)' };
  }
  const r = await adb.install(dev.serial, apkPath);
  if (r.code !== 0) return { ok: false, error: (r.stderr || r.stdout).slice(-400) };
  await adb.shell(dev.serial, ['am', 'start', '-n', `${PACKAGE}/.MainActivity`], { timeoutMs: 15000 });
  await refresh();
  return { ok: true, device: dev.name };
}

/** Abre o app MediaDeck no aparelho ativo. */
async function startApp() {
  const dev = store.state.device;
  if (!dev.connected || !dev.serial) return { ok: false, error: 'nenhum aparelho conectado' };
  const r = await adb.shell(dev.serial, ['am', 'start', '-n', `${PACKAGE}/.MainActivity`],
    { timeoutMs: 15000 });
  return { ok: r.code === 0 };
}

module.exports = {
  PACKAGE, AA_PACKAGE, classify, isEmulatorBuild,
  refresh, connect, disconnect, launchAndroidAuto, installApk, startApp
};
