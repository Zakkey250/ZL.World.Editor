"""Append native MW smackable collections to the selected W2C generation's VPAK."""
import struct

from mw_attribute_hash import attribute_hash


def align(data, n=16):
    data.extend(bytes(-len(data) % n))


def chunk(tag, payload):
    result = bytearray(tag + bytes(4)) + payload
    align(result)
    struct.pack_into("<I", result, 4, len(result))
    return result


def append_profiles(pack, profiles):
    if pack[:4] != b"VPAK" or struct.unpack_from("<I", pack, 4)[0] != 1:
        raise ValueError("Unsupported MW attribute bank")
    bs, vs, bo, vo = struct.unpack_from("<4I", pack, 20)
    bank = bytearray(pack[bo:bo+bs])
    vlt = pack[vo:vo+vs]
    offsets = {}
    p = 0
    while p < len(vlt):
        tag, length = struct.unpack_from("<4sI", vlt, p)
        if length < 8 or p+length > len(vlt) or tag in offsets:
            raise ValueError("Invalid MW VLT chunk extent")
        offsets[tag] = p
        p += length
    directory_tags=list(offsets)
    if ([tag for tag in directory_tags if tag in (b"NtaD",b"NpxE",b"NrtP")] !=
        [b"NtaD",b"NpxE",b"NrtP"] or directory_tags[directory_tags.index(b"NtaD"):] not in
        ([b"NtaD",b"NpxE",b"NrtP"],[b"NtaD",b"NpxE",b"NrtP",b"CdnE"])):
        raise ValueError("Unsupported MW VLT directory")
    data, exports, pointers = (offsets[k] for k in (b"NtaD", b"NpxE", b"NrtP"))
    count, = struct.unpack_from("<I", vlt, exports+8)
    directory = bytearray(vlt[exports+12:exports+12+20*count])
    collection = 0x8e112eb7
    smackable = attribute_hash("smackable")
    parents = {}
    for tag, kind, _, size, off in struct.iter_unpack("<5I", directory):
        if kind == collection and size >= 32:
            key, cls = struct.unpack_from("<II", vlt, off)
            if cls == smackable:
                parents[key] = off
    refs = {}
    p = pointers+8
    target = None
    while p+12 <= len(vlt):
        off, op, index, dest = struct.unpack_from("<IHHI", vlt, p)
        if op == 0:
            break
        if op == 2:
            target = index
        elif op == 3 and index == 1:
            refs[target, off] = dest
        p += 12
    else:
        raise ValueError("Missing MW pointer terminator")
    fixups = bytearray(vlt[pointers+8:p])
    records = bytearray(vlt[data+8:exports])
    additions = {0: [], 1: []}
    names = set()
    for name, profile in sorted(profiles.items()):
        key = attribute_hash(name)
        parent = attribute_hash(profile["parent"])
        if key in names or key in parents or parent not in parents:
            raise ValueError(f"Unresolved or duplicate MW prop profile {name}")
        names.add(key)
        # Required fields occupy a fixed 30-byte smackable layout. Keep the
        # parent's sequencer reference and inherit non-overridden optional fields.
        parent_layout = refs[0, parents[parent]+28]
        align(bank, 8)
        layout = len(bank)
        bank.extend(bank[parent_layout:parent_layout+30])
        seq = refs.get((1, parent_layout+12))
        if seq is not None:
            additions[1].append((layout+12, seq))
        additions[1].append((layout+16, len(bank)))
        bank.extend(name.encode("ascii")+b"\0")
        struct.pack_into("<f", bank, layout+20, profile["mass"])
        if "detach" in profile:
            struct.pack_into("<fB", bank, layout+24, profile["detach"], profile["noCarEffect"])
        align(bank, 4)
        moment = len(bank)
        bank.extend(struct.pack("<3f", *profile["moment"]))

        types = [0xa502a824,0xa3f0c234,0x3c16ec5e,0x064bec37,0xd680287d]
        fields = [(attribute_hash("MOMENT"), 0, 4, 0)]
        if "simplify" in profile:
            types.append(0x5763da41)
            fields.extend([(attribute_hash("CAN_SIMPLIFY"),0,5,32),
                           (attribute_hash("AUTO_SIMPLIFY"),0,2,32),
                           (attribute_hash("SimplePhysics"),0,3,32)])
        at = data+8+len(records)
        row = bytearray(struct.pack("<8I",key,smackable,parent,len(fields),0,len(fields),len(types),0))
        row.extend(struct.pack(f"<{len(types)}I",*types))
        additions[0].extend([(at+28,layout),(at+len(row)+4,moment)])
        for field in fields:
            row.extend(struct.pack("<IIHH",*field))
        directory.extend(struct.pack("<5I",attribute_hash("smackable/"+name),collection,0,len(row),at))
        records.extend(row)
    for target, pairs in additions.items():
        fixups.extend(struct.pack("<IHHI",0,2,target,0))
        for off, dest in pairs:
            fixups.extend(struct.pack("<IHHI",off,3,1,dest))
    fixups.extend(bytes(12))
    result_vlt = (vlt[:data] + chunk(b"NtaD",records) +
                  chunk(b"NpxE",struct.pack("<I",count+len(names))+directory) + chunk(b"NrtP",fixups)
                  + vlt[offsets.get(b"CdnE",len(vlt)):])
    output = bytearray(pack[:bo]) + bank
    align(output,128)
    struct.pack_into("<4I",output,20,len(bank),len(result_vlt),bo,len(output))
    return bytes(output+result_vlt)
