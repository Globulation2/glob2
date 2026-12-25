# Rift Country

`rift-country` (numeric ID 71) is a volcanic rift zone: plates of land pulled
apart, with a different kind of seam along every border. Each kind passes
different traffic, so the map a walker sees, the map a swimmer sees, the map an
explorer sees and the map a tower sees are four different maps of the same
country.

## Play contract

| Seam | Terrain | Walkers | Swimmers | Fliers | Tower shots |
| --- | --- | --- | --- | --- | --- |
| Fissure | Chasm | no | no | no | blocked |
| Causeway | Chasm with one paved bridge | on the bridge only | no | no | blocked |
| Lava flow | Lava | no | no | yes, at a cost in health | pass |
| Basalt columns | Ridge rock | no | no | yes | pass |
| Fjord | Deep water | no | yes | yes | pass |
| Glacier | Glacier ice | yes, slowly, losing a little health | n/a | yes | pass |
| Open | none | yes | n/a | yes | pass |

Every home plate has exactly one seam of each of the first six kinds (open
borders exist only between neutral plates). So each colony has, from its first
minute:

- one bridge, the only fast way out on foot and the obvious place to defend;
- one blind fissure that nothing crosses and no explorer sees over, with cracks
  running on from it across the neutral country;
- one glacier, a second way out that is slow, cannot be built on and wears
  units a little (about one health point a tile);
- one fjord, which a colony that has learned to swim can raid across;
- one line of columns, which stops armies and nothing else: a tower beside it
  covers the far side;
- one lava flow, which explorers can cross once (an eight-tile flow costs
  roughly half an explorer's health) but cannot cross and return.

The chasm is the engine's void group: it blocks walking, flying and projectiles.
No other generator uses it as a barrier, which is what gives this map its
blind borders.

## Country

Plates are a hexagonal tiling whose corners are warped and whose tiles are read
through a three-scale wander (a long bow, a bend along each border and a short
fray), so borders curve and fray instead of running ruled. Seam widths breathe
between about two thirds and four thirds of their nominal width; columns and
fjords do not, the first to stay inside a tower's reach and the second so that
every fjord carries the same water per tile of border.
A quarter of the neutral seams are fissures, laid as cracks several edges long;
the rest are dealt by weight (glacier 3, columns 3, fjord 3, lava 2, open 3),
except that a seam meeting a corner of a home plate is never a neutral fjord
(it is left open instead), so no colony starts with a second fjord beside it.
After dealing, any plate that cannot be walked to is joined: a fissure gets a
bridge and any other seam freezes into a glacier. A home's six sides are never
changed.

Neutral plates are one of three kinds:

- **Spring country**: a pond in a fertile meadow, with a wheat side and a
  smaller copse side parted by two spokes of sinter (ash, where nothing grows),
  and on every third spring an orchard or a stone outcrop.
- **Heath**: plain grass with a tarn and a wood beside it.
- **Ash field**: barren volcanic ash, buildable, with a green hollow round a
  stone outcrop.

The plate across each home's causeway is always spring country and the plate
across its glacier always a heath, so what a colony walks to first is the same
kind of ground for every colony.

The seams furnish the land beside them: two wheat banks on each shore of a
fjord, two birch stands along each edge of a glacier, stone beside lava and
under the columns. Deep water waters its shores strongly, so fjord banks grow
into long fields over a game; they are the map's main renewable food and lie on
contested borders by construction.

A short border can disappear under the wider seams that end beside it. A seam
*shows* when it meets open land of both its plates along one connected stretch
that is not pinched against a fissure (whose void spreads a tile into whatever
it touches). Only a seam that shows promises its crossing; a seam that does not
show still has to stop what its kind stops. Every side of a home must show, or
the layout is retried and then refused. Before this rule about one random
request in 200 was refused for a crossing that no player could have seen; with
it, 4,000 random requests produced no refusal other than the two documented
ones (map too small, too many colonies).

Crops block walking, and where a plate narrows a copse or an orchard can plug
the only way through. After every deposit is placed, any colony that cannot
walk to the first has the shortest way to it cleared of deposits, two tiles
wide.

## Homes

Homes and seams are dealt 24 times and the deal is kept in which every colony's
walk to its rivals, plate to plate over the seams that can be walked, is most
alike. A single farthest-first deal left the mean walking distance from a
colony to its rivals differing by 36% between the colonies of a map; the kept
deal leaves 14% (60 maps, 256x256, four colonies). In rotation games the
colony nearest its rivals was the one eliminated first, and that relation
disappeared with the even deal.

How fast crops regrow round a colony is set almost entirely by how much fjord
lies within about 28 tiles of it (correlation 0.97 over 160 homes; a pond's
ordinary water barely counts). So every home takes the site on its plate that
has as much fjord in reach as the poorest home's best site has, and of those
the one nearest the shore, with its back to the water: the swarm on the shore
side, its own spring behind. A home whose regrowth still falls more than a
tenth short of the best home's is given up to three *tarns*, pools of deep
water on its own plate outside its garden, each sized to the shortfall. The
spread in regrowth between the homes of a map fell from 0.91 of the mean to
0.26 (40 maps). The cost is that homes are levelled to the poorest: the mean
fell by about a third, and richer plates keep their extra shore farther from
the swarm.

The spring has a meadow with wheat on one side and wood on the other of two
sinter spokes, and two stone tiles beyond the pond. The home's 56 wheat tiles
start on the meadow's wheat side nearest to where the swarm settled, and its 20
wood tiles on the nearest open ground that is not the wheat side, so every
colony's first walks are two or three tiles (they ranged from 2 to 6 for wheat
and 4 to 11 for wood when both were planted at fixed points round the spring).
The first wheat bank of the home's fjord is planted on the shore nearest the
home. These amounts are fixed; the amount controls scale the country, not the
homes.

