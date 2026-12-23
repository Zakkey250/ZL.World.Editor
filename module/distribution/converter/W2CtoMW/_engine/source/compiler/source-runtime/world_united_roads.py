"""Build the connected section of the World United road delta for an existing MW world."""

import argparse
from collections import defaultdict
from hashlib import sha256
import json
import math
from pathlib import Path
import struct

import numpy as np
from scipy.spatial import cKDTree

from calculate_port import chunk, read_graph
from native_traffic import source_tables
from traffic_geometry import ORDER, align8, cost_rows, polygons, registry, replace_children, replace_top


STOCK_WORLD_SHA = "b5da10495563992a107fe73cc3e65ab7ffea76ae942e11e2f1927abc5bb6677d"
UNITED_WORLD_SHA = "e8bdc07661d7e8161b3c4008171ace062ec489feb16974f21964b163e2448ac2"
WORLD_TO_MW = np.array([-546., 0., -6016.])
# Bounds traced against the owner-provided map and the World United CARP graph.
# Coordinates are (native Z, native X), with positive native X down the map.
REGIONS = {
    "island": (-5440., -425., -3880., 1000.),
    "central": (-1160., -1200., 530., 670.),
    "stadium": (3280., -4660., 4950., -3550.),
}


def fingerprint(data, identity):
    actual = sha256(data).hexdigest()
    if actual != identity:
        raise ValueError(f"Unsupported source SHA-256: {actual}")


def load_edge_selection(path):
    recipe = json.loads(path.read_bytes())
    if (recipe["schema"] != 1 or recipe["unitedMasterSha256"] != UNITED_WORLD_SHA
            or recipe["comparisonMasterSha256"] != STOCK_WORLD_SHA):
        raise ValueError("World United road selection fingerprint")
    return recipe["sourceEdgeOrdinals"]


def pair(a, b):
    return (a, b) if a < b else (b, a)


def position_key(p):
    return tuple(round(axis * 100) for axis in p)


def available_polygons(master):
    parent = chunk(master, 0x80034150)
    index = chunk(parent, 0x34151)
    count, = struct.unpack_from("<I", index, 4)
    ids = struct.unpack_from(f"<{count}H", index, 8)
    records, _ = polygons(master)
    return sorted(set(range(1, 2030)) - set(ids) - records.keys())


def native_polygons(master, batches, available):
    parent = chunk(master, 0x80034150)
    index = bytearray(chunk(parent, 0x34151))
    count, = struct.unpack_from("<I", index, 4)
    ids = list(struct.unpack_from(f"<{count}H", index, 8))
    if len(available) < len(batches):
        raise ValueError("Too few free native road polygons")
    source = chunk(parent, 0x34153)
    rows = []
    offset = 0
    while offset < len(source):
        key, = struct.unpack_from("<H", source, offset + 12)
        end = offset + 20 + 2 * source[offset + 15]
        if end > len(source):
            raise ValueError("Native polygon link bounds")
        rows.append((key, source[offset:end]))
        offset = end
    template = next(row for key, row in rows if key == 2028)
    added = bytearray()
    edge_polygons = {}
    for key, (segment_ids, bounds) in zip(available, batches):
        left, bottom, right, top = bounds
        polygon = (left, bottom, right, bottom, right, top, left, top)
        added.extend(struct.pack("<IIHBB6f8f", 11, 11, key, 4, 0, *bounds,
                                 (left + right) * .5, (bottom + top) * .5, *polygon))
        row = bytearray(template)
        struct.pack_into("<H", row, 12, key)
        row[14] = 1
        struct.pack_into("<HHH", row, 16, 1, key, 0)
        rows.append((key, row))
        ids.append(key)
        edge_polygons.update((sid, key) for sid in segment_ids)

    index.extend(bytes(max(0, 8 + len(ids) * 2 - len(index))))
    struct.pack_into("<I", index, 4, len(ids))
    struct.pack_into(f"<{len(ids)}H", index, 8, *sorted(ids))
    changes = {0x34151: bytes(index), 0x34152: chunk(parent, 0x34152) + added,
               0x34153: b"".join(row for _, row in sorted(rows))}
    index.extend(bytes((len(parent) - len(replace_children(parent, changes))) % 128))
    changes[0x34151] = bytes(index)
    return replace_top(master, 0x80034150, replace_children(parent, changes)), edge_polygons


