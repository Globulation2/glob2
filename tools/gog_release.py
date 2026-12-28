#!/usr/bin/env python3
"""Stage and validate GOG depots without requiring GOG credentials."""

import argparse
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import tarfile
import tempfile
import urllib.request
import zipfile
from pathlib import PurePosixPath
from pathlib import Path

from package_steam_windows import stage as stage_windows_files
from tutorials.content import packaged_assets, reject_retired_assets


ROOT = Path(__file__).resolve().parents[1]
ASSETS = ("data", "maps", "campaigns", "scripts")
UBUNTU_COPYRIGHT_ROOT = Path("/usr/share/doc")
COMMON_LICENSE_ROOT = Path("/usr/share/common-licenses")
REQUIRED_ASSETS = (
    "data/fonts/sans.ttf", "data/gfx/ressource0.png",
    "maps/SmallForTwo.map.gz",
) + packaged_assets(ROOT)

def packed_asset(root, asset):
    """Optimized exports ship a data PNG as WebP, or pack a numbered frame
    such as data/gfx/ressource0.png into its family's ressource.sheet (#1950)."""
    path = Path(asset)
    if not (asset.startswith("data/") and path.suffix == ".png"):
        return False
    family = path.stem.rstrip("0123456789")
    return ((root / path.with_suffix(".webp")).is_file() or
            bool(family) and (root / path.parent / f"{family}.sheet").is_file())


VERSION_PATTERN = re.compile(r'^PACKAGE_VERSION = "([0-9]+(?:\.[0-9]+)+)"$', re.MULTILINE)
LIBRARY_PATTERN = re.compile(r"^\s*(\S+)\s+=>\s+(/\S+)", re.MULTILINE)
SYSTEM_LIBRARY_PREFIXES = (
    "libc.so", "libm.so", "libpthread.so", "libdl.so", "librt.so",
    "libresolv.so", "libnss_", "libanl.so", "libutil.so", "libGL",
    "libEGL", "libX", "libxcb", "libwayland", "libdrm", "libvulkan",
    "libxkb", "libudev", "libpulse", "libasound", "libdbus",
)


