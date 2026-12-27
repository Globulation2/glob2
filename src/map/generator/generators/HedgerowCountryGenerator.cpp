// SPDX-License-Identifier: GPL-3.0-or-later
#include "HedgerowCountryGenerator.h"
#include "Channels.h"
#include "Drawing.h"
#include "Farmland.h"
#include "FertilityField.h"
#include "GenerationContext.h"
#include "GenerationWorld.h"
#include "Geometry.h"
#include "GraphMaze.h"
#include "Growth.h"
#include "LatticeNoise.h"
#include "Morphology.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Rivers.h"
#include "Roads.h"
#include "Sketch.h"
#include "TerrainGroupTable.h"
#include "Tessellation.h"
#include "Topology.h"
#include "Walls.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <numeric>
using namespace MapGeneration;

// Hedgerow Country 2.0 (revision 10): a bocage. Warped fields are parted by permanent hedges
// (Hedge terrain: nothing walks through and no arrow passes), so the gates are the only ways
// through on foot and a tower covers only the field it stands in. A spanning network of gates
// carries fast lanes (Paths) from field to field; further gates are plain gaps. One brook wanders
// right round the map, crossed at boardwalk fords, and is the swimmers' way under the hedge lines.
//
// Every field is one landscape. Homes are farmsteads, all stamped from one design in one facing;
// each home's nearest free neighbours are dealt the same kinds, and the rest come from a shuffled
// deck: wheat fields on loam, copses, pastures, orchards, quarry crofts and pond meadows. Fields
// the brook runs through are water meadows.
//
// Until revision 9 the hedges were dry wood a worker could cut, the lanes and plot rings were
// sand, and every field was the same sand-ringed pond plot. The hedges themselves now contain each
// field's crops and trees, so nothing is capped in sand and the map lays no beach.
namespace
{
enum class Field : unsigned char
{
	Home,
	Wheat,   // loam under wheat
	Meadow,  // the brook runs through it: wheat on its banks
	Copse,   // trees round a small pond
	Pasture, // open grass, a hedge spur for cover
	Orchard, // fruit in rows
	Quarry,  // bare earth round an outcrop with stone at its foot
	Pond,    // a larger pond with wheat and wood on its shore
	Paddock, // a home's own water meadow, through the gate ahead of its farmstead
	Count
};
const char *const kFieldNames[] = {"home",    "wheat",  "meadow", "copse",
								   "pasture", "orchard", "quarry", "pond",
								   "paddock"};

// The farmstead's precinct: the square round a home field's centre, this many tiles each way, that
// every colony gets identically. Lanes stop at its edge and nothing else is drawn inside it.
constexpr int kPrecinct = 15;
// Centre-to-boundary clearance the warp keeps: the precinct, a lane round it and the hedge.
constexpr int kHomeClearance = 23;
// A field the brook takes this share of (in percent of its tiles) is a water meadow.
constexpr int kMeadowShare = 4;
// The deck's weights for the kinds dealt at random; wheat's by the control (Few, Normal, Many).
constexpr int kWheatWeights[] = {12, 26, 42};
constexpr int kCopseWeight = 20, kPastureWeight = 18, kOrchardWeight = 14, kQuarryWeight = 14,
			  kPondWeight = 16;
// What a field is worth as food to the homes round it, per tile, when the deal is balanced.
// Measured over four-AI games: what feeds a colony past its farmstead is ground a pond or the brook
// waters. A wheat field or a copse beside a home made no difference to it.
constexpr int kMeadowFood = 3, kPondFood = 3;
// The walk at which a field is worth half as much to a home (the worth falls with its cube, so
// the fields beside a home decide its share), and the most swaps a deal is given.
constexpr int kFoodReach = 40, kDealSwaps = 16;
// The kitchen garden: a block of wheat on plain grass beside the swarm, inside what a colony sees
// at the start, with open grass between the two for its first inn.
constexpr int kGardenWheat = 24;
// Home crops kept at 0% abundance, and what the amounts scale on top of them.
constexpr int kHomeWheat = 48, kHomeWood = 24, kHomeWheatExtra = 32, kHomeWoodExtra = 16;
constexpr int kHomeStone = 3, kCroftStone = 4;
// The farthest a swarm may be from its wheat bed, in walked tiles.
constexpr int kBedWalk = 16;
// The paddock's pond and the wheat round it.
constexpr int kPaddockWheat = 72;
// Rival homes are placed this many walked tiles apart where the country allows: a warrior that
// turns hungry more than about 88 tiles from food dies on the road, and homes farther apart than
// that fight a war of stragglers that no one wins.
constexpr int kRivalWalk = 85, kRivalNearest = 60;
// A rival within this walk is in striking range. Homes with two such rivals ended four-AI games
// with half the units of homes with one, so the count is kept equal before anything else.
constexpr int kRivalReach = 110, kUnevenRivals = 20000;
// A wheat field's ridge and furrow: loam strips this many vertices wide, parted by bare baulks.
constexpr int kRidge = 6, kBaulk = 4, kHeadland = 4, kStackyard = 5;

struct Plot
{
	std::vector<int> tiles;
	int resource = WHEAT;
	// Planted to `minimum` plus `extra` scaled by the amount; a `fill` plot is planted full.
	int minimum = 0, extra = 0;
	bool fill = false;
	// A dry plot is finite: it is planted whether or not anything will regrow there.
	bool dry = false;
	// A ridge's wheat also stands on the tiles where its loam meets the bare baulk.
	bool seam = false;
	int team = -1;
};
struct FruitSeed
{
	int x, y, kind;
};

struct Layout
{
	Torus t{1, 1};
	Tessellation g;
	std::vector<int> cell;
	// The terrain by mechanic, which every measurement reads, and the terrain the map is given.
	TerrainSketch terrain, paint;
	std::vector<unsigned char> hedge, lane, deck, knoll, trees;
	std::vector<Field> kind;
	std::vector<int> starts, access, homeOf;
	std::vector<ShapePoint> swarms, wells;
	std::vector<Plot> plots;
	std::vector<KitSeed> homeStone, croftStone;
	std::vector<FruitSeed> fruit;
	int facing = 0, farmstead = 0;
	Fertility::Field fertility;
	GenerationTelemetry telemetry;
	std::string failure;
	bool homesDidNotFit = false;
};

// The farmstead every colony on a map shares, one of these per map. All keep the same contract: a
// paved yard on a drive that runs out to the precinct's edge either side, open grass behind it for
// the swarm, water ahead, a loam wheat bed for at least kHomeWheat + kHomeWheatExtra tiles, a
// woodlot for kHomeWood + kHomeWoodExtra, and an outcrop for stone in the back corner.
enum FarmsteadDesign
{
	PondFront,   // a round pond ahead of the yard, the wheat bed on its left and the woodlot on its right
	LongGarden,  // a long wheat bed ahead of the yard, a ditch beyond it and the woodlot beyond that, a paved causeway through all three
	TwinPonds,   // a pond in each front corner, the wheat bed between them, woodlots along the sides
	Courtyard,   // a broad yard, the pond in one front corner, the wheat bed beside it, the woodlot beyond
	kFarmsteadDesigns
};
const char *const kFarmsteadNames[] = {"pond-front", "long-garden", "twin-ponds", "courtyard"};
// What stands at farmstead offset (a, b): y yard, p pond, k outcrop, w wheat bed, t woodlot, 0 grass.
char farmsteadAt(int design, int a, int b)
{
	const int side = std::abs(b);
	if ((a + 11) * (a + 11) + (b + 11) * (b + 11) <= 5)
		return 'k';
	if (std::abs(a) <= 1)
		return 'y';
	switch (design)
	{
	case PondFront:
		if (std::abs(a) <= 3 && side <= 5)
			return 'y';
		if ((a - 10) * (a - 10) + b * b <= 18)
			return 'p';
		if (a >= 4 && a <= 14 && b >= -14 && b <= -6)
			return 'w';
		if (a >= 4 && a <= 14 && b >= 6 && b <= 14)
			return 't';
		break;
	case LongGarden:
		// The bed lies on the yard's side of the water. Beyond the ditch it starved colonies: a
		// 27-tile walk round a full-width ditch whose ends the woodlots grew across.
		if ((std::abs(a) <= 3 && side <= 6) || (a >= 2 && a <= 15 && side <= 1))
			return 'y';
		if (a >= 10 && a <= 11 && side >= 3 && side <= 11)
			return 'p';
		if (a >= 5 && a <= 8 && side >= 3 && side <= 13)
			return 'w';
		if (a >= 13 && a <= 15 && side >= 3 && side <= 11)
			return 't';
		break;
	case TwinPonds:
		if (std::abs(a) <= 3 && side <= 5)
			return 'y';
		if ((a - 9) * (a - 9) + (side - 9) * (side - 9) <= 8)
			return 'p';
		if (a >= 4 && a <= 14 && side <= 4)
			return 'w';
		if (a >= 4 && a <= 14 && side >= 13 && side <= 14)
			return 't';
		break;
	default:
		if (std::abs(a) <= 4 && side <= 7)
			return 'y';
		if ((a - 10) * (a - 10) + (b + 9) * (b + 9) <= 12)
			return 'p';
		if (a >= 6 && a <= 14 && b >= -4 && b <= 7)
			return 'w';
		if (a >= 6 && a <= 14 && b >= 10 && b <= 14)
			return 't';
		break;
	}
	return 0;
}
// Where each design's water is, for the validator's pond check.
constexpr int kFarmsteadWell[kFarmsteadDesigns][2] = {{10, 0}, {10, 6}, {9, 9}, {10, -9}};

// A farmstead offset (a ahead of the yard, b to its right) as a map offset, by quarter turns.
std::pair<int, int> turned(int facing, int a, int b)
{
	switch (facing & 3)
	{
	case 0:
		return {a, b};
	case 1:
		return {-b, a};
	case 2:
		return {-a, -b};
	default:
		return {b, -a};
	}
}

// Farthest-point spreading over the candidate fields, from `first`.
std::vector<int> spreadHomes(const Tessellation &g, const std::vector<unsigned char> &candidate,
							 int first, int teams)
{
	std::vector<int> sites{first};
	while (int(sites.size()) < teams)
	{
		int best = -1;
		long long score = -1;
		for (int cell = 0; cell < g.cellCount(); ++cell)
		{
			if (!candidate[cell] || std::find(sites.begin(), sites.end(), cell) != sites.end())
				continue;
			long long distance = LLONG_MAX;
			for (int used : sites)
				distance = std::min(distance, g.distance2(cell, used));
			if (distance > score)
			{
				score = distance;
				best = cell;
			}
		}
		if (best < 0)
			return {};
		sites.push_back(best);
	}
	return sites;
}

// Score samples of actual traversable ground, not just field adjacency. Tied ground is divided
// equally; 27720 is divisible by every tie count from 1 to 12. The score is the product of the
// weakest/strongest sampled territory ratio and the nearest-rival walk ratio, then each alone,
// then the longer opening. The home search reads only the territory ratio, as its last term.
using HomeScore = std::array<int, 4>;
HomeScore scoreHomes(const std::vector<std::vector<int>> &distance, const std::vector<int> &origins,
					 const std::vector<int> &samples, const std::vector<int> &sites)
{
	constexpr int share = 27720;
	std::vector<int> ground(sites.size(), 0);
	for (int tile : samples)
	{
		int closest = INT_MAX, ties = 0;
		for (int site : sites)
			if (distance[site][tile] >= 0)
				closest = std::min(closest, distance[site][tile]);
		if (closest == INT_MAX)
			continue;
		for (int site : sites)
			ties += distance[site][tile] == closest;
		for (size_t k = 0; k < sites.size(); ++k)
			if (distance[sites[k]][tile] == closest)
				ground[k] += share / ties;
	}
	int nearestMin = INT_MAX, nearestMax = 0;
	for (int a : sites)
	{
		int nearest = INT_MAX;
		for (int b : sites)
			if (a != b && distance[a][origins[b]] >= 0)
				nearest = std::min(nearest, distance[a][origins[b]]);
		nearestMin = std::min(nearestMin, nearest);
		nearestMax = std::max(nearestMax, nearest);
	}
	if (nearestMin == INT_MAX)
		nearestMin = nearestMax = 0;
	const int least = *std::min_element(ground.begin(), ground.end());
	const int most = *std::max_element(ground.begin(), ground.end());
	const int territoryRatio = int(10000LL * least / std::max(1, most));
	const int contactRatio = int(10000LL * nearestMin / std::max(1, nearestMax));
	return {int(std::int64_t(territoryRatio) * contactRatio / 10000), territoryRatio, contactRatio,
			nearestMin};
}

Layout layout(const GenerationRequest &r, GenerationContext &c, bool withBrook)
{
	const HedgerowCountryOptions o(r);
	Layout L;
	L.t = {1 << r.wDec, 1 << r.hDec};
	const Torus &t = L.t;
	const int n = t.size(), teams = std::max(1, r.nbTeams);
	L.g = squareTessellation(t.w, t.h, o.fieldSize);
	Tessellation &g = L.g;
	if (g.columns < 2 || g.rows < 2 || teams > g.cellCount())
	{
		L.failure = "Use at least two fields along each axis and at most one colony per field; "
					"increase map size or reduce field size or colonies.";
		return L;
	}
	const int cells = g.cellCount();
	const std::vector<unsigned char> everyEdge(g.edges.size(), 1);
	warpCorners(g, warpLimit(g), everyEdge, 12, kHomeClearance, c, "hedgerow-warp");
	L.cell = labelTiles(g);
	if (L.cell.empty())
	{
		L.failure = "The fields could not be labelled.";
		return L;
	}
	const auto centreTile = [&](int cell) { return t.at(g.centreTileX(cell), g.centreTileY(cell)); };

	// Gates. A spanning tree joins every field and carries the lanes; the gateways control opens
	// that percentage of the other boundaries as plain field gates.
	std::vector<unsigned char> laned(g.edges.size(), 0), open;
	{
		const std::vector<unsigned char> blocked(cells, 0);
		carveSpanningTree(g, c, "hedgerow-lanes", blocked, laned);
		open = laned;
		std::vector<int> closed;
		for (int e = 0; e < int(g.edges.size()); ++e)
			if (!open[e])
				closed.push_back(e);
		c.shuffle(closed.begin(), closed.end(), "hedgerow-gateways");
		const size_t extra = std::min(closed.size(), (closed.size() * size_t(o.gateways) + 50) / 100);
		for (size_t k = 0; k < extra; ++k)
			open[closed[k]] = 1;
	}
	// Each boundary's gate stands at its middle; `gateAcross` is the unit normal a walk through it
	// follows.
	std::vector<ShapePoint> gateAt(g.edges.size()), gateAcross(g.edges.size());
	for (int e = 0; e < int(g.edges.size()); ++e)
	{
		const auto ends = g.edgeEnds(e, g.edges[e].cells[0]);
		const ShapePoint a = tilePoint(ends.first), b = tilePoint(ends.second);
		gateAt[e] = {std::floor((a.x + b.x) / 2), std::floor((a.y + b.y) / 2)};
		const double length = std::max(1e-9, std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)));
		gateAcross[e] = {-(b.y - a.y) / length, (b.x - a.x) / length};
	}

	// The brook: one bed right round the torus, the candidate that keeps farthest from the
	// fields' middles, so as many fields as possible can hold a farmstead.
	std::vector<unsigned char> water(n, 0);
	River brook;
	if (withBrook)
	{
		const bool vertical = c.bounded("hedgerow-brook", 2) == 1;
		RiverStyle style;
		style.halfWidth = 2.0;
		style.wander = 0.2;
		style.harmonics = 4;
		style.swell = 0.25;
		const int beds = 5;
		const double across = vertical ? t.w : t.h;
		long long bestCost = LLONG_MAX;
		for (int bed = 0; bed < beds; ++bed)
		{
			const River candidate = drawRiver(t, c, "hedgerow-brook", vertical,
											  across * (bed + 0.5) / beds, style);
			const std::vector<unsigned char> bedWater = riverWater(t, candidate);
			long long cost = 0;
			for (int cell = 0; cell < cells; ++cell)
			{
				bool touched = false;
				const int x = g.centreTileX(cell), y = g.centreTileY(cell);
				for (int dy = -kPrecinct - 2; dy <= kPrecinct + 2 && !touched; ++dy)
					for (int dx = -kPrecinct - 2; dx <= kPrecinct + 2 && !touched; ++dx)
						touched = bedWater[t.at(x + dx, y + dy)];
				cost += touched;
			}
			if (cost < bestCost)
			{
				bestCost = cost;
				brook = candidate;
				water = bedWater;
			}
		}
		L.telemetry.measure("hedgerow.brook.fields-crossed", bestCost);
	}

	// Hedges: every boundary, three vertices thick so the hedge draws as one mass, less the gates.
	// A gate is cut right across the hedge, however the boundary slants; a corner gate opens the
	// crossroads where four hedges meet. The hedges are cut once to place the homes and again when
	// the homes have opened and closed their own gates.
	// `gateway` is the ground kept clear round every gate, laned or not.
	std::vector<ShapePoint> cornerGates;
	std::vector<unsigned char> gateZone(n, 0), gateway;
	const auto cutHedges = [&]
	{
		L.hedge = rasterizeBoundaries(g, everyEdge, 1);
		std::vector<unsigned char> cut(n, 0), mouth(n, 0), every(n, 0);
		for (int e = 0; e < int(g.edges.size()); ++e)
			if (open[e])
			{
				// A laned gate is never narrower than its lane.
				const double radius = laned[e] ? std::max(o.gateWidth / 2.0, 2.0) : o.gateWidth / 2.0;
				const ShapePoint p = gateAt[e], across = gateAcross[e];
				strokePath(cut, t,
						   {{p.x - across.x * 3.5, p.y - across.y * 3.5, radius},
							{p.x + across.x * 3.5, p.y + across.y * 3.5, radius}});
				every[t.at(int(p.x), int(p.y))] = 1;
				if (laned[e])
					mouth[t.at(int(p.x), int(p.y))] = 1;
			}
		for (const ShapePoint &p : cornerGates)
		{
			const double radius = o.gateWidth / 2.0 + 2.5;
			strokePath(cut, t, {{p.x - 0.5, p.y, radius}, {p.x + 0.5, p.y, radius}});
			every[t.at(int(p.x), int(p.y))] = 1;
		}
		gateway = dilateRound(t, every, o.gateWidth / 2.0 + 3.0);
		gateZone = dilateRound(t, mouth, o.gateWidth / 2.0 + 6.0);
		for (int i = 0; i < n; ++i)
			if (cut[i] || water[i])
				L.hedge[i] = 0;
	};
	cutHedges();

	// The farmstead's design and facing, the same for every home; and the field ahead of each
	// field in that facing, which a home takes as its paddock.
	L.facing = int(c.bounded("hedgerow-farmstead", 4));
	L.farmstead = int(c.bounded("hedgerow-farmstead", kFarmsteadDesigns));
	L.telemetry.measure("hedgerow.farmstead.facing", L.facing);
	L.telemetry.choice("hedgerow.farmstead.design", kFarmsteadNames[L.farmstead]);
	std::vector<int> aheadEdge(cells, -1);
	{
		const auto [fx, fy] = turned(L.facing, 1, 0);
		for (int cell = 0; cell < cells; ++cell)
		{
			double best = -1e300;
			for (int edge : g.cells[cell].edges)
			{
				const double dx = t.offsetX(g.centreTileX(cell), int(gateAt[edge].x)),
							 dy = t.offsetY(g.centreTileY(cell), int(gateAt[edge].y));
				const double along = dx * fx + dy * fy;
				if (along > best && g.other(edge, cell) != cell)
				{
					best = along;
					aheadEdge[cell] = edge;
				}
			}
		}
	}
	// A small country has no fields to spare for paddocks.
	const bool paddocks = cells >= 3 * teams;
	if (!paddocks)
		L.telemetry.fallback("hedgerow.paddocks.dropped",
							 "Too few fields for every home to have a paddock.");

	// Which fields can hold a farmstead: the precinct clear of the brook, and the paddock ahead of
	// it clear of the brook too, so that no home's paddock is richer than another's.
	std::vector<int> waterTiles(cells, 0), cellTiles(cells, 0);
	for (int i = 0; i < n; ++i)
	{
		++cellTiles[L.cell[i]];
		waterTiles[L.cell[i]] += water[i];
	}
	std::vector<unsigned char> brookField(cells, 0);
	for (int cell = 0; cell < cells; ++cell)
		brookField[cell] = waterTiles[cell] * 100 >= cellTiles[cell] * kMeadowShare;
	std::vector<unsigned char> homeable(cells, 1);
	for (int cell = 0; cell < cells; ++cell)
	{
		const int x = g.centreTileX(cell), y = g.centreTileY(cell);
		for (int dy = -kPrecinct - 2; dy <= kPrecinct + 2 && homeable[cell]; ++dy)
			for (int dx = -kPrecinct - 2; dx <= kPrecinct + 2 && homeable[cell]; ++dx)
				if (water[t.at(x + dx, y + dy)] || L.hedge[t.at(x + dx, y + dy)])
					homeable[cell] = 0;
		if (paddocks && (aheadEdge[cell] < 0 || waterTiles[g.other(aheadEdge[cell], cell)] > 0))
			homeable[cell] = 0;
	}
	const int homeableCount = int(std::count(homeable.begin(), homeable.end(), 1));
	L.telemetry.measure("hedgerow.fields", cells);
	L.telemetry.measure("hedgerow.fields.homeable", homeableCount);
	if (homeableCount < teams)
	{
		L.homesDidNotFit = true;
		L.failure = "Too few fields can hold a farmstead; increase map size or reduce colonies.";
		return L;
	}

	// The walk from field to field when every gate on the way is open: across a boundary, or
	// through the crossroads where four fields meet. Rival homes are placed by it, and the gates
	// along it are then opened.
	struct Step
	{
		int cell, edge, corner;
	};
	std::vector<std::vector<Step>> steps(cells);
	std::vector<std::vector<int>> walk(cells, std::vector<int>(cells, INT_MAX / 4));
	std::vector<std::vector<Step>> first(cells, std::vector<Step>(cells, Step{-1, -1, -1}));
	{
		const auto pitch = [&](int a, int b)
		{
			return int(std::lround(std::hypot(t.offsetX(g.centreTileX(a), g.centreTileX(b)),
											  t.offsetY(g.centreTileY(a), g.centreTileY(b)))));
		};
		const auto joined = [&](int a, int b)
		{
			for (const Step &step : steps[a])
				if (step.cell == b)
					return true;
			return false;
		};
		for (int e = 0; e < int(g.edges.size()); ++e)
		{
			const int a = g.edges[e].cells[0], b = g.edges[e].cells[1];
			if (a == b || joined(a, b))
				continue;
			steps[a].push_back({b, e, -1});
			steps[b].push_back({a, e, -1});
		}
		std::vector<std::vector<int>> cornerCells(g.corners.size());
		for (int cell = 0; cell < cells; ++cell)
			for (int corner : g.cells[cell].corners)
				cornerCells[corner].push_back(cell);
		for (int corner = 0; corner < int(cornerCells.size()); ++corner)
			for (int a : cornerCells[corner])
				for (int b : cornerCells[corner])
					if (a != b && !joined(a, b))
						steps[a].push_back({b, -1, corner});
		for (int a = 0; a < cells; ++a)
		{
			walk[a][a] = 0;
			for (const Step &step : steps[a])
				if (const int d = pitch(a, step.cell); d < walk[a][step.cell])
				{
					walk[a][step.cell] = d;
					first[a][step.cell] = step;
				}
		}
		for (int via = 0; via < cells; ++via)
			for (int a = 0; a < cells; ++a)
				for (int b = 0; b < cells; ++b)
					if (walk[a][via] + walk[via][b] < walk[a][b])
					{
						walk[a][b] = walk[a][via] + walk[via][b];
						first[a][b] = first[a][via];
					}
	}

	// Homes. Arrangements are proposed two ways: farthest-point spreading from each field, and
	// clusters grown at random so that each new home stands about a rival's walk from one already
	// placed. The arrangement kept puts every home's nearest rival nearest that walk, gives every
	// home the same number of brook meadows through its laned gates, the same number of near
	// rivals, and the most even walking territory. Then the sites are dealt.
	{
		std::vector<int> firsts;
		for (int cell = 0; cell < cells; ++cell)
			if (homeable[cell])
				firsts.push_back(cell);
		const auto fits = [&](const std::vector<int> &sites)
		{
			if (int(sites.size()) != teams)
				return false;
			for (size_t a = 0; a < sites.size(); ++a)
				for (size_t b = 0; b < sites.size(); ++b)
				{
					if (a == b)
						continue;
					if (walk[sites[a]][sites[b]] < kRivalNearest)
						return false;
					if (!paddocks)
						continue;
					const int paddock = g.other(aheadEdge[sites[a]], sites[a]);
					if (paddock == sites[b] ||
						(a < b && paddock == g.other(aheadEdge[sites[b]], sites[b])))
						return false;
				}
			return true;
		};
		const auto meadowGates = [&](int home)
		{
			int count = 0;
			for (int edge : g.cells[home].edges)
				count += laned[edge] && brookField[g.other(edge, home)];
			return count;
		};
		TerrainSketch skeleton(n, GRASS);
		for (int i = 0; i < n; ++i)
			if (L.hedge[i])
				skeleton[i] = HEDGE;
		const std::vector<unsigned char> walkable = walkableTiles(skeleton, t);
		std::vector<int> samples, origins(cells, 0);
		for (int y = 2; y < t.h; y += 4)
			for (int x = 2; x < t.w; x += 4)
				if (walkable[t.at(x, y)])
					samples.push_back(t.at(x, y));
		std::vector<std::vector<int>> distance(cells);
		for (int cell = 0; cell < cells; ++cell)
		{
			origins[cell] = centreTile(cell);
			if (homeable[cell])
				distance[cell] = stepsFrom(t, tileMask(t, {origins[cell]}), walkable);
		}
		// Lower is better. The plan is everything but the sampled territory, which costs a flood
		// sum to read.
		const auto plan = [&](const std::vector<int> &sites)
		{
			if (teams == 1)
				return 0;
			int offTarget = 0, meadowMin = INT_MAX, meadowMax = 0, nearMin = INT_MAX, nearMax = 0;
			int walkMin = INT_MAX, walkMax = 0;
			for (int a : sites)
			{
				int nearest = INT_MAX, near = 0;
				for (int b : sites)
					if (a != b)
						nearest = std::min(nearest, walk[a][b]);
				for (int b : sites)
					near += a != b && walk[a][b] <= kRivalReach;
				offTarget += std::abs(nearest - kRivalWalk);
				walkMin = std::min(walkMin, nearest);
				walkMax = std::max(walkMax, nearest);
				const int meadows = meadowGates(a);
				meadowMin = std::min(meadowMin, meadows);
				meadowMax = std::max(meadowMax, meadows);
				nearMin = std::min(nearMin, near);
				nearMax = std::max(nearMax, near);
			}
			// A home hemmed in by other homes, their paddocks and the brook has no field to take.
			std::vector<unsigned char> spoken(cells, 0);
			for (int a : sites)
			{
				spoken[a] = 1;
				if (paddocks)
					spoken[g.other(aheadEdge[a], a)] = 1;
			}
			int hemmed = 0;
			for (int a : sites)
			{
				int free = 0;
				for (const Step &step : steps[a])
					free += step.edge >= 0 && !spoken[step.cell] && !brookField[step.cell];
				hemmed += std::max(0, 2 - free);
			}
			return hemmed * 6000 + offTarget * 100 / teams + (walkMax - walkMin) * 60 +
				   (meadowMax - meadowMin) * 4000 + (nearMax - nearMin) * kUnevenRivals;
		};
		const auto cost = [&](const std::vector<int> &sites)
		{
			return teams == 1 ? 0
							  : plan(sites) +
									(10000 - scoreHomes(distance, origins, samples, sites)[1]) / 4;
		};
		std::vector<std::vector<int>> candidates;
		for (int candidateFirst : firsts)
			candidates.push_back(spreadHomes(g, homeable, candidateFirst, teams));
		const int clusters = teams == 1 ? 0 : 320;
		for (int round = 0; round < clusters; ++round)
		{
			// Every other cluster takes any field within a rival's reach, not only the nearest to
			// the target walk: the tight ones grow as chains, whose middle homes have two rivals
			// in reach and whose ends have one.
			const bool loose = round % 2 == 1;
			std::vector<int> sites{firsts[c.bounded("hedgerow-homes", std::uint32_t(firsts.size()))]};
			while (int(sites.size()) < teams)
			{
				// The fields whose nearest placed home is closest to a rival's walk away.
				std::vector<int> next;
				int best = INT_MAX;
				for (int cell : firsts)
				{
					int nearest = INT_MAX;
					for (int site : sites)
						nearest = std::min(nearest, walk[cell][site]);
					if (nearest < kRivalNearest)
						continue;
					const int off = loose ? (nearest > kRivalReach) : std::abs(nearest - kRivalWalk) / 8;
					if (off < best)
					{
						best = off;
						next.clear();
					}
					if (off == best)
						next.push_back(cell);
				}
				if (next.empty())
					break;
				sites.push_back(next[c.bounded("hedgerow-homes", std::uint32_t(next.size()))]);
			}
			candidates.push_back(std::move(sites));
		}
		// Each arrangement that fits is improved a home at a time: the move to another field that
		// most lowers the plan, until none does. Greedy clusters alone left chains.
		for (std::vector<int> &candidate : candidates)
		{
			if (teams == 1 || !fits(candidate))
				continue;
			int current = plan(candidate);
			for (int pass = 0; pass < 2 * teams; ++pass)
			{
				int bestMove = current, bestSlot = -1, bestCell = -1;
				for (int slot = 0; slot < teams; ++slot)
				{
					const int was = candidate[slot];
					for (int cell : firsts)
					{
						if (std::find(candidate.begin(), candidate.end(), cell) != candidate.end())
							continue;
						candidate[slot] = cell;
						if (fits(candidate))
							if (const int moved = plan(candidate); moved < bestMove)
							{
								bestMove = moved;
								bestSlot = slot;
								bestCell = cell;
							}
					}
					candidate[slot] = was;
				}
				if (bestSlot < 0)
					break;
				candidate[bestSlot] = bestCell;
				current = bestMove;
			}
		}
		int bestCost = INT_MAX;
		for (const std::vector<int> &candidate : candidates)
		{
			if (!fits(candidate))
				continue;
			const int candidateCost = cost(candidate);
			if (candidateCost < bestCost)
			{
				bestCost = candidateCost;
				L.starts = candidate;
			}
		}
		if (L.starts.empty())
		{
			// Nothing kept every rule (a crowded country): spread the homes as far as they go.
			L.starts = spreadHomes(g, homeable, firsts[0], teams);
			L.telemetry.fallback("hedgerow.homes.crowded",
								 "No arrangement kept the homes apart with a paddock each.");
			if (L.starts.empty())
			{
				L.homesDidNotFit = true;
				L.failure = "Too few fields can hold a farmstead; increase map size or reduce colonies.";
				return L;
			}
		}
		int nearestMin = INT_MAX, nearestMax = 0, reachMin = INT_MAX, reachMax = 0;
		for (int a : L.starts)
		{
			int nearest = INT_MAX, reach = 0;
			for (int b : L.starts)
				if (a != b)
				{
					nearest = std::min(nearest, walk[a][b]);
					reach += walk[a][b] <= kRivalReach;
				}
			reachMin = std::min(reachMin, reach);
			reachMax = std::max(reachMax, reach);
			if (teams > 1)
			{
				nearestMin = std::min(nearestMin, nearest);
				nearestMax = std::max(nearestMax, nearest);
			}
		}
		if (teams > 1)
		{
			const HomeScore score = scoreHomes(distance, origins, samples, L.starts);
			L.telemetry.measure("hedgerow.homes.rival-walk.least", nearestMin);
			L.telemetry.measure("hedgerow.homes.rival-walk.most", nearestMax);
			L.telemetry.measure("hedgerow.homes.rivals-in-reach.least", reachMin);
			L.telemetry.measure("hedgerow.homes.rivals-in-reach.most", reachMax);
			L.telemetry.measure("hedgerow.homes.selected-sampled-territory-ratio", score[1] / 10000.0);
		}
		dealStarts(c, L.starts);
	}
	L.kind.assign(cells, Field::Count);
	L.homeOf.assign(n, -1);
	std::vector<int> teamOf(cells, -1);
	for (int k = 0; k < teams; ++k)
	{
		L.kind[L.starts[k]] = Field::Home;
		teamOf[L.starts[k]] = k;
	}
	// The kinds the homes decide. Fields the brook runs through are water meadows. Each home takes
	// the field ahead of its farmstead as its paddock, through a laned gate. Any plain gate from a
	// home straight into a brook meadow is shut: a meadow through the gate was worth two fifths of
	// a colony, and the brook cannot be shared out evenly. The gates on the way to each home's
	// nearest rivals are opened. Then every home takes the same kinds beside it, slot by slot,
	// from its free neighbours, opening a gate to one where it has none.
	for (int cell = 0; cell < cells; ++cell)
		if (L.kind[cell] == Field::Count && brookField[cell])
			L.kind[cell] = Field::Meadow;
	{
		int paddockCount = 0;
		if (paddocks)
			for (int k = 0; k < teams; ++k)
			{
				const int edge = aheadEdge[L.starts[k]], paddock = g.other(edge, L.starts[k]);
				if (L.kind[paddock] != Field::Count)
					continue;
				L.kind[paddock] = Field::Paddock;
				open[edge] = laned[edge] = 1;
				++paddockCount;
			}
		L.telemetry.measure("hedgerow.paddocks", paddockCount);
		int shut = 0;
		for (int k = 0; k < teams; ++k)
			for (int edge : g.cells[L.starts[k]].edges)
				if (open[edge] && !laned[edge] && L.kind[g.other(edge, L.starts[k])] == Field::Meadow)
				{
					open[edge] = 0;
					++shut;
				}
		L.telemetry.measure("hedgerow.gateways.shut-on-meadows", shut);
		std::vector<unsigned char> crossroads(g.corners.size(), 0);
		for (int a : L.starts)
		{
			int nearest = INT_MAX;
			for (int b : L.starts)
				if (a != b)
					nearest = std::min(nearest, walk[a][b]);
			for (int b : L.starts)
			{
				if (a == b || walk[a][b] > nearest + nearest / 20)
					continue;
				for (int at = a; at != b;)
				{
					const Step step = first[at][b];
					if (step.cell < 0)
						break;
					if (step.edge >= 0)
						open[step.edge] = 1;
					else
						crossroads[step.corner] = 1;
					at = step.cell;
				}
			}
		}
		for (int corner = 0; corner < int(crossroads.size()); ++corner)
			if (crossroads[corner])
				cornerGates.push_back(tilePoint(g.corners[corner]));
		L.telemetry.measure("hedgerow.gateways.crossroads", cornerGates.size());

		const Field slots[] = {Field::Wheat, Field::Copse, Field::Pasture};
		int filled = 0;
		for (const Field slot : slots)
		{
			std::vector<int> taken, opened;
			bool every = true;
			for (int k = 0; k < teams && every; ++k)
			{
				const int home = L.starts[k];
				int best = -1, bestRank = INT_MAX, bestEdge = -1;
				for (int edge : g.cells[home].edges)
				{
					const int next = g.other(edge, home);
					if (L.kind[next] != Field::Count)
						continue;
					const int rank = (laned[edge] ? 0 : open[edge] ? 1 : 2) * cells + next;
					if (rank < bestRank)
					{
						bestRank = rank;
						best = next;
						bestEdge = edge;
					}
				}
				if (best < 0)
				{
					every = false;
					break;
				}
				L.kind[best] = slot;
				taken.push_back(best);
				if (!open[bestEdge])
				{
					open[bestEdge] = 1;
					opened.push_back(bestEdge);
				}
			}
			if (!every)
			{
				for (int cell : taken)
					L.kind[cell] = Field::Count;
				for (int edge : opened)
					open[edge] = 0;
				break;
			}
			++filled;
		}
		L.telemetry.measure("hedgerow.homes.neighbour-kinds", filled);
	}
	cutHedges();
	// The precinct of each home, and each vertex's farmstead offset inside it.
	std::vector<unsigned char> precinct(n, 0);
	for (int k = 0; k < teams; ++k)
	{
		const int x = g.centreTileX(L.starts[k]), y = g.centreTileY(L.starts[k]);
		for (int dy = -kPrecinct; dy <= kPrecinct; ++dy)
			for (int dx = -kPrecinct; dx <= kPrecinct; ++dx)
			{
				precinct[t.at(x + dx, y + dy)] = 1;
				L.homeOf[t.at(x + dx, y + dy)] = k;
			}
	}

	// Lanes: from each laned gate into both its fields, by the cheapest walk over a broad noise so
	// no lane is a ruler line, to the field's middle; in a home field to the end of the farmstead's
	// drive at the precinct's edge. A lane already laid is cheap to follow, so lanes join.
	std::vector<unsigned char> hedgeTile(n, 0);
	for (int i = 0; i < n; ++i)
	{
		const int x = t.remainderX(i), y = i / t.w;
		hedgeTile[i] = L.hedge[i] || L.hedge[t.at(x + 1, y)] || L.hedge[t.at(x, y + 1)] ||
					   L.hedge[t.at(x + 1, y + 1)];
	}
	const std::vector<unsigned char> hedgeVerge = dilate(t, hedgeTile, 1);
	const std::vector<unsigned char> wet = dilate(t, water, 1);
	const std::vector<int> wander = periodicNoise(t.w, t.h, 16, c.stream("hedgerow-lane-noise"));
	std::vector<unsigned char> laneTiles(n, 0);
	std::vector<int> lanedGates(cells, 0);
	for (int e = 0; e < int(g.edges.size()); ++e)
		if (laned[e])
			for (int cell : g.edges[e].cells)
				++lanedGates[cell];
	int lanes = 0;
	for (int e = 0; e < int(g.edges.size()); ++e)
	{
		if (!laned[e])
			continue;
		const int from = t.at(int(std::lround(gateAt[e].x)), int(std::lround(gateAt[e].y)));
		for (int cell : g.edges[e].cells)
		{
			// A field at the end of the network has a gate and no lane: a lane to its middle would
			// be a cul-de-sac.
			if (L.kind[cell] != Field::Home && lanedGates[cell] < 2)
				continue;
			std::vector<unsigned char> goal(n, 0);
			const int x = g.centreTileX(cell), y = g.centreTileY(cell);
			if (L.kind[cell] == Field::Home)
				for (int side : {-1, 1})
				{
					const auto [dx, dy] = turned(L.facing, 0, side * (kPrecinct + 1));
					goal[t.at(x + dx, y + dy)] = 1;
				}
			else
				goal[t.at(x, y)] = 1;
			const auto passable = [&](int i)
			{
				if (hedgeTile[i] || precinct[i])
					return false;
				return gateZone[i] || (L.cell[i] == cell && !hedgeVerge[i]) || goal[i];
			};
			const std::vector<int> route = cheapestWalk(
				t, GridNeighbors::Eight, {from}, goal,
				[&](int, int to, int dx, int dy)
				{
					if (!passable(to))
						return -1;
					const int length = dx && dy ? 14 : 10;
					if (laneTiles[to])
						return length / 2;
					return length + wander[to] * 16 / 65536 + (wet[to] ? 160 : 0);
				});
			if (route.empty())
			{
				L.failure = "A lane could not reach its field from the gate at " +
							std::to_string(t.remainderX(from)) + "," + std::to_string(from / t.w) + ".";
				return L;
			}
			// The walk is a staircase of king's moves; average it into a line that bends.
			std::vector<ShapePoint> line;
			for (int i : route)
			{
				const int x = t.remainderX(i), y = i / t.w;
				if (line.empty())
					line.push_back({double(x), double(y)});
				else
					line.push_back({line.back().x + t.offsetX(int(std::lround(line.back().x)), x),
									line.back().y + t.offsetY(int(std::lround(line.back().y)), y)});
			}
			for (int pass = 0; pass < 2; ++pass)
			{
				std::vector<ShapePoint> smooth = line;
				for (int k = 1; k + 1 < int(line.size()); ++k)
				{
					const int reach = std::min({4, k, int(line.size()) - 1 - k});
					double sumX = 0, sumY = 0;
					for (int j = k - reach; j <= k + reach; ++j)
					{
						sumX += line[j].x;
						sumY += line[j].y;
					}
					smooth[k] = {sumX / (2 * reach + 1), sumY / (2 * reach + 1)};
				}
				line = std::move(smooth);
			}
			std::vector<StrokePoint> stroke;
			for (const ShapePoint &point : line)
				stroke.push_back({point.x + 0.5, point.y + 0.5, 1.0});
			std::vector<unsigned char> drawn(n, 0);
			strokePath(drawn, t, stroke);
			for (int j = 0; j < n; ++j)
				if (drawn[j] && !hedgeTile[j] && !precinct[j])
					laneTiles[j] = 1;
			++lanes;
		}
	}
	L.lane = tileCorners(t, laneTiles);
	L.deck.assign(n, 0);
	for (int i = 0; i < n; ++i)
	{
		L.lane[i] = L.lane[i] && !L.hedge[i];
		L.deck[i] = L.lane[i] && water[i];
	}
	L.telemetry.measure("hedgerow.lanes", lanes);

	// The mechanics so far.
	L.terrain.assign(n, GRASS);
	const auto sketchSkeleton = [&]
	{
		for (int i = 0; i < n; ++i)
			L.terrain[i] = L.deck[i] ? BOARDWALK
						   : water[i] ? WATER
						   : L.hedge[i] ? HEDGE
						   : L.lane[i] ? TRAIL
									   : GRASS;
	};
	sketchSkeleton();

	// Fords: wherever a lane crosses the brook it is decked. Then as many more as rejoin whatever
	// ground the brook still parts, and the control's extra crossings spread along the bed.
	int fords = 0;
	if (withBrook)
	{
		const std::vector<unsigned char> walkable = walkableTiles(L.terrain, t);
		const std::vector<int> components =
			connectedRegions(walkable, t.w, t.h, true, GridNeighbors::Eight);
		const int count = components.empty()
							  ? 0
							  : *std::max_element(components.begin(), components.end()) + 1;
		const std::vector<RiverFord> sites = fordSites(t, brook, walkable, components, 3.0, 5);
		const FordConnections rejoin = fordsToRejoin(sites, count);
		const std::vector<int> chosen =
			sites.empty() ? std::vector<int>{}
						  : fordsSpreadAlong(sites, rejoin.sites, int(rejoin.sites.size()) + o.fords,
											 int(brook.line.size()));
		for (int s : chosen)
		{
			const int index = sites[s].index;
			const ShapePoint p = brook.line[index];
			const ShapePoint tangent = ChannelDetail::tangentAt(t, brook.line, index, true);
			const double reach = brook.radius[index] + 2.5;
			std::vector<unsigned char> span(n, 0);
			strokePath(span, t,
					   {{p.x - tangent.y * reach, p.y + tangent.x * reach, 1.5},
						{p.x + tangent.y * reach, p.y - tangent.x * reach, 1.5}});
			for (int i = 0; i < n; ++i)
				if (span[i] && !L.hedge[i] && !precinct[i])
				{
					if (water[i])
						L.deck[i] = 1;
					L.lane[i] = 1;
				}
			++fords;
		}
		sketchSkeleton();
	}
	L.telemetry.measure("hedgerow.fords", fords);

	// The ground every field's deposits must stand on: what walks from the first home.
	std::vector<unsigned char> reached(n, 0);
	{
		const std::vector<unsigned char> walkable = walkableTiles(L.terrain, t);
		const std::vector<int> steps =
			stepsFrom(t, tileMask(t, {centreTile(L.starts[0])}), walkable);
		L.access.assign(cells, -1);
		for (int i = 0; i < n; ++i)
			reached[i] = steps[i] >= 0;
		// A field is reached when one of its gates is: the gateway is kept clear of every deposit.
		for (int e = 0; e < int(g.edges.size()); ++e)
		{
			const int i = t.at(int(gateAt[e].x), int(gateAt[e].y));
			if (open[e] && reached[i])
				for (int cell : g.edges[e].cells)
					if (L.access[cell] < 0)
						L.access[cell] = i;
		}
		for (int cell = 0; cell < cells; ++cell)
			if (L.access[cell] < 0)
			{
				L.failure = "A field cannot be walked to.";
				return L;
			}
	}

	// How far each home walks to each field: to its nearest open gate. The deal below is balanced
	// on it.
	std::vector<std::vector<int>> fieldWalk(teams, std::vector<int>(cells, -1));
	{
		const std::vector<unsigned char> walkable = walkableTiles(L.terrain, t);
		for (int k = 0; k < teams; ++k)
		{
			const std::vector<int> steps =
				stepsFrom(t, tileMask(t, {centreTile(L.starts[k])}), walkable);
			for (int e = 0; e < int(g.edges.size()); ++e)
			{
				const int d = steps[t.at(int(gateAt[e].x), int(gateAt[e].y))];
				if (!open[e] || d < 0)
					continue;
				for (int cell : g.edges[e].cells)
					if (fieldWalk[k][cell] < 0 || d < fieldWalk[k][cell])
						fieldWalk[k][cell] = d;
			}
		}
	}
	// A home's share of the country's food: every food field's worth, falling off with the walk to
	// it. The deal is judged by the poorest home's share against the richest's.
	const auto foodBalance = [&](const std::vector<Field> &kind)
	{
		double least = 1e300, most = 0;
		for (int k = 0; k < teams; ++k)
		{
			double food = 0;
			for (int cell = 0; cell < cells; ++cell)
			{
				const int worth = kind[cell] == Field::Meadow ? kMeadowFood
								  : kind[cell] == Field::Pond || kind[cell] == Field::Paddock ? kPondFood
								  : 0;
				const int d = fieldWalk[k][cell];
				if (worth == 0 || d < 0)
					continue;
				const double far = d / double(kFoodReach);
				food += worth * double(cellTiles[cell]) / (1.0 + far * far * far);
			}
			least = std::min(least, food);
			most = std::max(most, food);
		}
		return most > 0 ? least / most : 1.0;
	};

	// The rest of the kinds are dealt from a shuffled deck.
	{
		std::vector<int> remaining;
		for (int cell = 0; cell < cells; ++cell)
			if (L.kind[cell] == Field::Count)
				remaining.push_back(cell);
		const Field suits[] = {Field::Wheat,   Field::Copse,  Field::Pasture,
							   Field::Orchard, Field::Quarry, Field::Pond};
		const int weights[] = {kWheatWeights[std::clamp(o.wheatFields, 0, 2)], kCopseWeight,
							   kPastureWeight, kOrchardWeight, kQuarryWeight, kPondWeight};
		const int total = int(remaining.size());
		const int weightSum = std::accumulate(std::begin(weights), std::end(weights), 0);
		std::vector<Field> deck;
		// Largest remainders, so a small country still gets its rarer fields.
		std::vector<int> cards(6, 0);
		int dealt = 0;
		for (int s = 0; s < 6; ++s)
			dealt += cards[s] = total * weights[s] / weightSum;
		while (dealt < total)
		{
			int best = 0;
			long long bestShort = LLONG_MIN;
			for (int s = 0; s < 6; ++s)
			{
				const long long shortBy =
					(long long)total * weights[s] - (long long)cards[s] * weightSum;
				if (shortBy > bestShort)
				{
					bestShort = shortBy;
					best = s;
				}
			}
			++cards[best];
			++dealt;
		}
		for (int s = 0; s < 6; ++s)
			deck.insert(deck.end(), cards[s], suits[s]);
		c.shuffle(deck.begin(), deck.end(), "hedgerow-deck");
		for (int k = 0; k < total; ++k)
			L.kind[remaining[k]] = deck[k];
		// Balance the deal: swap the pair of dealt fields that most evens the homes' food, until
		// no swap helps. The shuffle still decides the country; the swaps only move its food
		// fields so that no home is left with all of them or none.
		double balance = foodBalance(L.kind);
		L.telemetry.measure("hedgerow.deal.food-balance.shuffled", balance);
		int swaps = 0;
		for (; swaps < kDealSwaps; ++swaps)
		{
			int bestA = -1, bestB = -1;
			double best = balance + 1e-9;
			for (int a = 0; a < total; ++a)
				for (int b = a + 1; b < total; ++b)
				{
					if (L.kind[remaining[a]] == L.kind[remaining[b]])
						continue;
					std::swap(L.kind[remaining[a]], L.kind[remaining[b]]);
					const double tried = foodBalance(L.kind);
					std::swap(L.kind[remaining[a]], L.kind[remaining[b]]);
					if (tried > best)
					{
						best = tried;
						bestA = a;
						bestB = b;
					}
				}
			if (bestA < 0)
				break;
			std::swap(L.kind[remaining[bestA]], L.kind[remaining[bestB]]);
			balance = best;
		}
		L.telemetry.measure("hedgerow.deal.swaps", swaps);
		L.telemetry.measure("hedgerow.deal.food-balance", balance);
	}
	std::vector<int> kinds(int(Field::Count), 0);
	for (int cell = 0; cell < cells; ++cell)
		++kinds[int(L.kind[cell])];
	for (int k = 0; k < int(Field::Count); ++k)
		L.telemetry.measure(std::string("hedgerow.fields.") + kFieldNames[k], kinds[k]);

	// Each field's landscape. `room` is the open ground's clearance from hedges, lanes and water.
	std::vector<unsigned char> openGround(n, 0), laneVerge = dilate(t, L.lane, 1);
	for (int i = 0; i < n; ++i)
		openGround[i] = !hedgeTile[i] && !laneVerge[i] && !wet[i] && !precinct[i] && reached[i] &&
						!gateway[i];
	const std::vector<int> room = clearance(t, openGround);
	std::vector<unsigned char> notHedge(n, 0);
	for (int i = 0; i < n; ++i)
		notHedge[i] = !hedgeTile[i];
	const std::vector<int> fromHedge = clearance(t, notHedge);
	// Broad noise, so a copse is one canopy with a few glades rather than speckle.
	const std::vector<int> stands = periodicNoise(t.w, t.h, 11, c.stream("hedgerow-stands"));
	L.knoll.assign(n, 0);
	L.trees.assign(n, 0);
	std::vector<unsigned char> pond(n, 0), dirt(n, 0), spur(n, 0);
	// A wheat field is drawn by vertex: those with open ground on all four sides.
	std::vector<unsigned char> fieldVertex(n, 0), ridge(n, 0), baulk(n, 0), stackyard(n, 0);
	for (int i = 0; i < n; ++i)
	{
		const int x = t.remainderX(i), y = i / t.w;
		fieldVertex[i] = openGround[i] && openGround[t.at(x - 1, y)] && openGround[t.at(x, y - 1)] &&
						 openGround[t.at(x - 1, y - 1)];
	}

	std::vector<std::vector<int>> tilesOf(cells);
	for (int i = 0; i < n; ++i)
		tilesOf[L.cell[i]].push_back(i);
	const auto near2 = [&](int i, int x, int y)
	{ return t.dist2(t.remainderX(i), i / t.w, x, y); };
	for (int cell = 0; cell < cells; ++cell)
	{
		const Field kind = L.kind[cell];
		if (kind == Field::Home)
			continue;
		std::vector<unsigned char> region(n, 0);
		for (int i : tilesOf[cell])
			region[i] = openGround[i];
		const int spot = roomiestTile(t, region, room, g.centreTileX(cell), g.centreTileY(cell));
		const int sx = spot < 0 ? 0 : t.remainderX(spot), sy = spot < 0 ? 0 : spot / t.w;
		const double space = spot < 0 ? 0 : room[spot];
		switch (kind)
		{
		case Field::Wheat:
		{
			// Ridge and furrow. Loam strips under wheat, parted by bare baulks wide enough to
			// build on, inside a bare headland, with a paved stackyard in the middle. A solid
			// block of wheat on loam fed no one: nothing can be built on a crop or where loam
			// meets grass, so a colony could neither stand in the field nor reach past its rim.
			// The strips run in from the side the field is entered by.
			const int cx = g.centreTileX(cell), cy = g.centreTileY(cell);
			const int gx = t.remainderX(L.access[cell]), gy = L.access[cell] / t.w;
			const bool alongX = std::abs(t.offsetX(cx, gx)) > std::abs(t.offsetY(cy, gy));
			for (int i : tilesOf[cell])
			{
				if (!fieldVertex[i])
					continue;
				const int dx = t.offsetX(cx, t.remainderX(i)), dy = t.offsetY(cy, i / t.w);
				if (std::abs(dx) <= kStackyard && std::abs(dy) <= kStackyard)
					stackyard[i] = 1;
				else if (fromHedge[i] <= kHeadland)
					baulk[i] = 1;
				else if (((alongX ? dy : dx) + 900 * (kRidge + kBaulk)) % (kRidge + kBaulk) < kRidge)
					ridge[i] = 1;
				else
					baulk[i] = 1;
			}
			Plot p;
			p.fill = true;
			p.seam = true;
			for (int i : tilesOf[cell])
				if (openGround[i])
					p.tiles.push_back(i);
			L.plots.push_back(std::move(p));
			break;
		}
		case Field::Meadow:
		{
			Plot p;
			p.fill = true;
			const std::vector<std::int64_t> fromWater = distanceSquaredTo(t, water);
			for (int i : tilesOf[cell])
				if (openGround[i] && room[i] > 1 && fromWater[i] >= 9 && fromWater[i] <= 64)
					p.tiles.push_back(i);
			L.plots.push_back(std::move(p));
			break;
		}
		case Field::Copse:
		{
			if (space >= 5)
			{
				const RadialShape shape(std::min(3.0, space - 3), 0.3, c, "hedgerow-ponds");
				fillShape(pond, t, sx, sy, shape);
			}
			else
				L.telemetry.fallback("hedgerow.copse.dry", "A copse had no room for its pond.", cell);
			Plot p;
			p.resource = WOOD;
			p.fill = true;
			for (int i : tilesOf[cell])
				if (openGround[i] && room[i] > 1 && fromHedge[i] > 2 && stands[i] > 19000)
					p.tiles.push_back(i);
			L.plots.push_back(std::move(p));
			break;
		}
		case Field::Pasture:
		{
			// A spur of hedge from a boundary with no gate towards the middle, stopping short of
			// it: cover inside the field, and a reason to walk round.
			for (int edge : g.cells[cell].edges)
			{
				if (open[edge])
					continue;
				const ShapePoint from = gateAt[edge];
				const double dx = t.offsetX(int(std::lround(from.x)), g.centreTileX(cell)),
							 dy = t.offsetY(int(std::lround(from.y)), g.centreTileY(cell));
				std::vector<unsigned char> stroke(n, 0);
				strokePath(stroke, t,
						   {{from.x, from.y, 1.0}, {from.x + dx * 0.55, from.y + dy * 0.55, 1.0}});
				const std::vector<unsigned char> keepOff = dilate(t, L.lane, 4);
				for (int i = 0; i < n; ++i)
					if (stroke[i] && !keepOff[i] && !wet[i] && L.cell[i] == cell)
						spur[i] = 1;
				break;
			}
			break;
		}
		case Field::Orchard:
		{
			// Rows of fruit trees, one kind to a field.
			const int fruitKind = cell % 3;
			for (int i : tilesOf[cell])
			{
				const int x = t.remainderX(i), y = i / t.w;
				if (openGround[i] && room[i] > 3 && fromHedge[i] > 4 && x % 6 == 3 && y % 5 == 2)
					L.fruit.push_back({x, y, fruitKind});
			}
			break;
		}
		case Field::Quarry:
		{
			if (space < 7)
			{
				L.telemetry.fallback("hedgerow.quarry.cramped", "A quarry croft had no room for its knoll.",
									 cell);
				break;
			}
			const double radius = std::min(3.6, space - 4.5);
			const RadialShape shape(radius, 0.25, c, "hedgerow-knolls");
			fillShape(L.knoll, t, sx, sy, shape);
			const double ring = (radius + 4.5) * (radius + 4.5);
			for (int i : tilesOf[cell])
				if (openGround[i] && fromHedge[i] > 2 && room[i] > 1 && near2(i, sx, sy) > ring)
					dirt[i] = 1;
			for (int side = 0; side < 4; ++side)
			{
				const auto [dx, dy] = turned(side, int(std::lround(radius)) + 1, 0);
				L.croftStone.push_back({sx + dx, sy + dy, 3});
			}
			break;
		}
		case Field::Pond:
		{
			if (space < 7)
			{
				L.telemetry.fallback("hedgerow.pond.cramped", "A pond meadow had no room for its pond.",
									 cell);
				break;
			}
			const double radius = std::min(5.5, space - 4);
			const RadialShape shape(radius, 0.3, c, "hedgerow-ponds");
			fillShape(pond, t, sx, sy, shape);
			Plot wheat, wood;
			wood.resource = WOOD;
			wheat.extra = 40;
			wood.extra = 24;
			const double outer = (radius + 5.5) * (radius + 5.5);
			for (int i : tilesOf[cell])
				if (openGround[i] && room[i] > 1 && near2(i, sx, sy) <= outer)
					(t.offsetX(sx, t.remainderX(i)) < 0 ? wheat : wood).tiles.push_back(i);
			L.plots.push_back(std::move(wheat));
			L.plots.push_back(std::move(wood));
			break;
		}
		case Field::Paddock:
		{
			// A round pond with wheat on plain grass all round it, and open grass beyond for inns
			// and a second swarm: the same in every paddock that has the room.
			if (space < 7)
			{
				L.telemetry.fallback("hedgerow.paddock.cramped", "A paddock had no room for its pond.",
									 cell);
				break;
			}
			Plot wheat;
			wheat.extra = kPaddockWheat;
			for (int i : tilesOf[cell])
			{
				const std::int64_t d = near2(i, sx, sy);
				if (d <= 20)
					pond[i] = 1;
				else if (openGround[i] && room[i] > 1 && d >= 36 && d <= 110)
					wheat.tiles.push_back(i);
			}
			L.plots.push_back(std::move(wheat));
			break;
		}
		default:
			break;
		}
	}

	// The farmstead, the same in every home field: a paved yard with a drive out to the precinct's
	// edge either side, the swarm behind it, a small outcrop for stone in a back corner, and water,
	// a wheat bed and a woodlot laid out by the map's design.
	std::vector<unsigned char> yard(n, 0), bed(n, 0);
	for (int k = 0; k < teams; ++k)
	{
		const int x = g.centreTileX(L.starts[k]), y = g.centreTileY(L.starts[k]);
		Plot wheat, wood, garden;
		wood.resource = WOOD;
		garden.minimum = kGardenWheat;
		garden.dry = true;
		garden.team = k;
		wheat.minimum = kHomeWheat;
		wheat.extra = kHomeWheatExtra;
		wood.minimum = kHomeWood;
		wood.extra = kHomeWoodExtra;
		wheat.team = wood.team = k;
		for (int b = -kPrecinct; b <= kPrecinct; ++b)
			for (int a = -kPrecinct; a <= kPrecinct; ++a)
			{
				const auto [dx, dy] = turned(L.facing, a, b);
				const int i = t.at(x + dx, y + dy);
				switch (farmsteadAt(L.farmstead, a, b))
				{
				case 'y':
					yard[i] = 1;
					break;
				case 'p':
					pond[i] = 1;
					break;
				case 'k':
					L.knoll[i] = 1;
					break;
				case 'w':
					bed[i] = 1;
					wheat.tiles.push_back(i);
					break;
				case 't':
					wood.tiles.push_back(i);
					break;
				default:
				{
					if (a >= -11 && a <= -6 && b >= 5 && b <= 8)
						garden.tiles.push_back(i);
					// The bed's wheat runs one tile out over the loam's edge, so that it stands
					// against plain grass an inn can be built on: a tile where loam meets grass
					// holds a crop but no building.
					bool edge = false;
					for (int db = -1; db <= 1 && !edge; ++db)
						for (int da = -1; da <= 1 && !edge; ++da)
							edge = farmsteadAt(L.farmstead, a + da, b + db) == 'w';
					if (edge)
						wheat.tiles.push_back(i);
					break;
				}
				}
			}
		L.plots.push_back(std::move(garden));
		L.plots.push_back(std::move(wheat));
		L.plots.push_back(std::move(wood));
		const auto [sx, sy] = turned(L.facing, -8, 0);
		L.swarms.push_back({double(x + sx), double(y + sy)});
		const auto [wx, wy] =
			turned(L.facing, kFarmsteadWell[L.farmstead][0], kFarmsteadWell[L.farmstead][1]);
		L.wells.push_back({double(x + wx), double(y + wy)});
		const auto [qx, qy] = turned(L.facing, -11, -8);
		L.homeStone.push_back({x + qx, y + qy, 3});
	}

	// The whole sketch, one terrain per rule.
	{
		const std::vector<unsigned char> knollVertices = tileCorners(t, L.knoll),
										 yardVertices = tileCorners(t, yard),
										 pondVertices = tileCorners(t, pond),
										 spurVertices = dilate(t, spur, 1);
		const std::vector<unsigned char> bedVertices = tileCorners(t, bed);
		std::vector<unsigned char> loamVertices = ridge,
										 dirtVertices = erode(t, tileCorners(t, dirt), 1);
		for (int i = 0; i < n; ++i)
		{
			loamVertices[i] = loamVertices[i] || bedVertices[i];
			dirtVertices[i] = dirtVertices[i] || baulk[i];
			if (L.terrain[i] != GRASS)
				continue;
			if (spurVertices[i] && !laneVerge[i])
			{
				L.terrain[i] = HEDGE;
				L.hedge[i] = 1;
			}
			else if (knollVertices[i])
				L.terrain[i] = RIDGE_ROCK;
			else if (pondVertices[i])
				L.terrain[i] = WATER;
			else if (yardVertices[i] || stackyard[i])
				L.terrain[i] = TRAIL;
			else if (loamVertices[i])
				L.terrain[i] = LOAM;
			else if (dirtVertices[i])
				L.terrain[i] = DIRT;
		}
	}

	// Deposits stand only on tiles whose four corners can hold a crop. A ridge's wheat also stands
	// where its loam meets a baulk, so that it grows against ground an inn can be built on.
	{
		const auto count = [&](int i, TerrainType terrain)
		{
			const int x = t.remainderX(i), y = i / t.w;
			return (L.terrain[i] == terrain) + (L.terrain[t.at(x + 1, y)] == terrain) +
				   (L.terrain[t.at(x, y + 1)] == terrain) + (L.terrain[t.at(x + 1, y + 1)] == terrain);
		};
		for (Plot &p : L.plots)
			p.tiles.erase(std::remove_if(p.tiles.begin(), p.tiles.end(),
										 [&](int i)
										 {
											 const int loam = count(i, LOAM);
											 if (p.seam)
												 return loam < 2 || loam + count(i, DIRT) < 4;
											 return loam + count(i, GRASS) < 4;
										 }),
						  p.tiles.end());
	}
	L.fertility = cropGrowthField(L.terrain, t);
	// What the placing and the deal came to: the crop growth that water gives within each home's
	// walk, in full-fertility tiles, on the finished ground. Loam is left out: it feeds the wheat
	// planted on it and nothing a colony can build beside.
	{
		TerrainSketch watered = L.terrain;
		for (int i = 0; i < n; ++i)
			if (watered[i] == LOAM)
				watered[i] = DIRT;
		const Fertility::Field growth = cropGrowthField(watered, t);
		const std::vector<unsigned char> walkable = walkableTiles(L.terrain, t);
		for (const int reach : {48, 96})
		{
			double least = 1e300, most = 0;
			for (int k = 0; k < teams; ++k)
			{
				const std::vector<int> steps =
					stepsFrom(t, tileMask(t, {centreTile(L.starts[k])}), walkable);
				double yield = 0;
				for (int i = 0; i < n; ++i)
					if (steps[i] >= 0 && steps[i] <= reach && L.terrain[i] == GRASS)
						yield += growth.at(t.remainderX(i), i / t.w) / 65536.0;
				least = std::min(least, yield);
				most = std::max(most, yield);
			}
			const std::string key = "hedgerow.homes.water-yield-" + std::to_string(reach);
			L.telemetry.measure(key + ".least", least);
			L.telemetry.measure(key + ".most", most);
		}
		// The walk from each swarm to its wheat bed, with the woodlot grown three tiles out and
		// the kitchen garden left aside: a bed a colony cannot reach in a few steps starves it.
		std::vector<unsigned char> crop(n, 0), wood(n, 0), bedSide(n, 0);
		for (const Plot &p : L.plots)
			if (p.team >= 0)
				for (int i : p.tiles)
					(p.resource == WOOD ? wood : crop)[i] = 1;
		const std::vector<unsigned char> grown = dilate(t, wood, 3);
		std::vector<unsigned char> clear = walkable;
		for (int i = 0; i < n; ++i)
			clear[i] = clear[i] && !grown[i] && !crop[i];
		for (const Plot &p : L.plots)
			if (p.team >= 0 && p.resource == WHEAT && !p.dry)
				for (int i : p.tiles)
					bedSide[i] = 1;
		bedSide = dilate(t, bedSide, 1);
		int bedWalk = 0;
		for (int k = 0; k < teams; ++k)
		{
			const std::vector<int> steps = stepsFrom(
				t, tileMask(t, {t.at(int(L.swarms[k].x), int(L.swarms[k].y))}), clear);
			int nearest = INT_MAX;
			for (int i = 0; i < n; ++i)
				if (bedSide[i] && L.homeOf[i] == k && steps[i] >= 0)
					nearest = std::min(nearest, steps[i]);
			bedWalk = std::max(bedWalk, nearest);
		}
		L.telemetry.measure("hedgerow.farmstead.bed-walk", bedWalk);
		if (bedWalk > kBedWalk)
		{
			L.failure = "A farmstead's wheat bed is too far from its swarm.";
			return L;
		}
	}

	// The looks: one per rule. Grass is lush in the tended fields and plain in pasture and crofts.
	L.paint = L.terrain;
	for (int i = 0; i < n; ++i)
	{
		const Field kind = L.kind[L.cell[i]];
		switch (TerrainType(L.terrain[i]))
		{
		case GRASS:
			if (kind != Field::Pasture && kind != Field::Quarry)
				L.paint[i] = LUSH_GRASS;
			break;
		case TRAIL:
			L.paint[i] = OVERGROWN_ROAD;
			break;
		case RIDGE_ROCK:
			L.paint[i] = OUTCROP;
			break;
		default:
			break;
		}
	}
	L.telemetry.measure("hedgerow.gateways",
						std::count(open.begin(), open.end(), (unsigned char)1));
	L.telemetry.measure("hedgerow.plots", L.plots.size());
	return L;
}

