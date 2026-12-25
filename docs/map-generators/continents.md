# Continents

A real part of the world from [the world atlas](world-atlas.md): one of the six continents (North
America, South America, Africa, Europe, Asia, Oceania) or one of ten famous corners of them (the
Mediterranean, the British Isles, Scandinavia, Iberia, the Middle East, Japan, the Malay
Archipelago, New Zealand, India, Mexico and Central America), chosen by `continent` (labelled
Region; Random by default, drawing among all sixteen on a map at least 256 tiles on its shorter side
and among the continents on a smaller one, where the sub-regions, mostly sea, have no room),
floating in an ocean that wraps round the torus, with the geography a player knows and the ground it
is really made of. The Sahara is dunes and bare rock with the Nile a ribbon of loam through it; the
Outback is desert inside a green rim; Siberia is taiga under tundra; ice lies on the high Arctic and
the great ranges; the Amazon and the Congo are forest; the Great Lakes, Victoria and Baikal are
lakes with deep middles; the ocean is deep beyond the shelf; and the Himalayas, the Andes, the
Rockies and the Alps are walls of rock with a few passes. A toy rather than a tournament map: the
geography is fixed, no two colonies get the same ground, and fairness is measured after the fact
(the fitted model, the lobby's best of several rolls) rather than proved by symmetry. What it
promises is that every colony can start (water in reach, a starter kit, room to build, a way to
every rival: a walk, or on an archipelago a swim) and that the continent looks like itself.

- **The fit.** The region is fitted inside a sea margin (a 32nd of the shorter side, at least 3
  tiles: 4 on a 128 map, 8 on a 256, 16 on a 512), centred, turned a quarter turn when that fits a
  rectangle larger (`orientation`: Turn to fit, or Upright), and resampled to the map's vertices
  (`Raster`): the kind of land by majority, height by the mean of the land cells, ruggedness
  halfway between the mean and the most rugged cell (a crest survives shrinking), a river by its
  greatest rank. The margin is the torus's seam, so a continent never meets itself across the
  wrap. The rest of a rectangle is sea; round islets in it (`islets`, off by default) are invented
  for whoever wants swimming prizes, not drawn from the atlas.
- **The coast.** Land narrower than three tiles, specks of sea and islets under twelve tiles go
  (`cleanLandmass`); a filled pool takes the land round it.
- **The ground.** Every kind of land becomes one terrain per rule (the mechanics sketch), and at
  the end every vertex is given the artwork of its kind of land (`composeLooks`), which never
  changes a rule:

  | Land | Rule | Looks |
  | --- | --- | --- |
  | Ocean, lake | water; deep water four vertices from land wherever the atlas says the sea has left the shelf, and in a lake's middle | dark water over the abyss |
  | Plain, forest, taiga, rainforest, savanna, steppe | grass | lush, moor, dry and steppe grass |
  | Cropland | grass, a third of it loam in patches | loam |
  | Shrubland | grass, a third of it bare earth in patches | dry grass, laterite |
  | Sand desert | sand: walkable, unbuildable, grows nothing | dune sand, wind-blown dunes |
  | Rock desert | barren ground: buildable, grows nothing | weathered sandstone, laterite, shale high up |
  | Salt flat | rough ground: slow, nothing stands on it | hardpan |
  | Wetland | rough ground and loam, half and half in patches | mudflat, moss |
  | Tundra | barren ground with pockets of grass | tundra, arctic tundra, moor grass |
  | Ice | ice: slow, and it wears down whoever crosses | deep snow, wind-swept snow, glacier ice |

  Patches come from one noise field of period 12, so a border between two kinds of land is the
  atlas's and a mixture inside one is the map's own.
- **Ranges.** (`mountains`, on.) A crest is ground rugged in the atlas's sixth band and up (1200 m
  between ridge and valley floor), or in the fifth at 2000 m and higher: a plateau, however high,
  is not, so Tibet is crossed and the Himalayas are not. `wallRanges` (`Relief`) keeps the crests
  at least three tiles thick, joins diagonal contacts, and wherever ground of at least an 800th of
  the map (and 40 tiles) would be closed off cuts a pass five tiles wide through the lowest saddle
  it can find, paved as a trail; smaller pockets join the range. The walls are cliffs (granite
  tors; sandstone benches in desert; glacier and icefall from 4000 m). Foothills (the fifth
  ruggedness band above 500 m) are half scree by the noise field, slow and unbuildable, and the
  range's stone stands on the rest. A river keeps its own tiles and one either side through a
  range: a gorge is not a wall. With `mountains` off a crest is foothills.
- **Rivers.** (`rivers`, on.) Rivers by the continent's size on the map (its longer side in tiles):
  none under 160 (a river's scar is three tiles wide whatever the map's size, and on a 128 map the
  scars would take more land than the lakes do), the atlas's ranks 1 and 2 from 160 (the Amazon,
  the Nile, the Mississippi, the Yangtze and their kind), rank 3 as well from 400, where rank 1 is
  two tiles of water wide. A river is a line of pure water bridged at every diagonal step, with a
  sand ford wherever a noise field of period 24 peaks along it within 12 tiles. Where a river of
  rank 1 or 2 crosses desert its banks are loam two or three vertices from the water: crop land
  that waters itself, and the only crop land for days.
