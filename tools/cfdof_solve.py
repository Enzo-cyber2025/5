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
# CfdOF references the bare name FreeCADGui at import time (CfdAnalysis.py
# ends with FreeCADGui.addCommand(...)) without importing it, so a small import
# hook injects a stub before any CfdOF module body runs.
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "ci"))
from gui_stub import install as _install_gui_stub  # noqa: E402

_install_gui_stub()

try:
    import FreeCAD
    import Mesh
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
    """Import an STL (metres) and return a millimetre-scaled Part shape.

    ``CfdImportSTL.open`` creates a *new* document of its own and returns it,
    so the mesh objects have to be collected from there rather than from the
    analysis document.
    """
    stl_path = os.path.abspath(stl_path)
    mesh_objs = []

    imported_doc = None
    try:
        imported_doc = CfdImportSTL.open(stl_path)
    except Exception as exc:
        log("CfdImportSTL.open failed ({}), falling back to Mesh.insert".format(exc))
        imported_doc = None

    if imported_doc is not None:
        mesh_objs = [o for o in imported_doc.Objects if o.isDerivedFrom("Mesh::Feature")]

    if not mesh_objs:
        # plain ASCII/binary STL: the standard importer is enough
        try:
            import Mesh

            stem = os.path.splitext(os.path.basename(stl_path))[0]
            Mesh.insert(stl_path, doc.Name)
            doc.recompute()
            mesh_objs = [o for o in doc.Objects if o.isDerivedFrom("Mesh::Feature")]
        except Exception as exc:
            raise RuntimeError("could not import {} ({})".format(stl_path, exc))

    if not mesh_objs:
        raise RuntimeError("no Mesh::Feature was created from {}".format(stl_path))

    stem = os.path.splitext(os.path.basename(stl_path))[0]
    mesh_obj = next((o for o in mesh_objs if o.Name == stem), mesh_objs[0])
    # if the STL holds several solids, merge them into one shape
    meshes = [o.Mesh for o in mesh_objs]
    log("STL imported: {} triangles in {} object(s)".format(
        sum(m.CountFacets for m in meshes), len(meshes)))

    for obj in mesh_objs:
        try:
            obj.Document.removeObject(obj.Name)
        except Exception:
            pass
    if imported_doc is not None and imported_doc is not doc:
        try:
            FreeCAD.closeDocument(imported_doc.Name)
        except Exception:
            pass
    # closing the import document leaves FreeCAD.ActiveDocument unset
    if FreeCAD.ActiveDocument is None or FreeCAD.ActiveDocument is not doc:
        FreeCAD.ActiveDocument = doc

    # CfdOF works in millimetres and the mod exports metres, so scale the
    # geometry up by 1000.  Mesh.MeshObject has no scale() in this FreeCAD
    # build, so the vertex list is rebuilt explicitly.
    scaled = []
    for m in meshes:
        piece = Part.Shape()
        piece.makeShapeFromMesh(m.Topology, 0.01)
        # Part.Shape.scale() exists on the B-rep, unlike on Mesh.MeshObject
        try:
            piece.scale(1000.0)
        except Exception as exc:
            log("Part.Shape.scale failed ({})".format(exc))
        scaled.append(piece)
    shape = scaled[0]
    for piece in scaled[1:]:
        shape = shape.fuse(piece)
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
    # enum values changed between CfdOF releases: the incompressible flow
    # algorithm is "Isothermal" in current versions ("Incompressible" before)
    def _set_enum(obj, prop, value, fallback=None):
        """Assign an App::PropertyEnumeration from its list of allowed values.

        ``getattr(obj, prop)`` returns the *current* value, not the list of
        choices, so the enumeration has to be read via getEnumerationsOfProperty.
        """
        try:
            choices = list(obj.getEnumerationsOfProperty(prop))
        except Exception:
            choices = []
        if not choices:
            # last resort: just try the assignment
            try:
                setattr(obj, prop, value)
                log("set {}.{}={!r} (no enumeration list available)".format(
                    obj.Name, prop, value))
                return True
            except Exception as exc:
                log("could not set {}.{}: {}".format(obj.Name, prop, exc))
                return False
        if value in choices:
            setattr(obj, prop, value)
            log("set {}.{}={!r}".format(obj.Name, prop, value))
            return True
        if fallback and fallback in choices:
            setattr(obj, prop, fallback)
            log("set {}.{}={!r} (fallback)".format(obj.Name, prop, fallback))
            return True
        log("WARNING: {} not in {} (choices: {})".format(value, prop, choices))
        return False

    _set_enum(physics, "Time", "Steady")
    _set_enum(physics, "Phase", "Single")
    _set_enum(physics, "Flow", "Isothermal", fallback="Incompressible")
    _set_enum(physics, "Turbulence", cfg.get("turbulence", "RANS"))
    if cfg.get("turbulence", "RANS") == "RANS":
        _set_enum(physics, "TurbulenceModel", cfg.get("turbulenceModel", "kOmegaSST"))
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
    # the case writer copies the initial velocity/pressure from these
    # boundaries, so they must point at the far-field open boundary
    set_prop(initial, "PotentialFlow", False)
    set_prop(initial, "UseInletUValues", False)
    set_prop(initial, "UseOutletPValue", True)

    solver = CfdSolverFoam.makeCfdSolverFoam()
    analysis.addObject(solver)
    set_prop(solver, "MaxIterations", cfg.get("maxIterations", 1000))
    set_prop(solver, "Parallel", False)

    # --- mesh -----------------------------------------------------------
    mesh = CfdMesh.makeCfdMesh("BodyMesh")
    analysis.addObject(mesh)
    mesh.Part = mesh_compound
    _set_enum(mesh, "MeshUtility", cfg.get("meshUtility", "snappyHexMesh"))
    _set_enum(mesh, "ElementDimension", "3D")
    log("mesh utility: {} | element dimension: {}".format(
        getattr(mesh, "MeshUtility", "?"), getattr(mesh, "ElementDimension", "?")))
    log("clmax (m): {}".format(cfg.get("clmax", 0.05)))
    set_prop(mesh, "CharacteristicLengthMax", mm(cfg.get("clmax", 0.05) * max(bbox_of(body_shape))))
    set_prop(mesh, "CellsBetweenLevels", cfg.get("cellsBetweenLevels", 3))
    # locationInMesh must be in the fluid, NOT inside the body: a point inside
    # the body makes snappyHexMesh keep only the solid region and the mesh
    # collapses to a single cell.  The exact value is patched once the case
    # files exist (see patch_location_in_mesh).
    # The keep-point has to be in the fluid and inside the far-field box; a
    # point inside the body makes snappyHexMesh keep only the solid region and
    # collapse the mesh to a single cell.  The exact value is patched after the
    # case is written (see patch_location_in_mesh), because the domain box
    # CfdOF writes to blockMeshDict is the authority on the real bounds.
    box_bb = box_shape.BoundBox
    log("domain box (mm): x {:.1f}..{:.1f}  y {:.1f}..{:.1f}  z {:.1f}..{:.1f}".format(
        box_bb.XMin, box_bb.XMax, box_bb.YMin, box_bb.YMax, box_bb.ZMin, box_bb.ZMax))
    set_prop(mesh, "PointInMesh", {"x": "{} mm".format(box_bb.XMin),
                                   "y": "{} mm".format(box_bb.YMin),
                                   "z": "{} mm".format(box_bb.ZMin)})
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
    # "farField" is only valid for the HiSA compressible solver - CfdOF writes
    # characteristicFarfieldPressure, which simpleFoam does not know.  The
    # total-pressure opening works for both.
    far.BoundarySubType = "totalPressureOpening"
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

    # the initialise object needs the open boundary to seed p and U
    set_prop(initial, "BoundaryU", far)
    set_prop(initial, "BoundaryP", far)
    set_prop(initial, "Ux", mm_s(-speed_ms))
    doc.recompute()

    # --- force coefficients --------------------------------------------
    # bbox_of returns millimetres (CfdOF's internal unit).  The frontal area
    # the coefficient is normalised by has to be in square metres, so mm^2 ->
    # m^2 is a factor of 1e-6; dividing by 1e6 here used to give an area a
    # million times too small and coefficients a million times too large.
    frontal_area = cfg.get("frontalArea")
    if not frontal_area:
        _, wy, hz = bbox_of(body_shape)
        frontal_area = (wy * hz) * 1.0e-6
    length_ref = cfg.get("lengthRef")
    if not length_ref:
        length_ref = bbox_of(body_shape)[0] * 1.0e-3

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
    log("reference: area={:.6g} m^2, length={:.6g} m, rho={:.6g} kg/m^3, U={:.6g} m/s".format(
        frontal_area, length_ref, rho, speed_ms))
    set_prop(report, "ReferenceDensity", "{} kg/mm^3".format(rho * 1.0e-9))
    set_prop(report, "MagnitudeUInf", mm_s(speed_ms))
    doc.recompute()

    return analysis, mesh, speed_ms, frontal_area, length_ref