# Reviewed public binaries, not a request to rebuild the current source tree.
RELEASES = {
    "v0.11.10.0": {
        "source_commit": "4d82d36267eff199d9c06b7aabe64f43f02828c5",
        "windows-x86_64": ("glob2-0.11.10.0-windows-x86_64.zip", "ecd09ab4e98fb4f868a204d11d91608cfa43780840b83b100a5cc61011498faf"),
        "linux-x86_64": ("glob2-0.11.10.0-linux-x86_64-ubuntu22.04.tar.gz", "0d38aff8c2c82db32e47d922da00dce4fb5b7015e11ae4c38e6e78d6e6d5fc7d"),
        "macos-arm64": ("Glob2-0.11.10.0-macos-arm64.dmg", "e844ae48a04c814c4d5a2eb5dd075cfce2ff76d77154bed01c3770e9cb002327"),
        "macos-x86_64": ("Glob2-0.11.10.0-macos-x86_64.dmg", "c75ea5a9cb0d7fbcc666048665b0b48a56bd7431b30db4c4565375b18af31b5d"),
    },
    "v0.11.9.8": {
        "source_commit": "b0c1a5ee807e5bc9bd24896e2efff3f45e630f31",
        "windows-x86_64": ("glob2-0.11.9.8-windows-x86_64.zip", "74c742a1b30435fdc0e452299b93e2dcae3d0308a45e5733f7ee0aebfb5d65ae"),
        "linux-x86_64": ("glob2-0.11.9.8-linux-x86_64-ubuntu22.04.tar.gz", "18a0d0cb8cf12ae61da77d94ab0c836e0ce3a30635ba2d86933046bc3dcfc41d"),
        "macos-arm64": ("Glob2-0.11.9.8-macos-arm64.dmg", "bf9f8c0a9f65eb42618cf62b45a16d0e73911025808a4516be36cecef729e738"),
        "macos-x86_64": ("Glob2-0.11.9.8-macos-x86_64.dmg", "3dddc76b96ec419275d16aeb902b9d7f925bc298e97edb21bbf322e4e1ed742f"),
    },
    "v0.11.9.7": {
        "source_commit": "a1343d57aa9099ce56cadfd63a03557a2b97a12e",
        "windows-x86_64": ("glob2-0.11.9.7-windows-x86_64.zip", "50331467b70c7bc0390d76b268f9efa89e1b05a31f544f3924a9d0f913be628b"),
        "linux-x86_64": ("glob2-0.11.9.7-linux-x86_64-ubuntu22.04.tar.gz", "064065c8292db74d53c8e131dcad54c3234d71be93836476ce3af5afc3c9d602"),
        "macos-arm64": ("Glob2-0.11.9.7-macos-arm64.dmg", "0ead7a5df8cf50fc9a97a76dbb40db17f68ca5ca18164f8b565b6e63133f7c1a"),
        "macos-x86_64": ("Glob2-0.11.9.7-macos-x86_64.dmg", "3263c47fb55ef804b59ef626d76c0bf079213ac079bded4a6470bdb86b3a467e"),
    },
    "v0.11.9.6": {
        "source_commit": "5635f7f328b1d5a03e7fb39a4ade190a7283dd41",
        "windows-x86_64": ("glob2-0.11.9.6-windows-x86_64.zip", "f3cd37de4358611864c92e7d44e0e419c215445d4e3444e0d54500b1db360645"),
        "linux-x86_64": ("glob2-0.11.9.6-linux-x86_64-ubuntu22.04.tar.gz", "74e510dbcdc21a3b8498fa00f3fa0aaa62c6fb042e26d9e32fad0e8beb6a1082"),
        "macos-arm64": ("Glob2-0.11.9.6-macos-arm64.dmg", "3cfbc58224885bd9bb5f7d96374432ad2f3454665bfa2f155dcd9e178d9a1dc5"),
        "macos-x86_64": ("Glob2-0.11.9.6-macos-x86_64.dmg", "b57cc6927dfc1b2a3305cd633d43e23af0a8c2e704602dd884f2069b2fdb1896"),
    },
    "v0.11.9.3": {
        "source_commit": "9352c79d415d83a7ef008155a4c90ff9e1e1b47f",
        "windows-x86_64": ("glob2-0.11.9.3-windows-x86_64.zip", "699b33964b20e0136d2d5e39d4214bb4ffa9930a1074ec6724faa7b19d1da03e"),
        "linux-x86_64": ("glob2-0.11.9.3-linux-x86_64-ubuntu22.04.tar.gz", "96252efe1a203081c95f7e332600b5c5ac03cea988e56d1364fb205d5ba5e144"),
        "macos-arm64": ("Glob2-0.11.9.3-macos-arm64.dmg", "a08ac10182de4c6e6ab26d08f94cd373b48a2cd7645de0dfcef2578d42f15113"),
        "macos-x86_64": ("Glob2-0.11.9.3-macos-x86_64.dmg", "fe38fe194810e2a2d41d51558f1a4fc7b021b6d9c8cb3c3ee857e1c82d1adf3f"),
    },
    "v0.11.9.2": {
        "source_commit": "09ffdad97919f5ceb72d0c6e64f20d1414d2611e",
        "windows-x86_64": ("glob2-0.11.9.2-windows-x86_64.zip", "b60729fc1d8cab4f9006515253583af4b55779f69fb2985eb72cc376485f5363"),
        "linux-x86_64": ("glob2-0.11.9.2-linux-x86_64-ubuntu22.04.tar.gz", "a8e1f04b0ee99617109ad1c8147725bbffac251b223bbb0c6eeba798ade37a81"),
        "macos-arm64": ("Glob2-0.11.9.2-macos-arm64.dmg", "63c3a11061167283953e353081cf0c06f8b833d4927df272d07a2a2577e2a610"),
        "macos-x86_64": ("Glob2-0.11.9.2-macos-x86_64.dmg", "2eb45d5ac8dfd0fec44954fe614f730844ad0a82be9889c24640f1bf146673b8"),
    },
    "v0.11.8.1": {
        "source_commit": "ff9696710b6271cf57063510ada2b9631a99be26",
        "windows-x86_64": ("glob2-0.11.8.1-windows-x86_64.zip", "1f65b3a7e7767fccc6a594830a9181a2e87862164645026361f12b0a27b45c16"),
        "linux-x86_64": ("glob2-0.11.8.1-linux-x86_64-ubuntu22.04.tar.gz", "a49ddadf38c218adc235fdbba88bd2157d6d1ab2a24c6bd92636b06b224d8e87"),
        "macos-arm64": ("Glob2-0.11.8.1-macos-arm64.dmg", "c01a84062ae2348cf02bdbf63cd07d2b47b7440e4c223f133844749977c614e0"),
        "macos-x86_64": ("Glob2-0.11.8.1-macos-x86_64.dmg", "74a03c5d555c4591da7821ad63d803332cf60b435ee3b81eb69e7c5beaa89295"),
    },
    "v0.11.7.0": {
        "source_commit": "d6596e5f8b9d9ca0eb47c1807a593307e420efa4",
        "windows-x86_64": ("glob2-0.11.7.0-windows-x86_64.zip", "f3246113413101aa051939b93dbe374c612f64e0dc9b89c2f0031613a5b8ec53"),
        "linux-x86_64": ("glob2-0.11.7.0-linux-x86_64-ubuntu22.04.tar.gz", "dac2f35479e5eb940cc5162350b1ea7684b9ec99bb5e0fc25558c6d540121f9c"),
        "macos-arm64": ("Glob2-0.11.7.0-macos-arm64.dmg", "0aafb6793c1f56f7f23de82fa7a5fae122cde7bd40c2199146b570d37e5019b6"),
        "macos-x86_64": ("Glob2-0.11.7.0-macos-x86_64.dmg", "014447d7ef24cc85c8f8dc23a75513d5057f6c6a8451b20be282a95802409bb1"),
    },
    "v0.11.6.5": {
        "source_commit": "648b68043d67d464e7e9390ab4712257f86448be",
        "windows-x86_64": ("glob2-0.11.6.5-windows-x86_64.zip", "7d9c8a1afeefcd418e6c4fc080cae5ab0229d6467e5d1c8f0bc975799ce6b40d"),
        "linux-x86_64": ("glob2-0.11.6.5-linux-x86_64-ubuntu22.04.tar.gz", "c598118a9f7e3c7f4b97ab97773435a2f7831418c9c17653d6ed94a25e549e50"),
        "macos-arm64": ("Glob2-0.11.6.5-macos-arm64.dmg", "525ede0d3df6d339814bb37fbd34b75dfab34bbfb56c639a4c1170df32a32232"),
        "macos-x86_64": ("Glob2-0.11.6.5-macos-x86_64.dmg", "d9bda0f723bc1b7be6e196e459a1b6b4e624c96a92c42f6e336ba6950972ea75"),
    },
    "v0.11.6.2": {
        "source_commit": "aecd7aed221818f1a68e18f310695b7c5b4ffe51",
        "windows-x86_64": ("glob2-0.11.6.2-windows-x86_64.zip", "ee504fae05f056c2a14510180fe904982f693f13800888e29c954884a7d0b5d4"),
        "linux-x86_64": ("glob2-0.11.6.2-linux-x86_64-ubuntu22.04.tar.gz", "858041b92e6c7f886ba9357ce530a19370609a2b0f2e084c851b12e3dcdf3a16"),
        "macos-arm64": ("Glob2-0.11.6.2-macos-arm64.dmg", "f6272832da59213c0209f4edf2d59c7b5fe983d653a1f1fe0a3ab43609c14ac6"),
        "macos-x86_64": ("Glob2-0.11.6.2-macos-x86_64.dmg", "534ed9488d62aa486ef51d2d9d1e2b887443939aec5428f841a3c1311c27097d"),
    },
    "v0.11.6.1": {
        "source_commit": "1b60514218218c89516b6c6f26f2fcefc9c8f974",
        "windows-x86_64": ("glob2-0.11.6.1-windows-x86_64.zip", "c706dce3c57f9e0f91950ffffe835b8e781aace25c536455d7818c4993622bba"),
        "linux-x86_64": ("glob2-0.11.6.1-linux-x86_64-ubuntu22.04.tar.gz", "406d89ac1ecd8e80e3b91897167ede4c5d2a1bf462b7122e94cbedaeb9206548"),
        "macos-arm64": ("Glob2-0.11.6.1-macos-arm64.dmg", "b1f5dd7990547051b6965c06a30d2b137b052deb55d2a4a72abf5657dec2ef8d"),
        "macos-x86_64": ("Glob2-0.11.6.1-macos-x86_64.dmg", "4486f198a28d7765c4160561930e0c47a51e28e43dbbc91d2301ef4cd634919a"),
    },
    "v0.11.5.0": {
        "source_commit": "11d46bdd48eff8d9233b2e66e7536726fc260d3f",
        "windows-x86_64": ("glob2-0.11.5.0-windows-x86_64.zip", "7429b6e5e3d0f99aeef9cbc6859b58fa4683ae7a73965dd08336761164e9b27b"),
        "linux-x86_64": ("glob2-0.11.5.0-linux-x86_64-ubuntu22.04.tar.gz", "22ba2bf9d9bf2d90ef5beb4c190333f86b72796e9a851891913d688295ba233c"),
        "macos-arm64": ("Glob2-0.11.5.0-macos-arm64.dmg", "93c7ea1a8fc8e264f06d49954968d9470c43f060f1ce3b7fdbbdd841ce85b55b"),
        "macos-x86_64": ("Glob2-0.11.5.0-macos-x86_64.dmg", "66cad9bc68a3abc72ec765c83dccf69da679b15fb6b42e70c4cdf59fc50cae7f"),
    },
    "v0.11.4.0": {
        "source_commit": "a766230578dede730be43919240c5c80fafb44fe",
        "windows-x86_64": ("glob2-0.11.4.0-windows-x86_64.zip", "19d5149a64654b82c3197d5d9b8515408236dcf21735bb76160687dc4146467c"),
        "linux-x86_64": ("glob2-0.11.4.0-linux-x86_64-ubuntu22.04.tar.gz", "c5a7544ee2d818e4eac501875c64a4721bd9163e5bfdfa54fddcb93aae5fd0db"),
        "macos-arm64": ("Glob2-0.11.4.0-macos-arm64.dmg", "3cba8a18b1dc7b734d9b1db23057592728dc8f0de802a4e0bf4c8d3968661dbf"),
        "macos-x86_64": ("Glob2-0.11.4.0-macos-x86_64.dmg", "80e76085295007329b2d03dd780e0dfcc09864d382bb4b6aa86c56cf2f93fcf5"),
    },
}