def extend_cost_grid(tables, positions, edges, polygon_ids):
    grid = bytearray(tables["CGrd"]["data"])
    ox, _, oz = struct.unpack_from("<3f", grid)
    step, _, rows, columns = struct.unpack_from("<ffII", grid, 16)
    cells = {number: raw for number, _, raw in cost_rows(tables["CGcn"]["data"])}
    additions = defaultdict(lambda: (set(), set()))
    for ordinal, polygon_id in polygon_ids.items():
        p, q = positions[edges[ordinal]]
        samples = max(2, 1 + math.ceil(np.linalg.norm((q - p)[[0, 2]]) / (step * .4)))
        for x, _, z in np.linspace(p, q, samples):
            column, row = math.floor((x - ox) / step), math.floor((z - oz) / step)
            if not (0 <= column < columns and 0 <= row < rows):
                raise ValueError("United road crosses the current native cost-grid bounds")
            pids, segments = additions[row * columns + column]
            pids.add(polygon_id)
            segments.add(ordinal)
    for index, (pids, edge_ids) in additions.items():
        old = cells.get(index)
        pairs = {(0, key) for key in pids}
        if old is not None:
            path_count, extra2, extra3, segment_count = struct.unpack_from("<4B", old, 8)
            if extra2 or extra3:
                raise ValueError("Unmapped native cost-cell channels")
            pairs.update(struct.unpack_from("<HH", old, 20 + 4 * n) for n in range(path_count))
            edge_ids.update(struct.unpack_from(f"<{segment_count}I", old, 20 + 4 * path_count))
        npairs, nsegments = len(pairs), len(edge_ids)
        if max(npairs, nsegments) > 255:
            raise ValueError("Native cost-cell capacity")
        size = npairs * 4
        cells[index] = (struct.pack("<II4B4H", 0, index, npairs, 0, 0, nsegments, 0, size, size, size)
                        + b"".join(struct.pack("<HH", *key) for key in sorted(pairs))
                        + struct.pack(f"<{nsegments}I", *sorted(edge_ids)))
    return grid, cells


def edges_by_region(positions, edges, candidates):
    centres = positions[edges[candidates]][:, :, [2, 0]].mean(axis=1)
    return {
        region: [edge for edge, inside in zip(candidates, valid) if inside]
        for region, bounds in REGIONS.items()
        for valid in [((centres >= bounds[:2]) & (centres <= bounds[2:])).all(axis=1)]
    }


def added_source_edges(stock, united_pos, united_edges):
    stock_pos, stock_edges, _ = read_graph(stock, 24)
    stock_keys = [position_key(p) for p in stock_pos]
    united_keys = [position_key(p) for p in united_pos]
    original = {pair(stock_keys[a], stock_keys[b]) for a, b in stock_edges}
    return [i for i, (a, b) in enumerate(united_edges) if pair(united_keys[a], united_keys[b]) not in original]


