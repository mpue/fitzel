"""OpenUSD's view of USD files, to hold Fitzel's reader and writer against.

Runs inside Blender, whose Python carries Pixar's pxr module:

    blender -b --factory-startup --python sandbox/tools/usdoracle.py -- MODE ARGS

  summary FILE...    what OpenUSD composes: drawn meshes, triangles and the
                     bounds in Fitzel's space (Y up, metres), one line per file
                     in the format `usdcheck --summary` prints
  make DIR           test files written by OpenUSD itself: the same layers as
                     .usda and .usdc (compressed arrays, time samples,
                     dictionaries, list ops, variants, references), plus a
                     .usdz built by UsdUtils
  check FILE...      open a file Fitzel wrote: does it compose, what do
                     OpenUSD's validators say, what does Blender import
  convert IN OUT     one layer exported by OpenUSD into the format OUT names
  pose FILE CODE...  every skinned mesh as UsdSkel poses it at those time codes
                     (blend shapes, then joints; --no-shapes: joints alone),
                     per material subset the mean and bounds of its corners,
                     in the format `usdcheck --pose` prints

Output goes to stdout as lines starting "ORACLE " so it can be picked out of
Blender's own chatter.
"""

import json
import math
import os
import sys

from pxr import Gf, Sdf, Usd, UsdGeom, UsdShade, UsdSkel, UsdUtils, Vt


def say(*parts):
    print("ORACLE " + " ".join(str(p) for p in parts), flush=True)


def to_fitzel(stage):
    mpu = UsdGeom.GetStageMetersPerUnit(stage)
    m = Gf.Matrix4d().SetScale(Gf.Vec3d(mpu, mpu, mpu))
    if UsdGeom.GetStageUpAxis(stage) == UsdGeom.Tokens.z:
        # (x, y, z) -> (x, z, -y), as a row-vector matrix
        r = Gf.Matrix4d().SetRotate(Gf.Rotation(Gf.Vec3d(1, 0, 0), -90))
        m = m * r
    return m


def summary(path):
    stage = Usd.Stage.Open(path)
    if not stage:
        say("summary", path, "cannot open")
        return
    t = stage.GetStartTimeCode() if stage.HasAuthoredTimeCodeRange() else Usd.TimeCode.Default()
    xf_cache = UsdGeom.XformCache(t)
    conv = to_fitzel(stage)
    purposes = [UsdGeom.Tokens.default_, UsdGeom.Tokens.render]
    has_render = any(UsdGeom.Imageable(p).GetPurposeAttr().Get() == UsdGeom.Tokens.render
                     for p in stage.Traverse() if p.IsA(UsdGeom.Imageable))
    if not has_render:
        purposes.append(UsdGeom.Tokens.proxy)
    tris = 0
    meshes = 0
    lo = [1e30] * 3
    hi = [-1e30] * 3
    mats = set()
    it = iter(Usd.PrimRange(stage.GetPseudoRoot()))
    for prim in it:
        if prim.IsA(UsdGeom.PointInstancer):
            it.PruneChildren()      # instancers are not followed here
            continue
        if not prim.IsA(UsdGeom.Imageable):
            continue
        img = UsdGeom.Imageable(prim)
        if img.ComputeVisibility(t) == UsdGeom.Tokens.invisible:
            it.PruneChildren()
            continue
        if img.ComputePurpose() not in purposes:
            it.PruneChildren()
            continue
        if not prim.IsA(UsdGeom.Mesh):
            continue
        mesh = UsdGeom.Mesh(prim)
        counts = mesh.GetFaceVertexCountsAttr().Get(t) or []
        holes = set(mesh.GetHoleIndicesAttr().Get(t) or [])
        pts = mesh.GetPointsAttr().Get(t) or []
        if not counts or not pts:
            continue
        meshes += 1
        tris += sum(n - 2 for i, n in enumerate(counts) if n >= 3 and i not in holes)
        world = xf_cache.GetLocalToWorldTransform(prim) * conv
        for p in pts:
            w = world.Transform(Gf.Vec3d(p))
            for k in range(3):
                lo[k] = min(lo[k], w[k])
                hi[k] = max(hi[k], w[k])
        bound, _ = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()
        if bound:
            mats.add(str(bound.GetPath()))
        for sub in UsdGeom.Subset.GetAllGeomSubsets(UsdGeom.Imageable(prim)):
            b, _ = UsdShade.MaterialBindingAPI(sub.GetPrim()).ComputeBoundMaterial()
            if b:
                mats.add(str(b.GetPath()))
    say("summary", os.path.basename(path), "meshes", meshes, "triangles", tris, "materials", len(mats),
        "lo", " ".join("%.4g" % v for v in lo), "hi", " ".join("%.4g" % v for v in hi))


