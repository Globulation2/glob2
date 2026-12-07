# macOS build dependency

The native file manager locates bundled runtime assets through SDL's absolute
Resources directory. Command-line map tools preserve the caller's working
directory for input and output paths; they can run outside the source checkout.

Native secure WebSocket support is enabled by default and uses OpenSSL from
Homebrew or MacPorts. The existing application-bundle step copies `libssl`,
`libcrypto`, and their non-system dependencies into `Contents/Frameworks` and
rewrites their install names. Build with `wss=0` when producing a TCP-only
client without OpenSSL or Boost.Beast.

The release bundle includes campaigns, maps, data, scripts, the project license
and third-party asset attribution. Its Info.plist version is set from `PACKAGE_VERSION`
in `buildsys/build_layout.py` before the bundle is signed.

Release `bundle` and `package` builds require CMake and Homebrew codec dependencies
for the pinned PNG/JPEG/WebP SDL_image build. Assets are exported to smaller verified
encodings, dylib aliases retain one canonical copy, and the release executable is
stripped after its matching dSYM is retained under the build's `symbols/` directory.
Keep that directory with release evidence; it is not included in the app or DMG.
See [release asset and bundle sizes](../../docs/development/package-size.md#release-asset-and-bundle-sizes).

Desktop bundles ship the pinned MoltenVK runtime as
`Contents/Frameworks/libMoltenVK.dylib`. This avoids framework symlinks, which
Epic Games Launcher Preview can install as empty files and thereby invalidate
the bundle signature. iOS bundles still use the MoltenVK framework.

## Disk image

`buildsys/dmg.py` makes the direct-download image for both the `package` target and
the signing job (`tools/release/sign_macos.py`). The volume is named `Glob2` and
holds `Glob2.app` beside a link to `/Applications`, in a Finder window with the
toolbar and sidebar hidden, a background showing where to drag the application,
and the application's icon as the volume icon.

Finder reads that window from a `.DS_Store` on the volume, which
[dmgbuild](https://dmgbuild.readthedocs.io) writes directly, without scripting
Finder. Its wheels are hash-pinned in `dmg/requirements.txt`:

```
python3 -m pip install --require-hashes --only-binary=:all: -r platforms/macos/dmg/requirements.txt
```

Released images require it, and the build then mounts the finished image to check
the layout files, the Applications link and that the whole application was copied.
A local `package` build without dmgbuild still links Applications but opens in
Finder's default window, and says so.

The window size and icon places are constants in `buildsys/dmg.py`.
`dmg/render_background.py` draws `dmg/background.png` and `dmg/background@2x.png`
from them; rerun it and commit both images after changing either. Finder draws
icon labels black over a background picture in light and dark mode alike (macOS 15
and 26), while the hint and arrow are white, so keep the background a mid tone that
carries both.
