"""Verify a candidate ZIP against the separately reviewed public release manifest."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import stat
import sys
from zipfile import BadZipFile, ZipFile


def checked_manifest(path):
    document = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(document, dict) or not isinstance(document.get("files"), list):
        raise ValueError("The release manifest must contain a files list.")

    expected = {}
    windows_paths = set()
    for entry in document["files"]:
        if not isinstance(entry, dict):
            raise ValueError("Invalid release manifest entry.")
        name, size, digest = (entry.get(key) for key in ("path", "bytes", "sha256"))
        if not isinstance(name, str) or not all(
            re.fullmatch(r"[A-Za-z0-9_ .+-]+", part)
            and not part.endswith((".", " "))
            and not re.fullmatch(r"(?:CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])", part.split(".")[0].rstrip(), re.I)
            for part in name.split("/")
        ):
            raise ValueError(f"Invalid Windows release path: {name!r}")
        if name.casefold() in windows_paths:
            raise ValueError(f"Duplicate Windows release path: {name}")
        if type(size) is not int or size < 0 or not isinstance(digest, str) or not re.fullmatch(r"[0-9A-Fa-f]{64}", digest):
            raise ValueError(f"Invalid size or SHA-256 for release file: {name}")
        windows_paths.add(name.casefold())
        expected[name] = (size, digest.lower())
    if not expected:
        raise ValueError("The approved release manifest is empty.")
    for name in windows_paths:
        parts = name.split("/")
        if any("/".join(parts[:index]) in windows_paths for index in range(1, len(parts))):
            raise ValueError(f"Release path has a file as a parent directory: {name}")
    return expected


def verify_archive(archive, expected):
    verified = set()
    with ZipFile(archive) as package:
        for entry in package.infolist():
            name = entry.orig_filename
            if name not in expected:
                raise ValueError(f"Unapproved ZIP entry: {name!r}")
            if name in verified:
                raise ValueError(f"Duplicate ZIP entry: {name}")
            mode = stat.S_IFMT(entry.external_attr >> 16)
            if mode not in (0, stat.S_IFREG) or entry.external_attr & 0x410:
                raise ValueError(f"ZIP entry must be a regular file: {name}")
            size, digest = expected[name]
            if entry.file_size != size:
                raise ValueError(f"Unexpected ZIP entry size: {name}")
            with package.open(entry) as stream:
                if hashlib.file_digest(stream, "sha256").hexdigest() != digest:
                    raise ValueError(f"Unexpected ZIP entry SHA-256: {name}")
            verified.add(name)
    missing = expected.keys() - verified
    if missing:
        raise ValueError(f"Approved release files missing: {', '.join(sorted(missing))}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", required=True, type=Path, help="Separately approved release manifest")
    parser.add_argument("--zip", required=True, type=Path, help="Candidate release ZIP")
    args = parser.parse_args()
    try:
        expected = checked_manifest(args.manifest)
        verify_archive(args.zip, expected)
    except (OSError, ValueError, RuntimeError, BadZipFile) as error:
        print(f"Release verification failed: {error}", file=sys.stderr)
        return 2
    print(f"Release ZIP verified: {len(expected)} files match the approved manifest.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
