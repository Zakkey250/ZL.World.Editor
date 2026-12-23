"""Cut source scenery around the paved Tri-City Bay bridge landing."""

from dataclasses import dataclass
import struct
import numpy as np

BRIDGE_DECK_OWNER = 0xfffffffc
BRIDGE_APRON_OWNER = 0xfffffffd
ASPHALT_MATERIAL = 0x729b16f5
PARAPET_MATERIAL = 0x7642d3fb
APRON_MARKING_MATERIAL = 0x2cd223ba
# Surveyed ends of the asphalt expansion joint in packed x, -z coordinates.
JOINT_LEFT = np.array([2173.426, -2616.422])
JOINT_RIGHT = np.array([2195.867, -2619.102])
JOINT_WIDTH = np.linalg.norm(JOINT_RIGHT - JOINT_LEFT)
ACROSS = (JOINT_RIGHT - JOINT_LEFT) / JOINT_WIDTH
TOWARDS_CITY = np.array([ACROSS[1], -ACROSS[0]])


@dataclass(frozen=True)
class LandingStrip:
    near: float
    far: float
    near_left: float
    far_left: float
    near_right: float
    far_right: float

    @property
    def edges(self):
        length = self.far - self.near
        left_slope = (self.far_left - self.near_left) / length
        right_slope = (self.far_right - self.near_right) / length
        # Position coordinates are packed x, -z, height. The measuring station is -z.
        return (
            (np.array([0., -1., 0.]), -self.near),
            (np.array([0., 1., 0.]), self.far),
            (np.array([1., left_slope, 0.]), -self.near_left + left_slope * self.near),
            (np.array([-1., -right_slope, 0.]), self.near_right - right_slope * self.near),
        )


def paved_intervals(triangles, station):
    intersections = np.full((len(triangles), 3), np.nan)
    target = -station
    # Retain gaps between separate triangles/islands at the same station.
    for slot, (start, end) in enumerate(((0, 1), (1, 2), (2, 0))):
        a, b = triangles[:, start], triangles[:, end]
        crosses = (np.minimum(a[:, 1], b[:, 1]) <= target) & (np.maximum(a[:, 1], b[:, 1]) > target)
        a, b = a[crosses], b[crosses]
        weight = (target - a[:, 1]) / (b[:, 1] - a[:, 1])
        intersections[crosses, slot] = a[:, 0] + weight * (b[:, 0] - a[:, 0])
    spans = intersections[np.count_nonzero(np.isfinite(intersections), axis=1) == 2]
    spans = sorted(zip(np.nanmin(spans, axis=1), np.nanmax(spans, axis=1))) if len(spans) else []
    merged = []
    for left, right in spans:
        if merged and left - merged[-1][1] <= .03:
            merged[-1] = (merged[-1][0], max(merged[-1][1], right))
        else:
            merged.append((left, right))
    if not merged:
        raise ValueError(f"No authored pavement at landing station {station:.2f}")
    return merged


def sample_edges(triangles, station):
    intervals = paved_intervals(triangles, station)
    return intervals[0][0], intervals[-1][1]


def landing_center(station):
    # Final straight span of the authored connector's CARP route.
    return 2184.6465 + (station - 2617.7617) * (2194.76 - 2184.6465) / (2655.58 - 2617.7617)


def landing_strips(triangles):
    # These are the limits of the authored bridge-to-city asphalt. The terminal
    # station is just inside the last authored road faces at the native road edge.
    stations = np.r_[np.arange(2610., 2653., 1.), 2653.2]
    edges = []
    for station in stations:
        intervals = paved_intervals(triangles, station)
        center = landing_center(station)
        edges.append(min(intervals, key=lambda span: max(span[0] - center, 0., center - span[1])))
    edges = np.asarray(edges)
    if np.any(edges[:, 1] - edges[:, 0] > 34.) or np.any(edges[:, 1] <= edges[:, 0]):
        raise ValueError("The landing asphalt footprint differs from the approved connection")
    # Keep the visible shoulder free of retaining faces and overhanging foliage.
    shoulder = .45
    edges += [-shoulder, shoulder]
    return [LandingStrip(a, b, l0, l1, r0, r1)
            for a, b, (l0, r0), (l1, r1) in zip(stations[:-1], stations[1:], edges[:-1], edges[1:])]


