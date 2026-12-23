"""Compile the 300 m Tri-City Bay link, collision and a local drive fixture."""

import argparse
import json
from pathlib import Path
import struct
import subprocess

import numpy as np
from scipy.spatial import cKDTree

from bundle import Reader, Slice, Writer, canonical, compiler_source_digest
from calculate_port import read_graph
from terrain_compile import write_cpu
from tri_city_surface_map import NATIVE_NAMES, surface_indices
from tri_city_bay import NoLights, REPACKER, digest, place_points


PAGE_ID = 60001
FACE = np.dtype([("points", "<f4", (3, 3)), ("surface", "<u4"), ("wall", "<u4")])


def render_axes(raw):
    return raw[..., [2, 0, 1]] * [1, -1, 1]


def physics_axes(render):
    return render[..., [1, 2, 0]] * [-1, 1, 1]


class Ground:
    def __init__(self, triangles):
        self.normal = np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0])
        mask = abs(self.normal[:, 2]) >= .05 * np.linalg.norm(self.normal, axis=1)
        self.triangles = triangles[mask & (abs(self.normal[:, 2]) > 1e-7)]
        self.normal = self.normal[mask & (abs(self.normal[:, 2]) > 1e-7)]
        self.lo, self.hi = self.triangles.min(1), self.triangles.max(1)
        center = (self.lo[:, :2] + self.hi[:, :2]) * .5
        regular = np.linalg.norm(self.hi[:, :2] - center, axis=1) <= 64
        self.tree = cKDTree(center[regular])
        self.regular = np.flatnonzero(regular)
        self.large = np.flatnonzero(~regular)

    def heights(self, xy):
        ids = np.concatenate((self.regular[self.tree.query_ball_point(xy, 64.01)], self.large))
        ids = ids[((self.lo[ids, :2] - .002 <= xy) & (xy <= self.hi[ids, :2] + .002)).all(1)]
        v = self.triangles[ids]
        edge = np.roll(v, -1, axis=1) - v
        offset = xy - v[:, :, :2]
        orientation = edge[:, :, 0] * offset[:, :, 1] - edge[:, :, 1] * offset[:, :, 0]
        tolerance = .002 * np.linalg.norm(edge[:, :, :2], axis=2)
        ids = ids[((orientation >= -tolerance).all(1) | (orientation <= tolerance).all(1))]
        anchor = self.triangles[ids, 0]
        n = self.normal[ids]
        return anchor[:, 2] - ((xy - anchor[:, :2]) * n[:, :2]).sum(1) / n[:, 2]

    def fit(self, p, tolerance=4):
        heights = self.heights(p[:2])
        if not len(heights) or np.min(abs(heights - p[2])) > tolerance:
            raise ValueError(f"No tie-in floor at {p.tolist()}")
        return float(heights[np.argmin(abs(heights - p[2]))])


def offshore_curve(start, stop, heading, tangent, right, radius):
    # Descend over the water north of the highway. Complete the loop before
    # the merge so the ramp only reaches the highway's edge once.
    origin = start + 108. * heading
    approach = np.linspace(start,origin,400,endpoint=False)
    angle = np.linspace(0.,2.*np.pi,14000,endpoint=False)
    loop = origin + radius*(np.sin(angle)[:,None]*heading +(1.-np.cos(angle))[:,None]*right)
    lead = origin + 80.*heading
    merge = stop - 90.*tangent
    t = np.linspace(0.,1.,4000)[:,None]
    exit_ramp = (1.-t)**3*origin + 3.*(1.-t)**2*t*lead + 3.*(1.-t)*t*t*merge + t**3*stop
    return np.vstack((approach,loop,exit_ramp))