The first play tests placed homes at the roomiest point of their plate. Colonies
that happened to start near their fjord peaked three to five times larger than
colonies that started across the plate from it; placing homes beside their
fjord cut that ratio from about 3.5 to about 1.7, and the equal-water siting
above replaced it.

### Start fairness

Measured by seat rotation: the same map is played once per rotation with the
same AI (Nicowar) in every seat, 60,000 ticks, standings by final win
probability, and the spread between a map's starts is compared with the spread
the same results give when shuffled within each game.

| Map | Maps × rotations | Spread / chance | p |
| --- | --- | --- | --- |
| Symmetric Arena | 16 × 4 | 0.94 | 0.74 |
| Hedgerow Country | 16 × 4 | 1.05 | 0.29 |
| Rift Country | 24 × 4 | 1.37 | < 0.001 |
| Hidden Oasis | 16 × 4 | 1.40 | < 0.001 |
| Even Ground | 16 × 4 | 1.46 | < 0.001 |

Rift Country's starts are not equal, and sit with the other asymmetric maps
whose games are decisive (about one elimination per game). After the changes
above no measured property of a start (distance to wheat, wood, rivals or the
nearest spring, land, regrowth, growth potential within 24, 48 and 96 steps)
correlates with how it fares beyond about 0.15, so what remains was not traced
to a cause. Cortex on eight of the same maps gave 1.50 times chance, and the
starts it favoured were mostly not the ones Nicowar favoured (correlation
0.19), so most of the spread is how an AI plays a position rather than a
property of the position.

Other shapes, same method:

| Setup | Maps × rotations | Spread / chance | p |
| --- | --- | --- | --- |
| Rift Country, 256×256, 2 colonies | 12 × 2 | 1.06 | 0.38 |
| Rift Country, 256×256, 8 colonies | 5 × 8 | 1.91 | < 0.001 |
| Rift Country, 512×512, 8 colonies | 3 × 8 | 1.80 | < 0.001 |
| Hedgerow Country, 256×256, 8 colonies | 4 × 8 | 1.09 | 0.17 |
| Even Ground, 256×256, 8 colonies | 4 × 8 | 2.18 | < 0.001 |

With eight colonies the start matters more, as it does on Even Ground; the
colonies farther from their rivals do better (correlation 0.36 over 40
starts). Two colonies on a 256×256 map rarely finish each other in 60,000
ticks (3 eliminations in 24 games).

Growth potential within 24 steps of a swarm is 55 to 125 full-fertility tiles
(three maps), against 15 to 24 on Hedgerow Country.

