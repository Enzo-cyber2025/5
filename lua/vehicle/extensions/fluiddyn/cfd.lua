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
      local ok, cid = pcall(function() return obj:getNodeIDByIndex(k) end)
      if ok and cid then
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
  local nx = opts.nx or 18
  local ny = opts.ny or 10
  local nz = opts.nz or 10
  local maxDim = opts.maxDim or 24
  local sx, sy, sz = mesh.sizeX, mesh.sizeY, mesh.sizeZ
  local base = math.max(sx, sy, sz)
  if base < 1e-6 then return nil, "degenerate mesh" end
  nx = math.max(4, math.min(maxDim, floor(nx)))
  ny = math.max(4, math.min(maxDim, floor(nx * sy / sx)))
  nz = math.max(4, math.min(maxDim, floor(nx * sz / sx)))
  local dx = math.max(sx / (nx - 1), sy / (ny - 1), sz / (nz - 1))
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
  local iterations = opts.iterations or 60
  local rho0 = 1.0
  local n = ncells * 15
  local f = {}
  local f2 = {}
  for i = 1, n do f[i] = 0; f2[i] = 0 end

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

  local function cidx(x, y, z)
    if x < 1 or x > nx or y < 1 or y > ny or z < 1 or z > nz then return nil end
    return (x - 1) + nx * ((y - 1) + ny * (z - 1)) + 1
  end

  local sumF = {x = 0, y = 0, z = 0}
  local sumM = {x = 0, y = 0, z = 0}
  local forceSamples = 0
  local cg = grid.cgLocal
  local ogx = cg.x - grid.origin.x
  local ogy = cg.y - grid.origin.y
  local ogz = cg.z - grid.origin.z

  for iter = 1, iterations do
    for ci = 1, ncells do
      if not solid[ci] then
        local base = (ci - 1) * 15
        local rho = 0
        local ux = 0
        local uy = 0
        local uz = 0
        for i = 1, 15 do
          local fi = f[base + i]
          rho = rho + fi
          ux = ux + fi * cx[i]
          uy = uy + fi * cy[i]
          uz = uz + fi * cz[i]
        end
        if rho > 1e-9 then
          ux = ux / rho
          uy = uy / rho
          uz = uz / rho
        else
          rho = 1
          ux, uy, uz = 0, 0, 0
        end
        local usqr = ux * ux + uy * uy + uz * uz
        for i = 1, 15 do
          local cu = cx[i] * ux + cy[i] * uy + cz[i] * uz
          local feq = w[i] * rho * (1 + 3 * cu + 4.5 * cu * cu - 1.5 * usqr)
          f2[base + i] = f[base + i] - (f[base + i] - feq) / tau
        end
      else
        local base = (ci - 1) * 15
        for i = 1, 15 do f2[base + i] = 0 end
      end
    end

    if iter > iterations * 0.5 then
      for ci = 1, ncells do
        if not solid[ci] then
          local x = (ci - 1) % nx + 1
          local y = floor((ci - 1) / nx) % ny + 1
          local z = floor((ci - 1) / (nx * ny)) + 1
          local base = (ci - 1) * 15
          for i = 2, 15 do
            local nx2 = x + cx[i]
            local ny2 = y + cy[i]
            local nz2 = z + cz[i]
            local ni = cidx(nx2, ny2, nz2)
            if ni and solid[ni] then
              local fi = f2[base + i]
              local fx = 2 * fi * cx[i]
              local fy = 2 * fi * cy[i]
              local fz = 2 * fi * cz[i]
              sumF.x = sumF.x + fx
              sumF.y = sumF.y + fy
              sumF.z = sumF.z + fz
              local rx = (x - 1) * dx - ogx
              local ry = (y - 1) * dx - ogy
              local rz = (z - 1) * dx - ogz
              sumM.x = sumM.x + ry * fz - rz * fy
              sumM.y = sumM.y + rz * fx - rx * fz
              sumM.z = sumM.z + rx * fy - ry * fx
            end
          end
        end
      end
      forceSamples = forceSamples + 1
    end

    for i = 1, n do f[i] = 0 end
    for ci = 1, ncells do
      if not solid[ci] then
        local x = (ci - 1) % nx + 1
        local y = floor((ci - 1) / nx) % ny + 1
        local z = floor((ci - 1) / (nx * ny)) + 1
        local base = (ci - 1) * 15
        for i = 1, 15 do
          local fi = f2[base + i]
          local nx2 = x + cx[i]
          local ny2 = y + cy[i]
          local nz2 = z + cz[i]
          if nx2 >= 1 and nx2 <= nx and ny2 >= 1 and ny2 <= ny and nz2 >= 1 and nz2 <= nz then
            local ni = (nx2 - 1) + nx * ((ny2 - 1) + ny * (nz2 - 1)) + 1
            if not solid[ni] then
              f[(ni - 1) * 15 + i] = fi
            else
              f[base + opp[i]] = fi
            end
          else
            if nx2 < 1 then
              f[base + opp[i]] = fi
            elseif nx2 > nx then
              f[base + i] = fi
            else
              f[base + opp[i]] = fi
            end
          end
        end
      end
    end

    for x = 1, nx do
      for y = 1, ny do
        for z = 1, nz do
          if x == 1 or x == nx or y == 1 or y == ny or z == 1 or z == nz then
            local ci = cidx(x, y, z)
            if ci and not solid[ci] then
              if x == nx then
                local cn = cidx(nx - 1, y, z)
                if cn then
                  local baseo = (ci - 1) * 15
                  local basen = (cn - 1) * 15
                  for i = 1, 15 do f[baseo + i] = f[basen + i] end
                end
              else
                setEq(ci, rho0, u, 0, 0)
              end
            end
          end
        end
      end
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
