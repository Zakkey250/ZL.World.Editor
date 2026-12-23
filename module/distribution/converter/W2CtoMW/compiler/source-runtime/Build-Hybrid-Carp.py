"""Isolated experiment: MW CARP wrapper/grid with the shifted W2C road records.

This deliberately retains MW's CGcn and CGrd to determine whether absence of
CGcn prevents even Rockport traffic from spawning. It is not an accepted port.
"""
from __future__ import annotations

import hashlib
import json
import struct
from pathlib import Path

from calculate_port import chunk, read_graph, walk

ROOT = Path(__file__).resolve().parents[2]
LAB = ROOT / "World2MW/sandbox/Game/TRACKS/L2RA.BUN"
BASE = ROOT / "World2MW/evidence/traffic-before-L2RA.BUN"
W2C_TRIAL_HASH = "C8B9DB38B5620A6C9EAC42408BCEF6EA0303E90209E408DB7606AAD471DE727D"
OUTPUT = ROOT / "World2MW/evidence/traffic-hybrid.json"
REPLACED = ("RNhd", "RNnd", "RNpf", "RNrd", "RNsg")
ORDER = ("CGcn", "CGrd", "RNhd", "RNnd", "RNpf", "RNrd", "RNsg")


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def registry(blob: bytes) -> dict:
    out = {}
    marker = blob.find(b"PRAC", 0, 128)
    for pos in range(marker + 16, marker + 16 + 16 * 128, 16):
        if blob[pos:pos + 4] == b"\xaa" * 4:
            break
        tag = blob[pos:pos + 4][::-1].decode("latin1")
        packed, count, rel = struct.unpack_from("<III", blob, pos + 4)
        if tag in ORDER:
            if packed & 255 != 2:
                raise ValueError(f"unexpected type for {tag}")
            start = pos + rel
            size = packed >> 8
            if start + size > len(blob):
                raise ValueError(f"{tag} exceeds blob")
            out[tag] = dict(pos=pos, count=count, data=blob[start:start + size])
    if set(out) != set(ORDER):
        raise ValueError(f"missing tags {set(ORDER) - set(out)}")
    return out


def align8(buf: bytearray) -> None:
    buf.extend(b"\0" * ((8 - len(buf)) % 16))


def main() -> None:
    base = BASE.read_bytes()
    trial = LAB.read_bytes()
    if sha(trial) != W2C_TRIAL_HASH:
        raise ValueError("lab is not the unmodified W2C-only trial")
    old_blob = chunk(base, 0x3B800)
    new_blob = chunk(trial, 0x3B800)
    old_registry = registry(old_blob)
    source_registry = registry(new_blob) if "CGcn" in new_blob[:256].decode("latin1", "ignore") else None
    # The Carbon source has no CGcn. Read its five common road tags directly.
    source = {}
    marker = new_blob.find(b"PRAC", 0, 128)
    for pos in range(marker + 16, marker + 16 + 16 * 128, 16):
        if new_blob[pos:pos + 4] == b"\xaa" * 4:
            break
        tag = new_blob[pos:pos + 4][::-1].decode("latin1")
        if tag not in REPLACED:
            continue
        packed, count, rel = struct.unpack_from("<III", new_blob, pos + 4)
        start = pos + rel
        size = packed >> 8
        source[tag] = dict(count=count, data=new_blob[start:start + size])
    if set(source) != set(REPLACED):
        raise ValueError("incomplete source road tables")
    blob = bytearray(old_blob[:264])
    report = {}
    for tag in ORDER:
        align8(blob)
        table = source[tag] if tag in source else old_registry[tag]
        pos = old_registry[tag]["pos"]
        start = len(blob)
        data = table["data"]
        blob.extend(data)
        struct.pack_into("<III", blob, pos + 4, (len(data) << 8) | 2,
                         table["count"], start - pos)
        report[tag] = dict(count=table["count"], size=len(data), start=start)
    blob.extend(b"\0" * ((len(old_blob) - len(blob)) % 128))
    if len(blob) % 128 != len(old_blob) % 128:
        raise ValueError("tail alignment not preserved")
    top = list(walk(base))
    targets = [(s, e) for k, s, e in top if k == 0x3B800]
    if len(targets) != 1:
        raise ValueError("multiple graph chunks")
    start, end = targets[0]
    built = base[:start - 8] + struct.pack("<II", 0x3B800, len(blob)) + blob + base[end:]
    read_graph(built)
    if [k for k, _, _ in walk(built)] != [k for k, _, _ in top]:
        raise ValueError("master chunk directory changed")
    for before, after in zip(top, walk(built)):
        if before[0] != 0x3B800 and base[before[1]:before[2]] != built[after[1]:after[2]]:
            raise ValueError("unrelated chunk changed")
    LAB.write_bytes(built)
    OUTPUT.write_text(json.dumps(dict(mode="hybrid compatibility test only",
                                      sha256=sha(built), entries=report), indent=2) + "\n")
    print(OUTPUT.read_text())


if __name__ == "__main__":
    main()