def compose(native, stock, united, regions=(), include_detached=False, *, source_edges=None,
            authored_mw=False):
    native_pos, native_edges, baseline = read_graph(native)
    source_stride = 22 if authored_mw else 24
    united_pos, united_edges, united_stats = read_graph(united, source_stride)
    if authored_mw and (source_edges is None or regions or include_detached):
        raise ValueError("Select a connected, explicit subset of the authored MW road graph")
    if source_edges is None:
        candidates = added_source_edges(stock, united_pos, united_edges)
    else:
        if not authored_mw:
            fingerprint(united, UNITED_WORLD_SHA)
        if (not source_edges or any(type(i) is not int or not 0 <= i < len(united_edges) for i in source_edges)
                or source_edges != sorted(set(source_edges))):
            raise ValueError("Invalid World United source edge selection")
        candidates = source_edges
    united_world = united_pos if authored_mw else united_pos + WORLD_TO_MW
    nearest = cKDTree(native_pos).query_ball_point(united_world, .02)
    mapping = {i: candidates[0] for i, candidates in enumerate(nearest) if len(candidates) == 1}
    if authored_mw:
        used = set(map(int, united_edges[source_edges].flat))
        for node in used:
            if len(nearest[node]) > 1:
                raise ValueError(f"Ambiguous authored MW road node: {node}")
        mapping = {i: node for i, node in mapping.items() if i in used}
    if len(mapping) < (1 if authored_mw else 7000) or len(set(mapping.values())) != len(mapping):
        raise ValueError("Ambiguous mapping from World to the installed MW road graph")

    regional_edges = edges_by_region(united_world, united_edges, candidates)
    if regions:
        candidates = sorted({edge for region in regions for edge in regional_edges[region]})
    # Reachability propagates through unchanged source roads as well as new edges.
    adjacency = defaultdict(list)
    for a, b in united_edges:
        adjacency[a].append(b)
        adjacency[b].append(a)
    reached, pending = set(mapping), list(mapping)
    while pending:
        for node in adjacency[pending.pop()]:
            if node not in reached:
                pending.append(node)
                reached.add(node)
    target_pairs = {pair(a, b) for a, b in native_edges}
    degrees = np.bincount(native_edges.reshape(-1), minlength=len(native_pos))
    incoming_degrees = defaultdict(int)
    capacity_conflicts = []
    added_edges = []
    existing_native_edges = set()
    for sid in candidates:
        a, b = map(int, united_edges[sid])
        if not include_detached and a not in reached and b not in reached:
            continue
        if a in mapping and b in mapping and pair(mapping[a], mapping[b]) in target_pairs:
            existing_native_edges.add(sid)
            continue
        if any(incoming_degrees[n] + (degrees[mapping[n]] if n in mapping else 0) >= 7 for n in (a, b)):
            capacity_conflicts.append(sid)
            continue
        incoming_degrees[a] += 1
        incoming_degrees[b] += 1
        added_edges.append(sid)
    planned = defaultdict(list)
    for sid in added_edges:
        a, b = map(int, united_edges[sid])
        planned[a].append(b)
        planned[b].append(a)
    accessible = set(mapping)
    pending = list(accessible)
    while pending:
        for n in planned[pending.pop()]:
            if n not in accessible:
                accessible.add(n)
                pending.append(n)
    detached_native_edges = [sid for sid in added_edges if int(united_edges[sid][0]) not in accessible]
    if not include_detached:
        added_edges = [sid for sid in added_edges if int(united_edges[sid][0]) in accessible]
    if not added_edges:
        raise ValueError("No selected source roads can be appended to the native road graph")
    new_nodes = sorted({int(n) for edge in united_edges[added_edges] for n in edge if n not in mapping})
    for i, node in enumerate(new_nodes, len(native_pos)):
        mapping[node] = i

    carc = chunk(native, 0x3B800)
    current = registry(carc)
    incoming_carc = chunk(united, 0x3B800)
    incoming = registry(incoming_carc) if authored_mw else source_tables(incoming_carc)
    nodes = bytearray(current["RNnd"]["data"])
    edges = bytearray(current["RNsg"]["data"])
    profiles = bytearray(current["RNpf"]["data"])
    classes = bytearray(current["RNrd"]["data"])

    def append_record(table, index, stride, destination):
        record = incoming[table]["data"][index * stride:(index + 1) * stride]
        if len(record) != stride or index < 0:
            raise ValueError(f"Invalid World United {table} record")
        new_id = len(destination) // stride
        destination.extend(record)
        return new_id

    profile_map, class_map = {}, {}
    for node in new_nodes:
        record = bytearray(incoming["RNnd"]["data"][node * 32:(node + 1) * 32])
        struct.pack_into("<3fH", record, 0, *united_world[node], mapping[node])
        profile, = struct.unpack_from("<h", record, 14)
        if profile >= 0:
            if profile not in profile_map:
                profile_map[profile] = append_record("RNpf", profile, 64, profiles)
            struct.pack_into("<H", record, 14, profile_map[profile])
        nodes.extend(record)
    junctions = defaultdict(list)
    final_edges = list(map(tuple, native_edges))
    for source_id in added_edges:
        raw = incoming["RNsg"]["data"][source_id * source_stride:(source_id + 1) * source_stride]
        # World has one additional 16-bit field between the native ordinal and flags.
        record = bytearray(raw if authored_mw else raw[:10] + raw[12:])
        a, b = (mapping[int(n)] for n in united_edges[source_id])
        native_id = len(final_edges)
        struct.pack_into("<HH", record, 0, a, b)
        road_class, = struct.unpack_from("<h", record, 6)
        if road_class >= 0:
            if road_class not in class_map:
                class_map[road_class] = append_record("RNrd", road_class, 8, classes)
            struct.pack_into("<H", record, 6, class_map[road_class])
        struct.pack_into("<H", record, 8, native_id)
        edges.extend(record)
        final_edges.append((a, b))
        junctions[a].append(native_id)
        junctions[b].append(native_id)
    for node, new_refs in junctions.items():
        offset = node * 32
        if node < len(native_pos):
            count = nodes[offset + 16]
            old_refs = list(struct.unpack_from("<7H", nodes, offset + 18)[:count])
        else:
            old_refs = []
        refs = old_refs + new_refs
        if len(refs) > 7 or len(set(refs)) != len(refs):
            raise ValueError(f"United would exceed native junction capacity ({node})")
        nodes[offset + 16] = len(refs)
        struct.pack_into("<7H", nodes, offset + 18, *(refs + [65535] * (7 - len(refs))))

    positions = np.concatenate((native_pos, united_world[new_nodes]))
    final_edges = np.asarray(final_edges, dtype=int)
    batches = []
    first = len(native_edges)
    available_paths = available_polygons(native)
    if not available_paths and first != len(final_edges):
        raise ValueError("The MW road master has no free native polygon IDs.")
    batch_size = max(6, math.ceil((len(final_edges) - first) / max(1, len(available_paths))))
    for start in range(first, len(final_edges), batch_size):
        ordinals = tuple(range(start, min(start + batch_size, len(final_edges))))
        native_points = positions[final_edges[list(ordinals)]].reshape(-1, 3)
        points = native_points[:, [2, 0]] * [1, -1]
        bounds = (*tuple(points.min(0) - 9), *tuple(points.max(0) + 9))
        batches.append((ordinals, bounds))
    with_paths, path_ids = native_polygons(native, batches, available_paths)
    grid, cells = extend_cost_grid(current, positions, final_edges, path_ids)
    counts = len(nodes) // 32, len(edges) // 22, len(profiles) // 64, len(classes) // 8
    nc, sc, pc, rc = counts
    if max(counts) >= 32767:
        raise ValueError("Native signed road index capacity")
    header = bytearray(current["RNhd"]["data"])
    struct.pack_into("<HHH", header, 0, pc, nc, sc)
    struct.pack_into("<H", header, 8, rc)
    tables = {"RNnd": (nodes, nc), "RNsg": (edges, sc), "RNpf": (profiles, pc), "RNrd": (classes, rc),
              "RNhd": (header, 1), "CGrd": (grid, 1),
              "CGcn": (b"".join(cells[key] for key in sorted(cells)), len(cells))}
    out = bytearray(carc[:264])
    for key in ORDER:
        data, count = tables[key]
        align8(out)
        offset = current[key]["pos"]
        struct.pack_into("<III", out, offset + 4, len(data) << 8 | 2, count, len(out) - offset)
        out.extend(data)
    out.extend(bytes((len(carc) - len(out)) % 128))
    result = replace_top(with_paths, 0x3B800, bytes(out))
    _, _, summary = read_graph(result)
    if (summary["reciprocal_adjacency_errors"] or
            summary["component_sizes"][0] < baseline["component_sizes"][0]):
        raise ValueError("Merged road topology failed validation")
    included = set(added_edges)
    coverage = {
        region: {"sourceEdges": len(ids), "alreadyInNativeGraph": len(existing_native_edges.intersection(ids)),
                 "appendedNativeEdges": len(included.intersection(ids))}
        for region, ids in regional_edges.items()
    }
    return result, {"baseline": baseline, "sourceWorldUnited": united_stats, "result": summary,
                    "addedNativeNodes": len(new_nodes), "addedNativeEdges": len(added_edges),
                    "disconnectedSourceEdges": sum(int(united_edges[i][0]) not in reached for i in candidates),
                    "selectedRegions": list(regions), "regionalCoverage": coverage,
                    "detachedNativeEdgesIncluded": sorted(included.intersection(detached_native_edges)),
                    "sourceEdgesWithNativeJunctionConflict": capacity_conflicts,
                    "sourceEdgesRepresented": added_edges, "sharedNativeNodes": len(mapping) - len(new_nodes),
                    "preservedNativeEdgePrefix": edges[:len(current["RNsg"]["data"])] == current["RNsg"]["data"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("native", type=Path)
    parser.add_argument("stock_world", type=Path, nargs="?")
    for key in ("united_world", "output"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--edge-selection", type=Path, help="Verified road selection for the supported United original")
    parser.add_argument("--region", action="append", choices=REGIONS, default=[])
    parser.add_argument("--include-detached", action="store_true", help="Include detached roads for lab inspection")
    args = parser.parse_args()
    if args.include_detached and not args.region:
        parser.error("--include-detached requires an explicit --region")
    if bool(args.stock_world) == bool(args.edge_selection):
        parser.error("Specify either the stock World master or --edge-selection")
    stock = args.stock_world.read_bytes() if args.stock_world else None
    if stock is not None:
        fingerprint(stock, STOCK_WORLD_SHA)
    source_edges = load_edge_selection(args.edge_selection) if args.edge_selection else None
    united = args.united_world.read_bytes()
    fingerprint(united, UNITED_WORLD_SHA)
    incoming = args.native.read_bytes()
    result, report = compose(incoming, stock, united, args.region, args.include_detached, source_edges=source_edges)
    with args.output.open("xb") as stream:
        stream.write(result)
    report["baseSha256"] = sha256(incoming).hexdigest()
    report["mergedSha256"] = sha256(result).hexdigest()
    args.output.with_suffix(".roads.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
