"""Repackage a digest-pinned public Windows release without rebuilding it."""

import argparse
import hashlib
import importlib.util
import json
import re
import shutil
import stat
import tempfile
import urllib.request
from pathlib import Path, PurePosixPath
from zipfile import ZipFile

spec = importlib.util.spec_from_file_location("store", Path(__file__).with_name("windows_store_release.py"))
store = importlib.util.module_from_spec(spec)
spec.loader.exec_module(store)

RELEASES = {
    "v0.11.10.0": {
        "commit": "4d82d36267eff199d9c06b7aabe64f43f02828c5",
        "asset": "glob2-0.11.10.0-windows-x86_64.zip",
        "sha256": "ecd09ab4e98fb4f868a204d11d91608cfa43780840b83b100a5cc61011498faf",
    },
    "v0.11.9.8": {
        "commit": "b0c1a5ee807e5bc9bd24896e2efff3f45e630f31",
        "asset": "glob2-0.11.9.8-windows-x86_64.zip",
        "sha256": "74c742a1b30435fdc0e452299b93e2dcae3d0308a45e5733f7ee0aebfb5d65ae",
    },
    "v0.11.9.7": {
        "commit": "a1343d57aa9099ce56cadfd63a03557a2b97a12e",
        "asset": "glob2-0.11.9.7-windows-x86_64.zip",
        "sha256": "50331467b70c7bc0390d76b268f9efa89e1b05a31f544f3924a9d0f913be628b",
    },
    "v0.11.9.6": {
        "commit": "5635f7f328b1d5a03e7fb39a4ade190a7283dd41",
        "asset": "glob2-0.11.9.6-windows-x86_64.zip",
        "sha256": "f3cd37de4358611864c92e7d44e0e419c215445d4e3444e0d54500b1db360645",
    },
    "v0.11.9.3": {
        "commit": "9352c79d415d83a7ef008155a4c90ff9e1e1b47f",
        "asset": "glob2-0.11.9.3-windows-x86_64.zip",
        "sha256": "699b33964b20e0136d2d5e39d4214bb4ffa9930a1074ec6724faa7b19d1da03e",
    },
    "v0.11.9.2": {
        "commit": "09ffdad97919f5ceb72d0c6e64f20d1414d2611e",
        "asset": "glob2-0.11.9.2-windows-x86_64.zip",
        "sha256": "b60729fc1d8cab4f9006515253583af4b55779f69fb2985eb72cc376485f5363",
    },
    "v0.11.8.1": {
        "commit": "ff9696710b6271cf57063510ada2b9631a99be26",
        "asset": "glob2-0.11.8.1-windows-x86_64.zip",
        "sha256": "1f65b3a7e7767fccc6a594830a9181a2e87862164645026361f12b0a27b45c16",
    },
    "v0.11.7.0": {
        "commit": "d6596e5f8b9d9ca0eb47c1807a593307e420efa4",
        "asset": "glob2-0.11.7.0-windows-x86_64.zip",
        "sha256": "f3246113413101aa051939b93dbe374c612f64e0dc9b89c2f0031613a5b8ec53",
    },
    "v0.11.6.5": {
        "commit": "648b68043d67d464e7e9390ab4712257f86448be",
        "asset": "glob2-0.11.6.5-windows-x86_64.zip",
        "sha256": "7d9c8a1afeefcd418e6c4fc080cae5ab0229d6467e5d1c8f0bc975799ce6b40d",
    },
    "v0.11.6.2": {
        "commit": "aecd7aed221818f1a68e18f310695b7c5b4ffe51",
        "asset": "glob2-0.11.6.2-windows-x86_64.zip",
        "sha256": "ee504fae05f056c2a14510180fe904982f693f13800888e29c954884a7d0b5d4",
    },
    "v0.11.6.1": {
        "commit": "1b60514218218c89516b6c6f26f2fcefc9c8f974",
        "asset": "glob2-0.11.6.1-windows-x86_64.zip",
        "sha256": "c706dce3c57f9e0f91950ffffe835b8e781aace25c536455d7818c4993622bba",
    },
    "v0.11.5.0": {
        "commit": "11d46bdd48eff8d9233b2e66e7536726fc260d3f",
        "asset": "glob2-0.11.5.0-windows-x86_64.zip",
        "sha256": "7429b6e5e3d0f99aeef9cbc6859b58fa4683ae7a73965dd08336761164e9b27b",
    },
    "v0.11.4.0": {
        "commit": "a766230578dede730be43919240c5c80fafb44fe",
        "asset": "glob2-0.11.4.0-windows-x86_64.zip",
        "sha256": "19d5149a64654b82c3197d5d9b8515408236dcf21735bb76160687dc4146467c",
    },
}


