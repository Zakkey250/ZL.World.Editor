"""Build and consume the converted Carbon component without Carbon originals at install time."""

import argparse
from contextlib import closing
import hashlib
import json
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory

PROJECT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(PROJECT / part) for part in ("compiler/source-runtime", "tools")]

from native_vault_recipe import build_recipe, replay_recipe
from palmont_districts import compile_districts
from public_world_effects import (
    compact_emitter_list, compile_emitters, converted_emitter_groups, row_index,
)
from rc7_carbon_sequence_pack import load_pack, make_pack
from rc7_carbon_textures import FALLBACKS, pack_textures, stage_textures


NAMESPACE = "w2v2_"
TABLE_FIELDS = ("class", "name", "hash", "parent")
COMPONENT_FILES = ("physics.json", "vault-merge.json", "ambient.json", "palmont-districts")


def fingerprint(data):
    return hashlib.sha256(data).hexdigest()


def read(path):
    return json.loads(path.read_bytes())


def write(path, value):
    path.write_text(json.dumps(value, separators=(",", ":")), encoding="utf-8")


def indexed_rows(doc):
    return [row for row in doc["rows"] if row["class"] == "smackable"]


def compiled_physics(pursuit):
    source_doc = read(pursuit / "recipe/source-effective-adapted.json")
    source = {row["name"]: row for row in indexed_rows(source_doc)}
    requested = set()
    with (pursuit / "join/prop-source-join.jsonl").open(encoding="utf-8") as stream:
        required_hashes = {row["parameter"].lower() for row in map(json.loads, stream) if row["active"]}
    for name, row in source.items():
        if row["hash"].lower() not in required_hashes:
            continue
        while name and name not in requested:
            requested.add(name)
            name = source[name]["parent"]
    projected = lambda rows: [{key: row[key] for key in TABLE_FIELDS} for row in rows]
    return {
        "source": projected([source[name] for name in sorted(requested)]),
        "native": projected([row for row in indexed_rows(read(pursuit / "mw-vault.json"))
                             if row["name"] in requested]),
        "compiled": projected([row for row in indexed_rows(read(pursuit / "mw-merged.json"))
                               if row["name"].startswith(NAMESPACE)
                               and row["name"][len(NAMESPACE):] in requested]),
    }


def compiled_ambient(pursuit, source, directory):
    original = read(pursuit / "carbon-vault.json")["rows"]
    for row in original:
        if row["class"] == "emittergroup" and "Emitters" in row["fields"]:
            row["fields"]["Emitters"] = compact_emitter_list(row["fields"]["Emitters"])
    groups = {int(r["hash"],16): r["name"] for r in original if r["class"] == "emittergroup"}
    selected = {r["source"] for r in read(pursuit / "ambient/attribute-adapter-plan.json")
                if r["cls"] == "emittergroup"}
    prepared = None, row_index(original), groups, selected, NAMESPACE, []
    definitions = converted_emitter_groups(prepared, read(pursuit / "mw-merged.json")["rows"])
    compile_emitters(source, directory, packed_groups=definitions)
    if ((directory / "emitters.bin").read_bytes() != (pursuit / "ambient/emitters.bin").read_bytes()):
        raise ValueError("Converted ambient definitions cannot recreate the exact local placements")
    closure = read(pursuit / "ambient/texture-closure.json")
    return {"groups": definitions, "textures": closure}


def publish_component(work, destination, w2c_master):
    from build_world import Container

    source = work / "source"
    pursuit = work / "pursuit"
    summary = read(pursuit / "summary.json")
    if summary["sourceAttributesRecovered"]:
        raise ValueError("This Carbon extraction used W2C attribute definitions")
    if destination.exists():
        raise ValueError("Choose a new Carbon pack directory")
    with TemporaryDirectory(dir=destination.parent, prefix=".rc7-carbon-") as temporary:
        staging = Path(temporary) / "Carbon"
        staging.mkdir()
        write(staging / "physics.json", compiled_physics(pursuit))
        before = (pursuit / "original-mw/attributes.bin").read_bytes()
        merged = (pursuit / "merged/main/attributes.bin").read_bytes()
        recipe = build_recipe(before, merged)
        if replay_recipe(before, recipe) != merged:
            raise ValueError("Carbon vault recipe round trip differs")
        write(staging / "vault-merge.json", {"base": read(pursuit / "vault-base.json"), "recipe": recipe})
        write(staging / "ambient.json", compiled_ambient(pursuit, source, Path(temporary) / "ambient-test"))
        (staging / "palmont-districts").write_bytes(compile_districts(pursuit / "carbon-vault.json"))
        make_pack(pursuit, staging / "pursuit", w2c_master)
        with closing(Container(source, "textures", "textures-verified")) as bank:
            pack_textures(bank, staging / "terrain-textures", FALLBACKS)
        with closing(Container(pursuit / "carbon-sprites", "textures")) as bank:
            pack_textures(bank, staging / "ambient-textures", bank.entries.keys())
        files = {p.relative_to(staging).as_posix(): {"sha256": fingerprint(p.read_bytes()), "bytes": p.stat().st_size}
                 for p in sorted(staging.rglob("*")) if p.is_file()}
        write(staging / "component.json", {"schema": 1, "owner": "Carbon", "files": files})
        staging.rename(destination)
    return {"files": len(files), "bytes": sum(row["bytes"] for row in files.values())}


