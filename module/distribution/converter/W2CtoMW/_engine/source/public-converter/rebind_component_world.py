"""Bind an independently converted city bank to the newly generated W2C world."""

import argparse
from contextlib import closing
from hashlib import sha256
import json
from pathlib import Path
import shutil
import struct
from tempfile import TemporaryDirectory

from build_world import Reader, Writer, canonical, file_digest
from bundle import compiler_source_digest


def material_ids(bank):
    if len(bank) < 128 or bank[:8] != b"W2MATB1\0":
        raise ValueError("Invalid effective material bank")
    version, count, animation_count, stride = struct.unpack_from("<4I", bank, 8)
    end = 128 + count * stride
    if version != 1 or stride != 88 or count >= 100_000 or animation_count >= 10_000 or end > len(bank):
        raise ValueError("Invalid effective material extent")
    materials = {struct.unpack_from("<I", bank, offset)[0] for offset in range(128, end, stride)}
    if len(materials) != count:
        raise ValueError("Duplicate effective materials")
    frames = set()
    for _ in range(animation_count):
        if len(bank) - end < 12:
            raise ValueError("Truncated material animation")
        fps, base, n = struct.unpack_from("<3I", bank, end)
        end += 12
        if not (1 <= fps <= 255 and base <= 1 and 1 <= n <= 255 and end + n * 4 <= len(bank)):
            raise ValueError("Invalid effective material animation")
        frames.update(struct.unpack_from(f"<{n}I", bank, end))
        end += n * 4
    if end != len(bank):
        raise ValueError("Unexpected trailing material data")
    return materials, frames


def check_city_namespace(city, base):
    """Mirror the runtime's section, material, and animation checks before writing a world."""
    def published(reader):
        sections, textures = [], []
        for asset in reader.assets.values():
            details = asset["metadata"]
            if asset["kind"] == 21:
                sections.append(details["sourceSection"])
            if asset["kind"] == 32 and not details.get("variant", False):
                textures.append(int(details["sourceTextureHash"], 16))
        if not sections or not textures or len(sections) != len(set(sections)) or len(textures) != len(set(textures)):
            raise ValueError("Missing or duplicate native page/texture identities")
        return set(sections), set(textures)

    base_sections, base_textures = published(base)
    city_sections, city_textures = published(city)
    if city_sections & base_sections or not all(32768 <= section <= 65535 for section in city_sections):
        raise ValueError("Tri-City Bay section collision or range")
    base_materials, _ = material_ids(base.read(11, "effective-materials"))
    city_materials, city_frames = material_ids(city.read(11, "effective-materials"))
    gaps = json.loads(base.read(99, "audit/original-unavailable-runtime-textures")) if base.contains(
        99, "audit/original-unavailable-runtime-textures") else []
    unavailable = {int(row["hash"], 16) for row in gaps}
    if (city_textures & (base_textures | base_materials | unavailable)
            or not city_frames <= city_materials <= city_textures or 0 in city_materials):
        raise ValueError("Tri-City Bay material, texture or animation closure differs from the runtime")
    return {"pages": len(city_sections), "textures": len(city_textures), "materialKeys": len(city_materials),
            "animationFrames": len(city_frames)}


