#!/usr/bin/env python3
"""Generate qualified public download metadata from the final signed package bytes."""

import argparse
import hashlib
import json
import re
import subprocess
import tempfile
from pathlib import Path
from urllib.parse import quote

try:
    from . import qualification
except ImportError:
    import qualification


ROOT = Path(__file__).resolve().parents[2]
REQUIRED = {
    ("windows", "x86_64", "exe"), ("windows", "x86_64", "zip"),
    ("macos", "arm64", "dmg"), ("macos", "x86_64", "dmg"),
    *(("linux", "x86_64", kind) for kind in ("tar.gz", "rpm", "flatpak", "snap")),
    *(("android", arch, "apk") for arch in ("arm64", "armv7", "x86_64")),
}


def validate_client_build(build):
    if not isinstance(build, dict) or build.get('role') != 'client' or build.get('client_profile') != 'free' or build.get('mode') != 'release':
        raise ValueError('staged packages require a free release clientBuild')
    if any(build.get(key) for key in ('dev_fast', 'pch', 'unity')):
        raise ValueError('development builds cannot be published')
    features = build.get('client_features')
    if not isinstance(features, dict) or set(features) != {'commander', 'authoring_links', 'community_ai', 'community_generators'}:
        raise ValueError('clientBuild requires every resolved client feature')
    if any(type(value) is not bool for value in features.values()) or features['commander'] or features['authoring_links']:
        raise ValueError('free launch packages cannot enable Commander or authoring links')
    if build.get('distribution') not in {'direct', 'browser', 'steam', 'epic', 'google_play', 'app_store', 'microsoft', 'amazon', 'china'}:
        raise ValueError('clientBuild requires a recognized distribution')


def artifact_digests(path):
    sha256 = hashlib.sha256()
    sha384 = hashlib.sha384()
    with path.open("rb") as artifact:
        for block in iter(lambda: artifact.read(1024 * 1024), b""):
            sha256.update(block)
            sha384.update(block)
    return {"sha256": sha256.hexdigest(), "sha384": sha384.hexdigest()}


def file_metadata(directory, filename, base_url):
    if not isinstance(filename, str) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._+-]*", filename):
        raise ValueError("artifact filename must be a plain safe basename")
    path = directory / filename
    if path.is_symlink() or not path.is_file() or path.stat().st_size == 0:
        raise ValueError(f"artifact must be a nonempty regular file: {filename}")
    return {"filename": filename, "sizeBytes": path.stat().st_size,
            **artifact_digests(path), "url": base_url + quote(filename, safe="")}


def generate(directory, inventory, evidence, tag, source_commit, repository="Globulation2/glob2", staged=False):
    if not re.fullmatch(r"v[0-9]+(?:\.[0-9]+)+", tag):
        raise ValueError("release tag must be v followed by a numeric version")
    if not re.fullmatch(r"[0-9a-f]{40}", source_commit):
        raise ValueError("source commit must be a full lowercase Git SHA")
    if repository != "Globulation2/glob2":
        raise ValueError("public downloads must target Globulation2/glob2")
    if not isinstance(inventory, dict) or inventory.get("schemaVersion") != (2 if staged else 1) or inventory.get("sourceCommit") != source_commit:
        raise ValueError("inventory schemaVersion/sourceCommit must match the release")
    packages = inventory.get("packages")
    sources = inventory.get("sources", [])
    if not isinstance(packages, list) or not isinstance(sources, list):
        raise ValueError("inventory packages and sources must be arrays")
    if not sources:
        raise ValueError("at least one source archive is required")
    base = f"https://github.com/{repository}/releases/download/{quote(tag, safe='')}/"
    seen_files, seen_identities, output_packages, output_sources = set(), set(), [], []
    for descriptor in packages:
        if not isinstance(descriptor, dict):
            raise ValueError("package descriptor must be an object")
        identity = tuple(descriptor.get(key) for key in ("platform", "architecture", "format"))
        if not all(isinstance(value, str) for value in identity):
            raise ValueError("package platform, architecture and format must be strings")
        if identity not in REQUIRED or identity in seen_identities:
            raise ValueError(f"unsupported or duplicate package identity: {identity}")
        seen_identities.add(identity)
        minimum = descriptor.get("minimumOs")
        if not isinstance(minimum, str) or not minimum.strip():
            raise ValueError("package minimumOs is required")
        metadata = file_metadata(directory, descriptor.get("filename"), base)
        if not metadata["filename"].endswith("." + identity[2]):
            raise ValueError("package filename extension must match its format")
        if metadata["filename"] in seen_files:
            raise ValueError("duplicate artifact filename")
        seen_files.add(metadata["filename"])
        item = {**{key: descriptor[key] for key in ("platform", "architecture", "format", "minimumOs")}, **metadata}
        if staged:
            build = descriptor.get("clientBuild")
            validate_client_build(build)
            if build.get('target') != ('android' if identity[0] == 'android' else 'native'):
                raise ValueError('clientBuild target does not match selected package')
            item["clientBuild"] = build
        if "dependencies" in descriptor:
            dependencies = descriptor["dependencies"]
            if not isinstance(dependencies, list) or not all(isinstance(value, str) and value.strip() for value in dependencies):
                raise ValueError("dependencies must be nonempty strings")
            item["dependencies"] = dependencies
        output_packages.append(item)
    if staged and not seen_identities:
        raise ValueError("staged release requires at least one playable package")
    if not staged and seen_identities != REQUIRED:
        raise ValueError(f"missing required packages: {sorted(REQUIRED - seen_identities)}")
    for descriptor in sources:
        if not isinstance(descriptor, dict):
            raise ValueError("source descriptor must be an object")
        metadata = file_metadata(directory, descriptor.get("filename"), base)
        if metadata["filename"] in seen_files:
            raise ValueError("source archive must be distinct from playable packages")
        if not metadata["filename"].endswith((".tar.gz", ".tar.xz", ".zip")):
            raise ValueError("source artifact must be an archive")
        seen_files.add(metadata["filename"])
        output_sources.append(metadata)
    digests = {item["filename"]: item["sha256"] for item in output_packages + output_sources}
    summary = qualification.validate(evidence, tag, source_commit, digests, output_packages if staged else None)
    return {"schemaVersion": 2 if staged else 1, "version": tag[1:], "tag": tag, "sourceCommit": source_commit,
            "releaseNotesUrl": f"https://github.com/{repository}/releases/tag/{tag}",
            "qualification": summary,
            "packages": sorted(output_packages, key=lambda p: (p["platform"], p["architecture"], p["format"])),
            "sources": sorted(output_sources, key=lambda p: p["filename"])}


