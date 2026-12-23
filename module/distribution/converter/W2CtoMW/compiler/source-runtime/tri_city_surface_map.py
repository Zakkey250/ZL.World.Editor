"""UC Havok simsurface collection keys and their native MW counterparts."""
import numpy as np

# Names shared by both games resolve directly. UC-only variants use the MW
# collection with the same physical surface. Keep indices 0/1 for authored decks/rails.
SOURCE = {
    0x650B92E5: ("drypaved", "asphalt"), 0x19DB2F1E: ("asphalt", "asphalt"),
    0x6CA26F9B: ("concrete", "concrete"), 0x121453E7: ("railroad", "railroad"),
    0x32907EE8: ("wetpaved", "wetpaved"), 0x5121E703: ("dirt_shoulder", "dirt"),
    0x3830BABB: ("cobble", "cobble"), 0xBA404853: ("metal", "metal"),
    0xD5895AE5: ("asphalt_damage", "asphalt"), 0x772FB736: ("grass", "grass"),
    0xD929E923: ("dirt", "dirt"), 0x52E42012: ("wood", "wood"),
    0xB5890B2D: ("big_concrete", "concrete"), 0x99DA6531: ("carbody", "carbody"),
    0x067D67E1: ("expansion_joint", "metal"), 0x3010962F: ("mud", "mud"),
    0xC1C577D6: ("gravel", "gravel"), 0x2C0BFAB4: ("big_metal", "metal"),
    0x999ACD78: ("sand", "sand"),
}
UNSPECIFIED = {0, 0x40AFEA0B}  # no key, or literal UC "None"
NATIVE_NAMES = ("asphalt", "concrete", "asphalt_no_leaves", *sorted(
    {name for _, name in SOURCE.values()} - {"asphalt", "concrete"}))


def surface_indices(hashes, walls):
    keys, inverse = np.unique(hashes, return_inverse=True)
    unknown = set(keys.tolist()) - SOURCE.keys() - UNSPECIFIED
    if unknown:
        raise ValueError(f"Unmapped UC simsurface hashes: {sorted(hex(k) for k in unknown)}")
    lookup = [NATIVE_NAMES.index(SOURCE[k][1]) if k in SOURCE else 2 for k in keys]
    indices = np.array(lookup, dtype="<u4")[inverse]
    indices[(indices == 2) & walls] = 1
    return indices
