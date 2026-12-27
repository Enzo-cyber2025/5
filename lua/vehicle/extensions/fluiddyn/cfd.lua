-- FluidDyn CFD solver
-- D3Q15 lattice Boltzmann + mesh voxelization + coefficient fitting
-- This Source Code Form is subject to the terms of the bCDDL, v. 1.1.
local M = {}

local floor = math.floor
local sqrt = math.sqrt
local pi = math.pi
local huge = math.huge

-- D3Q15 lattice (1-based direction indices 1..15)
local cx = {0, 1,-1, 0, 0, 0, 0, 1, 1, 1, 1,-1,-1,-1,-1}
local cy = {0, 0, 0, 1,-1, 0, 0, 1, 1,-1,-1, 1, 1,-1,-1}
local cz = {0, 0, 0, 0, 0, 1,-1, 1,-1, 1,-1, 1,-1, 1,-1}
local w  = {2/9, 1/9,1/9,1/9,1/9,1/9,1/9, 1/72,1/72,1/72,1/72,1/72,1/72,1/72,1/72}
local opp = {1, 3,2,5,4,7,6,15,14,13,12,11,10,9,8}

function M.hash(str)
  local h = 2166136261
  for i = 1, #str do
    h = h ~ string.byte(str, i)
    h = (h * 16777619) % 4294967296
  end
  return string.format("%08x", h)
end

