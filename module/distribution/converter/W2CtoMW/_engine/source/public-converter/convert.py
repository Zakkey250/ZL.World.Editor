"""Build a local W2C 2.0.0 world for Most Wanted EN-US 1.3 LAA."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

from preflight import CATALOG, carbon_banks, check_target, checked_folder, file_at, source_rows
from rc7_resource_pack import plain_size, unpack
from rc7_originals import UnitedArchives, find_united_originals


PROJECT = Path(__file__).resolve().parents[1]
SOURCE_COMPILER = PROJECT / "compiler/source-world/bin/Release/net11.0/SourceWorld.dll"
W2C_BANKS = {
    "w2c-emitter-textures": "END_FILES/GLOBALB/EMITTER_SYSTEM_TEXTURE_PAGE.BIN",
    "w2c-emitter-normals": "END_FILES/GLOBALB/EMITTER_SYSTEM_NORMALMAPS_PAGE.BIN",
    "w2c-ingame-textures": "END_FILES/INGAMEA/INGAMETEXTURES.BIN",
    "w2c-particle-textures": "END_FILES/INGAMEB/PARTICLETEXTURES.BIN",
}


def bundled_component(name):
    root = Path(sys.executable).parent if getattr(sys, "frozen", False) else Path(__file__).resolve().parent
    component = root / "Resources" / f"{name}.w2pack"
    return component if component.is_file() else None


def source_paths(w2c, quality):
    rows = list(source_rows(w2c, quality))
    failures = [row["name"] for row in rows if row["status"] != "ok"]
    if failures:
        raise ValueError("W2C 2.0.0 source mismatch: " + ", ".join(failures))
    files = {Path(row["path"]).name: file_at(w2c, row["path"]) for row in CATALOG["qualities"][quality]}
    return files["L5RA.BUN"], files["STREAML5RA.BUN"]


def import_original(w2c, quality, workspace, *, carbon=None):
    master, stream = source_paths(w2c, quality)
    roles = {"world-stream": stream, **{role: file_at(w2c, name) for role, name in W2C_BANKS.items()}, "master": master}
    workspace.mkdir(parents=True)
    config = workspace / "input.json"
    files = [{"role": role, "path": str(path), "import": True} for role, path in roles.items()]
    files.extend({"role": role, "path": str(path), "import": True, "missingTextureFallbacks": textures}
                 for role, path, textures in carbon_banks(carbon))
    config.write_text(json.dumps({"sourceVariant": quality, "files": files}, ensure_ascii=False), encoding="utf-8")
    command = [str(Path(__file__).with_name("bin") / "SourceWorld.exe")] if getattr(sys, "frozen", False) else ["dotnet", str(SOURCE_COMPILER)]
    subprocess.run([*command, "export", str(config), str(workspace / "source")], check=True,
                   creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))


def check_conversion_space(output, work=None, *, archives, united_files):
    if not output.parent.is_dir() or output.exists():
        raise ValueError("Choose a new output folder inside an existing directory.")
    work_volume = next(parent for parent in work.parents if parent.is_dir()) if work else output.parent
    same_volume = work_volume.anchor.casefold() == output.anchor.casefold()
    gib = 1024**3
    extra = sum(plain_size(path, owner) for owner, path in archives.items())
    if united_files:
        extra += gib
    if isinstance(united_files, UnitedArchives):
        extra += united_files.size
    requirements = ((output.parent, 62 * gib + extra),) if same_volume else (
        (work_volume, 58 * gib), (output.parent, 55 * gib + extra),
    )
    for path, required in requirements:
        available = shutil.disk_usage(path).free
        if available < required:
            raise ValueError(f"空き容量が不足しています。{path}：必要 {required / gib:.1f} GiB、空き {available / gib:.1f} GiB")


def resource_archives(carbon, undercover):
    return {owner: path for owner, path in (("Carbon", carbon), ("Undercover", undercover))
            if path is not None and path.is_file()}


def convert(w2c, mw, quality, output, work=None, *, carbon=None, vault_tool=None, mw_reference=None, carbon_pack=None,
            undercover_pack=None, united=None, atmosphere=False, progress=lambda *_: None):
    from build_world import assemble_world, build_assets, mw_inputs, mw_target_base, file_digest

    target = check_target(mw)
    if target["status"] != "ok":
        raise ValueError(target["detail"])
    mw_inputs(mw, mw_reference)
    target_fingerprints = {name: file_digest(path).lower() for name, path in mw_target_base(mw).items()}
    if not output.parent.is_dir() or output.exists():
        raise ValueError("Choose a new output folder inside an existing directory.")
    united_files = find_united_originals(united, verify_archives=False) if united is not None else None
    if carbon is None and carbon_pack is None:
        carbon_pack = bundled_component("Carbon")
    if undercover_pack is None:
        undercover_pack = bundled_component("Undercover")
    if carbon_pack is not None and carbon is not None:
        raise ValueError("Choose either the packaged Carbon resources or matching local Carbon originals.")
    inputs = tuple(path for path in (w2c, mw, carbon, vault_tool, mw_reference, carbon_pack, undercover_pack, united)
                   if path is not None)
    if vault_tool is not None and carbon is None:
        raise ValueError("Select the Carbon game folder to rebuild its pursuit breakers.")
    if any(output.is_relative_to(root) for root in inputs):
        raise ValueError("Choose an output folder outside the original game and mod directories.")
    if work is not None and (work.exists() or any(work.is_relative_to(root) for root in (*inputs, output))):
        raise ValueError("Choose a new workspace outside the input and output directories.")
    archives = resource_archives(carbon_pack, undercover_pack)
    check_conversion_space(output, work, archives=archives, united_files=united_files)
    with TemporaryDirectory(prefix=".w2c-conversion-", dir=output.parent) as folder:
        staging = Path(folder)
        workspace = work or staging / "build"
        if isinstance(united_files, UnitedArchives):
            progress("World UnitedのMOD原本を照合", 2)
            united_files = united_files.read(staging / "united-originals")
        if "Carbon" in archives:
            progress("同梱のCarbon資源を照合", 3)
            carbon_pack = unpack(carbon_pack, "Carbon", staging / "Carbon", progress=lambda _: progress("同梱のCarbon資源を照合", 3))
        if "Undercover" in archives:
            progress("同梱のUndercover資源を照合", 6)
            undercover_pack = unpack(undercover_pack, "Undercover", staging / "Undercover",
                                     progress=lambda _: progress("同梱のUndercover資源を照合", 6))
        if carbon_pack:
            from rc7_carbon_pack import checked_component
            carbon_pack = checked_component(carbon_pack)
        if undercover_pack:
            from rc7_undercover_pack import check_pack
            undercover_pack = check_pack(undercover_pack)
        progress("原本を読み込む", 10)
        import_original(w2c, quality, workspace, carbon=carbon)
        progress("原本のモデル・テクスチャを照合", 25)
        build_assets(workspace, quality, progress, w2c=w2c, mw=mw, carbon=carbon, vault_tool=vault_tool,
                     mw_reference=mw_reference, carbon_pack=carbon_pack)
        package = staging / "package"
        progress("ワールドパックを組み立てて検証", 80)
        result = assemble_world(workspace, w2c, quality, mw, package, mw_reference=mw_reference,
                                target_fingerprints=target_fingerprints,
                                configuration={"united": bool(united_files), "triCityBay": bool(undercover_pack)})
        from component_install import CITY, UNITED, compose_components
        components = {}
        if undercover_pack:
            from rc7_undercover_pack import dock_city
            progress("変換済みのTriCityBayとW2Cを接続", 88)
            city = staging / CITY
            dock_city(undercover_pack, package, city)
            components[CITY] = city
        if united_files:
            from rc7_united import dock_united
            progress("World Unitedを原本から生成", 91)
            components[UNITED] = dock_united(united_files, package, workspace, staging / UNITED, components.get(CITY),
                                             progress=progress, preserve_original_collision=CITY in components)
        if CITY in components:
            from rc7_native_world import RECIPES, apply_native_world, bake_base_scenery
            progress("現行RC7の道路・当たり判定を再構築", 94)
            edits = staging / "base-edits"
            edits.mkdir()
            baked = bake_base_scenery(package / "World", "united" if UNITED in components else "standard",
                                       RECIPES, edits, city_world=components[CITY] / "World",
                                       united_world=components[UNITED] / "World"
                                       if UNITED in components else None)
            result["buildId"] = apply_native_world(package, components, baked=baked)
        if components:
            result["components"] = compose_components(package, components, consume_staging=True)["components"]
        if united_files:
            from install import runtime_for_components
            from hashlib import file_digest
            runtime = runtime_for_components(components)
            shutil.copyfile(runtime, package / "W2CMWPublic.asi")
            path = package / "package.json"
            manifest = json.loads(path.read_bytes())
            row = next(entry for entry in manifest["files"] if entry["path"] == "W2CMWPublic.asi")
            with runtime.open("rb") as stream:
                row.update(bytes=runtime.stat().st_size, sha256=file_digest(stream, "sha256").hexdigest())
            path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        from rc7_atmosphere import write_package as write_atmosphere
        if write_atmosphere(package, components, atmosphere):
            result["atmosphere"] = atmosphere
        from install import checked_package
        checked_package(package)
        report = json.loads((workspace / "conversion-result.json").read_bytes())
        result["resourceSummary"] = {
            "carbonUsed": report["carbonUsed"],
            "carbonTextures": report["carbonTextures"],
            "missingTerrainTextures": report["missingTextures"],
            "missingStaticPlacements": len(report["missingPlacements"]),
            "unconvertedDynamicPropPlacements": report["nativePropPlacementsPending"],
            "visualPropPlacements": report["visualPropPlacements"],
            "mwFallbackProps": report["mwFallbackProps"]["restoredPlacements"],
            "mwTolls": report["mwTolls"],
            "nightLighting": report["nightLighting"],
            "worldEffects": report["worldEffects"],
            "worldMotions": report["worldMotions"],
            "pursuit": report["pursuit"],
            "pendingFeatures": report["pendingFeatures"],
        }
        progress("検証済みパックを保存", 95)
        os.replace(package, output)
        return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--w2c", required=True)
    parser.add_argument("--quality", required=True, choices=tuple(CATALOG["qualities"]))
    parser.add_argument("--mw", required=True, help="Most Wanted game directory with supported MW resources")
    parser.add_argument("--mw-reference", help="Unmodified MW game used as a read-only resource source")
    parser.add_argument("--carbon", help="Optional Carbon directory with supported original textures")
    parser.add_argument("--carbon-pack", type=Path, help="Converted RC7 Carbon component")
    parser.add_argument("--undercover-pack", type=Path, help="Converted RC7 Undercover component")
    parser.add_argument("--united", help="Optional compatible World United originals")
    parser.add_argument("--atmosphere", action="store_true", help="Enable Atmosphere when installing on a supported SunSet setup")
    parser.add_argument("--vault-tool", help="Optional local OGVI 1.4 / Attribulator 2.0 directory for Carbon pursuit assets")
    parser.add_argument("--output", required=True, type=Path, help="New folder for the converted package")
    parser.add_argument("--work", type=Path, help="Optional new workspace to retain diagnostics")
    parser.add_argument("--install", action="store_true", help="Apply the verified package to the selected MW installation")
    args = parser.parse_args()
    try:
        w2c = checked_folder(args.w2c)
        mw = checked_folder(args.mw)
        output = args.output.resolve()
        result = convert(w2c, mw, args.quality, output, args.work.resolve() if args.work else None,
                         carbon=checked_folder(args.carbon), vault_tool=checked_folder(args.vault_tool),
                         mw_reference=checked_folder(args.mw_reference),
                         carbon_pack=args.carbon_pack, undercover_pack=args.undercover_pack,
                         united=checked_folder(args.united), atmosphere=args.atmosphere)
        print(json.dumps({"exported": str(output), "buildId": result["buildId"],
                          "resources": result["resourceSummary"]}, ensure_ascii=False), flush=True)
        if args.install:
            from install import install
            print(json.dumps({"installed": install(output, mw, mw_reference=checked_folder(args.mw_reference))}))
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(2, f"{error}\n")


if __name__ == "__main__":
    main()
