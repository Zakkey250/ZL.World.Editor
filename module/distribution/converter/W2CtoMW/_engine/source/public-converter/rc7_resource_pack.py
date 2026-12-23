"""Read and build the converter's chunked Carbon and Undercover resource containers."""

from hashlib import sha256
from contextlib import nullcontext
import json
import re
import struct
import zlib


MAGIC = b"W2CRESP1"
HEADER = struct.Struct("<8sI32s")
BLOCK = struct.Struct("<I")
BLOCK_SIZE = 2 * 1024**2
MAX_FILE_SIZE = 3 * 1024**3
MAX_INDEX_SIZE = 64 * 1024
OWNERS = ("Carbon", "Undercover")
PATH_PART = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_.-]*")
RESERVED = re.compile(r"CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9]", re.I)


def read_exact(stream, size):
    data = stream.read(size)
    if len(data) != size:
        raise ValueError("The bundled resource pack is incomplete.")
    return data


def read_index(stream, owner):
    magic, size, digest = HEADER.unpack(read_exact(stream, HEADER.size))
    if magic != MAGIC or not 0 < size <= MAX_INDEX_SIZE:
        raise ValueError("Unsupported bundled resource pack.")
    raw = read_exact(stream, size)
    if sha256(raw).digest() != digest:
        raise ValueError("The bundled resource index is damaged.")
    index = json.loads(raw)
    if index["owner"] != owner or owner not in OWNERS:
        raise ValueError("The bundled resource pack does not match the selected component.")
    rows = index["files"]
    names = set()
    for row in rows:
        name = row["path"]
        parts = name.split("/")
        if (name.casefold() in names or len(parts) > 4
                or any(not PATH_PART.fullmatch(part) or part.endswith(".")
                       or RESERVED.fullmatch(part.split(".")[0]) for part in parts)
                or type(row["bytes"]) is not int or not 0 < row["bytes"] <= MAX_FILE_SIZE
                or not re.fullmatch(r"[0-9a-f]{64}", row["sha256"])):
            raise ValueError("Invalid entry in a bundled resource pack.")
        names.add(name.casefold())
    if (not 1 <= len(rows) <= 100 or "component.json" not in names
            or sum(row["bytes"] for row in rows) > MAX_FILE_SIZE):
        raise ValueError("Unexpected bundled resource inventory.")
    return rows


def plain_size(pack, owner):
    with pack.open("rb") as stream:
        return sum(row["bytes"] for row in read_index(stream, owner))


def unpack(pack, owner, target=None, *, progress=lambda *_: None):
    with pack.open("rb") as stream:
        rows = read_index(stream, owner)
        if target is not None:
            target.mkdir(exist_ok=False)
        for row in rows:
            progress(row["path"])
            output_stream = nullcontext()
            if target is not None:
                path = target / row["path"]
                path.parent.mkdir(parents=True, exist_ok=True)
                output_stream = path.open("xb")
            remaining = row["bytes"]
            digest = sha256()
            with output_stream as output:
                while remaining:
                    expected = min(BLOCK_SIZE, remaining)
                    size, = BLOCK.unpack(read_exact(stream, BLOCK.size))
                    if not 0 < size <= expected + 4096:
                        raise ValueError("Invalid bundled resource block length.")
                    decoder = zlib.decompressobj()
                    block = decoder.decompress(read_exact(stream, size), expected + 1)
                    if not decoder.eof or decoder.unused_data or len(block) != expected:
                        raise ValueError("Invalid bundled resource block.")
                    digest.update(block)
                    if output is not None:
                        output.write(block)
                    remaining -= expected
            if digest.hexdigest() != row["sha256"]:
                raise ValueError(f"Bundled resource checksum differs: {row['path']}")
        if stream.read(1):
            raise ValueError("Unexpected data after the bundled resources.")
    return target


def write_pack(owner, source, output):
    from hashlib import file_digest

    manifest = json.loads((source / "component.json").read_bytes())
    with (source / "component.json").open("rb") as stream:
        component_sha = file_digest(stream, "sha256").hexdigest()
    rows = [{"path": "component.json", "bytes": (source / "component.json").stat().st_size, "sha256": component_sha}]
    rows.extend({"path": name, **row} for name, row in sorted(manifest["files"].items()))
    index = json.dumps({"owner": owner, "files": rows}, separators=(",", ":")).encode("utf-8")
    with output.open("xb") as stream:
        stream.write(HEADER.pack(MAGIC, len(index), sha256(index).digest()))
        stream.write(index)
        for row in rows:
            digest = sha256()
            with (source / row["path"]).open("rb") as item:
                while block := item.read(BLOCK_SIZE):
                    digest.update(block)
                    packed = zlib.compress(block, level=1)
                    stream.write(BLOCK.pack(len(packed)))
                    stream.write(packed)
            if digest.hexdigest() != row["sha256"]:
                raise ValueError(f"Source resource changed while packing: {row['path']}")
