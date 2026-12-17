-- RoadLink: lightweight BeamNG.drive telemetry bridge for the UI app.
-- This is a BeamNG Lua/UI integration, not an Android Auto USB head-unit implementation.
local M = {}

local SEND_INTERVAL = 0.2
local elapsed = 0

local function safeCall(object, method)
  if not object or type(object[method]) ~= 'function' then return nil end
  local ok, value = pcall(object[method], object)
  if ok then return value end
  return nil
end

local function component(vector, key)
  if not vector then return 0 end
  local ok, value = pcall(function() return vector[key] end)
  if ok and type(value) == 'number' then return value end
  return 0
end

local function getState()
  local vehicle = nil
  if be and type(be.getPlayerVehicle) == 'function' then
    local ok, result = pcall(be.getPlayerVehicle, be, 0)
    if ok then vehicle = result end
  end

  if not vehicle then
    return {
      speedKmh = 0, gear = '—', x = 0, y = 0, heading = 0,
      vehicleName = 'Nenhum veículo ativo', mapName = 'ÁREA DE TESTE'
    }
  end

  local velocity = safeCall(vehicle, 'getVelocity')
  local speedKmh = 0
  if velocity then
    local ok, speed = pcall(function() return velocity:length() end)
    if ok and type(speed) == 'number' then speedKmh = math.abs(speed) * 3.6 end
  end

  local position = safeCall(vehicle, 'getPosition')
  local direction = safeCall(vehicle, 'getDirectionVector')
  local gear = '—'
  if electrics and electrics.values and electrics.values.gear then
    gear = tostring(electrics.values.gear)
  end

  local vehicleName = safeCall(vehicle, 'getJBeamFilename') or 'Veículo do jogador'
  if type(vehicleName) ~= 'string' then vehicleName = 'Veículo do jogador' end

  return {
    speedKmh = speedKmh,
    gear = gear,
    x = component(position, 'x'),
    y = component(position, 'y'),
    heading = math.deg(math.atan2(component(direction, 'x'), component(direction, 'y'))),
    vehicleName = vehicleName,
    mapName = 'ÁREA DE TESTE'
  }
end

local function publish()
  if guihooks and type(guihooks.trigger) == 'function' then
    guihooks.trigger('RoadLinkVehicleState', getState())
  end
end

function M.requestState()
  publish()
end

-- Gate minigame actions on the live game-side vehicle speed, not just the UI state.
function M.requestSnack(action)
  local state = getState()
  if state.speedKmh > 5 then
    publish()
    if guihooks and type(guihooks.trigger) == 'function' then
      guihooks.trigger('RoadLinkSnackDenied', { action = action, speedKmh = state.speedKmh })
    end
    return false
  end
  if action ~= 'start' and action ~= 'point' then return false end
  if guihooks and type(guihooks.trigger) == 'function' then
    guihooks.trigger('RoadLinkSnackAllowed', { action = action })
  end
  return true
end

function M.onUpdate(dt)
  elapsed = elapsed + (dt or 0)
  if elapsed >= SEND_INTERVAL then
    elapsed = 0
    publish()
  end
end

function M.onExtensionUnloaded()
  elapsed = 0
end

return M
