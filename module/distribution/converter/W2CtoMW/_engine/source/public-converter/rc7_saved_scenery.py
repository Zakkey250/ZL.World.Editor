"""Replay saved editor selections against locally compiled scenery pages."""

from contextlib import closing
from hashlib import sha256
import json
import os
from pathlib import Path
import struct
import subprocess
import zlib

from bundle import Reader, Writer, canonical


UNITED_RECIPE = Path(__file__).with_name("rc7-united-scenery.json.z")


def united_recipe():
    return json.loads(zlib.decompress(UNITED_RECIPE.read_bytes()))


def source_page_identity(page):
    """Fingerprint the packed page independently of its material table binding."""
    if page[:8] != b"W2GPAGE2" or len(page) < 256:
        raise ValueError("Invalid generated scenery page")
    header = bytearray(page[:256])
    header[168:200] = bytes(32)
    struct.pack_into("<I", header, 200, 0)
    checksum = sha256(header)
    checksum.update(memoryview(page)[256:])
    return checksum.hexdigest()


def bake_saved_scenery(world, owner, recipe, work, *, baker, repacker):
    expected = recipe["sourcePages"]
    edits = work / "editor-edits.json"
    edits.write_bytes(canonical(recipe["edits"]))
    sections = []
    with closing(Reader(world)) as source:
        source_index = sha256(source.index).hexdigest()
        for row in recipe["pages"]:
            number = row["section"]
            page = source.read(21, f"section/{number}")
            if source_page_identity(page) != expected[str(number)]:
                raise ValueError(f"Saved {owner} edits do not match the locally compiled section {number}")
            fingerprint = sha256(page).hexdigest()
            sections.append({**row, "source": owner, "original": fingerprint, "input": fingerprint})
    plan = work / "bake-plan.json"
    plan.write_bytes(canonical({
        "world": recipe["edits"]["world"], "edits": str(edits), "editSha": sha256(edits.read_bytes()).hexdigest(),
        "sources": [{"name": owner, "path": str(world), "index": source_index}],
        "sections": sections, "repacker": str(repacker),
    }))
    output = work / "baked"
    result = subprocess.run([os.fspath(baker), str(plan), str(output)], capture_output=True,
                            text=True, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if result.returncode:
        raise ValueError(f"{owner}の編集済みメッシュを再構築できませんでした。 {result.stderr.strip()}")
    rows = json.loads((output / "geometry.json").read_bytes())
    if {entry["section"] for entry in rows} != {row["section"] for row in sections}:
        raise ValueError("The rebuilt scenery inventory differs from the saved editor selection")
    return output


def page_metadata(page, original, expected, bank):
    section, clusters, vertices, indices, draws, shadows = struct.unpack_from("<6I", page, 16)
    if (page[:8] != b"W2GPAGE2" or len(page) != struct.unpack_from("<Q", page, 104)[0]
            or section != expected["section"] or indices != 3 * expected["triangles"]
            or draws != expected["draws"] or page[168:200].hex() != bank):
        raise ValueError("Edited page header differs from the bake receipt or material bank")
    decoded = unique = compressed = cluster_size = 0
    for index in range(clusters):
        offset = 256 + index * 128
        decoded += struct.unpack_from("<Q", page, offset + 16)[0]
        unique += struct.unpack_from("<I", page, offset + 24)[0]
        compressed += struct.unpack_from("<I", page, offset + 36)[0] == 1
        cluster_size = max(cluster_size, struct.unpack_from("<I", page, offset + 48)[0])
    header = bytearray(page[:256])
    crc, = struct.unpack_from("<I", header, 200)
    struct.pack_into("<I", header, 200, 0)
    if zlib.crc32(header) != crc:
        raise ValueError("Edited page checksum differs")
    return {**original, "sha256": sha256(page).hexdigest(), "bounds": list(struct.unpack_from("<6f", page, 112)),
            "clusters": clusters, "sourceMeshCount": draws, "sourceMeshes": draws,
            "sourceVertexCount": vertices, "sourceVertices": vertices, "sourceIndexCount": indices,
            "sourceIndices": indices, "sourceShadowIndices": shadows, "storedBytes": len(page),
            "decodedBytes": decoded, "uniqueClusterVertices": unique, "lz4Clusters": compressed,
            "maximumClusterTotalBytes": cluster_size, "originalSourceBakedDirectly": False,
            "sourceMaterialBankSha256": bank,
            "savedOriginalPageSha256": original.get("savedOriginalPageSha256", expected["original"])}


def write_edited_world(source, baked, target, recipe_identity, *, definition_changes=None, replacements=None,
                       additions=None, omissions=(), drop_definition=()):
    """Carry the local materials and textures through to the edited world."""
    receipt = json.loads((baked / "geometry.json").read_bytes()) if baked is not None else []
    pending = {f"section/{row['section']}": row for row in receipt}
    replacements = dict(replacements or {})
    symbols = json.loads((source / "L5RA.symbols.json").read_bytes())
    provenance = {**symbols["sourceManifest"], "savedWorldRecipeSha256": recipe_identity}
    with closing(Reader(source)) as local:
        definition = json.loads(local.read(1, "world-definition"))
        definition.update(definition_changes or {})
        for key in drop_definition:
            definition.pop(key, None)
        bank = sha256(local.read(11, "effective-materials")).hexdigest()
        compiler = sha256(canonical([symbols["compilerFingerprint"], recipe_identity])).hexdigest()
        expected = {}
        writer = Writer(target, provenance, compiler, definition)
        try:
            for identity, row in local.assets.items():
                meta = row["metadata"]
                kind, key = row["kind"], meta["sourceKey"]
                count = row["count"]
                if (kind, key) in omissions:
                    continue
                if (kind, key) == (1, "world-definition") and (definition_changes or drop_definition):
                    payload = canonical(definition)
                elif (kind, key) in replacements:
                    payload = replacements.pop((kind, key))
                    if (kind, key) == (60, "collision"):
                        magic, version, count, nodes, surfaces = struct.unpack_from("<5I", payload)
                        if (magic, version) != (0x31434D57, 1) or len(payload) != 20 + count * 44 + nodes * 32 + surfaces * 80:
                            raise ValueError("Rebuilt native collision has an invalid extent")
                        meta = {**meta, "triangleCount": count, "nodeCount": nodes, "surfaceCount": surfaces}
                elif kind == 21 and key in pending:
                    edit = pending.pop(key)
                    payload = (baked / f"section-{edit['section']}.w2p").read_bytes()
                    if edit["original"] != row["sha"].hex() or edit["sha256"] != sha256(payload).hexdigest():
                        raise ValueError(f"Baked scenery provenance differs for {key}")
                    meta = page_metadata(payload, meta, edit, bank)
                    count = meta["clusters"]
                else:
                    payload = local.read_id(identity)
                dependencies = [(role, dependency, local.assets[asset]["metadata"]["sourceKey"])
                                for role, dependency, asset in row["deps"]]
                writer.add(kind, key, payload, meta, role=local.blocks[row["first"]][4] if row["blocks"] else 3,
                           count=count, stride=row["stride"], dependencies=dependencies)
                expected[kind, key] = sha256(payload).hexdigest()
            for (kind, key), payload in (additions or {}).items():
                if (kind, key) in expected:
                    raise ValueError(f"The local world already contains {key}")
                writer.add(kind, key, payload, role=3)
                expected[kind, key] = sha256(payload).hexdigest()
            if pending or replacements:
                raise ValueError("Some edited assets have no locally compiled source")
            build = writer.finish()["buildId"]
        finally:
            writer.close()
    with closing(Reader(target)) as rebuilt:
        actual = {(row["kind"], row["metadata"]["sourceKey"]): sha256(rebuilt.read_id(key)).hexdigest()
                  for key, row in rebuilt.assets.items()}
        if actual != expected or rebuilt.build.hex() != build:
            raise ValueError("Rebuilt scenery readback differs")
        return {"buildId": build, "indexSha256": sha256(rebuilt.index).hexdigest()}
