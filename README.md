# FluidDyn — CFD Aerodynamics & Buoyancy Mod for BeamNG.drive

**Status: experimental / untested in BeamNG.**  
This mod computes a lightweight 3D lattice-Boltzmann CFD simulation for each vehicle and uses the results to drive aerodynamic forces and per-node buoyancy at runtime. It is designed to be self-contained, cache-friendly, and safe to leave enabled.

---

## What it does

1. **Auto-detects every spawned vehicle** via an auto-load extension.
2. **Ignores** the vehicle's existing aero configuration (`dragCoef`, `liftCoef`, pressure volumes, etc.).
3. **Builds a 3D mesh** from the vehicle's jbeam nodes and triangles, transformed into the vehicle's local frame (forward / right / up).
4. **Runs a D3Q15 Lattice-Boltzmann solver** in the background for two fluids:
   - air (ρ = 1.225 kg/m³, ν = 1.5e-5 m²/s)
   - water (ρ = 1000 kg/m³, ν = 1.0e-6 m²/s)
5. **Tests 17 speed points** from 20 to 1200 km/h:
   - 20–200 in 20 km/h steps
   - 300–700 in 100 km/h steps
   - 700, 900, 1200 km/h (the 700–1200 range uses 200 km/h steps, with 900–1200 at 300 km/h steps)
6. **Fits cubic polynomials** to the resulting drag, side-force, lift and moment coefficients versus speed.
7. **Computes node densities** from each node's Voronoi-like local volume and uses that to decide whether each node floats or sinks in air/water.
8. **Blocks the vehicle** from driving until all CFD simulations complete, then applies the cached results.
9. **Processes preinstalled mods** automatically — every vehicle/mod is tested once and cached by a stable hash of its part configuration.

---

## Installation

1. Download `FluidDyn.zip` (or clone this repository).
2. Copy the contents into your BeamNG `mods` folder (or zip it and place it in `mods`).
3. Start BeamNG.
4. Spawn any vehicle. The mod will:
   - Detect it as a vehicle (requires a `triangles` section).
   - Freeze it for ~10–60 seconds while it runs the CFD.
   - Save the results to `settings/fluiddyn/cache/<hash>.json`.
5. Subsequent spawns of the same configuration load the cache instantly.

---

## Configuration

Edit `settings/fluiddyn/config.json` to tune:

```json
{
  "enabled": true,
  "speedsKmh": [20,40,60,80,100,120,140,160,180,200,300,400,500,600,700,900,1200],
  "fluids": ["air","water"],
  "grid": {"nx": 18, "ny": 10, "nz": 10, "maxDim": 24},
  "lbm": {"iterations": 60, "tau": 0.8, "uLattice": 0.05},
  "buoyancy": {"enabled": true, "air": true, "water": true},
  "runtime": {"applyNodes": 8, "updateRate": 100, "maxForcePerNode": 200000},
  "calibration": {"Cd": 1.0, "Cs": 1.0, "Cl": 1.0, "CmRoll": 1.0, "CmPitch": 1.0, "CmYaw": 1.0},
  "cache": {"dir": "/settings/fluiddyn/cache"}
}
```

- Lower `nx`/`ny`/`nz` or `iterations` for faster simulation (less accurate).
- Raise `applyNodes` to distribute forces over more nodes (smoother, slightly slower).
- Set `enabled: false` to disable the mod entirely.

---

## How the CFD works

The solver is a simplified D3Q15 Lattice-Boltzmann method:

- The vehicle is voxelized into a regular grid (default 18×10×10).
- Inlet boundary: fixed velocity (uLattice).
- Outlet: zero-gradient.
- Walls: bounce-back (no-slip).
- Each speed point runs 60 iterations.
- Surface force is measured on solid-fluid boundary cells using the momentum exchange method.
- Forces and moments are integrated to produce Cd, Cs, Cl, CmRoll, CmPitch, CmYaw.

**Important:** This is a coarse, real-time-oriented solver. It is not a replacement for professional CFD. It is designed to be fast enough to run inside BeamNG's Lua VM on spawn.

---

## Runtime behavior

- Aero forces are applied at 8 well-distributed nodes using `applyForceVector` in the physics step.
- The force distribution is computed from the total force and torque using a least-squares solve (6×6 linear system) so that both net force and net moment are preserved.
- Buoyancy is applied per-node:
  - In water: `F = (ρ_water − ρ_node) · V_node · g`
  - In air (if enabled): `F = (ρ_air − ρ_node) · V_node · g`
- The mod subtracts the native BeamNG aero forces so the two systems do not double-count.

---

## Caching

Each vehicle configuration gets a stable hash based on:
- Vehicle name / directory
- Part configuration (parts tree)

Cache files are stored in `settings/fluiddyn/cache/<hash>.json`.  
The mod also maintains `settings/fluiddyn/cache/manifest.json` with a list of all tested configurations.

---

## Known limitations

- The LBM solver is coarse and may not capture fine aerodynamic details.
- Force application is limited to 8 nodes by default; increase `applyNodes` for smoother behavior.
- Buoyancy uses a simplified node volume estimate (distance to 6 nearest neighbors).
- The mod has not been tested inside BeamNG yet. Please report crashes or bad physics.
- Very high speeds (1200 km/h) may produce numerical noise in the LBM solver.

---

## License

This Source Code Form is subject to the terms of the bCDDL, v. 1.1.