bool sameDesign(const GenerationRequest &a, const GenerationRequest &b)
{
	return a.method == b.method && a.wDec == b.wDec && a.hDec == b.hDec && a.nbTeams == b.nbTeams &&
		   a.nbWorkers == b.nbWorkers && a.seed == b.seed && a.options == b.options;
}

// The whole layout as a pure function of the request and the context's named streams. Homes keep
// off the brook, so on a small map it can leave too few fields for them; the country is then laid
// out again without it. A generation asks for the design three times (the request check, generate
// and validateWorld), so the last one built on this thread is kept and its telemetry replayed.
Layout design(const GenerationRequest &request, GenerationContext &context)
{
	struct Cache
	{
		bool valid = false;
		GenerationRequest request;
		Layout layout;
	};
	thread_local Cache cache;
	if (!cache.valid || !sameDesign(cache.request, request))
	{
		cache.valid = false;
		cache.layout = layout(request, context, true);
		if (cache.layout.homesDidNotFit)
		{
			GenerationContext dry(request);
			GenerationTelemetry both = cache.layout.telemetry;
			both.fallback("hedgerow.brook.dropped",
						  "The brook left too few fields for the homes; laid out without it.");
			cache.layout = layout(request, dry, false);
			both.replay(cache.layout.telemetry);
			cache.layout.telemetry = std::move(both);
		}
		cache.request = request;
		cache.valid = true;
	}
	context.telemetry.replay(cache.layout.telemetry);
	return cache.layout;
}

