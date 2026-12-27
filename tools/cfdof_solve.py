#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Headless CfdOF (FreeCAD + OpenFOAM) aerodynamics run for FluidDyn.

CfdOF (https://github.com/jaheyns/CfdOF) is a FreeCAD workbench that drives
OpenFOAM.  Everything below uses only its non-GUI classes, so it runs from
``FreeCADCmd`` with no display:

    FreeCADCmd tools/cfdof_solve.py

The case description is read from the JSON file named by the ``CFDOF_CONFIG``
environment variable (default: ``cfdof_case.json`` next to this script).

Pipeline
--------
1. import the vehicle STL exported by the mod (metres, Z-up)
2. scale it to millimetres (CfdOF's internal unit) and build a far-field box
3. create the CfdOF analysis: steady incompressible RANS (k-omega SST)
4. wall boundary on the body, far-field/open boundary on the box
5. force-coefficient reporting function (drag / lift / moment axes)
6. write the mesh case and the solver case
7. run the generated ``Allrun`` script (blockMesh + snappyHexMesh + simpleFoam)
8. parse ``postProcessing/forceCoeffs*/coefficient.dat`` into results.json

The output has the same shape as the mod's cache files, so it can be dropped
into ``settings/fluiddyn/cfdof/<hash>.json`` and used directly.
"""

import json
import math
import os
import re
import subprocess
import sys

# --------------------------------------------------------------------------
# FreeCAD / CfdOF imports.  FreeCADCmd provides the FreeCAD modules; CfdOF
# must be installed into FreeCAD's Mod directory (see the CI workflow).
# --------------------------------------------------------------------------
# CfdOF touches FreeCADGui at import time (addCommand, doCommand, workbench
# lookups) even under FreeCADCmd.  Provide a complete-enough stand-in so the
# headless runs never need a real GUI module.
try:
    import sys as _sys


    class _GuiStub(object):
        """Minimal FreeCADGui replacement for headless CfdOF use."""

        class _Selection(object):
            @staticmethod
            def getSelection():
                return []

            @staticmethod
            def clearSelection(*args, **kwargs):
                return None

            @staticmethod
            def addSelection(*args, **kwargs):
                return None

        Selection = _Selection()

        @staticmethod
        def addCommand(name, command):
            return None

        @staticmethod
        def addIconPath(path):
            return None

        @staticmethod
        def doCommand(cmd):
            return None

        @staticmethod
        def SendMsgToActiveView(*args, **kwargs):
            return None

        @staticmethod
        def SelectionCount():
            return 0

        @staticmethod
        def getDocument(*args, **kwargs):
            return None

        @staticmethod
        def activeDocument():
            return None

        @staticmethod
        def activeView():
            return None

        @staticmethod
        def showMessageBox(*args, **kwargs):
            return None

        @staticmethod
        def activateWorkbench(*args, **kwargs):
            return None

        @staticmethod
        def addWorkbench(*args, **kwargs):
            return None

        @staticmethod
        def getMainWindow():
            return None

        @staticmethod
        def activeWorkbench():
            class _WB(object):
                name = "None"

            return _WB()

        @staticmethod
        def getActiveGuiDocument(*args, **kwargs):
            return None

        @staticmethod
        def updateGui(*args, **kwargs):
            return None

        def __getattr__(self, item):
            # anything else CfdOF asks for: return a no-op callable
            return lambda *args, **kwargs: None

    _sys.modules.setdefault("FreeCADGui", _GuiStub())
except Exception:  # pragma: no cover - only meaningful inside FreeCAD
    pass

try:
    import FreeCAD
    import Part
    from CfdOF import CfdAnalysis
    from CfdOF import CfdTools
    from CfdOF import CfdImportSTL
    from CfdOF.Mesh import CfdMesh
    from CfdOF.Mesh import CfdMeshTools
    from CfdOF.Solve import CfdPhysicsSelection
    from CfdOF.Solve import CfdFluidMaterial
    from CfdOF.Solve import CfdInitialiseFlowField
    from CfdOF.Solve import CfdSolverFoam
    from CfdOF.Solve import CfdFluidBoundary
    from CfdOF.Solve import CfdCaseWriterFoam
    from CfdOF.PostProcess import CfdReportingFunction
except Exception as exc:  # pragma: no cover - only meaningful inside FreeCAD
    sys.stderr.write(
        "This script must be run with FreeCADCmd and CfdOF installed.\n"
        "Error: {}\n".format(exc)
    )
    raise


# --------------------------------------------------------------------------
# helpers
# --------------------------------------------------------------------------
def log(msg):
    sys.stdout.write("[cfdof] {}\n".format(msg))
    sys.stdout.flush()


def load_config():
    path = os.environ.get("CFDOF_CONFIG")
    if not path:
        path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "cfdof_case.json")
    with open(path, "r") as fh:
        return json.load(fh)


def set_prop(obj, name, value):
    """Set a CfdOF/FreeCAD property only if it exists (API drift safety)."""
    if hasattr(obj, name):
        setattr(obj, name, value)
        return True
    return False


def mm(value_m):
    """metres -> millimetres string accepted by FreeCAD quantity properties."""
    return "{} mm".format(value_m * 1000.0)


def mm2(value_m2):
    return "{} mm^2".format(value_m2 * 1.0e6)


def mm_s(value_m_s):
    return "{} mm/s".format(value_m_s * 1000.0)


def bbox_of(shape):
    bb = shape.BoundBox
    return bb.XLength, bb.YLength, bb.ZLength


# --------------------------------------------------------------------------
# 1. geometry
# --------------------------------------------------------------------------
def import_body(stl_path, doc):
    """Import an STL (metres) and return a millimetre-scaled Part shape."""
    CfdImportSTL.open(stl_path)
    stem = os.path.splitext(os.path.basename(stl_path))[0]
    mesh_obj = None
    for obj in doc.Objects:
        if obj.isDerivedFrom("Mesh::Feature") and obj.Name == stem:
            mesh_obj = obj
            break
    if mesh_obj is None:
        mesh_obj = next((o for o in doc.Objects if o.isDerivedFrom("Mesh::Feature")), None)
    if mesh_obj is None:
        raise RuntimeError("CfdImportSTL did not create a mesh object")

    log("STL imported: {} triangles".format(mesh_obj.Mesh.CountFacets))

    # mesh -> B-rep shape (tolerance is a chordal tolerance in mm)
    shape = Part.Shape()
    shape.makeShapeFromMesh(mesh_obj.Mesh.Topology, 0.01)
    doc.removeObject(mesh_obj.Name)

    # metres -> millimetres (CfdOF works in mm)
    try:
        shape.scale(1000.0)
    except Exception:
        shape.Placement = FreeCAD.Placement(
            FreeCAD.Vector(0, 0, 0), FreeCAD.Rotation(), FreeCAD.Vector(1000, 1000, 1000)
        )
    return shape


def build_domain(body_shape, cfg):
    """Far-field box around the body, in mm."""
    domain = cfg.get("domain", {})
    up = domain.get("upstream", 5.0)      # body lengths upstream
    down = domain.get("downstream", 10.0)  # body lengths downstream
    lat = domain.get("lateral", 5.0)       # body widths to each side
    vert = domain.get("vertical", 5.0)     # body heights above/below

    bb = body_shape.BoundBox
    L = max(bb.XLength, 1.0)
    W = max(bb.YLength, 1.0)
    H = max(bb.ZLength, 1.0)

    x0 = bb.XMin - up * L
    x1 = bb.XMax + down * L
    y0 = bb.YMin - lat * W
    y1 = bb.YMax + lat * W
    z0 = bb.ZMin - vert * H
    z1 = bb.ZMax + vert * H

    box = Part.makeBox(x1 - x0, y1 - y0, z1 - z0, FreeCAD.Vector(x0, y0, z0))
    return box, (x0, x1, y0, y1, z0, z1)


# --------------------------------------------------------------------------
# 2. CfdOF analysis
# --------------------------------------------------------------------------
def make_analysis(doc, body_shape, box_shape, cfg):
    speed_ms = cfg["speedKmh"] / 3.6
    fluid = cfg.get("fluid", {})
    rho = fluid.get("rho", 1.225)
    nu = fluid.get("nu", 1.5e-5)

    doc.recompute()

    # --- body and domain as Part objects -------------------------------
    body_obj = doc.addObject("Part::Feature", "Body")
    body_obj.Shape = body_shape
    body_obj.Label = "body"
    box_obj = doc.addObject("Part::Feature", "Domain")
    box_obj.Shape = box_shape
    box_obj.Label = "domain"

    body_compound = doc.addObject("Part::Compound", "BodyCompound")
    body_compound.Links = [body_obj]
    mesh_compound = doc.addObject("Part::Compound", "MeshCompound")
    mesh_compound.Links = [box_obj, body_compound]
    doc.recompute()

    # --- analysis -------------------------------------------------------
    analysis = CfdAnalysis.makeCfdAnalysis("CfdAnalysis")
    CfdTools.setActiveAnalysis(analysis)
    set_prop(analysis, "OutputPath", cfg["outDir"])
    doc.recompute()

    physics = CfdPhysicsSelection.makeCfdPhysicsSelection()
    analysis.addObject(physics)
    physics.Time = "Steady"
    physics.Phase = "Single"
    physics.Flow = "Incompressible"
    physics.Turbulence = cfg.get("turbulence", "RANS")
    if physics.Turbulence == "RANS":
        physics.TurbulenceModel = cfg.get("turbulenceModel", "kOmegaSST")
    physics.gx = "0 m/s^2"
    physics.gy = "0 m/s^2"
    physics.gz = "0 m/s^2"

    material = CfdFluidMaterial.makeCfdFluidMaterial("FluidProperties")
    analysis.addObject(material)
    mat = material.Material
    mat["Name"] = cfg.get("fluidName", "Air")
    mat["Density"] = "{} kg/m^3".format(rho)
    mat["DynamicViscosity"] = "{} kg/m/s".format(rho * nu)

    initial = CfdInitialiseFlowField.makeCfdInitialFlowField()
    analysis.addObject(initial)

    solver = CfdSolverFoam.makeCfdSolverFoam()
    analysis.addObject(solver)
    set_prop(solver, "MaxIterations", cfg.get("maxIterations", 1000))
    set_prop(solver, "Parallel", False)

    # --- mesh -----------------------------------------------------------
    mesh = CfdMesh.makeCfdMesh("BodyMesh")
    analysis.addObject(mesh)
    mesh.Part = mesh_compound
    set_prop(mesh, "MeshUtility", cfg.get("meshUtility", "snappyHexMesh"))
    set_prop(mesh, "ElementDimension", "3D")
    set_prop(mesh, "CharacteristicLengthMax", mm(cfg.get("clmax", 0.05) * max(bbox_of(body_shape))))
    set_prop(mesh, "CellsBetweenLevels", cfg.get("cellsBetweenLevels", 3))
    # a point that is definitely inside the fluid (far from the body)
    set_prop(mesh, "PointInMesh", {"x": mm(-cfg.get("clmax", 0.05) * 0), "y": "0 mm", "z": "0 mm"})
    doc.recompute()

    # --- boundaries -----------------------------------------------------
    wall = CfdFluidBoundary.makeCfdFluidBoundary("bodyWall")
    analysis.addObject(wall)
    wall.Label = "bodyWall"
    wall.BoundaryType = "wall"
    wall.BoundarySubType = "fixedWall"
    wall.ShapeRefs = [(body_compound, ("",))]
    doc.recompute()

    far = CfdFluidBoundary.makeCfdFluidBoundary("farField")
    analysis.addObject(far)
    far.Label = "farField"
    far.BoundaryType = "open"
    far.BoundarySubType = "farField"
    far.VelocityIsCartesian = True
    far.Ux = mm_s(-speed_ms)   # air flows towards -x, i.e. the car drives +x
    far.Uy = "0 mm/s"
    far.Uz = "0 mm/s"
    far.Pressure = "0 Pa"
    far.TurbulenceInletSpecification = "intensityAndLengthScale"
    far.TurbulenceIntensityPercentage = "2"
    far.TurbulenceLengthScale = mm(0.07 * max(bbox_of(body_shape)))
    far.ShapeRefs = [(box_obj, ("",))]
    doc.recompute()

    # --- force coefficients --------------------------------------------
    frontal_area = cfg.get("frontalArea")
    if not frontal_area:
        _, wy, hz = bbox_of(body_shape)
        frontal_area = (wy * hz) / 1.0e6  # mm^2 -> m^2
    length_ref = cfg.get("lengthRef")
    if not length_ref:
        length_ref = bbox_of(body_shape)[0] / 1000.0

    report = CfdReportingFunction.makeCfdReportingFunction("ForceCoeffs")
    analysis.addObject(report)
    report.Label = "ForceCoeffs"
    report.ReportingFunctionType = "ForceCoefficients"
    report.Patch = wall
    report.CentreOfRotation = FreeCAD.Vector(0, 0, 0)
    report.Lift = FreeCAD.Vector(0, 0, 1)
    report.Drag = FreeCAD.Vector(-1, 0, 0)
    set_prop(report, "LengthRef", mm(length_ref))
    set_prop(report, "AreaRef", mm2(frontal_area))
    set_prop(report, "ReferenceDensity", "{} kg/mm^3".format(rho * 1.0e-9))
    set_prop(report, "MagnitudeUInf", mm_s(speed_ms))
    doc.recompute()

    return analysis, mesh, speed_ms, frontal_area, length_ref


# --------------------------------------------------------------------------
# 3. write + run
# --------------------------------------------------------------------------
def write_and_run(analysis, mesh, out_dir):
    log("Writing mesh case ...")
    CfdMeshTools.CfdMeshTools(mesh).writeMesh()

    log("Writing solver case ...")
    CfdCaseWriterFoam.CfdCaseWriterFoam(analysis).writeCase()

    allrun = os.path.join(out_dir, "Allrun")
    if not os.path.exists(allrun):
        # the case writer may place it inside the case folder
        candidates = []
        for root, _dirs, files in os.walk(out_dir):
            if "Allrun" in files:
                candidates.append(os.path.join(root, "Allrun"))
        if not candidates:
            raise RuntimeError("Allrun script was not generated in {}".format(out_dir))
        allrun = candidates[0]

    log("Running {} ...".format(allrun))
    os.chmod(allrun, 0o755)
    proc = subprocess.run([allrun], cwd=os.path.dirname(allrun),
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    sys.stdout.write(proc.stdout.decode("utf-8", "replace")[-8000:])
    if proc.returncode != 0:
        raise RuntimeError("Allrun failed with exit code {}".format(proc.returncode))


# --------------------------------------------------------------------------
# 4. parse the force coefficients
# --------------------------------------------------------------------------
COEFF_COLUMNS = ("Cd", "Cs", "Cl", "CmRoll", "CmPitch", "CmYaw")


def parse_force_coeffs(out_dir):
    """Return the last converged row of the OpenFOAM forceCoeffs output."""
    matches = []
    for root, _dirs, files in os.walk(out_dir):
        for name in files:
            if name.startswith("coefficient") and name.endswith(".dat"):
                matches.append(os.path.join(root, name))
    if not matches:
        raise RuntimeError("no forceCoeffs coefficient.dat found under {}".format(out_dir))

    path = sorted(matches)[-1]
    log("Parsing {}".format(path))

    header = None
    last = None
    with open(path, "r") as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            if line.startswith("#"):
                header = line.lstrip("#").split()
                continue
            last = [float(v) for v in line.split()]

    if header is None or last is None:
        raise RuntimeError("coefficient.dat has no usable data")

    values = {}
    for i, name in enumerate(header):
        if name in COEFF_COLUMNS and i < len(last):
            values[name] = last[i]
    for name in COEFF_COLUMNS:
        values.setdefault(name, 0.0)
    return values, path


# --------------------------------------------------------------------------
# main
# --------------------------------------------------------------------------
def main():
    cfg = load_config()
    out_dir = os.path.abspath(cfg["outDir"])
    os.makedirs(out_dir, exist_ok=True)

    doc = FreeCAD.newDocument("fluiddyn_cfdof")
    body_shape = import_body(cfg["stl"], doc)
    box_shape, _ = build_domain(body_shape, cfg)

    analysis, mesh, speed_ms, frontal_area, length_ref = make_analysis(
        doc, body_shape, box_shape, cfg
    )

    write_and_run(analysis, mesh, out_dir)

    coeffs, src = parse_force_coeffs(out_dir)

    results = {
        "source": "cfdof",
        "solver": "CfdOF / OpenFOAM (snappyHexMesh + simpleFoam, kOmegaSST)",
        "hash": cfg.get("hash", "unknown"),
        "vehicle": cfg.get("vehicle", "unknown"),
        "speedKmh": cfg["speedKmh"],
        "speedMs": speed_ms,
        "fluid": cfg.get("fluidName", "Air"),
        "frontalArea": frontal_area,
        "lengthRef": length_ref,
        "measured": {
            "Cd": coeffs["Cd"],
            "Cs": coeffs["Cs"],
            "Cl": coeffs["Cl"],
            "CmRoll": coeffs["CmRoll"],
            "CmPitch": coeffs["CmPitch"],
            "CmYaw": coeffs["CmYaw"],
        },
        "coefficientFile": src,
    }

    out_json = os.path.join(out_dir, "results.json")
    with open(out_json, "w") as fh:
        json.dump(results, fh, indent=2)
    log("Wrote {}".format(out_json))
    log(json.dumps(results["measured"], indent=2))
    return results


if __name__ == "__main__":
    main()