def alignment(bridge, approach, target, outgoing, base_ground, uc_ground, turns=3, radius=118.,
              offshore=False):
    start, stop = bridge.copy(), target.copy()
    start[2], stop[2] = base_ground.fit(start), uc_ground.fit(stop)
    heading = bridge[:2] - approach[:2]
    heading /= np.linalg.norm(heading)
    east = np.array([-heading[1], heading[0]])
    tangent = outgoing[:2] - target[:2]
    tangent /= np.linalg.norm(tangent)
    if offshore:
        xy = offshore_curve(start[:2],stop[:2],heading,tangent,east,radius)
    else:
        final_angle = np.arctan2(tangent @ east, tangent @ heading)
        if final_angle <= 0:
            final_angle += 2 * np.pi
        theta = np.linspace(0, turns * 2 * np.pi + final_angle, 20001)
        t = theta / theta[-1]
        blend = t * t * (3 - 2 * t)
        x = radius * (1 - np.cos(theta))
        y = radius * np.sin(theta)
        delta = stop[:2] - start[:2] - east * x[-1] - heading * y[-1]
        xy = start[:2] + x[:, None] * east + y[:, None] * heading + blend[:, None] * delta
    length = np.r_[0., np.cumsum(np.linalg.norm(np.diff(xy, axis=0), axis=1))]
    stations = np.linspace(0, length[-1], int(length[-1] / 3) + 2)
    p = np.column_stack([np.interp(stations, length, xy[:, i]) for i in range(2)])
    # Smooth the grade onto the two existing decks.
    ramp = 55.
    def area(s):
        q = np.clip(s / ramp, 0, 1)
        return ramp * (q**3 - .5*q**4) + np.maximum(0, s - ramp)
    integral = area(stations)
    q = np.clip((stations - (length[-1] - ramp)) / ramp, 0, 1)
    integral -= ramp * (q**3 - .5 * q**4)
    z = start[2] + (stop[2] - start[2]) * integral / integral[-1]
    result = np.column_stack((p, z))
    if np.linalg.norm(result[-1] - stop) > 1e-6:
        raise ValueError("TCB alignment endpoint")
    grade = np.max(np.abs(np.diff(z) / np.diff(stations)))
    if grade > .10:
        raise ValueError(f"TCB alignment grade is {grade:.4f}")
    return result, stations, float(grade)


def strip(a, b):
    vertices = np.stack([a[:-1], b[:-1], a[1:], b[1:]], axis=1)
    return vertices[:, [[0,1,2], [2,1,3]], :].reshape(-1, 3, 3)


def connector_mesh(points):
    direction = np.gradient(points[:, :2], axis=0)
    direction /= np.linalg.norm(direction, axis=1)[:, None]
    across = np.column_stack((-direction[:, 1], direction[:, 0], np.zeros(len(points))))
    fade = np.minimum(1., np.minimum(np.arange(len(points)), np.arange(len(points))[::-1]) / 6)
    left, right = points - 5.8 * across, points + 5.8 * across
    floor = strip(right, left)
    # Leave both transitions open. Rails begin beyond the original decking.
    keep = (fade[1:] > 0) & (fade[:-1] > 0)
    rail = [strip(side, side + [0., 0., 1.0])[keep.repeat(2)] for side in (left, right)]
    stripes = []
    for a, b, color in ((-.08,.08,0xffdbc16a),(-5.2,-5.06,0xffe9e7d9),(5.06,5.2,0xffe9e7d9)):
        stripes.append((strip(points + b*across + [0,0,.018], points + a*across + [0,0,.018]), color))
    # Color-backed deck, rails and lane markings share the base material table.
    underside = strip(left - [0,0,.45], right - [0,0,.45])
    rim = [strip(side, side - [0,0,.45]) for side in (left, right)]
    draw = [(floor,0xff535559), (underside,0xff37393c),
            *((r,0xff79818a) for r in rail), *((r,0xff686e71) for r in rim), *stripes]
    return floor, np.concatenate(rail), draw


def bridge_approach(points, base_ground):
    # The user-cleared terminal deck retains its native floor collision.
    # Continue the visible deck over that footprint before the new incline.
    inward = points[0,:2] - points[1,:2]
    inward /= np.linalg.norm(inward)
    left = np.array([-inward[1], inward[0]])
    distance = np.linspace(84., 0., 43)
    center = points[0,:2] + distance[:,None]*inward
    taper = np.clip((distance-20.) / 64., 0., 1.)
    width = 5.8 + 7.*taper*taper*(3.-2.*taper)
    sides = []
    for side in (-1,1):
        xy = center + side*width[:,None]*left
        z = np.array([base_ground.fit(np.r_[p,points[0,2]],6) for p in xy])
        # Match the new deck across its full width at the shared seam.
        z = z + np.maximum(0.,1.-distance/6.)*(points[0,2]-z)
        sides.append(np.c_[xy,z + .015*np.minimum(1.,distance/3.)])
    return strip(sides[0], sides[1])


