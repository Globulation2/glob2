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
| Causeway | Chasm with one paved bridge | over the bridge only | no | over the bridge only | over the bridge only |
| Lava flow | Lava | no | no | yes, at a cost in health | pass |
| Basalt columns | Ridge rock | no | no | yes | pass |
| Fjord | Deep water | no | yes | yes | pass |
| Glacier | Glacier ice | yes, slowly, losing a little health | n/a | yes | pass |
| Open | none | yes | n/a | yes | pass |

Every home plate has one seam of each of the first six kinds (open borders
exist only between neutral plates), unless two homes are neighbours and one has
to take the other's side as it is; `rift-country.home.shared-sides` records
that. So each colony has, from its first minute:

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
bridge and any other seam freezes into a glacier (`rift-country.seams.joins`).
A home's six sides are never changed.

Neutral plates are one of three kinds:

- **Spring country**: a pond in a fertile meadow, with a wheat side and a
  smaller copse side parted by two spokes of sinter (ash, where nothing grows).
  Beyond the meadow one spring in three has an orchard and another a stone
  outcrop.
- **Heath**: plain grass with a tarn and a wood beside it.
- **Ash field**: barren volcanic ash, buildable, with a green hollow round a
  stone outcrop.

The plate across each home's causeway is spring country and the plate across
its glacier a heath, so what a colony walks to first is the same kind of ground
for every colony. Two things break that: a plate too small for a spring becomes
a heath (`rift-country.promise.heath`), and a plate that is another colony's
home stays a home.

The seams furnish the land beside them: two wheat banks on each shore of a
fjord, two birch stands along each edge of a glacier, stone beside lava and on
one side of the columns. Deep water waters its shores strongly, so fjord banks
grow into long fields over a game; they are the map's main renewable food and
lie on contested borders by construction.

A short border can disappear under the wider seams that end beside it. A seam
*shows* when it meets open land of both its plates along one connected stretch
that is not pinched against a fissure, whose rim nothing crosses. Only a seam
that shows promises its crossing; a seam that does not show
(`rift-country.seams.hidden`) still has to stop what its kind stops. Every side
of a home must show, or the layout is drawn again calmer.

Crops block walking, and where a plate narrows a copse or an orchard can plug
the only way through. After every deposit is placed, any colony that cannot
walk to the first has the shortest way to it cleared of deposits, two tiles
wide.

## Homes

Homes and seams are dealt 24 times and the deal is kept in which every colony's
walk to its rivals, plate to plate over the seams that can be walked, is most
alike. A single farthest-first deal left the mean walking distance from a
colony to its rivals differing by 36% between the colonies of a map; the kept
deal leaves 14% (60 maps, 256×256, four colonies). In rotation games the
colony nearest its rivals was the one eliminated first, and that relation
disappeared with the even deal.

How fast crops regrow round a colony is set almost entirely by how much fjord
lies within about 28 tiles of it (correlation 0.97 over 160 homes; a pond's
ordinary water barely counts). So every home takes the site on its plate that
has as much fjord in reach as the poorest home's best site has
(`rift-country.home.fjord-share`), and of those the one nearest its own
fjord's shore, with its back to the water: the swarm on the shore side, its own
spring behind. A home without a fjord stands where its plate is roomiest.

A home whose regrowth still falls more than a tenth short of the best home's is
given up to three *tarns*, pools of deep water on its own plate outside its
garden, each sized to the shortfall, where the plate has room for one. A home
that stays short is recorded as `rift-country.home.dry`. Over 40 maps the
spread in regrowth between the homes of a map is 0.63 of the mean before the
tarns and 0.25 after; with homes at the roomiest point of their plate and no
tarns it was 0.91. The cost is that homes are levelled to the poorest: richer
plates keep their extra shore farther from the swarm.

The spring has a meadow with wheat on one side and wood on the other of two
sinter spokes, and two stone tiles beyond the pond. The home's 56 wheat tiles
start on the meadow's wheat side nearest to where the swarm settled, and its 20
wood tiles on the nearest open ground that is not the wheat side, so every
colony's first walks are two or three tiles. The first wheat bank of the home's
fjord is planted on the shore nearest the home. These amounts are fixed; the
amount controls scale the country, not the homes.

Two earlier economies failed and are recorded here so they are not tried again:

- A 12-tile kit beside a small pond starved every AI (about 25 wheat harvested
  and a peak of 8 units in 30,000 ticks).
- A meadow sealed in an ash rim kept wheat and wood apart but capped the
  harvest at about 250 wheat and a peak of about 25 units, and left the rest of
  the map bare.

### Start fairness

Starts are not equal. Measured by seat rotation (the same map played once per
rotation with the same AI in every seat, 60,000 ticks, standings by final win
probability), the spread between a map's starts is this many times what the
same results give when shuffled within each game:

| Setup | Rift Country | Hedgerow Country | Even Ground |
| --- | --- | --- | --- |
| 256×256, 4 colonies, Nicowar | 1.47 | 1.05 | 1.46 |
| 256×256, 8 colonies, Nicowar | 1.91 | 1.09 | 2.18 |
| 256×256, 2 colonies, Nicowar | 1.06 | | |
| 512×512, 8 colonies, Nicowar | 1.80 | | |
| 256×256, 4 colonies, Cortex | 1.50 | | |

Rift Country sits with the other asymmetric maps whose games are decisive
(a little over one elimination per game at four colonies). No measured property of a
start (distance to wheat, wood, rivals or the nearest spring, land, regrowth,
growth potential within 24, 48 and 96 steps) correlates with how it fares
beyond about 0.15 at four colonies, and the starts Cortex favoured were mostly
not the ones Nicowar favoured on the same maps (correlation 0.19), so most of
the spread is how an AI plays a position rather than a property of the
position. With eight colonies the colonies farther from their rivals do better
(correlation 0.36 over 40 starts).

