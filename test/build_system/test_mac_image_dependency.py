"""Mac release dependency identity and canonical bundle aliases."""

import os
import shutil
import struct
import sys
import tempfile
from pathlib import Path
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "buildsys"))
import mac_image_dependency as lean
import addDependentLibsToBundle as bundle
import dmg


class MacImageTests(unittest.TestCase):
    def test_identity_ignores_unrelated_libraries_and_hashes_shared_files_once(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            library = root / "libcodec.dylib"
            library.write_bytes(b"codec")
            (root / "libmain.a").write_bytes(b"static shim")
            unrelated = root / "libunrelated.dylib"
            unrelated.write_bytes(b"other")

            def pkg_config(command, **kwargs):
                return {
                    "--modversion": "1.0",
                    "--variable=libdir": str(root),
                    "--libs-only-l": "-lcodec -lmain",
                    "--libs-only-L": "",
                }[command[1]]

            with patch.object(lean.subprocess, "check_output", side_effect=pkg_config):
                with patch.object(lean, "digest", wraps=lean.digest) as hash_file:
                    first = lean.dependency_identity()
                    self.assertEqual(hash_file.call_count, 2)
                unrelated.write_bytes(b"unrelated update")
                self.assertEqual(first, lean.dependency_identity())
                library.write_bytes(b"codec update")
                self.assertNotEqual(first, lean.dependency_identity())

    def test_only_required_codecs_and_saving_are_enabled(self):
        options = lean.lean_options()
        for name in lean.CODECS:
            self.assertIn(
                "-DSDLIMAGE_"
                + name
                + "="
                + ("ON" if name in ("PNG", "JPG", "WEBP") else "OFF"),
                options,
            )
        self.assertIn("-DSDLIMAGE_DEPS_SHARED=OFF", options)
        self.assertIn("-DSDLIMAGE_PNG_SAVE=ON", options)
        self.assertIn("-DSDLIMAGE_WEBP_SAVE=OFF", options)

    def test_corrupted_dependency_rejected(self):
        import json, hashlib

        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "lib").write_bytes(b"original")
            (root / "manifest.json").write_text(
                json.dumps(
                    dict(
                        identity={"v": 1},
                        files={"lib": hashlib.sha256(b"original").hexdigest()},
                    )
                )
            )
            self.assertTrue(lean.verified(root, {"v": 1}))
            (root / "lib").write_bytes(b"changed")
            self.assertFalse(lean.verified(root, {"v": 1}))

    def test_aliases_resolve_to_one_real_file_even_with_spaces(self):
        with tempfile.TemporaryDirectory(prefix="library aliases ") as temp:
            root = Path(temp)
            real = root / "libSDL3.0.dylib"
            real.write_bytes(b"library")
            alias = root / "libSDL3.dylib"
            alias.symlink_to(real.name)
            resolved = {}
            visited = []
            with patch.object(
                bundle.subprocess, "check_output", return_value="header\n"
            ) as check:
                bundle.libDependencies(str(alias), resolved, visited, [], [str(root)])
                bundle.libDependencies(str(real), resolved, visited, [], [str(root)])
                self.assertEqual(set(resolved.values()), {str(real.resolve())})
                self.assertEqual(
                    check.call_args.args[0], ["otool", "-L", str(real.resolve())]
                )

    def test_missing_dependency_is_fatal(self):
        with self.assertRaises(RuntimeError):
            bundle.libDependencies("@rpath/absent.dylib", {}, [], [], [])

    def test_rpath_dependency_resolves_in_an_intel_homebrew_prefix(self):
        # Intel Homebrew lives in /usr/local; brotli 1.2.1 names its sibling
        # libraries by @rpath, so the Cellar there must be searched too.
        with tempfile.TemporaryDirectory() as temp:
            prefix = Path(temp)
            lib = prefix / "Cellar" / "brotli" / "1.2.1" / "lib"
            lib.mkdir(parents=True)
            (prefix / "lib").mkdir()
            common = lib / "libbrotlicommon.1.dylib"
            common.write_bytes(b"library")
            dirs = bundle.homebrewLibDirs([str(prefix)])
            self.assertEqual(dirs, [str(prefix / "lib"), str(lib)])
            resolved = {}
            with patch.object(bundle.subprocess, "check_output", return_value="header\n"):
                bundle.libDependencies(
                    "@rpath/libbrotlicommon.1.dylib", resolved, [], [], dirs
                )
            self.assertEqual(
                resolved, {"@rpath/libbrotlicommon.1.dylib": str(common.resolve())}
            )
            with patch.dict(os.environ, {"HOMEBREW_PREFIX": str(prefix)}):
                self.assertIn(str(prefix), bundle.homebrewPrefixes())

    def test_plain_disk_image_keeps_library_aliases_and_links_applications(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            app = root / "Glob2.app"
            app.mkdir()
            (app / "libSDL3.0.dylib").write_bytes(b"library")
            (app / "libSDL3.dylib").symlink_to("libSDL3.0.dylib")
            volumes = []

            def inspect(command, **kwargs):
                folder = Path(command[command.index("-srcfolder") + 1])
                self.assertEqual(os.readlink(folder / "Applications"), "/Applications")
                stage = folder / "Glob2.app"
                self.assertTrue((stage / "libSDL3.dylib").is_symlink())
                self.assertEqual((stage / "libSDL3.dylib").read_bytes(), b"library")
                volumes.append(command[command.index("-volname") + 1])

            with patch.object(dmg, "layout_tool", side_effect=ImportError), \
                    patch.object(dmg.subprocess, "run", side_effect=inspect):
                dmg.create_dmg(root / "release.dmg", app)
                with self.assertRaises(ImportError):
                    dmg.create_dmg(root / "release.dmg", app, require_layout=True)
            self.assertEqual(volumes, ["Glob2"])

    def test_disk_image_layout_places_both_icons_on_the_committed_background(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            app = root / "Glob2.app"
            app.mkdir()
            built = []
            tool = Mock(build_dmg=lambda image, volume, settings: built.append((image, volume, settings)))
            with patch.object(dmg, "layout_tool", return_value=tool), patch.object(dmg, "verify") as verify:
                dmg.create_dmg(root / "out/release.dmg", app, require_layout=True)
            (image, volume, settings), = built
            self.assertEqual((image, volume), (str((root / "out/release.dmg").resolve()), "Glob2"))
            verify.assert_called_once_with((root / "out/release.dmg").resolve(), app)
            self.assertEqual(settings["files"], [str(app)])
            self.assertEqual(settings["symlinks"], {"Applications": "/Applications"})
            self.assertEqual(set(settings["icon_locations"]), {"Glob2.app", "Applications"})
            self.assertTrue(Path(settings["icon"]).is_file())
            # The arrow is drawn for these places: the two icons share a row inside the window.
            (left, row), (right, other_row) = dmg.APP_PLACE, dmg.APPLICATIONS_PLACE
            self.assertEqual(row, other_row)
            self.assertLess(dmg.ICON_SIZE / 2, left)
            self.assertLess(left + dmg.ICON_SIZE, right)
            self.assertLess(right + dmg.ICON_SIZE / 2, dmg.CONTENT_SIZE[0])
            # dmgbuild pairs background.png with background@2x.png; each must cover the content.
            background = Path(settings["background"])
            for scale, name in ((1, background.name), (2, "background@2x.png")):
                header = (background.parent / name).read_bytes()[:24]
                self.assertEqual(header[:8] + header[12:16], b"\x89PNG\r\n\x1a\nIHDR")
                width, height = struct.unpack(">II", header[16:24])
                self.assertEqual(width, dmg.CONTENT_SIZE[0] * scale)
                self.assertGreaterEqual(height, dmg.CONTENT_SIZE[1] * scale)

    def test_finished_disk_image_must_hold_the_layout_and_the_whole_application(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            app = root / "Glob2.app"
            (app / "Contents/MacOS").mkdir(parents=True)
            (app / "Contents/MacOS/glob2").write_bytes(b"binary")
            (app / "Contents/caf\u00e9.map").write_bytes(b"map")
            (app / "Contents/alias").symlink_to("MacOS")

            def attach(spoil):
                def run(command, **kwargs):
                    if command[1] == "attach":
                        mount = Path(command[command.index("-mountpoint") + 1])
                        self.assertIn("-readonly", command)
                        shutil.copytree(app, mount / "Glob2.app", symlinks=True)
                        # HFS+ hands back decomposed names.
                        (mount / "Glob2.app/Contents/caf\u00e9.map").rename(mount / "Glob2.app/Contents/cafe\u0301.map")
                        (mount / "Applications").symlink_to("/Applications")
                        for name in dmg.LAYOUT_FILES:
                            (mount / name).write_bytes(b"layout")
                        spoil(mount)
                    return Mock(returncode=0)
                return run

            cases = (
                (lambda mount: None, None),
                (lambda mount: (mount / ".DS_Store").unlink(), "lacks .DS_Store"),
                (lambda mount: (mount / "Applications").unlink(), "no link to /Applications"),
                (lambda mount: (mount / "Glob2.app/Contents/MacOS/glob2").write_bytes(b"bin"), "complete copy"),
                (lambda mount: (mount / "Glob2.app/Contents/alias").unlink(), "complete copy"),
            )
            for spoil, message in cases:
                with self.subTest(message=message), patch.object(dmg.subprocess, "run", side_effect=attach(spoil)) as run:
                    if message is None:
                        dmg.verify(root / "release.dmg", app)
                    else:
                        with self.assertRaisesRegex(ValueError, message):
                            dmg.verify(root / "release.dmg", app)
                    self.assertEqual(run.call_args.args[0][:2], ["hdiutil", "detach"])

if __name__ == "__main__":
    unittest.main()
