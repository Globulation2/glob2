# Browser platform development

Globulation 2 runs in a full-page browser client with campaigns, tutorials,
custom games, map editing, local saves and online play with desktop and mobile players.
WebGL2 is the default where the browser accelerates it; otherwise the game uses
the software renderer. `?renderer=webgl2` or `?renderer=software` forces either
one. The pinned Emscripten 4.0.15 build
shares game logic and the GPU renderer with desktop. The browser host schedules frames and cooperative jobs without Asyncify. Build and verification instructions below cover the desktop browser target.
The [browser documentation hub](../../docs/browser/README.md) links architecture, platform contracts and accepted design decisions.
Browser SDK calls for viewport metrics and text editing live in
`platforms/web/ApplicationHost.cpp`; shared UI code uses the `ApplicationHost` and
`BrowserTextInput` interfaces, with native implementations in libgag.

The desktop browser uses the system mouse cursor, including when an older profile
had enabled the game cursor. Menus retain their colony background after leaving
a match; the custom-game lobby draws its own panel over that background. Menus
and gameplay share the native responsive presentation. Touch capability,
logical viewport size, safe areas and interface scale determine the layout;
device-pixel ratio only determines rendering resolution. Physical phone and tablet
review remains necessary before release.

## Build

From the repository root:

```sh
python3 platforms/web/setup.py
python3 tools/dev_build.py target=web release=1 -j8 web-package
python3 platforms/web/serve.py 8765 --bind 127.0.0.1 --directory build/emscripten/client/release
```

The download-size lite edition builds beside it with `edition=lite` (in
`build/emscripten/client/release/lite`); see [browser editions](../../docs/browser/editions.md).

For routine editing, build one threaded runtime with basic debug symbols:

```sh
python3 tools/dev_build.py target=web
python3 platforms/web/serve.py 8765 --bind 127.0.0.1 --directory build/emscripten/client/debug/dev-dev_fast-true-linker-auto-web_variant-threaded
```

