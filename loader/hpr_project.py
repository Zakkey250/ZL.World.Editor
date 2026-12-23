"""Seacrest road landing and WMC bank partitioning for placed HPR assemblies."""
import math
import struct

import numpy as np


def contact_banks(parts, pack):
    # W2C stores at most 64 MiB per asset. Each chunk gets its own valid WMC1
    # header and BVH, without dropping geometry or separating flags from faces.
    total = sum(len(points) for points, _, _ in parts)
    if not 0 < total <= 4_000_000:
        raise ValueError(f"Seacrest contact count outside the supported range: {total}")
    banks, group, count = [], [], 0
    for part in parts:
        start = 0
        while start < len(part[0]):
            end = min(len(part[0]), start + 900_000 - count)
            group.append(tuple(array[start:end] for array in part))
            count += end - start
            start = end
            if count == 900_000:
                banks.append(pack(group))
                group, count = [], 0
    if group:
        banks.append(pack(group))
    banks = [(data, meta) for data, meta in banks if data]
    if not banks or any(len(data) > 64 << 20 for data, _ in banks):
        raise ValueError("Seacrest WMC1 size")
    return banks


def road_samples(context):
    hints = np.asarray(context["hints"])
    if not len(hints):
        raise ValueError("Seacrest has no extracted road models")
    pivot = np.asarray(context["pivot"])
    # The map supplies a road tangent; a visible road model in a selected section
    # supplies locality. Use points along that centerline instead of a model AABB.
    candidates = []
    for line_id, line in enumerate(context["roads"]):
        line = np.asarray(line)
        for i, (a, b) in enumerate(zip(line[:-1], line[1:])):
            d = b-a
            flat = d[[0, 2]]
            length = np.linalg.norm(flat)
            if length < 8:
                continue
            t = np.clip((hints[:, [0, 2]]-a[[0, 2]]) @ flat / length**2, 0, 1)
            projections = a+t[:, None]*d
            gaps = np.linalg.norm(projections-hints, axis=1)
            nearest = np.argmin(gaps)
            if gaps[nearest] > 140:
                continue
            for offset in (0, -8, 8, -20, 20, -40, 40):
                u = np.clip(t[nearest]+offset/length, .02, .98)
                p = a+u*d
                priority = (np.linalg.norm(hints[nearest]-pivot), gaps[nearest]+abs(offset), line_id, i)
                candidates.append((priority, p, d/length, float(u)))
    return sorted(candidates, key=lambda row: row[0])


def road_destination(context, editor_transform, banks):
    # Query the finished serialized BVHs. A landing has a supported footprint
    # and a clear vehicle envelope on actual retained HPR collision.
    views = []
    for data, meta in banks:
        first_node = 20 + 80*meta["surfaceCount"]
        first_face = first_node + 32*meta["nodeCount"]
        rows = np.frombuffer(data, "<u4", offset=first_face).reshape(-1, 11)
        views.append((data, first_node, rows))

    def nearby(x, y, z):
        result = []
        for data, at, rows in views:
            pending = [0]
            while pending:
                j = pending.pop()
                x0,y0,z0,x1,y1,z1,left,right = struct.unpack_from("<6f2I", data, at+j*32)
                if x0>x+8 or x1<x-8 or z0>z+8 or z1<z-8 or y0>y+6 or y1<y-6:
                    continue
                if right & 0x80000000:
                    result.append(rows[left:left+(right & 0x7fffffff)])
                else:
                    pending.extend((left,right))
        return np.concatenate(result) if result else None

    def editor(p):
        return editor_transform(np.asarray([p[0],p[2],-p[1]]))

    for priority, point, tangent, along in road_samples(context):
        placed = editor(point)
        forward = (editor(point+tangent)-placed)[[0,2]].astype(float)
        forward /= np.linalg.norm(forward)
        x,y,z = placed[[2,1,0]].astype(float)
        rows = nearby(x,y,z)
        if rows is None:
            continue
        tri = rows[:,:9].copy().view("<f4").reshape(-1,3,3)
        floors = tri[rows[:,10]==0]
        a,b,c = floors.transpose(1,0,2)
        ab,ac = b-a,c-a
        det = ab[:,0]*ac[:,2]-ab[:,2]*ac[:,0]
        normal = np.cross(ab, ac)
        valid = np.abs(normal[:,1]) > .90*np.linalg.norm(normal,axis=1)
        f = forward[::-1]
        right = np.array([-f[1],f[0]])
        heights = []
        for longitudinal, side in ((0,0),(-2,-1),(-2,1),(2,-1),(2,1),(5,0),(-5,0)):
            px,pz = np.array([x,z])+longitudinal*f+side*right
            dx,dz = px-a[:,0],pz-a[:,2]
            with np.errstate(divide="ignore",invalid="ignore"):
                u,v = (dx*ac[:,2]-dz*ac[:,0])/det, (dz*ab[:,0]-dx*ab[:,2])/det
                h = a[:,1]+u*ab[:,1]+v*ac[:,1]
            supported = h[valid & (u>=-1e-5) & (v>=-1e-5) & (u+v<=1.00001) & (np.abs(h-y)<=3)]
            if not len(supported):
                break
            heights.append(float(supported[np.argmin(abs(supported-y))]))
        if len(heights)!=7 or max(heights)-min(heights)>1.3:
            continue
        # Reject walls or an overhead surface intersecting the car's height.
        for face in tri:
            local = face-np.array([x,heights[0],z])
            longitudinal = local[:,[0,2]]@f
            lateral = local[:,[0,2]]@right
            if (local[:,1].min()<2.7 and local[:,1].max()>.65 and
                longitudinal.min()<3 and longitudinal.max()>-3 and lateral.min()<1.2 and lateral.max()>-1.2):
                break
        else:
            placed[1] = heights[0]+1.2
            return dict(position=placed.tolist(), forward=forward.tolist(), sourcePoint=point.tolist(),
                        sourceTangent=tangent.tolist(), roadLine=int(priority[2]), segment=int(priority[3]),
                        fraction=along, probeHeights=heights)
    raise ValueError("No extracted Seacrest road with a supported and clear vehicle footprint")