def mesh_piece(faces, texture):
    count = len(faces) * 3
    vertices = np.empty((count, 10), "<u4")
    values = vertices.view("<f4")
    values[:, :3] = faces.reshape(-1, 3)
    n = np.cross(faces[:, 1] - faces[:, 0], faces[:, 2] - faces[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1)[:, None], 1e-8)
    values[:, 3:6] = np.repeat(n, 3, axis=0)
    vertices[:, 6] = 0xffffffff
    values[:, 7:9] = values[:, :2] / 2
    values[:, 9] = 1
    return texture, vertices, np.arange(count, dtype="<u4")


def color_dds(color):
    """A small opaque BC1 tile with an exact palette per bridge surface."""
    red, green, blue = ((color >> shift) & 255 for shift in (16, 8, 0))
    first = (red >> 3) << 11 | (green >> 2) << 5 | (blue >> 3)
    second = first - 1
    fields = (124, 0x81007, 4, 4, 8, 0, 1, *([0] * 11), 32, 4,
              0x31545844, 0, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0)
    return b"DDS " + struct.pack("<31I2HI", *fields, first, second, 0)


def collision_faces(uc, floor, rail, opened=()):
    triangles = uc["triangles"]
    codes, groups = uc["materialCodes"], uc["groups"]
    n = np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0])
    size = np.linalg.norm(n, axis=1)
    selected = (size > .000001) & (groups == 0)
    discarded = int((~selected).sum())
    for index in opened:
        if (not selected[index] or codes[index] != 0x04080046 or
                abs(n[index,2]) >= .43 * size[index]):
            raise ValueError("Tri-City Bay offshore wall identity")
        selected[index] = False
    wall = np.abs(n[selected, 2]) < .43 * size[selected]
    main = triangles[selected]
    if "surfaceHashes" not in uc:
        raise ValueError("Regenerate collision IR with tri_city_collision.py to recover UC simsurface hashes")
    materials = surface_indices(uc["surfaceHashes"][selected], wall)
    data = np.empty(len(main) + len(floor) + len(rail), FACE)
    data["points"] = physics_axes(np.concatenate((main, floor, rail)))
    data["surface"] = np.r_[materials, np.zeros(len(floor), "<u4"), np.ones(len(rail), "<u4")]
    data["wall"] = np.r_[wall, np.zeros(len(floor), bool), np.ones(len(rail), bool)]
    return data, dict(sourceTriangles=len(triangles), staticTriangles=len(main), groupedOrDegenerate=discarded,
                      openedHighwayWallTriangles=list(opened),
                      sourceActiveMaterialCodes=sorted(f"{int(x):08x}" for x in np.unique(codes[selected])),
                      nativeSurfaceMapping={name: int(n) for name,n in zip(NATIVE_NAMES, np.bincount(materials, minlength=len(NATIVE_NAMES)))})


def write_wmc(path, faces, names=("asphalt", "concrete")):
    if faces["surface"].max() >= len(names):
        raise ValueError("WMC surface index outside table")
    low, high = faces["points"].min(1), faces["points"].max(1)
    center = (low + high) * .5
    nodes, order = [], []
    def split(ids):
        index = len(nodes)
        nodes.append(None)
        bounds = (*low[ids].min(0), *high[ids].max(0))
        if len(ids) <= 12:
            nodes[index] = (*bounds, len(order), 0x80000000 | len(ids))
            order.extend(ids.tolist())
        else:
            axis = int(np.argmax(np.ptp(center[ids], axis=0)))
            pivot = len(ids)//2
            parts = np.argpartition(center[ids, axis], pivot)
            a, b = split(ids[parts[:pivot]]), split(ids[parts[pivot:]])
            nodes[index] = (*bounds, a, b)
        return index
    split(np.arange(len(faces), dtype="<u4"))
    with path.open("xb") as f:
        f.write(struct.pack("<5I", 0x31434d57,1,len(faces),len(nodes),len(names)))
        for name in names:
            key = name.encode("ascii")
            f.write(key.ljust(80,b"\0"))
        for node in nodes:
            f.write(struct.pack("<6f2I", *node))
        f.write(faces[np.array(order)].tobytes())
    return len(nodes)


