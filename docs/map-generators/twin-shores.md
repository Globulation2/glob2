# Twin Shores

`twin-shores` (numeric ID 72) is a sea of long green islands lying side by side,
with two colonies on each island, one towards either end. Down the middle of
every channel between two islands stands a volcanic spine that nothing walks
over and the sea bends around.

## Play contract

- **Two wars in sequence.** A colony's island-mate is a walk away over a broad
  land front at mid-island. Every other colony is across the water and can only
  be reached by swimming. The first war is decided on foot; the second needs
  swimming pools.
- **A barrier centre.** The spine fills the middle of each channel: obsidian
  ridge with a lava crest. Walkers and swimmers go round its ends, so the
  shortest crossing between two islands lands near a home, not at mid-island.
- **Stone pulls a colony to sea.** A quarry never runs out, so scarcity here is
  frontage. Each home has one three-tile quarry, enough to open with. The big
  faces are on the grass shelf at the foot of the spine, which only a swimmer
  reaches, and which the colonies of both facing islands can land on.
- **Orchards at home.** A grove of each fruit stands in a glade behind every
  home, so the two inns of an island compete for each other's units.
- **Lush but open.** Woods cover about a tenth of the map and regrow along
  every coast, yet each home keeps a meadow, and a sand road three tiles wide
  runs from each home to the front and on to the island-mate. Nothing grows on
  sand, so the road and the beaches stay open however far the woods spread.

With two colonies both start on one island and the second island is unsettled
land to expand to.

## Country

The map is built from one cell: half an island's length by one island's breadth
including half a channel on its inner side. The cell is drawn once, in
coordinates measured from the island's middle and from the spine line, and every
vertex and tile of the map reads the cell at its folded coordinates. All
colonies therefore get mirror copies of the same ground, to the tile.

- **Islands** are rounded boxes with a frayed coast and broad one-sided bays.
  The inner coast bulges round the spine. Land not joined to the home is
  dropped, and every coast carries a one-vertex beach.
- **The divide** marks the middle of each island beside the land front. It is
  one of three kinds: *narrows* (the island is pinched in), *inlet* (an arm of
  the sea cuts in from the outer coast) or *ridge* (ridge rock crosses from the
  outer coast). Each leaves a front of 20 to 70 tiles on the inner side.
- **A cove** opens beside each home, with algae at its mouth.
- **The spine** is a lens in the channel: an obsidian core, a lava crest edged
  with ember field, rock caps at both ends, and a grass shelf four or five
  tiles wide along both flanks with stone faces on it. The two flanks are not
  joined by land.
- **Islands run along the longer cell axis**; on a square map the seed chooses.
  The map's origin is shifted at random, and which colony number stands where
  is shuffled.

## Homes

A home stands about 0.46 of the island's half-length from its middle, capped at
0.44 of an island's breadth, so island-mates are about as far apart as the
nearest rival across the water on any island length. Round it:

| Thing | Amount per colony at 100% |
| --- | --- |
| Wheat beside the home | 56 tiles |
| Wood beside the home | 48 tiles |
| Stone beside the home | 3 tiles |
| Fruit | 8 tiles of each kind, in a glade behind the home |
| Algae | 25 tiles at the cove mouth |
| Stone on the spine | 3 tiles a face |
| Ambient wood | 9.5% of the cell, outside the home meadow, the road and the glade |
| Ambient wheat | 4.2% of the cell, on ground within ten steps of water |

### Start fairness

Starts are equal by construction (`fairness:exact-symmetry`): terrain and
deposits are mirror images, colonies are placed with `placeOrbitSettlements`,
and `equaliseDeposits` levels deposit amounts. The canonical scorer measures
0.99 or better (0.997 at defaults); what it leaves is growth and pathfinding order.

## Controls

| Control | Range | Default | Effect |
| --- | --- | --- | --- |
| `island-length` | 80–95, step 5 | 85 | The island as a percentage of the map along it. Longer islands narrow the sea at their ends and leave wilder capes behind the homes |
| `divide` | Narrows, Inlet, Ridge, Random | Random | What marks the middle of each island |
| `wheat-amount`, `wood-amount`, `stone-amount`, `algae-amount`, `fruit-amount` | 0–200% | 100 | Scale each deposit; a colony's opening wheat, wood and stone are kept at any setting |

## Envelope

- **Colonies: 2, 4, 8 or 16.** Colonies come in pairs and the islands tile the
  map by mirrors, so other counts are refused with a message naming these four.
  An odd count would leave one colony alone on an island with no land war.
- **Size.** Half the map along the islands, and the map across them divided by
  the island count (two for two or four colonies, otherwise half the colony
  count), must both be at least 64 tiles. So 128x128 holds two or four colonies,
  256x256 or 256x128 up to eight, and 512 tiles across the islands sixteen.
  Smaller maps are refused as too crowded.
- At 128x128 the islands are small: island-mates are 45 steps apart and the sea
  is close to half the map.

## Validation

`design` refuses a cell whose home does not fit, has fewer than 40 building
sites, has a front under 12 open tiles, is short of its opening kit, or whose
home cannot walk to the front and to each of its deposits.

`validateWorld` rebuilds the design and compares it vertex by vertex and
deposit by deposit, checks the orbit with `orbitMismatch`, and then requires:

- island-mates walk to each other, and no colony walks to any other colony or
  to the spine;
- every colony and both flanks of every spine are reachable by swimming;
- the two flanks of a spine are not joined on foot;
- wheat within 24 steps, wood and stone within 32, and each fruit within 96
  when fruit is on.

`twinShoresContracts` covers the refusals, every divide, the control extremes,
five map shapes and two to sixteen colonies, the pairing after 4,096 ticks of
unharvested growth, and a damaged spine.

## Telemetry

| Key | Meaning |
| --- | --- |
| `twin-shores.divide` | `narrows`, `inlet` or `ridge` |
| `twin-shores.islands.axis` | `east-west` or `north-south` |
| `twin-shores.islands.count`, `.half-length`, `.half-breadth` | Island count and size in tiles |
| `twin-shores.front.width`, `.front.open-tiles` | The land front as designed and as left open |
| `twin-shores.mates.apart` | Tiles between island-mates |
| `twin-shores.home.build-sites` | Building sites near a home |
| `twin-shores.kit.wheat`, `.wood`, `.stone` | Opening deposits placed |
| `twin-shores.cell.wheat`, `.wood`, `.fruit`, `.spine-stone`, `.algae` | Other deposits placed per colony |

## Known limits

- The islands of one map are copies of each other. Variety is between seeds:
  coast, divide, axis and where the map is cut.
- Woods left unharvested grow into a belt along every coast within about
  fifteen tiles of water. The road, the beaches and the island's interior stay
  open, but late building room near the shore has to be cleared.
- The second war depends on swimming. An AI that never builds pools fights
  only its island-mate.
