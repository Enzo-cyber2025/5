"""Make CfdOF importable under FreeCADCmd (no GUI).

Several CfdOF modules use the bare name ``FreeCADGui`` at import time (for
example ``CfdAnalysis.py`` ends with ``FreeCADGui.addCommand(...)``) without
ever importing it, relying on FreeCAD's GUI environment to provide it.  Under
``FreeCADCmd`` that name is undefined and importing the module raises
``NameError``.

This module installs a tiny import hook that injects a permissive stub for
``FreeCADGui`` into every ``CfdOF`` module as it is imported, so the workbench
can be driven completely headless.
"""

import importlib.abc
import importlib.util
import sys
import types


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


def make_gui_stub():
    """Build a FreeCADGui stand-in module."""
    gui = types.ModuleType("FreeCADGui")
    gui.Selection = _SelectionStub()
    gui.addCommand = _noop
    gui.addIconPath = _noop
    gui.doCommand = _noop
    gui.SendMsgToActiveView = _noop
    gui.SelectionCount = lambda: 0
    gui.activateWorkbench = _noop
    gui.addWorkbench = _noop
    gui.addPropertyToEditor = _noop
    gui.getMainWindow = lambda: None
    gui.activeDocument = lambda: None
    gui.activeView = lambda: None
    gui.getDocument = lambda *a, **k: None
    gui.getActiveGuiDocument = lambda *a, **k: None
    gui.activeWorkbench = lambda: _WorkbenchStub()
    gui.showMessageBox = _noop
    gui.updateGui = _noop
    gui.__getattr__ = lambda item: _noop
    return gui


class _GuiInjectingFinder(importlib.abc.MetaPathFinder):
    """Wrap the loader of CfdOF modules to pre-populate FreeCADGui."""

    def __init__(self, gui_stub):
        self.gui_stub = gui_stub

    def find_spec(self, fullname, path=None, target=None):
        if fullname != "CfdOF" and not fullname.startswith("CfdOF."):
            return None
        # let the normal machinery build the spec, then wrap its loader
        for finder in sys.meta_path:
            if finder is self:
                continue
            find = getattr(finder, "find_spec", None)
            if find is None:
                continue
            spec = find(fullname, path, target)
            if spec is not None and spec.loader is not None:
                spec.loader = _InjectingLoader(spec.loader, self.gui_stub)
                return spec
        return None


class _InjectingLoader(importlib.abc.Loader):
    def __init__(self, loader, gui_stub):
        self.loader = loader
        self.gui_stub = gui_stub

    def create_module(self, spec):
        create = getattr(self.loader, "create_module", None)
        if create is None:
            return None
        return create(spec)

    def exec_module(self, module):
        # FreeCADGui must be visible as a global before the module body runs
        module.__dict__.setdefault("FreeCADGui", self.gui_stub)
        module.__dict__.setdefault("Gui", self.gui_stub)
        self.loader.exec_module(module)


def install():
    """Register the stub module and the import hook (idempotent)."""
    gui_stub = sys.modules.get("FreeCADGui")
    if not isinstance(gui_stub, types.ModuleType) or not hasattr(
        gui_stub, "addCommand"
    ):
        gui_stub = make_gui_stub()
        sys.modules["FreeCADGui"] = gui_stub

    if not any(isinstance(f, _GuiInjectingFinder) for f in sys.meta_path):
        sys.meta_path.insert(0, _GuiInjectingFinder(gui_stub))
    return gui_stub


if __name__ == "__main__":
    install()
    print("FreeCADGui stub installed")
