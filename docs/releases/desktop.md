# Desktop publication

Publish native release packages and update their download metadata.


The `.github/workflows/release.yml` package build does not publish; the
publication workflows below call it.
Run `github-release.yml` manually with the existing public `vVERSION` tag to
preflight protected mirror configuration, build from its exact source commit,
sign direct-download packages, submit an internal Play candidate and an
App Store-eligible external TestFlight candidate, and stage a **draft** GitHub
release. `publish-desktop.yml` calls this staging workflow before the optional
Snap stable and Flathub submission workflows. Neither workflow makes the GitHub
release public; only `promote-downloads.yml` can do that after qualification.
`macos-signing-retry.yml` can retry direct Mac signing without rebuilding. Pass
its immutable public tag and the owner-dispatched all-platform source run ID.
It verifies every successful source-context attempt, both successful native Mac
package jobs, and each artifact's GitHub SHA-256 digest before importing signing
credentials. The source run may have failed at signing. Qualification requires the latest attempt of each signing and native Mac package job to succeed; earlier failed attempts do not invalidate a recovered run, because exactly one digest-pinned artifact per architecture is accepted. Every source-context attempt must still succeed. Unexpected contents,
expired artifacts and mixed revisions fail closed. The mirror's reviewed driver
imports the pinned Apple Developer ID G2 intermediate and adds the isolated
keychain to the search list; the selected game source still supplies the app and
its signing checks. The retry uploads only notarized final DMGs and never
publishes a release. Retain the retry run ID with qualification evidence.
After both signed Mac artifacts finish in an all-platform run, dispatch
`macos-downloads-qualification.yml` with its tag and run ID. It checks source-run
provenance and final artifact digests, verifies notarization, Gatekeeper,
architecture and minimum OS, and installs the final bytes outside the checkout
on native Apple Silicon and Intel runners. Both execute the frozen
`test/fixtures/releases/qualification-river.map.gz` fixture with game seed 713,
create a one-tick baseline save in the current format, repeat continuation to
600, save at 300 and resume to 600, then finish a full match and
create a replay. The comparison job rejects any per-tick divergence.
Deep-world traces and snapshot-v3 traces are checked separately at every tick;
result endpoints are matched to their declared checksum algorithm. Save/resume
and repeatability must agree in both formats when snapshot traces are present.
The comparison also requires matching release, CLI, save, network and SDL
versions. Each architecture retains its own compilation timestamp in its report;
that timestamp is not a compatibility identity. Configure
`MACOS_DOWNLOAD_TEAM_ID` only in the mirror's Actions variables; qualification
jobs use no signing or publication credentials. Reports and traces remain CI
artifacts and include package digests, source SHA and verifier/run identities.
Qualification artifacts retain command diagnostics, saves, result JSON and tick
traces even when a native check fails, so failures can be investigated against
the exact signed package without rebuilding it.
Interactive tutorial, audio, editor, updates and online play still require
separate qualification; this workflow does not publish or deploy anything.
Android emulator checks use the reviewed mirror smoke driver to complete audio and hand-preference setup through real input before testing the main menu and lifecycle. The APK build and its assets still come from the immutable public tag.
When restarting all-platform staging after the selected tag has already reached
Google Play internal testing, verify that successful upload job and select
`play_preflight_only` on `github-release.yml` to check Play access without trying
to upload the same version code again. Retain the original upload run as release
evidence; this option does not attest to a new upload or production availability.
Each channel retains a separate manual workflow for retries; no publication
workflow runs on ordinary pushes or pull requests.
Each publication workflow skips every job unless it is manually dispatched
from the release repository's `master` branch by the owner account; the same
check applies to a re-run's initiator. It then
checks its required release-repository secret (and the Flathub fork variable)
and fails if any are missing. `release.yml` is a build-only workflow and does
not use publication credentials.
The release repository permits only an explicit list of SHA-pinned actions.
When changing a release workflow's actions, pin each action to a reviewed
commit and add only that exact reference to the release repository's allowed
actions list before running it there.
The selected public `vVERSION` tag supplies the game source for every
publication build, including Android and iOS submissions. The release mirror's
`master` supplies the reviewed workflow and protected environment configuration;
its HEAD can be newer than the public tag. Publication uses
`tools/release/release.py check --tag` to verify the checked-out public source
and tag identify the same commit; browser publication checks the tag commit and
game version directly. Mirror only reviewed public commits. Review of workflow changes is essential:
the mirror and dispatch gates alone do not make unreviewed code safe to run.
Before tagging a new release, choose an unused version, update
`PACKAGE_VERSION` in `buildsys/build_layout.py`, `vcpkg.json`, and
`platforms/linux/fedora/glob2.spec`, and add its AppStream release notes. Do not move an
existing tag.
Mac package jobs pin Python 3.14.8 and set `PYTHONPATH` to the
checkout so spawned asset encoder workers can import the source helpers.