bool generate(GenerationWorld &game, GenerationContext &c)
{
	c.stage = "hedgerow layout";
	const Layout L = design(c.request, c);
	if (!L.failure.empty())
	{
		c.detail = L.failure;
		return false;
	}
	const HedgerowCountryOptions o(c.request);
	const Torus &t = L.t;
	const int n = t.size(), teams = c.request.nbTeams;
	GenerationMap &map = game.map;
	writeVertices(map, L.paint);
	for (int k = 0; k < teams; ++k)
		game.addTeam();

	c.stage = "hedgerow farmsteads";
	if (!settleColonies(
			game, c, "hedgerow-settlements",
			[&](int team)
			{
				std::vector<unsigned char> mask(n, 0);
				const int x = int(L.swarms[team].x), y = int(L.swarms[team].y);
				// Clear of the kitchen garden, with room between for the first inn.
				for (int b = -6; b <= 1; ++b)
					for (int a = -5; a <= 3; ++a)
					{
						const auto [dx, dy] = turned(L.facing, a, b);
						mask[t.at(x + dx, y + dy)] = 1;
					}
				return mask;
			},
			[&](int team)
			{ return MapGeneratorPoint(int(L.swarms[team].x) - 2, int(L.swarms[team].y) - 2); }))
		return false;

	c.stage = "hedgerow fields";
	const std::vector<unsigned char> reserved = swarmSurroundings(t, c);
	// Every farmstead plants the same kit. A lane that runs along a precinct's edge paves a few
	// tiles of the bed or woodlot beside it, a different number at each home, so a plot the amount
	// control asks to fill is planted only as full as the home with the least room for it.
	const auto homePlot = [](const Plot &p) { return p.dry ? 0 : p.resource == WHEAT ? 1 : 2; };
	const auto renewable = [](const Plot &p) { return !p.fill && !p.dry; };
	int homeRoom[3] = {INT_MAX, INT_MAX, INT_MAX};
	for (const Plot &p : L.plots)
	{
		if (p.team < 0)
			continue;
		int room = 0;
		for (int i : p.tiles)
			room += !reserved[i] && clearGround(map, t.remainderX(i), i / t.w) &&
					(!renewable(p) || L.fertility.at(t.remainderX(i), i / t.w) > 0);
		homeRoom[homePlot(p)] = std::min(homeRoom[homePlot(p)], room);
	}
	for (size_t k = 0; k < L.plots.size(); ++k)
	{
		const Plot &p = L.plots[k];
		const int amount = p.resource == WHEAT ? o.wheat : o.wood;
		std::vector<int> tiles;
		for (int i : p.tiles)
			if (!reserved[i])
				tiles.push_back(i);
		const int size = int(tiles.size());
		int wanted = p.fill ? int(std::min<std::int64_t>(size, scaledCount(size, amount)))
							: p.minimum + int(scaledCount(p.extra, amount));
		if (p.team >= 0)
			wanted = std::min(wanted, homeRoom[homePlot(p)]);
		const int planted =
			plantContainedPlot(map, t, tiles, L.fertility, p.resource, wanted, renewable(p));
		if (planted < p.minimum)
		{
			c.detail = "A farmstead cannot hold its colony's starting crops (" +
					   std::to_string(planted) + " of " + std::to_string(p.minimum) + ").";
			return false;
		}
		if (p.team >= 0)
			c.telemetry.measure(p.dry ? "hedgerow.home.garden"
									  : p.resource == WHEAT ? "hedgerow.home.wheat" : "hedgerow.home.wood",
								planted, p.team);
	}
	const auto stoneGround = [&](int i)
	{ return !reserved[i] && clearGround(map, t.remainderX(i), i / t.w); };
	const int homeStone = plantQuarryFaces(map, t, L.homeStone,
										   kHomeStone + int(scaledCount(1, o.stone)), stoneGround);
	const int croftStone = int(scaledCount(kCroftStone, o.stone)) > 0
							   ? plantQuarryFaces(map, t, L.croftStone,
												  int(scaledCount(kCroftStone, o.stone)), stoneGround)
							   : 0;
	c.telemetry.measure("hedgerow.stone.home", homeStone);
	c.telemetry.measure("hedgerow.stone.crofts", croftStone);
	int fruit = 0;
	for (const FruitSeed &f : L.fruit)
		if (const int perTree = int(scaledCount(4, o.fruit)); perTree > 0)
		{
			const auto eligible = [&](int i)
			{
				return t.chebyshev(f.x, f.y, t.remainderX(i), i / t.w) <= 1 &&
					   clearGround(map, t.remainderX(i), i / t.w);
			};
			const int seed = seedNear(t, f.x, f.y, 1, eligible);
			if (seed >= 0)
				fruit += growPatch(map, t, seed, CHERRY + f.kind, perTree, eligible);
		}
	c.telemetry.measure("hedgerow.fruit.tiles", fruit);
	seedAlgae(map, c, t, "hedgerow-algae", o.algae, AlgaeBand::anyWater(54));
	return true;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &c)
{
	GenerationContext replay(c.request);
	const Layout L = design(c.request, replay);
	const GenerationMap &map = game.map;
	if (const auto error = designMismatch(L, map, "hedgerow"); !error.empty())
		return error;
	const Torus &t = L.t;
	const int teams = c.request.nbTeams;
	// The finished terrain is the design's, vertex for vertex, so every hedge stands and every
	// gate, lane and ford is the ground it was drawn as.
	for (int i = 0; i < t.size(); ++i)
		if (map.vertexTerrainAt(t.remainderX(i), i / t.w) != TerrainType(L.paint[i]))
			return "The terrain at " + std::to_string(t.remainderX(i)) + "," +
				   std::to_string(i / t.w) + " is not the design's.";
	if (const int bad = wallTerrainMismatch(map, t, L.hedge, TerrainGroup::Obstacles); bad >= 0)
		return "A hedge is missing at " + std::to_string(t.remainderX(bad)) + "," +
			   std::to_string(bad / t.w) + ".";
	for (int i = 0; i < t.size(); ++i)
		if (L.lane[i] && map.isResource(t.remainderX(i), i / t.w))
			return "A lane is blocked by a deposit at " + std::to_string(t.remainderX(i)) + "," +
				   std::to_string(i / t.w) + ".";
	const auto walk = walkFromFirstColony(map, teams, "the fields", "through the gates");
	if (!walk.error.empty())
		return walk.error;
	for (int cell = 0; cell < L.g.cellCount(); ++cell)
		if (walk.steps[L.access[cell]] < 0)
			return "A field cannot be walked to through the gates.";
	if (const std::string error = homePondMissing(map, t, L.wells, teams, "farmstead", "pond");
		!error.empty())
		return error;
	return startingAccessFailure(
		map, teams, {{MaterialId::Food, 24, "food"}, {MaterialId::Wood, 32, "wood"}}, 16, 24);
}
} // namespace
HedgerowCountryOptions::HedgerowCountryOptions(const GenerationRequest &r)
	: fieldSize(r.option("field-size")), gateways(r.option("existing-gateways")),
	  gateWidth(r.option("gate-width")), fords(r.option("fords")),
	  wheatFields(r.option("wheat-fields")), wheat(r.option("wheat-amount")),
	  wood(r.option("wood-amount")), stone(r.option("stone-amount")),
	  algae(r.option("algae-amount")), fruit(r.option("fruit-amount"))
{
}
GeneratorDefinition hedgerowCountryDefinition()
{
	return {
		"hedgerow-country",
		38,
		"Hedgerow Country",
		// Revision 10 (2.0): a bocage on the terrain catalogue. Permanent hedges with gates, fast
		// lanes, a brook with boardwalk fords, stamped farmsteads and a deck of field landscapes.
		// Revision 11: every farmstead plants the same kit where a lane takes part of a home plot.
		12, // 12: about 25 algae tiles a colony
		false,
		{GeneratorControl{"field-size", "Field size", 48, 80, 8, 48, ControlGroup::Layout}
			 .withSearchRange(48, 64),
		 GeneratorControl{"existing-gateways", "Existing gateways", 0, 100, 25, 50,
						  ControlGroup::Layout}
			 .withSearchRange(25, 75),
		 GeneratorControl{"gate-width", "Gate width", 3, 7, 1, 4, ControlGroup::Terrain}
			 .withSearchRange(3, 6),
		 GeneratorControl{"fords", "Fords", 0, 4, 1, 1, ControlGroup::Layout}.withSearchRange(0, 3),
		 GeneratorControl::choice("wheat-fields", "Wheat fields", {"Few", "Normal", "Many"}, 1,
								  ControlGroup::Layout)
			 .withSearchValues({0, 1, 2}),
		 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
		 GeneratorControl::percentage("wood-amount", "Wood amount"),
		 GeneratorControl::percentage("stone-amount", "Stone amount"),
		 GeneratorControl::percentage("algae-amount", "Algae amount"),
		 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
		generate,
		true,
		designFailure<design>,
		validateWorld,
		{"terrain:natural", "style:expansion", "water:scarce", "land:connected",
		 "access:chokepoints", "homes:walled", "center:none", "fruit:scattered",
		 "vegetation:moderate", "economy:scarce-stone", "layout:grid", "feature:river",
		 "feature:fords", "feature:orchard", "feature:farmland", "feature:hedges", "feature:roads",
		 "fairness:stamped-lattice"}};
}
