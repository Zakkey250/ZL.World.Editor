"""Export an exact RC7 generation from the locally built Sandbox assets."""

from hashlib import file_digest
import json
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory


LOCK = Path(__file__).with_name("rc7-current.json")
RUNTIME_ROOT = Path(__file__).with_name("bin") / "rc7"
CONTROL = "W2CMWPublic"
RUNTIME = "W2CMWPublic.asi"
ATMOSPHERE = "Runtime/W2CMWAtmosphere.asi"
RESERVE = 50 * 1024**3


def profiles():
    return json.loads(LOCK.read_bytes())["profiles"]


def resource_files(profile):
    return {
        **profile["files"],
        **{f"Shoreline/{name}": row for name, row in profile["shoreline"].items()},
        RUNTIME: {key: profile["runtime"][key] for key in ("bytes", "sha256")},
        "Runtime/W2CMWAtmosphere.asi": profile["atmosphere"],
    }


def runtime_module(profile, name):
    return RUNTIME_ROOT / profile / name


def verify_file(path, expected):
    if path.is_symlink() or path.is_junction() or path.stat().st_size != expected["bytes"]:
        raise ValueError(f"Unexpected RC7 resource: {path.name}")
    with path.open("rb") as stream:
        if file_digest(stream, "sha256").hexdigest() != expected["sha256"]:
            raise ValueError(f"RC7 resource fingerprint differs: {path.name}")


def validate_export(name, metadata):
    profile = profiles().get(name)
    if profile is None:
        raise ValueError("Unknown RC7 profile.")
    state = profile["installation"]
    if (metadata["buildId"] != state["generation"] or metadata["quality"] != state["quality"]
            or metadata["targetCore"] != state["targetCore"] or metadata["components"] != state["components"]):
        raise ValueError("The RC7 package does not match the selected local generation.")
    files = resource_files(profile)
    actual = {row["path"]: {key: row[key] for key in ("bytes", "sha256")} for row in metadata["files"]}
    if actual != files or len(files) != len(metadata["files"]):
        raise ValueError("The RC7 package does not match the recorded resource inventory.")
    return files


def select_source(game, edition):
    game = game.resolve(strict=True)
    profile = profiles()[edition]
    control = game / CONTROL
    local = json.loads((control / "installation.json").read_bytes())
    expected = profile["installation"]
    for key in ("packageId", "schema", "generation", "quality", "runtimeSha256", "indexSha256", "targetCore", "components"):
        if local.get(key) != expected.get(key):
            raise ValueError(f"The selected Sandbox differs from the current RC7 {edition} build ({key}).")
    return control, profile


def current_inputs(w2c, game, edition, united):
    from convert import source_paths
    from install import under
    from rc7_originals import united_originals

    control, profile = select_source(game, edition)
    state = profile["installation"]
    source_paths(w2c.resolve(strict=True), state["quality"])
    if edition == "united":
        if united is None:
            raise ValueError("Choose the compatible World United originals for the United configuration.")
        united_originals(united)
    files = resource_files(profile)
    generation = under(control, f"generations/{state['generation']}")
    manifest = {"schema": 1, "packageId": CONTROL, "rc7Profile": edition, "buildId": state["generation"],
                "quality": state["quality"], "components": state["components"], "targetCore": state["targetCore"],
                "files": [{"path": name, **row} for name, row in sorted(files.items())]}

    def source_path(name):
        if name in (RUNTIME, ATMOSPHERE):
            return runtime_module(edition, Path(name).name)
        if name.startswith("Shoreline/"):
            return under(control, name)
        return under(generation, name)

    return generation, manifest, source_path


def audit_current(w2c, game, edition, *, united=None):
    from install import check_generated_resources

    generation, manifest, source_path = current_inputs(w2c, game, edition, united)
    verified = check_generated_resources(generation, manifest, source_path)
    select_source(game, edition)
    return verified


def export_current(w2c, game, output, edition, *, united=None, progress=lambda *_: None):
    """Copy only pinned generated assets; never use the runtime installation as a write target."""
    from install import checked_package, under

    _, manifest, source_path = current_inputs(w2c, game, edition, united)
    output = output.resolve()
    if not output.parent.is_dir() or output.exists() or any(
            output.is_relative_to(root.resolve()) for root in (game, w2c, *((united,) if united else ()))):
        raise ValueError("Choose a new output folder outside the source directories.")

    files = manifest["files"]
    total = sum(row["bytes"] for row in files)
    required = total + 32 * 1024**2
    if shutil.disk_usage(output.parent).free < RESERVE + required:
        raise ValueError("Insufficient space for the local RC7 export and the 50 GiB reserve.")
    copied = 0
    with TemporaryDirectory(dir=output.parent, prefix=".rc7-current-") as folder:
        pending = Path(folder) / "package"
        pending.mkdir()
        for expected in files:
            name = expected["path"]
            destination = under(pending, name)
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source_path(name), destination)
            verify_file(destination, expected)
            copied += expected["bytes"]
            progress(name, 15 + 75 * copied // total)
        (pending / "package.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        checked_package(pending)
        select_source(game, edition)
        pending.rename(output)
    return manifest