def command(*args):
    return subprocess.check_output(args, cwd=ROOT, text=True).strip()


def version():
    match = VERSION_PATTERN.search((ROOT / "buildsys/build_layout.py").read_text())
    if not match:
        raise ValueError("PACKAGE_VERSION is missing")
    return match.group(1)


def preflight(tag, upstream_ref, source_root=None, reuse_released=False, mode="build"):
    if reuse_released and (mode != "build" or tag not in RELEASES):
        raise ValueError("reviewed released payloads are build-only")
    if not re.fullmatch(r"v[0-9]+(?:\.[0-9]+)+", tag):
        raise ValueError("tag must be vVERSION")
    if tag != f"v{version()}":
        raise ValueError("tag does not match PACKAGE_VERSION")
    head = command("git", "rev-parse", "HEAD")
    upstream = command("git", "rev-parse", f"{upstream_ref}^{{commit}}")
    if reuse_released and RELEASES[tag]["source_commit"] != upstream:
        raise ValueError("public tag differs from reviewed released source")
    subprocess.run(["git", "merge-base", "--is-ancestor", upstream, head], cwd=ROOT, check=True)
    if source_root is not None:
        source_root = Path(source_root).resolve()
        selected = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=source_root, text=True).strip()
        if selected != upstream:
            raise ValueError("source checkout does not match public tag")
        changed = subprocess.check_output(["git", "status", "--porcelain", "--untracked-files=no"],
                                          cwd=source_root, text=True).strip()
        if changed:
            raise ValueError("source checkout contains tracked changes")
        match = VERSION_PATTERN.search((source_root / "buildsys/build_layout.py").read_text())
        if not match or tag != f"v{match.group(1)}":
            raise ValueError("source PACKAGE_VERSION does not match tag")
        return {"tag": tag, "version": match.group(1), "source_commit": upstream,
                "workflow_commit": head}
    # The mirror may carry release workflows, but game source must be identical
    # to the public tag selected for this release.
    game_paths = ("CMakeLists.txt", "cmake", "buildsys", "src", "libs", "third_party", "content",
                  "platforms/macos", "vcpkg.json")
    changed = command("git", "diff", "--name-only", upstream, head, "--", *game_paths)
    if changed:
        raise ValueError(f"game source differs from public tag:\n{changed}")
    return {"tag": tag, "version": version(), "source_commit": upstream,
            "workflow_commit": head}


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def files_in(root):
    for path in sorted(root.rglob("*")):
        if path.is_file():
            yield path


