# Who Ate the Map?

A snack lying in the sea with bites taken out of it. The seed (or the player) picks one of
four foods, each with its own outline, ground and centrepiece. Bitten edges are cliffs
with a few rubble landings, crumbs trail out to sea from the biggest bite, and the
uneaten coast keeps its beach. Positions are intentionally unequal, within limits. Bites
can leave peninsulas, narrow approaches and detached islands. Colonies on different
islands must build their own swimming pools; no extra buildings are granted.

| Flavour | Ground | Centrepiece and what it does |
| --- | --- | --- |
| Biscuit | arid | Rings of small round ponds, like docking holes, and chocolate chips: rock knobs to walk round, with stone at the foot |
| Lava cake | volcanic | A molten centre that ground units go round and that burns fliers |
| Frosted bun | polar | A dripping pool of icing: ice, a slow shortcut that wears units down |
| Mint slice | temperate | A band of very fertile filling across the middle, worth fighting over |

## Controls and supported maps

`who-ate-the-map` (numeric ID 66) supports sides of 128, 256 and 512 tiles,
with aspect ratios up to 2:1. Maps with a 128-tile side support one to four
colonies; larger maps support one to eight.

`appetite` is 0 **A Little Nibble**, 1 **Hungry** (default), or 2 **Who Ate the Map?**.
The first two keep starting colonies on connected land. The last permits large
neighbouring bites to join and detach pieces; separation is seed-dependent.

`flavour` is 0 **Biscuit**, 1 **Lava cake**, 2 **Frosted bun**, 3 **Mint slice**, or
4 **Random** (default), which lets the seed choose.

The standard wheat, wood, stone, algae and fruit amounts scale ambient deposits.
Opening wheat, wood and a small quarry are guarantees independent of those settings.
Wood abundance controls finite inland reserves as well as renewable woods near
water. Dense resources are cleared where necessary to keep starts usable.

The terrain depends on dimensions, seed, flavour and Appetite, not on
resource amounts or colony count. Starts are selected from the finished landscape;
settlement never stamps home islands or edits the coastline. Invalid geometry is
reported, not repaired by filling bite marks or constructing bridges.

## Construction and play

A few low-frequency harmonics shape the island. Each bite combines a broad jaw
with round tooth cuts along its curved front. Teeth retain their proportions on
rectangular maps. Shallow, deep and slightly lopsided profiles, uneven placements
and varying tooth sizes avoid a repeated mechanical stamp. Narrow terminal slivers
and tiny detached specks are removed before beaches.

Cliffs stand in the bite's own water, so they cost no farmland. Every bite keeps rubble
landings where swimmers can come ashore, and a narrow spur that cliffs would seal is
opened at its tip. Stone lies at the cliff feet and round the chocolate chips, clear of the
landings. Crumbs are islets reached only by swimming; they hold a small deposit of stone,
fruit or wheat and are never a start.

Ponds are scattered in the interior, keeping away from the outer coast. Correlated
woodland patches leave grass clearings; dry inland wood provides finite reserves.
Colonies occupy roomy fertile sites, separated by land travel where possible.
The site search requires connected local capacity for both farms and buildings.
Detached starting islands additionally need at least 1,200 pure-grass tiles, 400
inland service tiles and ten separate 4×4 service footprints with two-tile spacing
per colony. At least two service footprints per colony must remain clear after
settlement. Smaller fragments remain scenery. These budgets prevent narrow fertile
crescents from filling with crops before their colonies can build local pools.
Each colony gets nearby crops and construction room, including space for its own
pool. Deposit-only repairs open routes between colonies sharing an island and give
each colony an approach to its shore. They never bridge the sea.

Starts are chosen from up to four complete layouts, keeping the one whose tightest start has
the most grass within 48 walking steps. Once the map is furnished, woodland that boxes a
home in is felled until 260 building sites are in reach, and any start with under 220 stored
wheat within 24 steps (at the normal wheat setting) is sown more, unless that would cramp
it. Every home keeps a small grove. Both rules come from rotated AI games, where a cramped or lean start stayed tiny
whoever played it even though the map's overall score looked fair.

The shared fairness model then scores the map. While it is under 0.72 the poorest colony is
given another small field, or, where its land has no room, some of the richest colony's
outlying wild wheat is removed. A map still under 0.55 is refused with a request to try
another seed. The spread that remains is deliberate; two-colony maps swing most.

No simulation, growth, save-format or network rules are changed. Generated maps use
the existing serializer and ordinary terrain/resource behavior. Wood can regrow near
water, so an opening route is not a promise of permanent unrestricted movement.

## Verification

The source definition and its request/world validators define accepted settings and
finished-map guarantees. Run the focused `MapGeneratorDefaults` contracts and the
sim-diff map fingerprints, inspect small/large rectangles and resource extremes, then
check populated games with complete seat rotations. See [generator verification](verification.md)
for commands, revisions, save/replay checks and evidence requirements.

## Implementation source

[WhoAteTheMapGenerator.cpp](../../src/map/generator/generators/WhoAteTheMapGenerator.cpp) owns this landscape's construction, controls and validation.
See the [catalog](catalog.md) for its stable command and legacy IDs.

Related: [map generators](README.md).
