import bpy
import json
from mathutils import Vector
from mathutils.geometry import tessellate_polygon


def blender_point(point):
    return (point[0], -point[2], point[1])


def editor_point(point):
    return [round(point[0], 5), round(point[2], 5), round(-point[1], 5)]


def generate(parameters):
    result = {"roads": [], "terrain": []}
    for entry in parameters["roads"]:
        control = entry["control"]
        if len(control) == 2:
            a, b = control
            control = [a, [(2*x + y)/3 for x, y in zip(a, b)], [(x + 2*y)/3 for x, y in zip(a, b)], b]
        a, h1, h2, b = [blender_point(point) for point in control]
        curve = bpy.data.curves.new("ZL Assistant Road", "CURVE")
        try:
            curve.dimensions = "3D"
            spline = curve.splines.new("BEZIER")
            spline.bezier_points.add(1)
            first, last = spline.bezier_points
            first.handle_right_type = last.handle_left_type = "FREE"
            first.co, last.co = a, b
            first.handle_right, last.handle_left = h1, h2
            if spline.calc_length(resolution=32) < 0.7:
                raise ValueError("Road spline is too short")
            result["roads"].append({
                "type": entry["type"], "control": [editor_point(point) for point in
                    (first.co, first.handle_right, last.handle_left, last.co)]})
        finally:
            bpy.data.curves.remove(curve)
    for boundary in parameters["terrain"]:
        points = [blender_point(point) for point in boundary]
        flat = [Vector((x, y, 0)) for x, y, z in points]
        ids = {tuple(v): i for i, v in enumerate(flat)}
        tessellation = []
        for triangle in tessellate_polygon([flat]):
            # Blender versions return either polygon indices or the input vectors.
            a, b, c = [v if isinstance(v, int) else ids[tuple(v)] for v in triangle]
            u, v, w = flat[a], flat[b], flat[c]
            area = (v-u).cross(w-u).z
            if abs(area) > 1e-8:
                tessellation.append((a, b, c) if area > 0 else (a, c, b))
        if not tessellation:
            raise ValueError("Terrain boundary has no area")
        mesh = bpy.data.meshes.new("ZL Assistant Terrain")
        try:
            mesh.from_pydata(points, [], tessellation)
            if mesh.validate():
                raise ValueError("Blender found invalid terrain geometry")
            mesh.update()
            result["terrain"].append({"boundary": boundary, "faces": [list(face.vertices) for face in mesh.polygons]})
        finally:
            bpy.data.meshes.remove(mesh)
    return result