# --- Test files written by OpenUSD ---------------------------------------------------

def make(out):
    os.makedirs(out, exist_ok=True)
    # 1. A layer with every kind of field, written both ways by Sdf.
    layer = Sdf.Layer.CreateAnonymous(".usda")
    layer.ImportFromString('''#usda 1.0
(
    defaultPrim = "World"
    metersPerUnit = 0.01
    upAxis = "Z"
    customLayerData = {
        string creator = "usdoracle"
        dictionary nested = {
            double pi = 3.14159
            int[] list = [1, 2, 3]
        }
    }
)
def Xform "World" (
    kind = "assembly"
    prepend apiSchemas = ["GeomModelAPI"]
    variants = {
        string look = "red"
    }
    prepend variantSets = "look"
)
{
    double3 xformOp:translate = (1, 2.5, -3)
    float3 xformOp:rotateXYZ = (0, 90, 0)
    float3 xformOp:scale.timeSamples = {
        0: (1, 1, 1),
        12.5: (2, 2, 2),
    }
    uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ", "xformOp:scale"]
    quatf xformOp:orient = (0.7071068, 0, 0.7071068, 0)
    quath qh = (1, 0, 0, 0)
    matrix4d xformOp:transform = ( (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (10, 20, 30, 1) )
    matrix4d diag = ( (2, 0, 0, 0), (0, 3, 0, 0), (0, 0, 4, 0), (0, 0, 0, 1) )
    custom string note = "esc\\"aped"
    asset tex = @./textures/a.png@
    asset[] many = [@a.png@, @b.png@]
    half h = 0.5
    half3 h3 = (0.5, -1, 2)
    bool flag = true
    int64 big = 4294967296
    double d = 0.1
    float[] floatsInt = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20]
    float[] floatsLut = [0.5, 0.25, 0.5, 0.25, 0.5, 0.25, 0.5, 0.25, 0.5, 0.25, 0.5, 0.25, 0.5, 0.25, 0.5, 0.25, 0.5, 0.25]
    double[] doublesLut = [0.125, 7.5, 0.125, 7.5, 0.125, 7.5, 0.125, 7.5, 0.125, 7.5, 0.125, 7.5, 0.125, 7.5, 0.125, 7.5, 0.125]
    half[] halves = [0.5, 1, 1.5, 2, 2.5, 3, 3.5, 4, 4.5, 5, 5.5, 6, 6.5, 7, 7.5, 8, 8.5]
    int64[] bigs = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 4294967296]
    uint[] uints = [4000000000, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16]
    string[] names = ["a", "b"]
    token[] toks = ["x", "y"]
    float none = None
    rel material:binding = </World/Looks/Red> (
        bindMaterialAs = "strongerThanDescendants"
    )
    prepend rel proxyPrim = [</World/A>, </World/B>]

    def Mesh "Tri" (
        prepend references = @other.usda@</Asset> (offset = 2; scale = 0.5)
        payload = @heavy.usdc@
        inherits = </_class_Thing>
    )
    {
        point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        texCoord2f[] primvars:st = [(0, 0), (1, 0), (0, 1)] (
            interpolation = "faceVarying"
        )
        color3f inputs:c.connect = </World/Looks/Red/Tex.outputs:rgb>
        point3f[] animated.timeSamples = {
            1: [(0, 0, 0), (1, 1, 1)],
            2: [(2, 2, 2), (3, 3, 3)],
        }
    }

    variantSet "look" = {
        "red" {
            over "Tri"
            {
                color3f[] primvars:displayColor = [(1, 0, 0)]
            }
        }
        "blue" {
            def Scope "Extra" {}
        }
    }
}

class "_class_Thing"
{
    token purpose = "render"
}
''')
    layer.Export(os.path.join(out, "everything.usda"))
    layer.Export(os.path.join(out, "everything.usdc"))
    say("make", "everything.usda", "everything.usdc")

    # 2. A model: Z up, centimetres, a textured material, a mesh in two
    #    subsets, a reference and a variant -- written by the Usd API.
    tex = os.path.join(out, "checker.png")
    write_png(tex, 8, 8)
    asset = Usd.Stage.CreateNew(os.path.join(out, "asset.usda"))
    UsdGeom.SetStageUpAxis(asset, UsdGeom.Tokens.z)
    UsdGeom.SetStageMetersPerUnit(asset, 0.01)
    root = UsdGeom.Xform.Define(asset, "/Asset")
    asset.SetDefaultPrim(root.GetPrim())
    mesh = UsdGeom.Mesh.Define(asset, "/Asset/Body")
    # a 200 cm cube standing on z = 0, quads, faceVarying st
    p = [(-100, -100, 0), (100, -100, 0), (100, 100, 0), (-100, 100, 0),
         (-100, -100, 200), (100, -100, 200), (100, 100, 200), (-100, 100, 200)]
    faces = [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]
    mesh.CreatePointsAttr(p)
    mesh.CreateFaceVertexCountsAttr([4] * 6)
    mesh.CreateFaceVertexIndicesAttr([i for f in faces for i in f])
    mesh.CreateSubdivisionSchemeAttr(UsdGeom.Tokens.none)
    st = UsdGeom.PrimvarsAPI(mesh).CreatePrimvar("st", Sdf.ValueTypeNames.TexCoord2fArray, UsdGeom.Tokens.faceVarying)
    st.Set([(0, 0), (1, 0), (1, 1), (0, 1)] * 6)
    looks = UsdGeom.Scope.Define(asset, "/Asset/Looks")
    red = material(asset, "/Asset/Looks/Red", (0.8, 0.1, 0.1), None)
    tiled = material(asset, "/Asset/Looks/Tiled", (1, 1, 1), "./checker.png")
    top = UsdGeom.Subset.CreateGeomSubset(mesh, "top", UsdGeom.Tokens.face, [1], "materialBind")
    UsdShade.MaterialBindingAPI.Apply(mesh.GetPrim()).Bind(red)
    UsdShade.MaterialBindingAPI.Apply(top.GetPrim()).Bind(tiled)
    vs = root.GetPrim().GetVariantSets().AddVariantSet("size")
    for name, s in (("small", 0.5), ("big", 2.0)):
        vs.AddVariant(name)
        vs.SetVariantSelection(name)
        with vs.GetVariantEditContext():
            UsdGeom.Xformable(root).AddScaleOp().Set(Gf.Vec3f(s, s, s))
    vs.SetVariantSelection("big")
    asset.GetRootLayer().Save()

    scene = Usd.Stage.CreateNew(os.path.join(out, "scene.usda"))
    UsdGeom.SetStageUpAxis(scene, UsdGeom.Tokens.z)
    UsdGeom.SetStageMetersPerUnit(scene, 0.01)
    world = UsdGeom.Xform.Define(scene, "/World")
    scene.SetDefaultPrim(world.GetPrim())
    for i, sel in enumerate(("small", "big")):
        inst = scene.DefinePrim("/World/Car%d" % i)
        inst.GetReferences().AddReference("./asset.usda")
        inst.GetVariantSets().GetVariantSet("size").SetVariantSelection(sel)
        UsdGeom.Xformable(inst).AddTranslateOp().Set(Gf.Vec3d(500 * i, 0, 0))
    inst = UsdGeom.PointInstancer.Define(scene, "/World/Scatter")
    proto = UsdGeom.Cube.Define(scene, "/World/Scatter/Protos/Box")
    proto.CreateSizeAttr(50)
    inst.CreatePrototypesRel().SetTargets([proto.GetPath()])
    inst.CreateProtoIndicesAttr([0, 0, 0])
    inst.CreatePositionsAttr([(0, 1000, 0), (100, 1000, 0), (200, 1000, 0)])
    scene.GetRootLayer().Save()
    flat = scene.Flatten()
    flat.Export(os.path.join(out, "scene_flat.usdc"))
    UsdUtils.CreateNewUsdzPackage(Sdf.AssetPath(os.path.join(out, "asset.usda")), os.path.join(out, "asset.usdz"))
    say("make", "asset.usda", "scene.usda", "scene_flat.usdc", "asset.usdz")