Build-only runs leave Flatpak off by default because it takes longer to build;
select `build_flatpak` to exercise that recipe. An untagged run builds its other
packages from the mirror checkout and pins the Flatpak recipe to the latest
public source commit contained in that checkout. Tagged publication builds pin
the selected public tag. The GitHub publication run builds Flatpak. The Flatpak recipe comes from the
reviewed mirror workflow revision and pins its game source to the selected public
commit. Its build exposes the source directory on `PYTHONPATH` so spawned asset
encoder workers can import the tagged tools during the build.
Publication also requires matching AppStream release notes and a hosted gameplay
screenshot. The AppStream screenshots and the trailer video are hosted in the
`glob2-marketing` repository, and the metadata pins their URLs to a commit there
so Flathub can mirror stable files. `content/data/screenshots/globulation2-gameplay.png`
is a byte-identical copy of the default (first) screenshot, which `tools/release/release.py`
compares with the hosted file. Confirm the URLs resolve before publication; when
the screenshots change, pin the new commit and replace that copy in the same change. Add
the release notes once the release candidate is settled. The
256x256 and 512x512 application icons are rendered from the vector icon in
`content-src/icons/app/` and are installed with the smaller icon sizes.
Flathub reads the AppStream screenshot from the installed metainfo file. The
Snap Store manages screenshots in its listing separately from `snapcraft.yaml`;
upload `content/data/screenshots/globulation2-gameplay.png` to that listing when the snap
name is registered. Snapcraft imports the same AppStream component ID for the
app's desktop metadata, but `snapcraft upload-metadata` transfers summary,
description and icon only.


## Outputs

Windows installer upgrades retain the registered installation directory by
default, including legacy 32-bit registry entries. An explicit `/D=PATH` overrides
that location; put it last on the installer command line, without quoting the
path even when it contains spaces. Final signed-package checks exercise an
alternate explicit destination and a repair without `/D=`, in addition to
upgrade, uninstall and user-file preservation.

The workflow produces a reproducible source archive and SHA-256 checksum, an
Ubuntu 22.04-built Linux installation archive, a Windows x86-64 ZIP with its
MinGW DLLs, a macOS DMG, Fedora source and binary RPMs, a Flatpak bundle and
pinned build manifest, and a Snap.
It also compiles the source on Debian trixie, Fedora 43, Arch Linux and openSUSE
Tumbleweed. These extra builds check portability; they do not upload into those
distributions' official repositories. The Ubuntu-built archive relies on system
libraries and is labelled for its build baseline. Flatpak and Snap are the
cross-distribution packages.

The source archive is made from the selected Git commit, not uncommitted files.
The release script checks that it contains the build files and essential assets.
The repository carries no `debian/` directory, so Debian's maintained packaging
supplies its own files.
Installed packages are checked for the executable, desktop integration, game
data, maps, campaigns and scripts. Build-only runs (no tag) are dispatched from
the mirror's `master` like every release workflow; publication requires the exact version tag on the checked-out commit. The
source checksum on a build-only run is for testing, not a release announcement.

[Release index](README.md) · [Documentation index](../README.md).

## Steam Windows depot source

Dispatch `steam-windows-package.yml` or `steam-windows-upload.yml` with a
required immutable public `tag`. Reusable packaging callers also pass `tag`.
The workflow resolves that tag in the public repository and pins both the
build and smoke fixture checkouts to its commit. Depot artifacts use the
resolved source SHA, include a checksummed `source-commit.txt`, and the upload
job verifies that identity before SteamPipe runs. Actions transfers the depot
as one `windows.tar.gz` file to avoid extracting tens of thousands of individual
ZIP entries. Both smoke and upload jobs extract it and validate every manifest
entry, accepting the standard sha256sum text and binary markers. The upload creates an
unpublished build; it does not promote a live Steam branch.

### Linux distro packages

The [Linux distro packages workflow](../../.github/workflows/linux-distro-packages.yml)
builds the native packages offered on the Linux downloads page for a released
tag: Arch from the [PKGBUILD](../../platforms/linux/arch/PKGBUILD) on x86-64,
and Debian sid and Ubuntu 26.10 from [`platforms/linux/debian`](../../platforms/linux/debian)
on amd64 and ARM64 runners. To publish, dispatch
[`linux-packages-release.yml`](../../.github/workflows/linux-packages-release.yml)
in the release mirror with `tag` after the release is public: it runs the
build workflow and creates the `linux-packages-vVERSION` release. It reads the
release's source and Linux archive digests from GitHub. It then builds every package
offline against the distro's system libraries, upgrades from the distro's own
glob2, verifies the installed files, and requires the 128-tick checksum of
`content/games/gd-small-2ai.game.gz` to match the official Linux archive's.
Finally it checks that removal keeps the player profile. The Debian source package is generated
from the in-repository `debian/` directory, the release tarball and the pinned
encoder source component. A changelog entry is added for a new version. Pull
requests that touch the recipes build the PKGBUILD's version without
publishing. After publishing, point the website's Linux download data at the
new release; openSUSE Tumbleweed is built and signed separately in the
project's OBS home project.
