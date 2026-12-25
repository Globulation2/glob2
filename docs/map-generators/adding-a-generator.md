# Adding a map generator

## On this page

- [Module boundaries](#module-boundaries)
- [Register a module](#register-a-module)
- [A generator from the stages](#a-generator-from-the-stages)
- [Generation, randomness and failure](#generation-randomness-and-failure)
- [Shapes, regions and constrained starts](#shapes-regions-and-constrained-starts)
- [Compatibility and verification](#compatibility-and-verification)
- [Instrument internal decisions](#instrument-internal-decisions)
- [Recursive layouts](#recursive-layouts)

## Module boundaries

- **`core/`** owns requests, control metadata, registration, seed streams, validation and results. It does not implement terrain recipes.
- **`generators/`** contains one header/source pair per generator. The header defines its named options; the source owns its controls, its design (the layout as a pure function of the request) and the order it calls the shared stages in. A generator source holds only what is particular to its map.
- **`shared/`** is the toolkit every generator is built from: the torus grid and its floods (`Grid`), shapes (`Geometry`, `Wedge`), fairness by symmetry groups (`Orbits`), mask arithmetic (`Morphology`), drawing strokes, shapes, grown branches and wandering paths (`Drawing`), the terrain sketch (`Sketch`), crop growth on a sketch (`Growth`), noise and patterns (`LatticeNoise`, `HeightMap`, `Patterns`), scattered sites and cells (`Points`, `Tessellation`, `GraphMaze`), water sized for its purpose (`Channels`), walls and towers (`Walls`, `Towers`), deposits and kinds of land (`Planting`, `Resources`, `Farmland`, `Biomes`), homes and building room (`Homes`, `Room`, `Territories`), routes and costs (`Roads`, `Contact`), colonies (`Settlements`, `BalancedStarts`), real geography and pictures laid onto the torus (`WorldAtlas`, `Raster`, `Landmass`, `Relief`), the pipeline stages (`Pipeline`), the height-field stages (`Terrain`) and the start scoring (`StartQuality`). These are ordinary functions with explicit map/context dependencies, not methods of a generator superclass. [Map generator framework](map-generator-framework.md) lists what each gives you.
- **`shared/legacy/`** is the older area-grid toolkit (`Regions`, `Distances`, `StartingPositions`) the point-dispersion and height-field generators still build on. It does not compose with the tile masks the rest of `shared/` uses; do not start a new generator on it.
- **`compatibility/`** owns the historical descriptor codec and overloaded-field conversion. New generators do not add fields to that descriptor. `MapGenerator.h` is only a small compatibility facade for older callers.

Extract on the second use. When a routine you are about to write already exists in another generator, move it into `shared/` and call it from both rather than copying it: every helper that was once copied between generators (the beach pass, the kit patch and its frame, the farmland split, the random clumps, the swarm clearance, the algae seeding, the road opener, the wedge frame) is now a shared module, and the next copy is a regression. A routine that genuinely only makes sense for one map stays in that generator.

`Map` retains general terrain-editing operations on vertices: `setVertexTerrain`, `paintVertices` and `paintVertexSquare` (which lay sand between painted grass and water), `assignVertexTerrain` for a whole map at once, `fillTerrain` and `layBeaches()`; batch scattered writes inside `editTerrain()`. See [terrain rules](game-rules-for-map-design.md#the-rules-of-the-terrain). `Game` retains team, unit and building mutation APIs. Neither dispatches generation algorithms.

## Register a module

`tools/new_map_generator.py <id> "<Display name>"` does the steps below for you and leaves a generator that builds and passes its own validation, ready to be given its own design; read on for what it did and why.

1. Add `ExampleGenerator.h/.cpp` under `src/map/generator/generators/`. Use a named options struct that reads its scalar values from the request by stable option ID.
2. Return a `GeneratorDefinition` from `exampleDefinition()`. Provide a stable string ID, unique nonnegative numeric ID, translation key, revision, editor-only availability, control list and callback. Numeric IDs are identifiers, never list positions; gaps are supported, and the id lives only in the definition (`GeneratorRegistry::idOf` looks one up by string; the `Method` enum names only the ids the legacy descriptor knows). Give it several catalog `tags` (the last field), which the landscape picker filters by and the registry requires of every playable generator: one `terrain:` (natural, urban, arena, novelty), every `feature:` a player would look for (river, lakes, islands, forest, mountains, stone-walls ...), at least one `style:` (wide-open, tight-building, contested-center, siege ...), and a `fairness:` (exact-symmetry, repeated-wedge, stamped-lattice) only when the homes are fair by construction. Reuse the existing values (`git grep '"feature:'`) rather than inventing near-synonyms; shipped generators carry three to seven. `hasStartingColonies` defaults to true. Uniform alone disables normal starting-colony validation in the shipped catalog. The colony check counts each colony's workers against the lobby's shared "Starting workers" control; warriors and explorers are never counted. `workersPerStartingSwarm` opts into applying that count per starting swarm (Plantations); its world validator must also verify the workforce at each settlement.
3. Add that definition to the single list in `GeneratorRegistry::builtins()` and its source to `buildsys/sources.py`. Add the display name and control labels to the translation tables using the existing translation workflow.
4. Write the callback as `bool generate(Game&, GenerationContext&)`. Read the immutable request, build into the supplied fresh game, set `context.stage` before operations that may fail, and return false with a useful `context.detail` if the layout cannot be placed. The usual shape is a `design()` that computes the whole layout from the request and the context's streams without touching the map, a `generate()` that stamps it through the shared stages, and a `validateWorld` that calls `design()` again and checks the finished map against it (`designMismatch`, `homePondMissing`, `walkFromFirstColony` in `Pipeline.h`), with `designFailure<design>` as the registry's request check.

Each `GeneratorControl` defines `id`, translation label, minimum, maximum, step, default, group, power-of-two display formatting, whether the value participates in terrain weighting, and its `kind`. The all-zero-weight check reads this metadata, not generator-specific option names. IDs must be unique within a generator and cannot shadow shared controls. For irregular integer domains, supply a sorted, unique `allowedValues` list such as `{4, 8, 16}` with matching minimum and maximum. These are literal stored values; `powerOfTwo` instead formats stored exponents. Use `values()`, `indexOf()`, `valueAt()` and `displayValue()` in consumers, never selection-index arithmetic. Use `GeneratorControl::set()` for UI normalization. The service rejects malformed requests instead of silently changing their settings.

Every registered control also declares a **search domain**, the values used by Randomize
Parameters. Use `.withSearchRange(low, high)` for an inclusive numeric interval on the legal
steps, or `.withSearchValues({values...})` for an explicit subset, including choices and
toggles. Exactly one nonempty declaration is required; the registry rejects missing,
conflicting, unsorted, duplicate, or illegal search values. The search domain may equal the
legal domain or contain one value. It does not change normalization, manual editing, or
request acceptance. Defaults may be outside the search domain, for example a Random choice.
Declare restrictions beside the control, including controls returned by shared helpers.

Search domains should preserve renewable food, connected building capacity, worker access,
and lasting routes across supported shared settings. Essential sand roads and farm crossings
stay enabled; unsafe experimental extremes remain manually selectable. The percentage
factory declares a 75–150% search interval (capped at its legal maximum); override that
interval by modifying its `searchRange` only when the generator's resource policy needs a
different envelope. Tune controls together when their multipliers or space budgets interact.
Both UI randomizers preserve width, height, colonies, and starting workers and sample concrete
choice values uniformly, with bounded retries for request validation. A failed roll preserves
the previous request; it never widens to the experimental domain.

Design choices may have a seed-dependent Random default. Append Random after existing labels
to preserve persisted enum meanings; exclude its sentinel from search values so parameter rolls
show concrete designs. Resolve new choices with `GenerationContext::choiceFromSeed` and a
stable generator-specific stream name, passing only geometry-compatible concrete variants.
Validation, generation, and world checks must resolve the same value, and telemetry should
record the effective design. Explicit choices must retain their previous behavior. Abundance,
difficulty, and solver effort keep deliberate defaults.

A control's `kind` is `GeneratorControl::Kind::Range` unless it is an on/off switch. Declare a switch with `GeneratorControl::toggle(id, label, on, group)`: it stores 0 or 1, the lobby draws it as a checkbox row (click it, or press Space or Return while it has focus) and the editor as a check button, and the registry rejects a toggle with any other domain, step, allowed values, power-of-two formatting or terrain weight. Every 0/1 option is a toggle. A switch should change how a map feels without breaking its invariants: the map must still generate and pass the generator's own `validateWorld` in both states.

Declare a choice between named options with `GeneratorControl::choice(id, label, {"First", "Second"}, defaultIndex, group)`: it stores the option's index (0, 1, 2...), the lobby's dropdown and the editor's selector show the translated names instead of numbers, and the registry rejects a choice whose values aren't exactly 0 to the last name or that has an empty name, a step, power-of-two formatting or terrain weight. Add every name to the translation catalogs like any label. Use a choice when the options are kinds rather than amounts (Maze's cell shape).

Retire a control the generator no longer reads with `.asRetired()` rather than deleting it: a request that names an unknown option is refused, and saved setups, room descriptors and scripts still name the old one. A retired control stays registered, validated, saved and sent, and the generator must accept every value it ever had; the lobby, the editor and `map generators` leave it out (the JSON listing marks it `"retired": true`), and the randomizer leaves it alone (Emoji's `outline`).

Declare resource amounts with `GeneratorControl::percentage(id, label, maximum)`: 0 to `maximum` (300 unless given) in steps of 25, defaulting to 100, in the Resources group. The percentage scales the numbers that already decide that resource's amount — densities, clump sizes and counts, noise or fertility thresholds — and 100 must reproduce the unscaled map exactly: use `MapGeneration::scaledCount()` and `scaledShare()` from `shared/Resources.h`, which return their input unchanged at 100, and draw nothing from a random stream at 100 that the unscaled code didn't. Decide deliberately which placements are fairness guarantees (starter kits, reachability backstops, 1:1 guaranteed wheat and wood) and leave those unscaled, so every setting stays playable. Keep existing control ids and meanings; a generator that already exposes explicit amounts (Maze) keeps them.

Check the top of each range as carefully as the bottom. Resources block ground units and buildings alike, so an amount well above the default can wall a colony into a pocket with nowhere to build, or cover the building sites a start search was looking at — a map that still passes `validateWorld` and is still unplayable. `MapGeneration::openCrampedStarts()` clears the resource tiles nearest such a colony, ring by ring, until it can reach 16 tiles where a 4x4 building fits within 24 steps; call it through `reopenCrampedStarts()` at non-default amounts, or through `openStartsBuriedByResources()` at any amount when nothing in the design budgets a colony's room (the height-field and other legacy-core landscapes do). Both re-run `guaranteeStartingResources()` afterwards, since the clearing can take the nearest crop with the wall. If a generator picks its start sites relative to a scaled field, make that search widen rather than fail when the field covers everything it wanted. `MapGeneratorStudy`'s `tuning` line reports the worst colony's build sites and crop distances, which is how to see both problems.

Lobby preferences save a control through its legacy descriptor field when it has one (`wheat`, `lake-size`, ...) and in the preferences' `options` section otherwise, so new controls persist with no further work.

Shared settings are width and height exponents, colony count, starting workers and background terrain. The request's `options` map contains only controls for its selected generator. Generator-specific structs give these values meaningful names such as `lake_size`, `channel_width` and `bridge_width`; there is no reuse of unrelated descriptor slots.

Switch modes with `GenerationHistory::select()`. It remembers options per stable numeric ID and carries the shared controls between modes. Do not add UI-specific defaults or range tables.

## A generator from the stages

The shape most generators take, as an outline (the real ones add their own design):

```cpp
struct Layout { Torus t{1, 1}; std::vector<unsigned char> water; std::vector<int> homeX, homeY;
                std::string failure; };
Layout design(const GenerationRequest &r, GenerationContext &c);   // pure: request and streams only

bool generate(GenerationWorld &game, GenerationContext &context)
{
    const Layout L = design(context.request, context);
    if (!L.failure.empty()) { context.detail = L.failure; return false; }
    for (int i = 0; i < context.request.nbTeams; ++i) game.addTeam();
    TerrainSketch terrain(L.t.size(), GRASS);          // stamp the design
    for (int i = 0; i < L.t.size(); ++i) if (L.water[i]) terrain[i] = WATER;
    layBeaches(terrain, L.t);
    writeVertices(game.map, terrain);
    if (!settleColonies(game, context, "starts", homeMaskFor(L), anchorFor(L))) return false;
    for (int team = 0; team < context.request.nbTeams; ++team)
        plantKit(game.map, L.t, context, kitFor(L, team), eligibleFor(L, team));
    scatterResources(game, context, {24, 12, 10, 0, 3});
    seedAlgae(game.map, context, L.t, "algae", options.algae, AlgaeBand::shallows(2, 4));
    clearAroundSwarms(game.map, context, L.t);
    guaranteeStartingResources(game, context, 24, 32);
    reopenCrampedStarts(game, context, {options.wheat, options.wood, options.stone, options.algae});
    return true;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
    GenerationContext replay(context.request);
    const Layout L = design(context.request, replay);
    if (const std::string m = designMismatch(L, game.map, "example"); !m.empty()) return m;
    return walkFromFirstColony(game.map, context.request.nbTeams, "the map", "").error;
}
```

Everything named here is in `shared/`; `homeMaskFor`, `anchorFor`, `kitFor` and `eligibleFor` are the generator's own lambdas over its layout.

## Generation, randomness and failure

The stages are shared functions; call them in the order the map needs. A designed generator usually runs: `design()`, which deals its home sites to the colonies with `dealStarts` before anything is keyed by colony index (a fixed order would give the same team the same ground every map); stamp the layout into a `TerrainSketch`, `layBeaches` and `writeVertices` (`Sketch.h`); `settleColonies` (`Pipeline.h`; `settleRoundColonies` for round homes on their own grass); the kits and ambient layers (`growPatch`, `seedNear`, `scatterResources`, `seedAlgae`, `stockIslands`); `clearAroundSwarms`; `guaranteeStartingResources`; `openRoad` for any walk the deposits closed; then `reopenCrampedStarts` at non-default amounts. The height-field modes run `generateHeightField`'s stages (`Terrain.h`) then `placeStarts`; the legacy point-dispersion modes place colonies before their final resource pass and interleave region division, resources and starts. Nothing forces one order, but a generator that needs a different one should say why in its header comment.

Use `context.stream("name")` for a per-attempt `std::mt19937` stream, or `context.bounded("name", count)` for a rejection-sampled bounded choice. Seed derivation is defined in `GenerationContext.cpp`: unsigned FNV-1a mixed with the root seed, followed by a fixed integer avalanche. Do not use `std::hash`, wall-clock reseeding, `rand()`, `srand()` or the gameplay RNG in generator algorithms. Noise tables and stamp caches belong to each height-map instance.

General map mutation APIs use private map-owned streams initialized from the request seed. Generation and scored trial maps never seed or bind a shared gameplay RNG. Independent target Games isolate random consumption; each target still requires exclusive ownership of its mutable state.

The same seed, generator revision and settings reproduce a world within this implementation on the same platform. Historical seeds intentionally do not promise the same maps, and cross-platform floating-point identity is not a supported contract. Bump a generator's revision when its output changes deliberately after this framework lands; no fingerprints are committed, and the pull request's sim-diff report lists every generator map that moved ([verification](verification.md)).

`GenerationService::generate()` returns generator ID, revision, seed, stage, error code and detail. It validates requests before world mutation and verifies dimensions, colony counts, starting swarms and worker counts afterward. The quantitative start proxy is an offline diagnostic, not an automatic terrain repair rule.

A failed candidate may contain partial terrain or colonies. Discard it; never reuse it as another attempt or publish it. The lobby creates a fresh game for each of its five attempts, records derived seeds and launches the successful serialized preview. The editor similarly only opens a successfully generated fresh game.

## Shapes, regions and constrained starts

Use `shared/Geometry` for transformed radial shapes and label-grid stamping. Supply a named context stream; query `maximumRadius()` when budgeting space around the shape and account for transform stretch. Shape rasterization has explicit clipped/wrapped behavior and does not guarantee connectivity after other edits.

Use `shared/Topology` for graph distances, sparse-label adjacency and passable-grid components. Choose cardinal or eight-neighbor adjacency and wrapping explicitly. These are geometry tools, not a substitute for the engine's unit pathfinding rules. Construct the appropriate passability mask for the invariant being checked.

`Regions::splitUpPoints` keeps its existing local search by default. Whole-region weighted search is optional, bounded, and does not promise a global optimum. Weights travel with points during the final shuffle. For a single site, its spacing budget is half the shorter map dimension. Weights are positive integers up to 10,000.

`placeSettlement` takes an explicit home mask and preferred building anchor. It checks the entire swarm footprint, places every requested worker, records the start and returns a diagnostic on failure. Create teams and bake the terrain first. Keep resource policy in the generator, before or after settlement as appropriate. Discard failed candidates even if a swarm has already been placed. It also weighs the workers' room, not just the swarm's: a worker tile is a free tile inside the home mask touching the swarm, so a kit filling the ground against it can leave too few. The nearest-tie pick is still the random one, and only when that site is short of room does the search fall back to the nearest site that has it, rather than failing the map.

Add optional pure `validateRequest` and `validateWorld` callbacks to the definition for relationships between settings and generator-specific invariants. Return an empty string on success or useful diagnostic detail on failure. Request validation is shared by the editor, lobby and service. Final validation runs after the common structural checks. Validate the finished terrain when later carving, resources or buildings can alter connectivity; never silently change the request to satisfy an invariant.

[Map generator framework](map-generator-framework.md) describes the shared building blocks, the generator catalog, and how resource placement and colony fairness currently work.

## Compatibility and verification

Old numeric IDs and descriptor bytes remain stable. The adapter resolves historical lake/channel/bridge sentinels and resource amounts; save files and replay files continue to contain full worlds. New options have no implicit legacy encoding.

Build and run the contract checks:

```sh
python3 tools/dev_build.py release=1 -j12 map-generator-study engine-tests
python3 test/run_tests.py --filter 'MapGeneratorDefaults/*'
python3 test/run_tests.py --filter 'CustomGameSetup/*'
```

The `MapGeneratorDefaults` suite injects a test-only generator at ID 101, constructs its actual editor controls, edits its custom option, and generates a map. It also checks defaults, ranges, mode memory, codec roundtrips, legacy sentinels, interleaved repeatability, private RNG isolation and structured failures.

Run all registered playable defaults without maintaining another generator list:

```sh
python3 tools/map_generator_study.py --count 1000 --start 20001 \
  --output artifacts/map-generator-refactor --label validation
python3 tools/plot_map_generator_refactor.py \
  artifacts/map-generator-refactor/validation.csv --baseline artifacts/baseline/summary.json
```

For targeted settings, pass a JSON configuration list with `id`, `method` and a `params` object whose keys are stable control IDs. A sample uses registered defaults plus those overrides. Out-of-range values fail explicitly. `--binary` selects a separately built historical executable for comparison.

Before accepting a generator or structural refactor, inspect fixed-seed previews and poor-performing examples, exercise range endpoints and crowded/rectangular maps, and investigate changes beyond the documented statistical thresholds. Keep generated evidence under ignored `artifacts/` and summarize findings in the pull request. The comparison plotter requires an explicitly supplied baseline study summary.

### No-growth zones are forbidden

A generator may never disable resource growth on any tile. The engine's saved
`canResourcesGrow` flag is for hand-made scenarios such as the tutorial, not for generated
maps, and `validateGeneratedWorld` refuses a generated world with even one no-growth tile.
Contain crops with terrain the player can see: sand caps and aisles (one row of sand corners
is enough to stop a crop extending), dry ground for scenery that must not spread, or leaving
the deposit out. [Game rules for map design](game-rules-for-map-design.md) has the engine
detail.

### Hand-drawn shapes come in several designs

When a generator stamps a specific drawn shape (a home module, a fort, a town plot, a garden,
a pond), give it several designs that meet the same contract, and turns and mirrors where the
concept allows. Choose one per map from its own named stream and give every colony the same
design, so the opening stays fair; neutral copies may draw their own. The same stamp on every
map is too boring, however well it plays. Canals' block kinds, City states' home kinds,
Hedgerow Country's and Breachable Highlands' centrepieces, and the home designs of
[Forts](forts.md), [Lava shield](lava-shield.md) and the [fractal maps](fractal-maps.md)
are working examples. Record the choice with `telemetry.choice`, and verify each design
pinned on its own against the previous release across sizes and colony counts. The
map-design skill's shaped-generators reference lists the traps the first sets hit: mirrored
corners, sand opposite water, closed designs costing reach, and paths paving unheld tiles.

### Maps can't be ugly

A change made for mobility, fairness or a healthier economy must not destroy the aesthetic vision the map was built on. When the fix and the picture disagree, find the version of the fix that keeps the picture; it nearly always exists. Three checks catch most of what previews miss:

- **Make added farmland fertile and visually coherent.** Place expansion wheat against existing water (or landscape-appropriate irrigation), not on distant dry ground. Measure the finished field's exact fertility and seeded growth potential; wheat counts and a tiny positive growth chance do not establish sustainable food. Keep inn footprints and harvesting access. Fill solid field sections with deliberate boundaries; avoid per-tile random thinning and noisy fringes. Inspect close-ups before long validation runs. Finite dry stock is an explicit scenario choice, not a substitute for renewable food when correcting a shortage.
- **Look at a played game, not only a preview.** Wood that the engine can spread, and shorelines stamped after the beach pass, look correct in a preview and wrong forty thousand ticks later. Compare wood tiles on a final save with the same count at tick zero (`--save final`, then `map preview final.game --report-file`).
- **Paint what the feature needs, not what protects it.** A route's protection mask and its visible surface are different things: a causeway's mask can cover its whole stroke while its sand stops at the water.
- **Draw connections in the map's own language.** A formal map's paths are straight and square; a natural map's are not. A repair that drags a diagonal or a staircase across a square design has changed what the map is.

The engine rules behind the first check — how a deposit extends, and why terrain rather than a no-growth flag has to contain it — are in [game rules for map design](game-rules-for-map-design.md).

## Instrument internal decisions

Add [telemetry](telemetry.md) alongside every generator's design: selected variants, effective
sizes, requested/placed optional features, calibration inputs/outputs, omissions and fallbacks.
Use `context.telemetry.measure`, `choice` and `fallback` with stable namespaced keys and local
subjects. Collection is disabled unless requested by the service caller (the CLI enables it
for JSON). Reuse computed values; no additional grid scans, RNG draws or expensive analysis.
Guard telemetry-only loops and dynamic strings with `telemetry.enabled()`. Validate enabled/off
output equivalence, trace repeatability and generation cost. Keep useful bounded production
metrics; remove temporary per-candidate/per-tile debug traces before finalizing. Bulk seed
analysis of internal telemetry and final-map outcomes is part of tuning a generator.

For a commented example of connected field lanes, dry clearable boundaries and
contained starter farms, see [Hedgerow Country](hedgerow-country.md).

## Recursive layouts

[Fractal maps and recursive geometry](fractal-maps.md) documents reusable halves/thirds,
rectangular Hilbert paths, travel-benefit crossing selection, and examples for cities,
reservoirs and folded roads. Keep hierarchy and validate the finished movement graph.

For an example of a city sampled through displaced district coordinates, found starts and
contained urban gardens, see [The Faulted City](faulted-city.md).

Related: [map generators](README.md).