Growth potential within 24 steps of a swarm is 55 to 125 full-fertility tiles,
against 15 to 24 on Hedgerow Country.

## Controls

| Control | Range | Default | Effect |
| --- | --- | --- | --- |
| Plate size | 48–80, step 16 | 64 | Pitch of the plates. Shrinks automatically until every colony has three plates; the steps are the ones that change the plate count on a 256-tile map. |
| Glacier width | 8–32, step 2 | 20 | Width of glacier tongues at the reference plate size. |
| Home size | 12–22, step 2 | 18 | Radius of a home; limited by the most cramped home plate, and equal for all colonies. |
| Wheat, wood, stone, algae, fruit amount | percent | 100 | Scale the neutral country's deposits. |

Seam widths other than the glacier's are fixed at the reference plate size of
64 (fissure 10, fjord 10, lava 8) and scale down on smaller plates; columns are
about 5 tiles at every size, so a level-1 tower on one verge reaches the other.
A fissure is wider than any unit's sight. Every blocking seam is thickened by
one tile after the wander so that it never parts, taking ice and water as well
as open land: a column seam that ended against a glacier could otherwise thin
to one tile, which units walk through. Where the wander pulls a blocking seam
short of its corner, the land of its two plates that touches round the end
joins the seam first.

Deposits at the default amounts, in tiles: a spring's wheat 44 and copse 16,
its orchard 8 or outcrop 6; a heath's wood 40; an ash field's stone 14; each
fjord bank 40 wheat, each glacier stand 28 wood, 9 stone beside lava and 12
beside columns.

## Envelope

The shorter side must be at least 256 tiles. Every shape from 256×256 to
512×512 generates for 1 to 12 colonies on the three seeds of the shape sweep,
and of about 2,450 random requests on a large enough map a handful are refused
as too crowded.

When homes are cramped, the layout is drawn again calmer before the request is
refused (`rift-country.calm`, 0 to 8). The first six steps straighten the seams
in three stages, two draws at each, and leave the plates irregular; the seventh
halves the plates' warp, and only the last falls back to regular hexagons. A
256×256 map with four colonies seldom needs a step; with eight colonies most
need one to five, about one in twelve reaches the seventh, and none of 180 maps
drawn with six to eight colonies fell back to hexagons.

On a crowded map the home's kit and its fjord's wheat bank can leave the swarm
too little room for a first base, so crops are cleared round any swarm with
fewer than 16 building sites within 24 steps, at the default amounts as well.

## Validation

`validateWorld` rebuilds the design and checks the finished map against it:

- every vertex has the designed terrain;
- for every seam, a flood over its two plates and that seam alone confirms what
  the table above promises (a fissure is not flown across, a fjord is swum, a
  causeway and a glacier are walked, lava and columns are not walked but are
  flown); what a seam stops is checked wherever it lies, what it lets across
  only where it shows;
- every colony can walk to every other, and each start reaches food within 24
  steps and wood within 32, with room for a first base.

The contracts in `MapGeneratorContracts.h` (`GLOB2_CONTRACTS=rift-country`)
cover the envelope, the six seam kinds round every home, growth with nobody
harvesting, and refusal of a world whose fissure was filled, glacier thawed or
bridge removed.

## Telemetry

All keys begin `rift-country.`.

| Key | Meaning |
| --- | --- |
| `calm` | Which calm step the layout was drawn at. |
| `plates`, `plate.pitch` | Plate count and the pitch the tiling ended at. |
| `seams.<kind>` | Edges of each kind (`open`, `glacier`, `fjord`, `columns`, `lava`, `fissure`, `causeway`). |
| `seams.joins` | Seams turned into glaciers or causeways to join the land. |
| `seams.hidden` | Seams that do not show. |
| `home.radius` | The garden radius every home got. |
| `home.kinds` (per colony) | Bit set of the seam kinds round the home: open 1, glacier 2, fjord 3, columns 4, lava 5, fissure 6, causeway 7. All six is 252. |
| `home.shared-sides` (fallback, per colony) | Neighbouring homes share a side of another kind. |
| `home.fjord-share` | Fjord tiles within 28 of the home site every colony was matched to. |
| `home.fertility-before`, `home.fertility`, `home.tarns` (per colony) | Mean crop regrowth round the home before and after tarns, and tarns dug. |
| `home.dry` (fallback, per colony) | The home is still more than a tenth short of the best watered. |
| `home.rival-walk` (per colony) | Walking steps to the nearest rival's home over land, ice and bridges. |
| `promise.heath` (fallback) | A plate over a causeway had no room for a spring. |
| `springs`, `orchards`, `outcrops`, `seam-patches` | Neutral springs, and deposits placed beyond them and along seams. |

## Known limits

- Play testing is AI games only (Nicowar and Cortex). Workers and warriors
  learned to swim and towers fired in mirror games on an early build, but
  swimming raids across a fjord and explorer losses over lava could not be told
  apart from other fights and deaths in the counters, and no human has played
  the map.
- Starts are not equal (see Start fairness), more so with eight colonies; the
  cause of what remains is not known.
- Play tests cover 256×256 with 2, 4 and 8 colonies and 512×512 with 8; other
  shapes generate and validate but have not been played.
- A causeway whose bridge the wander closed, or a join through a seam that does
  not show, is caught only by `validateWorld`, which refuses the map; neither
  appeared in 4,000 random requests.
- Glacier wear is small; a glacier is mainly a slow, unbuildable door.
