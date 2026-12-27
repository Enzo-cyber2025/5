# Offline validation with CfdOF / OpenFOAM

The mod ships two solvers that run inside BeamNG's Lua VM. Neither is a
validated CFD code. This pipeline adds a **real** one: FreeCAD + the
[CfdOF](https://github.com/jaheyns/CfdOF) workbench + OpenFOAM, driven from
GitHub Actions.

The results are written back into the mod, so a vehicle validated offline uses
the measured coefficients instead of the built-in approximation.

```
BeamNG (mod)                GitHub Actions                     BeamNG (mod)
-------------               --------------                     -------------
solves with the fast   ->   settings/fluiddyn/meshes/<hash>.stl
built-in solver            (exported automatically)
                           ->  tools/cfdof_sweep.py
                               -> tools/cfdof_solve.py  (FreeCADCmd + CfdOF)
                                   -> snappyHexMesh + simpleFoam (k-omega SST)
                               -> cfdof_out/coefficients.json
                           ->  artifact
settings/fluiddyn/cfdof/<hash>.json  <- (you copy the artifact here)
                           ->  mod prefers the measured data
```

---

## 1. Get the mesh out of the game

The mod exports the mesh automatically when it solves a vehicle
(`cfdof.exportStl = true` in `settings/fluiddyn/config.json`):

```
settings/fluiddyn/meshes/<hash>.stl
```

The STL is in **metres, Z-up**, in the vehicle's local frame
(x = forward, y = right, z = up), centred on the centre of gravity — the same
frame the mod uses internally, so the coefficients map back without rotation.

If you prefer, you can also produce the STL yourself from the jbeam with
`tools/jbeam_to_stl.py`.

## 2. Run the sweep

Either on GitHub Actions or locally.

### GitHub Actions

1. Commit the STL to `settings/fluiddyn/meshes/`.
2. Open **Actions → CfdOF validation → Run workflow**.
3. Fill in `stl`, `hash`, `vehicle`, `speeds`, `fluids`.
4. Download the `cfdof-<hash>` artifact when the job finishes.

The workflow installs OpenFOAM Foundation 11, the FreeCAD 1.0 AppImage and the
CfdOF workbench, then runs `tools/cfdof_sweep.py`.

### Locally

Requirements: FreeCAD ≥ 1.0 with the CfdOF workbench, OpenFOAM 9-13, Python 3.

```bash
# CfdOF into FreeCAD's Mod directory
git clone https://github.com/jaheyns/CfdOF ~/.local/share/FreeCAD/Mod/CfdOF

source /usr/lib/openfoam/openfoam11/etc/bashrc
python3 tools/cfdof_sweep.py \
    --stl settings/fluiddyn/meshes/<hash>.stl \
    --hash <hash> --vehicle "My Car" \
    --speeds 20,100,300,700,1200 --fluids air \
    --out cfdof_out
```

`FREECAD_CMD` may be set if `FreeCADCmd` is not on `PATH`.

## 3. Feed the results back

Copy `cfdof_out/coefficients.json` to:

```
settings/fluiddyn/cfdof/<hash>.json
```

On the next spawn of that configuration the mod reads it, fits polynomials
through the measured points and uses them instead of the built-in solver
(`cfdof.prefer = true`). The console log reports
`Using CfdOF/OpenFOAM results for <vehicle>`.

Set `cfdof.prefer = false` to keep the built-in solver and only archive the
measured data.

---

## What the case looks like

| Item | Setting |
|---|---|
| Physics | steady, incompressible, single phase |
| Turbulence | RANS, k-ω SST |
| Mesh | snappyHexMesh (ships with OpenFOAM; no cfMesh needed) |
| Domain | 5 L upstream, 10 L downstream, 5 W lateral, 5 H vertical |
| Inlet | far-field, uniform velocity, 2 % turbulence intensity |
| Body | fixed wall (no-slip) |
| Reporting | `forceCoeffs` function object on the body patch |
| Reference | frontal area and length from the mod (or the bbox) |

Drag axis = −x, lift axis = +z, so the coefficients line up with the mod's
conventions: `Cd` along the airflow, `Cl` along up, `Cs` lateral.

## Cost

Each speed point is a full mesh + solve. On a GitHub-hosted runner expect a few
minutes per point for a car-sized body at a coarse-to-medium mesh. Keep the
sweep to 3-5 speeds; the mod interpolates between them with cubic polynomials.

## Files

| File | Purpose |
|---|---|
| `tools/cfdof_solve.py` | one case: STL → CfdOF analysis → mesh → solve → `results.json` |
| `tools/cfdof_sweep.py` | drives several cases and merges them into the mod's format |
| `.github/workflows/cfdof.yml` | CI job that installs the toolchain and runs the sweep |