def checked_component(root):
    root = root.resolve(strict=True)
    manifest = read(root / "component.json")
    if manifest["schema"] != 1 or manifest["owner"] != "Carbon":
        raise ValueError("Invalid RC7 Carbon component revision")
    files = manifest["files"]
    actual = {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}
    if set(files) | {"component.json"} != actual or not set(COMPONENT_FILES) <= files.keys() or len(files) > 80:
        raise ValueError("Unexpected RC7 Carbon component inventory")
    for name, item in files.items():
        path = root / name
        if (path.resolve(strict=True) != path or path.is_symlink() or path.is_junction()
                or not 0 < path.stat().st_size == item["bytes"] <= 32*1024**2
                or fingerprint(path.read_bytes()) != item["sha256"]):
            raise ValueError(f"RC7 Carbon component fingerprint differs: {name}")
    return root


def build_packed_pursuit(work, source, master, stream, model_index, mw, references, component, progress, *,
                         mw_reference=None):
    from native_textures import main as compile_native_textures
    from preflight import file_at, file_digest
    from pursuit import VAULT_NAMES, copy_vault, import_native_mw, native_references, join_carbon_pursuit_placements
    from pursuit_exports import export_manifest, verify_receiving_bank
    from carbon_sequences import compile_carbon_prop_payload

    vault = read(component / "vault-merge.json")
    roots = (mw_reference, mw) if mw_reference and mw_reference != mw else (mw,)
    reference = None
    for root in roots:
        files = {name: file_at(root, f"GLOBAL/{name}") for name in VAULT_NAMES}
        if all(path.is_file() and 0 < path.stat().st_size <= 16 * 1024**2
               and file_digest(path).lower() == vault["base"][name] for name, path in files.items()):
            reference = root
            break
    if reference is None:
        raise ValueError("Carbon資源の変換に使用する純正MWフォルダーを「純正MWの参考元」に指定してください。")

    work.mkdir()
    stage = work / "original-mw"
    baseline = copy_vault(reference, stage, VAULT_NAMES)
    if baseline != vault["base"]:
        raise ValueError("純正MWの属性データが照合後に変更されました。")
    merged = work / "merged/main"
    merged.mkdir(parents=True)
    original_attributes = (stage / "attributes.bin").read_bytes()
    merged_attributes = replay_recipe(original_attributes, vault["recipe"])
    additions = set(map(tuple, export_manifest(original_attributes, merged_attributes)["collections"]))
    receiving = file_at(mw, "GLOBAL/attributes.bin")
    if not receiving.is_file() or not 0 < receiving.stat().st_size <= 16 * 1024**2:
        raise ValueError("導入先のMW属性データを確認してください: GLOBAL/attributes.bin")
    verify_receiving_bank(receiving.read_bytes(), merged_attributes, additions, set())
    (merged / "attributes.bin").write_bytes(merged_attributes)
    for name in VAULT_NAMES[1:]:
        shutil.copyfile(stage / name, merged / name)

    paths = native_references(mw, references)
    native = work / "mw-native"
    native_master = work / "mw-master"
    progress("MWの小物実体を照合しCarbonの変換済み物理属性に接続", 52)
    import_native_mw(paths, native, work)
    import_native_mw({role: paths[role] for role in ("mw-master-pristine", "mw-globalb-pristine")},
                     native_master, work)
    physics = read(component / "physics.json")
    placements, _ = join_carbon_pursuit_placements(source, native, master, work / "join")
    geometry = compile_carbon_prop_payload(source, native, native_master, physics["source"], physics["native"],
                                           physics["compiled"], placements, model_index, stream,
                                           paths["mw-globalb-pristine"], paths["mw-stream-pristine"], work)
    for name, data in load_pack(component / "pursuit", master).items():
        (work / name).write_bytes(data)

    ambient = work / "ambient"
    ambient_config = read(component / "ambient.json")
    rows = {int(key): tuple(values) for key, values in ambient_config["groups"].items()}
    compile_emitters(source, ambient, packed_groups=rows)
    write(ambient / "texture-closure.json", ambient_config["textures"])
    supplement = work / "carbon-sprites"
    supplement.mkdir()
    stage_textures(component / "ambient-textures", supplement, fallbacks=False)
    compile_native_textures(source, native, ambient, paths["mw-globalb-pristine"], ambient, 0,
                            "W2CMW_V2_AMBIENT", supplement=supplement)
    shutil.copyfile(component / "palmont-districts", work / "palmont-districts")
    write(work / "vault-base.json", baseline)
    parsed_routes = read(work / "sequence-routes")
    with (work / "props/records.jsonl").open(encoding="utf-8") as stream:
        restored = {(row["section"], row["instance"]) for row in map(json.loads, stream)}
    if len(restored) != geometry["props"]["convertedPlacements"]:
        raise ValueError("Duplicate restored native pursuit placement")
    write(work / "summary.json", {"placements": len(restored), "sequences": len(parsed_routes["engines"]),
                                  "cameras": len(parsed_routes["cameraScenes"]),
                                  "missingPlacements": geometry["props"]["unresolvedPlacements"],
                                  "sourceAttributesRecovered": [], "convertedPack": True})
    return restored


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("work", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("w2c_master", type=Path)
    options = parser.parse_args()
    print(json.dumps(publish_component(options.work, options.destination, options.w2c_master)))


if __name__ == "__main__":
    main()
