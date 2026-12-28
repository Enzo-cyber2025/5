#!/usr/bin/env python3
"""Headless test harness for the FluidDyn Lua modules.

Runs lua/vehicle/extensions/fluiddyn/*.lua inside a Lua interpreter (via lupa)
with mocked BeamNG globals, so the whole pipeline can be validated without the
game: mesh build -> voxelize -> LBM solve -> polynomial fit -> force distribution
-> buoyancy.

Usage: python scripts/fluiddyn/headless_test.py [--full]
"""
import argparse
import json
import math
import os
import sys

from lupa import LuaRuntime

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# ---------------------------------------------------------------- vec3 mock
VEC3_LUA = r"""
local Vec3 = {}
Vec3.__index = Vec3
local function new(x, y, z) return setmetatable({x = x or 0, y = y or 0, z = z or 0}, Vec3) end
function Vec3.__add(a, b) return new(a.x + b.x, a.y + b.y, a.z + b.z) end
function Vec3.__sub(a, b) return new(a.x - b.x, a.y - b.y, a.z - b.z) end
function Vec3.__unm(a) return new(-a.x, -a.y, -a.z) end
function Vec3.__mul(a, b)
  if type(a) == "number" then return new(a * b.x, a * b.y, a * b.z) end
  if type(b) == "number" then return new(b * a.x, b * a.y, b * a.z) end
  return new(a.x * b.x, a.y * b.y, a.z * b.z)
end
function Vec3.__eq(a, b) return a.x == b.x and a.y == b.y and a.z == b.z end
function Vec3:length() return math.sqrt(self.x * self.x + self.y * self.y + self.z * self.z) end
function Vec3:normalized()
  local l = self:length()
  if l < 1e-12 then return new(0, 0, 0) end
  return new(self.x / l, self.y / l, self.z / l)
end
function Vec3:cross(o)
  return new(self.y * o.z - self.z * o.y, self.z * o.x - self.x * o.z, self.x * o.y - self.y * o.x)
end
function Vec3:dot(o) return self.x * o.x + self.y * o.y + self.z * o.z end
function Vec3:tostring() return string.format("(%.3f, %.3f, %.3f)", self.x, self.y, self.z) end
function vec3(x, y, z) return new(x or 0, y or 0, z or 0) end
return new
"""

# ---------------------------------------------------------------- mock env
MOCK_ENV = r"""
env = {}
env.applied = {}      -- list of {cid=, f=vec3}
env.logs = {}
env.messages = {}
env.toasts = {}
env.files = {}
env.nodePositions = {}

function log(level, tag, msg)
  table.insert(env.logs, string.format("[%s] %s: %s", tostring(level), tostring(tag), tostring(msg)))
end

function guihooks() end
guihooks = {}
function guihooks.message(msg, ttl, cat, icon) table.insert(env.messages, msg) end

function ui_toast(msg, title, typ) table.insert(env.toasts, {msg = msg, title = title}) end

jsonReadFile = function(path) return env.files[path] end
writeFile = function(path, data) env.files[path] = data; return true end
jsonWriteFile = function(path, data, pretty, prec, atomic) env.files[path] = data; return true end

FS = {}
function FS:fileExists(p) return env.files[p] ~= nil end
function FS:directoryExists(p) return true end
function FS:directoryCreate(p) return 0 end
function FS:directoryList(p, lf, ld)
  if p == "/vehicles" then
    return {"/vehicles/pickup", "/vehicles/etk800", "/vehicles/sunburst", "/vehicles/coupe"}
  end
  return {}
end
function FS:findFiles(p, pat, depth) return {} end

return env
"""