def rebind_city(city_world, base_world, output, *, embedded_bridge=False):
    """Preserve all component payloads except the world definition."""
    if output.exists() or not output.parent.is_dir():
        raise ValueError("Choose a new city output directory")
    with closing(Reader(city_world)) as city, closing(Reader(base_world)) as base:
        symbols = json.loads((city_world / "L5RA.symbols.json").read_bytes())
        metadata = json.loads(city.read(1, "world-definition"))
        if metadata != symbols["worldDefinition"] or metadata["runtime"] != "TriCityBay" or metadata["world"] != "L8R_MW2":
            raise ValueError("City bank world definition differs")
        base_definition = json.loads(base.read(1, "world-definition"))
        if base_definition["runtime"] != "W2CMWPublic":
            raise ValueError("The destination is not a standalone W2C world")
        if embedded_bridge:
            bridge = metadata.pop("bridgeConnector")
            evidence = json.loads(city.read(99, "audit/bridge-route"))
            if (bridge["collision"] is not True or bridge["length"] != evidence["length"]
                    or not city.contains(21, f"section/{bridge['section']}")):
                raise ValueError("The integrated city bridge has no packed geometry or matching route")
            metadata["embeddedBridge"] = bridge
        check_city_namespace(city, base)
        stream_bytes = sum((city_world / name).stat().st_size for name in ("STREAML5RA.w2d", "L5RA.w2m"))
        if shutil.disk_usage(output.parent).free < 50 * 1024**3 + stream_bytes + 64 * 1024**2:
            raise ValueError("Insufficient space for city binding and 50 GiB reserve")

        metadata["baseBuildId"] = base.build.hex()
        compiler = sha256(canonical({"original": symbols["compilerFingerprint"],
                                     "rebind": compiler_source_digest(Path(__file__))})).hexdigest()
        with TemporaryDirectory(dir=output.parent, prefix=".bind-city-") as folder:
            pending = Path(folder) / "World"
            writer = Writer(pending, symbols["sourceManifest"], compiler, metadata)
            try:
                for identity, asset in city.assets.items():
                    details = asset["metadata"]
                    key = details["sourceKey"]
                    role = city.blocks[asset["first"]][4] if asset["blocks"] else 3
                    dependencies = [(role, kind, city.assets[target]["metadata"]["sourceKey"])
                                    for role, kind, target in asset["deps"]]
                    payload = canonical(metadata) if key == "world-definition" else city.read_id(identity)
                    writer.add(asset["kind"], key, payload, details, role=role, count=asset["count"],
                               stride=asset["stride"], dependencies=dependencies)
                build = writer.finish()["buildId"]
            finally:
                writer.close()
            with closing(Reader(pending)) as result:
                if result.assets.keys() != city.assets.keys() or result.build.hex() != build:
                    raise ValueError("City binding changed asset identities")
                for identity, asset in result.assets.items():
                    if asset["metadata"]["sourceKey"] != "world-definition" and asset["sha"] != city.assets[identity]["sha"]:
                        raise ValueError("City binding changed converted data")
                    result.read_id(identity)
                if json.loads(result.read(1, "world-definition")) != metadata:
                    raise ValueError("City descriptor did not bind to the new W2C generation")
            pending.rename(output)
    return {"schema": 1, "baseBuildId": metadata["baseBuildId"], "buildId": build,
            "indexSha256": file_digest(output / "L5RA.w2i").lower()}


def build_connected_component(converted, base_world, output):
    """Stage a private converter-produced city, native roads and its appearance together."""
    if output.exists() or not output.parent.is_dir():
        raise ValueError("Choose a new connected component directory")
    mount = json.loads((converted / "mount.json").read_bytes())
    for name, key in (("World/L5RA.w2i", "indexSha256"), ("appearance.bin", "appearanceSha256"),
                      ("collision.wmc", "collisionSha256"), ("L2RA.BUN", "roadMasterSha256")):
        if file_digest(converted / name).lower() != mount[key]:
            raise ValueError(f"Converted city asset changed: {name}")
    appearance = (converted / "appearance.bin").read_bytes()
    if (not 56 <= len(appearance) <= 4 * 1024**2 or appearance[:8] != b"TCBLENS2"
            or appearance[8:40].hex() != mount["buildId"]):
        raise ValueError("Converted appearance identity differs")
    lenses, facades = struct.unpack_from("<2I", appearance, 40)
    if lenses > 65536 or facades > 4096 or 56 + lenses * 32 + facades * 4 != len(appearance):
        raise ValueError("Invalid converted appearance dimensions")
    with TemporaryDirectory(dir=output.parent, prefix=".connect-city-") as folder:
        pending = Path(folder)
        receipt = rebind_city(converted / "World", base_world, pending / "World", embedded_bridge=True)
        data = appearance[:8] + bytes.fromhex(receipt["buildId"]) + appearance[40:]
        (pending / "appearance.bin").write_bytes(data)
        receipt["appearanceSha256"] = sha256(data).hexdigest()
        for name, key in (("collision.wmc", "collisionSha256"), ("L2RA.BUN", "roadMasterSha256")):
            shutil.copyfile(converted / name, pending / name)
            if file_digest(pending / name).lower() != mount[key]:
                raise ValueError(f"Copied city asset changed: {name}")
            receipt[key] = mount[key]
        receipt["uniformSky"] = True
        (pending / "mount.json").write_bytes(canonical(receipt) + b"\n")
        pending.rename(output)
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("city", type=Path)
    parser.add_argument("base", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--connected", action="store_true", help="Stage a connected local component for the integrated runtime")
    args = parser.parse_args()
    builder = build_connected_component if args.connected else rebind_city
    print(json.dumps(builder(args.city.resolve(), args.base.resolve(), args.output.resolve())))


if __name__ == "__main__":
    main()
