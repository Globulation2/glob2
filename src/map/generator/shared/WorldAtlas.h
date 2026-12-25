// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <vector>
namespace MapGeneration
{
// Real geography, baked into the client: four small rasters per region, drawn by
// tools/world_atlas.py from Natural Earth (coasts, lakes, rivers, glaciers, salt flats), ETOPO 2022
// (elevation and sea depth), the Köppen-Geiger climate maps of Beck et al. and the Copernicus
// global land cover map, and compiled in as WorldAtlasData*.cpp. A generator fits a region onto
// its map with Raster.h and reads each tile's kind of land, height, ruggedness and water from the
// result; it never opens a file, so a map is a function of the request and the seed alone, the
// same on every platform.
//
// The atlas describes the world, not the game: it says where the Sahara is sand, where the
// Himalayas stand and how high, and the generator decides that a sand sea is dunes and a rugged
// crest a wall. Keep that translation in the generator (or a shared stage) so the same data can
// serve another design.

/// The kinds of land the atlas tells apart, in the order the data files encode them. Ocean is 0,
/// so a cell nothing was drawn on is sea.
enum class LandClass : unsigned char
{
	Ocean = 0,
	Lake = 1,       // a lake, or a river broad enough for a satellite to see as open water
	Plain = 2,      // grassland in a climate that waters it
	Cropland = 3,   // farmed land: the Nile valley, the Ganges plain, the corn belt
	Rainforest = 4, // closed tropical forest
	Forest = 5,     // temperate and subtropical forest
	Taiga = 6,      // boreal and high mountain conifer forest
	Savanna = 7,    // tropical grassland and open woodland
	Steppe = 8,     // dry grassland
	Shrubland = 9,  // scrub: the Karoo, the mulga, the chaparral
	SandDesert = 10, // flat desert: sand seas and gravel plains
	RockDesert = 11, // rugged or stony bare ground
	SaltFlat = 12,  // a playa
	Wetland = 13,   // marsh, swamp and delta
	Tundra = 14,    // moss, lichen and cold bare ground
	Ice = 15,       // ice cap, glacier and permanent snow
	Count = 16
};

/// The rasters a region holds, each one byte a cell.
enum class AtlasLayer : unsigned char
{
	Class = 0,     // a LandClass
	Elevation = 1, // land: kAtlasElevationLand + a band of kAtlasElevationMetres; water: an AtlasSea
	Rugged = 2,    // 0 to 7, a band of kAtlasRuggedMetres; 0 on water
	Water = 3,     // a river's rank in the low bits, kAtlasVolcanoFlag above them
	Count = 4
};

/// Sea depth bands, the Elevation layer's values on cells that are not land. A lake is Shelf.
enum class AtlasSea : unsigned char
{
	Shelf = 0, // to 200 m: the continental shelf
	Slope = 1, // to 2000 m
	Abyss = 2
};
/// A land cell's Elevation byte is this plus the index of the last threshold of
/// kAtlasElevationMetres at or below its mean height.
constexpr unsigned char kAtlasElevationLand = 8;
constexpr int kAtlasElevationMetres[] = {0,    50,   100,  200,  300,  400,  500,  600,  800,
										 1000, 1200, 1400, 1600, 1800, 2000, 2250, 2500, 2750,
										 3000, 3500, 4000, 4500, 5000, 5500, 6000};
constexpr int kAtlasElevationBands = int(sizeof kAtlasElevationMetres / sizeof kAtlasElevationMetres[0]);
/// A cell's Rugged byte is the index of the last of these at or below the difference between the
/// highest and the lowest ground within about ten kilometres of it: a plain or a plateau is 0 or
/// 1, hill country 2 or 3, a range's flank 4 or 5, an alpine crest 6 or 7.
constexpr int kAtlasRuggedMetres[] = {0, 100, 250, 500, 800, 1200, 1800, 2600};
/// The Water byte: a river's rank (1 is the Amazon, the Nile and their kind, kAtlasRiverRanks the
/// least river kept; 0 no river) under this mask, and a landmark volcano's flag.
constexpr unsigned char kAtlasRiverMask = 0x7F;
constexpr unsigned char kAtlasVolcanoFlag = 0x80;
constexpr int kAtlasRiverRanks = 6;

/// Land, as opposed to sea or lake, of a Class cell.
inline bool atlasLand(unsigned char cell)
{
	return LandClass(cell) != LandClass::Ocean && LandClass(cell) != LandClass::Lake;
}
/// A land cell's mean height in metres (its band's floor), or -1 for a water cell, of an
/// Elevation cell.
inline int atlasElevation(unsigned char cell)
{
	return cell < kAtlasElevationLand
			   ? -1
			   : kAtlasElevationMetres[cell - kAtlasElevationLand < kAtlasElevationBands
										   ? cell - kAtlasElevationLand
										   : kAtlasElevationBands - 1];
}
/// The rank of the river through a Water cell, 1 the greatest, 0 for none.
inline int atlasRiverRank(unsigned char cell)
{
	return cell & kAtlasRiverMask;
}
inline bool atlasVolcano(unsigned char cell)
{
	return (cell & kAtlasVolcanoFlag) != 0;
}

/// One layer of a region, run-length encoded as (value, run) byte pairs, row-major.
struct AtlasLayerData
{
	const unsigned char *encoded;
	unsigned encodedBytes;
};

/// One region of the atlas: its stable id ("africa"), its size in cells, and its layers in
/// AtlasLayer's order.
struct AtlasRegion
{
	const char *id;
	int width, height;
	AtlasLayerData layers[int(AtlasLayer::Count)];
};

/// The regions in the data files, in the builder's order (the six continents first).
extern const AtlasRegion *const kAtlasRegions[];
extern const int kAtlasRegionCount;

/// The region with this id, or nullptr.
const AtlasRegion *atlasRegion(const char *id);

/// One layer of a region decoded, width * height bytes row-major.
std::vector<unsigned char> decodeAtlas(const AtlasRegion &, AtlasLayer);
} // namespace MapGeneration
