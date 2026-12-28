# FluidDyn — CFD Aerodynamics & Buoyancy Mod for BeamNG.drive

**Status: experimental.** The pipeline is validated headlessly (see
`scripts/fluiddyn/headless_test.py`), but it has not been exercised inside
BeamNG.drive yet. Please report crashes or implausible physics.

FluidDyn ignores a vehicle's stock aero configuration and instead derives drag,
lift, side force and moments from the vehicle's own 3D jbeam geometry, then
applies them at runtime as physical forces on the vehicle's nodes.

---

## What it does

1. **Auto-detects every spawned vehicle** (stock or mod) through an auto-load
   extension. Vehicles without a `triangles` section are skipped.
2. **Builds a 3D mesh** from the jbeam nodes/triangles, transformed into the
   vehicle's local frame (forward / right / up).
3. **Runs a fluid solve for two fluids** — air (ρ = 1.225 kg/m³) and water
   (ρ = 1000 kg/m³) — across 17 speed points:
   - 20–200 km/h in 20 km/h steps
   - 300–700 km/h in 100 km/h steps
   - 700, 900, 1200 km/h (200 km/h steps, 900–1200 at 300 km/h steps)
4. **Fits cubic polynomials** to Cd, Cs, Cl and the three moment coefficients
   versus speed, so runtime values are evaluated by linear algebra.
5. **Computes per-node densities** from each node's local volume and uses them
   to decide whether a node floats or sinks in air/water.
6. **Blocks the vehicle** until the whole sweep for that configuration is done,
   then releases it and applies the cached results.
7. **Caches per configuration** (hash of the parts tree) in
   `settings/fluiddyn/cache/<hash>.json`; each configuration is solved once.
8. **Tracks overall completion** and shows the percentage on screen.

---

## Progress display

FluidDyn keeps a shared manifest at `settings/fluiddyn/manifest.json` with the
total number of vehicle models found under `/vehicles` (stock + mods) and how
many of them have been solved.

* While a vehicle is being solved, an on-screen HUD line refreshes every
  `progress.hudInterval` seconds:

  ```
  FluidDyn CFD | TestBox 42% | 14/34 (41.2%) | 3/240 veiculos testados (1.3%)
  ```

* When a vehicle finishes, a toast reports the new overall percentage.
* From the console you can query it at any time:

  ```lua
  be:getObjectByID(0).lua.showProgress()   -- logs the overall percentage
  ```

The percentage grows as you spawn vehicles: each new vehicle model/config is
solved once and then cached, so the number only ever goes up.

---

## Solvers

Two solvers are available; both return the same coefficient table.

### `solver = "pressure"` (default)

Surface-pressure integration over the vehicle's real triangles:

* `Cp = Kp · s²` on windward faces (`s = −n·v̂`), `Cp = −Kb · s²` on leeward
  faces — a Newtonian / local-inclination model.
* Skin friction along the local tangential flow direction.
* Ground effect on downward-facing faces (constricted underbody flow).
* Compressibility correction `1 + 0.30·M²` (capped at M = 1).

Fast (milliseconds), deterministic, and gives physically sensible numbers:
a flat plate normal to the flow comes out at Cd ≈ 1.2, a cube at ≈ 1.2, and a
streamlined car shape much lower — because the model integrates the actual
slopes of the body.

### `solver = "lbm"` (experimental)

A D3Q15 lattice-Boltzmann field solver with:

* isotropic Cartesian voxelization of the padded domain,
* half-way bounce-back walls, velocity inlet, fixed-pressure outlet,
* BGK collision with a Smagorinsky sub-grid model (`lesConstant`),
* surface pressure integration for force and moment extraction.

It is a real CFD solve, but at the grid resolutions that are affordable inside
the Lua VM the effective Reynolds number is low, so the absolute coefficients
are higher than a full-scale simulation would give. Use the `calibration`
factors to correct them, or prefer the `pressure` solver. Expect tens of
seconds to a few minutes per vehicle configuration.

---

## Installation

1. Unzip `FluidDyn.zip` into your BeamNG `mods` folder (or zip the contents and
   drop it in `mods`).
2. Start the game and spawn any vehicle.
3. The first spawn of each configuration is solved and cached; later spawns of
   the same configuration load instantly.

---

## Configuration

`settings/fluiddyn/config.json`:

