"""Replay saved native road edits against locally generated conversion data."""

from collections import defaultdict
from hashlib import sha256
import struct

from calculate_port import chunk, read_graph
from traffic_geometry import ORDER, align8, cost_rows, registry, replace_children, replace_top


ROADS = 0x3B800
PATHS = 0x80034150
PATH_INDEX, PATH_SHAPES, PATH_LINKS = 0x34151, 0x34152, 0x34153


def digest(data):
    return sha256(data).hexdigest()


def records(data, stride):
    if len(data) % stride:
        raise ValueError("Invalid native road record size")
    return [data[i:i + stride] for i in range(0, len(data), stride)]


def road_tables(layout):
    return registry(chunk(layout, ROADS))


def path_records(blob, *, links=False):
    rows = []
    offset = 0
    count_offset, fixed, stride = (15, 20, 2) if links else (10, 36, 8)
    while offset < len(blob):
        if offset + fixed > len(blob):
            raise ValueError("Truncated native path record")
        count = blob[offset + count_offset]
        stop = offset + fixed + count * stride
        if stop > len(blob) or (not links and count < 3):
            raise ValueError("Invalid native path record count")
        rows.append(blob[offset:stop])
        offset = stop
    return rows


def polygon_id(row):
    return struct.unpack_from("<H", row, 8)[0]


def link_id(row):
    return struct.unpack_from("<H", row, 12)[0]


def cell_data(row):
    identifier = struct.unpack_from("<I", row, 4)[0]
    pairs, segments = row[8], row[11]
    start = 20 + 4 * pairs
    return identifier, (
        tuple(struct.iter_unpack("<HH", row[20:start])),
        struct.unpack_from(f"<{segments}I", row, start),
    )


def pack_cell(identifier, paths, segments):
    if len(paths) > 255 or len(segments) > 255:
        raise ValueError("Native road cell capacity exceeded")
    size = 4 * len(paths)
    return (struct.pack("<II4B4H", 0, identifier, len(paths), 0, 0, len(segments), 0, size, size, size)
            + b"".join(struct.pack("<HH", *pair) for pair in paths)
            + struct.pack(f"<{len(segments)}I", *segments))


def remapped_cells(source, edge_remap, polygon_remap, grid_shift=(0, 0, 0, 0)):
    old_columns, new_columns, dx, dz = grid_shift
    cells = {}
    for _, _, row in cost_rows(source):
        cell, (paths, segments) = cell_data(row)
        if old_columns:
            z, x = divmod(cell, old_columns)
            cell = (z + dz) * new_columns + x + dx
        cells[cell] = (
            tuple(sorted({(group, polygon_remap.get(poly, poly)) for group, poly in paths})),
            tuple(sorted({edge_remap[segment] for segment in segments if segment in edge_remap})),
        )
    return cells


def positions_from_edits(source, rows):
    positions = []
    for row in rows:
        if type(row) is int:
            positions.append(source[row][:12])
        else:
            positions.append(struct.pack("<3f", *row))
    return positions


def restore_paths(layout, recipe):
    paths = chunk(layout, PATHS)
    shapes = {polygon_id(row): row for row in path_records(chunk(paths, PATH_SHAPES))}
    links = {link_id(row): row for row in path_records(chunk(paths, PATH_LINKS), links=True)}
    shape_payload = bytearray()
    polygon_remap = {}
    for target_id, original_id, rectangle in recipe["shapes"]:
        if original_id is None:
            left, bottom, right, top, _, _ = rectangle
            row = struct.pack("<IIHBB6f8f", 11, 11, target_id, 4, 0, *rectangle,
                              left, bottom, right, bottom, right, top, left, top)
        else:
            row = bytearray(shapes[original_id])
            struct.pack_into("<H", row, 8, target_id)
            polygon_remap[original_id] = target_id
        shape_payload.extend(row)

    link_payload = bytearray()
    for target_id, source_id, flags, references, connected in recipe["links"]:
        link_payload.extend(links[source_id][:12])
        link_payload.extend(struct.pack("<HBBHH", target_id, *flags, *references))
        link_payload.extend(struct.pack(f"<{len(connected)}H", *connected))
    old_index = chunk(paths, PATH_INDEX)
    identifiers = recipe["index"]
    index = (old_index[:4] + struct.pack("<I", len(identifiers))
             + struct.pack(f"<{len(identifiers)}H", *identifiers) + bytes(recipe["padding"]))
    return replace_children(paths, {PATH_INDEX: index, PATH_SHAPES: shape_payload, PATH_LINKS: link_payload}), polygon_remap