def write_manifest(depot, metadata):
    manifest = depot / "SHA256SUMS.txt"
    info = depot / "gog-build.json"
    info.write_text(json.dumps(metadata, sort_keys=True, indent=2) + "\n")
    with manifest.open("w", encoding="utf-8") as out:
        for path in files_in(depot):
            if path != manifest:
                out.write(f"{sha256(path)}  {path.relative_to(depot).as_posix()}\n")


def verify_manifest(depot, platform):
    manifest = depot / "SHA256SUMS.txt"
    if not manifest.is_file():
        raise ValueError(f"missing manifest: {manifest}")
    listed = set()
    for line in manifest.read_text().splitlines():
        match = re.fullmatch(r"([0-9a-f]{64})  (.+)", line)
        if not match:
            raise ValueError(f"malformed manifest line: {line}")
        relative = Path(match.group(2))
        if relative.is_absolute() or ".." in relative.parts or relative.as_posix() in listed:
            raise ValueError(f"unsafe manifest path: {relative}")
        listed.add(relative.as_posix())
        path = depot / relative
        try:
            path.resolve(strict=True).relative_to(depot.resolve())
        except (FileNotFoundError, ValueError):
            raise ValueError(f"depot path escapes its root: {relative}") from None
        if not path.is_file() or sha256(path) != match.group(1):
            raise ValueError(f"missing or modified depot file: {relative}")
    actual = {p.relative_to(depot).as_posix() for p in files_in(depot) if p != manifest}
    if actual != listed:
        raise ValueError(f"depot inventory differs: {sorted(actual ^ listed)}")
    info = json.loads((depot / "gog-build.json").read_text())
    if info.get("platform") != platform:
        raise ValueError("platform manifest mismatch")
    source_root = (depot / "Glob2.app/Contents/Resources"
                   if platform == "macos" and not info.get("released_payload") else depot)
    source_offer = source_root / "SOURCE.txt"
    source_commit = info.get("source_commit")
    if not source_offer.is_file() or not re.fullmatch(r"[0-9a-f]{40}", source_commit or ""):
        raise ValueError("missing exact Corresponding Source offer")
    if f"https://github.com/Globulation2/glob2/tree/{source_commit}" not in source_offer.read_text():
        raise ValueError("Corresponding Source offer does not match build manifest")
    root = depot / "Glob2.app/Contents/Resources" if platform == "macos" else depot
    if platform == "linux":
        root = depot / "share/glob2"
    reject_retired_assets(root)
    for asset in REQUIRED_ASSETS:
        if not (root / asset).is_file() and not packed_asset(root, asset):
            raise ValueError(f"missing asset: {asset}")
    executable = {"windows": depot / "glob2.exe",
                  "linux": depot / "start.sh",
                  "macos": depot / "Glob2.app/Contents/MacOS/glob2"}[platform]
    if not executable.is_file():
        raise ValueError(f"missing launch file: {executable}")
    if platform != "windows" and not executable.stat().st_mode & stat.S_IXUSR:
        raise ValueError(f"launch file is not executable: {executable}")
    if info.get("released_payload"):
        inventory_file = depot / "RELEASE-INVENTORY.json"
        if not inventory_file.is_file() or sha256(inventory_file) != info.get("release_inventory_sha256"):
            raise ValueError("released payload inventory digest mismatch")
        original = json.loads(inventory_file.read_text())
        if platform == "macos":
            if inventory(depot / "Glob2.app") != original:
                raise ValueError("released Mac bundle inventory changed")
        elif platform == "windows":
            actual_payload = inventory(depot)
            if any(actual_payload.get(path) != entry for path, entry in original.items()):
                raise ValueError("released Windows payload inventory changed")
        else:
            current = inventory(depot)
            for path, entry in original.items():
                mapped = ("bin/glob2" if path == "usr/bin/glob2" else
                          path[4:] if path.startswith("usr/share/glob2/") else
                          "lib/" + path[len("usr/lib/glob2/"):] if path.startswith("usr/lib/glob2/") else None)
                if mapped and (not path.startswith("usr/lib/glob2/") or (mapped in current and "sha256" in entry)):
                    if current.get(mapped) != entry:
                        raise ValueError("released Linux payload inventory changed")
        release = RELEASES.get(info.get("release_tag"), {})
        if (release.get("source_commit") != source_commit or info.get("version") != info.get("release_tag", "v")[1:]
                or tuple(info.get("release_asset", [])) != release.get(platform + "-" + info.get("architecture", ""))):
            raise ValueError("unreviewed released payload provenance")
    return info


