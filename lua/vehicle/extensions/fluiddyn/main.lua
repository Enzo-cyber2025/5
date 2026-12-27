-- FluidDyn main vehicle extension
-- CFD-driven aerodynamics, hydrodynamics and per-node buoyancy for BeamNG.drive
-- This Source Code Form is subject to the terms of the bCDDL, v. 1.1.
local M = {}

local cfd = require("extensions.fluiddyn.cfd")
local progress = require("extensions.fluiddyn.progress")

local MOD_TAG = "FluidDyn"
local CACHE_VERSION = 1

local cfg = {
  enabled = true,
  speedsKmh = {20, 40, 60, 80, 100, 120, 140, 160, 180, 200, 300, 400, 500, 600, 700, 900, 1200},
  fluids = {"air", "water"},
  grid = {nx = 18, ny = 10, nz = 10, maxDim = 24},
  lbm = {iterations = 300, tau = 0.8, uLattice = 0.08, lesConstant = 0.12},
  buoyancy = {enabled = true, air = true, water = true},
  runtime = {applyNodes = 8, updateRate = 100, maxForcePerNode = 200000},
  calibration = {Cd = 1.0, Cs = 1.0, Cl = 1.0, CmRoll = 1.0, CmPitch = 1.0, CmYaw = 1.0},
  solver = "pressure",   -- "pressure" (fast surface integration) or "lbm" (field solve)
  pressure = {groundHeight = 0.5, Cp = 1.0, Cpb = 0.2, Cf = 0.0045},
  cache = {dir = "/settings/fluiddyn/cache"},
  cfdof = {enabled = true, dir = "/settings/fluiddyn/cfdof", prefer = true, exportStl = true},
  progress = {show = true, hudTtl = 2.5, hudInterval = 1.5, toastOnComplete = true, toastOnLoad = false},
}

local state = {
  active = false,
  locked = false,
  phase = "idle",
  hash = nil,
  vehicleName = "",
  modelKey = "",
  mesh = nil,
  cache = nil,
  sim = nil,
  progress = 0,
  lastError = nil,
  forceA = {x = 0, y = 0, z = 0},
  forceB = {x = 0, y = 0, z = 0},
  selected = {},
  buoyNodes = {},
  physicsCounter = 0,
}

local function v3(x, y, z)
  return vec3(x or 0, y or 0, z or 0)
end

local function loadConfig()
  local path = "/settings/fluiddyn/config.json"
  local data = jsonReadFile(path)
  if type(data) == "table" then
    for k, v in pairs(data) do
      if type(v) == "table" and type(cfg[k]) == "table" then
        for k2, v2 in pairs(v) do cfg[k][k2] = v2 end
      else
        cfg[k] = v
      end
    end
  end
end

-- Best-effort model folder name ("pickup", "etk800", ...), used to track how many
-- distinct vehicles of the game have been simulated.
local function getModelKey()
  local candidates = {
    v.config and v.config.vehicleDirectory,
    v.data.information and v.data.information.vehicleDirectory,
    v.data.information and v.data.information.name,
  }
  for _, c in ipairs(candidates) do
    if type(c) == "string" and c ~= "" then
      local cleaned = c:gsub("\\", "/"):gsub("/+$", "")
      local last = cleaned:match("([^/]+)$")
      if last and last ~= "" then return last end
    end
  end
  return "unknown"
end

local function getSignature()
  local parts = {}
  if v.config and v.config.parts then
    for k, val in pairs(v.config.parts) do
      table.insert(parts, tostring(k) .. "=" .. tostring(val))
    end
  end
  table.sort(parts)
  local name = (v.data.information and (v.data.information.name or v.data.information.vehicleDirectory)) or "unknown"
  local dir = (v.config and v.config.vehicleDirectory) or ""
  local sig = name .. "|" .. dir .. "|" .. table.concat(parts, ",")
  return sig, cfd.hash(sig)
end

