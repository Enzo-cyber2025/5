// MediaDeck — app UI do BeamNG.drive
// Ícone no canto → painel "celular" que controla o dispositivo ATIVO:
//   • celular real (ADB USB/Wi-Fi) — preferido; o Android Auto vem direto dele;
//   • emulador Android 13 (4 GB) — fallback de demo;
//   • sem aparelho — mock local do bridge (porta 8377).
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
      '    <span class="md-dot" ng-class="{on: deviceConnected, real: deviceKind === \'real\'}"></span>',
      '  </button>',
      '  <div class="md-panel" ng-show="open">',
      '    <div class="md-header">',
      '      <div class="md-title">',
      '        <span>MediaDeck</span>',
      '        <span class="md-pill" ng-class="{on: deviceConnected, real: deviceKind === \'real\'}">{{deviceLabel}}</span>',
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
      '        <button class="md-action aa" ng-click="androidAuto()">Android Auto</button>',
      '        <button class="md-action" ng-click="openApp()">Abrir app</button>',
      '        <button class="md-action" ng-click="emulator(\'start\')">Emulador</button>',
      '      </div>',
      '      <div class="md-wifi">',
      '        <input class="md-input" placeholder="ip:5555 do celular (Wi-Fi)" ng-model="wifiAddress" />',
      '        <button class="md-action primary" ng-click="connectDevice()">Conectar celular</button>',
      '      </div>',
      '      <div class="md-section">Faixas do dispositivo</div>',
      '      <ul class="md-list">',
      '        <li ng-repeat="t in tracks" ng-click="select(t)" ng-class="{active: t.id === player.trackId}">',
      '          <span>{{t.title}}</span><span class="dur">{{fmt(t.durationMs)}}</span>',
      '        </li>',
      '      </ul>',
      '      <div class="md-speed" ng-show="speedKmh >= 0">',
      '        <span class="md-speed-value">{{speedKmh | number:0}}</span>',
      '        <span class="md-speed-unit">km/h</span>',
      '        <span class="md-speed-map">{{mapName || "BeamNG"}}</span>',
      '      </div>',
      '      <div class="md-status">',
      '        <b>Bridge:</b> {{bridgeOk ? "online" : "offline"}} · porta 8377<br/>',
      '        <b>Dispositivo:</b> {{device.name || "—"}}',
      '        <span ng-show="device.battery"> · {{device.battery}}%</span><br/>',
      '        <b>Velocidade → Android Auto:</b> enviando {{speedKmh | number:0}} km/h',
      '      </div>',
      '    </div>',
      '  </div>',
      '</div>'
    ].join(''),

    link: function (scope, element, attrs) {
      scope.open = false;
      scope.bridgeOk = false;
      scope.deviceConnected = false;
      scope.deviceKind = 'none';
      scope.deviceLabel = 'demo';
      scope.aaRunning = false;
      scope.wifiAddress = '';
      scope.speedKmh = 0;
      scope.mapName = '';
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
              scope.deviceKind = scope.device.kind || 'none';
              scope.deviceConnected = !!scope.device.connected;
              // O celular real substitui o emulador como principal.
              scope.deviceLabel = scope.deviceKind === 'real' ? 'celular'
                : scope.deviceKind === 'emulated' ? 'emulador' : 'demo';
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

      // ---- Velocidade/posição do veículo → Android Auto ----
      // Fonte primária: streams oficiais do BeamNG (electrics.wheelspeed, m/s).
      // Fallback: bngApi.engineLua com retorno (padrão documentado do BeamNG).
      var VEHICLE_LUA = [
        'local veh = be:getPlayerVehicle(0)',
        'if not veh then return {speed=0, x=0, y=0, z=0, heading=0, map=""} end',
        'local vel = vec3(veh:getVelocity())',
        'local speed = vel:len() * 3.6',
        'local pos = vec3(veh:getPosition())',
        'local dir = vec3(veh:getDirectionVector())',
        'local heading = math.deg(math.atan2(dir.y, dir.x))',
        'local map = ""',
        'pcall(function()',
        '  if core_levels then',
        '    local lv = core_levels.getCurrentLevel and core_levels.getCurrentLevel() or core_levels.currentLevel',
        '    if lv then map = tostring(lv.name or lv.id or "") end',
        '  end',
        'end)',
        'return {speed=speed, x=pos.x, y=pos.y, z=pos.z, heading=heading, map=map}'
      ].join('\n');

      var veh = { speedKmh: 0, x: 0, y: 0, z: 0, heading: 0, mapName: '', trail: [] };
      var lastVehiclePost = 0;
      var streamsList = ['electrics'];

      function handleVehicle(data) {
        if (!data) return;
        if (typeof data === 'string') {
          try { data = JSON.parse(data); } catch (e) { return; }
        }
        if (typeof data.speed === 'number') veh.speedKmh = data.speed;
        if (typeof data.x === 'number') {
          veh.x = data.x;
          veh.y = typeof data.y === 'number' ? data.y : 0;
          veh.z = typeof data.z === 'number' ? data.z : 0;
        }
        if (typeof data.heading === 'number') veh.heading = data.heading;
        if (typeof data.map === 'string' && data.map) veh.mapName = data.map;
        // Breadcrumb do trajeto — vira o "mapa do BeamNG" no app de navegação.
        var last = veh.trail[veh.trail.length - 1];
        if (!last || Math.abs(last[0] - veh.x) + Math.abs(last[1] - veh.y) > 4) {
          veh.trail.push([Math.round(veh.x), Math.round(veh.y)]);
          if (veh.trail.length > 80) veh.trail.shift();
        }
        safe(function () {
          scope.$applyAsync(function () {
            scope.speedKmh = veh.speedKmh;
            scope.mapName = veh.mapName;
          });
        });
      }

      function readVehicleLua() {
        try {
          if (bngApi && typeof bngApi.engineLua === 'function') {
            bngApi.engineLua(VEHICLE_LUA, function (res) { handleVehicle(res); });
          }
        } catch (e) { /* sem retorno disponível */ }
      }

      // Streams por frame: wheelspeed (m/s) → km/h
      try {
        if (typeof StreamsManager !== 'undefined' && StreamsManager.add) {
          StreamsManager.add(streamsList);
        }
      } catch (e) { /* sem streams */ }
      scope.$on('streamsUpdate', function (event, streams) {
        try {
          var values = streams && streams.electrics && streams.electrics.values;
          var w = values && values.wheelspeed;
          if (typeof w === 'number') {
            veh.speedKmh = w * 3.6;
            safe(function () {
              scope.$applyAsync(function () { scope.speedKmh = veh.speedKmh; });
            });
          }
        } catch (e) { /* stream ausente */ }
      });

      // Envia velocidade/posição ao bridge → app Android → Android Auto.
      function postVehicle(force) {
        var now = Date.now();
        if (!force && now - lastVehiclePost < 700) return;
        lastVehiclePost = now;
        post('/api/events', {
          type: 'vehicle',
          vehicle: {
            speedKmh: Math.round(veh.speedKmh * 10) / 10,
            x: Math.round(veh.x * 100) / 100,
            y: Math.round(veh.y * 100) / 100,
            z: Math.round(veh.z * 100) / 100,
            heading: Math.round(veh.heading * 10) / 10,
            mapName: veh.mapName || 'BeamNG',
            trail: veh.trail
          }
        });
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

      // Celular real: ADB via Wi-Fi (ip:5555) ou USB já plugado.
      scope.connectDevice = function () {
        post('/api/device/connect', { address: scope.wifiAddress });
      };

      scope.openApp = function () {
        post('/api/device/app', {});
      };

      scope.emulator = function (action) {
        post('/api/emulator/' + action, {});
      };

      // Android Auto direto do aparelho ativo (celular real preferido).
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
      readVehicleLua();
      var timer = setInterval(function () {
        refresh();
        readVehicleLua();
        postVehicle();
      }, 1500);
      element.on('$destroy', function () {
        clearInterval(timer);
        try {
          if (typeof StreamsManager !== 'undefined' && StreamsManager.remove) {
            StreamsManager.remove(streamsList);
          }
        } catch (e) { /* sem streams */ }
      });
    }
  };
}]);