def extract_archive(archive, depot, platform):
    if depot.exists():
        raise ValueError(f"output exists: {depot}")
    depot.mkdir(parents=True)
    with tarfile.open(archive, "r:gz") as packed:
        packed.extractall(depot, filter="data")
    return verify_manifest(depot, platform)


def metadata(args, platform):
    return {"platform": platform, "version": args.version,
            "source_commit": args.source_commit,
            "workflow_commit": args.workflow_commit}


def write_source_offer(root, source_commit):
    if not re.fullmatch(r"[0-9a-f]{40}", source_commit):
        raise ValueError("source commit must be a full Git SHA")
    (root / "SOURCE.txt").write_text(
        "Globulation 2 Corresponding Source\n\n"
        "The source code and build scripts for this exact release are available at:\n"
        f"https://github.com/Globulation2/glob2/tree/{source_commit}\n\n"
        "Download the source archive at:\n"
        f"https://github.com/Globulation2/glob2/archive/{source_commit}.tar.gz\n"
    )


def stage_windows(args):
    stage_windows_files(ROOT, args.exe.resolve(), args.runtime.resolve(), args.output.resolve(),
                        args.sdl_runtime.resolve() if args.sdl_runtime else None)
    write_source_offer(args.output, args.source_commit)
    write_manifest(args.output, metadata(args, "windows"))
    verify_manifest(args.output, "windows")


def dependencies(binary, library_path=None):
    env = os.environ.copy()
    if library_path is not None:
        previous = env.get("LD_LIBRARY_PATH")
        env["LD_LIBRARY_PATH"] = str(library_path) + (":" + previous if previous else "")
    result = subprocess.run(["ldd", str(binary)], capture_output=True, text=True, check=True, env=env)
    if "not found" in result.stdout:
        raise ValueError(f"unresolved library in {binary}: {result.stdout}")
    return [(name, Path(path)) for name, path in LIBRARY_PATTERN.findall(result.stdout)]


