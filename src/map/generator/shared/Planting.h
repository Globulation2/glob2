// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GenerationWork.h"
#include "GenerationNumeric.h"
#include "GenerationContext.h"
#include "Grid.h"
#include "LatticeNoise.h"
#include "GenerationWorld.h"
#include "Resources.h"
#include "Sketch.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <vector>
struct GenerationContext;
namespace MapGeneration
{
struct WedgeFrame;
// Deposits placed by hand: starter kits, prizes, algae. These are the primitives a generator's
// own resource layout is built from; scatterResources (Resources.h) is the ambient layer that
// fills in between them.

/// Clear ground round every swarm, where nothing is planted or dug: the ring the workers walk
/// out through.
constexpr int kSwarmClearance = 2;

/// Grass with nothing on it: no deposit, no building, no unit.
bool clearGround(const GenerationMap &, int x, int y);

/// The remaining stock after applying a resource cap, counted during the same mutation pass.
struct ResourceStock
{
	int tiles = 0;
	std::int64_t amount = 0;
};
/// Caps every existing deposit of `type` at `maximumAmount`, without adding deposits, refilling
/// depleted ones, changing varieties or drawing RNG. A finite crop field can use one harvest per
/// tile; larger caps allow reserve scenarios. This controls stock, NOT growth: the caller must
/// separately prove that any crop promised to be finite has zero fertility. A nonpositive cap
/// or invalid resource type is a programming error reported as GenerationFailure.
ResourceStock capResourceStock(GenerationMap &, int type, int maximumAmount);

/// Fill the interiors of existing field sections before their edges, without
/// random holes or per-tile speckling. The supplied habitat and exact tile budget
/// remain the caller's; this adds no terrain, water, or containment margins.
int plantFieldInteriors(GenerationMap &, const Torus &, const std::vector<int> &tiles, int type,
						int wanted);

/// Grows a compact patch of one resource outward from a seed tile, breadth-first over the four
/// cardinal neighbours, onto tiles the predicate allows. Returns how many tiles it placed.
template <typename Eligible>
int growPatch(GenerationMap &map, const Torus &t, int seed, int type, int count, Eligible eligible)
{
	std::vector<unsigned char> queued(size_t(t.w) * t.h, 0);
	std::vector<int> frontier{seed};
	queued.at(seed) = 1;
	int placed = 0;
	const auto &steps = kCardinalSteps;
	for (size_t head = 0; head < frontier.size() && placed < count; ++head)
	{
		::MapGeneration::generationCheckpoint();
		const int i = frontier.at(head), x = t.remainderX(i), y = i / t.w;
		if (!eligible(i) || !map.isResourceAllowed(x, y, type))
			continue;
		map.setResourceByIndex(x, y, type, 1);
		++placed;
		for (const auto &step : steps)
		{
			::MapGeneration::generationCheckpoint();
			const int n = t.at(x + step[0], y + step[1]);
			if (!queued.at(n))
			{
				queued.at(n) = 1;
				frontier.push_back(n);
			}
		}
	}
	return placed;
}

/// The nearest eligible tile to a point, within a box; -1 if there is none.
template <typename Eligible>
int seedNear(const Torus &t, int ax, int ay, int within, Eligible eligible)
{
	int seed = -1, nearest = INT_MAX;
	for (int dy = -within; dy <= within; ++dy)
	{
		::MapGeneration::generationCheckpoint();
		for (int dx = -within; dx <= within; ++dx)
		{
			::MapGeneration::generationCheckpoint();
			const int i = t.at(ax + dx, ay + dy);
			if (eligible(i) && dx * dx + dy * dy < nearest)
			{
				nearest = dx * dx + dy * dy;
				seed = i;
			}
		}
	}
	return seed;
}

/// Total placement and number of connected patches needed, for caller telemetry/fallback reporting.
struct PatchBudgetResult
{
	int tiles = 0, patches = 0;
};
/// Places a total budget near (ax, ay), allowing several disconnected eligible pockets.
/// Start with the nearest seed in the search box, grow its connected patch, then use the nearest
/// remaining seed until the budget is spent or no eligible seed remains. This differs from
/// growPatch: a small dry island must not consume the entire placement attempt when another
/// dry patch nearby can hold the remainder. Existing resources and terrain/occupancy the engine
/// refuses are excluded internally; caller eligibility adds habitat/protected-area rules.
/// The pass adds at least one tile per successful iteration, so iterations are bounded by
/// `count`, never by wall time; a zero-progress patch ends the search. The returned actual count
/// makes shortfall explicit. Every seed stays within `within`; each patch can grow beyond that
/// box if eligibility permits it. Final worker access still requires a separate path check.
template <typename Eligible>
PatchBudgetResult growPatchesNear(GenerationMap &map, const Torus &t, int ax, int ay, int within,
								  int type, int count, Eligible eligible)
{
	const auto vacant = [&](int i)
	{
		return eligible(i) && !map.isResource(t.remainderX(i), i / t.w) &&
			   map.isResourceAllowed(t.remainderX(i), i / t.w, type);
	};
	PatchBudgetResult result;
	while (result.tiles < count)
	{
		::MapGeneration::generationCheckpoint();
		const int seed = seedNear(t, ax, ay, within, vacant);
		if (seed < 0)
			break;
		const int added = growPatch(map, t, seed, type, count - result.tiles, vacant);
		if (added <= 0)
			break;
		result.tiles += added;
		++result.patches;
	}
	return result;
}

/// Choose a compact-patch seed with usable frontage, rather than a single
/// attractive but isolated tile. `within` limits the home catchment and `radius`
/// controls the cheap local density probe. Only call this after an ordinary patch
/// seed failed its budget: probing every candidate in every map would be costly.
/// Capacity ranks first; caller priority (a nonnegative finite desirability,
/// for example fertility) breaks ties. Negative capacity/priority initial values
/// below are sentinels so the first eligible candidate always wins its bucket.
/// Existing placements remain in the eligibility predicate, so a retry cannot
/// overwrite a resource or silently inflate a previously sufficient patch.
template <typename Eligible, typename Priority>
int seedForPatchCapacity(const Torus &t, int ax, int ay, int within, int radius,
					 Eligible eligible, Priority priority)
{
	if (within < 0 || radius < 0)
		return -1;
	int best = -1, bestCapacity = -1;
	double bestPriority = -1;
	for (int dy = -within; dy <= within; ++dy)
	{
		::MapGeneration::generationCheckpoint();
		for (int dx = -within; dx <= within; ++dx)
		{
			::MapGeneration::generationCheckpoint();
			const int x = t.x(ax + dx), y = t.y(ay + dy), i = t.at(x, y);
			if (!eligible(i))
				continue;
			int capacity = 0;
			for (int cy = -radius; cy <= radius; ++cy)
			{
				::MapGeneration::generationCheckpoint();
				for (int cx = -radius; cx <= radius; ++cx)
				{
					::MapGeneration::generationCheckpoint();
					capacity += eligible(t.at(x + cx, y + cy)) ? 1 : 0;
				}
			}
			const double value = priority(i);
			if (capacity > bestCapacity || (capacity == bestCapacity && value > bestPriority))
			{
				best = i;
				bestCapacity = capacity;
				bestPriority = value;
			}
		}
	}
	return best;
}

/// Where a kit's three deposits go: each grows from the nearest eligible tile to its point,
/// searched `within` tiles of it.
struct KitSeed
{
	int x, y, within;
};

/// Place a compact resource patch near an intended gathering point. Search and
/// growth share the same eligibility mask, so a fallback seed cannot cross into
/// protected home ground. Returns the actual count (including zero when no seed
/// fits), letting callers distinguish an optional deposit from a required kit.
/// This deliberately makes no random draws: equal translated entrances get the
/// same bounded search and cardinal growth order.
template <typename Eligible>
int plantPatchNear(GenerationMap &map, const Torus &t, const KitSeed &at, int type, int count,
				   Eligible eligible)
{
	const int seed = seedNear(t, at.x, at.y, at.within, eligible);
	return seed < 0 ? 0 : growPatch(map, t, seed, type, count, eligible);
}
struct Kit
{
	KitSeed wheat, wood, stone;
	int wheatTiles, woodTiles; // patch sizes
	int stoneRadius;           // a clump; below 0 for none
};
/// A home's starter kit: a wheat patch, a wood patch and a stone clump (none with a negative radius), each from the nearest
/// eligible tile to its seed, in that order. A deposit whose seed finds no eligible tile is left
/// out, since the guarantee that follows tops a colony up.
template <typename Eligible>
void plantKit(GenerationMap &map, const Torus &t, GenerationContext &context, const Kit &kit,
			  Eligible eligible)
{
	plantPatchNear(map, t, kit.wheat, WHEAT, kit.wheatTiles, eligible);
	plantPatchNear(map, t, kit.wood, WOOD, kit.woodTiles, eligible);
	if (kit.stoneRadius < 0)
		return;
	if (const int seed = seedNear(t, kit.stone.x, kit.stone.y, kit.stone.within, eligible);
		seed >= 0)
		placeResourceClump(map, context, MapGeneratorPoint(t.remainderX(seed), seed / t.w), STONE,
						   kit.stoneRadius);
}

/// A kit whose crops and quarry go on different ground: the wheat and wood patches on tiles
/// `cropsEligible` allows and the stone clump on tiles `stoneEligible` allows (a farm tail and a
/// town head, a watered chamber and a dry one), each from the nearest such tile to its seed.
template <typename CropsEligible, typename StoneEligible>
void plantSplitKit(GenerationMap &map, const Torus &t, GenerationContext &context, const Kit &kit,
				   CropsEligible cropsEligible, StoneEligible stoneEligible)
{
	Kit crops = kit;
	crops.stoneRadius = -1;
	plantKit(map, t, context, crops, cropsEligible);
	if (kit.stoneRadius < 0)
		return;
	if (const int seed = seedNear(t, kit.stone.x, kit.stone.y, kit.stone.within, stoneEligible);
		seed >= 0)
		placeResourceClump(map, context, MapGeneratorPoint(t.remainderX(seed), seed / t.w), STONE,
						   kit.stoneRadius);
}

/// A home's own frame for laying out its kit: an origin and a facing, so a kit designed once as
/// offsets along and across the facing lands the same way round every home.
struct KitFrame
{
	int x, y;
	double angle;
	/// The seed `along` tiles down the facing and `across` tiles to its left, searched `within`.
	KitSeed at(double along, double across, int within) const
	{
		return KitSeed{x + int(::MapGeneration::Numeric::lround(
							   along * ::MapGeneration::Numeric::cos(angle) -
							   across * ::MapGeneration::Numeric::sin(angle))),
					   y + int(::MapGeneration::Numeric::lround(
							   along * ::MapGeneration::Numeric::sin(angle) +
							   across * ::MapGeneration::Numeric::cos(angle))),
					   within};
	}
};

/// Farmland on chosen ground: the first `wheat` + `wood` of `tiles` (already in order of
/// preference, most fertile first, say) are taken, then ordered by `splitKey(tile)` and dealt
/// wheat first, in proportion. Splitting by a field unrelated to the preference makes the two
/// crops form separate patches rather than rings sorted by fertility.
template <typename SplitKey>
void plantFields(GenerationMap &map, const Torus &t, std::vector<int> tiles, int wheat, int wood,
				 SplitKey splitKey)
{
	const int total = std::min(int(tiles.size()), wheat + wood);
	if (total <= 0)
		return;
	tiles.resize(total);
	std::stable_sort(tiles.begin(), tiles.end(),
					 [&](int a, int b) { return splitKey(a) < splitKey(b); });
	const int wheatShare = int(std::int64_t(total) * wheat / std::max(1, wheat + wood));
	for (int k = 0; k < total; ++k)
	{
		::MapGeneration::generationCheckpoint();
		map.setResourceByIndex(t.remainderX(tiles.at(k)), tiles.at(k) / t.w, k < wheatShare ? WHEAT : WOOD,
							   1);
	}
}

/// Dense cover: one tile of `type` on every tile of `region` that `eligible(tile)` allows and the engine
/// accepts, in index order. A forest that fills a continent, a wheat plain, the undergrowth of a
/// swamp; what stays open is whatever `eligible` refuses (roads, clearings, a pattern's gaps). Every
/// deposit is a clearable wall until workers cut it, so a map built on cover should say what keeps
/// its colonies connected (openColonyRoutes, Roads.h). Returns how many tiles it planted.
template <typename Eligible>
int plantCover(GenerationMap &map, const Torus &t, const std::vector<unsigned char> &region,
			   int type, Eligible eligible)
{
	int planted = 0;
	for (int i = 0; i < t.w * t.h; ++i)
	{
		::MapGeneration::generationCheckpoint();
		const int x = t.remainderX(i), y = i / t.w;
		if (!region.at(i) || !eligible(i) || !map.isResourceAllowed(x, y, type))
			continue;
		map.setResourceByIndex(x, y, type, 1);
		++planted;
	}
	return planted;
}

/// Cover over a share of chosen ground: of `candidates` (tile indices in index order), the `sharePercent`
/// with the highest `levelAt(tile)` get one deposit of `type` each, in index order, where the engine
/// accepts it. Sampling a smooth noise field for the level leaves the cover in patches with gaps between
/// them to walk and build in, rather than speckle; a share of 100 covers every candidate. The threshold
/// is the level at the (100 - share)th percentile of the candidates' levels (LatticeNoise.h's
/// percentile), so the share holds tile for tile whatever the field's range. Returns how many it planted.
template <typename LevelAt>
int plantCoverShare(GenerationMap &map, const Torus &t, const std::vector<int> &candidates,
					int type, int sharePercent, LevelAt levelAt)
{
	if (candidates.empty())
		return 0;
	const int share = std::clamp(sharePercent, 0, 100);
	if (share <= 0)
		return 0;
	std::vector<int> levels;
	levels.reserve(candidates.size());
	for (int i : candidates)
	{
		::MapGeneration::generationCheckpoint();
		levels.push_back(levelAt(i));
	}
	const int level = percentile(levels, 100 - share);
	int planted = 0;
	for (int i : candidates)
	{
		::MapGeneration::generationCheckpoint();
		const int x = t.remainderX(i), y = i / t.w;
		if (levelAt(i) < level || !map.isResourceAllowed(x, y, type))
			continue;
		map.setResourceByIndex(x, y, type, 1);
		++planted;
	}
	return planted;
}

/// Clumps round a circle, the same at every angle: at each of `angles` (radians) round (cx, cy), a
/// clump of `type` and `clumpRadius` grown from the eligible tile nearest the point on the circle of
/// `radius`, searched within `within` tiles. A prize or an outcrop designed once per colony lands the
/// same way at every colony's angle. Returns how many were placed.
template <typename Eligible>
int plantRound(GenerationMap &map, const Torus &t, GenerationContext &context, double cx, double cy,
			   double radius, const std::vector<double> &angles, int type, int clumpRadius,
			   int within, Eligible eligible)
{
	int planted = 0;
	for (const double a : angles)
	{
		::MapGeneration::generationCheckpoint();
		const int seed = seedNear(
			t,
			int(::MapGeneration::Numeric::lround(cx + radius * ::MapGeneration::Numeric::cos(a))),
			int(::MapGeneration::Numeric::lround(cy + radius * ::MapGeneration::Numeric::sin(a))),
			within, eligible);
		if (seed < 0)
			continue;
		placeResourceClump(map, context, MapGeneratorPoint(t.remainderX(seed), seed / t.w), type,
						   clumpRadius);
		++planted;
	}
	return planted;
}

/// An orchard of the three fruits round a circle: at each of `angles` (radians) round (cx, cy), a grove
/// of cherries, one of oranges and one of prunes, `spacing` tiles apart along the circle of `radius`,
/// each a clump of `clumpRadius` grown from the eligible tile nearest its point within `within`. Every
/// colony finds the same three fruits at its own angle, which is how a shared prize stays fair.
/// Returns how many groves were planted.
template <typename Eligible>
int plantOrchard(GenerationMap &map, const Torus &t, GenerationContext &context, double cx,
				 double cy, double radius, const std::vector<double> &angles, double spacing,
				 int within, int clumpRadius, Eligible eligible)
{
	int planted = 0;
	for (const double angle : angles)
	{
		::MapGeneration::generationCheckpoint();
		for (int fruit = 0; fruit < 3; ++fruit)
		{
			::MapGeneration::generationCheckpoint();
			planted += plantRound(map, t, context, cx, cy, radius,
								  {angle + (fruit - 1) * spacing / std::max(1.0, radius)},
								  CHERRY + fruit, clumpRadius, within, eligible);
		}
	}
	return planted;
}

/// `count` clumps dropped on random tiles of `ground`: for each, up to `attempts` tiles are drawn
/// from `stream` and the first `eligible` one gets `place(point)`, which places the clump and may
/// draw its type and size from the same stream. Returns how many were placed.
template <typename Eligible, typename Place>
int scatterClumps(GenerationContext &context, const Torus &t, const std::vector<int> &ground,
				  int count, const char *stream, Eligible eligible, Place place, int attempts = 100)
{
	int placed = 0;
	for (int k = 0; k < count && !ground.empty(); ++k)
	{
		::MapGeneration::generationCheckpoint();
		for (int attempt = 0; attempt < attempts; ++attempt)
		{
			::MapGeneration::generationCheckpoint();
			const int at = ground.at(context.bounded(stream, std::uint32_t(ground.size())));
			if (eligible(at))
			{
				place(MapGeneratorPoint(t.remainderX(at), at / t.w));
				++placed;
				break;
			}
		}
	}
	return placed;
}

/// A mask of the tiles within `clearance` of every colony's swarm footprint: the ground a kit
/// must leave alone.
std::vector<unsigned char> swarmSurroundings(const Torus &, const GenerationContext &,
											 int clearance = kSwarmClearance);

/// Clears every deposit within kSwarmClearance of a swarm's footprint, except tiles of `keep`
/// (a designed wall beside it, say).
void clearAroundSwarms(GenerationMap &, const GenerationContext &, const Torus &,
					   const std::vector<unsigned char> *keep = nullptr);

/// Clears every deposit on the land tiles of `region`, except tiles of `keep` (a designed wall):
/// the ground a design promised to leave open (a ford's landings, a lane past a swarm), whatever a
/// later layer dropped there. Algae on water is left alone. Returns how many tiles were cleared.
int clearDeposits(GenerationMap &, const Torus &, const std::vector<unsigned char> &region,
				  const std::vector<unsigned char> *keep = nullptr);

/// The chance, per water tile, that algae there passes the engine's terrain test to grow or spread
/// (it then acts on one pass in Fertility::kAquaticShoreRateDivisor). The engine draws an offset of
/// up to 15 tiles each way (the difference of two draws of 0 to 15) and grows the algae only if the
/// tile at that offset is water and the tile at the offset turned a quarter and doubled is a coast.
/// So algae thrives in water near any shore, and algae with no coast within 30 tiles never grows at
/// all. Land tiles get 0.
std::vector<double> algaeGrowthChance(const GenerationMap &, const Torus &);

/// Where algae goes: any water, or only water this many steps offshore.
struct AlgaeBand
{
	int nearestOffshore = -1, farthestOffshore = -1;
	/// One clump per this many eligible water tiles at an amount of 100, each this big.
	int tilesPerClump = 40;
	int clumpRadius = 1;
	/// Above 0, the clumps counted over the whole band all go on this share of it where
	/// algaeGrowthChance is highest, so they sit where algae can regrow.
	double bestShare = 0;
	/// The same band, with its clumps placed on its best-growing `share` of water.
	AlgaeBand thriving(double share) const
	{
		AlgaeBand band = *this;
		band.bestShare = share;
		return band;
	}
	static AlgaeBand anyWater(int tilesPerClump = 40) { return {-1, -1, tilesPerClump, 1}; }
	static AlgaeBand shallows(int nearest, int farthest, int tilesPerClump = 90)
	{
		return {nearest, farthest, tilesPerClump, 1};
	}
};

/// Algae clumps over the band, scaled by the amount. With a wedge frame the clumps are shared out
/// equally between the colonies' wedges, each wedge's placed on its own best-growing water: the
/// engine's growth test is not symmetric under rotation (it turns its offset by reflecting it), so
/// one best share taken over the whole map would favour some wedges' water over others'.
void seedAlgae(GenerationMap &, GenerationContext &, const Torus &, const char *stream,
			   int algaePercent, const AlgaeBand &, const WedgeFrame *wedges = nullptr);
/// The water tiles a shallows band would count on a sketch: tiles whose four corners are plain
/// WATER (the only water algae may stand on), `nearest` to `farthest` steps from any other tile. A
/// generator that deepens part of its water compares this before and after, and scales its band's
/// tiles per clump by the ratio, so the deep cores move the algae without shrinking the supply.
int algaeBandTiles(const TerrainSketch &, const Torus &, int nearest, int farthest);
/// The same, with the clumps shared out equally between labelled groups of water that are not wedges
/// (every colony's own bay, say): `groupOf` gives each tile's group, 0 to `groups` - 1, or -1 for
/// water that belongs to none and takes no clump.
void seedAlgae(GenerationMap &, GenerationContext &, const Torus &, const char *stream,
			   int algaePercent, const AlgaeBand &, const std::vector<int> &groupOf, int groups);

/// Each island carries one themed prize at its middle: stone, a fruit or wheat, so finding one
/// feels like a distinct find rather than an interchangeable resource dump.
void stockIslands(GenerationMap &, GenerationContext &, const std::vector<Island> &,
				  const char *stream);

/// Quarry faces: stone along the foot of a terrain wall (any tile that neither walks nor swims,
/// such as cliffs), where a deposit blocks no way through. Each seed grows one face of `tiles`
/// stone on `eligible` tiles touching such a wall, diagonals included. For walled homes whose walls
/// were their stone when walls were the stone resource. Returns the stone tiles placed.
template <typename Eligible>
int plantQuarryFaces(GenerationMap &map, const Torus &t, const std::vector<KitSeed> &seeds, int tiles,
					 Eligible eligible)
{
	const auto wallFoot = [&](int i)
	{
		if (!eligible(i))
			return false;
		const int x = t.remainderX(i), y = i / t.w;
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
			{
				const TerrainProperties &p = map.terrainPropertiesAt(t.x(x + dx), t.y(y + dy));
				if (!p.walkable && !p.swimmable)
					return true;
			}
		return false;
	};
	int placed = 0;
	for (const KitSeed &at : seeds)
		placed += growPatchesNear(map, t, at.x, at.y, at.within, STONE, tiles, wallFoot).tiles;
	return placed;
}

/// Room for tower stone where a tower stands on ground that holds none, such as a paved trail: for
/// each tower (a 2x2 footprint, `towers` holding the top-left tiles), the `tiles` wall-foot tiles
/// nearest its middle, within `within` tiles, that are `eligible`, hold no resource or unit and cannot
/// hold stone become pure `grass` (paintTile). A tile qualifies only where all four of its corners are
/// already ground a unit walks, so no wall loses a corner that blocks it, and where none of the nine
/// tiles sharing those corners holds a building or a `keep` tile (a pad), whose ground stays as it was.
/// Wall-foot tiles that already hold stone count towards `tiles`. Returns the tiles turned to grass.
template <typename Eligible, typename Keep>
int openTowerNiches(GenerationMap &map, const Torus &t, const std::vector<int> &towers, int tiles,
					int within, TerrainType grass, Eligible eligible, Keep keep)
{
	int opened = 0;
	for (const int tower : towers)
	{
		const int cx = t.remainderX(tower) + 1, cy = tower / t.w + 1;
		std::vector<std::pair<int, int>> candidates;
		int ready = 0;
		for (int dy = -within; dy <= within; ++dy)
			for (int dx = -within; dx <= within; ++dx)
			{
				::MapGeneration::generationCheckpoint();
				const int i = t.at(cx + dx, cy + dy), x = t.remainderX(i), y = i / t.w;
				if (!eligible(i) || map.isResource(x, y) || map.getGroundUnit(x, y) != NOGUID)
					continue;
				bool foot = false, clear = true;
				for (int ny = -1; ny <= 1; ++ny)
					for (int nx = -1; nx <= 1; ++nx)
					{
						const int j = t.at(x + nx, y + ny);
						const TerrainProperties &p = map.terrainPropertiesAt(t.remainderX(j), j / t.w);
						foot = foot || (!p.walkable && !p.swimmable);
						clear = clear && !keep(j) && map.getBuilding(t.remainderX(j), j / t.w) == NOGBID;
					}
				if (!foot || !clear)
					continue;
				if (map.isResourceAllowed(x, y, STONE))
				{
					++ready;
					continue;
				}
				bool open = true;
				for (int vy = 0; vy <= 1; ++vy)
					for (int vx = 0; vx <= 1; ++vx)
						open = open && map.terrainProperties(map.vertexTerrainAt(t.x(x + vx), t.y(y + vy))).walkable;
				if (open)
					candidates.push_back({dx * dx + dy * dy, i});
			}
		std::sort(candidates.begin(), candidates.end());
		for (int c = 0; c < int(candidates.size()) && ready + c < tiles; ++c)
		{
			paintTile(map, t.remainderX(candidates[c].second), candidates[c].second / t.w, grass);
			++opened;
		}
	}
	return opened;
}

/// Ammunition beside a colony's starting towers. A tower restocks by sending its carriers to the
/// nearest stone, so a tower that stands a long walk from any quarry keeps the colony's few starting
/// workers hauling instead of feeding the swarm. Each tower (a 2x2 footprint, `towers` holding the
/// top-left tiles) gets a quarry face of `tiles` stone along the foot of the wall it stands against,
/// seeded within `within` tiles of its middle, on `eligible` tiles off any building. Returns the stone
/// tiles placed.
template <typename Eligible>
int plantTowerStone(GenerationMap &map, const Torus &t, const std::vector<int> &towers, int tiles,
					int within, Eligible eligible)
{
	const auto open = [&](int i)
	{ return eligible(i) && map.getBuilding(t.remainderX(i), i / t.w) == NOGBID; };
	std::vector<KitSeed> seeds;
	for (const int tower : towers)
		seeds.push_back({t.remainderX(tower) + 1, tower / t.w + 1, within});
	return plantQuarryFaces(map, t, seeds, tiles, open);
}
} // namespace MapGeneration
