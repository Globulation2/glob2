// SPDX-License-Identifier: GPL-3.0-or-later
#include "CentralQuarryGenerator.h"
#include "Biomes.h"
#include "Climates.h"
#include "Contact.h"
#include "DesignCache.h"
#include "Drawing.h"
#include "Farmland.h"
#include "GenerationWorld.h"
#include "GenerationContext.h"
#include "Geometry.h"
#include "Grid.h"
#include "Growth.h"
#include "Homes.h"
#include "Landmass.h"
#include "LatticeNoise.h"
#include "Morphology.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Points.h"
#include "Resources.h"
#include "Roads.h"
#include "Settlements.h"
#include "Sketch.h"
#include "Territories.h"
#include "WalkBandStarts.h"
#include "Walls.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <unordered_map>
#include <string>
#include <vector>
using namespace MapGeneration;

// Central Quarry: granite highland of woods, meadows, tors, lakes and winding streams, all draining to
// one lake in the middle of the map. In the lake stands a hill worked hollow: a pit walled by its own
// cliffs, and at the foot of the wall the only stone in the world.
//
// WHY IT PLAYS (docs/map-generators/game-rules-for-map-design.md). Stone never runs out and is never
// cleared, so a quarry of a handful of tiles is a permanent site whose output is limited only by how
// many workers can stand beside it. Everything a colony needs to start and grow is stone-free (level-0
// inns, hospitals, schools, pools, barracks and swarms, and the towers themselves), but a tower fires
// stone, and walls, racetracks, markets and every upgrade cost it. So the colonies start as equals and
// the game turns on the pit: whoever holds it arms its towers and upgrades its buildings, and everyone
// else has to take it from them.
//
// THE TERRAIN DOES THE WORK. Each kind of ground is used for its rule and the look is painted last.
//   Obstacles  the pit's wall: no walking, swimming or shooting through it
//   Ridges     the wall's shoulders beside each gate, which towers shoot over, and the country's tors
//   Paths      the haul roads and the crossings' decks: one and a half times the speed
//   Rough      the crossings' gravel banks, the fords, scree and spoil: slow, and nothing can be built,
//              so nobody walls a crossing shut
//   Barren     the pit's floor and the high heath: open to building, and nothing grows
//   Fertile    the pit's garden and the meadows along the streams
// Every crossing has its own gate, spread round the island, so no side of the lake is the far side. One
// slipway in the widest stretch of wall is the swimmers' way in: a level-0 pool costs no stone, so
// swimming stays the counter to a holder, at a place the holder can watch.
//
// NATURE, NOT PLOTS (maintainer, 2026-09-17: "avoid too much symmetry ... don't do a home plot ...
// ideally this is kind of a natural landscape"). No home is stamped. The country is woodland and open
// farmland (Biomes.h kits without their stone outcrops) with rough lakes, curving streams and tors along
// one grain; an open common rings the lake's shore. Colonies stand all round the lake, one to a sector,
// within a narrow band of walking distance from the pit and at ground of a similar food yield, and a
// road leads from each to the nearest crossing. A start that landed dry is dug a pond.
//
// THE PROMISES validateWorld KEEPS. A quarry of exactly the size asked and no other stone; no crop in
// the pit outside its garden, which has wheat and wood; nobody walks in without a crossing or swims in
// but by a gate or the slipway, and the slipway does let a swimmer in; every colony walks to every other
// and to the stone, no haul more than kGreatestHaulRatio times another; no colony a short swim from the
// pit; no two colonies closer than the spacing floor; at least kLeastWheatNearby wheat near every swarm.
//
// The comments on the constants say which review finding or measurement each answers.
namespace
{
// The lake's radius is the control's, in tiles, whatever the map's size, so a 512 map plays like a 256
// one with more country behind the homes. A map too small for it shrinks it to fit: the lake keeps to
// kSmallMapLakeShare of the half side. The island is never smaller than kLeastIsland (a wall, a floor
// to work and build on, and the garden), and the lake is at least kLeastMoat wider all round.
constexpr double kLeastIsland = 13, kIslandPerCrossing = 1.5;
constexpr double kSmallMapLakeShare = 0.32;
constexpr double kLeastMoat = 6;
// Outline roughness of the lake and the island (RadialShape).
constexpr double kLakeRoughness = 0.3, kIslandRoughness = 0.17;
// The lake is stretched along a random axis by up to this much more than its width, and the island's
// middle sits up to kIslandDrift of the spare room off the lake's middle. Both are modest: every
// colony's walk crosses the lake at the crossing nearest it, so a lopsided lake is a lopsided walk.
constexpr int kLakeStretchPercent = 35;
constexpr double kIslandDrift = 0.35;
// The pit. The island's rim is a wall of cliff, kWallLeast to kWallLeast + kWallSpread vertices thick
// (never under three, or it draws no rock), broken by one gate for every crossing and one slipway.
// Within kShoulder tiles of a gate the wall is a ridge, which towers shoot over: a holder's tower
// behind the shoulder covers the crossing, and an attacker's on the crossing can answer.
constexpr double kWallLeast = 3.4, kWallSpread = 2.4;
constexpr double kSmallWallLeast = 3.1, kSmallWallSpread = 0.8, kSmallIsland = 14;
constexpr double kGateHalf = 4.5, kShoulder = 5;
constexpr int kPitSqueezes = 3;
// The slipway: the one place besides the gates where a swimmer can land, in the middle of the widest
// stretch of wall, so a holder has a known place to watch and never a sealed pit.
constexpr double kSlipHalf = 1.8;
// The cutting: the hill keeps its rock except a slot this many tiles either side of its road and a
// yard round the middle.
constexpr double kCuttingHalf = 5, kCuttingYard = 0.58;
// The flooded pit: the pool's radius as a share of the island's. Its channel is the slipway.
constexpr double kPoolShare = 0.27;
// Stone faces stand at the wall's foot, dealt evenly: as many workers can stand at three faces of
// three as round one loose knot of nine.
constexpr int kFaceGateGap = 3, kFaceSlipGap = 2, kFaceSpacing = 5;
// Crossings: evenly spaced round the island give or take kCrossingJitterDegrees, turned to where the
// longest of them is shortest. Each is a gravel bank kBankHalf wide either side of its middle with a
// haul road kRoadHalf either side on top. Nothing can be built on the gravel shoulders, so nobody
// can wall a crossing shut; building on the road only narrows it.
constexpr double kCrossingJitterDegrees = 14, kCrossingWander = 3;
constexpr double kBankHalf = 3.4, kRoadHalf = 1.3;
constexpr double kCrossingLandfall = 4;
// The country's own lakes: one per this many tiles, each a rough, stretched outline between the
// least and greatest radius, kept this far from any other water.
// Review round 6: one per 9000 tiles cost up to a third of the yield on three seeds, so one per 6000;
// slightly fewer since the shores lost their sand.
constexpr int kTilesPerLake = 7000, kDenseLakeArea = 256 * 256;
constexpr int kLeastLakeRadius = 3, kGreatestLakeRadius = 12;
// No country lake is more than this share of the isle's lake's radius, nor nearer to it than
// kPrizeLakeGap tiles, so the isle's lake is always the one that stands out.
constexpr double kCountryLakeShare = 0.5;
constexpr int kPrizeLakeGap = 20;
constexpr double kCountryLakeRoughness = 0.5;
constexpr int kLakeGap = 10, kLakeAttempts = 30;
// Streams (review round 5: "leopard print, not a landscape"): kLeastStreams to kLeastStreams +
// kStreamSpread - 1 winding streams run from the country into the lake, so it reads as the basin the
// land drains to. Each is kStreamShare of the map's shorter side long. A gravel ford crosses it every kFordSpacing
// tiles, the first kFordSpacing / 2 from its source, none within kFordLakeGap of the lake.
constexpr int kLeastStreams = 2, kStreamSpread = 2;
// A stream bends through kStreamBends waypoints pushed sideways by up to kStreamSway of its length,
// its source kStreamSkewDegrees at most off the lake's radial, and it widens from kStreamSourceHalf
// to kStreamMouthHalf (the first version ran straight out from the lake like spokes).
constexpr double kStreamShare = 0.3, kStreamSway = 0.22;
constexpr double kStreamSourceHalf = 1.6, kStreamMouthHalf = 2.5, kStreamSkewDegrees = 40;
// Streams follow a Catmull-Rom curve through their waypoints (straight legs between waypoints read as
// drawn canals, review round 6), sampled every kStreamStep tiles, their width varying by up to
// kStreamWidthNoise of itself over kStreamWidthCell samples, and keep kStreamGap tiles from another
// stream except near the lake, so two never join in a "Y".
constexpr double kStreamStep = 0.7, kStreamWidthNoise = 0.3;
constexpr int kStreamWidthCell = 12, kStreamGap = 12;
constexpr int kStreamBends = 3;
constexpr double kFordSpacing = 24, kFordHalf = 2.8, kFordLakeGap = 10;
// Each ford's spacing from the last is kFordSpacing times kFordSpacingLow to kFordSpacingHigh, and its
// half width varies by a fifth either way (review round 7: evenly spaced fords read as beads).
constexpr double kFordSpacingLow = 0.75, kFordSpacingHigh = 1.35;
// A stream keeps kStreamBarGapDegrees from any bar's shore end, so it never cuts a way in.
constexpr double kStreamBarGapDegrees = 25;
constexpr int kStreamBarGap = 5;
// Zoning: woodland grows towards the country farthest from the lake (kEdgeWoods of the noise's range
// at the farthest ground), never within kStreamMeadow of a stream, and nothing is planted within
// kCommons tiles of the lake's shore: an open common round the water, the battleground.
constexpr double kEdgeWoods = 0.6;
constexpr int kStreamMeadow = 6, kCommons = 10;
// On maps bigger than 256 the centrepiece grows: the lake by kLakeGrowth and the walk cap by
// kWalkGrowth of the map's scale beyond 1 (512: lake x1.5, walk x1.3).
constexpr double kLakeGrowth = 0.5, kWalkGrowth = 0.3;
// The pit's garden (maintainer, 2026-09-17: "a bit of small isolated food or wood so players can
// build there in order to hold it"): a plot of loam at the wall's foot, held in by the barren floor.
// Loam waters itself, so it regrows although the wall keeps it from the lake.
constexpr int kGardenTiles = 46, kSmallGardenTiles = 22;
constexpr int kGardenWheat = 14, kGardenWood = 10, kLeastGardenTiles = 6;
// On maps no bigger than 128 country lakes keep to kSmallMapCountryLakeShare of the prize lake.
constexpr double kSmallMapCountryLakeShare = 0.35;
// Tors: one to every kTilesPerTor tiles, kLeastTor to kGreatestTor across the half width, only where the
// relief noise passes kTorRelief, clear of water, crossings and one another. Heath wanders up to
// kHeathReach tiles from a tor and never comes within kHeathDry of water: bare ground stops crops
// regrowing round it like sand does. The meadow reaches kMeadowReach tiles past a stream's bank.
constexpr int kTilesPerTor = 3000, kTorRelief = 34000, kTorClearance = 6, kTorGap = 7;
constexpr double kLeastTor = 2.2, kGreatestTor = 4.6, kScreeReach = 4.5;
constexpr int kHeathReach = 13, kHeathDry = 22, kMeadowReach = 5;
constexpr double kGreatestHaulRatio = 2.25;
// Haul roads leave a dooryard kRoadDooryard tiles out, keep kRoadHomeGap from other homes, and wander:
// broad swells and fine ripples of cost turn them, and a warp of up to kRoadBend tiles bends them.
constexpr int kRoadDooryard = 6, kRoadHomeGap = 14;
constexpr double kRoadSwell = 0.5, kRoadRipple = 0.6, kRoadBend = 8;
// The highland climate of Climates.h: granite tors, ridge rock, shale, scree and moss.
constexpr int kQuarryClimate = 2;
static_assert(kClimateLooks[kQuarryClimate].cliff == GRANITE_TORS, "the quarry is granite");
// The country keeps its ponds this far from the lake.
constexpr int kLakeKeepOut = 8;
// A site needs a square of pure grass this many tiles out on every side (Continents' kSiteRoom),
// and keeps this far from the lake.
constexpr int kSiteRoom = 4;
constexpr int kSiteLakeClearance = 10;
// The walking distance from the isle every colony starts at: a percentile of the roomy ground's
// distances, tried from the first until the colonies spread at least kSiteSpacing apart. The band
// either side is a tenth of the distance, at least kLeastBand.
// The walk is capped at kGreatestWalk steps, inside the working range of the AIs (review round 1:
// colonies 80 to 100 steps out barely mined the quarry, and Maxima counts stone only within 20 tiles
// of its own buildings). Two colonies closer than kLeastSpacing steps are refused, not shipped (it
// accepted 5 steps on 128x128 with 12 colonies).
constexpr int kDistancePercentiles[] = {40, 50, 60, 70, 30, 80};
constexpr int kGreatestWalk = 70;
// ... plus this many steps for every colony beyond six, up to kGreatestWalkCeiling, so a crowd of
// colonies gets a wider ring rather than a packed one (review round 2: twelve colonies on 512 maps
// started 23 to 35 steps apart round a 70-step ring, three quarters of the map empty).
constexpr int kWalkPerExtraColony = 6, kGreatestWalkCeiling = 110;
constexpr int kLeastBand = 5;
// Round 4 found two colonies 48 steps apart on seed 3 with the target at 36; the spread now keeps
// looking until 48.
// Review round 7: with the bigger island, streams and lakes, pairs started 46 to 53 steps apart; the
// spread keeps looking until 60, first at the capped walk, then at kWalkStretch times it.
constexpr int kSiteSpacing = 60, kLeastSpacing = 28;
constexpr double kWalkStretch = 1.08, kRingSpacingShare = 0.45;
// A spread with a preference that reaches this share of the wanted spacing is kept without trying
// looser preferences (each try floods from every site in six trials).
constexpr int kGoodEnoughSpacingPercent = 85;
// The band either side of the target walk is this fraction of it (review round 4: walks to the stone
// spread 24 steps with a tenth).
constexpr int kBandDivisor = 14;
// A colony across the water from the isle is a short swim from it: every site's straight-line steps to
// the isle are at least this share of the walk, so nobody starts on the shore facing the quarry.
constexpr int kLeastSwimPercent = 70;
// The colonies stand all round the lake: each within this share of a sector either side of its middle.
constexpr double kSectorLean = 0.2;
// Each sector takes the site whose yield (crop growth summed over the ground within kYieldSteps) comes
// nearest the middle of these percentiles of the band's candidates (sampled), so neighbours are fed
// alike. Without beaches the shores grow more than they used to: the 70th to 90th percentiles gave homes
// 40% more food within 24 steps than revision 4, these about 17%.
constexpr int kYieldSteps = 32, kYieldSamples = 300, kYieldLowPercentile = 30,
			  kYieldHighPercentile = 50;
// A site's reachable room, as Continents checks it.
constexpr int kCatchmentSteps = 24;
constexpr int kCatchmentFloor = 900;
// Dry starts get ponds (Continents' constants: see there for the evidence).
constexpr int kRoomRadius = 10;
constexpr std::uint32_t kFertilityFloor = 2500;
// One rough pond of kPondCorners, a second only if that was not enough; the ripple is scaled by
// kPondRipple tiles so it is a pond and not a disc (review round 2: two small round ponds side by
// side read as binoculars and barely watered the start).
constexpr int kPondsPerColony = 2;
constexpr int kPondCorners = 140;
constexpr int kPondNearest = 7, kPondFarthest = 13, kSecondPondStep = 3;
constexpr double kPondRipple = 3;
// Ground within kRouteKeepMargin tiles of any walk from a site to the isle at most kRouteKeepSlack
// steps longer than the shortest takes no pond.
constexpr int kRouteKeepSlack = 2, kRouteKeepMargin = 3;
// No ambient deposit within kFieldClearing of a site, no ambient wood within kHomeClearing.
constexpr int kFieldClearing = 5, kHomeClearing = 8;
// Every colony's starter kit, unscaled.
// The kit's wheat, with the ambient fields, gives every swarm kLeastWheatNearby wheat tiles within
// kNearbyReach tiles, which validateWorld checks (review round 2: a start with 4 wheat tiles near its
// swarm failed with every AI).
constexpr int kHomeRadius = 14, kKitWheat = 36, kKitWood = 18;
constexpr int kLeastWheatNearby = 30, kNearbyReach = 12, kWheatMargin = 12;
// Kits keep this many tiles off each colony's shortest way to the isle.
constexpr int kTrailCorridor = 2;
// A kit looks for the water it faces this many tiles round its site.
constexpr int kKitWaterReach = 20;
// Crops regrow only within the engine's square growth probe of water, and the kits plant the most
// fertile ground first, so fields end in ruler-straight lines along the probe's square contours
// (maintainer's first look, 2026-09-17). Crops up to this many tiles in from any field's edge are
// taken off where a noise field of this period says so, and every edge wanders instead. Trimming
// only the fertile ground's own edge changed nothing: the straight line lies inside it. The fields
// still regrow towards their straight contours in play.
constexpr int kFrayDepth = 2, kFrayPeriod = 8;
// The fray alone left the long straight edges (review round 2), which are where the kits stop at
// the square probe's reach. So ambient crops are also kept within a round distance of water, from
// kLeastFieldReach to kLeastFieldReach + kFieldReachSpread tiles by the fray's noise, inside that
// square: fields round a pond are round.
constexpr int kLeastFieldReach = 9, kFieldReachSpread = 4;
// Neither the trim nor the fray touches ground within kHomeFields tiles of a site: review round 3
// found the trim had stripped the fields round some homes, which then food-capped with every AI.
constexpr int kHomeFields = 20;
// Nothing is planted within this many tiles of a crossing, nor on the island.
// Round 5 (P2): wide enough to leave an inn plot at each bar's shore end.
constexpr int kBarClearance = 5;
// Routes between colonies: open ground 1, a clearable deposit 3; stone and water are never crossed,
// so no ford is ever laid across the lake. A lane three wide.
constexpr StepCosts kRouteCosts{1, 3, -1, -1, -1};
constexpr int kRouteRadius = 1;
// The colonies' walks to the isle may differ by at most this many steps beyond the band's width on
// both sides (the swarm stands a few tiles off its site, and deposits add detours the sketch lacks).
// Full-range study, 2026-09-17: at 8, 2 of the first 240 maps failed by one or two steps (a spread of
// 19 and 20 steps with a band of 5), the swarm standing a few tiles off its designed site.
constexpr int kWalkSlack = 12;
// Checks on the finished map allow for the swarm standing a few tiles off its design site.
constexpr int kSiteSlack = 8;
// A trail steps over open ground for 10 to 20 (a noise field of this period, so it bends with the
// land) and through a deposit for 30 more, so it follows the gaps in the woods instead of cutting a
// ruler-straight lane (review round 1).
constexpr int kTrailNoisePeriod = 16;

struct Layout
{
	Torus t{1, 1};
	TerrainSketch terrain;               // the rules, painted with the map's look
	std::vector<unsigned char> island;   // tiles of the pit's ground
	std::vector<unsigned char> bars;     // tiles touching a crossing's corners, one bit a crossing
	std::vector<unsigned char> gates;    // tiles of the openings in the wall, one for every crossing
	std::vector<unsigned char> slipway;  // tiles where swimmers land
	std::vector<unsigned char> quarry;   // the stone, tile for tile
	std::vector<unsigned char> wall, shoulder; // vertices of cliff and of ridge
	std::vector<unsigned char> roads;    // vertices paved outside the pit
	std::vector<unsigned char> woodland; // country tiles furnished as woodland
	std::vector<unsigned char> open;     // country tiles furnished as farmland
	std::vector<unsigned char> noCover, noFields, commons, streams;
	std::vector<unsigned char> garden; // the pit garden's tiles
	std::vector<int> sites, territory;
	int distance = 0, band = 0, faces = 0;
	std::string failure;
};

BiomeKit stoneless(BiomeKit kit)
{
	kit.outcropsPer1000 = 0;
	kit.wallThickness = 0;
	kit.coverResource = WOOD;
	return kit;
}

BiomeKit woodlandKit()
{
	return stoneless(woodland());
}

BiomeKit farmlandKit()
{
	return stoneless(farmland());
}

// The constants above as the shared search's request (WalkBandStarts.h).
WalkBandRequest walkBand(int centre)
{
	WalkBandRequest r;
	r.centre = centre;
	r.percentiles.assign(std::begin(kDistancePercentiles), std::end(kDistancePercentiles));
	r.greatestWalk = kGreatestWalk;
	r.walkPerExtraColony = kWalkPerExtraColony;
	r.greatestWalkCeiling = kGreatestWalkCeiling;
	r.walkGrowth = kWalkGrowth;
	r.walkStretch = kWalkStretch;
	r.leastBand = kLeastBand;
	r.bandDivisor = kBandDivisor;
	r.siteSpacing = kSiteSpacing;
	r.leastSpacing = kLeastSpacing;
	r.goodEnoughSpacingPercent = kGoodEnoughSpacingPercent;
	r.ringSpacingShare = kRingSpacingShare;
	r.leastSwimPercent = kLeastSwimPercent;
	r.sectorLean = kSectorLean;
	r.yieldSteps = kYieldSteps;
	r.yieldSamples = kYieldSamples;
	r.yieldLowPercentile = kYieldLowPercentile;
	r.yieldHighPercentile = kYieldHighPercentile;
	r.catchmentSteps = kCatchmentSteps;
	r.catchmentFloor = kCatchmentFloor;
	r.roomRadius = kRoomRadius;
	r.fertilityFloor = kFertilityFloor;
	return r;
}


// A rough outline stretched `stretch` times along `axis` (radians) round (cx, cy): whether corner
// (x, y) lies inside it.
bool insideOutline(const Torus &t, const RadialShape &shape, double cx, double cy, double stretch,
				   double axis, int x, int y)
{
	const double dx = t.offsetX(int(std::lround(cx)), x) - (cx - std::lround(cx));
	const double dy = t.offsetY(int(std::lround(cy)), y) - (cy - std::lround(cy));
	const double along = (dx * std::cos(axis) + dy * std::sin(axis)) / stretch;
	const double across = -dx * std::sin(axis) + dy * std::cos(axis);
	return std::hypot(along, across) < shape.radiusAt(std::atan2(across, along));
}

// The lake's and the island's radii before their shapes are drawn, from the request alone, and
// whether the lake fits the map: shared by the design and the cheap request check.
struct LakeSize
{
	double lake = 0, island = 0, mapScale = 1;
	bool fits = true;
};
LakeSize lakeSizeFor(const GenerationRequest &request)
{
	const CentralQuarryOptions o(request);
	const int w = 1 << request.wDec, h = 1 << request.hDec;
	LakeSize size;
	const double half = std::min(w, h) / 2.0;
	const double fits = std::min(kSmallMapLakeShare * half,
								 0.9 * half / ((1 + kLakeRoughness) * (1 + kLakeStretchPercent / 100.0)));
	size.mapScale = std::max(1.0, std::min(w, h) / 256.0);
	const double asked = std::min(fits, o.lakeSize * (1 + kLakeGrowth * (size.mapScale - 1)));
	// Every crossing past the second cuts another road and gate out of the floor.
	const double least = kLeastIsland + kIslandPerCrossing * std::max(0, o.sandBars - 2);
	size.island = std::max(least, asked * o.islandSize / 100.0);
	size.lake = std::max(asked, size.island + kLeastMoat + 3);
	size.fits = size.lake * (1 + kLakeRoughness) * (1 + kLakeStretchPercent / 100.0) <= 0.9 * half;
	return size;
}

// The three pits. Every one has the same stone, the same gates and a slipway; what differs is the
// room inside and how it is held.
enum class PitDesign
{
	Open,    // a broad floor inside a ring of cliff
	Cutting, // the hill keeps its rock; a road slot runs through it to a yard in the middle
	Flooded, // a pool in the floor, joined to the lake, that swimmers surface in
	Count
};
const char *pitName(PitDesign d)
{
	return d == PitDesign::Open ? "open" : d == PitDesign::Cutting ? "cutting" : "flooded";
}

// Where the island stands and how its crossings run, for drawPit.
struct PitFrame
{
	double x = 0, y = 0, radius = 0;
	std::vector<double> gates; // angles of the crossings from the island's middle
	double slip = 0;           // the slipway's
	PitDesign design = PitDesign::Open;
	// 0 as designed; each step up thins the wall, narrows the gates and lets the stone stand nearer them,
	// for an isle crowded by its crossings, its stone or its size.
	int squeeze = 0;
	bool lastResort = false; // the stone may stand in fewer faces than its size asks
};

// Whether a tile beside `i` was reached by the walk `walked` (-1 where it was not).
bool besideReached(const Torus &t, const std::vector<int> &walked, int i)
{
	for (int dy = -1; dy <= 1; ++dy)
		for (int dx = -1; dx <= 1; ++dx)
			if (walked[t.at(t.remainderX(i) + dx, i / t.w + dy)] >= 0)
				return true;
	return false;
}

// Draws the pit into the sketch over the island's vertices: wall, shoulders, floor, slipway, roads,
// stone faces and garden. Fills the layout's masks. Returns "" or why it does not fit.
std::string drawPit(Layout &L, const std::vector<unsigned char> &isle, const PitFrame &f, int stone,
					GenerationContext &context)
{
	const Torus &t = L.t;
	const int n = t.size();
	const auto offset = [&](int i)
	{
		const double cx = std::lround(f.x), cy = std::lround(f.y);
		return ShapePoint{t.offsetX(int(cx), t.remainderX(i)) - (f.x - cx),
						  t.offsetY(int(cy), i / t.w) - (f.y - cy)};
	};
	const auto inLane = [&](int i, double angle, double half)
	{
		const ShapePoint p = offset(i);
		const double along = p.x * std::cos(angle) + p.y * std::sin(angle);
		const double across = -p.x * std::sin(angle) + p.y * std::cos(angle);
		return along > 0 && std::abs(across) <= half;
	};
	// The roads inside: a spoke from every gate to the yard, bowed a little so no two maps' spokes
	// are ruled alike, or on to a ring round the pool, which the pool's channel to the lake cuts once.
	std::vector<unsigned char> road(n, 0), slot(n, 0), pool(n, 0);
	const double poolRadius = f.design == PitDesign::Flooded ? std::max(3.2, f.radius * kPoolShare) : 0;
	const double ringRadius = poolRadius + 3.2;
	for (double gate : f.gates)
	{
		const double bow = (context.bounded("central-quarry-pit", 1000) / 1000.0 * 2 - 1) * 3;
		const double inner = poolRadius > 0 ? ringRadius : 0, reach = f.radius * 1.3;
		std::vector<StrokePoint> spoke;
		for (int k = 0; k <= 12; ++k)
		{
			const double u = k / 12.0, r = inner + (reach - inner) * u;
			const double side = bow * std::sin(kPi * std::min(1.0, u * 1.4));
			spoke.push_back({f.x + std::cos(gate) * r - std::sin(gate) * side,
							 f.y + std::sin(gate) * r + std::cos(gate) * side, kRoadHalf});
		}
		strokePath(road, t, spoke);
		for (StrokePoint &p : spoke)
			p.halfWidth = kCuttingHalf;
		strokePath(slot, t, spoke);
	}
	if (poolRadius > 0)
	{
		strokePath(road, t, arcPath(f.x, f.y, ringRadius, 0, 2 * kPi, kRoadHalf, 1.5));
		const RadialShape shape(poolRadius, 0.18, context, "central-quarry-pool");
		fillShape(pool, t, f.x, f.y, shape);
	}
	else
		strokePath(road, t, {StrokePoint{f.x, f.y, 2.6}});
	strokePath(slot, t, {StrokePoint{f.x, f.y, std::max(6.5, f.radius * kCuttingYard)}});

	// The wall: every island vertex within its thickness of the water, and in a cutting every vertex
	// off the slot.
	std::vector<unsigned char> water(n, 0);
	for (int i = 0; i < n; ++i)
		water[i] = !isle[i];
	const std::vector<std::int64_t> fromRim = distanceSquaredTo(t, water);
	const std::vector<int> fray = periodicNoise(t.w, t.h, 6, context.stream("central-quarry-wall"));
	const bool small = f.radius < kSmallIsland;
	const bool thin = small || f.squeeze > 0;
	const double least = thin ? kSmallWallLeast : kWallLeast, spread = thin ? kSmallWallSpread : kWallSpread;
	const double gateHalf = kGateHalf - 0.5 * f.squeeze;
	const int gateGap = std::max(1, kFaceGateGap - f.squeeze), slipGap = std::max(1, kFaceSlipGap - f.squeeze);
	std::vector<unsigned char> gate(n, 0), slip(n, 0), rock(n, 0), floor(n, 0);
	for (int i = 0; i < n; ++i)
	{
		if (!isle[i])
			continue;
		for (double angle : f.gates)
			gate[i] = gate[i] || inLane(i, angle, gateHalf);
		slip[i] = !gate[i] && inLane(i, f.slip, kSlipHalf);
		const double depth = std::sqrt(double(fromRim[i]));
		const double thick = least + spread * fray[i] / 65536.0;
		rock[i] = !gate[i] && !slip[i] && !road[i] &&
				  (depth <= thick || (f.design == PitDesign::Cutting && !slot[i]));
		floor[i] = !rock[i];
	}
	// One floor: a pocket of ground the rock cut off is rock.
	{
		const std::vector<unsigned char> joined = largestRegion(t, floor, GridNeighbors::Cardinal);
		for (int i = 0; i < n; ++i)
			if (floor[i] && !joined[i])
			{
				floor[i] = 0;
				rock[i] = 1;
			}
	}
	std::vector<unsigned char> opening(n, 0);
	for (int i = 0; i < n; ++i)
	{
		const double depth = std::sqrt(double(fromRim[i]));
		opening[i] = gate[i] && depth <= least + spread;
	}
	const std::vector<std::int64_t> fromGate = distanceSquaredTo(t, opening);
	for (int i = 0; i < n; ++i)
		if (isle[i])
			L.terrain[i] = !rock[i]                                 ? DIRT
						   : fromGate[i] <= kShoulder * kShoulder ? RIDGE_ROCK
																	: CLIFFS;
	const auto canGrow = [&](int i)
	{ return isle[i] && L.terrain[i] == DIRT && !road[i] && !gate[i] && !slip[i]; };
	thickenRidges(L.terrain, t, canGrow, nullptr, CLIFFS);
	thickenRidges(L.terrain, t, canGrow, nullptr, RIDGE_ROCK);
	for (int i = 0; i < n; ++i)
	{
		if (!isle[i])
			continue;
		if (L.terrain[i] == CLIFFS || L.terrain[i] == RIDGE_ROCK)
		{
			(L.terrain[i] == CLIFFS ? L.wall : L.shoulder)[i] = 1;
			continue;
		}
		const double depth = std::sqrt(double(fromRim[i]));
		if (pool[i] || (slip[i] && poolRadius > 0 &&
						std::hypot(offset(i).x, offset(i).y) > poolRadius - 1))
			L.terrain[i] = WATER;
		else if (slip[i] && depth <= least + spread + 1)
			L.terrain[i] = MUD;
		else if (road[i])
			L.terrain[i] = TRAIL;
		else if (opening[i])
			L.terrain[i] = MUD; // nothing can be built here, so no gate can be walled shut
	}
	// The pit's tiles: those a unit walks whose corners are all the island's.
	const auto corners = [&](int i, const auto &every)
	{
		const int x = t.remainderX(i), y = i / t.w;
		return every(i) && every(t.at(x + 1, y)) && every(t.at(x, y + 1)) && every(t.at(x + 1, y + 1));
	};
	const std::vector<unsigned char> walkable = walkableTiles(L.terrain, t);
	for (int i = 0; i < n; ++i)
	{
		L.island[i] = walkable[i] && corners(i, [&](int c) { return isle[c] != 0; });
		const auto touches = [&](const std::vector<unsigned char> &mask)
		{ return !corners(i, [&](int c) { return mask[c] == 0; }); };
		L.gates[i] = touches(opening);
		L.slipway[i] = touches(slip);
	}

	// The garden, laid before the stone so it always finds its room: the floor with the most room round
	// it, away from the roads, grown to size in a lobed patch.
	{
		std::vector<unsigned char> busy(n, 0);
		for (int i = 0; i < n; ++i)
			busy[i] = road[i] || gate[i] || slip[i];
		const std::vector<std::int64_t> clear = distanceSquaredTo(t, busy);
		const std::vector<int> lobes = periodicNoise(t.w, t.h, 4, context.stream("central-quarry-garden"));
		std::vector<unsigned char> plot(n, 0);
		int seed = -1;
		std::int64_t best = 0;
		for (int i = 0; i < n; ++i)
			if (isle[i] && L.terrain[i] == DIRT && clear[i] >= 2 && clear[i] > best)
			{
				best = clear[i];
				seed = i;
			}
		if (seed < 0)
			return "The island has no room for its garden; use a bigger island.";
		std::vector<int> queued(n, 0);
		growWater(
			t, plot, seed, small ? kSmallGardenTiles : kGardenTiles,
			[&](int i) { return isle[i] && L.terrain[i] == DIRT && clear[i] >= 2; },
			[&](int i) { return (long long)t.dist2(t.remainderX(seed), seed / t.w, t.remainderX(i), i / t.w) * 4000 + lobes[i]; },
			queued, 1);
		for (int i = 0; i < n; ++i)
			if (plot[i])
				L.terrain[i] = LOAM;
		for (int i = 0; i < n; ++i)
			L.garden[i] = L.island[i] && corners(i, [&](int c) { return L.terrain[c] == LOAM; });
		if (std::count(L.garden.begin(), L.garden.end(), 1) < kLeastGardenTiles)
			return "The island has no room for its garden; use a bigger island.";
	}
	// The faces: tiles of plain floor touching the wall, clear of the gates and the slipway.
	std::vector<unsigned char> blocked(n, 0);
	for (int i = 0; i < n; ++i)
	{
		const int x = t.remainderX(i), y = i / t.w;
		int rocky = 0;
		for (int c : {i, t.at(x + 1, y), t.at(x, y + 1), t.at(x + 1, y + 1)})
			rocky += L.wall[c] || L.shoulder[c];
		blocked[i] = rocky >= 2;
	}
	const std::vector<unsigned char> foot = dilate(t, blocked, 1);
	const std::vector<int> gateSteps = stepsFrom(t, L.gates), slipSteps = stepsFrom(t, L.slipway);
	std::vector<unsigned char> bare(n, 0);
	for (int i = 0; i < n; ++i)
		bare[i] = L.island[i] && corners(i, [&](int c) { return L.terrain[c] == DIRT; });
	std::vector<int> feet;
	for (int i = 0; i < n; ++i)
		if (bare[i] && foot[i] && gateSteps[i] >= gateGap && slipSteps[i] >= slipGap)
			feet.push_back(i);
	const int faces = std::max(1, stone <= 5 ? 2 : stone <= 11 ? 3 : 4);
	std::vector<unsigned char> stoneTiles(n, 0);
	std::vector<unsigned char> canStand(n, 0);
	for (int i : feet)
		canStand[i] = 1;
	int laid = 0, facesLaid = 0;
	for (int face = 0; face < faces; ++face)
	{
		const int share = stone * (face + 1) / faces - stone * face / faces;
		// The next face starts at the foot tile farthest from the faces so far, the first at the one
		// farthest from the gates; a face too cramped for its share leaves the rest to the next.
		const std::vector<int> away = stepsFrom(t, facesLaid ? stoneTiles : L.gates);
		int seed = -1;
		for (int i : feet)
			if (!stoneTiles[i] && (!facesLaid || away[i] >= kFaceSpacing) && (seed < 0 || away[i] > away[seed]))
				seed = i;
		if (seed < 0)
			break;
		++facesLaid;
		const int wanted = face + 1 == faces ? stone - laid : share;
		std::vector<int> queue{seed};
		std::vector<unsigned char> seen(n, 0);
		seen[seed] = 1;
		int grown = 0;
		for (size_t head = 0; head < queue.size() && grown < wanted; ++head)
		{
			const int i = queue[head];
			stoneTiles[i] = 1;
			++grown;
			for (const auto &step : kCardinalSteps)
			{
				const int j = t.at(t.remainderX(i) + step[0], i / t.w + step[1]);
				if (canStand[j] && !stoneTiles[j] && !seen[j])
				{
					seen[j] = 1;
					queue.push_back(j);
				}
			}
		}
		laid += grown;
	}
	// What the faces had no foot for goes beside them, a second row out from the wall.
	while (laid < stone)
	{
		int best = -1;
		for (int i = 0; i < n; ++i)
		{
			if (!bare[i] || stoneTiles[i] || gateSteps[i] < gateGap || slipSteps[i] < slipGap)
				continue;
			bool beside = false, buries = false;
			for (const auto &step : kCardinalSteps)
				beside = beside || stoneTiles[t.at(t.remainderX(i) + step[0], i / t.w + step[1])];
			// Never the last standing room beside a stone already laid.
			for (int dy = -1; dy <= 1 && beside; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int j = t.at(t.remainderX(i) + dx, i / t.w + dy);
					if (!stoneTiles[j])
						continue;
					int room = 0;
					for (int ey = -1; ey <= 1; ++ey)
						for (int ex = -1; ex <= 1; ++ex)
						{
							const int k = t.at(t.remainderX(j) + ex, j / t.w + ey);
							room += k != i && L.island[k] && !stoneTiles[k];
						}
					buries = buries || room == 0;
				}
			if (beside && !buries && (best < 0 || foot[i] > foot[best]))
				best = i;
		}
		if (best < 0)
			return "The island has no room for its quarry; use a bigger island.";
		stoneTiles[best] = 1;
		++laid;
	}
	if (facesLaid < faces && !f.lastResort)
		return "The island has no room for its quarry; use a bigger island.";
	// Every tile of stone has somewhere to stand beside it that is walked to from a gate.
	{
		std::vector<unsigned char> free(n, 0), from(n, 0);
		for (int i = 0; i < n; ++i)
		{
			free[i] = L.island[i] && !stoneTiles[i];
			from[i] = free[i] && L.gates[i];
		}
		const std::vector<int> walked = stepsFrom(t, from, free);
		for (int i = 0; i < n; ++i)
			if (stoneTiles[i] && !besideReached(t, walked, i))
				return "The island has no room for its quarry; use a bigger island.";
	}
	L.quarry = stoneTiles;
	const std::vector<unsigned char> stoneCorners = tileCorners(t, stoneTiles);
	for (int i = 0; i < n; ++i)
		if (stoneCorners[i])
			L.terrain[i] = GRASS;

	// Spoil: gravel heaps on bare floor at the wall's foot, where nothing else stands.
	{
		const std::vector<int> heaps = periodicNoise(t.w, t.h, 5, context.stream("central-quarry-spoil"));
		std::vector<unsigned char> rockMask(n, 0), used(n, 0);
		for (int i = 0; i < n; ++i)
		{
			rockMask[i] = L.wall[i] || L.shoulder[i];
			used[i] = road[i] || stoneCorners[i] || L.terrain[i] == LOAM || L.terrain[i] == WATER;
		}
		const std::vector<unsigned char> near = dilate(t, rockMask, 2), keep = dilate(t, used, 1);
		for (int i = 0; i < n; ++i)
			if (isle[i] && L.terrain[i] == DIRT && near[i] && !keep[i] && heaps[i] > 40000)
				L.terrain[i] = MUD;
	}
	L.faces = facesLaid;

	return "";
}

Layout designAfresh(const GenerationRequest &request, GenerationContext &context)
{
	const CentralQuarryOptions o(request);
	Layout L;
	L.t = Torus(1 << request.wDec, 1 << request.hDec);
	const Torus &t = L.t;
	const int n = t.size(), teams = request.nbTeams;
	L.terrain.assign(n, GRASS);
	if (teams < 2)
	{
		L.failure = "Central Quarry needs at least two colonies.";
		return L;
	}

	// The lake and its island, in the middle of the map.
	const LakeSize size = lakeSizeFor(request);
	const double mapScale = size.mapScale, islandR = size.island, lakeR = size.lake;
	if (!size.fits)
	{
		L.failure = "The lake does not fit this map; use a smaller lake or a bigger map.";
		return L;
	}
	// The middle of the map: nothing on a torus is more central than anything else, but the preview
	// and the minimap show the isle where a player looks first.
	const double lx = t.w / 2, ly = t.h / 2;
	const RadialShape lakeShape(lakeR, kLakeRoughness, context, "central-quarry-lake");
	const RadialShape islandShape(islandR, kIslandRoughness, context, "central-quarry-island");
	const double lakeStretch =
		1 + context.bounded("central-quarry-lake", kLakeStretchPercent + 1) / 100.0;
	const double lakeAxis = context.bounded("central-quarry-lake", 1800) / 1800.0 * kPi;
	const double drift = kIslandDrift * std::max(0.0, lakeR * lakeStretch - islandR - kLeastMoat) *
						 (context.bounded("central-quarry-island", 1000) / 1000.0 * 2 - 1);
	const double ix = lx + drift * std::cos(lakeAxis), iy = ly + drift * std::sin(lakeAxis);
	std::vector<unsigned char> islandCorners(n, 0), lakeCorners(n, 0);
	for (int i = 0; i < n; ++i)
	{
		const int x = t.remainderX(i), y = i / t.w;
		islandCorners[i] = insideOutline(t, islandShape, ix, iy, 1, 0, x, y);
		lakeCorners[i] = insideOutline(t, lakeShape, lx, ly, lakeStretch, lakeAxis, x, y);
	}
	// The moat is at least kLeastMoat corners wide wherever the rough outlines came close.
	const std::vector<unsigned char> moat = dilateRound(t, islandCorners, kLeastMoat);
	for (int i = 0; i < n; ++i)
		if ((lakeCorners[i] || moat[i]) && !islandCorners[i])
			L.terrain[i] = WATER;
	// Along a ray from the island's middle: where the island ends and where the water beyond it ends.
	const double limit = lakeR * lakeStretch * (1 + kLakeRoughness) + std::abs(drift) + kLeastMoat + 4;
	const auto ray = [&](double angle)
	{
		const double cx = std::cos(angle), cy = std::sin(angle);
		const auto at = [&](double r)
		{ return t.at(int(std::lround(ix + cx * r)), int(std::lround(iy + cy * r))); };
		double rim = 0;
		while (rim < limit && islandCorners[at(rim)])
			rim += 0.5;
		// The shore is the first grass that is not the island's own: on a diagonal the rounded ray can
		// step back onto an island corner (a half-tile "crossing" put a bar's shore end on the island).
		double shore = rim;
		while (shore < limit && (L.terrain[at(shore)] != GRASS || islandCorners[at(shore)]))
			shore += 0.5;
		return std::pair<double, double>{rim, shore};
	};
	// The crossings, evenly round the island give or take a little, turned to where the longest of
	// them is shortest, ties to the first of 72 turns from a random start.
	const int bars = std::clamp(o.sandBars, 1, 4);
	std::vector<double> barAngles;
	{
		std::vector<double> lean;
		for (int b = 0; b < bars; ++b)
			lean.push_back((context.bounded("central-quarry-bars", 1000) / 1000.0 * 2 - 1) *
						   kCrossingJitterDegrees * kPi / 180);
		const double first = context.bounded("central-quarry-bars", 72) * 2 * kPi / 72;
		double shortest = 1e9;
		for (int d = 0; d < 72; ++d)
		{
			std::vector<double> angles;
			double longest = 0;
			for (int b = 0; b < bars; ++b)
			{
				angles.push_back(first + d * 2 * kPi / 72 + b * 2 * kPi / bars + lean[b]);
				const auto [rim, shore] = ray(angles.back());
				longest = std::max(longest, shore - rim);
			}
			if (longest < shortest)
			{
				shortest = longest;
				barAngles = angles;
			}
		}
		context.telemetry.measure("central-quarry.bars.longest-crossing", shortest);
	}
	std::vector<unsigned char> barCorners(n, 0), deckCorners(n, 0);
	std::vector<int> landfalls; // where each crossing's road comes ashore
	for (double angle : barAngles)
	{
		const auto [rim, shore] = ray(angle);
		const ShapePoint from{ix + std::cos(angle) * (rim - 2), iy + std::sin(angle) * (rim - 2)};
		const ShapePoint to{ix + std::cos(angle) * (shore + kCrossingLandfall),
							iy + std::sin(angle) * (shore + kCrossingLandfall)};
		std::vector<StrokePoint> path =
			wanderingPath(t, from, to, kBankHalf, kCrossingWander, 0.12, context.stream("central-quarry-bars"));
		std::vector<unsigned char> own(n, 0);
		strokePath(own, t, path);
		for (int i = 0; i < n; ++i)
			barCorners[i] |= own[i] ? 1 << int(landfalls.size()) : 0;
		for (StrokePoint &p : path)
			p.halfWidth = kRoadHalf;
		strokePath(deckCorners, t, path);
		landfalls.push_back(t.at(int(std::lround(to.x)), int(std::lround(to.y))));
	}
	for (int i = 0; i < n; ++i)
		if (!islandCorners[i])
		{
			if (barCorners[i] && L.terrain[i] == WATER)
				L.terrain[i] = MUD;
			if (o.haulRoads && deckCorners[i])
				L.terrain[i] = TRAIL;
		}

	// The pit. Its slipway breaks the wall in the middle of the widest stretch between two gates.
	PitFrame frame;
	frame.x = ix;
	frame.y = iy;
	frame.radius = islandR;
	frame.gates = barAngles;
	frame.design = o.pit > 0 ? PitDesign(o.pit - 1)
							 : PitDesign(context.bounded("central-quarry-design", int(PitDesign::Count)));
	{
		std::vector<double> turns;
		for (double angle : barAngles)
			turns.push_back(std::fmod(std::fmod(angle, 2 * kPi) + 2 * kPi, 2 * kPi));
		std::sort(turns.begin(), turns.end());
		double widest = -1;
		for (size_t b = 0; b < turns.size(); ++b)
		{
			const double next = b + 1 < turns.size() ? turns[b + 1] : turns[0] + 2 * kPi;
			if (next - turns[b] > widest)
			{
				widest = next - turns[b];
				frame.slip = (turns[b] + next) / 2;
			}
		}
	}
	for (auto *mask : {&L.island, &L.gates, &L.slipway, &L.quarry, &L.wall, &L.shoulder, &L.garden, &L.roads})
		mask->assign(n, 0);
	const PitDesign asked = frame.design;
	// A small isle has no floor to spare for a hill or a pool.
	if (islandR < kSmallIsland)
		frame.design = PitDesign::Open;
	// Squeezed until everything fits; a hill or a pool that never does gives way to the open floor.
	const Layout unpitted = L;
	for (int attempt = 0; attempt < 2 * kPitSqueezes; ++attempt)
	{
		L = unpitted;
		frame.squeeze = attempt % kPitSqueezes;
		if (attempt >= kPitSqueezes)
			frame.design = PitDesign::Open;
		frame.lastResort = attempt + 1 == 2 * kPitSqueezes;
		if (L.failure = drawPit(L, islandCorners, frame, o.quarrySize, context); L.failure.empty())
			break;
	}
	if (!L.failure.empty())
		return L;
	context.telemetry.choice("central-quarry.pit", pitName(frame.design));
	if (frame.design != asked)
		context.telemetry.fallback("central-quarry.pit.opened", "No room for the pit's design; an open pit instead");
	context.telemetry.measure("central-quarry.pit.squeeze", frame.squeeze);
	context.telemetry.measure("central-quarry.quarry.faces", L.faces);
	context.telemetry.measure("central-quarry.garden.tiles", int(std::count(L.garden.begin(), L.garden.end(), 1)));

	// Streams from the country into the lake, keeping clear of the bars' shore ends, each crossed by
	// gravel fords.
	L.streams.assign(n, 0);
	const std::vector<unsigned char> barKeepOut = dilate(t, barCorners, kStreamBarGap);
	// Other streams, except where they meet the lake: every stream ends there.
	std::vector<unsigned char> streamKeepOut(n, 0);
	// One stream on maps no bigger than 128 (review round 7: two dominated the map).
	const int streams = std::min(t.w, t.h) <= 128
							? 1
							: kLeastStreams + int(context.bounded("central-quarry-streams", kStreamSpread));
	const double side = std::min(t.w, t.h);
	int streamsDrawn = 0;
	for (int k = 0; k < streams; ++k)
	{
		// A stream may not come near a bar or its shore end: one that wandered across a bar's end cut
		// the bar off from the country (256x256, one bar, seed 8).
		double angle = 0;
		bool clear = false;
		std::vector<StrokePoint> path;
		for (int attempt = 0; attempt < 12 && !clear; ++attempt)
		{
			angle = context.bounded("central-quarry-streams", 3600) / 3600.0 * 2 * kPi;
			clear = true;
			for (double bar : barAngles)
				clear = clear && std::abs(std::remainder(angle - bar, 2 * kPi)) >=
									 kStreamBarGapDegrees * kPi / 180;
			if (!clear)
				continue;
			const auto [rim, shore] = ray(angle);
			const double length = kStreamShare * side;
			const ShapePoint mouth{ix + std::cos(angle) * (rim + shore) / 2,
								   iy + std::sin(angle) * (rim + shore) / 2};
			const double skew = (context.bounded("central-quarry-streams", 1000) / 1000.0 * 2 - 1) *
								kStreamSkewDegrees * kPi / 180;
			const ShapePoint source{ix + std::cos(angle + skew) * (shore + length),
									iy + std::sin(angle + skew) * (shore + length)};
			// Waypoints between source and mouth, each pushed sideways; a wandering path between each
			// pair, joined, and tapered from source to mouth.
			const double ux = mouth.x - source.x, uy = mouth.y - source.y;
			const double span = std::max(1.0, std::hypot(ux, uy));
			std::vector<ShapePoint> waypoints{source};
			for (int b = 1; b <= kStreamBends; ++b)
			{
				const double f = double(b) / (kStreamBends + 1);
				const double sway = (context.bounded("central-quarry-streams", 1000) / 1000.0 * 2 - 1) *
									kStreamSway * length;
				waypoints.push_back({source.x + ux * f - uy / span * sway,
									 source.y + uy * f + ux / span * sway});
			}
			waypoints.push_back(mouth);
			// A Catmull-Rom curve through the waypoints (splinePath, Drawing.h).
			path = splinePath(waypoints, kStreamStep);
			// Width: tapering from source to mouth, varying along the stream.
			std::vector<double> swell;
			for (size_t q = 0; q <= path.size() / kStreamWidthCell + 1; ++q)
				swell.push_back(context.bounded("central-quarry-streams", 1000) / 1000.0 * 2 - 1);
			for (size_t q = 0; q < path.size(); ++q)
			{
				const double f = path.size() > 1 ? double(q) / (path.size() - 1) : 0;
				const double cell = double(q) / kStreamWidthCell;
				const size_t c = size_t(cell);
				const double noise = swell[c] + (swell[c + 1] - swell[c]) * (cell - c);
				path[q].halfWidth = (kStreamSourceHalf + (kStreamMouthHalf - kStreamSourceHalf) * f) *
									(1 + kStreamWidthNoise * noise);
			}
			clear = !strokeIntersectsMask(t, path, barKeepOut) &&
					!strokeIntersectsMask(t, path, streamKeepOut);
		}
		if (!clear)
			continue;
		std::vector<unsigned char> line(n, 0);
		strokePath(line, t, path);
		for (int i = 0; i < n; ++i)
			if (line[i] && L.terrain[i] == GRASS && !islandCorners[i] && !barCorners[i])
			{
				L.terrain[i] = WATER;
				L.streams[i] = 1;
			}
		// Fords, measured along the stream from its source.
		double travelled = 0, next = kFordSpacing / 2;
		for (size_t p = 1; p < path.size(); ++p)
		{
			travelled += std::hypot(path[p].x - path[p - 1].x, path[p].y - path[p - 1].y);
			if (travelled < next)
				continue;
			next += kFordSpacing * (kFordSpacingLow +
									(kFordSpacingHigh - kFordSpacingLow) *
										context.bounded("central-quarry-fords", 1000) / 1000.0);
			if (std::hypot(path[p].x - lx, path[p].y - ly) < lakeR * lakeStretch + kFordLakeGap)
				continue;
			std::vector<unsigned char> ford(n, 0);
			strokePath(ford, t,
					   {StrokePoint{path[p].x, path[p].y,
									kFordHalf * (0.8 + 0.4 * context.bounded("central-quarry-fords", 1000) / 1000.0)}});
			for (int i = 0; i < n; ++i)
				if (ford[i] && L.streams[i])
					L.terrain[i] = MUD;
		}
		++streamsDrawn;
		streamKeepOut = dilate(t, L.streams, kStreamGap);
		for (int i = 0; i < n; ++i)
			if (std::hypot(t.offsetX(int(lx), t.remainderX(i)), t.offsetY(int(ly), i / t.w)) <
				lakeR * lakeStretch * (1 + kLakeRoughness) + kStreamGap)
				streamKeepOut[i] = 0;
	}
	context.telemetry.measure("central-quarry.streams", streamsDrawn);
	L.bars.assign(n, 0);
	for (int i = 0; i < n; ++i)
		if (barCorners[i])
			for (int dy = -1; dy <= 0; ++dy)
				for (int dx = -1; dx <= 0; ++dx)
					L.bars[t.at(t.remainderX(i) + dx, i / t.w + dy)] |= barCorners[i];

	// The country round the lake: woodland where a noise field is highest, farmland elsewhere, each
	// with its ponds, kept off the lake.
	std::vector<unsigned char> lakeZone(n, 0);
	for (int i = 0; i < n; ++i)
		lakeZone[i] = L.terrain[i] != GRASS || islandCorners[i];
	lakeZone = dilate(t, lakeZone, kLakeKeepOut);
	// Furnished ground reaches the lake's shore; only new lakes keep lakeZone's distance from it.
	std::vector<unsigned char> country(n, 0);
	for (int i = 0; i < n; ++i)
		country[i] = L.terrain[i] == GRASS && !islandCorners[i] && !barCorners[i];
	std::vector<int> woods = fractalNoise(t.w, t.h, 64, 3, context.stream("central-quarry-woods"));
	{
		const std::vector<int> fromStreams = stepsFrom(t, L.streams);
		const double farthest = std::hypot(t.w / 2.0, t.h / 2.0);
		for (int i = 0; i < n; ++i)
		{
			const double away =
				std::hypot(t.offsetX(int(lx), t.remainderX(i)), t.offsetY(int(ly), i / t.w)) / farthest;
			woods[i] = int(woods[i] + kEdgeWoods * 65535 * away);
			if (fromStreams[i] >= 0 && fromStreams[i] < kStreamMeadow)
				woods[i] = 0;
		}
	}
	L.woodland = noisyShare(country, woods, std::clamp(o.woodland, 0, 100));
	L.open.assign(n, 0);
	for (int i = 0; i < n; ++i)
		L.open[i] = country[i] && !L.woodland[i];
	// The country's lakes: rough outlines of every size, dropped at random and kept apart from the
	// isle's lake and from one another.
	// Beyond a 256x256 map's area they come at half the density, so the isle's lake still stands out
	// on a 512 map (review round 2).
	const int wanted = std::max(1, std::min(n, kDenseLakeArea) / kTilesPerLake +
									   std::max(0, n - kDenseLakeArea) / (2 * kTilesPerLake));
	std::vector<unsigned char> prize(n, 0);
	for (int i = 0; i < n; ++i)
		prize[i] = L.terrain[i] != GRASS || islandCorners[i];
	std::vector<unsigned char> taken = dilate(t, prize, kPrizeLakeGap);
	{
		const std::vector<unsigned char> nearStreams = dilate(t, L.streams, kLakeGap);
		for (int i = 0; i < n; ++i)
			taken[i] = taken[i] || nearStreams[i];
	}
	const double countryShare =
		std::min(t.w, t.h) <= 128 ? kSmallMapCountryLakeShare : kCountryLakeShare;
	const int greatestCountryLake =
		std::max(kLeastLakeRadius, std::min(kGreatestLakeRadius, int(lakeR * countryShare)));
	int placed = 0;
	for (int lake = 0; lake < wanted; ++lake)
		for (int attempt = 0; attempt < kLakeAttempts; ++attempt)
		{
			const int cx = int(context.bounded("central-quarry-lakes", std::uint32_t(t.w)));
			const int cy = int(context.bounded("central-quarry-lakes", std::uint32_t(t.h)));
			// Small lakes are common and big ones rare: the radius is the lower of two draws.
			const int span = greatestCountryLake - kLeastLakeRadius + 1;
			const double r =
				kLeastLakeRadius + std::min(context.bounded("central-quarry-lakes", span),
											context.bounded("central-quarry-lakes", span));
			const double stretch = 1 + context.bounded("central-quarry-lakes", 81) / 100.0;
			const double axis = context.bounded("central-quarry-lakes", 1800) / 1800.0 * kPi;
			const RadialShape shape(r, kCountryLakeRoughness, context, "central-quarry-lakes");
			std::vector<int> corners;
			bool clear = true;
			const int reach = int(std::ceil(r * stretch * (1 + kCountryLakeRoughness))) + 1;
			for (int dy = -reach; dy <= reach && clear; ++dy)
				for (int dx = -reach; dx <= reach && clear; ++dx)
					if (insideOutline(t, shape, cx, cy, stretch, axis, cx + dx, cy + dy))
					{
						const int i = t.at(cx + dx, cy + dy);
						clear = !taken[i];
						corners.push_back(i);
					}
			if (!clear || corners.empty())
				continue;
			// The lake and the square of kLakeGap round each of its corners are taken: a local stamp,
			// not a dilation of the whole map for every lake.
			for (int i : corners)
			{
				L.terrain[i] = WATER;
				for (int dy = -kLakeGap; dy <= kLakeGap; ++dy)
					for (int dx = -kLakeGap; dx <= kLakeGap; ++dx)
						taken[t.at(t.remainderX(i) + dx, i / t.w + dy)] = 1;
			}
			++placed;
			break;
		}
	context.telemetry.measure("central-quarry.lakes.wanted", wanted);
	context.telemetry.measure("central-quarry.lakes.placed", placed);
	// The highland: tors of bare rock on the high ground, their long axes along one grain, each with a
	// broken skirt of scree, and dry heath round them where no water is near enough for bare ground to
	// cost a field its growth. Damp meadow lines the streams.
	{
		const std::vector<int> relief = fractalNoise(t.w, t.h, 56, 3, context.stream("central-quarry-relief"));
		const std::vector<int> scatter = periodicNoise(t.w, t.h, 6, context.stream("central-quarry-scree"));
		const std::vector<int> heath = fractalNoise(t.w, t.h, 18, 2, context.stream("central-quarry-scree"));
		const double grain = context.bounded("central-quarry-relief", 1800) / 1800.0 * kPi;
		std::vector<unsigned char> water(n, 0), busy(n, 0), tors(n, 0), spaced(n, 0), grass(n, 0);
		for (int i = 0; i < n; ++i)
		{
			water[i] = L.terrain[i] == WATER;
			busy[i] = L.terrain[i] != GRASS || islandCorners[i];
		}
		const std::vector<int> fromWet = stepsFrom(t, water), fromBusy = stepsFrom(t, busy);
		const int wantedTors = n / kTilesPerTor;
		int raised = 0;
		for (int attempt = 0; attempt < wantedTors * 12 && raised < wantedTors; ++attempt)
		{
			const int cx = int(context.bounded("central-quarry-tors", std::uint32_t(t.w)));
			const int cy = int(context.bounded("central-quarry-tors", std::uint32_t(t.h)));
			const double r = kLeastTor + (kGreatestTor - kLeastTor) * context.bounded("central-quarry-tors", 1000) / 1000.0;
			const double stretch = 1.2 + context.bounded("central-quarry-tors", 121) / 100.0;
			const double axis = grain + (context.bounded("central-quarry-tors", 61) - 30.0) * kPi / 180;
			const RadialShape shape(r, 0.32, context, "central-quarry-tors");
			if (relief[t.at(cx, cy)] < kTorRelief)
				continue;
			std::vector<int> corners;
			bool clear = true;
			const int reach = int(std::ceil(r * stretch * 1.32)) + 1;
			for (int dy = -reach; dy <= reach && clear; ++dy)
				for (int dx = -reach; dx <= reach && clear; ++dx)
					if (insideOutline(t, shape, cx, cy, stretch, axis, cx + dx, cy + dy))
					{
						const int i = t.at(cx + dx, cy + dy);
						clear = fromBusy[i] >= kTorClearance && !spaced[i];
						corners.push_back(i);
					}
			if (!clear || corners.empty())
				continue;
			++raised;
			for (int i : corners)
			{
				tors[i] = 1;
				for (int dy = -kTorGap; dy <= kTorGap; ++dy)
					for (int dx = -kTorGap; dx <= kTorGap; ++dx)
						spaced[t.at(t.remainderX(i) + dx, i / t.w + dy)] = 1;
			}
		}
		for (int i = 0; i < n; ++i)
			grass[i] = L.terrain[i] == GRASS && !tors[i] && fromBusy[i] >= 2;
		// Round distances, not steps: a skirt by steps is a box.
		const std::vector<std::int64_t> fromTor = distanceSquaredTo(t, tors), fromStreams = distanceSquaredTo(t, L.streams);
		const auto within = [&](std::int64_t squared, double reach) { return squared >= 0 && double(squared) <= reach * reach; };
		for (int i = 0; i < n; ++i)
		{
			if (tors[i])
				L.terrain[i] = RIDGE_ROCK;
			else if (grass[i] && within(fromTor[i], 0.6 + kScreeReach * std::clamp((scatter[i] - 26000) / 22000.0, 0.0, 1.0)))
				L.terrain[i] = MUD;
			else if (grass[i] && fromWet[i] >= kHeathDry && within(fromTor[i], kHeathReach * std::clamp((heath[i] - 27000) / 14000.0, 0.0, 1.0)))
				L.terrain[i] = DIRT;
			else if (L.terrain[i] == GRASS && !islandCorners[i] && !barCorners[i] && relief[i] < 36000 &&
					 within(fromStreams[i], 1 + kMeadowReach * scatter[i] / 65536.0))
				L.terrain[i] = LOAM;
		}
		thickenRidges(L.terrain, t, [&](int i)
					  { return fromBusy[i] >= 4 && (L.terrain[i] == MUD || L.terrain[i] == GRASS || L.terrain[i] == DIRT); },
					  nullptr, RIDGE_ROCK);
		for (int i = 0; i < n; ++i)
		{
			const bool soil = L.terrain[i] == GRASS || L.terrain[i] == LOAM;
			L.woodland[i] = L.woodland[i] && soil;
			L.open[i] = L.open[i] && soil;
		}
		context.telemetry.measure("central-quarry.tors", raised);
		context.telemetry.measure("central-quarry.heath", int(std::count(L.terrain.begin(), L.terrain.end(), DIRT)));
	}

	// The ground as the game will draw it, and every tile's walk to the isle.
	const std::vector<unsigned char> pureWater = pureTiles(L.terrain, t, WATER);
	const std::vector<unsigned char> pureGrass = pureTiles(L.terrain, t, GRASS);
	const auto walkable = walkableTiles(L.terrain, t);
	const std::vector<unsigned char> mainland = largestRegion(t, walkable, GridNeighbors::Eight);
	int islandTiles = 0;
	for (int i = 0; i < n; ++i)
		if (L.island[i])
		{
			++islandTiles;
			if (!mainland[i])
			{
				L.failure = "A crossing did not reach the island.";
				return L;
			}
		}
	const std::vector<int> toIsle = stepsFrom(t, L.island, walkable);
	// A swimmer's way in: over land and water, but only by a gate or the slipway.
	std::vector<unsigned char> amphibious = walkable;
	for (int i = 0; i < n; ++i)
		amphibious[i] = amphibious[i] || pureWater[i];
	const std::vector<int> swimToIsle = stepsFrom(t, L.island, amphibious);
	const std::vector<int> fromWater = stepsFrom(t, pureWater);

	// The sites: roomy grass on the mainland, clear of the lake, all at about the same walk from the
	// isle, spread by walking distance within that band.
	std::vector<unsigned char> roomy = erode(t, pureGrass, kSiteRoom);
	std::vector<int> distances;
	// The lake clearance is by steps from the lake's own water, not any pond's.
	std::vector<unsigned char> lakeWater(n, 0);
	for (int i = 0; i < n; ++i)
		lakeWater[i] = pureWater[i] && (lakeCorners[i] || moat[i]);
	const std::vector<int> fromLake = stepsFrom(t, lakeWater);
	L.commons.assign(n, 0);
	for (int i = 0; i < n; ++i)
		L.commons[i] = fromLake[i] >= 0 && fromLake[i] <= kCommons;
	for (int i = 0; i < n; ++i)
	{
		roomy[i] = roomy[i] && mainland[i] && !L.island[i] && toIsle[i] > 0 &&
				   fromLake[i] >= kSiteLakeClearance;
		if (roomy[i])
			distances.push_back(toIsle[i]);
	}
	if (int(distances.size()) < teams)
	{
		L.failure = "This map has no room for that many colonies; use a bigger map or fewer colonies.";
		return L;
	}
	// A pick prefers a site whose crops already regrow and whose reachable room is enough, so a
	// pond is dug only where the band holds no watered ground (spreadInWalkBand, WalkBandStarts.h).
	const Fertility::Field startField = cropGrowthField(L.terrain, t);
	const WalkBandStarts starts =
		spreadInWalkBand(t, roomy, walkable, toIsle, swimToIsle, startField, teams, mapScale, lakeR,
						 context, "central-quarry-sites", "central-quarry.sites.candidates",
						 walkBand(t.at(int(std::lround(lx)), int(std::lround(ly)))));
	L.sites = starts.sites;
	L.distance = starts.distance;
	L.band = starts.band;
	const int bestSpacing = starts.spacing;
	const char *preferenceUsed = starts.preference;
	if (L.sites.empty() || bestSpacing < kLeastSpacing)
	{
		L.failure = "This map has no room for that many colonies; use a bigger map or fewer colonies.";
		return L;
	}
	if (bestSpacing < kSiteSpacing)
		context.telemetry.fallback("central-quarry.sites.crowded",
								   "No spread reaches the intended spacing; the widest is kept");
	dealStarts(context, L.sites, "central-quarry-deal");

	// Each colony's ground, grown from its square with wandering borders: where its ponds and kit go.
	std::vector<unsigned char> land(n, 0);
	for (int i = 0; i < n; ++i)
		land[i] = mainland[i] && !L.island[i];
	// Each tile belongs to the colony whose square it walks to first (firstWalkTerritories): the
	// territories only decide where a colony's ponds, kit and swarm may go, and growing balanced, noisy
	// territories cost more than the whole trail stage.
	L.territory = firstWalkTerritories(t, land, L.sites, kSiteRoom);

	// A pond for every start that landed dry (waterDrySite, as Continents waters its colonies).
	const std::vector<int> ripple = periodicNoise(t.w, t.h, 5, context.stream("central-quarry-ponds"));
	std::vector<int> queued(n, 0);
	const DryStartPonds plan{kPondsPerColony, kPondCorners, kPondNearest, kPondFarthest + 1,
							 kSecondPondStep};
	for (int k = 0; k < teams; ++k)
	{
		// A pond keeps off every shortest walk from the site to the isle, with a margin, so digging it
		// never lengthens the walk the sites were balanced on (review round 2: a 512 map's walks
		// spread from 93 to 126 steps after its ponds were dug).
		// A tile on such a walk is at most the site's walk plus the slack from the site, so the flood
		// stops there, and the margin is stamped round the walk's tiles alone.
		const int longest = toIsle[L.sites[k]] + kRouteKeepSlack;
		const Flood fromSite = floodFrom(t, tileMask(t, {L.sites[k]}), walkable, longest);
		std::vector<unsigned char> keepDry(n, 0);
		for (int i : fromSite.visited)
			if (toIsle[i] >= 0 && fromSite.steps[i] + toIsle[i] <= longest)
				for (int dy = -kRouteKeepMargin; dy <= kRouteKeepMargin; ++dy)
					for (int dx = -kRouteKeepMargin; dx <= kRouteKeepMargin; ++dx)
						keepDry[t.at(t.remainderX(i) + dx, i / t.w + dy)] = 1;
		const DryStartWatering watered = waterDrySite(
			L.terrain, t, L.sites[k], kRoomRadius, kFertilityFloor, plan,
			[&](int i)
			{
				return L.territory[i] == k && L.terrain[i] == GRASS && !lakeZone[i] && !L.bars[i] &&
					   !keepDry[i];
			},
			[&](int i) { return kPondRipple * ripple[i] / 65536.0; }, queued, k * kPondsPerColony + 1);
		const int dug = int(std::count_if(watered.dug.begin(), watered.dug.end(),
										  [](int corners) { return corners > 0; }));
		if (!watered.dug.empty() && watered.dug.back() == 0)
			context.telemetry.fallback("central-quarry.ponds.none",
									   "No room for a pond beside a dry site", k);
		context.telemetry.measure("central-quarry.ponds.fertility-before", watered.before, k);
		context.telemetry.measure("central-quarry.ponds.dug", dug, k);
		context.telemetry.measure("central-quarry.ponds.fertility-after", watered.after, k);
	}

	// The haul roads: from every colony's dooryard to the crossing it reaches soonest, wandering with
	// the land and sharing a road already laid. Paths raise a unit's speed by half and take no crop.
	std::vector<unsigned char> homes(n, 0);
	for (int site : L.sites)
		homes[site] = 1;
	if (o.haulRoads)
	{
		const std::vector<int> broad = fractalNoise(t.w, t.h, 26, 3, context.stream("central-quarry-roads"));
		const std::vector<int> fine = fractalNoise(t.w, t.h, 8, 2, context.stream("central-quarry-roads"));
		const std::vector<int> warpX = fractalNoise(t.w, t.h, 24, 2, context.stream("central-quarry-roads"));
		const std::vector<int> warpY = fractalNoise(t.w, t.h, 24, 2, context.stream("central-quarry-roads"));
		const std::vector<unsigned char> land = walkableTiles(L.terrain, t);
		std::vector<unsigned char> wet(n, 0), gravel(n, 0);
		for (int i = 0; i < n; ++i)
		{
			wet[i] = L.terrain[i] == WATER;
			gravel[i] = L.terrain[i] == MUD || L.terrain[i] == TRAIL;
		}
		const std::vector<unsigned char> shore = dilate(t, wet, 2), crossing = dilate(t, gravel, 3);
		const std::vector<unsigned char> goal = tileMask(t, landfalls);
		std::vector<unsigned char> paved(n, 0);
		for (int k = 0; k < teams; ++k)
		{
			const int sx = t.remainderX(L.sites[k]), sy = L.sites[k] / t.w;
			// Off the water unless on a ford or a crossing, and well clear of every other home: a road
			// skirting one closes its dooryard in with its own timber (the Hungry Marches).
			const auto sound = [&](int i)
			{
				if (!land[i] || L.island[i] || (shore[i] && !crossing[i]))
					return false;
				for (int other = 0; other < teams; ++other)
					if (t.chebyshev(t.remainderX(L.sites[other]), L.sites[other] / t.w, t.remainderX(i), i / t.w) <
						(other == k ? kRoadDooryard : kRoadHomeGap))
						return false;
				return true;
			};
			std::vector<int> door;
			for (int i = 0; i < n; ++i)
				if (t.chebyshev(sx, sy, t.remainderX(i), i / t.w) == kRoadDooryard && sound(i))
					door.push_back(i);
			std::vector<int> route = cheapestWalk(
				t, GridNeighbors::Eight, door, goal,
				[&](int, int to, int dx, int dy)
				{
					if (!sound(to))
						return -1;
					const int length = dx && dy ? 14 : 10;
					const double b = broad[to] / 65535.0, f = fine[to] / 65535.0;
					return paved[to] ? length * 8 / 10 : length + int(length * (kRoadSwell * b * b + kRoadRipple * f * f * f));
				});
			if (route.empty())
			{
				context.telemetry.fallback("central-quarry.roads.none", "No ground for a colony's haul road", k);
				continue;
			}
			if (goal[route.front()])
				std::reverse(route.begin(), route.end());
			// The new road ends where its walk first meets one already laid; following that road on
			// would bend apart from it and lay two abreast.
			if (const auto joined = std::find_if(route.begin(), route.end(), [&](int i) { return paved[i] != 0; });
				joined != route.end())
				route.erase(joined + 1, route.end());
			std::vector<int> bent = route;
			for (double reach : {kRoadBend, kRoadBend / 2, kRoadBend / 4, 0.0})
				if (const std::vector<int> tried = bendRoute(t, route, warpX, warpY, reach);
					std::all_of(tried.begin(), tried.end(), sound))
				{
					bent = tried;
					break;
				}
			for (int i : bent)
				for (int dy = 0; dy <= 1; ++dy)
					for (int dx = 0; dx <= 1; ++dx)
						paved[t.at(t.remainderX(i) + dx, i / t.w + dy)] = 1;
		}
		paveRoute(L.terrain, t, paved, 2, TRAIL,
				  [&](int c) { return L.terrain[c] != WATER && !islandCorners[c]; });
	}
	for (int i = 0; i < n; ++i)
		L.roads[i] = L.terrain[i] == TRAIL && !islandCorners[i];
	L.noCover = dilate(t, homes, kHomeClearing);
	L.noFields = dilate(t, homes, kFieldClearing);
	// The look: granite highland, the country grey stone belongs to. The rules are already fixed.
	paintClimate(L.terrain, t, kClimateLooks[kQuarryClimate], LookRoles{});

	context.telemetry.measure("central-quarry.lake.radius", lakeR);
	context.telemetry.measure("central-quarry.island.radius", islandR);
	context.telemetry.measure("central-quarry.island.tiles", islandTiles);
	context.telemetry.measure("central-quarry.island.drift", drift);
	context.telemetry.measure("central-quarry.bars", bars);
	context.telemetry.measure("central-quarry.roads.vertices", int(std::count(L.roads.begin(), L.roads.end(), 1)));
	context.telemetry.measure("central-quarry.sites.distance", L.distance);
	context.telemetry.measure("central-quarry.sites.band", L.band);
	context.telemetry.measure("central-quarry.sites.spacing", bestSpacing);
	context.telemetry.choice("central-quarry.sites.preference", preferenceUsed);
	return L;
}

// A generation asks for the design twice (generate and validateWorld), and building it was most of a
// generation's time (78% on 512x512 with twelve colonies): cachedDesign (DesignCache.h) keeps the last.
Layout design(const GenerationRequest &request, GenerationContext &context)
{
	return cachedDesign<Layout>(request, context, designAfresh);
}

// What a colony's haul costs: from its workers to the nearest tile they can mine the quarry from, in
// tiles of ordinary ground, a road counting half and gravel more, deposits and buildings in the way.
// -1 when no worker reaches the stone.
double haulCost(const GenerationMap &map, const Torus &t, const std::vector<int> &workers,
				const std::vector<unsigned char> &quarry)
{
	const std::vector<unsigned char> beside = dilate(t, quarry, 1), open = walkableTiles(map);
	const auto enter = [&](int i)
	{ return 10 * 256 / std::max(1, int(map.terrainPropertiesAt(t.remainderX(i), i / t.w).groundSpeedQ8)); };
	const std::vector<int> route =
		cheapestWalk(t, GridNeighbors::Eight, workers, beside,
					 [&](int, int to, int, int) { return open[to] ? enter(to) : -1; });
	if (route.empty())
		return -1;
	double cost = 0;
	for (size_t k = 0; k + 1 < route.size(); ++k)
		cost += enter(route[k]) / 10.0;
	return cost;
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "central-quarry layout";
	const CentralQuarryOptions o(context.request);
	const Layout L = design(context.request, context);
	if (!L.failure.empty())
	{
		context.detail = L.failure;
		return false;
	}
	GenerationMap &map = game.map;
	const Torus &t = L.t;
	const int n = t.size(), teams = context.request.nbTeams;
	for (int k = 0; k < teams; ++k)
		game.addTeam();

	context.stage = "central-quarry terrain";
	writeVertices(map, L.terrain);

	context.stage = "central-quarry colonies";
	const auto homeMask = [&](int team)
	{
		std::vector<unsigned char> ground(size_t(n), 0);
		for (int i = 0; i < n; ++i)
			ground[i] = L.territory[i] == team && map.terrainPropertiesAt(t.remainderX(i), i / t.w).buildable;
		return ground;
	};
	const auto anchor = [&](int team)
	{ return MapGeneratorPoint(t.remainderX(L.sites[team]) - 2, L.sites[team] / t.w - 2); };
	if (!settleColonies(game, context, "central-quarry-starts", homeMask, anchor))
		return false;

	// The country: woodland and farmland kits, without stone, off the isle, the bars and the swarms'
	// clearings.
	context.stage = "central-quarry resources";
	const ResourceAmounts amounts{o.wheat, o.wood, 100, o.algae, o.fruit};
	const std::vector<unsigned char> reserved = swarmSurroundings(t, context);
	const std::vector<unsigned char> nearBars = dilate(t, L.bars, kBarClearance);
	const std::vector<unsigned char> nearIsland = dilate(t, L.island, 1);
	const std::vector<unsigned char> nearRoads = dilate(t, L.roads, 1);
	std::vector<unsigned char> ambientClear(n, 0);
	for (int i = 0; i < n; ++i)
		ambientClear[i] = reserved[i] || L.noFields[i] || nearBars[i] || nearIsland[i] || nearRoads[i] || L.commons[i];
	// Woodland's cover only where no crop regrows: on watered ground it grew from 24% of the map to
	// 31% in 50,000 ticks and took a fifth of the building sites (review round 1). Watered woodland
	// still carries the kit's fields and woodlots.
	const Fertility::Field watered = Fertility::forMap(map, false);
	std::vector<unsigned char> noCover = L.noCover;
	for (int i = 0; i < n; ++i)
		noCover[i] = noCover[i] || watered.at(t.remainderX(i), i / t.w) > 0;
	// The biomes dig no ponds of their own: the design has laid every lake.
	const std::vector<unsigned char> none(n, 0);
	const BiomeTerrain noPonds{none, none, none};
	furnishBiome(map, t, context, L.woodland, noPonds, scaledBiome(woodlandKit(), amounts),
				 ambientClear, "central-quarry-woodland", &noCover);
	furnishBiome(map, t, context, L.open, noPonds, scaledBiome(farmlandKit(), amounts),
				 ambientClear, "central-quarry-farmland", &noCover);
	std::vector<unsigned char> homeSites(n, 0);
	for (int site : L.sites)
		homeSites[site] = 1;
	const std::vector<unsigned char> homeFields = dilate(t, homeSites, kHomeFields);
	const std::vector<int> reachNoise =
		periodicNoise(t.w, t.h, kFrayPeriod * 2, context.stream("central-quarry-field-reach"));
	context.telemetry.measure("central-quarry.fields.trimmed",
							  trimFieldsBeyondWater(map, t, homeFields, watered, kLeastFieldReach,
													kFieldReachSpread, reachNoise));
	const std::vector<int> fray =
		periodicNoise(t.w, t.h, kFrayPeriod, context.stream("central-quarry-fray"));
	context.telemetry.measure("central-quarry.fields.frayed",
							  frayFieldEdges(map, t, homeFields, kFrayDepth, fray));
	seedAlgae(map, context, t, "central-quarry-algae", o.algae, AlgaeBand::shallows(1, 8, 150).thriving(0.5));
	std::vector<unsigned char> kit(n, 0);
	for (int i = 0; i < n; ++i)
		kit[i] = map.isResource(t.remainderX(i), i / t.w);
	// Every colony's shortest way to the isle over land, deposits and all, widened by kTrailCorridor: no
	// kit is planted on it, so the trail cut later never has to go round a kit it may not clear (a
	// 512x256 roll's colony walked 86 steps to the isle over terrain 73 steps long).
	std::vector<unsigned char> corridor(n, 0);
	{
		const std::vector<std::vector<int>> workers = unitTilesByTeam(map, teams);
		for (int k = 0; k < teams; ++k)
		{
			if (workers[k].empty())
				continue;
			const std::vector<int> route = cheapestWalk(
				t, GridNeighbors::Eight, workers[k], L.island,
				[&](int, int to, int, int)
				{
					const int x = t.remainderX(to), y = to / t.w;
					if (!map.terrainPropertiesAt(x, y).walkable || map.getBuilding(x, y) != NOGBID)
						return -1;
					return 10 * 256 / std::max(1, int(map.terrainPropertiesAt(x, y).groundSpeedQ8)) +
						   (map.isResource(x, y) ? 1 : 0);
				});
			for (int i : route)
				for (int dy = -kTrailCorridor; dy <= kTrailCorridor; ++dy)
					for (int dx = -kTrailCorridor; dx <= kTrailCorridor; ++dx)
						corridor[t.at(t.remainderX(i) + dx, i / t.w + dy)] = 1;
		}
	}
	// Every kit's wheat faces the water nearest its site, so it regrows and no two homes are the same
	// stamp; a site with no water in reach takes the map's own facing (review round 3: every kit was
	// the same wheat triangle north of its swarm).
	const std::vector<unsigned char> pureWater = pureTiles(map, WATER);
	const double mapFacing = context.bounded("central-quarry-kit", 3600) / 3600.0 * 2 * kPi;
	for (int k = 0; k < teams; ++k)
	{
		const ShapePoint site{double(t.remainderX(L.sites[k])), double(L.sites[k] / t.w)};
		const int sx = t.remainderX(L.sites[k]), sy = L.sites[k] / t.w;
		int nearest = -1, nearestDistance = INT_MAX;
		for (int dy = -kKitWaterReach; dy <= kKitWaterReach; ++dy)
			for (int dx = -kKitWaterReach; dx <= kKitWaterReach; ++dx)
				if (pureWater[t.at(sx + dx, sy + dy)] && dx * dx + dy * dy < nearestDistance)
				{
					nearest = t.at(sx + dx, sy + dy);
					nearestDistance = dx * dx + dy * dy;
				}
		const double facing =
			nearest < 0 ? mapFacing
						: std::atan2(t.offsetY(sy, nearest / t.w), t.offsetX(sx, t.remainderX(nearest)));
		// plantOpenHomeKit lays the wheat a quarter turn clockwise of its axis.
		plantOpenHomeKit(map, t, context, site, facing + kPi / 2, kHomeRadius, kKitWheat, kKitWood, -1,
						 [&](int i)
						 {
							 return L.territory[i] == k && !reserved[i] && !nearBars[i] && !corridor[i] &&
									clearGround(map, t.remainderX(i), i / t.w);
						 });
	}

	// A kit crowded by the country's fields and woods can come up short: it is topped up on clear
	// ground near the site until kLeastWheatNearby + kWheatMargin wheat stands within kNearbyReach
	// (topUpWheatNearby, Homes.h).
	for (int k = 0; k < teams; ++k)
	{
		const WheatTopUp topped = topUpWheatNearby(
			map, t, L.sites[k], kNearbyReach - kSiteRoom, kLeastWheatNearby + kWheatMargin, kit,
			[&](int i) { return L.territory[i] == k && !reserved[i] && !corridor[i]; });
		if (!topped.needed)
			continue;
		context.telemetry.fallback("central-quarry.kit.topped-up", "A crowded kit was topped up", k);
		if (topped.clearedAmbient)
			context.telemetry.fallback("central-quarry.kit.cleared-for-top-up",
									   "A crowded kit cleared the country's wood to be topped up", k);
		context.telemetry.measure("central-quarry.kit.top-up-tiles", topped.tiles, k);
	}
	for (int i = 0; i < n; ++i)
		kit[i] = !kit[i] && map.isResource(t.remainderX(i), i / t.w);

	// The pit's garden, unscaled: a holder's foothold whatever the amounts say.
	context.stage = "central-quarry garden";
	{
		const auto [wheat, wood] =
			plantSealedGarden(map, t, context, L.garden, kGardenWheat, kGardenWood,
							  "central-quarry-garden-crops", "central-quarry-garden-split");
		context.telemetry.measure("central-quarry.garden.wheat", wheat);
		context.telemetry.measure("central-quarry.garden.wood", wood);
	}

	// The quarry: the only stone, on the faces the design kept grass for.
	context.stage = "central-quarry quarry";
	for (int i = 0; i < n; ++i)
		if (L.quarry[i])
			map.setResourceByIndex(t.remainderX(i), i / t.w, STONE, 1);
	context.telemetry.measure("central-quarry.quarry.tiles",
							  int(std::count(L.quarry.begin(), L.quarry.end(), 1)));

	// The routes between colonies and from every colony to the isle, then the crop guarantee, then
	// the routes again in case a top-up landed on a lane.
	context.stage = "central-quarry routes";
	const std::vector<int> lie =
		periodicNoise(t.w, t.h, kTrailNoisePeriod, context.stream("central-quarry-trails"));
	std::vector<unsigned char> quarryTiles(n, 0), protect(n, 0);
	// Nothing ever stands on a road, so with haul roads a trail only has to reach one.
	std::vector<unsigned char> trailhead = L.island;
	for (int i = 0; i < n; ++i)
		trailhead[i] = trailhead[i] || (o.haulRoads && L.roads[i] &&
										map.terrainPropertiesAt(t.remainderX(i), i / t.w).groundSpeedQ8 > 256);
	for (int i = 0; i < n; ++i)
	{
		quarryTiles[i] = map.getResource(t.remainderX(i), i / t.w).type == STONE;
		protect[i] = quarryTiles[i] || kit[i] || L.garden[i];
	}
	// Whether a flood from `from` over `open` reaches the island within `limit` steps.
	const auto reachesWithin = [&](const std::vector<unsigned char> &from,
								   const std::vector<unsigned char> &open, int limit)
	{
		const Flood flood = floodFrom(t, from, open, limit);
		for (int i : flood.visited)
			if (L.island[i])
				return true;
		return false;
	};
	const auto trails = [&]()
	{
		const std::vector<std::vector<int>> workers = unitTilesByTeam(map, teams);
		for (int k = 0; k < teams; ++k)
			if (!workers[k].empty() && !openTrail(map, t, workers[k], trailhead, protect, protect, &lie, 10, kRouteRadius) &&
				!openTrail(map, t, workers[k], trailhead, quarryTiles, protect, &lie, 10, kRouteRadius))
			{
				context.detail = "Colony " + std::to_string(k) + " has no walk to the isle.";
				return false;
			}
		// With haul roads the trail was only to the road, which nothing blocks.
		if (o.haulRoads)
			return true;
		// A natural trail that wandered too far round the woods is cut again straight, so every
		// colony's walk stays within the band the design balanced (512x512 with eight colonies: walks
		// differed by up to 37 steps with natural trails alone).
		const std::vector<unsigned char> open = walkableTiles(map);
		for (int k = 0; k < teams; ++k)
		{
			if (workers[k].empty())
				continue;
			// Only whether the walk is within the limit matters, so the flood stops at the limit.
			const int limit = L.distance + L.band + kSiteSlack / 2;
			if (!reachesWithin(tileMask(t, workers[k]), open, limit))
			{
				// First a trail with half the bend, then, if that still wanders, a straight one.
				context.telemetry.fallback("central-quarry.trails.recut",
										   "A natural trail wandered; cut again with less bend", k);
				if (!openTrail(map, t, workers[k], trailhead, protect, protect, &lie, 5, kRouteRadius))
					openTrail(map, t, workers[k], trailhead, quarryTiles, protect, &lie, 5, kRouteRadius);
				if (reachesWithin(tileMask(t, workers[k]), walkableTiles(map), limit))
					continue;
				context.telemetry.fallback("central-quarry.trails.straightened",
										   "A trail still wandered; cut straight", k);
				// Round the kit, which it may not clear, and through it only if nothing else reaches.
				if (!openTrail(map, t, workers[k], trailhead, protect, protect, nullptr, 0, kRouteRadius) &&
					!openTrail(map, t, workers[k], trailhead, quarryTiles, protect, nullptr, 0, kRouteRadius))
				{
					context.detail = "Colony " + std::to_string(k) + " has no walk to the isle.";
					return false;
				}
			}
		}
		return true;
	};
	if (!trails())
		return false;
	openColonyRoutes(map, context, t, kRouteCosts, kRouteRadius, &protect);
	secureStartingCrops(game, context, t);
	reopenCrampedStarts(game, context, amounts);
	openColonyRoutes(map, context, t, kRouteCosts, kRouteRadius, &protect);
	if (!trails())
		return false;
	// Where trails and routes cut through fields they leave one-tile strips of crop between two lanes
	// (review round 4, 128 maps); a crop tile open on two opposite sides goes, outside the kits.
	std::vector<unsigned char> keepCrops = protect;
	for (int i = 0; i < n; ++i)
		keepCrops[i] = keepCrops[i] || L.garden[i];
	const int slivers = removeCropSlivers(map, t, keepCrops);
	context.telemetry.measure("central-quarry.fields.slivers", slivers);
	if (context.telemetry.enabled())
	{
		const std::vector<std::vector<int>> workers = unitTilesByTeam(map, teams);
		const std::vector<unsigned char> open = walkableTiles(map);
		std::vector<unsigned char> ground(n, 0);
		for (int i = 0; i < n; ++i)
			ground[i] = map.terrainPropertiesAt(t.remainderX(i), i / t.w).walkable;
		for (int k = 0; k < teams; ++k)
		{
			const std::vector<int> walked = stepsFrom(t, tileMask(t, workers[k]), open);
			const std::vector<int> terrain = stepsFrom(t, tileMask(t, workers[k]), ground);
			int best = INT_MAX, bestTerrain = INT_MAX;
			for (int i = 0; i < n; ++i)
				if (L.island[i])
				{
					if (walked[i] >= 0)
						best = std::min(best, walked[i]);
					if (terrain[i] >= 0)
						bestTerrain = std::min(bestTerrain, terrain[i]);
				}
			context.telemetry.measure("central-quarry.isle.walk", best, k);
			context.telemetry.measure("central-quarry.haul", haulCost(map, t, workers[k], L.quarry), k);
			context.telemetry.measure("central-quarry.isle.terrain-walk", bestTerrain, k);
		}
	}
	return true;
}

// The lobby's check, from the request alone: running the whole design here tripled its cost (it runs
// again to generate and again to validate). Refusals that depend on the seed (no room for the
// colonies, a bar that misses) surface when the map is generated.
std::string validateRequest(const GenerationRequest &request)
{
	if (request.nbTeams < 2)
		return "Central Quarry needs at least two colonies.";
	if (!lakeSizeFor(request).fits)
		return "The lake does not fit this map; use a smaller lake or a bigger map.";
	return "";
}

// Checked on the finished world against the rebuilt design: the promises in the header comment.
std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	GenerationContext replay(context.request);
	const Layout L = design(context.request, replay);
	const GenerationMap &map = game.map;
	if (const std::string mismatch = designMismatch(L, map, "central quarry"); !mismatch.empty())
		return mismatch;
	const CentralQuarryOptions o(context.request);
	const Torus &t = L.t;
	const int n = t.size(), teams = context.request.nbTeams;
	const auto at = [&](int i)
	{ return "(" + std::to_string(t.remainderX(i)) + ", " + std::to_string(i / t.w) + ")"; };
	int stone = 0, gardenWheat = 0, gardenWood = 0;
	for (int i = 0; i < n; ++i)
	{
		const int type = map.getResource(t.remainderX(i), i / t.w).type;
		if ((type == STONE) != (L.quarry[i] != 0))
			return (type == STONE ? "Stone off the quarry at " : "The quarry has no stone at ") + at(i) + ".";
		stone += type == STONE;
		if ((type == WHEAT || type == WOOD) && L.island[i] && !L.garden[i])
			return "A crop at " + at(i) + " lies in the pit outside its garden.";
		gardenWheat += L.garden[i] && type == WHEAT;
		gardenWood += L.garden[i] && type == WOOD;
	}
	if (stone != o.quarrySize)
		return "The quarry has " + std::to_string(stone) + " tiles, not " + std::to_string(o.quarrySize) + ".";
	if (gardenWheat == 0 || gardenWood == 0)
		return "The pit's garden has " + std::to_string(gardenWheat) + " wheat and " + std::to_string(gardenWood) + " wood on " +
			   std::to_string(std::count(L.garden.begin(), L.garden.end(), 1)) + " tiles.";