def stage_linux(args):
    depot = args.output.resolve()
    if depot.exists():
        raise ValueError(f"output exists: {depot}")
    stage = args.stage.resolve()
    executable = stage / "usr/bin/glob2"
    game_data = stage / "usr/share/glob2"
    if not executable.is_file() or not game_data.is_dir():
        raise ValueError("incomplete staged Linux install")
    (depot / "bin").mkdir(parents=True)
    (depot / "share").mkdir()
    (depot / "lib").mkdir()
    shutil.copy2(executable, depot / "bin/glob2")
    shutil.copytree(game_data, depot / "share/glob2", symlinks=True)
    for name in ("COPYING", "docs/assets/source-attribution.md"):
        source_root = Path(getattr(args, "source_root", None) or ROOT)
        shutil.copy2(source_root / name, depot / Path(name).name)
    write_source_offer(depot, args.source_commit)
    launcher = depot / "start.sh"
    launcher.write_text('#!/bin/sh\nset -eu\nroot=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)\n'
                        'export GLOB2_ASSET_DIR="$root/share/glob2"\n'
                        'export LD_LIBRARY_PATH="$root/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"\n'
                        'exec "$root/bin/glob2" "$@"\n')
    launcher.chmod(0o755)
    # Resolve the installed binary's original RPATH before copying dependencies
    # into the depot's flat lib directory used by the launcher.
    queue = [executable]
    seen = set()
    while queue:
        binary = queue.pop()
        for name, path in dependencies(binary, stage / "usr/lib/glob2"):
            if name in seen or name.startswith(SYSTEM_LIBRARY_PREFIXES):
                continue
            if not path.is_file():
                raise ValueError(f"missing linked library: {path}")
            seen.add(name)
            target = depot / "lib" / name
            shutil.copy2(path, target)
            queue.append(path)
    if not any((depot / "lib").glob("libSDL3.so*")):
        raise ValueError("SDL3 runtime was not bundled")
    write_manifest(depot, metadata(args, "linux"))
    verify_manifest(depot, "linux")


def stage_macos(args):
    depot = args.output.resolve()
    if depot.exists():
        raise ValueError(f"output exists: {depot}")
    depot.mkdir(parents=True)
    shutil.copytree(args.app.resolve(), depot / "Glob2.app", symlinks=True)
    if not (depot / "Glob2.app/Contents/Resources/COPYING").is_file():
        raise ValueError("macOS bundle lacks COPYING")
    write_source_offer(depot / "Glob2.app/Contents/Resources", args.source_commit)
    subprocess.run(["codesign", "--force", "--sign", "-", str(depot / "Glob2.app")], check=True)
    write_manifest(depot, metadata(args, "macos"))
    verify_manifest(depot, "macos")


def inventory(root):
    """Record bytes, links and executable modes without dereferencing links."""
    result = {}
    for path in sorted(root.rglob("*")):
        relative = path.relative_to(root).as_posix()
        if path.is_symlink():
            path.resolve(strict=True).relative_to(root.resolve())
            result[relative] = {"link": os.readlink(path)}
        elif path.is_file():
            result[relative] = {"sha256": sha256(path), "mode": stat.S_IMODE(path.stat().st_mode)}
        elif path.is_dir():
            result[relative] = {"directory_mode": stat.S_IMODE(path.stat().st_mode)}
        else:
            raise ValueError("unsupported release payload entry")
    return result


def assert_preserved(original, copied):
    if inventory(original) != inventory(copied):
        raise ValueError("released payload bytes, links or modes changed")


def unpack_release(archive, destination, expected_digest, windows=False):
    if sha256(archive) != expected_digest:
        raise ValueError("public release SHA256 mismatch")
    if destination.exists():
        raise ValueError("release extraction output exists")
    destination.mkdir(parents=True)
    if windows:
        with zipfile.ZipFile(archive) as packed:
            occupied = set()
            for entry in packed.infolist():
                path = PurePosixPath(entry.filename)
                key = path.as_posix().casefold()
                if (not path.parts or path.parts[0] != "Globulation2" or path.is_absolute()
                        or ".." in path.parts or "\\" in entry.filename
                        or any(":" in part for part in path.parts) or key in occupied
                        or stat.S_ISLNK(entry.external_attr >> 16) or entry.flag_bits & 1):
                    raise ValueError("unsafe or duplicate released ZIP member")
                occupied.add(key)
            packed.extractall(destination)
        return destination / "Globulation2"
    with tarfile.open(archive, "r:gz") as packed:
        # Python's data filter permits in-root symlinks/hardlinks, rejects traversal,
        # special files and links escaping the root. Never unpack unverified bytes.
        packed.extractall(destination, filter="data")
    inventory(destination)
    return destination


def preserve_source_offer(depot, source_commit):
    path = depot / "SOURCE.txt"
    if path.exists():
        if source_commit not in path.read_text():
            raise ValueError("released source offer differs; do not overwrite payload")
    else:
        write_source_offer(depot, source_commit)


