# The world atlas

Real geography, compiled into the client: four small rasters per region (kind of land, height,
ruggedness and water) that the Continents landscape (and any generator that wants real coasts,
lakes, deserts, ranges and biomes) fits onto a map. `src/map/generator/shared/WorldAtlasData.cpp`
and one `WorldAtlasData<Region>.cpp` per region are generated; nothing reads a file at run time,
so a map stays a function of the request and the seed on every platform.

## Sources and licences

| Source | What it supplies | Licence |
| --- | --- | --- |
| [Natural Earth](https://www.naturalearthdata.com/) 1:10m vector data, fetched as GeoJSON from the [nvkelso/natural-earth-vector](https://github.com/nvkelso/natural-earth-vector) mirror: `ne_10m_land`, `ne_10m_minor_islands`, `ne_10m_lakes`, `ne_10m_rivers_lake_centerlines_scale_rank`, `ne_10m_glaciated_areas`, `ne_10m_playas` | Coasts, lakes, rivers with their rank, glaciers and salt flats | Public domain |
| [ETOPO 2022](https://www.ncei.noaa.gov/products/etopo-global-relief-model), 60 arc-second surface elevation, NOAA National Centers for Environmental Information (doi:10.25921/fd45-gt74) | Elevation, ruggedness and sea depth | Public domain |
| Köppen-Geiger climate maps, Beck, McVicar, Vergopolan and others (2023), "High-resolution (1 km) Köppen-Geiger maps for 1901-2099 based on constrained CMIP6 projections", *Scientific Data* 10, 724; the 1991-2020 map at 0.1° | The climate zone of every cell | CC BY 4.0 (credited in `content/data/authors.txt`) |
| [Copernicus Global Land Service](https://land.copernicus.eu/) land cover, 100 m, collection 3, epoch 2019 (Buchhorn and others 2020, doi:10.5281/zenodo.3939050) | What stands on the land: forest kinds, shrub, grass, crops, bare ground, wetland, snow, open water | CC BY 4.0 (credited in `content/data/authors.txt`) |

How they combine: the climate says what zone a cell lies in; the land cover says what actually
stands on it, so the Nile valley is cropland inside a desert and the Amazon is forest whatever the
climate grid's edge says; Natural Earth draws the coasts, lakes, rivers, glaciers and salt flats;
and the relief model gives every cell a height band and a ruggedness band. Ruggedness is what
lets a generator tell the Himalayan crest (high and rugged) from the Tibetan plateau behind it
(high and flat), and a sand sea (a flat desert) from a rocky one. That last rule is an inference,
not a measurement: none of these sources maps sand as such.

## Regenerating the data

```sh
python3 -m pip install -r requirements-dev.txt                    # numpy, scipy, rasterio, Pillow
python3 tools/world_atlas.py                                      # rewrites WorldAtlasData*.cpp
python3 tools/world_atlas.py --preview artifacts/world-atlas/previews   # PNGs of every layer
python3 tools/world_atlas.py --only europe --preview artifacts/world-atlas/previews
```

The sources (about 2.4 GB) are downloaded once into `artifacts/world-atlas/cache` (ignored by
Git; `--cache` moves it). The 100 m land cover map is reduced once, by majority, to 48 cells a
degree in bands that are kept as they finish, so a stopped run resumes. The output is
deterministic for a given cache. **The data is part of every map built on it**: when it changes,
bump the revision of every generator that uses it (Continents) and say so in the PR; sim-diff
shows the moved maps.

## What a region holds

Each region (`north-america`, `south-america`, `africa`, `europe`, `asia`, `oceania`) is drawn
2048 cells across its land, cropped to the land plus a one-cell border of sea, in four layers of
one byte a cell (`AtlasLayer`, `WorldAtlas.h`), each run-length encoded as (value, run) byte
pairs. `decodeAtlas(region, layer)` returns a layer.

**Class**: a `LandClass`.

| Class | From | Continents draws it as |
| --- | --- | --- |
| Ocean, Lake | Natural Earth land and lakes; open water the satellite saw on land (a river kilometres wide) is lake | Water; deep beyond the shelf and in the middle of great lakes |
| Plain | Grassland in a climate that waters it | Grass: wheat country (the `farmland` kit) |
| Cropland | Land cover: farmed land, whatever the climate | Lush grass and loam (`cropland`) |
| Rainforest | Closed forest in a tropical climate | Lush grass under wood (`rainforest`) |
| Forest | Other forest | Grass under wood (`woodland`) |
| Taiga | Forest in a boreal or tundra climate, and conifers above 1500 m | Moor grass under wood (`taiga`) |
| Savanna | Tropical grassland and open tropical woodland | Dry grass with sparse crops and termite mounds (`savanna`) |
| Steppe | Grassland in a semi-arid climate | Steppe grass (`savanna`) |
| Shrubland | Land cover: shrubs | Dry grass between bare earth (`scrub`) |
| Sand desert | Bare or grassy ground in a desert climate where the relief is flat (the Outback's spinifex is desert) | Dune sand |
| Rock desert | Other bare ground | Barren rock: buildable, grows nothing |
| Salt flat | Natural Earth's playas | Hardpan: rough ground |
| Wetland | Land cover: herbaceous wetland | Mudflat between moss-grown loam (`marsh`) |
| Tundra | Moss and lichen; bare or grassy ground in a tundra climate | Tundra with pockets of moor (`barrens`) |
| Ice | Permanent snow and ice, an ice-cap climate, Natural Earth's glaciers | Snow and glacier ice |

**The frame.** A speck of land far out to sea (Guam off Asia, the Azores off Europe) would
stretch a region over an ocean to hold an island no map is large enough to draw, so land smaller
than a hundredth of the region's box on a side is dropped when it lies outside the frame of the
larger land. Sea nearer to land that was cut away (another continent, a dropped speck) than to
land that was kept is abyss: the shelf of a coast that is not on the map would be a ghost of it.

**Elevation**: on land, `kAtlasElevationLand` plus the cell's band among
`kAtlasElevationMetres` (25 bands from sea level to 6000 m, finer low down); on water, an
`AtlasSea` depth band (shelf to 200 m, slope to 2000 m, abyss). **Rugged**: 0 to 7, the band
among `kAtlasRuggedMetres` of the difference between the highest and the lowest ground within
about ten kilometres. **Water**: a river's rank (1 is the Amazon and the Nile; Natural
Earth's scale ranks 1 to 6 are kept) and a flag for each of about twenty landmark volcanoes,
which are a table in the script.

The continents are cut from each other along conventional lines drawn in `tools/world_atlas.py`
(the Aegean, Bosphorus, Caucasus and Urals between Europe and Asia; Suez and the Red Sea between
Africa and Asia; Panama's eastern border between the Americas; New Guinea's Bird's Head between Asia
and Oceania). Greenland, Hawaii, Antarctica and the Aleutians beyond 168° W are left out. North
America, Europe and Asia are drawn in an Albers equal-area conic projection, the near-equatorial
continents in an equirectangular one scaled by the cosine of their middle latitude, so each looks
like its atlas page. Adjust a box, a divide or the projection rule in the script's `CONTINENTS`
table; adding a region is adding a table entry, its data file to `buildsys/sources.py`, and an id
to the generator's choice list.

Ten **sub-regions** (`SUBREGIONS`) are drawn the same way at half the size, about 1000 cells across:
the Mediterranean, the British Isles, Scandinavia, Iberia, the Middle East, Japan, the Malay
Archipelago, New Zealand, India, and Mexico with Central America. Three rules are theirs alone. Land
a cut leaves behind (a border, or the edge of the box for the Mediterranean, whose box is its cut)
gets an invented, uneven coast up to 3% of the canvas deep (`ragged`), not a ruled line. Rivers are
ranked from the region's own greatest, which become rank 2 (`local_rivers`): the Thames and the
Shannon are drawn where a continent's ranking would leave the British Isles without a river, and
none is drawn as wide as the Amazon (New Zealand keeps the continents' ranking, under which it has
no river: sixteen share its first rank and together cut both islands to ribbons). And the shelf
reaches only 3.5% of the canvas from the land, because a sub-region's frame is close round its land
and a shelf sea as wide as the North Sea would otherwise end at the frame in a straight edge. The
cut lines run through straits and along borders, approximately. The Caribbean was tried and left
out: at a map's scale only Cuba has room for a colony.

## Fitting a region onto a map

`shared/Raster.h` fits a source raster inside a map less a sea margin, keeping its aspect ratio,
centred, optionally turned a quarter turn when that fits a rectangular map larger, and resamples
it tile by tile: `resampleMajority` takes each tile's most common class (sea wins a tie, so
shrinking never fattens a coast), `resampleAny` keeps a one-cell mark through any shrink, and
`resampleRaster` takes any reduction (Continents reads a tile's mean height and its greatest
river). `shared/Landmass.h` then makes the coast playable: land narrower than three tiles goes (a
strip two wide is beach on both sides and grass nowhere), pools too small to be anything but
beach are filled with the land round them, islets too small to build on vanish, and
`largestRegion` finds the mainland every colony must share. `shared/Relief.h` turns the crests of
a height field into walls with passes cut at their lowest saddles. All of it is integer
arithmetic, so the same picture lands on the same tiles on every platform.

Related: [map generators](README.md).
