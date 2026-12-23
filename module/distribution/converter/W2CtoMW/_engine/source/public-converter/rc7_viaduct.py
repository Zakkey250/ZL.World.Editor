"""Trim locally compiled sidewalk triangles where the United viaduct covers them."""

from contextlib import closing
import json
import struct

import numpy as np

from bundle import Reader, canonical
from rc7_bridge_scenery import draw_bounds, draw_rows, write_page
from rc7_layout import digest


SIDEWALK = 0xD74646AB
VIADUCT = 0x34506A70
PAGES = {1702: 28043, 1709: 28045, 2408: 28006}


def area(polygon):
    return abs(np.sum(polygon[:, 0] * np.roll(polygon[:, 1], -1) - polygon[:, 1] * np.roll(polygon[:, 0], -1))) / 2


def clip(points, a, b, sign):
    edge = b - a
    distances = sign * (edge[0] * (points[:, 1] - a[1]) - edge[1] * (points[:, 0] - a[0]))
    out = []
    for i in range(len(points)):
        j = (i + 1) % len(points)
        if distances[i] >= 0:
            out.append(points[i])
        if (distances[i] >= 0) != (distances[j] >= 0):
            offset = distances[i] / (distances[i] - distances[j])
            out.append(points[i] + offset * (points[j] - points[i]))
    return np.asarray(out).reshape(-1, 2)


def subtract(polygon, triangle):
    a, b, c = triangle
    sides = b - a, c - a
    signed_area = sides[0][0] * sides[1][1] - sides[0][1] * sides[1][0]
    if abs(signed_area) < 1e-7:
        return [polygon]
    sign = 1 if signed_area > 0 else -1
    outside = []
    remaining = polygon
    for a, b in zip(triangle, np.roll(triangle, -1, axis=0)):
        separated = clip(remaining, a, b, -sign)
        remaining = clip(remaining, a, b, sign)
        if len(remaining) < 3 or area(remaining) < 1e-7:
            return [polygon]
        if len(separated) >= 3 and area(separated) >= 1e-7:
            outside.append(separated)
    return outside


def interpolate(original, selected_axes, polygon):
    anchor = original["p"][0, selected_axes]
    points = original["p"][:, selected_axes]
    uv = np.linalg.solve((points[1:] - anchor).T, (polygon - anchor).T).T
    weights = np.column_stack((1 - uv.sum(1), uv))
    result = np.empty(len(polygon), dtype=original.dtype)
    for field in ("p", "normal", "uv", "sun"):
        result[field] = weights @ original[field]
    channels = (original["color"][:, None] >> np.arange(0, 32, 8, dtype="u4")) & 255
    blended = np.rint(np.clip(weights @ channels, 0, 255)).astype("u4")
    result["color"] = (blended << np.arange(0, 32, 8, dtype="u4")).sum(1)
    return result


def trim(original, counterparts, bounds):
    positions = original["p"].astype(float)
    lower, upper = positions.min(0), positions.max(0)
    first, second = positions[1:] - positions[0]
    normal = np.cross(first, second)
    magnitude = np.linalg.norm(normal)
    if magnitude < 1e-7:
        return [original], 0.
    normal /= magnitude
    selected_axes = [axis for axis in range(3) if axis != np.argmax(abs(normal))]
    bbox = ((bounds[0] <= upper + .006) & (bounds[1] >= lower - .006)).all(1)
    candidates = counterparts[bbox]
    candidates = candidates[(abs((candidates - positions[0]) @ normal) <= .006).all(1)]
    source = positions[:, selected_axes]
    polygons = [source]
    for candidate in candidates:
        polygons = [part for poly in polygons for part in subtract(poly, candidate[:, selected_axes])]
    before = area(source)
    covered = before - sum(map(area, polygons))
    if covered < .0001:
        return [original], 0.
    if covered > before + 1e-6 or len(polygons) > 96:
        raise ValueError("Unexpected viaduct overlap fragmentation")
    final = []
    for polygon in polygons:
        vertices = interpolate(original, selected_axes, polygon)
        for j in range(1, len(vertices) - 1):
            indices = [0, j, j + 1]
            if area(polygon[indices]) > 1e-6:
                final.append(vertices[indices])
    return final, covered / abs(normal[np.argmax(abs(normal))])


def bake_viaduct(source, united, baked, repacker):
    manifest = baked / "geometry.json"
    records = json.loads(manifest.read_bytes())
    by_section = {row["section"]: row for row in records}
    with closing(Reader(source)) as world, closing(Reader(united)) as component:
        bank = world.read(11, "effective-materials")
        for section, counterpart in PAGES.items():
            other = component.read(21, f"section/{counterpart}")
            deck = np.concatenate([row[4]["p"] for row in draw_rows(other) if row[0] == VIADUCT])
            bounding_deck = deck.min(1), deck.max(1)
            path = baked / f"section-{section}.w2p"
            before = path.read_bytes()
            geometry, bounds = [], []
            changed = 0
            for row, box in zip(draw_rows(before), draw_bounds(before), strict=True):
                material, owner, pass_id, lights, faces = row
                if material == SIDEWALK:
                    retained = []
                    for face in faces:
                        triangles, removed = trim(face, deck, bounding_deck)
                        retained.extend(triangles)
                        changed += bool(removed)
                    if not retained:
                        continue
                    faces = np.asarray(retained, dtype=faces.dtype)
                    positions = faces["p"]
                    box = (*positions.min((0, 1)), *positions.max((0, 1)))
                geometry.append((material, owner, pass_id, lights, faces))
                bounds.append(box)
            if not 0 < changed < 1800:
                raise ValueError(f"Unexpected overlap in the local United viaduct section {section}")
            pending = path.with_suffix(".new")
            output = write_page(geometry, bounds, bank, pending, repacker, section=section)
            pending.replace(path)
            indices, draws = struct.unpack_from("<2I", output, 28)
            by_section[section].update(triangles=indices // 3, draws=draws, sha256=digest(output))
    manifest.write_bytes(canonical(records))