def approach_obstacle_strips(paved):
    # Beyond the authored pavement, the road opens onto native asphalt. Continue
    # the clearance to the merge without cutting the native road or its banks.
    end = 2662.
    last = paved[-1]
    return [*paved, LandingStrip(last.far, end, min(last.far_left, landing_center(last.far) - 7.),
                                landing_center(end) - 7., max(last.far_right, landing_center(last.far) + 10.),
                                landing_center(end) + 10.)]


def mainline_merge_strips():
    # The grade-matched shoulder and the original race barriers both run across
    # the join. Open the paved lane leading from the landing to the mainline.
    # The outer edge stays within the native asphalt on the mainline side.
    cross_sections = (
        (2627., 2170.5, 2170.5),
        (2631., 2169., 2183.),
        (2638., 2169., 2188.),
        (2647., 2171., 2196.),
        (2655., 2174., 2201.),
        (2662., 2178., 2197.),
        (2668., 2178., 2190.),
        (2672., 2184., 2184.),
    )
    return [LandingStrip(a, b, left_a, left_b, right_a, right_b)
            for (a, left_a, right_a), (b, left_b, right_b) in zip(cross_sections, cross_sections[1:])]


def merge_edge_line_strip():
    # The solid native shoulder stripe otherwise crosses the newly open mouth.
    # Both end stations precede the lane split and keep the other lines intact.
    return LandingStrip(2629.6, 2644.7, 2165.8, 2180.0, 2170.0, 2184.8)


def asphalt_contacts(path):
    raw = path.read_bytes()
    magic, version, faces, nodes, materials = struct.unpack_from("<4s4I", raw)
    start = 20 + 32 * nodes + 80 * materials
    if (magic, version) != (b"WMC1", 1) or start + faces * 44 != len(raw):
        raise ValueError("Invalid city contact bank")
    names = [raw[20 + 80*i:20 + 80*(i+1)].split(b"\0", 1)[0] for i in range(materials)]
    records = np.frombuffer(raw, dtype=[("points", "<f4", (3, 3)), ("surface", "<u4"), ("wall", "<u4")],
                            count=faces, offset=start)
    contact = records["points"][(records["wall"] == 0) & (records["surface"] == names.index(b"asphalt"))]
    contact = contact[..., [2, 0, 1]] * [1., -1., 1.]
    x, y, _ = contact.transpose(2, 0, 1)
    local = (x.min(1) < 2215) & (x.max(1) > 2167) & (y.min(1) < -2580) & (y.max(1) > -2620)
    return contact[local]


def surface_heights(triangles, x, station):
    a = triangles[:, 0, :2]
    u = triangles[:, 1, :2] - a
    v = triangles[:, 2, :2] - a
    determinant = u[:, 0] * v[:, 1] - u[:, 1] * v[:, 0]
    offset = np.array([x, -station]) - a
    valid = abs(determinant) > 1e-7
    inverse = np.divide(1., determinant, out=np.zeros_like(determinant), where=valid)
    s = (offset[:, 0] * v[:, 1] - offset[:, 1] * v[:, 0]) * inverse
    t = (u[:, 0] * offset[:, 1] - u[:, 1] * offset[:, 0]) * inverse
    valid &= (s >= -1e-6) & (t >= -1e-6) & (s + t <= 1.000001)
    z = triangles[:, :, 2]
    return (z[:, 0] + s * (z[:, 1] - z[:, 0]) + t * (z[:, 2] - z[:, 0]))[valid]


