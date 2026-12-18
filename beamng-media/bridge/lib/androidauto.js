// Integração com o Android Auto REAL.
//
// O Android Auto do Google funciona com dois papéis:
//   • o APP no telefone/emulador (com.google.android.projection.gearhead);
//   • o HEAD UNIT — o "carro". O Google distribui oficialmente o
//     Desktop Head Unit (DHU) para testes, e é ele que este módulo baixa,
//     instala e executa no PC.
//
// Com o DHU rodando, o Android Auto real (no emulador ou no seu celular)
// se conecta ao "carro" via USB/Wi-Fi, e o app MediaDeck aparece como
// fonte de mídia — porque publica um MediaBrowserService padrão.
'use strict';

const { spawn, spawnSync } = require('child_process');
const fs = require('fs');
const path = require('path');
const os = require('os');
const store = require('./state');
const adb = require('./adb');
const device = require('./device');

const DHU_URL = process.env.AA_DHU_URL ||
  'https://dl.google.com/android/desktop-head-unit/google-desktop-head-unit-latest.zip';
const DHU_DIR = process.env.AA_DHU_DIR ||
  path.join(process.cwd(), '.cache', 'aa-dhu');

let dhuProc = null;

function javaAvailable() {
  const r = spawnSync('java', ['-version'], { encoding: 'utf8' });
  return r.status === 0 || /version/.test(String(r.stderr || ''));
}

function dhuInstalled() {
  if (!fs.existsSync(DHU_DIR)) return false;
  try {
    return fs.readdirSync(DHU_DIR).some((f) =>
      f === 'google-desktop-head-unit' || f.endsWith('.jar'));
  } catch (e) { return false; }
}

async function install() {
  if (dhuInstalled()) {
    store.state.androidAuto.dhuInstalled = true;
    store.state.androidAuto.dhuPath = DHU_DIR;
    return { ok: true, already: true, path: DHU_DIR };
  }
  fs.mkdirSync(DHU_DIR, { recursive: true });
  const zipPath = path.join(os.tmpdir(), 'aa-dhu.zip');
  // curl existe nos runners do GitHub e na maioria dos PCs; sem ele, erro claro.
  const dl = await new Promise((resolve) => {
    const p = spawn('curl', ['-fsSL', '--retry', '3', '--max-time', '300', '-o', zipPath, DHU_URL],
      { stdio: ['ignore', 'pipe', 'pipe'] });
    let err = '';
    p.stderr.on('data', (d) => { err += d; });
    p.on('close', (code) => resolve({ code, err }));
    p.on('error', (e) => resolve({ code: -1, err: String(e) }));
  });
  if (dl.code !== 0) {
    store.state.androidAuto.status = 'download do DHU falhou';
    return { ok: false, error: `download do DHU falhou (code ${dl.code}): ${dl.err.slice(-300)}` };
  }
  const uz = spawnSync('unzip', ['-o', zipPath, '-d', DHU_DIR], { encoding: 'utf8' });
  if (uz.status !== 0) {
    return { ok: false, error: 'unzip falhou: ' + String(uz.stderr || '').slice(-300) };
  }
  // Torna o launcher executável, se existir.
  const entry = path.join(DHU_DIR, 'google-desktop-head-unit');
  if (fs.existsSync(entry)) {
    try { fs.chmodSync(entry, 0o755); } catch (e) {}
  }
  store.state.androidAuto.dhuInstalled = true;
  store.state.androidAuto.dhuPath = DHU_DIR;
  store.state.androidAuto.status = 'DHU instalado';
  return { ok: true, path: DHU_DIR };
}

async function start() {
  if (dhuProc) return { ok: true, already: true, pid: dhuProc.pid };
  if (!javaAvailable()) {
    return { ok: false, error: 'Java 11+ é necessário para o Desktop Head Unit do Android Auto' };
  }
  if (!dhuInstalled()) {
    const inst = await install();
    if (!inst.ok) return inst;
  }
  const entry = path.join(DHU_DIR, 'google-desktop-head-unit');
  const jar = fs.readdirSync(DHU_DIR).find((f) => f.endsWith('.jar'));
  let cmd, args;
  if (fs.existsSync(entry)) { cmd = entry; args = []; }
  else if (jar) { cmd = 'java'; args = ['-jar', path.join(DHU_DIR, jar)]; }
  else return { ok: false, error: 'DHU instalado mas sem launcher/jar' };

  dhuProc = spawn(cmd, args, { cwd: DHU_DIR, stdio: ['ignore', 'pipe', 'pipe'], detached: false });
  let errBuf = '';
  dhuProc.stderr.on('data', (d) => { errBuf += d; });
  dhuProc.on('close', () => {
    dhuProc = null;
    store.state.androidAuto.dhuRunning = false;
    store.state.androidAuto.status = 'DHU encerrado';
  });
  store.state.androidAuto.dhuRunning = true;
  store.state.androidAuto.dhuPath = DHU_DIR;
  store.state.androidAuto.status = 'DHU em execução — abra o Android Auto no celular e conecte ao PC (USB/Wi-Fi)';

  // Abre o Android Auto DIRETO no aparelho ativo (celular real preferido).
  await device.refresh();
  const launch = await device.launchAndroidAuto();
  if (!launch.ok && store.state.device.kind !== 'none') {
    store.state.androidAuto.status = launch.error;
    return { ok: false, error: launch.error };
  }
  return { ok: true, pid: dhuProc.pid, device: store.state.device.name, launch };
}

async function stop() {
  if (dhuProc) { try { dhuProc.kill('SIGTERM'); } catch (e) {} dhuProc = null; }
  store.state.androidAuto.dhuRunning = false;
  store.state.androidAuto.status = 'DHU parado';
  return { ok: true };
}

function refresh() {
  store.state.androidAuto.dhuInstalled = dhuInstalled();
  store.state.androidAuto.dhuPath = dhuInstalled() ? DHU_DIR : null;
  store.state.androidAuto.dhuRunning = !!dhuProc;
  return store.state.androidAuto;
}

module.exports = { DHU_URL, DHU_DIR, install, start, stop, refresh, javaAvailable };
