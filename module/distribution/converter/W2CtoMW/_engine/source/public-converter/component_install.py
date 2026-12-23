"""Verify the generated native worlds attached to an RC7 installation."""

from contextlib import closing
from hashlib import sha256, file_digest
import json
from pathlib import Path
import shutil


COMPONENT = "Components"
CITY = "TriCityBay"
UNITED = "WorldUnited"
PACKED_WORLD = ("L5RA.w2i", "L5RA.w2m", "STREAML5RA.w2d", "L5RA.symbols.json")
COMMON_FILES = ("mount.json", "collision.wmc", "map-textures.bin", *(f"World/{name}" for name in PACKED_WORLD))
COMPONENT_FILES = {CITY: (*COMMON_FILES, "appearance.bin", "L2RA.BUN"), UNITED: COMMON_FILES}


def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def names_for(components):
    if set(components) not in ({CITY}, {UNITED}, {CITY, UNITED}):
        raise ValueError("Unexpected generated native world components")
    names = {f"{COMPONENT}/{name}/{path}" for name in components for path in COMPONENT_FILES[name]}
    if CITY not in components:
        names.add(f"{COMPONENT}/{UNITED}/L2RA.BUN")
    return names


def verify_component_worlds(root, identities, base_id):
    from build_world import Reader
    from rebind_component_world import check_city_namespace

    names_for(identities)
    base_path = root / "World"
    with closing(Reader(base_path)) as base:
        if base.build.hex() != base_id:
            raise ValueError("Generated component base world differs")
        mounts = {}
        for name, signature in identities.items():
            folder = root / COMPONENT / name
            manifest = folder / "mount.json"
            if digest(manifest) != signature:
                raise ValueError(f"Generated component descriptor differs: {name}")
            mount = json.loads(manifest.read_bytes())
            resources = {"World/L5RA.w2i":"indexSha256", "collision.wmc":"collisionSha256",
                         "map-textures.bin":"mapSha256"}
            if name == CITY:
                resources.update({"appearance.bin":"appearanceSha256", "L2RA.BUN":"roadMasterSha256"})
            elif CITY not in identities:
                resources["L2RA.BUN"] = "roadMasterSha256"
            for path, key in resources.items():
                if digest(folder / path) != mount[key]:
                    raise ValueError(f"Generated component resource differs: {name}/{path}")
            with closing(Reader(folder / "World")) as world:
                definition = json.loads(world.read(1, "world-definition"))
                if (world.build.hex() != mount["buildId"] or sha256(world.index).hexdigest() != mount["indexSha256"]
                        or definition["runtime"] != name or definition["baseBuildId"] != base_id
                        or mount["baseBuildId"] != base_id):
                    raise ValueError(f"Generated component world does not match the selected base: {name}")
                if name == CITY:
                    check_city_namespace(world, base)
            mounts[name] = mount
        if UNITED in mounts:
            city = mounts.get(CITY)
            united = mounts[UNITED]
            if (united["cityBuildId"] != (city["buildId"] if city else "")
                    or city and united["roadMasterSha256"] != city["roadMasterSha256"]):
                raise ValueError("The World United and Tri-City Bay worlds use different roads")
    return mounts


def compose_components(package, sources, *, consume_staging=False):
    """Add validated native components to a freshly compiled private package."""
    manifest_path = package / "package.json"
    manifest = json.loads(manifest_path.read_bytes())
    if "components" in manifest or (package / COMPONENT).exists():
        raise ValueError("World components are already installed in this package")
    entries = names_for(sources)
    additional = 0 if consume_staging else sum(
        (sources[entry.split("/")[1]] / entry.split("/", 2)[2]).stat().st_size for entry in entries
    )
    if shutil.disk_usage(package).free < 50 * 1024**3 + additional + 64 * 1024**2:
        raise ValueError("Insufficient space for the locally generated world components")
    identities = {}
    for entry in sorted(entries):
        _, name, leaf = entry.split("/", 2)
        source = sources[name] / leaf
        target = package / entry
        target.parent.mkdir(parents=True, exist_ok=True)
        if source.is_symlink() or source.is_junction():
            raise ValueError(f"Unexpected link to a native component resource: {entry}")
        original = digest(source)
        if consume_staging:
            source.replace(target)
        else:
            shutil.copyfile(source, target)
        if digest(target) != original:
            raise ValueError(f"Native component copy differs: {entry}")
        if leaf == "mount.json":
            identities[name] = original
        manifest["files"].append({"path": entry, "bytes": target.stat().st_size, "sha256": original})
    verify_component_worlds(package, identities, manifest["buildId"])
    manifest["components"] = identities
    pending = manifest_path.with_suffix(".pending")
    with pending.open("x", encoding="utf-8") as out:
        json.dump(manifest, out, ensure_ascii=False, indent=2)
    pending.replace(manifest_path)
    return manifest
