// SPDX-License-Identifier: GPL-3.0-or-later
#include "ContinentsGenerator.h"
#include "Biomes.h"
#include "Contact.h"
#include "DesignCache.h"
#include "GenerationWorld.h"
#include "GenerationContext.h"
#include "Grid.h"
#include "Growth.h"
#include "HeightFieldLooks.h"
#include "Homes.h"
#include "Landmass.h"
#include "LatticeNoise.h"
#include "Morphology.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Points.h"
#include "Raster.h"
#include "Relief.h"
#include "Resources.h"
#include "Roads.h"
#include "Rock.h"
#include "Settlements.h"
#include "Sketch.h"
#include "TerrainGroupTable.h"
#include "Territories.h"
#include "Topology.h"
#include "Unit.h"
#include "WorldAtlas.h"
#include <algorithm>
#include <climits>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
using namespace MapGeneration;

// Continents: a real continent, drawn from the world atlas (WorldAtlas.h, baked by
// tools/world_atlas.py from Natural Earth, the ETOPO relief model, the Köppen-Geiger climate maps
// and the Copernicus land cover map), floating in an ocean that wraps round the torus. North
// America, South America, Africa, Europe, Asia or Oceania, at random or by choice, with the
// geography a player knows and the ground it is really made of: the Sahara is dunes and bare rock
// with the Nile a ribbon of loam through it, Siberia is taiga under tundra, ice lies on the high
// Arctic and the great ranges, the Amazon and the Congo are forest, the Great Lakes are deep, and the
// Himalayas, the Andes and the Alps are walls with a few passes. The colonies are dealt the best
// ground the continent has, as far from each other by land as it allows, and each is given what
// the geography left out.
//
// THIS IS A TOY, NOT A TOURNAMENT MAP. The geography is fixed, so no two colonies get the same
// ground, and the fairness is a best effort measured after the fact (StartQuality.h; the lobby
// keeps the best of several rolls) rather than a symmetry proved by construction. What it promises
// is that every colony can start (water in reach, a starter kit, room to build, a walk to every
// rival) and that the continent looks like itself.
//
// WHY IT PLAYS (docs/map-generators/game-rules-for-map-design.md):
// - Wheat and wood regrow only within the growth probe's reach of water or fertile ground, so the
//   rich land is the coasts, the lakeshores, the river banks and the farmed plains (loam), as it
//   is on Earth: the dry interior is finite reserves. A colony holds its water and fights for the
//   next.
// - A sand sea is sand: walkable, unbuildable, growing nothing. A rocky desert and the tundra are
//   barren ground: a colony can build there, and nothing will ever grow. Salt flats, marsh and
//   scree are rough ground: slow, and nothing stands on it. Ice wears down whoever crosses it.
// - A range's crest is rock nothing walks over, with passes cut at its lowest saddles wherever
//   ground would otherwise be closed off (Relief.h): the Himalayas are a border, not a quarry.
//   Its foothills are scree and grass under stone, which is where the quarries are.
// - A great river is a line of pure water, a barrier to walking, with a ford every so often
//   where the noise says so. Holding a ford is holding a crossing. Through desert its banks are
//   loam.
// - The ocean round the continent is the torus's seam, so a continent never meets itself across
//   the wrap; beyond the shelf it is deep water, slow to swim and bare of algae. Islets out in it
//   (`islets`, off by default) are invented, not geography.
//
// THE STAGES. The atlas region is fitted into the map with a sea margin and resampled to a corner
// grid (kind of land by majority, height and ruggedness by mean, rivers by their greatest rank);
// slivers, specks and islets too small to build on are cleaned off; kinds of land become one
// canonical terrain per rule (the mechanics sketch), ranges are walled and their passes cut,
// rivers are drawn and forded; then the colonies' sites are spread over the mainland by walking
// distance and walked to the middle of their ground, each dry site is given a pond, beaches are
// laid, the sea is deepened, and every vertex is given its look (the artwork of its kind of land,
// which never changes a rule). On the written map every kind of land is furnished with its biome
// kit (Biomes.h), every colony gets a starter kit, the routes between colonies are opened through
// forest, scree and across rivers, and the crop guarantee has the last word.
namespace
{
// The sea kept round the continent on every side, as a share of the map's shorter side, and its
// floor: the torus's seam is open water, a beach fits, and an islet's moat has somewhere to be.
// 4 tiles on a 128 map, 8 on a 256, 16 on a 512.
constexpr int kMarginDivisor = 32;
constexpr int kMarginMinimum = 3;
// A colony's site needs a square of pure grass this many tiles out on every side: a 4x4 swarm with
// its two-tile clearing is 8 wide, so 4 out (a 9x9 square) holds it with a tile to spare. On a
// crowded small map the search relaxes to 3 and then 2 (a 5x5 square, the swarm and a ring for its
// workers) rather than refusing, and says so in the telemetry. The square is the colony's own
// whatever the territories do, so a swarm always fits.
constexpr int kSiteRoom = 4;
constexpr int kSiteRoomFloor = 2;
// Two sites must be at least this far apart by walking: two 9x9 squares side by side is 9, and a
// few tiles more keeps a kit's patches from landing in the neighbour's square. Below it the room
// relaxes to make more candidates; a spread that cannot reach even two squares' width plus one
// (2 * room + 1, so the squares never overlap) fails the request.
constexpr int kSiteSpacing = 12;
// Rivers by the continent's size on the map (its footprint's longer side, in tiles): a river is a
// scar three tiles wide (water and its two beaches) whatever the map's size, so a small map draws
// none (on a 128 map the scars would take more land than the lakes do), a middling one the
// greatest (atlas ranks 1 to kRiverRanksSmall: the Amazon, the Nile, the Mississippi and their
// kind) and a large one a rank more. At kWideRiverFootprint and up the very greatest (rank 1) are
// two tiles of water wide.
constexpr int kRiverFootprint = 160;
constexpr int kRiverRanksSmall = 2;
constexpr int kRiverFootprintLarge = 400;
constexpr int kRiverRanksLarge = 3;
constexpr int kWideRiverFootprint = 400;
// Mountains (atlas bands, WorldAtlas.h). A crest is ground a range would wall: very rugged
// (kCrestRugged: 1200 m and more between ridge and valley floor), or rugged and high
// (kCrestRuggedHigh at kCrestBand, 2000 m, and up). A plateau, however high, is neither: Tibet is
// crossed, the Himalayas are not. Foothills are the hill country round and between: rugged
// (kFoothillRugged) above kFoothillBand (500 m), half of it scree by a noise field, the rest the
// grass the range's stone stands on.
constexpr int kCrestRugged = 5;
constexpr int kCrestRuggedHigh = 4;
constexpr int kCrestBand = 14;
constexpr int kFoothillRugged = 4;
constexpr int kFoothillBand = 6;
// A pass is five tiles wide (radius 2): three of open ground between the rock's own ragged
// corners. Ground a range closes off is given a pass when it is at least a 1/kPocketDivisor of
// the map (and kPocketMinimum tiles); a smaller pocket joins the range.
constexpr int kPassRadius = 2;
constexpr int kPocketDivisor = 800;
constexpr int kPocketMinimum = 40;
// Above these bands (4000 m, 2500 m) a crest is glacier and barren ground is shale.
constexpr int kGlacierBand = 20;
constexpr int kShaleBand = 16;
// Deep water starts four tiles from land (two whole tiles of shallows on every shore for beaches,
// algae and swimmers) and only where the atlas says the sea has left the shelf, or in a lake; a
// core smaller than twelve vertices is not drawn.
constexpr int kDeepReach = 4;
constexpr int kDeepLeast = 12;
// A loam levee lies two or three vertices from a river's water (the beach takes the first) on the
// banks of rivers of the first kLeveeRanks ranks, where they cross desert.
constexpr int kLeveeNearest = 2;
constexpr int kLeveeFarthest = 3;
constexpr int kLeveeRanks = 2;
// A volcano: a core of lava (vertices within kLavaRadius) in an apron of ash (kAshRadius), drawn
// only when the continent is at least kVolcanoFootprint tiles across.
constexpr int kLavaRadius = 1;
constexpr int kAshRadius = 4;
constexpr int kVolcanoFootprint = 200;
// Lone rocks (termite mounds on the savanna, hoodoos in the rocky desert): one vertex each, which
// blocks nothing and spoils four tiles for building, at the low points of a noise field at least
// this far apart.
constexpr int kLoneRockSpacing = 9;
// REPLACED-RIVER-RULE
// Sites are walked to the middle of their territories this many times: the first spread puts a
// site at the edge of its ground (it was chosen for being far from the others) and two rounds are
// enough for the territories to settle; more just wobbles. A round that brings the closest pair
// of colonies nearer than this share of the spread's spacing is undone: room on every side is
// worth a shorter walk to the neighbours, but not one half as long (on a 256 map the spread's 80
// to 130 steps came down to 43 to 58 with unguarded rounds, which is a rush, not a choice).
constexpr int kRecentreRounds = 2;
constexpr int kRecentreKeepPercent = 70;
// A candidate site is judged by the fertile farmable grass within this many tiles of it: pure
// grass of the plain, forest and steppe kinds where a crop has at least kFertileChance (of
// Fertility::kScale) of regrowing, the ground a colony's first buildings and fields go on and keep
// going on. The better half of the candidates by that count is kept when it still holds two per
// colony and still spreads; otherwise every candidate competes. In the first playtest (2026-09-15,
// 4 colonies at 256, nicowar and maxima) the colonies eliminated first had started on 25 to 60
// building sites within their catchment (a site in a mountain range, where the scree then took
// 40% of the ground, or on a cramped cape) or on ground whose crops could not regrow; counting
// grass alone moved the sites inland, away from the water, and traded the one for the other.
constexpr int kRoomRadius = 10;
constexpr std::uint32_t kFertileChance = 400;
// No site within this many tiles of a river: a river is a barrier with a ford every dozen tiles,
// and a colony inside a loop of one (the Amazon's confluences, tuning run 2026-09-15) had 394
// tiles within its 24-step catchment where the fertile grass count round it said a thousand. The
// count sees ground; it does not see that a unit cannot get there.
constexpr int kRiverClearance = 6;
// The fertile half of the squares is where colonies go while spreading them there keeps this
// percentage of the spacing every square would give.
constexpr int kChoosySpread = 70;
// A colony's home ground: the farmable land within this many tiles of its site (a 29x29 square)
// is furnished as farmland whatever kind of land it is.
constexpr int kHomeGround = 14;
// A site must have room a unit can reach: at least this many walkable tiles within the 24 steps a
// young colony works in (StartQuality's catchment), on the bare sketch. The fertile grass count
// sees ground and not the way to it; a site between two river arms or on a cape can score well
// and still box its colony in (the Amazon's western loop left one with 443 tiles of catchment on
// the finished map against 1200 to 2000 for the others). A pick that fails this is skipped for
// the next farthest that passes; a spread in which none passes keeps the farthest anyway.
constexpr int kCatchmentSteps = 24;
constexpr int kCatchmentFloor = 900;
// A site's crops must be able to regrow: the mean growth chance (Fertility::kScale) over the
// square kRoomRadius round it must reach this floor at 100% oases, or a pond is dug for it, up to
// kPondsPerColony ponds. In that playtest every colony that started under about 2000 stalled once
// its kit was cut, and colonies above 2500 grew; the floor scales with `oases`, so 0 never digs
// and 200 waters a start twice as well.
constexpr std::uint32_t kFertilityFloor = 2500;
constexpr int kPondsPerColony = 3;
// A pond: this many water corners (about 20 pure tiles once the beach is laid, which waters a
// 30-tile square), dug 6 to 11 steps from the site; the next pond, when the last was not enough,
// two steps farther out each time so it lands beyond the first. 6 keeps the pond's beach (one
// corner out) clear of the swarm's clearing (4 out); the third band's 15 keeps the whole pond
// within the growth probe's reach of the swarm and the kit. Twenty-four corners and two ponds
// left a third of dry starts under the floor (bulk study, 2026-09-15).
constexpr int kPondCorners = 32;
constexpr int kPondNearest = 6;
constexpr int kPondFarthest = 11;
constexpr int kSecondPondStep = 2;
// Two clearings round a home. Within kFieldClearing (an 11x11 square) no ambient deposit is
// planted at all, fields included: on a fertile river bank the farmland kit's fields filled the
// home square itself and left a colony fifteen building sites (tuning run, 2026-09-15); the
// starter kit's own patches still go there. Within kHomeClearing (17x17) the ambient cover (a
// forest's wood, a range's scree) is not planted either, though fields are: room for a colony's
// first buildings before it cuts. The swarm's own two-tile clearing keeps everything off.
constexpr int kFieldClearing = 5;
constexpr int kHomeClearing = 8;
// Every colony's starter kit, unscaled whatever the amounts say: a colony must be able to start.
constexpr int kHomeRadius = 14;
constexpr int kKitWheat = 20, kKitWood = 16, kKitQuarry = 1;
// Fords: a river tile becomes a sand ford where a noise field of this period peaks within this
// radius along the river, so fords come about a period apart and never two together.
constexpr int kFordPeriod = 24;
constexpr int kFordSpacing = 12;
// The coast cleaning: islands under 12 tiles and pools under 6 vanish, land two tiles wide goes.
constexpr CoastCleaning kCoastCleaning{12, 6, 1};
// Islets in the open ocean: one per this much sea, tried this many times each, with this much
// water between an islet and any coast so it is only ever reached by swimming.
constexpr int kSeaPerIslet = 5000;
constexpr int kIsletAttempts = 40;
constexpr double kIsletMoat = 6;
// Routes between colonies: a clearable deposit costs three steps to cut, stone six (a pass is
// worth a long detour, but not any detour), water ten (a ford is the last resort). The lane cut is
// three wide (radius 1) so a column can use it.
constexpr StepCosts kRouteCosts{1, 3, 6, 10, -1};
constexpr int kRouteRadius = 1;

// The regions, in the order of the `continent` control's choices after Random: the six continents,
// then the sub-regions, appended so a saved setting keeps its meaning. An archipelago's colonies
// may stand on different islands: nobody walks from Honshu to Hokkaido, and a map of Japan that
// put every colony on Honshu would not be Japan.
struct RegionChoice
{
	const char *id;
	bool archipelago;
};
constexpr RegionChoice kRegionChoices[] = {
	{"north-america", false}, {"south-america", false},   {"africa", false},
	{"europe", false},        {"asia", false},            {"oceania", false},
	{"mediterranean", false}, {"british-isles", true},    {"scandinavia", false},
	{"iberia", false},        {"middle-east", false},     {"japan", true},
	{"malay-archipelago", true}, {"new-zealand", true},   {"india", false},
	{"central-america", false}};
constexpr int kRegions = int(sizeof kRegionChoices / sizeof kRegionChoices[0]);
constexpr int kContinents = 6;
// The shorter side of the smallest map Random gives a sub-region.
constexpr int kSubRegionSide = 256;

struct Layout
{
	Torus t{1, 1};
	const AtlasRegion *region = nullptr;
	bool archipelago = false;           // colonies may stand on different islands
	RasterFit fit;
	int footprint = 0;                  // the continent's longer side on the map, in tiles
	std::vector<unsigned char> corners; // each terrain vertex's LandClass
	std::vector<unsigned char> height;  // each vertex's elevation band (0 at sea)
	std::vector<unsigned char> rugged;  // each vertex's ruggedness band
	std::vector<unsigned char> crest;    // tiles of a range's wall
	std::vector<unsigned char> pass;     // tiles cut through a wall
	std::vector<unsigned char> foothill; // tiles of hill country: scree and stone
	std::vector<unsigned char> ash;      // vertices of a volcano's apron
	std::vector<unsigned char> river;   // corners under a river
	std::vector<unsigned char> ford;    // river corners turned to sand
	TerrainSketch terrain;              // the mechanics: one canonical terrain per rule, beaches laid
	TerrainSketch looks;                // the artwork over it (composeLooks), 0 where none
	std::vector<unsigned char> pond;    // corners dug for colonies
	std::vector<unsigned char> noCover;  // the home clearings, where ambient cover is not planted
	std::vector<unsigned char> noFields; // the inner clearings, where no ambient deposit goes
	std::vector<unsigned char> mainland; // the tiles every colony stands on (walkable, one piece)
	std::vector<int> sites;              // each colony's site tile, dealt
	std::vector<int> territory;          // each tile's colony, -1 for none
	std::vector<Island> islets;
	int siteRoom = kSiteRoom;
	std::string failure;
};

/// The canonical terrain of a class's rule group, before the noise that mixes some classes: lakes
/// and sea are water; a sand sea is sand; rocky desert and tundra are barren ground (buildable,
/// growing nothing); a salt flat and a marsh are rough; an ice cap is ice; everything else is
/// grass, and gets its character from its look and from what is planted on it.
TerrainType mechanicOf(LandClass c)
{
	switch (c)
	{
	case LandClass::Ocean:
	case LandClass::Lake:
		return WATER;
	case LandClass::SandDesert:
		return SAND;
	case LandClass::RockDesert:
	case LandClass::Tundra:
		return DIRT;
	case LandClass::SaltFlat:
	case LandClass::Wetland:
		return MUD;
	case LandClass::Ice:
		return ICE;
	default:
		return GRASS;
	}
}
// Every look below shares the rules of the mechanic it is painted over (composeLooks refuses one
// that does not, so a slip would show as plain ground rather than change a rule).
static_assert(terrainGroup(MUD) == TerrainGroup::Rough && terrainGroup(SCREE) == TerrainGroup::Rough &&
				  terrainGroup(HARDPAN) == TerrainGroup::Rough && terrainGroup(MUDFLAT) == TerrainGroup::Rough &&
				  terrainGroup(PUMICE) == TerrainGroup::Rough,
			  "Rough looks");
static_assert(terrainGroup(DIRT) == TerrainGroup::Barren && terrainGroup(TUNDRA) == TerrainGroup::Barren &&
				  terrainGroup(ARCTIC_TUNDRA) == TerrainGroup::Barren &&
				  terrainGroup(WEATHERED_SANDSTONE) == TerrainGroup::Barren &&
				  terrainGroup(LATERITE) == TerrainGroup::Barren && terrainGroup(SHALE) == TerrainGroup::Barren &&
				  terrainGroup(VOLCANIC_ASH) == TerrainGroup::Barren,
			  "Barren looks");
static_assert(terrainGroup(ICE) == TerrainGroup::Ice && terrainGroup(DEEP_SNOW) == TerrainGroup::Ice &&
				  terrainGroup(WIND_SWEPT_SNOW) == TerrainGroup::Ice && terrainGroup(GLACIER_ICE) == TerrainGroup::Ice,
			  "Ice looks");
static_assert(terrainGroup(CLIFFS) == TerrainGroup::Obstacles && terrainGroup(GRANITE_TORS) == TerrainGroup::Obstacles &&
				  terrainGroup(GLACIER) == TerrainGroup::Obstacles && terrainGroup(ICEFALL) == TerrainGroup::Obstacles &&
				  terrainGroup(SANDSTONE_BENCHES) == TerrainGroup::Obstacles,
			  "Obstacle looks");
static_assert(terrainGroup(LOAM) == TerrainGroup::Fertile && terrainGroup(MOSS) == TerrainGroup::Fertile &&
				  terrainGroup(RIDGE_ROCK) == TerrainGroup::Ridges && terrainGroup(TERMITE_MOUNDS) == TerrainGroup::Ridges &&
				  terrainGroup(HOODOOS) == TerrainGroup::Ridges && terrainGroup(LAVA) == TerrainGroup::Lava &&
				  terrainGroup(MOLTEN_LAVA_POOL) == TerrainGroup::Lava &&
				  terrainGroup(DEEP_WATER) == TerrainGroup::DeepWater && terrainGroup(DARK_WATER) == TerrainGroup::DeepWater,
			  "Fertile, ridge, lava and deep water looks");

/// The classes whose ground a colony farms: where a site's fertile grass is counted.
bool farmedClass(LandClass c)
{
	switch (c)
	{
	case LandClass::Plain:
	case LandClass::Cropland:
	case LandClass::Rainforest:
	case LandClass::Forest:
	case LandClass::Taiga:
	case LandClass::Savanna:
	case LandClass::Steppe:
		return true;
	default:
		return false;
	}
}
/// Desert: where a great river's banks are loam, the only crop land for days.
bool dryClass(LandClass c)
{
	switch (c)
	{
	case LandClass::SandDesert:
	case LandClass::RockDesert:
	case LandClass::SaltFlat:
		return true;
	default:
		return false;
	}
}

/// The tiles all four of whose corners are of class `c`: what the map draws as that kind of land,
/// as pureTiles reads a sketch. A sketch of GRASS on the class's corners and WATER elsewhere asks
/// pureTiles the question directly.
std::vector<unsigned char> classTiles(const std::vector<unsigned char> &corners, const Torus &t,
									  LandClass c)
{
	TerrainSketch sketch(corners.size(), WATER);
	for (size_t i = 0; i < corners.size(); ++i)
		if (LandClass(corners[i]) == c)
			sketch[i] = GRASS;
	return pureTiles(sketch, t, GRASS);
}

// The whole layout as a pure function of the request and the context's streams: validateWorld
// builds it again and checks the finished map against it.
Layout designAfresh(const GenerationRequest &request, GenerationContext &context)
{
	const ContinentsOptions o(request);
	Layout L;
	L.t = {1 << request.wDec, 1 << request.hDec};
	const Torus &t = L.t;
	const int n = t.size(), teams = std::max(1, request.nbTeams);

	// The continent: the one asked for, or one drawn from its own stream so the choice never
	// shifts the draws the rest of the design makes.
	// Random draws among all the regions on a map with room for a sub-region (they are mostly sea:
	// in the sweep of 2026-12-24 every refusal was on a map under 256 tiles), among the continents
	// on a smaller one.
	const int drawn = std::min(t.w, t.h) >= kSubRegionSide ? kRegions : kContinents;
	const int which = o.continent > 0 ? std::min(o.continent - 1, kRegions - 1)
									  : int(context.bounded("continents-choice", drawn));
	L.region = atlasRegion(kRegionChoices[which].id);
	L.archipelago = kRegionChoices[which].archipelago;
	if (!L.region)
	{
		L.failure = "The world atlas has no such continent.";
		return L;
	}
	context.telemetry.choice("continents.region", L.region->id);

	// Fit it into the map inside the sea margin, turned when that makes it larger and the player
	// allows. The fit is in terrain vertices, which the sketch is drawn in.
	const int margin = std::max(kMarginMinimum, std::min(t.w, t.h) / kMarginDivisor);
	L.fit = fitRaster(L.region->width, L.region->height, t.w, t.h, margin, o.orientation == 0);
	if (L.fit.width <= 0 || L.fit.height <= 0)
	{
		L.failure = "The map is too small to hold a continent.";
		return L;
	}
	L.footprint = std::max(L.fit.width, L.fit.height);
	context.telemetry.measure("continents.fit.turned", L.fit.turned);
	context.telemetry.measure("continents.fit.footprint", L.footprint);
	// Kind of land by majority (sea wins a tie, so shrinking never fattens a coast).
	L.corners = resampleMajority(decodeAtlas(*L.region, AtlasLayer::Class), L.fit, t,
								 (unsigned char)LandClass::Ocean, 0xFF);
	// Height: the mean band of a tile's land cells; and whether its water has left the shelf (the
	// open ocean outside the footprint has).
	const std::vector<unsigned char> elevationCells = decodeAtlas(*L.region, AtlasLayer::Elevation);
	L.height = resampleRaster(elevationCells, L.fit, t, 0,
							  [](const std::vector<unsigned char> &cells)
							  {
								  int sum = 0, count = 0;
								  for (unsigned char c : cells)
									  if (c >= kAtlasElevationLand)
									  {
										  sum += c - kAtlasElevationLand;
										  ++count;
									  }
								  return (unsigned char)(count ? (sum + count / 2) / count : 0);
							  });
	const auto seaAtLeast = [&](AtlasSea depth)
	{
		return resampleRaster(elevationCells, L.fit, t, 1,
							  [depth](const std::vector<unsigned char> &cells)
							  {
								  int wet = 0, deep = 0;
								  for (unsigned char c : cells)
									  if (c < kAtlasElevationLand)
									  {
										  ++wet;
										  deep += c >= (unsigned char)depth;
									  }
								  return (unsigned char)(wet > 0 && deep * 2 >= wet);
							  });
	};
	const std::vector<unsigned char> offShelf = seaAtLeast(AtlasSea::Slope);
	const std::vector<unsigned char> abyss = seaAtLeast(AtlasSea::Abyss);
	// Ruggedness: halfway between a tile's mean and its most rugged cell, so a crest a few cells
	// wide still reads as one on a small map.
	L.rugged = resampleRaster(decodeAtlas(*L.region, AtlasLayer::Rugged), L.fit, t, 0,
							  [](const std::vector<unsigned char> &cells)
							  {
								  int sum = 0, most = 0;
								  for (unsigned char c : cells)
								  {
									  sum += c;
									  most = std::max(most, int(c));
								  }
								  return (unsigned char)((sum / int(cells.size()) + most + 1) / 2);
							  });
	// Rivers: a tile's greatest river (lowest rank), 0 for none; and volcanoes.
	const std::vector<unsigned char> waterCells = decodeAtlas(*L.region, AtlasLayer::Water);
	const std::vector<unsigned char> riverRank =
		resampleRaster(waterCells, L.fit, t, 0,
					   [](const std::vector<unsigned char> &cells)
					   {
						   int best = 0;
						   for (unsigned char c : cells)
							   if (atlasRiverRank(c) && (best == 0 || atlasRiverRank(c) < best))
								   best = atlasRiverRank(c);
						   return (unsigned char)best;
					   });
	const std::vector<unsigned char> volcano = resampleAny(waterCells, L.fit, t, kAtlasVolcanoFlag);
	const int riverRanks = !o.rivers || L.footprint < kRiverFootprint
							   ? 0
							   : L.footprint < kRiverFootprintLarge ? kRiverRanksSmall : kRiverRanksLarge;
	const bool rivers = riverRanks > 0;
	if (o.rivers && !rivers)
		context.telemetry.fallback("continents.rivers.omitted",
								   "Map too small for a river's three-tile scar");

	// Clean the coast: what the majority resampling left as slivers, specks and islets nothing fits
	// on goes, and filled pools take the land round them. Lakes are cleaned with the sea (a lake
	// two tiles wide is beach and nothing else); rivers are drawn afterwards, so the cleaning
	// never eats them.
	std::vector<unsigned char> land(size_t(n), 0);
	for (int i = 0; i < n; ++i)
		land[i] = atlasLand(L.corners[i]);
	const std::vector<unsigned char> cleaned = cleanLandmass(t, land, kCoastCleaning);
	std::vector<unsigned char> filled(size_t(n), 0);
	int dropped = 0;
	for (int i = 0; i < n; ++i)
	{
		if (land[i] && !cleaned[i])
		{
			L.corners[i] = (unsigned char)LandClass::Ocean;
			++dropped;
		}
		else if (!land[i] && cleaned[i])
			filled[i] = 1;
	}
	L.corners = inheritLabels(t, L.corners, filled, (unsigned char)LandClass::Plain);
	// Vertices the cleaning dropped are shelf sea, not whatever lay under them.
	for (int i = 0; i < n; ++i)
		if (!cleaned[i])
			L.height[i] = L.rugged[i] = 0;
	context.telemetry.measure("continents.coast.corners-dropped", dropped);
	context.telemetry.measure("continents.coast.corners-filled",
							  std::count(filled.begin(), filled.end(), 1));

	// The mechanics: one canonical terrain per rule. Classes that are a mixture are mixed by a
	// noise field in patches a dozen tiles across: a marsh is mud between moss-grown loam, the
	// tundra barren ground with pockets of moor, scrub dry grass between bare earth, and a share
	// of the farmed plains is loam.
	L.terrain.assign(size_t(n), WATER);
	const std::vector<int> patch = periodicNoise(t.w, t.h, 12, context.stream("continents-ground"));
	const auto patchCut = [&](LandClass kind, int percent)
	{
		std::vector<int> levels;
		for (int i = 0; i < n; ++i)
			if (LandClass(L.corners[i]) == kind)
				levels.push_back(patch[i]);
		return levels.empty() ? 0 : percentile(levels, percent);
	};
	const int marshCut = patchCut(LandClass::Wetland, 50), moorCut = patchCut(LandClass::Tundra, 72),
			  scrubCut = patchCut(LandClass::Shrubland, 65), loamCut = patchCut(LandClass::Cropland, 65);
	for (int i = 0; i < n; ++i)
	{
		const LandClass c = LandClass(L.corners[i]);
		TerrainType m = mechanicOf(c);
		if (c == LandClass::Wetland && patch[i] >= marshCut)
			m = LOAM;
		else if (c == LandClass::Tundra && patch[i] >= moorCut)
			m = GRASS;
		else if (c == LandClass::Shrubland && patch[i] >= scrubCut)
			m = DIRT;
		else if (c == LandClass::Cropland && patch[i] >= loamCut)
			m = LOAM;
		L.terrain[i] = m;
	}

	// The rivers' tiles: those whose river is great enough for this map, bridged at their diagonal
	// steps so a unit cannot slip between two tiles that touch only at a corner; the very greatest
	// a second tile wide on a large map. Only on land: at sea a river is the sea.
	std::vector<unsigned char> riverTiles(size_t(n), 0);
	for (int i = 0; i < n; ++i)
		riverTiles[i] = riverRank[i] && riverRank[i] <= riverRanks && cleaned[i];
	riverTiles = bridgeDiagonals(t, riverTiles);
	if (L.footprint >= kWideRiverFootprint)
	{
		const std::vector<unsigned char> narrow = riverTiles;
		for (int i = 0; i < n; ++i)
			if (narrow[i] && riverRank[i] == 1)
			{
				const int x = t.remainderX(i), y = i / t.w;
				for (const int wide : {t.at(x + 1, y), t.at(x, y + 1), t.at(x + 1, y + 1)})
					riverTiles[wide] = riverTiles[wide] || cleaned[wide];
			}
	}

	// The ranges. Crests and foothills from the relief; walls from the crests, with a pass cut at
	// the lowest saddle wherever ground would be closed off (wallRanges), which is what keeps a
	// continent one piece of ground; scree over half the foothills. With `mountains` off a range
	// is foothills throughout. A river keeps its own tiles and one either side: it runs through a
	// range in a gorge, and a gorge is not a wall.
	L.crest.assign(size_t(n), 0);
	L.pass.assign(size_t(n), 0);
	L.foothill.assign(size_t(n), 0);
	{
		const std::vector<unsigned char> gorge = dilate(t, riverTiles, 1);
		std::vector<unsigned char> crest(size_t(n), 0), solid(size_t(n), 0);
		std::vector<int> heights(size_t(n), 0);
		for (int i = 0; i < n; ++i)
		{
			const bool dry = cleaned[i] && atlasLand(L.corners[i]);
			solid[i] = dry;
			heights[i] = L.height[i];
			const bool high = L.rugged[i] >= kCrestRugged ||
							  (L.rugged[i] >= kCrestRuggedHigh && L.height[i] >= kCrestBand);
			const bool hilly = L.rugged[i] >= kFoothillRugged && L.height[i] >= kFoothillBand;
			crest[i] = dry && high && o.mountains && !gorge[i];
			L.foothill[i] = dry && (high || hilly) && !crest[i];
		}
		// Ground is the land whose four corners are land: what a wall of tiles stands on.
		const std::vector<unsigned char> ground = erode(t, solid, 1);
		const RangeWalls walls =
			wallRanges(t, crest, ground, heights, kPassRadius, std::max(kPocketMinimum, n / kPocketDivisor));
		L.crest = walls.wall;
		L.pass = walls.pass;
		for (int i = 0; i < n; ++i)
			L.foothill[i] = (L.foothill[i] || (crest[i] && !walls.wall[i] && !walls.pass[i])) && solid[i];
		context.telemetry.measure("continents.ranges.wall-tiles", std::count(L.crest.begin(), L.crest.end(), 1));
		context.telemetry.measure("continents.ranges.passes", walls.passes);
		context.telemetry.measure("continents.ranges.pocket-tiles", walls.pocketTiles);
		const std::vector<int> stones = periodicNoise(t.w, t.h, 6, context.stream("continents-scree"));
		std::vector<int> levels;
		for (int i = 0; i < n; ++i)
			if (L.foothill[i])
				levels.push_back(stones[i]);
		const int screeCut = levels.empty() ? 0 : percentile(levels, 50);
		for (int i = 0; i < n; ++i)
			if (L.foothill[i] && stones[i] >= screeCut && L.terrain[i] != WATER)
				L.terrain[i] = MUD;
		const std::vector<unsigned char> rock = rockVertices(t, L.crest);
		const std::vector<unsigned char> paved = tileCorners(t, L.pass);
		for (int i = 0; i < n; ++i)
		{
			if (rock[i])
				L.terrain[i] = CLIFFS;
			else if (paved[i] && L.terrain[i] != WATER)
				L.terrain[i] = TRAIL;
		}
	}

	// Volcanoes: a core of lava in an apron of ash, on land, clear of the ranges' rock.
	L.ash.assign(size_t(n), 0);
	if (L.footprint >= kVolcanoFootprint)
	{
		int cones = 0;
		for (int i = 0; i < n; ++i)
		{
			if (!volcano[i] || !cleaned[i] || L.ash[i])
				continue;
			++cones;
			const int x = t.remainderX(i), y = i / t.w;
			for (int dy = -kAshRadius; dy <= kAshRadius; ++dy)
				for (int dx = -kAshRadius; dx <= kAshRadius; ++dx)
				{
					const int c = t.at(x + dx, y + dy);
					if (dx * dx + dy * dy > kAshRadius * kAshRadius || !cleaned[c] ||
						L.terrain[c] == WATER || L.terrain[c] == CLIFFS || L.terrain[c] == TRAIL)
						continue;
					L.ash[c] = 1;
					L.terrain[c] = std::max(std::abs(dx), std::abs(dy)) <= kLavaRadius ? LAVA : DIRT;
				}
		}
		context.telemetry.measure("continents.volcanoes", cones);
	}

	// The rivers themselves: a river tile's four corners turn to water, so the river is a line of
	// pure water tiles (one water corner alone makes only shore, which stops nothing).
	L.river.assign(size_t(n), 0);
	L.ford.assign(size_t(n), 0);
	int riverCount = 0;
	if (rivers)
	{
		// Fords where a noise field peaks along the river, at least kFordSpacing apart: a river
		// with no ford would cut the mainland in two for good (until swimming), and one forded
		// everywhere would be no river.
		const std::vector<int> ripple =
			periodicNoise(t.w, t.h, kFordPeriod, context.stream("continents-fords"));
		std::vector<int> valley(size_t(n), 0);
		for (int i = 0; i < n; ++i)
			valley[i] = riverTiles[i] ? -ripple[i] : 1 << 20;
		const std::vector<int> lowest = windowMinimum(t, valley, kFordSpacing);
		for (int i = 0; i < n; ++i)
		{
			if (!riverTiles[i])
				continue;
			++riverCount;
			const bool ford = valley[i] == lowest[i];
			const int x = t.remainderX(i), y = i / t.w;
			for (int dy = 0; dy <= 1; ++dy)
				for (int dx = 0; dx <= 1; ++dx)
				{
					const int c = t.at(x + dx, y + dy);
					if (LandClass(L.corners[c]) == LandClass::Ocean ||
						LandClass(L.corners[c]) == LandClass::Lake)
						continue;
					if (ford)
						L.ford[c] = 1;
					else
					{
						L.river[c] = 1;
						L.terrain[c] = WATER;
					}
				}
		}
		// A ford is sand: walkable, and it keeps its corners out of the river.
		for (int i = 0; i < n; ++i)
			if (L.ford[i] && !L.river[i])
				L.terrain[i] = SAND;
		// Levees: through desert the banks of the greatest rivers are loam, buildable crop
		// land that waters itself, two or three vertices from the water. The Nile is a dark
		// ribbon through the sand.
		std::vector<unsigned char> great(size_t(n), 0);
		for (int i = 0; i < n; ++i)
			great[i] = L.river[i] && riverRank[i] && riverRank[i] <= kLeveeRanks;
		const std::vector<int> fromRiver = stepsFrom(t, great);
		const std::vector<int> fromWater = stepsFrom(t, L.river);
		int levee = 0;
		for (int i = 0; i < n; ++i)
		{
			const TerrainType m = TerrainType(L.terrain[i]);
			if (fromRiver[i] < 0 || fromRiver[i] > kLeveeFarthest || fromWater[i] < kLeveeNearest ||
				L.ford[i] || !dryClass(LandClass(L.corners[i])) ||
				(m != GRASS && m != SAND && m != DIRT && m != MUD) || L.foothill[i] || L.ash[i])
				continue;
			L.terrain[i] = LOAM;
			++levee;
		}
		context.telemetry.measure("continents.rivers.levee-corners", levee);
	}
	context.telemetry.measure("continents.rivers.tiles", riverCount);
	context.telemetry.measure("continents.rivers.ford-corners",
							  std::count(L.ford.begin(), L.ford.end(), 1));

	// Islets in the open sea, before the beaches: prizes for whoever swims first (stockIslands). Off
	// by default since they are not on any map of the continent; a maintainer looking at Europe asked
	// where the ring of round islands came from.
	if (o.islets)
	{
		int sea = 0;
		for (int i = 0; i < n; ++i)
			sea += L.terrain[i] == WATER;
		const int wanted = sea / kSeaPerIslet;
		L.islets = raiseIslands(L.terrain, t, context,
								{"continents-islets", wanted, kIsletAttempts, kIsletMoat});
		context.telemetry.measure("continents.islets.wanted", wanted);
		context.telemetry.measure("continents.islets.actual", L.islets.size());
	}

	// Where a colony can stand: pure grass with room on every side, on the mainland. The mainland
	// is the largest piece of ground a unit can walk (anything but pure water) once rivers, which
	// are forded, and lakes, which are not, are in. Room relaxes from kSiteRoom down to the floor
	// when a small or ragged continent has too few roomy squares for its colonies.
	TerrainSketch beached = L.terrain;
	layBeaches(beached, t);
	// Home ground is pure grass or pure loam (a tile mixing the two is neither, and is not
	// buildable).
	std::vector<unsigned char> pureGrass = pureTiles(beached, t, GRASS);
	{
		const std::vector<unsigned char> pureLoam = pureTiles(beached, t, LOAM);
		for (int i = 0; i < n; ++i)
			pureGrass[i] = pureGrass[i] || pureLoam[i];
	}
	const auto walkable = walkableTiles(beached, t);
	// Islets are not the mainland even when they are the largest land: they must be excluded
	// before the largest piece is taken.
	std::vector<unsigned char> ground = walkable;
	for (const Island &islet : L.islets)
		for (int i : islet.tiles)
			ground[i] = 0;
	L.mainland = largestRegion(t, ground, GridNeighbors::Eight);
	// The ground the colonies are spread over. On an archipelago that is every island with a
	// colony's catchment of ground, and the spreading counts the sea between them as the swim it
	// is; elsewhere it is the mainland, by walking.
	std::vector<unsigned char> spread = walkable;
	if (L.archipelago)
	{
		const std::vector<int> piece = connectedRegions(ground, t.w, t.h, true, GridNeighbors::Eight);
		std::vector<int> tilesOf;
		for (int i = 0; i < n; ++i)
			if (piece[i] >= 0)
			{
				if (piece[i] >= int(tilesOf.size()))
					tilesOf.resize(size_t(piece[i]) + 1, 0);
				++tilesOf[piece[i]];
			}
		const std::vector<unsigned char> sea = pureTiles(beached, t, WATER);
		int islands = 0;
		for (int count : tilesOf)
			islands += count >= kCatchmentFloor;
		for (int i = 0; i < n; ++i)
		{
			L.mainland[i] = piece[i] >= 0 && tilesOf[piece[i]] >= kCatchmentFloor;
			spread[i] = walkable[i] || sea[i];
		}
		context.telemetry.measure("continents.mainland.islands", islands);
	}
	context.telemetry.measure("continents.mainland.tiles",
							  std::count(L.mainland.begin(), L.mainland.end(), 1));
	// The sites. Room relaxes from kSiteRoom down to the floor until a spread of `teams` sites at
	// least kSiteSpacing apart by walking is found; failing that, the roomiest spread whose squares
	// do not overlap is kept and the telemetry says so; failing even that, the request is refused.
	// Every level of room draws its own first sites, so the draws a request consumes depend only
	// on which levels it tried, and a validator replaying the design lands on the same sites.
	// The fertile farmable grass round every tile (windowCount), the measure a candidate is judged
	// by, from the crop growth field of the sketch as the game will draw it.
	const Fertility::Field startField = cropGrowthField(beached, t);
	std::vector<unsigned char> farmable(size_t(n), 0);
	for (int i = 0; i < n; ++i)
	{
		const LandClass c = LandClass(L.corners[i]);
		farmable[i] = pureGrass[i] && farmedClass(c) && !L.foothill[i] &&
					  startField.at(t.remainderX(i), i / t.w) >= kFertileChance;
	}
	const std::vector<int> roomAround = windowCount(t, farmable, kRoomRadius);
	// The candidates with `room`: every roomy square on the mainland, or with `choosy` only the
	// better half by fertile ground round them, so nobody starts in a range or on a cramped cape
	// while the plains stand empty. Empty when the choosy half would not hold two per colony.
	const std::vector<unsigned char> nearRiver = dilate(t, L.river, kRiverClearance);
	const auto candidatesWithRoom = [&](int room, bool choosy)
	{
		std::vector<unsigned char> square = erode(t, pureGrass, room);
		std::vector<int> scores;
		for (int i = 0; i < n; ++i)
		{
			square[i] = square[i] && L.mainland[i] && !nearRiver[i];
			if (square[i])
				scores.push_back(roomAround[i]);
		}
		if (!choosy)
			return std::make_pair(square, int(scores.size()));
		const int cut = scores.empty() ? 0 : percentile(scores, 50);
		std::vector<unsigned char> roomy(size_t(n), 0);
		int kept = 0;
		for (int i = 0; i < n; ++i)
		{
			roomy[i] = square[i] && roomAround[i] >= cut;
			kept += roomy[i];
		}
		if (kept < 2 * teams)
			return std::make_pair(std::vector<unsigned char>(), 0);
		return std::make_pair(roomy, kept);
	};
	// The least walk between any two sites, over walkable ground.
	const auto spacingOf = [&](const std::vector<int> &sites)
	{ return closestWalk(t, sites, spread); };
	std::vector<unsigned char> candidates;
	int bestSpacing = -1, bestRoom = 0;
	bool bestChoosy = false;
	std::vector<int> bestSites;
	std::vector<unsigned char> bestCandidates;
	// At each room both spreads are made: over the fertile half and over every square. The fertile
	// half is kept when it spreads at least kChoosySpread percent as wide as every square does: on a
	// continent that is mostly desert or scrub the fertile squares all lie in one basin, and four
	// colonies a dozen steps apart in the Congo is not Africa.
	for (int room = kSiteRoom; room >= kSiteRoomFloor && bestSpacing < kSiteSpacing; --room)
	{
		int roomSpacing[2] = {-1, -1};
		std::vector<int> roomSites[2];
		std::vector<unsigned char> roomSquares[2];
		for (const bool choosy : {true, false})
		{
			auto [squares, count] = candidatesWithRoom(room, choosy);
			if (choosy)
				context.telemetry.measure("continents.sites.candidates", count, room);
			if (count < teams)
				continue;
			const std::function<bool(int)> roomy = [&](int site)
			{
				const Flood reach = floodFrom(t, tileMask(t, {site}), walkable, kCatchmentSteps);
				return int(reach.visited.size()) >= kCatchmentFloor;
			};
			int rejected = 0;
			const std::vector<int> sites = farthestSites(t, squares, spread, teams, context,
														 "continents-sites", 6, &roomy, &rejected);
			if (int(sites.size()) < teams)
				continue;
			if (rejected > 0)
				context.telemetry.fallback("continents.sites.boxed-in",
										   "A pick had too little reachable room; kept anyway");
			roomSpacing[choosy] = spacingOf(sites);
			roomSites[choosy] = sites;
			roomSquares[choosy] = squares;
		}
		const bool choosy = roomSpacing[1] >= 0 && roomSpacing[1] * 100 >= roomSpacing[0] * kChoosySpread;
		if (roomSpacing[choosy] > bestSpacing)
		{
			bestSpacing = roomSpacing[choosy];
			bestRoom = room;
			bestChoosy = choosy;
			bestSites = roomSites[choosy];
			bestCandidates = roomSquares[choosy];
		}
	}
	if (bestSites.empty() || bestSpacing < 2 * bestRoom + 1)
	{
		L.failure = "This continent has no room for that many colonies at this map size; use a "
					"bigger map or fewer colonies.";
		return L;
	}
	L.siteRoom = bestRoom;
	L.sites = bestSites;
	candidates = bestCandidates;
	if (bestRoom < kSiteRoom)
		context.telemetry.fallback("continents.sites.room-relaxed",
								   "Too few roomy squares; sites accept less room");
	if (bestSpacing < kSiteSpacing)
		context.telemetry.fallback("continents.sites.crowded",
								   "No spread reaches the intended spacing; the widest is kept");
	context.telemetry.choice("continents.sites.choice", bestChoosy ? "fertile-half" : "any-square");
	context.telemetry.measure("continents.sites.room", L.siteRoom);
	context.telemetry.measure("continents.sites.spacing", bestSpacing);

	// Each colony's ground grows from its own square, so the square is always its own and a swarm
	// always fits, and the territories are equal in area beyond that, wandering at their borders.
	// Then each site walks to the middle of its ground and the ground grows again, so a colony has
	// room on every side and its neighbours are a real walk away.
	const std::vector<int> border =
		periodicNoise(t.w, t.h, 12, context.stream("continents-territories"));
	const auto grow = [&]()
	{
		std::vector<std::vector<int>> seeds(static_cast<size_t>(teams));
		for (int k = 0; k < teams; ++k)
		{
			const int sx = t.remainderX(L.sites[k]), sy = L.sites[k] / t.w;
			for (int dy = -L.siteRoom; dy <= L.siteRoom; ++dy)
				for (int dx = -L.siteRoom; dx <= L.siteRoom; ++dx)
					seeds[k].push_back(t.at(sx + dx, sy + dy));
		}
		L.territory = growTerritories(t, L.mainland, seeds, [&](int i) { return border[i] / 64; })
						  .labels;
	};
	grow();
	int recentred = 0;
	for (int round = 0; round < kRecentreRounds; ++round)
	{
		const std::vector<int> before = L.sites;
		const std::vector<int> territoryBefore = L.territory;
		L.sites = recentreSites(t, L.territory, candidates, L.sites);
		grow();
		if (spacingOf(L.sites) * 100 < bestSpacing * kRecentreKeepPercent)
		{
			L.sites = before;
			L.territory = territoryBefore;
			context.telemetry.fallback("continents.sites.recentre-undone",
									   "Recentring brought two colonies too close", round);
			break;
		}
		++recentred;
	}
	context.telemetry.measure("continents.sites.recentre-rounds", recentred);
	dealStarts(context, L.sites); // which colony gets which site is a draw, not the order
	grow();                       // the labels follow the deal
	context.telemetry.measure("continents.sites.spacing-settled", spacingOf(L.sites));

	// Water for the dry: a site whose ground could not regrow its crops (mean fertility over the
	// home square under the floor, measured on the sketch as the game will draw it, beaches and
	// all) gets a pond dug on its own territory, and a second one beyond it if the first was not
	// enough. The floor scales with the oases amount; at 0 the geography stands and a dry colony
	// starts on its finite kit. Ponds keep clear of rivers, fords, sand and other colonies' ground.
	L.pond.assign(size_t(n), 0);
	const std::uint32_t floor = std::uint32_t(scaledCount(kFertilityFloor, o.oases));
	if (floor > 0)
	{
		const std::vector<int> ripple =
			periodicNoise(t.w, t.h, 5, context.stream("continents-ponds"));
		std::vector<int> queued(size_t(n), 0);
		const DryStartPonds plan{kPondsPerColony, kPondCorners, kPondNearest, kPondFarthest + 1,
								 kSecondPondStep};
		for (int k = 0; k < teams; ++k)
		{
			const TerrainSketch was = L.terrain;
			const DryStartWatering watered = waterDrySite(
				L.terrain, t, L.sites[k], kRoomRadius, floor, plan,
				[&](int i)
				{
					return L.territory[i] == k && (L.terrain[i] == GRASS || L.terrain[i] == LOAM) &&
						   !L.river[i] && !L.ford[i];
				},
				[&](int i) { return ripple[i] / 65536.0; }, queued, k * kPondsPerColony + 1);
			for (int i = 0; i < n; ++i)
				L.pond[i] = L.pond[i] || (L.terrain[i] != was[i]);
			context.telemetry.measure("continents.ponds.fertility-before", watered.before, k);
			for (const int dug : watered.dug)
			{
				context.telemetry.measure("continents.ponds.dug-corners", dug, k);
				if (dug == 0)
					context.telemetry.fallback("continents.ponds.none",
											   "No room for a pond beside a dry site", k);
			}
			context.telemetry.measure("continents.ponds.fertility-after", watered.after, k);
			if (watered.after < floor)
				context.telemetry.fallback("continents.ponds.still-dry",
										   "Fertility under the floor after its ponds", k);
		}
	}
	// The home clearings, kept free of ambient cover, and their inner squares of ambient
	// deposits altogether, in generate().
	std::vector<unsigned char> homes(size_t(n), 0);
	for (int site : L.sites)
		homes[site] = 1;
	L.noCover = dilate(t, homes, kHomeClearing);
	L.noFields = dilate(t, homes, kFieldClearing);
	layBeaches(L.terrain, t);

	// Lone rocks, away from the homes: termite mounds on the savanna, hoodoos in the rocky desert.
	// A single rock vertex blocks no tile.
	std::vector<unsigned char> mound(size_t(n), 0);
	{
		const std::vector<int> ripple = periodicNoise(t.w, t.h, 5, context.stream("continents-rocks"));
		const std::vector<int> lowest = windowMinimum(t, ripple, kLoneRockSpacing);
		for (int i = 0; i < n; ++i)
		{
			const LandClass c = LandClass(L.corners[i]);
			const TerrainType m = TerrainType(L.terrain[i]);
			if (ripple[i] != lowest[i] || L.noCover[i] || L.foothill[i] || L.pond[i] ||
				!((c == LandClass::Savanna && m == GRASS) || (c == LandClass::RockDesert && m == DIRT)))
				continue;
			// Only in open country of its own kind: never against a beach, a road or a wall.
			const int x = t.remainderX(i), y = i / t.w;
			bool open = true;
			for (int dy = -1; dy <= 1 && open; ++dy)
				for (int dx = -1; dx <= 1 && open; ++dx)
					open = L.terrain[t.at(x + dx, y + dy)] == m;
			if (open)
				mound[i] = 1;
		}
		for (int i = 0; i < n; ++i)
			if (mound[i])
				L.terrain[i] = RIDGE_ROCK;
	}

	// Deep water beyond the shelf and in the middle of the great lakes, with a shallow margin on
	// every shore.
	{
		std::vector<unsigned char> eligible(size_t(n), 0);
		for (int i = 0; i < n; ++i)
			eligible[i] = LandClass(L.corners[i]) == LandClass::Lake ||
						  (LandClass(L.corners[i]) == LandClass::Ocean && offShelf[i]);
		const int deepened = deepenWater(L.terrain, t, kDeepReach, kDeepLeast, DEEP_WATER, &eligible);
		context.telemetry.measure("continents.sea.deep-corners", deepened);
	}

	// The looks: each vertex's artwork, by its kind of land, its height and a noise field. A look
	// never changes a rule (composeLooks).
	L.looks.assign(size_t(n), 0);
	const std::vector<int> grain = periodicNoise(t.w, t.h, 7, context.stream("continents-looks"));
	for (int i = 0; i < n; ++i)
	{
		const LandClass c = LandClass(L.corners[i]);
		const bool rough = grain[i] >= 32768;
		const bool desert = c == LandClass::SandDesert || c == LandClass::RockDesert ||
							c == LandClass::SaltFlat || c == LandClass::Steppe || c == LandClass::Shrubland;
		const bool cold = c == LandClass::Tundra || c == LandClass::Taiga || c == LandClass::Ice;
		TerrainType look = WATER; // none
		switch (TerrainType(L.terrain[i]))
		{
		case GRASS:
			if (c == LandClass::Cropland || c == LandClass::Rainforest || c == LandClass::Wetland)
				look = LUSH_GRASS;
			else if (cold)
				look = MOOR_GRASS;
			else if (c == LandClass::Steppe)
				look = STEPPE_GRASS;
			else if (c == LandClass::Savanna || desert)
				look = DRY_GRASS;
			break;
		case SAND:
			if (c == LandClass::SandDesert)
				look = rough ? WINDY_SAND_DUNE : DUNE_SAND;
			else if (desert)
				look = DUNE_SAND;
			else if (cold)
				look = PALE_SAND;
			break;
		case DIRT:
			if (L.ash[i])
				look = VOLCANIC_ASH;
			else if (cold)
				look = rough ? ARCTIC_TUNDRA : TUNDRA;
			else if (L.height[i] >= kShaleBand)
				look = SHALE;
			else if (c == LandClass::Shrubland || c == LandClass::Savanna)
				look = LATERITE;
			else
				look = WEATHERED_SANDSTONE;
			break;
		case MUD:
			if (L.ash[i])
				look = PUMICE;
			else if (L.foothill[i])
				look = SCREE;
			else if (c == LandClass::SaltFlat)
				look = HARDPAN;
			else
				look = MUDFLAT;
			break;
		case LOAM:
			if (c == LandClass::Wetland || cold)
				look = MOSS;
			break;
		case ICE:
			look = L.rugged[i] >= kCrestRuggedHigh ? GLACIER_ICE : rough ? WIND_SWEPT_SNOW : DEEP_SNOW;
			break;
		case CLIFFS:
			if (c == LandClass::Ice || L.height[i] >= kGlacierBand)
				look = rough ? ICEFALL : GLACIER;
			else if (desert || c == LandClass::Savanna)
				look = SANDSTONE_BENCHES;
			else if (rough)
				look = GRANITE_TORS;
			break;
		case RIDGE_ROCK:
			look = c == LandClass::Savanna ? TERMITE_MOUNDS : HOODOOS;
			break;
		case LAVA:
		{
			// The middle of a core (lava on every side) is the molten pool.
			const int x = t.remainderX(i), y = i / t.w;
			bool core = true;
			for (const auto &s : kCardinalSteps)
				core = core && L.terrain[t.at(x + s[0], y + s[1])] == LAVA;
			if (core)
				look = MOLTEN_LAVA_POOL;
			break;
		}
		case DEEP_WATER:
			if (abyss[i])
				look = DARK_WATER;
			break;
		default:
			break;
		}
		L.looks[i] = (unsigned char)look;
	}
	return L;
}

// A generation asks for the same design three times (the request check, generate and
// validateWorld), and decoding and resampling the atlas is most of building it: cachedDesign
// (DesignCache.h) keeps the last one built.
Layout design(const GenerationRequest &request, GenerationContext &context)
{
	return cachedDesign<Layout>(request, context, designAfresh);
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "continents layout";
	const ContinentsOptions o(context.request);
	const Layout L = design(context.request, context);
	if (!L.failure.empty())
	{
		context.telemetry.fallback("continents.layout.failure", L.failure);
		context.detail = L.failure;
		return false;
	}
	GenerationMap &map = game.map;
	const Torus &t = L.t;
	const int n = t.size(), teams = context.request.nbTeams;
	for (int k = 0; k < teams; ++k)
		game.addTeam();

	context.stage = "continents terrain";
	writeVertices(map, composeLooks(L.terrain, L.looks));

	// Every colony on its own territory's grass, its swarm at its site.
	context.stage = "continents colonies";
	const auto homeMask = [&](int team)
	{
		std::vector<unsigned char> ground(size_t(n), 0);
		for (int i = 0; i < n; ++i)
			ground[i] = L.territory[i] == team && map.terrainPropertiesAt(t.remainderX(i), i / t.w).buildable;
		return ground;
	};
	const auto anchor = [&](int team)
	{ return MapGeneratorPoint(t.remainderX(L.sites[team]) - 2, L.sites[team] / t.w - 2); };
	if (!settleColonies(game, context, "continents-starts", homeMask, anchor))
		return false;

	// Every kind of land furnished with its kit, scaled to the amounts: the geography decides
	// what grows where, the amounts how much. Islets keep their own prize. Nothing goes on the
	// swarms' clearings, and the fords stay sand.
	context.stage = "continents resources";
	const ResourceAmounts amounts{o.wheat, o.wood, o.stone, o.algae, o.fruit};
	std::vector<unsigned char> reserved = swarmSurroundings(t, context);
	// The ambient layers keep off the inner clearings too; the starter kits below do not.
	std::vector<unsigned char> ambientClear = reserved;
	for (int i = 0; i < n; ++i)
		ambientClear[i] = reserved[i] || L.noFields[i];
	const BiomeTerrain bare{std::vector<unsigned char>(size_t(n), 0),
							std::vector<unsigned char>(size_t(n), 0),
							std::vector<unsigned char>(size_t(n), 0)};
	struct Land
	{
		LandClass kind; // Count for the foothills, which are a region of their own
		BiomeKit kit;
		const char *stream;
	};
	// Tropical savanna is where half of Africa farms: the savanna kit (written for steppe) with
	// wider fields. The home ground is every colony's own: whatever kind of land a colony was
	// dealt, the farmable ground within kHomeGround tiles of its site is furnished as farmland, so
	// a start in the taiga or the scrub has fields to grow into (in the first AI games a colony
	// in Labrador and one in Siberia were still at six units after 30000 ticks).
	BiomeKit tropical = savanna();
	tropical.name = "tropical savanna";
	tropical.farmPerMille = 280;
	tropical.dryFarmPerMille = 110;
	std::vector<unsigned char> atHome(size_t(n), 0);
	for (int k = 0; k < teams; ++k)
		atHome[L.sites[k]] = 1;
	atHome = dilate(t, atHome, kHomeGround);
	std::vector<unsigned char> homeGround(size_t(n), 0);
	const Land lands[] = {{LandClass::Plain, farmland(), "continents-plain"},
						  {LandClass::Cropland, cropland(), "continents-cropland"},
						  {LandClass::Rainforest, rainforest(), "continents-rainforest"},
						  {LandClass::Forest, woodland(), "continents-forest"},
						  {LandClass::Taiga, taiga(), "continents-taiga"},
						  {LandClass::Savanna, tropical, "continents-savanna"},
						  {LandClass::Steppe, savanna(), "continents-steppe"},
						  {LandClass::Shrubland, scrub(), "continents-scrub"},
						  {LandClass::Wetland, marsh(), "continents-marsh"},
						  {LandClass::Tundra, barrens(), "continents-tundra"},
						  {LandClass::Count, highland(), "continents-mountain"}};
	for (const Land &land : lands)
	{
		// A region is the tiles all four of whose corners are the kind: what the map draws as it.
		// The foothills are a region whatever their kind, and no other region's.
		std::vector<unsigned char> region =
			land.kind == LandClass::Count ? L.foothill : classTiles(L.corners, t, land.kind);
		int tiles = 0;
		for (int i = 0; i < n; ++i)
		{
			if (land.kind != LandClass::Count && L.foothill[i])
				region[i] = 0;
			if (land.kind != LandClass::Count && region[i] && atHome[i])
			{
				region[i] = 0;
				homeGround[i] = 1;
			}
			tiles += region[i];
		}
		if (context.telemetry.enabled())
			context.telemetry.measure(std::string("continents.land.") + (land.stream + 11) + ".tiles",
									  tiles);
		if (tiles == 0)
			continue;
		furnishBiome(map, t, context, region, bare, scaledBiome(land.kit, amounts), ambientClear,
					 land.stream, &L.noCover);
	}
	context.telemetry.measure("continents.land.home.tiles",
							  std::count(homeGround.begin(), homeGround.end(), 1));
	if (std::count(homeGround.begin(), homeGround.end(), 1) > 0)
		furnishBiome(map, t, context, homeGround, bare, scaledBiome(farmland(), amounts), ambientClear,
					 "continents-home", &L.noCover);
	stockIslands(map, context, L.islets, "continents-islets");
	seedAlgae(map, context, t, "continents-algae", o.algae,
			  AlgaeBand::shallows(1, 8, 165).thriving(0.5));

	// The starter kit, unscaled, on each colony's own ground: wheat and wood either side of the
	// site and a quarry beyond, wherever clear ground allows. The guarantee that follows tops up a
	// colony whose kit found no room.
	for (int k = 0; k < teams; ++k)
	{
		const ShapePoint site{double(t.remainderX(L.sites[k])), double(L.sites[k] / t.w)};
		plantOpenHomeKit(map, t, context, site, 0.0, kHomeRadius, kKitWheat, kKitWood, kKitQuarry,
						 [&](int i)
						 {
							 return L.territory[i] == k && !reserved[i] &&
									clearGround(map, t.remainderX(i), i / t.w);
						 });
	}

	// The routes: scree, forest and rivers can close a colony off; a pass three wide is cut where
	// the cheapest way needs one, and a ford laid where only water serves. Then the crops, so a
	// colony whose route took its nearest wheat gets it back, and the swarms' clearings are
	// cleared again after that; then the routes once more, since a topped-up deposit can land on
	// the lane just cut (it did, in the bulk study of 2026-09-15: 512x256, ten colonies, wood at
	// 200% and stone at 300%, colony 5 walled off again by its own top-up). The second pass is
	// idle wherever the first still holds.
	context.stage = "continents routes";
	// On an archipelago the sea between islands stays sea: a route is opened only over a colony's
	// own island (its rivers still forded), never as a ford from Britain to Ireland.
	std::vector<unsigned char> openSea;
	if (L.archipelago)
	{
		const std::vector<unsigned char> nearRiver = dilate(t, L.river, 1);
		openSea.assign(size_t(n), 0);
		for (int i = 0; i < n; ++i)
			openSea[i] = !map.terrainPropertiesAt(t.remainderX(i), i / t.w).walkable && !nearRiver[i];
	}
	const std::vector<unsigned char> *keepSea = L.archipelago ? &openSea : nullptr;
	const bool routed = openColonyRoutes(map, context, t, kRouteCosts, kRouteRadius, keepSea);
	context.telemetry.measure("continents.routes.opened", routed);
	secureStartingCrops(game, context, t);
	reopenCrampedStarts(game, context, amounts);
	const bool reopened = openColonyRoutes(map, context, t, kRouteCosts, kRouteRadius, keepSea);
	context.telemetry.measure("continents.routes.reopened", reopened);
	return true;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	GenerationContext replay(context.request);
	const Layout L = design(context.request, replay);
	if (const std::string mismatch = designMismatch(L, game.map, "continents"); !mismatch.empty())
		return mismatch;
	// The continent is where the design put it: the mainland stays inside the sea margin, so the
	// seam is open water (an islet may sit on it, being an island) and no colony's ground wraps
	// round to meet itself.
	const Torus &t = L.t;
	for (int x = 0; x < t.w; ++x)
		if (L.mainland[t.at(x, 0)])
			return "The continent's sea margin has mainland on the map's seam.";
	for (int y = 0; y < t.h; ++y)
		if (L.mainland[t.at(0, y)])
			return "The continent's sea margin has mainland on the map's seam.";
	if (!L.archipelago)
		return walkFromFirstColony(game.map, context.request.nbTeams, "the continent", "").error;
	// An archipelago's colonies need not walk to each other, but none is out of the game: every
	// one is reached from the first by walking and swimming.
	const auto workers = unitTilesByTeam(game.map, context.request.nbTeams);
	const std::vector<int> swim =
		stepsFrom(t, tileMask(t, workers.front()), groundUnitTiles(game.map, true));
	if (const int cut = firstColonyCutOff(swim, workers); cut >= 0)
		return "Colony " + std::to_string(cut) + " cannot be reached from the first even by swimming.";
	return "";
}
} // namespace

