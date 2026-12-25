#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Bake real-world geography into the engine's world atlas.

Writes src/map/generator/shared/WorldAtlasData.cpp and one WorldAtlasData<Region>.cpp per region:
four small rasters per region (what kind of land a cell is, how high it stands or how deep its sea
is, how rugged it is, and what water runs through it), which the Continents map generator (and any
other generator that wants real geography) fits onto a map. The generator itself never reads a
file: the rasters are compiled into the client, so a map depends on nothing but the request and
the seed, on every platform.

Sources, all downloaded into a cache directory on first use (--cache, default
artifacts/world-atlas/cache, which Git ignores; about 2.4 GB):

  * Natural Earth 1:10m vector data (public domain, naturalearthdata.com, fetched from the
    nvkelso/natural-earth-vector GitHub mirror as GeoJSON): land, minor islands, lakes, rivers
    with their scale rank, glaciated areas and playas.
  * ETOPO 2022, the 60 arc-second global relief model of NOAA's National Centers for
    Environmental Information (public domain; doi:10.25921/fd45-gt74): elevation and sea depth.
  * The Köppen-Geiger climate maps of Beck et al. (2023), "High-resolution (1 km) Köppen-Geiger
    maps for 1901-2099 based on constrained CMIP6 projections", Scientific Data 10, 724 (CC BY
    4.0), the 1991-2020 map at 0.1 degrees: which climate a cell has.
  * The Copernicus Global Land Service 100 m land cover map, collection 3, epoch 2019 (Buchhorn
    et al. 2020, doi:10.5281/zenodo.3939050, CC BY 4.0): forest, shrub, grass, crops, bare
    ground, wetland, snow and open water as a satellite saw them.

