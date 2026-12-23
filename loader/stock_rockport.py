"""Extract MW prop prototypes from the receiving Rockport master and stream.

Native chunk readers adapted from the World2MW stock toll and fallback compilers.
Only models used for the private Bayview spawners are packed.
"""


from collections import defaultdict
import math
import mmap
import struct

import numpy as np
from mw_attribute_hash import attribute_hash


def chunks(data,start=0,end=None):
    end=len(data) if end is None else end
    while start<end:
        if end-start<8:raise ValueError('Original chunk truncated')
        kind,n=struct.unpack_from('<II',data,start);stop=start+8+n
        if stop>end:raise ValueError('Original chunk exceeds container')
        yield kind,start,start+8,stop
        start=stop


def chunk(tag, data):
    return struct.pack("<II", tag, len(data)) + data


def word(buf, offset):
    return struct.unpack_from("<I", buf, offset)[0]


def aligned(offset, n):
    return (offset + n - 1) & -n


def pad_chunk(data, absolute, boundary):
    padding = (absolute - len(data)) % boundary
    if padding:
        if padding < 8:
            padding += boundary
        data.extend(chunk(0, bytes(padding - 8)))


def native_models(stream, rows, needed, *, skip_ambiguous=False):
    found = {}
    ambiguous = set()
    template = None
    for tag, _, start, end in rows:
        if tag != 0x80134000:
            continue
        for kind, offset, a, b in chunks(stream, start, end):
            if kind == 0x80134001 and template is None:
                template = {k: stream[x:y] for k, _, x, y in chunks(stream, a, b)}
            if kind != 0x80134010:
                continue
            parts = {k: (x, y) for k, _, x, y in chunks(stream, a, b)}
            key = word(stream, aligned(parts[0x134011][0], 16) + 16)
            if key not in needed:
                continue
            if key in ambiguous:
                continue
            x, y = parts[0x134012]
            payload = stream[offset:b]
            if key in found:
                if found[key][1] == payload:
                    continue
                if not skip_ambiguous:
                    raise ValueError("Conflicting MW native model definitions")
                del found[key]
                ambiguous.add(key)
                continue
            found[key] = (offset, payload, {h for h, _ in struct.iter_unpack("<II", stream[x:y])})
    return found, template


def write_native_models(found, template, name):
    info = bytearray(template[0x134002])
    struct.pack_into("<I", info, 12, len(found))
    info[16:72] = name.ljust(56, b"\0")
    info[72:104] = b"ZL World Editor".ljust(32, b"\0")
    header = chunk(0x134002, info) + chunk(0x134003, b"".join(struct.pack("<II", key, 0) for key in sorted(found)))
    bank = bytearray(bytes(8) + chunk(0x80134001, header + chunk(0x134004, b"")))
    for key in sorted(found):
        offset, payload, _ = found[key]
        pad_chunk(bank, offset, 128)
        bank.extend(payload)
    return chunk(0x80134000, bank[8:])


def stock_templates(stream, chunks_in_stream):
    spawners = []
    scenery = defaultdict(list)
    for kind, _, start, end in chunks_in_stream:
        if kind == 0x34027:
            section, _, count = struct.unpack_from("<HHI", stream, start + 16)
            if end - start != 24 + count * 64:
                raise ValueError("MW prop spawner stride")
            spawners.extend((section, stream[at:at + 64]) for at in range(start + 24, end, 64)
                            if word(stream, at + 40))
        elif kind == 0x80034100:
            parts = {tag: (a, b) for tag, _, a, b in chunks(stream, start, end)}
            if not {0x34101, 0x34102, 0x34103, 0x34106} <= parts.keys():
                continue
            section = word(stream, parts[0x34101][0] + 12)
            infos, info_end = parts[0x34102]
            begin, end = parts[0x34103]
            begin = aligned(begin, 16)
            a, b = parts[0x34106]
            for guid, index in struct.iter_unpack("<HH", stream[a:b]):
                at = begin + index * 64
                if at + 64 > end:
                    continue
                info = infos + struct.unpack_from("<h", stream, at + 62)[0] * 72
                if not infos <= info <= info_end - 72:
                    continue
                scenery[section, guid].append((struct.unpack_from("<3f", stream, at + 32),
                                                word(stream, info + 24), word(stream, info + 64)))
    templates = defaultdict(dict)
    for section, record in spawners:
        guid = struct.unpack_from("<H", record, 44)[0]
        x, y, z = struct.unpack_from("<3f", record, 16)
        matches = {(model, tree) for pos, model, tree in scenery[section, guid]
                   if model and math.dist(pos, (z, -x, y)) < 0.04}
        if len(matches) == 1:
            model, tree = matches.pop()
            triple = struct.unpack_from("<3I", record, 32)
            templates[(*triple, model)].setdefault(tree, record)
    return templates


