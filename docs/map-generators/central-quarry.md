# Central Quarry

**Central Quarry** (`central-quarry`, numeric ID 56) is granite highland: woods, meadows, bare tors,
lakes and winding streams, all draining to one lake in the middle of the map. In the lake stands a hill
worked hollow, a pit walled by its own cliffs, and at the foot of the wall is the only stone in the
world. Every colony wants it. There are no home plots and no symmetry; colonies stand all round the
lake, each with a paved road to the pit.

## How it plays

- **Stone is the prize.** Stone never runs out and cannot be cleared, so the quarry is permanent and
  its output is limited by how many workers can stand at its faces. Every level-0 building costs no
  stone (inns, hospitals, schools, pools, barracks, swarms, and towers themselves), so every colony
  grows. But towers fire stone, and walls, racetracks, markets and every level-1 and level-2 upgrade
  cost it: whoever holds the quarry arms its towers and upgrades its town.
- **The pit is a fortress with known doors.** Cliffs stop walkers, swimmers and shots. Each crossing
  has one gate, and the low ridge beside a gate lets towers shoot over it, both ways.
- **No crossing or gate can be walled shut.** A paved deck runs down the middle of a gravel bank. The deck
  is quick and can be built on; the gravel is slow and cannot, so there is always a way past.
- **Swimming is the counter.** A level-0 pool costs no stone, and the one slipway, in the widest
  stretch of wall, lets swimmers in where a holder can watch for them.
- **A holder can live there.** The floor is bare, open building ground with one plot of wheat and wood
  at the wall's foot, held in by the barren floor.
- **The haul is even.** Colonies start within a narrow band of equal walk to the pit, one to each
  sector round the lake. Roads raise a unit's speed by half and cut the haul by about a third.

The pit comes in three designs with the same stone and the same doors:

| Design | What differs |
| --- | --- |
| Open pit | A broad floor inside a ring of cliff: the most room to build. |
| Cutting | The hill keeps its rock; the road runs through a slot to a yard in the middle. |
| Flooded pit | A pool in the floor joined to the lake: swimmers surface in the middle, and the road rings it. |

Small islands (128-wide maps, or the smallest sizes) always get the open pit.

## What the terrain does

| Ground | Where | Rule used |
| --- | --- | --- |
| Granite tors (Obstacles) | The pit's wall | Nothing passes or shoots through |
| Ridge rock (Ridges) | The wall beside each gate; tors in the country | Nothing passes, towers shoot over |
| Road (Paths) | Haul roads, crossing decks, roads in the pit | One and a half times the speed, open to building |
| Scree (Rough) | Crossing banks, gates, fords, skirts of tors, spoil, the slipway | Slow, no building |
| Shale (Barren) | The pit's floor, dry heath | Building, but nothing grows |
| Moss (Fertile) | The pit's garden, stream meadows | Crops grow, and it waters itself |

Heath stays 22 tiles from water, because barren ground there would stop crops regrowing nearby. There
is no sand on the map.

## How it is built

`src/map/generator/generators/CentralQuarryGenerator.cpp`; the comments on the constants record why
each value was chosen.

| Stage | What happens |
| --- | --- |
| Lake and island | A rough, stretched lake at the map's middle and a rough island in it, with a moat at least six corners wide. |
| Crossings | Evenly spaced round the island give or take a few degrees, turned to where the longest is shortest. |
| Pit | The wall, gates, shoulders and slipway; the roads inside; the garden; then the stone in two to four faces along the wall's foot; last, spoil. An island crowded by its crossings or stone is squeezed (thinner wall, narrower gates), then falls back to the open pit. |
| Streams and lakes | One to three streams into the lake, forded with gravel, and rough country lakes kept off it. |
| Highland | Tors on high ground along one grain, scree round them, heath where it is dry, meadow along streams. |
| Sites | Roomy grass within the band of equal walk, one site to a sector (`WalkBandRequest::sectorLean`), choosing the site whose food is nearest a common target. Dry starts get a pond. |
| Roads | From each dooryard to the crossing reached cheapest, joining roads already laid, bent by `bendRoute`. |
| Look | `paintClimate` paints the highland climate over the finished rules. |
| Resources | Biome kits without stone; field edges frayed and kept near water; algae; starter kits facing water; trails to the roads; routes between colonies; the crop guarantee. |

## Controls

Means over 6 seeds at 256×256 with 4 colonies (low / default / high).

| Control | Range (default) | Effect |
| --- | --- | --- |
| Lake size | 22–34 (28) | The lake's radius in tiles (larger on 512 maps, capped on 128): pit 334 / 469 / 728 tiles. |
| Island size | 45–75 (60) | The island as a share of the lake: pit 320 / 469 / 785 tiles. |
| Quarry size | 4–16 (9) | Stone tiles, exactly: the only stone on the map. |
| Crossings | 1–4 (2) | Crossings, each with its own gate. More of them make a pit harder to hold. |
| Quarry design | Random, Open pit, Cutting, Flooded pit | See above: 519 / 414 / 437 pit tiles. |
| Paved roads | on / off (on) | Mean haul 44.5 against 78.1 tiles of ordinary ground. |
| Woodland | 0–80 (40) | Wood 2.7k / 6.3k / 9.9k tiles, 4×4 building sites 37.8k / 33.6k / 29.4k. |
| Wheat amount | 0–300% (100) | Wheat 0.2k / 3.5k / 7.7k tiles; starter kits and the pit's garden are guaranteed. |
| Wood amount | 0–300% (100) | Wood 0.1k / 6.3k / 12.9k tiles. |
| Algae, fruit amount | 0–300% (100) | Linear. |

The crossings' control keeps the id `sand-bars`. There is no stone amount: `validateWorld` refuses any
stone away from the quarry's faces.

## Limits

- **Holding it is untested by AIs.** AIs mine the quarry and some build towers, but none garrisons the
  gates. Whether a person can hold two gates and a slipway needs a human playtest.
- **Hauls are even, not equal.** The longest is about 1.15 times the shortest with four colonies and
  1.3 times with eight or twelve; more than 2.25 times is refused.
- **A single crossing is tight on 128-wide maps**: with six or more colonies, a few seeds are refused
  ("This map has no room for that many colonies").

## Verification

The source definition and its request/world validators define accepted settings and
finished-map guarantees. Run the focused `MapGeneratorDefaults` contracts and the
sim-diff map fingerprints, inspect small/large rectangles and resource extremes, then
check populated games with complete seat rotations. See [generator verification](verification.md)
for commands, revisions, save/replay checks and evidence requirements.

## Implementation source

[CentralQuarryGenerator.cpp](../../src/map/generator/generators/CentralQuarryGenerator.cpp) owns this landscape's construction, controls and validation.
See the [catalog](catalog.md) for its stable command and legacy IDs.

Related: [map generators](README.md).
