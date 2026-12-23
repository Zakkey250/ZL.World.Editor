"""Independently compare a replacement MW CARP and its cost grid with a .zlworld."""
from argparse import ArgumentParser
from collections import defaultdict
from hashlib import sha256
import json
import math
from pathlib import Path
import struct
from zipfile import ZipFile, is_zipfile


def child(data, tag):
    pos = 0
    while pos < len(data):
        kind, size = struct.unpack_from("<II", data, pos)
        pos += 8
        assert pos + size <= len(data)
        if kind == tag:
            return data[pos:pos + size]
        pos += size
    raise AssertionError(f"Missing chunk {tag:08x}")


def tables(data):
    carp = child(data, 0x3B800)
    start = carp.index(b"PRAC", 0, 128)
    result = {}
    for pos in range(start + 16, start + 4096, 16):
        tag, size, count, offset = struct.unpack_from("<4sIII", carp, pos)
        if tag == b"\xaa" * 4:
            return result
        if size & 255 == 2:
            assert pos + offset + (size >> 8) <= len(carp)
            result[tag[::-1]] = (count, carp[pos + offset:pos + offset + (size >> 8)])
    raise AssertionError("Unterminated CARP directory")


def side_samples(roads):
    # Only compare grade-matched, nearly parallel roads with coextensive ends.
    # For left carriageways, the oncoming one lies to the driver's right (+Z
    # for a +X heading in editor coordinates). Skip ambiguous intersections.
    counts = {"left": 0, "right": 0}
    for p, q, height in roads:
        if abs(q - p) < 22:
            continue
        direction = (q - p) / abs(q - p)
        nearest = None
        for b, a, other_height in roads:
            if abs(p - a) > 30 or abs(q - b) > 30 or abs(height - other_height) > .15:
                continue
            u, v = (a - p) / direction, (b - q) / direction
            if max(abs(u.real), abs(v.real), abs(u.imag - v.imag)) > 2 or min(abs(u.imag), abs(v.imag)) < 1.8:
                continue
            side = (u.imag + v.imag) / 2
            if nearest is None or abs(side) < abs(nearest):
                nearest = side
        if nearest is not None:
            counts["left" if nearest > 0 else "right"] += 1
    return counts