def publish_route(reader, output, draw, stations, evidence, *, bound_base=None):
    bank = output/"route-materials.bank"
    oracle = output/"route.cpu"
    packed = output/"route.page"
    bank.write_bytes(reader.read(11,"effective-materials"))
    palette = {color: 0x7d1b0000 + i for i, color in enumerate(sorted({color for _, color in draw}))}
    occupied = {int(row["metadata"]["sourceTextureHash"],16)
                for row in reader.assets.values() if row["kind"] == 32}
    if occupied.intersection(palette.values()):
        raise ValueError("Bridge texture identity collision")
    meta = write_cpu(oracle, PAGE_ID, [mesh_piece(faces,palette[color]) for faces,color in draw],
                     {}, NoLights())
    result = subprocess.run([str(REPACKER),str(oracle),str(bank),str(packed),"--lz4"],
                            capture_output=True,text=True,check=True,creationflags=subprocess.CREATE_NO_WINDOW)
    meta.update(json.loads(result.stdout))
    definition=json.loads(reader.read(1,"world-definition"))
    connector = dict(section=PAGE_ID, length=float(stations[-1]), collision=True)
    if bound_base:
        definition["baseBuildId"] = bound_base
        definition.setdefault("originalCityBuildId", reader.build.hex())
        definition["embeddedBridge"] = connector
    else:
        definition["bridgeConnector"] = connector
    symbols=json.loads((reader.root/"L5RA.symbols.json").read_bytes())
    compiler = compiler_source_digest(Path(__file__))
    writer = Writer(output/"World", symbols["sourceManifest"], compiler, definition)
    keys = {k:(asset["kind"],asset["metadata"]["sourceKey"]) for k,asset in reader.assets.items()}
    try:
        for key, asset in reader.assets.items():
            kind, label = keys[key]
            role = reader.blocks[asset["first"]][4]
            refs = [(r,*keys[child]) for r,_k,child in asset["deps"]]
            payload = canonical(definition) if kind == 1 else reader.read_id(key)
            writer.add(kind,label,payload,asset["metadata"],count=asset["count"],
                       stride=asset["stride"],role=role,dependencies=refs)
        texture_refs = []
        for color, texture in palette.items():
            key = f"texture/{texture:08x}"
            writer.add(32,key,color_dds(color),dict(sourceTextureHash=f"{texture:08x}",variant=False))
            texture_refs.append((2,32,key))
        writer.add(21,f"section/{PAGE_ID}",Slice(packed,0,packed.stat().st_size,digest(packed)),meta,
                   count=meta["clusters"],stride=40,dependencies=[(3,11,"effective-materials"),*texture_refs])
        writer.add(99,"audit/bridge-route",canonical(evidence))
        build = writer.finish()
    finally:
        writer.close()
    packed.unlink()
    oracle.unlink()
    bank.unlink()
    return build["buildId"]


