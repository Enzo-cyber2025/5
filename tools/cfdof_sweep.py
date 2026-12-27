#!/usr/bin/env python3
"""Run CfdOF over a speed/fluid sweep and merge the results for the mod.

For every (fluid, speed) pair this writes a case description, runs
``FreeCADCmd tools/cfdof_solve.py`` and collects ``results.json``.  The merged
output is written in the layout the mod reads from
``settings/fluiddyn/cfdof/<hash>.json``:

    {
      "version": 1, "hash": "...", "vehicle": "...", "source": "cfdof",
      "measured": {
        "air":   {"xs": [m/s, ...], "Cd": [...], "Cs": [...], "Cl": [...],
                  "CmRoll": [...], "CmPitch": [...], "CmYaw": [...]},
        "water": { ... }
      }
    }

Usage
-----
    python tools/cfdof_sweep.py --stl vehicle.stl --hash <hash> --out results
    python tools/cfdof_sweep.py --stl vehicle.stl --hash <hash> --out results \
        --speeds 20,100,300,700,1200 --fluids air

FreeCADCmd must be on PATH (or set $FREECAD_CMD).
"""

import argparse
import json
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
COEFFS = ("Cd", "Cs", "Cl", "CmRoll", "CmPitch", "CmYaw")

FLUIDS = {
    "air": {"rho": 1.225, "nu": 1.5e-5, "name": "Air"},
    "water": {"rho": 1000.0, "nu": 1.0e-6, "name": "Water"},
}


def run_case(stl, out_dir, speed_kmh, fluid_key, case_cfg):
    """Run one CfdOF case and return its results dict."""
    fluid = FLUIDS[fluid_key]
    case = {
        "stl": os.path.abspath(stl),
        "outDir": os.path.abspath(out_dir),
        "hash": case_cfg["hash"],
        "vehicle": case_cfg["vehicle"],
        "speedKmh": speed_kmh,
        "fluidName": fluid["name"],
        "fluid": {"rho": fluid["rho"], "nu": fluid["nu"]},
        "frontalArea": case_cfg.get("frontalArea"),
        "lengthRef": case_cfg.get("lengthRef"),
        "domain": case_cfg.get("domain", {}),
        "meshUtility": case_cfg.get("meshUtility", "snappyHexMesh"),
        "clmax": case_cfg.get("clmax", 0.05),
        "cellsBetweenLevels": case_cfg.get("cellsBetweenLevels", 3),
        "turbulence": case_cfg.get("turbulence", "RANS"),
        "turbulenceModel": case_cfg.get("turbulenceModel", "kOmegaSST"),
        "maxIterations": case_cfg.get("maxIterations", 1000),
    }

    os.makedirs(out_dir, exist_ok=True)
    cfg_path = os.path.join(out_dir, "cfdof_case.json")
    with open(cfg_path, "w") as fh:
        json.dump(case, fh, indent=2)

    env = dict(os.environ)
    env["CFDOF_CONFIG"] = cfg_path
    freecad_cmd = os.environ.get("FREECAD_CMD", "FreeCADCmd")
    script = os.path.join(HERE, "cfdof_solve.py")

    print("[sweep] {} {} km/h -> {}".format(fluid_key, speed_kmh, out_dir))
    log_path = os.path.join(out_dir, "freecadcmd.log")
    with open(log_path, "w") as log_fh:
        proc = subprocess.run([freecad_cmd, script], env=env,
                              stdout=log_fh, stderr=subprocess.STDOUT)
    if proc.returncode != 0:
        raise RuntimeError("CfdOF run failed for {} km/h (exit {}); "
                           "see {}".format(speed_kmh, proc.returncode, log_path))

    results_path = os.path.join(out_dir, "results.json")
    if not os.path.exists(results_path):
        raise RuntimeError("CfdOF produced no results.json for {} km/h; "
                           "see {}".format(speed_kmh, log_path))
    with open(results_path, "r") as fh:
        return json.load(fh)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--stl", required=True, help="vehicle STL exported by the mod")
    ap.add_argument("--hash", required=True, help="configuration hash used by the mod")
    ap.add_argument("--vehicle", default="unknown")
    ap.add_argument("--out", default="cfdof_results", help="output directory")
    ap.add_argument("--speeds", default="20,100,300,700,1200",
                    help="comma separated km/h values (keep it small: each is a full solve)")
    ap.add_argument("--fluids", default="air", help="comma separated: air,water")
    ap.add_argument("--frontal-area", type=float, default=None)
    ap.add_argument("--length-ref", type=float, default=None)
    ap.add_argument("--mesh-utility", default="snappyHexMesh")
    ap.add_argument("--clmax", type=float, default=0.05)
    ap.add_argument("--max-iterations", type=int, default=1000)
    args = ap.parse_args()

    speeds = [float(s) for s in args.speeds.split(",") if s.strip()]
    fluids = [f.strip() for f in args.fluids.split(",") if f.strip()]

    case_cfg = {
        "hash": args.hash,
        "vehicle": args.vehicle,
        "frontalArea": args.frontal_area,
        "lengthRef": args.length_ref,
        "meshUtility": args.mesh_utility,
        "clmax": args.clmax,
        "maxIterations": args.max_iterations,
    }

    measured = {f: {"xs": [], **{c: [] for c in COEFFS}} for f in fluids}

    for fluid_key in fluids:
        for speed in speeds:
            case_dir = os.path.join(args.out, "{}_{}kmh".format(fluid_key, int(speed)))
            try:
                res = run_case(args.stl, case_dir, speed, fluid_key, case_cfg)
            except Exception as exc:
                print("[sweep] case failed: {}".format(exc))
                log_path = os.path.join(case_dir, "freecadcmd.log")
                if os.path.exists(log_path):
                    print("[sweep] --- {} tail ---".format(log_path))
                    with open(log_path, "r") as fh:
                        lines = fh.readlines()
                    for line in lines[-80:]:
                        print(line.rstrip())
                raise
            bucket = measured[fluid_key]
            bucket["xs"].append(speed / 3.6)
            for c in COEFFS:
                bucket[c].append(res["measured"].get(c, 0.0))

    merged = {
        "version": 1,
        "hash": args.hash,
        "vehicle": args.vehicle,
        "source": "cfdof",
        "solver": "CfdOF / OpenFOAM",
        "testedAt": int(__import__("time").time()),
        "measured": measured,
        "speedsKmh": speeds,
        "fluids": fluids,
    }

    os.makedirs(args.out, exist_ok=True)
    out_path = os.path.join(args.out, "coefficients.json")
    with open(out_path, "w") as fh:
        json.dump(merged, fh, indent=2)
    print("[sweep] wrote {}".format(out_path))
    print(json.dumps(merged, indent=2)[:2000])


if __name__ == "__main__":
    main()