def material(stage, path, color, texture):
    mat = UsdShade.Material.Define(stage, path)
    pbr = UsdShade.Shader.Define(stage, path + "/PBR")
    pbr.CreateIdAttr("UsdPreviewSurface")
    pbr.CreateInput("roughness", Sdf.ValueTypeNames.Float).Set(0.4)
    if texture:
        reader = UsdShade.Shader.Define(stage, path + "/stReader")
        reader.CreateIdAttr("UsdPrimvarReader_float2")
        name = mat.CreateInput("frame:stPrimvarName", Sdf.ValueTypeNames.Token)
        name.Set("st")
        reader.CreateInput("varname", Sdf.ValueTypeNames.Token).ConnectToSource(name)
        tex = UsdShade.Shader.Define(stage, path + "/Tex")
        tex.CreateIdAttr("UsdUVTexture")
        tex.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(texture)
        tex.CreateInput("st", Sdf.ValueTypeNames.Float2).ConnectToSource(reader.ConnectableAPI(), "result")
        pbr.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).ConnectToSource(tex.ConnectableAPI(), "rgb")
    else:
        pbr.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).Set(color)
    mat.CreateSurfaceOutput().ConnectToSource(pbr.ConnectableAPI(), "surface")
    return mat


def write_png(path, w, h):
    import struct
    import zlib
    rows = b"".join(b"\x00" + bytes(((x + y) % 2) * 255 for x in range(w) for _ in range(3)) for y in range(h))
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