# ---------------------------------------------------------------- vehicle mock
VEHICLE_MOCK = r"""
function makeVehicle(env)
  -- a simple 6-node box: 2m long (x), 1.6m wide (y), 1.2m tall (z)
  local nodes = {}
  local coords = {
    {x = 1.0, y = 0.8, z = 0.6}, {x = 1.0, y = -0.8, z = 0.6},
    {x = 1.0, y = 0.8, z = -0.6}, {x = 1.0, y = -0.8, z = -0.6},
    {x = -1.0, y = 0.8, z = 0.6}, {x = -1.0, y = -0.8, z = 0.6},
    {x = -1.0, y = 0.8, z = -0.6}, {x = -1.0, y = -0.8, z = -0.6},
  }
  for i, c in ipairs(coords) do
    env.nodePositions[i] = {x = c.x, y = c.y, z = c.z}
    nodes[i] = {nodeWeight = 125, beamCount = 4}
  end
  local tris = {}
  local faces = {{1,2,3},{2,4,3},{5,6,7},{6,8,7},{1,5,2},{2,5,6},{3,4,7},{4,8,7},{1,3,5},{3,7,5},{2,6,4},{4,6,8}}
  for i, f in ipairs(faces) do
    tris[i] = {node1 = f[1], node2 = f[2], node3 = f[3], dragCoef = 0.3, liftCoef = 0.0, stallAngle = 1.0, skinDragCoef = 0.0, type = "aero"}
  end
  local obj = {}
  function obj:getNodePosition(id) return env.nodePositions[id] end
  function obj:getNodeMass(id) return 125 end
  function obj:getDirectionVector() return vec3(1, 0, 0) end
  function obj:getDirectionVectorUp() return vec3(0, 0, 1) end
  function obj:getDirectionVectorRight() return vec3(0, 1, 0) end
  function obj:getAirDensity() return 1.225 end
  function obj:getVelocity() return vec3(20, 0, 0) end
  function obj:getFlow() return vec3(0, 0, 0) end
  function obj:calcTotalAeroForces() return vec3(0, 0, 0) end
  function obj:calcTotalAeroTorque() return vec3(0, 0, 0) end
  function obj:inWater(id) return false end
  function obj:setSleepingEnabled(b) env.sleeping = b end
  function obj:applyForceVector(cid, f)
    table.insert(env.applied, {cid = cid, f = f})
  end
  local v = {
    data = {nodes = nodes, triangles = tris, information = {name = "TestBox"}},
    config = {vehicleDirectory = "vehicles/testbox/", parts = {body = "testbox_body"}},
  }
  return v, obj
end
"""


def build_runtime(full=False):
    lua = LuaRuntime(unpack_returned_tuples=True)
    lua.execute(VEC3_LUA)
    lua.execute(MOCK_ENV)
    env = lua.eval("env")
    lua.execute(VEHICLE_MOCK)
    make_vehicle = lua.eval("makeVehicle")
    lua.execute("""
function countDistinct(t) local s = {} for _, e in ipairs(t) do s[e.cid] = true end local n = 0 for _ in pairs(s) do n = n + 1 end return n end
function countNonZero(t) local n = 0 for _, e in ipairs(t) do if e.f:length() > 1e-6 then n = n + 1 end end return n end
""")

    # make the mod modules resolvable through require()
    lua.execute(
        "package.path = package.path .. ';%s/lua/vehicle/?.lua;%s/lua/vehicle/?/init.lua'" % (ROOT, ROOT)
    )
    lua.globals().env = env
    return lua, env, make_vehicle


def L(lua, value):
    """Recursively convert a Python dict/list into a real Lua table."""
    if isinstance(value, dict):
        t = lua.table()
        for k, v in value.items():
            t[k] = L(lua, v)
        return t
    if isinstance(value, (list, tuple)):
        t = lua.table()
        for i, v in enumerate(value, 1):
            t[i] = L(lua, v)
        return t
    return value


def load_modules(lua):
    for name in ("cfd", "progress", "main"):
        path = os.path.join(ROOT, "lua/vehicle/extensions/fluiddyn", name + ".lua")
        with open(path, "r") as fh:
            src = fh.read()
        lua.execute("package.loaded['%s'] = nil" % ("extensions.fluiddyn." + name))
        chunk = lua.compile(src)
        chunk()