def validate_checkout(tag, source_commit):
    def git(*args):
        return subprocess.check_output(["git", *args], cwd=ROOT, text=True, stderr=subprocess.PIPE).strip()
    if git("rev-parse", "HEAD") != source_commit or git("rev-parse", f"refs/tags/{tag}^{{commit}}") != source_commit:
        raise ValueError("checkout HEAD and immutable release tag must identify sourceCommit")
    version = re.search(r'^PACKAGE_VERSION = "([0-9.]+)"$', (ROOT / "buildsys/build_layout.py").read_text(), re.MULTILINE)
    if not version or tag != "v" + version[1]:
        raise ValueError("release tag must match PACKAGE_VERSION")


def atomic_write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent, delete=False) as output:
        temporary = Path(output.name)
        output.write(text)
    temporary.replace(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--staged", action="store_true", help="Qualify only the explicit schema-2 inventory cohort")
    parser.add_argument("--artifacts", required=True, type=Path)
    parser.add_argument("--inventory", required=True, type=Path)
    parser.add_argument("--qualification", required=True, type=Path)
    parser.add_argument("--tag", required=True)
    parser.add_argument("--source-commit", required=True)
    parser.add_argument("--repository", default="Globulation2/glob2")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--checksums", type=Path)
    parser.add_argument("--require-signed-inventory", action="store_true", help="Require final-byte digests and tag in the inventory used for signing")
    args = parser.parse_args()
    try:
        validate_checkout(args.tag, args.source_commit)
        inventory = json.loads(args.inventory.read_text())
        manifest = generate(args.artifacts, inventory,
                            json.loads(args.qualification.read_text()), args.tag,
                            args.source_commit, args.repository, staged=args.staged)
        if args.require_signed_inventory:
            expected = {item['filename']: (item['sha256'], item['sha384']) for item in manifest['packages'] + manifest['sources']}
            if inventory.get('tag') != args.tag or any((item.get('sha256'), item.get('sha384')) != expected[item['filename']]
                    for item in inventory['packages'] + inventory['sources']):
                raise ValueError('inventory tag or digest differs from qualified packages')
        atomic_write(args.output, json.dumps(manifest, indent=2) + "\n")
        if args.checksums:
            files = manifest["packages"] + manifest["sources"]
            atomic_write(args.checksums, "".join(f"{item['sha256']}  {item['filename']}\n" for item in sorted(files, key=lambda p: p["filename"])))
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"downloads manifest rejected: {error}\n")
    print(f"qualified downloads manifest: {args.output}")


if __name__ == "__main__":
    main()