# --------------------------------------------------------------------------
# 3. write + run
# --------------------------------------------------------------------------
def patch_field_files(out_dir, speed_ms=10.0, length_m=4.0, turbulence_intensity=0.02):
    """Give the leftover blockMesh box patches a boundary condition.

    snappyHexMesh keeps the blockMesh box patches (xMin, xMax, ...).  CfdOF's
    createPatchDict moves the snappy surface patches into bodyWall / farField /
    defaultFaces but leaves the box patches in place, so foamRun aborts with
    "Cannot find patchField entry for xMin".  Add a far-field style entry for
    each box patch to 0/U and 0/p.
    """
    box_patches = ["xMin", "xMax", "yMin", "yMax", "zMin", "zMax"]

    # The mesh the solver reads is the one Allrun copied from the mesh case, so
    # the mesh case's boundary file is the authority on which box patches
    # survive.  Fall back to the solver case's copy, then to the full list.
    present = set()
    for candidate in ("meshCase/constant/polyMesh/boundary",
                      "case/constant/polyMesh/boundary",
                      "case/0/polyMesh/boundary"):
        path = os.path.join(out_dir, candidate)
        if not os.path.exists(path):
            continue
        with open(path) as fh:
            text = fh.read()
        found = set(re.findall(r"^\s{4}(\w+)\s*\{", text, re.M))
        if found:
            present |= found
            log("boundary file: {} -> {}".format(candidate, sorted(found)))

    if not present:
        # snappyHexMesh always keeps the six blockMesh box patches
        present = set(box_patches)
        log("boundary file not found yet; assuming the blockMesh box patches")

    missing = [p for p in box_patches if p in present]
    if not missing:
        log("field patch skipped: no box patches present")
        return False

    changed = False

    # Free-stream turbulence seed values.  Zero omega makes kOmegaSST divide by
    # zero in its first corrector and crash with a floating point exception, so
    # the box patches need physically reasonable inlet values.
    import math

    intensity = max(turbulence_intensity, 1e-3)
    k0 = 1.5 * (intensity * speed_ms) ** 2
    length_scale = max(0.07 * length_m, 1e-3)
    c_mu = 0.09
    omega0 = k0 ** 0.5 / (c_mu ** 0.25 * length_scale)
    epsilon0 = k0 ** 1.5 / (c_mu ** 0.75 * length_scale)
    nut0 = c_mu * k0 / omega0 if omega0 else 1e-6

    # default condition per field; anything not listed gets a zeroGradient
    defaults = {
        "U": "type inletOutlet;\n        inletValue uniform ({:.6g} 0 0);\n        value $internalField;".format(speed_ms),
        "p": "type totalPressure;\n        p0 uniform 0;\n        value $internalField;",
        "p_rgh": "type totalPressure;\n        p0 uniform 0;\n        value $internalField;",
        # the box patches are not walls, so a wall function is invalid here
        "nut": "type calculated;\n        value uniform {:.6g};".format(nut0),
        "k": "type inletOutlet;\n        inletValue uniform {:.6g};\n        value $internalField;".format(k0),
        "omega": "type inletOutlet;\n        inletValue uniform {:.6g};\n        value $internalField;".format(omega0),
        "epsilon": "type inletOutlet;\n        inletValue uniform {:.6g};\n        value $internalField;".format(epsilon0),
        "nuTilda": "type inletOutlet;\n        inletValue uniform {:.6g};\n        value $internalField;".format(
            (3.0 / 2.0) ** 0.5 * speed_ms * intensity * length_scale),
        "alphat": "type zeroGradient;\n        value $internalField;",
        "alphal": "type zeroGradient;\n        value $internalField;",
        "T": "type zeroGradient;\n        value $internalField;",
        "alpha.water": "type zeroGradient;\n        value $internalField;",
    }
    log("turbulence seed: k={:.4g} omega={:.4g} epsilon={:.4g}".format(
        k0, omega0, epsilon0))

    zero_dir = os.path.join(out_dir, "case", "0")
    if not os.path.isdir(zero_dir):
        log("field patch skipped: no 0/ directory")
        return False

    for name in sorted(os.listdir(zero_dir)):
        path = os.path.join(zero_dir, name)
        if not os.path.isfile(path):
            continue
        with open(path) as fh:
            text = fh.read()
        # the boundaryField block lists every patch the case knows about
        block = re.search(r"boundaryField\s*\{(.*?)\n\}", text, re.S)
        if not block:
            continue
        known = set(re.findall(r"^\s{4}(\w+)\s*$", block.group(1), re.M))
        to_add = [p for p in missing if p not in known]
        if not to_add:
            continue

        body = defaults.get(name, "type zeroGradient;\n        value $internalField;")
        entries = ""
        for patch in to_add:
            entries += "    {}\n    {{\n        {}\n    }}\n\n".format(patch, body)

        idx = text.rfind("\n}")
        if idx < 0:
            continue
        with open(path, "w") as fh:
            fh.write(text[:idx] + "\n" + entries + text[idx:])
        log("0/{}: added {}".format(name, ", ".join(to_add)))
        changed = True

    return changed


