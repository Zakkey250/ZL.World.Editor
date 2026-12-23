"""Identify the generated pursuit collections without replacing the receiving MW vault."""

from hashlib import sha256
import json
import struct


MAX_BANK = 16 * 1024**2
MAX_ADDITIONS = 4096
COLLECTION = 0x8E112EB7
# The current Sandbox attributes already contain all 274 W2C pursuit records.
# Installation also compares every record before allowing this bank to be reused.
RC7_SANDBOX_ATTRIBUTES = "372d2f0567e07f3c95edd70d4c48119e6fa6e9636c3c3cc49c8a11b0a499a8e9"
RC7_PURSUIT_COLLECTIONS = 274


def collection_records(data):
    if not 128 <= len(data) <= MAX_BANK or data[:12] != struct.pack("<III", 0x4B415056, 1, 64):
        raise ValueError("Unsupported MW attribute bank envelope")
    flags, binary_size, vlt_size, binary, vlt = struct.unpack_from("<5I", data, 16)
    if flags or data[64:67] != b"db\0" or not 128 <= binary <= binary + binary_size <= vlt <= vlt + vlt_size <= len(data):
        raise ValueError("Invalid MW attribute bank extents")
    limit = vlt + vlt_size
    result = {}
    exports = False
    at = vlt
    while at < limit:
        if at + 8 > limit:
            raise ValueError("Invalid MW attribute chunk")
        tag, size = struct.unpack_from("<II", data, at)
        if not 8 <= size <= limit - at:
            raise ValueError("Invalid MW attribute chunk extent")
        if tag == 0x4578704E:
            if exports or size < 12:
                raise ValueError("Invalid MW export directory")
            exports = True
            count, = struct.unpack_from("<I", data, at + 8)
            if not 0 < count < 32768 or count > (size - 12) // 20:
                raise ValueError("Invalid MW export count")
            for _, kind, reserved, length, position in struct.iter_unpack(
                    "<5I", data[at + 12:at + 12 + 20 * count]):
                if kind != COLLECTION:
                    continue
                if reserved or not 32 <= length <= vlt_size - position:
                    raise ValueError("Invalid MW collection extent")
                key, group = struct.unpack_from("<II", data, vlt + position)
                if not key or not group or (group, key) in result:
                    raise ValueError("Duplicate or missing MW collection identity")
                result[group, key] = data[vlt + position:vlt + position + length]
        at += size
    if not exports or not result:
        raise ValueError("Missing MW attribute collections")
    return result


def collections(data):
    return set(collection_records(data))


def export_manifest(original, merged):
    existing, combined = collections(original), collections(merged)
    added = combined - existing
    if not existing <= combined or not 0 < len(added) <= MAX_ADDITIONS:
        raise ValueError("The pursuit bank does not preserve every original collection")
    supported = [RC7_SANDBOX_ATTRIBUTES] if len(added) == RC7_PURSUIT_COLLECTIONS else []
    return {"schema": 1, "mergedSha256": sha256(merged).hexdigest(),
            "collections": sorted(added), "compatibleExisting": supported}


def validate_exports(payload, merged):
    manifest = json.loads(payload)
    if (set(manifest) != {"schema", "mergedSha256", "collections", "compatibleExisting"}
            or manifest["schema"] != 1
            or manifest["mergedSha256"] != sha256(merged).hexdigest()):
        raise ValueError("The additive pursuit manifest differs from the merged bank")
    compatible = manifest["compatibleExisting"]
    if (not isinstance(compatible, list) or len(compatible) > 16 or
            any(not isinstance(key, str) or len(key) != 64 or any(ch not in "0123456789abcdef" for ch in key)
                for key in compatible) or len(set(compatible)) != len(compatible)):
        raise ValueError("Invalid existing pursuit bank identity list")
    rows = manifest["collections"]
    if (not isinstance(rows, list) or not 0 < len(rows) <= MAX_ADDITIONS
            or any(not isinstance(row, list) or len(row) != 2
                   or any(type(value) is not int or not 0 < value <= 0xffffffff for value in row)
                   for row in rows)):
        raise ValueError("Invalid additive pursuit collection inventory")
    additions = set(map(tuple, rows))
    if len(additions) != len(rows) or not additions <= collections(merged):
        raise ValueError("The additive collection inventory differs from the bank")
    return additions, set(compatible)


def verify_receiving_bank(data, merged, additions, compatible):
    live = collection_records(data)
    overlap = additions.intersection(live)
    if overlap:
        generated = collection_records(merged)
        if (overlap != additions or sha256(data).hexdigest() not in compatible or
                any(live[key] != generated[key] for key in overlap)):
            raise ValueError("Receiving MW attributes contain conflicting pursuit collections")
    return bool(overlap)
