#!/usr/bin/env python3
"""Diagnose which CfdOF module needs FreeCADGui under FreeCADCmd."""
import sys
import traceback


class _Sel(object):
    @staticmethod
    def getSelection():
        return []


class _Gui(object):
    Selection = _Sel()

    @staticmethod
    def doCommand(cmd):
        return None

    @staticmethod
    def SendMsgToActiveView(*a, **k):
        return None

    @staticmethod
    def SelectionCount():
        return 0


print("GuiUp: %r" % (getattr(__import__("FreeCAD"), "GuiUp", "MISSING"),))
print("FreeCAD version: %r" % (__import__("FreeCAD").Version(),))
sys.modules["FreeCADGui"] = _Gui()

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
