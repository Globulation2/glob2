# Sunken Quarter

Two colonies share a district in a flooded city. Walk across the bridges to meet
your neighbour. To reach a fresh garden, the central plaza or any other rival,
build a swimming pool. In a duel, both opponents start in the same district, so
swimming opens up new farmland even though the rival is already within reach.

## Playing the opening

Each home has a canal-side garden with wheat, a stand of wood and all three
fruits. The paved ground beside it takes buildings but grows nothing. Save room
for a 4 × 4 pool and keep eight wood for it. The lane behind the swarm leads to
a smaller quay over two bridges. The stone in the ruins is permanent, so plan
building sites around it.

A short swim leads to a neutral courtyard. Each unoccupied district has at most
one garden. The largest green lies in the central plaza, where a few patches of
wheat can spread. Four avenues of rubble lead from the shore to the middle.
Units move slowly on them, and neither crops nor walls can close them. Towers
can still cover the approaches.

## Sizes and settings

The default is four colonies on 256 × 256 tiles. Either orientation of a
rectangle works. The shorter side sets the number of canal levels. The longer
side adds districts. Canal widths below are approximate, before flood adjustment.

| Dimensions | Colonies | Canal widths in tiles |
| --- | --- | --- |
| 128 × 128, 128 × 256 | 2, 4 | 8, 4 |
| 128 × 512 | 2, 4, 8 | 8, 4 |
| 256 × 256, 256 × 512 | 2, 4, 8 | 12, 6, 3 |
| 512 × 512 | 2, 4, 8 | 24, 12, 6, 3 |

| Control | Range | Default | Effect |
| --- | --- | --- | --- |
| Flood level (`flood-level`) | 1–3 | 2 | Widens the main canals, leaving less room for blocks. Water always covers more than half the map. |
| Garden density (`garden-density`) | 25–100 | 50 | Sets the percentage of optional neutral garden sites planted, rounded to whole gardens. The nearby courtyards and home supplies stay fixed. |
| Ruin density (`ruin-density`) | 0–80 | 40 | Higher values make missing and merged blocks more likely. Even at zero, blocks can flood to preserve the water share. |

## How the city is built

The [generator](../../src/map/generator/generators/SunkenQuarterGenerator.cpp)
reserves the plaza and paired starts. It cuts the rest of the grid recursively,
offsetting canal junctions and bridging the narrow lanes. Each home repeats the
same plan and the generator shuffles the starting positions. The surrounding
ruins and further gardens vary independently, so the full map has no exact
symmetry guarantee.

The validator checks the finished ground with eight-way movement across map
edges. Every colony must be able to walk to its own crops and rear quay and
exactly one rival. Swimmers must be able to reach the other colonies, every
neutral courtyard and the plaza. The [generator contracts](../../src/map/generator/MapGeneratorContracts.h)
repeat these checks after unattended growth.

Use `glob2 map study sunken-quarter --seed 101 --write-map --output-dir artifacts/quarter`
to generate a default example in a fresh output directory. Add
`--set width=9 --set height=8 --set teams=8` for a 512 × 256 city.
