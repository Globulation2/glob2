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
  one and a half times the speed, buildings can stand on them and no crop spreads across them, so the lane
  network decides where armies arrive first. A field at the end of the network has a gate but no
  lane.
- **The brook.** One brook crosses the whole map under the hedge lines. Lanes cross it on
  boardwalk, and the Fords control adds crossings. Swimmers can follow it past every gate: it is
  the late flank.
- **Farmsteads.** Every colony starts in the same farmstead, drawn in the same facing: a paved
  yard on a drive, water, a loam wheat bed, a woodlot, an outcrop with stone on its face and a
  kitchen garden of wheat beside the swarm. Through the gate it faces lies the colony's own
  paddock, a water meadow with a pond, where the map has fields to spare.
- **Neighbours.** Rival homes are placed about 85 walked tiles apart, with a gated road between
  nearest rivals, so an army reaches its enemy before it goes hungry. Homes farther apart fought
  wars of stragglers that nobody won.

## Field kinds

| Kind | Ground | Gives |
| --- | --- | --- |
| Farmstead | Lush grass, paved yard and drive, pond or ditch, loam bed, woodlot, outcrop | The opening |
| Wheat field | Ridge and furrow: loam strips under wheat parted by bare earth baulks, a bare headland along the hedges and a paved stackyard in the middle | Food; loam waters itself, so there is no pond. The baulks and stackyard are building room inside the crop |
| Paddock | Grass round a pond ringed with wheat, through each farmstead's facing gate | The colony's second food ground; no home may be placed in one |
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
3. **Brook.** The best of five `drawRiver` beds, preferring the one that enters the fewest
   farmstead precincts. If the brook leaves fewer fields that can hold a farmstead than there are
   colonies, the map is laid out again without it (`hedgerow.brook.dropped`).
4. **Hedges.** `rasterizeBoundaries` draws every boundary three vertices thick. Hedges run to the
   brook's bank. They are cut again after the homes are chosen, because choosing homes opens and
   shuts gates.
5. **Homes.** A field can hold a farmstead when the 35-tile square round its 31-tile precinct is free of hedge and water
   and the field through its facing gate, its paddock, holds no brook. Walks between fields are
   measured over the field lattice (across an edge, or diagonally over a shared corner).
   Candidate arrangements are farthest-point spreads and 320 random clusters; half add each home
   at the field whose nearest placed home is closest to 85 steps, half at any field within reach
   of one. No two homes may be nearer than 60. Each candidate is then improved a home at a time,
   taking the move that most lowers its cost until none does. The cost puts an equal number of
   rivals within 110 steps of every home first: the clusters alone grew chains, whose
   middle homes, with two rivals in reach, ended four-AI games with about half the units of the
   end homes. After that come homes hemmed in by other homes' paddocks, uneven counts of brook
   meadows, walks off the 85-step target, uneven nearest-rival walks and sampled walking
   territory. `hedgerow.homes.rivals-in-reach.least` and `.most` and
   `hedgerow.homes.rival-walk.least` and `.most` record the result. Four colonies on 256 by 256
   come out even, usually as two pairs of rivals; five and six colonies on that size are too
   crowded to. Closer homes are what lets a game end: most four-AI games are decided by tick
   90,000, where about one in four was with homes spread as far as they go. They do not make
   starts equal, since a pair of close rivals ends with a loser. With
   fewer than three fields per colony the paddocks are dropped (`hedgerow.paddocks.dropped`), and
   a country that fits no arrangement spreads the homes as far as they go
   (`hedgerow.homes.crowded`).
   Each home's paddock gate is opened and laned. A home's plain gate into a brook meadow is shut
   (`hedgerow.gateways.shut-on-meadows`): a meadow through a home's gate was worth about 40% more
   units to a colony by the end of a four-AI game, and only some homes had one. A meadow gate that the road to a home's nearest rival runs through is opened again. Gates are opened
   along the lattice path from each home to its nearest rivals; where the path turns a corner the
   four hedges meeting there are cut back into a crossroads (`hedgerow.gateways.crossroads`).
6. **Lanes.** `cheapestWalk` routes each lane from its gate to the field's centre, or to the ends
   of the farmstead's drive, over a noise field so it wanders, sharing existing lanes at half cost
   and avoiding water. Where a lane crosses the brook it becomes boardwalk. `fordsToRejoin` adds
   whatever crossings the banks still need, and the Fords control adds more.
7. **Kinds.** Brook fields become meadows. Each home's free neighbours are set to wheat, copse and
   pasture in turn, laned neighbours first, opening a gate where the boundary was closed; a kind
   that some home has no free neighbour for is given to none
   (`hedgerow.homes.neighbour-kinds`). With homes this close most maps fill one kind of the
   three. The rest come from a shuffled deck weighted by the Wheat fields control. The deal is
   then balanced on watered ground alone: each home's food is every meadow's, pond meadow's and
   paddock's tiles divided by one plus the cube of the walk to its nearest gate over 40 steps, and
   the pair of dealt fields whose swap most raises the poorest home's share against the richest's
   is swapped, up to sixteen times. Wheat fields and copses count for nothing: in four-AI games a
   loam wheat field or a copse beside a home made no difference to the colony, and the ground
   that fed it past its farmstead was ground a pond or the brook waters.
   `hedgerow.deal.food-balance` records the result, and `hedgerow.homes.water-yield-48` and `-96`
   (`.least`, `.most`) the crop growth on water-fed grass each home can walk to on the finished
   ground, loam left out. The poorest home typically has about two thirds of the richest's
   within 96 steps and well under half within 48, so the nearest watered ground is still uneven.
8. **Farmstead.** One of four designs per map (`hedgerow.farmstead.design`: pond front, long
   garden, twin ponds, courtyard) in one facing. The layout is refused if the swarm's walk to its
   wheat bed exceeds 16 steps (`hedgerow.farmstead.bed-walk`); an earlier long garden put the bed
   behind the woodlot and its colonies stalled. Every design holds a wheat bed for at least 80
   tiles and a woodlot for at least 40, of which 48 and 24 are planted whatever the amount
   controls say. A lane along a precinct's edge paves a few tiles of the plot beside it, a
   different number at each home, so each home plot is planted only as full as the home with
   the least room for it: every colony's kit is the same at every amount. The bed's wheat is planted one tile out over the loam's edge, and a kitchen
   garden of 24 wheat tiles on plain grass stands four tiles from the swarm. Both are for the
   AIs' first inn: a tile where loam meets grass holds a crop but no building, so wheat kept
   inside the loam has no buildable ground against it, and Cortex places its first inn only
   against wheat it has seen. With the bed alone, twelve or more tiles from the swarm, Cortex
   colonies on the pond-front and long-garden designs found no inn site and starved.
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
| Existing gateways | 0, 25, 50, 75, 100; **50** | Percentage of the boundaries the lane network left closed that also get a gate. Zero remains connected. |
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