def patch_location_in_mesh(out_dir):
    """Rewrite snappyHexMeshDict's locationInMesh from the real domain box.

    CfdOF derives the far-field box from the body, but the point it writes can
    end up outside the mesh (or inside the body), and snappyHexMesh then keeps
    only a single cell.  Read the bounds back out of blockMeshDict and put the
    point just inside a corner that is guaranteed to be fluid.
    """
    mesh_case = os.path.join(out_dir, "meshCase")
    block = os.path.join(mesh_case, "system", "blockMeshDict")
    snappy = os.path.join(mesh_case, "system", "snappyHexMeshDict")
    if not (os.path.exists(block) and os.path.exists(snappy)):
        log("locationInMesh patch skipped: missing blockMeshDict/snappyHexMeshDict")
        return

    bounds = {}
    with open(block) as fh:
        for line in fh:
            m = re.match(r"^\s*(xMin|xMax|yMin|yMax|zMin|zMax)\s+([-+0-9.eE]+)\s*;", line)
            if m:
                bounds[m.group(1)] = float(m.group(2))
    if len(bounds) != 6:
        log("locationInMesh patch skipped: could not read the domain bounds")
        return

    # a corner of the box, nudged 5% inwards - the body sits at the centre, so
    # this is always in the fluid
    x = bounds["xMin"] + 0.05 * (bounds["xMax"] - bounds["xMin"])
    y = bounds["yMin"] + 0.05 * (bounds["yMax"] - bounds["yMin"])
    z = bounds["zMin"] + 0.05 * (bounds["zMax"] - bounds["zMin"])

    with open(snappy) as fh:
        text = fh.read()
    new_text, n = re.subn(
        r"locationInMesh\s*\([^)]*\)\s*;",
        "locationInMesh ({:.3f} {:.3f} {:.3f});".format(x, y, z),
        text, count=1)
    if n == 0:
        log("locationInMesh patch skipped: entry not found")
        return
    with open(snappy, "w") as fh:
        fh.write(new_text)
    log("locationInMesh patched to ({:.1f}, {:.1f}, {:.1f}) mm".format(x, y, z))


