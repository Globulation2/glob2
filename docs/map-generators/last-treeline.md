# The Last Treeline

`last-treeline` (numeric ID 70) is a retreating lake basin whose surviving
woodland is the contested construction resource. Dry outer settlements feed themselves;
a broken wooded shoreline supplies continued building. The open lakebed and outer
plain offer alternate approaches, so losing one gathering front leaves another.

The design uses normal game rules. Wood needs nearby pure water and a favourable
mirrored sand probe to grow, spreads into adjacent grass, and disappears when
harvested. Clearing an isolated grove completely therefore destroys its renewal.
There are no protected seed trees, invisible growth restrictions, or extra resources.

## Geography and opening

One remnant lake lies in a wide bed of cracked clay, with dark mud on the exposed
shore. The lake has drawn back farthest in front of each town and holds out in arms
between them; how far it has retreated differs from town to town and the basin is
oval by seed. Clay shoals reach into the water from the shore; on a large lake some
join into a crossing, on a small one there are none.

Colonies stand evenly round the old shoreline, each on a paved square. One grove
stands at the tip of each arm, between each neighbouring pair of colonies, so every
colony has two groves and shares each with a neighbour. Tracks run from each town to
the near end of both. One of three grove forms is drawn per map: a plain bank, a bank
with a backwater behind it, or two lobes.

**Wood is the only bounded resource.** A grove is sealed by water, mud and clay, none
of which a tree can spread onto, so it never joins another grove or reaches the towns.
Each grove begins with at least 40 trees, seeded at both ends. Richer groves lose their
ends to the shore until every grove on the map has about the same growth potential,
and a bank too thin to keep a wood alive takes the damp mud behind it. Each home also
has 48 finite trees on a dry shelf no water reaches, in the same place in every
home's frame: of four places, the one where the worst-off town has most dry ground. Those are an opening budget in
harvests, not stock multiples: wood is nongranular, so collecting it clears the tile.
No timber is planted anywhere else.

**Wheat is plentiful and free.** Each home has a pond on one shoulder with wheat on
the open grass round it, and every pond in the outer country carries grain. No ring or
sealed plot holds any of it in; it spreads over whatever watered grass it reaches. The
paved square and the tracks keep the town and both grove approaches open once it has.
Every town opens with the same number of wheat tiles within a dozen steps (56 where
the ground allows, otherwise what the worst-off town has), all on its own side of the
ring. The home quarry lies behind the town beside the copse and the fruit stands apart
from it, since fruit never runs out and would wall the stone in.

The lakebed in front of the towns is clay: buildable, so an outpost or towers can
stand on the approach to a grove, but nothing grows on it. Mud lies along the water
and behind every grove, where clay would hold the trees' growth back as sand does: it
is slow, unbuildable and bare, and keeps a grove's gathering edges clear. The tracks
cross it to the trees. Where there is room beyond the old shore, the country has small
ponds with grain, clay terraces at least 22 tiles from water, and broken rock
strandlines with stone at their feet. A 128-tile map has no outer country: the ring
fills it, each home has a smaller round pond, and home stone is the only stone.

The generator accepts 128, 256 and 512 tile sides, including rectangles, with two to
four colonies on a 128 short side, up to eight on 256 and up to twelve on 512. The
ring is sized by how far apart neighbours can stand and still contest a grove, so a
large map with few colonies is a small basin in a wide outer country of food and
stone. Starting sites are randomly dealt to colony indices. Starts are equal by
construction and by validated walking bands, not by symmetry: every colony reaches
two grove fronts within 72 steps (84 on maps wider than 256), first access differs by
at most 24 steps across colonies, and no colony's pair of groves has more than 1.35
times another's growth potential (the worst measured is 1.28). Alliances are a lobby choice; the generator does
not group allied starts.

## Controls

- **Woodland depth:** 12, 14 (default) or 16 tiles from the water to the back of a
  grove, capped where the bed is narrow. A deeper grove holds more trees and takes
  longer to clear.
- **Lake level:** Low, Medium (default) or High. A lower lake leaves a wider bed (32,
  28 or 24 tiles where the ring has room, three tiles a step on a small ring) and a
  longer walk across it.
- **Wood amount:** scales each grove's opening trees above the 40 it always has. The
  48 finite home trees are unscaled. This is opening stock only: a grove left alone
  grows to fill its ground, so woodland depth is the lasting lever on wood.
- **Wheat amount:** scales home wheat above the 96 tiles each home always has (256 at
  the default) and the grain round the outer ponds.
- **Stone amount:** each home keeps four quarry tiles, plus scaled deposits at home
  and along the strandlines.
- **Fruit amount:** scales home fruit, with no guaranteed minimum.
- **Algae amount:** scales algae in the lake and ponds, with no guaranteed minimum.

Resource amounts use the standard 0–300%, 25-point-step controls, default 100%.
The amount controls do not change the terrain or how fast a tree grows.

## Verification

The source definition and its request/world validators define accepted settings and
finished-map guarantees. Run the focused `MapGeneratorDefaults` contracts and the
sim-diff map fingerprints, inspect small/large rectangles and resource extremes, then
check populated games with complete seat rotations. See [generator verification](verification.md)
for commands, revisions, save/replay checks and evidence requirements.

## Implementation source

[LastTreelineGenerator.cpp](../../src/map/generator/generators/LastTreelineGenerator.cpp) owns this landscape's construction, controls and validation.
See the [catalog](catalog.md) for its stable command and legacy IDs.

Related: [map generators](README.md).
