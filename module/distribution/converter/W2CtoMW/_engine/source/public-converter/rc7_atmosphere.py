"""Export and place the optional Atmosphere runtime matched to the RC7 host."""

from configparser import ConfigParser, Error as IniError
from hashlib import file_digest, sha256
import json
from pathlib import Path
import re
import shutil

from component_install import CITY, UNITED
from preflight import ASI_FOLDERS


BIN = Path(__file__).with_name("bin")
CONFIG = Path(__file__).with_name("assets") / "atmosphere"
ASI = "W2CMWAtmosphere.asi"
INI = "W2CMWAtmosphere.ini"
WATER = "WaterRegions.json"
FILES = (INI, WATER, ASI)
ADDON = "AddOns/W2CMWAtmosphere"
PARKED = f"W2CMWPublic/{ADDON}"
ACTIVE = "scripts"
SCRIPT_ASI = f"{ACTIVE}/{ASI}"
TARGETS = tuple(f"{folder}/{name}" for folder in (PARKED, ACTIVE) for name in FILES)


def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def runtime(components):
    variant = "united" if UNITED in components else "standard"
    return BIN / "rc7" / variant / ASI


def configuration(enabled):
    template = (CONFIG / INI).read_bytes()
    if not template.startswith(b"[General]") or b"Enabled=0" not in template or b"Logging=0" not in template:
        raise ValueError("Invalid bundled W2CMWAtmosphere configuration.")
    return template.replace(b"Enabled=0", b"Enabled=1", 1) if enabled else template


def package_paths(enabled):
    folder = ACTIVE if enabled else ADDON
    return {name: f"{folder}/{name}" for name in FILES}


def write_package(package, components, enabled):
    binary = runtime(components)
    if not binary.is_file():
        if enabled:
            raise ValueError("The converter is missing its W2CMWAtmosphere runtime.")
        return False
    from rc7_ocean import regions_config

    manifest_path = package / "package.json"
    manifest = json.loads(manifest_path.read_bytes())
    for name, relative in package_paths(enabled).items():
        target = package / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        if name == INI:
            target.write_bytes(configuration(enabled))
        elif name == WATER:
            target.write_bytes(regions_config(manifest["buildId"], city=CITY in components))
        else:
            shutil.copyfile(binary, target)
        manifest["files"].append({"path": relative, "bytes": target.stat().st_size, "sha256": digest(target)})
    manifest["atmosphere"] = enabled
    manifest_path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return True


def verify_package(manifest, file_path):
    from rc7_ocean import regions_config

    enabled = manifest["atmosphere"]
    if type(enabled) is not bool:
        raise ValueError("Invalid W2CMWAtmosphere option.")
    paths = package_paths(enabled)
    components = manifest.get("components", {})
    pinned = runtime(components)
    if (digest(file_path(paths[ASI])) != digest(pinned)
            or file_path(paths[INI]).read_bytes() != configuration(enabled)
            or file_path(paths[WATER]).read_bytes() != regions_config(manifest["buildId"], city=CITY in components)):
        raise ValueError("The generated W2CMWAtmosphere resources differ from the bundled build.")


def ownership(previous):
    files = (previous or {}).get("atmosphereOwned", {})
    if (not isinstance(files, dict) or not set(files) <= set(TARGETS)
            or not all(re.fullmatch(r"[0-9a-f]{64}", str(value)) for value in files.values())):
        raise ValueError("Invalid W2CMWAtmosphere ownership record.")
    return dict(files)


def ini_enabled(path):
    parser = ConfigParser(interpolation=None)
    try:
        parser.read_string(path.read_text(encoding="utf-8-sig"))
        return parser.getboolean("General", "Enabled", fallback=False)
    except (IniError, UnicodeError, ValueError):
        return False


def installation_plan(package, manifest, enabled, sunset_ready, previous, receiving, fingerprint):
    if enabled and not sunset_ready:
        raise ValueError("W2CMWAtmosphereをONにするには、導入先のSunSetとTexWizardの確認が必要です。")
    paths = package_paths(manifest["atmosphere"])
    module = package / paths[ASI]
    water = package / paths[WATER]
    owned = ownership(previous)
    changes = {}

    def stage(name, source, *, preserve_active_settings=False):
        path = receiving(name)
        current = fingerprint(path)
        expected = digest(source) if isinstance(source, Path) else sha256(source).hexdigest()
        if current == expected:
            return
        if current is not None and current != owned.get(name):
            if preserve_active_settings and (path.name == WATER or ini_enabled(path)):
                return
            raise ValueError(f"W2CMWAtmosphereの既存ファイルを確認してください: {name}")
        changes[name] = source
        owned[name] = expected

    for folder in ASI_FOLDERS:
        path = f"{folder}{ASI}"
        if path != SCRIPT_ASI and receiving(path).is_file():
            raise ValueError(f"W2CMWAtmosphereの既存ASIを確認してください: {path}")
    stage(f"{PARKED}/{INI}", configuration(False))
    stage(f"{PARKED}/{WATER}", water)
    stage(f"{PARKED}/{ASI}", module)
    if enabled:
        stage(f"{ACTIVE}/{INI}", configuration(True), preserve_active_settings=True)
        stage(f"{ACTIVE}/{WATER}", water, preserve_active_settings=True)
        stage(SCRIPT_ASI, module)
    elif current := fingerprint(receiving(SCRIPT_ASI)):
        if current != owned.get(SCRIPT_ASI):
            raise ValueError("既存のW2CMWAtmosphere.asiを確認してください。コンバーター管理外のASIが有効です。")
        changes[SCRIPT_ASI] = None
        owned.pop(SCRIPT_ASI)
    return changes, owned