def verify(project, output):
    with ZipFile(project) as z:
        drafts = json.loads(z.read("scene.json"))["carpDrafts"]
    if is_zipfile(output):
        with ZipFile(output) as z:
            data = z.read("update/TRACKS/L2RA.BUN")
    else:
        data = output.read_bytes()
    t = tables(data)
    nn, nodes = t[b"RNnd"]
    ne, edges = t[b"RNsg"]
    np, profiles = t[b"RNpf"]
    nr, roads = t[b"RNrd"]
    assert struct.unpack_from("<5H", t[b"RNhd"][1]) == (np, nn, ne, 0, nr)
    assert ne == len(drafts) and len(edges) == 22 * ne and len(nodes) == 32 * nn
    assert len(profiles) == 64 * np and len(roads) == 8 * nr
    assert nr == sum(not (d["flags"] & 8) for d in drafts)
    positions, incidences, expected = [], [], defaultdict(set)
    for i in range(nn):
        z, y, x, node, pf, degree, *refs = struct.unpack_from("<3fHHBx7H", nodes, 32 * i)
        assert i == node and 0 < degree <= 7 and len(set(refs[:degree])) == degree and pf < np
        assert profiles[64 * pf:64 * pf + 2] == b"\x01\0"
        word, = struct.unpack_from("<I", profiles, 64 * pf + 4)
        assert word & 15 == 1 and word >> 18 == 0 and ((word >> 4) & 16383) > 0
        positions.append((x, y, z))
        incidences.append(set(refs[:degree]))
    segments, points = [], []
    for i, d in enumerate(drafts):
        a, b, length, road, key, flags, h2, h1, *dirs = struct.unpack_from("<8H6b", edges, 22 * i)
        assert key == i and a != b and length > 0 and flags == d["flags"]
        assert road == 65535 if flags & 8 else road < nr
        p, q = positions[a], positions[b]
        assert math.dist(p, d["a"]) < .001 and math.dist(q, d["b"]) < .001
        expected[a].add(i)
        expected[b].add(i)
        if flags & 256:
            for anchor, handle, vec, source in [(p, h1, dirs[3:], d["c1"]), (q, h2, dirs[:3], d["c2"])]:
                delta = [v * handle * 500 / 65535 / 127 for v in reversed(vec)]
                error = math.dist([r + s for r, s in zip(anchor, delta)], source)
                assert error < .006 + math.dist(anchor, source) * .007, (i, error)
        if not flags & 2:
            assert flags & 64 and not flags & (512 | 1024)
            if not flags & 8:
                segments.append((complex(p[0], p[2]), complex(q[0], q[2]), (p[1] + q[1]) / 2))
        points.append((p, q))
    assert all(refs == expected[i] for i, refs in enumerate(incidences))
    assert len(set(positions)) == nn

    directory = child(data, 0x80034150)
    index = child(directory, 0x34151)
    listed = set(struct.unpack_from(f"<{struct.unpack_from('<I', index, 4)[0]}H", index, 8))
    polygons = child(directory, 0x34152)
    visible = child(directory, 0x34153)
    bounds, links = {}, set()
    pos = 0
    while pos < len(polygons):
        key, n, _, *box = struct.unpack_from("<HBB4f", polygons, pos + 8)
        assert key not in bounds and n >= 3
        bounds[key] = box
        pos += 36 + 8 * n
    assert pos == len(polygons)
    pos = 0
    while pos < len(visible):
        key, _, n, count, first = struct.unpack_from("<HBBHH", visible, pos + 12)
        if count == 1 and first == key:
            links.add(key)
        pos += 20 + 2 * n
    assert pos == len(visible)
    ox, _, oz, _, width, _, rows, cols = struct.unpack_from("<6fII", t[b"CGrd"][1])
    nc, cells = t[b"CGcn"]
    pos, seen, paths = 0, {}, set()
    for _ in range(nc):
        _, key, n, b, c, m, *offsets = struct.unpack_from("<II4B4H", cells, pos)
        assert key < rows * cols and key not in seen and n and m and not b and not c
        assert offsets == [0, 4 * n, 4 * n, 4 * n]
        pos += 20
        ids = set(struct.unpack_from(f"<{n}I", cells, pos))
        assert all(not v & 65535 for v in ids)
        ids = {v >> 16 for v in ids}
        assert len(ids) == n and ids <= listed and ids <= links and ids <= bounds.keys()
        paths.update(ids)
        pos += 4 * n
        refs = set(struct.unpack_from(f"<{m}I", cells, pos))
        assert len(refs) == m and max(refs) < ne
        seen[key] = refs
        for edge in refs:
            assert any(all(l <= x <= r and low <= -z <= high for x, _, z in points[edge])
                       for l, low, r, high in (bounds[k] for k in ids))
        pos += 4 * m
    assert pos == len(cells)
    for i, pair in enumerate(points):
        for x, _, z in pair:
            key = math.floor((x - oz) / width) * cols + math.floor((z - ox) / width)
            assert i in seen[key], (i, key)
    return dict(sha256=sha256(data).hexdigest(), nodes=nn, links=ne, trafficLinks=sum(not d["flags"] & 2 for d in drafts),
                polygons=len(paths), cells=nc, matchedDirectionalSamples=side_samples(segments))


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("output", type=Path, help="MW replacement ZIP or generated L2RA.BUN")
    parser.add_argument("--expect-left", action="store_true")
    args = parser.parse_args()
    result = verify(args.project, args.output)
    if args.expect_left:
        samples = result["matchedDirectionalSamples"]
        assert samples["left"] and not samples["right"], samples
    print(json.dumps(result, indent=2))
