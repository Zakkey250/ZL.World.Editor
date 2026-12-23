"""ZL folder-protocol adapters around the unmodified Beta 0.1.0 backend.

This is new integration code. Converter modules in the frozen PYZ are not edited.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys

ENGINE = Path(__file__).resolve().parent
MODULE = Path(sys.executable).resolve().parent
BASELINE = "W2CtoMW beta 0.1.0"
FORMATS = {"W2C": "nfs.w2c.beta010.ir@1", "Undercover": "nfs.undercover.beta010.ir@1"}


def sha(path):
    with Path(path).open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def write(path, data):
    Path(path).write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def reserve(path, extra=0):
    if shutil.disk_usage(path).free < 50 * 1024**3 + extra:
        raise ValueError("Operation would breach the 50 GiB free-space reserve")


def output_root(value):
    path = Path(value).resolve()
    if path.exists() and (not path.is_dir() or any(path.iterdir())):
        raise ValueError("Output must be new or empty")
    path.mkdir(parents=True, exist_ok=True)
    reserve(path)
    return path


def tool(*args):
    subprocess.run([str(Path(sys._MEIPASS) / "bin/SourceWorld.exe"), *map(str, args)],
                   check=True, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))


def references(args):
    result = {}
    for item in args.reference:
        name, sep, value = item.partition("=")
        if not sep or not name or name in result:
            raise ValueError("Reference must be a unique id=folder pair")
        result[name] = Path(value).resolve(strict=True)
    return result


def checked_input(path, game):
    root = Path(path).resolve(strict=True)
    manifest = json.loads((root / "world.json").read_bytes())
    if (manifest.get("schema") != 1 or manifest.get("sourceGame") != game.lower()
            or manifest.get("format") != FORMATS[game] or manifest.get("baseline") != BASELINE):
        raise ValueError("Intermediate is not from the matching Beta 0.1.0 unpacker")
    if manifest.get("producerSha256") != sha(Path(sys._MEIPASS) / "bin/SourceWorld.exe"):
        raise ValueError("Intermediate extractor identity differs from Beta 0.1.0")
    hashes = manifest.get("sourceHashes")
    if not isinstance(hashes, dict) or not hashes or any(
        not isinstance(name, str) or Path(name).is_absolute() or ".." in Path(name).parts
        or not isinstance(value, str) or len(value) != 64 or any(c not in "0123456789abcdef" for c in value)
        for name, value in hashes.items()):
        raise ValueError("Intermediate must declare relative original paths and actual SHA-256 values")
    source = root / "source"
    if not (source / "import-summary.json").is_file():
        raise ValueError("Intermediate source/import-summary.json is missing")
    return root, source, manifest


def original_root(manifest, refs, name):
    root = refs.get(name, Path(manifest["originalRoot"])).resolve(strict=True)
    for relative, expected in manifest["sourceHashes"].items():
        path = (root / relative).resolve(strict=True)
        if not path.is_relative_to(root) or sha(path) != expected:
            raise ValueError(f"Original resource differs: {relative}")
    return root


def unpack(args, game):
    root = Path(args.source).resolve(strict=True)
    out = Path(args.output).resolve()
    if out.is_relative_to(root) or root.is_relative_to(out):
        raise ValueError("Keep originals and intermediate output separate")
    out = output_root(out)
    producer = sha(Path(sys._MEIPASS) / "bin/SourceWorld.exe")
    if game == "W2C":
        import convert
        from preflight import source_rows
        rows = list(source_rows(root, args.quality))
        if any(row["status"] != "ok" for row in rows):
            raise ValueError("W2C originals differ from Beta 0.1.0's supported input")
        convert.import_original(root, args.quality, out / "extraction")
        shutil.move(str(out / "extraction/source"), out / "source")
        # The runtime plan is disposable; authoritative asset files stay in source/.
        (out / "extraction/input.json").unlink()
        (out / "extraction").rmdir()
        hashes = {row["name"]: row["sha256"].lower() for row in rows}
        coordinate = "Beta SourceWorld original Carbon/W2C coordinates; no MW placement applied"
    else:
        from rc7_originals import undercover_inventory
        inventory = undercover_inventory(root)
        write(out / "inventory.json", inventory)
        tool("uc-export", out / "inventory.json", out / "source", "world")
        tool("uc-materials", out / "inventory.json", root / "TRACKS/STREAML8R_MW2.BUN", out / "channels")
        hashes = {name: value["sha256"] for name, value in inventory["files"].items()}
        coordinate = "Beta SourceWorld original Undercover coordinates; no MW placement applied"
    write(out / "world.json", dict(schema=1, sourceGame=game.lower(), sourceKind="mod" if game == "W2C" else "game",
          format=FORMATS[game], extractorVersion="beta010-adapter.1", baseline=BASELINE,
          producerSha256=producer, coordinateSystem=coordinate, units="m", sourceHashes=hashes,
          originalRoot=str(root), sourceIr="source", quality=args.quality if game == "W2C" else None,
          missing=["ZL mesh/project-edit projection is not part of this Beta IR adapter"],
          editorProtocol="folder", sourceIrIsAuthoritative=True))
    return {"extracted": str(out), "format": FORMATS[game]}


def support_resources(refs):
    root = refs.get("beta-support")
    if root is None:
        raise ValueError("Select beta-support: the complete Beta 0.1.0 distribution containing Resources/")
    expected = json.loads((ENGINE / "support-resources.json").read_bytes())
    for name, fingerprint in expected.items():
        if sha(root / name) != fingerprint:
            raise ValueError("Beta support resource differs: " + name)
    return root


def convert_w2c(args):
    root, source, manifest = checked_input(args.input, "W2C")
    refs = references(args)
    original = original_root(manifest, refs, "w2c-originals")
    support = support_resources(refs)
    target = Path(args.target).resolve(strict=True)
    mw_reference = refs.get("mw-reference", target)
    if args.validate_only:
        from build_world import mw_inputs
        mw_inputs(target, mw_reference)
        return {"validated": True, "conversionRun": False}
    out = Path(args.output).resolve()
    if out.is_relative_to(root) or out.is_relative_to(original) or out.is_relative_to(target):
        raise ValueError("Conversion output must be separate from all inputs and target")
    out = output_root(out)
    import convert
    old_import = convert.import_original

    def stage_intermediate(w2c, quality, workspace, *, carbon=None):
        if carbon is not None:
            raise ValueError("Use the matching Beta support pack with this adapter")
        workspace.mkdir(parents=True, exist_ok=False)
        reserve(workspace, sum(p.stat().st_size for p in source.rglob("*") if p.is_file()))
        shutil.copytree(source, workspace / "source")
    convert.import_original = stage_intermediate
    try:
        # No installer invocation. Only the extraction boundary is replaced.
        result = convert.convert(original, target, manifest["quality"], out / "package",
            carbon_pack=support / "Resources/Carbon.w2pack",
            undercover_pack=support / "Resources/Undercover.w2pack", mw_reference=mw_reference,
            united=refs.get("world-united"), atmosphere=args.atmosphere)
    finally:
        convert.import_original = old_import
    write(out / "conversion-report.json", dict(baseline=BASELINE, backendUnmodified=True,
          intermediateFormat=manifest["format"], result=result, gameInstalled=False,
          note="Beta verification may reject edited IR; no original re-extraction or silent fallback is used"))
    return {"converted": str(out / "package"), "gameInstalled": False}


def convert_undercover(args):
    root, source, manifest = checked_input(args.input, "Undercover")
    refs = references(args)
    originals = original_root(manifest, refs, "undercover-originals")
    base = refs.get("w2c-base", Path(args.target)).resolve(strict=True)
    world, master = base / "World", base / "Core/TRACKS/L2RA.BUN"
    if not (world / "L5RA.w2i").is_file() or not master.is_file():
        raise ValueError("Beta Undercover conversion requires a W2C MW base package (World/ and Core/TRACKS/L2RA.BUN). "
                         "Select that package as --target or pass --reference w2c-base=folder")
    if args.validate_only:
        return {"validated": True, "conversionRun": False, "targetRole": "W2C MW base package"}
    out = Path(args.output).resolve()
    if any(out.is_relative_to(p) for p in (root, originals, base)):
        raise ValueError("Conversion output must be separate from inputs")
    if not math.isfinite(args.gap) or args.gap < 0:
        raise ValueError("gap must be finite and non-negative, as required by the Beta compiler")
    placement_path = root / "placement.json"
    placement = json.loads(placement_path.read_bytes()) if placement_path.is_file() else None
    if placement and placement.get("yawDegrees", 0) != 0:
        raise ValueError("Rotated collision recovery requires the original Beta docking pipeline; no substitute is applied")
    out = output_root(out)
    from model_gpu import compile_all
    # Use the original Beta geometry builder, not an editor exporter.
    gpu = out / "gpu"
    compile_all(source, gpu)
    import tri_city_bay
    tri_city_bay.EFFECTS = ENGINE / "support/UndercoverEffectId.cs"
    tri_city_bay.build(source, gpu, root / "inventory.json", world, master, out / "geometry",
                      args.gap, None, None, placement, root / "channels", originals)
    from bundle import Reader
    reader = Reader(out / "geometry/World")
    try:
        definition = json.loads(reader.read(1, "world-definition"))
    finally:
        reader.close()
    placement = dict(translation=definition["translation"], yawDegrees=definition.get("yawDegrees", 0))
    from tri_city_roads import write_road_pack
    write_road_pack((originals / "TRACKS/L8R_MW2.BUN").read_bytes(), placement, out / "roads")
    # Retain Beta's recovered collision IR separately; do not claim native CARP closure.
    from tri_city_collision import recover
    import numpy as np
    if placement["yawDegrees"] != 0:
        raise ValueError("Rotated collision recovery requires the original Beta docking pipeline; no substitute is applied")
    points, slots, codes, sections, groups, counts, unknown, hashes = recover(
        source, placement["translation"], include_surface_hashes=True)
    if unknown:
        raise ValueError("Unsupported Beta collision packs: " + str(unknown[:3]))
    np.savez_compressed(out / "collision-ir.npz", triangles=points, materialSlots=slots, materialCodes=codes,
                        surfaceHashes=hashes, streamSections=sections, groups=groups)
    write(out / "conversion-report.json", dict(baseline=BASELINE, backendUnmodified=True,
          result="MW geometry/material/appearance/roads component plus recovered collision IR",
          gameInstalled=False, nativePhysicsClosure=False, editorProjectExport=False,
          missing=["Beta docking/connector + native CARP placement + merged map require a W2C base integration run",
                   "Undercover movable props/pursuit-breaker completeness is limited by Beta 0.1.0"],
          collisionStatistics=dict(counts), world=definition))
    return {"converted": str(out), "componentOnly": True, "nativePhysicsClosure": False}


def main(mode):
    parser = argparse.ArgumentParser(description=f"{BASELINE}: {mode}; original Beta backend retained")
    parser.add_argument("--source")
    parser.add_argument("--input")
    parser.add_argument("--output")
    parser.add_argument("--target")
    parser.add_argument("--reference", action="append", default=[])
    parser.add_argument("--quality", choices=("NORMAL", "WORLD", "X360"), default="X360")
    parser.add_argument("--gap", type=float, default=1500)
    parser.add_argument("--atmosphere", action="store_true")
    parser.add_argument("--validate-only", action="store_true")
    parser.add_argument("--verify-engine", action="store_true")
    args = parser.parse_args()
    try:
        if args.verify_engine:
            inventory = json.loads((ENGINE / "baseline-files.json").read_bytes())
            for row in inventory:
                if sha(ENGINE / row["path"]) != row["sha256"]:
                    raise ValueError("Baseline changed: " + row["path"])
            print(json.dumps(dict(baseline=BASELINE, verifiedFiles=len(inventory), hotfixIncluded=False)))
            return 0
        unpacker = mode in ("W2C", "Undercover")
        if not args.output or (unpacker and not args.source) or (not unpacker and (not args.input or not args.target)):
            parser.error("Unpacker needs --source --output; converter needs --input --target --output")
        if unpacker and args.validate_only:
            raise ValueError("--validate-only applies to converters; unpackers run the actual Beta extractor")
        if unpacker:
            result = unpack(args, mode)
        elif mode == "W2CtoMW":
            result = convert_w2c(args)
        elif mode == "UndercovertoMW":
            result = convert_undercover(args)
        else:
            raise ValueError("Unknown module mode")
        print(json.dumps(result, ensure_ascii=False))
        return 0
    except Exception as error:
        # The editor runs unattended: converter exceptions must be reported via
        # stderr/exit status rather than an unhandled windowed-Python dialog.
        print(json.dumps(dict(error=str(error), errorType=type(error).__name__, baseline=BASELINE),
                         ensure_ascii=False), file=sys.stderr)
        return 2