ContinentsOptions::ContinentsOptions(const GenerationRequest &r)
	: continent(r.option("continent")), orientation(r.option("orientation")),
	  mountains(r.option("mountains") != 0), rivers(r.option("rivers") != 0),
	  islets(r.option("islets") != 0), oases(r.option("oases")), wheat(r.option("wheat-amount")),
	  wood(r.option("wood-amount")), stone(r.option("stone-amount")),
	  algae(r.option("algae-amount")), fruit(r.option("fruit-amount"))
{
}

GeneratorDefinition continentsDefinition()
{
	return {
		"continents",
		44,
		// 33 was Patchwork, retired 2026-09-13 and never reused
		"Continents",
		9, // 9: about 25 algae tiles a colony; 8: ten sub-regions (Random draws among all sixteen on maps of 256 and up) and archipelagos whose colonies stand on different islands; 7: the atlas's second edition (relief, land cover, finer coasts) and the full terrain palette; 6: algae now regrows near any coast, so its best-growing water moved; 3: the dry reserve's fields are dealt patchiest first, not from the top rows
		false,
		{GeneratorControl::choice(
			 "continent", "Region",
			 {"Random", "North America", "South America", "Africa", "Europe", "Asia", "Oceania",
			  "Mediterranean", "British Isles", "Scandinavia", "Iberia", "Middle East", "Japan",
			  "Malay Archipelago", "New Zealand", "India", "Mexico and Central America"},
			 0)
			 .withSearchValues({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}),
		 GeneratorControl::choice("orientation", "Orientation", {"Turn to fit", "Upright"}, 0)
			 .withSearchValues({0, 1}),
		 GeneratorControl::toggle("mountains", "Mountain ranges", true).withSearchValues({0, 1}),
		 GeneratorControl::toggle("rivers", "Great rivers", true).withSearchValues({0, 1}),
		 GeneratorControl::toggle("islets", "Islets", false).withSearchValues({0, 1}),
		 GeneratorControl::percentage("oases", "Oases", 200),
		 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
		 GeneratorControl::percentage("wood-amount", "Wood amount"),
		 GeneratorControl::percentage("stone-amount", "Stone amount"),
		 GeneratorControl::percentage("algae-amount", "Algae amount"),
		 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
		generate,
		true,
		designFailure<design>,
		validateWorld,
		// FEEDBACK 2026-09-17: "'continents' counts as a 'novelty' map given that its based on
		// real GIS data and not attempting to be balanced" - the rendered map is a recognisable
		// real coastline (this build's atlas draws Australia and New Zealand), the same kind of
		// signature Emoji's drawn shapes are tagged novelty for, not a landscape designed for play.
		{"terrain:novelty", "style:wide-open", "water:dominant", "land:connected", "access:open",
		 "access:swimming", "homes:open", "center:none", "fruit:scattered", "vegetation:moderate",
		 "economy:scarce-stone", "layout:figurative", "feature:lakes", "feature:river",
		 "feature:ocean", "feature:islands", "feature:mountains", "feature:desert", "feature:snow",
		 "feature:forest", "feature:novelty-shapes"}};
}