```json
{
  "enabled": true,
  "solver": "pressure",
  "speedsKmh": [20,40,60,80,100,120,140,160,180,200,300,400,500,600,700,900,1200],
  "fluids": ["air", "water"],
  "grid":      {"nx": 10, "ny": 8, "nz": 6, "maxDim": 32, "padding": 2.5},
  "lbm":       {"iterations": 250, "tau": 0.505, "uLattice": 0.1, "lesConstant": 0.14},
  "pressure":  {"groundHeight": 0.5, "Cp": 1.0, "Cpb": 0.2, "Cf": 0.0045},
  "buoyancy":  {"enabled": true, "air": true, "water": true},
  "runtime":   {"applyNodes": 8, "updateRate": 100, "maxForcePerNode": 200000},
  "calibration": {"Cd": 1.0, "Cs": 1.0, "Cl": 1.0, "CmRoll": 1.0, "CmPitch": 1.0, "CmYaw": 1.0},
  "progress":  {"show": true, "hudTtl": 2.5, "hudInterval": 1.5, "toastOnComplete": true},
  "cache":     {"dir": "/settings/fluiddyn/cache"}
}
```

* `runtime.applyNodes` — how many nodes receive the distributed aero force.
* `runtime.maxForcePerNode` — safety clamp per node.
* `calibration.*` — multiply each coefficient (use to tune against measured data).
* `progress.show` — set `false` to disable the HUD line and toasts.

---

## Offline validation with CfdOF / OpenFOAM

The built-in solvers run inside BeamNG's Lua VM and are approximations. For
validated numbers there is a second path that uses a real CFD code:

```
mod exports settings/fluiddyn/meshes/<hash>.stl
        ->  GitHub Actions (.github/workflows/cfdof.yml)
              FreeCAD 1.0 + CfdOF workbench + OpenFOAM 12
              snappyHexMesh + foamRun (steady, incompressible, k-omega SST)
        ->  cfdof_out/coefficients.json
        ->  committed to settings/fluiddyn/cfdof/<hash>.json
        ->  the mod fits polynomials through the measured points and uses them
```

The job is green end to end: it downloads the OpenFOAM 12 `.deb` directly
(the Foundation apt mirror redirects to plain http, which apt refuses), unpacks
the FreeCAD AppImage with `unsquashfs` because the runner has no FUSE, stubs
`FreeCADGui` so CfdOF imports headless, runs the mesh case (`Allmesh`) before
the solver case (`Allrun`), and commits the measured coefficients back to the
branch.  The results are published to
`settings/fluiddyn/cfdof/manual.json` (and `latest.json`).

Run it from the **Actions** tab (workflow *CfdOF validation*) or locally:

```bash
python3 tools/jbeam_to_stl.py vehicle.jbeam -o vehicle.stl
python3 tools/cfdof_sweep.py --stl vehicle.stl --hash <hash> --vehicle "My Car" \
    --speeds 20,100,300,700,1200 --fluids air --out cfdof_out
```

Full details, the case setup and the cost per speed point are in
[`docs/CFD_OF_PIPELINE.md`](docs/CFD_OF_PIPELINE.md).

`tools/jbeam_to_stl.py` converts a jbeam file to STL without launching the game;
the mod also exports the same mesh automatically while solving.

## Runtime behaviour

* Aero forces are applied at up to `applyNodes` well-spread nodes with
  `applyForceVector` in the physics step.
* The per-node force split is solved from the total force and torque with a
  6×6 least-squares system, so both net force and net moment are preserved.
* The native BeamNG aero force is subtracted first, so the two systems do not
  double-count.
* Buoyancy per node: `F = (ρ_fluid − ρ_node) · V_node · g`, using the node's
  estimated volume; `ρ_node` comes from the node mass divided by that volume.

---

## Caching

* `settings/fluiddyn/cache/<hash>.json` — one file per vehicle configuration,
  holding the fitted polynomials, the fit quality (R²), the mesh summary and the
  per-node buoyancy data.
* `settings/fluiddyn/manifest.json` — the shared progress manifest
  (`total`, `models`, `tested`).

Delete the cache directory to force a re-solve (for example after changing the
solver or the grid).

---

## Validation

`scripts/fluiddyn/headless_test.py` runs the Lua modules inside a Lua
interpreter with mocked BeamNG globals and checks the whole pipeline:

```bash
python3 -m venv .cache/venv && .cache/venv/bin/pip install lupa
.cache/venv/bin/python scripts/fluiddyn/headless_test.py
```

It verifies mesh extraction, voxelization, the pressure solve, polynomial
fitting, the progress manifest and the full `main.lua` lifecycle (solve →
cache → runtime force application → HUD/toast output).

---

## Known limitations

* The aerodynamic coefficients are computed for straight-ahead flow; sideslip
  and yaw effects at runtime are approximated by re-using the straight-flow
  coefficients.
* Buoyancy uses a simplified node volume (distance to the six nearest nodes).
* The `lbm` solver runs at low effective Reynolds number on affordable grids.
* The mod has not been tested in-game yet.

---

## License

This Source Code Form is subject to the terms of the bCDDL, v. 1.1.
