"""Reconstruct UC road layers and mixed-use alpha draws on unedited ZL pages."""
from collections import Counter, defaultdict
from hashlib import sha256
import json
from pathlib import Path
import struct

import numpy as np

if __package__:
    from .undercover_texture_bake import LAYERS
else:
    from undercover_texture_bake import LAYERS


def _load(path):
    return json.loads(path.read_bytes())


def _native_uv(mesh, selected):
    """Read only selected native batches. Preserve per-layer identity."""
    data = mesh.read_bytes()
    at = 4
    for _ in range(struct.unpack_from("<I", data)[0]):
        flags, texture, vertices, count = struct.unpack_from("<4I", data, at)
        at += 16 + (36 if flags >> 31 else 0)
        stride = 7 if flags >> 31 else 5
        end = at + vertices * stride * 4
        batch = LAYERS[flags & 255], texture
        if batch in selected:
            points = np.frombuffer(data, "<f4", vertices * stride, at).reshape(-1, stride)
            indices = np.frombuffer(data, "<u4", count, end).reshape(-1, 3)
            yield batch, points[indices, 3:5]
        at = end + count * 4
    if at != len(data):
        raise ValueError(f"Inconsistent native mesh length {mesh}")


class LayerBakes:
    """Match UV-verified draw ranges. Keep base, paint, and mixed masks distinct.

    aliases maps native hash -> packed alias. assets is populated lazily with
    alias -> (native .texture bytes, W2C metadata, (usage, blend, flags, tile)).
    """

    def __init__(self, sidecar_json, native_root, baked_manifest, aliases, occupied):
        sidecar_json, native_root, baked_manifest = map(Path, (sidecar_json, native_root, baked_manifest))
        native = _load(native_root / "world.json")
        sidecar, baked = _load(sidecar_json), _load(baked_manifest)
        if (sidecar["schema"] != 1 or baked["schema"] != 1 or sidecar["sourceGame"] != "undercover"
                or native["sourceHashes"] != baked["sourceHashes"]):
            raise ValueError("UC extraction and layer recipes differ")
        self.uv = np.memmap(sidecar_json.parent / sidecar["uvFile"], mode="r", dtype="<f4").reshape(-1, 3, 7)
        self.root = sidecar_json.parent
        self.baked = baked_manifest.parent
        self.pages = {int(p["id"]): native_root / p["file"] for p in native["pages"]}
        self.aliases = dict(aliases)
        self.occupied = occupied if isinstance(occupied, set) else set(occupied)
        self.occupied.update(self.aliases.values())
        self.assets, self._assigned = {}, {}
        self.counts = Counter()
        self.paint = {(r["texture"], r["mask"]): r for r in baked["paint"]}
        # A solid white mask is opaque. Keep its original batch together so a
        # terrain pass can resolve any adjoining multi-UV pieces independently.
        self.variants = {(r["texture"], r["mask"], r["kind"]): r for r in baked["variants"]
                         if r["alphaRange"] != [255, 255]}
        self.bindings = {}
        self.source_sections = set()
        for row in sidecar["modelMaterials"]:
            if (row["kind"] != "road" and
                    (row["texture"], row["mask"], row["kind"]) not in self.variants):
                continue
            key = row["model"], row["texture"], row["faces"]
            if key in self.bindings:
                raise ValueError(f"Ambiguous UC binding {key}")
            self.bindings[key] = row
        self._plans = {}
        for section, mesh in self.pages.items():
            groups = defaultdict(list)
            for run in _load(mesh.with_suffix(".models.json")):
                batch = run["Layer"], run["Texture"]
                binding = self.bindings.get((run["Model"], run["Texture"], run["Faces"]))
                groups[batch].append((run["FirstFace"], run["Faces"], binding))
            selected = {batch: runs for batch, runs in groups.items() if any(b for _, _, b in runs)}
            if selected:
                self.source_sections.add(section)
                self._plans[section] = selected

    def _asset(self, source, name, recipe=None):
        mask, kind = (recipe["mask"], recipe["kind"]) if recipe else (0, "base")
        identity = (source, mask, kind)
        if identity in self._assigned:
            return self._assigned[identity]
        if recipe:
            data = (self.baked / recipe["file"]).read_bytes()
            if sha256(data).hexdigest() != recipe["sha256"]:
                raise ValueError(f"Changed bake for {name}")
            state = recipe["usage"], recipe["blend"], 3, 0 if name.startswith("SGN_NAV") else 3
        else:
            data = (self.root / "textures" / f"{source}.texture").read_bytes()
            state = 0, 0, 3, 3
        seed = b"ZL/UC/layer/" + kind.encode() + struct.pack("<II", source, mask) + sha256(data).digest()
        for salt in range(65536):
            key = int.from_bytes(sha256(seed + struct.pack("<I", salt)).digest()[:4], "little")
            if key and key not in self.occupied:
                break
        else:
            raise ValueError("No free UC texture id")
        self.occupied.add(key)
        self._assigned[identity] = key
        meta = dict(sourceTextureHash=f"{key:08x}", variant=False, source={"texture": {"Name": name}},
                    ucLayerBake=dict(source=source, mask=mask, kind=kind))
        self.assets[key] = data, meta, state
        return key

    def _apply_run(self, row, piece, binding):
        original, owner, order, lights, _ = row
        unchanged = (original, owner, order, lights, piece)
        if not binding:
            return [unchanged]
        source, mask = binding["texture"], binding["mask"]
        if binding["kind"] != "road":
            recipe = self.variants[source, mask, binding["kind"]]
            alias = self._asset(source, binding["name"], recipe)
            self.counts["variantRuns"] += 1
            self.counts["variantFaces"] += len(piece)
            return [(alias, owner, int(recipe["blend"] != 0), lights, piece)]
        # The sidecar records the two UVs per triangle corner before placement.
        # Match the original UV sequence exactly, including mirrored instances.
        start, rem = divmod(binding["uvOffset"], 3 * 7 * 4)
        channel = binding["nativeUv"]
        if rem or start < 0 or channel not in (0, 1):
            raise ValueError("Invalid UC UV channel")
        values = self.uv[start:start+len(piece), :, 3:7]
        if not np.array_equal(values[:, :, channel*2:channel*2+2], piece["uv"]):
            values = values[:, [0, 2, 1]]
            if not np.array_equal(values[:, :, channel*2:channel*2+2], piece["uv"]):
                self.counts["roadUvMismatchRuns"] += 1
                return [unchanged]
        if not np.isfinite(values).all():
            raise ValueError("Non-finite UC UV data")
        recipe = self.paint.get((source, mask))
        if mask and not recipe:
            self.counts["missingPaintRuns"] += 1
            return [unchanged]
        base_id = binding["slots"][1]
        if not mask and source == base_id and channel == 1:
            self.counts["unchangedBaseRuns"] += 1
            return [unchanged]
        # Force a dedicated opaque state even when the asphalt atlas is also
        # used for translucent dirt decals or mixed masks elsewhere.
        base = self._asset(base_id, binding["names"][1])
        asphalt = piece.copy()
        asphalt["uv"] = values[:, :, 2:4]
        result = [(base, owner, 0, lights, asphalt)]
        self.counts["roadBaseRuns"] += 1
        self.counts["roadBaseFaces"] += len(piece)
        if recipe:
            paint = self._asset(source, binding["name"], recipe)
            overlay = piece.copy()
            overlay["uv"] = values[:, :, :2]
            overlay["p"][:, :, 2] += np.float32(.008)
            result.append((paint, owner, 1, lights, overlay))
            self.counts["roadPaintRuns"] += 1
            self.counts["roadPaintFaces"] += len(piece)
        return result

    def apply(self, source_section, rows):
        """Return a new draw list. Edits, clipping or ambiguous ranges are skipped."""
        selected = self._plans.get(source_section)
        if not selected:
            return rows
        by_alias = defaultdict(list)
        for i, row in enumerate(rows):
            by_alias[row[0]].append(i)
        replacements = {}
        for batch, uv in _native_uv(self.pages[source_section], selected):
            alias = self.aliases.get(batch[1])
            candidates = [i for i in by_alias[alias] if i not in replacements and
                          len(rows[i][4]) == len(uv) and np.array_equal(rows[i][4]["uv"], uv)]
            if len(candidates) != 1:
                self.counts["unmatchedBatches"] += 1
                continue
            idx = candidates[0]
            row, result, at = rows[idx], [], 0
            for start, count, binding in selected[batch]:
                if start != at or at + count > len(uv):
                    raise ValueError("Non-contiguous UC batch runs")
                result.extend(self._apply_run(row, row[4][start:start+count], binding))
                at += count
            if at != len(uv):
                raise ValueError("Incomplete UC batch runs")
            # Collapse only consecutive records with identical render state.
            grouped, parts = [], []
            for piece in result:
                head = piece[:4]
                if not grouped or grouped[-1] != head:
                    grouped.append(head)
                    parts.append([])
                parts[-1].append(piece[4])
            replacements[idx] = [(*h, p[0] if len(p) == 1 else np.concatenate(p))
                                 for h, p in zip(grouped, parts)]
        return [item for i, row in enumerate(rows) for item in replacements.get(i, [row])]
