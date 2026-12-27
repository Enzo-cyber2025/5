"""Minimal script to check that FreeCADCmd executes a file at all."""
import sys

print("HELLO_FROM_FREECADCMD name=%r" % (__name__,))
print("args=%r" % (sys.argv,))
import FreeCAD

print("FreeCAD version: %s" % FreeCAD.Version())
