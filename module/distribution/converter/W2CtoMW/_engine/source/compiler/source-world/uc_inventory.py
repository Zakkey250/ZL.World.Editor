"""Inventory the PC Undercover Tri-City Bay BUNs without modifying them."""

import argparse
import gzip
import hashlib
import json
import math
import struct
from collections import Counter, defaultdict
from pathlib import Path


MASTER = "TRACKS/L8R_MW2.BUN"
STREAM = "TRACKS/STREAML8R_MW2.BUN"
CHUNK_FILES = (
    MASTER, "TRACKS/STREAML8R_FE.BUN",
    "TRACKS/L8R_MW2/MakeSceneryExtra.bin", "TRACKS/L8R_MW2/TroughBoundary.bin",
    "TRACKS/L8R_MW2/MINI_MAP_MW2.bin", "TRACKS/L8R_MW2/WorldMapDistrictView.bin",
)
OTHER_FILES = ("GLOBAL/ATTRIBUTES.BIN", "GLOBAL/gameplay.bin", "nfs.exe")
HEADER = struct.Struct("<II")


def chunks(data, start=0, end=None, parents=(), errors=None):
    end = len(data) if end is None else end
    while start < end:
        if end - start < HEADER.size:
            message = [start, end, "truncated header"]
        else:
            kind, size = HEADER.unpack_from(data, start)
            payload = start + HEADER.size
            if size <= end - payload:
                yield parents, kind, start, size
                if kind & 0x80000000 and size:
                    yield from chunks(data, payload, payload + size, (*parents, kind), errors)
                start = payload + size
                continue
            message = [start, end, f"{kind:08x}: payload size {size} exceeds parent"]
        if not parents or errors is None:
            raise ValueError(str(message))
        errors.append(message)
        return


def directory(master):
    [(offset, size)] = [(at + 8, n) for parent, tag, at, n in chunks(master, errors=[])
                        if not parent and tag == 0x34110]
    if size % 92:
        raise ValueError("Incomplete UC section directory record")
    rows = []
    for at in range(offset, offset + size, 92):
        name, key = struct.unpack_from("<8sH", master, at)
        kind, start, size, compressed, resident, serial, x, y, radius, checksum = (
            struct.unpack_from("<6I3fI", master, at + 16)
        )
        name = name.partition(b"\0")[0].decode("ascii")
        if not name or size != compressed or not size or not all(map(math.isfinite, (x, y, radius))):
            raise ValueError(f"Unsupported UC section record at {at:#x}")
        rows.append(dict(name=name, section=key, kind=kind, offset=start, bytes=size,
                         residentBytes=resident, serial=serial, center=[x, y],
                         radius=radius, checksum=checksum, directoryOffset=at))
    for key in ("name", "section"):
        if len({row[key] for row in rows}) != len(rows):
            raise ValueError(f"Duplicate UC section {key}")
    return sorted(rows, key=lambda row: row["offset"])


def inventory(root, output):
    sections = directory((root / MASTER).read_bytes())
    output.mkdir(parents=True, exist_ok=False)
    inventory_rows = []
    stream_groups = defaultdict(Counter)
    inputs = {}
    offset = 0
    stream_sha = hashlib.sha256()
    unindexed = []
    with (root / STREAM).open("rb") as source, gzip.open(
        output / "uc-chunks.jsonl.gz", "xt", encoding="utf-8"
    ) as catalog:
        stream_size = (root / STREAM).stat().st_size

        def read(size):
            data = source.read(size)
            if len(data) != size:
                raise ValueError("Short UC stream read")
            stream_sha.update(data)
            return data

        def gap(end):
            if end != offset:
                data = read(end - offset)
                unindexed.append(dict(offset=offset, bytes=len(data), zero=not any(data),
                                      sha256=hashlib.sha256(data).hexdigest()))

        def scan(path, data, base=0, section=None):
            details = []
            counts = Counter()
            byte_totals = Counter()
            errors = []
            for parents, tag, start, size in chunks(data, errors=errors):
                code = f"{tag:08x}"
                counts[code] += 1
                byte_totals[code] += size
                details.append([base + start, size, code, len(parents)])
            catalog.write(json.dumps(dict(file=path, section=section, chunks=details),
                                     separators=(",", ":")) + "\n")
            issues = [[base + at, base + end, message] for at, end, message in errors]
            return dict(chunkCounts=dict(counts), payloadBytes=dict(byte_totals), nestedIssues=issues)

        for row in sections:
            start = row["offset"]
            if start < offset or start + row["bytes"] > stream_size:
                raise ValueError(f"Invalid stream range for {row['name']}")
            gap(start)
            data = read(row["bytes"])
            offset = start + len(data)
            findings = scan(STREAM, data, start, row["section"])
            row.update(findings, sha256=hashlib.sha256(data).hexdigest())
            inventory_rows.append(row)
            stream_groups[row["name"][0]].update(findings["chunkCounts"])

        gap(stream_size)
        inputs[STREAM] = dict(bytes=stream_size, sha256=stream_sha.hexdigest())
        for path in CHUNK_FILES + OTHER_FILES:
            data = (root / path).read_bytes()
            source_row = dict(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
            if path in CHUNK_FILES:
                source_row.update(scan(path, data))
            inputs[path] = source_row

    result = dict(schema=1, world="L8R_MW2", source=str(root), files=inputs,
                  sectionCount=len(sections), indexedBytes=sum(row["bytes"] for row in sections),
                  unindexedRanges=unindexed, streamChunkCountsByPrefix=dict(stream_groups),
                  sections=inventory_rows)
    (output / "uc-inventory.json").write_text(json.dumps(result, indent=2, allow_nan=False),
                                              encoding="utf-8")
    print(json.dumps(dict(sections=len(sections), streamBytes=stream_size,
                          nestedIssues=sum(len(row["nestedIssues"]) for row in sections),
                          inventory=str(output / "uc-inventory.json"))))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("undercover", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    inventory(args.undercover.resolve(strict=True), args.output.resolve())