-- Loads results produced offline by CfdOF/OpenFOAM (see tools/cfdof_sweep.py).
-- Returns a cache-shaped table or nil.
local function loadCfdofResults(hash)
  if not cfg.cfdof.enabled then return nil end
  local path = cfg.cfdof.dir .. "/" .. hash .. ".json"
  if not FS:fileExists(path) then return nil end
  local data = jsonReadFile(path)
  if type(data) ~= "table" or data.source ~= "cfdof" then return nil end
  local measured = data.measured
  if type(measured) ~= "table" then return nil end

  local polys = {}
  local r2 = {}
  local xsCache = {}
  for _, fluidName in ipairs(cfg.fluids) do
    local bucket = measured[fluidName]
    if type(bucket) == "table" and type(bucket.xs) == "table" and #bucket.xs >= 2 then
      polys[fluidName] = {}
      r2[fluidName] = {}
      xsCache[fluidName] = bucket.xs
      for name, ys in pairs(bucket) do
        if name ~= "xs" and type(ys) == "table" and #ys == #bucket.xs then
          local degree = math.min(3, #bucket.xs - 1)
          local coeffs, fitR2 = cfd.fitPolynomial(bucket.xs, ys, degree)
          if coeffs then
            polys[fluidName][name] = coeffs
            r2[fluidName][name] = fitR2
          end
        end
      end
    end
  end

  if next(polys) == nil then return nil end
  return {
    version = CACHE_VERSION,
    hash = hash,
    vehicle = data.vehicle,
    source = "cfdof",
    testedAt = data.testedAt or os.time(),
    solver = data.solver or "CfdOF / OpenFOAM",
    polys = polys,
    r2 = r2,
    measured = measured,
  }
end

local function cachePath(hash)
  return cfg.cache.dir .. "/" .. hash .. ".json"
end

local function loadCache(hash)
  local path = cachePath(hash)
  if not FS:fileExists(path) then return nil end
  local data = jsonReadFile(path)
  if type(data) ~= "table" then return nil end
  if data.version ~= CACHE_VERSION then return nil end
  if data.hash ~= hash then return nil end
  return data
end

local function saveCache(hash, data)
  local dir = cfg.cache.dir
  if not FS:directoryExists(dir) then FS:directoryCreate(dir) end
  local path = cachePath(hash)
  local ok = jsonWriteFile(path, data, true, 6, true)
  if not ok then
    log("E", MOD_TAG, "failed to write cache " .. path)
    return false
  end
  local manifestPath = dir .. "/manifest.json"
  local manifest = jsonReadFile(manifestPath) or {version = CACHE_VERSION, tested = {}}
  manifest.tested = manifest.tested or {}
  manifest.tested[hash] = {vehicle = data.vehicle, testedAt = os.time()}
  jsonWriteFile(manifestPath, manifest, true, 6, true)
  return true
end

local function freezeVehicle(locked)
  if obj.setSleepingEnabled then
    obj:setSleepingEnabled(locked)
  end
  if locked then
    if input and input.state then
      for _, name in ipairs({"throttle", "brake", "steering", "parkingbrake", "clutch"}) do
        if input.state[name] then input.state[name].val = 0 end
      end
    end
    if electrics and electrics.values then
      electrics.values.throttle = 0
      electrics.values.brake = 0
      electrics.values.steering = 0
      electrics.values.parkingbrake = 1
    end
  else
    if obj.setSleepingEnabled then obj:setSleepingEnabled(false) end
  end
end

local function computeBuoyancy(mesh)
  local out = {}
  local n = #mesh.nodes
  local cap = 1500
  local step = 1
  if n > cap then step = math.ceil(n / cap) end
  for i = 1, n, step do
    local ni = mesh.nodes[i]
    local dists = {}
    for j = 1, n, step do
      if i ~= j then
        local nj = mesh.nodes[j]
        local dx = ni.lx - nj.lx
        local dy = ni.ly - nj.ly
        local dz = ni.lz - nj.lz
        dists[#dists + 1] = math.sqrt(dx * dx + dy * dy + dz * dz)
      end
    end
    table.sort(dists)
    local k = math.min(6, #dists)
    local sum = 0
    for j = 1, k do sum = sum + dists[j] end
    local r = (k > 0 and sum / k or 0.1) / 2
    local vol = (4 / 3) * math.pi * r * r * r
    local mass = ni.mass or 1
    local density = vol > 1e-9 and mass / vol or 1000
    out[#out + 1] = {cid = ni.cid, mass = mass, volume = vol, density = density, area = ni.area or 0}
  end
  return out
end

local function selectForceNodes(mesh, K)
  local nodes = mesh.nodes
  local n = #nodes
  K = math.min(K, n)
  local selected = {}
  local used = {}
  local best = 1
  local bestD = math.huge
  for i = 1, n do
    local dx = nodes[i].lx - mesh.cg.x
    local dy = nodes[i].ly - mesh.cg.y
    local dz = nodes[i].lz - mesh.cg.z
    local d = dx * dx + dy * dy + dz * dz
    if d < bestD then bestD = d; best = i end
  end
  selected[1] = best
  used[best] = true
  for k = 2, K do
    local far = -1
    local farD = -1
    for i = 1, n do
      if not used[i] then
        local minD = math.huge
        for j = 1, #selected do
          local s = nodes[selected[j]]
          local dx = nodes[i].lx - s.lx
          local dy = nodes[i].ly - s.ly
          local dz = nodes[i].lz - s.lz
          local d = dx * dx + dy * dy + dz * dz
          if d < minD then minD = d end
        end
        if minD > farD then farD = minD; far = i end
      end
    end
    if far < 1 then break end
    selected[#selected + 1] = far
    used[far] = true
  end
  local totalArea = 0
  for _, idx in ipairs(selected) do totalArea = totalArea + (nodes[idx].area or 0) end
  if totalArea < 1e-9 then totalArea = #selected end
  local out = {}
  for _, idx in ipairs(selected) do
    local node = nodes[idx]
    local w = (node.area or 0) / totalArea
    if w < 1e-6 then w = 1 / #selected end
    out[#out + 1] = {
      cid = node.cid,
      idx = idx,
      w = w,
      rx = node.lx - mesh.cg.x,
      ry = node.ly - mesh.cg.y,
      rz = node.lz - mesh.cg.z,
    }
  end
  local sumW = 0
  for _, s in ipairs(out) do sumW = sumW + s.w end
  for _, s in ipairs(out) do s.w = s.w / sumW end
  return out
end

local function computeForceDistribution(F, M, selected)
  local S0 = 0
  local S1 = {x = 0, y = 0, z = 0}
  local S2 = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}}
  for _, s in ipairs(selected) do
    local w = s.w
    S0 = S0 + w
    S1.x = S1.x + w * s.rx
    S1.y = S1.y + w * s.ry
    S1.z = S1.z + w * s.rz
    local r2 = s.rx * s.rx + s.ry * s.ry + s.rz * s.rz
    S2[1][1] = S2[1][1] + w * (r2 - s.rx * s.rx)
    S2[1][2] = S2[1][2] + w * (-s.rx * s.ry)
    S2[1][3] = S2[1][3] + w * (-s.rx * s.rz)
    S2[2][1] = S2[2][1] + w * (-s.ry * s.rx)
    S2[2][2] = S2[2][2] + w * (r2 - s.ry * s.ry)
    S2[2][3] = S2[2][3] + w * (-s.ry * s.rz)
    S2[3][1] = S2[3][1] + w * (-s.rz * s.rx)
    S2[3][2] = S2[3][2] + w * (-s.rz * s.ry)
    S2[3][3] = S2[3][3] + w * (r2 - s.rz * s.rz)
  end
  local A = {}
  for i = 1, 6 do
    A[i] = {}
    for j = 1, 6 do A[i][j] = 0 end
  end
  A[1][1] = S0
  A[2][2] = S0
  A[3][3] = S0
  A[1][5] = S1.z
  A[1][6] = -S1.y
  A[2][4] = -S1.z
  A[2][6] = S1.x
  A[3][4] = S1.y
  A[3][5] = -S1.x
  A[4][2] = -S1.z
  A[4][3] = S1.y
  A[5][1] = S1.z
  A[5][3] = -S1.x
  A[6][1] = -S1.y
  A[6][2] = S1.x
  for i = 1, 3 do
    for j = 1, 3 do A[3 + i][3 + j] = S2[i][j] end
  end
  for i = 1, 6 do A[i][i] = A[i][i] + 1e-9 end
  local b = {F.x, F.y, F.z, M.x, M.y, M.z}
  local x = cfd.solveLinear(A, b)
  if not x then return nil end
  return {a = {x = x[1], y = x[2], z = x[3]}, b = {x = x[4], y = x[5], z = x[6]}}
end

local function prepareRuntime()
  if not state.mesh or not state.cache then return end
  local buoy = state.cache.buoyancy or {}
  local byCid = {}
  for _, b in ipairs(buoy) do byCid[b.cid] = b end
  local nodes = {}
  for i = 1, #state.mesh.nodes do
    local n = state.mesh.nodes[i]
    local b = byCid[n.cid]
    if b then
      nodes[#nodes + 1] = {cid = n.cid, area = n.area or 0, volume = b.volume or 0, density = b.density or 1000}
    end
  end
  table.sort(nodes, function(a, b) return a.area > b.area end)
  state.buoyNodes = {}
  for i = 1, math.min(200, #nodes) do
    state.buoyNodes[#state.buoyNodes + 1] = nodes[i]
  end
  state.selected = selectForceNodes(state.mesh, cfg.runtime.applyNodes)
end

local function showVehicleProgress()
  if not cfg.progress.show then return end
  local sim = state.sim
  if not sim then return end
  local totalSteps = #cfg.fluids * #cfg.speedsKmh
  local done = (sim.fluidIndex - 1) * #cfg.speedsKmh + (sim.speedIndex - 1)
  progress.showText(progress.vehicleText(state.vehicleName, done, totalSteps), cfg.progress.hudTtl)
end

local function startSimulation(mesh, hash, sig)
  state.locked = true
  state.active = false
  state.phase = "voxelize"
  state.hash = hash
  state.vehicleName = (v.data.information and v.data.information.name) or "unknown"
  state.modelKey = getModelKey()
  state.mesh = mesh
  state.sim = {
    hash = hash,
    sig = sig,
    mesh = mesh,
    grid = nil,
    fluidIndex = 1,
    speedIndex = 1,
    arrays = {air = {}, water = {}},
    results = {},
    startTime = os.clock(),
    hudTimer = 0,
  }
  freezeVehicle(true)
  log("I", MOD_TAG, "Starting CFD simulation for " .. state.vehicleName .. " (" .. hash .. ")")
  if cfg.progress.show then
    progress.showText(progress.vehicleText(state.vehicleName, 0, #cfg.fluids * #cfg.speedsKmh), cfg.progress.hudTtl)
  end
end

local function updateSimulation(dt)
  local sim = state.sim
  if not sim then return end
  if cfg.progress.show then
    sim.hudTimer = (sim.hudTimer or 0) + (dt or 0)
    if sim.hudTimer >= cfg.progress.hudInterval then
      sim.hudTimer = 0
      showVehicleProgress()
    end
  end
  if state.phase == "voxelize" then
    if cfg.solver == "lbm" then
      local grid, err = cfd.voxelize(sim.mesh, cfg.grid)
      if not grid then
        log("E", MOD_TAG, "voxelize failed: " .. tostring(err))
        state.phase = "error"
        state.lastError = err
        freezeVehicle(false)
        return
      end
      sim.grid = grid
      log("I", MOD_TAG, "Grid: " .. grid.nx .. "x" .. grid.ny .. "x" .. grid.nz .. " dx=" .. string.format("%.4f", grid.dx))
    end
    state.phase = "simulate"
  elseif state.phase == "simulate" then
    local fluidName = cfg.fluids[sim.fluidIndex]
    local fluid = fluidName == "air" and {rho = 1.225, nu = 1.5e-5} or {rho = 1000, nu = 1.0e-6}
    local speed = cfg.speedsKmh[sim.speedIndex]
    local U = speed / 3.6
    local res
    if cfg.solver == "lbm" then
      local uL = math.min(0.1, math.max(0.005, U / 100 * cfg.lbm.uLattice))
      res = cfd.runLBM(sim.grid, {tau = cfg.lbm.tau, uLattice = uL, iterations = cfg.lbm.iterations,
        calibration = cfg.calibration, lesConstant = cfg.lbm.lesConstant})
    else
      res = cfd.solveSurfacePressure(sim.mesh, {
        speed = U, rho = fluid.rho, nu = fluid.nu,
        groundHeight = cfg.pressure.groundHeight,
        wind = {x = -1, y = 0, z = 0},
        calibration = cfg.calibration,
      })
    end
    local arr = sim.arrays[fluidName]
    arr.Cd = arr.Cd or {}
    arr.Cd[#arr.Cd + 1] = res.Cd
    arr.Cs = arr.Cs or {}
    arr.Cs[#arr.Cs + 1] = res.Cs
    arr.Cl = arr.Cl or {}
    arr.Cl[#arr.Cl + 1] = res.Cl
    arr.CmRoll = arr.CmRoll or {}
    arr.CmRoll[#arr.CmRoll + 1] = res.CmRoll
    arr.CmPitch = arr.CmPitch or {}
    arr.CmPitch[#arr.CmPitch + 1] = res.CmPitch
    arr.CmYaw = arr.CmYaw or {}
    arr.CmYaw[#arr.CmYaw + 1] = res.CmYaw
    state.progress = (sim.fluidIndex - 1) * #cfg.speedsKmh + sim.speedIndex
    local total = #cfg.fluids * #cfg.speedsKmh
    log("I", MOD_TAG, string.format("CFD %s %d km/h: Cd=%.4f Cl=%.4f Cs=%.4f (%.0f%%)", fluidName, speed, res.Cd, res.Cl, res.Cs, 100 * state.progress / total))
    sim.speedIndex = sim.speedIndex + 1
    if sim.speedIndex > #cfg.speedsKmh then
      sim.speedIndex = 1
      sim.fluidIndex = sim.fluidIndex + 1
      if sim.fluidIndex > #cfg.fluids then
        state.phase = "fit"
        sim.fluidIndex = 1
      end
    end
  elseif state.phase == "fit" then
    local xs = {}
    for i, s in ipairs(cfg.speedsKmh) do xs[i] = s / 3.6 end
    local polys = {}
    local r2s = {}
    for _, fluidName in ipairs(cfg.fluids) do
      local arr = sim.arrays[fluidName]
      polys[fluidName] = {}
      r2s[fluidName] = {}
      for name, ys in pairs(arr) do
        local coeffs, r2 = cfd.fitPolynomial(xs, ys, 3)
        polys[fluidName][name] = coeffs
        r2s[fluidName][name] = r2
      end
    end
    sim.results.polys = polys
    sim.results.r2 = r2s
    state.phase = "save"
  elseif state.phase == "save" then
    local data = {
      version = CACHE_VERSION,
      hash = sim.hash,
      vehicle = state.vehicleName,
      sig = sim.sig,
      testedAt = os.time(),
      mesh = {
        nodes = #sim.mesh.nodes,
        triangles = #sim.mesh.triangles,
        sizeX = sim.mesh.sizeX,
        sizeY = sim.mesh.sizeY,
        sizeZ = sim.mesh.sizeZ,
        frontalArea = (sim.grid and sim.grid.frontalArea) or sim.mesh.frontalArea,
      },
      polys = sim.results.polys,
      r2 = sim.results.r2,
      buoyancy = computeBuoyancy(sim.mesh),
      config = cfg,
    }
    saveCache(sim.hash, data)
    state.cache = data
    state.active = true
    state.locked = false
    state.phase = "done"
    freezeVehicle(false)
    prepareRuntime()
    local stats = progress.markTested(state.modelKey or "unknown", state.vehicleName, sim.hash)
    log("I", MOD_TAG, "CFD simulation complete for " .. state.vehicleName .. " (" .. sim.hash .. ")")
    if cfg.progress.toastOnComplete then
      progress.toast(string.format("%s concluido - %d/%d veiculos testados (%s)",
        state.vehicleName, stats.tested, stats.total, string.format("%.1f%%", stats.pct)), "FluidDyn CFD")
    end
  end
end

local function applyAeroForces(dt)
  if not state.active or state.locked then return end
  local vel = obj:getVelocity()
  local flow = vec3(0, 0, 0)
  if obj.getFlow then
    local ok, res = pcall(function() return obj:getFlow() end)
    if ok and res then flow = res end
  end
  local airspeed = vel - flow
  local speed = airspeed:length()
  if speed < 0.1 then return end
  local airDir = airspeed:normalized()
  local up = obj:getDirectionVectorUp()
  local right
  if obj.getDirectionVectorRight then
    right = obj:getDirectionVectorRight()
  else
    right = airDir:cross(up)
  end
  local evalPoly = cfd.evalPoly
  local rho = obj:getAirDensity() or 1.225
  local q = 0.5 * rho * speed * speed
  local A = state.mesh and state.mesh.frontalArea or 1
  local L = state.mesh and state.mesh.sizeX or 1
  local polys = state.cache.polys.air
  local Cd = evalPoly(polys, "Cd", speed)
  local Cl = evalPoly(polys, "Cl", speed)
  local Cs = evalPoly(polys, "Cs", speed)
  local CmRoll = evalPoly(polys, "CmRoll", speed)
  local CmPitch = evalPoly(polys, "CmPitch", speed)
  local CmYaw = evalPoly(polys, "CmYaw", speed)
  local F = vec3(0, 0, 0)
  F = F + airDir * (-q * A * Cd)
  F = F + up * (q * A * Cl)
  F = F + right * (q * A * Cs)
  local M = vec3(0, 0, 0)
  M = M + right * (q * A * L * CmRoll)
  M = M + up * (q * A * L * CmPitch)
  M = M + airDir * (q * A * L * CmYaw)
  local nativeF = vec3(0, 0, 0)
  local nativeM = vec3(0, 0, 0)
  local okF, resF = pcall(function() return obj:calcTotalAeroForces() end)
  if okF and resF then
    if type(resF) == "table" then
      nativeF = vec3(resF.x or 0, resF.y or 0, resF.z or 0)
    else
      nativeF = resF
    end
  end
  local okM, resM = pcall(function() return obj:calcTotalAeroTorque() end)
  if okM and resM then
    if type(resM) == "table" then
      nativeM = vec3(resM.x or 0, resM.y or 0, resM.z or 0)
    else
      nativeM = resM
    end
  end
  F = F - nativeF
  M = M - nativeM
  local dist = computeForceDistribution(F, M, state.selected)
  if not dist then return end
  state.forceA = dist.a
  state.forceB = dist.b
end

local function onPhysicsStep(dt)
  if not state.active or state.locked then return end
  state.physicsCounter = state.physicsCounter + 1
  local a = state.forceA
  local b = state.forceB
  if a and b then
    for _, s in ipairs(state.selected) do
      local bx = b.y * s.rz - b.z * s.ry
      local by = b.z * s.rx - b.x * s.rz
      local bz = b.x * s.ry - b.y * s.rx
      local fx = s.w * (a.x + bx)
      local fy = s.w * (a.y + by)
      local fz = s.w * (a.z + bz)
      local mag = math.sqrt(fx * fx + fy * fy + fz * fz)
      if mag > cfg.runtime.maxForcePerNode then
        local scale = cfg.runtime.maxForcePerNode / mag
        fx = fx * scale
        fy = fy * scale
        fz = fz * scale
      end
      obj:applyForceVector(s.cid, vec3(fx, fy, fz))
    end
  end
  if cfg.buoyancy.enabled and state.cache and state.cache.buoyancy then
    local rhoWater = 1000
    local rhoAir = obj:getAirDensity() or 1.225
    local g = 9.81
    for _, b in ipairs(state.buoyNodes) do
      local inWater = false
      local ok, res = pcall(function() return obj:inWater(b.cid) end)
      if ok and res then inWater = true end
      if inWater then
        local net = (rhoWater - b.density) * b.volume * g
        obj:applyForceVector(b.cid, vec3(0, 0, net))
      elseif cfg.buoyancy.air then
        local net = (rhoAir - b.density) * b.volume * g
        obj:applyForceVector(b.cid, vec3(0, 0, net))
      end
    end
  end
end

local function updateGFX(dt)
  if state.locked and state.phase ~= "done" and state.phase ~= "error" then
    updateSimulation(dt)
    if input and input.state then
      for _, name in ipairs({"throttle", "brake", "steering", "parkingbrake", "clutch"}) do
        if input.state[name] then input.state[name].val = 0 end
      end
    end
    if electrics and electrics.values then
      electrics.values.throttle = 0
      electrics.values.brake = 0
      electrics.values.steering = 0
      electrics.values.parkingbrake = 1
    end
  elseif state.active then
    applyAeroForces(dt)
  end
end

local function onInit()
  loadConfig()
  if not cfg.enabled then return end
  local sig, hash = getSignature()
  local cache = loadCache(hash)
  local mesh, err = cfd.buildMesh(v.data, obj)
  if not mesh then
    log("I", MOD_TAG, "Ignoring " .. (v.data.information and v.data.information.name or "vehicle") .. ": " .. tostring(err))
    return
  end
  state.mesh = mesh
  state.hash = hash
  state.vehicleName = (v.data.information and v.data.information.name) or "unknown"
  state.modelKey = getModelKey()
  progress.rescan()

  -- export the mesh so it can be validated offline with CfdOF/OpenFOAM
  if cfg.cfdof.exportStl and type(writeFile) == "function" then
    local stlDir = "/settings/fluiddyn/meshes"
    if not FS:directoryExists(stlDir) then FS:directoryCreate(stlDir) end
    local bytes, err = cfd.exportSTL(mesh, stlDir .. "/" .. hash .. ".stl", {name = state.vehicleName})
    if bytes then
      log("I", MOD_TAG, "Exported mesh for offline CFD: " .. stlDir .. "/" .. hash .. ".stl (" .. bytes .. " bytes)")
    else
      log("W", MOD_TAG, "STL export failed: " .. tostring(err))
    end
  end

  local cfdof = loadCfdofResults(hash)
  if cfdof and cfg.cfdof.prefer then
    cache = cfdof
    log("I", MOD_TAG, "Using CfdOF/OpenFOAM results for " .. state.vehicleName)
  end

  if cache then
    state.cache = cache
    state.active = true
    state.locked = false
    state.phase = "done"
    log("I", MOD_TAG, "Loaded cached CFD for " .. state.vehicleName .. " (" .. hash .. ")")
    local stats = progress.markTested(state.modelKey, state.vehicleName, hash)
    if cfg.progress.show then
      progress.showText(string.format("FluidDyn CFD | %s (cache) | %d/%d veiculos testados (%s)",
        state.vehicleName, stats.tested, stats.total, string.format("%.1f%%", stats.pct)), cfg.progress.hudTtl)
    end
  else
    startSimulation(mesh, hash, sig)
  end
  prepareRuntime()
end

local function onExtensionLoaded()
  log("I", MOD_TAG, "Extension loaded")
  if enablePhysicsStepHook then enablePhysicsStepHook() end
end

local function onReset()
  if state.cache then
    state.active = true
    state.locked = false
  end
end

function M.dump()
  return {
    active = state.active,
    locked = state.locked,
    phase = state.phase,
    hash = state.hash,
    vehicle = state.vehicleName,
    model = state.modelKey,
    progress = state.progress,
    overall = progress.stats(),
    source = (state.cache and state.cache.source) or (cfg.solver or "unknown"),
    cache = state.cache,
  }
end

-- Console helper: shows the overall completion percentage of all vehicles.
function M.showProgress()
  local stats = progress.stats()
  local text = string.format("FluidDyn CFD: %d/%d veiculos testados (%.1f%%) - %d pendentes",
    stats.tested, stats.total, stats.pct, stats.pending)
  if cfg.progress.show then progress.show(nil, 5) end
  log("I", MOD_TAG, text)
  return stats
end

M.onInit = onInit
M.onExtensionLoaded = onExtensionLoaded
M.updateGFX = updateGFX
M.onPhysicsStep = onPhysicsStep
M.onReset = onReset
M.dump = M.dump
M.showProgress = M.showProgress
M.progressStats = function() return progress.stats() end

return M