def align_bridge_floor(rows, asphalt, contact_path):
    contact = asphalt_contacts(contact_path)
    deltas = []
    for station in (2612., 2614., 2616.):
        left, right = sample_edges(asphalt, station)
        for fraction in (.25, .5, .75):
            x = left + (right - left) * fraction
            render = surface_heights(asphalt, x, station)
            collision = surface_heights(contact, x, station)
            if not render.size or not collision.size:
                raise ValueError("Could not match the bridge deck to its asphalt contact surface")
            height = render.max()
            deltas.append(float(collision[np.argmin(abs(collision - height))] - height))
    rise = float(np.median(deltas))
    if np.ptp(deltas) > .035 or not .35 < rise < .5:
        raise ValueError(f"Unexpected bridge visual grade offset: {deltas}")

    for material, owner, order, lights, faces in rows:
        if owner != BRIDGE_DECK_OWNER:
            continue
        x, neg_station, height = faces["p"].transpose(2, 0, 1)
        local = (x >= 2167.) & (x <= 2215.) & (neg_station < -2580.) & (height >= 20.) & (height <= 36.)
        if not local.any():
            continue
        affected = local.any(axis=1)
        fade = np.clip((-neg_station - 2580.) / 28., 0, 1)
        faces["p"][:, :, 2] += local * rise * fade * fade * (3 - 2 * fade)
        # The ramp is short and smooth. Normals on affected asphalt faces come
        # from the new plane, while unrelated materials retain their smoothing.
        if material == ASPHALT_MATERIAL:
            p = faces["p"][affected]
            norm = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
            norm /= np.maximum(np.linalg.norm(norm, axis=1, keepdims=True), 1e-9)
            faces["normal"][affected] = norm[:, None, :]
    return rise


def shade_joint_asphalt(rows, *, deck):
    # Both surfaces use the same asphalt texture. Bring their baked vertex
    # colours together at the expansion joint, preserving the texture and UVs.
    at_joint = np.array([151., 153., 155.])
    for material, owner, _, _, faces in rows:
        if material != ASPHALT_MATERIAL or (deck and owner != BRIDGE_DECK_OWNER):
            continue
        positions = faces['p']
        local = positions[..., :2] - JOINT_LEFT
        across = local @ ACROSS
        distance = local @ TOWARDS_CITY
        reach = 19.0 if deck else 12.0
        fade = np.clip(1.0 - abs(distance) / reach, 0, 1)
        area = ((across >= -4.0) & (across <= JOINT_WIDTH + 4.0) & (abs(positions[..., 2] - 26.0) < .75))
        fade *= area
        fade = fade * fade * (3 - 2 * fade)
        packed = faces['color'].copy()
        for shift, goal in zip((0, 8, 16), at_joint, strict=True):
            colour = (packed >> shift) & 255
            adjusted = np.rint(colour + (goal - colour) * fade).astype('u4')
            faces['color'] &= np.uint32(0xffffffff ^ (255 << shift))
            faces['color'] |= adjusted << shift


def seat_apron_markings(apron_rows):
    pavement = np.concatenate([row[4]['p'] for row in apron_rows if row[0] == ASPHALT_MATERIAL])
    within_junction = ((pavement[..., 0].min(1) < 2202.) & (pavement[..., 0].max(1) > 2162.)
                       & (pavement[..., 1].min(1) < -2616.) & (pavement[..., 1].max(1) > -2642.))
    pavement = pavement[within_junction]
    adjusted = set()
    for index, (material, owner, order, lighting, faces) in enumerate(apron_rows):
        if material != APRON_MARKING_MATERIAL:
            continue
        local = faces['p'][..., :2] - JOINT_LEFT
        long = (np.linalg.norm(local - np.roll(local, 1, axis=1), axis=2).max(1) > 1.0)
        distance = local @ TOWARDS_CITY
        across = local @ ACROSS
        refine = (long & (distance.min(1) >= -.02) & (distance.max(1) < 24.)
                  & (across.max(1) < JOINT_WIDTH + 4.) & (across.min(1) >= -7.)
                  & (abs(faces['p'][..., 2] - 26.).max(1) < .5))
        if refine.any():
            pieces = list(vertex_columns(faces[refine]))
            small = []
            while pieces:
                a, b, c = pieces.pop()
                spans = np.linalg.norm(np.array([a[:2] - b[:2], b[:2] - c[:2], c[:2] - a[:2]]), axis=1)
                if spans.max() <= 1.0:
                    small.append((a, b, c))
                    continue
                ab, bc, ca = (a + b) / 2., (b + c) / 2., (c + a) / 2.
                pieces.extend(((a, ab, ca), (ab, b, bc), (ca, bc, c), (ab, bc, ca)))
            faces = np.concatenate((faces[~refine], packed_triangles(small, faces.dtype)))
            apron_rows[index] = material, owner, order, lighting, faces
        points = faces['p']
        local = points[..., :2] - JOINT_LEFT
        across, distance = local @ ACROSS, local @ TOWARDS_CITY
        use = ((across >= -7.) & (across <= JOINT_WIDTH + 4.) & (distance >= -.02) & (distance < 24.)
               & (abs(points[..., 2] - 26.) < .5))
        for face, corner in zip(*np.nonzero(use), strict=True):
            x, neg_z, y = points[face, corner]
            surface = surface_heights(pavement, x, -neg_z)
            if not surface.size or abs(surface.max() - y) > .12:
                continue
            points[face, corner, 2] = surface.max() + .018
            adjusted.add((float(x), float(neg_z)))
    return len(adjusted)