	const ColonyWalk walk = walkFromFirstColony(map, teams, "the country", "");
	if (!walk.error.empty())
		return walk.error;

	// The wall holds. With the crossings shut nobody walks into the pit, and with the gates and the
	// slipway shut nobody swims in either; the slipway itself does let a swimmer in.
	std::vector<int> everyone;
	for (const std::vector<int> &tiles : walk.workers)
		everyone.insert(everyone.end(), tiles.begin(), tiles.end());
	const auto outside = [&](int i) { return !L.island[i]; };
	if (const int leak = leakWithShut(map, t, everyone, L.bars, false, outside); leak >= 0)
		return "The pit can be walked into without a crossing, at " + at(leak) + ".";
	for (int b = 0; b < std::clamp(o.sandBars, 1, 4); ++b)
	{
		std::vector<unsigned char> others(n, 0);
		for (int i = 0; i < n; ++i)
			others[i] = L.bars[i] && !(L.bars[i] >> b & 1);
		if (leakWithShut(map, t, everyone, others, false, outside) < 0)
			return "Crossing " + std::to_string(b + 1) + " does not lead into the pit.";
	}
	std::vector<unsigned char> openings(n, 0), crossingsShut(n, 0);
	for (int i = 0; i < n; ++i)
	{
		openings[i] = L.gates[i] || L.slipway[i];
		crossingsShut[i] = L.gates[i] || L.bars[i];
	}
	if (const int leak = leakWithShut(map, t, everyone, openings, true, outside); leak >= 0)
		return "The pit can be swum into past its wall, at " + at(leak) + ".";
	if (leakWithShut(map, t, everyone, crossingsShut, true, outside) < 0)
		return "The slipway lets no swimmer in.";
	for (int i = 0; i < n; ++i)
		if (map.vertexTerrainAt(t.remainderX(i), i / t.w) != L.terrain[i])
			return "The ground at " + at(i) + " is not as designed.";
	const std::vector<int> walked = stepsFrom(t, tileMask(t, everyone), walkableTiles(map));
	for (int i = 0; i < n; ++i)
		if (L.quarry[i] && !besideReached(t, walked, i))
			return "Nobody can stand beside the stone at " + at(i) + ".";
	double nearestHaul = 1e9, farthestHaul = 0;
	for (int k = 0; k < teams; ++k)
	{
		const double cost = haulCost(map, t, walk.workers[k], L.quarry);
		if (cost < 0)
			return "Colony " + std::to_string(k) + " cannot reach the stone.";
		nearestHaul = std::min(nearestHaul, cost);
		farthestHaul = std::max(farthestHaul, cost);
	}
	// Nobody starts hopelessly farther from the stone than another.
	if (farthestHaul > kGreatestHaulRatio * nearestHaul)
		return "The colonies' hauls range from " + std::to_string(int(nearestHaul)) + " to " +
			   std::to_string(int(farthestHaul)) + ".";