Two earlier economies failed and are recorded here so they are not tried again:

- A 12-tile kit beside a small pond starved every AI (about 25 wheat harvested
  and a peak of 8 units in 30,000 ticks).
- A meadow sealed in an ash rim kept wheat and wood apart but capped the
  harvest at about 250 wheat and a peak of about 25 units, and left the rest of
  the map bare.

## Controls

| Control | Range | Default | Effect |
| --- | --- | --- | --- |
| Plate size | 48–80, step 16 | 64 | Pitch of the plates. Shrinks automatically until every colony has three plates; the steps are the ones that change the plate count on a 256-tile map. |
| Glacier width | 8–32 | 20 | Width of glacier tongues at the reference plate size. |
| Home size | 12–22, step 2 | 18 | Radius of a home; limited by the most cramped home plate, and equal for all colonies. |
| Wheat, wood, stone, algae, fruit amount | percent | 100 | Scale the neutral country's deposits. |

Seam widths other than the glacier's are fixed at the reference plate size
(fissure 10, fjord 10, lava 8, columns about 5 after thickening) and scale down
on smaller plates. A fissure is wider than any unit's sight. Every blocking seam
is thickened by one tile after the wander so that it never parts, taking ice and
water as well as open land: a column seam that ended against a glacier could
otherwise thin to one tile, which units walk through.

## Envelope

The shorter side must be at least 256 tiles. Every shape from 256×256 to
512×512 generates for 1 to 12 colonies on the three seeds of the shape sweep;
of 2,450 random requests on a large enough map, five were refused as too
crowded.

When homes are cramped, the layout is drawn again calmer before the request is
refused (`rift-country.calm`, 0 to 8). The first six steps straighten the seams
in three stages, two draws at each, and leave the plates irregular; the seventh
halves the plates' warp, and only the last falls back to regular hexagons. Of 60 256×256 maps with four colonies, three needed one step; with eight
colonies most need one to five and one in twelve reached the seventh, and none
of the 180 maps drawn with six to eight colonies fell back to hexagons. An earlier
two-step version drew more than half of the crowded maps as a regular
honeycomb.

On a crowded map the home's kit and its fjord's wheat bank can leave the swarm
too little room for a first base, so crops are cleared round any swarm with
fewer than 16 building sites within 24 steps, at the default amounts as well.

## Validation

`validateWorld` rebuilds the design and checks the finished map against it:

- every vertex has the designed terrain;
- for every seam, a flood over its two plates and that seam alone confirms what
  the table above promises (a fissure is not flown across, a fjord is swum, a
  causeway and a glacier are walked, lava and columns are not walked but are
  flown);
- every colony can walk to every other, and each start reaches food and wood.

The contracts in `MapGeneratorContracts.h` (`GLOB2_CONTRACTS=rift-country`)
cover the envelope, the six seam kinds round every home, growth with nobody
harvesting, and refusal of a world whose fissure was filled, glacier thawed or
bridge removed.

## Telemetry

`rift-country.seams.<kind>` (edge counts), `.seams.joins`, `.home.kinds` (bit
set per colony), `.home.shared-sides` (fallback: neighbouring homes share a side
of another kind), `.home.radius`, `.plates`, `.plate.pitch`, `.calm`,
`.springs`, `.orchards`, `.outcrops`, `.seam-patches`, and per colony
`.home.rival-walk` (steps to the nearest rival), `.home.land`,
`.home.fertility-before`, `.home.fertility` and `.home.tarns`.

## Known limits

- Play testing so far is AI games only (Nicowar and Cortex). In sixteen
  mirror games on an earlier build workers and warriors learned to swim in
  every game and towers fired in half of them, but swimming raids across a
  fjord and explorer losses over lava could not be told apart from other
  fights and deaths in the counters, and no human has played the map.
- Starts are not equal (see Start fairness), more so with eight colonies; the
  cause of what remains is not known.
- Play tests cover 256×256 with 2, 4 and 8 colonies and 512×512 with 8; other
  shapes generate and validate but have not been played.
- Glacier wear is small; a glacier is mainly a slow, unbuildable door.