# --- Files Fitzel wrote ------------------------------------------------------------------

def check(path):
    layer = Sdf.Layer.FindOrOpen(path)
    say("check", os.path.basename(path), "layer", "ok" if layer else "FAILED")
    stage = Usd.Stage.Open(path)
    if not stage:
        say("check", os.path.basename(path), "stage FAILED")
        return
    kinds = {}
    for prim in stage.Traverse():
        kinds[prim.GetTypeName()] = kinds.get(prim.GetTypeName(), 0) + 1
    say("check", os.path.basename(path), "prims", json.dumps(kinds, sort_keys=True))
    say("check", os.path.basename(path), "defaultPrim", stage.GetDefaultPrim().GetPath() if stage.GetDefaultPrim() else "NONE",
        "upAxis", UsdGeom.GetStageUpAxis(stage), "metersPerUnit", UsdGeom.GetStageMetersPerUnit(stage))
    for prim in stage.Traverse():
        if prim.IsA(UsdGeom.Mesh):
            mesh = UsdGeom.Mesh(prim)
            ok, why = mesh.ValidateTopology(mesh.GetFaceVertexIndicesAttr().Get(), mesh.GetFaceVertexCountsAttr().Get(),
                                            len(mesh.GetPointsAttr().Get()))
            if not ok:
                say("check", prim.GetPath(), "topology", why)
        if prim.IsA(UsdShade.Material):
            surf = UsdShade.Material(prim).ComputeSurfaceSource()
            say("check", prim.GetPath(), "surface", surf[0].GetPath() if surf and surf[0] else "NONE")
        if prim.IsA(UsdShade.Shader):
            sh = UsdShade.Shader(prim)
            if sh.GetIdAttr().Get() == "UsdUVTexture":
                f = sh.GetInput("file").Get()
                say("check", prim.GetPath(), "texture", f.path if f else None, "resolved", bool(f and f.resolvedPath))
    # OpenUSD's validators (usdchecker's rules, the usdz package ones among them).
    try:
        from pxr import UsdValidation
        reg = UsdValidation.ValidationRegistry()
        names = [m.name for m in reg.GetAllValidatorMetadata()]
        ctx = UsdValidation.ValidationContext(reg.GetOrLoadValidatorsByName(names))
        errors = ctx.Validate(stage)
        for e in errors:
            say("check", "validation", e.GetName(), e.GetType(), e.GetMessage())
        say("check", os.path.basename(path), "validators", len(names), "errors", len(errors))
    except Exception as ex:   # older OpenUSD: no validation framework
        say("check", "validation unavailable:", ex)
    blender_import(path)


def blender_import(path):
    try:
        import bpy
    except ImportError:
        return
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.wm.usd_import(filepath=path)
    objs = [o for o in bpy.data.objects if o.type == "MESH"]
    tris = 0
    for o in objs:
        o.data.calc_loop_triangles()
        tris += len(o.data.loop_triangles)
    imgs = [i.name for i in bpy.data.images if i.size[0] > 0]
    say("blender", os.path.basename(path), "meshes", len(objs), "triangles", tris, "materials", len(bpy.data.materials),
        "images", len(imgs), " ".join(sorted(imgs)))


