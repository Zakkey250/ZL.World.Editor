"""Validate optional RC7 originals before any conversion output is created."""

import json
from contextlib import ExitStack, contextmanager
from dataclasses import dataclass
from hashlib import sha256
from os.path import expandvars
from pathlib import Path
import re
import struct
from zipfile import BadZipFile, ZipFile

from preflight import file_at, file_digest


PROFILES = Path(__file__).with_name("rc7-source-profiles.json")
UNDERCOVER_STREAM = "TRACKS/STREAML8R_MW2.BUN"
UNITED_MASTER = "tracks/l5ra.bun"
MOD_PACKS = {"tracks.mods", "tracks_2.mods", "tracks_3.mods", "media_map_textures.mods"}
MOD_HEADER = struct.Struct("<IIQI")
# SoapboxRaceWorld ModPackager's on-disk wrapper for the locally cached ZIP.
MOD_KEY_MASK = bytes.fromhex("94cec3ae73f9f1b9")


def profile(name):
    return json.loads(PROFILES.read_bytes())[name]


def checked_files(root, files, label):
    root = root.resolve(strict=True)
    if not root.is_dir():
        raise ValueError(f"Choose the {label} original folder.")
    paths = {}
    for relative, expected in files.items():
        path = file_at(root, relative)
        if not path.is_file():
            raise ValueError(f"Missing {label} world data: {relative}")
        if path.stat().st_size != expected["bytes"] or file_digest(path).lower() != expected["sha256"]:
            raise ValueError(f"Unsupported {label} world data: {relative}")
        paths[relative] = path
    return paths


def undercover_inventory(root):
    spec = profile("undercover")
    checked_files(root, spec["files"], "Undercover")
    return {"schema": 1, "world": "L8R_MW2", "source": str(root.resolve()), **spec}


def client_directories(root):
    yield root
    yield root / "GameFiles"
    yield root / "Game Files"
    settings = root / "Settings.ini"
    if settings.is_file() and settings.stat().st_size <= 256 * 1024:
        text = settings.read_text(encoding="utf-8-sig", errors="replace")
        match = re.search(r"(?im)^\s*InstallationDirectory\s*=\s*([^\r\n]+)", text)
        if match:
            configured = Path(expandvars(match[1].strip().strip('"')))
            yield configured if configured.is_absolute() else root / configured


def cache_directories(client):
    yield client
    cache = client / "MODS"
    if cache.is_dir():
        yield cache
        yield from sorted(path for path in cache.iterdir() if path.is_dir())
    if client.name.casefold() == "mods":
        yield from sorted(path for path in client.iterdir() if path.is_dir())


@dataclass(frozen=True)
class UnitedArchives:
    entries: dict
    spec: dict

    @property
    def size(self):
        return sum(row["bytes"] for row in self.spec.values())

    def read(self, destination=None):
        """Hash the exact mapped members and materialize only converter inputs."""
        if destination is not None:
            destination.mkdir()
        output = {}
        with ExitStack() as opened:
            paths = {path for path, _ in self.entries.values()}
            archives = {path: opened.enter_context(open_mod_package(path)) for path in paths}
            for name, (path, member) in self.entries.items():
                expected = self.spec[name]
                archive = archives[path]
                if archive.getinfo(member).file_size != expected["bytes"]:
                    raise ValueError(f"World Unitedの原本が対応版と一致しません: {name}")
                with ExitStack() as files:
                    source = files.enter_context(archive.open(member))
                    target = None
                    if destination is not None:
                        output[name] = destination / name
                        output[name].parent.mkdir(parents=True, exist_ok=True)
                        target = files.enter_context(output[name].open("xb"))
                    digest = sha256()
                    count = 0
                    while block := source.read(1024**2):
                        count += len(block)
                        if count > expected["bytes"]:
                            raise ValueError(f"World Unitedの原本サイズが一致しません: {name}")
                        digest.update(block)
                        if target is not None:
                            target.write(block)
                if count != expected["bytes"] or digest.hexdigest() != expected["sha256"]:
                    raise ValueError(f"World Unitedの原本が対応版と一致しません: {name}")
        return output


@contextmanager
def open_mod_package(path):
    import pyzipper

    with path.open("rb") as source:
        header = source.read(MOD_HEADER.size)
        if header.startswith(b"PK\x03\x04"):
            with ZipFile(path) as archive:
                yield archive
            return
        if len(header) != MOD_HEADER.size:
            raise ValueError(f"World UnitedのMODパッケージが不完全です: {path.name}")
        magic, encrypted, _, key_size = MOD_HEADER.unpack(header)
        if magic != 0x4459495A or encrypted not in (0, 1) or key_size != encrypted * 32:
            raise ValueError(f"World UnitedのMOD形式に対応していません: {path.name}")
        key = source.read(key_size)
        if len(key) != key_size or source.read(4) != b"PK\x03\x04":
            raise ValueError(f"World UnitedのMODパッケージが不完全です: {path.name}")
    try:
        with pyzipper.AESZipFile(str(path)) as archive:
            if encrypted:
                archive.setpassword(bytes(value ^ MOD_KEY_MASK[index % len(MOD_KEY_MASK)]
                                          for index, value in enumerate(key)))
            yield archive
    except (pyzipper.BadZipFile, RuntimeError) as error:
        raise ValueError(f"World UnitedのMODパッケージを読み込めません: {path.name}") from error


def archive_set(root, spec):
    paths = [path for path in root.iterdir() if path.name.casefold() in MOD_PACKS and path.is_file()]
    if not paths:
        return None
    members = {}
    names = {name.casefold(): name for name in spec}
    for path in sorted(paths):
        with open_mod_package(path) as archive:
            for item in archive.infolist():
                name = names.get(item.filename.replace("\\", "/").casefold())
                if name is not None:
                    if name in members or item.is_dir() or item.file_size != spec[name]["bytes"]:
                        raise ValueError(f"World UnitedのMOD原本が対応版と一致しません: {name}")
                    members[name] = (path, item.filename)
    if members.keys() != spec.keys():
        missing = next(name for name in spec if name not in members)
        raise ValueError(f"World UnitedのMOD原本が不足しています: {missing}")
    return UnitedArchives(members, spec)


def find_united_originals(root, *, verify_archives=True):
    root = root.resolve(strict=True)
    if not root.is_dir():
        raise ValueError("World UnitedのクライアントまたはMODダウンロード先を指定してください。")
    spec = profile("united")["files"]
    searched = set()
    mismatch = None
    for client in client_directories(root):
        if not client.is_dir():
            continue
        for folder in cache_directories(client):
            folder = folder.resolve()
            if folder in searched:
                continue
            searched.add(folder)
            master = file_at(folder, UNITED_MASTER)
            if master.is_file() and master.stat().st_size == spec[UNITED_MASTER]["bytes"]:
                try:
                    return checked_files(folder, spec, "World United")
                except ValueError as error:
                    mismatch = error
            try:
                packaged = archive_set(folder, spec)
                if packaged:
                    if verify_archives:
                        packaged.read()
                    return packaged
            except (BadZipFile, OSError, ValueError, RuntimeError) as error:
                mismatch = error
    message = "対応するWorld Unitedの原本が見つかりません。クライアントまたはMODダウンロード先を指定してください。"
    if mismatch:
        message += f"\n{mismatch}"
    raise ValueError(message)


def united_originals(root):
    return checked_files(root, profile("united")["files"], "World United")
