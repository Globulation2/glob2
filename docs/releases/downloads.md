# Qualify releases and publish downloads

Qualification gates and authoritative download manifests.

## Release qualification

Build success is a packaging check, not a release approval. Before a stable
publication, inspect the installed packages on actual desktop sessions, test
Flatpak and Snap on multiple distributions, check save continuity and replay/
network version gates, compare cross-platform simulation checksums for any
simulation changes, and play the release candidate. Retain the resulting files
and logs under `artifacts/` and attach review evidence to the release PR.

### Crash reports before promotion

Before promoting a release to a wider audience (staged downloads to stable, a
Play or TestFlight test track to production, a rollout percentage increase),
check **Admin → Crashes → Releases** and Google Play vitals, then run the
[crash gate](../multiplayer/crash-reports.md#promotion-gate):

```sh
CRASH_SYMBOL_UPLOAD_TOKEN=… python3 tools/release/crash_gate.py --version VERSION
```

It exits 0 on pass, 1 on fail (crash-free sessions more than 0.5 points below
the previous release, or an untriaged crash group new in this release among
its five most affecting installs) and 2 while the release has fewer than 1000
opted-in sessions. Triage or fix what fails it; do not promote on
`--allow-insufficient` without saying so in the release notes for maintainers.

The store promotions run the gate themselves, with the gate script from the
mirror's revision rather than the tag: `android-play-internal.yml` on the
`production` track, and `ios-production.yml` and `mac-app-store-production.yml`
at `submit` and `publish`. A failing or undecided gate stops the workflow before
it touches the store. Their `allow_insufficient_crash_data` input passes
`--allow-insufficient`. Tags cut before crash reporting (no
`src/app/CrashCapture.h`) skip the gate. Each of those environments
(`google-play-production`, `ios-testflight`, `mac-app-store`) holds
`CRASH_SYMBOL_UPLOAD_TOKEN`. Staged downloads and rollout percentages are still
checked by hand.


## Qualified downloads manifest

The all-platform launch gate requires Windows x64 installer and portable ZIP,
separate Intel and Apple Silicon DMGs, Linux x64 tarball/RPM/Flatpak/Snap,
and signed ARM64/ARMv7/x86-64 Android APKs. Google Play and iPhone/iPad App
Store listings must be publicly available in production. TestFlight, internal
tracks and successful CI builds do not satisfy these requirements. Supplemental
stores can be added after independently verifying their listings. Missing
publisher verification, signing credentials, real-device evidence or store
acceptance blocks that channel's launch; never fabricate an approval to unblock automation.

Signing, submission and publication run only from the release mirror; public
release assets remain on `Globulation2/glob2`. Windows uses Azure Artifact
Signing public trust with mirror/environment-bound GitHub OIDC, publisher
identity verification, and timestamped signatures on the game, every bundled DLL
and the installer; Smart App Control can block a signed game that loads an
unsigned DLL. Direct Mac DMGs use a
Developer ID Application identity, hardened runtime, notarization and stapling,
separate from Mac App Store credentials, and open in the laid-out window described in
[disk image](../../platforms/macos/README.md#disk-image). Android sideload packages use a
permanent backed-up key separate from development and Play upload keys. Keep
signing material and private qualification records in protected mirror
environments or external secret storage, never Git or public artifacts.
Android channels with different keys cannot update one another: back up saves,
uninstall, then install the other channel. Preserve application identities and
save paths across releases.

Configure protected mirror environments before dispatch: `windows-signing`
requires Azure signing endpoint/account/profile, verified publisher identity and
GitHub OIDC restricted to the mirror signing environment; `macos-developer-id`
requires the Developer ID certificate identity and notarization authentication,
separate from App Store signing; `android-sideload` requires the permanent key,
passwords, alias and pinned certificate SHA-256. Configuration alone does not
establish installed-package qualification or public mobile store acceptance.

For staging, dispatch `github-release.yml` from mirror `master` as the owner
with the existing public tag. For public visibility, dispatch
`promote-downloads.yml` with that same `tag`, an HTTPS `qualification_url`
pointing to the reviewed JSON, and its exact `qualification_sha256`. The
protected `github-release` environment gates the publication token. Promotion
checks the tagged checkout, downloads the draft packages/inventory, verifies the
reviewed JSON digest and generates the manifest from final bytes before setting
`--draft=false`. Interrupted promotion retries reuse identical metadata and
reject changed metadata; they do not replace stable package bytes. Keep private
evidence retrieval URLs free of embedded credentials; GitHub run inputs are
visible to people with repository access.

`tools/release/downloads_manifest.py` generates `downloads-manifest.json` and an
optional checksum inventory from the **final** signed/notarized file bytes. It
requires the checkout HEAD, local immutable version tag and source commit to
match, and the tag to match `PACKAGE_VERSION`. The publication workflow must
also fetch and verify the tag against public upstream before running this
command. Do not move tags or replace files attached to a published stable tag.

```sh
python3 tools/release/downloads_manifest.py \
  --artifacts artifacts/release-final \
  --inventory artifacts/release-inventory.json \
  --qualification artifacts/release-qualification.json \
  --tag vVERSION --source-commit FULL_PUBLIC_COMMIT_SHA \
  --output artifacts/release-final/downloads-manifest.json \
  --checksums artifacts/release-final/SHA256SUMS
```

Both download promotion workflows require a detached ML-DSA-87 signature over
the exact bytes of `downloads-manifest.json`, including the version, commit and
package hashes. Generate a dedicated release key with OpenSSL 3.5 or later in
a private directory:

```sh
umask 077
openssl genpkey -algorithm ML-DSA-87 -out release-private.pem
openssl pkey -in release-private.pem -pubout -out release-public.pem
```

In the protected `github-release` environment set secret `RELEASE_MLDSA_PRIVATE_KEY`
to the private PEM and variable `RELEASE_MLDSA_PUBLIC_KEY` to the public PEM.
The same public key must be pinned in the website import and itch-release environments. Staging signs the tag, source commit and package hashes in `package-inventory.json`; qualified promotion also signs `downloads-manifest.json`. Missing keys or invalid signatures block publication.
Distribute the public key or its fingerprint to downloaders over an independently
trusted channel. To verify a download, verify the manifest with the trusted
key, check its release tag, then compare the package SHA-384 with its signed entry:

```sh
openssl pkeyutl -verify -pubin -inkey release-public.pem -rawin \
  -in downloads-manifest.json -sigfile downloads-manifest.json.sig
```

The inventory is a JSON object with `schemaVersion: 1`, `sourceCommit`,
`packages` and `sources`. Each package explicitly declares `platform`,
`architecture`, `format`, `minimumOs` and `filename`; Linux packages may include
`dependencies`, an array of installation prerequisites. Filenames are plain
basenames, not paths. Supported identities are Windows `x86_64` with `exe` and
`zip`; macOS `arm64` and `x86_64` with `dmg`; Linux `x86_64` with `tar.gz`,
`rpm`, `flatpak` and `snap`; Android `arm64`, `armv7` and `x86_64` with `apk`.
At least one source entry is required; each declares `filename` and must remain
distinct from playable packages. Set minimum OS and dependencies from actual
build/installed-package qualification, not the runner's name alone. Mac launch builds target macOS 15+;
Linux tarballs document their tested Ubuntu baseline and RPMs their target
Fedora version.

The private qualification JSON uses `schemaVersion: 1`, `tag`, `sourceCommit`,
a named `reviewedBy`, a past timezone-qualified ISO `reviewedAt`, and an HTTPS
`evidenceUrl` accessible to reviewers. Its `artifacts` object maps every package
and source filename to its final SHA-256, with no omitted or extra files. Its
`platforms` object requires literal true assertions for Windows `signed` and
`tested`; macOS `signed`, `notarized` and `tested`; Linux `tested`; Android
`signed` and `tested`; and iOS `tested`. Its `compatibility` object requires
`simulationChecksumsMatch`, `saveLoad`, `replayNetwork` and `onlinePlay`, each
literal true. Its `testedTargets` object requires literal true entries for
`windows-x86_64`, `macos-arm64`, `macos-x86_64`, `linux-flatpak`, `linux-snap`,
`linux-tar.gz`, `linux-rpm`, `android-arm64`, `android-armv7`, `android-x86_64`,
`ios-iphone` and `ios-ipad`. Each target attests to installation and gameplay
qualification of that package/architecture/device, not merely a successful
build. Set these only after review of evidence identifying the selected commit, artifact digests, devices, OS/toolchains, commands and limits.

The `stores` object requires both `googlePlay` and `appStore` entries, each
containing a verified HTTPS production listing `url` and `production: true`.
The Google Play listing must identify `org.globulation2.glob2`.
These are reviewed availability attestations, not automatic store API checks.
Review clean install/update, tutorial/full match, audio, saves, editor, online
play and mobile lifecycle/input on clean desktops, both Mac architectures,
representative Linux distributions, Android ARM devices and x86-64 emulator,
and an iPhone and iPad. Compare simulation checksums across architectures and
exercise the existing save, replay and network acceptance gates. Retain symbols,
logs, screenshots and qualification records outside source control.

The public manifest contains `schemaVersion`, `version`, `tag`, `sourceCommit`,
`releaseNotesUrl`, `qualification`, `packages` and `sources`. Package descriptors
receive final `sizeBytes`, `sha256`, `sha384` and immutable release `url`. Source entries
receive the same file metadata separately. Public qualification contains only
`qualified: true`, the matching `sourceCommit`, and production store URLs; it
omits private reviewer/evidence metadata. Validation failures preserve the
previous manifest file. Publish this manifest only after every gate passes;
a reviewed website metadata PR then imports it without filename guessing or
runtime GitHub requests. Stage packages as a draft while awaiting store review.

[Release index](README.md) · [Documentation index](../README.md).

## Staged free launch

A free launch may publish an explicitly selected cohort without waiting for
unselected platforms or mobile store acceptance. The schema-1 all-platform gate
above remains strict. Schema 2 and `--staged` are an independent path: every
selected package must still meet its signing, installation/gameplay and
compatibility checks. Browser, Steam, Epic and mobile store publication retain
their own existing workflows and qualification; this cohort path publishes
selected direct-download packages only.

Build each selected package from the same immutable public version tag using
`release=1 client_profile=free`. Capture the producer's `identity.json`, finish
signing/notarization, then collect the final package bytes plus tagged source
archive into a clean directory. Create a JSON object mapping selected identities
(such as `macos:arm64:dmg`) to those captured build identities:

```sh
python3 tools/release/stage_downloads.py \
  --artifacts artifacts/free-final --tag vVERSION \
  --source-commit FULL_PUBLIC_COMMIT_SHA \
  --package macos:arm64:dmg --client-builds artifacts/client-builds.json
python3 tools/release/downloads_manifest.py --staged \
  --artifacts artifacts/free-final \
  --inventory artifacts/free-final/package-inventory.json \
  --qualification artifacts/free-qualification.json \
  --tag vVERSION --source-commit FULL_PUBLIC_COMMIT_SHA \
  --output artifacts/free-final/downloads-manifest.json
```

Staged inventories and qualification use `schemaVersion: 2`. Every package has
`clientBuild` containing its resolved free release identity and all four
`client_features` booleans. Commander and authoring links must be false;
development/PCH/unity flags must be absent or false. Qualification adds
`clientBuilds`, mapping each package filename to that exact identity. Its
`artifacts` still describes every final package and source archive SHA-256.
`platforms` requires gates for selected platforms; `testedTargets` requires the
corresponding selected architectures/formats. All four compatibility assertions
remain mandatory. `stores` may be `{}`; including a store requires its actual
production listing and device qualification. Omitted channels are unavailable,
not qualified by another platform's evidence.

Dispatch `publish-free-cohort.yml` on mirror master after reviewer qualification.
Supply HTTPS URLs and reviewed SHA-256 values for the final tar.gz bundle and
schema-2 qualification. The bundle contains only flat regular files: selected
packages, source archives and `package-inventory.json` (exclude generated
manifest/checksums; the workflow regenerates them). It verifies the immutable
source tag, exact bytes and profiles before accessing the publication token.
The public manifest declares `qualification.scope: staged` and its selected
`testedTargets`; download consumers must accept schema 2 and display only its
listed packages and stores. The current website importer supports release schema 1. A newer stable schema-2 cohort stops the import and leaves the reviewed snapshot in place. Coordinate website support before publishing a cohort intended for the downloads page.

A published cohort is immutable. Later cohorts need a new version and matching
new tag; never add bytes to a published tag. Retries may resume only an identical
unpublished draft. This workflow prepares publication; it does not submit a
store build, deploy instance configuration or supply missing qualification.

## Public wiki release maintenance

The English wiki's **Download and Install**, **Changes** and **Older Releases**
contain bounded `glob2-release-sync:begin` / `glob2-release-sync:end` sections.
`tools/release/sync_wiki.py` reconciles them against every page of public GitHub
releases and GitHub's latest stable release. Only numeric game version tags are
included; drafts and evidence releases are excluded. Previews are labelled
separately. Release notes and available downloads link to the exact public
release; these links do not attest to package qualification or store availability.
**Download and Install** also names the latest stable release's source archive,
`glob2-VERSION.tar.gz`, when the release has that asset: distribution version
checkers read the file name from that page (Arch's looks for `glob2-VERSION.tar`).
Surrounding translations, editorial text and historical material are preserved.

Preview without credentials:

```sh
python3 tools/release/sync_wiki.py --output-dir artifacts/wiki-sync/proposed
```

For a page without markers, `--initialize` explicitly inserts its first managed
section above a labelled historical archive, preserving an initial translations
template. Review the resulting text and rendered MediaWiki preview before the
initial publication. Routine scheduled runs never initialize missing sections.
Do not remove or duplicate the markers. No-op runs create no wiki revisions.

The `sync-wiki.yml` workflow runs weekly on Monday at 13:23 UTC, with manual
dispatch for retries, only on the restricted release mirror's `master`.
It defaults to a public dry run without authentication. Manual dispatch defaults
to `publish=false`; select `publish=true` to verify authenticated publication.
Only after that succeeds, set the environment variable `WIKI_PUBLISH_ENABLED`
to `true` to enable scheduled writes. Until then weekly runs check and report
the proposed differences without editing the wiki. Configure a
`wiki-publication` environment restricted to that branch, with
`WIKI_USERNAME` and `WIKI_PASSWORD` secrets. An ordinary account such as
`Genixpro` uses MediaWiki's `clientlogin` API; an `Account@BotName` username uses
bot-password login. Both require basic read access and permission to edit existing
pages. No administrator, page-creation or upload permission is needed.
A dedicated bot password can be created through **Special:BotPasswords** when
that page is available. With the account owner's authorization, the existing
account password can instead be stored in this protected environment. Never put
credentials in workflow inputs, source files, logs or artifacts. The local tool
also accepts the older `WIKI_BOT_USERNAME` / `WIKI_BOT_PASSWORD` environment names
when the generic names are absent.
A required environment reviewer pauses scheduled jobs; unattended operation
requires configuring this narrow environment accordingly. Game publication
and signing environments retain their existing protections.

Before enabling unattended operation, verify bot authentication and edit
permissions and publish a real update successfully. New-account external-link
CAPTCHAs block initial edits and new version links on this wiki. Its ordinary
`user` and `autoconfirmed` groups lack `skipcaptcha`; the `bot` and `sysop`
groups have it. A bot password does not grant its parent account extra rights.
The publisher can answer the three observed English QuestyCaptcha questions
about the vowels in "Globulation", letters that are not consonants, and letters
that are neither vowels nor `b`. It matches only these known questions (ignoring
case, whitespace and curly quotation marks), and retries the same edit once with
the returned challenge ID. Revision guards and the edit payload stay unchanged.
Unknown questions, other CAPTCHA types, missing identifiers or a second challenge
stop publication for operator attention. Login challenges are not answered.
A CAPTCHA-exempt account remains an optional alternative. The publisher rejects HTTP redirects, API
errors, missing permissions, malformed markers and revision conflicts. If wiki
reauthentication redirects to another host or plain HTTP, stop and have the wiki
administrator correct the route before entering credentials. Do not claim
maintenance is active until credentials, a successful run and the weekly schedule
are verified in the release mirror.

Runs report unchanged pages or public revision links. Review failed Actions runs
and manually dispatch after correcting the cause. Edits are independent per page:
a later failure may leave earlier pages updated; retry reconciles safely. The
complete public release inventory is fetched before preparing edits, and edit
permissions and markers on all three pages are checked before any write. Preserve
workflow logs and public revision links as review evidence. Roll back unwanted
wiki revisions through page history, and disable the workflow to suspend writes.

The protected wiki homepage remains administrator-maintained. Broader English
entry pages link to current game documentation; their editorial content is not
rewritten by the release synchronizer. Translations remain independent.