def stock_definitions(master):
    trees = {}
    convex = set()
    for tag, _, start, end in chunks(master):
        if tag == 0x8003410B:
            for kind, _, a, b in chunks(master, start, end):
                if kind == 0x3410C:
                    root, count = struct.unpack_from("<II", master, a)
                    if not 1 <= count <= 32 or b - a != 8 + count * 16:
                        raise ValueError("MW original prop hierarchy stride")
                    trees[root] = master[a:b]
        if tag == 0x8003B900:
            convex.update(word(master, aligned(a, 16))
                          for kind, _, a, _ in chunks(master, start, end) if kind == 0x3B901)
    return trees, convex


def tree_models(tree):
    return {word(tree, 0), *(word(tree, 12 + i * 16) for i in range(word(tree, 4)))}
# The shape is selected from a local MW spawner with the named native
# attribute. Both the target bounds and UG2 mass/inertia enter native_pose.
FAMILIES = {
    'signpost': ('traffic_sign', 'parking_mtr', 'lightwoodenpost'),
    'ironpole': ('parking_mtr', 'traffic_sign'),
    'bumper': ('bumper', 'sawhorse'), 'crsh_barrel': ('crsh_barrel', 'oil_drum'),
    'garbg_can': ('garbg_can',), 'table': ('table', 'pic_table'),
    'bench': ('bench',), 'sawhorse': ('sawhorse',), 'chair': ('chair', 'lwn_chr'),
    'metal_gate': ('metal_gate', 'chlink_fnc'), 'chlink_fnc': ('chlink_fnc', 'metal_gate'),
}


def stock_catalog(layout):
    master = layout.read_bytes()
    trees, hull_keys = stock_definitions(master)
    hulls = {}
    for tag, _, a, b in chunks(master):
        if tag == 0x8003b900:
            for sub, _, start, end in chunks(master, a, b):
                if sub == 0x3b901:
                    start = aligned(start, 16)
                    hulls[word(master, start)] = tuple(
                        np.asarray(struct.unpack_from('<3h', master, start+off))*.001 for off in (32,40))
    params = {attribute_hash(name): name for names in FAMILIES.values() for name in names}
    with layout.with_name('STREAML2RA.BUN').open('rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as stream:
        rows = list(chunks(stream))
        candidates = []
        for (asset, secondary, param, model), options in sorted(stock_templates(stream, rows).items()):
            if param not in params or len(options)!=1 or asset not in hulls or secondary and secondary not in hull_keys:
                continue
            key, record = next(iter(options.items()))
            tree = trees.get(key or model)
            if not tree and not key:
                tree = struct.pack('<6I',model,1,0x9756DF79,model,0,0xff00)
            if tree and word(tree,0)==model and min(hulls[asset][0])>0:
                candidates.append((asset,params[param],model,tree,record))
        needed = {key for _,_,_,tree,_ in candidates for key in tree_models(tree)}
        geom, header = native_models(stream, rows, needed, skip_ambiguous=True)
    groups = defaultdict(list)
    for row in candidates:
        if tree_models(row[3]) <= geom.keys():
            groups[row[1]].append(row)
    prototypes = {}
    bank = {}
    for family, choices in FAMILIES.items():
        chosen = next((groups[n] for n in choices if groups[n]), None)
        if not chosen:
            raise ValueError('No stock MW prop template for '+family)
        options = []
        for asset, name, model, tree, record in chosen:
            if asset not in prototypes:
                prototypes[asset] = (len(prototypes),name,tree,record)
            idx, parent, used_tree, _ = prototypes[asset]
            if parent != name or used_tree != tree:
                continue
            origin, data, _ = geom[model]
            descriptor = next(a for tag,_,a,b in chunks(data,8) if tag==0x134011)
            base = aligned(origin+descriptor,16)-origin
            lo, hi = [np.array(struct.unpack_from('<3f',data,base+n)) for n in (32,48)]
            options.append((idx,lo,hi,name,*hulls[asset]))
        if not options:
            raise ValueError('Ambiguous MW prototype for '+family)
        bank[family] = options
    def table(magic, rows):
        return struct.pack('<II',magic,len(prototypes))+b''.join(rows)
    used = {key for _,_,tree,_ in prototypes.values() for key in tree_models(tree)}
    assets = {
        (61,'native/prop-models'): write_native_models({k:geom[k] for k in used},header,b'ZL_BAYVIEW_PROTOTYPES'),
        (61,'native/prop-hierarchies'): table(0x31485057,(struct.pack('<II',a,len(t))+t for a,(_,_,t,_) in prototypes.items())),
        (61,'native/prop-parameters'): table(0x32505057,(struct.pack('<I64s',a,n.encode()) for a,(_,n,_,_) in prototypes.items())),
        (61,'native/prop-placements'): table(0x31504d57,(bytes(28)+rec[28:] for _,_,_,rec in prototypes.values())),
    }
    return bank, assets