def pose(path, codes, shapes=True):
    """Every skinned mesh posed by UsdSkel at the given time codes (blend
    shapes first, then the joints), in Fitzel's space: per material subset (or
    per mesh without subsets) the mean and the bounds of its triangle corners,
    which is what `usdcheck --pose` prints for Fitzel's model."""
    stage = Usd.Stage.Open(path)
    if not stage:
        say("pose", path, "cannot open")
        return
    conv = to_fitzel(stage)
    say("clock", stage.GetTimeCodesPerSecond(), stage.GetStartTimeCode(), stage.GetEndTimeCode())
    cache = UsdSkel.Cache()
    groups = {}
    for prim in stage.Traverse():
        if not prim.IsA(UsdSkel.Root):
            continue
        root = UsdSkel.Root(prim)
        cache.Populate(root, Usd.PrimDefaultPredicate)
        for binding in cache.ComputeSkelBindings(root, Usd.PrimDefaultPredicate):
            skel = binding.GetSkeleton()
            query = cache.GetSkelQuery(skel)
            anim = query.GetAnimQuery()
            for target in binding.GetSkinningTargets():
                mesh = UsdGeom.Mesh(target.GetPrim())
                counts = mesh.GetFaceVertexCountsAttr().Get()
                fvi = mesh.GetFaceVertexIndicesAttr().Get()
                starts = []
                at = 0
                for c in counts:
                    starts.append(at)
                    at += c
                subsets = [s for s in UsdGeom.Subset.GetAllGeomSubsets(mesh)
                           if s.GetFamilyNameAttr().Get() == "materialBind"]
                faces_of = [(s.GetPrim().GetName(), list(s.GetIndicesAttr().Get())) for s in subsets]
                if not faces_of:
                    faces_of = [(mesh.GetPrim().GetName(), list(range(len(counts))))]
                bsq = None
                if shapes and target.HasBlendShapes() and anim:
                    bsq = UsdSkel.BlendShapeQuery(UsdSkel.BindingAPI(target.GetPrim()))
                    shape_points = bsq.ComputeBlendShapePointIndices()
                    sub_offsets = bsq.ComputeSubShapePointOffsets()
                for code in codes:
                    t = Usd.TimeCode(code)
                    points = Vt.Vec3fArray(mesh.GetPointsAttr().Get(t))
                    if bsq is not None:
                        w = target.GetBlendShapeMapper().Remap(anim.ComputeBlendShapeWeights(t)) \
                            if target.GetBlendShapeMapper() else anim.ComputeBlendShapeWeights(t)
                        sub_w, shape_ix, sub_ix = bsq.ComputeSubShapeWeights(w)
                        bsq.ComputeDeformedPoints(sub_w, shape_ix, sub_ix, shape_points, sub_offsets, points)
                    xf = query.ComputeSkinningTransforms(t)
                    target.ComputeSkinnedPoints(xf, points, t)
                    to_world = UsdGeom.Xformable(skel.GetPrim()).ComputeLocalToWorldTransform(t) * conv
                    for name, faces in faces_of:
                        acc = groups.setdefault((code, name), [[0.0, 0.0, 0.0], 0, [1e30] * 3, [-1e30] * 3])
                        for f in faces:
                            for k in range(counts[f]):
                                p = to_world.Transform(Gf.Vec3d(points[fvi[starts[f] + k]]))
                                for a in range(3):
                                    acc[0][a] += p[a]
                                    acc[2][a] = min(acc[2][a], p[a])
                                    acc[3][a] = max(acc[3][a], p[a])
                            acc[1] += counts[f]
    for (code, name), (s, n, lo, hi) in sorted(groups.items()):
        say("pose", code, name, *(f"{v / n:.5f}" for v in s), *(f"{v:.5f}" for v in lo), *(f"{v:.5f}" for v in hi))


def convert(src, dst):
    layer = Sdf.Layer.FindOrOpen(src)
    if not layer:
        say("convert", src, "cannot open")
        return
    if src.lower().endswith(".usdz"):
        layer = Sdf.Layer.FindOrOpen(src)
    layer.Export(dst)
    say("convert", dst)


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if not argv:
        print(__doc__)
        return
    mode, args = argv[0], argv[1:]
    if mode == "summary":
        for a in args:
            summary(a)
    elif mode == "make":
        make(args[0])
    elif mode == "check":
        for a in args:
            check(a)
    elif mode == "convert":
        convert(args[0], args[1])
    elif mode == "pose":
        shapes = "--no-shapes" not in args
        args = [a for a in args if a != "--no-shapes"]
        pose(args[0], [float(a) for a in args[1:]], shapes)


main()