def restore_edges(original_edges, original_classes, classes, recipe):
    class_ids = {row: i for i, row in enumerate(classes)}
    edges = bytearray()
    links = defaultdict(list)
    remap = {}
    for index, edit in enumerate(recipe):
        source, a, b, kind, shape = edit
        if source is None:
            row = bytearray(22)
        else:
            row = bytearray(original_edges[source if source >= 0 else -source - 1])
            if source >= 0:
                remap[source] = index
            if kind is None:
                old_kind, = struct.unpack_from("<h", row, 6)
                kind = class_ids[original_classes[old_kind]] if old_kind >= 0 else old_kind
        if shape is not None:
            struct.pack_into("<H", row, 4, shape[0])
            struct.pack_into("<3H6b", row, 10, *shape[1:])
        struct.pack_into("<HH", row, 0, a, b)
        struct.pack_into("<hH", row, 6, kind, index)
        edges.extend(row)
        links[a].append(index)
        links[b].append(index)
    return edges, links, remap


def restore_roads(layout, recipe, polygon_remap):
    original = road_tables(layout)
    nodes = records(original["RNnd"]["data"], 32)
    original_classes = records(original["RNrd"]["data"], 8)
    classes = [original_classes[index] for index in recipe["classes"]]
    original_profiles = records(original["RNpf"]["data"], 64)
    profiles = [original_profiles[row] if type(row) is int else struct.pack("<2BH15I", *row)
                for row in recipe["profiles"]]
    original_edges = records(original["RNsg"]["data"], 22)
    edges, links, edge_remap = restore_edges(original_edges, original_classes, classes, recipe["edges"])
    positions = positions_from_edits(nodes, recipe["positions"])
    node_payload = bytearray()
    for index, (position, profile) in enumerate(zip(positions, recipe["nodeProfiles"], strict=True)):
        connection_order = recipe["nodeLinks"].get(str(index), links[index])
        if sorted(connection_order) != links[index]:
            raise ValueError("Saved native adjacency differs")
        padding = recipe["nodePadding"].get(str(index), 0)
        tail = recipe["nodeTail"].get(str(index), [65535] * (7 - len(connection_order)))
        node_payload.extend(position)
        node_payload.extend(struct.pack("<HhBB7H", index, profile, len(connection_order), padding,
                                        *connection_order, *tail))

    cells = remapped_cells(original["CGcn"]["data"], edge_remap, polygon_remap, recipe["gridShift"])
    for identifier, path_rows, segments in recipe["cells"]:
        if path_rows is None:
            cells.pop(identifier)
        else:
            cells[identifier] = (path_rows, segments)
    grid = original["CGrd"]["data"]
    if recipe["grid"] is not None:
        grid = struct.pack("<9I", *recipe["grid"])
    tables = {
        "CGcn": (b"".join(pack_cell(cell, *cells[cell]) for cell in sorted(cells)), len(cells)),
        "CGrd": (grid, 1),
        "RNhd": (struct.pack("<7H", len(profiles), len(positions), len(edges) // 22, recipe["header"][0],
                             len(classes), *recipe["header"][1:]), 1),
        "RNnd": (node_payload, len(positions)), "RNpf": (b"".join(profiles), len(profiles)),
        "RNrd": (b"".join(classes), len(classes)), "RNsg": (edges, len(edges) // 22),
    }
    payload = bytearray(chunk(layout, ROADS)[:264])
    for tag in ORDER:
        data, count = tables[tag]
        align8(payload)
        position = original[tag]["pos"]
        struct.pack_into("<III", payload, position + 4, len(data) << 8 | 2, count, len(payload) - position)
        payload.extend(data)
    payload.extend(bytes(recipe["padding"]))
    return payload


def apply_layout(layout, recipe):
    if recipe["schema"] != 1 or digest(layout) != recipe["sourceSha256"]:
        raise ValueError("The locally generated road layout differs from the RC7 recipe source")
    paths, polygons = restore_paths(layout, recipe["paths"])
    roads = restore_roads(layout, recipe["roads"], polygons)
    output = replace_top(replace_top(layout, PATHS, paths), ROADS, roads)
    if digest(output) != recipe["targetSha256"]:
        raise ValueError("The saved RC7 road layout failed verification")
    _, _, graph = read_graph(output)
    if graph["reciprocal_adjacency_errors"]:
        raise ValueError("The saved RC7 layout has invalid road adjacencies")
    return output
