# The Hungry Marches

`hungry-marches` (numeric ID 69, revision 4) is a landscape for fighting over food.
Each colony starts on dry ground with a finite wheat reserve. Renewable wheat grows
only on the banks of a shared fen in the middle of the map and in outlying meadows
beyond the homes. Nobody owns either.

## Playing the map

Build an inn and establish shared harvesting before exhausting the opening
reserve. Defending the main swarm does not defend its food. Keep workers and
forward inns supplied, scout the alternative fields, and threaten an opponent's
harvest when their army commits elsewhere.

- **The fen.** Meres joined by winding channels, with crop banks between a muddy
  shore and a heath rim. Boardwalk fords cross the water and the crops; a channel
  has one ford where it shows between two meres. With six or more colonies the
  fen reaches out in arms and the homes sit in the dry bays between them.
- **Outer districts** lie between neighbouring homes and are each colony's two
  nearest harvests. Each keeps renewable timber on the bank beyond its second
  ford. Interior districts are all grain.
- **Outlying meadows** lie beyond the home ring, each about equally far from two
  homes, and are dealt so that the pair of homes with fewest gets the next one.
  Near meadows are a worker's haul. Far meadows, on maps with the room, are a
  little larger and want a forward inn: the round trip is most of what a fed
  worker can walk. A road runs to each meadow from both of its nearest homes.
- **The outer country** is dry: scrub woods that do not grow back, winding rock
  ridges, some with a knot of stone at the foot (about three knots a colony over
  the whole map), and the roads. Every home has the same copse a short walk out
  besides its starting timber.

Roads and fords are paths: units walk them at one and a half times the speed, nothing grows on
them, and they can be built on. A ford can therefore be closed with a building.
Heath can be built on, so an inn can stand at the edge of a crop bank, where
revision 3's sand ring kept every building several tiles from the wheat. Mud
cannot be built on, and slows walkers.

Food is intended to be the defining shortage rather than an inability to
construct anything. Forward settlements and fortifications are allowed; there
are no ownership rules or scripted restrictions on buildings.

The generator targets free-for-all games with varied colony counts. Allied games
use ordinary alliance rules without special team placement or fixed roles. The
terrain is irregular, with comparable opportunities checked by actual walking
access; it does not promise exact symmetry or equal win rates.

## Controls

| Control | Meaning |
| --- | --- |
| Opening ration | Number of finite, dry wheat deposits per colony; normal engine deposit stock applies. |
| Central concentration | Shifts productive bank geometry toward the interior and away from outer districts. |
| Wheat amount | Initial planting density in shared fields, with a seed in every productive grain component. Does not add private renewable wheat or change eventual bank capacity. |
| Wood amount | Starter timber, the home copse, renewable timber planting and dry scrub density. |
| Stone amount | Nearby quarry size and the stone faces at ridges, retaining the basic starting guarantee. |
| Algae amount | Algae seeded in suitable shared shallows. |
| Outlying meadows | How many meadows are asked for beyond the home ring; 0% leaves only the fen. |

The opening ration ranges from 20 to 100 deposits (default 50), central
concentration from 50 to 80 (default 65), and the amounts from 0% to 200%.
Zero resource settings retain essential starter supplies and grain seeds.

At 100% the map asks for one meadow per 16,384 tiles (four on 256x256, sixteen
on 512x512), at most three per colony. It places as many as have a site that two
homes can share, a sound walk for both and room for a useful harvest; the rest
are not placed, and the map is not refused for them. 256x256 maps hold what
they ask for at 100%. 512x512 maps with few colonies do not: about 7 of 12 with
four colonies and 2 of 6 in a duel, because sites must be near-equidistant from
two homes. The `hungry-marches.meadows-short` telemetry records the shortfall. Maps whose longer side is 128 have none.

Supported sides are 128, 256 and 512 tiles, including rectangles. Games support
2-16 colonies, limited to four when either side is 128, and 1-8 starting workers.
Counts above twelve require 512x512. Larger worlds keep the fen's food journeys
bounded rather than scaling them with map width, and fill the room with meadows.
A duel keeps a compact front even on the largest maps, because each home must
reach two outer districts within 64 steps. Unsupported crowded combinations fail
with a request diagnostic rather than silently removing the food-access contract.

