// Wrapper fino do ADB (zero dependências): detecta ferramentas do Android SDK
// e executa comandos com timeout, sem travar o event loop do servidor.
'use strict';

const { spawn, spawnSync } = require('child_process');
const fs = require('fs');
const path = require('path');

function which(bin) {
  const r = spawnSync('sh', ['-c', `command -v ${bin}`], { encoding: 'utf8' });
  return r.status === 0 ? r.stdout.trim() : null;
}

function run(cmd, args, opts) {
  opts = opts || {};
  return new Promise((resolve) => {
    const child = spawn(cmd, args, { stdio: ['ignore', 'pipe', 'pipe'] });
    let out = '';
    let err = '';
    const timer = setTimeout(() => {
      child.kill('SIGKILL');
      resolve({ code: -1, stdout: out, stderr: err + '\n[timeout]', killed: true });
    }, opts.timeoutMs || 15000);
    child.stdout.on('data', (d) => { out += d; });
    child.stderr.on('data', (d) => { err += d; });
    child.on('close', (code) => {
      clearTimeout(timer);
      resolve({ code: code === null ? -1 : code, stdout: out, stderr: err });
    });
    child.on('error', (e) => {
      clearTimeout(timer);
      resolve({ code: -1, stdout: out, stderr: String(e) });
    });
  });
}

function detect() {
  const sdkRoot = process.env.ANDROID_HOME || process.env.ANDROID_SDK_ROOT ||
    path.join(process.env.HOME || '', 'Android', 'Sdk');
  const adb = which('adb') ||
    (fs.existsSync(path.join(sdkRoot, 'platform-tools', 'adb'))
      ? path.join(sdkRoot, 'platform-tools', 'adb') : null);
  const emulator = which('emulator') ||
    (fs.existsSync(path.join(sdkRoot, 'emulator', 'emulator'))
      ? path.join(sdkRoot, 'emulator', 'emulator') : null);
  const avdmanager = which('avdmanager') ||
    (fs.existsSync(path.join(sdkRoot, 'cmdline-tools', 'latest', 'bin', 'avdmanager'))
      ? path.join(sdkRoot, 'cmdline-tools', 'latest', 'bin', 'avdmanager') : null);
  return { sdkRoot, adb, emulator, avdmanager, available: !!(adb && emulator) };
}

async function adb(args, opts) {
  const d = detect();
  if (!d.adb) return { code: -1, stdout: '', stderr: 'adb não encontrado (instale o Android SDK / platform-tools)' };
  return run(d.adb, args, opts);
}

async function listDevices() {
  const r = await adb(['devices'], { timeoutMs: 8000 });
  if (r.code !== 0) return [];
  return r.stdout.split('\n').slice(1)
    .map((l) => l.trim())
    .filter((l) => l && !l.startsWith('*'))
    .map((l) => {
      const [serial, status] = l.split(/\s+/);
      return { serial, status };
    })
    .filter((d) => d.status === 'device');
}

async function deviceProp(serial, prop) {
  const r = await adb(['-s', serial, 'shell', 'getprop', prop], { timeoutMs: 8000 });
  return r.code === 0 ? r.stdout.trim().replace(/\r/g, '') : null;
}

async function reverse(serial, localPort, remotePort) {
  return adb(['-s', serial, 'reverse', `tcp:${localPort}`, `tcp:${remotePort}`], { timeoutMs: 8000 });
}

async function install(serial, apkPath) {
  return adb(['-s', serial, 'install', '-r', apkPath], { timeoutMs: 120000 });
}

async function shell(serial, cmdArgs, opts) {
  return adb(['-s', serial, 'shell', ...cmdArgs], opts);
}

module.exports = { which, run, detect, adb, listDevices, deviceProp, reverse, install, shell };
