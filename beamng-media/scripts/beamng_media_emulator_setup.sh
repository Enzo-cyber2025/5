#!/usr/bin/env bash
# MediaDeck — prepara o dispositivo emulado de referência no PC local:
#   Android 13 (API 33) · 4 GB de RAM · AVD "BeamNGMedia13"
# Também baixa o APK (se existir), instala, inicia o app e monta o túnel
# adb reverse para o app falar com o bridge (porta 8377).
#
# Uso:  bash beamng-media/scripts/beamng_media_emulator_setup.sh [caminho/do/MediaDeck.apk]
# Requer: Android SDK (ANDROID_HOME), Java 17, adb, emulator, avdmanager.
set -euo pipefail

AVD_NAME="${BEAMNG_MEDIA_AVD:-BeamNGMedia13}"
PORT="${BEAMNG_MEDIA_PORT:-8377}"
PKG="br.com.beamngmedia.app"
APK="${1:-}"

log() { printf '\n[MediaDeck] %s\n' "$*"; }

: "${ANDROID_HOME:=${ANDROID_SDK_ROOT:-}}"
if [ -z "${ANDROID_HOME:-}" ] && [ -d "$HOME/Android/Sdk" ]; then
  ANDROID_HOME="$HOME/Android/Sdk"
fi
: "${ANDROID_HOME:?Defina ANDROID_HOME (Android SDK)}"
export PATH="$ANDROID_HOME/platform-tools:$ANDROID_HOME/emulator:$ANDROID_HOME/cmdline-tools/latest/bin:$PATH"

command -v adb >/dev/null || { echo "adb não encontrado"; exit 1; }
command -v emulator >/dev/null || { echo "emulator não encontrado"; exit 1; }
command -v avdmanager >/dev/null || { echo "avdmanager não encontrado"; exit 1; }

# 1) System image do Android 13 (x86_64, google_apis)
if ! sdkmanager --list_installed 2>/dev/null | grep -q "system-images;android-33;google_apis;x86_64"; then
  log "Instalando system image Android 13 (API 33)…"
  yes | sdkmanager "system-images;android-33;google_apis;x86_64" >/dev/null
  yes | sdkmanager --licenses >/dev/null 2>&1 || true
fi

# 2) AVD com 4 GB de RAM
if [ ! -d "$HOME/.android/avd/${AVD_NAME}.avd" ]; then
  log "Criando AVD ${AVD_NAME} (Android 13, 4 GB de RAM)…"
  echo no | avdmanager create avd -n "$AVD_NAME" \
    -k "system-images;android-33;google_apis;x86_64" -d pixel_5 --force >/dev/null
fi
CFG="$HOME/.android/avd/${AVD_NAME}.avd/config.ini"
if [ -f "$CFG" ]; then
  sed -i -E 's/^hw\.ramSize=.*/hw.ramSize=4096/' "$CFG"
  grep -q '^hw.ramSize=' "$CFG" || echo 'hw.ramSize=4096' >> "$CFG"
  sed -i -E 's/^disk\.dataPartition\.size=.*/disk.dataPartition.size=6G/' "$CFG"
fi
log "AVD pronto: $(grep -E '^(hw.ramSize|image.sysdir)' "$CFG" | tr '\n' ' ')"

# 3) Inicia o emulador (se ainda não rodando)
if ! adb devices | grep -q "^emulator-.*device$"; then
  log "Iniciando emulador…"
  emulator -avd "$AVD_NAME" -no-snapshot -no-boot-anim -gpu swiftshader_indirect \
    -no-audio -memory 4096 >/tmp/mediadeck-emulator.log 2>&1 &
  adb wait-for-device
  for _ in $(seq 1 90); do
    [ "$(adb shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = "1" ] && break
    sleep 2
  done
fi
SERIAL="$(adb devices | awk '/^emulator-/{print $1; exit}')"
: "${SERIAL:?nenhum emulador ativo}"
log "Emulador ativo: $SERIAL (Android $(adb -s "$SERIAL" shell getprop ro.build.version.sdk | tr -d '\r'))"

# 4) APK (opcional)
if [ -n "$APK" ]; then
  [ -f "$APK" ] || { echo "APK não encontrado: $APK"; exit 1; }
  log "Instalando $APK…"
  adb -s "$SERIAL" install -r "$APK"
fi

# 5) Abre o app e monta o túnel para o bridge
adb -s "$SERIAL" shell am start -n "$PKG/.MainActivity" >/dev/null 2>&1 || true
adb -s "$SERIAL" reverse "tcp:$PORT" "tcp:$PORT"
log "Túnel adb reverse tcp:$PORT montado (app → bridge no PC)."
log "Pronto. Suba o bridge com:  node beamng-media/bridge/server.js"
