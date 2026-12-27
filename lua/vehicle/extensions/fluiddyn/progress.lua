-- FluidDyn progress tracker
-- Shared manifest of tested vehicle models + on-screen progress display.
-- This Source Code Form is subject to the terms of the bCDDL, v. 1.1.

local M = {}

local MANIFEST_PATH = "/settings/fluiddyn/manifest.json"
local MANIFEST_DIR = "/settings/fluiddyn"
local MANIFEST_VERSION = 1
local SCAN_ROOT = "/vehicles"
local SCAN_INTERVAL = 20

local data = nil
local lastScan = -math.huge

local function now()
  return os.time()
end

local function countKeys(t)
  local n = 0
  if type(t) == "table" then
    for _ in pairs(t) do n = n + 1 end
  end
  return n
end

local function readManifest()
  if not FS:fileExists(MANIFEST_PATH) then return nil end
  local ok, d = pcall(jsonReadFile, MANIFEST_PATH)
  if not ok or type(d) ~= "table" then return nil end
  return d
end

local function writeManifest(d)
  if not FS:directoryExists(MANIFEST_DIR) then FS:directoryCreate(MANIFEST_DIR) end
  local ok = pcall(jsonWriteFile, MANIFEST_PATH, d, true, 6, true)
  return ok
end

-- Lists every vehicle model folder available in the virtual FS (stock + mods).
local function scanModels()
  local models = {}
  local ok, dirs = pcall(function() return FS:directoryList(SCAN_ROOT, false, true) end)
  if ok and type(dirs) == "table" then
    for _, path in ipairs(dirs) do
      local name = tostring(path):match("([^/]+)$")
      if name and name ~= "" and name ~= "." and name ~= ".." then
        models[name] = true
      end
    end
  end
  if next(models) == nil then
    local ok2, files = pcall(function() return FS:findFiles(SCAN_ROOT, "*.jbeam", -1) end)
    if ok2 and type(files) == "table" then
      for _, path in ipairs(files) do
        local model = tostring(path):match("([^/]+)/[^/]+%.jbeam$")
        if model then models[model] = true end
      end
    end
  end
  return models
end

local function ensure(force)
  if data and not force and (now() - lastScan) < SCAN_INTERVAL then return data end
  local fresh = readManifest()
  if not fresh or fresh.version ~= MANIFEST_VERSION then
    fresh = {version = MANIFEST_VERSION, total = 0, tested = {}, models = {}}
  end
  fresh.tested = fresh.tested or {}
  fresh.models = fresh.models or {}

  local scanned = scanModels()
  for name in pairs(scanned) do fresh.models[name] = true end
  local scannedCount = countKeys(scanned)
  fresh.total = math.max(scannedCount, countKeys(fresh.models))

  data = fresh
  lastScan = now()
  writeManifest(data)
  return data
end

function M.stats()
  local d = ensure(false)
  local total = d.total or 0
  local tested = countKeys(d.tested)
  if total < tested then total = tested end
  local pct = (total > 0) and (tested / total * 100) or 0
  return {total = total, tested = tested, pct = pct, pending = math.max(0, total - tested)}
end

-- Marks a vehicle model as fully simulated and returns the updated stats.
function M.markTested(modelKey, name, hash)
  local d = ensure(false)
  d.tested[tostring(modelKey)] = {name = name, hash = hash, testedAt = now()}
  writeManifest(d)
  return M.stats()
end

function M.isTested(modelKey)
  local d = ensure(false)
  return d.tested[tostring(modelKey)] ~= nil
end

function M.rescan()
  return ensure(true)
end

local function pctText(pct)
  if pct >= 99.95 then return "100%" end
  return string.format("%.1f%%", pct)
end

function M.text(prefix)
  local s = M.stats()
  local base = string.format("%d/%d veiculos testados (%s)", s.tested, s.total, pctText(s.pct))
  if prefix and prefix ~= "" then
    return "FluidDyn CFD | " .. prefix .. " | " .. base
  end
  return "FluidDyn CFD | " .. base
end

local function emit(text, ttl)
  local ok = pcall(function() return guihooks.message(text, ttl or 2.5, "FluidDyn", "info") end)
  if not ok then
    log("I", "FluidDyn", text)
  end
  return text
end

-- On-screen message (HUD style, refreshed by the caller).
function M.show(prefix, ttl)
  return emit(M.text(prefix), ttl)
end

-- Displays an already formatted line (used for the per-vehicle progress).
function M.showText(text, ttl)
  return emit(text, ttl)
end

-- Toast notification (milestones).
function M.toast(message, title)
  local ok = pcall(function() return ui_toast(message, title or "FluidDyn", "info") end)
  if not ok then
    log("I", "FluidDyn", tostring(message))
  end
end

-- Per-vehicle progress line: "simulando <car> 42% (10/24) | 12/240 testados (5%)"
function M.vehicleText(vehicleName, done, totalSteps)
  local s = M.stats()
  local vehPct = (totalSteps > 0) and (done / totalSteps * 100) or 0
  return string.format("FluidDyn CFD | %s %s | %d/%d (%s) | %d/%d veiculos testados (%s)",
    vehicleName or "veiculo", string.format("%.0f%%", vehPct),
    done, totalSteps, pctText(vehPct),
    s.tested, s.total, pctText(s.pct))
end

return M
