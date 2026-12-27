#!/usr/bin/env python3
"""Diagnose which CfdOF module needs FreeCADGui under FreeCADCmd."""
import sys
import traceback


def _noop(*args, **kwargs):
    return None


class _SelectionStub(object):
    @staticmethod
    def getSelection():
        return []

    @staticmethod
    def clearSelection(*args, **kwargs):
        return None

    @staticmethod
    def addSelection(*args, **kwargs):
        return None

    @staticmethod
    def __getattr__(item):
        return _noop


class _WorkbenchStub(object):
    name = "None"


import types as _types

_gui = _types.ModuleType("FreeCADGui")
_gui.Selection = _SelectionStub()
_gui.addCommand = _noop
_gui.addIconPath = _noop
_gui.doCommand = _noop
_gui.SendMsgToActiveView = _noop
_gui.SelectionCount = lambda: 0
_gui.activateWorkbench = _noop
_gui.addWorkbench = _noop
_gui.getMainWindow = lambda: None
_gui.activeDocument = lambda: None
_gui.activeView = lambda: None
_gui.getDocument = lambda *a, **k: None
_gui.activeWorkbench = lambda: _WorkbenchStub()
_gui.showMessageBox = _noop
_gui.updateGui = _noop
_gui.__getattr__ = lambda item: _noop
sys.modules["FreeCADGui"] = _gui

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