Use `web_variant=serial` for a serial-only development client. All game features
and shared assets remain present; a threaded-only client reports an error when
the host cannot support threads. A release `target=web` build has both runtimes,
and `web-package` requires both. Full browser compatibility verification also
uses both. See
[development build profiles](../../docs/development/build-options.md#fast-development-builds)
for cache controls and debugging limits.

Open http://127.0.0.1:8765. The game starts automatically and fills the page.
The pinned SDK is installed once per user and host/version; build outputs remain
checkout-local and ignored by Git. Shared source manifests in
`buildsys/sources.py` drive native and browser builds. Each target owns its
configuration, objects, compilation database, and signature database. Compatible
SDK library and port caches are shared across worktrees.
Native builds do not require Emscripten; browser builds do not probe system libraries.

`platforms/web/toolchain.json` pins the SDK revision and version. `emsdk=/path/to/emsdk`
selects an already installed matching SDK. `GLOB2_DEV_MODE=isolated` restores
checkout-local SDK and library/port caches for independent verification.
See [development storage](../../docs/development/development-storage.md#shared-development-storage)
for configuration and cleanup. Omit `release=1` for a debug build.
`python3 platforms/web/build.py` remains a compatibility wrapper for the release build.
See [delivery contracts](../../docs/browser/implementation.md) for output paths and
platform boundaries.

The default build packages two runtimes: the root `index.js`/`index.wasm` serial
fallback and `threaded/index.js`/`threaded/index.wasm`. Both load the same game
data packages from `assets/` (see below). Keep `index.html`, `loader.js`, both
runtime directories and `assets/` together when publishing. `python3 platforms/web/package-static.py` produces
the versioned release package with verified gzip sidecars for both runtimes, the
independent music backend and its Opus license notices, and the same-origin
launcher fonts with their license notices. Static package verification requires
the Bulgarian starter font as well as the script-specific fonts; fonts inside
the game's virtual filesystem cannot render the HTML startup page. `web-tests` additionally builds serial and
threaded `script-tests.js` harnesses.

The loader prefers real shared-memory threads when isolation and worker startup
checks succeed. Use `?threads=serial` to exercise the fallback. The loader
also observes actual pthread startup errors and falls back after a
two-minute startup timeout. It removes the startup watcher when the application
is ready; errors in an already running game do not restart it.
The threaded application owns simulation and worker pools on an application worker; the DOM
thread stays available for input, filesystem proxying and software presentation.
WebGL transfers its canvas to the application worker. Before launching that worker, the
shell reconciles its canvas transport with the restored renderer preference
(and any URL override), so saved software rendering keeps the canvas on the DOM
thread. Engine thread policies remain shared with native builds.

Hosting must send `Cross-Origin-Opener-Policy: same-origin` and
`Cross-Origin-Embedder-Policy: require-corp`. The local server above and the
provided Caddy configuration set these headers. Hosting without isolation
selects the serial runtime automatically. Direct Google Cloud Storage release
URLs use this fallback. Set `GLOB2_BROWSER_PUBLIC_URL` to a Caddy or equivalent
HTTPS frontend for a threaded public release; the release workflow verifies its
isolation headers before advertising it. `glob2Diagnostics.snapshot()` reports
`executionMode`, `threadFallback`, `workerCount` (active engine background
threads, excluding the application worker), and worker-owned `renderContext`
metrics. Browser command-line hosts must await `Module.start(args)` for completion;
`Module.callMain()` alone does not wait for a threaded command to finish.
Threaded software presentation ignores unchanged canvas-size requests so a
resize notification cannot clear a completed frame. Real size changes still
resize the canvas through the SDK.

### Game data and loading

The build packs the files the game reads at run time into content-addressed
packages under `assets/` (`buildsys/web_assets.py`); build scripts, translation
tooling, documentation, icons and store screenshots stay out.
`python3 buildsys/web_assets.py --report` lists the size of each category and package.
`platforms/web/asset-loader.js` downloads `core` and `game` in parallel while the WebAssembly
module streams in. The game starts once all three are ready, and prepares the
live menu colony before hiding the loading page. This keeps the sprite download
and decoding under visible progress instead of showing a motionless menu.
`core` holds what the menus, the online hub and rooms need: the interface and menu sprites, the
font, English and every language's own name, maps, campaigns, scripts and every
simulation data file, so
the sim version and checksum traces are unchanged. Three of its files are smaller
browser copies checked in under `platforms/web/assets/` (`platforms/web/derive_assets.py`):
the font without its Chinese, Japanese and Korean outlines, the menu's still
backdrop and the wordmark without the area the menu never shows. Both images
use the shared exporter's smallest permitted lossy/lossless WebP selection, including Q90
WebP/method 6 with exact alpha. Target-keyed `sources.json` records source/content
hashes and image recipe identity; old Q85 derivatives are rejected. The build
uses a copy only while its hashes and recipe match; regenerate with
`"$(python3 tools/package_assets.py --encoder-python)" platforms/web/derive_assets.py`
after changing source images, the font, language names or the encoding recipe.
The selected filename is used to locate the derivative, while the package retains
the runtime export's WebP lookup path.
Package content hashes cover those selected bytes. Explicit lossless exports
reject lossy browser substitutions. Debug browser builds also prepare lossless
WebP artwork. Source PNGs remain untouched; PNG decoding for imports, previews
and skin textures remains available. Lossless WebP provides the rollback profile;
original exports are source-byte measurement baselines (see the packaging reference).
The loading page shows megabytes, a percentage and an estimate of the time left.

The rest follows in the background once the main menu is up, most needed first:

- `menu-music`: `intro.opus` and `menu.opus`; music starts when it arrives.
- `font-cjk`, the full font. The game reopens its fonts when it arrives, so
  Chinese, Japanese and Korean player names and chat get their glyphs (the core
  copy already has the characters of every language's own name). With a Chinese,
  Japanese or Korean interface it is a startup package instead; switching to one
  before it arrives shows missing glyphs until it does.
- `translations`, the other languages' full catalogs; English stands in until
  they arrive. An interface in another language loads them before the game starts;
  on a first visit with no saved game language, that follows the online language choice,
  or the browser's preferred language when no online choice has been saved
  when the game has a catalog for it (`src/app/SystemLanguage.cpp`).
- `music-sets`: all nine soundtrack sets beyond the original, encoded as stereo
  Opus at 48 kbps VBR. Until it arrives the
  game lists and plays only the original set; a saved preference for another set
  falls back to a random available one.
- `music` and `hd`: the in-game music and shared high-resolution artwork (WebGL2
  only, and only while that setting is on). The game reads them when a match or
  the editor starts, so on a first visit a match started before the artwork
  arrives uses the original artwork; the next match uses the high-resolution set.
- `hd-terrain-*`: catalog terrain families requested as the renderer encounters
  them, when HD art is enabled. A family can arrive during a match. The renderer
  keeps native art available while it waits and updates the corresponding sprites
  when the family installs. Data Saver suppresses these requests.

Later packages download in parts of about 4 MB. Optional ones (music and
shared artwork) pause while a match is running and are skipped when the browser asks to
save data; `font-cjk` and `translations` are retried until they arrive. A package becomes
visible to the game only when complete. Native builds load everything at startup
as before (`ApplicationHost::assetPackageReady` is always true there).
`glob2Diagnostics.snapshot().assets` reports each package's state.

Package parts are kept in the browser's Cache Storage, so later visits read them
from the device. A new build changes only the names of the packages whose
content changed. `python3 platforms/web/precompress.py` writes Brotli and gzip copies
of both runtimes' modules and scripts, the loader and the packages for servers that
serve precompressed files (`deploy/Caddyfile` does).

## Playing and saving

Use the game's Quit button to wait for final storage writes before closing.
If that write fails, the game offers Retry save or Quit without saving. Closing
or refreshing the browser tab directly cannot wait for asynchronous saves.
Campaign creation/editing also waits for durable storage before returning.


Use Tutorial, Campaign, Custom Game or Editor. Clicking the canvas focuses
keyboard input and enables music. Live resize updates the internal resolution
at frame boundaries in scheduled browser flows.
Add `?renderer=software` or `?renderer=webgl2` to the URL to force a renderer.
Colony skin meshes are a separate `skins` package. It is requested only when
visible colony paint is available, so unskinned games and the initial menu do
not download the models. The game continues with classic units while the package
loads. Repeated frames share the request, and failed downloads retry no more than
once every ten seconds. Native installations already contain these assets.

`?replay=<url>` downloads a replay while the game loads and opens it in the replay
viewer (the platform's "Watch in browser"; see
[match history and the web app](../../docs/multiplayer/history-and-web.md#watch-in-browser)).
With WebGL2, press G in a match for the torus overview. Both rendering paths
support the flat map camera's zoom and picking. Native HTML text fields handle
browser keyboard editing, selection, paste, composition and password masking;
visual-viewport changes occlude dialogs without changing the gameplay layout.
Interface settings offer Automatic, Compact and Spacious. Compact remains usable
with a mouse and keyboard; attaching a mouse does not replace touch-sized controls.
High-quality graphics (including clouds) default to off for new browser profiles.
You can enable them in Settings; existing saved preferences are preserved.

Manual game/editor saves wait for durable IndexedDB persistence and offer retry
and export on failure. Saves belong to this browser profile and origin
(including the port); clearing site data deletes them. Use the in-game import
and export controls for backups. See [storage](../../docs/browser/storage.md) for
format validation, campaign backups and remaining legacy-writer limitations.
Settings also waits for durable preferences/keyboard storage and offers Retry or
Continue on failure; Continue does not confirm a saved copy.
Quit Game waits for the final save, with Retry or Quit without saving on failure.
When hosted under `/play/`, quitting then returns the current browser tab to the
Glob2 Online home page on the same origin. Standalone browser hosts retain the
exit message and can be restarted by reloading.

## Supported capabilities

The browser client uses mouse and keyboard controls.
Online play goes through the online hub, as on desktop; matches run over the
platform's relay. LAN joining requires a certificate trusted by the browser;
browser hosting remains unavailable. See `docs/browser/gateway.md` for the transports. Refreshing or disconnecting during a match ends that player's participation. Voice chat is a no-op; music uses the
48 kHz Opus mixer. Map fertility is staged privately before publication. Landscape previews run
on the shared native worker path in threaded builds and one candidate per UI
timer in the serial fallback; an individual fallback roll remains synchronous. WebGL2 reuses the existing GPU renderer through Emscripten compatibility glue;
`webgl-shaders.js` removes the legacy WebGL1 derivatives prefix from GLSL ES 3.00
shaders, whose version directive must stay first and whose derivatives are built in.
there is no mobile UI adaptation.

Browser and desktop players in one match must run builds with the same sim
version; the platform and relay check it (see the
[turn protocol](../../docs/multiplayer/turn-protocol.md)).

### Portal mode

Web game portals forbid different things, so each portal package turns off only
what its portal bans. The portal packager writes

```js
window.GLOB2_PORTAL = { name: "crazygames", externalLinks: false, onlineSignIn: false, ads: true };
```

into `index.html` before the game scripts. `ApplicationHost::portalDescription()`
hands its JSON to `src/app/PortalPolicy`, which the game reads once at startup.
Without the object (our own site, itch, desktop and mobile) nothing changes. With
it, a permission is on only when its field is the boolean `true`: a missing field,
another type or a value that is not an object turns it off.

- `externalLinks: false` hides every button that opens a page outside the game:
  Discord, the privacy policy, the AI authoring guides and starter project, the
  update download, match, map, profile, leaderboard, music, AI and Building Studio
  pages, and the account and commander pages in Settings. `ApplicationHost::openUrl`
  also refuses links, so a button missed here opens nothing.
- `onlineSignIn: false` hides Play online, Settings > Online and Hive Mind, liking
  music and community AIs, and drops invite and online map links; the online client
  never signs in, as a guest or otherwise. Single player, campaigns, tutorials, the
  editor and the anonymous community catalogues (music, AIs, generators, buildings)
  remain. With sign-in allowed, the sign-in page still opens when links are off.
- `ads: true` (Poki, GameDistribution, Yandex Games, CrazyGames and GamePix only)
  lets the portal adapter run an ad break at the natural pauses the game reports
  through `ApplicationHost::matchBreak`; a match about to start (and on Poki,
  play resuming from the in-game menu or a pause) then waits, and
  while `ApplicationHost::hostHeld()` is true no screen frame runs
  ([ad breaks](../../docs/releases/web-portals.md#ad-breaks)).
- In any portal, whatever it allows, the main menu offers no Quit, and Escape on
  its top level does nothing: the portal's page hosts the game, and quitting would
  leave an empty frame. The in-game menu drops AI telemetry, a developer's view
  portal players do not need. Report a problem stays: it opens an in-game screen
  whose Save to file is a download; with `onlineSignIn: false` it offers no Send.

Desktop builds read the same JSON from the `GLOB2_PORTAL` environment variable, to
try a portal's rules without packaging: `GLOB2_PORTAL='{"externalLinks":false,"onlineSignIn":false}' glob2`.

## Compatibility

Map generation follows the current native `GenerationService`, including its
landscape picker and start-quality scoring. The browser services preview
candidates cooperatively in the serial fallback. Threaded browser builds use the
same preview workers as native builds. In the serial fallback an individual
roll can pause the UI; see [ADR 005](../../docs/browser/adr-005-generation-randomness.md).

Saved-game compatibility remains durable. Replays must meet the current
`REPLAY_MINIMUM_VERSION_MINOR`; browser import tests use a separately recorded
fixture under `platforms/web/tests/fixtures`, without replacing shared determinism
baselines. Online and LAN players fetch the room's map by its hash.

## Automated tests

Build the native client and `transport-test` target before running the full
suite. Editor generation tests read the native client's `info catalog --format json`
to find named landscapes in the picker; this prevents additions to the catalog
from silently changing which generator a test exercises. UI actions still use
real pointer and keyboard events.

The maintained Playwright suite starts an isolated local HTTP server and uses
fresh browser profiles for every test. It covers page startup, a custom match,
pause over multiple observed engine frames, save persistence across reload,
loading and audio activation. `render-fps.spec.js` checks desktop and compact FPS
selection, durable persistence and update-only DOM text dispatch; `pacing.spec.js` compares per-tick execution
with a headless reference at different rendering caps. Player actions use real mouse/keyboard input;
assertions read `glob2Diagnostics` without changing game state.

The main-menu helper sends each first-run introduction choice once using its
published visible hit area, then waits for the main-menu diagnostics within the
existing deadline. An accepted transition can retire a control before the next
screen is published; repeating that choice or waiting for its retired bounds
would delay the test after the game has already moved on.
Control geometry and input coordinates use the live CSS viewport. Fullscreen
can change that viewport while Playwright retains its configured dimensions;
control bounds are checked against the live render size and scaled into the
current CSS window size.

WebGL renderer choices probe the realm that owns presentation. Threaded software
remains usable when a browser has DOM WebGL2 but no worker WebGL2; unavailable
GL requests are rejected before retiring the active surface. GPU-switching tests
independently probe that browser capability and explicitly skip only transitions
that the presentation realm cannot implement. Probe timeouts and errors fail
the test. Availability contracts still verify software responsiveness, truthful
choices and preservation of the canvas, application and fullscreen after an
unsupported request. Supported GPU transitions keep their original assertions.


Pixel assertions decode the captured, opaque PNG in the Node test runner using
the pinned development-only `pngjs` package. They inspect the same presented
pixels and color/count thresholds without sending the screenshot back into the
game page for another GPU-backed canvas read. This keeps pixel checks available
while the application thread is busy. WebGL checks still capture screenshots,
since its non-preserved drawing buffer can be cleared between presentations.

```sh
cd browser
npm ci --ignore-scripts
npx playwright install chromium firefox webkit
npm test
```

When testing a development output served separately, set `GLOB2_TEST_URL` to its
origin and `GLOB2_TEST_BUILD_DIR` to the absolute build directory. The latter
places temporary command-line host pages beside the selected runtime. Select
tests for the available variant; the complete suite expects both runtimes.

On Linux CI or a container without a desktop session, Firefox needs Xvfb for
WebGL2 and an audio service for `AudioContext.resume()` to complete. After
installing the Playwright browser dependencies, use:

```sh
sudo apt-get install -y pulseaudio
pulseaudio --start --exit-idle-time=-1 --load='module-null-sink sink_name=glob2_ci'
GLOB2_FIREFOX_HEADED=1 xvfb-run -a npm test
```

The null sink processes audio silently. On a workstation with an existing sound
server, use that server instead. `GLOB2_FIREFOX_HEADED=1` affects Firefox only;
the tests still require actual WebGL2 and audio activation. It does not bypass
assertions or select the software game renderer. Other environments retain the
default headless browser configuration.

On Linux this headed configuration also prepares a private copy of the locked
Playwright Firefox browser under `build/browser-testing/firefox-compositor/`.
Its screenshot adapter reads the compositor instead of re-rendering the document:
the bundled Juggler `drawSnapshot` capture omits worker WebGL canvases that are
visible on the display. This preserves the pixel assertions and requested clip
regions. Capture requires the foreground tab and a clip within the viewport;
unsupported requests fail explicitly. The adapter verifies the exact Firefox version and screenshot-module
hash, and rejects unfamiliar versions for review. It never changes the shared
Playwright installation, the game runtime, or an existing browser-cache entry.
See [Firefox compositor capture](https://firefox-source-docs.mozilla.org/gfx/DebuggingWebRenderScreenshots.html).
This adapter is development tooling; it is not included in the game package.

For the separate real-window visibility suite in a Linux container, set `CI=1`
and run `xvfb-run -a npx playwright test --config visibility.config.js`. Its local
test browser then uses `--no-sandbox` and SwiftShader; these settings affect only
the test process and do not establish hardware GPU performance.

Use `npm test -- --project=chromium` for a focused run. The package lock pins the
test runner and its browser revisions. Failures retain traces and screenshots
under `build/browser-test-results`. WebKit automation does not substitute for
release testing in actual Safari, nor Chromium for Edge.

The colony-skin replay integration test needs the seeded platform e2e server
(`services/online/apps/web/e2e/server.ts`) serving the current browser build. Set
`GLOB2_TEST_URL` to that server's origin and `GLOB2_SKIN_REPLAY_API=1`, then run
`replay-skins.spec.js`. It opens the match's actual replay route and requires
fresh appearance, JWKS and texture requests plus live mesh draws. It does not
use the developer paint override. The ordinary browser server has no platform
API, so this case is explicitly skipped there.

Use `GLOB2_TEST_RENDERER=webgl2` or `software` for renderer-sensitive tests.
Dedicated renderer-contract tests select their own renderer explicitly.
CI selects software for the full Chromium behavior suite
and focused Firefox/WebKit startup, viewport, responsive-input, campaign-storage,
WSS/native cross-play, and per-tick simulation checks, then repeats the
renderer-sensitive startup, input, viewport, responsive-presentation and reload checks in Chromium WebGL2.
`rendering.spec.js` selects its own renderer and runs only in the full suite;
`build-artifact.spec.js` checks the shared WASM binary once, without repeating it
for each browser. Both renderers retain the separate visibility check. Otherwise
tests use automatic selection; some headless WebKit builds
conceal the GPU identity and can select emulated WebGL2. Linux WebKit WebGL2
high-density resizing has shown intermittent stalls and graphics-process exits;
that combination is not covered by the passing software checks. Use
`?renderer=software` if affected.
On macOS, `GLOB2_CHROMIUM_ANGLE=metal` runs Chromium checks on the actual
Metal GPU instead of its headless SwiftShader backend. Record which backend was
used when reporting graphics results; emulated-GPU timings are not desktop
performance measurements.
Dedicated renderer tests exercise resize and actual context loss/restoration.
New multiplayer features, including reconnect recovery, are outside this change.

Build outputs and the SDK are ignored local files. Serve the output directory;
opening the HTML as a `file:` URL is unsupported. Music uses a dedicated decoder worker and AudioWorklet in both serial and threaded
builds, with a half-second prepared-audio target (512 ms in whole blocks). Isolated
browsers use shared memory when supported; other browsers retain bounded MessagePort transport. Hidden tabs
pause music. See [audio ownership](../../docs/browser/implementation.md) for buffering,
recording, and the MessagePort limitation in some WebKit builds.

### Performance investigation

Build with `python3 tools/dev_build.py target=web release=1 web_profile=1` to retain WebAssembly
function names in CPU profiles while keeping release optimization. Install the
browser test dependencies, serve the build, then run from the repository root:

```sh
GLOB2_PROFILE_FIXTURE=content/games/gd-bigarena-long.game.gz \
node platforms/web/profile.js 'http://127.0.0.1:8765/?renderer=webgl2&threads=serial' \
  artifacts/browser-performance/serial
```

Omit `threads=serial` to measure the selected threaded runtime. The harness
imports the same save through the UI, warms up, and samples normal speed, 8×,
then pause in a fresh browser profile. It records the actual execution mode,
GPU/backend, fixture hash, tick throughput, browser-process CPU totals, and
CPU profiles for the page and every current worker. CPU percent is summed
across the launched browser's processes: 100% means one CPU core. Profile
durations are sampled elapsed time, including blocking, rather than CPU time.
Load the `.cpuprofile` files into Chromium developer tools to inspect stacks.

For the serial flat WebGL map, the harness records frame-boundary dimension
queries following draw calls as a draw-cadence proxy. These are CPU submission
timestamps, not physical display scanout. For local display-paced matches, the
diagnostics `frames` counter counts presentations, while `loop` counts
processed host turns, including paused turns that skip repainting. Software
and threaded runs have no WebGL draw-cadence record.
`GLOB2_PROFILE_MODES=normal,8x` selects a subset of the three modes in their
fixed order. `GLOB2_PROFILE_SECONDS` sets each sample's duration (default 20);
`GLOB2_PROFILE_WIDTH` and `GLOB2_PROFILE_HEIGHT` set the viewport (default
1200×900). `GLOB2_PROFILE_HEADED=1` opens a real window. On macOS the harness
defaults to Metal; `GLOB2_CHROMIUM_ANGLE` overrides it. Check the recorded GPU
before interpreting timings. Run without concurrent builds and repeat paired
measurements; profiling overhead and one fixture do not establish performance
on every browser or game stage.

Automated browsers (`navigator.webdriver`, as under Playwright) and `?intro=0`
open games without the opening cloud cover by setting `GLOB2_INTRO_COVER=0`.
While the cover is closed, its first key press only parts the clouds, so
scripted gameplay input would otherwise be swallowed. Native runs honour the
same variable.

Normal gameplay does not poll WebGL errors, because `getError()` can force GPU
synchronization. `?gl-errors=1` enables frame-boundary error collection for
renderer validation; `renderContext.error` is `null` when collection is
disabled and otherwise retains the most recent nonzero observed error. Use
this flag for error assertions, and omit it from performance measurements.
Graphics dimensions and optional GL errors are sampled after paint callbacks.
Logical update turns publish their state without querying the GPU, so diagnostic
readback cannot block timer-driven UI or loading work between paints.

The browser steps simulation on the application host even in its threaded
runtime; background AI/gradient workers do not enable the native separate
simulation runner. Local match presentation uses animation-frame callbacks
independently of the 30 Hz default simulation clock. Each callback consumes input once
and advances due ticks within a six-millisecond work budget, always allowing
one due tick to finish. Accelerated play batches ticks instead of scheduling a
nested timer per tick. An individual expensive tick can exceed the budget; it
is never interrupted. DOM viewport, visibility and presentation state is
sampled once per host turn. Relay matches retain their polling, catch-up and
draw cadence. Paused local maps repaint at most every 40 milliseconds unless
input or a resize requests an immediate redraw; input continues at display
rate. Menus and background polling retain their scheduled delays. The threaded
SDL canvas-resize callback also guards the pinned SDK's viewport query during
WebGL context loss. Resize requests remain pending until the host can restore
graphics and apply the new viewport.

### CI compiler caches

CI builds the browser in parallel jobs. `web-build` compiles the WebAssembly
client and `web-native` the native WSS server, router and transport fixtures; both hand
their outputs to the `web-test` matrix as artifacts, which runs the Chromium
suite in five shards (split by spec file) beside separate torus, rendering and
settings-storage jobs, two jobs each for Firefox and WebKit, six focused WebGL2
jobs, and the lifecycle suite. Each long WebGL2 reload case runs on its own
runner; new untagged reload cases run with the match reload group. `web-deploy` checks
self-hosting on its own runner. A spec that needs a native program must use one
packaged by `web-native`, or add it there.
The browser test matrix runs at most ten jobs at once so Linux test shards can
start promptly during a full workflow run.

`web-native` restores the main Ubuntu 24.04 native compiler cache read-only
for its router and transport fixtures and recompiles `GlobalContainerArgs.cpp`
to refresh the build banner. Emscripten uses a separate bounded cache
through `EM_COMPILER_WRAPPER=ccache`, keyed by runner OS/architecture and the
pinned toolchain. Only master saves that compiler cache, after pruning unused
entries; the first run for a new toolchain starts cold.
Compiler contents and input files remain validated; no timestamp or time-macro
sloppiness is enabled. Cache statistics are printed for native and WASM builds.
The Emscripten ports/system-library directory and linked output are rebuilt on
fresh runners; compiler caching does not replace the browser or determinism tests.
The determinism test transfers its checksum file as Base64 to avoid serializing
millions of individual byte values through Playwright. The decoded bytes still
feed the same per-tick comparison against native platforms. The full hosted matrix
runs stock traces, match verification, and frozen runtime-resource composition
checks in both serial and threaded builds on Chromium, Firefox and WebKit.
Resource compositions compare the committed per-tick/RNG trace inside the native
harness and again after browser export. Replay import and active replay reload
also explicitly select and assert both execution modes in all three browsers;
they check the format140 fixture header before testing loading. A runtime fallback
is a failure in these compatibility cases, not evidence of threaded execution.
Android APK smoke coverage remains separate from engine checksum parity.


## Embedded recording

Both game runtimes use the same lazily loaded `recording-worker.js` and
`recording-runtime.wasm`. The game submits bounded transferable frames and PCM;
acknowledgements release capture credits only when the shared session consumes
input. The worker owns WebCodecs, x264 fallback, AAC, fragmented MP4 staging,
final remuxing and synchronous OPFS handles. Shared C++ code calls the browser
adapter in `RecordingPlatform.cpp`; it does not include browser API calls.

`recording-video.js` probes actual dimensions and tests initialization before
committing a stream. `recording-storage.js` owns streaming OPFS I/O and filename
locks. Recovery takes the same filename lock as recording and briefly retries
exclusive OPFS access while handles from an interrupted worker close.
Recording files remain outside IDBFS; export uses OPFS-backed File objects.
The Recordings screen also lists interrupted staging files for recovery. Encoding
uses no Asyncify, shared-memory requirement or main-thread codec proxy.

Run `recording.spec.js` in Chromium, Firefox and WebKit for both runtime transports,
resize segmentation, exports, missing WebCodecs and unavailable storage. Independent
media decoding requires an external validator; recording itself does not. Tests
that read recording files use `tests/recording-context.js`: WebKit gets a temporary
persistent profile because its ephemeral contexts disable OPFS. The profile is
removed after each test; other browsers retain their ordinary isolated contexts. See
[gameplay footage](../../docs/features/gameplay-recording.md) for defaults and limits.

## Embedded AI Studio tests

`studio.html` shares the game runtime but uses an ephemeral in-memory profile.
The same-origin parent launches one source revision using the versioned bridge in
`studio.js`. The bridge bounds source/map bytes and verifies the pinned map hash;
no JavaScript source is evaluated by the web page. The engine starts the two-AI
local spectator path and returns bounded diagnostics and progress to the parent.
Studio playtests do not import code into the user's persistent AI library. Readiness
can repeat when the loader falls back to the serial runtime: the parent resends
the same pinned launch data to the new document. Startup failures return bounded
error messages as well as the game's runtime diagnostics.

The parent document must also have COOP/COEP isolation headers for pthreads.
`deploy/Caddyfile` permits same-origin framing only for `studio.html`, and the
platform router reloads the document when crossing the Studio route boundary.
During web-app development, run the browser host on port 8765; Vite proxies `/play`.
The studio bridge unit tests run with `node --test platforms/web/unit/studio.test.js`.

Bridge messages carry `channel: "glob2-ai-studio"`, `version: 1`, the UUID `runId`,
and the positive integer `revision`. Parent-to-child `launch` includes the UTF-8
source (up to 128 KiB), seed, curated opponent ID, and transferred map ArrayBuffer;
`stop` unloads the child. Child-to-parent messages are `ready`, `diagnostic`
(bounded `text`), `progress`/`complete` (`tick`, `disabled`, `diagnostic`, `result`),
`error` (`text`), and `stopped`. Parents must verify both `event.origin` and
`event.source` before accepting the envelope; a readiness repeat resends the same
run, never newer source. Each document accepts at most one launch.

`platforms/web/tests/studio.spec.js` covers live startup, cleanup, controller diagnostics,
and both runtimes' exact checksum trace against a live native run of the same
scenario ([the fixture guide](tests/fixtures/README.md#studio-nativebrowser-checksums)).
The deployment stack smoke test also checks isolation and framing policies for
both Studio routes, the embedded game, the ordinary game entry, and the Monaco
worker path policy. Firefox and WebKit explicitly include the Studio suite in
the browser CI matrix; Chromium discovers it through the full-suite shards.

The loading page uses the online application's shared translation catalogs and language
selector, including right-to-left Arabic and Persian. Its `glob2_locale` cookie is
shared with the online application. A saved game language takes priority for the
game interface; the online selection supplies SDL's initial preferred locale only
when the game profile has no saved language. The browser build installs `i18n.js`
and `locales/*.json`, and the static packager includes them and their gzip sidecars
in the release checksums and identity. Regenerate those assets with the platform
translation tooling (`cd services/online && npm run i18n:browser`) when catalogs change.
