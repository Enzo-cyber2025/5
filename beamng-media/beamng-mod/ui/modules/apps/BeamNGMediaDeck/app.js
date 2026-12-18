// MediaDeck — app UI do BeamNG.drive
// Ícone no canto → painel "celular" que controla o dispositivo emulado
// (Android 13, 4 GB) e o Android Auto real via bridge local (porta 8377).
angular.module('beamng.apps').directive('appBeamngMediaDeck', ['bngApi', function (bngApi) {
  'use strict';

  var BRIDGE = 'http://127.0.0.1:8377';

  return {
    template: [
      '<div class="md-root" ng-class="{\'md-open\': open}">',
      '  <button class="md-fab" ng-click="toggle()" title="MediaDeck — mídia e Android Auto">',
      '    <svg viewBox="0 0 24 24" aria-hidden="true">',
      '      <path d="M17 1H7c-1.1 0-2 .9-2 2v18c0 1.1.9 2 2 2h10c1.1 0 2-.9 2-2V3c0-1.1-.9-2-2-2zm0 18H7V5h10v14z"/>',
      '      <path d="M10 8.5v7l5.5-3.5z"/>',
      '    </svg>',
      '    <span class="md-dot" ng-class="{on: deviceConnected}"></span>',
      '  </button>',
      '  <div class="md-panel" ng-show="open">',
      '    <div class="md-header">',
      '      <div class="md-title">',
      '        <span>MediaDeck</span>',
      '        <span class="md-pill" ng-class="{on: deviceConnected}">{{deviceConnected ? "emulador" : "bridge"}}</span>',
      '        <span class="md-pill aa" ng-show="aaRunning">Android Auto</span>',
      '      </div>',
      '      <button class="md-close" ng-click="toggle()" title="Fechar">✕</button>',
      '    </div>',
      '    <div class="md-body">',
      '      <div class="md-art">{{player.playing ? "🎵" : "♪"}}</div>',
      '      <div class="md-track-title">{{player.title || "Sem faixa"}}</div>',
      '      <div class="md-track-artist">{{player.artist || "—"}}</div>',
      '      <input class="md-seek" type="range" min="0" [max]="player.durationMs || 0" step="1000"',
      '             ng-value="player.positionMs || 0" ng-change="seek($event)" />',
      '      <div class="md-times">',
      '        <span>{{fmt(player.positionMs)}}</span>',
      '        <span>{{fmt(player.durationMs)}}</span>',
      '      </div>',
      '      <div class="md-controls">',
      '        <button class="md-btn" ng-click="cmd(\'previous\')" title="Anterior">⏮</button>',
      '        <button class="md-btn main" ng-click="cmd(player.playing ? \'pause\' : \'play\')" title="Play/Pause">{{player.playing ? "⏸" : "▶"}}</button>',
      '        <button class="md-btn" ng-click="cmd(\'next\')" title="Próxima">⏭</button>',
      '      </div>',
      '      <div class="md-volume">',
      '        <span>🔊</span>',
      '        <input type="range" min="0" max="100" ng-value="player.volume" ng-change="volume($event)" />',
      '        <span>{{player.volume}}%</span>',
      '      </div>',
      '      <div class="md-actions">',
      '        <button class="md-action primary" ng-click="cmd(\'toggle\')">Alternar</button>',
      '        <button class="md-action" ng-click="emulator(\'start\')">Emulador</button>',
      '        <button class="md-action aa" ng-click="androidAuto()">Android Auto</button>',
      '      </div>',
      '      <div class="md-section">Faixas do dispositivo</div>',
      '      <ul class="md-list">',
      '        <li ng-repeat="t in tracks" ng-click="select(t)" ng-class="{active: t.id === player.trackId}">',
      '          <span>{{t.title}}</span><span class="dur">{{fmt(t.durationMs)}}</span>',
      '        </li>',
      '      </ul>',
      '      <div class="md-status">',
      '        <b>Bridge:</b> {{bridgeOk ? "online" : "offline"}} · porta 8377<br/>',
      '        <b>Dispositivo:</b> {{device.name || "—"}} <span ng-show="device.apiLevel">(Android {{device.apiLevel}})</span>',
      '      </div>',
      '    </div>',
      '  </div>',
      '</div>'
    ].join(''),

    link: function (scope, element, attrs) {
      scope.open = false;
      scope.bridgeOk = false;
      scope.deviceConnected = false;
      scope.aaRunning = false;
      scope.tracks = [];
      scope.player = {
        playing: false, title: '', artist: '', trackId: null,
        positionMs: 0, durationMs: 0, volume: 80
      };
      scope.device = {};

      function safe(fn) {
        try { fn(); } catch (e) { /* CEF pode bloquear fetch cross-origin */ }
      }

      async function refresh() {
        try {
          var res = await fetch(BRIDGE + '/api/state', { cache: 'no-store' });
          if (!res.ok) throw new Error('http ' + res.status);
          var data = await res.json();
          safe(function () {
            scope.$applyAsync(function () {
              scope.bridgeOk = true;
              scope.player = data.player || scope.player;
              scope.device = data.device || {};
              scope.deviceConnected = !!(data.device && data.device.connected);
              scope.aaRunning = !!(data.androidAuto && data.androidAuto.dhuRunning);
              if (data.tracks && data.tracks.length) scope.tracks = data.tracks;
            });
          });
        } catch (e) {
          safe(function () {
            scope.$applyAsync(function () { scope.bridgeOk = false; });
          });
        }
      }

      async function post(path, body) {
        try {
          await fetch(BRIDGE + path, {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify(body || {})
          });
        } catch (e) { /* bridge offline — ignorado */ }
      }

      scope.toggle = function () {
        scope.open = !scope.open;
        if (scope.open) refresh();
      };

      scope.cmd = function (action, args) {
        post('/api/command', Object.assign({ action: action }, args || {}));
      };

      scope.select = function (track) {
        scope.cmd('select', { trackId: track.id });
      };

      scope.seek = function (ev) {
        scope.cmd('seek', { positionMs: parseInt(ev.target.value, 10) || 0 });
      };

      scope.volume = function (ev) {
        scope.cmd('volume', { volume: parseInt(ev.target.value, 10) || 0 });
      };

      scope.emulator = function (action) {
        post('/api/emulator/' + action, {});
      };

      scope.androidAuto = function () {
        post('/api/android-auto/start', {});
      };

      scope.fmt = function (ms) {
        if (!ms || ms < 0) return '0:00';
        var s = Math.floor(ms / 1000);
        var m = Math.floor(s / 60);
        var r = s % 60;
        return m + ':' + (r < 10 ? '0' : '') + r;
      };

      refresh();
      var timer = setInterval(refresh, 1500);
      element.on('$destroy', function () { clearInterval(timer); });
    }
  };
}]);
