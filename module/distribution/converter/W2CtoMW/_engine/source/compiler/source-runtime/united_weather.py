"""Convert the selected World United track's shelter zones into MW weather records."""

import hashlib
import struct

from environment_compile import weather


def weather_records(master):
    with master.open("rb") as handle:
        original = handle.read(16 * 1024**2 + 1)
    if not 0 < len(original) <= 16 * 1024**2:
        raise ValueError("Unexpected World United track master size")
    zones = weather(original)
    if not 0 < len(zones) < 10000:
        raise ValueError("Unexpected World United shelter count")
    payload = bytearray(struct.pack("<III", 0x315A4D57, 1, len(zones)))
    for zone in zones:
        points = zone["polygon"]
        payload += struct.pack("<IIf", zone["type"], len(points), zone["elevation"])
        payload += b"".join(struct.pack("<ff", *point) for point in points)
    return bytes(payload), hashlib.sha256(original).hexdigest()
