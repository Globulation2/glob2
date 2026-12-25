# Simulation state and field computation

Current simulation state, deterministic randomness, terrain rules and scheduled field publication. For change verification, use [simulation verification](../development/simulation-verification.md).

## Domain state

A `Team` is a colony; a `Player` controls a team, and several players can share one.
For timing and scheduling, start with `src/game/Game_sync.cpp` and `src/engine/EngineRun.cpp`.

## Entity population order

Each team owns append-ordered intrusive unit and building lists. The hooks live
outside `UnitState` and `BuildingStateRecord`; immutable worker records never
contain owner-thread links. `myUnits` and `myBuildings` remain allocation and GID
lookup tables. They are not population iteration APIs. Creation appends, removal
unlinks before destruction, and conversion unlinks from the source before
appending to the destination. Surviving entities keep their position, including
in-place building upgrades. Capability and service lists remain independent.

Read-only population queries use `liveUnits.entries()` and
`liveBuildings.entries()`. A walk that can change membership uses the scoped
`mutableWalk()` cursor. Membership removal repairs all active cursors, including
removal of a pending item or the original tail. Arrivals after a cursor starts
wait for its next traversal. Team phases remain sequential: a converted arrival
can participate if its destination has not yet started its walk. Dead marking
retains the existing destruction phase.

Worker observations expose compact immutable `unitsForTeam(team)` and
`buildingsForTeam(team)` ranges plus direct GID lookup indexes. Record order
follows population order; consumers must not assume ascending slot IDs. Operations
whose public contract requires ID ordering implement that ordering locally.

Save format 166 writes counted entity records in population order with their
existing IDs, followed by cross-reference payloads. Older slot formats bootstrap
ascending slot order; current loads restore the exact saved order. Team checksums
include ordered entity hashes and the persisted live round-robin task cursor.
Task swapping visits at most four distinct live candidates per team tick, rather
than probing potentially empty slot IDs. This intentionally changes scheduling
and replay trajectories; the save support floor is unchanged.

Deep list/table consistency sweeps belong to explicit diagnostics and tests,
not normal ticks. Rebuilding building capability lists never reconstructs or
reorders population membership.

## Routine desynchronization checksums

Routine checks run from existing immutable world snapshots on the shared compute
executor, with a four-turn delivery deadline (`ChecksumDeliveryDelay`). Their
field selection and cheap XOR/rotate mixing follow the original routine path: selected entity state,
entity RNG fingerprints, relationship counts/presence and team facts. Immutable
unit/resource/terrain catalog fingerprints contribute without definition walks.
Pointers, padding and capture identities are excluded. Zero-worker configurations
compute at admission; worker configurations wait for workers at a missed
deadline. This is a non-cryptographic error detector with the original mixer's
collision limitations.

