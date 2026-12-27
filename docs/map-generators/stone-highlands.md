# Stone Highlands 2.0

Each colony starts in its own mountain valley. A pond feeds the fields, a permanent
quarry supplies stone, and at least two passes lead out. Hold one pass and an
opponent can still reach you by land. The detour might be a quick trail across
exposed ground or a slow scramble over scree behind a cliff.

## Reading the landscape

- **Mountains** broaden from narrow divides into rocky spurs. Cliffs and granite
  tors stop projectiles. Towers can shoot across low rock ridges. Both kinds of
  rock block ground movement permanently. Workers gather stone from distinct
  quarry faces along the mountainsides.
- **Passes** follow the surrounding terrain. Trails speed up travel. Scree slows
  ground units and prevents construction. Neighbouring passes can play alike.
  Remote valleys may be dead ends, but no one pass cuts off a starting colony.
- **Valleys** with at least 120 floor tiles outside the passes have a pond.
  Larger basins can have several. Shallows support algae and larger pools have
  deep cores. Fertile banks, damp hollows, dry grass and shale follow regional
  patterns that cross valley boundaries.

## Settings

| Control | Effect |
| --- | --- |
| Valley size | Sets the target distance between valley centres. Crowded maps can use closer centres to fit separate homes. |
| Pass width | Sets the width of the openings through the divides, in tiles. |
| Loopiness | Opens a share of the remaining candidate crossings after the essential routes are secured. Zero keeps the alternate routes. |
| Pond size | Sets the target percentage of each valley covered by ponds, subject to space for the colony and routes. |
| Mountain ruggedness | Higher values broaden mountain spurs and extend scree. The default is 50. |
| Moisture | Shifts the ground from dry uplands toward fertile soil and muddy banks. The default is 50. |
| Trail frequency | Sets the share of passes that get trails, rounded to the nearest pass. The default is 35. This does not open new passes. |
| Stone amount | Scales extra deposits. Each colony keeps a four-tile quarry even at zero. |
| Wheat, wood and algae amounts | Scale ambient planting. Each colony starts with 32 tiles each of wheat and wood (80 units of each resource). On crowded maps or after eight unsuccessful layouts, all colonies use 20 tiles per crop (50 units) to leave space for buildings. |
| Fruit amount and Fruit in home valleys | Scale fruit groves. With home fruit on and a positive amount, each eligible home gets a share first, with a minimum of one tree. By default fruit grows only in unoccupied valleys. If all valleys are occupied, enable home fruit to grow any. On small maps adjacent settings can round to the same number of trees or trails. |

## Starting conditions and limits

The generator fits homes to natural basins, including a separate basin for each
ally. It checks the finished ground with buildings and resources in place.
Workers must reach wheat and wood within five grass steps of travel time and
their quarry within eleven, accounting for terrain speed. The check measures
travel to a gathering position and excludes harvesting time.

Within seven tiles of each home the opening check requires at least 56 reachable
fertile growing tiles and 16 possible 4×4 building placements. Placements may
overlap. It limits the difference between homes to 52 growing tiles and 60
placements. These checks cover the opening. Expansion ground can vary widely.

Allow at least 1,024 tiles per colony and four times the square of Valley size
in total area. Up to 24 deterministic layouts are tried for one request. If none
can meet the guarantees, try a larger map or fewer colonies.

## Implementation source

[StoneHighlandsGenerator.cpp](../../src/map/generator/generators/StoneHighlandsGenerator.cpp)
owns generation and validation. Generator revision 7 changes layouts for existing
seeds. The [catalog](catalog.md) lists its stable command and legacy ID.

Related: [map generators](README.md).