def openfoam_env():
    """Return an environment with the OpenFOAM variables populated.

    Allrun/Allmesh call OpenFOAM utilities, and FreeCADCmd may not inherit the
    shell's OpenFOAM environment, so source the bashrc ourselves if needed.
    """
    env = dict(os.environ)

    def apply_bashrc(bashrc):
        sourced = subprocess.run(
            ["bash", "-c", ". '{}' >/dev/null 2>&1; env".format(bashrc)],
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        for line in sourced.stdout.decode("utf-8", "replace").splitlines():
            if "=" in line and not line.startswith("BASH_FUNC"):
                key, _, value = line.partition("=")
                env[key] = value
        # the sourced PATH should already contain the OpenFOAM binaries; make
        # sure it does, otherwise Allmesh dies with "command not found"
        if env.get("WM_PROJECT_DIR"):
            import glob as _glob

            for pattern in ("/usr/lib/openfoam/openfoam*/platforms/*/bin",
                            "/opt/openfoam*/platforms/*/bin"):
                for path_dir in sorted(_glob.glob(pattern)):
                    if path_dir not in env.get("PATH", "").split(":"):
                        env["PATH"] = path_dir + ":" + env.get("PATH", "")
        return env

    if "WM_PROJECT_DIR" in env:
        env = apply_bashrc(os.path.join(env["WM_PROJECT_DIR"], "etc", "bashrc"))
        log("OpenFOAM environment inherited: {}".format(env["WM_PROJECT_DIR"]))
        return env

    import glob

    for cand in ("/usr/lib/openfoam/openfoam*/etc/bashrc", "/opt/openfoam*/etc/bashrc"):
        for bashrc in sorted(glob.glob(cand)):
            env = apply_bashrc(bashrc)
            if "WM_PROJECT_DIR" in env:
                log("sourced OpenFOAM environment from {}".format(bashrc))
                return env
    log("warning: no OpenFOAM environment found")
    return env


def write_and_run(analysis, mesh, out_dir, speed_ms=10.0, length_m=4.0,
                  turbulence_intensity=0.02):
    env = openfoam_env()
    log("Writing mesh case ...")
    CfdMeshTools.CfdMeshTools(mesh).writeMesh()

    log("Writing solver case ...")
    CfdCaseWriterFoam.CfdCaseWriterFoam(analysis).writeCase()

    patch_location_in_mesh(out_dir)

    # report what actually landed on disk - Allrun needs ../meshCase
    for root, dirs, files in os.walk(out_dir):
        level = root.replace(out_dir, "").count(os.sep)
        if level > 3:
            dirs[:] = []
            continue
        log("  {:<60} {}".format(root.replace(out_dir, "."), ", ".join(sorted(files)[:6])))

    # boundary patch list, so an empty/missing body patch is obvious
    for candidate in ("case/constant/polyMesh/boundary",
                      "meshCase/constant/polyMesh/boundary"):
        path = os.path.join(out_dir, candidate)
        if os.path.exists(path):
            with open(path) as fh:
                body = fh.read()
            patches = re.findall(r"^\s{4}(\w+)\s*\n?\s*\{", body, re.M)
            log("patches in {}: {}".format(candidate, patches))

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

    # the mesh case has to be meshed (Allmesh) before the solver case's
    # Allrun can pick the mesh up from ../meshCase
    mesh_dir = os.path.join(os.path.dirname(allrun), "..", "meshCase")
    mesh_dir = os.path.normpath(mesh_dir)
    allmesh = os.path.join(mesh_dir, "Allmesh")
    if os.path.exists(allmesh) and not os.path.exists(
            os.path.join(mesh_dir, "constant", "polyMesh", "faces")):
        log("Meshing: {} ...".format(allmesh))
        os.chmod(allmesh, 0o755)
        mproc = subprocess.run([allmesh], cwd=mesh_dir, env=env,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        sys.stdout.write(mproc.stdout.decode("utf-8", "replace")[-6000:])
        if mproc.returncode != 0:
            raise RuntimeError("Allmesh failed with exit code {}".format(
                mproc.returncode))

    case_dir = os.path.dirname(allrun)

    log("Running {} ...".format(allrun))
    os.chmod(allrun, 0o755)
    proc = subprocess.run([allrun], cwd=case_dir, env=env,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    log("Allrun exit {}".format(proc.returncode))

    # CfdOF's createPatch can leave the blockMesh box patches (xMin, ...) in
    # the solver case with no entry in 0/U or 0/p.  Allrun writes the real
    # patch list, so patch the fields now and re-run the solver.
    field_patched = patch_field_files(
        out_dir,
        speed_ms=speed_ms,
        length_m=length_m,
        turbulence_intensity=turbulence_intensity,
    )
    if field_patched and proc.returncode != 0:
        log("re-running the solver after patching the field files")
        proc = subprocess.run([allrun], cwd=case_dir, env=env,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        log("Allrun exit {}".format(proc.returncode))

    sys.stdout.write(proc.stdout.decode("utf-8", "replace")[-8000:])
    if proc.returncode != 0:
        raise RuntimeError("Allrun failed with exit code {}".format(proc.returncode))


# --------------------------------------------------------------------------
# 4. parse the force coefficients
# --------------------------------------------------------------------------
COEFF_COLUMNS = ("Cd", "Cs", "Cl", "CmRoll", "CmPitch", "CmYaw")


def parse_force_coeffs(out_dir):
    """Return the last converged row of the OpenFOAM forceCoeffs output."""
    # OpenFOAM names the file differently between versions:
    #   <case>/postProcessing/<fn>/0/coefficient.dat   (older forceCoeffs)
    #   <case>/postProcessing/ForceCoeffs/0/forceCoeffs.dat   (OpenFOAM v10+)
    matches = []
    for root, _dirs, files in os.walk(out_dir):
        for name in files:
            if name.endswith(".dat") and (
                    name.startswith("coefficient") or name.startswith("forceCoeffs")):
                matches.append(os.path.join(root, name))
    if not matches:
        listing = []
        for root, _dirs, files in os.walk(out_dir):
            for name in files:
                rel = os.path.relpath(os.path.join(root, name), out_dir)
                if "postProcessing" in rel:
                    listing.append(rel)
        log("postProcessing files: {}".format(listing[:20]))
        raise RuntimeError(
            "no forceCoeffs output under {} - the solver may have stopped "
            "before writing postProcessing data".format(out_dir))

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
                # both formats use a leading '#' for the header row
                header = line.lstrip("#").split()
                continue
            try:
                last = [float(v) for v in line.split()]
            except ValueError:
                continue

    if header is None or last is None:
        raise RuntimeError("{} has no usable data".format(path))

    # the header can be prefixed with "(" and ")" around the column names
    cleaned = [h.strip("()") for h in header]
    values = {}
    for i, name in enumerate(cleaned):
        if name in COEFF_COLUMNS and i < len(last):
            values[name] = last[i]
    for name in COEFF_COLUMNS:
        values.setdefault(name, 0.0)

    if not any(values[name] for name in COEFF_COLUMNS):
        raise RuntimeError(
            "{} produced all-zero coefficients".format(path))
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

    write_and_run(analysis, mesh, out_dir, speed_ms=speed_ms,
                  length_m=length_ref, turbulence_intensity=0.02)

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


# FreeCADCmd executes a script with __name__ set to the script's module name
# (e.g. "cfdof_solve"), not "__main__", so the usual guard would never fire.
# Detect both that case and the plain interpreter case.
if __name__ in ("__main__", "cfdof_solve") or __name__.endswith("cfdof_solve"):
    main()