def run(full=False):
    lua, env, make_vehicle = build_runtime(full)
    v, obj = make_vehicle(env)
    lua.globals().v = v
    lua.globals().obj = obj
    load_modules(lua)

    cfd = lua.eval("require('extensions.fluiddyn.cfd')")
    progress = lua.eval("require('extensions.fluiddyn.progress')")
    main = lua.eval("require('extensions.fluiddyn.main')")
    if isinstance(main, tuple):
        main = main[0]

    # ---- 1. mesh build
    mesh = cfd.buildMesh(v.data, obj)
    assert mesh is not None, "buildMesh returned nil"
    print("mesh: %d nodes, %d triangles, size %.2f x %.2f x %.2f, frontal area %.3f"
          % (len(mesh["nodes"]), len(mesh["triangles"]),
             mesh["sizeX"], mesh["sizeY"], mesh["sizeZ"], mesh["frontalArea"]))
    assert len(mesh["nodes"]) == 8, "expected 8 nodes"
    assert len(mesh["triangles"]) == 12, "expected 12 triangles"

    # ---- 2. voxelize
    grid = cfd.voxelize(mesh, L(lua, {"nx": 8, "ny": 6, "nz": 6, "maxDim": 24, "padding": 2.0}))
    assert grid is not None, "voxelize returned nil"
    solid_cells = sum(1 for i in range(1, int(grid["ncells"]) + 1) if grid["solid"][i])
    fluid_cells = sum(1 for i in range(1, int(grid["ncells"]) + 1) if grid["fluid"][i])
    print("grid: %dx%dx%d dx=%.4f solid=%d fluid=%d frontalArea=%.4f"
          % (grid["nx"], grid["ny"], grid["nz"], grid["dx"],
             solid_cells, fluid_cells, grid["frontalArea"]))
    assert solid_cells > 0, "no solid cells"
    assert fluid_cells > 0, "no fluid cells"
    assert grid["frontalArea"] > 0, "zero frontal area"

    # ---- 3. surface-pressure solve at a few speeds (default solver)
    speeds = [20, 200, 700, 1200] if full else [100, 700]
    results = []
    for kmh in speeds:
        res = cfd.solveSurfacePressure(mesh, L(lua, {
            "speed": kmh / 3.6, "rho": 1.225, "nu": 1.5e-5,
            "groundHeight": 0.5, "wind": {"x": -1, "y": 0, "z": 0},
            "calibration": {},
        }))
        results.append((kmh, res))
        print("  %4d km/h -> Cd=%.5f Cs=%.5f Cl=%.5f CmP=%.5f CmR=%.5f CmY=%.5f  (Fx=%.4f N)"
              % (kmh, res["Cd"], res["Cs"], res["Cl"], res["CmPitch"],
                 res["CmRoll"], res["CmYaw"], res["Fx"]))
        assert 0.1 < res["Cd"] < 4.0, "implausible drag coefficient %.4f" % res["Cd"]
        assert math.isfinite(res["Cd"]) and math.isfinite(res["Cl"]), "non-finite coefficients"

    # ---- 4. polynomial fit
    xs = [s / 3.6 for s, _ in results]
    ys = [r["Cd"] for _, r in results]
    coeffs, r2 = cfd.fitPolynomial(L(lua, xs), L(lua, ys), 2)
    print("Cd polynomial fit: coeffs=%s r2=%.5f" % ([round(c, 6) for c in coeffs], r2))
    assert r2 is not None and r2 >= 0.5, "poor fit (r2=%.4f)" % r2

    # ---- 5. force distribution is exercised by the main.lua lifecycle below

    # ---- 6. progress manifest
    stats = progress.stats()
    print("progress before: %d/%d (%.1f%%)" % (stats["tested"], stats["total"], stats["pct"]))
    assert stats["total"] == 4, "expected 4 mocked vehicle models, got %s" % stats["total"]
    progress.markTested("testbox", "TestBox", "abc123")
    stats = progress.stats()
    print("progress after: %d/%d (%.1f%%)" % (stats["tested"], stats["total"], stats["pct"]))
    assert stats["tested"] == 1 and abs(stats["pct"] - 25.0) < 0.01

    # ---- 7. STL export for offline CfdOF/OpenFOAM validation
    stl_ret = lua.eval("function(m, p) return require('extensions.fluiddyn.cfd').exportSTL(m, p, {name = 'TestBox'}) end")(mesh, "/tmp/fluiddyn_test.stl")
    stl_bytes = stl_ret[0] if isinstance(stl_ret, tuple) else stl_ret
    stl_data = env.files["/tmp/fluiddyn_test.stl"]
    assert stl_bytes and stl_bytes > 0, "STL export returned no size"
    assert stl_data.startswith("solid TestBox"), "bad STL header"
    assert stl_data.count("facet normal") == 12, "expected 12 facets in the STL"
    assert stl_data.rstrip().endswith("endsolid TestBox"), "bad STL footer"
    print("STL export: %d bytes, %d facets" % (stl_bytes, stl_data.count("facet normal")))

    # ---- 8. CfdOF/OpenFOAM results are preferred when present
    cfdof_cfg = {
        "enabled": True, "solver": "pressure", "speedsKmh": [100, 200],
        "fluids": ["air"], "grid": {"nx": 8, "ny": 6, "nz": 6, "maxDim": 24, "padding": 2.0},
        "lbm": {"iterations": 20, "tau": 0.8, "uLattice": 0.05},
        "pressure": {"groundHeight": 0.5},
        "runtime": {"applyNodes": 4, "maxForcePerNode": 200000, "updateRate": 100},
        "cache": {"dir": "/settings/fluiddyn/cache"},
        "progress": {"show": True, "hudTtl": 2.5, "hudInterval": 0.5,
                     "toastOnComplete": True, "toastOnLoad": False},
        "cfdof": {"enabled": True, "dir": "/settings/fluiddyn/cfdof",
                  "prefer": True, "exportStl": True},
    }
    env.files["/settings/fluiddyn/config.json"] = L(lua, cfdof_cfg)
    cfdof_data = {
        "version": 1,
        "hash": lua.eval("function() return require('extensions.fluiddyn.cfd').hash('TestBox|vehicles/testbox/|body=testbox_body') end")(),
        "vehicle": "TestBox",
        "source": "cfdof",
        "testedAt": 0,
        "measured": {
            "air": {
                "xs": [5.5, 55.5, 194.4, 333.3],
                "Cd": [1.20, 1.21, 1.32, 1.55],
                "Cs": [0.0, 0.0, 0.0, 0.0],
                "Cl": [0.0, 0.0, 0.0, 0.0],
                "CmRoll": [0.0, 0.0, 0.0, 0.0],
                "CmPitch": [0.0, 0.0, 0.0, 0.0],
                "CmYaw": [0.0, 0.0, 0.0, 0.0],
            }
        },
    }
    env.files["/settings/fluiddyn/cfdof/%s.json" % cfdof_data["hash"]] = L(lua, cfdof_data)
    main2 = lua.eval("require('extensions.fluiddyn.main')")
    if isinstance(main2, tuple):
        main2 = main2[0]
    main2.onInit()
    dump2 = main2.dump()
    assert dump2["source"] == "cfdof", "CfdOF results were not preferred (source=%s)" % dump2["source"]
    cd100 = lua.eval("function(p) return require('extensions.fluiddyn.cfd').evalPoly(p, 'Cd', 100/3.6) end")(
        dump2["cache"]["polys"]["air"])
    print("CfdOF import: source=%s, Cd(100 km/h)=%.4f (measured 1.21)" % (dump2["source"], cd100))
    assert 1.15 < cd100 < 1.30, "fitted Cd is outside the measured range"

    # ---- 8b. the real CfdOF results published by GitHub Actions are usable
    published = os.path.join(ROOT, "settings", "fluiddyn", "cfdof",
                             os.environ.get("FLUIDDYN_CFDOF_HASH", "manual") + ".json")
    if os.path.exists(published):
        with open(published, "r") as fh:
            real = json.load(fh)
        assert real.get("source") == "cfdof", "published file is not a CfdOF result"
        assert "air" in real.get("measured", {}), "published file has no air results"
        env.files["/settings/fluiddyn/cfdof/%s.json" % cfdof_data["hash"]] = L(lua, real)
        main3 = lua.eval("require('extensions.fluiddyn.main')")
        if isinstance(main3, tuple):
            main3 = main3[0]
        main3.onInit()
        dump3 = main3.dump()
        assert dump3["source"] == "cfdof", "published CfdOF results were not preferred"
        real_cd = lua.eval(
            "function(p) return require('extensions.fluiddyn.cfd').evalPoly(p, 'Cd', 100/3.6) end"
        )(dump3["cache"]["polys"]["air"])
        speeds = real["measured"]["air"]["xs"]
        print("published CfdOF: %d speed points, Cd(100 km/h)=%.4f" % (len(speeds), real_cd))
        assert real_cd > 0, "published Cd evaluated to a non-positive value"
    else:
        print("published CfdOF results not present locally (run the workflow)")

    # ---- 9. full main.lua lifecycle (short config)
    cfg_override = {
        "enabled": True,
        "solver": "pressure",
        "speedsKmh": [100, 200, 300, 700, 1200],
        "fluids": ["air", "water"],
        "grid": {"nx": 8, "ny": 6, "nz": 6, "maxDim": 24, "padding": 2.0},
        "lbm": {"iterations": 20, "tau": 0.8, "uLattice": 0.05},
        "pressure": {"groundHeight": 0.5},
        "runtime": {"applyNodes": 4, "maxForcePerNode": 200000, "updateRate": 100},
        "cache": {"dir": "/settings/fluiddyn/cache"},
        "progress": {"show": True, "hudTtl": 2.5, "hudInterval": 0.5,
                     "toastOnComplete": True, "toastOnLoad": False},
    }
    env.files["/settings/fluiddyn/config.json"] = L(lua, cfg_override)
    # start the lifecycle test from a clean cache
    for key in list(env.files.keys()):
        if key.startswith("/settings/fluiddyn/cache/") or key.startswith("/settings/fluiddyn/cfdof/"):
            del env.files[key]
    main.onInit()
    steps = 0
    while main.dump()["phase"] not in ("done", "error"):
        main.updateGFX(1 / 60)
        main.onPhysicsStep(1 / 2000)
        steps += 1
        if steps > 200000:
            break
    # run a few more physics steps so the runtime force path is exercised
    for _ in range(20):
        main.updateGFX(1 / 60)
        main.onPhysicsStep(1 / 2000)
    dump = main.dump()
    print("main.lua lifecycle: phase=%s steps=%d applied forces=%d"
          % (dump["phase"], steps, len(env.applied)))
    assert dump["phase"] == "done", "simulation did not finish (phase=%s)" % dump["phase"]
    assert dump["active"] is True or dump["active"] == 1, "mod not active after simulation"
    assert len(env.applied) > 0, "no forces applied at runtime"
    distinct = lua.eval("countDistinct")(env.applied)
    nonzero = lua.eval("countNonZero")(env.applied)
    print("runtime: applied %d force vectors on %d distinct nodes (%d non-zero)"
          % (len(env.applied), distinct, nonzero))
    assert nonzero > 0, "all applied forces are zero"

    # ---- 8. messages emitted
    print("hud messages: %d, toasts: %d" % (len(env.messages), len(env.toasts)))
    assert len(env.messages) > 0, "no HUD progress messages emitted"
    last_msg = env.messages[len(env.messages)]
    print("sample HUD:", last_msg)
    assert "veiculos testados" in last_msg
    assert len(env.toasts) > 0, "no completion toast emitted"

    print("\nALL CHECKS PASSED")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--full", action="store_true", help="run more speeds/iterations")
    args = ap.parse_args()
    run(full=args.full)
