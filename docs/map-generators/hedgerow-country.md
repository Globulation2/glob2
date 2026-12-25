# Hedgerow Country

## Play contract

A bocage: small irregular fields shut in by hedges, each field a different piece of farmland.
The hedges are permanent Hedge terrain. Nothing walks or shoots through them and nothing cuts
them, so the gates are the only ways through on foot and a tower covers only the field it stands
in. Players choose which neighbouring field to take next (food, wood, stone, fruit or building
room) and which gates to hold.

- **Gates.** Every field is entered through at least one gate, and every field can be walked to
  from every colony without swimming. More gateways open more ways round; narrower gates are
  easier to hold.
- **Lanes.** The spanning network of gates carries lanes of overgrown road. Units walk them at
  twice the speed, buildings can stand on them and no crop spreads across them, so the lane
  network decides where armies arrive first. A field at the end of the network has a gate but no
  lane.
- **The brook.** One brook crosses the whole map under the hedge lines. Lanes cross it on
  boardwalk, and the Fords control adds crossings. Swimmers can follow it past every gate: it is
  the late flank.
- **Farmsteads.** Every colony starts in the same farmstead, drawn in the same facing: a paved
  yard on a drive, water, a loam wheat bed, a woodlot, an outcrop with stone on its face and a
  kitchen garden of wheat beside the swarm. Each home's nearest free neighbours are a wheat field,
  a copse and a pasture where the map has room.

## Field kinds

| Kind | Ground | Gives |
| --- | --- | --- |
| Farmstead | Lush grass, paved yard and drive, pond or ditch, loam bed, woodlot, outcrop | The opening |
| Wheat field | Loam under wheat, a grass headland along the hedges | Food; loam waters itself, so there is no pond |
| Brook meadow | Grass with a band of wheat along the brook | Food; any field the brook takes 4% of |
| Copse | Woodland with glades round a small pond | Wood; the hedges contain it |
| Pasture | Plain grass with a hedge spur running in from one side | Building room and cover |
| Orchard | Fruit trees in rows | Fruit |
| Quarry croft | Bare earth round a grassed outcrop knoll | Stone on the knoll's faces |
| Pond meadow | A pond with algae, wheat on one shore and wood on the other | Mixed food |

The terrain is fixed, not drawn from the shared climates: Hedge hedges, overgrown-road lanes and
yards, boardwalk fords, loam beds, dirt crofts, outcrop knolls. There is no sand on the map.
Tended fields are lush grass and pastures and crofts are plain grass; that second grass look is
the patchwork and marks which fields are open building land.

## Construction

[`HedgerowCountryGenerator.cpp`](../../src/map/generator/generators/HedgerowCountryGenerator.cpp)
lays the whole map out in `layout()` as rule terrain plus a painted look, and `generate()` only
writes it, settles the colonies and plants the deposits.

1. **Fields.** `squareTessellation` divides the torus and `warpCorners` moves the shared corners,
   keeping 23 tiles from each centre to its boundary so a farmstead fits any field.
2. **Gates.** `carveSpanningTree` picks the laned gates; the Existing gateways control then opens
   that share of the remaining boundaries. A gate is cut square across the hedge at the edge's
   midpoint to the Gate width. Ground round every gate is kept clear of deposits.
3. **Hedges.** `rasterizeBoundaries` draws every boundary three vertices thick. Hedges run to the
   brook's bank.
4. **Brook.** The best of five `drawRiver` beds, preferring the one that enters the fewest
   farmstead precincts. If the brook leaves fewer fields that can hold a farmstead than there are
   colonies, the map is laid out again without it (`hedgerow.brook.dropped`).
5. **Homes.** A field can hold a farmstead when its 35-tile precinct is free of hedge and water.
   Farthest-point selection proposes an arrangement per first field; each is scored by sampled
   walking territory and nearest-rival distance over the hedges, gates and brook, and
   `dealStarts` deals the chosen fields to the teams.
6. **Lanes.** `cheapestWalk` routes each lane from its gate to the field's centre, or to the ends
   of the farmstead's drive, over a noise field so it wanders, sharing existing lanes at half cost
   and avoiding water. Where a lane crosses the brook it becomes boardwalk. `fordsToRejoin` adds
   whatever crossings the banks still need, and the Fords control adds more.
