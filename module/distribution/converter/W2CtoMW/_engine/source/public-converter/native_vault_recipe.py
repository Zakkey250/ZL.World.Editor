"""Reconstruct a locally merged MW attribute bank from its verified original."""

from hashlib import sha256


MAX_BANK_BYTES = 16 * 1024**2
MATCH_BYTES = 16


def fingerprint(data):
    return sha256(data).hexdigest()


def build_recipe(original, merged):
    if not 0 < len(original) <= MAX_BANK_BYTES or not 0 < len(merged) <= MAX_BANK_BYTES:
        raise ValueError("Invalid native attribute bank size")
    matches = {}
    for offset in range(0, len(original) - MATCH_BYTES + 1, 4):
        candidates = matches.setdefault(original[offset:offset + MATCH_BYTES], [])
        if len(candidates) < 16:
            candidates.append(offset)
    steps = []
    position = 0
    literal_start = 0
    while position + MATCH_BYTES <= len(merged):
        candidates = matches.get(merged[position:position + MATCH_BYTES], [])
        best = (0, 0)
        for offset in candidates:
            length = MATCH_BYTES
            maximum = min(len(original) - offset, len(merged) - position)
            while length + 32 <= maximum and original[offset + length:offset + length + 32] == merged[
                position + length:position + length + 32
            ]:
                length += 32
            while length < maximum and original[offset + length] == merged[position + length]:
                length += 1
            if length > best[0]:
                best = length, offset
        length, offset = best
        if not length:
            position += 1
            continue
        if literal_start < position:
            steps.append(merged[literal_start:position].hex())
        steps.append([offset, length])
        position += length
        literal_start = position
    if literal_start < len(merged):
        steps.append(merged[literal_start:].hex())
    return {"schema": 1, "originalSha256": fingerprint(original), "mergedSha256": fingerprint(merged),
            "mergedBytes": len(merged), "steps": steps}


def replay_recipe(original, recipe):
    size = recipe["mergedBytes"]
    if recipe["schema"] != 1 or type(size) is not int or not 0 < size <= MAX_BANK_BYTES:
        raise ValueError("Invalid native attribute recipe size or schema")
    if not 0 < len(original) <= MAX_BANK_BYTES or fingerprint(original) != recipe["originalSha256"]:
        raise ValueError("The selected MW attribute bank differs from this Carbon recipe")
    output = bytearray()
    for step in recipe["steps"]:
        remaining = size - len(output)
        if isinstance(step, str):
            if not step or len(step) % 2 or len(step) > 2 * remaining:
                raise ValueError("Invalid native attribute literal")
            output.extend(bytes.fromhex(step))
        elif isinstance(step, list) and len(step) == 2:
            offset, length = step
            if (type(offset) is not int or type(length) is not int or offset < 0
                    or not 0 < length <= remaining or offset + length > len(original)):
                raise ValueError("Invalid native attribute source range")
            output.extend(original[offset:offset + length])
        else:
            raise ValueError("Unknown native attribute operation")
    if len(output) != size or fingerprint(output) != recipe["mergedSha256"]:
        raise ValueError("The regenerated attribute bank failed its checksum")
    return bytes(output)