def stage_archive(archive, destination, expected_digest):
    """Validate the complete archive before replacing the destination."""
    with open(archive, "rb") as source:
        digest = hashlib.file_digest(source, "sha256").hexdigest()
    if digest != expected_digest:
        raise RuntimeError("Public portable release SHA256 mismatch")
    with ZipFile(archive) as bundle:
        members = []
        occupied = set()
        for entry in bundle.infolist():
            path = PurePosixPath(entry.filename)
            if (not path.parts or path.parts[0] != "Globulation2"
                    or path.is_absolute() or ".." in path.parts or "\\" in entry.filename
                    or any(":" in part for part in path.parts)
                    or stat.S_ISLNK(entry.external_attr >> 16) or entry.flag_bits & 1):
                raise RuntimeError(f"Unsafe portable archive member: {entry.filename}")
            relative = Path(*path.parts[1:])
            if entry.is_dir():
                continue
            key = relative.as_posix().casefold()
            if key in occupied:
                raise RuntimeError(f"Case-insensitive portable filename collision: {relative}")
            occupied.add(key)
            members.append((entry, relative))
        required = {"glob2.exe", "copying", "data/icons/glob2-icon-128x128.webp"}
        if not required <= occupied:
            raise RuntimeError("Portable release is missing executable, license or icon")
        # Read every member (including CRC checks) before replacing any output.
        with tempfile.TemporaryDirectory(dir=destination.parent) as temporary:
            staged = Path(temporary) / "content"
            staged.mkdir()
            for entry, relative in members:
                target = staged / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                with bundle.open(entry) as source, target.open("wb") as output:
                    shutil.copyfileobj(source, output)
            store.normalize_store_license_filenames(staged)
            if destination.exists():
                shutil.rmtree(destination)
            shutil.move(str(staged), destination)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", choices=RELEASES, required=True)
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--dest", type=Path, required=True)
    parser.add_argument("--identity-name", required=True)
    parser.add_argument("--publisher", required=True)
    parser.add_argument("--publisher-display-name", required=True)
    parser.add_argument("--store-id", required=True)
    parser.add_argument("--version", required=True)
    args = parser.parse_args()
    if (not re.fullmatch(r"[1-9]\d*(?:\.\d+){2}\.0", args.version)
            or any(int(part) > 65535 for part in args.version.split("."))):
        parser.error("invalid four-part Store version")
    if not re.fullmatch(r"[A-Z0-9]{12}", args.store_id):
        parser.error("invalid Partner Center Store ID")
    release = RELEASES[args.tag]
    args.dest = args.dest.resolve()
    args.dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as temporary:
        archive = args.archive or Path(temporary) / release["asset"]
        if args.archive is None:
            url = f"https://github.com/Globulation2/glob2/releases/download/{args.tag}/{release['asset']}"
            urllib.request.urlretrieve(url, archive)
        stage_archive(archive, args.dest, release["sha256"])
    store.write_game_config(args.dest, args)
    store.write_shell_images(args.dest / "data/icons/glob2-icon-128x128.webp", args.dest)
    (args.dest / "SOURCE.txt").write_text(
        "Globulation 2 is licensed under GPL version 3.\nCorresponding payload source:\n"
        f"https://github.com/Globulation2/glob2/archive/{release['commit']}.zip\n", encoding="utf-8")
    print(json.dumps({"payload_tag": args.tag, **release}, sort_keys=True))


if __name__ == "__main__":
    main()
