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
	Count
};
const char *const kFieldNames[] = {"home",    "wheat",  "meadow", "copse",
								   "pasture", "orchard", "quarry", "pond"};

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
// Home crops kept at 0% abundance, and what the amounts scale on top of them.
// What a field is worth as food to the homes round it, per tile, when the deal is balanced: loam
// under wheat, a brook's wheat band, a pond meadow's shore, a copse pond's glades.
constexpr int kWheatFood = 8, kMeadowFood = 3, kPondFood = 3, kCopseFood = 1;
// The walk at which a field is worth half as much to a home (the worth falls with its cube, so
// the fields beside a home decide its share), and the most swaps a deal is given.
constexpr int kFoodReach = 40, kDealSwaps = 16;
// The kitchen garden: a block of wheat on plain grass beside the swarm, inside what a colony sees
// at the start, with open grass between the two for its first inn.
constexpr int kGardenWheat = 24;
constexpr int kHomeWheat = 48, kHomeWood = 24, kHomeWheatExtra = 32, kHomeWoodExtra = 16;
constexpr int kHomeStone = 3, kCroftStone = 4;

struct Plot
{
	std::vector<int> tiles;
	int resource = WHEAT;
	// Planted to `minimum` plus `extra` scaled by the amount; a `fill` plot is planted full.
	int minimum = 0, extra = 0;
	bool fill = false;
	// A dry plot is finite: it is planted whether or not anything will regrow there.
	bool dry = false;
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
	LongGarden,  // a ditch across the front, a long wheat bed beyond it, a woodlot either side of the yard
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
		if (std::abs(a) <= 3 && side <= 6)
			return 'y';
		if (a >= 7 && a <= 9 && side <= 11)
			return 'p';
		if (a >= 11 && a <= 14 && side <= 13)
			return 'w';
		if (a >= 3 && a <= 5 && side >= 8 && side <= 14)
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
constexpr int kFarmsteadWell[kFarmsteadDesigns][2] = {{10, 0}, {8, 0}, {9, 9}, {10, -9}};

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
// then the longer opening.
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
		const double length = std::max(1e-9, std::hypot(b.x - a.x, b.y - a.y));
		gateAcross[e] = {-(b.y - a.y) / length, (b.x - a.x) / length};
	}

	// Hedges: every boundary, three vertices thick so the hedge draws as one mass, less the gates.
	// A gate is cut right across the hedge, however the boundary slants.
	L.hedge = rasterizeBoundaries(g, everyEdge, 1);
	// `gateway` is the ground kept clear round every gate, laned or not.
	std::vector<unsigned char> gateZone(n, 0), gateway;
	{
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
		gateway = dilateRound(t, every, o.gateWidth / 2.0 + 3.0);
		const std::vector<unsigned char> zone = dilateRound(t, mouth, o.gateWidth / 2.0 + 6.0);
		for (int i = 0; i < n; ++i)
		{
			if (cut[i])
				L.hedge[i] = 0;
			gateZone[i] = zone[i];
		}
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
	for (int i = 0; i < n; ++i)
		if (water[i])
			L.hedge[i] = 0;

	// Which fields can hold a farmstead: the precinct clear of the brook.
	std::vector<int> waterTiles(cells, 0), cellTiles(cells, 0);
	for (int i = 0; i < n; ++i)
	{
		++cellTiles[L.cell[i]];
		waterTiles[L.cell[i]] += water[i];
	}
	std::vector<unsigned char> homeable(cells, 1);
	for (int cell = 0; cell < cells; ++cell)
	{
		const int x = g.centreTileX(cell), y = g.centreTileY(cell);
		for (int dy = -kPrecinct - 2; dy <= kPrecinct + 2 && homeable[cell]; ++dy)
			for (int dx = -kPrecinct - 2; dx <= kPrecinct + 2 && homeable[cell]; ++dx)
				if (water[t.at(x + dx, y + dy)] || L.hedge[t.at(x + dx, y + dy)])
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

	// Homes. Farthest-point spreading proposes one arrangement per first field; the arrangement
	// with the most even walking territory and contact is kept (the hedges and gates as drawn; the
	// brook's fords are laid later, so it is walked through here). Then the sites are dealt.
	{
		std::vector<int> firsts;
		for (int cell = 0; cell < cells; ++cell)
			if (homeable[cell])
				firsts.push_back(cell);
		const int first = firsts[c.bounded("hedgerow-homes", std::uint32_t(firsts.size()))];
		L.starts = spreadHomes(g, homeable, first, teams);
		if (teams > 1 && teams < homeableCount)
		{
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
			const auto separation = [&](const std::vector<int> &sites)
			{
				long long closest = LLONG_MAX;
				for (size_t a = 0; a < sites.size(); ++a)
					for (size_t b = a + 1; b < sites.size(); ++b)
						closest = std::min(closest, g.distance2(sites[a], sites[b]));
				return closest;
			};
			const long long minimumSpacing = separation(L.starts);
			const HomeScore original = scoreHomes(distance, origins, samples, L.starts);
			HomeScore best = original;
			for (int candidateFirst : firsts)
			{
				if (candidateFirst == first)
					continue;
				const std::vector<int> candidate = spreadHomes(g, homeable, candidateFirst, teams);
				if (candidate.empty() || separation(candidate) < minimumSpacing)
					continue;
				const HomeScore score = scoreHomes(distance, origins, samples, candidate);
				if (score > best)
				{
					best = score;
					L.starts = candidate;
				}
			}
			L.telemetry.measure("hedgerow.homes.original-sampled-territory-ratio",
								original[1] / 10000.0);
			L.telemetry.measure("hedgerow.homes.selected-sampled-territory-ratio", best[1] / 10000.0);
			L.telemetry.measure("hedgerow.homes.original-contact-ratio", original[2] / 10000.0);
			L.telemetry.measure("hedgerow.homes.selected-contact-ratio", best[2] / 10000.0);
			L.telemetry.choice("hedgerow.homes.selection", "walking-territory");
		}
		else
			L.telemetry.choice("hedgerow.homes.selection",
							   teams == 1 ? "single-colony" : "all-fields");
		dealStarts(c, L.starts);
	}
	L.facing = int(c.bounded("hedgerow-farmstead", 4));
	L.farmstead = int(c.bounded("hedgerow-farmstead", kFarmsteadDesigns));
	L.telemetry.measure("hedgerow.farmstead.facing", L.facing);
	L.telemetry.choice("hedgerow.farmstead.design", kFarmsteadNames[L.farmstead]);
	L.kind.assign(cells, Field::Count);
	L.homeOf.assign(n, -1);
	std::vector<int> teamOf(cells, -1);
	for (int k = 0; k < teams; ++k)
	{
		L.kind[L.starts[k]] = Field::Home;
		teamOf[L.starts[k]] = k;
	}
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
				const int worth = kind[cell] == Field::Wheat	? kWheatFood
								  : kind[cell] == Field::Meadow ? kMeadowFood
								  : kind[cell] == Field::Pond	? kPondFood
								  : kind[cell] == Field::Copse	? kCopseFood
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

	// The kinds. Fields the brook runs through are water meadows. Every home then takes the same
	// kinds beside it, slot by slot, from its free neighbours (those through a gate first); a meadow
	// already beside a home is its wheat. The rest are dealt from a shuffled deck.
	for (int cell = 0; cell < cells; ++cell)
		if (L.kind[cell] == Field::Count && waterTiles[cell] * 100 >= cellTiles[cell] * kMeadowShare)
			L.kind[cell] = Field::Meadow;
	std::vector<unsigned char> besideHome(cells, 0);
	{
		const Field slots[] = {Field::Wheat, Field::Copse, Field::Pasture};
		int filled = 0;
		for (const Field slot : slots)
		{
			std::vector<int> taken;
			bool every = true;
			for (int k = 0; k < teams && every; ++k)
			{
				const int home = L.starts[k];
				bool has = false;
				int best = -1, bestRank = INT_MAX;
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
					}
				}
				if (has)
					continue;
				if (best < 0)
				{
					every = false;
					break;
				}
				L.kind[best] = slot;
				taken.push_back(best);
			}
			if (!every)
			{
				for (int cell : taken)
					L.kind[cell] = Field::Count;
				break;
			}
			++filled;
		}
		L.telemetry.measure("hedgerow.homes.neighbour-kinds", filled);
		for (int k = 0; k < teams; ++k)
			for (int edge : g.cells[L.starts[k]].edges)
				besideHome[g.other(edge, L.starts[k])] = 1;
	}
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
	std::vector<unsigned char> pond(n, 0), loam(n, 0), dirt(n, 0), spur(n, 0);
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
			Plot p;
			p.fill = true;
			for (int i : tilesOf[cell])
				if (openGround[i] && fromHedge[i] > 2 && room[i] > 1)
				{
					loam[i] = 1;
					p.tiles.push_back(i);
				}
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
		default:
			break;
		}
	}

	// The farmstead, the same in every home field: a paved yard with a drive out to the precinct's
	// edge either side, the swarm behind it, a pond ahead with the wheat plot on its left and the
	// woodlot on its right, and a small outcrop for stone in a back corner.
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
		std::vector<unsigned char> loamVertices = erode(t, tileCorners(t, loam), 1),
										 dirtVertices = erode(t, tileCorners(t, dirt), 1);
		for (int i = 0; i < n; ++i)
		{
			loamVertices[i] = loamVertices[i] || bedVertices[i];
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
			else if (yardVertices[i])
				L.terrain[i] = TRAIL;
			else if (loamVertices[i])
				L.terrain[i] = LOAM;
			else if (dirtVertices[i])
				L.terrain[i] = DIRT;
		}
	}

	// Deposits stand only on tiles whose four corners can hold a crop.
	{
		const auto cropCorner = [&](int i) { return L.terrain[i] == GRASS || L.terrain[i] == LOAM; };
		std::vector<unsigned char> crop(n, 0);
		for (int i = 0; i < n; ++i)
		{
			const int x = t.remainderX(i), y = i / t.w;
			crop[i] = cropCorner(i) && cropCorner(t.at(x + 1, y)) && cropCorner(t.at(x, y + 1)) &&
					  cropCorner(t.at(x + 1, y + 1));
		}
		for (Plot &p : L.plots)
			p.tiles.erase(std::remove_if(p.tiles.begin(), p.tiles.end(), [&](int i) { return !crop[i]; }),
						  p.tiles.end());
	}
	L.fertility = cropGrowthField(L.terrain, t);
	// What the deal came to: the crop growth each home can walk to, in full-fertility tiles, on the
	// finished ground. The deal is balanced on a guess made before the fields were drawn; this is
	// the measure of it.
	{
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
					if (steps[i] >= 0 && steps[i] <= reach &&
						(L.terrain[i] == GRASS || L.terrain[i] == LOAM))
						yield += L.fertility.at(t.remainderX(i), i / t.w) / 65536.0;
				least = std::min(least, yield);
				most = std::max(most, yield);
			}
			const std::string key = "hedgerow.homes.yield-" + std::to_string(reach);
			L.telemetry.measure(key + ".least", least);
			L.telemetry.measure(key + ".most", most);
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
	for (size_t k = 0; k < L.plots.size(); ++k)
	{
		const Plot &p = L.plots[k];
		const int amount = p.resource == WHEAT ? o.wheat : o.wood;
		std::vector<int> tiles;
		for (int i : p.tiles)
			if (!reserved[i])
				tiles.push_back(i);
		const int size = int(tiles.size());
		const int wanted = p.fill ? int(std::min<std::int64_t>(size, scaledCount(size, amount)))
								  : p.minimum + int(scaledCount(p.extra, amount));
		const int planted =
			plantContainedPlot(map, t, tiles, L.fertility, p.resource, wanted, !p.fill && !p.dry);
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
	const int perTree = int(scaledCount(4, o.fruit));
	if (perTree > 0)
		for (const FruitSeed &f : L.fruit)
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
	seedAlgae(map, c, t, "hedgerow-algae", o.algae, AlgaeBand::anyWater(25));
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
	// The finished terrain is the design's, vertex for vertex: every hedge stands, every gate,
	// lane and ford is open.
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
		10,
		false,
		{GeneratorControl{"field-size", "Field size", 48, 80, 8, 48, ControlGroup::Layout}
			 .withSearchRange(48, 64),
		 GeneratorControl{"existing-gateways", "Existing gateways", 0, 100, 25, 25,
						  ControlGroup::Layout}
			 .withSearchRange(0, 50),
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
		{"terrain:natural", "feature:farmland", "feature:river", "feature:orchard",
		 "fairness:stamped-lattice"}};
}