How they combine: the climate says what zone a cell lies in, the land cover says what actually
stands on it (so the Nile valley is cropland inside a desert and the Amazon is forest whatever the
climate grid's edge says), Natural Earth draws the coasts, lakes, rivers, glaciers and salt flats,
and the relief model gives every cell a height band and a ruggedness, which is how a generator
tells the Himalayan crest (high and rugged) from the Tibetan plateau behind it (high and flat),
and a sand sea (flat desert) from a rocky desert (rugged).

Needs numpy, scipy, rasterio and Pillow (requirements-dev.txt).

    python3 tools/world_atlas.py                     # regenerate the C++ data files
    python3 tools/world_atlas.py --preview artifacts/world-atlas/previews
    python3 tools/world_atlas.py --only europe --preview artifacts/world-atlas/previews

The output is deterministic for a given cache, so re-running it changes nothing unless the
sources or this script change. Bump the Continents generator's revision when the data changes:
sim-diff fingerprints the maps built from it.
"""

import argparse
import json
import math
import os
import sys
import zlib
import urllib.request
import zipfile

import numpy as np
from scipy import ndimage

NE_BASE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"
NE_LAYERS = [
    "ne_10m_land",
    "ne_10m_minor_islands",
    "ne_10m_lakes",
    "ne_10m_rivers_lake_centerlines_scale_rank",
    "ne_10m_glaciated_areas",
    "ne_10m_playas",
]
ETOPO_URL = ("https://www.ngdc.noaa.gov/thredds/fileServer/global/ETOPO2022/60s/"
             "60s_surface_elev_netcdf/ETOPO_2022_v1_60s_N90W180_surface.nc")
ETOPO_FILE = "ETOPO_2022_v1_60s_N90W180_surface.nc"
KG_URL = "https://ndownloader.figshare.com/files/61012822"
KG_FILE = "koppen_geiger_tif.zip"
KG_MEMBER = "1991_2020/koppen_geiger_0p1.tif"
LC_URL = ("https://zenodo.org/api/records/3939050/files/"
          "PROBAV_LC100_global_v3.0.1_2019-nrt_Discrete-Classification-map_EPSG-4326.tif/content")
LC_FILE = "PROBAV_LC100_global_v3.0.1_2019-nrt_Discrete-Classification-map_EPSG-4326.tif"
# The land cover map is 100 m; a region is drawn at 2 to 8 km a cell, so it is reduced once, by
# majority, to this many cells a degree (a divisor of its 1008) and kept in the cache.
LC_CELLS_PER_DEGREE = 48

# The land classes, in the order WorldAtlas.h declares LandClass. Ocean is 0 so an unset cell is
# sea.
CLASSES = ["ocean", "lake", "plain", "cropland", "rainforest", "forest", "taiga", "savanna",
           "steppe", "shrubland", "sand-desert", "rock-desert", "salt-flat", "wetland", "tundra",
           "ice"]
(OCEAN, LAKE, PLAIN, CROPLAND, RAINFOREST, FOREST, TAIGA, SAVANNA, STEPPE, SHRUBLAND, SAND_DESERT,
 ROCK_DESERT, SALT_FLAT, WETLAND, TUNDRA, ICE) = range(16)

# The Köppen-Geiger classes of Beck et al., numbered as their legend.txt numbers them.
KG = ["", "Af", "Am", "Aw", "BWh", "BWk", "BSh", "BSk", "Csa", "Csb", "Csc", "Cwa", "Cwb", "Cwc",
      "Cfa", "Cfb", "Cfc", "Dsa", "Dsb", "Dsc", "Dsd", "Dwa", "Dwb", "Dwc", "Dwd", "Dfa", "Dfb",
      "Dfc", "Dfd", "ET", "EF"]


def kg_set(*prefixes):
    return np.array([any(name.startswith(p) for p in prefixes) and name != "" for name in KG])


KG_TROPICAL = kg_set("A")
KG_SAVANNA = kg_set("Aw")
KG_DESERT = kg_set("BW")
KG_STEPPE = kg_set("BS")
KG_BOREAL = kg_set("Dsc", "Dsd", "Dwc", "Dwd", "Dfc", "Dfd")
KG_TUNDRA = kg_set("ET")
KG_ICE = kg_set("EF")

# Land elevation bands: a land cell's height byte is kElevationLand + the index of the last
# threshold (metres) at or below its mean height. Finer low down, where most land and every
# coastal plain is; WorldAtlas.h carries the same table.
ELEVATION_BANDS = [0, 50, 100, 200, 300, 400, 500, 600, 800, 1000, 1200, 1400, 1600, 1800, 2000,
                   2250, 2500, 2750, 3000, 3500, 4000, 4500, 5000, 5500, 6000]
ELEVATION_LAND = 8
# Sea depth bands, for cells that are not land: the shelf (to 200 m), the slope (to 2000 m) and
# the abyss.
SEA_SHELF, SEA_SLOPE, SEA_ABYSS = 0, 1, 2
# Ruggedness: the difference between the highest and the lowest ground within RUGGED_REACH arc
# minutes of a cell, banded by these thresholds (metres). A plain or a plateau is 0 or 1, hill
# country 2 or 3, a range's flank 4 and up, an alpine crest 6 or 7.
RUGGED_BANDS = [0, 100, 250, 500, 800, 1200, 1800, 2600]
RUGGED_REACH = 6
# Rivers: Natural Earth ranks its 1:10m rivers from 1 (the Amazon, the Nile, the Mississippi, the
# Yangtze) to 12 by how far out a map would still draw them. The water byte holds the rank up to
# this one, 0 where no river runs: a generator draws as many ranks as its map has room for.
RIVER_MAX_RANK = 6
# The least piece of land that the frame is stretched to hold: a square this fraction of the
# region's box on a side.
FRAME_LAND_SIDE = 0.01
VOLCANO = 0x80  # flag bit in the water byte: a landmark volcano stands in this cell

# Landmark volcanoes (longitude, latitude): the ones a player might look for on the map. A cell
# each; the generator decides what a volcano is.
VOLCANOES = [
    ("Etna", 15.0, 37.75), ("Vesuvius", 14.43, 40.82), ("Hekla", -19.7, 63.98),
    ("Teide", -16.64, 28.27), ("Fuji", 138.73, 35.36), ("Krakatoa", 105.42, -6.1),
    ("Merapi", 110.45, -7.54), ("Tambora", 118.0, -8.25), ("Pinatubo", 120.35, 15.14),
    ("Mayon", 123.69, 13.26), ("Klyuchevskaya", 160.64, 56.06), ("Ararat", 44.3, 39.7),
    ("Kilimanjaro", 37.35, -3.07), ("Nyiragongo", 29.25, -1.52), ("Erta Ale", 40.67, 13.6),
    ("Mount Cameroon", 9.17, 4.2), ("St Helens", -122.19, 46.2), ("Popocatepetl", -98.62, 19.02),
    ("Cotopaxi", -78.44, -0.68), ("Villarrica", -71.93, -39.42), ("Ruapehu", 175.57, -39.28),
]

# The Europe/Asia divide, west to east then north: across the Aegean between the Greek islands
# and the Turkish coast, through the Dardanelles and the Sea of Marmara, along Turkey's Black Sea
# coast, over the Caucasus crest (Georgia and Azerbaijan go with Asia), up the Caspian's west
# shore and the Ural river to the Ural mountains and the Kara Sea. Approximate: it is a game map.
EUROPE_ASIA = [
    (28.6, 34.0), (28.6, 35.0), (28.4, 36.4), (27.5, 37.0), (26.6, 38.4), (26.7, 39.0),
    (26.4, 40.2), (29.1, 40.5), (29.2, 41.2), (35.0, 42.0), (41.5, 41.55), (41.5, 43.4),
    (44.0, 43.0), (46.5, 42.2), (48.7, 41.9), (49.0, 41.0), (50.0, 45.5), (52.0, 47.0),
    (57.0, 52.0), (60.0, 56.0), (60.0, 60.0), (62.0, 66.0), (68.0, 69.5), (68.0, 82.0),
]
# The Africa/Asia divide: from the Gaza coast down the Sinai's eastern edge, then the middle of the
# Red Sea and the Gulf of Aden, so the Arabian peninsula goes with Asia and Socotra with Yemen.
AFRICA_ASIA = [
    (34.25, 31.3), (34.9, 29.6), (34.7, 27.0), (37.8, 22.0), (41.0, 16.0), (42.5, 13.0),
    (43.3, 12.55), (43.6, 11.5), (44.0, 12.3), (51.6, 12.3),
]
# The Mediterranean divide between Europe and Africa: Gibraltar to Cap Bon at 36 N (Ceuta and
# Tangier go with Africa, Gibraltar with Europe), then 35 N to the Levant (Sicily, Malta, Crete
# and Cyprus go with Europe, the Libyan and Egyptian coasts lie below 33 N).
EUROPE_AFRICA = [(-6.5, 36.0), (11.7, 36.0), (11.7, 35.0), (34.25, 35.0)]
# Where Asia ends and Oceania begins: New Guinea from the Bird's Head east belongs to Oceania,
# the Moluccas and Timor to Asia, and Australia is everything south of 10.5 S.
ASIA_OCEANIA = [(131.0, 20.0), (131.0, -1.0), (130.5, -1.0), (130.5, -10.5), (100.0, -10.5)]


def box(lon0, lon1, lat0, lat1):
    return [(lon0, lat0), (lon1, lat0), (lon1, lat1), (lon0, lat1)]


# Each continent: its bounding box in degrees, the polygons of neighbouring continents' land to
# cut away, and the map projection. The Americas and Africa are cut from each other at Panama's
# eastern border and the Suez isthmus; Greenland is left out of North America (an ice cap the size
# of Mexico would be a quarter of the map's sand) and so are Hawaii and the Aleutians beyond the
# box. Asia keeps the whole of Indonesia west of New Guinea; Oceania is Australia, New Guinea, New
# Zealand and the Melanesian islands to Fiji.
CONTINENTS = [
    {
        "id": "north-america", "name": "North America",
        "lon": (-168.0, -52.0), "lat": (7.0, 72.0),
        "exclude": [
            box(-75.0, -10.0, 59.0, 90.0),                    # Greenland
            box(-78.0, -30.0, -10.0, 12.5),                   # South America's north coast
            box(-170.0, -150.0, 0.0, 30.0),                   # Hawaii
        ],
    },
    {
        "id": "south-america", "name": "South America",
        "lon": (-82.0, -34.0), "lat": (-56.0, 13.0),
        "exclude": [box(-100.0, -77.5, 8.5, 30.0)],           # Central America
    },
    {
        "id": "africa", "name": "Africa",
        "lon": (-18.0, 52.0), "lat": (-35.0, 38.0),
        "exclude": [
            [(-6.5, 60.0)] + EUROPE_AFRICA + [(34.25, 60.0)],  # Europe, above the divide
            [(34.25, 60.0), (34.25, 31.3)] + AFRICA_ASIA[1:] + [(60.0, 12.3), (60.0, 60.0)],
        ],
    },
    {
        "id": "europe", "name": "Europe",
        "lon": (-25.0, 55.0), "lat": (34.5, 72.0),
        "exclude": [
            [(-6.5, 0.0)] + EUROPE_AFRICA + [(34.25, 0.0)],    # Africa, below the divide
            EUROPE_ASIA + [(200.0, 82.0), (200.0, 34.0)],       # Asia, east of the divide
        ],
    },
    {
        "id": "asia", "name": "Asia",
        "lon": (25.0, 190.0), "lat": (-11.0, 78.0),
        "exclude": [
            EUROPE_ASIA + [(24.5, 82.0), (24.5, 34.0)],         # Europe, west of the divide
            [(24.5, -20.0), (24.5, 32.5)] + AFRICA_ASIA + [(51.6, -20.0)],  # Africa
            [(131.0, -1.5), (200.0, -1.5), (200.0, -60.0), (100.0, -60.0), (100.0, -10.5),
             (131.0, -10.5)],                                   # Oceania
        ],
    },
    {
        "id": "oceania", "name": "Oceania",
        "lon": (110.0, 181.0), "lat": (-48.0, 0.5),
        "exclude": [ASIA_OCEANIA + [(100.0, 20.0)]],           # Indonesia, the Philippines
    },
]

# The sub-regions: famous corners of the continents, each drawn the same way at half the size (a
# region a tenth of a continent has no more detail in the sources). `ragged` gives the land a cut
# leaves (a border, the edge of the box) an invented, uneven coast instead of a ruled line;
# `local_rivers` ranks the region's rivers from its own greatest, so the Thames is to the British
# Isles what the Missouri is to North America (its greatest rivers are rank 2: a region's rivers
# are never drawn as wide as a continent's greatest). The cut lines run through straits and along
# borders, approximately: it is a game map.
NORTH_OF_CAUCASUS = EUROPE_ASIA + [(24.5, 82.0), (24.5, 34.0)]
SUBREGIONS = [
    {
        # The lands round the sea, to the Alps, the Atlas and the Levant: the box is the cut.
        "id": "mediterranean", "name": "Mediterranean",
        "lon": (-10.0, 37.0), "lat": (29.5, 47.0), "exclude": [],
    },
    {
        "id": "british-isles", "name": "British Isles",
        "lon": (-11.0, 2.5), "lat": (49.8, 61.0),
        "exclude": [[(-2.5, 49.75), (0.5, 50.2), (1.3, 50.7), (1.7, 51.15), (3.0, 51.6),
                     (3.0, 48.0), (-2.5, 48.0)]],              # France and Flanders
    },
    {
        # Norway, Sweden, Finland and Denmark: cut at the German border, through the Baltic
        # south of Bornholm and east of Gotland, up the Gulf of Finland and the Russian border.
        "id": "scandinavia", "name": "Scandinavia",
        "lon": (4.0, 32.0), "lat": (54.5, 71.5),
        "exclude": [[(4.0, 54.95), (8.7, 54.95), (9.45, 54.82), (10.2, 54.75), (10.9, 54.58),
                     (12.0, 54.45), (13.2, 54.8), (14.2, 54.85), (16.5, 54.85), (18.3, 55.1),
                     (19.9, 56.5), (20.3, 58.0), (21.3, 59.3), (23.0, 59.5), (24.0, 59.78),
                     (27.0, 60.05), (27.75, 60.5), (29.2, 61.2), (31.5, 62.9), (30.0, 64.0),
                     (29.8, 66.0), (29.0, 68.0), (28.6, 69.0), (30.9, 69.6), (31.5, 70.0),
                     (34.0, 70.5), (34.0, 50.0), (4.0, 50.0)]],
    },
    {
        "id": "iberia", "name": "Iberia",
        "lon": (-10.0, 4.5), "lat": (35.95, 44.2),
        "exclude": [
            [(-1.75, 43.4), (-0.7, 43.0), (0.7, 42.8), (1.7, 42.55), (3.2, 42.47), (5.0, 42.47),
             (5.0, 46.0), (-1.75, 46.0)],                       # France, along the Pyrenees
            [(-7.0, 35.95), (-5.3, 35.95), (-2.0, 36.2), (0.5, 36.7), (2.5, 37.2), (5.0, 37.5),
             (5.0, 34.0), (-7.0, 34.0)],                        # the Maghreb coast
        ],
    },
    {
        # Anatolia, the Levant, Mesopotamia, Arabia and Iran: cut along the Europe and Africa
        # divides, down the Caspian's east shore and Iran's eastern border.
        "id": "middle-east", "name": "Middle East",
        "lon": (25.5, 63.5), "lat": (12.0, 42.5),
        "exclude": [
            NORTH_OF_CAUCASUS,
            [(24.5, -20.0), (24.5, 32.5)] + AFRICA_ASIA + [(51.6, -20.0)],
            [(51.5, 43.5), (52.2, 41.5), (52.4, 39.9), (53.2, 38.5), (53.7, 37.4), (54.0, 37.35),
             (54.8, 37.4), (56.0, 38.1), (57.2, 38.3), (58.5, 37.6), (59.3, 37.5), (61.2, 36.6),
             (61.1, 35.3), (60.6, 34.3), (60.5, 33.6), (60.85, 31.5), (61.8, 31.3), (60.9, 29.85),
             (61.9, 28.6), (62.8, 28.2), (63.3, 27.2), (63.2, 26.6), (61.9, 26.2), (61.6, 25.0),
             (61.6, 10.0), (70.0, 10.0), (70.0, 50.0), (51.5, 50.0)],
        ],
    },
    {
        "id": "japan", "name": "Japan",
        "lon": (128.5, 146.0), "lat": (30.0, 45.8),
        "exclude": [[(120.0, 34.3), (128.5, 34.3), (129.35, 35.0), (129.9, 35.6), (130.3, 37.0),
                     (130.3, 41.5), (133.5, 42.3), (137.0, 44.5), (139.0, 46.5), (139.0, 50.0),
                     (120.0, 50.0)]],                           # Korea and the Russian coast
    },
    {
        # Sumatra and the Malay peninsula (cut at 7 N) to the Moluccas and the Philippines.
        "id": "malay-archipelago", "name": "Malay Archipelago",
        "lon": (94.5, 130.6), "lat": (-11.1, 20.0),
        "exclude": [[(90.0, 7.0), (103.5, 7.0), (110.5, 7.5), (110.5, 12.0), (113.0, 17.0),
                     (117.0, 21.0), (117.0, 25.0), (90.0, 25.0)]],
    },
    {
        "id": "new-zealand", "name": "New Zealand",
        "lon": (166.0, 179.0), "lat": (-47.5, -34.0), "exclude": [],
        # Sixteen rivers share its first rank, and drawn together they cut both islands to
        # ribbons: it keeps the continents' ranking, under which none is drawn.
        "local_rivers": False,
    },
    {
        # The subcontinent with its wall: cut along Iran's and Afghanistan's borders, north of
        # the Himalayan crest and down the hills east of Bengal.
        "id": "india", "name": "India",
        "lon": (61.0, 93.0), "lat": (5.5, 37.5),
        "exclude": [[(55.0, 20.0), (61.6, 20.0), (61.6, 25.0), (61.9, 26.2), (63.2, 26.6),
                     (63.3, 27.2), (62.8, 28.2), (61.9, 28.6), (60.9, 29.85), (66.3, 29.9),
                     (66.7, 31.2), (69.3, 31.9), (70.0, 33.2), (71.1, 34.1), (71.5, 36.3),
                     (74.5, 37.1), (78.0, 35.6), (79.5, 33.0), (81.5, 31.0), (86.0, 29.2),
                     (91.5, 28.6), (95.0, 29.5), (97.5, 28.5), (97.3, 27.5), (95.2, 26.5),
                     (94.6, 24.5), (93.3, 23.0), (92.6, 21.3), (92.3, 20.3), (93.8, 19.0),
                     (100.0, 19.0), (100.0, 45.0), (55.0, 45.0)]],
    },
    {
        # Mexico to Panama: cut along the United States border and the Colombian one, and from
        # Cuba and Jamaica at sea.
        "id": "central-america", "name": "Mexico and Central America",
        "lon": (-118.0, -77.0), "lat": (7.0, 33.0),
        "exclude": [[(-125.0, 32.55), (-117.1, 32.55), (-114.8, 32.5), (-111.0, 31.35),
                     (-108.2, 31.35), (-106.5, 31.75), (-104.5, 29.6), (-103.2, 29.0),
                     (-101.4, 29.8), (-99.5, 27.6), (-97.15, 25.95), (-93.0, 25.5), (-88.0, 24.0),
                     (-86.0, 21.8), (-85.8, 19.5), (-84.0, 17.6), (-81.0, 16.3), (-80.3, 12.5),
                     (-78.5, 10.2), (-77.3, 8.9), (-77.2, 8.0), (-77.9, 7.2), (-78.5, 6.5),
                     (-70.0, 6.5), (-70.0, 40.0), (-125.0, 40.0)]],
    },
]
for _spec in SUBREGIONS:
    _spec.update(ragged=True, scale=0.5)
    _spec.setdefault("local_rivers", True)
REGIONS = CONTINENTS + SUBREGIONS
# How far a ragged cut bites into the land it leaves, as a share of the canvas's longer side, and
# the size of its bays.
RAGGED_BITE = 0.03
RAGGED_BAY = 0.02
# How far from its land a sub-region's shelf reaches, as a share of the canvas's longer side.
SHELF_REACH = 0.035


# ---------------------------------------------------------------------------------------------
# Projections. A continent is drawn in an equal-area conic projection (Albers) when it lies well
# away from the equator, which is what an atlas does and what makes North America, Europe and
# Asia look like themselves; a continent straddling or near the equator uses a plain equirectangular
# projection scaled by the cosine of its middle latitude, where a conic would be nearly cylindrical
# anyway and its arithmetic degenerates. Both are exact inverses of each other, which the raster
# lookups need: every cell asks what latitude and longitude it is. Both take and return arrays.


class Equirectangular:
    def __init__(self, lon0, lon1, lat0, lat1):
        self.mid = (lon0 + lon1) / 2
        self.k = math.cos(math.radians((lat0 + lat1) / 2))

    def forward(self, lon, lat):
        return (lon - self.mid) * self.k, -lat

    def inverse(self, x, y):
        return x / self.k + self.mid, -y


class Albers:
    """Albers equal-area conic (Snyder 1987, formulas 14-1 to 14-11), standard parallels a sixth
    of the way in from each edge of the latitude range."""

    def __init__(self, lon0, lon1, lat0, lat1):
        self.lam0 = math.radians((lon0 + lon1) / 2)
        phi0 = math.radians((lat0 + lat1) / 2)
        phi1 = math.radians(lat0 + (lat1 - lat0) / 6)
        phi2 = math.radians(lat1 - (lat1 - lat0) / 6)
        self.n = (math.sin(phi1) + math.sin(phi2)) / 2
        self.c = math.cos(phi1) ** 2 + 2 * self.n * math.sin(phi1)
        self.rho0 = math.sqrt(self.c - 2 * self.n * math.sin(phi0)) / self.n

    def forward(self, lon, lat):
        phi = np.radians(lat)
        rho = np.sqrt(np.maximum(0.0, self.c - 2 * self.n * np.sin(phi))) / self.n
        theta = self.n * (np.radians(lon) - self.lam0)
        return rho * np.sin(theta), -(self.rho0 - rho * np.cos(theta))

    def inverse(self, x, y):
        y = -y
        rho = np.hypot(x, self.rho0 - y)
        if self.n < 0:
            rho = -rho
            theta = np.arctan2(-x, -(self.rho0 - y))
        else:
            theta = np.arctan2(x, self.rho0 - y)
        s = (self.c - rho * rho * self.n * self.n) / (2 * self.n)
        phi = np.arcsin(np.clip(s, -1.0, 1.0))
        return np.degrees(self.lam0 + theta / self.n), np.degrees(phi)


def projection_for(spec):
    lon0, lon1 = spec["lon"]
    lat0, lat1 = spec["lat"]
    if abs((lat0 + lat1) / 2) < 25:
        return Equirectangular(lon0, lon1, lat0, lat1)
    return Albers(lon0, lon1, lat0, lat1)


# ---------------------------------------------------------------------------------------------
# Rasterization.


def densify(points, step):
    """Points every `step` degrees along a polyline's edges, so a straight edge in degrees becomes
    the curve it is under the projection. The last point is kept."""
    points = np.asarray(points, dtype=np.float64)[:, :2]
    if len(points) < 2:
        return points
    delta = np.abs(np.diff(points, axis=0)).max(axis=1)
    parts = np.maximum(1, np.ceil(delta / step).astype(np.int64))
    if parts.max() == 1:
        return points
    start = np.repeat(np.arange(len(parts)), parts)
    frac = (np.arange(len(start)) - np.repeat(np.cumsum(parts) - parts, parts)) / np.repeat(parts, parts)
    dense = points[start] + (points[start + 1] - points[start]) * frac[:, None]
    return np.vstack([dense, points[-1:]])


def geometry_rings(geometry):
    """A GeoJSON Polygon or MultiPolygon as a list of polygons, each a list of rings."""
    if geometry is None:
        return []
    if geometry["type"] == "Polygon":
        return [geometry["coordinates"]]
    if geometry["type"] == "MultiPolygon":
        return geometry["coordinates"]
    return []


def geometry_lines(geometry):
    if geometry is None:
        return []
    if geometry["type"] == "LineString":
        return [geometry["coordinates"]]
    if geometry["type"] == "MultiLineString":
        return geometry["coordinates"]
    return []


class Region:
    """One region being drawn: its projection, its canvas and the longitude wrap it uses."""

    def __init__(self, spec, size):
        self.spec = spec
        self.proj = projection_for(spec)
        self.lon0, self.lon1 = spec["lon"]
        self.lat0, self.lat1 = spec["lat"]
        # Frame the box: its projected outline's bounds set the scale so the box's longer side is
        # `size` cells; the land's own extent is cropped afterwards.
        outline = densify(box(*spec["lon"], *spec["lat"]) + [box(*spec["lon"], *spec["lat"])[0]], 0.5)
        xs, ys = self.proj.forward(outline[:, 0], outline[:, 1])
        self.scale = size / max(xs.max() - xs.min(), ys.max() - ys.min())
        self.ox, self.oy = xs.min(), ys.min()
        self.w = int(math.ceil((xs.max() - xs.min()) * self.scale))
        self.h = int(math.ceil((ys.max() - ys.min()) * self.scale))
        self.inside = self.fill([[box(*spec["lon"], *spec["lat"])]])
        for polygon in spec["exclude"]:
            self.inside &= ~self.fill([[polygon]])
        if spec.get("ragged"):
            # Smooth noise, the same for a region whatever else changes, decides how far in from
            # the cut each stretch of the new coast lies.
            noise = np.random.default_rng(zlib.crc32(spec["id"].encode())).random((64, 64))
            noise = ndimage.zoom(ndimage.gaussian_filter(noise, 64 * RAGGED_BAY, mode="wrap"),
                                 (self.h / 64, self.w / 64), order=1, mode="nearest")[:self.h, :self.w]
            noise = (noise - noise.min()) / max(1e-9, noise.max() - noise.min())
            depth = ndimage.distance_transform_edt(np.pad(self.inside, 1))[1:-1, 1:-1]
            self.inside &= depth > noise * RAGGED_BITE * size
        px, py = np.meshgrid(np.arange(self.w) + 0.5, np.arange(self.h) + 0.5)
        lon, lat = self.proj.inverse(px / self.scale + self.ox, py / self.scale + self.oy)
        self.lon = np.where(lon > 180, lon - 360, lon)
        self.lat = lat
        # A cell's size in degrees of latitude, for choosing how much of a finer grid it covers.
        self.cell_degrees = abs(float(self.lat[self.h // 2, self.w // 2] - self.lat[self.h // 2 + 1, self.w // 2]))

    def near(self, points):
        """Whether a ring or line (already shifted) comes near the box at all: far features are
        skipped rather than projected, since a conic projection folds the far side of the globe."""
        lon, lat = points[:, 0], points[:, 1]
        return (lon.max() >= self.lon0 - 5 and lon.min() <= self.lon1 + 5 and
                lat.max() >= self.lat0 - 5 and lat.min() <= self.lat1 + 5)

    def to_cells(self, points, step):
        """A ring or line in degrees as cell coordinates, or None when it lies far from the box.
        A whole ring lying west of the box's start moves round by 360 degrees, so a box crossing
        the antimeridian (Asia's, which runs on to Alaska) is contiguous. Natural Earth splits
        every polygon at the antimeridian, so a ring never straddles it, and shifting whole rings
        rather than vertices keeps a ring that straddles the box's own start in one piece."""
        points = np.asarray(points, dtype=np.float64)[:, :2]
        if points[:, 0].max() < self.lon0:
            points = points + np.array([360.0, 0.0])
        if not self.near(points):
            return None
        # Clamp to a band round the box before projecting, for the same reason as `near`: a ring
        # as large as Eurasia has vertices half a world away from Africa's box.
        points = np.column_stack([np.clip(points[:, 0], self.lon0 - 40, self.lon1 + 40),
                                  np.clip(points[:, 1], max(-89.0, self.lat0 - 40), min(89.0, self.lat1 + 40))])
        dense = densify(points, step)
        x, y = self.proj.forward(dense[:, 0], dense[:, 1])
        return np.column_stack([(x - self.ox) * self.scale, (y - self.oy) * self.scale])

    def fill(self, polygons):
        """The cells whose centres lie inside any of the polygons (each a list of rings in degrees,
        holes after the outer ring)."""
        from rasterio import features
        shapes = []
        for polygon in polygons:
            # Closed explicitly, so the closing edge is densified like the rest: a straight edge
            # in degrees is a curve on the canvas.
            rings = [self.to_cells(list(ring) + [ring[0]], 0.25) for ring in polygon]
            if rings[0] is None:
                continue
            rings = [r.tolist() for r in rings if r is not None and len(r) >= 4]
            if rings:
                shapes.append(({"type": "Polygon", "coordinates": rings}, 1))
        if not shapes:
            return np.zeros((self.h, self.w), dtype=bool)
        return features.rasterize(shapes, out_shape=(self.h, self.w), fill=0, dtype="uint8").astype(bool)

    def trace(self, lines):
        """The cells a set of lines (in degrees) passes through."""
        from rasterio import features
        shapes = []
        for line in lines:
            cells = self.to_cells(line, 0.1) if len(line) >= 2 else None
            if cells is not None:
                shapes.append(({"type": "LineString", "coordinates": cells.tolist()}, 1))
        if not shapes:
            return np.zeros((self.h, self.w), dtype=bool)
        return features.rasterize(shapes, out_shape=(self.h, self.w), fill=0, dtype="uint8").astype(bool)

    def cell_of(self, lon, lat):
        """The cell holding a point, or None outside the canvas."""
        if lon < self.lon0:
            lon += 360
        x, y = self.proj.forward(np.array([lon]), np.array([lat]))
        cx, cy = int((x[0] - self.ox) * self.scale), int((y[0] - self.oy) * self.scale)
        return (cy, cx) if 0 <= cx < self.w and 0 <= cy < self.h else None


# ---------------------------------------------------------------------------------------------
# Sources.


def fetch(cache, name, url):
    path = os.path.join(cache, name)
    if not os.path.exists(path):
        os.makedirs(cache, exist_ok=True)
        print("downloading", url, file=sys.stderr)
        request = urllib.request.Request(url, headers={"User-Agent": "world-atlas-builder"})
        with urllib.request.urlopen(request, timeout=600) as response, open(path + ".part", "wb") as out:
            while True:
                block = response.read(1 << 22)
                if not block:
                    break
                out.write(block)
        os.replace(path + ".part", path)
    return path


def load_layers(cache):
    layers = {}
    for layer in NE_LAYERS:
        with open(fetch(cache, layer + ".geojson", NE_BASE + layer + ".geojson"), encoding="utf-8") as f:
            layers[layer] = json.load(f)["features"]
    return layers


class GlobalGrid:
    """A whole-Earth raster in plain latitude and longitude: row 0 at 90 N, column 0 at 180 W,
    `per_degree` cells a degree."""

    def __init__(self, cells, per_degree):
        self.cells, self.per_degree = cells, per_degree

    def at(self, lon, lat):
        """The cell holding each point (nearest neighbour), wrapping in longitude."""
        rows = np.clip(((90.0 - lat) * self.per_degree).astype(np.int64), 0, self.cells.shape[0] - 1)
        cols = ((lon + 180.0) * self.per_degree).astype(np.int64) % self.cells.shape[1]
        return self.cells[rows, cols]


def cached(cache, name, build):
    path = os.path.join(cache, name)
    if not os.path.exists(path):
        array = build()
        np.save(path + ".part.npy", array)
        os.replace(path + ".part.npy", path)
    return np.load(path, mmap_mode="r")


def load_relief(cache):
    """ETOPO 2022 at 60 arc seconds as whole metres, north up."""
    def build():
        import rasterio
        with rasterio.open("netcdf:%s:z" % fetch(cache, ETOPO_FILE, ETOPO_URL)) as source:
            cells = np.rint(source.read(1)).astype(np.int16)
            # North up: the file's rows may run south to north.
            if source.transform.e > 0:
                cells = cells[::-1]
        return cells
    return GlobalGrid(cached(cache, "etopo-60s.npy", build), 60)


def load_climate(cache):
    def build():
        import rasterio
        with rasterio.open("zip://%s!%s" % (fetch(cache, KG_FILE, KG_URL), KG_MEMBER)) as source:
            return source.read(1).astype(np.uint8)
    cells = cached(cache, "koppen-0p1.npy", build)
    return GlobalGrid(cells, cells.shape[1] // 360)


def reduce_land_cover_band(job):
    """One band of latitude of the land cover map reduced by majority, saved beside the cache so a
    stopped run resumes where it was (the whole reduction reads 51 billion cells)."""
    path, source_path, band, rows, width, factor = job
    if os.path.exists(path):
        return path
    import rasterio
    from rasterio.enums import Resampling
    from rasterio.windows import Window
    with rasterio.open(source_path) as source:
        cells = source.read(1, window=Window(0, band * factor, width * factor, rows * factor),
                            out_shape=(rows, width), resampling=Resampling.mode)
    np.save(path + ".part.npy", cells)
    os.replace(path + ".part.npy", path)
    return path


def load_land_cover(cache):
    """The 100 m land cover map reduced by majority to LC_CELLS_PER_DEGREE, padded to the whole
    globe (the product runs from 80 N to 60 S; the padding is 0, no data)."""
    def build():
        import concurrent.futures
        import rasterio
        source_path = fetch(cache, LC_FILE, LC_URL)
        with rasterio.open(source_path) as source:
            per_degree = round(1 / source.transform.a)
            if per_degree % LC_CELLS_PER_DEGREE:
                sys.exit("LC_CELLS_PER_DEGREE must divide the land cover map's %d cells a degree" % per_degree)
            factor = per_degree // LC_CELLS_PER_DEGREE
            top = round((90 - source.transform.f) * LC_CELLS_PER_DEGREE)
            left = round((source.transform.c + 180) * LC_CELLS_PER_DEGREE)
            height, width = source.height // factor, source.width // factor
        out = np.zeros((180 * LC_CELLS_PER_DEGREE, 360 * LC_CELLS_PER_DEGREE), dtype=np.uint8)
        rows_per_band = 5 * LC_CELLS_PER_DEGREE
        jobs = [(os.path.join(cache, "land-cover-%d-band%03d.npy" % (LC_CELLS_PER_DEGREE, band // rows_per_band)),
                 source_path, band, min(rows_per_band, height - band), width, factor)
                for band in range(0, height, rows_per_band)]
        # A few workers: each holds a band of the full map while it reduces it.
        with concurrent.futures.ProcessPoolExecutor(max_workers=4) as pool:
            for done, path in enumerate(pool.map(reduce_land_cover_band, jobs)):
                print("  land cover band %d of %d" % (done + 1, len(jobs)), file=sys.stderr, flush=True)
        for path, _source, band, rows, _width, _factor in jobs:
            out[top + band:top + band + rows, left:left + width] = np.load(path)
        return out
    return GlobalGrid(cached(cache, "land-cover-%d.npy" % LC_CELLS_PER_DEGREE, build), LC_CELLS_PER_DEGREE)


# ---------------------------------------------------------------------------------------------
# Drawing a region.


def window_of(grid, region, margin):
    """The part of a global grid covering the region's box plus `margin` degrees, wrapped in
    longitude, as an array with the GlobalGrid that reads it by the region's own longitudes."""
    per = grid.per_degree
    r0 = max(0, int((90 - region.lat1 - margin) * per))
    r1 = min(grid.cells.shape[0], int((90 - region.lat0 + margin) * per) + 1)
    c0 = int((region.lon0 - margin + 180) * per)
    c1 = int((region.lon1 + margin + 180) * per) + 1
    cols = np.arange(c0, c1) % grid.cells.shape[1]
    return np.asarray(grid.cells[r0:r1])[:, cols], r0, c0


def sample(window, r0, c0, per, region):
    rows = np.clip(((90.0 - region.lat) * per).astype(np.int64) - r0, 0, window.shape[0] - 1)
    lon = np.where(region.lon < region.lon0 - 20, region.lon + 360, region.lon)
    cols = np.clip(((lon + 180.0) * per).astype(np.int64) - c0, 0, window.shape[1] - 1)
    return window[rows, cols]


def majority(cells, mask, classes, size=3):
    """Each masked cell's most common class among the masked cells of the square round it (its own
    class on a tie with it): takes the speckle off a classification without moving its borders."""
    best = np.zeros(cells.shape, dtype=np.float32)
    out = cells.copy()
    for value in classes:
        count = ndimage.uniform_filter(((cells == value) & mask).astype(np.float32), size=size, mode="nearest")
        count += (cells == value) * (0.5 / (size * size))
        better = count > best
        out[better] = value
        best[better] = count[better]
    return np.where(mask, out, cells)


def draw(spec, sources, size):
    layers, relief, climate, cover = sources
    region = Region(spec, size)
    land = region.fill([p for layer in ("ne_10m_land", "ne_10m_minor_islands")
                        for feature in layers[layer] for p in geometry_rings(feature["geometry"])])
    world = land
    land = land & region.inside
    # The frame is the land a map would keep. A speck far out to sea (Guam off Asia, the Azores off
    # Europe) would stretch the frame over an ocean to hold an island that no map is large enough
    # to draw, so specks outside the frame of the larger land are dropped.
    pieces, count = ndimage.label(land)
    if count:
        sizes = ndimage.sum_labels(land, pieces, np.arange(1, count + 1))
        large = np.isin(pieces, 1 + np.nonzero(sizes >= (size * FRAME_LAND_SIDE) ** 2)[0])
        if large.any():
            ys, xs = np.nonzero(large)
            frame = np.zeros_like(land)
            frame[ys.min():ys.max() + 1, xs.min():xs.max() + 1] = True
            keep = np.unique(pieces[frame & land])
            land = np.isin(pieces, keep[keep > 0])

    # Relief: every cell's mean height over its own footprint, and its ruggedness (highest less
    # lowest ground within RUGGED_REACH arc minutes, or the cell's footprint when that is larger).
    window, r0, c0 = window_of(relief, region, 2)
    foot = max(1, int(round(region.cell_degrees * relief.per_degree)))
    mean = ndimage.uniform_filter(window.astype(np.float32), size=foot, mode="nearest")
    reach = max(2 * RUGGED_REACH + 1, foot)
    span = (ndimage.maximum_filter(window, size=reach, mode="nearest").astype(np.int32) -
            ndimage.minimum_filter(window, size=reach, mode="nearest"))
    height = sample(mean, r0, c0, relief.per_degree, region)
    span = sample(span, r0, c0, relief.per_degree, region)
    rugged = (np.searchsorted(RUGGED_BANDS, span, side="right") - 1).astype(np.uint8)
    # A median over each cell's neighbours takes the one-cell flecks off both bands: they carry no
    # geography at a map's scale and they are most of what the run-length encoding would pay for.
    rugged = ndimage.median_filter(rugged, size=3, mode="nearest")

    # Climate and land cover, each read from the nearest classified cell: both grids call a coast
    # cell sea now and then, and a land cell must have a climate.
    def nearest_valid(grid, valid_of):
        window, r0, c0 = window_of(grid, region, 2)
        valid = valid_of(window)
        if not valid.all() and valid.any():
            index = ndimage.distance_transform_edt(~valid, return_distances=False, return_indices=True)
            window = window[tuple(index)]
        return sample(window, r0, c0, grid.per_degree, region)

    kg = nearest_valid(climate, lambda w: w != 0)
    lc = nearest_valid(cover, lambda w: (w != 0) & (w != 200) & (w != 80))
    water = sample(*window_of(cover, region, 2)[:3], cover.per_degree, region) == 80

    tropical, desert, steppe = KG_TROPICAL[kg], KG_DESERT[kg], KG_STEPPE[kg]
    boreal, tundra = KG_BOREAL[kg], KG_TUNDRA[kg]
    closed = (lc >= 111) & (lc <= 116)
    open_forest = (lc >= 121) & (lc <= 126)
    needle = (lc == 111) | (lc == 113) | (lc == 121) | (lc == 123)
    # The climate's own answer, for land cover that says little (urban, no data): the zones as the
    # first atlas drew them.
    cells = np.full(land.shape, PLAIN, dtype=np.uint8)
    cells[tropical] = RAINFOREST
    cells[KG_SAVANNA[kg]] = SAVANNA
    cells[steppe] = STEPPE
    cells[desert] = ROCK_DESERT
    cells[boreal] = TAIGA
    cells[tundra] = TUNDRA
    # What stands on it.
    cells[lc == 30] = PLAIN                         # herbaceous: grassland
    cells[(lc == 30) & tropical] = SAVANNA
    cells[(lc == 30) & steppe] = STEPPE
    cells[(lc == 30) & desert] = ROCK_DESERT        # spinifex and tussock: the Outback is desert
    cells[lc == 20] = SHRUBLAND
    cells[closed | open_forest] = FOREST
    cells[closed & tropical] = RAINFOREST
    cells[open_forest & tropical] = SAVANNA         # open tropical woodland: miombo, cerrado
    cells[(closed | open_forest) & (boreal | tundra | needle & ~tropical & (height > 1500))] = TAIGA
    cells[lc == 40] = CROPLAND
    cells[lc == 60] = ROCK_DESERT                   # bare or sparse
    cells[(lc == 60) & (tundra | KG_ICE[kg])] = TUNDRA
    cells[(lc == 100)] = TUNDRA                     # moss and lichen
    cells[((lc == 30) | (lc == 20)) & tundra] = TUNDRA
    cells[lc == 90] = WETLAND
    # A flat desert is a sand sea, a rugged one rock: the relief is the only thing that tells an
    # erg from a hamada in these sources, and it is right about the big ones.
    cells[(cells == ROCK_DESERT) & desert & (rugged <= 1)] = SAND_DESERT
    cells[(lc == 70) | KG_ICE[kg]] = ICE
    cells[region.fill([p for f in layers["ne_10m_glaciated_areas"] for p in geometry_rings(f["geometry"])])] = ICE
    cells[region.fill([p for f in layers["ne_10m_playas"] for p in geometry_rings(f["geometry"])])] = SALT_FLAT
    cells = majority(cells, land, range(PLAIN, ICE + 1))
    lakes = region.fill([p for f in layers["ne_10m_lakes"] for p in geometry_rings(f["geometry"])])
    # Open water the satellite saw on land (a river a few kilometres wide, a reservoir) is lake
    # where it fills most of a cell's neighbourhood.
    broad = ndimage.uniform_filter(water.astype(np.float32), size=3, mode="nearest") >= 0.5
    cells[lakes | broad & water] = LAKE
    cells[~land] = OCEAN

    # Height: land in elevation bands, everything else in sea depth bands (a lake counts as shelf).
    band = (np.searchsorted(ELEVATION_BANDS, height, side="right") - 1).clip(0, len(ELEVATION_BANDS) - 1)
    band = ndimage.median_filter(band.astype(np.uint8), size=3, mode="nearest")
    elevation = (ELEVATION_LAND + band).astype(np.uint8)
    sea = np.where(height > -200, SEA_SHELF, np.where(height > -2000, SEA_SLOPE, SEA_ABYSS)).astype(np.uint8)
    wet = (cells == OCEAN) | (cells == LAKE)
    # Sea nearer to land that was cut away (another continent, a dropped speck) than to land that
    # was kept is drawn as abyss: the shelf of a coast that is not on the map would be a ghost of
    # it, and the cut land itself has no depth at all.
    to_kept = ndimage.distance_transform_edt(~land)
    to_cut = ndimage.distance_transform_edt(~(world & ~land)) if (world & ~land).any() else np.full(land.shape, np.inf)
    sea[to_cut < to_kept] = SEA_ABYSS
    if spec.get("ragged"):
        # A sub-region's frame is drawn close round its land, and a shelf sea as wide as the North
        # Sea would end at the frame in a ruled line: the shelf reaches only so far from the land.
        sea[to_kept > SHELF_REACH * size] = SEA_ABYSS
    elevation[wet] = sea[wet]
    elevation[cells == LAKE] = SEA_SHELF
    rugged[wet] = 0

    # Rivers, the lowest rank (the greatest river) winning where two share a cell; then volcanoes.
    flow = np.zeros(land.shape, dtype=np.uint8)
    by_rank = {}
    for feature in layers["ne_10m_rivers_lake_centerlines_scale_rank"]:
        props = feature["properties"]
        rank = props.get("scalerank")
        if props.get("featurecla") != "River" or rank is None or rank < 1:
            continue
        by_rank.setdefault(int(rank), []).extend(geometry_lines(feature["geometry"]))
    traced = {rank: region.trace(lines) & ~wet for rank, lines in by_rank.items()}
    # A sub-region's rivers are ranked from its own greatest: the first rank that runs any real
    # distance over its land becomes rank 2.
    first = 1
    if spec.get("local_rivers"):
        long_enough = [rank for rank in sorted(traced) if traced[rank].sum() >= size // 8]
        first = (long_enough[0] if long_enough else 2) - 1
    for rank in sorted(traced, reverse=True):
        if max(1, first) <= rank < first + RIVER_MAX_RANK:
            flow[traced[rank]] = rank - first + 1
    for _name, lon, lat in VOLCANOES:
        cell = region.cell_of(lon, lat)
        if cell is not None and land[cell] and cells[cell] != LAKE:
            flow[cell] |= VOLCANO

    # Crop to the land with a one-cell sea border; the generator adds its own ocean margin.
    ys, xs = np.nonzero(land)
    x0, x1 = max(0, xs.min() - 1), min(region.w - 1, xs.max() + 1)
    y0, y1 = max(0, ys.min() - 1), min(region.h - 1, ys.max() + 1)
    crop = (slice(y0, y1 + 1), slice(x0, x1 + 1))
    return {"class": cells[crop], "elevation": elevation[crop], "rugged": rugged[crop], "water": flow[crop]}


LAYERS = ["class", "elevation", "rugged", "water"]


def rle(cells):
    """Byte pairs (value, run), runs of 1 to 255, row-major."""
    flat = np.ascontiguousarray(cells, dtype=np.uint8).ravel()
    starts = np.concatenate([[0], np.nonzero(np.diff(flat))[0] + 1])
    lengths = np.diff(np.concatenate([starts, [len(flat)]]))
    values = flat[starts]
    pieces = (lengths + 254) // 255
    out_values = np.repeat(values, pieces)
    out_runs = np.full(len(out_values), 255, dtype=np.int64)
    last = np.cumsum(pieces) - 1
    out_runs[last] = lengths - (pieces - 1) * 255
    return np.column_stack([out_values, out_runs.astype(np.uint8)]).astype(np.uint8).ravel().tobytes()


def symbol(spec):
    return "".join(part.capitalize() for part in spec["id"].split("-"))


HEADER = [
    "// SPDX-License-Identifier: GPL-3.0-or-later",
    "// GENERATED by tools/world_atlas.py; do not edit. Regenerate with",
    "//   python3 tools/world_atlas.py",
    "// and bump the revision of every generator built on it (sim-diff fingerprints their maps).",
    "//",
    "// Sources: Natural Earth 1:10m vector data (public domain; naturalearthdata.com) for coasts,",
    "// lakes, rivers, glaciers and playas; ETOPO 2022 (NOAA NCEI, public domain) for elevation and",
    "// sea depth; the Köppen-Geiger maps of Beck et al. (2023), Scientific Data 10, 724 (CC BY 4.0)",
    "// for climate; and the Copernicus Global Land Service 100 m land cover map, epoch 2019",
    "// (Buchhorn et al. 2020, CC BY 4.0). See docs/map-generators/world-atlas.md.",
]


def emit_region(directory, spec, raster):
    height, width = raster["class"].shape
    lines = HEADER + [
        "//",
        "// %s: %d x %d cells, each layer run-length encoded as (value, run) byte pairs." % (spec["name"], width, height),
        '#include "WorldAtlas.h"',
        "namespace MapGeneration",
        "{",
        "namespace",
        "{",
    ]
    for layer in LAYERS:
        data = rle(raster[layer])
        lines.append("// %s: %d bytes encoded." % (layer, len(data)))
        lines.append("const unsigned char k%s[] = {" % layer.capitalize())
        for start in range(0, len(data), 32):
            lines.append("\t" + ",".join(map(str, data[start:start + 32])) + ",")
        lines.append("};")
    lines.append("} // namespace")
    lines.append("extern const AtlasRegion kAtlas%s;" % symbol(spec))
    lines.append('const AtlasRegion kAtlas%s = {"%s", %d, %d, {%s}};' % (
        symbol(spec), spec["id"], width, height,
        ", ".join("{k%s, sizeof k%s}" % (layer.capitalize(), layer.capitalize()) for layer in LAYERS)))
    lines.append("} // namespace MapGeneration")
    lines.append("")
    with open(os.path.join(directory, "WorldAtlasData%s.cpp" % symbol(spec)), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))


def emit_index(path):
    lines = HEADER + ['#include "WorldAtlas.h"', "namespace MapGeneration", "{"]
    for spec in REGIONS:
        lines.append("extern const AtlasRegion kAtlas%s;" % symbol(spec))
    lines.append("const AtlasRegion *const kAtlasRegions[] = {")
    for spec in REGIONS:
        lines.append("\t&kAtlas%s," % symbol(spec))
    lines.append("};")
    lines.append("const int kAtlasRegionCount = %d;" % len(REGIONS))
    lines.append("} // namespace MapGeneration")
    lines.append("")
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))


PALETTE = np.array([
    (30, 60, 120), (60, 120, 200), (150, 200, 100), (200, 210, 90), (20, 110, 50), (50, 140, 60),
    (40, 90, 70), (190, 180, 90), (200, 200, 130), (170, 160, 100), (235, 215, 150), (190, 150, 110),
    (235, 235, 220), (90, 140, 130), (170, 185, 170), (245, 248, 252),
], dtype=np.uint8)


def preview(directory, spec, raster):
    from PIL import Image
    os.makedirs(directory, exist_ok=True)
    cells, flow = raster["class"], raster["water"]
    picture = PALETTE[cells]
    picture[(flow & 0x7F) != 0] = (90, 150, 230)
    picture[(flow & VOLCANO) != 0] = (230, 40, 20)
    Image.fromarray(picture).save(os.path.join(directory, spec["id"] + "-class.png"))
    high = raster["elevation"].astype(np.int32)
    shade = np.where(high >= ELEVATION_LAND, 40 + (high - ELEVATION_LAND) * 215 // (len(ELEVATION_BANDS) - 1), 0)
    grey = np.stack([shade, shade, np.where(high < ELEVATION_LAND, 200 - high * 60, shade)], axis=-1).astype(np.uint8)
    Image.fromarray(grey).save(os.path.join(directory, spec["id"] + "-elevation.png"))
    Image.fromarray((raster["rugged"] * 36).astype(np.uint8)).save(os.path.join(directory, spec["id"] + "-rugged.png"))


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    shared = os.path.join(root, "src", "map", "generator", "shared")
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--cache", default=os.path.join(root, "artifacts", "world-atlas", "cache"))
    parser.add_argument("--output", default=shared, help="directory for the WorldAtlasData*.cpp files")
    parser.add_argument("--size", type=int, default=2048, help="cells across a region's land (default 2048)")
    parser.add_argument("--preview", help="directory for PNGs of each region's layers")
    parser.add_argument("--only", help="comma-separated region ids: draw (and write) only these")
    args = parser.parse_args()
    sources = (load_layers(args.cache), load_relief(args.cache), load_climate(args.cache),
               load_land_cover(args.cache))
    for spec in REGIONS:
        if args.only and spec["id"] not in args.only.split(","):
            continue
        print("drawing", spec["name"], file=sys.stderr)
        # Draw once, small, to learn how much of the box the land fills, then again so the land
        # itself, not the box, is `size` cells on its longer side: every region has the same detail.
        probe = draw(spec, sources, 256)["class"]
        raster = draw(spec, sources, int(args.size * spec.get("scale", 1.0)) * 256 // max(probe.shape))
        cells = raster["class"]
        counts = np.bincount(cells.ravel(), minlength=len(CLASSES))
        print("  %d x %d; %s; %s" % (
            cells.shape[1], cells.shape[0],
            ", ".join("%s %d" % (layer, len(rle(raster[layer]))) for layer in LAYERS),
            ", ".join("%s %d%%" % (CLASSES[k], 100 * counts[k] // cells.size)
                      for k in np.argsort(-counts) if counts[k] * 100 >= cells.size)), file=sys.stderr)
        if args.preview:
            preview(args.preview, spec, raster)
        emit_region(args.output, spec, raster)
    emit_index(os.path.join(args.output, "WorldAtlasData.cpp"))
    print("wrote", args.output, file=sys.stderr)


if __name__ == "__main__":
    main()