	// Every colony's walk to the isle: to the nearest open island tile its workers reach.
	const std::vector<unsigned char> open = walkableTiles(map);
	std::vector<int> targets;
	for (int k = 0; k < teams; ++k)
	{
		const std::vector<int> steps = stepsFrom(t, tileMask(t, walk.workers[k]), open);
		int best = -1;
		for (int i = 0; i < n; ++i)
			if (L.island[i] && steps[i] >= 0 && (best < 0 || steps[i] < steps[best]))
				best = i;
		if (best < 0)
			return "Colony " + std::to_string(k) + " cannot walk to the isle.";
		targets.push_back(best);
	}
	const WalkSpread spread = walkSpread(map, t, walk.workers, targets);
	if (spread.unreached >= 0)
		return "Colony " + std::to_string(spread.unreached) + " cannot walk to the isle.";
	// A road bends for the easiest ground, so with roads the haul above is what is balanced.
	if (!o.haulRoads && spread.longest - spread.shortest > 2 * L.band + kWalkSlack)
		return "The colonies' walks to the isle differ by " +
			   std::to_string(spread.longest - spread.shortest) + " steps.";

	// No colony starts a short swim from the isle, and no two colonies start on top of each other,
	// measured over the terrain alone from each colony's workers.
	std::vector<unsigned char> land(n, 0);
	for (int i = 0; i < n; ++i)
		land[i] = map.terrainPropertiesAt(t.remainderX(i), i / t.w).walkable;
	std::vector<unsigned char> amphibious(n, 0);
	for (int i = 0; i < n; ++i)
	{
		const TerrainProperties &p = map.terrainPropertiesAt(t.remainderX(i), i / t.w);
		amphibious[i] = p.walkable || p.swimmable;
	}
	const std::vector<int> swim = stepsFrom(t, L.island, amphibious);
	std::vector<int> firstWorkers;
	for (int k = 0; k < teams; ++k)
	{
		int nearest = INT_MAX;
		for (int i : walk.workers[k])
			nearest = std::min(nearest, swim[i]);
		if (nearest * 100 < L.distance * kLeastSwimPercent - kSiteSlack * 100)
			return "Colony " + std::to_string(k) + " starts " + std::to_string(nearest) +
				   " steps' swim from the isle.";
		firstWorkers.push_back(walk.workers[k].front());
	}
	for (int k = 0; k < teams; ++k)
	{
		const int wx = t.remainderX(firstWorkers[k]), wy = firstWorkers[k] / t.w;
		int wheat = 0;
		for (int dy = -kNearbyReach; dy <= kNearbyReach; ++dy)
			for (int dx = -kNearbyReach; dx <= kNearbyReach; ++dx)
				wheat += map.getResource(t.remainderX(t.at(wx + dx, wy + dy)), t.at(wx + dx, wy + dy) / t.w).type == WHEAT;
		if (wheat < kLeastWheatNearby)
			return "Colony " + std::to_string(k) + " has only " + std::to_string(wheat) +
				   " wheat tiles near its swarm.";
	}
	if (const int closest = closestWalk(t, firstWorkers, land); closest < kLeastSpacing - kSiteSlack)
		return "Two colonies start " + std::to_string(closest) + " steps apart.";
	return "";
}
} // namespace

