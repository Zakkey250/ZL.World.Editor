"""Invoke the conversion engine from a verified, user-supplied RC7 r33 release."""

import argparse
import hashlib
import importlib.machinery
import importlib.util
import marshal
import os
from pathlib import Path
import sys
import types
import zlib


class ReleaseModules:
    def __init__(self, executable):
        self.root = executable.parent / "_internal"
        with executable.open("rb") as stream:
            if hashlib.file_digest(stream, "sha256").hexdigest() != (
                "54b5ca10bd3509c9b569e407096117e77f92e49a6143a2bde174221b68070f61"
            ):
                raise ValueError("W2CtoMW RC7 r33 executable does not match the validated release")
            # Offsets measured in the exact r33 executable with PyInstaller's CArchiveReader.
            stream.seek(369664 + 233)
            reader_code = marshal.loads(zlib.decompress(stream.read(2778)))
        reader = types.ModuleType("pyimod01_archive")
        exec(reader_code, reader.__dict__)
        self.archive = reader.ZlibArchiveReader(str(executable), 369664 + 63077, check_pymagic=True)

    def find_spec(self, fullname, path=None, target=None):
        entry = self.archive.toc.get(fullname)
        if entry is None or fullname.partition(".")[0] in sys.stdlib_module_names:
            return None
        location = self.root.joinpath(*fullname.split("."))
        if entry[0] == 3:  # Namespace package
            spec = importlib.machinery.ModuleSpec(fullname, None, is_package=True)
            spec.submodule_search_locations = [str(location)]
            return spec
        if entry[0] == 1:
            return importlib.util.spec_from_file_location(
                fullname, location / "__init__.py", loader=self, submodule_search_locations=[str(location)]
            )
        return importlib.util.spec_from_file_location(fullname, location.with_suffix(".py"), loader=self)

    def create_module(self, spec):
        return None

    def exec_module(self, module):
        exec(self.archive.extract(module.__name__), module.__dict__)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("engine", "w2c", "mw", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    for name in ("mw-reference", "carbon-pack", "undercover-pack", "united"):
        parser.add_argument("--" + name, type=Path)
    parser.add_argument("--quality", choices=("NORMAL", "WORLD", "X360"), required=True)
    parser.add_argument("--atmosphere", action="store_true")
    args = parser.parse_args()

    release = ReleaseModules(args.engine / "W2C-to-MW-Converter.exe")
    # RC7 looks next to sys.executable when a resource pack is omitted. Its
    # camera interpreter must not pick up a pack outside the declared inputs.
    for owner, selected in (("Carbon", args.carbon_pack), ("Undercover", args.undercover_pack)):
        if selected is None and (Path(sys.executable).parent / "Resources" / f"{owner}.w2pack").exists():
            raise ValueError(f"Select the declared {owner} reference or remove the undeclared fallback from the interpreter directory")
    sys.meta_path.insert(0, release)
    sys.path.insert(0, str(release.root))
    sys.frozen = True
    sys._MEIPASS = str(release.root)
    with os.add_dll_directory(str(release.root)):
        from convert import convert

        convert(args.w2c, args.mw, args.quality, args.output,
                mw_reference=args.mw_reference, carbon_pack=args.carbon_pack,
                undercover_pack=args.undercover_pack, united=args.united, atmosphere=args.atmosphere,
                progress=lambda stage, percent: print(f"{percent}% {stage}", flush=True))


if __name__ == "__main__":
    main()
