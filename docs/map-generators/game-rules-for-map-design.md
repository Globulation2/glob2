# The game rules a map generator designs for

## On this page

- [The rules of the terrain](#the-rules-of-the-terrain)
- [Authoring additional terrain types](#authoring-additional-terrain-types)
- [The rules of resources](#the-rules-of-resources)
- [What makes a good start](#what-makes-a-good-start)
- [What makes a good game](#what-makes-a-good-game)
- [Buildings and units placed by a generator](#buildings-and-units-placed-by-a-generator)

## The rules of the terrain

- **Terrain lives on corners.** The map stores one terrain type per vertex (`Map::vertexTerrain`);
  vertex (x,y) is the top-left corner of tile (x,y). A tile's rules come from its four corners
  (`combineCornerRules`, `TerrainPropertiesLayout.h`, compiled once per combination by
  `CellRuleTable`): equal property profiles keep their rules exactly; mixed profiles count
  walking, swimming and blocked corners. Two or more blocked corners block ground movement;
  otherwise walking or swimming wins by count, with walking winning their tie. Numeric
  effects use the arithmetic mean of all four corners: ground/air speed and health, growth, fertility, inhibition and shoreline support.
  Q8 averages round toward zero; damage and healing can offset each other. This blends speed
  boundaries and gives mixed shores partial ecological effects. A mixed tile is
  buildable only when all four corners are, and other permissions are as conservative. A single walkable corner cannot open a blocked or water
  cell. Two walking corners suffice unless both remaining corners are blocked. Both
  two-land/two-blocked and two-water/two-blocked cells stay blocked, while
  different water profiles can mix and still swim. So a tile is pure grass only when all four of its corners are grass, and a single sand
  vertex spoils the four tiles around it. This is why a one-vertex sand road (`tracePath`) blocks a
  strip about two tiles wide, and why generators stamp grass inside a one-tile sand ring. Read a
  vertex with `vertexTerrainAt`, a tile's corners with `cellCorners`, and a tile's rules with
  `terrainPropertiesAt`; `terrainTypeAt` answers `MIXED_TERRAIN` for a mixed tile.
- **Beaches are a convention, not a rule.** Grass directly against water is legal: such tiles
  are unbuildable and walk with at least two grass corners, otherwise they swim. Sand/water
  uses the same movement vote; grass/sand always walks. Any tile mixing walking and swimming
  corners is a shoreline, as a beach would be, so it takes shore and water resources but never
  land crops: wheat, wood and fruit stop one tile short of water whether or not sand lies between. The shipped
  maps keep sand between grass and water. `Map::layBeaches()` turns every grass vertex next to
  water, and every water vertex next to grass, into sand, reading the terrain as it was, so the
  result does not depend on scan order; the designed generators apply the same rule to their
  `TerrainSketch` with `layBeaches` before `writeVertices`. `Map::paintVertices` and
  `paintVertexSquare` lay sand around what they paint. A beach is a postcondition, not a step in
  a fixed order: anything that cuts terrain after it, such as a late pond or a farm plot stamped
  against a lake, needs another pass, or that shoreline ships as a bare grass/water edge unlike
  the rest of the map. Size a crop bed knowing the beach will take its innermost row: three rows
  of farmable grass means four rows of grass laid down.
- **Buildings need buildable tiles.** `Map::isFreeForBuilding` requires buildable terrain, no
  resource and no unit on every tile of the footprint (`Map::checkTile`). Among the classic
  terrains only pure grass is buildable. A mixed tile is buildable when all four
  of its corners are (grass beside a road, say); one unbuildable corner forbids building. For classic terrain,
  building room is pure grass, not all land. A swarm is 4×4; the start scorer counts free 4×4
  footprints as a colony's room (`StartQuality`).
- **Water blocks walking until a colony can swim.** Ground units without swimming cannot enter
  swimmable cells, including water-majority shores. Swimming is earned by training at a pool. Every island map, strait
  and moat is therefore a *timing* rule: it separates colonies early and opens once pools are
  built. Sand and grass are both walkable.
- **Resources block movement and building.** A unit cannot stand on a tile with a resource on it
  (`isFreeForGroundUnit` rejects resources), and nothing can be built on one. Wheat, wood and algae
  are *clearable* by clearing flags; stone and fruit are not. A band of deposits across a passage
  closes it until it is cleared, which is why generators keep lanes and roads clear and run
  `openRoad` after placing deposits.

- **Towers shoot over walls.** A defence tower is 2x2 and scans square rings round its footprint out
  to its range, 5, 7 or 9 tiles beyond every side by level, with no line of sight
  (`Building::findBestTarget`, `BuildingUtils::turretScanTile`, `BuildingTypesDefence.cpp`). A wall stops walking but not shooting, so
  a wall's thickness decides whether towers on either side can reach each other (`towerReach`).
- **Towers shoot over water too.** A straight channel w water vertices wide spoils w + 3 tiles of
  grass and puts the banks' nearest grass w + 4 tiles apart, so a level-1 tower on one bank covers the
  other across a single water corner and a level-3 tower across five (`shared/Channels`). A canal can
  start a tower duel long before either side can swim.
- **A worker serves only buildings of its own build level or below.** `Building::canUnitWorkHere`
  refuses a worker whose build level is under the building's level, for construction, repair and
  resupply alike, and build level is raised only at a school, which costs algae. So a building a map
  grants above level 0 (a level-2 tower, say) cannot be resupplied or repaired by a colony that has no
  school yet: Hidden Oasis' first towers fired their 32 shots and stood empty in every game. Grant
  level-0 buildings, or grant the school as well.
- **A tower is an ammunition counter.** It holds 12, 16 or 20 shots and the stone for as many again
  (`BuildingTypesDefence.cpp`), and a worker has 200 hp against 30 to 50 a shot: an unserved tower
  kills about six workers and is then a landmark. A design that relies on towers must put each one
  where its owner's workers can walk to it and find stone.
- **Level-0 warriors barely scratch an upgraded tower.** A warrior hits for 13 to 16 less the
  building's armour (8, 12, 15 by tower level), never under 1: about 5 a hit on a level-1 tower's 480
  hp, and 1 a hit on a level-2 tower's 1,440.
- **Players can plug gaps.** Players build stone walls, so a narrow gate, ramp or trail can be sealed
  by whoever holds it. How wide a map's doors are decides whether a colony can shut itself in.

## Authoring additional terrain types

The map editor's menu offers **Import Terrain Definitions** on desktop and phone
layouts. Place an **uncompressed UTF-8 `.json` file** in the `terrain/` directory
of your game profile (the directory selected by `GLOB2_USER_DATA_DIR`, when set).
Select the file in the import dialog; on desktop and tablet layouts the editor dock
then shows the new types in its **Terrain** tab, and you paint them like built-in
terrain. The dock shows a composed swatch of every brush, grouped into collapsible
sections: one per terrain group, grass, sand, water and deep water first and the rest
in table order (see [experimental features](../features/experimental-features.md)), with the
group's rules on one line under its heading, then **Custom** for the map's
imported definitions in natural name order with their own rules. Types whose experiment is off are shown locked, and their
section offers **Enable for this map**. The editor action `open terrain palette <group>`
switches the dock to the Terrain tab, expands that group and scrolls it to the top,
keeping the brush you had; `open resource palette [group]` does the same for
resources. A group counts as enabled when its experiment is on in your settings or
already carried by the edited map.
Every brush also has a stable action, `select terrain <key>` (for example
`select terrain example:mud`); the short `select <name>` form only names built-in
types, so an imported type called "stone" or "wheat" never replaces the resource
brushes of the same name. The picker lists `.json` files only. A failed
import displays an error and keeps the dialog open so you can correct the file
and retry. The same menu offers **Reroll terrain look**, which draws a new terrain seed for
the map (see [terrain materials](../assets/terrain-rendering.md#map-seed)): the cells stay as
painted, only the boundary shapes and texture variants change. For example:

```json
{
  "schemaVersion": 1,
  "terrains": [
    {
      "key": "example:mud",
      "name": "Mud",
      "base": "grass",
      "properties": { "groundSpeedQ8": 192, "buildable": false },
      "appearance": "sand"
    }
  ]
}
```

Both `base` and `appearance` name a paintable built-in terrain by its external name:
the classic `water`, `sand`, `grass`, `ice` and `road` (the compatibility key for
Trail) plus every terrain-catalogue type (`boulders`, `hedge`, `thicket`, `ridge_rock`,
`outcrop`, `dirt`, `clay`, `shale`, `heath`, `mud`, `mudflat`, `deep_snow`,
`scree`, `brick_path`, `boardwalk`, `lava`, `ember_field`, `loam`, `moss`,
`spring_meadow`, `deep_water`, `dark_water`, `void_hole`, `chasm`, the grass and
sand looks `lush_grass`, `dry_grass`, `dune_sand` and `pale_sand`, then `sandstone`,
`pumice`, `frozen_lake`, `wind_swept_snow`, `weathered_sandstone`, `hardpan`, `tundra`, `volcanic_ash`, `glacier_ice`, `overgrown_road`, `laterite`, `cliffs`, `molten_lava_pool`, `slate_ashlar`, `basalt_causeway`, `scoria_blocks`, `rime_ashlar`, `moonstone_lozenge`, `frost_pinwheel`, `arctic_tundra`, `glacier`, `icefall`, `sandstone_benches`, `obsidian_ridge`, `granite_tors`, `travertine_terraces`, `penitentes`, `termite_mounds`, `hoodoos`, `petrified_stumps`, `steppe_grass` and `moor_grass`). The looks share every rule of grass or sand and differ only in artwork and
colours; sandstone tiles, overgrown road, slate ashlar, basalt causeway, scoria blocks, rime ashlar, moonstone lozenges and frost pinwheel follow the path rules of road, brick path and boardwalk, and a
pumice field and hardpan the rough-ground rules of mud, mudflat and scree; a frozen lake and glacier ice play exactly
like ice, wind-swept snow exactly like deep snow, and weathered sandstone and tundra exactly like dirt, as do volcanic ash, laterite and arctic tundra; cliffs, glacier, icefall, sandstone benches, obsidian ridge, granite tors and travertine terraces play
exactly like hedge and thicket: impassable, and they stop projectiles; penitentes, termite mounds, hoodoos
and petrified stumps play exactly like rock spires: impassable on the ground, but towers shoot over them; a molten lava pool plays exactly like lava; steppe grass and moor grass play exactly like grass. The earlier names
`gravel`, `flower_meadow`, `marsh` and `dirt_track` are still accepted as aliases of
`shale`, `heath`, `mudflat` and `brick_path` (`LEGACY_TERRAIN_NAMES` in
`src/map/TerrainCatalog.cpp`), but maps, saves and reports are written with the
current names. There are no shore
types: mixed corners make transitions. The base supplies all simulation
defaults; appearance selects a shipped material and resolved preview colors independently.
Detailed artwork and natural boundaries use the shared [material catalog](../assets/terrain-materials.md);
custom types sharing an appearance resolve to the same material. Every
entry requires `key`, `name`, `base`, `properties` and `appearance`; use an empty
`properties` object to inherit all base values. Bases cannot refer to custom keys. Custom
types are stored on vertices like the built-ins, and their tiles follow the same corner
rules. Eligibility is controlled by properties: for example custom
walkable terrain can allow buildings, exclude flight or obstruct projectiles.

Keys use lowercase ASCII letters, digits, `.`, `_` and `-`, separated by exactly one
colon into nonempty namespace and name. `glob2:` is reserved. Names are display
text; keys and names are limited to 128 UTF-8 bytes. Each import must contain unique
keys. Existing custom keys retain their IDs when reimported; new keys append in
sorted order. Reimport updates all cells painted with an existing key, including
its name and appearance. Keys omitted from the new file remain installed; imports
do not remove definitions, renumber tiles or reset the registry. Built-ins
cannot be overridden. Import validation is atomic:
invalid fields, values, duplicate JSON members or keys leave the map unchanged.
The total limit is 16,384 types, including built-ins; input is limited to 32 MiB.

Property overrides use the existing fixed schema:

| Fields | Values |
| --- | --- |
| `walkable`, `swimmable`, `flyable`, `resourcesGrow`, `fertilitySource`, `nonGrowingResources`, `buildable`, `projectileBlocks`, `shoreline` | Booleans; walking and swimming cannot both be enabled |
| `groundSpeedQ8`, `airSpeedQ8` | Integers 64–1024; 256 is normal speed |
| `groundHealthQ8`, `airHealthQ8` | Signed 16-bit HP per tick divided by 256; negative damages, positive heals |
| `growthQ8`, `inhibitionQ8` | Integers 0–1024; 256 is one |
| `fertilityQ8` | Integer −1024–1024; 256 is one |
| `allowedResources` | Legacy import mask 0–255; prefer a top-level `allowedResourceKeys` list |
| `farmMaterial` | Fixed material key such as `food` or `fabric`, or `null` for none |

The retired `shoreSupportQ8` field is still accepted, so older sets and saves load, but it is
ignored: algae regrowth now comes only from coasts, a derived property of each tile.

Legacy resource bits are trees 0, wheat 1, papyrus 2, rocks 3, algae 4,
cherry tree 5, orange tree 6 and prune tree 7. These import into a resource-key
allowlist. New definitions may use `allowedResourceKeys` (outside `properties`)
with stable resource keys; an empty list excludes all deposits, while omitted or
`null` uses resource habitat permissions. Habitat and explicit permission must
both match. Legacy `farmCrop` accepts numeric 0–7 or 255 and imports the matching
material slot; saved definitions use `farmMaterial`. Farm selection chooses an
eligible renewable resource supplying that material, rather than a fixed crop ID.
Unknown fields and non-integer numbers for integer properties are rejected.

Importing replacement definitions refreshes terrain, ecology, routes and rendering.
Save the map after importing or reimporting to persist those changes.
Definitions remain immutable during play. Maps, saves and replay initial states
embed the fully resolved definitions; recipients need only that file and the
shipped assets. Editing or deleting the original JSON has no effect on a saved map.
Image imports retain their existing color mapping; exporting an image cannot
preserve custom identity when several types share one appearance. Mid-match edits,
new property kinds, custom resources, custom artwork and scripted registration are
outside this format.

## The rules of resources

Loam, moss and spring meadow support land crops directly and each contribute
48 Q8 fertility (18.75% of water’s 256). Their contributions also feed shore
ecology, but they supply no shoreline support. Built-in terrain uses these values
when existing maps and saves load; embedded custom terrain keeps its authored values.

| Resource | Used for | Where it can be | How it grows |
| --- | --- | --- | --- |
| Wheat (corn) | Swarms turn it into units; inns store it to feed units | Grass | Grows and spreads, one visit in three, only where a random probe finds water and the opposite probe finds no sand |
| Wood | Every building site's construction; many upgrades | Grass | Grows and spreads under the same water/no-sand test as wheat |
| Stone | Upgrades of inns, hospitals, towers, barracks, schools, racetracks and pools; stone walls | Grass | Never grows and never runs out (not shrinkable): a quarry is permanent. Cannot be cleared |
| Algae | School and swimming pool upgrades, the top defence tower | Water | Grows and spreads only where a random probe (up to 15 tiles) finds water and the probe turned a quarter and doubled (up to 30 tiles) finds a coast, any tile mixing walking and swimming corners, beach or bare bank alike (`algaeGrowthChance`), and then on one pass in ten (`Fertility::kAquaticShoreRateDivisor`) |
| Fruit (cherry, orange, prune) | Stocked in inns. Each kind an inn holds raises its happiness level (`Building::availableHappynessLevel`), and a hungry unit that can see a happier enemy inn than any of its own walks there and is converted to that team (`Team::findNearestFood`); traded at markets. A unit that ate fruit also carries less armour for it (`armorReductionPerHappyness`) | Grass | Regrows in place wherever it stands; never spreads, never cleared |

The growth test lives in `Map::growResources` (`src/map/MapStep.cpp`), the resource table in
`src/resource/ResourceRegistry.cpp`, and building needs in `src/building/types/BuildingTypes*.cpp`.

Consequences a generator has to design around:

- **Farmland follows water, in rows.** A crop regrows when a probe up to 15 tiles away finds pure water
  and the opposite probe finds no pure sand, so rows of crops between rows of water yield most at about
  10 tiles of crops and 8 of water along an axis, 12 and 9 on the diagonal, where stepped edges lose
  more to the beach (`bestFarmRows`, `tools/farm_row_fit.py`).
- **Farmland follows water.** Wheat and wood planted far from water never regrow; planted near
  water they spread until cleared, harvested or blocked. Land far from any water is a desert for
  the economy even when it is grass.
- **Sand beside farmland slows it.** The growth test refuses when its probe lands on sand, so a map
  with lots of sand grows its fields back slowly — a lever, not just decoration.
- **Growth can shut a map.** Wheat and wood that spread unchecked cover grass, and covered grass is
  unwalkable and unbuildable. Lanes, sand roads and levees exist to stop a map growing shut.
- **Wood overgrowth is the usual way it happens, and it is slow enough to miss.** A deposit first
  thickens in place; once its amount passes a random 0-7 it *extends* to one of its eight
  neighbours instead. Timber scattered as decoration therefore creeps outward a tile at a time
  wherever the water probe succeeds, and tens of thousands of ticks later the map is forest. It
  does not show in a preview or in any measurement of the map as generated: it needs a long game,
  or a count of wood tiles on a final save against the same count at tick zero. Treat a sprinkle
  of timber across open land as a promise that the land will eventually be woods, and either keep
  the sprinkle sparse and contained or leave it out.
- **No-growth zones are forbidden on generated maps.** The engine keeps a saved per-tile
  `canResourcesGrow` flag, and it exists for hand-made scenarios such as the tutorial, where a
  designer freezes the ground a lesson needs. A generator may not set it on any tile: the shared
  structural check (`validateGeneratedWorld`) refuses a generated world with even one no-growth
  tile, and the toolkit no longer has a helper that sets it. A frozen tile is invisible to the
  player, stops farmland regrowing where they expect it to, and hides an overgrowth problem the
  design should solve.
  Contain crops with terrain instead, which players can see and reason about:
  - **Sand.** A deposit cannot occupy sand, so a sand cap or aisle contains a plot permanently.
    One row of sand *corners* is enough: the two tile rows either side of it are no longer pure
    grass, and no crop can extend across them.
  - **Dry ground.** A wheat or wood deposit whose growth probe can never find water never
    thickens or extends. Scenery on dry ground (`Fertility::forMap` reads zero) stays the size it
    was planted.
  - **Leaving it out.** A copse that would have to be held back by anything else does not belong
    on fertile ground.
  Stone and fruit need none of this: neither extends (their resource types are not expendable).
- **Fruit is a weapon.** A colony whose inns hold all three fruits can pull hungry enemy units
  across to its side, so an orchard of all three kinds in contested ground is the strongest prize
  a map can offer, and fruit spread unevenly between colonies is a real unfairness.
- **Stone is strategic, not consumable.** One quarry serves a colony forever, so stone placement
  decides *where* colonies go for upgrades rather than how long they last.
- **Algae needs a coast near its water.** A beach or grass straight against the water both
  serve, and sand away from the water does not; algae in open sea far from any coast never
  regrows. Growth near a coast runs at a tenth of its terrain chance, so waterways mostly stay
  open through a game, as they did when only solid sand counted; do not count on fast regrowth.
- **Every placed deposit draws from the gameplay RNG.** `Map::setResource` draws each tile's amount
  from the synchronised random stream in call order, so the order deposits are placed in is part of
  the map. Reordering placement changes the map even when the positions are the same.

## What makes a good start

The shared tools encode a few measurable promises every generator is expected to keep:

- **Food and wood within reach.** `guaranteeStartingResources` tops up any colony without wheat
  within 24 steps or wood within 32 steps of its swarm. Early growth is walking time; a colony whose
  wheat is 60 steps away starves while its neighbour builds.
- **Room to build.** `openCrampedStarts` makes sure a colony can walk to at least 16 free 4×4
  building sites within 24 steps. A colony walled in by its own deposits cannot grow at all.
- **Workers can leave the swarm.** A clear ring of `kSwarmClearance` tiles round each swarm.
- **Fair starts.** `scoreStarts` measures each colony on wheat and wood distance, fertility, deposit
  depth, room and isolation from rivals; fairness is the weakest start divided by the strongest,
  and the lobby keeps the best-scoring of several seeds. Designed generators get fairness by
  construction instead: they design one colony's share and turn or mirror it onto every other
  colony (`WedgeFrame`), or slide it across a lattice of colonies with no centre at all
  (`translationSymmetry`, `shared/Orbits`), so every colony's ground is the same.

### From a viable opening to a sustained economy

Reachable starter crops establish an opening, not an army-sized food supply. For a
map intended to support sustained fighting, budget renewable growing room and
irrigation alongside opening stock, gathering frontage, feeding buildings and
travel. Measure wheat capacity only on ground wheat can actually occupy; fertile
open lawns outside sand-contained farms do not feed a colony automatically. Count
wood separately: a narrow wood strip beside a token pond can constrain every
building even when the grain supply looks adequate.

Compare population, delivered food, and starvation versus combat deaths in
sustained games with a healthy reference map. Increasing seed density can improve
the opening but cannot raise a field's eventual growing capacity. When capacity
is insufficient, enlarge or better irrigate the crop ground and preserve building
shoulders and routes around its fully grown footprint. Recheck whole building
footprints and upgrade room after enlarging fields: more food is no improvement
if the new field leaves a colony nowhere to develop. Check the crop bank nearest
the home separately: irrigation that divides a broad field into thin strips can
reduce accessible food despite increasing total farmland.

Choose the smallest remedy that fits the individual landscape. Several maps with
low wheat need not all acquire the same new farm, pond or sand ring. First use
existing farmland and water well; add terrain when capacity or geography requires
it. Sand enclosures serve particular growth and route contracts, not a universal
farm template. Prefer existing shores and continuous fields, and still validate
their future crop footprint. Expansion wheat intended to cure a food shortage
must have productive water access: place it against the shore, separated only by
the required beach, and measure exact fertility on the finished crop tiles. Dry
wheat is finite stock, useful only when that is an explicit design goal. A barely
positive growth chance also does not establish useful sustained production.

Draw solid, coherent fields. Randomly thinning individual wheat tiles creates
speckled texture without adding useful geographic variety. Use clean boundaries
and distinct filled sections, preserving inn openings and worker access. Inspect
close-ups of both the field edge and its connection to water before broad tests.

Use containment only for a specific promise. An outer field does not need a sand
border simply because a home woodlot does. Where shores can grow naturally,
validate their fertile spread and leave the inland edge grassy. Growth is tested
at the source tile: a fertile plant can seed one final dry neighbour, which cannot
spread again. Include that fringe when protecting building room and routes.

Compare usable construction space beside each food source, not just wheat counts.
An inn opening does not compensate for one player receiving a broad grassy shore
while another receives an unbuildable desert. Keep outer lake approaches grassy
or distribute dry terrain deliberately across comparable expansion opportunities.
Do not solve that imbalance by flattening the whole landscape. Keep contrast in
less sensitive ground: broken dry terraces beyond a broad grassy shore apron
can preserve the theme without taking away building frontage beside food.

Match the crop pattern to the landscape. Small separated wheat clumps can suit a
winding inlet; long solid fields can suit farmland. Neither needs random brown
terrain flecks around it. Give empty country occasional coherent woods, fruit
copses or rocky outcrops while retaining clear construction areas and routes;
visual variety should not turn every empty space into another enclosed farm.

A map's special shortage should remain deliberate. An orchard contest needs an
ordinary grain economy behind the fruit prize; a limited-timber landscape should
supply ample wheat without introducing extra renewable trees. Check new water
against the full growth-probe reach of any deliberately finite wood. Outer land
should offer useful expansion, alternate approaches, or recognizable landscape,
not merely unused grass around a small functional centre.

## What makes a good game

These are judgement rules rather than engine rules, learned from playtesting on this branch:

- **Contact should be a choice, not an accident.** Maps that put colonies behind water, walls or
  narrow routes give a player time to build before the first fight, and make the routes worth
  holding. A map where everyone touches from the first minute plays as a rush.
- **Remote ground should pay.** Coral puts fruit on its far tips, Spider web its orchard at the hub,
  City states its orchard in the commons: the riskiest land carries the best prize, so expansion is a
  decision.
- **Chokepoints need alternatives later.** Fords, causeways, passes and bridges decide early fights;
  swimming pools (and Stone highlands' extra passes) keep a map from locking into a stalemate.
- **The map must stay traversable.** Growth, deposits and buildings can all close routes; a map
  that silts shut is no fun. Roads, lanes and `openRoad` guard this.
- **Readable shapes.** A player should see at a glance where home, the front and the prize are.
  Distinct landforms (a web, a fan, a ring, a maze) help; a new generator should also be compared
  side by side with the existing ones, since two different algorithms can draw the same picture.
- **Defaults must work at every size.** 128×128, 256×256 and 512×512 maps, 2 to 12 colonies and
  rectangular maps are all in play; tuning that looks good at one size often breaks another, which
  is why several generators scale widths and angles with map size.

## Buildings and units placed by a generator

A landscape may grant a colony buildings or units beyond its swarm and workers (Hills' inn,
Plantations' pools and inns). The engine rules
it rests on, each verified in the source:

- **A building is raised with `Game::addBuilding`, which checks no room.** `checkRoomForBuilding`
  runs first. A finished type comes out of `Building`'s constructor complete (`hp = hpInit`, times
  the fortress-buildings multiplier), with empty stock, worker ratios of workers only, no bullets,
  and in no call list (`src/building/Lifecycle.cpp`).
- **Only level-0 construction sites can be placed.** A site type (`getTypeNum(name, 0, true)`) is
  valid straight from the constructor (`NEW_BUILDING`, hp 1); a higher-level site needs an
  `UPGRADE` state the constructor does not set, so a plan never asks for one.
- **Stock is written straight into `Building::resources`**, capped by the type's `maxResource`
  (an inn holds 10, 30 or 50 wheat by level; a swarm 20; fruit moves in tens), and a tower's
  bullets into `Building::bullets`. Stock, hp, ratios and bullets survive the lobby's save and
  reload of the generated map; `maxUnitWorking` does not (`Building::load` resets it), so nothing
  may depend on it.
- **`Team::createLists` runs exactly once per colony, after the last building.** It asserts its
  lists are empty and then rebuilds them, running every building's `update()`, which is what
  registers an inn to feed (only while its wheat exceeds the units inside) and a site to be worked.
  `placeTower` pushes into the turret list by hand because it runs after that, so a design raises
  its bases first and chooses wall towers second; never place a flag before the lists exist.
- **Units are placed with `Game::addUnit(x, y, team, type, level, ...)`** on a free tile
  (`isFreeForGroundUnit`, or `isFreeForAirUnit` for an explorer); `level` (0 to 3) applies to
  every ability. A team holds 1024 units and 1024 buildings.
- **The structural check counts only WORKER units**, against the lobby's "Starting workers";
  Plantations applies that count per starting swarm. Granted warriors and explorers pass freely.
- **A fed unit walks 264 tiles before it is hungry** (`HUNGRY_MAX` 150000 over 425 per completed
  move at level 0) and 352 before it starves, at 16 ticks a tile. Those are walked tiles, detours
  included: a map that forces long detours round rows, walls or crops can starve an army on its way
  to a base that looks close. Keep colony-to-rival walks well inside that budget, with crossings through every kind
  of linear obstacle and forward inn ground on the way. On a map of short walks, inn spacing is about
  supply throughput (an inn feeds 4, 7 or 17 at once) and forward feeding, not survival.
- **Controller adoption needs verification.** Granted buildings enter the team's
  canonical building/service lists, but controllers differ in opening assumptions,
  internal caps and placement/food heuristics. Cortex uses bounded observations;
  native and legacy-runtime controllers have their own registration paths. Test
  every intended AI with granted sites and completed buildings, including supply,
  training, worker assignment and reproduction. Nearby regrowing food and usable
  town room matter more than a large premade population.

Related: [map generators](README.md).
