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
through a two-scale wander, so borders bend and fray instead of running ruled.
A quarter of the neutral seams are fissures, laid as cracks several edges long;
the rest are dealt by weight (glacier 3, columns 3, fjord 3, lava 2, open 3).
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
*shows* when it meets open land of both its plates. Only a seam that shows
promises its crossing; a seam that does not show still has to stop what its
kind stops. Every side of a home must show, or the layout is retried and then
refused. Before this rule about one random request in 200 was refused for a
crossing that no player could have seen; with it, 4,000 random requests
produced no refusal other than the two documented ones (map too small, too many
colonies).

## Homes

Every home stands as close to its own fjord as a home of its size allows, with
its back to the water: the swarm on the shore side, its own spring behind. The
spring has a meadow with 56 wheat tiles and 20 wood tiles either side of the
sinter spokes and two stone tiles beyond the pond; the first wheat bank of the
home's fjord is planted on the shore nearest the home. These amounts are fixed;
the amount controls scale the country, not the homes.

The first play tests placed homes at the roomiest point of their plate. Colonies
that happened to start near their fjord peaked three to five times larger than
colonies that started across the plate from it. Placing every home beside its
fjord cut the best-to-worst peak ratio within a game from about 3.5 to about
1.7 over sixteen games (four seeds, four AIs, 30,000 ticks), and raised the
weakest colony from 26 to 63 units.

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
is thickened by one tile after the wander so that it never parts.

## Envelope

The shorter side must be at least 256 tiles. Every shape from 256×256 to
512×512 generates for 1 to 12 colonies, except that 12 colonies on 256×512 are
refused on most seeds, because neighbouring homes cannot each keep a walkable
side. When homes are cramped, the layout is drawn again with less warp
(`rift-country.calm` 1 or 2) before the request is refused.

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
`.springs`, `.orchards`, `.outcrops`, `.seam-patches`.

## Known limits

- Play testing so far is AI mirror games at 256×256 with four colonies. The
  seam mechanics (swimming raids, tower fire over columns, explorer losses over
  lava) are validated geometrically but have not been measured in play, and no
  human has played the map.
- The best start in a game still peaks about 1.7 times the worst.
- Glacier wear is small; a glacier is mainly a slow, unbuildable door.
