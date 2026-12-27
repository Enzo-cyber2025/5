#!/usr/bin/env python3
"""Diagnose which CfdOF module needs FreeCADGui under FreeCADCmd."""
import os
import sys
import traceback


sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gui_stub import install as _install_gui_stub

_install_gui_stub()

mods = [
    "CfdOF",
    "CfdOF.CfdTools",
    "CfdOF.CfdAnalysis",
    "CfdOF.CfdImportSTL",
    "CfdOF.CfdDependencyData",
    "CfdOF.Mesh.CfdMesh",
    "CfdOF.Mesh.CfdMeshTools",
    "CfdOF.Solve.CfdPhysicsSelection",
    "CfdOF.Solve.CfdFluidMaterial",
    "CfdOF.Solve.CfdInitialiseFlowField",
    "CfdOF.Solve.CfdSolverFoam",
    "CfdOF.Solve.CfdFluidBoundary",
    "CfdOF.Solve.CfdCaseWriterFoam",
    "CfdOF.Solve.CfdRunnableFoam",
    "CfdOF.PostProcess.CfdReportingFunction",
]
for name in mods:
    try:
        __import__(name)
        print("OK   %s" % name)
    except Exception:
        print("FAIL %s" % name)
        traceback.print_exc()
        break