def ubuntu_runtime_host():
    text = Path("/etc/os-release").read_text()
    values = dict(line.split("=", 1) for line in text.splitlines() if "=" in line)
    if values.get("ID", "").strip('"') != "ubuntu" or values.get("VERSION_ID", "").strip('"') != "22.04":
        raise ValueError("released Linux closure must use Ubuntu 22.04 runtime provenance")
    return {"os_release": text, "github_image_version": os.environ.get("ImageVersion", "")}


def record_host_library(path, depot, records):
    """Keep actual Ubuntu package notices and versions; never infer licence rights."""
    try:
        owners = subprocess.check_output(["dpkg-query", "-S", str(path)], text=True)
    except subprocess.CalledProcessError:
        owners = subprocess.check_output(["dpkg-query", "-S", str(path.resolve())], text=True)
    owner = owners.splitlines()[0].split(": ", 1)[0]
    details = subprocess.check_output(["dpkg-query", "-W", "-f=${Package}\t${Version}\t${source:Package}\t${source:Version}", owner], text=True).split("\t")
    package = details[0]
    notice = UBUNTU_COPYRIGHT_ROOT / package / "copyright"
    if not notice.is_file():
        raise ValueError("missing actual copyright notice for bundled Ubuntu runtime: " + package)
    target = depot / "licenses/ubuntu-runtime" / package / "copyright"
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(notice, target)
    common = []
    references = re.findall(r"/usr/share/common-licenses/([A-Za-z0-9.+-]+)", notice.read_text(errors="replace"))
    # Notices often finish a sentence with the path. Keep version dots (LGPL-2.1),
    # remove only terminal prose periods, and still require the actual file.
    for name in sorted({reference.rstrip(".") for reference in references}):
        actual = COMMON_LICENSE_ROOT / name
        if not actual.is_file():
            raise ValueError("referenced common licence is missing: " + name)
        copied = depot / "licenses/ubuntu-runtime/common-licenses" / name
        copied.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(actual, copied)
        common.append({"name": name, "sha256": sha256(actual)})
    records[path.name] = {"sha256": sha256(path), "package": package, "version": details[1],
                          "source_package": details[2], "source_version": details[3],
                          "copyright_sha256": sha256(notice), "referenced_common_licences": common}


