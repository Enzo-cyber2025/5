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
import types as _types

_stub = _types.ModuleType("FreeCADGui")
_stub.Selection = _Gui.Selection
_stub.addCommand = lambda name, command=None: None
_stub.addIconPath = lambda path=None: None
_stub.doCommand = lambda cmd="": None
_stub.SendMsgToActiveView = lambda *a, **k: None
_stub.SelectionCount = lambda: 0
_stub.activateWorkbench = lambda *a, **k: None
_stub.activeWorkbench = lambda: _Gui.activeWorkbench()
_stub.addWorkbench = lambda *a, **k: None
_stub.__getattr__ = lambda item: (lambda *a, **k: None)
sys.modules["FreeCADGui"] = _stub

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