def parapet_transitions(apron_rows, vertex_type):
    # Close the offset from the 1.8 m bridge parapets into the narrow existing
    # retaining walls. Read the ramp wall crown on each side so the tapers land
    # on the actual concrete, outside the driving corridor.
    wall = np.concatenate([row[4]['p'] for row in apron_rows if row[0] == PARAPET_MATERIAL])
    local = wall[..., :2] - JOINT_LEFT
    profile = np.stack((local @ ACROSS, local @ TOWARDS_CITY, wall[..., 2]), axis=2)
    length = 4.2
    faces = []
    for side in (0, 1):
        samples = np.linspace(.65, 2.35, 171)
        if side:
            samples = JOINT_WIDTH - samples[::-1]
        crown = []
        for u in samples:
            heights = surface_heights(profile, u, -length)
            if heights.size and 26.13 < heights.max() < 26.55:
                crown.append((u, float(heights.max())))
        if len(crown) < 25:
            raise ValueError('Could not locate the two existing bridge approach walls')
        wall_edges = crown[1], crown[-2]
        bridge_edges = (JOINT_WIDTH, JOINT_WIDTH + 1.8) if side else (-1.8, 0.)
        stations = np.linspace(0., length, 9)
        weight = stations / length
        rails = []
        for edge, (end_u, end_y) in zip(bridge_edges, wall_edges, strict=True):
            u = edge + (end_u - edge) * weight
            xy = JOINT_LEFT + u[:, None] * ACROSS + stations[:, None] * TOWARDS_CITY
            top = end_y + (27.6012 - end_y) * (1. - weight) ** 1.35
            bottom = end_y + (25.97 - end_y) * (1. - weight)
            rails.extend((np.c_[xy, top], np.c_[xy, bottom]))
        top_left, base_left, top_right, base_right = rails
        for a, b in ((top_right, top_left), (top_left, base_left), (base_right, top_right)):
            for j in range(len(stations) - 1):
                faces.extend(((a[j], b[j], a[j + 1]), (b[j], b[j + 1], a[j + 1])))

    p = np.asarray(faces)
    normals = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    valid = np.linalg.norm(normals, axis=1) > 1e-7
    p, normals = p[valid], normals[valid]
    normals /= np.linalg.norm(normals, axis=1)[:, None]
    result = np.zeros(p.shape[:2], dtype=vertex_type)
    result['p'] = p
    result['normal'] = normals[:, None, :]
    result['color'] = 0xffb0b2b1
    result['sun'] = 1
    local = p[..., :2] - JOINT_LEFT
    result['uv'][..., 0] = (local @ TOWARDS_CITY) / 3.15
    result['uv'][..., 1] = np.where((abs(normals[:, 2]) > .65)[:, None],
                                  (local @ ACROSS) / 3.15, p[..., 2] / 3.15)
    return result


