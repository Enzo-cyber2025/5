#!/usr/bin/env python3
"""Write a single CfdOF case description (used by the CI probe step)."""
import json
import os
import sys

stl = sys.argv[1]
out = sys.argv[2]
speed = float(sys.argv[3]) if len(sys.argv) > 3 else 20.0

os.makedirs(out, exist_ok=True)
case = {
    "stl": os.path.abspath(stl),
    "outDir": os.path.abspath(out),
    "hash": "probe",
    "vehicle": "TestVehicle",
    "speedKmh": speed,
    "fluidName": "Air",
    "fluid": {"rho": 1.225, "nu": 1.5e-5},
    "frontalArea": None,
    "lengthRef": None,
    "domain": {},
    "meshUtility": "snappyHexMesh",
    "clmax": 0.05,
    "cellsBetweenLevels": 3,
    "turbulence": "RANS",
    "turbulenceModel": "kOmegaSST",
    "maxIterations": 50,
}
path = os.path.join(out, "cfdof_case.json")
with open(path, "w") as fh:
    json.dump(case, fh, indent=2)
print("case written: %s" % path)
