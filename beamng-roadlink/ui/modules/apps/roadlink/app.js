angular.module('beamng.apps')
.directive('roadLinkApp', ['$timeout', function ($timeout) {
  return {
    restrict: 'E',
    templateUrl: '/ui/modules/apps/roadlink/app.html',
    replace: true,
    link: function (scope) {
      scope.activeTab = 'home';
      scope.expanded = false;
      scope.speedKmh = 0;
      scope.moving = true; // fail-safe: keep games locked until vehicle telemetry arrives
      scope.vehicleName = 'Aguardando telemetria';
      scope.gearLabel = 'Conectando';
      scope.bridgeStatus = 'Conectando ao jogo';
      scope.connectionHint = 'Aguardando dados do veículo';
      scope.heading = 0;
      scope.mapPosition = 'Aguardando posição';
      scope.mapRegion = 'ÁREA DE TESTE';
      scope.trackTitle = 'Passeio pela cidade';
      scope.trackArtist = 'Demonstração RoadLink';
      scope.playing = false;
      scope.progress = 28;
      scope.elapsed = '1:12';
      scope.duration = '3:48';
      scope.snackOpen = false;
      scope.snackScore = 0;
      scope.snackMessage = 'Pronto para começar?';
      scope.clock = '--:--';
      scope.companionBusy = false;
      scope.companionReady = false;
      scope.companionStatus = 'Auxiliar não conectado';
      scope.companionMessage = 'Pareie o Companion em Conexão para projetar Android Auto real.';
      try { scope.companionToken = window.localStorage.getItem('roadlink.companionToken') || ''; } catch (e) { scope.companionToken = ''; }
      var mapZoom = 1;
      var tracks = [
        { title: 'Passeio pela cidade', artist: 'Demonstração RoadLink' },
        { title: 'Estrada aberta', artist: 'Demonstração RoadLink' },
        { title: 'Noite na rodovia', artist: 'Demonstração RoadLink' }
      ];
      var trackIndex = 0;
      var alive = true;

      function engineLua(code) {
        if (window.bngApi && typeof window.bngApi.engineLua === 'function') {
          window.bngApi.engineLua(code);
        }
      }
      function updateClock() {
        if (!alive) return;
        var now = new Date();
        scope.clock = ('0' + now.getHours()).slice(-2) + ':' + ('0' + now.getMinutes()).slice(-2);
        $timeout(updateClock, 15000);
      }
      function setTrack() {
        scope.trackTitle = tracks[trackIndex].title;
        scope.trackArtist = tracks[trackIndex].artist;
        scope.progress = 8 + (trackIndex * 21);
      }
      scope.open = function (tab) {
        scope.activeTab = tab;
        if (tab !== 'apps') scope.snackOpen = false;
      };
      scope.toggleExpanded = function () { scope.expanded = !scope.expanded; };
      scope.openSpotify = function () {
        // Optional desktop shortcut; the actual Android Auto Spotify app runs on the phone.
        try { window.open('spotify:', '_blank'); } catch (e) { /* embedded browser may block external schemes */ }
      };
      function companionRequest(path, method, callback) {
        var token = (scope.companionToken || '').trim();
        if (!token) { callback(false, 'Cole o token do RoadLink Companion em Conexão.'); return; }
        var xhr = new XMLHttpRequest();
        xhr.open(method, 'http://127.0.0.1:8765' + path, true);
        xhr.timeout = 4500;
        xhr.setRequestHeader('X-RoadLink-Token', token);
        xhr.onreadystatechange = function () {
          if (xhr.readyState !== 4) return;
          var response = {};
          try { response = JSON.parse(xhr.responseText || '{}'); } catch (e) { /* no JSON response */ }
          if (xhr.status >= 200 && xhr.status < 300) callback(true, response.message || 'Auxiliar RoadLink conectado.');
          else callback(false, response.message || (xhr.status ? 'O auxiliar recusou a solicitação.' : 'Não foi possível alcançar o auxiliar. Verifique se está aberto e se o BeamNG está autorizado.'));
        };
        xhr.onerror = function () { callback(false, 'Auxiliar inacessível ou origem do jogo não autorizada. Mantenha o RoadLink Companion aberto.'); };
        xhr.ontimeout = function () { callback(false, 'Tempo esgotado ao falar com o RoadLink Companion.'); };
        xhr.send();
      }
      scope.saveCompanionToken = function () {
        scope.companionToken = (scope.companionToken || '').trim();
        try { window.localStorage.setItem('roadlink.companionToken', scope.companionToken); } catch (e) { /* storage may be disabled */ }
        scope.companionStatus = 'Testando conexão local…';
        companionRequest('/status', 'GET', function (ok, result) {
          scope.$evalAsync(function () {
            scope.companionReady = ok;
            scope.companionStatus = ok ? 'Pareado. Conecte o cabo USB e toque em Conectar telefone.' : result;
            scope.companionMessage = scope.companionStatus;
          });
        });
      };
      scope.startAndroidAuto = function () {
        if (!(scope.companionToken || '').trim()) {
          scope.open('settings');
          scope.companionStatus = 'Primeiro cole o token do auxiliar nesta tela.';
          return;
        }
        scope.connectAndroidAuto();
      };
      scope.connectAndroidAuto = function () {
        scope.companionBusy = true;
        scope.companionMessage = 'Solicitando projeção Android Auto ao software auxiliar…';
        companionRequest('/launch', 'POST', function (ok, result) {
          scope.$evalAsync(function () {
            scope.companionBusy = false;
            scope.companionReady = ok || scope.companionReady;
            scope.companionMessage = result;
            scope.companionStatus = ok ? 'DHU aberto; aguardando projeção do telefone.' : result;
          });
        });
      };
      scope.overlayAndroidAuto = function () {
        companionRequest('/overlay', 'POST', function (ok, result) {
          scope.$evalAsync(function () {
            scope.companionMessage = result;
            scope.companionStatus = ok ? 'Projeção sobreposta ao desktop.' : result;
          });
        });
      };
      scope.togglePlayback = function () { scope.playing = !scope.playing; };
      scope.previousTrack = function () { trackIndex = (trackIndex + tracks.length - 1) % tracks.length; setTrack(); };
      scope.nextTrack = function () { trackIndex = (trackIndex + 1) % tracks.length; setTrack(); };
      scope.zoomMap = function (delta) { mapZoom = Math.max(0.8, Math.min(1.5, mapZoom + delta * 0.1)); scope.mapScale = mapZoom; };
      scope.recenter = function () { scope.mapScale = mapZoom; };
      scope.startSnack = function () {
        if (scope.moving) return;
        engineLua('extensions.roadlink.requestSnack("start")');
      };
      scope.tapSnack = function () {
        if (scope.moving || !scope.snackOpen) return;
        engineLua('extensions.roadlink.requestSnack("point")');
      };
      scope.$on('RoadLinkSnackAllowed', function (_event, result) {
        scope.$evalAsync(function () {
          if (!result) return;
          if (result.action === 'start' && !scope.moving) {
            scope.snackOpen = true;
            scope.snackMessage = 'Toque para marcar pontos';
          } else if (result.action === 'point' && !scope.moving && scope.snackOpen) {
            scope.snackScore += 10;
            scope.snackMessage = 'Boa! Continue estacionado.';
          }
        });
      });
      scope.$on('RoadLinkSnackDenied', function () {
        scope.$evalAsync(function () {
          scope.snackOpen = false;
          scope.moving = true;
          scope.snackMessage = 'Bloqueado enquanto o veículo está em movimento';
        });
      });
      scope.$on('RoadLinkVehicleState', function (_event, state) {
        if (!state) return;
        scope.$evalAsync(function () {
          var speed = Number(state.speedKmh) || 0;
          scope.speedKmh = Math.round(speed);
          scope.moving = speed > 5;
          scope.vehicleName = state.vehicleName || 'Veículo do jogador';
          scope.gearLabel = state.gear || '—';
          scope.heading = Number(state.heading) || 0;
          if (isFinite(Number(state.x)) && isFinite(Number(state.y))) {
            scope.mapPosition = Number(state.x).toFixed(0) + ', ' + Number(state.y).toFixed(0);
          }
          scope.mapRegion = state.mapName || 'ÁREA DE TESTE';
          scope.bridgeStatus = 'BeamNG conectado';
          scope.connectionHint = 'Telemetria do veículo ativa';
          if (scope.moving && scope.snackOpen) {
            scope.snackOpen = false;
            scope.snackMessage = 'Bloqueado enquanto o veículo está em movimento';
          }
        });
      });
      scope.$on('$destroy', function () {
        alive = false;
        engineLua('extensions.unload("roadlink")');
      });
      engineLua('extensions.load("roadlink")');
      engineLua('extensions.roadlink.requestState()');
      updateClock();
    }
  };
}]);