def split_polygon(polygon, axis, offset):
    inside, outside = [], []
    for i, a in enumerate(polygon):
        b = polygon[(i + 1) % len(polygon)]
        fa = np.dot(a[:3], axis) + offset
        fb = np.dot(b[:3], axis) + offset
        (inside if fa >= 0 else outside).append(a)
        if (fa >= 0) != (fb >= 0):
            cross = a + (b - a) * (fa / (fa - fb))
            inside.append(cross)
            outside.append(cross)
    return inside, outside


def divide_triangle(triangle, strip):
    polygon = triangle
    pieces = []
    for axis, offset in strip.edges:
        polygon, outside = split_polygon(polygon, axis, offset)
        if len(outside) >= 3:
            pieces.extend((outside[0], outside[i], outside[i + 1]) for i in range(1, len(outside) - 1))
        if not polygon:
            return [triangle], []
    inside = [(polygon[0], polygon[i], polygon[i + 1]) for i in range(1, len(polygon) - 1)]
    return pieces, inside


def vertex_columns(faces):
    channels = np.stack([(faces["color"] >> shift) & 255 for shift in (0, 8, 16, 24)], axis=2)
    return np.concatenate((faces["p"], faces["normal"], faces["uv"], faces["sun"][..., None],
                           channels), axis=2).astype(np.float64)


def pack_interpolated(columns, dtype):
    result = np.zeros(columns.shape[:2], dtype=dtype)
    result["p"] = columns[..., :3]
    result["normal"] = columns[..., 3:6] / np.maximum(np.linalg.norm(columns[..., 3:6], axis=2, keepdims=True), 1e-10)
    result["uv"] = columns[..., 6:8]
    result["sun"] = columns[..., 8]
    for i in range(4):
        result["color"] |= np.rint(columns[..., 9 + i]).astype("u4") << (8 * i)
    return result


def packed_triangles(pieces, dtype):
    if not pieces:
        return np.empty((0, 3), dtype=dtype)
    columns = np.asarray(pieces)
    p = columns[..., :3]
    area = np.linalg.norm(np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]), axis=1)
    return pack_interpolated(columns[area > 1e-7], dtype)


def divide_strip(faces, strip, *, retain_inside=False):
    xy = faces['p'][..., :2]
    xmin, ymin = xy.min(axis=1).T
    xmax, ymax = xy.max(axis=1).T
    overlaps = ((xmax >= min(strip.near_left, strip.far_left)) & (xmin <= max(strip.near_right, strip.far_right))
                & (ymax >= -strip.far) & (ymin <= -strip.near))
    if not overlaps.any():
        return faces, np.empty((0, 3), dtype=faces.dtype), 0
    outside, inside = [], []
    clipped = 0
    for face in vertex_columns(faces[overlaps]):
        outer, inner = divide_triangle(face, strip)
        outside.extend(outer)
        clipped += bool(inner)
        if retain_inside:
            inside.extend(inner)
    return (np.concatenate((faces[~overlaps], packed_triangles(outside, faces.dtype))),
            packed_triangles(inside, faces.dtype), clipped)


def clear_landing(faces, strips):
    clipped_count = 0
    for strip in strips:
        faces, _, clipped = divide_strip(faces, strip)
        clipped_count += clipped
    return faces, clipped_count


def project_asphalt_uv(faces, reference):
    # Sample the UV mapping of the adjacent asphalt so that the portions of
    # the paved shoulder that carry the stripe retain a continuous surface.
    xy = reference['p'][..., :2].astype(np.float64)
    if not len(xy):
        raise ValueError('No asphalt UV reference beside the junction stripe')
    basis = xy[:, 1:] - xy[:, :1]
    valid = abs(np.linalg.det(basis)) > 1e-5
    origin, basis, uv = xy[valid, 0], basis[valid], reference['uv'][valid]
    samples = xy[valid].mean(axis=1)
    for triangle in faces:
        xy = triangle['p'][:, :2]
        index = np.argmin(np.sum((samples - xy.mean(axis=0)) ** 2, axis=1))
        transform = np.linalg.solve(basis[index], uv[index, 1:] - uv[index, :1])
        triangle['uv'] = uv[index, 0] + (xy - origin[index]) @ transform