Local and AI-only games omit map-cell sweeps. Remote sessions sample the captured
subset of the original map checksum at absolute simulation ticks divisible by
32: terrain, resources and stock, building/ground/air occupancy and forbidden/farm
masks. Live games and replay loading derive this policy from the same recorded
player types; AI-only turn sessions omit map sweeps. Map sampling can lag a change
by up to 31 simulation ticks, but network detection also depends on report cadence.
With continuous advancement and the default 25-turn report interval, map samples
are reported every 800 turns (the common multiple of 32 and 25); pauses change
that alignment. Transient changes may escape. Visibility, fertility and guard/clear
masks are not added to routine
coverage. Scripts, world RNG, scheduling and uncaptured bookkeeping also remain
outside it. Explicit `Game::checkSum(..., heavy=true)` retains the existing deep
live-world diagnostic, including the statistics/RNG word mixer.
See [routine and deep checksums](../development/headless-replays.md#routine-and-deep-checksums)
for coverage and developer controls.

Format 168 changes routine checksum values, delayed delivery and replay/network
acceptance while preserving the minimum supported save version. Its simulation
version separates peers using the earlier checksum scheme. The explicit legacy
checksum adapter remains available for diagnostic fixtures.

## Deterministic randomness

- Units and buildings own saved private `EntityRandom` PCG32 streams (format 151).
  Entity decisions use `entityRandom.nextU32()`; randomized map pathfinding takes
  the moving unit's stream explicitly. Initialization salts the game seed with
  kind, full GID and slot generation without consuming another stream. Upgrades,
  repairs and ownership conversion preserve progress; reused slots get fresh streams.
  Both state words participate in entity checksums and snapshot records. Older
  saves initialize missing streams once and then run only the new behavior.
  Starting maps are reseeded with the final match header; saved resumes retain state.
  Team has no independent draws or stream. `python3 test/check_entity_random.py`
  checks that production code cannot implicitly draw `syncRand()` or process-global `rand()`.
- Format 152 adds separate saved PCG32 streams owned by the map for growth-job
  seeds, immediate reference growth, resource stocks, placement and smoothing.
  Each SGSL story has its own stream, salted by its source-order index. All streams
  are seeded directly with the match/request seed and fixed domains; no parent
  stream is consumed. Both words participate in deep diagnostic checksums;
  routine snapshot checks omit these world-owned streams.
  Older saves initialize missing streams once. Fresh match headers reset template
  progress; resumed saves retain it. Resource-growth jobs retain a private MT19937
  scan stream, with separate PCG32 decisions per source tile. Additional decisions
  at one source cannot change another source's draws or the scan schedule.
- AI controllers already own saved MT19937 streams derived from game seed and
  player number. Helpers now take that stream explicitly, including placement,
  shuffling and strategy selection; no thread-local binding chooses their owner.
  Each controller still permits at most one decision in flight.
- Generation mutates only its target map's streams, and scored trial maps initialize
  independently. Test-game map selection and each AI seat use distinct domains.
  The historical `Game::syncRandom` record is retained for save/test diagnostics
  but has no production consumers or per-tick advancement. The source contract
  rejects implicit RNG calls throughout production code; legacy utility bindings
  remain only to support older test diagnostics.
- Random consumption is isolated, but map mutations, interactions and execution
  order remain sequential. Keep iteration and tie breaking deterministic; never
  depend on pointer ordering, hash-table iteration or thread scheduling. These changes alter resource ecology, map placement and
  legacy summons, in addition to the entity trajectory changes in format 151.
  Gameplay review remains necessary.
- Keep rendering, particles, animation and other presentation-only randomness off
  `syncRand()`. Use a presentation-owned generator such as `GameGUI::effectsRandom`,
  so visual effects can change, run at any frame rate or move to another thread
  without consuming simulation draws.
## Client boundary

- Simulation/client boundary (`src/engine/sim/`). Simulation code must not call `GameGUI`;
  it talks to the client through value channels. `GameGUI` owns the event/request
  queues; `Game` owns the stable script endpoint (inactive without a GUI):
  - `ClientEvents`: lossless queue of notices the simulation publishes (team
    `GameEvent`s, chat, voice, marks, pause, ghost removal, building removal, unit
    conversion, executed orders, script presentation), a latest waiting-player mask,
    and a per-tick pulse (`Team::wasRecentEvent` for every team). Network-wait notices
    consume the client mask so they can change during a stall without recapturing
    the retained world. `Game::executeOrderAndNotify` publishes
    the order effects; `GameGUI::consumeClientEvents` applies them after each order,
    after each engine tick, and at the start of `step` and `drawAll`.
  - `ClientCommandSink`: the presentation commands map scripts issue (building and
    flag choices, GUI elements, highlights, Space swallowing, script text). SGSL,
    USL and JavaScript map scripts call it instead of `GameGUI`. Its two read
    methods are legacy USL queries; do not add more. `Game::scriptClient` forwards
    directly during serial execution. At threaded startup it receives the current
    ordered choices and aliases, then updates its own enablement mirror and enqueues
    commands. Queries never wait for GUI consumption. USL retains this same stable
    endpoint across mode changes.
  - `ClientRequests`: a latest-value `ClientView` (viewport, observed building,
    overlay, debug layers) and a lossless command queue (the SGSL Space
    acknowledgement). `Game::applyClientRequests` applies them at the start of
    `Game::advanceLiveSimulation`; only the observed building records
    `Building::unitsFailingByReason`.

  Client code holds entities as `BuildingRef`/`UnitRef` (gid plus `scriptIdentity`)
  and resolves them through `Game::resolveBuilding`/`resolveUnit` at each use; do not
  keep `Building*`/`Unit*` across ticks in client code. Queue and pulse access are
  synchronized. Draining swaps out one batch under a short lock, then delivers it
  without holding the lock; notices published during delivery wait for the next
  drain. Channel resets require a lifecycle boundary with producers stopped.
- Team capacity is `Team::MAX_COUNT` (16), shared by colonies and controller slots.
  `MAX_COUNT_ON_DISK` (32) is the fixed GameHeader player/alliance layout, not a
  selectable match size. Team masks are 32-bit; packed growth coverage requires
  three masks to fit a 64-bit word (at most 21 teams in that representation).
  Unit/building identifiers must also fit below the 16-bit empty-entity sentinel.
  Team iterators must use the live match count; a full array has no null end slot.
  Format 127 counts Maxima opponent records and script-generation team slots;
  older formats retain their historical 12-slot layouts. Text header alliances use
  indexed slots from format 127; binary header bytes stay unchanged. Custom-game
  preferences version 4 counts colony records and still reads the twelve records
  written by versions 1–3. The building-generation
  plane must be remapped when loading old saves. Never substitute a live capacity
  for a historical serialized length. Save floor 58 remains unchanged.
  Warrush probes one capacity slot every two ticks (32 ticks for sixteen slots).
  Empty slots fall through to normal decisions, preserving smaller-match timing.
  Replay floor 127 gates the new capacity; network protocol 51 additionally
  requires the format-128 compact save reader. Older saves load into the current
  simulation.
- `.map`/`.game` files are gzip level 6 by default (`FileManager::writeGzipAtomic`/
  `writeGzipAtomically` in `libs/gag/src/FileManagerGzip.cpp`; the gzip header carries
  a zero timestamp and OS=unknown, producing deterministic bytes with the same
  zlib encoder). This is a container change, not a save-format schema change: the bytes
  inside the gzip stream are exactly what today's serializer already writes, so it
  does not need a `VERSION_MINOR` bump. Reading is transparent and extension-driven:
  `FileManager::openInflatingInputStreamBackend`/`glob2OpenMapOrSaveInputStreamBackend`
  inflate a `.gz`-suffixed path and reject corrupt/truncated gzip data; a raw legacy
  file with no `.gz` sibling still loads unchanged. `glob2PreferGzipReadPath`/
  `glob2GzipWritePath`/`glob2ListMapOrSaveFiles` (`src/map/io/MapHeader.cpp`) are
  the read/write path-resolution helpers most call sites should use rather than
  hand-rolling the `.gz` suffix logic. Replays and network protocol gates are
  unaffected.
- Terrain simulation properties retain the fixed layout in `src/map/TerrainProperties.h`,
  indexed by stable 16-bit `TerrainType` IDs in a map-owned immutable `TerrainRegistry`.
  Use `map.terrainProperties(type)` for a terrain or `map.terrainPropertiesAt(...)`
  for a cell; the global constexpr table defines only the built-ins. Walking, swimming, flying, building eligibility,
  resource habitats, irrigation, movement rates, health and projectile obstruction
  are independent capabilities. Use a property predicate when asking what a cell
  permits; compare IDs only when its identity is the actual question (for example,
  an editor brush or a generator's material selection).
- `Map::terrainSeed()` is presentation state saved with the map (format 138): it salts
  the terrain material hashes so maps look distinct; generators derive it from their
  request seed and the editor can reroll it. It is never read by simulation code and
  is not in `checkSum()`; see [terrain materials](../assets/terrain-materials.md).
- Terrain is stored once per map vertex (`Map::vertexTerrain`, save format 146).
  Vertex (x,y) is the top-left corner of cell (x,y); `cellCorners(x, y)` returns the
  top-left, top-right, bottom-left and bottom-right corners. A cell's rules come
  from its corners through `combineCornerRules` (`TerrainPropertiesLayout.h`):
  corners with equal property profiles keep that exact profile. Otherwise, count
  walking, swimming and blocked corners. Two or more blocked corners make the
  cell impassable on the ground. Otherwise walking or swimming wins by count,
  with walking winning a tie between the two. Thus three water corners and one
  grass corner swim, two grass and two water corners walk, and three blocked
  corners and one grass corner stay blocked. Different water profiles can join
  without creating an impassable transition. All eight numeric modifiers use the
  arithmetic mean of **all four corners**, independently of the movement vote:
  ground and air speed, ground and air health, growth, fertility, inhibition and
  shoreline support. Q8 values are summed in signed 32-bit integers and divided
  by four, rounding toward zero. A 100%/200% speed boundary therefore has 125%,
  150% and 175% cells when one, two or three corners have the higher speed. Damage and healing are signed
  rates and can offset each other; fractions below one Q8 unit round to zero.
  Building, flight and growth permissions require all four corners, so a boundary
  between two buildable terrains is itself buildable, while projectile blocking and shoreline flags require any corner.
  Resource masks are intersected and mixed profiles have no automatic farming
  material. Shore transitions blend ecology instead of using a fixed shore
  profile, so partial inhibition and shoreline support affect nearby crop growth.
- A per-map `CellRuleTable` (`src/map/CellRules.h`) compiles each corner combination
  once: properties, movement costs per swimming class, air costs and resource
  habitat. Cells store only a rule index; rule t is the uniform cell of type t, and
  mixed combinations follow in the order the map first needs them, up to 65536.
  Snapshots, gradient preparation and AI observations share the table immutably.
- `Map::terrainTypeAt` returns a cell's terrain when its corners agree and
  `MIXED_TERRAIN` otherwise. That sentinel is never stored; never index a table
  with it. The script-facing `getTerrainType` maps mixed cells to the unknown
  category. Write vertices with `setVertexTerrain`, `paintVertices`,
  `paintVertexSquare`, `assignVertexTerrain` or `fillTerrain`, and batch edits with
  `editTerrain()` so snapshots, topology and ecology caches stay consistent.
- Grass directly against water is legal: such cells are unbuildable and walk
  with at least two grass corners, otherwise they swim. Beaches are a painting and generation convention. `paintVertices`
  (by default) and `paintVertexSquare` turn an opposite vertex next to painted
  grass or water into sand. `Map::layBeaches()` handles a whole map independently
  of scan order and turns both sides of every grass/water contact into sand, a
  two-vertex beach. Editor terrain brushes stamp vertices; the smallest
  figure is one vertex.
- Files older than format 146 convert at load. Their classic corner grid gives the
  vertices; then a vertex touching a cell that held a non-classic terrain takes it,
  preferring the cell it is the top-left corner of, then the cells to its top-left,
  top and left. A classic ID that disagrees with its cell's corners (an older direct
  cell edit) is kept the same way. Where two different whole-cell terrains touch,
  the cell converted first loses corners and becomes a transition. Saved sprite
  frames are skipped.
- Detailed terrain rendering resolves shipped appearances through a
  presentation-only material catalog, corner coverage resolver and CPU compositor.
  The catalog (`content/data/terrain/`, one file per material) defines them independently of gameplay
  IDs; `TerrainPresentation.h` retains semantic editor and image-interchange
  metadata. See [terrain material authoring](../assets/terrain-materials.md) for
  variants, boundary profiles, asset validation and cache behavior. Visual catalog
  changes must not change saved state or simulation RNG use.
- Built-in terrain is table-driven. `TerrainGroup.h` defines one property profile per
  gameplay group; `TerrainGroupTable.h` gives every `TerrainType` its group as a
  constexpr table, from which `TerrainProperties.h` derives the inline per-cell
  profiles; `TerrainCatalog.cpp` holds each type's external name, string-table label
  and semantic colours behind `TerrainCatalog.h` (`terrainTypeDefinition`,
  `terrainTypeByName`) and defines `TerrainPresentations`. Editing a name or colour
  therefore recompiles one file. Members of a group are byte-identical
  profiles, so the registry deduplicates them into one property index; use
  `terrainGroup(type)` for palette and reporting buckets, never for simulation rules.
  Adding a type is one enumerator, one group row, one catalogue row, one label and one
  material binding, plus the format gate below; adding a group is one profile and,
  when gated, one `ExperimentId`.
- Format 141 raised the built-in count from 7 to 31; format 146 retired the two
  shore types (IDs 5 and 6), moving the catalogue down by two to 29; format 191
  appended the grass and sand looks (`LUSH_GRASS`, `DRY_GRASS`, `DUNE_SAND`,
  `PALE_SAND`, in the Grass and Sand groups) for 33; format 195 appended `SANDSTONE`
  (Paths), `PUMICE` (Rough) and `FROZEN_LAKE` (Ice) for 36; format 196 appended
  `WIND_SWEPT_SNOW` (snow and ice, like deep snow) for 37; format 197 appended
  `WEATHERED_SANDSTONE` (Barren, like dirt) for 38; format 198 appended
  `WINDY_SAND_DUNE` (Sand, like sand) for 39; format 199 appended `HARDPAN`
  (Rough, like mud) for 40; format 200 appended `TUNDRA` (Barren, like dirt) for 41; format 201 appended `VOLCANIC_ASH` (Barren, like
  dirt) for 42; format 202 appended `GLACIER_ICE` (Ice, like ice) for
  43; format 203 appended `OVERGROWN_ROAD` (Paths, like road) for 44; format 204 appended `LATERITE` (Barren, like dirt) for 45; format 206 appended `CLIFFS`
  (Obstacles, like hedge) for 46; format 207 appended `MOLTEN_LAVA_POOL` (Lava, like lava) for
  47; format 208 appended `SLATE_ASHLAR`, `BASALT_CAUSEWAY` and `SCORIA_BLOCKS` (Paths, like
  road) for 50; format 209 appended `RIME_ASHLAR`, `MOONSTONE_LOZENGE` and `FROST_PINWHEEL`
  (Paths, like road) for 53; format 210 appended `ARCTIC_TUNDRA` (Barren, like dirt) for
  54; format 211 appended `GLACIER` (Obstacles, like cliffs) for 55; format 212 appended `ICEFALL`,
  `SANDSTONE_BENCHES`, `OBSIDIAN_RIDGE`, `GRANITE_TORS` and `TRAVERTINE_TERRACES` (Obstacles, like
  cliffs) and `PENITENTES`, `TERMITE_MOUNDS`, `HOODOOS` and `PETRIFIED_STUMPS` (Ridges, like rock
  spires) for 64; format 216 appended `STEPPE_GRASS` and `MOOR_GRASS` (Grass, like grass) for
  `TERRAIN_COUNT` 66.
  Built-in IDs only
  ever grow at the end, but custom IDs follow the built-ins, so appending a type needs
  a format gate. The `TerrainType` enum in `src/map/TerrainType.h` is closed at
  these 64, because about half of the code includes it: a new built-in takes the
  next ID as an `inline constexpr TerrainType` in `src/map/TerrainBuiltins.h`,
  which also holds `TERRAIN_COUNT`, so adding a terrain rebuilds only the tables,
  the catalogue and the code sized by the count. `TerrainRegistry::savedBuiltinCount` gives a file's built-in count
  (from `src/map/io/TerrainFormatHistory.h`: `TERRAIN_COUNT_BEFORE_CATALOGUE`, `TERRAIN_COUNT_BEFORE_VERTEX`,
  `TERRAIN_COUNT_BEFORE_GROUND_LOOKS`, `TERRAIN_COUNT_BEFORE_SANDSTONE_PUMICE`,
  `TERRAIN_COUNT_BEFORE_WIND_SWEPT_SNOW`, `TERRAIN_COUNT_BEFORE_WEATHERED_SANDSTONE`,
  `TERRAIN_COUNT_BEFORE_WINDY_SAND_DUNE`, `TERRAIN_COUNT_BEFORE_HARDPAN`,
  `TERRAIN_COUNT_BEFORE_TUNDRA`,
  `TERRAIN_COUNT_BEFORE_VOLCANIC_ASH`, `TERRAIN_COUNT_BEFORE_GLACIER_ICE`,
  `TERRAIN_COUNT_BEFORE_OVERGROWN_ROAD`, `TERRAIN_COUNT_BEFORE_LATERITE`, `TERRAIN_COUNT_BEFORE_CLIFFS`,
  `TERRAIN_COUNT_BEFORE_MOLTEN_LAVA_POOL`, `TERRAIN_COUNT_BEFORE_ROCK_PATHS`,
  `TERRAIN_COUNT_BEFORE_ICE_PATHS`, `TERRAIN_COUNT_BEFORE_ARCTIC_TUNDRA`, `TERRAIN_COUNT_BEFORE_GLACIER`,
  `TERRAIN_COUNT_BEFORE_ICEFALL` or `TERRAIN_COUNT_BEFORE_STEPPE_GRASS` for older files),
  `TerrainRegistry::currentTerrainId` remaps its saved IDs, and
  `TerrainRegistry::deserialize` takes that count. Custom registries re-serialize
  with shifted IDs, so their digest changes and replays that embed one no longer
  verify.
- Runtime types inherit a shipped appearance and occupy vertices like built-ins.
  Any paintable built-in is a valid `base` or `appearance`. Import definitions through
  `Map::importTerrainDefinitions` before a match or in the editor. It validates and
  compiles the complete replacement before publishing it, preserves existing IDs,
  and appends new keys in sorted order. Scenes and gradient jobs retain the same
  registry snapshot; inner loops borrow indexed data. Scenes resolve each
  vertex's shipped appearance through the registry; the compositor resolves equivalent aliases
  to the same material without scanning custom definitions. Render caches bind the
  registry snapshot and actual asset revisions. Saved custom colors remain
  authoritative for previews and minimaps; built-ins use catalog palettes.
  All terrains are available to map authors without experiment flags. Terrain
  properties apply unconditionally, including imported definitions.
- Trail retains stable terrain ID `4` (`TRAIL`). Its external name and translation
  keys remain `road` for scripting, reports, editor actions and existing files.
  The material catalog chooses the detailed appearance for that ID.
- Ecology caches terrain-only land and aquatic fields for the map's lifetime.
  Normal growth, harvesting, unit movement and building placement do not rebuild
  them. Map replacement invalidates them; terrain edits invalidate them only when
  effective fertility contributions, inhibition, shore support or local growth
  factors change. Habitat-only edits update the resource masks of the cells around the vertex, and other
  capability changes retain the fields. A query inside an edit batch observes all
  preceding changes; closing the batch does not discard an already-current field.
  The weighted kernels preserve the classic paired water/inhibition and rotated
  shoreline probes; growth reads their cached results. Fields use Q16 integers,
  while opportunity rates use `Fertility::kRateScale` (three times Q16) so wheat
  retains positive growth even at the smallest nonzero fertility. Keep these
  units distinct. Weighted contributions below one Q16 quantum round down;
  classic terrain probabilities retain their exact integer numerators.
  `Tile::canResourcesGrow` is the saved scenario override;
  `Map::canResourcesGrow` also checks the terrain capability.
- Save format 136 embeds custom IDs, keys and fully resolved properties and presentation
  before the tile data. Legacy numeric presentation fields are retained verbatim
  for round trips and checksums; the material catalog controls detailed drawing.
  Bounded JSON byte chunks support binary and text streams.
  Serialization emits definitions in canonical ID order, with object fields in key
  order, and import/load
  releases the parsed JSON tree before compilation to bound temporary memory.
  Loading rebuilds compiled tables before restoring dependent caches;
  it never consults authoring JSON files. Earlier files use the built-in registry;
  pre-134 files also derive canonical IDs from legacy sprite ranges. Save floor 58
  remains unchanged. Building format 137 adds the per-game building catalog; replay
  floor 137 and network protocol 57 introduced those simulation/catalog gates.
  The completed-tick observation phase introduced replay floor 139. Runtime resource
  catalogs introduced replay floor 140 and network protocol 59.
  Damage-weighted routing and idle safety introduced replay floor 142 and network protocol 60.
  Engine snapshots and scheduled AI decisions introduced replay floor 143 and network
  protocol 61; building artwork raised the protocol to 62. Vertex terrain set replay
  floor 146; greedy-only fetching (format 147) and scheduled building gradients
  (format 148) set the current replay floor before growth integration. Delayed resource growth sets
  replay floor 149 and network protocol 67; building area effects set replay floor 150 and network protocol 68; private entity RNGs raise the replay floor to 151 and private world/story RNGs raise it to 152.
  Loading earlier saves rebuilds cached routes on maps with terrain health effects;
  current saves retain their completed and pending fields for exact continuation.
  Custom registry checksums hash canonical serialized fields, not struct padding.
  Built-in-only maps keep their previous terrain checksum contribution. Existing
  map-content hashes cover the embedded section for LAN, online and verification.
- Routing values expected terrain damage at **20 ticks per HP**. For damage rate
  `d` HP/tick, the effective travel cost is `travel * (1 + 20*d)`. Compile the
  speed-adjusted cardinal cost once, round its weighted value to nearest integer,
  then derive the diagonal with the existing `cardinal*14/10` integer rule.
  Ice therefore costs 33 straight and 46 diagonal; grass remains 10/14. Healing
  gives no discount. Ground cost profiles remain shared by preparation cost, independent of
  unit type, current HP or hospital availability. Strategic travel/influence
  fields retain travel-only costs; route-derived distance estimates include the
  preference penalty and can consequently make long hazardous jobs less attractive.
  Authored extremes saturate at cardinal 181 (diagonal 253), preserving compact
  fields and readable maps. Finite field range still limits very long costly routes.
  Idle units on safe ground never wander onto damaging terrain. Idle units already
  exposed follow a lazily built shared reverse escape field, allowing hazardous
  intermediate steps. Ground escape fields are keyed by team, movement access and
  whether the unit is escaping forbidden paint. Amphibious preparation uses the
  team's most common ratio. A ratio change rebuilds this synchronous derived field
  on its next query, so eviction and save/load keep identical directions. Air
  safety fields ignore forbidden paint and
  share across teams.
  Buildings, terrain and forbidden paint invalidate ground fields. Resource edits
  invalidate only the movement classes whose blocking properties changed; stock
  changes alone do not. Air fields react to terrain and air-blocking resources. Occupancy is checked at the next step and
  does not invalidate either field. Unreachable results are cached too. The cache
  retains at most 64 MiB of 32-bit field cells (or one field on larger maps), evicting
  least-recently-used profiles; temporary propagation queues are additional memory.
  Complete synchronous rebuilds consume no RNG, so
  cache eviction and save/load discard cannot change directions or timing rules.
  A cold query can still require a full-map build; subsequent queries inspect eight
  neighbors. A unit waits if traffic blocks every descending step. Flyers use their
  separate air damage rate. These rules are preferences for travel, not
  guarantees against lethal crossings or overrides of explicit local combat moves.
- On maps with air routing constraints, exploring flyers commit to goals, because
  memoryless exploration steps undo routed and detour steps. Goals live in the saved
  target fields, and exploring flyers count a hazard's surcharge four times
  (`waryRouteCost`), so they take long detours before they burn.
  - Explorers at a flag (`src/unit/UnitFlagPatrol.cpp`) take the first of these that
    applies:
    1. Look at ground in the flag's range that has faded from the nearest safe tile.
    2. If no tile of the stretch they are on overlooks it, go round the hazard, by up to
       160 tiles and outside the range if need be. Failing that, cross to the viewpoint
       that shows the most for the price, provided the trip there and back leaves them
       above their medical threshold.
    3. Leave the hazard, or a perch for clearly larger safe ground.
    4. Tour the safe ground, longest unseen first. When all of it is fresh, circle the
       flag and turn back at a hazard.
  - The patrol widens by up to 16 tiles if the flag's range holds too little connected
    safe ground. Ranges above 32 are patrolled at 32.
  - A free explorer (`src/unit/UnitExploration.cpp`) whose step would enter damaging or
    impassable terrain heads for the nearest unseen safe tile. It crosses, within the same
    health limit, only when no ground reachable without damage is worth another look.
  - Travel to a flag has no health limit: a flag behind a hazard too wide to survive still
    draws explorers to their death.
- Flyers use movement class 8 in the same material, building, guard, clearing and
  forbidden gradients as ground units. Legacy ground IDs 0–7 remain readable;
  live ground lookups use access IDs 0, 3 and 7;
  all flyers share one class regardless of speed or other capabilities. The air
  profile combines `airSpeedQ8` and `airHealthQ8` with the same damage preference,
  integer costs and scalar/SIMD/backend kernels. Flyable terrain and resource
  `blocksAir` determine access; buildings and ground occupancy do not obstruct air.
  Fields omit transient traffic, while stepping checks the air occupancy layer.
  On maps without air terrain constraints or air-blocking resources, flyers
  retain direct angular steering and local traffic
  avoidance, and choose food, healing and upgrade buildings using the historical
  geometric distances, including inn rebooking. Building-job admission and
  explorer/warrior flag recruitment also retain their geometric checks. These
  queries do not allocate air fields. Shared
  queries still choose resource and clearing goals;
  ordinary building/resource travel does not follow a field at every step.
  A derived summary invalidated alongside air safety selects the policy again
  after edits or loading. Guard balancing retains its field-based steering.
  Forbidden zones apply only to ground units: flyers ignore them in steering,
  destination fields, clearing and hazard escape. Painting a forbidden zone does
  not disable direct flight. Cold building queries initialize synchronously
  and expand lazily; warm refreshes use the existing fixed-deadline pipeline.
  Hiring borrows the same immutable building generations, and idle clearers use
  the existing claims and clearing fields. Constrained arbitrary targets use
  common A* with the air profile and the field cost limit; blocked targets are
  approached from an adjacent accessible cell. Historical flying action values
  remain readable and select the same direct/constrained policy. Format 171
  appends air routing slots and remaps historical seven/eight-class strides;
  format 169 retains the released delayed-ground layout and draft format 170
  is rejected. Format 172 adds tagged order checksum metadata. Format 173
  combines delayed-ground demand with air slots, reading master formats 168/169
  and earlier air formats 171/172 with their independent layout gates. The
  released save floor remains 58; format 174 appends adaptive resource scheduling
  and ground movement counts without changing released layouts. Replay acceptance
  begins at 174.
- Registry compilation calculates movement and air costs once, deduplicates cost
  profiles and caches distinct edge steps. Runtime gradient setup scales with
  distinct profiles, not registered IDs. Uniform, binary swimming and general-cost
  kernels dispatch outside cell loops. The general kernel has scalar, SSE2 and NEON
  implementations and compiled 64/128/256 bucket rings. Map counts select the smallest
  safe ring from terrain present; unused slow definitions cannot enlarge it. Search
  setup validates reachable edge costs against the selected ring before changing a
  field, because a too-small ring can alias a future cost layer. Keep validation out
  of cell/neighbor expansion; compact production snapshots bound it by distinct costs.
  Capability counters keep health, air and projectile shortcuts independent of
  registry size. The point-to-point A* prices its octile heuristic at the cheapest
  cardinal and diagonal entry among the cell rules present (`Map::routeStepFloor`).
  Map property queries use a derived two-byte index plane into deduplicated
  fixed-layout property structs, keeping equivalent custom IDs out of the hot
  property working set. Canonical tile IDs and persistence remain unchanged.
  Maps lazily cache a one-byte cost-profile plane and only the distinct costs
  present in that plane per queried movement class,
  removing the ID-to-profile lookup from general-cost cell loops. These planes
  share ownership with searches/jobs and invalidate together with terrain snapshots.
  Eager fields, resumed building searches, worker snapshots and strategic travel
  share compiled integer costs and reusable scratch storage.
- Runtime-terrain performance qualification compares equivalent maps with the
  current built-in count (`TERRAIN_COUNT`), 259 and 1,024 definitions, plus
  distinct-cost and 16,384-type stress cases. The maximum catalog fixture assigns
  aliases in 16×16 blocks so intermediate paint operations stay within the
  separate 65,536-corner-rule limit; it retains all catalog definitions but does
  not place every identity on the map. Use release
  builds on a quiet machine, warm up, randomize paired execution order and collect
  at least ten repetitions. Report CPU and wall time separately, with rendering
  and memory costs. Repeatable regressions over 2% full-match CPU or 5% terrain
  kernel time block acceptance; noisy measurements do not establish a pass.
- Keep the terrain index domains explicit when changing this code:
  canonical `TerrainType` IDs identify saved definitions; property indices select
  deduplicated simulation structs; per-swimming-class profile bytes select movement
  costs; scene appearance IDs select shipped visual materials. None is a valid
  substitute for a canonical ID in serialization or scripts. These derived planes
  are rebuilt from the registry and cells, never serialized. Registry factories
  publish `shared_ptr<const TerrainRegistry>`; copying a registry is private because
  authoring presentation strings borrow its owned key/name storage.

## Completed world observations

- `Game::observeCompletedWorld` is the common owner coordinator for graphical,
  headless, replay and direct stepping. At a new completed boundary it publishes
  due map, hiring, statistics and targeting results; captures one immutable world;
  then submits world consumers using named views of that same handle. Engine AI
  admission receives that handle explicitly. Due AI orders are delivered separately
  into the ordered command schedule, validated against live state, then executed.
  `Game::advanceLiveSimulation` only mutates live state and advances the tick; it
  neither captures nor submits preparation. `Game::step` is the direct caller's
  observe-then-advance entry point: it also updates unpolled JavaScript visibility
  history, but leaves AI polling and order execution to its caller. There is no
  deferred-step variant or runtime optional-snapshot fallback.
- Observation T represents the completed world after publication and before the
  orders for its next advancement. Orders and simulation mutations first appear
  in observation T+1. A published observation is never reconstructed to reflect
  an order acknowledgement. Synchronous order validation and demand queries still
  use live state. Every newly admitted background job has a later publication or
  order-delivery boundary; configured zero-delay AI/statistics now mean one tick.

  | Consumer | Observation input | Effective delay | Publication / first consumer |
  | --- | --- | --- | --- |
  | AI | Shared AI view of T | max(1, configured 0–16), default 14 | T+delay into the ordered command schedule |
  | Hiring | Shared entity and route views of T | 4, staggered refresh 8 (saves keep their rules) | T+4 before capture; live worker assignment |
  | Statistics | Shared statistics inputs of T | max(1, configured 0–8) | T+delay before capture; statistics and presentation |
  | Targeting | Shared targeting view of T | configured 1, 2 or 4, default 2 | T+delay before capture; live turret firing |
  | Claim routes | Shared claim-route view of T | 8 (`--claim-route-delay` 1–8 for experiments) | T+delay before capture; live claim workers |
  | Periodic gradients | Shared gradient view of T | configured 1–16, default 8 | T+delay before capture; live routing |
  | Building gradients | Shared building-gradient view of T | initialization 1 tick; refresh configured 1–8 (default 8); standalone maps use synchronous live queries | T+delay before capture; live routing |
  | Resource growth | Shared growth view of T | configured 1–16, default 8 | T+delay before capture; live resources |

- Initial setup and restore establish an observation before admission. Initial AI
  command slots are null until a decision's delivery deadline. Pause, pacing and
  network stalls retain the current observation and admit no duplicate world
  work. Authoritative jobs are admitted once per logical tick independently of
  local readiness, including an initially paused boundary; AI polling still pauses.
  An unpause order leaves the simulation tick unchanged until the next order
  delivery phase, so restored outputs due at that tick cannot be skipped.
  Actual paused edits explicitly invalidate its observation revision, so
  the same tick can have a new immutable identity. Order acknowledgements and
  waiting-mask changes only update client/command state.
- Format 167 saves map publication/submission phase markers. Restoring an already
  observed boundary neither advances its queues again nor resubmits its jobs.
  Earlier supported saves retain their completed pending outputs and historical
  deadlines, including zero-delay outputs; they are never regenerated from the
  loaded world. New admissions use the new timing rule. The current replay floor
  is 174, also requiring adaptive resource scheduling and integrated air/delayed publication; simulation revisions keep
  these trajectories separate from earlier executions.
- The simulation preset always includes catalogs, terrain, resources, occupancy,
  areas, visibility, entities, teams, rules, published resource fields, growth and
  cumulative statistics inputs.
  `CaptureOptions` adds the ordinary presentation preset (session, effects and
  compact statistics), with explicit history, telemetry, entity-diagnostic and
  annotation options. Consumers do not contribute arbitrary capture masks.
  Complete snapshots still share unchanged components and refresh dirty map
  chunks in reusable buffers. Capture constructs only components that need filling;
  reused and unrequested components require no placeholder records. Paused edits,
  configuration changes and world replacement retain explicit invalidation
  boundaries. A cold option may widen an explicit inspection capture at an
  unchanged boundary, reusing all
  existing components without another entity extraction. Normal runtime options
  are fixed by the first observation request, even when presentation preparation
  is busy. Repeated requests reuse that handle; requesting an omitted payload is
  an error rather than permission to enrich it from live state. Camera
  extraction uses the retained full observation. Graphical sessions freeze the
  optional view inputs before capture so paused panel/debug toggles can project
  from that observation; headless consumers retain only their requested inputs.
  Store caching tracks tick, observation and configuration revisions, and map
  generations. Runtime callers establish a new observation only at the next tick
  or `Game::invalidateObservation()` for an explicit owner edit. Invalidating the
  standalone inspection cache does not revoke an established owner observation;
  live entity helpers and orders cannot refresh that retained handle.
  Named views drop unwanted extras.
- TeamStats counts living non-flying units by their actual ground movement
  class during its existing snapshot scan. These counts support population
  reporting, not gradient admission: the unified scheduler uses demand on each
  exact field. The Population chart retains the movement bands; history predating
  their collection is unavailable rather than zero. Building fields retain their
  query-triggered refresh and idle-expiry rules.

## Scheduled gradient work

- Periodic material, shared-market, guard, clearing and forbidden-escape fields
  share Adaptive24: demand makes a field eligible, and the deterministic integer
  model admits refreshes with predicted net benefit of at least 24 direction-cost
  units over capture-relative offsets 8..127. Warm admissions for each exact
  field are at least 32 ticks apart, including reactive recovery; publication
  remains eight ticks after capture. Cold initialization remains immediate. A demanded field whose serving
  capture reaches 256 ticks is eligible for a safety refresh, subject to
  capacity and publication delay; idle fields remain idle. There is no
  round-robin filler or global one-field-per-tick quota. Cold initialization and
  explicit reactive recovery remain available without a model benefit prediction.
  Stable key order determines admission, and skipped work leaves capacity idle.
  One exact field can have only one queued or in-flight replacement.
  The twelve selected inputs describe serving-capture age, movement queries over
  32 and 128 ticks, effective target additions/removals with captured-count
  fractions, and since-capture contradiction counts and event rates. The stable
  family ID selects its trained model; an unknown or unmeasured family uses a
  combined model trained on all observed families. Family and material IDs are
  not numerical features. Markets use the combined fallback and remain
  unmeasured by the AI training campaign.
  Planning demand, including cached-unreachable answers, can request upkeep
  without incrementing movement-query counts. Capture metadata stays immutable
  while a replacement computes; save/load preserves captures, jobs and demand.
  See [collecting and fitting the model](../development/resource-gradient-model.md).

- Gradient selection, invalidation and publication stay on the
  simulation owner. Jobs own their output and use worker-private scratch; they never read live map
  arrays or mutable seed caches. Refresh publication remains after the configured
  delay (eight ticks by default), before team stepping; missing building fields
  initialize one tick after admission. Completion time never changes
  publication time. Saving joins private work without publishing it, then writes
  the existing field/deadline representation. Reconfiguration drains work before
  resizing scratch; teardown drains callbacks and discards reservations. Job-owned
  errors survive executor batch retirement and surface at save/publication.
- Ground material/market (including consumer-specific supply), guard/clear and
  forbidden fields publish complete immutable generations. A cold read enrolls one
  deterministic request and returns
  `Pending`; cache absence never proves a destination inaccessible.
  An authoritative zero natural-source count returns a shared unreachable field
  immediately and skips periodic natural-material work. The owner keeps
  serving an older field while a refresh waits. It validates proposed
  steps against current occupancy, forbidden paint and movement capabilities.
- Ground material and area requests share a deterministic FIFO and the
  configured delay; queue waiting precedes that delay. This applies to edits of
  already-used clearing, guard and forbidden areas as well as cold demand. Zone
  membership changes immediately; replacement guidance publishes later. Requests
  for a destination already queued or admitted coalesce into its existing ticket.
  Edits before admission enter its captured snapshot; edits after capture require
  a subsequent refresh and never restart its deadline. The configured delay is
  therefore not a maximum response time from the latest edit. Soft dirtiness
  preserves later refresh demand; destination identity rejects reconfigured consumers.
  Consumer-specific ground material fields also refresh through this queue on stock or
  topology changes and at their existing 128-tick age, serving the previous field
  while replacement work waits.
- Gradient identity uses movement access, not speed ratio. Amphibious units share
  one field per destination and owner, prepared with that team's most common
  walking/swimming ratio. Selection is deterministic at 512-tick boundaries.
  Changing the selection leaves published guidance and adaptive refresh history
  intact; the next ordinary preparation captures the new ratio. Allied building
  visitors reuse the owner's field. Published and in-flight costs survive saving
  independently of the current selection. See
  [shared amphibious routing](../development/resource-gradient-model.md#shared-amphibious-routing)
  for tie-breaking, legacy migration and independent strategic-field semantics.
- For Pending ground material and area guidance, units retain targets, activities
  and reservations and wait with the existing zero-displacement movement state on their normal decision cadence.
  Hunger, health and local combat/adjacent interactions continue. This introduces
  first-use latency for ground material and area guidance (about 267 ms after admission
  at delay 8), changing fetching, idle clearing and responses to painted areas.
  Air resource/area cold reads and explicit air refreshes retain immediate owner
  preparation; consumer-specific air supply fields retain synchronous refresh.
  Periodic warm air planes still use the scheduled queue. Workers may borrow
  published air fields but cannot initialize them.
  Explicit one-participant execution runs the same jobs with the same publication
  boundaries; explicit editor/reference builders remain available.
  Format 169 persists material/area FIFO requests and complete unpublished outputs
  without publishing early during save. Checksums exclude derived building
  frontier progress. Queued demand has its own named stream section,
  separate from pending jobs, so text saves retain both inventories independently.
  Older supported saves still load.
- Consumer-specific material caches use deterministic LRU admission. Queued and
  admitted destinations cannot be evicted. A newly published ground result also keeps a
  first-read opportunity for at most 256 simulation ticks (the ordinary action
  cadence bound), released earlier by its owner reader. This bounded logical hold
  prevents an earlier reader from continually evicting a later reader's result,
  while allowing abandoned demand to retire. Its publication tick is saved and
  checksummed; physical completion and reference counts never select admission.
  Reducing the requested budget preserves enough effective capacity for retained
  destinations, so every state produced by the runtime remains loadable.
  Consumer entries capture identity, type, position and shared-pool membership;
  changing that eligibility hard-supersedes the old ticket even when its slot
  and script identity are unchanged.
  Material and area getters return borrowed const arrays for the current owner
  decision, not leases across publication or cache admission. Snapshot consumers
  share published resource planes through per-plane leases instead of copies: a
  buffer leaving its slot while a capture holds it is adopted, never rewritten, and
  recycled when the last capture drops it. Code that frees or replaces a plane
  slot's buffer must go through `MapRouting::freePlane` or `releasePlaneLease`; building worker consumers use
  `SharedBuildingGradient` leases, whose lock protects resumable values and queues. Workers never enqueue live requests: owner
  admission fixes request order and captures primitive inputs, executor jobs own
  private outputs, and only owner publication replaces a live generation.
- Stale building walking fields are refreshed by `BuildingGradientPipeline`
  (`src/map/gradient/`, `MapGradientScheduling.cpp`). Team stepping requests a
  refresh and keeps serving the old field. At each observation up to four requests
  per team are admitted, preserving FIFO order within each team. Teams cannot
  borrow unused quotas; a saturated team does not block other teams. Missing-field
  initialization and warm refreshes use separate batches, ordered by publication
  deadline. Initialization
  publishes one tick after admission; refreshes publish `buildingGradientDelay`
  ticks after capture (the match rule, 1–8, default 8), before team stepping.
  Publication swaps the field and its search on the owner; it is discarded if a synchronous rebuild or a reset superseded it.
  Access metadata (`locked`, and a clearing flag's `anyResourceToClear`) follows
  the newest capture. Queueing before admission adds to the publication delay for
  both this metadata and the serving walking field. Team-wide resets and
  forbidden-area paints keep old fields serving until the refresh publishes.
- A building's footprint field (the route units walk to the building) refreshes
  on age alone, every `BUILDING_FIELD_REFRESH_TICKS` (1024, `EngineTiming.h`):
  map changes elsewhere do not refresh it. A unit whose better neighbours are
  all blocked by an obstacle the field does not know about, on a field at least
  128 ticks old, requests a refresh and sidesteps until it publishes; units
  standing in the way are traffic and request nothing. Flag routes (clearing
  and combat) keep the any-change rule. A unit standing on a cell its field has
  no distance for, but which the live map leaves open (usually a cell it stood
  still on when the field was captured), steps to the best neighbouring cell
  that has one (`MapRouting::staleCellStep`); building, material and area
  routes share this step.
  First use after creation, idle eviction, movement, or a type/range change
  queues initialization with the same fixed one-tick publication delay after
  admission, including when a previously used field was evicted while idle.
  Initialization has no separate user-configurable delay; FIFO waiting before
  admission still adds latency.
  Until publication, route queries return Pending. Assigned ground units retain
  their job and use the ordinary flyer's wrapped eight-direction heading toward
  the building centre (flag position for attraction routes), trying nearby
  directions in flyer order when blocked. Ground terrain, forbidden areas and
  occupancy still apply; with no legal step they wait. This fallback consumes no
  movement RNG and yields to gradient routing as soon as the field is available.
  Food/healing destination selection still skips pending candidates. Initialization
  seeds and settles only the minimum depth (32 cost units), then transfers the
  unfinished search buckets with the field. Hiring proposals and live readers
  continue that search only as far as their requested cells. Warm refreshes retain the existing
  depth model. The FIFO has no synchronous overflow fallback; stale entries are
  pruned and each live building/route/swim slot has at most one request.
  Saving retains the existing complete-field representation and remaining
  deadlines; format 170 adds cold destinations and a wider queue count. Historical
  save loading remains supported. Format 186 widens pending building-job counts
  to 16 bits for the larger per-team horizon; older byte counts remain readable.
  Maps without an active pipeline retain the
  synchronous fallback.
  `MapRouting::predictBuildingDepth` reads the production
  [depth model](../ai/architecture/building-gradient-depth-model.md) from the field's own past
  reader demand (its serving search's required cost and `settledCostHint`). It only moves
  search work between worker and owner. Experimental depth overrides are retired.

- The executor ring holds 79 batches: each deferred producer holds at most its
  horizon plus one (AI decisions 8, periodic gradients 16, building gradients 8, resource growth 16,
  team statistics 8, turret shortlist jobs 4),
  plus headroom. Gradient jobs use no AI controller lane and submit no nested
  deferred work.
  Thread counts change execution only. Review scratch ownership, input lifetimes,
  RNG and shared caches before adding another producer.
- Periodic snapshot seeding uses `SnapshotGradient` and shared `SeedCells`
  predicates. Each executor slot owns derived seed templates, maintained using
  exact immutable chunk versions, with direct-kernel fallbacks. Material caches
  retain compact land, amphibious and air base fields with separate air goal
  membership, since immobile ground units cannot mask air goals. Air templates
  are allocated and maintained only after the first air request. The optional
  owner cache retains at most 32 MiB and 24 bytes per cell, with a direct fallback.
  No cached template retains snapshot buffers or reads the live mutable material
  cache. Immediate building seeding uses the same predicates as worker snapshots.
- Building walking fields seed from owner-maintained templates
  (`src/map/gradient/BuildingSeedTemplates.h`) instead of scanning the map, since
  lazy initialization makes the seed most of a cold field's cost. Four planes, one
  for each passability kind (walk, walk+swim, water-only, air), hold the
  building-independent obstacles. Per-team bitsets hold forbidden paint and building
  cells; a team's bitset is allocated at its first set bit. A seed copies its kind's
  plane, then overlays the team's forbidden paint,
  enemy buildings (combat routes), the goal disk (clearing and combat) or its own
  footprint, keeping the scan's precedence of buildings over paint. The per-cell
  rules in `SeedCells.h` are shared by both paths. `Map::resourceSeedChanged` keeps
  the planes current cell by cell. Bulk edits invalidate them, and the next use
  rebuilds them lazily, because a bulk edit's raw writes may still be in progress
  when it invalidates. Every template change goes with a mark on one of the map's
  tracked arrays, so Store boundary reuse stays correct without a tracker of its
  own. The `BuildingSeeds` snapshot component, which `buildingGradientView()` leases
  to building workers and to cold hiring routes, is the one optional component: it is
  filled only at boundaries with building field requests queued or staged
  (`MapRouting::buildingSeedDemand`), or reused while still current. The copy runs
  on the simulation thread while the seeds it speeds up run on workers, so copying
  at every boundary would cost the critical path more than it saves. Hiring does not
  request templates; its cold routes use them when present and scan otherwise, as
  does any reader of a capture without them. A fill copies only the 16x16 chunks
  changed since its pooled buffer was last filled. `Store::Metrics` reports the
  traffic as `buildingSeedBytesCopied` (`building_seed_bytes_copied` in AI metrics),
  separately from map arrays. The output is bit-identical to the scan, and nothing is
  saved. The footprint overlay assumes a building's occupancy matches its type
  rectangle, as `Map::setBuilding` stamps it. `GLOB2_BUILDING_SEED_AUDIT` (set by
  `test/run_tests.py`) recomputes every template-backed seed with the scan and
  throws on any difference.

  Material and clearing precedence comes from the restricted unsigned-integer
  source `src/field/shaders/preparation-rules.json`; regenerate its C++, OpenCL
  and GLSL predicates with `tools/shaders/gradient_preparation_rules.py --generate`.
  Builds reject stale generated predicates. Independent scalar reference tests
  remain handwritten. Ordinary resource/corner-rule compilation produces compact
  resource traits and accessibility/movement tables; periodic seeding does not
  rebuild those tables. Clearing reads no visibility or stock sidecar values.
  Execution selection is captured before CPU seeding. Resident GPU preparation
  is not connected to production execution yet. `GradientResidency.h` models
  exact-owner identities, upload ranges and retirement transitions; it supplies
  neither adapter bindings nor budget leases. Its tests cannot demonstrate
  adapter residency or GPU preparation. Uploaded contents become readable only
  after all transfers succeed and retire; invalidation alone cannot release
  retained owners. Changed ranges include alignment widening and metadata in
  the 256 KiB / 16-region speculative quota.
  `MapGradientPropagation.cpp` starts eager fields through the private
  `src/field/GradientPropagation.h` core; `BuildingGradientSearch.cpp` resumes
  building fields. Both use `src/field/GradientRelaxation.h`. Keep their cell-cost
  and queue ordering contracts shared when tuning architecture-specific kernels.
  `src/field/GradientConstants.h` owns the field encoding; `Map` keeps its pipeline and
  per-executor scratch in an opaque `GradientRuntime`. Save/load reaches pending
  work through snapshot views, not the pipeline's mutable jobs.
- `src/field/` is the Map-independent field library. Weighted paths retain
  bucket queues and scalar/SSE2/NEON relaxation; uniform four/eight-neighbour
  fields use an ordered FIFO with caller-owned payloads and admission rules.
  Seed and neighbour order matter for first-discovery payloads and early stopping,
  including Cortex wheat depth and Maxima food claims. Keep those searches ordered.
  Callers own seeding, field encodings, transient scratch, cache ages and publication.
  Sharing a solver does not make fields with different predicates interchangeable.
## Optional GPU gradient computation

Settings → Gameplay → **Gradient backend** selects CPU automatic, scalar, SSE2,
NEON, OpenCL, Vulkan or WebGPU according to build and runtime availability.
Renderer selection is independent. CPU automatic selects an available SIMD kernel,
otherwise scalar; explicit CPU kernels also apply to resumed building searches.
The **Gradient algorithm** control offers bucket propagation on CPU, Frozen8 on
OpenCL, and Frozen8/Jacobi on Vulkan and WebGPU. Every implementation must produce
the same integer fields before it can be qualified. Order-sensitive AI traversals
retain their existing implementations.

A preference change requests an owner-side tick-boundary barrier. Existing jobs
finish privately and keep their publication deadlines, serving fields and pending
queue positions. Subsequent jobs capture the new configuration/generation. Neither
GPU completion speed nor backend switching advances or resets the simulation
schedule. Resumable building searches stay on CPU without restarting their queues.

An absent preference uses CPU automatic in both graphical and headless sessions.
GPU gradients are experimental and require an explicit saved preference, environment
override or CLI option; their performance benefit has not been established.
Legacy `gpuCompute=0|1` resolves to CPU automatic/OpenCL. Explicit
`--gradient-backend` overrides `--gpu`, then `GLOB2_GRADIENT_BACKEND`, then saved
preferences/defaults. Algorithm selection uses `--gradient-algorithm`,
`GLOB2_GRADIENT_ALGORITHM`, then the saved choice; incompatible saved choices use
the backend default. Explicit incompatible CLI algorithms are rejected. Settings
are local and never saved in simulation state. An explicit menu change supersedes
the launch choice for the current run and also saves the preference.

The process coordinator is additional to the shared CPU pool; compute thread
counts still include the owner. One-slot pools stay CPU-only. Initialization,
submission and completion run outside the game loop. OpenCL groups up to eight
already-ready compatible requests without waiting to fill a batch. Vulkan and
WebGPU use individual service transactions because their adapters execute fields
sequentially: a later decline must not roll back an earlier completed field.
Each transaction retains its original due tick, ticket, controls and immutable
inputs. Frozen8 uses four-color integer relaxation
on 16×16 tiles with frozen halos and eight sweeps; Jacobi uses separate input/output
buffers for each round. The adapter commits output only after convergence and
confirmed driver completion. Numerical correctness is established by device tests.

Vulkan retains one adapter-owned work set because its execution is serial. The
set holds buffers, immutable descriptor bindings, command resources, a fence and
mapped staging/readback storage. It is reused only after all submissions retire,
including canceled work whose fence later proves completion. Unknown work stays
quarantined and charged. Host metadata and mapped allocations share the host
limit; every device allocation retains its device charge. An idle set is evicted
before declining seed-backup admission or replacing it with larger storage, and
explicit shutdown releases it after retirement. Inputs are overwritten for each
captured request; serving fields remain separate from this storage.

The GLSL sources generate pinned SPIR-V and WGSL with integer-only wrapping.
GPU numerical verification lives in tests. The runtime checks input bounds,
convergence, driver completion and safe storage retirement, but does not run
scalar comparisons, fixed-point validators or duplicate reference uploads.
Independent heap and fixed-point test oracles compare actual committed device
outputs, including retained NVIDIA failures, weighted costs and wrapped geometry.
This deliberately removes per-field numerical fault detection in ordinary games.

Direct Vulkan adapter batches remain atomic: batch commit flags publish only after
every member succeeds. A completed private field followed by cancellation retains
its dispatch observation,
but reports no GPU commit and leaves all caller seed arrays unchanged.
Vulkan uses device-local compute storage and maps only coherent transfer/control
buffers, preferring host-cached memory. Mapped allocations also charge the shared
host budget; their leases remain charged during quarantine. Preserve whole-game
stress coverage alongside isolated transfer and fixed-point regression fixtures
when changing storage or synchronization.

Backend/platform qualification remains separate from correctness checks and is
based on total CPU consumed, including recovery, final drain and startup reported
separately. Failed or inconclusive experiments do not establish CPU offloading.
Keep their measurements in review evidence. Resident preparation requires its own
memory, game, continuation and platform qualification; it is not enabled by these
solver and validator changes.

Accelerator payloads share 64 MiB of host storage and 128 MiB of tracked device
storage. Demand-sized storage and immutable cost-buffer leases bound retained
inputs. Unsupported devices, memory pressure, cancellation and driver errors
recover the exact CPU result from original seeds; partial GPU results are never
published. Required transfer failures retain unsafe storage until completion can
be proved. Saves, reconfiguration and shutdown drain required work.

Before consuming a polled/asynchronous OpenCL transfer, the backend synchronizes
its event after it reports completion. A completed status query alone does not
establish host synchronization. A failed wait follows the existing permanent
failure and CPU fallback path. Abandoned transfers retain their covering-proof
lifetime checks without publishing canceled output.

After games and their executors drain, the application owner joins the process
coordinator before SDL teardown or process exit handlers run. A driver can
register exit handlers during asynchronous initialization, so the broker's
static destructor alone cannot establish that ordering. Test entry points use
the same barrier; subsequent registrations can restart the coordinator.

OpenCL dynamically loads an installed desktop driver. Vulkan dynamically loads
native drivers on Linux, Windows and Android; Apple bundles a hash-pinned MoltenVK
framework. Compute devices have no rendering surface or swapchain. Threaded
browsers use a separate WebGPU device and an asynchronous main-browser bridge;
only coordinator workers wait for its completion. Serial browsers stay on CPU.
Original inputs and callback storage survive cancellation until completion proves
safe retirement; late results never publish into an expired job.

Backend status reports actual committed fields, dispatches and CPU fallbacks.
The coordinator owns initialization and bounded ready-work batching. One request
owns its immutable inputs, private output, cancellation and completion through
queued, running, recovering and complete states. Declines recover on an executor
worker; each ticket resolves once. Pending publication deadlines survive saves
and backend changes.

CPU configurations have no GPU service or session, register no GPU worker-only
predicate, and select CPU job/join callbacks at configuration. The application
installs its GPU shutdown callback only when GPU state is created, retaining it
across later backend switches; a CPU-only application never calls that barrier. An existing idle
coordinator parks without polling when its registrations are gone. GPU fences and
quarantined storage remain adapter-owned until safe retirement.

The verification preference, CLI/environment switches, detailed GPU profiling and
runtime proof artifacts have been retired. Existing settings files may contain
an ignored `gradientVerify` key. Use external profilers and separate correctness
runs; backend defaults and algorithm choices are unchanged.

## Shared field primitives## Shared field primitives

- Choose the smallest field operation that preserves the caller's contract:

  | Operation | Entry point | Caller responsibility |
  | --- | --- | --- |
  | Weighted path field | `gradient_kernel::propagateField` | Encode seeds/obstacles, supply stable terrain and a `GradientWorkspace`. |
  | Resumable weighted paths | `gradient_kernel::expandBucket` | Preserve pending buckets and settle whole cost layers before pausing. |
  | Uniform distance field | `field::expandDistances` | Seed equal distances, choose the unvisited sentinel and ordered stencil. |
  | Ordered FIFO with payloads | `field::traverse` | Admit and enqueue neighbours; retain first-discovery payloads and stopping rules. |
  | Domain heap search | `field::traversePriority` | Own costs, comparator, stale-entry checks and parent ties, including zero-cost edges. |
  | Component stack/queue | `field::depthFirst` / `field::breadthFirst` | Own discovery and push order. |
  | Point-to-point search | `astar::Workspace::search` / `searchGoals` | Supply a Domain that answers a cell's packed entry costs, or 0 when it cannot be entered. |

  `Grid::neighbors` supplies raw coordinates for bounds checks before wrapping;
  `Grid::neighborIndices` supplies wrapped indices. Both retain stencil order and
  aliases on thin grids. The vector FIFO keeps discovery history; `Frontier`
  consumes entries and retains storage for the largest pending frontier. Clear
  and seed either workspace at the owning caller. An early stop preserves writes
  already made; grid traversal finishes the current neighbour stencil before
  visiting the next entry. Use `breadthFirst` for stops during expansion.
- Point-to-point search (`src/field/astar/AStar.h`) serves unit movement toward
  arbitrary targets, ground attack scans and claim routes. Its expansion order is
  simulation state, fixed by an order contract that `AStarReference.h` writes out
  plainly: f is g plus the octile distance to the goal set at the per-map step
  floors, consistent by construction; the open set is a ring of f buckets popped
  lowest first and, within one f, latest push first; a cell closes on its first pop,
  and neighbours are visited and pushed in `field::Surrounding` order. A search
  whose goal cells cannot be entered (and that does not start among them) is
  unreachable after no expansions; many-goal searches drop such goals first. The window,
  per-cell sampling, packed node words and the branchy, branchless scalar, SSE2 and
  NEON kernels are implementation choices; tests and `tools/astar_benchmark.py run
  --verify` require each to reproduce the reference expansion sequence exactly, so
  changing them needs no sim version. Changing the contract does. Domains read
  `MapState::View`, the same records on the live map (`MapAStar::UnitDomain`) and in
  claim snapshots (`ResourceClaims::RouteDomain`). A ground unit's attack scan
  resolves all its candidates with one `searchGoals` call. Goals are terminal, so
  each candidate is reached at the same cost as by the separate searches it
  replaced; the scan keeps their acceptance order and keeps a failed search's
  zero step, while ties between equally cheap first steps follow `searchGoals`.
- Influence has two distinct contracts in `src/field/Influence.h`: convergent
  maximum-contribution propagation and four directional sweeps. Castor requires
  the latter's staggered scan order and byte arithmetic; replacing it with
  convergence changes AI decisions. Map retains the cooperative checkpoints
  around convergent rows. No solver depends on Map, AI, threading or serialization.
- In `src/map/gradient/MapGradientChamfer.cpp` the chamfer distance transform's
  convergence-pass cap is bounded by the Uint8 value range (256), not by the
  Borgefors 1-pass result. Borgefors holds only on an obstacle-free grid; with
  obstacles each bend in the propagation path costs about K/2 passes, and real
  128×128 maps needed well over 8. The cap is a tripwire for monotonicity
  violations, not a throttle. Do not derive a tighter bound from grid geometry.
- A candidate comparison used only to pick the best of several options (which unit
  to hire, which move to take) must not allocate, rebuild or refresh anything it
  touches, including cache-use timestamps. If scoring can trigger the same side
  effects as actually doing the work, "read-only" claims about it are false and any
  performance comparison built on it is unreliable.
- Never bound simulation work by wall-clock time or a timeout: this is a lockstep
  engine, and two machines running the same tick at different real speeds must still
  do identical work. Use a fixed count of ticks, steps or comparisons instead.
- A new regression test only protects the codebase once
  `.github/workflows/build.yml` actually builds and runs it; one that only runs by
  hand, once, is not a regression test. Add its translation unit to `test/tests.py`:
  the unit or engine binary is already in the job's single "Build glob2 and the
  regression harnesses" command and `test/run_tests.py` picks the new cases up on
  the next run, so no per-test step is needed. A harness that must stay a
  separate program (two processes, a map fingerprint tool) gets a `PROGRAMS` entry
  and one step that only runs it: a separate build call per step re-checks the
  whole build and compiles one file at a time. Builds that need other options
  (`role=relay`, `opengl=0`) belong in
  the `linux variants` job, and long CPU-bound checks in a job of their own, as the
  golden-map sweep does; its four sweep shards are split between two jobs per
  toolchain, alongside a job for telemetry and generator defaults. These jobs reuse
  the main Linux build artifacts when native checks are selected; map-only diffs
  build the required programs themselves. Tests run in parallel after the shared
  build. The Linux variants matrix owns the relay build; the main Linux jobs do
  not repeat it.
  Browser checks follow the same rule: build once per job, pass outputs to the
  test jobs as artifacts, and shard long suites rather than lengthening one job.
- A map generator's `revision` changes with its maps: the sim-diff workflow reports every
  generator fingerprint (`MapGeneratorGoldenTest --print`) that moved, so bump the revision of
  each generator whose maps change (see the framework reference). `MapGeneratorGoldenTest --sweep` is the first thing to run after touching
  colony placement; a cell it fails is a "Generation failed" a player would see.
- A cache or other retained state with no eviction policy needs an explicit bound —
  a count or a byte budget. "It would take an enormous game to reach" is not a bound.

### Hiring

`HiringPipeline` belongs to each `Game`. At every read boundary, before matched
orders and including on paused or waiting replicas, it publishes due results and
then admits one job per team with `t % 4 == teamNumber % 4` from the shared
completed-tick snapshot. Results publish before team stepping at `t + 1`; early
completion cannot publish early, so participant counts never change outcomes.

Workers derive demand, material apportionment, supplier modes, qualifications and
integer rankings from immutable snapshot records. Each job keeps a bounded heap of
its best candidates, at most the observed vacancies plus two; optimistic score
bounds skip route queries only for candidates that cannot enter the heap. When a
team's total vacancies fit one list, a greedy pass in priority order gives each
building distinct candidates first; imminent attraction rounds likewise spread
offers between peer flags. Lists are suggestions, not reservations.

The owner keeps priority buckets, rounds, material quotas and task swaps. A
same-priority re-registration preserves the exact remove-and-reinsert order with
one rotation, leaving the bucket untouched when its position is unchanged. The
insertion search remains linear: another building's staffing or wishes can change
before that building re-registers, so a bucket is not necessarily sorted between
recruitment rounds. Priority changes still move between buckets. Delivery apportionment initializes
all output slots but evaluates only replenishment slots for ordinary buildings;
construction sites retain the complete live-budget scan. Assigned workers count
as committed deliveries even when their material is no longer requested. Failed
material admission reuses apportionment's missing-delivery totals for the final
call-list refresh; successful admission discards them. Attraction quotas are
computed once per candidate scan and recomputed after each assignment. These
results stay local to one operation. Admission
rechecks ownership, activity, medical state, skills, cargo, quotas, reachability,
food budget and destination for every suggestion, so flag edits need no list
invalidation. Missing or exhausted lists wait for a refresh; there is no
population-wide fallback scan. An attraction round with owed roles stays open for
up to eight ticks by running its clock past 32, independently of the refresh and
publication intervals.

Resource distances read the snapshot's published resource planes. AI query fields
are local planning caches, whose presence depends on local polling, so they never
enroll map fields. Missing planes and consumer-specific supplier modes use an
optimistic zero estimate, including for flying transport. Building routes borrow existing valid
generations through `SharedBuildingGradient` leases; workers settle only queried
cells under the generation's lock, and retirement hands the buffer and search to
the lease instead of copying them. Observation only captures route inputs. Missing
or stale fields keep the obstacle-free ranking estimate. After ranking and team coordination, the hiring
worker prepares routes only for the primary candidates selected to fill demand;
the fallback suffix stays on the list without explicit prewarming. Cold fields
are seeded lazily on that worker and published with the shortlist four ticks later,
provided the building incarnation, slot epoch and topology still match. Existing
serving fields are reused, including stale generations, without changing their
refresh schedule. A usable field can still extend during normal ranking, so a
fallback position may already be covered. Live readers retain ordinary Pending
and lazy-extension behavior when preparation was invalidated or insufficient.

Creation and construction type transitions leave gradients uninitialized until
requested by a route query or primary-candidate hiring preparation. Saves written
with the published building-gradient draft format 174 can contain proactive
initialization requests and off-cohort jobs; loading retains those requests and
their publication deadlines, but new building changes do not enqueue them.
Integrated format 175 retains these continuation records when saving again so
inherited work is not dropped.

Published lists and pending outputs with their deadlines are saved; saving drains
jobs without publishing early. Prepared cold fields awaiting the same deadline
are persisted in the building-gradient draft format 174 and integrated format
175 onward, using completed fields from their frozen inputs; earlier saves
contain no such prepared results. The save compatibility
floor is unchanged. Saves predating cached hiring start with empty
state. Lists are a pure function of the snapshot, so game checksums omit them.
Saves record their hiring rules and continue with them: new games rank each team
every eight ticks and publish four ticks later, while older saves keep the rules
they were taken with (publication delay 1–4, refresh 1–16).

## Turret targeting

Turrets consume ordered three-entry lists refreshed per team every two ticks and
published two ticks after observation. The first currently valid entry fires;
owner-side ranking and fallback scans are absent. One pure background kernel
preserves the original preferred target at the head and ranks alternatives.
Capture joins the shared completed-tick snapshot union and existing compute pool.
Firing revalidates every entry against live state, so lists need no invalidation.
See [targeting lifecycle](../development/compute-benchmarks.md#cached-turret-targeting)
for scheduling and saved continuation.

Shared snapshot capture uses local dirty stamps for incremental copies. It does
not maintain terrain or occupancy protocol hashes after cached turret outputs
left the game checksum.

CPU-only gradient workspaces have no backend-session allocation. Periodic jobs use
a CPU callback selected at configuration, preserving the same immutable snapshot,
slot-local scratch and fixed publication time. GPU ownership and cancellation
state is allocated only for GPU-configured submissions.
