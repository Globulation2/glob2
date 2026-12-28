# Free Cities

Free Cities (`free-cities`, ID 74, revision 1) puts a small walled keep on an open
plain. The first decision is when to move out. A colony can build an inn and
start growing in safety, but its food and timber will run out. The first farms
and woods lie beyond the gates, exposed to raids from several directions.

## Choosing a map

The default is four colonies on 256 × 256. Both sides may be 128, 256 or 512
tiles, in either orientation. The shorter side limits the colony count.

| Shorter side | Colonies |
| --- | --- |
| 128 | 2–4 |
| 256 | 2–12 |
| 512 | 2–16 |

| Control | Values | Default |
| --- | --- | --- |
| Home size (`town-diameter`) | 26, 30 or 34 tiles across | 30 |
| Gates (`gates`) | 0 for automatic, 1 for four, 2 for five, 3 for six | Automatic |
| Gate width (`gate-width`) | 4, 5 or 6 clear tiles | 5 |
| Pond size (`pond-size`) | 75, 100 or 125% of the pond dimensions | 100% |
| Commons centre (`landmark`) | 0 for automatic, 1 for Market, 2 for Ruins, 3 for Village | Automatic |
| Wheat, wood, stone and fruit amounts | 0–200% in steps of 25 | 100% |

For a four-colony game with six broad gates, run this from a checkout with
`GLOB2_BIN` set to the client executable.

```sh
"$GLOB2_BIN" map generate free-cities --seed 101 --width 256 --height 256 \
  --teams 4 --set gates=3 --set gate-width=6 --preview artifacts/free-cities.png
```

## Leaving the keep

All towns on one map share a design. The seed changes the empty corner, the wall outline, the gate
positions and, on automatic, the number of gates. Four entrances face the
cardinal directions. A fifth splits one approach into two entrances, and a
sixth splits the opposite approach as well. Permanent boulders block ground
movement and projectiles. Sand and paving keep trees off the thresholds.

Three garden plots hold 72 tiles of wheat and 36 of wood, each stocked with
five units. The crops are dry. Budget roughly ten game minutes for the food
with four starting workers. Rapid growth can exhaust it much sooner. Slower
growth can stretch supplies. Harvesting frees building space.

| Diameter | Empty lots at the start | Lots after harvest |
| --- | ---: | ---: |
| 26 | 1 | 4 |
| 30 | 3 | 6 |
| 34 | 5 | 8 |

Each lot fits a separate 4 × 4 building in a layout that keeps the swarm and
lots accessible. These counts describe usable placements. Players can arrange
smaller buildings differently.

## Holding the plain

Each town gets two outer wheat fields and two groves. Ponds and fertile soil
support regrowth. Pond size changes the shoreline available for regrowth. The amount controls
scale the surrounding resources. A crowded bank spreads the same stock
over fewer deposits or uses a second patch across the approach. Even at
zero wheat or wood, the dry kit and a minimum planting on the outer banks
remain. Stone and fruit can be removed entirely.

Town districts stagger in rows or columns. Crowded maps limit this shift
to one tile so approaches stay open.
The direction of the ponds, the contours of the banks and the distant
resources vary. Starts have comparable expansion opportunities without a
guarantee of exact symmetry. Some seeds put all three fruit types by a paved
market green. Others leave a broken outer wall or an abandoned village
with two paved streets. Select a landmark to keep it across seeds.
At zero fruit the market is an empty plaza.

The [generator](../../src/map/generator/generators/FreeCitiesGenerator.cpp)
checks all entrances on the finished map. A 9 × 9 square must be able to slide
between every gate approach and around all four sides of each town, including
across map seams. The check blocks impassable resources and excludes town
interiors. Players and later growth can change routes during play.

See the [generator catalog](catalog.md), [map commands](cli.md) and
[landscape tags](tags.md).
