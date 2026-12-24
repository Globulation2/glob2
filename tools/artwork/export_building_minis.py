#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Derive a building's menu icon (`mini<frame>`) from its HD game sprite.

The build menu, touch palette, event feed and editor draw `miniSprite`, a
separate small frame, not the game sprite. This tool keeps that icon in step
with the building's artwork: the whole HD frame (base and team layers, no
ground shadow) is resized to 4x the icon's existing logical size, and the
classic icon is that HD icon area-averaged, so both show the same picture.

Every classic `mini<frame>` whose game frame is in the HD pack is covered. Run
it after replacing a building's HD frame:

    python3 tools/artwork/export_building_minis.py            # write and register
    python3 tools/artwork/export_building_minis.py --check    # fail if stale

Deterministic, without AI. Needs NumPy and Pillow.
"""
import argparse
import hashlib
import io
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import highres_pack  # noqa: E402

GFX = Path("content/data/gfx")
RECIPE = "building mini icon v1: HD frame resized, classic area-averaged"
CATEGORY = "building-icons"  # see package_runtime.category
SCALE = highres_pack.SCALE


def icon_frames(root=ROOT):
    """Game frames with a menu icon: every classic `mini<frame>` whose `<frame>` is in the HD pack."""
    names = {path.stem.removesuffix("r") for path in (root / GFX).glob("mini*.png")}
    return tuple(sorted(name.removeprefix("mini") for name in names
                        if (root / highres_pack.RUNTIME / f"{name.removeprefix('mini')}.png").exists()
                        or (root / highres_pack.RUNTIME / f"{name.removeprefix('mini')}r.png").exists()))


FRAMES = icon_frames()


def file_sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def _open(path):
    with Image.open(path) as image:
        return np.asarray(image.convert("RGBA"))


def _png(pixels):
    buffer = io.BytesIO()
    Image.fromarray(pixels, "RGBA").save(buffer, format="PNG", optimize=False)
    return buffer.getvalue()


def resize(pixels, size):
    """Lanczos resize in premultiplied alpha, so transparent pixels add no colour fringe."""
    data = pixels.astype(np.float32) / 255.0
    data[..., :3] *= data[..., 3:4]
    bands = [Image.fromarray(data[..., c], "F").resize(size, Image.Resampling.LANCZOS) for c in range(4)]
    return _straight(np.stack([np.asarray(band) for band in bands], -1))


def area_average(pixels):
    """SCALE x SCALE block average in premultiplied alpha."""
    data = pixels.astype(np.float64) / 255.0
    data[..., :3] *= data[..., 3:4]
    h, w = data.shape[:2]
    return _straight(data.reshape(h // SCALE, SCALE, w // SCALE, SCALE, 4).mean((1, 3)))


def _straight(premultiplied):
    alpha = np.clip(premultiplied[..., 3:4], 0, 1)
    colour = np.divide(premultiplied[..., :3], alpha, out=np.zeros_like(premultiplied[..., :3]), where=alpha > 0)
    out = np.concatenate([np.clip(colour, 0, 1), alpha], -1)
    out = np.floor(out * 255.0 + 0.5).astype(np.uint8)
    out[out[..., 3] == 0] = 0
    return out


def compute(frame_id, root=ROOT):
    """{layer file name: (classic pixels, HD pixels)} for the icon of `frame_id`.

    The icon keeps its classic size and takes every layer of the HD game frame."""
    natives = [root / GFX / f"mini{frame_id}{suffix}.png" for suffix in ("", "r")]
    with Image.open(next(path for path in natives if path.exists())) as classic:
        width, height = classic.size
    layers = {}
    for suffix in ("", "r"):
        source = root / highres_pack.RUNTIME / f"{frame_id}{suffix}.png"
        if not source.exists():
            continue
        hd = resize(_open(source), (width * SCALE, height * SCALE))
        layers[f"mini{frame_id}{suffix}.png"] = (area_average(hd), hd)
    return layers


def write(results, root=ROOT):
    """Write the icons and register their HD frames in both pack copies; returns changed paths."""
    production = root / highres_pack.PRODUCTION
    runtime = root / highres_pack.RUNTIME
    manifest_path = production / "pack-metadata/manifest.json"
    manifest = json.loads(manifest_path.read_text())
    rows = highres_pack._read_rows(production / "pack-metadata/frames.txt")
    index = json.loads((production / "package.json").read_text())
    records = {record["runtime"]: record for record in index["files"]}
    tracked = [production / "pack-metadata/manifest.json", production / "pack-metadata/frames.txt",
               production / "package.json"]
    before = {path: path.read_bytes() for path in tracked}
    changed = []

    def put(path, data):
        if not path.exists() or path.read_bytes() != data:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            changed.append(str(path.relative_to(root)))

    tool = {"path": "tools/artwork/export_building_minis.py", "sha256": file_sha(Path(__file__).resolve())}
    for frame_id, layers in results.items():
        mini_id = f"mini{frame_id}"
        entry_layers = []
        for name, (classic, hd) in layers.items():
            # Keep committed encodings whose pixels are already right. A layer the
            # classic icon never had (the swarm site's base) stays HD only, like its game frame.
            native = root / GFX / name
            if native.exists() and not np.array_equal(_open(native), classic):
                put(native, _png(classic))
            relative = f"{CATEGORY}/{name}"
            target = production / relative
            data = target.read_bytes() if target.exists() and np.array_equal(_open(target), hd) else _png(hd)
            put(target, data)
            put(runtime / name, data)
            digest = hashlib.sha256(data).hexdigest()
            height, width = classic.shape[:2]
            entry_layers.append({"file": name, "role": "team" if name.endswith("r.png") else "base",
                                 "sha256": digest, "source_sha256": digest,
                                 "logical_width": width, "logical_height": height,
                                 "original_sha256": file_sha(native) if native.exists() else None})
            record = records.get(name)
            if record is None:
                record = {"runtime": name, "source": relative, "sha256": digest}
                index["files"].append(record)
                records[name] = record
            record.update(source=relative, sha256=digest)
        sources = [tool] + [highres_pack.source_record(highres_pack.RUNTIME / name.removeprefix("mini"), root)
                            for name in layers]
        entry = {"id": mini_id, "width": entry_layers[0]["logical_width"],
                 "height": entry_layers[0]["logical_height"], "scale": SCALE, "recipe": RECIPE,
                 "layers": entry_layers, "sources": sources}
        team = next((layer["file"] for layer in entry_layers if layer["role"] == "team"), "-")
        row = [mini_id, str(entry["width"]), str(entry["height"]), str(SCALE), f"{mini_id}.png", team]
        ids = [frame["id"] for frame in manifest["frames"]]
        row_ids = [r[0] for r in rows]
        if mini_id in ids:
            manifest["frames"][ids.index(mini_id)] = entry
            rows[row_ids.index(mini_id)] = row
        else:
            manifest["frames"].append(entry)
            rows.append(row)
    highres_pack._save_metadata(manifest, rows, index, root)
    changed += [str(path.relative_to(root)) for path in tracked if path.read_bytes() != before[path]]
    return changed


def stale(results, root=ROOT):
    """Icon files whose committed pixels differ from the derived ones, and unregistered icons."""
    out = []
    for frame_id, layers in results.items():
        entry = highres_pack.registered(f"mini{frame_id}", root)
        if entry is None or entry["recipe"] != RECIPE:
            out.append(f"mini{frame_id}: not registered")
        for name, (classic, hd) in layers.items():
            native, pack = root / GFX / name, root / highres_pack.RUNTIME / name
            if native.exists() and not np.array_equal(_open(native), classic):
                out.append(str(native.relative_to(root)))
            if not pack.exists() or not np.array_equal(_open(pack), hd):
                out.append(str(pack.relative_to(root)))
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("frames", nargs="*", default=list(FRAMES), help="game sprite frames (default: all listed)")
    parser.add_argument("--check", action="store_true", help="fail if any icon differs from its derivation")
    args = parser.parse_args()
    unknown = sorted(set(args.frames) - set(FRAMES))
    if unknown:
        parser.error(f"not listed in FRAMES: {unknown}")
    results = {frame_id: compute(frame_id) for frame_id in args.frames}
    if args.check:
        differing = stale(results)
        if differing:
            print("Stale building icons:\n  " + "\n  ".join(differing))
            return 1
        print(f"PASS: {len(results)} building icons match their HD frames")
        return 0
    changed = write(results)
    print(f"{len(results)} building icons; {len(changed)} files changed")
    for path in changed:
        print("  " + path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
