#!/usr/bin/env python3
"""Bundle a MinGW client and the DLLs it actually links for a Windows ZIP."""

import argparse
import hashlib
import os
import json

import shutil
import subprocess
import tempfile
import sys
from pathlib import Path


sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.release.windows_runtime import stage_assets, stage_dlls
from tools.release.archives import zip_archive


def stage(binary, root, original_assets=False, runtime=None, *, sprite_packing="auto", jobs=None):
    if not binary.is_file():
        raise SystemExit(f"missing executable: {binary}")
    if root.exists():
        raise SystemExit(f"stage directory already exists: {root}")
    root.mkdir(parents=True)
    shutil.copy2(binary, root / "glob2.exe")
    if runtime is None:
        # The MSYS2 environment that built the client (/ucrt64) names its own prefix.
        prefix = os.environ.get("MINGW_PREFIX")
        if not prefix:
            raise SystemExit("MINGW_PREFIX is unset; run this from the MSYS2 UCRT64 shell")
        runtime = Path(subprocess.check_output(
            ["cygpath", "-w", prefix + "/bin"], text=True).strip())
    runtimes = [binary.resolve().parent, runtime]
    if prefix := os.environ.get("GLOB2_SDL3_PREFIX"):
        runtimes.insert(0, Path(prefix) / "bin")
    stage_dlls(binary, runtimes, root)
    if not list(root.glob("SDL3*.dll")):
        raise SystemExit("no SDL3 DLLs found in executable dependencies")
    prefix = os.environ.get("GLOB2_RECORDING_PREFIX")
    if not prefix and os.environ.get("GLOB2_SDL3_PREFIX"):
        prefix = str(Path(os.environ["GLOB2_SDL3_PREFIX"]) / "recording")
    notices = (Path(prefix) if prefix else binary.resolve().parent.parent / "recording/prefix") / "share/licenses/recording"
    from buildsys.runtime_assets import sprite_packing_profile
    packing = sprite_packing_profile(sprite_packing, True, notices.is_dir())
    stage_assets(Path.cwd(), root, original_assets, packing=packing, jobs=jobs)
    if notices.is_dir():
        shutil.copytree(notices, root / "licenses/recording")

    return root


def write_manifest(root, output):
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(
        "".join(
            f"{hashlib.sha256(path.read_bytes()).hexdigest()}  {path.relative_to(root).as_posix()}\n"
            for path in sorted(root.rglob("*"))
            if path.is_file()
        ),
        encoding="utf-8",
    )


def package(binary, output, original_assets=False, compression_report=None, *, sprite_packing="auto", jobs=None):
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as temporary:
        root = stage(binary, Path(temporary) / "Globulation2", original_assets, sprite_packing=sprite_packing, jobs=jobs)
        result = zip_archive(root, output)
        if compression_report:
            compression_report.parent.mkdir(parents=True, exist_ok=True)
            compression_report.write_text(json.dumps(result, indent=2) + "\n")
    return output


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("output", type=Path, nargs="?", help="Windows ZIP output")
    parser.add_argument(
        "--compression-report",
        type=Path,
        help="Archive comparison evidence outside the ZIP",
    )
    parser.add_argument(
        "--original-assets",
        action="store_true",
        help="Offline size measurement baseline using original image bytes (not playable)",
    )
    parser.add_argument("--sprite-packing", choices=("auto", "legacy", "webp", "video"), default="auto")
    parser.add_argument("--jobs", type=int, help="Maximum concurrent sprite encoders")
    parser.add_argument("--stage-dir", type=Path, help="Epic BuildPatchTool build root")
    parser.add_argument(
        "--manifest", type=Path, help="hash manifest outside the build root"
    )
    args = parser.parse_args()
    if args.stage_dir:
        if (
            args.output
            or args.compression_report
            or not args.manifest
            or args.manifest.resolve().is_relative_to(args.stage_dir.resolve())
        ):
            parser.error(
                "--stage-dir requires --manifest outside the stage and no ZIP output"
            )
        print(stage(args.binary, args.stage_dir, args.original_assets, sprite_packing=args.sprite_packing, jobs=args.jobs))
        write_manifest(args.stage_dir, args.manifest)
    elif args.output and not args.manifest:
        print(
            package(
                args.binary, args.output, args.original_assets, args.compression_report,
                sprite_packing=args.sprite_packing, jobs=args.jobs
            )
        )
    else:
        parser.error("provide a ZIP output or --stage-dir and --manifest")