def stage_released(args):
    release = RELEASES.get(args.tag)
    key = args.platform + "-" + args.architecture
    if (not release or key not in release or release["source_commit"] != args.source_commit
            or args.version != args.tag[1:]):
        raise ValueError("release tag/source/architecture lacks reviewed binary pins")
    if args.output.exists():
        raise ValueError("depot output exists")
    asset, digest = release[key]
    with tempfile.TemporaryDirectory(prefix="glob2-gog-released-") as temporary:
        temp = Path(temporary)
        archive = args.archive or temp / asset
        if args.archive is None:
            urllib.request.urlretrieve(f"https://github.com/Globulation2/glob2/releases/download/{args.tag}/{asset}", archive)
        if sha256(archive) != digest:
            raise ValueError("public release SHA256 mismatch")
        original_inventory = None
        host_libraries = {}
        if args.platform == "macos":
            mount = temp / "mount"; mount.mkdir()
            subprocess.run(["codesign", "--verify", "--strict", str(archive)], check=True)
            subprocess.run(["xcrun", "stapler", "validate", str(archive)], check=True)
            subprocess.run(["hdiutil", "attach", str(archive.resolve()), "-readonly", "-nobrowse", "-mountpoint", str(mount)], check=True)
            try:
                app = mount / "Glob2.app"
                original_inventory = inventory(app)
                args.output.mkdir(parents=True)
                subprocess.run(["ditto", str(app), str(args.output / "Glob2.app")], check=True)
                assert_preserved(app, args.output / "Glob2.app")
            finally:
                subprocess.run(["hdiutil", "detach", str(mount)], check=True)
            copied = args.output / "Glob2.app"
            arch = subprocess.check_output(["lipo", "-archs", str(copied / "Contents/MacOS/glob2")], text=True).strip()
            if arch != args.architecture:
                raise ValueError("released Mac architecture differs from candidate label")
            subprocess.run(["codesign", "--verify", "--deep", "--strict", str(copied)], check=True)
            subprocess.run(["xcrun", "stapler", "validate", str(copied)], check=True)
            subprocess.run(["spctl", "--assess", "--type", "execute", str(copied)], check=True)
        else:
            payload = unpack_release(archive, temp / "extracted", digest, args.platform == "windows")
            original_inventory = inventory(payload)
            if args.platform == "windows":
                shutil.copytree(payload, args.output)
                assert_preserved(payload, args.output)
            else:
                host = ubuntu_runtime_host()
                # Existing staging handles closure with the released private libs
                # preferred over the host. It never recompiles or patches the ELF.
                stage_linux(argparse.Namespace(stage=payload, output=args.output, version=args.version,
                    source_commit=args.source_commit, workflow_commit=args.workflow_commit, source_root=args.source_root))
                if sha256(payload / "usr/bin/glob2") != sha256(args.output / "bin/glob2"):
                    raise ValueError("released Linux executable changed")
                assert_preserved(payload / "usr/share/glob2", args.output / "share/glob2")
                private = payload / "usr/lib/glob2"
                for bundled in (args.output / "lib").iterdir():
                    matching = private / bundled.name
                    if matching.is_file():
                        if sha256(matching) != sha256(bundled):
                            raise ValueError("released private library was replaced")
                    else:
                        linked = dict(dependencies(payload / "usr/bin/glob2", private))
                        # Transitive entries are also returned by ldd.
                        if bundled.name not in linked:
                            raise ValueError("cannot establish bundled runtime provenance")
                        record_host_library(linked[bundled.name], args.output, host_libraries)
        # Preserve released payload bytes: additions must never replace them.
        for reserved in ("RELEASE-INVENTORY.json", "gog-build.json", "SHA256SUMS.txt"):
            if args.platform == "windows" and (payload / reserved).exists():
                raise ValueError("depot metadata would overwrite released payload")
        preserve_source_offer(args.output, args.source_commit)
        inv = args.output / "RELEASE-INVENTORY.json"
        inv.write_text(json.dumps(original_inventory, sort_keys=True, indent=2) + "\n")
        info = metadata(args, args.platform)
        info.update(released_payload=True, release_tag=args.tag, release_asset=[asset, digest],
                    architecture=args.architecture, release_inventory_sha256=sha256(inv),
                    ubuntu_runtime=host_libraries, runtime_licence_review_required=bool(host_libraries))
        if args.platform == "linux":
            info["runtime_host"] = host
        write_manifest(args.output, info)
        verify_manifest(args.output, args.platform)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    check = sub.add_parser("preflight")
    check.add_argument("--tag", required=True)
    check.add_argument("--upstream-ref", required=True)
    check.add_argument("--github-output", type=Path)
    check.add_argument("--source-root", type=Path)
    check.add_argument("--reuse-released", action="store_true")
    check.add_argument("--mode", choices=("build", "stage"), default="build")
    for platform in ("windows", "linux", "macos"):
        part = sub.add_parser(f"stage-{platform}")
        part.add_argument("--source-root", type=Path)
        part.add_argument("--output", type=Path, required=True)
        part.add_argument("--version", required=True)
        part.add_argument("--source-commit", required=True)
        part.add_argument("--workflow-commit", required=True)
        if platform == "windows":
            part.add_argument("--exe", type=Path, required=True)
            part.add_argument("--runtime", type=Path, required=True)
            part.add_argument("--sdl-runtime", type=Path)
        elif platform == "linux":
            part.add_argument("--stage", type=Path, required=True)
        else:
            part.add_argument("--app", type=Path, required=True)
    released = sub.add_parser("stage-released")
    released.add_argument("--tag", choices=RELEASES, required=True)
    released.add_argument("--platform", choices=("windows", "linux", "macos"), required=True)
    released.add_argument("--architecture", choices=("x86_64", "arm64"), required=True)
    released.add_argument("--archive", type=Path)
    released.add_argument("--output", type=Path, required=True)
    released.add_argument("--version", required=True)
    released.add_argument("--source-commit", required=True)
    released.add_argument("--workflow-commit", required=True)
    released.add_argument("--source-root", type=Path, required=True)
    verify = sub.add_parser("verify")
    verify.add_argument("--depot", type=Path, required=True)
    verify.add_argument("--platform", choices=("windows", "linux", "macos"), required=True)
    extract = sub.add_parser("extract")
    extract.add_argument("--archive", type=Path, required=True)
    extract.add_argument("--depot", type=Path, required=True)
    extract.add_argument("--platform", choices=("windows", "linux", "macos"), required=True)
    args = parser.parse_args()
    if args.command == "preflight":
        result = preflight(args.tag, args.upstream_ref, args.source_root, args.reuse_released, args.mode)
        if args.github_output:
            with args.github_output.open("a") as out:
                for key, value in result.items():
                    print(f"{key}={value}", file=out)
        print(json.dumps(result, sort_keys=True))
    elif args.command == "verify":
        print(json.dumps(verify_manifest(args.depot, args.platform), sort_keys=True))
    elif args.command == "extract":
        print(json.dumps(extract_archive(args.archive, args.depot, args.platform), sort_keys=True))
    else:
        if args.source_root:
            global ROOT
            ROOT = args.source_root.resolve()
            selected = command("git", "rev-parse", "HEAD")
            if selected != args.source_commit:
                raise ValueError("staging source checkout does not match source commit")
            changed = command("git", "status", "--porcelain", "--untracked-files=no")
            if changed:
                raise ValueError(f"staging source checkout contains tracked changes:\n{changed}")
        globals()[args.command.replace("-", "_")](args)


if __name__ == "__main__":
    main()