def run(addon, reference, base_master, uc_master, collision, placement, out, survey_only=False,
        preconverted=False, bound_base=None, include_fixture=True):
    target = json.loads(placement.read_bytes())
    base_nodes, _, _ = read_graph(base_master.read_bytes())
    base_nodes = render_axes(base_nodes)
    if preconverted:
        from tri_city_roads import read_road_pack
        resources, _ = read_road_pack(uc_master, target)
        uc_nodes = render_axes(np.frombuffer(resources["positions"], "<f8").reshape(-1,3))
        uc_edges = np.ndarray((len(resources["RNsg"])//22,2), "<u2", resources["RNsg"], strides=(22,2))
        if not np.isfinite(uc_nodes).all() or np.any(uc_edges >= len(uc_nodes)):
            raise ValueError("Converted Tri-City Bay road graph is invalid")
    else:
        uc_nodes, uc_edges, _ = read_graph(uc_master.read_bytes())
        uc_nodes = place_points(render_axes(uc_nodes),target)
    bridge = base_nodes[target["bridgeNode"]]
    approach = base_nodes[target.get("approachNode",target["bridgeNode"]-1)]
    uc_end = target["ucNode"]
    adjacent = [int(b if a == uc_end else a) for a,b in uc_edges if a == uc_end or b == uc_end]
    uc_next = target.get("ucExitNode",max(adjacent,key=lambda i:uc_nodes[i,0]-uc_nodes[uc_end,0]))
    if uc_next not in adjacent:
        raise ValueError("Tri-City Bay exit is outside the connected highway")
    base = Reader(reference)
    try:
        data = base.read(60,"collision")
    finally:
        base.close()
    _, _, n, nodes, surfaces = struct.unpack_from("<5I",data)
    original = np.frombuffer(data,FACE,n,20+nodes*32+surfaces*80)
    with np.load(collision) as collision_arrays:
        uc = {name: collision_arrays[name] for name in ("triangles", "materialCodes", "groups", "surfaceHashes")}
    wg, ug = Ground(render_axes(original["points"])), Ground(uc["triangles"])
    points, stations, grade = alignment(bridge, approach, uc_nodes[uc_end], uc_nodes[uc_next],
                                        wg, ug, **target.get("route", {}))
    floor, rail, draws = connector_mesh(points)
    draws.append((bridge_approach(points,wg),0xff535559))
    # Check nearby original terrain that approaches the swept driving height.
    clearance = []
    heading = np.gradient(points[:, :2],axis=0)
    heading /= np.linalg.norm(heading,axis=1)[:,None]
    across = np.column_stack((-heading[:,1],heading[:,0]))
    for i in range(8,len(points)-8,2):
        x,y,z = points[i]
        for offset in (-4,0,4):
            p = points[i,:2] + across[i]*offset
            hits = np.concatenate((wg.heights(p),ug.heights(p)))
            transition = stations[i] < 40. or (stations[-1]-stations[i] < 40. and target.get("route",{}).get("offshore"))
            lower = z + .35 if transition else z - .5
            hits = hits[(hits > lower) & (hits < z+3.)]
            if len(hits):
                clearance.append([i,offset,hits.tolist()])
    evidence = dict(bridgeNode=target["bridgeNode"],ucNode=uc_end,ucExitNode=uc_next,
                    horizontalGap=target["horizontalGapMetres"], elevation=float(points[-1,2]-points[0,2]),
                    length=float(stations[-1]), peakGrade=grade, clearanceHits=clearance,
                    route=points.tolist(), stations=stations.tolist())
    if survey_only:
        out.write_bytes(canonical(evidence))
        print(json.dumps({k:v for k,v in evidence.items() if k not in ("route","stations")}))
        return
    out.mkdir(parents=True,exist_ok=False)
    (out/"connection.json").write_bytes(canonical(evidence))
    if clearance:
        raise ValueError(f"Existing world crosses the connector at {len(clearance)} samples")
    faces, evidence_collision = collision_faces(uc,floor,rail,target.get("highwayWallTriangles",[]))
    evidence_collision["wmcNodes"] = write_wmc(out/"collision.wmc",faces,NATIVE_NAMES)
    evidence_collision["wmcTriangles"] = len(faces)
    (out/"collision-conversion.json").write_bytes(canonical(evidence_collision))
    # Keep the fixture in test evidence, outside the shareable Addon.
    if include_fixture:
        begin = np.linspace(approach,points[0],32)[-12:-1].copy()
        finish = np.linspace(points[-1],uc_nodes[uc_next],14)[1:12].copy()
        for p in begin:
            p[2] = wg.fit(p)
        for p in finish:
            p[2] = ug.fit(p)
        fixture = np.concatenate((begin, points, finish))
        distances = np.r_[0.,np.cumsum(np.linalg.norm(np.diff(fixture[:,:2],axis=0),axis=1))]
        rows = np.column_stack((physics_axes(fixture), distances))
        rows[:,1] += .68
        text = "static constexpr TollPoint route[]={\n" + "".join(
            " {" + ",".join(f"{value:.6f}f" for value in row) + "},\n" for row in rows) + "};\n"
        (out/"TriCityRoute.generated.h").write_text(text,encoding="ascii")
    source = Reader(addon/"World")
    try:
        build_id = publish_route(source,out,draws,stations,evidence,bound_base=bound_base)
    finally:
        source.close()
    mount = json.loads((addon/"mount.json").read_bytes())
    mount.update(buildId=build_id,indexSha256=digest(out/"World/L5RA.w2i"),
                 collisionSha256=digest(out/"collision.wmc"))
    if bound_base:
        mount["baseBuildId"] = bound_base
    (out/"mount.json").write_bytes(canonical(mount))
    print(json.dumps(dict(length=evidence["length"],grade=grade,
                          collision=evidence_collision, build=build_id)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("addon","reference","base_master","uc_master","collision","placement","out"):
        parser.add_argument(name,type=Path)
    parser.add_argument("--survey-only",action="store_true")
    parser.add_argument("--preconverted",action="store_true",help="Use transformed Undercover road resources")
    run(**vars(parser.parse_args()))