## Construction and invariants

The design is reconstructed from named seed streams. Every shore and channel is
bent by one smooth field and frayed by another; the home ring is a seed-drawn
ellipse with each home a little nearer or farther; district sizes, ford positions
and leans, the bow of the interior chain, which outer districts drain to it, and
every meadow's size and shape are drawn per seed.

Terrain is drawn by rule and painted last, one look per rule group:

| Ground | Rule group | Look |
| --- | --- | --- |
| Rim round every crop bank | Barren | Heath |
| Fords over water | Paths | Boardwalk |
| Fords across dry ground, and roads | Paths | Road |
| Shore between open water and grain, and bars along channels | Rough | Mud |
| Ridges | Ridges | Ridge rock |

There is no sand and no beach. Whole grass components determine timber versus
grain banks, so trees cannot grow into wheat. The heath rim is checked on the
final rasterized map, not only in the sketch. A bank within 22 tiles of a home
is left as open grass outside the rim, so no field reaches a dooryard.

The fen's renewable food is held at revision 3's. Bare banks and boardwalk fords
no longer hold growth back as beaches and sand fords did, which alone raised it
by 30 to 90%. The muddy shore takes the wettest ground out of cultivation (timber
banks keep their shore), and districts are sized by colony count, to bring the
summed growth potential of the fen's districts back near revision 3's: within
about 6% on 256x256 with two, four or eight colonies and on 512x512 with four or
eight, and above it with three colonies on 256x256 (21%), on 128x128 (13% with
four) and with sixteen on 512x512 (17%); ten seeds each. A district between two
homes that would hold far more than its neighbours is given a wider shore and a
poor one a narrower, so that no start sits beside a runaway harvest or a token
one: over forty seeds the poorest such district on a map holds 0.63 of the
richest on average, against 0.58 on revision 3. Meadows are extra: about a third more food on
256x256 with four colonies, a fifth with eight, and more on roomy 512x512 maps
where the far meadows are.

Every private wheat deposit has zero growth probability under the engine's
actual fertility calculation. No ambient wheat placement, emergency pond repair
or no-growth flags are used. The final validator checks the requested private
ration, crop containment, timber separation, construction room and connected
colonies, including after banks fill with crops. Each colony needs two outer
food alternatives within 64 walking steps, each with at least 24 fertile grain
tiles and three units of summed growth potential. Every productive district must
be accessible to two colonies: within 96 steps for the fen, 160 for a near
meadow and 190 for a far one. The two arrivals may differ by at most 40 steps
(12 when the nearest is under eight); for a meadow the allowance grows by a
quarter of the nearer colony's walk. Meadows are sited on the bare sketch to
tighter bounds (25 steps less, a gap of 24), measured to the grain itself and
proved twice, with scrub on all the ground it may take and with none, so home
kits and the wood setting do not break the promise. The
access checks cover initial wheat and mature banks. These bounds do not promise
simultaneous arrival or equal win rates.

Duel fields follow the actual homes' perpendicular bisector, which bends. With
more colonies, outer fields lie between neighbouring homes, with their grain
banks facing both approaches. Three-colony games use one central district to
avoid swallowing the outer alternatives. Crowded layouts move their outer fields
inward to preserve usable banks and dry starting supplies. Home-ring radii are
capped at 116 tiles to retain room for shoreline detours within the central
walking budget. Ridges stand only outside the home ring, and one that would seal
ground off is opened. Roads keep clear of other colonies' dooryards.

## Verification

The source definition and its request/world validators define accepted settings and
finished-map guarantees. Run the focused `MapGeneratorDefaults` contracts and the
sim-diff map fingerprints, inspect small/large rectangles and resource extremes, then
check populated games with complete seat rotations. See [generator verification](verification.md)
for commands, revisions, save/replay checks and evidence requirements.

## Implementation source

[HungryMarchesGenerator.cpp](../../src/map/generator/generators/HungryMarchesGenerator.cpp) owns this landscape's construction, controls and validation.
See the [catalog](catalog.md) for its stable command and legacy IDs.

Related: [map generators](README.md).