function M.buildMesh(vdata, obj)
  local nodes = {}
  local nodeMap = {}
  local nodeList = vdata.nodes or {}
  local totalMass = 0
  local sum = {x = 0, y = 0, z = 0}
  local minx, miny, minz = huge, huge, huge
  local maxx, maxy, maxz = -huge, -huge, -huge
  for k, n in pairs(nodeList) do
    if type(n) == "table" then
      local cid = tonumber(k)
      if cid then
        local posOk, pos = pcall(function() return obj:getNodePosition(cid) end)
        if posOk and pos then
          local mass = n.nodeWeight and tonumber(n.nodeWeight) or 1
          local x, y, z = pos.x or 0, pos.y or 0, pos.z or 0
          local idx = #nodes + 1
          local area = 0.1
          if n.beamCount then area = 0.05 + math.min(0.5, n.beamCount * 0.02) end
          nodes[idx] = {
            cid = cid,
            idx = k,
            x = x,
            y = y,
            z = z,
            mass = mass,
            area = area,
            group = n.group or "",
          }
          nodeMap[cid] = idx
          if x < minx then minx = x end
          if x > maxx then maxx = x end
          if y < miny then miny = y end
          if y > maxy then maxy = y end
          if z < minz then minz = z end
          if z > maxz then maxz = z end
          sum.x = sum.x + x * mass
          sum.y = sum.y + y * mass
          sum.z = sum.z + z * mass
          totalMass = totalMass + mass
        end
      end
    end
  end
  if #nodes == 0 then return nil, "no nodes" end
  if not vdata.triangles then return nil, "no triangles section" end
  if totalMass <= 0 then totalMass = 1 end

  local f = obj:getDirectionVector()
  local u = obj:getDirectionVectorUp()
  local r = u:cross(f)
  f = f:normalized()
  u = u:normalized()
  r = r:normalized()

  local cg = {x = sum.x / totalMass, y = sum.y / totalMass, z = sum.z / totalMass}
  for _, n in ipairs(nodes) do
    local dx = n.x - cg.x
    local dy = n.y - cg.y
    local dz = n.z - cg.z
    n.lx = dx * f.x + dy * f.y + dz * f.z
    n.ly = dx * r.x + dy * r.y + dz * r.z
    n.lz = dx * u.x + dy * u.y + dz * u.z
  end

  local minx2, miny2, minz2 = huge, huge, huge
  local maxx2, maxy2, maxz2 = -huge, -huge, -huge
  for _, n in ipairs(nodes) do
    if n.lx < minx2 then minx2 = n.lx end
    if n.lx > maxx2 then maxx2 = n.lx end
    if n.ly < miny2 then miny2 = n.ly end
    if n.ly > maxy2 then maxy2 = n.ly end
    if n.lz < minz2 then minz2 = n.lz end
    if n.lz > maxz2 then maxz2 = n.lz end
  end

  local sizeX = math.max(0.1, maxx2 - minx2)
  local sizeY = math.max(0.1, maxy2 - miny2)
  local sizeZ = math.max(0.1, maxz2 - minz2)

  local tris = {}
  local triList = vdata.triangles or {}
  for k, t in pairs(triList) do
    if type(t) == "table" and t.node1 and t.node2 and t.node3 then
      local i1 = nodeMap[t.node1]
      local i2 = nodeMap[t.node2]
      local i3 = nodeMap[t.node3]
      if i1 and i2 and i3 then
        local n1, n2, n3 = nodes[i1], nodes[i2], nodes[i3]
        local ax, ay, az = n2.lx - n1.lx, n2.ly - n1.ly, n2.lz - n1.lz
        local bx, by, bz = n3.lx - n1.lx, n3.ly - n1.ly, n3.lz - n1.lz
        local nxv = ay * bz - az * by
        local nyv = az * bx - ax * bz
        local nzv = ax * by - ay * bx
        local len = sqrt(nxv * nxv + nyv * nyv + nzv * nzv)
        local area = len * 0.5
        if len > 1e-12 then
          nxv, nyv, nzv = nxv / len, nyv / len, nzv / len
        end
        tris[#tris + 1] = {
          i1 = i1, i2 = i2, i3 = i3,
          x1 = n1.lx, y1 = n1.ly, z1 = n1.lz,
          x2 = n2.lx, y2 = n2.ly, z2 = n2.lz,
          x3 = n3.lx, y3 = n3.ly, z3 = n3.lz,
          nx = nxv, ny = nyv, nz = nzv, area = area,
          cx = (n1.lx + n2.lx + n3.lx) / 3,
          cy = (n1.ly + n2.ly + n3.ly) / 3,
          cz = (n1.lz + n2.lz + n3.lz) / 3,
        }
      end
    end
  end

  if #tris == 0 then
    for i = 1, math.min(#nodes, 60), 3 do
      if nodes[i + 2] then
        local n1, n2, n3 = nodes[i], nodes[i + 1], nodes[i + 2]
        local ax, ay, az = n2.lx - n1.lx, n2.ly - n1.ly, n2.lz - n1.lz
        local bx, by, bz = n3.lx - n1.lx, n3.ly - n1.ly, n3.lz - n1.lz
        local nxv = ay * bz - az * by
        local nyv = az * bx - ax * bz
        local nzv = ax * by - ay * bx
        local len = sqrt(nxv * nxv + nyv * nyv + nzv * nzv)
        local area = len * 0.5
        if len > 1e-12 then
          nxv, nyv, nzv = nxv / len, nyv / len, nzv / len
        end
        tris[#tris + 1] = {
          i1 = i, i2 = i + 1, i3 = i + 2,
          x1 = n1.lx, y1 = n1.ly, z1 = n1.lz,
          x2 = n2.lx, y2 = n2.ly, z2 = n2.lz,
          x3 = n3.lx, y3 = n3.ly, z3 = n3.lz,
          nx = nxv, ny = nyv, nz = nzv, area = area,
          cx = (n1.lx + n2.lx + n3.lx) / 3,
          cy = (n1.ly + n2.ly + n3.ly) / 3,
          cz = (n1.lz + n2.lz + n3.lz) / 3,
        }
      end
    end
  end

  local nodeArea = {}
  local nodeNX, nodeNY, nodeNZ = {}, {}, {}
  for _, t in ipairs(tris) do
    for _, idx in ipairs({t.i1, t.i2, t.i3}) do
      nodeArea[idx] = (nodeArea[idx] or 0) + t.area / 3
      nodeNX[idx] = (nodeNX[idx] or 0) + t.nx * t.area / 3
      nodeNY[idx] = (nodeNY[idx] or 0) + t.ny * t.area / 3
      nodeNZ[idx] = (nodeNZ[idx] or 0) + t.nz * t.area / 3
    end
  end
  for i = 1, #nodes do
    local a = nodeArea[i] or 0
    local nxv = nodeNX[i] or 0
    local nyv = nodeNY[i] or 0
    local nzv = nodeNZ[i] or 0
    local len = sqrt(nxv * nxv + nyv * nyv + nzv * nzv)
    if len > 1e-12 then nxv, nyv, nzv = nxv / len, nyv / len, nzv / len end
    nodes[i].area = a
    nodes[i].nx, nodes[i].ny, nodes[i].nz = nxv, nyv, nzv
  end

  local mesh = {
    nodes = nodes,
    triangles = tris,
    minx = minx2, miny = miny2, minz = minz2,
    maxx = maxx2, maxy = maxy2, maxz = maxz2,
    axes = {f = f, r = r, u = u},
    sizeX = sizeX,
    sizeY = sizeY,
    sizeZ = sizeZ,
    nodeMap = nodeMap,
    cg = {x = 0, y = 0, z = 0},
    frontalArea = math.max(0.01, sizeY * sizeZ),
    refLength = sizeX,
    totalMass = totalMass,
  }
  return mesh
end

function M.voxelize(mesh, opts)
  local pad = opts.padding or 2.0
  local resX = opts.nx or 18
  local resY = opts.ny or 10
  local resZ = opts.nz or 10
  local maxDim = opts.maxDim or 32
  local sx, sy, sz = mesh.sizeX, mesh.sizeY, mesh.sizeZ
  local base = math.max(sx, sy, sz)
  if base < 1e-6 then return nil, "degenerate mesh" end
  -- isotropic cell size from the requested resolution across the longest side
  local dx = base / (resX - 1)
  -- the simulation domain is padded so the vehicle only blocks part of it
  local nx = math.max(4, math.min(maxDim, floor(sx * pad / dx) + 1))
  local ny = math.max(4, math.min(maxDim, floor(sy * pad / dx) + 1))
  local nz = math.max(4, math.min(maxDim, floor(sz * pad / dx) + 1))
  local origin = {
    x = mesh.cg.x - (nx - 1) * dx / 2,
    y = mesh.cg.y - (ny - 1) * dx / 2,
    z = mesh.cg.z - (nz - 1) * dx / 2,
  }
  local ncells = nx * ny * nz
  local solid = {}
  for i = 1, ncells do solid[i] = false end

  local function mark(x, y, z)
    if x >= 1 and x <= nx and y >= 1 and y <= ny and z >= 1 and z <= nz then
      local ci = (x - 1) + nx * ((y - 1) + ny * (z - 1)) + 1
      solid[ci] = true
    end
  end

  for _, t in ipairs(mesh.triangles) do
    local steps = 3
    for i = 0, steps do
      for j = 0, steps - i do
        local u = i / steps
        local v = j / steps
        local ww = 1 - u - v
        local px = t.x1 * u + t.x2 * v + t.x3 * ww
        local py = t.y1 * u + t.y2 * v + t.y3 * ww
        local pz = t.z1 * u + t.z2 * v + t.z3 * ww
        local gx = floor((px - origin.x) / dx + 0.5) + 1
        local gy = floor((py - origin.y) / dx + 0.5) + 1
        local gz = floor((pz - origin.z) / dx + 0.5) + 1
        mark(gx, gy, gz)
        mark(gx + 1, gy, gz)
        mark(gx - 1, gy, gz)
        mark(gx, gy + 1, gz)
        mark(gx, gy - 1, gz)
        mark(gx, gy, gz + 1)
        mark(gx, gy, gz - 1)
      end
    end
  end

  local fluid = {}
  for i = 1, ncells do fluid[i] = false end
  local queue = {}
  local function enqueue(x, y, z)
    if x >= 1 and x <= nx and y >= 1 and y <= ny and z >= 1 and z <= nz then
      local ci = (x - 1) + nx * ((y - 1) + ny * (z - 1)) + 1
      if not solid[ci] and not fluid[ci] then
        fluid[ci] = true
        queue[#queue + 1] = {x = x, y = y, z = z}
      end
    end
  end
  for x = 1, nx do
    for y = 1, ny do
      for z = 1, nz do
        if x == 1 or x == nx or y == 1 or y == ny or z == 1 or z == nz then
          enqueue(x, y, z)
        end
      end
    end
  end
  local head = 1
  while head <= #queue do
    local c = queue[head]
    head = head + 1
    enqueue(c.x + 1, c.y, c.z)
    enqueue(c.x - 1, c.y, c.z)
    enqueue(c.x, c.y + 1, c.z)
    enqueue(c.x, c.y - 1, c.z)
    enqueue(c.x, c.y, c.z + 1)
    enqueue(c.x, c.y, c.z - 1)
  end
  for i = 1, ncells do
    if not fluid[i] then solid[i] = true end
  end

  local yz = {}
  for x = 1, nx do
    for y = 1, ny do
      for z = 1, nz do
        local ci = (x - 1) + nx * ((y - 1) + ny * (z - 1)) + 1
        if solid[ci] then
          yz[y * 1000 + z] = true
        end
      end
    end
  end
  local frontalCells = 0
  for _ in pairs(yz) do frontalCells = frontalCells + 1 end
  local frontalArea = frontalCells * dx * dx

  return {
    nx = nx, ny = ny, nz = nz, dx = dx, ncells = ncells,
    solid = solid, fluid = fluid,
    origin = origin, center = mesh.center,
    frontalArea = frontalArea,
    refLength = mesh.sizeX,
    refWidth = mesh.sizeY,
    refHeight = mesh.sizeZ,
    cgLocal = mesh.cg,
  }
end

function M.runLBM(grid, opts)
  local nx, ny, nz = grid.nx, grid.ny, grid.nz
  local ncells = grid.ncells
  local solid = grid.solid
  local dx = grid.dx
  local tau = opts.tau or 0.8
  local u = opts.uLattice or 0.05
  local iterations = opts.iterations or 200
  local warmup = opts.warmupFraction or 0.5
  local rho0 = 1.0
  local n = ncells * 15
  local omega = 1 / tau
  local lesConstant = opts.lesConstant or 0.12
  local cs2 = 1 / 3
  local feqArr = {}
  local useLES = lesConstant > 0

  -- precomputed neighbour indices (0 = outside the domain)
  local nbr = {}
  for ci = 1, ncells do
    local x = (ci - 1) % nx + 1
    local y = floor((ci - 1) / nx) % ny + 1
    local z = floor((ci - 1) / (nx * ny)) + 1
    local base = (ci - 1) * 15
    for i = 1, 15 do
      local nx2, ny2, nz2 = x + cx[i], y + cy[i], z + cz[i]
      if nx2 < 1 or nx2 > nx or ny2 < 1 or ny2 > ny or nz2 < 1 or nz2 > nz then
        nbr[base + i] = 0
      else
        nbr[base + i] = (nx2 - 1) + nx * ((ny2 - 1) + ny * (nz2 - 1)) + 1
      end
    end
  end

  local f = {}
  local f2 = {}
  local rhoArr = {}
  for i = 1, n do f[i] = 0; f2[i] = 0 end
  for ci = 1, ncells do rhoArr[ci] = rho0 end

  local function setEq(ci, rho, ux, uy, uz)
    local base = (ci - 1) * 15
    local usqr = ux * ux + uy * uy + uz * uz
    for i = 1, 15 do
      local cu = cx[i] * ux + cy[i] * uy + cz[i] * uz
      f[base + i] = w[i] * rho * (1 + 3 * cu + 4.5 * cu * cu - 1.5 * usqr)
    end
  end

  for ci = 1, ncells do
    if not solid[ci] then setEq(ci, rho0, u, 0, 0) end
  end

  local cg = grid.cgLocal
  local ogx = cg.x - grid.origin.x
  local ogy = cg.y - grid.origin.y
  local ogz = cg.z - grid.origin.z
  local sumF = {x = 0, y = 0, z = 0}
  local sumM = {x = 0, y = 0, z = 0}
  local sumAxis = {0, 0, 0, 0, 0, 0}   -- +x -x +y -y +z -z pressure forces
  local rhoMin, rhoMax = huge, -huge
  local linkCount = 0
  local forceSamples = 0
  local sampleStart = floor(iterations * warmup)

  for iter = 1, iterations do
    -- collision (BGK)
    for ci = 1, ncells do
      if not solid[ci] then
        local base = (ci - 1) * 15
        local rho, ux, uy, uz = 0, 0, 0, 0
        for i = 1, 15 do
          local fi = f[base + i]
          rho = rho + fi
          ux = ux + fi * cx[i]
          uy = uy + fi * cy[i]
          uz = uz + fi * cz[i]
        end
        if rho > 1e-9 then
          ux = ux / rho; uy = uy / rho; uz = uz / rho
        else
          rho = 1; ux, uy, uz = 0, 0, 0
        end
        rhoArr[ci] = rho
        if rho < rhoMin then rhoMin = rho end
        if rho > rhoMax then rhoMax = rho end
        local usqr = ux * ux + uy * uy + uz * uz
        for i = 1, 15 do
          local cu = cx[i] * ux + cy[i] * uy + cz[i] * uz
          feqArr[i] = w[i] * rho * (1 + 3 * cu + 4.5 * cu * cu - 1.5 * usqr)
        end
        local om = omega
        if useLES then
          -- Smagorinsky sub-grid model: eddy viscosity from the non-equilibrium stress
          local qxx, qxy, qxz, qyy, qyz, qzz = 0, 0, 0, 0, 0, 0
          for i = 1, 15 do
            local fn = f[base + i] - feqArr[i]
            local dxc, dyc, dzc = cx[i], cy[i], cz[i]
            qxx = qxx + fn * dxc * dxc
            qxy = qxy + fn * dxc * dyc
            qxz = qxz + fn * dxc * dzc
            qyy = qyy + fn * dyc * dyc
            qyz = qyz + fn * dyc * dzc
            qzz = qzz + fn * dzc * dzc
          end
          local qmag = sqrt(2 * (qxx * qxx + qyy * qyy + qzz * qzz)
                          + 4 * (qxy * qxy + qxz * qxz + qyz * qyz))
          local tauTotal = 0.5 * (tau + sqrt(tau * tau + 18 * lesConstant * lesConstant * qmag / rho))
          if tauTotal > tau then
            om = 1 / tauTotal
          end
        end
        for i = 1, 15 do
          f2[base + i] = f[base + i] - om * (f[base + i] - feqArr[i])
        end
      else
        local base = (ci - 1) * 15
        for i = 1, 15 do f2[base + i] = 0 end
      end
    end

    -- streaming with half-way bounce-back on solid and domain walls
    for ci = 1, ncells do
      if not solid[ci] then
        local base = (ci - 1) * 15
        for i = 1, 15 do
          local ni = nbr[base + i]
          if ni == 0 or solid[ni] then
            f[base + opp[i]] = f2[base + i]
          else
            f[(ni - 1) * 15 + i] = f2[base + i]
          end
        end
      end
    end

    -- inlet (x = 1): fixed velocity; outlet (x = nx): zero gradient
    for y = 1, ny do
      for z = 1, nz do
        local ci = (z - 1) * nx * ny + (y - 1) * nx + 1
        if not solid[ci] then setEq(ci, rho0, u, 0, 0) end
        local co = (z - 1) * nx * ny + (y - 1) * nx + nx
        if not solid[co] then
          -- zero-gradient velocity with fixed static pressure (rho = rho0)
          local base, basen = (co - 1) * 15, (co - 2) * 15
          local rhoN = 0
          for i = 1, 15 do rhoN = rhoN + f[basen + i] end
          if rhoN > 1e-9 then
            local scale = rho0 / rhoN
            for i = 1, 15 do f[base + i] = f[basen + i] * scale end
          end
        end
      end
    end

    -- surface pressure integration over the solid boundary (axis links only)
    if iter > sampleStart then
      local area = dx * dx
      local cs2 = 1 / 3
      for ci = 1, ncells do
        if not solid[ci] then
          local base = (ci - 1) * 15
          local p = (rhoArr[ci] - rho0) * cs2
          if p ~= 0 then
            local x = (ci - 1) % nx + 1
            local y = floor((ci - 1) / nx) % ny + 1
            local z = floor((ci - 1) / (nx * ny)) + 1
            local rx = (x - 1) * dx - ogx
            local ry = (y - 1) * dx - ogy
            local rz = (z - 1) * dx - ogz
            for i = 2, 7 do
              local ni = nbr[base + i]
              if ni ~= 0 and solid[ni] then
                local fx = p * cx[i] * area
                local fy = p * cy[i] * area
                local fz = p * cz[i] * area
                sumF.x = sumF.x + fx
                sumF.y = sumF.y + fy
                sumF.z = sumF.z + fz
                sumM.x = sumM.x + ry * fz - rz * fy
                sumM.y = sumM.y + rz * fx - rx * fz
                sumM.z = sumM.z + rx * fy - ry * fx
                sumAxis[i - 1] = sumAxis[i - 1] + (fx + fy + fz)
                linkCount = linkCount + 1
              end
            end
          end
        end
      end
      forceSamples = forceSamples + 1
    end
  end

  local totalF = {x = 0, y = 0, z = 0}
  local totalM = {x = 0, y = 0, z = 0}
  if forceSamples > 0 then
    totalF.x = sumF.x / forceSamples
    totalF.y = sumF.y / forceSamples
    totalF.z = sumF.z / forceSamples
    totalM.x = sumM.x / forceSamples
    totalM.y = sumM.y / forceSamples
    totalM.z = sumM.z / forceSamples
  end

  local q = 0.5 * rho0 * u * u
  local A = grid.frontalArea
  local L = grid.refLength
  local cal = opts.calibration or {}
  local Cd = (totalF.x / (q * A)) * (cal.Cd or 1)
  local Cs = (totalF.y / (q * A)) * (cal.Cs or 1)
  local Cl = (totalF.z / (q * A)) * (cal.Cl or 1)
  local CmRoll = (totalM.x / (q * A * L)) * (cal.CmRoll or 1)
  local CmPitch = (totalM.y / (q * A * L)) * (cal.CmPitch or 1)
  local CmYaw = (totalM.z / (q * A * L)) * (cal.CmYaw or 1)
  return {
    Cd = Cd, Cs = Cs, Cl = Cl,
    CmRoll = CmRoll, CmPitch = CmPitch, CmYaw = CmYaw,
    Fx = totalF.x, Fy = totalF.y, Fz = totalF.z,
    Mx = totalM.x, My = totalM.y, Mz = totalM.z,
    frontalArea = A, refLength = L, q = q,
    forceSamples = forceSamples,
    linkCount = linkCount,
    axisForces = sumAxis,
    rhoMin = rhoMin, rhoMax = rhoMax,
  }
end

-- ---------------------------------------------------------------------------
-- STL export (for offline validation with CfdOF / OpenFOAM)
-- Writes an ASCII STL in metres, Z-up, in the vehicle's local frame
-- (x = forward, y = right, z = up), centred on the centre of gravity.
-- ---------------------------------------------------------------------------
function M.exportSTL(mesh, path, opts)
  opts = opts or {}
  local scale = opts.scale or 1.0
  local solidName = opts.name or "fluiddyn"
  local parts = {}
  parts[#parts + 1] = "solid " .. solidName .. "\n"
  for _, t in ipairs(mesh.triangles) do
    parts[#parts + 1] = string.format("facet normal %.6f %.6f %.6f\n", t.nx, t.ny, t.nz)
    parts[#parts + 1] = "outer loop\n"
    parts[#parts + 1] = string.format("vertex %.6f %.6f %.6f\n", t.x1 * scale, t.y1 * scale, t.z1 * scale)
    parts[#parts + 1] = string.format("vertex %.6f %.6f %.6f\n", t.x2 * scale, t.y2 * scale, t.z2 * scale)
    parts[#parts + 1] = string.format("vertex %.6f %.6f %.6f\n", t.x3 * scale, t.y3 * scale, t.z3 * scale)
    parts[#parts + 1] = "endloop\nendfacet\n"
  end
  parts[#parts + 1] = "endsolid " .. solidName .. "\n"
  local data = table.concat(parts)
  if type(writeFile) == "function" then
    local ok = pcall(writeFile, path, data)
    if not ok then return nil, "writeFile failed" end
    return #data, nil
  end
  return nil, "writeFile is not available in this Lua VM"
end

-- ---------------------------------------------------------------------------
-- Surface-pressure solver (default)
-- Integrates a Newtonian / local-inclination pressure distribution over the
-- vehicle's real triangles: fast, deterministic and stable for any shape.
--   Cp = Kp * s^2      on windward faces (s = -n.v_hat > 0)
--   Cp = -Kb * s^2     on leeward faces
-- plus a skin-friction term along the local flow direction.
-- Returns the same coefficient table as runLBM so both solvers are drop-in.
-- ---------------------------------------------------------------------------
function M.solveSurfacePressure(mesh, opts)
  local speed = opts.speed or 1              -- m/s (relative airspeed)
  local rho = opts.rho or 1.225
  local nu = opts.nu or 1.5e-5
  local cal = opts.calibration or {}
  local Kp = cal.Cp or 1.0                   -- windward pressure coefficient
  local Kb = cal.Cpb or 0.2                  -- base (leeward) suction coefficient
  local Cf = cal.Cf or 0.0045                -- skin friction coefficient
  local ground = opts.groundHeight or 0.5    -- ride height for ground effect
  local wind = opts.wind or {x = -1, y = 0, z = 0}  -- local-frame air velocity dir

  local wl = sqrt(wind.x * wind.x + wind.y * wind.y + wind.z * wind.z)
  if wl < 1e-9 then return {Cd = 0, Cs = 0, Cl = 0, CmRoll = 0, CmPitch = 0, CmYaw = 0,
    Fx = 0, Fy = 0, Fz = 0, Mx = 0, My = 0, Mz = 0, frontalArea = mesh.frontalArea, q = 0} end
  local vx, vy, vz = wind.x / wl, wind.y / wl, wind.z / wl

  local q = 0.5 * rho * speed * speed
  local A = math.max(1e-6, mesh.frontalArea)
  local L = math.max(1e-6, mesh.sizeX)
  local cg = mesh.cg

  local Fx, Fy, Fz = 0, 0, 0
  local Mx, My, Mz = 0, 0, 0
  local wetted = 0

  for _, t in ipairs(mesh.triangles) do
    local a = t.area or 0
    if a > 1e-9 then
      wetted = wetted + a
      local nxv, nyv, nzv = t.nx, t.ny, t.nz
      -- outward normal, flipped so that it points away from the body centre
      local mx = t.cx - cg.x
      local my = t.cy - cg.y
      local mz = t.cz - cg.z
      if nxv * mx + nyv * my + nzv * mz < 0 then
        nxv, nyv, nzv = -nxv, -nyv, -nzv
      end
      local s = -(nxv * vx + nyv * vy + nzv * vz)   -- >0 when windward
      local cp
      if s > 0 then
        cp = Kp * s * s
      else
        cp = -Kb * s * s
      end
      -- ground effect: constricted underbody flow increases suction (downforce)
      if nzv < -0.3 and t.cz < -0.05 and ground > 0.05 then
        local h = math.max(0.05, -t.cz)
        local ge = 1 + 0.45 / (1 + h / ground)
        cp = cp * ge
      end
      local fx = -cp * q * a * nxv
      local fy = -cp * q * a * nyv
      local fz = -cp * q * a * nzv
      -- skin friction along the tangential flow direction
      local vn = nxv * vx + nyv * vy + nzv * vz
      local tx, ty, tz = vx - vn * nxv, vy - vn * nyv, vz - vn * nzv
      local tl = sqrt(tx * tx + ty * ty + tz * tz)
      if tl > 1e-9 then
        tx, ty, tz = tx / tl, ty / tl, tz / tl
        local ff = Cf * q * a
        fx = fx + ff * tx
        fy = fy + ff * ty
        fz = fz + ff * tz
      end
      Fx = Fx + fx; Fy = Fy + fy; Fz = Fz + fz
      local rx = t.cx - cg.x
      local ry = t.cy - cg.y
      local rz = t.cz - cg.z
      Mx = Mx + ry * fz - rz * fy
      My = My + rz * fx - rx * fz
      Mz = Mz + rx * fy - ry * fx
    end
  end

  -- compressibility correction (Prandtl-Glauert-like, capped for transonic)
  local mach = math.min(1.0, speed / 340)
  local reFactor = 1 + 0.30 * mach * mach
  Fx = Fx * reFactor; Fy = Fy * reFactor; Fz = Fz * reFactor
  Mx = Mx * reFactor; My = My * reFactor; Mz = Mz * reFactor

  -- coefficients in the wind frame: v_hat points along the relative airflow
  -- (i.e. opposite to the vehicle's motion through the air)
  local fxw = Fx * vx + Fy * vy + Fz * vz          -- along the wind (drag)
  local mxw = Mx * vx + My * vy + Mz * vz          -- about the wind axis (roll)
  local mxr = Mx * (opts.rightX or 0) + My * (opts.rightY or 1) + Mz * (opts.rightZ or 0)
  local mxu = Mx * (opts.upX or 0) + My * (opts.upY or 0) + Mz * (opts.upZ or 1)
  return {
    Cd = (fxw / (q * A)) * (cal.Cd or 1),
    Cs = (Fy / (q * A)) * (cal.Cs or 1),
    Cl = (Fz / (q * A)) * (cal.Cl or 1),
    CmRoll = (mxw / (q * A * L)) * (cal.CmRoll or 1),
    CmPitch = (mxr / (q * A * L)) * (cal.CmPitch or 1),
    CmYaw = (mxu / (q * A * L)) * (cal.CmYaw or 1),
    Fx = Fx, Fy = Fy, Fz = Fz,
    Mx = Mx, My = My, Mz = Mz,
    frontalArea = A, refLength = L, q = q, wettedArea = wetted,
  }
end

function M.evalCoeff(polys, arrays, name, x)
  if polys and polys[name] then
    local v = 0
    local coeffs = polys[name]
    for i = #coeffs, 1, -1 do v = v * x + coeffs[i] end
    return v
  end
  if arrays and arrays[name] and arrays.xs then
    local xs = arrays.xs
    local ys = arrays[name]
    if #xs ~= #ys then return 0 end
    if x <= xs[1] then return ys[1] end
    if x >= xs[#xs] then return ys[#ys] end
    for i = 1, #xs - 1 do
      if x >= xs[i] and x <= xs[i + 1] then
        local t = (x - xs[i]) / (xs[i + 1] - xs[i])
        return ys[i] + t * (ys[i + 1] - ys[i])
      end
    end
  end
  return 0
end

function M.evalPoly(polys, name, x)
  return M.evalCoeff(polys, nil, name, x)
end

function M.solveLinear(A, b)
  local n = #b
  local mat = {}
  for i = 1, n do
    mat[i] = {}
    for j = 1, n do mat[i][j] = A[i][j] end
    mat[i][n + 1] = b[i]
  end
  for col = 1, n do
    local maxRow = col
    local maxVal = math.abs(mat[col][col])
    for row = col + 1, n do
      local v = math.abs(mat[row][col])
      if v > maxVal then maxVal = v; maxRow = row end
    end
    if maxVal < 1e-12 then return nil end
    if maxRow ~= col then
      mat[col], mat[maxRow] = mat[maxRow], mat[col]
    end
    local pivot = mat[col][col]
    for row = col + 1, n do
      local factor = mat[row][col] / pivot
      if factor ~= 0 then
        for j = col, n + 1 do
          mat[row][j] = mat[row][j] - factor * mat[col][j]
        end
      end
    end
  end
  local x = {}
  for i = n, 1, -1 do
    local sum = mat[i][n + 1]
    for j = i + 1, n do sum = sum - mat[i][j] * x[j] end
    x[i] = sum / mat[i][i]
  end
  return x
end

function M.fitPolynomial(xs, ys, degree)
  local n = #xs
  if n < degree + 1 then degree = math.max(0, n - 1) end
  local m = degree + 1
  local A = {}
  for i = 1, m do
    A[i] = {}
    for j = 1, m do A[i][j] = 0 end
  end
  local b = {}
  for i = 1, m do b[i] = 0 end
  for k = 1, n do
    local x = xs[k]
    local y = ys[k]
    local xp = {}
    xp[1] = 1
    for i = 2, m do xp[i] = xp[i - 1] * x end
    for i = 1, m do
      b[i] = b[i] + xp[i] * y
      for j = 1, m do
        A[i][j] = A[i][j] + xp[i] * xp[j]
      end
    end
  end
  local coeffs = M.solveLinear(A, b)
  if not coeffs then return nil, 0 end
  local ymean = 0
  for k = 1, n do ymean = ymean + ys[k] end
  ymean = ymean / n
  local ssTot = 0
  local ssRes = 0
  for k = 1, n do
    local x = xs[k]
    local pred = 0
    for i = m, 1, -1 do pred = pred * x + coeffs[i] end
    ssTot = ssTot + (ys[k] - ymean) * (ys[k] - ymean)
    ssRes = ssRes + (ys[k] - pred) * (ys[k] - pred)
  end
  local r2 = 1
  if ssTot > 1e-12 then r2 = 1 - ssRes / ssTot end
  return coeffs, r2
end

return M