CentralQuarryOptions::CentralQuarryOptions(const GenerationRequest &r)
	: lakeSize(r.option("lake-size")), islandSize(r.option("island-size")),
	  quarrySize(r.option("quarry-size")), sandBars(r.option("sand-bars")),
	  pit(r.option("quarry-design")), haulRoads(r.option("haul-roads") != 0),
	  woodland(r.option("woodland")), wheat(r.option("wheat-amount")), wood(r.option("wood-amount")),
	  algae(r.option("algae-amount")), fruit(r.option("fruit-amount"))
{
}

GeneratorDefinition centralQuarryDefinition()
{
	// The lake's radius in tiles, the island's as a percentage of the lake's; the quarry in tiles (the
	// only stone on the map, so there is no stone amount); the crossings to the island (their id is from
	// when they were sand bars); the share of the country under woodland.
	return {
		"central-quarry",
		56,
		"Central Quarry",
		6, // 6: about 25 algae tiles a colony
		false,
		{GeneratorControl{"lake-size", "Lake size", 22, 34, 2, 28, ControlGroup::Terrain}
			 .withSearchRange(24, 32),
		 GeneratorControl{"island-size", "Island size", 45, 75, 5, 60, ControlGroup::Terrain}
			 .withSearchRange(55, 70),
		 GeneratorControl{"quarry-size", "Quarry size", 4, 16, 1, 9, ControlGroup::Layout}
			 .withSearchRange(7, 12),
		 GeneratorControl{"sand-bars", "Crossings", 1, 4, 1, 2, ControlGroup::Terrain}
			 .withSearchRange(2, 4),
		 GeneratorControl::choice("quarry-design", "Quarry design",
								  {"Random", "Open pit", "Cutting", "Flooded pit"}, 0, ControlGroup::Layout)
			 .withSearchValues({0}),
		 GeneratorControl::toggle("haul-roads", "Paved roads", true, ControlGroup::Layout)
			 .withSearchValues({1}),
		 GeneratorControl{"woodland", "Woodland", 0, 80, 10, 40, ControlGroup::Terrain}
			 .withSearchRange(20, 60),
		 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
		 GeneratorControl::percentage("wood-amount", "Wood amount"),
		 GeneratorControl::percentage("algae-amount", "Algae amount"),
		 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
		generate,
		true,
		validateRequest,
		validateWorld,
		// Tagged by the #336 vocabulary: the isle in its lake is the contested centre (as Contested
		// commons' commons island); the streams read as rivers; woods are scenery here, not a
		// forest map (Old growth, Locust). Colonies are found by a walk-band search, not a
		// repeated module, so no fairness tag.
		{"terrain:natural", "style:wide-open", "water:moderate", "land:connected", "access:open",
		 "homes:open", "center:prize", "fruit:scattered", "vegetation:moderate",
		 "economy:rich-wood", "economy:scarce-stone", "layout:radial", "feature:lakes",
		 "feature:river", "feature:islands", "feature:mountains", "feature:cliffs",
		 "feature:forest", "feature:roads", "feature:causeways"}};
}