7. **Kinds.** Brook fields become meadows. Each home's free neighbours are set to wheat, copse and
   pasture in turn, laned neighbours first; a kind that some home has no free neighbour for is
   given to none. The rest come from a shuffled deck weighted by the Wheat fields control. The
   deal is then balanced: each home's food is every food field's worth (wheat 8, meadow and pond
   meadow 3, copse 1, per tile) divided by one plus the cube of the walk to its nearest gate over
   40 steps, and the pair of dealt fields whose swap most raises the poorest home's share against
   the richest's is swapped, up to sixteen times. `hedgerow.deal.food-balance` records the result
   and `hedgerow.homes.yield-48` and `-96` (`.least`, `.most`) the crop growth each home can
   actually walk to on the finished ground. On twelve 256 by 256 four-colony seeds the swaps
   raised the poorest home's share of growth within 96 steps from a mean of 42% of the richest's
   to 73%.
8. **Farmstead.** One of four designs per map (`hedgerow.farmstead.design`: pond front, long
   garden, twin ponds, courtyard) in one facing. Every design holds a wheat bed for at least 80
   tiles and a woodlot for at least 40, of which 48 and 24 are planted whatever the amount
   controls say. The bed's wheat is planted one tile out over the loam's edge, and a kitchen
   garden of 24 wheat tiles on plain grass stands four tiles from the swarm. Both are for the
   AIs' first inn: a tile where loam meets grass holds a crop but no building, so wheat kept
   inside the loam has no buildable ground against it, and Cortex places its first inn only
   against wheat it has seen. With the bed alone, twelve or more tiles from the swarm, Cortex
   colonies on the pond-front and long-garden designs found no inn site and starved by tick
   5,000 to 11,000.
9. **Planting.** Field crops are planted full and scaled by their amount controls. Stone is
   planted on outcrop faces with `plantQuarryFaces`; fruit by `growPatch`; algae in every pond
   and the brook.

Each random decision has its own named stream (`hedgerow-warp`, `-lanes`, `-gateways`, `-brook`,
`-homes`, `-farmstead`, `-lane-noise`, `-deck`, `-ponds`, `-stands`, `-knolls`, `-settlements`,
`-algae`), so changing one does not reshuffle the others.

## Validation

The finished map must equal the layout vertex for vertex; the hedges must be Obstacles terrain
exactly as designed; no deposit may stand on a lane; every colony and every field's gate must be
walkable from the first colony without swimming; every home must have its pond, wheat within 24
steps, wood within 32 and 16 building sites.

## Controls and supported settings

| Control | Values; default | Effect |
| --- | --- | --- |
| Field size | 48–80, step 8; **48** | Target pitch. Actual pitch is the map dimension divided by the whole number of fields that fit. |
| Existing gateways | 0, 25, 50, 75, 100; **25** | Percentage of the boundaries the lane network left closed that also get a gate. Zero remains connected. |
| Gate width | 3–7; **4** | Tiles of opening in a gate. Laned gates are never narrower than the lane. |
| Fords | 0–4; **1** | Brook crossings beyond those the lanes and the banks need. |
| Wheat fields | Few, Normal, Many; **Normal** | The deck's share of wheat fields. |
| Wheat / wood amount | 0–300%; **100%** | Field crops and the farmstead's surplus; the starter guarantee is not scaled. |
| Stone / fruit amount | 0–300%; **100%** | Quarry faces and orchard trees; every farmstead keeps its stone. |
| Algae amount | 0–300%; **100%** | Algae in the ponds and the brook. |

The map needs at least one field that can hold a farmstead per colony; a request that cannot fit
them is refused before any team is created. Rectangles and odd colony counts are supported.

## Verification

Run the focused `MapGeneratorDefaults` contracts and the sim-diff map fingerprints, inspect small
and large rectangles and the control extremes, then check populated games with complete seat
rotations. See [generator verification](verification.md) for commands and evidence requirements.

## Implementation source

[HedgerowCountryGenerator.cpp](../../src/map/generator/generators/HedgerowCountryGenerator.cpp) owns this landscape's construction, controls and validation.
See the [catalog](catalog.md) for its stable command and legacy IDs.

Related: [map generators](README.md).