- **Volcanoes.** On a continent at least 200 tiles across the atlas's landmark volcanoes are a core
  of lava in an apron of ash (barren ground): Etna, Fuji, Kilimanjaro and their kind. Lone termite
  mounds on the savanna and hoodoos in the rock desert are single vertices of ridge rock, which
  block nothing.
- **Sites.** Candidates are squares of pure grass or pure loam on the mainland (the largest walkable
  piece, with rivers counted walkable since they are forded and islets excluded), 4 tiles out on
  every side (a 9x9 square, enough for a swarm and its clearing), at least 6 tiles from any river (a
  colony inside a river loop is boxed in whatever the ground count says), and of those the better
  half by the fertile farmable grass within 10 tiles (`windowCount` over the grass where
  `cropGrowthField` gives a crop a chance) when that leaves two per colony, so nobody starts in a
  range or on a cramped cape while the plains stand empty. Both spreads are made, and the fertile
  half is kept only while it spreads the colonies at least 70% as far apart as every square would:
  on a continent that is mostly desert the fertile squares lie in one basin. `farthestSites` spreads
  the colonies by walking distance, preferring at each pick a site with 900 walkable tiles within 24
  steps (its catchment on the bare sketch); the room relaxes to 3 and then 2 while the closest pair
  is under 12 steps, and a spread whose squares would overlap fails the request. Territories grow
  from each colony's square (`growTerritories`, equal area, wandering borders); each site walks to
  the middle of its territory for up to two rounds, a round undone when it brings the closest pair
  under 70% of the spread's spacing; then the sites are dealt at random.
- **Oases.** A site whose ground could not regrow its crops (mean growth chance over the 21x21
  square round it under 2500 of 65536, measured on the beached sketch with `cropGrowthField`) gets a
  pond of 32 water corners (about 20 pure tiles, which waters a 30-tile square) dug 6 to 11 steps
  away on its own ground (`digPond`), and up to two more, each two steps farther out, while it stays
  under the floor. The floor scales with `oases` (0-200, 100); at 0 the geography stands and a dry
  colony starts on its finite kit. The floor comes from the first playtest: colonies starting under
  about 2000 stalled once their kit was cut, colonies above 2500 grew.
- **Furnishing.** Each kind of land is a region furnished with its kit (`furnishBiome`): plains
  `farmland`, cropland `cropland`, forest `woodland`, rainforest `rainforest`, taiga `taiga`,
  savanna and steppe `savanna`, shrubland `scrub`, wetland `marsh`, tundra `barrens`, foothills
  `highland`. Tropical savanna is the `savanna` kit with wider fields. Whatever kind of land a
  colony was dealt, the farmable ground within 14 tiles of its site is furnished as `farmland`: a
  start in the taiga or the scrub has fields to grow into. Sand, barren and rough ground and ice
  hold no deposits at all. Fields go where the water makes crops regrow, a dry reserve of finite
  crops on the rest, cover in patches from a noise field. Round every home two clearings: no ambient
  deposit at all within 5 tiles (an 11x11 square; on a fertile river bank the fields had filled the
  home square itself) and no cover within 8 (17x17, room to build before cutting). Every colony's
  kit (20 wheat, 16 wood, a quarry) is unscaled and goes in the inner clearing; islets, when asked
  for, carry a prize each (`stockIslands`); algae in the shallows.
- **Routes.** `openColonyRoutes` under a cost model (a clearable deposit 3, stone 6, water 10) with
  a lane three wide cuts a way through forest and scree or a ford where a colony cannot otherwise
  walk to the first; then the crop guarantee, then cramped starts reopened at non-default amounts,
  then the routes once more, since a top-up can land on the lane just cut.
- **Archipelagos.** The British Isles, Japan, the Malay Archipelago and New Zealand are islands, and
  a map of Japan with every colony on Honshu would not be Japan. There the colonies are spread over
  every island with a colony's catchment of ground (900 walkable tiles), the spreading counting the
  sea between islands as the swim it is; each colony's territory is its share of its own island; and
  the routes are opened only over a colony's own island, its rivers still forded, never as a ford
  across a strait. Colonies on different islands meet by swimming, as on the other island maps. The
  sub-regions are mostly sea, so they hold fewer colonies than a continent at the same map size and
  refuse sooner.
- **Checked, not assumed.** The design rebuilt from the request, the mainland off the map's seam,
  and every colony's walk from the first; on an archipelago, every colony reached from the first by
  walking and swimming.

## Playtest focus

Geography changes when neighboring colonies make contact. Resource and building-room
scores do not capture every vulnerable start: compare complete seat rotations and
inspect first contact alongside local fertility and expansion. Recheck small maps,
rectangles, each continent shape and control extremes; request acceptance is defined
by the current validators, not a historical successful sweep.

## Implementation source

[ContinentsGenerator.cpp](../../src/map/generator/generators/ContinentsGenerator.cpp) owns this landscape's construction, controls and validation.
See the [catalog](catalog.md) for its stable command and legacy IDs.

Related: [map generators](README.md).
